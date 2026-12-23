#pragma once

#include "QuickPopupWindow.g.h"
#include <windows.h>
#include <string>
#include <vector>
#include "../../Storage/HistoryManager.h"
#include "../../Translation/TranslationTypes.h"

namespace winrt::dTranslate::implementation
{
    struct QuickPopupWindow : QuickPopupWindowT<QuickPopupWindow>
    {
        QuickPopupWindow();
        ~QuickPopupWindow();

        void SetSelectedText(winrt::hstring const& text);
        void SetSelectedTextWithContext(winrt::hstring const& text, HWND sourceHwnd, bool hasSelection, bool fromClipboard = false);
        void OnScreenSnippingOcr();
        std::wstring GetSourceLangCode();

    private:
        winrt::Microsoft::UI::Xaml::Controls::ContentDialog m_clearHistoryDialog{ nullptr };
        winrt::fire_and_forget ConfirmClearHistory();
        int m_selectedServiceIndex{ 0 };
        int m_defaultServiceIndex{ 0 };
        std::vector<std::wstring> m_sourceLangCodes;
        std::vector<std::wstring> m_targetLangCodes;
        std::wstring m_lastDetectedSourceLang;

        ::dTranslate::Translation::TranslationRequestState m_translationState;
        bool m_resultIsTranslation{ false };
        std::vector<::dTranslate::Translation::TranslationResult> m_results;
        void DisplaySelectedResult();
        void InvalidateTranslation();
        void HidePopup();
        HWND m_sourceHwnd{ nullptr };
        bool m_hasSelectionContext{ false };
        std::wstring m_originalSelection;
        bool m_inHistoryMode{ false };
        bool m_hasShownDeepLNotice{ false };
        std::vector<::dTranslate::Storage::HistoryItem> m_currentHistoryItems;

        bool m_wideLayout{ false };
        UINT m_minimumDpi{ 96 };
        void UpdateAdaptiveLayout();
        void InvokeTranslationAction();
        void UpdateTranslationAction();
        void SetupEventHandlers();
        void PopulateLanguagesForService(int serviceId);
        void OnTranslateAsync();
        void TranslateClipboardInput();
        void OnSwapLanguages();
        void SelectService(int serviceId, bool retranslate = true);
        HWND m_hwnd{ nullptr };
        void UpdateTitleBarColors(bool isDark);
        void ApplyTheme(std::wstring const& themeName);
        void CopyTextToClipboard(winrt::hstring const& text);
        void OnSpeakSource();
        void OnSpeakResult();
        void OnReplaceSourceText();
        void OnRestoreDefaultLanguages();
        void ToggleHistoryView();
        void RefreshHistory();
        void ApplyLocalization();
        void UpdateCharCount();
        std::wstring GetTargetLangCode();
    };
}

namespace winrt::dTranslate::factory_implementation
{
    struct QuickPopupWindow : QuickPopupWindowT<QuickPopupWindow, implementation::QuickPopupWindow>
    {
    };
}
