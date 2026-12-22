#pragma once

#include "FileIndex.h"
#include "Pinyin.h"
#include "TextUtil.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

namespace ws {

// Read-only acceleration tables derived lazily from a privately held FileIndex
// under FileIndex::readLock(). The name/extension/entry subsets are filled on
// first use (see ensureSearchAccel* in NameSearch.cpp); only the name lookup
// core is built up front. Released automatically on IdleTrim or compact().
struct SearchAccel {
    static constexpr std::size_t kBlockBits = 8; // 256 bytes per lookup block
    static constexpr std::size_t kBlockSize = std::size_t {1} << kBlockBits;
    static constexpr std::size_t kBlocksPerChunk = FileIndex::kNameChunkSize >> kBlockBits; // 1024
    static constexpr std::uint32_t kNoName = 0xFFFF'FFFFu;

    struct HanName {
        std::uint32_t nameId = 0;
        pinyin::Masks masks {};
    };

    struct ExtSlot {
        std::uint64_t hash = 0; // 0 = empty slot
        std::uint32_t start = 0; // slice in extNameIds: [start, start + count)
        std::uint32_t count = 0;
        std::uint32_t sampleNameId = 0; // representative NameId for exact folded-ext comparison
    };

    std::size_t indexedSlots = 0;
    std::size_t indexedNameChunks = 0;
    std::uint32_t distinctNames = 0;
    std::uint64_t generation = 0;

    // Chunk metadata & O(1) byte-position / offset -> NameId mapping.
    std::vector<std::uint32_t> chunkFirstName; // size = indexedNameChunks + 1
    std::vector<std::uint32_t> chunkUsedBytes; // size = indexedNameChunks
    std::vector<std::uint32_t> chunkHanStart;  // size = indexedNameChunks + 1
    std::vector<std::uint32_t> chunkProgStart; // size = indexedNameChunks + 1
    std::vector<std::uint32_t> blockFirstName; // size = indexedNameChunks * kBlocksPerChunk
    std::vector<std::uint32_t> nameOffsets;    // size = distinctNames (strictly ascending)

    // Counts filled by buildSearchAccel, consumed when the lazy tables are made.
    std::uint32_t distinctHanNames = 0;
    std::uint32_t distinctProgramNames = 0;

    // Pre-filtered subsets for skipping irrelevant names in Pass 1 (lazy).
    mutable std::vector<HanName> hanNames;           // distinct names containing Han characters
    mutable std::vector<std::uint32_t> programNames; // distinct names with 3-char program extensions

    // Open-addressing hash table: folded extension -> CSR slice of NameIds (lazy).
    mutable std::vector<ExtSlot> extTable;           // power-of-two capacity (or empty)
    mutable std::vector<std::uint32_t> extNameIds;

    // CSR inverted index: NameId -> non-deleted non-root EntryIds (< indexedSlots) (lazy).
    mutable std::vector<std::uint32_t> nameEntryStart; // size = distinctNames + 1
    mutable std::vector<EntryId> nameEntries;

    // Lazy segment state. buildSearchAccel() fills only the always-needed name
    // lookup core; names/ext/entries are filled on first use by the matching
    // ensure helpers in NameSearch.cpp (lock-free acquire fast path, lazyMutex
    // on miss, release publish after swap).
    static constexpr std::uint8_t kLazyNames = 1;
    static constexpr std::uint8_t kLazyExt = 2;
    static constexpr std::uint8_t kLazyEntries = 4;
    mutable std::mutex lazyMutex;
    mutable std::atomic<std::uint8_t> lazyBuilt {0};

    static std::uint64_t foldedExtHash(std::string_view ext) noexcept
    {
        std::uint64_t h = 14695981039346656037ull;
        for (const char c : ext)
            h = (h ^ text::fold(c)) * 1099511628211ull;
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 33;
        return h == 0 ? 1 : h;
    }

    static bool isProgramExt(std::string_view ext) noexcept
    {
        if (ext.size() != 3)
            return false;
        constexpr std::string_view kPrograms[] {"exe", "com", "lnk", "bat", "cmd", "ps1"};
        for (const std::string_view p : kPrograms) {
            if (text::equalsFolded(ext, p))
                return true;
        }
        return false;
    }

    std::size_t memoryBytes() const
    {
        const std::lock_guard lock(lazyMutex);
        return chunkFirstName.capacity() * sizeof(std::uint32_t)
            + chunkUsedBytes.capacity() * sizeof(std::uint32_t)
            + chunkHanStart.capacity() * sizeof(std::uint32_t)
            + chunkProgStart.capacity() * sizeof(std::uint32_t)
            + blockFirstName.capacity() * sizeof(std::uint32_t)
            + nameOffsets.capacity() * sizeof(std::uint32_t)
            + hanNames.capacity() * sizeof(HanName)
            + programNames.capacity() * sizeof(std::uint32_t)
            + extTable.capacity() * sizeof(ExtSlot)
            + extNameIds.capacity() * sizeof(std::uint32_t)
            + nameEntryStart.capacity() * sizeof(std::uint32_t)
            + nameEntries.capacity() * sizeof(EntryId);
    }

    std::uint32_t locateInChunk(std::size_t chunk, std::uint32_t bytePos) const noexcept
    {
        if (chunk >= indexedNameChunks || bytePos >= chunkUsedBytes[chunk])
            return kNoName;
        const std::uint32_t end = chunkFirstName[chunk + 1];
        std::uint32_t id = blockFirstName[chunk * kBlocksPerChunk + (bytePos >> kBlockBits)];
        if (id >= end)
            return kNoName;
        const std::uint32_t target = static_cast<std::uint32_t>((chunk << FileIndex::kNameChunkBits) | bytePos);
        while (id + 1 < end && nameOffsets[id + 1] <= target)
            ++id;
        return id;
    }

    std::uint32_t locateExactOffset(std::uint32_t offset) const noexcept
    {
        const std::size_t chunk = offset >> FileIndex::kNameChunkBits;
        const auto bytePos = static_cast<std::uint32_t>(offset & (FileIndex::kNameChunkSize - 1));
        const std::uint32_t id = locateInChunk(chunk, bytePos);
        return id != kNoName && nameOffsets[id] == offset ? id : kNoName;
    }

    std::span<const EntryId> entriesOf(std::uint32_t nameId) const noexcept
    {
        const std::uint32_t from = nameEntryStart[nameId];
        const std::uint32_t to = nameEntryStart[nameId + 1];
        return {nameEntries.data() + from, to - from};
    }

    std::span<const std::uint32_t> namesWithExtension(const FileIndex& index, std::string_view foldedExt) const noexcept
    {
        if (extTable.empty() || foldedExt.empty() || foldedExt.size() >= 0x80)
            return {};
        const std::uint64_t h = foldedExtHash(foldedExt);
        const std::size_t mask = extTable.size() - 1;
        for (std::size_t s = static_cast<std::size_t>(h) & mask; extTable[s].hash != 0; s = (s + 1) & mask) {
            const ExtSlot& slot = extTable[s];
            if (slot.hash != h)
                continue;
            std::size_t extLen = 0;
            const std::string_view sample = index.nameWithExt(nameOffsets[slot.sampleNameId], extLen);
            if (extLen == foldedExt.size() && text::equalsFolded(sample.substr(sample.size() - extLen), foldedExt))
                return {extNameIds.data() + slot.start, slot.count};
        }
        return {};
    }
};

} // namespace ws
