#pragma once

#include <QByteArray>
#include <QJsonValue>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

class QSettings;

namespace ws {
struct FavoritesFile;
}

// Several computers' settings and favorites kept the same (多台电脑同步): the
// data and how two of it become one. Each computer writes one file of its
// own, "WinShun-sync-<device>.json", into a place they all reach (a synced
// folder, or the cloud backup plugin's WebDAV or GitHub) and reads the
// others'; no file is ever written by two. The file lists every setting,
// favorite and group with when it was last changed there, so a merge goes
// item by item: the later change wins, and what two computers changed in
// different places is all kept. What a computer had when sync was turned on
// gives way to any change, and to what a computer that started earlier had:
// the first one's settings are the ones taken over, favorites of both kept.
// Qt Core and wscore only: the service (SettingsSync.h) and the tests use it.
namespace ws::settingssync {

struct Entry {
    QJsonValue value; // what it is; nothing once removed
    qint64 time = 0; // ms since 1970: of the last change, or of turning sync on
    bool initial = false; // as it was when sync was turned on, not changed since
    bool removed = false;
    friend bool operator==(const Entry&, const Entry&) = default;
};
using Entries = QMap<QString, Entry>;
// What a computer has now, by the same keys: "ini:<Group/Key>" a setting,
// "list:<Group>" a list kept in the settings file (one item as a whole),
// "fav:<path>", "group:<id>", "favorites:order", "favorites:groups".
using Values = QMap<QString, QJsonValue>;

// What a computer remembers between rounds.
struct Ledger {
    QString device; // random; names this computer's file
    QString version; // Win顺's at the last look: a new one's new settings are no one's change
    bool started = false;
    Entries entries;
    QMap<QString, QString> seen; // a hash of the value here, by key; none: not here
};

// What is here now taken into the ledger: what differs from what was seen
// last was changed here, at `now`. `kept`: keys here that are this
// computer's own now (settingsValues).
void note(Ledger& ledger, const Values& here, qint64 now, const QString& version, const QStringList& kept = {});
// Another computer's entries merged in; the keys whose value this computer
// has to change. Without `favorites`, theirs are not taken.
QStringList merge(Ledger& ledger, const Entries& theirs, bool favorites = true);
// After those changes: what is here now is what was seen.
void settle(Ledger& ledger, const Values& here);
// The favorites and groups dropped from what is remembered (收藏也同步 off):
// nothing is said of them to the others, and when they come again they join
// as a new computer's (note).
void forgetFavorites(Ledger& ledger);

// Whether a key of the settings file goes to other computers. Not what is of
// the computer: where it searches and backs up, its proxy, its file manager
// and terminal, the size of its screen's interface, which plugins are on,
// hints already shown.
bool travels(const QString& iniKey);
// The settings that go; in `kept`, those that would but for naming a folder here.
Values settingsValues(const QString& iniFile, QStringList* kept = nullptr);
// The settings among `keys` as the ledger has them, written into `settings`.
void writeSettings(QSettings& settings, const Entries& entries, const QStringList& keys);

Values favoriteValues(const FavoritesFile& favorites);
bool isFavoriteKey(const QString& key);
// Two groups of one name (each computer made its own 工作) made one, the one
// with the smaller id; the keys changed by that.
QStringList joinGroups(Ledger& ledger, qint64 now);
// The favorites as the ledger has them; `here` gives the order of any the
// ledger's order does not name.
FavoritesFile favoritesOf(const Ledger& ledger, const FavoritesFile& here);

// A computer's file.
struct Published {
    QString device;
    QString computer;
    Entries entries;
};
QString fileName(const QString& device);
bool isFileName(const QString& name);
QByteArray pack(const Ledger& ledger, const QString& computer);
// Of the entries alone: the same ones give the same hash.
QString hashOf(const Entries& entries);
std::optional<Published> unpack(const QByteArray& bytes);

// The ledger on disk (data/sync/state.json), with what the settings page says.
struct State {
    Ledger ledger;
    QString computer; // whose: a data folder copied to another computer starts anew
    QStringList others; // the computers whose files were read
    qint64 received = 0; // when something of another's was last taken
    QString from; // and whose
};
State readState(const QString& path);
bool writeState(const QString& path, const State& state);

} // namespace ws::settingssync
