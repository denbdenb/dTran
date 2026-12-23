#include "pch.h"
#include "SettingsManager.h"
#include "LocalizationManager.h"
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <string_view>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.ApplicationModel.h>
#include <appmodel.h>
#include <shlobj.h>
#include <windows.h>

namespace dTranslate::Storage
{
    using namespace winrt::Windows::Data::Json;

    bool SettingsManager::IsPackagedProcess()
    {
        UINT32 len = 0;
        return GetCurrentPackageFullName(&len, nullptr) != APPMODEL_ERROR_NO_PACKAGE;
    }

    SettingsManager& SettingsManager::Instance()
    {
#ifdef DTRAN_TEST_RUNNER
        static SettingsManager instance(GetAppDataPath() / L"settings.json");
#else
        static SettingsManager instance;
#endif
        return instance;
    }

    std::wstring SettingsManager::DetectDefaultSystemLanguage()
    {
        ULONG numLanguages = 0;
        ULONG bufferSize = 0;
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLanguages, nullptr, &bufferSize) && bufferSize > 0)
        {
            std::vector<wchar_t> buffer(bufferSize);
            if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLanguages, buffer.data(), &bufferSize))
            {
                const wchar_t* p = buffer.data();
                for (ULONG i = 0; i < numLanguages && *p; ++i)
                {
                    std::wstring_view tag(p);
                    p += tag.length() + 1;

                    // Skip Traditional Chinese tags so next preferred language can be evaluated
                    if (tag.starts_with(L"zh-Hant") || tag.starts_with(L"zh-TW") || tag.starts_with(L"zh-HK") || tag.starts_with(L"zh-MO"))
                    {
                        continue;
                    }

                    if (tag.starts_with(L"zh-Hans") || tag.starts_with(L"zh-CN") || tag.starts_with(L"zh-SG") || tag.starts_with(L"zh-CHS"))
                    {
                        return L"zh-Hans";
                    }
                    if (tag.starts_with(L"ru")) return L"ru";
                    if (tag.starts_with(L"es")) return L"es";
                    if (tag.starts_with(L"de")) return L"de";
                    if (tag.starts_with(L"fr")) return L"fr";
                    if (tag.starts_with(L"pt")) return L"pt-BR";
                    if (tag.starts_with(L"it")) return L"it";
                    if (tag.starts_with(L"ja")) return L"ja";
                    if (tag.starts_with(L"ko")) return L"ko";
                    if (tag.starts_with(L"en")) return L"en";
                }
            }
        }

        // Fallback: GetUserDefaultUILanguage()
        LANGID langId = GetUserDefaultUILanguage();
        switch (PRIMARYLANGID(langId))
        {
        case LANG_RUSSIAN: return L"ru";
        case LANG_SPANISH: return L"es";
        case LANG_GERMAN: return L"de";
        case LANG_FRENCH: return L"fr";
        case LANG_PORTUGUESE: return L"pt-BR";
        case LANG_ITALIAN: return L"it";
        case LANG_JAPANESE: return L"ja";
        case LANG_KOREAN: return L"ko";
        case LANG_CHINESE:
            if (SUBLANGID(langId) == SUBLANG_CHINESE_SIMPLIFIED || SUBLANGID(langId) == SUBLANG_CHINESE_SINGAPORE)
            {
                return L"zh-Hans";
            }
            break;
        default:
            break;
        }

        return L"en";
    }

    SettingsManager::SettingsManager()
        : SettingsManager(GetAppDataPath() / L"settings.json")
    {
        CleanupStaleRegistryEntries();
        // Synchronize in-memory setting with real Windows startup registration
        m_settings.autoStart = IsStartWithWindowsEnabled();
    }

    SettingsManager::SettingsManager(std::filesystem::path settingsFile)
        : m_settingsFile(std::move(settingsFile))
    {
        m_settings.appLanguage = DetectDefaultSystemLanguage();
        Load();
    }

    std::filesystem::path SettingsManager::GetAppDataPath()
    {
#ifdef DTRAN_TEST_RUNNER
        wchar_t testPath[MAX_PATH]{};
        auto length = GetEnvironmentVariableW(L"DTRAN_TEST_STORAGE", testPath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) throw std::runtime_error("Isolated test storage required");
        return std::filesystem::path(testPath);
#else
        wchar_t localAppData[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData)))
        {
            std::filesystem::path p(localAppData);
            p /= L"dTranslate";
            std::filesystem::create_directories(p);
            return p;
        }
        return std::filesystem::current_path();
#endif
    }

    void SettingsManager::CleanupStaleRegistryEntries()
    {
        if (IsPackagedProcess())
        {
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
            {
                RegDeleteValueW(hKey, L"dTranslate");
                RegCloseKey(hKey);
            }
        }
    }

    WindowsStartupState SettingsManager::GetStartupTaskState()
    {
        if (IsPackagedProcess())
        {
            try
            {
                auto task = winrt::Windows::ApplicationModel::StartupTask::GetAsync(L"dTranStartupTask").get();
                if (!task)
                {
                    return WindowsStartupState::ErrorOrUnavailable;
                }
                return static_cast<WindowsStartupState>(task.State());
            }
            catch (...)
            {
                return WindowsStartupState::ErrorOrUnavailable;
            }
        }

        // Unpackaged fallback
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
        {
            DWORD type = 0;
            wchar_t val[MAX_PATH] = {};
            DWORD size = sizeof(val);
            LONG res = RegQueryValueExW(hKey, L"dTranslate", nullptr, &type, reinterpret_cast<LPBYTE>(val), &size);
            RegCloseKey(hKey);
            return (res == ERROR_SUCCESS) ? WindowsStartupState::Enabled : WindowsStartupState::Disabled;
        }
        return WindowsStartupState::Disabled;
    }

    bool SettingsManager::IsStartWithWindowsEnabled()
    {
        auto state = GetStartupTaskState();
        return (state == WindowsStartupState::Enabled || state == WindowsStartupState::EnabledByPolicy);
    }

    winrt::Windows::Foundation::IAsyncOperation<uint32_t> SettingsManager::SetStartWithWindowsAsync(bool enable)
    {
        CleanupStaleRegistryEntries();

        if (IsPackagedProcess())
        {
            try
            {
                auto task = co_await winrt::Windows::ApplicationModel::StartupTask::GetAsync(L"dTranStartupTask");
                if (!task)
                {
                    co_return static_cast<uint32_t>(WindowsStartupState::ErrorOrUnavailable);
                }

                if (enable)
                {
                    auto state = task.State();
                    if (state != winrt::Windows::ApplicationModel::StartupTaskState::Enabled &&
                        state != winrt::Windows::ApplicationModel::StartupTaskState::EnabledByPolicy)
                    {
                        state = co_await task.RequestEnableAsync();
                    }
                    co_return static_cast<uint32_t>(state);
                }
                else
                {
                    task.Disable();
                    auto state = task.State();
                    co_return static_cast<uint32_t>(state);
                }
            }
            catch (...)
            {
                co_return static_cast<uint32_t>(WindowsStartupState::ErrorOrUnavailable);
            }
        }

        // Unpackaged fallback
        HKEY hKey = nullptr;
        LONG res = RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0,
            KEY_SET_VALUE | KEY_QUERY_VALUE,
            &hKey);

        if (res != ERROR_SUCCESS)
        {
            co_return static_cast<uint32_t>(WindowsStartupState::ErrorOrUnavailable);
        }

        if (enable)
        {
            wchar_t exePath[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            std::wstring cmd = L"\"" + std::wstring(exePath) + L"\" --startup";
            res = RegSetValueExW(
                hKey,
                L"dTranslate",
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(cmd.c_str()),
                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(hKey);
            co_return (res == ERROR_SUCCESS) ? static_cast<uint32_t>(WindowsStartupState::Enabled) : static_cast<uint32_t>(WindowsStartupState::ErrorOrUnavailable);
        }
        else
        {
            res = RegDeleteValueW(hKey, L"dTranslate");
            RegCloseKey(hKey);
            co_return static_cast<uint32_t>(WindowsStartupState::Disabled);
        }
    }

    bool SettingsManager::SetStartWithWindows(bool enable, WindowsStartupState* outActualState)
    {
        try
        {
            auto op = SetStartWithWindowsAsync(enable);
            auto state = static_cast<WindowsStartupState>(op.get());
            if (outActualState) *outActualState = state;
            bool ok = (state == WindowsStartupState::Enabled || state == WindowsStartupState::EnabledByPolicy ||
                      (!enable && state == WindowsStartupState::Disabled));
            auto& inst = Instance();
            inst.UpdateAutoStart(state == WindowsStartupState::Enabled || state == WindowsStartupState::EnabledByPolicy);
            return ok;
        }
        catch (...)
        {
            if (outActualState) *outActualState = WindowsStartupState::ErrorOrUnavailable;
            return false;
        }
    }

    AppSettings SettingsManager::GetSettings() const
    {
        std::lock_guard lock(m_stateMutex);
        return m_settings;
    }

    void SettingsManager::RegisterObserver(uintptr_t key, SettingsObserver observer)
    {
        std::lock_guard lock(m_stateMutex);
        m_observers[key] = std::move(observer);
    }

    void SettingsManager::UnregisterObserver(uintptr_t key)
    {
        std::lock_guard lock(m_stateMutex);
        m_observers.erase(key);
    }

    bool SettingsManager::UpdateSettings(AppSettings const& newSettings)
    {
        auto snapshot = newSettings;
        if (snapshot.theme != L"Light" && snapshot.theme != L"Dark") snapshot.theme = L"System";
        if (snapshot.primaryService < 0 || snapshot.primaryService > (snapshot.enableExperimentalDeepL ? 2 : 1)) snapshot.primaryService = 0;
        std::map<uintptr_t, SettingsObserver> observers;
        AppSettings previous;
        uint64_t revision;
        {
            std::lock_guard lock(m_stateMutex);
            previous = m_settings;
            m_settings = snapshot;
            revision = ++m_revision;
            observers = m_observers;
        }
        if (!Save())
        {
            std::lock_guard lock(m_stateMutex);
            if (m_revision == revision)
            {
                m_settings = std::move(previous);
                ++m_revision;
            }
            return false;
        }
        for (auto const& [key, cb] : observers)
        {
            if (cb) cb(snapshot);
        }
        return true;
    }

    void SettingsManager::UpdateAutoStart(bool enabled)
    {
        AppSettings snapshot;
        std::map<uintptr_t, SettingsObserver> observers;
        {
            std::lock_guard lock(m_stateMutex);
            m_settings.autoStart = enabled;
            ++m_revision;
            snapshot = m_settings;
            observers = m_observers;
        }
        Save();
        for (auto const& [key, cb] : observers)
        {
            if (cb) cb(snapshot);
        }
    }

    bool SettingsManager::Save()
    {
        std::lock_guard fileLock(m_fileMutex);
        try
        {
            AppSettings settings;
            uint64_t revision;
            {
                std::lock_guard lock(m_stateMutex);
                settings = m_settings;
                revision = m_revision;
            }
            auto const& path = m_settingsFile;
            JsonObject root;
            root.SetNamedValue(L"sourceLanguage", JsonValue::CreateStringValue(settings.sourceLanguage));
            root.SetNamedValue(L"targetLanguage", JsonValue::CreateStringValue(settings.targetLanguage));
            root.SetNamedValue(L"primaryService", JsonValue::CreateNumberValue(settings.primaryService));
            root.SetNamedValue(L"theme", JsonValue::CreateStringValue(settings.theme));
            root.SetNamedValue(L"appLanguage", JsonValue::CreateStringValue(settings.appLanguage));
            root.SetNamedValue(L"autoStart", JsonValue::CreateBooleanValue(settings.autoStart));
            root.SetNamedValue(L"closeToTray", JsonValue::CreateBooleanValue(settings.closeToTray));
            root.SetNamedValue(L"translateSelectedHotkey", JsonValue::CreateStringValue(settings.translateSelectedHotkey));
            root.SetNamedValue(L"ocrHotkey", JsonValue::CreateStringValue(settings.ocrHotkey));
            root.SetNamedValue(L"compareTranslations", JsonValue::CreateBooleanValue(settings.compareTranslations));
            root.SetNamedValue(L"saveHistory", JsonValue::CreateBooleanValue(settings.saveHistory));
            root.SetNamedValue(L"enableExperimentalDeepL", JsonValue::CreateBooleanValue(settings.enableExperimentalDeepL));
            root.SetNamedValue(L"quickPopupWidth", JsonValue::CreateNumberValue(settings.quickPopupWidth));
            root.SetNamedValue(L"quickPopupHeight", JsonValue::CreateNumberValue(settings.quickPopupHeight));

            auto jsonStr = winrt::to_string(root.Stringify());
            auto temporaryPath = path;
            temporaryPath += L".tmp";
            std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
            file << jsonStr;
            file.close();
            if (!file || !MoveFileExW(temporaryPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                std::error_code ignored;
                std::filesystem::remove(temporaryPath, ignored);
                OutputDebugStringW(L"[dTran] Failed to save SettingsManager.\n");
                return false;
            }
            std::lock_guard lock(m_stateMutex);
            m_savedRevision = revision;
            return true;
        }
        catch (...)
        {
            OutputDebugStringW(L"[dTran] Failed to save SettingsManager.\n");
            return false;
        }
    }

    void SettingsManager::Load()
    {
        std::lock_guard fileLock(m_fileMutex);
        AppSettings settings;
        uint64_t revision;
        {
            std::lock_guard lock(m_stateMutex);
            settings = m_settings;
            revision = m_revision;
            if (revision != m_savedRevision) return; // Never reload over unsaved changes.
        }
        try
        {
            auto const& path = m_settingsFile;
            if (!std::filesystem::exists(path))
            {
                return;
            }

            std::ifstream file(path, std::ios::binary);
            if (!file.is_open())
            {
                return;
            }

            std::stringstream buffer;
            buffer << file.rdbuf();
            auto jsonStr = buffer.str();
            if (jsonStr.empty()) return;

            JsonObject root;
            if (JsonObject::TryParse(winrt::to_hstring(jsonStr), root))
            {
                if (root.HasKey(L"sourceLanguage"))
                    settings.sourceLanguage = root.GetNamedString(L"sourceLanguage").c_str();
                if (root.HasKey(L"targetLanguage"))
                    settings.targetLanguage = root.GetNamedString(L"targetLanguage").c_str();
                if (root.HasKey(L"primaryService"))
                    settings.primaryService = static_cast<int>(root.GetNamedNumber(L"primaryService"));
                if (root.HasKey(L"theme"))
                    settings.theme = root.GetNamedString(L"theme").c_str();
                if (root.HasKey(L"appLanguage"))
                {
                    std::wstring loadedLang = root.GetNamedString(L"appLanguage").c_str();
                    if (LocalizationManager::IsValidLanguage(loadedLang))
                    {
                        settings.appLanguage = loadedLang;
                    }
                }
                if (root.HasKey(L"autoStart"))
                    settings.autoStart = root.GetNamedBoolean(L"autoStart");
                if (root.HasKey(L"closeToTray"))
                    settings.closeToTray = root.GetNamedBoolean(L"closeToTray");
                if (root.HasKey(L"translateSelectedHotkey"))
                    settings.translateSelectedHotkey = root.GetNamedString(L"translateSelectedHotkey").c_str();
                else if (root.HasKey(L"globalHotkey"))
                    settings.translateSelectedHotkey = root.GetNamedString(L"globalHotkey").c_str();
                if (root.HasKey(L"ocrHotkey"))
                    settings.ocrHotkey = root.GetNamedString(L"ocrHotkey").c_str();
                if (root.HasKey(L"compareTranslations"))
                    settings.compareTranslations = root.GetNamedBoolean(L"compareTranslations");
                if (root.HasKey(L"saveHistory"))
                    settings.saveHistory = root.GetNamedBoolean(L"saveHistory");
                if (root.HasKey(L"enableExperimentalDeepL"))
                    settings.enableExperimentalDeepL = root.GetNamedBoolean(L"enableExperimentalDeepL");
                if (root.HasKey(L"quickPopupWidth"))
                    settings.quickPopupWidth = static_cast<int>(root.GetNamedNumber(L"quickPopupWidth"));
                if (root.HasKey(L"quickPopupHeight"))
                    settings.quickPopupHeight = static_cast<int>(root.GetNamedNumber(L"quickPopupHeight"));

                if (settings.theme != L"Light" && settings.theme != L"Dark") settings.theme = L"System";
                if (settings.primaryService < 0 || settings.primaryService > (settings.enableExperimentalDeepL ? 2 : 1)) settings.primaryService = 0;
                std::lock_guard lock(m_stateMutex);
                if (m_revision == revision)
                {
                    m_settings = std::move(settings);
                    m_savedRevision = ++m_revision;
                }
            }
        }
        catch (...)
        {
            // Fall back to defaults
        }
    }
}
