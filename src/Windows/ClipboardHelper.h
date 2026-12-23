#pragma once
#include <string>
#include <memory>
#include <windows.h>

namespace dTranslate::Windows
{
    struct ClipboardApi
    {
        decltype(&::OpenClipboard) open;
        decltype(&::CloseClipboard) close;
        decltype(&::EmptyClipboard) empty;
        decltype(&::GetClipboardData) getData;
        decltype(&::SetClipboardData) setData;
        decltype(&::EnumClipboardFormats) enumFormats{ nullptr };
        decltype(&::GetClipboardSequenceNumber) sequence{ nullptr };
        decltype(&::GetClipboardOwner) getOwner{ nullptr };
        decltype(&::GetClipboardFormatNameW) formatName{ nullptr };
        decltype(&::IsClipboardFormatAvailable) available{ nullptr };
        decltype(&::GetWindowThreadProcessId) ownerProcess{ nullptr };
    };

    enum class ClipboardStatus
    {
        Ok, Busy, SnapshotFailed, UnsupportedFormat, ExternalChange,
        Pending, NoText, ReadFailed, WriteFailed, RestoreFailed
    };

    // One exclusive application-level temporary clipboard operation.
    // No Win32 clipboard handle stays open while input is dispatched or awaited.
    class ClipboardTransaction
    {
    public:
        ClipboardTransaction();
        ClipboardTransaction(ClipboardApi const& api, HWND owner);
        ~ClipboardTransaction();
        ClipboardTransaction(ClipboardTransaction const&) = delete;
        ClipboardTransaction& operator=(ClipboardTransaction const&) = delete;

        ClipboardStatus Save();
        ClipboardStatus CheckOriginal();
        ClipboardStatus PutText(std::wstring const& text);
        ClipboardStatus ReadCopiedText(DWORD targetProcess, std::wstring& text);
        ClipboardStatus CheckTemporary();
        ClipboardStatus Restore();
        void KeepCurrent();

    private:
        struct State;
        std::unique_ptr<State> m_state;
    };

    class ClipboardHelper
    {
    public:
        static std::wstring GetText();
        static bool SetText(std::wstring const& text);
        static std::wstring GetText(ClipboardApi const& api);
        static bool SetText(std::wstring const& text, ClipboardApi const& api, HWND owner = nullptr);
    };

    std::wstring ClipboardStatusMessage(ClipboardStatus status, bool russian);
}
