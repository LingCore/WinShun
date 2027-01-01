#include "NameSearch.h"
#include "SearchAccel.h"
#include "UnderFolder.h"

#include "FolderSize.h"
#include "NameFold.h"
#include "Pinyin.h"
#include "TextUtil.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ws {

NameMatchCache::Lookup NameMatchCache::find(const NameMatcher& matcher, const NameMatcher::CacheSignature& sig)
{
    if (!sig.cacheable)
        return {};
    const std::lock_guard lock(m_mutex);
    Slot* parent = nullptr;
    for (Slot& slot : m_entries) {
        if (slot.sig.fullKey == sig.fullKey) {
            slot.lastUse = ++m_clock;
            return {slot.names, true};
        }
        if ((!parent || slot.names->size() < parent->names->size()) && matcher.canNarrowFrom(slot.sig))
            parent = &slot;
    }
    if (!parent)
        return {};
    parent->lastUse = ++m_clock;
    return {parent->names, false};
}

void NameMatchCache::store(const NameMatcher::CacheSignature& sig, const Names& names)
{
    constexpr std::size_t kMaxSlots = 8;
    constexpr std::size_t kMaxNamesPerSlot = 262'144;
    if (!sig.cacheable || !names || names->size() > kMaxNamesPerSlot)
        return;
    const std::lock_guard lock(m_mutex);
    for (Slot& slot : m_entries) {
        if (slot.sig.fullKey == sig.fullKey) {
            slot.names = names;
            slot.lastUse = ++m_clock;
            return;
        }
    }
    if (m_entries.size() >= kMaxSlots)
        *std::ranges::min_element(m_entries, {}, &Slot::lastUse) = {sig, names, ++m_clock};
    else
        m_entries.push_back({sig, names, ++m_clock});
}

namespace {

constexpr std::size_t kSliceSize = 16384; // divides FileIndex::kChunkSize
static_assert(FileIndex::kChunkSize % kSliceSize == 0);

constexpr int kLowPriorityCost = 35; // under system, program and tool folders

// Ranking signals that do not depend on the query.
int staticBonus(const EntryScan& e) noexcept
{
    int bonus = 0;
    if (e.isDir())
        bonus += 2;
    if (e.flags & EntryFlag::LowPriority)
        bonus -= kLowPriorityCost;
    if (e.flags & EntryFlag::Hidden)
        bonus -= 15;
    return bonus;
}

// What a file of a type listed first (PreferredTypes) scores more; 0 for
// any other. Named just what was typed, it is the program asked for: what
// being in a program folder took off is given back. Asked for matches only.
int preferredBonus(const FileIndex& index, const EntryScan& e, const NameMatcher& matcher, const PreferredTypes& preferred)
{
    std::size_t extLength = 0;
    const std::string_view name = index.fileName(e, extLength);
    if (extLength == 0 || !preferred.has(name.substr(name.size() - extLength)))
        return 0;
    int bonus = PreferredTypes::kBonus;
    if ((e.flags & EntryFlag::LowPriority) && matcher.isExactName(name, false))
        bonus += kLowPriorityCost;
    return bonus;
}

// When written, as the order wants it: the larger the sooner. Oldest first
// turns the time round; a time not known (0) comes last both ways.
template <RankBy By> constexpr std::uint32_t timeKey(FileTime modified) noexcept
{
    if constexpr (By == RankBy::Oldest)
        return modified == 0 ? 0 : ~modified;
    else
        return modified;
}

// By how well they match, a tie to the one written last; or by when they
// were written, a tie to the better match. Then by id, so that the order
// never depends on how the slices were split.
template <RankBy By> bool better(const NameHit& a, const NameHit& b) noexcept
{
    if constexpr (By == RankBy::Match) {
        if (a.fuzzy != b.fuzzy)
            return !a.fuzzy; // normal hits always rank before fuzzy-only hits
        if (a.exactSuffix != b.exactSuffix)
            return a.exactSuffix; // before the per-slice limit and any folder penalties
        if (a.score != b.score)
            return a.score > b.score;
        if (a.modified != b.modified)
            return a.modified > b.modified;
    } else {
        if (a.modified != b.modified)
            return timeKey<By>(a.modified) > timeKey<By>(b.modified);
        if (a.score != b.score)
            return a.score > b.score;
    }
    return a.id < b.id;
}

// Fixed-capacity min-heap holding the best hits seen so far.
template <RankBy By> class TopK {
public:
    explicit TopK(std::size_t capacity)
        : m_capacity(capacity)
    {
        m_heap.reserve(std::min<std::size_t>(capacity, 4096));
    }

    std::size_t size() const noexcept { return m_heap.size(); }
    bool full() const noexcept { return m_heap.size() >= m_capacity; }

    // Whether a hit could still make it, from what is known before its last
    // adjustments (they only lower the score).
    bool mayAccept(int score, FileTime modified) const noexcept
    {
        if (m_heap.size() < m_capacity)
            return true;
        if constexpr (By == RankBy::Match)
            return score >= m_heap.front().score;
        else
            return timeKey<By>(modified) >= timeKey<By>(m_heap.front().modified);
    }

    void push(const NameHit& hit)
    {
        if (m_heap.size() < m_capacity) {
            m_heap.push_back(hit);
            std::push_heap(m_heap.begin(), m_heap.end(), better<By>);
        } else if (better<By>(hit, m_heap.front())) {
            std::pop_heap(m_heap.begin(), m_heap.end(), better<By>);
            m_heap.back() = hit;
            std::push_heap(m_heap.begin(), m_heap.end(), better<By>);
        }
    }

    void clear() noexcept { m_heap.clear(); }

    std::vector<NameHit> take() { return std::move(m_heap); }

private:
    std::size_t m_capacity;
    std::vector<NameHit> m_heap;
};

// Which of the index's stored names pass a test (fallback path for mapped or
// >10M-entry indexes where SearchAccel is not built).
class NameBits {
public:
    template <typename Classify>
    bool build(const FileIndex& index, WorkerPool& pool, const std::function<bool()>& isCancelled, bool trackFuzzy,
        Classify&& classify)
    {
        const std::size_t chunks = index.nameChunkCount();
        m_words.resize(chunks * kWordsPerChunk);
        m_hasFuzzy = trackFuzzy;
        if (trackFuzzy)
            m_fuzzyOnly.resize(chunks * kWordsPerChunk);
        std::atomic<bool> cancelled {false};
        pool.parallelFor(chunks, [&](std::size_t chunk) {
            if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            std::fill_n(m_words.data() + chunk * kWordsPerChunk, kWordsPerChunk, 0);
            if (trackFuzzy)
                std::fill_n(m_fuzzyOnly.data() + chunk * kWordsPerChunk, kWordsPerChunk, 0);
            NameMatcher::NameScan scan;
            index.forEachNameWithTraits(chunk, [&](std::uint32_t offset, std::string_view name, std::size_t extLen, bool han) {
                const auto kind = classify(name, extLen, han, scan);
                if (kind != NameMatcher::NameCandidate::None) {
                    const std::size_t bit = bitOf(offset);
                    const std::uint64_t mask = std::uint64_t {1} << (bit & 63);
                    m_words[bit >> 6] |= mask;
                    if (trackFuzzy && kind == NameMatcher::NameCandidate::FuzzyOnly)
                        m_fuzzyOnly[bit >> 6] |= mask;
                }
            });
        });
        return !cancelled.load();
    }

    bool has(std::uint32_t nameOffset) const noexcept
    {
        const std::size_t bit = bitOf(nameOffset);
        return (m_words[bit >> 6] >> (bit & 63)) & 1;
    }

    bool isFuzzyOnly(std::uint32_t nameOffset) const noexcept
    {
        if (!m_hasFuzzy)
            return false;
        const std::size_t bit = bitOf(nameOffset);
        return (m_fuzzyOnly[bit >> 6] >> (bit & 63)) & 1;
    }

    static NameBits& forThisThread()
    {
        thread_local NameBits bits;
        return bits;
    }

private:
    static constexpr std::size_t kMinRecord = 3;
    static constexpr std::size_t kWordsPerChunk = (FileIndex::kNameChunkSize / kMinRecord + 63) / 64;
    static std::size_t bitOf(std::uint32_t offset) noexcept
    {
        return (offset >> FileIndex::kNameChunkBits) * kWordsPerChunk * 64
            + (offset & (FileIndex::kNameChunkSize - 1)) / kMinRecord;
    }

    bool m_hasFuzzy = false;
    std::vector<std::uint64_t> m_words;
    std::vector<std::uint64_t> m_fuzzyOnly;
};

// ---- SearchAccel builder & per-index PrefixCache ---------------------------

struct LocalExtSlot {
    std::uint64_t hash = 0;
    std::uint32_t sampleNameId = 0;
    std::uint32_t count = 0;
    std::uint32_t globalSlot = 0;
    std::uint32_t writePos = 0;
};

class LocalExtTable {
public:
    LocalExtTable() : m_slots(1024) {}

    void add(const FileIndex& index, const std::vector<std::uint32_t>& nameOffsets,
        std::string_view ext, std::uint64_t hash, std::uint32_t nameId)
    {
        if ((m_count + 1) * 2 > m_slots.size())
            grow();
        const std::size_t mask = m_slots.size() - 1;
        for (std::size_t s = static_cast<std::size_t>(hash) & mask;; s = (s + 1) & mask) {
            LocalExtSlot& slot = m_slots[s];
            if (slot.hash == 0) {
                slot.hash = hash;
                slot.sampleNameId = nameId;
                slot.count = 1;
                ++m_count;
                return;
            }
            if (slot.hash == hash) {
                std::size_t sExtLen = 0;
                const std::string_view sample = index.nameWithExt(nameOffsets[slot.sampleNameId], sExtLen);
                if (sExtLen == ext.size()
                    && text::equalsIgnoreAsciiCase(sample.substr(sample.size() - sExtLen), ext)) {
                    ++slot.count;
                    return;
                }
            }
        }
    }

    LocalExtSlot* find(const FileIndex& index, const std::vector<std::uint32_t>& nameOffsets,
        std::string_view ext, std::uint64_t hash) noexcept
    {
        const std::size_t mask = m_slots.size() - 1;
        for (std::size_t s = static_cast<std::size_t>(hash) & mask; m_slots[s].hash != 0; s = (s + 1) & mask) {
            LocalExtSlot& slot = m_slots[s];
            if (slot.hash == hash) {
                std::size_t sExtLen = 0;
                const std::string_view sample = index.nameWithExt(nameOffsets[slot.sampleNameId], sExtLen);
                if (sExtLen == ext.size()
                    && text::equalsIgnoreAsciiCase(sample.substr(sample.size() - sExtLen), ext))
                    return &slot;
            }
        }
        return nullptr;
    }

    std::vector<LocalExtSlot>& items() noexcept { return m_slots; }

private:
    void grow()
    {
        std::vector<LocalExtSlot> bigger(m_slots.size() * 2);
        const std::size_t mask = bigger.size() - 1;
        for (const LocalExtSlot& old : m_slots) {
            if (old.hash == 0)
                continue;
            std::size_t s = static_cast<std::size_t>(old.hash) & mask;
            while (bigger[s].hash != 0)
                s = (s + 1) & mask;
            bigger[s] = old;
        }
        m_slots.swap(bigger);
    }

    std::vector<LocalExtSlot> m_slots;
    std::size_t m_count = 0;
};

std::shared_ptr<const SearchAccel> buildSearchAccel(const FileIndex& index, WorkerPool& pool)
{
    const std::size_t slotCount = index.slotCount();
    const std::size_t chunks = index.nameChunkCount();
    auto accel = std::make_shared<SearchAccel>();
    accel->indexedSlots = slotCount;
    accel->indexedNameChunks = chunks;
    accel->generation = index.generation();
    accel->chunkFirstName.resize(chunks + 1, 0);
    accel->chunkUsedBytes.resize(chunks, 0);
    accel->chunkHanStart.resize(chunks + 1, 0);
    accel->chunkProgStart.resize(chunks + 1, 0);

    if (chunks == 0 || slotCount == 0)
        return accel;

    // Pass 1A: count distinct names, Han names, and program names per chunk.
    std::vector<std::uint32_t> chunkNames(chunks, 0);
    std::vector<std::uint32_t> chunkHan(chunks, 0);
    std::vector<std::uint32_t> chunkProg(chunks, 0);
    pool.parallelFor(chunks, [&](std::size_t c) {
        const char* const base = index.nameChunkData(c);
        std::size_t at = 0;
        std::uint32_t names = 0;
        std::uint32_t hans = 0;
        std::uint32_t progs = 0;
        while (at < FileIndex::kNameChunkSize && base[at] != 0) {
            const std::string_view nm = FileIndex::storedNameView(base + at);
            const auto traits = static_cast<unsigned char>(nm.data()[-1]);
            const std::size_t extLen = traits & 0x7Fu;
            if (traits & 0x80u)
                ++hans;
            if (extLen == 3 && nm.size() > 4 && SearchAccel::isProgramExt(nm.substr(nm.size() - 3)))
                ++progs;
            ++names;
            at = static_cast<std::size_t>(nm.data() + nm.size() - base);
        }
        chunkNames[c] = names;
        chunkHan[c] = hans;
        chunkProg[c] = progs;
        accel->chunkUsedBytes[c] = static_cast<std::uint32_t>(at);
    });

    std::uint32_t totalNames = 0;
    std::uint32_t totalHan = 0;
    std::uint32_t totalProg = 0;
    for (std::size_t c = 0; c < chunks; ++c) {
        accel->chunkFirstName[c] = totalNames;
        accel->chunkHanStart[c] = totalHan;
        accel->chunkProgStart[c] = totalProg;
        totalNames += chunkNames[c];
        totalHan += chunkHan[c];
        totalProg += chunkProg[c];
    }
    accel->chunkFirstName[chunks] = totalNames;
    accel->chunkHanStart[chunks] = totalHan;
    accel->chunkProgStart[chunks] = totalProg;
    accel->distinctNames = totalNames;
    accel->distinctHanNames = totalHan;
    accel->distinctProgramNames = totalProg;
    if (totalNames == 0)
        return accel;

    accel->nameOffsets.resize(totalNames);
    accel->variantNames.resize(chunks);
    accel->blockFirstName.assign(chunks * SearchAccel::kBlocksPerChunk, SearchAccel::kNoName);

    // Pass 1B: fill nameOffsets and blockFirstName. Pinyin masks, program
    // names, the extension table and the NameId -> EntryId CSR are built on
    // first use by ensureSearchAccelNames / Ext / Entries below.
    pool.parallelFor(chunks, [&](std::size_t c) {
        const char* const base = index.nameChunkData(c);
        const std::uint32_t used = accel->chunkUsedBytes[c];
        const auto chunkBase = static_cast<std::uint32_t>(c << FileIndex::kNameChunkBits);
        std::uint32_t nid = accel->chunkFirstName[c];
        std::uint32_t* const blocks = accel->blockFirstName.data() + c * SearchAccel::kBlocksPerChunk;
        std::size_t nextBlock = 0;
        std::uint32_t prevNid = nid;
        std::size_t at = 0;
        while (at < used && base[at] != 0) {
            while (nextBlock < SearchAccel::kBlocksPerChunk && (nextBlock << SearchAccel::kBlockBits) < at)
                blocks[nextBlock++] = prevNid;
            const std::string_view nm = FileIndex::storedNameView(base + at);
            accel->nameOffsets[nid] = chunkBase + static_cast<std::uint32_t>(at);
            accel->variantNames[c].add(nid, namefold::alternate(nm));
            prevNid = nid++;
            at = static_cast<std::size_t>(nm.data() + nm.size() - base);
        }
        while (nextBlock < SearchAccel::kBlocksPerChunk && (nextBlock << SearchAccel::kBlockBits) < at)
            blocks[nextBlock++] = prevNid;
    });

    return accel;
}

void ensureSearchAccelNames(const FileIndex& index, const SearchAccel& accel, WorkerPool& pool,
    bool wantPinyin, bool wantInitials, bool wantChinese = false)
{
    // Numbers alone use program initials, syllable marks use pinyin. When
    // both are needed, keep building them in a single pass over the names.
    const auto wanted = static_cast<std::uint8_t>((wantPinyin ? SearchAccel::kLazyHan : 0)
        | (wantInitials ? SearchAccel::kLazyPrograms : 0) | (wantChinese ? SearchAccel::kLazyChinese : 0));
    if ((accel.lazyBuilt.load(std::memory_order_acquire) & wanted) == wanted)
        return;
    const std::lock_guard<std::mutex> lock(accel.lazyMutex);
    const auto missing = wanted & ~accel.lazyBuilt.load(std::memory_order_relaxed);
    if (!missing)
        return;
    const bool buildChinese = missing & SearchAccel::kLazyChinese;
    const bool buildHan = missing & SearchAccel::kLazyHan;
    const bool buildProg = missing & SearchAccel::kLazyPrograms;
    const std::size_t chunks = accel.indexedNameChunks;
    std::vector<SearchAccel::Variants> localChinese(buildChinese ? chunks : 0);
    std::vector<SearchAccel::HanName> localHan(buildHan ? accel.distinctHanNames : 0);
    std::vector<std::uint32_t> localProg(buildProg ? accel.distinctProgramNames : 0);
    pool.parallelFor(chunks, [&](std::size_t c) {
        const bool han = (buildHan || buildChinese) && accel.chunkHanStart[c] != accel.chunkHanStart[c + 1];
        const bool prog = buildProg && accel.chunkProgStart[c] != accel.chunkProgStart[c + 1];
        if (!han && !prog)
            return;
        const std::uint32_t used = accel.chunkUsedBytes[c];
        const char* const base = index.nameChunkData(c);
        std::uint32_t nid = accel.chunkFirstName[c];
        std::uint32_t hanIdx = accel.chunkHanStart[c];
        std::uint32_t progIdx = accel.chunkProgStart[c];
        std::size_t at = 0;
        while (at < used && base[at] != 0) {
            const std::string_view nm = FileIndex::storedNameView(base + at);
            const auto traits = static_cast<unsigned char>(nm.data()[-1]);
            const std::size_t extLen = traits & 0x7Fu;
            if (han && (traits & 0x80u)) {
                if (buildHan)
                    localHan[hanIdx++] = {nid, pinyin::masksUtf8(nm)};
                if (buildChinese)
                    localChinese[c].add(nid, namefold::chineseAlternate(nm));
            }
            if (prog && extLen == 3 && nm.size() > 4 && SearchAccel::isProgramExt(nm.substr(nm.size() - 3)))
                localProg[progIdx++] = nid;
            ++nid;
            at = static_cast<std::size_t>(nm.data() + nm.size() - base);
        }
    });
    if (buildChinese)
        accel.chineseNames.swap(localChinese);
    if (buildHan)
        accel.hanNames.swap(localHan);
    if (buildProg)
        accel.programNames.swap(localProg);
    accel.lazyBuilt.fetch_or(wanted, std::memory_order_release);
}

void ensureSearchAccelExt(const FileIndex& index, const SearchAccel& accel, WorkerPool& pool)
{
    if ((accel.lazyBuilt.load(std::memory_order_acquire) & SearchAccel::kLazyExt) != 0)
        return;
    const std::lock_guard<std::mutex> lock(accel.lazyMutex);
    if ((accel.lazyBuilt.load(std::memory_order_relaxed) & SearchAccel::kLazyExt) != 0)
        return;
    const std::size_t chunks = accel.indexedNameChunks;
    if (chunks == 0 || accel.distinctNames == 0) {
        accel.lazyBuilt.fetch_or(SearchAccel::kLazyExt, std::memory_order_release);
        return;
    }
    const std::size_t parts = std::min(chunks, static_cast<std::size_t>(pool.size()));
    std::vector<LocalExtTable> localExts(parts);
    std::vector<std::vector<std::size_t>> workerChunks(parts);
    std::atomic<std::size_t> nextChunk {0};
    pool.parallelFor(parts, [&](std::size_t w) {
        LocalExtTable& exts = localExts[w];
        std::vector<std::size_t>& myChunks = workerChunks[w];
        for (std::size_t c = nextChunk.fetch_add(1, std::memory_order_relaxed); c < chunks;
             c = nextChunk.fetch_add(1, std::memory_order_relaxed)) {
            myChunks.push_back(c);
            const std::uint32_t used = accel.chunkUsedBytes[c];
            if (used == 0)
                continue;
            const char* const base = index.nameChunkData(c);
            std::uint32_t nid = accel.chunkFirstName[c];
            std::size_t at = 0;
            while (at < used && base[at] != 0) {
                const std::string_view nm = FileIndex::storedNameView(base + at);
                const std::size_t extLen = static_cast<unsigned char>(nm.data()[-1]) & 0x7Fu;
                if (extLen > 0) {
                    const std::string_view ext = nm.substr(nm.size() - extLen);
                    exts.add(index, accel.nameOffsets, ext, SearchAccel::foldedExtHash(ext), nid);
                }
                ++nid;
                at = static_cast<std::size_t>(nm.data() + nm.size() - base);
            }
        }
    });

    // Merge worker extension tables into global extTable (usually only 1k-5k distinct extensions).
    std::size_t globalCap = 2048;
    std::size_t globalUsed = 0;
    std::vector<SearchAccel::ExtSlot> localExtTable(globalCap);
    std::vector<std::uint32_t> localExtNameIds;
    const auto growGlobalExt = [&] {
        std::vector<SearchAccel::ExtSlot> bigger(localExtTable.size() * 2);
        const std::size_t mask = bigger.size() - 1;
        for (const SearchAccel::ExtSlot& old : localExtTable) {
            if (old.hash == 0)
                continue;
            std::size_t s = static_cast<std::size_t>(old.hash) & mask;
            while (bigger[s].hash != 0)
                s = (s + 1) & mask;
            bigger[s] = old;
        }
        localExtTable.swap(bigger);
    };
    const auto findOrInsertGlobalExt = [&](std::uint64_t hash, std::uint32_t sampleNid) -> std::size_t {
        if ((globalUsed + 1) * 2 > localExtTable.size())
            growGlobalExt();
        std::size_t extLen = 0;
        const std::string_view nm = index.nameWithExt(accel.nameOffsets[sampleNid], extLen);
        const std::string_view ext = nm.substr(nm.size() - extLen);
        const std::size_t mask = localExtTable.size() - 1;
        for (std::size_t s = static_cast<std::size_t>(hash) & mask;; s = (s + 1) & mask) {
            SearchAccel::ExtSlot& slot = localExtTable[s];
            if (slot.hash == 0) {
                slot.hash = hash;
                slot.sampleNameId = sampleNid;
                slot.count = 0;
                ++globalUsed;
                return s;
            }
            if (slot.hash == hash) {
                std::size_t sExtLen = 0;
                const std::string_view sample = index.nameWithExt(accel.nameOffsets[slot.sampleNameId], sExtLen);
                if (sExtLen == extLen
                    && text::equalsIgnoreAsciiCase(sample.substr(sample.size() - sExtLen), ext))
                    return s;
            }
        }
    };

    for (std::size_t w = 0; w < parts; ++w) {
        for (LocalExtSlot& ls : localExts[w].items()) {
            if (ls.hash == 0)
                continue;
            const std::size_t gs = findOrInsertGlobalExt(ls.hash, ls.sampleNameId);
            ls.writePos = localExtTable[gs].count;
            localExtTable[gs].count += ls.count;
        }
    }
    std::uint32_t totalExtNames = 0;
    for (SearchAccel::ExtSlot& gs : localExtTable) {
        if (gs.hash == 0)
            continue;
        gs.start = totalExtNames;
        totalExtNames += gs.count;
    }
    if (totalExtNames > 0) {
        for (std::size_t w = 0; w < parts; ++w) {
            for (LocalExtSlot& ls : localExts[w].items()) {
                if (ls.hash == 0)
                    continue;
                const std::size_t gs = findOrInsertGlobalExt(ls.hash, ls.sampleNameId);
                ls.writePos += localExtTable[gs].start;
            }
        }
        localExtNameIds.resize(totalExtNames);
        pool.parallelFor(parts, [&](std::size_t w) {
            LocalExtTable& exts = localExts[w];
            for (const std::size_t c : workerChunks[w]) {
                const std::uint32_t used = accel.chunkUsedBytes[c];
                if (used == 0)
                    continue;
                const char* const base = index.nameChunkData(c);
                std::uint32_t nid = accel.chunkFirstName[c];
                std::size_t at = 0;
                while (at < used && base[at] != 0) {
                    const std::string_view nm = FileIndex::storedNameView(base + at);
                    const std::size_t extLen = static_cast<unsigned char>(nm.data()[-1]) & 0x7Fu;
                    if (extLen > 0) {
                        const std::string_view ext = nm.substr(nm.size() - extLen);
                        LocalExtSlot* ls = exts.find(index, accel.nameOffsets, ext, SearchAccel::foldedExtHash(ext));
                        if (ls)
                            localExtNameIds[ls->writePos++] = nid;
                    }
                    ++nid;
                    at = static_cast<std::size_t>(nm.data() + nm.size() - base);
                }
            }
        });
    } else {
        localExtTable.clear();
    }
    accel.extTable.swap(localExtTable);
    accel.extNameIds.swap(localExtNameIds);
    accel.lazyBuilt.fetch_or(SearchAccel::kLazyExt, std::memory_order_release);
}

void ensureSearchAccelEntries(const FileIndex& index, const SearchAccel& accel, WorkerPool& pool)
{
    if ((accel.lazyBuilt.load(std::memory_order_acquire) & SearchAccel::kLazyEntries) != 0)
        return;
    const std::lock_guard<std::mutex> lock(accel.lazyMutex);
    if ((accel.lazyBuilt.load(std::memory_order_relaxed) & SearchAccel::kLazyEntries) != 0)
        return;
    const std::size_t slotCount = accel.indexedSlots;
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    // When many folders reuse a small vocabulary, avoid contended atomics:
    // give each worker private cursors, bounded to 1/16 word per slot.
    const std::size_t workers = std::min(slices, static_cast<std::size_t>(pool.size()));
    const bool local = workers * accel.distinctNames <= slotCount / 16;
    const std::size_t parts = local ? workers : slices;
    std::vector<EntryId> byName(accel.distinctNames, kNoEntry);
    const auto scan = [&](std::size_t part, auto visit) {
        const std::size_t last = slices * (part + 1) / parts;
        for (std::size_t slice = slices * part / parts; slice < last; ++slice) {
            const std::size_t first = slice * kSliceSize;
            const std::size_t count = std::min(kSliceSize, slotCount - first);
            const EntryScan* entries
                = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
            std::uint32_t next = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const EntryScan& e = entries[i];
                if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                    continue;
                // Stored in entry order on a walk, except for interned names and later renames.
                const std::uint32_t nid = next < accel.distinctNames && accel.nameOffsets[next] == e.nameOffset
                    ? next : accel.locateExactOffset(e.nameOffset);
                if (nid == SearchAccel::kNoName)
                    continue;
                next = nid + 1;
                visit(nid, static_cast<EntryId>(first + i));
            }
        }
    };

    constexpr std::uint32_t kShared = 1u << SearchAccel::kEntryBits;
    constexpr auto relaxed = std::memory_order_relaxed;
    std::vector<std::vector<std::uint32_t>> cursors;
    std::size_t total = 0;
    if (local) {
        cursors.resize(parts, std::vector<std::uint32_t>(accel.distinctNames));
        pool.parallelFor(parts, [&](std::size_t part) {
            auto& counts = cursors[part];
            scan(part, [&](std::uint32_t nid, EntryId) { ++counts[nid]; });
        });
        for (std::uint32_t nid = 0; nid < accel.distinctNames; ++nid) {
            std::uint32_t count = 0;
            for (const auto& c : cursors)
                count += c[nid];
            if (count != 0) {
                byName[nid] = kShared + count;
                total += count + (count >= SearchAccel::kLongList);
            }
        }
    } else {
        // The first entry fits in the slot. The second changes it into a tagged
        // count. From then on the slot only grows, even across slice boundaries.
        std::vector<std::uint32_t> sizes(parts);
        pool.parallelFor(parts, [&](std::size_t part) {
            std::uint32_t words = 0;
            scan(part, [&](std::uint32_t nid, EntryId id) {
                std::atomic_ref<EntryId> slot(byName[nid]);
                EntryId old = slot.load(relaxed);
                if (old == kNoEntry && slot.compare_exchange_strong(old, id, relaxed))
                    return;
                if (old < kShared && slot.compare_exchange_strong(old, kShared + 2, relaxed)) {
                    words += 2;
                    return;
                }
                const auto count = slot.fetch_add(1, relaxed) + 1 - kShared;
                words += count == SearchAccel::kLongList ? 2 : 1;
            });
            sizes[part] = words;
        });
        for (const auto n : sizes)
            total += n;
    }

    std::vector<EntryId> lists(total);
    if (total != 0) {
        // Advancing the write cursor leaves the end offset in place.
        std::uint32_t start = 0;
        for (std::uint32_t nid = 0; nid < accel.distinctNames; ++nid) {
            EntryId& slot = byName[nid];
            if (slot < kShared || slot == kNoEntry)
                continue;
            const auto count = slot - kShared;
            auto pos = start;
            if (local) {
                for (auto& c : cursors)
                    pos += std::exchange(c[nid], pos);
            }
            slot = (std::min(count, SearchAccel::kLongList) << SearchAccel::kEntryBits) | pos;
            start += count;
            if (count >= SearchAccel::kLongList)
                lists[start++] = count;
        }
        pool.parallelFor(parts, [&](std::size_t part) {
            if (local) {
                auto& cursor = cursors[part];
                scan(part, [&](std::uint32_t nid, EntryId id) { lists[cursor[nid]++] = id; });
                return;
            }
            scan(part, [&](std::uint32_t nid, EntryId id) {
                std::atomic_ref<EntryId> slot(byName[nid]);
                if (slot.load(relaxed) >= kShared)
                    lists[slot.fetch_add(1, relaxed) & SearchAccel::kEntryMask] = id;
            });
        });
    }
    accel.nameEntry.swap(byName);
    accel.nameEntries.swap(lists);
    accel.lazyBuilt.fetch_or(SearchAccel::kLazyEntries, std::memory_order_release);
}

std::shared_ptr<const SearchAccel> acquireSearchAccel(
    const FileIndex& index, WorkerPool& pool, std::vector<EntryId>& movedOut)
{
    if (!index.accelEligible())
        return {};
    std::uint64_t trimEpoch = 0;
    if (auto cached = index.cachedSearchAccel(movedOut, trimEpoch))
        return cached;
    const std::lock_guard buildLock(index.accelBuildMutex());
    if (auto cached = index.cachedSearchAccel(movedOut, trimEpoch))
        return cached;
    auto built = buildSearchAccel(index, pool);
    return index.installSearchAccel(std::move(built), trimEpoch, movedOut);
}


struct DistinctNameMatchResult {
    std::shared_ptr<const std::vector<std::uint32_t>> names;
    bool cancelled = false;
    bool overLimit = false;
};

struct MatchBudget {
    std::size_t limit = 0; // 0 = unlimited
    std::size_t flushStep = 0;
    std::atomic<std::size_t> count {0};
    char pad[64] {}; // keep read-mostly `exceeded` off `count`'s cache line
    std::atomic<bool> exceeded {false};

    explicit MatchBudget(std::size_t maxMatches) noexcept
        : limit(maxMatches)
        , flushStep(maxMatches > 0 ? std::clamp<std::size_t>(maxMatches / 32, 1, 256) : 0)
    {
    }

    bool isExceeded() const noexcept
    {
        return limit > 0 && exceeded.load(std::memory_order_relaxed);
    }

    bool add(std::size_t n) noexcept
    {
        if (limit == 0 || n == 0)
            return true;
        if (exceeded.load(std::memory_order_relaxed))
            return false;
        if (count.fetch_add(n, std::memory_order_relaxed) + n > limit) {
            exceeded.store(true, std::memory_order_relaxed);
            return false;
        }
        return true;
    }
};

// Pass 1 using SearchAccel: returns packed NameIds (bit 31 = FuzzyOnly) for all
// matching distinct names in `accel`, cancelled=true if cancelled, or
// overLimit=true (with null names) when matched names exceed maxMatches (>0).
// When bounded, scans stop mid-chunk/mid-pass once the budget is exceeded so
// the caller can fall back to EntryScan without scanning or holding the rest.
DistinctNameMatchResult matchDistinctNamesAccel(const FileIndex& index,
    const std::shared_ptr<const SearchAccel>& accel, const NameMatcher& matcher, WorkerPool& pool,
    const std::function<bool()>& isCancelled, std::size_t maxMatches)
{
    const NameMatcher::CacheSignature sig = matcher.cacheSignature();
    auto cached = accel->matches.find(matcher, sig);

    // 1. Exact cache hit (instant on sort/filter/limit change or backspace).
    if (cached.exact) {
        if (maxMatches > 0 && cached.names->size() > maxMatches)
            return {.overLimit = true};
        return {.names = std::move(cached.names)};
    }

    const auto packId = [](std::uint32_t nid, NameMatcher::NameCandidate kind) noexcept -> std::uint32_t {
        return kind == NameMatcher::NameCandidate::FuzzyOnly ? (nid | NameMatchCache::kFuzzyFlag) : nid;
    };

    // 2. Prefix narrowing from a cached shorter single-term query.
    if (const auto& parent = cached.names) {
        auto out = std::make_shared<std::vector<std::uint32_t>>();
        const std::size_t n = parent->size();
        if (n <= 4096) {
            out->reserve(std::min<std::size_t>(n, 1024));
            for (const std::uint32_t packed : *parent) {
                const std::uint32_t nid = packed & NameMatchCache::kNameMask;
                std::size_t extLen = 0;
                bool han = false;
                const std::string_view nm = index.nameWithTraits(accel->nameOffsets[nid], extLen, han);
                const auto kind = matcher.classifyName(nm, extLen, han);
                if (kind != NameMatcher::NameCandidate::None) {
                    if (maxMatches > 0 && out->size() >= maxMatches)
                        return {.overLimit = true};
                    out->push_back(packId(nid, kind));
                }
            }
        } else {
            const std::size_t block = 2048;
            const std::size_t batches = (n + block - 1) / block;
            std::vector<std::vector<std::uint32_t>> local(batches);
            std::atomic<bool> cancelled {false};
            MatchBudget budget(maxMatches > 0 && n > maxMatches ? maxMatches : 0);
            pool.parallelFor(batches, [&](std::size_t b) {
                if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                if (budget.isExceeded())
                    return;
                const std::size_t from = b * block;
                const std::size_t to = std::min(n, from + block);
                std::vector<std::uint32_t>& dst = local[b];
                std::size_t pending = 0;
                for (std::size_t i = from; i < to; ++i) {
                    if (budget.isExceeded())
                        break;
                    const std::uint32_t nid = (*parent)[i] & NameMatchCache::kNameMask;
                    std::size_t extLen = 0;
                    bool han = false;
                    const std::string_view nm = index.nameWithTraits(accel->nameOffsets[nid], extLen, han);
                    const auto kind = matcher.classifyName(nm, extLen, han);
                    if (kind != NameMatcher::NameCandidate::None) {
                        dst.push_back(packId(nid, kind));
                        if (budget.flushStep && ++pending >= budget.flushStep) {
                            const std::size_t k = pending;
                            pending = 0;
                            if (!budget.add(k))
                                break;
                        }
                    }
                }
                if (pending > 0)
                    budget.add(pending);
            });
            if (cancelled.load())
                return {.cancelled = true};
            if (budget.isExceeded())
                return {.overLimit = true};
            std::size_t total = 0;
            for (const auto& v : local)
                total += v.size();
            if (maxMatches > 0 && total > maxMatches)
                return {.overLimit = true};
            out->reserve(total);
            for (const auto& v : local)
                out->insert(out->end(), v.begin(), v.end());
        }
        accel->matches.store(sig, out);
        return {.names = std::move(out)};
    }

    // 3. Extension bucket fast path (ext:pdf, *.pdf, ext:docx 合同, report*.pdf).
    const NameMatcher::ExtFastPath extPath = matcher.extensionFastPath();
    if (!extPath.extensions.empty()) {
        ensureSearchAccelExt(index, *accel, pool);
        std::vector<std::span<const std::uint32_t>> buckets;
        buckets.reserve(extPath.extensions.size());
        std::size_t totalCand = 0;
        for (const std::string& ext : extPath.extensions) {
            const auto span = accel->namesWithExtension(index, ext);
            if (!span.empty()) {
                buckets.push_back(span);
                totalCand += span.size();
            }
        }
        if (totalCand == 0) {
            auto out = std::make_shared<std::vector<std::uint32_t>>();
            accel->matches.store(sig, out);
            return {.names = std::move(out)};
        }
        if (extPath.decides) {
            if (maxMatches > 0 && totalCand > maxMatches)
                return {.overLimit = true};
            auto out = std::make_shared<std::vector<std::uint32_t>>();
            out->reserve(totalCand);
            for (const auto span : buckets)
                out->insert(out->end(), span.begin(), span.end());
            accel->matches.store(sig, out);
            return {.names = std::move(out)};
        }
        auto out = std::make_shared<std::vector<std::uint32_t>>();
        if (totalCand <= 4096) {
            out->reserve(std::min<std::size_t>(totalCand, 512));
            for (const auto span : buckets) {
                for (const std::uint32_t nid : span) {
                    std::size_t extLen = 0;
                    bool han = false;
                    const std::string_view nm = index.nameWithTraits(accel->nameOffsets[nid], extLen, han);
                    const auto kind = matcher.classifyName(nm, extLen, han);
                    if (kind != NameMatcher::NameCandidate::None) {
                        if (maxMatches > 0 && out->size() >= maxMatches)
                            return {.overLimit = true};
                        out->push_back(packId(nid, kind));
                    }
                }
            }
        } else {
            // Classify candidates in parallel (avoid flattening when there is a single bucket).
            std::vector<std::uint32_t> flat;
            std::span<const std::uint32_t> candSpan;
            if (buckets.size() == 1) {
                candSpan = buckets[0];
            } else {
                flat.reserve(totalCand);
                for (const auto span : buckets)
                    flat.insert(flat.end(), span.begin(), span.end());
                candSpan = flat;
            }
            const std::size_t block = 2048;
            const std::size_t batches = (totalCand + block - 1) / block;
            std::vector<std::vector<std::uint32_t>> local(batches);
            std::atomic<bool> cancelled {false};
            MatchBudget budget(maxMatches > 0 && totalCand > maxMatches ? maxMatches : 0);
            pool.parallelFor(batches, [&](std::size_t b) {
                if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                if (budget.isExceeded())
                    return;
                const std::size_t from = b * block;
                const std::size_t to = std::min(totalCand, from + block);
                std::vector<std::uint32_t>& dst = local[b];
                std::size_t pending = 0;
                for (std::size_t i = from; i < to; ++i) {
                    if (budget.isExceeded())
                        break;
                    const std::uint32_t nid = candSpan[i];
                    std::size_t extLen = 0;
                    bool han = false;
                    const std::string_view nm = index.nameWithTraits(accel->nameOffsets[nid], extLen, han);
                    const auto kind = matcher.classifyName(nm, extLen, han);
                    if (kind != NameMatcher::NameCandidate::None) {
                        dst.push_back(packId(nid, kind));
                        if (budget.flushStep && ++pending >= budget.flushStep) {
                            const std::size_t k = pending;
                            pending = 0;
                            if (!budget.add(k))
                                break;
                        }
                    }
                }
                if (pending > 0)
                    budget.add(pending);
            });
            if (cancelled.load())
                return {.cancelled = true};
            if (budget.isExceeded())
                return {.overLimit = true};
            std::size_t total = 0;
            for (const auto& v : local)
                total += v.size();
            if (maxMatches > 0 && total > maxMatches)
                return {.overLimit = true};
            out->reserve(total);
            for (const auto& v : local)
                out->insert(out->end(), v.begin(), v.end());
        }
        accel->matches.store(sig, out);
        return {.names = std::move(out)};
    }

    // 4. Contiguous chunk-stream AVX2 scan + Han pinyin bitmask + program initials subset.
    const NameMatcher::LiteralFastPath litPath = matcher.literalFastPath();
    const bool useChunkStream = litPath.mode != NameMatcher::LiteralFastPath::Mode::None
        && !litPath.terms.empty()
        && (matcher.singleRegexPreVerified()
            || std::ranges::all_of(litPath.terms, [](const NameMatcher::LiteralTermRef& t) { return t.text.size() >= 2; }));
    if (useChunkStream) {
        if (std::ranges::any_of(litPath.terms, &NameMatcher::LiteralTermRef::chinese))
            ensureSearchAccelNames(index, *accel, pool, false, false, true);
        const std::size_t chunks = accel->indexedNameChunks;
        std::vector<std::vector<std::uint32_t>> chunkHits(chunks);
        std::atomic<bool> cancelled {false};
        MatchBudget budget(maxMatches);

        // A single source visits names in order. When more terms, pinyin
        // or initials can hit the same name again, mark just this chunk's
        // hits before the next source. Count each name once against the
        // budget and avoid a serial sort of the whole index's matches.
        struct ChunkMatches {
            std::vector<std::uint32_t>& hits;
            MatchBudget& budget;
            std::uint32_t first;
            std::uint32_t end;
            std::vector<std::uint64_t> seen;
            std::size_t pending = 0;

            void nextSource()
            {
                if (hits.empty() || !seen.empty())
                    return;
                seen.resize((end - first + 63) / 64);
                for (const auto id : hits)
                    mark(id);
            }

            void mark(std::uint32_t id)
            {
                const auto bit = (id & NameMatchCache::kNameMask) - first;
                seen[bit >> 6] |= std::uint64_t {1} << (bit & 63);
            }

            bool contains(std::uint32_t nid) const
            {
                const auto bit = nid - first;
                return !seen.empty() && ((seen[bit >> 6] >> (bit & 63)) & 1);
            }

            bool append(std::uint32_t id)
            {
                if (!seen.empty())
                    mark(id);
                hits.push_back(id);
                return !budget.flushStep || ++pending < budget.flushStep || budget.add(std::exchange(pending, 0));
            }

            void finish()
            {
                if (pending)
                    budget.add(pending);
            }
        };

        struct ChunkScanCtx {
            const SearchAccel* accel;
            const NameMatcher* matcher;
            NameMatcher::NameScan& scan;
            const char* base;
            std::size_t chunk;
            std::size_t termLen;
            bool decides;
            std::uint32_t lastValidId;
            ChunkMatches& matches;
        };
        const auto onHit = [](std::uint32_t pos, void* raw) noexcept -> bool {
            auto* ctx = static_cast<ChunkScanCtx*>(raw);
            if (ctx->matches.budget.isExceeded())
                return false;
            const std::uint32_t nid = ctx->accel->locateInChunk(ctx->chunk, pos);
            if (nid == SearchAccel::kNoName || nid == ctx->lastValidId || ctx->matches.contains(nid))
                return true;
            const char* rec
                = ctx->base + (ctx->accel->nameOffsets[nid] & (FileIndex::kNameChunkSize - 1));
            const std::string_view nm = FileIndex::storedNameView(rec);
            const auto textStart = static_cast<std::uint32_t>(nm.data() - ctx->base);
            if (pos < textStart || pos + ctx->termLen > textStart + nm.size())
                return true; // match overlapped record header or crossed into next record
            ctx->lastValidId = nid;
            if (ctx->decides)
                return ctx->matches.append(nid);
            const auto traits = static_cast<unsigned char>(nm.data()[-1]);
            const auto kind = ctx->matcher->classifyName(nm, traits & 0x7Fu, (traits & 0x80u) != 0, &ctx->scan);
            if (kind == NameMatcher::NameCandidate::None)
                return true;
            return ctx->matches.append(kind == NameMatcher::NameCandidate::FuzzyOnly
                ? (nid | NameMatchCache::kFuzzyFlag) : nid);
        };

        pool.parallelFor(chunks, [&](std::size_t c) {
            if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            if (budget.isExceeded())
                return;
            const std::uint32_t used = accel->chunkUsedBytes[c];
            if (used == 0)
                return;
            const char* const base = index.nameChunkData(c);
            ChunkMatches matches {chunkHits[c], budget, accel->chunkFirstName[c], accel->chunkFirstName[c + 1]};
            NameMatcher::NameScan scan;
            for (const NameMatcher::LiteralTermRef& term : litPath.terms) {
                if (budget.isExceeded())
                    break;
                matches.nextSource();
                ChunkScanCtx ctx {accel.get(), &matcher, scan, base, c, term.text.size(), litPath.decides,
                    SearchAccel::kNoName, matches};
                text::scanFoldedPaddedChunk(base, used, term.text, onHit, &ctx);
                // The original byte scan misses e.g. Straße for "strasse".
                // Count each name once across spellings and search terms.
                const auto scanVariants = [&](const SearchAccel::Variants& variants) {
                    if (variants.entries.empty())
                        return;
                    matches.nextSource();
                    std::size_t start = 0;
                    for (const auto [nid, end] : variants.entries) {
                        if (budget.isExceeded())
                            break;
                        const auto key = std::string_view(variants.keys).substr(start, end - start);
                        start = end;
                        const auto pos = key.find(term.text);
                        if (pos == std::string_view::npos || matches.contains(nid))
                            continue;
                        if (litPath.decides && !term.verifyVariant && !namefold::insideNumber(key, pos)
                            && !namefold::insideNumber(key, pos + term.text.size())) {
                            if (!matches.append(nid))
                                break;
                            continue;
                        }
                        std::size_t extLen = 0;
                        bool han = false;
                        const auto nm = index.nameWithTraits(accel->nameOffsets[nid], extLen, han);
                        const auto kind = matcher.classifyName(nm, extLen, han, &scan);
                        if (kind != NameMatcher::NameCandidate::None && !matches.append(packId(nid, kind)))
                            break;
                    }
                };
                if (term.variant)
                    scanVariants(accel->variantNames[c]);
                if (term.chinese)
                    scanVariants(accel->chineseNames[c]);
            }
            matches.finish();
        });
        if (cancelled.load())
            return {.cancelled = true};
        if (budget.isExceeded())
            return {.overLimit = true};

        const bool wantPinyin = accel->distinctHanNames > 0
            && std::ranges::any_of(litPath.terms, [](const NameMatcher::LiteralTermRef& t) { return t.pinyin != nullptr; });
        const bool wantInitials = accel->distinctProgramNames > 0
            && std::ranges::any_of(litPath.terms, [](const NameMatcher::LiteralTermRef& t) { return t.initials; });
        if (wantPinyin || wantInitials) {
            ensureSearchAccelNames(index, *accel, pool, wantPinyin, wantInitials);
            pool.parallelFor(chunks, [&](std::size_t c) {
                if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                if (budget.isExceeded())
                    return;
                ChunkMatches matches {chunkHits[c], budget, accel->chunkFirstName[c], accel->chunkFirstName[c + 1]};
                const auto include = [&](std::uint32_t nid, std::string_view nm, std::size_t extLen, bool han) {
                    if (litPath.decides)
                        return matches.append(nid);
                    const auto kind = matcher.classifyName(nm, extLen, han);
                    return kind == NameMatcher::NameCandidate::None || matches.append(packId(nid, kind));
                };
                if (wantPinyin && accel->chunkHanStart[c] != accel->chunkHanStart[c + 1]) {
                    matches.nextSource();
                    for (auto i = accel->chunkHanStart[c]; i < accel->chunkHanStart[c + 1]; ++i) {
                        if (budget.isExceeded())
                            return;
                        const auto& h = accel->hanNames[i];
                        if (matches.contains(h.nameId))
                            continue;
                        std::size_t extLen = 0;
                        std::string_view nm;
                        for (const auto& term : litPath.terms) {
                            if (!term.pinyin || !term.pinyin->mayMatch(h.masks))
                                continue;
                            if (nm.empty())
                                nm = index.nameWithExt(accel->nameOffsets[h.nameId], extLen);
                            if (term.pinyin->findUtf8(nm)) {
                                if (!include(h.nameId, nm, extLen, true))
                                    return;
                                break;
                            }
                        }
                    }
                }
                if (wantInitials && accel->chunkProgStart[c] != accel->chunkProgStart[c + 1]) {
                    matches.nextSource();
                    for (auto i = accel->chunkProgStart[c]; i < accel->chunkProgStart[c + 1]; ++i) {
                        if (budget.isExceeded())
                            return;
                        const auto nid = accel->programNames[i];
                        if (matches.contains(nid))
                            continue;
                        std::size_t extLen = 0;
                        bool han = false;
                        const std::string_view nm = index.nameWithTraits(accel->nameOffsets[nid], extLen, han);
                        const std::string_view stem = nm.substr(0, nm.size() - 4);
                        for (const auto& term : litPath.terms) {
                            if (term.initials && text::wordInitialsMatch(stem, term.text)) {
                                if (!include(nid, nm, extLen, han))
                                    return;
                                break;
                            }
                        }
                    }
                }
                matches.finish();
            });
            if (cancelled.load())
                return {.cancelled = true};
            if (budget.isExceeded())
                return {.overLimit = true};
        }

        std::size_t total = 0;
        for (const auto& v : chunkHits)
            total += v.size();
        auto out = std::make_shared<std::vector<std::uint32_t>>();
        out->reserve(total);
        for (const auto& v : chunkHits)
            out->insert(out->end(), v.begin(), v.end());
        accel->matches.store(sig, out);
        return {.names = std::move(out)};
    }

    // 5. General parallel name scan over indexed chunks (1-char queries like "a",
    //    fuzzy queries, non-literal regexes, OR queries).
    const std::size_t chunks = accel->indexedNameChunks;
    std::vector<std::vector<std::uint32_t>> chunkHits(chunks);
    std::atomic<bool> cancelled {false};
    MatchBudget budget(maxMatches);
    pool.parallelFor(chunks, [&](std::size_t c) {
        if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
            cancelled.store(true, std::memory_order_relaxed);
            return;
        }
        if (budget.isExceeded())
            return;
        const std::uint32_t used = accel->chunkUsedBytes[c];
        if (used == 0)
            return;
        const char* const base = index.nameChunkData(c);
        std::uint32_t nid = accel->chunkFirstName[c];
        std::vector<std::uint32_t>& dst = chunkHits[c];
        NameMatcher::NameScan scan;
        std::size_t at = 0;
        std::size_t pending = 0;
        while (at < used && base[at] != 0) {
            if (budget.isExceeded())
                break;
            const std::string_view nm = FileIndex::storedNameView(base + at);
            const auto traits = static_cast<unsigned char>(nm.data()[-1]);
            const auto kind = matcher.classifyName(nm, traits & 0x7Fu, (traits & 0x80u) != 0, &scan);
            if (kind != NameMatcher::NameCandidate::None) {
                dst.push_back(packId(nid, kind));
                if (budget.flushStep && ++pending >= budget.flushStep) {
                    const std::size_t k = pending;
                    pending = 0;
                    if (!budget.add(k))
                        break;
                }
            }
            ++nid;
            at = static_cast<std::size_t>(nm.data() + nm.size() - base);
        }
        if (pending > 0)
            budget.add(pending);
    });
    if (cancelled.load())
        return {.cancelled = true};
    if (budget.isExceeded())
        return {.overLimit = true};
    std::size_t total = 0;
    for (const auto& v : chunkHits)
        total += v.size();
    if (maxMatches > 0 && total > maxMatches)
        return {.overLimit = true};
    auto out = std::make_shared<std::vector<std::uint32_t>>();
    out->reserve(total);
    for (const auto& v : chunkHits)
        out->insert(out->end(), v.begin(), v.end());
    accel->matches.store(sig, out);
    return {.names = std::move(out)};
}

// A few matching names can still mean hundreds of thousands of entries
// (index.js in many projects). Split those lists too, so ranking them can
// share the pool and notice a new query between batches.
constexpr std::size_t kPostingBatch = 2048;
struct NameBatch {
    std::size_t first;
    std::size_t end;
    std::size_t skip = 0; // nonzero only for a batch of one long list
};

std::vector<NameBatch> splitPostings(const SearchAccel& accel, std::span<const std::uint32_t> names)
{
    std::vector<NameBatch> batches;
    std::size_t first = 0;
    std::size_t pending = 0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto count = accel.entriesOf(names[i] & NameMatchCache::kNameMask).size();
        if (pending && pending + count > kPostingBatch) {
            batches.push_back({first, i});
            first = i;
            pending = 0;
        }
        if (count > kPostingBatch) {
            for (std::size_t skip = 0; skip < count; skip += kPostingBatch)
                batches.push_back({i, i + 1, skip});
            first = i + 1;
        } else {
            pending += count;
        }
    }
    if (pending)
        batches.push_back({first, names.size()});
    return batches;
}

// The best `limit` of `hits`, best first. Picked, then only those sorted:
// ws's limit (50 000) is met by all the slices' hits together, two million
// for "a", which a partial sort took 60 ms for, a selection a few.
template <typename Order> void keepBest(std::vector<NameHit>& hits, std::size_t limit, const Order& order)
{
    if (hits.size() > limit) {
        std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(limit), hits.end(), order);
        hits.resize(limit);
    }
    std::sort(hits.begin(), hits.end(), order);
}

template <typename Order> class TopHits {
public:
    TopHits(std::size_t capacity, std::size_t most, const Order& order)
        : m_capacity(capacity)
        , m_all(capacity >= most)
        , m_order(order)
    {
        m_heap.reserve(std::min(capacity, kFirstRoom));
    }

    bool mayAccept(const NameHit& hit) const noexcept
    {
        return m_heap.size() < m_capacity || m_order(hit, m_heap.front());
    }

    bool full() const noexcept { return !m_all && m_heap.size() >= m_capacity; }
    int worstScore() const noexcept { return m_heap.front().score; }

    bool fullOfNonFuzzy() const noexcept
    {
        return !m_all && m_heap.size() >= m_capacity && !m_heap.front().fuzzy;
    }

    void push(const NameHit& hit)
    {
        if (m_all) {
            m_heap.push_back(hit);
        } else if (m_heap.size() < m_capacity) {
            m_heap.push_back(hit);
            std::push_heap(m_heap.begin(), m_heap.end(), m_order);
        } else if (m_order(hit, m_heap.front())) {
            std::pop_heap(m_heap.begin(), m_heap.end(), m_order);
            m_heap.back() = hit;
            std::push_heap(m_heap.begin(), m_heap.end(), m_order);
        }
    }

    std::vector<NameHit> take() { return std::move(m_heap); }

private:
    static constexpr std::size_t kFirstRoom = 1024;
    std::size_t m_capacity;
    bool m_all;
    const Order& m_order;
    std::vector<NameHit> m_heap;
};

// ---- the orders a list can be in (SortOrder) -------------------------------

template <RankBy By> struct RankOrder {
    bool operator()(const NameHit& a, const NameHit& b) const noexcept { return better<By>(a, b); }
};

struct SizeOrder {
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.size != b.size) {
            if (a.size == kUnknownSize || b.size == kUnknownSize)
                return b.size == kUnknownSize;
            return descending ? a.size > b.size : a.size < b.size;
        }
        return better<RankBy::Match>(a, b);
    }
};

int compareNames(std::string_view a, std::string_view b) noexcept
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

struct NameOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.id == b.id)
            return false;
        const int c = compareNames(index.displayNameOrName(a.id), index.displayNameOrName(b.id));
        if (c != 0)
            return descending ? c > 0 : c < 0;
        return a.id < b.id;
    }
};

struct TypeOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.id == b.id)
            return false;
        int c = compareNames(extensionOf(a.id), extensionOf(b.id));
        if (c == 0)
            c = compareNames(index.name(a.id), index.name(b.id));
        if (c != 0)
            return descending ? c > 0 : c < 0;
        return a.id < b.id;
    }

private:
    std::string_view extensionOf(EntryId id) const noexcept
    {
        const EntryScan& e = index.scan(id);
        if (e.isDir())
            return {};
        std::size_t extLength = 0;
        const std::string_view name = index.fileName(e, extLength);
        return name.substr(name.size() - extLength);
    }
};

struct CreatedOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        const FileTime x = knownTime(index.created(a.id)), y = knownTime(index.created(b.id));
        if (x != y) {
            if (x == 0 || y == 0)
                return y == 0;
            return descending ? x > y : x < y;
        }
        return better<RankBy::Match>(a, b);
    }
};

struct FolderOrder {
    const FileIndex& index;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        const EntryId x = index.scan(a.id).parent, y = index.scan(b.id).parent;
        const auto name = [&](EntryId id) { return id == kNoEntry ? std::string_view() : index.name(id); };
        const int compared = compareNames(name(x), name(y));
        return compared != 0 ? (descending ? compared > 0 : compared < 0) : NameOrder {index, descending}(a, b);
    }
};

struct PathOrder {
    const FileIndex& index;
    const std::vector<std::uint32_t>& ranks;
    bool descending;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.id == b.id)
            return false;
        const EntryId pa = index.scan(a.id).parent;
        const EntryId pb = index.scan(b.id).parent;
        int c = 0;
        if (pa != pb) {
            const std::uint32_t ra = (pa == kNoEntry || pa >= ranks.size()) ? 0 : ranks[pa];
            const std::uint32_t rb = (pb == kNoEntry || pb >= ranks.size()) ? 0 : ranks[pb];
            c = ra < rb ? -1 : ra > rb ? 1 : 0;
        }
        if (c == 0)
            c = compareNames(index.name(a.id), index.name(b.id));
        if (c != 0)
            return descending ? c > 0 : c < 0;
        return a.id < b.id;
    }
};

class UnderAny {
public:
    UnderAny(const FileIndex& index, const std::vector<EntryId>& folders)
        : m_index(index)
        , m_folders(folders)
    {
        m_cache.fill({kNoEntry, false});
    }
    bool operator()(const EntryScan& e)
    {
        const EntryId parent = e.parent;
        if (parent == kNoEntry)
            return false;
        Slot& slot = m_cache[parent & (m_cache.size() - 1)];
        if (slot.parent != parent) {
            bool under = false;
            for (EntryId cur = parent; cur != kNoEntry && !under; cur = m_index.parent(cur))
                under = std::binary_search(m_folders.begin(), m_folders.end(), cur);
            slot = {parent, under};
        }
        return slot.under;
    }

private:
    struct Slot {
        EntryId parent;
        bool under;
    };
    const FileIndex& m_index;
    const std::vector<EntryId>& m_folders;
    std::array<Slot, 4096> m_cache {};
};

class TallyMap {
public:
    explicit TallyMap(const TypeTally& tally)
    {
        for (std::size_t type = 0; type < tally.types.size(); ++type) {
            const auto kind = static_cast<std::uint16_t>(type);
            const std::vector<std::string>& extensions = tally.types[type].extensions;
            if (std::ranges::find(extensions, std::string_view(kEveryFileExtension)) != extensions.end()) {
                m_everyFile.push_back(kind);
                continue;
            }
            for (const std::string& extension : extensions) {
                std::vector<std::uint16_t>& of = m_kinds[extension];
                if (std::ranges::find(of, kind) == of.end())
                    of.push_back(kind);
            }
        }
    }
    const std::vector<std::uint16_t>* kindsOf(std::string_view extension) const
    {
        if (extension.empty() || extension.size() > kLongest)
            return nullptr;
        const auto found = m_kinds.find(text::foldAscii(extension));
        return found == m_kinds.end() ? nullptr : &found->second;
    }
    const std::vector<std::uint16_t>& everyFile() const noexcept { return m_everyFile; }

private:
    static constexpr std::size_t kLongest = 32;
    std::unordered_map<std::string, std::vector<std::uint16_t>> m_kinds;
    std::vector<std::uint16_t> m_everyFile;
};

template <typename Order> struct InsideFirst {
    Order order;
    bool operator()(const NameHit& a, const NameHit& b) const noexcept
    {
        if (a.inside != b.inside)
            return a.inside;
        return order(a, b);
    }
};

template <typename MakeOrder>
NameSearchOutput search(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled, MakeOrder&& makeOrder)
{
    NameSearchOutput output;
    if (matcher.isInvalid())
        return output;
    const std::size_t limit = options.limit;
    const bool apart = options.kindsApart && !options.foldersOnly;
    const bool prefer = !options.preferred.empty() && !options.foldersOnly && options.rankBy == RankBy::Match
        && options.order.key == SortKey::Rank;
    const EntryFilter& filter = options.filter;
    const bool bySize = options.order.key == SortKey::Size;
    const bool wantSize = filter.bySize() || bySize;
    std::once_flag folderSizesOnce;
    std::shared_ptr<const std::vector<FileSize>> folderSizes;
    const auto getFolderSizes = [&]() -> const std::vector<FileSize>& {
        std::call_once(folderSizesOnce, [&] { folderSizes = index.cachedFolderSizes(); });
        return *folderSizes;
    };
    const std::size_t slotCount = index.slotCount();
    const auto skipMode = options.skipMode;
    const bool checkExcluded
        = matcher.hasExcludedFiles() && skipMode != NameSearchOptions::SkipMode::OnlyHiddenFolders;
    const std::vector<EntryId> insideOf
        = options.insideFirst == kNoEntry ? std::vector<EntryId>() : std::vector<EntryId> {options.insideFirst};
    const TypeTally* tally = options.tally;
    const std::optional<TallyMap> tallyMap = tally ? std::optional<TallyMap>(std::in_place, *tally) : std::nullopt;
    const std::size_t tallied = tally ? tally->types.size() : 0;
    const bool rankByMatch = options.order.key == SortKey::Rank && options.rankBy == RankBy::Match;
    const bool useRecency = rankByMatch && options.recencyNow != 0;
    const bool lazyModified = rankByMatch && !filter.byTime();
    const bool preVerifiedRegex = matcher.singleRegexPreVerified();

    // ---- Accelerated CSR path (for privately held indexes <= 10M entries) ---
    // Skip CSR for dense 1-byte plain queries (e.g. "a" matching >50% of all entries),
    // where sequential EntryScan + NameBits + score upper-bound pruning has far better
    // memory locality and skips ~99.9% of name/time reads.
    const bool denseSingleByte = matcher.singleLiteralGuaranteesMatch() && matcher.singleLiteralLength() == 1;
    if (matcher.filtersNames() && !denseSingleByte && index.accelEligible()) {
        std::vector<EntryId> moved;
        if (const auto accel = acquireSearchAccel(index, pool, moved)) {
            const std::size_t maxMatched = std::max<std::size_t>(accel->distinctNames / 4, 4096);
            const DistinctNameMatchResult matched
                = matchDistinctNamesAccel(index, accel, matcher, pool, isCancelled, maxMatched);
            if (matched.cancelled) {
                output.cancelled = true;
                return output;
            }
            const auto& matchedNames = matched.names;
            const std::size_t tailCount = slotCount - accel->indexedSlots;

            // Zero-match immediate exit: avoids waking any Pass-2 workers.
            if (!matched.overLimit && matchedNames && matchedNames->empty() && tailCount == 0 && moved.empty()) {
                if (tally)
                    output.typeCounts.types.assign(tallied, 0);
                return output;
            }

            // Only use CSR when matching distinct names are sparse enough that
            // indexed lookup beats a linear sequential scan of EntryScan.
            if (!matched.overLimit && matchedNames && matchedNames->size() <= maxMatched) {
                if (!matchedNames->empty())
                    ensureSearchAccelEntries(index, *accel, pool);
                const bool usePreScore = matcher.canPreScoreName();
                const HiddenFolders* hiddenFolders = matcher.hiddenFolders();

                // Estimate candidate posting count to decide single-thread vs parallel Pass 2.
                const std::size_t nameCount = matchedNames->size();
                std::size_t totalPostings = 0;
                constexpr std::size_t kNameBatch = 256;
                std::vector<NameBatch> batches;
                const bool fewNames = nameCount <= 4096;
                if (fewNames) {
                    for (const std::uint32_t packed : *matchedNames) {
                        const std::uint32_t nid = packed & NameMatchCache::kNameMask;
                        totalPostings += accel->entriesOf(nid).size();
                        if (totalPostings > kPostingBatch) {
                            batches = splitPostings(*accel, *matchedNames);
                            break;
                        }
                    }
                }
                const bool smallWork = fewNames && totalPostings + tailCount + moved.size() <= kPostingBatch;
                const std::size_t nameBatches = batches.empty() ? (nameCount + kNameBatch - 1) / kNameBatch : batches.size();
                const std::size_t parts = smallWork
                    ? 1
                    : std::max<std::size_t>(1, std::min(nameBatches + ((tailCount > 0 || !moved.empty()) ? 1 : 0),
                          static_cast<std::size_t>(pool.size())));

                std::vector<std::vector<NameHit>> partial(parts);
                std::vector<std::vector<NameHit>> partialFolders(apart ? parts : 0);
                std::atomic<std::size_t> nextBatch {0};
                std::atomic<std::size_t> total {0};
                std::atomic<std::size_t> hiddenFolderTotal {0};
                std::atomic<std::size_t> excludedFileTotal {0};
                std::atomic<bool> cancelled {false};
                std::vector<std::atomic<std::size_t>> typeTotals(tallied);
                std::atomic<std::size_t> folderTotal {0};

                auto runWorker = [&](std::size_t part) {
                    const auto order = makeOrder(index);
                    const std::size_t most = smallWork ? (totalPostings + tailCount + moved.size()) : slotCount;
                    TopHits<decltype(order)> top(limit, most, order);
                    TopHits<decltype(order)> folders(apart ? limit : 0, most, order);
                    NameMatcher::Folders seen;
                    HiddenFolders::Memo hiddenMemo;
                    UnderAny under(index, filter.folders);
                    std::optional<UnderAny> typeScope;
                    if (!options.typeFolders.empty())
                        typeScope.emplace(index, options.typeFolders);
                    std::optional<UnderAny> withinScope;
                    if (!options.within.empty())
                        withinScope.emplace(index, options.within);
                    std::optional<UnderOwn> leftOut;
                    if (options.leaveOut)
                        leftOut.emplace(index, *options.leaveOut);
                    std::optional<UnderAny> inside;
                    if (!insideOf.empty())
                        inside.emplace(index, insideOf);
                    std::size_t matches = 0;
                    std::size_t hiddenFoldersCount = 0;
                    std::size_t excludedFilesCount = 0;
                    std::size_t folderMatches = 0;
                    std::vector<std::size_t> typeMatches(tallied);
                    std::vector<std::optional<UnderAny>> typeUnder(tallied);
                    for (std::size_t type = 0; type < tallied; ++type) {
                        if (!tally->types[type].folders.empty())
                            typeUnder[type].emplace(index, tally->types[type].folders);
                    }

                    const auto recordTally = [&](const EntryScan& e, const std::vector<std::uint16_t>* kinds) {
                        if (e.isDir()) {
                            ++folderMatches;
                        } else {
                            const auto tallyKind = [&](std::uint16_t type) {
                                if (!typeUnder[type] || (*typeUnder[type])(e))
                                    ++typeMatches[type];
                            };
                            if (kinds)
                                std::ranges::for_each(*kinds, tallyKind);
                            std::ranges::for_each(tallyMap->everyFile(), tallyKind);
                        }
                    };

                    const auto processGeneral = [&](EntryId id, const EntryScan& e, bool isFuzzyOnly) {
                        if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                            return;
                        if (options.foldersOnly && !e.isDir())
                            return;
                        FileTime modified = 0;
                        const bool readModEarly = !lazyModified;
                        if (readModEarly)
                            modified = knownTime(index.modified(id));
                        const FileSize size = wantSize && !e.isDir() ? index.size(id) : kUnknownSize;
                        if (filter.any()) {
                            if (!filter.fits(modified, size, e.isDir()))
                                return;
                            if (!filter.folders.empty() && !under(e))
                                return;
                            if (filter.directIn != kNoEntry && e.parent != filter.directIn)
                                return;
                        }
                        if (typeScope && !(*typeScope)(e))
                            return;
                        if (withinScope && !std::ranges::binary_search(options.within, id) && !(*withinScope)(e))
                            return;
                        if (leftOut && (e.flags & EntryFlag::LowPriority) && (*leftOut)(id))
                            return;
                        TopHits<decltype(order)>& heap = apart && e.isDir() ? folders : top;
                        const bool skipFuzzyScore = rankByMatch && !inside && isFuzzyOnly && heap.fullOfNonFuzzy();
                        NameMatcher::SkipReason skipped = NameMatcher::SkipReason::None;
                        const NameMatcher::MatchResult matched = matcher.matchDetailed(
                            index, e, seen, id, skipped, checkExcluded, skipFuzzyScore, preVerifiedRegex);
                        if (!matched.matched())
                            return;
                        if (skipMode == NameSearchOptions::SkipMode::Shown) {
                            if (skipped == NameMatcher::SkipReason::HiddenFolder) {
                                ++hiddenFoldersCount;
                                return;
                            }
                            if (skipped == NameMatcher::SkipReason::ExcludedFile) {
                                ++excludedFilesCount;
                                return;
                            }
                        } else if (skipMode == NameSearchOptions::SkipMode::OnlyHiddenFolders) {
                            if (skipped != NameMatcher::SkipReason::HiddenFolder)
                                return;
                        } else {
                            if (skipped != NameMatcher::SkipReason::ExcludedFile)
                                return;
                        }
                        ++matches;
                        if (tallyMap) {
                            if (e.isDir()) {
                                ++folderMatches;
                            } else {
                                std::size_t extLength = 0;
                                const std::string_view nm = index.fileName(e, extLength);
                                recordTally(e, tallyMap->kindsOf(nm.substr(nm.size() - extLength)));
                            }
                            if (options.countOnly)
                                return;
                        }
                        const int prefBonus = prefer && !e.isDir() ? preferredBonus(index, e, matcher, options.preferred) : 0;
                        int score = matched.score + staticBonus(e) + prefBonus;
                        const bool recencyEligible = useRecency && !e.isDir() && prefBonus == 0
                            && !(e.flags & (EntryFlag::LowPriority | EntryFlag::Hidden));
                        const bool exactSuffix = rankByMatch && matched.exactSuffix;
                        if (!readModEarly) {
                            const NameHit optimistic {.id = id,
                                .score = score + (recencyEligible ? kMaxRecencyBonus : 0),
                                .modified = 0xFFFF'FFFFu,
                                .inside = inside.has_value(),
                                .fuzzy = matched.fuzzy,
                                .exactSuffix = exactSuffix,
                                .size = size};
                            if (!heap.mayAccept(optimistic))
                                return;
                            modified = knownTime(index.modified(id));
                        }
                        const FileTime effectiveMod = modified > options.trustedUntil ? FileTime {0} : modified;
                        if (recencyEligible)
                            score += recencyBonus(effectiveMod, options.recencyNow, options.trustedUntil);
                        NameHit hit {.id = id,
                            .score = score,
                            .modified = effectiveMod,
                            .inside = inside.has_value(),
                            .fuzzy = matched.fuzzy,
                            .exactSuffix = exactSuffix,
                            .size = size};
                        if (bySize && e.isDir())
                            hit.size = getFolderSizes()[id];
                        if (!heap.mayAccept(hit))
                            return;
                        if (inside) {
                            hit.inside = (*inside)(e);
                            if (!hit.inside && !heap.mayAccept(hit))
                                return;
                        }
                        hit.score -= std::min(index.depth(id), kDeepest);
                        heap.push(hit);
                    };

                    // Process CSR batches of matched NameIds.
                    for (std::size_t b = nextBatch.fetch_add(1, std::memory_order_relaxed); b < nameBatches;
                         b = nextBatch.fetch_add(1, std::memory_order_relaxed)) {
                        if (cancelled.load(std::memory_order_relaxed))
                            return;
                        if (!smallWork && isCancelled && isCancelled()) {
                            cancelled.store(true, std::memory_order_relaxed);
                            return;
                        }
                        const auto batch = batches.empty()
                            ? NameBatch {b * kNameBatch, std::min(nameCount, (b + 1) * kNameBatch)} : batches[b];
                        for (std::size_t i = batch.first; i < batch.end; ++i) {
                            const std::uint32_t packed = (*matchedNames)[i];
                            const std::uint32_t nid = packed & NameMatchCache::kNameMask;
                            const bool isFuzzyOnly = (packed & NameMatchCache::kFuzzyFlag) != 0;
                            const std::uint32_t expectedOffset = accel->nameOffsets[nid];
                            auto postings = accel->entriesOf(nid);
                            if (!batches.empty() && postings.size() > kPostingBatch)
                                postings = postings.subspan(batch.skip, std::min(kPostingBatch, postings.size() - batch.skip));
                            if (postings.empty())
                                continue;

                            if (usePreScore) {
                                std::size_t extLen = 0;
                                bool han = false;
                                const std::string_view nm = index.nameWithTraits(expectedOffset, extLen, han);
                                const bool isPref = prefer && extLen > 0
                                    && options.preferred.has(nm.substr(nm.size() - extLen));
                                const NameMatcher::PreScoredName ns
                                    = matcher.preScoreName(nm, extLen, han, checkExcluded);
                                if (ns.fileScore < 0 && ns.dirScore < 0)
                                    continue;
                                const std::vector<std::uint16_t>* kinds
                                    = (tallyMap && extLen > 0) ? tallyMap->kindsOf(nm.substr(nm.size() - extLen)) : nullptr;

                                for (const EntryId id : postings) {
                                    const EntryScan& e = index.scan(id);
                                    if ((e.flags & (EntryFlag::Deleted | EntryFlag::Root)) || e.nameOffset != expectedOffset)
                                        continue;
                                    if (!moved.empty() && std::binary_search(moved.begin(), moved.end(), id))
                                        continue;
                                    const bool isDir = e.isDir();
                                    if (options.foldersOnly && !isDir)
                                        continue;
                                    const int baseScore = isDir ? ns.dirScore : ns.fileScore;
                                    if (baseScore < 0)
                                        continue;
                                    FileTime modified = 0;
                                    const bool readModEarly = !lazyModified;
                                    if (readModEarly)
                                        modified = knownTime(index.modified(id));
                                    const FileSize size = wantSize && !isDir ? index.size(id) : kUnknownSize;
                                    if (filter.any()) {
                                        if (!filter.fits(modified, size, isDir))
                                            continue;
                                        if (!filter.folders.empty() && !under(e))
                                            continue;
                                        if (filter.directIn != kNoEntry && e.parent != filter.directIn)
                                            continue;
                                    }
                                    if (typeScope && !(*typeScope)(e))
                                        continue;
                                    if (withinScope && !std::ranges::binary_search(options.within, id) && !(*withinScope)(e))
                                        continue;
                                    if (leftOut && (e.flags & EntryFlag::LowPriority) && (*leftOut)(id))
                                        continue;
                                    NameMatcher::SkipReason skipped = NameMatcher::SkipReason::None;
                                    if (!isDir && ns.excludedFile) {
                                        if (!checkExcluded)
                                            continue;
                                        skipped = NameMatcher::SkipReason::ExcludedFile;
                                    }
                                    if (hiddenFolders && hiddenFolders->hides(index, e, hiddenMemo)) {
                                        if (skipped == NameMatcher::SkipReason::None)
                                            skipped = NameMatcher::SkipReason::HiddenFolder;
                                        else
                                            continue;
                                    }
                                    if (skipMode == NameSearchOptions::SkipMode::Shown) {
                                        if (skipped == NameMatcher::SkipReason::HiddenFolder) {
                                            ++hiddenFoldersCount;
                                            continue;
                                        }
                                        if (skipped == NameMatcher::SkipReason::ExcludedFile) {
                                            ++excludedFilesCount;
                                            continue;
                                        }
                                    } else if (skipMode == NameSearchOptions::SkipMode::OnlyHiddenFolders) {
                                        if (skipped != NameMatcher::SkipReason::HiddenFolder)
                                            continue;
                                    } else {
                                        if (skipped != NameMatcher::SkipReason::ExcludedFile)
                                            continue;
                                    }
                                    ++matches;
                                    if (tallyMap) {
                                        recordTally(e, kinds);
                                        if (options.countOnly)
                                            continue;
                                    }
                                    int score = baseScore + staticBonus(e);
                                    if (isPref && !isDir) {
                                        score += PreferredTypes::kBonus;
                                        if ((e.flags & EntryFlag::LowPriority) && ns.exactNameFile)
                                            score += kLowPriorityCost;
                                    }
                                    const bool recencyEligible = useRecency && !isDir && !isPref
                                        && !(e.flags & (EntryFlag::LowPriority | EntryFlag::Hidden));
                                    const bool exactSuffix = rankByMatch && !isDir && ns.exactSuffix;
                                    TopHits<decltype(order)>& heap = apart && isDir ? folders : top;
                                    if (!readModEarly) {
                                        const NameHit optimistic {.id = id,
                                            .score = score + (recencyEligible ? kMaxRecencyBonus : 0),
                                            .modified = 0xFFFF'FFFFu,
                                            .inside = inside.has_value(),
                                            .fuzzy = false,
                                            .exactSuffix = exactSuffix,
                                            .size = size};
                                        if (!heap.mayAccept(optimistic))
                                            continue;
                                        modified = knownTime(index.modified(id));
                                    }
                                    const FileTime effectiveMod = modified > options.trustedUntil ? FileTime {0} : modified;
                                    if (recencyEligible)
                                        score += recencyBonus(effectiveMod, options.recencyNow, options.trustedUntil);
                                    NameHit hit {.id = id,
                                        .score = score,
                                        .modified = effectiveMod,
                                        .inside = inside.has_value(),
                                        .fuzzy = false,
                                        .exactSuffix = exactSuffix,
                                        .size = size};
                                    if (bySize && isDir)
                                        hit.size = getFolderSizes()[id];
                                    if (!heap.mayAccept(hit))
                                        continue;
                                    if (inside) {
                                        hit.inside = (*inside)(e);
                                        if (!hit.inside && !heap.mayAccept(hit))
                                            continue;
                                    }
                                    hit.score -= std::min(index.depth(id), kDeepest);
                                    heap.push(hit);
                                }
                            } else {
                                for (const EntryId id : postings) {
                                    const EntryScan& e = index.scan(id);
                                    if (e.nameOffset != expectedOffset)
                                        continue;
                                    if (!moved.empty() && std::binary_search(moved.begin(), moved.end(), id))
                                        continue;
                                    processGeneral(id, e, isFuzzyOnly);
                                }
                            }
                        }
                    }

                    // Worker 0 also scans any entries appended after accel build and moved entries.
                    if (part == 0) {
                        for (std::size_t rawId = accel->indexedSlots; rawId < slotCount; ++rawId) {
                            const auto id = static_cast<EntryId>(rawId);
                            const EntryScan& e = index.scan(id);
                            if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                                continue;
                            std::size_t extLen = 0;
                            bool han = false;
                            const std::string_view nm = index.nameWithTraits(e.nameOffset, extLen, han);
                            const auto kind = matcher.classifyName(nm, extLen, han);
                            if (kind != NameMatcher::NameCandidate::None)
                                processGeneral(id, e, kind == NameMatcher::NameCandidate::FuzzyOnly);
                        }
                        for (const EntryId id : moved) {
                            if (id >= slotCount)
                                continue;
                            const EntryScan& e = index.scan(id);
                            if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                                continue;
                            std::size_t extLen = 0;
                            bool han = false;
                            const std::string_view nm = index.nameWithTraits(e.nameOffset, extLen, han);
                            const auto kind = matcher.classifyName(nm, extLen, han);
                            if (kind != NameMatcher::NameCandidate::None)
                                processGeneral(id, e, kind == NameMatcher::NameCandidate::FuzzyOnly);
                        }
                    }

                    total.fetch_add(matches, std::memory_order_relaxed);
                    if (tallyMap) {
                        folderTotal.fetch_add(folderMatches, std::memory_order_relaxed);
                        for (std::size_t type = 0; type < tallied; ++type)
                            typeTotals[type].fetch_add(typeMatches[type], std::memory_order_relaxed);
                    }
                    if (hiddenFoldersCount > 0)
                        hiddenFolderTotal.fetch_add(hiddenFoldersCount, std::memory_order_relaxed);
                    if (excludedFilesCount > 0)
                        excludedFileTotal.fetch_add(excludedFilesCount, std::memory_order_relaxed);
                    partial[part] = top.take();
                    if (apart)
                        partialFolders[part] = folders.take();
                };

                if (parts == 1)
                    runWorker(0);
                else
                    pool.parallelFor(parts, runWorker);

                output.cancelled = cancelled.load();
                if (output.cancelled)
                    return output;

                const auto order = makeOrder(index);
                const auto merge = [&](std::vector<std::vector<NameHit>>& partsVec) {
                    std::vector<NameHit> hits;
                    std::size_t merged = 0;
                    for (const auto& p : partsVec)
                        merged += p.size();
                    const std::size_t budget = limit > merged / 8 ? merged : limit * 8;
                    hits.reserve(budget);
                    for (auto& p : partsVec) {
                        if (hits.size() + p.size() > budget && hits.size() > limit) {
                            std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(limit), hits.end(), order);
                            hits.resize(limit);
                        }
                        hits.insert(hits.end(), p.begin(), p.end());
                        std::vector<NameHit>().swap(p);
                    }
                    keepBest(hits, limit, order);
                    if (hits.capacity() > hits.size() * 2)
                        return std::vector<NameHit>(hits.begin(), hits.end());
                    return hits;
                };
                output.hits = merge(partial);
                if (apart) {
                    const std::vector<NameHit> folderHits = merge(partialFolders);
                    output.hits.insert(output.hits.end(), folderHits.begin(), folderHits.end());
                    std::inplace_merge(output.hits.begin(), output.hits.end() - static_cast<std::ptrdiff_t>(folderHits.size()),
                        output.hits.end(), order);
                }
                output.totalMatches = total.load();
                if (tally) {
                    output.typeCounts.all = output.totalMatches;
                    output.typeCounts.folders = folderTotal.load();
                    for (const std::atomic<std::size_t>& count : typeTotals)
                        output.typeCounts.types.push_back(count.load());
                }
                output.hiddenFolderMatches = hiddenFolderTotal.load();
                output.excludedFileMatches = excludedFileTotal.load();
                return output;
            }
        }
    }

    // ---- Fallback linear scan (no name filter, mapped index, or >10M entries)
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    const bool grouped = limit < kSliceSize;
    const std::size_t parts = grouped ? std::min(slices, static_cast<std::size_t>(pool.size())) : slices;
    std::vector<std::vector<NameHit>> partial(parts);
    std::vector<std::vector<NameHit>> partialFolders(apart ? parts : 0);
    std::atomic<std::size_t> nextSlice {0};
    std::atomic<std::size_t> total {0};
    std::atomic<std::size_t> hiddenFolderTotal {0};
    std::atomic<std::size_t> excludedFileTotal {0};
    std::atomic<bool> cancelled {false};
    std::vector<std::atomic<std::size_t>> typeTotals(tallied);
    std::atomic<std::size_t> folderTotal {0};

    NameBits* names = nullptr;
    if (matcher.filtersNames()) {
        names = &NameBits::forThisThread();
        const bool trackFuzzy = matcher.hasFuzzyTerms();
        const bool built = names->build(
            index, pool, isCancelled, trackFuzzy,
            [&](std::string_view name, std::size_t extLength, bool han, NameMatcher::NameScan& scan) {
                return matcher.classifyName(name, extLength, han, &scan);
            });
        if (!built) {
            output.cancelled = true;
            return output;
        }
    }

    const bool guaranteedLiteral = grouped && names != nullptr && matcher.singleLiteralGuaranteesMatch()
        && skipMode == NameSearchOptions::SkipMode::Shown;
    const std::size_t guaranteedLitLen = guaranteedLiteral ? matcher.singleLiteralLength() : 0;
    const bool useSharedFloor = grouped && guaranteedLiteral && rankByMatch && !apart && !insideOf.size() && !bySize;
    std::atomic<int> sharedFloor {std::numeric_limits<int>::min()};

    pool.parallelFor(parts, [&](std::size_t part) {
        const auto order = makeOrder(index);
        const std::size_t most = grouped ? slotCount : kSliceSize;
        TopHits<decltype(order)> top(limit, most, order);
        TopHits<decltype(order)> folders(apart ? limit : 0, most, order);
        int localFloor = std::numeric_limits<int>::min();
        NameMatcher::Folders seen;
        UnderAny under(index, filter.folders);
        std::optional<UnderAny> typeScope;
        if (!options.typeFolders.empty())
            typeScope.emplace(index, options.typeFolders);
        std::optional<UnderAny> withinScope;
        if (!options.within.empty())
            withinScope.emplace(index, options.within);
        std::optional<UnderOwn> leftOut;
        if (options.leaveOut)
            leftOut.emplace(index, *options.leaveOut);
        std::optional<UnderAny> inside;
        if (!insideOf.empty())
            inside.emplace(index, insideOf);
        std::size_t matches = 0;
        std::size_t hiddenFolders = 0;
        std::size_t excludedFiles = 0;
        std::size_t folderMatches = 0;
        std::vector<std::size_t> typeMatches(tallied);
        std::vector<std::optional<UnderAny>> typeUnder(tallied);
        for (std::size_t type = 0; type < tallied; ++type) {
            if (!tally->types[type].folders.empty())
                typeUnder[type].emplace(index, tally->types[type].folders);
        }
        for (std::size_t slice = grouped ? nextSlice.fetch_add(1, std::memory_order_relaxed) : part; slice < slices;
            slice = grouped ? nextSlice.fetch_add(1, std::memory_order_relaxed) : slices) {
            if (cancelled.load(std::memory_order_relaxed))
                return;
            if (isCancelled && isCancelled()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            if (useSharedFloor) {
                const int g = sharedFloor.load(std::memory_order_relaxed);
                if (g > localFloor)
                    localFloor = g;
            }
            const std::size_t first = slice * kSliceSize;
            const std::size_t count = std::min(kSliceSize, slotCount - first);
            const EntryScan* entries
                = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
            for (std::size_t i = 0; i < count; ++i) {
                const EntryScan& e = entries[i];
                if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                    continue;
                if (options.foldersOnly && !e.isDir())
                    continue;
                if (names && !names->has(e.nameOffset))
                    continue;
                const auto id = static_cast<EntryId>(first + i);
                FileTime modified = 0;
                const bool readModEarly = !lazyModified;
                if (readModEarly)
                    modified = knownTime(index.modified(id));
                const FileSize size = wantSize && !e.isDir() ? index.size(id) : kUnknownSize;
                if (filter.any()) {
                    if (!filter.fits(modified, size, e.isDir()))
                        continue;
                    if (!filter.folders.empty() && !under(e))
                        continue;
                    if (filter.directIn != kNoEntry && e.parent != filter.directIn)
                        continue;
                }
                if (typeScope && !(*typeScope)(e))
                    continue;
                if (withinScope && !std::ranges::binary_search(options.within, id) && !(*withinScope)(e))
                    continue;
                if (leftOut && (e.flags & EntryFlag::LowPriority) && (*leftOut)(id))
                    continue;
                TopHits<decltype(order)>& heap = apart && e.isDir() ? folders : top;
                if (guaranteedLiteral) {
                    // NameBits already proved findFoldedPadded(name, lit) != npos and
                    // there are no exclusions/hidden/folder terms: this entry is a match.
                    ++matches;
                    if (tallyMap) {
                        if (e.isDir()) {
                            ++folderMatches;
                        } else {
                            const auto tallyKind = [&](std::uint16_t type) {
                                if (!typeUnder[type] || (*typeUnder[type])(e))
                                    ++typeMatches[type];
                            };
                            std::size_t extLength = 0;
                            const std::string_view name = index.fileName(e, extLength);
                            if (const auto* kinds = tallyMap->kindsOf(name.substr(name.size() - extLength)))
                                std::ranges::for_each(*kinds, tallyKind);
                            std::ranges::for_each(tallyMap->everyFile(), tallyKind);
                        }
                        if (options.countOnly)
                            continue;
                    }
                    const int sBonus = staticBonus(e);
                    const int maxRec = (useRecency && !e.isDir()
                        && !(e.flags & (EntryFlag::LowPriority | EntryFlag::Hidden))) ? kMaxRecencyBonus : 0;
                    if (useSharedFloor) {
                        const int maxPref = (prefer && !e.isDir())
                            ? PreferredTypes::kBonus + ((e.flags & EntryFlag::LowPriority) ? kLowPriorityCost : 0)
                            : 0;
                        if (115 + sBonus + std::max(maxPref, maxRec) < localFloor)
                            continue;
                    }
                    if (grouped && rankByMatch && !readModEarly) {
                        const int maxPref = (prefer && !e.isDir())
                            ? PreferredTypes::kBonus + ((e.flags & EntryFlag::LowPriority) ? kLowPriorityCost : 0)
                            : 0;
                        const NameHit upper {.id = id,
                            .score = 115 + sBonus + std::max(maxPref, maxRec),
                            .modified = 0xFFFF'FFFFu,
                            .inside = inside.has_value(),
                            .fuzzy = false,
                            .exactSuffix = false,
                            .size = size};
                        if (!heap.mayAccept(upper))
                            continue;
                    }
                    std::size_t extLen = 0;
                    const std::string_view nm = index.nameWithExt(e.nameOffset, extLen);
                    if (grouped && rankByMatch && !readModEarly) {
                        const bool mayBeExact = nm.size() == guaranteedLitLen
                            || (!e.isDir() && extLen > 0 && nm.size() == guaranteedLitLen + extLen + 1);
                        if (!mayBeExact) {
                            const int maxPref = (prefer && !e.isDir()) ? PreferredTypes::kBonus : 0;
                            const int boundScore = 30
                                + static_cast<int>(25 * std::min(guaranteedLitLen, nm.size()) / nm.size()) + sBonus
                                + std::max(maxPref, maxRec);
                            if (useSharedFloor && boundScore < localFloor)
                                continue;
                            const NameHit upper {.id = id,
                                .score = boundScore,
                                .modified = 0xFFFF'FFFFu,
                                .inside = inside.has_value(),
                                .fuzzy = false,
                                .exactSuffix = false,
                                .size = size};
                            if (!heap.mayAccept(upper))
                                continue;
                        }
                    }
                    const bool isPref = prefer && !e.isDir() && extLen > 0
                        && options.preferred.has(nm.substr(nm.size() - extLen));
                    const NameMatcher::PreScoredName ns = matcher.preScoreName(nm, extLen, false, false);
                    int score = (e.isDir() ? ns.dirScore : ns.fileScore) + sBonus;
                    if (isPref) {
                        score += PreferredTypes::kBonus;
                        if ((e.flags & EntryFlag::LowPriority) && ns.exactNameFile)
                            score += kLowPriorityCost;
                    }
                    const bool recencyEligible = maxRec > 0 && !isPref;
                    if (useSharedFloor && score + (recencyEligible ? kMaxRecencyBonus : 0) < localFloor)
                        continue;
                    if (grouped && !readModEarly) {
                        const NameHit optimistic {.id = id,
                            .score = score + (recencyEligible ? kMaxRecencyBonus : 0),
                            .modified = 0xFFFF'FFFFu,
                            .inside = inside.has_value(),
                            .fuzzy = false,
                            .exactSuffix = false,
                            .size = size};
                        if (!heap.mayAccept(optimistic))
                            continue;
                        modified = knownTime(index.modified(id));
                    } else if (!readModEarly) {
                        modified = knownTime(index.modified(id));
                    }
                    const FileTime effectiveMod = modified > options.trustedUntil ? FileTime {0} : modified;
                    if (recencyEligible)
                        score += recencyBonus(effectiveMod, options.recencyNow, options.trustedUntil);
                    NameHit hit {.id = id,
                        .score = score,
                        .modified = effectiveMod,
                        .inside = inside.has_value(),
                        .fuzzy = false,
                        .exactSuffix = false,
                        .size = size};
                    if (bySize && e.isDir())
                        hit.size = getFolderSizes()[id];
                    if (grouped && !heap.mayAccept(hit))
                        continue;
                    if (inside) {
                        hit.inside = (*inside)(e);
                        if (grouped && !hit.inside && !heap.mayAccept(hit))
                            continue;
                    }
                    hit.score -= std::min(index.depth(id), kDeepest);
                    heap.push(hit);
                    if (useSharedFloor && heap.full()) {
                        const int f = heap.worstScore();
                        if (f > localFloor) {
                            localFloor = f;
                            int cur = sharedFloor.load(std::memory_order_relaxed);
                            while (f > cur && !sharedFloor.compare_exchange_weak(cur, f, std::memory_order_relaxed)) {
                            }
                        }
                    }
                    continue;
                }
                const bool skipFuzzyScore = rankByMatch && !inside && names && names->isFuzzyOnly(e.nameOffset)
                    && heap.fullOfNonFuzzy();
                NameMatcher::SkipReason skipped = NameMatcher::SkipReason::None;
                const NameMatcher::MatchResult matched = matcher.matchDetailed(
                    index, e, seen, id, skipped, checkExcluded, skipFuzzyScore, names && preVerifiedRegex);
                if (!matched.matched())
                    continue;
                if (skipMode == NameSearchOptions::SkipMode::Shown) {
                    if (skipped == NameMatcher::SkipReason::HiddenFolder) {
                        ++hiddenFolders;
                        continue;
                    }
                    if (skipped == NameMatcher::SkipReason::ExcludedFile) {
                        ++excludedFiles;
                        continue;
                    }
                } else if (skipMode == NameSearchOptions::SkipMode::OnlyHiddenFolders) {
                    if (skipped != NameMatcher::SkipReason::HiddenFolder)
                        continue;
                } else {
                    if (skipped != NameMatcher::SkipReason::ExcludedFile)
                        continue;
                }
                ++matches;
                if (tallyMap) {
                    if (e.isDir()) {
                        ++folderMatches;
                    } else {
                        const auto tallyKind = [&](std::uint16_t type) {
                            if (!typeUnder[type] || (*typeUnder[type])(e))
                                ++typeMatches[type];
                        };
                        std::size_t extLength = 0;
                        const std::string_view name = index.fileName(e, extLength);
                        if (const auto* kinds = tallyMap->kindsOf(name.substr(name.size() - extLength)))
                            std::ranges::for_each(*kinds, tallyKind);
                        std::ranges::for_each(tallyMap->everyFile(), tallyKind);
                    }
                    if (options.countOnly)
                        continue;
                }
                const int prefBonus = prefer && !e.isDir() ? preferredBonus(index, e, matcher, options.preferred) : 0;
                int score = matched.score + staticBonus(e) + prefBonus;
                const bool recencyEligible = useRecency && !e.isDir() && prefBonus == 0
                    && !(e.flags & (EntryFlag::LowPriority | EntryFlag::Hidden));
                const bool exactSuffix = rankByMatch && matched.exactSuffix;
                if (!readModEarly) {
                    const NameHit optimistic {.id = id,
                        .score = score + (recencyEligible ? kMaxRecencyBonus : 0),
                        .modified = 0xFFFF'FFFFu,
                        .inside = inside.has_value(),
                        .fuzzy = matched.fuzzy,
                        .exactSuffix = exactSuffix,
                        .size = size};
                    if (!heap.mayAccept(optimistic))
                        continue;
                    modified = knownTime(index.modified(id));
                }
                const FileTime effectiveMod = modified > options.trustedUntil ? FileTime {0} : modified;
                if (recencyEligible)
                    score += recencyBonus(effectiveMod, options.recencyNow, options.trustedUntil);
                NameHit hit {.id = id,
                    .score = score,
                    .modified = effectiveMod,
                    .inside = inside.has_value(),
                    .fuzzy = matched.fuzzy,
                    .exactSuffix = exactSuffix,
                    .size = size};
                if (bySize && e.isDir())
                    hit.size = getFolderSizes()[id];
                if (!heap.mayAccept(hit))
                    continue;
                if (inside) {
                    hit.inside = (*inside)(e);
                    if (!hit.inside && !heap.mayAccept(hit))
                        continue;
                }
                hit.score -= std::min(index.depth(id), kDeepest);
                heap.push(hit);
            }
        }
        total.fetch_add(matches, std::memory_order_relaxed);
        if (tallyMap) {
            folderTotal.fetch_add(folderMatches, std::memory_order_relaxed);
            for (std::size_t type = 0; type < tallied; ++type)
                typeTotals[type].fetch_add(typeMatches[type], std::memory_order_relaxed);
        }
        if (hiddenFolders > 0)
            hiddenFolderTotal.fetch_add(hiddenFolders, std::memory_order_relaxed);
        if (excludedFiles > 0)
            excludedFileTotal.fetch_add(excludedFiles, std::memory_order_relaxed);
        partial[part] = top.take();
        if (apart)
            partialFolders[part] = folders.take();
    });

    output.cancelled = cancelled.load();
    if (output.cancelled)
        return output;

    const auto order = makeOrder(index);
    const auto merge = [&](std::vector<std::vector<NameHit>>& partsVec) {
        std::vector<NameHit> hits;
        std::size_t merged = 0;
        for (const auto& p : partsVec)
            merged += p.size();
        const std::size_t budget = limit > merged / 8 ? merged : limit * 8;
        hits.reserve(budget);
        for (auto& p : partsVec) {
            if (hits.size() + p.size() > budget && hits.size() > limit) {
                std::nth_element(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(limit), hits.end(), order);
                hits.resize(limit);
            }
            hits.insert(hits.end(), p.begin(), p.end());
            std::vector<NameHit>().swap(p);
        }
        keepBest(hits, limit, order);
        if (hits.capacity() > hits.size() * 2)
            return std::vector<NameHit>(hits.begin(), hits.end());
        return hits;
    };
    output.hits = merge(partial);
    if (apart) {
        const std::vector<NameHit> folderHits = merge(partialFolders);
        output.hits.insert(output.hits.end(), folderHits.begin(), folderHits.end());
        std::inplace_merge(output.hits.begin(), output.hits.end() - static_cast<std::ptrdiff_t>(folderHits.size()),
            output.hits.end(), order);
    }
    output.totalMatches = total.load();
    if (tally) {
        output.typeCounts.all = output.totalMatches;
        output.typeCounts.folders = folderTotal.load();
        for (const std::atomic<std::size_t>& count : typeTotals)
            output.typeCounts.types.push_back(count.load());
    }
    output.hiddenFolderMatches = hiddenFolderTotal.load();
    output.excludedFileMatches = excludedFileTotal.load();
    return output;
}

template <typename Order>
void mergeDisplayNameHits(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    const Order& order, NameSearchOutput& output)
{
    const auto aliases = index.displayNames();
    if (aliases.empty() || options.skipMode == NameSearchOptions::SkipMode::OnlyExcludedFiles)
        return;

    const std::size_t slotCount = index.slotCount();
    const EntryFilter& filter = options.filter;
    UnderAny under(index, filter.folders);
    std::optional<UnderAny> typeScope;
    if (!options.typeFolders.empty())
        typeScope.emplace(index, options.typeFolders);
    std::optional<UnderAny> withinScope;
    if (!options.within.empty())
        withinScope.emplace(index, options.within);
    std::optional<UnderOwn> leftOut;
    if (options.leaveOut)
        leftOut.emplace(index, *options.leaveOut);
    const std::vector<EntryId> insideOf
        = options.insideFirst == kNoEntry ? std::vector<EntryId>() : std::vector<EntryId> {options.insideFirst};
    std::optional<UnderAny> inside;
    if (!insideOf.empty())
        inside.emplace(index, insideOf);

    const bool bySize = options.order.key == SortKey::Size;
    std::shared_ptr<const std::vector<FileSize>> folderSizes;
    const bool checkExcluded
        = matcher.hasExcludedFiles() && options.skipMode != NameSearchOptions::SkipMode::OnlyHiddenFolders;
    const bool apart = options.kindsApart && !options.foldersOnly;
    if (options.tally && output.typeCounts.types.size() < options.tally->types.size())
        output.typeCounts.types.resize(options.tally->types.size(), 0);

    NameMatcher::Folders seen;
    bool hitsChanged = false;
    for (const FileIndex::DisplayName& alias : aliases) {
        if (alias.id >= slotCount)
            continue;
        const EntryScan& e = index.scan(alias.id);
        if (!e.isDir() || (e.flags & (EntryFlag::Deleted | EntryFlag::Root)))
            continue;
        const FileTime modified = knownTime(index.modified(alias.id));
        if (filter.any()) {
            if (!filter.fits(modified, kUnknownSize, true))
                continue;
            if (!filter.folders.empty() && !under(e))
                continue;
            if (filter.directIn != kNoEntry && e.parent != filter.directIn)
                continue;
        }
        if (typeScope && !(*typeScope)(e))
            continue;
        if (withinScope && !std::ranges::binary_search(options.within, alias.id) && !(*withinScope)(e))
            continue;
        if (leftOut && (e.flags & EntryFlag::LowPriority) && (*leftOut)(alias.id))
            continue;

        NameMatcher::SkipReason aliasSkip = NameMatcher::SkipReason::None;
        const NameMatcher::MatchResult aliasMatch = matcher.matchAliasDetailed(
            index, e, seen, alias.id, alias.name, alias.hasHan, aliasSkip, checkExcluded);
        if (!aliasMatch.matched())
            continue;

        NameMatcher::SkipReason diskSkip = NameMatcher::SkipReason::None;
        const NameMatcher::MatchResult diskMatch
            = matcher.matchDetailed(index, e, seen, alias.id, diskSkip, checkExcluded, false, false);

        bool diskCounted = false;
        if (options.skipMode == NameSearchOptions::SkipMode::Shown) {
            if (aliasSkip == NameMatcher::SkipReason::HiddenFolder) {
                if (!diskMatch.matched() || diskSkip != NameMatcher::SkipReason::HiddenFolder)
                    ++output.hiddenFolderMatches;
                continue;
            }
            if (aliasSkip == NameMatcher::SkipReason::ExcludedFile)
                continue;
            diskCounted = diskMatch.matched() && diskSkip == NameMatcher::SkipReason::None;
        } else {
            if (aliasSkip != NameMatcher::SkipReason::HiddenFolder)
                continue;
            diskCounted = diskMatch.matched() && diskSkip == NameMatcher::SkipReason::HiddenFolder;
        }

        if (!diskCounted) {
            ++output.totalMatches;
            if (options.tally) {
                output.typeCounts.all = output.totalMatches;
                ++output.typeCounts.folders;
            }
        }
        if (options.countOnly)
            continue;

        NameHit hit {.id = alias.id,
            .score = aliasMatch.score + staticBonus(e) - std::min(index.depth(alias.id), kDeepest),
            .modified = modified > options.trustedUntil ? FileTime {0} : modified,
            .inside = inside ? (*inside)(e) : false,
            .fuzzy = aliasMatch.fuzzy,
            .exactSuffix = false,
            .size = kUnknownSize};
        if (bySize) {
            if (!folderSizes)
                folderSizes = index.cachedFolderSizes();
            if (folderSizes && alias.id < folderSizes->size())
                hit.size = (*folderSizes)[alias.id];
        }

        const auto existing = std::ranges::find_if(output.hits, [&](const NameHit& h) { return h.id == hit.id; });
        if (existing != output.hits.end()) {
            if (order(hit, *existing)) {
                *existing = hit;
                hitsChanged = true;
            }
        } else {
            output.hits.push_back(hit);
            hitsChanged = true;
        }
    }

    if (!hitsChanged)
        return;

    if (apart) {
        std::vector<NameHit> files;
        std::vector<NameHit> folders;
        files.reserve(output.hits.size());
        for (const NameHit& h : output.hits) {
            if (index.scan(h.id).isDir())
                folders.push_back(h);
            else
                files.push_back(h);
        }
        keepBest(folders, options.limit, order);
        output.hits.clear();
        output.hits.reserve(files.size() + folders.size());
        output.hits.insert(output.hits.end(), files.begin(), files.end());
        output.hits.insert(output.hits.end(), folders.begin(), folders.end());
        std::inplace_merge(output.hits.begin(), output.hits.end() - static_cast<std::ptrdiff_t>(folders.size()),
            output.hits.end(), order);
    } else {
        keepBest(output.hits, options.limit, order);
    }
}

template <typename MakeOrder>
NameSearchOutput searchIn(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled, MakeOrder&& makeOrder)
{
    if (options.insideFirst == kNoEntry) {
        NameSearchOutput out = search(index, matcher, options, pool, isCancelled, makeOrder);
        if (!out.cancelled && options.matchDisplayNames && index.hasDisplayNames())
            mergeDisplayNameHits(index, matcher, options, makeOrder(index), out);
        return out;
    }
    auto wrapped = [&makeOrder](const FileIndex& i) { return InsideFirst<decltype(makeOrder(i))> {makeOrder(i)}; };
    NameSearchOutput out = search(index, matcher, options, pool, isCancelled, wrapped);
    if (!out.cancelled && options.matchDisplayNames && index.hasDisplayNames())
        mergeDisplayNameHits(index, matcher, options, wrapped(index), out);
    return out;
}

// By match, with folders listed first (NameSearchOptions::preferredFolders).
// Asked of the hits alone, not of every match: a search without such folders
// pays nothing. A list cut at the limit may have lost what now belongs in it,
// so those folders are then searched on their own too; nothing outside them
// can come up by this (what is named just so leads the list by its own score).
NameSearchOutput searchPreferring(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled)
{
    const auto byMatch = [](const FileIndex&) { return RankOrder<RankBy::Match> {}; };
    const std::vector<EntryId>& folders = options.preferredFolders;
    NameSearchOutput out = searchIn(index, matcher, options, pool, isCancelled, byMatch);
    if (out.cancelled || out.hits.empty())
        return out;
    if (out.totalMatches > out.hits.size()) {
        NameSearchOptions inThem = options;
        inThem.within = folders;
        inThem.tally = nullptr;
        const NameSearchOutput more = searchIn(index, matcher, inThem, pool, isCancelled, byMatch);
        if (more.cancelled) {
            out.cancelled = true;
            return out;
        }
        std::unordered_set<EntryId> listed;
        listed.reserve(out.hits.size());
        for (const NameHit& hit : out.hits)
            listed.insert(hit.id);
        std::ranges::copy_if(more.hits, std::back_inserter(out.hits), [&](const NameHit& hit) { return !listed.contains(hit.id); });
    }
    for (NameHit& hit : out.hits) {
        const EntryScan& e = index.scan(hit.id);
        const bool aside = e.flags & EntryFlag::LowPriority;
        EntryId in = hit.id;
        while (in != kNoEntry && !std::ranges::binary_search(folders, in))
            in = index.parent(in);
        const bool first = in != kNoEntry && (!aside || (index.scan(in).flags & EntryFlag::LowPriority));
        if (first)
            hit.score += kPreferredFolderBonus;
        if ((first || !aside || preferredBonus(index, e, matcher, options.preferred) > 0)
            && (matcher.isExactName(index.name(e), e.isDir())
                || (e.isDir() && matcher.isExactName(index.displayName(hit.id), true))))
            hit.score += 2 * kPreferredFolderBonus;
    }
    if (options.insideFirst == kNoEntry)
        std::ranges::sort(out.hits, byMatch(index));
    else
        std::ranges::sort(out.hits, InsideFirst<RankOrder<RankBy::Match>> {byMatch(index)});
    if (options.kindsApart && !options.foldersOnly) { // the best of each kind
        std::array<std::size_t, 2> kept {};
        std::erase_if(out.hits, [&](const NameHit& hit) { return ++kept[index.scan(hit.id).isDir()] > options.limit; });
    } else if (out.hits.size() > options.limit) {
        out.hits.resize(options.limit);
    }
    return out;
}

} // namespace

PreferredTypes::PreferredTypes(const std::vector<std::string>& extensions)
{
    for (const std::string& ext : extensions) {
        if (ext.empty() || ext.size() > kLongest || m_count == kMax || has(ext))
            continue;
        m_keys[m_count++] = keyOf(ext);
        m_lengths |= std::uint32_t {1} << ext.size();
        const unsigned char lower = text::fold(ext.front());
        const auto upper = static_cast<unsigned char>(lower >= 'a' && lower <= 'z' ? lower - 32 : lower);
        for (const unsigned char first : {lower, upper})
            m_firsts[first >> 6] |= std::uint64_t {1} << (first & 63);
    }
}

PreferredTypes::Key PreferredTypes::keyOf(std::string_view extension) noexcept
{
    std::array<unsigned char, sizeof(Key)> bytes {};
    for (std::size_t i = 0; i < extension.size(); ++i)
        bytes[i] = text::fold(extension[i]);
    Key key;
    std::memcpy(key.data(), bytes.data(), sizeof key);
    return key;
}

bool PreferredTypes::has(std::string_view extension) const noexcept
{
    if (extension.empty() || extension.size() > kLongest || !(m_lengths >> extension.size() & 1))
        return false;
    const auto first = static_cast<unsigned char>(extension.front());
    if (!(m_firsts[first >> 6] >> (first & 63) & 1))
        return false;
    const Key key = keyOf(extension);
    for (std::size_t i = 0; i < m_count; ++i) {
        if (m_keys[i] == key)
            return true;
    }
    return false;
}

bool PreferredTypes::hasName(std::string_view name) const noexcept
{
    const std::size_t length = extensionLength(name, false);
    return length > 0 && has(name.substr(name.size() - length));
}

NameSearchOutput searchNames(const FileIndex& index, const NameMatcher& matcher, const NameSearchOptions& options,
    WorkerPool& pool, const std::function<bool()>& isCancelled)
{
    if (options.limit == 0)
        return {};
    if (isCancelled && isCancelled())
        return {.cancelled = true};
    const bool down = options.order.descending;
    switch (options.order.key) {
    case SortKey::Name:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return NameOrder {i, down}; });
    case SortKey::Path: {
        const auto ranks = index.cachedFolderRanks();
        return searchIn(index, matcher, options, pool, isCancelled,
            [down, &ranks = *ranks](const FileIndex& i) { return PathOrder {i, ranks, down}; });
    }
    case SortKey::Type:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return TypeOrder {i, down}; });
    case SortKey::Created:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return CreatedOrder {i, down}; });
    case SortKey::Folder:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return FolderOrder {i, down}; });
    case SortKey::Source:
        return searchIn(
            index, matcher, options, pool, isCancelled, [down](const FileIndex& i) { return NameOrder {i, down}; });
    case SortKey::Size:
        return searchIn(index, matcher, options, pool, isCancelled, [down](const FileIndex&) { return SizeOrder {down}; });
    case SortKey::Modified:
        if (down)
            return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Newest> {}; });
        return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Oldest> {}; });
    case SortKey::Rank:
        break;
    }
    switch (options.rankBy) {
    case RankBy::Newest:
        return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Newest> {}; });
    case RankBy::Oldest:
        return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Oldest> {}; });
    case RankBy::Match:
        break;
    }
    if (!options.preferredFolders.empty() && options.within.empty() && !options.countOnly)
        return searchPreferring(index, matcher, options, pool, isCancelled);
    return searchIn(index, matcher, options, pool, isCancelled, [](const FileIndex&) { return RankOrder<RankBy::Match> {}; });
}

bool warmSearchAccel(const FileIndex& index, WorkerPool& pool)
{
    std::vector<EntryId> moved;
    return acquireSearchAccel(index, pool, moved) != nullptr;
}

std::size_t matchDistinctNamesAccelForTest(const FileIndex& index, const NameMatcher& matcher, std::size_t maxMatches,
    WorkerPool& pool, bool& overLimit)
{
    overLimit = false;
    std::vector<EntryId> moved;
    const auto accel = acquireSearchAccel(index, pool, moved);
    if (!accel)
        return 0;
    const DistinctNameMatchResult res = matchDistinctNamesAccel(index, accel, matcher, pool, {}, maxMatches);
    overLimit = res.overLimit;
    return res.names ? res.names->size() : 0;
}

namespace {

// Flat open-addressing EntryId -> uint8_t map (zero per-node heap allocations,
// zero CRT heap lock contention across 16 parallel workers in newestFiles).
class FlatEntryState {
public:
    FlatEntryState()
        : m_keys(512, kNoEntry)
        , m_vals(512, 0)
    {
    }

    std::uint8_t get(EntryId key) const noexcept
    {
        const std::size_t mask = m_keys.size() - 1;
        for (std::size_t s = hash(key) & mask; m_keys[s] != kNoEntry; s = (s + 1) & mask) {
            if (m_keys[s] == key)
                return m_vals[s];
        }
        return 0;
    }

    void set(EntryId key, std::uint8_t val)
    {
        if ((m_count + 1) * 2 > m_keys.size())
            grow();
        const std::size_t mask = m_keys.size() - 1;
        for (std::size_t s = hash(key) & mask;; s = (s + 1) & mask) {
            if (m_keys[s] == kNoEntry) {
                m_keys[s] = key;
                m_vals[s] = val;
                ++m_count;
                return;
            }
            if (m_keys[s] == key) {
                m_vals[s] = val;
                return;
            }
        }
    }

private:
    static std::size_t hash(EntryId key) noexcept
    {
        return static_cast<std::size_t>((std::uint64_t {key} * 0x9E3779B97F4A7C15ull) >> 32);
    }

    void grow()
    {
        std::vector<EntryId> newKeys(m_keys.size() * 2, kNoEntry);
        std::vector<std::uint8_t> newVals(newKeys.size(), 0);
        const std::size_t mask = newKeys.size() - 1;
        for (std::size_t i = 0; i < m_keys.size(); ++i) {
            if (m_keys[i] == kNoEntry)
                continue;
            std::size_t s = hash(m_keys[i]) & mask;
            while (newKeys[s] != kNoEntry)
                s = (s + 1) & mask;
            newKeys[s] = m_keys[i];
            newVals[s] = m_vals[i];
        }
        m_keys.swap(newKeys);
        m_vals.swap(newVals);
    }

    std::vector<EntryId> m_keys;
    std::vector<std::uint8_t> m_vals;
    std::size_t m_count = 0;
};

class OutputTrees {
public:
    explicit OutputTrees(const FileIndex& index, const std::vector<EntryId>* markerFolders = nullptr)
        : m_index(index)
        , m_markerFolders(markerFolders)
    {
    }

    bool contains(EntryId folder)
    {
        m_chain.clear();
        bool inside = false;
        for (EntryId cur = folder; cur != kNoEntry; cur = m_index.parent(cur)) {
            if (const std::uint8_t state = m_known.get(cur); state != 0) {
                inside = state == 2;
                break;
            }
            m_chain.push_back(cur);
        }
        for (auto it = m_chain.rbegin(); it != m_chain.rend(); ++it) {
            inside = inside || isOutput(*it);
            m_known.set(*it, inside ? 2 : 1);
        }
        return inside;
    }

    static bool isMarkerName(std::string_view cn) noexcept
    {
        switch (cn.size()) {
        case 10:
            return text::equalsFolded(cn, "pyvenv.cfg");
        case 11:
            return text::equalsFolded(cn, "build.ninja");
        case 12:
            return text::equalsFolded(cn, "cachedir.tag");
        case 14:
            return text::equalsFolded(cn, "cmakecache.txt");
        default:
            return false;
        }
    }

private:
    bool isOutput(EntryId folder) const
    {
        const std::string_view name = m_index.name(folder);
        if ((name.size() == 10 && text::equalsFolded(name, "cmakefiles"))
            || (name.size() == 3 && text::equalsFolded(name, "obj")))
            return true;
        if (m_markerFolders)
            return std::binary_search(m_markerFolders->begin(), m_markerFolders->end(), folder);
        for (EntryId c = m_index.entry(folder).firstChild(); c != kNoEntry; c = m_index.entry(c).nextSibling) {
            if (isMarkerName(m_index.name(c)))
                return true;
        }
        return false;
    }

    const FileIndex& m_index;
    const std::vector<EntryId>* m_markerFolders = nullptr;
    FlatEntryState m_known;
    std::vector<EntryId> m_chain;
};

// Whether a file is in one of the chosen folders (NewestOptions::within), and
// is of what is listed there: the nearest one chosen says what is.
class ChosenTrees {
public:
    ChosenTrees(const FileIndex& index, const std::vector<EntryId>& chosen, OutputTrees& outputs)
        : m_index(index)
        , m_chosen(chosen)
        , m_outputs(outputs)
    {
    }

    bool lists(const EntryScan& file)
    {
        const std::uint8_t state = file.parent == m_lastFolder ? m_lastState : stateOf(file.parent);
        m_lastFolder = file.parent;
        m_lastState = state;
        return (state & kInside) && !(file.flags & kAside & ~state) && ((state & kOutput) || !m_outputs.contains(file.parent));
    }

private:
    static constexpr std::uint8_t kAside = EntryFlag::LowPriority | EntryFlag::Hidden; // kept as the chosen folder has them
    static constexpr std::uint8_t kOutside = 0x01;
    static constexpr std::uint8_t kInside = 0x02;
    static constexpr std::uint8_t kOutput = 0x04; // the chosen folder is in a build's output itself
    static_assert(!(kAside & (kOutside | kInside | kOutput)));

    std::uint8_t stateOf(EntryId folder)
    {
        m_chain.clear();
        std::uint8_t state = kOutside;
        for (EntryId cur = folder; cur != kNoEntry; cur = m_index.parent(cur)) {
            if (const std::uint8_t known = m_known.get(cur); known != 0) {
                state = known;
                break;
            }
            m_chain.push_back(cur);
            if (std::ranges::binary_search(m_chosen, cur)) {
                state = static_cast<std::uint8_t>(
                    kInside | (m_index.scan(cur).flags & kAside) | (m_outputs.contains(cur) ? kOutput : 0));
                break;
            }
        }
        for (const EntryId id : m_chain)
            m_known.set(id, state);
        return state;
    }

    const FileIndex& m_index;
    const std::vector<EntryId>& m_chosen;
    OutputTrees& m_outputs;
    FlatEntryState m_known;
    std::vector<EntryId> m_chain;
    EntryId m_lastFolder = kNoEntry;
    std::uint8_t m_lastState = 0;
};

// Pre-collects all folders containing any of OutputTrees' 4 marker files in one
// fast pass so newestFiles(large limit) never traverses folder child lists.
std::vector<EntryId> collectOutputMarkerFolders(const FileIndex& index, WorkerPool& pool)
{
    const std::size_t slotCount = index.slotCount();
    const std::size_t nameChunks = index.nameChunkCount();
    std::vector<std::vector<std::uint32_t>> chunkOffsets(nameChunks);
    pool.parallelFor(nameChunks, [&](std::size_t c) {
        index.forEachName(c, [&](std::uint32_t offset, std::string_view nm) {
            if (OutputTrees::isMarkerName(nm))
                chunkOffsets[c].push_back(offset);
        });
    });
    std::vector<std::uint32_t> markerOffsets;
    for (const auto& v : chunkOffsets)
        markerOffsets.insert(markerOffsets.end(), v.begin(), v.end());
    if (markerOffsets.empty())
        return {};
    std::sort(markerOffsets.begin(), markerOffsets.end());

    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    std::vector<std::vector<EntryId>> sliceParents(slices);
    pool.parallelFor(slices, [&](std::size_t slice) {
        const std::size_t first = slice * kSliceSize;
        const std::size_t count = std::min(kSliceSize, slotCount - first);
        const EntryScan* entries
            = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
        std::vector<EntryId>& dst = sliceParents[slice];
        const std::uint32_t firstOff = markerOffsets.front();
        const std::uint32_t lastOff = markerOffsets.back();
        const std::size_t mSize = markerOffsets.size();
        for (std::size_t i = 0; i < count; ++i) {
            const EntryScan& e = entries[i];
            if (e.flags & (EntryFlag::Deleted | EntryFlag::Root))
                continue;
            const std::uint32_t off = e.nameOffset;
            if (off < firstOff || off > lastOff)
                continue;
            const bool hit = mSize <= 8
                ? (std::find(markerOffsets.begin(), markerOffsets.end(), off) != markerOffsets.end())
                : std::binary_search(markerOffsets.begin(), markerOffsets.end(), off);
            if (hit && e.parent != kNoEntry)
                dst.push_back(e.parent);
        }
    });
    std::vector<EntryId> folders;
    for (const auto& v : sliceParents)
        folders.insert(folders.end(), v.begin(), v.end());
    std::sort(folders.begin(), folders.end());
    folders.erase(std::unique(folders.begin(), folders.end()), folders.end());
    return folders;
}

EntryId workTree(const FileIndex& index, EntryId folder, std::unordered_map<EntryId, EntryId>& cache)
{
    if (const auto it = cache.find(folder); it != cache.end())
        return it->second;
    EntryId chain[64];
    std::vector<EntryId> deep;
    std::size_t n = 0;
    for (EntryId cur = folder; cur != kNoEntry; cur = index.parent(cur)) {
        if (n < std::size(chain))
            chain[n++] = cur;
        else
            deep.push_back(cur);
    }
    const std::size_t total = n + deep.size();
    const auto level = [&](std::size_t k) -> EntryId {
        const std::size_t rev = total - 1 - k;
        return rev < n ? chain[rev] : deep[rev - n];
    };
    const bool inProfile = total >= 3 && text::equalsIgnoreAsciiCase(index.name(level(1)), "Users");
    const std::size_t top = inProfile ? 4 : 1;
    const EntryId res = level(std::min(top, total - 1));
    cache.emplace(folder, res);
    return res;
}

} // namespace

NewestOutput newestFiles(const FileIndex& index, const NewestOptions& options, WorkerPool& pool,
    const std::function<bool()>& isCancelled)
{
    NewestOutput output;
    if (options.limit == 0 || options.perTree == 0 || (!options.folders && options.perFolder == 0))
        return output;
    const std::size_t kept = std::max<std::size_t>(options.limit * 4, 80);
    const std::size_t folderCap = options.folders ? 1 : options.perFolder;
    const std::size_t slotCount = index.slotCount();
    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    if (slices == 0)
        return output;
    const std::size_t parts = std::min(slices, static_cast<std::size_t>(pool.size()));
    std::optional<std::vector<EntryId>> markerFolders;
    if (options.limit >= 1024 && slotCount > kSliceSize)
        markerFolders = collectOutputMarkerFolders(index, pool);
    std::vector<std::vector<NameHit>> partial(parts);
    std::atomic<std::size_t> nextSlice {0};
    std::atomic<bool> cancelled {false};
    const bool choosing = !options.within.empty();
    const std::uint8_t skipped = EntryFlag::Deleted | EntryFlag::Root
        | (choosing ? 0 : EntryFlag::LowPriority | EntryFlag::Hidden); // else for ChosenTrees to say

    pool.parallelFor(parts, [&](std::size_t part) {
        // Flat open-addressing table for folderCap <= 4: zero per-folder heap
        // allocations and zero CRT heap lock contention across 16 workers.
        struct SmallSlot {
            EntryId parent = kNoEntry;
            std::uint8_t count = 0;
            std::array<NameHit, 4> items {};
        };
        class FlatFolderBest {
        public:
            explicit FlatFolderBest(std::size_t initialCap)
            {
                std::size_t cap = 256;
                while (cap < initialCap && cap < 65536)
                    cap <<= 1;
                m_slots.resize(cap);
            }
            SmallSlot& getOrInsert(EntryId parent)
            {
                if ((m_used + 1) * 2 > m_slots.size())
                    grow();
                const std::size_t mask = m_slots.size() - 1;
                for (std::size_t s = hash(parent) & mask;; s = (s + 1) & mask) {
                    if (m_slots[s].parent == kNoEntry) {
                        m_slots[s].parent = parent;
                        m_slots[s].count = 0;
                        ++m_used;
                        return m_slots[s];
                    }
                    if (m_slots[s].parent == parent)
                        return m_slots[s];
                }
            }
            void clear() noexcept
            {
                for (SmallSlot& s : m_slots)
                    s.parent = kNoEntry;
                m_used = 0;
            }
            const std::vector<SmallSlot>& data() const noexcept { return m_slots; }

        private:
            static std::size_t hash(EntryId key) noexcept
            {
                return static_cast<std::size_t>((std::uint64_t {key} * 0x9E3779B97F4A7C15ull) >> 32);
            }
            void grow()
            {
                std::vector<SmallSlot> bigger(m_slots.size() * 2);
                const std::size_t mask = bigger.size() - 1;
                for (const SmallSlot& s : m_slots) {
                    if (s.parent == kNoEntry)
                        continue;
                    std::size_t idx = hash(s.parent) & mask;
                    while (bigger[idx].parent != kNoEntry)
                        idx = (idx + 1) & mask;
                    bigger[idx] = s;
                }
                m_slots.swap(bigger);
            }
            std::vector<SmallSlot> m_slots;
            std::size_t m_used = 0;
        };

        TopK<RankBy::Newest> top(kept);
        OutputTrees outputs(index, markerFolders ? &*markerFolders : nullptr);
        ChosenTrees chosen(index, options.within, outputs);
        const bool useFlat = folderCap <= 4;
        FlatFolderBest flatByFolder(useFlat ? std::min<std::size_t>(kept * 2, 16384) : 16);
        std::unordered_map<EntryId, std::vector<NameHit>> largeByFolder;
        std::size_t liveEntries = 0;
        std::size_t replacements = 0;
        EntryId lastOutParent = kNoEntry;
        bool lastOutResult = false;
        EntryId lastFullParent = kNoEntry;
        NameHit lastFullWorst {};

        const auto rebuildTopAndPrune = [&] {
            std::vector<NameHit> all;
            all.reserve(liveEntries);
            if (useFlat) {
                for (const SmallSlot& s : flatByFolder.data()) {
                    if (s.parent != kNoEntry)
                        all.insert(all.end(), s.items.begin(), s.items.begin() + s.count);
                }
                flatByFolder.clear();
            } else {
                for (const auto& [parent, vec] : largeByFolder)
                    all.insert(all.end(), vec.begin(), vec.end());
                largeByFolder.clear();
            }
            if (all.size() > kept) {
                std::nth_element(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(kept), all.end(),
                    better<RankBy::Newest>);
                all.resize(kept);
            }
            top.clear();
            liveEntries = 0;
            replacements = 0;
            lastFullParent = kNoEntry;
            for (const NameHit& h : all) {
                const EntryId parent = index.scan(h.id).parent;
                if (useFlat) {
                    SmallSlot& s = flatByFolder.getOrInsert(parent);
                    s.items[s.count++] = h;
                } else {
                    largeByFolder[parent].push_back(h);
                }
                top.push(h);
                ++liveEntries;
            }
        };

        for (std::size_t slice = nextSlice.fetch_add(1, std::memory_order_relaxed); slice < slices;
             slice = nextSlice.fetch_add(1, std::memory_order_relaxed)) {
            if (cancelled.load(std::memory_order_relaxed))
                return;
            if (isCancelled && isCancelled()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::size_t first = slice * kSliceSize;
            const std::size_t count = std::min(kSliceSize, slotCount - first);
            const EntryScan* entries
                = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
            for (std::size_t i = 0; i < count; ++i) {
                const EntryScan& e = entries[i];
                if ((e.flags & skipped) || e.isDir() || e.parent == kNoEntry)
                    continue;
                const auto id = static_cast<EntryId>(first + i);
                const FileTime modified = knownTime(index.modified(id));
                if (modified == 0 || modified > options.notAfter || !top.mayAccept(0, modified))
                    continue;
                if (choosing && !chosen.lists(e))
                    continue;
                if (e.parent == lastOutParent && lastOutResult)
                    continue;
                const NameHit hit {id, 0, modified};
                if (e.parent == lastFullParent && !better<RankBy::Newest>(hit, lastFullWorst))
                    continue;
                std::size_t extLength = 0;
                const std::string_view name = index.fileName(e, extLength);
                if (!options.extensions.empty()) {
                    const std::string_view ext = name.substr(name.size() - extLength);
                    if (extLength == 0 || std::none_of(options.extensions.begin(), options.extensions.end(),
                            [&](const std::string& x) { return text::equalsFolded(ext, x); }))
                        continue;
                }
                if (extLength > 0 && !options.excludedExtensions.empty()) {
                    const std::string_view ext = name.substr(name.size() - extLength);
                    if (std::any_of(options.excludedExtensions.begin(), options.excludedExtensions.end(),
                            [&](const std::string& x) { return text::equalsFolded(ext, x); }))
                        continue;
                }
                if (!options.excludedFileNames.empty() && nameMatchesAny(name, options.excludedFileNames))
                    continue;
                if (isWorkFile(name, false))
                    continue;
                bool isOut = false;
                if (choosing) {
                    // looked at above
                } else if (e.parent == lastOutParent) {
                    isOut = lastOutResult;
                } else {
                    isOut = outputs.contains(e.parent);
                    lastOutParent = e.parent;
                    lastOutResult = isOut;
                }
                if (isOut)
                    continue;

                if (useFlat) {
                    SmallSlot& b = flatByFolder.getOrInsert(e.parent);
                    if (b.count < folderCap) {
                        b.items[b.count++] = hit;
                        top.push(hit);
                        ++liveEntries;
                        if (b.count == folderCap) {
                            lastFullParent = e.parent;
                            lastFullWorst = *std::max_element(b.items.begin(), b.items.begin() + b.count,
                                better<RankBy::Newest>);
                        }
                    } else {
                        auto worst = std::max_element(b.items.begin(), b.items.begin() + b.count,
                            better<RankBy::Newest>);
                        if (!better<RankBy::Newest>(hit, *worst)) {
                            lastFullParent = e.parent;
                            lastFullWorst = *worst;
                            continue;
                        }
                        *worst = hit;
                        ++replacements;
                        lastFullParent = e.parent;
                        lastFullWorst = *std::max_element(b.items.begin(), b.items.begin() + b.count,
                            better<RankBy::Newest>);
                    }
                } else {
                    std::vector<NameHit>& vec = largeByFolder[e.parent];
                    if (vec.size() < folderCap) {
                        vec.push_back(hit);
                        top.push(hit);
                        ++liveEntries;
                    } else {
                        auto worst = std::max_element(vec.begin(), vec.end(), better<RankBy::Newest>);
                        if (!better<RankBy::Newest>(hit, *worst))
                            continue;
                        *worst = hit;
                        ++replacements;
                    }
                }
                if (liveEntries >= kept * 4 || replacements >= kept * 2)
                    rebuildTopAndPrune();
            }
        }

        std::vector<NameHit> out;
        out.reserve(liveEntries);
        if (useFlat) {
            for (const SmallSlot& s : flatByFolder.data()) {
                if (s.parent != kNoEntry)
                    out.insert(out.end(), s.items.begin(), s.items.begin() + s.count);
            }
        } else {
            for (const auto& [parent, vec] : largeByFolder)
                out.insert(out.end(), vec.begin(), vec.end());
        }
        if (out.size() > kept) {
            std::nth_element(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(kept), out.end(),
                better<RankBy::Newest>);
            out.resize(kept);
        }
        partial[part] = std::move(out);
    });

    output.cancelled = cancelled.load();
    if (output.cancelled)
        return output;
    std::vector<NameHit> hits;
    std::size_t totalHits = 0;
    for (const auto& p : partial)
        totalHits += p.size();
    hits.reserve(totalHits);
    for (auto& p : partial)
        hits.insert(hits.end(), p.begin(), p.end());

    const std::size_t batch = kept;
    std::size_t sorted = 0;
    std::unordered_map<EntryId, std::size_t> perFolder;
    std::unordered_map<EntryId, std::size_t> perTree;
    std::unordered_map<EntryId, EntryId> treeCache;
    HiddenFolders::Memo hiddenMemo;
    for (std::size_t i = 0; i < hits.size(); ++i) {
        if (output.hits.size() >= options.limit)
            break;
        if (i == sorted) {
            const auto from = hits.begin() + static_cast<std::ptrdiff_t>(sorted);
            const auto to = hits.begin() + static_cast<std::ptrdiff_t>(std::min(hits.size(), sorted + batch));
            std::nth_element(from, to - 1, hits.end(), better<RankBy::Newest>);
            std::sort(from, to, better<RankBy::Newest>);
            sorted = static_cast<std::size_t>(to - hits.begin());
        }
        const NameHit& hit = hits[i];
        const EntryId parent = index.scan(hit.id).parent;
        if (parent == kNoEntry || (options.hiddenFolders && options.hiddenFolders->hides(index, index.scan(hit.id), hiddenMemo)))
            continue;
        std::size_t& inFolder = perFolder[parent];
        std::size_t& inTree = perTree[workTree(index, parent, treeCache)];
        if (inFolder >= folderCap || inTree >= options.perTree)
            continue;
        ++inFolder;
        ++inTree;
        if (!options.folders)
            output.hits.push_back(hit);
        else if (!(index.scan(parent).flags & EntryFlag::Root))
            output.hits.push_back({parent, 0, hit.modified});
    }
    return output;
}

bool isWorkFile(std::string_view name, bool isDir) noexcept
{
    if (name.empty())
        return true;
    if (name.front() == '.' || name.front() == '~')
        return true;
    if (isDir)
        return false;
    const std::size_t dot = name.rfind('.');
    const std::string_view stem = name.substr(0, dot);
    const auto hexEnd = std::find_if(stem.begin(), stem.end(), [](char c) {
        return !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
    });
    if (hexEnd - stem.begin() >= 16 && std::any_of(stem.begin(), hexEnd, [](char c) { return c > '9'; }))
        return true;
    if (dot == std::string_view::npos)
        return false;
    const std::string_view ext = name.substr(dot + 1);
    if (ext.empty())
        return false;
    static constexpr std::string_view kWorkExtensions[] {
        "tmp", "temp", "bak", "crdownload", "part", "partial", "download", "opdownload", "!ut", "lock", "lck",
        "swp", "swo", "log", "etl", "blf", "regtrans-ms", "dat", "db", "wal",
        "shm", "ldb", "edb", "jfm", "crc", "mmkv", "dmp", "mdmp", "symcache", "obj", "o", "pdb", "ilk", "idb", "iobj", "ipdb", "pch",
        "ipch", "tlog", "lastbuildstate", "exp", "ninja_log", "ninja_deps", "d", "pyc", "class", "cache",
    };
    static constexpr std::string_view kWorkSuffixes[] {"-wal", "-shm", "-journal"};
    if (ext.size() > 4 && text::equalsIgnoreAsciiCase(ext.substr(0, 4), "bak-"))
        return true;
    // Quick length + first-byte rejection before scanning the 47 extensions.
    static constexpr std::uint32_t kWorkLenMask = [] {
        std::uint32_t m = 0;
        for (const std::string_view w : kWorkExtensions)
            m |= std::uint32_t {1} << w.size();
        return m;
    }();
    static constexpr std::array<std::uint64_t, 2> kWorkFirstMask = [] {
        std::array<std::uint64_t, 2> m {};
        for (const std::string_view w : kWorkExtensions) {
            const auto c = static_cast<unsigned char>(w.front());
            m[c >> 6] |= std::uint64_t {1} << (c & 63);
        }
        return m;
    }();
    const unsigned char f = text::fold(ext.front());
    if (ext.size() < 32 && ((kWorkLenMask >> ext.size()) & 1u) && f < 128
        && ((kWorkFirstMask[f >> 6] >> (f & 63)) & 1ull)) {
        for (const std::string_view work : kWorkExtensions) {
            if (ext.size() == work.size() && text::equalsFolded(ext, work))
                return true;
        }
    }
    if (ext.size() > 4) {
        const unsigned char last = text::fold(ext.back());
        if (last == 'l' || last == 'm') {
            for (const std::string_view suffix : kWorkSuffixes) {
                if (ext.size() > suffix.size()
                    && text::equalsFolded(ext.substr(ext.size() - suffix.size()), suffix))
                    return true;
            }
        }
    }
    return false;
}

std::vector<EntryId> findRelativePath(const FileIndex& index, const std::vector<std::string>& names, bool foldersOnly,
    std::size_t limit, WorkerPool& pool, const std::function<bool()>& isCancelled)
{
    if (names.empty() || limit == 0 || names.back().size() > 0xFFFF || (isCancelled && isCancelled()))
        return {};
    const std::string& last = names.back();
    const std::size_t slotCount = index.slotCount();

    const auto parentsMatch = [&](EntryId parent) -> bool {
        std::size_t k = names.size() - 1;
        for (EntryId cur = parent; k > 0 && cur != kNoEntry; cur = index.parent(cur), --k) {
            if (!text::equalsIgnoreAsciiCase(index.name(cur), names[k - 1]))
                return false;
        }
        return k == 0;
    };

    if (index.accelEligible()) {
        std::vector<EntryId> moved;
        if (const auto accel = acquireSearchAccel(index, pool, moved)) {
            std::vector<std::uint32_t> matchedNids;
            const std::uint8_t lastExtLen = extensionLength(last, false);
            // Reuse an existing extension table. For one exact filename the
            // chunk scan costs far less than building buckets for every name.
            if (lastExtLen > 0 && lastExtLen < 0x80
                && (accel->lazyBuilt.load(std::memory_order_acquire) & SearchAccel::kLazyExt)) {
                ensureSearchAccelExt(index, *accel, pool);
                const std::string foldedExt = text::foldAscii(std::string_view(last).substr(last.size() - lastExtLen));
                std::size_t checked = 0;
                for (const std::uint32_t nid : accel->namesWithExtension(index, foldedExt)) {
                    if (++checked % kPostingBatch == 0 && isCancelled && isCancelled())
                        return {};
                    const std::string_view nm = index.nameAt(accel->nameOffsets[nid]);
                    if (nm.size() == last.size() && text::equalsIgnoreAsciiCase(nm, last))
                        matchedNids.push_back(nid);
                }
            } else if (last.size() >= 2) {
                const std::string foldedLast = text::foldAscii(last);
                const std::size_t chunks = accel->indexedNameChunks;
                std::vector<std::vector<std::uint32_t>> chunkHits(chunks);
                std::atomic<bool> cancelled {false};
                struct RelCtx {
                    const SearchAccel* accel;
                    const char* base;
                    std::size_t chunk;
                    std::string_view folded;
                    std::uint32_t lastId;
                    std::vector<std::uint32_t>* out;
                };
                const auto onHit = [](std::uint32_t pos, void* raw) noexcept -> bool {
                    auto* ctx = static_cast<RelCtx*>(raw);
                    const std::uint32_t nid = ctx->accel->locateInChunk(ctx->chunk, pos);
                    if (nid == SearchAccel::kNoName || nid == ctx->lastId)
                        return true;
                    const char* rec = ctx->base + (ctx->accel->nameOffsets[nid] & (FileIndex::kNameChunkSize - 1));
                    const std::string_view nm = FileIndex::storedNameView(rec);
                    const auto textStart = static_cast<std::uint32_t>(nm.data() - ctx->base);
                    if (pos == textStart && nm.size() == ctx->folded.size()) {
                        ctx->lastId = nid;
                        ctx->out->push_back(nid);
                    }
                    return true;
                };
                pool.parallelFor(chunks, [&](std::size_t c) {
                    if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                        cancelled.store(true, std::memory_order_relaxed);
                        return;
                    }
                    const std::uint32_t used = accel->chunkUsedBytes[c];
                    if (used == 0)
                        return;
                    RelCtx ctx {accel.get(), index.nameChunkData(c), c, foldedLast, SearchAccel::kNoName, &chunkHits[c]};
                    text::scanFoldedPaddedChunk(ctx.base, used, foldedLast, onHit, &ctx);
                });
                if (cancelled.load())
                    return {};
                for (const auto& v : chunkHits)
                    matchedNids.insert(matchedNids.end(), v.begin(), v.end());
            } else {
                const std::size_t chunks = accel->indexedNameChunks;
                std::vector<std::vector<std::uint32_t>> chunkHits(chunks);
                std::atomic<bool> cancelled {false};
                pool.parallelFor(chunks, [&](std::size_t c) {
                    if (cancelled.load(std::memory_order_relaxed) || (isCancelled && isCancelled())) {
                        cancelled.store(true, std::memory_order_relaxed);
                        return;
                    }
                    const std::uint32_t used = accel->chunkUsedBytes[c];
                    const char* const base = index.nameChunkData(c);
                    std::uint32_t nid = accel->chunkFirstName[c];
                    std::size_t at = 0;
                    while (at < used && base[at] != 0) {
                        const std::string_view nm = FileIndex::storedNameView(base + at);
                        if (nm.size() == last.size() && text::equalsIgnoreAsciiCase(nm, last))
                            chunkHits[c].push_back(nid);
                        ++nid;
                        at = static_cast<std::size_t>(nm.data() + nm.size() - base);
                    }
                });
                if (cancelled.load())
                    return {};
                for (const auto& v : chunkHits)
                    matchedNids.insert(matchedNids.end(), v.begin(), v.end());
            }

            // Postings from different slices aren't ordered. Keep the lowest
            // IDs in a bounded heap, including later renames to a lower ID.
            std::vector<EntryId> ids;
            const auto canEnter = [&](EntryId id) { return ids.size() < limit || id < ids.front(); };
            const auto keep = [&](EntryId id) {
                if (ids.size() < limit) {
                    ids.push_back(id);
                    if (ids.size() == limit)
                        std::make_heap(ids.begin(), ids.end());
                } else {
                    std::pop_heap(ids.begin(), ids.end());
                    ids.back() = id;
                    std::push_heap(ids.begin(), ids.end());
                }
            };
            if (!matchedNids.empty())
                ensureSearchAccelEntries(index, *accel, pool);
            std::size_t checked = 0;
            for (const std::uint32_t nid : matchedNids) {
                const std::uint32_t expectedOffset = accel->nameOffsets[nid];
                for (const EntryId id : accel->entriesOf(nid)) {
                    if (++checked % kPostingBatch == 0 && isCancelled && isCancelled())
                        return {};
                    if (!canEnter(id))
                        continue;
                    const EntryScan& e = index.scan(id);
                    if ((e.flags & (EntryFlag::Deleted | EntryFlag::Root)) || (foldersOnly && !e.isDir())
                        || e.nameOffset != expectedOffset)
                        continue;
                    if (!moved.empty() && std::binary_search(moved.begin(), moved.end(), id))
                        continue;
                    if (parentsMatch(e.parent))
                        keep(id);
                }
            }
            const auto checkLive = [&](EntryId id) {
                const EntryScan& e = index.scan(id);
                if ((e.flags & (EntryFlag::Deleted | EntryFlag::Root)) || (foldersOnly && !e.isDir()))
                    return;
                const std::string_view nm = index.name(e);
                if (nm.size() == last.size() && text::equalsIgnoreAsciiCase(nm, last) && parentsMatch(e.parent))
                    keep(id);
            };
            for (const EntryId id : moved) {
                if (id >= slotCount || !canEnter(id))
                    break; // sorted by ID
                checkLive(id);
            }
            for (std::size_t i = accel->indexedSlots; i < slotCount && ids.size() < limit; ++i)
                checkLive(static_cast<EntryId>(i));
            if (isCancelled && isCancelled())
                return {};
            std::sort(ids.begin(), ids.end());
            return ids;
        }
    }

    const std::size_t slices = (slotCount + kSliceSize - 1) / kSliceSize;
    std::vector<std::vector<EntryId>> partial(slices);
    std::atomic<bool> cancelled {false};
    NameBits& named = NameBits::forThisThread();
    if (!named.build(index, pool, isCancelled, false, [&](std::string_view name, std::size_t, bool, NameMatcher::NameScan&) {
            return name.size() == last.size() && text::equalsIgnoreAsciiCase(name, last)
                ? NameMatcher::NameCandidate::Normal
                : NameMatcher::NameCandidate::None;
        }))
        return {};

    pool.parallelFor(slices, [&](std::size_t slice) {
        if (cancelled.load(std::memory_order_relaxed))
            return;
        if (isCancelled && isCancelled()) {
            cancelled.store(true, std::memory_order_relaxed);
            return;
        }
        const std::size_t first = slice * kSliceSize;
        const std::size_t count = std::min(kSliceSize, slotCount - first);
        const EntryScan* entries
            = index.scanChunk(first >> FileIndex::kChunkBits).data() + (first & (FileIndex::kChunkSize - 1));
        std::vector<EntryId>& found = partial[slice];
        for (std::size_t i = 0; i < count && found.size() < limit; ++i) {
            const EntryScan& e = entries[i];
            if ((e.flags & (EntryFlag::Deleted | EntryFlag::Root)) || (foldersOnly && !e.isDir())
                || !named.has(e.nameOffset))
                continue;
            if (parentsMatch(e.parent))
                found.push_back(static_cast<EntryId>(first + i));
        }
    });

    if (cancelled.load())
        return {};
    std::vector<EntryId> ids;
    for (const auto& p : partial) {
        ids.insert(ids.end(), p.begin(), p.end());
        if (ids.size() >= limit)
            break;
    }
    if (ids.size() > limit)
        ids.resize(limit);
    return ids;
}

} // namespace ws
