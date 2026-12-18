#include "NtfsIndexer.h"

#include "TextUtil.h"
#include "Win32Util.h"
#include "Wtf8.h"

#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <array>
#include <optional>
#include <unordered_set>

namespace ws {

namespace {

constexpr std::uint32_t kFirstUserRecord = 16; // below: NTFS metadata ($MFT, $Extend, ...) and the root
constexpr std::size_t kApplyBatch = 256; // journal records applied per write lock
constexpr std::uint32_t kNameReasons = USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE | USN_REASON_RENAME_OLD_NAME
    | USN_REASON_RENAME_NEW_NAME | USN_REASON_BASIC_INFO_CHANGE | USN_REASON_HARD_LINK_CHANGE;
constexpr std::uint32_t kDataReasons = USN_REASON_DATA_OVERWRITE | USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION;

// Attributes as stored by NTFS (in the MFT and the journal) to EntryFlags.
std::uint8_t flagsOf(std::uint32_t attributes, bool folder) noexcept
{
    // On disk, 0x40000 means "has extended attributes" (code integrity caches
    // its verdict on most .exe and .dll files that way); the API reports the
    // same bit as FILE_ATTRIBUTE_RECALL_ON_OPEN only for cloud placeholders.
    constexpr std::uint32_t kHasExtendedAttributes = 0x0004'0000;
    attributes &= ~(kHasExtendedAttributes | static_cast<std::uint32_t>(FILE_ATTRIBUTE_DIRECTORY));
    return Crawler::attributeFlags(folder ? attributes | FILE_ATTRIBUTE_DIRECTORY : attributes);
}

template <typename T> auto parentRange(const std::vector<T>& v, std::uint32_t parent, auto parentOf)
{
    const auto first = std::partition_point(v.begin(), v.end(), [&](const T& x) { return parentOf(x) < parent; });
    const auto last = std::partition_point(first, v.end(), [&](const T& x) { return parentOf(x) == parent; });
    return std::pair {first, last};
}

// One name of a file or folder, as its MFT record has it.
struct ReadName {
    std::uint32_t record; // the file's (its base record, for a name kept in an extension record)
    std::uint32_t parent; // record number of the folder
    std::uint32_t begin; // UTF-8 (WTF-8), in the text handed over with it
    std::uint16_t length;
    std::uint8_t flags; // EntryFlag: Directory, Hidden, Offline
    bool link; // a directory link: a junction, symbolic link or mount folder (GitHub #350)
    bool sizeLater; // a file whose $DATA is in an extension record: its size comes once all are read
    FileTime modified;
    FileSize size; // files: packed; kUnknownSize when the record did not say
    FileTime created;
};

// Reads an MFT's names, a block of records at a time. Names kept in extension
// records (files with very many links) take the flags and times of their base
// record, so they come once all records are read.
class MftScan {
public:
    // `onBlock(names, text)` for each block that has any: their UTF-8 is in `text`.
    template <typename OnBlock>
    bool run(ntfs::RecordSource& reader, std::stop_token stop, std::wstring* error, const MftTree::Progress& progress,
        OnBlock&& onBlock)
    {
        const auto failed = [&] {
            if (error)
                *error = reader.valid() ? L"stopped" : reader.error();
            return false;
        };
        if (!reader.valid())
            return failed();
        ntfs::FileRecord record;
        while (reader.next()) {
            if (stop.stop_requested())
                return failed();
            m_block.clear();
            m_text.clear();
            for (std::size_t i = 0; i < reader.blockRecords(); ++i) {
                if (!reader.parse(i, record) || !record.inUse)
                    continue;
                const auto number = static_cast<std::uint32_t>(reader.firstRecord() + i);
                const bool extension = record.baseRecord != 0;
                const std::uint32_t owner = extension ? record.baseRecord : number;
                if (owner < kFirstUserRecord)
                    continue;
                const FileSize size = record.directory || !record.sizeKnown ? kUnknownSize : packSize(record.size);
                if (extension) {
                    if (record.sizeKnown)
                        m_extensionSizes[owner] = packSize(record.size);
                    for (const auto& n : record.names)
                        m_extensions.push_back(collect(m_extensionText, owner, n, 0, false, false, 0, size, 0));
                    continue;
                }
                const std::uint8_t flags = flagsOf(record.attributes, record.directory);
                const FileTime modified = fileTimeOf(record.modified);
                const FileTime created = fileTimeOf(record.created);
                const bool link = record.directory && (record.attributes & FILE_ATTRIBUTE_REPARSE_POINT) && record.nameSurrogate;
                if (record.hasAttributeList)
                    m_bases[number] = {flags, link, modified, created};
                const bool sizeLater = !record.directory && size == kUnknownSize && record.hasAttributeList;
                for (const auto& n : record.names)
                    m_block.push_back(collect(m_text, number, n, flags, link, sizeLater, modified, size, created));
            }
            if (!m_block.empty())
                onBlock(std::span<const ReadName>(m_block), std::string_view(m_text));
            if (progress)
                progress(reader.bytesDone(), reader.bytes());
        }
        return reader.valid() || failed();
    }

    // After run(): the names kept in extension records, as one block.
    template <typename OnBlock> void extensionNames(OnBlock&& onBlock)
    {
        m_block.clear();
        for (ReadName n : m_extensions) {
            const auto it = m_bases.find(n.record);
            if (it == m_bases.end())
                continue;
            n.flags = it->second.flags;
            n.link = it->second.link;
            n.modified = it->second.modified;
            n.created = it->second.created;
            n.size = n.flags & EntryFlag::Directory ? kUnknownSize : n.size != kUnknownSize ? n.size : sizeOf(n.record);
            m_block.push_back(n);
        }
        if (!m_block.empty())
            onBlock(std::span<const ReadName>(m_block), std::string_view(m_extensionText));
    }

    // A file's size from its extension records (ReadName::sizeLater), once all are read.
    FileSize sizeOf(std::uint32_t base) const
    {
        const auto it = m_extensionSizes.find(base);
        return it == m_extensionSizes.end() ? kUnknownSize : it->second;
    }

private:
    struct Base {
        std::uint8_t flags;
        bool link;
        FileTime modified;
        FileTime created;
    };

    static ReadName collect(std::string& text, std::uint32_t record, const ntfs::FileRecord::Name& n, std::uint8_t flags,
        bool link, bool sizeLater, FileTime modified, FileSize size, FileTime created)
    {
        const auto begin = static_cast<std::uint32_t>(text.size());
        wtf8::append(text, n.name);
        return {record, ntfs::recordOf(n.parent), begin, static_cast<std::uint16_t>(text.size() - begin), flags, link,
            sizeLater, modified, size, created};
    }

    std::vector<ReadName> m_block;
    std::string m_text;
    std::unordered_map<std::uint32_t, Base> m_bases; // records whose names may be in extensions
    std::unordered_map<std::uint32_t, FileSize> m_extensionSizes; // by base record
    std::vector<ReadName> m_extensions;
    std::string m_extensionText;
};

// Puts an MFT's names into the index as they are read (readMftInto), with
// the crawl rules a sync of MftTree's listings applies. Caller holds the
// write lock around each call.
class IntoIndex {
public:
    IntoIndex(FileIndex& index, const Crawler& crawler, EntryId root, std::wstring_view rootPath)
        : m_index(index)
        , m_crawler(crawler)
        , m_root(root)
        , m_rootPath(rootPath)
    {
        // NTFS's own records ($MFT, $Extend, ...): never in the index, nor what they hold.
        for (std::uint32_t r = 0; r < kFirstUserRecord; ++r) {
            if (r != ntfs::kRootRecord)
                leaveOut(r);
        }
        if (m_crawler.holdsOnlyTheWay(m_rootPath))
            m_noFiles.insert(m_root);
        m_index.setFolderRecord(m_root, ntfs::kRootRecord, m_root);
    }

    void take(std::span<const ReadName> names, std::string_view text)
    {
        m_stats.names += names.size();
        for (const ReadName& n : names) {
            const std::string_view name = text.substr(n.begin, n.length);
            if (never(n.parent)) {
                if (n.flags & EntryFlag::Directory)
                    leaveOut(n.record);
            } else if (const EntryId parent = m_index.folderByRecord(m_root, n.parent); parent != kNoEntry) {
                place(parent, n, name);
            } else {
                wait(n, name);
            }
        }
    }

    // Once all names are in: the sizes that were in extension records.
    void finish(const MftScan& scan)
    {
        for (const auto& [id, base] : m_unsized) {
            if (const FileSize size = scan.sizeOf(base); size != kUnknownSize)
                m_index.setSize(id, size);
        }
        m_stats.orphans = m_waitingCount;
    }

    std::vector<std::wstring>& links() noexcept { return m_links; }
    const MftIntoStats& stats() const noexcept { return m_stats; }

private:
    static constexpr std::uint32_t kNone = 0xFFFF'FFFF;
    static constexpr std::size_t kPathCache = 1024; // folders whose paths are at hand

    // A name read before its folder: `name.begin` is in m_waitingText.
    struct Waiting {
        ReadName name; // record 0 once taken
        std::uint32_t next; // the next one waiting for the same folder, or on the free list
    };
    struct CachedPath {
        EntryId id = kNoEntry;
        std::wstring path;
    };

    bool never(std::uint32_t record) const noexcept { return record < m_never.size() && m_never[record]; }

    // A folder left out (excluded, or NTFS's own), and what waits in it, all the way down.
    void leaveOut(std::uint32_t record)
    {
        m_folders.assign(1, record);
        while (!m_folders.empty()) {
            const std::uint32_t r = m_folders.back();
            m_folders.pop_back();
            if (r >= m_never.size())
                m_never.resize(static_cast<std::size_t>(r) + 1);
            m_never[r] = true;
            for (std::uint32_t slot = takeWaiting(r); slot != kNone;) {
                const Waiting& w = m_waiting[slot];
                if (w.name.flags & EntryFlag::Directory)
                    m_folders.push_back(w.name.record);
                slot = release(slot);
            }
        }
    }

    // Puts the name in, and when it is a folder, what waited for it.
    void place(EntryId parent, const ReadName& n, std::string_view name)
    {
        const EntryId folder = placeOne(parent, n, name);
        if (folder == kNoEntry)
            return;
        m_placed.assign(1, {folder, n.record});
        while (!m_placed.empty()) {
            const auto [id, record] = m_placed.back();
            m_placed.pop_back();
            for (std::uint32_t slot = takeWaiting(record); slot != kNone;) {
                const Waiting& w = m_waiting[slot];
                const std::string_view waitingName(m_waitingText.data() + w.name.begin, w.name.length);
                if (const EntryId sub = placeOne(id, w.name, waitingName); sub != kNoEntry)
                    m_placed.push_back({sub, w.name.record});
                slot = release(slot);
            }
        }
    }

    // Adds one name (Crawler::addToListing's rules, then reconcile()'s): a
    // folder's entry, or kNoEntry for a file or a folder left out.
    EntryId placeOne(EntryId parent, const ReadName& n, std::string_view name)
    {
        auto flags = static_cast<std::uint8_t>(n.flags | (m_index.scan(parent).flags & EntryFlag::Inherited));
        if (!(flags & EntryFlag::Directory)) {
            if (!m_noFiles.empty() && m_noFiles.contains(parent))
                return kNoEntry; // its files are what its exclusion is for
            const EntryId id = m_index.add(parent, name, flags);
            m_index.setModified(id, n.modified);
            m_index.setCreated(id, n.created);
            if (n.size != kUnknownSize)
                m_index.setSize(id, n.size);
            else if (n.sizeLater)
                m_unsized.emplace_back(id, n.record);
            ++m_stats.added;
            return kNoEntry;
        }
        m_path.assign(pathOf(parent)).push_back(L'\\');
        const std::size_t nameAt = m_path.size();
        m_wide.clear();
        wtf8::decodeAppend(m_wide, name);
        m_path.append(wtf8::wview(m_wide));
        const std::wstring_view wideName = std::wstring_view(m_path).substr(nameAt);
        if (m_crawler.isExcludedDir(m_path, wideName)) {
            leaveOut(n.record);
            return kNoEntry;
        }
        flags |= m_crawler.dirPriorityFlags(m_path, wideName);
        const EntryId id = m_index.add(parent, name, flags);
        m_index.setModified(id, n.modified);
        m_index.setCreated(id, n.created);
        m_index.setFolderRecord(m_root, n.record, id);
        if (n.link)
            m_links.push_back(m_path);
        if (m_crawler.mayHoldOnlyTheWay(wideName) && m_crawler.holdsOnlyTheWay(m_path))
            m_noFiles.insert(id);
        CachedPath& cached = m_paths[id % kPathCache];
        cached.id = id;
        cached.path.assign(m_path);
        ++m_stats.added;
        return id;
    }

    std::wstring_view pathOf(EntryId folder)
    {
        if (folder == m_root)
            return m_rootPath; // "C:", not the index's "C:\"
        CachedPath& cached = m_paths[folder % kPathCache];
        if (cached.id != folder) {
            m_wide.clear();
            m_index.appendPath16(folder, m_wide);
            cached.id = folder;
            cached.path.assign(wtf8::wview(m_wide));
        }
        return cached.path;
    }

    void wait(const ReadName& n, std::string_view name)
    {
        if (m_waitingText.size() > (1u << 20) && m_waitingText.size() > 2 * m_waitingBytes)
            packWaitingText();
        std::uint32_t slot = m_free;
        if (slot != kNone) {
            m_free = m_waiting[slot].next;
        } else {
            slot = static_cast<std::uint32_t>(m_waiting.size());
            m_waiting.emplace_back();
        }
        Waiting& w = m_waiting[slot];
        w.name = n;
        w.name.begin = static_cast<std::uint32_t>(m_waitingText.size());
        m_waitingText.append(name);
        m_waitingBytes += name.size();
        const auto [first, added] = m_firstWaiting.try_emplace(n.parent, slot);
        w.next = added ? kNone : std::exchange(first->second, slot);
        m_stats.mostWaiting = std::max(m_stats.mostWaiting, ++m_waitingCount);
    }

    // The names waiting for that folder, taken out of the waiting list (a chain through Waiting::next).
    std::uint32_t takeWaiting(std::uint32_t folder)
    {
        if (m_waitingCount == 0)
            return kNone;
        const auto it = m_firstWaiting.find(folder);
        if (it == m_firstWaiting.end())
            return kNone;
        const std::uint32_t first = it->second;
        m_firstWaiting.erase(it);
        return first;
    }

    // Frees a slot taken out of the waiting list; returns the next one in its chain.
    std::uint32_t release(std::uint32_t slot)
    {
        Waiting& w = m_waiting[slot];
        const std::uint32_t next = w.next;
        m_waitingBytes -= w.name.length;
        --m_waitingCount;
        w.name.record = 0;
        w.next = m_free;
        m_free = slot;
        return next;
    }

    // Drops the text of the names no longer waiting.
    void packWaitingText()
    {
        std::string packed;
        packed.reserve(m_waitingBytes * 2);
        for (Waiting& w : m_waiting) {
            if (w.name.record == 0)
                continue;
            const auto begin = static_cast<std::uint32_t>(packed.size());
            packed.append(m_waitingText, w.name.begin, w.name.length);
            w.name.begin = begin;
        }
        m_waitingText = std::move(packed);
    }

    FileIndex& m_index;
    const Crawler& m_crawler;
    EntryId m_root;
    std::wstring_view m_rootPath;
    std::vector<bool> m_never; // folders left out, by record number (only as far as the last one: an MFT may be sparse)
    std::unordered_set<EntryId> m_noFiles; // folders that hold only the way to a kept one (Crawler::holdsOnlyTheWay)
    std::vector<Waiting> m_waiting;
    std::uint32_t m_free = kNone;
    std::unordered_map<std::uint32_t, std::uint32_t> m_firstWaiting; // by folder record
    std::string m_waitingText;
    std::size_t m_waitingBytes = 0; // of the names still waiting
    std::size_t m_waitingCount = 0;
    std::array<CachedPath, kPathCache> m_paths; // by EntryId
    std::vector<std::pair<EntryId, std::uint32_t>> m_unsized; // files and their base record, for finish()
    std::vector<std::wstring> m_links;
    MftIntoStats m_stats;
    // Scratch, kept for its capacity.
    std::wstring m_path;
    std::u16string m_wide;
    std::vector<std::uint32_t> m_folders;
    std::vector<std::pair<EntryId, std::uint32_t>> m_placed;
};

} // namespace

// ---- MftTree ------------------------------------------------------------------

bool MftTree::read(
    ntfs::RecordSource& reader, FileIndex& index, std::stop_token stop, std::wstring* error, const Progress& progress)
{
    m_folders.clear();
    m_files.clear();
    m_links.clear();
    if (reader.valid()) {
        // MFT slots include unused records. vector::reserve commits private
        // memory even if the pages are never touched; seed a bounded capacity
        // and grow with the live records actually read (GitHub #227).
        const std::uint64_t records = std::min<std::uint64_t>(reader.recordCount(), 1u << 20);
        m_files.reserve(static_cast<std::size_t>(records + records / 8));
        m_folders.reserve(static_cast<std::size_t>(records / 5));
    }
    std::vector<std::pair<std::uint32_t, std::size_t>> unsized; // files (by base record) in m_files, sized after
    const auto keep = [&](std::span<const ReadName> names, std::string_view text) {
        const auto lock = index.writeLock(); // one lock per block to store its names
        for (const ReadName& n : names) {
            const Name name {n.parent, index.storeName(text.substr(n.begin, n.length)), n.flags, n.modified, n.size, n.created};
            if (n.flags & EntryFlag::Directory) {
                if (n.link)
                    m_links.push_back(n.record);
                m_folders.push_back({name, n.record});
            } else {
                if (n.sizeLater)
                    unsized.emplace_back(n.record, m_files.size());
                m_files.push_back(name);
            }
        }
    };
    MftScan scan;
    if (!scan.run(reader, stop, error, progress, keep))
        return false;
    scan.extensionNames(keep);
    for (const auto& [base, at] : unsized)
        m_files[at].size = scan.sizeOf(base);
    std::sort(m_folders.begin(), m_folders.end(), [](const Folder& a, const Folder& b) { return a.name.parent < b.name.parent; });
    std::sort(m_files.begin(), m_files.end(), [](const Name& a, const Name& b) { return a.parent < b.parent; });
    return true;
}

bool readMftInto(ntfs::RecordSource& source, FileIndex& index, const Crawler& crawler, EntryId root,
    std::wstring_view rootPath, std::stop_token stop, std::vector<std::wstring>& links, std::wstring* error,
    const MftTree::Progress& progress, MftIntoStats* stats)
{
    std::optional<IntoIndex> into;
    {
        const auto lock = index.writeLock();
        into.emplace(index, crawler, root, rootPath);
    }
    const auto take = [&](std::span<const ReadName> names, std::string_view text) {
        const auto lock = index.writeLock(); // one lock per block
        into->take(names, text);
    };
    MftScan scan;
    const bool read = scan.run(source, stop, error, progress, take);
    if (read) {
        scan.extensionNames(take);
        const auto lock = index.writeLock();
        into->finish(scan);
        links.insert(links.end(), std::make_move_iterator(into->links().begin()), std::make_move_iterator(into->links().end()));
    }
    if (stats)
        *stats = into->stats();
    return read;
}

bool MftTree::list(const FileIndex& index, const Crawler& crawler, const Crawler::Root& dir, DirListing& out) const
{
    out.clear();
    const auto [firstFolder, lastFolder] = parentRange(m_folders, dir.record, [](const Folder& f) { return f.name.parent; });
    const auto [firstFile, lastFile] = parentRange(m_files, dir.record, [](const Name& n) { return n.parent; });
    std::u16string wide;
    const auto lock = index.readLock(); // the names live in the index
    // The names are in the index's storage already (read()): new entries take them from there.
    const auto stored = [&](std::size_t before, std::uint32_t offset) {
        if (out.items.size() > before)
            out.items.back().stored = offset;
    };
    for (auto it = firstFolder; it != lastFolder; ++it) {
        const std::string_view name = index.nameAt(it->name.nameOffset);
        wide.clear();
        wtf8::decodeAppend(wide, name);
        // Junctions and other links have no children in the MFT: descending is harmless.
        const std::size_t before = out.items.size();
        crawler.addToListing(out, dir, name, wtf8::wview(wide), it->name.flags, true, it->record, it->name.modified,
            kUnknownSize, it->name.created);
        stored(before, it->name.nameOffset);
    }
    for (auto it = firstFile; it != lastFile; ++it) {
        const std::size_t before = out.items.size();
        crawler.addToListing(out, dir, index.nameAt(it->nameOffset), {}, it->flags, false, 0, it->modified, it->size, it->created);
        stored(before, it->nameOffset);
    }
    return true;
}

// ---- UsnApplier -------------------------------------------------------------

struct UsnApplier::Item {
    std::uint32_t record = 0;
    std::uint32_t parent = 0; // record number of the folder
    std::string name;
    std::wstring wideName;
    std::uint32_t attributes = 0;
    bool folder = false;
};

UsnApplier::UsnApplier(FileIndex& index, const Crawler& crawler, std::string rootName, Written written)
    : m_index(index)
    , m_crawler(crawler)
    , m_rootName(std::move(rootName))
    , m_onWritten(std::move(written))
{
}

void UsnApplier::apply(std::span<const ntfs::UsnRecord> records, std::stop_token stop, bool recordChanges)
{
    m_recordChanges = recordChanges;
    std::vector<Crawler::Root> walks;
    std::size_t i = 0;
    while (i < records.size() && !stop.stop_requested()) {
        const std::size_t end = std::min(records.size(), i + kApplyBatch);
        {
            auto lock = m_index.writeLock();
            const auto& roots = m_index.roots();
            const auto it = std::find_if(roots.begin(), roots.end(), [&](EntryId r) { return m_index.name(r) == m_rootName; });
            if (it == roots.end())
                return; // the volume is no longer indexed
            m_root = *it;
            for (; i < end; ++i) {
                applyOne(records[i], walks);
                // After: a file created or renamed by the record has its entry now.
                noteWritten(records[i]);
                noteTime(records[i]);
            }
        }
        // Told once the write lock is let go (GitHub #115): the content index
        // waits for a content search's lookup that reads it off the disk
        // (seconds, from a hard disk), and name searches would wait for this
        // lock all that time. The caller's journal lock keeps the ids as they
        // are meanwhile (no compaction).
        if (!m_written.empty() || !m_closed.empty()) {
            m_onWritten(m_written, m_closed);
            m_written.clear();
            m_closed.clear();
        }
        if (!m_toRead.empty())
            readTimes();
        if (!walks.empty()) {
            // Folders moved in from outside the index: their contents are new to it.
            m_crawler.sync(m_index, std::move(walks), 1, true, stop);
            walks.clear();
        }
    }
    if (m_seen.size() > 100'000)
        m_seen.clear(); // files kept open for ages; forgetting them only costs a repeat
}

std::int64_t UsnApplier::safePosition(std::int64_t next) const noexcept
{
    for (const auto& [file, old] : m_oldNames)
        next = std::min(next, old.usn);
    return next;
}

void UsnApplier::applyOne(const ntfs::UsnRecord& r, std::vector<Crawler::Root>& walks)
{
    // GitHub #350: a folder that is a reparse point, made, moved in or made
    // one here (a symbolic link; a junction, made a folder first; a cloud
    // folder too, told apart by the caller), once its creator is done.
    if ((r.reason & USN_REASON_CLOSE)
        && (r.reason & (USN_REASON_FILE_CREATE | USN_REASON_RENAME_NEW_NAME | USN_REASON_REPARSE_POINT_CHANGE))
        && !(r.reason & USN_REASON_FILE_DELETE) && (r.attributes & FILE_ATTRIBUTE_DIRECTORY)
        && (r.attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (const EntryId parent = m_index.folderByRecord(m_root, ntfs::recordOf(r.parent)); parent != kNoEntry) {
            std::wstring path = childPath(parent, wtf8::wview(r.name));
            if (m_recordChanges && (r.reason & USN_REASON_REPARSE_POINT_CHANGE)) {
                // mklink /j turns a new folder into a link after FILE_CREATE: refresh aliases mirroring it.
                m_changes.push_back({FsChange::Kind::Removed, path});
                m_changes.push_back({FsChange::Kind::Added, path});
            }
            m_links.push_back(std::move(path));
        }
    }
    const std::uint32_t reason = r.reason & kNameReasons;
    const bool closed = r.reason & USN_REASON_CLOSE;
    if (reason == 0) {
        if (closed)
            m_seen.erase(r.file);
        return;
    }
    Item item;
    item.record = ntfs::recordOf(r.file);
    item.parent = ntfs::recordOf(r.parent);
    item.name = wtf8::fromUtf16(r.name);
    item.attributes = r.attributes;
    item.folder = r.attributes & FILE_ATTRIBUTE_DIRECTORY;

    if ((reason & USN_REASON_RENAME_OLD_NAME) && !(reason & USN_REASON_RENAME_NEW_NAME)) {
        // The name before a rename: kept until the record with the new name.
        if (m_oldNames.size() > 10'000)
            m_oldNames.clear();
        m_oldNames[r.file] = {item.parent, std::move(item.name), r.usn};
        return;
    }
    item.wideName.assign(wtf8::wview(r.name));

    // Records repeat every reason gathered since the file was opened, until
    // it is closed: apply each one once (renames each time they happen).
    const auto old = m_oldNames.find(r.file);
    std::uint32_t& seen = m_seen[r.file];
    const bool fresh = (reason & ~seen) != 0 || (old != m_oldNames.end() && (reason & USN_REASON_RENAME_NEW_NAME));
    seen |= reason;
    if (closed)
        m_seen.erase(r.file);
    if (!fresh)
        return;

    if (reason & USN_REASON_FILE_DELETE) {
        remove(item);
    } else if (reason & USN_REASON_RENAME_NEW_NAME) {
        move(item, old != m_oldNames.end() ? &old->second : nullptr, walks);
    } else if ((reason & USN_REASON_HARD_LINK_CHANGE) && !(reason & USN_REASON_FILE_CREATE)) {
        // A link was added or removed: the record names it, the disk tells which.
        const EntryId parent = m_index.folderByRecord(m_root, item.parent);
        if (parent != kNoEntry) {
            const std::wstring path = win32::longPath(childPath(parent, item.wideName));
            if (::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
                ensure(item, false, walks);
            else
                remove(item);
        }
    } else if (reason & USN_REASON_FILE_CREATE) {
        ensure(item, false, walks);
    }
    if ((reason & USN_REASON_BASIC_INFO_CHANGE) && !(reason & USN_REASON_FILE_DELETE))
        updateFlags(item);
    if (old != m_oldNames.end() && (reason & (USN_REASON_RENAME_NEW_NAME | USN_REASON_FILE_DELETE)))
        m_oldNames.erase(old);
}

// A record's reasons are those of the file's whole open session so far: a
// close after a write, or after the file got its name here, is the record
// that ends one. Many programs save by writing another file and renaming it
// over this one: no write is ever recorded under this name.
void UsnApplier::noteWritten(const ntfs::UsnRecord& r)
{
    constexpr std::uint32_t kNamed = USN_REASON_FILE_CREATE | USN_REASON_RENAME_NEW_NAME;
    const bool written = r.reason & kDataReasons;
    const bool closed = (r.reason & USN_REASON_CLOSE) && (r.reason & (kDataReasons | kNamed));
    if (!m_onWritten || !(written || closed) || (r.reason & USN_REASON_FILE_DELETE)
        || (r.attributes & FILE_ATTRIBUTE_DIRECTORY))
        return;
    const EntryId parent = m_index.folderByRecord(m_root, ntfs::recordOf(r.parent));
    if (parent == kNoEntry)
        return; // outside the index
    const EntryId id = find(parent, wtf8::fromUtf16(r.name));
    if (id == kNoEntry || m_index.scan(id).isDir())
        return;
    if (written)
        m_written.push_back(id);
    if (closed)
        m_closed.push_back(id);
}

// The journal says when each change was made: when the file was written,
// or a name added to or taken from its folder (NTFS writes the folder then).
// Times only move forward here, so that replaying records the index already
// reflects leaves the newer time read from the MFT. Times set on purpose
// (a copy or an unpacked file keeps the original's) can be anything: those
// are read from the disk once the file is closed.
void UsnApplier::noteTime(const ntfs::UsnRecord& r)
{
    const FileTime time = fileTimeOf(r.time);
    if (time == 0)
        return;
    const auto later = [&](EntryId id) {
        if (id != kNoEntry && m_index.modified(id) < time)
            m_index.setModified(id, time);
    };
    constexpr std::uint32_t kListingReasons = USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE
        | USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME;
    if (r.reason & kListingReasons)
        later(m_index.folderByRecord(m_root, ntfs::recordOf(r.parent)));
    if (r.reason & USN_REASON_FILE_DELETE)
        return;
    const bool timesSet = r.reason & USN_REASON_BASIC_INFO_CHANGE;
    if (timesSet ? !(r.reason & USN_REASON_CLOSE) : !(r.reason & (USN_REASON_FILE_CREATE | kDataReasons)))
        return;
    Item item;
    item.record = ntfs::recordOf(r.file);
    item.parent = ntfs::recordOf(r.parent);
    item.name = wtf8::fromUtf16(r.name);
    item.folder = r.attributes & FILE_ATTRIBUTE_DIRECTORY;
    const EntryId id = findItem(item);
    if (id == kNoEntry || (m_index.scan(id).flags & EntryFlag::Root))
        return;
    // A file closed after being written: its size has changed too, and the
    // journal does not say to what (a stat, cheap: it was just written).
    if (timesSet || (!item.folder && (r.reason & USN_REASON_CLOSE))) {
        std::wstring path = m_index.wpath(id);
        if (m_recordChanges && !item.folder)
            m_changes.push_back({FsChange::Kind::Modified, path});
        m_toRead.emplace_back(id, std::move(path));
    } else {
        later(id);
    }
}

void UsnApplier::readTimes()
{
    struct Read {
        EntryId id;
        FileTime time;
        FileSize size;
        FileTime created;
    };
    std::vector<Read> read;
    read.reserve(m_toRead.size());
    for (const auto& [id, path] : m_toRead) {
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (::GetFileAttributesExW(win32::longPath(path).c_str(), GetFileExInfoStandard, &data)) {
            const bool folder = data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            read.push_back({id, fileTimeOf(win32::ticks(data.ftLastWriteTime)),
                folder ? kUnknownSize : packSize((static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow),
                fileTimeOf(win32::ticks(data.ftCreationTime))});
        }
    }
    m_toRead.clear();
    auto lock = m_index.writeLock();
    for (const Read& r : read) {
        if (r.id < m_index.slotCount() && !m_index.scan(r.id).isDeleted()) {
            m_index.setModified(r.id, r.time); // ids stay: the caller keeps compaction away
            m_index.setCreated(r.id, r.created);
            if (r.size != kUnknownSize)
                m_index.setSize(r.id, r.size);
        }
    }
}

EntryId UsnApplier::find(EntryId parent, std::string_view name)
{
    // The exact spelling only: the journal reports case-only renames too, and
    // case-sensitive folders may hold both "a" and "A".
    return m_index.childForUpdate(parent, name, true);
}

EntryId UsnApplier::findItem(const Item& item)
{
    if (item.folder) {
        const EntryId id = m_index.folderByRecord(m_root, item.record);
        if (id != kNoEntry && text::equalsIgnoreAsciiCase(m_index.name(id), item.name))
            return id;
    }
    const EntryId parent = m_index.folderByRecord(m_root, item.parent);
    const EntryId id = parent != kNoEntry ? find(parent, item.name) : kNoEntry;
    return id != kNoEntry && m_index.scan(id).isDir() == item.folder ? id : kNoEntry;
}

std::wstring UsnApplier::childPath(EntryId parent, std::wstring_view name) const
{
    std::wstring path = m_index.wpath(parent);
    if (!path.empty() && path.back() == L'\\')
        path.pop_back(); // a volume root: "C:\"
    path.push_back(L'\\');
    path.append(name);
    return path;
}

bool UsnApplier::holdsNoFiles(EntryId folder) const
{
    if (m_crawler.keptFolders().empty())
        return false;
    std::u16string name;
    wtf8::decodeAppend(name, m_index.name(folder));
    return m_crawler.mayHoldOnlyTheWay(wtf8::wview(name)) && m_crawler.holdsOnlyTheWay(m_index.wpath(folder));
}

std::uint8_t UsnApplier::flagsFor(EntryId parent, const Item& item, const std::wstring& path) const
{
    auto flags = static_cast<std::uint8_t>(
        flagsOf(item.attributes, item.folder) | (m_index.scan(parent).flags & EntryFlag::Inherited));
    if (item.folder)
        flags |= m_crawler.dirPriorityFlags(path, item.wideName);
    return flags;
}

void UsnApplier::remove(const Item& item)
{
    const EntryId id = findItem(item);
    if (m_recordChanges) {
        if (id != kNoEntry && !(m_index.scan(id).flags & EntryFlag::Root))
            m_changes.push_back({FsChange::Kind::Removed, m_index.wpath(id)});
        else if (const EntryId parent = m_index.folderByRecord(m_root, item.parent); parent != kNoEntry)
            m_changes.push_back({FsChange::Kind::Removed, childPath(parent, item.wideName)});
    }
    if (id != kNoEntry && !(m_index.scan(id).flags & EntryFlag::Root))
        m_index.remove(id);
    if (item.folder)
        m_index.forgetFolderRecord(m_root, item.record);
}

void UsnApplier::move(const Item& item, const OldName* old, std::vector<Crawler::Root>& walks)
{
    EntryId id = kNoEntry;
    if (item.folder) {
        id = m_index.folderByRecord(m_root, item.record);
    } else if (old) {
        const EntryId from = m_index.folderByRecord(m_root, old->parent);
        id = from != kNoEntry ? find(from, old->name) : kNoEntry;
        if (id != kNoEntry && m_index.scan(id).isDir())
            id = kNoEntry;
    }
    if (id != kNoEntry && (m_index.scan(id).flags & EntryFlag::Root))
        return;
    const EntryId parent = m_index.folderByRecord(m_root, item.parent);
    std::wstring oldPath;
    std::wstring newPath;
    if (m_recordChanges) {
        if (id != kNoEntry) {
            oldPath = m_index.wpath(id);
        } else if (old) {
            if (const EntryId from = m_index.folderByRecord(m_root, old->parent); from != kNoEntry) {
                std::u16string decoded;
                wtf8::decodeAppend(decoded, old->name);
                oldPath = childPath(from, wtf8::wview(decoded));
            }
        }
        if (parent != kNoEntry)
            newPath = childPath(parent, item.wideName);
    }
    const std::wstring path = parent != kNoEntry && item.folder ? (newPath.empty() ? childPath(parent, item.wideName) : newPath) : std::wstring();
    const bool excludedOut = parent == kNoEntry || (item.folder ? m_crawler.isExcludedDir(path, item.wideName) : holdsNoFiles(parent));
    if (m_recordChanges) {
        if (!oldPath.empty() && !newPath.empty() && !excludedOut) {
            m_changes.push_back({FsChange::Kind::RenamedFrom, std::move(oldPath)});
            m_changes.push_back({FsChange::Kind::RenamedTo, std::move(newPath)});
        } else if (!oldPath.empty()) {
            m_changes.push_back({FsChange::Kind::Removed, std::move(oldPath)});
        } else if (!newPath.empty() && !excludedOut) {
            m_changes.push_back({FsChange::Kind::Added, std::move(newPath)});
        }
    }
    if (excludedOut) {
        // Moved out of the index: into the recycle bin, an excluded folder, ...
        if (id != kNoEntry)
            m_index.remove(id);
        return;
    }
    if (id == kNoEntry) {
        ensure(item, true, walks, false); // moved in from outside the index
        return;
    }
    const EntryId existing = find(parent, item.name);
    if (existing != kNoEntry && existing != id)
        m_index.remove(existing); // the move replaced it
    const std::uint8_t oldFlags = m_index.scan(id).flags;
    if (m_index.move(id, parent, item.name)) {
        const std::uint8_t newFlags = flagsFor(parent, item, path);
        m_index.setFlags(id, newFlags);
        if (item.folder && ((oldFlags ^ newFlags) & EntryFlag::Inherited))
            propagateInheritedFlags(id, path, oldFlags & EntryFlag::Inherited, newFlags & EntryFlag::Inherited);
    }
}

void UsnApplier::ensure(const Item& item, bool walk, std::vector<Crawler::Root>& walks, bool record)
{
    const EntryId parent = m_index.folderByRecord(m_root, item.parent);
    if (parent == kNoEntry)
        return;
    if (item.folder) {
        const EntryId known = m_index.folderByRecord(m_root, item.record);
        if (known != kNoEntry) {
            if (m_index.scan(known).parent != parent || m_index.name(known) != item.name)
                move(item, nullptr, walks); // a rename we did not see
            return;
        }
    }
    const EntryId id = find(parent, item.name);
    if (id == kNoEntry)
        add(parent, item, walk, walks, record);
    else if (item.folder && m_index.scan(id).isDir())
        m_index.setFolderRecord(m_root, item.record, id);
}

void UsnApplier::add(EntryId parent, const Item& item, bool walk, std::vector<Crawler::Root>& walks, bool record)
{
    std::wstring path;
    if (item.folder) {
        path = childPath(parent, item.wideName);
        if (m_crawler.isExcludedDir(path, item.wideName))
            return;
    } else if (holdsNoFiles(parent)) {
        return;
    }
    const std::uint8_t flags = flagsFor(parent, item, path);
    const EntryId id = m_index.add(parent, item.name, flags);
    if (m_recordChanges && record)
        m_changes.push_back({FsChange::Kind::Added, path.empty() ? childPath(parent, item.wideName) : path});
    if (!item.folder)
        return;
    m_index.setFolderRecord(m_root, item.record, id);
    if (!walk)
        return; // just created: empty
    DWORD reparseTag = 0;
    if (item.attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        WIN32_FIND_DATAW fd;
        const win32::UniqueFind find(::FindFirstFileExW(
            win32::longPath(path).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0));
        if (!find.valid())
            return;
        reparseTag = fd.dwReserved0;
    }
    if (Crawler::shouldDescend(item.attributes, reparseTag))
        walks.push_back({id, std::move(path), static_cast<std::uint8_t>(flags & EntryFlag::Inherited), m_root, item.record});
}

void UsnApplier::updateFlags(const Item& item)
{
    const EntryId id = findItem(item);
    if (id == kNoEntry || (m_index.scan(id).flags & EntryFlag::Root))
        return;
    const EntryScan& e = m_index.scan(id);
    const std::uint8_t oldFlags = e.flags;
    const std::wstring path = item.folder ? m_index.wpath(id) : std::wstring();
    const std::uint8_t newFlags = item.folder
        ? flagsFor(e.parent, item, path)
        : static_cast<std::uint8_t>(flagsOf(item.attributes, false) | (m_index.scan(e.parent).flags & EntryFlag::Inherited));
    m_index.setFlags(id, newFlags);
    if (item.folder && ((oldFlags ^ newFlags) & EntryFlag::Inherited))
        propagateInheritedFlags(id, path, oldFlags & EntryFlag::Inherited, newFlags & EntryFlag::Inherited);
}

void UsnApplier::propagateInheritedFlags(EntryId dir, const std::wstring& dirPath, std::uint8_t oldInherited, std::uint8_t newInherited)
{
    const auto initialAdd = static_cast<std::uint8_t>(newInherited & ~oldInherited);
    const auto initialClear = static_cast<std::uint8_t>(oldInherited & ~newInherited);
    if (initialAdd == 0 && initialClear == 0)
        return;
    struct Frame {
        EntryId id;
        std::wstring path;
        std::uint8_t addMask;
        std::uint8_t clearMask;
    };
    std::vector<Frame> stack;
    stack.push_back({dir, dirPath, initialAdd, initialClear});
    while (!stack.empty()) {
        Frame cur = std::move(stack.back());
        stack.pop_back();
        for (EntryId c = m_index.entry(cur.id).firstChild(); c != kNoEntry; c = m_index.entry(c).nextSibling) {
            const EntryScan& ce = m_index.scan(c);
            std::uint8_t childAdd = cur.addMask;
            std::uint8_t childClear = cur.clearMask;
            std::wstring childFullPath;
            if (ce.isDir() && (childClear & EntryFlag::LowPriority)) {
                std::u16string name16;
                wtf8::decodeAppend(name16, m_index.name(c));
                const std::wstring_view wname = wtf8::wview(name16);
                childFullPath = cur.path;
                if (!childFullPath.empty() && childFullPath.back() != L'\\')
                    childFullPath.push_back(L'\\');
                childFullPath.append(wname);
                if (m_crawler.dirPriorityFlags(childFullPath, wname) & EntryFlag::LowPriority)
                    childClear = static_cast<std::uint8_t>(childClear & ~EntryFlag::LowPriority);
            }
            const auto updated = static_cast<std::uint8_t>((ce.flags & ~childClear) | childAdd);
            if (updated != ce.flags)
                m_index.setFlags(c, updated);
            if (ce.isDir() && (childAdd != 0 || childClear != 0)) {
                if (childFullPath.empty() && (childClear & EntryFlag::LowPriority))
                    childFullPath = m_index.wpath(c);
                stack.push_back({c, std::move(childFullPath), childAdd, childClear});
            }
        }
    }
}

} // namespace ws
