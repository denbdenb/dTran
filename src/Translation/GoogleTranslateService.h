#pragma once
#include "TranslationTypes.h"
#include <chrono>
#include <mutex>
#include <string>
#include <functional>
#include "../Networking/HttpClient.h"

namespace dTranslate::Translation
{
    class GoogleTranslateService
    {
    public:
        using HttpHeaders = std::vector<std::pair<std::wstring, std::wstring>>;
        using PostFunction = std::function<Networking::HttpResponse(std::wstring const&, std::string const&,
            HttpHeaders const&, int, std::stop_token)>;
        using GetFunction = std::function<Networking::HttpResponse(std::wstring const&, std::stop_token)>;
        using Clock = std::function<std::chrono::steady_clock::time_point()>;

        static GoogleTranslateService& Instance();
        GoogleTranslateService(PostFunction post, GetFunction get, Clock clock);

        TranslationResult Translate(TranslationRequest const& request);

    private:
        GoogleTranslateService();
        TranslationResult TranslateSingleChunk(TranslationRequest const& request);
        TranslationResult TranslateWithInstantApi(TranslationRequest const& request, bool& throttled);
        TranslationResult TranslateWithFallbackApi(TranslationRequest const& request);

        bool IsPrimaryInCooldown();
        void RecordPrimarySuccess();
        void RecordPrimaryThrottled(int retryAfterSeconds);

        PostFunction m_post;
        GetFunction m_get;
        Clock m_now;
        std::mutex m_mutex;
        std::chrono::steady_clock::time_point m_primaryCooldownUntil{};
        int m_primaryConsecutive429{ 0 };
    };
}
