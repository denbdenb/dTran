#include "pch.h"
#include "../ClearHistoryDialog.h"
#include "QuickPopupWindow.xaml.h"
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#if __has_include("QuickPopupWindow.g.cpp")
#include "QuickPopupWindow.g.cpp"
#endif

#include "../../Translation/TranslationManager.h"
#include "../../Translation/LanguageCatalog.h"
#include "../../Audio/GoogleTtsService.h"
#include "../../Storage/SettingsManager.h"
#include "../../Storage/HistoryManager.h"
#include "../../Storage/LocalizationManager.h"
#include "../../OCR/ScreenSnipper.h"
#include "../../OCR/WindowsOcrService.h"
#include "../../Windows/SelectionCapture.h"
#include "../../Windows/WindowsIntegration.h"
#include "../App/App.xaml.h"

#include <winrt/Windows.System.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>
#include <microsoft.ui.xaml.window.h>
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Input;
using namespace Microsoft::UI::Xaml::Media;
using namespace Windows::System;
using namespace ::dTranslate::Translation;
using namespace ::dTranslate::Audio;
using namespace ::dTranslate::Storage;
using namespace ::dTranslate::OCR;
using namespace ::dTranslate::Windows;

namespace winrt::dTranslate::implementation
{
    namespace
    {
        constexpr int MinimumPopupWidth = 800;
        constexpr int MinimumPopupHeight = 480;
    }

    QuickPopupWindow::QuickPopupWindow()
    {
        InitializeComponent();

        HWND hwnd = nullptr;
        if (auto windowNative = this->try_as<IWindowNative>())
        {
            windowNative->get_WindowHandle(&hwnd);
        }
        m_hwnd = hwnd;
        WindowsIntegration::SetWindowAppIcon(hwnd);

        wchar_t exePath[MAX_PATH] = { 0 };
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0)
        {
            std::filesystem::path dir = std::filesystem::path(exePath).parent_path();
            std::vector<std::filesystem::path> candidates = {
                dir / L"Assets" / L"app.ico",
                dir / L"app.ico",
                dir / L"assets" / L"app.ico",
                dir / L".." / L".." / L"assets" / L"app.ico"
            };
            for (const auto& p : candidates)
            {
                if (std::filesystem::exists(p))
                {
                    AppWindow().SetIcon(winrt::hstring(p.wstring()));
                    break;
                }
            }
        }

        auto const& settings = SettingsManager::Instance().GetSettings();
        UINT dpi = GetDpiForWindow(m_hwnd);
        if (!dpi) dpi = 96;
        m_minimumDpi = dpi;
        int w = MulDiv((std::max)(MinimumPopupWidth, settings.quickPopupWidth), dpi, 96);
        int h = MulDiv((std::max)(MinimumPopupHeight, settings.quickPopupHeight), dpi, 96);
        MONITORINFO monitor{ sizeof(MONITORINFO) };
        if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
        {
            w = (std::min)(w, static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
            h = (std::min)(h, static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
        }
        if (auto presenter = AppWindow().Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>())
        {
            presenter.PreferredMinimumWidth(MulDiv(MinimumPopupWidth, dpi, 96));
            presenter.PreferredMinimumHeight(MulDiv(MinimumPopupHeight, dpi, 96));
        }
        AppWindow().Resize({ w, h });

        ExtendsContentIntoTitleBar(true);
        SetTitleBar(PopupTitleBar());

        // Intercept close button: Hide to tray instead of destroying
        AppWindow().Closing([this](auto&&, Microsoft::UI::Windowing::AppWindowClosingEventArgs const& args)
        {
            if (m_clearHistoryDialog)
            {
                args.Cancel(true);
                m_clearHistoryDialog.Hide();
                return;
            }
            if (SettingsManager::Instance().GetSettings().closeToTray)
            {
                args.Cancel(true);
                HidePopup();
            }
            else InvalidateTranslation();
        });

        // Persist window size
        AppWindow().Changed([this](auto&& sender, Microsoft::UI::Windowing::AppWindowChangedEventArgs const& args)
        {
            UINT dpi = GetDpiForWindow(m_hwnd);
            if (!dpi) dpi = 96;
            if (dpi != m_minimumDpi)
            {
                m_minimumDpi = dpi;
                if (auto presenter = sender.Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>())
                {
                    presenter.PreferredMinimumWidth(MulDiv(MinimumPopupWidth, dpi, 96));
                    presenter.PreferredMinimumHeight(MulDiv(MinimumPopupHeight, dpi, 96));
                }
            }
            if (args.DidSizeChange())
            {
                auto size = sender.Size();
                int width = MulDiv(size.Width, 96, dpi);
                int height = MulDiv(size.Height, 96, dpi);
                if (width >= MinimumPopupWidth && height >= MinimumPopupHeight)
                {
                    auto s = SettingsManager::Instance().GetSettings();
                    if (s.quickPopupWidth == width && s.quickPopupHeight == height) return;
                    s.quickPopupWidth = width;
                    s.quickPopupHeight = height;
                    SettingsManager::Instance().UpdateSettings(s);
                }
            }
        });

        // React to system theme changes in real-time when theme is System
        if (auto fe = Content().try_as<FrameworkElement>())
        {
            fe.ActualThemeChanged([this](auto&& sender, auto&&)
            {
                auto s = SettingsManager::Instance().GetSettings();
                if (s.theme == L"System" || s.theme.empty())
                {
                    bool isDark = (sender.ActualTheme() == ElementTheme::Dark);
                    UpdateTitleBarColors(isDark);
                }
            });
        }

        ApplyTheme(settings.theme);

        SettingsManager::Instance().RegisterObserver(reinterpret_cast<uintptr_t>(this),
            [weak = get_weak(), dispatcher = DispatcherQueue()](AppSettings const&)
        {
            dispatcher.TryEnqueue([weak]()
            {
                auto self = weak.get();
                if (!self) return;
                auto settings = SettingsManager::Instance().GetSettings();
                self->ApplyTheme(settings.theme);
                self->PopupCompareToggle().IsChecked(settings.compareTranslations);
                if (self->m_defaultServiceIndex != settings.primaryService)
                {
                    self->m_defaultServiceIndex = settings.primaryService;
                    self->SelectService(settings.primaryService);
                }
                ToolTipService::SetToolTip(self->PopupCompareToggle(), box_value(winrt::hstring(settings.enableExperimentalDeepL ? L"Google · Yandex · DeepL" : L"Google · Yandex")));
                self->PopupServiceDeepLBtn().Visibility(settings.enableExperimentalDeepL
                    ? Visibility::Visible : Visibility::Collapsed);
                if (!settings.enableExperimentalDeepL && self->m_selectedServiceIndex == 2)
                {
                    self->SelectService(0);
                }
            });
        });

        LocalizationManager::Instance().RegisterObserver(reinterpret_cast<uintptr_t>(this),
            [weak = get_weak(), dispatcher = DispatcherQueue()](std::wstring const&)
        {
            dispatcher.TryEnqueue([weak]()
            {
                if (auto self = weak.get()) self->ApplyLocalization();
            });
        });

        PopupCompareToggle().IsChecked(settings.compareTranslations);
        m_defaultServiceIndex = settings.primaryService;
        SelectService(settings.primaryService);
        SetupEventHandlers();
        ApplyLocalization();

        if (!settings.enableExperimentalDeepL)
        {
            PopupServiceDeepLBtn().Visibility(Visibility::Collapsed);
        }
    }

    QuickPopupWindow::~QuickPopupWindow()
    {
        if (m_translationState.IsPending()) TranslationManager::Instance().Cancel();
        GoogleTtsService::Instance().Stop();
        SettingsManager::Instance().UnregisterObserver(reinterpret_cast<uintptr_t>(this));
        LocalizationManager::Instance().UnregisterObserver(reinterpret_cast<uintptr_t>(this));
    }

    void QuickPopupWindow::ApplyTheme(std::wstring const& themeName)
    {
        auto fe = Content().try_as<FrameworkElement>();
        if (!fe) return;

        if (themeName == L"Light")
            fe.RequestedTheme(ElementTheme::Light);
        else if (themeName == L"Dark")
            fe.RequestedTheme(ElementTheme::Dark);
        else
            fe.RequestedTheme(ElementTheme::Default);

        bool isDark = false;
        if (themeName == L"Dark")
        {
            isDark = true;
        }
        else if (themeName == L"Light")
        {
            isDark = false;
        }
        else
        {
            isDark = (fe.ActualTheme() == ElementTheme::Dark);
        }

        UpdateTitleBarColors(isDark);
    }

    void QuickPopupWindow::UpdateTitleBarColors(bool isDark)
    {
        if (m_hwnd)
        {
            BOOL dwmDark = isDark ? TRUE : FALSE;
            DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dwmDark, sizeof(dwmDark));
        }

        if (auto titleBar = AppWindow().TitleBar())
        {
            HIGHCONTRASTW contrast{ sizeof(HIGHCONTRASTW) };
            if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                (contrast.dwFlags & HCF_HIGHCONTRASTON))
            {
                auto color = [](int index)
                {
                    COLORREF value = GetSysColor(index);
                    return Microsoft::UI::ColorHelper::FromArgb(255, GetRValue(value), GetGValue(value), GetBValue(value));
                };
                titleBar.ButtonBackgroundColor(color(COLOR_WINDOW));
                titleBar.ButtonForegroundColor(color(COLOR_WINDOWTEXT));
                titleBar.ButtonHoverBackgroundColor(color(COLOR_HIGHLIGHT));
                titleBar.ButtonHoverForegroundColor(color(COLOR_HIGHLIGHTTEXT));
                titleBar.ButtonPressedBackgroundColor(color(COLOR_HIGHLIGHT));
                titleBar.ButtonPressedForegroundColor(color(COLOR_HIGHLIGHTTEXT));
                titleBar.ButtonInactiveBackgroundColor(color(COLOR_WINDOW));
                titleBar.ButtonInactiveForegroundColor(color(COLOR_WINDOWTEXT));
                return;
            }
            if (isDark)
            {
                // Dark Theme: Bright white glyphs with subtle white hover/pressed states
                titleBar.ButtonBackgroundColor(Microsoft::UI::Colors::Transparent());
                titleBar.ButtonForegroundColor(Microsoft::UI::ColorHelper::FromArgb(245, 255, 255, 255));
                titleBar.ButtonHoverBackgroundColor(Microsoft::UI::ColorHelper::FromArgb(38, 255, 255, 255));
                titleBar.ButtonHoverForegroundColor(Microsoft::UI::Colors::White());
                titleBar.ButtonPressedBackgroundColor(Microsoft::UI::ColorHelper::FromArgb(65, 255, 255, 255));
                titleBar.ButtonPressedForegroundColor(Microsoft::UI::Colors::White());
                titleBar.ButtonInactiveBackgroundColor(Microsoft::UI::Colors::Transparent());
                titleBar.ButtonInactiveForegroundColor(Microsoft::UI::ColorHelper::FromArgb(135, 255, 255, 255));
            }
            else
            {
                // Light Theme: Crisp dark glyphs with subtle dark hover/pressed states
                titleBar.ButtonBackgroundColor(Microsoft::UI::Colors::Transparent());
                titleBar.ButtonForegroundColor(Microsoft::UI::ColorHelper::FromArgb(235, 20, 20, 20));
                titleBar.ButtonHoverBackgroundColor(Microsoft::UI::ColorHelper::FromArgb(25, 0, 0, 0));
                titleBar.ButtonHoverForegroundColor(Microsoft::UI::Colors::Black());
                titleBar.ButtonPressedBackgroundColor(Microsoft::UI::ColorHelper::FromArgb(45, 0, 0, 0));
                titleBar.ButtonPressedForegroundColor(Microsoft::UI::Colors::Black());
                titleBar.ButtonInactiveBackgroundColor(Microsoft::UI::Colors::Transparent());
                titleBar.ButtonInactiveForegroundColor(Microsoft::UI::ColorHelper::FromArgb(120, 0, 0, 0));
            }
        }
    }

    static ComboBoxItem CreateLanguageComboItem(LanguageInfo const& lang)
    {
        ComboBoxItem item;
        item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        Grid sp;
        sp.ColumnSpacing(6);
        sp.VerticalAlignment(VerticalAlignment::Center);
        ColumnDefinition flagColumn;
        flagColumn.Width(GridLength{ 1, GridUnitType::Auto });
        ColumnDefinition textColumn;
        textColumn.Width(GridLength{ 1, GridUnitType::Star });
        sp.ColumnDefinitions().Append(flagColumn);
        sp.ColumnDefinitions().Append(textColumn);

        Image img;
        img.Width(20);
        img.Height(15);
        img.VerticalAlignment(VerticalAlignment::Center);

        Microsoft::UI::Xaml::Media::Imaging::SvgImageSource svg;
        svg.RasterizePixelWidth(24);
        svg.RasterizePixelHeight(18);
        svg.UriSource(Windows::Foundation::Uri(lang.FlagSvgPath()));
        img.Source(svg);
        sp.Children().Append(img);

        TextBlock tb;
        std::wstring dispName = lang.DisplayNameClean();
        if (lang.code == L"auto")
        {
            dispName = LocalizationManager::Instance().Get(L"AutoDetect");
        }
        tb.Text(winrt::hstring(dispName));
        tb.VerticalAlignment(VerticalAlignment::Center);
        tb.TextTrimming(TextTrimming::CharacterEllipsis);
        tb.MaxLines(1);
        Grid::SetColumn(tb, 1);
        ToolTipService::SetToolTip(tb, box_value(winrt::hstring(dispName)));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(item, winrt::hstring(dispName));
        sp.Children().Append(tb);

        item.Content(sp);
        return item;
    }

    void QuickPopupWindow::PopulateLanguagesForService(int serviceId)
    {
        auto srcLangs = LanguageCatalog::GetLanguagesForService(serviceId, true);
        auto tgtLangs = LanguageCatalog::GetLanguagesForService(serviceId, false);

        m_sourceLangCodes.clear();
        m_targetLangCodes.clear();

        PopupSourceLanguageCombo().Items().Clear();
        PopupTargetLanguageCombo().Items().Clear();

        auto const& settings = SettingsManager::Instance().GetSettings();
        std::wstring prefSrc = LanguageCatalog::ValidateLanguageForService(serviceId, settings.sourceLanguage, true);
        std::wstring prefTgt = LanguageCatalog::ValidateLanguageForService(serviceId, settings.targetLanguage, false);

        int srcIdx = 0;
        for (size_t i = 0; i < srcLangs.size(); ++i)
        {
            m_sourceLangCodes.push_back(srcLangs[i].code);
            PopupSourceLanguageCombo().Items().Append(CreateLanguageComboItem(srcLangs[i]));
            if (_wcsicmp(srcLangs[i].code.c_str(), prefSrc.c_str()) == 0)
            {
                srcIdx = static_cast<int>(i);
            }
        }
        PopupSourceLanguageCombo().SelectedIndex(srcIdx);

        int tgtIdx = 0;
        for (size_t i = 0; i < tgtLangs.size(); ++i)
        {
            m_targetLangCodes.push_back(tgtLangs[i].code);
            PopupTargetLanguageCombo().Items().Append(CreateLanguageComboItem(tgtLangs[i]));
            if (_wcsicmp(tgtLangs[i].code.c_str(), prefTgt.c_str()) == 0)
            {
                tgtIdx = static_cast<int>(i);
            }
        }
        PopupTargetLanguageCombo().SelectedIndex(tgtIdx);
    }

    std::wstring QuickPopupWindow::GetSourceLangCode()
    {
        auto idx = PopupSourceLanguageCombo().SelectedIndex();
        if (idx >= 0 && idx < static_cast<int>(m_sourceLangCodes.size()))
        {
            return m_sourceLangCodes[idx];
        }
        return L"auto";
    }

    std::wstring QuickPopupWindow::GetTargetLangCode()
    {
        auto idx = PopupTargetLanguageCombo().SelectedIndex();
        if (idx >= 0 && idx < static_cast<int>(m_targetLangCodes.size()))
        {
            return m_targetLangCodes[idx];
        }
        return L"ru";
    }

    void QuickPopupWindow::UpdateAdaptiveLayout()
    {
        // WinUI reports layout sizes in effective DIPs. The toolbar and cards
        // share the padded content width, independent of the monitor DPI.
        auto root = PopupRootGrid();
        auto padding = root.Padding();
        double contentWidth = root.ActualWidth() - padding.Left - padding.Right;
        bool wide = contentWidth >= 1000.0;

        if (wide != m_wideLayout)
        {
            m_wideLayout = wide;
            PopupSecondCardRow().Height(GridLength{ wide ? 0.0 : 1.0, wide ? GridUnitType::Pixel : GridUnitType::Star });
            PopupSecondCardColumn().Width(GridLength{ wide ? 1.0 : 0.0, wide ? GridUnitType::Star : GridUnitType::Pixel });
            PopupCardsGrid().RowSpacing(wide ? 0 : 10);
            PopupCardsGrid().ColumnSpacing(wide ? 10 : 0);
            Grid::SetRow(PopupResultCard(), wide ? 0 : 1);
            Grid::SetColumn(PopupResultCard(), wide ? 1 : 0);

        }

    }

    void QuickPopupWindow::UpdateTranslationAction()
    {
        auto const& loc = LocalizationManager::Instance();
        bool russian = loc.GetCurrentLanguage() == L"ru";
        bool pending = m_translationState.IsPending();
        bool failed = !m_results.empty() && !m_translationState.HasSuccessfulResult();
        auto label = pending ? std::wstring(russian ? L"Отмена" : L"Cancel")
            : failed ? std::wstring(russian ? L"Повторить" : L"Retry") : loc.Get(L"BtnTranslate");
        PopupTranslateActionText().Text(winrt::hstring(label));
        PopupTranslateActionBtn().IsEnabled(!m_inHistoryMode && (pending || !PopupSourceTextBox().Text().empty()));
        auto description = label + L" (Ctrl+Enter)";
        ToolTipService::SetToolTip(PopupTranslateActionBtn(), box_value(winrt::hstring(description)));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(PopupTranslateActionBtn(), winrt::hstring(description));
    }

    void QuickPopupWindow::InvokeTranslationAction()
    {
        if (m_inHistoryMode) return;
        if (m_translationState.IsPending()) InvalidateTranslation();
        else if (!PopupSourceTextBox().Text().empty()) OnTranslateAsync();
    }

    // The overlay occupies only the lower-right corner. Give the native
    // scrolling text content a short trailing inset so the final line can
    // scroll above the buttons. Retain the safe TextBox padding if the
    // active template does not expose a FrameworkElement as its content.
    static bool AddFloatingActionInset(DependencyObject const& element)
    {
        if (auto viewer = element.try_as<ScrollViewer>())
        {
            if (auto content = viewer.Content().try_as<FrameworkElement>())
            {
                auto margin = content.Margin();
                margin.Bottom = (std::max)(margin.Bottom, 38.0);
                content.Margin(margin);
                return true;
            }
            return false;
        }

        for (int i = 0; i < VisualTreeHelper::GetChildrenCount(element); ++i)
        {
            if (AddFloatingActionInset(VisualTreeHelper::GetChild(element, i))) return true;
        }
        return false;
    }

    void QuickPopupWindow::SetupEventHandlers()
    {
        for (auto const& textBox : { PopupSourceTextBox(), PopupResultTextBlock() })
        {
            textBox.Loaded([](auto const& sender, auto const&)
            {
                if (auto box = sender.template try_as<TextBox>())
                {
                    box.Padding(Thickness{ 0, 0, 0, 38 });
                    try
                    {
                        box.ApplyTemplate();
                        if (AddFloatingActionInset(box)) box.Padding(Thickness{ 0, 0, 0, 0 });
                    }
                    catch (hresult_error const&)
                    {
                        // Some control templates do not expose mutable scroll content.
                    }
                }
            });
        }

        PopupRootGrid().SizeChanged([this](auto&&, auto&&) { UpdateAdaptiveLayout(); });
        UpdateAdaptiveLayout();

        // 1. Close button hides window
        PopupCloseBtn().Click([this](auto&&, auto&&)
        {
            if (SettingsManager::Instance().GetSettings().closeToTray) HidePopup();
            else { InvalidateTranslation(); Close(); }
        });

        // Preview the shortcut before the multiline TextBox consumes Enter.
        PopupRootGrid().PreviewKeyDown([this](auto&&, KeyRoutedEventArgs const& e)
        {
            if (!m_clearHistoryDialog && e.Key() == VirtualKey::Enter && (::GetKeyState(VK_CONTROL) & 0x8000))
            {
                InvokeTranslationAction();
                e.Handled(true);
            }
        });
        PopupRootGrid().KeyDown([this](auto&&, KeyRoutedEventArgs const& e)
        {
            if (e.Key() == VirtualKey::Escape)
            {
                if (m_clearHistoryDialog) m_clearHistoryDialog.Hide();
                else if (m_inHistoryMode)
                {
                    ToggleHistoryView();
                }
                else
                {
                    HidePopup();
                }
                e.Handled(true);
            }
        });

        // 2B. Live character counter on text change
        PopupSourceTextBox().TextChanging([this](auto&&, auto&&)
        {
            InvalidateTranslation();
        });
        PopupSourceTextBox().TextChanged([this](auto&&, auto&&)
        {
            UpdateCharCount();
        });
        PopupSourceLanguageCombo().SelectionChanged([this](auto&&, auto&&) { InvalidateTranslation(); });
        PopupTargetLanguageCombo().SelectionChanged([this](auto&&, auto&&) { InvalidateTranslation(); });
        PopupPasteBtn().Click([this](auto&&, auto&&)
        {
            auto text = ClipboardHelper::GetText();
            if (!text.empty()) SetSelectedTextWithContext(winrt::hstring(text), nullptr, false, true);
        });
        PopupSourceTextBox().Paste([this](auto&&, TextControlPasteEventArgs const& args)
        {
            auto text = ClipboardHelper::GetText();
            if (text.empty()) return;
            args.Handled(true);
            auto source = PopupSourceTextBox();
            source.SelectedText(winrt::hstring(text));
            m_hasSelectionContext = false;
            m_sourceHwnd = nullptr;
            m_originalSelection.clear();
            InvalidateTranslation();
            TranslateClipboardInput();
        });
        PopupResultProviderSelector().SelectionChanged([this](auto&&, auto&&) { DisplaySelectedResult(); });

        // 3. Clear button
        PopupClearTextBtn().Click([this](auto&&, auto&&)
        {
            InvalidateTranslation();
            PopupSourceTextBox().Text(L"");
            PopupResultTextBlock().Text(L"");
            m_hasSelectionContext = false;
            m_sourceHwnd = nullptr;
            PopupReplaceBtn().IsEnabled(false);
            UpdateCharCount();
        });

        // 4. Copy button
        PopupCopyResultBtn().Click([this](auto&&, auto&&)
        {
            if (m_resultIsTranslation) CopyTextToClipboard(PopupResultTextBlock().Text());
        });

        // 5. Replace source text button
        PopupReplaceBtn().Click([this](auto&&, auto&&)
        {
            OnReplaceSourceText();
        });

        // 6. Audio speak buttons
        PopupSourceSpeakBtn().Click([this](auto&&, auto&&) { OnSpeakSource(); });
        PopupSpeakBtn().Click([this](auto&&, auto&&) { OnSpeakResult(); });

        // 7. Swap languages
        PopupSwapLanguagesBtn().Click([this](auto&&, auto&&) { OnSwapLanguages(); });

        // 8. Restore defaults
        PopupRestoreDefaultsBtn().Click([this](auto&&, auto&&) { OnRestoreDefaultLanguages(); });

        // 9. OCR button
        PopupOcrBtn().Click([this](auto&&, auto&&) { OnScreenSnippingOcr(); });

        // 10. Translate action button
        PopupTranslateActionBtn().Click([this](auto&&, auto&&)
        {
            InvokeTranslationAction();
        });

        PopupCompareToggle().Click([this](auto&&, auto&&)
        {
            auto settings = SettingsManager::Instance().GetSettings();
            settings.compareTranslations = PopupCompareToggle().IsChecked().Value();
            SettingsManager::Instance().UpdateSettings(settings);
            InvalidateTranslation();
        });

        // 11. Service buttons
        PopupServiceGoogleBtn().Click([this](auto&&, auto&&) { SelectService(0); });
        PopupServiceYandexBtn().Click([this](auto&&, auto&&) { SelectService(1); });
        PopupServiceDeepLBtn().Click([this](auto&&, auto&&) { SelectService(2); });
        PopupDeepLNoticeCloseBtn().Click([this](auto&&, auto&&) { PopupDeepLNoticeCard().Visibility(Visibility::Collapsed); });

        // 12. Bottom utility buttons: History & Settings
        PopupHistoryBtn().Click([this](auto&&, auto&&) { ToggleHistoryView(); });
        PopupSettingsBtn().Click([this](auto&&, auto&&)
        {
            App::CurrentApp()->ShowOrActivateSettings();
        });

        // 13. History search & action buttons
        PopupHistorySearchBox().TextChanged([this](auto&&, auto&&) { RefreshHistory(); });

        PopupHistoryInsertBtn().Click([this](auto&&, auto&&)
        {
            int idx = PopupHistoryListView().SelectedIndex();
            if (idx >= 0 && idx < static_cast<int>(m_currentHistoryItems.size()))
            {
                InvalidateTranslation();
                m_hasSelectionContext = false;
                m_sourceHwnd = nullptr;
                PopupSourceTextBox().Text(winrt::hstring(m_currentHistoryItems[idx].originalText));
                PopupResultTextBlock().Text(winrt::hstring(m_currentHistoryItems[idx].translatedText));
                PopupResultStatus().Text(winrt::hstring(m_currentHistoryItems[idx].service));
                ToolTipService::SetToolTip(PopupResultStatus(), box_value(PopupResultStatus().Text()));
                m_resultIsTranslation = !m_currentHistoryItems[idx].translatedText.empty();
                PopupCopyResultBtn().IsEnabled(m_resultIsTranslation);
                PopupSpeakBtn().IsEnabled(m_resultIsTranslation);
                ToggleHistoryView();
            }
        });

        PopupHistoryCopyBtn().Click([this](auto&&, auto&&)
        {
            int idx = PopupHistoryListView().SelectedIndex();
            if (idx >= 0 && idx < static_cast<int>(m_currentHistoryItems.size()))
            {
                CopyTextToClipboard(winrt::hstring(m_currentHistoryItems[idx].translatedText));
            }
        });

        PopupHistoryClearBtn().Click([this](auto&&, auto&&)
        {
            ConfirmClearHistory();
        });
    }

    winrt::fire_and_forget QuickPopupWindow::ConfirmClearHistory()
    {
        if (m_clearHistoryDialog) co_return;
        auto self = get_strong();
        try
        {
            auto dialog = ::dTranslate::UI::CreateClearHistoryDialog(PopupRootGrid());
            m_clearHistoryDialog = dialog;
            auto result = co_await dialog.ShowAsync();
            if (result == ContentDialogResult::Primary)
            {
                HistoryManager::Instance().Clear();
                self->RefreshHistory();
            }
        }
        catch (winrt::hresult_error const& error)
        {
            OutputDebugStringW(error.message().c_str());
        }
        self->m_clearHistoryDialog = nullptr;
    }

    void QuickPopupWindow::SetSelectedTextWithContext(winrt::hstring const& text, HWND sourceHwnd, bool hasSelection, bool fromClipboard)
    {
        InvalidateTranslation();
        m_sourceHwnd = sourceHwnd;
        m_hasSelectionContext = hasSelection;
        m_originalSelection = hasSelection ? std::wstring(text.c_str()) : std::wstring{};
        PopupReplaceBtn().IsEnabled(false);

        PopupSourceTextBox().Text(text);
        UpdateCharCount();

        if (m_inHistoryMode)
        {
            ToggleHistoryView();
        }

        if (fromClipboard) TranslateClipboardInput();
        else if (!text.empty())
        {
            OnTranslateAsync();
        }
    }

    void QuickPopupWindow::TranslateClipboardInput()
    {
        auto settings = SettingsManager::Instance().GetSettings();
        int service = settings.primaryService == 2 && !settings.enableExperimentalDeepL ? 0 : settings.primaryService;
        if (service != m_selectedServiceIndex) SelectService(service, false);

        auto text = PopupSourceTextBox().Text();
        if (LanguageCatalog::ShouldAutoTranslateClipboard(text.c_str(), GetSourceLangCode(), GetTargetLangCode()))
            OnTranslateAsync();
    }

    void QuickPopupWindow::SetSelectedText(winrt::hstring const& text)
    {
        SetSelectedTextWithContext(text, nullptr, false);
    }

    void QuickPopupWindow::HidePopup()
    {
        if (m_clearHistoryDialog) m_clearHistoryDialog.Hide();
        if (m_translationState.IsPending()) InvalidateTranslation();
        m_hasSelectionContext = false;
        m_sourceHwnd = nullptr;
        PopupReplaceBtn().IsEnabled(false);
        GoogleTtsService::Instance().Stop();
        PopupSourceSpeakIcon().Glyph(L"\uE767");
        PopupSpeakResultIcon().Glyph(L"\uE767");
        AppWindow().Hide();
        ::SetProcessWorkingSetSize(::GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    }

    void QuickPopupWindow::InvalidateTranslation()
    {
        if (m_translationState.IsPending()) TranslationManager::Instance().Cancel();
        m_translationState.Invalidate();
        m_resultIsTranslation = false;
        m_results.clear();
        PopupResultProviderSelector().Items().Clear();
        PopupResultProviderSelector().Visibility(Visibility::Collapsed);
        PopupResultStatus().Text(L"");
        ToolTipService::SetToolTip(PopupResultStatus(), nullptr);
        PopupResultTextBlock().Text(L"");
        UpdateTranslationAction();
        PopupReplaceBtn().IsEnabled(false);
        PopupCopyResultBtn().IsEnabled(false);
        PopupSpeakBtn().IsEnabled(false);
    }

    void QuickPopupWindow::OnTranslateAsync()
    {
        InvalidateTranslation();
        m_resultIsTranslation = false;
        auto text = PopupSourceTextBox().Text();
        if (text.empty())
        {
            PopupResultTextBlock().Text(L"");
            return;
        }

        PopupResultStatus().Text(winrt::hstring(LocalizationManager::Instance().Get(L"Translating")));
        Microsoft::UI::Xaml::Controls::ToolTipService::SetToolTip(PopupResultStatus(), box_value(PopupResultStatus().Text()));

        TranslationRequest req;
        req.text = text.c_str();
        req.sourceLang = GetSourceLangCode();
        req.targetLang = GetTargetLangCode();

        auto settings = SettingsManager::Instance().GetSettings();
        if (settings.compareTranslations && settings.enableExperimentalDeepL && !m_hasShownDeepLNotice)
        {
            m_hasShownDeepLNotice = true;
            PopupDeepLNoticeCard().Visibility(Visibility::Visible);
        }
        auto revision = m_translationState.Begin();
        UpdateTranslationAction();
        TranslationManager::Instance().TranslateAsync(
            req,
            m_selectedServiceIndex,
            DispatcherQueue(),
            [weak = get_weak(), revision](TranslationResult res)
            {
                auto self = weak.get();
                if (!self || !self->m_translationState.Complete(revision, res)) return;
                self->m_results = std::move(res.comparisons);
                self->m_results.insert(self->m_results.begin(), std::move(res));
                auto russian = LocalizationManager::Instance().GetCurrentLanguage() == L"ru";
                int selected = 0;
                for (size_t i = 0; i < self->m_results.size(); ++i)
                {
                    auto const& result = self->m_results[i];
                    bool success = result.success && !result.translatedText.empty();
                    if (success && (!self->m_results[selected].success || self->m_results[selected].translatedText.empty())) selected = static_cast<int>(i);
                    std::wstring provider = result.providerIndex == 0 ? L"Google" : result.providerIndex == 1 ? L"Yandex" : result.providerIndex == 2 ? L"DeepL" : result.serviceName;
                    std::wstring label = provider + (success ? (russian ? L" — готово" : L" — ready") :
                        (russian ? L" — ошибка" : L" — error"));
                    RadioButton choice;
                    choice.Content(box_value(winrt::hstring(provider + (success ? L" \u2713" : L" !"))));
                    Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(choice, winrt::hstring(label));
                    ToolTipService::SetToolTip(choice, box_value(winrt::hstring(label)));
                    self->PopupResultProviderSelector().Items().Append(choice);
                }
                self->PopupResultProviderSelector().Visibility(self->m_results.size() > 1 ? Visibility::Visible : Visibility::Collapsed);
                // Realize the radio buttons before assigning the initial selection.
                self->PopupResultProviderSelector().UpdateLayout();
                self->PopupResultProviderSelector().SelectedIndex(selected);
                self->DisplaySelectedResult();
            });
    }

    void QuickPopupWindow::DisplaySelectedResult()
    {
        int index = PopupResultProviderSelector().SelectedIndex();
        if (index < 0 || static_cast<size_t>(index) >= m_results.size()) return;
        auto const& result = m_results[index];
        m_translationState.SelectResult(result);
        m_resultIsTranslation = m_translationState.HasSuccessfulResult();
        auto russian = LocalizationManager::Instance().GetCurrentLanguage() == L"ru";
        PopupResultTextBlock().Text(m_resultIsTranslation ? winrt::hstring(result.translatedText) : winrt::hstring());
        PopupResultStatus().Text(m_resultIsTranslation ? winrt::hstring(result.serviceName) : winrt::hstring(result.errorMessage.empty()
            ? (russian ? L"Перевод пуст" : L"Empty translation") : result.errorMessage));
        ToolTipService::SetToolTip(PopupResultStatus(), box_value(PopupResultStatus().Text()));
        UpdateTranslationAction();
        if (!result.detectedLanguage.empty()) m_lastDetectedSourceLang = result.detectedLanguage;
        PopupCopyResultBtn().IsEnabled(m_resultIsTranslation);
        PopupSpeakBtn().IsEnabled(m_resultIsTranslation);
        PopupReplaceBtn().IsEnabled(m_resultIsTranslation && m_hasSelectionContext && m_sourceHwnd && ::IsWindow(m_sourceHwnd));
    }

    void QuickPopupWindow::OnReplaceSourceText()
    {
        if (!m_hasSelectionContext || m_sourceHwnd == nullptr || !::IsWindow(m_sourceHwnd))
        {
            m_hasSelectionContext = false;
            m_sourceHwnd = nullptr;
            PopupReplaceBtn().IsEnabled(false);
            return;
        }

        auto trans = PopupResultTextBlock().Text();
        if (!m_translationState.HasSuccessfulResult() || trans.empty()) return;

        auto result = SelectionCapture::ReplaceSelectionDetailed(m_sourceHwnd, trans.c_str(), m_originalSelection);
        auto& loc = LocalizationManager::Instance();
        bool russian = loc.GetCurrentLanguage() == L"ru";
        auto message = ClipboardStatusMessage(result.clipboardStatus, russian);
        auto inputMessage = SelectionInputMessage(result.inputStatus, russian);
        if (!inputMessage.empty())
        {
            if (!message.empty()) message += L"\n";
            message += inputMessage;
        }
        if (!message.empty()) MessageBoxW(nullptr, message.c_str(), loc.Get(L"AppTitle").c_str(), MB_OK | MB_ICONWARNING);

        // Reset state after replacement
        m_hasSelectionContext = false;
        m_sourceHwnd = nullptr;
        PopupReplaceBtn().IsEnabled(false);
    }

    void QuickPopupWindow::OnScreenSnippingOcr()
    {
        ScreenSnipper::Instance().StartSnipping(
            GetSourceLangCode(),
            DispatcherQueue(),
            [weak = get_weak()](OcrResult const& result, bool autoTranslate)
            {
                auto self = weak.get();
                if (!self) return;
                if (result.status != OcrStatus::Success)
                {
                    auto& loc = LocalizationManager::Instance();
                    auto message = result.status == OcrStatus::Empty
                        ? loc.Get(L"OcrNoTextFound") : loc.Format(L"OcrFailed", result.errorMessage);
                    MessageBoxW(self->m_hwnd, message.c_str(), loc.Get(L"AppTitle").c_str(), MB_OK | MB_ICONWARNING);
                    return;
                }
                if (autoTranslate)
                {
                    self->SetSelectedTextWithContext(winrt::hstring(result.text), nullptr, false);
                }
                else
                {
                    self->CopyTextToClipboard(winrt::hstring(result.text));
                }
            });
    }

    void QuickPopupWindow::OnRestoreDefaultLanguages()
    {
        auto const& settings = SettingsManager::Instance().GetSettings();
        auto const& sLangs = m_sourceLangCodes;
        auto const& tLangs = m_targetLangCodes;

        for (size_t i = 0; i < sLangs.size(); ++i)
        {
            if (_wcsicmp(sLangs[i].c_str(), settings.sourceLanguage.c_str()) == 0)
            {
                PopupSourceLanguageCombo().SelectedIndex(static_cast<int>(i));
                break;
            }
        }

        for (size_t i = 0; i < tLangs.size(); ++i)
        {
            if (_wcsicmp(tLangs[i].c_str(), settings.targetLanguage.c_str()) == 0)
            {
                PopupTargetLanguageCombo().SelectedIndex(static_cast<int>(i));
                break;
            }
        }

        if (!PopupSourceTextBox().Text().empty())
        {
            OnTranslateAsync();
        }
    }

    void QuickPopupWindow::OnSpeakSource()
    {
        if (GoogleTtsService::Instance().IsPlaying())
        {
            GoogleTtsService::Instance().Stop();
            PopupSourceSpeakIcon().Glyph(L"\uE767");
            PopupSpeakResultIcon().Glyph(L"\uE767");
            return;
        }

        auto text = PopupSourceTextBox().Text();
        if (text.empty()) return;

        std::wstring lang = GetSourceLangCode();
        if (lang == L"auto" && !m_lastDetectedSourceLang.empty())
        {
            lang = m_lastDetectedSourceLang;
        }
        if (lang == L"auto")
        {
            lang = LanguageCatalog::DetectLanguage(text.c_str());
        }
        if (lang == L"auto" || lang.empty())
        {
            lang = L"en";
        }

        PopupSpeakResultIcon().Glyph(L"\uE767");
        PopupSourceSpeakIcon().Glyph(L"\uE74F");
        bool started = GoogleTtsService::Instance().Speak(
            text.c_str(),
            lang,
            DispatcherQueue(),
            [weak = get_weak()]()
            {
                if (auto self = weak.get()) self->PopupSourceSpeakIcon().Glyph(L"\uE767");
            });
        if (!started) PopupSourceSpeakIcon().Glyph(L"\uE767");
    }

    void QuickPopupWindow::OnSpeakResult()
    {
        if (GoogleTtsService::Instance().IsPlaying())
        {
            GoogleTtsService::Instance().Stop();
            PopupSourceSpeakIcon().Glyph(L"\uE767");
            PopupSpeakResultIcon().Glyph(L"\uE767");
            return;
        }

        auto text = PopupResultTextBlock().Text();
        if (!m_resultIsTranslation || text.empty()) return;

        PopupSourceSpeakIcon().Glyph(L"\uE767");
        PopupSpeakResultIcon().Glyph(L"\uE74F");
        bool started = GoogleTtsService::Instance().Speak(
            text.c_str(),
            GetTargetLangCode(),
            DispatcherQueue(),
            [weak = get_weak()]()
            {
                if (auto self = weak.get()) self->PopupSpeakResultIcon().Glyph(L"\uE767");
            });
        if (!started) PopupSpeakResultIcon().Glyph(L"\uE767");
    }

    void QuickPopupWindow::OnSwapLanguages()
    {
        auto srcText = PopupSourceTextBox().Text();
        auto resText = PopupResultTextBlock().Text();
        bool canSwapText = m_resultIsTranslation;
        InvalidateTranslation();
        auto srcCode = GetSourceLangCode();
        auto tgtCode = GetTargetLangCode();

        if (srcCode == L"auto")
        {
            srcCode = L"en";
        }

        for (size_t i = 0; i < m_sourceLangCodes.size(); ++i)
        {
            if (_wcsicmp(m_sourceLangCodes[i].c_str(), tgtCode.c_str()) == 0)
            {
                PopupSourceLanguageCombo().SelectedIndex(static_cast<int>(i));
                break;
            }
        }

        for (size_t i = 0; i < m_targetLangCodes.size(); ++i)
        {
            if (_wcsicmp(m_targetLangCodes[i].c_str(), srcCode.c_str()) == 0)
            {
                PopupTargetLanguageCombo().SelectedIndex(static_cast<int>(i));
                break;
            }
        }

        if (canSwapText && !resText.empty())
        {
            PopupSourceTextBox().Text(resText);
            PopupResultTextBlock().Text(srcText);
            m_resultIsTranslation = !srcText.empty();
            PopupCopyResultBtn().IsEnabled(m_resultIsTranslation);
            PopupSpeakBtn().IsEnabled(m_resultIsTranslation);
            m_hasSelectionContext = false;
            m_sourceHwnd = nullptr;
            PopupReplaceBtn().IsEnabled(false);
        }
    }

    void QuickPopupWindow::SelectService(int serviceId, bool retranslate)
    {
        InvalidateTranslation();
        m_selectedServiceIndex = serviceId;
        PopupCompareToggle().IsEnabled(true);

        auto resources = PopupRootGrid().Resources();
        auto activeStyle = resources.Lookup(box_value(winrt::hstring(L"PopupSelectedProviderButtonStyle"))).as<Style>();
        auto defaultStyle = resources.Lookup(box_value(winrt::hstring(L"PopupProviderButtonStyle"))).as<Style>();
        PopupServiceGoogleBtn().Style(serviceId == 0 ? activeStyle : defaultStyle);
        PopupServiceYandexBtn().Style(serviceId == 1 ? activeStyle : defaultStyle);
        PopupServiceDeepLBtn().Style(serviceId == 2 ? activeStyle : defaultStyle);

        if (serviceId == 2 && !m_hasShownDeepLNotice)
        {
            m_hasShownDeepLNotice = true;
            PopupDeepLNoticeCard().Visibility(Visibility::Visible);
        }

        PopulateLanguagesForService(serviceId);

        auto text = PopupSourceTextBox().Text();
        if (retranslate && !text.empty())
        {
            OnTranslateAsync();
        }
    }

    void QuickPopupWindow::ToggleHistoryView()
    {
        m_inHistoryMode = !m_inHistoryMode;

        auto const& loc = LocalizationManager::Instance();
        if (m_inHistoryMode)
        {
            PopupTranslateGrid().Visibility(Visibility::Collapsed);
            PopupHistoryGrid().Visibility(Visibility::Visible);
            PopupHistoryBtnIcon().Glyph(L"\uE774"); // Globe / translate icon to return
            ToolTipService::SetToolTip(PopupHistoryBtn(), box_value(winrt::hstring(loc.Get(L"TipBackToTranslator"))));
            RefreshHistory();
        }
        else
        {
            PopupHistoryGrid().Visibility(Visibility::Collapsed);
            PopupTranslateGrid().Visibility(Visibility::Visible);
            PopupHistoryBtnIcon().Glyph(L"\uE81C");
            ToolTipService::SetToolTip(PopupHistoryBtn(), box_value(winrt::hstring(loc.Get(L"TipHistory"))));
        }
        UpdateTranslationAction();
        UpdateAdaptiveLayout();
    }

    void QuickPopupWindow::RefreshHistory()
    {
        std::wstring query = PopupHistorySearchBox().Text().c_str();
        auto items = HistoryManager::Instance().Search(query);

        m_currentHistoryItems = items;
        PopupHistoryListView().Items().Clear();
        if (items.empty())
        {
            TextBlock empty;
            empty.Text(LocalizationManager::Instance().GetCurrentLanguage() == L"ru" ? L"Нет записей" : L"No history entries");
            PopupHistoryListView().Items().Append(empty);
        }

        for (auto const& item : items)
        {
            StackPanel panel;
            panel.Spacing(3);
            TextBlock metadata;
            metadata.Text(winrt::hstring(item.timestamp + L"  ·  " + item.sourceLang + L" → " + item.targetLang + L"  ·  " + item.service));
            metadata.FontSize(12);
            metadata.TextWrapping(TextWrapping::Wrap);
            panel.Children().Append(metadata);
            for (auto const* text : { &item.originalText, &item.translatedText })
            {
                TextBlock line;
                line.Text(winrt::hstring(*text));
                line.TextWrapping(TextWrapping::Wrap);
                line.MaxLines(3);
                line.TextTrimming(TextTrimming::CharacterEllipsis);
                panel.Children().Append(line);
            }
            ListViewItem lvi;
            lvi.Content(panel);
            PopupHistoryListView().Items().Append(lvi);
        }
    }

    void QuickPopupWindow::CopyTextToClipboard(winrt::hstring const& text)
    {
        if (text.empty()) return;
        if (!ClipboardHelper::SetText(text.c_str()))
        {
            auto& loc = LocalizationManager::Instance();
            auto message = ClipboardStatusMessage(ClipboardStatus::WriteFailed, loc.GetCurrentLanguage() == L"ru");
            MessageBoxW(nullptr, message.c_str(), loc.Get(L"AppTitle").c_str(), MB_OK | MB_ICONWARNING);
        }
    }

    void QuickPopupWindow::ApplyLocalization()
    {
        auto const& loc = LocalizationManager::Instance();
        Title(winrt::hstring(loc.Get(L"AppTitle")));

        ToolTipService::SetToolTip(PopupCloseBtn(), box_value(winrt::hstring(loc.Get(L"TipHide"))));
        ToolTipService::SetToolTip(PopupSwapLanguagesBtn(), box_value(winrt::hstring(loc.Get(L"TipSwapLangs"))));
        ToolTipService::SetToolTip(PopupRestoreDefaultsBtn(), box_value(winrt::hstring(loc.Get(L"TipRestoreDefaults"))));
        ToolTipService::SetToolTip(PopupOcrBtn(), box_value(winrt::hstring(loc.Get(L"TipScreenOcr"))));

        PopupSourceHeaderTextBlock().Text(winrt::hstring(loc.Get(L"SourceTextHeader")));
        ToolTipService::SetToolTip(PopupSourceSpeakBtn(), box_value(winrt::hstring(loc.Get(L"TipListen"))));
        ToolTipService::SetToolTip(PopupClearTextBtn(), box_value(winrt::hstring(loc.Get(L"TipClear"))));
        PopupSourceTextBox().PlaceholderText(winrt::hstring(loc.Get(L"SourcePlaceholder")));

        UpdateTranslationAction();
        bool russian = loc.GetCurrentLanguage() == L"ru";
        PopupCompareLabel().Text(winrt::hstring(loc.Get(L"CompareTranslations")));
        ToolTipService::SetToolTip(PopupCompareToggle(), box_value(winrt::hstring(SettingsManager::Instance().GetSettings().enableExperimentalDeepL ? L"Google · Yandex · DeepL" : L"Google · Yandex")));
        PopupResultHeaderTextBlock().Text(winrt::hstring(loc.Get(L"ResultTextHeader")));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(PopupSourceTextBox(), PopupSourceHeaderTextBlock().Text());
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(PopupResultTextBlock(), PopupResultHeaderTextBlock().Text());
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(PopupCompareToggle(), PopupCompareLabel().Text());
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(PopupPasteBtn(), russian ? L"Вставить текст" : L"Paste text");
        ToolTipService::SetToolTip(PopupPasteBtn(), box_value(winrt::hstring(russian ? L"Вставить текст" : L"Paste text")));
        PopupResultTextBlock().PlaceholderText(winrt::hstring(loc.Get(L"ResultPlaceholder")));

        ToolTipService::SetToolTip(PopupSpeakBtn(), box_value(winrt::hstring(loc.Get(L"TipListen"))));
        ToolTipService::SetToolTip(PopupReplaceBtn(), box_value(winrt::hstring(loc.Get(L"TipReplace"))));
        ToolTipService::SetToolTip(PopupCopyResultBtn(), box_value(winrt::hstring(loc.Get(L"TipCopy"))));

        PopupHistorySearchBox().PlaceholderText(winrt::hstring(loc.Get(L"HistorySearchPlaceholder")));
        PopupHistoryInsertBtn().Content(box_value(winrt::hstring(loc.Get(L"HistoryInsert"))));
        PopupHistoryCopyBtn().Content(box_value(winrt::hstring(loc.Get(L"HistoryCopy"))));
        PopupHistoryClearBtn().Content(box_value(winrt::hstring(loc.Get(L"HistoryClear"))));

        ToolTipService::SetToolTip(PopupServiceGoogleBtn(), box_value(winrt::hstring(loc.Get(L"GoogleTranslate"))));
        PopupServiceGoogleText().Text(winrt::hstring(loc.Get(L"Google")));

        ToolTipService::SetToolTip(PopupServiceYandexBtn(), box_value(winrt::hstring(loc.Get(L"YandexTranslate"))));
        PopupServiceYandexText().Text(winrt::hstring(loc.Get(L"Yandex")));

        ToolTipService::SetToolTip(PopupServiceDeepLBtn(), box_value(winrt::hstring(loc.Get(L"TipDeepL"))));
        PopupServiceDeepLText().Text(winrt::hstring(loc.Get(L"DeepL")));
        PopupDeepLNoticeTitle().Text(winrt::hstring(loc.Get(L"DeepLNoticeTitle")));
        PopupDeepLNoticeDesc().Text(winrt::hstring(loc.Get(L"DeepLNoticeDesc")));

        ToolTipService::SetToolTip(PopupHistoryBtn(), box_value(winrt::hstring(m_inHistoryMode ? loc.Get(L"TipBackToTranslator") : loc.Get(L"TipHistory"))));
        ToolTipService::SetToolTip(PopupSettingsBtn(), box_value(winrt::hstring(loc.Get(L"TipSettings"))));

        // Re-populate combos to update "Auto-detect" item text while preserving current selections
        auto curSrc = GetSourceLangCode();
        auto curTgt = GetTargetLangCode();
        PopulateLanguagesForService(m_selectedServiceIndex);
        for (size_t i = 0; i < m_sourceLangCodes.size(); ++i)
        {
            if (_wcsicmp(m_sourceLangCodes[i].c_str(), curSrc.c_str()) == 0)
            {
                PopupSourceLanguageCombo().SelectedIndex(static_cast<int>(i));
                break;
            }
        }
        for (size_t i = 0; i < m_targetLangCodes.size(); ++i)
        {
            if (_wcsicmp(m_targetLangCodes[i].c_str(), curTgt.c_str()) == 0)
            {
                PopupTargetLanguageCombo().SelectedIndex(static_cast<int>(i));
                break;
            }
        }

        UpdateCharCount();
    }

    void QuickPopupWindow::UpdateCharCount()
    {
        auto text = PopupSourceTextBox().Text();
        std::wstring str = text.c_str();

        // Unicode-aware character count: combine surrogate pairs (0xD800-0xDBFF + 0xDC00-0xDFFF) as 1 character
        size_t count = 0;
        for (size_t i = 0; i < str.size(); ++i)
        {
            wchar_t ch = str[i];
            if (ch >= 0xD800 && ch <= 0xDBFF)
            {
                if (i + 1 < str.size() && str[i + 1] >= 0xDC00 && str[i + 1] <= 0xDFFF)
                {
                    ++i;
                }
            }
            ++count;
        }

        auto const& loc = LocalizationManager::Instance();
        std::wstring countStr = std::to_wstring(count);
        std::wstring formatted = (count == 1) ?
            loc.Format(L"CharCountSingle", countStr) :
            loc.Format(L"CharCountPlural", countStr);

        PopupCharCountTextBlock().Text(winrt::hstring(formatted));
        UpdateTranslationAction();
    }
}
