// Item representation, natural sorting, and Pinyin + substring filtering for
// winshun.deskbox. Reuses Win顺's own ws::pinyin engine (src/core/Pinyin.h).
#pragma once

#include "Model.h"

#include <cstdint>
#include <string>
#include <vector>

namespace deskbox {

struct FileEntry {
    std::wstring name; // file or folder name including extension
    std::wstring fullPath; // absolute Windows path
    std::wstring ext; // lowercase extension without dot (empty for folders)
    std::wstring subtitle; // optional metadata or parent folder label
    bool isFolder = false;
    std::uint64_t sizeBytes = 0;
    std::int64_t modifiedSec = 0; // Unix epoch seconds

    std::wstring displayName(bool showExtensions) const;
    bool operator==(const FileEntry&) const = default;
};

// Formats human-readable file size ("1.4 MB", "420 KB", "0 B").
std::wstring formatFileSize(std::uint64_t bytes);

// Formats compact relative/local modified time ("10:24", "昨天", "12-20").
std::wstring formatModifiedTime(std::int64_t unixSec, std::int64_t nowSec, bool chinese);

// Natural case-insensitive comparison ("file2.txt" < "file10.txt").
int compareNatural(const std::wstring& a, const std::wstring& b);

// Case-insensitive Unicode + Win顺 Pinyin matcher (supports multiple space-separated terms).
bool matchesQuery(const std::wstring& text, const std::wstring& query);

// Filters and sorts `entries` in-place (folders first, then by `sortBy`).
std::vector<FileEntry> filterAndSort(const std::vector<FileEntry>& entries, const std::wstring& filterQuery, SortBy sortBy, bool desc);

} // namespace deskbox
