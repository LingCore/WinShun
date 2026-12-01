// The folders used lately (RecentFolders): the shortcuts of Windows' Recent
// folder are listed with Win32 alone, newest first, so that no shortcut's
// target is touched while listing (a server gone: tens of seconds each).
#include "RecentFolders.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

using namespace Qt::StringLiterals;
using namespace ws::recentfolders;

namespace {

bool writeWithTime(const QString& path, int minutesAgo)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write("stub") != 4)
        return false;
    file.close();
    FILETIME now {};
    ::GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER t {now.dwLowDateTime, now.dwHighDateTime};
    t.QuadPart -= static_cast<ULONGLONG>(minutesAgo) * 60ull * 10'000'000ull;
    const FILETIME written {t.LowPart, t.HighPart};
    const HANDLE handle = ::CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const bool ok = ::SetFileTime(handle, nullptr, nullptr, &written);
    ::CloseHandle(handle);
    return ok;
}

} // namespace

class TestRecentFolders : public QObject {
    Q_OBJECT

private slots:
    void shortcutsNewestFirstListsOnlyShortcuts()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeWithTime(dir.filePath(u"old.lnk"_s), 30));
        QVERIFY(writeWithTime(dir.filePath(u"new.lnk"_s), 1));
        QVERIFY(writeWithTime(dir.filePath(u"middle.LNK"_s), 10)); // the ending is not case sensitive
        QVERIFY(writeWithTime(dir.filePath(u"note.txt"_s), 0)); // not a shortcut, however new
        QVERIFY(writeWithTime(dir.filePath(u"trick.lnkx"_s), 0)); // FindFirstFile's 8.3 matching would take it
        QVERIFY(QDir(dir.path()).mkdir(u"folder.lnk"_s)); // a folder of that name is no shortcut
        const std::vector<QString> all = shortcutsNewestFirst(dir.path(), 10);
        QCOMPARE(all.size(), 3u);
        QCOMPARE(QFileInfo(all[0]).fileName(), u"new.lnk"_s);
        QCOMPARE(QFileInfo(all[1]).fileName(), u"middle.LNK"_s);
        QCOMPARE(QFileInfo(all[2]).fileName(), u"old.lnk"_s);
        QVERIFY(all[0].startsWith(QDir::toNativeSeparators(dir.path()))); // native, full paths
        QVERIFY(!all[0].contains(u'/'));
        const std::vector<QString> two = shortcutsNewestFirst(dir.path(), 2);
        QCOMPARE(two.size(), 2u);
        QCOMPARE(QFileInfo(two[1]).fileName(), u"middle.LNK"_s);
        QVERIFY(shortcutsNewestFirst(dir.path(), 0).empty());
        QVERIFY(shortcutsNewestFirst(dir.filePath(u"missing"_s), 10).empty());
    }

    void mergeRecentOrdersByTimestampAndDeduplicates()
    {
        const QList<TimedPath> windows {
            {u"C:\\WinNewest"_s, 2000},
            {u"D:\\Shared\\"_s, 1500},
            {u"C:\\WinOlder"_s, 1000},
        };
        const QList<TimedPath> ours {
            {u"E:\\JustJumped\\"_s, 3000}, // just navigated via DialogBar -> must lead
            {u"d:\\shared"_s, 2500}, // same folder as Windows with newer WinShun visit
            {u"F:\\LegacyNoTime"_s, 0}, // legacy entry without timestamp
        };

        const QStringList merged = mergeRecent(windows, ours, 10);
        QCOMPARE(merged, (QStringList {
            u"E:\\JustJumped"_s,
            u"d:\\shared"_s,
            u"C:\\WinNewest"_s,
            u"C:\\WinOlder"_s,
            u"F:\\LegacyNoTime"_s,
        }));

        // Equal timestamps prefer WinShun's own entry so a folder just visited in WinShun leads.
        const QStringList tied = mergeRecent({{u"C:\\WinTie"_s, 5000}}, {{u"D:\\OwnTie"_s, 5000}}, 5);
        QCOMPARE(tied, (QStringList {u"D:\\OwnTie"_s, u"C:\\WinTie"_s}));

        // Newer Windows entry still beats older WinShun entry for true chronological recency.
        const QStringList winNewer = mergeRecent({{u"C:\\WinJustSaved"_s, 9000}}, {{u"D:\\OwnEarlier"_s, 4000}}, 5);
        QCOMPARE(winNewer, (QStringList {u"C:\\WinJustSaved"_s, u"D:\\OwnEarlier"_s}));

        // Drive root keeps its trailing backslash and max limit is respected.
        const QStringList capped = mergeRecent({{u"C:\\"_s, 100}}, {{u"D:\\A"_s, 300}, {u"D:\\B"_s, 200}}, 2);
        QCOMPARE(capped, (QStringList {u"D:\\A"_s, u"D:\\B"_s}));
        QCOMPARE(mergeRecent({{u"C:\\"_s, 100}}, {}, 1), (QStringList {u"C:\\"_s}));
        QVERIFY(mergeRecent(windows, ours, 0).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestRecentFolders)
#include "tst_recentfolders.moc"
