#pragma once
#include "TranslationTypes.h"
#include "../Storage/SettingsManager.h"
#include "../Storage/HistoryManager.h"
#include <winrt/Microsoft.UI.Dispatching.h>
#include <functional>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace dTranslate::Translation
{
    class TranslationManager
    {
    public:
        using TranslateFunction = std::function<TranslationResult(TranslationRequest const&, int)>;

        static TranslationManager& Instance();
        TranslationManager(Storage::SettingsManager& settings, Storage::HistoryManager& history,
            TranslateFunction translate);
        ~TranslationManager();

        void TranslateAsync(
            TranslationRequest request,
            int serviceIndex,
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher,
            std::function<void(TranslationResult)> onComplete);
        void Cancel();
        void Shutdown();

    private:
        struct Job
        {
            TranslationRequest request;
            int serviceIndex;
            bool compareTranslations;
            bool enableExperimentalDeepL;
            bool saveHistory;
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher;
            std::function<void(TranslationResult)> onComplete;
        };

        void WorkerLoop();
        void Execute(Job job);

        Storage::SettingsManager& m_settings;
        Storage::HistoryManager& m_history;
        TranslateFunction m_translate;
        std::mutex m_mutex;
        std::condition_variable m_wakeup;
        std::optional<Job> m_pending;
        std::stop_source m_cancellation;
        bool m_stopping{ false };
        std::thread m_worker;
    };
}
