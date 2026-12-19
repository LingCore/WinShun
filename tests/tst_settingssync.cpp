// 多台电脑同步 (src/app/SettingsSync, SettingsSyncFiles): two computers, each a
// profile of its own in a temporary folder with real settings and favorites,
// syncing through one shared folder, and through the cloud backup plugin's
// tools. Nothing of the user's is read or written.

#include "BackupFiles.h"
#include "FileHold.h"
#include "Favorites.h"
#include "Settings.h"
#include "SettingsSync.h"
#include "platform/IniStore.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace ws;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace {

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// One computer: a profile folder, its favorites, and its side of the sync.
struct Computer {
    Computer(const QString& root, const QString& name)
        : profile(root + u'/' + name)
    {
        Settings first = settings();
        first.save();
        flush();
        favorites = std::make_unique<Favorites>(profile + u"/favorites.json"_s);
        favorites->load();
        // What Win顺 does when sync wrote the settings file: reads it, and saves.
        sync = std::make_unique<SettingsSync>(SettingsSync::Host {profile + u"/WinShun/WinShun.ini"_s, profile, favorites.get(),
                                                  [this] {
                                                      ++reloads;
                                                      edit([](Settings&) {});
                                                  }},
            name);
    }

    void use() const { Settings::useProfile(profile); }
    static void flush() { QVERIFY(ini::flush(Settings::filePath(), 5s)); }
    Settings settings() const
    {
        use();
        Settings s;
        s.load();
        return s;
    }
    template <typename F>
    void edit(F change)
    {
        Settings s = settings();
        change(s);
        s.save();
        flush();
    }
    void favorite(const QString& path) { QVERIFY(favorites->add(favoriteForPath(path, true))); }
    void join(const QString& folder) { sync->configure(true, folder, false); }
    bool round()
    {
        use();
        bool done = false;
        sync->syncNow([&] { done = true; });
        return QTest::qWaitFor([&] { return done; }, 10000);
    }
    QString problem() const { return sync->state().value(u"problem"_s).toString(); }

    QString profile;
    std::unique_ptr<Favorites> favorites;
    std::unique_ptr<SettingsSync> sync;
    int reloads = 0;
};

// Two computers that have synced once, the office's first.
struct Pair {
    QTemporaryDir dir;
    QString shared = dir.filePath(u"shared"_s);
    Computer office {dir.path(), u"OFFICE"_s};
    Computer home {dir.path(), u"HOME"_s};

    bool start()
    {
        office.join(shared);
        if (!office.round())
            return false;
        QTest::qWait(5); // turned on later
        home.join(shared);
        return exchange();
    }
    // Both ways, until each has had the other's word.
    bool exchange() { return home.round() && office.round() && home.round() && office.round(); }
    bool again() { return office.round() && exchange(); }
};

} // namespace

class TestSettingsSync : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QCoreApplication::setApplicationVersion(u"1.0.0"_s); }

    void theSecondComputerTakesTheFirstsSettings()
    {
        Pair p;
        p.office.edit([](Settings& s) {
            s.theme = u"dark"_s;
            s.hotkey = u"Ctrl+Alt+Space"_s;
            s.proxyAddress = u"office.proxy:8080"_s;
            s.indexFolders = {u"D:/office-only"_s};
            s.indexFoldersChosen = true;
        });
        p.office.favorite(u"D:\\work"_s);
        p.home.edit([](Settings& s) {
            s.theme = u"light"_s;
            s.proxyAddress = u"home.proxy:1080"_s;
            s.indexFolders = {u"E:/home-only"_s};
            s.indexFoldersChosen = true;
        });
        p.home.favorite(u"E:\\photos"_s);

        QVERIFY(p.start());
        QCOMPARE(p.home.problem(), QString());
        QCOMPARE(p.office.problem(), QString());
        // The first one's settings, both ones' favorites.
        for (Computer* c : {&p.office, &p.home}) {
            QCOMPARE(c->settings().theme, u"dark"_s);
            QCOMPARE(c->settings().hotkey, u"Ctrl+Alt+Space"_s);
            QVERIFY(c->favorites->contains(u"D:\\work"));
            QVERIFY(c->favorites->contains(u"E:\\photos"));
        }
        // What is each computer's own stays.
        QCOMPARE(p.office.settings().proxyAddress, u"office.proxy:8080"_s);
        QCOMPARE(p.home.settings().proxyAddress, u"home.proxy:1080"_s);
        QCOMPARE(p.home.settings().indexFolders, QStringList {u"E:/home-only"_s});
        QVERIFY(p.home.reloads > 0); // applied without a restart
        // And is not in what is shared.
        const QStringList files = QDir(p.shared).entryList(QDir::Files);
        QCOMPARE(files.size(), 2);
        for (const QString& name : files) {
            const QByteArray bytes = readFile(p.shared + u'/' + name);
            QVERIFY(!bytes.contains("proxy:"));
            QVERIFY(!bytes.contains("-only"));
        }
        QCOMPARE(p.home.sync->state().value(u"others"_s).toStringList(), QStringList {u"OFFICE"_s});
        // What there was is kept before the first change.
        QCOMPARE(backupfiles::list(p.home.profile + u"/backups"_s).size(), 1);
    }

    void changesGoBothWays()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        QVERIFY(p.start());
        p.office.edit([](Settings& s) { s.theme = u"light"_s; });
        p.home.edit([](Settings& s) { s.maxRows = 7; });
        p.home.favorite(u"E:\\photos"_s);
        p.office.favorite(u"D:\\new"_s);
        QVERIFY(p.again());
        for (Computer* c : {&p.office, &p.home}) {
            QCOMPARE(c->settings().theme, u"light"_s);
            QCOMPARE(c->settings().maxRows, 7);
            QCOMPARE(c->favorites->items().size(), 3);
        }
    }

    void theLaterChangeWins()
    {
        Pair p;
        QVERIFY(p.start());
        p.office.edit([](Settings& s) { s.uiFont = u"Office Sans"_s; });
        QVERIFY(p.office.round()); // noted now
        QTest::qWait(5);
        p.home.edit([](Settings& s) { s.uiFont = u"Home Sans"_s; });
        QVERIFY(p.exchange());
        QCOMPARE(p.office.settings().uiFont, u"Home Sans"_s);
        QCOMPARE(p.home.settings().uiFont, u"Home Sans"_s);
    }

    void removalsGoTooAndStayRemoved()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        p.office.favorite(u"D:\\keep"_s);
        QVERIFY(p.start());
        const QStringList usual = Settings::defaults().rowActions;
        QStringList fewer = usual;
        fewer.removeLast();
        p.office.edit([&](Settings& s) { s.rowActions = fewer; });
        QVERIFY(p.again());
        QCOMPARE(p.home.settings().rowActions, fewer);

        QVERIFY(p.home.favorites->remove(u"D:\\work"));
        // Back to the default, which the file says by saying nothing.
        p.office.edit([&](Settings& s) { s.rowActions = usual; });
        QVERIFY(p.again());
        QVERIFY(p.again());
        QCOMPARE(p.home.settings().rowActions, usual);
        for (Computer* c : {&p.office, &p.home}) {
            QVERIFY(!c->favorites->contains(u"D:\\work"));
            QVERIFY(c->favorites->contains(u"D:\\keep"));
        }
    }

    // Nothing changed: no file is written again and nothing is applied, or
    // the two would answer each other for ever (and a sync drive upload it all).
    void quietWhenNothingChanges()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        p.home.favorite(u"E:\\photos"_s);
        QVERIFY(p.start());
        QVERIFY(p.exchange());
        const auto shared = [&] {
            QByteArray all;
            for (const QString& name : QDir(p.shared).entryList(QDir::Files, QDir::Name))
                all += readFile(p.shared + u'/' + name);
            return all;
        };
        const QByteArray before = shared();
        const int reloads = p.office.reloads + p.home.reloads;
        QVERIFY(p.exchange());
        QVERIFY(p.exchange());
        QCOMPARE(shared(), before);
        QCOMPARE(p.office.reloads + p.home.reloads, reloads);
    }

    // Plugins' settings go; their folders, and which are on, stay.
    void listsAndPluginSettingsButNotTheirFolders()
    {
        Pair p;
        p.home.edit([](Settings& s) { s.pluginConfig(u"home.only"_s).enabled = true; });
        p.office.edit([](Settings& s) { s.pluginConfig(u"home.only"_s).enabled = false; });
        QVERIFY(p.start());
        QVERIFY(p.home.settings().plugin(u"home.only")->enabled); // the first one not using it turns nothing off
        p.office.edit([](Settings& s) {
            s.fileTypes.append(FileType {u"图纸"_s, {u"dwg"_s}});
            PluginConfig& plugin = s.pluginConfig(u"someone.notes"_s);
            plugin.enabled = true;
            plugin.settings = {{u"style"_s, u"compact"_s}, {u"folder"_s, u"D:\\OfficeNotes"_s}};
            s.pluginConfig(u"winshun.cloudbackup"_s).settings = {{u"githubRepo"_s, u"me/office-backups"_s}};
        });
        QVERIFY(p.again());
        const Settings home = p.home.settings();
        QCOMPARE(home.fileTypes.last().name, u"图纸"_s);
        QCOMPARE(home.fileTypes.last().extensions, QStringList {u"dwg"_s});
        const PluginConfig* plugin = home.plugin(u"someone.notes");
        QVERIFY(plugin && !plugin->enabled);
        QCOMPARE(plugin->settings, (QList<std::pair<QString, QString>> {{u"style"_s, u"compact"_s}}));
        // The cloud's address is set up on each computer by itself.
        const PluginConfig* cloud = home.plugin(u"winshun.cloudbackup");
        QVERIFY(!cloud || cloud->settings.isEmpty());
        // And the office keeps its folder, and has the plugin still on.
        QVERIFY(p.again());
        QCOMPARE(p.office.settings().plugin(u"someone.notes")->settings.size(), 2);
        QVERIFY(p.office.settings().plugin(u"someone.notes")->enabled);
    }

    // Each computer made a group of the same name before they met.
    void groupsOfOneNameBecomeOne()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        p.home.favorite(u"E:\\photos"_s);
        const QString officeGroup = p.office.favorites->addGroup(u"常用"_s);
        QVERIFY(p.office.favorites->setItemGroup(u"D:\\work", officeGroup));
        const QString homeGroup = p.home.favorites->addGroup(u"常用"_s);
        QVERIFY(p.home.favorites->setItemGroup(u"E:\\photos", homeGroup));
        QVERIFY(p.start());
        QVERIFY(p.again());
        for (Computer* c : {&p.office, &p.home}) {
            QCOMPARE(c->favorites->groups().size(), 1);
            const QString group = c->favorites->groups().first().id;
            QCOMPARE(c->favorites->items().size(), 2);
            for (const Favorite& f : c->favorites->items())
                QCOMPARE(f.group, group);
        }
    }

    // Off: nothing goes either way. On again, this computer joins as a new one.
    void turnedOffAndOnAgain()
    {
        Pair p;
        p.office.edit([](Settings& s) { s.theme = u"dark"_s; });
        QVERIFY(p.start());
        p.home.sync->configure(false, p.shared, false);
        p.home.edit([](Settings& s) { s.theme = u"light"_s; });
        p.office.edit([](Settings& s) { s.maxRows = 9; });
        QVERIFY(p.again());
        QCOMPARE(p.office.settings().theme, u"dark"_s);
        QCOMPARE(p.home.settings().theme, u"light"_s);
        p.home.join(p.shared);
        QVERIFY(p.again());
        QCOMPARE(p.home.settings().theme, u"dark"_s);
        QCOMPARE(p.home.settings().maxRows, 9);
        QCOMPARE(QDir(p.shared).entryList(QDir::Files).size(), 2); // its own file again, not a third
    }

    // 收藏也同步 off on one of two different computers: its favorites are its
    // own, neither sent nor taken, and the settings still go. Cleaning up
    // there removes nothing elsewhere. On again it has both ones', none lost.
    void favoritesOfItsOwn()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        p.office.favorite(u"D:\\office-only"_s);
        QVERIFY(p.start());
        p.home.sync->configure(true, p.shared, false, false);
        QVERIFY(p.home.favorites->remove(u"D:\\office-only")); // not on this computer
        p.home.favorite(u"E:\\photos"_s);
        p.office.favorite(u"D:\\later"_s);
        p.office.edit([](Settings& s) { s.theme = u"dark"_s; });
        QVERIFY(p.again());
        QVERIFY(p.again());
        QCOMPARE(p.home.settings().theme, u"dark"_s);
        QVERIFY(p.office.favorites->contains(u"D:\\office-only"));
        QVERIFY(!p.office.favorites->contains(u"E:\\photos"));
        QCOMPARE(p.office.favorites->items().size(), 3);
        QVERIFY(p.home.favorites->contains(u"E:\\photos"));
        QVERIFY(!p.home.favorites->contains(u"D:\\later"));
        QCOMPARE(p.home.favorites->items().size(), 2);

        p.home.join(p.shared);
        QVERIFY(p.again());
        QVERIFY(p.again());
        for (Computer* c : {&p.office, &p.home}) {
            for (const char16_t* path : {u"D:\\work", u"D:\\office-only", u"D:\\later", u"E:\\photos"})
                QVERIFY2(c->favorites->contains(path), qPrintable(c->profile + u' ' + QString::fromUtf16(path)));
        }
    }

    // Off before it ever joined: the others' favorites never come here.
    void favoritesOfItsOwnFromTheStart()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        p.home.favorite(u"E:\\photos"_s);
        p.office.join(p.shared);
        QVERIFY(p.office.round());
        p.home.sync->configure(true, p.shared, false, false);
        QVERIFY(p.exchange());
        QCOMPARE(p.home.favorites->items().size(), 1);
        QCOMPARE(p.office.favorites->items().size(), 1);
        for (const QString& name : QDir(p.shared).entryList(QDir::Files))
            QVERIFY(!readFile(p.shared + u'/' + name).contains("photos"));
    }

    // Nor is one another program holds as it is read, nor the sync's own notes: the round is put off.
    void heldFilesPutTheRoundOff()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        QVERIFY(p.start());
        QCOMPARE(p.home.favorites->items().size(), 1);
        FileHold favorites(p.home.profile + u"/favorites.json"_s);
        QVERIFY(favorites.held());
        p.home.favorites->load();
        favorites.let();
        QVERIFY(p.home.round() && p.office.round());
        QCOMPARE(p.office.favorites->items().size(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(p.home.favorites->items().size(), 1, 10'000);

        const QString notes = p.home.profile + u"/sync/state.json"_s;
        const QByteArray had = readFile(notes);
        SettingsSync again(SettingsSync::Host {p.home.profile + u"/WinShun/WinShun.ini"_s, p.home.profile, p.home.favorites.get(), {}}, u"HOME"_s);
        FileHold state(notes);
        QVERIFY(state.held());
        again.configure(true, p.shared, false);
        state.let();
        bool done = false;
        p.home.use();
        again.syncNow([&] { done = true; });
        QTRY_VERIFY(done);
        const auto device = [](const QByteArray& json) { return QJsonDocument::fromJson(json).object().value(u"device"_s).toString(); };
        QCOMPARE(device(readFile(notes)), device(had));
    }

    // A favorites file gone bad is not its user removing every favorite.
    void lostFavoritesComeBackFromTheOther()
    {
        Pair p;
        p.office.favorite(u"D:\\work"_s);
        p.office.favorite(u"D:\\keep"_s);
        QVERIFY(p.start());
        QCOMPARE(p.home.favorites->items().size(), 2);
        QFile file(p.home.profile + u"/favorites.json"_s);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("not json");
        file.close();
        p.home.favorites->load();
        QCOMPARE(p.home.favorites->items().size(), 0);
        QVERIFY(p.again());
        QCOMPARE(p.home.favorites->items().size(), 2);
        QCOMPARE(p.office.favorites->items().size(), 2);
    }

    // The cloud: the plugin carries the files, Win顺 makes and takes them.
    void throughThePluginsTools()
    {
        QTemporaryDir dir;
        Computer office(dir.path(), u"OFFICE"_s);
        Computer home(dir.path(), u"HOME"_s);
        office.edit([](Settings& s) { s.theme = u"dark"_s; });
        const QString officeData = dir.filePath(u"office.data"_s);
        const QString homeData = dir.filePath(u"home.data"_s);
        QVERIFY(QDir().mkpath(officeData) && QDir().mkpath(homeData));

        QJsonObject result;
        QString error;
        const auto done = [&](const QJsonObject& r, const QString& e) {
            result = r;
            error = e;
        };
        const QString up = officeData + u"/sync-up.json"_s;
        office.use();
        office.sync->exportTool(officeData, {{u"file"_s, up}}, done);
        QCOMPARE(result.value(u"enabled"_s).toBool(), false); // off: nothing is made
        QVERIFY(!QFile::exists(up));

        office.sync->configure(true, {}, true);
        home.sync->configure(true, {}, true);
        office.use();
        office.sync->exportTool(officeData, {{u"file"_s, up}}, done);
        QCOMPARE(error, QString());
        QVERIFY(result.value(u"written"_s).toBool());
        QVERIFY(settingssync::isFileName(result.value(u"name"_s).toString()));
        const QString hash = result.value(u"hash"_s).toString();
        QVERIFY(QFile::remove(up));
        office.sync->exportTool(officeData, {{u"file"_s, up}, {u"unless"_s, hash}}, done);
        QVERIFY(!result.value(u"written"_s).toBool());
        QVERIFY(!QFile::exists(up));
        office.sync->exportTool(officeData, {{u"file"_s, up}}, done);

        const QString down = homeData + u"/sync-in.json"_s;
        QVERIFY(QFile::copy(up, down));
        QTest::qWait(5);
        home.use();
        home.sync->mergeTool(homeData, {{u"files"_s, QJsonArray {down}}}, done);
        QCOMPARE(error, QString());
        // Home turned it on after the office had noted its settings.
        QCOMPARE(home.settings().theme, u"dark"_s);

        // Only files in the plugin's own folder.
        home.sync->mergeTool(homeData, {{u"files"_s, QJsonArray {up}}}, done);
        QVERIFY(!error.isEmpty());
        office.sync->exportTool(officeData, {{u"file"_s, dir.filePath(u"elsewhere.json"_s)}}, done);
        QVERIFY(!error.isEmpty());
        QVERIFY(!QFile::exists(dir.filePath(u"elsewhere.json"_s)));
        // Why the plugin's last try failed is on the settings page.
        office.use();
        office.sync->exportTool(officeData, {{u"file"_s, up}, {u"problem"_s, u"GitHub 令牌不对"_s}}, done);
        QCOMPARE(office.problem(), u"GitHub 令牌不对"_s);
    }
};

QTEST_MAIN(TestSettingsSync)
#include "tst_settingssync.moc"
