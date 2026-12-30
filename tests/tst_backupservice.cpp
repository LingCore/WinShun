// The backup service (src/app/Backup) as the cloud backup plugin uses it
// through Win顺's tools backup_export and backup_restore (GitHub #276): a
// backup made for it into a file, not made again while nothing changed, and
// a backup taken back (GitHub #502): checked and offered on the settings page,
// then the parts chosen staged for the restart, what there is now saved
// first, the plugins' passwords opened with the backup password. On a
// profile in a temporary folder and credentials of the test's own; the
// dialogs are not built in.

#include "Backup.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "Settings.h"
#include "platform/Shell.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <windows.h>
#include <wincred.h>

using namespace ws;
using namespace Qt::StringLiterals;

// What Backup's buttons use and this test does not (Shell.cpp is not built in).
namespace ws::shell {
void open(const QString&, bool, std::function<void(bool)>) {}
QString pickFile(HWND, const QString&, const std::vector<std::pair<QString, QString>>&) { return {}; }
QString pickSaveFile(HWND, const QString&, const QString&, const QString&, const QString&) { return {}; }
QString pickSaveFile(HWND, const QString&, const QString&, const std::vector<SaveFileFilter>&, int, const ShowSaveDialog&) { return {}; }
} // namespace ws::shell

namespace {

void writeFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(bytes);
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Every credential whose name starts with `root` (the test's own) removed.
void removeCredentials(const QString& root)
{
    const std::wstring filter = (root + u'*').toStdWString();
    DWORD count = 0;
    PCREDENTIALW* credentials = nullptr;
    if (!::CredEnumerateW(filter.c_str(), 0, &count, &credentials))
        return;
    QStringList names;
    for (DWORD i = 0; i < count; ++i)
        names.append(QString::fromWCharArray(credentials[i]->TargetName));
    ::CredFree(credentials);
    for (const QString& name : names) {
        if (name.startsWith(root))
            ::CredDeleteW(reinterpret_cast<LPCWSTR>(name.utf16()), CRED_TYPE_GENERIC, 0);
    }
}

const QStringList kAll {u"settings"_s, u"places"_s, u"favorites"_s, u"plugins"_s, u"secrets"_s};

} // namespace

class TestBackupService : public QObject {
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString m_root;

    Backup::Exported exported(Backup& backup, const QString& file, const QString& unless)
    {
        std::optional<Backup::Exported> result;
        backup.exportFor(file, unless, [&](const Backup::Exported& e) { result = e; });
        if (!QTest::qWaitFor([&] { return result.has_value(); }))
            return {u"no answer"_s};
        return *result;
    }

    struct Answer {
        QJsonObject result;
        QString error;
    };
    Answer tool(Backup& backup, bool restore, const QString& dataDir, const QJsonObject& arguments)
    {
        std::optional<Answer> answer;
        const auto done = [&](const QJsonObject& result, const QString& error) { answer = Answer {result, error}; };
        if (restore)
            backup.restoreTool(dataDir, arguments, u"云备份"_s, done);
        else
            backup.exportTool(dataDir, arguments, done);
        if (!QTest::qWaitFor([&] { return answer.has_value(); }))
            return {{}, u"no answer"_s};
        return *answer;
    }

    // The backup at `file` offered: what the settings page is shown.
    QVariantMap offered(Backup& backup, const QString& file)
    {
        std::optional<QString> answer;
        if (!backup.offer(file, QFileInfo(file).fileName(), [&](const QString& problem) { answer = problem; })
            || !QTest::qWaitFor([&] { return answer.has_value(); }) || !answer->isEmpty())
            return {};
        return backup.pending();
    }

    bool confirmed(Backup& backup, QSignalSpy& restart, const QStringList& parts, const QString& password = {})
    {
        const int before = restart.count();
        backup.confirmRestore(parts, password);
        return QTest::qWaitFor([&] { return !backup.busy(); }) && restart.count() == before + 1;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_tmp.isValid());
        QVERIFY(QDir(m_tmp.path()).mkpath(u"plugin.data"_s)); // as Win顺 makes a plugin's
        // The plugins' passwords and the backup password of the test's own,
        // never Win顺's.
        m_root = u"WinShunTest-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces) + u'/';
        backupsecrets::useRoot(m_root);
        Settings::useProfile(m_tmp.filePath(u"profile"_s));
        QVERIFY(QDir::fromNativeSeparators(Settings::filePath()).startsWith(QDir::fromNativeSeparators(m_tmp.path()), Qt::CaseInsensitive));
        writeFile(Settings::filePath(), "[Launcher]\nHotkey=Alt+Space\n[Backup]\nFolder=D:/mine\n");
        writeFile(Settings::dataDir() + u"/favorites.json"_s, "{\"favorites\":[]}");
    }

    void cleanupTestCase()
    {
        QVERIFY(m_root.startsWith(u"WinShunTest-"_s));
        removeCredentials(m_root);
    }

    void exportsForAPlugin()
    {
        Backup backup;
        QSignalSpy changed(&backup, &Backup::changed);
        const QString file = m_tmp.filePath(u"plugin.data/upload.zip"_s);
        QDir().mkpath(QFileInfo(file).path());

        const Backup::Exported first = exported(backup, file, {});
        QVERIFY2(first.problem.isEmpty(), qPrintable(first.problem));
        QVERIFY(first.written);
        QVERIFY(!first.hash.isEmpty());
        QVERIFY(first.when.isValid());
        QCOMPARE(backupfiles::hashOf(file), first.hash); // a backup of Win顺's
        // As 导出备份: without this computer's backup folder.
        const QString unpacked = m_tmp.filePath(u"unpacked"_s);
        QCOMPARE(backupfiles::unpack(file, unpacked), QString());
        const QByteArray ini = readFile(unpacked + u"/WinShun.ini"_s);
        QVERIFY(ini.contains("Alt+Space"));
        QVERIFY(!ini.contains("D:/mine"));

        // What the plugin has already: nothing is written.
        QVERIFY(QFile::remove(file));
        const Backup::Exported same = exported(backup, file, first.hash);
        QVERIFY(same.problem.isEmpty());
        QVERIFY(!same.written);
        QCOMPARE(same.hash, first.hash);
        QVERIFY(!QFile::exists(file));

        // Changed since: written, with another hash.
        writeFile(Settings::dataDir() + u"/favorites.json"_s, "{\"favorites\":[{\"path\":\"D:/work\"}]}");
        const Backup::Exported next = exported(backup, file, first.hash);
        QVERIFY(next.problem.isEmpty());
        QVERIFY(next.written);
        QVERIFY(next.hash != first.hash);
        QCOMPARE(backupfiles::hashOf(file), next.hash);

        // Nowhere to write it: said, not thrown away silently.
        const Backup::Exported nowhere = exported(backup, m_tmp.filePath(u"missing/folder/upload.zip"_s), {});
        QVERIFY(!nowhere.problem.isEmpty());
        QVERIFY(!nowhere.written);

        // The settings page hears nothing of it, and the folder gets no backup.
        QCOMPARE(changed.count(), 0);
        QVERIFY(!backup.busy());
        QVERIFY(!QFileInfo::exists(Settings::dataDir() + u"/backups"_s));
    }

    // Two computers backing up into one synced folder. Another's backup,
    // newer and unlike this one's, is no change here: nothing is written
    // again (it used to be, every half hour, each computer in turn, until
    // the older backups of both were gone).
    void writesOnlyWhenItsOwnChanged()
    {
        const QString folder = m_tmp.filePath(u"one-folder"_s);
        Backup backup;
        backup.setFolder(folder);
        const auto backedUp = [&] {
            backup.backUpNow();
            return QTest::qWaitFor([&] { return !backup.busy(); });
        };
        QVERIFY(backedUp());
        QCOMPARE(backupfiles::list(folder).size(), 1);
        const QString theirIni = m_tmp.filePath(u"office/WinShun.ini"_s);
        writeFile(theirIni, "[Launcher]\nHotkey=Ctrl+Space\n");
        const QDateTime later = QDateTime::currentDateTime().addSecs(60);
        const backupfiles::Packed theirs = backupfiles::pack(
            {{u"WinShun.ini"_s, theirIni}}, u"0.81.0"_s, later, false, {}, u"OFFICE-PC"_s);
        QCOMPARE(backupfiles::write(folder, theirs, later), QString());
        QVERIFY(backedUp());
        QCOMPARE(backupfiles::list(folder).size(), 2);
    }

    // What only remembers how something was last used (the screenshot's last
    // drawing tool and its colours, how large its settings window was left) is
    // no reason for another backup of every plugin (GitHub #728); a setting
    // beside it is. The files go into the backup as they are.
    void rememberedUseMakesNoNewBackup()
    {
        const QString folder = m_tmp.filePath(u"remembered"_s);
        const QString own = Settings::dataDir() + u"/plugins/winshun.capture.data/capture.ini"_s;
        const QString window = Settings::dataDir() + u"/plugins/winshun.capture.data/state.ini"_s;
        const auto cleanup = qScopeGuard([&] {
            QFile::remove(own);
            QFile::remove(window);
        });
        writeFile(own, "[Capture]\r\nLastTool=rect\r\nToolbarOrder=copy,save\r\n");
        Backup backup;
        backup.setFolder(folder);
        const auto backedUp = [&] {
            backup.backUpNow();
            return QTest::qWaitFor([&] { return !backup.busy(); });
        };
        QVERIFY(backedUp());
        QCOMPARE(backupfiles::list(folder).size(), 1);
        const QString upload = m_tmp.filePath(u"plugin.data/remembered.zip"_s);
        QDir().mkpath(QFileInfo(upload).path());
        const Backup::Exported uploaded = exported(backup, upload, {});
        QVERIFY(uploaded.written);

        writeFile(own, "[Capture]\r\nActivePinGroup=2\r\nAnnotateStyles=red\r\nLastTool=arrow\r\nToolbarOrder=copy,save\r\n");
        writeFile(window, "[SettingsWindow]\r\nMaximized=true\r\n");
        QVERIFY(backedUp());
        QCOMPARE(backupfiles::list(folder).size(), 1);
        QVERIFY(!exported(backup, upload, uploaded.hash).written); // the cloud's too

        writeFile(own, "[Capture]\r\nActivePinGroup=2\r\nAnnotateStyles=red\r\nLastTool=arrow\r\nToolbarOrder=save,copy\r\n");
        QVERIFY(backedUp());
        QCOMPARE(backupfiles::list(folder).size(), 2);
        const QString unpacked = m_tmp.filePath(u"remembered-unpacked"_s);
        QCOMPARE(backupfiles::unpack(backupfiles::list(folder).first().path, unpacked), QString());
        QVERIFY(readFile(unpacked + u"/data/plugins/winshun.capture.data/capture.ini"_s).contains("LastTool=arrow"));
        QVERIFY(readFile(unpacked + u"/data/plugins/winshun.capture.data/state.ini"_s).contains("Maximized=true"));
    }

    // backup_export and backup_restore as a plugin calls them: only files in
    // its own data folder, and the answers it reads.
    void toolsKeepToTheDataFolder()
    {
        Backup backup;
        QSignalSpy restart(&backup, &Backup::restartRequested);
        QSignalSpy offeredSpy(&backup, &Backup::restoreOffered);
        const QString dataDir = QDir::toNativeSeparators(m_tmp.filePath(u"tools.data"_s));
        QDir().mkpath(dataDir);
        const QString inside = dataDir + u"\\upload.zip"_s;

        const Answer made = tool(backup, false, dataDir, {{u"file"_s, inside}});
        QVERIFY2(made.error.isEmpty(), qPrintable(made.error));
        QCOMPARE(made.result.value(u"written"_s).toBool(), true);
        const QString hash = made.result.value(u"hash"_s).toString();
        QCOMPARE(backupfiles::hashOf(inside), hash);
        QVERIFY(QDateTime::fromString(made.result.value(u"when"_s).toString(), Qt::ISODate).isValid());
        const Answer again = tool(backup, false, dataDir, {{u"file"_s, inside}, {u"unless"_s, hash}});
        QCOMPARE(again.result.value(u"written"_s).toBool(true), false);
        QCOMPARE(again.result.value(u"hash"_s).toString(), hash);

        // Anywhere else: refused, nothing written and nothing read.
        const QString outside = QDir::toNativeSeparators(m_tmp.filePath(u"elsewhere.zip"_s));
        QVERIFY(QFile::copy(inside, outside));
        for (const QString& file : {outside, dataDir + u"\\..\\elsewhere.zip"_s, u"upload.zip"_s, QString(),
                 QDir::toNativeSeparators(m_tmp.filePath(u"tools.data2/upload.zip"_s))}) {
            const Answer no = tool(backup, false, dataDir, {{u"file"_s, file}});
            QVERIFY2(no.error.contains(u"data folder"_s), qPrintable(file));
            const Answer neither = tool(backup, true, dataDir, {{u"file"_s, file}});
            QVERIFY2(neither.error.contains(u"data folder"_s), qPrintable(file));
        }
        QVERIFY(!QFileInfo::exists(m_tmp.filePath(u"tools.data2"_s)));
        QCOMPARE(restart.count(), 0);

        // What is no backup: the reason, nothing offered.
        writeFile(dataDir + u"/junk.zip"_s, "junk");
        const Answer junk = tool(backup, true, dataDir, {{u"file"_s, dataDir + u"\\junk.zip"_s}});
        QVERIFY(!junk.error.isEmpty());
        QVERIFY(junk.result.isEmpty());
        QCOMPARE(offeredSpy.count(), 0);
        QVERIFY(backup.pending().isEmpty());

        // A backup of its own: offered on the settings page, named after the
        // plugin; nothing changes until the user says so.
        const Answer restored = tool(backup, true, dataDir, {{u"file"_s, inside}});
        QVERIFY2(restored.error.isEmpty(), qPrintable(restored.error));
        QCOMPARE(restored.result.value(u"pending"_s).toBool(), true);
        QCOMPARE(offeredSpy.count(), 1);
        QCOMPARE(backup.pending().value(u"from"_s).toString(), u"云备份"_s);
        QCOMPARE(restart.count(), 0);
        // The plugin removes its file once answered: the offer keeps its own copy.
        QVERIFY(QFile::remove(inside));
        QVERIFY(confirmed(backup, restart, kAll));
        QVERIFY(backup.pending().isEmpty());
        Backup::applyRestored(); // as the next start would; the next test starts clean
        QVERIFY(QDir(Settings::dataDir() + u"/backups"_s).removeRecursively());
    }

    void restoresAChosenFile()
    {
        Backup backup;
        QSignalSpy restart(&backup, &Backup::restartRequested);
        const QString file = m_tmp.filePath(u"plugin.data/restore.zip"_s);
        QVERIFY(exported(backup, file, {}).written);

        // Not a backup: said, nothing offered or staged.
        const QString junk = m_tmp.filePath(u"plugin.data/junk.zip"_s);
        writeFile(junk, "not a zip");
        std::optional<QString> answer;
        QVERIFY(backup.offer(junk, u"junk.zip"_s, [&](const QString& problem) { answer = problem; }));
        // One at a time.
        QVERIFY(!backup.offer(file, u"restore.zip"_s, [](const QString&) { QFAIL("the second one must not run"); }));
        QVERIFY(QTest::qWaitFor([&] { return answer.has_value(); }));
        QVERIFY(!answer->isEmpty());
        QVERIFY(backup.pending().isEmpty());
        QVERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore.pending"_s));

        // The settings changed after the backup; the backup brings the old ones back.
        writeFile(Settings::filePath(), "[Launcher]\nHotkey=Ctrl+Space\n[Backup]\nFolder=D:/mine\n");
        const QVariantMap pending = offered(backup, file);
        QVERIFY(!pending.isEmpty());
        QCOMPARE(pending.value(u"from"_s).toString(), u"restore.zip"_s);
        QCOMPARE(pending.value(u"computer"_s).toString(), backupfiles::computerName());
        QCOMPARE(pending.value(u"thisComputer"_s).toBool(), true);
        QCOMPARE(pending.value(u"parts"_s).toStringList(), (QStringList {u"settings"_s, u"places"_s, u"favorites"_s}));
        QVERIFY(pending.value(u"when"_s).toDateTime().isValid());
        QCOMPARE(pending.value(u"version"_s).toString(), QCoreApplication::applicationVersion());

        // Nothing chosen: said, nothing done.
        backup.confirmRestore({}, {});
        QVERIFY(!backup.pending().value(u"problem"_s).toString().isEmpty());
        QCOMPARE(restart.count(), 0);

        QVERIFY(confirmed(backup, restart, kAll));
        // What there was is kept on this computer first.
        const QList<backupfiles::Found> kept = backupfiles::list(Settings::dataDir() + u"/backups"_s);
        QCOMPARE(kept.size(), 1);
        // Put in place by the next start, the locations of this computer kept.
        QVERIFY(QFileInfo(Settings::dataDir() + u"/restore"_s).isDir());
        QVERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore.pending"_s));
        Backup::applyRestored();
        const QByteArray now = readFile(Settings::filePath());
        QVERIFY2(now.contains("Alt+Space"), now.constData());
        QVERIFY2(now.contains("D:/mine") || now.contains("D:\\mine"), now.constData());
        QVERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore"_s));
        QVERIFY(QDir(Settings::dataDir() + u"/backups"_s).removeRecursively());
    }

    // Some parts only; one let go; one never confirmed is gone at the next start.
    void restoresThePartsChosen()
    {
        Backup backup;
        QSignalSpy restart(&backup, &Backup::restartRequested);
        const QString file = m_tmp.filePath(u"plugin.data/parts.zip"_s);
        writeFile(Settings::dataDir() + u"/favorites.json"_s, "{\"favorites\":[\"from the backup\"]}");
        QVERIFY(exported(backup, file, {}).written);
        writeFile(Settings::filePath(), "[Launcher]\nHotkey=Ctrl+Space\n");
        writeFile(Settings::dataDir() + u"/favorites.json"_s, "{\"favorites\":[\"now\"]}");

        QVERIFY(!offered(backup, file).isEmpty());
        backup.cancelRestore();
        QVERIFY(backup.pending().isEmpty());
        QTRY_VERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore.pending"_s));

        QVERIFY(!offered(backup, file).isEmpty());
        Backup::applyRestored(); // a restart before the word: let go
        QVERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore.pending"_s));
        backup.confirmRestore(kAll, {});
        QVERIFY(QTest::qWaitFor([&] { return !backup.busy(); }));
        QCOMPARE(restart.count(), 0);
        QVERIFY(!backup.pending().value(u"problem"_s).toString().isEmpty());

        QVERIFY(!offered(backup, file).isEmpty());
        QVERIFY(confirmed(backup, restart, {u"favorites"_s}));
        Backup::applyRestored();
        QVERIFY(readFile(Settings::filePath()).contains("Ctrl+Space"));
        QCOMPARE(readFile(Settings::dataDir() + u"/favorites.json"_s), QByteArray("{\"favorites\":[\"from the backup\"]}"));
        QVERIFY(QDir(Settings::dataDir() + u"/backups"_s).removeRecursively());
    }

    // The plugins' passwords: in every backup once a backup password is set,
    // sealed; back only with it (this computer's opens its own backups).
    void restoresThePasswordsWithTheBackupPassword()
    {
        QCOMPARE(backupsecrets::write({{u"me.notes/token"_s, u"before"_s}}), QString());
        Backup backup;
        QSignalSpy restart(&backup, &Backup::restartRequested);
        QSignalSpy sealing(&backup, &Backup::sealingChanged);
        QVERIFY(!backup.sealing());
        QVERIFY(!backup.setPassword(u"short"_s).isEmpty());
        QCOMPARE(backup.setPassword(u"correct horse"_s), QString());
        QVERIFY(backup.sealing());
        QCOMPARE(sealing.count(), 1);

        const QString file = m_tmp.filePath(u"plugin.data/sealed.zip"_s);
        const Backup::Exported first = exported(backup, file, {});
        QVERIFY(first.written);
        QVERIFY(!readFile(file).contains("before"));
        QCOMPARE(exported(backup, file, first.hash).written, false); // the same, sealed the same
        QCOMPARE(backupsecrets::write({{u"me.notes/token"_s, u"after"_s}}), QString());

        // This computer's backup password opens it: nothing to type.
        QVariantMap pending = offered(backup, file);
        QVERIFY(pending.value(u"parts"_s).toStringList().contains(u"secrets"_s));
        QCOMPARE(pending.value(u"unlocked"_s).toBool(), true);
        backup.cancelRestore();
        QTRY_VERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore.pending"_s));

        // Another computer's (none here): the password is asked, a wrong one changes nothing.
        QCOMPARE(backup.setPassword(QString()), QString());
        QVERIFY(!backup.sealing());
        pending = offered(backup, file);
        QCOMPARE(pending.value(u"unlocked"_s).toBool(), false);
        backup.confirmRestore(kAll, u"battery staple"_s);
        QVERIFY(QTest::qWaitFor([&] { return !backup.busy(); }));
        QCOMPARE(restart.count(), 0);
        QVERIFY(!backup.pending().value(u"problem"_s).toString().isEmpty());
        QCOMPARE(backupsecrets::read().value(u"me.notes/token"_s), u"after"_s);
        QVERIFY(!QFileInfo::exists(Settings::dataDir() + u"/restore"_s));

        // The right one: back as they were.
        QVERIFY(confirmed(backup, restart, {u"secrets"_s}, u"correct horse"_s));
        QCOMPARE(backupsecrets::read().value(u"me.notes/token"_s), u"before"_s);
        Backup::applyRestored();
        QVERIFY(QDir(Settings::dataDir() + u"/backups"_s).removeRecursively());
    }

    void cloudStateDefaultsAndUpdates()
    {
        Backup backup;
        QVERIFY(backup.cloud().contains(u"installed"_s));
        QCOMPARE(backup.cloud().value(u"installed"_s, true).toBool(), false);
        QCOMPARE(backup.cloud().value(u"enabled"_s, true).toBool(), false);
        QCOMPARE(backup.cloud().value(u"ready"_s, true).toBool(), false);

        QSignalSpy spy(&backup, &Backup::cloudChanged);
        backup.setCloud(backup.cloud());
        QCOMPARE(spy.count(), 0);

        const QVariantMap configured {{u"installed"_s, true}, {u"enabled"_s, true}, {u"ready"_s, true}};
        backup.setCloud(configured);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(backup.cloud(), configured);

        backup.setCloud(configured);
        QCOMPARE(spy.count(), 1);
    }

    // Export omits official plugin binaries (even >16 MB DLLs) and records
    // their IDs; restoring with the plugins part stages restore-plugins.json.
    void exportsOfficialPluginsAsIdsAndStagesPendingRestore()
    {
        const QString mediaDir = Settings::dataDir() + u"/plugins/winshun.media"_s;
        const QString mediaData = Settings::dataDir() + u"/plugins/winshun.media.data"_s;
        const auto cleanup = qScopeGuard([&] {
            QDir(mediaDir).removeRecursively();
            QDir(mediaData).removeRecursively();
            QFile::remove(Settings::dataDir() + u"/restore-plugins.json"_s);
            QDir(Settings::dataDir() + u"/backups"_s).removeRecursively();
        });
        writeFile(mediaDir + u"/plugin.json"_s, "{\"id\":\"winshun.media\"}");
        writeFile(mediaDir + u"/avcodec-62.dll"_s, QByteArray(1024 * 128, 'A'));
        writeFile(mediaData + u"/media.ini"_s, "[Media]\nAutoPlay=true\n");

        Backup backup;
        QSignalSpy restart(&backup, &Backup::restartRequested);
        const QString file = m_tmp.filePath(u"plugin.data/slim.zip"_s);
        const Backup::Exported made = exported(backup, file, {});
        QVERIFY2(made.problem.isEmpty(), qPrintable(made.problem));
        QVERIFY(made.written);
        QVERIFY(QFileInfo(file).size() < 32 * 1024);

        const QVariantMap pending = offered(backup, file);
        QVERIFY(pending.value(u"parts"_s).toStringList().contains(u"plugins"_s));
        QVERIFY(confirmed(backup, restart, kAll));
        Backup::applyRestored();
        QCOMPARE(backupfiles::pendingLibraryPlugins(Settings::dataDir()), (QStringList {u"winshun.media"_s}));
    }
};

QTEST_MAIN(TestBackupService)
#include "tst_backupservice.moc"
