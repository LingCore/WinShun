#include "DialogMemory.h"
#include "platform/JumpTargets.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace ws;

class DialogMemoryTest : public QObject {
    Q_OBJECT
private slots:
    void remembersNormalizesAndPersists()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"dialog-folders.json"_s);

        DialogMemory memory(file);
        QVERIFY(memory.remember(u"C:\\Windows\\Notepad.EXE"_s, u"D:/Work/Reports///"_s, 1000));
        QCOMPARE(memory.folderFor(u"notepad.exe"_s), u"D:\\Work\\Reports"_s);
        QCOMPARE(memory.folderFor(u"NOTEPAD.EXE"_s), u"D:\\Work\\Reports"_s);

        // Drive roots keep their trailing backslash; relative/non-paths are ignored.
        QVERIFY(memory.remember(u"code.exe"_s, u"E:"_s, 2000));
        QCOMPARE(memory.folderFor(u"code.exe"_s), u"E:\\"_s);
        QVERIFY(!memory.remember(u"code.exe"_s, u"relative\\path"_s, 2001));
        QVERIFY(!memory.remember(u""_s, u"D:\\Work"_s, 2002));
        // Remembering the same folder (different case/slash) is a no-op write.
        QVERIFY(!memory.remember(u"notepad.exe"_s, u"d:\\work\\reports\\"_s, 2500));

        // Reload from disk in a fresh instance.
        DialogMemory reloaded(file);
        reloaded.load();
        QCOMPARE(reloaded.count(), 2);
        QCOMPARE(reloaded.folderFor(u"notepad.exe"_s), u"D:\\Work\\Reports"_s);
        QCOMPARE(reloaded.folderFor(u"code.exe"_s), u"E:\\"_s);
    }

    void trimsOldestBeyondMaxEntriesAndHandlesCorruptFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"dialog-folders.json"_s);

        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{corrupt json");
        }
        DialogMemory memory(file);
        memory.load();
        QCOMPARE(memory.count(), 0);

        for (int i = 0; i < DialogMemory::kMaxEntries + 15; ++i)
            QVERIFY(memory.remember(u"app%1.exe"_s.arg(i), u"C:\\Dir%1"_s.arg(i), 1000 + i));
        QCOMPARE(memory.count(), DialogMemory::kMaxEntries);
        QCOMPARE(memory.folderFor(u"app0.exe"_s), QString());
        QCOMPARE(memory.folderFor(u"app14.exe"_s), QString());
        QCOMPARE(memory.folderFor(u"app15.exe"_s), u"C:\\Dir15"_s);
        QCOMPARE(memory.folderFor(u"app%1.exe"_s.arg(DialogMemory::kMaxEntries + 14)),
            u"C:\\Dir%1"_s.arg(DialogMemory::kMaxEntries + 14));
    }

    void openPolicyRespectsOwnBoxAndFirstOpen()
    {
        QVERIFY(jumptargets::remembersOnOpen(true, true, false));
        QVERIFY(!jumptargets::remembersOnOpen(false, true, false));
        QVERIFY(!jumptargets::remembersOnOpen(true, false, false));
        QVERIFY(!jumptargets::remembersOnOpen(true, true, true));
    }
};

QTEST_GUILESS_MAIN(DialogMemoryTest)
#include "tst_dialogmemory.moc"
