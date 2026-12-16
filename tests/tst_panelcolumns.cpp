#include "PanelColumns.h"
#include "ResultColumns.h"
#include "FolderSize.h"
#include "platform/IniStore.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace ws;
using namespace Qt::StringLiterals;

class TestPanelColumns : public QObject {
    Q_OBJECT
private slots:
    void indexedFolderTotals()
    {
        FileIndex index;
        const auto lock = index.writeLock();
        const auto root = index.addRoot("C:");
        const auto folder = index.add(root, "docs", EntryFlag::Directory);
        const auto nested = index.add(folder, "nested", EntryFlag::Directory);
        const auto first = index.add(folder, "one.txt", 0);
        const auto second = index.add(nested, "two.txt", EntryFlag::Offline);
        index.setSize(first, packSize(1024));
        index.setSize(second, packSize(2048));
        QCOMPARE(indexedFolderSize(index, folder).value(), std::uint64_t(3072));
        QVERIFY(!indexedFolderSize(index, first));
        QVERIFY(!indexedFolderSize(index, kNoEntry));
        QVERIFY(!indexedFolderSize(index, folder, [] { return true; }));
        // A file with no size (written since, still open) is left out, not the whole folder (GitHub #364)...
        const auto unknown = index.add(nested, "unknown.txt", 0);
        QCOMPARE(indexedFolderSize(index, folder).value(), std::uint64_t(3072));
        // ... unless nothing in it has one.
        const auto alone = index.add(root, "alone", EntryFlag::Directory);
        index.add(alone, "new.log", 0);
        QVERIFY(!indexedFolderSize(index, alone));
        index.remove(unknown);
        index.remove(nested);
        QCOMPARE(indexedFolderSize(index, folder).value(), std::uint64_t(1024));
        index.remove(first);
        QCOMPARE(indexedFolderSize(index, folder).value(), std::uint64_t(0));
    }

    void persistenceAndRepair()
    {
        QTemporaryDir profile;
        const QString file = profile.filePath(u"WinShun.ini"_s);
        QSettings(file, QSettings::IniFormat).setValue(u"Other/Keep"_s, 42);
        PanelColumns columns;
        columns.load(file);
        QCOMPARE(columns.visibleColumns().size(), 4);
        columns.toggle(u"name"_s);
        QCOMPARE(columns.visibleColumns().size(), 4);
        columns.toggle(u"created"_s);
        columns.move(4, 1);
        columns.resize(u"created"_s, 210);
        PanelColumns loaded;
        loaded.load(file);
        QCOMPARE(loaded.visibleColumns(), columns.visibleColumns());
        QCOMPARE(loaded.visibleColumns()[1].toMap().value(u"id"_s).toString(), u"created"_s);
        QCOMPARE(loaded.visibleColumns()[1].toMap().value(u"width"_s).toInt(), 210);
        QSettings(file, QSettings::IniFormat).setValue(u"Panel/Columns"_s, u"bogus:1,size:-4,size:500,created:99999"_s);
        PanelColumns repaired;
        repaired.load(file);
        const auto visible = repaired.visibleColumns();
        QCOMPARE(visible.size(), 3);
        QCOMPARE(visible[0].toMap().value(u"id"_s).toString(), u"name"_s);
        QCOMPARE(visible[1].toMap().value(u"width"_s).toInt(), 72);
        QCOMPARE(visible[2].toMap().value(u"width"_s).toInt(), 2000);
        repaired.reset();
        QCOMPARE(repaired.visibleColumns().size(), 4);
        QVERIFY(ini::flush(std::chrono::seconds(10))); // written on ini::write()'s thread
        QCOMPARE(QSettings(file, QSettings::IniFormat).value(u"Other/Keep"_s).toInt(), 42);
    }

    static QStringList ids(const QVariantList& columns)
    {
        QStringList out;
        for (const QVariant& column : columns)
            out << column.toMap().value(u"id"_s).toString();
        return out;
    }

    // 匹配内容 (the line a content search found, with its place) is the 内容 list's alone: listed, drawn
    // and moved among the columns that list has, never in another's.
    void matchColumnIsContentOnly()
    {
        PanelColumns columns;
        columns.reset();
        QCOMPARE(ids(columns.visibleColumns()), (QStringList {u"name"_s, u"path"_s, u"size"_s, u"modified"_s}));
        for (const QVariant& column : columns.availableColumns())
            QVERIFY(column.toMap().value(u"id"_s).toString() != u"match");
        columns.setContentScope(true);
        QCOMPARE(ids(columns.visibleColumns()), (QStringList {u"name"_s, u"path"_s, u"match"_s, u"size"_s, u"modified"_s}));
        QCOMPARE(columns.visibleColumns()[2].toMap().value(u"sort"_s).toInt(), 0); // no order of its own
        QStringList listed;
        for (const QVariant& column : columns.availableColumns())
            listed << column.toMap().value(u"id"_s).toString();
        QVERIFY(listed.contains(u"match"_s));
        // Indices count what the list shows: "size" to the front of "path", 匹配内容 behind them.
        columns.move(3, 1);
        QCOMPARE(ids(columns.visibleColumns()), (QStringList {u"name"_s, u"size"_s, u"path"_s, u"match"_s, u"modified"_s}));
        // Out of 内容 the same order, 匹配内容 not there; a move there leaves its place alone.
        columns.setContentScope(false);
        QCOMPARE(ids(columns.visibleColumns()), (QStringList {u"name"_s, u"size"_s, u"path"_s, u"modified"_s}));
        columns.move(2, 1);
        columns.setContentScope(true);
        QCOMPARE(ids(columns.visibleColumns()), (QStringList {u"name"_s, u"path"_s, u"size"_s, u"match"_s, u"modified"_s}));
    }

    // Lists saved before 匹配内容 get it once, after the path; one saved without it since (the user took it off) stays.
    void matchColumnForOldLists()
    {
        QTemporaryDir profile;
        const QString file = profile.filePath(u"WinShun.ini"_s);
        QSettings(file, QSettings::IniFormat).setValue(u"Panel/Columns"_s, u"name:300,path:250,size:96,modified:168"_s);
        PanelColumns old;
        old.load(file);
        old.setContentScope(true);
        QCOMPARE(ids(old.visibleColumns()), (QStringList {u"name"_s, u"path"_s, u"match"_s, u"size"_s, u"modified"_s}));
        QCOMPARE(old.visibleColumns()[0].toMap().value(u"width"_s).toInt(), 300); // the rest as it was
        QCOMPARE(old.visibleColumns()[1].toMap().value(u"width"_s).toInt(), 250);
        old.toggle(u"match"_s); // taken off
        QVERIFY(ini::flush(std::chrono::seconds(10)));
        PanelColumns later;
        later.load(file);
        later.setContentScope(true);
        QCOMPARE(ids(later.visibleColumns()), (QStringList {u"name"_s, u"path"_s, u"size"_s, u"modified"_s}));
        later.toggle(u"match"_s); // put back
        QVERIFY(ids(later.visibleColumns()).contains(u"match"_s));
        QVERIFY(ini::flush(std::chrono::seconds(10))); // before the folder goes
    }

    // A separator let go where it was, or double-clicked on a column already fitted, writes and tells nothing.
    void sameWidthIsNotAChange()
    {
        PanelColumns columns;
        columns.reset();
        QSignalSpy changed(&columns, &PanelColumns::changed);
        columns.resize(u"path"_s, 288);
        QCOMPARE(changed.count(), 0);
        columns.resize(u"path"_s, 300);
        QCOMPARE(changed.count(), 1);
        columns.resize(u"path"_s, 1);
        QCOMPARE(columns.visibleColumns()[1].toMap().value(u"width"_s).toInt(), 120); // the column's least
        QCOMPARE(changed.count(), 2);
        columns.resize(u"path"_s, 5);
        QCOMPARE(changed.count(), 2);
    }

    void metadataSort()
    {
        SearchResult unknown {.name = u"unknown"_s};
        SearchResult older {.name = u"older.txt"_s,
            .path = u"C:\\Work\\older.txt"_s,
            .modified = 1700000000,
            .created = 1600000000,
            .size = 0};
        SearchResult newer {.name = u"newer.pdf"_s,
            .path = u"C:\\Docs\\newer.pdf"_s,
            .modified = 1800000000,
            .created = 1750000000,
            .size = 100};
        for (const auto key : {SortKey::Size, SortKey::Modified, SortKey::Created}) {
            for (const bool down : {false, true}) {
                QVERIFY(resultColumnLess(older, unknown, {key, down}));
                QVERIFY(!resultColumnLess(unknown, older, {key, down}));
                QCOMPARE(resultColumnLess(older, newer, {key, down}), !down);
                QVERIFY(!resultColumnLess(older, older, {key, down}));
            }
        }
        QCOMPARE(resultFolderName(older), u"Work"_s);
        QCOMPARE(resultType(newer), u"PDF"_s);
        QVERIFY(resultColumnLess(newer, older, {SortKey::Folder, false}));
    }
};

QTEST_GUILESS_MAIN(TestPanelColumns)
#include "tst_panelcolumns.moc"
