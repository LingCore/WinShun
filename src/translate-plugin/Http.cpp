#include "Http.h"

#include "winshun.h"

#include <winhttp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <tuple>
#include <utility>

namespace tr {

namespace {

constexpr std::size_t kMaxBody = 8u << 20; // no translation is this big

HINTERNET session(bool direct)
{
    // The system's proxy settings (WPAD and the user's), as a browser would;
    // a server on this computer directly (a proxy elsewhere cannot reach it).
    static const HINTERNET proxied = ::WinHttpOpen(L"WinShun-translate/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    static const HINTERNET local = ::WinHttpOpen(L"WinShun-translate/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    return direct ? local : proxied; // kept until the process ends
}

bool onThisComputer(const std::wstring& host)
{
    return host == L"127.0.0.1" || _wcsicmp(host.c_str(), L"localhost") == 0 || host == L"::1" || host == L"[::1]";
}

// One request, one absolute deadline. Only the calling thread uses or closes
// the handles; WinHTTP's callbacks report completion and never start I/O.
// Buffers and callback state live until HANDLE_CLOSING, including on timeout.
class Request {
public:
    explicit Request(const std::atomic_bool* canceled) : m_canceled(canceled) {}

    ~Request()
    {
        if (handle) {
            ::WinHttpCloseHandle(handle); // cancels pending asynchronous I/O
            if (callbacks) {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this] { return m_closed; });
            }
        }
        if (connection)
            ::WinHttpCloseHandle(connection);
    }

    static void CALLBACK status(HINTERNET, DWORD_PTR context, DWORD status, void* info, DWORD size)
    {
        if (!context)
            return;
        auto& request = *reinterpret_cast<Request*>(context);
        const std::lock_guard lock(request.m_mutex);
        switch (status) {
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            request.m_closed = true;
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            if (info && size >= sizeof(WINHTTP_ASYNC_RESULT))
                request.m_error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
            else
                request.m_error = ERROR_WINHTTP_INTERNAL_ERROR;
            break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
            request.bytes = info && size >= sizeof(DWORD) ? *static_cast<DWORD*>(info) : 0;
            request.m_completed = status;
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            request.bytes = size;
            request.m_completed = status;
            break;
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            request.m_completed = status;
            break;
        default:
            return;
        }
        request.m_cv.notify_all(); // under the lock: no state touched after unlocking
    }

    void prepare()
    {
        const std::lock_guard lock(m_mutex);
        m_completed = 0;
        bytes = 0;
    }

    DWORD wait(BOOL started, DWORD expected, std::chrono::steady_clock::time_point deadline)
    {
        if (!started) {
            const DWORD error = ::GetLastError();
            if (error != ERROR_IO_PENDING)
                return error;
        }
        if (std::chrono::steady_clock::now() >= deadline)
            return ERROR_WINHTTP_TIMEOUT;
        std::unique_lock lock(m_mutex);
        while (!m_error && m_completed != expected) {
            if (m_canceled && m_canceled->load())
                return ERROR_CANCELLED;
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
                return ERROR_WINHTTP_TIMEOUT;
            const auto wake = m_canceled ? std::min(deadline, now + std::chrono::milliseconds(25)) : deadline;
            m_cv.wait_until(lock, wake);
        }
        return m_error;
    }

    HINTERNET connection = nullptr;
    HINTERNET handle = nullptr;
    bool callbacks = false;
    DWORD bytes = 0;
    std::array<char, 64 * 1024> buffer;

private:
    const std::atomic_bool* m_canceled = nullptr;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    DWORD m_completed = 0;
    DWORD m_error = 0;
    bool m_closed = false;
};

constexpr int kMaxRedirects = 5;

std::wstring queryLocation(HINTERNET handle)
{
    DWORD bytes = 0;
    if (::WinHttpQueryHeaders(handle, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, WINHTTP_NO_HEADER_INDEX)
        || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0 || bytes > 16384)
        return {};
    std::wstring loc(bytes / sizeof(wchar_t), L'\0');
    if (!::WinHttpQueryHeaders(handle, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc.data(), &bytes, WINHTTP_NO_HEADER_INDEX))
        return {};
    while (!loc.empty() && (loc.back() == L'\0' || loc.back() == L' ' || loc.back() == L'\r' || loc.back() == L'\n'))
        loc.pop_back();
    return loc;
}

std::wstring resolveRedirect(INTERNET_SCHEME scheme, const std::wstring& host, INTERNET_PORT port, const std::wstring& path,
    const std::wstring& location)
{
    if (_wcsnicmp(location.c_str(), L"https://", 8) == 0 || _wcsnicmp(location.c_str(), L"http://", 7) == 0)
        return location;
    const std::wstring schemeName = scheme == INTERNET_SCHEME_HTTPS ? L"https" : L"http";
    if (location.size() >= 2 && location[0] == L'/' && location[1] == L'/')
        return schemeName + L":" + location;
    const bool ipv6 = host.find(L':') != std::wstring::npos && (host.empty() || host.front() != L'[');
    std::wstring origin = schemeName + L"://" + (ipv6 ? L"[" + host + L"]" : host);
    const bool defaultPort = (scheme == INTERNET_SCHEME_HTTPS && port == INTERNET_DEFAULT_HTTPS_PORT)
        || (scheme == INTERNET_SCHEME_HTTP && port == INTERNET_DEFAULT_HTTP_PORT);
    if (!defaultPort)
        origin += L":" + std::to_wstring(port);
    if (!location.empty() && location.front() == L'/')
        return origin + location;
    const std::size_t q = path.find(L'?');
    const std::wstring pure = q == std::wstring::npos ? path : path.substr(0, q);
    const std::size_t slash = pure.rfind(L'/');
    const std::wstring dir = slash == std::wstring::npos ? L"/" : pure.substr(0, slash + 1);
    return origin + dir + location;
}

bool isAuthHeader(const std::string& name)
{
    return _stricmp(name.c_str(), "Authorization") == 0 || _stricmp(name.c_str(), "x-api-key") == 0
        || _stricmp(name.c_str(), "api-key") == 0 || _stricmp(name.c_str(), "Ocp-Apim-Subscription-Key") == 0;
}

} // namespace

static Response request(const char* method, const std::string& url, const std::string& body, const std::string& authorization, int budgetMs,
    const std::atomic_bool* canceled, const std::map<std::string, std::string>& extraHeaders, const OnData& onData,
    const DownloadSink& sink = {})
{
    Response r;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, budgetMs));
    const auto failed = [&](DWORD error) {
        r.error = error;
        return r;
    };
    if (budgetMs <= 0)
        return failed(ERROR_WINHTTP_TIMEOUT);
    if (canceled && canceled->load())
        return failed(ERROR_CANCELLED);
    if (!authorization.empty() && authorization.find_first_of("\r\n") != std::string::npos)
        return failed(ERROR_INVALID_PARAMETER);
    for (const auto& [name, value] : extraHeaders) {
        if (name.find_first_of("\r\n:") != std::string::npos || value.find_first_of("\r\n") != std::string::npos)
            return failed(ERROR_INVALID_PARAMETER);
    }

    std::wstring currentUrl = winshun::wide(url);
    bool keepAuth = true;
    const bool safeReadMethod = _stricmp(method, "GET") == 0 || _stricmp(method, "HEAD") == 0;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        r = {};
        URL_COMPONENTS parts {};
        parts.dwStructSize = sizeof parts;
        parts.dwHostNameLength = DWORD(-1);
        parts.dwUrlPathLength = DWORD(-1);
        parts.dwExtraInfoLength = DWORD(-1);
        if (!::WinHttpCrackUrl(currentUrl.c_str(), 0, 0, &parts)
            || (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)) {
            r.error = ERROR_WINHTTP_INVALID_URL;
            r.host = winshun::utf8(currentUrl);
            return r;
        }
        const std::wstring hostName(parts.lpszHostName, parts.dwHostNameLength);
        r.host = winshun::utf8(hostName) + (onThisComputer(hostName) ? ":" + std::to_string(parts.nPort) : std::string());
        const HINTERNET http = session(onThisComputer(hostName));
        if (!http) {
            r.error = ::GetLastError();
            return r;
        }
        if (canceled && canceled->load())
            return failed(ERROR_CANCELLED);
        const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (remainingMs <= 0)
            return failed(ERROR_WINHTTP_TIMEOUT);

        Request request(canceled);
        request.connection = ::WinHttpConnect(http, hostName.c_str(), parts.nPort, 0);
        if (!request.connection)
            return failed(::GetLastError());
        std::wstring objectPath(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (objectPath.empty())
            objectPath = L"/";
        if (parts.dwExtraInfoLength)
            objectPath.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        request.handle = ::WinHttpOpenRequest(request.connection, winshun::wide(method).c_str(), objectPath.c_str(), nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (!request.handle)
            return failed(::GetLastError());
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&request);
        if (!::WinHttpSetOption(request.handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context))
            return failed(::GetLastError());
        if (::WinHttpSetStatusCallback(request.handle, &Request::status,
                WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
            return failed(::GetLastError());
        request.callbacks = true;
        const int timeoutMs = static_cast<int>(std::min<long long>(remainingMs, 0x7fffffffll));
        ::WinHttpSetTimeouts(request.handle, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!::WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof redirectPolicy))
            return failed(::GetLastError());

        bool hasContentType = false;
        for (const auto& [name, _] : extraHeaders) {
            if (_stricmp(name.c_str(), "Content-Type") == 0) {
                hasContentType = true;
                break;
            }
        }
        std::wstring headers = hasContentType ? std::wstring() : std::wstring(L"Content-Type: application/json\r\n");
        if (keepAuth && !authorization.empty())
            headers += L"Authorization: " + winshun::wide(authorization) + L"\r\n";
        for (const auto& [name, value] : extraHeaders) {
            if (!keepAuth && isAuthHeader(name))
                continue;
            headers += winshun::wide(name) + L": " + winshun::wide(value) + L"\r\n";
        }
        DWORD error = request.wait(::WinHttpSendRequest(request.handle, headers.c_str(), static_cast<DWORD>(headers.size()),
            const_cast<char*>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), context),
            WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline);
        if (error)
            return failed(error);
        request.prepare();
        error = request.wait(::WinHttpReceiveResponse(request.handle, nullptr), WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline);
        if (error)
            return failed(error);
        DWORD size = sizeof r.status;
        if (!::WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                &r.status, &size, WINHTTP_NO_HEADER_INDEX))
            return failed(::GetLastError());

        const bool isRedirect = r.status == 301 || r.status == 302 || r.status == 303 || r.status == 307 || r.status == 308;
        if (isRedirect && hop < kMaxRedirects) {
            const std::wstring loc = queryLocation(request.handle);
            if (!loc.empty()) {
                const std::wstring nextUrl = resolveRedirect(parts.nScheme, hostName, parts.nPort, objectPath, loc);
                URL_COMPONENTS nextParts {};
                nextParts.dwStructSize = sizeof nextParts;
                nextParts.dwHostNameLength = DWORD(-1);
                nextParts.dwUrlPathLength = DWORD(-1);
                nextParts.dwExtraInfoLength = DWORD(-1);
                if (::WinHttpCrackUrl(nextUrl.c_str(), 0, 0, &nextParts)
                    && (nextParts.nScheme == INTERNET_SCHEME_HTTP || nextParts.nScheme == INTERNET_SCHEME_HTTPS)) {
                    const bool downgrade = parts.nScheme == INTERNET_SCHEME_HTTPS && nextParts.nScheme != INTERNET_SCHEME_HTTPS;
                    const std::wstring nextHost(nextParts.lpszHostName, nextParts.dwHostNameLength);
                    const bool same = parts.nScheme == nextParts.nScheme && parts.nPort == nextParts.nPort
                        && _wcsicmp(hostName.c_str(), nextHost.c_str()) == 0;
                    const bool allowed = !downgrade
                        && (safeReadMethod || (same && (r.status == 307 || r.status == 308)));
                    if (allowed) {
                        if (!same)
                            keepAuth = false;
                        currentUrl = nextUrl;
                        continue;
                    }
                }
            }
        }

        if (sink && (r.status < 200 || r.status > 299))
            return r;
        std::size_t received = 0;
        const std::size_t limit = sink ? 128u << 20 : kMaxBody;
        for (;;) {
            if (canceled && canceled->load())
                return failed(ERROR_CANCELLED);
            request.prepare();
            error = request.wait(::WinHttpQueryDataAvailable(request.handle, nullptr), WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, deadline);
            if (error)
                return failed(error);
            if (request.bytes == 0)
                break;
            const DWORD read = std::min(request.bytes, static_cast<DWORD>(request.buffer.size()));
            request.prepare();
            error = request.wait(::WinHttpReadData(request.handle, request.buffer.data(), read, nullptr),
                WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline);
            if (error)
                return failed(error);
            if (request.bytes > limit - received)
                return failed(ERROR_FILE_TOO_LARGE);
            received += request.bytes;
            if (sink) {
                if (!sink(std::string_view(request.buffer.data(), request.bytes)))
                    return failed(ERROR_WRITE_FAULT);
            } else {
                r.body.append(request.buffer.data(), request.bytes);
            }
            if (onData && request.bytes > 0 && r.status >= 200 && r.status <= 299)
                onData(std::string_view(request.buffer.data(), request.bytes));
            if (request.bytes == 0)
                break;
        }
        return r;
    }
    return r;
}

Response post(const std::string& url, const std::string& body, const std::string& authorization, int budgetMs,
    const std::atomic_bool* canceled, const std::map<std::string, std::string>& extraHeaders, const OnData& onData)
{
    return request("POST", url, body, authorization, budgetMs, canceled, extraHeaders, onData);
}

Response get(const std::string& url, int budgetMs, const std::atomic_bool* canceled, const DownloadSink& sink)
{
    return request("GET", url, {}, {}, budgetMs, canceled, {}, {}, sink);
}

bool busyAnswer(const Response& r)
{
    if (r.error)
        return false;
    // Baidu Translate returns HTTP 200 with error_code 54003 when QPS is exceeded.
    if (r.status == 200) {
        const auto json = winshun::Json::parse(r.body);
        if (!json || !json->isObject() || !json->has("error_code"))
            return false;
        const winshun::Json& code = (*json)["error_code"];
        const std::string id = code.isNumber() ? std::to_string(code.toInt()) : code.toString();
        return id == "54003";
    }
    if (r.status != 429)
        return false;
    const auto json = winshun::Json::parse(r.body);
    if (!json)
        return true;
    const winshun::Json& error = (*json)["error"];
    const winshun::Json& code = error["code"];
    const std::string id = code.isNumber() ? std::to_string(code.toInt()) : code.toString();
    // OpenAI's (and those who copy it): the plan's quota spent.
    if (id == "insufficient_quota" || error["type"].toString() == "insufficient_quota")
        return false;
    // Zhipu's: 1113 no balance, 1304 the day's calls used up, 1308–1314 a
    // plan's limits (until a reset time) or the plan ended. 1302 (too many at
    // once), 1303 (too often) and 1305 (overloaded) pass with time.
    for (const char* spent : {"1113", "1304", "1308", "1309", "1310", "1311", "1313", "1314"})
        if (id == spent)
            return false;
    return true;
}

bool BatchGate::enter(Clock::time_point deadline, const std::atomic_bool* canceled)
{
    std::unique_lock lock(m_mutex);
    while (!canceled || !canceled->load()) {
        const auto now = Clock::now();
        if (now >= deadline)
            return false;
        if (now >= m_pauseUntil && m_active < (now < m_serialUntil ? 1 : m_capacity)) {
            ++m_active;
            return true;
        }
        m_changed.wait_until(lock, std::min(deadline, now + std::chrono::milliseconds(50)));
    }
    return false;
}

void BatchGate::leave(bool busy, int retryMs)
{
    {
        const std::lock_guard lock(m_mutex);
        --m_active;
        if (busy) {
            m_pauseUntil = Clock::now() + std::chrono::milliseconds(retryMs);
            m_serialUntil = m_pauseUntil + std::chrono::minutes(1);
        }
    }
    m_changed.notify_all();
}

Response postRetrying(const std::string& url, const std::string& body, const std::string& authorization, int budgetMs,
    const std::atomic_bool* canceled, const std::map<std::string, std::string>& extraHeaders, const OnData& onData, int retryMs,
    const std::function<void()>& onRetry, BatchGate* gate)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, budgetMs));
    const auto attempt = [&] {
        if (gate && !gate->enter(deadline, canceled)) {
            Response failure;
            failure.queueTimeout = !canceled || !canceled->load();
            failure.error = failure.queueTimeout ? ERROR_WINHTTP_TIMEOUT : ERROR_CANCELLED;
            return std::pair {std::move(failure), false};
        }
        struct Slot {
            BatchGate* gate;
            int retryMs;
            bool busy = false;
            ~Slot()
            {
                if (gate)
                    gate->leave(busy, retryMs);
            }
        } slot {gate, retryMs};
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        auto result = post(url, body, authorization, static_cast<int>(left), canceled, extraHeaders, onData);
        slot.busy = busyAnswer(result);
        return std::pair {std::move(result), slot.busy};
    };
    auto [r, busy] = attempt();
    for (int retry = 0; retry < kBusyRetries && busy; ++retry) {
        const auto again = Clock::now() + std::chrono::milliseconds(std::max(0, retryMs));
        if (deadline - again < std::chrono::seconds(2)) // no time for an answer after the pause
            return r;
        if (onRetry)
            onRetry();
        while (Clock::now() < again) {
            if (canceled && canceled->load())
                return r;
            ::Sleep(25);
        }
        std::tie(r, busy) = attempt();
    }
    return r;
}

bool notConnected(const Response& r)
{
    return r.error == ERROR_WINHTTP_CANNOT_CONNECT || r.error == ERROR_WINHTTP_CONNECTION_ERROR;
}

std::string networkError(const Response& r, bool chinese)
{
    if (r.queueTimeout)
        return chinese ? "等待上一批翻译超时，请稍后重试" : "Timed out waiting for the previous batch. Try again.";
    switch (r.error) {
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
        if (r.host.starts_with("127.0.0.1") || _strnicmp(r.host.c_str(), "localhost", 9) == 0 || r.host.starts_with("::1") || r.host.starts_with("[::1]"))
            return chinese ? "本机的 " + r.host + " 没有程序在回答" : "Nothing answers at " + r.host + " on this computer";
        return chinese ? "连不上 " + r.host + "：检查网络或代理" : "Cannot reach " + r.host + ": check the network or proxy";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return chinese ? "找不到服务器 " + r.host + "：检查接口地址和网络" : "Server not found (" + r.host + "): check the endpoint and the network";
    case ERROR_WINHTTP_TIMEOUT:
        return chinese ? r.host + " 没有及时回答" : r.host + " did not answer in time";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return chinese ? "HTTPS 证书有问题" : "The HTTPS certificate is not valid";
    case ERROR_WINHTTP_INVALID_URL:
    case ERROR_WINHTTP_UNRECOGNIZED_SCHEME:
        return chinese ? "接口地址不对：" + r.host : "Not a valid endpoint: " + r.host;
    default:
        return (chinese ? "网络错误 " : "Network error ") + std::to_string(r.error);
    }
}

} // namespace tr
