#include "CloudAsr.h"

#include "Fbank.h"
#include "winshun.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace micfeedback {

namespace {

constexpr std::size_t kMaxHttpBody = 4u << 20;

HINTERNET asyncSession(bool direct)
{
    static const HINTERNET proxied = ::WinHttpOpen(L"WinShun-Voice/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    static const HINTERNET local = ::WinHttpOpen(L"WinShun-Voice/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    return direct ? local : proxied;
}

bool isLoopbackHost(const std::wstring& host) noexcept
{
    return host == L"127.0.0.1" || _wcsicmp(host.c_str(), L"localhost") == 0 || host == L"::1" || host == L"[::1]";
}

struct HttpResponse {
    DWORD status = 0;
    DWORD error = 0;
    std::string body;
};

// Strict async WinHTTP request: buffers stay alive until HANDLE_CLOSING so
// cancellation or timeout can never race a WinHTTP callback.
class AsyncRequest {
public:
    explicit AsyncRequest(const std::atomic_bool& cancel)
        : m_cancel(cancel)
    {
    }

    ~AsyncRequest()
    {
        if (handle) {
            ::WinHttpCloseHandle(handle);
            if (callbacks) {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this] { return m_closed; });
            }
        }
        if (connection)
            ::WinHttpCloseHandle(connection);
    }

    static void CALLBACK onStatus(HINTERNET, DWORD_PTR ctx, DWORD status, void* info, DWORD size)
    {
        if (!ctx)
            return;
        auto& self = *reinterpret_cast<AsyncRequest*>(ctx);
        const std::lock_guard lock(self.m_mutex);
        switch (status) {
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            self.m_closed = true;
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            self.m_error = (info && size >= sizeof(WINHTTP_ASYNC_RESULT))
                ? static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError
                : ERROR_WINHTTP_INTERNAL_ERROR;
            break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
            self.bytes = (info && size >= sizeof(DWORD)) ? *static_cast<DWORD*>(info) : 0;
            self.m_completed = status;
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            self.bytes = size;
            self.m_completed = status;
            break;
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            self.m_completed = status;
            break;
        default:
            return;
        }
        self.m_cv.notify_all();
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
            const DWORD err = ::GetLastError();
            if (err != ERROR_IO_PENDING)
                return err;
        }
        if (std::chrono::steady_clock::now() >= deadline)
            return ERROR_WINHTTP_TIMEOUT;
        std::unique_lock lock(m_mutex);
        while (!m_error && m_completed != expected) {
            if (m_cancel.load(std::memory_order_acquire))
                return ERROR_CANCELLED;
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
                return ERROR_WINHTTP_TIMEOUT;
            const auto wake = std::min(deadline, now + std::chrono::milliseconds(25));
            m_cv.wait_until(lock, wake);
        }
        return m_error;
    }

    HINTERNET connection = nullptr;
    HINTERNET handle = nullptr;
    bool callbacks = false;
    DWORD bytes = 0;

private:
    const std::atomic_bool& m_cancel;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    DWORD m_completed = 0;
    DWORD m_error = 0;
    bool m_closed = false;
};

HttpResponse postBytes(const std::string& url, const std::string& contentType, const std::string& payload,
    const std::string& authHeader, int timeoutMs, const std::atomic_bool& cancel)
{
    HttpResponse res;
    const std::wstring wUrl = winshun::wide(url);
    URL_COMPONENTS parts {};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = 1;
    parts.dwUrlPathLength = 1;
    parts.dwExtraInfoLength = 1;
    if (!::WinHttpCrackUrl(wUrl.c_str(), 0, 0, &parts)) {
        res.error = ERROR_WINHTTP_INVALID_URL;
        return res;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength > 0 && parts.lpszExtraInfo)
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    HINTERNET sess = asyncSession(isLoopbackHost(host));
    if (!sess) {
        res.error = ::GetLastError();
        return res;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1000, timeoutMs));
    AsyncRequest req(cancel);
    req.connection = ::WinHttpConnect(sess, host.c_str(), parts.nPort, 0);
    if (!req.connection) {
        res.error = ::GetLastError();
        return res;
    }
    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    req.handle = ::WinHttpOpenRequest(req.connection, L"POST", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req.handle) {
        res.error = ::GetLastError();
        return res;
    }

    ::WinHttpSetStatusCallback(req.handle, &AsyncRequest::onStatus, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0);
    req.callbacks = true;

    std::wstring headers = L"Content-Type: " + winshun::wide(contentType) + L"\r\n";
    if (!authHeader.empty())
        headers += L"Authorization: " + winshun::wide(authHeader) + L"\r\n";

    req.prepare();
    const DWORD sendErr = req.wait(
        ::WinHttpSendRequest(req.handle, headers.c_str(), static_cast<DWORD>(headers.size()),
            const_cast<char*>(payload.data()), static_cast<DWORD>(payload.size()),
            static_cast<DWORD>(payload.size()), reinterpret_cast<DWORD_PTR>(&req)),
        WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline);
    if (sendErr) {
        res.error = sendErr;
        return res;
    }

    req.prepare();
    const DWORD recvErr = req.wait(::WinHttpReceiveResponse(req.handle, nullptr),
        WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline);
    if (recvErr) {
        res.error = recvErr;
        return res;
    }

    DWORD statusSize = sizeof res.status;
    ::WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &res.status, &statusSize, WINHTTP_NO_HEADER_INDEX);

    std::string chunk(16384, '\0');
    for (;;) {
        req.prepare();
        const DWORD availErr = req.wait(::WinHttpQueryDataAvailable(req.handle, nullptr),
            WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, deadline);
        if (availErr) {
            res.error = availErr;
            return res;
        }
        if (req.bytes == 0)
            break;
        const DWORD want = std::min<DWORD>(req.bytes, static_cast<DWORD>(chunk.size()));
        req.prepare();
        const DWORD readErr = req.wait(::WinHttpReadData(req.handle, chunk.data(), want, nullptr),
            WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline);
        if (readErr) {
            res.error = readErr;
            return res;
        }
        if (req.bytes == 0)
            break;
        if (res.body.size() + req.bytes > kMaxHttpBody)
            break;
        res.body.append(chunk.data(), req.bytes);
    }
    return res;
}

std::string stripTrailingSlash(std::string s)
{
    while (!s.empty() && s.back() == '/')
        s.pop_back();
    return s;
}

std::string formatHttpFailure(const HttpResponse& r, bool isLocal, bool chinese)
{
    if (r.error == ERROR_CANCELLED)
        return {};
    if (r.error == ERROR_WINHTTP_TIMEOUT)
        return chinese ? "识别/润色请求超时，请检查网络或服务状态" : "Request timed out; check network or service status";
    if (r.error == ERROR_WINHTTP_CANNOT_CONNECT && isLocal)
        return chinese ? "未连上「本地模型」插件（127.0.0.1），请确认它已启用" : "Cannot connect to Local models plugin on 127.0.0.1";
    if (r.error != 0)
        return chinese ? ("网络请求失败（错误码 " + std::to_string(r.error) + "）")
                       : ("Network request failed (error " + std::to_string(r.error) + ")");

    // Extract API error message if present in JSON body.
    std::string apiMsg;
    if (const auto parsed = winshun::Json::parse(r.body); parsed && parsed->isObject()) {
        const auto& err = (*parsed)["error"];
        if (err.isObject())
            apiMsg = err["message"].toString();
        else if (err.isString())
            apiMsg = err.toString();
        if (apiMsg.empty())
            apiMsg = (*parsed)["message"].toString();
    }
    if (r.status == 401 || r.status == 403)
        return chinese ? "API 密钥无效或无权限，请在设置中核对密钥" : "Invalid or unauthorized API key; check settings";
    if (r.status == 429)
        return chinese ? "接口请求过于频繁或额度不足（HTTP 429）" : "Rate limit or quota reached (HTTP 429)";
    if (!apiMsg.empty()) {
        if (apiMsg.size() > 140)
            apiMsg.resize(140);
        return chinese ? ("服务返回错误（HTTP " + std::to_string(r.status) + "）：" + apiMsg)
                       : ("Service error (HTTP " + std::to_string(r.status) + "): " + apiMsg);
    }
    return chinese ? ("服务返回 HTTP " + std::to_string(r.status))
                   : ("Service returned HTTP " + std::to_string(r.status));
}

void appendFormField(std::string& body, const std::string& boundary, const std::string& name, const std::string& value)
{
    body += "--" + boundary + "\r\n";
    body += "Content-Disposition: form-data; name=\"" + name + "\"\r\n\r\n";
    body += value + "\r\n";
}

} // namespace

std::string resolveAsrUrl(AsrProvider provider, const std::string& customEndpoint)
{
    switch (provider) {
    case AsrProvider::SiliconFlow:
        return "https://api.siliconflow.cn/v1/audio/transcriptions";
    case AsrProvider::Groq:
        return "https://api.groq.com/openai/v1/audio/transcriptions";
    case AsrProvider::Zhipu:
        return "https://open.bigmodel.cn/api/paas/v4/audio/transcriptions";
    case AsrProvider::OpenAi: {
        std::string ep = stripTrailingSlash(winshun::trim(customEndpoint));
        if (ep.empty())
            return "https://api.openai.com/v1/audio/transcriptions";
        if (ep.ends_with("/audio/transcriptions"))
            return ep;
        return ep + "/audio/transcriptions";
    }
    case AsrProvider::Local:
        return {};
    }
    return {};
}

std::string resolveAsrModel(AsrProvider provider, const std::string& customModel)
{
    const std::string m = winshun::trim(customModel);
    if (!m.empty())
        return m;
    switch (provider) {
    case AsrProvider::SiliconFlow:
        return "FunAudioLLM/SenseVoiceSmall";
    case AsrProvider::Groq:
        return "whisper-large-v3-turbo";
    case AsrProvider::Zhipu:
        return "glm-asr-2512";
    case AsrProvider::OpenAi:
        return "whisper-1";
    case AsrProvider::Local:
        return "sensevoice-small";
    }
    return {};
}

std::string resolveChatUrl(PolishMode mode, const std::string& customEndpoint, int localPort)
{
    if (mode == PolishMode::Local) {
        const int port = (localPort >= 1024 && localPort <= 65535) ? localPort : 39281;
        return "http://127.0.0.1:" + std::to_string(port) + "/v1/chat/completions";
    }
    if (mode == PolishMode::Cloud) {
        std::string ep = stripTrailingSlash(winshun::trim(customEndpoint));
        if (ep.empty())
            return "https://api.siliconflow.cn/v1/chat/completions";
        if (ep.ends_with("/chat/completions"))
            return ep;
        return ep + "/chat/completions";
    }
    return {};
}

std::string stripReasoningBlocks(const std::string& text)
{
    std::string out = text;
    for (;;) {
        const std::size_t open = out.find("<think>");
        if (open == std::string::npos)
            break;
        const std::size_t close = out.find("</think>", open + 7);
        if (close == std::string::npos) {
            out.erase(open);
            break;
        }
        out.erase(open, (close + 8) - open);
    }
    return winshun::trim(out);
}

AsrResult transcribeCloud(const std::vector<float>& pcm16k, const CloudAsrRequest& req,
    const std::atomic_bool& cancel, bool chinese)
{
    AsrResult out;
    if (pcm16k.empty()) {
        out.ok = true;
        return out;
    }

    const std::string url = resolveAsrUrl(req.provider, req.endpoint);
    const std::string model = resolveAsrModel(req.provider, req.model);
    if (url.empty()) {
        out.error = chinese ? "未配置云端语音识别接口地址" : "Cloud ASR endpoint not configured";
        return out;
    }

    const bool localUrl = url.find("127.0.0.1") != std::string::npos || url.find("localhost") != std::string::npos;
    if (req.apiKey.empty() && !localUrl) {
        out.error = chinese ? "未填写语音识别 API 密钥，请在插件设置中填写"
                            : "Speech API key is empty; enter it in plugin settings";
        return out;
    }

    const std::vector<std::uint8_t> wav = encodeWav16(pcm16k, kAsrSampleRate);
    const std::string boundary = "----WinShunVoiceBoundary9e4b7c21";
    std::string body;
    body.reserve(wav.size() + 1024u);

    appendFormField(body, boundary, "model", model);
    if (!req.language.empty() && req.language != "auto" && req.provider != AsrProvider::SiliconFlow) {
        // OpenAI / Groq accept ISO-639-1 ("zh", "en", "ja", "ko").
        const std::string isoLang = (req.language == "yue") ? "zh" : req.language;
        appendFormField(body, boundary, "language", isoLang);
    }
    if (req.provider == AsrProvider::Zhipu && !req.dictionary.hotwords.empty()) {
        winshun::Json::Array hw;
        for (std::size_t i = 0; i < req.dictionary.hotwords.size() && i < 100u; ++i)
            hw.push_back(req.dictionary.hotwords[i]);
        appendFormField(body, boundary, "hotwords", winshun::Json(std::move(hw)).dump());
    } else if (req.provider == AsrProvider::Groq || req.provider == AsrProvider::OpenAi) {
        const std::string prompt = buildAsrPrompt(req.dictionary, 400);
        if (!prompt.empty())
            appendFormField(body, boundary, "prompt", prompt);
    }

    body += "--" + boundary + "\r\n";
    body += "Content-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n";
    body += "Content-Type: audio/wav\r\n\r\n";
    body.append(reinterpret_cast<const char*>(wav.data()), wav.size());
    body += "\r\n--" + boundary + "--\r\n";

    const std::string auth = req.apiKey.empty() ? std::string {} : ("Bearer " + req.apiKey);
    const HttpResponse resp = postBytes(url, "multipart/form-data; boundary=" + boundary, body, auth, req.timeoutMs, cancel);
    if (resp.error == ERROR_CANCELLED || cancel.load(std::memory_order_acquire)) {
        out.canceled = true;
        return out;
    }
    if (resp.error != 0 || resp.status < 200 || resp.status >= 300) {
        out.error = formatHttpFailure(resp, localUrl, chinese);
        return out;
    }

    const auto json = winshun::Json::parse(resp.body);
    if (!json || !json->isObject()) {
        out.error = chinese ? "语音识别服务返回了无法解析的数据" : "Speech service returned invalid JSON";
        return out;
    }
    out.text = stripSenseVoiceTags((*json)["text"].toString());
    out.ok = true;
    return out;
}

AsrResult polishTextWithLlm(const std::string& transcript, const PolishRequest& req,
    const std::atomic_bool& cancel, bool chinese)
{
    AsrResult out;
    if (req.mode == PolishMode::Off || transcript.empty()) {
        out.ok = true;
        out.text = transcript;
        return out;
    }

    const std::string url = resolveChatUrl(req.mode, req.endpoint, req.localPort);
    const bool isLocal = req.mode == PolishMode::Local
        || url.find("127.0.0.1") != std::string::npos || url.find("localhost") != std::string::npos;
    if (req.mode == PolishMode::Cloud && req.apiKey.empty() && !isLocal) {
        out.error = chinese ? "未填写 AI 润色 API 密钥" : "AI polish API key is empty";
        return out;
    }

    const std::string sysPrompt = buildPolishSystemPrompt(req.style, req.customInstruction, req.dictionary, chinese, req.appKind);
    std::string model = winshun::trim(req.model);
    if (model.empty())
        model = (req.mode == PolishMode::Local) ? "local" : "Qwen/Qwen2.5-7B-Instruct";

    winshun::Json::Object payload {
        {"model", model},
        {"temperature", 0.1},
        {"stream", false},
        {"messages", winshun::Json::Array {
            winshun::Json::Object {{"role", "system"}, {"content", sysPrompt}},
            winshun::Json::Object {{"role", "user"}, {"content", transcript}},
        }},
    };
    if (req.mode == PolishMode::Local) {
        payload["chat_template_kwargs"] = winshun::Json::Object {{"enable_thinking", false}};
    }

    const std::string auth = req.apiKey.empty() ? std::string {} : ("Bearer " + req.apiKey);
    const HttpResponse resp = postBytes(url, "application/json; charset=utf-8",
        winshun::Json(std::move(payload)).dump(), auth, req.timeoutMs, cancel);
    if (resp.error == ERROR_CANCELLED || cancel.load(std::memory_order_acquire)) {
        out.canceled = true;
        return out;
    }
    if (resp.error != 0 || resp.status < 200 || resp.status >= 300) {
        out.error = formatHttpFailure(resp, isLocal, chinese);
        return out;
    }

    const auto json = winshun::Json::parse(resp.body);
    if (!json || !json->isObject()) {
        out.error = chinese ? "AI 润色服务返回格式异常" : "AI polish returned invalid JSON";
        return out;
    }
    const auto& choices = (*json)["choices"];
    if (!choices.isArray() || choices.toArray().empty()) {
        out.error = chinese ? "AI 润色未返回有效内容" : "AI polish returned no choices";
        return out;
    }
    const std::string content = stripReasoningBlocks(choices.toArray()[0]["message"]["content"].toString());
    if (content.empty()) {
        out.text = transcript;
    } else {
        out.text = content;
    }
    out.ok = true;
    return out;
}

AsrResult testVoiceServices(const CloudAsrRequest& asrReq, const PolishRequest& polishReq,
    const std::atomic_bool& cancel, bool chinese)
{
    AsrResult out;
    std::string summary;

    if (asrReq.provider != AsrProvider::Local) {
        // Send a tiny 0.3 s silent WAV to verify endpoint, TLS, model, and API key.
        std::vector<float> probe(static_cast<std::size_t>(kAsrSampleRate) / 3u, 0.f);
        CloudAsrRequest probeReq = asrReq;
        probeReq.timeoutMs = 10000;
        const AsrResult r = transcribeCloud(probe, probeReq, cancel, chinese);
        if (r.canceled) {
            out.canceled = true;
            return out;
        }
        if (!r.ok) {
            out.error = (chinese ? "云端语音识别连接失败：" : "Cloud ASR test failed: ") + r.error;
            return out;
        }
        summary = chinese ? "云端语音识别连通正常" : "Cloud ASR connected";
    }

    if (polishReq.mode != PolishMode::Off) {
        PolishRequest probePolish = polishReq;
        probePolish.timeoutMs = 10000;
        const AsrResult r = polishTextWithLlm(chinese ? "嗯测试连接" : "uh test connection", probePolish, cancel, chinese);
        if (r.canceled) {
            out.canceled = true;
            return out;
        }
        if (!r.ok) {
            out.error = (chinese ? "AI 润色连接失败：" : "AI polish test failed: ") + r.error;
            return out;
        }
        if (!summary.empty())
            summary += chinese ? " · " : " · ";
        summary += chinese ? "AI 润色连通正常" : "AI polish connected";
    }

    out.ok = true;
    out.text = summary.empty()
        ? (chinese ? "当前为纯本地模式，无需联网" : "Running in local-only mode")
        : summary;
    return out;
}

} // namespace micfeedback
