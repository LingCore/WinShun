// Local offline multi-model speech recognition engine powered by dynamically
// loaded sherpa-onnx C API (Apache 2.0) for winshun.mic-feedback.
//
// Supported models (auto-recommended by recognition language & UI locale):
//   - Qwen3-ASR 0.6B INT8 (Apache 2.0, ~987 MB) — Chinese / 22 dialects / 30 langs flagship
//   - SenseVoice-Small INT8 (~228 MB)           — ultra-fast lightweight CJK + EN
//   - NVIDIA Parakeet TDT 0.6B v2 INT8 (~661 MB)— top English speed & accuracy
//   - Whisper Large-v3-Turbo INT8 (~1.03 GB)    — Russian & 99 languages
//
// Zero RAM overhead while idle: sherpa-onnx-c-api.dll is loaded on demand only
// when local dictation runs, pre-loaded concurrently during speech, and unloaded
// cleanly with working-set trim on idle timeout.
#pragma once

#include "Meter.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace micfeedback {

struct AsrResult {
    bool ok = false;
    bool canceled = false;
    std::string text;
    std::string error;
};

struct ModelDownloadProgress {
    std::uint64_t doneBytes = 0;
    std::uint64_t totalBytes = 0;
    bool checkingHash = false;
};

struct LocalModelMeta {
    LocalModelId id = LocalModelId::Qwen3Asr06B;
    const char* key = "";
    const char* folder = "";
    const char* nameZh = "";
    const char* nameEn = "";
    const char* sizeLabel = "";
    const char* license = "";
    std::uint64_t totalBytes = 0;
};

struct LocalAsrPaths {
    std::filesystem::path appDir;    // WS_APP_DIR
    std::filesystem::path pluginDir; // directory next to WinShunMicFeedback.exe (contains sherpa\)
    std::filesystem::path dataDir;   // writable plugin data folder (<id>.data)
};

// Pure metadata lookup for each supported local model.
LocalModelMeta localModelMeta(LocalModelId id) noexcept;
std::vector<LocalModelId> allLocalModels();

// Pure CTC greedy + SentencePiece decoder (unit-tested without runtime DLL).
std::string decodeSenseVoiceCtc(const float* logits, std::size_t timeSteps, std::size_t vocabSize,
    const std::vector<std::string>& tokens);
std::vector<std::string> parseSenseVoiceTokens(const std::string& content);

class LocalAsr {
public:
    explicit LocalAsr(LocalAsrPaths paths);
    ~LocalAsr();
    LocalAsr(const LocalAsr&) = delete;
    LocalAsr& operator=(const LocalAsr&) = delete;

    std::filesystem::path modelDir(LocalModelId id) const;
    std::filesystem::path findSherpaDll() const;

    bool isModelReady(LocalModelId id) const;
    std::vector<LocalModelId> readyModels() const;
    bool isSessionLoaded() const;

    // Hardware Vulkan GPU detection (DXGI + vulkan-1.dll, < 3 ms) and runtime check.
    bool hasDedicatedGpu() const;
    std::string gpuName() const;
    bool hasGpuRuntime() const;

    // Downloads & verifies all pinned files for `id` with resumable HTTPS + SHA-256.
    AsrResult downloadModel(LocalModelId id, const std::atomic_bool& cancel,
        const std::function<void(const ModelDownloadProgress&)>& onProgress, bool chinese);

    // Removes downloaded model files for `id` and unloads any loaded recognizer.
    bool deleteModel(LocalModelId id);

    // Unloads recognizer & trims process working set back to minimal idle footprint.
    void unload();
    void unloadIfIdle(std::uint64_t nowMs, std::uint64_t idleMs);

    // Pre-loads the selected model asynchronously when the user begins speaking.
    bool warmUp(LocalModelId id, const std::string& language, const std::string& hotwordsCsv,
        bool chinese, std::string* outError = nullptr);
    void warmUpAsync(LocalModelId id, const std::string& language, const std::string& hotwordsCsv, bool chinese);

    // Transcribes 16 kHz mono float [-1, 1] audio offline using `id`.
    AsrResult transcribe(LocalModelId id, const std::vector<float>& pcm16k, const std::string& language,
        const std::string& hotwordsCsv, const std::atomic_bool& cancel, bool chinese);

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace micfeedback
