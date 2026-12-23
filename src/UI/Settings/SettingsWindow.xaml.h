#pragma once

#include "SettingsWindow.g.h"
#include <string>
#include "../Storage/SettingsManager.h"

namespace winrt::dTranslate::implementation
{
    struct SettingsWindow : SettingsWindowT<SettingsWindow>
    {
        SettingsWindow();
        ~SettingsWindow();

    private:
        winrt::Microsoft::UI::Xaml::Controls::ContentDialog m_clearHistoryDialog{ nullptr };
        winrt::fire_and_forget ConfirmClearHistory();
        HWND m_hwnd{ nullptr };
        bool m_isLoadingSettings{ false };
        bool m_closed{ false };
        void UpdateTitleBarColors(bool isDark);
        void UpdateAutoStartStatus(::dTranslate::Storage::WindowsStartupState state);
        void LoadSettings();
        void SetupEventHandlers();
        void PopulateLanguageDropdowns();
        void ApplyTheme(std::wstring const& themeName);
        void ApplyLocalization();
        bool SaveSettings();
        bool m_closeApproved{ false };
    };
}

namespace winrt::dTranslate::factory_implementation
{
    struct SettingsWindow : SettingsWindowT<SettingsWindow, implementation::SettingsWindow>
    {
    };
}
