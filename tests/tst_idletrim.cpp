#include "DiagnosticLog.h"
#include "platform/HotPages.h"
#include "platform/IdleTrim.h"
#include "platform/MemoryReport.h"
#include "platform/ProcessUsage.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

#include <atomic>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace {

constexpr ws::IdleTrim::Memory kShortMemory {86, std::uint64_t {2} << 30};
constexpr ws::IdleTrim::Memory kRoomMemory {45, std::uint64_t {8} << 30};

struct DirtyBlock {
    explicit DirtyBlock(std::size_t megabytes)
        : bytes(megabytes << 20)
        , data(static_cast<char*>(::VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)))
    {
        touch();
    }
    ~DirtyBlock()
    {
        if (data)
            ::VirtualFree(data, 0, MEM_RELEASE);
    }
    DirtyBlock(const DirtyBlock&) = delete;
    DirtyBlock& operator=(const DirtyBlock&) = delete;

    void touch()
    {
        for (std::size_t at = 0; at < bytes; at += ws::PageSet::kPage)
            data[at] = static_cast<char>(at >> 12);
    }

    std::vector<std::pair<const void*, std::size_t>> blocks() const { return {{data, bytes}}; }
    ws::PageSet pages() const { return ws::PageSet::within(blocks()); }
    std::uint64_t resident() const { return ws::memory::residentBytes(blocks()); }

    const std::size_t bytes;
    char* const data;
};

QList<QJsonObject> readEvents()
{
    QList<QJsonObject> out;
    const auto log = ws::diagnostics::current();
    if (!log)
        return out;
    for (const auto& file : log->snapshot()) {
        for (const QByteArray& raw : file.bytes.split('\n')) {
            const QByteArray line = raw.trimmed();
            if (line.isEmpty())
                continue;
            const QJsonDocument doc = QJsonDocument::fromJson(line);
            if (doc.isObject())
                out.append(doc.object());
        }
    }
    return out;
}

} // namespace

class IdleTrimTest : public QObject {
    Q_OBJECT

private slots:
    void manualGiveBackReleasesPinnedPagesAndPausesRepinUntilUsed()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ws::diagnostics::initialize(temp.path());
        const auto resetLog = qScopeGuard([] { ws::diagnostics::initialize({}); });

        DirtyBlock kept(40);
        QVERIFY(kept.data != nullptr);
        QVERIFY2(kept.resident() >= (std::uint64_t {36} << 20), "allocated pages should start resident");

        ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; },
            [&kept](ws::IdleTrim::Keep keep) {
                return keep == ws::IdleTrim::Keep::ShortOfMemory ? kept.pages() : ws::PageSet();
            });
        trim.setAfterUse(30);
        trim.setTrimAbove(std::size_t {4} << 20);
        trim.setMemory([] { return kShortMemory; });
        trim.used();

        // Short of memory: automatic idle trim locks the kept block via VirtualLock.
        QTRY_VERIFY_WITH_TIMEOUT(trim.pinnedBytes() >= (std::size_t {36} << 20), 5000);
        QVERIFY(kept.resident() >= (std::uint64_t {36} << 20));
        QCOMPARE(trim.account().pinPaused, false);

        // Clicking "现在就归还" must unlock VirtualLock'd pages before SetProcessWorkingSetSizeEx.
        bool done = false;
        trim.giveBackNow(&ws::memory::trimAll, [&done] { done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);

        QCOMPARE(trim.pinnedBytes(), std::size_t {0});
        QVERIFY2(kept.resident() < (std::uint64_t {8} << 20),
            qPrintable(u"kept pages stayed resident after manual give-back: %1 MB"_s.arg(kept.resident() >> 20)));
        const ws::IdleTrim::Account afterManual = trim.account();
        QVERIFY(afterManual.last.atMs > 0);
        QVERIFY(afterManual.stayedMb >= 0);
        QCOMPARE(afterManual.pinPaused, true);
        QCOMPARE(trim.status().value(u"pin_paused"_s).toBool(), true);

        // Closing settings or unloading settings pages (freed()) while memory is still short
        // must NOT immediately prefetch and re-pin the released pages.
        trim.freed();
        trim.poke();
        QTest::qWait(150);
        QCOMPARE(trim.pinnedBytes(), std::size_t {0});
        QVERIFY2(kept.resident() < (std::uint64_t {8} << 20),
            qPrintable(u"kept pages were re-pinned before the app was used again: %1 MB"_s.arg(kept.resident() >> 20)));

        // Diagnostic log must record the manual trim and how many MB were unpinned.
        QVERIFY(ws::diagnostics::flush());
        const QList<QJsonObject> events = readEvents();
        const auto manualIt = std::ranges::find_if(events, [](const QJsonObject& e) {
            return e.value(u"event"_s).toString() == u"idle-trim"_s
                && e.value(u"details"_s).toObject().value(u"manual"_s).toBool();
        });
        QVERIFY2(manualIt != events.end(), "expected manual idle-trim event in diagnostics");
        const QJsonObject details = manualIt->value(u"details"_s).toObject();
        QVERIFY(details.value(u"unpinned_mb"_s).toInteger() >= 36);
        QVERIFY(details.contains(u"stayed_mb"_s));

        // Once the user actually uses WinShun again, normal short-of-memory protection resumes.
        kept.touch();
        trim.used();
        QCOMPARE(trim.account().pinPaused, false);
        QTRY_VERIFY_WITH_TIMEOUT(trim.pinnedBytes() >= (std::size_t {36} << 20), 5000);
        QVERIFY(kept.resident() >= (std::uint64_t {36} << 20));
    }

    void manualGiveBackWithoutCustomCallbackEmptiesSelfAndUnpins()
    {
        DirtyBlock kept(40);
        QVERIFY(kept.data != nullptr);

        ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; },
            [&kept](ws::IdleTrim::Keep keep) {
                return keep == ws::IdleTrim::Keep::ShortOfMemory ? kept.pages() : ws::PageSet();
            });
        trim.setAfterUse(30);
        trim.setTrimAbove(std::size_t {4} << 20);
        trim.setMemory([] { return kShortMemory; });
        trim.used();

        QTRY_VERIFY_WITH_TIMEOUT(trim.pinnedBytes() >= (std::size_t {36} << 20), 5000);

        // Plugin path (e.g. CaptureApp): no custom trimAll callback.
        bool done = false;
        trim.giveBackNow({}, [&done] { done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);

        QCOMPARE(trim.pinnedBytes(), std::size_t {0});
        QVERIFY2(kept.resident() < (std::uint64_t {8} << 20),
            qPrintable(u"plugin self-trim left pinned pages resident: %1 MB"_s.arg(kept.resident() >> 20)));
    }

    void roomAgainUnlocksAndEvictsPinnedPages()
    {
        DirtyBlock kept(40);
        QVERIFY(kept.data != nullptr);

        std::atomic<bool> shortMem {true};
        ws::IdleTrim trim([]() -> const char* { return nullptr; }, [] { return false; },
            [&kept](ws::IdleTrim::Keep keep) {
                return keep == ws::IdleTrim::Keep::ShortOfMemory ? kept.pages() : ws::PageSet();
            });
        trim.setAfterUse(30);
        trim.setTrimAbove(std::size_t {4} << 20);
        trim.setMemory([&shortMem] { return shortMem.load() ? kShortMemory : kRoomMemory; });
        trim.used();

        QTRY_VERIFY_WITH_TIMEOUT(trim.pinnedBytes() >= (std::size_t {36} << 20), 5000);

        shortMem.store(false);
        trim.poke();
        QTRY_COMPARE_WITH_TIMEOUT(trim.pinnedBytes(), std::size_t {0}, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(kept.resident() < (std::uint64_t {8} << 20), 5000);
    }
};

QTEST_MAIN(IdleTrimTest)
#include "tst_idletrim.moc"
