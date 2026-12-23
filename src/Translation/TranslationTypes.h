#pragma once
#include <string>
#include <cstdint>
#include <stop_token>
#include <vector>

namespace dTranslate::Translation
{
    struct TranslationRequest
    {
        std::wstring text;
        std::wstring sourceLang{ L"auto" };
        std::wstring targetLang{ L"en" };
        std::stop_token cancellation;
    };

    struct TranslationResult
    {
        bool success{ false };
        std::wstring originalText;
        std::wstring translatedText;
        std::wstring detectedLanguage;
        std::wstring serviceName;
        std::wstring errorMessage;
        std::vector<TranslationResult> comparisons;
        int providerIndex{ -1 }; // Requested provider, independent of the endpoint name.
    };

    inline TranslationResult CancelledTranslation()
    {
        TranslationResult result;
        result.errorMessage = L"Translation cancelled.";
        return result;
    }

    class TranslationRequestState
    {
    public:
        enum class Status { Idle, Pending, Success, Error };

        void Invalidate()
        {
            ++m_revision;
            m_status = Status::Idle;
        }

        uint64_t Begin()
        {
            m_status = Status::Pending;
            return ++m_revision;
        }

        bool Complete(uint64_t revision, TranslationResult const& result)
        {
            if (revision != m_revision || m_status != Status::Pending) return false;
            m_status = result.success && !result.translatedText.empty() ? Status::Success : Status::Error;
            return true;
        }

        void SelectResult(TranslationResult const& result)
        {
            if (m_status == Status::Success || m_status == Status::Error)
                m_status = result.success && !result.translatedText.empty() ? Status::Success : Status::Error;
        }

        bool HasSuccessfulResult() const { return m_status == Status::Success; }
        bool IsPending() const { return m_status == Status::Pending; }

    private:
        uint64_t m_revision{ 0 };
        Status m_status{ Status::Idle };
    };
}
