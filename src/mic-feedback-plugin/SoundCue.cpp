#include "SoundCue.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace micfeedback {

namespace {

constexpr int kCueSampleRate = 24000;
constexpr double kTwoPi = 6.28318530717958647692;

std::vector<std::uint8_t> synthTwoToneWav(double f1, double f2, int ms1, int ms2, double gain)
{
    const int n1 = (kCueSampleRate * ms1) / 1000;
    const int n2 = (kCueSampleRate * ms2) / 1000;
    const int total = n1 + n2;
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(total * 2);

    std::vector<std::uint8_t> wav;
    wav.reserve(44u + dataBytes);
    const auto u16 = [&](std::uint16_t v) {
        wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    };
    const auto u32 = [&](std::uint32_t v) {
        wav.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        wav.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
        wav.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
        wav.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    };
    const auto tag = [&](const char s[4]) {
        for (int i = 0; i < 4; ++i)
            wav.push_back(static_cast<std::uint8_t>(s[i]));
    };

    tag("RIFF");
    u32(36u + dataBytes);
    tag("WAVE");
    tag("fmt ");
    u32(16u);
    u16(1u);
    u16(1u);
    u32(static_cast<std::uint32_t>(kCueSampleRate));
    u32(static_cast<std::uint32_t>(kCueSampleRate * 2));
    u16(2u);
    u16(16u);
    tag("data");
    u32(dataBytes);

    const auto appendTone = [&](double freq, int samples) {
        for (int i = 0; i < samples; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kCueSampleRate);
            const double p = static_cast<double>(i) / static_cast<double>(std::max(samples - 1, 1));
            // Smooth Hann-like attack & exponential decay for a soft marimba feel.
            const double env = std::sin(3.14159265358979323846 * std::min(p * 3.0, 0.5)) * std::exp(-p * 3.2);
            const double sample = (std::sin(kTwoPi * freq * t) + 0.18 * std::sin(kTwoPi * freq * 2.0 * t)) * env * gain;
            const auto pcm = static_cast<std::int16_t>(std::clamp(sample, -1.0, 1.0) * 32767.0);
            u16(static_cast<std::uint16_t>(pcm));
        }
    };
    appendTone(f1, n1);
    if (n2 > 0)
        appendTone(f2, n2);
    return wav;
}

const std::vector<std::uint8_t>& cueBuffer(CueKind kind)
{
    static const std::vector<std::uint8_t> kStart = synthTwoToneWav(660.0, 880.0, 38, 52, 0.18);
    static const std::vector<std::uint8_t> kStop = synthTwoToneWav(784.0, 587.3, 36, 56, 0.16);
    static const std::vector<std::uint8_t> kCancel = synthTwoToneWav(392.0, 311.1, 40, 42, 0.15);
    switch (kind) {
    case CueKind::Start:
        return kStart;
    case CueKind::Stop:
        return kStop;
    case CueKind::Cancel:
        return kCancel;
    }
    return kStart;
}

} // namespace

void playSoundCue(CueKind kind) noexcept
{
    try {
        const auto& wav = cueBuffer(kind);
        ::PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    } catch (...) {
    }
}

} // namespace micfeedback
