#include "IdleTrim.h"

#include "DiagnosticLog.h"

#include <QDateTime>
#include <QDebug>
#include <QGuiApplication>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTimeZone>
#include <QWindow>

#include <algorithm>
#include <thread>
#include <utility>

#include <windows.h>
#include <psapi.h>
#include <realtimeapiset.h>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr int kSettleMs = 5'000; // after busy work ended (poke)
constexpr int kBusyRecheckMs = 15'000; // while the index loads, catches up or reads content
// While unused: background work brings pages back. The content indexer's
// passes (30 s after start, then every 15 minutes and after changes) look
// only at the files that changed; just a full one (the first pass, other
// options, lost track, every 24 hours) goes through the whole file index,
// ~90 MB; copies, journal changes and saves.
// A check reads one number; only a working set above m_trimAbove is emptied.
constexpr int kRecheckMs = 30'000;
// More asleep than this between two checks (at most kRecheckMs apart, awake): woken up.
constexpr std::uint64_t kSleptMs = 10'000;

// Since the start, without the time asleep or hibernating (GetTickCount64 counts it).
std::uint64_t awakeMs()
{
    ULONGLONG unbiased = 0; // in 100 ns
    ::QueryUnbiasedInterruptTime(&unbiased);
    return unbiased / 10'000;
}

// Task Manager's Memory column, the private working set. Windows tells it
// from Windows 11 22H2 on (PROCESS_MEMORY_COUNTERS_EX2); before, the call
// succeeds and leaves it 0 (ProcessUsage.cpp), so nothing was ever above
// kTrimAbove: on Windows 10 Win顺 never gave its memory back (a user's memory
// report, 2026-11-17, 1809: ~250 MB all day, no "idle-trim" in a week, an
// EmptyWorkingSet took it to 1 MB). There the whole working set stands in,
// the program files' shared pages with it: read the same way before and
// after, the floor and kTrimAbove hold all the same.
struct WorkingSet {
    SIZE_T bytes = SIZE_MAX; // unknown: trim
    bool exact = true; // the private working set, not the whole one
};

WorkingSet privateWorkingSet()
{
    PROCESS_MEMORY_COUNTERS_EX2 counters {};
    counters.cb = sizeof(counters);
    if (!::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
            sizeof(counters))) {
        counters = {}; // in case an older Windows refuses the larger size
        counters.cb = sizeof(PROCESS_MEMORY_COUNTERS);
        if (!::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                sizeof(PROCESS_MEMORY_COUNTERS)))
            return {};
    }
    if (counters.PrivateWorkingSetSize != 0) // never really 0 when told
        return {counters.PrivateWorkingSetSize, true};
    return {counters.WorkingSetSize, false};
}

} // namespace

IdleTrim::Memory IdleTrim::memory() noexcept
{
    MEMORYSTATUSEX memory {sizeof memory};
    if (!::GlobalMemoryStatusEx(&memory))
        return {};
    return {static_cast<int>(memory.dwMemoryLoad), memory.ullAvailPhys};
}

std::size_t IdleTrim::pinnedMost() noexcept
{
    constexpr std::uint64_t kLeast = std::uint64_t {32} << 20, kMost = std::uint64_t {512} << 20;
    MEMORYSTATUSEX memory {sizeof memory};
    if (!::GlobalMemoryStatusEx(&memory))
        return static_cast<std::size_t>(kLeast);
    return static_cast<std::size_t>(std::clamp<std::uint64_t>(memory.ullTotalPhys / 64, kLeast, kMost));
}

IdleTrim::IdleTrim(std::function<const char*()> busy, std::function<bool()> up, std::function<PageSet(Keep)> keep, QObject* parent)
    : QObject(parent)
    , m_busy(std::move(busy))
    , m_up(std::move(up))
    , m_keep(std::move(keep))
    , m_lastTickMs(::GetTickCount64())
    , m_lastAwakeMs(awakeMs())
{
    m_timer.setSingleShot(true);
    m_inactive.start();
    connect(&m_timer, &QTimer::timeout, this, &IdleTrim::check);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) {
            m_heldAfterResume = false; // used: emptied a while after, as ever
            if (!m_pinPausedUntilUsed)
                m_pinDue = true;
            m_worker.request_stop(); // do not keep evicting pages while a window wakes up
        } else {
            m_inactive.restart();
            m_timer.start(m_afterUseMs);
        }
    });
    m_timer.start(m_afterUseMs);
}

IdleTrim::~IdleTrim()
{
    m_timer.stop();
    m_worker.request_stop();
}

bool IdleTrim::inUse() const
{
    if (m_up && m_up())
        return true;
    // Qt's application state follows the focus events only; closing the
    // focused window sets the focus window to null without ever going
    // inactive, so the state alone stays Active for good. A window of ours has
    // the focus, or the foreground window (a native dialog too) is ours.
    if (QGuiApplication::applicationState() != Qt::ApplicationActive)
        return false;
    // Minimized, a window may stay the foreground one (and Qt's focus window,
    // the application active) when Windows has no other to give it to: not in
    // use. Measured 2026-11-06: the settings minimized kept ~120 MB for good.
    const HWND foreground = ::GetForegroundWindow();
    if (foreground && ::IsIconic(foreground))
        return false;
    if (const QWindow* focus = QGuiApplication::focusWindow(); focus && focus->visibility() != QWindow::Minimized)
        return true;
    DWORD owner = 0;
    if (foreground)
        ::GetWindowThreadProcessId(foreground, &owner);
    return owner == ::GetCurrentProcessId();
}

bool IdleTrim::shortOfMemory() const
{
    return shortAt(m_memory ? m_memory() : Memory());
}

void IdleTrim::hold(Held why, const char* busy)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Anew when it is another reason, or the memory went back meanwhile
    // (freed(), the settings' button).
    if (m_holding.why != why || m_holding.busy != busy || m_holding.seenMs <= m_lastTrimAtMs.load())
        m_holding = {why, busy, now, now};
    else
        m_holding.seenMs = now;
}

IdleTrim::Account IdleTrim::account() const
{
    Account account;
    account.last = lastTrim();
    account.stayedMb = m_lastStayedMb.load();
    if (m_holding.why != Held::No && m_holding.seenMs > account.last.atMs) {
        account.held = m_holding.why;
        account.busy = m_holding.busy;
        account.heldSinceMs = m_holding.sinceMs;
        account.heldSeenMs = m_holding.seenMs;
    }
    account.memory = m_memory ? m_memory() : Memory();
    account.shortOfMemory = shortAt(account.memory);
    account.pinPaused = m_pinPausedUntilUsed;
    account.pinnedMb = static_cast<qint64>(m_pinned.bytes() >> 20);
    return account;
}

QJsonObject IdleTrim::status() const
{
    const char* busy = m_busy ? m_busy() : nullptr;
    const Account told = account();
    const LastTrim last = told.last;
    const int load = told.memory.load;
    const auto held = [&told]() -> QString {
        switch (told.held) {
        case Held::Resumed: return u"resumed"_s;
        case Held::Busy: return QString::fromLatin1(told.busy ? told.busy : "busy");
        case Held::WindowUp: return u"window up"_s;
        case Held::No: break;
        }
        return {};
    };
    return {
        {u"held_after_resume"_s, m_heldAfterResume},
        {u"short_of_memory"_s, told.shortOfMemory}, // more stays (Keep::ShortOfMemory); nothing is held back for it
        {u"memory_load"_s, load},
        {u"available_mb"_s, static_cast<qint64>(told.memory.available >> 20)},
        // What kept it at the checks since the last giving back, and from when.
        {u"held"_s, held()},
        {u"held_since"_s, told.heldSinceMs ? QDateTime::fromMSecsSinceEpoch(told.heldSinceMs, QTimeZone::UTC).toString(Qt::ISODate) : QString()},
        {u"waiting_for"_s, busy ? QString::fromLatin1(busy) : QString()},
        {u"window_up"_s, m_up && m_up()}, // the clipboard, a pinned launcher, a dialog's bar
        {u"after_use_ms"_s, m_afterUseMs},
        {u"last_trim_at"_s, last.atMs ? QDateTime::fromMSecsSinceEpoch(last.atMs, QTimeZone::UTC).toString(Qt::ISODate) : QString()},
        {u"last_trim_mb"_s, last.megabytes},
        {u"stayed_after_trim_mb"_s, told.stayedMb},
        {u"kept_after_trim_mb"_s, static_cast<qint64>(m_floor.load() >> 20)},
        {u"pinned_mb"_s, static_cast<qint64>(m_pinned.bytes() >> 20)}, // held in memory, not Windows' to take
        {u"pin_paused"_s, m_pinPausedUntilUsed},
    };
}

void IdleTrim::poke()
{
    // Not asking inUse() here: right after a window closes the foreground may
    // not have moved yet; check() asks again when the time is up.
    if (m_busy())
        return;
    startAfter(static_cast<int>(std::max<qint64>(std::min(kSettleMs, m_afterUseMs), m_afterUseMs - m_inactive.elapsed())));
}

void IdleTrim::startAfter(int ms)
{
    if (!m_timer.isActive() || m_timer.remainingTime() > ms)
        m_timer.start(ms);
}

void IdleTrim::used()
{
    m_heldAfterResume = false;
    m_pinPausedUntilUsed = false;
    m_pinDue = true; // it may have taught the windows other pages
    m_worker.request_stop();
    m_inactive.restart();
    m_timer.start(m_afterUseMs);
}

void IdleTrim::resumed()
{
    m_worker.request_stop();
    m_pinDue = true; // a holding stopped here is done again
    takeSlept(); // told of: the next check does not find that sleep again
    m_resumedAwakeMs = awakeMs();
    if (std::exchange(m_heldAfterResume, true))
        return;
    qInfo() << "Idle trim: held after the system resumed, until Win顺 is used";
    journal({{u"held"_s, u"resumed"_s}}, true);
}

void IdleTrim::journal(QJsonObject details, bool notable)
{
    if (!m_journal.take(notable, ::GetTickCount64()))
        return;
    if (m_journal.skipped() > 0) // those left out before this one
        details.insert(u"skipped"_s, m_journal.skipped());
    diagnostics::record(u"idle-trim"_s, details);
}

// A check due while the system slept comes at once as it wakes, before
// Windows tells of the resume (GitHub #111: emptied 4.6 s before it).
bool IdleTrim::takeSlept()
{
    const std::uint64_t tick = ::GetTickCount64();
    const std::uint64_t awake = awakeMs();
    const std::uint64_t passed = tick - m_lastTickMs;
    const std::uint64_t awakeFor = std::min(passed, awake - m_lastAwakeMs);
    m_lastTickMs = tick;
    m_lastAwakeMs = awake;
    return passed - awakeFor > kSleptMs;
}

void IdleTrim::giveBackNow(std::function<qint64()> trimAll, std::function<void()> done)
{
    const Memory memory = m_memory ? m_memory() : Memory();
    const bool isShort = shortAt(memory);
    m_short = isShort;
    m_pinPausedUntilUsed = true;
    m_pinDue = false;
    m_holding = {};
    m_waitingFor = nullptr;
    m_trimmed = true;

    std::jthread previous = std::move(m_worker);
    previous.request_stop();
    m_activeWorkers.fetch_add(1, std::memory_order_acq_rel);
    m_worker = std::jthread([this, memory, isShort, trimAll = std::move(trimAll), done = std::move(done),
                                previous = std::move(previous)](std::stop_token) mutable {
        const auto finished = qScopeGuard([this] { m_activeWorkers.fetch_sub(1, std::memory_order_release); });
        try {
            if (previous.joinable()) {
                previous.request_stop();
                previous.join();
            }
            const WorkingSet before = privateWorkingSet();
            const std::size_t pinnedBefore = m_pinned.bytes();
            // Unlock VirtualLock'd pages first: SetProcessWorkingSetSizeEx(-1, -1)
            // cannot evict locked pages.
            m_pinned.hold({});

            qint64 megabytes = 0;
            SIZE_T after = SIZE_MAX;
            if (trimAll) {
                megabytes = trimAll();
                after = privateWorkingSet().bytes;
            } else {
                ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
                after = privateWorkingSet().bytes;
                if (before.bytes != SIZE_MAX && after != SIZE_MAX && before.bytes > after)
                    megabytes = static_cast<qint64>((before.bytes - after) / (1024 * 1024));
            }
            m_floor = 0;
            gaveBack(megabytes);
            const auto beforeMb = before.bytes == SIZE_MAX ? qint64 {-1} : static_cast<qint64>(before.bytes / (1024 * 1024));
            const auto unpinnedMb = static_cast<qint64>(pinnedBefore >> 20);
            const auto stayedMb = after == SIZE_MAX ? qint64 {-1} : static_cast<qint64>(after >> 20);
            m_lastStayedMb = stayedMb;

            qInfo().nospace() << "Idle trim (manual): " << beforeMb << " MB, unpinned " << unpinnedMb
                              << " MB, gave back " << megabytes << " MB, stayed " << stayedMb << " MB";

            QJsonObject details {
                {u"manual"_s, true},
                {u"gave_back_mb"_s, megabytes},
            };
            if (beforeMb >= 0)
                details.insert(before.exact ? u"private_mb"_s : u"working_set_mb"_s, beforeMb);
            if (unpinnedMb > 0)
                details.insert(u"unpinned_mb"_s, unpinnedMb);
            if (stayedMb >= 0)
                details.insert(u"stayed_mb"_s, stayedMb);
            if (memory.load >= 0)
                details.insert(u"memory_load"_s, memory.load);
            if (memory.available > 0)
                details.insert(u"available_mb"_s, static_cast<qint64>(memory.available >> 20));
            if (isShort)
                details.insert(u"short_of_memory"_s, true);

            QMetaObject::invokeMethod(this, [this, details = std::move(details), done = std::move(done)] {
                journal(details, true);
                if (done)
                    done();
            }, Qt::QueuedConnection);
        } catch (...) {
        }
    });
}

void IdleTrim::gaveBack(qint64 megabytes) noexcept
{
    m_lastTrimMb = megabytes;
    m_trimmed = true; // the next opening brings the pages a search reads back (App)
    m_lastTrimAtMs = QDateTime::currentMSecsSinceEpoch();
}

void IdleTrim::check()
{
    if (takeSlept())
        resumed();
    if (inUse()) {
        m_heldAfterResume = false;
        // Up without the focus (the launcher pinned, for hours perhaps): its
        // user may well wonder. With the focus there is nothing to tell.
        if (m_up && m_up())
            hold(Held::WindowUp);
        m_timer.start(m_afterUseMs);
        return;
    }
    if (m_heldAfterResume) {
        const std::uint64_t awakeFor = awakeMs() - m_resumedAwakeMs;
        if (awakeFor < static_cast<std::uint64_t>(m_heldAfterResumeMs)) {
            hold(Held::Resumed);
            m_timer.start(static_cast<int>(std::min<std::uint64_t>(kRecheckMs, m_heldAfterResumeMs - awakeFor + 1)));
            return;
        }
        m_heldAfterResume = false; // long enough: as ever from here on
    }
    // In the diagnostics journal, as "idle-trim": an opening right after one
    // brings the pages back (soft faults; hard ones after a hibernation, or
    // once Windows took the standby pages for others), GitHub #111.
    if (const char* busy = m_busy()) {
        if (busy != m_waitingFor) {
            qInfo() << "Idle trim: waiting," << busy;
            journal({{u"waiting"_s, QString::fromLatin1(busy)}}, false);
        }
        m_waitingFor = busy;
        hold(Held::Busy, busy);
        m_timer.start(kBusyRecheckMs);
        return;
    }
    m_waitingFor = nullptr;
    m_holding = {}; // nothing keeps it: given back now, or little enough as it is
    trim();
    m_timer.start(kRecheckMs);
}

void IdleTrim::freed()
{
    trim();
}

void IdleTrim::trim()
{
    if (m_activeWorkers.load(std::memory_order_acquire) > 0)
        return;
    // Windows short of memory: what the next use needs stays as well
    // (Keep::ShortOfMemory). With room again that goes too, whatever stayed
    // the last time. After an explicit manual give-back (giveBackNow), stay
    // lean and do not prefetch/re-pin until used() is called again.
    const Memory memory = m_memory ? m_memory() : Memory();
    const int load = memory.load;
    const bool isShort = shortAt(memory);
    const bool wasShort = std::exchange(m_short, isShort);
    const bool holdShort = isShort && !m_pinPausedUntilUsed;
    if (wasShort && !isShort)
        m_floor = 0;
    // What stays is held in memory while Windows is short of it: from when
    // it gets short, and again after each use. Let go with room again.
    const bool pin = holdShort && m_keep && m_pinMost > 0 && (std::exchange(m_pinDue, false) || !wasShort);
    const bool letGo = !holdShort && m_pinned.bytes() > 0;
    if (letGo)
        m_floor = 0;
    const WorkingSet now = privateWorkingSet();
    const bool give = now.bytes > m_floor.load() + m_trimAbove;
    if (!give && !pin && !letGo)
        return;
    const SIZE_T bytes = now.bytes;
    PageSet keep = m_keep ? m_keep(holdShort ? Keep::ShortOfMemory : Keep::Lean) : PageSet();
    const auto megabytes = static_cast<qint64>(bytes / (1024 * 1024));
    const auto keepMb = static_cast<qint64>(keep.bytes() >> 20);
    if (give) {
        qInfo().nospace() << "Idle trim: " << megabytes << " MB, keeping " << keepMb << " MB"
                          << (holdShort ? " (Windows short of memory: what the next use needs stays, held in memory)" : "");
    }
    QJsonObject details {{now.exact ? u"private_mb"_s : u"working_set_mb"_s, megabytes}};
    if (!give)
        details.insert(u"gave_back"_s, false); // only held in memory, or let go
    if (load >= 0)
        details.insert(u"memory_load"_s, load);
    if (memory.available > 0) // with the share in use, what "short" is read from
        details.insert(u"available_mb"_s, static_cast<qint64>(memory.available >> 20));
    if (isShort)
        details.insert(u"short_of_memory"_s, true);
    if (isShort && m_pinPausedUntilUsed)
        details.insert(u"pin_paused"_s, true);
    if (!keep.empty())
        details.insert(u"keep_mb"_s, keepMb);
    // ~10 ms per 100 MB: not on the GUI thread, so a hotkey pressed
    // meanwhile is not held up, and stoppable if the user wakes the app
    // mid-pass.
    if (give)
        m_trimmed = true;
    m_activeWorkers.fetch_add(1, std::memory_order_acq_rel);
    const SIZE_T trimAbove = m_trimAbove;
    m_worker = std::jthread([this, bytes, keepMb, trimAbove, give, pin, letGo, most = m_pinMost, keep = std::move(keep), details = std::move(details)](std::stop_token stop) mutable {
        const auto finished = qScopeGuard([this] { m_activeWorkers.fetch_sub(1, std::memory_order_release); });
        try {
            // In the journal once it is over, with what stayed: a giving back
            // that gives little back is what "the memory stays high" looks
            // like from outside (GitHub #459). Far more than was kept: said
            // each time, not just every ten minutes.
            const auto tell = [this, &details](bool notable) {
                QMetaObject::invokeMethod(this, [this, details = std::move(details), notable] { journal(details, notable); },
                    Qt::QueuedConnection);
            };
            // What stays is held first (and what is held no longer let go, to
            // leave with the rest): what Windows took of it meanwhile is read
            // back here, on this thread, not under the next opening.
            if ((pin || letGo) && !stop.stop_requested()) {
                const std::size_t held = m_pinned.hold(pin ? keep.smallest(most) : PageSet());
                if (pin) {
                    details.insert(u"pinned_mb"_s, static_cast<qint64>(held >> 20));
                    if (const unsigned long refused = m_pinned.refused()) {
                        details.insert(u"pin_refused"_s, static_cast<qint64>(refused));
                        qInfo() << "Idle trim: Windows would not hold all of what stays in memory, error" << refused;
                    }
                }
            }
            if (give && !stop.stop_requested()) {
                if (keep.empty()) { // all of it, in one call
                    ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
                } else if (const PageSet cold = PageSet::resident().without(keep); !stop.stop_requested()) {
                    cold.release(stop);
                }
            }
            if (stop.stop_requested()) { // woken mid-trim: do not record the active working set as m_floor
                details.insert(u"stopped"_s, true);
                tell(false);
                return;
            }
            if (!give) {
                tell(false);
                return;
            }
            const SIZE_T after = privateWorkingSet().bytes;
            m_floor = keep.empty() || after == SIZE_MAX ? 0 : after;
            gaveBack(static_cast<qint64>((bytes > after ? bytes - after : 0) / (1024 * 1024)));
            const auto stayedMb = after == SIZE_MAX ? qint64 {-1} : static_cast<qint64>(after >> 20);
            m_lastStayedMb = stayedMb;
            if (stayedMb >= 0)
                details.insert(u"stayed_mb"_s, stayedMb);
            const bool much = stayedMb > keepMb + static_cast<qint64>(trimAbove >> 20);
            if (much)
                qInfo() << "Idle trim:" << stayedMb << "MB stayed";
            tell(much);
        } catch (...) {
        }
    });
}

} // namespace ws
