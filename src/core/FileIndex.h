#pragma once

#include <QString>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ws {

struct SearchAccel;

using EntryId = std::uint32_t;
inline constexpr EntryId kNoEntry = 0xFFFF'FFFFu;

namespace EntryFlag {
inline constexpr std::uint8_t Directory = 0x01;
inline constexpr std::uint8_t Deleted = 0x02;
inline constexpr std::uint8_t Root = 0x04;
inline constexpr std::uint8_t LowPriority = 0x08; // under system/program/tooling folders
inline constexpr std::uint8_t Hidden = 0x10;
// A cloud placeholder: reading would download it. On a folder, also a reparse
// point (a link to another folder): what is in it is not told by its children
// here (Crawler::attributeFlags).
inline constexpr std::uint8_t Offline = 0x20;
inline constexpr std::uint8_t Han = 0x40; // the name has Chinese characters (tried as pinyin); set by the index
inline constexpr std::uint8_t Remote = 0x80; // on a network share (a root named "\\host\share")
inline constexpr std::uint8_t Persistent = Directory | Root | LowPriority | Hidden | Offline | Remote;
inline constexpr std::uint8_t Inherited = LowPriority | Hidden | Remote;
} // namespace EntryFlag

// One file or folder. Children form a sibling list, newest first. Taking a
// child out of it needs the one before: found by walking a small folder;
// a big one has a table of its children that knows (see ChildTable).
// The name's length and that of its extension are kept with the name (see
// FileIndex::name). A value: the index keeps it in two parts (EntryScan,
// EntryLinks) and puts one together when asked (FileIndex::entry).
#pragma pack(push, 1)
struct Entry {
    EntryId parent = kNoEntry;
    // A directory's first child or a file's packed size: files have no
    // children and directories have no size. Shared without a union, so
    // traversal can safely ask firstChild() of either kind.
    std::uint32_t childOrSize = kNoEntry;
    EntryId nextSibling = kNoEntry;
    std::uint32_t nameOffset = 0; // in the index's name storage
    std::uint8_t flags = 0;

    bool isDir() const noexcept { return flags & EntryFlag::Directory; }
    bool isDeleted() const noexcept { return flags & EntryFlag::Deleted; }
    EntryId firstChild() const noexcept { return isDir() ? childOrSize : kNoEntry; }
};

// The part of an entry a search reads: where its name is, the folder it is
// in, what it is. Kept apart from the rest and packed (unaligned reads cost
// nothing on x64): a pass over the index goes through nine bytes an entry,
// and the eight of the other part stay where they are, on the disk if
// Windows took them there. What takes this part takes a whole Entry as well.
struct EntryScan {
    std::uint32_t nameOffset = 0; // in the index's name storage
    EntryId parent = kNoEntry;
    std::uint8_t flags = 0;

    constexpr EntryScan() noexcept = default;
    constexpr EntryScan(std::uint32_t name, EntryId in, std::uint8_t is) noexcept
        : nameOffset(name)
        , parent(in)
        , flags(is)
    {
    }
    constexpr EntryScan(const Entry& e) noexcept // NOLINT(google-explicit-constructor): see above
        : nameOffset(e.nameOffset)
        , parent(e.parent)
        , flags(e.flags)
    {
    }
    bool isDir() const noexcept { return flags & EntryFlag::Directory; }
    bool isDeleted() const noexcept { return flags & EntryFlag::Deleted; }
};

// The other part: a folder's list of children, a file's size. Read by
// whoever walks a folder or asks how large a file is.
struct EntryLinks {
    std::uint32_t childOrSize = kNoEntry; // Entry::childOrSize
    EntryId nextSibling = kNoEntry;
};
#pragma pack(pop)
static_assert(sizeof(EntryScan) == 9 && sizeof(EntryLinks) == 8, "keep the entries compact: there is one per file and folder");

// When a file or folder was last written: seconds since 1970 (UTC), 0 when
// not known. Good until 2106.
using FileTime = std::uint32_t;

// A time to sort by or to show: one before 1980 is none. Archives, package
// managers and copies from systems that knew no time leave 1970-01-01 (Unix
// time 0) or 1980-01-01 (the DOS epoch, a day either way in local time).
inline constexpr FileTime kFirstKnownTime = 315'619'200; // 1980-01-02 00:00 UTC
constexpr FileTime knownTime(FileTime time) noexcept { return time < kFirstKnownTime ? 0 : time; }

// Later than this is a clock gone wrong (a camera's, another computer's, an
// installer's 2076), not new work: a day from now, taken once per search.
inline FileTime trustedUntil() noexcept
{
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return static_cast<FileTime>(std::clamp<std::int64_t>(now + 86'400, 0, 0xFFFF'FFFF));
}

// A time to order by: none (0, last both ways) when not known or later than
// `until`. Such a file still shows its own date; it is just not "the newest".
constexpr FileTime sortTime(FileTime time, FileTime until) noexcept
{
    const FileTime known = knownTime(time);
    return known > until ? 0 : known;
}

// A file's size, packed into 32 bits: the bits of the size as a float. Exact
// up to 16 MB, within a hundred-thousandth above (a list says "1.2 GB", a
// filter asks for "over 100 MB": neither needs the byte). Packed so, sizes
// compare as the unsigned integers they are (a sort by size never unpacks),
// and a column of them costs 4 bytes an entry. kUnknownSize (no float a size
// packs to) is a file whose size was never read: a snapshot from before
// sizes were kept, a folder.
using FileSize = std::uint32_t;
inline constexpr FileSize kUnknownSize = 0xFFFF'FFFFu;
inline FileSize packSize(std::uint64_t bytes) noexcept
{
    return std::bit_cast<FileSize>(static_cast<float>(bytes));
}
inline std::uint64_t unpackSize(FileSize packed) noexcept
{
    if (packed == kUnknownSize)
        return 0;
    const float f = std::bit_cast<float>(packed);
    // In double: a float's integer is exact there, and the half added does
    // not round it up (16777215 + 0.5f is 16777216 as a float).
    return f <= 0 ? 0 : static_cast<std::uint64_t>(static_cast<double>(f) + 0.5);
}

// Bounds an entry must fit besides its name: the search panel's filters, and
// size: / dm: typed in the query (Query.h). A bound on the time leaves out
// entries whose time is not known (knownTime); a bound on the size leaves
// out folders and files whose size is not known. `folders`: under one of
// them (sorted ids); empty: anywhere.
struct EntryFilter {
    FileTime after = 0; // written at or after this (0: no bound)
    FileTime before = 0; // ... and before this (0: none)
    FileSize minSize = 0; // packed: at least this
    FileSize maxSize = kUnknownSize; // ... and at most this (kUnknownSize: none)
    std::vector<EntryId> folders;
    // Only what lies directly in this folder, not deeper ("this level only"
    // of a folder's window); kNoEntry: no such bound. A folder that is not in
    // the index is kNoEntry - 1, which no entry has as its parent.
    EntryId directIn = kNoEntry;
    bool requireKnownSize = false; // size:>=0 includes empty files but excludes folders and unknown sizes

    bool byTime() const noexcept { return after != 0 || before != 0; }
    bool bySize() const noexcept { return requireKnownSize || minSize != 0 || maxSize != kUnknownSize; }
    bool any() const noexcept { return byTime() || bySize() || !folders.empty() || directIn != kNoEntry; }
    // Both filters at once: the narrower bounds.
    void merge(const EntryFilter& other)
    {
        after = std::max(after, other.after);
        before = before == 0 ? other.before : other.before == 0 ? before : std::min(before, other.before);
        minSize = std::max(minSize, other.minSize);
        maxSize = std::min(maxSize, other.maxSize);
        requireKnownSize = requireKnownSize || other.requireKnownSize;
        for (const EntryId f : other.folders)
            folders.push_back(f);
        if (other.directIn != kNoEntry)
            directIn = other.directIn;
    }
    // Whether an entry with these fits (folders aside); for a folder entry
    // the size is kUnknownSize.
    bool fits(FileTime modified, FileSize size, bool isDir) const noexcept
    {
        if (byTime()) {
            const FileTime known = knownTime(modified);
            if (known == 0 || known < after || (before != 0 && known >= before))
                return false;
        }
        if (bySize() && (isDir || size == kUnknownSize || size < minSize || size > maxSize))
            return false;
        return true;
    }
    friend bool operator==(const EntryFilter&, const EntryFilter&) = default;
};

// A FILETIME's count (100-nanosecond intervals since 1601) as a FileTime.
constexpr FileTime fileTimeOf(std::int64_t ticks) noexcept
{
    constexpr std::int64_t kTicksPerSecond = 10'000'000;
    constexpr std::int64_t kSeconds1601To1970 = 11'644'473'600;
    const std::int64_t seconds = ticks / kTicksPerSecond - kSeconds1601To1970;
    return seconds <= 0 ? 0 : seconds >= 0xFFFF'FFFF ? 0xFFFF'FFFF : static_cast<FileTime>(seconds);
}

// Folder entries by NTFS file record number (open addressing). Record 0 is
// the MFT itself, never a folder, so it marks empty slots.
class RecordTable {
public:
    EntryId find(std::uint32_t record) const noexcept;
    void set(std::uint32_t record, EntryId id);
    void erase(std::uint32_t record) noexcept;
    std::size_t size() const noexcept { return m_count; }
    std::size_t capacity() const noexcept { return m_slots.capacity(); }
    template <typename F> void forEach(F&& f) const
    {
        for (const Slot& s : m_slots) {
            if (s.record != 0)
                f(s.record, s.id);
        }
    }
    // Replaces every id with map(id); entries mapped to kNoEntry are dropped.
    template <typename F> void remap(F&& map)
    {
        std::vector<Slot> old;
        old.swap(m_slots);
        m_count = 0;
        for (const Slot& s : old) {
            const EntryId id = s.record != 0 ? map(s.id) : kNoEntry;
            if (id != kNoEntry)
                set(s.record, id);
        }
    }

private:
    struct Slot {
        std::uint32_t record = 0;
        EntryId id = kNoEntry;
    };
    std::size_t home(std::uint32_t record) const noexcept;
    std::vector<Slot> m_slots;
    std::size_t m_count = 0;
};

// In-memory index of every file and folder name on the indexed volumes.
//
// Storage is chunked (entries and names) so growth never copies the whole
// index and peak memory stays close to the live size. Names are WTF-8.
//
// Thread safety: callers hold readLock() while reading and writeLock() while
// mutating. Searches take the read lock for a few milliseconds; writers
// (crawler, change watcher) take the write lock in small batches. Whoever
// reads for long takes longReadLock() instead.
class FileIndex {
public:
    static constexpr std::size_t kChunkBits = 16;
    static constexpr std::size_t kChunkSize = std::size_t {1} << kChunkBits;
    static constexpr std::size_t kNameChunkBits = 18;
    static constexpr std::size_t kNameChunkSize = std::size_t {1} << kNameChunkBits;

    // Large indexes spill new chunks into temporary mapped files. The budget
    // limits private chunk allocations, not the OS-managed file cache.
    static std::size_t defaultPrivateBudget() noexcept;
    explicit FileIndex(std::size_t privateBudget = defaultPrivateBudget());
    ~FileIndex();
    FileIndex(const FileIndex&) = delete;
    FileIndex& operator=(const FileIndex&) = delete;

    [[nodiscard]] std::shared_lock<std::shared_mutex> readLock() const { return std::shared_lock(m_mutex); }
    // The same if it can be had at once (owns_lock()), else none: for a look that may skip a turn.
    [[nodiscard]] std::shared_lock<std::shared_mutex> tryReadLock() const { return std::shared_lock(m_mutex, std::try_to_lock); }
    [[nodiscard]] std::unique_lock<std::shared_mutex> writeLock()
    {
        const std::lock_guard gate(m_writerGate);
        std::unique_lock lock(m_mutex);
        m_writes.fetch_add(1, std::memory_order_release);
        return lock;
    }
    // How many times a writer has taken the lock: when it has moved, something
    // may have been added, removed, renamed or rewritten since it was last
    // looked at. Cheap and lock-free, for a list on screen to ask whether it
    // is worth searching again (Launcher's 自动刷新结果).
    std::uint64_t writeCount() const noexcept { return m_writes.load(std::memory_order_acquire); }
    // Finer-grained write versions for derived caches (not bumped by setModified;
    // topologyVersion and structureVersion are not bumped by setSize either).
    std::uint64_t topologyVersion() const noexcept { return m_topologyVersion.load(std::memory_order_acquire); }
    std::uint64_t structureVersion() const noexcept { return m_structureVersion.load(std::memory_order_acquire); }
    std::uint64_t sizeVersion() const noexcept { return m_sizeVersion.load(std::memory_order_acquire); }

    // The read lock, for reading long (saving the index, a pass over all of
    // it). Writers wait at their gate meanwhile, not on the lock: Windows'
    // shared mutex lets no reader past a waiting writer, so one waiting there
    // would hold up the searches until the long read ends. Long reads go
    // through the gate side by side.
    struct LongReadLock {
        std::shared_lock<std::shared_mutex> gate;
        std::shared_lock<std::shared_mutex> lock; // let go first
    };
    [[nodiscard]] LongReadLock longReadLock() const
    {
        std::shared_lock gate(m_writerGate);
        return {std::move(gate), std::shared_lock(m_mutex)};
    }

    // ---- read API -------------------------------------------------------
    std::size_t slotCount() const noexcept { return m_count; } // includes deleted slots
    std::size_t liveCount() const noexcept { return m_live.load(std::memory_order_relaxed); }

    // An entry, put together from its two parts: a value, not a place in the index.
    Entry entry(EntryId id) const noexcept
    {
        const EntryScan& s = scan(id);
        const EntryLinks& l = links(id);
        return {s.parent, l.childOrSize, l.nextSibling, s.nameOffset, s.flags};
    }
    // Only what a search reads of it (EntryScan): for a pass over the index
    // and what it calls for every entry, which then leave the other part alone.
    const EntryScan& scan(EntryId id) const noexcept { return m_scan[id >> kChunkBits][id & (kChunkSize - 1)]; }
    EntryId parent(EntryId id) const noexcept { return scan(id).parent; }
    std::string_view name(const EntryScan& e) const noexcept { return nameAt(e.nameOffset); }
    std::string_view name(EntryId id) const noexcept { return name(scan(id)); }

    // Sparse Windows Shell display names (desktop.ini LocalizedResourceName,
    // GitHub #743): only for folders whose Explorer display name differs from
    // their disk name. Sorted by EntryId; empty until populated (<10 KB even
    // with hundreds of localized folders).
    struct DisplayName {
        EntryId id = kNoEntry;
        std::string name; // WTF-8
        bool hasHan = false;
        friend bool operator==(const DisplayName&, const DisplayName&) = default;
    };
    bool hasDisplayNames() const noexcept { return !m_displayNames.empty(); }
    std::span<const DisplayName> displayNames() const noexcept { return m_displayNames; }
    const DisplayName* findDisplayName(EntryId id) const noexcept;
    std::string_view displayName(EntryId id) const noexcept;
    std::string_view displayNameOrName(EntryId id) const noexcept;

    // Sparse Windows Shell custom folder icons (desktop.ini IconResource /
    // IconFile+IconIndex, GitHub #780): only for local folders with a valid
    // custom icon spec ("<resolvedPath>,<index>"). Sorted by EntryId.
    struct FolderIcon {
        EntryId id = kNoEntry;
        std::string spec; // WTF-8, canonical "<modulePath>,<index>"
        friend bool operator==(const FolderIcon&, const FolderIcon&) = default;
    };
    bool hasFolderIcons() const noexcept { return !m_folderIcons.empty(); }
    std::span<const FolderIcon> folderIcons() const noexcept { return m_folderIcons; }
    const FolderIcon* findFolderIcon(EntryId id) const noexcept;
    std::string_view folderIcon(EntryId id) const noexcept;
    // Bytes after the last '.' of a file's name; 0 for folders and names without one.
    std::size_t extLength(const EntryScan& e) const noexcept { return e.isDir() ? 0 : nameExtLength(e.nameOffset); }
    // A file's name and its extLength, from one read of the record (for passes over every file).
    std::string_view fileName(const EntryScan& e, std::size_t& extLength) const noexcept
    {
        return nameWithExt(e.nameOffset, extLength);
    }
    std::string_view nameWithExt(std::uint32_t offset, std::size_t& extLength) const noexcept
    {
        const char* record = nameRecord(m_names, offset);
        const std::string_view name = storedName(record);
        extLength = static_cast<unsigned char>(name.data()[-1]) & 0x7Fu;
        return name;
    }
    std::string_view nameWithTraits(std::uint32_t offset, std::size_t& extLength, bool& hasHan) const noexcept
    {
        const char* record = nameRecord(m_names, offset);
        const std::string_view name = storedName(record);
        const auto traits = static_cast<unsigned char>(name.data()[-1]);
        extLength = traits & 0x7Fu;
        hasHan = (traits & 0x80u) != 0;
        return name;
    }
    // Kept apart from what name searches go through: only the matches have
    // theirs looked at.
    FileTime modified(EntryId id) const noexcept { return m_times[id >> kChunkBits][id & (kChunkSize - 1)]; }
    FileTime created(EntryId id) const noexcept { return m_created[id >> kChunkBits][id & (kChunkSize - 1)]; }
    // A file's size, packed (packSize); kUnknownSize for a folder, or a file
    // whose size was never read. Stored in the entry's unused child link.
    FileSize size(EntryId id) const noexcept { return scan(id).isDir() ? kUnknownSize : links(id).childOrSize; }

    // Bytes held, by part (for measuring). Caller holds a read lock.
    struct MemoryUse {
        std::size_t entries = 0;
        std::size_t times = 0;
        std::size_t sizes = 0;
        std::size_t names = 0; // name chunks allocated
        std::size_t nameBytes = 0; // ... of which used
        std::size_t folderRecords = 0;
        std::size_t childTables = 0;
        std::size_t intern = 0;
        std::size_t privateChunks = 0;
        std::size_t mappedFiles = 0;
        std::size_t hotMappedFiles = 0;
        std::size_t mappingFailures = 0;
    };
    MemoryUse memoryUse() const noexcept;
    // The big blocks the memoryUse() numbers are made of (entries, times,
    // names): address and size, so how much of them is in the working set
    // right now can be asked of Windows (memory::residentBytes). The rest
    // (tables on the general heap) is not in the list. Caller holds a read lock.
    std::vector<std::pair<const void*, std::size_t>> memoryBlocks() const;
    // Of those, the ones every name search goes through from end to end: the
    // EntryScan chunks and the names (nine bytes an entry and its name). To
    // read back ahead in large reads (PrefetchVirtualMemory) when they may
    // have gone to the disk. Caller holds a read lock.
    std::vector<std::pair<const void*, std::size_t>> searchBlocks() const;
    // Has Windows read back from the disk what of searchBlocks() went there,
    // in large reads side by side, instead of a page fault at a time under a
    // search's feet (GitHub #471); what is in memory costs next to nothing.
    // Not more than a quarter of the memory Windows has available. Returns
    // the bytes asked for (0: none). Caller holds a read lock.
    std::size_t prefetchSearch() const noexcept;

    // Warms what a search reads (searchBlocks) only for small, privately
    // held indexes after IdleTrim. Large mapped indexes stay demand-paged.
    // Caller holds a read lock.
    void warm() const noexcept;

    // Derived read caches (built lazily under readLock(), dropped by trimCaches() / compact()).
    std::shared_ptr<const std::vector<std::uint32_t>> cachedFolderRanks() const;
    std::shared_ptr<const std::vector<FileSize>> cachedFolderSizes() const;

    static constexpr std::size_t kAccelMaxSlots = 10'000'000;
    static constexpr std::size_t kAccelMaxTail = 8192;
    static constexpr std::size_t kAccelMaxMoved = 4096;
    bool accelEligible() const noexcept;
    bool hasSearchAccel() const noexcept { return m_hasAccel.load(std::memory_order_acquire); }
    std::mutex& accelBuildMutex() const noexcept { return m_accelBuildMutex; }
    std::shared_ptr<const SearchAccel> cachedSearchAccel(std::vector<EntryId>& movedOut, std::uint64_t& trimEpochOut) const;
    std::shared_ptr<const SearchAccel> installSearchAccel(
        std::shared_ptr<const SearchAccel> accel, std::uint64_t trimEpoch, std::vector<EntryId>& movedOut) const;
    std::shared_ptr<void> searchCache() const;
    void setSearchCache(std::shared_ptr<void> cache) const;
    void trimCaches() const noexcept;

    // The entries of a chunk, each put together as entry() does: for a pass
    // that reads all of an entry. One that reads what a search reads takes
    // scanChunk(), and leaves the other part alone.
    class Chunk {
    public:
        class iterator {
        public:
            using value_type = Entry;
            using difference_type = std::ptrdiff_t;
            iterator() noexcept = default;
            iterator(const Chunk* chunk, std::size_t at) noexcept
                : m_chunk(chunk)
                , m_at(at)
            {
            }
            Entry operator*() const noexcept { return (*m_chunk)[m_at]; }
            iterator& operator++() noexcept
            {
                ++m_at;
                return *this;
            }
            iterator operator++(int) noexcept
            {
                const iterator before = *this;
                ++m_at;
                return before;
            }
            bool operator==(const iterator&) const noexcept = default;

        private:
            const Chunk* m_chunk = nullptr;
            std::size_t m_at = 0;
        };
        Chunk(const EntryScan* scan, const EntryLinks* links, std::size_t size) noexcept
            : m_scan(scan)
            , m_links(links)
            , m_size(size)
        {
        }
        std::size_t size() const noexcept { return m_size; }
        Entry operator[](std::size_t i) const noexcept
        {
            return {m_scan[i].parent, m_links[i].childOrSize, m_links[i].nextSibling, m_scan[i].nameOffset, m_scan[i].flags};
        }
        iterator begin() const noexcept { return {this, 0}; }
        iterator end() const noexcept { return {this, m_size}; }

    private:
        const EntryScan* m_scan;
        const EntryLinks* m_links;
        std::size_t m_size;
    };
    std::size_t chunkCount() const noexcept { return m_scan.size(); }
    Chunk chunk(std::size_t index) const noexcept;
    std::span<const EntryScan> scanChunk(std::size_t index) const noexcept;
    const std::vector<EntryId>& roots() const noexcept { return m_roots; }

    // Names compare ignoring ASCII case, as NTFS does for most names.
    EntryId findChild(EntryId parent, std::string_view name, bool exactCase = false) const;
    EntryId findPath(std::wstring_view path) const; // "C:\dir\file.txt", "\\host\share\dir\file.txt"
    std::u16string path16(EntryId id) const;
    void appendPath16(EntryId id, std::u16string& out) const;
    QString path(EntryId id) const;
    std::wstring wpath(EntryId id) const;
    int depth(EntryId id) const noexcept;

    // ---- write API ------------------------------------------------------
    // Lookups for writers (caller holds writeLock()). A folder with very
    // many children gets a hash table of them on first use, so that changes
    // in it (thousands of files unpacked into one folder) cost O(1) each
    // instead of a walk through all its children. `exactCase` compares the
    // bytes; otherwise ASCII case is ignored.
    EntryId childForUpdate(EntryId parent, std::string_view name, bool exactCase);
    EntryId pathForUpdate(std::wstring_view path);

    EntryId addRoot(std::string_view name); // "C:", or a share's "\\host\share" (or a folder in it)
    EntryId add(EntryId parent, std::string_view name, std::uint8_t flags);
    // The same with a name already stored (storeName), for loading names
    // that are distinct already; a root when parent is kNoEntry.
    EntryId addStored(EntryId parent, std::uint32_t nameOffset, std::uint8_t flags);
    // While a whole index is being loaded or rebuilt and nothing else can see
    // it, per-entry live-count atomics and version bumps are batched into one
    // update at the end of the scope.
    class BulkAddScope
    {
    public:
        explicit BulkAddScope(FileIndex& index) noexcept : m_index(index) { ++m_index.m_bulkDepth; }
        BulkAddScope(const BulkAddScope&) = delete;
        BulkAddScope& operator=(const BulkAddScope&) = delete;
        ~BulkAddScope() { m_index.endBulk(); }

    private:
        FileIndex& m_index;
    };
    std::size_t remove(EntryId id); // removes the whole subtree; returns entries removed
    bool move(EntryId id, EntryId newParent, std::string_view newName);
    void setFlags(EntryId id, std::uint8_t flags);
    void setModified(EntryId id, FileTime time) noexcept { m_times[id >> kChunkBits][id & (kChunkSize - 1)] = time; }
    void setCreated(EntryId id, FileTime time) noexcept { m_created[id >> kChunkBits][id & (kChunkSize - 1)] = time; }
    void setSize(EntryId id, FileSize size) noexcept
    {
        if (!scan(id).isDir()) {
            EntryLinks& l = linksMut(id);
            if (l.childOrSize != size) {
                l.childOrSize = size;
                bumpSize();
            }
        }
    }

    // While interning is on, identical names share one copy (only a third of
    // the names on a typical disk are unique: index.js, __init__.py, ...).
    // It is switched on for bulk work (loading, crawling) and off afterwards
    // to free the lookup table; names added later are simply stored again.
    void setInterning(bool enabled);

    // Removed items keep their slot and name until this drops them. The live
    // entries are renumbered (in their old order), so every EntryId held
    // across the call is invalid afterwards. Not while interning is on.
    // `always` also runs it with nothing removed, to drop names that were
    // stored but never used. `renumbered` is handed the old -> new mapping
    // (kNoEntry for removed items; it never reorders) for ids kept elsewhere.
    // Returns the number of slots freed.
    using Renumber = std::function<EntryId(EntryId)>;
    std::size_t compact(bool always = false, const std::function<void(const Renumber&)>& renumbered = {});
    std::uint64_t generation() const noexcept { return m_generation.load(std::memory_order_acquire); } // +1 per compact()

    // Code that holds EntryIds outside the lock for a while (a content scan,
    // the content indexer) pins them: IndexService does not compact meanwhile.
    class IdPin {
    public:
        IdPin() noexcept = default;
        explicit IdPin(const FileIndex& index) noexcept
            : m_index(&index)
        {
            m_index->m_pins.fetch_add(1);
        }
        IdPin(IdPin&& other) noexcept
            : m_index(std::exchange(other.m_index, nullptr))
        {
        }
        IdPin& operator=(IdPin&& other) noexcept
        {
            if (this != &other) {
                reset();
                m_index = std::exchange(other.m_index, nullptr);
            }
            return *this;
        }
        ~IdPin() { reset(); }
        void reset() noexcept
        {
            if (m_index)
                std::exchange(m_index, nullptr)->m_pins.fetch_sub(1);
        }

    private:
        const FileIndex* m_index = nullptr;
    };
    // Pin while holding a lock, so no compaction can come in between.
    [[nodiscard]] IdPin pinIds() const noexcept { return IdPin(*this); }
    bool idsPinned() const noexcept { return m_pins.load() > 0; }

    // ---- files changed, for the content indexer --------------------------
    // The files added, removed, renamed or moved, or whose flags changed,
    // since the last call: all a content pass has to look at besides the
    // documents it knows are due (ContentIndexer::findWork), instead of every
    // file. Recorded from the first call on. Not `complete` when that cannot
    // be told: the first call, more than kMaxChanges of them, ids renumbered
    // by compact(), a folder moved onto another root; every file is looked at
    // then. Folders are never in it: what a content pass decides is per file.
    // The caller holds a read lock (writers record under the write lock); one
    // caller at a time.
    struct Changes {
        std::vector<EntryId> files; // ascending, each once
        bool complete = false;
        bool foldersMoved = false; // a path-based scope may have gained or lost descendants
    };
    Changes takeChanges();
    static constexpr std::size_t kMaxChanges = std::size_t {1} << 19; // 2 MB of ids

    // Name storage, for bulk readers that collect names before adding the
    // entries (the MFT reader). Offsets stay valid until compact().
    //
    // Each name is stored as its length (one byte below 128, else two: the
    // first with its top bit set), one byte with the length of its extension
    // as a file's (an extension of 128 bytes or more counts as none) and on
    // top whether it has Chinese characters, and its bytes; chunks end with
    // zero bytes. Every record takes 3 bytes at least. Entries refer
    // to where a name starts. Names longer than kMaxName bytes are cut.
    static constexpr std::size_t kMaxName = 0x7FFF;
    std::uint32_t storeName(std::string_view name);
    std::string_view nameAt(std::uint32_t offset) const noexcept { return storedName(nameRecord(m_names, offset)); }
    std::size_t nameExtLength(std::uint32_t offset) const noexcept { return nameTraits(offset) & 0x7F; }
    bool nameHasHan(std::uint32_t offset) const noexcept { return nameTraits(offset) & 0x80; }

    // The stored names, a chunk at a time (for a pass over them all, which
    // looks at each name once however many entries have it). Calls
    // f(offset, name) for every name stored in chunk `chunk` in order, also
    // those no entry has any more. Caller holds a read lock.
    std::size_t nameChunkCount() const noexcept { return m_names.size(); }
    const char* nameChunkData(std::size_t chunk) const noexcept { return m_names[chunk].get(); }
    static std::string_view storedNameView(const char* record) noexcept { return storedName(record); }
    template <typename F> void forEachName(std::size_t chunk, F&& f) const
    {
        const char* const base = m_names[chunk].get();
        const auto start = static_cast<std::uint32_t>(chunk << kNameChunkBits);
        std::size_t at = 0;
        while (at < kNameChunkSize && base[at] != 0) {
            const std::string_view name = storedName(base + at);
            f(start + static_cast<std::uint32_t>(at), name);
            at = static_cast<std::size_t>(name.data() + name.size() - base);
        }
    }
    template <typename F> void forEachNameWithTraits(std::size_t chunk, F&& f) const
    {
        const char* const base = m_names[chunk].get();
        const auto start = static_cast<std::uint32_t>(chunk << kNameChunkBits);
        std::size_t at = 0;
        while (at < kNameChunkSize && base[at] != 0) {
            const std::string_view name = storedName(base + at);
            const auto traits = static_cast<unsigned char>(name.data()[-1]);
            f(start + static_cast<std::uint32_t>(at), name, std::size_t {traits & 0x7Fu}, (traits & 0x80u) != 0);
            at = static_cast<std::size_t>(name.data() + name.size() - base);
        }
    }

    // ---- NTFS folder record numbers --------------------------------------
    // The change journal names a file's folder only by its record number in
    // the MFT, so folders on journaled volumes are registered here, one table
    // per volume root. Lookups ignore entries removed since.
    void setFolderRecord(EntryId root, std::uint32_t record, EntryId folder);
    EntryId folderByRecord(EntryId root, std::uint32_t record) const noexcept;
    void forgetFolderRecord(EntryId root, std::uint32_t record) noexcept;
    const RecordTable* folderRecords(EntryId root) const noexcept;

    // Replaces or updates the sparse folder display-name and icon tables
    // (caller holds writeLock()). Returns true when the table changed.
    bool setDisplayNames(std::vector<DisplayName> entries);
    void setDisplayName(EntryId id, std::string_view name);
    bool setFolderIcons(std::vector<FolderIcon> entries);
    void setFolderIcon(EntryId id, std::string_view spec);

private:
    unsigned char nameTraits(std::uint32_t offset) const noexcept
    {
        const char* p = nameRecord(m_names, offset);
        return static_cast<unsigned char>(p[static_cast<unsigned char>(p[0]) < 0x80 ? 1 : 2]);
    }
    static const char* nameRecord(const std::vector<std::shared_ptr<char[]>>& names, std::uint32_t offset) noexcept
    {
        return names[offset >> kNameChunkBits].get() + (offset & (kNameChunkSize - 1));
    }
    static std::string_view storedName(const char* record) noexcept
    {
        const auto first = static_cast<unsigned char>(record[0]);
        if (first < 0x80)
            return {record + 2, first};
        return {record + 3, (std::size_t {first & 0x7Fu} << 8) | static_cast<unsigned char>(record[1])};
    }

    // A folder's children by name: open addressing over their ids, by the
    // hash of the ASCII-folded name. Each also has the child before it in
    // the sibling list, so taking one out of a big folder walks nothing.
    struct ChildTable {
        std::vector<EntryId> buckets; // kNoEntry: empty
        std::vector<EntryId> previous; // parallel to buckets
        std::size_t count = 0;
    };
    static constexpr std::size_t kNoSlot = ~std::size_t {0};

    const EntryLinks& links(EntryId id) const noexcept { return m_links[id >> kChunkBits][id & (kChunkSize - 1)]; }
    EntryScan& scanMut(EntryId id) noexcept { return m_scan[id >> kChunkBits][id & (kChunkSize - 1)]; }
    EntryLinks& linksMut(EntryId id) noexcept { return m_links[id >> kChunkBits][id & (kChunkSize - 1)]; }
    template <typename Lookup> EntryId walkPath(std::wstring_view path, Lookup&& lookup) const;
    std::pair<EntryId, std::size_t> shareRootOf(std::wstring_view path) const;
    EntryId tableFind(const ChildTable& table, std::string_view name, bool exactCase) const noexcept;
    std::size_t tableSlot(const ChildTable& table, EntryId child) const noexcept; // kNoSlot: not in it
    void tableInsert(ChildTable& table, EntryId child, EntryId previous);
    void tableErase(ChildTable& table, EntryId child) noexcept;
    ChildTable& buildTable(EntryId parent);
    EntryId allocate();
    std::uint32_t appendName(std::string_view name);
    void internInsert(std::uint64_t slot, std::size_t hash) noexcept;
    void link(EntryId parent, EntryId child);
    void unlink(EntryId child);
    EntryId rootOf(EntryId id) const noexcept;
    void noteChanged(EntryId file)
    {
        if (!m_tracking || m_changesLost)
            return;
        if (m_changes.size() >= kMaxChanges)
            loseChanges();
        else
            m_changes.push_back(file);
    }
    void loseChanges() noexcept
    {
        m_changesLost = true;
        std::vector<EntryId>().swap(m_changes);
    }
    static void bumpVersion(std::atomic<std::uint64_t>& v) noexcept
    {
        v.store(v.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }
    void bumpTopology() noexcept
    {
        if (m_bulkDepth > 0)
            m_bulkTopology = true;
        else
            bumpVersion(m_topologyVersion);
    }
    void bumpStructure() noexcept
    {
        if (m_bulkDepth > 0)
            m_bulkStructure = true;
        else
            bumpVersion(m_structureVersion);
    }
    void bumpSize() noexcept
    {
        if (m_bulkDepth > 0)
            m_bulkSize = true;
        else
            bumpVersion(m_sizeVersion);
    }
    void endBulk() noexcept;
    void noteAccelMoved(EntryId id);

    mutable std::shared_mutex m_mutex;
    mutable std::shared_mutex m_writerGate; // see longReadLock()
    struct Storage;
    std::unique_ptr<Storage> m_storage;
    std::vector<std::shared_ptr<EntryScan[]>> m_scan; // an entry's two parts, a chunk of each
    std::vector<std::shared_ptr<EntryLinks[]>> m_links;
    std::vector<std::shared_ptr<FileTime[]>> m_times; // parallel to m_scan
    std::vector<std::shared_ptr<FileTime[]>> m_created;
    std::vector<std::shared_ptr<char[]>> m_names;
    std::size_t m_count = 0;
    std::size_t m_nameUsed = kNameChunkSize; // forces allocation on first use
    std::atomic<std::size_t> m_live {0};
    mutable std::atomic<int> m_pins {0};
    std::atomic<std::uint64_t> m_generation {0};
    std::atomic<std::uint64_t> m_writes {0}; // writeLock() taken, see writeCount()
    std::atomic<std::uint64_t> m_topologyVersion {0};
    std::atomic<std::uint64_t> m_structureVersion {0};
    std::atomic<std::uint64_t> m_sizeVersion {0};
    std::size_t m_bulkDepth = 0;
    std::size_t m_bulkLive = 0;
    bool m_bulkTopology = false;
    bool m_bulkStructure = false;
    bool m_bulkSize = false;
    std::vector<EntryId> m_roots;
    std::vector<std::uint64_t> m_intern; // open addressing: offset<<32 | length<<16 | hash tag; 0 = empty
    std::size_t m_internCount = 0;
    std::vector<std::pair<EntryId, RecordTable>> m_folderRecords; // by volume root
    std::vector<DisplayName> m_displayNames; // sorted by EntryId (GitHub #743)
    std::vector<FolderIcon> m_folderIcons; // sorted by EntryId (GitHub #780)
    std::unordered_map<EntryId, ChildTable> m_childTables; // by folder; compact() drops them all
    // takeChanges(): written under the write lock, taken under a read lock.
    std::vector<EntryId> m_changes;
    bool m_tracking = false; // since the first takeChanges()
    bool m_changesLost = false;
    bool m_foldersMoved = false;
    std::mutex m_changesTaking; // one caller at a time
    // Lazily built derived read caches (freed by trimCaches() and compact()).
    mutable std::mutex m_accelBuildMutex;
    mutable std::mutex m_cacheMutex;
    mutable std::uint64_t m_trimEpoch = 0;
    mutable std::atomic<bool> m_hasAccel {false};
    mutable std::shared_ptr<const SearchAccel> m_accel;
    mutable std::vector<EntryId> m_accelMoved;
    mutable std::uint64_t m_folderRanksVersion = ~std::uint64_t {0};
    mutable std::shared_ptr<const std::vector<std::uint32_t>> m_folderRanksCache;
    mutable std::uint64_t m_folderSizesVersion = ~std::uint64_t {0};
    mutable std::shared_ptr<const std::vector<FileSize>> m_folderSizesCache;
    mutable std::shared_ptr<void> m_searchCache;
};

std::uint8_t extensionLength(std::string_view name, bool isDir) noexcept;

} // namespace ws
