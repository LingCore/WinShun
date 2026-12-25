#include "Cloud.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

using winshun::Json;

namespace cb {

namespace {

constexpr const char* kPrefix = "WinShun-";
constexpr const char* kGithubFolder = "WinShun";
constexpr const char* kDefaultWebDavSubfolder = "WinShun";
constexpr int kQuickMs = 30'000; // a listing, a deletion, a probe
constexpr int kTransferMs = 600'000; // up to 10 min total for large backups
constexpr int kStallMs = 60'000; // fail in 60 s if a transfer stops moving
constexpr int kMaxMkcolDepth = 16;

std::string trimmed(const std::string& s)
{
    return winshun::trim(s);
}

bool startsWith(const std::string& s, const char* prefix)
{
    return s.rfind(prefix, 0) == 0;
}

std::string lower(std::string s)
{
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void newestFirst(std::vector<Remote>& backups)
{
    std::sort(backups.begin(), backups.end(), [](const Remote& a, const Remote& b) { return a.name > b.name; });
}

std::string megabytes(std::size_t bytes)
{
    char text[32];
    std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

// The local name of a tag ("d:href", "D:href", "href" -> "href"), lower case.
std::string localName(const std::string& tag)
{
    const std::size_t colon = tag.find(':');
    return lower(colon == std::string::npos ? tag : tag.substr(colon + 1));
}

// Privacy-safe diagnostic snippet from a server's error body (single line,
// printable ASCII/UTF-8, capped at 100 bytes; never contains credentials).
std::string safeSnippet(const std::string& body)
{
    std::string out;
    out.reserve(100);
    bool space = false;
    for (const char ch : body) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!out.empty() && !space) {
                out += ' ';
                space = true;
            }
            continue;
        }
        if (c < 0x20 || c == 0x7f)
            continue;
        space = false;
        out += ch;
        if (out.size() >= 100)
            break;
    }
    return trimmed(out);
}

// Strips userinfo (user:pass@) and query from a URL before writing to plugins.log.
std::string safeLogUrl(const std::string& url)
{
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos)
        return url;
    const std::size_t authorityStart = scheme + 3;
    const std::size_t pathStart = url.find('/', authorityStart);
    const std::size_t at = url.find('@', authorityStart);
    std::string cleaned = url;
    if (at != std::string::npos && (pathStart == std::string::npos || at < pathStart))
        cleaned.erase(authorityStart, at - authorityStart + 1);
    if (const std::size_t query = cleaned.find_first_of("?#"); query != std::string::npos)
        cleaned.resize(query);
    return cleaned;
}

// Logged to stderr -> captured by WinShunPluginHost into plugins.log and
// bundled in WinShun-diagnostics.zip. Never logs passwords or tokens.
void logFailure(const char* service, const char* stage, const std::string& method, const std::string& url, const Response& r)
{
    const std::string snippet = safeSnippet(r.body);
    if (r.error) {
        std::fprintf(stderr, "[cloudbackup] %s stage=%s method=%s url=%s winhttp_error=%lu\n",
            service, stage, method.c_str(), safeLogUrl(url).c_str(), static_cast<unsigned long>(r.error));
    } else {
        std::fprintf(stderr, "[cloudbackup] %s stage=%s method=%s url=%s status=%lu content_type=%s snippet=%s\n",
            service, stage, method.c_str(), safeLogUrl(url).c_str(), static_cast<unsigned long>(r.status),
            r.contentType.c_str(), snippet.c_str());
    }
    std::fflush(stderr);
}

// Test override for retry sleep duration (ms) so tests don't wait seconds.
int retryDelayMs(int attempt, int retryAfterSec)
{
    wchar_t env[16] {};
    const DWORD len = ::GetEnvironmentVariableW(L"WINSHUN_TEST_RETRY_MS", env, 16);
    if (len > 0 && len < 16) {
        const int custom = _wtoi(env);
        if (custom > 0)
            return custom;
    }
    if (retryAfterSec > 0)
        return std::clamp(retryAfterSec, 1, 10) * 1000;
    return attempt == 0 ? 1000 : 3000;
}

bool sleepAbortable(int ms, const std::atomic_bool* canceled)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (canceled && canceled->load())
            return false;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
        std::this_thread::sleep_for(std::min<std::chrono::milliseconds>(left, std::chrono::milliseconds(50)));
    }
    return !(canceled && canceled->load());
}

bool isTransientStatus(DWORD status)
{
    return status == 429 || status == 502 || status == 503 || status == 504;
}

Response sendWithRetry(const Request& q, const std::atomic_bool* canceled)
{
    constexpr int kMaxAttempts = 3;
    Response r;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        r = send(q);
        if (canceled && canceled->load())
            return r;
        const bool transientNet = isTransientNetworkError(r.error);
        const bool transientHttp = r.error == 0 && isTransientStatus(r.status);
        if ((!transientNet && !transientHttp) || attempt + 1 == kMaxAttempts)
            return r;
        if (!sleepAbortable(retryDelayMs(attempt, r.retryAfterSec), canceled)) {
            r.error = ERROR_CANCELLED;
            return r;
        }
    }
    return r;
}

// Splits a normalized http(s) URL into origin ("https://host:port") and path ("/a/b/").
struct SplitUrl {
    std::string origin;
    std::string host; // lower-case host without port
    std::string path; // starts with '/'
    bool valid = false;
};

SplitUrl splitHttpUrl(const std::string& url)
{
    SplitUrl s;
    const std::string low = lower(url);
    std::size_t schemeLen = 0;
    if (startsWith(low, "https://"))
        schemeLen = 8;
    else if (startsWith(low, "http://"))
        schemeLen = 7;
    else
        return s;
    const std::size_t slash = url.find('/', schemeLen);
    s.origin = slash == std::string::npos ? url : url.substr(0, slash);
    s.path = slash == std::string::npos ? "/" : url.substr(slash);
    if (const std::size_t q = s.path.find_first_of("?#"); q != std::string::npos)
        s.path.resize(q);
    if (s.path.empty())
        s.path = "/";
    std::string authority = url.substr(schemeLen, slash == std::string::npos ? std::string::npos : slash - schemeLen);
    if (const std::size_t at = authority.rfind('@'); at != std::string::npos)
        authority.erase(0, at + 1);
    if (!authority.empty() && authority.front() == '[') {
        const std::size_t close = authority.find(']');
        s.host = lower(close == std::string::npos ? authority : authority.substr(0, close + 1));
    } else {
        const std::size_t colon = authority.find(':');
        s.host = lower(colon == std::string::npos ? authority : authority.substr(0, colon));
    }
    s.valid = !s.host.empty();
    return s;
}

// Parent collection URL ("https://h/a/b/" -> "https://h/a/"), empty once at root ("https://h/").
std::string parentCollectionUrl(const std::string& url)
{
    const SplitUrl s = splitHttpUrl(url);
    if (!s.valid)
        return {};
    std::string p = s.path;
    while (p.size() > 1 && p.back() == '/')
        p.pop_back();
    if (p == "/")
        return {};
    const std::size_t slash = p.rfind('/');
    if (slash == std::string::npos || slash == 0)
        return {}; // do not MKCOL server root "/"
    return s.origin + p.substr(0, slash + 1);
}

std::string readFileBytes(const std::string& path, std::size_t maxBytes, bool& tooLarge, std::uint64_t* actualBytes = nullptr)
{
    tooLarge = false;
    if (actualBytes)
        *actualBytes = 0;
    FILE* f = nullptr;
    if (_wfopen_s(&f, winshun::wide(path).c_str(), L"rb") != 0 || !f)
        return {};
    if (_fseeki64(f, 0, SEEK_END) == 0) {
        const __int64 sz = _ftelli64(f);
        if (sz > 0 && actualBytes)
            *actualBytes = static_cast<std::uint64_t>(sz);
        if (sz > static_cast<__int64>(maxBytes)) {
            tooLarge = true;
            std::fclose(f);
            return {};
        }
        _fseeki64(f, 0, SEEK_SET);
    }
    std::string bytes;
    char chunk[64 * 1024];
    for (std::size_t got; (got = std::fread(chunk, 1, sizeof chunk, f)) > 0;) {
        if (bytes.size() + got > maxBytes) {
            tooLarge = true;
            if (actualBytes && *actualBytes < bytes.size() + got)
                *actualBytes = bytes.size() + got;
            bytes.clear();
            break;
        }
        bytes.append(chunk, got);
    }
    std::fclose(f);
    return bytes;
}

// ---- WebDAV ---------------------------------------------------------------------

class WebDav final : public Target {
public:
    WebDav(const Settings& s, bool chinese, const std::atomic_bool* canceled)
        : m_zh(chinese), m_canceled(canceled), m_user(s.webdavUser), m_password(s.webdavPassword)
    {
        m_url = resolveWebDavUrl(s.webdavUrl, s.webdavPath);
        if (!s.webdavUser.empty() || !s.webdavPassword.empty())
            m_authorization = "Basic " + base64(s.webdavUser + ":" + s.webdavPassword);
    }

    std::string key() const override { return "webdav"; }
    std::string label() const override { return "WebDAV"; }
    std::string id() const override { return m_url + "|" + m_user; }

    Outcome list(std::vector<Remote>& out, std::vector<Remote>* syncFiles) override
    {
        out.clear();
        if (syncFiles)
            syncFiles->clear();
        if (!startsWith(lower(m_url), "http://") && !startsWith(lower(m_url), "https://"))
            return {m_zh ? "WebDAV 地址要以 https:// 或 http:// 开头" : "The WebDAV address must start with https:// or http://"};
        Request q = request("PROPFIND", m_url, kQuickMs);
        q.headers["Depth"] = "1";
        q.headers["Content-Type"] = "application/xml; charset=utf-8";
        q.body = "<?xml version=\"1.0\" encoding=\"utf-8\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:getcontentlength/>"
                 "<d:getetag/><d:getlastmodified/></d:prop></d:propfind>";
        const Response r = sendWithRetry(q, m_canceled);
        if (r.error) {
            logFailure("webdav", "list", "PROPFIND", m_url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status == 404 || r.status == 409) {
            return ensureFolder();
        }
        if (r.status == 207 || r.status == 200) {
            if (!isWebDavMultistatus(r.body)) {
                logFailure("webdav", "list-not-dav", "PROPFIND", m_url, r);
                return {m_zh ? "这个地址返回的不是 WebDAV 接口（HTTP " + std::to_string(r.status)
                                   + "，像是普通网页）：请检查地址是否包含 /dav/（坚果云为 https://dav.jianguoyun.com/dav/，AList 需带 /dav/）"
                             : "This address did not return a WebDAV response (HTTP " + std::to_string(r.status)
                                   + ", looks like a web page): check that the URL points to the WebDAV endpoint (e.g. /dav/)"};
            }
            out = webdavListing(r.body, syncFiles);
            return {};
        }
        logFailure("webdav", "list", "PROPFIND", m_url, r);
        return failed("列目录", "listing", r);
    }

    Outcome verify(std::vector<Remote>& out) override
    {
        if (const Outcome listed = list(out, nullptr); !listed.ok())
            return listed;
        // Real write-and-delete probe so "测试连接" guarantees backups can
        // actually be written (catches unwritable roots like Jianguoyun /dav/,
        // AList /dav/, read-only shares, and reverse-proxy PUT blocks before
        // uploading a large backup).
        const std::string probeName = ".winshun-probe-" + std::to_string(::GetTickCount64()) + ".tmp";
        const std::string probeUrl = m_url + urlEncode(probeName);
        Request put = request("PUT", probeUrl, kQuickMs);
        put.headers["Content-Type"] = "application/octet-stream";
        put.body = "ok";
        const Response wr = sendWithRetry(put, m_canceled);
        if (wr.error) {
            logFailure("webdav", "verify-put", "PUT", probeUrl, wr);
            return {(m_zh ? "连接成功，但写入测试失败：" : "Connected, but the write test failed: ") + networkError(wr, m_zh)};
        }
        if (wr.status != 200 && wr.status != 201 && wr.status != 204) {
            logFailure("webdav", "verify-put", "PUT", probeUrl, wr);
            return writeProbeFailed(wr);
        }
        // Best-effort cleanup of the tiny probe file.
        const Response del = sendWithRetry(request("DELETE", probeUrl, kQuickMs), m_canceled);
        if (del.error || (del.status != 200 && del.status != 204 && del.status != 404))
            logFailure("webdav", "verify-cleanup", "DELETE", probeUrl, del);
        return {};
    }

    Outcome upload(const std::string& name, const std::string& bytes, const std::string&, ProgressFn onProgress) override
    {
        return uploadImpl(name, &bytes, {}, std::move(onProgress));
    }

    Outcome uploadFile(const std::string& name, const std::string& filePath, const std::string&, ProgressFn onProgress) override
    {
        return uploadImpl(name, nullptr, filePath, std::move(onProgress));
    }

    Outcome download(const Remote& backup, std::string& bytes, ProgressFn onProgress) override
    {
        const std::string url = m_url + urlEncode(backup.name);
        Request q = request("GET", url, kTransferMs);
        q.stallMs = kStallMs;
        q.maxBody = kMaxBackup;
        q.onDownloadProgress = std::move(onProgress);
        Response r = sendWithRetry(q, m_canceled);
        if (r.error) {
            logFailure("webdav", "download", "GET", url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status != 200) {
            logFailure("webdav", "download", "GET", url, r);
            return failed("下载备份", "downloading", r);
        }
        bytes = std::move(r.body);
        return {};
    }

    Outcome remove(const Remote& backup) override
    {
        const std::string url = m_url + urlEncode(backup.name);
        const Response r = sendWithRetry(request("DELETE", url, kQuickMs), m_canceled);
        if (r.error) {
            logFailure("webdav", "delete", "DELETE", url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status != 200 && r.status != 204 && r.status != 404) {
            logFailure("webdav", "delete", "DELETE", url, r);
            return failed("删除备份", "deleting", r);
        }
        return {};
    }

private:
    Request request(const char* method, const std::string& url, int budgetMs) const
    {
        Request q;
        q.method = method;
        q.url = url;
        q.budgetMs = budgetMs;
        q.canceled = m_canceled;
        q.authUser = m_user;
        q.authPassword = m_password;
        if (!m_authorization.empty())
            q.headers["Authorization"] = m_authorization;
        return q;
    }

    // Minimal Depth: 0 PROPFIND to verify that `url` really is an existing
    // WebDAV collection (prevents treating 405 Method Not Allowed from a
    // non-WebDAV endpoint as "folder already exists").
    struct ProbeResult {
        bool exists = false;
        Response response;
    };

    ProbeResult probeCollection(const std::string& url) const
    {
        Request q = request("PROPFIND", url, kQuickMs);
        q.headers["Depth"] = "0";
        q.headers["Content-Type"] = "application/xml; charset=utf-8";
        q.body = "<?xml version=\"1.0\" encoding=\"utf-8\"?><d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/></d:prop></d:propfind>";
        Response r = sendWithRetry(q, m_canceled);
        const bool ok = r.error == 0 && (r.status == 207 || r.status == 200) && isWebDavMultistatus(r.body);
        return {ok, std::move(r)};
    }

    // Creates one collection and confirms it actually exists when the server
    // answers 405/200/204 instead of 201.
    Outcome mkcolOne(const std::string& url, DWORD& statusOut) const
    {
        const Response made = sendWithRetry(request("MKCOL", url, kQuickMs), m_canceled);
        statusOut = made.status;
        if (made.error) {
            logFailure("webdav", "mkcol", "MKCOL", url, made);
            return {networkError(made, m_zh)};
        }
        if (made.status == 201)
            return {};
        if (made.status == 200 || made.status == 204 || made.status == 405) {
            const ProbeResult verified = probeCollection(url);
            if (verified.exists)
                return {};
            logFailure("webdav", "mkcol-verify", "MKCOL", url, made);
            return {m_zh ? "云端没有这个文件夹，也建不出来（建目录 MKCOL 返回 HTTP " + std::to_string(made.status)
                               + "）：请检查 WebDAV 地址是否指向可写目录"
                         : "The folder does not exist and could not be created (MKCOL returned HTTP "
                               + std::to_string(made.status) + "): check that the WebDAV address points to a writable folder"};
        }
        if (made.status == 401 || made.status == 403) {
            logFailure("webdav", "mkcol", "MKCOL", url, made);
            return failed("建目录", "creating folder", made);
        }
        logFailure("webdav", "mkcol", "MKCOL", url, made);
        return {m_zh ? "云端没有这个文件夹，也建不出来（建目录 MKCOL 返回 HTTP " + std::to_string(made.status)
                           + "）：请检查 WebDAV 地址"
                     : "The folder is not there and could not be made (MKCOL answered HTTP "
                           + std::to_string(made.status) + "): check the WebDAV address"};
    }

    // Ensures `m_url` exists, recursively creating missing parent directories
    // when the server returns 409/404 per RFC 4918.
    Outcome ensureFolder() const
    {
        DWORD status = 0;
        Outcome first = mkcolOne(m_url, status);
        if (first.ok())
            return {};
        if (status != 409 && status != 404)
            return first;

        // Collect ancestor folders upward until one exists on the server.
        std::vector<std::string> missing;
        missing.push_back(m_url);
        std::string cur = parentCollectionUrl(m_url);
        for (int depth = 0; !cur.empty() && depth < kMaxMkcolDepth; ++depth) {
            const ProbeResult p = probeCollection(cur);
            if (p.response.error) {
                logFailure("webdav", "mkcol-probe", "PROPFIND", cur, p.response);
                return {networkError(p.response, m_zh)};
            }
            if (p.response.status == 401 || p.response.status == 403) {
                logFailure("webdav", "mkcol-probe", "PROPFIND", cur, p.response);
                return failed("建目录", "creating folder", p.response);
            }
            if (p.exists)
                break;
            missing.push_back(cur);
            cur = parentCollectionUrl(cur);
        }
        // Only the target itself was missing (parent already existed, yet MKCOL returned 409/404).
        if (missing.size() <= 1)
            return first;

        // Create missing levels top-down.
        for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
            DWORD stepStatus = 0;
            const Outcome step = mkcolOne(*it, stepStatus);
            if (!step.ok())
                return step;
        }
        return {};
    }

    Outcome uploadImpl(const std::string& name, const std::string* bytes, const std::string& filePath, ProgressFn onProgress)
    {
        const std::string url = m_url + urlEncode(name);
        const auto runPut = [&]() -> Response {
            Request q = request("PUT", url, kTransferMs);
            q.stallMs = kStallMs;
            q.headers["Content-Type"] = isSyncName(name) ? "application/json" : "application/zip";
            if (!filePath.empty())
                q.bodyFile = filePath;
            else if (bytes)
                q.body = *bytes;
            q.onUploadProgress = onProgress;
            return sendWithRetry(q, m_canceled);
        };

        Response r = runPut();
        // If the folder vanished or was not created yet, ensure it recursively once and retry PUT.
        if (r.error == 0 && (r.status == 404 || r.status == 409)) {
            logFailure("webdav", "upload-retry-mkcol", "PUT", url, r);
            if (ensureFolder().ok())
                r = runPut();
        }
        if (r.error) {
            logFailure("webdav", "upload", "PUT", url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status != 200 && r.status != 201 && r.status != 204) {
            logFailure("webdav", "upload", "PUT", url, r);
            return uploadFailed(r);
        }
        return {};
    }

    Outcome writeProbeFailed(const Response& r) const
    {
        const std::string code = "HTTP " + std::to_string(r.status);
        switch (r.status) {
        case 401:
        case 403:
            return {m_zh ? "能连上 WebDAV，但没有写入权限（上传测试返回 " + code + "）：检查应用密码/目录权限，或是否触发了坚果云频率限制"
                         : "Connected to WebDAV, but writing is denied (write test returned " + code + "): check credentials/permissions or server rate limits"};
        case 404:
        case 405:
        case 409:
            return {m_zh ? "能连上 WebDAV，但这个目录不能写入文件（上传测试返回 " + code
                               + "）：请填具体可写子目录（坚果云不能直接传到 /dav/ 根目录，AList 需指向已挂载的网盘子目录）"
                         : "Connected to WebDAV, but files cannot be written to this folder (write test returned " + code
                               + "): point to a writable subfolder (not a virtual /dav/ root)"};
        case 507:
            return {m_zh ? "云端空间满了（HTTP 507）" : "The cloud storage is full (HTTP 507)"};
        default:
            return {m_zh ? "能连上 WebDAV，但写入测试失败（" + code + "）：检查服务端配置，持续失败请导出诊断包 WinShun-diagnostics.zip"
                         : "Connected to WebDAV, but the write test failed (" + code + "): check the server, or export WinShun-diagnostics.zip"};
        }
    }

    Outcome uploadFailed(const Response& r) const
    {
        const std::string code = "HTTP " + std::to_string(r.status);
        switch (r.status) {
        case 401:
        case 403:
            return {m_zh ? "上传被拒绝（" + code + "）：检查 WebDAV 账号/应用密码与写入权限，或是否触发了坚果云频率限制"
                         : "Upload denied (" + code + "): check WebDAV credentials, write permissions, or server rate limits"};
        case 404:
        case 405:
        case 409:
            return {m_zh ? "上传失败（" + code + "）：目标目录不存在或不可写（请检查 WebDAV 地址和备份目录，AList 需指向已挂载的网盘子目录）"
                         : "Upload failed (" + code + "): target folder does not exist or is not writable (check the WebDAV URL and folder path)"};
        case 413:
            return {m_zh ? "备份文件超过服务器单文件大小限制（HTTP 413）：检查反向代理（如 Nginx）或网盘单文件上限"
                         : "The backup exceeds the server's file size limit (HTTP 413): check your reverse proxy or storage limits"};
        case 507:
            return {m_zh ? "云端空间满了（HTTP 507）" : "The cloud storage is full (HTTP 507)"};
        default:
            return {m_zh ? "上传失败（WebDAV 服务器回答 " + code + "）：持续失败请在「设置 › 常规 › 诊断日志」导出 WinShun-diagnostics.zip"
                         : "Upload failed (WebDAV server answered " + code + "): export WinShun-diagnostics.zip in Settings if it keeps failing"};
        }
    }

    Outcome failed(const char* zhStage, const char* enStage, const Response& r) const
    {
        const std::string code = "HTTP " + std::to_string(r.status);
        switch (r.status) {
        case 401:
            return {m_zh ? "WebDAV 的用户名或密码不对（坚果云等要填“应用密码”，不是登录密码；HTTP 401）"
                         : "The WebDAV user name or password is wrong (some services want an app password, not the sign-in one; HTTP 401)"};
        case 403:
            return {m_zh ? "WebDAV 拒绝访问（HTTP 403）：检查应用密码和目录权限，或是否触发了坚果云频率限制"
                         : "WebDAV access denied (HTTP 403): check the app password, folder permissions, or server rate limits"};
        case 404:
            return {m_zh ? std::string(zhStage) + "时云端没有这个地址（HTTP 404）：检查 WebDAV 地址和备份目录"
                         : "Nothing at that address while " + std::string(enStage) + " (HTTP 404): check the WebDAV address and folder"};
        case 429:
            return {m_zh ? "WebDAV 请求太频繁被限流（HTTP 429）：请稍后再试"
                         : "WebDAV rate limit reached (HTTP 429): please try again later"};
        case 507:
            return {m_zh ? "云端空间满了（HTTP 507）" : "The cloud storage is full (HTTP 507)"};
        default:
            return {m_zh ? std::string(zhStage) + "失败（WebDAV 服务器回答 " + code + "）：持续失败请导出诊断包 WinShun-diagnostics.zip"
                         : "Failed while " + std::string(enStage) + " (WebDAV server answered " + code + ")"};
        }
    }

    bool m_zh;
    const std::atomic_bool* m_canceled;
    std::string m_url;
    std::string m_user;
    std::string m_password;
    std::string m_authorization;
};

// ---- GitHub ---------------------------------------------------------------------

bool isLoopbackHttp(const std::string& url)
{
    const std::string low = lower(url);
    for (const char* prefix : {"http://127.0.0.1", "http://localhost", "http://[::1]"}) {
        const std::size_t n = std::strlen(prefix);
        if (startsWith(low, prefix) && (low.size() == n || low[n] == ':' || low[n] == '/'))
            return true;
    }
    return false;
}

class GitHub final : public Target {
public:
    GitHub(const Settings& s, std::optional<Repo> repo, bool chinese, const std::atomic_bool* canceled)
        : m_zh(chinese), m_canceled(canceled), m_valid(repo.has_value()), m_repo(repo ? *repo : Repo {}), m_token(trimmed(s.githubToken))
    {
        m_api = trimmed(s.githubApi);
        if (m_api.empty())
            m_api = "https://api.github.com";
        while (!m_api.empty() && m_api.back() == '/')
            m_api.pop_back();
    }

    std::string key() const override { return "github"; }
    std::string label() const override { return "GitHub"; }
    std::string id() const override { return m_api + "|" + m_repo.owner + "/" + m_repo.name; }

    Outcome list(std::vector<Remote>& out, std::vector<Remote>* syncFiles) override
    {
        bool pushAllowed = true;
        return listImpl(out, syncFiles, pushAllowed);
    }

    Outcome verify(std::vector<Remote>& out) override
    {
        bool pushAllowed = true;
        if (const Outcome listed = listImpl(out, nullptr, pushAllowed); !listed.ok())
            return listed;
        if (!pushAllowed) {
            return {m_zh ? "能读到仓库 " + m_repo.owner + "/" + m_repo.name + "，但这个令牌没有写入权限（细粒度令牌要把 Contents 设为 Read and write）"
                         : "Reached " + m_repo.owner + "/" + m_repo.name + ", but this token cannot write to it (set Contents to Read and write)"};
        }
        return {};
    }

    Outcome upload(const std::string& name, const std::string& bytes, const std::string& replacing, ProgressFn onProgress) override
    {
        if (const Outcome bad = checkApi(); !bad.ok())
            return bad;
        if (bytes.size() > kMaxGithub)
            return {m_zh ? "备份有 " + megabytes(bytes.size()) + "，GitHub 这样传最多 50 MB：删掉用不着的插件，或改用 WebDAV"
                         : "The backup is " + megabytes(bytes.size()) + "; GitHub takes at most 50 MB this way: remove plugins you do not use, or use WebDAV"};
        const std::string url = folderUrl() + "/" + urlEncode(name);
        Request q = request("PUT", url, kTransferMs);
        q.stallMs = kStallMs;
        q.headers["Content-Type"] = "application/json";
        Json::Object body {{"message", (isSyncName(name) ? "Win顺 settings sync " : "Win顺 backup ") + name}, {"content", base64(bytes)}};
        if (!replacing.empty())
            body["sha"] = replacing;
        q.body = Json(std::move(body)).dump();
        q.onUploadProgress = std::move(onProgress);
        const Response r = sendWithRetry(q, m_canceled);
        if (r.error) {
            logFailure("github", "upload", "PUT", url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status != 200 && r.status != 201) {
            logFailure("github", "upload", "PUT", url, r);
            return failed(r);
        }
        return {};
    }

    Outcome uploadFile(const std::string& name, const std::string& filePath, const std::string& replacing, ProgressFn onProgress) override
    {
        bool tooLarge = false;
        std::uint64_t actualBytes = 0;
        const std::string bytes = readFileBytes(filePath, kMaxGithub, tooLarge, &actualBytes);
        if (tooLarge) {
            const std::string sizeLabel = actualBytes > 0 ? megabytes(static_cast<std::size_t>(actualBytes)) : std::string();
            return {m_zh ? (sizeLabel.empty() ? "备份超过 50 MB" : "备份有 " + sizeLabel) + "，GitHub 这样传最多 50 MB：删掉用不着的插件，或改用 WebDAV"
                         : (sizeLabel.empty() ? "The backup exceeds 50 MB" : "The backup is " + sizeLabel) + "; GitHub takes at most 50 MB this way: remove plugins you do not use, or use WebDAV"};
        }
        if (bytes.empty())
            return {m_zh ? "备份文件读不出来" : "The backup file could not be read"};
        return upload(name, bytes, replacing, std::move(onProgress));
    }

    Outcome download(const Remote& backup, std::string& bytes, ProgressFn onProgress) override
    {
        if (const Outcome bad = checkApi(); !bad.ok())
            return bad;
        const std::string url = folderUrl() + "/" + urlEncode(backup.name);
        Request q = request("GET", url, kTransferMs);
        q.stallMs = kStallMs;
        q.headers["Accept"] = "application/vnd.github.raw+json";
        q.maxBody = kMaxBackup;
        q.onDownloadProgress = std::move(onProgress);
        Response r = sendWithRetry(q, m_canceled);
        if (r.error) {
            logFailure("github", "download", "GET", url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status != 200) {
            logFailure("github", "download", "GET", url, r);
            return failed(r);
        }
        bytes = std::move(r.body);
        return {};
    }

    Outcome remove(const Remote& backup) override
    {
        if (const Outcome bad = checkApi(); !bad.ok())
            return bad;
        const std::string url = folderUrl() + "/" + urlEncode(backup.name);
        Request q = request("DELETE", url, kQuickMs);
        q.headers["Content-Type"] = "application/json";
        q.body = Json(Json::Object {{"message", "Win顺 backup: remove " + backup.name}, {"sha", backup.sha}}).dump();
        const Response r = sendWithRetry(q, m_canceled);
        if (r.error) {
            logFailure("github", "delete", "DELETE", url, r);
            return {networkError(r, m_zh)};
        }
        if (r.status != 200 && r.status != 404) {
            logFailure("github", "delete", "DELETE", url, r);
            return failed(r);
        }
        return {};
    }

private:
    Outcome listImpl(std::vector<Remote>& out, std::vector<Remote>* syncFiles, bool& pushAllowed)
    {
        out.clear();
        if (syncFiles)
            syncFiles->clear();
        pushAllowed = true;
        if (!m_valid)
            return {m_zh ? "GitHub 仓库要写成“用户名/仓库名”，或直接贴仓库的网址" : "Write the GitHub repository as owner/name, or paste its address"};
        if (const Outcome bad = checkApi(); !bad.ok())
            return bad;
        // A backup holds the settings and the favorites: never into a
        // repository everybody can read.
        const std::string repoEndpoint = repoUrl();
        const Response about = sendWithRetry(request("GET", repoEndpoint, kQuickMs), m_canceled);
        if (about.error) {
            logFailure("github", "repo", "GET", repoEndpoint, about);
            return {networkError(about, m_zh)};
        }
        if (about.status != 200) {
            logFailure("github", "repo", "GET", repoEndpoint, about);
            return failed(about);
        }
        const auto repo = Json::parse(about.body);
        if (!repo || !repo->isObject())
            return {m_zh ? "GitHub 的回答看不懂" : "GitHub's answer could not be read"};
        if (!(*repo)["private"].toBool(false))
            return {m_zh ? m_repo.owner + "/" + m_repo.name + " 是公开仓库：备份里有你的设置和收藏，不会传上去。请换一个私有仓库"
                         : m_repo.owner + "/" + m_repo.name + " is public: a backup holds your settings and favorites and is not uploaded there. Use a private repository"};
        if ((*repo)["permissions"].isObject() && (*repo)["permissions"].has("push"))
            pushAllowed = (*repo)["permissions"]["push"].toBool(true);
        const std::string folderEndpoint = folderUrl();
        const Response r = sendWithRetry(request("GET", folderEndpoint, kQuickMs), m_canceled);
        if (r.error) {
            logFailure("github", "list", "GET", folderEndpoint, r);
            return {networkError(r, m_zh)};
        }
        if (r.status == 404)
            return {}; // nothing uploaded yet (or an empty repository)
        if (r.status != 200) {
            logFailure("github", "list", "GET", folderEndpoint, r);
            return failed(r);
        }
        const auto listing = Json::parse(r.body);
        if (!listing || !listing->isArray())
            return {m_zh ? "GitHub 的回答看不懂" : "GitHub's answer could not be read"};
        for (const Json& entry : listing->toArray()) {
            if (entry["type"].toString() != "file")
                continue;
            const std::string name = entry["name"].toString();
            const std::string sha = entry["sha"].toString();
            if (parseName(name))
                out.push_back({name, entry["size"].toInt(-1), sha, sha});
            else if (syncFiles && isSyncName(name))
                syncFiles->push_back({name, entry["size"].toInt(-1), sha, sha});
        }
        newestFirst(out);
        return {};
    }

    Outcome checkApi() const
    {
        if (!startsWith(lower(m_api), "https://") && !isLoopbackHttp(m_api))
            return {m_zh ? "GitHub API 地址必须使用 https://" : "The GitHub API address must use https://"};
        return {};
    }

    std::string repoUrl() const { return m_api + "/repos/" + urlEncode(m_repo.owner) + "/" + urlEncode(m_repo.name); }
    std::string folderUrl() const { return repoUrl() + "/contents/" + kGithubFolder; }

    Request request(const char* method, const std::string& url, int budgetMs) const
    {
        Request q;
        q.method = method;
        q.url = url;
        q.budgetMs = budgetMs;
        q.canceled = m_canceled;
        q.headers["Authorization"] = "Bearer " + m_token;
        q.headers["Accept"] = "application/vnd.github+json";
        q.headers["X-GitHub-Api-Version"] = "2022-11-28";
        return q;
    }

    Outcome failed(const Response& r) const
    {
        const std::string repo = m_repo.owner + "/" + m_repo.name;
        switch (r.status) {
        case 401:
            return {m_zh ? "GitHub 令牌不对，或已经过期" : "The GitHub token is wrong or has expired"};
        case 403:
        case 404:
            return {m_zh ? "找不到仓库 " + repo + "，或令牌没有它的读写权限（细粒度令牌要给这个仓库的 Contents 读写权限）"
                         : "Repository " + repo + " was not found, or the token may not read and write it (a fine-grained token needs Contents: read and write)"};
        default: {
            const auto body = Json::parse(r.body);
            std::string said = body && body->isObject() ? (*body)["message"].toString() : std::string();
            if (said.size() > 120)
                said.resize(120);
            return {(m_zh ? "GitHub 回答 " : "GitHub answered ") + std::to_string(r.status) + (said.empty() ? "" : (m_zh ? "：" : ": ") + said)};
        }
        }
    }

    bool m_zh;
    const std::atomic_bool* m_canceled;
    bool m_valid;
    Repo m_repo;
    std::string m_token;
    std::string m_api;
};

std::string unescaped(std::string text)
{
    static const std::pair<const char*, const char*> kEntities[] = {
        {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    for (const auto& [entity, plain] : kEntities) {
        for (std::size_t at = text.find(entity); at != std::string::npos; at = text.find(entity, at + 1))
            text.replace(at, std::strlen(entity), plain);
    }
    return text;
}

} // namespace

Settings settingsFrom(const Json& json)
{
    Settings s;
    s.webdavUrl = trimmed(json["webdavUrl"].toString());
    s.webdavPath = trimmed(json["webdavPath"].toString());
    s.webdavUser = trimmed(json["webdavUser"].toString());
    s.webdavPassword = json["webdavPassword"].toString();
    s.githubRepo = trimmed(json["githubRepo"].toString());
    s.githubToken = trimmed(json["githubToken"].toString());
    s.githubApi = trimmed(json["githubApi"].toString());
    const Json& keep = json["keep"];
    long long n = keep.isNumber() ? keep.toInt() : keep.isString() ? std::atoll(keep.toString().c_str()) : 10;
    s.keep = static_cast<int>(std::clamp<long long>(n <= 0 ? 10 : n, 1, 100));
    s.automatic = json["automatic"].toBool(true);
    return s;
}

std::string base64(const std::string& bytes)
{
    static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const unsigned v = (static_cast<unsigned char>(bytes[i]) << 16) | (static_cast<unsigned char>(bytes[i + 1]) << 8)
            | static_cast<unsigned char>(bytes[i + 2]);
        out += kAlphabet[v >> 18];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i < bytes.size()) {
        unsigned v = static_cast<unsigned char>(bytes[i]) << 16;
        const bool two = i + 1 < bytes.size();
        if (two)
            v |= static_cast<unsigned char>(bytes[i + 1]) << 8;
        out += kAlphabet[v >> 18];
        out += kAlphabet[(v >> 12) & 63];
        out += two ? kAlphabet[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::string urlEncode(const std::string& segment)
{
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : segment) {
        const auto c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~')
            out += ch;
        else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

std::string urlDecode(const std::string& text)
{
    const auto hex = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
            out += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
            i += 2;
        } else
            out += text[i];
    }
    return out;
}

std::string encodeAddress(const std::string& url)
{
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : url) {
        const auto c = static_cast<unsigned char>(ch);
        if (c > 0x20 && c < 0x7f)
            out += ch;
        else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

std::string resolveWebDavUrl(const std::string& rawUrl, const std::string& rawSubPath)
{
    std::string url = trimmed(rawUrl);
    if (url.empty())
        return {};
    const std::string low = lower(url);
    if (startsWith(low, "davs://"))
        url.replace(0, 7, "https://");
    else if (startsWith(low, "webdavs://"))
        url.replace(0, 10, "https://");
    else if (startsWith(low, "dav://"))
        url.replace(0, 6, "http://");
    else if (startsWith(low, "webdav://"))
        url.replace(0, 9, "http://");

    url = encodeAddress(url);
    const SplitUrl split = splitHttpUrl(url);
    if (!split.valid) {
        if (!url.empty() && url.back() != '/')
            url += '/';
        return url;
    }

    std::string path = split.path;
    if (path.empty() || path.back() != '/')
        path += '/';

    // Parse optional subfolder path (normalizes Windows backslashes and ignores
    // empty, "." or ".." segments).
    std::vector<std::string> subSegments;
    std::string sub = trimmed(rawSubPath);
    std::replace(sub.begin(), sub.end(), '\\', '/');
    for (std::size_t i = 0; i < sub.size();) {
        const std::size_t next = sub.find('/', i);
        const std::string seg = trimmed(sub.substr(i, next == std::string::npos ? std::string::npos : next - i));
        if (!seg.empty() && seg != "." && seg != "..")
            subSegments.push_back(seg);
        if (next == std::string::npos)
            break;
        i = next + 1;
    }

    // Jianguoyun (Nutstore) forbids PUT directly in /dav/ (its virtual root).
    // If a user pastes the official https://dav.jianguoyun.com/dav/ (or root)
    // without a subfolder, place backups under /dav/WinShun/ automatically.
    const bool isJianguoyun = split.host == "dav.jianguoyun.com";
    const std::string lowPath = lower(path);
    if (isJianguoyun) {
        if (lowPath == "/")
            path = "/dav/";
        if (subSegments.empty() && (lowPath == "/" || lowPath == "/dav/"))
            subSegments.emplace_back(kDefaultWebDavSubfolder);
    }

    for (const std::string& seg : subSegments)
        path += urlEncode(seg) + '/';

    return split.origin + path;
}

bool isWebDavMultistatus(const std::string& xml)
{
    for (std::size_t at = xml.find('<'); at != std::string::npos; at = xml.find('<', at + 1)) {
        const std::size_t end = xml.find('>', at);
        if (end == std::string::npos)
            break;
        if (at + 1 < end && (xml[at + 1] == '/' || xml[at + 1] == '!' || xml[at + 1] == '?'))
            continue;
        std::string tag = xml.substr(at + 1, end - at - 1);
        if (const std::size_t space = tag.find_first_of(" \t\r\n/"); space != std::string::npos)
            tag.resize(space);
        if (localName(tag) == "multistatus")
            return true;
    }
    return false;
}

std::string backupName(const SYSTEMTIME& t, const std::string& computer)
{
    char stamp[32];
    std::snprintf(stamp, sizeof stamp, "%04d-%02d-%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::string pc;
    for (const char ch : computer) {
        const auto c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) && c < 0x80)
            pc += ch;
        else if ((ch == '-' || ch == '_') && !pc.empty())
            pc += ch;
        if (pc.size() == 32)
            break;
    }
    while (!pc.empty() && (pc.back() == '-' || pc.back() == '_'))
        pc.pop_back();
    return std::string(kPrefix) + stamp + (pc.empty() ? "" : "-" + pc) + ".zip";
}

std::optional<Name> parseName(const std::string& name)
{
    // WinShun-YYYY-MM-DD-HHMMSS[-computer].zip
    static const char kShape[] = "dddd-dd-dd-dddddd";
    const std::size_t prefix = std::strlen(kPrefix);
    const std::size_t shape = sizeof kShape - 1;
    if (name.size() < prefix + shape + 4 || name.compare(0, prefix, kPrefix) != 0
        || name.compare(name.size() - 4, 4, ".zip") != 0)
        return std::nullopt;
    for (std::size_t i = 0; i < shape; ++i) {
        const char c = name[prefix + i];
        if (kShape[i] == 'd' ? !(c >= '0' && c <= '9') : c != '-')
            return std::nullopt;
    }
    Name parsed;
    const std::string stamp = name.substr(prefix, shape);
    parsed.when = stamp.substr(0, 10) + " " + stamp.substr(11, 2) + ":" + stamp.substr(13, 2);
    parsed.second = stamp.substr(15, 2);
    const std::string rest = name.substr(prefix + shape, name.size() - prefix - shape - 4);
    if (!rest.empty()) {
        if (rest[0] != '-' || rest.size() < 2 || rest.size() > 33)
            return std::nullopt;
        for (std::size_t i = 1; i < rest.size(); ++i) {
            const auto c = static_cast<unsigned char>(rest[i]);
            if (!(std::isalnum(c) && c < 0x80) && rest[i] != '-' && rest[i] != '_')
                return std::nullopt;
        }
        parsed.computer = rest.substr(1);
    }
    return parsed;
}

std::unique_ptr<Target> webdavTarget(const Settings& settings, bool chinese, const std::atomic_bool* canceled)
{
    if (!settings.webdav())
        return nullptr;
    return std::make_unique<WebDav>(settings, chinese, canceled);
}

std::unique_ptr<Target> githubTarget(const Settings& settings, bool chinese, const std::atomic_bool* canceled)
{
    if (!settings.github())
        return nullptr;
    // What is not a repository's name: list() says how to write one.
    return std::make_unique<GitHub>(settings, parseRepo(settings.githubRepo), chinese, canceled);
}

bool isSyncName(const std::string& name)
{
    static const char kStart[] = "WinShun-sync-";
    const std::size_t start = sizeof kStart - 1;
    return name.size() == start + 32 + 5 && name.compare(0, start, kStart) == 0 && name.compare(start + 32, 5, ".json") == 0
        && name.substr(start, 32).find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::vector<Remote> webdavListing(const std::string& xml, std::vector<Remote>* syncFiles)
{
    std::vector<Remote> found;
    Remote current;
    bool inside = false;
    for (std::size_t at = xml.find('<'); at != std::string::npos; at = xml.find('<', at + 1)) {
        const std::size_t end = xml.find('>', at);
        if (end == std::string::npos)
            break;
        std::string tag = xml.substr(at + 1, end - at - 1);
        const bool closing = !tag.empty() && tag[0] == '/';
        if (closing)
            tag.erase(0, 1);
        if (const std::size_t space = tag.find_first_of(" \t\r\n/"); space != std::string::npos)
            tag.resize(space);
        const std::string name = localName(tag);
        if (name == "response") {
            if (!closing) {
                current = {};
                inside = true;
            } else if (inside) {
                inside = false;
                if (parseName(current.name))
                    found.push_back(current);
                else if (syncFiles && isSyncName(current.name))
                    syncFiles->push_back(current);
            }
            continue;
        }
        if (closing || !inside || (name != "href" && name != "getcontentlength" && name != "getetag" && name != "getlastmodified"))
            continue;
        const std::size_t close = xml.find('<', end + 1);
        if (close == std::string::npos)
            break;
        const std::string text = trimmed(unescaped(xml.substr(end + 1, close - end - 1)));
        if (name == "href") {
            std::string path = text;
            if (const std::size_t query = path.find_first_of("?#"); query != std::string::npos)
                path.resize(query);
            while (!path.empty() && path.back() == '/')
                path.pop_back();
            const std::size_t slash = path.rfind('/');
            current.name = urlDecode(slash == std::string::npos ? path : path.substr(slash + 1));
        } else if (name == "getetag" || name == "getlastmodified") {
            if (!text.empty()) // a server that has none: the file is fetched each time
                current.stamp += text + ";";
        } else if (!text.empty() && text.find_first_not_of("0123456789") == std::string::npos)
            current.size = std::atoll(text.c_str());
    }
    newestFirst(found);
    return found;
}

std::optional<Repo> parseRepo(const std::string& text)
{
    std::string s = trimmed(text);
    if (const std::size_t scheme = s.find("://"); scheme != std::string::npos) {
        s.erase(0, scheme + 3);
        const std::size_t slash = s.find('/');
        if (slash == std::string::npos)
            return std::nullopt;
        s.erase(0, slash + 1); // the host
    } else if (startsWith(lower(s), "github.com/"))
        s.erase(0, 11);
    if (const std::size_t query = s.find_first_of("?#"); query != std::string::npos)
        s.resize(query);
    while (!s.empty() && s.back() == '/')
        s.pop_back();
    const std::size_t slash = s.find('/');
    if (slash == std::string::npos || slash == 0)
        return std::nullopt;
    Repo repo {s.substr(0, slash), s.substr(slash + 1)};
    if (const std::size_t more = repo.name.find('/'); more != std::string::npos)
        repo.name.resize(more); // …/tree/main
    if (repo.name.size() > 4 && repo.name.compare(repo.name.size() - 4, 4, ".git") == 0)
        repo.name.resize(repo.name.size() - 4);
    const auto fine = [](const std::string& part) {
        return !part.empty() && part.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos;
    };
    if (!fine(repo.owner) || !fine(repo.name))
        return std::nullopt;
    return repo;
}

} // namespace cb
