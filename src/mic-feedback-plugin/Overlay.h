// Bottom-of-screen modern Dynamic Pill overlay for winshun.mic-feedback.
// Drawn on its own GUI thread with software Direct2D (no GPU device kept in
// this lightweight plugin process) into a click-through, non-activating
// layered topmost window. Supports:
//   - Local detection waveform (with active Core Audio app icon / badge)
//   - Voice recording pill (pulsing record dot / lock icon + live wave + 0:04 timer + Esc hint)
//   - Transcribing / AI Polishing shimmer indicator
//   - Brief Done checkmark + text preview and Notice / Error feedback
#pragma once

#include "Meter.h"
#include "SessionMonitor.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace micfeedback {

// Win顺's 界面风格 (appearance().nativeLook, docs/plugins.md "外观").
// Any 0 colour falls back to a sensible light/dark palette.
struct Look {
    bool rounded = true;
    bool dark = false;
    bool chinese = true;
    std::wstring fontFamily;
    std::uint32_t accent = 0;      // 0xAARRGGBB
    std::uint32_t accentFill = 0;  // 0xAARRGGBB
    std::uint32_t dangerFill = 0;  // 0xAARRGGBB
    std::uint32_t background = 0;  // 0xAARRGGBB
    std::uint32_t edge = 0;        // 0xAARRGGBB
    std::uint32_t text = 0;        // 0xAARRGGBB
    std::uint32_t subtext = 0;     // 0xAARRGGBB
};

// "#RRGGBB" or "#AARRGGBB" as 0xAARRGGBB; 0 for anything else.
std::uint32_t argbOf(const std::string& name) noexcept;

// Physical top-left of a bottom-centered overlay pill inside `work`, lifted
// `bottomMarginLogical` logical pixels above `work.bottom` and clamped to `work`.
POINT overlayPosition(const RECT& work, SIZE pill, int bottomMarginLogical, float scale) noexcept;

struct FontRunInfo {
    std::wstring text;
    std::wstring family;
    int weight = 0;
};

struct LabelMetrics {
    std::wstring resolvedFamily;
    std::wstring locale;
    float fontSizePx = 0.f;
    float textWidth = 0.f;
    float textHeight = 0.f;
    int pillWidth = 0;
    int pillHeight = 0;
    bool clipped = false;
    std::vector<FontRunInfo> runs;
};

// Inspects the exact DirectWrite font family/weight runs and pill geometry used
// for `snap` under `look` and DPI `scale`, and optionally writes a 32-bit
// premultiplied BGRA bitmap (for multi-DPI visual verification and unit tests).
bool inspectOverlayRender(const Look& look, const Config& config, const MeterSnapshot& snap, float scale,
    LabelMetrics& outMetrics, std::vector<std::uint8_t>* outBgra = nullptr, const ConsumerSummary* consumers = nullptr,
    const IconBitmap* selfLogo = nullptr);

class Overlay {
public:
    Overlay();
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    void setLook(const Look& look);
    void setConfig(const Config& config);
    void setAudioStatus(AudioStatus status);
    void setConsumers(const ConsumerSummary& consumers);
    void setSelfLogo(const IconBitmap& logo);
    void setVoiceBanner(const VoiceBanner& banner);
    void clearVoiceBanner();
    void pushSample(SampleStats stats, std::uint64_t nowMs);
    void startPreview(std::uint64_t durationMs = kDefaultPreviewMs);
    void reset();

    MeterSnapshot snapshot() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace micfeedback
