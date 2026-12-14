#pragma once

#include "FileIndex.h"

#include <functional>
#include <limits>
#include <optional>
#include <vector>

namespace ws {

// Caller holds a read lock. This is an index estimate, never a disk walk:
// links and offline placeholders cannot trigger downloads or network I/O.
inline std::optional<std::uint64_t> indexedFolderSize(const FileIndex& index, EntryId folder,
    const std::function<bool()>& cancelled = {})
{
    if (folder >= index.slotCount() || index.scan(folder).isDeleted() || !index.scan(folder).isDir()) return {};
    std::vector<EntryId> pending;
    if (const EntryId first = index.entry(folder).firstChild(); first != kNoEntry) pending.push_back(first);
    std::uint64_t bytes = 0;
    std::size_t visited = 0;
    bool anyKnown = false;
    bool anyUnknown = false;
    while (!pending.empty()) {
        if (cancelled && cancelled()) return {};
        const EntryId id = pending.back();
        pending.pop_back();
        if (id >= index.slotCount() || ++visited > index.slotCount()) return {}; // damaged links cannot loop
        const Entry entry = index.entry(id); // the whole of it: a walk down the folders reads their lists
        if (entry.nextSibling != kNoEntry) pending.push_back(entry.nextSibling);
        if (entry.isDeleted()) continue;
        if (entry.isDir()) {
            if (entry.firstChild() != kNoEntry) pending.push_back(entry.firstChild());
        } else {
            // A file the index has no size for (written since and still open,
            // or one that could not be read) is left out: on a disk in use there
            // is always one somewhere, and the whole folder would go unknown
            // (Total Commander's sizes over the Everything interface, GitHub #364).
            const FileSize size = index.size(id);
            if (size == kUnknownSize) {
                anyUnknown = true;
                continue;
            }
            anyKnown = true;
            const auto value = unpackSize(size);
            if (value > std::numeric_limits<std::uint64_t>::max() - bytes) return {};
            bytes += value;
        }
    }
    if (anyUnknown && !anyKnown) return {}; // nothing known is not empty
    return bytes;
}

// The same estimate for every folder of the index at once, by EntryId and
// packed as a file's size is (packSize; kUnknownSize where none is known):
// for sorting by size (GitHub #701), where walking each matched folder would
// walk its subfolders again for every folder above them. One pass over the
// entries adds each file into its folder, then each folder, its subfolders
// first, into the one it is in. Caller holds a read lock.
inline std::vector<FileSize> indexedFolderSizes(const FileIndex& index)
{
    constexpr std::uint8_t kKnown = 1, kUnknown = 2;
    const std::size_t count = index.slotCount();
    std::vector<std::uint64_t> bytes(count);
    std::vector<std::uint32_t> subfolders(count); // not yet added into their folder
    std::vector<std::uint8_t> seen(count);
    for (std::size_t id = 0; id < count; ++id) {
        const EntryScan& e = index.scan(static_cast<EntryId>(id));
        if (e.isDeleted() || e.parent >= count)
            continue;
        if (e.isDir()) {
            ++subfolders[e.parent];
        } else if (const FileSize size = index.size(static_cast<EntryId>(id)); size != kUnknownSize) {
            bytes[e.parent] += unpackSize(size);
            seen[e.parent] |= kKnown;
        } else {
            seen[e.parent] |= kUnknown;
        }
    }
    std::vector<EntryId> ready;
    for (std::size_t id = 0; id < count; ++id) {
        const EntryScan& e = index.scan(static_cast<EntryId>(id));
        if (e.isDir() && !e.isDeleted() && subfolders[id] == 0)
            ready.push_back(static_cast<EntryId>(id));
    }
    std::vector<FileSize> sizes(count, kUnknownSize);
    while (!ready.empty()) {
        const EntryId id = ready.back();
        ready.pop_back();
        if (seen[id] != kUnknown)
            sizes[id] = packSize(bytes[id]);
        const EntryScan& e = index.scan(id);
        if (e.isDeleted() || e.parent >= count)
            continue;
        bytes[e.parent] += bytes[id];
        seen[e.parent] |= seen[id];
        if (--subfolders[e.parent] == 0)
            ready.push_back(e.parent);
    }
    return sizes;
}

} // namespace ws
