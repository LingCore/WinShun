#include "FileIndex.h"
#include "IndexService.h"
#include "SearchEngine.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>

using namespace ws;
using namespace Qt::StringLiterals;

class FolderSearchTest : public QObject {
    Q_OBJECT

private slots:
    // The dialog bar (QQ group 2026-11-28): "2.2" typed beside an Open dialog
    // in Program Files found RevokeMsgPatcher.v2.2 nowhere in sight, under
    // every file named 2.2 on the PC. Now the dialog's folder first, as
    // typing in a folder's window; the box being ours (ownBox), a favorite's
    // keyword, the favorites found and names that only sound alike stay as
    // anywhere. The folder's window itself recognizes only exact folder keywords.
    void dialogBarSearchesTheDialogsFolderFirst()
    {
        QTemporaryDir disk; // real files: the folder's own level is read from the disk
        QVERIFY(disk.isValid());
        const QDir root(disk.path());
        const QStringList folders {u"Program Files/RevokeMsgPatcher.v2.2"_s, u"Program Files/Telegram"_s, u"elsewhere/tools"_s,
            u"fav/收藏2.2"_s, u"fav/dzmd"_s};
        for (const QString& folder : folders)
            QVERIFY(root.mkpath(folder));
        const QStringList files {u"Program Files/RevokeMsgPatcher.v2.2/RevokeMsgPatcher.exe"_s,
            u"Program Files/Telegram/年度报告.txt"_s, u"elsewhere/python-2.2.txt"_s, u"elsewhere/lib2.2.dll"_s,
            u"elsewhere/tools/setup-2.2.exe"_s, u"elsewhere/年度报告-旧.txt"_s,
            u"Program Files/dzmd.txt"_s, u"elsewhere/dzmd.txt"_s};
        for (const QString& file : files) {
            QFile f(root.filePath(file));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            EntryId top = kNoEntry; // the temporary folder, as a drive's folders are indexed
            for (const QString& part : QDir::toNativeSeparators(disk.path()).split(u'\\', Qt::SkipEmptyParts))
                top = top == kNoEntry ? index->addRoot(part.toStdString()) : index->add(top, part.toUtf8().toStdString(), EntryFlag::Directory);
            QHash<QString, EntryId> ids;
            const auto add = [&](const QString& path, bool isDir) {
                const qsizetype slash = path.lastIndexOf(u'/');
                const EntryId parent = slash < 0 ? top : ids.value(path.left(slash), kNoEntry);
                ids.insert(path, index->add(parent, path.mid(slash + 1).toUtf8().toStdString(), isDir ? EntryFlag::Directory : 0));
            };
            for (const QString& folder : folders) {
                const QStringList parts = folder.split(u'/');
                for (qsizetype i = 1; i <= parts.size(); ++i) {
                    const QString path = parts.mid(0, i).join(u'/');
                    if (!ids.contains(path))
                        add(path, true);
                }
            }
            for (const QString& file : files)
                add(file, false);
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const QString programFiles = QDir::toNativeSeparators(root.filePath(u"Program Files"_s));
        const QString favorite = QDir::toNativeSeparators(root.filePath(u"fav/收藏2.2"_s));
        SearchEngine::Request base;
        base.scope = Scope::Files; // Open dialog
        base.favorites = {{Favorite::Kind::Folder, favorite, u"收藏2.2"_s, u"rmp"_s},
            {Favorite::Kind::Folder, QDir::toNativeSeparators(root.filePath(u"fav/dzmd"_s)), u"dzmd"_s, u"dzmd"_s},
            {Favorite::Kind::File, QDir::toNativeSeparators(root.filePath(u"elsewhere/dzmd.txt"_s)), u"dzmd.txt"_s, u"filekey"_s}};
        const auto search = [&](const QString& text, bool ownBox, bool only = false) {
            spy.clear();
            SearchEngine::Request request = base;
            request.text = text;
            request.currentFolder = programFiles;
            request.currentFolderOnly = only;
            request.ownBox = ownBox;
            request.kindOrder = KindOrder::FilesFirst;
            engine.submit(std::move(request));
            QStringList names; // "~" before a row found elsewhere, "*" before a favorite, "?" sounds alike
            if (!spy.wait(5000))
                return QStringList {u"(no results)"_s};
            for (const SearchResult& r : spy.at(0).at(1).value<SearchResults>())
                names.append((r.favorite ? u"*"_s : QString()) + (r.approximate ? u"?"_s : QString())
                    + (r.elsewhere ? u"~"_s : QString()) + r.name);
            return names;
        };
        // The favorite found first, then the dialog's folder (its own level
        // from the disk), then the files elsewhere; the folder's files before
        // its folders, as the Open dialog asks.
        const QStringList found = search(u"2.2"_s, true);
        QVERIFY2(found.size() == 5, qPrintable(found.join(u'|')));
        QVERIFY2(found.at(0).startsWith(u'*') && found.at(1) == u"RevokeMsgPatcher.v2.2", qPrintable(found.join(u'|')));
        QVERIFY2(std::all_of(found.cbegin() + 2, found.cend(), [](const QString& n) { return n.startsWith(u'~'); }),
            qPrintable(found.join(u'|')));
        // Only the folder: the favorite elsewhere is not there.
        QCOMPARE(search(u"2.2"_s, true, true), QStringList {u"RevokeMsgPatcher.v2.2"_s});
        // A favorite's keyword typed: that favorite on top.
        const QStringList keyed = search(u"rmp"_s, true);
        QVERIFY2(!keyed.isEmpty() && keyed.first() == u"*收藏2.2", qPrintable(keyed.join(u'|')));
        // Nothing named so, a name that sounds alike: the folder's first here too.
        const QStringList alike = search(u"年度报高"_s, true);
        QVERIFY2(alike == (QStringList {u"?年度报告.txt"_s, u"?~年度报告-旧.txt"_s}), qPrintable(alike.join(u'|')));

        // Typed in the folder's window (Explorer, Arke, ...): an exact folder
        // keyword wins, even when the folder is already a hit elsewhere (#867).
        base.scope = Scope::All;
        const QStringList typedThere = search(u"2.2"_s, false);
        QVERIFY2(!typedThere.isEmpty() && typedThere.first() == u"RevokeMsgPatcher.v2.2", qPrintable(typedThere.join(u'|')));
        QCOMPARE(search(u"RMP"_s, false).value(0), u"*收藏2.2"_s);
        QCOMPARE(search(u"dzmd"_s, false), (QStringList {u"*dzmd"_s, u"dzmd.txt"_s, u"*~dzmd.txt"_s}));
        QVERIFY(!search(u"rm"_s, false).contains(u"*收藏2.2"_s));
        QVERIFY(search(u"filekey"_s, false).isEmpty());
        QCOMPARE(search(u"dzmd"_s, false, true), QStringList {u"dzmd.txt"_s});
        base.currentFolderLevel = true;
        QCOMPARE(search(u"dzmd"_s, false, true), QStringList {u"dzmd.txt"_s});
        base.currentFolderLevel = false;
        base.regex = true;
        QVERIFY(!search(u"rmp"_s, false).contains(u"*收藏2.2"_s));
        base.regex = false;
        QCOMPARE(search(u"年度报高"_s, false), QStringList {});
        base.extensions = {u"txt"_s};
        QCOMPARE(search(u"dzmd"_s, false), (QStringList {u"dzmd.txt"_s, u"*~dzmd.txt"_s}));
    }

    // GitHub #110: typed in a folder's window, what is in that folder (at any
    // depth) comes first, then what is so named anywhere else, marked, as
    // Listary lists it; or that folder alone. One search of the index: each
    // part ranked as a list of its own, as the order asks.
    void folderTypedInListsItsOwnFirst()
    {
        constexpr FileTime T = 1'700'000'000;
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const auto add = [&](EntryId folder, const char* name, FileTime when, std::uint8_t flags = 0) {
                const EntryId id = index->add(folder, name, flags);
                index->setModified(id, when);
                return id;
            };
            const EntryId top = index->add(index->addRoot("F:"), "ws110", EntryFlag::Directory);
            const EntryId work = add(top, "work", T, EntryFlag::Directory);
            add(work, "report-a.txt", T + 100);
            add(work, "notes.md", T + 50);
            add(add(work, "sub", T, EntryFlag::Directory), "report-deep.txt", T + 300);
            add(work, "report-plan", T + 60, EntryFlag::Directory);
            const EntryId other = add(top, "other", T, EntryFlag::Directory);
            add(other, "report.txt", T + 500); // named just so: first of its part, not above the folder's
            add(other, "report-b.txt", T + 400);
            add(other, "deep-report.txt", T + 200);
            add(other, "readme.md", T + 600);
            add(top, "report-top.txt", T + 700);
            add(add(top, "worker", T, EntryFlag::Directory), "report-w.txt", T + 800); // "work" in its name: not in it
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        struct Found {
            QStringList names; // "~" before a row found elsewhere
            qint64 total = -1;
            SearchResults rows;
        };
        const auto search = [&](const QString& text, const QString& folder, bool only = false, RankBy rankBy = RankBy::Match,
                                const QStringList& history = {}, int limit = 100) {
            spy.clear();
            SearchEngine::Request request;
            request.text = text;
            request.currentFolder = folder;
            request.currentFolderOnly = only;
            request.rankBy = rankBy;
            request.history = history;
            request.limit = limit;
            engine.submit(std::move(request));
            Found found;
            if (!spy.wait(5000)) {
                found.names = {u"(no results)"_s};
                return found;
            }
            found.rows = spy.at(0).at(1).value<SearchResults>();
            found.total = spy.at(0).at(2).toLongLong();
            for (const SearchResult& r : found.rows)
                found.names.append(r.elsewhere ? u'~' + r.name : r.name);
            return found;
        };
        const auto sorted = [](QStringList names) {
            names.sort();
            return names;
        };
        // One run of the folder's rows, then one of the others.
        const auto grouped = [](const Found& f) {
            const auto split = std::ranges::find_if(f.rows, &SearchResult::elsewhere);
            return std::all_of(split, f.rows.cend(), [](const SearchResult& r) { return r.elsewhere; });
        };
        using L = QStringList;
        const QString work = u"F:\\ws110\\work"_s;
        const L inside {u"report-a.txt"_s, u"report-deep.txt"_s, u"report-plan"_s};
        const L elsewhere {u"~deep-report.txt"_s, u"~report-b.txt"_s, u"~report-top.txt"_s, u"~report-w.txt"_s, u"~report.txt"_s};

        Found first = search(u"report"_s, work);
        QVERIFY2(grouped(first), qPrintable(first.names.join(u'|')));
        QCOMPARE(sorted(first.names.mid(0, 3)), inside);
        QCOMPARE(sorted(first.names.mid(3)), elsewhere);
        QCOMPARE(first.names.at(3), u"~report.txt"_s); // named just so, first after the folder's rows
        QVERIFY(first.rows.at(3).exact);
        QCOMPARE(first.total, qint64 {8});
        // As the folder is written in the box: with its backslash, or the other slash.
        QCOMPARE(search(u"report"_s, work + u"\\"_s).names, first.names);
        QCOMPARE(search(u"report"_s, u"F:/ws110/work"_s).names, first.names);

        // Only the folder: its rows alone, and the count of them.
        const Found only = search(u"report"_s, work, true);
        QCOMPARE(sorted(only.names), inside);
        QCOMPARE(only.total, qint64 {3});
        // The same as a path typed (the box edited, "search here"): that folder alone, as ever (#49).
        QCOMPARE(sorted(search(work + u"\\ report"_s, {}).names), inside);

        // An order chosen: the folder first all the same, each part in it.
        QCOMPARE(search(u"report"_s, work, false, RankBy::Newest).names,
            (L {u"report-deep.txt"_s, u"report-a.txt"_s, u"report-plan"_s, u"~report-w.txt"_s, u"~report-top.txt"_s,
                u"~report.txt"_s, u"~report-b.txt"_s, u"~deep-report.txt"_s}));
        QCOMPARE(search(u"report"_s, work, false, RankBy::Oldest).names.mid(0, 4),
            (L {u"report-a.txt"_s, u"report-deep.txt"_s, u"report-plan"_s, u"~deep-report.txt"_s}));

        // Opened lately: first of its own part, never above the folder's rows.
        const Found recent = search(u"report"_s, work, false, RankBy::Match,
            {u"F:\\ws110\\other\\deep-report.txt"_s, u"F:\\ws110\\work\\sub\\report-deep.txt"_s});
        QVERIFY2(grouped(recent), qPrintable(recent.names.join(u'|')));
        QCOMPARE(recent.names.at(0), u"report-deep.txt"_s);
        QVERIFY(recent.rows.at(0).recent);
        QCOMPARE(recent.names.at(3), u"~deep-report.txt"_s);
        QVERIFY(recent.rows.at(3).recent);
        QCOMPARE(recent.names.at(4), u"~report.txt"_s);

        // All the words, and a kind of file, after the folder as anywhere.
        QCOMPARE(search(u"report deep"_s, work).names, (L {u"report-deep.txt"_s, u"~deep-report.txt"_s}));
        QCOMPARE(search(u"*.md"_s, work).names, (L {u"notes.md"_s, u"~readme.md"_s}));
        QCOMPARE(search(u"*.md"_s, work, true).names, L {u"notes.md"_s});

        // A page more adds to the end: the folder's rows, then the rest.
        QCOMPARE(search(u"report"_s, work, false, RankBy::Match, {}, 3).names, first.names.mid(0, 3));
        const Found page = search(u"report"_s, work, false, RankBy::Match, {}, 5);
        QCOMPARE(page.names.mid(0, 3), first.names.mid(0, 3));
        QCOMPARE(page.rows.size(), qsizetype {5});
        QVERIFY2(grouped(page) && page.rows.at(3).elsewhere, qPrintable(page.names.join(u'|')));

        // A folder the index does not have: everything is elsewhere (alone: nothing);
        // a drive: everything is in it.
        const Found missing = search(u"report"_s, u"F:\\ws110\\gone"_s);
        QCOMPARE(sorted(missing.names), sorted(L {u"~report-a.txt"_s, u"~report-deep.txt"_s, u"~report-plan"_s} + elsewhere));
        QCOMPARE(search(u"report"_s, u"F:\\ws110\\gone"_s, true).names, L {});
        const Found drive = search(u"report"_s, u"F:\\"_s);
        QCOMPARE(drive.rows.size(), qsizetype {8});
        QVERIFY(std::ranges::none_of(drive.rows, &SearchResult::elsewhere));
    }

    // GitHub #182: typed in a folder's window with only its own level asked
    // for: what lies directly in it, no subfolder's rows and nothing elsewhere,
    // from the index, in a count, and among the recent items.
    void folderTypedInThisLevelOnly()
    {
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const EntryId top = index->add(index->addRoot("F:"), "ws182", EntryFlag::Directory);
            const EntryId work = index->add(top, "work", EntryFlag::Directory);
            index->add(work, "report-a.txt", 0);
            index->add(work, "report-plan", EntryFlag::Directory);
            index->add(work, "notes.md", 0);
            index->add(index->add(work, "sub", EntryFlag::Directory), "report-deep.txt", 0);
            index->add(index->add(top, "workshop", EntryFlag::Directory), "report-shop.txt", 0); // "work" at its start: not in it
            index->add(top, "report-top.txt", 0);
            index->add(index->add(top, "other", EntryFlag::Directory), "report-b.txt", 0);
            index->add(index->addRoot("G:"), "report-g.txt", 0); // a drive's root level
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        struct Found {
            QStringList names;
            qint64 total = -1;
        };
        const auto search = [&](const QString& text, const QString& folder, bool level, const QStringList& history = {}) {
            spy.clear();
            SearchEngine::Request request;
            request.text = text;
            request.currentFolder = folder;
            request.currentFolderOnly = level;
            request.currentFolderLevel = level;
            request.history = history;
            request.limit = 100;
            engine.submit(std::move(request));
            Found found;
            if (!spy.wait(5000)) {
                found.names = {u"(no results)"_s};
                return found;
            }
            for (const SearchResult& r : spy.at(0).at(1).value<SearchResults>())
                found.names.append(r.elsewhere ? u'~' + r.name : r.name);
            found.names.sort();
            found.total = spy.at(0).at(2).toLongLong();
            return found;
        };
        using L = QStringList;
        const QString work = u"F:\\ws182\\work"_s;
        const Found level = search(u"report"_s, work, true);
        QCOMPARE(level.names, (L {u"report-a.txt"_s, u"report-plan"_s}));
        QCOMPARE(level.total, qint64 {2});
        // As the folder is written: a trailing backslash, case.
        QCOMPARE(search(u"report"_s, work + u"\\"_s, true).names, level.names);
        QCOMPARE(search(u"report"_s, u"f:\\WS182\\Work"_s, true).names, level.names);
        // Not asked for: the folder and below, then the rest, as before.
        QCOMPARE(search(u"report"_s, work, false).names, (L {u"report-a.txt"_s, u"report-deep.txt"_s, u"report-plan"_s,
                                                                  u"~report-b.txt"_s, u"~report-g.txt"_s, u"~report-shop.txt"_s,
                                                                  u"~report-top.txt"_s}));
        // Recent items: the one in a subfolder stays out, the one at this level is in.
        const L recent {u"F:\\ws182\\work\\sub\\report-deep.txt"_s, u"F:\\ws182\\work\\report-a.txt"_s,
            u"F:\\ws182\\other\\report-b.txt"_s};
        QCOMPARE(search(u"report"_s, work, true, recent).names, level.names);
        // A folder one level above, a drive's root, a folder not in the index.
        QCOMPARE(search(u"report"_s, u"F:\\ws182"_s, true).names, (L {u"report-top.txt"_s}));
        QCOMPARE(search(u"report"_s, u"G:\\"_s, true).names, (L {u"report-g.txt"_s}));
        QCOMPARE(search(u"report"_s, u"F:\\ws182\\gone"_s, true).names, L {});
    }

    // GitHub #454: typed in a folder's window, words that are a path from it
    // ("合同\20") list, from the disk, the folder they lead to, as a path
    // typed in full does (the box's Tab completes them there); not yet in
    // the index, or never (a folder not indexed), it is all the same.
    void folderTypedPathFromIt()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir disk(dir.path());
        QVERIFY(disk.mkpath(u"work/合同/2024 年"_s) && disk.mkpath(u"work/合同/归档"_s) && disk.mkpath(u"work/合同 旧"_s));
        QFile file(disk.filePath(u"work/合同/2024 说明.txt"_s));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options); // an index without the folder
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const QString work = QDir::toNativeSeparators(disk.filePath(u"work"_s));
        const auto search = [&](const QString& text, bool only = false, bool regex = false) {
            spy.clear();
            SearchEngine::Request request;
            request.text = text;
            request.currentFolder = work;
            request.currentFolderOnly = only;
            request.regex = regex;
            request.limit = 100;
            engine.submit(std::move(request));
            QStringList paths;
            if (!spy.wait(5000))
                return QStringList {u"(no results)"_s};
            for (const SearchResult& r : spy.at(0).at(1).value<SearchResults>())
                paths.append(QString(r.path).remove(0, work.size() + 1));
            return paths;
        };
        using L = QStringList;
        // The words a path from the folder: what the folder they lead to holds, folders first.
        QCOMPARE(search(u"合同\\20"_s), (L {u"合同\\2024 年"_s, u"合同\\2024 说明.txt"_s}));
        QCOMPARE(search(u"合同/20"_s), search(u"合同\\20"_s));
        QCOMPARE(search(u"合同\\20"_s, true), search(u"合同\\20"_s));
        // Nothing typed after it: all that folder holds, the folder first, as for "D:\Work\合同\".
        QCOMPARE(search(u"合同\\"_s), (L {u"合同"_s, u"合同\\2024 年"_s, u"合同\\归档"_s, u"合同\\2024 说明.txt"_s}));
        // Words alone: still the window folder's names.
        QCOMPARE(search(u"合同"_s), (L {u"合同"_s, u"合同 旧"_s}));
        // Leading nowhere, or no path at all: nothing from the disk, as before.
        QCOMPARE(search(u"没有\\20"_s), L {});
        QCOMPARE(search(u"合同\\20"_s, false, true), L {});
    }
};

QTEST_GUILESS_MAIN(FolderSearchTest)
#include "tst_foldersearch.moc"
