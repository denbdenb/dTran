#include "pch.h"
#include "App.xaml.h"
#include "QuickPopupWindow.xaml.h"
#include "SettingsWindow.xaml.h"
#include "../Windows/WindowsIntegration.h"
#include "../Windows/ClipboardHelper.h"
#include "../UI/Tray/TrayMenuManager.h"
#include "../OCR/ScreenSnipper.h"
#include "../Storage/SettingsManager.h"
#include "../Storage/LocalizationManager.h"
#include "../Translation/TranslationManager.h"
#include "../Audio/GoogleTtsService.h"
#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.Windows.AppLifecycle.h>
#include <appmodel.h>
#include <shellapi.h>

#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "shell32.lib")

using namespace winrt;
using namespace Microsoft::UI::Xaml;

static void SafeLogCrash(const wchar_t* msg)
{
    wchar_t tempPath[MAX_PATH];
    if (GetTempPathW(MAX_PATH, tempPath) > 0)
    {
        std::wstring logPath = std::wstring(tempPath) + L"dTran_crash.log";
        FILE* f = nullptr;
        _wfopen_s(&f, logPath.c_str(), L"a");
        if (f)
        {
            fwprintf(f, L"%s\n", msg);
            fflush(f);
            fclose(f);
        }
    }
}

namespace winrt::dTranslate::implementation
{
    App* App::s_currentApp = nullptr;

    App::App()
    {
        s_currentApp = this;
        InitializeComponent();

        UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e)
        {
            auto errorMessage = e.Message();
            SafeLogCrash((L"UnhandledException: " + std::wstring(errorMessage)).c_str());
#if defined _DEBUG && !defined DISABLE_XAML_GENERATED_BREAK_ON_UNHANDLED_EXCEPTION
            if (IsDebuggerPresent())
            {
                __debugbreak();
            }
#endif
        });
    }

    App::~App()
    {
        s_currentApp = nullptr;
        if (m_hSingleInstanceMutex)
        {
            ReleaseMutex(m_hSingleInstanceMutex);
            CloseHandle(m_hSingleInstanceMutex);
            m_hSingleInstanceMutex = nullptr;
        }
    }

    App* App::CurrentApp()
    {
        return s_currentApp;
    }

    static void LogAppDebug(const wchar_t* fmt, ...)
    {
#if defined(_DEBUG)
        wchar_t buf[512];
        va_list args;
        va_start(args, fmt);
        _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, fmt, args);
        va_end(args);
        OutputDebugStringW(buf);
        OutputDebugStringW(L"\n");
#else
        (void)fmt;
#endif
    }

    static void BringWindowToFront(winrt::Microsoft::UI::Xaml::Window const& window)
    {
        if (!window) return;
        HWND hwnd = nullptr;
        if (auto windowNative = window.try_as<IWindowNative>())
        {
            windowNative->get_WindowHandle(&hwnd);
        }
        window.AppWindow().Show();
        if (hwnd)
        {
            if (::IsIconic(hwnd))
            {
                ::ShowWindow(hwnd, SW_RESTORE);
            }
            else
            {
                ::ShowWindow(hwnd, SW_SHOW);
            }
            ::SetForegroundWindow(hwnd);
        }
        window.Activate();
    }

    void App::ShowOrActivateSettings()
    {
        if (m_settingsWindow)
        {
            BringWindowToFront(m_settingsWindow);
            return;
        }

        auto settings = make<SettingsWindow>();
        settings.Closed([this](auto&&, auto&&)
        {
            m_settingsWindow = nullptr;
        });
        m_settingsWindow = settings;
        m_settingsWindow.Activate();
    }

    void App::ShowOrActivateQuickPopup(std::wstring const& text, HWND sourceHwnd, bool hasSelection, bool fromClipboard)
    {
        LogAppDebug(L"App::ShowOrActivateQuickPopup enter (text len: %zu)", text.length());
        if (!m_popupWindow)
        {
            LogAppDebug(L"App::ShowOrActivateQuickPopup creating new QuickPopupWindow");
            auto popup = make<QuickPopupWindow>();
            popup.Closed([this](auto&&, auto&&)
            {
                LogAppDebug(L"QuickPopupWindow Closed event fired");
                m_popupWindow = nullptr;
            });
            m_popupWindow = popup;
        }

        if (auto popupImpl = winrt::get_self<QuickPopupWindow>(m_popupWindow.as<winrt::dTranslate::QuickPopupWindow>()))
        {
            if (!text.empty() || hasSelection)
            {
                popupImpl->SetSelectedTextWithContext(winrt::hstring(text), sourceHwnd, hasSelection, fromClipboard);
            }
        }

        BringWindowToFront(m_popupWindow);
        LogAppDebug(L"App::ShowOrActivateQuickPopup finished");
    }

    void App::StartScreenOcr()
    {
        std::wstring langCode = L"auto";
        if (m_popupWindow)
        {
            if (auto popupImpl = winrt::get_self<QuickPopupWindow>(m_popupWindow.as<winrt::dTranslate::QuickPopupWindow>()))
            {
                langCode = popupImpl->GetSourceLangCode();
            }
        }
        else
        {
            langCode = ::dTranslate::Storage::SettingsManager::Instance().GetSettings().sourceLanguage;
        }

        auto dispatcher = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();

        ::dTranslate::OCR::ScreenSnipper::Instance().StartSnipping(
            langCode,
            dispatcher,
            [weak = get_weak()](::dTranslate::OCR::OcrResult const& result, bool autoTranslate)
            {
                auto self = weak.get();
                if (!self) return;
                using ::dTranslate::OCR::OcrStatus;
                if (result.status != OcrStatus::Success)
                {
                    auto& loc = ::dTranslate::Storage::LocalizationManager::Instance();
                    auto message = result.status == OcrStatus::Empty
                        ? loc.Get(L"OcrNoTextFound") : loc.Format(L"OcrFailed", result.errorMessage);
                    MessageBoxW(nullptr, message.c_str(), loc.Get(L"AppTitle").c_str(), MB_OK | MB_ICONWARNING);
                    return;
                }
                if (autoTranslate)
                {
                    self->ShowOrActivateQuickPopup(result.text, nullptr, false);
                }
                else
                {
                    if (!::dTranslate::Windows::ClipboardHelper::SetText(result.text))
                    {
                        auto& loc = ::dTranslate::Storage::LocalizationManager::Instance();
                        auto message = ::dTranslate::Windows::ClipboardStatusMessage(
                            ::dTranslate::Windows::ClipboardStatus::WriteFailed, loc.GetCurrentLanguage() == L"ru");
                        MessageBoxW(nullptr, message.c_str(), loc.Get(L"AppTitle").c_str(), MB_OK | MB_ICONWARNING);
                    }
                }
            });
    }

    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        LogAppDebug(L"App::OnLaunched enter");
        try
        {
            // 1. Single Instance check via named mutex
            HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"dTran_SingleInstance_Mutex");
            DWORD mutErr = GetLastError();
            LogAppDebug(L"CreateMutexW handle: 0x%p, err: %lu", hMutex, mutErr);

            if (hMutex != nullptr && mutErr == ERROR_ALREADY_EXISTS)
            {
                LogAppDebug(L"Second instance detected, searching for message window...");
                // Second instance launched: notify existing instance to open popup
                HWND hMsg = FindWindowW(L"dTran_MessageWindow", nullptr);
                LogAppDebug(L"FindWindowW message window: 0x%p", hMsg);
                if (hMsg != nullptr)
                {
                    PostMessageW(hMsg, WM_COMMAND, 3001 /* IDM_TRAY_OPEN */, 0);
                }
                CloseHandle(hMutex);
                Exit();
                return;
            }
            m_hSingleInstanceMutex = hMutex;

            // 2. Initialize Windows Integration (Tray + Hotkeys)
            auto& win = ::dTranslate::Windows::WindowsIntegration::Instance();
            win.Initialize();

            // 3. Setup Modern WinUI 3 Tray Menu callbacks (initialized on demand)
            auto& trayMenu = ::dTranslate::UI::TrayMenuManager::Instance();

            trayMenu.SetOnTranslateClipboard([this]()
            {
                auto text = ::dTranslate::Windows::ClipboardHelper::GetText();
                ShowOrActivateQuickPopup(text, nullptr, false);
            });

            trayMenu.SetOnScreenOcr([this]()
            {
                StartScreenOcr();
            });

            trayMenu.SetOnOpenSettings([this]()
            {
                ShowOrActivateSettings();
            });

            trayMenu.SetOnExit([this]()
            {
                ::dTranslate::Translation::TranslationManager::Instance().Cancel();
                ::dTranslate::Audio::GoogleTtsService::Instance().Stop();
                ::dTranslate::Translation::TranslationManager::Instance().Shutdown();
                ::dTranslate::Audio::GoogleTtsService::Instance().Shutdown();
                Exit();
            });

            win.SetOnShowTrayMenu([&trayMenu](int x, int y)
            {
                trayMenu.ShowAt(x, y);
            });

            win.SetOnOpenPopup([this]()
            {
                ShowOrActivateQuickPopup();
            });

            win.SetOnTranslateSelection([this](std::wstring const& text, HWND sourceHwnd, bool hasSelection)
            {
                ShowOrActivateQuickPopup(text, sourceHwnd, hasSelection);
            });

            win.SetOnCopiedText([this](std::wstring const& text, HWND sourceHwnd, bool editable)
            {
                ShowOrActivateQuickPopup(text, sourceHwnd, editable, true);
            });

            win.SetOnTranslateClipboard([this]()
            {
                auto text = ::dTranslate::Windows::ClipboardHelper::GetText();
                ShowOrActivateQuickPopup(text, nullptr, false);
            });

            win.SetOnScreenOcr([this]()
            {
                StartScreenOcr();
            });

            win.SetOnOpenSettings([this]()
            {
                ShowOrActivateSettings();
            });

            win.SetOnExit([this]()
            {
                ::dTranslate::Translation::TranslationManager::Instance().Cancel();
                ::dTranslate::Audio::GoogleTtsService::Instance().Stop();
                ::dTranslate::Translation::TranslationManager::Instance().Shutdown();
                ::dTranslate::Audio::GoogleTtsService::Instance().Shutdown();
                Exit();
            });

            // 4. Check whether launched silently on Windows startup
            bool isStartupLaunch = false;
            try
            {
                auto actArgs = winrt::Microsoft::Windows::AppLifecycle::AppInstance::GetCurrent().GetActivatedEventArgs();
                if (actArgs && actArgs.Kind() == winrt::Microsoft::Windows::AppLifecycle::ExtendedActivationKind::StartupTask)
                {
                    isStartupLaunch = true;
                }
            }
            catch (...) {}

            if (!isStartupLaunch)
            {
                LPCWSTR cmdLine = GetCommandLineW();
                if (cmdLine && (wcsstr(cmdLine, L"--startup") != nullptr || wcsstr(cmdLine, L"/startup") != nullptr))
                {
                    isStartupLaunch = true;
                }
            }

            if (!isStartupLaunch)
            {
                ShowOrActivateQuickPopup();
            }
        }
        catch (winrt::hresult_error const& ex)
        {
            SafeLogCrash((L"hresult_error in OnLaunched: 0x" + std::to_wstring(ex.code().value) + L": " + std::wstring(ex.message())).c_str());
        }
        catch (std::exception const& ex)
        {
            SafeLogCrash(L"std::exception in OnLaunched");
        }
        catch (...)
        {
            SafeLogCrash(L"unknown exception in OnLaunched");
        }
    }
}

int __stdcall wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow)
{
    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(pCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    ::winrt::Microsoft::UI::Xaml::Application::Start(
        [](auto&&)
        {
            ::winrt::make<::winrt::dTranslate::implementation::App>();
        });

    return 0;
}
