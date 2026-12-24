// Vulkan GPU speech-to-text backend for Qwen3-ASR GGUF models using llama.cpp
// (`llama-server.exe` + `ggml-vulkan.dll`, MIT license).
//
// Works on NVIDIA RTX, AMD Radeon, and Intel Arc/Ultra GPUs with ZERO CUDA
// Toolkit or cuDNN install! Reuses WinShun's `winshun.localmodel` llama runtime
// automatically when present, or downloads the official ~36 MB Vulkan runtime
// on demand. Spawns `llama-server.exe` on 127.0.0.1:<ephemeral> inside a
// kill-on-close Job Object only while active so idle RAM is ~3 MB and idle VRAM
// is 0 MB.
#pragma once

#include "LocalAsr.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace micfeedback {

struct GpuInfo {
    bool hasVulkanGpu = false;
    bool recommended = false; // true when Vulkan GPU has >= 2.5 GB dedicated VRAM
    std::string name;
    std::uint64_t vramMB = 0;
};

// Detects the best hardware GPU via DXGI + vulkan-1.dll (< 3 ms, no GPU init).
GpuInfo detectGpuHardware();

// Locates an existing llama-server.exe (plugin data dir, sibling
// winshun.localmodel plugin, or plugin dir).
std::filesystem::path findLlamaServer(const LocalAsrPaths& paths);

// Extracts required Vulkan llama-server binaries from a verified zip archive.
bool extractLlamaZip(const std::filesystem::path& zipPath, const std::filesystem::path& destDir,
    std::string& outError, bool chinese);

class GpuAsr {
public:
    GpuAsr();
    ~GpuAsr();
    GpuAsr(const GpuAsr&) = delete;
    GpuAsr& operator=(const GpuAsr&) = delete;

    bool isLoaded() const;
    void unload();
    void unloadIfIdle(std::uint64_t nowMs, std::uint64_t idleMs);

    bool warmUp(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
        const std::filesystem::path& mmprojGguf, bool useGpu, const std::atomic_bool& cancel,
        std::string& outError, bool chinese);

    AsrResult transcribe(const std::filesystem::path& llamaExe, const std::filesystem::path& modelGguf,
        const std::filesystem::path& mmprojGguf, bool useGpu, const std::vector<float>& pcm16k,
        const std::string& hotwordsCsv, const std::atomic_bool& cancel, bool chinese);

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace micfeedback
