#include "pch.h"
#include "SelectionCapture.h"
#include "ClipboardHelper.h"
#include <vector>
#include <uiautomation.h>
#include <oleacc.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

namespace dTranslate::Windows
{
    static std::wstring TryGetSelectedTextViaUia(bool& editable)
    {
        std::wstring text;
        editable = false;
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool coInit = SUCCEEDED(hrCo);

        IUIAutomation* pAutomation = nullptr;
        HRESULT hr = CoCreateInstance(
            CLSID_CUIAutomation,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_IUIAutomation,
            reinterpret_cast<void**>(&pAutomation));

        if (FAILED(hr) || !pAutomation)
        {
            if (coInit) CoUninitialize();
            return text;
        }

        IUIAutomationElement* pFocused = nullptr;
        hr = pAutomation->GetFocusedElement(&pFocused);
        if (SUCCEEDED(hr) && pFocused)
        {
            BOOL password = FALSE, enabled = FALSE;
            pFocused->get_CurrentIsPassword(&password);
            pFocused->get_CurrentIsEnabled(&enabled);
            if (password || !enabled)
            {
                pFocused->Release();
                pAutomation->Release();
                if (coInit) CoUninitialize();
                return text;
            }
            bool editabilityKnown = false;
            IUIAutomationValuePattern* value = nullptr;
            if (SUCCEEDED(pFocused->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern,
                reinterpret_cast<void**>(&value))) && value)
            {
                BOOL readOnly = TRUE;
                if (SUCCEEDED(value->get_CurrentIsReadOnly(&readOnly)))
                {
                    editabilityKnown = true;
                    editable = !readOnly;
                }
                value->Release();
            }
            IUIAutomationTextPattern* pTextPattern = nullptr;
            hr = pFocused->GetCurrentPatternAs(
                UIA_TextPatternId,
                IID_IUIAutomationTextPattern,
                reinterpret_cast<void**>(&pTextPattern));

            if (SUCCEEDED(hr) && pTextPattern)
            {
                IUIAutomationTextRangeArray* pRanges = nullptr;
                hr = pTextPattern->GetSelection(&pRanges);
                if (SUCCEEDED(hr) && pRanges)
                {
                    int length = 0;
                    pRanges->get_Length(&length);
                    if (length > 0)
                    {
                        IUIAutomationTextRange* pRange = nullptr;
                        hr = pRanges->GetElement(0, &pRange);
                        if (SUCCEEDED(hr) && pRange)
                        {
                            VARIANT readOnly;
                            VariantInit(&readOnly);
                            if (SUCCEEDED(pRange->GetAttributeValue(UIA_IsReadOnlyAttributeId, &readOnly)) &&
                                readOnly.vt == VT_BOOL)
                            {
                                // Chromium can expose both value and text patterns.
                                // A range must not discard the editable value pattern.
                                editable = editable || readOnly.boolVal == VARIANT_FALSE;
                                editabilityKnown = true;
                            }
                            VariantClear(&readOnly);
                            BSTR bstr = nullptr;
                            hr = pRange->GetText(-1, &bstr);
                            if (SUCCEEDED(hr) && bstr)
                            {
                                if (SysStringLen(bstr) > 0)
                                {
                                    text = bstr;
                                }
                                SysFreeString(bstr);
                            }
                            pRange->Release();
                        }
                    }
                    pRanges->Release();
                }
                pTextPattern->Release();
            }
            // Some browser contenteditable controls expose editability through
            // MSAA instead of a ValuePattern or a usable TextPattern range.
            if (!editabilityKnown)
            {
                IUIAutomationLegacyIAccessiblePattern* legacy = nullptr;
                if (SUCCEEDED(pFocused->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,
                    IID_IUIAutomationLegacyIAccessiblePattern, reinterpret_cast<void**>(&legacy))) && legacy)
                {
                    DWORD role = 0, state = 0;
                    if (SUCCEEDED(legacy->get_CurrentRole(&role)) && SUCCEEDED(legacy->get_CurrentState(&state)))
                    {
                        editable = role == ROLE_SYSTEM_TEXT && (state & STATE_SYSTEM_FOCUSABLE) &&
                            !(state & (STATE_SYSTEM_READONLY | STATE_SYSTEM_UNAVAILABLE | STATE_SYSTEM_PROTECTED));
                    }
                    legacy->Release();
                }
            }
            pFocused->Release();
        }
        pAutomation->Release();
        if (coInit) CoUninitialize();
        return text;
    }

    static bool ReleaseHeldModifiers()
    {
        std::vector<INPUT> releases;
        auto addRelease = [&releases](WORD vk)
        {
            INPUT input = {};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = vk;
            input.ki.dwFlags = KEYEVENTF_KEYUP;
            releases.push_back(input);
        };

        // Unconditionally release Menu/Alt and Ctrl to avoid Alt-menu activation
        addRelease(VK_MENU);
        addRelease(VK_LMENU);
        addRelease(VK_RMENU);
        addRelease(VK_CONTROL);
        addRelease(VK_LCONTROL);
        addRelease(VK_RCONTROL);
        addRelease(VK_SHIFT);
        addRelease('T');

        if (GetAsyncKeyState(VK_LWIN) & 0x8000) addRelease(VK_LWIN);
        if (GetAsyncKeyState(VK_RWIN) & 0x8000) addRelease(VK_RWIN);

        if (SendInput(static_cast<UINT>(releases.size()), releases.data(), sizeof(INPUT)) != releases.size())
            return false;
        Sleep(35);
        return true;
    }

    static bool IsForegroundTarget(HWND target)
    {
        if (!target || !IsWindow(target)) return false;
        HWND root = GetAncestor(target, GA_ROOT);
        if (GetForegroundWindow() != (root ? root : target)) return false;
        if (!root || root == target) return true;
        GUITHREADINFO info{ sizeof(info) };
        DWORD thread = GetWindowThreadProcessId(target, nullptr);
        return thread && GetGUIThreadInfo(thread, &info) && info.hwndFocus == target;
    }

    bool SelectionCapture::SelectionsMatch(std::wstring_view a, std::wstring_view b)
    {
        // Windows clipboard commonly uses CRLF, while UI Automation may use LF.
        auto next = [](std::wstring_view& text)
        {
            wchar_t ch = text.front();
            text.remove_prefix(1);
            if (ch == L'\r')
            {
                if (!text.empty() && text.front() == L'\n') text.remove_prefix(1);
                return L'\n';
            }
            return ch;
        };
        while (!a.empty() && !b.empty())
            if (next(a) != next(b)) return false;
        return a.empty() && b.empty();
    }

    static bool ReadNativeEdit(HWND target, std::wstring& text, DWORD& start, DWORD& end)
    {
        DWORD_PTR length = 0, copied = 0, ignored = 0;
        if (!SendMessageTimeoutW(target, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, 100, &length) ||
            length > 1'000'000 ||
            !SendMessageTimeoutW(target, EM_GETSEL, reinterpret_cast<WPARAM>(&start),
                reinterpret_cast<LPARAM>(&end), SMTO_ABORTIFHUNG, 100, &ignored)) return false;
        text.resize(length + 1);
        if (!SendMessageTimeoutW(target, WM_GETTEXT, length + 1, reinterpret_cast<LPARAM>(text.data()),
            SMTO_ABORTIFHUNG, 100, &copied) || copied > length) return false;
        text.resize(copied);
        return start <= end && end <= text.size();
    }

    SelectionInputStatus SelectionCapture::ReplaceNativeEdit(HWND target, std::wstring const& expected,
        std::wstring const& replacement)
    {
        wchar_t name[64]{};
        if (!GetClassNameW(target, name, _countof(name)) || _wcsicmp(name, L"Edit") != 0)
            return SelectionInputStatus::NotAttempted;
        if ((GetWindowLongPtrW(target, GWL_STYLE) & (ES_READONLY | ES_PASSWORD)) ||
            !IsWindowEnabled(target)) return SelectionInputStatus::SelectionChanged;
        DWORD start = 0, end = 0;
        std::wstring before;
        if (!ReadNativeEdit(target, before, start, end) || start == end ||
            !SelectionsMatch(std::wstring_view(before).substr(start, end - start), expected))
            return SelectionInputStatus::SelectionChanged;
        auto desired = before.substr(0, start) + replacement + before.substr(end);
        DWORD_PTR ignored = 0;
        if (!SendMessageTimeoutW(target, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(replacement.c_str()),
            SMTO_ABORTIFHUNG, 100, &ignored)) return SelectionInputStatus::InputFailed;
        std::wstring after;
        if (!ReadNativeEdit(target, after, start, end) || !SelectionsMatch(after, desired))
            return SelectionInputStatus::InputFailed;
        return SelectionInputStatus::Dispatched;
    }

    SelectionCaptureResult SelectionCapture::InspectSelection()
    {
        SelectionCaptureResult result;

        // 1. Capture the currently active window and focused control before focus moves
        HWND fg = ::GetForegroundWindow();
        DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        GUITHREADINFO gti = { sizeof(gti) };
        if (fgThread && GetGUIThreadInfo(fgThread, &gti) && gti.hwndFocus && ::IsWindow(gti.hwndFocus))
        {
            result.targetHwnd = gti.hwndFocus;
        }
        else
        {
            result.targetHwnd = fg;
        }

        // 2. Preferred Path: Windows UI Automation (direct selection extraction without clipboard)
        bool editable = false;
        std::wstring uiaText = TryGetSelectedTextViaUia(editable);
        result.editableTarget = editable;
        if (!uiaText.empty())
        {
            result.text = uiaText;
            result.hasSelection = editable;
            return result;
        }

        // 2B. Direct Win32 Edit control check (zero-flicker, non-clipboard)
        if (result.targetHwnd && ::IsWindow(result.targetHwnd))
        {
            wchar_t className[64]{};
            GetClassNameW(result.targetHwnd, className, _countof(className));
            bool isEdit = _wcsicmp(className, L"Edit") == 0 || _wcsnicmp(className, L"RichEdit", 8) == 0;
            if (!isEdit) return result;
            auto style = GetWindowLongPtrW(result.targetHwnd, GWL_STYLE);
            if (style & ES_PASSWORD) return result;
            result.editableTarget = !(style & ES_READONLY) && IsWindowEnabled(result.targetHwnd);
            DWORD start = 0, end = 0;
            DWORD_PTR res = 0;
            if (SendMessageTimeoutW(result.targetHwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end), SMTO_ABORTIFHUNG, 50, &res) && end > start)
            {
                DWORD_PTR length = 0;
                if (!SendMessageTimeoutW(result.targetHwnd, WM_GETTEXTLENGTH, 0, 0, SMTO_ABORTIFHUNG, 50, &length)) return result;
                int len = static_cast<int>(length);
                if (len > 0 && static_cast<int>(end) <= len + 1)
                {
                    std::wstring full(len + 1, L'\0');
                    DWORD_PTR copied = 0;
                    if (!SendMessageTimeoutW(result.targetHwnd, WM_GETTEXT, len + 1, reinterpret_cast<LPARAM>(full.data()), SMTO_ABORTIFHUNG, 50, &copied)) return result;
                    full.resize(len);
                    if (start < full.size() && end <= full.size())
                    {
                        result.text = full.substr(start, end - start);
                        result.hasSelection = result.editableTarget;
                        return result;
                    }
                }
            }
        }

        return result;
    }

    SelectionCaptureResult SelectionCapture::CaptureSelectedText(bool restoreClipboard, bool forceClipboard)
    {
        auto result = InspectSelection();
        if ((!forceClipboard && !result.text.empty()) || !result.targetHwnd) return result;
        result.text.clear();
        result.hasSelection = false;

        // 3. Fallback: preserve the clipboard and observe a new target-owned copy.
        ClipboardTransaction transaction;
        result.clipboardStatus = transaction.Save();
        if (result.clipboardStatus != ClipboardStatus::Ok) return result;

        if (!ReleaseHeldModifiers())
        {
            result.inputStatus = SelectionInputStatus::InputFailed;
            return result;
        }
        if (!IsForegroundTarget(result.targetHwnd))
        {
            result.inputStatus = SelectionInputStatus::FocusFailed;
            return result;
        }
        result.clipboardStatus = transaction.CheckOriginal();
        if (result.clipboardStatus != ClipboardStatus::Ok) return result;

        DWORD targetProcess = 0;
        if (!GetWindowThreadProcessId(result.targetHwnd, &targetProcess))
        {
            result.inputStatus = SelectionInputStatus::InvalidTarget;
            return result;
        }

        auto sent = SendShortcut('C');
        result.inputStatus = sent == 4 ? SelectionInputStatus::Dispatched : SelectionInputStatus::InputFailed;
        if (sent < 2) return result;

        std::wstring selectedText;
        ClipboardStatus read = ClipboardStatus::Pending;
        for (int i = 0; i < 20; ++i)
        {
            read = transaction.ReadCopiedText(targetProcess, selectedText);
            if (read != ClipboardStatus::Pending) break;
            Sleep(12);
        }

        result.clipboardStatus = read == ClipboardStatus::Pending ? ClipboardStatus::NoText : read;
        if (restoreClipboard)
        {
            auto restored = transaction.Restore();
            if (restored != ClipboardStatus::Ok) result.clipboardStatus = restored;
        }
        else
        {
            transaction.KeepCurrent();
        }

        if (sent == 4 && read == ClipboardStatus::Ok)
        {
            result.text = std::move(selectedText);
            auto verified = InspectSelection();
            result.hasSelection = result.clipboardStatus == ClipboardStatus::Ok && verified.editableTarget && verified.targetHwnd == result.targetHwnd && (forceClipboard || verified.text.empty() || SelectionsMatch(verified.text, result.text));
        }
        return result;
    }

    SelectionReplaceResult SelectionCapture::ReplaceSelectionDetailed(HWND targetHwnd, std::wstring const& replacementText, std::wstring const& expectedSelection)
    {
        SelectionReplaceResult result;
        if (!targetHwnd || !IsWindow(targetHwnd) || replacementText.empty())
        {
            result.inputStatus = SelectionInputStatus::InvalidTarget;
            return result;
        }

        HWND root = GetAncestor(targetHwnd, GA_ROOT);
        SetForegroundWindow(root ? root : targetHwnd);
        DWORD targetThread = GetWindowThreadProcessId(targetHwnd, nullptr);
        DWORD currentThread = GetCurrentThreadId();
        if (targetThread && targetThread != currentThread && GetForegroundWindow() == root &&
            AttachThreadInput(currentThread, targetThread, TRUE))
        {
            SetFocus(targetHwnd);
            AttachThreadInput(currentThread, targetThread, FALSE);
        }
        else if (targetThread == currentThread) SetFocus(targetHwnd);
        Sleep(60);
        if (!IsForegroundTarget(targetHwnd))
        {
            result.inputStatus = SelectionInputStatus::FocusFailed;
            return result;
        }
        if (!ReleaseHeldModifiers())
        {
            result.inputStatus = SelectionInputStatus::InputFailed;
            return result;
        }
        if (!IsForegroundTarget(targetHwnd))
        {
            result.inputStatus = SelectionInputStatus::FocusFailed;
            return result;
        }

        if (!expectedSelection.empty())
        {
            auto current = InspectSelection();
            if (current.editableTarget && current.targetHwnd == targetHwnd &&
                (current.text.empty() || !SelectionsMatch(current.text, expectedSelection)))
            {
                current = CaptureSelectedText(true, true);
                if (current.clipboardStatus != ClipboardStatus::Ok)
                {
                    result.clipboardStatus = current.clipboardStatus;
                    return result;
                }
            }
            if (!current.hasSelection || current.targetHwnd != targetHwnd || !SelectionsMatch(current.text, expectedSelection))
            {
                result.inputStatus = SelectionInputStatus::SelectionChanged;
                return result;
            }
        }

        if (!expectedSelection.empty())
        {
            auto direct = ReplaceNativeEdit(targetHwnd, expectedSelection, replacementText);
            if (direct != SelectionInputStatus::NotAttempted)
            {
                result.inputStatus = direct;
                return result;
            }
        }

        ClipboardTransaction transaction;
        result.clipboardStatus = transaction.Save();
        if (result.clipboardStatus != ClipboardStatus::Ok) return result;
        result.clipboardStatus = transaction.PutText(replacementText);
        if (result.clipboardStatus == ClipboardStatus::Ok)
        {
            result.clipboardStatus = transaction.CheckTemporary();
            if (result.clipboardStatus == ClipboardStatus::Ok)
            {
                if (!IsForegroundTarget(targetHwnd))
                {
                    result.inputStatus = SelectionInputStatus::FocusFailed;
                }
                else
                {
                    auto sent = SendShortcut('V');
                    result.inputStatus = sent == 4 ? SelectionInputStatus::Dispatched : SelectionInputStatus::InputFailed;
                    // SendInput confirms queueing, not paste completion. Give the
                    // target its existing bounded processing window before restore.
                    if (sent >= 2) Sleep(120);
                }
            }
        }

        auto restored = transaction.Restore();
        if (restored != ClipboardStatus::Ok) result.clipboardStatus = restored;
        return result;
    }

    bool SelectionCapture::ReplaceSelection(HWND targetHwnd, std::wstring const& replacementText)
    {
        return ReplaceSelectionDetailed(targetHwnd, replacementText).DispatchedAndRestored();
    }

    UINT SelectionCapture::SendShortcut(WORD key, decltype(&::SendInput) send)
    {
        INPUT inputs[4]{};
        for (auto& input : inputs) input.type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_CONTROL;
        inputs[1].ki.wVk = key;
        inputs[2].ki.wVk = key;
        inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
        inputs[3].ki.wVk = VK_CONTROL;
        inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
        UINT count = send(4, inputs, sizeof(INPUT));
        if (count > 0 && count < 4)
        {
            // A partial submission may leave Ctrl or the letter down.
            if (send(2, inputs + 2, sizeof(INPUT)) != 2)
                OutputDebugStringW(L"[dTran] Unable to release partially dispatched shortcut.\n");
        }
        return count;
    }

    std::wstring SelectionInputMessage(SelectionInputStatus status, bool russian)
    {
        switch (status)
        {
        case SelectionInputStatus::InvalidTarget:
            return russian ? L"Исходное окно недоступно." : L"The source window is unavailable.";
        case SelectionInputStatus::FocusFailed:
            return russian ? L"Не удалось вернуть фокус исходному окну." : L"Unable to focus the source window.";
        case SelectionInputStatus::SelectionChanged:
            return russian ? L"Исходное выделение изменилось или поле недоступно для редактирования." : L"The original selection changed or is no longer editable.";
        case SelectionInputStatus::InputFailed:
            return russian ? L"Не удалось отправить все события клавиатуры." : L"Unable to dispatch all keyboard events.";
        default: return {};
        }
    }
}
