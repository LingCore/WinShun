#pragma once

#include "Crawler.h"
#include "FileIndex.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace ws {

// Whether files lie under given folders. Neighbouring files share the
// cached answer for their parent. Use under a FileIndex read lock.
class UnderFolder {
public:
    UnderFolder(const FileIndex& index, EntryId folder)
        : m_index(index)
    {
        if (folder != kNoEntry)
            m_folders.push_back(folder);
        m_cache.fill({kNoEntry, false});
    }

    UnderFolder(const FileIndex& index, const std::vector<std::wstring>& folders)
        : UnderFolder(index, kNoEntry)
    {
        for (const std::wstring& path : folders) {
            const EntryId id = index.findPath(path);
            if (id != kNoEntry)
                m_folders.push_back(id);
        }
    }

    bool contains(EntryId id) const { return std::ranges::find(m_folders, id) != m_folders.end(); }

    bool operator()(EntryId id)
    {
        const EntryId parent = m_index.scan(id).parent;
        if (m_folders.empty() || parent == kNoEntry)
            return false;
        Slot& slot = m_cache[parent & (m_cache.size() - 1)];
        if (slot.parent != parent) {
            bool under = false;
            for (EntryId cur = parent; cur != kNoEntry && !under; cur = m_index.scan(cur).parent)
                under = contains(cur);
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
    std::vector<EntryId> m_folders;
    std::array<Slot, 4096> m_cache {};
};

// Whether an entry is one of Win顺's own that the index holds (OwnFolders:
// in the data folder but not its plugins): names to be found, not things to
// read or to list unasked. Use under a FileIndex read lock.
class UnderOwn {
public:
    UnderOwn(const FileIndex& index, const OwnFolders& own)
        : m_own(index, named({own.data, own.index}))
        , m_plugins(index, named({own.plugins}))
    {
    }

    bool operator()(EntryId id) { return m_own(id) && !m_plugins(id) && !m_plugins.contains(id); }

private:
    static std::vector<std::wstring> named(std::vector<std::wstring> folders)
    {
        std::erase_if(folders, [](const std::wstring& f) { return f.empty(); });
        return folders;
    }
    UnderFolder m_own;
    UnderFolder m_plugins;
};

} // namespace ws
