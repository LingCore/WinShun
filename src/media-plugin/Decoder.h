#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace ws::mediadec {

struct OpenParams {
    std::string path;      // UTF-8 file path
    std::string shmName;   // Windows file mapping name (empty for audio-only or probe)
    int targetWidth = 960;
    int targetHeight = 540;
    double volume = 1.0;
    bool muted = false;
    bool autoPlay = true;
};

// Standalone FFmpeg + miniaudio media player running inside WinShunMediaDecode.exe.
// Decodes video frames into a double-buffered shared memory surface (BGRA32) and
// plays audio via WASAPI (falling back to a silent wall clock when no audio device
// exists). All callbacks are invoked from the decoder's worker thread (serialized).
class Decoder {
public:
    using EmitFn = std::function<void(const std::string& jsonLine)>;

    explicit Decoder(EmitFn emit);
    ~Decoder();

    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    void open(OpenParams params);
    void setPlaying(bool playing);
    void seek(double seconds);
    void setVolume(double volume);
    void setMuted(bool muted);
    void setTargetSize(int width, int height);
    void stop();

private:
    void run();

    EmitFn m_emit;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;

    bool m_stopping = false;
    bool m_hasOpen = false;
    OpenParams m_openParams;

    bool m_wantPlaying = true;
    bool m_playCmdPending = false;
    bool m_seekPending = false;
    double m_seekTarget = 0.0;
    bool m_sizePending = false;
    int m_targetWidth = 960;
    int m_targetHeight = 540;

    std::atomic<float> m_volume {1.0f};
    std::atomic<bool> m_muted {false};
};

// Returns true if all 5 LGPL FFmpeg runtime DLLs are present beside the exe (under ffmpeg\).
bool ffmpegRuntimePresent(std::wstring* missingName = nullptr);

// Adds <exeDir>\ffmpeg to the DLL search path before delay-loaded FFmpeg symbols are used.
bool prepareFfmpegDllDirectory();

} // namespace ws::mediadec
