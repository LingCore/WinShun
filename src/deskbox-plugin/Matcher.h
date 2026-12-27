// Item representation, natural sorting, and Pinyin + substring filtering for
// winshun.deskbox. Reuses Win顺's own ws::pinyin engine (src/core/Pinyin.h).
#pragma once

#include "Model.h"

#include <cstdint>
#include <set>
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

// Indices are transient: folder notifications and searches can replace the list mid-gesture.
struct FileSelection {
    std::set<std::wstring> paths;
    std::wstring anchor;
    std::wstring focus;

    void select(const std::vector<FileEntry>& items, int index, bool ctrl = false, bool shift = false);
    void selectAll(const std::vector<FileEntry>& items);
    void reconcile(const std::vector<FileEntry>& items);
    FilePaths ordered(const std::vector<FileEntry>& items) const;
    int focusedIndex(const std::vector<FileEntry>& items) const;
};

void applyManualOrder(std::vector<FileEntry>& items, const FilePaths& order);
// The insertion slot is measured before removing the selected items. Empty means no change.
FilePaths reorderedPaths(const std::vector<FileEntry>& items, const FilePaths& group, int slot);

// Formats human-readable file size ("1.4 MB", "420 KB", "0 B").
std::wstring formatFileSize(std::uint64_t bytes);

// Formats compact relative/local modified time ("10:24", "昨天", "12-20").
std::wstring formatModifiedTime(std::int64_t unixSec, std::int64_t nowSec, bool chinese);

// Natural case-insensitive comparison ("file2.txt" < "file10.txt").
int compareNatural(const std::wstring& a, const std::wstring& b);

// Case-insensitive Unicode + Win顺 Pinyin matcher (supports multiple space-separated terms).
bool matchesQuery(const std::wstring& text, const std::wstring& query);

// Apply the same category and desktop exclusions to the rows and the other-tab count.
struct EntryScope {
    std::string category;
    const std::set<std::wstring>* excluded = nullptr;
};

std::size_t countMatches(const std::vector<FileEntry>& entries, const std::wstring& query, const EntryScope& scope = {});
std::vector<FileEntry> filterAndSort(const std::vector<FileEntry>& entries, const std::wstring& filterQuery,
    SortBy sortBy, bool desc, const EntryScope& scope = {});

} // namespace deskbox
