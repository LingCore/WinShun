#pragma once

#include "ChangeWatcher.h"
#include "FileIndex.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ws {

// What to skip and what to rank lower while indexing.
//   *Paths: absolute folder paths without a trailing backslash.
//   *Names: a folder name matched at any depth, or a short tail such as
//           ".svn\pristine" (that folder inside any ".svn").
//   keptPaths: folders inside an excluded path that are indexed all the same
//           (GitHub #406: the plugins in Win顺's own data folder). The excluded
//           folders on the way to one hold nothing else in the index. Only
//           while one excluded path alone takes it in: an exclusion of the
//           user's around it (or of it) wins.
struct CrawlRules {
    std::vector<std::wstring> excludedPaths;
    std::vector<std::wstring> excludedNames;
    std::vector<std::wstring> lowPriorityPaths;
    std::vector<std::wstring> lowPriorityNames;
    std::vector<std::wstring> keptPaths;

    bool operator==(const CrawlRules&) const = default;
};

// The folders Win顺 leaves out of the index on its own, whatever 不搜索的
// 文件夹 lists (Settings::ownFolders): its data folder (search history,
// clipboard, logs and the index, written all the time) and, moved elsewhere,
// the index's. The plugins installed in the data folder are indexed all the
// same (GitHub #406). As the index names them; empty: none.
// Asked for (Settings::searchOwnData, GitHub #714), the data folder's names
// are indexed; its files are still not read for words (UnderOwn).
struct OwnFolders {
    std::wstring data;
    std::wstring index; // moved out of data
    std::wstring plugins; // in data, indexed
    // Whether it is left out: in data (not in plugins), or in index. Asked for
    // by name, such a folder is walked on the disk (Launcher).
    [[nodiscard]] bool holds(std::wstring_view path) const;
    bool operator==(const OwnFolders&) const = default;
};

struct VolumeInfo {
    std::wstring root; // "C:"
    std::uint32_t serial = 0;
    bool ntfs = false;

    bool operator==(const VolumeInfo&) const = default;
};

struct UnreadyVolume {
    std::wstring root; // "D:"
    unsigned long error = 0; // GetLastError() from GetVolumeInformationW

    bool operator==(const UnreadyVolume&) const = default;
};

// How far a volume's NTFS change journal has been applied to the index.
struct JournalPosition {
    std::uint64_t journalId = 0; // 0: the volume is not followed through its journal
    std::int64_t usn = 0; // the first record not applied yet

    bool operator==(const JournalPosition&) const = default;
};

// Inputs to isExternalVolume(), split out so every combination of drive type,
// bus/media and system-disk placement can be tested without hardware.
struct VolumeExternalFacts {
    unsigned int driveType = 0; // DRIVE_FIXED, DRIVE_REMOVABLE, ...
    bool onSystemDisk = false; // Windows' system volume, or another partition on its physical disk
    bool removableBusOrMedia = false; // USB / FireWire bus, or driver reports RemovableMedia
};
bool classifyExternalVolume(const VolumeExternalFacts& facts) noexcept;

// Tri-state locality used by listLocalVolumes(): Unknown means the volume looks
// USB/removable, yet its physical disk extents could not be queried yet (e.g. a
// second partition on a Windows To Go USB disk still mounting at login).
// listLocalVolumes() probes readiness and records Unknown+unready volumes for
// retry rather than silently dropping them as external.
enum class VolumeLocality { Local, External, Unknown };
struct VolumeLocalityFacts {
    unsigned int driveType = 0;
    bool sameLetterAsSystem = false;
    std::optional<bool> samePhysicalDiskAsSystem; // nullopt when extents could not be queried yet
    bool removableBusOrMedia = false;
    bool portableOs = false;
};
VolumeLocality classifyVolumeLocality(const VolumeLocalityFacts& facts) noexcept;

// Whether `root` ("C:") is the volume Windows runs from, or another partition
// on the same physical disk (e.g. a Windows To Go drive).
bool isSystemDiskVolume(std::wstring_view root);

// Whether Windows reports running as a Portable Operating System (Windows To Go):
// HKLM\SYSTEM\CurrentControlSet\Control\PortableOperatingSystem != 0.
bool isPortableOperatingSystem();

// A volume on a disk that is carried around: what Windows calls removable
// (USB sticks, memory cards), and disks that say "fixed" but hang on USB or
// FireWire (external hard disks, fast USB sticks: GitHub #266). Never one
// on the disk Windows runs from (Windows To Go, a tablet's own storage).
// "包括 U 盘和移动硬盘" decides about them (Settings::includeRemovableDrives).
// For tests on a machine without one: WINSHUN_EXTERNAL=E:,F: counts those.
bool isExternalVolume(std::wstring_view root);

// Local volumes worth indexing (fixed disks, optionally external ones:
// isExternalVolume). Drives in `untouched` are left out without being looked
// at: they may be in the middle of being ejected.
// Unset: all eligible disks. An empty selection means no local disks.
bool volumeSelected(std::wstring_view root, const std::optional<std::vector<std::wstring>>& selected);
std::vector<VolumeInfo> listLocalVolumes(bool includeRemovable, const std::vector<std::wstring>& untouched = {},
    const std::optional<std::vector<std::wstring>>& selected = {}, std::vector<UnreadyVolume>* unready = nullptr);
// Whether `root` ("D:") is mounted and ready to report its volume info now.
// For tests: WINSHUN_UNREADY=D:,E: treats those letters as not ready yet.
bool volumeReadyNow(std::wstring_view root);
bool driveLetterExists(std::wstring_view root); // "E:"
// A junction/symlink/mount point on the way to `path`, after `ancestor`.
// Cloud placeholders are not directory links. No link is followed while probing.
bool hasDirectoryLink(std::wstring_view path, std::wstring_view ancestor = {});
// Where the directory link (symbolic link or junction) at `path` leads, as
// its reparse data says, without following it or asking a server: a full
// path ("D:\data", "\\nas\share\x"), or "\\?\Volume{…}\x" for a volume
// without a drive letter. Empty for anything else, or when it cannot be read.
std::wstring directoryLinkTarget(std::wstring_view path);

// Which disk a volume is on, and whether it is a hard disk.
struct VolumePlacement {
    std::uint32_t disk = ~0u; // unknown, or a volume across several disks
    bool seeks = true; // a hard disk, or not known not to be
};
VolumePlacement placementOf(std::wstring_view root); // "E:"

// `which` of `volumes` (indexes into it) in groups that are read at the same
// time: the volumes of one disk together, one after another. On a hard disk,
// reading two at once would make its heads seek back and forth between them;
// on an SSD it is no faster (they share the disk's speed), and each volume
// would wait longer for its first records. Volumes whose disk is not known
// (one across several disks) are read in turn, but those known not to seek,
// each on its own.
std::vector<std::vector<std::size_t>> readingGroups(
    const std::vector<VolumeInfo>& volumes, const std::vector<std::size_t>& which);

// Drops the folders `rules` exclude (only its excluded paths and names are
// used) from the index, wherever they are: for rules added since it was
// built. Caller holds index.writeLock(). Returns the entries removed.
std::size_t removeExcluded(FileIndex& index, const CrawlRules& rules);

// The children of one folder, read from the disk or the MFT without holding
// the index lock. Names live in two buffers reused for every folder.
struct DirListing {
    static constexpr std::uint32_t kNotStored = 0xFFFF'FFFF;
    struct Item {
        std::uint32_t offset;
        std::uint16_t length;
        std::uint8_t flags;
        bool descend;
        std::uint32_t wideOffset; // UTF-16 name, only kept for folders we descend into
        std::uint32_t wideLength;
        std::uint32_t record; // NTFS file record number, 0 when unknown
        FileTime modified;
        FileSize size; // packed; kUnknownSize for a folder, or when not read
        FileTime created = 0;
        // Where the index's name storage has the name already (FileIndex::storeName),
        // as a listing of the MFT: a new entry takes it without storing it again.
        std::uint32_t stored = kNotStored;
    };
    std::string names;
    std::wstring wideNames;
    std::vector<Item> items;
    std::wstring scratchPath; // a child's full path, while checking the rules
    std::vector<std::uint64_t> readBuffer; // raw directory reads
    // The directory links (junctions, symbolic links, mount folders) among the
    // children read from the disk, not gone into: their full paths (GitHub #364).
    std::vector<std::wstring> links;

    void clear()
    {
        names.clear();
        wideNames.clear();
        items.clear();
        links.clear();
    }
    std::string_view name(const Item& item) const { return {names.data() + item.offset, item.length}; }
    std::wstring_view wideName(const Item& item) const { return {wideNames.data() + item.wideOffset, item.wideLength}; }
};

// Walks directory trees on a small thread pool and brings a FileIndex in line
// with the disk (or with another source of folder listings, such as the MFT).
class Crawler {
public:
    struct Root {
        EntryId id = kNoEntry;
        std::wstring path; // "C:" or "C:\dir"
        std::uint8_t inheritedFlags = 0;
        EntryId volume = kNoEntry; // set: register subfolders' record numbers with this volume root
        std::uint32_t record = 0; // this folder's NTFS record number, 0 when unknown
    };

    // Reads one folder's children into `out`. Returns false when the folder
    // cannot be read: the index then keeps what it has for it.
    using Lister = std::function<bool(const Root& dir, DirListing& out)>;

    explicit Crawler(CrawlRules rules);

    // Reconciles everything below `roots` with the disk: adds new items,
    // removes vanished ones and refreshes flags, in place. On an empty index
    // this is simply a full crawl. Returns false when stopped early.
    // `list` replaces reading the disk (it must be safe to call on `threads` threads).
    bool sync(FileIndex& index, std::vector<Root> roots, int threads, bool lowPriority, std::stop_token stop,
        const Lister& list = {}) const;

    // The same, but what is gone from the disk is only collected in
    // `deferRemovals`, not removed: a network share that drops out halfway
    // (or comes back empty for a moment) must not cost the index its items.
    // The caller removes them once it trusts the whole pass.
    struct SyncStats {
        std::size_t listed = 0; // folders read
        std::size_t failed = 0; // folders that could not be read (left as they were)
        std::size_t items = 0; // in the folders read
        // The directory links met on the way, not gone into (GitHub #364: a
        // walk finds them as reading the MFT does, GitHub #350).
        std::vector<std::wstring> links;
        // When set by the caller before sync(), records existing files whose
        // size or modified time changed (or was unknown) and newly added files,
        // with zero extra disk probes, for ContentIndex::markChanged().
        bool trackContent = false;
        std::vector<EntryId> changedFiles;
        std::vector<EntryId> addedFiles;
    };
    // Lets fewer of the `threads` work at a time, as the pass goes
    // (share::Width). A thread enters before it takes a folder (false: the
    // pass is stopped) and leaves after it, saying how many items the folder
    // had, or nothing when there was none left to take. Before it takes one:
    // let in one at a time, the threads read the folders in the order one
    // thread does (a folder's subfolders right after it), not each holding
    // a folder taken long before its turn.
    struct Gate {
        std::function<bool(std::stop_token)> enter;
        std::function<void(std::optional<std::size_t> items)> leave;
    };
    bool sync(FileIndex& index, std::vector<Root> roots, int threads, bool lowPriority, std::stop_token stop,
        const Lister& list, std::vector<EntryId>* deferRemovals, SyncStats* stats, const Gate* gate = nullptr) const;

    // Reads a folder from the disk (or a share), with each child's record number.
    bool listDirectory(const Root& dir, DirListing& out) const;

    // Appends one child of `dir` to `out`, applying the rules to folders:
    // excluded ones are left out, the others get their priority flags.
    // `wideName` is only needed for folders.
    void addToListing(DirListing& out, const Root& dir, std::string_view name, std::wstring_view wideName,
        std::uint8_t flags, bool descend, std::uint32_t record, FileTime modified, FileSize size = kUnknownSize,
        FileTime created = 0) const;

    bool isExcludedDir(std::wstring_view fullPath, std::wstring_view name) const;
    bool isExcludedPath(std::wstring_view fullPath) const; // the path or one of its ancestors
    std::uint8_t dirPriorityFlags(std::wstring_view fullPath, std::wstring_view name) const;
    // Ranked low by a rule (node_modules, AppData, a program folder...), not
    // only for its leading dot, which dirPriorityFlags takes as well.
    bool isToolFolder(std::wstring_view fullPath, std::wstring_view name) const;

    // An excluded folder on the way to a kept one (CrawlRules::keptPaths),
    // or one between the two: in the index, it holds only the way there.
    bool holdsOnlyTheWay(std::wstring_view folder) const;
    // Whether a folder of that name (its last part) may be one: spares
    // building the path of every folder a file is made in.
    bool mayHoldOnlyTheWay(std::wstring_view name) const;
    // The kept folders that count (keptPaths no other exclusion takes in).
    const std::vector<std::wstring>& keptFolders() const noexcept { return m_kept; }

    static std::uint8_t attributeFlags(unsigned long attributes) noexcept;
    static bool shouldDescend(unsigned long attributes, unsigned long reparseTag) noexcept;
    // A junction, symbolic link or mount folder: a folder standing for another
    // (not a cloud placeholder, which is a reparse point too).
    static bool isDirectoryLink(unsigned long attributes, unsigned long reparseTag) noexcept;

    const CrawlRules& rules() const noexcept { return m_rules; }

private:
    CrawlRules m_rules;
    std::vector<std::wstring> m_kept; // see keptFolders()
    std::vector<std::wstring> m_ways; // see holdsOnlyTheWay()
};

// A file or folder as it is on disk now.
struct PathProbe {
    unsigned long attributes = 0xFFFF'FFFF; // INVALID_FILE_ATTRIBUTES: not there
    unsigned long reparseTag = 0;
    FileTime modified = 0;
    FileSize size = kUnknownSize; // a file's, packed
    FileTime created = 0;
};
PathProbe probePath(const std::wstring& path);

// Content-index notifications collected during applyChanges(), handed to
// ContentIndex::markChanged() after all FileIndex / IndexService locks are
// released. When `watchWrites` is set, Modified events on entries it rejects
// are skipped without probing the disk.
struct ChangeNotification {
    std::function<bool(const FileIndex&, const EntryScan&)> watchWrites;
    std::vector<EntryId> written;
    std::vector<EntryId> closed;
};

// Applies what a ChangeWatcher reported, a batch per write lock. New folders
// are walked with `list` (the disk when empty). The caller keeps compaction
// out meanwhile: new folders are walked by their entry ids. The directory
// links made go into `links`, when given (GitHub #364).
void applyChanges(FileIndex& index, const std::vector<FsChange>& changes, const Crawler& crawler, std::stop_token stop,
    const Crawler::Lister& list = {}, std::vector<std::wstring>* links = nullptr, ChangeNotification* notify = nullptr);

} // namespace ws
