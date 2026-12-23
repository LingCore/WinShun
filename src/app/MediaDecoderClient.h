#pragma once

#include <QImage>
#include <QSize>
#include <QString>

#include <windows.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace ws {

// Host side of WinShunMediaDecode.exe (the winshun.media plugin helper).
// Spawns the decoder inside a Job Object with KILL_ON_JOB_CLOSE so closing the
// preview or crashing guarantees immediate process exit and full RAM release.
// Communicates via UTF-8 JSON lines over anonymous pipes plus a 2-slot BGRA32
// shared memory surface (MediaFrameProtocol.h).
class MediaDecoderClient {
public:
    struct ReadyInfo {
        double duration = 0;
        int width = 0;
        int height = 0;
        bool hasVideo = false;
        bool hasAudio = false;
        QString videoCodec;
        QString pixelFormat;
        QString audioCodec;
    };

    struct Callbacks {
        std::function<void(const ReadyInfo&)> onReady;
        std::function<void(QImage, double pts)> onFrame;
        std::function<void(bool playing, bool ended, double pos)> onState;
        std::function<void(const QString& stage, int code, const QString& detail)> onError;
    };

    MediaDecoderClient();
    ~MediaDecoderClient();

    MediaDecoderClient(const MediaDecoderClient&) = delete;
    MediaDecoderClient& operator=(const MediaDecoderClient&) = delete;

    bool start(const QString& helperExe, const QString& mediaPath, QSize targetSize, double volume, bool muted,
        Callbacks callbacks, QString* launchError = nullptr);
    void stop();

    bool active() const { return m_running.load(std::memory_order_acquire); }

    void setPlaying(bool playing);
    void seek(double seconds);
    void setVolume(double volume);
    void setMuted(bool muted);
    void setTargetSize(QSize size);

private:
    void sendLine(const std::string& jsonLine);
    void readLoop();
    void handleEventLine(const std::string& line);
    void consumeFrameSlot(int slot);

    Callbacks m_callbacks;
    std::mutex m_writeMutex;
    std::atomic<bool> m_running {false};
    std::atomic<bool> m_closing {false};

    HANDLE m_job = nullptr;
    HANDLE m_process = nullptr;
    HANDLE m_stdinWrite = nullptr;
    HANDLE m_stdoutRead = nullptr;
    HANDLE m_shmHandle = nullptr;
    void* m_shmView = nullptr;

    std::jthread m_reader;
};

} // namespace ws
