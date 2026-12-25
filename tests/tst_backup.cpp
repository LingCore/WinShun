#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "TestJunction.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QUuid>

#include <memory>

#include <miniz.h>
#include <windows.h>
#include <wincred.h>

using namespace Qt::StringLiterals;
using namespace ws::backupfiles;
namespace secrets = ws::backupsecrets;

namespace {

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

void writeFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(bytes);
}

QByteArray readFile(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QStringList names(const QList<File>& files)
{
    QStringList out;
    for (const File& f : files)
        out << f.name;
    return out;
}

// A zip of these entries, written as given.
void writeZip(const QString& path, const QList<std::pair<QByteArray, QByteArray>>& entries)
{
    mz_zip_archive zip {};
    QVERIFY(mz_zip_writer_init_heap(&zip, 0, 0));
    for (const auto& [name, bytes] : entries)
        QVERIFY(mz_zip_writer_add_mem(&zip, name.constData(), bytes.constData(), static_cast<size_t>(bytes.size()), 0));
    void* buffer = nullptr;
    size_t size = 0;
    QVERIFY(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
    mz_zip_writer_end(&zip);
    writeFile(path, QByteArray(static_cast<const char*>(buffer), static_cast<qsizetype>(size)));
    mz_free(buffer);
}

QByteArray manifestFor(const QList<std::pair<QByteArray, QByteArray>>& entries, int format = 1)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto& [name, bytes] : entries) {
        hash.addData(name);
        hash.addData(QByteArrayView("\0", 1));
        hash.addData(bytes);
        hash.addData(QByteArrayView("\0", 1));
    }
    return QJsonDocument(QJsonObject {{u"app"_s, u"WinShun"_s}, {u"format"_s, format},
                             {u"hash"_s, QString::fromLatin1(hash.result().toHex())}})
        .toJson();
}

} // namespace

class TestBackup : public QObject {
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString m_ini;
    QString m_data;

private slots:
    void init()
    {
        QVERIFY(m_tmp.isValid());
        m_ini = m_tmp.filePath(u"roaming/WinShun.ini"_s);
        m_data = m_tmp.filePath(u"local"_s);
        QDir(m_tmp.path()).removeRecursively();
        QDir().mkpath(m_tmp.path());
        writeFile(m_ini, "[Launcher]\nHotkey=Alt+Space\n");
        writeFile(m_data + u"/favorites.json"_s, "{\"favorites\":[]}");
        writeFile(m_data + u"/dialog-pins.txt"_s, "D:\\work\n");
        writeFile(m_data + u"/history.txt"_s, "private");
        writeFile(m_data + u"/index.bin"_s, "index");
        writeFile(m_data + u"/clipboard/clipboard.db"_s, "clips");
        writeFile(m_data + u"/icons/web/github.com.png"_s, "fetched");
        writeFile(m_data + u"/icons/web/custom/mine.png"_s, "chosen");
        writeFile(m_data + u"/plugins/me.notes/plugin.json"_s, "{}");
        writeFile(m_data + u"/plugins/me.notes/run.log"_s, "log");
        writeFile(m_data + u"/plugins/winshun.semantic.data/seg-1.bin"_s, "cache");
        QFile big(m_data + u"/plugins/me.notes/huge.bin"_s);
        QVERIFY(big.open(QIODevice::WriteOnly));
        QVERIFY(big.resize(kMaxFileBytes + 1));
    }

    // Settings, favorites, pins, chosen pictures and added plugins; no
    // indexes, histories, fetched icons, logs, caches or huge files.
    void collectsTheSettings()
    {
        QCOMPARE(names(collect(m_ini, m_data)),
            (QStringList {u"WinShun.ini"_s, u"data/dialog-pins.txt"_s, u"data/favorites.json"_s,
                u"data/icons/web/custom/mine.png"_s, u"data/plugins/me.notes/plugin.json"_s}));
    }

    // A plugin's own settings, the .ini files directly in its data folder
    // (the screenshot's capture.ini: its keys, its toolbar's buttons; GitHub
    // #586: a new computer had none of them). Nothing else of that folder:
    // what it made, its caches, what says which device this is.
    void holdsThePluginsOwnSettings()
    {
        const QString captureIni = m_data + u"/plugins/winshun.capture.data/capture.ini"_s;
        const QByteArray own = "[Capture]\nToolbarOrder=copy,save\n";
        writeFile(captureIni, own);
        writeFile(m_data + u"/plugins/winshun.capture.data/capture-history/1.png"_s, "picture");
        writeFile(m_data + u"/plugins/winshun.capture.data/out/notes.ini"_s, "not its settings");
        writeFile(m_data + u"/plugins/winshun.sync.data/identity.json"_s, "this device");
        QCOMPARE(names(collect(m_ini, m_data)),
            (QStringList {u"WinShun.ini"_s, u"data/dialog-pins.txt"_s, u"data/favorites.json"_s,
                u"data/icons/web/custom/mine.png"_s, u"data/plugins/me.notes/plugin.json"_s,
                u"data/plugins/winshun.capture.data/capture.ini"_s}));

        const QDateTime when(QDate(2026, 12, 7), QTime(17, 0));
        const QString archive = m_tmp.filePath(u"with-plugin-settings.zip"_s);
        QCOMPARE(exportTo(archive, pack(collect(m_ini, m_data), u"0.73.0"_s, when)), QString());
        const QString staged = m_tmp.filePath(u"plugin-settings-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        // Format 3: a Win顺 that does not know these files says "update", not "damaged".
        QCOMPARE(QJsonDocument::fromJson(readFile(staged + u"/backup.json"_s)).object().value(u"format"_s).toInt(), 3);
        QVERIFY(describe(staged).parts.testFlag(Part::Plugins));

        // Restored without the plugins' part: as it is now. With it: as the backup has it.
        const QByteArray changed = "[Capture]\nToolbarOrder=save\n";
        writeFile(captureIni, changed);
        QCOMPARE(choose(staged, Part::Settings | Part::Favorites), QString());
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QCOMPARE(readFile(captureIni), changed);
        QCOMPARE(unpack(archive, staged), QString());
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QCOMPARE(readFile(captureIni), own);
        QCOMPARE(readFile(m_data + u"/plugins/winshun.capture.data/capture-history/1.png"_s), QByteArray("picture"));

        // Nothing else of a plugin's data folder is taken from a zip either.
        for (const QByteArray name : {"data/plugins/winshun.capture.data/out/notes.ini", "data/plugins/winshun.sync.data/identity.json"}) {
            const QList<std::pair<QByteArray, QByteArray>> entries {{"WinShun.ini", readFile(m_ini)}, {name, "x"}};
            writeZip(archive, {{"backup.json", manifestFor(entries, 3)}, entries[0], entries[1]});
            QVERIFY2(!unpack(archive, staged).isEmpty(), name.constData());
        }
    }

    // For another computer: what a plugin's settings keep of this one (the
    // PrtScn setting Windows had before the screenshot took the key) stays
    // behind, and the other computer's own is kept.
    void pluginSettingsLeaveThisComputersBehind()
    {
        const QString captureIni = m_data + u"/plugins/winshun.capture.data/capture.ini"_s;
        writeFile(captureIni, "[Capture]\nToolbarOrder=copy,save\nPrintScreenBefore=old-windows\n");
        writeFile(m_data + u"/plugins/me.notes.data/notes.ini"_s, "not an ini at all: {\n");
        const QByteArray before = readFile(captureIni);
        const QString archive = m_tmp.filePath(u"plugin-transfer.zip"_s);
        QCOMPARE(exportTo(archive, pack(collect(m_ini, m_data), u"0.73.0"_s, QDateTime::currentDateTime(), true)), QString());
        QCOMPARE(readFile(captureIni), before); // exporting never edits the source
        const QString staged = m_tmp.filePath(u"plugin-transfer-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        {
            QSettings exported(staged + u"/data/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
            QVERIFY(!exported.contains(u"Capture/PrintScreenBefore"_s));
            QCOMPARE(exported.value(u"Capture/ToolbarOrder"_s).toStringList(), (QStringList {u"copy"_s, u"save"_s}));
        }
        const QString target = m_tmp.filePath(u"new-pc/WinShun.ini"_s);
        const QString data = m_tmp.filePath(u"new-pc/data"_s);
        writeFile(target, "[Launcher]\nHotkey=Ctrl+Space\n");
        writeFile(data + u"/plugins/winshun.capture.data/capture.ini"_s, "[Capture]\nToolbarOrder=pin\nPrintScreenBefore=new-windows\n");
        QCOMPARE(apply(staged, target, data), QString());
        QSettings migrated(data + u"/plugins/winshun.capture.data/capture.ini"_s, QSettings::IniFormat);
        QCOMPARE(migrated.value(u"Capture/ToolbarOrder"_s).toStringList(), (QStringList {u"copy"_s, u"save"_s}));
        QCOMPARE(migrated.value(u"Capture/PrintScreenBefore"_s).toString(), u"new-windows"_s);
        // A file that keeps nothing of the computer goes as it is, whatever is in it.
        QCOMPARE(readFile(data + u"/plugins/me.notes.data/notes.ini"_s), QByteArray("not an ini at all: {\n"));
    }

    void sameFilesSameHash()
    {
        const QDateTime t1(QDate(2026, 10, 13), QTime(19, 47, 0));
        const Packed a = pack(collect(m_ini, m_data), u"0.7.3"_s, t1);
        const Packed b = pack(collect(m_ini, m_data), u"0.7.4"_s, t1.addSecs(60));
        QVERIFY(!a.zip.isEmpty());
        QCOMPARE(a.hash, b.hash);
        writeFile(m_data + u"/history.txt"_s, "changed: not in a backup");
        QCOMPARE(pack(collect(m_ini, m_data), u"0.7.3"_s, t1).hash, a.hash);
        writeFile(m_data + u"/favorites.json"_s, "{\"favorites\":[1]}");
        QVERIFY(pack(collect(m_ini, m_data), u"0.7.3"_s, t1).hash != a.hash);
    }

    void keepsTheNewest()
    {
        const QString folder = m_tmp.filePath(u"backups"_s);
        const QDateTime start(QDate(2026, 10, 13), QTime(8, 0, 0));
        Packed packed = pack(collect(m_ini, m_data), u"0.7.3"_s, start);
        for (int i = 0; i < kKept + 2; ++i)
            QCOMPARE(write(folder, packed, start.addSecs(i * 3600)), QString());
        writeFile(folder + u"/WinShun-2026-10-13-070000.zip.part"_s, "cut short");
        writeFile(folder + u"/notes.txt"_s, "the user's");
        QCOMPARE(write(folder, packed, start.addSecs((kKept + 2) * 3600)), QString());
        const QList<Found> found = list(folder);
        QCOMPARE(found.size(), kKept);
        QCOMPARE(found.first().when, start.addSecs((kKept + 2) * 3600));
        QCOMPARE(found.last().when, start.addSecs(3 * 3600));
        QCOMPARE(QFileInfo(found.first().path).fileName(), u"WinShun-2026-10-13-200000.zip"_s);
        QCOMPARE(hashOf(found.first().path), packed.hash);
        QVERIFY(!QFile::exists(folder + u"/WinShun-2026-10-13-070000.zip.part"_s));
        QVERIFY(QFile::exists(folder + u"/notes.txt"_s));
    }

    // 保留几份, and a burst of changes (GitHub #728): of three backups within
    // an hour the middle one goes, so a few kept copies reach back further
    // than the last few minutes. One the user asked for (立即备份) stays.
    void keepsWhatIsAsked()
    {
        const QDateTime start(QDate(2026, 10, 13), QTime(10, 0, 0));
        const QList<File> files = collect(m_ini, m_data);
        const Packed automatic = pack(files, u"0.7.3"_s, start);
        const Packed byHand = pack(files, u"0.7.3"_s, start, false, {}, {}, true);
        const auto times = [](const QString& folder) {
            QStringList out;
            for (const Found& found : list(folder))
                out.prepend(found.when.toString(u"HH:mm"_s));
            return out.join(u' ');
        };

        const QString three = m_tmp.filePath(u"three"_s);
        for (int hour = 0; hour < 5; ++hour)
            QCOMPARE(write(three, automatic, start.addSecs(hour * 3600), {.keep = 3, .coalesce = true}), QString());
        QCOMPARE(times(three), u"12:00 13:00 14:00"_s);

        const QString burst = m_tmp.filePath(u"burst"_s);
        const auto at = [&](int minutes, const Packed& packed) {
            return write(burst, packed, start.addSecs(minutes * 60), {.keep = 10, .coalesce = true});
        };
        for (const int minutes : {0, 5, 10, 15})
            QCOMPARE(at(minutes, automatic), QString());
        QCOMPARE(times(burst), u"10:00 10:15"_s);
        QCOMPARE(at(65, automatic), QString()); // an hour after the first: the last of that hour stays
        QCOMPARE(times(burst), u"10:00 10:15 11:05"_s);
        QCOMPARE(at(70, byHand), QString()); // 10:15, 11:05, 11:10 are within an hour
        QCOMPARE(times(burst), u"10:00 10:15 11:10"_s);
        QCOMPARE(at(74, automatic), QString()); // the one asked for stays in the middle
        QCOMPARE(times(burst), u"10:00 10:15 11:10 11:14"_s);

        // The safety copies made before a restore are not thinned out.
        const QString safety = m_tmp.filePath(u"safety"_s);
        for (const int minutes : {0, 5, 10})
            QCOMPARE(write(safety, automatic, start.addSecs(minutes * 60)), QString());
        QCOMPARE(times(safety), u"10:00 10:05 10:10"_s);
    }

    // Two computers backing up into one synced folder: each keeps its own
    // newest, and one writing often does not push the other's out.
    void keepsEachComputersOwn()
    {
        const QString folder = m_tmp.filePath(u"shared"_s);
        const QDateTime start(QDate(2026, 10, 14), QTime(8, 0, 0));
        const QList<File> files = collect(m_ini, m_data);
        const Packed other = pack(files, u"0.7.3"_s, start, false, {}, u"OFFICE-PC"_s);
        for (int i = 0; i < 3; ++i)
            QCOMPARE(write(folder, other, start.addSecs(i * 60)), QString());
        const Packed mine = pack(files, u"0.7.3"_s, start);
        for (int i = 0; i < kKept + 2; ++i)
            QCOMPARE(write(folder, mine, start.addSecs(3600 + i * 60)), QString());
        int others = 0;
        int own = 0;
        for (const Found& found : list(folder))
            (computerOf(found.path) == u"OFFICE-PC" ? others : own) += 1;
        QCOMPARE(others, 3);
        QCOMPARE(own, kKept);
        const std::optional<Found> newest = newestOf(folder, u"OFFICE-PC"_s);
        QVERIFY(newest.has_value());
        QCOMPARE(newest->when, start.addSecs(120));
        QVERIFY(!newestOf(folder, u"NOWHERE"_s).has_value());
    }

    void restores()
    {
        const QString folder = m_tmp.filePath(u"backups"_s);
        const QDateTime when(QDate(2026, 10, 13), QTime(19, 47, 0));
        QCOMPARE(write(folder, pack(collect(m_ini, m_data), u"0.7.3"_s, when), when), QString());
        // Changed since, and something new.
        writeFile(m_ini, "[Launcher]\nHotkey=Ctrl+Space\n");
        writeFile(m_data + u"/favorites.json"_s, "{\"favorites\":[1]}");
        writeFile(m_data + u"/plugins/me.later/plugin.json"_s, "{}");

        const QString staged = m_data + u"/restore"_s;
        QCOMPARE(unpack(list(folder).first().path, staged), QString());
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QCOMPARE(readFile(m_ini), QByteArray("[Launcher]\nHotkey=Alt+Space\n"));
        QCOMPARE(readFile(m_data + u"/favorites.json"_s), QByteArray("{\"favorites\":[]}"));
        QCOMPARE(readFile(m_data + u"/icons/web/custom/mine.png"_s), QByteArray("chosen"));
        QVERIFY(QFile::exists(m_data + u"/plugins/me.later/plugin.json"_s)); // what the backup lacks stays
        QCOMPARE(readFile(m_data + u"/index.bin"_s), QByteArray("index"));
        QVERIFY(!QFileInfo::exists(staged));
    }

    // Windows refuses to replace a file something else has open for a moment
    // (the antivirus reading what was just written): waited for, not given up.
    void waitsForAFileBrieflyHeld()
    {
        const QString folder = m_tmp.filePath(u"backups"_s);
        const QDateTime when(QDate(2026, 10, 13), QTime(19, 47, 0));
        QCOMPARE(write(folder, pack(collect(m_ini, m_data), u"0.7.3"_s, when), when), QString());
        writeFile(m_ini, "[Launcher]\nHotkey=Ctrl+Space\n");
        const QString staged = m_data + u"/restore"_s;
        QCOMPARE(unpack(list(folder).first().path, staged), QString());
        // Readable, but not to be replaced or deleted while this is open.
        const HANDLE held = ::CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(m_ini).utf16()), GENERIC_READ,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(held != INVALID_HANDLE_VALUE);
        const std::unique_ptr<QThread> release(QThread::create([held] {
            QThread::msleep(300);
            ::CloseHandle(held);
        }));
        release->start();
        const QString problem = apply(staged, m_ini, m_data);
        QVERIFY(release->wait());
        QCOMPARE(problem, QString());
        QCOMPARE(readFile(m_ini), QByteArray("[Launcher]\nHotkey=Alt+Space\n"));
    }

    void refusesOthers()
    {
        const QByteArray manifest = "{\"app\":\"WinShun\",\"format\":1}";
        const QString staged = m_tmp.filePath(u"staged"_s);
        const QString zip = m_tmp.filePath(u"x.zip"_s);
        writeZip(zip, {{"WinShun.ini", "x"}});
        QVERIFY(!unpack(zip, staged).isEmpty()); // no backup.json: not ours
        writeZip(zip, {{"backup.json", manifest}, {"data/../../evil.txt", "x"}});
        QVERIFY(!unpack(zip, staged).isEmpty());
        writeZip(zip, {{"backup.json", manifest}, {"data/C:/evil.txt", "x"}});
        QVERIFY(!unpack(zip, staged).isEmpty());
        QVERIFY(!QFile::exists(m_tmp.filePath(u"evil.txt"_s)));
        // Only the payload written by our format is accepted.
        writeZip(zip, {{"backup.json", manifest}, {"data/favorites.json", "f"}, {"other/x.txt", "x"}});
        QVERIFY(!unpack(zip, staged).isEmpty());
        QVERIFY(!QFile::exists(staged + u"/other/x.txt"_s));
        writeFile(zip, "not a zip");
        QVERIFY(!unpack(zip, staged).isEmpty());
    }

    void exportsWithoutPruning()
    {
        const QString folder = m_tmp.filePath(u"exports"_s);
        const QDateTime when(QDate(2026, 10, 25), QTime(22, 5));
        for (int i = 0; i < kKept + 2; ++i)
            writeFile(QDir(folder).filePath(fileName(when.addSecs(i))), "user's archive");
        const QString path = QDir(folder).filePath(u"我的换机设置.zip"_s);
        const Packed packed = pack(collect(m_ini, m_data), u"0.13.0"_s, when, true);
        QCOMPARE(exportTo(path, packed), QString());
        QCOMPARE(list(folder).size(), kKept + 2); // exports do not rotate this folder
        QCOMPARE(hashOf(path), packed.hash);
        QCOMPARE(unpack(path, m_tmp.filePath(u"check-export"_s)), QString());
        const QByteArray before = readFile(path);
        QVERIFY(!exportTo(path, {}).isEmpty());
        QCOMPARE(readFile(path), before);
    }

    void preservesBackupsWrittenInTheSameSecond()
    {
        const QString folder = m_tmp.filePath(u"same-second"_s);
        const QDateTime when(QDate(2026, 10, 25), QTime(22, 5));
        const Packed first = pack(collect(m_ini, m_data), u"0.13.0"_s, when);
        QCOMPARE(write(folder, first, when), QString());
        writeFile(m_ini, "[Launcher]\nHotkey=Ctrl+Space\n");
        const Packed second = pack(collect(m_ini, m_data), u"0.13.0"_s, when);
        QCOMPARE(write(folder, second, when), QString());
        QCOMPARE(list(folder).size(), 2);
        QCOMPARE(hashOf(QDir(folder).filePath(fileName(when))), first.hash);
        QCOMPARE(hashOf(list(folder).first().path), second.hash);
    }

    void readsExistingVersionOneBackups()
    {
        const QString archive = m_tmp.filePath(u"old-format.zip"_s);
        const QByteArray original = readFile(m_ini);
        const QList<std::pair<QByteArray, QByteArray>> entries {{"WinShun.ini", original}};
        // Original v1 manifest: no portable flag, and no new fields needed.
        writeZip(archive, {{"backup.json", manifestFor(entries)}, entries.first()});
        const QString staged = m_tmp.filePath(u"old-stage"_s);
        QCOMPARE(unpack(archive, staged), QString());
        writeFile(m_ini, "[Launcher]\nHotkey=Changed\n");
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QCOMPARE(readFile(m_ini), original);
    }

    void migratesToAnotherProfile()
    {
        {
            QSettings source(m_ini, QSettings::IniFormat);
            source.setValue(u"Backup/Folder"_s, u"Z:/old-sync"_s);
            source.setValue(u"Index/Folder"_s, u"Z:/old-index"_s);
            source.setValue(u"Index/Drives"_s, QStringList {u"Z:"_s});
            source.setValue(u"Launcher/FolderMenuOpusBefore"_s, u"old-opus"_s);
            source.setValue(u"Capture/PrintScreenBefore"_s, u"old-windows"_s);
            source.setValue(u"Appearance/UiSize"_s, u"roomy"_s);
            source.setValue(u"Index/Folders"_s, QStringList {u"D:/Projects"_s});
            source.setValue(u"Plugin/me.notes/Setting.endpoint"_s, u"my-server"_s);
            source.sync();
        }
        const QByteArray sourceBefore = readFile(m_ini);
        const QString archive = m_tmp.filePath(u"transfer.zip"_s);
        const Packed packed = pack(collect(m_ini, m_data), u"0.13.0"_s, QDateTime::currentDateTime(), true);
        QCOMPARE(exportTo(archive, packed), QString());
        QCOMPARE(readFile(m_ini), sourceBefore); // exporting never edits the source
        const QString staged = m_tmp.filePath(u"import"_s);
        QCOMPARE(unpack(archive, staged), QString());
        {
            QSettings exported(staged + u"/WinShun.ini"_s, QSettings::IniFormat);
            QVERIFY(!exported.contains(u"Backup/Folder"_s));
            QVERIFY(!exported.contains(u"Index/Folder"_s));
            QVERIFY(!exported.contains(u"Index/Drives"_s));
            QCOMPARE(exported.value(u"Appearance/UiSize"_s).toString(), u"roomy"_s);
        }
        const QString target = m_tmp.filePath(u"new-pc/WinShun.ini"_s);
        const QString data = m_tmp.filePath(u"new-pc/data"_s);
        writeFile(target, "[Launcher]\nHotkey=Ctrl+Space\n");
        {
            QSettings current(target, QSettings::IniFormat);
            current.setValue(u"Backup/Folder"_s, u"C:/new-sync"_s);
            current.setValue(u"Index/Folder"_s, u"C:/new-index"_s);
            current.setValue(u"Index/Drives"_s, QStringList {u"C:"_s});
            current.setValue(u"Launcher/FolderMenuOpusBefore"_s, u"new-opus"_s);
            current.setValue(u"Capture/PrintScreenBefore"_s, u"new-windows"_s);
            current.sync();
        }
        QCOMPARE(apply(staged, target, data), QString());
        QSettings migrated(target, QSettings::IniFormat);
        QCOMPARE(migrated.value(u"Launcher/Hotkey"_s).toString(), u"Alt+Space"_s);
        QCOMPARE(migrated.value(u"Appearance/UiSize"_s).toString(), u"roomy"_s);
        QCOMPARE(migrated.value(u"Plugin/me.notes/Setting.endpoint"_s).toString(), u"my-server"_s);
        QCOMPARE(migrated.value(u"Index/Folders"_s).toStringList(), QStringList {u"D:/Projects"_s});
        QCOMPARE(migrated.value(u"Backup/Folder"_s).toString(), u"C:/new-sync"_s);
        QCOMPARE(migrated.value(u"Index/Folder"_s).toString(), u"C:/new-index"_s);
        QCOMPARE(migrated.value(u"Index/Drives"_s).toStringList(), QStringList {u"C:"_s});
        QCOMPARE(migrated.value(u"Launcher/FolderMenuOpusBefore"_s).toString(), u"new-opus"_s);
        QCOMPARE(migrated.value(u"Capture/PrintScreenBefore"_s).toString(), u"new-windows"_s);
        QCOMPARE(readFile(data + u"/favorites.json"_s), QByteArray("{\"favorites\":[]}"));
        QCOMPARE(readFile(data + u"/icons/web/custom/mine.png"_s), QByteArray("chosen"));
        QVERIFY(QFile::exists(data + u"/plugins/me.notes/plugin.json"_s));
        QVERIFY(!QFile::exists(data + u"/clipboard/clipboard.db"_s));
    }

    void rejectsInvalidPayloads()
    {
        const QString archive = m_tmp.filePath(u"invalid.zip"_s);
        const QString staged = m_tmp.filePath(u"invalid-stage"_s);
        const QByteArray original = readFile(m_ini);
        const QList<std::pair<QByteArray, QByteArray>> valid {{"WinShun.ini", original}};
        writeZip(archive, {{"backup.json", manifestFor(valid, 5)}, valid.first()}); // a format of a later Win顺
        QVERIFY(unpack(archive, staged).contains(u"格式"_s));
        writeZip(archive, {{"backup.json", manifestFor(valid)}, {"WinShun.ini", "[Launcher]\nHotkey=Changed\n"}});
        QVERIFY(!unpack(archive, staged).isEmpty()); // valid ZIP CRC, wrong manifest hash
        for (const QByteArray& name : {QByteArray("data/../escape"), QByteArray("data/plugins/CON.txt"),
                 QByteArray("data/plugins/x/file. "), QByteArray("data/plugins/x/file:stream"),
                 QByteArray("data/clipboard/clipboard.db"), QByteArray("winshun.ini")}) {
            auto entries = valid;
            entries.append({name, "x"});
            const QByteArray manifest = manifestFor(entries);
            entries.prepend({"backup.json", manifest});
            writeZip(archive, entries);
            QVERIFY2(!unpack(archive, staged).isEmpty(), name.constData());
        }
        auto duplicate = valid;
        duplicate.append(valid.first());
        duplicate.prepend({"backup.json", manifestFor(duplicate)});
        writeZip(archive, duplicate);
        QVERIFY(!unpack(archive, staged).isEmpty());
        const QList<std::pair<QByteArray, QByteArray>> emptyIni {{"WinShun.ini", "not settings"}};
        writeZip(archive, {{"backup.json", manifestFor(emptyIni)}, emptyIni.first()});
        QVERIFY(!unpack(archive, staged).isEmpty());
        const QList<std::pair<QByteArray, QByteArray>> noIni {{"data/favorites.json", "{}"}};
        writeZip(archive, {{"backup.json", manifestFor(noIni)}, noIni.first()});
        QVERIFY(!unpack(archive, staged).isEmpty());
        QCOMPARE(readFile(m_ini), original);
        QVERIFY(pack({}, u"0.13.0"_s, QDateTime::currentDateTime()).zip.isEmpty());
    }

    void rollsBackIfAFileCannotBeReplaced()
    {
        const QString archive = m_tmp.filePath(u"restore.zip"_s);
        QCOMPARE(exportTo(archive, pack(collect(m_ini, m_data), u"0.13.0"_s, QDateTime::currentDateTime())), QString());
        const QString staged = m_tmp.filePath(u"staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        const QByteArray current = "[Launcher]\nHotkey=Ctrl+Space\n";
        writeFile(m_ini, current);
        const QString favorite = m_data + u"/favorites.json"_s;
        writeFile(favorite, "{\"favorites\":[1]}");
        QVERIFY(QFile::remove(m_data + u"/dialog-pins.txt"_s));
        // Readable for the safety copy, but held without FILE_SHARE_DELETE:
        // the earlier INI and pins are replaced before this commit fails.
        const HANDLE lock = ::CreateFileW(reinterpret_cast<LPCWSTR>(favorite.utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(lock != INVALID_HANDLE_VALUE);
        const QString problem = apply(staged, m_ini, m_data);
        ::CloseHandle(lock);
        QVERIFY(!problem.isEmpty());
        QCOMPARE(readFile(m_ini), current);
        QCOMPARE(readFile(favorite), QByteArray("{\"favorites\":[1]}"));
        QVERIFY(!QFile::exists(m_data + u"/dialog-pins.txt"_s));
        QVERIFY(QFileInfo(staged).isDir());
        QCOMPARE(apply(staged, m_ini, m_data), QString()); // retry succeeds once unlocked
        QCOMPARE(readFile(m_ini), QByteArray("[Launcher]\nHotkey=Alt+Space\n"));
    }

    // GitHub #502: every key of the settings and every file in one part.
    void sortsIntoParts()
    {
        QCOMPARE(partOfKey(u"Launcher/Hotkey"), Part::Settings);
        QCOMPARE(partOfKey(u"Index/ExcludedNames"), Part::Settings); // a liking, not a place
        QCOMPARE(partOfKey(u"Version"), Part::Settings);
        QCOMPARE(partOfKey(u"Index/Folders"), Part::Places);
        QCOMPARE(partOfKey(u"Index/Drives"), Part::Places);
        QCOMPARE(partOfKey(u"Apps/PortableFolders"), Part::Places);
        QCOMPARE(partOfKey(u"Shares/1/Path"), Part::Places);
        QCOMPARE(partOfKey(u"Shares/size"), Part::Places);
        QCOMPARE(partOfKey(u"Plugin.me.notes/Setting.endpoint"), Part::Plugins);
        QCOMPARE(partOfKey(u"Plugins/DeveloperMode"), Part::Plugins);
        QCOMPARE(partOfFile(u"WinShun.ini"), Part::Settings);
        QCOMPARE(partOfFile(u"data/icons/web/custom/mine.png"), Part::Settings);
        QCOMPARE(partOfFile(u"data/favorites.json"), Part::Favorites);
        QCOMPARE(partOfFile(u"data/dialog-pins.txt"), Part::Favorites);
        QCOMPARE(partOfFile(u"data/plugins/me.notes/plugin.json"), Part::Plugins);
        QCOMPARE(partOfFile(u"secrets.bin"), Part::Secrets);
    }

    // Some parts taken: their keys and files as the backup has them, the
    // rest as they are now.
    void restoresTheChosenParts()
    {
        {
            QSettings source(m_ini, QSettings::IniFormat);
            source.setValue(u"Appearance/UiSize"_s, u"roomy"_s);
            source.setValue(u"Index/Folders"_s, QStringList {u"D:/Projects"_s});
            source.setValue(u"Index/ExcludedPaths"_s, QStringList {u"D:/Projects/tmp"_s});
            source.setValue(u"Plugin.me.notes/Setting.endpoint"_s, u"my-server"_s);
            source.sync();
        }
        const QDateTime when(QDate(2026, 11, 28), QTime(10, 0));
        const QString archive = m_tmp.filePath(u"parts.zip"_s);
        QCOMPARE(exportTo(archive, pack(collect(m_ini, m_data), u"0.54.0"_s, when, true)), QString());
        // Everything changed since, and things added.
        writeFile(m_ini, "[Launcher]\nHotkey=Ctrl+Space\n");
        {
            QSettings now(m_ini, QSettings::IniFormat);
            now.setValue(u"Appearance/UiSize"_s, u"compact"_s);
            now.setValue(u"Index/Folders"_s, QStringList {u"E:/Work"_s});
            now.setValue(u"Index/Drives"_s, QStringList {u"E:"_s});
            now.setValue(u"Plugin.me.notes/Setting.endpoint"_s, u"other-server"_s);
            now.setValue(u"Plugin.me.later/Enabled"_s, true);
            now.sync();
        }
        writeFile(m_data + u"/favorites.json"_s, "{\"favorites\":[1]}");
        writeFile(m_data + u"/icons/web/custom/mine.png"_s, "changed");
        writeFile(m_data + u"/plugins/me.notes/plugin.json"_s, "{\"changed\":true}");

        const QString staged = m_tmp.filePath(u"parts-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        QCOMPARE(choose(staged, Part::Places | Part::Favorites), QString());
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QSettings after(m_ini, QSettings::IniFormat);
        // Taken: where to search (but this computer's drives: the backup was
        // made to take elsewhere), and the favorites.
        QCOMPARE(after.value(u"Index/Folders"_s).toStringList(), QStringList {u"D:/Projects"_s});
        QCOMPARE(after.value(u"Index/ExcludedPaths"_s).toStringList(), QStringList {u"D:/Projects/tmp"_s});
        QCOMPARE(after.value(u"Index/Drives"_s).toStringList(), QStringList {u"E:"_s});
        QCOMPARE(readFile(m_data + u"/favorites.json"_s), QByteArray("{\"favorites\":[]}"));
        // Left: the settings and the plugins as they are now.
        QCOMPARE(after.value(u"Launcher/Hotkey"_s).toString(), u"Ctrl+Space"_s);
        QCOMPARE(after.value(u"Appearance/UiSize"_s).toString(), u"compact"_s);
        QCOMPARE(after.value(u"Plugin.me.notes/Setting.endpoint"_s).toString(), u"other-server"_s);
        QCOMPARE(after.value(u"Plugin.me.later/Enabled"_s).toBool(), true);
        QCOMPARE(readFile(m_data + u"/icons/web/custom/mine.png"_s), QByteArray("changed"));
        QCOMPARE(readFile(m_data + u"/plugins/me.notes/plugin.json"_s), QByteArray("{\"changed\":true}"));
        QVERIFY(!QFileInfo::exists(staged));

        // The plugins alone: their sections and files, nothing else.
        QCOMPARE(unpack(archive, staged), QString());
        QCOMPARE(choose(staged, Part::Plugins), QString());
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QSettings plugins(m_ini, QSettings::IniFormat);
        QCOMPARE(plugins.value(u"Plugin.me.notes/Setting.endpoint"_s).toString(), u"my-server"_s);
        QVERIFY(!plugins.contains(u"Plugin.me.later/Enabled"_s)); // as a whole restore: the backup's sections
        QCOMPARE(readFile(m_data + u"/plugins/me.notes/plugin.json"_s), QByteArray("{}"));
        QCOMPARE(plugins.value(u"Appearance/UiSize"_s).toString(), u"compact"_s);
        QCOMPARE(plugins.value(u"Index/Folders"_s).toStringList(), QStringList {u"D:/Projects"_s});
    }

    // Nothing of the settings file chosen: not even rewritten.
    void leavesTheSettingsFileAlone()
    {
        const QString archive = m_tmp.filePath(u"favorites-only.zip"_s);
        QCOMPARE(exportTo(archive, pack(collect(m_ini, m_data), u"0.54.0"_s, QDateTime::currentDateTime())), QString());
        const QByteArray current = "[Launcher]\r\nHotkey = Ctrl+Space ; by hand\r\n";
        writeFile(m_ini, current);
        writeFile(m_data + u"/dialog-pins.txt"_s, "E:\\other\n");
        const QString staged = m_tmp.filePath(u"favorites-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        QCOMPARE(choose(staged, Part::Favorites), QString());
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QCOMPARE(readFile(m_ini), current);
        QCOMPARE(readFile(m_data + u"/dialog-pins.txt"_s), QByteArray("D:\\work\n"));
    }

    void describesABackup()
    {
        const QDateTime when(QDate(2026, 11, 28), QTime(9, 30));
        const QString archive = m_tmp.filePath(u"described.zip"_s);
        const QByteArray sealed = secrets::seal({{u"me.notes/token"_s, u"abc"_s}}, u"a long password"_s, QByteArray(16, 'x'));
        QVERIFY(!sealed.isEmpty());
        const Packed packed = pack(collect(m_ini, m_data), u"0.54.0"_s, when, true, sealed);
        QCOMPARE(exportTo(archive, packed), QString());
        const QString staged = m_tmp.filePath(u"described-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        const Summary summary = describe(staged);
        QCOMPARE(summary.created, when);
        QCOMPARE(summary.version, u"0.54.0"_s);
        QCOMPARE(summary.computer, computerName());
        QVERIFY(!summary.computer.isEmpty());
        QVERIFY(summary.portable);
        QCOMPARE(summary.parts, kEveryPart);
        QCOMPARE(readFile(staged + u"/secrets.bin"_s), sealed);
        // A backup with passwords is of format 2: a Win顺 too old for it says so.
        QCOMPARE(QJsonDocument::fromJson(readFile(staged + u"/backup.json"_s)).object().value(u"format"_s).toInt(), 2);
        // Applying puts no secrets.bin among the data.
        QCOMPARE(apply(staged, m_ini, m_data), QString());
        QVERIFY(!QFileInfo::exists(m_data + u"/secrets.bin"_s));

        // Without passwords or favorites: format 1, those parts not offered.
        QVERIFY(QFile::remove(m_data + u"/favorites.json"_s));
        QVERIFY(QFile::remove(m_data + u"/dialog-pins.txt"_s));
        QCOMPARE(exportTo(archive, pack(collect(m_ini, m_data), u"0.54.0"_s, when)), QString());
        QCOMPARE(unpack(archive, staged), QString());
        const Summary plain = describe(staged);
        QVERIFY(!plain.portable);
        QVERIFY(!plain.parts.testFlag(Part::Secrets));
        QVERIFY(!plain.parts.testFlag(Part::Favorites));
        QVERIFY(plain.parts.testFlag(Part::Settings) && plain.parts.testFlag(Part::Places));
        QCOMPARE(QJsonDocument::fromJson(readFile(staged + u"/backup.json"_s)).object().value(u"format"_s).toInt(), 1);
    }

    // Sealed: the same bytes for the same values, password and salt (so an
    // unchanged backup keeps its hash); opened only with the password, and
    // not once a byte changed.
    void sealsThePasswords()
    {
        const secrets::Values values {{u"winshun.translate/deeplKey"_s, u"k-123"_s}, {u"winshun.cloudbackup/webdavPassword"_s, u"密码 ✓"_s}};
        const QByteArray salt(16, '\x5a');
        const QByteArray sealed = secrets::seal(values, u"correct horse"_s, salt);
        QVERIFY(sealed.startsWith("WSB1"));
        QVERIFY(!sealed.contains("k-123"));
        QCOMPARE(secrets::seal(values, u"correct horse"_s, salt), sealed);
        QVERIFY(secrets::seal(values, u"correct horse"_s, QByteArray(16, '\x01')) != sealed);
        QCOMPARE(secrets::open(sealed, u"correct horse"_s), std::optional<secrets::Values>(values));
        QVERIFY(!secrets::open(sealed, u"correct horsE"_s));
        QVERIFY(!secrets::open(sealed, QString()));
        QByteArray changed = sealed;
        changed[changed.size() - 1] = static_cast<char>(changed.back() ^ 1);
        QVERIFY(!secrets::open(changed, u"correct horse"_s));
        changed = sealed;
        changed[5] = static_cast<char>(changed[5] ^ 1); // the salt: another key
        QVERIFY(!secrets::open(changed, u"correct horse"_s));
        QVERIFY(!secrets::open(sealed.left(30), u"correct horse"_s));
        QVERIFY(secrets::seal({}, u"correct horse"_s, salt).isEmpty());
        QVERIFY(secrets::seal(values, QString(), salt).isEmpty());
    }

    // In the Credential Manager, under a name of the test's own: the backup
    // password, the plugins' passwords read and written back all or none.
    void keepsThemInTheCredentialManager()
    {
        const QString root = u"WinShunTest-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces) + u'/';
        QVERIFY(root.startsWith(u"WinShunTest-"_s));
        secrets::useRoot(root);
        const auto cleanup = qScopeGuard([&] {
            removeCredentials(root);
            secrets::useRoot(u"WinShun/"_s);
        });
        QVERIFY(secrets::read().isEmpty());
        QVERIFY(!secrets::hasPassword());
        QVERIFY(secrets::sealedNow().isEmpty());

        QVERIFY(!secrets::setPassword(u"short"_s).isEmpty());
        QVERIFY(!secrets::hasPassword());
        QCOMPARE(secrets::setPassword(u"correct horse"_s), QString());
        QCOMPARE(secrets::password(), std::optional<QString>(u"correct horse"_s));
        QVERIFY(secrets::sealedNow().isEmpty()); // nothing to keep yet

        const secrets::Values values {{u"me.notes/token"_s, u"t-1"_s}, {u"me.mail/password"_s, u"p-2"_s}};
        QCOMPARE(secrets::write(values), QString());
        QCOMPARE(secrets::read(), values);
        const QByteArray sealed = secrets::sealedNow();
        QCOMPARE(secrets::sealedNow(), sealed);
        QCOMPARE(secrets::open(sealed, u"correct horse"_s), std::optional<secrets::Values>(values));

        // One that cannot be written: none is.
        QVERIFY(!secrets::write({{u"me.notes/token"_s, u"t-9"_s}, {u"no-slash"_s, u"x"_s}}).isEmpty());
        QVERIFY(!secrets::write({{u"me.notes/token"_s, u"t-9"_s}, {u"me.big/key"_s, QString(3000, u'x')}}).isEmpty());
        QCOMPARE(secrets::read(), values);

        // A new password, a new salt: sealed again, the old bytes open with the old one only.
        QCOMPARE(secrets::setPassword(u"battery staple"_s), QString());
        QVERIFY(secrets::sealedNow() != sealed);
        QVERIFY(!secrets::open(secrets::sealedNow(), u"correct horse"_s));
        QCOMPARE(secrets::setPassword(QString()), QString());
        QVERIFY(!secrets::hasPassword());
        QVERIFY(secrets::sealedNow().isEmpty());
    }

    void failedExportKeepsTheExistingFile()
    {
        const QString archive = m_tmp.filePath(u"existing.zip"_s);
        writeFile(archive, "original export");
        const HANDLE lock = ::CreateFileW(reinterpret_cast<LPCWSTR>(archive.utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(lock != INVALID_HANDLE_VALUE);
        const QString problem
            = exportTo(archive, pack(collect(m_ini, m_data), u"0.13.0"_s, QDateTime::currentDateTime()));
        ::CloseHandle(lock);
        QVERIFY(!problem.isEmpty());
        QCOMPARE(readFile(archive), QByteArray("original export"));
    }

    void insideFolderRejectsJunctionEscape()
    {
        const QString base = m_tmp.filePath(u"inside-base"_s);
        const QString outside = m_tmp.filePath(u"inside-outside"_s);
        QVERIFY(QDir().mkpath(base));
        QVERIFY(QDir().mkpath(outside));
        writeFile(base + u"/ok.zip"_s, "ok");
        writeFile(outside + u"/secret.txt"_s, "secret");

        QVERIFY(insideFolder(base + u"/ok.zip"_s, base));
        QVERIFY(!insideFolder(base + u"/sub/.."_s, base));

        const QString link = base + u"/escape"_s;
        QVERIFY2(makeJunction(link, outside), "makeJunction");
        const auto removeLink = qScopeGuard([&] { QDir().rmdir(link); });

        QVERIFY(!insideFolder(link, base));
        QVERIFY(!insideFolder(link + u"/secret.txt"_s, base));
        QVERIFY(!insideFolder(link + u"/nested/new.zip"_s, base));
    }

    // Official plugins (winshun.*) are recorded by ID in backup.json instead of
    // packing their binaries (which easily exceed GitHub's 50 MB limit and may
    // hold >16 MB DLLs). Their own .ini settings and third-party plugins stay.
    void recordsOfficialPluginsByIdAndSkipsTheirBinaries()
    {
        writeFile(m_data + u"/plugins/winshun.media/plugin.json"_s, "{\"id\":\"winshun.media\"}");
        writeFile(m_data + u"/plugins/winshun.media/WinShunMediaDecode.exe"_s, QByteArray(1024 * 64, 'M'));
        writeFile(m_data + u"/plugins/winshun.capture/plugin.json"_s, "{\"id\":\"winshun.capture\"}");
        writeFile(m_data + u"/plugins/winshun.capture/WinShunCapture.exe"_s, QByteArray(1024 * 64, 'C'));
        writeFile(m_data + u"/plugins/winshun.capture.data/capture.ini"_s, "[Capture]\nHotkey=Ctrl+Alt+A\n");
        writeFile(m_data + u"/plugins/winshun.capture.old-20261224-120000/plugin.json"_s, "{}");
        writeFile(m_data + u"/plugins/winshun.empty/leftover.txt"_s, "no manifest");

        // Official plugin binaries and .old-* folders are left out; capture.ini and me.notes stay.
        QCOMPARE(names(collect(m_ini, m_data)),
            (QStringList {u"WinShun.ini"_s, u"data/dialog-pins.txt"_s, u"data/favorites.json"_s,
                u"data/icons/web/custom/mine.png"_s, u"data/plugins/me.notes/plugin.json"_s,
                u"data/plugins/winshun.capture.data/capture.ini"_s}));
        const QStringList official = libraryPlugins(m_data);
        QCOMPARE(official, (QStringList {u"winshun.capture"_s, u"winshun.media"_s}));

        const QDateTime when(QDate(2026, 12, 25), QTime(15, 30));
        const Packed packed = pack(collect(m_ini, m_data), u"0.99.26"_s, when, true, {}, {}, false, official);
        QVERIFY(!packed.zip.isEmpty());
        QVERIFY(packed.zip.size() < 32 * 1024); // no 128 KB of official binaries inside

        // Changing a binary inside an official plugin keeps the same hash; adding another official plugin changes it.
        writeFile(m_data + u"/plugins/winshun.media/WinShunMediaDecode.exe"_s, QByteArray(1024 * 64, 'X'));
        const Packed same = pack(collect(m_ini, m_data), u"0.99.26"_s, when, true, {}, {}, false, libraryPlugins(m_data));
        QCOMPARE(same.hash, packed.hash);
        QCOMPARE(same.changes, packed.changes);

        writeFile(m_data + u"/plugins/winshun.break/plugin.json"_s, "{\"id\":\"winshun.break\"}");
        const Packed added = pack(collect(m_ini, m_data), u"0.99.26"_s, when, true, {}, {}, false, libraryPlugins(m_data));
        QVERIFY(added.hash != packed.hash);
        QVERIFY(added.changes != packed.changes);

        const QString archive = m_tmp.filePath(u"official-ids.zip"_s);
        QCOMPARE(exportTo(archive, packed), QString());
        QVERIFY(differences(archive, added).contains(u"plugin:winshun.break"_s));

        const QString staged = m_tmp.filePath(u"official-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        const QJsonObject manifest = QJsonDocument::fromJson(readFile(staged + u"/backup.json"_s)).object();
        QCOMPARE(manifest.value(u"format"_s).toInt(), 4);
        const Summary summary = describe(staged);
        QVERIFY(summary.parts.testFlag(Part::Plugins));
        QCOMPARE(summary.libraryPlugins, official);

        // Restoring without Plugins does not schedule official plugin reinstall.
        const QString targetIni = m_tmp.filePath(u"new-pc/WinShun.ini"_s);
        const QString targetData = m_tmp.filePath(u"new-pc/data"_s);
        writeFile(targetIni, "[Launcher]\nHotkey=Ctrl+Space\n");
        QCOMPARE(choose(staged, Part::Settings | Part::Favorites), QString());
        QCOMPARE(apply(staged, targetIni, targetData), QString());
        QVERIFY(pendingLibraryPlugins(targetData).isEmpty());

        // Restoring with Plugins writes restore-plugins.json for startup reinstall.
        QCOMPARE(unpack(archive, staged), QString());
        QCOMPARE(choose(staged, Part::Plugins), QString());
        QCOMPARE(apply(staged, targetIni, targetData), QString());
        QCOMPARE(pendingLibraryPlugins(targetData), official);
        QCOMPARE(readFile(targetData + u"/plugins/winshun.capture.data/capture.ini"_s), QByteArray("[Capture]\nHotkey=Ctrl+Alt+A\n"));
        QVERIFY(!QFileInfo::exists(targetData + u"/plugins/winshun.media/WinShunMediaDecode.exe"_s));

        // Saving an empty pending list removes the file cleanly.
        savePendingLibraryPlugins(targetData, {u"winshun.media"_s});
        QCOMPARE(pendingLibraryPlugins(targetData), (QStringList {u"winshun.media"_s}));
        savePendingLibraryPlugins(targetData, {});
        QVERIFY(pendingLibraryPlugins(targetData).isEmpty());
        QVERIFY(!QFileInfo::exists(targetData + u"/restore-plugins.json"_s));
    }

    // Old format 1-3 backups that packed data/plugins/winshun.* binaries still
    // unpack and apply; tampered or invalid libraryPlugins lists are rejected.
    void restoresLegacyOfficialBinariesAndRejectsBadLibraryList()
    {
        const QString archive = m_tmp.filePath(u"legacy-official.zip"_s);
        const QList<std::pair<QByteArray, QByteArray>> legacy {
            {"WinShun.ini", readFile(m_ini)},
            {"data/plugins/winshun.capture/plugin.json", "{\"id\":\"winshun.capture\"}"},
        };
        writeZip(archive, {{"backup.json", manifestFor(legacy, 3)}, legacy[0], legacy[1]});
        const QString staged = m_tmp.filePath(u"legacy-staged"_s);
        QCOMPARE(unpack(archive, staged), QString());
        QVERIFY(describe(staged).parts.testFlag(Part::Plugins));
        const QString targetIni = m_tmp.filePath(u"legacy-pc/WinShun.ini"_s);
        const QString targetData = m_tmp.filePath(u"legacy-pc/data"_s);
        writeFile(targetIni, "[Launcher]\nHotkey=Ctrl+Space\n");
        QCOMPARE(apply(staged, targetIni, targetData), QString());
        QCOMPARE(readFile(targetData + u"/plugins/winshun.capture/plugin.json"_s), QByteArray("{\"id\":\"winshun.capture\"}"));

        // Tampered or non-official libraryPlugins entries fail unpack.
        const QList<std::pair<QByteArray, QByteArray>> plain {{"WinShun.ini", readFile(m_ini)}};
        for (const QJsonValue& badList : {QJsonValue(u"not-an-array"_s), QJsonValue(QJsonArray {u"me.notes"_s}),
                 QJsonValue(QJsonArray {u"winshun.../evil"_s}), QJsonValue(QJsonArray {u"winshun.capture.data"_s})}) {
            QJsonObject m = QJsonDocument::fromJson(manifestFor(plain, 4)).object();
            m.insert(u"libraryPlugins"_s, badList);
            writeZip(archive, {{"backup.json", QJsonDocument(m).toJson()}, plain[0]});
            QVERIFY(!unpack(archive, staged).isEmpty());
        }
        // Valid entry but manifest hash was not computed over it: rejected.
        QJsonObject unhashed = QJsonDocument::fromJson(manifestFor(plain, 4)).object();
        unhashed.insert(u"libraryPlugins"_s, QJsonArray {u"winshun.media"_s});
        writeZip(archive, {{"backup.json", QJsonDocument(unhashed).toJson()}, plain[0]});
        QVERIFY(!unpack(archive, staged).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestBackup)
#include "tst_backup.moc"
