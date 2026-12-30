// Launcher's rows changed: history, names, folders left out, shortcuts, the context menus.
#include "Launcher.h"
#include "LauncherParts.h"
#include "UiLanguage.h"
#include "Phosphor.h"
#include "RenameCheck.h"
#include "Settings.h"
#include "AppCatalog.h"
#include "CommandLaunch.h"
#include "Crawler.h"
#include "Details.h"
#include "FavoritesSettings.h"
#include "WebFavorites.h"
#include "FileIndex.h"
#include "FilePreview.h"
#include "History.h"
#include "Host.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "PathText.h"
#include "PictureFile.h"
#include "ShareLister.h"
#include "ShareReach.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "ToastPolicy.h"
#include "Unc.h"
#include "WebDav.h"
#include "platform/FileManagers.h"
#include "platform/Power.h"
#include "platform/Shell.h"
#include "platform/ShellContextMenu.h"
#include "platform/ShortcutCapture.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScreen>
#include <QSet>
#include <QTimer>

#include <windows.h>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

void Launcher::setRecordHistory(bool on)
{
    if (m_recordHistory == on)
        return;
    m_recordHistory = on;
    m_queryRecorded = true;
    m_queryHistory.resetNavigation();
    emit queryHistoryChanged();
    emit historyChanged();
    refreshFrequentApps();
    if (m_window && m_window->isVisible())
        search(); // "最近" rows come or go
    else
        m_shownStale = true;
}

bool Launcher::canClearHistory() const
{
    return m_recordHistory && (!m_history->items().isEmpty() || !m_queryHistory.items().isEmpty());
}

void Launcher::clearHistory()
{
    m_history->clear();
    m_queryHistory.clear();
    m_queryRecorded = true;
    m_historyDirty = true;
    emit queryHistoryChanged();
    emit historyChanged();
    refreshFrequentApps();
    m_results.setSelection({});
    search(); // the list of recent ones empties, "最近" goes from the rest
    flash(tr("已清除搜索和最近使用记录"));
}

void Launcher::markHistoryDirty()
{
    m_historyDirty = true;
    emit historyChanged();
}

QString Launcher::openedKey() const
{
    const QString words = searchText();
    if (!words.isEmpty())
        return u"q:"_s + words;
    if (m_panel && (filtersActive() || m_panelListsAll))
        return u"p:"_s + panelKey();
    return {};
}

void Launcher::markOpened(const SearchResult& r)
{
    const QString key = openedKey();
    if (key.isEmpty() || r.isApp() || r.path.isEmpty())
        return;
    if (key != m_openedWords) {
        m_results.clearOpened();
        m_openedWords = key;
    }
    m_results.markOpened(r.path);
}

void Launcher::remember(const QString& path, const QString& query)
{
    rememberQuery();
    if (m_recordHistory) {
        m_history->record(path, query, QDateTime::currentMSecsSinceEpoch());
        m_historyDirty = true;
    }
    if (m_recordHistory && m_adminNote)
        m_history->setAdmin(path, *m_adminNote);
    m_adminNote.reset();
}

void Launcher::setRememberAdmin(bool on)
{
    if (m_rememberAdmin == on)
        return;
    m_rememberAdmin = on;
    if (m_window && m_window->isVisible())
        search(); // 管理员 comes or goes
    else
        m_shownStale = true;
}

void Launcher::setLiveRefresh(bool on)
{
    if (m_liveRefresh == on)
        return;
    m_liveRefresh = on;
    if (on) {
        m_filesSeen = fileStamp(); // changes from now on, not from whenever it was last looked at
    } else {
        m_liveNote.stop();
        m_livePaused = false; // nothing follows the files, so nothing is held back either
        m_pausedChanges = false;
        emit statusChanged();
    }
}

Launcher::FileStamp Launcher::fileStamp() const
{
    const std::shared_ptr<FileIndex> index = m_index->index();
    return {index.get(), index ? index->writeCount() : 0};
}

void Launcher::setPointerOnRows(bool on)
{
    if (m_pointerOnRows == on)
        return;
    m_pointerOnRows = on; // off: the next look searches, and the footer's note goes with it
}

void Launcher::setChangesWaiting(bool waiting)
{
    if (m_changesWaiting == waiting)
        return;
    m_changesWaiting = waiting;
    emit statusChanged();
}

// Only a list of files, with the window up: not the apps, the contents (their
// own index), a plugin's command or a line to run. With nothing typed, the
// recent items and the favorites are the user's own record, not the disk's;
// the newest files (最近修改) and what the panel lists are the disk's.
bool Launcher::listIsLive() const
{
    if (!m_liveRefresh || !m_window || !m_window->isVisible() || m_window->windowStates().testFlag(Qt::WindowMinimized))
        return false;
    return !(m_keyword || m_scope == Content || m_scope == Apps || (showsStartList() && m_startList != RecentlyModified)
             || runLine());
}

// The rows just changed by themselves (onNameResults): the footer says why
// they moved, for as long as they keep doing it and a few seconds after (a
// program writing its log makes the list re-sort every second, and nothing
// else said it was the files). 暂停 is beside the words.
void Launcher::noteLiveUpdate()
{
    if (m_livePaused)
        return; // one that was on its way when it was held: shown, nothing to say
    const bool shown = m_liveNote.isActive();
    m_liveNote.start();
    if (!shown)
        emit statusChanged();
}

void Launcher::setLivePaused(bool paused)
{
    if (m_livePaused == paused)
        return;
    m_livePaused = paused;
    m_pausedChanges = false;
    if (paused) {
        m_liveNote.stop();
        setChangesWaiting(false); // held for good now, not for the pointer
        // A search for files changed that was only waiting its turn does not
        // come; that the list is behind is said at the next look (watchFiles).
        if (m_filesAsked && !m_otherAsked) {
            m_searchAgain.stop();
            m_filesAsked = false;
            m_filesSeen = {};
        }
    }
    emit statusChanged();
}

// Called every half second while the window is up (m_statusPoll). What cannot
// be refreshed for now leaves the change unseen, to be looked at again.
void Launcher::watchFiles()
{
    if (!listIsLive()) {
        setChangesWaiting(false);
        return;
    }
    // Held with 暂停: nothing is searched, and the footer says once files changed.
    if (m_livePaused) {
        const bool changed = fileStamp() != m_filesSeen;
        if (m_pausedChanges != changed) {
            m_pausedChanges = changed;
            emit statusChanged();
        }
        return;
    }
    // Not yet: a system menu is open, or a search is to show. While the index
    // is built or read again, the state change that ends it searches once.
    if (m_systemMenuOpen || !m_indexSettled || !m_haveResults || m_replacePending || m_contentDebounce.isActive())
        return;
    // A row's menu is open, or the pointer is on the rows (being read, aimed
    // at): they stay, the change unseen, and the footer says so while the
    // pointer is on them. Left alone, the next look searches. A search asked
    // for before the pointer came is one of those changes still to show.
    const FileStamp now = fileStamp();
    const navigation::LiveStep step = navigation::liveStep(now != m_filesSeen || m_filesAsked, m_rowsHeld, m_pointerOnRows);
    setChangesWaiting(step == navigation::LiveStep::WaitPointer);
    if (step != navigation::LiveStep::Search)
        return;
    m_filesSeen = now;
    searchFor("the files changed", true);
}

bool Launcher::newestOnTop() const
{
    if (showsStartList())
        return m_startList == RecentlyModified;
    if (const SortOrder order = nameOrder(); order.key != SortKey::Rank) // by a column: by its times only
        return order.descending && (order.key == SortKey::Modified || order.key == SortKey::Created);
    return rankBy() == RankBy::Newest;
}

bool Launcher::canRememberAdmin(const SearchResult& r) const
{
    if (!m_rememberAdmin || !m_recordHistory || r.missing || r.offline || r.isPlace() || r.isWeb() || r.isPlugin() || r.isWindow())
        return false;
    return r.isApp() ? r.elevatable : !r.isDir && shell::canRunAsAdministrator(r.path);
}

bool Launcher::adminRemembered(const SearchResult& r) const
{
    return m_rememberAdmin && m_recordHistory && m_history->admin(r.path) && canRememberAdmin(r);
}

// A window switched to that shows a folder (Explorer, Total Commander, Opus:
// filemanager::frontFolder): the folder is what the user went to, remembered
// as one opened from here is, so it is among the recent ones next time
// (GitHub #231). Other windows leave nothing: a program's window is not a
// file to list.
void Launcher::rememberWindow(const SearchResult& window)
{
    if (!m_recordHistory || !window.windowHandle)
        return;
    const std::wstring folder = filemanager::frontFolder(reinterpret_cast<HWND>(window.windowHandle));
    if (folder.empty())
        return;
    const QString path = QDir::toNativeSeparators(QString::fromStdWString(folder));
    if (QFileInfo(path).isDir())
        remember(path, m_shownText);
}

void Launcher::forgetRecent(const QStringList& paths)
{
    for (const QString& path : paths)
        m_history->remove(path);
    emit historyChanged();
    m_results.setSelection({});
    search(); // refreshes the rows in place: no "最近", or gone from the list of recent ones
    flash(paths.size() == 1 ? tr("已从最近使用中移除") : tr("已从最近使用中移除 %Ln 项", nullptr, static_cast<int>(paths.size())));
}

// For shell::open() and launchApp(), which call it on a worker thread.
std::function<void(bool)> Launcher::reportFailure(const QString& name)
{
    return [self = QPointer(this), name](bool ok) {
        if (ok)
            return;
        QMetaObject::invokeMethod(qApp, [self, name] {
            if (!self)
                return;
            self->m_apps->checkPrograms(); // an app whose program is gone goes from the list (#207)
            emit self->openFailed(name);
        }, Qt::QueuedConnection);
    };
}

void Launcher::onRecycled(const SearchResult& result, bool ok)
{
    if (!forgetRecycled(result)) { // cancelled, in use, access denied...
        flash(tr("没有删除“%1”").arg(result.name));
        return;
    }
    refreshStatus();
    flash((ok ? tr("已将“%1”移到回收站") : tr("已删除“%1”")).arg(result.name));
}

void Launcher::onRecycledMany(const SearchResults& items, bool ok)
{
    int gone = 0;
    for (const SearchResult& r : items) {
        if (forgetRecycled(r))
            ++gone;
    }
    refreshStatus();
    const int kept = static_cast<int>(items.size()) - gone;
    if (gone == 0)
        flash(tr("没有删除选中的项目"));
    else if (kept > 0)
        flash(tr("已将 %Ln 项移到回收站，%1 项没有删除", nullptr, gone).arg(kept));
    else if (ok)
        flash(tr("已将 %Ln 项移到回收站", nullptr, gone));
    else
        flash(tr("已删除 %Ln 项", nullptr, gone));
}

// A file or folder of the user's that is there now: not an app, a place, a
// web page, a plugin's or the clipboard's row, nor a drive or a share itself.
static bool renamable(const SearchResult& r)
{
    return recyclable(r);
}

// An app's row (installed, packaged or portable), or a program file's that
// becomes an app so (#505): one Win顺 may call by a name of the user's.
static bool aliasable(const SearchResult& r)
{
    if (r.missing || r.offline)
        return false;
    if (r.app == AppKind::Desktop || r.isPackagedApp())
        return true;
    return r.app == AppKind::None && renamable(r) && !r.isDir && isListedProgram(r.path)
        && !r.path.startsWith(u"\\\\"_s); // not a share's: maybe not there when the list is made
}

bool Launcher::beginRename(int row, bool alias)
{
    m_renaming.reset();
    const SearchResult* r = m_results.at(row);
    if (!r || m_results.selectedCount() > 1)
        return false;
    // F2 on an app's row: nothing to rename but what Win顺 calls it.
    m_aliasing = alias || !renamable(*r);
    if (m_aliasing ? !aliasable(*r) : !renamable(*r))
        return false;
    m_renaming = *r;
    if (m_aliasing && r->app == AppKind::None) // a program file's row: its name without the extension
        m_renaming->name = QFileInfo(r->path).completeBaseName();
    return true;
}

int Launcher::renameStem() const
{
    if (m_renaming && m_aliasing)
        return static_cast<int>(m_renaming->name.size()); // all of it: typed anew more often than not
    return m_renaming ? static_cast<int>(renamecheck::stemLength(m_renaming->name, m_renaming->isDir)) : 0;
}

int Launcher::renameMaxLength() const
{
    return m_renaming && m_aliasing ? static_cast<int>(kMaxAppNameLength) : 32767;
}

bool Launcher::finishRename(const QString& typed)
{
    if (!m_renaming)
        return true;
    if (m_aliasing) {
        const SearchResult was = *std::exchange(m_renaming, std::nullopt);
        finishAlias(was, cleanAppName(typed));
        return true;
    }
    using renamecheck::Problem;
    const SearchResult was = *m_renaming;
    const QString name = renamecheck::cleaned(typed);
    switch (renamecheck::problem(was.name, typed)) {
    case Problem::None: break;
    case Problem::Same:
        m_renaming.reset();
        return true; // nothing to do
    case Problem::Empty:
        flash(tr("名字不能是空的"));
        return false;
    case Problem::Character:
        flash(tr("名字里不能有 \\ / : * ? \" < > |"));
        return false;
    case Problem::Reserved:
        flash(tr("“%1”是 Windows 保留的名字，换一个").arg(name));
        return false;
    case Problem::Ending:
        flash(tr("名字不能以句点结尾"));
        return false;
    case Problem::Long:
        flash(tr("名字太长了"));
        return false;
    }
    const QString folder = was.path.left(was.path.lastIndexOf(u'\\') + 1);
    // Another one of that name there (not this one in another case).
    if (name.compare(was.name, Qt::CaseInsensitive) != 0 && QFileInfo::exists(folder + name)) {
        flash(tr("这里已经有“%1”了，换一个名字").arg(name));
        return false;
    }
    m_renaming.reset();
    const auto owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    ++m_shellOpsInFlight;
    shell::rename(was.path, name, owner, [self = QPointer(this), was, name](bool ok) {
        QMetaObject::invokeMethod(qApp, [self, was, name, ok] {
            if (self) {
                self->m_shellOpsInFlight = std::max(0, self->m_shellOpsInFlight - 1);
                self->onRenamed(was, name, ok);
            }
        }, Qt::QueuedConnection);
    });
    return true;
}

// The name kept in the settings (App) and the list made again with it; the
// row takes it at once. Its own name typed, or none: it has that again.
void Launcher::finishAlias(const SearchResult& was, const QString& name)
{
    const std::shared_ptr<const AppList> apps = m_apps->apps();
    const AppInfo* app = findApp(*apps, was.path);
    // Its own name: the app's before the user's, a program file's without extension.
    const QString own = app ? (app->ownName.isEmpty() ? app->name : app->ownName) : was.name;
    const bool named = app && !app->ownName.isEmpty();
    if (name == was.name || ((name.isEmpty() || name == own) && !named))
        return; // as it was
    const QString given = name == own ? QString() : name;
    emit appNameRequested(was.path, given);
    const QString shown = given.isEmpty() ? own : given;
    for (int row = 0; row < m_results.count(); ++row) {
        const SearchResult* r = m_results.at(row);
        if (r->path.compare(was.path, Qt::CaseInsensitive) != 0 || r->app == AppKind::None)
            continue; // a program file's row becomes an app's as the list is made
        SearchResult renamed = *r;
        renamed.name = shown;
        m_results.update(row, renamed);
    }
    flash(given.isEmpty() ? tr("已改回“%1”").arg(own) : tr("已设为“%1”，搜它就能找到").arg(given));
}

// The row takes the new name where it is (the index hears of it from the
// disk a moment later); a recent or pinned entry of the old path goes with it.
void Launcher::onRenamed(const SearchResult& was, const QString& newName, bool ok)
{
    const QString path = was.path.left(was.path.lastIndexOf(u'\\') + 1) + newName;
    if (!ok || !QFileInfo::exists(path)) { // cancelled, in use, access denied…
        flash(tr("没有重命名“%1”").arg(was.name));
        return;
    }
    for (int row = 0; row < m_results.count(); ++row) {
        const SearchResult* r = m_results.at(row);
        if (r->path.compare(was.path, Qt::CaseInsensitive) != 0)
            continue;
        SearchResult renamed = *r;
        renamed.name = newName;
        renamed.path = path;
        m_results.update(row, renamed);
        break;
    }
    flash(tr("已重命名为“%1”").arg(newName));
}

bool Launcher::forgetRecycled(const SearchResult& result)
{
    if (QFileInfo::exists(result.path))
        return false;
    forgetRow(result);
    return true;
}

void Launcher::forgetRow(const SearchResult& result)
{
    m_history->remove(result.path);
    emit historyChanged();
    removeRowsOf(result.path);
}

void Launcher::removeRowsOf(const QString& path)
{
    // Content search can list multiple line matches for the same file path.
    for (int rowIndex = m_results.indexOf(path); rowIndex >= 0; rowIndex = m_results.indexOf(path)) {
        const SearchResult* row = m_results.at(rowIndex);
        const bool contentRow = row && row->line > 0;
        if (m_results.remove(path) && m_scope != Content) {
            if (contentRow)
                --m_contentHits;
            else if (m_leftOutFound.remove(path) && m_extraNames > 0)
                --m_extraNames;
            else if (m_totalMatches > 0)
                --m_totalMatches;
        }
    }
}

// 不再搜索此文件夹 (the menu of a file's or folder's row): the folder it would
// leave out of the search, empty when it may not be. A root is left to the
// settings; a folder left out already (a row shown by 这次也显示, or inside
// one) and Win顺's own data folder have nothing to add.
QString Launcher::excludableFolder(const SearchResult& r) const
{
    if (r.path.isEmpty() || r.isApp() || r.isPlugin() || r.isWeb() || r.isPlace() || r.clipId > 0)
        return {};
    const QString folder = pathtext::excludeTarget(r.path, r.isDir);
    const std::wstring key = folder.isEmpty() ? std::wstring() : Settings::excludedCompareKey(folder);
    if (key.empty() || m_ownFolders.holds(key) || (m_excludedCrawler && m_excludedCrawler->isExcludedPath(key)))
        return {};
    return folder;
}

// `folder` is left out of the search as the settings leave one out (the app
// does that, and the index drops it a moment later: the list is searched
// again then). Its rows go from the list now, and the note under the rows
// offers the way back (撤销) and a folder up (改成上一级: `replacing` is the
// one it takes the place of).
void Launcher::excludeFolder(const QString& folder, const QString& replacing)
{
    m_excludedNow = folder;
    QStringList gone;
    for (int row = 0; row < m_results.count(); ++row) {
        const SearchResult* r = m_results.at(row);
        if (r && !r->path.isEmpty() && !r->isApp() && !r->isPlugin() && !r->isWeb() && !r->isPlace() && r->clipId == 0
            && pathtext::inChosenFolders({folder}, r->path) && !gone.contains(r->path))
            gone.append(r->path);
    }
    for (const QString& path : std::as_const(gone))
        removeRowsOf(path);
    m_results.setSelection({});
    flash(tr("已不再搜索“%1”").arg(folderLabel(folder))); // the note under the rows says it too, and has the way back
    emit excludeFolderRequested(folder, replacing);
    refreshStatus();
}

void Launcher::restoreExcludedFolder()
{
    const QString folder = std::exchange(m_excludedNow, {});
    if (folder.isEmpty())
        return;
    flash(tr("已恢复搜索“%1”，几秒后就能搜到").arg(folderLabel(folder)), std::chrono::seconds(4));
    emit restoreFolderRequested(folder);
    refreshStatus();
}

void Launcher::widenExcludedFolder()
{
    const QString was = m_excludedNow;
    if (const QString above = pathtext::excludeAbove(was); !above.isEmpty())
        excludeFolder(above, was);
}

// 设置全局快捷键 (GitHub #678): over a row, or an app of the home row, the
// favorite it stands for gets the keys pressed, kept first when it is none.

std::optional<Favorite> Launcher::hotkeyFavorite(const std::optional<Favorite>& of) const
{
    if (!of || !m_favorites)
        return std::nullopt;
    const qsizetype at = of->opensAddress() ? indexOfAddress(m_favorites->items(), of->command) : m_favorites->indexOf(of->path);
    const Favorite favorite = at < 0 ? *of : m_favorites->items()[at];
    return favorite.pressesKeys() ? std::nullopt : std::optional(favorite);
}

std::optional<Favorite> Launcher::homeFavorite(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_frequent.size()))
        return std::nullopt;
    const FrequentApp& app = m_frequent[static_cast<std::size_t>(index)];
    SearchResult row {.name = app.name, .path = app.path};
    row.app = AppKind::Desktop; // kept as an app's row is
    return favoriteOf(row);
}

int Launcher::rowShowing(const QString& path, int was) const
{
    const SearchResult* r = m_results.at(was);
    return r && r->path == path ? was : m_results.indexOf(path);
}

bool Launcher::beginHotkey(int row)
{
    const SearchResult* r = m_results.at(row);
    return r && !(m_results.isSelected(row) && m_results.selectedCount() > 1) && beginHotkeyFor(favoriteOf(*r));
}

bool Launcher::beginHomeHotkey(int index)
{
    return beginHotkeyFor(homeFavorite(index));
}

bool Launcher::beginHotkeyFor(const std::optional<Favorite>& of)
{
    m_hotkeyFor = hotkeyFavorite(of);
    if (!m_hotkeyFor)
        return false;
    // Long: the box waits as long as its user likes.
    flash(m_favorites->contains(m_hotkeyFor->path)
            ? tr("给“%1”设全局快捷键：按下就生效，Esc 取消").arg(m_hotkeyFor->name)
            : tr("给“%1”设全局快捷键：按下就生效并加入收藏夹，Esc 取消").arg(m_hotkeyFor->name),
        1min);
    return true;
}

bool Launcher::finishHotkey(const QString& keys)
{
    if (!m_hotkeyFor || !m_favorites) {
        cancelHotkey();
        return true;
    }
    const Favorite wanted = *m_hotkeyFor;
    const QString pressed = keys.trimmed();
    qsizetype at = m_favorites->indexOf(wanted.path);
    if (at < 0 && pressed.isEmpty()) { // nothing to take away
        cancelHotkey();
        return true;
    }
    if (const QString taken = FavoritesSettings::hotkeyTaken(m_favorites->items(), at, pressed); !taken.isEmpty()) {
        flash(taken, 8s);
        return false;
    }
    const bool added = at < 0;
    Favorite favorite = added ? wanted : m_favorites->items()[at];
    const QString was = std::exchange(favorite.hotkey, pressed);
    {
        // The app registers it at once (Favorites::changed) and keeps quiet:
        // the box says why when it cannot.
        const QScopedValueRollback saving(m_savingHotkey, true);
        if (added) {
            favorite.group = activeEmptyAddGroup();
            m_favorites->add(favorite);
        } else {
            m_favorites->update(at, favorite);
        }
        const QString why = !pressed.isEmpty() && m_hotkeyCheck ? m_hotkeyCheck(favorite.path) : QString();
        if (!why.isEmpty()) { // keys that cannot be had change nothing
            if (added) {
                m_favorites->remove(favorite.path);
            } else if (at = m_favorites->indexOf(favorite.path); at >= 0) {
                favorite.hotkey = was;
                m_favorites->update(at, favorite);
            }
            flash(why, 8s);
            return false;
        }
    }
    if (added)
        webfavorites::nameByPage(m_favorites, favorite.path); // nothing unless a page named after its site
    m_hotkeyFor.reset();
    flash(pressed.isEmpty() ? tr("已去掉“%1”的快捷键").arg(favorite.name)
            : added         ? tr("按 %1 打开“%2”（已加入收藏夹）").arg(pressed, favorite.name)
                            : tr("按 %1 打开“%2”").arg(pressed, favorite.name),
        8s);
    return true;
}

void Launcher::cancelHotkey()
{
    if (!m_hotkeyFor)
        return;
    m_hotkeyFor.reset();
    // The line saying how goes with the box.
    m_flashTimer.stop();
    m_flash.clear();
    emit statusChanged();
}

void Launcher::setRecordingHotkey(bool recording)
{
    if (m_recordingHotkey == recording)
        return;
    m_recordingHotkey = recording;
    m_keyCapture.reset();
    if (recording)
        m_keyCapture = captureForWindow(m_window, [launcher = QPointer(this)] { return launcher && launcher->m_recordingHotkey; });
    emit recordingHotkeyChanged();
}

QVariantList Launcher::menuItems(int row) const
{
    m_menuFileCommands.clear(); // this menu's, filled by fileCommandItems
    const SearchResult* r = m_results.at(row);
    if (!r)
        return {};
    const auto entry = [](int action, const QString& text, const QString& shortcut, const QString& glyph,
                           bool danger = false) {
        QVariantMap map {
            {u"action"_s, static_cast<int>(action)},
            {u"text"_s, text},
            {u"shortcut"_s, shortcut},
            {u"glyph"_s, glyph},
        };
        if (danger)
            map.insert(u"danger"_s, true);
        return map;
    };
    const QVariantMap separator {{u"separator"_s, true}};
    // The plugins' `files` commands (用局域网发送… and the like) for the row's
    // file or folder, or the whole selection: a group of their own.
    const auto fileCommandItems = [&](QVariantList& into) {
        QStringList paths;
        QList<bool> folders;
        if (!m_plugins || !fileCommandPaths(row, &paths, &folders))
            return;
        const QString locale = uiLocale();
        const std::vector<plugin::Catalog::FileCommand> commands = m_plugins->catalog().fileCommands(paths, folders);
        for (std::size_t i = 0; i < commands.size() && i < 20; ++i) {
            const plugin::Catalog::FileCommand& c = commands[i];
            QString text = c.trigger->title.pick(locale);
            if (text.isEmpty())
                text = c.command->title.pick(locale);
            if (text.isEmpty())
                text = c.entry->manifest->name.pick(locale);
            // A glyph of the command's (or the plugin's) icon, else the puzzle.
            const QString icon = !c.command->icon.isEmpty() ? c.command->icon : c.entry->manifest->icon;
            bool ok = false;
            const uint code = icon.startsWith(u"glyph:U+", Qt::CaseInsensitive) ? icon.mid(8).toUInt(&ok, 16) : 0;
            // A named Phosphor icon stays a spec: the tray menu resolves it
            // when it draws the row (see phosphor::resolve).
            // A name Phosphor does not have is the puzzle, as a glyph not there is.
            const QString named = icon.toLower();
            const QString glyph = (named.startsWith(u"ph:"_s) || named.startsWith(u"ph-fill:"_s)) && phosphor::resolve(named)
                ? named
                : QString(QChar(static_cast<char16_t>(ok && code >= 0xE000 && code <= 0xF8FF ? code : 0xEA86)));
            if (i == 0)
                into.append(separator);
            into.append(entry(static_cast<Action>(PluginFileAction + static_cast<int>(m_menuFileCommands.size())), text, QString(),
                glyph));
            m_menuFileCommands.push_back({c.entry->id, c.command->id, paths});
        }
    };

    if (m_results.isSelected(row) && m_results.selectedCount() > 1) { // for the whole selection
        const SearchResults selection = m_results.selection();
        const auto any = [&](auto test) { return std::any_of(selection.cbegin(), selection.cend(), test); };
        QVariantList items;
        items.append(entry(Open, tr("打开 %Ln 项", nullptr, static_cast<int>(selection.size())), u"Enter"_s, u"\uE8E5"_s));
        if (any([](const SearchResult& r) {
                return !r.isApp() || (!r.isWindow() && !r.isPlace() && !r.target.isEmpty()) || !plugin::fileOf(r).isEmpty();
            }))
            items.append(entry(Reveal, tr("打开所在位置"), u"Ctrl+Enter"_s, u"\uE8DA"_s));
        fileCommandItems(items);
        items.append(separator);
        if (any([](const SearchResult& r) { return recyclable(r) && !r.isPlugin(); }))
            items.append(entry(CutItem, tr("剪切"), u"Ctrl+X"_s, u"ph:scissors"_s));
        if (any([](const SearchResult& r) { return !r.isApp() || r.hasCopyableTarget() || !plugin::fileOf(r).isEmpty(); }))
            items.append(entry(CopyItem, tr("复制"), u"Ctrl+C"_s, u"\uE8C8"_s));
        items.append(entry(CopyPath, any([](const SearchResult& r) { return r.isWindow(); })
            ? tr("复制路径或窗口标题") : tr("复制完整路径"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        if (any([](const SearchResult& r) { return r.recent; })) {
            items.append(separator);
            items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s)); // Cancel
        }
        if (m_favorites) {
            int addable = 0;
            int kept = 0;
            for (const SearchResult& s : selection) {
                if (favoriteOf(s))
                    ++(indexOfRow(m_favorites->items(), s) >= 0 ? kept : addable);
            }
            if (addable > 0 || kept > 0)
                items.append(separator);
            if (addable > 0)
                items.append(entry(AddFavorite, tr("加入收藏夹（%Ln 项）", nullptr, addable), QString(), u"\uE734"_s));
            else if (kept > 0)
                items.append(entry(RemoveFavorite, tr("从收藏夹移除（%Ln 项）", nullptr, kept), QString(), u"\uE8D9"_s));
        }
        QSet<QString> deletablePaths;
        for (const SearchResult& s : selection) {
            if (recyclable(s))
                deletablePaths.insert(pathtext::pathKey(s.path));
        }
        if (!deletablePaths.isEmpty()) {
            items.append(separator);
            items.append(entry(Recycle, tr("移到回收站（%Ln 项）", nullptr, static_cast<int>(deletablePaths.size())),
                QString(), u"\uE74D"_s, true)); // Delete
        }
        if (any([](const SearchResult& r) { return !r.isApp() && !r.missing && !r.offline; })) {
            items.append(separator);
            items.append(entry(SystemMenu, tr("更多选项"), m_defaultSystemMenu ? tr("右键") : tr("Shift+右键"), u"\uE712"_s)); // More
        }
        return items;
    }

    // Glyphs: Segoe Fluent Icons / MDL2 Assets, or the name of an icon
    // Glyph.qml draws.
    QVariantList items;
    // The favorites' entries, after the copying ones: in or out (and edit),
    // and for a file the folder it is in.
    const auto favoriteItems = [&] {
        if (!m_favorites || !favoriteOf(*r))
            return;
        items.append(separator);
        if (indexOfRow(m_favorites->items(), *r) >= 0) {
            items.append(entry(RemoveFavorite, tr("从收藏夹移除"), QString(), u"\uE8D9"_s)); // Unfavorite
            items.append(entry(EditFavorite, tr("编辑收藏（名称、关键词）…"), QString(), u"\uE70F"_s)); // Edit
        } else {
            items.append(entry(AddFavorite, tr("加入收藏夹"), QString(), u"\uE734"_s)); // FavoriteStar
        }
        // Its keys beside it, if it has some.
        if (const std::optional<Favorite> kept = hotkeyFavorite(favoriteOf(*r)))
            items.append(entry(SetHotkey, tr("设置全局快捷键…"), kept->hotkey, u"\uE765"_s)); // KeyboardClassic
        if (const QString folder = r->isApp() || r->isDir ? QString() : folderOf(r->path);
            !folder.isEmpty() && !m_favorites->contains(folder)) {
            items.append(entry(FavoriteFolder, tr("收藏所在的文件夹"), QString(), u"\uE8B7"_s)); // Folder
        }
    };
    if (r->isWindow()) {
        items.append(entry(Open, tr("切换到窗口"), u"Enter"_s, u"\uE8A7"_s));
        items.append(entry(CopyName, tr("复制窗口标题"), u"Ctrl+C"_s, u"\uE8AC"_s));
        items.append(separator);
        items.append(entry(CloseWindow, tr("关闭窗口"), QString(), u"ph:x"_s, true));
        return items;
    }
    if (r->clipId > 0) { // a screenshot of the history
        items.append(entry(Open, tr("复制并粘贴"), u"Enter"_s, u"\uE77F"_s)); // Paste
        if (m_pictureVerbs.pin)
            items.append(entry(PinPicture, tr("贴到屏幕"), u"Ctrl+Enter"_s, u"\uE718"_s)); // Pin
        if (m_pictureVerbs.edit)
            items.append(entry(EditPicture, tr("编辑"), u"Shift+Enter"_s, u"\uE70F"_s)); // Edit
        items.append(entry(Preview, tr("预览"), m_previewHotkey, u"\uE890"_s)); // View
        items.append(separator);
        items.append(entry(CopyItem, tr("复制图片"), u"Ctrl+C"_s, u"\uE8C8"_s));
        if (r->plugin && !r->plugin->copy.isEmpty())
            items.append(entry(CopyName, tr("复制识别出的文字"), QString(), u"\uE8AC"_s));
        items.append(separator);
        items.append(entry(RemoveScreenshot, tr("从历史删除"), tr("Delete"), u"\uE74D"_s, true)); // Delete
        return items;
    }
    if (r->isPlugin()) {
        // Its actions as the plugin named them (Enter, Ctrl+Enter, Shift+Enter
        // in that order), else what its default does; then copying its text,
        // or the file it stands for as that file's row (GitHub #448).
        const PluginRow& p = *r->plugin;
        const QString file = plugin::fileOf(*r);
        static constexpr QStringView kKeys[] {u"Enter", u"Ctrl+Enter", u"Shift+Enter"};
        if (p.valid) {
            // A row that drills (setQuery/searchQuery) keeps that as its Enter
            // even when it also carries actions: the menu names it first.
            if (!p.setQuery.isEmpty() || !p.searchQuery.isEmpty()) {
                const QString text = !p.searchQuery.isEmpty() ? tr("搜索") : tr("填入搜索框");
                items.append(entry(Open, text, u"Enter"_s, u"\uE8A7"_s));
            }
            const bool drills = !p.setQuery.isEmpty() || !p.searchQuery.isEmpty(); // Enter is that row's, not its first action's
            for (int i = 0; i < p.actions.size(); ++i) {
                const QString key = !p.actions[i].key.isEmpty() ? p.actions[i].key
                    : i < 3 && !(drills && i == 0)              ? kKeys[i].toString()
                                                                : QString();
                items.append(entry(static_cast<Action>(PluginAction + i), p.actions[i].title, key,
                    i == 0 ? u"\uE8A7"_s : u"\uE768"_s));
            }
            if (p.actions.isEmpty()) {
                const QString text = p.openKind == PluginRow::OpenKind::Url ? tr("打开网址")
                    : !p.searchQuery.isEmpty()                              ? tr("搜索")
                    : !p.setQuery.isEmpty()                                 ? tr("填入搜索框")
                                                                            : tr("打开");
                items.append(entry(Open, text, u"Enter"_s, u"\uE8A7"_s));
            }
            if (!file.isEmpty() && p.actions.size() < 2) // Ctrl+Enter: else the plugin's second action
                items.append(entry(Reveal, tr("打开所在位置"), u"Ctrl+Enter"_s, u"\uE8DA"_s));
            items.append(separator);
        }
        items.append(entry(CopyItem, tr("复制"), u"Ctrl+C"_s, u"\uE8C8"_s));
        if (!file.isEmpty()) {
            items.append(entry(CopyPath, tr("复制完整路径"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
            if (!p.copy.isEmpty() && QDir::toNativeSeparators(p.copy).compare(file, Qt::CaseInsensitive) != 0)
                items.append(entry(CopyText, tr("复制文字"), QString(), u"\uE8D2"_s)); // Font: text-aa
        }
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems(); // one its plugin lets be kept (PluginRow::favorite), or kept already
        return items;
    }
    if (r->isWeb()) {
        items.append(r->words.isEmpty() ? entry(Open, tr("打开网站"), u"Enter"_s, u"\uE774"_s) // Globe
                                        : entry(Open, tr("搜索"), u"Enter"_s, u"\uE721"_s)); // Search
        items.append(separator);
        items.append(entry(CopyPath, tr("复制网址"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems(); // the page itself (not a search for words)
        items.append(separator);
        items.append(entry(EditWebShortcuts, tr("编辑网页搜索…"), QString(), u"\uE70F"_s)); // Edit
        return items;
    }
    if (r->isPlace() && liveSwitch(*r)) {
        // Both states by their words, so that the menu says what it will do;
        // the page is Ctrl+Enter's.
        if (drawsSwitch(*r)) {
            items.append(entry(SwitchOn, ResultModel::switchWords(*r, {SwitchIntent::Kind::On, 0}, false), QString(), u"\uE7E8"_s)); // Power
            items.append(entry(SwitchOff, ResultModel::switchWords(*r, {SwitchIntent::Kind::Off, 0}, false), QString(), u"\uE7E8"_s));
            items.append(entry(Reveal, r->switchId == u"keep-awake" ? tr("电源设置") : tr("打开设置"), u"Ctrl+Enter"_s, u"\uE713"_s)); // Settings
        } else {
            items.append(entry(Open, tr("打开设置"), u"Enter"_s, u"\uE713"_s));
        }
        items.append(separator);
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems();
        if (m_scope == Apps && m_appsView == FrequentApps) {
            items.append(separator);
            items.append(entry(HideFrequentApp, tr("不在常用应用里显示"), QString(), u"ph:eye-slash"_s));
        }
        if (r->recent) {
            items.append(separator);
            items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s));
        }
        return items;
    }
    if (r->isPlace() && ws::isOwnCommand(r->target)) { // Win顺's settings, a plugin's: kept like any place (GitHub #389)
        items.append(entry(Open, tr("打开设置"), u"Enter"_s, u"\uE713"_s)); // Settings
        items.append(separator);
        // winshun://settings/plugin/<id>: for a desktop shortcut or a script (GitHub #390)
        items.append(entry(CopyPath, tr("复制链接"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems();
        if (m_scope == Apps && m_appsView == FrequentApps) {
            items.append(separator);
            items.append(entry(HideFrequentApp, tr("不在常用应用里显示"), QString(), u"ph:eye-slash"_s));
        }
        if (r->recent) {
            items.append(separator);
            items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s));
        }
        return items;
    }
    if (r->isPlace() && ws::isPowerCommand(r->target)) { // Win顺's own power/session actions (GitHub #428)
        const QString label = isPowerArmed(r->target) ? tr("确认%1").arg(r->name)
                            : !ws::powerCommandNeedsConfirm(r->target) ? tr("锁定")
                            : tr("执行");
        items.append(entry(Open, label, u"Enter"_s, u"\uE7E8"_s)); // Power
        items.append(separator);
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        return items;
    }
    if (r->isPlace() && r->target == ws::kEmptyRecycleBinCommand) { // no command of its own to copy
        items.append(entry(Open, tr("清空"), u"Enter"_s, u"\uE74D"_s)); // Delete
        items.append(separator);
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems();
        return items;
    }
    if (r->isCommand() && isWebAddress(r->target)) { // a web favorite (添加网址)
        items.append(entry(Open, tr("打开网站"), u"Enter"_s, u"\uE774"_s)); // Globe
        items.append(separator);
        items.append(entry(CopyPath, tr("复制网址"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems();
        if (m_scope == Apps && m_appsView == FrequentApps) {
            items.append(separator);
            items.append(entry(HideFrequentApp, tr("不在常用应用里显示"), QString(), u"ph:eye-slash"_s));
        }
        if (r->recent) {
            items.append(separator);
            items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s));
        }
        return items;
    }
    if (r->isPlace()) {
        items.append(entry(Open, tr("打开"), u"Enter"_s, u"\uE8A7"_s)); // OpenInNewWindow
        items.append(separator);
        items.append(entry(CopyPath, tr("复制打开命令"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems();
        if (m_scope == Apps && m_appsView == FrequentApps) {
            items.append(separator);
            items.append(entry(HideFrequentApp, tr("不在常用应用里显示"), QString(), u"ph:eye-slash"_s));
        }
        if (r->recent) {
            items.append(separator);
            items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s));
        }
        return items;
    }
    if (r->isApp()) {
        // Enter runs it as administrator (GitHub #313), or wakes its hidden
        // tray window when running in the tray (GitHub #859): said so, with
        // Shift+Enter to launch a new instance.
        const bool admin = adminRemembered(*r);
        if (r->inTray && !admin) {
            items.append(entry(Open, tr("唤起窗口"), u"Enter"_s, u"ph:app-window"_s));
            items.append(entry(Alternate, tr("新开一个"), u"Shift+Enter"_s, u"\uE8A7"_s));
        } else {
            items.append(entry(Open, admin ? tr("以管理员身份运行") : tr("打开"), u"Enter"_s, admin ? u"\uE7EF"_s : u"\uE8A7"_s)); // Admin, OpenInNewWindow
        }
        if (admin)
            items.append(entry(RunAsUser, tr("以普通权限运行"), QString(), u"\uE8A7"_s));
        else if (r->elevatable && !r->missing && !r->offline)
            items.append(entry(RunAsAdmin, tr("以管理员身份运行"), u"Ctrl+Shift+Enter"_s, u"\uE7EF"_s));
        if (!r->target.isEmpty())
            items.append(entry(Reveal, r->isPackagedApp() ? tr("打开安装文件夹") : tr("打开所在位置"), u"Ctrl+Enter"_s,
                u"\uE8DA"_s));
        if (aliasable(*r) && m_results.selectedCount() <= 1)
            items.append(entry(SetAlias, tr("设置别名"), u"F2"_s, u"\uE70F"_s)); // Edit: Phosphor's pencil
        items.append(separator);
        if (r->hasCopyableTarget())
            items.append(entry(CopyItem, tr("复制"), u"Ctrl+C"_s, u"\uE8C8"_s));
        if (!r->target.isEmpty())
            items.append(entry(CopyPath, tr("复制完整路径"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
        items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
        favoriteItems();
        if (m_scope == Apps && m_appsView == FrequentApps) {
            items.append(separator);
            items.append(entry(HideFrequentApp, tr("不在常用应用里显示"), QString(), u"ph:eye-slash"_s));
        }
        if (r->recent) {
            items.append(separator);
            items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s));
        }
        return items;
    }
    const bool admin = adminRemembered(*r); // as an app's above
    items.append(entry(Open, r->isDir ? tr("打开文件夹") : admin ? tr("以管理员身份运行") : tr("打开"), u"Enter"_s,
        r->isDir ? u"\uE838"_s : admin ? u"\uE7EF"_s : u"\uE8E5"_s));
    items.append(entry(Reveal, tr("打开所在位置"), u"Ctrl+Enter"_s, u"\uE8DA"_s));
    if (navigation::canBrowseFolder(*r))
        items.append(entry(BrowseFolder, tr("进入此文件夹搜索"), QString(), u"\uE721"_s));
    if (!r->missing && !r->offline)
        items.append(entry(Preview, tr("预览"), m_previewHotkey, u"\uE890"_s)); // View
    // A picture file: on the screen, or in the editing window (as the clipboard history's).
    const bool picture = !r->isDir && !r->missing && !r->offline && isPinnablePicture(r->path);
    if (picture && m_pictureVerbs.pin)
        items.append(entry(PinPicture, tr("贴到屏幕"), QString(), u"\uE718"_s)); // Pin
    if (picture && m_pictureVerbs.edit)
        items.append(entry(EditPicture, tr("编辑"), QString(), u"\uE70F"_s)); // Edit
    if (!r->missing) {
        for (int i = 0; i < m_resultPrograms.size(); ++i) {
            const auto& program = m_resultPrograms.at(i);
            items.append(entry(kProgramAction + i, tr("用 %1 打开").arg(QFileInfo(program.path).completeBaseName()),
                program.hotkey, u"ph:app-window"_s));
        }
    }
    items.append(entry(OpenTerminal, tr("在终端中打开"), m_terminalHotkey, u"\uE756"_s)); // CommandPrompt
    if (!r->missing && !r->offline)
        items.append(entry(OpenTerminalAdmin, tr("以管理员身份在终端中打开"), QString(), u"\uE7EF"_s)); // Admin shield
    if (r->isDir && m_contentEnabled && !r->path.startsWith(u"\\\\"_s)) // shares: contents are not read there
        items.append(entry(SearchInFolder, tr("在此文件夹中搜内容"), QString(), u"\uE721"_s)); // Search
    if (admin)
        items.append(entry(RunAsUser, tr("以普通权限运行"), QString(), u"\uE8E5"_s));
    else if (!r->isDir && !r->missing && !r->offline && shell::canRunAsAdministrator(r->path))
        items.append(entry(RunAsAdmin, tr("以管理员身份运行"), u"Ctrl+Shift+Enter"_s, u"\uE7EF"_s));
    fileCommandItems(items);
    if (renamable(*r) && m_results.selectedCount() <= 1)
        items.append(entry(Rename, tr("重命名"), u"F2"_s, u"\uE70F"_s)); // Edit: Phosphor's pencil
    if (aliasable(*r) && m_results.selectedCount() <= 1) // a program: found by a name of the user's, as an app
        items.append(entry(SetAlias, tr("设置别名"), QString(), u"\uE70F"_s));
    items.append(separator);
    // As Explorer has them: cut, copy, and for a folder what is on the
    // clipboard into it (website feedback 21191b3a: 粘贴 was two menus away,
    // under 更多选项). 粘贴 is there for every folder, quiet when no files are
    // copied: where it was the next time.
    if (recyclable(*r))
        items.append(entry(CutItem, tr("剪切"), u"Ctrl+X"_s, u"ph:scissors"_s));
    items.append(entry(CopyItem, tr("复制"), u"Ctrl+C"_s, u"\uE8C8"_s));
    if (r->isDir && !r->missing && !r->offline) {
        QVariantMap paste = entry(PasteInto, tr("粘贴到此文件夹"), u"Ctrl+V"_s, u"ph:clipboard-text"_s);
        if (!shell::clipboardHasFiles())
            paste.insert(u"enabled"_s, false);
        items.append(paste);
    }
    items.append(entry(CopyPath, tr("复制完整路径"), u"Ctrl+Shift+C"_s, u"copyPath"_s));
    items.append(entry(CopyName, tr("复制名称"), QString(), u"\uE8AC"_s));
    favoriteItems();
    if (r->recent) {
        items.append(separator);
        items.append(entry(ForgetRecent, tr("从最近使用中移除"), QString(), u"\uE711"_s));
    }
    // Out of the search: the folder the row is in (or is), with the groups that take a row out of lists.
    if (m_results.selectedCount() <= 1) {
        if (const QString excludable = excludableFolder(*r); !excludable.isEmpty()) {
            if (!r->recent)
                items.append(separator);
            items.append(entry(ExcludeFolder, r->isDir ? tr("不再搜索此文件夹") : tr("不再搜索所在文件夹"), QString(),
                u"ph:folder-simple-minus"_s));
        }
    }
    if (recyclable(*r)) {
        items.append(separator);
        items.append(entry(Recycle, tr("移到回收站"), QString(), u"\uE74D"_s, true)); // Delete
    }
    if (!r->missing && !r->offline) { // the shell's menu for it, for whom Shift+right-click is news
        items.append(separator);
        items.append(entry(SystemMenu, tr("更多选项"), m_defaultSystemMenu ? tr("右键") : tr("Shift+右键"), u"\uE712"_s)); // More
    }
    return items;
}

bool Launcher::hasSystemMenu(int row) const
{
    const auto file = [](const SearchResult& r) { return !r.isApp() && !r.missing && !r.offline; };
    const SearchResult* r = m_results.at(row);
    if (!r)
        return false;
    if (m_results.isSelected(row) && m_results.selectedCount() > 1) { // for the selection: any file in it
        const SearchResults selection = m_results.selection();
        return std::any_of(selection.cbegin(), selection.cend(), file);
    }
    return file(*r);
}

bool Launcher::systemMenuBusy() const
{
    return m_systemMenuOpen || (m_systemMenuAsked.isValid() && m_systemMenuAsked.elapsed() < 500);
}

void Launcher::showSystemMenu(int row, const QVariant& globalPos)
{
    const SearchResult* at = m_results.at(row);
    if (!at || !hasSystemMenu(row) || m_systemMenuOpen || !m_window)
        return;
    dropServerWait(); // a server still being waited for no longer matters (nor opens under the menu)
    // The selection when the row is in it (its files; apps and the like
    // have no shell menu), else the row alone, as Win顺's menu has it.
    const SearchResults items = m_results.isSelected(row) && m_results.selectedCount() > 1 ? m_results.selection()
                                                                                         : SearchResults {*at};
    QStringList paths;
    QStringList network; // asked off the UI thread, below: a share that does not answer would hold the shell up for long
    for (const SearchResult& r : items) {
        if (r.isApp() || r.missing || r.offline)
            continue;
        if (onServer(r.path))
            network.append(r.path);
        else if (!serverAnswers(r.path)) // WSL: its state, without asking
            continue;
        paths.append(r.path);
    }
    if (paths.isEmpty())
        return;
    if (const qsizetype here = paths.indexOf(at->path); here > 0)
        paths.move(here, 0); // the row asked on first: the one the menu falls back to
    const std::optional<QPointF> pos = globalPos.canConvert<QPointF>() ? std::optional(globalPos.toPointF()) : std::nullopt;
    m_systemMenuAsked.start();
    if (!network.isEmpty()) {
        // Each server asked once (see perform); the menu once they
        // answered, for the files found there.
        checkServersThen(network, [this, paths, network, pos, name = at->name](const ServerFound& found) {
            QStringList there;
            for (const QString& path : paths) {
                if (!onServer(path) || found.value(path, share::Reach::Unreachable) == share::Reach::There)
                    there.append(path);
            }
            if (!there.isEmpty())
                runSystemMenu(there, pos); // from the event loop already
            else if (const QString why = whyNot(network, found); !why.isEmpty())
                flash(why);
            else
                flash(paths.size() == 1 ? tr("“%1” 已不存在").arg(name) : tr("选中的项目都已不存在"));
        });
        return;
    }
    // From the event loop, not from inside the click's handler: the menu's
    // loop runs for as long as it is up (with the queued work going on
    // underneath: results coming in, rows rewritten), and the command may
    // go on to open dialogs of its own.
    QMetaObject::invokeMethod(this, [self = QPointer(this), paths, pos] {
        if (self)
            self->runSystemMenu(paths, pos);
    }, Qt::QueuedConnection);
}

void Launcher::runSystemMenu(const QStringList& paths, std::optional<QPointF> globalPos)
{
    if (!m_window || !m_window->isVisible() || m_systemMenuOpen)
        return;
    POINT pos {};
    if (globalPos) {
        // Logical to physical pixels by the screen the point is on (its own
        // scale on a second monitor): Qt gives every screen the same origin
        // in both (the reverse of FolderMenu's).
        QScreen* screen = QGuiApplication::screenAt(globalPos->toPoint());
        if (!screen)
            screen = m_window->screen();
        const QPoint origin = screen->geometry().topLeft();
        const qreal scale = screen->devicePixelRatio();
        pos.x = origin.x() + qRound((globalPos->x() - origin.x()) * scale);
        pos.y = origin.y() + qRound((globalPos->y() - origin.y()) * scale);
    } else {
        ::GetCursorPos(&pos);
    }
    const auto hwnd = reinterpret_cast<HWND>(m_window->winId());
    const bool extended = ::GetKeyState(VK_SHIFT) < 0; // as Explorer: Shift held as the menu opens adds its extra verbs
    m_systemMenuOpen = true;
    const shellcontext::Choice choice = shellcontext::showMenu(paths, hwnd, pos, extended, [&](const shellcontext::Choice& c) {
        // The menu is gone, the command about to run. One that opens
        // something (a program, 属性, 打开方式) takes the launcher down first,
        // as its own 打开 does; the rest (复制, 删除, 固定…) keep it, through
        // whatever the command shows meanwhile (App leaves the launcher be
        // while systemCommandRunning).
        m_systemMenuOpen = false;
        if (shellcontext::keepsLauncher(c.verb)) {
            m_systemCommand = true;
            return;
        }
        if (c.verb == L"open" || c.verb == L"edit" || c.verb == L"runas") {
            if (c.singleFallback && !paths.isEmpty()) {
                remember(paths.first(), m_shownText);
            } else {
                for (const QString& path : paths)
                    remember(path, m_shownText);
            }
        }
        emit dismissRequested();
    });
    m_systemMenuOpen = false;
    if (!choice.chosen)
        return; // Esc, or a click elsewhere: the launcher stays, as after its own menu
    if (m_systemCommand) {
        // It stays on (systemCommandRunning): 删除 shows its progress window
        // only after the call returned; the hidden owner window hands the
        // focus back to the launcher when such a dialog closes (ownerProc),
        // and App ends it once the launcher is active again or another
        // program's window took the focus. A command that shows nothing
        // (复制, 固定) would leave it on, keeping the launcher up for a window
        // of ours it should go for (the settings): off once it had its moment.
        // Left inactive by then with the focus elsewhere (nothing handed it
        // back), the launcher goes, as for a click elsewhere.
        QTimer::singleShot(3000, this, [this] {
            if (!m_window || !m_systemCommand)
                return;
            if (m_window->isActive()) {
                m_systemCommand = false;
                return;
            }
            DWORD pid = 0;
            ::GetWindowThreadProcessId(::GetForegroundWindow(), &pid);
            if (m_window->isVisible() && pid != ::GetCurrentProcessId()) {
                m_systemCommand = false;
                emit dismissRequested();
            }
        });
    }
    // What Win顺's own menu says for the like of it. Should the shell have
    // given no menu for the selection together (items of several folders
    // have one too, GitHub #464: this is its failing), the menu was the
    // clicked item's alone, and a command that stays here says so.
    if (choice.singleFallback && paths.size() > 1) {
        if (shellcontext::keepsLauncher(choice.verb))
            flash(tr("Windows 没能给出选中这几项共用的菜单，这次只处理了当前这一项"), std::chrono::seconds(4));
    } else if (choice.verb == L"copy") {
        flash(paths.size() == 1 ? tr("已复制，可在资源管理器中粘贴")
                                : tr("已复制 %Ln 项，可在资源管理器中粘贴", nullptr, static_cast<int>(paths.size())));
    } else if (choice.verb == L"cut") {
        flash(tr("已剪切，可在资源管理器中粘贴"));
    } else if (choice.verb == L"copyaspath") {
        flash(paths.size() == 1 ? tr("已复制路径") : tr("已复制 %Ln 个路径", nullptr, static_cast<int>(paths.size())));
    }
    forgetGone(choice.singleFallback && !paths.isEmpty() ? QStringList {paths.first()} : paths, 0);
}

void Launcher::forgetGone(const QStringList& paths, int attempt)
{
    for (const QString& path : paths) {
        if (QFileInfo::exists(path))
            continue;
        if (const SearchResult* row = m_results.at(m_results.indexOf(path)))
            forgetRecycled(*row); // the row and its count, and the history
        else
            m_history->remove(path);
    }
    refreshStatus();
    // The shell may still be at it: a confirmation, a progress window for a
    // big folder; a paste elsewhere comes later still (the index tells then).
    static constexpr int kAgain[] {250, 1500, 4000};
    if (attempt < static_cast<int>(std::size(kAgain)))
        QTimer::singleShot(kAgain[attempt], this, [this, paths, attempt] { forgetGone(paths, attempt + 1); });
}

} // namespace ws
