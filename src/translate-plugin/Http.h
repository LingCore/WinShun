// The one HTTPS POST WinShunTranslate.exe makes, on WinHTTP (the system's
// proxy settings, the system's certificate store).
#pragma once

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace tr {

struct Response {
    DWORD status = 0;
    std::string body;
    DWORD error = 0; // WinHTTP's, when no usable answer came
    std::string host; // for the error text
    bool queueTimeout = false;
};

// The body's bytes as they come (a streamed answer), on the calling thread.
using OnData = std::function<void(std::string_view chunk)>;

// POSTs `body` as JSON to `url` with the Authorization header's value.
// `budgetMs` is the time for the WHOLE request (look-up, connect, TLS, send,
// answer): asynchronous I/O waits on one steady-clock deadline. On expiry,
// the calling thread cancels the request and waits for callback teardown;
// no thread closes a handle while another is calling a WinHTTP API on it.
// Timeout is reported as ERROR_WINHTTP_TIMEOUT. An address on this
// computer (127.0.0.1, localhost) is reached directly, never through the
// proxy. `onData` sees each piece of a 2xx answer's body as it comes; the
// whole body is in the Response too.
Response post(const std::string& url, const std::string& body, const std::string& authorization, int budgetMs,
    const std::atomic_bool* canceled = nullptr, const std::map<std::string, std::string>& extraHeaders = {},
    const OnData& onData = {});
// Streams a download to a sink without retaining the body. A false return
// stops the transfer (for example when the destination disk is full).
using DownloadSink = std::function<bool(std::string_view)>;
Response get(const std::string& url, int budgetMs, const std::atomic_bool* canceled, const DownloadSink& sink);

// A 429 that says "busy, ask again" (too many requests at once, too often,
// the service overloaded), not one that says the quota or the balance is
// gone (OpenAI's insufficient_quota, Zhipu's 1113 and 1304–1314), which no
// waiting mends.
bool busyAnswer(const Response& response);

// Shared by the screenshot batches of one service and model. Admission
// applies to every HTTP attempt, including retries after simultaneous 429s.
class BatchGate {
public:
    explicit BatchGate(int capacity) : m_capacity(capacity) {}
    using Clock = std::chrono::steady_clock;
    bool enter(Clock::time_point deadline, const std::atomic_bool* canceled);
    void leave(bool busy, int retryMs);

private:
    const int m_capacity;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    int m_active = 0;
    Clock::time_point m_pauseUntil {};
    Clock::time_point m_serialUntil {};
};

// As post, but a busy answer (busyAnswer) is asked again every `retryMs`, up
// to kBusyRetries times, while the budget leaves room for an answer after the
// pause: a free plan takes one request at a time (Zhipu's GLM-4.7-Flash),
// and the one just dropped for newer words still counts there until its
// model is done. `onRetry` is called before each pause.
inline constexpr int kBusyRetries = 8;
Response postRetrying(const std::string& url, const std::string& body, const std::string& authorization, int budgetMs,
    const std::atomic_bool* canceled = nullptr, const std::map<std::string, std::string>& extraHeaders = {},
    const OnData& onData = {}, int retryMs = 1000, const std::function<void()>& onRetry = {}, BatchGate* gate = nullptr);

// A readable reason for a failed request.
std::string networkError(const Response& response, bool chinese);

// No connection came about (nothing listens there, or it was dropped before
// an answer).
bool notConnected(const Response& response);

} // namespace tr
