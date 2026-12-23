#include "pch.h"
#include "TranslationManager.h"
#include "GoogleTranslateService.h"
#include "YandexTranslateService.h"
#include "DeepLWebTranslateService.h"
#include "../Networking/HttpClient.h"
#include "../Storage/LocalizationManager.h"

namespace dTranslate::Translation
{
    using namespace winrt;
    using namespace winrt::Microsoft::UI::Dispatching;
    using namespace dTranslate::Storage;

    TranslationManager& TranslationManager::Instance()
    {
        // Dependencies must outlive the worker, including during static destruction.
        auto& settings = SettingsManager::Instance();
        auto& history = HistoryManager::Instance();
        LocalizationManager::Instance();
        Networking::HttpClient::Instance();
        auto& google = GoogleTranslateService::Instance();
        auto& yandex = YandexTranslateService::Instance();
        auto& deepl = DeepLWebTranslateService::Instance();
        static TranslationManager instance(settings, history, [&google, &yandex, &deepl](auto const& request, int service)
        {
            switch (service)
            {
            case 1: return yandex.Translate(request);
            case 2: return deepl.Translate(request);
            default: return google.Translate(request);
            }
        });
        return instance;
    }

    TranslationManager::TranslationManager(SettingsManager& settings, HistoryManager& history,
        TranslateFunction translate)
        : m_settings(settings), m_history(history), m_translate(std::move(translate))
    {
    }

    TranslationManager::~TranslationManager()
    {
        Shutdown();
    }

    static std::wstring FormatCurrentTime()
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t buf[64];
        swprintf_s(buf, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
        return buf;
    }

    void TranslationManager::TranslateAsync(TranslationRequest request, int serviceIndex,
        DispatcherQueue dispatcher, std::function<void(TranslationResult)> onComplete)
    {
        auto settings = m_settings.GetSettings();
        std::stop_source cancellation;
        request.cancellation = cancellation.get_token();
        int selected = serviceIndex >= 0 ? serviceIndex : settings.primaryService;
        if (selected < 0 || selected > 2 || (selected == 2 && !settings.enableExperimentalDeepL))
            selected = 0;
        Job job{ std::move(request), selected,
            settings.compareTranslations, settings.enableExperimentalDeepL, settings.saveHistory,
            std::move(dispatcher), std::move(onComplete) };

        std::stop_source previous;
        std::optional<Job> discarded;
        {
            std::lock_guard lock(m_mutex);
            if (m_stopping) return;
            if (!m_worker.joinable()) m_worker = std::thread([this] { WorkerLoop(); });
            previous = std::exchange(m_cancellation, std::move(cancellation));
            discarded = std::move(m_pending);
            m_pending = std::move(job);
        }
        previous.request_stop();
        m_wakeup.notify_one();
    }

    void TranslationManager::Cancel()
    {
        std::stop_source cancellation;
        std::optional<Job> discarded;
        {
            std::lock_guard lock(m_mutex);
            cancellation = m_cancellation;
            discarded = std::move(m_pending);
            m_pending.reset();
        }
        cancellation.request_stop();
    }

    void TranslationManager::Shutdown()
    {
        std::stop_source cancellation;
        std::optional<Job> discarded;
        std::thread worker;
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
            cancellation = m_cancellation;
            discarded = std::move(m_pending);
            m_pending.reset();
            if (m_worker.get_id() != std::this_thread::get_id()) worker = std::move(m_worker);
        }
        cancellation.request_stop();
        m_wakeup.notify_one();
        if (worker.joinable()) worker.join();
    }

    void TranslationManager::WorkerLoop()
    {
        winrt::init_apartment();
        while (true)
        {
            std::optional<Job> job;
            {
                std::unique_lock lock(m_mutex);
                m_wakeup.wait(lock, [this] { return m_stopping || m_pending.has_value(); });
                if (m_stopping) break;
                job = std::move(m_pending);
                m_pending.reset();
            }
            try { Execute(std::move(*job)); }
            catch (...) { OutputDebugStringW(L"[dTran] Translation completion failed.\n"); }
        }
        winrt::uninit_apartment();
    }

    void TranslationManager::Execute(Job job)
    {
        auto const& request = job.request;
        auto token = request.cancellation;
        if (token.stop_requested()) return;

        TranslationResult result;
        try
        {
            auto translate = [&](int service)
            {
                TranslationResult value;
                try { value = m_translate(request, service); }
                catch (...) { value.errorMessage = L"Translation failed."; }
                value.providerIndex = service;
                if (value.serviceName.empty())
                    value.serviceName = service == 0 ? L"Google" : service == 1 ? L"Yandex" : L"DeepL";
                return value;
            };
            result = translate(job.serviceIndex);
            if (token.stop_requested()) return;
            if (job.compareTranslations)
            {
                int providerCount = job.enableExperimentalDeepL ? 3 : 2;
                for (int service = 0; service < providerCount; ++service)
                {
                    if (token.stop_requested()) return;
                    if (service != job.serviceIndex)
                        result.comparisons.push_back(translate(service));
                }
            }
            if (token.stop_requested()) return;

            if (job.saveHistory && m_settings.GetSettings().saveHistory)
            {
                auto save = [&](TranslationResult const& value)
                {
                    if (value.success && !value.translatedText.empty())
                        m_history.AddItem({ FormatCurrentTime(), request.text, value.translatedText,
                            request.sourceLang, request.targetLang, value.serviceName });
                };
                save(result);
                for (auto const& comparison : result.comparisons) save(comparison);
            }
        }
        catch (...)
        {
            result = {};
            result.errorMessage = L"Translation failed.";
        }

        if (token.stop_requested() || !job.onComplete) return;
        auto complete = [token, callback = std::move(job.onComplete), result = std::move(result)]() mutable
        {
            if (!token.stop_requested()) callback(std::move(result));
        };
        if (job.dispatcher) job.dispatcher.TryEnqueue(std::move(complete));
        else complete(); // Non-UI callers, including tests, may omit a dispatcher.
    }
}
