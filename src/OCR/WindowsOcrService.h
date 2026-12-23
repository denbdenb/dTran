#pragma once
#include <string>
#include <utility>
#include <functional>
#include <vector>
#include <winrt/Microsoft.UI.Dispatching.h>

namespace dTranslate::OCR
{
    enum class OcrStatus { Error, Empty, Success };

    struct OcrResult
    {
        OcrStatus status{ OcrStatus::Error };
        std::wstring text;
        std::wstring errorMessage;
        bool missingLanguagePack{ false };

        void SetRecognizedText(std::wstring recognizedText)
        {
            text = std::move(recognizedText);
            errorMessage.clear();
            missingLanguagePack = false;
            status = text.empty() ? OcrStatus::Empty : OcrStatus::Success;
        }
    };

    class WindowsOcrService
    {
    public:
        static WindowsOcrService& Instance();

        void RecognizeFromClipboardAsync(
            std::wstring const& langCode,
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
            std::function<void(OcrResult)> onComplete);

        void RecognizeBmpBufferAsync(
            std::vector<uint8_t> const& bmpBytes,
            std::wstring const& langCode,
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
            std::function<void(OcrResult)> onComplete);

        static void OpenWindowsLanguageSettings();
        static std::vector<std::wstring> GetInstalledRecognizerLanguages();

    private:
        WindowsOcrService() = default;
    };
}
