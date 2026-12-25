#pragma once

#include "HotPages.h"
#include "JournalBudget.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>

namespace ws {

// Hands Win顺's memory back to Windows while nobody uses it. Unused, the app
// touches ~5 MB, yet everything it ever touched (the file index, the windows'
// graphics) stays in its working set: Windows trims a process only when memory
// runs short, so Task Manager shows ~230 MB. A while after the last window
// lost the focus, the pages go out of the working set to the standby list,
// counted as available memory, and come back by soft faults when used.
// All but those a window needs to come up (`keep`, see HotPages): the next
// opening finds them where they were and is as quick as any, while a search
// brings the file index back on its own threads (the launcher warms it when
// shown, see FileIndex::warm; measured 2026-10-12: a first name search ~10 ms
// instead of ~2.3 ms without that).
// Nothing is freed or rebuilt, so nothing has to load again.
//
// While Windows itself is short of memory (kShortOfMemoryLoad) more stays:
// what goes to the standby list then is taken by the other programs within
// minutes, and the next opening and search read it back from the disk one
// page at a time, while the disk is busy for the others too: a name search
// 4.4 s instead of tens of ms (GitHub #471, 86 % in use). So `keep` is asked
// for what the next use needs however short the memory is (the app: all the
// windows' hot pages and what a name search reads of the file index), and
// only the rest goes. Everything was held back then at first (0.50.0), and
// with a large program open (memory 90 % in use for hours) Win顺 sat on
// 700 MB of settings pages and its screenshot plugin on 420 MB of pictures
// put away, for as long as that program ran (GitHub #500): the one time the
// memory was wanted back.
//
// And what stays then is held in memory (PinnedPages, up to pinnedMost()):
// left alone by Win顺 only, it is still Windows' to take from a program
// nobody touched for hours, and the opening after a night read it back from
// the disk all the same: 6.2 s for the clipboard, 3.8 s for the bar under a
// file dialog (GitHub #564). Held again after each use, which may have
// taught the windows other pages, and let go once there is room again.
//
// Why nothing went back while Win顺 sat unused is kept (account()): a figure
// in Task Manager that stays up looks like a giving back that does not work,
// and the 运行状况 page says which it is.
class IdleTrim : public QObject {
public:
    // Short of memory: this much of it in use (Task Manager's "内存" figure,
    // MEMORYSTATUSEX::dwMemoryLoad) or more, and until it is kRoomAgain below
    // that again, so that a load at the mark does not go to and fro between
    // the two ways. 70: searches read from the disk for seconds at 77 and
    // 79 % too (GitHub #471's follow-up), and what stays for it is a few
    // dozen MB. The C++ plugins' own giving back names no pages
    // and does not look at it (src/plugins-common/IdleTrim.h, GitHub #577).
    static constexpr int kShortOfMemoryLoad = 70;
    static constexpr int kRoomAgain = 5;
    // And less than this much of it left for the programs to have (free, and
    // the standby list), until it is kRoomAgainAbove again. A share in use
    // says little by itself: 70 % of 32 GB leaves 9.6 GB, and what goes to
    // the standby list is taken only once the others have used that up. By
    // the share alone, a PC with 32 GB was "short" in 305 of 349 givings back
    // (its journal, 2026-12-08, the memory 58 to 97 % in use, 6 GB of it free
    // at the time), and Win顺 sat on some 130 MB there (61 to 155), held in
    // memory, for as long as nobody used it: to its user a Win顺 that does
    // not give its memory back. With 8 GB the two marks are one, as before (70 % leaves
    // 2.4 GB); with 16 GB short from 75 %, with 32 GB from 87.5 %. Asked at
    // each check (every 30 s while unused): short by then, what stays is
    // read back and held, off the GUI thread.
    static constexpr std::uint64_t kShortOfMemoryBelow = std::uint64_t {4} << 30;
    static constexpr std::uint64_t kRoomAgainAbove = std::uint64_t {5} << 30;

    // Windows' memory as read for that.
    struct Memory {
        int load = -1; // in use, percent; -1: Windows cannot tell
        std::uint64_t available = 0; // left for the programs to have, bytes (MEMORYSTATUSEX::ullAvailPhys)
    };
    static Memory memory() noexcept;
    // Whether that is short of memory, having been so at the last look or not.
    static constexpr bool shortOf(const Memory& memory, bool wasShort) noexcept
    {
        return memory.load >= (wasShort ? kShortOfMemoryLoad - kRoomAgain : kShortOfMemoryLoad)
            && memory.available < (wasShort ? kRoomAgainAbove : kShortOfMemoryBelow);
    }
    // Windows' memory in use now, in percent; -1 when it cannot tell.
    static int memoryLoad() noexcept { return memory().load; }
    // At most this much is held in memory while Windows is short of it: a
    // 64th of the memory there is, between 32 and 512 MB (512 MB of 32 GB,
    // 128 MB of 8 GB). Of more to keep, the scattered pages, which cost a
    // read each; the long runs come back in a few large reads.
    static std::size_t pinnedMost() noexcept;

    // What `keep` is asked for: what stays so that the next use is as quick
    // as one a moment after the last (Lean, as little as that takes), or what
    // it needs when the pages given back will not be in memory any more
    // (ShortOfMemory: more, see above).
    enum class Keep : std::uint8_t { Lean, ShortOfMemory };

    // `busy` names work under way that would touch the pages again at once
    // (the index loading or being built, files being read for content), or
    // returns null. `up`: a window of Win顺's is up and in use without the
    // focus (the clipboard, which leaves the keyboard focus where it was; a
    // pinned launcher), so not idle (GitHub #111: emptied 1.7 s after the
    // clipboard came, while it was in use). `keep`: the pages that stay;
    // without it, or while it has none to name, everything goes.
    explicit IdleTrim(std::function<const char*()> busy, std::function<bool()> up, std::function<PageSet(Keep)> keep = {},
        QObject* parent = nullptr);
    ~IdleTrim() override;

    // Work `busy` reports may have ended (the index is loaded, a catch-up is
    // done): emptied a few seconds later, not at the next recheck.
    void poke();
    // A window was opened: it is in use from now on (the clipboard never
    // takes the focus, which is what tells otherwise).
    void used();
    // Back from sleep or hibernation (also noticed by itself, at the first
    // check after it). Not emptied until Win顺 is next used, or for
    // kHeldAfterResumeMs awake: the pages the first opening needs (brought
    // back ahead, App's prewarm) stay. Emptied at wake, they went to the
    // standby list just as every program woke up and read its own back;
    // taken for those, the first opening read them from the disk again:
    // seconds (GitHub #111, "the first hotkey after an hour away took several
    // seconds"). Speed before a few MB.
    // Ten minutes, not for good: on a PC woken and used for other things
    // nothing went back for the day, the whole file index with it once the
    // background had read it (a save goes through all of it). By then the
    // others have read their own back, and a giving back leaves what the
    // first opening needs in memory all the same (`keep`).
    static constexpr int kHeldAfterResumeMs = 10 * 60 * 1000;
    void resumed();
    // Much was just freed while a window is in use (the settings' pages left
    // behind put away): given back now, in use or not. What the heap freed
    // stays in the working set, and nothing empties it while the window has
    // the focus (GitHub #467). What is on show comes back as it is touched.
    void freed();
    // Whether the memory was given back since last asked.
    bool takeTrimmed() noexcept { return m_trimmed.exchange(false); }
    // The same, without asking (for the diagnostics journal's "trigger").
    bool trimmed() const noexcept { return m_trimmed.load(); }

    // The last time the working set was emptied (here or by noteTrim()):
    // when (ms since 1970, 0: never since the start) and how many MB it gave back.
    struct LastTrim {
        qint64 atMs = 0;
        qint64 megabytes = 0;
    };
    LastTrim lastTrim() const noexcept { return {m_lastTrimAtMs.load(), m_lastTrimMb.load()}; }

    // What kept the memory from going back at the last check that found
    // Win顺 unused by the focus: a window with the focus is in use, and says
    // nothing here (the settings are, whenever their page asks).
    enum class Held : std::uint8_t {
        No,
        Resumed, // back from sleep, for kHeldAfterResumeMs
        Busy, // work under way (`busy`)
        WindowUp, // a window up and in use without the focus (`up`)
    };
    // The giving back as the 运行状况 page tells it: the last time, what
    // has kept the memory since, and whether more stays now. GUI thread.
    struct Account {
        LastTrim last;
        qint64 stayedMb = -1; // in memory after it (the private working set); -1: not known
        Held held = Held::No; // since the last time, or since the start
        const char* busy = nullptr; // Held::Busy: the work, as `busy` names it
        qint64 heldSinceMs = 0, heldSeenMs = 0; // ms since 1970: first found so, and last
        bool shortOfMemory = false; // now: what the next use needs stays, held in memory
        bool pinPaused = false; // user asked to give memory back now: not holding/pinning until next use
        Memory memory;
        qint64 pinnedMb = 0; // held in memory now
    };
    Account account() const;
    // Why the memory is, or is not, going back right now, for the diagnostics
    // package: what holds it (held after a resume, work under way, a window
    // up without the focus), whether Windows is short of memory (more stays
    // then), the last time and what stayed then. GUI thread.
    QJsonObject status() const;
    // Windows is short of memory as IdleTrim reads it (with kRoomAgain): more
    // stays when the memory is given back. GUI thread.
    bool shortOfMemory() const;
    // Give everything back right now (the 运行状况 page's 〔现在就归还〕): stops
    // any idle pass, unlocks every pinned page (SetProcessWorkingSetSizeEx
    // cannot evict VirtualLock'd pages), trims via `trimAll` (or empties this
    // process's working set when omitted), and pauses re-pinning until used()
    // is called again so closing the settings window does not pull the pinned
    // pages straight back into memory. Runs off the GUI thread; `done` runs
    // back on the GUI thread when finished.
    void giveBackNow(std::function<qint64()> trimAll = {}, std::function<void()> done = {});
    // How long after the last use the memory goes back; 20 s. Shorter for a
    // probe that times many openings (--idle-open-check).
    void setAfterUse(int ms) noexcept { m_afterUseMs = ms; }
    // Another time than kHeldAfterResumeMs, for a test.
    void setHeldAfterResume(int ms) noexcept { m_heldAfterResumeMs = ms; }
    // Another limit than pinnedMost() for what is held in memory; 0: nothing
    // is, as before GitHub #564 (a probe's comparison, --idle-open-no-hold).
    void setPinnedMost(std::size_t bytes) noexcept { m_pinMost = bytes; }
    // What is held in memory now, bytes (0 with room to spare). Any thread.
    std::size_t pinnedBytes() const { return m_pinned.bytes(); }
    // Private working-set growth above the last trim's floor before trimming
    // again; 32 MiB by default, 16 MiB for the main process (App), lower still
    // (e.g. 4 MiB) for lighter plugin processes whose whole idle footprint is
    // below that.
    void setTrimAbove(std::size_t bytes) noexcept { m_trimAbove = bytes; }
    // Another reading of memory(), for a test.
    void setMemory(std::function<Memory()> memory) { m_memory = std::move(memory); }
    // The same by the share in use alone, nothing told of what is left (so
    // the share decides): for a test, or a probe that times openings as if
    // Windows were short of memory (--idle-open-memory-load).
    void setMemoryLoad(std::function<int()> load)
    {
        m_memory = [load = std::move(load)] { return Memory {load(), 0}; };
    }

private:
    void check();
    void trim(); // now, unless one is under way or little is above what a trim leaves
    bool shortAt(const Memory& memory) const noexcept { return shortOf(memory, m_short); }
    void hold(Held why, const char* busy = nullptr); // found so at a check: account()'s
    void gaveBack(qint64 megabytes) noexcept; // just now: remembered as the last time
    bool inUse() const; // a window of Win顺's has the focus, or is up and in use (m_up)
    void startAfter(int ms);
    bool takeSlept(); // since the call before; measured from now on
    void journal(QJsonObject details, bool notable);

    std::function<const char*()> m_busy;
    std::function<bool()> m_up;
    // Since the last window lost the focus: one searches, opens what was found,
    // and often searches again within seconds; emptied in between, every open
    // would take the pages back.
    int m_afterUseMs = 20'000;
    std::size_t m_trimAbove = std::size_t {32} << 20;
    std::function<PageSet(Keep)> m_keep;
    std::function<Memory()> m_memory = &IdleTrim::memory;
    // Windows was short of memory the last time the memory was given back:
    // more stayed. With room again the floor below no longer holds, and what
    // stayed for that goes too.
    bool m_short = false;
    // Held in memory while Windows is short of it (see above). Due again
    // after each use (GUI thread); done on the worker.
    PinnedPages m_pinned;
    bool m_pinDue = true;
    // Set by giveBackNow(): do not prefetch/re-pin ShortOfMemory pages until
    // used() is called again (focusing Settings alone does not clear it).
    bool m_pinPausedUntilUsed = false;
    std::size_t m_pinMost = pinnedMost();
    // What stayed after the last time, private bytes: given back again once
    // kTrimAbove more has come on top (0: all went, or not yet).
    std::atomic<std::size_t> m_floor {0};
    bool m_heldAfterResume = false;
    int m_heldAfterResumeMs = kHeldAfterResumeMs;
    std::uint64_t m_resumedAwakeMs = 0; // awakeMs() as the system resumed
    // At the last check, on clocks with and without the time asleep: when
    // they part, the system slept in between.
    std::uint64_t m_lastTickMs = 0;
    std::uint64_t m_lastAwakeMs = 0;
    // What kept the memory at the checks since the last that gave it back
    // (account()); none: Held::No.
    struct Holding {
        Held why = Held::No;
        const char* busy = nullptr;
        qint64 sinceMs = 0, seenMs = 0;
    } m_holding;
    const char* m_waitingFor = nullptr; // logged once per reason
    QTimer m_timer;
    QElapsedTimer m_inactive; // since the last window lost the focus
    std::atomic<bool> m_trimmed {false};
    std::atomic<qint64> m_lastTrimAtMs {0};
    std::atomic<qint64> m_lastTrimMb {0};
    std::atomic<qint64> m_lastStayedMb {-1}; // in memory after it; -1: not known
    // "idle-trim" entries: the first few, then one every ten minutes; each
    // resume's hold, and each giving back that left far more than was kept
    // (notable), up to 30 an hour. One entry a giving back, written when it
    // is over: what there was, what was kept, what stayed.
    diagnostics::JournalBudget m_journal;
    std::atomic<int> m_activeWorkers {0}; // background trim passes running
    std::jthread m_worker; // joined on destruction; stopped on used()/resumed()
};

} // namespace ws
