#include "pch.h"
#include "HttpClient.h"
#include <chrono>
#include <array>
#include <algorithm>
#include <initializer_list>
#include <limits>
#include <optional>

namespace dTranslate::Networking
{
    HttpClient& HttpClient::Instance()
    {
        static HttpClient instance;
        return instance;
    }

    std::shared_ptr<void> HttpClient::GetSession(DWORD& error)
    {
        std::lock_guard lock(m_sessionMutex);
        if (!m_session)
        {
            auto handle = WinHttpOpen(
                L"dTranslate/1.0 (Windows 11; Win64; x64)",
                m_accessType,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0);
            if (handle) m_session = std::shared_ptr<void>(handle, WinHttpCloseHandle);
            else error = GetLastError();
        }
        return m_session;
    }

    using InternetHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

    HttpResponse HttpClient::Get(
        std::wstring const& url,
        std::vector<std::pair<std::wstring, std::wstring>> const& headers,
        int timeoutMs, std::stop_token cancellation)
    {
        return ExecuteRequest(L"GET", url, "", headers, timeoutMs, cancellation);
    }

    HttpResponse HttpClient::PostJson(
        std::wstring const& url,
        std::string const& jsonBody,
        std::vector<std::pair<std::wstring, std::wstring>> const& headers,
        int timeoutMs, std::stop_token cancellation)
    {
        auto reqHeaders = headers;
        reqHeaders.push_back({ L"Content-Type", L"application/json; charset=utf-8" });
        return ExecuteRequest(L"POST", url, jsonBody, reqHeaders, timeoutMs, cancellation);
    }

    HttpResponse HttpClient::PostForm(
        std::wstring const& url,
        std::string const& formData,
        std::vector<std::pair<std::wstring, std::wstring>> const& headers,
        int timeoutMs, std::stop_token cancellation)
    {
        auto reqHeaders = headers;
        reqHeaders.push_back({ L"Content-Type", L"application/x-www-form-urlencoded; charset=utf-8" });
        return ExecuteRequest(L"POST", url, formData, reqHeaders, timeoutMs, cancellation);
    }

    // RFC Retry-After: unsigned delay-seconds or HTTP-date.
    int HttpClient::ParseRetryAfter(std::wstring_view value, FILETIME now)
    {
        while (!value.empty() && (value.front() == L' ' || value.front() == L'\t')) value.remove_prefix(1);
        while (!value.empty() && (value.back() == L' ' || value.back() == L'\t')) value.remove_suffix(1);
        if (value.empty()) return -1;

        if (value.find_first_not_of(L"0123456789") == std::wstring_view::npos)
        {
            int seconds = 0;
            for (auto digit : value)
            {
                if (seconds > ((std::numeric_limits<int>::max)() - (digit - L'0')) / 10)
                    return (std::numeric_limits<int>::max)();
                seconds = seconds * 10 + (digit - L'0');
            }
            return seconds;
        }

        // WinHttpTimeToSystemTime is permissive; require an actual HTTP-date
        // shape (IMF-fixdate or either obsolete HTTP-date form) before parsing.
        auto digits = [](std::wstring_view token)
        {
            return !token.empty() && token.find_first_not_of(L"0123456789") == std::wstring_view::npos;
        };
        auto oneOf = [](std::wstring_view token, std::initializer_list<std::wstring_view> choices)
        {
            return std::find(choices.begin(), choices.end(), token) != choices.end();
        };
        auto weekday = [&](std::wstring_view token)
        {
            return oneOf(token, { L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun" });
        };
        auto month = [&](std::wstring_view token)
        {
            return oneOf(token, { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" });
        };
        auto time = [&](std::wstring_view token)
        {
            return token.size() == 8 && token[2] == L':' && token[5] == L':' &&
                digits(token.substr(0, 2)) && digits(token.substr(3, 2)) && digits(token.substr(6, 2));
        };

        bool validDate = value.size() == 29 && weekday(value.substr(0, 3)) &&
            value.substr(3, 2) == L", " && digits(value.substr(5, 2)) && value[7] == L' ' &&
            month(value.substr(8, 3)) && value[11] == L' ' && digits(value.substr(12, 4)) &&
            value[16] == L' ' && time(value.substr(17, 8)) && value.substr(25) == L" GMT";
        if (!validDate)
        {
            auto comma = value.find(L", ");
            if (comma != std::wstring_view::npos && oneOf(value.substr(0, comma),
                { L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday", L"Sunday" }))
            {
                auto rest = value.substr(comma + 2);
                validDate = rest.size() == 22 && digits(rest.substr(0, 2)) && rest[2] == L'-' &&
                    month(rest.substr(3, 3)) && rest[6] == L'-' && digits(rest.substr(7, 2)) &&
                    rest[9] == L' ' && time(rest.substr(10, 8)) && rest.substr(18) == L" GMT";
            }
        }
        if (!validDate)
        {
            validDate = value.size() == 24 && weekday(value.substr(0, 3)) && value[3] == L' ' &&
                month(value.substr(4, 3)) && value[7] == L' ' &&
                (digits(value.substr(8, 2)) || (value[8] == L' ' && digits(value.substr(9, 1)))) &&
                value[10] == L' ' && time(value.substr(11, 8)) && value[19] == L' ' && digits(value.substr(20, 4));
        }
        if (!validDate) return -1;

        SYSTEMTIME date{};
        FILETIME target{};
        if (!WinHttpTimeToSystemTime(std::wstring(value).c_str(), &date) ||
            !SystemTimeToFileTime(&date, &target)) return -1;
        ULARGE_INTEGER currentTicks{}, targetTicks{};
        currentTicks.LowPart = now.dwLowDateTime;
        currentTicks.HighPart = now.dwHighDateTime;
        targetTicks.LowPart = target.dwLowDateTime;
        targetTicks.HighPart = target.dwHighDateTime;
        if (targetTicks.QuadPart <= currentTicks.QuadPart) return 0;
        auto seconds = (targetTicks.QuadPart - currentTicks.QuadPart + 9999999ull) / 10000000ull;
        return static_cast<int>((std::min)(seconds, static_cast<unsigned long long>((std::numeric_limits<int>::max)())));
    }

    HttpResponse HttpClient::ExecuteRequest(
        std::wstring const& verb,
        std::wstring const& url,
        std::string const& body,
        std::vector<std::pair<std::wstring, std::wstring>> const& headers,
        int timeoutMs, std::stop_token cancellation)
    {
        HttpResponse response;
        auto fail = [&](HttpError error, DWORD code, std::wstring message)
        {
            response.error = code == ERROR_WINHTTP_TIMEOUT ? HttpError::Timeout : error;
            response.win32Error = code;
            response.errorMessage = response.error == HttpError::Timeout ? L"Request timed out." : std::move(message);
            response.body.clear();
            return response;
        };

        if (timeoutMs <= 0 || body.size() > (std::numeric_limits<DWORD>::max)() ||
            url.size() > (std::numeric_limits<DWORD>::max)() - 256 || url.empty())
            return fail(HttpError::InvalidRequest, ERROR_INVALID_PARAMETER, L"Invalid HTTP request parameters.");

        // This is a cooperative deadline: synchronous WinHTTP operations cannot
        // safely be interrupted by closing their handles from another thread.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        auto remaining = [&]()
        {
            return std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        };
        auto interrupted = [&]()
        {
            if (cancellation.stop_requested())
            {
                fail(HttpError::Cancelled, ERROR_CANCELLED, L"Request cancelled.");
                return true;
            }
            if (remaining() <= 0)
            {
                fail(HttpError::Timeout, ERROR_WINHTTP_TIMEOUT, L"Request timed out.");
                return true;
            }
            return false;
        };
        if (interrupted()) return response;

        DWORD sessionError = ERROR_SUCCESS;
        auto session = GetSession(sessionError);
        if (!session) return fail(HttpError::Setup, sessionError, L"Failed to initialize network session.");

        URL_COMPONENTS urlComp = { sizeof(URL_COMPONENTS) };
        std::vector<wchar_t> hostName(256);
        std::vector<wchar_t> urlPath(url.length() + 256);
        urlComp.lpszHostName = hostName.data();
        urlComp.dwHostNameLength = static_cast<DWORD>(hostName.size());
        urlComp.lpszUrlPath = urlPath.data();
        urlComp.dwUrlPathLength = static_cast<DWORD>(urlPath.size());
        if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.length()), 0, &urlComp))
            return fail(HttpError::InvalidRequest, GetLastError(), L"Invalid HTTP URL.");
        if (urlComp.nScheme != INTERNET_SCHEME_HTTP && urlComp.nScheme != INTERNET_SCHEME_HTTPS)
            return fail(HttpError::InvalidRequest, ERROR_INVALID_PARAMETER, L"Unsupported HTTP URL scheme.");

        InternetHandle connection(WinHttpConnect(session.get(), urlComp.lpszHostName, urlComp.nPort, 0),
            WinHttpCloseHandle);
        if (!connection) return fail(HttpError::Network, GetLastError(), L"Unable to connect to host.");

        DWORD flags = urlComp.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
        InternetHandle request(WinHttpOpenRequest(connection.get(), verb.c_str(), urlComp.lpszUrlPath,
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags), WinHttpCloseHandle);
        if (!request) return fail(HttpError::Setup, GetLastError(), L"Unable to open HTTP request.");

        auto hRequest = request.get();
        auto applyTimeouts = [&]()
        {
            if (interrupted()) return false;
            int budget = static_cast<int>((std::max)(1ll, remaining()));
            if (!WinHttpSetTimeouts(hRequest, budget, budget, budget, budget))
            {
                fail(HttpError::Setup, GetLastError(), L"Unable to configure HTTP timeouts.");
                return false;
            }
            return true;
        };

        if (!applyTimeouts()) return response;
        DWORD headerTimeout = static_cast<DWORD>((std::max)(1ll, remaining()));
        if (!WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_RESPONSE_TIMEOUT, &headerTimeout, sizeof(headerTimeout)))
            return fail(HttpError::Setup, GetLastError(), L"Unable to configure response header timeout.");

        for (auto const& [name, val] : headers)
        {
            std::wstring h = name + L": " + val + L"\r\n";
            if (h.size() > (std::numeric_limits<DWORD>::max)())
                return fail(HttpError::InvalidRequest, ERROR_INVALID_PARAMETER, L"HTTP request header is too large.");
            if (!m_requestApi.addHeaders(hRequest, h.c_str(), static_cast<DWORD>(h.length()),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE))
                return fail(HttpError::Setup, GetLastError(), L"Unable to add HTTP request header.");
        }

        if (!applyTimeouts()) return response;
        if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
            static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0))
        {
            auto code = GetLastError();
            if (cancellation.stop_requested()) return fail(HttpError::Cancelled, ERROR_CANCELLED, L"Request cancelled.");
            return fail(HttpError::Network, code, L"Unable to send HTTP request.");
        }
        if (!applyTimeouts()) return response;
        if (!WinHttpReceiveResponse(hRequest, nullptr))
        {
            auto code = GetLastError();
            if (cancellation.stop_requested()) return fail(HttpError::Cancelled, ERROR_CANCELLED, L"Request cancelled.");
            return fail(HttpError::Network, code, L"Unable to receive HTTP response.");
        }

        DWORD statusCode = 0;
        DWORD size = sizeof(statusCode);
        if (!m_requestApi.queryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &size, WINHTTP_NO_HEADER_INDEX))
            return fail(HttpError::ResponseHeaders, GetLastError(), L"Unable to read HTTP status.");
        response.statusCode = static_cast<int>(statusCode);
        if (interrupted()) return response;

        wchar_t version[32]{};
        DWORD versionSize = sizeof(version);
        if (!m_requestApi.queryHeaders(hRequest, WINHTTP_QUERY_VERSION, WINHTTP_HEADER_NAME_BY_INDEX,
            version, &versionSize, WINHTTP_NO_HEADER_INDEX))
            return fail(HttpError::ResponseHeaders, GetLastError(), L"Unable to read HTTP response version.");
        std::wstring_view protocol(version);
        if (statusCode < 100 || statusCode > 599 ||
            (protocol != L"HTTP/1.0" && protocol != L"HTTP/1.1" &&
             protocol != L"HTTP/2.0" && protocol != L"HTTP/2" &&
             protocol != L"HTTP/3.0" && protocol != L"HTTP/3"))
            return fail(HttpError::ResponseHeaders, ERROR_WINHTTP_INVALID_SERVER_RESPONSE, L"Invalid or unsupported HTTP response.");

        wchar_t retryHeader[128]{};
        DWORD retrySize = sizeof(retryHeader);
        if (m_requestApi.queryHeaders(hRequest, WINHTTP_QUERY_CUSTOM, L"Retry-After",
            retryHeader, &retrySize, WINHTTP_NO_HEADER_INDEX))
        {
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            response.retryAfterSeconds = ParseRetryAfter(retryHeader, now);
        }

        // WinHTTP does not decompress responses by default. If a Content-Length
        // is provided for a body-bearing response, verify the entire body.
        std::optional<size_t> expectedLength;
        if (statusCode != 204 && statusCode != 304 && statusCode != 205)
        {
            wchar_t lengthHeader[64]{};
            DWORD lengthSize = sizeof(lengthHeader);
            if (m_requestApi.queryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                lengthHeader, &lengthSize, WINHTTP_NO_HEADER_INDEX))
            {
                std::wstring_view length(lengthHeader);
                if (length.empty() || length.find_first_not_of(L"0123456789") != std::wstring_view::npos)
                    return fail(HttpError::ResponseHeaders, ERROR_INVALID_DATA, L"Invalid HTTP Content-Length.");
                size_t parsed = 0;
                for (auto digit : length)
                {
                    if (parsed > (MaxResponseBytes - (digit - L'0')) / 10)
                        return fail(HttpError::ResponseTooLarge, ERROR_FILE_TOO_LARGE, L"HTTP response exceeds 4 MiB.");
                    parsed = parsed * 10 + (digit - L'0');
                }
                expectedLength = parsed;
            }
            else if (auto code = GetLastError(); code != ERROR_WINHTTP_HEADER_NOT_FOUND)
            {
                return fail(HttpError::ResponseHeaders, code, L"Unable to read HTTP Content-Length.");
            }
        }

        std::array<char, 8192> buffer{};
        while (true)
        {
            if (!applyTimeouts()) return response;
            DWORD available = 0;
            if (!m_requestApi.queryAvailable(hRequest, &available))
            {
                auto code = GetLastError();
                if (cancellation.stop_requested()) return fail(HttpError::Cancelled, ERROR_CANCELLED, L"Request cancelled.");
                return fail(HttpError::ResponseRead, code, L"Unable to query HTTP response data.");
            }
            if (interrupted()) return response;
            if (available == 0) break;
            if (available > MaxResponseBytes - response.body.size())
                return fail(HttpError::ResponseTooLarge, ERROR_FILE_TOO_LARGE, L"HTTP response exceeds 4 MiB.");

            if (!applyTimeouts()) return response;
            DWORD count = (std::min)(available, static_cast<DWORD>(buffer.size()));
            DWORD read = 0;
            if (!m_requestApi.readData(hRequest, buffer.data(), count, &read))
            {
                auto code = GetLastError();
                if (cancellation.stop_requested()) return fail(HttpError::Cancelled, ERROR_CANCELLED, L"Request cancelled.");
                return fail(HttpError::ResponseRead, code, L"Unable to read HTTP response data.");
            }
            if (interrupted()) return response;
            if (!read || read > count)
                return fail(HttpError::IncompleteResponse, ERROR_HANDLE_EOF, L"Incomplete HTTP response.");
            response.body.append(buffer.data(), read);
            if (expectedLength && response.body.size() > *expectedLength)
                return fail(HttpError::IncompleteResponse, ERROR_INVALID_DATA, L"HTTP response length mismatch.");
        }

        if (expectedLength && response.body.size() != *expectedLength)
            return fail(HttpError::IncompleteResponse, ERROR_HANDLE_EOF, L"Incomplete HTTP response.");
        if (interrupted()) return response;
        if (response.statusCode < 200 || response.statusCode >= 300)
        {
            response.error = HttpError::HttpStatus;
            response.errorMessage = L"HTTP error " + std::to_wstring(response.statusCode);
        }
        return response;
    }
}
