#include "SettingsSyncFiles.h"

#include "Favorites.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::settingssync {

namespace {

const QString kSetting = u"ini:"_s;
const QString kList = u"list:"_s;
const QString kFavorite = u"fav:"_s;
const QString kGroup = u"group:"_s;
const QString kOrder = u"favorites:order"_s;
const QString kGroupOrder = u"favorites:groups"_s;
const QString kFilePrefix = u"WinShun-sync-"_s;
constexpr qint64 kMaxFileBytes = 8 << 20;

// Arrays of the settings file: their entries are numbered, so one computer's
// second is not the other's second. Each list goes as a whole.
constexpr const char16_t* kLists[] {u"AppNames", u"FileTypes", u"QuickFilters"};

// Whole sections that are the computer's own. The cloud backup plugin's is
// how the files travel: set up on each computer by itself.
constexpr const char16_t* kLocalSections[] {u"Setup", u"Proxy", u"Backup", u"Sync", u"Shares", u"Network", u"Mcp",
    u"Plugins", u"WebSearch", u"Plugin.winshun.cloudbackup"};

constexpr const char16_t* kLocalKeys[] {
    // where it searches, and how it reads those disks
    u"Index/Scope", u"Index/Folders", u"Index/Drives", u"Index/Folder", u"Index/ExcludedPaths",
    u"Index/IncludeRemovableDrives", u"Index/RescanOnStartup", u"Index/Access", u"Index/FolderVerifyHours",
    u"Index/FollowIndexedLinks", u"Index/FolderHintDismissed", u"Apps/PortableFolders", u"Content/Index",
    u"Content/IndexPaused", u"Content/IndexWhenIdle", u"Content/IncludeSystemFolders", u"Content/Folders",
    u"Content/DefaultsVersion", u"Results/PreferredFolders", u"Results/NewestFolders",
    // what is installed on it, and what Win顺 put into its Windows
    u"Launcher/FileManager", u"Launcher/FileManagerOpenCommand", u"Launcher/FileManagerRevealCommand",
    u"Results/Terminal", u"Results/TerminalCommand", u"Launcher/ExplorerMenu", u"Launcher/UriProtocol",
    u"Launcher/FolderMenuOpusBefore", u"Launcher/FolderMenuOpusMiddleBefore", u"Launcher/FolderMenuOpusSingleMiddleBefore",
    u"Capture/PrintScreenBefore", u"Capture/Enabled",
    // its screen and graphics, and where its panel's parts are
    u"Launcher/Renderer", u"Appearance/UiSize", u"Clipboard/UiSize", u"Panel/Columns", u"Panel/ColumnsRevision", u"Panel/SidebarVisible",
    u"Panel/FiltersOnTop",
    // the id of a group in its own clipboard history; once-only notes
    u"Clipboard/OpenTab", u"Launcher/ShortcutAgain",
    // which works the 拾穗计划 page has shown on this computer
    u"Gleaning/SeenWorks"};

bool isList(QStringView section)
{
    return std::ranges::any_of(kLists, [&](const char16_t* name) { return section.compare(QStringView(name), Qt::CaseInsensitive) == 0; });
}

QString sectionOf(const QString& key)
{
    return key.left(key.indexOf(u'/'));
}

// A path on this computer's disks or shares.
bool isLocalPath(QStringView value)
{
    return (value.size() >= 3 && value[0].isLetter() && value[1] == u':' && (value[2] == u'\\' || value[2] == u'/'))
        || value.startsWith(u"\\\\");
}

// A plugin's setting that names a folder or a program here (a save folder, a
// browser) stays here, whatever the plugin calls it.
bool holdsLocalPath(const QString& key, const QVariant& value)
{
    if (!key.startsWith(u"Plugin."_s))
        return false;
    if (value.metaType().id() == QMetaType::QStringList) {
        const QStringList list = value.toStringList();
        return std::any_of(list.begin(), list.end(), [](const QString& item) { return isLocalPath(item); });
    }
    return isLocalPath(value.toString());
}

// As the file has it: QSettings gives the type it was set with until it reads
// the file again, and the text after, so both are made the text.
QJsonValue encode(const QVariant& value)
{
    switch (value.metaType().id()) {
    case QMetaType::UnknownType:
        return QJsonValue::Null;
    case QMetaType::QString:
    case QMetaType::Bool:
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Double:
        return value.toString();
    case QMetaType::QStringList: {
        const QStringList list = value.toStringList();
        if (list.isEmpty())
            return QJsonValue::Null;
        if (list.size() == 1)
            return list.first();
        return QJsonArray::fromStringList(list);
    }
    default: {
        QByteArray bytes;
        QDataStream out(&bytes, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_6_0);
        out << value;
        return QJsonObject {{u"qt"_s, QString::fromLatin1(bytes.toBase64())}};
    }
    }
}

QVariant decode(const QJsonValue& value)
{
    if (value.isString())
        return value.toString();
    if (value.isArray()) {
        QStringList list;
        for (const QJsonValue& item : value.toArray())
            list.append(item.toString());
        return list;
    }
    if (value.isObject()) {
        const QByteArray bytes = QByteArray::fromBase64(value.toObject().value(u"qt"_s).toString().toLatin1());
        QDataStream in(bytes);
        in.setVersion(QDataStream::Qt_6_0);
        QVariant read;
        in >> read;
        return read;
    }
    return {};
}

QString hashOfValue(const QJsonValue& value)
{
    const QByteArray json = QJsonDocument(QJsonObject {{u"v"_s, value}}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(json, QCryptographicHash::Sha1).toHex());
}

// Whether `a` is to replace `b`.
bool beats(const Entry& a, const Entry& b)
{
    if (a.initial != b.initial)
        return b.initial; // a change over what was merely there
    if (a.time != b.time)
        return a.initial ? a.time < b.time : a.time > b.time; // who started first; who changed last
    // The same moment: either, but the same one on every computer.
    return hashOfValue(a.removed ? QJsonValue() : a.value) > hashOfValue(b.removed ? QJsonValue() : b.value);
}

// A key of a kind this Win顺 takes.
bool known(const QString& key)
{
    if (key.startsWith(kSetting))
        return travels(key.mid(kSetting.size()));
    if (key.startsWith(kList))
        return isList(QStringView(key).mid(kList.size()));
    return isFavoriteKey(key);
}

QJsonObject entryJson(const Entry& e)
{
    QJsonObject o {{u"t"_s, static_cast<double>(e.time)}};
    if (e.removed)
        o.insert(u"d"_s, true);
    else
        o.insert(u"v"_s, e.value);
    if (e.initial)
        o.insert(u"i"_s, true);
    return o;
}

QJsonObject entriesJson(const Entries& entries)
{
    QJsonObject o;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it)
        o.insert(it.key(), entryJson(it.value()));
    return o;
}

Entries entriesFrom(const QJsonObject& o)
{
    Entries entries;
    for (auto it = o.begin(); it != o.end(); ++it) {
        const QJsonObject e = it.value().toObject();
        Entry entry;
        entry.time = static_cast<qint64>(e.value(u"t"_s).toDouble());
        entry.initial = e.value(u"i"_s).toBool();
        entry.removed = e.value(u"d"_s).toBool();
        if (!entry.removed) {
            if (!e.contains(u"v"_s))
                continue;
            entry.value = e.value(u"v"_s);
        }
        entries.insert(it.key(), entry);
    }
    return entries;
}

} // namespace

void note(Ledger& ledger, const Values& here, qint64 now, const QString& version, const QStringList& kept)
{
    // Here still, but this computer's own now (a plugin's folder picked): not
    // sent, and not removed from the others either.
    for (const QString& key : kept)
        ledger.seen.remove(key);
    // Nothing that appears at the first look, or the first one of a new
    // Win顺 (its new settings, at their defaults), was changed by anyone. Nor
    // were favorites where none were remembered (their sync just turned on):
    // the others' stay as they are, and these join them.
    const bool untouched = !ledger.started || ledger.version != version;
    const bool favoritesJoin = !ledger.entries.contains(kOrder);
    for (auto it = here.cbegin(); it != here.cend(); ++it) {
        const QString hash = hashOfValue(it.value());
        const auto entry = ledger.entries.find(it.key());
        if (entry == ledger.entries.end())
            ledger.entries.insert(it.key(), Entry {it.value(), now, untouched || (favoritesJoin && isFavoriteKey(it.key())), false});
        else if (ledger.seen.value(it.key()) != hash && (entry->removed || entry->value != it.value()))
            *entry = Entry {it.value(), now, false, false};
        ledger.seen.insert(it.key(), hash);
    }
    const QStringList before = ledger.seen.keys();
    for (const QString& key : before) {
        if (here.contains(key))
            continue;
        // A key this Win顺 no longer sends is forgotten, not removed from the others.
        if (known(key))
            ledger.entries.insert(key, Entry {{}, now, false, true});
        else
            ledger.entries.remove(key);
        ledger.seen.remove(key);
    }
    ledger.started = true;
    ledger.version = version;
}

void forgetFavorites(Ledger& ledger)
{
    ledger.entries.removeIf([](const auto& entry) { return isFavoriteKey(entry.key()); });
    ledger.seen.removeIf([](const auto& seen) { return isFavoriteKey(seen.key()); });
}

QStringList merge(Ledger& ledger, const Entries& theirs, bool favorites)
{
    QStringList changed;
    for (auto it = theirs.cbegin(); it != theirs.cend(); ++it) {
        if (!known(it.key()) || (!favorites && isFavoriteKey(it.key())))
            continue;
        const auto ours = ledger.entries.find(it.key());
        if (ours == ledger.entries.end()) {
            ledger.entries.insert(it.key(), it.value());
            if (!it->removed)
                changed.append(it.key());
            continue;
        }
        if (!beats(it.value(), ours.value()))
            continue;
        const bool differs = it->removed != ours->removed || (!it->removed && it->value != ours->value);
        *ours = it.value();
        if (differs)
            changed.append(it.key());
    }
    return changed;
}

void settle(Ledger& ledger, const Values& here)
{
    QMap<QString, QString> seen;
    for (auto it = here.cbegin(); it != here.cend(); ++it) {
        if (ledger.entries.contains(it.key()))
            seen.insert(it.key(), hashOfValue(it.value()));
    }
    ledger.seen = seen;
}

bool travels(const QString& iniKey)
{
    const QString section = sectionOf(iniKey);
    const auto same = [](const QString& a, const char16_t* b) { return a.compare(QStringView(b), Qt::CaseInsensitive) == 0; };
    if (section.isEmpty() || isList(section)
        || std::ranges::any_of(kLocalSections, [&](const char16_t* name) { return same(section, name); })
        || std::ranges::any_of(kLocalKeys, [&](const char16_t* name) { return same(iniKey, name); }))
        return false;
    // Which plugins are on, and what they were allowed, is each computer's:
    // the plugins themselves do not travel, and one that does not use a
    // plugin must not turn it off on one that does. Their settings go.
    if (section.startsWith(u"Plugin."_s)) {
        const QString name = iniKey.mid(section.size() + 1);
        return !same(name, u"Enabled") && !same(name, u"Confirmed") && !same(name, u"Ai");
    }
    // Told once on each computer.
    return !iniKey.endsWith(u"Hinted"_s) && !iniKey.endsWith(u"Asked"_s) && !iniKey.endsWith(u"Told"_s);
}

Values settingsValues(const QString& iniFile, QStringList* kept)
{
    QSettings settings(iniFile, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    Values values;
    QMap<QString, QJsonObject> lists;
    const QStringList keys = settings.allKeys();
    for (const QString& key : keys) {
        const QString section = sectionOf(key);
        if (isList(section)) {
            lists[section].insert(key.mid(section.size() + 1), encode(settings.value(key)));
            continue;
        }
        if (!travels(key))
            continue;
        const QVariant value = settings.value(key);
        if (!holdsLocalPath(key, value))
            values.insert(kSetting + key, encode(value));
        else if (kept)
            kept->append(kSetting + key);
    }
    for (auto it = lists.cbegin(); it != lists.cend(); ++it)
        values.insert(kList + it.key(), it.value());
    return values;
}

void writeSettings(QSettings& settings, const Entries& entries, const QStringList& keys)
{
    for (const QString& key : keys) {
        const auto entry = entries.constFind(key);
        if (entry == entries.cend() || !known(key))
            continue;
        if (key.startsWith(kSetting)) {
            const QString name = key.mid(kSetting.size());
            // This computer's own folder there is not given up for another's choice.
            if (holdsLocalPath(name, settings.value(name)))
                continue;
            if (entry->removed)
                settings.remove(name);
            else
                settings.setValue(name, decode(entry->value));
        } else if (key.startsWith(kList)) {
            const QString section = key.mid(kList.size());
            settings.remove(section);
            if (entry->removed)
                continue;
            const QJsonObject items = entry->value.toObject();
            for (auto it = items.begin(); it != items.end(); ++it)
                settings.setValue(section + u'/' + it.key(), decode(it.value()));
        }
    }
}

bool isFavoriteKey(const QString& key)
{
    return key.startsWith(kFavorite) || key.startsWith(kGroup) || key == kOrder || key == kGroupOrder;
}

Values favoriteValues(const FavoritesFile& favorites)
{
    const QJsonObject file
        = QJsonDocument::fromJson(writeFavoritesFile(favorites.favorites, favorites.order, favorites.groups)).object();
    Values values;
    QJsonArray order;
    for (const QJsonValue& item : file.value(u"favorites"_s).toArray()) {
        const QString key = kFavorite + item.toObject().value(u"path"_s).toString().toLower();
        values.insert(key, item);
        order.append(key);
    }
    QJsonArray groups;
    for (const QJsonValue& group : file.value(u"groups"_s).toArray()) {
        const QString key = kGroup + group.toObject().value(u"id"_s).toString();
        values.insert(key, group);
        groups.append(key);
    }
    QJsonObject how {{u"list"_s, order}};
    for (const QString& name : {u"sort"_s, u"descending"_s, u"manualOrder"_s}) {
        if (file.contains(name))
            how.insert(name, file.value(name));
    }
    values.insert(kOrder, how);
    values.insert(kGroupOrder, groups);
    return values;
}

QStringList joinGroups(Ledger& ledger, qint64 now)
{
    QStringList changed;
    QMap<QString, QString> named; // folded name -> the id kept
    QMap<QString, QString> moved; // id given up -> the id kept
    for (auto it = ledger.entries.lowerBound(kGroup); it != ledger.entries.end() && it.key().startsWith(kGroup); ++it) {
        if (it->removed)
            continue;
        const QJsonObject group = it->value.toObject();
        const QString name = group.value(u"name"_s).toString().toCaseFolded();
        const QString id = group.value(u"id"_s).toString();
        if (const auto kept = named.constFind(name); kept != named.cend()) {
            moved.insert(id, kept.value());
            *it = Entry {{}, now, false, true};
            changed.append(it.key());
        } else {
            named.insert(name, id);
        }
    }
    if (moved.isEmpty())
        return changed;
    for (auto it = ledger.entries.lowerBound(kFavorite); it != ledger.entries.end() && it.key().startsWith(kFavorite); ++it) {
        if (it->removed)
            continue;
        QJsonObject favorite = it->value.toObject();
        const auto to = moved.constFind(favorite.value(u"group"_s).toString());
        if (to == moved.cend())
            continue;
        favorite.insert(u"group"_s, to.value());
        *it = Entry {favorite, now, false, false};
        changed.append(it.key());
    }
    return changed;
}

FavoritesFile favoritesOf(const Ledger& ledger, const FavoritesFile& here)
{
    const auto there = [&](const QString& key) {
        const auto entry = ledger.entries.constFind(key);
        return entry != ledger.entries.cend() && !entry->removed;
    };
    // The keys that start with `prefix`: first as `named`, then as `then`, then the rest.
    const auto ordered = [&](const QString& prefix, const QJsonArray& named, const QStringList& then) {
        QStringList keys;
        QSet<QString> taken;
        const auto take = [&](const QString& key) {
            if (key.startsWith(prefix) && there(key) && !taken.contains(key)) {
                taken.insert(key);
                keys.append(key);
            }
        };
        for (const QJsonValue& key : named)
            take(key.toString());
        for (const QString& key : then)
            take(key);
        for (auto it = ledger.entries.lowerBound(prefix); it != ledger.entries.cend() && it.key().startsWith(prefix); ++it)
            take(it.key());
        return keys;
    };
    const QJsonObject how = there(kOrder) ? ledger.entries.value(kOrder).value.toObject() : QJsonObject();
    const QJsonArray groupOrder = there(kGroupOrder) ? ledger.entries.value(kGroupOrder).value.toArray() : QJsonArray();
    QStringList hereFavorites;
    for (const Favorite& f : here.favorites)
        hereFavorites.append(kFavorite + f.path.toLower());
    QStringList hereGroups;
    for (const FavoriteGroup& g : here.groups)
        hereGroups.append(kGroup + g.id);

    // The file's frame as Win顺 writes it, filled in and read back, so that
    // what comes from another computer is checked as an imported file is.
    QJsonObject file = QJsonDocument::fromJson(writeFavoritesFile({})).object();
    QJsonArray favorites;
    for (const QString& key : ordered(kFavorite, how.value(u"list"_s).toArray(), hereFavorites))
        favorites.append(ledger.entries.value(key).value);
    file.insert(u"favorites"_s, favorites);
    QJsonArray groups;
    for (const QString& key : ordered(kGroup, groupOrder, hereGroups))
        groups.append(ledger.entries.value(key).value);
    if (!groups.isEmpty())
        file.insert(u"groups"_s, groups);
    for (const QString& name : {u"sort"_s, u"descending"_s, u"manualOrder"_s}) {
        if (how.contains(name))
            file.insert(name, how.value(name));
    }
    return readFavoritesFile(QJsonDocument(file).toJson()).value_or(here);
}

QString fileName(const QString& device)
{
    return kFilePrefix + device + u".json"_s;
}

bool isFileName(const QString& name)
{
    // A sync drive's "conflicted copy" of one is not taken.
    static const QRegularExpression shape(u"^WinShun-sync-[0-9a-f]{32}\\.json$"_s);
    return shape.match(name).hasMatch();
}

QByteArray pack(const Ledger& ledger, const QString& computer)
{
    return QJsonDocument(QJsonObject {
                             {u"app"_s, u"WinShun"_s},
                             {u"kind"_s, u"sync"_s},
                             {u"format"_s, 1},
                             {u"device"_s, ledger.device},
                             {u"computer"_s, computer},
                             {u"version"_s, ledger.version},
                             {u"entries"_s, entriesJson(ledger.entries)},
                         })
        .toJson(QJsonDocument::Compact);
}

QString hashOf(const Entries& entries)
{
    const QByteArray json = QJsonDocument(entriesJson(entries)).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(json, QCryptographicHash::Sha256).toHex());
}

std::optional<Published> unpack(const QByteArray& bytes)
{
    if (bytes.size() > kMaxFileBytes)
        return std::nullopt;
    const QJsonObject file = QJsonDocument::fromJson(bytes).object();
    if (file.value(u"app"_s).toString() != u"WinShun" || file.value(u"kind"_s).toString() != u"sync"
        || file.value(u"format"_s).toInt() != 1)
        return std::nullopt;
    Published published {file.value(u"device"_s).toString(), file.value(u"computer"_s).toString(),
        entriesFrom(file.value(u"entries"_s).toObject())};
    if (published.device.isEmpty())
        return std::nullopt;
    return published;
}

State readState(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
    State state;
    state.ledger.device = o.value(u"device"_s).toString();
    state.ledger.version = o.value(u"version"_s).toString();
    state.ledger.started = o.value(u"started"_s).toBool();
    state.ledger.entries = entriesFrom(o.value(u"entries"_s).toObject());
    const QJsonObject seen = o.value(u"seen"_s).toObject();
    for (auto it = seen.begin(); it != seen.end(); ++it)
        state.ledger.seen.insert(it.key(), it.value().toString());
    state.computer = o.value(u"computer"_s).toString();
    for (const QJsonValue& other : o.value(u"others"_s).toArray())
        state.others.append(other.toString());
    state.received = static_cast<qint64>(o.value(u"received"_s).toDouble());
    state.from = o.value(u"from"_s).toString();
    return state;
}

bool writeState(const QString& path, const State& state)
{
    QJsonObject seen;
    for (auto it = state.ledger.seen.cbegin(); it != state.ledger.seen.cend(); ++it)
        seen.insert(it.key(), it.value());
    const QByteArray json = QJsonDocument(QJsonObject {
                                              {u"device"_s, state.ledger.device},
                                              {u"version"_s, state.ledger.version},
                                              {u"started"_s, state.ledger.started},
                                              {u"entries"_s, entriesJson(state.ledger.entries)},
                                              {u"seen"_s, seen},
                                              {u"computer"_s, state.computer},
                                              {u"others"_s, QJsonArray::fromStringList(state.others)},
                                              {u"received"_s, static_cast<double>(state.received)},
                                              {u"from"_s, state.from},
                                          })
                                .toJson(QJsonDocument::Compact);
    // Looked at every minute, changed seldom: written only then.
    if (QFile old(path); old.open(QIODevice::ReadOnly) && old.readAll() == json)
        return true;
    if (!QDir().mkpath(QFileInfo(path).path()))
        return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(json) == json.size() && file.commit();
}

} // namespace ws::settingssync
