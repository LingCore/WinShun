#include "Favorites.h"

#include "AppCatalog.h"
#include "HeldFile.h"
#include "History.h"
#include "KeyChord.h"
#include "LinkPage.h"
#include "PathText.h"
#include "SystemCatalog.h"
#include "WebShortcut.h"

#include <QCollator>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QtEndian>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr auto kFileFormat = "winshun-favorites";
constexpr int kFileVersion = 8;
constexpr qint64 kMaxFile = 16 << 20;
constexpr QStringView kPluginPrefix = u"winshun-plugin:"; // plugin::pluginPath's

QString kindName(Favorite::Kind kind)
{
    switch (kind) {
    case Favorite::Kind::Folder:
        return u"folder"_s;
    case Favorite::Kind::File:
        return u"file"_s;
    case Favorite::Kind::App:
        return u"app"_s;
    case Favorite::Kind::Place:
        return u"place"_s;
    case Favorite::Kind::Command:
        return u"command"_s;
    case Favorite::Kind::Plugin:
        return u"plugin"_s;
    }
    return {};
}

std::optional<Favorite::Kind> kindNamed(const QString& name)
{
    if (name == u"plugin")
        return Favorite::Kind::Plugin;
    if (name == u"folder")
        return Favorite::Kind::Folder;
    if (name == u"file")
        return Favorite::Kind::File;
    if (name == u"app")
        return Favorite::Kind::App;
    if (name == u"place")
        return Favorite::Kind::Place;
    if (name == u"command")
        return Favorite::Kind::Command;
    return std::nullopt;
}

// Whether a path suits a kind: an app's and a place's are theirs alone.
// A portable/program app (#505, #533) is kept by its absolute program path.
bool fits(Favorite::Kind kind, const QString& path)
{
    switch (kind) {
    case Favorite::Kind::App:
        return isAppLaunchPath(path) || (QDir::isAbsolutePath(path) && isListedProgram(path));
    case Favorite::Kind::Place:
        return isPlacePath(path);
    case Favorite::Kind::Command:
        return path.startsWith(u"winshun-command:") && path.size() > 16;
    case Favorite::Kind::Plugin:
        return isPluginFavoritePath(path);
    default:
        return !isAppLaunchPath(path) && !isPlacePath(path) && !isWebPath(path) && !path.startsWith(u"winshun-");
    }
}

QString appStemName(const QString& path)
{
    const QString stem = QFileInfo(path).completeBaseName();
    if (!stem.isEmpty())
        return stem;
    const QString name = path.mid(path.lastIndexOf(u'\\') + 1);
    return name.isEmpty() ? path : name;
}

QString lastName(const QString& path)
{
    QString name = path.mid(path.lastIndexOf(u'\\') + 1);
    return name.isEmpty() ? path : name; // "C:\"
}

qsizetype compactSize(const QJsonObject& object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

// An action's id as a plugin names one: printable, short.
bool isActionId(QStringView id) noexcept
{
    return id.size() <= 64 && std::ranges::all_of(id, [](QChar c) { return c.isPrint(); });
}

// What of a plugin row's item is kept with its favorite: the item as it came
// (PluginRow::item: its id, title, open, copy, data) with its icon and what
// Enter does that Win顺 does itself; not the words and facts shown under it
// (a hotkey's name, a size, a score), which would only go stale.
QJsonObject keptItem(const PluginRow& p)
{
    QJsonObject item = p.item;
    for (const QStringView key : {u"subtitle", u"subtitleAway", u"score", u"match", u"modified", u"created", u"size", u"details"})
        item.remove(key);
    if (!p.icon.isEmpty())
        item.insert(u"icon"_s, p.icon);
    if (!p.setQuery.isEmpty())
        item.insert(u"setQuery"_s, p.setQuery);
    if (!p.searchQuery.isEmpty()) {
        QJsonObject search {{u"query"_s, p.searchQuery}};
        if (!p.searchScope.isEmpty())
            search.insert(u"scope"_s, p.searchScope);
        item.insert(u"search"_s, search);
    }
    return item;
}

bool isValidGroupId(QStringView id) noexcept
{
    if (id.isEmpty() || id.size() > 64 || id == kUngroupedFavoriteFilter)
        return false;
    return std::ranges::all_of(id, [](QChar c) { return c.isLetterOrNumber() || c == u'-' || c == u'_'; });
}

QString makeGroupId(const FavoriteGroupList& existing)
{
    for (int tries = 0; tries < 64; ++tries) {
        const QString id = QUuid::createUuid().toString(QUuid::Id128).left(12);
        if (isValidGroupId(id) && indexOfFavoriteGroup(existing, id) < 0)
            return id;
    }
    return QUuid::createUuid().toString(QUuid::Id128);
}

} // namespace

bool isValidFavoriteGroupName(QStringView name) noexcept
{
    const QStringView trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kMaxFavoriteGroupName)
        return false;
    return std::ranges::all_of(trimmed, [](QChar c) { return c.isPrint(); });
}

qsizetype indexOfFavoriteGroup(const FavoriteGroupList& groups, QStringView id)
{
    if (id.isEmpty())
        return -1;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        if (groups[i].id == id)
            return i;
    }
    return -1;
}

qsizetype indexOfFavoriteGroupName(const FavoriteGroupList& groups, QStringView name)
{
    const QStringView trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return -1;
    for (qsizetype i = 0; i < groups.size(); ++i) {
        if (groups[i].name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

QString favoriteGroupName(const FavoriteGroupList& groups, QStringView id)
{
    const qsizetype at = indexOfFavoriteGroup(groups, id);
    return at >= 0 ? groups[at].name : QString();
}

bool favoriteMatchesGroupFilter(const Favorite& favorite, QStringView filter) noexcept
{
    if (filter.isEmpty())
        return true;
    if (filter == kUngroupedFavoriteFilter)
        return favorite.group.isEmpty();
    return favorite.group == filter;
}

bool isPluginFavoritePath(QStringView path) noexcept
{
    if (!path.startsWith(kPluginPrefix) || path.size() > 1024)
        return false;
    const QStringView rest = path.sliced(kPluginPrefix.size());
    const qsizetype first = rest.indexOf(u'/');
    const qsizetype second = first > 0 ? rest.indexOf(u'/', first + 1) : -1;
    if (second <= first + 1 || second + 1 >= rest.size())
        return false; // a part missing
    const QStringView id = rest.first(first);
    if (!id.front().isLetterOrNumber() || !id.back().isLetterOrNumber() || id.contains(u".."))
        return false;
    const bool idChars = std::ranges::all_of(id, [](QChar c) { return c.isLetterOrNumber() || c == u'.' || c == u'-' || c == u'_'; });
    return idChars && std::ranges::all_of(rest.sliced(first + 1), [](QChar c) { return c.isPrint(); });
}

PluginFavoritePath pluginFavoritePath(QStringView path)
{
    if (!isPluginFavoritePath(path))
        return {};
    const QStringView rest = path.sliced(kPluginPrefix.size());
    const qsizetype first = rest.indexOf(u'/');
    const qsizetype second = rest.indexOf(u'/', first + 1);
    return {rest.first(first).toString(), rest.sliced(first + 1, second - first - 1).toString(), rest.sliced(second + 1).toString()};
}

QString pluginCommandLinkPath(QStringView url)
{
    if (!url.startsWith(kPluginCommandLink, Qt::CaseInsensitive))
        return {};
    const QString path = kPluginPrefix.toString() + url.sliced(kPluginCommandLink.size());
    return isPluginFavoritePath(path) ? path : QString();
}

SearchResult pluginFavoriteRow(const Favorite& favorite)
{
    const PluginFavoritePath parts = pluginFavoritePath(favorite.path);
    auto p = std::make_shared<PluginRow>();
    p->pluginId = parts.pluginId;
    p->commandId = parts.commandId;
    p->itemId = parts.itemId;
    p->icon = favorite.pluginItem.value(u"icon"_s).toString();
    p->copy = favorite.pluginItem.value(u"copy"_s).toString();
    if (!favorite.pluginAction.isEmpty())
        p->actions.push_back({favorite.pluginAction, {}, u"Enter"_s});
    p->favorite = true;
    p->score = 100;
    p->item = favorite.pluginItem;
    SearchResult r;
    r.name = favorite.name;
    r.path = favorite.path;
    r.app = AppKind::Plugin;
    r.score = 100;
    r.missing = parts.pluginId.isEmpty();
    r.plugin.row = std::move(p);
    return r;
}

bool Favorite::isPortableApp() const noexcept
{
    return kind == Kind::App && !isAppLaunchPath(path);
}

bool Favorite::pressesKeys() const noexcept
{
    return kind == Kind::Command && keychord::isCommand(command);
}

bool Favorite::opensAddress() const
{
    return kind == Kind::Command && isWebAddress(command);
}

bool isWebAddress(QStringView text)
{
    if (!text.startsWith(u"http", Qt::CaseInsensitive))
        return false;
    // Unchanged by typedWebAddress: it had its scheme, and nothing to trim.
    const std::optional<QString> address = typedWebAddress(text);
    return address && *address == text;
}

namespace {

// A page's address as it is compared: the host in lower case (QUrl's), no
// "/" that says nothing.
QString addressKey(QStringView url)
{
    QUrl address(url.toString(), QUrl::TolerantMode);
    if (address.path() == u"/"_s)
        address.setPath(QString());
    return address.toString(QUrl::FullyEncoded);
}

} // namespace

Favorite addressFavorite(const QString& url, const QString& name)
{
    Favorite f;
    f.kind = Favorite::Kind::Command;
    f.path = u"winshun-command:"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    f.name = name.trimmed();
    if (f.name.isEmpty())
        f.name = linkpage::host(url);
    if (f.name.isEmpty())
        f.name = url;
    f.command = url;
    return f;
}

qsizetype indexOfAddress(const FavoriteList& favorites, QStringView url)
{
    if (!isWebAddress(url))
        return -1;
    const QString key = addressKey(url);
    for (qsizetype i = 0; i < favorites.size(); ++i) {
        if (favorites[i].opensAddress() && addressKey(favorites[i].command) == key)
            return i;
    }
    return -1;
}

qsizetype indexOfRow(const FavoriteList& favorites, const SearchResult& row)
{
    if (!row.isWeb())
        return indexOfFavorite(favorites, row.path);
    return row.words.isEmpty() && !row.suggestion ? indexOfAddress(favorites, row.target) : -1;
}

Favorite favoriteForPath(QStringView path, bool folder)
{
    Favorite f;
    f.kind = folder ? Favorite::Kind::Folder : Favorite::Kind::File;
    f.path = QDir::toNativeSeparators(path.toString());
    if (f.path.size() > 3 && f.path.endsWith(u'\\'))
        f.path.chop(1);
    f.name = lastName(f.path);
    return f;
}

QByteArray writeFavoriteRequest(const FavoriteRequest& request)
{
    QJsonArray add;
    for (const Favorite& f : request.add) {
        if (f.isFileOrFolder())
            add.append(QJsonObject {{u"path"_s, f.path}, {u"folder"_s, f.kind == Favorite::Kind::Folder}});
    }
    return QJsonDocument(QJsonObject {{u"add"_s, add}, {u"remove"_s, QJsonArray::fromStringList(request.remove)}})
        .toJson(QJsonDocument::Compact);
}

FavoriteRequest readFavoriteRequest(QByteArrayView json)
{
    FavoriteRequest request;
    const QJsonObject object = QJsonDocument::fromJson(json.toByteArray()).object();
    // A full path of the file system, and nothing a favorite of another kind has.
    const auto usable = [](const QString& path) {
        return path.size() <= 32767 && fits(Favorite::Kind::File, path) && QDir::isAbsolutePath(path);
    };
    for (const QJsonValue& value : object.value(u"add"_s).toArray()) {
        const QJsonObject item = value.toObject();
        const QString path = item.value(u"path"_s).toString();
        if (request.add.size() < kMaxRequestItems && usable(path))
            request.add.append(favoriteForPath(path, item.value(u"folder"_s).toBool()));
    }
    for (const QJsonValue& value : object.value(u"remove"_s).toArray()) {
        const QString path = value.toString();
        if (request.remove.size() < kMaxRequestItems && usable(path))
            request.remove.append(QDir::toNativeSeparators(path));
    }
    return request;
}

std::optional<Favorite> favoriteOf(const SearchResult& row)
{
    if (row.isPlugin()) {
        // What the row does, kept: Enter on its favorite does it again.
        if (!row.plugin || !row.plugin->favorite || !row.plugin->valid || row.clipId > 0 || !isPluginFavoritePath(row.path))
            return std::nullopt;
        const PluginRow& p = *row.plugin;
        Favorite f;
        f.kind = Favorite::Kind::Plugin;
        f.path = row.path;
        f.pluginItem = keptItem(p);
        // The item's own title: the row's name may say more (a command's
        // row is "cap — 截图").
        f.name = p.item.value(u"title"_s).toString().trimmed();
        if (f.name.isEmpty())
            f.name = row.name;
        f.pluginAction = p.actions.isEmpty() ? QString() : p.actions.first().id;
        if (f.name.isEmpty() || !isActionId(f.pluginAction) || compactSize(f.pluginItem) > kMaxPluginItemBytes)
            return std::nullopt;
        return f;
    }
    if (row.isWeb()) {
        // The page itself (打开网址, a site by its keyword or name), not a search.
        if (!row.words.isEmpty() || row.suggestion || !isWebAddress(row.target))
            return std::nullopt;
        // A site's row has the site's name, its own keyword opening it already;
        // an address typed out is named after its site.
        return addressFavorite(row.target, row.keyword.isEmpty() ? QString() : row.name);
    }
    if (row.path.isEmpty() || row.isWindow())
        return std::nullopt;
    Favorite f;
    f.path = row.path;
    f.name = row.name;
    if (row.isCommand()) {
        f.kind = Favorite::Kind::Command;
        f.command = row.target;
        f.workingDirectory = row.workingDirectory;
        f.icon = row.icon;
        f.silent = row.silent;
        f.runAsAdmin = row.runAsAdmin;
    } else if (row.isPlace()) {
        f.kind = Favorite::Kind::Place;
    } else if (row.isApp()) {
        f.kind = Favorite::Kind::App;
        if (!isAppLaunchPath(f.path))
            f.path = QDir::toNativeSeparators(f.path);
    } else if (row.isDir) {
        f.kind = Favorite::Kind::Folder;
    } else {
        f.kind = Favorite::Kind::File;
    }
    if (!fits(f.kind, f.path))
        return std::nullopt;
    if (f.isFileOrFolder()) {
        f.path = QDir::toNativeSeparators(f.path);
        f.name = lastName(f.path); // a content row's name may be anything
    }
    return f;
}

bool scopeShows(Scope scope, Favorite::Kind kind) noexcept
{
    switch (scope) {
    case Scope::All:
        return true;
    case Scope::Files:
        return kind == Favorite::Kind::File || kind == Favorite::Kind::Folder;
    case Scope::Folders:
        return kind == Favorite::Kind::Folder;
    case Scope::Content:
        return false;
    }
    return false;
}

qsizetype typedFavoriteKeyword(const FavoriteList& favorites, QStringView text)
{
    const QStringView word = text.trimmed();
    if (word.isEmpty())
        return -1;
    for (qsizetype i = 0; i < favorites.size(); ++i) {
        if (!favorites[i].keyword.isEmpty() && word.compare(favorites[i].keyword, Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

bool isValidFavoriteKeyword(QStringView keyword) noexcept
{
    return isValidWebKeyword(keyword) && !keyword.contains(u'\\') && !keyword.contains(u'/') && !keyword.contains(u':');
}

qsizetype typedCommandKeyword(const FavoriteList& favorites, QStringView text)
{
    const QStringView typed = text.trimmed();
    for (qsizetype i = 0; i < favorites.size(); ++i) {
        const Favorite& f = favorites[i];
        const qsizetype n = f.keyword.size();
        if (f.kind == Favorite::Kind::Command && !f.pressesKeys() && !f.opensAddress() && n > 0 && typed.size() >= n
            && typed.first(n).compare(f.keyword, Qt::CaseInsensitive) == 0
            && (typed.size() == n || typed[n].isSpace()))
            return i;
    }
    return -1;
}

QString commandWords(const Favorite& favorite, QStringView text)
{
    const QStringView typed = text.trimmed();
    const qsizetype n = favorite.keyword.size();
    return n > 0 && !favorite.pressesKeys() && !favorite.opensAddress() && typed.size() > n && typed[n].isSpace()
            && typed.first(n).compare(favorite.keyword, Qt::CaseInsensitive) == 0
        ? typed.sliced(n).trimmed().toString() : QString();
}

qsizetype typedFolderKeyword(const FavoriteList& favorites, QStringView text)
{
    qsizetype start = 0;
    while (start < text.size() && text[start].isSpace())
        ++start;
    const QStringView from = text.sliced(start);
    for (qsizetype i = 0; i < favorites.size(); ++i) {
        const Favorite& f = favorites[i];
        const qsizetype n = f.keyword.size();
        if (f.kind == Favorite::Kind::Folder && n > 0 && from.size() > n
            && from.first(n).compare(f.keyword, Qt::CaseInsensitive) == 0 && from[n].isSpace())
            return i;
    }
    return -1;
}

QString folderKeywordWords(const Favorite& favorite, QStringView text)
{
    qsizetype start = 0;
    while (start < text.size() && text[start].isSpace())
        ++start;
    const QStringView from = text.sliced(start);
    const qsizetype n = favorite.keyword.size();
    return favorite.kind == Favorite::Kind::Folder && n > 0 && from.size() > n && from[n].isSpace()
            && from.first(n).compare(favorite.keyword, Qt::CaseInsensitive) == 0
        ? from.sliced(n).trimmed().toString() : QString();
}

QString commandArguments(QStringView arguments, QStringView words)
{
    // CommandLineToArgvW / CRT quoting: preserve spaces, quotes and trailing
    // backslashes. Substitute once so {query} in the user's input stays text.
    const QString quoted = pathtext::commandArgument(words.toString());
    QString result;
    for (qsizetype i = 0; i < arguments.size();) {
        const QStringView rest = arguments.sliced(i);
        const qsizetype token = rest.startsWith(u"\"{query}\"") ? 9 : rest.startsWith(u"{query}") ? 7 : 0;
        if (token) {
            result += quoted;
            i += token;
        } else {
            result += arguments[i++];
        }
    }
    return result;
}

qsizetype indexOfFavorite(const FavoriteList& favorites, QStringView path)
{
    for (qsizetype i = 0; i < favorites.size(); ++i) {
        if (pathtext::samePath(path, favorites[i].path))
            return i;
    }
    return -1;
}

namespace {

int kindRank(Favorite::Kind kind)
{
    switch (kind) {
    case Favorite::Kind::Folder:
        return 0;
    case Favorite::Kind::File:
        return 1;
    case Favorite::Kind::App:
        return 2;
    case Favorite::Kind::Place:
        return 3;
    case Favorite::Kind::Command:
        return 4;
    case Favorite::Kind::Plugin:
        return 5;
    }
    return 6;
}

// A file's extension, lower case ("pdf", "gitignore"); empty for none and
// for any other kind.
QString extensionOf(const Favorite& f)
{
    if (f.kind != Favorite::Kind::File)
        return {};
    const qsizetype dot = f.path.lastIndexOf(u'.');
    return dot > f.path.lastIndexOf(u'\\') ? f.path.mid(dot + 1).toLower() : QString();
}

} // namespace

FavoriteList sortedFavorites(FavoriteList favorites, FavoriteSort sort, bool descending, const FavoriteFactsMap& facts)
{
    if (sort == FavoriteSort::None || favorites.size() < 2)
        return favorites;
    struct Keyed {
        Favorite favorite;
        qint64 value = -1; // the date or size; -1: none
        QString extension;
    };
    QList<Keyed> keyed;
    keyed.reserve(favorites.size());
    for (Favorite& f : favorites) {
        Keyed k;
        if (f.isFileOrFolder() && (sort == FavoriteSort::Modified || sort == FavoriteSort::Size)) {
            const FavoriteFacts known = facts.value(pathtext::pathKey(f.path));
            k.value = sort == FavoriteSort::Modified ? known.modified : f.kind == Favorite::Kind::File ? known.size : -1;
        }
        k.extension = extensionOf(f);
        k.favorite = std::move(f);
        keyed.append(std::move(k));
    }
    QCollator collator; // Explorer's: "2" before "10", case aside; Chinese by pinyin on a Chinese system
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    const auto byName = [&](const Keyed& a, const Keyed& b) { return collator.compare(a.favorite.name, b.favorite.name); };
    std::ranges::stable_sort(keyed, [&](const Keyed& a, const Keyed& b) {
        switch (sort) {
        case FavoriteSort::Name: {
            const int c = byName(a, b);
            return descending ? c > 0 : c < 0;
        }
        case FavoriteSort::Type: {
            const int ra = kindRank(a.favorite.kind);
            const int rb = kindRank(b.favorite.kind);
            if (ra != rb)
                return descending ? ra > rb : ra < rb;
            if (const int c = a.extension.compare(b.extension); c != 0)
                return descending ? c > 0 : c < 0;
            return byName(a, b) < 0;
        }
        default: // the date or the size: those with none last either way
            if ((a.value < 0) != (b.value < 0))
                return b.value < 0;
            if (a.value != b.value)
                return descending ? a.value > b.value : a.value < b.value;
            return byName(a, b) < 0;
        }
    });
    FavoriteList sorted;
    sorted.reserve(keyed.size());
    for (Keyed& k : keyed)
        sorted.append(std::move(k.favorite));
    return sorted;
}

QString favoriteSortName(FavoriteSort sort)
{
    switch (sort) {
    case FavoriteSort::Name:
        return u"name"_s;
    case FavoriteSort::Modified:
        return u"modified"_s;
    case FavoriteSort::Type:
        return u"type"_s;
    case FavoriteSort::Size:
        return u"size"_s;
    case FavoriteSort::None:
        break;
    }
    return {};
}

FavoriteSort favoriteSortNamed(QStringView name)
{
    for (const FavoriteSort sort : {FavoriteSort::Name, FavoriteSort::Modified, FavoriteSort::Type, FavoriteSort::Size}) {
        if (name == favoriteSortName(sort))
            return sort;
    }
    return FavoriteSort::None;
}

QByteArray favoriteIconPng(QStringView icon)
{
    constexpr QStringView prefix = u"data:image/png;base64,";
    constexpr qsizetype maxBytes = 128 * 1024;
    if (!icon.startsWith(prefix) || icon.size() > prefix.size() + (maxBytes + 2) / 3 * 4)
        return {};
    const QByteArray png = QByteArray::fromBase64(icon.sliced(prefix.size()).toLatin1(),
        QByteArray::AbortOnBase64DecodingErrors);
    if (png.size() < 33 || png.size() > maxBytes || !png.startsWith(QByteArrayView("\x89PNG\r\n\x1a\n", 8))
        || qFromBigEndian<quint32>(png.constData() + 8) != 13 || png.sliced(12, 4) != "IHDR")
        return {};
    const quint32 width = qFromBigEndian<quint32>(png.constData() + 16);
    const quint32 height = qFromBigEndian<quint32>(png.constData() + 20);
    return width > 0 && height > 0 && width <= 128 && height <= 128 ? png : QByteArray();
}

QByteArray writeFavoritesFile(const FavoriteList& favorites, const FavoritesOrder& order, const FavoriteGroupList& groups)
{
    FavoriteGroupList cleanGroups;
    cleanGroups.reserve(std::min(groups.size(), kMaxFavoriteGroups));
    for (const FavoriteGroup& g : groups) {
        const QString id = g.id.trimmed();
        const QString name = g.name.trimmed();
        if (cleanGroups.size() >= kMaxFavoriteGroups || !isValidGroupId(id) || !isValidFavoriteGroupName(name)
            || indexOfFavoriteGroup(cleanGroups, id) >= 0 || indexOfFavoriteGroupName(cleanGroups, name) >= 0) {
            continue;
        }
        cleanGroups.append({id, name});
    }
    QJsonArray list;
    int version = 1;
    for (const Favorite& f : favorites) {
        QJsonObject entry {
            {u"kind"_s, kindName(f.kind)},
            {u"path"_s, f.path},
            {u"name"_s, f.name},
        };
        if (!f.keyword.isEmpty())
            entry.insert(u"keyword"_s, f.keyword);
        if (!f.group.isEmpty() && indexOfFavoriteGroup(cleanGroups, f.group) >= 0) {
            version = std::max(version, 7);
            entry.insert(u"group"_s, f.group);
        }
        if (f.kind == Favorite::Kind::Command) {
            version = std::max(version, 2);
            entry.insert(u"command"_s, f.command);
            entry.insert(u"workingDirectory"_s, f.workingDirectory);
            if (f.searchFiles) { // an older copy drops it on its next save, and runs the command as before
                version = std::max(version, 2);
                entry.insert(u"searchFiles"_s, true);
            }
            if (f.fileMenu) // as searchFiles: an older copy drops it and runs the command as before
                entry.insert(u"fileMenu"_s, true);
            if (f.silent || f.runAsAdmin) { // version 4: an older copy would drop them on its next save
                version = std::max(version, 4);
                if (f.silent)
                    entry.insert(u"silent"_s, true);
                if (f.runAsAdmin)
                    entry.insert(u"admin"_s, true);
            }
            if (!f.icon.isEmpty()) {
                version = std::max(version, 3);
                entry.insert(u"icon"_s, f.icon);
            }
        }
        if (f.kind == Favorite::Kind::Plugin) { // version 5: an older copy would drop it on its next save
            version = std::max(version, 5);
            entry.insert(u"item"_s, f.pluginItem);
            if (!f.pluginAction.isEmpty())
                entry.insert(u"action"_s, f.pluginAction);
        }
        if (f.isPortableApp()) // version 6: older copies reject non-shell:AppsFolder app paths
            version = std::max(version, 6);
        if (!f.hotkey.isEmpty() && !f.pressesKeys()) { // version 8: an older copy would drop it on its next save
            version = std::max(version, 8);
            entry.insert(u"hotkey"_s, f.hotkey);
        }
        list.append(entry);
    }
    QJsonArray groupArray;
    if (!cleanGroups.isEmpty()) {
        version = std::max(version, 7);
        for (const FavoriteGroup& g : cleanGroups)
            groupArray.append(QJsonObject {{u"id"_s, g.id}, {u"name"_s, g.name}});
    }
    QJsonObject file {
        {u"format"_s, QLatin1StringView(kFileFormat)},
        {u"version"_s, version},
        {u"favorites"_s, list},
    };
    if (!groupArray.isEmpty())
        file.insert(u"groups"_s, groupArray);
    // GitHub #397. No new version: an older copy reads the favorites as
    // ever and drops these on its next save.
    if (order.sort != FavoriteSort::None) {
        file.insert(u"sort"_s, favoriteSortName(order.sort));
        if (order.descending)
            file.insert(u"descending"_s, true);
    }
    if (!order.manual.isEmpty())
        file.insert(u"manualOrder"_s, QJsonArray::fromStringList(order.manual));
    return QJsonDocument(file).toJson(QJsonDocument::Indented);
}

std::optional<FavoritesFile> readFavoritesFile(QByteArrayView json, bool* newer)
{
    if (newer)
        *newer = false;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json.toByteArray(), &parseError);
    const QJsonObject file = document.object();
    if (parseError.error != QJsonParseError::NoError || file.value(u"format"_s).toString() != QLatin1StringView(kFileFormat))
        return std::nullopt;
    if (file.value(u"version"_s).toInt() > kFileVersion) {
        if (newer)
            *newer = true;
        return std::nullopt;
    }
    FavoritesFile result;
    for (const QJsonValue& value : file.value(u"groups"_s).toArray()) {
        if (result.groups.size() >= kMaxFavoriteGroups)
            break;
        const QJsonObject obj = value.toObject();
        const QString id = obj.value(u"id"_s).toString().trimmed();
        const QString name = obj.value(u"name"_s).toString().trimmed();
        if (!isValidGroupId(id) || !isValidFavoriteGroupName(name)
            || indexOfFavoriteGroup(result.groups, id) >= 0
            || indexOfFavoriteGroupName(result.groups, name) >= 0) {
            continue;
        }
        result.groups.append({id, name});
    }
    for (const QJsonValue& value : file.value(u"favorites"_s).toArray()) {
        const QJsonObject entry = value.toObject();
        const std::optional<Favorite::Kind> kind = kindNamed(entry.value(u"kind"_s).toString());
        Favorite f;
        f.path = entry.value(u"path"_s).toString().trimmed();
        if (!kind || f.path.isEmpty()) {
            ++result.skipped;
            continue;
        }
        f.kind = *kind;
        if (f.kind == Favorite::Kind::Command) {
            f.command = entry.value(u"command"_s).toString().trimmed();
            f.workingDirectory = entry.value(u"workingDirectory"_s).toString().trimmed();
            f.icon = entry.value(u"icon"_s).toString();
            f.silent = entry.value(u"silent"_s).toBool();
            f.runAsAdmin = entry.value(u"admin"_s).toBool();
            f.searchFiles = entry.value(u"searchFiles"_s).toBool();
            f.fileMenu = entry.value(u"fileMenu"_s).toBool();
            if (!f.icon.isEmpty() && favoriteIconPng(f.icon).isEmpty()) {
                f.icon.clear();
                ++result.badIcons;
            }
            if (f.command.isEmpty() || f.command.contains(QChar::Null) || f.command.contains(u'\n')
                || f.command.contains(u'\r') || f.workingDirectory.contains(QChar::Null)) {
                ++result.skipped;
                continue;
            }
            if (f.pressesKeys()) { // a shortcut: no program to run, nothing to hand over
                f.workingDirectory.clear();
                f.silent = f.runAsAdmin = f.searchFiles = f.fileMenu = false;
            }
        }
        if (f.kind == Favorite::Kind::Plugin) {
            f.pluginItem = entry.value(u"item"_s).toObject();
            f.pluginAction = entry.value(u"action"_s).toString();
            if (!isActionId(f.pluginAction) || compactSize(f.pluginItem) > kMaxPluginItemBytes) {
                ++result.skipped;
                continue;
            }
        }
        if (f.isFileOrFolder() || f.isPortableApp()) {
            f.path = QDir::toNativeSeparators(f.path);
            if (f.path.size() > 3 && f.path.endsWith(u'\\'))
                f.path.chop(1);
        }
        if (!fits(f.kind, f.path) || indexOfFavorite(result.favorites, f.path) >= 0) {
            ++result.skipped;
            continue;
        }
        f.name = entry.value(u"name"_s).toString().trimmed();
        if (f.name.isEmpty())
            f.name = f.isFileOrFolder() ? lastName(f.path) : f.isPortableApp() ? appStemName(f.path) : f.path;
        const QString keyword = entry.value(u"keyword"_s).toString().trimmed();
        if (isValidFavoriteKeyword(keyword) && typedFavoriteKeyword(result.favorites, keyword) < 0)
            f.keyword = keyword;
        const QString group = entry.value(u"group"_s).toString().trimmed();
        if (!group.isEmpty() && indexOfFavoriteGroup(result.groups, group) >= 0)
            f.group = group;
        // Its own shortcut, as written; whether Windows takes it is the app's to say.
        if (const QString hotkey = entry.value(u"hotkey"_s).toString().trimmed();
            !f.pressesKeys() && hotkey.size() <= 64 && !hotkey.contains(QChar::Null))
            f.hotkey = hotkey;
        result.favorites.append(f);
    }
    result.order.sort = favoriteSortNamed(file.value(u"sort"_s).toString());
    result.order.descending = result.order.sort != FavoriteSort::None && file.value(u"descending"_s).toBool();
    for (const QJsonValue& value : file.value(u"manualOrder"_s).toArray()) {
        if (const QString path = value.toString().trimmed(); !path.isEmpty())
            result.order.manual.append(path);
    }
    return result;
}

FavoriteList favoritesFromPins(const QStringList& pinnedFolders)
{
    FavoriteList favorites;
    for (const QString& folder : pinnedFolders) {
        Favorite f;
        f.kind = Favorite::Kind::Folder;
        f.path = QDir::toNativeSeparators(folder.trimmed());
        if (f.path.isEmpty() || !fits(f.kind, f.path) || indexOfFavorite(favorites, f.path) >= 0)
            continue;
        f.name = lastName(f.path);
        favorites.append(f);
    }
    return favorites;
}

Favorites::Favorites(QString filePath, QString pinsFile, QObject* parent)
    : QObject(parent)
    , m_filePath(std::move(filePath))
    , m_pinsFile(std::move(pinsFile))
{
}

void Favorites::load()
{
    m_items.clear();
    m_groups.clear();
    m_order = {};
    m_readOnly = false;
    // Waited for at the start only: this is the GUI thread.
    const bool again = m_held;
    m_held = fileHeld(QDir::toNativeSeparators(m_filePath).toStdWString(), again ? 0ms : 1000ms);
    if (m_held) {
        if (!again)
            qWarning("WinShun: another program holds the favorites file, read again soon");
        QTimer::singleShot(2s, this, &Favorites::load);
        emit changed();
        return;
    }
    QFile file(m_filePath);
    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = file.read(kMaxFile);
        file.close();
        bool newer = false;
        if (const std::optional<FavoritesFile> read = readFavoritesFile(bytes, &newer)) {
            m_items = read->favorites;
            m_groups = read->groups;
            m_order = read->order;
        } else if (newer) {
            m_readOnly = true; // a newer Win顺's: kept as it is, for when that one runs again
            qWarning("WinShun: the favorites were saved by a newer WinShun, not changed meanwhile");
        } else {
            // Kept aside, not overwritten by the next change: its user may want it back.
            const QString bad = m_filePath + u".bad"_s;
            QFile::remove(bad);
            if (!QFile::rename(m_filePath, bad))
                m_readOnly = true;
            m_lostFile = true;
            qWarning("WinShun: the favorites could not be read, kept as %ls", qUtf16Printable(bad));
        }
    } else if (!QFileInfo::exists(m_filePath) && !m_pinsFile.isEmpty() && QFileInfo::exists(m_pinsFile)) {
        // Once: the dialog box's pinned folders, newest first as it listed them.
        History pins(m_pinsFile, 1000);
        pins.load();
        m_items = favoritesFromPins(pins.items());
        save();
        if (!QFile::rename(m_pinsFile, m_pinsFile + u".migrated"_s))
            qWarning("WinShun: %ls taken into the favorites but not renamed", qUtf16Printable(m_pinsFile));
    }
    emit changed();
}

bool Favorites::insert(Favorite favorite, qsizetype at)
{
    if (favorite.isPortableApp())
        favorite.path = QDir::toNativeSeparators(favorite.path);
    if (favorite.path.isEmpty() || contains(favorite.path))
        return false;
    if (favorite.name.isEmpty()) {
        if (favorite.isFileOrFolder())
            favorite.name = lastName(favorite.path);
        else if (favorite.isPortableApp())
            favorite.name = appStemName(favorite.path);
        else if (favorite.kind == Favorite::Kind::Plugin) // its title as the plugin gave it: the path says nothing
            favorite.name = favorite.pluginItem.value(u"title"_s).toString();
        else
            favorite.name = favorite.path;
    }
    if (!favorite.keyword.isEmpty() && (!isValidFavoriteKeyword(favorite.keyword) || typedFavoriteKeyword(m_items, favorite.keyword) >= 0))
        favorite.keyword.clear();
    if (!favorite.group.isEmpty() && indexOfGroup(favorite.group) < 0)
        favorite.group.clear();
    m_items.insert(at < 0 || at > m_items.size() ? m_items.size() : at, favorite);
    return true;
}

void Favorites::keepSorted(bool added)
{
    switch (m_order.sort) {
    case FavoriteSort::None:
        return;
    case FavoriteSort::Name:
    case FavoriteSort::Type:
        m_items = sortedFavorites(m_items, m_order.sort, m_order.descending);
        return;
    default:
        // By what the disk said when sorted: those added are last, and the
        // list no longer in that order (the column clicked again sorts anew).
        if (added)
            m_order.sort = FavoriteSort::None;
        return;
    }
}

bool Favorites::add(Favorite favorite, qsizetype at)
{
    if (!insert(std::move(favorite), at))
        return false;
    keepSorted(true);
    save();
    emit changed();
    return true;
}

int Favorites::addAll(const FavoriteList& favorites)
{
    int added = 0;
    for (const Favorite& f : favorites) {
        if (insert(f, -1))
            ++added;
    }
    if (added > 0) {
        keepSorted(true);
        save();
        emit changed();
    }
    return added;
}

Favorites::Merged Favorites::merge(const FavoriteList& favorites, const FavoriteGroupList& groups)
{
    Merged merged;
    bool groupsAdded = false;
    QHash<QString, QString> groupMap;
    for (const FavoriteGroup& g : groups) {
        const QString name = g.name.trimmed();
        if (g.id.isEmpty() || !isValidFavoriteGroupName(name))
            continue;
        if (const qsizetype existing = indexOfGroupName(name); existing >= 0) {
            groupMap.insert(g.id, m_groups[existing].id);
        } else if (m_groups.size() < kMaxFavoriteGroups) {
            const QString id = isValidGroupId(g.id) && indexOfGroup(g.id) < 0 ? g.id : makeGroupId(m_groups);
            m_groups.append({id, name});
            groupMap.insert(g.id, id);
            groupsAdded = true;
        }
    }
    for (const Favorite& f : favorites) {
        const QString mappedGroup = f.group.isEmpty() ? QString() : groupMap.value(f.group);
        const qsizetype i = indexOf(f.path);
        if (i < 0) {
            Favorite copy = f;
            copy.group = mappedGroup;
            if (insert(std::move(copy), -1))
                ++merged.added;
            continue;
        }
        Favorite& there = m_items[i];
        bool completed = false;
        if (there.keyword.isEmpty() && isValidFavoriteKeyword(f.keyword) && typedFavoriteKeyword(m_items, f.keyword) < 0) {
            there.keyword = f.keyword;
            completed = true;
        }
        if (there.isFileOrFolder() && there.name == lastName(there.path) && !f.name.isEmpty() && f.name != there.name) {
            there.name = f.name;
            completed = true;
        }
        if (there.kind == Favorite::Kind::Command && f.kind == there.kind && there.icon.isEmpty()
            && !favoriteIconPng(f.icon).isEmpty()) {
            there.icon = f.icon;
            completed = true;
        }
        if (there.group.isEmpty() && !mappedGroup.isEmpty()) {
            there.group = mappedGroup;
            completed = true;
        }
        if (completed)
            ++merged.completed;
    }
    if (merged.added > 0 || merged.completed > 0 || groupsAdded) {
        keepSorted(merged.added > 0);
        save();
        emit changed();
    }
    return merged;
}

bool Favorites::remove(QStringView path)
{
    const qsizetype i = indexOf(path);
    if (i < 0)
        return false;
    m_items.removeAt(i);
    save();
    emit changed();
    return true;
}

int Favorites::removeAll(const QStringList& paths)
{
    const qsizetype removed = m_items.removeIf([&](const Favorite& f) {
        return std::ranges::any_of(paths, [&](const QString& path) { return pathtext::samePath(path, f.path); });
    });
    if (removed > 0) {
        save();
        emit changed();
    }
    return static_cast<int>(removed);
}

Favorites::Applied Favorites::apply(const FavoriteRequest& request)
{
    Applied applied;
    FavoriteList add;
    for (const Favorite& f : request.add) {
        if (f.isFileOrFolder())
            add.append(f);
    }
    applied.added = addAll(add);
    QStringList remove;
    for (const QString& path : request.remove) {
        const qsizetype i = indexOf(path);
        if (i >= 0 && m_items[i].isFileOrFolder())
            remove.append(m_items[i].path);
    }
    applied.removed = remove.isEmpty() ? 0 : removeAll(remove);
    return applied;
}

bool Favorites::update(qsizetype index, const Favorite& favorite)
{
    if (index < 0 || index >= m_items.size() || favorite.path.isEmpty())
        return false;
    Favorite copy = favorite;
    if (!copy.group.isEmpty() && indexOfGroup(copy.group) < 0)
        copy.group.clear();
    if (m_items[index] == copy)
        return false;
    const qsizetype there = indexOf(copy.path);
    if (there >= 0 && there != index)
        return false;
    m_items[index] = std::move(copy);
    keepSorted(false);
    save();
    emit changed();
    return true;
}

bool Favorites::move(qsizetype from, qsizetype to)
{
    if (from < 0 || from >= m_items.size() || to < 0 || to >= m_items.size() || from == to)
        return false;
    m_items.move(from, to);
    m_order.sort = FavoriteSort::None; // by hand now; the order before the first sort still kept
    save();
    emit changed();
    return true;
}

QString Favorites::addGroup(const QString& name)
{
    const QString trimmed = name.trimmed();
    if (m_groups.size() >= kMaxFavoriteGroups || !isValidFavoriteGroupName(trimmed) || indexOfGroupName(trimmed) >= 0)
        return {};
    const QString id = makeGroupId(m_groups);
    m_groups.append({id, trimmed});
    save();
    emit changed();
    return id;
}

bool Favorites::renameGroup(QStringView groupId, const QString& name)
{
    const qsizetype at = indexOfGroup(groupId);
    const QString trimmed = name.trimmed();
    if (at < 0 || !isValidFavoriteGroupName(trimmed))
        return false;
    if (m_groups[at].name == trimmed)
        return false;
    const qsizetype existing = indexOfGroupName(trimmed);
    if (existing >= 0 && existing != at)
        return false;
    m_groups[at].name = trimmed;
    save();
    emit changed();
    return true;
}

bool Favorites::moveGroup(qsizetype from, qsizetype to)
{
    if (from < 0 || from >= m_groups.size() || to < 0 || to >= m_groups.size() || from == to)
        return false;
    m_groups.move(from, to);
    save();
    emit changed();
    return true;
}

bool Favorites::removeGroup(QStringView groupId)
{
    const qsizetype at = indexOfGroup(groupId);
    if (at < 0)
        return false;
    const QString removedId = m_groups[at].id;
    m_groups.removeAt(at);
    for (Favorite& f : m_items) {
        if (f.group == removedId)
            f.group.clear();
    }
    save();
    emit changed();
    return true;
}

bool Favorites::setItemGroup(QStringView path, const QString& groupId)
{
    return setItemGroupAt(indexOf(path), groupId);
}

bool Favorites::setItemGroupAt(qsizetype index, const QString& groupId)
{
    if (index < 0 || index >= m_items.size())
        return false;
    if (!groupId.isEmpty() && indexOfGroup(groupId) < 0)
        return false;
    if (m_items[index].group == groupId)
        return false;
    m_items[index].group = groupId;
    save();
    emit changed();
    return true;
}

bool Favorites::sortBy(FavoriteSort sort, bool descending, const FavoriteFactsMap& facts)
{
    if (sort == FavoriteSort::None)
        return restoreOrder();
    FavoritesOrder order = m_order;
    if (order.manual.isEmpty()) {
        for (const Favorite& f : m_items)
            order.manual.append(f.path);
    }
    order.sort = sort;
    order.descending = descending;
    FavoriteList sorted = sortedFavorites(m_items, sort, descending, facts);
    if (sorted == m_items && order == m_order)
        return false;
    m_items = std::move(sorted);
    m_order = std::move(order);
    save();
    emit changed();
    return true;
}

bool Favorites::restoreOrder()
{
    if (m_order.manual.isEmpty() && m_order.sort == FavoriteSort::None)
        return false;
    FavoriteList restored;
    restored.reserve(m_items.size());
    QList<bool> taken(m_items.size(), false);
    for (const QString& path : std::as_const(m_order.manual)) {
        const qsizetype i = indexOf(path);
        if (i >= 0 && !taken[i]) {
            restored.append(m_items[i]);
            taken[i] = true;
        }
    }
    for (qsizetype i = 0; i < m_items.size(); ++i) { // added since: after them, as they are now
        if (!taken[i])
            restored.append(m_items[i]);
    }
    m_items = std::move(restored);
    m_order = {};
    save();
    emit changed();
    return true;
}

void Favorites::replaceAll(const FavoritesFile& file)
{
    if (readOnly())
        return;
    m_items = file.favorites;
    m_groups = file.groups;
    m_order = file.order;
    save();
    emit changed();
}

void Favorites::save()
{
    if (readOnly())
        return;
    QDir().mkpath(QFileInfo(m_filePath).absolutePath());
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly) || file.write(writeFavoritesFile(m_items, m_order, m_groups)) < 0 || !file.commit())
        qWarning("WinShun: the favorites could not be saved to %ls", qUtf16Printable(m_filePath));
}

} // namespace ws

#include "moc_Favorites.cpp"
