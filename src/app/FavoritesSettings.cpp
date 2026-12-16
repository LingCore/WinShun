#include "FavoritesSettings.h"

#include "platform/HotkeyText.h"
#include "PathText.h"
#include "Query.h"

#include "AppCatalog.h"
#include "FileIconProvider.h"
#include "KeyChord.h"
#include "NameSearch.h"
#include "SiteIconImage.h"
#include "SvgIcon.h"
#include "SettingsEditor.h"
#include "ShareLister.h"
#include "SystemCatalog.h"
#include "Unc.h"
#include "WebFavorites.h"
#include "WebShortcut.h"
#include "platform/Shell.h"
#include "platform/SiteIcons.h"

#include <QBuffer>
#include <QCollator>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSaveFile>
#include <QStyleHints>
#include <QThreadPool>
#include <QUrl>
#include <QUuid>

#include <windows.h>

#include <algorithm>
#include <thread>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr qint64 kMaxFile = 16 << 20;

struct SystemLocation {
    QStringView key;
    const char* label;
    QStringView glyph;
};

// The keys of the virtual folders already in places.txt. They open through
// the same catalog in the search box, favorites and Explorer's shortcut menu.
constexpr SystemLocation kSystemLocations[] {
    {u"winshun/this-pc", QT_TRANSLATE_NOOP("ws::FavoritesSettings", "此电脑"), u"ph:desktop"},
    {u"winshun/recycle-bin", QT_TRANSLATE_NOOP("ws::FavoritesSettings", "回收站"), u"ph:trash"}
};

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

QString lastName(const QString& path)
{
    const QString name = path.mid(path.lastIndexOf(u'\\') + 1);
    return name.isEmpty() ? path : name;
}

// What a plugin favorite was called when kept: what an emptied name goes back to.
QString keptTitle(const Favorite& f)
{
    const QString title = f.pluginItem.value(u"title"_s).toString().trimmed();
    return title.isEmpty() ? f.name : title;
}

bool isPackaged(const AppInfo& app)
{
    return app.kind == AppKind::Store || app.kind == AppKind::System || app.kind == AppKind::Package;
}

QString appIconOf(const AppInfo& app, bool isDark)
{
    return app.portable ? FileIconProvider::iconUrl(app.target, false)
                        : FileIconProvider::appIconUrl(app.id, isPackaged(app), isDark);
}

QString appSubtitleOf(const AppInfo& app)
{
    if (isPackaged(app))
        return FavoritesSettings::tr("Microsoft Store 或 Windows 自带的应用");
    if (app.target.isEmpty())
        return FavoritesSettings::tr("开始菜单里的应用");
    return QDir::toNativeSeparators(app.target);
}

const PlaceInfo* findPlace(const PlaceList& places, const QString& path)
{
    const QString key = placeKeyOf(path);
    const auto it = std::find_if(places.begin(), places.end(), [&](const PlaceInfo& p) { return p.key == key; });
    return key.isEmpty() || it == places.end() ? nullptr : &*it;
}

enum class Where { Local, Network, Unknown };

// Where a path is: on this PC's disks, on a network (a drive letter mapped
// to a share, or a share), or nowhere to ask.
Where whereIs(const QString& path)
{
    if (path.startsWith(u"\\\\"))
        return Where::Network;
    if (path.size() < 2 || path[1] != u':' || (path.size() > 2 && path[2] != u'\\'))
        return Where::Unknown;
    const wchar_t root[] {static_cast<wchar_t>(path[0].unicode()), L':', L'\\', L'\0'};
    const UINT type = ::GetDriveTypeW(root);
    if (type == DRIVE_REMOTE)
        return Where::Network;
    if (type == DRIVE_NO_ROOT_DIR)
        return !unc::fromMappedDrive(std::wstring_view(root, 2)).empty() ? Where::Network : Where::Unknown;
    return type == DRIVE_UNKNOWN ? Where::Unknown : Where::Local;
}

// What the disk says of a path: whether it is not there (not when its
// server does not answer, or it will not say: no access, no disk in the
// drive; as the launcher tells, SearchEngine's RecentOnDisk), else its date
// and a file's size, for the sorts (GitHub #397). The same one call.
struct Seen {
    bool gone = false;
    bool known = false;
    FavoriteFacts facts;
};

Seen seen(const QString& path)
{
    const unc::PathProbeResult probed = unc::probePath(path.toStdWString(), unc::DiskProbe::windows());
    if (probed.found) {
        Seen s;
        s.known = true;
        if (probed.writtenTicks > 116444736000000000ULL)
            s.facts.modified = static_cast<qint64>((probed.writtenTicks - 116444736000000000ULL) / 10000000ULL);
        if (!probed.isDir)
            s.facts.size = probed.size;
        return s;
    }
    return {probed.gone, false, {}};
}

bool dark()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

} // namespace

FavoritesSettings::FavoritesSettings(SettingsEditor* editor, QObject* parent)
    : QObject(parent)
    , m_editor(editor)
{
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        refresh();
        emit availableAppsChanged();
    });
    // A web favorite's site sent its icon: its row, and the form's picture.
    connect(siteicons::notifier(), &siteicons::Notifier::fetched, this, [this] {
        ++m_siteIconsArrived;
        emit siteIconArrived();
        if (std::ranges::any_of(m_items, [](const QVariant& item) { return item.toMap().value(u"web"_s).toBool(); }))
            refresh();
    });
}

void FavoritesSettings::setStore(Favorites* favorites)
{
    if (m_store)
        disconnect(m_store, nullptr, this, nullptr);
    m_store = favorites;
    if (favorites) {
        connect(favorites, &Favorites::changed, this, [this] {
            refresh();
            emit orderChanged();
            lookForMissing();
        });
    }
    refresh();
    emit orderChanged();
    lookForMissing();
}

QString FavoritesSettings::sort() const
{
    if (m_pendingSort != FavoriteSort::None)
        return favoriteSortName(m_pendingSort);
    return m_store ? favoriteSortName(m_store->sort()) : QString();
}

bool FavoritesSettings::sortDescending() const
{
    if (m_pendingSort != FavoriteSort::None)
        return m_pendingDescending;
    return m_store && m_store->sortDescending();
}

void FavoritesSettings::sortBy(const QString& column)
{
    const FavoriteSort clicked = favoriteSortNamed(column);
    if (!m_store || clicked == FavoriteSort::None)
        return;
    const bool newestFirst = clicked == FavoriteSort::Modified || clicked == FavoriteSort::Size; // as Explorer
    const FavoriteSort now = m_pendingSort != FavoriteSort::None ? m_pendingSort : m_store->sort();
    const bool descending = sortDescending();
    if (now == clicked && descending != newestFirst) { // the third click: as before
        restoreOrder();
        return;
    }
    const bool way = now == clicked ? !descending : newestFirst;
    if (clicked == FavoriteSort::Name || clicked == FavoriteSort::Type) {
        m_pendingSort = FavoriteSort::None;
        if (!m_store->sortBy(clicked, way))
            emit orderChanged();
        return;
    }
    m_pendingSort = clicked;
    m_pendingDescending = way;
    emit orderChanged();
    lookForMissing(); // the dates and sizes as they are now; sorted when the disks have said
}

void FavoritesSettings::restoreOrder()
{
    m_pendingSort = FavoriteSort::None;
    if (!m_store || !m_store->restoreOrder())
        emit orderChanged();
}

void FavoritesSettings::applyPendingSort()
{
    if (m_pendingSort == FavoriteSort::None || !m_store)
        return;
    const FavoriteSort sort = std::exchange(m_pendingSort, FavoriteSort::None);
    if (!m_store->sortBy(sort, m_pendingDescending, m_facts))
        emit orderChanged(); // already in that order
}

void FavoritesSettings::setCatalogs(AppCatalog* apps, SystemCatalog* places)
{
    if (m_apps)
        disconnect(m_apps, nullptr, this, nullptr);
    if (m_places)
        disconnect(m_places, nullptr, this, nullptr);
    m_apps = apps;
    m_places = places;
    if (apps) {
        connect(apps, &AppCatalog::changed, this, [this] {
            refresh();
            emit availableAppsChanged();
        });
    }
    if (places)
        connect(places, &SystemCatalog::changed, this, &FavoritesSettings::refresh);
    refresh();
    emit availableAppsChanged();
}

void FavoritesSettings::setPluginNames(std::function<QString(const QString& pluginId)> names)
{
    m_pluginNames = std::move(names);
    refresh();
}

QString FavoritesSettings::ownName(const Favorite& f) const
{
    if (f.kind == Favorite::Kind::App) {
        if (const auto apps = m_apps ? m_apps->apps() : nullptr; apps) {
            if (const AppInfo* app = findApp(*apps, f.path))
                return app->name;
        }
        if (f.isPortableApp()) {
            const QString stem = QFileInfo(f.path).completeBaseName();
            return stem.isEmpty() ? lastName(f.path) : stem;
        }
    }
    if (f.kind == Favorite::Kind::Place && m_places) {
        if (const auto places = m_places->places(); places) {
            if (const PlaceInfo* place = findPlace(*places, f.path))
                return place->name;
        }
    }
    if (f.kind == Favorite::Kind::Plugin)
        return keptTitle(f);
    return f.isFileOrFolder() ? lastName(f.path) : f.name;
}

void FavoritesSettings::setSelectedGroup(const QString& groupId)
{
    QString normalized;
    if (m_store && !m_store->groups().isEmpty()) {
        if (groupId == kUngroupedFavoriteFilter)
            normalized = kUngroupedFavoriteFilter.toString();
        else if (!groupId.isEmpty() && m_store->indexOfGroup(groupId) >= 0)
            normalized = groupId;
    }
    if (normalized == m_selectedGroup)
        return;
    m_selectedGroup = normalized;
    rebuildVisibleItems();
    emit selectedGroupChanged();
}

QString FavoritesSettings::activeAddGroup() const
{
    if (!m_store || m_selectedGroup.isEmpty() || m_selectedGroup == kUngroupedFavoriteFilter)
        return {};
    return m_store->indexOfGroup(m_selectedGroup) >= 0 ? m_selectedGroup : QString();
}

void FavoritesSettings::rebuildVisibleItems()
{
    QVariantList visible;
    if (m_selectedGroup.isEmpty()) {
        visible = m_items;
    } else {
        visible.reserve(m_items.size());
        const bool ungroupedOnly = m_selectedGroup == kUngroupedFavoriteFilter;
        for (const QVariant& entry : std::as_const(m_items)) {
            const QString g = entry.toMap().value(u"group"_s).toString();
            if (ungroupedOnly ? g.isEmpty() : g == m_selectedGroup)
                visible.append(entry);
        }
    }
    if (visible == m_visibleItems)
        return;
    m_visibleItems = std::move(visible);
    emit visibleItemsChanged();
}

void FavoritesSettings::refresh()
{
    QVariantList items;
    QHash<QString, int> groupCounts;
    int ungroupedCount = 0;
    const std::shared_ptr<const AppList> apps = m_apps ? m_apps->apps() : nullptr;
    const std::shared_ptr<const PlaceList> places = m_places ? m_places->places() : nullptr;
    const FavoriteList storeItems = m_store ? m_store->items() : FavoriteList();
    const FavoriteGroupList storeGroups = m_store ? m_store->groups() : FavoriteGroupList();
    items.reserve(storeItems.size());
    for (qsizetype i = 0; i < storeItems.size(); ++i) {
        const Favorite& f = storeItems[i];
        QString icon;
        QString shownPath = f.path;
        bool missing = m_missing.contains(pathtext::pathKey(f.path));
        if (f.kind == Favorite::Kind::App) {
            const AppInfo* app = apps ? findApp(*apps, f.path) : nullptr;
            if (f.isPortableApp()) {
                icon = FileIconProvider::iconUrl(f.path, false);
                shownPath = tr("应用 · %1").arg(f.path);
            } else {
                const bool packaged = app && isPackaged(*app);
                icon = FileIconProvider::appIconUrl(appIdOf(f.path), packaged, dark());
                shownPath = tr("应用");
                missing = apps && !apps->empty() && !app;
            }
        } else if (f.kind == Favorite::Kind::Place) {
            const PlaceInfo* place = places ? findPlace(*places, f.path) : nullptr;
            if (place) {
                icon = place->icon.startsWith(u"app:") ? FileIconProvider::appIconUrl(place->icon.mid(4), true, dark())
                                                       : FileIconProvider::placeIconUrl(place->icon, dark());
            }
            shownPath = tr("系统");
            missing = places && windowsPlacesRead(*places) && !place; // not read yet: not known to be missing
        } else if (f.kind == Favorite::Kind::Command) {
            icon = FileIconProvider::commandIconUrl(f.command, f.workingDirectory, f.icon, dark());
            shownPath = f.pressesKeys() ? tr("快捷键 %1").arg(f.command.mid(keychord::kCommandPrefix.size()))
                : f.opensAddress()      ? displayWebUrl(f.command) : f.command;
            missing = false;
        } else if (f.kind == Favorite::Kind::Plugin) {
            const QString pluginId = pluginFavoritePath(f.path).pluginId;
            icon = FileIconProvider::pluginIconUrl(pluginId, f.pluginItem.value(u"icon"_s).toString(), dark());
            const QString plugin = m_pluginNames ? m_pluginNames(pluginId) : QString();
            shownPath = plugin.isEmpty() ? tr("插件功能") : tr("插件功能 · %1").arg(plugin);
            missing = m_pluginNames && plugin.isEmpty(); // uninstalled
        } else {
            icon = FileIconProvider::iconUrl(f.path, f.kind == Favorite::Kind::Folder);
        }
        QString modifiedText;
        QString sizeText;
        if (f.isFileOrFolder() && !missing) {
            const FavoriteFacts facts = m_facts.value(pathtext::pathKey(f.path));
            if (facts.modified > 0)
                modifiedText = QDateTime::fromSecsSinceEpoch(facts.modified).toLocalTime().toString(u"yyyy-MM-dd HH:mm"_s);
            if (f.kind == Favorite::Kind::File && facts.size >= 0)
                sizeText = ws::sizeText(static_cast<std::uint64_t>(facts.size));
        }
        const QString groupName = favoriteGroupName(storeGroups, f.group);
        const QString validGroup = groupName.isEmpty() ? QString() : f.group;
        if (validGroup.isEmpty())
            ++ungroupedCount;
        else
            ++groupCounts[validGroup];
        items.append(QVariantMap {
            {u"path"_s, f.path},
            {u"name"_s, f.name},
            {u"ownName"_s, ownName(f)},
            {u"keyword"_s, f.keyword},
            {u"kind"_s, kindName(f.kind)},
            {u"icon"_s, icon},
            {u"shownPath"_s, shownPath},
            {u"missing"_s, missing},
            {u"repickable"_s, f.isFileOrFolder() || f.isPortableApp()},
            {u"command"_s, f.command},
            {u"workingDirectory"_s, f.workingDirectory},
            {u"commandIcon"_s, f.icon},
            {u"silent"_s, f.silent},
            {u"administrator"_s, f.runAsAdmin},
            {u"searchFiles"_s, f.searchFiles},
            {u"fileMenu"_s, f.fileMenu},
            {u"pressesKeys"_s, f.pressesKeys()},
            {u"web"_s, f.opensAddress()},
            {u"keys"_s, f.pressesKeys() ? f.command.mid(keychord::kCommandPrefix.size()) : QString()},
            {u"modifiedText"_s, modifiedText},
            {u"sizeText"_s, sizeText},
            {u"group"_s, validGroup},
            {u"groupName"_s, groupName},
            {u"storeIndex"_s, static_cast<int>(i)},
            {u"hotkey"_s, f.hotkey},
            {u"hotkeyError"_s, f.hotkey.isEmpty() ? QString() : m_hotkeyErrors.value(f.path.toCaseFolded())},
        });
    }
    QVariantList groups;
    groups.reserve(storeGroups.size());
    for (const FavoriteGroup& g : storeGroups) {
        groups.append(QVariantMap {
            {u"id"_s, g.id},
            {u"name"_s, g.name},
            {u"count"_s, groupCounts.value(g.id, 0)},
        });
    }
    QString nextSelected = m_selectedGroup;
    if (storeGroups.isEmpty()) {
        nextSelected.clear();
    } else if (!nextSelected.isEmpty() && nextSelected != kUngroupedFavoriteFilter
        && indexOfFavoriteGroup(storeGroups, nextSelected) < 0) {
        nextSelected.clear();
    } else if (nextSelected == kUngroupedFavoriteFilter && ungroupedCount == 0) {
        nextSelected.clear();
    }
    const bool itemsDiff = items != m_items || ungroupedCount != m_ungroupedCount;
    const bool groupsDiff = groups != m_groups;
    const bool selectedDiff = nextSelected != m_selectedGroup;
    m_items = std::move(items);
    m_ungroupedCount = ungroupedCount;
    m_groups = std::move(groups);
    m_selectedGroup = std::move(nextSelected);
    rebuildVisibleItems();
    if (groupsDiff)
        emit groupsChanged();
    if (selectedDiff)
        emit selectedGroupChanged();
    if (itemsDiff)
        emit itemsChanged();
}

void FavoritesSettings::lookForMissing()
{
    QStringList local;
    QStringList network;
    for (const Favorite& f : m_store ? m_store->items() : FavoriteList()) {
        if (!f.isFileOrFolder() && !f.isPortableApp())
            continue;
        const Where where = whereIs(f.path);
        if (where == Where::Local)
            local.append(f.path);
        else if (where == Where::Network)
            network.append(f.path);
    }
    const int look = ++m_looks;
    // This PC's disks first, shown at once; then those on a network, which
    // may take long: until then they keep what was known of them.
    std::thread([self = QPointer(this), look, local, network] {
        const auto tell = [&](QSet<QString> missing, FavoriteFactsMap facts, bool final) {
            QMetaObject::invokeMethod(qApp, [self, look, missing = std::move(missing), facts = std::move(facts), final, network]() mutable {
                if (!self || look != self->m_looks)
                    return;
                if (!final) {
                    for (const QString& path : network) {
                        const QString key = pathtext::pathKey(path);
                        if (self->m_missing.contains(key))
                            missing.insert(key);
                        if (const auto known = self->m_facts.constFind(key); known != self->m_facts.cend())
                            facts.insert(key, *known);
                    }
                }
                self->m_missing = std::move(missing);
                self->m_facts = std::move(facts);
                self->refresh();
                // Sorted once this PC's disks have said; those on a network as last known.
                self->applyPendingSort();
            }, Qt::QueuedConnection);
        };
        QSet<QString> missing;
        FavoriteFactsMap facts;
        const auto lookAt = [&](const QString& path) {
            const Seen s = seen(path);
            if (s.gone)
                missing.insert(pathtext::pathKey(path));
            else if (s.known)
                facts.insert(pathtext::pathKey(path), s.facts);
        };
        for (const QString& path : local)
            lookAt(path);
        tell(missing, facts, network.isEmpty());
        if (network.isEmpty())
            return;
        for (const QString& path : network) {
            // A server that does not answer would take Windows half a minute to say so.
            if (path.startsWith(u"\\\\") && !share::reachablePath(path.toStdWString()))
                continue;
            lookAt(path);
        }
        tell(missing, facts, true);
    }).detach();
}

void FavoritesSettings::setMessage(const QString& message)
{
    if (message == m_message)
        return;
    m_message = message;
    emit messageChanged();
}

QString FavoritesSettings::keywordOwner(const QString& keyword) const
{
    if (!m_store)
        return {};
    const qsizetype i = typedFavoriteKeyword(m_store->items(), keyword);
    return i < 0 ? QString() : m_store->items()[i].name;
}

QString FavoritesSettings::validateKeyword(int index, const QString& word) const
{
    if (!word.isEmpty()) {
        if (!isValidFavoriteKeyword(word))
            return tr("关键词里不能有空格、引号、斜杠或冒号");
        for (qsizetype i = 0; i < m_store->items().size(); ++i) {
            const Favorite& other = m_store->items()[i];
            if (i != index && other.keyword.compare(word, Qt::CaseInsensitive) == 0)
                return tr("关键词“%1”已经给了“%2”").arg(other.keyword, other.name);
        }
        for (const WebShortcut& web : m_editor->m_settings.webShortcutsInUse()) {
            if (web.keyword.compare(word, Qt::CaseInsensitive) == 0)
                return tr("关键词“%1”已经给了网页搜索“%2”").arg(web.keyword, web.name);
        }
        if (const QString taken = m_editor->captureKeywordTaken(word); !taken.isEmpty())
            return taken;
    }
    return {};
}

QString FavoritesSettings::validateGroupName(const QString& name, const QString& ignoreId) const
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return tr("请填写分组名称");
    if (trimmed.size() > kMaxFavoriteGroupName)
        return tr("分组名称最多 %1 个字").arg(kMaxFavoriteGroupName);
    if (!isValidFavoriteGroupName(trimmed))
        return tr("分组名称里不能有换行或控制字符");
    if (m_store) {
        const qsizetype existing = m_store->indexOfGroupName(trimmed);
        if (existing >= 0 && m_store->groups()[existing].id != ignoreId)
            return tr("已经有“%1”这个分组了").arg(m_store->groups()[existing].name);
    }
    return {};
}

QString FavoritesSettings::createGroup(const QString& name, bool select)
{
    if (!m_store)
        return tr("收藏夹还没准备好");
    if (m_store->groups().size() >= kMaxFavoriteGroups)
        return tr("最多建 %1 个分组").arg(kMaxFavoriteGroups);
    if (const QString error = validateGroupName(name); !error.isEmpty())
        return error;
    const QString id = m_store->addGroup(name.trimmed());
    if (id.isEmpty())
        return tr("创建分组失败");
    if (select)
        setSelectedGroup(id);
    setMessage(tr("已新建分组“%1”").arg(name.trimmed()));
    return {};
}

QString FavoritesSettings::renameGroup(const QString& groupId, const QString& name)
{
    if (!m_store || m_store->indexOfGroup(groupId) < 0)
        return tr("这个分组已经不在了");
    if (const QString error = validateGroupName(name, groupId); !error.isEmpty())
        return error;
    const QString trimmed = name.trimmed();
    if (m_store->groupName(groupId) == trimmed)
        return {};
    if (!m_store->renameGroup(groupId, trimmed))
        return tr("重命名分组失败");
    setMessage(tr("分组已改名为“%1”").arg(trimmed));
    return {};
}

bool FavoritesSettings::moveGroup(int from, int to)
{
    return m_store && m_store->moveGroup(from, to);
}

void FavoritesSettings::removeGroup(const QString& groupId)
{
    if (!m_store)
        return;
    const QString name = m_store->groupName(groupId);
    if (name.isEmpty())
        return;
    const int moved = static_cast<int>(std::ranges::count_if(m_store->items(),
        [&](const Favorite& f) { return f.group == groupId; }));
    if (!m_store->removeGroup(groupId))
        return;
    if (moved > 0)
        setMessage(tr("已删除分组“%1”，原有 %n 项收藏已移至未分组", "", moved).arg(name));
    else
        setMessage(tr("已删除分组“%1”").arg(name));
}

bool FavoritesSettings::setItemGroup(int index, const QString& groupId)
{
    if (!m_store)
        return false;
    return m_store->setItemGroupAt(index, groupId);
}

QString FavoritesSettings::groupIdByName(const QString& name) const
{
    if (!m_store)
        return {};
    const qsizetype at = m_store->indexOfGroupName(name);
    return at >= 0 ? m_store->groups()[at].id : QString();
}

QString FavoritesSettings::save(int index, const QString& name, const QString& keyword, const QVariant& group)
{
    if (!m_store || index < 0 || index >= m_store->items().size())
        return tr("这一项已经不在了");
    Favorite f = m_store->items()[index];
    const QString word = keyword.trimmed();
    if (const QString error = validateKeyword(index, word); !error.isEmpty())
        return error;
    f.keyword = word;
    f.name = name.trimmed().isEmpty() ? ownName(f) : name.trimmed();
    if (group.isValid() && !group.isNull()) {
        const QString g = group.toString();
        f.group = g.isEmpty() || m_store->indexOfGroup(g) >= 0 ? g : QString();
    }
    m_store->update(index, f);
    return {};
}

QString FavoritesSettings::setHotkey(int index, const QString& hotkey)
{
    if (!m_store || index < 0 || index >= m_store->items().size())
        return tr("这一项已经不在了");
    Favorite f = m_store->items()[index];
    const QString keys = hotkey.trimmed();
    if (f.pressesKeys() || f.hotkey == keys)
        return {};
    if (const QString taken = hotkeyTaken(m_store->items(), index, keys); !taken.isEmpty())
        return taken;
    f.hotkey = keys;
    m_store->update(index, f); // the app registers it (Favorites::changed), and says why when it cannot
    return {};
}

QString FavoritesSettings::hotkeyTaken(const FavoriteList& favorites, qsizetype index, const QString& keys)
{
    if (keys.isEmpty())
        return {};
    const QString wanted = hotkeys::normalized(keys);
    for (qsizetype i = 0; i < favorites.size(); ++i) {
        const Favorite& other = favorites[i];
        if (i != index && !other.hotkey.isEmpty() && hotkeys::normalized(other.hotkey) == wanted)
            return tr("%1 已用于收藏“%2”，请换一个，或先去掉那一项的快捷键。").arg(keys, other.name);
    }
    return {};
}

void FavoritesSettings::setHotkeyErrors(QHash<QString, QString> errors)
{
    if (m_hotkeyErrors == errors)
        return;
    m_hotkeyErrors = std::move(errors);
    refresh();
}

QString FavoritesSettings::saveCommand(int index, const QString& name, const QString& keyword,
    const QString& command, const QString& directory, const QString& icon, bool silent, bool administrator,
    bool searchFiles, bool fileMenu, const QVariant& group)
{
    if (!m_store || index < -1 || index >= m_store->items().size()
        || (index >= 0 && m_store->items()[index].kind != Favorite::Kind::Command))
        return tr("这一项已经不在了");
    const QString word = keyword.trimmed();
    if (name.trimmed().isEmpty() || word.isEmpty())
        return tr("请填写名称和关键词");
    if (const QString error = validateKeyword(index, word); !error.isEmpty())
        return error;
    const QString line = command.trimmed();
    if (keychord::isCommand(line))
        return tr("要按快捷键，请用“添加快捷键”");
    if (line.isEmpty() || line.contains(QChar::Null) || line.contains(u'\n') || line.contains(u'\r')
        || (line.startsWith(u'"') && line.indexOf(u'"', 1) < 0))
        return tr("请填写有效的单行命令；含空格的程序路径请加双引号");
    const auto [program, arguments] = splitCommand(line);
    if (program.isEmpty() || program.contains(u"{query}"))
        return tr("{query} 只能放在程序后面的参数中");
    if (directory.contains(QChar::Null) || directory.contains(u'\n') || directory.contains(u'\r')
        || directory.contains(u'"'))
        return tr("工作文件夹请填写路径，不要加引号");
    if (!icon.isEmpty() && favoriteIconPng(icon).isEmpty())
        return tr("图标读不了，请重新选择或恢复自动提取");
    Favorite f = index >= 0 ? m_store->items()[index] : Favorite();
    f.kind = Favorite::Kind::Command;
    if (index < 0)
        f.path = u"winshun-command:"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    f.name = name.trimmed();
    f.keyword = word;
    f.command = line;
    f.workingDirectory = QDir::toNativeSeparators(directory.trimmed());
    f.icon = icon;
    f.silent = silent;
    f.runAsAdmin = administrator;
    f.searchFiles = searchFiles && line.contains(u"{query}"); // nothing to hand a file to otherwise
    f.fileMenu = fileMenu && line.contains(u"{query}"); // nor here
    if (group.isValid() && !group.isNull()) {
        const QString g = group.toString();
        f.group = g.isEmpty() || m_store->indexOfGroup(g) >= 0 ? g : QString();
    } else if (index < 0) {
        f.group = activeAddGroup();
    }
    if (index < 0)
        m_store->add(f);
    else
        m_store->update(index, f);
    return {};
}

QString FavoritesSettings::saveKeys(int index, const QString& name, const QString& keyword, const QString& keys,
    const QString& icon, const QVariant& group)
{
    if (!m_store || index < -1 || index >= m_store->items().size()
        || (index >= 0 && !m_store->items()[index].pressesKeys()))
        return tr("这一项已经不在了");
    const QString word = keyword.trimmed();
    if (name.trimmed().isEmpty() || word.isEmpty())
        return tr("请填写名称和关键词");
    if (const QString error = validateKeyword(index, word); !error.isEmpty())
        return error;
    const std::optional<keychord::Chord> chord = keychord::parse(keys);
    if (!chord)
        return tr("请点“快捷键”框，再按下要按的组合键");
    if (!keychord::sendable(*chord))
        return tr("Windows 不允许程序按这个组合键，只能在键盘上按");
    if (!icon.isEmpty() && favoriteIconPng(icon).isEmpty())
        return tr("图标读不了，请重新选择或恢复自动提取");
    Favorite f = index >= 0 ? m_store->items()[index] : Favorite();
    f.kind = Favorite::Kind::Command;
    if (index < 0)
        f.path = u"winshun-command:"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    f.name = name.trimmed();
    f.keyword = word;
    f.command = keychord::command(*chord);
    f.icon = icon;
    if (group.isValid() && !group.isNull()) {
        const QString g = group.toString();
        f.group = g.isEmpty() || m_store->indexOfGroup(g) >= 0 ? g : QString();
    } else if (index < 0) {
        f.group = activeAddGroup();
    }
    if (index < 0)
        m_store->add(f);
    else
        m_store->update(index, f);
    return {};
}

QString FavoritesSettings::saveAddress(int index, const QString& name, const QString& keyword, const QString& address,
    const QString& icon, const QVariant& group)
{
    if (!m_store || index < -1 || index >= m_store->items().size()
        || (index >= 0 && !m_store->items()[index].opensAddress()))
        return tr("这一项已经不在了");
    const QString url = addressFrom(address);
    if (url.isEmpty())
        return tr("请填写网址，例如 %1").arg(u"https://www.zhihu.com"_s);
    if (const qsizetype kept = indexOfAddress(m_store->items(), url); kept >= 0 && kept != index)
        return tr("这个网址已经收藏过了：%1").arg(m_store->items()[kept].name);
    const QString word = keyword.trimmed();
    if (const QString error = validateKeyword(index, word); !word.isEmpty() && !error.isEmpty())
        return error;
    if (!icon.isEmpty() && favoriteIconPng(icon).isEmpty())
        return tr("图标读不了，请重新选择或恢复自动提取");
    Favorite f = index >= 0 ? m_store->items()[index] : addressFavorite(url);
    f.command = url;
    f.name = name.trimmed().isEmpty() ? addressFavorite(url).name : name.trimmed();
    f.keyword = word;
    f.icon = icon;
    f.workingDirectory.clear();
    f.silent = f.runAsAdmin = f.searchFiles = f.fileMenu = false;
    if (group.isValid() && !group.isNull()) {
        const QString g = group.toString();
        f.group = g.isEmpty() || m_store->indexOfGroup(g) >= 0 ? g : QString();
    } else if (index < 0) {
        f.group = activeAddGroup();
    }
    if (index < 0)
        m_store->add(f);
    else
        m_store->update(index, f);
    if (name.trimmed().isEmpty())
        webfavorites::nameByPage(m_store, f.path);
    return {};
}

QString FavoritesSettings::addressFrom(const QString& text) const
{
    return typedWebAddress(text).value_or(QString());
}

void FavoritesSettings::lookUpTitle(const QString& url)
{
    webfavorites::readTitle(url, this, [this, url](const QString& title) { emit titleRead(url, title); });
}

void FavoritesSettings::addLink(const QString& url, const QString& title)
{
    if (!m_store)
        return;
    const QString address = addressFrom(url);
    if (address.isEmpty()) {
        setMessage(tr("只能收藏网页链接、文件和文件夹"));
        return;
    }
    if (indexOfAddress(m_store->items(), address) >= 0) {
        setMessage(tr("它已经在收藏夹里了"));
        return;
    }
    Favorite f = addressFavorite(address, title);
    f.group = activeAddGroup();
    if (!m_store->add(f))
        return;
    setMessage(tr("已添加 %n 项", "", 1));
    if (title.trimmed().isEmpty())
        webfavorites::nameByPage(m_store, f.path);
}

QString FavoritesSettings::keysOf(int key, int modifiers) const
{
    const std::optional<keychord::Chord> chord = keychord::fromQt(key, Qt::KeyboardModifiers::fromInt(modifiers));
    return chord && keychord::sendable(*chord) ? keychord::text(*chord) : QString();
}

QString FavoritesSettings::pickCommand()
{
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("选择程序"),
        {{tr("程序和脚本"), u"*.exe;*.com;*.bat;*.cmd;*.lnk"_s}, {tr("所有文件"), u"*.*"_s}});
    return path.isEmpty() ? QString() : u'"' + QDir::toNativeSeparators(path) + u'"';
}

QString FavoritesSettings::commandIconUrl(const QString& command, const QString& directory, const QString& icon, bool dark) const
{
    return FileIconProvider::commandIconUrl(command, directory, icon, dark);
}

int FavoritesSettings::pickCommandIcon()
{
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("选择命令图标"),
        {{tr("图片或程序（PNG、ICO、SVG、EXE、快捷方式）"), u"*.png;*.ico;*.svg;*.exe;*.lnk"_s}});
    if (path.isEmpty())
        return 0;
    return loadCommandIcon(path);
}

int FavoritesSettings::loadCommandIcon(const QString& path)
{
    const int request = ++m_iconRequest;
    QThreadPool::globalInstance()->start([self = QPointer(this), path, request] {
        QImage image;
        QString error;
        const QString suffix = QFileInfo(path).suffix();
        if (suffix.compare(u"exe"_s, Qt::CaseInsensitive) == 0 || suffix.compare(u"lnk"_s, Qt::CaseInsensitive) == 0) {
            image = FileIconProvider::fileIcon(path, 128);
        } else {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                error = tr("读不了这个文件");
            } else if (file.size() > 1 << 20) {
                error = tr("图片太大了：请选择 1 MB 以内的 PNG、ICO 或 SVG");
            } else {
                const QByteArray bytes = file.read(1 << 20);
                svgicon::Problem problem = svgicon::Problem::None;
                image = svgicon::looksLikeSvg(bytes) ? svgicon::render(bytes, 128, &problem) : siteicon::decode(bytes);
                if (problem == svgicon::Problem::External)
                    error = tr("SVG 引用了外部文件或网址，请选择不含外部引用的图标");
            }
        }
        QString icon;
        if (!image.isNull()) {
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            if (siteicon::normalized(image).save(&buffer, "PNG"))
                icon = QString::fromLatin1("data:image/png;base64," + png.toBase64());
        }
        if (icon.isEmpty() && error.isEmpty())
            error = tr("无法读取图标，请选择有效的 PNG、ICO、SVG、程序或快捷方式");
        QMetaObject::invokeMethod(qApp, [self, request, icon, error] {
            if (self)
                emit self->commandIconReady(request, icon, error);
        }, Qt::QueuedConnection);
    });
    return request;
}

void FavoritesSettings::remove(int index)
{
    if (m_store && index >= 0 && index < m_store->items().size())
        m_store->remove(m_store->items()[index].path);
}

bool FavoritesSettings::move(int from, int to)
{
    return m_store && m_store->move(from, to);
}

void FavoritesSettings::addPicked(const QStringList& paths)
{
    if (!m_store || paths.isEmpty())
        return;
    const QString targetGroup = activeAddGroup();
    FavoriteList favorites;
    for (const QString& picked : paths) {
        const QFileInfo info(picked);
        Favorite f = favoriteForPath(info.absoluteFilePath(), info.isDir());
        f.group = targetGroup;
        favorites.append(std::move(f));
    }
    const int added = m_store->addAll(favorites);
    const int there = static_cast<int>(favorites.size()) - added;
    if (there == 0)
        setMessage(tr("已添加 %n 项", "", added));
    else if (added == 0)
        setMessage(there == 1 ? tr("它已经在收藏夹里了") : tr("这 %n 项都已在收藏夹里", "", there));
    else
        setMessage(tr("已添加 %n 项", "", added) + tr("，") + tr("%n 项本来就有", "", there));
}

void FavoritesSettings::addFolder()
{
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    if (const QString path = shell::pickFolder(owner, tr("选择要收藏的文件夹")); !path.isEmpty())
        addPicked({path});
}

void FavoritesSettings::addFile()
{
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    if (const QString path = shell::pickFile(owner, tr("选择要收藏的文件"), {{tr("所有文件"), u"*.*"_s}}); !path.isEmpty())
        addPicked({path});
}

int FavoritesSettings::availableAppCount() const
{
    const std::shared_ptr<const AppList> apps = m_apps ? m_apps->apps() : nullptr;
    if (!apps)
        return 0;
    return static_cast<int>(std::ranges::count_if(*apps, [](const AppInfo& a) { return !a.auxiliary; }));
}

int FavoritesSettings::favoriteAppCount() const
{
    if (!m_store)
        return 0;
    return static_cast<int>(std::ranges::count_if(m_store->items(), [](const Favorite& f) { return f.kind == Favorite::Kind::App; }));
}

QVariantList FavoritesSettings::filterApps(const QString& query) const
{
    const std::shared_ptr<const AppList> apps = m_apps ? m_apps->apps() : nullptr;
    if (!apps || apps->empty())
        return {};

    std::vector<std::size_t> order;
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        order.reserve(apps->size());
        for (std::size_t i = 0; i < apps->size(); ++i) {
            if (!(*apps)[i].auxiliary)
                order.push_back(i);
        }
        QCollator byName;
        byName.setCaseSensitivity(Qt::CaseInsensitive);
        byName.setNumericMode(true);
        std::stable_sort(order.begin(), order.end(),
            [&](std::size_t a, std::size_t b) { return byName.compare((*apps)[a].name, (*apps)[b].name) < 0; });
    } else {
        QSet<std::size_t> seenIndex;
        if (const ParsedQuery parsed = parseQuery(trimmed, false); parsed.error.isEmpty()) {
            const NameMatcher matcher(parsed, false);
            for (const AppHit& hit : searchApps(*apps, parsed, matcher, {}, {}, FuzzyMode::Off)) {
                if ((*apps)[hit.index].auxiliary || seenIndex.contains(hit.index))
                    continue;
                seenIndex.insert(hit.index);
                order.push_back(hit.index);
            }
        }
        // Also match by file path / folder for portable or desktop apps.
        const QString needle = QString(trimmed).replace(u'/', u'\\');
        for (std::size_t i = 0; i < apps->size(); ++i) {
            const AppInfo& app = (*apps)[i];
            if (app.auxiliary || seenIndex.contains(i))
                continue;
            if (app.target.contains(needle, Qt::CaseInsensitive) || app.name.contains(trimmed, Qt::CaseInsensitive)
                || app.ownName.contains(trimmed, Qt::CaseInsensitive)) {
                seenIndex.insert(i);
                order.push_back(i);
            }
        }
    }

    const bool isDark = dark();
    QVariantList result;
    result.reserve(static_cast<qsizetype>(order.size()));
    for (const std::size_t i : order) {
        const AppInfo& app = (*apps)[i];
        const QString path = app.launchPath();
        result.append(QVariantMap {
            {u"path"_s, path},
            {u"name"_s, app.name},
            {u"subtitle"_s, appSubtitleOf(app)},
            {u"icon"_s, appIconOf(app, isDark)},
            {u"added"_s, m_store && m_store->contains(path)},
        });
    }
    return result;
}

bool FavoritesSettings::contains(const QString& path) const
{
    return m_store && m_store->contains(path);
}

bool FavoritesSettings::toggleApp(const QString& path)
{
    if (!m_store || path.isEmpty())
        return false;
    if (const qsizetype existing = m_store->indexOf(path); existing >= 0) {
        const QString name = m_store->items()[existing].name;
        m_store->remove(path);
        setMessage(tr("已从收藏夹移除“%1”").arg(name));
        return false;
    }
    const std::shared_ptr<const AppList> apps = m_apps ? m_apps->apps() : nullptr;
    if (const AppInfo* app = apps ? findApp(*apps, path) : nullptr) {
        Favorite f {Favorite::Kind::App, app->launchPath(), app->name, {}};
        f.group = activeAddGroup();
        if (m_store->add(f)) {
            setMessage(tr("已把“%1”加入收藏夹").arg(f.name));
            return true;
        }
        return false;
    }
    return addAppProgram(path);
}

void FavoritesSettings::addAppFile()
{
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("选择要收藏的程序"),
        {{tr("程序和快捷方式"), u"*.exe;*.lnk;*.bat;*.cmd;*.com"_s}});
    if (!path.isEmpty())
        addAppProgram(path);
}

bool FavoritesSettings::addAppProgram(const QString& path)
{
    if (!m_store || path.isEmpty())
        return false;
    const QString native = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (!isListedProgram(native)) {
        setMessage(tr("请选择 .exe、.lnk、.bat、.cmd 或 .com 程序文件"));
        return false;
    }
    const AppInfo app = programApp(native);
    const QString name = app.name.isEmpty() ? QFileInfo(native).completeBaseName() : app.name;
    Favorite f {Favorite::Kind::App, native, name, {}};
    f.group = activeAddGroup();
    if (!m_store->add(f)) {
        setMessage(tr("它已经在收藏夹里了"));
        return false;
    }
    setMessage(tr("已把“%1”加入收藏夹").arg(f.name));
    return true;
}

QVariantList FavoritesSettings::systemLocations() const
{
    QVariantList choices;
    for (const auto& location : kSystemLocations) {
        choices.append(QVariantMap {{u"key"_s, location.key.toString()}, {u"name"_s, tr(location.label)},
            {u"glyph"_s, location.glyph.toString()}, {u"added"_s, m_store && m_store->contains(placePath(location.key.toString()))}});
    }
    return choices;
}

void FavoritesSettings::addSystemLocation(const QString& key)
{
    const auto location = std::ranges::find(kSystemLocations, QStringView(key), &SystemLocation::key);
    if (!m_store || location == std::end(kSystemLocations))
        return;
    Favorite f {Favorite::Kind::Place, placePath(key), tr(location->label), {}};
    f.group = activeAddGroup();
    const bool added = m_store->add(f);
    setMessage(added ? tr("已添加 %n 项", "", 1) : tr("它已经在收藏夹里了"));
}

void FavoritesSettings::addPaths(const QVariantList& urls)
{
    QStringList paths;
    for (const QVariant& v : urls) {
        const QString text = v.typeId() == QMetaType::QUrl ? v.toUrl().toLocalFile() : v.toString();
        const QString path = text.startsWith(u"file:", Qt::CaseInsensitive) ? QUrl(text).toLocalFile() : text;
        if (!path.isEmpty() && QFileInfo::exists(path))
            paths.append(path);
    }
    if (paths.isEmpty())
        setMessage(tr("只能收藏文件和文件夹"));
    addPicked(paths);
}

void FavoritesSettings::repick(int index)
{
    if (!m_store || index < 0 || index >= m_store->items().size())
        return;
    Favorite f = m_store->items()[index];
    if (!f.isFileOrFolder() && !f.isPortableApp())
        return;
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    const QString path = f.kind == Favorite::Kind::Folder
        ? shell::pickFolder(owner, tr("“%1”现在在哪里？").arg(f.name))
        : f.isPortableApp()
        ? shell::pickFile(owner, tr("“%1”现在在哪里？").arg(f.name),
            {{tr("程序和快捷方式"), u"*.exe;*.lnk;*.bat;*.cmd;*.com"_s}})
        : shell::pickFile(owner, tr("“%1”现在在哪里？").arg(f.name), {{tr("所有文件"), u"*.*"_s}});
    if (path.isEmpty())
        return;
    const bool ownNamed = f.name == ownName(f); // not renamed: the new one's name then
    const QString native = QDir::toNativeSeparators(path);
    if (f.isPortableApp() && !isListedProgram(native)) {
        setMessage(tr("请选择 .exe、.lnk、.bat、.cmd 或 .com 程序文件"));
        return;
    }
    f.path = native;
    if (f.path.size() > 3 && f.path.endsWith(u'\\'))
        f.path.chop(1);
    if (ownNamed)
        f.name = f.isPortableApp() ? programApp(f.path).name : lastName(f.path);
    if (!m_store->update(index, f))
        setMessage(tr("“%1”已经在收藏夹里了").arg(f.isPortableApp() ? programApp(f.path).name : lastName(f.path)));
}

void FavoritesSettings::open(int index)
{
    if (!m_store || index < 0 || index >= m_store->items().size())
        return;
    const Favorite& f = m_store->items()[index];
    // A shortcut is pressed where one works, a plugin's 截图翻译 done over
    // what one works on: from the search box (their rows have no 打开).
    if (f.pressesKeys() || f.kind == Favorite::Kind::Plugin)
        return;
    switch (f.kind) {
    case Favorite::Kind::Command:
        if (f.opensAddress()) { // in the browser chosen for web pages, as from the search box
            const QString browser = m_editor->m_settings.webBrowser;
            if (browser.isEmpty())
                shell::openUrl(f.command);
            else
                shell::openUrlWith(browser, f.command);
            break;
        }
        shell::runCustom(f.command, f.workingDirectory, {}, {}, {f.silent, f.runAsAdmin});
        break;
    case Favorite::Kind::App:
        shell::launchApp(f.path);
        break;
    case Favorite::Kind::Place:
        if (m_places) {
            if (const auto places = m_places->places(); places) {
                if (const PlaceInfo* place = findPlace(*places, f.path)) {
                    // Win顺's own (GitHub #389, #390, #601): this window, a plugin's card in it,
                    // a page or an option of it.
                    if (place->command.startsWith(kPluginSettingsCommand))
                        m_editor->showPluginPage(place->command.mid(kPluginSettingsCommand.size()));
                    else if (place->command.startsWith(kSettingsPlaceCommand))
                        emit m_editor->settingsPlaceRequested(place->command);
                    else if (place->command != kSettingsCommand)
                        shell::run(place->command);
                }
            }
        }
        break;
    default:
        shell::open(f.path);
        break;
    }
}

int FavoritesSettings::indexOf(const QString& path) const
{
    return m_store ? static_cast<int>(m_store->indexOf(path)) : -1;
}

void FavoritesSettings::importFile()
{
    if (!m_store)
        return;
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    const QString path = shell::pickFile(owner, tr("导入收藏夹"), {{tr("收藏夹（JSON）"), u"*.json"_s}, {tr("所有文件"), u"*.*"_s}});
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFile) {
        setMessage(tr("读不了这个文件"));
        return;
    }
    bool newer = false;
    const std::optional<FavoritesFile> read = readFavoritesFile(file.readAll(), &newer);
    if (!read) {
        setMessage(newer ? tr("这个文件是更新版本的 Win顺 导出的，请先更新 Win顺") : tr("这不是 Win顺 导出的收藏夹文件"));
        return;
    }
    // A keyword the web shortcuts have stays theirs.
    FavoriteList favorites = read->favorites;
    int keywordsTaken = 0;
    for (Favorite& f : favorites) {
        for (const WebShortcut& web : m_editor->m_settings.webShortcutsInUse()) {
            if (!f.keyword.isEmpty() && web.keyword.compare(f.keyword, Qt::CaseInsensitive) == 0) {
                f.keyword.clear();
                ++keywordsTaken;
            }
        }
    }
    const Favorites::Merged merged = m_store->merge(favorites, read->groups);
    QStringList parts;
    parts.append(tr("新增 %n 项", "", merged.added));
    if (const int there = static_cast<int>(favorites.size()) - merged.added; there > 0)
        parts.append(tr("%n 项本来就有", "", there));
    if (merged.completed > 0)
        parts.append(tr("其中 %n 项补上了名称、关键词、分组或图标", "", merged.completed));
    if (read->skipped > 0)
        parts.append(tr("%n 项用不了，跳过了", "", read->skipped));
    if (keywordsTaken > 0)
        parts.append(tr("%n 个关键词已经给了网页搜索，没有带上", "", keywordsTaken));
    if (read->badIcons > 0)
        parts.append(tr("%n 个图标读不了，已恢复自动提取", "", read->badIcons));
    setMessage(tr("已导入：") + parts.join(tr("，")));
}

void FavoritesSettings::exportFile()
{
    if (!m_store || m_store->items().isEmpty()) {
        setMessage(tr("还没有收藏可以导出"));
        return;
    }
    const HWND owner = m_editor->m_window ? reinterpret_cast<HWND>(m_editor->m_window->winId()) : nullptr;
    const QString path = shell::pickSaveFile(owner, tr("导出收藏夹"), tr("Win顺 收藏夹.json"), tr("收藏夹（JSON）"), u"json"_s);
    if (path.isEmpty())
        return;
    const QByteArray json = writeFavoritesFile(m_store->items(), {}, m_store->groups());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.commit()) {
        setMessage(tr("写不了这个文件：%1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    setMessage(tr("已导出 %n 项到 %1", "", static_cast<int>(m_store->items().size())).arg(QDir::toNativeSeparators(path)));
}

} // namespace ws

#include "moc_FavoritesSettings.cpp"
