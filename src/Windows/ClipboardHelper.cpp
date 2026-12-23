#include "pch.h"
#include "ClipboardHelper.h"
#include <ole2.h>
#include <algorithm>
#include <atomic>
#include <limits>
#include <optional>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "gdi32.lib")

namespace dTranslate::Windows
{
    namespace
    {
        static constexpr ClipboardApi SystemClipboard{
            ::OpenClipboard, ::CloseClipboard, ::EmptyClipboard, ::GetClipboardData, ::SetClipboardData,
            ::EnumClipboardFormats, ::GetClipboardSequenceNumber, ::GetClipboardOwner,
            ::GetClipboardFormatNameW, ::IsClipboardFormatAvailable, ::GetWindowThreadProcessId
        };

        std::atomic_flag clipboardBusy = ATOMIC_FLAG_INIT;

        struct ClipboardGuard
        {
            bool acquired{ !clipboardBusy.test_and_set(std::memory_order_acquire) };
            ~ClipboardGuard()
            {
                if (acquired) clipboardBusy.clear(std::memory_order_release);
            }
        };

        struct ClipboardWindow
        {
            HWND hwnd{ nullptr };
            bool owned{ false };
            explicit ClipboardWindow(bool system, HWND provided = nullptr) : hwnd(provided)
            {
                if (system)
                {
                    hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0,
                        HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
                    owned = hwnd != nullptr;
                }
            }
            ~ClipboardWindow() { if (owned) DestroyWindow(hwnd); }
        };

        struct ClipboardAccess
        {
            ClipboardApi const& api;
            bool opened;
            explicit ClipboardAccess(ClipboardApi const& backend, HWND window = nullptr)
                : api(backend), opened(api.open(window) != FALSE) {}
            ~ClipboardAccess() { if (opened) api.close(); }
            bool Close()
            {
                if (!opened) return false;
                if (!api.close()) return false;
                opened = false;
                return true;
            }
        };

        struct GlobalLockScope
        {
            HGLOBAL handle;
            void* data;
            explicit GlobalLockScope(HGLOBAL memory) : handle(memory), data(GlobalLock(memory)) {}
            ~GlobalLockScope() { if (data) Unlock(); }
            bool Unlock()
            {
                if (!data) return false;
                data = nullptr;
                SetLastError(ERROR_SUCCESS);
                return GlobalUnlock(handle) != FALSE || GetLastError() == ERROR_SUCCESS;
            }
        };

        UINT NativeFormat(UINT format)
        {
            switch (format)
            {
            case CF_DSPBITMAP: return CF_BITMAP;
            case CF_DSPMETAFILEPICT: return CF_METAFILEPICT;
            case CF_DSPENHMETAFILE: return CF_ENHMETAFILE;
            default: return format;
            }
        }

        struct FreeClipboardData
        {
            UINT format;
            void operator()(HANDLE data) const noexcept
            {
                switch (NativeFormat(format))
                {
                case CF_BITMAP:
                case CF_PALETTE:
                    DeleteObject(data);
                    break;
                case CF_ENHMETAFILE:
                    DeleteEnhMetaFile(static_cast<HENHMETAFILE>(data));
                    break;
                case CF_METAFILEPICT:
                    if (auto pict = static_cast<METAFILEPICT*>(GlobalLock(data)))
                    {
                        DeleteMetaFile(pict->hMF);
                        GlobalUnlock(data);
                    }
                    GlobalFree(data);
                    break;
                default:
                    GlobalFree(data);
                    break;
                }
            }
        };

        using DataHandle = std::unique_ptr<void, FreeClipboardData>;

        struct SavedFormat
        {
            UINT format;
            DataHandle data;
        };

        DataHandle DuplicateData(UINT format, HANDLE data)
        {
            DataHandle copy(nullptr, FreeClipboardData{ format });
            if (!data) return copy;
            switch (NativeFormat(format))
            {
            case CF_BITMAP:
            case CF_PALETTE:
            case CF_METAFILEPICT:
                copy.reset(OleDuplicateData(data, static_cast<CLIPFORMAT>(NativeFormat(format)), GMEM_MOVEABLE));
                return copy;
            case CF_ENHMETAFILE:
                copy.reset(CopyEnhMetaFileW(static_cast<HENHMETAFILE>(data), nullptr));
                return copy;
            default:
                break;
            }
            auto bytes = GlobalSize(data);
            if (!bytes) return copy;
            copy.reset(GlobalAlloc(GMEM_MOVEABLE, bytes));
            if (!copy) return copy;
            GlobalLockScope source(data), destination(copy.get());
            if (!source.data || !destination.data)
            {
                if (source.data) source.Unlock();
                if (destination.data) destination.Unlock();
                copy.reset();
                return copy;
            }
            memcpy(destination.data, source.data, bytes);
            bool sourceUnlocked = source.Unlock();
            bool destinationUnlocked = destination.Unlock();
            if (!sourceUnlocked || !destinationUnlocked) copy.reset();
            return copy;
        }

        DataHandle MakeText(std::wstring const& text)
        {
            DataHandle data(nullptr, FreeClipboardData{ CF_UNICODETEXT });
            if (text.size() > (std::numeric_limits<size_t>::max)() / sizeof(wchar_t) - 1) return data;
            size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            data.reset(GlobalAlloc(GMEM_MOVEABLE, bytes));
            if (!data) return data;
            GlobalLockScope lock(data.get());
            if (!lock.data)
            {
                data.reset();
                return data;
            }
            memcpy(lock.data, text.c_str(), bytes);
            if (!lock.Unlock()) data.reset();
            return data;
        }

        ClipboardStatus ReadTextOpen(ClipboardApi const& api, std::wstring& text)
        {
            text.clear();
            if (api.available && !api.available(CF_UNICODETEXT)) return ClipboardStatus::NoText;
            auto data = api.getData(CF_UNICODETEXT);
            if (!data) return api.available ? ClipboardStatus::ReadFailed : ClipboardStatus::NoText;
            auto count = GlobalSize(data) / sizeof(wchar_t);
            GlobalLockScope lock(data);
            if (!lock.data || !count) return ClipboardStatus::ReadFailed;
            auto begin = static_cast<wchar_t const*>(lock.data);
            auto end = std::find(begin, begin + count, L'\0');
            if (end == begin + count) return ClipboardStatus::ReadFailed;
            text.assign(begin, end);
            if (!lock.Unlock())
            {
                text.clear();
                return ClipboardStatus::ReadFailed;
            }
            return text.empty() ? ClipboardStatus::NoText : ClipboardStatus::Ok;
        }

        struct Version
        {
            DWORD sequence;
            HWND owner;
            bool operator==(Version const&) const = default;
        };

        Version CurrentVersion(ClipboardApi const& api)
        {
            return { api.sequence(), api.getOwner() };
        }

        bool FormatNameEquals(std::wstring_view name, wchar_t const* expected)
        {
            return CompareStringOrdinal(name.data(), static_cast<int>(name.size()), expected, -1, TRUE) == CSTR_EQUAL;
        }

        bool IsOleTransport(std::wstring_view name)
        {
            return FormatNameEquals(name, L"DataObject") || FormatNameEquals(name, L"Ole Private Data") ||
                FormatNameEquals(name, L"OleClipboardPersistOnFlush");
        }

        bool IsUnsupportedNativeFormat(UINT format)
        {
            return format == CF_OWNERDISPLAY ||
                (format >= CF_PRIVATEFIRST && format <= CF_PRIVATELAST);
        }

        // Native clipboard snapshots retain actual materialized handles. OLE
        // transport metadata represents the original live COM object, so it
        // must not be transplanted onto an unrelated clipboard owner.
        bool ValidateOleFormats(std::vector<SavedFormat> const& formats)
        {
            HRESULT init = OleInitialize(nullptr);
            if (FAILED(init)) return false;
            struct OleScope { ~OleScope() { OleUninitialize(); } } scope;
            winrt::com_ptr<IDataObject> data;
            if (FAILED(OleGetClipboard(data.put())) || !data) return false;
            winrt::com_ptr<IEnumFORMATETC> enumerator;
            if (FAILED(data->EnumFormatEtc(DATADIR_GET, enumerator.put())) || !enumerator) return false;

            while (true)
            {
                FORMATETC format{};
                ULONG fetched = 0;
                HRESULT hr = enumerator->Next(1, &format, &fetched);
                if (hr == S_FALSE) return true;
                if (FAILED(hr) || fetched != 1) return false;
                bool hasTarget = format.ptd != nullptr;
                CoTaskMemFree(format.ptd);
                if (format.lindex != -1 || hasTarget || format.dwAspect != DVASPECT_CONTENT ||
                    !(format.tymed & (TYMED_HGLOBAL | TYMED_GDI | TYMED_MFPICT | TYMED_ENHMF))) return false;
                if (std::none_of(formats.begin(), formats.end(), [&](auto const& item) { return item.format == format.cfFormat; }))
                    return false;
            }
        }
    }

    struct ClipboardTransaction::State
    {
        ClipboardGuard guard;
        ClipboardApi api;
        ClipboardWindow window;
        bool system;
        bool saved{ false };
        Version original{};
        std::optional<Version> temporary;
        // The dedicated owner is unique to this transaction. Windows can
        // synthesize text formats after CloseClipboard or on a paste read.
        // A genuine external writer must take clipboard ownership.
        bool MatchesTemporary(Version expected) const
        {
            auto current = CurrentVersion(api);
            return expected.sequence && current.sequence &&
                (current == expected || (expected.owner == window.hwnd && current.owner == window.hwnd));
        }
        std::vector<SavedFormat> formats;

        State(ClipboardApi const& backend, HWND owner, bool real)
            : api(backend), window(real && guard.acquired, owner), system(real) {}
    };

    ClipboardTransaction::ClipboardTransaction()
        : m_state(std::make_unique<State>(SystemClipboard, nullptr, true)) {}

    ClipboardTransaction::ClipboardTransaction(ClipboardApi const& api, HWND owner)
        : m_state(std::make_unique<State>(api, owner, false)) {}

    ClipboardTransaction::~ClipboardTransaction()
    {
        if (m_state->temporary && Restore() != ClipboardStatus::Ok)
            OutputDebugStringW(L"[dTran] Temporary clipboard restoration did not complete.\n");
    }

    ClipboardStatus ClipboardTransaction::Save()
    {
        auto& s = *m_state;
        if (!s.guard.acquired) return ClipboardStatus::Busy;
        if (!s.window.hwnd || !s.api.enumFormats || !s.api.sequence || !s.api.getOwner ||
            !s.api.formatName || !s.api.available || !s.api.ownerProcess)
            return ClipboardStatus::SnapshotFailed;
        if (s.saved || s.temporary) return ClipboardStatus::SnapshotFailed;
        s.formats.clear();

        ClipboardAccess access(s.api);
        if (!access.opened) return ClipboardStatus::Busy;
        auto before = CurrentVersion(s.api);
        if (!before.sequence) return ClipboardStatus::SnapshotFailed;
        bool oleMetadata = false;
        try
        {
            std::vector<UINT> seen;
            UINT format = 0;
            while (true)
            {
                SetLastError(ERROR_SUCCESS);
                format = s.api.enumFormats(format);
                if (!format)
                {
                    if (GetLastError() != ERROR_SUCCESS) return ClipboardStatus::SnapshotFailed;
                    break;
                }
                seen.push_back(format);
                if (IsUnsupportedNativeFormat(format)) return ClipboardStatus::UnsupportedFormat;
                if (format >= 0xC000)
                {
                    wchar_t name[256]{};
                    int length = s.api.formatName(format, name, _countof(name));
                    if (!length) return ClipboardStatus::SnapshotFailed;
                    std::wstring_view registered(name, length);
                    if (IsOleTransport(registered))
                    {
                        oleMetadata = true;
                        continue;
                    }
                    // Indexed virtual file streams are not ordinary clipboard handles.
                    if (FormatNameEquals(registered, L"FileContents")) return ClipboardStatus::UnsupportedFormat;
                }

                auto copy = DuplicateData(format, s.api.getData(format));
                if (!copy) return ClipboardStatus::SnapshotFailed;
                s.formats.push_back({ format, std::move(copy) });
            }

            // Delayed rendering may advertise more formats. Never commit an
            // incomplete snapshot if the inventory changed while materializing.
            size_t verified = 0;
            format = 0;
            while (true)
            {
                SetLastError(ERROR_SUCCESS);
                format = s.api.enumFormats(format);
                if (!format)
                {
                    if (GetLastError() != ERROR_SUCCESS || verified != seen.size())
                        return ClipboardStatus::SnapshotFailed;
                    break;
                }
                if (std::find(seen.begin(), seen.end(), format) == seen.end()) return ClipboardStatus::SnapshotFailed;
                ++verified;
            }
        }
        catch (...) { return ClipboardStatus::SnapshotFailed; }

        // Delayed rendering can advance the sequence number during GetClipboardData.
        s.original = CurrentVersion(s.api);
        if (!s.original.sequence || s.original.owner != before.owner) return ClipboardStatus::ExternalChange;
        if (!access.Close()) return ClipboardStatus::SnapshotFailed;

        if (s.system && oleMetadata)
        {
            if (!ValidateOleFormats(s.formats)) return ClipboardStatus::UnsupportedFormat;
            if (CurrentVersion(s.api) != s.original) return ClipboardStatus::ExternalChange;
        }
        s.saved = true;
        return ClipboardStatus::Ok;
    }

    ClipboardStatus ClipboardTransaction::CheckOriginal()
    {
        auto& s = *m_state;
        if (!s.saved) return ClipboardStatus::SnapshotFailed;
        ClipboardAccess access(s.api);
        if (!access.opened) return ClipboardStatus::Busy;
        bool same = CurrentVersion(s.api) == s.original;
        if (!access.Close()) return ClipboardStatus::ReadFailed;
        return same ? ClipboardStatus::Ok : ClipboardStatus::ExternalChange;
    }

    ClipboardStatus ClipboardTransaction::PutText(std::wstring const& text)
    {
        auto& s = *m_state;
        if (!s.saved || s.temporary) return ClipboardStatus::SnapshotFailed;
        auto data = MakeText(text);
        if (!data) return ClipboardStatus::WriteFailed;
        ClipboardAccess access(s.api, s.window.hwnd);
        if (!access.opened) return ClipboardStatus::Busy;
        if (CurrentVersion(s.api) != s.original) return ClipboardStatus::ExternalChange;
        if (!s.api.empty()) return ClipboardStatus::WriteFailed;
        bool installed = s.api.setData(CF_UNICODETEXT, data.get()) != nullptr;
        if (installed) data.release();
        // Record even a failed SetClipboardData after EmptyClipboard.
        s.temporary = CurrentVersion(s.api);
        bool closed = access.Close();
        return installed && closed ? ClipboardStatus::Ok : ClipboardStatus::WriteFailed;
    }

    ClipboardStatus ClipboardTransaction::ReadCopiedText(DWORD targetProcess, std::wstring& text)
    {
        auto& s = *m_state;
        if (!s.saved || s.temporary) return ClipboardStatus::SnapshotFailed;
        ClipboardAccess access(s.api);
        if (!access.opened) return ClipboardStatus::Pending;
        auto observed = CurrentVersion(s.api);
        if (observed == s.original) return ClipboardStatus::Pending;
        DWORD ownerProcess = 0;
        if (!observed.sequence || !observed.owner ||
            !s.api.ownerProcess(observed.owner, &ownerProcess) || ownerProcess != targetProcess)
            return ClipboardStatus::ExternalChange;

        // From this point a target-owned update was observed; restore even if
        // it has no Unicode text or delayed rendering of text fails.
        ClipboardStatus status;
        try { status = ReadTextOpen(s.api, text); }
        catch (...) { status = ClipboardStatus::ReadFailed; }
        auto rendered = CurrentVersion(s.api);
        if (!rendered.sequence || rendered.owner != observed.owner)
        {
            text.clear();
            return ClipboardStatus::ExternalChange;
        }
        s.temporary = rendered;
        if (!access.Close()) return ClipboardStatus::ReadFailed;
        return status;
    }

    ClipboardStatus ClipboardTransaction::CheckTemporary()
    {
        auto& s = *m_state;
        if (!s.temporary) return ClipboardStatus::SnapshotFailed;
        ClipboardAccess access(s.api);
        if (!access.opened) return ClipboardStatus::Busy;
        bool same = s.MatchesTemporary(*s.temporary);
        if (!access.Close()) return ClipboardStatus::ReadFailed;
        return same ? ClipboardStatus::Ok : ClipboardStatus::ExternalChange;
    }

    ClipboardStatus ClipboardTransaction::Restore()
    {
        auto& s = *m_state;
        if (!s.temporary) return ClipboardStatus::Ok;
        auto expected = *s.temporary;
        s.temporary.reset();

        ClipboardAccess access(s.api, s.window.hwnd);
        // Another process may briefly hold the clipboard while pasting.
        if (s.system)
        {
            for (int attempt = 0; !access.opened && attempt < 5; ++attempt)
            {
                Sleep(15);
                access.opened = s.api.open(s.window.hwnd) != FALSE;
            }
        }
        if (!access.opened) return ClipboardStatus::RestoreFailed;

        // Compare while the clipboard is exclusively open. External writers
        // cannot slip in between this check and EmptyClipboard/SetClipboardData.
        if (!s.MatchesTemporary(expected)) return ClipboardStatus::ExternalChange;
        if (!s.api.empty()) return ClipboardStatus::RestoreFailed;

        bool success = true;
        for (auto& format : s.formats)
        {
            if (s.api.setData(format.format, format.data.get())) format.data.release();
            else success = false; // Continue restoring other formats.
        }
        bool closed = access.Close();
        return success && closed ? ClipboardStatus::Ok : ClipboardStatus::RestoreFailed;
    }

    void ClipboardTransaction::KeepCurrent()
    {
        m_state->temporary.reset();
    }

    std::wstring ClipboardHelper::GetText()
    {
        ClipboardGuard guard;
        return guard.acquired ? GetText(SystemClipboard) : std::wstring{};
    }

    bool ClipboardHelper::SetText(std::wstring const& text)
    {
        ClipboardGuard guard;
        if (!guard.acquired) return false;
        ClipboardWindow window(true);
        return window.hwnd && SetText(text, SystemClipboard, window.hwnd);
    }

    std::wstring ClipboardHelper::GetText(ClipboardApi const& api)
    {
        ClipboardAccess access(api);
        if (!access.opened) return {};
        std::wstring text;
        auto status = ReadTextOpen(api, text);
        return access.Close() && status == ClipboardStatus::Ok ? text : std::wstring{};
    }

    bool ClipboardHelper::SetText(std::wstring const& text, ClipboardApi const& api, HWND owner)
    {
        auto data = MakeText(text);
        if (!data) return false;
        ClipboardAccess access(api, owner);
        if (!access.opened) return false;
        bool success = api.empty() && api.setData(CF_UNICODETEXT, data.get()) != nullptr;
        if (success) data.release();
        bool closed = access.Close();
        return success && closed;
    }

    std::wstring ClipboardStatusMessage(ClipboardStatus status, bool russian)
    {
        switch (status)
        {
        case ClipboardStatus::Ok: return {};
        case ClipboardStatus::Busy: return russian ? L"Буфер обмена занят." : L"The clipboard is busy.";
        case ClipboardStatus::UnsupportedFormat:
            return russian ? L"Буфер содержит формат, который нельзя безопасно сохранить." : L"The clipboard contains a format that cannot be safely preserved.";
        case ClipboardStatus::ExternalChange:
            return russian ? L"Буфер обмена был изменён другим приложением. Новые данные сохранены." : L"The clipboard was changed by another application. The new data was preserved.";
        case ClipboardStatus::RestoreFailed:
            return russian ? L"Не удалось полностью восстановить исходный буфер обмена." : L"The original clipboard could not be fully restored.";
        case ClipboardStatus::SnapshotFailed:
            return russian ? L"Не удалось сохранить содержимое буфера обмена." : L"Unable to save the clipboard contents.";
        case ClipboardStatus::WriteFailed:
            return russian ? L"Не удалось записать данные в буфер обмена." : L"Unable to write clipboard data.";
        case ClipboardStatus::ReadFailed:
            return russian ? L"Не удалось прочитать данные буфера обмена." : L"Unable to read clipboard data.";
        default: return {};
        }
    }
}
