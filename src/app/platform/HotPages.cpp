#include "HotPages.h"

#include <algorithm>
#include <utility>

#include <windows.h>
#include <psapi.h>

namespace ws {

namespace {

// Protections Windows cannot or need not read back: nothing behind them.
bool readable(const MEMORY_BASIC_INFORMATION& m)
{
    constexpr DWORD kNot = PAGE_NOACCESS | PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE;
    return m.State == MEM_COMMIT && m.Protect != 0 && !(m.Protect & kNot);
}

} // namespace

PageSet::PageSet(std::vector<Range> ranges)
    : m_ranges(std::move(ranges))
{
    std::erase_if(m_ranges, [](const Range& r) { return r.bytes == 0; });
    std::ranges::sort(m_ranges, {}, &Range::start);
    auto out = m_ranges.begin();
    for (auto in = m_ranges.begin(); in != m_ranges.end(); ++in) {
        if (out != m_ranges.begin() && in->start <= std::prev(out)->end())
            std::prev(out)->bytes = std::max(std::prev(out)->end(), in->end()) - std::prev(out)->start;
        else
            *out++ = *in;
    }
    m_ranges.erase(out, m_ranges.end());
    for (const Range& r : m_ranges)
        m_bytes += r.bytes;
}

PageSet PageSet::within(std::span<const std::pair<const void*, std::size_t>> blocks)
{
    std::vector<Range> ranges;
    ranges.reserve(blocks.size());
    for (const auto& [data, size] : blocks) {
        const auto from = reinterpret_cast<std::uintptr_t>(data);
        const std::uintptr_t start = (from + kPage - 1) / kPage * kPage;
        const std::uintptr_t end = (from + size) / kPage * kPage;
        if (start < end)
            ranges.push_back({start, end - start});
    }
    return PageSet(std::move(ranges));
}

PageSet PageSet::resident()
{
    // Asked again with room for what it said it holds (it grows meanwhile).
    std::vector<ULONG_PTR> buffer(1 + 16'384);
    for (int attempt = 0;; ++attempt) {
        if (::QueryWorkingSet(::GetCurrentProcess(), buffer.data(), static_cast<DWORD>(buffer.size() * sizeof(ULONG_PTR))))
            break;
        if (::GetLastError() != ERROR_BAD_LENGTH || attempt == 3)
            return {};
        buffer.resize(1 + buffer[0] + buffer[0] / 8 + 1'024);
    }
    const auto* info = reinterpret_cast<const PSAPI_WORKING_SET_INFORMATION*>(buffer.data());
    std::vector<Range> pages;
    pages.reserve(info->NumberOfEntries);
    for (ULONG_PTR i = 0; i < info->NumberOfEntries; ++i)
        pages.push_back({static_cast<std::uintptr_t>(info->WorkingSetInfo[i].VirtualPage) * kPage, kPage});
    return PageSet(std::move(pages));
}

PageSet PageSet::united(const PageSet& other) const
{
    std::vector<Range> all;
    all.reserve(m_ranges.size() + other.m_ranges.size());
    all.insert(all.end(), m_ranges.begin(), m_ranges.end());
    all.insert(all.end(), other.m_ranges.begin(), other.m_ranges.end());
    return PageSet(std::move(all));
}

PageSet PageSet::without(const PageSet& other) const
{
    PageSet left;
    left.m_ranges.reserve(m_ranges.size());
    auto cut = other.m_ranges.begin();
    for (const Range& r : m_ranges) {
        std::uintptr_t at = r.start;
        while (cut != other.m_ranges.end() && cut->end() <= at)
            ++cut;
        // `cut` stays on a range that reaches past this one's end: the next may begin inside it.
        for (auto c = cut; at < r.end(); ++c) {
            const std::uintptr_t to = c != other.m_ranges.end() ? std::min(c->start, r.end()) : r.end();
            if (at < to)
                left.m_ranges.push_back({at, to - at});
            if (c == other.m_ranges.end() || c->start >= r.end())
                break;
            at = std::max(at, c->end());
        }
    }
    for (const Range& r : left.m_ranges)
        left.m_bytes += r.bytes;
    return left;
}

PageSet PageSet::intersected(const PageSet& other) const
{
    PageSet both;
    auto a = m_ranges.begin();
    auto b = other.m_ranges.begin();
    while (a != m_ranges.end() && b != other.m_ranges.end()) {
        const std::uintptr_t from = std::max(a->start, b->start);
        const std::uintptr_t to = std::min(a->end(), b->end());
        if (from < to) {
            both.m_ranges.push_back({from, to - from});
            both.m_bytes += to - from;
        }
        (a->end() < b->end() ? a : b)++;
    }
    return both;
}

PageSet PageSet::smallest(std::size_t bytes) const
{
    if (m_bytes <= bytes)
        return *this;
    std::vector<Range> bySize = m_ranges;
    std::ranges::stable_sort(bySize, {}, &Range::bytes);
    std::size_t kept = 0;
    std::size_t count = 0;
    while (count < bySize.size() && kept + bySize[count].bytes <= bytes)
        kept += bySize[count++].bytes;
    bySize.resize(count);
    return PageSet(std::move(bySize));
}

PageSet PageSet::committed() const
{
    std::vector<Range> live;
    live.reserve(m_ranges.size());
    for (const Range& r : m_ranges) {
        std::uintptr_t at = r.start;
        while (at < r.end()) {
            MEMORY_BASIC_INFORMATION m {};
            if (!::VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof m))
                break;
            const std::uintptr_t regionEnd = reinterpret_cast<std::uintptr_t>(m.BaseAddress) + m.RegionSize;
            const std::uintptr_t to = std::min(r.end(), regionEnd);
            if (to <= at)
                break;
            if (readable(m))
                live.push_back({at, to - at});
            at = to;
        }
    }
    return PageSet(std::move(live));
}

PageSet PageSet::images() const
{
    std::vector<Range> live;
    live.reserve(m_ranges.size());
    for (const Range& r : m_ranges) {
        std::uintptr_t at = r.start;
        while (at < r.end()) {
            MEMORY_BASIC_INFORMATION m {};
            if (!::VirtualQuery(reinterpret_cast<const void*>(at), &m, sizeof m))
                break;
            const std::uintptr_t regionEnd = reinterpret_cast<std::uintptr_t>(m.BaseAddress) + m.RegionSize;
            const std::uintptr_t to = std::min(r.end(), regionEnd);
            if (to <= at)
                break;
            if (m.Type == MEM_IMAGE && readable(m))
                live.push_back({at, to - at});
            at = to;
        }
    }
    return PageSet(std::move(live));
}

void PageSet::release(std::stop_token stop) const
{
    // VirtualUnlock on pages that are not locked takes them out of the
    // working set (and says ERROR_NOT_LOCKED): over several allocations at
    // once, past pages freed since, leaving guard pages as they are; ~0.6 µs
    // a call and ~7 ms per 100 MB (measured 2026-11-12). On locked ones it
    // would unlock them: every page is asked about first, a batch at a time,
    // and the runs between the locked ones go. A batch that cannot be asked
    // about stays.
    constexpr std::size_t kBatch = 4'096;
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION> asked;
    asked.reserve(kBatch);
    const auto out = [](std::uintptr_t from, std::uintptr_t to) {
        if (from < to)
            ::VirtualUnlock(reinterpret_cast<void*>(from), to - from);
    };
    for (const Range& r : m_ranges) {
        for (std::uintptr_t from = r.start; from < r.end();) {
            if (stop.stop_requested())
                return;
            asked.clear();
            for (std::uintptr_t at = from; at < r.end() && asked.size() < kBatch; at += kPage)
                asked.push_back({reinterpret_cast<void*>(at), {}});
            const std::uintptr_t to = from + asked.size() * kPage;
            if (::QueryWorkingSetEx(::GetCurrentProcess(), asked.data(), static_cast<DWORD>(asked.size() * sizeof asked[0]))) {
                std::uintptr_t run = from;
                for (std::size_t i = 0; i < asked.size(); ++i) {
                    if (asked[i].VirtualAttributes.Valid && asked[i].VirtualAttributes.Locked) {
                        out(run, from + i * kPage);
                        run = from + (i + 1) * kPage;
                    }
                }
                out(run, to);
            }
            from = to;
        }
    }
}

std::size_t PageSet::prefetch() const
{
    const PageSet live = committed();
    if (live.empty())
        return 0;
    std::vector<WIN32_MEMORY_RANGE_ENTRY> entries;
    entries.reserve(live.ranges().size());
    for (const Range& r : live.ranges())
        entries.push_back({reinterpret_cast<void*>(r.start), static_cast<SIZE_T>(r.bytes)});
    ::PrefetchVirtualMemory(::GetCurrentProcess(), entries.size(), entries.data(), 0);
    return live.bytes();
}

std::size_t PinnedPages::hold(const PageSet& pages)
{
    const std::lock_guard lock(m_mutex);
    const HANDLE process = ::GetCurrentProcess();
    // Let go first, so that what is held never passes what is asked for.
    // VirtualUnlock on a page that is not locked would take it out of the
    // working set: only those Windows says are locked (freed and made anew
    // since, a page of ours no longer is).
    constexpr std::size_t kBatch = 4'096;
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION> asked;
    const PageSet gone = m_held.without(pages).committed(); // named: its ranges are looked at below
    for (const PageSet::Range& r : gone.ranges()) {
        for (std::uintptr_t from = r.start; from < r.end();) {
            asked.clear();
            for (std::uintptr_t at = from; at < r.end() && asked.size() < kBatch; at += PageSet::kPage)
                asked.push_back({reinterpret_cast<void*>(at), {}});
            if (::QueryWorkingSetEx(process, asked.data(), static_cast<DWORD>(asked.size() * sizeof asked[0]))) {
                for (std::size_t i = 0; i < asked.size(); ++i) {
                    if (asked[i].VirtualAttributes.Valid && asked[i].VirtualAttributes.Locked)
                        ::VirtualUnlock(asked[i].VirtualAddress, PageSet::kPage);
                }
            }
            from += asked.size() * PageSet::kPage;
        }
    }
    m_refused = 0;
    const PageSet wanted = pages.committed();
    if (wanted.empty()) {
        // The lower limit back as it was. Not the upper one: Windows takes
        // pages out at once to get under a smaller one, whatever they are
        // (those just let go, which are to stay until given back), and as a
        // wish only it holds nothing back.
        SIZE_T minimum = 0, maximum = 0;
        DWORD flags = 0;
        if (!m_held.empty() && m_minimumBefore && ::GetProcessWorkingSetSizeEx(process, &minimum, &maximum, &flags)) {
            ::SetProcessWorkingSetSizeEx(process, m_minimumBefore, maximum,
                QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);
        }
        m_held = {};
        return 0;
    }
    // A process may lock a little less than its working set's lower limit
    // (200 KB as it starts): raised to what is asked for and some to spare,
    // as a wish, not a floor (QUOTA_LIMITS_HARDWS_MIN_DISABLE). It takes no
    // privilege a user lacks.
    constexpr SIZE_T kSpare = SIZE_T {8} << 20;
    SIZE_T minimum = 0, maximum = 0;
    DWORD flags = 0;
    if (::GetProcessWorkingSetSizeEx(process, &minimum, &maximum, &flags)) {
        if (m_held.empty())
            m_minimumBefore = minimum;
        const SIZE_T needed = wanted.bytes() + kSpare;
        if (!::SetProcessWorkingSetSizeEx(process, needed, std::max(maximum, needed + kSpare),
                QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE))
            m_refused = ::GetLastError(); // and what fits under the old limit is held
    }
    wanted.prefetch(); // those on the disk in a few large reads, not a fault each under VirtualLock
    std::vector<PageSet::Range> held;
    held.reserve(wanted.ranges().size());
    for (const PageSet::Range& r : wanted.ranges()) {
        if (::VirtualLock(reinterpret_cast<void*>(r.start), r.bytes)) {
            held.push_back(r);
            continue;
        }
        const DWORD error = ::GetLastError();
        if (error == ERROR_WORKING_SET_QUOTA || error == ERROR_NO_SYSTEM_RESOURCES || error == ERROR_NOT_ENOUGH_MEMORY) {
            m_refused = error; // no more than this: the rest would be refused as well
            break;
        }
        // Freed, or its protection changed, since `committed()` looked: passed over.
    }
    m_held = PageSet(std::move(held));
    return m_held.bytes();
}

std::size_t PinnedPages::bytes() const
{
    const std::lock_guard lock(m_mutex);
    return m_held.bytes();
}

unsigned long PinnedPages::refused() const
{
    const std::lock_guard lock(m_mutex);
    return m_refused;
}

std::size_t HotPages::keptBytesFor(std::uint64_t totalPhys) noexcept
{
    constexpr std::size_t mb = std::size_t {1} << 20;
    // A quarter of a gigabyte of memory per megabyte kept, 16 MB at the least
    // and 64 at the most; 1 GB keeps it at 16, so does anything below.
    return static_cast<std::size_t>(std::clamp<std::uint64_t>(totalPhys / 256, 16 * mb, 64 * mb));
}

std::size_t HotPages::keptBytes() noexcept
{
    // Once: the computer's memory does not change while Win顺 runs.
    static const std::size_t bytes = [] {
        MEMORYSTATUSEX memory {};
        memory.dwLength = sizeof memory;
        if (!::GlobalMemoryStatusEx(&memory))
            return std::size_t {64} << 20;
        return keptBytesFor(memory.ullTotalPhys);
    }();
    return bytes;
}

PageSet HotPages::kept(std::initializer_list<const HotPages*> windows, std::size_t most, bool imagesOnly)
{
    PageSet all;
    for (const HotPages* window : windows) {
        if (window)
            all = all.united(window->pages());
    }
    if (imagesOnly)
        all = all.images();
    return all.smallest(most);
}

void HotPages::learn(const PageSet& used)
{
    const std::lock_guard lock(m_mutex);
    if (m_pages.empty()) {
        m_pages = m_first = used.smallest(kMostBytes);
        m_firstBytes = m_first.bytes();
        m_once = {};
        m_whole = m_pages.bytes() == used.bytes();
        return;
    }
    if (!m_whole)
        return; // what was left out then would come in now, and be too much again
    m_pages = m_pages.united(used.intersected(m_once));
    m_once = used.without(m_pages);
    if (m_pages.bytes() > m_first.bytes() + std::max(m_first.bytes(), kSlackBytes)) {
        m_pages = m_first;
        m_once = {};
    }
}

void HotPages::dropLocked(const PageSet& gone)
{
    if (m_pages.empty() || gone.empty())
        return;
    m_pages = m_pages.without(gone);
    m_once = m_once.without(gone);
    m_first = m_first.without(gone);
    if (m_pages.empty()) {
        m_first = {};
        m_once = {};
        m_firstBytes = 0;
        m_whole = true;
        return;
    }
    if (m_first.bytes() * 2 < m_firstBytes) {
        m_first = m_pages.smallest(kMostBytes);
        m_firstBytes = m_first.bytes();
        m_whole = m_first.bytes() == m_pages.bytes();
    }
}

void HotPages::prune(const PageSet& live)
{
    const std::lock_guard lock(m_mutex);
    if (m_pages.empty())
        return;
    const PageSet all = m_pages.united(m_once).united(m_first);
    dropLocked(all.without(live));
}

void HotPages::pruneUncommitted()
{
    PageSet tracked;
    {
        const std::lock_guard lock(m_mutex);
        if (m_pages.empty())
            return;
        tracked = m_pages.united(m_once).united(m_first);
    }
    const PageSet dead = tracked.without(tracked.committed());
    if (dead.empty())
        return;
    const std::lock_guard lock(m_mutex);
    dropLocked(dead);
}

PageSet HotPages::pages() const
{
    const std::lock_guard lock(m_mutex);
    return m_pages;
}

std::size_t HotPages::bytes() const
{
    const std::lock_guard lock(m_mutex);
    return m_pages.bytes();
}

} // namespace ws
