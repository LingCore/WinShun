#include "Fbank.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>

namespace micfeedback {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kFrameLength = 400; // 25 ms @ 16 kHz
constexpr int kFrameShift = 160;  // 10 ms @ 16 kHz
constexpr int kFftSize = 512;     // next power of 2 >= 400
constexpr int kNumFftBins = kFftSize / 2 + 1; // 257
constexpr float kPreemphasis = 0.97f;
constexpr float kLowFreq = 20.0f;
constexpr float kHighFreq = 8000.0f;

float hzToMel(float hz) noexcept
{
    return 1127.0f * std::log(1.0f + hz / 700.0f);
}

// Iterative Cooley-Tukey radix-2 FFT on 512 complex samples.
void fft512(std::array<std::complex<float>, kFftSize>& a) noexcept
{
    // Bit-reversal permutation.
    for (std::size_t i = 1, j = 0; i < kFftSize; ++i) {
        std::size_t bit = kFftSize >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= kFftSize; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<float> wlen(static_cast<float>(std::cos(ang)), static_cast<float>(std::sin(ang)));
        const std::size_t half = len >> 1;
        for (std::size_t i = 0; i < kFftSize; i += len) {
            std::complex<float> w(1.f, 0.f);
            for (std::size_t j = 0; j < half; ++j) {
                const std::complex<float> u = a[i + j];
                const std::complex<float> v = a[i + j + half] * w;
                a[i + j] = u + v;
                a[i + j + half] = u - v;
                w *= wlen;
            }
        }
    }
}

struct FbankTables {
    std::array<float, kFrameLength> window {};
    // Sparse triangular Mel filterbank weights for each of the 80 Mel bins.
    struct MelBin {
        int firstBin = 0;
        std::vector<float> weights;
    };
    std::array<MelBin, kNumMelBins> melBins;

    FbankTables()
    {
        // Kaldi Hamming window: 0.54 - 0.46 * cos(2*pi*i / (N-1))
        for (int i = 0; i < kFrameLength; ++i) {
            const double a = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kFrameLength - 1);
            window[static_cast<std::size_t>(i)] = static_cast<float>(0.54 - 0.46 * std::cos(a));
        }

        // Kaldi Mel triangular filterbanks (exact Kaldi MelBanks math).
        const float melLow = hzToMel(kLowFreq);
        const float melHigh = hzToMel(kHighFreq);
        const float melDelta = (melHigh - melLow) / static_cast<float>(kNumMelBins + 1);
        const float fftBinWidth = static_cast<float>(kAsrSampleRate) / static_cast<float>(kFftSize);

        for (int b = 0; b < kNumMelBins; ++b) {
            const float leftMel = melLow + static_cast<float>(b) * melDelta;
            const float centerMel = melLow + static_cast<float>(b + 1) * melDelta;
            const float rightMel = melLow + static_cast<float>(b + 2) * melDelta;

            int first = -1;
            int last = -1;
            std::array<float, kNumFftBins> dense {};
            for (int k = 0; k < kNumFftBins - 1; ++k) {
                const float freq = fftBinWidth * static_cast<float>(k);
                const float mel = hzToMel(freq);
                if (mel > leftMel && mel < rightMel) {
                    const float w = (mel <= centerMel)
                        ? (mel - leftMel) / (centerMel - leftMel)
                        : (rightMel - mel) / (rightMel - centerMel);
                    if (w > 0.f) {
                        dense[static_cast<std::size_t>(k)] = w;
                        if (first < 0)
                            first = k;
                        last = k;
                    }
                }
            }
            if (first >= 0 && last >= first) {
                melBins[static_cast<std::size_t>(b)].firstBin = first;
                melBins[static_cast<std::size_t>(b)].weights.assign(
                    dense.begin() + first, dense.begin() + last + 1);
            }
        }
    }
};

const FbankTables& fbankTables()
{
    static const FbankTables tables;
    return tables;
}

template <typename ReadMonoFn>
void resampleMonoGeneric(std::size_t frames, std::uint32_t sampleRate, ReadMonoFn&& readMono, std::vector<float>& out)
{
    if (frames == 0 || sampleRate == 0)
        return;

    // Fast exact 3:1 decimation with simple 5-tap symmetric low-pass filter
    // for the standard Windows WASAPI 48 kHz -> 16 kHz path.
    if (sampleRate == 48000u) {
        const std::size_t outCount = frames / 3u;
        if (!outCount)
            return;
        // Adjacent five-sample windows overlap by two frames. Mix each
        // input frame once, duplicating the first one at the left edge.
        float s0 = readMono(0);
        float s1 = s0;
        const std::size_t base = out.size();
        out.resize(base + outCount);
        for (std::size_t i = 0; i < outCount; ++i) {
            const std::size_t c = i * 3u;
            const float s2 = i == 0 ? s0 : readMono(c);
            const float s3 = readMono(c + 1);
            const float s4 = readMono(c + 2);
            out[base + i] = std::clamp(0.08f * s0 + 0.24f * s1 + 0.36f * s2 + 0.24f * s3 + 0.08f * s4, -1.f, 1.f);
            s0 = s3;
            s1 = s4;
        }
        return;
    }

    if (sampleRate == static_cast<std::uint32_t>(kAsrSampleRate)) {
        const std::size_t base = out.size();
        out.resize(base + frames);
        for (std::size_t i = 0; i < frames; ++i)
            out[base + i] = std::clamp(readMono(i), -1.f, 1.f);
        return;
    }

    const double ratio = static_cast<double>(sampleRate) / static_cast<double>(kAsrSampleRate);
    const std::size_t outCount = static_cast<std::size_t>(std::floor(static_cast<double>(frames) / ratio));
    if (outCount == 0)
        return;
    const std::size_t base = out.size();
    out.resize(base + outCount);
    for (std::size_t i = 0; i < outCount; ++i) {
        const double srcPos = static_cast<double>(i) * ratio;
        const std::size_t idx0 = static_cast<std::size_t>(srcPos);
        const std::size_t idx1 = std::min(idx0 + 1, frames - 1);
        const float frac = static_cast<float>(srcPos - static_cast<double>(idx0));
        const float v = readMono(idx0) * (1.f - frac) + readMono(idx1) * frac;
        out[base + i] = std::clamp(v, -1.f, 1.f);
    }
}

void writeU16Le(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
}

void writeU32Le(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
}

} // namespace

void resampleTo16kMonoPcm16(const std::int16_t* samples, std::size_t frames, std::uint16_t channels,
    std::uint32_t sampleRate, std::vector<float>& out)
{
    if (!samples || frames == 0 || channels == 0)
        return;
    const float invCh = 1.0f / (32768.0f * static_cast<float>(channels));
    resampleMonoGeneric(frames, sampleRate, [&](std::size_t f) {
        const std::int16_t* p = samples + f * channels;
        float sum = 0.f;
        for (std::uint16_t c = 0; c < channels; ++c)
            sum += static_cast<float>(p[c]);
        return sum * invCh;
    }, out);
}

void resampleTo16kMonoFloat32(const float* samples, std::size_t frames, std::uint16_t channels,
    std::uint32_t sampleRate, std::vector<float>& out)
{
    if (!samples || frames == 0 || channels == 0)
        return;
    const float invCh = 1.0f / static_cast<float>(channels);
    resampleMonoGeneric(frames, sampleRate, [&](std::size_t f) {
        const float* p = samples + f * channels;
        float sum = 0.f;
        for (std::uint16_t c = 0; c < channels; ++c) {
            const float v = p[c];
            if (std::isfinite(v))
                sum += std::clamp(v, -1.f, 1.f);
        }
        return sum * invCh;
    }, out);
}

std::vector<float> trimSilence16k(const std::vector<float>& pcm16k, float energyThreshold)
{
    constexpr std::size_t kWin = 320; // 20 ms
    constexpr std::size_t kMargin = 2400; // 150 ms
    if (pcm16k.size() < kWin)
        return {};

    const std::size_t numWins = pcm16k.size() / kWin;
    std::size_t firstActive = numWins;
    std::size_t lastActive = 0;
    for (std::size_t w = 0; w < numWins; ++w) {
        double sq = 0.0;
        const std::size_t off = w * kWin;
        for (std::size_t i = 0; i < kWin; ++i) {
            const double v = pcm16k[off + i];
            sq += v * v;
        }
        const float rms = static_cast<float>(std::sqrt(sq / static_cast<double>(kWin)));
        if (rms >= energyThreshold) {
            if (firstActive == numWins)
                firstActive = w;
            lastActive = w;
        }
    }
    if (firstActive == numWins)
        return {};

    const std::size_t start = firstActive * kWin > kMargin ? (firstActive * kWin - kMargin) : 0;
    const std::size_t end = std::min(pcm16k.size(), (lastActive + 1) * kWin + kMargin);
    if (end <= start)
        return {};
    return std::vector<float>(pcm16k.begin() + static_cast<std::ptrdiff_t>(start),
        pcm16k.begin() + static_cast<std::ptrdiff_t>(end));
}

std::vector<std::pair<std::size_t, std::size_t>> splitAtSilenceValleys(
    const std::vector<float>& pcm16k, std::size_t maxChunkSamples)
{
    if (pcm16k.empty())
        return {};
    if (maxChunkSamples < static_cast<std::size_t>(kAsrSampleRate) * 4u)
        maxChunkSamples = static_cast<std::size_t>(kAsrSampleRate) * 4u;
    if (pcm16k.size() <= maxChunkSamples)
        return {{0, pcm16k.size()}};

    std::vector<std::pair<std::size_t, std::size_t>> spans;
    std::size_t pos = 0;
    constexpr std::size_t kStep = 1600; // 100 ms
    while (pos < pcm16k.size()) {
        if (pcm16k.size() - pos <= maxChunkSamples) {
            spans.emplace_back(pos, pcm16k.size());
            break;
        }
        const std::size_t searchBegin = pos + (maxChunkSamples * 2u) / 3u;
        const std::size_t searchEnd = pos + maxChunkSamples;
        std::size_t bestCut = searchEnd;
        double bestEnergy = 1e30;
        for (std::size_t s = searchBegin; s + kStep <= searchEnd; s += kStep) {
            double e = 0.0;
            for (std::size_t i = 0; i < kStep; ++i) {
                const double v = pcm16k[s + i];
                e += v * v;
            }
            if (e < bestEnergy) {
                bestEnergy = e;
                bestCut = s + kStep / 2u;
            }
        }
        spans.emplace_back(pos, bestCut);
        pos = bestCut;
    }
    return spans;
}

std::vector<float> computeKaldiFbank80(const float* pcm16k, std::size_t sampleCount, bool scaleToInt16,
    std::size_t& outFrames)
{
    outFrames = 0;
    if (!pcm16k || sampleCount < static_cast<std::size_t>(kFrameLength))
        return {};

    const FbankTables& tables = fbankTables();
    const std::size_t numFrames = 1u + (sampleCount - static_cast<std::size_t>(kFrameLength)) / static_cast<std::size_t>(kFrameShift);
    outFrames = numFrames;
    std::vector<float> feats(numFrames * static_cast<std::size_t>(kNumMelBins), 0.f);

    const float scale = scaleToInt16 ? 32768.0f : 1.0f;
    std::array<float, kFrameLength> frame {};
    std::array<std::complex<float>, kFftSize> fftBuf {};
    std::array<float, kNumFftBins> power {};

    for (std::size_t f = 0; f < numFrames; ++f) {
        const float* src = pcm16k + f * static_cast<std::size_t>(kFrameShift);
        // 1. Copy & optional int16 scaling + DC mean removal.
        double sum = 0.0;
        for (int i = 0; i < kFrameLength; ++i) {
            const float v = src[i] * scale;
            frame[static_cast<std::size_t>(i)] = v;
            sum += static_cast<double>(v);
        }
        const float mean = static_cast<float>(sum / static_cast<double>(kFrameLength));
        for (int i = 0; i < kFrameLength; ++i)
            frame[static_cast<std::size_t>(i)] -= mean;

        // 2. Preemphasis (0.97) in reverse order (Kaldi convention: x[0] -= 0.97 * x[0]).
        for (int i = kFrameLength - 1; i > 0; --i)
            frame[static_cast<std::size_t>(i)] -= kPreemphasis * frame[static_cast<std::size_t>(i - 1)];
        frame[0] -= kPreemphasis * frame[0];

        // 3. Apply Hamming window & zero-pad to 512.
        for (int i = 0; i < kFrameLength; ++i)
            fftBuf[static_cast<std::size_t>(i)] = std::complex<float>(frame[static_cast<std::size_t>(i)] * tables.window[static_cast<std::size_t>(i)], 0.f);
        for (int i = kFrameLength; i < kFftSize; ++i)
            fftBuf[static_cast<std::size_t>(i)] = std::complex<float>(0.f, 0.f);

        // 4. 512-point FFT & power spectrum.
        fft512(fftBuf);
        for (int k = 0; k < kNumFftBins; ++k) {
            const float re = fftBuf[static_cast<std::size_t>(k)].real();
            const float im = fftBuf[static_cast<std::size_t>(k)].imag();
            power[static_cast<std::size_t>(k)] = re * re + im * im;
        }

        // 5. Apply 80 Mel triangular filterbanks + natural log with epsilon floor.
        float* dst = feats.data() + f * static_cast<std::size_t>(kNumMelBins);
        for (int b = 0; b < kNumMelBins; ++b) {
            const auto& bin = tables.melBins[static_cast<std::size_t>(b)];
            float energy = 0.f;
            for (std::size_t j = 0; j < bin.weights.size(); ++j)
                energy += power[static_cast<std::size_t>(bin.firstBin) + j] * bin.weights[j];
            if (energy < 1.1920929e-7f)
                energy = 1.1920929e-7f;
            dst[b] = std::log(energy);
        }
    }
    return feats;
}

std::vector<float> applyLfrAndCmvn(const std::vector<float>& fbank80, std::size_t numFrames,
    int lfrM, int lfrN, const std::vector<float>& negMean, const std::vector<float>& invStddev,
    std::size_t& outLfrFrames)
{
    outLfrFrames = 0;
    if (numFrames == 0 || lfrM <= 0 || lfrN <= 0 || fbank80.size() < numFrames * static_cast<std::size_t>(kNumMelBins))
        return {};

    const std::size_t leftPad = static_cast<std::size_t>((lfrM - 1) / 2);
    const std::size_t totalPadded = numFrames + leftPad;
    const std::size_t tLfr = (numFrames + static_cast<std::size_t>(lfrN) - 1u) / static_cast<std::size_t>(lfrN);
    const std::size_t featDim = static_cast<std::size_t>(lfrM) * static_cast<std::size_t>(kNumMelBins);

    outLfrFrames = tLfr;
    std::vector<float> out(tLfr * featDim, 0.f);
    const bool hasCmvn = negMean.size() == featDim && invStddev.size() == featDim;

    for (std::size_t i = 0; i < tLfr; ++i) {
        float* dst = out.data() + i * featDim;
        for (int k = 0; k < lfrM; ++k) {
            const std::size_t paddedIdx = i * static_cast<std::size_t>(lfrN) + static_cast<std::size_t>(k);
            std::size_t srcFrame = 0;
            if (paddedIdx < leftPad)
                srcFrame = 0;
            else if (paddedIdx >= totalPadded)
                srcFrame = numFrames - 1;
            else
                srcFrame = paddedIdx - leftPad;

            const float* src = fbank80.data() + srcFrame * static_cast<std::size_t>(kNumMelBins);
            std::memcpy(dst + static_cast<std::size_t>(k) * static_cast<std::size_t>(kNumMelBins),
                src, static_cast<std::size_t>(kNumMelBins) * sizeof(float));
        }
        if (hasCmvn) {
            for (std::size_t d = 0; d < featDim; ++d)
                dst[d] = (dst[d] + negMean[d]) * invStddev[d];
        }
    }
    return out;
}

std::vector<std::uint8_t> encodeWav16(const std::vector<float>& pcm, int sampleRate)
{
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(pcm.size() * sizeof(std::int16_t));
    std::vector<std::uint8_t> wav;
    wav.reserve(44u + dataBytes);

    const auto tag = [&](const char s[4]) {
        for (int i = 0; i < 4; ++i)
            wav.push_back(static_cast<std::uint8_t>(s[i]));
    };

    tag("RIFF");
    writeU32Le(wav, 36u + dataBytes);
    tag("WAVE");
    tag("fmt ");
    writeU32Le(wav, 16u);
    writeU16Le(wav, 1u); // PCM
    writeU16Le(wav, 1u); // mono
    writeU32Le(wav, static_cast<std::uint32_t>(sampleRate));
    writeU32Le(wav, static_cast<std::uint32_t>(sampleRate) * 2u);
    writeU16Le(wav, 2u); // block align
    writeU16Le(wav, 16u); // bits per sample
    tag("data");
    writeU32Le(wav, dataBytes);

    for (const float s : pcm) {
        const float clamped = std::clamp(s, -1.0f, 1.0f);
        const auto v = static_cast<std::int16_t>(std::lround(clamped * 32767.0f));
        writeU16Le(wav, static_cast<std::uint16_t>(v));
    }
    return wav;
}

} // namespace micfeedback
