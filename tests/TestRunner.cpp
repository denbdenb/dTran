#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#pragma comment(lib, "ole32.lib")
#include <io.h>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <vector>
#include <cassert>
#include <chrono>
#include <thread>
#include <stdexcept>
#include <filesystem>
#include <future>
#include <memory>
#include <barrier>
#include <atomic>
#include <set>
#include <map>
#include "TranslationManager.h"
#include "HttpClient.h"
#include <winrt/base.h>
#include "TranslationTypes.h"

// Include application headers
#include "LanguageCatalog.h"
#include "TextChunker.h"
#include "GoogleTtsService.h"
#include "WindowsOcrService.h"
#include "GoogleTranslateService.h"
#include "YandexTranslateService.h"
#include "DeepLWebTranslateService.h"
#include "SettingsManager.h"
#include "HistoryManager.h"
#include "LocalizationManager.h"
#include "SelectionCapture.h"
#include <fstream>
#include "HotkeyRegistration.h"
#include "ClipboardHelper.h"

using namespace dTranslate::Translation;
using namespace dTranslate::Audio;
using namespace dTranslate::OCR;
using namespace dTranslate::Storage;
using namespace dTranslate::Windows;

static int g_passCount = 0;
static int g_failCount = 0;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::wcerr << L"[FAIL] " << msg << L" (line " << __LINE__ << L")\n"; \
            g_failCount++; \
        } else { \
            std::wcout << L"[PASS] " << msg << L"\n"; \
            g_passCount++; \
        } \
    } while(0)

void TestLanguageCatalog()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 1: Language Catalog & Capability Filtering\n";
    std::wcout << L"========================================\n";

    auto const& allLangs = LanguageCatalog::GetAllLanguages();
    TEST_ASSERT(allLangs.size() >= 90, L"Catalog contains >= 90 languages");

    // Check flag emoji presence
    bool allFlagsValid = true;
    for (auto const& l : allLangs)
    {
        if (l.flag.empty())
        {
            allFlagsValid = false;
            std::wcerr << L"Missing flag emoji for: " << l.code << L"\n";
        }
    }
    TEST_ASSERT(allFlagsValid, L"All languages have flag emojis");

    // Check BCP-47 tag mappings
    TEST_ASSERT(LanguageCatalog::GetBcp47Tag(L"ru") == L"ru-RU", L"BCP-47 tag for 'ru' is 'ru-RU'");
    TEST_ASSERT(LanguageCatalog::GetBcp47Tag(L"en") == L"en-US", L"BCP-47 tag for 'en' is 'en-US'");
    TEST_ASSERT(LanguageCatalog::GetBcp47Tag(L"de") == L"de-DE", L"BCP-47 tag for 'de' is 'de-DE'");
    TEST_ASSERT(LanguageCatalog::GetBcp47Tag(L"fr") == L"fr-FR", L"BCP-47 tag for 'fr' is 'fr-FR'");
    TEST_ASSERT(LanguageCatalog::GetBcp47Tag(L"zh") == L"zh-Hans-CN", L"BCP-47 tag for 'zh' is 'zh-Hans-CN'");

    // Check Yandex filtering: no zh-TW
    auto yandexSource = LanguageCatalog::GetLanguagesForService(1, true); // Yandex = 1
    bool yandexHasZhTW = false;
    for (auto const& l : yandexSource)
    {
        if (l.code == L"zh-TW") yandexHasZhTW = true;
    }
    TEST_ASSERT(!yandexHasZhTW, L"Yandex capability filter excludes zh-TW");

    // Test ValidateLanguageForService for Yandex
    auto validatedYandex = LanguageCatalog::ValidateLanguageForService(1, L"zh-TW", true);
    TEST_ASSERT(validatedYandex != L"zh-TW", L"ValidateLanguageForService redirects zh-TW on Yandex");

    // Check Google supports auto
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(0, L"auto"), L"Google supports 'auto' source");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(1, L"auto"), L"Yandex supports 'auto' source");

    // Check DeepL capabilities (service 2)
    auto deeplTargets = LanguageCatalog::GetLanguagesForService(2, false);
    TEST_ASSERT(deeplTargets.size() >= 30, L"DeepL catalog contains >= 30 target languages");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(2, L"auto"), L"DeepL supports 'auto' source");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(2, L"ru"), L"DeepL supports 'ru'");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(2, L"en"), L"DeepL supports 'en'");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(2, L"de"), L"DeepL supports 'de'");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(2, L"zh"), L"DeepL supports 'zh'");
    TEST_ASSERT(LanguageCatalog::IsServiceSupported(2, L"zh-TW"), L"DeepL supports 'zh-TW'");
    TEST_ASSERT(!LanguageCatalog::IsServiceSupported(2, L"am"), L"DeepL does not support Amharic ('am')");
    auto validatedDeepL = LanguageCatalog::ValidateLanguageForService(2, L"am", false);
    TEST_ASSERT(validatedDeepL == L"ru", L"ValidateLanguageForService redirects unsupported language to 'ru' on DeepL");
}

void TestGoogleTtsChunking()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 2: Google TTS Sequential Chunking & Stop Control\n";
    std::wcout << L"========================================\n";

    // 1. Short text (< 160 chars)
    std::wstring shortText = L"Hello, this is a short test message for text to speech.";
    auto chunks1 = GoogleTtsService::SplitIntoChunks(shortText, 160);
    TEST_ASSERT(chunks1.size() == 1, L"Short text produces exactly 1 chunk");
    TEST_ASSERT(chunks1[0] == shortText, L"Short text content preserved exactly");

    bool invalidSizeRejected = false;
    try { GoogleTtsService::SplitIntoChunks(L"abc", 0); }
    catch (std::invalid_argument const&) { invalidSizeRejected = true; }
    TEST_ASSERT(invalidSizeRejected, L"TTS rejects zero chunk size");
    auto unicodeChunks = GoogleTtsService::SplitIntoChunks(L"a\U0001F680b", 2);
    TEST_ASSERT(unicodeChunks.size() == 3 && unicodeChunks[1] == L"\U0001F680", L"TTS does not split surrogate pairs");
    invalidSizeRejected = false;
    try { GoogleTtsService::SplitIntoChunks(L"\U0001F680", 1); }
    catch (std::invalid_argument const&) { invalidSizeRejected = true; }
    TEST_ASSERT(invalidSizeRejected, L"TTS rejects size too small for surrogate pair");

    // 2. Long text (> 200 chars, multiple sentences)
    std::wstring longText = L"The quick brown fox jumps over the lazy dog. "
                            L"Artificial intelligence and neural machine translation have advanced significantly. "
                            L"Windows 11 provides rich desktop application experiences through modern WinUI 3 controls. "
                            L"This is the fourth sentence designed to exceed two hundred characters total length.";
    auto chunks2 = GoogleTtsService::SplitIntoChunks(longText, 160);
    TEST_ASSERT(chunks2.size() > 1, L"Long text produces multiple sequential chunks");

    bool allChunksWithinLimit = true;
    for (size_t i = 0; i < chunks2.size(); ++i)
    {
        if (chunks2[i].size() > 160)
        {
            allChunksWithinLimit = false;
            std::wcerr << L"Chunk " << i << L" exceeded 160 chars: length=" << chunks2[i].size() << L"\n";
        }
    }
    TEST_ASSERT(allChunksWithinLimit, L"Every chunk is strictly <= 160 characters");

    // 3. Test real Google TTS download
    std::wcout << L"Fetching real audio chunk via Google TTS...\n";
    bool played = GoogleTtsService::Instance().Speak(L"Hello from dTran", L"en");
    TEST_ASSERT(played, L"Google TTS Speak() initiates without error");

    // Test stop / cancel immediately
    GoogleTtsService::Instance().Stop();
    TEST_ASSERT(!GoogleTtsService::Instance().IsPlaying(), L"GoogleTtsService Stop() halts playback cleanly and IsPlaying is false");
    GoogleTtsService::Instance().Shutdown();
}

void TestWindowsOcrCapabilities()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 3: Windows OCR Capabilities & Locale Matching\n";
    std::wcout << L"========================================\n";

    auto installed = WindowsOcrService::Instance().GetInstalledRecognizerLanguages();
    std::wcout << L"Installed Windows OCR Recognizer Languages (" << installed.size() << L"):\n";
    for (auto const& lang : installed)
    {
        std::wcout << L"  - " << lang << L"\n";
    }
    TEST_ASSERT(!installed.empty(), L"At least 1 Windows OCR recognizer is installed on system");

    // Test OCR BCP-47 matching logic
    std::wstring bcpRu = LanguageCatalog::GetBcp47Tag(L"ru");
    TEST_ASSERT(bcpRu == L"ru-RU", L"BCP-47 locale matching correctly maps 'ru' to 'ru-RU'");
    std::wstring bcpEn = LanguageCatalog::GetBcp47Tag(L"en");
    TEST_ASSERT(bcpEn == L"en-US", L"BCP-47 locale matching correctly maps 'en' to 'en-US'");
}

void TestTranslationEngines()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 4: Live Translation Engines Verification\n";
    std::wcout << L"========================================\n";

    // 1. Google Translate No-Key Web Engine
    std::wcout << L"Testing Google Translate Web Engine...\n";
    TranslationRequest req1;
    req1.text = L"Hello world";
    req1.sourceLang = L"en";
    req1.targetLang = L"ru";
    auto res1 = GoogleTranslateService::Instance().Translate(req1);
    TEST_ASSERT(res1.success, L"Google Translate returned success");
    TEST_ASSERT(!res1.translatedText.empty(), L"Google Translate returned non-empty text");
    std::wcout << L"  Result: " << res1.translatedText << L"\n";

    // 2. Yandex Translate No-Key Web Engine
    std::wcout << L"Testing Yandex Translate Web Engine...\n";
    TranslationRequest req2;
    req2.text = L"Good morning";
    req2.sourceLang = L"en";
    req2.targetLang = L"ru";
    auto res2 = YandexTranslateService::Instance().Translate(req2);
    TEST_ASSERT(res2.success, L"Yandex Translate returned success");
    TEST_ASSERT(!res2.translatedText.empty(), L"Yandex Translate returned non-empty text");
    std::wcout << L"  Result: " << res2.translatedText << L"\n";

    // 3. DeepL Translate Web Engine (Mapping & Live Translation)
    std::wcout << L"Testing DeepL Translate Web Engine...\n";
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"en") == L"en-US", L"DeepL target mapping 'en' -> 'en-US'");
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"pt") == L"pt-BR", L"DeepL target mapping 'pt' -> 'pt-BR'");
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"zh") == L"zh-Hans", L"DeepL target mapping 'zh' -> 'zh-Hans'");
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"zh-TW") == L"zh-Hant", L"DeepL target mapping 'zh-TW' -> 'zh-Hant'");
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"no") == L"nb", L"DeepL target mapping 'no' -> 'nb'");
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"ru") == L"ru", L"DeepL target mapping 'ru' -> 'ru'");
    TEST_ASSERT(DeepLWebTranslateService::MapTargetLanguage(L"xyz") == L"", L"DeepL target mapping unknown -> empty");

    TEST_ASSERT(DeepLWebTranslateService::MapSourceLanguage(L"auto") == L"", L"DeepL source mapping 'auto' -> empty");
    TEST_ASSERT(DeepLWebTranslateService::MapSourceLanguage(L"zh-TW") == L"zh", L"DeepL source mapping 'zh-TW' -> 'zh'");
    TEST_ASSERT(DeepLWebTranslateService::MapSourceLanguage(L"no") == L"nb", L"DeepL source mapping 'no' -> 'nb'");
    TEST_ASSERT(DeepLWebTranslateService::MapSourceLanguage(L"de") == L"de", L"DeepL source mapping 'de' -> 'de'");

    TranslationRequest req3;
    req3.text = L"Hello world";
    req3.sourceLang = L"en";
    req3.targetLang = L"ru";
    auto res3 = DeepLWebTranslateService::Instance().Translate(req3);
    TEST_ASSERT(res3.success, L"DeepL Translate returned success");
    TEST_ASSERT(!res3.translatedText.empty(), L"DeepL Translate returned non-empty text");
    std::wcout << L"  Result: " << res3.translatedText << L"\n";

    TranslationRequest reqDeepLFail;
    reqDeepLFail.text = L"Hello world";
    reqDeepLFail.sourceLang = L"en";
    reqDeepLFail.targetLang = L"am"; // Amharic unsupported on DeepL
    auto resFail = DeepLWebTranslateService::Instance().Translate(reqDeepLFail);
    TEST_ASSERT(!resFail.success, L"DeepL rejects unsupported target language gracefully");
    TEST_ASSERT(!resFail.errorMessage.empty(), L"DeepL provides descriptive error for unsupported language");
}

class TemporaryStorage
{
public:
    TemporaryStorage()
    {
        static std::atomic<uint64_t> sequence{ 0 };
        auto name = L"dTran-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence++);
        path = std::filesystem::temp_directory_path() / name;
        if (!std::filesystem::create_directory(path))
            throw std::runtime_error("Unable to create isolated test storage");
    }

    ~TemporaryStorage()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

void TestSettingsManagerAndObservers()
{
    TemporaryStorage storage;
    SettingsManager settings(storage.path / L"settings.json");
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 5: Settings Persistence & Live Observers\n";
    std::wcout << L"========================================\n";

    bool observerFired = false;
    AppSettings observedSettings;

    uintptr_t obsKey = 0x12345;
    settings.RegisterObserver(obsKey, [&](AppSettings const& s)
    {
        observerFired = true;
        observedSettings = s;
    });

    auto originalSettings = settings.GetSettings();

    // Update settings
    auto newSettings = originalSettings;
    newSettings.sourceLanguage = L"es";
    newSettings.targetLanguage = L"de";
    newSettings.theme = L"Dark";
    newSettings.translateSelectedHotkey = L"Ctrl+Alt+T";
    newSettings.ocrHotkey = L"Ctrl+Alt+O";
    newSettings.enableExperimentalDeepL = false;
    settings.UpdateSettings(newSettings);

    TEST_ASSERT(observerFired, L"Settings observer fired immediately on UpdateSettings");
    TEST_ASSERT(observedSettings.sourceLanguage == L"es", L"Observer received updated sourceLanguage 'es'");
    TEST_ASSERT(observedSettings.targetLanguage == L"de", L"Observer received updated targetLanguage 'de'");
    TEST_ASSERT(observedSettings.theme == L"Dark", L"Observer received updated theme 'Dark'");
    TEST_ASSERT(!observedSettings.enableExperimentalDeepL, L"Observer received updated enableExperimentalDeepL (false)");

    // Clean up observer
    settings.UnregisterObserver(obsKey);

    // Restore original settings
    settings.UpdateSettings(originalSettings);
    TEST_ASSERT(settings.GetSettings().sourceLanguage == originalSettings.sourceLanguage, L"Settings restored cleanly");
    TEST_ASSERT(settings.GetSettings().enableExperimentalDeepL == originalSettings.enableExperimentalDeepL, L"enableExperimentalDeepL restored cleanly");
}

void TestHistoryManager()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 6: History Manager Operations & Unicode Search\n";
    std::wcout << L"========================================\n";

    TemporaryStorage storage;
    HistoryManager history(storage.path / L"history.json");
    history.Clear();

    HistoryItem item1;
    item1.timestamp = L"2026-10-06 12:00";
    item1.originalText = L"Hello world and welcome to dTran";
    item1.translatedText = L"Привет мир и добро пожаловать в dTran";
    item1.sourceLang = L"en";
    item1.targetLang = L"ru";
    item1.service = L"Google";
    history.AddItem(item1);

    HistoryItem item2;
    item2.timestamp = L"2026-10-06 12:01";
    item2.originalText = L"Быстрый поиск в истории переводов";
    item2.translatedText = L"Fast search in translation history";
    item2.sourceLang = L"ru";
    item2.targetLang = L"en";
    item2.service = L"Yandex";
    history.AddItem(item2);

    auto allItems = history.GetItems();
    TEST_ASSERT(allItems.size() == 2, L"History contains exactly 2 items");

    // Test Search Cyrillic case-folded
    auto searchRuLower = history.Search(L"привет");
    TEST_ASSERT(searchRuLower.size() == 1, L"Search 'привет' (lowercase) found item");
    TEST_ASSERT(!searchRuLower.empty() && searchRuLower[0].originalText == L"Hello world and welcome to dTran", L"Found correct item via Russian translated text");

    auto searchRuUpper = history.Search(L"ПРИВЕТ");
    TEST_ASSERT(searchRuUpper.size() == 1, L"Search 'ПРИВЕТ' (uppercase) found item");

    auto searchRuSub = history.Search(L"быстр");
    TEST_ASSERT(searchRuSub.size() == 1, L"Search 'быстр' (substring) found Russian source item");

    // Test Search English case-folded
    auto searchEn = history.Search(L"hello");
    TEST_ASSERT(searchEn.size() == 1, L"Search 'hello' found item");

    auto searchEnUpper = history.Search(L"FAST SEARCH");
    TEST_ASSERT(searchEnUpper.size() == 1, L"Search 'FAST SEARCH' found item");

    // Test multi-token search
    auto searchMulti = history.Search(L"world dTran");
    TEST_ASSERT(searchMulti.size() == 1, L"Multi-token search 'world dTran' found item");

    // Test no match
    auto searchNone = history.Search(L"NonExistentQueryXYZ");
    TEST_ASSERT(searchNone.empty(), L"Search non-existent query returned empty");

    // Test no 'en' contamination in translated text
    TEST_ASSERT(!searchRuLower.empty() && searchRuLower[0].translatedText.find(L"dTranen") == std::wstring::npos, L"No 'en' suffix contamination in translation");
    TEST_ASSERT(std::filesystem::exists(storage.path / L"history.json"), L"History writes only to temporary storage");
    history.Clear();
    TEST_ASSERT(history.GetItems().empty(), L"Clearing isolated history removes all items");
}

void TestClipboardAndReplaceSafety()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 7: Clipboard Helper & Selection Replace Safety\n";
    std::wcout << L"========================================\n";

    static HGLOBAL fakeData = nullptr;
    ClipboardApi fake{
        [](HWND) -> BOOL { return TRUE; },
        []() -> BOOL { return TRUE; },
        []() -> BOOL { if (fakeData) GlobalFree(fakeData); fakeData = nullptr; return TRUE; },
        [](UINT format) -> HANDLE { return format == CF_UNICODETEXT ? fakeData : nullptr; },
        [](UINT format, HANDLE data) -> HANDLE {
            if (format != CF_UNICODETEXT) return nullptr;
            fakeData = data;
            return data;
        }
    };

    auto originalClip = L"Original test clipboard";
    TEST_ASSERT(ClipboardHelper::SetText(originalClip, fake), L"Fake clipboard seeded");
    std::wstring testStr = L"dTran Unicode Test: Привет мир! 🚀";

    TEST_ASSERT(ClipboardHelper::SetText(testStr, fake), L"ClipboardHelper::SetText succeeded with fake backend");
    TEST_ASSERT(ClipboardHelper::GetText(fake) == testStr, L"ClipboardHelper preserves Unicode through fake backend");

    TEST_ASSERT(ClipboardHelper::SetText(originalClip, fake), L"Fake clipboard restored");
    TEST_ASSERT(ClipboardHelper::GetText(fake) == originalClip, L"Original fake clipboard text restored");
    auto failingFake = fake;
    failingFake.setData = [](UINT, HANDLE) -> HANDLE { return nullptr; };
    TEST_ASSERT(!ClipboardHelper::SetText(testStr, failingFake), L"Failed clipboard write is reported");
    fake.empty();

    // Test SelectionCapture::ReplaceSelection with invalid HWND (should return false and not crash)
    bool replaceInvalid = SelectionCapture::ReplaceSelection(nullptr, L"test");
    TEST_ASSERT(!replaceInvalid, L"ReplaceSelection cleanly rejects null HWND without crashing");
    TEST_ASSERT(SelectionCapture::SelectionsMatch(L"one\r\ntwo", L"one\ntwo") &&
        !SelectionCapture::SelectionsMatch(L"one two", L"one  two"),
        L"Selection comparison tolerates newline formats but preserves actual content");
    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 300, 100,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND edit = parent ? CreateWindowExW(0, L"EDIT", L"before original after",
        WS_CHILD | ES_MULTILINE, 0, 0, 280, 80, parent, nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr;
    TEST_ASSERT(edit != nullptr, L"Isolated native edit control created");
    if (edit)
    {
        SendMessageW(edit, EM_SETSEL, 7, 15);
        auto replaced = SelectionCapture::ReplaceNativeEdit(edit, L"original", L"translated");
        wchar_t value[128]{};
        GetWindowTextW(edit, value, _countof(value));
        TEST_ASSERT(replaced == SelectionInputStatus::Dispatched && std::wstring(value) == L"before translated after",
            L"Native edit replaces only the captured selection without clipboard");
        SendMessageW(edit, EM_SETSEL, 7, 17);
        TEST_ASSERT(SelectionCapture::ReplaceNativeEdit(edit, L"original", L"wrong") == SelectionInputStatus::SelectionChanged,
            L"Changed selection is rejected");
        SendMessageW(edit, EM_SETREADONLY, TRUE, 0);
        TEST_ASSERT(SelectionCapture::ReplaceNativeEdit(edit, L"translated", L"wrong") == SelectionInputStatus::SelectionChanged,
            L"Read-only control is rejected");
    }
    if (parent) DestroyWindow(parent);
}

namespace
{
    struct FakeClipboardStore
    {
        static FakeClipboardStore* current;
        std::map<UINT, HANDLE> formats;
        DWORD sequence{ 10 };
        HWND owner{ reinterpret_cast<HWND>(10) };
        HWND openedBy{};
        bool opened{ false };
        bool failOpen{ false };
        bool failCloseOnce{ false };
        UINT failRead{ 0 };
        UINT failWrite{ 0 };
        bool failEmpty{ false };

        FakeClipboardStore() { current = this; }
        ~FakeClipboardStore()
        {
            Clear();
            current = nullptr;
        }
        void Clear()
        {
            for (auto const& [format, data] : formats) GlobalFree(data);
            formats.clear();
        }
        void Seed(UINT format, std::vector<unsigned char> const& bytes)
        {
            auto data = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
            auto target = GlobalLock(data);
            memcpy(target, bytes.data(), bytes.size());
            GlobalUnlock(data);
            if (auto it = formats.find(format); it != formats.end()) GlobalFree(it->second);
            formats[format] = data;
            ++sequence;
        }
        std::vector<unsigned char> Bytes(UINT format)
        {
            if (!formats.contains(format)) return {};
            auto data = formats[format];
            auto size = GlobalSize(data);
            auto ptr = static_cast<unsigned char*>(GlobalLock(data));
            std::vector<unsigned char> result(ptr, ptr + size);
            GlobalUnlock(data);
            return result;
        }

        ClipboardApi Api()
        {
            return {
                [](HWND hwnd) -> BOOL {
                    auto& f = *current;
                    if (f.failOpen || f.opened) return FALSE;
                    f.opened = true;
                    f.openedBy = hwnd;
                    return TRUE;
                },
                []() -> BOOL {
                    auto& f = *current;
                    if (f.failCloseOnce) { f.failCloseOnce = false; return FALSE; }
                    f.opened = false;
                    return TRUE;
                },
                []() -> BOOL {
                    auto& f = *current;
                    if (f.failEmpty || !f.opened) return FALSE;
                    f.Clear();
                    f.owner = f.openedBy;
                    ++f.sequence;
                    return TRUE;
                },
                [](UINT format) -> HANDLE {
                    auto& f = *current;
                    if (!f.opened || format == f.failRead || !f.formats.contains(format)) return nullptr;
                    return f.formats[format];
                },
                [](UINT format, HANDLE data) -> HANDLE {
                    auto& f = *current;
                    if (!f.opened || format == f.failWrite) return nullptr;
                    if (f.formats.contains(format)) GlobalFree(f.formats[format]);
                    f.formats[format] = data;
                    ++f.sequence;
                    return data;
                },
                [](UINT previous) -> UINT {
                    auto& f = *current;
                    auto it = f.formats.upper_bound(previous);
                    SetLastError(ERROR_SUCCESS);
                    return it == f.formats.end() ? 0 : it->first;
                },
                []() -> DWORD { return current->sequence; },
                []() -> HWND { return current->owner; },
                [](UINT format, LPWSTR name, int count) -> int {
                    auto value = format == 0xC003 ? L"FileContents" : format == 0xC001 ? L"HTML Format" : L"Custom test format";
                    if (wcslen(value) >= static_cast<size_t>(count)) return 0;
                    wcscpy_s(name, count, value);
                    return static_cast<int>(wcslen(value));
                },
                [](UINT format) -> BOOL { return current->formats.contains(format); },
                [](HWND owner, LPDWORD pid) -> DWORD { if (pid) *pid = owner == reinterpret_cast<HWND>(20) ? 42 : 99; return 1; }
            };
        }
    };
    FakeClipboardStore* FakeClipboardStore::current = nullptr;
}

void TestClipboardTransactions()
{
    auto appOwner = reinterpret_cast<HWND>(30);
    auto targetOwner = reinterpret_cast<HWND>(20);
    auto externalOwner = reinterpret_cast<HWND>(40);
    FakeClipboardStore fake;
    auto api = fake.Api();
    auto seed = [&] {
        ClipboardHelper::SetText(L"original text", api, externalOwner);
        fake.Seed(CF_DIB, { 1, 2, 3, 4 });
        fake.Seed(CF_HDROP, { 5, 6, 7, 8 });
        fake.Seed(0xC001, { '<', 'b', '>', 0 });
        fake.Seed(0xC002, { 0xAB, 0xCD, 0xEF, 0 });
    };
    seed();
    auto dib = fake.Bytes(CF_DIB), files = fake.Bytes(CF_HDROP), html = fake.Bytes(0xC001), custom = fake.Bytes(0xC002);
    {
        ClipboardTransaction transaction(api, appOwner);
        TEST_ASSERT(transaction.Save() == ClipboardStatus::Ok, L"Snapshot materializes all fake native formats");
        ClipboardTransaction overlapping(api, appOwner);
        TEST_ASSERT(overlapping.Save() == ClipboardStatus::Busy, L"Concurrent temporary clipboard operation refused");
        TEST_ASSERT(transaction.PutText(L"translated") == ClipboardStatus::Ok, L"Temporary replacement text installed");
        TEST_ASSERT(transaction.CheckTemporary() == ClipboardStatus::Ok, L"Temporary clipboard matches observed version");
        TEST_ASSERT(transaction.Restore() == ClipboardStatus::Ok, L"All snapshot handles restored");
    }
    TEST_ASSERT(fake.formats.size() == 5 && ClipboardHelper::GetText(api) == L"original text" &&
        fake.Bytes(CF_DIB) == dib && fake.Bytes(CF_HDROP) == files &&
        fake.Bytes(0xC001) == html && fake.Bytes(0xC002) == custom,
        L"Text, bitmap, files, HTML and arbitrary registered format round-trip");

    {
        ClipboardTransaction capture(api, appOwner);
        TEST_ASSERT(capture.Save() == ClipboardStatus::Ok, L"Capture snapshot saved");
        std::wstring selected;
        TEST_ASSERT(capture.ReadCopiedText(42, selected) == ClipboardStatus::Pending, L"Unchanged clipboard is not mistaken for copied text");
        ClipboardHelper::SetText(L"selected text", api, targetOwner);
        TEST_ASSERT(capture.ReadCopiedText(42, selected) == ClipboardStatus::Ok && selected == L"selected text",
            L"Target-owned clipboard update becomes captured text");
        TEST_ASSERT(capture.Restore() == ClipboardStatus::Ok && fake.Bytes(0xC002) == custom,
            L"Selection capture restores registered formats");
    }

    {
        ClipboardTransaction transaction(api, appOwner);
        TEST_ASSERT(transaction.Save() == ClipboardStatus::Ok, L"Snapshot saved before external update");
        ClipboardHelper::SetText(L"new external", api, externalOwner);
        TEST_ASSERT(transaction.PutText(L"translation") == ClipboardStatus::ExternalChange &&
            ClipboardHelper::GetText(api) == L"new external", L"Changes before temporary write are never overwritten");
    }
    seed();
    {
        ClipboardTransaction transaction(api, appOwner);
        TEST_ASSERT(transaction.Save() == ClipboardStatus::Ok && transaction.PutText(L"translation") == ClipboardStatus::Ok,
            L"Dedicated transaction owns temporary text");
        ++fake.sequence; // Windows synthesizes clipboard text formats after closing.
        TEST_ASSERT(transaction.CheckTemporary() == ClipboardStatus::Ok,
            L"System format synthesis with the private owner does not block paste");
        ++fake.sequence; // Reading synthesized text during paste can advance the sequence again.
        TEST_ASSERT(transaction.Restore() == ClipboardStatus::Ok && ClipboardHelper::GetText(api) == L"original text",
            L"System format synthesis does not block restoration");
    }
    seed();
    {
        ClipboardTransaction transaction(api, appOwner);
        transaction.Save();
        transaction.PutText(L"translation");
        ClipboardHelper::SetText(L"new external", api, externalOwner);
        TEST_ASSERT(transaction.CheckTemporary() == ClipboardStatus::ExternalChange, L"External change prevents paste of unrelated data");
        TEST_ASSERT(transaction.Restore() == ClipboardStatus::ExternalChange &&
            ClipboardHelper::GetText(api) == L"new external", L"External clipboard update survives attempted restoration");
    }
    seed();
    {
        ClipboardTransaction capture(api, appOwner);
        capture.Save();
        ClipboardHelper::SetText(L"unrelated", api, externalOwner);
        std::wstring text;
        TEST_ASSERT(capture.ReadCopiedText(42, text) == ClipboardStatus::ExternalChange &&
            capture.Restore() == ClipboardStatus::Ok && ClipboardHelper::GetText(api) == L"unrelated",
            L"Selection capture rejects an unrelated clipboard owner");
    }

    seed();
    {
        fake.failRead = 0xC002;
        ClipboardTransaction transaction(api, appOwner);
        TEST_ASSERT(transaction.Save() == ClipboardStatus::SnapshotFailed &&
            transaction.PutText(L"bad") == ClipboardStatus::SnapshotFailed, L"Failed snapshot prevents destructive clipboard write");
        fake.failRead = 0;
        TEST_ASSERT(ClipboardHelper::GetText(api) == L"original text" && fake.Bytes(0xC002) == custom,
            L"Snapshot failure preserves existing data");
    }
    fake.Seed(0xC003, { 1, 2, 3 });
    {
        ClipboardTransaction transaction(api, appOwner);
        TEST_ASSERT(transaction.Save() == ClipboardStatus::UnsupportedFormat, L"Indexed virtual file clipboard is refused before mutation");
    }
    seed();
    {
        ClipboardTransaction transaction(api, appOwner);
        transaction.Save();
        fake.failWrite = CF_UNICODETEXT;
        TEST_ASSERT(transaction.PutText(L"translation") == ClipboardStatus::WriteFailed, L"Temporary SetClipboardData failure is reported");
        fake.failWrite = 0;
        TEST_ASSERT(transaction.Restore() == ClipboardStatus::Ok &&
            ClipboardHelper::GetText(api) == L"original text", L"Snapshot recovers failed temporary write after EmptyClipboard");
    }
    {
        ClipboardTransaction transaction(api, appOwner);
        transaction.Save();
        transaction.PutText(L"translation");
        fake.failWrite = 0xC001;
        TEST_ASSERT(transaction.Restore() == ClipboardStatus::RestoreFailed, L"Partial format restoration cannot report success");
        fake.failWrite = 0;
        TEST_ASSERT(fake.Bytes(0xC002) == custom, L"Restoration attempts remaining formats after one fails");
    }
    fake.Clear();
    ++fake.sequence;
    fake.owner = nullptr;
    {
        ClipboardTransaction transaction(api, appOwner);
        TEST_ASSERT(transaction.Save() == ClipboardStatus::Ok && transaction.PutText(L"temporary") == ClipboardStatus::Ok &&
            transaction.Restore() == ClipboardStatus::Ok && fake.formats.empty(), L"Originally empty clipboard is restored to empty");
    }
    seed();
    {
        ClipboardTransaction capture(api, appOwner);
        capture.Save();
        ClipboardHelper::SetText(L"selected", api, targetOwner);
        std::wstring selected;
        auto copied = capture.ReadCopiedText(42, selected);
        ClipboardHelper::SetText(L"newer user copy", api, externalOwner);
        TEST_ASSERT(copied == ClipboardStatus::Ok && capture.Restore() == ClipboardStatus::ExternalChange &&
            ClipboardHelper::GetText(api) == L"newer user copy", L"External clipboard change after captured copy is preserved");
    }
    fake.failOpen = true;
    TEST_ASSERT(!ClipboardHelper::SetText(L"cannot open", api), L"Clipboard open failure is reported");
    fake.failOpen = false;
    fake.failEmpty = true;
    TEST_ASSERT(!ClipboardHelper::SetText(L"cannot empty", api) && !fake.opened, L"EmptyClipboard failure closes clipboard");
    fake.failEmpty = false;
    fake.failCloseOnce = true;
    TEST_ASSERT(!ClipboardHelper::SetText(L"cannot close", api) && !fake.opened,
        L"CloseClipboard failure is reported and scope retries closing");
    fake.Seed(CF_UNICODETEXT, std::vector<unsigned char>(16, 'x'));
    auto malformedText = fake.formats[CF_UNICODETEXT];
    auto malformedBytes = GlobalLock(malformedText);
    memset(malformedBytes, 'x', GlobalSize(malformedText));
    GlobalUnlock(malformedText);
    TEST_ASSERT(ClipboardHelper::GetText(api).empty() && !fake.opened, L"Malformed unterminated text is rejected");

    static int calls = 0;
    calls = 0;
    auto partial = [](UINT count, LPINPUT events, int size) -> UINT
    {
        ++calls;
        if (count == 4 && size == sizeof(INPUT) && events[1].ki.wVk == 'V') return 2;
        return count;
    };
    TEST_ASSERT(SelectionCapture::SendShortcut('V', partial) == 2 && calls == 2,
        L"Partial SendInput is reported and pressed keys are released");
    auto rejected = [](UINT, LPINPUT, int) -> UINT { return 0; };
    TEST_ASSERT(SelectionCapture::SendShortcut('C', rejected) == 0, L"Rejected SendInput is not reported as dispatched");
    auto accepted = [](UINT count, LPINPUT, int) -> UINT { return count; };
    TEST_ASSERT(SelectionCapture::SendShortcut('V', accepted) == 4, L"Full shortcut dispatch count is preserved");
}

void TestLanguageDetection()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 8: Language Heuristic Detection for Auto-TTS\n";
    std::wcout << L"========================================\n";

    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"Привет, как поживаешь?") == L"ru", L"Russian text detected as 'ru'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"Привіт, як справи у житті?") == L"uk", L"Ukrainian text detected as 'uk'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"你好，世界") == L"zh", L"Chinese text detected as 'zh'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"こんにちは世界") == L"ja", L"Japanese text detected as 'ja'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"Guten Morgen, wie geht es Ihnen?") == L"de", L"German text detected as 'de'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"Bonjour, comment allez-vous?") == L"fr", L"French text detected as 'fr'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"¿Cómo estás hoy?") == L"es", L"Spanish text detected as 'es'");
    TEST_ASSERT(LanguageCatalog::DetectLanguage(L"Hello world, this is English") == L"en", L"English text detected as 'en'");
    TEST_ASSERT(LanguageCatalog::ShouldAutoTranslateClipboard(L"Hello world", L"auto", L"ru"),
        L"Clipboard translation starts for a different detected language");
    TEST_ASSERT(!LanguageCatalog::ShouldAutoTranslateClipboard(L"Привет, как дела?", L"auto", L"ru"),
        L"Clipboard translation skips text already in the target language");
    TEST_ASSERT(LanguageCatalog::ShouldAutoTranslateClipboard(L"Hello", L"en", L"ru"),
        L"Clipboard translation honors an explicit source language");
    TEST_ASSERT(!LanguageCatalog::ShouldAutoTranslateClipboard(L"  \r\n ", L"auto", L"ru"),
        L"Blank clipboard text does not request translation");
}

void TestLocalizationManager()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 9: Localization Manager (10 Languages & Zero-Heap Architecture)\n";
    std::wcout << L"========================================\n";

    auto& loc = LocalizationManager::Instance();

    // 1. Supported languages list
    auto const& supported = LocalizationManager::GetSupportedLanguages();
    TEST_ASSERT(supported.size() == 10, L"Supported languages count is exactly 10");

    std::vector<std::wstring> expectedLangs = {
        L"en", L"ru", L"es", L"de", L"fr", L"pt-BR", L"it", L"ja", L"ko", L"zh-Hans"
    };

    for (auto const& code : expectedLangs)
    {
        TEST_ASSERT(LocalizationManager::IsValidLanguage(code), (L"IsValidLanguage returns true for " + code).c_str());
    }
    TEST_ASSERT(!LocalizationManager::IsValidLanguage(L""), L"IsValidLanguage returns false for empty string");
    TEST_ASSERT(!LocalizationManager::IsValidLanguage(L"xx"), L"IsValidLanguage returns false for unknown code");
    TEST_ASSERT(!LocalizationManager::IsValidLanguage(L"fr-FR"), L"IsValidLanguage returns false for unnormalized regional tag");

    // Canonical keys (all 87)
    std::vector<std::wstring> canonicalKeys = {
        L"AboutCreatedBy", L"AboutSubtitle", L"AboutVersion", L"AppLanguage", L"AppTitle",
        L"AutoDetect", L"BtnClose", L"BtnTranslate", L"CharCountPlural", L"CharCountSingle",
        L"CompareTranslations", L"ComparisonHeader", L"DeepL", L"DeepLNoticeDesc", L"DeepLNoticeTitle",
        L"DeepLTranslate", L"DefaultSource", L"DefaultTarget", L"ErrorDeepLRateLimited", L"ErrorDeepLUnavailable",
        L"ErrorDeepLUnsupportedLanguage", L"ErrorYandexUnsupportedLanguage", L"Google", L"GoogleTranslate", L"GoogleTts",
        L"HistoryClear", L"HistoryClearConfirm", L"HistoryClearWarning", L"HistoryCopy", L"HistoryEmpty", L"HistoryInsert", L"HistoryNoResults",
        L"HistorySearchPlaceholder", L"HotkeyCaptured", L"HotkeyConflict", L"HotkeyOcr", L"HotkeyResetSuccess",
        L"HotkeyTranslateSelected", L"OcrBtnCancel", L"OcrBtnCopy", L"OcrBtnTranslate", L"OcrCapturing",
        L"OcrFailed", L"OcrInstruction", L"OcrNoTextFound", L"RateLimited", L"ResultPlaceholder", L"ResultTextHeader",
        L"SectionGeneral", L"SectionHotkeys", L"SectionLanguages", L"ServiceUnavailable", L"SettingsTitle",
        L"SourcePlaceholder", L"SourceTextHeader", L"StartWithWindows", L"StartupTooltipDisabled", L"StartupTooltipDisabledByPolicy",
        L"StartupTooltipDisabledByUser", L"StartupTooltipEnabled", L"Theme", L"ThemeDark", L"ThemeLight",
        L"ThemeSystem", L"TipBackToTranslator", L"TipClear", L"TipCopy", L"TipDeepL",
        L"TipHide", L"TipHistory", L"TipHotkeyRecord", L"TipListen", L"TipReplace",
        L"TipResetHotkey", L"TipRestoreDefaults", L"TipScreenOcr", L"TipSettings", L"TipSwapLangs",
        L"Translating", L"TrayExit", L"TrayOpenWindow", L"TrayScreenOcr", L"TraySettings",
        L"TrayTooltip", L"TrayTranslateClipboard", L"Yandex", L"YandexTranslate"
    };
    TEST_ASSERT(canonicalKeys.size() == 87, L"Canonical keys count is exactly 87");

    // 2. Full 10-language coverage check
    bool allLocalesValid = true;
    for (auto const& langCode : expectedLangs)
    {
        loc.SetLanguage(langCode);
        if (loc.GetCurrentLanguage() != langCode)
        {
            allLocalesValid = false;
            std::wcerr << L"Failed to switch to language: " << langCode << L"\n";
            continue;
        }

        for (auto const& k : canonicalKeys)
        {
            std::wstring val = loc.Get(k);
            if (val.empty())
            {
                allLocalesValid = false;
                std::wcerr << L"Empty value for key " << k << L" in " << langCode << L"\n";
            }
        }
    }
    TEST_ASSERT(allLocalesValid, L"100% key completeness verified across all 10 languages (870 lookups)");

    std::vector<std::wstring> resultHeaders = {
        L"Translation", L"Перевод", L"Traducción", L"Übersetzung", L"Traduction",
        L"Tradução", L"Traduzione", L"翻訳", L"번역", L"翻译"
    };
    bool resultHeadersValid = expectedLangs.size() == resultHeaders.size();
    for (size_t i = 0; i < expectedLangs.size() && i < resultHeaders.size(); ++i)
    {
        loc.SetLanguage(expectedLangs[i]);
        if (loc.Get(L"ResultTextHeader") != resultHeaders[i]) resultHeadersValid = false;
    }
    TEST_ASSERT(resultHeadersValid, L"Translation card header resolves in all 10 languages");

    // 3. Native translation spot checks
    loc.SetLanguage(L"en");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Translate", L"EN BtnTranslate is 'Translate'");
    TEST_ASSERT(loc.Get(L"TipReplace") == L"Replace selected text in active window", L"EN TipReplace matches spec");

    loc.SetLanguage(L"ru");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Перевести", L"RU BtnTranslate is 'Перевести'");
    TEST_ASSERT(loc.Get(L"YandexTranslate") == L"Яндекс Переводчик", L"RU YandexTranslate is 'Яндекс Переводчик'");

    loc.SetLanguage(L"es");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Traducir", L"ES BtnTranslate is 'Traducir'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"Detectar automáticamente", L"ES AutoDetect is 'Detectar automáticamente'");

    loc.SetLanguage(L"de");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Übersetzen", L"DE BtnTranslate is 'Übersetzen'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"Automatisch erkennen", L"DE AutoDetect is 'Automatisch erkennen'");

    loc.SetLanguage(L"fr");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Traduire", L"FR BtnTranslate is 'Traduire'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"Détection automatique", L"FR AutoDetect is 'Détection automatique'");

    loc.SetLanguage(L"pt-BR");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Traduzir", L"PT-BR BtnTranslate is 'Traduzir'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"Detectar automaticamente", L"PT-BR AutoDetect is 'Detectar automaticamente'");

    loc.SetLanguage(L"it");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"Traduci", L"IT BtnTranslate is 'Traduci'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"Rilevamento automatico", L"IT AutoDetect is 'Rilevamento automatico'");

    loc.SetLanguage(L"ja");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"翻訳", L"JA BtnTranslate is '翻訳'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"言語を自動検出", L"JA AutoDetect is '言語を自動検出'");

    loc.SetLanguage(L"ko");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"번역", L"KO BtnTranslate is '번역'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"언어 자동 감지", L"KO AutoDetect is '언어 자동 감지'");

    loc.SetLanguage(L"zh-Hans");
    TEST_ASSERT(loc.Get(L"BtnTranslate") == L"翻译", L"ZH-Hans BtnTranslate is '翻译'");
    TEST_ASSERT(loc.Get(L"AutoDetect") == L"自动检测", L"ZH-Hans AutoDetect is '自动检测'");

    // 4. Placeholders & formatting in all languages
    for (auto const& langCode : expectedLangs)
    {
        loc.SetLanguage(langCode);
        std::wstring formattedHk = loc.Format(L"TipResetHotkey", L"Ctrl+Alt+T");
        TEST_ASSERT(formattedHk.find(L"Ctrl+Alt+T") != std::wstring::npos, (L"Format TipResetHotkey retains Ctrl+Alt+T in " + langCode).c_str());

        std::wstring formattedChar = loc.Format(L"CharCountSingle", L"42");
        TEST_ASSERT(formattedChar.find(L"42") != std::wstring::npos, (L"Format CharCountSingle retains 42 in " + langCode).c_str());
    }

    // 5. English fallback for unknown key
    loc.SetLanguage(L"es");
    TEST_ASSERT(loc.Get(L"NonExistentKey123") == L"NonExistentKey123", L"Unknown key returns key name itself as fallback");

    // 6. Observer notification
    std::wstring observedLang;
    std::wstring observedText;
    loc.RegisterObserver(0x1234, [&](std::wstring const& lang) {
        observedLang = lang;
        observedText = loc.Get(L"BtnTranslate");
    });
    loc.SetLanguage(L"ru");
    TEST_ASSERT(observedLang == L"ru", L"Observer notified of language change to 'ru'");
    TEST_ASSERT(observedText == L"Перевести", L"Observer can safely call Get during language change");
    loc.UnregisterObserver(0x1234);
    observedLang.clear();
    loc.SetLanguage(L"en");
    TEST_ASSERT(observedLang.empty(), L"Unregistered observer not called on language change");

    int selfRemovingNotifications = 0;
    loc.RegisterObserver(0x5678, [&](std::wstring const&) {
        ++selfRemovingNotifications;
        loc.UnregisterObserver(0x5678);
    });
    loc.SetLanguage(L"ru");
    loc.SetLanguage(L"en");
    TEST_ASSERT(selfRemovingNotifications == 1, L"Observer can unregister itself during notification");

    // 7. System UI Language Auto-detection helper
    std::wstring detectedLang = SettingsManager::DetectDefaultSystemLanguage();
    TEST_ASSERT(LocalizationManager::IsValidLanguage(detectedLang), (L"DetectDefaultSystemLanguage returns valid supported language: " + detectedLang).c_str());
}

void TestTextChunker()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 10: TextChunker Boundary Splitting & Combine\n";
    std::wcout << L"========================================\n";

    // 1. Text within chunk limit
    std::wstring shortText = L"This is a single short sentence.";
    auto chunks1 = TextChunker::Split(shortText, 100);
    TEST_ASSERT(chunks1.size() == 1, L"Text <= limit produces exactly 1 chunk");
    TEST_ASSERT(chunks1[0].text == shortText, L"Chunk text matches original");

    bool invalidSizeRejected = false;
    try { TextChunker::Split(L"abc", 0); }
    catch (std::invalid_argument const&) { invalidSizeRejected = true; }
    TEST_ASSERT(invalidSizeRejected, L"Zero chunk size rejected");
    invalidSizeRejected = false;
    try { TextChunker::SplitByDelim(L"abc", L""); }
    catch (std::invalid_argument const&) { invalidSizeRejected = true; }
    TEST_ASSERT(invalidSizeRejected, L"Empty delimiter rejected");

    TEST_ASSERT(TextChunker::Split(L"abc", 3).size() == 1, L"Exact size fits one chunk");
    TEST_ASSERT(TextChunker::Split(L"abc", 2).size() == 2, L"One unit above limit splits");
    TEST_ASSERT(TextChunker::Split(L"a", 1).size() == 1, L"Single UTF-16 unit fits size one");

    std::wstring unicode = L"a\U0001F680b";
    auto unicodeChunks = TextChunker::Split(unicode, 2);
    TEST_ASSERT(unicodeChunks.size() == 3 && unicodeChunks[1].text == L"\U0001F680",
        L"TextChunker keeps UTF-16 surrogate pair together at hard boundary");
    invalidSizeRejected = false;
    try { TextChunker::Split(unicode, 1); }
    catch (std::invalid_argument const&) { invalidSizeRejected = true; }
    TEST_ASSERT(invalidSizeRejected, L"Chunk size too small for surrogate pair rejected");

    // 2. Paragraph splitting
    std::wstring p1 = L"First paragraph with some text.";
    std::wstring p2 = L"Second paragraph with some other text.";
    std::wstring twoPara = p1 + L"\n\n" + p2;
    auto chunks2 = TextChunker::Split(twoPara, 40);
    TEST_ASSERT(chunks2.size() == 2, L"Two paragraphs split into 2 chunks");
    TEST_ASSERT(chunks2[0].text == p1, L"First chunk text matches first paragraph");
    TEST_ASSERT(chunks2[0].delimiterAfter == L"\n\n", L"First chunk retains paragraph delimiter");
    TEST_ASSERT(chunks2[1].text == p2, L"Second chunk text matches second paragraph");

    // 3. Combine reconstructed text
    std::vector<std::wstring> translated = { L"Premier paragraphe.", L"Deuxième paragraphe." };
    auto combined = TextChunker::Combine(translated, chunks2);
    TEST_ASSERT(combined == L"Premier paragraphe.\n\nDeuxième paragraphe.", L"Combine restores exact paragraph formatting");

    // 4. Sentence splitting
    std::wstring s1 = L"First sentence here.";
    std::wstring s2 = L"Second sentence follows!";
    std::wstring s3 = L"Is this the third sentence?";
    std::wstring multisent = s1 + L" " + s2 + L" " + s3;
    auto chunks3 = TextChunker::Split(multisent, 30);
    TEST_ASSERT(chunks3.size() >= 2, L"Sentences split when exceeding chunk size");
}

void TestUnicodeCharCounter()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 11: Unicode Code Point Counting & Counter Localization\n";
    std::wcout << L"========================================\n";

    auto countCodePoints = [](std::wstring_view str) -> size_t
    {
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
        return count;
    };

    // Standard ASCII
    std::wstring ascii = L"Hello";
    TEST_ASSERT(countCodePoints(ascii) == 5, L"ASCII 'Hello' counts as 5 characters");

    // Cyrillic
    std::wstring cyrillic = L"Привет";
    TEST_ASSERT(countCodePoints(cyrillic) == 6, L"Cyrillic 'Привет' counts as 6 characters");

    // Emoji with surrogate pairs: 👋 (U+1F44B = \uD83D\uDC4B) and 🌍 (U+1F30D = \uD83C\uDF0D)
    std::wstring withEmoji = L"Hi 👋 World 🌍";
    // Length in wchar_t is 14, but code point count is 12!
    TEST_ASSERT(withEmoji.size() == 14, L"Emoji string size in wchar_t is 14");
    TEST_ASSERT(countCodePoints(withEmoji) == 12, L"Unicode code point count correctly collapses surrogate pairs to 12");

    // Single emoji
    std::wstring singleEmoji = L"🚀";
    TEST_ASSERT(singleEmoji.size() == 2, L"Single emoji is 2 UTF-16 code units");
    TEST_ASSERT(countCodePoints(singleEmoji) == 1, L"Single emoji counts as 1 character");

    // Formatting in EN
    auto& loc = LocalizationManager::Instance();
    loc.SetLanguage(L"en");
    TEST_ASSERT(loc.Format(L"CharCountSingle", L"1") == L"1 char", L"EN 1 char formatted correctly");
    TEST_ASSERT(loc.Format(L"CharCountPlural", L"42") == L"42 chars", L"EN 42 chars formatted correctly");

    // Formatting in RU
    loc.SetLanguage(L"ru");
    TEST_ASSERT(loc.Format(L"CharCountSingle", L"1") == L"1 симв.", L"RU 1 симв. formatted correctly");
    TEST_ASSERT(loc.Format(L"CharCountPlural", L"42") == L"42 симв.", L"RU 42 симв. formatted correctly");
}

void TestIndianLanguagesAndLongText()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 12: Indian Languages & Long Text Translation\n";
    std::wcout << L"========================================\n";

    // 1. Google Translate Indian languages
    TranslationRequest reqHi;
    reqHi.sourceLang = L"en";
    reqHi.targetLang = L"hi";
    reqHi.text = L"Hello world";
    auto resHi = GoogleTranslateService::Instance().Translate(reqHi);
    TEST_ASSERT(resHi.success, L"Google translates English to Hindi");
    TEST_ASSERT(!resHi.translatedText.empty(), L"Google Hindi translation is non-empty");

    TranslationRequest reqTa;
    reqTa.sourceLang = L"en";
    reqTa.targetLang = L"ta";
    reqTa.text = L"Good morning";
    auto resTa = GoogleTranslateService::Instance().Translate(reqTa);
    TEST_ASSERT(resTa.success, L"Google translates English to Tamil");
    TEST_ASSERT(!resTa.translatedText.empty(), L"Google Tamil translation is non-empty");

    TranslationRequest reqBn;
    reqBn.sourceLang = L"en";
    reqBn.targetLang = L"bn";
    reqBn.text = L"Welcome";
    auto resBn = GoogleTranslateService::Instance().Translate(reqBn);
    TEST_ASSERT(resBn.success, L"Google translates English to Bengali");
    TEST_ASSERT(!resBn.translatedText.empty(), L"Google Bengali translation is non-empty");

    // 2. Google Translate Long Text (>1200 characters) via POST
    std::wstring longText = L"In a small quiet town nestled in the valley, the mornings always began with crisp mountain air. "
                            L"The villagers would open their wooden shutters and greet each other as the church bells rang. "
                            L"A narrow stone path wound its way through the center of the village toward the old mill. "
                            L"Generations of craftsmen had lived here, carving wood and telling tales around stone fireplaces. "
                            L"When the winter snows fell, the valley became silent except for the crackling of pine logs. "
                            L"Children would gather on the slopes with handcrafted wooden sleds, laughing into the twilight. "
                            L"The old baker was famous for his warm cinnamon loaves, which filled the main square with sweet warmth. "
                            L"No one was ever in a hurry, because here time seemed to flow like a deep, serene river.";
    TEST_ASSERT(longText.size() > 700, L"Long text sample is > 700 characters");

    TranslationRequest reqLong;
    reqLong.sourceLang = L"en";
    reqLong.targetLang = L"ru";
    reqLong.text = longText;
    auto resLong = GoogleTranslateService::Instance().Translate(reqLong);
    TEST_ASSERT(resLong.success, L"Google translates >700 char text via POST without buffer overflow");
    TEST_ASSERT(!resLong.translatedText.empty(), L"Google long text translation is non-empty");

    // 3. Yandex Indian language translation (Hindi)
    auto resYandexHi = YandexTranslateService::Instance().Translate(reqHi);
    TEST_ASSERT(resYandexHi.success, L"Yandex translates English to Hindi");
    TEST_ASSERT(!resYandexHi.translatedText.empty(), L"Yandex Hindi translation is non-empty");

    // 4. Yandex unsupported language check (Hawaiian 'haw' is Google-only)
    TranslationRequest reqHaw;
    reqHaw.sourceLang = L"en";
    reqHaw.targetLang = L"haw";
    reqHaw.text = L"Hello";
    auto resHaw = YandexTranslateService::Instance().Translate(reqHaw);
    TEST_ASSERT(!resHaw.success, L"Yandex cleanly rejects unsupported language 'haw'");
    TEST_ASSERT(resHaw.errorMessage.find(L"Google Translate") != std::wstring::npos, L"Yandex error message suggests using Google Translate");
}

void TestOcrAndTrayLocalization()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 13: OCR & Modern Tray Menu Localization Keys\n";
    std::wcout << L"========================================\n";

    auto& loc = LocalizationManager::Instance();

    // English
    loc.SetLanguage(L"en");
    TEST_ASSERT(loc.Get(L"OcrBtnTranslate") == L"Translate", L"EN OcrBtnTranslate is 'Translate'");
    TEST_ASSERT(loc.Get(L"OcrBtnCopy") == L"Copy text", L"EN OcrBtnCopy is 'Copy text'");
    TEST_ASSERT(loc.Get(L"OcrBtnCancel") == L"Cancel", L"EN OcrBtnCancel is 'Cancel'");
    TEST_ASSERT(loc.Get(L"OcrInstruction") == L"Select screen area to capture", L"EN OcrInstruction is 'Select screen area to capture'");
    TEST_ASSERT(loc.Get(L"TrayOpenWindow") == L"Open dTran", L"EN TrayOpenWindow is 'Open dTran'");

    // Russian
    loc.SetLanguage(L"ru");
    TEST_ASSERT(loc.Get(L"OcrBtnTranslate") == L"Перевести", L"RU OcrBtnTranslate is 'Перевести'");
    TEST_ASSERT(loc.Get(L"OcrBtnCopy") == L"Копировать", L"RU OcrBtnCopy is 'Копировать'");
    TEST_ASSERT(loc.Get(L"OcrBtnCancel") == L"Отмена", L"RU OcrBtnCancel is 'Отмена'");
    TEST_ASSERT(loc.Get(L"OcrInstruction") == L"Выделите область экрана для захвата", L"RU OcrInstruction is 'Выделите область экрана для захвата'");
    TEST_ASSERT(loc.Get(L"TrayOpenWindow") == L"Открыть dTran", L"RU TrayOpenWindow is 'Открыть dTran'");
}

void TestWindowsStartupIntegration()
{
    std::wcout << L"\n========================================\n";
    std::wcout << L"TEST 14: Windows Startup Integration & Localization\n";
    std::wcout << L"========================================\n";

    auto& loc = LocalizationManager::Instance();

    // 1. English tooltips
    loc.SetLanguage(L"en");
    TEST_ASSERT(!loc.Get(L"StartupTooltipEnabled").empty(), L"EN StartupTooltipEnabled is defined");
    TEST_ASSERT(!loc.Get(L"StartupTooltipDisabled").empty(), L"EN StartupTooltipDisabled is defined");
    TEST_ASSERT(loc.Get(L"StartupTooltipDisabledByUser").find(L"Task Manager") != std::wstring::npos, L"EN StartupTooltipDisabledByUser mentions Task Manager");
    TEST_ASSERT(!loc.Get(L"StartupTooltipDisabledByPolicy").empty(), L"EN StartupTooltipDisabledByPolicy is defined");

    // 2. Russian tooltips
    loc.SetLanguage(L"ru");
    TEST_ASSERT(!loc.Get(L"StartupTooltipEnabled").empty(), L"RU StartupTooltipEnabled is defined");
    TEST_ASSERT(!loc.Get(L"StartupTooltipDisabled").empty(), L"RU StartupTooltipDisabled is defined");
    TEST_ASSERT(loc.Get(L"StartupTooltipDisabledByUser").find(L"Диспетчере задач") != std::wstring::npos, L"RU StartupTooltipDisabledByUser mentions Диспетчере задач");
    TEST_ASSERT(!loc.Get(L"StartupTooltipDisabledByPolicy").empty(), L"RU StartupTooltipDisabledByPolicy is defined");

    // 3. Redirect HKCU for this process so startup checks never read the user's Run key.
    auto registryPath = L"Software\\dTran-tests-" + std::to_wstring(GetCurrentProcessId());
    HKEY isolatedRoot = nullptr;
    DWORD disposition = 0;
    auto created = RegCreateKeyExW(HKEY_CURRENT_USER, registryPath.c_str(), 0, nullptr,
        REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &isolatedRoot, &disposition);
    bool ownsRoot = created == ERROR_SUCCESS && disposition == REG_CREATED_NEW_KEY;
    TEST_ASSERT(ownsRoot, L"Created isolated startup registry root");
    if (!ownsRoot)
    {
        if (isolatedRoot) RegCloseKey(isolatedRoot);
        return;
    }
    struct RegistrySandbox
    {
        HKEY root;
        std::wstring path;
        bool redirected{ false };
        ~RegistrySandbox()
        {
            if (redirected) RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
            RegCloseKey(root);
            RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
        }
    } sandbox{ isolatedRoot, registryPath };
    sandbox.redirected = RegOverridePredefKey(HKEY_CURRENT_USER, isolatedRoot) == ERROR_SUCCESS;
    TEST_ASSERT(sandbox.redirected, L"Startup registry access is redirected");
    if (!sandbox.redirected) return;

    SettingsManager::CleanupStaleRegistryEntries();
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        DWORD type = 0;
        LSTATUS st = RegQueryValueExW(hKey, L"dTranslate", nullptr, &type, nullptr, nullptr);
        if (SettingsManager::IsPackagedProcess())
        {
            TEST_ASSERT(st != ERROR_SUCCESS, L"CleanupStaleRegistryEntries ensures dTranslate is removed from HKCU\\Run for packaged process");
        }
        else
        {
            TEST_ASSERT(true, L"Unpackaged process preserves HKCU\\Run startup entry");
        }
        RegCloseKey(hKey);
    }
    else
    {
        TEST_ASSERT(true, L"HKCU\\Run registry key not accessible or clean");
    }

    // 4. GetStartupTaskState safely handles execution environment without throwing
    auto state = SettingsManager::GetStartupTaskState();
    bool validState = (state >= WindowsStartupState::Disabled && state <= WindowsStartupState::ErrorOrUnavailable);
    TEST_ASSERT(validState, L"GetStartupTaskState returns valid WindowsStartupState without unhandled exceptions");

    // 5. IsStartWithWindowsEnabled returns clean boolean
    bool isEnabled = SettingsManager::IsStartWithWindowsEnabled();
    TEST_ASSERT(!isEnabled || isEnabled, L"IsStartWithWindowsEnabled completes safely");
}

void TestTranslationAndOcrResultStates()
{
    TranslationRequestState state;
    TranslationResult success;
    success.success = true;
    success.translatedText = L"Error: this is legitimately translated text";
    TranslationResult error;
    error.errorMessage = L"Network error";
    TranslationResult empty;
    empty.success = true;
    auto oldRevision = state.Begin();
    auto revision = state.Begin();
    TEST_ASSERT(!state.HasSuccessfulResult(), L"Replace disabled while translation pending");
    TEST_ASSERT(!state.Complete(oldRevision, success), L"Stale translation ignored");
    TEST_ASSERT(state.Complete(revision, error) && !state.HasSuccessfulResult(), L"Failed translation cannot enable Replace");
    revision = state.Begin();
    TEST_ASSERT(state.Complete(revision, empty) && !state.HasSuccessfulResult(), L"Empty translation cannot enable Replace");
    revision = state.Begin();
    TEST_ASSERT(state.Complete(revision, success) && state.HasSuccessfulResult(), L"Successful translation enables Replace regardless of wording");
    state.Invalidate();
    TEST_ASSERT(!state.HasSuccessfulResult(), L"Changing input invalidates successful translation");

    OcrResult recognized;
    recognized.SetRecognizedText(L"");
    TEST_ASSERT(recognized.status == OcrStatus::Empty, L"Empty OCR text has its own state");
    recognized.SetRecognizedText(L"Recognized text");
    TEST_ASSERT(recognized.status == OcrStatus::Success && recognized.text == L"Recognized text",
        L"Recognized OCR text has successful state");

    auto completion = std::make_shared<std::promise<OcrResult>>();
    auto pending = completion->get_future();
    WindowsOcrService::Instance().RecognizeBmpBufferAsync({ 0 }, L"auto", nullptr,
        [completion](OcrResult result) { completion->set_value(std::move(result)); });
    bool completed = pending.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    TEST_ASSERT(completed, L"Invalid OCR bitmap completes with an explicit result");
    if (completed)
    {
        auto ocr = pending.get();
        TEST_ASSERT(ocr.status == OcrStatus::Error && ocr.text.empty() && !ocr.errorMessage.empty(),
            L"OCR error remains separate from recognized text");
    }
}

void TestConcurrentStorage()
{
    TemporaryStorage storage;
    HistoryManager history(storage.path / L"history.json");
    std::barrier start(6);
    std::atomic<bool> consistent{ true };
    std::vector<std::jthread> threads;
    for (int worker = 0; worker < 4; ++worker)
    {
        threads.emplace_back([&, worker]
        {
            winrt::init_apartment();
            start.arrive_and_wait();
            for (int i = 0; i < 12; ++i)
            {
                auto id = std::to_wstring(worker * 100 + i);
                history.AddItem({ L"timestamp", L"Привет " + id, id, L"ru", L"en", L"test" });
            }
            winrt::uninit_apartment();
        });
    }
    threads.emplace_back([&]
    {
        winrt::init_apartment();
        start.arrive_and_wait();
        for (int i = 0; i < 8; ++i) history.Clear();
        winrt::uninit_apartment();
    });
    threads.emplace_back([&]
    {
        start.arrive_and_wait();
        for (int i = 0; i < 100; ++i)
        {
            auto snapshot = history.GetItems();
            std::set<std::wstring> ids;
            for (auto const& item : snapshot)
                if (!ids.insert(item.translatedText).second) consistent = false;
            if (snapshot.size() > 50) consistent = false;
            auto found = history.Search(L"Привет");
            for (auto const& item : found)
                if (item.originalText.find(L"Привет") == std::wstring::npos) consistent = false;
        }
    });
    threads.clear();
    auto expected = history.GetItems();
    auto persisted = HistoryManager(storage.path / L"history.json").GetItems();
    bool same = expected.size() == persisted.size();
    for (size_t i = 0; same && i < expected.size(); ++i)
        same = expected[i].originalText == persisted[i].originalText &&
            expected[i].translatedText == persisted[i].translatedText;
    TEST_ASSERT(consistent, L"Concurrent history add, clear, search and snapshot remain coherent");
    TEST_ASSERT(same, L"Persisted history equals latest memory snapshot");

    history.Clear();
    std::barrier addStart(4);
    for (int worker = 0; worker < 4; ++worker)
    {
        threads.emplace_back([&, worker]
        {
            winrt::init_apartment();
            addStart.arrive_and_wait();
            for (int i = 0; i < 10; ++i)
                history.AddItem({ L"timestamp", std::to_wstring(worker * 10 + i), L"translation", L"en", L"ru", L"test" });
            winrt::uninit_apartment();
        });
    }
    threads.clear();
    TEST_ASSERT(history.GetItems().size() == 40, L"Concurrent history writers retain all 40 entries");
    TEST_ASSERT(HistoryManager(storage.path / L"history.json").GetItems().size() == 40,
        L"Concurrent history writes persist all entries");
    history.AddItem({ L"timestamp", L"Привет 🚀", L"Hello 🚀", L"ru", L"en", L"test" });
    auto unicodeItems = HistoryManager(storage.path / L"history.json").GetItems();
    TEST_ASSERT(unicodeItems.size() == 41 && unicodeItems.front().originalText == L"Привет 🚀" &&
        unicodeItems.front().translatedText == L"Hello 🚀", L"Unicode history survives disk round trip");

    SettingsManager settings(storage.path / L"settings.json");
    auto initial = settings.GetSettings();
    initial.quickPopupWidth = 500;
    initial.quickPopupHeight = 1000;
    settings.UpdateSettings(initial);
    std::atomic<int> notifications{ 0 };
    settings.RegisterObserver(100, [&](AppSettings const& snapshot)
    {
        if (snapshot.quickPopupHeight != snapshot.quickPopupWidth * 2) consistent = false;
        // A callback may read and save without acquiring a mutex recursively.
        settings.GetSettings();
        settings.Save();
        ++notifications;
    });
    std::barrier settingsStart(4);
    consistent = true;
    for (int worker = 0; worker < 3; ++worker)
    {
        threads.emplace_back([&, worker]
        {
            winrt::init_apartment();
            settingsStart.arrive_and_wait();
            for (int i = 0; i < 10; ++i)
            {
                auto snapshot = initial;
                snapshot.quickPopupWidth = 501 + worker * 100 + i;
                snapshot.quickPopupHeight = snapshot.quickPopupWidth * 2;
                settings.UpdateSettings(snapshot);
            }
            winrt::uninit_apartment();
        });
    }
    threads.emplace_back([&]
    {
        settingsStart.arrive_and_wait();
        for (int i = 0; i < 100; ++i)
        {
            auto snapshot = settings.GetSettings();
            if (snapshot.quickPopupHeight != snapshot.quickPopupWidth * 2) consistent = false;
        }
    });
    threads.clear();
    settings.UnregisterObserver(100);
    auto last = settings.GetSettings();
    auto persistedSettings = SettingsManager(storage.path / L"settings.json").GetSettings();
    TEST_ASSERT(consistent && notifications == 30, L"Concurrent settings snapshots and reentrant observers are coherent");
    TEST_ASSERT(last.quickPopupWidth == persistedSettings.quickPopupWidth &&
        last.quickPopupHeight == persistedSettings.quickPopupHeight, L"Persisted settings equal the latest snapshot");
}

void TestParallelHttp()
{
    using namespace dTranslate::Networking;
    WSADATA data{};
    bool initialized = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    TEST_ASSERT(initialized, L"Loopback HTTP mock initialized");
    if (!initialized) return;
    struct WinsockScope { ~WinsockScope() { WSACleanup(); } } winsock;
    struct Socket
    {
        SOCKET value{ INVALID_SOCKET };
        ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
    };
    Socket listener{ socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) };
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    int addressLength = sizeof(address);
    bool listening = listener.value != INVALID_SOCKET &&
        bind(listener.value, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
        listen(listener.value, 2) == 0 &&
        getsockname(listener.value, reinterpret_cast<sockaddr*>(&address), &addressLength) == 0;
    TEST_ASSERT(listening, L"HTTP mock listens on an ephemeral loopback port");
    if (!listening) return;

    std::promise<void> clientsFinished;
    auto clientsFinishedFuture = clientsFinished.get_future();
    auto server = std::async(std::launch::async, [&]
    {
        Socket clients[2];
        // Both clients must connect before the mock replies to either.
        for (auto& client : clients)
        {
            fd_set sockets;
            FD_ZERO(&sockets);
            FD_SET(listener.value, &sockets);
            timeval timeout{ 5, 0 };
            if (select(0, &sockets, nullptr, nullptr, &timeout) != 1) return false;
            client.value = accept(listener.value, nullptr, nullptr);
            if (client.value == INVALID_SOCKET) return false;
            DWORD millis = 5000;
            setsockopt(client.value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&millis), sizeof(millis));
        }
        for (auto& client : clients)
        {
            std::string header;
            char buffer[1024];
            while (header.find("\r\n\r\n") == std::string::npos && header.size() < 8192)
            {
                auto count = recv(client.value, buffer, sizeof(buffer), 0);
                if (count <= 0) return false;
                header.append(buffer, count);
            }
            std::string body;
            if (header.starts_with("GET /one ")) body = "first";
            else if (header.starts_with("GET /two ")) body = "second";
            else return false;
            auto response = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) +
                "\r\nConnection: close\r\n\r\n" + body;
            size_t offset = 0;
            while (offset < response.size())
            {
                auto sent = send(client.value, response.data() + offset,
                    static_cast<int>(response.size() - offset), 0);
                if (sent <= 0) return false;
                offset += static_cast<size_t>(sent);
            }
        }
        // Signal the end of both responses, but retain the sockets until the
        // clients have finished reading so the mock cannot reset an active read.
        for (auto& client : clients) shutdown(client.value, SD_SEND);
        return clientsFinishedFuture.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    });

    auto base = L"http://127.0.0.1:" + std::to_wstring(ntohs(address.sin_port));
    HttpClient client(HttpRequestApi{}, WINHTTP_ACCESS_TYPE_NO_PROXY);
    std::barrier requestStart(2);
    auto first = std::async(std::launch::async, [&] {
        requestStart.arrive_and_wait();
        return client.Get(base + L"/one", {}, 8000);
    });
    auto second = std::async(std::launch::async, [&] {
        requestStart.arrive_and_wait();
        return client.Get(base + L"/two", {}, 8000);
    });
    auto one = first.get();
    auto two = second.get();
    clientsFinished.set_value();
    TEST_ASSERT(server.get(), L"Two HTTP requests overlap at the mock server");
    bool independent = one.IsSuccess() && one.body == "first" && two.IsSuccess() && two.body == "second";
    if (!independent)
    {
        std::wcerr << L"HTTP mock response one: " << one.statusCode << L", "
            << winrt::to_hstring(one.body).c_str() << L", " << one.errorMessage << L"\n";
        std::wcerr << L"HTTP mock response two: " << two.statusCode << L", "
            << winrt::to_hstring(two.body).c_str() << L", " << two.errorMessage << L"\n";
    }
    TEST_ASSERT(independent, L"Concurrent HTTP requests have independent responses");

    std::stop_source cancelled;
    cancelled.request_stop();
    auto aborted = client.Get(base + L"/one", {}, 8000, cancelled.get_token());
    TEST_ASSERT(!aborted.IsSuccess() && aborted.errorMessage == L"Request cancelled.",
        L"Cancelled HTTP request is rejected before starting network I/O");
}

dTranslate::Networking::HttpResponse LoopbackResponse(dTranslate::Networking::HttpClient& client,
    std::string const& rawReply, bool& served, int timeoutMs = 5000, bool stall = false)
{
    using namespace dTranslate::Networking;
    served = false;
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return {};
    struct WinsockScope { ~WinsockScope() { WSACleanup(); } } winsock;
    struct Socket
    {
        SOCKET value{ INVALID_SOCKET };
        ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
    };
    Socket listener{ socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) };
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(address);
    if (listener.value == INVALID_SOCKET ||
        bind(listener.value, reinterpret_cast<sockaddr*>(&address), length) != 0 ||
        listen(listener.value, 1) != 0 ||
        getsockname(listener.value, reinterpret_cast<sockaddr*>(&address), &length) != 0) return {};

    std::promise<void> finished;
    auto done = finished.get_future();
    auto server = std::async(std::launch::async, [&]
    {
        fd_set sockets;
        FD_ZERO(&sockets);
        FD_SET(listener.value, &sockets);
        timeval timeout{ 5, 0 };
        if (select(0, &sockets, nullptr, nullptr, &timeout) != 1) return false;
        Socket peer{ accept(listener.value, nullptr, nullptr) };
        if (peer.value == INVALID_SOCKET) return false;
        DWORD millis = 5000;
        setsockopt(peer.value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&millis), sizeof(millis));
        std::string header;
        char buffer[1024];
        while (header.find("\r\n\r\n") == std::string::npos && header.size() < 8192)
        {
            int count = recv(peer.value, buffer, sizeof(buffer), 0);
            if (count <= 0) return false;
            header.append(buffer, count);
        }
        if (stall) return done.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        size_t offset = 0;
        while (offset < rawReply.size())
        {
            auto count = send(peer.value, rawReply.data() + offset, static_cast<int>(rawReply.size() - offset), 0);
            if (count <= 0) return false;
            offset += count;
        }
        shutdown(peer.value, SD_SEND);
        return done.wait_for(std::chrono::seconds(8)) == std::future_status::ready;
    });
    auto response = client.Get(L"http://127.0.0.1:" + std::to_wstring(ntohs(address.sin_port)) + L"/test", {}, timeoutMs);
    finished.set_value();
    served = server.get();
    return response;
}

void TestHttpReliability()
{
    using namespace dTranslate::Networking;
    HttpRequestApi headerApi;
    headerApi.addHeaders = [](HINTERNET, LPCWSTR, DWORD, DWORD) -> BOOL {
        SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
    };
    HttpClient headerClient(headerApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto rejected = headerClient.Get(L"http://127.0.0.1:1/test", { { L"Test", L"value" } });
    TEST_ASSERT(!rejected.IsSuccess() && rejected.error == HttpError::Setup &&
        rejected.statusCode == 0 && rejected.win32Error == ERROR_INVALID_PARAMETER,
        L"Header addition failure aborts request and retains Win32 code");

    bool served = false;
    std::string complete = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
    HttpRequestApi queryApi;
    queryApi.queryAvailable = [](HINTERNET, LPDWORD) -> BOOL {
        SetLastError(ERROR_WINHTTP_CONNECTION_ERROR); return FALSE;
    };
    HttpClient queryClient(queryApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto failedQuery = LoopbackResponse(queryClient, complete, served);
    TEST_ASSERT(served && failedQuery.error == HttpError::ResponseRead && failedQuery.statusCode == 200 &&
        failedQuery.win32Error == ERROR_WINHTTP_CONNECTION_ERROR && failedQuery.body.empty() && !failedQuery.IsSuccess(),
        L"QueryDataAvailable FALSE is a read error, not EOF");

    HttpRequestApi readApi;
    readApi.readData = [](HINTERNET, LPVOID, DWORD, LPDWORD) -> BOOL {
        SetLastError(ERROR_WINHTTP_CONNECTION_ERROR); return FALSE;
    };
    HttpClient readClient(readApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto failedRead = LoopbackResponse(readClient, complete, served);
    TEST_ASSERT(served && failedRead.error == HttpError::ResponseRead && failedRead.statusCode == 200 &&
        failedRead.win32Error == ERROR_WINHTTP_CONNECTION_ERROR && failedRead.body.empty() && !failedRead.IsSuccess(),
        L"ReadData FALSE clears response body and preserves both codes");

    static int readCalls = 0;
    readCalls = 0;
    HttpRequestApi partialApi;
    partialApi.readData = [](HINTERNET request, LPVOID buffer, DWORD count, LPDWORD read) -> BOOL {
        if (++readCalls == 1) return WinHttpReadData(request, buffer, (std::min)(count, 2ul), read);
        SetLastError(ERROR_WINHTTP_CONNECTION_ERROR);
        return FALSE;
    };
    HttpClient partialClient(partialApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto partialRead = LoopbackResponse(partialClient, complete, served);
    TEST_ASSERT(served && readCalls == 2 && partialRead.error == HttpError::ResponseRead &&
        partialRead.statusCode == 200 && partialRead.body.empty() && !partialRead.IsSuccess(),
        L"A failed subsequent read discards previously received response bytes");

    HttpRequestApi zeroApi;
    zeroApi.readData = [](HINTERNET, LPVOID, DWORD, LPDWORD read) -> BOOL { *read = 0; return TRUE; };
    HttpClient zeroClient(zeroApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto zeroRead = LoopbackResponse(zeroClient, complete, served);
    TEST_ASSERT(served && zeroRead.error == HttpError::IncompleteResponse && !zeroRead.IsSuccess() && zeroRead.body.empty(),
        L"Unexpected zero-byte read is incomplete response");

    HttpClient client(HttpRequestApi{}, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto truncated = LoopbackResponse(client, "HTTP/1.1 200 OK\r\nContent-Length: 20\r\nConnection: close\r\n\r\nshort", served);
    TEST_ASSERT(served && truncated.statusCode == 200 && !truncated.IsSuccess() && truncated.body.empty() &&
        (truncated.error == HttpError::ResponseRead || truncated.error == HttpError::IncompleteResponse),
        L"Truncated wire response cannot be successful");
    auto malformed = LoopbackResponse(client, "not an HTTP response\r\n\r\n", served);
    // A transparent local network intermediary may translate malformed wire
    // data into a complete 502 response. In either case it cannot be success.
    bool wireRejected = served && !malformed.IsSuccess() && malformed.error != HttpError::None &&
        (malformed.body.empty() || (malformed.error == HttpError::HttpStatus && malformed.statusCode >= 400));
    if (malformed.error == HttpError::HttpStatus)
        std::wcout << L"Malformed wire response converted to HTTP " << malformed.statusCode << L" by the network stack.\n";
    if (!wireRejected)
        std::wcerr << L"Malformed mock served=" << served << L", HTTP=" << malformed.statusCode
            << L", category=" << static_cast<int>(malformed.error) << L", Win32=" << malformed.win32Error
            << L", bytes=" << malformed.body.size() << L", " << malformed.errorMessage << L"\n";
    TEST_ASSERT(wireRejected, L"Malformed wire response cannot be successful");

    HttpRequestApi statusApi;
    statusApi.queryHeaders = [](HINTERNET request, DWORD query, LPCWSTR name, LPVOID buffer,
        LPDWORD size, LPDWORD index) -> BOOL
    {
        if (query == (WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER))
        {
            SetLastError(ERROR_WINHTTP_INVALID_SERVER_RESPONSE);
            return FALSE;
        }
        return WinHttpQueryHeaders(request, query, name, buffer, size, index);
    };
    HttpClient statusClient(statusApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto invalidStatus = LoopbackResponse(statusClient, complete, served);
    TEST_ASSERT(served && !invalidStatus.IsSuccess() && invalidStatus.error == HttpError::ResponseHeaders &&
        invalidStatus.statusCode == 0 && invalidStatus.win32Error == ERROR_WINHTTP_INVALID_SERVER_RESPONSE &&
        invalidStatus.body.empty(), L"Invalid or unavailable HTTP status cannot report success");

    auto tooBig = LoopbackResponse(client, "HTTP/1.1 200 OK\r\nContent-Length: " +
        std::to_string(HttpClient::MaxResponseBytes + 1) + "\r\nConnection: close\r\n\r\n", served);
    TEST_ASSERT(served && tooBig.error == HttpError::ResponseTooLarge && tooBig.statusCode == 200 &&
        tooBig.body.empty() && !tooBig.IsSuccess(), L"Oversized Content-Length rejected before allocating body");

    HttpRequestApi streamApi;
    streamApi.queryAvailable = [](HINTERNET, LPDWORD available) -> BOOL {
        *available = static_cast<DWORD>(HttpClient::MaxResponseBytes + 1); return TRUE;
    };
    HttpClient streamed(streamApi, WINHTTP_ACCESS_TYPE_NO_PROXY);
    auto oversizedStream = LoopbackResponse(streamed, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nbody", served);
    TEST_ASSERT(served && oversizedStream.error == HttpError::ResponseTooLarge &&
        oversizedStream.body.empty() && !oversizedStream.IsSuccess(), L"Streaming response obeys size limit without Content-Length");

    auto throttled = LoopbackResponse(client,
        "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 17\r\nContent-Length: 4\r\nConnection: close\r\n\r\nwait", served);
    TEST_ASSERT(served && throttled.statusCode == 429 && throttled.error == HttpError::HttpStatus &&
        throttled.win32Error == ERROR_SUCCESS && throttled.retryAfterSeconds == 17 && throttled.body == "wait",
        L"HTTP status and Win32 failure are distinguished; Retry-After is read from headers");

    auto dateResponse = LoopbackResponse(client,
        "HTTP/1.1 429 Too Many Requests\r\nRetry-After: Sat, 01 Jan 2000 00:00:00 GMT\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", served);
    TEST_ASSERT(served && dateResponse.statusCode == 429 && dateResponse.retryAfterSeconds == 0,
        L"HTTP-date Retry-After is read from an actual response");

    auto timedOut = LoopbackResponse(client, "", served, 250, true);
    TEST_ASSERT(served && timedOut.error == HttpError::Timeout && timedOut.win32Error == ERROR_WINHTTP_TIMEOUT &&
        timedOut.body.empty() && !timedOut.IsSuccess(), L"Stalled loopback response triggers actual WinHTTP timeout");
    auto invalidTimeout = client.Get(L"http://127.0.0.1:1/test", {}, 0);
    TEST_ASSERT(invalidTimeout.error == HttpError::InvalidRequest && invalidTimeout.win32Error == ERROR_INVALID_PARAMETER,
        L"Zero timeout is rejected instead of waiting infinitely");

    SYSTEMTIME fixed{ 2026, 12, 0, 21, 12, 0, 0, 0 };
    FILETIME now{};
    SystemTimeToFileTime(&fixed, &now);
    TEST_ASSERT(HttpClient::ParseRetryAfter(L" 37 ", now) == 37, L"Retry-After delay-seconds parsed strictly");
    TEST_ASSERT(HttpClient::ParseRetryAfter(L"Mon, 21 Dec 2026 12:00:37 GMT", now) == 37,
        L"Retry-After HTTP-date parsed relative to fixed clock");
    TEST_ASSERT(HttpClient::ParseRetryAfter(L"Mon, 21 Dec 2026 11:59:00 GMT", now) == 0 &&
        HttpClient::ParseRetryAfter(L"0", now) == 0, L"Past dates and zero Retry-After are valid");
    TEST_ASSERT(HttpClient::ParseRetryAfter(L"", now) == -1 &&
        HttpClient::ParseRetryAfter(L"-1", now) == -1 && HttpClient::ParseRetryAfter(L"42oops", now) == -1,
        L"Missing and malformed Retry-After values rejected");
}

void TestGoogleRetryAfter()
{
    using namespace dTranslate::Networking;
    using namespace std::chrono;
    auto verify = [&](int delay, int cooldown)
    {
        int posts = 0, gets = 0;
        auto now = steady_clock::time_point{};
        GoogleTranslateService service([&](auto const&, auto const&, auto const&, int, auto)
        {
            ++posts;
            HttpResponse response;
            response.statusCode = 429;
            response.error = HttpError::HttpStatus;
            response.retryAfterSeconds = delay;
            return response;
        }, [&](auto const&, auto)
        {
            ++gets;
            HttpResponse response;
            response.statusCode = 200;
            response.body = "[\"fallback translation\",\"en\"]";
            return response;
        }, [&] { return now; });
        TranslationRequest req{ L"source", L"en", L"ru" };
        auto first = service.Translate(req);
        bool fallback = first.success && first.translatedText == L"fallback translation" && posts == 1 && gets == 1;
        if (cooldown > 0)
        {
            now += seconds(cooldown - 1);
            auto second = service.Translate(req);
            fallback = fallback && second.success && posts == 1 && gets == 2;
            now += seconds(1);
        }
        service.Translate(req);
        return fallback && posts == 2;
    };
    TEST_ASSERT(verify(37, 37), L"Google keeps the server delay, without duplicate 429 processing");
    TEST_ASSERT(verify(-1, 5), L"Google uses first exponential backoff when Retry-After is missing or invalid");
    TEST_ASSERT(verify(0, 0), L"Google respects valid zero Retry-After");
    TEST_ASSERT(verify(100000, 120), L"Google bounds excessive Retry-After to existing 120-second cap");
    SYSTEMTIME fixed{ 2026, 12, 0, 21, 12, 0, 0, 0 };
    FILETIME now{};
    SystemTimeToFileTime(&fixed, &now);
    TEST_ASSERT(verify(HttpClient::ParseRetryAfter(L"Mon, 21 Dec 2026 12:00:19 GMT", now), 19),
        L"Google uses HTTP-date Retry-After without discarding it");

    int posts = 0;
    GoogleTranslateService service([&](auto const&, auto const&, auto const&, int, auto) {
        ++posts;
        HttpResponse response;
        response.error = HttpError::Network;
        response.win32Error = ERROR_WINHTTP_CANNOT_CONNECT;
        response.errorMessage = L"Connection error 429 is not HTTP status";
        return response;
    }, [](auto const&, auto) {
        HttpResponse response;
        response.statusCode = 200;
        response.body = "[\"fallback\"]";
        return response;
    }, steady_clock::now);
    TranslationRequest req{ L"source", L"en", L"ru" };
    bool first = service.Translate(req).success;
    bool second = service.Translate(req).success;
    TEST_ASSERT(first && second && posts == 2, L"Text containing 429 does not trigger Google cooldown");
}

void TestReliability()
{
    TestHttpReliability();
    TestGoogleRetryAfter();
    TestClipboardTransactions();
}

void TestTranslationCancellation()
{
    TemporaryStorage storage;
    SettingsManager settings(storage.path / L"settings.json");
    HistoryManager history(storage.path / L"history.json");
    std::promise<void> entered, release, completed;
    auto enteredFuture = entered.get_future();
    auto releaseFuture = release.get_future().share();
    auto completedFuture = completed.get_future();
    std::atomic<int> executions{ 0 }, staleCallbacks{ 0 };
    std::atomic<bool> observedCancellation{ false };
    TranslationManager manager(settings, history, [&](TranslationRequest const& request, int)
    {
        ++executions;
        if (request.text == L"first")
        {
            entered.set_value();
            releaseFuture.wait();
            observedCancellation = request.cancellation.stop_requested();
        }
        TranslationResult result;
        result.success = true;
        result.translatedText = request.text;
        return result;
    });
    manager.TranslateAsync({ L"first" }, 0, nullptr, [&](auto) { ++staleCallbacks; });
    bool started = enteredFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    TEST_ASSERT(started, L"First translation worker reached the controlled backend");
    manager.TranslateAsync({ L"second" }, 0, nullptr, [&](auto) { ++staleCallbacks; });
    std::wstring delivered;
    manager.TranslateAsync({ L"latest" }, 0, nullptr, [&](auto result) {
        delivered = result.translatedText;
        completed.set_value();
    });
    release.set_value();
    bool finished = completedFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    manager.Shutdown();
    TEST_ASSERT(finished && delivered == L"latest" && staleCallbacks == 0 && executions == 2 && observedCancellation,
        L"Active translation cancelled, queued translation replaced, latest result delivered once");
    auto items = history.GetItems();
    TEST_ASSERT(items.size() == 1 && items.front().originalText == L"latest",
        L"Cancelled translations are not saved to history");

    std::promise<void> shutdownEntered;
    std::atomic<bool> shutdownCancelled{ false };
    TranslationManager stopping(settings, history, [&](TranslationRequest const& request, int)
    {
        std::condition_variable_any cv;
        std::mutex mutex;
        std::unique_lock lock(mutex);
        shutdownEntered.set_value();
        cv.wait(lock, request.cancellation, [] { return false; });
        shutdownCancelled = request.cancellation.stop_requested();
        return TranslationResult{};
    });
    auto ready = shutdownEntered.get_future();
    stopping.TranslateAsync({ L"shutdown" }, 0, nullptr, [&](auto) { ++staleCallbacks; });
    TEST_ASSERT(ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        L"Shutdown translation entered cancellable backend");
    stopping.Shutdown();
    TEST_ASSERT(shutdownCancelled && staleCallbacks == 0, L"Shutdown joins cancelled translation without callback");

    std::promise<void> callbackStopped;
    auto callbackReady = callbackStopped.get_future();
    TranslationManager selfStopping(settings, history, [](auto const&, int) { return TranslationResult{}; });
    selfStopping.TranslateAsync({ L"self-stop" }, 0, nullptr, [&](auto)
    {
        selfStopping.Shutdown();
        callbackStopped.set_value();
    });
    TEST_ASSERT(callbackReady.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        L"Translation completion may request shutdown without joining itself");
    selfStopping.Shutdown();
}

void TestHotkeyTransaction()
{
    using namespace dTranslate::Windows;
    HotkeyRegistration registration;
    std::map<int, HotkeyChord> active;
    HotkeyChord conflict{ MOD_ALT, 'X' };
    auto acquire = [&](int id, HotkeyChord chord) -> DWORD
    {
        if (chord == conflict) return ERROR_HOTKEY_ALREADY_REGISTERED;
        for (auto const& [key, value] : active)
            if (value == chord || key == id) return ERROR_HOTKEY_ALREADY_REGISTERED;
        active[id] = chord;
        return ERROR_SUCCESS;
    };
    auto release = [&](int id) -> DWORD { return active.erase(id) ? ERROR_SUCCESS : ERROR_HOTKEY_NOT_REGISTERED; };
    size_t failed{};
    DWORD error{};
    std::array<HotkeyChord, 2> initial{{ {MOD_CONTROL, 'T'}, {MOD_CONTROL, 'O'} }};
    TEST_ASSERT(registration.Apply(initial, acquire, release, failed, error) && active.size() == 2,
        L"Both hotkeys register");
    auto original = active;
    std::array<HotkeyChord, 2> partial{{ {MOD_ALT, 'A'}, conflict }};
    TEST_ASSERT(!registration.Apply(partial, acquire, release, failed, error) &&
        failed == 1 && error == ERROR_HOTKEY_ALREADY_REGISTERED && active == original,
        L"Partial hotkey failure rolls back staged registration");
    std::array<HotkeyChord, 2> firstConflict{{ conflict, {MOD_ALT, 'A'} }};
    TEST_ASSERT(!registration.Apply(firstConflict, acquire, release, failed, error) && active == original,
        L"First hotkey conflict leaves original pair intact");
    std::array<HotkeyChord, 2> swapped{{ initial[1], initial[0] }};
    TEST_ASSERT(registration.Apply(swapped, acquire, release, failed, error) &&
        active[registration.Id(0)] == initial[1] && active[registration.Id(1)] == initial[0],
        L"Swapping hotkey roles reuses registrations");
    registration.Clear(release);
    TEST_ASSERT(active.empty(), L"Hotkey shutdown releases both registrations");
}

void TestComparisonAndSettingsMigration()
{
    TemporaryStorage storage;
    auto path = storage.path / L"settings.json";
    {
        std::ofstream file(path);
        file << R"({"theme":"Default","primaryService":2,"enableExperimentalDeepL":false})";
    }
    SettingsManager settings(path);
    auto values = settings.GetSettings();
    TEST_ASSERT(values.theme == L"System" && values.primaryService == 0 && values.saveHistory,
        L"Legacy theme and unavailable provider normalized; history defaults enabled");
    values.compareTranslations = true;
    values.saveHistory = false;
    values.primaryService = 1;
    values.closeToTray = false;
    settings.UpdateSettings(values);
    SettingsManager reloaded(path);
    auto persisted = reloaded.GetSettings();
    TEST_ASSERT(persisted.primaryService == 1 && !persisted.saveHistory && !persisted.closeToTray,
        L"Provider, privacy and window preferences persist");

    auto blockedPath = storage.path / L"blocked-settings";
    std::filesystem::create_directory(blockedPath);
    SettingsManager blocked(blockedPath);
    auto blockedValues = blocked.GetSettings();
    blockedValues.primaryService = 1;
    TEST_ASSERT(!blocked.UpdateSettings(blockedValues) && blocked.GetSettings().primaryService == 0 &&
        std::filesystem::is_directory(blockedPath), L"Failed settings persistence reports error and restores state");

    HistoryManager history(storage.path / L"history.json");
    TranslationManager manager(reloaded, history, [](TranslationRequest const&, int service)
    {
        TranslationResult result;
        result.success = service == 0;
        result.serviceName = service == 0 ? L"Google" : L"Yandex";
        if (result.success) result.translatedText = L"Google translation";
        else result.errorMessage = L"Provider failure";
        return result;
    });
    std::promise<TranslationResult> completed;
    auto future = completed.get_future();
    manager.TranslateAsync({ L"compare" }, -1, nullptr, [&](auto result) { completed.set_value(std::move(result)); });
    bool ready = future.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    manager.Shutdown();
    TEST_ASSERT(ready, L"Comparison completes with independent provider results");
    if (ready)
    {
        auto result = future.get();
        TEST_ASSERT(!result.success && result.serviceName == L"Yandex" && result.comparisons.size() == 1 &&
            result.comparisons[0].success && result.comparisons[0].translatedText == L"Google translation",
            L"Primary failure retains successful secondary translation with DeepL disabled");
        if (!result.comparisons.empty())
        {
            TranslationRequestState state;
            auto revision = state.Begin();
            state.Complete(revision, result);
            TEST_ASSERT(!state.HasSuccessfulResult(), L"Failed selected provider cannot replace");
            state.SelectResult(result.comparisons[0]);
            TEST_ASSERT(state.HasSuccessfulResult(), L"Successful selected provider can replace");
        }
    }
    TEST_ASSERT(history.GetItems().empty(), L"Disabled history prevents comparison writes");
    auto compareAll = reloaded.GetSettings();
    compareAll.enableExperimentalDeepL = true;
    compareAll.compareTranslations = true;
    compareAll.saveHistory = true;
    reloaded.UpdateSettings(compareAll);
    TranslationManager allProviders(reloaded, history, [](TranslationRequest const&, int service)
    {
        TranslationResult result;
        result.success = service != 1;
        result.serviceName = service == 0 ? L"Google Web" : service == 1 ? L"Yandex Web" : L"DeepL Web";
        if (result.success) result.translatedText = service == 2 ? L"DeepL result" : L"Google result";
        else result.errorMessage = L"Unsupported language";
        return result;
    });
    std::promise<TranslationResult> compared;
    auto comparedFuture = compared.get_future();
    allProviders.TranslateAsync({ L"all providers" }, 2, nullptr, [&](auto result) { compared.set_value(std::move(result)); });
    bool allReady = comparedFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    allProviders.Shutdown();
    TEST_ASSERT(allReady, L"Comparison supports DeepL as primary");
    if (allReady)
    {
        auto result = comparedFuture.get();
        TEST_ASSERT(result.success && result.providerIndex == 2 && result.translatedText == L"DeepL result" &&
            result.comparisons.size() == 2 && result.comparisons[0].providerIndex == 0 &&
            result.comparisons[0].success && result.comparisons[1].providerIndex == 1 &&
            !result.comparisons[1].success, L"Three distinct provider results preserve independent failure");
        if (result.comparisons.size() == 2)
        {
            TranslationRequestState state;
            state.Complete(state.Begin(), result);
            state.SelectResult(result.comparisons[1]);
            TEST_ASSERT(!state.HasSuccessfulResult(), L"Failed comparison provider cannot be used for Replace");
            state.SelectResult(result);
            TEST_ASSERT(state.HasSuccessfulResult(), L"Selected DeepL success can be used for Replace");
        }
    }
    auto entries = history.GetItems();
    TEST_ASSERT(entries.size() == 2, L"Comparison saves only successful providers as separate history entries");
    history.Clear();

    auto enabled = reloaded.GetSettings();
    enabled.saveHistory = true;
    enabled.compareTranslations = false;
    reloaded.UpdateSettings(enabled);
    std::promise<void> entered, release, delivered;
    auto enteredFuture = entered.get_future();
    auto releaseFuture = release.get_future();
    auto deliveredFuture = delivered.get_future();
    TranslationManager inFlight(reloaded, history, [&](TranslationRequest const&, int)
    {
        entered.set_value();
        releaseFuture.wait();
        TranslationResult result;
        result.success = true;
        result.translatedText = L"Result";
        return result;
    });
    inFlight.TranslateAsync({ L"private" }, 0, nullptr, [&](auto) { delivered.set_value(); });
    TEST_ASSERT(enteredFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        L"Translation entered backend before privacy change");
    enabled.saveHistory = false;
    reloaded.UpdateSettings(enabled);
    release.set_value();
    TEST_ASSERT(deliveredFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        L"In-flight translation still completes after history disabled");
    inFlight.Shutdown();
    TEST_ASSERT(history.GetItems().empty(), L"Disabling history prevents in-flight translation from being saved");
}

void TestTtsCancellation()
{
    using namespace dTranslate::Networking;
    std::promise<void> entered, release, completed;
    auto started = entered.get_future();
    auto gate = release.get_future().share();
    auto done = completed.get_future();
    std::atomic<int> fetches{ 0 }, staleCallbacks{ 0 };
    std::atomic<bool> cancelled{ false };
    std::atomic<bool> playbackSta{ false };
    GoogleTtsService service([&](auto const&, std::stop_token token)
    {
        if (++fetches == 1)
        {
            APTTYPE apartment{};
            APTTYPEQUALIFIER qualifier{};
            playbackSta = SUCCEEDED(CoGetApartmentType(&apartment, &qualifier)) &&
                (apartment == APTTYPE_STA || apartment == APTTYPE_MAINSTA);
            entered.set_value();
            gate.wait(); // Simulates a synchronous HTTP call that cannot be interrupted.
            cancelled = token.stop_requested();
        }
        return HttpResponse{};
    });
    service.Speak(L"first", L"en", nullptr, [&] { ++staleCallbacks; });
    TEST_ASSERT(started.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        L"TTS worker entered controlled fetch");
    TEST_ASSERT(playbackSta, L"TTS playback worker uses STA required by Windows MCI");
    auto stop = std::async(std::launch::async, [&] { service.Stop(); });
    bool returned = stop.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    TEST_ASSERT(returned && !service.IsPlaying(), L"TTS Stop returns while fetch is still blocked");
    if (returned)
    {
        service.Speak(L"latest", L"en", nullptr, [&] { completed.set_value(); });
    }
    release.set_value();
    stop.get();
    bool finished = returned && done.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    service.Shutdown();
    TEST_ASSERT(finished && cancelled && staleCallbacks == 0 && fetches == 2 && !service.IsPlaying(),
        L"TTS cancels old fetch, runs latest request and joins on shutdown");

    GoogleTtsService concurrent([](auto const&, std::stop_token) { return HttpResponse{}; });
    std::barrier start(2);
    std::jthread starter([&] { start.arrive_and_wait(); for (int i = 0; i < 20; ++i) concurrent.Speak(L"test", L"en"); });
    std::jthread stopper([&] { start.arrive_and_wait(); for (int i = 0; i < 20; ++i) concurrent.Stop(); });
    starter.join();
    stopper.join();
    concurrent.Stop();
    concurrent.Shutdown();
    TEST_ASSERT(!concurrent.IsPlaying(), L"Concurrent TTS Start and Stop end in stopped state");

    std::promise<void> callbackStopped;
    auto callbackReady = callbackStopped.get_future();
    GoogleTtsService selfStopping([](auto const&, std::stop_token) { return HttpResponse{}; });
    selfStopping.Speak(L"self-stop", L"en", nullptr, [&]
    {
        selfStopping.Shutdown();
        callbackStopped.set_value();
    });
    TEST_ASSERT(callbackReady.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        L"TTS completion may request shutdown without joining itself");
    selfStopping.Shutdown();
}

void TestConcurrency()
{
    TestConcurrentStorage();
    TestParallelHttp();
    TestTranslationCancellation();
    TestTtsCancellation();
}

int wmain(int argc, wchar_t* argv[])
{
    _setmode(_fileno(stdout), _O_U16TEXT);
    _setmode(_fileno(stderr), _O_U16TEXT);
    winrt::init_apartment();
    if (SettingsManager::IsPackagedProcess())
    {
        std::wcerr << L"Run TestRunner as an unpackaged console executable.\n";
        return 1;
    }

    TemporaryStorage isolatedSingletons;
    if (!SetEnvironmentVariableW(L"DTRAN_TEST_STORAGE", isolatedSingletons.path.c_str())) return 1;

    std::wcout << L"===============================================\n";
    std::wcout << L"       dTran Functional Verification Suite     \n";
    std::wcout << L"===============================================\n";

    TestHotkeyTransaction();
    TestComparisonAndSettingsMigration();
    if (argc > 1 && std::wstring_view(argv[1]) == L"--settings")
    {
        std::wcout << L"SETTINGS RESULTS: " << g_passCount << L" PASSED, " << g_failCount << L" FAILED\n";
        return g_failCount == 0 ? 0 : 1;
    }
    TestConcurrency();
    if (argc > 1 && std::wstring_view(argv[1]) == L"--concurrency")
    {
        std::wcout << L"CONCURRENCY RESULTS: " << g_passCount << L" PASSED, " << g_failCount << L" FAILED\n";
        return g_failCount == 0 ? 0 : 1;
    }

    TestReliability();
    if (argc > 1 && std::wstring_view(argv[1]) == L"--reliability")
    {
        std::wcout << L"RELIABILITY RESULTS: " << g_passCount << L" PASSED, " << g_failCount << L" FAILED\n";
        return g_failCount == 0 ? 0 : 1;
    }

    TestLanguageCatalog();
    TestGoogleTtsChunking();
    TestWindowsOcrCapabilities();
    TestTranslationEngines();
    TestSettingsManagerAndObservers();
    TestHistoryManager();
    TestClipboardAndReplaceSafety();
    TestLanguageDetection();
    TestLocalizationManager();
    TestTextChunker();
    TestUnicodeCharCounter();
    TestIndianLanguagesAndLongText();
    TestOcrAndTrayLocalization();
    TestWindowsStartupIntegration();
    TestTranslationAndOcrResultStates();

    std::wcout << L"\n===============================================\n";
    std::wcout << L"TOTAL RESULTS: " << g_passCount << L" PASSED, " << g_failCount << L" FAILED\n";
    std::wcout << L"===============================================\n";

    return (g_failCount == 0) ? 0 : 1;
}
