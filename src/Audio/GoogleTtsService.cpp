#include "pch.h"
#include "GoogleTtsService.h"
#include <stdexcept>
#include "HttpClient.h"
#include "UrlEncoder.h"
#include <fstream>
#include <filesystem>
#include <mmsystem.h>
#include <algorithm>

#pragma comment(lib, "winmm.lib")

namespace dTranslate::Audio
{
    using namespace dTranslate::Networking;

    GoogleTtsService& GoogleTtsService::Instance()
    {
        auto& http = HttpClient::Instance();
        static GoogleTtsService instance([&http](std::wstring const& url, std::stop_token cancellation)
        {
            return http.Get(url, {
                { L"User-Agent", L"dTranslate/1.0 (Windows 11)" },
                { L"Referer", L"https://translate.google.com/" }
            }, 4000, cancellation);
        });
        return instance;
    }

    GoogleTtsService::GoogleTtsService(FetchFunction fetch)
        : m_fetch(std::move(fetch))
    {
    }

    GoogleTtsService::~GoogleTtsService()
    {
        Shutdown();
    }

    void GoogleTtsService::Stop()
    {
        std::stop_source cancellation;
        std::optional<Job> discarded;
        {
            std::lock_guard lock(m_mutex);
            cancellation = m_cancellation;
            discarded = std::move(m_pending);
            m_pending.reset();
            m_isPlaying.store(false);
        }
        // The worker owns all MCI handles and will stop playback itself.
        cancellation.request_stop();
    }

    void GoogleTtsService::Shutdown()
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
            m_isPlaying.store(false);
            if (m_worker.get_id() != std::this_thread::get_id()) worker = std::move(m_worker);
        }
        cancellation.request_stop();
        m_wakeup.notify_one();
        if (worker.joinable()) worker.join();
    }

    std::vector<std::wstring> GoogleTtsService::SplitIntoChunks(std::wstring const& text, size_t maxChunkSize)
    {
        if (maxChunkSize == 0) throw std::invalid_argument("Chunk size must be positive");
        std::vector<std::wstring> chunks;
        if (text.empty()) return chunks;

        size_t start = 0;
        size_t len = text.length();

        while (start < len)
        {
            // Skip leading whitespace
            while (start < len && iswspace(text[start]))
            {
                ++start;
            }
            if (start >= len) break;

            size_t remaining = len - start;
            if (remaining <= maxChunkSize)
            {
                std::wstring chunk = text.substr(start);
                if (!chunk.empty()) chunks.push_back(chunk);
                break;
            }

            // Look for best delimiter within maxChunkSize
            size_t searchEnd = start + maxChunkSize;
            size_t bestSplit = std::wstring::npos;

            // 1. Try sentence delimiters: . ! ? ; \n
            for (size_t i = searchEnd; i > start; --i)
            {
                wchar_t ch = text[i - 1];
                if (ch == L'.' || ch == L'!' || ch == L'?' || ch == L';' || ch == L'\n' ||
                    ch == 0x3002 || ch == 0xFF01 || ch == 0xFF1F) // Japanese/Chinese full stops
                {
                    bestSplit = i;
                    break;
                }
            }

            // 2. Try clause delimiters: , : - —
            if (bestSplit == std::wstring::npos)
            {
                for (size_t i = searchEnd; i > start; --i)
                {
                    wchar_t ch = text[i - 1];
                    if (ch == L',' || ch == L':' || ch == L'-' || ch == 0x2014 || ch == 0xFF0C)
                    {
                        bestSplit = i;
                        break;
                    }
                }
            }

            // 3. Try word boundary: space
            if (bestSplit == std::wstring::npos)
            {
                for (size_t i = searchEnd; i > start; --i)
                {
                    if (iswspace(text[i - 1]))
                    {
                        bestSplit = i;
                        break;
                    }
                }
            }

            // 4. Hard cutoff if no delimiter found
            if (bestSplit == std::wstring::npos || bestSplit <= start)
            {
                bestSplit = searchEnd;
            }

            if (bestSplit < len &&
                text[bestSplit - 1] >= 0xD800 && text[bestSplit - 1] <= 0xDBFF &&
                text[bestSplit] >= 0xDC00 && text[bestSplit] <= 0xDFFF)
            {
                if (bestSplit == start + 1) throw std::invalid_argument("Chunk size cannot fit a UTF-16 surrogate pair");
                --bestSplit;
            }

            std::wstring chunk = text.substr(start, bestSplit - start);
            if (!chunk.empty())
            {
                chunks.push_back(chunk);
            }
            start = bestSplit;
        }

        return chunks;
    }

    void GoogleTtsService::WorkerLoop()
    {
        // MCI mpegvideo uses a COM media driver that requires an STA thread.
        winrt::init_apartment(winrt::apartment_type::single_threaded);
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

            try { PlaybackWorker(*job); }
            catch (...) { OutputDebugStringW(L"[dTran TTS] Playback failed.\n"); }

            bool current;
            {
                std::lock_guard lock(m_mutex);
                current = m_cancellation.get_token() == job->cancellation && !m_stopping;
                if (current) m_isPlaying.store(false);
            }
            if (current && !job->cancellation.stop_requested() && job->onFinished)
            {
                auto complete = [token = job->cancellation, callback = std::move(job->onFinished)]()
                {
                    if (!token.stop_requested()) callback();
                };
                try
                {
                    if (job->dispatcher) job->dispatcher.TryEnqueue(std::move(complete));
                    else complete();
                }
                catch (...) { OutputDebugStringW(L"[dTran TTS] Completion failed.\n"); }
            }
        }
        winrt::uninit_apartment();
    }

    void GoogleTtsService::PlaybackWorker(Job const& job)
    {
        auto token = job.cancellation;
        std::wstring tl = job.langCode.empty() || job.langCode == L"auto" ? L"en" : job.langCode;

        for (size_t i = 0; i < job.chunks.size() && !token.stop_requested(); ++i)
        {
            auto const& chunk = job.chunks[i];
            if (chunk.empty()) continue;

            std::wstring url = L"https://translate.google.com/translate_tts?ie=UTF-8&tl=" +
                tl + L"&client=tw-ob&q=" + UrlEncode(chunk);
            auto response = m_fetch(url, token);
            if (token.stop_requested()) break;
            if (!response.IsSuccess() || response.body.empty()) continue;

            std::wstring alias = L"dtrans_tts_" + std::to_wstring(GetCurrentProcessId()) +
                L"_" + std::to_wstring(job.sessionId) + L"_" + std::to_wstring(i);
            auto path = std::filesystem::temp_directory_path() / (alias + L".mp3");

            struct AudioFile
            {
                std::filesystem::path path;
                std::wstring stopCommand;
                std::wstring closeCommand;
                bool opened{ false };
                ~AudioFile()
                {
                    if (opened)
                    {
                        mciSendStringW(stopCommand.c_str(), nullptr, 0, nullptr);
                        mciSendStringW(closeCommand.c_str(), nullptr, 0, nullptr);
                    }
                    std::error_code ec;
                    std::filesystem::remove(path, ec);
                }
            } audio{ path, L"stop " + alias, L"close " + alias };

            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(response.body.data(), response.body.size());
            out.close();
            if (!out || token.stop_requested()) continue;

            auto open = L"open \"" + path.wstring() + L"\" type mpegvideo alias " + alias;
            audio.opened = mciSendStringW(open.c_str(), nullptr, 0, nullptr) == 0;
            if (!audio.opened || token.stop_requested()) continue;
            auto play = L"play " + alias;
            if (mciSendStringW(play.c_str(), nullptr, 0, nullptr) != 0) continue;

            wchar_t status[128]{};
            auto statusCommand = L"status " + alias + L" mode";
            std::condition_variable_any wake;
            std::mutex waitMutex;
            std::unique_lock waitLock(waitMutex);
            while (!token.stop_requested())
            {
                status[0] = 0;
                if (mciSendStringW(statusCommand.c_str(), status, _countof(status), nullptr) != 0 ||
                    _wcsicmp(status, L"playing") != 0) break;
                wake.wait_for(waitLock, token, std::chrono::milliseconds(20), [] { return false; });
            }
        }
    }

    bool GoogleTtsService::Speak(std::wstring const& text, std::wstring const& langCode,
        winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher, std::function<void()> onFinished)
    {
        auto chunks = SplitIntoChunks(text, 160);
        if (chunks.empty()) return false;

        std::stop_source cancellation;
        std::stop_source previous;
        std::optional<Job> discarded;
        {
            std::lock_guard lock(m_mutex);
            if (m_stopping) return false;
            if (!m_worker.joinable()) m_worker = std::thread([this] { WorkerLoop(); });
            previous = std::exchange(m_cancellation, cancellation);
            discarded = std::move(m_pending);
            m_pending = Job{ std::move(chunks), langCode, ++m_sessionCounter,
                cancellation.get_token(), std::move(dispatcher), std::move(onFinished) };
            m_isPlaying.store(true);
        }
        previous.request_stop();
        m_wakeup.notify_one();
        return true;
    }
}
