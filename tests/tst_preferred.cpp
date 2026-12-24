#include "AppCatalog.h"
#include "FileIndex.h"
#include "History.h"
#include "IndexService.h"
#include "NameSearch.h"
#include "PathText.h"
#include "Query.h"
#include "SearchEngine.h"

#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ws;
using namespace Qt::StringLiterals;

// What goes first among names that match about as well: the file types and the
// folders chosen in 设置 › 结果列表 (Settings::preferredTypes, preferredFolders).
class PreferredTest : public QObject {
    Q_OBJECT

private slots:
    // 优先显示的文件类型 (PreferredTypes): any case, without the dot; a
    // name's extension as the index has it (after its last dot).
    void preferredTypesTable()
    {
        const PreferredTypes none;
        QVERIFY(none.empty());
        QVERIFY(!none.has("exe"));
        QVERIFY(!none.hasName("curl.exe"));

        const PreferredTypes types({"exe", "PS1", "", "averyveryverylongone", "exe"});
        QVERIFY(!types.empty());
        QVERIFY(types.has("exe"));
        QVERIFY(types.has("EXE"));
        QVERIFY(types.has("ps1"));
        QVERIFY(!types.has("ex"));
        QVERIFY(!types.has("exe2"));
        QVERIFY(!types.has(""));
        QVERIFY(!types.has("averyveryverylongone")); // longer than any extension kept
        QVERIFY(types.hasName("curl.EXE"));
        QVERIFY(types.hasName("node-v22.tar.exe"));
        QVERIFY(!types.hasName("curl.exe.bak"));
        QVERIFY(!types.hasName("exe"));
        QVERIFY(!types.hasName("curl."));

        // At most 32 kept.
        std::vector<std::string> many;
        for (int i = 0; i < 40; ++i)
            many.push_back("x" + std::to_string(i));
        const PreferredTypes full(many);
        QVERIFY(full.has("x31"));
        QVERIFY(!full.has("x32"));
    }

    // The scores the types listed first get (forum #104, #116), in the
    // search over the index: comparable matches go their way, much better
    // ones stay ahead, and a program named just what was typed loses nothing
    // for being in a program folder. Only by match.
    void nameSearchPreferredTypes()
    {
        FileIndex index;
        const EntryId f = index.addRoot("F:");
        const EntryId test = index.add(f, "wsexetest", EntryFlag::Directory);
        const EntryId folder = index.add(test, "curl", EntryFlag::Directory);
        const EntryId header = index.add(test, "curl.h", 0);
        const EntryId exe = index.add(test, "curl.exe", 0);
        index.add(test, "curl-config", 0);
        index.add(test, "libcurl.dll", 0);
        const EntryId notes = index.add(test, "curl tools.txt", 0); // at the start, as:
        const EntryId updater = index.add(test, "curl-updater.exe", 0);
        const EntryId c = index.addRoot("C:");
        const auto aside = static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::LowPriority);
        const EntryId windows = index.add(c, "Windows", aside);
        const EntryId system32 = index.add(windows, "System32", aside);
        const EntryId systemCurl = index.add(system32, "curl.exe", EntryFlag::LowPriority);
        const EntryId helper = index.add(system32, "curl-helper.exe", EntryFlag::LowPriority);
        WorkerPool pool(4);
        const NameMatcher matcher(ws::parseQuery(u"curl"_s));
        const PreferredTypes programs({"exe", "bat", "cmd", "ps1", "msi"});

        const auto scores = [&](const NameSearchOptions& options) {
            std::unordered_map<EntryId, int> out;
            for (const NameHit& hit : searchNames(index, matcher, options, pool, {}).hits)
                out[hit.id] = hit.score;
            return out;
        };
        auto plain = scores({.limit = 20, .kindsApart = true});
        QCOMPARE(plain.size(), std::size_t {9});
        // As before: the folder, the header, then the program.
        QVERIFY(plain[folder] > plain[header]);
        QVERIFY(plain[header] > plain[exe]);
        QVERIFY(plain[notes] > plain[updater]);
        QVERIFY(plain[header] > plain[systemCurl]);

        auto preferred = scores({.limit = 20, .kindsApart = true, .preferred = programs});
        QCOMPARE(preferred[exe], plain[exe] + PreferredTypes::kBonus);
        QVERIFY(preferred[exe] > preferred[header]);
        QVERIFY(preferred[updater] > preferred[notes]); // comparable: the program first
        // Much better matches stay ahead: the folder named so, the header named so.
        QVERIFY(preferred[folder] > preferred[updater]);
        QVERIFY(preferred[header] > preferred[updater]);
        // C:\Windows\System32\curl.exe is the curl asked for, in a program folder or not...
        QVERIFY(preferred[systemCurl] > preferred[header]);
        QCOMPARE(preferred[systemCurl], plain[systemCurl] + PreferredTypes::kBonus + 35);
        // ... but the rest of a program folder stays below the user's own.
        QVERIFY(preferred[helper] < preferred[notes]);
        QCOMPARE(preferred[helper], plain[helper] + PreferredTypes::kBonus);
        QCOMPARE(preferred[folder], plain[folder]);

        // By time, or by a column, the scores are as they were (ties only).
        QVERIFY(scores({.limit = 20, .rankBy = RankBy::Newest, .kindsApart = true, .preferred = programs})
            == scores({.limit = 20, .rankBy = RankBy::Newest, .kindsApart = true}));
        QVERIFY(scores({.limit = 20, .order = {SortKey::Name, false}, .preferred = programs})
            == scores({.limit = 20, .order = {SortKey::Name, false}}));
        // Empty: nothing listed first.
        QVERIFY(scores({.limit = 20, .kindsApart = true, .preferred = PreferredTypes()}) == plain);
        // Another list: the header's type.
        auto headers = scores({.limit = 20, .kindsApart = true, .preferred = PreferredTypes({"H"})});
        QVERIFY(headers[header] > headers[exe]);
        QCOMPARE(headers[exe], plain[exe]);
    }

    // The same through the engine (arrange): among the names typed just so,
    // the types listed first come first, in 全部 and 文件, folders first or
    // not; a folder named so still goes before a program that only begins
    // so; by time, nothing changes.
    void preferredTypesFirst()
    {
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const EntryId f = index->addRoot("F:");
            const EntryId test = index->add(f, "wsexetest", EntryFlag::Directory);
            index->add(test, "curl", EntryFlag::Directory);
            for (const char* name : {"curl.h", "curl.exe", "curl-config", "libcurl.dll", "tools-helper.exe"})
                index->add(test, name, 0);
            index->add(test, "tools", EntryFlag::Directory);
            index->add(test, ".pack.exe", 0);
            index->add(test, "folder.pack", EntryFlag::Directory);
            index->add(test, "report.PACK", EntryFlag::LowPriority);
            const EntryId c = index->addRoot("C:");
            const auto aside = static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::LowPriority);
            const EntryId system32 = index->add(index->add(c, "Windows", aside), "System32", aside);
            index->add(system32, "curl.exe", EntryFlag::LowPriority);
            FileTime t = 1'700'000'000;
            for (std::size_t i = 0; i < index->slotCount(); ++i)
                index->setModified(static_cast<EntryId>(i), t += 100); // each a little later
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const auto search = [&](const QString& text, Scope scope, const QStringList& preferred,
                                KindOrder kindOrder = KindOrder::FilesFirst, RankBy rankBy = RankBy::Match) {
            spy.clear();
            SearchEngine::Request request;
            request.text = text;
            request.scope = scope;
            request.preferredTypes = preferred;
            request.kindOrder = kindOrder;
            request.rankBy = rankBy;
            engine.submit(std::move(request));
            QStringList paths;
            if (!spy.wait(5000))
                return QStringList {u"(no results)"_s};
            for (const SearchResult& r : spy.at(0).at(1).value<SearchResults>())
                paths.append(r.path);
            return paths;
        };
        const QStringList programs {u"exe"_s, u"bat"_s, u"cmd"_s, u"ps1"_s, u"msi"_s};
        const QString exe = u"F:\\wsexetest\\curl.exe"_s;
        const QString systemExe = u"C:\\Windows\\System32\\curl.exe"_s;
        const QString folder = u"F:\\wsexetest\\curl"_s;
        const QString header = u"F:\\wsexetest\\curl.h"_s;

        // Forum #116: "curl" lists curl.exe first, not the folder curl or curl.h.
        for (const Scope scope : {Scope::All, Scope::Files}) {
            const auto suffix = search(u".pack"_s, scope, programs, KindOrder::FoldersFirst);
            QCOMPARE(suffix.size(), 3);
            QCOMPARE(suffix.first(), u"F:\\wsexetest\\report.PACK"_s);
            const QStringList found = search(u"curl"_s, scope, programs);
            QCOMPARE(found.mid(0, 4), (QStringList {exe, systemExe, folder, header}));
            QCOMPARE(found.size(), 6);
        }
        QCOMPARE(search(u"curl"_s, Scope::All, programs, KindOrder::FoldersFirst).mid(0, 4),
            (QStringList {exe, systemExe, folder, header}));
        // Empty: as before.
        QCOMPARE(search(u"curl"_s, Scope::All, {}).mid(0, 4), (QStringList {folder, header, exe, systemExe}));
        // Another list.
        QCOMPARE(search(u"curl"_s, Scope::All, {u"h"_s}).first(), header);
        // The folder named "tools" before the program that only begins so.
        QCOMPARE(search(u"tools"_s, Scope::All, programs),
            (QStringList {u"F:\\wsexetest\\tools"_s, u"F:\\wsexetest\\tools-helper.exe"_s}));
        // Newest first: the list does not care.
        QCOMPARE(search(u"curl"_s, Scope::Files, programs, KindOrder::FilesFirst, RankBy::Newest),
            search(u"curl"_s, Scope::Files, {}, KindOrder::FilesFirst, RankBy::Newest));
    }

    // The folders listed first (优先显示的文件夹, GitHub #784) in the search
    // over the index: what is named just so, then what lies in them, however
    // deep it is and wherever the word stands in its name, then the rest.
    // What they hold is found even when the best of everything is full
    // without it. Only by match.
    void nameSearchPreferredFolders()
    {
        FileIndex index;
        const EntryId d = index.addRoot("D:");
        const EntryId downloads = index.add(d, "Downloads", EntryFlag::Directory);
        EntryId deep = index.add(d, "Work", EntryFlag::Directory);
        const EntryId work = deep;
        for (const char* name : {"2026", "clients", "north", "drafts"})
            deep = index.add(deep, name, EntryFlag::Directory);
        const EntryId copy = index.add(d, "report.docx", 0);
        const EntryId mine = index.add(deep, "report.docx", 0);
        const EntryId old = index.add(work, "old report.docx", 0); // at a later word's start
        const EntryId start = index.add(downloads, "report of all.docx", 0); // at the start
        const EntryId inWord = index.add(work, "myreports archive of everything.docx", 0);
        const auto aside = static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::LowPriority);
        const EntryId tool = index.add(index.add(d, "Program Files", aside), "Tool", aside);
        const EntryId toolReport = index.add(tool, "report.docx", EntryFlag::LowPriority);
        const EntryId modules = index.add(work, "node_modules", aside);
        const EntryId moduleReport = index.add(modules, "report.docx", EntryFlag::LowPriority);
        for (int i = 0; i < 300; ++i) // better than most of what Work holds
            index.add(downloads, "report " + std::to_string(i) + ".docx", 0);
        WorkerPool pool(4);
        const NameMatcher matcher(ws::parseQuery(u"report"_s));
        const auto order = [&](const NameSearchOptions& options) {
            std::vector<EntryId> ids;
            for (const NameHit& hit : searchNames(index, matcher, options, pool, {}).hits)
                ids.push_back(hit.id);
            return ids;
        };
        const auto at = [](const std::vector<EntryId>& ids, EntryId id) { return std::ranges::find(ids, id) - ids.begin(); };

        const std::vector<EntryId> plain = order({.limit = 1000});
        QCOMPARE(plain.front(), copy); // the one nearest the drive's root
        QVERIFY(at(plain, old) > at(plain, start));
        const std::vector<EntryId> all = order({.limit = 1000, .preferredFolders = {work}});
        QCOMPARE(all.size(), plain.size());
        QCOMPARE(all.front(), mine); // named the same, four folders down
        QCOMPARE(all[1], copy); // named just so: before what only holds the word
        QCOMPARE(all[2], old); // the word at a later word's start, inside one: before any elsewhere
        QCOMPARE(all[3], inWord);
        // Not what a tool folder in it holds, nor what is named just so in one
        // elsewhere, unless it is a program; a tool folder chosen itself counts.
        QVERIFY(at(all, moduleReport) > 3 && at(all, toolReport) > 3);
        QCOMPARE(at(order({.limit = 1000, .preferred = PreferredTypes({"docx"}), .preferredFolders = {work}}), old), 4);
        QCOMPARE(order({.limit = 1000, .preferredFolders = {tool}}).front(), toolReport);

        // Full without them: the same list, cut. With files and folders apart too.
        const std::vector<EntryId> best = order({.limit = 5, .preferredFolders = {work}});
        QCOMPARE(best, std::vector<EntryId>(all.begin(), all.begin() + 5));
        QVERIFY(std::ranges::find(best, old) != best.end());
        QVERIFY(at(order({.limit = 5}), old) == 5); // not among them otherwise
        QCOMPARE(order({.limit = 5, .kindsApart = true, .preferredFolders = {work}}), best);
        // The count is of all there are.
        QCOMPARE(searchNames(index, matcher, {.limit = 5, .preferredFolders = {work}}, pool, {}).totalMatches, plain.size());
        // A folder chosen that is itself named so.
        const EntryId named = index.add(d, "report of the year", EntryFlag::Directory);
        QCOMPARE(at(order({.limit = 1000, .preferredFolders = {named}}), named), 2); // after the two named just so

        // By time or by a column, as without.
        QCOMPARE(order({.limit = 50, .rankBy = RankBy::Newest, .preferredFolders = {work}}),
            order({.limit = 50, .rankBy = RankBy::Newest}));
        QCOMPARE(order({.limit = 50, .order = {SortKey::Name, false}, .preferredFolders = {work}}),
            order({.limit = 50, .order = {SortKey::Name, false}}));
    }

    // The same through the engine: in every scope, files or folders first;
    // typed in a folder's window, after what that folder holds and before the
    // rest. What was opened lately elsewhere comes after the first of them,
    // unless it was opened for this text.
    void preferredFoldersFirst()
    {
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const EntryId f = index->addRoot("F:");
            const EntryId test = index->add(f, "wsfolderstest", EntryFlag::Directory);
            const EntryId elsewhere = index->add(test, "other", EntryFlag::Directory);
            const EntryId chosen = index->add(index->add(test, "deep", EntryFlag::Directory), "chosen", EntryFlag::Directory);
            const EntryId current = index->add(test, "current", EntryFlag::Directory);
            for (const EntryId folder : {elsewhere, chosen, current}) {
                index->add(folder, "plan.txt", 0);
                index->add(folder, "plan", EntryFlag::Directory);
                index->add(folder, "plan of work.txt", 0);
            }
            index->add(elsewhere, "plan.exe", 0);
            index->add(elsewhere, "plan opened.txt", 0);
            index->add(elsewhere, "plans", 0);
            EntryId tool = test; // deep in a tool folder: named just so, but scored under "plans"
            for (const char* name : {"node_modules", "a", "lib", "b", "lib", "c", "lib", "d", "lib"})
                tool = index->add(tool, name, EntryFlag::Directory | EntryFlag::LowPriority);
            index->add(tool, "plan.txt", EntryFlag::LowPriority);
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const QString root = u"F:\\wsfolderstest\\"_s;
        const auto search = [&](SearchEngine::Request request) {
            spy.clear();
            request.text = u"plan"_s;
            engine.submit(std::move(request));
            QStringList paths;
            if (!spy.wait(5000))
                return QStringList {u"(no results)"_s};
            for (const SearchResult& r : spy.at(0).at(1).value<SearchResults>())
                paths.append(r.path.mid(root.size()));
            return paths;
        };
        const QStringList chosen {u"F:/wsfolderstest/deep/chosen/"_s, u"F:\\not there"_s}; // as typed in the settings

        for (const Scope scope : {Scope::All, Scope::Files}) {
            for (const KindOrder kinds : {KindOrder::FilesFirst, KindOrder::FoldersFirst, KindOrder::Mixed}) {
                // Named just so: theirs first, before even the types listed first.
                const QStringList found
                    = search({.scope = scope, .kindOrder = kinds, .preferredTypes = {u"exe"_s}, .preferredFolders = chosen});
                QCOMPARE(found.size(), 13);
                QCOMPARE(QSet<QString>(found.begin(), found.begin() + 2),
                    (QSet<QString> {u"deep\\chosen\\plan"_s, u"deep\\chosen\\plan.txt"_s}));
                QCOMPARE(found[2], u"other\\plan.exe"_s);
                // Every one named just so, then the folders' own.
                QVERIFY(found.indexOf(u"current\\plan"_s) < 7 && found.indexOf(u"other\\plan.txt"_s) < 7);
                QCOMPARE(found[7], u"deep\\chosen\\plan of work.txt"_s); // before one named so in a tool folder
            }
        }
        QCOMPARE(search({.scope = Scope::Folders, .preferredFolders = chosen}).first(), u"deep\\chosen\\plan"_s);
        // Newest first: the list does not care. Nor for a folder the index does not hold.
        QCOMPARE(search({.rankBy = RankBy::Newest, .preferredFolders = chosen}), search({.rankBy = RankBy::Newest}));
        QCOMPARE(search({.preferredFolders = {u"F:\\not there"_s}}), search({}));

        // Typed in a folder's window: that folder, then these, then the rest.
        const QStringList inWindow = search({.currentFolder = root + u"current"_s, .preferredFolders = chosen});
        QCOMPARE(inWindow.size(), 13);
        for (int i = 0; i < 3; ++i)
            QVERIFY2(inWindow[i].startsWith(u"current\\"_s), qPrintable(inWindow.join(u'\n')));
        QVERIFY(inWindow[3].startsWith(u"deep\\chosen\\"_s) && inWindow[4].startsWith(u"deep\\chosen\\"_s));

        // Opened lately, elsewhere: first without these folders, after the first of them with.
        const QString openedName = u"other\\plan opened.txt"_s;
        const QString opened = root + openedName;
        SearchEngine::Request recent {.history = {opened}, .historyAffinity = {{pathtext::pathKey(opened), {3, 1.0, 1}}}};
        QCOMPARE(search(recent).first(), openedName);
        recent.preferredFolders = {u"F:\\not there"_s};
        QCOMPARE(search(recent).first(), openedName);
        recent.preferredFolders = chosen;
        const QStringList mixed = search(recent);
        QVERIFY2(mixed[0].startsWith(u"deep\\chosen\\"_s) && mixed[1].startsWith(u"deep\\chosen\\"_s),
            qPrintable(mixed.join(u'\n')));
        QCOMPARE(mixed[2], openedName);
        // In a folder's window too.
        recent.currentFolder = root + u"current"_s;
        const QStringList mixedInWindow = search(recent);
        QVERIFY(mixedInWindow[3].startsWith(u"deep\\chosen\\"_s) && mixedInWindow[4].startsWith(u"deep\\chosen\\"_s));
        QCOMPARE(mixedInWindow[5], openedName);
        // Opened for this text: what was chosen goes first.
        recent.currentFolder.clear();
        recent.historyAffinity = {{pathtext::pathKey(opened), {0, 1.0, 1}}};
        QCOMPARE(search(recent).first(), openedName);
    }

    // 最近修改 from chosen folders (官网 a9c98ca9): all that is new in them, at
    // any depth, nothing from elsewhere; a folder named Cache counts when it is
    // the one chosen (企业微信 receives its files in one), not one inside another.
    void newestInChosenFolders()
    {
        constexpr FileTime T = 1'700'000'000;
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const EntryId test = index->add(index->addRoot("F:"), "wsnewesttest", EntryFlag::Directory);
            const auto folder = [&](EntryId in, const char* name, std::uint8_t flags = 0) {
                return index->add(in, name, static_cast<std::uint8_t>(EntryFlag::Directory | flags));
            };
            const auto file = [&](EntryId in, const std::string& name, FileTime when, std::uint8_t flags = 0) {
                index->setModified(index->add(in, name, flags), when);
            };
            const EntryId downloads = folder(test, "Downloads");
            for (int i = 0; i < 25; ++i) // more than a folder's share of the usual list
                file(downloads, "file " + std::to_string(10 + i) + ".pdf", T + 100 + i);
            file(folder(downloads, "deep"), "inner.docx", T + 500);
            file(downloads, "half.crdownload", T + 900);
            file(folder(downloads, "node_modules", EntryFlag::LowPriority), "index.js", T + 900, EntryFlag::LowPriority);
            const EntryId out = folder(downloads, "source");
            file(out, "CMakeCache.txt", T + 900);
            file(out, "made.exe", T + 900);
            const EntryId cache = folder(folder(folder(test, "WXWork"), "1688"), "Cache", EntryFlag::LowPriority);
            const EntryId received = folder(folder(cache, "File", EntryFlag::LowPriority), "2026-12", EntryFlag::LowPriority);
            file(received, "contract.docx", T + 600, EntryFlag::LowPriority);
            file(folder(test, "elsewhere"), "report.docx", T + 800);
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const QString root = u"F:\\wsnewesttest\\"_s;
        const auto newest = [&](const QStringList& folders, Scope scope = Scope::All) {
            spy.clear();
            engine.submit({.scope = scope, .startList = StartList::Modified, .newestFolders = folders});
            QStringList paths;
            if (!spy.wait(5000))
                return QStringList {u"(no results)"_s};
            for (const SearchResult& r : spy.at(0).at(1).value<SearchResults>())
                paths.append(r.path.mid(root.size()));
            return paths;
        };
        const QString contract = u"WXWork\\1688\\Cache\\File\\2026-12\\contract.docx"_s;

        const QStringList anywhere = newest({});
        QCOMPARE(anywhere.first(), u"elsewhere\\report.docx"_s);
        QVERIFY(!anywhere.contains(contract));

        const QStringList both = newest({u"F:/wsnewesttest/Downloads/"_s, root + u"WXWork\\1688\\Cache\\File"_s});
        QCOMPARE(both.size(), 27);
        QCOMPARE(both.mid(0, 3), (QStringList {contract, u"Downloads\\deep\\inner.docx"_s, u"Downloads\\file 34.pdf"_s}));
        QCOMPARE(both.last(), u"Downloads\\file 10.pdf"_s);

        QCOMPARE(newest({root + u"Downloads"_s, root + u"Downloads\\deep"_s}).size(), 26); // one in another: each file once
        QStringList made = newest({root + u"Downloads\\source"_s}); // of one time
        made.sort();
        QCOMPARE(made, (QStringList {u"Downloads\\source\\CMakeCache.txt"_s, u"Downloads\\source\\made.exe"_s}));
        QCOMPARE(newest({root + u"Downloads"_s}, Scope::Folders), (QStringList {u"Downloads\\deep"_s, u"Downloads"_s}));
        QCOMPARE(newest({root + u"not there"_s}), QStringList());
    }

    // GitHub #842: in Best Match, ordinary user files receive a bounded recency
    // boost so recently edited/downloaded documents rise above stale near-equal
    // matches, while installed apps, exact matches, and preferred programs stay
    // governed by match quality and LowPriority/Hidden/dirs/future dates are not
    // boosted.
    void documentRecencyBoostInBestMatch()
    {
        constexpr FileTime kNow = 1'798'000'000u;
        constexpr FileTime kUntil = kNow + 86'400u;

        // Unit-level decay tiers and guardrails.
        QCOMPARE(recencyBonus(kNow - 3600u, kNow, kUntil), 22);
        QCOMPARE(recencyBonus(kNow - 86'400u, kNow, kUntil), 22);
        QCOMPARE(recencyBonus(kNow - 3u * 86'400u, kNow, kUntil), 16);
        QCOMPARE(recencyBonus(kNow - 15u * 86'400u, kNow, kUntil), 10);
        QCOMPARE(recencyBonus(kNow - 60u * 86'400u, kNow, kUntil), 5);
        QCOMPARE(recencyBonus(kNow - 180u * 86'400u, kNow, kUntil), 0);
        QCOMPARE(recencyBonus(kNow + 3600u, kNow, kUntil), 22); // minor clock skew within trustedUntil
        QCOMPARE(recencyBonus(kUntil + 1u, kNow, kUntil), 0); // bogus future timestamp
        QCOMPARE(recencyBonus(0, kNow, kUntil), 0);
        QCOMPARE(recencyBonus(kNow - 60u, 0, kUntil), 0); // disabled when recencyNow == 0

        FileIndex index;
        const EntryId d = index.addRoot("D:");
        const EntryId archive = index.add(d, "Archive", EntryFlag::Directory);
        const EntryId work = index.add(d, "Work", EntryFlag::Directory);
        const EntryId q4 = index.add(index.add(work, "2026", EntryFlag::Directory), "Q4", EntryFlag::Directory);
        const EntryId cache = index.add(d, "AppData", static_cast<std::uint8_t>(EntryFlag::Directory | EntryFlag::LowPriority));
        const EntryId dirToday = index.add(work, "report_folder", EntryFlag::Directory);
        index.setModified(dirToday, kNow - 60u);

        const EntryId oldExact = index.add(archive, "report.pdf", 0);
        index.setModified(oldExact, kNow - 400u * 86'400u);
        const EntryId oldShallow = index.add(d, "report_v1.pdf", 0);
        index.setModified(oldShallow, kNow - 400u * 86'400u);
        const EntryId todayDatePrefixed = index.add(work, "2026-12-24_report.pdf", 0);
        index.setModified(todayDatePrefixed, kNow - 120u);
        const EntryId todayDeep = index.add(q4, "report_2026_12_24_final.pdf", 0);
        index.setModified(todayDeep, kNow - 300u);
        const EntryId weekDoc = index.add(work, "report_2026_12_20.pdf", 0);
        index.setModified(weekDoc, kNow - 4u * 86'400u);
        const EntryId weakToday = index.add(work, "myautoreport_log_12345.txt", 0);
        index.setModified(weakToday, kNow - 60u);
        const EntryId lowPriToday = index.add(cache, "report_cache.log", EntryFlag::LowPriority);
        index.setModified(lowPriToday, kNow - 30u);
        const EntryId hiddenToday = index.add(work, "report_hidden.txt", EntryFlag::Hidden);
        index.setModified(hiddenToday, kNow - 30u);
        const EntryId futureBogus = index.add(work, "report_future_2076.pdf", 0);
        index.setModified(futureBogus, kUntil + 86'400u * 365u);
        const EntryId exeToday = index.add(work, "report_tool.exe", 0);
        index.setModified(exeToday, kNow - 30u);

        WorkerPool pool(4);
        const NameMatcher matcher(ws::parseQuery(u"report"_s));
        const PreferredTypes programs({"exe", "bat", "cmd", "ps1", "msi"});
        const auto scores = [&](const NameSearchOptions& opts) {
            std::unordered_map<EntryId, int> out;
            for (const NameHit& hit : searchNames(index, matcher, opts, pool, {}).hits)
                out[hit.id] = hit.score;
            return out;
        };

        const auto withoutRecency = scores({.limit = 50, .trustedUntil = kUntil, .recencyNow = 0, .preferred = programs});
        const auto withRecency = scores({.limit = 50, .trustedUntil = kUntil, .recencyNow = kNow, .preferred = programs});

        // Today's deep and date-prefixed documents beat the old shallow document.
        QVERIFY(withRecency.at(todayDeep) > withRecency.at(oldShallow));
        QVERIFY(withRecency.at(todayDatePrefixed) > withRecency.at(oldShallow));
        QVERIFY(withRecency.at(weekDoc) > withRecency.at(oldShallow));
        // Exact old document still beats non-exact today's documents.
        QVERIFY(withRecency.at(oldExact) > withRecency.at(todayDeep));
        // Weak mid-word match edited today does NOT beat an old prefix match.
        QVERIFY(withRecency.at(oldShallow) > withRecency.at(weakToday));
        // Exact deltas verify eligible vs ineligible entries.
        QCOMPARE(withRecency.at(todayDeep), withoutRecency.at(todayDeep) + 22);
        QCOMPARE(withRecency.at(weekDoc), withoutRecency.at(weekDoc) + 16);
        QCOMPARE(withRecency.at(oldShallow), withoutRecency.at(oldShallow));
        QCOMPARE(withRecency.at(lowPriToday), withoutRecency.at(lowPriToday));
        QCOMPARE(withRecency.at(hiddenToday), withoutRecency.at(hiddenToday));
        QCOMPARE(withRecency.at(dirToday), withoutRecency.at(dirToday));
        QCOMPARE(withRecency.at(exeToday), withoutRecency.at(exeToday));
        QCOMPARE(withRecency.at(futureBogus), withoutRecency.at(futureBogus));

        // End-to-end SearchEngine: installed app stays first by best match,
        // while documents below it favor today's file over a stale shorter name.
        QTemporaryDir dir;
        IndexService::Options svcOpts;
        svcOpts.content.enabled = false;
        IndexService service(dir.path() + u"/index"_s, svcOpts);
        const FileTime liveNow = currentFileTime();
        {
            const auto idx = service.index();
            const auto lock = idx->writeLock();
            const EntryId root = idx->addRoot("E:");
            const EntryId docs = idx->add(root, "Docs", EntryFlag::Directory);
            const EntryId sub = idx->add(idx->add(docs, "2026", EntryFlag::Directory), "Drafts", EntryFlag::Directory);
            idx->setModified(idx->add(docs, "proposal_old.html", 0), liveNow - 400u * 86'400u);
            idx->setModified(idx->add(sub, "2026-12-24_proposal_draft.html", 0), liveNow - 300u);
        }
        AppCatalog apps;
        auto appList = std::make_shared<AppList>();
        AppInfo app {.name = u"Proposal Viewer"_s, .id = u"test.proposal.viewer"_s,
            .target = u"C:\\Apps\\proposal.exe"_s, .kind = AppKind::Desktop};
        app.prepare();
        appList->push_back(std::move(app));
        apps.setApps(appList);

        SearchEngine engine(&service, &apps);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request req;
        req.text = u"proposal"_s;
        req.scope = Scope::All;
        req.rankBy = RankBy::Match;
        engine.submit(std::move(req));
        QVERIFY(spy.wait(5000));
        const auto results = spy.at(0).at(1).value<SearchResults>();
        QCOMPARE(results.size(), 3);
        QVERIFY(results[0].isApp());
        QCOMPARE(results[0].name, u"Proposal Viewer"_s);
        QCOMPARE(results[1].name, u"2026-12-24_proposal_draft.html"_s);
        QCOMPARE(results[2].name, u"proposal_old.html"_s);
    }
};

QTEST_GUILESS_MAIN(PreferredTest)
#include "tst_preferred.moc"
