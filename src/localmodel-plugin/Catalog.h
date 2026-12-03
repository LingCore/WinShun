// What WinShunLocalModel.exe knows about models without running one: the
// models Win顺 recommends (and downloads itself, pinned to one revision on
// ModelScope), and what a .gguf file says about itself (its header and a
// few metadata keys) so that a file the user picks is checked before
// llama-server is asked to load it. Plain C++: tests/tst_localmodel.cpp
// builds it in again.
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lm {

// The port the local models answer on unless the settings name another.
// The translation plugin's "local" service calls the same default:
// http://127.0.0.1:39281/v1. Below the default dynamic ports (49152+) and
// outside the ranges Hyper-V usually reserves.
inline constexpr int kDefaultPort = 39281;

// A model Win顺 recommends: downloaded into the plugin's data folder from
// ModelScope (reachable from China), at a fixed revision, then checked by
// size and SHA-256 before it is used.
struct Recommended {
    std::string_view id; // the `model` setting's value
    std::string_view name; // "Qwen3.5 2B"
    std::string_view file; // the file's name in the models folder
    std::string_view url;
    std::uint64_t size = 0;
    std::string_view sha256; // lower-case hex
    bool translationOnly = false; // translates, and nothing else (no dictionary)
    bool embedding = false; // turns text into vectors (search by meaning): no chat
};

std::span<const Recommended> recommended();
const Recommended* findRecommended(std::string_view id);
// A file of the user's own that is a translation model by its name
// (Tencent's HY-MT, Hunyuan-MT): translation, and no chat page.
bool translationOnlyName(std::string_view name);

// A recommended model's files in the models folder, whole or partly
// downloaded, while another one is chosen: 删除没在用的模型 takes them away.
struct Leftover {
    const Recommended* model = nullptr;
    std::vector<std::filesystem::path> files; // the .gguf, its .part, .part.map, .part.map.tmp
    std::uint64_t bytes = 0; // what they take on the disk (a sparse .part: what came)
};

// The recommended models with files in `folder` that are none of `inUse`
// (the chosen ones, the one downloading), in the catalog's order.
std::vector<Leftover> leftovers(const std::filesystem::path& folder, std::span<const std::string> inUse);
// Takes its files away; false when one stays (a model loaded holds its file).
bool removeLeftover(const Leftover& leftover);

// What a model file says about itself.
struct ModelInfo {
    std::string error; // empty when the file reads as a model llama.cpp can load
    std::string architecture; // general.architecture: "qwen35", "hunyuan-dense", …
    std::string name; // general.name, else the file's name
    std::string quantization; // "Q4_K_M", from general.file_type; may be empty
    std::uint64_t contextLength = 0; // <arch>.context_length
    std::uint64_t bytes = 0; // the file's size
    bool embedding = false; // an embedding model (it pools): no chat
};

// Reads the GGUF header and metadata of `file` (any extension: Ollama keeps
// its models as sha256-… blobs). The error, when there is one, is a sentence
// for the user.
ModelInfo readModel(const std::filesystem::path& file, bool chinese);

// "1.2 GB", "856 MB": binary units with the names Windows' Explorer uses.
std::string sizeText(std::uint64_t bytes);

// general.file_type's name ("Q4_K_M"); empty when unknown.
std::string quantizationName(std::uint32_t fileType);

// One line for the settings card: "Qwen3.5-2B · Q4_K_M · 1.2 GB".
std::string describe(const ModelInfo& info);

} // namespace lm
