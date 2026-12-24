#include "Meter.h"

#include <algorithm>
#include <cmath>

namespace micfeedback {

namespace {

constexpr std::uint64_t kBarShiftIntervalMs = 30; // ~33 scrolling bar updates/sec
constexpr float kMinLinear = 1e-6f;
constexpr float kCeilingDb = -6.0f;

float floorDb(Sensitivity sensitivity) noexcept
{
    switch (sensitivity) {
    case Sensitivity::Low:
        return -42.0f;
    case Sensitivity::Medium:
        return -50.0f;
    case Sensitivity::High:
        return -58.0f;
    }
    return -50.0f;
}

float previewWave(std::uint64_t elapsedMs, std::size_t index) noexcept
{
    const float t = static_cast<float>(elapsedMs) * 0.0065f;
    const float x = static_cast<float>(index) / static_cast<float>(kBarCount - 1);
    const float envelope = 0.35f + 0.65f * std::sin(x * 3.14159265f);
    const float wave = 0.5f + 0.5f * std::sin(t * 2.2f + x * 9.0f) * std::cos(t * 0.9f - x * 3.5f);
    return std::clamp((0.18f + 0.72f * wave) * envelope, 0.05f, 0.95f);
}

} // namespace

PluginMode parsePluginMode(const std::string& value) noexcept
{
    if (value == "detect")
        return PluginMode::Detect;
    if (value == "dictate")
        return PluginMode::Dictate;
    return PluginMode::Both;
}

DisplayMode parseDisplayMode(const std::string& value) noexcept
{
    return value == "always" ? DisplayMode::Always : DisplayMode::Speaking;
}

VisualStyle parseVisualStyle(const std::string& value) noexcept
{
    return value == "wave" ? VisualStyle::Wave : VisualStyle::Bars;
}

Sensitivity parseSensitivity(const std::string& value) noexcept
{
    if (value == "low")
        return Sensitivity::Low;
    if (value == "high")
        return Sensitivity::High;
    return Sensitivity::Medium;
}

DeviceRole parseDeviceRole(const std::string& value) noexcept
{
    return value == "communications" ? DeviceRole::Communications : DeviceRole::Console;
}

MonitorMode parseMonitorMode(const std::string& value) noexcept
{
    return value == "active" ? MonitorMode::Active : MonitorMode::Primary;
}

TriggerKey parseTriggerKey(const std::string& value) noexcept
{
    if (value == "off" || value == "none")
        return TriggerKey::None;
    if (value == "lalt")
        return TriggerKey::LeftAlt;
    if (value == "rctrl")
        return TriggerKey::RightCtrl;
    if (value == "capslock")
        return TriggerKey::CapsLock;
    if (value == "f2")
        return TriggerKey::F2;
    if (value == "f9")
        return TriggerKey::F9;
    if (value == "pause")
        return TriggerKey::Pause;
    if (value == "custom")
        return TriggerKey::CustomHotkey;
    return TriggerKey::RightAlt;
}

TriggerKey parseCommandKey(const std::string& value) noexcept
{
    if (value == "off" || value == "none")
        return TriggerKey::None;
    if (value == "ralt")
        return TriggerKey::RightAlt;
    if (value == "lalt")
        return TriggerKey::LeftAlt;
    if (value == "capslock")
        return TriggerKey::CapsLock;
    if (value == "f2")
        return TriggerKey::F2;
    if (value == "f9")
        return TriggerKey::F9;
    if (value == "pause")
        return TriggerKey::Pause;
    if (value == "custom")
        return TriggerKey::CustomHotkey;
    return TriggerKey::RightCtrl;
}

AsrProvider parseAsrProvider(const std::string& value) noexcept
{
    if (value == "siliconflow")
        return AsrProvider::SiliconFlow;
    if (value == "groq")
        return AsrProvider::Groq;
    if (value == "zhipu")
        return AsrProvider::Zhipu;
    if (value == "openai")
        return AsrProvider::OpenAi;
    return AsrProvider::Local;
}

LocalModelChoice parseLocalModelChoice(const std::string& value) noexcept
{
    if (value == "qwen3-asr-0.6b-gpu")
        return LocalModelChoice::Qwen3Asr06BGpu;
    if (value == "qwen3-asr-1.7b-gpu")
        return LocalModelChoice::Qwen3Asr17BGpu;
    if (value == "qwen3-asr-0.6b")
        return LocalModelChoice::Qwen3Asr06B;
    if (value == "sensevoice-small")
        return LocalModelChoice::SenseVoiceSmall;
    if (value == "parakeet-tdt-0.6b")
        return LocalModelChoice::ParakeetTdt06B;
    if (value == "whisper-turbo")
        return LocalModelChoice::WhisperTurbo;
    return LocalModelChoice::Auto;
}

bool isGpuLocalModel(LocalModelId id) noexcept
{
    return id == LocalModelId::Qwen3Asr06BGpu || id == LocalModelId::Qwen3Asr17BGpu;
}

LocalModelId resolveLocalModel(LocalModelChoice choice, const std::string& asrLanguage,
    const std::string& uiLocale, bool hasDedicatedGpu) noexcept
{
    switch (choice) {
    case LocalModelChoice::Qwen3Asr06BGpu:
        return LocalModelId::Qwen3Asr06BGpu;
    case LocalModelChoice::Qwen3Asr17BGpu:
        return LocalModelId::Qwen3Asr17BGpu;
    case LocalModelChoice::Qwen3Asr06B:
        return LocalModelId::Qwen3Asr06B;
    case LocalModelChoice::SenseVoiceSmall:
        return LocalModelId::SenseVoiceSmall;
    case LocalModelChoice::ParakeetTdt06B:
        return LocalModelId::ParakeetTdt06B;
    case LocalModelChoice::WhisperTurbo:
        return LocalModelId::WhisperTurbo;
    case LocalModelChoice::Auto:
        break;
    }

    const LocalModelId qwenDefault = hasDedicatedGpu ? LocalModelId::Qwen3Asr06BGpu : LocalModelId::Qwen3Asr06B;

    // Explicit recognition language takes precedence over UI locale.
    if (asrLanguage == "en")
        return LocalModelId::ParakeetTdt06B;
    if (asrLanguage == "ru" || asrLanguage == "other")
        return LocalModelId::WhisperTurbo;
    if (asrLanguage == "zh" || asrLanguage == "yue" || asrLanguage == "ja" || asrLanguage == "ko")
        return qwenDefault;

    // Recognition language is "auto": recommend by WinShun UI locale.
    if (uiLocale == "en")
        return LocalModelId::ParakeetTdt06B;
    if (uiLocale == "ru")
        return LocalModelId::WhisperTurbo;
    return qwenDefault;
}

PolishMode parsePolishMode(const std::string& value) noexcept
{
    if (value == "local")
        return PolishMode::Local;
    if (value == "cloud")
        return PolishMode::Cloud;
    return PolishMode::Off;
}

PolishStyle parsePolishStyle(const std::string& value) noexcept
{
    if (value == "formal")
        return PolishStyle::Formal;
    if (value == "translate_en")
        return PolishStyle::TranslateEn;
    if (value == "custom")
        return PolishStyle::Custom;
    return PolishStyle::Clean;
}

InjectMethod parseInjectMethod(const std::string& value) noexcept
{
    return value == "type" ? InjectMethod::UnicodeType : InjectMethod::SmartPaste;
}

SampleStats measurePcm16(const std::int16_t* samples, std::size_t sampleCount) noexcept
{
    if (!samples || sampleCount == 0)
        return {};
    double sumSquares = 0.0;
    float peak = 0.f;
    constexpr float kInvMax = 1.0f / 32768.0f;
    for (std::size_t i = 0; i < sampleCount; ++i) {
        const float v = std::fabs(static_cast<float>(samples[i]) * kInvMax);
        const float clamped = std::min(v, 1.0f);
        sumSquares += static_cast<double>(clamped) * static_cast<double>(clamped);
        if (clamped > peak)
            peak = clamped;
    }
    const float rms = static_cast<float>(std::sqrt(sumSquares / static_cast<double>(sampleCount)));
    return {std::clamp(rms, 0.f, 1.f), std::clamp(peak, 0.f, 1.f)};
}

SampleStats measureFloat32(const float* samples, std::size_t sampleCount) noexcept
{
    if (!samples || sampleCount == 0)
        return {};
    double sumSquares = 0.0;
    float peak = 0.f;
    std::size_t validCount = 0;
    for (std::size_t i = 0; i < sampleCount; ++i) {
        const float raw = samples[i];
        if (!std::isfinite(raw))
            continue;
        const float clamped = std::min(std::fabs(raw), 1.0f);
        sumSquares += static_cast<double>(clamped) * static_cast<double>(clamped);
        if (clamped > peak)
            peak = clamped;
        ++validCount;
    }
    if (validCount == 0)
        return {};
    const float rms = static_cast<float>(std::sqrt(sumSquares / static_cast<double>(validCount)));
    return {std::clamp(rms, 0.f, 1.f), std::clamp(peak, 0.f, 1.f)};
}

float normalizeLevel(SampleStats stats, Sensitivity sensitivity) noexcept
{
    const float blended = std::clamp(stats.rms * 0.72f + stats.peak * 0.28f, 0.f, 1.f);
    if (blended <= kMinLinear)
        return 0.f;
    const float db = 20.0f * std::log10(blended);
    const float minDb = floorDb(sensitivity);
    if (db <= minDb)
        return 0.f;
    const float norm = std::clamp((db - minDb) / (kCeilingDb - minDb), 0.f, 1.f);
    return std::pow(norm, 0.85f);
}

float voiceThreshold(Sensitivity sensitivity) noexcept
{
    switch (sensitivity) {
    case Sensitivity::Low:
        return 0.16f;
    case Sensitivity::Medium:
        return 0.10f;
    case Sensitivity::High:
        return 0.06f;
    }
    return 0.10f;
}

std::string meterGlyphs(float level)
{
    static constexpr const char* kBlocks[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    const float clamped = std::clamp(level, 0.f, 1.f);
    const int lit = static_cast<int>(std::lround(clamped * 8.0f));
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 8; ++i) {
        if (i < lit) {
            const int idx = std::clamp(i, 0, 7);
            out += kBlocks[idx];
        } else {
            out += "·";
        }
    }
    return out;
}

void WaveformMeter::setConfig(const Config& config) noexcept
{
    m_config = config;
    m_config.bottomMargin = std::clamp(m_config.bottomMargin, 4, 120);
}

void WaveformMeter::setAudioStatus(AudioStatus status) noexcept
{
    m_status = status;
    if (status != AudioStatus::Active) {
        m_speaking = false;
        m_smoothedLevel = 0.f;
        m_pendingPeak = 0.f;
        m_hasPending = false;
    }
}

void WaveformMeter::setVoiceBanner(const VoiceBanner& banner) noexcept
{
    m_voice = banner;
}

void WaveformMeter::clearVoiceBanner() noexcept
{
    m_voice = {};
}

void WaveformMeter::startPreview(std::uint64_t nowMs, std::uint64_t durationMs) noexcept
{
    m_previewStartMs = nowMs;
    m_previewUntilMs = nowMs + std::max<std::uint64_t>(durationMs, 400);
}

void WaveformMeter::stopPreview() noexcept
{
    m_previewUntilMs = 0;
}

void WaveformMeter::reset() noexcept
{
    m_bars.fill(0.f);
    m_smoothedLevel = 0.f;
    m_pendingPeak = 0.f;
    m_hasPending = false;
    m_speaking = false;
    m_lastVoiceMs = 0;
    m_lastBarShiftMs = 0;
}

void WaveformMeter::pushSample(SampleStats stats, std::uint64_t nowMs) noexcept
{
    if (m_status != AudioStatus::Active) {
        m_smoothedLevel = 0.f;
        m_speaking = false;
        return;
    }
    const float level = normalizeLevel(stats, m_config.sensitivity);
    if (level >= m_smoothedLevel)
        m_smoothedLevel = m_smoothedLevel * 0.32f + level * 0.68f;
    else
        m_smoothedLevel = m_smoothedLevel * 0.78f + level * 0.22f;

    m_pendingPeak = std::max(m_pendingPeak, level);
    m_hasPending = true;

    const float threshold = voiceThreshold(m_config.sensitivity);
    if (level >= threshold) {
        m_speaking = true;
        m_lastVoiceMs = nowMs;
    } else if (m_speaking && nowMs >= m_lastVoiceMs && (nowMs - m_lastVoiceMs) >= kVoiceHoldMs) {
        m_speaking = false;
    }

    if (m_lastBarShiftMs == 0 || (nowMs >= m_lastBarShiftMs && (nowMs - m_lastBarShiftMs) >= kBarShiftIntervalMs)) {
        const float barHeight = std::max(m_smoothedLevel, m_pendingPeak * 0.92f);
        pushBar(barHeight);
        m_pendingPeak = 0.f;
        m_hasPending = false;
        m_lastBarShiftMs = nowMs;
    }
}

void WaveformMeter::tick(std::uint64_t nowMs) noexcept
{
    if (m_previewUntilMs != 0 && nowMs >= m_previewUntilMs)
        m_previewUntilMs = 0;

    if (m_voice.state != VoiceOverlayState::Idle && m_voice.expiresMs != 0 && nowMs >= m_voice.expiresMs)
        m_voice = {};

    if (m_status == AudioStatus::Active) {
        if (m_speaking && nowMs >= m_lastVoiceMs && (nowMs - m_lastVoiceMs) >= kVoiceHoldMs)
            m_speaking = false;

        if (!m_hasPending) {
            m_smoothedLevel *= 0.86f;
            if (m_smoothedLevel < 0.005f)
                m_smoothedLevel = 0.f;
        }
        if (m_lastBarShiftMs == 0 || (nowMs >= m_lastBarShiftMs && (nowMs - m_lastBarShiftMs) >= kBarShiftIntervalMs)) {
            const float barHeight = m_hasPending ? std::max(m_smoothedLevel, m_pendingPeak * 0.92f) : m_smoothedLevel;
            pushBar(barHeight);
            m_pendingPeak = 0.f;
            m_hasPending = false;
            m_lastBarShiftMs = nowMs;
        }
    } else {
        m_smoothedLevel = 0.f;
        m_speaking = false;
        for (float& bar : m_bars) {
            bar *= 0.78f;
            if (bar < 0.005f)
                bar = 0.f;
        }
    }
}

MeterSnapshot WaveformMeter::snapshot(std::uint64_t nowMs) const noexcept
{
    MeterSnapshot out;
    out.status = m_status;
    out.bars = m_bars;
    out.level = m_smoothedLevel;
    out.speaking = m_status == AudioStatus::Active && m_speaking;

    // Active voice dictation state takes visual priority over detection & preview.
    if (m_voice.state != VoiceOverlayState::Idle
        && (m_voice.expiresMs == 0 || nowMs < m_voice.expiresMs)) {
        out.voiceState = m_voice.state;
        out.voiceLocked = m_voice.locked;
        out.voiceCommand = m_voice.isCommand;
        out.voiceError = m_voice.isError;
        out.voiceElapsedMs = (m_voice.startedMs != 0 && nowMs >= m_voice.startedMs) ? (nowMs - m_voice.startedMs) : 0;
        out.voiceText = m_voice.headline;
        out.visible = true;
        if (m_voice.state == VoiceOverlayState::Recording)
            out.speaking = true;
        return out;
    }

    out.preview = m_previewUntilMs != 0 && nowMs < m_previewUntilMs;
    if (out.preview) {
        const std::uint64_t elapsed = nowMs >= m_previewStartMs ? (nowMs - m_previewStartMs) : 0;
        for (std::size_t i = 0; i < kBarCount; ++i)
            out.bars[i] = previewWave(elapsed, i);
        out.level = out.bars[kBarCount / 2];
        out.speaking = true;
        out.visible = true;
        return out;
    }

    if (m_status == AudioStatus::Paused || m_status == AudioStatus::Standby
        || m_config.mode == PluginMode::Dictate) {
        out.visible = false;
    } else if (m_config.displayMode == DisplayMode::Always) {
        out.visible = true;
    } else {
        out.visible = out.speaking;
    }
    return out;
}

void WaveformMeter::pushBar(float height) noexcept
{
    for (std::size_t i = 0; i + 1 < kBarCount; ++i)
        m_bars[i] = m_bars[i + 1];
    m_bars[kBarCount - 1] = std::clamp(height, 0.f, 1.f);
}

} // namespace micfeedback
