#include "GpuAsr.h"

#include "CloudAsr.h"
#include "Fbank.h"
#include "TextPostProcess.h"
#include "winshun.h"

#include "miniz.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dxgi.h>
#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace micfeedback {

namespace {

struct WinHttpGuard {
    HINTERNET h = nullptr;
    explicit WinHttpGuard(HINTERNET handle) noexcept : h(handle) {}
    ~WinHttpGuard() noexcept
    {
        if (h)
            ::WinHttpCloseHandle(h);
    }
    WinHttpGuard(const WinHttpGuard&) = delete;
    WinHttpGuard& operator=(const WinHttpGuard&) = delete;
};

std::wstring quoteArg(const std::wstring& arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos)
        return arg;
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"')
            out.append(backslashes * 2 + 1, L'\\');
        else
            out.append(backslashes, L'\\');
        backslashes = 0;
        out += c;
    }
    out.append(backslashes * 2, L'\\');
    out += L'"';
    return out;
}

bool vulkanDriverPresent()
{
    HMODULE mod = ::LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod)
        return false;
    ::FreeLibrary(mod);
    return true;
}

int pickEphemeralLoopbackPort()
{
    WSADATA wsa {};
    const bool wsaOk = (::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int port = 0;
    if (s != INVALID_SOCKET) {
        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) == 0) {
            int len = sizeof addr;
            if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0)
                port = ntohs(addr.sin_port);
        }
        ::closesocket(s);
    }
    if (wsaOk)
        ::WSACleanup();
    return port > 1024 ? port : 39297;
}

bool probeHealth(int port)
{
    WinHttpGuard session(::WinHttpOpen(L"WinShun-Voice/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h)
        return false;
    ::WinHttpSetTimeouts(session.h, 300, 300, 400, 400);
    WinHttpGuard conn(::WinHttpConnect(session.h, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0));
    if (!conn.h)
        return false;
    WinHttpGuard req(::WinHttpOpenRequest(conn.h, L"GET", L"/health", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!req.h)
        return false;
    if (!::WinHttpSendRequest(req.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        return false;
    if (!::WinHttpReceiveResponse(req.h, nullptr))
        return false;
    DWORD status = 0;
    DWORD size = sizeof status;
    ::WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    return status == 200;
}

bool wantedLlamaEntry(std::string_view fileName)
{
    static constexpr const char* kExact[] = {
        "llama-server.exe",
        "llama-server-impl.dll",
        "llama-common.dll",
        "llama.dll",
        "mtmd.dll",
        "ggml.dll",
        "ggml-base.dll",
        "ggml-vulkan.dll",
        "libomp.dll",
        "LICENSE-LLVM-OpenMP",
    };
    for (const char* name : kExact) {
        if (fileName == name)
            return true;
    }
    return fileName.starts_with("ggml-cpu-") && fileName.ends_with(".dll");
}

} // namespace

GpuInfo detectGpuHardware()
{
    GpuInfo info;
    if (!vulkanDriverPresent())
        return info;

    HMODULE dxgi = ::LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxgi)
        return info;
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    const auto createFactory = reinterpret_cast<CreateFactoryFn>(::GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (createFactory) {
        IDXGIFactory1* factory = nullptr;
        if (SUCCEEDED(createFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
            IDXGIAdapter1* adapter = nullptr;
            for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
                if (!adapter)
                    continue;
                DXGI_ADAPTER_DESC1 desc {};
                if (SUCCEEDED(adapter->GetDesc1(&desc))) {
                    const bool isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || desc.VendorId == 0x1414u;
                    const std::uint64_t vramMB = static_cast<std::uint64_t>(desc.DedicatedVideoMemory) / (1024ull * 1024ull);
                    if (!isSoftware && vramMB >= 512 && vramMB >= info.vramMB) {
                        info.hasVulkanGpu = true;
                        info.vramMB = vramMB;
                        info.name = winshun::utf8(desc.Description);
                    }
                }
                adapter->Release();
                adapter = nullptr;
            }
            factory->Release();
        }
    }
    ::FreeLibrary(dxgi);
    info.recommended = info.hasVulkanGpu && info.vramMB >= 2500;
    return info;
}

std::filesystem::path findLlamaServer(const LocalAsrPaths& paths)
{
    std::error_code ec;
    std::vector<std::filesystem::path> candidates;
    if (!paths.dataDir.empty())
        candidates.push_back(paths.dataDir / L"llama" / L"llama-server.exe");
    if (!paths.pluginDir.empty()) {
        // Reuse WinShun's official Local models plugin runtime if installed (0 MB extra download!).
        candidates.push_back(paths.pluginDir.parent_path() / L"winshun.localmodel" / L"llama" / L"llama-server.exe");
        candidates.push_back(paths.pluginDir / L"llama" / L"llama-server.exe");
    }
    for (const auto& c : candidates) {
        if (!c.empty() && std::filesystem::exists(c, ec))
            return c;
    }
    return {};
}

bool extractLlamaZip(const std::filesystem::path& zipPath, const std::filesystem::path& destDir,
    std::string& outError, bool chinese)
{
    // Read zip into memory using Win32 CreateFileW so non-ASCII Chinese paths work reliably.
    HANDLE hFile = ::CreateFileW(zipPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        outError = chinese ? "无法打开已下载的 Vulkan 加速组件压缩包" : "Could not open downloaded Vulkan archive";
        return false;
    }
    LARGE_INTEGER fsize {};
    if (!::GetFileSizeEx(hFile, &fsize) || fsize.QuadPart <= 0 || fsize.QuadPart > (256ll << 20)) {
        ::CloseHandle(hFile);
        outError = chinese ? "Vulkan 加速组件压缩包大小异常" : "Invalid Vulkan archive size";
        return false;
    }
    std::vector<std::uint8_t> zipBytes(static_cast<std::size_t>(fsize.QuadPart));
    std::size_t off = 0;
    while (off < zipBytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(zipBytes.size() - off, 1u << 22));
        DWORD got = 0;
        if (!::ReadFile(hFile, zipBytes.data() + off, chunk, &got, nullptr) || got == 0) {
            ::CloseHandle(hFile);
            outError = chinese ? "读取 Vulkan 加速组件失败" : "Failed to read Vulkan archive";
            return false;
        }
        off += got;
    }
    ::CloseHandle(hFile);

    mz_zip_archive zip {};
    if (!mz_zip_reader_init_mem(&zip, zipBytes.data(), zipBytes.size(), 0)) {
        outError = chinese ? "解压 Vulkan 加速组件失败（压缩包损坏）" : "Corrupt Vulkan runtime zip archive";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(destDir, ec);
    bool extractedServer = false;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat st {};
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory)
            continue;
        std::string_view fullName(st.m_filename);
        const std::size_t slash = fullName.find_last_of("/\\");
        const std::string_view base = slash == std::string_view::npos ? fullName : fullName.substr(slash + 1);
        if (base.empty() || base.find("..") != std::string_view::npos || !wantedLlamaEntry(base))
            continue;

        std::size_t outSize = 0;
        void* mem = mz_zip_reader_extract_to_heap(&zip, i, &outSize, 0);
        if (!mem)
            continue;

        const std::filesystem::path target = destDir / winshun::wide(std::string(base));
        HANDLE out = ::CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out != INVALID_HANDLE_VALUE) {
            const auto* bytes = static_cast<const std::uint8_t*>(mem);
            std::size_t writtenTotal = 0;
            while (writtenTotal < outSize) {
                const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(outSize - writtenTotal, 1u << 22));
                DWORD w = 0;
                if (!::WriteFile(out, bytes + writtenTotal, chunk, &w, nullptr) || w == 0)
                    break;
                writtenTotal += w;
            }
            ::CloseHandle(out);
            if (writtenTotal == outSize && base == "llama-server.exe")
                extractedServer = true;
        }
        mz_free(mem);
    }

    mz_zip_reader_end(&zip);
    if (!extractedServer) {
        outError = chinese ? "Vulkan 加速组件解压不完整，请重试" : "Incomplete Vulkan runtime extraction";
        return false;
    }
    return true;
}

class GpuAsr::Impl {
public:
    ~Impl() { unload(); }

    bool isLoaded() const
    {
        const std::lock_guard lock(m_mutex);
        return isProcessAliveLocked();
    }

    void unload()
    {
        const std::lock_guard lock(m_mutex);
        stopLocked();
    }

    void unloadIfIdle(std::uint64_t nowMs, std::uint64_t idleMs)
    {
        const std::lock_guard lock(m_mutex);
        if (isProcessAliveLocked() && m_lastUsedMs != 0 && nowMs >= m_lastUsedMs && (nowMs - m_lastUsedMs) >= idleMs)
            stopLocked();
    }

    bool warmUp(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
        const std::filesystem::path& mmprojGguf, bool useGpu, const std::atomic_bool& cancel,
        std::string& outError, bool chinese)
    {
        const std::lock_guard lock(m_mutex);
        return ensureRunningLocked(llamaExe, modelGguf, mmprojGguf, useGpu, cancel, outError, chinese);
    }

    AsrResult transcribe(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
        const std::filesystem::path& mmprojGguf, bool useGpu, const std::vector<float>& pcm16k,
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

        const std::lock_guard lock(m_mutex);
        if (!ensureRunningLocked(llamaExe, modelGguf, mmprojGguf, useGpu, cancel, out.error, chinese)) {
            if (cancel.load(std::memory_order_acquire))
                out.canceled = true;
            return out;
        }

        const auto spans = splitAtSilenceValleys(pcm16k, 28u * kAsrSampleRate);
        std::string combined;
        for (const auto& [begin, end] : spans) {
            if (cancel.load(std::memory_order_acquire)) {
                out.canceled = true;
                return out;
            }
            if (end <= begin || (end - begin) < 400u)
                continue;
            const std::vector<float> slice(pcm16k.begin() + static_cast<std::ptrdiff_t>(begin),
                pcm16k.begin() + static_cast<std::ptrdiff_t>(end));
            const std::vector<std::uint8_t> wav = encodeWav16(slice, kAsrSampleRate);

            const AsrResult piece = postTranscriptionLocked(wav, hotwordsCsv, cancel, chinese);
            if (piece.canceled) {
                out.canceled = true;
                return out;
            }
            if (!piece.ok) {
                // If server died unexpectedly, clear handles so next utterance restarts cleanly.
                if (!isProcessAliveLocked())
                    stopLocked();
                return piece;
            }
            if (!piece.text.empty()) {
                if (!combined.empty())
                    combined.push_back(' ');
                combined += piece.text;
            }
        }

        m_lastUsedMs = ::GetTickCount64();
        out.ok = true;
        out.text = std::move(combined);
        return out;
    }

private:
    bool isProcessAliveLocked() const noexcept
    {
        return m_proc != nullptr && ::WaitForSingleObject(m_proc, 0) == WAIT_TIMEOUT;
    }

    void stopLocked() noexcept
    {
        if (m_proc) {
            ::TerminateProcess(m_proc, 0);
            ::WaitForSingleObject(m_proc, 1500);
            ::CloseHandle(m_proc);
            m_proc = nullptr;
        }
        if (m_job) {
            ::CloseHandle(m_job);
            m_job = nullptr;
        }
        m_port = 0;
        m_loadedModel.clear();
        m_loadedMmproj.clear();
        m_lastUsedMs = 0;
    }

    bool ensureRunningLocked(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
        const std::filesystem::path& mmprojGguf, bool useGpu, const std::atomic_bool& cancel,
        std::string& outError, bool chinese)
    {
        if (isProcessAliveLocked() && m_loadedModel == modelGguf && m_loadedMmproj == mmprojGguf && m_useGpu == useGpu) {
            m_lastUsedMs = ::GetTickCount64();
            return true;
        }
        stopLocked();

        std::error_code ec;
        if (llamaExe.empty() || !std::filesystem::exists(llamaExe, ec)) {
            outError = chinese ? "尚未安装 Vulkan GPU 加速组件，请在插件卡片或搜 mic 点击下载"
                               : "Vulkan GPU runtime not installed yet; download it from the plugin card";
            return false;
        }

        const int port = pickEphemeralLoopbackPort();
        const std::filesystem::path exeDir = llamaExe.parent_path();
        const std::filesystem::path gpuDir = exeDir / L"gpu";
        const std::filesystem::path workDir = (useGpu && std::filesystem::is_directory(gpuDir, ec)) ? gpuDir : exeDir;

        std::wstring cmd = quoteArg(llamaExe.wstring())
            + L" --model " + quoteArg(modelGguf.wstring())
            + L" --mmproj " + quoteArg(mmprojGguf.wstring())
            + L" --host 127.0.0.1 --port " + std::to_wstring(port)
            + L" --ctx-size 2048 --parallel 1 --cache-ram 0 --ctx-checkpoints 2"
            + L" --no-webui --offline --flash-attn on --reasoning-budget 0";
        if (useGpu)
            cmd += L" -ngl 99";
        else
            cmd += L" --device none";

        HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli {};
            jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof jeli);
        }

        STARTUPINFOW si {sizeof si};
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi {};
        const BOOL ok = ::CreateProcessW(llamaExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, workDir.c_str(), &si, &pi);
        if (!ok) {
            const DWORD err = ::GetLastError();
            if (job)
                ::CloseHandle(job);
            outError = chinese ? ("启动 GPU 语音加速引擎失败（错误码 " + std::to_string(err) + "）")
                               : ("Failed to launch GPU ASR engine (error " + std::to_string(err) + ")");
            return false;
        }
        if (job)
            ::AssignProcessToJobObject(job, pi.hProcess);
        ::ResumeThread(pi.hThread);
        ::CloseHandle(pi.hThread);

        m_proc = pi.hProcess;
        m_job = job;
        m_port = port;
        m_loadedModel = modelGguf;
        m_loadedMmproj = mmprojGguf;
        m_useGpu = useGpu;

        // Wait up to 25 s for GPU model loading (typically ~1.7 s on RTX 4060).
        const ULONGLONG deadline = ::GetTickCount64() + 25000ull;
        while (::GetTickCount64() < deadline) {
            if (cancel.load(std::memory_order_acquire)) {
                stopLocked();
                return false;
            }
            if (!isProcessAliveLocked()) {
                DWORD exitCode = 0;
                ::GetExitCodeProcess(m_proc, &exitCode);
                stopLocked();
                outError = chinese ? ("GPU 语音引擎启动后退出（可能显存不足，可在设置切回 CPU/SenseVoice）")
                                   : ("GPU ASR engine exited during startup (check VRAM or switch to CPU/SenseVoice)");
                return false;
            }
            if (probeHealth(m_port)) {
                m_lastUsedMs = ::GetTickCount64();
                return true;
            }
            ::Sleep(45);
        }

        stopLocked();
        outError = chinese ? "GPU 语音引擎加载超时，请重试" : "GPU ASR engine startup timed out";
        return false;
    }

    AsrResult postTranscriptionLocked(const std::vector<std::uint8_t>& wav, const std::string& hotwordsCsv,
        const std::atomic_bool& cancel, bool chinese)
    {
        AsrResult res;
        static constexpr const char* kBoundary = "----WinShunGpuAsrBoundary";
        std::string body;
        body.reserve(wav.size() + 512);
        body += "--";
        body += kBoundary;
        body += "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n"
                "Content-Type: audio/wav\r\n\r\n";
        body.append(reinterpret_cast<const char*>(wav.data()), wav.size());
        body += "\r\n";
        if (!hotwordsCsv.empty()) {
            body += "--";
            body += kBoundary;
            body += "\r\nContent-Disposition: form-data; name=\"prompt\"\r\n\r\n";
            body += hotwordsCsv;
            body += "\r\n";
        }
        body += "--";
        body += kBoundary;
        body += "--\r\n";

        WinHttpGuard session(::WinHttpOpen(L"WinShun-Voice/2.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.h) {
            res.error = chinese ? "本地 GPU 接口连接失败" : "Local GPU HTTP session failed";
            return res;
        }
        ::WinHttpSetTimeouts(session.h, 3000, 3000, 15000, 30000);
        WinHttpGuard conn(::WinHttpConnect(session.h, L"127.0.0.1", static_cast<INTERNET_PORT>(m_port), 0));
        if (!conn.h) {
            res.error = chinese ? "无法连接本机 GPU 语音引擎" : "Could not connect to local GPU ASR engine";
            return res;
        }
        WinHttpGuard req(::WinHttpOpenRequest(conn.h, L"POST", L"/v1/audio/transcriptions", nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
        if (!req.h) {
            res.error = chinese ? "创建 GPU 语音请求失败" : "Could not create GPU ASR request";
            return res;
        }

        const std::wstring header = L"Content-Type: multipart/form-data; boundary=----WinShunGpuAsrBoundary\r\n";
        const BOOL sent = ::WinHttpSendRequest(req.h, header.c_str(), static_cast<DWORD>(header.size()),
            body.data(), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
        if (!sent || !::WinHttpReceiveResponse(req.h, nullptr)) {
            res.error = chinese ? "GPU 语音识别请求失败，请重试" : "GPU ASR request failed";
            return res;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof statusCode;
        ::WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        std::string resp;
        for (;;) {
            if (cancel.load(std::memory_order_acquire)) {
                res.canceled = true;
                return res;
            }
            DWORD avail = 0;
            if (!::WinHttpQueryDataAvailable(req.h, &avail) || avail == 0)
                break;
            const std::size_t prev = resp.size();
            resp.resize(prev + avail);
            DWORD got = 0;
            if (!::WinHttpReadData(req.h, resp.data() + prev, avail, &got) || got == 0) {
                resp.resize(prev);
                break;
            }
            resp.resize(prev + got);
        }

        if (statusCode != 200) {
            res.error = chinese ? ("GPU 语音引擎返回错误 HTTP " + std::to_string(statusCode))
                                : ("GPU ASR engine returned HTTP " + std::to_string(statusCode));
            return res;
        }

        const auto parsed = winshun::Json::parse(resp);
        if (!parsed || !parsed->isObject()) {
            res.error = chinese ? "GPU 语音引擎返回格式异常" : "Invalid response from GPU ASR engine";
            return res;
        }
        res.text = stripSenseVoiceTags(stripReasoningBlocks((*parsed)["text"].toString()));
        res.ok = true;
        return res;
    }

    mutable std::mutex m_mutex;
    HANDLE m_proc = nullptr;
    HANDLE m_job = nullptr;
    int m_port = 0;
    bool m_useGpu = true;
    std::filesystem::path m_loadedModel;
    std::filesystem::path m_loadedMmproj;
    std::uint64_t m_lastUsedMs = 0;
};

GpuAsr::GpuAsr()
    : m_impl(std::make_unique<Impl>())
{
}

GpuAsr::~GpuAsr() = default;

bool GpuAsr::isLoaded() const { return m_impl->isLoaded(); }
void GpuAsr::unload() { m_impl->unload(); }
void GpuAsr::unloadIfIdle(std::uint64_t nowMs, std::uint64_t idleMs) { m_impl->unloadIfIdle(nowMs, idleMs); }

bool GpuAsr::warmUp(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
    const std::filesystem::path& mmprojGguf, bool useGpu, const std::atomic_bool& cancel,
    std::string& outError, bool chinese)
{
    return m_impl->warmUp(llamaExe, modelGguf, mmprojGguf, useGpu, cancel, outError, chinese);
}

AsrResult GpuAsr::transcribe(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
    const std::filesystem::path& mmprojGguf, bool useGpu, const std::vector<float>& pcm16k,
    const std::string& hotwordsCsv, const std::atomic_bool& cancel, bool chinese)
{
    return m_impl->transcribe(llamaExe, modelGguf, mmprojGguf, useGpu, pcm16k, hotwordsCsv, cancel, chinese);
}

} // namespace micfeedback
