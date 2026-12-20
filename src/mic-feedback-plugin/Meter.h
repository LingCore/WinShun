// Pure C++ audio level calculation, voice activity gating, and waveform bar
// history for winshun.mic-feedback. No Win32 or audio APIs here so
// tests/tst_micfeedback.cpp can exercise all DSP and state logic directly.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace micfeedback {

inline constexpr std::size_t kBarCount = 16;
inline constexpr std::uint64_t kVoiceHoldMs = 1000;
inline constexpr std::uint64_t kDefaultPreviewMs = 2200;

enum class DisplayMode {
    Speaking, // show the bottom waveform only while local mic input is active
    Always,   // keep the compact bar visible whenever monitoring is active
};

enum class Sensitivity {
    Low,
    Medium,
    High,
};

enum class DeviceRole {
    Console,
    Communications,
};

enum class MonitorMode {
    Primary,
    Active,
};

enum class VisualStyle {
    Bars, // vertical capsule amplitude history bars
    Wave, // smooth continuous symmetric waveform curve
};

enum class AudioStatus {
    Starting,
    Active,
    Muted,
    Paused,
    NoDevice,
    SelectedMissing,
    AccessDenied,
    InUse,
    Error,
};

struct Config {
    DisplayMode displayMode = DisplayMode::Speaking;
    VisualStyle visualStyle = VisualStyle::Bars;
    Sensitivity sensitivity = Sensitivity::Medium;
    DeviceRole deviceRole = DeviceRole::Console;
    MonitorMode monitor = MonitorMode::Primary;
    int bottomMargin = 18; // logical px above the work-area bottom edge
    bool showLabel = false;
    bool showAppIcon = true;
};

struct SampleStats {
    float rms = 0.f;  // [0, 1]
    float peak = 0.f; // [0, 1]
};

struct MeterSnapshot {
    std::array<float, kBarCount> bars {}; // newest at the right (index kBarCount - 1)
    float level = 0.f;                    // current normalized level [0, 1]
    bool speaking = false;
    bool preview = false;
    bool visible = false;
    AudioStatus status = AudioStatus::Starting;
};

DisplayMode parseDisplayMode(const std::string& value) noexcept;
VisualStyle parseVisualStyle(const std::string& value) noexcept;
Sensitivity parseSensitivity(const std::string& value) noexcept;
DeviceRole parseDeviceRole(const std::string& value) noexcept;
MonitorMode parseMonitorMode(const std::string& value) noexcept;

// Computes normalized RMS and peak amplitude from interleaved or mono samples.
// Samples are read once and never stored.
SampleStats measurePcm16(const std::int16_t* samples, std::size_t sampleCount) noexcept;
SampleStats measureFloat32(const float* samples, std::size_t sampleCount) noexcept;

// Maps raw linear RMS/peak in [0, 1] to a perceptual level in [0, 1]
// according to the chosen sensitivity noise floor.
float normalizeLevel(SampleStats stats, Sensitivity sensitivity) noexcept;

// Activation threshold in normalized [0, 1] units for the sensitivity preset.
float voiceThreshold(Sensitivity sensitivity) noexcept;

// Compact Unicode meter bar for launcher status text (e.g. "▁▂▄▆").
std::string meterGlyphs(float level);

class WaveformMeter {
public:
    void setConfig(const Config& config) noexcept;
    const Config& config() const noexcept { return m_config; }

    void setAudioStatus(AudioStatus status) noexcept;
    AudioStatus audioStatus() const noexcept { return m_status; }

    // Triggers a short synthetic waveform animation so the user can check
    // overlay placement and styling without speaking.
    void startPreview(std::uint64_t nowMs, std::uint64_t durationMs = kDefaultPreviewMs) noexcept;
    void stopPreview() noexcept;

    // Resets waveform bars and voice state (e.g. when paused or device changes).
    void reset() noexcept;

    // Feeds a new local audio packet measurement (in-memory amplitude only).
    void pushSample(SampleStats stats, std::uint64_t nowMs) noexcept;

    // Advances decay, voice hold timeout, and preview animation on a UI tick.
    void tick(std::uint64_t nowMs) noexcept;

    MeterSnapshot snapshot(std::uint64_t nowMs) const noexcept;

private:
    void pushBar(float height) noexcept;

    Config m_config {};
    AudioStatus m_status = AudioStatus::Starting;
    std::array<float, kBarCount> m_bars {};
    float m_smoothedLevel = 0.f;
    float m_pendingPeak = 0.f;
    bool m_hasPending = false;
    bool m_speaking = false;
    std::uint64_t m_lastVoiceMs = 0;
    std::uint64_t m_lastBarShiftMs = 0;
    std::uint64_t m_previewStartMs = 0;
    std::uint64_t m_previewUntilMs = 0;
};

} // namespace micfeedback
