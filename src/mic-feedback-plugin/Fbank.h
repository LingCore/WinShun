// Pure C++ audio preprocessing for local SenseVoice ONNX and cloud ASR:
// - mono downmix & linear/decimation resampling to 16 kHz
// - Kaldi-compatible 80-dim log-mel filterbank (25 ms Hamming, 10 ms shift,
//   512-pt radix-2 FFT, preemphasis 0.97, DC removal, 20-8000 Hz Mel scale)
// - FunASR LFR frame stacking (7x6 -> 560 dim) and CMVN normalization
// - silence-valley long-audio chunker (for > 26 s utterances)
// - standard 16-bit mono WAV encoder for cloud /v1/audio/transcriptions
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace micfeedback {

inline constexpr int kAsrSampleRate = 16000;
inline constexpr int kNumMelBins = 80;

// Downmixes interleaved PCM16 or Float32 audio at `sampleRate` / `channels`
// into mono float samples in [-1, 1] at 16 kHz.
void resampleTo16kMonoPcm16(const std::int16_t* samples, std::size_t frames, std::uint16_t channels,
    std::uint32_t sampleRate, std::vector<float>& out);
void resampleTo16kMonoFloat32(const float* samples, std::size_t frames, std::uint16_t channels,
    std::uint32_t sampleRate, std::vector<float>& out);

// Trims leading/trailing near-silence while keeping a short natural margin
// (150 ms) so ASR does not clip initial/final consonants. Returns empty if
// the utterance contains no meaningful speech energy.
std::vector<float> trimSilence16k(const std::vector<float>& pcm16k, float energyThreshold = 0.0045f);

// Splits long 16 kHz audio (> maxChunkSeconds) into overlapping/clean chunks
// cut at low-energy silence valleys. Short audio returns a single span.
std::vector<std::pair<std::size_t, std::size_t>> splitAtSilenceValleys(
    const std::vector<float>& pcm16k, std::size_t maxChunkSamples = 26u * kAsrSampleRate);

// Computes Kaldi-compatible 80-dim log-mel filterbank frames for 16 kHz audio.
// If `scaleToInt16` is true (SenseVoice normalize_samples == 0), multiplies
// float samples by 32768.0 before framing. Output shape: [numFrames, 80].
std::vector<float> computeKaldiFbank80(const float* pcm16k, std::size_t sampleCount, bool scaleToInt16,
    std::size_t& outFrames);

// Applies FunASR Low Frame Rate stacking (lfrM=7, lfrN=6) with left-padding of
// (lfrM - 1) / 2 frames, followed by CMVN: (feat + negMean) * invStddev.
// Output shape: [outLfrFrames, lfrM * 80].
std::vector<float> applyLfrAndCmvn(const std::vector<float>& fbank80, std::size_t numFrames,
    int lfrM, int lfrN, const std::vector<float>& negMean, const std::vector<float>& invStddev,
    std::size_t& outLfrFrames);

// Encodes mono float [-1, 1] audio at `sampleRate` as a 16-bit PCM RIFF/WAV
// byte buffer suitable for multipart/form-data upload.
std::vector<std::uint8_t> encodeWav16(const std::vector<float>& pcm, int sampleRate = kAsrSampleRate);

} // namespace micfeedback
