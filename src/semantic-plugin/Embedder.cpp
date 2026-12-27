#include "Embedder.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace semantic {

namespace {

constexpr int kQueryTimeoutMs = 8000;
constexpr int kBatchTimeoutMs = 60000; // a local model on the CPU takes its time

struct Preset {
    const char* id;
    const char* zh;
    const char* en;
    const char* endpoint;
    const char* model;
    bool local;
    int batch;
};
constexpr Preset kPresets[] = {
    {"local", "本地模型", "Local models", "http://127.0.0.1:39281/v1", "", true, 2},
    {"ollama", "Ollama（本机）", "Ollama (this PC)", "http://127.0.0.1:11434/v1", "qwen3-embedding:0.6b", true, 10},
    {"lmstudio", "LM Studio（本机）", "LM Studio (this PC)", "http://127.0.0.1:1234/v1", "", true, 10},
    {"siliconflow", "硅基流动", "SiliconFlow", "https://api.siliconflow.cn/v1", "BAAI/bge-m3", false, 10},
    {"bailian", "阿里云百炼", "Alibaba Cloud Model Studio", "https://dashscope.aliyuncs.com/compatible-mode/v1", "text-embedding-v4", false, 10},
    {"openai", "OpenAI", "OpenAI", "https://api.openai.com/v1", "text-embedding-3-small", false, 32},
    {"custom", "OpenAI 兼容接口", "OpenAI-compatible", "", "", false, 10},
};

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// What the model families want in front of a query and of a passage.
void prefixesFor(Provider& p)
{
    const std::string m = lower(p.model);
    if (m.find("qwen3-embedding") != std::string::npos) {
        p.queryPrefix = "Instruct: Given a description of a file, retrieve passages of the files it describes\nQuery: ";
    } else if (m.find("embeddinggemma") != std::string::npos) {
        p.queryPrefix = "task: search result | query: ";
        p.docPrefix = "title: none | text: ";
    } else if (m.find("e5") != std::string::npos && m.find("multilingual") != std::string::npos) {
        p.queryPrefix = "query: ";
        p.docPrefix = "passage: ";
    } else if (m.find("bge") != std::string::npos && m.find("zh") != std::string::npos) {
        p.queryPrefix = "为这个句子生成表示以用于检索相关文章：";
    }
}

struct Url {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
    bool secure = false;
};

std::optional<Url> crack(const std::string& text)
{
    const std::wstring wide = winshun::wide(text);
    URL_COMPONENTS parts {};
    parts.dwStructSize = sizeof parts;
    wchar_t host[256] {};
    wchar_t path[2048] {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    if (!::WinHttpCrackUrl(wide.c_str(), 0, 0, &parts))
        return std::nullopt;
    Url url;
    url.host.assign(host, parts.dwHostNameLength);
    url.path.assign(path, parts.dwUrlPathLength);
    url.port = parts.nPort;
    url.secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    return url;
}

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET handle) : h(handle) {}
    ~Handle()
    {
        if (h)
            ::WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

struct Response {
    DWORD status = 0;
    std::string body;
    DWORD error = 0; // WinHTTP's, when no answer came
};

// A server on this computer is never reached through a proxy, whatever the
// system's proxy settings say.
bool loopback(const Url& url)
{
    return url.host == L"127.0.0.1" || url.host == L"localhost" || url.host == L"[::1]" || url.host == L"::1";
}

HINTERNET session(bool direct)
{
    if (direct) {
        static Handle s(::WinHttpOpen(L"WinShun-Semantic/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        return s.h;
    }
    // The system's proxy settings (WPAD and the user's), as a browser would.
    static Handle s(::WinHttpOpen(L"WinShun-Semantic/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0));
    return s.h;
}

// POST with a body, or GET when there is none (null).
Response send(const Url& url, const std::string* body, const std::string& key, int timeoutMs)
{
    Response r;
    const HINTERNET http = session(loopback(url));
    if (!http) {
        r.error = ::GetLastError();
        return r;
    }
    Handle connection(::WinHttpConnect(http, url.host.c_str(), url.port, 0));
    if (!connection) {
        r.error = ::GetLastError();
        return r;
    }
    Handle request(::WinHttpOpenRequest(connection.h, body ? L"POST" : L"GET", url.path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, url.secure ? WINHTTP_FLAG_SECURE : 0));
    if (!request) {
        r.error = ::GetLastError();
        return r;
    }
    ::WinHttpSetTimeouts(request.h, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    std::wstring headers = body ? L"Content-Type: application/json\r\n" : L"";
    if (!key.empty())
        headers += L"Authorization: Bearer " + winshun::wide(key) + L"\r\n";
    const DWORD size = body ? static_cast<DWORD>(body->size()) : 0;
    if (!::WinHttpSendRequest(request.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), static_cast<DWORD>(headers.size()),
            body ? const_cast<char*>(body->data()) : WINHTTP_NO_REQUEST_DATA, size, size, 0)
        || !::WinHttpReceiveResponse(request.h, nullptr)) {
        r.error = ::GetLastError();
        return r;
    }
    DWORD statusSize = sizeof r.status;
    ::WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
        &r.status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    for (;;) {
        DWORD available = 0;
        if (!::WinHttpQueryDataAvailable(request.h, &available)) {
            r.error = ::GetLastError();
            return r;
        }
        if (available == 0)
            break;
        const std::size_t at = r.body.size();
        r.body.resize(at + available);
        DWORD read = 0;
        if (!::WinHttpReadData(request.h, r.body.data() + at, available, &read)) {
            r.error = ::GetLastError();
            return r;
        }
        r.body.resize(at + read);
        if (r.body.size() > (64u << 20))
            break; // no embedding answer is this big
    }
    return r;
}

std::string networkError(DWORD error, const Provider& p, bool chinese)
{
    switch (error) {
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
        if (p.id == "local")
            return chinese ? "“本地模型”插件没在运行：在 设置 → 插件 里装上并打开它"
                           : "The Local models plugin is not running: install and enable it under Settings → Plugins";
        if (p.local)
            return chinese ? "连不上 " + p.name + "：它在运行吗？" : "Cannot reach " + p.name + ": is it running?";
        return chinese ? "连不上 " + p.endpoint + "：检查网络或代理" : "Cannot reach " + p.endpoint + ": check the network or proxy";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return chinese ? "找不到服务器：检查接口地址和网络" : "Server not found: check the endpoint and the network";
    case ERROR_WINHTTP_TIMEOUT:
        return chinese ? p.name + " 没有及时回答" : p.name + " did not answer in time";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return chinese ? "HTTPS 证书有问题" : "The HTTPS certificate is not valid";
    default:
        return (chinese ? "网络错误 " : "Network error ") + std::to_string(error);
    }
}

// The service's own words, when it gave any.
std::string serviceMessage(const std::string& body)
{
    const auto json = winshun::Json::parse(body);
    if (!json)
        return body.substr(0, 200);
    const winshun::Json& error = (*json)["error"];
    if (error.isString())
        return error.toString();
    if (error["message"].isString())
        return error["message"].toString();
    if ((*json)["message"].isString())
        return (*json)["message"].toString();
    return body.substr(0, 200);
}

// An answer of the 本地模型 plugin itself (not of the model): {"error": {"type": "winshun_local_model"}}.
bool fromLocalModels(const std::string& body)
{
    const auto json = winshun::Json::parse(body);
    return json && (*json)["error"]["type"].toString() == "winshun_local_model";
}

void normalize(std::vector<float>& v)
{
    double sum = 0;
    for (const float x : v)
        sum += static_cast<double>(x) * x;
    if (sum <= 0)
        return;
    const auto scale = static_cast<float>(1.0 / std::sqrt(sum));
    for (float& x : v)
        x *= scale;
}

ClockSample sampleClock(const EmbedHooks& hooks)
{
    if (hooks.now)
        return hooks.now();
    ULONGLONG unbiased = 0;
    ::QueryUnbiasedInterruptTime(&unbiased);
    return {::GetTickCount64(), unbiased / 10000ull};
}

std::pair<std::uint64_t, std::uint64_t> elapsedMs(const ClockSample& before, const ClockSample& after)
{
    const std::uint64_t wall = after.wallMs >= before.wallMs ? after.wallMs - before.wallMs : 0;
    const std::uint64_t awake = after.awakeMs >= before.awakeMs ? after.awakeMs - before.awakeMs : 0;
    return {wall, awake};
}

bool sleptDuring(const ClockSample& before, const ClockSample& after)
{
    const auto [wall, awake] = elapsedMs(before, after);
    return wall > awake && (wall - awake) >= 5000;
}

void emitLog(const EmbedHooks& hooks, const std::string& line)
{
    if (hooks.log)
        hooks.log(line);
    else
        winshun::debug(line);
}

std::string timingTag(const ClockSample& before, const ClockSample& after)
{
    const auto [wall, awake] = elapsedMs(before, after);
    return "wall=" + std::to_string(wall) + "ms awake=" + std::to_string(awake) + "ms";
}

} // namespace

std::string Provider::signature() const
{
    return id + "|" + endpoint + "|" + model + "|" + queryPrefix + "|" + docPrefix;
}

Provider providerFrom(const winshun::Json& settings, bool chinese)
{
    Provider p;
    p.id = settings["provider"].isString() ? settings["provider"].toString() : "none";
    for (const Preset& preset : kPresets) {
        if (p.id != preset.id)
            continue;
        p.name = chinese ? preset.zh : preset.en;
        p.endpoint = preset.endpoint;
        p.model = preset.model;
        p.local = preset.local;
        p.batch = preset.batch;
    }
    if (p.name.empty())
        p.id = "none";
    // A service reads only the fields its card shows (showWhen in plugin.json):
    // the endpoint and the model are shared by several services, and one left
    // from another service is not this one's. The endpoint: a server on this
    // computer (its port) or another API; the cloud presets and the local
    // models plugin have their own (localEndpoint, not on the card, is the
    // tests' stand-in). The model: any but the local models', which say theirs.
    const auto field = [&](const std::string& name) { return winshun::trim(settings[name].toString()); };
    const std::string endpoint = p.id == "local" ? field("localEndpoint")
        : p.id == "ollama" || p.id == "lmstudio" || p.id == "custom" ? field("endpoint")
                                                                      : std::string();
    const std::string model = p.id == "local" ? std::string() : field("model");
    if (!endpoint.empty())
        p.endpoint = endpoint;
    if (!model.empty())
        p.model = model;
    while (!p.endpoint.empty() && p.endpoint.back() == '/')
        p.endpoint.pop_back();
    if (p.endpoint.size() > 11 && p.endpoint.ends_with("/embeddings"))
        p.endpoint.resize(p.endpoint.size() - 11);
    if (p.id == "custom") {
        // A server on this computer needs no key.
        const std::string e = lower(p.endpoint);
        p.local = e.find("://127.0.0.1") != std::string::npos || e.find("://localhost") != std::string::npos;
    }
    // A cloud service's own key, so that switching services never sends one
    // service's key to another; apiKey is the one shared key of 1.2.1 and
    // earlier, still used by a service without its own.
    if (p.id == "siliconflow" || p.id == "bailian" || p.id == "openai" || p.id == "custom") {
        p.key = field(p.id + "Key");
        if (p.key.empty())
            p.key = field("apiKey");
    }
    p.modelFromService = p.id == "local";
    prefixesFor(p);
    return p;
}

void setModel(Provider& provider, const std::string& model)
{
    provider.model = model;
    provider.queryPrefix.clear();
    provider.docPrefix.clear();
    prefixesFor(provider);
}

std::string localModel(const Provider& provider, bool chinese, std::string& model, bool* loading)
{
    if (loading)
        *loading = false;
    const auto models = crack(provider.endpoint + "/models");
    const auto embeddings = crack(provider.endpoint + "/embeddings");
    if (!models || !embeddings)
        return chinese ? "接口地址不对：" + provider.endpoint : "Not a valid endpoint: " + provider.endpoint;
    const Response listed = send(*models, nullptr, {}, kQueryTimeoutMs);
    if (listed.error)
        return networkError(listed.error, provider, chinese);
    if (const auto json = winshun::Json::parse(listed.body)) {
        for (const winshun::Json& entry : (*json)["data"].toArray()) {
            if (entry["kind"].toString() == "embedding" && entry["id"].isString()) {
                model = entry["id"].toString();
                if (loading)
                    *loading = entry["loading"].toBool();
                return {};
            }
        }
    }
    // None it can run now: asked for one, it says why (and offers the
    // download on its card from then on).
    const std::string probe = R"({"input":["."]})";
    const Response r = send(*embeddings, &probe, {}, kQueryTimeoutMs);
    if (r.error)
        return networkError(r.error, provider, chinese);
    if (r.status != 200 && fromLocalModels(r.body))
        return serviceMessage(r.body);
    return chinese ? "“本地模型”里没有嵌入模型：在它的设置里下载或选一个"
                   : "Local models has no embedding model: download or pick one in its settings";
}

Embedded embed(const Provider& provider, const std::vector<std::string>& texts, bool query, bool chinese,
    const EmbedHooks& hooks)
{
    const int queryTimeoutMs = hooks.queryTimeoutMs > 0 ? hooks.queryTimeoutMs : kQueryTimeoutMs;
    const int batchTimeoutMs = hooks.batchTimeoutMs > 0 ? hooks.batchTimeoutMs : kBatchTimeoutMs;
    const auto isCanceled = [&] { return hooks.canceled && hooks.canceled(); };
    Embedded out;
    const auto url = crack(provider.endpoint + "/embeddings");
    if (!url) {
        out.error = chinese ? "接口地址不对：" + provider.endpoint : "Not a valid endpoint: " + provider.endpoint;
        return out;
    }
    const std::string& prefix = query ? provider.queryPrefix : provider.docPrefix;
    const auto runRange = [&](auto& self, std::size_t from, std::size_t to, bool fromSplit) -> bool {
        int sleepRetries = 0;
        int coldRetries = 0;
        for (;;) {
            if (isCanceled()) {
                out.retryLater = true;
                return false;
            }
            const std::size_t count = to - from;
            std::size_t totalBytes = 0;
            winshun::Json::Array input;
            for (std::size_t i = from; i < to; ++i) {
                totalBytes += prefix.size() + texts[i].size();
                input.push_back(prefix + texts[i]);
            }
            const winshun::Json request = winshun::Json::Object {{"model", provider.model}, {"input", winshun::Json(std::move(input))},
                {"encoding_format", "float"}};
            const std::string body = request.dump();
            const ClockSample before = sampleClock(hooks);
            const Response r = send(*url, &body, provider.key, query ? queryTimeoutMs : batchTimeoutMs);
            const ClockSample after = sampleClock(hooks);
            if (r.error) {
                if (r.error == ERROR_WINHTTP_TIMEOUT && provider.id == "local") {
                    std::string model;
                    bool loading = false;
                    if (localModel(provider, chinese, model, &loading).empty() && loading) {
                        out.loading = true;
                        out.retryLater = true;
                        out.error = chinese ? "本地模型正在加载，等一会儿再搜" : "The local model is loading: search again in a moment";
                        emitLog(hooks, "semantic: embed timed out while local model is loading (provider=" + provider.id
                            + " mode=" + (query ? "query" : "batch") + " n=" + std::to_string(count)
                            + " bytes=" + std::to_string(totalBytes) + " " + timingTag(before, after) + ")");
                        return false;
                    }
                }
                if (!query && !isCanceled()) {
                    if (sleptDuring(before, after) && sleepRetries < 2) {
                        ++sleepRetries;
                        emitLog(hooks, "semantic: embed interrupted by system sleep (provider=" + provider.id
                            + " n=" + std::to_string(count) + " bytes=" + std::to_string(totalBytes)
                            + " error=" + std::to_string(r.error) + " " + timingTag(before, after) + "), retrying");
                        continue;
                    }
                    if (r.error == ERROR_WINHTTP_TIMEOUT) {
                        if (count > 1) {
                            emitLog(hooks, "semantic: embed batch timed out (provider=" + provider.id
                                + " n=" + std::to_string(count) + " bytes=" + std::to_string(totalBytes)
                                + " error=" + std::to_string(r.error) + " " + timingTag(before, after) + "), splitting");
                            const std::size_t mid = from + count / 2;
                            return self(self, from, mid, true) && self(self, mid, to, true);
                        }
                        if (!fromSplit && provider.local && coldRetries < 1) {
                            ++coldRetries;
                            emitLog(hooks, "semantic: embed single item timed out after possible cold load (provider=" + provider.id
                                + " bytes=" + std::to_string(totalBytes) + " error=" + std::to_string(r.error)
                                + " " + timingTag(before, after) + "), retrying once");
                            continue;
                        }
                    }
                }
                emitLog(hooks, "semantic: embed failed (provider=" + provider.id + " mode=" + (query ? "query" : "batch")
                    + " n=" + std::to_string(count) + " bytes=" + std::to_string(totalBytes)
                    + " error=" + std::to_string(r.error) + " " + timingTag(before, after) + ")");
                out.error = networkError(r.error, provider, chinese);
                out.retryLater = true;
                return false;
            }
            if (r.status != 200) {
                emitLog(hooks, "semantic: embed HTTP " + std::to_string(r.status) + " (provider=" + provider.id
                    + " mode=" + (query ? "query" : "batch") + " n=" + std::to_string(count)
                    + " bytes=" + std::to_string(totalBytes) + " " + timingTag(before, after) + ")");
                const std::string said = serviceMessage(r.body);
                if (fromLocalModels(r.body)) { // its own words say what to do (download, wait, look at its card)
                    out.error = said;
                    out.retryLater = true;
                    return false;
                }
                if (r.status == 401 || r.status == 403)
                    out.error = (chinese ? "密钥不对或没有权限：" : "The key was refused: ") + said;
                else if (r.status == 404)
                    out.error = (chinese ? "接口地址或模型名不对：" : "Wrong endpoint or model: ") + said;
                else if (r.status == 429 || r.status >= 500)
                    out.error = (chinese ? "服务忙，稍后再试：" : "The service is busy: ") + said;
                else
                    out.error = (chinese ? "服务拒绝了：" : "The service refused: ") + said;
                out.retryLater = r.status == 429 || r.status >= 500;
                out.badInput = r.status == 400 || r.status == 413 || r.status == 422; // llama.cpp: 400 for a text past its context
                return false;
            }
            const auto json = winshun::Json::parse(r.body);
            const winshun::Json::Array& data = json ? (*json)["data"].toArray() : winshun::Json::Array {};
            if (data.size() != count) {
                out.error = chinese ? "服务的回答看不懂（不是 OpenAI 兼容的 embeddings？）" : "Unexpected answer (not OpenAI-compatible embeddings?)";
                return false;
            }
            std::vector<std::vector<float>> batch(data.size());
            for (std::size_t i = 0; i < data.size(); ++i) {
                const std::size_t at = data[i]["index"].isNumber() ? static_cast<std::size_t>(data[i]["index"].toInt()) : i;
                const winshun::Json::Array& values = data[i]["embedding"].toArray();
                if (at >= batch.size() || values.empty()) {
                    out.error = chinese ? "服务回答的向量不完整" : "The service's vectors are incomplete";
                    return false;
                }
                std::vector<float>& v = batch[at];
                v.reserve(values.size());
                for (const winshun::Json& x : values)
                    v.push_back(static_cast<float>(x.toNumber()));
                normalize(v);
            }
            for (auto& v : batch)
                out.vectors.push_back(std::move(v));
            return true;
        }
    };
    const std::size_t step = static_cast<std::size_t>(std::max(1, provider.batch));
    for (std::size_t from = 0; from < texts.size(); from += step) {
        const std::size_t to = std::min(texts.size(), from + step);
        if (!runRange(runRange, from, to, false))
            return out;
    }
    return out;
}

} // namespace semantic
