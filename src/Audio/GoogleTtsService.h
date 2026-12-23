#pragma once
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <functional>
#include <condition_variable>
#include <optional>
#include <stop_token>
#include <winrt/Microsoft.UI.Dispatching.h>
#include "../Networking/HttpClient.h"

namespace dTranslate::Audio
{
    class GoogleTtsService
    {
    public:
        using FetchFunction = std::function<Networking::HttpResponse(
            std::wstring const&, std::stop_token)>;

        static GoogleTtsService& Instance();
        explicit GoogleTtsService(FetchFunction fetch);
        ~GoogleTtsService();

        bool Speak(
            std::wstring const& text,
            std::wstring const& langCode,
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher = nullptr,
            std::function<void()> onFinished = nullptr);

        void Stop();
        void Shutdown();
        bool IsPlaying() const { return m_isPlaying.load(); }
        static std::vector<std::wstring> SplitIntoChunks(std::wstring const& text, size_t maxChunkSize = 160);

    private:
        struct Job
        {
            std::vector<std::wstring> chunks;
            std::wstring langCode;
            uint64_t sessionId;
            std::stop_token cancellation;
            winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher;
            std::function<void()> onFinished;
        };

        void WorkerLoop();
        void PlaybackWorker(Job const& job);

        FetchFunction m_fetch;
        std::mutex m_mutex;
        std::condition_variable m_wakeup;
        std::optional<Job> m_pending;
        std::stop_source m_cancellation;
        std::atomic<bool> m_isPlaying{ false };
        uint64_t m_sessionCounter{ 0 };
        bool m_stopping{ false };
        std::thread m_worker;
    };
}
