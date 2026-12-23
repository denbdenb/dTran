#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include "ClipboardHelper.h"

namespace dTranslate::Windows
{
    enum class SelectionInputStatus { NotAttempted, InvalidTarget, FocusFailed, SelectionChanged, InputFailed, Dispatched };

    struct SelectionCaptureResult
    {
        std::wstring text;
        HWND targetHwnd{ nullptr };
        bool hasSelection{ false };
        bool editableTarget{ false };
        SelectionInputStatus inputStatus{ SelectionInputStatus::NotAttempted };
        ClipboardStatus clipboardStatus{ ClipboardStatus::Ok };
    };

    struct SelectionReplaceResult
    {
        SelectionInputStatus inputStatus{ SelectionInputStatus::NotAttempted };
        ClipboardStatus clipboardStatus{ ClipboardStatus::Ok };

        // SendInput confirms dispatch only; the target application may reject the paste.
        bool DispatchedAndRestored() const
        {
            return inputStatus == SelectionInputStatus::Dispatched && clipboardStatus == ClipboardStatus::Ok;
        }
    };

    class SelectionCapture
    {
    public:
        static bool SelectionsMatch(std::wstring_view a, std::wstring_view b);
        static SelectionInputStatus ReplaceNativeEdit(HWND target, std::wstring const& expected, std::wstring const& replacement);
        static SelectionCaptureResult InspectSelection();
        static SelectionCaptureResult CaptureSelectedText(bool restoreClipboard = true, bool forceClipboard = false);
        static SelectionReplaceResult ReplaceSelectionDetailed(HWND targetHwnd, std::wstring const& replacementText, std::wstring const& expectedSelection = {});
        static bool ReplaceSelection(HWND targetHwnd, std::wstring const& replacementText);
        static UINT SendShortcut(WORD key, decltype(&::SendInput) send = ::SendInput);
    };

    std::wstring SelectionInputMessage(SelectionInputStatus status, bool russian);
}
