#include "PluginStorage.h"
#include "BackupFiles.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>

#include <miniz.h>

using namespace Qt::StringLiterals;

namespace ws::backupfiles {

namespace {

constexpr qint64 kMaxZipBytes = 512ll << 20;
constexpr qint64 kMaxSecretsBytes = 1 << 20;
constexpr auto kPacked = static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION); // -1: miniz takes its usual level
const QString kPrefix = u"WinShun-"_s;
const QString kTimeFormat = u"yyyy-MM-dd-HHmmss"_s;
const QString kManifest = u"backup.json"_s;
const QString kSettingsName = u"WinShun.ini"_s;
const QString kSecretsName = u"secrets.bin"_s;
const QString kPendingPluginsName = u"restore-plugins.json"_s;
const QString kLibraryPluginsKey = u"libraryPlugins"_s;
const QString kChosen = u"restore"_s; // in the staged backup.json: the parts chosen (Parts as a number)
// The keys of the settings that say where to search (Part::Places), besides
// the [Shares] array. Of the computer more than of the person: a restore
// from another computer leaves them as they are unless asked.
constexpr const char16_t* kPlaceKeys[] {u"Index/Scope", u"Index/Folders", u"Index/Drives", u"Index/Folder",
    u"Index/ExcludedPaths", u"Index/IncludeRemovableDrives", u"Apps/PortableFolders", u"Results/PreferredFolders",
    u"Results/NewestFolders"};
constexpr const char16_t* kLocalSettings[] {
    u"Backup/Folder", u"Sync/Enabled", u"Index/Folder", u"Index/Drives", u"Launcher/FolderMenuOpusBefore",
    u"Launcher/FolderMenuOpusMiddleBefore", u"Launcher/FolderMenuOpusSingleMiddleBefore", u"Capture/PrintScreenBefore"};
// What a plugin keeps in its settings file only to remember how something was
// last used. Backed up like the rest; a change of it alone is no reason for
// another backup (GitHub #728: every screenshot drawn on could make one, all
// the plugins' programs in it again).
constexpr const char* kRememberedKeys[] {"Capture/LastTool", "Capture/AnnotateStyles", "Capture/ActivePinGroup"};

// A plugin's settings file without those keys, the rest byte for byte.
QByteArray withoutRemembered(const QByteArray& ini)
{
    QByteArray section;
    QByteArrayList kept;
    for (const QByteArray& line : ini.split('\n')) {
        const QByteArray text = line.trimmed();
        if (text.startsWith('[') && text.endsWith(']'))
            section = text.sliced(1, text.size() - 2);
        else if (const qsizetype equals = text.indexOf('='); equals > 0) {
            const QByteArray key = section + '/' + text.first(equals);
            if (std::ranges::any_of(kRememberedKeys, [&](const char* remembered) { return key == remembered; }))
                continue;
        }
        kept.append(line);
    }
    return kept.join('\n');
}

QString tr(const char* text)
{
    return QCoreApplication::translate("ws::backupfiles", text);
}

// The files of the data folder a backup holds, by their names in it.
constexpr const char16_t* kDataFiles[] {u"favorites.json", u"dialog-pins.txt"};
// Folders of it whose files are all held (but logs, big ones, and the
// plugins' "<id>.data" folders, see heldDataFile).
constexpr const char16_t* kDataFolders[] {u"icons/web/custom", u"plugins"};

// A plugin's own settings: an .ini file directly in its data folder,
// "plugins/<id>.data/<name>.ini" (the screenshot's capture.ini: its keys, its
// toolbar's buttons; GitHub #586). `relative`: to the data folder.
bool pluginSettings(const QString& relative)
{
    return relative.startsWith(u"plugins/"_s) && relative.count(u'/') == 2
        && relative.section(u'/', 1, 1).endsWith(u".data"_s, Qt::CaseInsensitive)
        && relative.endsWith(u".ini"_s, Qt::CaseInsensitive);
}

// Official plugin id ("winshun.<name>"): same characters as Manifest::validPluginId,
// never a ".data" or ".old-*" folder.
bool isOfficialPluginId(QStringView id) noexcept
{
    if (id.size() <= 8 || id.size() > 64 || !id.startsWith(u"winshun.") || id.back() == u'.'
        || id.endsWith(u".data") || id.contains(u".old-"))
        return false;
    for (const QChar c : id) {
        const char16_t u = c.unicode();
        if (!((u >= u'a' && u <= u'z') || (u >= u'0' && u <= u'9') || u == u'.' || u == u'_' || u == u'-'))
            return false;
    }
    return true;
}

// A file in one of kDataFolders that a backup holds. Of a plugin's
// "<id>.data" folder its settings only: the rest is what it made, its caches
// (the semantic index, of this computer's files and rebuilt) and what says
// which device this is. When `includeOfficialPlugins` is false (new backups),
// official plugin binaries ("plugins/winshun.*/…") are skipped because those
// plugins are recorded by ID in backup.json and reinstalled from the library.
bool heldDataFile(const QString& relative, bool includeOfficialPlugins = true)
{
    if (relative.compare(u"plugins"_s + pluginstorage::marker, Qt::CaseInsensitive) == 0)
        return false; // the local disk identity must never travel with a backup
    if (relative.endsWith(u".log"_s, Qt::CaseInsensitive))
        return false;
    if (relative.startsWith(u"plugins/"_s)) {
        const QString top = relative.section(u'/', 1, 1);
        if (top.endsWith(u".data"_s, Qt::CaseInsensitive))
            return pluginSettings(relative);
        if (!includeOfficialPlugins && top.startsWith(u"winshun."_s, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

// Validates and normalizes `ids` to a sorted, deduplicated list of official plugin IDs.
QStringList normalizeLibraryPlugins(const QStringList& ids)
{
    QStringList out;
    for (const QString& id : ids) {
        if (isOfficialPluginId(id) && !out.contains(id))
            out.append(id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// Reads and strictly validates `libraryPlugins` from a backup manifest.
// Returns false when the field is present but malformed or contains invalid IDs.
bool parseLibraryPlugins(const QJsonObject& manifest, QStringList& out)
{
    out.clear();
    if (!manifest.contains(kLibraryPluginsKey))
        return true;
    const QJsonValue v = manifest.value(kLibraryPluginsKey);
    if (!v.isArray())
        return false;
    const QJsonArray arr = v.toArray();
    if (arr.size() > 256)
        return false;
    for (const QJsonValue& item : arr) {
        if (!item.isString())
            return false;
        const QString id = item.toString();
        if (!isOfficialPluginId(id) || out.contains(id))
            return false;
        out.append(id);
    }
    return true;
}

void addLibraryPluginsHash(QCryptographicHash& hash, const QStringList& plugins)
{
    if (plugins.isEmpty())
        return;
    hash.addData(kLibraryPluginsKey.toUtf8());
    hash.addData(QByteArrayView("\0", 1));
    hash.addData(plugins.join(u'\n').toUtf8());
    hash.addData(QByteArrayView("\0", 1));
}

QList<File> collectFiles(const QString& settingsFile, const QString& dataFolder, bool includeOfficialPlugins)
{
    QList<File> files;
    if (QFileInfo(settingsFile).isFile())
        files.append({kSettingsName, settingsFile});
    const QDir data(dataFolder);
    for (const char16_t* name : kDataFiles) {
        const QString path = data.filePath(QString::fromUtf16(name));
        if (QFileInfo(path).isFile())
            files.append({u"data/"_s + QString::fromUtf16(name), path});
    }
    for (const char16_t* folder : kDataFolders) {
        const QString prefix = QString::fromUtf16(folder);
        // A staged archive always uses the logical layout. Its contents
        // must never be able to select a directory outside staging.
        const QString root = prefix == u"plugins" && !includeOfficialPlugins
            ? pluginstorage::folder(dataFolder) : data.filePath(prefix);
        if (root.isEmpty())
            continue;
        QDirIterator it(root, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QFileInfo info = it.nextFileInfo();
            if (info.isSymLink() || info.size() > kMaxFileBytes)
                continue;
            const QString name = prefix + u'/' + QDir(root).relativeFilePath(info.filePath());
            if (!heldDataFile(name, includeOfficialPlugins))
                continue;
            files.append({u"data/"_s + name, info.filePath()});
        }
    }
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.name < b.name; });
    return files;
}

struct Zip {
    mz_zip_archive archive {};
    bool reading = false;
    ~Zip()
    {
        if (reading)
            mz_zip_reader_end(&archive);
    }
};

// An entry's name, '/' separated; empty when it could leave the folder.
QString safeName(Zip& zip, mz_uint index)
{
    const mz_uint length = mz_zip_reader_get_filename(&zip.archive, index, nullptr, 0);
    if (length < 2 || length > 32768)
        return {};
    QByteArray raw(static_cast<qsizetype>(length), Qt::Uninitialized);
    if (mz_zip_reader_get_filename(&zip.archive, index, raw.data(), length) != length)
        return {};
    raw.chop(1);
    const QString name = QString::fromUtf8(raw);
    if (name.toUtf8() != raw || name.contains(QChar::Null) || name.contains(u'\\'))
        return {};
    static const QRegularExpression invalid(u"[<>:\"|?*\\x00-\\x1f]"_s);
    static const QRegularExpression device(
        u"^(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\\.|$)"_s, QRegularExpression::CaseInsensitiveOption);
    const QStringList parts = name.split(u'/');
    if (std::any_of(parts.begin(), parts.end(), [](const QString& p) {
            return p.isEmpty() || p.endsWith(u'.') || p.endsWith(u' ') || invalid.match(p).hasMatch()
                || device.match(p).hasMatch();
        }))
        return {};
    return name;
}

QJsonObject manifestOf(Zip& zip)
{
    const int i = mz_zip_reader_locate_file(&zip.archive, "backup.json", nullptr, 0);
    if (i < 0)
        return {};
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&zip.archive, static_cast<mz_uint>(i), &stat) || stat.m_uncomp_size > 64 * 1024)
        return {};
    size_t size = 0;
    void* data = mz_zip_reader_extract_to_heap(&zip.archive, static_cast<mz_uint>(i), &size, 0);
    if (!data)
        return {};
    const QJsonObject o
        = QJsonDocument::fromJson(QByteArray(static_cast<const char*>(data), static_cast<qsizetype>(size))).object();
    mz_free(data);
    return o.value(u"app"_s).toString() == u"WinShun" ? o : QJsonObject();
}

// The manifest of the backup at `path`; empty when it is no backup of ours.
QJsonObject manifestAt(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxZipBytes)
        return {};
    const QByteArray bytes = file.readAll();
    Zip zip;
    zip.reading = mz_zip_reader_init_mem(&zip.archive, bytes.constData(), static_cast<size_t>(bytes.size()), 0);
    return zip.reading ? manifestOf(zip) : QJsonObject();
}

bool payloadName(const QString& name)
{
    if (name == kSettingsName || name == kSecretsName)
        return true;
    if (!name.startsWith(u"data/"_s))
        return false;
    const QString relative = name.mid(5);
    for (const char16_t* file : kDataFiles) {
        if (relative == QString::fromUtf16(file))
            return true;
    }
    for (const char16_t* folder : kDataFolders) {
        if (relative.startsWith(QString::fromUtf16(folder) + u'/'))
            return heldDataFile(relative);
    }
    return false;
}

void addHash(QCryptographicHash& hash, const QString& name, const QByteArray& bytes)
{
    hash.addData(name.toUtf8());
    hash.addData(QByteArrayView("\0", 1));
    hash.addData(bytes);
    hash.addData(QByteArrayView("\0", 1));
}

// Only the selected INI is edited; credentials never leave Credential Manager.
bool localSettingsOnce(const QString& path, const QString& current, bool mayBeEmpty)
{
    QVariantMap local;
    if (!current.isEmpty()) {
        QSettings existing(current, QSettings::IniFormat);
        existing.setFallbacksEnabled(false);
        for (const char16_t* name : kLocalSettings) {
            const QString key = QString::fromUtf16(name);
            if (existing.contains(key))
                local.insert(key, existing.value(key));
        }
        if (existing.status() != QSettings::NoError)
            return false;
    }
    QSettings settings(path, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    if ((!mayBeEmpty && settings.allKeys().isEmpty()) || settings.status() != QSettings::NoError)
        return false;
    for (const char16_t* name : kLocalSettings) {
        const QString key = QString::fromUtf16(name);
        settings.remove(key);
        if (local.contains(key))
            settings.setValue(key, local.value(key));
    }
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool localSettings(const QString& path, const QString& current = {}, bool mayBeEmpty = false)
{
    return patiently([&] { return localSettingsOnce(path, current, mayBeEmpty); });
}

// The same for a plugin's settings file (pluginSettings), which may keep
// such a key too (the screenshot's Capture/PrintScreenBefore). One that
// keeps none, here or at `current`, is left as it is, whatever is in it.
bool localPluginSettings(const QString& path, const QString& current = {})
{
    const auto keepsOne = [](const QString& file) {
        if (file.isEmpty() || !QFileInfo(file).isFile())
            return false;
        QSettings settings(file, QSettings::IniFormat);
        settings.setFallbacksEnabled(false);
        return std::ranges::any_of(kLocalSettings, [&](const char16_t* name) { return settings.contains(QString::fromUtf16(name)); });
    };
    return (!keepsOne(path) && !keepsOne(current)) || localSettings(path, current, true);
}

// The settings file at `backupIni` made into the one to put in place when
// only some parts are restored: the keys of `parts` as the backup has them
// (one it lacks is a default, as in a whole restore), the rest as `current`
// has them.
bool mergeSettings(const QString& backupIni, const QString& current, Parts parts)
{
    QSettings now(current, QSettings::IniFormat);
    now.setFallbacksEnabled(false);
    QSettings backup(backupIni, QSettings::IniFormat);
    backup.setFallbacksEnabled(false);
    QList<std::pair<QString, QVariant>> merged;
    for (const QString& key : now.allKeys()) {
        if (!parts.testFlag(partOfKey(key)))
            merged.append({key, now.value(key)});
    }
    for (const QString& key : backup.allKeys()) {
        if (parts.testFlag(partOfKey(key)))
            merged.append({key, backup.value(key)});
    }
    if (now.status() != QSettings::NoError || backup.status() != QSettings::NoError)
        return false;
    backup.clear();
    for (const auto& [key, value] : merged)
        backup.setValue(key, value);
    backup.sync();
    return backup.status() == QSettings::NoError;
}

QJsonObject stagedManifest(const QString& staged)
{
    QFile file(QDir(staged).filePath(kManifest));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool copyAtomic(const QString& from, const QString& to)
{
    return patiently([&] {
        QFile input(from);
        QSaveFile output(to);
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
            return false;
        while (!input.atEnd()) {
            const QByteArray bytes = input.read(64 * 1024);
            if (input.error() != QFileDevice::NoError || output.write(bytes) != bytes.size())
                return false;
        }
        return output.commit();
    });
}

// A pre-existing link inside the destination must not redirect an import.
bool hasLinkedParent(const QString& root, const QString& relative)
{
    QString path = root;
    for (const QString& part : relative.split(u'/')) {
        path = QDir(path).filePath(part);
        const QFileInfo info(path);
        if (info.isSymbolicLink() || info.isJunction())
            return true;
    }
    return false;
}

} // namespace

Part partOfKey(QStringView key)
{
    const QStringView group = key.left(key.indexOf(u'/'));
    if (group.startsWith(u"Plugin.") || group == u"Plugins")
        return Part::Plugins;
    if (group == u"Shares")
        return Part::Places;
    for (const char16_t* place : kPlaceKeys) {
        if (key == QStringView(place))
            return Part::Places;
    }
    return Part::Settings;
}

Part partOfFile(QStringView name)
{
    if (name == kSecretsName)
        return Part::Secrets;
    if (name == u"data/favorites.json" || name == u"data/dialog-pins.txt")
        return Part::Favorites;
    if (name.startsWith(u"data/plugins/"))
        return Part::Plugins;
    return Part::Settings; // WinShun.ini, data/icons/web/custom/…
}

QString computerName()
{
    return QSysInfo::machineHostName();
}

QList<File> collect(const QString& settingsFile, const QString& dataFolder)
{
    return collectFiles(settingsFile, dataFolder, false);
}

QStringList libraryPlugins(const QString& dataFolder)
{
    QStringList ids;
    const QString root = pluginstorage::folder(dataFolder);
    if (root.isEmpty())
        return {};
    const QDir pluginsDir(root);
    for (const QFileInfo& info : pluginsDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString id = info.fileName();
        if (isOfficialPluginId(id) && QFileInfo(QDir(info.filePath()).filePath(u"plugin.json"_s)).isFile())
            ids.append(id);
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

QStringList pendingLibraryPlugins(const QString& dataFolder)
{
    QFile file(QDir(dataFolder).filePath(kPendingPluginsName));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject obj = QJsonDocument::fromJson(file.readAll()).object();
    QStringList ids;
    for (const QJsonValue& v : obj.value(u"plugins"_s).toArray()) {
        const QString id = v.toString();
        if (isOfficialPluginId(id) && !ids.contains(id))
            ids.append(id);
    }
    return ids;
}

void savePendingLibraryPlugins(const QString& dataFolder, const QStringList& ids)
{
    const QString path = QDir(dataFolder).filePath(kPendingPluginsName);
    const QStringList clean = normalizeLibraryPlugins(ids);
    if (clean.isEmpty()) {
        patiently([&] { return !QFileInfo::exists(path) || QFile::remove(path); });
        return;
    }
    QJsonArray arr;
    for (const QString& id : clean)
        arr.append(id);
    const QByteArray json = QJsonDocument(QJsonObject {{u"plugins"_s, arr}}).toJson();
    if (!QDir().mkpath(dataFolder))
        return;
    patiently([&] {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(json) == json.size() && file.commit();
    });
}

Packed pack(const QList<File>& files, const QString& version, const QDateTime& when, bool forTransfer,
    const QByteArray& sealedSecrets, const QString& computer, bool asked, const QStringList& libraryPlugins)
{
    if (std::none_of(files.begin(), files.end(), [](const File& file) { return file.name == kSettingsName; }))
        return {};
    Zip zip;
    if (!mz_zip_writer_init_heap(&zip.archive, 0, 64 * 1024))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QCryptographicHash changes(QCryptographicHash::Sha256); // Packed::changes
    bool ok = true;
    bool ownSettings = false; // a plugin's settings file among them (pluginSettings)
    qint64 total = 0;
    for (const File& f : files) {
        QFile file(f.path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxZipBytes - total) {
            ok = false;
            break;
        }
        QByteArray bytes = file.readAll();
        if (file.error() != QFileDevice::NoError) {
            ok = false;
            break;
        }
        total += bytes.size();
        const bool ofPlugin = f.name.startsWith(u"data/"_s) && pluginSettings(f.name.mid(5));
        ownSettings = ownSettings || ofPlugin;
        if (forTransfer && (f.name == kSettingsName || ofPlugin)) {
            QTemporaryDir temporary;
            QFile ini(temporary.filePath(kSettingsName));
            if (!temporary.isValid() || !ini.open(QIODevice::WriteOnly) || ini.write(bytes) != bytes.size()
                || !ini.flush()) {
                ok = false;
                break;
            }
            ini.close();
            if (!(ofPlugin ? localPluginSettings(ini.fileName()) : localSettings(ini.fileName())) || !ini.open(QIODevice::ReadOnly)) {
                ok = false;
                break;
            }
            bytes = ini.readAll();
        }
        const QByteArray name = f.name.toUtf8();
        addHash(hash, f.name, bytes);
        if (!ofPlugin)
            addHash(changes, f.name, bytes);
        else if (!f.name.endsWith(u"/state.ini"_s, Qt::CaseInsensitive)) // a plugin's window sizes
            addHash(changes, f.name, withoutRemembered(bytes));
        if (!mz_zip_writer_add_mem(&zip.archive, name.constData(), bytes.constData(), static_cast<size_t>(bytes.size()),
                kPacked)) {
            ok = false;
            break;
        }
    }
    // Sealed already: its bytes are the same for the same passwords
    // (BackupSecrets.h), so an unchanged backup keeps its hash.
    const bool secrets = !sealedSecrets.isEmpty();
    if (ok && secrets) {
        const QByteArray name = kSecretsName.toUtf8();
        addHash(hash, kSecretsName, sealedSecrets);
        addHash(changes, kSecretsName, sealedSecrets);
        ok = sealedSecrets.size() <= kMaxSecretsBytes
            && mz_zip_writer_add_mem(&zip.archive, name.constData(), sealedSecrets.constData(),
                static_cast<size_t>(sealedSecrets.size()), MZ_NO_COMPRESSION);
    }
    const QStringList officialPlugins = normalizeLibraryPlugins(libraryPlugins);
    if (ok && !officialPlugins.isEmpty()) {
        addLibraryPluginsHash(hash, officialPlugins);
        addLibraryPluginsHash(changes, officialPlugins);
    }
    Packed packed;
    packed.hash = QString::fromLatin1(hash.result().toHex());
    packed.changes = QString::fromLatin1(changes.result().toHex());
    QJsonObject manifest {
        {u"app"_s, u"WinShun"_s},
        // The oldest format that reads it all: a Win顺 older than that says
        // "update" (unpack), and takes no part of it.
        {u"format"_s, !officialPlugins.isEmpty() ? 4 : ownSettings ? 3 : secrets ? 2 : 1},
        {u"version"_s, version},
        {u"created"_s, when.toString(Qt::ISODate)},
        {u"computer"_s, computer.isEmpty() ? computerName() : computer},
        {u"hash"_s, packed.hash},
        {u"changes"_s, packed.changes},
        {u"portable"_s, forTransfer},
    };
    if (!officialPlugins.isEmpty()) {
        QJsonArray arr;
        for (const QString& id : officialPlugins)
            arr.append(id);
        manifest.insert(kLibraryPluginsKey, arr);
    }
    if (asked)
        manifest.insert(u"asked"_s, true);
    const QByteArray json = QJsonDocument(manifest).toJson();
    ok = ok
        && mz_zip_writer_add_mem(&zip.archive, "backup.json", json.constData(),
            static_cast<size_t>(json.size()), kPacked);
    void* buffer = nullptr;
    size_t size = 0;
    ok = ok && mz_zip_writer_finalize_heap_archive(&zip.archive, &buffer, &size);
    mz_zip_writer_end(&zip.archive);
    if (!ok) {
        if (buffer)
            mz_free(buffer);
        return {};
    }
    packed.zip = QByteArray(static_cast<const char*>(buffer), static_cast<qsizetype>(size));
    mz_free(buffer);
    return packed;
}

QString fileName(const QDateTime& when)
{
    return kPrefix + when.toString(kTimeFormat) + u".zip"_s;
}

QList<Found> list(const QString& folder)
{
    QList<Found> found;
    const QDir dir(folder);
    for (const QFileInfo& info : dir.entryInfoList({kPrefix + u"*.zip"_s}, QDir::Files)) {
        const QString stamp = info.completeBaseName().mid(kPrefix.size());
        const QDateTime when = QDateTime::fromString(stamp, kTimeFormat);
        if (when.isValid())
            found.append({info.filePath(), when});
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.when > b.when; });
    return found;
}

QString hashOf(const QString& path)
{
    return manifestAt(path).value(u"hash"_s).toString();
}

QString changesOf(const QString& path)
{
    const QJsonObject manifest = manifestAt(path);
    const QString changes = manifest.value(u"changes"_s).toString();
    return changes.isEmpty() ? manifest.value(u"hash"_s).toString() : changes;
}

QStringList differences(const QString& path, const Packed& packed)
{
    const auto entries = [](const QByteArray& bytes, QStringList& pluginsOut) {
        QMap<QString, std::pair<mz_uint32, mz_uint64>> found;
        Zip zip;
        zip.reading = mz_zip_reader_init_mem(&zip.archive, bytes.constData(), static_cast<size_t>(bytes.size()), 0);
        if (zip.reading)
            parseLibraryPlugins(manifestOf(zip), pluginsOut);
        for (mz_uint i = 0; zip.reading && i < mz_zip_reader_get_num_files(&zip.archive); ++i) {
            mz_zip_archive_file_stat stat;
            const QString name = safeName(zip, i);
            if (!name.isEmpty() && name != kManifest && mz_zip_reader_file_stat(&zip.archive, i, &stat))
                found.insert(name, {stat.m_crc32, stat.m_uncomp_size});
        }
        return found;
    };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxZipBytes)
        return {};
    QStringList beforePlugins;
    QStringList afterPlugins;
    const auto before = entries(file.readAll(), beforePlugins);
    const auto after = entries(packed.zip, afterPlugins);
    QStringList differ;
    for (auto it = after.begin(); it != after.end(); ++it) {
        if (!before.contains(it.key()) || before.value(it.key()) != it.value())
            differ.append(it.key());
    }
    for (auto it = before.begin(); it != before.end(); ++it) {
        if (!after.contains(it.key()))
            differ.append(it.key());
    }
    for (const QString& id : afterPlugins) {
        if (!beforePlugins.contains(id))
            differ.append(u"plugin:"_s + id);
    }
    for (const QString& id : beforePlugins) {
        if (!afterPlugins.contains(id))
            differ.append(u"plugin:"_s + id);
    }
    return differ;
}

QString computerOf(const QString& path)
{
    return manifestAt(path).value(u"computer"_s).toString();
}

std::optional<Found> newestOf(const QString& folder, const QString& computer)
{
    for (const Found& found : list(folder)) {
        if (computerOf(found.path).compare(computer, Qt::CaseInsensitive) == 0)
            return found;
    }
    return std::nullopt;
}

bool insideFolder(const QString& path, const QString& folder)
{
    if (path.isEmpty() || folder.isEmpty() || !QFileInfo(path).isAbsolute())
        return false;
    const QString native = QDir::fromNativeSeparators(path);
    if (native.contains(u"/../"_s) || native.endsWith(u"/.."_s))
        return false;
    const QString clean = QDir::cleanPath(native);
    const QString cleanFolder = QDir::cleanPath(QDir::fromNativeSeparators(folder));
    const QString base = cleanFolder.endsWith(u'/') ? cleanFolder : cleanFolder + u'/';
    if (!clean.startsWith(base, Qt::CaseInsensitive))
        return false;
    const QString relative = clean.mid(base.size());
    return !relative.isEmpty() && !hasLinkedParent(cleanFolder, relative);
}

namespace {

// The backups in `folder` thinned as `retention` says, after `written` went in.
void thin(const QString& folder, const QString& written, Retention retention)
{
    struct Seen {
        Found found;
        QString computer;
        bool asked;
    };
    QList<Seen> backups; // newest first
    for (const Found& found : list(folder)) {
        const QJsonObject manifest = manifestAt(found.path);
        backups.append({found, manifest.value(u"computer"_s).toString().toLower(), manifest.value(u"asked"_s).toBool()});
    }
    if (retention.coalesce) {
        const QString writer = computerOf(written).toLower();
        QList<qsizetype> recent; // the writer's three newest
        for (qsizetype i = 0; i < backups.size() && recent.size() < 3; ++i) {
            if (backups[i].computer == writer)
                recent.append(i);
        }
        if (recent.size() == 3 && !backups[recent[1]].asked
            && backups[recent[2]].found.when.secsTo(backups[recent[0]].found.when) < 3600) {
            QFile::remove(backups[recent[1]].found.path);
            backups.removeAt(recent[1]);
        }
    }
    // Only the newest kept, of each computer's (two may share the folder).
    QHash<QString, int> kept;
    for (const Seen& backup : std::as_const(backups)) {
        if (++kept[backup.computer] > retention.keep)
            QFile::remove(backup.found.path);
    }
}

} // namespace

QString write(const QString& folder, const Packed& packed, const QDateTime& when, Retention retention)
{
    if (packed.zip.isEmpty())
        return tr("有文件读不出来");
    if (!QDir().mkpath(folder))
        return tr("建不了文件夹 %1").arg(QDir::toNativeSeparators(folder));
    const QDir dir(folder);
    QDateTime stamp = when;
    while (QFileInfo::exists(dir.filePath(fileName(stamp))))
        stamp = stamp.addSecs(1);
    const QString target = dir.filePath(fileName(stamp));
    const QString problem = exportTo(target, packed);
    if (!problem.isEmpty())
        return problem;
    thin(folder, target, retention);
    // No ".part" left over by one cut short.
    for (const QFileInfo& info : dir.entryInfoList({kPrefix + u"*.zip.part"_s}, QDir::Files))
        QFile::remove(info.filePath());
    return {};
}

bool patiently(const std::function<bool()>& attempt)
{
    // By time, not by count: one attempt on an unreachable share is itself slow.
    const QDeadlineTimer deadline(2000);
    while (!attempt()) {
        if (deadline.hasExpired())
            return false;
        QThread::msleep(20);
    }
    return true;
}

QString exportTo(const QString& path, const Packed& packed)
{
    if (packed.zip.isEmpty())
        return tr("有文件读不出来");
    const bool written = patiently([&] {
        QSaveFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(packed.zip) == packed.zip.size() && file.commit();
    });
    return written ? QString() : tr("写不进 %1").arg(QDir::toNativeSeparators(path));
}

QString unpack(const QString& path, const QString& folder)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return tr("打不开 %1").arg(QDir::toNativeSeparators(path));
    if (file.size() > kMaxZipBytes)
        return tr("这不是 Win顺 的备份");
    const QByteArray bytes = file.readAll();
    file.close();
    Zip zip;
    zip.reading = mz_zip_reader_init_mem(&zip.archive, bytes.constData(), static_cast<size_t>(bytes.size()), 0);
    const QJsonObject manifest = zip.reading ? manifestOf(zip) : QJsonObject();
    if (manifest.isEmpty())
        return tr("这不是 Win顺 的备份");
    if (manifest.value(u"kind"_s).toString() == u"clipboard") // ClipBackupFiles.h
        return tr("这是剪贴板历史的备份，不是设置的；请到 设置 › 剪贴板 里还原");
    // 2: with secrets.bin (0.54.0). 3: with the plugins' own settings files (pluginSettings).
    // 4: with official library plugin IDs recorded in backup.json instead of binaries.
    if (const QJsonValue format = manifest.value(u"format"_s);
        format != QJsonValue(1) && format != QJsonValue(2) && format != QJsonValue(3) && format != QJsonValue(4))
        return tr("不支持这个备份格式，请更新 Win顺 后再试");
    QStringList officialPlugins;
    if (!parseLibraryPlugins(manifest, officialPlugins))
        return tr("备份文件已损坏");
    static const QRegularExpression digest(u"^[0-9a-f]{64}$"_s);
    const QString expected = manifest.value(u"hash"_s).toString();
    if (!digest.match(expected).hasMatch())
        return tr("备份文件已损坏");

    struct Entry {
        mz_uint index;
        QString name;
    };
    QList<Entry> entries;
    QSet<QString> names;
    quint64 total = 0;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip.archive); ++i) {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip.archive, i, &stat))
            return tr("备份文件已损坏");
        if (mz_zip_reader_is_file_a_directory(&zip.archive, i))
            continue;
        const QString name = safeName(zip, i);
        if (name.isEmpty() || names.contains(name.toCaseFolded()))
            return tr("备份文件已损坏");
        names.insert(name.toCaseFolded());
        if (name == kManifest)
            continue;
        if (!payloadName(name) || stat.m_uncomp_size > static_cast<quint64>(kMaxZipBytes) - total
            || (name.startsWith(u"data/plugins/"_s) && stat.m_uncomp_size > static_cast<quint64>(kMaxFileBytes))
            || (name == kSecretsName && stat.m_uncomp_size > static_cast<quint64>(kMaxSecretsBytes)))
            return tr("备份文件已损坏");
        total += stat.m_uncomp_size;
        entries.append({i, name});
    }
    if (!names.contains(kSettingsName.toCaseFolded()))
        return tr("备份文件已损坏");
    QDir(folder).removeRecursively();
    if (!QDir().mkpath(folder))
        return tr("建不了文件夹 %1").arg(QDir::toNativeSeparators(folder));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const Entry& e : entries) {
        const QString target = folder + u'/' + e.name;
        if (!QDir().mkpath(QFileInfo(target).path()))
            return tr("写不进 %1").arg(QDir::toNativeSeparators(folder));
        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip.archive, e.index, &size, 0);
        if (!data)
            return tr("备份文件已损坏");
        const QByteArray content(static_cast<const char*>(data), static_cast<qsizetype>(size));
        mz_free(data);
        addHash(hash, e.name, content);
        QFile out(target);
        const bool written = out.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && out.write(content) == content.size() && out.flush();
        if (!written)
            return tr("写不进 %1").arg(QDir::toNativeSeparators(folder));
    }
    addLibraryPluginsHash(hash, officialPlugins);
    if (QString::fromLatin1(hash.result().toHex()) != expected)
        return tr("备份文件已损坏");
    QSettings settings(QDir(folder).filePath(kSettingsName), QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    if (settings.allKeys().isEmpty() || settings.status() != QSettings::NoError)
        return tr("备份文件已损坏");
    QFile metadata(QDir(folder).filePath(kManifest));
    const QByteArray json = QJsonDocument(manifest).toJson();
    if (!metadata.open(QIODevice::WriteOnly) || metadata.write(json) != json.size() || !metadata.flush())
        return tr("写不进 %1").arg(QDir::toNativeSeparators(folder));
    return {};
}

Summary describe(const QString& staged)
{
    const QJsonObject manifest = stagedManifest(staged);
    Summary summary;
    summary.created = QDateTime::fromString(manifest.value(u"created"_s).toString(), Qt::ISODate);
    summary.version = manifest.value(u"version"_s).toString();
    summary.computer = manifest.value(u"computer"_s).toString();
    summary.portable = manifest.value(u"portable"_s).toBool();
    summary.parts = Part::Settings | Part::Places;
    parseLibraryPlugins(manifest, summary.libraryPlugins);
    if (!summary.libraryPlugins.isEmpty())
        summary.parts |= Part::Plugins;
    const QDir dir(staged);
    for (const File& file : collectFiles(dir.filePath(kSettingsName), dir.filePath(u"data"_s), true))
        summary.parts |= partOfFile(file.name);
    if (QFileInfo(dir.filePath(kSecretsName)).isFile())
        summary.parts |= Part::Secrets;
    QSettings settings(dir.filePath(kSettingsName), QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    const QStringList groups = settings.childGroups();
    if (std::ranges::any_of(groups, [](const QString& g) { return partOfKey(g + u"/x"_s) == Part::Plugins; }))
        summary.parts |= Part::Plugins;
    return summary;
}

QString choose(const QString& staged, Parts parts)
{
    QJsonObject manifest = stagedManifest(staged);
    if (manifest.isEmpty())
        return tr("备份文件已损坏");
    manifest.insert(kChosen, static_cast<int>(parts.toInt()));
    const QByteArray json = QJsonDocument(manifest).toJson();
    const bool written = patiently([&] {
        QSaveFile file(QDir(staged).filePath(kManifest));
        return file.open(QIODevice::WriteOnly) && file.write(json) == json.size() && file.commit();
    });
    return written ? QString() : tr("写不进 %1").arg(QDir::toNativeSeparators(staged));
}

QString apply(const QString& staged, const QString& settingsFile, const QString& dataFolder)
{
    const QDir dir(staged);
    const QString ini = dir.filePath(kSettingsName);
    if (!QFileInfo(ini).isFile())
        return tr("备份文件已损坏");
    QFile metadata(dir.filePath(kManifest));
    const QJsonObject manifest
        = metadata.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(metadata.readAll()).object() : QJsonObject();
    const QJsonValue chosen = manifest.value(kChosen);
    const Parts parts = chosen.isDouble() ? Parts::fromInt(static_cast<unsigned>(chosen.toInt())) & kEveryPart : kEveryPart;
    // The settings file: the backup's as it is when all its parts are
    // taken, merged with the one there is otherwise, not touched when none.
    const Parts inSettings = Part::Settings | Part::Places | Part::Plugins;
    const bool settingsTaken = (parts & inSettings) != Parts();
    if ((parts & inSettings) != inSettings && settingsTaken
        && !patiently([&] { return mergeSettings(ini, settingsFile, parts); }))
        return tr("写不进 %1").arg(QDir::toNativeSeparators(staged));
    if (settingsTaken && manifest.value(u"portable"_s).toBool() && !localSettings(ini, settingsFile))
        return tr("写不进 %1").arg(QDir::toNativeSeparators(staged));

    struct Change {
        QString from;
        QString to;
        QString before;
        bool existed;
    };
    QTemporaryDir previous(dir.filePath(u"previous-XXXXXX"_s));
    if (!previous.isValid())
        return tr("写不进 %1").arg(QDir::toNativeSeparators(staged));
    QList<Change> changes;
    const QString plugins = pluginstorage::folder(dataFolder);
    const QList<File> files = collectFiles(ini, dir.filePath(u"data"_s), true);
    for (const File& file : files) {
        const bool isSettings = file.name == kSettingsName;
        if (isSettings ? !settingsTaken : !parts.testFlag(partOfFile(file.name)))
            continue;
        const QString relative = isSettings ? QFileInfo(settingsFile).fileName() : file.name.mid(5);
        const bool plugin = !isSettings && relative.startsWith(u"plugins/"_s);
        const QString root = isSettings ? QFileInfo(settingsFile).absolutePath() : plugin ? plugins : dataFolder;
        if (root.isEmpty())
            return tr("写不进 %1").arg(dataFolder);
        const QString local = plugin ? relative.mid(8) : relative;
        const QString target = QDir(root).filePath(local);
        const QString before = previous.filePath(file.name);
        const bool existed = QFileInfo::exists(target);
        if ((plugin && (QFileInfo(root).isJunction() || QFileInfo(root).isSymLink()))
            || hasLinkedParent(root, local) || QFileInfo(target).isDir() || !QDir().mkpath(QFileInfo(target).path())
            || (existed && (!QDir().mkpath(QFileInfo(before).path()) || !QFile::copy(target, before))))
            return tr("写不进 %1").arg(QDir::toNativeSeparators(target));
        // From another computer: what a plugin's settings keep of this one stays.
        if (!isSettings && pluginSettings(relative) && manifest.value(u"portable"_s).toBool() && !localPluginSettings(file.path, target))
            return tr("写不进 %1").arg(QDir::toNativeSeparators(staged));
        changes.append({file.path, target, before, existed});
    }
    QStringList officialPlugins;
    if (parts.testFlag(Part::Plugins) && parseLibraryPlugins(manifest, officialPlugins) && !officialPlugins.isEmpty()) {
        QJsonArray arr;
        for (const QString& id : officialPlugins)
            arr.append(id);
        const QString pendingFrom = previous.filePath(kPendingPluginsName + u".new"_s);
        QFile pendingOut(pendingFrom);
        const QByteArray payload = QJsonDocument(QJsonObject {{u"plugins"_s, arr}}).toJson();
        if (!pendingOut.open(QIODevice::WriteOnly | QIODevice::Truncate)
            || pendingOut.write(payload) != payload.size() || !pendingOut.flush())
            return tr("写不进 %1").arg(QDir::toNativeSeparators(staged));
        pendingOut.close();
        const QString target = QDir(dataFolder).filePath(kPendingPluginsName);
        const QString before = previous.filePath(kPendingPluginsName);
        const bool existed = QFileInfo::exists(target);
        if (hasLinkedParent(dataFolder, kPendingPluginsName) || QFileInfo(target).isDir()
            || !QDir().mkpath(dataFolder)
            || (existed && !QFile::copy(target, before)))
            return tr("写不进 %1").arg(QDir::toNativeSeparators(target));
        changes.append({pendingFrom, target, before, existed});
    }
    for (qsizetype i = 0; i < changes.size(); ++i) {
        if (copyAtomic(changes[i].from, changes[i].to))
            continue;
        bool rolledBack = true;
        for (qsizetype j = i; j-- > 0;) {
            const Change& change = changes[j];
            const bool restored = change.existed ? copyAtomic(change.before, change.to) : QFile::remove(change.to);
            rolledBack = restored && rolledBack;
        }
        if (!rolledBack) {
            previous.setAutoRemove(false);
            return tr("恢复未完成，原配置副本保留在 %1").arg(QDir::toNativeSeparators(previous.path()));
        }
        return tr("恢复失败，已保留原来的设置：%1").arg(QDir::toNativeSeparators(changes[i].to));
    }
    metadata.close();
    // Left behind, it would be put in place again by the next start.
    patiently([&] { return QDir(staged).removeRecursively(); });
    return {};
}

} // namespace ws::backupfiles
