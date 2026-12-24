#include "LocalAsr.h"

#include "Fbank.h"
#include "GpuAsr.h"
#include "TextPostProcess.h"
#include "winshun.h"

#include "sherpa-onnx/c-api/c-api.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>

namespace micfeedback {

namespace {

struct PinnedFile {
    const wchar_t* relPath; // relative path inside modelDir(id)
    const char* url;
    std::uint64_t size;
    const char* sha256;
};

// 0a. Qwen3-ASR 0.6B GGUF Q8_0 (Vulkan GPU — NVIDIA RTX / AMD / Intel, ~972 MB, ~0.15-0.25 s)
constexpr std::array<PinnedFile, 2> kQwen3Asr06BGpuFiles {{
    {L"mmproj-Qwen3-ASR-0.6B-Q8_0.gguf",
     "https://hf-mirror.com/ggml-org/Qwen3-ASR-0.6B-GGUF/resolve/b98bf4381df3b400b929dcaff0dc83b6dafe221b/mmproj-Qwen3-ASR-0.6B-Q8_0.gguf",
     214392544ull,
     "3b5e371a03e7d14bc1b5a66f38ff3c5eec3a99b3f96deb72b3814da9adafb16d"},
    {L"Qwen3-ASR-0.6B-Q8_0.gguf",
     "https://hf-mirror.com/ggml-org/Qwen3-ASR-0.6B-GGUF/resolve/b98bf4381df3b400b929dcaff0dc83b6dafe221b/Qwen3-ASR-0.6B-Q8_0.gguf",
     804749536ull,
     "05c9e10cecb37f6fc0cac0e786195dba82f12c15021f0b8a09473dbf3b6f090d"},
}};

// 0b. Qwen3-ASR 1.7B GGUF Q8_0 (Vulkan GPU Flagship — RTX 8GB+, ~2.35 GB)
constexpr std::array<PinnedFile, 2> kQwen3Asr17BGpuFiles {{
    {L"mmproj-Qwen3-ASR-1.7B-Q8_0.gguf",
     "https://hf-mirror.com/ggml-org/Qwen3-ASR-1.7B-GGUF/resolve/3b2c29585c2180452ccb14d3b6b58127f352400d/mmproj-Qwen3-ASR-1.7B-Q8_0.gguf",
     355709376ull,
     "24eaf9a96fa94fe36ed0c1de68d44cccdb3f2229ee614e5b1b5bab951bc37883"},
    {L"Qwen3-ASR-1.7B-Q8_0.gguf",
     "https://hf-mirror.com/ggml-org/Qwen3-ASR-1.7B-GGUF/resolve/3b2c29585c2180452ccb14d3b6b58127f352400d/Qwen3-ASR-1.7B-Q8_0.gguf",
     2165035232ull,
     "cd5f5ce9d7c9c03ff47d54d7f2726e63a39e61e3001640c5d08b6e4d3aed1e6d"},
}};

// Official llama.cpp b12359 Vulkan runtime zip (downloaded on demand only if
// winshun.localmodel is not installed; ~36.3 MB, MIT).
constexpr std::uint64_t kLlamaVulkanZipSize = 38090643ull;
constexpr const char* kLlamaVulkanZipSha256 = "e8d18c6e4210cca87e7307c2ea78363ac8d158e4e1397358ec96ab70b53a0d5e";
constexpr std::array<const char*, 3> kLlamaVulkanZipUrls {{
    "https://gh-proxy.com/https://github.com/ggml-org/llama.cpp/releases/download/b12359/llama-b12359-bin-win-vulkan-x64.zip",
    "https://ghfast.top/https://github.com/ggml-org/llama.cpp/releases/download/b12359/llama-b12359-bin-win-vulkan-x64.zip",
    "https://github.com/ggml-org/llama.cpp/releases/download/b12359/llama-b12359-bin-win-vulkan-x64.zip",
}};

// 1. Qwen3-ASR 0.6B INT8 (Apache 2.0, pinned ModelScope zengshuishui/Qwen3-ASR-onnx)
constexpr std::array<PinnedFile, 9> kQwen3AsrFiles {{
    {L"tokenizer\\chat_template.json",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/tokenizer/chat_template.json",
     1161ull,
     "75a8cfca24f00de72d796fbfed6858fc9614ef3dabd8696684cc3bc03a9c58ff"},
    {L"tokenizer\\config.json",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/tokenizer/config.json",
     6193ull,
     "76d3ae4601ce939830b2517f4a6cadb86cc51316c3900af6b020b051c21a478c"},
    {L"tokenizer\\preprocessor_config.json",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/tokenizer/preprocessor_config.json",
     330ull,
     "45e120a4eda2c20c5d7f2ea9354e63536bf35e27aa573fb7cdf78017b378770d"},
    {L"tokenizer\\tokenizer_config.json",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/tokenizer/tokenizer_config.json",
     12487ull,
     "4942d005604266809309cabc9f4e9cb89ce855d59b14681fdc0e1cc62ea26c4c"},
    {L"tokenizer\\merges.txt",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/tokenizer/merges.txt",
     1671853ull,
     "8831e4f1a044471340f7c0a83d7bd71306a5b867e95fd870f74d0c5308a904d5"},
    {L"tokenizer\\vocab.json",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/tokenizer/vocab.json",
     2776833ull,
     "ca10d7e9fb3ed18575dd1e277a2579c16d108e32f27439684afa0e10b1440910"},
    {L"conv_frontend.onnx",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/model_0.6B/conv_frontend.onnx",
     44148281ull,
     "d22dc4423e0940e49884e903d2ea2f7e5567c14fc1aed97e4e26d6b8f208ef9e"},
    {L"encoder.int8.onnx",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/c69fb1666ccb59a82c09840c511a6c894e6a2482/model_0.6B/encoder.int8.onnx",
     182491662ull,
     "60748d3e6744a57c9c91e1b17424a6c2990567e8adceb0783940c03ed98fa9d9"},
    {L"decoder.int8.onnx",
     "https://www.modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/de9e449eb376dcb472c1ce8141fbae8d524fabbd/model_0.6B/decoder.int8.onnx",
     755914231ull,
     "4f6885be5959ae26af3089d38ee7972c5fafbeeb1cf8d5e76eab6d8b61ca5771"},
}};

// 2. SenseVoice-Small INT8 (pinned ModelScope xiaowangge/sherpa-onnx-sense-voice-small)
constexpr std::array<PinnedFile, 2> kSenseVoiceFiles {{
    {L"tokens.txt",
     "https://www.modelscope.cn/models/xiaowangge/sherpa-onnx-sense-voice-small/resolve/4c244d4b1a7a93539c408d61de4bbcf0966ac39f/tokens.txt",
     315894ull,
     "f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc"},
    {L"model_q8.onnx",
     "https://www.modelscope.cn/models/xiaowangge/sherpa-onnx-sense-voice-small/resolve/1faa169e9bc83503acb1b41541b26de8aaa8fe0f/model_q8.onnx",
     239234116ull,
     "6887cdd6fc94c3e4cb5aea8b62dead45229643708d20b8ec8a4a736dfb45f6af"},
}};

// 3. NVIDIA Parakeet TDT 0.6B v2 INT8 (CC-BY-4.0, hf-mirror csukuangfj)
constexpr std::array<PinnedFile, 4> kParakeetFiles {{
    {L"tokens.txt",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8/resolve/main/tokens.txt",
     9384ull,
     "ec182b70dd42113aff6c5372c75cac58c952443eb22322f57bbd7f53977d497d"},
    {L"joiner.int8.onnx",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8/resolve/main/joiner.int8.onnx",
     1739080ull,
     "77a29f3e5ac7d37074e0af465391b80f314015d5b97f0f90c6c7767f1d56f428"},
    {L"decoder.int8.onnx",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8/resolve/main/decoder.int8.onnx",
     7257753ull,
     "4d097bae3bac5c96018d5293ba39f1b657296102b142affda40378f38b020f41"},
    {L"encoder.int8.onnx",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8/resolve/main/encoder.int8.onnx",
     652282309ull,
     "92a10bd9c23936ea0566c29f963bc57c2a5df4261b6a8921c39abea66557ca8b"},
}};

// 4. OpenAI Whisper Large-v3-Turbo INT8 (MIT, hf-mirror csukuangfj)
constexpr std::array<PinnedFile, 3> kWhisperTurboFiles {{
    {L"turbo-tokens.txt",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-whisper-turbo/resolve/main/turbo-tokens.txt",
     816730ull,
     "b34b360dbb493e781e479794586d661700670d65564001f23024971d1f2fa126"},
    {L"turbo-decoder.int8.onnx",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-whisper-turbo/resolve/main/turbo-decoder.int8.onnx",
     361080764ull,
     "20accd02388482eb3a46bd615631adfdc85e1eb2c7db9ea3f02a40ffe6b81547"},
    {L"turbo-encoder.int8.onnx",
     "https://hf-mirror.com/csukuangfj/sherpa-onnx-whisper-turbo/resolve/main/turbo-encoder.int8.onnx",
     674716297ull,
     "b02dcdf54f348741e93fe732b67d933c8dcb6735655f710640143081db38878b"},
}};

struct FileListView {
    const PinnedFile* data = nullptr;
    std::size_t count = 0;
};

FileListView filesForModel(LocalModelId id) noexcept
{
    switch (id) {
    case LocalModelId::Qwen3Asr06BGpu:
        return {kQwen3Asr06BGpuFiles.data(), kQwen3Asr06BGpuFiles.size()};
    case LocalModelId::Qwen3Asr17BGpu:
        return {kQwen3Asr17BGpuFiles.data(), kQwen3Asr17BGpuFiles.size()};
    case LocalModelId::Qwen3Asr06B:
        return {kQwen3AsrFiles.data(), kQwen3AsrFiles.size()};
    case LocalModelId::SenseVoiceSmall:
        return {kSenseVoiceFiles.data(), kSenseVoiceFiles.size()};
    case LocalModelId::ParakeetTdt06B:
        return {kParakeetFiles.data(), kParakeetFiles.size()};
    case LocalModelId::WhisperTurbo:
        return {kWhisperTurboFiles.data(), kWhisperTurboFiles.size()};
    }
    return {kQwen3AsrFiles.data(), kQwen3AsrFiles.size()};
}

std::uint64_t sumBytes(FileListView view) noexcept
{
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < view.count; ++i)
        total += view.data[i].size;
    return total;
}

struct WinHttpGuard {
    HINTERNET h = nullptr;
    explicit WinHttpGuard(HINTERNET handle = nullptr) : h(handle) {}
    ~WinHttpGuard()
    {
        if (h)
            ::WinHttpCloseHandle(h);
    }
    WinHttpGuard(const WinHttpGuard&) = delete;
    WinHttpGuard& operator=(const WinHttpGuard&) = delete;
};

struct HandleGuard {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit HandleGuard(HANDLE handle = INVALID_HANDLE_VALUE) : h(handle) {}
    ~HandleGuard() { close(); }
    void close()
    {
        if (h != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
};

std::string sha256File(const std::filesystem::path& path, const std::atomic_bool& cancel)
{
    HandleGuard file(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (file.h == INVALID_HANDLE_VALUE)
        return {};

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
        return {};

    DWORD objSize = 0;
    DWORD cbData = 0;
    if (!BCRYPT_SUCCESS(::BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objSize), sizeof objSize, &cbData, 0))) {
        ::BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }
    std::vector<UCHAR> hashObj(objSize);
    if (!BCRYPT_SUCCESS(::BCryptCreateHash(alg, &hash, hashObj.data(), objSize, nullptr, 0, 0))) {
        ::BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }

    std::vector<UCHAR> buf(1u << 20);
    DWORD read = 0;
    bool ok = true;
    while (!cancel.load(std::memory_order_acquire)) {
        if (!::ReadFile(file.h, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr)) {
            ok = false;
            break;
        }
        if (read == 0)
            break;
        if (!BCRYPT_SUCCESS(::BCryptHashData(hash, buf.data(), read, 0))) {
            ok = false;
            break;
        }
    }

    std::string hex;
    if (ok && !cancel.load(std::memory_order_acquire)) {
        UCHAR digest[32] {};
        if (BCRYPT_SUCCESS(::BCryptFinishHash(hash, digest, sizeof digest, 0))) {
            static constexpr char kHex[] = "0123456789abcdef";
            hex.reserve(64);
            for (UCHAR b : digest) {
                hex.push_back(kHex[b >> 4]);
                hex.push_back(kHex[b & 0x0Fu]);
            }
        }
    }
    ::BCryptDestroyHash(hash);
    ::BCryptCloseAlgorithmProvider(alg, 0);
    return hex;
}

std::string downloadErrorText(DWORD err, bool chinese)
{
    switch (err) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        return chinese ? "连不上模型下载服务器，请检查网络连接" : "Cannot reach model host; check your internet connection";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return chinese ? "HTTPS 证书校验失败（代理或安全软件拦截？）" : "HTTPS certificate error (proxy or security software?)";
    case ERROR_WINHTTP_TIMEOUT:
        return chinese ? "下载超时，请重试（支持断点续传）" : "Download timed out; retry to resume";
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return chinese ? "磁盘空间不足" : "Not enough disk space";
    default:
        return chinese ? ("下载中断（错误码 " + std::to_string(err) + "），可重试断点续传")
                       : ("Download interrupted (error " + std::to_string(err) + "); retry to resume");
    }
}

AsrResult downloadPinnedFile(const PinnedFile& spec, const std::filesystem::path& target,
    std::uint64_t progressOffset, std::uint64_t totalAllBytes,
    const std::atomic_bool& cancel,
    const std::function<void(const ModelDownloadProgress&)>& onProgress, bool chinese)
{
    AsrResult res;
    std::error_code ec;
    if (std::filesystem::exists(target, ec) && std::filesystem::file_size(target, ec) == spec.size) {
        if (onProgress)
            onProgress({progressOffset + spec.size, totalAllBytes, true});
        const std::string existing = sha256File(target, cancel);
        if (cancel.load(std::memory_order_acquire)) {
            res.canceled = true;
            return res;
        }
        if (existing == spec.sha256) {
            res.ok = true;
            return res;
        }
        std::filesystem::remove(target, ec);
    }

    std::filesystem::create_directories(target.parent_path(), ec);
    const std::filesystem::path part = target.wstring() + L".part";

    std::uint64_t existingBytes = 0;
    if (std::filesystem::exists(part, ec)) {
        existingBytes = std::filesystem::file_size(part, ec);
        if (existingBytes > spec.size) {
            std::filesystem::remove(part, ec);
            existingBytes = 0;
        }
    }

    ULARGE_INTEGER freeBytes {};
    if (::GetDiskFreeSpaceExW(target.parent_path().c_str(), &freeBytes, nullptr, nullptr)) {
        const std::uint64_t needed = spec.size > existingBytes ? (spec.size - existingBytes) : 0;
        if (freeBytes.QuadPart < needed + (64ull << 20)) {
            res.error = chinese ? "磁盘空间不足，请清理空间后重试" : "Not enough free disk space";
            return res;
        }
    }

    WinHttpGuard session(::WinHttpOpen(L"WinShun-Voice/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) {
        res.error = downloadErrorText(::GetLastError(), chinese);
        return res;
    }
    ::WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 30000);

    std::wstring currentUrl = winshun::wide(spec.url);
    std::uint64_t downloaded = existingBytes;
    for (int attempt = 0; attempt < 6 && downloaded < spec.size; ++attempt) {
        if (cancel.load(std::memory_order_acquire)) {
            res.canceled = true;
            return res;
        }

        URL_COMPONENTS parts {};
        parts.dwStructSize = sizeof parts;
        parts.dwHostNameLength = 1;
        parts.dwUrlPathLength = 1;
        parts.dwExtraInfoLength = 1;
        if (!::WinHttpCrackUrl(currentUrl.c_str(), 0, 0, &parts)) {
            res.error = chinese ? "模型下载地址无效" : "Invalid model download URL";
            return res;
        }
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (parts.dwExtraInfoLength > 0 && parts.lpszExtraInfo)
            path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

        WinHttpGuard conn(::WinHttpConnect(session.h, host.c_str(), parts.nPort, 0));
        if (!conn.h) {
            res.error = downloadErrorText(::GetLastError(), chinese);
            continue;
        }
        const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
        WinHttpGuard req(::WinHttpOpenRequest(conn.h, L"GET", path.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
        if (!req.h) {
            res.error = downloadErrorText(::GetLastError(), chinese);
            continue;
        }
        DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        ::WinHttpSetOption(req.h, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof redirPolicy);

        std::wstring rangeHeader;
        if (downloaded > 0)
            rangeHeader = L"Range: bytes=" + std::to_wstring(downloaded) + L"-\r\n";

        const BOOL sent = ::WinHttpSendRequest(req.h,
            rangeHeader.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : rangeHeader.c_str(),
            rangeHeader.empty() ? 0 : static_cast<DWORD>(rangeHeader.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        if (!sent || !::WinHttpReceiveResponse(req.h, nullptr)) {
            res.error = downloadErrorText(::GetLastError(), chinese);
            continue;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof statusCode;
        ::WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        if (statusCode == 301 || statusCode == 302 || statusCode == 303 || statusCode == 307 || statusCode == 308) {
            DWORD locLen = 0;
            ::WinHttpQueryHeaders(req.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                WINHTTP_NO_OUTPUT_BUFFER, &locLen, WINHTTP_NO_HEADER_INDEX);
            if (locLen > sizeof(wchar_t)) {
                std::wstring loc(locLen / sizeof(wchar_t), L'\0');
                if (::WinHttpQueryHeaders(req.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                        loc.data(), &locLen, WINHTTP_NO_HEADER_INDEX)) {
                    while (!loc.empty() && loc.back() == L'\0')
                        loc.pop_back();
                    if (!loc.empty()) {
                        currentUrl = std::move(loc);
                        continue;
                    }
                }
            }
        }

        if (statusCode == 200) {
            downloaded = 0;
        } else if (statusCode == 206) {
        } else if (statusCode == 416) {
            downloaded = 0;
            std::filesystem::remove(part, ec);
            continue;
        } else {
            res.error = chinese ? ("模型服务器返回 HTTP " + std::to_string(statusCode))
                                : ("Model server returned HTTP " + std::to_string(statusCode));
            continue;
        }

        HandleGuard file(::CreateFileW(part.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            downloaded > 0 ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file.h == INVALID_HANDLE_VALUE) {
            res.error = downloadErrorText(::GetLastError(), chinese);
            return res;
        }
        if (downloaded > 0) {
            LARGE_INTEGER pos {};
            pos.QuadPart = static_cast<LONGLONG>(downloaded);
            ::SetFilePointerEx(file.h, pos, nullptr, FILE_BEGIN);
            ::SetEndOfFile(file.h);
        }

        std::vector<char> chunk(256u << 10);
        ULONGLONG lastReport = 0;
        bool streamOk = true;
        while (!cancel.load(std::memory_order_acquire)) {
            DWORD avail = 0;
            if (!::WinHttpQueryDataAvailable(req.h, &avail)) {
                res.error = downloadErrorText(::GetLastError(), chinese);
                streamOk = false;
                break;
            }
            if (avail == 0)
                break;
            const DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(chunk.size()));
            DWORD got = 0;
            if (!::WinHttpReadData(req.h, chunk.data(), toRead, &got)) {
                res.error = downloadErrorText(::GetLastError(), chinese);
                streamOk = false;
                break;
            }
            if (got == 0)
                break;
            DWORD written = 0;
            if (!::WriteFile(file.h, chunk.data(), got, &written, nullptr) || written != got) {
                res.error = downloadErrorText(::GetLastError(), chinese);
                return res;
            }
            downloaded += written;
            const ULONGLONG now = ::GetTickCount64();
            if (onProgress && (now - lastReport >= 200 || downloaded >= spec.size)) {
                lastReport = now;
                onProgress({progressOffset + std::min(downloaded, spec.size), totalAllBytes, false});
            }
        }
        file.close();
        if (cancel.load(std::memory_order_acquire)) {
            res.canceled = true;
            return res;
        }
        if (streamOk && downloaded == spec.size)
            break;
        ::Sleep(800);
    }

    if (downloaded != spec.size) {
        if (res.error.empty()) {
            res.error = chinese ? "下载未完成，请点击重试（支持断点续传）"
                                : "Download incomplete; retry to resume";
        }
        return res;
    }

    if (onProgress)
        onProgress({progressOffset + spec.size, totalAllBytes, true});
    const std::string actualHash = sha256File(part, cancel);
    if (cancel.load(std::memory_order_acquire)) {
        res.canceled = true;
        return res;
    }
    if (actualHash != spec.sha256) {
        std::filesystem::remove(part, ec);
        res.error = chinese ? "模型文件 SHA-256 校验失败，已清理损坏文件，请重试"
                            : "Model SHA-256 verification failed; deleted corrupted file, please retry";
        return res;
    }
    if (!::MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        res.error = chinese ? ("模型文件移动失败（错误码 " + std::to_string(::GetLastError()) + "）")
                            : ("Could not move model into place (error " + std::to_string(::GetLastError()) + ")");
        return res;
    }
    res.ok = true;
    return res;
}

// Dynamically loaded sherpa-onnx C API (never linked statically so idle RAM
// stays ~6 MB until the user actually invokes local speech recognition).
struct SherpaApi {
    using CreateRecFn = const SherpaOnnxOfflineRecognizer* (*)(const SherpaOnnxOfflineRecognizerConfig*);
    using DestroyRecFn = void (*)(const SherpaOnnxOfflineRecognizer*);
    using CreateStreamFn = const SherpaOnnxOfflineStream* (*)(const SherpaOnnxOfflineRecognizer*);
    using DestroyStreamFn = void (*)(const SherpaOnnxOfflineStream*);
    using AcceptWaveFn = void (*)(const SherpaOnnxOfflineStream*, int32_t, const float*, int32_t);
    using DecodeFn = void (*)(const SherpaOnnxOfflineRecognizer*, const SherpaOnnxOfflineStream*);
    using GetResultFn = const SherpaOnnxOfflineRecognizerResult* (*)(const SherpaOnnxOfflineStream*);
    using DestroyResultFn = void (*)(const SherpaOnnxOfflineRecognizerResult*);

    HMODULE module = nullptr;
    CreateRecFn createRec = nullptr;
    DestroyRecFn destroyRec = nullptr;
    CreateStreamFn createStream = nullptr;
    DestroyStreamFn destroyStream = nullptr;
    AcceptWaveFn acceptWave = nullptr;
    DecodeFn decode = nullptr;
    GetResultFn getResult = nullptr;
    DestroyResultFn destroyResult = nullptr;

    bool loaded() const noexcept { return module && createRec && destroyRec && createStream && destroyStream && acceptWave && decode && getResult && destroyResult; }
};

std::mutex g_sherpaMutex;
SherpaApi g_sherpa;

bool ensureSherpaLoaded(const std::filesystem::path& dllPath, std::string& outError, bool chinese)
{
    const std::lock_guard lock(g_sherpaMutex);
    if (g_sherpa.loaded())
        return true;

    // Pre-load our own matched onnxruntime.dll sitting beside sherpa-onnx-c-api.dll
    // so Windows System32's older onnxruntime.dll (1.17.1) can never shadow it.
    const std::filesystem::path ortDll = dllPath.parent_path() / L"onnxruntime.dll";
    std::error_code ortEc;
    if (std::filesystem::exists(ortDll, ortEc))
        (void)::LoadLibraryExW(ortDll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);

    // LOAD_WITH_ALTERED_SEARCH_PATH ensures sherpa-onnx-c-api.dll loads its
    // own exact matched onnxruntime.dll sitting right beside it in sherpa\.
    HMODULE mod = ::LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) {
        const DWORD err = ::GetLastError();
        outError = chinese ? ("无法加载本地语音引擎 sherpa-onnx-c-api.dll（错误码 " + std::to_string(err) + "）")
                           : ("Failed to load sherpa-onnx-c-api.dll (error " + std::to_string(err) + ")");
        return false;
    }

    auto loadSym = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(::GetProcAddress(mod, name));
        return fn != nullptr;
    };
    SherpaApi api;
    api.module = mod;
    const bool ok = loadSym(api.createRec, "SherpaOnnxCreateOfflineRecognizer")
        && loadSym(api.destroyRec, "SherpaOnnxDestroyOfflineRecognizer")
        && loadSym(api.createStream, "SherpaOnnxCreateOfflineStream")
        && loadSym(api.destroyStream, "SherpaOnnxDestroyOfflineStream")
        && loadSym(api.acceptWave, "SherpaOnnxAcceptWaveformOffline")
        && loadSym(api.decode, "SherpaOnnxDecodeOfflineStream")
        && loadSym(api.getResult, "SherpaOnnxGetOfflineStreamResult")
        && loadSym(api.destroyResult, "SherpaOnnxDestroyOfflineRecognizerResult");
    if (!ok) {
        ::FreeLibrary(mod);
        outError = chinese ? "sherpa-onnx-c-api.dll 缺少必需接口，请重新安装插件"
                           : "sherpa-onnx-c-api.dll is missing required exports; reinstall the plugin";
        return false;
    }
    g_sherpa = api;
    return true;
}

void trimProcessMemory() noexcept
{
    ::HeapCompact(::GetProcessHeap(), 0);
    ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

} // namespace

LocalModelMeta localModelMeta(LocalModelId id) noexcept
{
    switch (id) {
    case LocalModelId::Qwen3Asr06BGpu:
        return {id, "qwen3-asr-0.6b-gpu", "qwen3-asr-0.6b-gpu",
            "Qwen3-ASR 0.6B GPU", "Qwen3-ASR 0.6B GPU", "972 MB", "Apache 2.0",
            sumBytes(filesForModel(id))};
    case LocalModelId::Qwen3Asr17BGpu:
        return {id, "qwen3-asr-1.7b-gpu", "qwen3-asr-1.7b-gpu",
            "Qwen3-ASR 1.7B GPU 旗舰", "Qwen3-ASR 1.7B GPU", "2.35 GB", "Apache 2.0",
            sumBytes(filesForModel(id))};
    case LocalModelId::Qwen3Asr06B:
        return {id, "qwen3-asr-0.6b", "qwen3-asr-0.6b",
            "Qwen3-ASR 0.6B (CPU)", "Qwen3-ASR 0.6B (CPU)", "987 MB", "Apache 2.0",
            sumBytes(filesForModel(id))};
    case LocalModelId::SenseVoiceSmall:
        return {id, "sensevoice-small", "sensevoice-small",
            "SenseVoice-Small", "SenseVoice-Small", "228 MB", "MIT / FunASR",
            sumBytes(filesForModel(id))};
    case LocalModelId::ParakeetTdt06B:
        return {id, "parakeet-tdt-0.6b", "parakeet-tdt-0.6b",
            "Parakeet TDT 0.6B", "Parakeet TDT 0.6B", "661 MB", "CC-BY-4.0",
            sumBytes(filesForModel(id))};
    case LocalModelId::WhisperTurbo:
        return {id, "whisper-turbo", "whisper-turbo",
            "Whisper Large-v3-Turbo", "Whisper Large-v3-Turbo", "1.03 GB", "MIT",
            sumBytes(filesForModel(id))};
    }
    return localModelMeta(LocalModelId::Qwen3Asr06B);
}

std::vector<LocalModelId> allLocalModels()
{
    return {LocalModelId::Qwen3Asr06BGpu, LocalModelId::Qwen3Asr17BGpu,
        LocalModelId::Qwen3Asr06B, LocalModelId::SenseVoiceSmall,
        LocalModelId::ParakeetTdt06B, LocalModelId::WhisperTurbo};
}

std::vector<std::string> parseSenseVoiceTokens(const std::string& content)
{
    std::vector<std::string> tokens;
    std::size_t pos = 0;
    while (pos < content.size()) {
        std::size_t nl = content.find('\n', pos);
        if (nl == std::string::npos)
            nl = content.size();
        std::string_view line(content.data() + pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty())
            continue;
        const std::size_t sp = line.rfind(' ');
        if (sp == std::string_view::npos)
            continue;
        std::size_t id = 0;
        const auto parsed = std::from_chars(line.data() + sp + 1, line.data() + line.size(), id);
        if (parsed.ec != std::errc() || id > 200000u)
            continue;
        if (id >= tokens.size())
            tokens.resize(id + 1);
        tokens[id] = std::string(line.substr(0, sp));
    }
    return tokens;
}

std::string decodeSenseVoiceCtc(const float* logits, std::size_t timeSteps, std::size_t vocabSize,
    const std::vector<std::string>& tokens)
{
    if (!logits || timeSteps == 0 || vocabSize == 0 || tokens.empty())
        return {};
    std::string raw;
    raw.reserve(timeSteps * 3u);
    std::size_t prevId = 0;
    for (std::size_t t = 0; t < timeSteps; ++t) {
        const float* row = logits + t * vocabSize;
        std::size_t bestId = 0;
        float bestVal = row[0];
        for (std::size_t v = 1; v < vocabSize; ++v) {
            if (row[v] > bestVal) {
                bestVal = row[v];
                bestId = v;
            }
        }
        if (bestId != 0 && bestId != prevId && bestId < tokens.size()) {
            const std::string& piece = tokens[bestId];
            if (piece != "<unk>" && piece != "<s>" && piece != "</s>")
                raw += piece;
        }
        prevId = bestId;
    }
    std::string text;
    text.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        if (i + 2 < raw.size()
            && static_cast<unsigned char>(raw[i]) == 0xE2u
            && static_cast<unsigned char>(raw[i + 1]) == 0x96u
            && static_cast<unsigned char>(raw[i + 2]) == 0x81u) {
            text.push_back(' ');
            i += 3;
        } else {
            text.push_back(raw[i]);
            ++i;
        }
    }
    return stripSenseVoiceTags(text);
}

class LocalAsr::Impl {
public:
    explicit Impl(LocalAsrPaths paths)
        : m_paths(std::move(paths))
        , m_gpuInfo(detectGpuHardware())
    {
    }

    ~Impl()
    {
        {
            const std::lock_guard lock(m_warmThreadMutex);
            if (m_warmThread.joinable())
                m_warmThread.join();
        }
        unload();
    }

    std::filesystem::path modelDir(LocalModelId id) const
    {
        return m_paths.dataDir / L"models" / winshun::wide(localModelMeta(id).folder);
    }

    std::filesystem::path findSherpaDll() const
    {
        std::error_code ec;
        const std::array<std::filesystem::path, 3> candidates {
            m_paths.pluginDir / L"sherpa" / L"sherpa-onnx-c-api.dll",
            m_paths.pluginDir / L"sherpa-onnx-c-api.dll",
            m_paths.appDir / L"sherpa" / L"sherpa-onnx-c-api.dll",
        };
        for (const auto& p : candidates) {
            if (!p.empty() && std::filesystem::is_regular_file(p, ec))
                return p;
        }
        return {};
    }

    bool hasDedicatedGpu() const { return m_gpuInfo.recommended; }
    std::string gpuName() const { return m_gpuInfo.name; }
    bool hasGpuRuntime() const { return !findLlamaServer(m_paths).empty(); }

    bool isModelReady(LocalModelId id) const
    {
        std::error_code ec;
        const auto dir = modelDir(id);
        const FileListView files = filesForModel(id);
        for (std::size_t i = 0; i < files.count; ++i) {
            const auto p = dir / files.data[i].relPath;
            if (!std::filesystem::is_regular_file(p, ec) || std::filesystem::file_size(p, ec) != files.data[i].size)
                return false;
        }
        if (isGpuLocalModel(id) && findLlamaServer(m_paths).empty())
            return false;
        return files.count > 0;
    }

    std::vector<LocalModelId> readyModels() const
    {
        std::vector<LocalModelId> out;
        for (LocalModelId id : allLocalModels()) {
            if (isModelReady(id))
                out.push_back(id);
        }
        return out;
    }

    bool isSessionLoaded() const
    {
        const std::lock_guard lock(m_mutex);
        return m_recognizer != nullptr || m_gpuAsr.isLoaded();
    }

    void unloadLocked()
    {
        const bool had = (m_recognizer != nullptr);
        if (m_recognizer && g_sherpa.destroyRec) {
            g_sherpa.destroyRec(m_recognizer);
            m_recognizer = nullptr;
        }
        m_loadedLang.clear();
        m_loadedHotwords.clear();
        m_lastUsedMs = 0;
        if (had)
            trimProcessMemory();
    }

    void unload()
    {
        m_gpuAsr.unload();
        const std::lock_guard lock(m_mutex);
        unloadLocked();
    }

    void unloadIfIdle(std::uint64_t nowMs, std::uint64_t idleMs)
    {
        m_gpuAsr.unloadIfIdle(nowMs, idleMs);
        const std::lock_guard lock(m_mutex);
        if (m_recognizer && m_lastUsedMs != 0 && nowMs >= m_lastUsedMs && (nowMs - m_lastUsedMs) >= idleMs)
            unloadLocked();
    }

    bool deleteModel(LocalModelId id)
    {
        if (isGpuLocalModel(id)) {
            m_gpuAsr.unload();
        } else {
            const std::lock_guard lock(m_mutex);
            if (m_recognizer && m_loadedModel == id)
                unloadLocked();
        }
        std::error_code ec;
        const auto dir = modelDir(id);
        const FileListView files = filesForModel(id);
        for (std::size_t i = 0; i < files.count; ++i) {
            const auto p = dir / files.data[i].relPath;
            std::filesystem::remove(p, ec);
            std::filesystem::remove(std::filesystem::path(p.wstring() + L".part"), ec);
        }
        std::filesystem::remove(dir / L"tokenizer", ec);
        std::filesystem::remove(dir, ec);
        return !isModelReady(id);
    }

    AsrResult downloadModel(LocalModelId id, const std::atomic_bool& cancel,
        const std::function<void(const ModelDownloadProgress&)>& onProgress, bool chinese)
    {
        const auto dir = modelDir(id);
        const FileListView files = filesForModel(id);
        const bool needRuntime = isGpuLocalModel(id) && findLlamaServer(m_paths).empty();
        const std::uint64_t total = sumBytes(files) + (needRuntime ? kLlamaVulkanZipSize : 0ull);
        std::uint64_t doneOffset = 0;

        if (needRuntime) {
            const std::filesystem::path zipPath = m_paths.dataDir / L"llama-b12359-vulkan.zip";
            AsrResult rtRes;
            for (const char* url : kLlamaVulkanZipUrls) {
                const PinnedFile zipSpec {L"llama.zip", url, kLlamaVulkanZipSize, kLlamaVulkanZipSha256};
                rtRes = downloadPinnedFile(zipSpec, zipPath, 0, total, cancel, onProgress, chinese);
                if (rtRes.ok || rtRes.canceled)
                    break;
            }
            if (!rtRes.ok)
                return rtRes;
            std::string extractErr;
            if (!extractLlamaZip(zipPath, m_paths.dataDir / L"llama", extractErr, chinese)) {
                AsrResult fail;
                fail.error = std::move(extractErr);
                return fail;
            }
            std::error_code ec;
            std::filesystem::remove(zipPath, ec);
            doneOffset += kLlamaVulkanZipSize;
        }

        for (std::size_t i = 0; i < files.count; ++i) {
            const AsrResult r = downloadPinnedFile(files.data[i], dir / files.data[i].relPath,
                doneOffset, total, cancel, onProgress, chinese);
            if (!r.ok)
                return r;
            doneOffset += files.data[i].size;
        }
        AsrResult ok;
        ok.ok = true;
        return ok;
    }

    bool warmUp(LocalModelId id, const std::string& language, const std::string& hotwordsCsv,
        bool chinese, std::string* outError)
    {
        if (!isModelReady(id))
            return false;
        if (isGpuLocalModel(id)) {
            {
                const std::lock_guard lock(m_mutex);
                if (m_recognizer)
                    unloadLocked();
            }
            const auto dir = modelDir(id);
            const FileListView files = filesForModel(id);
            const std::filesystem::path mmproj = dir / files.data[0].relPath;
            const std::filesystem::path model = dir / files.data[1].relPath;
            std::atomic_bool noCancel {false};
            std::string err;
            const bool ok = m_gpuAsr.warmUp(findLlamaServer(m_paths), model, mmproj, m_gpuInfo.hasVulkanGpu, noCancel, err, chinese);
            if (!ok && outError)
                *outError = std::move(err);
            return ok;
        }
        m_gpuAsr.unload();
        const std::lock_guard lock(m_mutex);
        std::string err;
        const bool ok = ensureLoadedLocked(id, language, hotwordsCsv, err, chinese);
        if (!ok && outError)
            *outError = std::move(err);
        return ok;
    }

    void warmUpAsync(LocalModelId id, const std::string& language, const std::string& hotwordsCsv, bool chinese)
    {
        if (!isModelReady(id) || m_warming.exchange(true, std::memory_order_acq_rel))
            return;
        const std::lock_guard lock(m_warmThreadMutex);
        if (m_warmThread.joinable())
            m_warmThread.join();
        m_warmThread = std::thread([this, id, language, hotwordsCsv, chinese] {
            try {
                warmUp(id, language, hotwordsCsv, chinese, nullptr);
            } catch (...) {
            }
            m_warming.store(false, std::memory_order_release);
        });
    }

    AsrResult transcribe(LocalModelId id, const std::vector<float>& pcm16k, const std::string& language,
        const std::string& hotwordsCsv, const std::atomic_bool& cancel, bool chinese)
    {
        AsrResult out;
        if (pcm16k.empty()) {
            out.ok = true;
            return out;
        }
        if (cancel.load(std::memory_order_acquire)) {
            out.canceled = true;
            return out;
        }

        if (isGpuLocalModel(id)) {
            {
                const std::lock_guard lock(m_mutex);
                if (m_recognizer)
                    unloadLocked();
            }
            if (!isModelReady(id)) {
                const auto meta = localModelMeta(id);
                out.error = chinese
                    ? (std::string("GPU 语音模型 ") + meta.nameZh + "（" + meta.sizeLabel + "）尚未下载")
                    : (std::string("GPU model ") + meta.nameEn + " (" + meta.sizeLabel + ") is not downloaded yet");
                return out;
            }
            const auto dir = modelDir(id);
            const FileListView files = filesForModel(id);
            const std::filesystem::path mmproj = dir / files.data[0].relPath;
            const std::filesystem::path model = dir / files.data[1].relPath;
            return m_gpuAsr.transcribe(findLlamaServer(m_paths), model, mmproj, m_gpuInfo.hasVulkanGpu,
                pcm16k, hotwordsCsv, cancel, chinese);
        }

        m_gpuAsr.unload();
        const std::lock_guard lock(m_mutex);
        if (!ensureLoadedLocked(id, language, hotwordsCsv, out.error, chinese))
            return out;

        const auto spans = splitAtSilenceValleys(pcm16k, 25u * kAsrSampleRate);
        std::string combined;
        for (const auto& [begin, end] : spans) {
            if (cancel.load(std::memory_order_acquire)) {
                out.canceled = true;
                return out;
            }
            if (end <= begin || (end - begin) < 400u)
                continue;

            const SherpaOnnxOfflineStream* stream = g_sherpa.createStream(m_recognizer);
            if (!stream) {
                out.error = chinese ? "创建离线语音识别流失败" : "Failed to create offline speech stream";
                return out;
            }
            g_sherpa.acceptWave(stream, kAsrSampleRate, pcm16k.data() + begin, static_cast<int32_t>(end - begin));
            g_sherpa.decode(m_recognizer, stream);
            const SherpaOnnxOfflineRecognizerResult* r = g_sherpa.getResult(stream);
            std::string piece;
            if (r && r->text)
                piece = stripSenseVoiceTags(r->text);
            if (r)
                g_sherpa.destroyResult(r);
            g_sherpa.destroyStream(stream);

            if (!piece.empty()) {
                if (!combined.empty())
                    combined.push_back(' ');
                combined += piece;
            }
        }

        m_lastUsedMs = ::GetTickCount64();
        out.ok = true;
        out.text = std::move(combined);
        return out;
    }

private:
    bool ensureLoadedLocked(LocalModelId id, const std::string& language, const std::string& hotwordsCsv,
        std::string& outError, bool chinese)
    {
        const std::string normLang = (language.empty() || language == "other") ? "auto" : language;
        const std::string normHot = (id == LocalModelId::Qwen3Asr06B) ? hotwordsCsv : std::string {};

        if (m_recognizer && m_loadedModel == id && m_loadedLang == normLang && m_loadedHotwords == normHot) {
            m_lastUsedMs = ::GetTickCount64();
            return true;
        }
        if (m_recognizer)
            unloadLocked();

        if (!isModelReady(id)) {
            const auto meta = localModelMeta(id);
            outError = chinese
                ? (std::string("本地语音模型 ") + meta.nameZh + "（" + meta.sizeLabel + "）尚未下载：请在设置卡片或搜 mic 一键下载")
                : (std::string("Local model ") + meta.nameEn + " (" + meta.sizeLabel + ") is not downloaded yet");
            return false;
        }

        const std::filesystem::path dll = findSherpaDll();
        if (dll.empty()) {
            outError = chinese ? "未找到本地语音引擎 sherpa-onnx-c-api.dll，请重新安装插件"
                               : "sherpa-onnx-c-api.dll not found; reinstall the plugin";
            return false;
        }
        if (!ensureSherpaLoaded(dll, outError, chinese))
            return false;

        const auto dir = modelDir(id);
        const auto utf8Path = [&](const wchar_t* rel) { return winshun::utf8((dir / rel).wstring()); };

        SherpaOnnxOfflineRecognizerConfig cfg {};
        cfg.feat_config.sample_rate = kAsrSampleRate;
        cfg.feat_config.feature_dim = kNumMelBins;
        const unsigned int cores = std::thread::hardware_concurrency();
        // 8 threads hits the P-core sweet spot on modern 8P+E CPUs without
        // E-core contention (measured faster than both 4 and 12/16 threads).
        cfg.model_config.num_threads = static_cast<int32_t>(std::clamp(cores / 2u, 2u, 8u));
        cfg.model_config.debug = 0;
        cfg.model_config.provider = "cpu";
        cfg.decoding_method = "greedy_search";

        // Keep path strings alive until SherpaOnnxCreateOfflineRecognizer returns.
        std::string p1, p2, p3, p4, langBuf;
        switch (id) {
        case LocalModelId::Qwen3Asr06BGpu:
        case LocalModelId::Qwen3Asr17BGpu:
            break;
        case LocalModelId::Qwen3Asr06B:
            p1 = utf8Path(L"conv_frontend.onnx");
            p2 = utf8Path(L"encoder.int8.onnx");
            p3 = utf8Path(L"decoder.int8.onnx");
            p4 = utf8Path(L"tokenizer");
            cfg.model_config.qwen3_asr.conv_frontend = p1.c_str();
            cfg.model_config.qwen3_asr.encoder = p2.c_str();
            cfg.model_config.qwen3_asr.decoder = p3.c_str();
            cfg.model_config.qwen3_asr.tokenizer = p4.c_str();
            cfg.model_config.qwen3_asr.max_total_len = 512;
            cfg.model_config.qwen3_asr.max_new_tokens = 256;
            cfg.model_config.qwen3_asr.temperature = 1e-6f;
            cfg.model_config.qwen3_asr.top_p = 0.8f;
            cfg.model_config.qwen3_asr.seed = 42;
            if (!normHot.empty())
                cfg.model_config.qwen3_asr.hotwords = normHot.c_str();
            break;

        case LocalModelId::SenseVoiceSmall:
            p1 = utf8Path(L"model_q8.onnx");
            p2 = utf8Path(L"tokens.txt");
            langBuf = (normLang == "ru") ? "auto" : normLang;
            cfg.model_config.sense_voice.model = p1.c_str();
            cfg.model_config.sense_voice.language = langBuf.c_str();
            cfg.model_config.sense_voice.use_itn = 1;
            cfg.model_config.tokens = p2.c_str();
            break;

        case LocalModelId::ParakeetTdt06B:
            p1 = utf8Path(L"encoder.int8.onnx");
            p2 = utf8Path(L"decoder.int8.onnx");
            p3 = utf8Path(L"joiner.int8.onnx");
            p4 = utf8Path(L"tokens.txt");
            cfg.model_config.transducer.encoder = p1.c_str();
            cfg.model_config.transducer.decoder = p2.c_str();
            cfg.model_config.transducer.joiner = p3.c_str();
            cfg.model_config.tokens = p4.c_str();
            cfg.model_config.model_type = "nemo_transducer";
            break;

        case LocalModelId::WhisperTurbo:
            p1 = utf8Path(L"turbo-encoder.int8.onnx");
            p2 = utf8Path(L"turbo-decoder.int8.onnx");
            p3 = utf8Path(L"turbo-tokens.txt");
            langBuf = (normLang == "auto") ? "" : (normLang == "yue" ? "zh" : normLang);
            cfg.model_config.whisper.encoder = p1.c_str();
            cfg.model_config.whisper.decoder = p2.c_str();
            cfg.model_config.whisper.language = langBuf.c_str();
            cfg.model_config.whisper.task = "transcribe";
            cfg.model_config.whisper.tail_paddings = -1;
            cfg.model_config.tokens = p3.c_str();
            break;
        }

        m_recognizer = g_sherpa.createRec(&cfg);
        if (!m_recognizer) {
            const auto meta = localModelMeta(id);
            outError = chinese
                ? (std::string("加载本地模型 ") + meta.nameZh + " 失败（文件可能损坏或内存不足）")
                : (std::string("Failed to initialize local model ") + meta.nameEn);
            return false;
        }
        m_loadedModel = id;
        m_loadedLang = normLang;
        m_loadedHotwords = normHot;
        m_lastUsedMs = ::GetTickCount64();
        return true;
    }

    LocalAsrPaths m_paths;
    GpuInfo m_gpuInfo;
    GpuAsr m_gpuAsr;
    mutable std::mutex m_mutex;
    const SherpaOnnxOfflineRecognizer* m_recognizer = nullptr;
    LocalModelId m_loadedModel = LocalModelId::Qwen3Asr06B;
    std::string m_loadedLang;
    std::string m_loadedHotwords;
    std::uint64_t m_lastUsedMs = 0;
    std::atomic<bool> m_warming {false};
    std::mutex m_warmThreadMutex;
    std::thread m_warmThread;
};

LocalAsr::LocalAsr(LocalAsrPaths paths)
    : m_impl(std::make_unique<Impl>(std::move(paths)))
{
}

LocalAsr::~LocalAsr() = default;

std::filesystem::path LocalAsr::modelDir(LocalModelId id) const { return m_impl->modelDir(id); }
std::filesystem::path LocalAsr::findSherpaDll() const { return m_impl->findSherpaDll(); }
bool LocalAsr::isModelReady(LocalModelId id) const { return m_impl->isModelReady(id); }
std::vector<LocalModelId> LocalAsr::readyModels() const { return m_impl->readyModels(); }
bool LocalAsr::isSessionLoaded() const { return m_impl->isSessionLoaded(); }
bool LocalAsr::hasDedicatedGpu() const { return m_impl->hasDedicatedGpu(); }
std::string LocalAsr::gpuName() const { return m_impl->gpuName(); }
bool LocalAsr::hasGpuRuntime() const { return m_impl->hasGpuRuntime(); }

AsrResult LocalAsr::downloadModel(LocalModelId id, const std::atomic_bool& cancel,
    const std::function<void(const ModelDownloadProgress&)>& onProgress, bool chinese)
{
    return m_impl->downloadModel(id, cancel, onProgress, chinese);
}

bool LocalAsr::deleteModel(LocalModelId id) { return m_impl->deleteModel(id); }
void LocalAsr::unload() { m_impl->unload(); }
void LocalAsr::unloadIfIdle(std::uint64_t nowMs, std::uint64_t idleMs) { m_impl->unloadIfIdle(nowMs, idleMs); }

bool LocalAsr::warmUp(LocalModelId id, const std::string& language, const std::string& hotwordsCsv,
    bool chinese, std::string* outError)
{
    return m_impl->warmUp(id, language, hotwordsCsv, chinese, outError);
}

void LocalAsr::warmUpAsync(LocalModelId id, const std::string& language, const std::string& hotwordsCsv, bool chinese)
{
    m_impl->warmUpAsync(id, language, hotwordsCsv, chinese);
}

AsrResult LocalAsr::transcribe(LocalModelId id, const std::vector<float>& pcm16k, const std::string& language,
    const std::string& hotwordsCsv, const std::atomic_bool& cancel, bool chinese)
{
    return m_impl->transcribe(id, pcm16k, language, hotwordsCsv, cancel, chinese);
}

} // namespace micfeedback
