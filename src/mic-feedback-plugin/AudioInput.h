// Local WASAPI microphone monitor & on-demand 16 kHz voice capture for
// winshun.mic-feedback.
//
// Privacy & resource guarantees:
// - Always uses AUDCLNT_SHAREMODE_SHARED (never blocks meeting/call apps).
// - When NOT actively recording (e.g. pure Detect mode or idle in Both mode),
//   audio packets are reduced solely to instantaneous RMS/peak amplitude and
//   discarded immediately (zero audio samples buffered).
// - When `standbyWhenIdle` is enabled (Dictate-only mode), the WASAPI capture
//   stream is closed whenever idle so Windows clears the mic-in-use indicator.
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

struct RecordedAudio {
    std::vector<float> pcm16k; // mono float [-1, 1] at 16 kHz
    int durationMs = 0;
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

    // When true (Dictate-only mode), closes the WASAPI stream while not
    // actively recording and opens it on demand the instant startRecording() runs.
    void setStandbyWhenIdle(bool standby);

    // When true (Both mode), keeps a tiny 250 ms in-memory 16 kHz ring buffer
    // while monitoring so the first syllable spoken as the trigger key is pressed
    // is never clipped. Always false in pure Detect mode (zero audio retained).
    void setPreRollEnabled(bool enabled);

    // Selects eConsole (default mic) vs eCommunications (communications mic)
    // when no specific deviceId is pinned.
    void setRole(DeviceRole role);

    // Pins a specific Windows capture endpoint ID (empty = follow default by role).
    void setDeviceId(const std::wstring& deviceId);

    // Explicit opt-in 16 kHz mono capture for voice input.
    void startRecording();
    RecordedAudio stopRecording();
    void cancelRecording();
    bool isRecording() const noexcept;

    // Enumerates currently active local capture devices (read-only snapshot).
    std::vector<CaptureDevice> listDevices() const;

    AudioStateInfo state() const;
    ConsumerSummary consumers() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace micfeedback
