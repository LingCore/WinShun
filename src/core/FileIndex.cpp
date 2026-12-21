#include "FileIndex.h"
#include "FolderSize.h"
#include "SearchAccel.h"
#include "Unc.h"

#include "Pinyin.h"
#include "TextUtil.h"
#include "Wtf8.h"
#include "Win32Util.h"

#include <QDebug>
#include <QDir>
#include <QUuid>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstring>
#include <cwctype>
#include <tuple>
#include <type_traits>

#include <windows.h>

namespace ws {

namespace {

std::uint8_t hanFlag(const FileIndex& index, std::uint32_t nameOffset) noexcept
{
    return index.nameHasHan(nameOffset) ? EntryFlag::Han : 0;
}

// Children a writer's lookup walks through before it builds a ChildTable.
constexpr std::size_t kChildTableMin = 256;

// FNV-1a of the ASCII-folded name: spellings that differ in case collide on purpose.
std::size_t foldedHash(std::string_view name) noexcept
{
    std::uint64_t h = 14695981039346656037ull;
    for (const char c : name)
        h = (h ^ text::fold(c)) * 1099511628211ull;
    return static_cast<std::size_t>(h ^ (h >> 29));
}

} // namespace

std::uint8_t extensionLength(std::string_view name, bool isDir) noexcept
{
    if (isDir)
        return 0;
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot + 1 >= name.size())
        return 0;
    const std::size_t len = name.size() - dot - 1;
    return len > 255 ? 0 : static_cast<std::uint8_t>(len);
}

std::size_t RecordTable::home(std::uint32_t record) const noexcept
{
    // Record numbers are dense: scatter them (Fibonacci hashing).
    return static_cast<std::size_t>((std::uint64_t {record} * 0x9E3779B97F4A7C15ull) >> 32) & (m_slots.size() - 1);
}

EntryId RecordTable::find(std::uint32_t record) const noexcept
{
    if (m_slots.empty() || record == 0)
        return kNoEntry;
    const std::size_t mask = m_slots.size() - 1;
    for (std::size_t i = home(record); m_slots[i].record != 0; i = (i + 1) & mask) {
        if (m_slots[i].record == record)
            return m_slots[i].id;
    }
    return kNoEntry;
}

void RecordTable::set(std::uint32_t record, EntryId id)
{
    assert(record != 0);
    if ((m_count + 1) * 4 > m_slots.size() * 3) {
        std::vector<Slot> old(std::max<std::size_t>(m_slots.size() * 2, 1024));
        old.swap(m_slots);
        m_count = 0;
        for (const Slot& s : old) {
            if (s.record != 0)
                set(s.record, s.id);
        }
    }
    const std::size_t mask = m_slots.size() - 1;
    std::size_t i = home(record);
    while (m_slots[i].record != 0 && m_slots[i].record != record)
        i = (i + 1) & mask;
    if (m_slots[i].record == 0)
        ++m_count;
    m_slots[i] = {record, id};
}

void RecordTable::erase(std::uint32_t record) noexcept
{
    if (m_slots.empty() || record == 0)
        return;
    const std::size_t mask = m_slots.size() - 1;
    std::size_t i = home(record);
    while (m_slots[i].record != record) {
        if (m_slots[i].record == 0)
            return;
        i = (i + 1) & mask;
    }
    // Backward-shift deletion: pull later slots of the same run into the gap
    // when their home lies at or before it, so lookups never stop early.
    for (std::size_t j = (i + 1) & mask; m_slots[j].record != 0; j = (j + 1) & mask) {
        const std::size_t h = home(m_slots[j].record);
        const bool movable = i <= j ? (h <= i || h > j) : (h <= i && h > j);
        if (movable) {
            m_slots[i] = m_slots[j];
            i = j;
        }
    }
    m_slots[i] = Slot {};
    --m_count;
}

// A bounded heap tier for ordinary indexes, then file-backed segments. Hot
// search columns (EntryScan, name chunks) get priority in the private budget;
// cold columns (EntryLinks, timestamps) spill to OS-cached mapped files once
// they reach a quarter of the budget so hot search pages stay in private RAM.
// A segment lives as long as any of its chunks: compaction can release old
// names and tail entries without invalidating the chunks that remain.
struct FileIndex::Storage {
    enum class Tier : std::uint8_t { Hot, Cold };

    struct Usage {
        std::size_t privateBytes = 0;
        std::size_t hotPrivateBytes = 0;
        std::size_t coldPrivateBytes = 0;
        std::size_t mappedBytes = 0;
        std::size_t hotMappedBytes = 0;
        std::size_t failures = 0;
    };
    struct Segment {
        win32::UniqueHandle file;
        win32::UniqueHandle mapping;
        void* data = nullptr;
        std::size_t used = 0;
        std::size_t size = 0;
        bool hot = false;
        std::shared_ptr<Usage> usage;

        ~Segment()
        {
            if (data) {
                ::UnmapViewOfFile(data);
                usage->mappedBytes -= size;
                if (hot)
                    usage->hotMappedBytes -= size;
            }
        }
    };
    static constexpr std::size_t kSegmentBytes = 16u << 20;
    std::shared_ptr<Usage> usage = std::make_shared<Usage>();
    std::weak_ptr<Segment> currentHot;
    std::weak_ptr<Segment> currentCold;
    const std::size_t budget;

    explicit Storage(std::size_t privateBudget) : budget(privateBudget) {}

    std::shared_ptr<Segment> segment(bool hot)
    {
        auto block = std::make_shared<Segment>();
        const QString path = QDir::temp().filePath(QStringLiteral("WinShun-index-%1.tmp")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        block->file = win32::UniqueHandle(::CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
            GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr));
        if (!block->file.valid())
            return {};
        block->mapping = win32::UniqueHandle(::CreateFileMappingW(block->file.get(), nullptr,
            PAGE_READWRITE, 0, static_cast<DWORD>(kSegmentBytes), nullptr));
        if (!block->mapping.valid())
            return {};
        block->data = ::MapViewOfFile(block->mapping.get(), FILE_MAP_WRITE, 0, 0, kSegmentBytes);
        if (!block->data)
            return {};
        block->size = kSegmentBytes;
        block->hot = hot;
        block->usage = usage;
        usage->mappedBytes += block->size;
        if (hot)
            usage->hotMappedBytes += block->size;
        return block;
    }

    template <typename T> std::shared_ptr<T[]> allocate(std::size_t count, Tier tier)
    {
        static_assert(std::is_trivially_destructible_v<T>);
        const std::size_t bytes = count * sizeof(T);
        assert(bytes <= kSegmentBytes);
        const bool isHot = tier == Tier::Hot;
        const std::size_t coldBudget = budget / 4;
        const bool spill = bytes > budget || usage->privateBytes > budget - bytes
            || (!isHot && (bytes > coldBudget || usage->coldPrivateBytes > coldBudget - bytes));
        if (spill) {
            std::weak_ptr<Segment>& slot = isHot ? currentHot : currentCold;
            auto block = slot.lock();
            std::size_t offset = block ? (block->used + alignof(T) - 1) & ~(alignof(T) - 1) : 0;
            if (!block || offset + bytes > block->size) {
                block = segment(isHot);
                slot = block;
                offset = 0;
            }
            if (block) {
                auto* data = reinterpret_cast<T*>(static_cast<char*>(block->data) + offset);
                std::uninitialized_value_construct_n(data, count);
                block->used = offset + bytes;
                return std::shared_ptr<T[]>(std::move(block), data);
            }
            // Disk full/unavailable: preserve the index instead of losing it.
            // Count it in diagnostics; never silently call this file-backed.
            if (usage->failures++ == 0)
                qWarning("File index could not allocate mapped storage (error %lu); using private memory", ::GetLastError());
        }
        T* data = new T[count]();
        usage->privateBytes += bytes;
        if (isHot)
            usage->hotPrivateBytes += bytes;
        else
            usage->coldPrivateBytes += bytes;
        return std::shared_ptr<T[]>(data, [usage = usage, bytes, isHot](T* p) {
            delete[] p;
            usage->privateBytes -= bytes;
            if (isHot)
                usage->hotPrivateBytes -= bytes;
            else
                usage->coldPrivateBytes -= bytes;
        });
    }
};

std::size_t FileIndex::defaultPrivateBudget() noexcept
{
    MEMORYSTATUSEX memory {sizeof memory};
    constexpr std::size_t mb = 1u << 20;
    return ::GlobalMemoryStatusEx(&memory)
        ? static_cast<std::size_t>(std::clamp<std::uint64_t>(memory.ullAvailPhys / 32, 16 * mb, 128 * mb))
        : 64 * mb;
}

FileIndex::FileIndex(std::size_t privateBudget) : m_storage(std::make_unique<Storage>(privateBudget)) {}
FileIndex::~FileIndex() = default;

FileIndex::Chunk FileIndex::chunk(std::size_t index) const noexcept
{
    const std::size_t first = index << kChunkBits;
    return {m_scan[index].get(), m_links[index].get(), std::min(kChunkSize, m_count - first)};
}

std::span<const EntryScan> FileIndex::scanChunk(std::size_t index) const noexcept
{
    const std::size_t first = index << kChunkBits;
    return {m_scan[index].get(), std::min(kChunkSize, m_count - first)};
}

FileIndex::MemoryUse FileIndex::memoryUse() const noexcept
{
    MemoryUse use;
    use.entries = m_scan.size() * kChunkSize * (sizeof(EntryScan) + sizeof(EntryLinks));
    use.times = (m_times.size() + m_created.size()) * kChunkSize * sizeof(FileTime);
    use.names = m_names.size() * (kNameChunkSize + text::kReadPastEnd);
    use.nameBytes = m_names.empty() ? 0 : (m_names.size() - 1) * kNameChunkSize + m_nameUsed; // roughly: chunks end early
    for (const auto& [root, table] : m_folderRecords)
        use.folderRecords += table.capacity() * 8;
    for (const auto& [folder, table] : m_childTables)
        use.childTables += (table.buckets.capacity() + table.previous.capacity()) * sizeof(EntryId);
    use.intern = m_intern.capacity() * sizeof(std::uint64_t);
    use.privateChunks = m_storage->usage->privateBytes;
    use.mappedFiles = m_storage->usage->mappedBytes;
    use.hotMappedFiles = m_storage->usage->hotMappedBytes;
    use.mappingFailures = m_storage->usage->failures;
    return use;
}

std::vector<std::pair<const void*, std::size_t>> FileIndex::memoryBlocks() const
{
    std::vector<std::pair<const void*, std::size_t>> blocks;
    blocks.reserve(m_scan.size() * 4 + m_names.size());
    for (const auto& c : m_scan)
        blocks.emplace_back(c.get(), kChunkSize * sizeof(EntryScan));
    for (const auto& c : m_links)
        blocks.emplace_back(c.get(), kChunkSize * sizeof(EntryLinks));
    for (const auto& t : m_times)
        blocks.emplace_back(t.get(), kChunkSize * sizeof(FileTime));
    for (const auto& t : m_created)
        blocks.emplace_back(t.get(), kChunkSize * sizeof(FileTime));
    for (const auto& n : m_names)
        blocks.emplace_back(n.get(), kNameChunkSize + text::kReadPastEnd);
    return blocks;
}

std::vector<std::pair<const void*, std::size_t>> FileIndex::searchBlocks() const
{
    std::vector<std::pair<const void*, std::size_t>> blocks;
    blocks.reserve(m_scan.size() + m_names.size());
    for (const auto& chunk : m_scan)
        blocks.emplace_back(chunk.get(), kChunkSize * sizeof(EntryScan));
    for (const auto& chunk : m_names)
        blocks.emplace_back(chunk.get(), kNameChunkSize);
    return blocks;
}

std::size_t FileIndex::prefetchSearch() const noexcept
{
    std::vector<WIN32_MEMORY_RANGE_ENTRY> ranges;
    std::size_t bytes = 0;
    try {
        const auto blocks = searchBlocks();
        ranges.reserve(blocks.size());
        for (const auto& [address, size] : blocks) {
            ranges.push_back({const_cast<void*>(address), size});
            bytes += size;
        }
    } catch (const std::bad_alloc&) {
        return 0;
    }
    MEMORYSTATUSEX memory {sizeof memory};
    if (ranges.empty() || !::GlobalMemoryStatusEx(&memory) || bytes > memory.ullAvailPhys / 4)
        return 0;
    return ::PrefetchVirtualMemory(::GetCurrentProcess(), ranges.size(), ranges.data(), 0) ? bytes : 0;
}

void FileIndex::warm() const noexcept
{
    // A large index must not fault several GiB back in just because the
    // launcher opened. Demand paging serves searches; dates are only read
    // for matches, and the folders' lists of children (EntryLinks) by none.
    // Keep the fast warm-up whenever hot search blocks fit in private memory.
    if (m_storage->budget == 0 || m_storage->usage->hotMappedBytes != 0
        || m_storage->usage->hotPrivateBytes > defaultPrivateBudget())
        return;
    std::vector<WIN32_MEMORY_RANGE_ENTRY> ranges;
    ranges.reserve(m_scan.size() + m_names.size());
    for (const auto& [address, bytes] : searchBlocks())
        ranges.push_back({const_cast<void*>(address), bytes});
    // Pages written out to the pagefile: read in large requests, not one by
    // one. Those on the standby list it leaves alone: the touches below map them.
    ::PrefetchVirtualMemory(::GetCurrentProcess(), ranges.size(), ranges.data(), 0);
    char sink = 0;
    for (const WIN32_MEMORY_RANGE_ENTRY& range : ranges) {
        const auto* p = static_cast<const volatile char*>(range.VirtualAddress);
        for (std::size_t at = 0; at < range.NumberOfBytes; at += 4096)
            sink ^= p[at];
    }
    static_cast<void>(sink);
}

namespace {

int compareFoldedNames(std::string_view a, std::string_view b) noexcept
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char x = text::fold(a[i]);
        const unsigned char y = text::fold(b[i]);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

std::vector<std::uint32_t> buildFolderRanks(const FileIndex& index)
{
    std::vector<std::uint32_t> ranks(index.slotCount(), 0);
    std::vector<EntryId> stack;
    std::vector<EntryId> children;
    const auto pushSorted = [&](std::vector<EntryId>& folders) {
        std::sort(folders.begin(), folders.end(), [&](EntryId a, EntryId b) {
            const int c = compareFoldedNames(index.name(a), index.name(b));
            return c != 0 ? c < 0 : a < b;
        });
        for (auto it = folders.rbegin(); it != folders.rend(); ++it)
            stack.push_back(*it);
    };
    std::vector<EntryId> roots(index.roots());
    std::erase_if(roots, [&](EntryId r) { return index.scan(r).isDeleted(); });
    pushSorted(roots);
    std::uint32_t next = 1;
    while (!stack.empty()) {
        const EntryId folder = stack.back();
        stack.pop_back();
        ranks[folder] = next++;
        children.clear();
        for (EntryId c = index.entry(folder).firstChild(); c != kNoEntry; c = index.entry(c).nextSibling) {
            const Entry& e = index.entry(c);
            if (e.isDir() && !e.isDeleted())
                children.push_back(c);
        }
        pushSorted(children);
    }
    return ranks;
}

void sortUnique(std::vector<EntryId>& ids)
{
    if (ids.size() <= 1)
        return;
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
}

} // namespace

std::shared_ptr<const std::vector<std::uint32_t>> FileIndex::cachedFolderRanks() const
{
    const std::uint64_t ver = structureVersion();
    std::uint64_t epoch = 0;
    {
        const std::lock_guard lock(m_cacheMutex);
        epoch = m_trimEpoch;
        if (m_folderRanksCache && m_folderRanksVersion == ver)
            return m_folderRanksCache;
    }
    auto built = std::make_shared<std::vector<std::uint32_t>>(buildFolderRanks(*this));
    {
        const std::lock_guard lock(m_cacheMutex);
        if (m_trimEpoch == epoch && structureVersion() == ver) {
            m_folderRanksCache = built;
            m_folderRanksVersion = ver;
        }
    }
    return built;
}

std::shared_ptr<const std::vector<FileSize>> FileIndex::cachedFolderSizes() const
{
    const std::uint64_t ver = sizeVersion();
    std::uint64_t epoch = 0;
    {
        const std::lock_guard lock(m_cacheMutex);
        epoch = m_trimEpoch;
        if (m_folderSizesCache && m_folderSizesVersion == ver)
            return m_folderSizesCache;
    }
    auto built = std::make_shared<std::vector<FileSize>>(indexedFolderSizes(*this));
    {
        const std::lock_guard lock(m_cacheMutex);
        if (m_trimEpoch == epoch && sizeVersion() == ver) {
            m_folderSizesCache = built;
            m_folderSizesVersion = ver;
        }
    }
    return built;
}

bool FileIndex::accelEligible() const noexcept
{
    return m_count > 0 && !m_names.empty() && m_count <= kAccelMaxSlots
        && m_storage->budget > 0 && m_storage->usage->hotMappedBytes == 0;
}

std::shared_ptr<const SearchAccel> FileIndex::cachedSearchAccel(
    std::vector<EntryId>& movedOut, std::uint64_t& trimEpochOut) const
{
    std::shared_ptr<const SearchAccel> res;
    {
        const std::lock_guard lock(m_cacheMutex);
        trimEpochOut = m_trimEpoch;
        const std::uint64_t gen = m_generation.load(std::memory_order_acquire);
        if (m_accel && m_accel->generation == gen && m_count >= m_accel->indexedSlots
            && (m_count - m_accel->indexedSlots) <= kAccelMaxTail && m_accelMoved.size() <= kAccelMaxMoved) {
            res = m_accel;
            movedOut = m_accelMoved;
        }
    }
    if (res)
        sortUnique(movedOut);
    return res;
}

std::shared_ptr<const SearchAccel> FileIndex::installSearchAccel(
    std::shared_ptr<const SearchAccel> accel, std::uint64_t trimEpoch, std::vector<EntryId>& movedOut) const
{
    std::shared_ptr<const SearchAccel> res;
    {
        const std::lock_guard lock(m_cacheMutex);
        const std::uint64_t gen = m_generation.load(std::memory_order_acquire);
        if (m_accel && m_accel->generation == gen && m_count >= m_accel->indexedSlots
            && (m_count - m_accel->indexedSlots) <= kAccelMaxTail && m_accelMoved.size() <= kAccelMaxMoved) {
            res = m_accel;
            movedOut = m_accelMoved;
        } else {
            res = accel;
            movedOut.clear();
            if (m_trimEpoch == trimEpoch && accel) {
                m_accel = std::move(accel);
                m_accelMoved.clear();
                m_hasAccel.store(true, std::memory_order_release);
            }
        }
    }
    sortUnique(movedOut);
    return res;
}

std::shared_ptr<void> FileIndex::searchCache() const
{
    const std::lock_guard lock(m_cacheMutex);
    return m_searchCache;
}

void FileIndex::setSearchCache(std::shared_ptr<void> cache) const
{
    const std::lock_guard lock(m_cacheMutex);
    m_searchCache = std::move(cache);
}

void FileIndex::trimCaches() const noexcept
{
    const std::lock_guard lock(m_cacheMutex);
    ++m_trimEpoch;
    m_hasAccel.store(false, std::memory_order_release);
    m_accel.reset();
    std::vector<EntryId>().swap(m_accelMoved);
    m_folderRanksCache.reset();
    m_folderRanksVersion = ~std::uint64_t {0};
    m_folderSizesCache.reset();
    m_folderSizesVersion = ~std::uint64_t {0};
    m_searchCache.reset();
}

void FileIndex::noteAccelMoved(EntryId id)
{
    const std::lock_guard lock(m_cacheMutex);
    if (!m_accel || id >= m_accel->indexedSlots)
        return;
    if (m_accelMoved.size() >= kAccelMaxMoved) {
        m_hasAccel.store(false, std::memory_order_release);
        m_accel.reset();
        std::vector<EntryId>().swap(m_accelMoved);
        return;
    }
    m_accelMoved.push_back(id);
}

EntryId FileIndex::allocate()
{
    if ((m_count >> kChunkBits) == m_scan.size()) {
        m_scan.push_back(m_storage->allocate<EntryScan>(kChunkSize, Storage::Tier::Hot));
        m_links.push_back(m_storage->allocate<EntryLinks>(kChunkSize, Storage::Tier::Cold));
        m_times.push_back(m_storage->allocate<FileTime>(kChunkSize, Storage::Tier::Cold));
        m_created.push_back(m_storage->allocate<FileTime>(kChunkSize, Storage::Tier::Cold));
    }
    assert(m_count < kNoEntry);
    return static_cast<EntryId>(m_count++);
}

namespace {

constexpr std::uint64_t packSlot(std::uint32_t offset, std::size_t length, std::uint16_t tag) noexcept
{
    return (std::uint64_t {offset} << 32) | (std::uint64_t {static_cast<std::uint16_t>(length)} << 16) | tag;
}
constexpr std::uint32_t slotOffset(std::uint64_t s) noexcept
{
    return static_cast<std::uint32_t>(s >> 32);
}
constexpr std::size_t slotLength(std::uint64_t s) noexcept
{
    return static_cast<std::uint16_t>(s >> 16);
}
constexpr std::uint16_t slotTag(std::uint64_t s) noexcept
{
    return static_cast<std::uint16_t>(s);
}
constexpr std::uint16_t tagOf(std::size_t hash) noexcept
{
    return static_cast<std::uint16_t>(hash >> 48);
}

std::size_t hashName(std::string_view name) noexcept
{
    return std::hash<std::string_view> {}(name);
}

} // namespace

void FileIndex::setInterning(bool enabled)
{
    if (!enabled) {
        m_intern = decltype(m_intern)(); // not `= {}`: that keeps the capacity
        m_internCount = 0;
        return;
    }
    if (!m_intern.empty())
        return;
    // Grow with distinct names, not file count: a huge tree can repeat a
    // small vocabulary millions of times (GitHub #227).
    std::size_t capacity = 1u << 16;
    m_intern.assign(capacity, 0);
    m_internCount = 0;
    // Seed with existing names so new entries can share them.
    for (std::size_t i = 0; i < m_count; ++i) {
        const EntryScan& e = scan(static_cast<EntryId>(i));
        if (e.isDeleted())
            continue;
        const std::string_view n = name(e);
        const std::size_t h = hashName(n);
        const std::size_t mask = m_intern.size() - 1;
        bool known = false;
        for (std::size_t s = h & mask; m_intern[s] != 0; s = (s + 1) & mask) {
            const std::uint64_t slot = m_intern[s];
            if (slotLength(slot) == n.size() && slotTag(slot) == tagOf(h) && nameAt(slotOffset(slot)) == n) {
                known = true;
                break;
            }
        }
        if (!known)
            internInsert(packSlot(e.nameOffset, n.size(), tagOf(h)), h);
    }
}

std::size_t FileIndex::compact(bool always, const std::function<void(const Renumber&)>& renumbered)
{
    assert(m_intern.empty());
    const std::size_t oldCount = m_count;
    const std::size_t live = liveCount();
    if (live == oldCount && !always)
        return 0;

    // New id = live slots before the old one, from a live bitmap plus a
    // running count per 64 slots: ~0.2 bytes per slot instead of a 4-byte map.
    const std::size_t words = (oldCount + 63) / 64;
    std::vector<std::uint64_t> liveBits(words, 0);
    std::vector<EntryId> liveBefore(words, 0);
    for (std::size_t i = 0; i < oldCount; ++i) {
        if (!scan(static_cast<EntryId>(i)).isDeleted())
            liveBits[i >> 6] |= std::uint64_t {1} << (i & 63);
    }
    EntryId running = 0;
    for (std::size_t w = 0; w < words; ++w) {
        liveBefore[w] = running;
        running += static_cast<EntryId>(std::popcount(liveBits[w]));
    }
    const auto renumber = [&](EntryId id) -> EntryId {
        if (id == kNoEntry)
            return kNoEntry;
        const std::uint64_t bits = liveBits[id >> 6];
        const std::uint64_t bit = std::uint64_t {1} << (id & 63);
        if (!(bits & bit))
            return kNoEntry; // a removed item; live entries never link to one
        return liveBefore[id >> 6] + static_cast<EntryId>(std::popcount(bits & (bit - 1)));
    };

    // Each name still in use moves to a fresh pool once, so entries that
    // shared a name keep sharing it. Open addressing: (old + 1) << 32 | new.
    std::vector<std::shared_ptr<char[]>> oldNames;
    oldNames.swap(m_names);

    m_nameUsed = kNameChunkSize; // the next name starts a new chunk
    std::vector<std::uint64_t> moved(1024, 0); // grows with names actually moved, not repeated entries
    std::size_t movedCount = 0;
    const auto slotFor = [](const std::vector<std::uint64_t>& table, std::uint64_t key) {
        const std::size_t mask = table.size() - 1;
        std::size_t s = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & mask;
        while (table[s] != 0 && (table[s] >> 32) != key)
            s = (s + 1) & mask;
        return s;
    };
    const auto moveName = [&](const EntryScan& e) -> std::uint32_t {
        const std::uint64_t key = std::uint64_t {e.nameOffset} + 1;
        std::size_t s = slotFor(moved, key);
        if (moved[s] != 0)
            return static_cast<std::uint32_t>(moved[s]);
        if ((movedCount + 1) * 4 > moved.size() * 3) {
            std::vector<std::uint64_t> bigger(moved.size() * 2, 0);
            for (const std::uint64_t m : moved) {
                if (m != 0)
                    bigger[slotFor(bigger, m >> 32)] = m;
            }
            moved.swap(bigger);
            s = slotFor(moved, key);
        }
        const std::uint32_t offset = appendName(storedName(nameRecord(oldNames, e.nameOffset)));
        moved[s] = (key << 32) | offset;
        ++movedCount;
        return offset;
    };

    // Ascending, every live entry moves down or stays, onto a slot already read.
    for (std::size_t i = 0; i < oldCount; ++i) {
        const auto id = static_cast<EntryId>(i);
        if (scan(id).isDeleted())
            continue;
        EntryScan e = scan(id);
        EntryLinks l = links(id);
        e.parent = renumber(e.parent);
        if (e.isDir())
            l.childOrSize = renumber(l.childOrSize);
        l.nextSibling = renumber(l.nextSibling);
        e.nameOffset = moveName(e);
        const EntryId to = renumber(id);
        scanMut(to) = e;
        linksMut(to) = l;
        setModified(to, modified(id));
        setCreated(to, created(id));
    }
    for (EntryId& r : m_roots)
        r = renumber(r);
    std::erase_if(m_folderRecords, [&](auto& t) {
        t.first = renumber(t.first);
        t.second.remap(renumber);
        return t.first == kNoEntry;
    });
    for (DisplayName& d : m_displayNames)
        d.id = renumber(d.id);
    std::erase_if(m_displayNames, [](const DisplayName& d) { return d.id == kNoEntry; });
    for (FolderIcon& f : m_folderIcons)
        f.id = renumber(f.id);
    std::erase_if(m_folderIcons, [](const FolderIcon& f) { return f.id == kNoEntry; });

    m_count = live;
    m_scan.resize((live + kChunkSize - 1) >> kChunkBits); // frees the emptied chunks
    m_scan.shrink_to_fit();
    m_links.resize(m_scan.size());
    m_links.shrink_to_fit();
    m_times.resize(m_scan.size());
    m_times.shrink_to_fit();
    m_created.resize(m_scan.size());
    m_created.shrink_to_fit();
    m_childTables = decltype(m_childTables)(); // by old ids; rebuilt on demand
    if (m_tracking)
        loseChanges(); // by old ids too
    trimCaches();
    m_generation.fetch_add(1, std::memory_order_release);
    bumpTopology();
    bumpStructure();
    bumpSize();
    if (renumbered)
        renumbered([&](EntryId id) { return id < oldCount ? renumber(id) : kNoEntry; });
    return oldCount - live;
}

void FileIndex::internInsert(std::uint64_t slot, std::size_t hash) noexcept
{
    if ((m_internCount + 1) * 4 > m_intern.size() * 3) {
        std::vector<std::uint64_t> old(m_intern.size() * 2, 0);
        old.swap(m_intern);
        m_internCount = 0;
        for (const std::uint64_t s : old) {
            if (s != 0)
                internInsert(s, hashName(nameAt(slotOffset(s))));
        }
    }
    const std::size_t mask = m_intern.size() - 1;
    std::size_t i = hash & mask;
    while (m_intern[i] != 0)
        i = (i + 1) & mask;
    m_intern[i] = slot;
    ++m_internCount;
}

std::uint32_t FileIndex::storeName(std::string_view name)
{
    name = name.substr(0, kMaxName);
    if (m_intern.empty())
        return appendName(name);
    const std::size_t h = hashName(name);
    const std::size_t mask = m_intern.size() - 1;
    for (std::size_t i = h & mask; m_intern[i] != 0; i = (i + 1) & mask) {
        const std::uint64_t slot = m_intern[i];
        if (slotLength(slot) == name.size() && slotTag(slot) == tagOf(h) && nameAt(slotOffset(slot)) == name)
            return slotOffset(slot);
    }
    const std::uint32_t offset = appendName(name);
    internInsert(packSlot(offset, name.size(), tagOf(h)), h);
    return offset;
}

std::uint32_t FileIndex::appendName(std::string_view name)
{
    name = name.substr(0, kMaxName);
    // Length and extension length. An empty name (never on a disk) takes the
    // two-byte length: a zero byte ends the chunk, and every record is 3
    // bytes at least (name searches rely on that).
    const std::size_t head = !name.empty() && name.size() < 0x80 ? 2 : 3;
    if (m_nameUsed + head + name.size() > kNameChunkSize) {
        // Zeroed: the rest of a chunk reads as its end. Padding lets SIMD
        // name matching read a little past the last name.
        m_names.push_back(m_storage->allocate<char>(kNameChunkSize + text::kReadPastEnd, Storage::Tier::Hot));
        m_nameUsed = 0;
    }
    const auto offset = static_cast<std::uint32_t>(((m_names.size() - 1) << kNameChunkBits) + m_nameUsed);
    auto* p = reinterpret_cast<unsigned char*>(m_names.back().get() + m_nameUsed);
    if (head == 2) {
        *p++ = static_cast<unsigned char>(name.size());
    } else {
        *p++ = static_cast<unsigned char>(0x80 | (name.size() >> 8));
        *p++ = static_cast<unsigned char>(name.size() & 0xFF);
    }
    const std::uint8_t ext = extensionLength(name, false);
    *p++ = static_cast<unsigned char>((ext < 0x80 ? ext : 0) | (pinyin::hasHan(name) ? 0x80 : 0));
    std::memcpy(p, name.data(), name.size());
    m_nameUsed += head + name.size();
    return offset;
}

void FileIndex::link(EntryId parent, EntryId child)
{
    EntryLinks& p = linksMut(parent);
    const EntryId first = scan(parent).isDir() ? p.childOrSize : kNoEntry;
    scanMut(child).parent = parent;
    linksMut(child).nextSibling = first;
    p.childOrSize = child;
    if (!m_childTables.empty()) {
        if (const auto it = m_childTables.find(parent); it != m_childTables.end()) {
            ChildTable& table = it->second;
            if (const std::size_t slot = first != kNoEntry ? tableSlot(table, first) : kNoSlot; slot != kNoSlot)
                table.previous[slot] = child;
            tableInsert(table, child, kNoEntry);
        }
    }
}

// Before the child's name changes: its parent's ChildTable finds it by name.
void FileIndex::unlink(EntryId child)
{
    const EntryId parent = scan(child).parent;
    const EntryId next = links(child).nextSibling;
    if (parent == kNoEntry)
        return; // a root: in no list

    // The child before it: from the table of a big folder, else by walking
    // (which makes the table once the folder turns out to be big).
    ChildTable* table = nullptr;
    if (!m_childTables.empty()) {
        if (const auto it = m_childTables.find(parent); it != m_childTables.end())
            table = &it->second;
    }
    EntryId previous = kNoEntry;
    bool found = false;
    if (!table) {
        std::size_t walked = 0;
        for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
            found = c == child;
            if (found)
                break;
            previous = c;
            if (++walked == kChildTableMin) {
                table = &buildTable(parent);
                break;
            }
        }
    }
    if (table) {
        const std::size_t slot = tableSlot(*table, child);
        found = slot != kNoSlot;
        previous = found ? table->previous[slot] : kNoEntry;
    }
    linksMut(child).nextSibling = kNoEntry;
    if (!found)
        return; // not in the list (cannot happen)

    if (previous != kNoEntry)
        linksMut(previous).nextSibling = next;
    else
        linksMut(parent).childOrSize = next;
    if (table) {
        if (const std::size_t slot = next != kNoEntry ? tableSlot(*table, next) : kNoSlot; slot != kNoSlot)
            table->previous[slot] = previous;
        tableErase(*table, child);
    }
}

EntryId FileIndex::addRoot(std::string_view name)
{
    return addStored(kNoEntry, storeName(name), 0);
}

EntryId FileIndex::add(EntryId parent, std::string_view name, std::uint8_t flags)
{
    return addStored(parent, storeName(name), flags);
}

EntryId FileIndex::addStored(EntryId parent, std::uint32_t nameOffset, std::uint8_t flags)
{
    const EntryId id = allocate();
    EntryScan& e = scanMut(id);
    e = EntryScan {};
    linksMut(id) = EntryLinks {};
    setModified(id, 0); // a slot freed by compact() may be used again
    setCreated(id, 0);
    e.nameOffset = nameOffset;
    if (parent == kNoEntry) {
        e.flags = static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::Root | hanFlag(*this, nameOffset));
        m_roots.push_back(id);
    } else {
        e.flags = static_cast<std::uint8_t>((flags & ~(EntryFlag::Deleted | EntryFlag::Root | EntryFlag::Han)) | hanFlag(*this, nameOffset));
        link(parent, id);
        if (!e.isDir())
            noteChanged(id);
    }
    if (m_bulkDepth > 0)
        ++m_bulkLive;
    else
        m_live.fetch_add(1, std::memory_order_relaxed);
    bumpTopology();
    if (e.isDir())
        bumpStructure();
    bumpSize();
    return id;
}

void FileIndex::endBulk() noexcept
{
    if (--m_bulkDepth != 0)
        return;
    m_live.fetch_add(m_bulkLive, std::memory_order_relaxed);
    m_bulkLive = 0;
    if (m_bulkTopology)
        bumpVersion(m_topologyVersion);
    if (m_bulkStructure)
        bumpVersion(m_structureVersion);
    if (m_bulkSize)
        bumpVersion(m_sizeVersion);
    m_bulkTopology = m_bulkStructure = m_bulkSize = false;
}

std::size_t FileIndex::remove(EntryId id)
{
    if (id >= m_count || scan(id).isDeleted())
        return 0;
    const bool wasDir = scan(id).isDir();
    unlink(id);
    if (scan(id).flags & EntryFlag::Root) {
        std::erase(m_roots, id);
        std::erase_if(m_folderRecords, [id](const auto& t) { return t.first == id; });
    }

    std::size_t removed = 0;
    std::vector<EntryId> stack {id};
    while (!stack.empty()) {
        const EntryId cur = stack.back();
        stack.pop_back();
        EntryScan& e = scanMut(cur);
        if (e.isDeleted())
            continue;
        e.flags |= EntryFlag::Deleted;
        ++removed;
        if (!e.isDir())
            noteChanged(cur);
        else if (!m_childTables.empty())
            m_childTables.erase(cur);
        for (EntryId c = e.isDir() ? links(cur).childOrSize : kNoEntry; c != kNoEntry; c = links(c).nextSibling)
            stack.push_back(c);
    }
    m_live.fetch_sub(removed, std::memory_order_relaxed);
    bumpTopology();
    if (wasDir)
        bumpStructure();
    bumpSize();
    return removed;
}

bool FileIndex::move(EntryId id, EntryId newParent, std::string_view newName)
{
    if (id >= m_count || newParent >= m_count)
        return false;
    if (scan(id).isDeleted() || scan(newParent).isDeleted() || !scan(newParent).isDir())
        return false;
    for (EntryId p = newParent; p != kNoEntry; p = scan(p).parent) {
        if (p == id)
            return false; // would move a folder into itself
    }
    const bool wasDir = scan(id).isDir();
    const EntryId oldParent = scan(id).parent;
    const bool nameChanged = name(id) != newName;
    if (!wasDir)
        noteChanged(id);
    else if (m_tracking && !m_changesLost) {
        if (rootOf(id) != rootOf(newParent))
            loseChanges(); // the files in it are on another volume now
        else if (oldParent != newParent || nameChanged)
            m_foldersMoved = true;
    }
    unlink(id); // under the old name
    if (nameChanged) {
        const std::uint32_t offset = storeName(newName);
        EntryScan& e = scanMut(id);
        e.nameOffset = offset;
        e.flags = static_cast<std::uint8_t>((e.flags & ~EntryFlag::Han) | hanFlag(*this, offset));
    }
    link(newParent, id); // under the new one
    bumpTopology();
    if (wasDir)
        bumpStructure();
    if (oldParent != newParent)
        bumpSize();
    if (nameChanged && m_hasAccel.load(std::memory_order_acquire))
        noteAccelMoved(id);
    return true;
}

void FileIndex::setFlags(EntryId id, std::uint8_t flags)
{
    EntryScan& e = scanMut(id);
    // What the index itself tracks stays; the rest comes from the caller.
    constexpr std::uint8_t kOwn = EntryFlag::Deleted | EntryFlag::Root | EntryFlag::Directory | EntryFlag::Han;
    const std::uint8_t before = e.flags;
    e.flags = static_cast<std::uint8_t>((e.flags & kOwn) | (flags & ~kOwn));
    if (e.flags != before) {
        bumpTopology();
        if (!e.isDir())
            noteChanged(id);
    }
}

EntryId FileIndex::rootOf(EntryId id) const noexcept
{
    while (scan(id).parent != kNoEntry)
        id = scan(id).parent;
    return id;
}

FileIndex::Changes FileIndex::takeChanges()
{
    const std::lock_guard taking(m_changesTaking);
    Changes out;
    out.complete = m_tracking && !m_changesLost;
    if (out.complete) {
        out.files.swap(m_changes);
        std::sort(out.files.begin(), out.files.end());
        out.files.erase(std::unique(out.files.begin(), out.files.end()), out.files.end());
    } else {
        std::vector<EntryId>().swap(m_changes);
    }
    m_tracking = true;
    m_changesLost = false;
    out.foldersMoved = std::exchange(m_foldersMoved, false);
    return out;
}

void FileIndex::setFolderRecord(EntryId root, std::uint32_t record, EntryId folder)
{
    if (record == 0)
        return;
    for (auto& [r, table] : m_folderRecords) {
        if (r == root) {
            table.set(record, folder);
            return;
        }
    }
    m_folderRecords.emplace_back(root, RecordTable {}).second.set(record, folder);
}

EntryId FileIndex::folderByRecord(EntryId root, std::uint32_t record) const noexcept
{
    const RecordTable* table = folderRecords(root);
    const EntryId id = table ? table->find(record) : kNoEntry;
    if (id >= m_count || entry(id).isDeleted() || !entry(id).isDir())
        return kNoEntry; // removed since (deleted, or moved out of the index)
    return id;
}

void FileIndex::forgetFolderRecord(EntryId root, std::uint32_t record) noexcept
{
    for (auto& [r, table] : m_folderRecords) {
        if (r == root)
            table.erase(record);
    }
}

const RecordTable* FileIndex::folderRecords(EntryId root) const noexcept
{
    for (const auto& [r, table] : m_folderRecords) {
        if (r == root)
            return &table;
    }
    return nullptr;
}

EntryId FileIndex::tableFind(const ChildTable& table, std::string_view childName, bool exactCase) const noexcept
{
    const std::size_t mask = table.buckets.size() - 1;
    for (std::size_t i = foldedHash(childName) & mask; table.buckets[i] != kNoEntry; i = (i + 1) & mask) {
        const std::string_view candidate = name(table.buckets[i]);
        if (exactCase ? candidate == childName : text::equalsIgnoreAsciiCase(candidate, childName))
            return table.buckets[i];
    }
    return kNoEntry;
}

std::size_t FileIndex::tableSlot(const ChildTable& table, EntryId child) const noexcept
{
    if (table.buckets.empty())
        return kNoSlot;
    const std::size_t mask = table.buckets.size() - 1;
    for (std::size_t i = foldedHash(name(child)) & mask; table.buckets[i] != kNoEntry; i = (i + 1) & mask) {
        if (table.buckets[i] == child)
            return i;
    }
    return kNoSlot;
}

void FileIndex::tableInsert(ChildTable& table, EntryId child, EntryId previous)
{
    if ((table.count + 1) * 2 > table.buckets.size()) { // at most half full
        std::vector<EntryId> old(std::max<std::size_t>(table.buckets.size() * 2, kChildTableMin * 4), kNoEntry);
        std::vector<EntryId> oldPrevious(old.size(), kNoEntry);
        old.swap(table.buckets);
        oldPrevious.swap(table.previous);
        table.count = 0;
        for (std::size_t i = 0; i < old.size(); ++i) {
            if (old[i] != kNoEntry)
                tableInsert(table, old[i], oldPrevious[i]);
        }
    }
    const std::size_t mask = table.buckets.size() - 1;
    std::size_t i = foldedHash(name(child)) & mask;
    while (table.buckets[i] != kNoEntry)
        i = (i + 1) & mask;
    table.buckets[i] = child;
    table.previous[i] = previous;
    ++table.count;
}

void FileIndex::tableErase(ChildTable& table, EntryId child) noexcept
{
    std::size_t i = tableSlot(table, child);
    if (i == kNoSlot)
        return;
    // Backward-shift deletion, as in RecordTable::erase.
    const std::size_t mask = table.buckets.size() - 1;
    for (std::size_t j = (i + 1) & mask; table.buckets[j] != kNoEntry; j = (j + 1) & mask) {
        const std::size_t h = foldedHash(name(table.buckets[j])) & mask;
        const bool movable = i <= j ? (h <= i || h > j) : (h <= i && h > j);
        if (movable) {
            table.buckets[i] = table.buckets[j];
            table.previous[i] = table.previous[j];
            i = j;
        }
    }
    table.buckets[i] = kNoEntry;
    table.previous[i] = kNoEntry;
    --table.count;
}

FileIndex::ChildTable& FileIndex::buildTable(EntryId parent)
{
    ChildTable& table = m_childTables[parent];
    EntryId previous = kNoEntry;
    for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
        tableInsert(table, c, previous);
        previous = c;
    }
    return table;
}

EntryId FileIndex::findChild(EntryId parent, std::string_view childName, bool exactCase) const
{
    if (parent >= m_count)
        return kNoEntry;
    if (const auto it = m_childTables.find(parent); it != m_childTables.end())
        return tableFind(it->second, childName, exactCase);
    for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
        if (exactCase ? name(c) == childName : text::equalsIgnoreAsciiCase(name(c), childName))
            return c;
    }
    return kNoEntry;
}

EntryId FileIndex::childForUpdate(EntryId parent, std::string_view childName, bool exactCase)
{
    if (parent >= m_count)
        return kNoEntry;
    if (const auto it = m_childTables.find(parent); it != m_childTables.end())
        return tableFind(it->second, childName, exactCase);
    std::size_t walked = 0;
    for (EntryId c = entry(parent).firstChild(); c != kNoEntry; c = entry(c).nextSibling) {
        if (exactCase ? name(c) == childName : text::equalsIgnoreAsciiCase(name(c), childName))
            return c;
        if (++walked == kChildTableMin) // a big folder: index its children once, so the next lookups are quick
            return tableFind(buildTable(parent), childName, exactCase);
    }
    return kNoEntry;
}

EntryId FileIndex::findPath(std::wstring_view path) const
{
    return walkPath(path, [this](EntryId parent, std::string_view name, bool exact) { return findChild(parent, name, exact); });
}

EntryId FileIndex::pathForUpdate(std::wstring_view path)
{
    return walkPath(
        path, [this](EntryId parent, std::string_view name, bool exact) { return childForUpdate(parent, name, exact); });
}

// The share root `path` is in ("\\host\share" or a folder in it), and where
// in `path` it ends. With roots for both a share and a folder in it, the
// longer one.
std::pair<EntryId, std::size_t> FileIndex::shareRootOf(std::wstring_view path) const
{
    std::pair<EntryId, std::size_t> best {kNoEntry, 0};
    std::u16string wide;
    for (EntryId r : m_roots) {
        const std::string_view rn = name(r);
        if (!rn.starts_with("\\\\"))
            continue;
        wide.clear();
        wtf8::decodeAppend(wide, rn);
        if (wide.size() <= best.second || path.size() < wide.size()
            || (path.size() > wide.size() && path[wide.size()] != L'\\' && path[wide.size()] != L'/'))
            continue;
        const bool same = !unc::wslDistribution(wtf8::wview(wide)).empty()
            ? unc::contains(wtf8::wview(wide), path)
            : std::equal(wide.begin(), wide.end(), path.begin(), [](char16_t a, wchar_t b) {
            return a == b || (b == L'/' && a == u'\\')
                || std::towupper(static_cast<wint_t>(a)) == std::towupper(static_cast<wint_t>(b));
        });
        if (same)
            best = {r, wide.size()};
    }
    return best;
}

template <typename Lookup> EntryId FileIndex::walkPath(std::wstring_view path, Lookup&& lookup) const
{
    const bool exact = !unc::wslDistribution(path).empty();
    const std::wstring canonical = exact ? unc::normalize(path) : std::wstring();
    if (exact)
        path = canonical;
    EntryId cur = kNoEntry;
    std::size_t i = 2;
    if (path.starts_with(L"\\\\")) {
        std::tie(cur, i) = shareRootOf(path);
    } else {
        if (path.size() < 2 || path[1] != L':')
            return kNoEntry;
        const auto drive = static_cast<unsigned char>(std::towupper(path[0]) & 0x7F);
        for (EntryId r : m_roots) {
            const std::string_view rn = name(r);
            if (rn.size() >= 2 && text::fold(rn[0]) == text::fold(static_cast<char>(drive)) && rn[1] == ':') {
                cur = r;
                break;
            }
        }
    }
    if (cur == kNoEntry)
        return kNoEntry;

    std::string component;
    while (i < path.size()) {
        while (i < path.size() && (path[i] == L'\\' || path[i] == L'/'))
            ++i;
        std::size_t j = i;
        while (j < path.size() && path[j] != L'\\' && path[j] != L'/')
            ++j;
        if (j == i)
            break;
        component.clear();
        wtf8::append(component, wtf8::view(path.substr(i, j - i)));
        cur = lookup(cur, component, exact);
        if (cur == kNoEntry)
            return kNoEntry;
        i = j;
    }
    return cur;
}

std::u16string FileIndex::path16(EntryId id) const
{
    std::u16string out;
    appendPath16(id, out);
    return out;
}

void FileIndex::appendPath16(EntryId id, std::u16string& out) const
{
    EntryId chain[64];
    std::vector<EntryId> deep;
    std::size_t n = 0;
    for (EntryId cur = id; cur != kNoEntry; cur = scan(cur).parent) {
        if (n < std::size(chain))
            chain[n++] = cur;
        else
            deep.push_back(cur);
    }
    const std::size_t start = out.size();
    auto appendName = [&](EntryId e) {
        if (out.size() > start)
            out.push_back(u'\\');
        wtf8::decodeAppend(out, name(e));
    };
    for (auto it = deep.rbegin(); it != deep.rend(); ++it)
        appendName(*it);
    for (std::size_t k = n; k-- > 0;)
        appendName(chain[k]);
    if (n == 1 && deep.empty())
        out.push_back(u'\\'); // a volume root: "C:\"
}

QString FileIndex::path(EntryId id) const
{
    const std::u16string p = path16(id);
    return QString(reinterpret_cast<const QChar*>(p.data()), static_cast<qsizetype>(p.size()));
}

std::wstring FileIndex::wpath(EntryId id) const
{
    const std::u16string p = path16(id);
    return std::wstring(p.begin(), p.end());
}

int FileIndex::depth(EntryId id) const noexcept
{
    int d = 0;
    for (EntryId cur = scan(id).parent; cur != kNoEntry; cur = scan(cur).parent)
        ++d;
    return d;
}

const FileIndex::DisplayName* FileIndex::findDisplayName(EntryId id) const noexcept
{
    if (m_displayNames.empty() || id == kNoEntry)
        return nullptr;
    const auto it = std::lower_bound(m_displayNames.begin(), m_displayNames.end(), id,
        [](const DisplayName& entry, EntryId key) { return entry.id < key; });
    return it != m_displayNames.end() && it->id == id ? &*it : nullptr;
}

std::string_view FileIndex::displayName(EntryId id) const noexcept
{
    if (const DisplayName* entry = findDisplayName(id))
        return entry->name;
    return {};
}

std::string_view FileIndex::displayNameOrName(EntryId id) const noexcept
{
    if (const DisplayName* entry = findDisplayName(id))
        return entry->name;
    return name(id);
}

bool FileIndex::setDisplayNames(std::vector<DisplayName> entries)
{
    std::erase_if(entries, [](const DisplayName& d) { return d.id == kNoEntry || d.name.empty(); });
    std::ranges::sort(entries, [](const DisplayName& a, const DisplayName& b) { return a.id < b.id; });
    entries.erase(std::unique(entries.begin(), entries.end(),
                      [](const DisplayName& a, const DisplayName& b) { return a.id == b.id; }),
        entries.end());
    if (entries == m_displayNames)
        return false;
    m_displayNames = std::move(entries);
    return true;
}

void FileIndex::setDisplayName(EntryId id, std::string_view display)
{
    if (id == kNoEntry)
        return;
    const auto it = std::lower_bound(m_displayNames.begin(), m_displayNames.end(), id,
        [](const DisplayName& entry, EntryId key) { return entry.id < key; });
    if (display.empty()) {
        if (it != m_displayNames.end() && it->id == id)
            m_displayNames.erase(it);
        return;
    }
    DisplayName updated {id, std::string(display), pinyin::hasHan(display)};
    if (it != m_displayNames.end() && it->id == id)
        *it = std::move(updated);
    else
        m_displayNames.insert(it, std::move(updated));
}

const FileIndex::FolderIcon* FileIndex::findFolderIcon(EntryId id) const noexcept
{
    if (m_folderIcons.empty() || id == kNoEntry)
        return nullptr;
    const auto it = std::lower_bound(m_folderIcons.begin(), m_folderIcons.end(), id,
        [](const FolderIcon& entry, EntryId key) { return entry.id < key; });
    return it != m_folderIcons.end() && it->id == id ? &*it : nullptr;
}

std::string_view FileIndex::folderIcon(EntryId id) const noexcept
{
    if (const FolderIcon* entry = findFolderIcon(id))
        return entry->spec;
    return {};
}

bool FileIndex::setFolderIcons(std::vector<FolderIcon> entries)
{
    std::erase_if(entries, [](const FolderIcon& f) { return f.id == kNoEntry || f.spec.empty(); });
    std::ranges::sort(entries, [](const FolderIcon& a, const FolderIcon& b) { return a.id < b.id; });
    entries.erase(std::unique(entries.begin(), entries.end(),
                      [](const FolderIcon& a, const FolderIcon& b) { return a.id == b.id; }),
        entries.end());
    if (entries == m_folderIcons)
        return false;
    m_folderIcons = std::move(entries);
    return true;
}

void FileIndex::setFolderIcon(EntryId id, std::string_view spec)
{
    if (id == kNoEntry)
        return;
    const auto it = std::lower_bound(m_folderIcons.begin(), m_folderIcons.end(), id,
        [](const FolderIcon& entry, EntryId key) { return entry.id < key; });
    if (spec.empty()) {
        if (it != m_folderIcons.end() && it->id == id)
            m_folderIcons.erase(it);
        return;
    }
    FolderIcon updated {id, std::string(spec)};
    if (it != m_folderIcons.end() && it->id == id)
        *it = std::move(updated);
    else
        m_folderIcons.insert(it, std::move(updated));
}

} // namespace ws
