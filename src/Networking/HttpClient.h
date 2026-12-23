#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <utility>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string_view>

#pragma comment(lib, "winhttp.lib")

namespace dTranslate::Networking
{
    enum class HttpError
    {
        None, InvalidRequest, Setup, Network, HttpStatus, ResponseHeaders,
        ResponseRead, IncompleteResponse, ResponseTooLarge, Timeout, Cancelled
    };

    struct HttpResponse
    {
        int statusCode{ 0 };
        std::string body;
        std::wstring errorMessage;
        int retryAfterSeconds{ -1 }; // -1 means missing or invalid; 0 is a valid delay.
        HttpError error{ HttpError::None };
        DWORD win32Error{ ERROR_SUCCESS };

        bool IsSuccess() const
        {
            return error == HttpError::None && statusCode >= 200 && statusCode < 300;
        }
    };

    // Only the request primitives that need deterministic failure injection.
    struct HttpRequestApi
    {
        decltype(&::WinHttpAddRequestHeaders) addHeaders{ ::WinHttpAddRequestHeaders };
        decltype(&::WinHttpQueryDataAvailable) queryAvailable{ ::WinHttpQueryDataAvailable };
        decltype(&::WinHttpReadData) readData{ ::WinHttpReadData };
        decltype(&::WinHttpQueryHeaders) queryHeaders{ ::WinHttpQueryHeaders };
    };

    class HttpClient
    {
    public:
        static HttpClient& Instance();
        explicit HttpClient(HttpRequestApi api, DWORD accessType = WINHTTP_ACCESS_TYPE_DEFAULT_PROXY)
            : m_requestApi(api), m_accessType(accessType) {}
        ~HttpClient() = default;
        static constexpr size_t MaxResponseBytes = 4 * 1024 * 1024;
        static int ParseRetryAfter(std::wstring_view value, FILETIME now);

        HttpResponse Get(
            std::wstring const& url,
            std::vector<std::pair<std::wstring, std::wstring>> const& headers = {},
            int timeoutMs = 10000, std::stop_token cancellation = {});

        HttpResponse PostJson(
            std::wstring const& url,
            std::string const& jsonBody,
            std::vector<std::pair<std::wstring, std::wstring>> const& headers = {},
            int timeoutMs = 15000, std::stop_token cancellation = {});

        HttpResponse PostForm(
            std::wstring const& url,
            std::string const& formData,
            std::vector<std::pair<std::wstring, std::wstring>> const& headers = {},
            int timeoutMs = 15000, std::stop_token cancellation = {});

    private:
        HttpClient() = default;
        std::shared_ptr<void> GetSession(DWORD& error);

        HttpResponse ExecuteRequest(
            std::wstring const& verb,
            std::wstring const& url,
            std::string const& body,
            std::vector<std::pair<std::wstring, std::wstring>> const& headers,
            int timeoutMs, std::stop_token cancellation);

        HttpRequestApi const m_requestApi{};
        DWORD const m_accessType{ WINHTTP_ACCESS_TYPE_DEFAULT_PROXY };
        std::mutex m_sessionMutex;
        std::shared_ptr<void> m_session;
    };
}
