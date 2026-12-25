#include "Favorites.h"

#include "FileHold.h"
#include "History.h"
#include "AppCatalog.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "PathText.h"
#include "SearchEngine.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>
#include <shellapi.h>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

Favorite folder(const QString& path, const QString& name = {}, const QString& keyword = {})
{
    return {Favorite::Kind::Folder, path, name, keyword};
}

QByteArray readAll(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeAll(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

} // namespace

// The favorites (src/core/Favorites): their file, the store that keeps it,
// and what the search engine lists of them with nothing typed.
class TestFavorites : public QObject {
    Q_OBJECT

private slots:
    void recentChoicesCanOutrankFavorites()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString favorite = QDir::toNativeSeparators(dir.filePath(u"Program Files"_s));
        QVERIFY(QDir().mkpath(favorite));
        IndexService service(dir.filePath(u"index"_s), {});
        AppCatalog apps;
        auto programs = std::make_shared<AppList>();
        AppInfo app;
        app.name = u"FluxDown"_s;
        app.id = u"Test.FluxDown"_s;
        app.prepare();
        programs->push_back(app);
        apps.setApps(programs);
        SearchEngine engine(&service, &apps);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        History history(dir.filePath(u"history.txt"_s));
        constexpr qint64 now = 1'800'000'000'000;
        const auto search = [&](const QString& text, int limit = 20, qint64 when = 0) {
            if (when == 0)
                when = now;
            SearchEngine::Request request;
            request.text = text;
            request.limit = limit;
            request.favorites = {folder(favorite, u"Program Files"_s, u"fl"_s)};
            request.history = history.ranked(text, when);
            request.historyAffinity = history.affinities(text, when);
            spy.clear();
            engine.submit(request);
            if (spy.isEmpty() && !spy.wait(5000))
                return SearchResults {};
            return spy.first().at(1).value<SearchResults>();
        };
        QCOMPARE(search(u"f"_s).value(0).path, favorite); // no learning: useful default
        history.record(app.launchPath(), u"flux"_s, now - 1000);
        QCOMPARE(search(u"f"_s).value(0).path, app.launchPath()); // another matching query
        QCOMPARE(search(u"f"_s, 1).value(0).path, app.launchPath()); // before truncation
        QCOMPARE(search(u"fl"_s, 1).value(0).path, favorite); // explicit shortcut stays first
        QCOMPARE(search(u"program"_s).value(0).path, favorite); // learning cannot invent a match
        const auto rows = search(u"f"_s);
        QCOMPARE(rows.size(), 2);
        QVERIFY(rows[1].favorite);
        QCOMPARE(rows[1].path, favorite); // still present, no duplicate
        QCOMPARE(search(u"f"_s, 1, now + 140LL * 86'400'000).value(0).path, favorite);
        history.record(favorite, u"f"_s, now);
        QCOMPARE(search(u"f"_s).value(0).path, favorite); // the favorite can also earn its place
        for (int i = 0; i < 3; ++i)
            history.record(app.launchPath(), u"f"_s, now + i);
        QCOMPARE(search(u"f"_s, 1, now + 3).value(0).path, app.launchPath());
    }

    void commandIconsTravelWithFavorites()
    {
        const QString icon = u"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg=="_s;
        QVERIFY(!favoriteIconPng(icon).isEmpty());
        Favorite command {Favorite::Kind::Command, u"winshun-command:icon-test"_s, u"编辑器"_s, u"editor"_s,
            u"notepad.exe {query}"_s, {}, icon};
        const QByteArray written = writeFavoritesFile({command});
        QVERIFY(written.contains("\"version\": 3"));
        const auto loaded = readFavoritesFile(written);
        QVERIFY(loaded);
        QCOMPARE(loaded->favorites, FavoriteList {command});
        QCOMPARE(loaded->badIcons, 0);

        QTemporaryDir dir;
        Favorites store(dir.filePath(u"favorites.json"_s));
        Favorite automatic = command;
        automatic.icon.clear();
        QVERIFY(store.add(automatic));
        QCOMPARE(store.merge({command}).completed, 1);
        QCOMPARE(store.items().first().icon, icon);
        Favorites reopened(dir.filePath(u"favorites.json"_s));
        reopened.load();
        QCOMPARE(reopened.items(), FavoriteList {command});
        QVERIFY(store.update(0, automatic));
        reopened.load();
        QVERIFY(reopened.items().first().icon.isEmpty());
        QVERIFY(writeFavoritesFile(reopened.items()).contains("\"version\": 2"));

        IndexService service(dir.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        request.text = u"editor some text"_s;
        request.favorites = loaded->favorites;
        engine.submit(request);
        QVERIFY(spy.wait(5000));
        const SearchResults rows = spy.first().at(1).value<SearchResults>();
        QVERIFY(!rows.isEmpty());
        QVERIFY(rows.first().isCommand());
        QCOMPARE(rows.first().icon, icon);
        QCOMPARE(favoriteOf(rows.first())->icon, icon);
    }

    void invalidCommandIconsFallBackWithoutLosingCommands()
    {
        Favorite command {Favorite::Kind::Command, u"winshun-command:bad-icon"_s, u"编辑器"_s, u"editor"_s,
            u"notepad.exe"_s, {}, u"data:image/png;base64,broken!"_s};
        const auto loaded = readFavoritesFile(writeFavoritesFile({command}));
        QVERIFY(loaded);
        QCOMPARE(loaded->favorites.size(), 1);
        QCOMPARE(loaded->badIcons, 1);
        QCOMPARE(loaded->skipped, 0);
        QVERIFY(loaded->favorites.first().icon.isEmpty());
        QCOMPARE(loaded->favorites.first().command, command.command);
        QVERIFY(favoriteIconPng(u"file:///C:/icon.png").isEmpty());
        QVERIFY(favoriteIconPng(u"data:image/png;base64,"_s + QString(200000, u'A')).isEmpty());
    }

    void commandRoundTripAndSearch()
    {
        const Favorite command {Favorite::Kind::Command, u"winshun-command:test"_s, u"打开编辑器"_s, u"code"_s,
            u"\"C:\\Tools With Space\\Code.exe\" --new-window {query}"_s, u"D:\\工作"_s};
        const FavoriteList favorites {command, folder(u"D:\\Reports"_s, u"报告"_s, u"bg"_s)};
        const QByteArray written = writeFavoritesFile(favorites);
        QVERIFY(written.contains("\"version\": 2"));
        const auto loaded = readFavoritesFile(written);
        QVERIFY(loaded);
        QCOMPARE(loaded->favorites, favorites);
        QCOMPARE(typedCommandKeyword(favorites, u" CODE D:\\新 项目 "), 0);
        QCOMPARE(typedCommandKeyword(favorites, u"codex a"), -1);
        QCOMPARE(typedCommandKeyword(favorites, u"bg a"), -1);
        QCOMPARE(commandWords(command, u" CODE D:\\新 项目 "), u"D:\\新 项目"_s);
        QTemporaryDir temporary;
        IndexService service(temporary.path(), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        request.favorites = favorites;
        request.text = u"code D:\\新 项目"_s;
        engine.submit(request);
        QVERIFY(spy.wait(5000));
        const SearchResults results = spy.at(0).at(1).value<SearchResults>();
        QVERIFY(!results.isEmpty());
        QVERIFY(results.first().isCommand());
        QVERIFY(results.first().favorite && results.first().exact && !results.first().missing);
        QCOMPARE(results.first().target, command.command);
        QCOMPARE(results.first().words, u"D:\\新 项目"_s);
        QCOMPARE(results.first().workingDirectory, command.workingDirectory);
        QVERIFY(!scopeShows(Scope::Files, command.kind));
        QVERIFY(!scopeShows(Scope::Folders, command.kind));
        QCOMPARE(favoriteOf(results.first())->command, command.command);
    }

    // 收藏夹 › 添加快捷键: the keys as written, read back the same; any case,
    // spaces, other names for the modifiers; nothing for what is no chord.
    void keyChordsWrittenAndRead()
    {
        const auto written = [](QStringView text) {
            const std::optional<keychord::Chord> chord = keychord::parse(text);
            return chord ? keychord::text(*chord) : u"(none)"_s;
        };
        QCOMPARE(written(u"Ctrl+Shift+T"), u"Ctrl+Shift+T"_s);
        QCOMPARE(written(u" win + shift + s "), u"Win+Shift+S"_s);
        QCOMPARE(written(u"shift+control+alt+del"), u"Ctrl+Alt+Shift+Delete"_s);
        QCOMPARE(written(u"meta+e"), u"Win+E"_s);
        QCOMPARE(written(u"F5"), u"F5"_s);
        QCOMPARE(written(u"alt+f24"), u"Alt+F24"_s);
        QCOMPARE(written(u"Num+"), u"Num+"_s);
        QCOMPARE(written(u"Ctrl+Num+"), u"Ctrl+Num+"_s);
        QCOMPARE(written(u"ctrl+num5"), u"Ctrl+Num5"_s);
        QCOMPARE(written(u"Ctrl+="), u"Ctrl+="_s);
        QCOMPARE(written(u"Ctrl+-"), u"Ctrl+-"_s);
        QCOMPARE(written(u"Ctrl+\\"), u"Ctrl+\\"_s);
        QCOMPARE(written(u"Alt+PageDown"), u"Alt+PgDn"_s);
        QCOMPARE(written(u"Ctrl+Return"), u"Ctrl+Enter"_s);
        QCOMPARE(written(u"NumEnter"), u"NumEnter"_s);
        QCOMPARE(written(u"Win+←"), u"Win+Left"_s);
        QCOMPARE(written(u"VolumeMute"), u"VolumeMute"_s);
        for (const QStringView bad : {u"", u"Ctrl", u"Ctrl+", u"+T", u"Ctrl++T", u"Ctrl+Ctrl+A", u"Ctrl+A+B",
                 u"F0", u"F25", u"F05", u"Foo", u"Hyper+A", u"Num10"})
            QVERIFY2(!keychord::parse(bad), qPrintable(bad.toString()));
        QVERIFY(keychord::parse(u"Ctrl+Num+") != keychord::parse(u"Ctrl+="));
        QVERIFY(keychord::parse(u"NumEnter") != keychord::parse(u"Enter"));
    }

    // The settings' recorder hands its key over as Qt names it.
    void keyChordsFromQt()
    {
        const auto recorded = [](int key, Qt::KeyboardModifiers modifiers) {
            const std::optional<keychord::Chord> chord = keychord::fromQt(key, modifiers);
            return chord ? keychord::text(*chord) : u"(none)"_s;
        };
        QCOMPARE(recorded(Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier), u"Ctrl+Shift+N"_s);
        QCOMPARE(recorded(Qt::Key_S, Qt::MetaModifier | Qt::ShiftModifier), u"Win+Shift+S"_s);
        QCOMPARE(recorded(Qt::Key_Exclam, Qt::ShiftModifier), u"Shift+1"_s); // the sign: the key under it
        QCOMPARE(recorded(Qt::Key_Plus, Qt::ShiftModifier), u"Shift+="_s);
        QCOMPARE(recorded(Qt::Key_Plus, Qt::ControlModifier | Qt::KeypadModifier), u"Ctrl+Num+"_s);
        QCOMPARE(recorded(Qt::Key_5, Qt::KeypadModifier), u"Num5"_s);
        QCOMPARE(recorded(Qt::Key_5, Qt::NoModifier), u"5"_s);
        QCOMPARE(recorded(Qt::Key_Enter, Qt::KeypadModifier), u"NumEnter"_s);
        QCOMPARE(recorded(Qt::Key_Return, Qt::NoModifier), u"Enter"_s);
        QCOMPARE(recorded(Qt::Key_Backtab, Qt::ShiftModifier), u"Shift+Tab"_s);
        QCOMPARE(recorded(Qt::Key_F4, Qt::AltModifier), u"Alt+F4"_s);
        QCOMPARE(recorded(Qt::Key_Menu, Qt::NoModifier), u"Menu"_s);
        QCOMPARE(recorded(Qt::Key_MediaTogglePlayPause, Qt::NoModifier), u"MediaPlayPause"_s);
        QCOMPARE(recorded(Qt::Key_Control, Qt::ControlModifier), u"(none)"_s); // a modifier alone
        QCOMPARE(recorded(Qt::Key_unknown, Qt::NoModifier), u"(none)"_s);
    }

    // As they are pressed: the modifiers down first, let go of last, the
    // Windows key and the number pad's Enter as extended keys; never what
    // Windows takes from a keyboard only.
    void keyChordsPressed()
    {
        const auto chord = keychord::parse(u"Win+Shift+S");
        QVERIFY(chord);
        QVERIFY(keychord::sendable(*chord));
        const std::vector<pastekeys::Key> keys = keychord::presses(*chord);
        QCOMPARE(keys.size(), std::size_t(6));
        const std::uint16_t lwin = 0x5B, lshift = 0xA0;
        QVERIFY(keys[0].vk == lwin && !keys[0].up && keys[0].extended);
        QVERIFY(keys[1].vk == lshift && !keys[1].up && !keys[1].extended);
        QVERIFY(keys[2].vk == 'S' && !keys[2].up);
        QVERIFY(keys[3].vk == 'S' && keys[3].up);
        QVERIFY(keys[4].vk == lshift && keys[4].up);
        QVERIFY(keys[5].vk == lwin && keys[5].up && keys[5].extended);
        const std::vector<pastekeys::Key> enter = keychord::presses(*keychord::parse(u"NumEnter"));
        QCOMPARE(enter.size(), std::size_t(2));
        QVERIFY(enter[0].vk == 0x0D && enter[0].extended && enter[1].up && enter[1].extended);
        QVERIFY(!keychord::sendable(*keychord::parse(u"Ctrl+Alt+Delete")));
        QVERIFY(!keychord::sendable(*keychord::parse(u"Ctrl+Alt+Shift+Num.")));
        QVERIFY(keychord::sendable(*keychord::parse(u"Ctrl+Shift+Esc")));
        QVERIFY(!keychord::sendable({}));
        QVERIFY(keychord::presses({}).empty());
    }

    // Kept as a command of Win顺's own: the keys after "winshun:keys/".
    void keyChordsAsCommands()
    {
        const auto chord = keychord::parse(u"ctrl+shift+n");
        QVERIFY(chord);
        QCOMPARE(keychord::command(*chord), u"winshun:keys/Ctrl+Shift+N"_s);
        QCOMPARE(keychord::ofCommand(u"winshun:keys/Ctrl+Shift+N"), chord);
        QVERIFY(keychord::isCommand(u"WinShun:Keys/Ctrl+Shift+N"));
        QCOMPARE(keychord::ofCommand(u"WinShun:Keys/ctrl+shift+n"), chord);
        QVERIFY(!keychord::isCommand(u"winshun:power/sleep"));
        QVERIFY(!keychord::isCommand(u"notepad.exe winshun:keys/Ctrl+S"));
        QVERIFY(!keychord::ofCommand(u"winshun:power/sleep"));
        QVERIFY(!keychord::ofCommand(u"winshun:keys/Ctrl+"));
        QVERIFY(keychord::command({}).isEmpty());
    }

    // A shortcut favorite: kept as it is in the file, without the options
    // for a program (none of them apply); its keyword alone finds it, first,
    // with no words; a keyword with words after it does not.
    void shortcutFavorites()
    {
        Favorite keys {Favorite::Kind::Command, u"winshun-command:keys"_s, u"新建文件夹"_s, u"xj"_s,
            u"winshun:keys/Ctrl+Shift+N"_s};
        QVERIFY(keys.pressesKeys());
        QVERIFY(!Favorite({Favorite::Kind::Command, u"winshun-command:c"_s, u"c"_s, u"c"_s, u"code.exe"_s}).pressesKeys());
        QVERIFY(!Favorite({Favorite::Kind::Folder, u"D:\\winshun:keys"_s}).pressesKeys());
        const FavoriteList kept {keys, folder(u"D:\\Reports"_s, u"报告"_s, u"bg"_s)};
        const auto loaded = readFavoritesFile(writeFavoritesFile(kept));
        QVERIFY(loaded);
        QCOMPARE(loaded->favorites, kept);

        Favorite optioned = keys;
        optioned.workingDirectory = u"D:\\工作"_s;
        optioned.silent = optioned.runAsAdmin = optioned.searchFiles = optioned.fileMenu = true;
        const auto cleaned = readFavoritesFile(writeFavoritesFile({optioned}));
        QVERIFY(cleaned);
        QCOMPARE(cleaned->favorites, (FavoriteList {keys}));

        QCOMPARE(typedFavoriteKeyword(kept, u" XJ "), 0);
        QCOMPARE(typedCommandKeyword(kept, u"xj"), -1);
        QCOMPARE(typedCommandKeyword(kept, u"xj 报告"), -1);
        QVERIFY(commandWords(keys, u"xj 报告").isEmpty());

        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        IndexService service(temporary.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        request.favorites = kept;
        const auto listed = [&] {
            spy.clear();
            engine.submit(request);
            if (!spy.wait(5000))
                return SearchResults();
            return spy.first().at(1).value<SearchResults>();
        };
        request.text = u"xj"_s;
        const SearchResults found = listed();
        QVERIFY(!found.isEmpty());
        QVERIFY(found.first().isCommand() && found.first().favorite && found.first().exact);
        QCOMPARE(found.first().target, keys.command);
        QVERIFY(found.first().words.isEmpty());
        QCOMPARE(favoriteOf(found.first())->command, keys.command);
        request.text = u"xj 报告"_s; // no words for a shortcut
        for (const SearchResult& row : listed())
            QVERIFY(row.target != keys.command);
    }

    void hidingStartFavoritesKeepsKeywords()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        IndexService service(temporary.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        request.favorites = {{Favorite::Kind::Command, u"winshun-command:hidden"_s, u"编辑器"_s, u"edit"_s,
            u"notepad.exe {query}"_s}};
        request.favoritesOnStart = false;
        engine.submit(request);
        QVERIFY(spy.wait(5000));
        QVERIFY(spy.takeFirst().at(1).value<SearchResults>().isEmpty());
        request.text = u"edit some text"_s;
        engine.submit(request);
        QVERIFY(spy.wait(5000));
        const auto typed = spy.takeFirst().at(1).value<SearchResults>();
        QCOMPARE(typed.size(), 1);
        QVERIFY(typed.first().isCommand());
        QCOMPARE(typed.first().words, u"some text"_s);
        request.text.clear();
        request.favoritesOnStart = true;
        engine.submit(request);
        QVERIFY(spy.wait(5000));
        QCOMPARE(spy.takeFirst().at(1).value<SearchResults>().size(), 1);
    }

    // GitHub #313: a keyword need not be typed out, and a command run from
    // here is among the recent ones as anything else opened is.
    void keywordStartFindsFavoriteAndCommandIsRecent()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        IndexService service(temporary.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        const Favorite command {Favorite::Kind::Command, u"winshun-command:admin"_s, u"管理员终端"_s, u"cmda"_s, u"wt.exe"_s};
        request.favorites = {command, folder(u"D:\\Reports"_s, u"报告"_s, u"bg"_s)};
        const auto listed = [&] {
            spy.clear();
            engine.submit(request);
            if (!spy.wait(5000))
                return SearchResults();
            return spy.first().at(1).value<SearchResults>();
        };
        request.text = u"CM"_s;
        const SearchResults started = listed();
        QCOMPARE(started.size(), 1);
        QVERIFY(started.first().isCommand() && started.first().favorite && !started.first().exact);
        QCOMPARE(started.first().name, command.name);
        QVERIFY(started.first().words.isEmpty());
        request.text = u"cmdax"_s; // more than the keyword: not it
        QVERIFY(listed().isEmpty());
        request.text = u"cm x"_s; // words go after a whole keyword only
        QVERIFY(listed().isEmpty());

        request.text.clear();
        request.favoritesOnStart = false;
        request.history = {command.path, u"winshun-command:removed"_s};
        const SearchResults recent = listed();
        QCOMPARE(recent.size(), 1);
        QVERIFY(recent.first().isCommand() && recent.first().recent && recent.first().favorite);
        QCOMPARE(recent.first().target, command.command);
        request.scope = Scope::Files; // a command is no file
        QVERIFY(listed().isEmpty());
    }

    void recentCountRespectsVisibilityAndLimit()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        IndexService service(temporary.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        for (int i = 0; i < 8; ++i) {
            const QString path = QDir::toNativeSeparators(temporary.filePath(u"recent-%1.txt"_s.arg(i)));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            request.history.append(path);
        }
        request.favorites = {{Favorite::Kind::File, request.history.first(), u"收藏"_s, u"fav"_s}};
        request.favoritesOnStart = false;
        request.recentItems = 7;
        const auto listed = [&] {
            spy.clear();
            engine.submit(request);
            if (!spy.wait(5000))
                return SearchResults();
            return spy.first().at(1).value<SearchResults>();
        };
        const auto seven = listed();
        QCOMPARE(seven.size(), 7);
        QCOMPARE(seven.first().path, request.history.first()); // hidden favorites can still be recent
        request.recentItems = 3;
        QCOMPARE(listed().size(), 3);
        request.recentItems = 7;
        request.limit = 2;
        QCOMPARE(listed().size(), 2);
    }

    void commandArgumentRoundTrip()
    {
        for (const QString& words : {u""_s, u"中文 with spaces"_s, u"C:\\folder\\"_s,
                 u"say \"hello\" \\"_s, u"a\\\"b\\\\\"c"_s, u"{query} %TEMP% & more"_s}) {
            for (const QString& pattern : {u"{query}"_s, u"\"{query}\""_s}) {
                const QString line = u"probe.exe --before "_s + commandArguments(pattern, words) + u" --after"_s;
                int count = 0;
                wchar_t** args = ::CommandLineToArgvW(line.toStdWString().c_str(), &count);
                QVERIFY(args);
                QStringList actual;
                for (int i = 0; i < count; ++i)
                    actual.append(QString::fromWCharArray(args[i]));
                ::LocalFree(args);
                QCOMPARE(actual, (QStringList {u"probe.exe"_s, u"--before"_s, words, u"--after"_s}));
            }
        }
    }
    void fileRoundTrip()
    {
        const FavoriteList favorites {
            folder(u"D:\\工作文档"_s, u"工作"_s, u"gz"_s),
            {Favorite::Kind::File, u"C:\\Users\\me\\notes.txt"_s, u"notes.txt"_s, {}},
            {Favorite::Kind::App, u"shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"_s, u"计算器"_s, u"js"_s},
            {Favorite::Kind::Place, u"winshun-place:tool:taskmgr"_s, u"任务管理器"_s, {}},
            folder(u"C:\\"_s, u"C:\\"_s),
        };
        bool newer = true;
        const auto read = readFavoritesFile(writeFavoritesFile(favorites), &newer);
        QVERIFY(read);
        QVERIFY(!newer);
        QCOMPARE(read->skipped, 0);
        QCOMPARE(read->favorites, favorites);
    }

    // What a file may hold that is no favorite, or not quite one.
    void fileCleansUp()
    {
        // ' for " and / for \ (a JSON "\\"), to read.
        const QByteArray json = QByteArray("{'format': 'winshun-favorites', 'version': 1, 'favorites': ["
                                           "{'kind': 'folder', 'path': 'D:/工作文档/', 'name': '', 'keyword': 'gz'},"
                                           "{'kind': 'folder', 'path': 'd:||工作文档'},"
                                           "{'kind': 'file', 'path': ''},"
                                           "{'kind': 'shortcut', 'path': 'D:||x.lnk'},"
                                           "{'kind': 'file', 'path': 'shell:AppsFolder||x!App'},"
                                           "{'kind': 'app', 'path': 'D:||x.txt'},"
                                           "{'kind': 'file', 'path': 'D:||a.txt', 'keyword': 'GZ'},"
                                           "{'kind': 'file', 'path': 'D:||b.txt', 'keyword': 'a b'},"
                                           "{'kind': 'folder', 'path': 'E:||', 'keyword': 'e:'}"
                                           "]}")
                                    .replace('\'', '"')
                                    .replace('|', '\\');
        const auto read = readFavoritesFile(json);
        QVERIFY(read);
        QCOMPARE(read->skipped, 5); // twice, no path, no such kind, an app's path as a file, a file as an app
        QCOMPARE(read->favorites.size(), 4);
        QCOMPARE(read->favorites[0], folder(u"D:\\工作文档"_s, u"工作文档"_s, u"gz"_s));
        QCOMPARE(read->favorites[1].keyword, QString()); // gz is taken, whatever its case
        QCOMPARE(read->favorites[2].keyword, QString()); // not one word
        QCOMPARE(read->favorites[3].path, u"E:\\"_s); // a drive keeps its backslash
        QCOMPARE(read->favorites[3].keyword, QString()); // like a path
    }

    void fileOfOtherKinds()
    {
        bool newer = false;
        QVERIFY(!readFavoritesFile("not json", &newer));
        QVERIFY(!newer);
        QVERIFY(!readFavoritesFile("{\"format\": \"something\", \"version\": 1, \"favorites\": []}", &newer));
        QVERIFY(!newer);
        QVERIFY(!readFavoritesFile("{\"format\": \"winshun-favorites\", \"version\": 9, \"favorites\": []}", &newer));
        QVERIFY(newer);
    }

    void keywords()
    {
        const FavoriteList favorites {folder(u"D:\\a"_s, {}, u"gz"_s), folder(u"D:\\b"_s)};
        QCOMPARE(typedFavoriteKeyword(favorites, u"gz"), 0);
        QCOMPARE(typedFavoriteKeyword(favorites, u" GZ "), 0);
        QCOMPARE(typedFavoriteKeyword(favorites, u"gzx"), -1);
        QCOMPARE(typedFavoriteKeyword(favorites, u"gz 报告"), -1);
        QCOMPARE(typedFavoriteKeyword(favorites, u""), -1);
        QCOMPARE(typedFavoriteKeyword(favorites, u"  "), -1);

        // Folder keyword followed by space scopes search directly inside that folder (#867).
        const FavoriteList mixed {
            folder(u"D:\\work\\dev"_s, {}, u"dev"_s),
            Favorite {Favorite::Kind::File, u"D:\\notes.txt"_s, u"notes"_s, u"nt"_s},
            Favorite {Favorite::Kind::Command, u"winshun-command:c"_s, u"c"_s, u"cm"_s, u"a.exe {query}"_s},
        };
        QCOMPARE(typedFolderKeyword(mixed, u"dev"), -1); // no space: opens the folder itself
        QCOMPARE(typedFolderKeyword(mixed, u"dev "), 0);
        QCOMPARE(folderKeywordWords(mixed[0], u"dev "), QString());
        QCOMPARE(typedFolderKeyword(mixed, u"  DEV   login.cpp  "), 0);
        QCOMPARE(folderKeywordWords(mixed[0], u"  DEV   login.cpp  "), u"login.cpp"_s);
        QCOMPARE(typedFolderKeyword(mixed, u"dev *.md"), 0);
        QCOMPARE(folderKeywordWords(mixed[0], u"dev *.md"), u"*.md"_s);
        QCOMPARE(typedFolderKeyword(mixed, u"devx login"), -1);
        QCOMPARE(typedFolderKeyword(mixed, u"nt foo"), -1); // file favorite, not a folder
        QCOMPARE(typedFolderKeyword(mixed, u"cm foo"), -1); // command favorite, not a folder

        QVERIFY(isValidFavoriteKeyword(u"gz"));
        QVERIFY(isValidFavoriteKeyword(u"工作"));
        QVERIFY(!isValidFavoriteKeyword(u""));
        QVERIFY(!isValidFavoriteKeyword(u"a b"));
        QVERIFY(!isValidFavoriteKeyword(u"a/b"));
        QVERIFY(!isValidFavoriteKeyword(u"a\\b"));
        QVERIFY(!isValidFavoriteKeyword(u"c:"));
    }

    void favoriteOfRows()
    {
        SearchResult dir {.name = u"工作文档"_s, .path = u"D:\\工作文档"_s, .isDir = true};
        QVERIFY(favoriteOf(dir));
        QCOMPARE(*favoriteOf(dir), folder(u"D:\\工作文档"_s, u"工作文档"_s));

        // A content match: its file, by the file's own name.
        SearchResult line {.name = u"明天要做的事"_s, .path = u"D:/notes/todo.txt"_s};
        const auto file = favoriteOf(line);
        QVERIFY(file);
        QCOMPARE(file->kind, Favorite::Kind::File);
        QCOMPARE(file->path, u"D:\\notes\\todo.txt"_s);
        QCOMPARE(file->name, u"todo.txt"_s);

        SearchResult app {.name = u"X"_s, .path = u"shell:AppsFolder\\x!App"_s, .app = AppKind::Store};
        QCOMPARE(favoriteOf(app)->kind, Favorite::Kind::App);
        SearchResult place {.name = u"任务管理器"_s, .path = u"winshun-place:tool:taskmgr"_s, .app = AppKind::Tool};
        QCOMPARE(favoriteOf(place)->kind, Favorite::Kind::Place);

        QVERIFY(!favoriteOf(SearchResult {.path = u"winshun-web:gh"_s, .app = AppKind::Web}));
        QVERIFY(!favoriteOf(SearchResult {.path = u"winshun-plugin:x"_s, .app = AppKind::Plugin}));
        QVERIFY(!favoriteOf(SearchResult {}));
    }

    // 添加网址: a command whose line is the address, so an older Win顺 opens it too.
    void webAddresses()
    {
        QVERIFY(isWebAddress(u"https://www.zhihu.com/question/1"));
        QVERIFY(isWebAddress(u"HTTP://localhost:3000"));
        QVERIFY(!isWebAddress(u"ms-settings:display"));
        QVERIFY(!isWebAddress(u"\"C:\\a.exe\" https://a.com"));
        QVERIFY(!isWebAddress(u"https://a.com b"));
        QVERIFY(!isWebAddress(u"https://"));
        const Favorite f = addressFavorite(u"https://www.zhihu.com/"_s);
        QVERIFY(f.opensAddress());
        QCOMPARE(f.kind, Favorite::Kind::Command);
        QCOMPARE(f.command, u"https://www.zhihu.com/"_s);
        QCOMPARE(f.name, u"zhihu.com"_s);
        QVERIFY(f.path.startsWith(u"winshun-command:"));
        QCOMPARE(addressFavorite(f.command, u"知乎"_s).name, u"知乎"_s);
        const auto loaded = readFavoritesFile(writeFavoritesFile({f}));
        QVERIFY(loaded);
        QCOMPARE(loaded->favorites, FavoriteList {f});
        // The same page written otherwise.
        const FavoriteList favorites {folder(u"D:\\a"_s), f};
        QCOMPARE(indexOfAddress(favorites, u"https://WWW.ZhiHu.com"), 1);
        QCOMPARE(indexOfAddress(favorites, u"http://www.zhihu.com/"), -1);
        QCOMPARE(indexOfAddress(favorites, u"https://www.zhihu.com/hot"), -1);
        QCOMPARE(indexOfAddress(favorites, u""), -1);
        // Its keyword takes no words: a site is not a command line.
        Favorite keyed = f;
        keyed.keyword = u"zh"_s;
        QCOMPARE(typedCommandKeyword({keyed}, u"zh abc"), -1);
        QCOMPARE(typedFavoriteKeyword({keyed}, u"zh"), 0);
        QCOMPARE(commandWords(keyed, u"zh abc"), QString());
    }

    void webRowsKept()
    {
        SearchResult typed {.name = u"github.com/LingCore"_s, .path = u"winshun-web:https://github.com/LingCore"_s};
        typed.app = AppKind::Web;
        typed.target = u"https://github.com/LingCore"_s;
        const auto kept = favoriteOf(typed);
        QVERIFY(kept && kept->opensAddress());
        QCOMPARE(kept->command, typed.target);
        QCOMPARE(kept->name, u"github.com"_s);

        SearchResult site {.name = u"知乎"_s, .path = u"winshun-web:zh"_s};
        site.app = AppKind::Web;
        site.target = u"https://www.zhihu.com/"_s;
        site.keyword = u"zh"_s;
        QCOMPARE(favoriteOf(site)->name, u"知乎"_s);
        QVERIFY(favoriteOf(site)->keyword.isEmpty()); // the site's own keyword opens it already

        SearchResult search = site;
        search.words = u"qt"_s;
        QVERIFY(!favoriteOf(search));
        SearchResult app = site;
        app.target = u"obsidian://open"_s;
        QVERIFY(!favoriteOf(app));

        const FavoriteList favorites {*kept};
        QCOMPARE(indexOfRow(favorites, typed), 0);
        QCOMPARE(indexOfRow(favorites, site), -1);
        QCOMPARE(indexOfRow(favorites, search), -1);
    }

    // A page kept shows once: its favorite, not its web search row too.
    void webRowGivesWayToItsFavorite()
    {
        QTemporaryDir temporary;
        IndexService service(temporary.path(), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        request.web = {{.keyword = u"zh"_s, .name = u"知乎"_s, .url = u"https://www.zhihu.com/"_s}};
        request.favorites = {addressFavorite(u"https://www.zhihu.com/"_s, u"知乎"_s)};
        request.text = u"知乎"_s;
        const auto search = [&] {
            engine.submit(request);
            return spy.wait(5000) ? spy.takeLast().at(1).value<SearchResults>() : SearchResults();
        };
        SearchResults results = search();
        QCOMPARE(results.size(), 1);
        QVERIFY(results.first().isCommand() && results.first().favorite);
        // Named otherwise, the favorite is not what these words find: the web
        // row stays, and says that the page is kept.
        request.favorites.first().name = u"问答"_s;
        results = search();
        QCOMPARE(results.size(), 1);
        QVERIFY(results.first().isWeb() && results.first().favorite);
    }

    void scopes()
    {
        using K = Favorite::Kind;
        for (const K kind : {K::Folder, K::File, K::App, K::Place}) {
            QVERIFY(scopeShows(Scope::All, kind));
            QVERIFY(!scopeShows(Scope::Content, kind));
        }
        QVERIFY(scopeShows(Scope::Files, K::File));
        QVERIFY(scopeShows(Scope::Files, K::Folder));
        QVERIFY(!scopeShows(Scope::Files, K::App));
        QVERIFY(scopeShows(Scope::Folders, K::Folder));
        QVERIFY(!scopeShows(Scope::Folders, K::File));
        QVERIFY(!scopeShows(Scope::Folders, K::Place));
    }

    void storeChangesAndKeepsThem()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"data/favorites.json"_s); // the folder made when first saved
        Favorites store(path);
        QSignalSpy changed(&store, &Favorites::changed);
        store.load();
        QVERIFY(store.items().isEmpty());

        QVERIFY(store.add(folder(u"D:\\a"_s, {}, u"aa"_s)));
        QCOMPARE(store.items().constFirst().name, u"a"_s); // its own name
        QVERIFY(!store.add(folder(u"d:\\A"_s))); // there already
        QVERIFY(!store.add(folder({})));
        QVERIFY(store.add(folder(u"D:\\b"_s, u"乙"_s, u"AA"_s))); // the keyword taken: dropped
        QCOMPARE(store.items()[1].keyword, QString());
        QVERIFY(store.add(folder(u"D:\\c"_s, {}, u"a b"_s), 0)); // first; a keyword no one can type: dropped
        QCOMPARE(store.items()[0].path, u"D:\\c"_s);
        QCOMPARE(store.items()[0].keyword, QString());

        QVERIFY(store.move(0, 2));
        QVERIFY(!store.move(0, 0));
        QVERIFY(!store.move(0, 3));
        QCOMPARE(store.items()[2].path, u"D:\\c"_s);

        Favorite renamed = store.items()[1];
        renamed.name = u"乙方"_s;
        renamed.keyword = u"yf"_s;
        QVERIFY(store.update(1, renamed));
        QVERIFY(!store.update(1, renamed)); // nothing changed
        renamed.path = u"D:\\A"_s;
        QVERIFY(!store.update(1, renamed)); // another one's path

        QCOMPARE(store.addAll({folder(u"D:\\a"_s), folder(u"D:\\d"_s, {}, u"yf"_s), folder(u"D:\\e"_s, u"e"_s)}), 2);
        QCOMPARE(store.items()[3].keyword, QString()); // yf is 乙方's
        QVERIFY(store.remove(u"d:\\E"));
        QVERIFY(!store.remove(u"D:\\e"));
        QCOMPARE(store.removeAll({u"D:\\nothing"_s}), 0);

        const FavoriteList kept = store.items();
        QCOMPARE(kept.size(), 4);
        Favorites again(path);
        again.load();
        QCOMPARE(again.items(), kept);
        QCOMPARE(changed.count(), 8); // load, 3 adds, move, update, addAll, remove
    }

    // GitHub #505: the drop pie's 收藏. A path as a favorite; the helper's
    // request, which carries files and folders only, each way; applied, a
    // command or an app at a path asked to go stays.
    void dropPieRequests()
    {
        const Favorite file = favoriteForPath(u"D:/报告/季度.docx"_s, false);
        QCOMPARE(file.kind, Favorite::Kind::File);
        QCOMPARE(file.path, u"D:\\报告\\季度.docx"_s);
        QCOMPARE(file.name, u"季度.docx"_s);
        const Favorite folder = favoriteForPath(u"D:\\报告\\"_s, true);
        QCOMPARE(folder.kind, Favorite::Kind::Folder);
        QCOMPARE(folder.path, u"D:\\报告"_s);
        QCOMPARE(favoriteForPath(u"C:\\"_s, true).path, u"C:\\"_s); // a drive keeps its backslash

        FavoriteRequest request;
        request.add = {file, folder};
        request.remove = {u"D:\\旧\\a.txt"_s};
        const FavoriteRequest back = readFavoriteRequest(writeFavoriteRequest(request));
        QCOMPARE(back.add, request.add);
        QCOMPARE(back.remove, request.remove);

        // Written by anyone: only full file-system paths, made favorites here.
        const QByteArray crafted = R"({"add":[{"path":"D:\\x.exe","folder":false,"kind":"command","command":"cmd /c calc","runAsAdmin":true},
            {"path":"shell:AppsFolder\\Some.App"},{"path":"relative\\y"},{"path":"winshun-command:1"},{"path":"\\\\host\\share\\z","folder":true}],
            "remove":["shell:AppsFolder\\Other.App","winshun-place:x","E:\\gone.txt",7]})";
        const FavoriteRequest read = readFavoriteRequest(crafted);
        QCOMPARE(read.add.size(), 2);
        QCOMPARE(read.add[0].kind, Favorite::Kind::File);
        QVERIFY(read.add[0].command.isEmpty() && !read.add[0].runAsAdmin);
        QCOMPARE(read.add[1].path, u"\\\\host\\share\\z"_s);
        QCOMPARE(read.add[1].kind, Favorite::Kind::Folder);
        QCOMPARE(read.remove, QStringList {u"E:\\gone.txt"_s});
        QVERIFY(readFavoriteRequest("not json").isEmpty());
        QByteArray lots = "{\"add\":[";
        for (int i = 0; i < kMaxRequestItems + 20; ++i)
            lots += (i ? ",{\"path\":\"D:\\\\f" : "{\"path\":\"D:\\\\f") + QByteArray::number(i) + "\"}";
        QCOMPARE(readFavoriteRequest(lots + "]}").add.size(), kMaxRequestItems);

        QTemporaryDir dir;
        Favorites store(dir.filePath(u"favorites.json"_s));
        Favorite command;
        command.kind = Favorite::Kind::Command;
        command.path = u"winshun-command:calc"_s;
        command.name = u"计算器"_s;
        command.command = u"calc.exe"_s;
        QVERIFY(store.add(command));
        QVERIFY(store.add(favoriteForPath(u"D:\\旧\\a.txt"_s, false)));
        QSignalSpy changed(&store, &Favorites::changed);
        const Favorites::Applied added = store.apply(request);
        QCOMPARE(added.added, 2);
        QCOMPARE(added.removed, 1);
        QVERIFY(store.contains(u"d:\\报告\\季度.DOCX") && store.contains(u"D:\\报告") && !store.contains(u"D:\\旧\\a.txt"));
        FavoriteRequest taking;
        taking.remove = {u"winshun-command:calc"_s, u"D:\\报告"_s};
        const Favorites::Applied removed = store.apply(taking);
        QCOMPARE(removed.removed, 1);
        QVERIFY(store.contains(u"winshun-command:calc") && !store.contains(u"D:\\报告"));
        QCOMPARE(store.apply({}).added + store.apply({}).removed, 0);
        QCOMPARE(changed.count(), 3); // added, removed; removed
    }

    // GitHub #397: the column headers' orders. Names as Explorer ("2" before
    // "10", case aside); types folders, files by extension, apps, places,
    // commands; dates and sizes with those that have none last either way.
    void sortedByColumns()
    {
        const Favorite a10 {Favorite::Kind::File, u"D:\\x\\a10.txt"_s, u"a10"_s};
        const Favorite a2 {Favorite::Kind::File, u"D:\\x\\a2.pdf"_s, u"a2"_s};
        const Favorite big = folder(u"D:\\B"_s, u"B"_s);
        const Favorite app {Favorite::Kind::App, u"shell:AppsFolder\\x!App"_s, u"c"_s};
        const Favorite place {Favorite::Kind::Place, u"winshun-place:settings"_s, u"d"_s};
        const Favorite command {Favorite::Kind::Command, u"winshun-command:e"_s, u"e"_s, {}, u"wt.exe"_s};
        const Favorite gone {Favorite::Kind::File, u"D:\\gone.zip"_s, u"f"_s};
        const FavoriteList list {command, gone, a10, place, big, app, a2};
        const auto names = [](const FavoriteList& sorted) {
            QStringList out;
            for (const Favorite& f : sorted)
                out.append(f.name);
            return out;
        };

        QCOMPARE(sortedFavorites(list, FavoriteSort::None, false), list);
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Name, false)), (QStringList {u"a2"_s, u"a10"_s, u"B"_s, u"c"_s, u"d"_s, u"e"_s, u"f"_s}));
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Name, true)), (QStringList {u"f"_s, u"e"_s, u"d"_s, u"c"_s, u"B"_s, u"a10"_s, u"a2"_s}));
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Type, false)), (QStringList {u"B"_s, u"a2"_s, u"a10"_s, u"f"_s, u"c"_s, u"d"_s, u"e"_s}));
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Type, true)), (QStringList {u"e"_s, u"d"_s, u"c"_s, u"f"_s, u"a10"_s, u"a2"_s, u"B"_s}));

        FavoriteFactsMap facts;
        facts.insert(pathtext::pathKey(a10.path), {100, 5});
        facts.insert(pathtext::pathKey(a2.path), {300, 50});
        facts.insert(pathtext::pathKey(u"d:\\b"_s), {200, 4096}); // a folder: its size not one
        // The date: the newest first, or the oldest; the gone file, the app, the place and the command last.
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Modified, true, facts)), (QStringList {u"a2"_s, u"B"_s, u"a10"_s, u"c"_s, u"d"_s, u"e"_s, u"f"_s}));
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Modified, false, facts)), (QStringList {u"a10"_s, u"B"_s, u"a2"_s, u"c"_s, u"d"_s, u"e"_s, u"f"_s}));
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Size, true, facts)), (QStringList {u"a2"_s, u"a10"_s, u"B"_s, u"c"_s, u"d"_s, u"e"_s, u"f"_s}));
        QCOMPARE(names(sortedFavorites(list, FavoriteSort::Size, false, facts)), (QStringList {u"a10"_s, u"a2"_s, u"B"_s, u"c"_s, u"d"_s, u"e"_s, u"f"_s}));

        for (const FavoriteSort sort : {FavoriteSort::Name, FavoriteSort::Modified, FavoriteSort::Type, FavoriteSort::Size})
            QCOMPARE(favoriteSortNamed(favoriteSortName(sort)), sort);
        QCOMPARE(favoriteSortNamed(u"date"), FavoriteSort::None);
    }

    // Sorted for real (the launcher's order too), and back to the order of
    // before: kept in the file, never in an export; by name the new ones go
    // into their place, by date they go last and the sort is over; a move
    // by hand ends the sort and keeps the order to go back to.
    void sortKeepsTheOrderOfBefore()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"favorites.json"_s);
        Favorites store(path);
        store.load();
        for (const QString& name : {u"m"_s, u"b"_s, u"x"_s, u"a"_s})
            QVERIFY(store.add(folder(u"D:\\"_s + name)));
        const auto order = [&](const Favorites& favorites) {
            QString out;
            for (const Favorite& f : favorites.items())
                out += f.name;
            return out;
        };
        QVERIFY(!store.hasManualOrder());
        QVERIFY(!store.restoreOrder());

        QSignalSpy changed(&store, &Favorites::changed);
        QVERIFY(store.sortBy(FavoriteSort::Name, false));
        QCOMPARE(order(store), u"abmx"_s);
        QVERIFY(store.hasManualOrder());
        QVERIFY(!store.sortBy(FavoriteSort::Name, false)); // nothing to change
        QCOMPARE(changed.count(), 1);
        QVERIFY(store.add(folder(u"D:\\c"_s)));
        QCOMPARE(order(store), u"abcmx"_s); // into its place
        Favorite renamed = store.items()[0];
        renamed.name = u"z"_s;
        QVERIFY(store.update(0, renamed));
        QCOMPARE(order(store), u"bcmxz"_s);
        QVERIFY(store.sortBy(FavoriteSort::Name, true));
        QCOMPARE(order(store), u"zxmcb"_s);

        Favorites again(path);
        again.load();
        QCOMPARE(again.items(), store.items());
        QCOMPARE(again.sort(), FavoriteSort::Name);
        QVERIFY(again.sortDescending());
        QVERIFY(again.hasManualOrder());
        QVERIFY(readAll(path).contains("\"manualOrder\""));
        QVERIFY(!writeFavoritesFile(store.items()).contains("manualOrder")); // 导出: the favorites alone

        QVERIFY(store.move(0, 4)); // by hand
        QCOMPARE(store.sort(), FavoriteSort::None);
        QVERIFY(store.hasManualOrder());
        QVERIFY(store.restoreOrder());
        QCOMPARE(order(store), u"mbxzc"_s); // as before (a renamed z), c added since after them
        QVERIFY(!store.hasManualOrder());
        QCOMPARE(store.sort(), FavoriteSort::None);
        QVERIFY(!readAll(path).contains("manualOrder"));
        QVERIFY(!readAll(path).contains("\"sort\""));

        FavoriteFactsMap facts;
        facts.insert(pathtext::pathKey(u"D:\\m"_s), {300, -1});
        facts.insert(pathtext::pathKey(u"D:\\x"_s), {200, -1});
        QVERIFY(store.sortBy(FavoriteSort::Modified, true, facts));
        QCOMPARE(order(store), u"mxbcz"_s); // the newest first, then those not known by name
        QVERIFY(store.add(folder(u"D:\\d"_s)));
        QCOMPARE(order(store), u"mxbczd"_s); // last, and no longer by date
        QCOMPARE(store.sort(), FavoriteSort::None);
        QVERIFY(store.sortBy(FavoriteSort::None, false)); // as restoreOrder()
        QCOMPARE(order(store), u"mbxzcd"_s);
    }

    // 导入: the new ones added, those there already given what they lack.
    void importCompletes()
    {
        QTemporaryDir dir;
        Favorites store(dir.filePath(u"favorites.json"_s));
        store.load();
        QVERIFY(store.add(folder(u"D:\\a"_s)));
        QVERIFY(store.add(folder(u"D:\\b"_s, u"乙"_s, u"yi"_s)));
        QVERIFY(store.add(folder(u"D:\\c"_s, {}, u"cc"_s)));
        const Favorites::Merged merged = store.merge({
            folder(u"d:\\A"_s, u"甲"_s, u"gz"_s), // its own name here and no keyword: both taken
            folder(u"D:\\b"_s, u"别的名字"_s, u"bb"_s), // renamed here, with a keyword: kept as it is
            folder(u"D:\\c"_s, u"丙"_s, u"cc"_s), // its own name: renamed
            folder(u"D:\\d"_s, {}, u"yi"_s), // new; yi is 乙's
        });
        QCOMPARE(merged.added, 1);
        QCOMPARE(merged.completed, 2);
        QCOMPARE(store.items()[0], folder(u"D:\\a"_s, u"甲"_s, u"gz"_s));
        QCOMPARE(store.items()[1], folder(u"D:\\b"_s, u"乙"_s, u"yi"_s));
        QCOMPARE(store.items()[2], folder(u"D:\\c"_s, u"丙"_s, u"cc"_s));
        QCOMPARE(store.items()[3], folder(u"D:\\d"_s, u"d"_s));
        Favorites again(dir.filePath(u"favorites.json"_s));
        again.load();
        QCOMPARE(again.items(), store.items());
    }

    // The dialog box's pinned folders, once: taken over and the old file set aside.
    void pinsTakenOver()
    {
        QTemporaryDir dir;
        const QString pinsFile = dir.filePath(u"dialog-pins.txt"_s);
        {
            History pins(pinsFile, 1000);
            pins.record(u"D:\\older"_s, 1);
            pins.record(u"D:\\newer"_s, 2);
        }
        const QString path = dir.filePath(u"favorites.json"_s);
        Favorites store(path, pinsFile);
        store.load();
        QCOMPARE(store.items(), (FavoriteList {folder(u"D:\\newer"_s, u"newer"_s), folder(u"D:\\older"_s, u"older"_s)}));
        QVERIFY(QFile::exists(path));
        QVERIFY(!QFile::exists(pinsFile));
        QVERIFY(QFile::exists(pinsFile + u".migrated"_s));

        // Not again: removed favorites stay removed.
        QVERIFY(store.remove(u"D:\\newer"));
        QVERIFY(QFile::copy(pinsFile + u".migrated"_s, pinsFile));
        Favorites later(path, pinsFile);
        later.load();
        QCOMPARE(later.items().size(), 1);
    }

    // A file that cannot be read is set aside, not overwritten by the next change.
    void badFileKeptAside()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"favorites.json"_s);
        const QByteArray bad = "{\"format\": \"winshun-favorites\", \"favori";
        QVERIFY(writeAll(path, bad));
        Favorites store(path);
        store.load();
        QVERIFY(store.items().isEmpty());
        QCOMPARE(readAll(path + u".bad"_s), bad);
        QVERIFY(!QFile::exists(path));
        QVERIFY(store.add(folder(u"D:\\a"_s)));
        QCOMPARE(readAll(path + u".bad"_s), bad);
        QVERIFY(readFavoritesFile(readAll(path)));
    }

    // Held by another program as it is read: not written over, and read once it is let go.
    void heldFileIsNotEmpty()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"favorites.json"_s);
        Favorites before(path);
        before.load();
        QVERIFY(before.add(folder(u"D:\\a"_s)) && before.add(folder(u"D:\\b"_s)));
        const QByteArray had = readAll(path);
        FileHold hold(path);
        QVERIFY(hold.held());
        Favorites store(path);
        store.load();
        QVERIFY(store.items().isEmpty() && store.readOnly()); // sync takes nothing for removed
        hold.let();
        store.add(folder(u"D:\\c"_s));
        QCOMPARE(readAll(path), had);
        QTRY_COMPARE_WITH_TIMEOUT(store.items().size(), 2, 10'000);
        QVERIFY(store.add(folder(u"D:\\c"_s)));
        QCOMPARE(readFavoritesFile(readAll(path))->favorites.size(), 3);

        // The recent choices the same, without the second reading.
        const QString recent = dir.filePath(u"recent.txt"_s);
        History history(recent, 10);
        history.record(u"D:\\a"_s, 1000);
        FileHold holdRecent(recent);
        QVERIFY(holdRecent.held());
        History later(recent, 10);
        later.load();
        holdRecent.let();
        later.record(u"D:\\b"_s, 2000);
        History again(recent, 10);
        again.load();
        QVERIFY(again.items().contains(u"D:\\a"_s));
    }

    // A newer Win顺's file: read-only until that one runs again.
    void newerFileLeftAlone()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(u"favorites.json"_s);
        const QByteArray newer = "{\"format\": \"winshun-favorites\", \"version\": 9, \"favorites\": [], \"groups\": []}";
        QVERIFY(writeAll(path, newer));
        Favorites store(path);
        store.load();
        QVERIFY(store.add(folder(u"D:\\a"_s)));
        QCOMPARE(readAll(path), newer);
        QVERIFY(!QFile::exists(path + u".bad"_s));
    }

    // Nothing typed: every favorite first, in its user's order, one that is
    // gone marked so, one on a server that does not answer neither waited
    // for nor called gone; then the recent items, not twice.
    void listedFirstWithNothingTyped()
    {
        QTemporaryDir dir;
        const QString kept = QDir::toNativeSeparators(dir.filePath(u"收藏的文件夹"_s));
        QVERIFY(QDir().mkpath(kept));
        const QString file = QDir::toNativeSeparators(dir.filePath(u"报告.txt"_s));
        QVERIFY(writeAll(file, "x"));
        const QString recent = QDir::toNativeSeparators(dir.filePath(u"最近.txt"_s));
        QVERIFY(writeAll(recent, "y"));
        const QString gone = QDir::toNativeSeparators(dir.filePath(u"已删除"_s));
        const QString remote = u"\\\\10.255.255.1\\share\\far"_s; // nobody there

        const FavoriteList favorites {
            {Favorite::Kind::File, file, u"周报"_s, u"zb"_s},
            folder(kept, u"收藏的文件夹"_s),
            folder(gone, u"已删除"_s),
            folder(remote, u"far"_s),
            {Favorite::Kind::App, u"shell:AppsFolder\\x!App"_s, u"X"_s, {}}, // no apps read: left out
        };

        SearchEngine engine(nullptr);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        qint64 total = 0;
        const auto listed = [&](Scope scope, qint64& elapsedUs) {
            spy.clear();
            SearchEngine::Request request;
            request.scope = scope;
            request.history = {file, recent, gone};
            request.favorites = favorites;
            engine.submit(std::move(request));
            if (!spy.wait(5000))
                return SearchResults();
            elapsedUs = spy.at(0).at(3).toLongLong();
            total = spy.at(0).at(2).toLongLong();
            return spy.at(0).at(1).value<SearchResults>();
        };

        qint64 us = 0;
        const SearchResults all = listed(Scope::All, us);
        QCOMPARE(total, all.size());
        qInfo("all: %lld us", us);
        QVERIFY2(us < 400'000, qPrintable(QString::number(us))); // at most the one wait (100 ms)
        QStringList paths;
        for (const SearchResult& r : all)
            paths.append(r.path);
        QCOMPARE(paths, (QStringList {file, kept, gone, remote, recent}));
        QVERIFY(all[0].favorite && !all[0].missing && !all[0].isDir);
        QCOMPARE(all[0].name, u"周报"_s);
        QCOMPARE(all[0].favoriteKeyword, u"zb"_s);
        QVERIFY(all[0].modified > 0);
        QVERIFY(all[1].favorite && all[1].isDir && !all[1].missing);
        QVERIFY(all[2].favorite && all[2].missing);
        QVERIFY(all[3].favorite && !all[3].missing); // not known: shown as it is
        QVERIFY(!all[4].favorite);

        const SearchResults folders = listed(Scope::Folders, us);
        paths.clear();
        for (const SearchResult& r : folders)
            paths.append(r.path);
        QCOMPARE(paths, (QStringList {kept, gone, remote}));
    }

    // A share that answers "no such share" (or a server that is not there)
    // has not said the favorite is gone: not marked so once it has answered.
    void notGoneWhenTheDiskWillNotSay()
    {
        const QString share = u"\\\\127.0.0.1\\winshun-no-such-share\\x"_s;
        SearchEngine engine(nullptr);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        for (int round = 0; round < 2; ++round) {
            spy.clear();
            SearchEngine::Request request;
            request.favorites = {folder(share, u"远方共享"_s)};
            engine.submit(std::move(request));
            QVERIFY(spy.wait(5000));
            const SearchResults rows = spy.at(0).at(1).value<SearchResults>();
            QCOMPARE(rows.size(), 1);
            QCOMPARE(rows[0].name, u"远方共享"_s);
            QVERIFY2(!rows[0].missing, qPrintable(u"round %1"_s.arg(round)));
            QTest::qWait(2000); // the answer in by now
        }
    }

    // A plugin's row kept (截图翻译 a click away): only one its plugin lets be
    // kept; what Enter does kept with it, not the words under it; written as
    // version 5, read back the same; listed with nothing typed and found by
    // its keyword, as a plugin row of its own.
    void pluginRowsKeptAsTheyAct()
    {
        auto p = std::make_shared<PluginRow>();
        p->pluginId = u"winshun.capture"_s;
        p->commandId = u"capture"_s;
        p->itemId = u"translate"_s;
        p->icon = u"glyph:U+E8C1"_s;
        p->actions = {{u"run"_s, u"翻译"_s, u"Enter"_s}, {u"other"_s, u"别的"_s, u"Ctrl+Enter"_s}};
        p->item = QJsonObject {{u"id"_s, u"translate"_s}, {u"title"_s, u"截图翻译"_s}, {u"subtitle"_s, u"快捷键 Ctrl+Alt+T"_s},
            {u"score"_s, 80}, {u"data"_s, QJsonObject {{u"lang"_s, u"en"_s}}}};
        SearchResult row;
        row.name = u"截图翻译"_s;
        row.path = u"winshun-plugin:winshun.capture/capture/translate"_s;
        row.app = AppKind::Plugin;
        row.plugin.row = p;
        QVERIFY(!favoriteOf(row)); // not offered by its plugin
        p->favorite = true;
        const std::optional<Favorite> kept = favoriteOf(row);
        QVERIFY(kept);
        QCOMPARE(kept->kind, Favorite::Kind::Plugin);
        QCOMPARE(kept->path, row.path);
        QCOMPARE(kept->name, u"截图翻译"_s);
        QCOMPARE(kept->pluginAction, u"run"_s);
        QCOMPARE(kept->pluginItem.value(u"icon"_s).toString(), u"glyph:U+E8C1"_s);
        QVERIFY(!kept->pluginItem.contains(u"subtitle"_s)); // a hotkey's name would go stale
        QVERIFY(!kept->pluginItem.contains(u"score"_s));
        QCOMPARE(kept->pluginItem.value(u"data"_s).toObject().value(u"lang"_s).toString(), u"en"_s);
        // A command's keyword row: kept by the command's title, its words what Enter puts in the box.
        auto hint = std::make_shared<PluginRow>(*p);
        hint->itemId = u"#hint"_s;
        hint->actions.clear();
        hint->setQuery = u"cap "_s;
        hint->item = QJsonObject {{u"id"_s, u"#hint"_s}, {u"title"_s, u"截图"_s}};
        SearchResult hintRow = row;
        hintRow.name = u"cap — 截图"_s;
        hintRow.path = u"winshun-plugin:winshun.capture/capture/#hint"_s;
        hintRow.plugin.row = hint;
        const std::optional<Favorite> command = favoriteOf(hintRow);
        QVERIFY(command);
        QCOMPARE(command->name, u"截图"_s);
        QVERIFY(command->pluginAction.isEmpty());
        QCOMPARE(command->pluginItem.value(u"setQuery"_s).toString(), u"cap "_s);
        // Not kept: an invalid row, a screenshot of the history, an item too big to keep.
        auto invalid = std::make_shared<PluginRow>(*p);
        invalid->valid = false;
        SearchResult other = row;
        other.plugin.row = invalid;
        QVERIFY(!favoriteOf(other));
        other.plugin.row = p;
        other.clipId = 7;
        QVERIFY(!favoriteOf(other));
        auto big = std::make_shared<PluginRow>(*p);
        big->item.insert(u"data"_s, QString(kMaxPluginItemBytes, u'x'));
        other.clipId = 0;
        other.plugin.row = big;
        QVERIFY(!favoriteOf(other));

        QVERIFY(isPluginFavoritePath(u"winshun-plugin:a.b/c/d/e:f"));
        // A plugin row's link to another plugin's row (Translate's 截图翻译): that row, or nothing.
        QCOMPARE(pluginCommandLinkPath(u"winshun:plugin/winshun.capture/capture/translate"),
            u"winshun-plugin:winshun.capture/capture/translate"_s);
        QCOMPARE(pluginCommandLinkPath(u"WinShun:Plugin/a.b/c/d"), u"winshun-plugin:a.b/c/d"_s);
        for (const QStringView bad : {u"winshun:plugin/", u"winshun:plugin/a.b", u"winshun:plugin/a.b/c", u"winshun:plugin/../c/d",
                 u"winshun:settings/plugin/a.b", u"https://example.com/winshun:plugin/a.b/c/d"})
            QVERIFY2(pluginCommandLinkPath(bad).isEmpty(), qPrintable(bad.toString()));
        QCOMPARE(pluginFavoritePath(u"winshun-plugin:a.b/c/d/e:f").itemId, u"d/e:f"_s);
        for (const QStringView bad : {u"winshun-plugin:a.b/c/", u"winshun-plugin:a.b//d", u"winshun-plugin:/c/d", u"winshun-plugin:a..b/c/d",
                 u"winshun-plugin:-a/c/d", u"winshun-plugin:a b/c/d", u"winshun-command:a/c/d"})
            QVERIFY2(!isPluginFavoritePath(bad), qPrintable(bad.toString()));

        Favorite keyed = *kept;
        keyed.keyword = u"fy2"_s;
        const QByteArray written = writeFavoritesFile({folder(u"D:\\工作"_s), keyed, *command});
        QVERIFY(written.contains("\"version\": 5"));
        QVERIFY(!writeFavoritesFile({folder(u"D:\\工作"_s)}).contains("\"version\": 5"));
        const auto loaded = readFavoritesFile(written);
        QVERIFY(loaded);
        QCOMPARE(loaded->favorites, (FavoriteList {folder(u"D:\\工作"_s, u"工作"_s), keyed, *command}));
        QCOMPARE(loaded->skipped, 0);
        // A plugin favorite with a path of another kind, an action no plugin names so, or a huge item: left out.
        QByteArray bad = written;
        bad.replace("winshun-plugin:winshun.capture/capture/translate", "winshun-plugin:/capture/translate");
        QCOMPARE(readFavoritesFile(bad)->skipped, 1);
        bad = written;
        bad.replace("\"action\": \"run\"", "\"action\": \"run\\nx\"");
        QCOMPARE(readFavoritesFile(bad)->skipped, 1);

        const SearchResult made = pluginFavoriteRow(keyed);
        QVERIFY(made.isPlugin() && made.plugin && made.plugin->favorite);
        QCOMPARE(made.path, keyed.path);
        QCOMPARE(made.name, u"截图翻译"_s);
        QCOMPARE(made.plugin->pluginId, u"winshun.capture"_s);
        QCOMPARE(made.plugin->commandId, u"capture"_s);
        QCOMPARE(made.plugin->itemId, u"translate"_s);
        QCOMPARE(made.plugin->icon, u"glyph:U+E8C1"_s);
        QCOMPARE(made.plugin->actions.size(), 1);
        QCOMPARE(made.plugin->actions.first().id, u"run"_s);
        QCOMPARE(made.plugin->item, keyed.pluginItem);
        QCOMPARE(favoriteOf(made)->path, keyed.path); // its menu finds it kept

        QTemporaryDir dir;
        IndexService service(dir.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const auto search = [&](const QString& text) {
            SearchEngine::Request request;
            request.text = text;
            request.favorites = {keyed, *command};
            spy.clear();
            engine.submit(request);
            return spy.wait(5000) ? spy.first().at(1).value<SearchResults>() : SearchResults {};
        };
        const SearchResults start = search({});
        QCOMPARE(start.size(), 2);
        QVERIFY(start[0].isPlugin() && start[0].favorite && start[0].path == keyed.path);
        QCOMPARE(start[1].path, command->path);
        const SearchResults typed = search(u"fy2"_s);
        QVERIFY(!typed.isEmpty());
        QCOMPARE(typed.first().path, keyed.path);
        QCOMPARE(typed.first().favoriteKeyword, u"fy2"_s);

        // Kept with no name of its own: its title, never the path, names it.
        Favorites store(dir.filePath(u"favorites.json"_s));
        Favorite unnamed = keyed;
        unnamed.name.clear();
        unnamed.keyword.clear();
        QVERIFY(store.add(unnamed));
        QCOMPARE(store.items().constFirst().name, u"截图翻译"_s);
    }

    // Portable programs (#505, #533): kept as Kind::App with their file path
    // and clean display name, written as version 6 only when present, and still
    // runnable even after leaving portable folders.
    void portableAppsKeptAsFavorites()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString exe = QDir::toNativeSeparators(dir.filePath(u"WindTerm.exe"_s));
        QVERIFY(writeAll(exe, "MZ"));
        AppInfo portable = programApp(exe);
        QVERIFY(portable.portable);
        portable.giveName(u"终端工具"_s);
        const SearchResult row = appResult(portable);
        QVERIFY(row.isApp());
        QCOMPARE(row.path, exe);

        const std::optional<Favorite> kept = favoriteOf(row);
        QVERIFY(kept);
        QCOMPARE(kept->kind, Favorite::Kind::App);
        QCOMPARE(kept->path, exe);
        QCOMPARE(kept->name, u"终端工具"_s);

        // Non-program or relative paths are not accepted as Kind::App.
        const QByteArray written = writeFavoritesFile({folder(u"D:\\工作"_s), *kept});
        QVERIFY(written.contains("\"version\": 6"));
        QVERIFY(!writeFavoritesFile({folder(u"D:\\工作"_s)}).contains("\"version\": 6"));
        const auto loaded = readFavoritesFile(written);
        QVERIFY(loaded);
        QCOMPARE(loaded->skipped, 0);
        QCOMPARE(loaded->favorites, (FavoriteList {folder(u"D:\\工作"_s, u"工作"_s), *kept}));

        // Forward slashes normalize to native separators; invalid app paths are skipped.
        QString slashPath = exe;
        slashPath.replace(u'\\', u'/');
        QByteArray slashes = written;
        slashes.replace(QJsonDocument(QJsonArray {exe}).toJson(QJsonDocument::Compact).mid(1, QJsonDocument(QJsonArray {exe}).toJson(QJsonDocument::Compact).size() - 2),
            QJsonDocument(QJsonArray {slashPath}).toJson(QJsonDocument::Compact).mid(1, QJsonDocument(QJsonArray {slashPath}).toJson(QJsonDocument::Compact).size() - 2));
        const auto fromSlashes = readFavoritesFile(slashes);
        QVERIFY(fromSlashes);
        QCOMPARE(fromSlashes->favorites.size(), 2);
        QCOMPARE(fromSlashes->favorites[1].path, exe);

        const QByteArray badJson = "{\"format\":\"winshun-favorites\",\"version\":6,\"favorites\":["
                                   "{\"kind\":\"app\",\"path\":\"D:\\\\Docs\\\\notes.txt\",\"name\":\"notes\"},"
                                   "{\"kind\":\"app\",\"path\":\"relative.exe\",\"name\":\"rel\"}]}";
        const auto badLoaded = readFavoritesFile(badJson);
        QVERIFY(badLoaded);
        QCOMPARE(badLoaded->favorites.size(), 0);
        QCOMPARE(badLoaded->skipped, 2);

        // Store: case-insensitive deduplication and clean stem fallback when unnamed.
        Favorites store(dir.filePath(u"favorites.json"_s));
        Favorite unnamed {Favorite::Kind::App, exe, {}, u"wt"_s};
        QVERIFY(store.add(unnamed));
        QCOMPARE(store.items().constFirst().name, u"WindTerm"_s);
        QVERIFY(store.contains(exe.toUpper()));
        QVERIFY(!store.add(Favorite {Favorite::Kind::App, exe.toUpper(), u"dup"_s, {}}));

        // SearchEngine: resolved through AppCatalog when listed, and still runnable if removed from portableFolders.
        AppList catalog {portable};
        const SearchResult listed = favoriteResult(*kept, &catalog, nullptr);
        QVERIFY(listed.isApp() && !listed.missing && listed.favorite);
        QCOMPARE(listed.path, exe);
        QCOMPARE(listed.target, exe);
        QCOMPARE(listed.name, u"终端工具"_s);

        const AppList emptyCatalog;
        const SearchResult standalone = favoriteResult(*kept, &emptyCatalog, nullptr);
        QVERIFY(standalone.isApp() && !standalone.missing && standalone.favorite);
        QCOMPARE(standalone.path, exe);
        QCOMPARE(standalone.target, exe);
        QVERIFY(standalone.elevatable);
        QCOMPARE(standalone.name, u"终端工具"_s);
    }

    // A favorite's own shortcut (GitHub #619): version 8 only when one has
    // it, kept through the file and the store's other changes, never for a
    // favorite that presses keys itself, and a newer file is left alone.
    void favoriteHotkeyRoundTrip()
    {
        const Favorite plain = folder(u"D:\\日常"_s, u"日常"_s);
        Favorite keyed = folder(u"D:\\下载"_s, u"下载"_s, u"xz"_s);
        keyed.hotkey = u"Ctrl+Alt+D"_s;
        Favorite presser;
        presser.kind = Favorite::Kind::Command;
        presser.path = u"winshun-command:keys"_s;
        presser.name = u"新建文件夹"_s;
        presser.keyword = u"xj"_s;
        presser.command = u"winshun:keys/Ctrl+Shift+N"_s;
        QVERIFY(presser.pressesKeys());
        presser.hotkey = u"Ctrl+Alt+N"_s; // not kept: it would press keys with these still held

        QVERIFY(writeFavoritesFile({plain}).contains("\"version\": 1"));
        const QByteArray json = writeFavoritesFile({plain, keyed, presser});
        QVERIFY(json.contains("\"version\": 8"));
        QCOMPARE(json.count("\"hotkey\""), 1);
        bool newer = true;
        const auto read = readFavoritesFile(json, &newer);
        QVERIFY(read && !newer);
        QCOMPARE(read->favorites.size(), 3);
        QCOMPARE(read->favorites[0].hotkey, QString());
        QCOMPARE(read->favorites[1].hotkey, u"Ctrl+Alt+D"_s);
        QCOMPARE(read->favorites[1].keyword, u"xz"_s);
        QCOMPARE(read->favorites[2].hotkey, QString());
        QVERIFY(read->favorites[2].pressesKeys());

        // A file from a Win顺 newer than this one: not read, said to be newer.
        QByteArray later = json;
        later.replace("\"version\": 8", "\"version\": 9");
        newer = false;
        QVERIFY(!readFavoritesFile(later, &newer));
        QVERIFY(newer);
        // Hand-written keys that are no keys at all are dropped; odd spelling is kept for the app to judge.
        QByteArray odd = json;
        odd.replace("Ctrl+Alt+D", QByteArray(70, 'x'));
        QCOMPARE(readFavoritesFile(odd)->favorites[1].hotkey, QString());
        odd = json;
        odd.replace("Ctrl+Alt+D", "  alt+ctrl+d ");
        QCOMPARE(readFavoritesFile(odd)->favorites[1].hotkey, u"alt+ctrl+d"_s);

        // The store: given, kept when the favorite is renamed or moved, gone with it.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(u"favorites.json"_s);
        {
            Favorites store(filePath);
            store.load();
            QVERIFY(store.add(plain) && store.add(folder(u"D:\\下载"_s, u"下载"_s)));
            QSignalSpy changed(&store, &Favorites::changed);
            Favorite edited = store.items()[1];
            edited.hotkey = u"Ctrl+Alt+D"_s;
            QVERIFY(store.update(1, edited));
            QCOMPARE(changed.count(), 1);
            QVERIFY(!store.update(1, edited)); // as it was
            edited.name = u"下载的文件"_s;
            QVERIFY(store.update(1, edited));
            QVERIFY(store.move(1, 0));
        }
        Favorites again(filePath);
        again.load();
        QCOMPARE(again.items().size(), 2);
        QCOMPARE(again.items()[0].name, u"下载的文件"_s);
        QCOMPARE(again.items()[0].hotkey, u"Ctrl+Alt+D"_s);
        QCOMPARE(again.items()[1].hotkey, QString());
    }

    // Single-level favorite groups: version 7 only when groups exist, safe
    // cleanup on corrupt/unknown group ids, group CRUD without deleting items,
    // import merge semantics, and SearchEngine empty-query filtering + group
    // name search.
    void favoriteGroupsRoundTripAndStore()
    {
        // Without groups: file stays version 1 and omits "groups".
        const Favorite plain = folder(u"D:\\日常"_s, u"日常"_s);
        const QByteArray plainJson = writeFavoritesFile({plain});
        QVERIFY(plainJson.contains("\"version\": 1"));
        QVERIFY(!plainJson.contains("\"groups\""));

        // With groups: version 7 round-trips cleanly.
        const FavoriteGroupList groups {{u"g_work"_s, u"工作"_s}, {u"g_tools"_s, u"常用工具"_s}};
        Favorite inWork = folder(u"D:\\项目A"_s, u"项目A"_s, u"xma"_s);
        inWork.group = u"g_work"_s;
        Favorite inTools = {Favorite::Kind::File, u"D:\\notes.txt"_s, u"笔记"_s, {}};
        inTools.group = u"g_tools"_s;
        Favorite dangling = folder(u"D:\\孤立"_s, u"孤立"_s);
        dangling.group = u"g_missing"_s;
        const QByteArray groupedJson = writeFavoritesFile({plain, inWork, inTools, dangling}, {}, groups);
        QVERIFY(groupedJson.contains("\"version\": 7"));
        QVERIFY(groupedJson.contains("\"groups\""));
        bool newer = true;
        const auto read = readFavoritesFile(groupedJson, &newer);
        QVERIFY(read);
        QVERIFY(!newer);
        QCOMPARE(read->groups, groups);
        QCOMPARE(read->favorites.size(), 4);
        QCOMPARE(read->favorites[0].group, QString());
        QCOMPARE(read->favorites[1].group, u"g_work"_s);
        QCOMPARE(read->favorites[2].group, u"g_tools"_s);
        QCOMPARE(read->favorites[3].group, QString()); // unknown group dropped on write/read

        // Corrupt JSON with duplicate group names/ids and dangling item reference is cleaned safely.
        const QByteArray dirty = QByteArray("{'format':'winshun-favorites','version':7,"
                                            "'groups':[{'id':'g1','name':'工作'},{'id':'g2','name':'工作'},"
                                            "{'id':'g1','name':'工具'},{'id':'__ungrouped__','name':'保留'},{'id':'g3','name':''}],"
                                            "'favorites':[{'kind':'folder','path':'D:||a','name':'a','group':'g1'},"
                                            "{'kind':'folder','path':'D:||b','name':'b','group':'g2'}]}")
                                     .replace('\'', '"')
                                     .replace('|', '\\');
        const auto cleaned = readFavoritesFile(dirty);
        QVERIFY(cleaned);
        QCOMPARE(cleaned->groups.size(), 1);
        QCOMPARE(cleaned->groups.first().id, u"g1"_s);
        QCOMPARE(cleaned->favorites[0].group, u"g1"_s);
        QCOMPARE(cleaned->favorites[1].group, QString());

        // Store CRUD: create, reject duplicates/invalid, rename, move, assign, delete without losing items.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(u"favorites.json"_s);
        Favorites store(filePath);
        store.load();
        const QString workId = store.addGroup(u"工作"_s);
        const QString devId = store.addGroup(u"开发"_s);
        QVERIFY(!workId.isEmpty() && !devId.isEmpty() && workId != devId);
        QVERIFY(store.addGroup(u"工作"_s).isEmpty()); // duplicate
        QVERIFY(store.addGroup(u"   "_s).isEmpty()); // blank
        QVERIFY(store.addGroup(QString(kMaxFavoriteGroupName + 1, u'a')).isEmpty()); // too long
        QVERIFY(store.renameGroup(devId, u"研发"_s));
        QCOMPARE(store.groupName(devId), u"研发"_s);
        QVERIFY(!store.renameGroup(devId, u"工作"_s)); // duplicate name
        QVERIFY(store.moveGroup(1, 0));
        QCOMPARE(store.groups()[0].id, devId);
        QCOMPARE(store.groups()[1].id, workId);

        Favorite a = folder(u"D:\\alpha"_s, u"Alpha"_s);
        a.group = workId;
        Favorite b = folder(u"D:\\beta"_s, u"Beta"_s);
        b.group = devId;
        Favorite c = folder(u"D:\\gamma"_s, u"Gamma"_s);
        QVERIFY(store.add(a));
        QVERIFY(store.add(b));
        QVERIFY(store.add(c));
        QVERIFY(store.setItemGroup(c.path, workId));
        QVERIFY(!store.setItemGroup(c.path, u"no-such-group"_s));
        QCOMPARE(store.items()[2].group, workId);

        // Reload persists groups and item assignments.
        {
            Favorites reloaded(filePath);
            reloaded.load();
            QCOMPARE(reloaded.groups(), store.groups());
            QCOMPARE(reloaded.items(), store.items());
        }

        // Deleting a group preserves all favorites and moves its items back to ungrouped.
        QVERIFY(store.removeGroup(workId));
        QCOMPARE(store.groups().size(), 1);
        QCOMPARE(store.items().size(), 3);
        QCOMPARE(store.items()[0].group, QString());
        QCOMPARE(store.items()[1].group, devId);
        QCOMPARE(store.items()[2].group, QString());
    }

    void favoriteGroupsMergeAndSearch()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString workDir = QDir::toNativeSeparators(dir.filePath(u"项目资料"_s));
        const QString lifeDir = QDir::toNativeSeparators(dir.filePath(u"个人照片"_s));
        const QString plainDir = QDir::toNativeSeparators(dir.filePath(u"临时目录"_s));
        QVERIFY(QDir().mkpath(workDir) && QDir().mkpath(lifeDir) && QDir().mkpath(plainDir));

        Favorites store(dir.filePath(u"favorites.json"_s));
        const QString localWork = store.addGroup(u"工作"_s);
        QVERIFY(!localWork.isEmpty());
        Favorite existingPlain = folder(plainDir, u"临时目录"_s);
        Favorite existingGrouped = folder(workDir, u"项目资料"_s);
        existingGrouped.group = localWork;
        QVERIFY(store.add(existingPlain));
        QVERIFY(store.add(existingGrouped));

        // Import carries a same-name group ("工作" under another id) and a new group ("生活").
        const FavoriteGroupList importedGroups {{u"ext_work"_s, u"工作"_s}, {u"ext_life"_s, u"生活"_s}};
        Favorite impPlain = folder(plainDir, u"临时目录"_s);
        impPlain.group = u"ext_work"_s; // completes ungrouped local item
        Favorite impExisting = folder(workDir, u"项目资料"_s);
        impExisting.group = u"ext_life"_s; // must NOT overwrite local item's existing group
        Favorite impNew = folder(lifeDir, u"个人照片"_s);
        impNew.group = u"ext_life"_s;
        const auto merged = store.merge({impPlain, impExisting, impNew}, importedGroups);
        QCOMPARE(merged.added, 1);
        QCOMPARE(merged.completed, 1);
        QCOMPARE(store.groups().size(), 2);
        QCOMPARE(store.items()[0].group, localWork); // completed with local "工作" id
        QCOMPARE(store.items()[1].group, localWork); // preserved
        const QString localLife = store.groups()[1].id;
        QCOMPARE(store.items()[2].group, localLife);

        // Make one item ungrouped again for empty-query filter tests.
        QVERIFY(store.setItemGroup(plainDir, {}));

        IndexService service(dir.filePath(u"index"_s), {});
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        const auto query = [&](const QString& text, const QString& groupFilter) {
            SearchEngine::Request req;
            req.text = text;
            req.favorites = store.items();
            req.favoriteGroups = store.groups();
            req.favoriteGroupFilter = groupFilter;
            spy.clear();
            engine.submit(req);
            return spy.wait(5000) ? spy.first().at(1).value<SearchResults>() : SearchResults {};
        };

        // Empty query respects group filter: all, specific group, ungrouped.
        const SearchResults all = query({}, {});
        QCOMPARE(all.size(), 3);
        const SearchResults workOnly = query({}, localWork);
        QCOMPARE(workOnly.size(), 1);
        QCOMPARE(workOnly.first().path, workDir);
        QCOMPARE(workOnly.first().favoriteGroup, u"工作"_s);
        const SearchResults ungroupedOnly = query({}, kUngroupedFavoriteFilter.toString());
        QCOMPARE(ungroupedOnly.size(), 1);
        QCOMPARE(ungroupedOnly.first().path, plainDir);
        QCOMPARE(ungroupedOnly.first().favoriteGroup, QString());

        // Typing always ignores the active group filter and finds items in other groups.
        const SearchResults typedOther = query(u"个人照片"_s, localWork);
        QVERIFY(std::ranges::any_of(typedOther, [&](const SearchResult& r) {
            return r.path == lifeDir && r.favoriteGroup == u"生活"_s;
        }));

        // Typing a group's name (Chinese or pinyin initials) surfaces its favorites.
        const SearchResults byGroupName = query(u"工作"_s, localLife);
        QVERIFY(std::ranges::any_of(byGroupName, [&](const SearchResult& r) {
            return r.path == workDir && r.favoriteGroup == u"工作"_s;
        }));
        const SearchResults byGroupPinyin = query(u"sh"_s, localWork);
        QVERIFY(std::ranges::any_of(byGroupPinyin, [&](const SearchResult& r) {
            return r.path == lifeDir && r.favoriteGroup == u"生活"_s;
        }));
    }
};

QTEST_GUILESS_MAIN(TestFavorites)
#include "tst_favorites.moc"
