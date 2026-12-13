#include "DiagnosticLog.h"
#include "TriggerJournal.h"
#include "platform/IdleTrim.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

#include <atomic>
#include <vector>

using namespace Qt::StringLiterals;

namespace {

// Windows' memory as these tests read it: with room to spare, whatever the
// machine running them has (short of it, nothing is given back).
constexpr int kRoomToSpare = 50;
constexpr int kShort = 86; // GitHub #471's
static_assert(kRoomToSpare < ws::IdleTrim::kShortOfMemoryLoad - ws::IdleTrim::kRoomAgain && kShort >= ws::IdleTrim::kShortOfMemoryLoad);

// Allocate and dirty enough private memory to exceed IdleTrim's 32 MB threshold.
struct DirtyMemory {
    explicit DirtyMemory(std::size_t megabytes)
        : bytes(megabytes * 1024 * 1024)
        , data(static_cast<char*>(::VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
    {
        for (std::size_t i = 0; data && i < bytes; i += 4096)
            data[i] = static_cast<char>(i & 0xFF);
    }
    ~DirtyMemory()
    {
        if (data)
            ::VirtualFree(data, 0, MEM_RELEASE);
    }
    DirtyMemory(const DirtyMemory&) = delete;
    DirtyMemory& operator=(const DirtyMemory&) = delete;

    const std::size_t bytes;
    char* const data;
};

// The newest entry of this kind in the diagnostics journal; empty: none.
QJsonObject lastJournalled(QStringView event)
{
    QJsonObject found;
    const auto log = ws::diagnostics::current();
    if (!log)
        return found;
    for (const auto& file : log->snapshot()) {
        for (const QByteArray& line : file.bytes.split('\n')) {
            const QJsonObject entry = QJsonDocument::fromJson(line).object();
            if (entry.value(u"event"_s).toString() == event)
                found = entry.value(u"details"_s).toObject();
        }
    }
    return found;
}

} // namespace

class IdleTrimAndTriggerTest : public QObject {
    Q_OBJECT

private slots:
    void idleTrimCanBeCancelledAndDestroyedSafely()
    {
        const DirtyMemory memory(40);
        const DirtyMemory kept(1);
        QVERIFY(memory.data != nullptr);
        QVERIFY(kept.data != nullptr);
        const ws::PageSet keepSet({{reinterpret_cast<std::uintptr_t>(kept.data), kept.bytes}});
        std::atomic<bool> inUse {false};
        {
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [&] { return inUse.load(); },
                [&](ws::IdleTrim::Keep) { return keepSet; });
            trim.setMemoryLoad([] { return kRoomToSpare; });
            trim.setAfterUse(30);
            trim.used(); // arm the timer with the shortened 30 ms interval
            QTRY_VERIFY_WITH_TIMEOUT(trim.trimmed(), 2000);
            QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > 0, 2000);
            // Calling used() cancels any in-flight trim and resets the timer cleanly.
            trim.used();
            // Leaving scope destroys IdleTrim and joins any active std::jthread cleanly.
        }
        // Destroy right after a trim triggers to verify destructor stop+join safety
        // on the cancellable PageSet::release(stop_token) path.
        {
            const DirtyMemory more(40);
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; },
                [&](ws::IdleTrim::Keep) { return keepSet; });
            trim.setMemoryLoad([] { return kRoomToSpare; });
            trim.setAfterUse(10);
            trim.used();
            QTest::qWait(25);
        }
        QVERIFY(true);
    }

    // In use, nothing is given back by itself; freed() gives back all the same
    // (the settings' pages put away with the window open, GitHub #467).
    void freedGivesBackWhileInUse()
    {
        const DirtyMemory memory(40);
        QVERIFY(memory.data != nullptr);
        ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return true; });
        trim.setMemoryLoad([] { return kRoomToSpare; });
        trim.setAfterUse(20);
        trim.used();
        QTest::qWait(200); // several checks over: in use each time
        QVERIFY(!trim.trimmed());
        QCOMPARE(trim.lastTrim().atMs, qint64 {0});
        trim.freed();
        QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > 0, 2000);
        QVERIFY(trim.trimmed());
        QVERIFY(trim.lastTrim().megabytes >= 30);
    }

    // What the diagnostics package says of it (summary.json "idle_trim").
    void statusTellsWhatHoldsTheMemory()
    {
        const DirtyMemory memory(40);
        const char* busy = "reading content";
        bool up = true;
        ws::IdleTrim trim([&] { return busy; }, [&] { return up; });
        trim.setMemoryLoad([] { return kRoomToSpare; });
        QJsonObject status = trim.status();
        QCOMPARE(status.value(u"waiting_for").toString(), QStringLiteral("reading content"));
        QCOMPARE(status.value(u"window_up").toBool(), true);
        QCOMPARE(status.value(u"held_after_resume").toBool(), false);
        QCOMPARE(status.value(u"last_trim_at").toString(), QString());

        trim.resumed();
        QCOMPARE(trim.status().value(u"held_after_resume").toBool(), true);

        busy = nullptr;
        up = false;
        trim.setAfterUse(30);
        trim.used(); // in use again: no longer held
        QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > 0, 2000);
        status = trim.status();
        QCOMPARE(status.value(u"waiting_for").toString(), QString());
        QCOMPARE(status.value(u"window_up").toBool(), false);
        QCOMPARE(status.value(u"held_after_resume").toBool(), false);
        QVERIFY(status.value(u"last_trim_at").toString().endsWith(u'Z'));
        QVERIFY(status.value(u"last_trim_mb").toInt() >= 40);
    }

    // One journal entry a giving back, written when it is over: what there
    // was, what was kept and what stayed (GitHub #459: "returned 42 MB" on
    // the page, and nothing to say that 600 MB were still there).
    void journalTellsWhatStayed()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ws::diagnostics::initialize(temp.path());
        {
            const DirtyMemory memory(40);
            const DirtyMemory kept(1);
            const ws::PageSet keepSet({{reinterpret_cast<std::uintptr_t>(kept.data), kept.bytes}});
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; }, [&](ws::IdleTrim::Keep) { return keepSet; });
            trim.setMemoryLoad([] { return kRoomToSpare; });
            trim.setAfterUse(30);
            trim.used();
            QTRY_VERIFY_WITH_TIMEOUT(lastJournalled(u"idle-trim").contains(u"stayed_mb"_s), 3000);
            const QJsonObject entry = lastJournalled(u"idle-trim");
            const qint64 before = entry.value(entry.contains(u"private_mb"_s) ? u"private_mb"_s : u"working_set_mb"_s).toInteger(-1);
            QVERIFY(before >= 40);
            QCOMPARE(entry.value(u"keep_mb"_s).toInteger(-1), qint64 {1});
            QVERIFY(entry.value(u"stayed_mb"_s).toInteger(-1) <= before - 39); // all but the megabyte kept went
            QVERIFY(!entry.contains(u"stopped"_s));
            QCOMPARE(entry.value(u"memory_load"_s).toInteger(-1), qint64 {kRoomToSpare});
            QCOMPARE(trim.status().value(u"kept_after_trim_mb"_s).toInteger(-1), entry.value(u"stayed_mb"_s).toInteger(-2));
        }
        ws::diagnostics::initialize({});
    }

    // Windows short of memory (GitHub #471, 86 % in use): what the next use
    // needs stays as well, since what goes to the standby list then is taken
    // by the other programs and read back from the disk (a search of 4.4 s);
    // the rest is given back all the same. Held back altogether (0.50.0),
    // 700 MB of settings pages and 420 MB of pictures put away stayed for as
    // long as a large program was open (GitHub #500). With room again, by
    // more than the mark, that goes too.
    void moreStaysWhileWindowsIsShortOfMemory()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ws::diagnostics::initialize(temp.path());
        {
            const DirtyMemory putAway(40); // the settings' pages, pictures: nobody's next use
            const DirtyMemory lean(1); // stays at all times
            const DirtyMemory nextUse(40); // stays only while the memory is short: the file index's names
            QVERIFY(putAway.data && lean.data && nextUse.data);
            const auto pagesOf = [](const DirtyMemory& block) {
                return ws::PageSet({{reinterpret_cast<std::uintptr_t>(block.data), block.bytes}});
            };
            const auto inMemory = [&](const DirtyMemory& block) {
                return ws::PageSet::resident().intersected(pagesOf(block)).bytes();
            };
            std::atomic<int> load {kShort};
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; }, [&](ws::IdleTrim::Keep keep) {
                return keep == ws::IdleTrim::Keep::ShortOfMemory ? pagesOf(lean).united(pagesOf(nextUse)) : pagesOf(lean);
            });
            trim.setMemoryLoad([&] { return load.load(); });
            trim.setAfterUse(20);
            trim.used();
            QTRY_VERIFY_WITH_TIMEOUT(lastJournalled(u"idle-trim").contains(u"stayed_mb"_s), 3000);
            QJsonObject entry = lastJournalled(u"idle-trim");
            QCOMPARE(entry.value(u"short_of_memory"_s).toBool(), true);
            QCOMPARE(entry.value(u"memory_load"_s).toInteger(-1), qint64 {kShort});
            QCOMPARE(entry.value(u"keep_mb"_s).toInteger(-1), qint64 {41});
            QVERIFY(trim.trimmed());
            QVERIFY(trim.lastTrim().megabytes >= 39); // what was put away went
            QCOMPARE(inMemory(nextUse), nextUse.bytes);
            QCOMPARE(inMemory(lean), lean.bytes);
            QVERIFY(inMemory(putAway) < putAway.bytes / 8);
            QCOMPARE(trim.status().value(u"short_of_memory"_s).toBool(), true);
            QCOMPARE(trim.status().value(u"memory_load"_s).toInt(-1), kShort);
            QVERIFY(trim.shortOfMemory());

            // Just under the mark is not room yet: a load at the mark does
            // not go to and fro between the two ways.
            const qint64 firstAt = trim.lastTrim().atMs;
            load = ws::IdleTrim::kShortOfMemoryLoad - 1;
            trim.freed();
            QTest::qWait(150);
            QCOMPARE(trim.lastTrim().atMs, firstAt);
            QVERIFY(trim.shortOfMemory());
            QCOMPARE(inMemory(nextUse), nextUse.bytes);

            load = ws::IdleTrim::kShortOfMemoryLoad - ws::IdleTrim::kRoomAgain - 1; // room again
            QVERIFY(!trim.shortOfMemory());
            QTest::qWait(5); // a later time than the first, to the millisecond
            trim.freed();
            QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > firstAt, 3000);
            QVERIFY(trim.lastTrim().megabytes >= 39); // what stayed for a memory that was short
            QVERIFY(inMemory(nextUse) < nextUse.bytes / 8);
            QCOMPARE(inMemory(lean), lean.bytes);
            QTRY_VERIFY_WITH_TIMEOUT(lastJournalled(u"idle-trim").value(u"memory_load"_s).toInteger(-1) == load.load(), 2000);
            entry = lastJournalled(u"idle-trim");
            QVERIFY(!entry.contains(u"short_of_memory"_s));
            QCOMPARE(entry.value(u"keep_mb"_s).toInteger(-1), qint64 {1});
            QCOMPARE(trim.status().value(u"short_of_memory"_s).toBool(), false);
        }
        // Nothing named to stay: everything goes, short of memory or not.
        {
            const DirtyMemory memory(40);
            QVERIFY(memory.data != nullptr);
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; });
            trim.setMemoryLoad([] { return kShort; });
            trim.setAfterUse(20);
            trim.used();
            QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > 0, 2000);
            QVERIFY(trim.lastTrim().megabytes >= 30);
        }
        ws::diagnostics::initialize({});
    }

    // Short of memory is a share in use and little left: 75 % of 32 GB in
    // use leaves 8 GB, and what goes to the standby list then is nobody's to
    // take. By the share alone Win顺 held some 130 MB in memory on such a PC
    // for most of the day, which to its user was a memory never given back.
    void shortOfMemoryIsLittleLeftToo()
    {
        using Memory = ws::IdleTrim::Memory;
        constexpr std::uint64_t gb = std::uint64_t {1} << 30;
        QVERIFY(!ws::IdleTrim::shortOf(Memory {75, 8 * gb}, false)); // 32 GB, 75 % in use
        QVERIFY(!ws::IdleTrim::shortOf(Memory {70, 19 * gb}, false)); // 64 GB
        QVERIFY(ws::IdleTrim::shortOf(Memory {75, 2 * gb}, false)); // 8 GB: as by the share alone
        QVERIFY(ws::IdleTrim::shortOf(Memory {77, 3 * gb + gb / 2}, false)); // 16 GB (GitHub #471's follow-up)
        QVERIFY(ws::IdleTrim::shortOf(Memory {93, 2 * gb}, false)); // 32 GB (GitHub #564)
        QVERIFY(!ws::IdleTrim::shortOf(Memory {60, 3 * gb}, false)); // 8 GB with room
        QVERIFY(!ws::IdleTrim::shortOf(Memory {-1, 0}, false)); // Windows cannot tell
        QVERIFY(ws::IdleTrim::shortOf(Memory {86, 0}, false)); // the share alone (setMemoryLoad)
        // Once short, until there is room by more than the marks.
        QVERIFY(ws::IdleTrim::shortOf(Memory {66, 3 * gb}, true));
        QVERIFY(!ws::IdleTrim::shortOf(Memory {64, 3 * gb}, true));
        QVERIFY(ws::IdleTrim::shortOf(Memory {80, 4 * gb + gb / 2}, true));
        QVERIFY(!ws::IdleTrim::shortOf(Memory {80, 5 * gb}, true));

        const ws::IdleTrim::Memory now = ws::IdleTrim::memory();
        QVERIFY(now.load >= 0 && now.load <= 100);
        QVERIFY(now.available > 0);
        QCOMPARE(ws::IdleTrim::memoryLoad() >= 0, true);

        // And so it is given back: all but what stays at all times.
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ws::diagnostics::initialize(temp.path());
        {
            const DirtyMemory putAway(40);
            const DirtyMemory lean(1);
            const DirtyMemory nextUse(40);
            QVERIFY(putAway.data && lean.data && nextUse.data);
            const auto pagesOf = [](const DirtyMemory& block) {
                return ws::PageSet({{reinterpret_cast<std::uintptr_t>(block.data), block.bytes}});
            };
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; }, [&](ws::IdleTrim::Keep keep) {
                return keep == ws::IdleTrim::Keep::ShortOfMemory ? pagesOf(lean).united(pagesOf(nextUse)) : pagesOf(lean);
            });
            trim.setMemory([] { return Memory {75, 8 * gb}; });
            trim.setAfterUse(20);
            trim.used();
            QTRY_VERIFY_WITH_TIMEOUT(lastJournalled(u"idle-trim").contains(u"stayed_mb"_s), 3000);
            const QJsonObject entry = lastJournalled(u"idle-trim");
            QVERIFY(!entry.contains(u"short_of_memory"_s));
            QCOMPARE(entry.value(u"memory_load"_s).toInteger(-1), qint64 {75});
            QCOMPARE(entry.value(u"available_mb"_s).toInteger(-1), qint64 {8 * 1024});
            QCOMPARE(entry.value(u"keep_mb"_s).toInteger(-1), qint64 {1});
            QVERIFY(ws::PageSet::resident().intersected(pagesOf(nextUse)).bytes() < nextUse.bytes / 8);
            QCOMPARE(trim.pinnedBytes(), std::size_t {0});
            QVERIFY(!trim.shortOfMemory());
            const ws::IdleTrim::Account account = trim.account();
            QVERIFY(!account.shortOfMemory);
            QCOMPARE(account.memory.load, 75);
            QCOMPARE(account.memory.available, 8 * gb);
            QVERIFY(account.last.megabytes >= 78); // what was put away, and what only a short memory keeps
            QCOMPARE(account.stayedMb, entry.value(u"stayed_mb"_s).toInteger(-2)); // what the page says stayed
            QCOMPARE(trim.status().value(u"available_mb"_s).toInteger(-1), qint64 {8 * 1024});
        }
        ws::diagnostics::initialize({});
    }

    // Back from sleep the memory is kept for the first opening, and for a
    // while only: held until Win顺 was next used, a PC woken and used for
    // other things kept everything the background read back for the day.
    void heldAfterResumeForAWhileOnly()
    {
        const DirtyMemory memory(40);
        QVERIFY(memory.data != nullptr);
        ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; });
        trim.setMemoryLoad([] { return kRoomToSpare; });
        trim.setAfterUse(20);
        trim.setHeldAfterResume(400);
        trim.used();
        trim.resumed();
        QTest::qWait(200); // several checks over: held each time
        QCOMPARE(trim.lastTrim().atMs, qint64 {0});
        QCOMPARE(trim.status().value(u"held_after_resume").toBool(), true);
        ws::IdleTrim::Account account = trim.account();
        QCOMPARE(account.held, ws::IdleTrim::Held::Resumed);
        QVERIFY(account.heldSinceMs > 0 && account.heldSeenMs >= account.heldSinceMs);
        QCOMPARE(trim.status().value(u"held").toString(), QStringLiteral("resumed"));

        QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > 0, 3000); // never used meanwhile
        QVERIFY(trim.lastTrim().megabytes >= 30);
        QCOMPARE(trim.status().value(u"held_after_resume").toBool(), false);
        account = trim.account();
        QCOMPARE(account.held, ws::IdleTrim::Held::No);
        QCOMPARE(account.heldSinceMs, qint64 {0});
        QCOMPARE(trim.status().value(u"held").toString(), QString());
    }

    // What kept the memory while nobody used Win顺 is remembered for the
    // 运行状况 page: opened to ask why, the settings are themselves a use,
    // and by then nothing holds it any more.
    void accountTellsWhatKeptTheMemory()
    {
        const DirtyMemory memory(40);
        QVERIFY(memory.data != nullptr);
        const char* busy = "reading content";
        bool up = false;
        ws::IdleTrim trim([&] { return busy; }, [&] { return up; });
        trim.setMemoryLoad([] { return kRoomToSpare; });
        QCOMPARE(trim.account().held, ws::IdleTrim::Held::No);
        QCOMPARE(trim.account().stayedMb, qint64 {-1});
        trim.setAfterUse(20);
        trim.used();
        QTRY_COMPARE_WITH_TIMEOUT(trim.account().held, ws::IdleTrim::Held::Busy, 2000);
        ws::IdleTrim::Account account = trim.account();
        QCOMPARE(account.busy, busy);
        QCOMPARE(account.last.atMs, qint64 {0});
        const qint64 since = account.heldSinceMs;
        QVERIFY(since > 0);

        // A window up without the focus is another reason, from then on.
        busy = nullptr;
        up = true;
        QTest::qWait(5); // a later time, to the millisecond
        trim.used();
        QTRY_COMPARE_WITH_TIMEOUT(trim.account().held, ws::IdleTrim::Held::WindowUp, 2000);
        QVERIFY(trim.account().heldSinceMs > since);
        QCOMPARE(trim.status().value(u"held").toString(), QStringLiteral("window up"));

        // Nothing keeps it: given back, and nothing left to tell.
        up = false;
        trim.used();
        QTRY_VERIFY_WITH_TIMEOUT(trim.lastTrim().atMs > 0, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(trim.account().stayedMb >= 0, 2000);
        account = trim.account();
        QCOMPARE(account.held, ws::IdleTrim::Held::No);
        QVERIFY(account.last.megabytes >= 30);

        // The settings' button gives everything back: what stayed is not measured there.
        trim.noteTrim(12);
        QCOMPARE(trim.account().stayedMb, qint64 {-1});
        QCOMPARE(trim.account().last.megabytes, qint64 {12});
    }

    // What stays while Windows is short of memory is held in memory as well:
    // Windows takes the pages of a program nobody touched for hours by
    // itself, and the clipboard asked for after a night read them back from
    // the disk for 6 s (GitHub #564). Held from when the memory gets short,
    // given back or not; other pages after a use; let go with room again.
    void whatStaysIsHeldWhileWindowsIsShortOfMemory()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ws::diagnostics::initialize(temp.path());
        {
            const DirtyMemory lean(1);
            const DirtyMemory nextUse(8);
            const DirtyMemory learnt(2); // joins what stays with a later use
            QVERIFY(lean.data && nextUse.data && learnt.data);
            const auto pagesOf = [](const DirtyMemory& block) {
                return ws::PageSet({{reinterpret_cast<std::uintptr_t>(block.data), block.bytes}});
            };
            const auto inMemory = [&](const DirtyMemory& block) {
                return ws::PageSet::resident().intersected(pagesOf(block)).bytes();
            };
            // As Windows does to a program left alone while memory is short.
            const auto taken = [] {
                ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
            };
            std::atomic<int> load {kRoomToSpare};
            std::atomic<bool> more {false};
            ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; }, [&](ws::IdleTrim::Keep keep) {
                ws::PageSet pages = pagesOf(lean);
                if (keep == ws::IdleTrim::Keep::ShortOfMemory)
                    pages = pages.united(pagesOf(nextUse));
                return more ? pages.united(pagesOf(learnt)) : pages;
            });
            trim.setMemoryLoad([&] { return load.load(); });
            trim.setTrimAbove(std::size_t {1} << 30); // nothing is given back here: holding does not wait for that
            trim.setAfterUse(20);

            // With room, nothing is held: Windows takes no pages then.
            trim.used();
            QTest::qWait(150);
            QCOMPARE(trim.pinnedBytes(), std::size_t {0});
            QCOMPARE(trim.status().value(u"pinned_mb"_s).toInteger(-1), qint64 {0});

            load = kShort;
            trim.freed(); // a check, as every 30 s while unused
            QTRY_COMPARE_WITH_TIMEOUT(trim.pinnedBytes(), lean.bytes + nextUse.bytes, 3000);
            QTRY_COMPARE_WITH_TIMEOUT(lastJournalled(u"idle-trim").value(u"pinned_mb"_s).toInteger(-1), qint64 {9}, 2000);
            const QJsonObject entry = lastJournalled(u"idle-trim");
            QCOMPARE(entry.value(u"gave_back"_s).toBool(true), false);
            QVERIFY(!entry.contains(u"pin_refused"_s));
            QVERIFY(!entry.contains(u"stayed_mb"_s));
            QVERIFY(!trim.trimmed()); // held, not given back
            QCOMPARE(trim.status().value(u"pinned_mb"_s).toInteger(-1), qint64 {9});
            taken();
            QCOMPARE(inMemory(nextUse), nextUse.bytes);
            QCOMPARE(inMemory(lean), lean.bytes);
            QVERIFY(inMemory(learnt) < learnt.bytes / 8);

            // Checked again with nothing used meanwhile: as it is.
            trim.freed();
            QTest::qWait(100);
            QCOMPARE(trim.pinnedBytes(), lean.bytes + nextUse.bytes);

            // A use taught other pages: held from the next check on.
            more = true;
            trim.used();
            QTRY_COMPARE_WITH_TIMEOUT(trim.pinnedBytes(), lean.bytes + nextUse.bytes + learnt.bytes, 3000);
            taken();
            QCOMPARE(inMemory(learnt), learnt.bytes);

            // Room again: let go, and Windows' to take as any other.
            load = ws::IdleTrim::kShortOfMemoryLoad - ws::IdleTrim::kRoomAgain - 1;
            trim.freed();
            QTRY_COMPARE_WITH_TIMEOUT(trim.pinnedBytes(), std::size_t {0}, 3000);
            taken();
            QVERIFY(inMemory(nextUse) < nextUse.bytes / 8);
        }
        ws::diagnostics::initialize({});
    }

    // Plugin processes idle below the launcher's threshold (16 MiB in App, 32 by
    // default; e.g. ~28 MB on 1080p screens, GitHub #546) must trim when
    // configured with a lower threshold.
    void lowerTrimAboveThresholdTrimsModestWorkingSet()
    {
        // Start from a clean, trimmed working set so our 14 MB allocation sits cleanly
        // between the plugin threshold (4 MiB) and the launcher's (16 MiB).
        {
            ws::IdleTrim baseline([]() -> const char* { return nullptr; }, [] { return false; });
            baseline.setMemoryLoad([] { return kRoomToSpare; });
            baseline.setTrimAbove(std::size_t {1} << 20);
            baseline.freed();
            QTest::qWait(80);
        }

        const DirtyMemory modest(14);
        QVERIFY(modest.data != nullptr);

        ws::IdleTrim defaultTrim([]() -> const char* { return nullptr; }, [] { return false; });
        defaultTrim.setMemoryLoad([] { return kRoomToSpare; });
        defaultTrim.setAfterUse(20);
        defaultTrim.used();
        QTest::qWait(100);
        QVERIFY2(!defaultTrim.trimmed(), "Default 32 MiB threshold should skip a ~14 MiB working set");

        ws::IdleTrim pluginTrim([]() -> const char* { return nullptr; }, [] { return false; });
        pluginTrim.setMemoryLoad([] { return kRoomToSpare; });
        pluginTrim.setTrimAbove(std::size_t {4} << 20);
        pluginTrim.setAfterUse(20);
        pluginTrim.used();
        QTRY_VERIFY_WITH_TIMEOUT(pluginTrim.lastTrim().atMs > 0, 2000);
        QVERIFY(pluginTrim.trimmed());
        QVERIFY(pluginTrim.lastTrim().megabytes >= 10);
    }

    void triggerJournalRecordsPhaseTimingsAndMemory()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ws::diagnostics::initialize(temp.path());

        ws::TriggerJournal journal;
        const std::uint64_t t0 = ::GetTickCount64();
        ws::TriggerJournal::Context ctx;
        ctx.helper = true;
        ctx.trimmed = true;
        ctx.hotMb = 42;
        ctx.idleSec = 1800;
        ctx.rawInput = "ok";

        journal.begin(ws::TriggerSource::Hotkey, t0, ctx);
        journal.decided("show", ws::TriggerWindow::Launcher);
        journal.front(ws::win::Front::Direct, 3.5);
        QTest::qWait(15);
        journal.showDone();
        QTest::qWait(15);
        journal.armed(ws::TriggerWindow::Launcher);
        QTest::qWait(15);
        journal.seen(ws::TriggerWindow::Launcher, true);

        const auto log = ws::diagnostics::current();
        QVERIFY(log != nullptr);
        const auto files = log->snapshot();
        QVERIFY(!files.empty());

        QJsonObject found;
        for (const auto& file : files) {
            for (const QByteArray& line : file.bytes.split('\n')) {
                if (line.trimmed().isEmpty())
                    continue;
                const QJsonObject obj = QJsonDocument::fromJson(line).object();
                if (obj.value(u"event"_s).toString() == u"trigger")
                    found = obj.value(u"details"_s).toObject();
            }
        }
        QVERIFY2(!found.isEmpty(), "trigger event was not written to diagnostics log");
        QCOMPARE(found.value(u"idle_s"_s).toInteger(-1), qint64 {1800});
        QCOMPARE(found.value(u"hot_mb"_s).toInteger(-1), qint64 {42});
        const qint64 memoryLoad = found.value(u"memory_load"_s).toInteger(-1); // GitHub #471
        QVERIFY(memoryLoad > 0 && memoryLoad <= 100);
        QVERIFY(found.contains(u"working_mb"_s));
        QVERIFY(found.value(u"working_mb"_s).toDouble() > 0.0);
        QVERIFY(found.contains(u"ws_delta_mb"_s));
        QVERIFY(found.contains(u"show_ms"_s));
        QVERIFY(found.contains(u"arm_ms"_s));
        QVERIFY(found.contains(u"frame_ms"_s));
        QVERIFY(found.value(u"arm_ms"_s).toInteger(-1) >= found.value(u"show_ms"_s).toInteger(0));
        QVERIFY(found.value(u"seen_ms"_s).toInteger(-1) >= found.value(u"arm_ms"_s).toInteger(0));
        QCOMPARE(found.value(u"timeout"_s).toBool(false), true);

        ws::diagnostics::initialize({});
    }
};

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    IdleTrimAndTriggerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_idletrim.moc"
