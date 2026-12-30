#pragma once

#include <QImage>
#include <QPointer>
#include <QPropertyNotifier>
#include <QQuickItem>
#include <QRectF>
#include <QSize>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <windows.h>
#include <wrl/client.h>

#include <functional>
#include <memory>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct IMFDXGIDeviceManager;
struct IMFMediaEngine;

namespace ws {

class MediaDecoderClient;
class VideoEngineNotify;

// A video or sound played for the preview (FilePreview's Video / Audio):
// Windows' Media Foundation engine is tried first (hardware decoding, nothing
// bundled in the setup). When Media Foundation cannot decode a file — such as
// Sony XAVC HS 10-bit 4:2:2 H.265 + LPCM MP4, HEVC without Windows' extension,
// MKV/MOV/ProRes, or non-standard WAV — VideoView seamlessly hands off to the
// optional winshun.media plugin helper (WinShunMediaDecode.exe, FFmpeg LGPL) in
// an isolated Job Object process. When the plugin is not installed, VideoView
// inspects the container header to explain why playback failed and offers a
// one-click jump to the plugin library.
//
// Plays as soon as it can. Hidden, its window hidden, or another source:
// the engine goes (and so the sound, and the file is let go); shown again,
// it starts over. The volume and muting are kept across windows and restarts
// when wired via setSoundPersistence().
class VideoView : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged FINAL) // a file's path
    Q_PROPERTY(bool audioOnly READ audioOnly WRITE setAudioOnly NOTIFY audioOnlyChanged FINAL)
    Q_PROPERTY(Status status READ status NOTIFY statusChanged FINAL)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged FINAL)
    Q_PROPERTY(bool ended READ ended NOTIFY playingChanged FINAL)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged FINAL) // a picture of it is up (else the poster)
    Q_PROPERTY(double duration READ duration NOTIFY durationChanged FINAL) // seconds; 0: not known
    Q_PROPERTY(double position READ position NOTIFY positionChanged FINAL) // seconds
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged FINAL) // 0 to 1
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged FINAL)
    Q_PROPERTY(QSizeF videoSize READ videoSize NOTIFY videoSizeChanged FINAL) // as shown (its pixel shape applied)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoRectChanged FINAL) // where the picture is, in the item
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY errorChanged FINAL)
    Q_PROPERTY(bool canInstallPlugin READ canInstallPlugin NOTIFY errorChanged FINAL)
    Q_PROPERTY(bool canExportDiagnostics READ canExportDiagnostics NOTIFY errorChanged FINAL)

public:
    enum Status { Empty, Loading, Ready, Failed };
    Q_ENUM(Status)

    explicit VideoView(QQuickItem* parent = nullptr);
    ~VideoView() override;

    QString source() const { return m_source; }
    void setSource(const QString& source);
    bool audioOnly() const { return m_audioOnly; }
    void setAudioOnly(bool audioOnly);
    Status status() const { return m_status; }
    bool playing() const { return m_playing; }
    bool ended() const { return m_ended; }
    bool hasFrame() const { return !m_frame.isNull(); }
    double duration() const { return m_duration; }
    double position() const { return m_position; }
    double volume() const;
    void setVolume(double volume);
    bool muted() const;
    void setMuted(bool muted);
    QSizeF videoSize() const { return m_videoSize; }
    QRectF videoRect() const;
    QString errorDetail() const { return m_errorDetail; }
    bool canInstallPlugin() const { return m_canInstallPlugin; }
    bool canExportDiagnostics() const { return m_canExportDiagnostics; }

    // Paused or at the end: play (from the start, at the end); playing: pause.
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void seek(double seconds);
    Q_INVOKABLE void openMediaPlugin();

    // Whether Windows' Media Foundation or the winshun.media fallback plugin can play media here.
    static bool mediaFoundationAvailable();
    static bool hasFallbackDecoder();
    static bool available();

    // Wired by App: returns the installed & enabled winshun.media helper exe path (or empty).
    static void setFallbackDecoder(std::function<QString()> program);
    // Wired by App: opens Settings -> Plugins -> Plugin Library at winshun.media.
    static void setPluginOpener(std::function<void()> openPlugin);
    // Remembered across restarts (WinShun.state.ini, GitHub #923): initial
    // volume in (0, 1] and muted flag, plus a callback run whenever either changes.
    static void setSoundPersistence(double volume, bool muted, std::function<void(double, bool)> keep);

signals:
    void sourceChanged();
    void audioOnlyChanged();
    void statusChanged();
    void playingChanged();
    void hasFrameChanged();
    void durationChanged();
    void positionChanged();
    void volumeChanged();
    void mutedChanged();
    void videoSizeChanged();
    void videoRectChanged();
    void errorChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;

private:
    friend class VideoEngineNotify;
    void onEngineEvent(quint64 generation, DWORD event);
    void updateActive();
    bool open();
    bool openMediaFoundation();
    void checkMissingAudio();
    void reportMissingAudio(const QString& stage, int code = 0, const QString& detail = {});
    bool openFallback(const QString& reasonStage, unsigned mfCode, unsigned long mfHr);
    void failPlayback(const QString& stage, unsigned code, unsigned long hr, const QString& rawDetail, bool triedFallback);
    void close();
    void closeMediaFoundation();
    void closeFallback();
    void tick();
    QSize frameSize() const; // the frame's in device pixels: as shown (videoRect)
    QSize desiredViewportPixels() const;
    bool transferFrame();
    void readState();
    void setStatus(Status status);
    void clearError();

    QString m_source;
    bool m_audioOnly = false;
    Status m_status = Empty;
    bool m_playing = false;
    bool m_ended = false;
    double m_duration = 0;
    double m_position = 0;
    QSizeF m_videoSize;
    QImage m_frame;
    bool m_frameNew = false;
    bool m_seeking = false;
    quint64 m_generation = 0;
    QPointer<QQuickWindow> m_window;
    QTimer m_tick;
    QPropertyNotifier m_volumeNotifier;
    QPropertyNotifier m_muteNotifier;

    QString m_errorDetail;
    QString m_audioCodec;
    enum class AudioCheck { Probe, Skip, TryPlugin };
    AudioCheck m_audioCheck = AudioCheck::Probe;
    bool m_canInstallPlugin = false;
    bool m_canExportDiagnostics = false;

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> m_manager;
    Microsoft::WRL::ComPtr<IMFMediaEngine> m_engine;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_target; // the frame, at the size shown
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_staging; // ...read back from here
    QSize m_targetSize;
    VideoEngineNotify* m_notify = nullptr;

    std::unique_ptr<MediaDecoderClient> m_fallback;
};

} // namespace ws
