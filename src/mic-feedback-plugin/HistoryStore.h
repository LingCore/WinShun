// Lightweight UTF-8 JSONL voice dictation history stored in dataDir\history.jsonl.
// Always uses std::filesystem::path (wide Win32 paths) so non-ASCII install/user
// folders never garble paths.
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace micfeedback {

struct HistoryEntry {
    std::string id;        // stable unique id ("h_<epochMs>_<seq>")
    std::int64_t epochSec = 0;
    int durationMs = 0;
    std::string engine;    // e.g. "local", "siliconflow", "groq", "zhipu", "openai"
    std::string rawText;
    std::string finalText; // polished text (or same as rawText when unpolished)
    bool polished = false;
};

class HistoryStore {
public:
    static constexpr std::size_t kMaxEntries = 100;

    explicit HistoryStore(std::filesystem::path filePath);

    void load();
    HistoryEntry add(std::string rawText, std::string finalText, bool polished, int durationMs, std::string engine);
    bool updatePolished(const std::string& id, const std::string& newFinalText);
    bool remove(const std::string& id);
    void clear();

    std::vector<HistoryEntry> recent(std::size_t limit = 20, const std::string& filter = {}) const;
    std::size_t count() const;

private:
    void saveLocked() const;

    std::filesystem::path m_path;
    mutable std::mutex m_mutex;
    std::vector<HistoryEntry> m_entries; // newest first
    std::uint64_t m_seq = 0;
};

} // namespace micfeedback
