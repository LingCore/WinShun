#pragma once

#include "AppCatalog.h"
#include "ContentIndex.h"
#include "Crawler.h"
#include "Favorites.h"
#include "LauncherNavigation.h"
#include "ResultModel.h"
#include "RowActions.h"
#include "QueryHistory.h"
#include "PanelColumns.h"
#include "ContentPane.h"
#include "FilePreview.h"
#include "SearchEngine.h"
#include "SearchTypes.h"
#include "TrayPrograms.h"
#include "WebShortcut.h"
#include "WebSuggester.h"

#include <QCache>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QKeySequence>
#include <QPointer>
#include <QRectF>
#include <QSet>
#include <QVariantList>
#include <QTimer>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace ws {

class FilePreview;
class History;
class IndexService;
class ShortcutCapture;
class Switches;
class SystemCatalog;
namespace plugin {
class Host;
class Merge;
struct DetailsAnswer;
struct Effect;
struct Item;
struct Open;
}
namespace share {
enum class Reach : std::uint8_t; // ShareReach.h
}

// The view-model behind the search window: query and scope in, results and
// status out, plus the actions on a result (open, reveal, copy, ...).
class Launcher : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
    Q_PROPERTY(Scope scope READ scope WRITE chooseScope NOTIFY scopeChanged FINAL)
    Q_PROPERTY(bool mergeFileScope READ mergeFileScope NOTIFY scopeChanged FINAL)
    // 程序 is among the tabs: asked for in the settings (GitHub #296), and the
    // window is the box (the panel and a file dialog's bar have no grid).
    Q_PROPERTY(bool appsTab READ appsTab NOTIFY scopeChanged FINAL)
    Q_PROPERTY(QStringList queryHistory READ queryHistory NOTIFY queryHistoryChanged FINAL)
    Q_PROPERTY(bool queryHistoryEnabled READ queryHistoryEnabled NOTIFY historyChanged FINAL)
    Q_PROPERTY(QString historyKeys READ historyKeys NOTIFY historyChanged FINAL)
    // Settings::queryHistoryHover (GitHub #686).
    Q_PROPERTY(bool historyHover READ historyHover NOTIFY historyChanged FINAL)
    Q_PROPERTY(QString logoRightClick READ logoRightClick NOTIFY logoRightClickChanged FINAL)
    // The Logo at the search box's left end (Settings::searchLogo, GitHub #433).
    Q_PROPERTY(bool searchLogo READ searchLogo NOTIFY searchLogoChanged FINAL)
    // A row's shortcut being recorded (beginHotkey).
    Q_PROPERTY(bool recordingHotkey READ recordingHotkey WRITE setRecordingHotkey NOTIFY recordingHotkeyChanged FINAL)
    Q_PROPERTY(ws::ResultModel* results READ results CONSTANT FINAL)
    // A menu is open on a row (Main.qml): the list is not refreshed by itself
    // under it (自动刷新结果).
    Q_PROPERTY(bool rowsHeld MEMBER m_rowsHeld FINAL)
    // The pointer is on the list (Main.qml): the rows are being read or aimed
    // at, so they stay as they are too, and the footer says when files
    // changed meanwhile (自动刷新结果).
    Q_PROPERTY(bool pointerOnRows READ pointerOnRows WRITE setPointerOnRows FINAL)
    // Settings::favoriteTiles: with nothing typed in 全部, the favorites'
    // rows are the first tileRows rows, drawn as tiles over the list
    // (Main.qml), which leaves them out; favoriteTiles holds their copies.
    Q_PROPERTY(ws::ResultModel* favoriteTiles READ favoriteTiles CONSTANT FINAL)
    Q_PROPERTY(bool favoriteTilesOn READ favoriteTilesOn NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool favoriteIconsOnly READ favoriteIconsOnly NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool favoritesOnStart READ favoritesOnStart NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(int tileRows READ tileRows NOTIFY tileRowsChanged FINAL)
    // How many lines of those tiles show at once (Settings::favoriteTileLines).
    Q_PROPERTY(int favoriteTileLines READ favoriteTileLines NOTIFY resultOptionsChanged FINAL)
    // Single-level favorite groups for the empty-query view: empty when the
    // user has not created any groups (zero visual footprint).
    Q_PROPERTY(QVariantList favoriteGroups READ favoriteGroups NOTIFY favoriteGroupsChanged FINAL)
    Q_PROPERTY(QString favoriteGroup READ favoriteGroup WRITE setFavoriteGroup NOTIFY favoriteGroupChanged FINAL)
    // Favorite groups scoped to apps (for 应用 › 收藏), synced with the same Favorites data.
    Q_PROPERTY(QVariantList appFavoriteGroups READ appFavoriteGroups NOTIFY favoriteGroupsChanged FINAL)
    Q_PROPERTY(QString appFavoriteGroup READ appFavoriteGroup WRITE setAppFavoriteGroup NOTIFY appFavoriteGroupChanged FINAL)
    Q_PROPERTY(QString ungroupedFavoriteKey READ ungroupedFavoriteKey CONSTANT FINAL)
    Q_PROPERTY(ws::PanelColumns* panelColumns READ panelColumns CONSTANT FINAL)
    Q_PROPERTY(ws::ContentPane* contentPane READ contentPane CONSTANT FINAL)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged FINAL)
    // The word that goes with the status when it can be acted on (the footer's
    // link, takeStatusAction): 启用 after the expand hint, 暂停 / 继续 for the
    // list that refreshes by itself; empty for every other message.
    Q_PROPERTY(QString statusActionText READ statusActionText NOTIFY statusChanged FINAL)
    // The sign of a line to run typed alone (">", core/RunLine.h): an empty
    // list then says what to type, not that nothing was found.
    Q_PROPERTY(bool runPrompt READ runPrompt NOTIFY statusChanged FINAL)
    // Short label of the working folder for the current run line (empty when
    // commands run in the user's home folder).
    Q_PROPERTY(QString runFolder READ runFolder NOTIFY statusChanged FINAL)
    // A line to run is typed, the sign alone too: the type strip, which
    // narrows files, has nothing to narrow.
    Q_PROPERTY(bool runTyped READ runTyped NOTIFY statusChanged FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged FINAL)
    // Scrolled to the end, there is more to list (loadMore()): names beyond
    // those listed, a content scan stopped at its limit, more files written
    // lately.
    Q_PROPERTY(bool moreAvailable READ moreAvailable NOTIFY statusChanged FINAL)
    // What the search behind the rows passed over, once it is done, each with
    // a one-off action that searches it for this query alone (nothing is
    // saved): [{kind, text, action, running}], for the rows after the last
    // result (or the lines under 没有找到). Files over the size limit (kind
    // "large"), in 内容 the files in system and program folders ("system")
    // and the text of kinds not listed ("types"), and a drive the index
    // leaves out ("drive:E:": a removable one; with nothing found, one of the
    // computer's own disks too). While one runs, it alone, with how far it is
    // and 停止 (searchLeftOut, stopLeftOut).
    Q_PROPERTY(QVariantList leftOutHints READ leftOutHints NOTIFY statusChanged FINAL)
    // The rows are guesses, not what was typed (SearchResult::approximate;
    // approximationOf): the note over them, in two parts so that Main.qml can
    // put a colour under the first, the answer ("没找到"), and leave the rest
    // plain ("叫“年度报高”的，下面是读音相近的："); both empty otherwise.
    // approximateHeading is the two together, for a screen reader and for
    // "is there one".
    Q_PROPERTY(QString approximateHeading READ approximateHeading NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString approximateLead READ approximateLead NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString approximateRest READ approximateRest NOTIFY statusChanged FINAL)
    // How far the content scan is, 0–1 (the footer's divider fills); -1 while
    // that is not known (busy: the divider shows work going on).
    Q_PROPERTY(qreal progress READ progress NOTIFY statusChanged FINAL)
    Q_PROPERTY(bool searching READ searching NOTIFY statusChanged FINAL)
    // Opened by a key typed in a file manager, which has yet to arrive
    // (awaitTyping): nothing is listed, and nothing is "not found" either.
    Q_PROPERTY(bool typingAwaited READ typingAwaited NOTIFY typingAwaitedChanged FINAL)
    Q_PROPERTY(bool stale READ stale NOTIFY statusChanged FINAL)
    Q_PROPERTY(QString pluginPlaceholder READ pluginPlaceholder NOTIFY pluginPlaceholderChanged FINAL)
    Q_PROPERTY(QString placeholder READ placeholder NOTIFY scopeChanged FINAL)
    Q_PROPERTY(QString contentFilesLabel READ contentFilesLabel NOTIFY scopeChanged FINAL)
    // File content search is on (Settings::contentSearch): the 内容 tab is there.
    Q_PROPERTY(bool contentEnabled READ contentEnabled NOTIFY scopeChanged FINAL)
    // The content index is built (Settings::contentIndex): the 内容 strip's switch.
    Q_PROPERTY(bool contentIndex READ contentIndex NOTIFY contentIndexChanged FINAL)
    Q_PROPERTY(bool searchesContent READ searchesContent NOTIFY statusChanged FINAL)
    // History is kept and has something in it (the footer's clear button).
    Q_PROPERTY(bool canClearHistory READ canClearHistory NOTIFY historyChanged FINAL)
    // The row of apps for the launcher over the taskbar with nothing typed:
    // for each {name, icon}. Which apps, homeApps says (Settings::homeApps;
    // the row's own menu changes it, homeMenuItems): those opened most (read
    // again each time it is shown; none while history is not kept), the
    // user's favorite apps in the favorites' order, or none at all.
    Q_PROPERTY(QVariantList frequentApps READ frequentApps NOTIFY frequentAppsChanged FINAL)
    Q_PROPERTY(HomeApps homeApps READ homeApps WRITE setHomeApps NOTIFY homeAppsChanged FINAL)
    // 程序 (GitHub #296): the apps as a grid of icons, the strip under the box
    // choosing which: those opened most, the favorites among them (in the
    // favorites' order), or all the Start menu lists, by name. Each with how
    // many it has (appCounts: in the order of AppsView). Words typed narrow
    // the ones chosen, matched as 全部 matches apps.
    Q_PROPERTY(AppsView appsView READ appsView WRITE setAppsView NOTIFY appsViewChanged FINAL)
    Q_PROPERTY(QList<int> appCounts READ appCounts NOTIFY appCountsChanged FINAL)
    // A–Z / # index buckets for 应用 › 全部 (empty while filtering or when few apps): [{letter, index, count}].
    Q_PROPERTY(QVariantList appLetters READ appLetters NOTIFY appLettersChanged FINAL)
    // What the grid draws: copies of 应用's rows. They stay while another
    // scope is on, so its tiles are there to come back to. rowsAreApps: the
    // rows in `results` are 应用's, so it is the grid that shows them and the
    // list (Main.qml) has none. Not the scope: after 应用 its tiles stay in
    // sight until the next scope's rows are in, as any rows do.
    Q_PROPERTY(ws::ResultModel* appTiles READ appTiles CONSTANT FINAL)
    Q_PROPERTY(bool rowsAreApps READ rowsAreApps NOTIFY rowsAreAppsChanged FINAL)
    // Files and folders, and content matches: best match first, or by when
    // last written (the footer's switch, Ctrl+S). 全部 keeps its apps,
    // places and web shortcuts first.
    Q_PROPERTY(Sort sort READ sort WRITE setSort NOTIFY sortChanged FINAL)
    // With nothing typed: what was opened last, or the files written last
    // (the footer's switch there, Ctrl+S).
    Q_PROPERTY(StartList startList READ startList WRITE setStartList NOTIFY startListChanged FINAL)
    // The files written last are those of chosen folders alone (Settings::newestFolders).
    Q_PROPERTY(bool newestInFolders READ newestInFolders NOTIFY newestFoldersChanged FINAL)
    // Rows say when each file or folder was last written.
    Q_PROPERTY(bool showModified READ showModified NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool showFileSize READ showFileSize NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString folderKeyword READ folderKeyword NOTIFY fileTypesChanged FINAL)
    // Where 文件夹 stands among the kinds in the strip (Settings::folderChipAt).
    Q_PROPERTY(int folderChipAt READ folderChipAt NOTIFY fileTypesChanged FINAL)
    // A click on a row only selects it; a double click (or Enter) opens it
    // (Settings::doubleClickToOpen, GitHub #44).
    Q_PROPERTY(bool doubleClickToOpen READ doubleClickToOpen NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool defaultSystemMenu READ defaultSystemMenu NOTIFY resultOptionsChanged FINAL)
    // With it, the click shows the row's preview too (Settings::clickPreviews).
    Q_PROPERTY(bool clickPreviews READ clickPreviews NOTIFY resultOptionsChanged FINAL)
    // The modifier that opens the nth row shown with a digit: "ctrl", "alt",
    // or "" for none (Settings::numberKeys).
    Q_PROPERTY(QString numberKeys READ numberKeys NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString numberHints READ numberHints NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool letterJump READ letterJump NOTIFY resultOptionsChanged FINAL) // Settings::letterJump
    Q_PROPERTY(bool letterJumpOnOpen READ letterJumpOnOpen NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(int letterJumpOnOpenDelayMs READ letterJumpOnOpenDelayMs NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString letterJumpKey READ letterJumpKey NOTIFY resultOptionsChanged FINAL) // auto | ctrl | alt | shift
    Q_PROPERTY(QString letterJumpKeys READ letterJumpKeys NOTIFY resultOptionsChanged FINAL)
    // A row's buttons: which show, in which order (the settings, rowactions::kKnown).
    Q_PROPERTY(QStringList rowActions READ rowActions NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool shortcutHelp READ shortcutHelp NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool footerHints READ footerHints NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(bool pureSearch READ pureSearch NOTIFY resultOptionsChanged FINAL)
    // A newer Win顺 to tell of in the footer ("" none): the tray's badge and
    // notice are not seen with the icon off or folded away, the footer is.
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateVersionChanged FINAL)
    // The scopes as one key in place of the tabs (the settings, GitHub #185).
    Q_PROPERTY(bool scopeButton READ scopeButton NOTIFY resultOptionsChanged FINAL)
    // The most rows the search box shows before its list scrolls (Settings::maxRows).
    Q_PROPERTY(int maxRows READ maxRows NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString previewHotkey READ previewHotkey NOTIFY resultOptionsChanged FINAL)
    // A second key for Enter on a result (Settings::openHotkey); "" for none.
    Q_PROPERTY(QString openHotkey READ openHotkey NOTIFY resultOptionsChanged FINAL)
    Q_PROPERTY(QString revealHotkey READ revealHotkey NOTIFY resultOptionsChanged FINAL)
    // Bits 1 << n of the digits n left to one of Win顺's own shortcuts
    // (App::ownNumberDigits): their rows show the chord struck through.
    Q_PROPERTY(int numberKeysLeft READ numberKeysLeft NOTIFY resultOptionsChanged FINAL)
    // Opened over Win顺's search box on the taskbar (taskbar::SearchBox):
    // what is typed shows there, its own field is out of sight (SearchBar.qml
    // reports the field, the app draws it in the box).
    Q_PROPERTY(bool inTaskbarBox READ inTaskbarBox NOTIFY inTaskbarBoxChanged FINAL)
    // Windows refused it the front, its keys come through a hook while the
    // window in front keeps the focus (App's launcher routing, GitHub #203):
    // typed into without the focus, its field shows the caret all the same.
    Q_PROPERTY(bool keysRouted READ keysRouted NOTIFY keysRoutedChanged FINAL)
    // The row the keyboard is on (Main.qml's), -1 for none: content matches
    // coming in are placed by how well they match, but only below it.
    Q_PROPERTY(int currentRow READ currentRow WRITE setCurrentRow NOTIFY currentRowChanged FINAL)
    // The pointer's row while the keys are for it, -1 otherwise (pointRow).
    Q_PROPERTY(int pointedRow READ pointedRow NOTIFY pointedRowChanged FINAL)
    // The footer's key hints for the row the keyboard is on: what Enter
    // does ("打开", a plugin action's name; empty for a row Enter does
    // nothing on), what the second key does with its name ("Ctrl+Enter" /
    // "打开位置"; empty when the row has no location or second action),
    // and what Tab does ("切换范围", "补全"; empty when nothing), with the
    // keys it is written with in that place ("Tab"; on the volume's row
    // "Alt+←→" / "调音量").
    Q_PROPERTY(QVariantMap keyHints READ keyHints NOTIFY keyHintsChanged FINAL)
    // 文件 narrowed to a kind of file, as the strip under the search box
    // shows it: its index in fileTypes, or -1 for any (不限; 文件夹 is the
    // scope Folders). Kept while in another scope: 文件 comes back as it
    // was left, 文件夹 too (fileChoice, remembered between runs).
    Q_PROPERTY(int fileType READ fileType NOTIFY fileTypeChanged FINAL)
    Q_PROPERTY(QList<int> selectedFileTypes READ selectedFileTypes NOTIFY fileTypeChanged FINAL)
    // 内容 narrowed to kinds of file (GitHub #447: the words in pictures
    // only): their indexes in fileTypes, empty for any. Chosen with the same
    // toggleFileType / chooseFileType while in 内容, which then stays 内容;
    // kept apart from 文件's kind and, like the folder chosen, while the app
    // runs. Shown as chips of 内容's strip (folderChips) and in the placeholder.
    Q_PROPERTY(QList<int> contentFileTypes READ contentFileTypes NOTIFY fileTypeChanged FINAL)
    Q_PROPERTY(QString queryError READ queryError NOTIFY queryErrorChanged FINAL)
    Q_PROPERTY(bool gallery READ gallery WRITE setGallery NOTIFY galleryChanged FINAL)
    Q_PROPERTY(int thumbnailSize READ thumbnailSize WRITE setThumbnailSize NOTIFY galleryChanged FINAL)
    // The kinds as the settings have them: [{name, extensions: "jpg png …"}].
    Q_PROPERTY(QVariantList fileTypes READ fileTypes NOTIFY fileTypesChanged FINAL)
    // How many of what is typed each of the strip's chips would list, whatever
    // kind is chosen now: [all, folders, then one for each of fileTypes]. Empty:
    // no numbers (nothing typed, not counted yet, or switched off: setTypeCounts).
    Q_PROPERTY(QVariantList fileTypeCounts READ fileTypeCounts NOTIFY fileTypeCountsChanged FINAL)
    // Plugins (plugin::Host, the plugin design §4.1): a keyword typed first
    // ("kill note") gives the list to that command. The keyword as typed,
    // empty otherwise; the command's title and icon for the chip in the
    // scope tabs; its hint, shown after the keyword while nothing follows it.
    Q_PROPERTY(QString pluginKeyword READ pluginKeyword NOTIFY pluginChanged FINAL)
    Q_PROPERTY(QString keywordWords READ keywordWords NOTIFY pluginChanged FINAL)
    Q_PROPERTY(QString pluginLabel READ pluginLabel NOTIFY pluginChanged FINAL)
    Q_PROPERTY(QString pluginIcon READ pluginIcon NOTIFY pluginChanged FINAL)
    Q_PROPERTY(QString pluginHint READ pluginHint NOTIFY pluginChanged FINAL)
    // In keyword mode, once the plugin takes a while: "正在等 结束进程…" (or
    // what it says it is doing); empty before that and otherwise.
    Q_PROPERTY(QString pluginWaiting READ pluginWaiting NOTIFY statusChanged FINAL)
    // The screenshot history's keyword mode (jt, setScreenshots): Delete
    // removes the row, Ctrl+Z puts it back (Main.qml).
    Q_PROPERTY(bool screenshotMode READ screenshotMode NOTIFY pluginChanged FINAL)
    Q_PROPERTY(QString screenshotEmptyReason READ screenshotEmptyReason NOTIFY pluginChanged FINAL)
    // Its user keeps favorites (Favorites): listed first with nothing typed.
    Q_PROPERTY(bool hasFavorites READ hasFavorites NOTIFY favoritesChanged FINAL)
    // 内容 in some folders, as the strip under the search box shows it (in
    // place of the kinds of 文件): [{type, name, tip, dot}], `type` the key
    // chooseFolderChip takes. With a folder named among the words ("报告
    // abc/"): every folder so named ("所有 abc · 3"), then each of them;
    // otherwise 不限, the favorite folders, the folder chosen. folderChip:
    // the current one's key. folderHint: a few words after them, how to
    // name one.
    Q_PROPERTY(QVariantList folderChips READ folderChips NOTIFY folderChipsChanged FINAL)
    Q_PROPERTY(QString folderChip READ folderChip NOTIFY folderChipsChanged FINAL)
    Q_PROPERTY(QString folderHint READ folderHint NOTIFY folderChipsChanged FINAL)
    // 内容: the words looked for, without the folders named among them, and
    // where it looks ("abc", "D:\Projects"; empty: everywhere), for the
    // empty state; whereMissing: that place is not in the index (or on a share).
    Q_PROPERTY(QString contentWords READ contentWords NOTIFY folderChipsChanged FINAL)
    Q_PROPERTY(QString contentWhere READ contentWhere NOTIFY folderChipsChanged FINAL)
    Q_PROPERTY(QString whereMissing READ whereMissing NOTIFY folderChipsChanged FINAL)
    // The search panel (the forum's #209, Listary's): the same window grown
    // into a panel, filters down its left and the rows in columns (Main.qml,
    // Panel.qml), on Ctrl+E or the button at the box's corner, and back the
    // same way. The app sizes the window (App::setPanel) and then says so
    // here; togglePanel() asks it to.
    Q_PROPERTY(bool panel READ panel NOTIFY panelChanged FINAL)
    Q_PROPERTY(bool panelPreviewOpen READ panelPreviewOpen NOTIFY panelPreviewChanged FINAL)
    Q_PROPERTY(bool panelSidebarVisible READ panelSidebarVisible WRITE setPanelSidebarVisible NOTIFY panelSidebarVisibleChanged FINAL)
    // The panel's filters as a strip over the rows, not the list down the left (Panel/FiltersOnTop).
    Q_PROPERTY(bool panelFiltersOnTop READ panelFiltersOnTop WRITE setPanelFiltersOnTop NOTIFY panelFiltersOnTopChanged FINAL)
    // Pinned (Ctrl+T, the pin at the box's corner; linux.do #157): it stays
    // up when it loses the focus or a result is opened, until Esc (or double
    // Ctrl while it is in front) hides it. Kept while hidden, until turned
    // off or the program restarts. The app does the rest (AppIndex.cpp).
    Q_PROPERTY(bool pinned READ pinned WRITE setPinned NOTIFY pinnedChanged FINAL)
    // Fading out (App::hideLauncher): tooltips and menus dismiss at once.
    Q_PROPERTY(bool closing READ closing NOTIFY closingChanged FINAL)
    // First-open floating prompt above the search box inviting the user to switch
    // to the full warm Christmas / Spring Festival UI theme for this season.
    Q_PROPERTY(bool seasonalPromptPending READ seasonalPromptPending NOTIFY seasonalPromptChanged FINAL)
    // Regex mode (Ctrl+R, as Everything's): every word typed is a regular
    // expression on names (parseQuery's regexTerms), in 全部 and 文件; 内容
    // is as ever. Kept in the settings (regexModeChanged).
    Q_PROPERTY(bool regexMode READ regexMode WRITE setRegexMode NOTIFY regexModeChanged FINAL)
    // Independent FZF subsequence matching policy: "off" | "fallback" | "on".
    // Kept in the settings (fuzzyModeChanged).
    Q_PROPERTY(QString fuzzyMode READ fuzzyMode WRITE setFuzzyMode NOTIFY fuzzyModeChanged FINAL)
    // Its filters, applied in the panel alone (the box is the plain quick
    // search): when written (dateChoice: 0 不限, 1 今天, 2 最近 7 天, 3 最近
    // 30 天, 4 今年, 5 自定义 with dateFrom and dateTo as "yyyy-MM-dd", either
    // blank for no bound), how large (sizeChoice: 0 不限, 1 under 1 MB, 2
    // 1–100 MB, 3 100 MB–1 GB, 4 over 1 GB, 5 自定义 with sizeMin and
    // sizeMax in MB, blank for no bound), where (folderFilter: a folder's
    // full path, or empty for anywhere; 内容 looks there too). A bound on
    // the time or the size leaves out apps and places, and what has none.
    Q_PROPERTY(int dateChoice READ dateChoice NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString dateFrom READ dateFrom NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString dateTo READ dateTo NOTIFY filtersChanged FINAL)
    Q_PROPERTY(int sizeChoice READ sizeChoice NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString sizeMin READ sizeMin NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString sizeMax READ sizeMax NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString folderFilter READ folderFilter NOTIFY filtersChanged FINAL)
    // 名称 (GitHub #457): what the name begins with, ends with, must or must not
    // have, each typed in a box of its own for those who do not know the
    // syntax (nameCondition, Query.h: a condition as a quick filter's).
    Q_PROPERTY(QString nameStarts READ nameStarts NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString nameEnds READ nameEnds NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString nameContains READ nameContains NOTIFY filtersChanged FINAL)
    Q_PROPERTY(QString nameLacks READ nameLacks NOTIFY filtersChanged FINAL)
    Q_PROPERTY(bool nameFilterSet READ nameFilterSet NOTIFY filtersChanged FINAL)
    Q_PROPERTY(bool filtersActive READ filtersActive NOTIFY filtersChanged FINAL)
    // The quick filters (Settings' [QuickFilters]: a query saved under a
    // name, as Everything's filters), a chip each in the side bar:
    // [{name, query, keyword}], and the names of those on (activeQuickFilters: apart,
    // so that a click leaves the chips as they are). Those on narrow whatever is typed, names and the
    // files a content search reads, every one of them (never one or
    // another); with the other filters they count as active and are
    // cleared (clearFilters, and as the launcher is put away).
    Q_PROPERTY(QVariantList quickFilters READ quickFilters NOTIFY quickFiltersChanged FINAL)
    Q_PROPERTY(QStringList activeQuickFilters READ activeQuickFilters NOTIFY filtersChanged FINAL)
    // The favorite folders (Favorites), for 位置: [{name, path}].
    Q_PROPERTY(QVariantList favoriteFolders READ favoriteFolders NOTIFY favoritesChanged FINAL)
    // The panel's order: a column (ws::SortKey: 0 as ranked, 1 name, 2 path,
    // 3 size, 4 modified) and its direction (sortBy).
    Q_PROPERTY(int panelSortKey READ panelSortKey NOTIFY panelSortChanged FINAL)
    Q_PROPERTY(bool panelSortDescending READ panelSortDescending NOTIFY panelSortChanged FINAL)
    // The same as one of the footer's sorts (Sort), which order the big
    // pictures: they have no column headers (GitHub #483). -1: an order only
    // a header gives (names from z to a, by when made).
    Q_PROPERTY(int panelSortChoice READ panelSortChoice NOTIFY panelSortChanged FINAL)
    // True when the panel has a saved or non-default column sort (enables 恢复默认排序).
    Q_PROPERTY(bool panelSortCustom READ panelSortCustom NOTIFY panelSortChanged FINAL)
    // How many files and folders the last name search found in all (the
    // panel's footer says so); 0 while not known.
    Q_PROPERTY(int totalMatches READ totalMatches NOTIFY statusChanged FINAL)
    // Typed in a folder's window (setTypingFolder, GitHub #110): that
    // folder's name ("work", "D:"), while the box still starts with it; empty
    // otherwise. typingFolderOnly: only that folder is searched this time
    // (FolderTyping, or switchTypingFolder); else what is in it comes first,
    // then the rest, under a caption (ResultModel::elsewhereRow).
    Q_PROPERTY(QString typingFolder READ typingFolder NOTIFY typingFolderChanged FINAL)
    Q_PROPERTY(QString typingPrefix READ typingPrefix NOTIFY typingFolderChanged FINAL)
    Q_PROPERTY(bool folderSearch READ folderSearch NOTIFY folderSearchChanged FINAL)
    Q_PROPERTY(bool typingFolderOnly READ typingFolderOnly NOTIFY typingFolderChanged FINAL)
    // With typingFolderOnly: not its subfolders either (GitHub #182).
    Q_PROPERTY(bool typingFolderLevel READ typingFolderLevel NOTIFY typingFolderChanged FINAL)

public:
    // As ws::Scope. 文件夹 is shown within 文件, as a chip of its strip
    // (chooseFileType): Tab goes 全部, 文件, 内容 (cycleScope; Shift+Tab back), Ctrl+Tab
    // through the strip under the box (cycleFileType, cycleFolderChip).
    // Apps (应用) is the launcher's own: the last tab when the settings
    // ask for it (appsTab), its rows the installed apps and nothing else.
    enum Scope { All, Files, Content, Folders, Apps };
    Q_ENUM(Scope)
    enum AppsView { FrequentApps, FavoriteApps, AllApps, RunningApps };
    Q_ENUM(AppsView)
    // Alternate: Shift+Enter, a plugin row's third action (Open elsewhere).
    // FavoriteFolder: the folder a file is in into the favorites.
    // EditFavorite: the settings' 收藏夹 page, at the row's favorite.
    // OpenTerminal / OpenTerminalAdmin: the terminal chosen (setTerminal) in a
    // folder, or in the folder a file is in (as administrator for OpenTerminalAdmin, GitHub #425).
    // PluginAction + n: the nth of a plugin row's actions (its context menu).
    // PluginFileAction + n: the nth of the plugins' `files` commands for a
    // file's or folder's row, or the selection (Catalog::fileCommands; #113).
    enum Action {
        Open,
        Reveal,
        RunAsAdmin,
        CopyPath,
        CopyName,
        CopyItem,
        Recycle,
        ForgetRecent,
        EditWebShortcuts,
        Alternate,
        AddFavorite,
        RemoveFavorite,
        FavoriteFolder,
        EditFavorite,
        OpenTerminal,
        OpenTerminalAdmin,
        SearchInFolder, // 内容 in a folder's row (the strip shows it chosen)
        SystemMenu, // the shell's own menu for the row (更多选项 in Win顺's; see showSystemMenu)
        Preview, // the file or folder in a preview (Alt+P, togglePreview)
        PinPicture, // 贴到屏幕: a picture file's row, a screenshot's (pinRequested)
        RemoveScreenshot, // 从历史删除: a screenshot's row (Delete)
        SwitchOn, // a system switch's row, set on / off (the menu's two entries; Enter is the row's own)
        SwitchOff,
        EditPicture, // 编辑: a screenshot's row (Shift+Enter) or a picture file's, in the editing window
        BrowseFolder, // list a folder in Win顺, then keep typing to search there
        Rename, // 重命名: a file's or folder's row, in place (F2; Main.qml opens the box, see beginRename)
        RunAsUser, // 以普通权限运行: a row whose Enter runs as administrator (adminRemembered); Open from then on
        CopyText, // 复制文字: a plugin's text (`copy`) for its row that stands for a file, whose Ctrl+C copies that (#448)
        SetAlias, // 设置别名: an app's row (F2 too), or a program file's, named anew in Win顺 only (#505; Main.qml's box)
        CutItem, // 剪切: a file's or folder's row, or the rows picked (Ctrl+X): moved to where they are pasted
        PasteInto, // 粘贴: the files on the clipboard into a folder's row, by Windows' own paste
        OpenWithProgram,
        SetHotkey, // 设置全局快捷键: its keys recorded over the row (GitHub #678; Main.qml's box, beginHotkey)
        ExcludeFolder, // 不再搜索此文件夹: a file's or folder's row; the app adds the folder to the excluded ones (excludeFolderRequested)
        HideFrequentApp, // 不在常用应用里显示: an app in 应用 › 常用 (adds to m_homeHidden, same as the home row)
        CloseWindow, // 关闭窗口: an open window in 应用 › 运行 (WM_CLOSE)
        Properties, // 属性: Windows' Properties sheet for files, folders, or an app's target (Alt+Enter)
        RevealLocation, // The extra key is for file locations only, never a plugin's second action (#937).
        PluginAction = 100,
        PluginFileAction = 200
    };
    Q_ENUM(Action)
    // The first three as ws::RankBy and ws::StartList; the rest are a
    // ws::SortOrder over the names (#44), the content matches staying as ranked.
    // MostOpened: by how many times each was opened from Win顺 (History's
    // count, no fading with time), the rest as best matched (showRows).
    enum Sort { BestMatch, NewestFirst, OldestFirst, ByName, ByFolder, ByType, LargestFirst, SmallestFirst, MostOpened };
    Q_ENUM(Sort)
    enum StartList { RecentlyOpened, RecentlyModified, NoStartList }; // none: only the favorites
    Q_ENUM(StartList)
    enum HomeApps { FrequentHome, FavoriteHome, NoHome }; // Settings::homeApps: frequent | favorites | none
    Q_ENUM(HomeApps)
    // What the menu of the row of apps offers (homeMenuItems, triggerHomeMenu).
    enum HomeAction { HomeOpen, HomeHide,HomeUnfavorite, HomeShowFrequent, HomeShowFavorites, HomeShowNone, HomeSettings, HomeHotkey };
    Q_ENUM(HomeAction)

    Launcher(IndexService* index, AppCatalog* apps, SystemCatalog* places, SearchEngine* engine, History* history,
        QObject* parent = nullptr);
    ~Launcher() override;

    // The plugins (may be none): every query goes to them too (全部).
    void setPluginHost(plugin::Host* host);
    QString pluginKeyword() const;
    QString keywordWords() const;
    QString pluginLabel() const;
    QString pluginIcon() const;
    QString pluginHint() const;
    QString pluginWaiting() const;
    // Esc in keyword mode: the words after the keyword go, the keyword
    // stays (true); nothing to clear: false, and Esc closes the window.
    Q_INVOKABLE bool clearToKeyword();
    // Tab: the row's autocomplete into the box, if it has one; outside
    // keyword mode else the hint row offering a keyword, wherever it is
    // ("uu" → "uuid "; completionRow()). Optionally browses a selected
    // favorite folder in 全部; steps into a folder the user chose, or one
    // completing the path typed (GitHub #361, stepsInto). False leaves Tab
    // for scope switching.
    Q_INVOKABLE bool autocomplete(int row);
    // GitHub #361. The keys (or a click) put the keyboard on `row`: the user
    // chose it, and Tab steps into it if it is a folder. The row a list
    // starts on is the list's choice, not the user's: Tab stays the scopes'.
    Q_INVOKABLE void chooseRow(int row);
    // Ctrl+Backspace on a path: a level up, as in Explorer's address bar. A
    // name being typed goes first; then, from a folder Tab stepped into, back
    // to the words, the scope and the row Tab was pressed on; else to the
    // folder above, on the row of the one left. False: no path (or a root),
    // and the key edits the text as ever.
    Q_INVOKABLE bool stepOut();
    Q_INVOKABLE void leaveKeyword(); // the chip clicked: the box is emptied
    // Shift+Tab in keyword mode (GitHub #411): the keyword and the words after
    // it looked for as names instead, the keyword in quotes ("disk" ???), so
    // it opens no plugin. The same for a keyword typed alone whose row leads
    // the list (keywordAlone, GitHub #479). False when neither is there.
    Q_INVOKABLE bool searchKeywordAsWords();

    // The screenshot history: the clipboard history's pictures Win顺's
    // capture took (ClipFilter::screenshots), listed after its keyword ("jt ")
    // as a plugin's keyword lists a command's rows. App's, through these.
    struct Screenshot {
        qint64 id = 0; // the clipboard entry
        QString imagePath;
        QString ocr; // the words read in it
        int width = 0;
        int height = 0;
        qint64 created = 0; // ms since the epoch: when it was taken
    };
    struct ScreenshotHooks {
        std::function<std::vector<Screenshot>(const QString& words)> list; // newest first, words in the OCR
        std::function<void(qint64 id)> paste; // Enter: copied, and pasted where the launcher was opened over
        std::function<void(qint64 id)> copy; // Ctrl+C
        std::function<void(qint64 id)> edit; // Shift+Enter: in the editing window
        std::function<void(qint64 id)> remove; // Delete
        std::function<bool()> undo; // Ctrl+Z: false when there is nothing to put back
        std::function<QString()> emptyReason; // "clipboardOff", "paused", "screenshotsOff", or empty
    };
    // `keyword` empty: no keyword (the capture off, or the word another's).
    void setScreenshots(const QString& keyword, ScreenshotHooks hooks);
    // Whether a plugin pins and edits pictures (App::picturePlugin): 贴到屏幕
    // and 编辑 on pictures only then.
    void setPictureVerbs(bool pin, bool edit) { m_pictureVerbs = {pin, edit}; }
    QString screenshotKeyword() const { return m_shotKeyword; }
    bool screenshotMode() const;
    QString screenshotEmptyReason() const;
    void refreshScreenshots(); // the history changed: listed again while shown
    Q_INVOKABLE bool undoScreenshotRemoval(); // Ctrl+Z in screenshotMode

    QString query() const { return m_query; }
    void setQuery(const QString& query);
    // A plugin favorite chosen outside the list (the folder menu), its row as
    // plugin::fillFavoriteRow made it: done as Enter on that row, what goes
    // wrong told by a notification (unseenNotice: the window is away). One
    // that puts words in the box (a command kept): not done, the words
    // returned for the window to be shown with.
    QString performPluginFavorite(const SearchResult& row);
    // A favorite opened by its own shortcut (GitHub #619), the window
    // perhaps away: as openMenuFavorite, and what goes wrong said by a
    // notification then (unseenNotice), not in a status line nobody sees.
    void openFavoriteAway(const QString& path);
    // A site's row, a web favorite: in the browser chosen, said in the log.
    void openWebPage(const QString& url, bool suggestion = false) const;
    // A favorite folder by its own shortcut: the box in that folder (its
    // path typed), what is newest in it first for as long as the box stays
    // in it. The order its user chose is not changed (chosenSort), and
    // choosing one meanwhile sets this aside, as a quick filter's.
    void browseNewest(const QString& folder);
    // A plugin row's "winshun:plugin/<id>/<command>/<item>" (kPluginCommandLink):
    // that row of another plugin's command done as its Enter is. The plugin
    // not there or off: its card in the settings, or the plugin library at
    // it, where it is installed or turned on. False: no such link.
    bool performPluginLink(const QString& url);
    // The plugin favorites' rows made as their plugins make them now
    // (plugin::fillFavoriteRow); `missing` with no plugins at all.
    void fillPluginFavorites(SearchResults& rows) const;
    Scope scope() const { return m_scope; }
    void setScope(Scope scope);
    // The user's own choice of it (a tab of the strip or of the panel, Tab,
    // a chip that goes with one): setScope, and kept between runs (state.ini
    // Search/Scope, GitHub #263). What only passes sets it without that: a
    // prefix typed, a plugin's row, a folder browsed or searched in.
    void chooseScope(Scope scope);
    // The one kept, once the kinds of file and the settings are known
    // (after setFileChoice): 文件 as it was left there, 全部 where the
    // tabs have no 文件 (mergeFileScope) or 内容 is not searched.
    void restoreScope();
    int currentRow() const { return m_currentRow; }
    void setCurrentRow(int row);
    // The row the keys for a row are for when that is the pointer's and not
    // the keyboard's (Main.qml's takePointerRow), -1 when it is the
    // keyboard's: the file a folder typed in shows as chosen is this row's
    // first (App::followTypingSelection), so what Explorer frames is what
    // Enter takes.
    Q_INVOKABLE void pointRow(int row);
    int pointedRow() const { return m_pointedRow; }
    QVariantMap keyHints() const { return m_keyHints; }
    ResultModel* results() { return &m_results; }
    ResultModel* favoriteTiles() { return &m_tiles; }
    bool favoriteTilesOn() const { return m_favoriteTilesOn; }
    bool favoriteIconsOnly() const { return m_favoriteIconsOnly; }
    bool favoritesOnStart() const { return m_favoritesOnStart; }
    void setFavoriteTiles(bool on, bool iconsOnly = false);
    int favoriteTileLines() const { return m_favoriteTileLines; }
    void setFavoriteTileLines(int lines);
    int tileRows() const { return m_tileRows; }
    QVariantList favoriteGroups() const;
    QString favoriteGroup() const { return m_favoriteGroup; }
    void setFavoriteGroup(const QString& groupId);
    QVariantList appFavoriteGroups() const;
    QString appFavoriteGroup() const { return m_appFavoriteGroup; }
    void setAppFavoriteGroup(const QString& groupId);
    QString ungroupedFavoriteKey() const { return kUngroupedFavoriteFilter.toString(); }
    Q_INVOKABLE bool assignFavoriteGroup(const QString& path, const QString& groupId);
    Q_INVOKABLE void cycleFavoriteGroup(int delta);
    // A tile held and dropped on another's place: the favorites' order
    // changed so (Favorites::move).
    Q_INVOKABLE bool moveFavoriteTile(int from, int to);
    Q_INVOKABLE bool moveAppFavorite(int from, int to);
    QString statusText() const;
    QString statusActionText() const;
    Q_INVOKABLE void takeStatusAction();
    bool pointerOnRows() const { return m_pointerOnRows; }
    void setPointerOnRows(bool on);
    bool runPrompt() const;
    QString runFolder() const;
    bool runTyped() const { return !m_keyword && runLine(); }
    // Active folder of the foreground file manager captured when the launcher
    // opened (GitHub #626): used as the working directory for ">" run lines
    // unless a folder is already named in the query or via folder typing.
    void setContextFolder(const QString& folder);
    void resetContextFolder();
    bool busy() const;
    qreal progress() const;
    bool moreAvailable() const;
    // The list scrolled to its end: the same search again for a page more,
    // what it finds that is not listed yet added after the rows (none of
    // them moves).
    Q_INVOKABLE void loadMore();
    QVariantList leftOutHints() const;
    QString approximateHeading() const;
    QString approximateLead() const;
    QString approximateRest() const;
    // A hint taken up (its kind, as leftOutHints names it): that part
    // searched for this query, and what it holds put among the rows (content
    // matches where they rank; a drive's files after the rows, as found).
    // Not offered again for this query; nothing is written to the settings or
    // the index. stopLeftOut() ends the one running (the rows found stay).
    // A kind may also be a plain action, nothing searched (GitHub #52, only
    // the chosen folders indexed): "folders" the settings' page of them,
    // "folders-dismiss" the note closed for good, "addfolder:<path>" a folder
    // added to them.
    Q_INVOKABLE void searchLeftOut(const QString& kind);
    Q_INVOKABLE void stopLeftOut();
    // Whether only the chosen folders are indexed (`folders`, as IndexService
    // has them; `only`: set), for the notes about what lies outside them
    // (leftOutHints), and whether the user closed the general one for good.
    void setChosenFolders(bool only, const QStringList& folders, bool noteDismissed);
    // Excluded folders/names and selected local drives from Settings, and Win顺's
    // own folders (never indexed, listed or not): used to detect excluded typed
    // paths and offer on-demand excluded-folder search.
    void setExcludedFolders(const QStringList& paths, const QStringList& names, bool everythingCompat,
        const std::optional<QStringList>& selectedDrives = std::nullopt, const OwnFolders& own = {});
    // Explorer's "search here": the folder is typed; one not indexed is
    // walked at once for what is typed after it, as the user named it.
    void noteSearchHere(const QString& folder);
    // Typed in a folder's window (App::typingFolderKnown, GitHub #110): the
    // box starts with `prefix`, the folder and a space ("D:\work\ "). While
    // it still does, the words after it are looked for in that folder first,
    // then everywhere else, as Listary does it; or only there (the setting,
    // setFolderTypingOnly, or switched for this time: switchTypingFolder).
    // Edited, it is a path typed: only that folder, as ever. Empty: none
    // (the window opened for anything else).
    void setTypingFolder(const QString& prefix);
    // Opened by a key typed in a file manager, that key and the ones after
    // it on their way (App): with `text` alone in the box (the folder, or
    // nothing) no rows are listed, the box waits for them. Listed, what is
    // in the folder (seen in the file manager already) or the start list
    // showed for a moment and gave way to what was typed, the box changing
    // size twice (GitHub #234). Until the box says something else, or hides.
    void awaitTyping(const QString& text);
    void setTypingAwaited(bool awaited);
    bool typingAwaited() const { return m_typingAwaited; }
    // FolderTyping: "only" (only the folder and below), "level" (only what
    // lies directly in it), else its rows first and then the rest.
    void setFolderTyping(const QString& how);
    QString typingFolder() const;
    QString typingPrefix() const { return m_typingPrefix; }
    bool folderSearch() const { return m_folderSearch; }
    void setFolderSearch(bool enabled);
    bool typingFolderOnly() const { return !m_typingPrefix.isEmpty() && m_typingOnly; }
    bool typingFolderLevel() const { return typingFolderOnly() && m_typingLevel; }
    // Ctrl+Shift+D: this time the next of: its rows first and then the rest,
    // only the folder typed in (and below), only its own level (not the
    // setting). False when the box is not for a folder typed in (nothing to
    // switch).
    Q_INVOKABLE bool switchTypingFolder();
    // The caption's and the hints' links: straight to one of them.
    enum class TypingScope : std::uint8_t { Everywhere, Folder, Level };
    bool setTypingScope(TypingScope scope);
    // How long the name search behind the rows shown took (--dump, for tests).
    qint64 elapsedUs() const noexcept { return m_elapsedUs; }
    // More results for the query are on the way. Not while quietly
    // refreshing results that were already complete, nor for a hint's
    // one-off search (searchLeftOut): the rows are the query's, and the hint
    // itself says what is going on (with 停止); the divider shows its progress.
    bool searching() const
    {
        return !m_quiet && m_hintRunning.isEmpty()
            && (m_pending || m_contentRunning || m_contentDebounce.isActive() || !m_pluginPending.isEmpty());
    }
    // The rows on screen are for the previous query; the new one has found
    // nothing yet (内容 takes a while).
    bool stale() const { return m_replacePending && m_results.count() > 0; }
    // A name search for the current query is still running (window reveal
    // waits for it, see App::showLauncher). Never for a plugin's answer.
    bool waitingForNames() const { return m_pending && !m_contentRunning; }
    QString placeholder() const;
    QString pluginPlaceholder() const { return m_pluginPlaceholder; }
    QString contentFilesLabel() const; // ".txt / .md / .log 等文件"
    // Whether the current query also looks inside files: always in 内容,
    // and in 全部 unless the query is name syntax or starts with a web
    // shortcut's keyword (see contentNeedle()).
    bool searchesContent() const { return m_scope == Content || m_withContent; }
    bool contentEnabled() const { return m_contentEnabled; }
    bool contentIndex() const { return m_contentIndex; }
    ContentPane* contentPane() { return m_contentPane.get(); }
    void setContentIndex(bool on);
    // The strip's switch: contentIndexRequested, the app changes the setting.
    Q_INVOKABLE void requestContentIndex(bool on) { emit contentIndexRequested(on); }

    void setWindow(QWindow* window) { m_window = window; if (m_contentPane) m_contentPane->setWindow(window); }
    // `enabled` false: no 内容, and 全部 finds names only; a launcher in 内容 goes to 全部.
    void setContentOptions(bool enabled, QStringList extensions, const ContentSizeLimits& sizeLimits,
        bool inLowPriority, bool documents);
    void setWebShortcuts(const WebShortcuts& shortcuts);
    // 网页搜索建议 (Settings::webSuggestions): a site keyword and words typed
    // ("baidu 显卡") list the site's suggestions under its search's row.
    void setWebSuggestions(bool on);
    // 没有结果时用网页搜索 (Settings::webFallback): nothing found in 全部,
    // a row searching the first site of the list for the words (GitHub #320).
    void setWebFallback(bool on);
    // 用哪个浏览器打开 (Settings::webBrowser): the program the sites open
    // in; empty: Windows' default browser.
    void setWebBrowser(const QString& program) { m_webBrowser = program; }
    // Its user's favorites (may be none): with every request, and the
    // rows refreshed when they change.
    void setFavorites(Favorites* favorites);
    bool hasFavorites() const;
    Q_INVOKABLE QVariantList favoriteMenuItems() const;
    Q_INVOKABLE void openMenuFavorite(const QString& path);
    // The system switches (may be none): the rows of one show its state and
    // Enter on them switches it. `stateFile` (state.ini) remembers what was
    // told once.
    void setSwitches(Switches* switches, const QString& stateFile);
    // The apps of the list that are running in the notification area with no
    // window of their own, by index, which 应用 › 运行 lists after the windows
    // (GitHub #738): ws::tray::running unless a probe puts its own in.
    using TrayPrograms = std::function<std::vector<tray::TrayApp>(const AppList&, const SearchResults& windows)>;
    void setTrayPrograms(TrayPrograms programs);
    void setResultOptions(KindOrder kindOrder, bool showModified, bool showFileSize, bool thumbnails, const QString& numberKeys);
    // 优先显示的文件类型 (Settings::preferredTypes): searched again in the new order when shown.
    void setPreferredTypes(const QStringList& types);
    void setPreferredFolders(const QStringList& folders); // 优先显示的文件夹 (Settings::preferredFolders), as the types
    // Files with these extensions, or so named (wildcards), are left out of
    // every list and search.
    void setExcludedFiles(const QStringList& types, const QStringList& names);
    // The order in force: a quick filter's own while one is on (GitHub #392),
    // else the one chosen. Choosing one sets the filter's aside.
    Sort sort() const { return m_filterSort.value_or(m_sort); }
    Sort chosenSort() const { return m_sort; } // remembered as the settings' (App)
    void setSort(Sort sort);
    StartList startList() const { return m_startList; }
    void setStartList(StartList list);
    bool newestInFolders() const { return !m_newestFolders.isEmpty(); }
    void setNewestFolders(const QStringList& folders);
    void setStartOptions(int recentItems, bool favorites);
    // Ctrl+S: with nothing typed, the other start list; else the next order
    // (best match, newest, oldest).
    Q_INVOKABLE void switchOrder();
    bool showModified() const { return m_showModified; }
    bool showFileSize() const { return m_showFileSize; }
    bool doubleClickToOpen() const { return m_doubleClickToOpen; }
    void setDoubleClickToOpen(bool on);
    bool defaultSystemMenu() const { return m_defaultSystemMenu; }
    void setDefaultSystemMenu(bool on);
    bool clickPreviews() const { return m_clickPreviews; }
    void setClickPreviews(bool on);
    void setTabEntersFavoriteFolder(bool on);
    QString numberKeys() const { return m_numberKeys; }
    QString numberHints() const { return m_numberHints; }
    QString previewHotkey() const { return m_previewHotkey; }
    void setPreviewHotkey(const QString& shortcut);
    void setPreviewFollowsPointer(bool on) { m_previewFollowsPointer = on; } // Settings::previewFollowsPointer
    void setPreviewRestore(bool on) { m_previewRestore = on; } // Settings::previewRestore
    void setReopenWhereLeft(bool on) { m_reopenWhereLeft = on; } // Settings::reopenWhereLeft
    Q_INVOKABLE bool isPreviewKey(int key, int modifiers) const;
    QString openHotkey() const { return m_openHotkey; }
    void setOpenHotkey(const QString& shortcut);
    // What OpenTerminal starts (Settings::terminal, terminalCommand; GitHub #386).
    void setTerminal(const QString& id, const QString& command)
    {
        m_terminal = id;
        m_terminalCommand = command;
    }
    Q_INVOKABLE bool isOpenKey(int key, int modifiers) const;
    QString revealHotkey() const { return m_revealHotkey; }
    QString revealShortcut() const { return m_revealHotkey.isEmpty() ? QStringLiteral("Ctrl+Enter") : m_revealHotkey; }
    void setFileActions(const QString& terminalKey, const QList<rowactions::Program>& programs, const QString& revealKey = {});
    Q_INVOKABLE int fileActionKey(int key, int modifiers) const;
    void setNumberHints(const QString& hints);
    bool letterJump() const { return m_letterJump; }
    bool letterJumpOnOpen() const { return m_letterJumpOnOpen; }
    void setLetterJumpOnOpen(bool on);
    int letterJumpOnOpenDelayMs() const { return m_letterJumpOnOpenDelayMs; }
    void setLetterJumpOnOpenDelayMs(int delayMs);
    // Settings::letterJump, letterJumpKey, letterJumpKeys (GitHub #357).
    void setLetterJump(bool on, const QString& key, const QString& keys);
    QString letterJumpKey() const { return m_letterJumpKey; }
    QString letterJumpKeys() const { return m_letterJumpKeys; }
    QStringList rowActions() const { return m_rowActions; }
    void setRowActions(const QStringList& order);
    bool shortcutHelp() const { return m_shortcutHelp; }
    bool footerHints() const { return m_footerHints; }
    void setKeyboardHints(bool help, bool footer);
    QString updateVersion() const { return m_updateVersion; }
    void setUpdateVersion(const QString& version);
    bool pureSearch() const { return m_pureSearch; }
    bool scopeButton() const { return m_scopeButton; }
    void setScopeButton(bool on);
    void setPureSearch(bool on);
    // The panel with nothing typed and no filter chosen: every file (as
    // Everything), or nothing until something is (GitHub #321).
    void setPanelListsAll(bool on);
    void setAutoPanelForContent(bool on) { m_autoPanelForContent = on; }
    int maxRows() const { return m_maxRows; }
    void setMaxRows(int rows);
    int numberKeysLeft() const { return static_cast<int>(m_numberKeysLeft); }
    void setNumberKeysLeft(unsigned digits);
    bool inTaskbarBox() const { return m_inTaskbarBox; }
    void setInTaskbarBox(bool on);
    bool keysRouted() const { return m_keysRouted; }
    void setKeysRouted(bool routed);
    // The search field changed (text, caret, selection, composition): fieldReported.
    Q_INVOKABLE void reportField(
        const QString& text, int cursor, int selectionStart, int selectionEnd, const QString& composition);
    // Ctrl+n (or Alt+n): the nth row shown opens (numberPressed), once the
    // rows on screen are the query's (holdUntilShown).
    Q_INVOKABLE void pressNumber(int number);
    // Enter or a number pressed while the rows on screen are still the
    // previous query's (it was typed a moment ago): true, and heldKey()
    // brings it back once the new rows are shown. Typing on drops it.
    Q_INVOKABLE bool holdUntilShown(int action, int number);
    // Off: nothing opened is remembered, and what was is not shown (it stays
    // until cleared in the settings).
    void setRecordHistory(bool on);
    // 记住以管理员身份运行 (GitHub #313, off unless chosen): an app or a
    // program file run as administrator from here (Ctrl+Shift+Enter) runs so
    // again on Enter, its row saying 管理员, until run with normal rights
    // from its menu (RunAsUser).
    void setRememberAdmin(bool on);
    // 自动刷新结果 (Settings::liveRefresh): with the window open, the list
    // searches again by itself once files have been added, renamed, removed
    // or rewritten.
    void setLiveRefresh(bool on);
    bool liveRefresh() const { return m_liveRefresh; }
    // The longest a content scan may have taken to be run again as files change.
    void setContentRescanLimit(std::chrono::milliseconds limit) { m_rescanLimit = limit; }
    bool mergeFileScope() const { return m_mergeFileScope; }
    void setMergeFileScope(bool merged);
    QStringList queryHistory() const { return m_recordHistory ? m_queryHistory.items() : QStringList(); }
    bool queryHistoryEnabled() const { return m_recordHistory; }
    int queryHistoryCount() const { return int(m_queryHistory.items().size()); }
    QString historyKeys() const { return m_historyKeys; }
    void setHistoryKeys(const QString& keys);
    bool historyHover() const { return m_historyHover; }
    void setHistoryHover(bool on);
    QString logoRightClick() const { return m_logoRightClick; }
    void setLogoRightClick(const QString& action);
    bool searchLogo() const { return m_searchLogo; }
    void setSearchLogo(bool on);
    Q_INVOKABLE bool navigateQueryHistory(int direction);
    Q_INVOKABLE void recallQuery(int index);
    Q_INVOKABLE void removeQuery(int index);
    Q_INVOKABLE void clearQueryHistory(); // the searches typed alone: what was opened stays (clearHistory() takes both)
    void rememberQuery();
    bool appsTab() const { return m_appsTabWanted && !m_panel && !m_folderSearch; }
    void setAppsTab(bool wanted);
    AppsView appsView() const { return m_appsView; }
    void setAppsView(AppsView view);
    Q_INVOKABLE void cycleAppsView(int delta); // Ctrl+Tab in 程序
    Q_INVOKABLE void editUserApps(); // the apps strip's settings button: userAppsSettingsRequested
    QList<int> appCounts() const { return m_appCounts; }
    QVariantList appLetters() const { return m_appLetters; }
    ResultModel* appTiles() { return &m_appTiles; }
    bool rowsAreApps() const { return m_rowsAreApps; }
    bool canClearHistory() const;
    Q_INVOKABLE void clearHistory();
    void markHistoryDirty(); // History was updated outside Launcher (e.g., DialogBar)
    QVariantList frequentApps() const;
    Q_INVOKABLE void openFrequentApp(int index);
    HomeApps homeApps() const { return m_homeApps; }
    void setHomeApps(HomeApps apps);
    // The apps taken out of the ones opened most (Settings::homeAppsHidden).
    QStringList homeAppsHidden() const { return m_homeHidden; }
    void setHomeAppsHidden(const QStringList& paths);
    // The row's menu, as ContextMenu takes it, for the app at `index` (-1:
    // for the row, from its heading), and one of its entries chosen (a HomeAction).
    Q_INVOKABLE QVariantList homeMenuItems(int index) const;
    Q_INVOKABLE void triggerHomeMenu(int index, int action);
    // Nothing typed, 全部, no folder chosen in 内容: as at the first opening
    // (Settings::clearOnOpen); the search follows in handleShown.
    void startOver();
    // `deferBackgroundWork`: when the window is cloaked waiting for its first
    // frame, keep catalog/registry refreshes and same-query re-searches off
    // the critical reveal path until finishShownRefresh() runs after reveal.
    void handleShown(bool deferBackgroundWork = false);
    // Pinned and up all the while, back in front (its shortcut, from behind
    // what was opened from it): the list as it was left, its rows, their
    // order, the row and how far down. Searching again put the file just
    // opened first and the selection on the first row: the place in a list
    // gone through one result after another was lost each time (feedback
    // 2026-11-26). With nothing typed it is the start list, shown anew
    // (handleShown): what was opened meanwhile belongs in it.
    void handleBroughtForward();
    void finishShownRefresh();
    void handleHidden();
    void retranslate(); // the language changed: status, placeholder, rows
    // A few words in the footer for a moment ("已复制"); longer for one that
    // stands until a result replaces it ("正在连接 …").
    void flash(const QString& message, std::chrono::milliseconds shown = std::chrono::seconds(2));
    // An action waiting for a slow server is no longer wanted: by any other
    // action, the launcher going, and its menu opening (ContextMenu.qml).
    Q_INVOKABLE void dropServerWait();
    // "正在连接 …" for the server of `path`, waited for off the UI thread
    // ("正在启动 Windows 的 WebDAV 服务…" while `clientStarting`); the
    // m_serverWaitId its answer must still match.
    quint64 showServerWait(const QString& path, bool clientStarting);
    // For the preview's checks: the server checks started so far (one per
    // files asked about while it is under way), and what copies files or
    // text in place of shell::copyFiles and shell::copyText (the clipboard,
    // and the user's history in it, left be).
    quint64 serverChecksStarted() const { return m_serverChecksStarted; }
    void setFileCopier(std::function<void(const QStringList& files)> copier) { m_fileCopier = std::move(copier); }
    void setFileCutter(std::function<void(const QStringList& files)> cutter) { m_fileCutter = std::move(cutter); }
    void setTextCopier(std::function<void(const QString& text, bool secret)> copier) { m_textCopier = std::move(copier); }
    void setFileRecycler(std::function<void(const QStringList& files, std::function<void(bool)> done)> recycler)
    {
        m_fileRecycler = std::move(recycler);
    }
    // A plugin's effects from outside a row: a click on its system
    // notification (Host::toastRequested), held to its permissions as an
    // action's are.
    void applyPluginEffects(const QString& pluginId, const QList<ws::plugin::Effect>& effects) { applyEffects(pluginId, effects); }
    // An explicit selection from another Win顺 view; no system clipboard write.
    void runPluginCommand(const QString& pluginId, const QString& commandId, const QString& actionId,
        const QString& text, const QStringList& files);
    // Its list is opening from a click on that plugin's notification: for a
    // moment (kToastOpenMs) a row coming in on top under the keyboard's first
    // row keeps the keyboard there, once (followCurrentRow): it is what the
    // notification was about. Otherwise the keyboard follows its row.
    void openedFromToast(const QString& pluginId);
    static constexpr int kToastOpenMs = 3000;

    // An action on a row; on a row of a selection of several, on all of it.
    Q_INVOKABLE void trigger(int row, int action);
    Q_INVOKABLE void triggerSelection(int action); // the keyboard's, with rows selected
    // A click on a row (or on its switch, `onSwitch`): trigger(row, Open), but on a
    // system switch's row the second click of a double click is no second
    // switch; and its switch is clicked to toggle it, whatever the row asks.
    Q_INVOKABLE void clickRow(int row, bool onSwitch = false);
    // Whether Enter on this row switches something and the window stays (a
    // system switch's row with a backend): a held key must not repeat it.
    Q_INVOKABLE bool isSwitchRow(int row) const;
    // Alt+← → on the volume's row: `steps` steps (Switches::levelStep) down (< 0) or up
    // (Switches::step), the window left as it is. False on any other row:
    // the keys are the box's then.
    Q_INVOKABLE bool stepSwitch(int row, int steps);
    // The row's file or folder dragged out of the window (into a chat, a
    // folder); the selection when the row is in it. Returns when it was let
    // go (see dragout::drag). Apps, places, web pages and plugins' rows stay,
    // but for the file a plugin's row stands for (plugin::fileOf, GitHub #448).
    Q_INVOKABLE void dragOut(int row);
    // Selecting several rows: Ctrl toggles one, Shift takes the rows from an
    // anchor to here (instead of the selection, or with Ctrl added to it).
    Q_INVOKABLE void toggleSelected(int row);
    Q_INVOKABLE void selectRange(int from, int to, bool add);
    Q_INVOKABLE void clearSelection();
    // Ctrl+A in the list (website feedback ff46a6f0: every .xls under a folder
    // found, and no way to take them all): every row, those not listed yet
    // too, a page after another as they come (up to what loadMore lists at
    // all; said when there are more). Any other choice of rows, another
    // search or the window going ends it.
    Q_INVOKABLE void selectAllRows();
    // Whether Ctrl+X has a file or folder to cut in this row (else it is the box's own).
    Q_INVOKABLE bool canCutRow(int row) const;
    // Context menu (ContextMenu.qml): its entries for a row, the usable
    // screen area around a point, and the native styling of its window.
    Q_INVOKABLE QVariantList menuItems(int row) const;
    Q_INVOKABLE bool clipboardHasText() const;
    Q_INVOKABLE QString clipboardPasteText() const;
    Q_INVOKABLE QRectF screenArea(QPointF globalPos) const;
    Q_INVOKABLE void prepareMenuWindow(QWindow* menu) const;
    // The shell's own context menu (platform/ShellContextMenu) for a file's
    // or folder's row, or for the files among a selection it is in:
    // Shift+right-click, Shift+Menu, 更多选项 in Win顺's menu (GitHub #26).
    // hasSystemMenu: the row is such a row (an app, a place, a web page or a
    // plugin's row has none: the caller shows Win顺's menu). showSystemMenu
    // opens it a moment later, from the event loop, at `globalPos` (logical
    // pixels on the screen: the row, or where Win顺's menu was) or, without
    // one, at the pointer. The menu runs its own loop there; the launcher
    // stays open under it, and goes, as for 打开, once a command that opens
    // something was picked (shellcontext::keepsLauncher).
    Q_INVOKABLE bool hasSystemMenu(int row) const;
    // Renaming a row's file or folder in place (GitHub #285): beginRename
    // says whether the row is one to rename (a file or folder that is there;
    // one row, not a selection) and what its box starts with (renameName,
    // the first renameStem characters picked: not the extension);
    // finishRename takes the name typed: false, with the reason flashed, when
    // it is none Windows takes or is taken already (the box stays), else the
    // shell is asked and the row follows.
    // `alias`, or an app's row (#505): the name Win顺 shows it by, and finds
    // it by besides its own (appNameRequested; renameAlias says so); none
    // typed, or its own name, and it has its own name again.
    Q_INVOKABLE bool beginRename(int row, bool alias = false);
    Q_INVOKABLE bool finishRename(const QString& name);
    Q_INVOKABLE void cancelRename() { m_renaming.reset(); }
    // Where the row being renamed, or getting a shortcut, is now: `was` while
    // it still shows it, else where a refresh took it; -1 when it is gone.
    Q_INVOKABLE int renameRow(int was) const { return m_renaming ? rowShowing(m_renaming->path, was) : -1; }
    Q_INVOKABLE int hotkeyRow(int was) const { return m_hotkeyFor ? rowShowing(m_hotkeyFor->path, was) : -1; }
    Q_INVOKABLE QString renameName() const { return m_renaming ? m_renaming->name : QString(); }
    Q_INVOKABLE int renameStem() const;
    Q_INVOKABLE bool renameAlias() const { return m_renaming && m_aliasing; }
    Q_INVOKABLE int renameMaxLength() const; // characters the box takes
    // 设置全局快捷键 over a row, or over an app of the row on an empty box
    // (GitHub #678): the favorite it stands for gets the keys pressed, kept
    // first when it is none yet. beginHotkey: false when it can be none (a
    // shortcut that presses keys takes none of its own). finishHotkey takes
    // the keys ("": the shortcut taken away): false, with the reason flashed
    // and nothing changed, when they cannot be used (the box stays).
    Q_INVOKABLE bool beginHotkey(int row);
    Q_INVOKABLE bool beginHomeHotkey(int index);
    Q_INVOKABLE QString hotkeyNow() const { return m_hotkeyFor ? m_hotkeyFor->hotkey : QString(); }
    Q_INVOKABLE bool finishHotkey(const QString& keys);
    Q_INVOKABLE void cancelHotkey();
    bool savingHotkey() const { return m_savingHotkey; } // finishHotkey says why keys are not taken
    // Why the app could not register a favorite's shortcut (empty: it could),
    // asked after the store changed.
    void setHotkeyCheck(std::function<QString(const QString& path)> check) { m_hotkeyCheck = std::move(check); }
    // The box records: the app lets go of its own shortcuts, and the keys come
    // from the keyboard itself (ShortcutCapture), as in the settings.
    bool recordingHotkey() const { return m_recordingHotkey; }
    void setRecordingHotkey(bool recording);
    Q_INVOKABLE void showSystemMenu(int row, const QVariant& globalPos = {});
    bool systemMenuOpen() const { return m_systemMenuOpen; }
    // Open, or asked for a moment ago: the context-menu event the Menu
    // key's release brings is not for Win顺's menu then (App::eventFilter).
    bool systemMenuBusy() const;
    // A command of that menu that keeps the launcher (复制, 删除…) is
    // running, or just was: whatever it shows (a confirmation, a progress
    // window, which 删除 brings up after the call returns) takes the focus
    // for a moment and gives it back; the launcher is not to go for that.
    // Over once the launcher is active again, or another program's window
    // took the focus (App's activeChanged), or the launcher was hidden.
    bool systemCommandRunning() const { return m_systemCommand || m_shellOpsInFlight > 0; }
    void systemCommandDone() { m_systemCommand = false; }
    Q_INVOKABLE void cycleScope(int delta);
    int fileType() const { return m_fileType; }
    QList<int> selectedFileTypes() const;
    QList<int> contentFileTypes() const { return m_contentTypes; }
    QString queryError() const;
    bool gallery() const { return m_gallery; }
    void setGallery(bool gallery);
    int thumbnailSize() const { return m_thumbnailSize; }
    void setThumbnailSize(int size);
    Q_INVOKABLE void toggleFileType(int type);
    // A chip clicked (the strip under the box, the panel's kinds): that kind
    // alone, whatever was chosen before, since what is looked for is mostly
    // of one kind (website feedback 342db54d, 51bd44d5: to go from 文档 to
    // 视频, 文档 had to be clicked off first). Clicked again, the only one
    // chosen: back to any kind. `add` (Ctrl held): another kind with those
    // chosen, or one of them off (toggleFileType). 不限 and 文件夹 as chooseFileType.
    Q_INVOKABLE void pickFileType(int type, bool add);
    QVariantList fileTypes() const;
    QVariantList fileTypeCounts() const { return m_fileTypeCounts; }
    void setTypeCounts(bool on); // Settings::typeCounts
    // A space typed right after a keyword puts its colon in ("doc" → "doc: ";
    // Settings::typeKeywordSpace, GitHub #599). What `text`, all that is in
    // the box, becomes with that space; empty: the space is a space (off, or
    // no keyword). The box (SearchBar) asks before it types one.
    void setTypeKeywordSpace(bool on) { m_typeKeywordSpace = on; }
    Q_INVOKABLE QString keywordSpaceCompletion(const QString& text) const;
    // The numbers as a search's answer sets them (onTypeCounts); also a preview's own.
    void setFileTypeCounts(QVariantList counts);
    // A count as a chip's tag has room for: 9999, then "1万", "1.2万", "35万" ("12k", "1.2M" in English).
    Q_INVOKABLE QString countLabel(qint64 count) const;
    // Named (Settings::namedFileTypes), with 文件夹's place among them (Settings::folderChipAt).
    void setFileTypes(const FileTypes& types, int folderChipAt = 0);
    int folderChipAt() const { return m_folderChipAt; }
    void setFolderKeyword(const QString& keyword);
    QString folderKeyword() const { return m_folderKeyword; }
    // 全部 also finds apps, and Windows' settings and switches (Request::apps, places).
    void setSearchKinds(bool apps, bool places);
    // … and the windows that are open (Settings::searchWindows, GitHub #591).
    void setSearchWindows(bool on);
    void setMatchChineseVariants(bool on);
    // A chip of the strip: kFoldersChip (文件夹), -1 (不限), or a kind
    // (fileTypes); in 文件 (or 文件夹) from any scope.
    static constexpr int kFoldersChip = -2;
    Q_INVOKABLE void chooseFileType(int type);
    // Ctrl+Tab in 文件: the next chip (Ctrl+Shift+Tab the one before), round (不限, then
    // 文件夹 and the kinds in the strip's order).
    Q_INVOKABLE void cycleFileType(int delta);
    Q_INVOKABLE void editFileTypes(); // the strip's +: fileTypeSettingsRequested
    // A chip dragged to another place in the strip, the places counted after 不限:
    // fileChipMoveRequested, the app changes the setting (Settings::moveStripChip).
    Q_INVOKABLE void moveFileChip(int from, int to) { emit fileChipMoveRequested(from, to); }
    // The strip's choice, to keep between runs: "folders", a kind's id
    // ("pictures") or "name:<its name>" for one of the user's own, or empty
    // (不限). Set after setFileTypes; in 文件 it applies at once.
    QString fileChoice() const;
    void setFileChoice(const QString& choice);
    QVariantList folderChips() const;
    QString folderChip() const;
    QString folderHint() const;
    QString contentWords() const;
    QString contentWhere() const;
    QString whereMissing() const;
    // A chip of the strip in 内容 (folderChips): searched there. 不限 ("")
    // also takes off the kinds of file it is narrowed to (GitHub #447).
    Q_INVOKABLE void chooseFolderChip(const QString& key);
    // Ctrl+Tab in 内容: the next folder chip (or the one before), round; nothing with none to go to.
    Q_INVOKABLE void cycleFolderChip(int delta);
    Q_INVOKABLE void editFolderChips(); // the strip's +: the favorites, where the folders come from
    Q_INVOKABLE void openFavoritesSettings(); // FavoriteTiles' +: opens Settings › 收藏夹
    // Esc in 内容 with a folder chosen: the words go, the folder stays
    // (true); nothing to clear: false, and Esc closes the window.
    Q_INVOKABLE bool clearContentWords();
    Q_INVOKABLE void dismiss();

    // Alt+P, 预览 in the menu: the row's file or folder in a preview
    // (FilePreview: QuickLook or Seer when running, else Win顺's own window),
    // or, shown already, closed. While it is open the current row's file
    // follows (setCurrentRow); the launcher hidden closes it, but it comes
    // back when the launcher opens again (state.ini Launcher/PreviewOpen),
    // until Alt+P or the × closes it. Esc leaves it alone: it closes the
    // launcher. closePreview: true when there was one to close.
    void setPreview(FilePreview* preview);
    Q_INVOKABLE void togglePreview(int row);
    // The row clicked (Settings::clickPreviews): its preview, opened or
    // brought to it; left as it is when it shows it already. Quiet on a row
    // with nothing to preview.
    Q_INVOKABLE void previewRow(int row);
    // The mouse rests on a row: an open preview shows its file, the current
    // row keeps the selection (the next move of it shows its file again).
    Q_INVOKABLE void previewHover(int row);
    // The mouse went on to another row: the file followed last, if its
    // handler has not started yet, did not stay (FilePreview::postponeHandler).
    Q_INVOKABLE void previewPointerMoved();
    // The preview window on the screen (menu aim); empty with none up.
    Q_INVOKABLE QRectF previewWindowArea() const;
    // Ctrl+C with text picked in the preview: true when it was copied.
    Q_INVOKABLE bool copyPreviewSelection();
    // Ctrl+A while interacting with or hovering a text/Markdown preview (GitHub #755).
    Q_INVOKABLE bool previewTakesSelectAll() const;
    Q_INVOKABLE bool selectAllPreviewText();
    // Ctrl+PageUp/PageDown/Home/End and picture Ctrl++/Ctrl+-/Ctrl+0 in an open preview (#795).
    Q_INVOKABLE bool scrollPreview(int action);
    Q_INVOKABLE bool previewTakesZoom() const;
    Q_INVOKABLE bool zoomPreview(int action);
    Q_INVOKABLE void clearPreviewTextInteracted();
    Q_INVOKABLE bool closePreview();
    bool panelPreviewOpen() const { return m_panelPreviewOpen; }
    Q_INVOKABLE void closePanelPreview();
    // A folder opened by Enter or a click (one row, not as administrator) is
    // offered here first: true when it was taken there instead of a new
    // window of the file manager (App: the Explorer tab the launcher was
    // opened from by typing, GitHub #39). Remembered as opened either way.
    void setFolderOpener(std::function<bool(const QString& folder)> opener) { m_folderOpener = std::move(opener); }
    // A terminal about to be opened in a folder: by 在终端中打开 (the one
    // chosen in the settings), or because it was found and opened while
    // typing in a folder's window (GitHub #430; `program`: the file found,
    // "" for the one installed). A test takes it here instead of the shell.
    struct TerminalRequest {
        QString terminal; // Settings::terminal's id
        QString program;
        QString folder;
        bool asAdministrator = false;
    };
    void setTerminalOpener(std::function<bool(const TerminalRequest& request)> opener)
    {
        m_terminalOpener = std::move(opener);
    }
    // The same for Ctrl+Enter on one file or folder (not a drive): true when
    // its folder was shown in that tab with the item selected (GitHub #60).
    void setRevealer(std::function<bool(const QString& path)> revealer) { m_revealer = std::move(revealer); }
    // Test hook for Properties (Alt+Enter / row button / menu): avoids opening a native shell dialog.
    void setPropertiesOpener(std::function<bool(const QStringList& paths)> opener) { m_propertiesOpener = std::move(opener); }

    // The search panel (see the properties above).
    bool panel() const { return m_panel; }
    bool panelSidebarVisible() const { return m_panelSidebarVisible; }
    void setPanelSidebarVisible(bool visible);
    bool panelFiltersOnTop() const { return m_panelFiltersOnTop; }
    void setPanelFiltersOnTop(bool top);
    PanelColumns* panelColumns() { return &m_columns; }
    void setPanel(bool on); // by the app, the window sized for it (App::setPanel)
    Q_INVOKABLE void togglePanel(); // panelToggleRequested: the app does it
    // How the box came up (App::toggleLauncher): by the shortcut, not the tray
    // or the command line, and whether pressing it again expands it already
    // (Settings::shortcutAgain). Expanded by hand after that, the footer says
    // that the shortcut can do it too (tellExpandHint).
    void setOpenedByShortcut(bool byShortcut, bool againExpands);
    bool pinned() const { return m_pinned; }
    void setPinned(bool on);
    Q_INVOKABLE void togglePin() { setPinned(!m_pinned); } // Ctrl+T
    bool closing() const { return m_closing; }
    void setClosing(bool on);
    bool seasonalPromptPending() const { return m_seasonalPromptPending; }
    void setSeasonalPromptPending(bool on);
    Q_INVOKABLE void acceptSeasonalFullTheme();
    Q_INVOKABLE void dismissSeasonalPrompt();
    bool regexMode() const { return m_regexMode; }
    void setRegexMode(bool on);
    Q_INVOKABLE void toggleRegexMode(); // Ctrl+R: says so in the footer
    QString fuzzyMode() const { return m_fuzzyMode; }
    void setFuzzyMode(const QString& mode);
    Q_INVOKABLE void toggleFuzzyMode(); // turns off always-on mode (chip click) or toggles on
    // The search logo left-clicked (not dragged, WindowFrame::handleClicked):
    // the settings window (settingsRequested).
    Q_INVOKABLE void openSettings() { emit settingsRequested(); }
    Q_INVOKABLE void openShortcutSettings() { emit shortcutSettingsRequested(); } // the shortcut panel's last row
    Q_INVOKABLE void openGuide() { emit guideRequested(); } // the shortcut panel's 功能一览 link
    Q_INVOKABLE void openUpdate() { emit updateRequested(); } // the footer's 新版本: what is new, and the update
    // Ctrl++ / Ctrl+- / Ctrl+0: request a step of 界面大小 (+1 larger, -1 smaller, 0 reset).
    Q_INVOKABLE void adjustUiSize(int delta) { emit uiSizeStepRequested(delta); }
    void notifyUiSize(const QString& message, int level)
    {
        flash(message);
        emit uiSizeNotified(message, level);
    }
    int dateChoice() const { return m_dateChoice; }
    QString dateFrom() const { return m_dateFrom; }
    QString dateTo() const { return m_dateTo; }
    int sizeChoice() const { return m_sizeChoice; }
    QString sizeMin() const { return m_sizeMin; }
    QString sizeMax() const { return m_sizeMax; }
    QString folderFilter() const { return m_folderFilter; }
    bool filtersActive() const;
    QVariantList favoriteFolders() const;
    Q_INVOKABLE void setDateChoice(int choice);
    Q_INVOKABLE void setDateRange(const QString& from, const QString& to); // 自定义
    Q_INVOKABLE void setSizeChoice(int choice);
    Q_INVOKABLE void setSizeRange(const QString& minMb, const QString& maxMb); // 自定义
    // What a 自定义 box holds is taken as a bound (empty: none); else the box is marked.
    Q_INVOKABLE bool readsAsSize(const QString& text) const; // "40 KB", "1.5 GB", MB when bare
    Q_INVOKABLE bool readsAsDate(const QString& text) const; // "2026", "2026-3", "2026/3/15"
    Q_INVOKABLE void setFolderFilter(const QString& path);
    QString nameStarts() const { return m_nameStarts; }
    QString nameEnds() const { return m_nameEnds; }
    QString nameContains() const { return m_nameContains; }
    QString nameLacks() const { return m_nameLacks; }
    bool nameFilterSet() const { return !m_nameCondition.isEmpty(); }
    Q_INVOKABLE void setNameFilter(const QString& starts, const QString& ends, const QString& lacks, const QString& contains = {});
    void clearNameFilter(); // the boxes emptied; the caller tells (filtersChanged) and searches
    Q_INVOKABLE void pickFolderFilter(); // the folder dialog
    Q_INVOKABLE void clearFilters();
    QVariantList quickFilters() const;
    QStringList activeQuickFilters() const { return m_quickFiltersOn; }
    void setQuickFilters(const QuickFilters& filters); // one that is on stays on by its name
    Q_INVOKABLE void toggleQuickFilter(int index);
    // The chips' +: the settings at the quick filters, what is typed there
    // already as a new one's query when it can be one (quickFilterSettingsRequested).
    Q_INVOKABLE void editQuickFilters();
    int panelSortKey() const { return static_cast<int>(m_panelSort.key); }
    bool panelSortDescending() const { return m_panelSort.descending; }
    // A column's header clicked: by it (name and path up, size and time
    // down); clicked again, the other way round; clicked a third time, back to
    // default ranking (0). Persisted in Panel/Sort.
    Q_INVOKABLE void sortBy(int key);
    int panelSortChoice() const;
    bool panelSortCustom() const;
    // One of the footer's sorts for the panel (most opened: as ranked).
    Q_INVOKABLE void choosePanelSort(int sort);
    // Forget the panel's remembered column sort and return to Settings' Results/Sort.
    Q_INVOKABLE void resetPanelSort();
    void loadPanelSort(const QString& settingsFile);
    int totalMatches() const { return static_cast<int>(std::min<qint64>(m_totalMatches + m_extraNames, 1'000'000'000)); }

signals:
    void queryChanged();
    void scopeChanged();
    void statusChanged();
    void pluginPlaceholderChanged();
    void shown();
    void broughtForward(); // handleBroughtForward: the keyboard in the field, nothing else touched
    void resultsReplaced(); // results for a new query: select the first row
    void namesShown(); // a name search finished and its rows are in the model
    void typingAwaitedChanged();
    void launchingExternal(); // before dispatching a single file, app or command to the shell
    void dismissRequested();
    void escaped(); // Esc closed it (dismiss), before dismissRequested: nothing opened
    // Not started: it would have needed administrator rights to start at all
    // (see shell::open). The launcher is closed by then.
    void openFailed(const QString& name);
    // What the footer would say, the window being away (a plugin favorite
    // chosen in the folder menu): for a notification, the plugin's name its title.
    void unseenNotice(const QString& title, const QString& text);
    // A favorite shortcut chosen (Favorite::pressesKeys): `command` is its
    // "winshun:keys/…", to press where its user was before this window came.
    void keysRequested(const QString& command, const QString& name);
    // Menu key / Shift+F10 (arrive as a context-menu event, not a key);
    // `system`: Shift+Menu or Ctrl+Shift+F10, the shell's menu (showSystemMenu).
    void contextMenuKeyPressed(bool system);
    void historyChanged();
    void queryHistoryChanged();
    void logoRightClickChanged();
    void searchLogoChanged();
    void contentIndexChanged();
    void contentIndexRequested(bool on);
    void frequentAppsChanged();
    void appsViewChanged();
    void rowsAreAppsChanged();
    void appCountsChanged();
    void appLettersChanged();
    void appFavoriteGroupChanged();
    void userAppsSettingsRequested(); // the settings window, on 搜索范围 › 便携软件与别名
    void webSettingsRequested(); // the settings window, on its 网页搜索 page
    void fileTypeSettingsRequested(); // ... on its 结果列表 page, at the file types
    void fileChipMoveRequested(int from, int to);
    // The app of that launch path (or the program file) called `name` from
    // now on (#505); its own name again when empty.
    void appNameRequested(const QString& path, const QString& name);
    void fileTypeChanged();
    void galleryChanged();
    void queryErrorChanged();
    void fileTypesChanged();
    void fileTypeCountsChanged();
    void quickFiltersChanged();
    void quickFilterSettingsRequested(const QString& draft); // ... at the quick filters, `draft` as a new one's query
    void fileChoiceChanged();
    void favoriteSettingsRequested(const QString& path); // ... on its 收藏夹 page, at this favorite
    void recordingHotkeyChanged();
    void favoritesChanged();
    void favoriteGroupsChanged();
    void favoriteGroupChanged();
    void tileRowsChanged();
    // The settings window, on the 插件 page at this plugin's card: a plugin
    // row opening "winshun:settings" (its own card only; performPlugin).
    void pluginSettingsRequested(const QString& pluginId);
    // The settings window at one of its pages or options (GitHub #601): the
    // place's own command, "winshun:settings/<page>" or ".../option/<key>".
    void settingsPlaceRequested(const QString& command);
    // The place "以管理员身份重新启动 Win顺" (GitHub #288).
    void elevatedRestartRequested();
    // The place "剪贴板历史": the box goes, and the clipboard comes up over
    // the window the box was opened over.
    void clipboardRequested();
    void currentRowChanged();
    void pointedRowChanged();
    void keyHintsChanged();
    void sortChanged();
    void startListChanged();
    void newestFoldersChanged();
    void homeAppsChanged();
    void homeAppsHiddenChanged();
    void homeAppsSettingsRequested(); // the settings' row for the row of apps
    void regexModeChanged();
    void fuzzyModeChanged();
    void resultOptionsChanged();
    void inTaskbarBoxChanged();
    void keysRoutedChanged();
    void fieldReported(const QString& text, int cursor, int selectionStart, int selectionEnd, const QString& composition);
    // Pressed in the box on the taskbar: the field's caret goes there, or
    // its word is selected; dragged there, the text from `anchor` is selected.
    void caretRequested(int position, bool word);
    void selectionRequested(int anchor, int position);
    void numberPressed(int number); // 1…9: open that row, counted from the first one shown
    void heldKey(int action, int number); // see holdUntilShown(); `number` 0: the action on the current row
    // A content match (or a plugin's row) better than the first row came in
    // above it while the keyboard was there: the first row is current again
    // (the list moved it down).
    void betterFirstRow();
    void pluginChanged();
    // 贴到屏幕 (PinPicture, Ctrl+Enter on a screenshot): the picture in
    // `path`; `screenshot`: it is one of the history's.
    void pinRequested(const QString& path, bool screenshot);
    void editPictureRequested(const QString& path); // 编辑 on a picture file's row: the editing window
    void folderChipsChanged();
    void typingFolderChanged();
    void contextFolderNeeded();
    void folderSearchChanged();
    void panelChanged();
    void panelPreviewChanged();
    void panelSidebarVisibleChanged();
    void panelFiltersOnTopChanged();
    void panelToggleRequested();
    void expandOnAgainRequested(); // the footer's 启用: the shortcut pressed again expands (the app saves it)
    void pinnedChanged();
    void closingChanged();
    void seasonalPromptChanged();
    void seasonalFullThemeAccepted();
    void seasonalPromptDismissed();
    void settingsRequested();
    void shortcutSettingsRequested(); // the settings' overview of all shortcuts
    void guideRequested(); // the settings' 功能一览 page
    void updateVersionChanged();
    void updateRequested(); // the update dialog (App::showUpdate)
    void uiSizeStepRequested(int delta); // Ctrl++ / Ctrl+- / Ctrl+0 (App::stepUiSize)
    void uiSizeNotified(const QString& message, int level); // for pureEmpty where Footer is hidden
    void folderSettingsRequested(); // the settings' page of the chosen folders
    void excludedSettingsRequested(); // the settings' section of excluded folders
    void ownDataSettingsRequested(); // the switch that searches Win顺's data folder
    void excludedFilesSettingsRequested(); // the settings' section of skipped file types & names
    void shareSettingsRequested(); // the settings' section of network and WSL folders (GitHub #114)
    void folderAddRequested(const QString& path); // a folder not indexed, to be (the app adds it as the settings do)
    // 不再搜索此文件夹: the app adds `folder` to the excluded folders as the
    // settings do, first taking `replacing` out when it is not empty (改成上一级:
    // the one just added); 撤销 takes `folder` out again. Both say so with flash().
    void excludeFolderRequested(const QString& folder, const QString& replacing);
    void restoreFolderRequested(const QString& folder);
    void folderNoteDismissed(); // 不再提示
    void filtersChanged();
    void panelSortChanged();
    void panelRowRestored(int index);
    // A keyword's list changed by itself (a plugin's rerun, a later batch)
    // under the keyboard: the keyboard goes to `index` (its row's new place,
    // or the last row when its place is past the end of a shorter list);
    // -1: it stays where it is (its row went). The menu open for it closes.
    void currentRowMoved(int index);

private:
    class ModelSink; // the result model as plugin::Merge sees it
    // Keyword mode: the command the keyword opens, and what it shows.
    struct KeywordMode {
        QString pluginId;
        QString commandId;
        QString keyword; // as typed
        QString words; // after it
        QString label; // the command's title
        QString hint;
        QString icon; // an image URL
        QString suggest; // a program's: what its words are looked for as (Run::suggest, GitHub #344); empty: nothing
        bool history = true; // goes into the search history (Command::history, GitHub #395)
    };

    void search(bool more = false); // more: a page more (loadMore)
    // The command whose keyword opens the text ("kill note"), if any: what
    // keyword mode shows for it. No side effects (search() asks before it
    // decides whether the rows are new ones).
    std::optional<KeywordMode> matchKeyword(const QString& text) const;
    // The same, whatever the scope: what 全部 would make of the text
    // (`shots`: the screenshot history's keyword counts too).
    std::optional<KeywordMode> keywordOf(const QString& text, bool shots) const;
    std::optional<KeywordMode> matchScreenshotKeyword(const QString& text) const;
    // The text starts with a command 全部 runs: a keyword's (keywordOf), or
    // a searching site's keyword and a space ("baidu 天气").
    bool typedCommand(const QString& text) const;
    // Part of setQuery: a command typed in 文件, 文件夹, 内容 or 应用 is run
    // in 全部 (the box goes there while it is typed, m_keywordFrom), and the
    // scope left comes back once the command is gone from the box.
    void followKeywordScope();
    // The box holds a keyword alone, nothing after it, and its row leads the
    // list though the list is still the name search's: a plugin command's
    // (Catalog::loneKeyword, where Merge places its hint row or its answer)
    // or the screenshot history's (placeScreenshotHint).
    bool keywordAlone() const;
    SearchResults screenshotRows(const QString& words) const;
    void placeScreenshotHint(); // the screenshot keyword typed alone: its hint row first
    void performScreenshot(const SearchResult& result, Action action);
    // Part of search(): what the text triggers; `keyword` as matchKeyword() found it.
    void startPluginQuery(const QString& text, std::optional<KeywordMode> keyword);
    void refreshKeyHints(); // keyHints for the current row; keyHintsChanged when they differ
    const SearchResult* completionRow(int row) const; // what Tab completes from `row`, or null (see autocomplete)
    bool completesWebKeyword(const SearchResult& row) const; // a site's own row: Tab gives "<keyword> "
    void onPluginTaken(std::uint64_t queryId, const QString& pluginId);
    void onPluginResults(std::uint64_t queryId, const QString& pluginId, const QString& commandId,
        const QList<ws::plugin::Item>& items, bool partial, bool replace);
    void onPluginFinished(std::uint64_t queryId, const QString& pluginId);
    void onPluginFailed(std::uint64_t queryId, const QString& pluginId, const QString& why);
    void onPluginProgress(std::uint64_t queryId, const QString& pluginId, const QString& text);
    void onPluginActionDone(std::uint64_t requestId, const QString& pluginId, const QList<ws::plugin::Effect>& effects, bool ok, const QString& error);
    void pluginSettled(const QString& pluginId); // answered, or failed
    QString pluginName(const QString& pluginId) const;
    void performPlugin(const SearchResult& result, Action action);
    QString pluginFavoriteMissing(const SearchResult& result) const;
    void applyEffects(const QString& pluginId, const QList<ws::plugin::Effect>& effects);
    // The files a plugin's `files` command gets from the menu of `row`: the
    // selection's when the row is in one, else the row's; false when any of
    // them is not a file or folder that is there (an app, a site, a plugin's
    // row, a screenshot, a file gone or offline).
    bool fileCommandPaths(int row, QStringList* paths, QList<bool>* folders) const;
    void runFileCommand(int row, int index); // PluginFileAction + index into m_menuFileCommands
    // The files commands the last menu offered (menuItems), by their place in
    // it: which plugin's which command, for which files. Looked up by those at
    // the click, never by the place alone (the plugins may have changed).
    struct MenuFileCommand {
        QString pluginId;
        QString commandId;
        QStringList paths;
    };
    mutable std::vector<MenuFileCommand> m_menuFileCommands;
    // After a list changed by itself (onPluginResults, or files changed): the
    // keyboard kept on its row (currentRowMoved), and for a moment a click
    // or a number key on a row that changed, or Enter on one that went, does
    // nothing. `holdRow`: kept on the row number, not on the file (a list by
    // time with no row chosen). Forgotten when another list comes or the
    // window hides.
    void followCurrentRow(const QStringList& before, const QString& currentPath, bool holdRow = false);
    bool rowJustChanged(int row) const;
    void forgetRowChanges();
    // A plugin has Win顺 carry out a declarative `open` (an item's default
    // action, or an `open` effect) while it is on. True when it may go ahead;
    // otherwise shows a plain notice and returns false so the caller does nothing.
    bool pluginOpenAllowed(const QString& pluginId);
    void showPluginRows(SearchResults rows); // keyword mode: the whole list (showRows)
    // Keyword mode for a program whose words are looked for as paths
    // (GitHub #344): the names searched for them, and the list of what was
    // found with the command's own row.
    bool suggestsPaths() const;
    void searchSuggestedPaths();
    void showSuggestedPaths();
    // A path found for it, chosen: the program run with it as %s.
    bool runWithPath(const SearchResult& row);
    RankBy rankBy() const; // as the current scope has it
    // The names' order when it is a column's (the panel's, or the sorts by
    // name, folder, type and size, #44); Rank: rankBy().
    SortOrder nameOrder() const;
    // The panel's filters as the engine takes them (the dates as of now),
    // and what of the panel the rows are for (as m_shownText is): the
    // filters, the order, and whether nothing typed lists everything.
    EntryFilter panelFilter() const;
    QStringList quickConditions() const; // the queries of the quick filters on: by their chips (the panel), or named in the box
    QJsonObject pluginFilters() const;
    bool sortShownPanel(const QString& currentPath = {}, bool keepRow = true);
    void setPanelSort(SortOrder order, bool persist = true);
    void savePanelSort() const;
    QString panelKey() const;
    bool showsStartList() const; // nothing typed, and a list for it
    bool byOpenCount() const; // 打开最多 in force: typed, not the panel nor a command
    QString contentNeedle() const;
    QString shownExtensions() const;
    void startContentSearch();
    SearchEngine::Request contentRequest() const;
    void syncContentPane();
    void showRows(SearchResults rows, QStringList highlights, QStringList fuzzyHighlights = {});
    // Web suggestions (WebSuggester). Part of search(): the site's asked for
    // the words typed after its keyword, or the rows go (another site, no
    // words, a plugin's keyword, another scope, the panel). The answer's rows
    // (m_suggestRows) go right under the search's own row, wherever it is
    // (placeSuggestions; showRows puts them back into each new list).
    void suggest();
    void onSuggestions(const QString& endpoint, const QString& words, const QStringList& suggestions);
    void placeSuggestions();
    void dropSuggestions();
    enum class OpenSource { Search, FavoritesMenu };
    void perform(const SearchResult& result, Action action, bool fileChecked = false,
        OpenSource source = OpenSource::Search, QString program = {});
    void performApp(const SearchResult& app, Action action, bool fromSearch);
    void performPlace(const SearchResult& place, Action action, bool fromSearch);
    void openOwnPlace(const QString& command); // Win顺's settings, a plugin's, a page or an option of them (ws::isOwnCommand)
    // A system switch's row with a backend: false for any other, which is an
    // ordinary place. Enter switches (the window stays, the words selected),
    // Ctrl+Enter opens its page.
    bool performSwitch(const SearchResult& row, Action action);
    // What Enter did (Switches::Outcome as an int, from apply() or waitEnded()); `resolved`: what it asked, as the footer said.
    void switchOutcome(const SearchResult& row, const SwitchIntent& resolved, int outcome);
    void openSwitchPage(const SearchResult& row);
    void scheduleAwakeTick(); // m_awakeTick for the next minute that changes in the keep-awake row, if it has one
    bool liveSwitch(const SearchResult& row) const; // a switch row with a backend (not Unsupported)
    bool drawsSwitch(const SearchResult& row) const; // ... that is ready or not read yet: it has its switch
    bool steppable(const SearchResult& row) const; // ... and a level: the volume's, Alt+← →
    // refreshKeyHints() for a switch's row.
    void switchKeyHints(const SearchResult& row, QString& enter, QString& secondKeys, QString& second) const;
    QString switchAlready(const SearchResult& row, const SwitchIntent& resolved) const; // "蓝牙已经是关的"
    void performWeb(const SearchResult& web, Action action);
    void performFavorite(const SearchResult& result, Action action); // AddFavorite … EditFavorite
    // Files on servers looked up off the UI thread: what of each (share::Reach).
    using ServerFound = QHash<QString, share::Reach>;
    // `found`: files on SMB and WebDAV servers among them looked up off the
    // UI thread; the call that does it calls again with what it found.
    void performMany(const SearchResults& items, Action action, const ServerFound* found = nullptr);
    // `paths` (on servers) looked up off the UI thread, then `then` with what
    // was found, unless another action came first or the launcher went
    // (dropServerWait). Asked again while that is under way (Enter held
    // down), the same files join it, the answer going to the newest.
    void checkServersThen(const QStringList& paths, std::function<void(const ServerFound&)> then);
    void copyFiles(const QStringList& files); // m_fileCopier, else shell::copyFiles
    void cutFiles(const QStringList& files); // m_fileCutter, else shell::cutFiles
    // 粘贴 on a folder's row: the files on the clipboard into it, as Explorer
    // pastes them there (copied, or moved when they were cut; its own
    // progress, questions and Ctrl+Z). From the event loop.
    void pasteInto(const SearchResult& folder);
    void copyText(const QString& text, bool secret = false); // m_textCopier, else shell::copyText
    void recycleFiles(const QStringList& files, std::function<void(bool)> done); // m_fileRecycler, else shell::recycle
    navigation::TabAction tabAction(int row) const;
    void browseFolder(const SearchResult& folder);
    // GitHub #361: Tab steps into `r` (navigation::tabAction's `stepsIn`).
    bool stepsInto(const SearchResult& r) const;
    // The box read as a path being typed: its text, or typed in a folder's
    // window the words after that folder (navigation::typedIn, GitHub #454).
    pathtext::TypedPath typedPath() const;
    // A part of a name typed after a path ("D:\Wo"), which a folder listed
    // completes (stepsInto); not where Tab never steps in.
    bool completingPath() const;
    // The rows on screen are still the last query's, this one's on their way.
    bool rowsComing() const { return m_replacePending && searching(); }
    // Where Ctrl+Backspace would go (stepOut): the folder Tab stepped into
    // from (`back`), or a level up; none when it would only edit the text.
    struct StepBack {
        QString query;
        QString row; // chosen again there; empty: the first row as ever
        std::optional<Scope> scope; // the scope to go back to, if another
        bool back = false; // out of a step Tab took (m_folderSteps' last)
    };
    std::optional<StepBack> stepBack() const;
    // Words put in the box anew, the list for them starting on `row` (its
    // folder's row, chosen), the caret after them.
    void returnTo(const QString& query, const QString& row);
    // Opened: into the history, if it is kept. `query`: the text the list it
    // was opened from is for (m_shownText); none when it was not found by typing.
    void remember(const QString& path, const QString& query = {});
    // A file or folder of the list opened: tagged 打开过 there while the same
    // words (or empty-query panel filters) are searched for (ResultModel::markOpened).
    // Not from the start list (nothing typed in the box: what it lists was all opened before).
    QString openedKey() const;
    void markOpened(const SearchResult& r);
    bool canRememberAdmin(const SearchResult& r) const; // the setting on, and a row that can run as administrator
    bool adminRemembered(const SearchResult& r) const; // its Enter runs as administrator
    void rememberWindow(const SearchResult& window); // switched to: the folder it shows, if it is a file manager's (GitHub #231)
    void forgetRecent(const QStringList& paths);
    // showSystemMenu's work, from the event loop; afterwards forgetGone drops
    // the rows whose files the command took away (删除, 剪切 and paste
    // elsewhere), now and a little later (a confirmation, a progress window).
    void runSystemMenu(const QStringList& paths, std::optional<QPointF> globalPos);
    void forgetGone(const QStringList& paths, int attempt);
    bool forgetRecycled(const SearchResult& result); // forgetRow, unless it is still there (then false)
    void onRenamed(const SearchResult& was, const QString& newName, bool ok);
    void finishAlias(const SearchResult& was, const QString& name); // #505: see beginRename
    void forgetRow(const SearchResult& result); // out of the list (its count) and the history
    void removeRowsOf(const QString& path); // every row of that path out of the list, with its count
    // 不再搜索此文件夹: the folder a row would leave out, empty when none may be
    // (a root, a folder left out already, Win顺's own); the folder out of the
    // list and the app asked (`replacing`: excludeFolderRequested); the note
    // that offers 撤销 and 改成上一级 (m_excludedNow).
    QString excludableFolder(const SearchResult& r) const;
    void excludeFolder(const QString& folder, const QString& replacing);
    void restoreExcludedFolder();
    void widenExcludedFolder();
    void forgetMissing(const SearchResult& r, Action action); // an action's file not there: said so, out of the history
    void openProperties(const QStringList& paths, const QString& fallbackName = {});
    std::function<void(bool)> reportFailure(const QString& name);
    void onRecycled(const SearchResult& result, bool ok);
    void onRecycledMany(const SearchResults& items, bool ok);
    void onResults(quint64 id, const SearchResults& results, qint64 total, qint64 elapsedUs);
    void onNameLeftOut(quint64 id, const NameLeftOut& leftOut);
    void onTypeCounts(quint64 id, const NameTypeCounts& counts);
    void onContentResults(quint64 id, const SearchResults& results);
    void onContentProgress(quint64 id, int scanned, int total, bool finished);
    void onContentLeftOut(quint64 id, const ContentLeftOut& leftOut);
    void onContentScope(quint64 id, const ContentScope& scope);
    // A content request where the strip in 内容 says to look (m_contentFolder, m_contentPick).
    void setContentPlace(SearchEngine::Request& request) const;
    // The scan's report on the folders typed, if it is for the text there is (else none yet).
    const ContentScope::Place* typedPlace() const;
    static QString folderLabel(const QString& path); // its last names, "项目\abc"
    static QString pickKey(const SearchEngine::Request::ContentPick& pick); // for m_shownPick; empty: none
    void onLeftOutDrives(quint64 id, const LeftOutDrives& drives);
    void onDriveResults(quint64 id, const SearchResults& results);
    void onDriveProgress(quint64 id, int seen, bool finished, int unlisted, bool incomplete);
    // Whether the search behind the rows is done (a quiet refresh keeps them
    // as they are, so it counts as done): only then is what it passed over
    // known, and the hints shown.
    bool hintsSettled() const;
    // A typed path's folder when it is not covered by the index, on a local
    // fixed disk that exists: excluded by rules, Win顺's own, outside the
    // chosen folders (#52), or on an unselected drive. Asked of the disk once
    // per query.
    struct OutsideTarget {
        enum class Kind : std::uint8_t { None, NotChosen, Excluded, OwnFolder, UnselectedDrive };
        Kind kind = Kind::None;
        QString folder;
    };
    OutsideTarget outsideTarget() const;
    // Only one folder was asked for: typed before the words ("D:\work\ 报告"),
    // or the panel's folder filter.
    bool searchesOneFolder() const;
    struct ExcludedFolder {
        QString raw;
        QString path;
        QString label;
        int priority = 1; // 0: user-added / %TEMP%; 1: system folders; 2: WinSxS; kOwnPriority
        // Win顺's data folder, walked last: not in the list in the settings.
        static constexpr int kOwnPriority = 3;
        bool own() const noexcept { return priority == kOwnPriority; }
    };
    std::vector<const ExcludedFolder*> applicableExcludedFolders() const;
    void walkHereSoon(); // noteSearchHere: its folder walked as soon as the search ends
    void finishLeftOut(bool stopped); // the one running is over: the hint goes, the footer says what came of it
    void refreshStatus();
    void refreshFrequentApps(bool refreshWindows = true);
    std::vector<std::size_t> favoriteApps(const AppList& apps, QStringView groupFilter = {}) const; // indexes into `apps`
    bool matchesShownRows() const;
    void followPreview(); // the current row's file into the open preview
    // The search panel's details on show (内容, the panel, the pane open):
    // their 预览 tab is the preview there, never a window beside them (GitHub #224).
    bool detailsShown() const;
    void showPanelPreview(const FilePreview::Item& item);
    void hidePanelPreview();
    void handOverPreview(); // the preview window into the details' 预览 tab, and back out of them
    // What a row shows in the preview (none: nothing to); `ask`: a plugin's
    // details are asked for if not known (GitHub #202).
    std::optional<FilePreview::Item> previewItem(const SearchResult* r, bool ask = true);

    // GitHub #202: a plugin's details of a row of its that is no file
    // ("details": true): asked as the content pane or the preview shows the
    // row, one request at a time (the newest row wanted goes next), answers
    // kept by plugin, item and words; one that failed is not asked again
    // until another row is, or new rows come.
    struct RowDetails {
        QString file; // a file of the plugin's data folder (plugin::fileInFolder)
        std::shared_ptr<const QString> text;
        bool cut = false;
        QString message; // none to show: why (still asked for: `waiting`)
        bool waiting = false;
    };
    std::optional<RowDetails> pluginDetails(const SearchResult& row, bool ask); // none: not such a row
    QString pluginWords(const SearchResult& row) const;
    QString detailsKey(const SearchResult& row) const;
    void askDetails();
    void detailsAnswered(const QString& key, bool ok, const plugin::DetailsAnswer& answer);
    struct DetailsWant {
        QString key;
        QString pluginId;
        QJsonObject item;
        QString text;
    };
    QCache<QString, RowDetails> m_details {16384}; // KiB of answers
    DetailsWant m_detailsWant; // the newest row to ask about
    QString m_detailsAsking; // the key of the request on its way
    QString m_detailsFailed, m_detailsFailedWhy;
    QTimer m_detailsTimer; // a pause in the keys before asking

    struct FrequentApp {
        QString name;
        QString path; // launch path
        QString icon;
        bool operator==(const FrequentApp&) const = default;
    };

    IndexService* m_index;
    AppCatalog* m_apps;
    SystemCatalog* m_places;
    SearchEngine* m_engine;
    History* m_history;
    QueryHistory m_queryHistory;
    bool m_recallingQuery = false;
    bool m_queryRecorded = false;
    bool m_mergeFileScope = false;
    QString m_historyKeys = QStringLiteral("ctrl");
    bool m_historyHover = false;
    QString m_logoRightClick = QStringLiteral("menu");
    bool m_searchLogo = true;
    ResultModel m_results;
    ResultModel m_tiles; // the favorites as tiles (setFavoriteTiles); empty otherwise
    bool m_favoriteTilesOn = false;
    bool m_favoriteIconsOnly = false;
    int m_favoriteTileLines = 3;
    int m_tileRows = 0;
    QString m_favoriteGroup;
    QString m_shownFavoriteGroup;
    QString m_appFavoriteGroup;
    void normalizeFavoriteGroup();
    void normalizeAppFavoriteGroup();
    QString activeEmptyAddGroup() const;
    std::unique_ptr<ContentPane> m_contentPane;
    QPointer<QWindow> m_window;
    std::function<bool(const QString& folder)> m_folderOpener; // setFolderOpener
    std::function<bool(const TerminalRequest& request)> m_terminalOpener; // setTerminalOpener (tests)
    std::function<bool(const QString& path)> m_revealer; // setRevealer
    std::function<bool(const QStringList& paths)> m_propertiesOpener; // setPropertiesOpener (tests)

    QString m_query;
    Scope m_scope = All;
    quint64 m_requestId = 0;
    // The last name search's: its report of the drives left out
    // (onLeftOutDrives) may arrive after 全部 has gone on to its content
    // scan, under a new m_requestId.
    quint64 m_nameRequestId = 0;
    bool m_pending = false;
    bool m_haveResults = false;
    // What the rows on screen are for. Searching it again (window reopened,
    // index updated) refreshes them in place instead of starting over.
    QString m_shownText;
    Scope m_shownScope = All;
    RankBy m_shownRankBy = RankBy::Match;
    SortOrder m_shownOrder;
    Sort m_shownSort = BestMatch;
    StartList m_shownStartList = RecentlyOpened;
    QStringList m_shownNewestFolders;
    KindOrder m_shownKindOrder = KindOrder::FilesFirst;
    QStringList m_shownPreferredTypes;
    QStringList m_shownPreferredFolders;
    QStringList m_shownExtensions; // of the kind of file chosen (fileExtensions())
    QStringList m_shownTypeFolders;
    // The command whose list the rows are ("<plugin>/<command>"; empty: the
    // name search's): "=" and "= " trim to the same text, but one lists
    // files, the other the calculator's answer, and that is a new list.
    QString m_shownKeyword;
    bool m_refresh = false; // the current search is such a refresh
    bool m_quiet = false; // ...of complete results: it shows no progress
    bool m_scanComplete = false; // the content scan behind the rows on screen ran to the end
    bool m_replacePending = false; // the current search is for a new query and has shown nothing yet
    // Refresh: content matches kept from the last scan that the running one
    // has not found again yet. Removed if it finishes without them.
    QSet<QString> m_unconfirmed;
    QSet<QString> m_wslOpening;
    quint64 m_serverWaitId = 0; // which wait for a slow share is still wanted (bumped by any new action, by hiding)
    QString m_serverWaitFlash; // its "正在连接 …", which goes with it (dropServerWait)
    // Checks under way (checkServersThen), by the files asked about: the
    // newest asking's wait and what then.
    struct ServerCheck {
        quint64 wait = 0; // m_serverWaitId as it was asked
        bool clientStarting = false; // WebClient started first: waited for longer (checkServers)
        std::function<void(const ServerFound&)> then;
    };
    QHash<QString, ServerCheck> m_serverChecks;
    quint64 m_serverChecksStarted = 0;
    std::function<void(const QStringList& files)> m_fileCopier; // setFileCopier
    std::function<void(const QStringList& files)> m_fileCutter; // setFileCutter
    std::function<void(const QString& text, bool secret)> m_textCopier; // setTextCopier
    std::function<void(const QStringList& files, std::function<void(bool)> done)> m_fileRecycler; // setFileRecycler
    qint64 m_totalMatches = 0;
    qint64 m_elapsedUs = 0;
    bool m_contentRunning = false;
    bool m_withContent = false; // 全部: content matches follow the name matches
    int m_contentScanned = 0;
    int m_contentTotal = 0;
    int m_contentHits = 0; // 全部: content rows added below the name matches
    // Pages of rows asked for (kPage each): back to 1 for a new list.
    int m_pages = 1;
    bool m_loadingMore = false; // the current search is loadMore()'s: its new rows go at the end
    bool m_selectingAll = false; // selectAllRows() is taking the pages still to come
    void continueSelectAll();
    bool m_moreNames = false; // the last name search (or files written last) filled its page
    bool m_moreContent = false; // the last content scan stopped at its limit
    // What the search behind the rows passed over (leftOutHints): the content
    // scan's report (SearchEngine::contentLeftOut), and the drives the index
    // leaves out (SearchEngine::leftOutDrives). A hint taken up
    // (searchLeftOut) is the one running (m_hintRunning, its kind) and then
    // not offered again for this query (m_hintsTaken); the rows a one-off
    // brought (m_leftOutFound) stay through refreshes, which cannot find them
    // again (the limits, the settings, or the index leave them out). Back to
    // nothing with a new query.
    ContentLeftOut m_leftOut;
    NameLeftOut m_nameLeftOut;
    bool m_typeCounts = true; // setTypeCounts
    bool m_typeKeywordSpace = false; // setTypeKeywordSpace
    quint64 m_countRequestId = 0; // the name search asked to count by kind; 0: none
    QVariantList m_fileTypeCounts;
    LeftOutDrives m_drives;
    QString m_hintRunning;
    QSet<QString> m_hintsTaken;
    QSet<QString> m_leftOutFound;
    int m_hintHits = 0; // rows the one running has brought
    int m_extraNames = 0; // one-off name matches in addition to the index, retained across pages
    bool m_countByType = false;
    bool m_dataIncomplete = false;
    int m_dataUnlisted = 0;
    bool m_webFallbackOnly = false; // the list holds only the fallback web search row
    // Only the chosen folders are indexed (setChosenFolders).
    bool m_foldersOnly = false;
    QStringList m_chosenFolders;
    bool m_folderNoteDismissed = false;
    // Excluded folders/names, selected drives and Win顺's own folders
    // (setExcludedFolders).
    QStringList m_excludedPathsRaw;
    QStringList m_excludedNamesRaw;
    QString m_excludedNow; // the folder 不再搜索此文件夹 just left out: its note stays until the next search
    bool m_everythingCompat = false;
    std::optional<QStringList> m_selectedDrives;
    OwnFolders m_ownFolders;
    std::unique_ptr<Crawler> m_excludedCrawler;
    std::vector<ExcludedFolder> m_excludedFolders;
    QString m_hereFolder; // "search here" named it (noteSearchHere)
    bool m_hereSeen = false; // ... and the query has been that folder since
    // Typed in a folder's window (setTypingFolder, GitHub #110): the box's
    // start as the app put it ("D:\work\ "; empty: none), that folder
    // ("D:\work"), and whether only it is searched this time (from the
    // setting, m_typingOnlyDefault, each time; switchTypingFolder).
    QString m_typingPrefix;
    QString m_typingFolder;
    bool m_folderSearch = false; // temporary compact presentation, independent of query scope
    bool m_typingOnly = false;
    bool m_typingLevel = false; // with m_typingOnly: not the subfolders either
    bool m_typingOnlyDefault = false;
    bool m_typingLevelDefault = false;
    QString m_shownTyping; // typingKey() of the rows on screen, as m_shownText
    QString m_shownFavoriteFolderKeyword; // favoriteFolderKeywordKey() of the rows on screen, so "dev" <-> "dev " re-searches
    // The box is for the folder typed in: it still starts with it, and the
    // list is the names' (not 内容, which takes the folder as a path typed;
    // not the panel, which has a folder filter of its own).
    bool typedInFolder() const;
    // Which terminal `r` is (commandlaunch::terminalOfApp's id) when the box
    // is for a folder typed in, "" otherwise: Enter then opens it in that
    // folder, as its name typed in Explorer's address bar does, and says so
    // beforehand (GitHub #430). The app, and its program found as a file
    // (pwsh.exe, cmd.exe): with millions of files indexed that row is as
    // likely the first. Not an app that runs something else in it (a
    // developer prompt is cmd /k vcvars64.bat), which starts as its shortcut
    // says.
    QString terminalTypedIn(const SearchResult& r) const;
    // Opens it there; false when `r` is no such terminal, or it is not here.
    bool openTerminalTypedIn(const SearchResult& r, bool asAdministrator);
    // The box's text less a kind of file named in it ("doc: 报告" -> "报告").
    const QString& typedWithoutKind() const;
    // What the name search looks for: typed in a folder, the words after it
    // (none: the folder's own listing, as the path typed); else searchText().
    QString nameText() const;
    // A favorite command whose words find files (Favorite::searchFiles,
    // GitHub #319) is what is typed, with words after its keyword: the
    // command and those words. The rows are then the files and folders
    // the words find (Enter hands the row's path to the command) and the
    // command's own row, which takes the words as they are: last, or
    // first when they are a path that exists.
    struct CommandFiles {
        Favorite command;
        QString words;
    };
    std::optional<CommandFiles> commandFiles() const;
    // A favorite folder's keyword followed by space ("dev " or "dev login"):
    // searches directly inside that folder without needing Tab first (#867).
    struct FavoriteFolderKeyword {
        Favorite favorite;
        QString words;
    };
    std::optional<FavoriteFolderKeyword> favoriteFolderKeyword() const;
    QString favoriteFolderKeywordKey() const;
    static bool fileRow(const SearchResult& r); // a file's or folder's own row, one a command can be handed
    // The words after the folder typed in when there are some and the box is
    // for it (typedInFolder): "" otherwise.
    QString typingWords() const;
    // How the folder typed in shapes the list ("first:D:\work",
    // "only:D:\work"; empty: not at all), for telling a new list from a refresh.
    QString typingKey() const;
    mutable QString m_outsideQuery; // outsideTarget() was last asked for this query ...
    mutable OutsideTarget m_outside; // ... and said this
    mutable bool m_outsideKnown = false;
    bool m_walkRunning = false; // ... it is a walk of a drive (SearchEngine::driveProgress ends it)
    int m_walkSeen = 0; // files and folders it has looked at
    bool m_approximate = false; // the rows were found by reading or fuzzy fallback (approximateHeading)
    bool m_approximateFuzzy = false; // specifically FZF fuzzy fallback (not homophone reading)
    int m_currentRow = -1;
    int m_pointedRow = -1;
    QVariantMap m_keyHints; // see keyHints
    FileTypes m_fileTypes;
    int m_folderChipAt = 0; // see folderChipAt
    FileTypes m_countedTypes; // the kinds the last count asked for was made with (onTypeCounts)
    QString m_folderKeyword = QStringLiteral("folder");
    bool m_searchApps = true;
    bool m_matchChineseVariants = false;
    bool m_shownChineseVariants = false;
    bool m_searchWindows = true; // with m_searchApps: the open windows too (GitHub #591)
    bool m_searchPlaces = true;
    bool m_regexMode = false;
    bool m_shownRegex = false; // of the rows on screen, as m_shownText
    QString m_fuzzyMode = QStringLiteral("fallback"); // off | fallback | on
    QString m_fuzzyBeforeOn = QStringLiteral("fallback"); // restored when turning off always-on chip
    QString m_shownFuzzyMode = QStringLiteral("fallback");
    // What is typed is parsed as regexes on names (regexMode, and not 内容:
    // there the words are expressions on the files' text, m_regexMode as it is).
    bool regexTerms() const { return m_regexMode && m_scope != Content; }
    struct PrefixScope { Scope scope; QStringList typeKeys; bool folders; };
    std::optional<PrefixScope> m_filePrefix;
    // The scope the box was in when a command was typed there: it is in 全部
    // for the command meanwhile (followKeywordScope). Forgotten when a scope
    // or a chip is chosen, which is the user's then.
    std::optional<Scope> m_keywordFrom;
    QString m_prefixWords;
    QString searchText() const { return m_filePrefix ? m_prefixWords : typedQuick().filters.isEmpty() ? m_query.trimmed() : typedQuick().words; }
    // The quick filters named in the box by keyword (":nobin 报告"), and the
    // words without them; read anew when the text or the filters changed.
    const QuickFilterQuery& typedQuick() const;
    mutable QuickFilterQuery m_typedQuick;
    mutable QString m_typedQuickFor;
    mutable bool m_typedQuickRead = false;
    void updateQueryPrefix();
    bool clearQueryPrefix(); // an explicit scope/type choice replaces the typed prefix
    int m_fileType = -1; // see fileType
    QList<int> m_extraFileTypes;
    QList<int> m_contentTypes; // see contentFileTypes
    void setContentTypes(QList<int> types); // and search again
    void chooseFolder(const QString& key); // chooseFolderChip's folders; Ctrl+Tab's, the kinds kept
    QStringList contentTypeExtensions() const; // the kinds chosen in 内容: their extensions, any case, no dot
    QStringList contentTypeFolders() const; // ... the folders they are bound to; empty when one is not
    QString contentTypesKey() const { return contentTypeExtensions().join(u' ') + u'\n' + contentTypeFolders().join(u'\n'); }
    bool m_gallery = false;
    int m_thumbnailSize = 160;
    QString m_queryError;
    bool m_foldersChosen = false; // 文件夹 was the strip's last choice (fileChoice)
    static QString fileTypeKey(const FileType& type); // as fileChoice names it
    int fileTypeIndex(const QString& key) const; // -1: none
    QStringList fileExtensions() const; // the kind chosen's, in 文件; none otherwise
    QStringList fileTypeFolders() const;
    // 内容 in a folder chosen (a chip, a folder's row: SearchInFolder), as a
    // full path; empty: everywhere. Kept while the app runs, as the kind of
    // file is. A folder named among the words goes first (ContentFolderSpec).
    QString m_contentFolder;
    // One of the folders a name typed stands for, Tab along them ("abc/":
    // 所有 abc, D:\工作\abc, E:\备份\abc).
    SearchEngine::Request::ContentPick m_contentPick;
    ContentScope m_contentScope; // as the last content scan made it out (onContentScope)
    QString m_shownContentFolder; // what the rows are for, as m_shownText
    QString m_shownContentTypes; // the same (contentTypesKey)
    QString m_shownPick;
    QString m_shownPanelKey; // panelKey() of the rows

    // The search panel (see the properties).
    bool m_panel = false;
    bool m_panelSidebarVisible = true;
    bool m_panelFiltersOnTop = false;
    PanelColumns m_columns;
    bool m_pinned = false;
    bool m_closing = false;
    bool m_seasonalPromptPending = false;
    int m_dateChoice = 0;
    QString m_dateFrom;
    QString m_dateTo;
    int m_sizeChoice = 0;
    QString m_sizeMin;
    QString m_sizeMax;
    QString m_folderFilter;
    QString m_nameStarts; // 名称, as typed in its boxes …
    QString m_nameEnds;
    QString m_nameContains;
    QString m_nameLacks;
    QString m_nameCondition; // … and as the query carries them (nameCondition)
    QuickFilters m_quickFilters;
    QStringList m_quickFiltersOn; // their names
    SortOrder m_panelSort;
    QString m_panelSortFile;
    std::optional<SortOrder> m_savedPanelSort;
    // A quick filter's own order (followFilterSort): in force, or set aside by
    // a choice; which filter and order it is; the panel's before it.
    void followFilterSort();
    std::optional<Sort> m_filterSort;
    QString m_filterSortFrom;
    QString m_newestIn; // browseNewest: the folder's path as typed ("D:\\下载\\"); empty: none
    SortOrder m_panelSortBeforeFilter;

    bool m_recordHistory = true;
    bool m_rememberAdmin = false;
    std::optional<bool> m_adminNote; // perform() to remember(): how the row is being run, to keep with it
    KindOrder m_kindOrder = KindOrder::FilesFirst;
    QStringList m_preferredTypes; // files of these types first among those that match about as well
    QStringList m_preferredFolders; // what lies in these, the same
    QStringList m_excludedTypes; // files of these types never listed (Settings::excludedTypes)
    QStringList m_excludedFileNames; // ... nor so named (Settings::excludedFileNames)
    Sort m_sort = BestMatch;
    StartList m_startList = RecentlyOpened;
    QStringList m_newestFolders; // RecentlyModified: from these alone
    int m_recentItems = 5;
    bool m_favoritesOnStart = true;
    bool m_showModified = true;
    bool m_showFileSize = false;
    bool m_doubleClickToOpen = false;
    bool m_defaultSystemMenu = false;
    bool m_clickPreviews = false;
    bool m_tabEntersFavoriteFolder = false;
    // GitHub #361. The path of the row the user chose (chooseRow), for Tab;
    // empty while the keyboard is where the list put it.
    QString m_chosenPath;
    // The folders Tab (or 进入此文件夹搜索) stepped into, outermost first,
    // each with what the box held before: Ctrl+Backspace goes back there.
    // Forgotten once the box no longer holds a path in that folder.
    struct FolderStep {
        QString from; // the words
        Scope scope = All;
        QString folder; // its path: its row is chosen again on the way back
        // Stepped in from a folder's window typed in (GitHub #454): its
        // prefix, and how its folder was searched, to come back to.
        QString typingPrefix;
        bool typingOnly = false;
        bool typingLevel = false;
    };
    QList<FolderStep> m_folderSteps;
    QString m_returnRow; // returnTo: the row the next list starts on
    bool m_tabHeld = false; // Tab on a path being typed, waiting for its rows (autocomplete)
    QString m_numberKeys = QStringLiteral("ctrl");
    QString m_numberHints = QStringLiteral("always");
    bool m_letterJump = false;
    bool m_letterJumpOnOpen = false;
    int m_letterJumpOnOpenDelayMs = 0;
    QString m_letterJumpKey = QStringLiteral("auto");
    QString m_letterJumpKeys = QStringLiteral("ASDFGHJKLQWERTYUIOPZXCVBNM");
    QStringList m_rowActions = rowactions::defaults();
    bool m_shortcutHelp = true;
    bool m_footerHints = true;
    QString m_updateVersion;
    bool m_pureSearch = false;
    bool m_panelListsAll = true;
    bool m_autoPanelForContent = false;
    bool m_scopeButton = false;
    bool m_typingAwaited = false; // awaitTyping, and ...
    QString m_awaitedText; // ... the box's text then, trimmed
    int m_maxRows = 8;
    QString m_previewHotkey = QStringLiteral("Alt+P");
    QKeySequence m_previewSequence {QStringLiteral("Alt+P")};
    QString m_openHotkey;
    QKeySequence m_openSequence;
    QString m_revealHotkey;
    QString m_terminalHotkey;
    QList<rowactions::Program> m_resultPrograms;
    QHash<int, int> m_fileActionKeys;
    unsigned m_numberKeysLeft = 0;
    bool m_inTaskbarBox = false;
    bool m_keysRouted = false;
    bool m_systemMenuOpen = false; // the shell's menu is up (its loop runs inside runSystemMenu)
    std::optional<SearchResult> m_renaming; // the row whose name is being typed (beginRename)
    bool m_aliasing = false; // ... for Win顺 to call its app, not for the file (#505)
    // The favorite of `of`: the one kept at its path, else `of`; none when it
    // takes no shortcut of its own.
    std::optional<Favorite> hotkeyFavorite(const std::optional<Favorite>& of) const;
    std::optional<Favorite> homeFavorite(int index) const; // of an app of the home row
    int rowShowing(const QString& path, int was) const; // renameRow, hotkeyRow
    bool beginHotkeyFor(const std::optional<Favorite>& of);
    std::optional<Favorite> m_hotkeyFor; // beginHotkey: the favorite getting the keys
    std::function<QString(const QString& path)> m_hotkeyCheck; // setHotkeyCheck
    bool m_savingHotkey = false; // finishHotkey is changing the favorites
    bool m_recordingHotkey = false;
    std::unique_ptr<ShortcutCapture> m_keyCapture; // while recording
    bool m_systemCommand = false; // see systemCommandRunning
    int m_shellOpsInFlight = 0; // active IFileOperation (recycle / rename) calls keeping the launcher up for shell dialogs
    QElapsedTimer m_systemMenuAsked; // since showSystemMenu was last called
    std::optional<std::pair<int, int>> m_held; // holdUntilShown(): action, number
    std::vector<FrequentApp> m_frequent;
    HomeApps m_homeApps = FrequentHome;
    QStringList m_homeHidden;
    bool m_appsTabWanted = false; // the settings' 程序 tab
    AppsView m_appsView = FrequentApps; // kept in the state file (Search/AppsView)
    AppsView m_shownAppsView = FrequentApps; // of the rows on screen, as m_shownText
    QList<int> m_appCounts {0, 0, 0, 0};
    QVariantList m_appLetters;
    QTimer m_runningTick; // while 运行 is on screen: have the windows changed?
    QStringList m_runningShown; // the windows and tray apps 运行 was last made from (windowKeys)
    // 运行's apps in the tray: asked of ws::tray::running on a thread of its
    // own (a scan is a snapshot of every process, some 10 ms the GUI thread
    // cannot spare every 1.5 s), the answer kept with the list of apps it is of
    // and used for five seconds; asked again after one. A change in it is
    // shown as it comes.
    TrayPrograms m_trayPrograms;
    std::shared_ptr<const AppList> m_trayFor;
    std::vector<tray::TrayApp> m_trayApps;
    QElapsedTimer m_trayAge;
    std::atomic<bool> m_trayScanning {false};
    std::jthread m_trayWorker;
    std::vector<tray::TrayApp> trayAppsNow(const std::shared_ptr<const AppList>& apps) const;
    QSet<QString> trayHiddenWindowPaths(const std::shared_ptr<const AppList>& apps) const;
    bool showTrayWindow(const SearchResult& app) const; // the window it hid, as its tray icon would show it
    void scanTrayAsync(const std::shared_ptr<const AppList>& apps, const SearchResults& windows);
    void refreshTrayApps();
    void applyTrayMarks();
    void runningTicked();
    bool m_appsLeft = false; // 程序 was left because its tab went for a while (the panel, a dialog's bar)
    void showApps(); // search() in 程序
    ResultModel m_appTiles; // appTiles
    bool m_rowsAreApps = false;
    bool m_replacingRows = false; // in showRows, which sees to both itself
    void setRowsAreApps(bool apps);
    void followRows(); // m_results changed where it is
    void appsTabMoved();
    void refreshWindowsUsesAsync();
    std::vector<AppUse> m_windowsUses; // Windows' record of what was started, read off the GUI thread at most every minute
    QElapsedTimer m_windowsUsesAge;
    std::atomic<bool> m_windowsUsesLoading {false};
    std::jthread m_windowsUsesWorker;
    bool m_shownStale = false; // rows need a fresh search before reveal (settings/favorites changed while hidden)
    bool m_historyDirty = false; // history changed since rows were last shown (matters for empty RecentlyOpened)
    bool m_deferredCatalogRefresh = false; // finishShownRefresh() runs catalog/switch/UserAssist refreshes
    bool m_deferredSearchRefresh = false; // finishShownRefresh() refreshes the same-query rows in place
    QStringList m_contentExtensions {QStringLiteral("txt")};
    ContentSizeLimits m_contentSizeLimits;
    bool m_contentInLowPriority = false; // 内容 also looks in system, program and tool folders
    WebShortcuts m_web;
    bool m_webSuggestions = true;
    bool m_webFallback = true;
    QString m_webBrowser;
    QString m_terminal = QStringLiteral("cmd");
    QString m_terminalCommand;
    void openWebAddress(const QString& url) const; // in m_webBrowser, or the default one
    std::optional<SearchResult> webFallbackRow() const;
    std::optional<SearchResult> webAddressRow() const;
    // A line to run typed in 全部 (core/RunLine.h, GitHub #582, #626): the
    // line, its working folder (if any), and the list it makes: its own row,
    // then the lines run before that hold it (all of them for the sign alone),
    // newest first.
    struct RunTarget {
        QString line;
        QString folder;
        bool explicitSign = false; // ">" / "＞" / "》" typed (not bare "shell:...")
    };
    std::optional<RunTarget> runLine() const;
    SearchResults runRows(const RunTarget& target) const;
    QString m_contextFolder;
    bool m_contextFolderAsked = false;
    WebSuggester m_suggester;
    SearchResults m_suggestRows; // the latest answer's, for the site typed; kept until the next answer
    QPointer<Favorites> m_favorites;
    QPointer<Switches> m_switches;
    QString m_stateFile; // state.ini
    void rememberScope() const; // the tab the scope is under, into it (chooseScope)
    bool m_previewWanted = false; // the preview was left open by the user: it comes back with the launcher
    bool m_previewFollowsPointer = true; // previewHover: the row the mouse rests on; off: the current row only
    bool m_previewRestore = true; // off: a preview left open closes for good with the launcher (GitHub #258)
    // Settings::reopenWhereLeft: opened again on the same words, on the row
    // it was left on, with as many pages listed (feedback 2026-11-17).
    bool m_reopenWhereLeft = false;
    QString m_leftQuery;
    QString m_leftPath;
    int m_leftPages = 1;
    bool m_previewResume = false; // shown now, and the preview not yet back
    bool m_previewHandedOver = false; // the window gave way to the details' 预览 tab: back when they go
    bool m_panelPreviewOpen = false;
    int m_tabBeforePreview = 1; // the details' tab Alt+P left for 预览 (匹配 at first): Alt+P again goes back
    void setPreviewWanted(bool on);
    bool m_switchPageTold = false; // "要打开设置页：Ctrl+Enter", said once for good (state.ini)
    // A file or its folder opened, unpinned, and with which words: back soon with the same,
    // the footer says what pinning is for (tellPinHint), kPinHints times at
    // most (state.ini).
    static constexpr int kPinHints = 2;
    QElapsedTimer m_lookedAt;
    QString m_lookedQuery;
    QString m_openedWords; // the words searched for as the rows tagged 已打开 were opened (markOpened)
    int m_pinHintsTold = kPinHints;
    void setPinHintsTold(int told);
    void leftToLook(); // starts that minute
    void tellPinHint();
    // The box expanded with Ctrl+E or its button, though the shortcut that
    // opened it could do that (and does not yet): the footer says so with a
    // link that turns it on, kExpandHints times at most (state.ini).
    static constexpr int kExpandHints = 2;
    int m_expandHintsTold = kExpandHints;
    bool m_openedByShortcut = false;
    bool m_againExpands = false;
    QString m_expandHintFlash; // the footer's words while they carry the link (statusActionText)
    void setExpandHintsTold(int told);
    void tellExpandHint();
    // Toggles waiting for their state (Switches::Outcome::Waiting), by switch id.
    QHash<QString, SearchResult> m_switchWaiting;
    QString m_clickedSwitch; // the last click that switched, by path ...
    QElapsedTimer m_switchClicked; // ... and when
    bool m_contentDocuments = true; // and in Word, Excel, PowerPoint and PDF files
    bool m_contentEnabled = true;
    bool m_contentIndex = false;

    QString m_status;
    QString m_flash;
    QTimer m_contentDebounce;
    bool m_contentAtOnce = false; // search(): the text is the one shown, no pause in typing to wait for
    QTimer m_flashTimer;
    QTimer m_statusPoll;
    // Keep awake with an end time, while the window is up: the minutes left in
    // its row come round (scheduleAwakeTick). Not running while it is hidden.
    QTimer m_awakeTick;
    // A new query's rows a while in coming: the status says so, not the last
    // query's figures under its dimmed rows.
    QTimer m_slowSearch;
    bool m_searchSlow = false;
    // For the log: since the query (or scope, order…) changed and the rows
    // on screen became the last query's (dimmed after 250 ms), how long
    // until new rows came, how often a search was asked again meanwhile and
    // by what, and when the last name search was asked for.
    QElapsedTimer m_replaceClock;
    QElapsedTimer m_lastAsk;
    int m_replaceAsks = 0;
    QStringList m_replaceWhy;
    const char* m_searchWhy = nullptr; // set by a background trigger just before search()
    // Something in the background changed what the rows may show (the index,
    // the apps, the favorites…): searched again, but never in place of a
    // search under way, and at most once a second. A user's computer told of
    // index changes hundreds of times a second (2026-11-10): each one started
    // the typed query anew, and its rows stayed dimmed for seconds.
    void searchFor(const char* why, bool filesChanged = false);
    void searchAgainNow();
    QTimer m_searchAgain;
    QElapsedTimer m_lastSearchAgain;
    const char* m_searchAgainWhy = nullptr;
    bool m_filesAsked = false; // the search to come is for files changed (自动刷新结果) ...
    bool m_otherAsked = false; // ... or for something else
    bool m_indexSettled = false; // ready and not refreshing, as last told

    // 自动刷新结果: the file index counts the times it was written to
    // (FileIndex::writeCount); while the window is up, a count that has moved
    // since the last look means the rows may be out of date, and they are
    // searched again (searchFor: in place, the selection kept, once a second
    // at most). The index itself, not its address: a rebuilt one is another.
    struct FileStamp {
        const void* index = nullptr;
        std::uint64_t writes = 0;
        bool operator==(const FileStamp&) const = default;
    };
    FileStamp fileStamp() const;
    void watchFiles();
    void setChangesWaiting(bool waiting);
    // What shows in the footer's link (statusActionText, takeStatusAction).
    enum class StatusAction : std::uint8_t { None, EnableExpand, PauseLive, ResumeLive };
    StatusAction statusAction() const;
    // The list on screen is one that follows the files (自动刷新结果 is on,
    // the window is up, and it is a list of files).
    bool listIsLive() const;
    // The list just changed by itself: the footer says so for a few seconds,
    // with 暂停 beside it; 暂停 holds the list as it is until 继续 or until
    // the window is hidden.
    void noteLiveUpdate();
    void setLivePaused(bool paused);
    bool newestOnTop() const; // the list is by time, the latest first
    bool m_liveRefresh = false;
    bool m_rowsHeld = false; // a row's menu is open (Main.qml): the rows stay as they are
    bool m_pointerOnRows = false; // the pointer is on the rows (Main.qml): they stay as they are
    bool m_changesWaiting = false; // files changed under the pointer: the footer says so (statusText)
    bool m_livePaused = false; // 暂停 in the footer: nothing refreshes until 继续 (or the window is hidden)
    bool m_pausedChanges = false; // files changed while paused: the footer says so
    QTimer m_liveNote; // 5 s from the last refresh that changed the rows: the footer's word for it
    FileStamp m_filesSeen;
    // Why searchAgainNow calls search(): files changed, or that and no more.
    enum class Refresh : std::uint8_t { No, Files, FilesOnly };
    Refresh m_refreshFor = Refresh::No;
    bool m_followFiles = false; // its rows are for files changed (onResults)
    bool m_scanAgain = true;    // ... and whether their contents are read again
    // How long the last whole content scan took: a quick one (an index) is run
    // again as files change, a slow one (a disk read through) is not.
    QElapsedTimer m_scanClock;
    std::chrono::milliseconds m_lastScan = std::chrono::milliseconds::max();
    std::chrono::milliseconds m_rescanLimit {100};

    // Plugins. The query ids are the launcher's own (keyword mode has no
    // engine request); the merge places their rows (plugin::Merge).
    QPointer<plugin::Host> m_plugins;
    void updatePlaceholderProvider();
    void requestPlaceholder(bool opened);
    void setPluginPlaceholder(QString text);
    QString m_placeholderProvider;
    QString m_pluginPlaceholder;
    QTimer m_placeholderTimer;
    quint64 m_placeholderRequest = 0;
    std::unique_ptr<ModelSink> m_sink;
    std::unique_ptr<plugin::Merge> m_merge;
    std::uint64_t m_pluginQueryId = 0;
    std::optional<KeywordMode> m_keyword;
    SearchResults m_keywordOwn; // suggestsPaths(): the command's own rows, as it answered
    SearchResults m_keywordFound; // ... and the paths found for its words
    QString m_keywordFoundFor; // ... for which command ("plugin/command")
    QString m_shotKeyword; // setScreenshots
    ScreenshotHooks m_shotHooks;
    struct { bool pin = false; bool edit = false; } m_pictureVerbs;
    QSet<QString> m_pluginPending; // answering the current query
    QElapsedTimer m_pluginTimer; // since they were asked
    qint64 m_pluginElapsedUs = 0; // keyword mode: until the answer
    // followCurrentRow: when each row last changed by itself (m_rowClock's
    // ms + 1; 0 never), whatever number of changes came within a moment;
    // when the keyboard's row last went; the keyboard moving with its row.
    QElapsedTimer m_rowClock;
    QList<qint64> m_rowChangedAt;
    QElapsedTimer m_currentGone;
    bool m_following = false;
    QString m_toastPlugin; // openedFromToast: whose notification, and when
    QElapsedTimer m_toastOpened;
    QTimer m_pluginWait; // 150 ms: only then does the status say who is being waited for
    bool m_pluginSlow = false;
    QString m_pluginProgress; // winshun/progress: what the keyword's plugin says it is doing
    QString m_pluginError; // "X 没有响应": shown for a few seconds
    QTimer m_pluginErrorTimer;
    std::uint64_t m_pluginRequest = 0; // actions sent

    QPointer<FilePreview> m_preview;
    // Power/session confirmation state (GitHub #428): disruptive commands require
    // a second Enter or click within 5 s to execute.
    QString m_armedPowerCommand;
    QString m_armedPowerFlash;
    QTimer m_armedPowerTimer;
    void disarmPower();
    bool isPowerArmed(QStringView command) const noexcept;
};

} // namespace ws
