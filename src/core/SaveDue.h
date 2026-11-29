#pragma once

#include <chrono>
#include <cstdint>

// When IndexService writes the index to its file again while Win顺 runs.
//
// A save writes all of it (some 30 MB packed for 3 million names) and reads
// all of it to do so: memory given back to Windows since (IdleTrim) comes
// back, 140 MB of it on that index, every time. Quitting saves; a save while
// running is only for a Win顺 that ends without one (a crash, the power
// gone), and what it is worth is what the next start would have to do
// without it. Nothing, for what the change journals brought: they are read
// again from where the file stands, in the background, with the index
// searched as it was meanwhile. So such changes wait until they are a lot to
// read again; saved every half hour whatever had changed (up to 0.54.0), a PC
// nobody sat at took those 140 MB back 48 times a day for a few files a
// browser wrote.
namespace ws::savedue {

// What the index holds that its file does not, by what it takes to get again.
struct Unsaved {
    // Only a walk brings it back: what a walk, a share's pass or a folder's
    // watcher read, the rules, the chosen folders and links.
    bool walked = false;
    // The change journals bring it back, or it is free to have again (marks
    // on documents that changed): replayed at the next start.
    bool replayed = false;
    // Of the change journals since the file's positions, all volumes
    // together: read again at the next start, and lost for good (the whole
    // volume read again) once a journal has wrapped past them.
    std::uint64_t journalBytes = 0;
    // Documents read for their words: read again.
    std::uint32_t documents = 0;

    constexpr bool any() const noexcept { return walked || replayed || documents > 0; }
};

// No more often than this. Longer than the 20 idle minutes after which
// Windows turns a hard disk off (by default), which saves more often would
// never let it be.
inline constexpr std::chrono::minutes kInterval {30};
// A journal is 32 MB at the least (Windows' own default; 512 MB on the
// system disk of a Windows 11): a quarter of that is far from wrapping and
// read again in well under a second. A PC at work writes it in an hour or
// so (measured: 7 MB an hour with an editor open, 8 MB in the ten minutes a
// build of this project takes), one left alone in many.
inline constexpr std::uint64_t kJournalBytes = 8u << 20;
// Read again in seconds (a document takes 10-50 ms with the virus scanner).
inline constexpr std::uint32_t kDocuments = 100;
// Files of the content index that merges left behind go only once a snapshot
// no longer refers to them: with this much of them, at once.
inline constexpr std::uint64_t kGarbageBytes = 32u << 20;

enum class Reason : std::uint8_t { None, Walked, Garbage, Journal, Documents };

// Why a save is due `since` the last one, or None. `garbage`: bytes of files
// only a save lets go of, more than the last one left.
constexpr Reason reason(const Unsaved& unsaved, std::chrono::steady_clock::duration since, std::uint64_t garbage) noexcept
{
    if (garbage >= kGarbageBytes)
        return Reason::Garbage;
    if (since < kInterval)
        return Reason::None;
    if (unsaved.walked)
        return Reason::Walked;
    if (garbage > 0)
        return Reason::Garbage;
    if (unsaved.journalBytes >= kJournalBytes)
        return Reason::Journal;
    if (unsaved.documents >= kDocuments)
        return Reason::Documents;
    return Reason::None;
}

constexpr const char* name(Reason reason) noexcept
{
    switch (reason) {
    case Reason::Walked:
        return "walked";
    case Reason::Garbage:
        return "garbage";
    case Reason::Journal:
        return "journal";
    case Reason::Documents:
        return "documents";
    case Reason::None:
        break;
    }
    return "none";
}

} // namespace ws::savedue
