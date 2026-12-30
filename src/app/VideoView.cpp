#include "VideoView.h"

#include "DiagnosticLog.h"
#include "MediaDecoderClient.h"
#include "MediaProbe.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonObject>
#include <QMetaObject>
#include <QMutex>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QThreadPool>

#include <d3d11_4.h>
#include <mfapi.h>
#include <mfmediaengine.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#undef GetCurrentTime // windows.h's old macro for GetTickCount; IMFMediaEngine has one of its own

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace ws {

namespace {

// A session can have several preview windows (Space, search, clipboard).
// Keep their bars and players in sync, including while a window is hidden.
QProperty<double> s_volume {1.0};
QProperty<bool> s_muted {false};
std::function<void(double, bool)> s_keepSound;

void persistSound()
{
    if (s_keepSound)
        s_keepSound(s_volume, s_muted);
}

std::function<QString()> s_fallbackDecoder;
std::function<void()> s_pluginOpener;

constexpr QSize kLargestFrame(3840, 2160);

// The picture's node: the frame's texture, replaced with each frame, its own.
class FrameNode final : public QSGSimpleTextureNode {
public:
    ~FrameNode() override { delete texture(); }
};

QString fallbackProgramPath()
{
    if (!s_fallbackDecoder)
        return {};
    const QString exe = s_fallbackDecoder();
    if (exe.isEmpty())
        return {};
    const QFileInfo info(exe);
    return (info.exists() && info.isFile()) ? exe : QString();
}

media::ProbeInfo safeProbeLocal(const QString& path)
{
    if (path.isEmpty() || path.startsWith(u"\\\\") || path.startsWith(u"//"))
        return {};
    return media::probeFile(path);
}

QString suffixOf(const QString& path)
{
    return QFileInfo(path).suffix().toLower();
}

} // namespace

// The engine's events (on a thread of Media Foundation's) to the view, on
// its own thread; none once the view lets go of it (detach), and none of an
// engine the view has replaced (the generation).
class VideoEngineNotify final : public IMFMediaEngineNotify {
public:
    VideoEngineNotify(VideoView* view, quint64 generation)
        : m_view(view)
        , m_generation(generation)
    {
    }

    void detach()
    {
        QMutexLocker lock(&m_mutex);
        m_view = nullptr;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override
    {
        if (!out)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify)) {
            *out = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_refs; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG left = --m_refs;
        if (left == 0)
            delete this;
        return left;
    }

    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR param1, DWORD) override
    {
        if (event == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE) {
            ::SetEvent(reinterpret_cast<HANDLE>(param1));
            return S_OK;
        }
        QMutexLocker lock(&m_mutex);
        if (VideoView* view = m_view) {
            const quint64 generation = m_generation;
            QMetaObject::invokeMethod(view, [view, generation, event] { view->onEngineEvent(generation, event); },
                Qt::QueuedConnection);
        }
        return S_OK;
    }

private:
    ~VideoEngineNotify() = default;

    std::atomic<ULONG> m_refs {1};
    QMutex m_mutex;
    VideoView* m_view;
    const quint64 m_generation;
};

VideoView::VideoView(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    m_tick.setTimerType(Qt::PreciseTimer);
    m_tick.setInterval(8); // a new frame looked for at about twice 60 a second
    connect(&m_tick, &QTimer::timeout, this, &VideoView::tick);
    m_volumeNotifier = s_volume.addNotifier([this] {
        if (m_engine)
            m_engine->SetVolume(volume());
        if (m_fallback)
            m_fallback->setVolume(volume());
        emit volumeChanged();
    });
    m_muteNotifier = s_muted.addNotifier([this] {
        if (m_engine)
            m_engine->SetMuted(muted());
        if (m_fallback)
            m_fallback->setMuted(muted());
        emit mutedChanged();
    });
}

VideoView::~VideoView()
{
    close();
}

bool VideoView::mediaFoundationAvailable()
{
    // Windows N editions have no Media Foundation without the Media Feature
    // Pack: mfplat.dll is loaded only when used (delay-loaded), so asked first.
    static const bool ok = [] {
        if (!::LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)
            || !::LoadLibraryExW(L"mfmediaengine.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
            return false;
        return SUCCEEDED(::MFStartup(MF_VERSION, MFSTARTUP_LITE));
    }();
    return ok;
}

bool VideoView::hasFallbackDecoder()
{
    return !fallbackProgramPath().isEmpty();
}

bool VideoView::available()
{
    return mediaFoundationAvailable() || hasFallbackDecoder();
}

void VideoView::setFallbackDecoder(std::function<QString()> program)
{
    s_fallbackDecoder = std::move(program);
}

void VideoView::setPluginOpener(std::function<void()> openPlugin)
{
    s_pluginOpener = std::move(openPlugin);
}

void VideoView::setSoundPersistence(double volume, bool muted, std::function<void(double, bool)> keep)
{
    s_keepSound = {};
    const double sanitized = std::isfinite(volume) && volume > 0.0 ? std::clamp(volume, 0.01, 1.0) : 1.0;
    s_volume = sanitized;
    s_muted = muted;
    s_keepSound = std::move(keep);
}

void VideoView::setSource(const QString& source)
{
    if (source == m_source)
        return;
    close();
    clearError();
    m_source = source;
    setStatus(Empty);
    emit sourceChanged();
    updateActive();
}

void VideoView::setAudioOnly(bool audioOnly)
{
    if (audioOnly == m_audioOnly)
        return;
    m_audioOnly = audioOnly;
    emit audioOnlyChanged();
}

double VideoView::volume() const
{
    return s_volume;
}

void VideoView::setVolume(double volume)
{
    // Zero is mute. Keep the last audible level for the speaker button.
    if (!std::isfinite(volume) || volume <= 0.0) {
        setMuted(true);
        return;
    }
    const double clamped = std::clamp(volume, 0.01, 1.0);
    if (std::abs(s_volume.value() - clamped) < 1e-6)
        return;
    s_volume = clamped;
    persistSound();
}

bool VideoView::muted() const
{
    return s_muted;
}

void VideoView::setMuted(bool muted)
{
    if (s_muted.value() == muted)
        return;
    s_muted = muted;
    persistSound();
}

QRectF VideoView::videoRect() const
{
    if (m_videoSize.isEmpty() || width() <= 0 || height() <= 0)
        return {};
    const qreal scale = std::min(width() / m_videoSize.width(), height() / m_videoSize.height());
    // On whole device pixels, so the frame (made at this size) is drawn texel for pixel.
    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const qreal w = std::round(m_videoSize.width() * scale * dpr) / dpr;
    const qreal h = std::round(m_videoSize.height() * scale * dpr) / dpr;
    return QRectF(std::round((width() - w) / 2 * dpr) / dpr, std::round((height() - h) / 2 * dpr) / dpr, w, h);
}

void VideoView::togglePlay()
{
    if (m_fallback) {
        if (m_ended) {
            m_fallback->setPlaying(true);
        } else {
            m_fallback->setPlaying(!m_playing);
        }
        return;
    }
    if (!m_engine) {
        updateActive();
        return;
    }
    if (m_engine->IsEnded()) {
        m_engine->SetCurrentTime(0);
        m_engine->Play();
    } else if (m_engine->IsPaused()) {
        m_engine->Play();
    } else {
        m_engine->Pause();
    }
    readState();
}

void VideoView::seek(double seconds)
{
    seconds = std::max(0.0, m_duration > 0 ? std::min(seconds, m_duration) : seconds);
    if (m_fallback) {
        m_fallback->seek(seconds);
        if (m_position != seconds) {
            m_position = seconds;
            emit positionChanged();
        }
        return;
    }
    if (!m_engine)
        return;
    m_seeking = true;
    m_engine->SetCurrentTime(seconds);
    if (m_position != seconds) {
        m_position = seconds;
        emit positionChanged();
    }
}

void VideoView::openMediaPlugin()
{
    if (s_pluginOpener)
        s_pluginOpener();
}

void VideoView::setStatus(Status status)
{
    if (status == m_status)
        return;
    m_status = status;
    emit statusChanged();
}

void VideoView::clearError()
{
    if (m_errorDetail.isEmpty() && !m_canInstallPlugin && !m_canExportDiagnostics)
        return;
    m_errorDetail.clear();
    m_canInstallPlugin = false;
    m_canExportDiagnostics = false;
    emit errorChanged();
}

void VideoView::updateActive()
{
    const bool wanted = !m_source.isEmpty() && isVisible() && window() && window()->isVisible();
    const bool active = m_engine || m_fallback;
    if (wanted && !active && m_status != Failed) {
        if (!open()) {
            close();
            if (m_status != Failed)
                failPlayback(u"open"_s, 0, 0, {}, false);
        }
    } else if (!wanted && active) {
        close();
        setStatus(Empty);
    }
}

bool VideoView::open()
{
    clearError();
    m_audioCodec.clear();
    m_audioCheck = AudioCheck::Probe;
    // If the media preview plugin is installed, route formats that Windows Media
    // Foundation either refuses or silently drops audio on (Sony XAVC HS 10-bit
    // 4:2:2 HEVC and LPCM-in-MP4, or MXF/FLV) straight to the plugin decoder.
    if (hasFallbackDecoder()) {
        const QString ext = suffixOf(m_source);
        const media::ProbeInfo probe = safeProbeLocal(m_source);
        m_audioCodec = probe.audioCodec;
        m_audioCheck = probe.mayHaveAudioTrack() ? AudioCheck::TryPlugin : AudioCheck::Skip;
        const bool preferPlugin = !mediaFoundationAvailable()
            || ext == u"mxf" || ext == u"flv"
            || probe.isLpcmInMp4()
            || (probe.isHevc() && probe.isHighBitOr422());
        if (preferPlugin) {
            if (openFallback(u"direct"_s, 0, 0))
                return true;
            if (!mediaFoundationAvailable())
                return false;
        }
    }

    if (mediaFoundationAvailable()) {
        if (openMediaFoundation())
            return true;
    }

    if (hasFallbackDecoder()) {
        if (openFallback(u"mf-init"_s, 0, 0))
            return true;
    }
    return false;
}

bool VideoView::openMediaFoundation()
{
    // A device of our own for the engine (decoding, and scaling the frames);
    // used from its threads and this one, so guarded.
    constexpr UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
        &m_device, nullptr, &m_context);
    if (FAILED(hr))
        hr = ::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &m_device,
            nullptr, &m_context);
    if (FAILED(hr)) {
        qWarning("WinShun: video preview: no Direct3D device (0x%08lx)", static_cast<unsigned long>(hr));
        return false;
    }
    ComPtr<ID3D11Multithread> guarded;
    if (SUCCEEDED(m_device.As(&guarded)))
        guarded->SetMultithreadProtected(TRUE);
    UINT token = 0;
    if (FAILED(hr = ::MFCreateDXGIDeviceManager(&token, &m_manager)) || FAILED(hr = m_manager->ResetDevice(m_device.Get(), token))) {
        qWarning("WinShun: video preview: no DXGI device manager (0x%08lx)", static_cast<unsigned long>(hr));
        return false;
    }
    ComPtr<IMFMediaEngineClassFactory> factory;
    if (FAILED(hr = ::CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
        qWarning("WinShun: video preview: no media engine (0x%08lx)", static_cast<unsigned long>(hr));
        return false;
    }
    ++m_generation;
    m_notify = new VideoEngineNotify(this, m_generation);
    ComPtr<IMFAttributes> attributes;
    if (FAILED(hr = ::MFCreateAttributes(&attributes, 3)) || FAILED(hr = attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, m_notify))
        || FAILED(hr = attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, m_manager.Get()))
        || FAILED(hr = attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM))
        || FAILED(hr = factory->CreateInstance(0, attributes.Get(), &m_engine))) {
        qWarning("WinShun: video preview: the media engine did not start (0x%08lx)", static_cast<unsigned long>(hr));
        return false;
    }
    m_engine->SetVolume(volume());
    m_engine->SetMuted(muted());
    m_engine->SetAutoPlay(TRUE);
    BSTR url = ::SysAllocString(reinterpret_cast<const wchar_t*>(m_source.utf16()));
    hr = m_engine->SetSource(url);
    ::SysFreeString(url);
    if (FAILED(hr)) {
        qWarning("WinShun: video preview: cannot open the file (0x%08lx)", static_cast<unsigned long>(hr));
        return false;
    }
    clearError(); // a failed direct plugin launch may have left an error
    setStatus(Loading);
    m_tick.start();
    return true;
}

void VideoView::checkMissingAudio()
{
    // Windows can say CANPLAY for the picture while silently skipping the
    // audio track. Only show a warning for a track we know is there.
    if (m_audioCheck == AudioCheck::TryPlugin) {
        openFallback(u"mf-no-audio"_s, 0, 0);
        return;
    }
    if (m_audioCheck == AudioCheck::Skip)
        return;

    // No plugin: inspect only missing audio, never slow down normal playback.
    QThreadPool::globalInstance()->start([self = QPointer(this), path = m_source, generation = m_generation] {
        QString codec;
        try {
            codec = safeProbeLocal(path).audioCodec;
        } catch (...) {
            qWarning("WinShun: video preview audio probe failed");
        }
        QMetaObject::invokeMethod(qApp, [self, generation, codec] {
            if (!self || generation != self->m_generation || !self->m_engine || self->m_engine->HasAudio())
                return;
            if (codec.isEmpty()) {
                diagnostics::record(u"video-preview-no-audio-track"_s, {{u"ext"_s, suffixOf(self->m_source)}});
                return;
            }
            self->m_audioCodec = codec;
            self->reportMissingAudio(u"mf-no-audio"_s);
        }, Qt::QueuedConnection);
    });
}

void VideoView::reportMissingAudio(const QString& stage, int code, const QString& detail)
{
    const QString ext = suffixOf(m_source);
    const bool tried = stage != u"mf-no-audio";
    qWarning("WinShun: video preview missing audio (stage=%s, ext=%s, codec=%s, code=%d)",
        qPrintable(stage), qPrintable(ext), qPrintable(m_audioCodec), code);
    diagnostics::record(u"video-preview-missing-audio"_s, {{u"stage"_s, stage}, {u"ext"_s, ext},
        {u"audio_codec"_s, m_audioCodec}, {u"code"_s, code}, {u"detail"_s, detail}, {u"tried_fallback"_s, tried}});
    if (m_audioCodec.isEmpty())
        return;
    m_errorDetail = tried
        ? tr("请重装「媒体预览增强」（%1）。若仍无声，请导出 WinShun-diagnostics.zip 发给开发者。").arg(stage)
        : tr("Windows 未识别 %1 音轨。请在「设置 › 插件」中安装或启用「媒体预览增强」。").arg(m_audioCodec.toUpper());
    emit errorChanged();
}

bool VideoView::openFallback(const QString& reasonStage, unsigned mfCode, unsigned long mfHr)
{
    const QString helperExe = fallbackProgramPath();
    const bool recoveringAudio = reasonStage == u"mf-no-audio";
    if (helperExe.isEmpty()) {
        if (recoveringAudio)
            reportMissingAudio(reasonStage);
        return false;
    }

    // Keep the working picture until the helper confirms both streams.
    if (!recoveringAudio) {
        closeMediaFoundation();
        ++m_generation;
    }
    closeFallback();
    const quint64 generation = m_generation;

    auto client = std::make_unique<MediaDecoderClient>();
    MediaDecoderClient::Callbacks cb;
    cb.onReady = [this, generation](const MediaDecoderClient::ReadyInfo& info) {
        QMetaObject::invokeMethod(this, [this, generation, info] {
            if (generation != m_generation || !m_fallback)
                return;
            if (m_engine) {
                if (!info.hasAudio || !info.hasVideo) {
                    closeFallback();
                    if (!m_audioCodec.isEmpty())
                        reportMissingAudio(u"fallback:streams"_s);
                    return;
                }
                closeMediaFoundation();
            }
            if (std::isfinite(info.duration) && info.duration > 0 && info.duration != m_duration) {
                m_duration = info.duration;
                emit durationChanged();
            }
            if (info.hasVideo && info.width > 0 && info.height > 0) {
                const QSizeF sz(info.width, info.height);
                if (sz != m_videoSize) {
                    m_videoSize = sz;
                    emit videoSizeChanged();
                    emit videoRectChanged();
                }
            }
            setStatus(Ready);
        }, Qt::QueuedConnection);
    };
    cb.onFrame = [this, generation](QImage frame, double) {
        QMetaObject::invokeMethod(this, [this, generation, frame = std::move(frame)]() mutable {
            if (generation != m_generation || !m_fallback)
                return;
            const bool first = m_frame.isNull();
            m_frame = std::move(frame);
            m_frameNew = true;
            update();
            if (first)
                emit hasFrameChanged();
        }, Qt::QueuedConnection);
    };
    cb.onState = [this, generation](bool playing, bool ended, double pos) {
        QMetaObject::invokeMethod(this, [this, generation, playing, ended, pos] {
            if (generation != m_generation || !m_fallback)
                return;
            if (playing != m_playing || ended != m_ended) {
                m_playing = playing;
                m_ended = ended;
                emit playingChanged();
            }
            if (std::isfinite(pos) && std::abs(pos - m_position) >= 0.02) {
                m_position = pos;
                emit positionChanged();
            }
        }, Qt::QueuedConnection);
    };
    cb.onError = [this, generation](const QString& stage, int code, const QString& detail) {
        QMetaObject::invokeMethod(this, [this, generation, stage, code, detail] {
            if (generation != m_generation || !m_fallback)
                return;
            closeFallback();
            if (m_engine) {
                reportMissingAudio(u"fallback:"_s + stage, code);
                return;
            }
            failPlayback(u"fallback:"_s + stage, static_cast<unsigned>(code), 0, detail, true);
        }, Qt::QueuedConnection);
    };

    QString launchErr;
    if (!client->start(helperExe, m_source, desiredViewportPixels(), volume(), muted(), std::move(cb), &launchErr)) {
        qWarning("WinShun: media fallback decoder failed to start (%s)", qPrintable(launchErr));
        if (recoveringAudio) {
            reportMissingAudio(u"fallback:launch"_s, 0, launchErr);
            return false;
        }
        failPlayback(u"fallback:launch"_s, 0, 0, launchErr, true);
        return false;
    }

    QJsonObject ev {
        {u"ext"_s, suffixOf(m_source)},
        {u"reason"_s, reasonStage},
        {u"audio_only"_s, m_audioOnly},
    };
    if (mfCode != 0)
        ev[u"mf_code"_s] = static_cast<int>(mfCode);
    if (mfHr != 0)
        ev[u"mf_hr"_s] = u"0x%1"_s.arg(mfHr, 8, 16, u'0');
    diagnostics::record(u"video-preview-fallback"_s, ev);

    m_fallback = std::move(client);
    if (!recoveringAudio)
        setStatus(Loading);
    return true;
}

void VideoView::failPlayback(const QString& stage, unsigned code, unsigned long hr, const QString& rawDetail, bool triedFallback)
{
    const media::ProbeInfo probe = safeProbeLocal(m_source);
    const QString ext = suffixOf(m_source);
    const QString summary = probe.codecSummary();
    const bool pluginPresent = hasFallbackDecoder();

    qWarning("WinShun: %s preview failed (stage=%s, ext=%s, code=%u, hr=0x%08lx, codec=%s, plugin=%d)",
        m_audioOnly ? "audio" : "video",
        qPrintable(stage), qPrintable(ext), code, hr, qPrintable(summary), pluginPresent ? 1 : 0);

    QJsonObject ev {
        {u"ext"_s, ext},
        {u"audio_only"_s, m_audioOnly},
        {u"stage"_s, stage},
        {u"code"_s, static_cast<qint64>(code)},
        {u"plugin_installed"_s, pluginPresent},
        {u"tried_fallback"_s, triedFallback},
    };
    if (hr != 0)
        ev[u"hr"_s] = u"0x%1"_s.arg(hr, 8, 16, u'0');
    if (!probe.container.isEmpty())
        ev[u"container"_s] = probe.container;
    if (!probe.brand.isEmpty())
        ev[u"brand"_s] = probe.brand;
    if (!probe.videoCodec.isEmpty())
        ev[u"video_codec"_s] = probe.videoCodec;
    if (probe.bitDepth > 0)
        ev[u"bit_depth"_s] = probe.bitDepth;
    if (probe.chromaFormat > 0)
        ev[u"chroma"_s] = probe.chromaLabel();
    if (!probe.audioCodec.isEmpty())
        ev[u"audio_codec"_s] = probe.audioCodec;
    if (!rawDetail.isEmpty())
        ev[u"detail"_s] = rawDetail;
    diagnostics::record(u"video-preview-failed"_s, ev);

    QString message;
    bool offerPlugin = false;
    bool offerDiag = false;

    if (!triedFallback && !pluginPresent && s_pluginOpener) {
        offerPlugin = true;
        if (!summary.isEmpty() && !m_audioOnly) {
            message = tr("系统解码器不支持这个视频（%1）。在「设置 › 插件 › 插件库」安装「媒体预览增强」插件即可预览。").arg(summary);
        } else if (!summary.isEmpty() && m_audioOnly) {
            message = tr("系统解码器不支持这个音频（%1）。在「设置 › 插件 › 插件库」安装「媒体预览增强」插件即可预览。").arg(summary);
        } else if (m_audioOnly) {
            message = tr("系统播不了这个音频：这台电脑缺少对应解码器，或文件已损坏。可安装「媒体预览增强」插件重试。");
        } else {
            message = tr("系统播不了这个视频：这台电脑缺少对应解码器（如 HEVC / 10-bit 4:2:2 / 相机原片），或文件已损坏。可安装「媒体预览增强」插件重试。");
        }
    } else if (triedFallback) {
        offerDiag = true;
        if (stage == u"fallback:runtime" || stage == u"fallback:launch") {
            message = tr("媒体预览增强插件没能启动（%1），请重新安装该插件；若仍失败，请到「设置 › 常规 › 诊断日志」导出 WinShun-diagnostics.zip 发给开发者。")
                .arg(stage);
        } else if (!summary.isEmpty()) {
            message = tr("播放不了这个文件（%1，阶段 %2）：文件可能已损坏或编码不受支持。异常问题请导出诊断日志发给开发者。")
                .arg(summary, stage);
        } else {
            message = m_audioOnly
                ? tr("播放不了这个音频（阶段 %1）：文件可能已损坏。异常问题请导出诊断日志发给开发者。").arg(stage)
                : tr("播放不了这个视频（阶段 %1）：文件可能已损坏。异常问题请导出诊断日志发给开发者。").arg(stage);
        }
    } else {
        offerDiag = (hr != 0);
        if (!summary.isEmpty()) {
            message = tr("系统解码器不支持这个文件（%1），或者文件已损坏。").arg(summary);
        } else {
            message = m_audioOnly
                ? tr("播放不了这个音频：这台电脑没有它的解码器，或者文件已损坏")
                : tr("播放不了这个视频：这台电脑没有它的解码器，或者文件已损坏");
        }
    }

    m_errorDetail = message;
    m_canInstallPlugin = offerPlugin;
    m_canExportDiagnostics = offerDiag;
    emit errorChanged();
    setStatus(Failed);
}

void VideoView::closeMediaFoundation()
{
    m_tick.stop();
    if (m_notify)
        m_notify->detach(); // no more events from this engine
    if (m_engine) {
        m_engine->Shutdown();
        m_engine.Reset();
    }
    if (m_notify) {
        m_notify->Release();
        m_notify = nullptr;
    }
    m_staging.Reset();
    m_target.Reset();
    m_targetSize = {};
    m_manager.Reset();
    m_context.Reset();
    m_device.Reset();
    m_seeking = false;
}

void VideoView::closeFallback()
{
    if (m_fallback) {
        m_fallback->stop();
        m_fallback.reset();
    }
}

void VideoView::close()
{
    ++m_generation;
    closeMediaFoundation();
    closeFallback();
    if (!m_frame.isNull()) {
        m_frame = {};
        update();
        emit hasFrameChanged();
    }
    if (m_playing || m_ended) {
        m_playing = m_ended = false;
        emit playingChanged();
    }
    if (m_position != 0) {
        m_position = 0;
        emit positionChanged();
    }
    if (m_duration != 0) {
        m_duration = 0;
        emit durationChanged();
    }
    if (!m_videoSize.isEmpty()) {
        m_videoSize = {};
        emit videoSizeChanged();
        emit videoRectChanged();
    }
}

void VideoView::onEngineEvent(quint64 generation, DWORD event)
{
    if (generation != m_generation || !m_engine)
        return;
    switch (event) {
    case MF_MEDIA_ENGINE_EVENT_ERROR: {
        ComPtr<IMFMediaError> error;
        m_engine->GetError(&error);
        const unsigned errCode = error ? static_cast<unsigned>(error->GetErrorCode()) : 0u;
        const unsigned long extHr = error ? static_cast<unsigned long>(error->GetExtendedErrorCode()) : 0ul;
        qWarning("WinShun: video preview: Windows cannot play it (media engine error %u, 0x%08lx)", errCode, extHr);
        closeMediaFoundation();
        if (hasFallbackDecoder() && openFallback(u"mf-error"_s, errCode, extHr))
            return;
        close();
        failPlayback(u"mf"_s, errCode, extHr, {}, false);
        return;
    }
    case MF_MEDIA_ENGINE_EVENT_CANPLAY:
        if (m_status == Loading) {
            setStatus(Ready);
            if (!m_audioOnly && m_engine && m_engine->HasVideo() && !m_engine->HasAudio())
                checkMissingAudio();
        }
        break;
    case MF_MEDIA_ENGINE_EVENT_SEEKED:
        m_seeking = false;
        break;
    default:
        break;
    }
    readState();
}

void VideoView::readState()
{
    if (!m_engine)
        return;
    double duration = m_engine->GetDuration();
    if (!std::isfinite(duration) || duration < 0)
        duration = 0;
    if (duration != m_duration) {
        m_duration = duration;
        emit durationChanged();
    }
    DWORD w = 0;
    DWORD h = 0;
    if (SUCCEEDED(m_engine->GetNativeVideoSize(&w, &h))) {
        const QSizeF size(w, h);
        if (size != m_videoSize) {
            m_videoSize = size;
            emit videoSizeChanged();
            emit videoRectChanged();
        }
    }
    const bool ended = m_engine->IsEnded() != FALSE;
    const bool playing = !ended && !m_engine->IsPaused();
    if (playing != m_playing || ended != m_ended) {
        m_playing = playing;
        m_ended = ended;
        emit playingChanged();
    }
    if (!m_seeking) {
        const double position = m_engine->GetCurrentTime();
        if (std::isfinite(position) && std::abs(position - m_position) > 0.001) {
            m_position = position;
            emit positionChanged();
        }
    }
}

void VideoView::tick()
{
    if (!m_engine)
        return;
    LONGLONG time = 0;
    const bool fresh = m_engine->OnVideoStreamTick(&time) == S_OK;
    // A new frame; or the same at another size (the window resized while paused).
    if (fresh || (!m_frame.isNull() && frameSize() != m_targetSize))
        transferFrame();
    if (m_playing) {
        const double position = m_engine->GetCurrentTime();
        if (!m_seeking && std::isfinite(position) && std::abs(position - m_position) >= 0.05) {
            m_position = position;
            emit positionChanged();
        }
    }
}

QSize VideoView::frameSize() const
{
    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const QSizeF shown = videoRect().size() * dpr;
    return QSize(qRound(shown.width()), qRound(shown.height())).boundedTo(kLargestFrame);
}

QSize VideoView::desiredViewportPixels() const
{
    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const int w = width() > 0 ? qRound(width() * dpr) : 960;
    const int h = height() > 0 ? qRound(height() * dpr) : 540;
    return QSize(std::clamp(w, 64, kLargestFrame.width()), std::clamp(h, 64, kLargestFrame.height()));
}

bool VideoView::transferFrame()
{
    const QSize size = frameSize();
    if (size.width() < 2 || size.height() < 2)
        return false;
    if (size != m_targetSize) {
        m_target.Reset();
        m_staging.Reset();
        D3D11_TEXTURE2D_DESC desc {};
        desc.Width = static_cast<UINT>(size.width());
        desc.Height = static_cast<UINT>(size.height());
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_target)))
            return false;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_staging))) {
            m_target.Reset();
            return false;
        }
        m_targetSize = size;
    }
    const RECT whole {0, 0, size.width(), size.height()};
    const MFARGB black {0, 0, 0, 255};
    if (FAILED(m_engine->TransferVideoFrame(m_target.Get(), nullptr, &whole, &black)))
        return false;
    m_context->CopyResource(m_staging.Get(), m_target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped {};
    if (FAILED(m_context->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    QImage frame(size, QImage::Format_RGB32);
    const auto* from = static_cast<const uchar*>(mapped.pData);
    for (int y = 0; y < size.height(); ++y)
        std::memcpy(frame.scanLine(y), from + static_cast<qsizetype>(y) * mapped.RowPitch, static_cast<size_t>(size.width()) * 4);
    m_context->Unmap(m_staging.Get(), 0);
    const bool first = m_frame.isNull();
    m_frame = std::move(frame);
    m_frameNew = true;
    update();
    if (first)
        emit hasFrameChanged();
    return true;
}

QSGNode* VideoView::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    auto* node = static_cast<FrameNode*>(old);
    if (m_frame.isNull()) {
        delete node;
        return nullptr;
    }
    if (!node) {
        node = new FrameNode;
        node->setFiltering(QSGTexture::Linear);
        m_frameNew = true;
    }
    if (m_frameNew) {
        QSGTexture* before = node->texture();
        node->setTexture(window()->createTextureFromImage(m_frame));
        delete before;
        m_frameNew = false;
    }
    node->setRect(videoRect());
    return node;
}

void VideoView::itemChange(ItemChange change, const ItemChangeData& value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        if (m_window)
            disconnect(m_window, nullptr, this, nullptr);
        m_window = value.window;
        if (m_window)
            connect(m_window, &QWindow::visibleChanged, this, &VideoView::updateActive);
        updateActive();
    } else if (change == ItemVisibleHasChanged) {
        updateActive();
    }
}

void VideoView::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    if (now.size() != before.size()) {
        emit videoRectChanged();
        if (m_fallback)
            m_fallback->setTargetSize(desiredViewportPixels());
        update();
    }
}

} // namespace ws

#include "moc_VideoView.cpp"
