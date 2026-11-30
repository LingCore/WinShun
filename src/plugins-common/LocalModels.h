// What the 本地模型 plugin (winshun.localmodel) offers on this computer now,
// for the plugins that can use it (翻译, 按意思找): whether it runs, and the
// models it can run without a download or a choice first. Asked of its
// relay, which answers GET /v1/models itself, without loading a model; each
// entry's "kind" says whether it chats or embeds.
//
// Whether anything listens on the port is read from the TCP table first:
// Windows takes about two seconds to refuse a connection to a closed port on
// this computer (it sends the SYN again), which a query must not wait for.
//
// Header only, for the C++ plugins on the single-header SDK
// (src/plugins-sdk/winshun.h); link winhttp and iphlpapi.
#pragma once

#include "winshun.h"

#include <winsock2.h> // AF_INET for the TCP table; no Winsock call is made
#include <windows.h>
#include <iphlpapi.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace wsplugin {

inline constexpr const char* kLocalModelsEndpoint = "http://127.0.0.1:39281/v1";
// Its card in Win顺's settings (capability settingsLinks for a row's link,
// statusCards for a card button's).
inline constexpr const char* kLocalModelsCard = "winshun:settings/plugin/winshun.localmodel";

struct LocalModels {
    bool running = false; // its relay answered
    std::string chat; // the chat model it would run ("qwen3.5-2b"); empty: none yet
    std::string embedding; // the embedding model's
};

// A model that translates and does nothing else (Tencent's HY-MT): no
// dictionary, no chat.
inline bool translationOnlyModel(std::string model)
{
    std::ranges::transform(model, model.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return model.find("hy-mt") != std::string::npos || model.find("hunyuan-mt") != std::string::npos;
}

namespace detail {

struct LocalUrl {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
};

inline bool crackLocal(const std::string& text, LocalUrl& url)
{
    const std::wstring wide = winshun::wide(text);
    URL_COMPONENTS parts {};
    parts.dwStructSize = sizeof parts;
    wchar_t host[256] {};
    wchar_t path[1024] {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 1024;
    if (!::WinHttpCrackUrl(wide.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTP)
        return false;
    url.host.assign(host, parts.dwHostNameLength);
    url.path.assign(path, parts.dwUrlPathLength);
    url.port = parts.nPort;
    return url.host == L"127.0.0.1" || url.host == L"localhost"; // this computer's, and nothing else
}

// Something listens on this TCP port of this computer (IPv4). True when
// the table cannot be read: the request then finds out.
inline bool listening(INTERNET_PORT port)
{
    ULONG size = 0;
    if (::GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_BASIC_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER)
        return true;
    std::vector<unsigned char> buffer;
    for (int tries = 0; tries < 3; ++tries) {
        buffer.resize(size + 1024);
        size = static_cast<ULONG>(buffer.size());
        const DWORD result = ::GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_BASIC_LISTENER, 0);
        if (result == ERROR_INSUFFICIENT_BUFFER)
            continue;
        if (result != NO_ERROR)
            return true;
        // Both in network order: the port in the low two bytes, the address
        // as its bytes come (127.0.0.1 is 7F 00 00 01 in memory).
        const auto* table = reinterpret_cast<const MIB_TCPTABLE*>(buffer.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const MIB_TCPROW& row = table->table[i];
            const auto localPort = static_cast<INTERNET_PORT>(((row.dwLocalPort & 0xFF) << 8) | ((row.dwLocalPort >> 8) & 0xFF));
            const auto* a = reinterpret_cast<const unsigned char*>(&row.dwLocalAddr);
            const bool loopback = a[0] == 127 || (a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0);
            if (localPort == port && loopback)
                return true;
        }
        return false;
    }
    return true;
}

struct InternetHandle {
    HINTERNET h = nullptr;
    explicit InternetHandle(HINTERNET handle) : h(handle) {}
    ~InternetHandle()
    {
        if (h)
            ::WinHttpCloseHandle(h);
    }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
};

} // namespace detail

// `endpoint` is where its OpenAI-compatible API is ("…/v1"): the default,
// or a test's stand-in. Quick: nothing listening is known at once, and the
// relay answers in milliseconds.
inline LocalModels probeLocalModels(const std::string& endpoint = kLocalModelsEndpoint, int timeoutMs = 1500)
{
    LocalModels found;
    detail::LocalUrl url;
    std::string base = endpoint;
    while (!base.empty() && base.back() == '/')
        base.pop_back();
    if (!detail::crackLocal(base + "/models", url) || !detail::listening(url.port))
        return found;
    const detail::InternetHandle session(::WinHttpOpen(L"WinShun-LocalModels/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h)
        return found;
    const detail::InternetHandle connection(::WinHttpConnect(session.h, url.host.c_str(), url.port, 0));
    if (!connection.h)
        return found;
    const detail::InternetHandle request(::WinHttpOpenRequest(connection.h, L"GET", url.path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!request.h)
        return found;
    ::WinHttpSetTimeouts(request.h, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    if (!::WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !::WinHttpReceiveResponse(request.h, nullptr))
        return found;
    DWORD status = 0;
    DWORD statusSize = sizeof status;
    ::WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
        &statusSize, WINHTTP_NO_HEADER_INDEX);
    std::string body;
    for (;;) {
        DWORD available = 0;
        if (!::WinHttpQueryDataAvailable(request.h, &available) || available == 0 || body.size() > (1u << 20))
            break;
        const std::size_t at = body.size();
        body.resize(at + available);
        DWORD read = 0;
        if (!::WinHttpReadData(request.h, body.data() + at, available, &read))
            break;
        body.resize(at + read);
    }
    const auto json = winshun::Json::parse(body);
    if (status != 200 || !json || !(*json)["data"].isArray())
        return found; // something else on its port
    found.running = true;
    for (const winshun::Json& entry : (*json)["data"].toArray()) {
        const std::string id = entry["id"].toString();
        const std::string kind = entry["kind"].toString();
        if (kind == "chat" && found.chat.empty())
            found.chat = id;
        else if (kind == "embedding" && found.embedding.empty())
            found.embedding = id;
    }
    return found;
}

} // namespace wsplugin
