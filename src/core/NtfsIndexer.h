#pragma once

#include "Crawler.h"
#include "FileIndex.h"
#include "Ntfs.h"

#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ws {

// Every name on an NTFS volume, read from its MFT and grouped by folder: the
// listing source for a Crawler sync of the volume. Several times faster than
// walking the folders, and sees each hard link of a file under its own name.
class MftTree {
public:
    // How far a read got: bytes of the MFT, of all.
    using Progress = std::function<void(std::uint64_t done, std::uint64_t total)>;

    // Reads the volume's MFT from `source` (the volume, or the index
    // service). Names go straight into the index's name storage (keep
    // interning on until the sync is done); the caller holds no lock.
    bool read(ntfs::RecordSource& source, FileIndex& index, std::stop_token stop, std::wstring* error = nullptr,
        const Progress& progress = {});

    // Crawler::Lister for one folder (Root::record).
    bool list(const FileIndex& index, const Crawler& crawler, const Crawler::Root& dir, DirListing& out) const;

    std::size_t nameCount() const noexcept { return m_folders.size() + m_files.size(); }

    // The record numbers of the folders that are directory links (symbolic
    // links, junctions, mount points: name surrogates), which the index
    // keeps without their contents (GitHub #350).
    const std::vector<std::uint32_t>& links() const noexcept { return m_links; }

private:
    struct Name {
        std::uint32_t parent; // record number of the folder
        std::uint32_t nameOffset; // in the index's name storage
        std::uint8_t flags; // EntryFlag: Directory, Hidden, Offline
        FileTime modified;
        FileSize size; // files: packed; kUnknownSize when the record did not say
        FileTime created = 0;
    };
    struct Folder {
        Name name;
        std::uint32_t record;
    };
    std::vector<Folder> m_folders; // sorted by parent
    std::vector<Name> m_files; // sorted by parent
    std::vector<std::uint32_t> m_links;
};

// How a read of an MFT straight into the index went.
struct MftIntoStats {
    std::size_t names = 0; // read, but NTFS's own
    std::size_t added = 0; // to the index
    std::size_t mostWaiting = 0; // read before their folder, at the most at a time
    std::size_t orphans = 0; // never found their folder (one not in use, or a loop)
};

// Reads a volume's MFT straight into the index, under `root` ("C:" at
// `rootPath`), which has nothing under it yet: a first build, or a drive new
// to the index. The crawl rules apply as a sync of MftTree's listings applies
// them. Each name goes in once its folder has (record numbers are given out
// again, so a folder can come after what it holds: those wait), and what an
// excluded folder holds is never stored. Far less memory than MftTree, which
// holds every name of the volume until its index is built, and nothing to
// compact after. Keep interning on (names are stored as with add()). The
// caller holds no lock and keeps compaction away. False when stopped or the
// MFT could not be read whole; what was read stays (a walk brings it in
// line). `links`: the paths of the directory links on the volume (GitHub #350).
bool readMftInto(ntfs::RecordSource& source, FileIndex& index, const Crawler& crawler, EntryId root,
    std::wstring_view rootPath, std::stop_token stop, std::vector<std::wstring>& links, std::wstring* error = nullptr,
    const MftTree::Progress& progress = {}, MftIntoStats* stats = nullptr);

// Applies one volume's change journal records to the index, in order. Every
// step is idempotent, so replaying records the index already reflects (after
// a restart, or a read of the MFT) does no harm.
class UsnApplier {
public:
    // Told of the files of each batch once its write lock is let go:
    // `written`, those whose content changed (at the first record that says
    // so); `closed`, those their writer closed after writing them or giving
    // them their name (made, renamed or moved here): done with, to be read.
    using Written = std::function<void(std::span<const EntryId> written, std::span<const EntryId> closed)>;
    UsnApplier(FileIndex& index, const Crawler& crawler, std::string rootName, Written written = {}); // "C:"

    // Takes the index's write lock in small batches. Folders moved in from
    // outside the index are walked. The caller keeps compaction away meanwhile.
    // `recordChanges`: also records name/write changes for takeChanges() so
    // directory link aliases pointing onto this volume follow them without
    // opening a handle on the target folder (GitHub #532).
    void apply(std::span<const ntfs::UsnRecord> records, std::stop_token stop, bool recordChanges = false);

    // Where a replay has to start so nothing is lost: before the oldest
    // rename whose new name has not been seen yet, or else `next`.
    std::int64_t safePosition(std::int64_t next) const noexcept;

    // GitHub #350: the full paths of the directory links (or what may be
    // one: a folder with a reparse point) made or moved in since last asked.
    std::vector<std::wstring> takeLinks() { return std::exchange(m_links, {}); }
    // GitHub #532: changes recorded while apply(..., true) ran.
    std::vector<FsChange> takeChanges() { return std::exchange(m_changes, {}); }

    // Records whose folder the index does not hold (an excluded one, or one
    // never placed): their name is left out, and counted here, so that a
    // loss in the folder records shows in the log instead of passing silently.
    std::uint64_t takeUnplaced() { return std::exchange(m_unplaced, 0); }

private:
    struct OldName {
        std::uint32_t parent; // record number of the folder
        std::string name;
        std::int64_t usn;
    };
    struct Item; // one record, decoded

    void applyOne(const ntfs::UsnRecord& record, std::vector<Crawler::Root>& walks);
    void noteWritten(const ntfs::UsnRecord& record);
    void noteTime(const ntfs::UsnRecord& record);
    void readTimes(); // ... and sizes, of m_toRead, without the lock
    void remove(const Item& item);
    void move(const Item& item, const OldName* old, std::vector<Crawler::Root>& walks);
    void ensure(const Item& item, bool walk, std::vector<Crawler::Root>& walks, bool record = true);
    void add(EntryId parent, const Item& item, bool walk, std::vector<Crawler::Root>& walks, bool record = true);
    void updateFlags(const Item& item);
    // A record whose reasons were applied before, and whose create the index
    // no longer shows: placed again rather than taken as done.
    bool mayPlace(const Item& item, std::uint32_t reason);
    EntryId find(EntryId parent, std::string_view name);
    EntryId findItem(const Item& item);
    std::wstring childPath(EntryId parent, std::wstring_view name) const;
    // A file there is left out: the folder holds only the way to a kept one
    // (Crawler::holdsOnlyTheWay), as Win顺's data folder holds its plugins.
    bool holdsNoFiles(EntryId folder) const;
    std::uint8_t flagsFor(EntryId parent, const Item& item, const std::wstring& path) const;

    FileIndex& m_index;
    const Crawler& m_crawler;
    std::string m_rootName;
    EntryId m_root = kNoEntry; // looked up per batch: compaction renumbers it
    std::unordered_map<std::uint64_t, OldName> m_oldNames; // renames waiting for their new name, by file
    std::unordered_map<std::uint64_t, std::uint32_t> m_seen; // reasons applied in each file's open session
    Written m_onWritten;
    bool m_recordChanges = false;
    std::vector<std::wstring> m_links; // takeLinks()
    std::vector<FsChange> m_changes; // takeChanges()
    std::uint64_t m_unplaced = 0; // takeUnplaced()
    std::vector<EntryId> m_written; // of the current batch
    std::vector<EntryId> m_closed; // the same
    // Of the current batch: items whose times were set (copied or unpacked
    // files keep the original's), and files closed after being written (the
    // journal says nothing about sizes), to be read from the disk.
    std::vector<std::pair<EntryId, std::wstring>> m_toRead;
};

} // namespace ws
