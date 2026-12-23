#pragma once

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include "../Storage/LocalizationManager.h"

namespace dTranslate::UI
{
    inline winrt::Microsoft::UI::Xaml::Controls::ContentDialog CreateClearHistoryDialog(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& root)
    {
        using namespace winrt;
        using namespace Microsoft::UI::Xaml;
        using namespace Microsoft::UI::Xaml::Controls;

        auto const& loc = Storage::LocalizationManager::Instance();
        ContentDialog dialog;
        dialog.XamlRoot(root.XamlRoot());
        dialog.RequestedTheme(root.RequestedTheme());
        dialog.Title(box_value(hstring(loc.Get(L"HistoryClearConfirm"))));
        dialog.Content(box_value(hstring(loc.Get(L"HistoryClearWarning"))));
        dialog.PrimaryButtonText(hstring(loc.Get(L"HistoryClear")));
        dialog.CloseButtonText(hstring(loc.Get(L"OcrBtnCancel")));
        dialog.DefaultButton(ContentDialogButton::Close);
        return dialog;
    }
}
