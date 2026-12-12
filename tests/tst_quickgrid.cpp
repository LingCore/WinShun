#include "quickgrid/QuickGridModel.h"
#include "quickgrid/QuickGridRanking.h"
#include "quickgrid/QuickGridStore.h"

#include "PathText.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace Qt::StringLiterals;
using namespace ws;

namespace {

QuickGridCandidate makeCandidate(
    const QString& path,
    const QString& name,
    const QString& kind,
    int count,
    qint64 last,
    double weight,
    bool available = true)
{
    QuickGridItem item;
    item.key = pathtext::pathKey(path);
    item.path = path;
    item.name = name;
    item.kind = kind;
    item.count = count;
    item.last = last;
    item.weight = weight;
    item.available = available;
    return QuickGridCandidate {std::move(item)};
}

} // namespace

class QuickGridTest final : public QObject {
    Q_OBJECT

private slots:
    void storeDefaultsAndPersistence()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString jsonPath = dir.filePath(u"quickgrid.json"_s);

        {
            QuickGridStore store(jsonPath);
            QCOMPARE(store.enabled(), true);
            QCOMPARE(store.columns(), 3);
            QCOMPARE(store.rows(), 3);
            QCOMPARE(store.slotCount(), 9);
            QCOMPARE(store.displayMode(), u"always"_s);
            QCOMPARE(store.sortMode(), u"frecency"_s);
            QCOMPARE(store.minimumCount(), 2);
            QCOMPARE(store.openMode(), u"single"_s);
            QCOMPARE(store.density(), u"normal"_s);
            QCOMPARE(store.showNames(), false);
            QCOMPARE(store.includeDesktopApps(), true);
            QCOMPARE(store.includePackagedApps(), true);
            QCOMPARE(store.includeShortcuts(), true);
            QCOMPARE(store.includeFolders(), true);
            QCOMPARE(store.includeDocuments(), false);
            QCOMPARE(store.includeOtherFiles(), false);

            store.setColumns(99);
            QCOMPARE(store.columns(), QuickGridStore::kMaxDimension);
            store.setRows(0);
            QCOMPARE(store.rows(), QuickGridStore::kMinDimension);
            store.setColumns(3);
            store.setRows(5);
            QCOMPARE(store.columns(), 3);
            QCOMPARE(store.rows(), 5);
            QCOMPARE(store.slotCount(), 15);

            QVERIFY(store.pinItem(2, u"D:\\Apps\\PixPin.exe"_s, u"PixPin"_s, u"desktopApp"_s));
            QVERIFY(store.pinItem(12, u"D:\\Apps\\OutPin.exe"_s, u"OutPin"_s, u"desktopApp"_s));
            QVERIFY(store.blockItem(u"C:\\Apps\\Listary.exe"_s, u"Listary"_s, u"desktopApp"_s));
            QVERIFY(store.addExtension(u".PSD"_s));
            QVERIFY(!store.addExtension(u"psd"_s)); // duplicate
            QVERIFY(!store.addExtension(u"bad/ext"_s)); // invalid separator
            store.setSortMode(u"count"_s);
            store.setMinimumCount(3);
            store.setOpenMode(u"follow"_s);
        }

        {
            QuickGridStore loaded(jsonPath);
            loaded.load();
            QCOMPARE(loaded.columns(), 3);
            QCOMPARE(loaded.rows(), 5);
            QCOMPARE(loaded.slotCount(), 15);
            QCOMPARE(loaded.sortMode(), u"count"_s);
            QCOMPARE(loaded.minimumCount(), 3);
            QCOMPARE(loaded.openMode(), u"follow"_s);
            QVERIFY(loaded.extensions().contains(u"psd"_s));
            QCOMPARE(loaded.pins().size(), std::size_t(2));
            QCOMPARE(loaded.pins()[0].slot, 2);
            QCOMPARE(loaded.pins()[0].name, u"PixPin"_s);
            QCOMPARE(loaded.pins()[1].slot, 12);
            QCOMPARE(loaded.blocked().size(), std::size_t(1));
            QCOMPARE(loaded.blocked()[0].name, u"Listary"_s);

            // Reset preferences must preserve pins (including >9 slots) and blacklist
            loaded.resetPreferences();
            QCOMPARE(loaded.columns(), 3);
            QCOMPARE(loaded.rows(), 3);
            QCOMPARE(loaded.slotCount(), 9);
            QCOMPARE(loaded.sortMode(), u"frecency"_s);
            QCOMPARE(loaded.minimumCount(), 2);
            QCOMPARE(loaded.openMode(), u"single"_s);
            QCOMPARE(loaded.pins().size(), std::size_t(2));
            QCOMPARE(loaded.blocked().size(), std::size_t(1));
            QCOMPARE(loaded.pinnedItems()[1].toMap().value(u"outOfRange"_s).toBool(), true);

            // Out-of-range pin can be moved back into an active slot
            QVERIFY(loaded.movePin(12, 4));
            QCOMPARE(loaded.pinnedItems()[1].toMap().value(u"slot"_s).toInt(), 4);
            QCOMPARE(loaded.pinnedItems()[1].toMap().value(u"outOfRange"_s).toBool(), false);
        }
    }

    void invalidJsonAndUnknownVersionNotOverwritten()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString jsonPath = dir.filePath(u"quickgrid.json"_s);

        const QByteArray futureJson = R"({"version":99,"enabled":false})";
        {
            QFile f(jsonPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(futureJson), futureJson.size());
        }

        QuickGridStore store(jsonPath);
        store.load();
        QVERIFY(store.configReadOnly());
        QVERIFY(!store.save()); // read-only fallback keeps unknown future schema intact
        // Regular setters and pin/block operations must NOT overwrite future schema
        store.setDensity(u"compact"_s);
        QVERIFY(!store.pinItem(0, u"D:\\Apps\\X.exe"_s, u"X"_s, u"desktopApp"_s));
        QVERIFY(!store.blockItem(u"D:\\Apps\\Y.exe"_s, u"Y"_s, u"desktopApp"_s));

        QFile check(jsonPath);
        QVERIFY(check.open(QIODevice::ReadOnly));
        QCOMPARE(check.readAll(), futureJson);
        check.close();

        // Corrupt JSON must also stay untouched on edits until explicit recoverConfig()
        const QByteArray corruptJson = "{not valid json";
        {
            QFile f(jsonPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(corruptJson), corruptJson.size());
        }
        QuickGridStore corruptStore(jsonPath);
        corruptStore.load();
        QVERIFY(corruptStore.configReadOnly());
        corruptStore.setSortMode(u"count"_s);
        QVERIFY(!corruptStore.pinItem(1, u"D:\\Apps\\Z.exe"_s, u"Z"_s, u"desktopApp"_s));
        {
            QFile check2(jsonPath);
            QVERIFY(check2.open(QIODevice::ReadOnly));
            QCOMPARE(check2.readAll(), corruptJson);
        }
        QVERIFY(corruptStore.recoverConfig());
        QVERIFY(!corruptStore.configReadOnly());

        // Minimum count whitelist snapping (only 1, 2, 3, 5, 10)
        corruptStore.setMinimumCount(4);
        QCOMPARE(corruptStore.minimumCount(), 3);
        corruptStore.setMinimumCount(7);
        QCOMPARE(corruptStore.minimumCount(), 5);
        corruptStore.setMinimumCount(9);
        QCOMPARE(corruptStore.minimumCount(), 10);
    }

    void rankingModesAndMinimumCount()
    {
        QuickGridStore store(QString {});
        const std::vector<QuickGridCandidate> candidates = {
            makeCandidate(u"D:\\Apps\\A.exe"_s, u"A"_s, u"desktopApp"_s, 10, 1000, 1.5),
            makeCandidate(u"D:\\Apps\\B.exe"_s, u"B"_s, u"desktopApp"_s, 4, 5000, 3.8),
            makeCandidate(u"D:\\Apps\\C.exe"_s, u"C"_s, u"desktopApp"_s, 2, 9000, 2.0),
            makeCandidate(u"D:\\Apps\\Once.exe"_s, u"Once"_s, u"desktopApp"_s, 1, 9999, 1.0),
        };
        const auto noPin = [](const QuickGridPin&) -> std::optional<QuickGridItem> { return std::nullopt; };

        // Default: frecency (weight desc), minimumCount = 2 -> B, C, A (Once excluded)
        store.setSortMode(u"frecency"_s);
        const QuickGridSlots frec = quickgridranking::computeSlots(store, candidates, noPin, true);
        QVERIFY(frec[0].has_value() && frec[1].has_value() && frec[2].has_value() && !frec[3].has_value());
        QCOMPARE(frec[0]->name, u"B"_s);
        QCOMPARE(frec[1]->name, u"C"_s);
        QCOMPARE(frec[2]->name, u"A"_s);

        // Count mode -> A (10), B (4), C (2)
        store.setSortMode(u"count"_s);
        const QuickGridSlots byCount = quickgridranking::computeSlots(store, candidates, noPin, true);
        QCOMPARE(byCount[0]->name, u"A"_s);
        QCOMPARE(byCount[1]->name, u"B"_s);
        QCOMPARE(byCount[2]->name, u"C"_s);

        // Recent mode -> C (9000), B (5000), A (1000)
        store.setSortMode(u"recent"_s);
        const QuickGridSlots byRecent = quickgridranking::computeSlots(store, candidates, noPin, true);
        QCOMPARE(byRecent[0]->name, u"C"_s);
        QCOMPARE(byRecent[1]->name, u"B"_s);
        QCOMPARE(byRecent[2]->name, u"A"_s);
    }

    void pinsCategoriesBlacklistAndSameFilenameDistinctPaths()
    {
        QuickGridStore store(QString {});
        store.setIncludeFolders(false); // disable folders for auto-recommendation
        store.pinItem(1, u"D:\\Work"_s, u"Work"_s, u"folder"_s); // manual pin bypasses category filter

        const std::vector<QuickGridCandidate> candidates = {
            makeCandidate(u"D:\\DirA\\v2rayN.exe"_s, u"v2rayN.exe"_s, u"desktopApp"_s, 8, 2000, 6.0),
            makeCandidate(u"D:\\DirB\\v2rayN.exe"_s, u"v2rayN.exe"_s, u"desktopApp"_s, 5, 3000, 4.0),
            makeCandidate(u"D:\\Downloads"_s, u"Downloads"_s, u"folder"_s, 20, 4000, 15.0), // filtered out
            makeCandidate(u"shell:AppsFolder\\OpenAI.ChatGPT_123!App"_s, u"ChatGPT"_s, u"packagedApp"_s, 6, 3500, 5.0),
        };
        const auto resolvePin = [](const QuickGridPin& pin) -> std::optional<QuickGridItem> {
            QuickGridItem item;
            item.path = pin.path;
            item.name = pin.name;
            item.kind = pin.kind;
            item.available = true;
            return item;
        };

        const QuickGridSlots gridSlots = quickgridranking::computeSlots(store, candidates, resolvePin, true);
        // Slot 0: DirA\v2rayN.exe (weight 6.0)
        // Slot 1: pinned D:\Work (preserved despite includeFolders == false)
        // Slot 2: ChatGPT (weight 5.0)
        // Slot 3: DirB\v2rayN.exe (weight 4.0 — distinct pathKey from DirA\v2rayN.exe!)
        // Slot 4: empty (D:\Downloads filtered out)
        QCOMPARE(gridSlots[0]->path, u"D:\\DirA\\v2rayN.exe"_s);
        QCOMPARE(gridSlots[1]->path, u"D:\\Work"_s);
        QCOMPARE(gridSlots[1]->pinned, true);
        QCOMPARE(gridSlots[2]->name, u"ChatGPT"_s);
        QCOMPARE(gridSlots[3]->path, u"D:\\DirB\\v2rayN.exe"_s);
        QVERIFY(!gridSlots[4].has_value());

        // Blacklist overrides pin
        store.blockItem(u"D:\\Work"_s, u"Work"_s, u"folder"_s);
        QVERIFY(store.pins().empty());
        const QuickGridSlots afterBlock = quickgridranking::computeSlots(store, candidates, resolvePin, true);
        QCOMPARE(afterBlock[0]->path, u"D:\\DirA\\v2rayN.exe"_s);
        QCOMPARE(afterBlock[1]->name, u"ChatGPT"_s);
        QCOMPARE(afterBlock[2]->path, u"D:\\DirB\\v2rayN.exe"_s);
        QVERIFY(!afterBlock[3].has_value());

        // History disabled -> only pins remain
        store.pinItem(4, u"D:\\DirA\\v2rayN.exe"_s, u"v2rayN"_s, u"desktopApp"_s);
        const QuickGridSlots noHist = quickgridranking::computeSlots(store, candidates, resolvePin, false);
        QVERIFY(!noHist[0].has_value());
        QVERIFY(noHist[4].has_value());
        QCOMPARE(noHist[4]->pinned, true);
    }

    void classifyKindsAndMovePinSwap()
    {
        const QStringList exts = QuickGridStore::defaultExtensions();
        QCOMPARE(quickgridranking::classifyKind(u"shell:AppsFolder\\OpenAI.ChatGPT!App"_s, AppKind::Store, false, exts),
            u"packagedApp"_s);
        QCOMPARE(quickgridranking::classifyKind(u"D:\\Program Files\\PixPin\\PixPin.exe"_s, AppKind::None, false, exts),
            u"desktopApp"_s);
        QCOMPARE(quickgridranking::classifyKind(u"C:\\Users\\Me\\Desktop\\App.lnk"_s, AppKind::None, false, exts),
            u"shortcut"_s);
        QCOMPARE(quickgridranking::classifyKind(u"D:\\Projects"_s, AppKind::None, true, exts),
            u"folder"_s);
        QCOMPARE(quickgridranking::classifyKind(u"D:\\Docs\\spec.PDF"_s, AppKind::None, false, exts),
            u"document"_s);
        QCOMPARE(quickgridranking::classifyKind(u"D:\\Media\\clip.mp4"_s, AppKind::None, false, exts),
            u"otherFile"_s);
        QCOMPARE(quickgridranking::classifyKind(u"ms-settings:display"_s, AppKind::None, false, exts),
            QString {});

        QuickGridStore store(QString {});
        store.pinItem(0, u"D:\\A.exe"_s, u"A"_s, u"desktopApp"_s);
        store.pinItem(3, u"D:\\B.exe"_s, u"B"_s, u"desktopApp"_s);
        QVERIFY(store.movePin(3, 0)); // swap slot 3 and slot 0
        QCOMPARE(store.pins()[0].slot, 0);
        QCOMPARE(store.pins()[0].name, u"B"_s);
        QCOMPARE(store.pins()[1].slot, 3);
        QCOMPARE(store.pins()[1].name, u"A"_s);
    }

    void outOfRangePinsExcludedFromAutoPoolAndRestoredOnGrow()
    {
        QuickGridStore store(QString {});
        store.setColumns(3);
        store.setRows(5);
        QVERIFY(store.pinItem(12, u"D:\\Apps\\PinnedFar.exe"_s, u"PinnedFar"_s, u"desktopApp"_s));

        const std::vector<QuickGridCandidate> candidates = {
            makeCandidate(u"D:\\Apps\\PinnedFar.exe"_s, u"PinnedFar"_s, u"desktopApp"_s, 20, 9000, 10.0),
            makeCandidate(u"D:\\Apps\\Auto1.exe"_s, u"Auto1"_s, u"desktopApp"_s, 5, 5000, 3.0),
        };
        const auto resolvePin = [](const QuickGridPin& pin) -> std::optional<QuickGridItem> {
            QuickGridItem item;
            item.path = pin.path;
            item.name = pin.name;
            item.kind = pin.kind;
            item.available = true;
            return item;
        };

        // Shrink to 3x3: slot 12 is out of range, must NOT reappear as an auto item
        store.setRows(3);
        const QuickGridSlots shrunk = quickgridranking::computeSlots(store, candidates, resolvePin, true);
        QCOMPARE(shrunk.size(), std::size_t(9));
        QCOMPARE(shrunk[0]->name, u"Auto1"_s);
        QVERIFY(!shrunk[1].has_value());

        // Grow back to 3x5: pin returns at slot 12
        store.setRows(5);
        const QuickGridSlots grown = quickgridranking::computeSlots(store, candidates, resolvePin, true);
        QCOMPARE(grown.size(), std::size_t(15));
        QCOMPARE(grown[0]->name, u"Auto1"_s);
        QVERIFY(grown[12].has_value());
        QCOMPARE(grown[12]->name, u"PinnedFar"_s);
        QCOMPARE(grown[12]->pinned, true);
    }

    void modelIncrementalUpdates()
    {
        QuickGridModel model;
        QCOMPARE(model.columns(), 3);
        QCOMPARE(model.rows(), 3);
        QCOMPARE(model.rowCount(), 9);
        QCOMPARE(model.filledCount(), 0);

        QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy shapeSpy(&model, &QuickGridModel::gridShapeChanged);

        QuickGridSlots gridSlots(9);
        QuickGridItem a;
        a.slot = 0;
        a.key = u"d:\\a.exe"_s;
        a.path = u"D:\\A.exe"_s;
        a.name = u"A"_s;
        gridSlots[0] = a;
        model.setSlots(3, 3, gridSlots);
        QCOMPARE(model.filledCount(), 1);
        QCOMPARE(spy.count(), 1);

        // Identical update emits zero signals
        spy.clear();
        model.setSlots(3, 3, gridSlots);
        QCOMPARE(spy.count(), 0);

        // Grow 3x3 -> 2x6 (12 slots) emits rowsInserted & gridShapeChanged
        QuickGridSlots slots12(12);
        slots12[0] = a;
        model.setSlots(2, 6, slots12);
        QCOMPARE(model.columns(), 2);
        QCOMPARE(model.rows(), 6);
        QCOMPARE(model.rowCount(), 12);
        QCOMPARE(insertSpy.count(), 1);
        QCOMPARE(shapeSpy.count(), 1);

        // Reshape 2x6 -> 6x2 (same 12 slots) emits gridShapeChanged with zero row insert/remove
        model.setSlots(6, 2, slots12);
        QCOMPARE(model.columns(), 6);
        QCOMPARE(model.rows(), 2);
        QCOMPARE(model.rowCount(), 12);
        QCOMPARE(insertSpy.count(), 1);
        QCOMPARE(removeSpy.count(), 0);
        QCOMPARE(shapeSpy.count(), 2);

        // Shrink 6x2 -> 2x2 emits rowsRemoved & gridShapeChanged
        QuickGridSlots slots4(4);
        slots4[0] = a;
        model.setSlots(2, 2, slots4);
        QCOMPARE(model.columns(), 2);
        QCOMPARE(model.rows(), 2);
        QCOMPARE(model.rowCount(), 4);
        QCOMPARE(removeSpy.count(), 1);
        QCOMPARE(shapeSpy.count(), 3);
    }
};

QTEST_MAIN(QuickGridTest)
#include "tst_quickgrid.moc"
