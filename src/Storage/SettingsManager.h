#pragma once
#include <string>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <cstdint>

#include <winrt/Windows.Foundation.h>

namespace dTranslate::Storage
{
    enum class WindowsStartupState : uint32_t
    {
        Disabled = 0,
        DisabledByUser = 1,
        Enabled = 2,
        DisabledByPolicy = 3,
        EnabledByPolicy = 4,
        ErrorOrUnavailable = 5
    };

    struct AppSettings
    {
        std::wstring sourceLanguage{ L"auto" };
        std::wstring targetLanguage{ L"ru" };
        int primaryService{ 0 }; // 0 = Google, 1 = Yandex, 2 = DeepL
        std::wstring theme{ L"System" }; // System, Light, Dark
        std::wstring appLanguage{ L"en" }; // "en" or "ru"
        bool autoStart{ false };
        bool closeToTray{ true };
        std::wstring translateSelectedHotkey{ L"Ctrl+Alt+T" };
        std::wstring ocrHotkey{ L"Ctrl+Alt+O" };
        bool compareTranslations{ false };
        bool saveHistory{ true };
        bool enableExperimentalDeepL{ true }; // Feature flag: allow disabling DeepL experimental provider

        // QuickPopup size in device-independent pixels (96 DPI).
        int quickPopupWidth{ 460 };
        int quickPopupHeight{ 460 };
    };

    using SettingsObserver = std::function<void(AppSettings const&)>;

    class SettingsManager
    {
    public:
        static SettingsManager& Instance();
        explicit SettingsManager(std::filesystem::path settingsFile);

        AppSettings GetSettings() const;
        bool UpdateSettings(AppSettings const& newSettings);
        void UpdateAutoStart(bool enabled);
        bool Save();
        void Load();

        void RegisterObserver(uintptr_t key, SettingsObserver observer);
        void UnregisterObserver(uintptr_t key);

        static std::filesystem::path GetAppDataPath();
        static WindowsStartupState GetStartupTaskState();
        static bool IsStartWithWindowsEnabled();
        static winrt::Windows::Foundation::IAsyncOperation<uint32_t> SetStartWithWindowsAsync(bool enable);
        static bool SetStartWithWindows(bool enable, WindowsStartupState* outActualState = nullptr);
        static bool IsPackagedProcess();
        static void CleanupStaleRegistryEntries();
        static std::wstring DetectDefaultSystemLanguage();

    private:
        SettingsManager();
        std::filesystem::path m_settingsFile;
        AppSettings m_settings;
        std::map<uintptr_t, SettingsObserver> m_observers;
        mutable std::mutex m_stateMutex;
        std::mutex m_fileMutex;
        uint64_t m_revision{ 0 };
        uint64_t m_savedRevision{ 0 };
    };
}
