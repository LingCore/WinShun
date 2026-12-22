#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

namespace ws {

// Pages of this process's memory: address ranges of whole 4 KB pages, by
// address, that neither overlap nor touch. A value; any thread.
class PageSet {
public:
    static constexpr std::size_t kPage = 4096;

    struct Range {
        std::uintptr_t start = 0;
        std::size_t bytes = 0;
        constexpr std::uintptr_t end() const noexcept { return start + bytes; }
        friend bool operator==(const Range&, const Range&) = default;
    };

    PageSet() = default;
    // Of ranges in any order, overlapping or not; each on page boundaries.
    explicit PageSet(std::vector<Range> ranges);
    // The pages lying wholly inside these blocks of memory.
    static PageSet within(std::span<const std::pair<const void*, std::size_t>> blocks);
    // The working set: the pages in memory for this process now. ~2 ms for
    // 40,000 pages.
    static PageSet resident();

    PageSet united(const PageSet& other) const;
    PageSet without(const PageSet& other) const;
    PageSet intersected(const PageSet& other) const;
    // The smallest ranges, as many as fit in `bytes`.
    PageSet smallest(std::size_t bytes) const;

    std::span<const Range> ranges() const noexcept { return m_ranges; }
    std::size_t bytes() const noexcept { return m_bytes; }
    bool empty() const noexcept { return m_ranges.empty(); }
    friend bool operator==(const PageSet& a, const PageSet& b) noexcept { return a.m_ranges == b.m_ranges; }

    // The subset of ranges that are still committed and readable in this process.
    PageSet committed() const;
    // The subset of ranges that are an image's pages: the program's own and
    // the DLLs', mapped from their files. What stays in memory of these is
    // not private memory (Task Manager's "内存" figure) and takes no page
    // file, unlike the heap's pages.
    PageSet images() const;

    // Out of the working set, each keeping what it holds: to the standby
    // list, counted as available memory, and back by a soft fault when next
    // used. Pages locked in memory (VirtualLock) stay, locked. ~10 ms per 100 MB.
    // Stops between batches when `stop` is requested (e.g. user woke the app).
    void release(std::stop_token stop = {}) const;
    // Has Windows read back those of them it wrote to the disk, in large
    // reads side by side (PrefetchVirtualMemory), instead of one page fault
    // at a time. Those freed since are left out; those in memory cost next
    // to nothing. Returns the bytes asked for.
    std::size_t prefetch() const;

private:
    std::vector<Range> m_ranges;
    std::size_t m_bytes = 0;
};

// Pages held in memory whatever Windows is short of (VirtualLock): in the
// working set until let go, not Windows' to take. What stays when the memory
// is given back (IdleTrim's `keep`) is otherwise only left alone by Win顺:
// while memory is short for hours, Windows takes the pages of a program
// nobody touched by itself, the oldest first, and those are exactly the
// ones kept for the next opening. A clipboard asked for after a night, 84 %
// of the memory in use: 6.2 s until it was seen, the interface waiting on
// the thread that draws while that read its pages back from the disk one at
// a time; the bar under a file dialog 3.8 s (GitHub #564).
//
// Held pages cost nothing while held; they are real memory no other program
// can have, so the caller names few (IdleTrim::pinnedMost). Freed or
// unmapped meanwhile, a page is let go by Windows itself.
class PinnedPages {
public:
    PinnedPages() = default;
    ~PinnedPages() { hold({}); }
    PinnedPages(const PinnedPages&) = delete;
    PinnedPages& operator=(const PinnedPages&) = delete;

    // These from now on, and no others: those not in memory are read back
    // (in large reads) and all are locked; the ones held before and not
    // named now are let go, staying in the working set until given back.
    // Returns the bytes held. The working set's lower limit, which bounds
    // what a process may lock, is raised for them and put back with nothing
    // held. Any thread; one call at a time.
    std::size_t hold(const PageSet& pages);
    std::size_t bytes() const;
    // Windows' error for the pages it would not hold the last time; 0: none.
    unsigned long refused() const;

private:
    mutable std::mutex m_mutex;
    PageSet m_held;
    unsigned long m_refused = 0;
    std::size_t m_minimumBefore = 0; // the working set's lower limit as found, put back once nothing is held
};

// The pages a window needs to come up. They stay in memory while the rest is
// given back (IdleTrim), so an opening after sitting idle is as quick as one
// a moment after the last. Before, everything went, and the first opening
// brought back 13,000 to 40,000 pages one fault at a time: 10 to 50 ms more
// while Windows still had them in memory, 100 ms and seconds once it had
// given them to other programs and they came from the disk (GitHub #111,
// #265, #280). Should Windows take these all the same while memory is short,
// they are read back ahead at each press (PageSet::prefetch).
//
// Which pages: after the memory was given back, whatever is in the working
// set once the window is seen, and was not kept, was used since. The first
// time, that is taken as it is. From then on a page joins only when two such
// openings in a row had to bring it back: an opening also touches memory it
// never needs again (what it allocates anew, ~2 MB each time), and kept, that
// would add up. The caller leaves out what the file index holds: a search
// reads it on its own threads, and it is most of the memory.
//
// A window's very first opening after the start is not helped: nothing is
// learnt yet, and most of what it touches it makes then. Drawing the window
// once unseen after the first giving back, to learn from that, was tried:
// short of memory 148 to 211 ms instead of 183 to 259, not worth its code.
class HotPages {
public:
    // At most this much is taken the first time: of more, the scattered
    // pages, which cost a fault each, while the large runs are left to
    // Windows and nothing is added later. Grown since to twice that (or by
    // kSlackBytes, where that is more), what was added goes again: pages an
    // opening no longer uses are never told apart from those it does, and a
    // little is added every day. Those still used are back after two
    // openings; the first ones stay, so that no opening starts from nothing.
    // Twice: the first opening after the start shows an empty box, later
    // ones the last search's rows as well (43 MB, then 64, measured).
    static constexpr std::size_t kMostBytes = std::size_t {96} << 20;
    static constexpr std::size_t kSlackBytes = std::size_t {32} << 20;
    // At most this much stays in memory for all the windows together while
    // the rest is given back (kept()). What each window learnt adds up, and
    // it grows: 130 MB one morning, 174 by noon, and up to 384 MB as the
    // limits above allow; never given back, that was Win顺's memory at rest
    // (GitHub #459).
    static constexpr std::size_t kKeptBytes = std::size_t {64} << 20;
    // The same for this computer's memory, which is what App keeps: 64 MB, less
    // where the whole memory is small (a quarter of a gigabyte of memory per
    // megabyte kept, 16 MB at the least). Read once.
    static std::size_t keptBytes() noexcept;
    // The same while Windows is short of memory (IdleTrim::Keep::ShortOfMemory):
    // the long runs given back then do not wait in memory for their few large
    // reads, other programs take them, and the reads are from a disk that is
    // busy for those. Twice the above.
    static std::size_t keptBytesShort() noexcept { return 2 * keptBytes(); }
    // What `keptBytes()` reads the computer for, for a test to try other sizes.
    static std::size_t keptBytesFor(std::uint64_t totalPhys) noexcept;

    // What stays while the memory is given back: these windows' pages
    // together, and of more than kKeptBytes the scattered ones, which cost a
    // fault each; the long runs go, and are read back in a few large reads
    // when a window is asked for (pages(), PageSet::prefetch). Any thread.
    // `most`: another limit, for a probe that times openings with less kept.
    // `imagesOnly`: only the pages of program images (PageSet::images()),
    // which are not private memory; the heap's pages go.
    static PageSet kept(std::initializer_list<const HotPages*> windows, std::size_t most = kKeptBytes,
        bool imagesOnly = false);

    // `used`: in the working set as the window was seen, the first time
    // since the memory was given back, and not among those kept. Any thread.
    void learn(const PageSet& used);
    // Drop tracked pages no longer in `live` (pure; for tests and pruning).
    // If the baseline `m_first` lost over half its bytes, re-anchors it to
    // the surviving tracked pages so long-uptime churn does not reset to an
    // obsolete snapshot.
    void prune(const PageSet& live);
    // Drop tracked pages that have since been freed or decommitted in this process.
    void pruneUncommitted();
    PageSet pages() const;
    std::size_t bytes() const;

private:
    void dropLocked(const PageSet& gone);

    mutable std::mutex m_mutex;
    PageSet m_pages;
    PageSet m_once; // used at the last such opening, for the first time
    PageSet m_first; // m_pages as first taken (re-anchored if largely freed)
    std::size_t m_firstBytes = 0; // bytes of m_first when it was established
    bool m_whole = true; // all that was used then, not just kMostBytes of it
};

} // namespace ws
