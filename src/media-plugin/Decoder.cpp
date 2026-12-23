#include "Decoder.h"

#include "MediaFrameProtocol.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4244 4100 4127 4245 4324 4459)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <iomanip>
#include <sstream>
#include <vector>

namespace ws::mediadec {

namespace {

constexpr int kAudioSampleRate = 48000;
constexpr int kAudioChannels = 2;
constexpr std::size_t kAudioRingFrames = kAudioSampleRate * 2; // 2 seconds stereo float ring
constexpr std::size_t kAudioRingSamples = kAudioRingFrames * kAudioChannels;
constexpr std::size_t kMaxQueuedPackets = 160;

std::wstring exeDirectory()
{
    wchar_t buf[MAX_PATH * 4] {};
    const DWORD n = ::GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    std::wstring path(buf, n);
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

std::wstring utf8ToWide(const std::string& s)
{
    if (s.empty())
        return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string jsonEscape(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char hex[8];
                std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(c));
                out += hex;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string ffErrString(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] {};
    av_strerror(err, buf, sizeof(buf));
    return std::string(buf);
}

std::string formatDouble(double v)
{
    if (!std::isfinite(v))
        v = 0.0;
    std::ostringstream os;
    os << std::fixed << std::setprecision(4) << v;
    return os.str();
}

// Single-producer (decoder thread), single-consumer (WASAPI callback) float PCM ring buffer.
class AudioRing {
public:
    AudioRing()
        : m_data(kAudioRingSamples, 0.0f)
    {
    }

    void reset() noexcept
    {
        m_read.store(0, std::memory_order_release);
        m_write.store(0, std::memory_order_release);
    }

    std::size_t readableFrames() const noexcept
    {
        const std::size_t w = m_write.load(std::memory_order_acquire);
        const std::size_t r = m_read.load(std::memory_order_acquire);
        return (w - r) / kAudioChannels;
    }

    std::size_t writableFrames() const noexcept
    {
        return kAudioRingFrames - readableFrames();
    }

    std::size_t write(const float* samples, std::size_t frames) noexcept
    {
        const std::size_t avail = writableFrames();
        const std::size_t nFrames = std::min(frames, avail);
        const std::size_t nSamples = nFrames * kAudioChannels;
        if (nSamples == 0)
            return 0;
        const std::size_t w = m_write.load(std::memory_order_relaxed);
        const std::size_t off = w % kAudioRingSamples;
        const std::size_t first = std::min(nSamples, kAudioRingSamples - off);
        std::memcpy(m_data.data() + off, samples, first * sizeof(float));
        if (first < nSamples)
            std::memcpy(m_data.data(), samples + first, (nSamples - first) * sizeof(float));
        m_write.store(w + nSamples, std::memory_order_release);
        return nFrames;
    }

    std::size_t read(float* out, std::size_t frames, float gain) noexcept
    {
        const std::size_t avail = readableFrames();
        const std::size_t nFrames = std::min(frames, avail);
        const std::size_t nSamples = nFrames * kAudioChannels;
        if (nSamples > 0) {
            const std::size_t r = m_read.load(std::memory_order_relaxed);
            const std::size_t off = r % kAudioRingSamples;
            const std::size_t first = std::min(nSamples, kAudioRingSamples - off);
            if (gain == 0.0f) {
                std::memset(out, 0, nSamples * sizeof(float));
            } else {
                for (std::size_t i = 0; i < first; ++i)
                    out[i] = m_data[off + i] * gain;
                for (std::size_t i = first; i < nSamples; ++i)
                    out[i] = m_data[i - first] * gain;
            }
            m_read.store(r + nSamples, std::memory_order_release);
        }
        const std::size_t remSamples = (frames - nFrames) * kAudioChannels;
        if (remSamples > 0)
            std::memset(out + nSamples, 0, remSamples * sizeof(float));
        return nFrames;
    }

private:
    std::vector<float> m_data;
    std::atomic<std::size_t> m_read {0};
    std::atomic<std::size_t> m_write {0};
};

struct AudioOutput {
    AudioRing ring;
    ma_device device {};
    bool initialized = false;
    std::atomic<bool> playing {false};
    std::atomic<float>* volume = nullptr;
    std::atomic<bool>* muted = nullptr;
    std::atomic<std::uint64_t> playedFrames {0};

    static void dataCallback(ma_device* pDevice, void* pOutput, const void*, ma_uint32 frameCount)
    {
        auto* self = static_cast<AudioOutput*>(pDevice->pUserData);
        auto* out = static_cast<float*>(pOutput);
        if (!self || !self->playing.load(std::memory_order_acquire)) {
            std::memset(out, 0, static_cast<std::size_t>(frameCount) * kAudioChannels * sizeof(float));
            return;
        }
        const float gain = (self->muted && self->muted->load(std::memory_order_relaxed))
            ? 0.0f
            : (self->volume ? self->volume->load(std::memory_order_relaxed) : 1.0f);
        const std::size_t got = self->ring.read(out, frameCount, gain);
        self->playedFrames.fetch_add(got, std::memory_order_release);
    }

    bool start(std::atomic<float>* vol, std::atomic<bool>* mut)
    {
        volume = vol;
        muted = mut;
        ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = kAudioChannels;
        cfg.sampleRate = kAudioSampleRate;
        cfg.dataCallback = &AudioOutput::dataCallback;
        cfg.pUserData = this;
        if (ma_device_init(nullptr, &cfg, &device) != MA_SUCCESS)
            return false;
        initialized = true;
        if (ma_device_start(&device) != MA_SUCCESS) {
            ma_device_uninit(&device);
            initialized = false;
            return false;
        }
        return true;
    }

    void stop()
    {
        playing.store(false, std::memory_order_release);
        if (initialized) {
            ma_device_uninit(&device);
            initialized = false;
        }
    }

    ~AudioOutput() { stop(); }
};

struct SharedSurface {
    HANDLE mapping = nullptr;
    void* view = nullptr;

    bool open(const std::string& name)
    {
        if (name.empty())
            return false;
        const std::wstring wname = utf8ToWide(name);
        mapping = ::OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wname.c_str());
        if (!mapping)
            return false;
        view = ::MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, media::kFrameShmBytes);
        if (!view) {
            ::CloseHandle(mapping);
            mapping = nullptr;
            return false;
        }
        auto* hdr = static_cast<media::SharedFrameHeader*>(view);
        if (hdr->magic != media::kFrameShmMagic || hdr->version != media::kFrameShmVersion) {
            close();
            return false;
        }
        return true;
    }

    void close()
    {
        if (view) {
            ::UnmapViewOfFile(view);
            view = nullptr;
        }
        if (mapping) {
            ::CloseHandle(mapping);
            mapping = nullptr;
        }
    }

    ~SharedSurface() { close(); }
};

// Lightweight perceptual tone-mapping LUT for 10-bit HLG/PQ HDR frames converted
// to 8-bit BGRA so Sony HLG and HDR10 previews do not look dark or flat.
std::array<std::uint8_t, 256> buildHdrLut(AVColorTransferCharacteristic trc)
{
    std::array<std::uint8_t, 256> lut {};
    for (int i = 0; i < 256; ++i) {
        const double x = i / 255.0;
        double lin = x;
        if (trc == AVCOL_TRC_SMPTE2084) {
            // ST 2084 PQ EOTF -> normalized display light (reference white ~203 nits)
            constexpr double m1 = 2610.0 / 16384.0;
            constexpr double m2 = 2523.0 / 4096.0 * 128.0;
            constexpr double c1 = 3424.0 / 4096.0;
            constexpr double c2 = 2413.0 / 4096.0 * 32.0;
            constexpr double c3 = 2392.0 / 4096.0 * 32.0;
            const double xp = std::pow(std::max(0.0, x), 1.0 / m2);
            const double num = std::max(0.0, xp - c1);
            const double den = std::max(1e-9, c2 - c3 * xp);
            const double nits = std::pow(num / den, 1.0 / m1) * 10000.0;
            const double hdr = nits / 203.0;
            // Reinhard highlight compression
            lin = hdr / (1.0 + hdr * 0.65);
        } else if (trc == AVCOL_TRC_ARIB_STD_B67) {
            // HLG OETF^-1 -> gentle highlight roll-off to SDR
            constexpr double a = 0.17883277;
            constexpr double b = 0.28466892;
            constexpr double c = 0.55991073;
            double e = (x <= 0.5) ? (x * x / 3.0) : ((std::exp((x - c) / a) + b) / 12.0);
            e *= 2.2;
            lin = e / (1.0 + e * 0.55);
        }
        const double sdr = std::clamp(std::pow(std::clamp(lin, 0.0, 1.0), 1.0 / 2.2), 0.0, 1.0);
        lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::lround(sdr * 255.0));
    }
    return lut;
}

void applyLutBgra(std::uint8_t* data, int w, int h, int stride, const std::array<std::uint8_t, 256>& lut)
{
    for (int y = 0; y < h; ++y) {
        std::uint8_t* row = data + static_cast<std::size_t>(y) * stride;
        for (int x = 0; x < w; ++x) {
            row[0] = lut[row[0]];
            row[1] = lut[row[1]];
            row[2] = lut[row[2]];
            row += 4;
        }
    }
}

void rotateBgra(const std::uint8_t* src, int srcW, int srcH, int srcStride,
    std::uint8_t* dst, int dstW, int dstH, int dstStride, int degrees)
{
    const auto* s32 = reinterpret_cast<const std::uint32_t*>(src);
    const int sPitch = srcStride / 4;
    auto* d32 = reinterpret_cast<std::uint32_t*>(dst);
    const int dPitch = dstStride / 4;

    if (degrees == 90) {
        // 90 degrees clockwise: (x, y) -> (srcH - 1 - y, x)
        for (int y = 0; y < srcH; ++y)
            for (int x = 0; x < srcW; ++x)
                d32[x * dPitch + (srcH - 1 - y)] = s32[y * sPitch + x];
    } else if (degrees == 180) {
        for (int y = 0; y < srcH; ++y)
            for (int x = 0; x < srcW; ++x)
                d32[(srcH - 1 - y) * dPitch + (srcW - 1 - x)] = s32[y * sPitch + x];
    } else if (degrees == 270) {
        // 270 degrees clockwise (90 CCW): (x, y) -> (y, srcW - 1 - x)
        for (int y = 0; y < srcH; ++y)
            for (int x = 0; x < srcW; ++x)
                d32[(srcW - 1 - x) * dPitch + y] = s32[y * sPitch + x];
    } else {
        for (int y = 0; y < std::min(srcH, dstH); ++y)
            std::memcpy(dst + static_cast<std::size_t>(y) * dstStride,
                src + static_cast<std::size_t>(y) * srcStride, static_cast<std::size_t>(std::min(srcW, dstW)) * 4);
    }
}

int streamRotationDegrees(const AVStream* stream)
{
    if (!stream || !stream->codecpar)
        return 0;
    const AVPacketSideData* sd = av_packet_side_data_get(
        stream->codecpar->coded_side_data, stream->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * static_cast<std::size_t>(sizeof(int32_t)))
        return 0;
    const double rot = -av_display_rotation_get(reinterpret_cast<const int32_t*>(sd->data));
    if (!std::isfinite(rot))
        return 0;
    int deg = static_cast<int>(std::lround(rot)) % 360;
    if (deg < 0)
        deg += 360;
    if (deg >= 45 && deg < 135)
        return 90;
    if (deg >= 135 && deg < 225)
        return 180;
    if (deg >= 225 && deg < 315)
        return 270;
    return 0;
}

int swsColorspaceFor(const AVFrame* frame)
{
    switch (frame->colorspace) {
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
        return SWS_CS_BT2020;
    case AVCOL_SPC_BT709:
        return SWS_CS_ITU709;
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_BT470BG:
        return SWS_CS_ITU601;
    default:
        return (frame->width >= 1280 || frame->height >= 720) ? SWS_CS_ITU709 : SWS_CS_ITU601;
    }
}

double framePtsSeconds(const AVFrame* frame, AVRational tb, double fallback)
{
    const int64_t ts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
    if (ts == AV_NOPTS_VALUE)
        return fallback;
    return static_cast<double>(ts) * av_q2d(tb);
}

void clearPacketQueue(std::deque<AVPacket*>& q)
{
    while (!q.empty()) {
        AVPacket* p = q.front();
        q.pop_front();
        av_packet_free(&p);
    }
}

} // namespace

bool ffmpegRuntimePresent(std::wstring* missingName)
{
    static constexpr const wchar_t* kDlls[] {
        L"avformat-62.dll",
        L"avcodec-62.dll",
        L"avutil-60.dll",
        L"swscale-9.dll",
        L"swresample-6.dll",
    };
    const std::wstring dir = exeDirectory() + L"\\";
    for (const wchar_t* dll : kDlls) {
        const DWORD attr = ::GetFileAttributesW((dir + dll).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            if (missingName)
                *missingName = dll;
            return false;
        }
    }
    return true;
}

bool prepareFfmpegDllDirectory()
{
    return true;
}

Decoder::Decoder(EmitFn emit)
    : m_emit(std::move(emit))
{
    m_thread = std::thread([this] {
        try {
            run();
        } catch (const std::exception& e) {
            if (m_emit)
                m_emit(std::string(R"({"ev":"error","stage":"exception","code":-1,"detail":)") + jsonEscape(e.what()) + "}");
        } catch (...) {
            if (m_emit)
                m_emit(R"({"ev":"error","stage":"exception","code":-1,"detail":"unexpected exception"})");
        }
    });
}

Decoder::~Decoder()
{
    stop();
}

void Decoder::open(OpenParams params)
{
    {
        std::lock_guard lock(m_mutex);
        m_volume.store(static_cast<float>(std::clamp(params.volume, 0.0, 1.0)), std::memory_order_relaxed);
        m_muted.store(params.muted, std::memory_order_relaxed);
        m_targetWidth = std::clamp(params.targetWidth, 16, media::kFrameMaxWidth);
        m_targetHeight = std::clamp(params.targetHeight, 16, media::kFrameMaxHeight);
        m_wantPlaying = params.autoPlay;
        m_openParams = std::move(params);
        m_hasOpen = true;
    }
    m_cv.notify_one();
}

void Decoder::setPlaying(bool playing)
{
    {
        std::lock_guard lock(m_mutex);
        m_wantPlaying = playing;
        m_playCmdPending = true;
    }
    m_cv.notify_one();
}

void Decoder::seek(double seconds)
{
    {
        std::lock_guard lock(m_mutex);
        m_seekTarget = std::max(0.0, seconds);
        m_seekPending = true;
    }
    m_cv.notify_one();
}

void Decoder::setVolume(double volume)
{
    m_volume.store(static_cast<float>(std::clamp(volume, 0.0, 1.0)), std::memory_order_relaxed);
}

void Decoder::setMuted(bool muted)
{
    m_muted.store(muted, std::memory_order_relaxed);
}

void Decoder::setTargetSize(int width, int height)
{
    {
        std::lock_guard lock(m_mutex);
        const int w = std::clamp(width, 16, media::kFrameMaxWidth);
        const int h = std::clamp(height, 16, media::kFrameMaxHeight);
        if (w == m_targetWidth && h == m_targetHeight)
            return;
        m_targetWidth = w;
        m_targetHeight = h;
        m_sizePending = true;
    }
    m_cv.notify_one();
}

void Decoder::stop()
{
    {
        std::lock_guard lock(m_mutex);
        m_stopping = true;
    }
    m_cv.notify_one();
    if (m_thread.joinable())
        m_thread.join();
}

void Decoder::run()
{
    // Wait for the initial open command (or stop).
    OpenParams params;
    {
        std::unique_lock lock(m_mutex);
        m_cv.wait(lock, [this] { return m_stopping || m_hasOpen; });
        if (m_stopping)
            return;
        params = m_openParams;
    }

    auto emitError = [&](const char* stage, int code, const std::string& detail) {
        if (m_emit) {
            m_emit(std::string(R"({"ev":"error","stage":)") + jsonEscape(stage)
                + R"(,"code":)" + std::to_string(code)
                + R"(,"detail":)" + jsonEscape(detail) + "}");
        }
    };

    std::wstring missingDll;
    if (!ffmpegRuntimePresent(&missingDll) || !prepareFfmpegDllDirectory()) {
        emitError("runtime", -2, "FFmpeg runtime DLL missing");
        return;
    }

    av_log_set_level(AV_LOG_QUIET);

    AVFormatContext* fmt = nullptr;
    int err = avformat_open_input(&fmt, params.path.c_str(), nullptr, nullptr);
    if (err < 0 || !fmt) {
        emitError("open", err, ffErrString(err));
        return;
    }
    struct Cleanup {
        AVFormatContext** fmt;
        AVCodecContext** vCtx;
        AVCodecContext** aCtx;
        SwsContext** sws;
        SwrContext** swr;
        AVFrame** vFrame;
        AVFrame** lastVFrame;
        AVFrame** aFrame;
        std::deque<AVPacket*>* vQ;
        std::deque<AVPacket*>* aQ;
        ~Cleanup()
        {
            clearPacketQueue(*vQ);
            clearPacketQueue(*aQ);
            if (*vFrame) av_frame_free(vFrame);
            if (*lastVFrame) av_frame_free(lastVFrame);
            if (*aFrame) av_frame_free(aFrame);
            if (*sws) sws_freeContext(*sws);
            if (*swr) swr_free(swr);
            if (*vCtx) avcodec_free_context(vCtx);
            if (*aCtx) avcodec_free_context(aCtx);
            if (*fmt) avformat_close_input(fmt);
        }
    };

    AVCodecContext* vCtx = nullptr;
    AVCodecContext* aCtx = nullptr;
    SwsContext* sws = nullptr;
    SwrContext* swr = nullptr;
    AVFrame* vFrame = av_frame_alloc();
    AVFrame* lastVFrame = av_frame_alloc();
    AVFrame* aFrame = av_frame_alloc();
    std::deque<AVPacket*> vQueue;
    std::deque<AVPacket*> aQueue;
    Cleanup cleanup {&fmt, &vCtx, &aCtx, &sws, &swr, &vFrame, &lastVFrame, &aFrame, &vQueue, &aQueue};

    err = avformat_find_stream_info(fmt, nullptr);
    if (err < 0) {
        emitError("probe", err, ffErrString(err));
        return;
    }

    // Pick best real video stream (skip embedded album art pictures in MP3/FLAC/M4A).
    int vIndex = -1;
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        const AVStream* st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
            continue;
        if (st->disposition & AV_DISPOSITION_ATTACHED_PIC)
            continue;
        vIndex = static_cast<int>(i);
        break;
    }
    const int aIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, vIndex, nullptr, 0);

    if (vIndex < 0 && aIndex < 0) {
        emitError("streams", AVERROR_STREAM_NOT_FOUND, "No playable audio or video stream");
        return;
    }

    // Open video decoder (multi-threaded CPU decode: avoids D3D11VA 4:2:2 driver
    // failures/green frames, keeps idle VRAM at 0, works headless).
    int rotation = 0;
    int displayW = 0;
    int displayH = 0;
    std::string vCodecName;
    std::string pixFmtName;
    const unsigned hwThreads = std::max(2u, std::min(8u, std::thread::hardware_concurrency()));

    if (vIndex >= 0) {
        const AVStream* vst = fmt->streams[vIndex];
        const AVCodec* vCodec = avcodec_find_decoder(vst->codecpar->codec_id);
        if (!vCodec) {
            emitError("vcodec", AVERROR_DECODER_NOT_FOUND, "No video decoder");
            return;
        }
        vCodecName = vCodec->name ? vCodec->name : "";
        vCtx = avcodec_alloc_context3(vCodec);
        if (!vCtx || avcodec_parameters_to_context(vCtx, vst->codecpar) < 0) {
            emitError("vcodec", AVERROR(ENOMEM), "Failed to allocate video codec context");
            return;
        }
        vCtx->thread_count = static_cast<int>(hwThreads);
        vCtx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        err = avcodec_open2(vCtx, vCodec, nullptr);
        if (err < 0) {
            emitError("vcodec", err, ffErrString(err));
            return;
        }
        if (const char* pf = av_get_pix_fmt_name(vCtx->pix_fmt))
            pixFmtName = pf;
        rotation = streamRotationDegrees(vst);
        displayW = vCtx->width;
        displayH = vCtx->height;
        if (rotation == 90 || rotation == 270)
            std::swap(displayW, displayH);
    }

    // Open audio decoder + resampler to float32 48kHz stereo.
    std::string aCodecName;
    AudioOutput audio;
    bool hasAudio = false;
    bool audioDeviceReady = false;
    if (aIndex >= 0) {
        const AVStream* ast = fmt->streams[aIndex];
        const AVCodec* aCodec = avcodec_find_decoder(ast->codecpar->codec_id);
        if (aCodec) {
            aCodecName = aCodec->name ? aCodec->name : "";
            aCtx = avcodec_alloc_context3(aCodec);
            if (aCtx && avcodec_parameters_to_context(aCtx, ast->codecpar) >= 0
                && avcodec_open2(aCtx, aCodec, nullptr) >= 0) {
                AVChannelLayout inLayout {};
                if (aCtx->ch_layout.nb_channels > 0)
                    av_channel_layout_copy(&inLayout, &aCtx->ch_layout);
                else
                    av_channel_layout_default(&inLayout, 2);
                AVChannelLayout outLayout {};
                av_channel_layout_default(&outLayout, kAudioChannels);
                if (swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_FLT, kAudioSampleRate,
                        &inLayout, aCtx->sample_fmt, aCtx->sample_rate > 0 ? aCtx->sample_rate : kAudioSampleRate,
                        0, nullptr) >= 0
                    && swr_init(swr) >= 0) {
                    hasAudio = true;
                    audioDeviceReady = audio.start(&m_volume, &m_muted);
                }
                av_channel_layout_uninit(&inLayout);
                av_channel_layout_uninit(&outLayout);
            }
        }
        if (!hasAudio && vIndex < 0) {
            emitError("acodec", AVERROR_DECODER_NOT_FOUND, "Cannot initialize audio decoder");
            return;
        }
    }

    SharedSurface surface;
    if (vIndex >= 0 && !surface.open(params.shmName)) {
        emitError("shm", -3, "Cannot open shared frame memory");
        return;
    }

    double duration = 0.0;
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
        duration = static_cast<double>(fmt->duration) / static_cast<double>(AV_TIME_BASE);
    else if (vIndex >= 0 && fmt->streams[vIndex]->duration != AV_NOPTS_VALUE)
        duration = static_cast<double>(fmt->streams[vIndex]->duration) * av_q2d(fmt->streams[vIndex]->time_base);
    else if (aIndex >= 0 && fmt->streams[aIndex]->duration != AV_NOPTS_VALUE)
        duration = static_cast<double>(fmt->streams[aIndex]->duration) * av_q2d(fmt->streams[aIndex]->time_base);

    // Emit ready event so VideoView knows duration & native aspect ratio immediately.
    if (m_emit) {
        m_emit(std::string(R"({"ev":"ready","duration":)") + formatDouble(duration)
            + R"(,"width":)" + std::to_string(displayW)
            + R"(,"height":)" + std::to_string(displayH)
            + R"(,"hasVideo":)" + (vIndex >= 0 ? "true" : "false")
            + R"(,"hasAudio":)" + (hasAudio ? "true" : "false")
            + R"(,"vcodec":)" + jsonEscape(vCodecName)
            + R"(,"pixfmt":)" + jsonEscape(pixFmtName)
            + R"(,"acodec":)" + jsonEscape(aCodecName) + "}");
    }

    // Scaling & color conversion helper.
    int swsSrcW = 0, swsSrcH = 0, swsDstW = 0, swsDstH = 0;
    AVPixelFormat swsSrcFmt = AV_PIX_FMT_NONE;
    int swsCs = -1, swsRange = -1;
    std::vector<std::uint8_t> rotateScratch;
    bool hasLastFrame = false;
    int nextSlot = 0;
    std::array<std::uint8_t, 256> hdrLut {};
    AVColorTransferCharacteristic hdrLutTrc = AVCOL_TRC_UNSPECIFIED;

    auto uploadVideoFrame = [&](const AVFrame* frame, double pts) -> bool {
        if (!surface.view || !frame || frame->width <= 0 || frame->height <= 0)
            return false;
        int reqW = 0, reqH = 0;
        {
            std::lock_guard lock(m_mutex);
            reqW = m_targetWidth;
            reqH = m_targetHeight;
        }
        // Compute aspect-fit size in displayed orientation, capped to frame's own size and max shm size.
        const int srcDispW = (rotation == 90 || rotation == 270) ? frame->height : frame->width;
        const int srcDispH = (rotation == 90 || rotation == 270) ? frame->width : frame->height;
        double scale = std::min(static_cast<double>(reqW) / srcDispW, static_cast<double>(reqH) / srcDispH);
        if (!std::isfinite(scale) || scale <= 0.0)
            scale = 1.0;
        scale = std::min(scale, 1.0); // never upscale beyond native pixels
        int outDispW = std::clamp(static_cast<int>(std::lround(srcDispW * scale)), 2, media::kFrameMaxWidth);
        int outDispH = std::clamp(static_cast<int>(std::lround(srcDispH * scale)), 2, media::kFrameMaxHeight);
        // Unrotated scale target (before rotation).
        const int scaleW = (rotation == 90 || rotation == 270) ? outDispH : outDispW;
        const int scaleH = (rotation == 90 || rotation == 270) ? outDispW : outDispH;

        const int cs = swsColorspaceFor(frame);
        const int srcRange = (frame->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
        if (!sws || swsSrcW != frame->width || swsSrcH != frame->height || swsDstW != scaleW || swsDstH != scaleH
            || swsSrcFmt != static_cast<AVPixelFormat>(frame->format) || swsCs != cs || swsRange != srcRange) {
            if (sws)
                sws_freeContext(sws);
            sws = sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                scaleW, scaleH, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!sws)
                return false;
            const int* invTable = sws_getCoefficients(cs);
            const int* table = sws_getCoefficients(SWS_CS_ITU709);
            sws_setColorspaceDetails(sws, invTable, srcRange, table, 1, 0, 1 << 16, 1 << 16);
            swsSrcW = frame->width;
            swsSrcH = frame->height;
            swsDstW = scaleW;
            swsDstH = scaleH;
            swsSrcFmt = static_cast<AVPixelFormat>(frame->format);
            swsCs = cs;
            swsRange = srcRange;
        }

        auto* hdr = static_cast<media::SharedFrameHeader*>(surface.view);
        int slot = nextSlot;
        if (hdr->slotState[slot].load(std::memory_order_acquire) != 0)
            slot = 1 - slot;
        if (hdr->slotState[slot].load(std::memory_order_acquire) != 0)
            return false; // host still reading both slots: drop smoothly

        const int outStride = outDispW * 4;
        std::uint8_t* dst = media::frameSlotData(surface.view, slot);
        if (rotation == 0) {
            uint8_t* dstPlanes[4] {dst, nullptr, nullptr, nullptr};
            int dstLinesize[4] {outStride, 0, 0, 0};
            sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dstPlanes, dstLinesize);
        } else {
            const int tmpStride = scaleW * 4;
            rotateScratch.resize(static_cast<std::size_t>(tmpStride) * scaleH);
            uint8_t* tmpPlanes[4] {rotateScratch.data(), nullptr, nullptr, nullptr};
            int tmpLinesize[4] {tmpStride, 0, 0, 0};
            sws_scale(sws, frame->data, frame->linesize, 0, frame->height, tmpPlanes, tmpLinesize);
            rotateBgra(rotateScratch.data(), scaleW, scaleH, tmpStride, dst, outDispW, outDispH, outStride, rotation);
        }

        if (frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67) {
            if (hdrLutTrc != frame->color_trc) {
                hdrLut = buildHdrLut(frame->color_trc);
                hdrLutTrc = frame->color_trc;
            }
            applyLutBgra(dst, outDispW, outDispH, outStride, hdrLut);
        }

        hdr->width[slot] = static_cast<std::uint32_t>(outDispW);
        hdr->height[slot] = static_cast<std::uint32_t>(outDispH);
        hdr->stride[slot] = static_cast<std::uint32_t>(outStride);
        hdr->pts[slot] = pts;
        hdr->slotState[slot].store(1, std::memory_order_release);
        nextSlot = 1 - slot;

        if (m_emit)
            m_emit(std::string(R"({"ev":"frame","slot":)") + std::to_string(slot) + "}");
        return true;
    };

    // Demux + decode helpers.
    bool demuxEof = false;
    bool videoEof = (vIndex < 0);
    bool audioEof = !hasAudio;
    double lastVideoPts = 0.0;
    double lastAudioPts = 0.0;
    bool audioBaseSet = false;
    double audioBasePts = 0.0;
    std::vector<float> resampBuf;

    auto pumpDemux = [&]() {
        if (demuxEof)
            return;
        if ((vIndex >= 0 && vQueue.size() >= kMaxQueuedPackets)
            || (hasAudio && aQueue.size() >= kMaxQueuedPackets))
            return;
        AVPacket* pkt = av_packet_alloc();
        if (!pkt)
            return;
        const int r = av_read_frame(fmt, pkt);
        if (r < 0) {
            av_packet_free(&pkt);
            demuxEof = true;
            return;
        }
        if (pkt->stream_index == vIndex) {
            vQueue.push_back(pkt);
        } else if (hasAudio && pkt->stream_index == aIndex) {
            aQueue.push_back(pkt);
        } else {
            av_packet_free(&pkt);
        }
    };

    auto decodeOneVideoFrame = [&](AVFrame* outFrame, double& outPts) -> bool {
        if (vIndex < 0 || videoEof)
            return false;
        while (true) {
            const int r = avcodec_receive_frame(vCtx, outFrame);
            if (r == 0) {
                outPts = framePtsSeconds(outFrame, fmt->streams[vIndex]->time_base, lastVideoPts);
                lastVideoPts = outPts;
                return true;
            }
            if (r == AVERROR_EOF) {
                videoEof = true;
                return false;
            }
            if (r != AVERROR(EAGAIN)) {
                videoEof = true;
                return false;
            }
            while (vQueue.empty() && !demuxEof)
                pumpDemux();
            if (!vQueue.empty()) {
                AVPacket* pkt = vQueue.front();
                vQueue.pop_front();
                avcodec_send_packet(vCtx, pkt);
                av_packet_free(&pkt);
            } else {
                avcodec_send_packet(vCtx, nullptr); // flush
            }
        }
    };

    auto pumpAudio = [&]() {
        if (!hasAudio || audioEof)
            return;
        // Fill up to ~0.75s into the audio ring.
        while (audio.ring.readableFrames() < (kAudioRingFrames * 3) / 8) {
            const int r = avcodec_receive_frame(aCtx, aFrame);
            if (r == 0) {
                const double pts = framePtsSeconds(aFrame, fmt->streams[aIndex]->time_base, lastAudioPts);
                lastAudioPts = pts;
                if (!audioBaseSet) {
                    audioBasePts = pts;
                    audio.playedFrames.store(0, std::memory_order_release);
                    audioBaseSet = true;
                }
                const int64_t delay = swr_get_delay(swr, aCtx->sample_rate > 0 ? aCtx->sample_rate : kAudioSampleRate);
                const int outMax = static_cast<int>(av_rescale_rnd(
                    delay + aFrame->nb_samples, kAudioSampleRate,
                    aCtx->sample_rate > 0 ? aCtx->sample_rate : kAudioSampleRate, AV_ROUND_UP));
                resampBuf.resize(static_cast<std::size_t>(std::max(1, outMax)) * kAudioChannels);
                uint8_t* outPlanes[1] {reinterpret_cast<uint8_t*>(resampBuf.data())};
                const int converted = swr_convert(swr, outPlanes, outMax,
                    const_cast<const uint8_t**>(aFrame->extended_data), aFrame->nb_samples);
                if (converted > 0) {
                    if (audioDeviceReady) {
                        audio.ring.write(resampBuf.data(), static_cast<std::size_t>(converted));
                    } else {
                        // Headless fallback: drop samples, wall clock advances time.
                        break;
                    }
                }
                continue;
            }
            if (r == AVERROR_EOF) {
                audioEof = true;
                return;
            }
            if (r != AVERROR(EAGAIN)) {
                audioEof = true;
                return;
            }
            while (aQueue.empty() && !demuxEof) {
                pumpDemux();
                if (vQueue.size() >= kMaxQueuedPackets)
                    return; // let video drain first
            }
            if (!aQueue.empty()) {
                AVPacket* pkt = aQueue.front();
                aQueue.pop_front();
                avcodec_send_packet(aCtx, pkt);
                av_packet_free(&pkt);
            } else if (demuxEof) {
                avcodec_send_packet(aCtx, nullptr);
            } else {
                return;
            }
        }
    };

    // Playback clock (audio master when WASAPI is active, steady_clock otherwise).
    using Steady = std::chrono::steady_clock;
    bool playing = params.autoPlay;
    bool ended = false;
    double pausedPos = 0.0;
    double wallBasePts = 0.0;
    Steady::time_point wallAnchor = Steady::now();

    auto currentClock = [&]() -> double {
        if (!playing)
            return pausedPos;
        if (hasAudio && audioDeviceReady && audioBaseSet) {
            return audioBasePts + static_cast<double>(audio.playedFrames.load(std::memory_order_acquire)) / kAudioSampleRate;
        }
        const double elapsed = std::chrono::duration<double>(Steady::now() - wallAnchor).count();
        return wallBasePts + elapsed;
    };

    auto resetClock = [&](double pos) {
        pausedPos = pos;
        wallBasePts = pos;
        wallAnchor = Steady::now();
        audioBasePts = pos;
        audioBaseSet = false;
        audio.playedFrames.store(0, std::memory_order_release);
    };

    auto emitState = [&](double pos) {
        if (!m_emit)
            return;
        m_emit(std::string(R"({"ev":"state","playing":)") + (playing && !ended ? "true" : "false")
            + R"(,"ended":)" + (ended ? "true" : "false")
            + R"(,"pos":)" + formatDouble(std::max(0.0, pos)) + "}");
    };

    // Immediately decode and show the first frame so Spacebar feels instant.
    double pendingPts = 0.0;
    bool hasPendingFrame = false;
    if (vIndex >= 0) {
        if (decodeOneVideoFrame(vFrame, pendingPts)) {
            av_frame_unref(lastVFrame);
            av_frame_ref(lastVFrame, vFrame);
            hasLastFrame = true;
            uploadVideoFrame(vFrame, pendingPts);
            resetClock(pendingPts);
        }
    }
    if (hasAudio)
        pumpAudio();

    if (audioDeviceReady)
        audio.playing.store(playing, std::memory_order_release);
    emitState(currentClock());

    auto performSeek = [&](double target) {
        clearPacketQueue(vQueue);
        clearPacketQueue(aQueue);
        audio.ring.reset();
        demuxEof = false;
        videoEof = (vIndex < 0);
        audioEof = !hasAudio;
        ended = false;
        hasPendingFrame = false;

        const int64_t ts = static_cast<int64_t>(target * static_cast<double>(AV_TIME_BASE));
        av_seek_frame(fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
        if (vCtx)
            avcodec_flush_buffers(vCtx);
        if (aCtx)
            avcodec_flush_buffers(aCtx);
        resetClock(target);

        if (vIndex >= 0) {
            // Fast-forward from keyframe to target (capped so long GOP stays snappy).
            AVFrame* best = av_frame_alloc();
            double bestPts = target;
            bool gotAny = false;
            for (int step = 0; step < 180; ++step) {
                double pts = 0.0;
                if (!decodeOneVideoFrame(vFrame, pts))
                    break;
                av_frame_unref(best);
                av_frame_ref(best, vFrame);
                bestPts = pts;
                gotAny = true;
                if (pts + 0.02 >= target)
                    break;
            }
            if (gotAny) {
                av_frame_unref(lastVFrame);
                av_frame_ref(lastVFrame, best);
                hasLastFrame = true;
                uploadVideoFrame(best, bestPts);
                resetClock(bestPts);
            }
            av_frame_free(&best);
        }
        if (hasAudio)
            pumpAudio();
        if (audioDeviceReady)
            audio.playing.store(playing && !ended, std::memory_order_release);
        emitState(currentClock());
    };

    Steady::time_point lastStateEmit = Steady::now();

    while (true) {
        bool doSeek = false;
        double seekTo = 0.0;
        bool doPlayCmd = false;
        bool wantPlay = playing;
        bool doResize = false;
        {
            std::lock_guard lock(m_mutex);
            if (m_stopping)
                break;
            if (m_seekPending) {
                doSeek = true;
                seekTo = m_seekTarget;
                m_seekPending = false;
            }
            if (m_playCmdPending) {
                doPlayCmd = true;
                wantPlay = m_wantPlaying;
                m_playCmdPending = false;
            }
            if (m_sizePending) {
                doResize = true;
                m_sizePending = false;
            }
        }

        if (doSeek) {
            performSeek(seekTo);
            lastStateEmit = Steady::now();
            continue;
        }
        if (doPlayCmd) {
            if (wantPlay && ended) {
                playing = true;
                performSeek(0.0);
            } else if (wantPlay != playing) {
                if (wantPlay) {
                    wallBasePts = pausedPos;
                    wallAnchor = Steady::now();
                    playing = true;
                    if (audioDeviceReady)
                        audio.playing.store(true, std::memory_order_release);
                } else {
                    pausedPos = currentClock();
                    playing = false;
                    if (audioDeviceReady)
                        audio.playing.store(false, std::memory_order_release);
                }
                emitState(currentClock());
            }
            lastStateEmit = Steady::now();
            continue;
        }
        if (doResize && hasLastFrame && (!playing || ended)) {
            uploadVideoFrame(lastVFrame, lastVideoPts);
        }

        if (!playing || ended) {
            std::unique_lock lock(m_mutex);
            m_cv.wait_for(lock, std::chrono::milliseconds(50), [this] {
                return m_stopping || m_seekPending || m_playCmdPending || m_sizePending;
            });
            continue;
        }

        if (hasAudio)
            pumpAudio();

        if (vIndex >= 0 && !videoEof && !hasPendingFrame) {
            if (decodeOneVideoFrame(vFrame, pendingPts))
                hasPendingFrame = true;
        }

        const double nowSec = currentClock();
        if (hasPendingFrame) {
            const double diff = pendingPts - nowSec;
            if (diff <= 0.004) {
                // Always upload if close enough or if we have never shown this frame; drop only if > 0.18s behind.
                if (diff > -0.18) {
                    av_frame_unref(lastVFrame);
                    av_frame_ref(lastVFrame, vFrame);
                    hasLastFrame = true;
                    uploadVideoFrame(vFrame, pendingPts);
                }
                hasPendingFrame = false;
            } else {
                const int waitMs = std::clamp(static_cast<int>(diff * 1000.0), 2, 16);
                std::unique_lock lock(m_mutex);
                m_cv.wait_for(lock, std::chrono::milliseconds(waitMs), [this] {
                    return m_stopping || m_seekPending || m_playCmdPending || m_sizePending;
                });
            }
        } else if (videoEof && audioEof) {
            // Wait until buffered audio finishes playing.
            const bool audioDone = !audioDeviceReady || audio.ring.readableFrames() == 0;
            const bool wallDone = !hasAudio || audioDeviceReady || (duration <= 0.0 || nowSec >= duration - 0.02);
            if (audioDone && wallDone) {
                ended = true;
                playing = false;
                pausedPos = duration > 0.0 ? duration : nowSec;
                if (audioDeviceReady)
                    audio.playing.store(false, std::memory_order_release);
                emitState(pausedPos);
                lastStateEmit = Steady::now();
            } else {
                std::unique_lock lock(m_mutex);
                m_cv.wait_for(lock, std::chrono::milliseconds(15), [this] {
                    return m_stopping || m_seekPending || m_playCmdPending || m_sizePending;
                });
            }
        } else {
            // Audio-only playback: pace progress notifications gently.
            std::unique_lock lock(m_mutex);
            m_cv.wait_for(lock, std::chrono::milliseconds(20), [this] {
                return m_stopping || m_seekPending || m_playCmdPending || m_sizePending;
            });
        }

        const auto nowTp = Steady::now();
        if (nowTp - lastStateEmit >= std::chrono::milliseconds(100)) {
            emitState(currentClock());
            lastStateEmit = nowTp;
        }
    }

    audio.stop();
}

} // namespace ws::mediadec
