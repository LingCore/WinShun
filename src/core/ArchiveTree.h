#pragma once

// The tree the preview of an archive shows (GitHub #739): the members the
// reader listed (ArchiveProtocol.h: paths with '\' between folders, in the
// archive's order, some archives with no entry for a folder their files are
// in) as rows, a folder before what is in it, each folder with its own size
// and count. Plain C++; the paths come from an untrusted archive, so how deep
// a tree goes and how many rows are made are limited.

#include "ArchiveProtocol.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ws::archivetree {

// A path deeper than this is cut: what is left of it is one name.
inline constexpr std::size_t kMaxDepth = 32;

struct Row {
    std::string name; // the last part of the path (UTF-8)
    std::uint32_t depth = 0; // 0: in the archive's top level
    bool folder = false;
    bool locked = false; // a file whose data needs a password
    std::uint32_t member = 0; // a file: its index in the list built from (members), to take it out
    std::uint64_t size = 0; // a file's; a folder's: everything in it
    std::uint32_t items = 0; // a folder: the files in it, those of its subfolders too
    std::int64_t modified = 0; // seconds since 1970, UTC; 0: not known (a folder the archive has no entry for)
    // A folder: its rows are the next ones up to this index (exclusive); a file: its own index + 1.
    std::uint32_t end = 0;
    // Not a member but a row that says some are left out (`more` of them, in the
    // folder it ends; nothing else of it is set).
    std::uint32_t more = 0;
};

struct Tree {
    // Depth first. In a folder the folders come first, then the files, each
    // kind by name (compareNames); equal names stay in the archive's order.
    // Where a folder has more than `maxRows` allows a row at its end says how
    // many are left out (Row::more).
    std::vector<Row> rows;
    std::uint64_t files = 0; // in the archive, whether a row was made of them or not
    std::uint64_t folders = 0; // ... those the archive has no entry for too
    std::uint64_t bytes = 0; // unpacked: all the files together
    std::size_t hidden = 0; // members left out for `maxRows`
    bool anyLocked = false;
};

// At most `maxRows` rows of members (and those saying that some are left out).
// The ones that get a row are chosen level by level from the top, so the
// depths of the biggest folders go and every folder at the top stays. The
// counts are of all.
Tree build(const std::vector<archiveproto::Member>& members, std::size_t maxRows);

// The deepest level of rows (Row::depth) to show with the folders above it
// open, so that no more than `limit` rows show, but at least those at the top
// level: a folder is open when its depth is less than this.
std::uint32_t openDepth(const Tree& tree, std::size_t limit);

// Names as the file list orders them: by the user's language (pinyin for
// Chinese), letters without regard to case, a run of digits by its number
// (file2 before file10). Negative or positive: zero only for the same name.
int compareNames(std::string_view a, std::string_view b);

// Breadth-first scan of a folder on disk for directory-tree preview (#843).
// Never descends into reparse points (junctions / symlinks) or cloud-only
// folders, and stops cleanly on entry cap, depth cap, timeout, or `stale()`.
struct FolderScanOptions {
    std::size_t maxEntries = 5000;
    std::size_t maxDepth = 8;
    std::chrono::milliseconds timeLimit {1200};
};
struct FolderScan {
    std::vector<archiveproto::Member> members;
    bool cutByTime = false;
    bool cutByCount = false;
    bool cutByDepth = false;
};
FolderScan listFolder(std::wstring_view root, const FolderScanOptions& options = {},
    const std::function<bool()>& stale = {});

} // namespace ws::archivetree
