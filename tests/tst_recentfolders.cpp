// The folders used lately (RecentFolders): the shortcuts of Windows' Recent
// folder are listed with Win32 alone, newest first, so that no shortcut's
// target is touched while listing (a server gone: tens of seconds each); and a
// Reader of them, kept, says what is there now.
#include "RecentFolders.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <shlobj.h>
#include <shobjidl.h>
#include <windows.h>
#include <wrl/client.h>

#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;
using namespace ws::recentfolders;

namespace {

bool setWritten(const QString& path, int minutesAgo)
{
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

bool writeWithTime(const QString& path, int minutesAgo)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write("stub") != 4)
        return false;
    file.close();
    return setWritten(path, minutesAgo);
}

// A real shortcut to `target`, written `minutesAgo`.
bool makeShortcut(const QString& path, const QString& target, int minutesAgo)
{
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        || FAILED(link.As(&file)) || FAILED(link->SetPath(reinterpret_cast<const wchar_t*>(target.utf16())))
        || FAILED(file->Save(reinterpret_cast<const wchar_t*>(path.utf16()), TRUE)))
        return false;
    file.Reset();
    link.Reset();
    return setWritten(path, minutesAgo);
}

} // namespace

class TestRecentFolders : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))); }
    void cleanupTestCase() { ::CoUninitialize(); }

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

    // What a Reader keeps must not outlast what it was kept from.
    void readerSaysWhatIsThereNow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        for (const QString& name : {u"最近"_s, u"合同"_s, u"照片"_s})
            QVERIFY(root.mkdir(name));
        const QString shortcuts = QDir::toNativeSeparators(root.filePath(u"最近"_s));
        const QString contracts = QDir::toNativeSeparators(root.filePath(u"合同"_s));
        const QString photos = QDir::toNativeSeparators(root.filePath(u"照片"_s));

        Reader reader(shortcuts);
        QCOMPARE(reader.read({}, 10), QStringList());
        QVERIFY(makeShortcut(shortcuts + u"\\合同.lnk"_s, contracts, 20));
        QCOMPARE(reader.read({}, 10), QStringList {contracts});
        QVERIFY(makeShortcut(shortcuts + u"\\照片.lnk"_s, photos, 10));
        QCOMPARE(reader.read({}, 10), (QStringList {photos, contracts}));
        // Written again, for another folder.
        QVERIFY(makeShortcut(shortcuts + u"\\合同.lnk"_s, photos, 1));
        QCOMPARE(reader.read({}, 10), QStringList {photos});
        QVERIFY(makeShortcut(shortcuts + u"\\合同.lnk"_s, contracts, 0));
        QCOMPARE(reader.read({}, 10), (QStringList {contracts, photos}));

        // A folder gone is still said to be there until looked at again.
        QVERIFY(root.rmdir(u"照片"_s));
        QCOMPARE(reader.read({}, 10), (QStringList {contracts, photos}));
        reader.recheck();
        QCOMPARE(reader.read({}, 10), QStringList {contracts});

        // A file of the history counts as its folder.
        QVERIFY(root.mkdir(u"发票"_s));
        const QString invoices = QDir::toNativeSeparators(root.filePath(u"发票"_s));
        QVERIFY(writeWithTime(invoices + u"\\清单.txt"_s, 0));
        const QList<TimedPath> history {{invoices + u"\\清单.txt"_s, QDateTime::currentMSecsSinceEpoch() + 1000}};
        QCOMPARE(reader.read(history, 10), (QStringList {invoices, contracts}));
        QCOMPARE(reader.read(history, 1), QStringList {invoices});
        QCOMPARE(reader.read({}, 10), QStringList {contracts});
    }

    // Beside a dialog that opens files, the files it shows are named apart,
    // newest first (GitHub #686). The folders are listed as ever: a file
    // opened takes no folder's place, nor any of the room for folders.
    void filesADialogShowsAreNamedApart()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(u"最近"_s));
        QVERIFY(root.mkdir(u"资料"_s));
        const QString shortcuts = QDir::toNativeSeparators(root.filePath(u"最近"_s));
        const QString folder = QDir::toNativeSeparators(root.filePath(u"资料"_s));
        const QString report = folder + u"\\报告.docx"_s;
        const QString photo = folder + u"\\照片.jpg"_s;
        QVERIFY(writeWithTime(report, 30));
        QVERIFY(writeWithTime(photo, 30));
        QVERIFY(makeShortcut(shortcuts + u"\\报告.lnk"_s, report, 20));
        QVERIFY(makeShortcut(shortcuts + u"\\照片.lnk"_s, photo, 10));

        Reader reader(shortcuts);
        const Reader::ListFile pictures = [](const QString& path) { return path.endsWith(u".jpg"_s, Qt::CaseInsensitive); };
        QStringList files;
        QCOMPARE(reader.read({}, 10, pictures, &files), QStringList {folder});
        QCOMPARE(files, QStringList {photo});

        // A file opened through Win顺 counts too, newest first; each list has
        // its own room, so one folder leaves the files theirs.
        const Reader::ListFile every = [](const QString&) { return true; };
        const QList<TimedPath> history {{report, QDateTime::currentMSecsSinceEpoch() + 1000}};
        QCOMPARE(reader.read(history, 10, every, &files), QStringList {folder});
        QCOMPARE(files, (QStringList {report, photo}));
        QCOMPARE(reader.read(history, 1, every, &files), QStringList {folder});
        QCOMPARE(files, QStringList {report});

        // None asked for: none named, the folders the same.
        QCOMPARE(reader.read(history, 10), QStringList {folder});
    }

    // Launching a portable program of the user's is no visit to its folder.
    void portableProgramsAreNotVisits()
    {
        struct Use {
            qint64 last = 0;
        };
        struct History {
            QStringList paths;
            const QStringList& items() const { return paths; }
            Use use(const QString&) const { return {1}; }
        };
        struct App {
            QString id;
            bool portable = false;
        };
        const History history {{u"D:\\工具\\Tool.exe"_s, u"D:\\资料\\合同.docx"_s, u"D:\\软件\\setup.exe"_s}};
        const std::vector<App> apps {{u"D:\\工具\\tool.exe"_s, true}, {u"D:\\软件\\setup.exe"_s, false}};
        QStringList counted;
        for (const TimedPath& entry : fromHistory(history, &apps))
            counted.append(entry.path);
        QCOMPARE(counted, (QStringList {u"D:\\资料\\合同.docx"_s, u"D:\\软件\\setup.exe"_s}));
        QCOMPARE(fromHistory(history, static_cast<const std::vector<App>*>(nullptr)).size(), 3);
    }
};

QTEST_GUILESS_MAIN(TestRecentFolders)
#include "tst_recentfolders.moc"
