#include "platform/WindowSearch.h"
#include "Favorites.h"
#include "IndexService.h"
#include "SearchEngine.h"
#include "ResultColumns.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QtTest>
#include <QScopeGuard>
#include <atomic>
#include <future>
#include <memory>
#include <algorithm>
#include <thread>

using namespace Qt::StringLiterals;
using namespace ws;

class WindowSearchTest : public QObject {
    Q_OBJECT
private slots:
    void matchingAndIdentity()
    {
        SearchResult first;
        first.app = AppKind::Window;
        first.name = u"年度报告 — 编辑器"_s;
        first.target = u"C:\\apps\\editor.exe"_s;
        first.path = u"winshun-window:1/2/3"_s;
        auto second = first;
        second.path = u"winshun-window:1/2/4"_s;
        second.name = u"客户合同 — 编辑器"_s;
        const SearchResults windows {first, second};
        QCOMPARE(windowsearch::matching(windows, u"baogao"_s).size(), 1);
        QCOMPARE(windowsearch::matching(windows, u"EDITOR"_s).size(), 2);
        QCOMPARE(windowsearch::matching(windows, u"editor 合同"_s).first().path, second.path);
        QCOMPARE(windowsearch::matching(windows, u"editor !合同"_s).first().path, first.path);
        for (const QString& query : {u""_s, u"   "_s, u"ext:txt"_s, u"size:>1mb"_s, u"C:\\apps\\editor"_s})
            QVERIFY(windowsearch::matching(windows, query).isEmpty());
        // By its program's name, or by what its caption says alone (GitHub #591).
        QVERIFY(!windowsearch::matching(windows, u"editor"_s).first().windowByTitle);
        QVERIFY(windowsearch::matching(windows, u"baogao"_s).first().windowByTitle);
        QVERIFY(windowsearch::matching(windows, u"editor 合同"_s).first().windowByTitle); // not by the program's name alone
        QVERIFY(!favoriteOf(first));
        QVERIFY(first.isApp());
        QVERIFY(!first.isPlace());
        QCOMPARE(resultSource(first), u"已打开"_s);
        QCOMPARE(resultFolder(first), QString());
    }

    void engineScopeAndOrder()
    {
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.filePath(u"index"_s), options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const auto root = index->addRoot("F:");
            index->add(root, "report.txt", 0);
        }
        SearchEngine engine(&service);
        QSignalSpy received(&engine, &SearchEngine::resultsReady);
        std::atomic<int> calls = 0;
        SearchResult window;
        window.app = AppKind::Window;
        window.path = u"winshun-window:1/2/3"_s;
        window.name = u"report"_s;
        for (int scenario = 0; scenario < 6; ++scenario) {
            received.clear();
            SearchEngine::Request request;
            request.text = u"report"_s;
            request.openWindows = [&] { ++calls; return SearchResults {window}; };
            if (scenario == 1) request.scope = Scope::Files;
            if (scenario == 2) request.text = u"report ext:txt"_s;
            if (scenario == 3) request.order.key = SortKey::Name;
            if (scenario == 4) request.currentFolder = u"F:\\"_s;
            if (scenario == 5) request.text.clear();
            engine.submit(std::move(request));
            QVERIFY(received.wait(5000));
            const auto rows = received.last().at(1).value<SearchResults>();
            QVERIFY2(calls.load() == 1, qPrintable(u"window provider unexpectedly called in scenario %1 (calls %2)"_s.arg(scenario).arg(calls.load())));
            if (scenario == 0) {
                QVERIFY(rows.size() >= 2);
                QVERIFY(rows.first().isWindow());
                QVERIFY(!rows.last().isWindow());
            } else {
                QVERIFY(std::ranges::none_of(rows, [](const auto& row) { return row.isWindow(); }));
            }
        }
    }

    // What the words typed name by its keyword, a command or a favorite, stays
    // first: a window whose program merely has those letters ("ed" in Edge's
    // msedge) is listed after it.
    void aTypedKeywordStaysAheadOfTheWindows()
    {
        QTemporaryDir dir;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.filePath(u"index"_s), options);
        SearchEngine engine(&service);
        QSignalSpy received(&engine, &SearchEngine::resultsReady);
        SearchResult window;
        window.app = AppKind::Window;
        window.path = u"winshun-window:1/2/3"_s;
        window.name = u"新标签页 - Edge"_s;
        const FavoriteList favorites {
            {Favorite::Kind::Command, u"winshun-command:editor"_s, u"编辑器"_s, u"ed"_s, u"D:\\Editor.exe {query}"_s},
            {Favorite::Kind::Folder, u"C:\\Windows"_s, u"系统"_s, u"win"_s},
        };
        for (const auto& [text, first] : {std::pair {u"ed"_s, favorites[0].path}, std::pair {u"ed 报告"_s, favorites[0].path},
                 std::pair {u"win"_s, favorites[1].path}}) {
            received.clear();
            SearchEngine::Request request;
            request.text = text;
            request.favorites = favorites;
            request.openWindows = [&] { return SearchResults {window}; };
            engine.submit(std::move(request));
            QVERIFY(received.wait(5000));
            const auto rows = received.last().at(1).value<SearchResults>();
            QCOMPARE(rows.size(), 2);
            QCOMPARE(rows.first().path, first);
            QVERIFY(rows.last().isWindow());
        }
    }

    // GitHub #591: a browser's tab that happens to say the words typed is
    // not ahead of the program typed for; a window of the program itself is.
    void windowsFoundByTitleComeAfterThePrograms()
    {
        const auto row = [](const QString& name, AppKind kind, bool byTitle = false) {
            SearchResult r;
            r.name = name;
            r.app = kind;
            r.path = name;
            r.windowByTitle = byTitle;
            return r;
        };
        const auto names = [](const SearchResults& rows) {
            QStringList list;
            for (const SearchResult& r : rows)
                list.append(r.name);
            return list;
        };
        const SearchResults windows {row(u"tab saying it"_s, AppKind::Window, true), row(u"the program's window"_s, AppKind::Window),
            row(u"another tab"_s, AppKind::Window, true)};
        // Programs lead: the program's own window, the programs, then the tabs, then the rest.
        SearchResults results {row(u"program"_s, AppKind::Desktop), row(u"store app"_s, AppKind::Store), row(u"a setting"_s, AppKind::Setting),
            row(u"file.txt"_s, AppKind::None)};
        placeWindows(results, windows);
        QCOMPARE(names(results), (QStringList {u"the program's window"_s, u"program"_s, u"store app"_s, u"tab saying it"_s,
                                     u"another tab"_s, u"a setting"_s, u"file.txt"_s}));
        // No program leads (a file, a setting first): every window first, as before.
        results = {row(u"file.txt"_s, AppKind::None), row(u"program"_s, AppKind::Desktop)};
        placeWindows(results, windows);
        QCOMPARE(names(results), (QStringList {u"the program's window"_s, u"tab saying it"_s, u"another tab"_s, u"file.txt"_s, u"program"_s}));
        // Nothing else found, and no windows.
        results.clear();
        placeWindows(results, windows);
        QCOMPARE(results.size(), 3);
        results = {row(u"program"_s, AppKind::Desktop)};
        placeWindows(results, {});
        QCOMPARE(names(results), QStringList {u"program"_s});
    }

    // GitHub #859: searching "wx", "微信" or "wechat" while WeChat (Weixin.exe)
    // is open must treat it as a program-name match (not title-only) so
    // placeWindows ranks the running window ahead of the app launcher row,
    // while a browser tab merely mentioning "微信" stays after the app row (#591).
    void chineseAndAliasedProgramWindows()
    {
        auto makeApp = [](const QString& name, const QString& target, AppKind kind = AppKind::Desktop) {
            AppInfo app;
            app.name = name;
            app.id = target;
            app.target = target;
            app.kind = kind;
            app.prepare();
            return app;
        };
        const AppList apps {
            makeApp(u"微信"_s, u"D:\\SoftInstall\\Weixin\\Weixin.exe"_s),
            makeApp(u"Google Chrome"_s, u"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"_s),
            makeApp(u"记事本"_s, u"C:\\Windows\\System32\\notepad.exe"_s),
            makeApp(u"计算器"_s, u"C:\\Program Files\\WindowsApps\\Microsoft.WindowsCalculator_11.0_x64__8wekyb3d8bbwe"_s,
                AppKind::Store),
            makeApp(u"Visual Studio Code"_s, u"D:\\Apps\\VSCode\\Code.exe"_s),
        };

        SearchResult wechat;
        wechat.app = AppKind::Window;
        wechat.name = u"微信"_s;
        wechat.target = u"D:\\SoftInstall\\Weixin\\Weixin.exe"_s;
        wechat.path = u"winshun-window:10/20/30"_s;

        SearchResult chromeTab;
        chromeTab.app = AppKind::Window;
        chromeTab.name = u"微信网页版 - Google Chrome"_s;
        chromeTab.target = u"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"_s;
        chromeTab.path = u"winshun-window:11/21/31"_s;

        SearchResult notepad;
        notepad.app = AppKind::Window;
        notepad.name = u"notes.txt - 记事本"_s;
        notepad.target = u"C:\\Windows\\System32\\notepad.exe"_s;
        notepad.path = u"winshun-window:12/22/32"_s;

        SearchResult calc;
        calc.app = AppKind::Window;
        calc.name = u"计算器"_s;
        calc.target = u"C:\\Program Files\\WindowsApps\\Microsoft.WindowsCalculator_11.0_x64__8wekyb3d8bbwe\\CalculatorApp.exe"_s;
        calc.path = u"winshun-window:13/23/33"_s;

        SearchResult vscode;
        vscode.app = AppKind::Window;
        vscode.name = u"main.cpp - WinShun"_s;
        vscode.target = u"D:\\Apps\\VSCode\\Code.exe"_s;
        vscode.path = u"winshun-window:14/24/34"_s;

        const SearchResults allWindows {chromeTab, wechat, notepad, calc, vscode};

        // Without AppList (portable/unlisted Weixin.exe): built-in aliases still match.
        for (const QString& q : {u"wx"_s, u"微信"_s, u"wechat"_s}) {
            const SearchResults found = windowsearch::matching({wechat}, q);
            QCOMPARE(found.size(), 1);
            QVERIFY2(!found.first().windowByTitle, qUtf8Printable(q));
        }

        // With AppList: WeChat window ranks before app row, Chrome tab stays after app row.
        for (const QString& q : {u"wx"_s, u"微信"_s}) {
            SearchResults matched = windowsearch::matching(allWindows, q, false, &apps);
            QCOMPARE(matched.size(), 2);
            SearchResult appRow;
            appRow.app = AppKind::Desktop;
            appRow.name = u"微信"_s;
            appRow.path = u"shell:AppsFolder\\Weixin"_s;
            SearchResults results {appRow};
            placeWindows(results, std::move(matched));
            QCOMPARE(results.size(), 3);
            QCOMPARE(results[0].path, wechat.path);
            QVERIFY(!results[0].windowByTitle);
            QCOMPARE(results[1].path, appRow.path);
            QCOMPARE(results[2].path, chromeTab.path);
            QVERIFY(results[2].windowByTitle);
        }

        // Multi-term query combining app name and chat title stays title-matched.
        SearchResult chatWin = wechat;
        chatWin.name = u"张三 - 微信"_s;
        const SearchResults byChat = windowsearch::matching({chatWin}, u"wx 张三"_s, false, &apps);
        QCOMPARE(byChat.size(), 1);
        QVERIFY(byChat.first().windowByTitle);

        // Other Chinese-named / Store / word-initials programs whose exe name differs.
        for (const QString& q : {u"jsb"_s, u"记事本"_s}) {
            const SearchResults found = windowsearch::matching(allWindows, q, false, &apps);
            QCOMPARE(found.size(), 1);
            QCOMPARE(found.first().path, notepad.path);
            QVERIFY(!found.first().windowByTitle);
        }
        for (const QString& q : {u"jsq"_s, u"计算器"_s}) {
            const SearchResults found = windowsearch::matching(allWindows, q, false, &apps);
            QCOMPARE(found.size(), 1);
            QCOMPARE(found.first().path, calc.path);
            QVERIFY(!found.first().windowByTitle);
        }
        const SearchResults byInitials = windowsearch::matching(allWindows, u"vsc"_s, false, &apps);
        QCOMPARE(byInitials.size(), 1);
        QCOMPARE(byInitials.first().path, vscode.path);
        QVERIFY(!byInitials.first().windowByTitle);
    }

};

QTEST_GUILESS_MAIN(WindowSearchTest)
#include "tst_windowsearch.moc"
