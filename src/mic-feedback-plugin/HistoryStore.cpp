#include "HistoryStore.h"

#include "winshun.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <fstream>
#include <system_error>

namespace micfeedback {

namespace {

std::string lowerAsciiStr(std::string s)
{
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool containsInsensitive(const std::string& haystack, const std::string& needleLower)
{
    if (needleLower.empty())
        return true;
    return lowerAsciiStr(haystack).find(needleLower) != std::string::npos;
}

} // namespace

HistoryStore::HistoryStore(std::filesystem::path filePath)
    : m_path(std::move(filePath))
{
}

void HistoryStore::load()
{
    const std::lock_guard lock(m_mutex);
    m_entries.clear();
    std::ifstream in(m_path, std::ios::binary);
    if (!in)
        return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        const auto parsed = winshun::Json::parse(line);
        if (!parsed || !parsed->isObject())
            continue;
        HistoryEntry e;
        e.id = (*parsed)["id"].toString();
        e.epochSec = (*parsed)["epochSec"].toInt(0);
        e.durationMs = static_cast<int>((*parsed)["durationMs"].toInt(0));
        e.engine = (*parsed)["engine"].toString();
        e.rawText = (*parsed)["rawText"].toString();
        e.finalText = (*parsed)["finalText"].toString();
        e.polished = (*parsed)["polished"].toBool(false);
        if (e.finalText.empty())
            e.finalText = e.rawText;
        if (!e.id.empty() && !e.finalText.empty())
            m_entries.push_back(std::move(e));
        if (m_entries.size() >= kMaxEntries)
            break;
    }
}

HistoryEntry HistoryStore::add(std::string rawText, std::string finalText, bool polished, int durationMs, std::string engine)
{
    const std::lock_guard lock(m_mutex);
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    HistoryEntry entry;
    entry.id = "h_" + std::to_string(ms) + "_" + std::to_string(++m_seq);
    entry.epochSec = ms / 1000;
    entry.durationMs = std::max(0, durationMs);
    entry.engine = std::move(engine);
    entry.rawText = std::move(rawText);
    entry.finalText = finalText.empty() ? entry.rawText : std::move(finalText);
    entry.polished = polished;

    m_entries.insert(m_entries.begin(), entry);
    if (m_entries.size() > kMaxEntries)
        m_entries.resize(kMaxEntries);
    saveLocked();
    return entry;
}

bool HistoryStore::updatePolished(const std::string& id, const std::string& newFinalText)
{
    const std::lock_guard lock(m_mutex);
    for (auto& e : m_entries) {
        if (e.id == id) {
            e.finalText = newFinalText;
            e.polished = true;
            saveLocked();
            return true;
        }
    }
    return false;
}

bool HistoryStore::remove(const std::string& id)
{
    const std::lock_guard lock(m_mutex);
    const auto it = std::remove_if(m_entries.begin(), m_entries.end(), [&](const HistoryEntry& e) { return e.id == id; });
    if (it == m_entries.end())
        return false;
    m_entries.erase(it, m_entries.end());
    saveLocked();
    return true;
}

void HistoryStore::clear()
{
    const std::lock_guard lock(m_mutex);
    m_entries.clear();
    saveLocked();
}

std::vector<HistoryEntry> HistoryStore::recent(std::size_t limit, const std::string& filter) const
{
    const std::lock_guard lock(m_mutex);
    const std::string q = lowerAsciiStr(winshun::trim(filter));
    std::vector<HistoryEntry> out;
    out.reserve(std::min(limit, m_entries.size()));
    for (const auto& e : m_entries) {
        if (!q.empty() && !containsInsensitive(e.finalText, q) && !containsInsensitive(e.rawText, q))
            continue;
        out.push_back(e);
        if (out.size() >= limit)
            break;
    }
    return out;
}

std::size_t HistoryStore::count() const
{
    const std::lock_guard lock(m_mutex);
    return m_entries.size();
}

void HistoryStore::saveLocked() const
{
    if (m_path.empty())
        return;
    std::error_code ec;
    std::filesystem::create_directories(m_path.parent_path(), ec);
    const std::filesystem::path tmp = m_path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return;
        for (const auto& e : m_entries) {
            winshun::Json obj(winshun::Json::Object {
                {"id", e.id},
                {"epochSec", e.epochSec},
                {"durationMs", e.durationMs},
                {"engine", e.engine},
                {"rawText", e.rawText},
                {"finalText", e.finalText},
                {"polished", e.polished},
            });
            out << obj.dump() << '\n';
        }
    }
    ::MoveFileExW(tmp.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

} // namespace micfeedback
