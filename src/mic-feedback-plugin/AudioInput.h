// Local-only WASAPI microphone level monitor for winshun.mic-feedback.
// Reads short PCM/float packets solely to compute instantaneous RMS/peak
// amplitude for visualization, then discards the samples immediately. Never
// writes audio to disk, never buffers speech, and never accesses the network.
#pragma once

#include "Meter.h"
#include "SessionMonitor.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace micfeedback {

struct CaptureDevice {
    std::wstring id;
    std::wstring name;
    bool isDefaultConsole = false;
    bool isDefaultComms = false;
};

struct AudioStateInfo {
    AudioStatus status = AudioStatus::Starting;
    std::wstring deviceId;
    std::wstring deviceName;
    HRESULT errorCode = S_OK;
};

class AudioInput {
public:
    using LevelCallback = std::function<void(SampleStats, std::uint64_t nowMs)>;
    using StateCallback = std::function<void(const AudioStateInfo&)>;
    using ConsumerCallback = std::function<void(const ConsumerSummary&)>;

    AudioInput(LevelCallback onLevel, StateCallback onState, ConsumerCallback onConsumer = {});
    ~AudioInput();
    AudioInput(const AudioInput&) = delete;
    AudioInput& operator=(const AudioInput&) = delete;

    // Pauses or resumes microphone monitoring. While paused, the WASAPI capture
    // stream is stopped and released so Windows clears the mic-in-use indicator.
    void setPaused(bool paused);
    bool paused() const noexcept;

    // Selects eConsole (default mic) vs eCommunications (communications mic)
    // when no specific deviceId is pinned.
    void setRole(DeviceRole role);

    // Pins a specific Windows capture endpoint ID (empty = follow default by role).
    void setDeviceId(const std::wstring& deviceId);

    // Enumerates currently active local capture devices (read-only snapshot).
    std::vector<CaptureDevice> listDevices() const;

    AudioStateInfo state() const;
    ConsumerSummary consumers() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace micfeedback
