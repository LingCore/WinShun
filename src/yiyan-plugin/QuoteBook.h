#pragma once

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace yiyan {

inline constexpr size_t kLimit = 65536; // hidden text in plugin::secrets::acceptedUpdate

inline std::vector<std::string> lines(const std::string& input)
{
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    std::istringstream stream(input);
    for (std::string line; std::getline(stream, line);) {
        const auto start = line.find_first_not_of(" \r\t");
        if (start == std::string::npos)
            continue;
        auto text = line.substr(start, line.find_last_not_of(" \r\t") - start + 1);
        if (seen.insert(text).second)
            result.push_back(std::move(text));
    }
    return result;
}

inline std::string join(const std::vector<std::string>& entries, const char* separator = "\n")
{
    std::string result;
    for (const auto& entry : entries) {
        if (!result.empty())
            result += separator;
        result += entry;
    }
    return result;
}

inline int units(const std::string& text)
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
}

inline DWORD importLines(const std::filesystem::path& path, const std::string& existing, std::string& merged)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError();
    std::string bytes(4 * kLimit + 1, '\0');
    DWORD got = 0;
    const DWORD error = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    if (error)
        return error;
    if (got == bytes.size())
        return ERROR_FILE_TOO_LARGE;
    bytes.resize(got);
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.erase(0, 3);
    if (bytes.find('\0') != std::string::npos || units(bytes) == 0)
        return ERROR_NO_UNICODE_TRANSLATION;
    std::replace(bytes.begin(), bytes.end(), '\r', '\n');
    if (lines(bytes).empty())
        return ERROR_NO_DATA;
    auto result = join(lines(existing + "\n" + bytes));
    if (units(result) > static_cast<int>(kLimit))
        return ERROR_FILE_TOO_LARGE;
    merged = std::move(result);
    return ERROR_SUCCESS;
}

// Complete a sibling file before replacing the file confirmed in the Save dialog.
inline DWORD exportLines(const std::filesystem::path& path, const std::string& text)
{
    const auto bytes = join(lines(text), "\r\n");
    if (bytes.empty())
        return ERROR_NO_DATA;
    const auto temp = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError();
    DWORD written = 0;
    DWORD error = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ? ERROR_SUCCESS : GetLastError();
    if (!CloseHandle(file) && !error)
        error = GetLastError();
    if (!error && written != bytes.size())
        error = ERROR_WRITE_FAULT;
    if (!error && !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        error = GetLastError();
    if (error)
        DeleteFileW(temp.c_str());
    return error;
}

struct Schedule {
    long long start = -1;
    int period = -1;

    bool advance(const std::string& mode, int minutes, long long seconds, int localHour, bool opened)
    {
        const int bucket = mode == "hour" ? localHour : localHour / 24;
        const bool due = mode == "interval" ? seconds < start || seconds - start >= minutes * 60LL
            : mode == "day" || mode == "hour" ? bucket != period : opened;
        if (start >= 0 && !due)
            return false;
        start = seconds;
        period = bucket;
        return true;
    }
};

class Deck {
public:
    void reset(std::vector<std::string> entries)
    {
        m_entries = std::move(entries);
        m_indices.resize(m_entries.size());
        std::iota(m_indices.begin(), m_indices.end(), size_t{});
        m_next = 0;
        m_last = SIZE_MAX;
    }

    std::string draw(bool shuffle)
    {
        if (m_indices.empty())
            return {};
        if (m_next == 0 && shuffle) {
            m_seed = m_rng();
            m_previous = m_last;
            shuffleRound();
        }
        m_last = m_indices[m_next];
        m_next = (m_next + 1) % m_indices.size();
        return m_entries[m_last];
    }

    // Timed rotations can last longer than a Windows session. No quote text
    // is stored here, just the position and what reproduces the permutation.
    void save(std::ostream& out, const Schedule& schedule) const
    {
        out << m_indices.size() << ' ' << m_seed << ' ' << m_previous << ' ' << m_next << ' '
            << schedule.start << ' ' << schedule.period;
    }

    std::string restore(std::istream& in, Schedule& schedule, bool shuffle)
    {
        size_t size, previous, next;
        unsigned seed;
        Schedule saved;
        if (!(in >> size >> seed >> previous >> next >> saved.start >> saved.period)
            || !size || size != m_indices.size() || next >= size || saved.start < 0)
            return {};
        m_seed = seed;
        m_previous = previous;
        m_next = next;
        schedule = saved;
        if (shuffle)
            shuffleRound();
        m_last = m_indices[(next + size - 1) % size];
        return m_entries[m_last];
    }

private:
    void shuffleRound()
    {
        std::iota(m_indices.begin(), m_indices.end(), size_t{});
        std::shuffle(m_indices.begin(), m_indices.end(), std::mt19937{m_seed});
        if (m_indices.size() > 1 && m_indices.front() == m_previous)
            std::swap(m_indices[0], m_indices[1]);
    }

    unsigned m_seed = 0;
    size_t m_previous = SIZE_MAX;
    std::vector<std::string> m_entries;
    std::vector<size_t> m_indices;
    size_t m_next = 0;
    size_t m_last = SIZE_MAX;
    std::mt19937 m_rng{std::random_device{}()};
};

} // namespace yiyan
