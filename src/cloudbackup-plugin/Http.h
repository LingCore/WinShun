// The HTTP requests WinShunCloudBackup.exe makes (WebDAV's PROPFIND, MKCOL,
// PUT, GET, DELETE; GitHub's REST API), on WinHTTP: the system's proxy
// settings, the system's certificate store.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace cb {

using ProgressFn = std::function<void(std::uint64_t done, std::uint64_t total)>;

struct Request {
    std::string method = "GET";
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;
    // When non-empty, stream the request body directly from this UTF-8 file
    // path in 64 KB chunks instead of holding the whole archive in memory.
    std::string bodyFile;
    // Optional credentials for Digest fallback when a server rejects Basic
    // with 401 WWW-Authenticate: Digest (never sent on cross-origin redirects).
    std::string authUser;
    std::string authPassword;
    // The time for the WHOLE request (look-up, connect, TLS, send, answer):
    // asynchronous I/O waits on one steady-clock deadline. On expiry, or once
    // `canceled` is set, the calling thread cancels the request and waits for
    // callback teardown; no thread closes a handle while another is calling a
    // WinHTTP API on it.
    int budgetMs = 30000;
    // Per-operation network stall timeout (0: follow remaining budgetMs).
    int stallMs = 0;
    std::size_t maxBody = 4u << 20; // an answer longer than this fails (ERROR_FILE_TOO_LARGE)
    const std::atomic_bool* canceled = nullptr;
    ProgressFn onUploadProgress;
    ProgressFn onDownloadProgress;
};

struct Response {
    DWORD status = 0;
    std::string body;
    std::string contentType;
    int retryAfterSec = -1; // parsed from numeric Retry-After header; -1 if absent
    DWORD error = 0; // WinHTTP's, when no usable answer came
    std::string host; // for the error text
};

Response send(const Request& request);

// A readable reason for a failed request.
std::string networkError(const Response& response, bool chinese);
bool isTransientNetworkError(DWORD error);

} // namespace cb
