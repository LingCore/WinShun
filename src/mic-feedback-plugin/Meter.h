// Pure C++ audio level calculation, voice activity gating, multi-mode voice
// overlay state, and waveform bar history for winshun.mic-feedback.
// No Win32 or audio APIs here so tests/tst_micfeedback.cpp can exercise all
// DSP and state logic directly.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace micfeedback {

inline constexpr std::size_t kBarCount = 16;
inline constexpr std::uint64_t kVoiceHoldMs = 1000;
inline constexpr std::uint64_t kDefaultPreviewMs = 2200;

// Top-level operating mode for the plugin.
enum class PluginMode {
    Detect,  // local mic waveform feedback only: never buffers audio, never installs trigger
    Both,    // local mic waveform feedback + push-to-talk / locked voice input
    Dictate, // voice input only: microphone opened strictly while recording, released when idle
};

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
    Wave, // smooth continuous symmetric Bezier waveform curve
};

enum class TriggerKey {
    None,
    RightAlt,
    LeftAlt,
    RightCtrl,
    CapsLock,
    F2,
    F9,
    Pause,
    CustomHotkey,
};

enum class AsrProvider {
    Local,
    SiliconFlow,
    Groq,
    Zhipu,
    OpenAi,
};

enum class LocalModelChoice {
    Auto,            // auto-recommend by recognition language, UI locale & GPU
    Qwen3Asr06BGpu,  // Qwen3-ASR 0.6B GGUF Q8_0 on Vulkan GPU (RTX/AMD/Intel, ~972 MB, ~0.15-0.25 s)
    Qwen3Asr17BGpu,  // Qwen3-ASR 1.7B GGUF Q8_0 on Vulkan GPU (RTX 8GB+, ~2.35 GB, highest accuracy)
    Qwen3Asr06B,     // Qwen3-ASR 0.6B INT8 on CPU (Apache 2.0, ~987 MB)
    SenseVoiceSmall, // lightweight ultra-fast CJK+EN on CPU (228 MB, ~0.15 s)
    ParakeetTdt06B,  // top English speed & accuracy (CC-BY-4.0, ~661 MB)
    WhisperTurbo,    // Russian & 99 languages (MIT, ~1.03 GB)
};

enum class LocalModelId {
    Qwen3Asr06BGpu,
    Qwen3Asr17BGpu,
    Qwen3Asr06B,
    SenseVoiceSmall,
    ParakeetTdt06B,
    WhisperTurbo,
};

enum class PolishMode {
    Off,
    Local, // WinShun localmodel plugin on 127.0.0.1:39281
    Cloud, // OpenAI-compatible chat endpoint
};

enum class PolishStyle {
    Clean,       // remove fillers, merge self-corrections, smart punctuation
    Formal,      // polished written prose
    TranslateEn, // translate spoken speech directly into natural English
    Custom,      // user-provided instruction
};

enum class InjectMethod {
    SmartPaste,  // clipboard save -> tagged paste (no clipboard history) -> restore
    UnicodeType, // direct SendInput KEYEVENTF_UNICODE
};

enum class AudioStatus {
    Starting,
    Active,
    Muted,
    Paused,
    Standby, // Dictate-only mode when idle (microphone cleanly released)
    NoDevice,
    SelectedMissing,
    AccessDenied,
    InUse,
    Error,
};

// High-level visual state for the modern Dynamic Pill overlay.
enum class VoiceOverlayState {
    Idle,         // normal detection waveform or hidden
    Recording,    // active voice input capture (hold or hands-free locked)
    Transcribing, // local ONNX or cloud speech recognition in progress
    Polishing,    // optional AI polish in progress
    Done,         // brief completion preview banner
    Notice,       // brief warning / error banner
};

struct Config {
    PluginMode mode = PluginMode::Both;
    DisplayMode displayMode = DisplayMode::Speaking;
    VisualStyle visualStyle = VisualStyle::Bars;
    Sensitivity sensitivity = Sensitivity::Medium;
    DeviceRole deviceRole = DeviceRole::Console;
    MonitorMode monitor = MonitorMode::Primary;
    int bottomMargin = 18; // logical px above the work-area bottom edge
    bool showLabel = false;
    bool showAppIcon = true;

    // Voice input configuration.
    TriggerKey triggerKey = TriggerKey::RightAlt;
    TriggerKey commandKey = TriggerKey::RightCtrl; // dedicated voice command key (None = disabled)
    bool commandWakeWord = true;                   // allow custom wake-word prefix in dictation mode to run commands
    std::string commandWakeWords = "小助手, 嘿助手, Hey WinShun"; // comma-separated custom wake words
    bool commandAiFallback = true;                 // optional LLM intent fallback when local rules don't match
    bool doubleTapLock = true;
    int lockedAutoStopSec = 0; // 0 = manual stop; >0 = auto-stop after N s silence once speech started
    bool soundCue = true;
    AsrProvider asrProvider = AsrProvider::Local;
    LocalModelChoice localModel = LocalModelChoice::Auto;
    std::string asrLanguage = "auto"; // auto, zh, en, yue, ja, ko, ru, other
    int modelIdleSec = 60;            // 0 = unload immediately after each utterance
    PolishMode polishMode = PolishMode::Off;
    PolishStyle polishStyle = PolishStyle::Clean;
    InjectMethod injectMethod = InjectMethod::SmartPaste;
    bool appAwareFormat = true; // chat apps strip trailing period; IDEs keep tech terms
    bool stripTrailingPeriod = false;
    bool smartSpacing = true;
};

struct SampleStats {
    float rms = 0.f;  // [0, 1]
    float peak = 0.f; // [0, 1]
};

struct VoiceBanner {
    VoiceOverlayState state = VoiceOverlayState::Idle;
    bool locked = false;        // hands-free double-tap lock active during Recording
    bool isCommand = false;     // voice command mode (distinct accent sparkle indicator)
    bool isError = false;       // Notice uses danger tint when true, warm/accent when false
    std::uint64_t startedMs = 0;
    std::uint64_t expiresMs = 0;
    std::wstring headline;      // short text shown on Done / Notice / Transcribing / Polishing
};

struct MeterSnapshot {
    std::array<float, kBarCount> bars {}; // newest at the right (index kBarCount - 1)
    float level = 0.f;                    // current normalized level [0, 1]
    bool speaking = false;
    bool preview = false;
    bool visible = false;
    AudioStatus status = AudioStatus::Starting;
    VoiceOverlayState voiceState = VoiceOverlayState::Idle;
    bool voiceLocked = false;
    bool voiceCommand = false;
    bool voiceError = false;
    std::uint64_t voiceElapsedMs = 0;
    std::wstring voiceText;
};

PluginMode parsePluginMode(const std::string& value) noexcept;
DisplayMode parseDisplayMode(const std::string& value) noexcept;
VisualStyle parseVisualStyle(const std::string& value) noexcept;
Sensitivity parseSensitivity(const std::string& value) noexcept;
DeviceRole parseDeviceRole(const std::string& value) noexcept;
MonitorMode parseMonitorMode(const std::string& value) noexcept;
TriggerKey parseTriggerKey(const std::string& value) noexcept;
TriggerKey parseCommandKey(const std::string& value) noexcept;
AsrProvider parseAsrProvider(const std::string& value) noexcept;
LocalModelChoice parseLocalModelChoice(const std::string& value) noexcept;
LocalModelId resolveLocalModel(LocalModelChoice choice, const std::string& asrLanguage,
    const std::string& uiLocale, bool hasDedicatedGpu = false) noexcept;
bool isGpuLocalModel(LocalModelId id) noexcept;
PolishMode parsePolishMode(const std::string& value) noexcept;
PolishStyle parsePolishStyle(const std::string& value) noexcept;
InjectMethod parseInjectMethod(const std::string& value) noexcept;

// Computes normalized RMS and peak amplitude from interleaved or mono samples.
// Samples are read once and never stored by this helper.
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

    // Updates the high-level voice input pill state (Recording, Transcribing,
    // Polishing, Done, Notice, or Idle).
    void setVoiceBanner(const VoiceBanner& banner) noexcept;
    void clearVoiceBanner() noexcept;

    // Triggers a short synthetic waveform animation so the user can check
    // overlay placement and styling without speaking.
    void startPreview(std::uint64_t nowMs, std::uint64_t durationMs = kDefaultPreviewMs) noexcept;
    void stopPreview() noexcept;

    // Resets waveform bars and voice state (e.g. when paused or device changes).
    void reset() noexcept;

    // Feeds a new local audio packet measurement (in-memory amplitude only).
    void pushSample(SampleStats stats, std::uint64_t nowMs) noexcept;

    // Advances decay, voice hold timeout, banner expiry, and preview animation.
    void tick(std::uint64_t nowMs) noexcept;

    MeterSnapshot snapshot(std::uint64_t nowMs) const noexcept;

private:
    void pushBar(float height) noexcept;

    Config m_config {};
    AudioStatus m_status = AudioStatus::Starting;
    VoiceBanner m_voice {};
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
