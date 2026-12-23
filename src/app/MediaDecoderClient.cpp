#include "MediaDecoderClient.h"

#include "MediaFrameProtocol.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cstring>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

std::atomic<quint64> s_shmSerial {1};

std::string toJsonLine(const QJsonObject& obj)
{
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

void closeHandle(HANDLE& h) noexcept
{
    if (h && h != INVALID_HANDLE_VALUE)
        ::CloseHandle(h);
    h = nullptr;
}

} // namespace

MediaDecoderClient::MediaDecoderClient() = default;

MediaDecoderClient::~MediaDecoderClient()
{
    stop();
}

bool MediaDecoderClient::start(const QString& helperExe, const QString& mediaPath, QSize targetSize, double volume,
    bool muted, Callbacks callbacks, QString* launchError)
{
    stop();
    m_callbacks = std::move(callbacks);
    m_closing.store(false, std::memory_order_release);

    const QFileInfo exeInfo(helperExe);
    if (!exeInfo.exists() || !exeInfo.isFile()) {
        if (launchError)
            *launchError = u"decoder executable missing"_s;
        return false;
    }

    // Create double-buffered shared memory for decoded preview frames.
    const quint64 serial = s_shmSerial.fetch_add(1, std::memory_order_relaxed);
    const QString shmName = u"Local\\WinShun.Media.%1.%2"_s.arg(::GetCurrentProcessId()).arg(serial);
    const std::wstring wShm = shmName.toStdWString();
    const DWORD hi = static_cast<DWORD>((media::kFrameShmBytes >> 32) & 0xFFFFFFFFu);
    const DWORD lo = static_cast<DWORD>(media::kFrameShmBytes & 0xFFFFFFFFu);
    m_shmHandle = ::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, hi, lo, wShm.c_str());
    if (!m_shmHandle) {
        if (launchError)
            *launchError = u"CreateFileMappingW failed (%1)"_s.arg(::GetLastError());
        return false;
    }
    m_shmView = ::MapViewOfFile(m_shmHandle, FILE_MAP_ALL_ACCESS, 0, 0, media::kFrameShmBytes);
    if (!m_shmView) {
        if (launchError)
            *launchError = u"MapViewOfFile failed (%1)"_s.arg(::GetLastError());
        stop();
        return false;
    }
    auto* hdr = static_cast<media::SharedFrameHeader*>(m_shmView);
    std::memset(hdr, 0, sizeof(media::SharedFrameHeader));
    hdr->magic = media::kFrameShmMagic;
    hdr->version = media::kFrameShmVersion;
    hdr->slotState[0].store(0, std::memory_order_relaxed);
    hdr->slotState[1].store(0, std::memory_order_relaxed);

    // Anonymous pipes for stdin/stdout JSON control channel.
    SECURITY_ATTRIBUTES sa {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE stdinRead = nullptr;
    HANDLE stdoutWrite = nullptr;
    if (!::CreatePipe(&stdinRead, &m_stdinWrite, &sa, 0) || !::CreatePipe(&m_stdoutRead, &stdoutWrite, &sa, 0)) {
        if (launchError)
            *launchError = u"CreatePipe failed (%1)"_s.arg(::GetLastError());
        closeHandle(stdinRead);
        closeHandle(stdoutWrite);
        stop();
        return false;
    }
    ::SetHandleInformation(m_stdinWrite, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(m_stdoutRead, HANDLE_FLAG_INHERIT, 0);

    // Job object guarantees the worker dies immediately on close or host crash.
    m_job = ::CreateJobObjectW(nullptr, nullptr);
    if (m_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli {};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        ::SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    const std::wstring exeNative = QDir::toNativeSeparators(exeInfo.absoluteFilePath()).toStdWString();
    const std::wstring workDir = QDir::toNativeSeparators(exeInfo.absolutePath()).toStdWString();
    std::wstring cmdLine = L"\"" + exeNative + L"\" --decode";

    STARTUPINFOW si {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = stdinRead;
    si.hStdOutput = stdoutWrite;
    si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION pi {};
    DWORD prevErrMode = 0;
    const BOOL changedMode = ::SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX, &prevErrMode);
    const BOOL created = ::CreateProcessW(exeNative.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, workDir.c_str(), &si, &pi);
    if (changedMode)
        ::SetThreadErrorMode(prevErrMode, nullptr);
    closeHandle(stdinRead);
    closeHandle(stdoutWrite);
    if (!created) {
        if (launchError)
            *launchError = u"CreateProcessW failed (%1)"_s.arg(::GetLastError());
        stop();
        return false;
    }

    m_process = pi.hProcess;
    if (m_job)
        ::AssignProcessToJobObject(m_job, m_process);
    ::ResumeThread(pi.hThread);
    ::CloseHandle(pi.hThread);

    m_running.store(true, std::memory_order_release);
    m_reader = std::jthread([this] {
        try {
            readLoop();
        } catch (...) {
        }
    });

    const int reqW = std::clamp(targetSize.width() > 0 ? targetSize.width() : 960, 16, media::kFrameMaxWidth);
    const int reqH = std::clamp(targetSize.height() > 0 ? targetSize.height() : 540, 16, media::kFrameMaxHeight);
    sendLine(toJsonLine({
        {u"cmd"_s, u"open"_s},
        {u"path"_s, QDir::toNativeSeparators(mediaPath)},
        {u"shm"_s, shmName},
        {u"w"_s, reqW},
        {u"h"_s, reqH},
        {u"volume"_s, std::clamp(volume, 0.0, 1.0)},
        {u"muted"_s, muted},
        {u"autoPlay"_s, true},
    }));
    return true;
}

void MediaDecoderClient::stop()
{
    m_closing.store(true, std::memory_order_release);
    if (m_running.exchange(false, std::memory_order_acq_rel)) {
        sendLine(R"({"cmd":"quit"})");
    }
    {
        std::lock_guard lock(m_writeMutex);
        closeHandle(m_stdinWrite);
    }
    if (m_process) {
        if (::WaitForSingleObject(m_process, 80) != WAIT_OBJECT_0)
            ::TerminateProcess(m_process, 0);
    }
    closeHandle(m_job);
    closeHandle(m_process);
    if (m_stdoutRead)
        ::CancelIoEx(m_stdoutRead, nullptr);
    if (m_reader.joinable())
        m_reader.join();
    closeHandle(m_stdoutRead);
    if (m_shmView) {
        ::UnmapViewOfFile(m_shmView);
        m_shmView = nullptr;
    }
    closeHandle(m_shmHandle);
    m_callbacks = {};
}

void MediaDecoderClient::setPlaying(bool playing)
{
    if (!active())
        return;
    sendLine(playing ? R"({"cmd":"play"})" : R"({"cmd":"pause"})");
}

void MediaDecoderClient::seek(double seconds)
{
    if (!active())
        return;
    sendLine(toJsonLine({{u"cmd"_s, u"seek"_s}, {u"pos"_s, std::max(0.0, seconds)}}));
}

void MediaDecoderClient::setVolume(double volume)
{
    if (!active())
        return;
    sendLine(toJsonLine({{u"cmd"_s, u"volume"_s}, {u"value"_s, std::clamp(volume, 0.0, 1.0)}}));
}

void MediaDecoderClient::setMuted(bool muted)
{
    if (!active())
        return;
    sendLine(toJsonLine({{u"cmd"_s, u"mute"_s}, {u"value"_s, muted}}));
}

void MediaDecoderClient::setTargetSize(QSize size)
{
    if (!active() || size.width() < 16 || size.height() < 16)
        return;
    sendLine(toJsonLine({
        {u"cmd"_s, u"size"_s},
        {u"w"_s, std::clamp(size.width(), 16, media::kFrameMaxWidth)},
        {u"h"_s, std::clamp(size.height(), 16, media::kFrameMaxHeight)},
    }));
}

void MediaDecoderClient::sendLine(const std::string& jsonLine)
{
    std::lock_guard lock(m_writeMutex);
    if (!m_stdinWrite)
        return;
    std::string payload = jsonLine;
    payload.push_back('\n');
    DWORD written = 0;
    ::WriteFile(m_stdinWrite, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
}

void MediaDecoderClient::readLoop()
{
    std::string buffer;
    char chunk[4096];
    while (!m_closing.load(std::memory_order_acquire)) {
        DWORD got = 0;
        if (!::ReadFile(m_stdoutRead, chunk, sizeof(chunk), &got, nullptr) || got == 0)
            break;
        buffer.append(chunk, got);
        std::size_t nl = std::string::npos;
        while ((nl = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (!line.empty() && !m_closing.load(std::memory_order_acquire))
                handleEventLine(line);
        }
    }
    if (!m_closing.load(std::memory_order_acquire) && m_running.exchange(false, std::memory_order_acq_rel)) {
        if (m_callbacks.onError)
            m_callbacks.onError(u"exit"_s, -1, u"decoder process exited unexpectedly"_s);
    }
}

void MediaDecoderClient::handleEventLine(const std::string& line)
{
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromRawData(line.data(), static_cast<qsizetype>(line.size())));
    if (!doc.isObject())
        return;
    const QJsonObject o = doc.object();
    const QString ev = o.value(u"ev"_s).toString();
    if (ev == u"frame") {
        consumeFrameSlot(o.value(u"slot"_s).toInt(-1));
    } else if (ev == u"state") {
        if (m_callbacks.onState) {
            m_callbacks.onState(o.value(u"playing"_s).toBool(), o.value(u"ended"_s).toBool(), o.value(u"pos"_s).toDouble());
        }
    } else if (ev == u"ready") {
        if (m_callbacks.onReady) {
            ReadyInfo info;
            info.duration = o.value(u"duration"_s).toDouble();
            info.width = o.value(u"width"_s).toInt();
            info.height = o.value(u"height"_s).toInt();
            info.hasVideo = o.value(u"hasVideo"_s).toBool();
            info.hasAudio = o.value(u"hasAudio"_s).toBool();
            info.videoCodec = o.value(u"vcodec"_s).toString();
            info.pixelFormat = o.value(u"pixfmt"_s).toString();
            info.audioCodec = o.value(u"acodec"_s).toString();
            m_callbacks.onReady(info);
        }
    } else if (ev == u"error") {
        if (m_callbacks.onError) {
            m_callbacks.onError(o.value(u"stage"_s).toString(), o.value(u"code"_s).toInt(), o.value(u"detail"_s).toString());
        }
    }
}

void MediaDecoderClient::consumeFrameSlot(int slot)
{
    if (!m_shmView || (slot != 0 && slot != 1))
        return;
    auto* hdr = static_cast<media::SharedFrameHeader*>(m_shmView);
    if (hdr->slotState[slot].load(std::memory_order_acquire) != 1)
        return;
    const int w = static_cast<int>(hdr->width[slot]);
    const int h = static_cast<int>(hdr->height[slot]);
    const int stride = static_cast<int>(hdr->stride[slot]);
    const double pts = hdr->pts[slot];

    QImage frame;
    if (w >= 2 && h >= 2 && w <= media::kFrameMaxWidth && h <= media::kFrameMaxHeight
        && stride >= w * 4 && static_cast<std::size_t>(stride) * h <= media::kFrameSlotBytes) {
        frame = QImage(w, h, QImage::Format_RGB32);
        const std::uint8_t* src = media::frameSlotData(m_shmView, slot);
        for (int y = 0; y < h; ++y)
            std::memcpy(frame.scanLine(y), src + static_cast<std::size_t>(y) * stride, static_cast<std::size_t>(w) * 4);
    }
    hdr->slotState[slot].store(0, std::memory_order_release);

    if (!frame.isNull() && m_callbacks.onFrame)
        m_callbacks.onFrame(std::move(frame), pts);
}

} // namespace ws
