#include "BackupFiles.h"
#include "PluginStorage.h"
#include "TestJunction.h"
#include "Install.h"

#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace ws;
namespace storage = ws::pluginstorage;

class PluginStorageTest : public QObject {
    Q_OBJECT

    static void put(const QString& path, const QByteArray& bytes)
    {
        QVERIFY(QDir().mkpath(QFileInfo(path).path()));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
    }

private slots:
    void installMoveUpgradeRestore()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString data = tmp.filePath(u"profile"_s);
        const QString original = data + u"/plugins"_s;
        // The build and TEMP may be on different drives.
        QTemporaryDir dest(QCoreApplication::applicationDirPath() + u"/迁移-XXXXXX"_s);
        QVERIFY(dest.isValid());
        const QString target = dest.filePath(u"WinShun/plugins"_s);
        const QString source = tmp.filePath(u"package"_s);
        auto install = [&](const QByteArray& version) {
            put(source + u"/plugin.json"_s, QByteArray(R"({"manifest":1,"id":"test.move","name":"Move","version":"VERSION","commands":[{"id":"go","keyword":"go","run":{"folder":"C:\\"}}]})").replace("VERSION", version));
            auto c = plugin::install::inspect(source);
            QVERIFY(c && c->manifest);
            QString error;
            QVERIFY2(!plugin::install::place(*c, storage::folder(data), &error).isEmpty(), qPrintable(error));
        };
        install("1.0.0");
        const QString ini = tmp.filePath(u"WinShun.ini"_s);
        put(ini, "[Launcher]\nExplorerMenu=false\nUriProtocol=false\n");
        const QString pref = u"/test.move.data/test.ini"_s;
        put(original + pref, "[Prefs]\nvalue=42\n");
        put(original + u"/test.move.data/models/file"_s, QByteArray(3000000, 'm'));
        QCOMPARE(storage::check(data, target), storage::Result::Ok);
        QVERIFY(!QFileInfo::exists(target));
        const auto bytes = storage::size(original);
        QVERIFY(bytes >= 3000000);
        QElapsedTimer elapsed;
        elapsed.start();
        int percent = 0;
        QCOMPARE(storage::move(data, target, [&](int p) { percent = p; }), storage::Result::Ok);
        QCOMPARE(percent, 100);
        qInfo() << "plugin move" << bytes << "bytes in" << elapsed.elapsed() << "ms";
        QCOMPARE(storage::folder(data), target);
        QVERIFY(!QFileInfo::exists(original));
        install("2.0.0");
        const auto files = backupfiles::collect(ini, data);
        QVERIFY(files.contains({u"data/plugins/test.move.data/test.ini"_s, target + pref}));
        for (const auto& file : files)
            QVERIFY(!file.name.endsWith(storage::marker));
        const auto zip = backupfiles::pack(files, u"1"_s, QDateTime::currentDateTime());
        put(tmp.filePath(u"a.zip"_s), zip.zip);
        const QString stage = tmp.filePath(u"staged"_s);
        QVERIFY(backupfiles::unpack(tmp.filePath(u"a.zip"_s), stage).isEmpty());
        QVERIFY(QFile::remove(target + pref));
        QVERIFY(backupfiles::apply(stage, ini, data).isEmpty());
        QVERIFY(QFileInfo::exists(target + pref));
        QVERIFY(QDir().rename(target, target + u".offline"_s));
        QVERIFY(storage::folder(data).isEmpty());
        QVERIFY(QDir().rename(target + u".offline"_s, target));
        QCOMPARE(storage::move(data, original), storage::Result::Ok);
        QCOMPARE(storage::folder(data), original);
        QFile manifest(original + u"/test.move/plugin.json"_s);
        QVERIFY(manifest.open(QIODevice::ReadOnly));
        QVERIFY(manifest.readAll().contains("2.0.0"));
        QCOMPARE(QFileInfo(original + u"/test.move.data/models/file"_s).size(), 3000000);
        manifest.close();
        QVERIFY(plugin::install::remove(original, original, u"test.move"_s, false).isEmpty());
        QVERIFY(QFileInfo::exists(original + pref));
    }

    void refusesConflictsAndLinks()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString data = tmp.filePath(u"profile"_s);
        const QString source = data + u"/plugins"_s;
        const QString target = tmp.filePath(u"other/WinShun/plugins"_s);
        put(source + u"/keep"_s, "mine");
        put(target + u"/unrelated"_s, "other");
        QVERIFY(storage::move(data, target) != storage::Result::Ok);
        QVERIFY(storage::move(data, source + u"/WinShun/plugins"_s) != storage::Result::Ok);
        const QString safe = tmp.filePath(u"WinShun/plugins"_s);
        QFile busy(source + u"/keep"_s);
        QVERIFY(busy.open(QIODevice::ReadWrite));
        QCOMPARE(storage::move(data, safe), storage::Result::Copy);
        QVERIFY(!QFileInfo::exists(safe));
        busy.close();
        MadeLinks links;
        QVERIFY(makeJunction(links << (source + u"/link"_s), target));
        QVERIFY(storage::move(data, safe) != storage::Result::Ok);
        QCOMPARE(storage::folder(data), source);
        QVERIFY(QFileInfo::exists(source + u"/keep"_s));
        QVERIFY(QFileInfo::exists(target + u"/unrelated"_s));
    }
};

QTEST_GUILESS_MAIN(PluginStorageTest)
#include "tst_pluginstorage.moc"
