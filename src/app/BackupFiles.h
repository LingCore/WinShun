#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QFlags>
#include <QList>
#include <QString>

#include <functional>
#include <optional>

// What a backup of the settings holds and how it is written (GitHub #17):
// one zip a backup, "WinShun-2026-10-13-194700.zip", in a folder the user
// chose. Inside, "WinShun.ini" (the settings), "data/…" (files of the data
// folder, below), perhaps "secrets.bin" (the plugins' passwords, sealed
// with the backup password: BackupSecrets.h) and "backup.json" (when, which
// version, from which computer, a hash of the rest).
// Qt Core and miniz only: the backup service (Backup.h) and the tests use it.
namespace ws::backupfiles {

inline constexpr int kKept = 10; // backups kept in the folder unless asked otherwise; older ones go
inline constexpr qint64 kMaxFileBytes = 16 << 20; // a plugin's data file larger than this is left out

// The parts a restore takes or leaves (GitHub #502). Every key of the
// settings file and every file of a backup is in exactly one of them.
enum class Part : unsigned {
    Settings = 0x01, // the rest of the settings file, and the pictures chosen for web shortcuts
    Places = 0x02, // where to search: the drives, folders and network shares, the folders left out, portable apps' folders
    Favorites = 0x04, // favorites.json, dialog-pins.txt
    // [Plugin.<id>] and [Plugins] of the settings, the plugins added (data/plugins) and
    // the plugins' own settings files (data/plugins/<id>.data/*.ini, such as the screenshot's capture.ini)
    Plugins = 0x08,
    Secrets = 0x10, // secrets.bin
};
Q_DECLARE_FLAGS(Parts, Part)
inline constexpr Parts kEveryPart = Parts::fromInt(0x1f);
Part partOfKey(QStringView key); // "Index/Folders": Places
Part partOfFile(QStringView name); // "data/favorites.json": Favorites; WinShun.ini: Settings (its keys go by partOfKey)

struct File {
    QString name; // in the zip: "WinShun.ini", "data/favorites.json"
    QString path; // on disk
    friend bool operator==(const File&, const File&) = default;
};

// The files of a backup: the settings file, and from the data folder the
// favorites, the dialog pins, the pictures chosen for web shortcuts, each
// plugin's own .ini settings file, and third-party plugins added (no logs,
// nothing over kMaxFileBytes). Official plugins ("winshun.*") are listed by
// ID in backup.json instead of packing their binaries (libraryPlugins). Not
// the indexes (rebuilt from the disks), not the clipboard or search history
// (private, and changing all the time), not window places, not the plugins'
// caches ("<id>.data"). Plugins' passwords stay in the Credential Manager.
QList<File> collect(const QString& settingsFile, const QString& dataFolder);
// Official plugins ("winshun.*") installed under `dataFolder/plugins` (each
// with a plugin.json, not ".data" or ".old-*" folders), sorted by id.
QStringList libraryPlugins(const QString& dataFolder);
// Official plugins a backup restore asked to reinstall from the plugin library
// (`restore-plugins.json` in `dataFolder`); saving an empty list removes it.
QStringList pendingLibraryPlugins(const QString& dataFolder);
void savePendingLibraryPlugins(const QString& dataFolder, const QStringList& ids);

// The files packed, with backup.json; and the hash of their names and
// contents (the same files give the same hash). Empty when one cannot be read.
struct Packed {
    QByteArray zip;
    QString hash;
    // The same without what only remembers how something was last used (a
    // plugin's window sizes, the screenshot's last drawing tool): another
    // backup is made when this differs.
    QString changes;
};
// A transfer leaves out this computer's backup/index locations and saved
// Windows integration state. On import, those are kept from the target PC.
// `sealedSecrets` (BackupSecrets.h), when there are any, go in as
// "secrets.bin", and the backup is then of format 2: a Win顺 from before
// 0.54.0 says it is too old for it instead of calling it damaged.
// `computer`: whose it is, empty for this one (the tests make others').
// `asked`: the user asked for this one (立即备份), so it is not thinned out.
// `libraryPlugins`: installed official plugin IDs recorded in backup.json
// (format 4 when non-empty) so restore fetches complete packages from the library.
Packed pack(const QList<File>& files, const QString& version, const QDateTime& when, bool forTransfer = false,
    const QByteArray& sealedSecrets = {}, const QString& computer = {}, bool asked = false,
    const QStringList& libraryPlugins = {});

struct Found {
    QString path;
    QDateTime when; // from the name
};
// The backups in `folder`, newest first.
QList<Found> list(const QString& folder);
// The hash the backup at `path` was written with; empty when it is no backup of ours.
QString hashOf(const QString& path);
// Its Packed::changes; a backup made before that was recorded answers its hash.
QString changesOf(const QString& path);
// The files of `packed` that the backup at `path` does not have as they are,
// and those it has that are gone: for the log, to tell why another was made.
QStringList differences(const QString& path, const Packed& packed);
// The computer that made the backup at `path`; empty when it does not say.
QString computerOf(const QString& path);
// The newest backup in `folder` that `computer` made: two computers may back
// up into one synced folder.
std::optional<Found> newestOf(const QString& folder, const QString& computer);
// "WinShun-2026-10-13-194700.zip"
QString fileName(const QDateTime& when);

// How a write thins the folder: of each computer's backups the newest `keep`
// stay. With `coalesce` (the user's own folder, GitHub #728), of three of the
// writer's within an hour the middle one goes, unless the user asked for it.
struct Retention {
    int keep = kKept;
    bool coalesce = false;
};

// Writes `packed` atomically into `folder` as the backup of `when`, using
// the next free second on a name collision, then thins it as `retention`
// says. Empty on success, else why.
QString write(const QString& folder, const Packed& packed, const QDateTime& when, Retention retention = {});

// `path` is a file inside `folder` (a plugin's data folder).
bool insideFolder(const QString& path, const QString& folder);

// Windows refuses to rename, delete or replace what was written a moment ago
// while something else has it open (the antivirus reading a new file). Tries
// `attempt`, which says whether it did it, again for up to two seconds. Not
// for the GUI thread once a window is up.
bool patiently(const std::function<bool()>& attempt);

// A single, user-named export, saved atomically without pruning its folder.
QString exportTo(const QString& path, const Packed& packed);

// Unpacks the backup at `path` into `folder` (made here): "WinShun.ini",
// "data\…" and "secrets.bin". Only those names are taken; a path that
// leaves the folder fails the whole backup. Empty on success, else why.
QString unpack(const QString& path, const QString& folder);

// What an unpacked backup is: when and where it was made, and the parts it
// has (Settings and Places always: the settings file holds them, a key it
// lacks is a default).
struct Summary {
    QDateTime created;
    QString version;
    QString computer; // empty in a backup from before 0.54.0
    bool portable = false; // made to take to another computer (导出备份, the cloud)
    Parts parts;
    QStringList libraryPlugins; // official plugin IDs to reinstall from the plugin library
};
Summary describe(const QString& staged);
// The computer's name as backups record it.
QString computerName();

// The parts apply() is to put in place (all of them unless said).
QString choose(const QString& staged, Parts parts);

// Puts an unpacked backup (`staged`, as unpack() left it) in place, the
// parts chosen: its settings over `settingsFile` (the keys of the parts
// left out as they are), its data\… into `dataFolder`, file by file (what
// the backup lacks stays). secrets.bin is not touched: the restore opens it
// before the restart (Backup). A failed replacement rolls back the files
// already replaced; the staged backup is kept on failure. Empty on success,
// else why. `staged` is removed only after success.
QString apply(const QString& staged, const QString& settingsFile, const QString& dataFolder);

} // namespace ws::backupfiles

Q_DECLARE_OPERATORS_FOR_FLAGS(ws::backupfiles::Parts)
