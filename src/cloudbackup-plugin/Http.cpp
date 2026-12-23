#include "Http.h"

#include "winshun.h"

#include <winhttp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>

namespace cb {

namespace {

HINTERNET session()
{
    // The system's proxy settings (WPAD and the user's), as a browser would.
    static const HINTERNET s = ::WinHttpOpen(L"WinShun-cloud-backup/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    return s; // kept until the process ends
}

// One request, one absolute deadline. Only the calling thread uses or closes
// the handles; WinHTTP's callbacks report completion and never start I/O.
// Buffers and callback state live until HANDLE_CLOSING, including on timeout.
class Call {
public:
    explicit Call(const std::atomic_bool* canceled) : m_canceled(canceled) {}

    ~Call()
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
        auto& call = *reinterpret_cast<Call*>(context);
        const std::lock_guard lock(call.m_mutex);
        switch (status) {
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            call.m_closed = true;
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            if (info && size >= sizeof(WINHTTP_ASYNC_RESULT))
                call.m_error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
            else
                call.m_error = ERROR_WINHTTP_INTERNAL_ERROR;
            break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
        case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
            call.bytes = info && size >= sizeof(DWORD) ? *static_cast<DWORD*>(info) : 0;
            call.m_completed = status;
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            call.bytes = size;
            call.m_completed = status;
            break;
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            call.m_completed = status;
            break;
        default:
            return;
        }
        call.m_cv.notify_all(); // under the lock: no state touched after unlocking
    }

    void prepare()
    {
        const std::lock_guard lock(m_mutex);
        m_completed = 0;
        m_error = 0;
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

std::wstring queryHeader(HINTERNET handle, DWORD infoLevel, DWORD index = 0)
{
    DWORD bytes = 0;
    DWORD idx = index;
    if (::WinHttpQueryHeaders(handle, infoLevel, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, &idx)
        || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0 || bytes > 16384)
        return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    idx = index;
    if (!::WinHttpQueryHeaders(handle, infoLevel, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &bytes, &idx))
        return {};
    while (!value.empty() && (value.back() == L'\0' || value.back() == L' ' || value.back() == L'\r' || value.back() == L'\n'))
        value.pop_back();
    return value;
}

std::wstring queryLocation(HINTERNET handle)
{
    return queryHeader(handle, WINHTTP_QUERY_LOCATION);
}

std::uint64_t queryContentLength(HINTERNET handle)
{
    const std::wstring text = queryHeader(handle, WINHTTP_QUERY_CONTENT_LENGTH);
    if (text.empty())
        return 0;
    std::uint64_t value = 0;
    for (const wchar_t c : text) {
        if (c < L'0' || c > L'9')
            return 0;
        value = value * 10 + static_cast<std::uint64_t>(c - L'0');
    }
    return value;
}

int queryRetryAfter(HINTERNET handle)
{
    const std::wstring text = queryHeader(handle, WINHTTP_QUERY_RETRY_AFTER);
    if (text.empty())
        return -1;
    long long value = 0;
    for (const wchar_t c : text) {
        if (c < L'0' || c > L'9')
            return -1;
        value = value * 10 + (c - L'0');
        if (value > 600)
            return 600;
    }
    return static_cast<int>(value);
}

bool offersDigestAuth(HINTERNET handle)
{
    for (DWORD i = 0; i < 8; ++i) {
        const std::wstring header = queryHeader(handle, WINHTTP_QUERY_WWW_AUTHENTICATE, i);
        if (header.empty())
            break;
        std::string low = winshun::utf8(header);
        for (char& c : low)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("digest") != std::string::npos)
            return true;
    }
    return false;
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

struct BodySource {
    FILE* file = nullptr;
    const std::string* memory = nullptr;
    std::uint64_t total = 0;

    ~BodySource()
    {
        if (file)
            std::fclose(file);
    }

    DWORD open(const Request& q)
    {
        if (!q.bodyFile.empty()) {
            if (_wfopen_s(&file, winshun::wide(q.bodyFile).c_str(), L"rb") != 0 || !file)
                return ERROR_FILE_NOT_FOUND;
            if (_fseeki64(file, 0, SEEK_END) != 0)
                return ERROR_READ_FAULT;
            const __int64 size = _ftelli64(file);
            if (size < 0 || _fseeki64(file, 0, SEEK_SET) != 0)
                return ERROR_READ_FAULT;
            if (static_cast<std::uint64_t>(size) > 0x7fffffffu)
                return ERROR_FILE_TOO_LARGE;
            total = static_cast<std::uint64_t>(size);
            return ERROR_SUCCESS;
        }
        if (q.body.size() > 0x7fffffffu)
            return ERROR_FILE_TOO_LARGE;
        memory = &q.body;
        total = q.body.size();
        return ERROR_SUCCESS;
    }

    void rewind()
    {
        if (file)
            _fseeki64(file, 0, SEEK_SET);
    }
};

DWORD streamBody(Call& call, BodySource& source, const ProgressFn& onProgress, std::chrono::steady_clock::time_point deadline)
{
    if (source.total == 0)
        return ERROR_SUCCESS;
    std::uint64_t sent = 0;
    if (onProgress)
        onProgress(0, source.total);
    if (source.file) {
        while (sent < source.total) {
            const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(call.buffer.size(), source.total - sent));
            const std::size_t got = std::fread(call.buffer.data(), 1, want, source.file);
            if (got == 0)
                return ERROR_READ_FAULT;
            std::size_t offset = 0;
            while (offset < got) {
                call.prepare();
                const DWORD chunk = static_cast<DWORD>(got - offset);
                const DWORD err = call.wait(::WinHttpWriteData(call.handle, call.buffer.data() + offset, chunk, nullptr),
                    WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE, deadline);
                if (err)
                    return err;
                if (call.bytes == 0)
                    return ERROR_WINHTTP_CONNECTION_ERROR;
                offset += call.bytes;
                sent += call.bytes;
                if (onProgress)
                    onProgress(sent, source.total);
            }
        }
        return ERROR_SUCCESS;
    }
    const char* data = source.memory->data();
    while (sent < source.total) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::uint64_t>(call.buffer.size(), source.total - sent));
        call.prepare();
        const DWORD err = call.wait(::WinHttpWriteData(call.handle, data + sent, chunk, nullptr),
            WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE, deadline);
        if (err)
            return err;
        if (call.bytes == 0)
            return ERROR_WINHTTP_CONNECTION_ERROR;
        sent += call.bytes;
        if (onProgress)
            onProgress(sent, source.total);
    }
    return ERROR_SUCCESS;
}

} // namespace

Response send(const Request& q)
{
    Response r;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, q.budgetMs));
    if (!session()) {
        r.error = ::GetLastError();
        return r;
    }

    const auto failed = [&](DWORD error) {
        r.error = error;
        return r;
    };
    if (q.budgetMs <= 0)
        return failed(ERROR_WINHTTP_TIMEOUT);
    if (q.canceled && q.canceled->load())
        return failed(ERROR_CANCELLED);

    BodySource source;
    if (const DWORD openErr = source.open(q); openErr != ERROR_SUCCESS)
        return failed(openErr);

    std::wstring currentUrl = winshun::wide(q.url);
    bool keepAuth = true;
    bool useDigest = false;
    bool triedDigest = false;
    const bool safeReadMethod = _stricmp(q.method.c_str(), "GET") == 0 || _stricmp(q.method.c_str(), "HEAD") == 0;
    const bool safePropfind = _stricmp(q.method.c_str(), "PROPFIND") == 0;

    for (int hop = 0; hop <= kMaxRedirects;) {
        r = {};
        source.rewind();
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
        r.host = winshun::utf8(hostName);
        if (q.canceled && q.canceled->load())
            return failed(ERROR_CANCELLED);
        const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (remainingMs <= 0)
            return failed(ERROR_WINHTTP_TIMEOUT);

        Call call(q.canceled);
        call.connection = ::WinHttpConnect(session(), hostName.c_str(), parts.nPort, 0);
        if (!call.connection)
            return failed(::GetLastError());
        std::wstring objectPath(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (objectPath.empty())
            objectPath = L"/";
        if (parts.dwExtraInfoLength)
            objectPath.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        call.handle = ::WinHttpOpenRequest(call.connection, winshun::wide(q.method).c_str(), objectPath.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (!call.handle)
            return failed(::GetLastError());
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&call);
        if (!::WinHttpSetOption(call.handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context))
            return failed(::GetLastError());
        if (::WinHttpSetStatusCallback(call.handle, &Call::status,
                WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
            return failed(::GetLastError());
        call.callbacks = true;
        const long long opCap = q.stallMs > 0 ? std::min<long long>(remainingMs, q.stallMs) : remainingMs;
        const int timeoutMs = static_cast<int>(std::min<long long>(opCap, 0x7fffffffll));
        ::WinHttpSetTimeouts(call.handle, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
        // Handle redirects explicitly below so cross-origin hops (e.g. AList 302 to CDN)
        // strip Authorization and HTTPS->HTTP downgrades are never followed.
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!::WinHttpSetOption(call.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof redirectPolicy))
            return failed(::GetLastError());

        std::wstring authHeader;
        std::wstring otherHeaders;
        for (const auto& [name, value] : q.headers) {
            if (name.find_first_of("\r\n:") != std::string::npos || value.find_first_of("\r\n") != std::string::npos)
                return failed(ERROR_INVALID_PARAMETER);
            if (_stricmp(name.c_str(), "Authorization") == 0) {
                if (keepAuth && !useDigest)
                    authHeader = winshun::wide(name) + L": " + winshun::wide(value) + L"\r\n";
                continue;
            }
            otherHeaders += winshun::wide(name) + L": " + winshun::wide(value) + L"\r\n";
        }
        if (!otherHeaders.empty()
            && !::WinHttpAddRequestHeaders(call.handle, otherHeaders.c_str(), static_cast<DWORD>(otherHeaders.size()),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE))
            return failed(::GetLastError());
        if (!authHeader.empty()
            && !::WinHttpAddRequestHeaders(call.handle, authHeader.c_str(), static_cast<DWORD>(authHeader.size()),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE))
            return failed(::GetLastError());

        const auto sendOnce = [&]() -> DWORD {
            call.prepare();
            const DWORD total = static_cast<DWORD>(source.total);
            // Small bodies (<= 64 KB) can go in WinHttpSendRequest directly;
            // larger bodies and file streams use WinHttpWriteData so we never
            // copy huge archives in RAM and can report upload progress.
            const bool inlineBody = source.file == nullptr && source.total <= call.buffer.size();
            const DWORD initialLen = inlineBody ? total : 0;
            void* initialPtr = inlineBody && total > 0 ? const_cast<char*>(source.memory->data()) : WINHTTP_NO_REQUEST_DATA;
            DWORD err = call.wait(::WinHttpSendRequest(call.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                initialPtr, initialLen, total, context),
                WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline);
            if (err)
                return err;
            if (!inlineBody && total > 0) {
                err = streamBody(call, source, q.onUploadProgress, deadline);
                if (err)
                    return err;
            } else if (total > 0 && q.onUploadProgress) {
                q.onUploadProgress(total, total);
            }
            call.prepare();
            return call.wait(::WinHttpReceiveResponse(call.handle, nullptr), WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline);
        };

        DWORD error = sendOnce();
        if (error)
            return failed(error);
        DWORD size = sizeof r.status;
        if (!::WinHttpQueryHeaders(call.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                &r.status, &size, WINHTTP_NO_HEADER_INDEX))
            return failed(::GetLastError());

        // Digest auth fallback: some NAS WebDAV servers (Synology/Apache/Nginx)
        // require Digest instead of Basic. When we get 401 with a Digest
        // challenge on the same origin, strip the Basic Authorization header,
        // supply credentials to WinHTTP and resend on the same handle (so
        // WinHTTP uses the server's nonce).
        if (r.status == 401 && keepAuth && !triedDigest && (!q.authUser.empty() || !q.authPassword.empty())
            && offersDigestAuth(call.handle)) {
            triedDigest = true;
            // Drain the 401 body before resending on this request handle.
            for (;;) {
                call.prepare();
                if (call.wait(::WinHttpQueryDataAvailable(call.handle, nullptr), WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, deadline) != 0
                    || call.bytes == 0)
                    break;
                const DWORD read = std::min(call.bytes, static_cast<DWORD>(call.buffer.size()));
                call.prepare();
                if (call.wait(::WinHttpReadData(call.handle, call.buffer.data(), read, nullptr),
                        WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline)
                        != 0
                    || call.bytes == 0)
                    break;
            }
            // Remove the manual Basic header so WinHTTP can attach its Digest header.
            ::WinHttpAddRequestHeaders(call.handle, L"Authorization:\r\n", DWORD(-1), WINHTTP_ADDREQ_FLAG_REPLACE);
            const std::wstring wuser = winshun::wide(q.authUser);
            const std::wstring wpass = winshun::wide(q.authPassword);
            if (::WinHttpSetCredentials(call.handle, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_DIGEST,
                    wuser.c_str(), wpass.c_str(), nullptr)) {
                source.rewind();
                error = sendOnce();
                if (error)
                    return failed(error);
                size = sizeof r.status;
                if (!::WinHttpQueryHeaders(call.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &r.status, &size, WINHTTP_NO_HEADER_INDEX))
                    return failed(::GetLastError());
                useDigest = true;
            }
        }

        const bool isRedirect = r.status == 301 || r.status == 302 || r.status == 303 || r.status == 307 || r.status == 308;
        if (isRedirect && hop < kMaxRedirects) {
            const std::wstring loc = queryLocation(call.handle);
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
                        && (safeReadMethod || (same && (r.status == 307 || r.status == 308))
                            || (same && safePropfind && (r.status == 301 || r.status == 302)));
                    if (allowed) {
                        if (!same)
                            keepAuth = false;
                        currentUrl = nextUrl;
                        ++hop;
                        continue;
                    }
                }
            }
        }

        r.contentType = winshun::utf8(queryHeader(call.handle, WINHTTP_QUERY_CONTENT_TYPE));
        r.retryAfterSec = queryRetryAfter(call.handle);
        const std::uint64_t expectedTotal = queryContentLength(call.handle);
        if (q.onDownloadProgress && expectedTotal > 0)
            q.onDownloadProgress(0, expectedTotal);

        for (;;) {
            call.prepare();
            error = call.wait(::WinHttpQueryDataAvailable(call.handle, nullptr), WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, deadline);
            if (error)
                return failed(error);
            if (call.bytes == 0)
                break;
            if (r.body.size() > q.maxBody || call.bytes > q.maxBody - r.body.size())
                return failed(ERROR_FILE_TOO_LARGE);
            const DWORD read = std::min(call.bytes, static_cast<DWORD>(call.buffer.size()));
            call.prepare();
            error = call.wait(::WinHttpReadData(call.handle, call.buffer.data(), read, nullptr),
                WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline);
            if (error)
                return failed(error);
            r.body.append(call.buffer.data(), call.bytes);
            if (q.onDownloadProgress)
                q.onDownloadProgress(r.body.size(), expectedTotal);
            if (call.bytes == 0)
                break;
        }
        return r;
    }
    return r;
}

std::string networkError(const Response& r, bool chinese)
{
    switch (r.error) {
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return chinese ? "连不上 " + r.host + "：检查网络或代理（错误 " + std::to_string(r.error) + "）"
                       : "Cannot reach " + r.host + ": check the network or proxy (error " + std::to_string(r.error) + ")";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return chinese ? "找不到服务器 " + r.host + "：检查地址和网络" : "Server not found (" + r.host + "): check the address and the network";
    case ERROR_WINHTTP_TIMEOUT:
        return chinese ? r.host + " 没有及时回答（超时）：检查网络、代理或服务端大小限制"
                       : r.host + " did not answer in time (timed out): check the network, proxy or server size limits";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return chinese ? "HTTPS 证书有问题：检查服务器证书或系统时间" : "The HTTPS certificate is not valid: check the server certificate or system clock";
    case ERROR_WINHTTP_INVALID_URL:
    case ERROR_WINHTTP_UNRECOGNIZED_SCHEME:
        return chinese ? "地址不对：" + r.host : "Not a valid address: " + r.host;
    case ERROR_FILE_TOO_LARGE:
        return chinese ? "文件太大" : "The file is too large";
    case ERROR_CANCELLED:
        return chinese ? "已取消" : "Canceled";
    default:
        return (chinese ? "网络错误 " : "Network error ") + std::to_string(r.error);
    }
}

bool isTransientNetworkError(DWORD error)
{
    return error == ERROR_WINHTTP_CONNECTION_ERROR;
}

} // namespace cb
