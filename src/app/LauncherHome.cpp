// Launcher with nothing typed: the applications, the programs running, the favorites.
#include "Launcher.h"
#include "LauncherParts.h"
#include "AppCatalog.h"
#include "CommandLaunch.h"
#include "platform/SiteIcons.h"
#include "FileIconProvider.h"
#include "History.h"
#include "Host.h"
#include "KeyChord.h"
#include "Merge.h"
#include "PathText.h"
#include "Query.h"
#include "SearchEngine.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "TrayPrograms.h"
#include "Unc.h"
#include "WebDav.h"
#include "platform/FileManagers.h"
#include "platform/IniStore.h"
#include "platform/Shell.h"
#include "platform/WindowSearch.h"

#include <QCollator>
#include <QDateTime>
#include <QGuiApplication>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QStyleHints>

#include <windows.h>

#include <algorithm>
#include <array>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

void Launcher::setFavorites(Favorites* favorites)
{
    if (m_favorites)
        disconnect(m_favorites, nullptr, this, nullptr);
    m_favorites = favorites;
    if (favorites) {
        connect(favorites, &Favorites::changed, this, [this] {
            normalizeFavoriteGroup();
            normalizeAppFavoriteGroup();
            emit favoritesChanged();
            emit favoriteGroupsChanged();
            emit folderChipsChanged();
            if (m_homeApps == FavoriteHome)
                refreshFrequentApps(false); // the row of apps is the favorite ones
            if (!m_keyword && m_scope != Content) {
                if (m_window && m_window->isVisible())
                    searchFor("the favorites changed"); // the rows refreshed in place: 收藏 comes or goes
                else
                    m_shownStale = true;
            }
        });
    }
    normalizeFavoriteGroup();
    normalizeAppFavoriteGroup();
    emit favoritesChanged();
    emit favoriteGroupsChanged();
}

bool Launcher::hasFavorites() const
{
    return m_favorites && !m_favorites->items().isEmpty();
}

void Launcher::normalizeFavoriteGroup()
{
    QString next = m_favoriteGroup;
    if (!m_favorites || m_favorites->groups().isEmpty()) {
        next.clear();
    } else if (next == kUngroupedFavoriteFilter) {
        const bool anyUngrouped = std::ranges::any_of(m_favorites->items(), [](const Favorite& f) { return f.group.isEmpty(); });
        if (!anyUngrouped)
            next.clear();
    } else if (!next.isEmpty() && m_favorites->indexOfGroup(next) < 0) {
        next.clear();
    }
    if (next == m_favoriteGroup)
        return;
    m_favoriteGroup = next;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Search/FavoriteGroup"_s, m_favoriteGroup);
    emit favoriteGroupChanged();
}

void Launcher::normalizeAppFavoriteGroup()
{
    QString next = m_appFavoriteGroup;
    if (!m_favorites || m_favorites->groups().isEmpty()) {
        next.clear();
    } else if (next == kUngroupedFavoriteFilter) {
        const bool anyUngrouped = std::ranges::any_of(m_favorites->items(), [](const Favorite& f) {
            return f.kind == Favorite::Kind::App && f.group.isEmpty();
        });
        if (!anyUngrouped)
            next.clear();
    } else if (!next.isEmpty() && m_favorites->indexOfGroup(next) < 0) {
        next.clear();
    }
    if (next == m_appFavoriteGroup)
        return;
    m_appFavoriteGroup = next;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Search/AppFavoriteGroup"_s, m_appFavoriteGroup);
    emit appFavoriteGroupChanged();
}

QVariantList Launcher::appFavoriteGroups() const
{
    QVariantList out;
    if (!m_favorites || m_favorites->groups().isEmpty())
        return out;
    const auto& items = m_favorites->items();
    const auto& groups = m_favorites->groups();
    int total = 0;
    int ungrouped = 0;
    QHash<QString, int> counts;
    for (const Favorite& f : items) {
        if (f.kind != Favorite::Kind::App)
            continue;
        ++total;
        if (f.group.isEmpty())
            ++ungrouped;
        else
            ++counts[f.group];
    }
    out.reserve(groups.size() + 2);
    out.append(QVariantMap {{u"id"_s, QString()}, {u"name"_s, tr("全部")}, {u"count"_s, total}});
    for (const FavoriteGroup& g : groups)
        out.append(QVariantMap {{u"id"_s, g.id}, {u"name"_s, g.name}, {u"count"_s, counts.value(g.id, 0)}});
    if (ungrouped > 0)
        out.append(QVariantMap {{u"id"_s, kUngroupedFavoriteFilter.toString()}, {u"name"_s, tr("未分组")}, {u"count"_s, ungrouped}});
    return out;
}

void Launcher::setAppFavoriteGroup(const QString& groupId)
{
    QString next;
    if (m_favorites && !m_favorites->groups().isEmpty()) {
        if (groupId == kUngroupedFavoriteFilter)
            next = kUngroupedFavoriteFilter.toString();
        else if (!groupId.isEmpty() && m_favorites->indexOfGroup(groupId) >= 0)
            next = groupId;
    }
    if (next == m_appFavoriteGroup)
        return;
    m_appFavoriteGroup = next;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Search/AppFavoriteGroup"_s, m_appFavoriteGroup);
    emit appFavoriteGroupChanged();
    if (m_scope == Apps && m_appsView == FavoriteApps) {
        if (m_window && m_window->isVisible())
            showApps();
        else
            m_shownStale = true;
    }
}

QString Launcher::activeEmptyAddGroup() const
{
    if (!m_favorites || !searchText().isEmpty() || m_favoriteGroup.isEmpty() || m_favoriteGroup == kUngroupedFavoriteFilter)
        return {};
    return m_favorites->indexOfGroup(m_favoriteGroup) >= 0 ? m_favoriteGroup : QString();
}

QVariantList Launcher::favoriteGroups() const
{
    QVariantList out;
    if (!m_favorites || m_favorites->groups().isEmpty())
        return out;
    const ws::Scope scope = m_scope == Apps ? ws::Scope::All : static_cast<ws::Scope>(m_scope);
    const auto& items = m_favorites->items();
    const auto& groups = m_favorites->groups();
    int total = 0;
    int ungrouped = 0;
    QHash<QString, int> counts;
    for (const Favorite& f : items) {
        if (!scopeShows(scope, f.kind))
            continue;
        ++total;
        if (f.group.isEmpty())
            ++ungrouped;
        else
            ++counts[f.group];
    }
    out.reserve(groups.size() + 2);
    out.append(QVariantMap {{u"id"_s, QString()}, {u"name"_s, tr("全部")}, {u"count"_s, total}});
    for (const FavoriteGroup& g : groups)
        out.append(QVariantMap {{u"id"_s, g.id}, {u"name"_s, g.name}, {u"count"_s, counts.value(g.id, 0)}});
    if (ungrouped > 0)
        out.append(QVariantMap {{u"id"_s, kUngroupedFavoriteFilter.toString()}, {u"name"_s, tr("未分组")}, {u"count"_s, ungrouped}});
    return out;
}

void Launcher::setFavoriteGroup(const QString& groupId)
{
    QString next;
    if (m_favorites && !m_favorites->groups().isEmpty()) {
        if (groupId == kUngroupedFavoriteFilter)
            next = kUngroupedFavoriteFilter.toString();
        else if (!groupId.isEmpty() && m_favorites->indexOfGroup(groupId) >= 0)
            next = groupId;
    }
    if (next == m_favoriteGroup)
        return;
    m_favoriteGroup = next;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Search/FavoriteGroup"_s, m_favoriteGroup);
    emit favoriteGroupChanged();
    if (searchText().isEmpty() && !m_keyword && m_scope != Content && m_scope != Apps) {
        if (m_window && m_window->isVisible())
            search();
        else
            m_shownStale = true;
    }
}

bool Launcher::assignFavoriteGroup(const QString& path, const QString& groupId)
{
    if (!m_favorites || path.isEmpty() || groupId.isEmpty())
        return false;
    const QString targetId = groupId == kUngroupedFavoriteFilter ? QString() : groupId;
    if (!targetId.isEmpty() && m_favorites->indexOfGroup(targetId) < 0)
        return false;
    if (!m_favorites->setItemGroup(path, targetId))
        return false;
    const QString label = targetId.isEmpty() ? tr("未分组") : m_favorites->groupName(targetId);
    flash(tr("已移至“%1”").arg(label));
    return true;
}

void Launcher::cycleFavoriteGroup(int delta)
{
    const QVariantList groups = favoriteGroups();
    if (groups.size() < 2 || delta == 0)
        return;
    int current = 0;
    for (int i = 0; i < groups.size(); ++i) {
        if (groups[i].toMap().value(u"id"_s).toString() == m_favoriteGroup) {
            current = i;
            break;
        }
    }
    const int n = static_cast<int>(groups.size());
    const int next = ((current + delta) % n + n) % n;
    setFavoriteGroup(groups[next].toMap().value(u"id"_s).toString());
}

QVariantList Launcher::favoriteMenuItems() const
{
    QVariantList items;
    if (!hasFavorites())
        return items;
    const auto apps = m_apps->apps();
    const auto places = m_places->places();
    const auto& favorites = m_favorites->items();
    const auto& groups = m_favorites->groups();
    const auto appendItem = [&](const Favorite& favorite) {
        const SearchResult row = favoriteResult(favorite, apps.get(), places.get(), {}, &groups);
        const QString glyph = row.isDir ? u"ph:folder"_s : favorite.isFileOrFolder() ? u"ph:file"_s : u"ph:star"_s;
        items.append(QVariantMap {{u"text"_s, row.name}, {u"icon"_s, ResultModel::iconFor(row)}, {u"glyph"_s, glyph},
            {u"path"_s, favorite.path}, {u"action"_s, static_cast<int>(items.size())}});
    };
    if (groups.isEmpty()) {
        items.reserve(favorites.size());
        for (const Favorite& favorite : favorites)
            appendItem(favorite);
        return items;
    }
    for (const Favorite& favorite : favorites) {
        if (favorite.group.isEmpty())
            appendItem(favorite);
    }
    for (const FavoriteGroup& group : groups) {
        bool headerAdded = false;
        for (const Favorite& favorite : favorites) {
            if (favorite.group != group.id)
                continue;
            if (!headerAdded) {
                if (!items.isEmpty())
                    items.append(QVariantMap {{u"separator"_s, true}});
                items.append(QVariantMap {{u"text"_s, group.name}, {u"heading"_s, true}, {u"enabled"_s, false}});
                headerAdded = true;
            }
            appendItem(favorite);
        }
    }
    return items;
}

void Launcher::openMenuFavorite(const QString& path)
{
    const qsizetype at = m_favorites ? m_favorites->indexOf(path) : -1;
    if (at < 0)
        return;
    const Favorite& favorite = m_favorites->items()[at];
    const auto apps = m_apps->apps();
    const auto places = m_places->places();
    SearchResults rows {favoriteResult(favorite, apps.get(), places.get())};
    const SearchResult& row = rows.first();
    if (row.missing && ((favorite.kind == Favorite::Kind::App && (!apps || apps->empty()))
        || (favorite.kind == Favorite::Kind::Place && (!places || !windowsPlacesRead(*places))))) {
        flash(tr("这一项暂不可用，请稍后重试"));
        return;
    }
    fillPluginFavorites(rows);
    // The search results own the second confirmation for these commands.
    if (ws::powerCommandNeedsConfirm(row.target)) {
        flash(tr("请在搜索框中搜索“%1”并二次确认执行").arg(row.name));
        return;
    }
    if (row.isPlugin() && row.plugin && !row.plugin->setQuery.isEmpty())
        setScope(All);
    perform(row, Open, false, OpenSource::FavoritesMenu);
}

void Launcher::openFavoriteAway(const QString& path)
{
    const QString before = m_flash;
    openMenuFavorite(path);
    if (!m_flash.isEmpty() && m_flash != before && !(m_window && m_window->isVisible()))
        emit unseenNotice(tr("收藏夹"), m_flash);
}

void Launcher::browseNewest(const QString& folder)
{
    m_newestIn = navigation::browseQuery(folder);
    if (m_scope != All)
        setScope(All);
    setQuery(m_newestIn); // follows the order, when the words change
    followFilterSort(); // and when they were these already
}

bool Launcher::showsStartList() const
{
    return m_scope != Content && m_scope != Apps && searchText().isEmpty() && !m_panel && !m_filePrefix
        && typedQuick().filters.isEmpty() // a quick filter named alone lists its own (GitHub #392)
        && !(m_scope == Files && m_fileType >= 0); // and a kind of file chosen, its files
}

void Launcher::switchOrder()
{
    // The panel: as ranked, newest first, oldest first, round (its columns' orders).
    if (m_panel) {
        if (m_panelSort.key == SortKey::Modified && m_panelSort.descending)
            sortBy(static_cast<int>(SortKey::Modified)); // the other way round
        else if (m_panelSort.key == SortKey::Modified)
            sortBy(static_cast<int>(SortKey::Rank));
        else
            sortBy(static_cast<int>(SortKey::Modified));
        return;
    }
    // The footer's switch shows what it is now; the status keeps its figures.
    if (showsStartList()) {
        if (m_startList != NoStartList) // set so in the settings: kept so
            setStartList(m_startList == RecentlyOpened ? RecentlyModified : RecentlyOpened);
    }
    else if (!m_keyword) // a command's list is in the plugin's order
        // Ctrl+S goes round the first three; the other sorts (#44) are chosen
        // from the menu, and from one of them it goes back to the best match.
        setSort(sort() <= OldestFirst ? static_cast<Sort>((sort() + 1) % 3) : BestMatch);
}

void Launcher::refreshFrequentApps(bool refreshWindows)
{
    constexpr std::size_t kHomeApps = 6; // a row over the taskbar
    std::vector<FrequentApp> picked;
    const std::shared_ptr<const AppList> apps = m_apps->apps();
    std::vector<std::size_t> indexes;
    if (apps && m_homeApps == FrequentHome && m_recordHistory) {
        if (refreshWindows)
            refreshWindowsUsesAsync();
        indexes = ws::frequentApps(*apps, *m_history, m_windowsUses, QDateTime::currentMSecsSinceEpoch(), kHomeApps, m_homeHidden);
    } else if (apps && m_homeApps == FavoriteHome) { // the user's own choice: kept whether history is or not
        indexes = favoriteApps(*apps);
        if (indexes.size() > kHomeApps)
            indexes.resize(kHomeApps);
    }
    if (!indexes.empty()) {
        const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        for (const std::size_t i : indexes) {
            const AppInfo& app = (*apps)[i];
            const bool packaged = app.kind == AppKind::Store || app.kind == AppKind::System || app.kind == AppKind::Package;
            picked.push_back({app.name, app.launchPath(),
                app.portable ? FileIconProvider::iconUrl(app.target, false) : FileIconProvider::appIconUrl(app.id, packaged, dark)});
        }
    }
    if (picked == m_frequent)
        return;
    m_frequent = std::move(picked);
    emit frequentAppsChanged();
}

// The favorites that are apps, in the favorites' own order: each keeps its place.
std::vector<std::size_t> Launcher::favoriteApps(const AppList& apps, QStringView groupFilter) const
{
    std::vector<std::size_t> favorites;
    if (!m_favorites)
        return favorites;
    QHash<QString, std::size_t> byPath;
    byPath.reserve(static_cast<qsizetype>(apps.size()));
    for (std::size_t i = 0; i < apps.size(); ++i)
        byPath.insert(pathtext::pathKey(apps[i].launchPath()), i);
    for (const Favorite& f : m_favorites->items()) {
        if (f.kind != Favorite::Kind::App)
            continue;
        if (!groupFilter.isEmpty() && !favoriteMatchesGroupFilter(f, groupFilter))
            continue;
        if (const auto it = byPath.constFind(pathtext::pathKey(f.path)); it != byPath.cend())
            favorites.push_back(*it);
    }
    return favorites;
}

void Launcher::setHomeApps(HomeApps apps)
{
    if (apps != FrequentHome && apps != FavoriteHome && apps != NoHome)
        return;
    if (m_homeApps == apps)
        return;
    m_homeApps = apps;
    emit homeAppsChanged();
    refreshFrequentApps();
}

void Launcher::setHomeAppsHidden(const QStringList& paths)
{
    if (m_homeHidden == paths)
        return;
    m_homeHidden = paths;
    emit homeAppsHiddenChanged();
    refreshFrequentApps(false);
    if (m_scope == Apps && m_appsView == FrequentApps && m_window && m_window->isVisible())
        showApps(); // 常用 leaves them out too
}

QVariantList Launcher::homeMenuItems(int index) const
{
    const auto entry = [](HomeAction action, const QString& text, const QString& glyph, const QString& shortcut = {}) {
        return QVariantMap {{u"action"_s, static_cast<int>(action)}, {u"text"_s, text}, {u"glyph"_s, glyph}, {u"shortcut"_s, shortcut}};
    };
    const auto choice = [this](HomeAction action, const QString& text, HomeApps apps) {
        return QVariantMap {{u"action"_s, static_cast<int>(action)}, {u"text"_s, text}, {u"checked"_s, m_homeApps == apps}};
    };
    const QVariantMap separator {{u"separator"_s, true}};
    QVariantList items;
    if (index >= 0 && index < static_cast<int>(m_frequent.size())) {
        items.append(entry(HomeOpen, tr("打开"), u""_s, u"Enter"_s)); // OpenInNewWindow
        if (m_homeApps == FavoriteHome)
            items.append(entry(HomeUnfavorite, tr("从收藏夹移除"), u""_s)); // Unfavorite
        else
            items.append(entry(HomeHide, tr("不在常用应用里显示"), u"ph:eye-slash"_s));
        if (const std::optional<Favorite> kept = hotkeyFavorite(homeFavorite(index)))
            items.append(entry(HomeHotkey, tr("设置全局快捷键…"), u"\uE765"_s, kept->hotkey)); // KeyboardClassic
        items.append(separator);
    }
    items.append(choice(HomeShowFrequent, tr("显示打开最多的应用"), FrequentHome));
    items.append(choice(HomeShowFavorites, tr("显示收藏的应用"), FavoriteHome));
    items.append(choice(HomeShowNone, tr("不显示这一行"), NoHome));
    items.append(separator);
    items.append(entry(HomeSettings, tr("设置…"), u""_s)); // Settings
    return items;
}

void Launcher::triggerHomeMenu(int index, int action)
{
    const bool onApp = index >= 0 && index < static_cast<int>(m_frequent.size());
    switch (static_cast<HomeAction>(action)) {
    case HomeOpen:
        openFrequentApp(index);
        break;
    case HomeHide:
        if (onApp) {
            const FrequentApp app = m_frequent[static_cast<std::size_t>(index)]; // a copy: the row is made again
            QStringList hidden = m_homeHidden;
            hidden.append(app.path);
            setHomeAppsHidden(hidden);
            flash(tr("常用应用里不再显示“%1”，可在设置里恢复").arg(app.name));
        }
        break;
    case HomeUnfavorite:
        if (onApp && m_favorites && m_favorites->remove(m_frequent[static_cast<std::size_t>(index)].path))
            flash(tr("已从收藏夹移除"));
        break;
    case HomeShowFrequent:
        setHomeApps(FrequentHome);
        break;
    case HomeShowFavorites:
        setHomeApps(FavoriteHome);
        break;
    case HomeShowNone:
        setHomeApps(NoHome);
        flash(tr("已不显示常用应用，可在 设置 › 结果列表 里重新打开"));
        break;
    case HomeSettings:
        emit homeAppsSettingsRequested();
        break;
    case HomeHotkey: // Main.qml's box (beginHomeHotkey)
        break;
    }
}

void Launcher::refreshWindowsUsesAsync()
{
    if (m_windowsUsesLoading.load(std::memory_order_acquire))
        return;
    if (m_windowsUsesAge.isValid() && !m_windowsUsesAge.hasExpired(60'000))
        return;
    m_windowsUsesLoading.store(true, std::memory_order_release);
    QPointer<Launcher> self(this);
    m_windowsUsesWorker = std::jthread([self](std::stop_token stop) {
        std::vector<AppUse> uses = windowsAppUses(); // some 500+ registry values: keep off the GUI thread
        if (stop.stop_requested() || !self)
            return;
        QMetaObject::invokeMethod(self, [self, uses = std::move(uses)]() mutable {
            if (!self)
                return;
            self->m_windowsUsesLoading.store(false, std::memory_order_release);
            self->m_windowsUses = std::move(uses);
            self->m_windowsUsesAge.start();
            self->refreshFrequentApps(false);
            if (self->m_scope == Apps && self->m_window && self->m_window->isVisible())
                self->showApps();
        }, Qt::QueuedConnection);
    });
}

void Launcher::setAppsTab(bool wanted)
{
    if (m_appsTabWanted == wanted)
        return;
    m_appsTabWanted = wanted;
    m_appsLeft = false;
    appsTabMoved();
}

// The tab came or went (the setting, the panel, a file dialog's bar): 程序
// cannot stay without it, and is come back to when it went only for a while.
void Launcher::appsTabMoved()
{
    if (m_scope == Apps && !appsTab()) {
        m_appsLeft = m_appsTabWanted;
        m_scope = All;
        m_results.setSelection({});
        m_held.reset();
        refreshKeyHints();
        emit scopeChanged();
        if (m_window && m_window->isVisible())
            search();
        return;
    }
    if (m_scope == All && m_appsLeft && appsTab()) {
        m_appsLeft = false;
        m_scope = Apps;
        m_results.setSelection({});
        m_held.reset();
        refreshKeyHints();
        emit scopeChanged();
        if (m_window && m_window->isVisible())
            search();
        return;
    }
    emit scopeChanged(); // appsTab
}

void Launcher::setAppsView(AppsView view)
{
    if (view != FrequentApps && view != FavoriteApps && view != AllApps && view != RunningApps)
        return;
    if (m_appsView == view)
        return;
    m_appsView = view;
    if (!m_stateFile.isEmpty()) {
        ini::Store::of(m_stateFile)
            .setValue(u"Search/AppsView"_s,
                view == FavoriteApps ? u"favorites"_s
                : view == AllApps   ? u"all"_s
                : view == RunningApps ? u"running"_s
                                    : u"frequent"_s);
    }
    emit appsViewChanged();
    if (m_scope == Apps) {
        m_results.setSelection({});
        m_held.reset();
        search();
    }
}

void Launcher::setRowsAreApps(bool apps)
{
    if (m_rowsAreApps == apps)
        return;
    m_rowsAreApps = apps;
    emit rowsAreAppsChanged();
}

// Rows changed outside showRows: of 应用's, one with a new name or one
// uninstalled, and their tiles do too; else another scope's coming in.
void Launcher::followRows()
{
    if (m_replacingRows)
        return;
    if (m_scope == Apps && m_rowsAreApps)
        m_appTiles.assign(m_results.items(), {});
    else if (m_scope != Apps)
        setRowsAreApps(false);
}

void Launcher::cycleAppsView(int delta)
{
    static constexpr AppsView kOrder[] {RunningApps, FrequentApps, FavoriteApps, AllApps}; // as the strip shows them
    const int at = static_cast<int>(std::find(std::begin(kOrder), std::end(kOrder), m_appsView) - std::begin(kOrder));
    const int size = static_cast<int>(std::size(kOrder));
    setAppsView(kOrder[((at + delta) % size + size) % size]);
}

void Launcher::editUserApps()
{
    emit userAppsSettingsRequested();
}

namespace {

// What tells one list of windows from another: which they are, and their titles.
QStringList windowKeys(const SearchResults& windows)
{
    QStringList keys;
    keys.reserve(windows.size());
    for (const SearchResult& w : windows)
        keys.append(w.path + u'\n' + w.name);
    return keys;
}

std::vector<std::size_t> appsOf(const std::vector<tray::TrayApp>& inTray)
{
    std::vector<std::size_t> apps;
    apps.reserve(inTray.size());
    for (const tray::TrayApp& t : inTray)
        apps.push_back(t.app);
    return apps;
}

QStringList trayKeys(const std::shared_ptr<const AppList>& apps, const std::vector<std::size_t>& inTray)
{
    QStringList keys;
    keys.reserve(static_cast<qsizetype>(inTray.size()));
    for (const std::size_t i : inTray)
        keys.append(u"tray:"_s + (*apps)[i].id);
    return keys;
}

} // namespace

void Launcher::setTrayPrograms(TrayPrograms programs)
{
    m_trayPrograms = std::move(programs);
    m_trayFor.reset(); // what was asked of the other is not this one's
    m_trayApps.clear();
    m_trayAge.invalidate();
}

// The apps 运行 lists after the windows: kept in the notification area, running,
// with none of their own (ws::tray::running, or a probe's own). What is shown
// is the last answer, for five seconds; none is shown before the first.
std::vector<tray::TrayApp> Launcher::trayAppsNow(const std::shared_ptr<const AppList>& apps) const
{
    if (!apps || m_trayFor != apps || !m_trayAge.isValid() || m_trayAge.hasExpired(5000))
        return {};
    return m_trayApps;
}

QSet<QString> Launcher::trayHiddenWindowPaths(const std::shared_ptr<const AppList>& apps) const
{
    QSet<QString> paths;
    if (!m_searchApps || !m_searchWindows || !m_trayFor || !m_trayAge.isValid() || m_trayAge.hasExpired(5000))
        return paths;
    // Use m_trayFor's launch paths even if m_apps->refresh() just swapped in a
    // new AppList pointer while a fresh tray scan is in flight (avoids flicker).
    Q_UNUSED(apps);
    for (const tray::TrayApp& t : m_trayApps) {
        if (t.hasHiddenMainWindow && t.app < m_trayFor->size())
            paths.insert((*m_trayFor)[t.app].launchPath());
    }
    return paths;
}

void Launcher::refreshTrayApps()
{
    if (!m_searchApps || !m_searchWindows || !m_apps)
        return;
    const std::shared_ptr<const AppList> appList = m_apps->apps();
    if (!appList || appList->empty())
        return;
    scanTrayAsync(appList, windowsearch::snapshot(windowsearch::Own::Included));
}

void Launcher::applyTrayMarks()
{
    if (m_scope == Apps)
        return;
    const QSet<QString> paths = m_apps ? trayHiddenWindowPaths(m_apps->apps()) : QSet<QString>();
    const bool changed = m_results.setInTray(paths);
    m_tiles.setInTray(paths);
    if (changed)
        refreshKeyHints();
}

// An app that is in the tray with no window of its own (运行 lists it, and 全部
// marks it when it holds a hidden main window, GitHub #859): its main window is
// hidden, not gone, and the tray icon shows it. So does Enter, when one is
// there to show; starting the app again would not do what the icon does
// (WeChat then opens its login window, a second process, instead of the chat).
bool Launcher::showTrayWindow(const SearchResult& app) const
{
    if (!m_trayFor)
        return false;
    for (const tray::TrayApp& inTray : m_trayApps) {
        if (inTray.app < m_trayFor->size() && (*m_trayFor)[inTray.app].launchPath() == app.path)
            return tray::showHiddenWindow(inTray.programs, app.name);
    }
    return false;
}

void Launcher::scanTrayAsync(const std::shared_ptr<const AppList>& apps, const SearchResults& windows)
{
    if (!apps || m_trayScanning.load(std::memory_order_acquire))
        return;
    if (m_trayFor == apps && m_trayAge.isValid() && !m_trayAge.hasExpired(1000))
        return; // once a second at most, whatever asks
    m_trayScanning.store(true, std::memory_order_release);
    QPointer<Launcher> self(this);
    m_trayWorker = std::jthread([self, apps, windows, ask = m_trayPrograms](std::stop_token stop) {
        std::vector<tray::TrayApp> found = ask ? ask(*apps, windows) : tray::running(*apps, windows);
        if (stop.stop_requested() || !self)
            return;
        QMetaObject::invokeMethod(self, [self, apps, found = std::move(found)]() mutable {
            if (!self)
                return;
            self->m_trayScanning.store(false, std::memory_order_release);
            const bool changed = self->trayAppsNow(apps) != found; // from what the grid was made of
            self->m_trayFor = apps;
            self->m_trayApps = std::move(found);
            self->m_trayAge.start();
            if (self->m_window && self->m_window->isVisible()) {
                if (changed && self->m_scope == Apps)
                    self->showApps();
                else if (self->m_scope != Apps)
                    self->applyTrayMarks();
            }
        }, Qt::QueuedConnection);
    });
}

// search() in 程序: the apps the strip chose, as rows; narrowed by what is
// typed, matched and ranked as 全部 does apps (names, pinyin, other names,
// abbreviations). Nothing else is asked: no file, no plugin, no site.
void Launcher::showApps()
{
    constexpr std::size_t kFrequentShown = 60; // some six rows of the grid
    m_engine->cancel();
    m_requestId = 0;
    m_pending = false;
    m_contentRunning = false;
    m_pluginPending.clear();
    m_pluginWait.stop();
    m_pluginSlow = false;
    m_pluginProgress.clear();
    ++m_pluginQueryId; // what an earlier search asked for is moot now
    if (m_plugins)
        m_plugins->cancelAll();
    if (m_merge)
        m_merge->begin(m_pluginQueryId, searchText(), {}, {}, false, false);
    if (m_keyword) {
        m_keyword.reset();
        emit pluginChanged();
    }
    m_suggestRows.clear();
    m_withContent = false;
    m_unconfirmed.clear();
    m_quiet = m_refresh;
    m_scanComplete = true;

    SearchResults rows;
    QStringList highlights;
    QStringList fuzzyHighlights;
    QList<int> counts {0, 0, 0, 0};
    const QString text = searchText();
    const SearchResults running = windowsearch::snapshot(windowsearch::Own::Included); // 运行: the windows open on this desktop
    const std::shared_ptr<const AppList> appList = m_apps->apps();
    scanTrayAsync(appList, running); // ... and the apps in the tray, with none: the last answer, a new one on its way
    std::vector<std::size_t> inTray = appsOf(trayAppsNow(appList));
    counts[RunningApps] = static_cast<int>(running.size() + inTray.size());
    if (m_appsView == RunningApps)
        rows = text.trimmed().isEmpty() ? running : windowsearch::matching(running, text, regexTerms(), appList.get());
    m_runningShown = windowKeys(running) + trayKeys(appList, inTray);
    if (const std::shared_ptr<const AppList>& apps = appList) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        std::vector<std::size_t> frequent;
        if (m_recordHistory) {
            refreshWindowsUsesAsync();
            frequent = ws::frequentApps(*apps, *m_history, m_windowsUses, now, kFrequentShown, m_homeHidden);
        }
        const std::vector<std::size_t> favorites = favoriteApps(*apps);
        const std::vector<std::size_t> shownFavorites = text.trimmed().isEmpty() && !m_appFavoriteGroup.isEmpty()
            ? favoriteApps(*apps, m_appFavoriteGroup)
            : favorites;
        std::vector<std::size_t> all; // uninstallers and manuals aside, by A–Z (pinyin initial for Chinese) then name
        all.reserve(apps->size());
        for (std::size_t i = 0; i < apps->size(); ++i) {
            if (!(*apps)[i].auxiliary)
                all.push_back(i);
        }
        QCollator byName;
        byName.setCaseSensitivity(Qt::CaseInsensitive);
        byName.setNumericMode(true);
        const auto byAppName = [&](std::size_t a, std::size_t b) { return byName.compare((*apps)[a].name, (*apps)[b].name) < 0; };
        const auto letterRank = [](QChar c) -> int {
            const ushort u = c.unicode();
            return (u >= u'A' && u <= u'Z') ? static_cast<int>(u - u'A') : 26;
        };
        std::vector<int> allBucket(apps->size(), 26);
        for (const std::size_t i : all)
            allBucket[i] = letterRank(ws::appIndexLetter((*apps)[i].name));
        std::stable_sort(all.begin(), all.end(), [&](std::size_t a, std::size_t b) {
            if (allBucket[a] != allBucket[b])
                return allBucket[a] < allBucket[b];
            return byName.compare((*apps)[a].name, (*apps)[b].name) < 0;
        });
        std::stable_sort(inTray.begin(), inTray.end(), byAppName);
        counts[FrequentApps] = static_cast<int>(frequent.size());
        counts[FavoriteApps] = static_cast<int>(favorites.size());
        counts[AllApps] = static_cast<int>(all.size());

        { // 运行's rows are the windows, made above, and then the apps in the tray, by name
            const std::vector<std::size_t>& chosen = m_appsView == FavoriteApps ? shownFavorites
                : m_appsView == AllApps                                         ? all
                : m_appsView == RunningApps                                     ? inTray
                                                                                : frequent;
            if (text.trimmed().isEmpty()) {
                rows.reserve(static_cast<qsizetype>(chosen.size()));
                for (const std::size_t i : chosen)
                    rows.push_back(ws::appResult((*apps)[i]));
            } else if (const ParsedQuery query = parseQuery(text, regexTerms()); !chosen.empty() && query.error.isEmpty()) {
                const FuzzyMode appFuzzy = regexTerms() ? FuzzyMode::Off : fuzzyModeFromName(m_fuzzyMode);
                const NameMatcher matcher(query, appFuzzy == FuzzyMode::On, NameMatcher::spellingFor(m_matchChineseVariants));
                const QSet<std::size_t> among(chosen.cbegin(), chosen.cend());
                const QStringList history = m_recordHistory ? m_history->ranked(text, now) : QStringList();
                const History::Affinities affinities
                    = m_recordHistory ? m_history->affinities(text, now) : History::Affinities();
                for (const AppHit& hit : searchApps(*apps, query, matcher, history, affinities, appFuzzy)) {
                    if (!among.contains(hit.index))
                        continue;
                    rows.push_back(ws::appResult((*apps)[hit.index], false, hit.otherName));
                    rows.back().exact = hit.exact;
                    rows.back().fuzzy = hit.fuzzy;
                }
                highlights = query.highlights;
                fuzzyHighlights = query.fuzzyHighlights;
            }
            if (m_appsView == RunningApps) { // what is no window there is an app in the tray
                for (SearchResult& r : rows)
                    r.inTray = !r.isWindow();
            }
            if (m_favorites) { // the tiles' stars
                for (SearchResult& r : rows) {
                    if (const qsizetype at = m_favorites->indexOf(r.path); at >= 0) {
                        r.favorite = true;
                        r.favoriteKeyword = m_favorites->items()[at].keyword;
                    }
                }
            }
        }
    }
    QVariantList letters;
    if (m_appsView == AllApps && text.trimmed().isEmpty() && rows.size() >= 12) {
        std::array<int, 27> first {};
        first.fill(-1);
        std::array<int, 27> bucketCount {};
        for (int i = 0; i < rows.size(); ++i) {
            const QChar ch = ws::appIndexLetter(rows[i].name);
            const int b = (ch >= u'A' && ch <= u'Z') ? (ch.unicode() - u'A') : 26;
            if (first[b] < 0)
                first[b] = i;
            ++bucketCount[b];
        }
        letters.reserve(27);
        for (int b = 0; b < 27; ++b) {
            const QString label = b < 26 ? QString(QChar(static_cast<char16_t>(u'A' + b))) : u"#"_s;
            letters.append(QVariantMap {{u"letter"_s, label}, {u"index"_s, first[b]}, {u"count"_s, bucketCount[b]}});
        }
    }
    if (letters != m_appLetters) {
        m_appLetters = std::move(letters);
        emit appLettersChanged();
    }
    if (counts != m_appCounts) {
        m_appCounts = counts;
        emit appCountsChanged();
    }
    m_totalMatches = rows.size();
    m_shownAppsView = m_appsView;
    showRows(std::move(rows), std::move(highlights), std::move(fuzzyHighlights));
    refreshStatus();
    // 运行 follows the windows while it is looked at: one opened or closed
    // meanwhile, or named anew, is in the grid within the tick.
    if (m_appsView == RunningApps && m_window && m_window->isVisible())
        m_runningTick.start();
    else
        m_runningTick.stop();
}

// The tick of 运行. The grid is made again only when the windows and the apps
// in the tray are not the ones shown: rows given again for nothing would take
// the selection back to the first tile under the arrow keys.
void Launcher::runningTicked()
{
    if (m_scope != Apps || m_appsView != RunningApps || !m_window || !m_window->isVisible()) {
        m_runningTick.stop();
        return;
    }
    const SearchResults windows = windowsearch::snapshot(windowsearch::Own::Included);
    const std::shared_ptr<const AppList> apps = m_apps->apps();
    scanTrayAsync(apps, windows); // its answer shows itself when it differs
    if (windowKeys(windows) + trayKeys(apps, appsOf(trayAppsNow(apps))) != m_runningShown)
        showApps();
}

QVariantList Launcher::frequentApps() const
{
    QVariantList list;
    for (const FrequentApp& app : m_frequent)
        list.append(QVariantMap {{u"name"_s, app.name}, {u"icon"_s, app.icon}});
    return list;
}

void Launcher::openFrequentApp(int index)
{
    if (index < 0 || index >= static_cast<int>(m_frequent.size()))
        return;
    const FrequentApp app = m_frequent[static_cast<std::size_t>(index)];
    remember(app.path);
    emit launchingExternal();
    shell::launchApp(app.path, false, reportFailure(app.name));
    emit dismissRequested();
}

} // namespace ws
