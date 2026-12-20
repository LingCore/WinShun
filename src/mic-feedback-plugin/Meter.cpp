#include "Meter.h"

#include <algorithm>
#include <cmath>

namespace micfeedback {

namespace {

constexpr std::uint64_t kBarShiftIntervalMs = 34; // ~30 scrolling bar updates/sec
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
        m_smoothedLevel = m_smoothedLevel * 0.35f + level * 0.65f;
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

    out.bars = m_bars;
    out.level = m_smoothedLevel;
    out.speaking = m_status == AudioStatus::Active && m_speaking;

    if (m_status == AudioStatus::Paused) {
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
