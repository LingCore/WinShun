#pragma once

#include "ClipboardKeys.h"
#include "ContentIndex.h"
#include "Crawler.h"
#include "RowActions.h"
#include "SearchTypes.h"
#include "ShareIndexer.h"
#include "TapKey.h"
#include "UserApps.h"
#include "WebShortcut.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <algorithm>
#include <cmath>
#include <utility>

class QSettings;

namespace ws::ntfs {
enum class ServiceState; // ServiceVolumeAccess.h
}

namespace ws {

// A content size limit as kept, 1 KB to 4096 MB: under 1 MB in whole KB
// (shown as KB), from there in hundredths of a MB (GitHub #28).
inline double roundedSizeMB(double mb)
{
    mb = std::clamp(mb, 1.0 / 1024, 4096.0);
    return mb < 1 ? std::max(1.0, std::round(mb * 1024)) / 1024 : std::round(mb * 100) / 100;
}

// The orders of the results (Settings::sort), in Launcher::Sort's order:
// best match, newest, oldest, then by name, by the folder each is in, by
// type, largest first, smallest first (GitHub #44), the most opened first.
inline constexpr QStringView kSortNames[] {
    u"match", u"newest", u"oldest", u"name", u"folder", u"type", u"largest", u"smallest", u"opened"};

inline bool isSortName(QStringView name)
{
    return std::ranges::find(kSortNames, name) != std::end(kSortNames);
}

// Its place in kSortNames; 0 (best match) for a name not in it.
inline int sortIndex(QStringView name)
{
    const auto at = std::ranges::find(kSortNames, name);
    return at == std::end(kSortNames) ? 0 : static_cast<int>(at - std::begin(kSortNames));
}

// A network share searched with the local disks (ShareIndexer).
struct NetworkShare {
    QString path; // "\\host" (all SMB shares), "\\host\share", or a folder in it
    QString name; // shown instead of the path; empty: the path
    bool content = false; // its files' contents indexed too ([Shares] N\Content; GitHub #114)
    ShareScan scan;
    // false: use Settings::networkScanScheduled/From/Until (keeping scan.maxDepth);
    // true: use this location's own scan.scheduled/fromMinute/untilMinute.
    bool customScanSchedule = false;

    bool operator==(const NetworkShare&) const = default;
};

// What the user set for one plugin (src/plugin): its [Plugin.<id>] section.
// Kept as written, values and all, so that save() loses nothing of what the
// settings page (to come) or a hand will put there.
struct PluginConfig {
    QString id;
    bool enabled = false; // Enabled=; plugins start out off
    QList<std::pair<QString, QString>> keywords; // Keyword.<command>=: the user's keyword for a command (empty: none)
    // Hotkey.<command>=: the user's shortcut for a command, anywhere: the
    // launcher opens with the command's keyword typed (GitHub #466). Only
    // those set are kept.
    QList<std::pair<QString, QString>> hotkeys;
    QList<std::pair<QString, QString>> settings; // Setting.<key>=: a declared setting's value, as text (never a password: the Credential Manager keeps those)
    // Confirmed=: the permissions the user said yes to when turning it on;
    // a version asking for more is asked about again.
    QStringList confirmed;
    // Ai=: the card's "给 AI 用" switch (its commands as MCP tools, with
    // [Mcp] Plugins on); on unless turned off.
    bool ai = true;

    bool operator==(const PluginConfig&) const = default;
};

// User settings, edited in the settings window and stored as an INI file
// (%APPDATA%\WinShun\WinShun.ini). Missing keys are written back with
// their defaults so every option is discoverable in the file.
struct Settings {
    // load() found the file held by another program (HeldFile.h): these are
    // the defaults, and save() leaves the file alone until it was read.
    bool unread = false;
    // Existing profiles and deliberately prepared profiles skip the welcome
    // screen. load() marks an empty profile incomplete before writing defaults.
    bool onboardingComplete = true;
    bool onboardingCapturePending = false;
    // [Launcher]
    bool doubleCtrl = true; // enable the Ctrl/Alt/Shift gesture (doubleTapKey), routed by doubleTapAction
    QString doubleTapKey = QStringLiteral("ctrl"); // ctrl | alt | shift
    QString doubleTapAction = QStringLiteral("launcher"); // launcher | clipboard | plugin:<id>/<registered key>
    // The clipboard's own double tap in force (clipboardDoubleTap): empty
    // without one, or when the one above has that key (and side).
    QString clipboardTapKey() const
    {
        return doubleCtrl && tapkey::overlaps(clipboardDoubleTap, doubleTapKey, doubleCtrlKey) ? QString() : clipboardDoubleTap;
    }
    bool anyDoubleTap() const { return doubleCtrl || !clipboardTapKey().isEmpty(); }
    QString doubleCtrlKey = QStringLiteral("both"); // both | left | right: which of the two is tapped (twice the same one)
    bool doubleCtrlPauseInGames = true; // not while a game has the mouse or exclusive full screen (GameGuard)
    bool doubleCtrlPauseInFullScreen = false; // not over any full-screen window
    QStringList doubleCtrlExcludedApps; // program files ("TheFinals.exe") in front of which double Ctrl does nothing
    QString hotkey; // e.g. "Alt+Space"; empty = none
    QString panelHotkey; // opens the full search panel directly; empty = none
    QString settingsHotkey; // opens or toggles the settings window directly; empty = none
    // The programs run as administrator that were told of, once each, that
    // a double tap cannot be heard over them (AdminTapHint), lower case.
    QStringList adminTapHinted;
    // ... and that their file dialogs cannot be taken anywhere (AdminDialogHint, GitHub #216).
    QStringList adminDialogHinted;
    // Told once that Tessoa's own Open and Save windows cannot be taken
    // anywhere (App::tessoaPickerFront), the bar being off to say so.
    bool tessoaPickerHinted = false;
    // Told once how Rustyfiles' open folders can be read (App::rustyfilesStateOff, GitHub #549).
    bool rustyfilesStateHinted = false;
    // Told once that this PC has no graphics driver, so Win顺 is drawn by the
    // processor and may be slow (App::noGraphicsDriverHint).
    bool noGraphicsDriverHinted = false;
    // The Win顺 version that last said its index service is older and can be
    // updated in one click (a portable copy, ServiceUpdate.h): once a version.
    QString serviceUpdateHinted;
    QString shortcutAgain = QStringLiteral("close"); // close | panel: what the shortcut does when the box is up and in front
    QString renderer; // software | d3d11; defaults() picks by memory (defaultRenderer)
    // 网络代理 (GitHub #84), for every request over WinHTTP: system (what Windows
    // has: its proxy, a PAC script, auto-detection) | none | manual (an HTTP
    // proxy at proxyAddress, "127.0.0.1:7890"; checked by proxy::parse, and
    // while it is not a good one, the system's is followed).
    QString proxyMode = QStringLiteral("system");
    QString proxyAddress;
    bool recordHistory = true; // remember what was opened: listed with nothing typed, first among matches
    bool rememberAdmin = false; // Enter runs as administrator what was last run so from here (GitHub #313)
    bool dialogJump = true; // in an Open or Save dialog, go to the folder open in a file manager
    QString dialogJumpHotkey = QStringLiteral("Ctrl+G");
    // A search bar under Open and Save dialogs (DialogBar), as Listary has
    // one: on for new installs (GitHub #372), turned off on the 插件 page's
    // 内置功能; an ini from before without the key keeps it on too.
    bool dialogBar = true;
    QString dialogBarPlace = QStringLiteral("auto"); // auto | below | left | right: where it goes by the dialog
    // It searches only the folder the dialog shows (GitHub #286): turned on
    // and off in the bar itself (its menu, Ctrl+Shift+D), kept here.
    bool dialogBarFolderOnly = false;
    // Not only that folder: what lies in it first, then everywhere else
    // (当前文件夹优先); off, the whole PC as anywhere. Off by default: the bar
    // is mostly for going elsewhere, a Save dialog's above all (GitHub #507).
    bool dialogBarFolderFirst = false;
    // Clicked into with nothing typed, the bar lists the folders open in file
    // managers, the copied one, favorites and recent ones. Off (GitHub #417:
    // abrupt, and seen by whoever looks on), the list waits for typing; ↓
    // brings it. Also turned on and off in the bar's own menu.
    bool dialogBarSuggestions = true;
    // Which sources populate the dialog bar's empty-query list (GitHub #438).
    // Unchecked sources never appear, even on ↓, without affecting search.
    bool dialogBarSuggestOpen = true;
    bool dialogBarSuggestClipboard = true;
    bool dialogBarSuggestFavorites = true;
    bool dialogBarSuggestRecent = true;
    // The pointer resting on the box or its Favorites / Recent buttons opens
    // the list without taking the focus from the dialog (GitHub #686). Off:
    // the list opens only as the bar has the focus.
    bool dialogBarHover = false;
    // Typing in the file list of an Open or Save dialog goes into the bar, as
    // explorerTyping does in a folder window (GitHub #686). Read as
    // explorerTyping until written: whoever has that has this.
    bool dialogTyping = true;
    bool dialogAutoJump = false; // file dialogs go to the folder open in a file manager by themselves
    // open | back: as a dialog comes up, or only when the user comes back to
    // it from the file manager (GitHub #14: it opens where Windows left it).
    QString dialogAutoJumpWhen = QStringLiteral("open");
    // The user was asked under the dialog bar whether to go by itself (or set it in Settings): asked once.
    bool dialogAutoJumpAsked = false;
    bool dialogRememberFolder = false; // remember each program's last folder used in Open / Save dialogs
    QStringList dialogBarExcludedApps; // program files ("notepad.exe") whose file dialogs are left alone: no bar, no going by themselves
    // filemanager::kSettingNames: where folders
    // open and items are shown (shell::setFileManager); Explorer while the one
    // chosen is not installed. custom: by the command lines below (GitHub #23).
    // pulse: GitHub #41. onecommander: its public UI Automation interface.
    QString fileManager = QStringLiteral("explorer");
    // For custom: the command line that opens a folder, and the one that
    // shows an item selected (none: the item's folder is opened), {path}
    // standing for it (pathtext::customCommand).
    QString fileManagerOpenCommand;
    QString fileManagerRevealCommand;
    // Invoked by shortcut / double-tap from a file manager window: opening a
    // folder or revealing a single item navigates that window's current tab
    // in place instead of opening in the default file manager.
    bool openInOriginTab = false;
    bool explorerMenu = true; // "用 Win顺 搜索此处" in Explorer's right-click menu (shellmenu::)
    bool explorerPinPicture = true; // "贴到屏幕（Win顺）" on pictures in Explorer's right-click menu (shellmenu::applyPinPicture)
    bool explorerHangPicture = true; // "挂到晾衣绳（Win顺）" under it (shellmenu::applyHangPicture)
    // winshun:// links (GitHub #358) open Win顺 with a search typed, or its settings (shellmenu::applyUriProtocol).
    bool uriProtocol = true;
    // Typing in a File Explorer folder window searches there with Win顺
    // (TypeToSearch), in place of Explorer's own jump to a name by its first
    // letters, as Listary does: on for new installs (GitHub #372); an ini
    // from before without the key keeps it off, so an upgrade changes nothing.
    bool explorerTyping = true;
    // ... and the file Explorer selects for the row picked framed by a line
    // in the accent colour (win::SelectionMark, GitHub #548); off, only
    // Explorer's own faint selection (#556).
    bool explorerTypingFrame = true;
    bool opusTyping = false; // opt in per manager: typing in an Opus file display (GitHub #82)
    bool oneCommanderTyping = false; // ... in a OneCommander file list
    bool arkeTyping = false; // ... in an Arke file list
    // Win顺 answers where programs look for Everything (GitHub #40: Directory
    // Opus, Total Commander, es.exe): platform/EverythingServer.
    bool everythingCompat = false;
    // ... and with the desktop's icons having the keyboard (GitHub #314): the
    // launcher as its hotkey opens it, to search the whole PC.
    bool desktopTyping = false;
    // folder | all: typed in Opus, the launcher opens on that tab's folder, or
    // with nothing before the words, to search the whole PC.
    QString opusTypingScope = QStringLiteral("folder");
    // first | only | level: typed in such a window, what is found in its
    // folder first, then the rest of the index under a caption, as Listary
    // lists it (GitHub #110); or that folder alone (with its subfolders), as
    // it searched before; or only what lies directly in it (#182).
    // Ctrl+Shift+D goes through the three for the time. An ini without the
    // key (from before): first.
    QString folderTyping = QStringLiteral("first");
    // auto | on | off: a double click on the blank space of a File Explorer
    // folder or of the desktop brings up a menu of favorite and recent
    // folders (FolderMenu, GitHub #22); auto: not while Listary runs, which
    // does the same. Auto for new installs too, as Listary's own menu is on
    // (GitHub #372), and for an ini from before without the key.
    QString folderMenu = QStringLiteral("auto");
    bool folderMenuDouble = true; // open it with a double click of the left button on blank space (#196; before, always)
    bool folderMenuMiddle = false; // also open it with the middle button on blank space (#137)
    bool folderMenuExplorer = true; // in File Explorer's folders
    bool folderMenuDesktop = true; // on the desktop
    bool folderMenuArke = true; // in Arke's file lists (GitHub #669), should Arke be there
    // Which groups the menu lists (GitHub #51). All on is what it always
    // did; at least one stays on (the editor refuses the last one's untick,
    // load() turns all back on if a hand-edited file has none).
    bool folderMenuFavorites = true;
    bool folderMenuRecent = true;
    bool folderMenuWindows = true; // folders open in other windows
    // Which favorite kinds appear in the folder menu's 收藏夹: all on by
    // default; at least one stays on (the editor refuses unchecking the last,
    // load() turns all back on if a hand-edited file has none).
    bool folderMenuFavoriteFolders = true;
    bool folderMenuFavoriteFiles = true;
    bool folderMenuFavoriteApps = true;
    bool folderMenuFavoritePlaces = true;
    bool folderMenuFavoriteCommands = true;
    // Whether the collapsible "应用" section inside the folder menu's 收藏夹
    // is expanded; toggled directly in the menu and remembered across runs.
    bool folderMenuAppsExpanded = true;
    // Folder menu group presentation: -1 shows all items directly at top level,
    // 0 keeps them in a submenu, 1..20 shows the first N directly then "更多…".
    static constexpr int kFolderMenuInlineAll = -1;
    static constexpr int kFolderMenuInlineMax = 20;
    static constexpr int clampFolderMenuInline(int count) noexcept
    {
        return count == kFolderMenuInlineAll ? kFolderMenuInlineAll : std::clamp(count, 0, kFolderMenuInlineMax);
    }
    int folderMenuFavoritesInline = 0;
    int folderMenuRecentInline = 0;
    int folderMenuWindowsInline = 0;
    // Which actions the menu offers under the lists (GitHub #200): all on is
    // what it always did. Favorite covers both adding and removing.
    bool folderMenuItemSearch = true;
    bool folderMenuItemCopyPath = true; // the folder's full path as text (#137)
    bool folderMenuItemCmd = true;
    bool folderMenuItemPowerShell = true;
    bool folderMenuItemFavorite = true;
    bool folderMenuItemSettings = true;
    // A folder's column also lists the files in it, after its folders
    // (GitHub #384); not in an Open or Save dialog, whose menu only moves it.
    bool folderMenuFiles = false;
    // A hotkey that brings the menu up in whatever window is in front, for
    // when another program has the double click (GitHub #25); e.g.
    // "Ctrl+Alt+D", empty = none. Works with folderMenu off too.
    QString folderMenuHotkey;
    // Directory Opus's <event> for a double click on blank space, as it was
    // before Win顺 put its own there (SettingsEditor::setOpusFolderMenu); "": none.
    QString folderMenuOpusBefore;
    // ... for a middle click (GitHub #416), and whether a single one ran it
    // (<bg_commands single_middle_click>), as they were.
    QString folderMenuOpusMiddleBefore;
    bool folderMenuOpusSingleMiddleBefore = false;
    // 拖放圆盘 (DropPie): the key under Esc, with files held or dragged,
    // brings up the favorite folders round the pointer to drop
    // them in. Does nothing while Win顺 runs as administrator (drops cannot
    // reach it then).
    bool dropPie = true;
    // ... and a shortcut that brings it up for the files selected (a mouse
    // gesture sends it; GitHub #687). None by default.
    QString dropPieHotkey;
    // Told that another program's hotkey has its key (GitHub #150): once, not every run.
    bool dropPieKeyTakenTold = false;

    // [Results]
    // 文件和文件夹的顺序 in 全部 and 文件 (Results/KindOrder): "files" before
    // the folders found, "folders" before the files, or "mixed" (#600): one
    // list, each where the order puts it. Read from Results/FoldersFirst
    // while there is none, which is still written for an older version.
    QString kindOrder = QStringLiteral("files");
    KindOrder resultKindOrder() const;
    // 优先显示的文件类型 (forum #104, #116): ranked by match, files of these
    // types (lower case, no dot) go before others that match about as well,
    // and first among those named just what was typed: "curl" lists
    // curl.exe before the folder curl and curl.h (PreferredTypes). Empty: none.
    QStringList preferredTypes;
    static QStringList defaultPreferredTypes(); // exe, bat, cmd, ps1, msi
    // 优先显示的文件夹 (GitHub #784): ranked by match, what lies in these
    // folders goes before what is found elsewhere, in the launcher and beside 打开/另存为 (SearchEngine::Request::preferredFolders). As
    // chosen or written, %VARS% kept.
    QStringList preferredFolders;
    // 最近修改 lists the files in these folders alone, all that are new in
    // them (官网 a9c98ca9; SearchEngine::Request::newestFolders). As chosen or
    // written, %VARS% kept. Empty: from anywhere.
    QStringList newestFolders;
    bool showModified = true; // each file and folder found says when it was last written
    bool showModifiedTime = false; // include the time on older dates too
    bool showFileSize = false; // compact results too; size sorting always shows it (GitHub #80)
    // The list on screen searches again by itself when files are added,
    // renamed, removed or rewritten while the window is open (the way
    // Everything's does). On as it comes: a list that does not follow the
    // disk is a list that is wrong. Off: it shows what was found when it was
    // last searched, until the window is opened again or the words change.
    bool liveRefresh = true;
    bool typeCounts = true; // 文件's type chips say how many of what is typed each kind has
    // A space typed right after a kind's or a quick filter's keyword puts its
    // colon in ("doc" + space: "doc: "; a second space takes it back). Off:
    // a word that happens to be a keyword stays a word (GitHub #599).
    bool typeKeywordSpace = false;
    QString folderKeyword = QStringLiteral("folder"); // :folder in the search box
    // Where 文件夹 stands among the kinds in 文件's strip, after 不限: 0
    // before the first kind … fileTypes.size() after the last (Results/FolderChipAt).
    int folderChipAt = 0;
    // A click on a result only selects it; a double click or Enter opens it
    // (GitHub #44: a stray click opened things). Off: a click opens.
    bool doubleClickToOpen = false;
    // With doubleClickToOpen: the click also shows the row's preview, as the
    // middle click does (feedback 2026-11-10: a look inside without opening).
    bool clickPreviews = false;
    // Right-clicking a file or folder opens the Windows shell context menu by
    // default, and Shift+right-click opens Win顺's own menu (GitHub #420).
    bool defaultSystemMenu = false;
    // GitHub #81: Tab switches scopes by default, including on favorites.
    // Opt in to the former behavior: in 全部, Tab browses a favorite folder.
    bool tabEntersFavoriteFolder = false;
    bool thumbnails = true; // a picture, video, PDF found shows its thumbnail for an icon
    // The buttons at the right end of a result's row: which, and in which
    // order (rowactions::kKnown). Without "delete", none has a delete button
    // (GitHub #316); the right-click menu keeps every one of them.
    QStringList rowActions = rowactions::defaults();
    // 全部 also finds apps, and Windows' settings pages, Control Panel items
    // and switches; off, it finds names and content only (SearchEngine::Request).
    bool searchApps = true;
    bool searchSystem = true;
    bool matchChineseVariants = false;
    // 全部 also lists the windows that are open, to switch to (已打开);
    // off for who types a program's name to start it anew (GitHub #591).
    // Only with searchApps.
    bool searchWindows = true;
    bool regexMode = false; // the search box's (Launcher::regexMode, Ctrl+R)
    // Independent FZF subsequence matching policy: off | fallback | on.
    // fallback (default): normal search untouched; falls back to FZF (>=3 chars)
    // when nothing matches, plus word-boundary FZF for installed apps.
    QString fuzzyMode = QStringLiteral("fallback");
    // match | newest | oldest | name | folder | type | largest | smallest
    // (kSortNames): how 文件 and 文件夹 order what they find, by best match,
    // by when last written, or (#44) by name, folder, type or size (the
    // footer's switch, remembered).
    QString sort = QStringLiteral("match");
    // opened | modified | none: with nothing typed, what was opened last, or
    // the files written last (the footer's switch, remembered), or nothing
    // but the favorites (GitHub #24: nothing of what was done shows).
    QString startList = QStringLiteral("opened");
    int recentItems = 5; // how many recently opened items to list, 1..200 (GitHub #119)
    // frequent | favorites | none: the row of apps over the recent items in
    // the search box opened from the taskbar: those opened most, the user's
    // favorite apps (in the favorites' order), or no row.
    QString homeApps = QStringLiteral("frequent");
    // Apps taken out of the ones opened most (the row's menu, 不在常用应用里显示):
    // their launch paths. Left out of 应用 › 常用 as well.
    QStringList homeAppsHidden;
    bool mergeFileScope = false;
    bool appsTab = false; // 程序 among the launcher's tabs: the apps as a grid of icons (GitHub #296)
    QString queryHistoryKeys = QStringLiteral("ctrl"); // ctrl | alt | off, local Up/Down navigation
    bool queryHistoryHover = false; // the history button's list opens as the pointer rests on it (GitHub #686)
    QString logoRightClick = QStringLiteral("menu"); // menu | top | center | restore
    // The Logo at the search box's left end (GitHub #433). Off: the words
    // start there; the grip still moves the window, a pinned box says so by
    // a key at its right, the settings open by Ctrl+, or the tray.
    bool searchLogo = true;
    bool favoritesOnStart = true; // show favorites before typing; keywords always work (#135)
    // list | tiles | icons: how favorites show before typing:
    //   list  = rows like the rest (legacy Results/FavoriteTiles=false)
    //   tiles = grid of icons with their names under them (feedback 2026-11-12/15)
    //   icons = compact grid of icons without permanent names; hover shows the name
    QString favoriteStyle = QStringLiteral("list");
    bool favoriteTiles() const noexcept { return favoriteStyle != QLatin1String("list"); }
    bool favoriteIconsOnly() const noexcept { return favoriteStyle == QLatin1String("icons"); }
    // How many lines of those icons show at once, 1..10 (feedback 2026-11-28);
    // more by the wheel, fewer where the screen has no room.
    int favoriteTileLines = 3;
    // Minutes the launcher stays closed before the next opening starts over
    // with an empty query and 全部 scope (GitHub #24, #874):
    //   -1 = never (keep the last words selected)
    //    0 = every opening (legacy Launcher/ClearOnOpen=true)
    //   >0 = clear after being closed at least this many minutes (1..1440)
    int clearAfterMinutes = -1;
    static constexpr bool shouldClearSearchOnOpen(int minutes, qint64 closedAtEpochMs, qint64 nowEpochMs) noexcept
    {
        if (minutes == 0)
            return true;
        if (minutes < 0 || closedAtEpochMs <= 0)
            return false;
        const qint64 elapsed = nowEpochMs - closedAtEpochMs;
        return elapsed >= static_cast<qint64>(minutes) * 60'000;
    }
    // box | panel | fullscreen: how the launcher opens by default (small box,
    // full search panel, or full-screen search panel filling the work area).
    QString openMode = QStringLiteral("box");
    // Open the search panel automatically for Explorer "search here" folder
    // searches and when switching into 内容 from the small box.
    bool autoPanelForContent = false;
    // Opened again on the same words, on the row it was left on and as far
    // down the list (feedback 2026-11-17); off: the first row, as ever (#361).
    bool reopenWhereLeft = false;
    // Pinned (Ctrl+T), the search box stays over every other window but what
    // is opened from it (PinnedStacking); off: a window clicked covers it, as
    // any other (feedback 2026-11-16), and the shortcut brings it back to the front.
    bool pinnedOnTop = true;
    // The search box is pinned from the start, without Ctrl+T each time
    // Win顺 starts: it stays as results are opened one after another, and goes
    // on Esc (feedback 2026-11-26). Ctrl+T still unpins it until the next start.
    bool keepPinned = false;
    // With keepPinned: a window clicked leaves it, but it goes once something
    // is opened from it (官网 9259c3d1).
    bool pinnedCloses = false;
    // Each time the launcher opens, its input method goes into English mode:
    // letters and pinyin initials find most names (GitHub #201). Switched
    // back in the box, it stays so for that opening; put back on closing.
    bool englishOnOpen = false;
    // 打开时填入刚复制的文字 (GitHub #171): text copied in some program at most
    // this many seconds before the search box is opened is its words, all
    // selected (typing replaces them). 0: never; the settings offer 3, 5 and
    // 10, the file and the AI settings any up to 60.
    int clipboardFillSeconds = 0;
    // ctrl | alt | off: Ctrl+1…9 opens the nth row shown, in the launcher and
    // the bar by file dialogs (other programs' hotkeys stay theirs, see numberkeys).
    QString numberKeys = QStringLiteral("ctrl");
    // held | always | off: shared by the launcher's and clipboard's row hints.
    QString numberHints = QStringLiteral("always");
    // 字母直达 (GitHub #175): the number key tapped by itself puts a letter on
    // every row in view of the search box and the clipboard; the letter
    // opens or pastes its row. Off: a tap of Ctrl or Alt means nothing.
    bool letterJump = false;
    // 打开即直达 (GitHub #494, #508), each window on its own, all off by
    // default: the launcher opened with an empty box, the clipboard, and the
    // dialog bar gone into with the double tap show the letters at once, as
    // if the key had been tapped (NumberHints.startOnOpen).
    bool letterJumpLauncherOnOpen = false;
    bool letterJumpDialogBarOnOpen = false;
    bool letterJumpClipboardOnOpen = false;
    // Shared delay after the panel becomes visible; 0 keeps immediate entry.
    int letterJumpOnOpenDelayMs = 0;
    // The key tapped for the letters (GitHub #357): auto (the number keys'
    // modifier, Ctrl when they are off) | ctrl | alt | shift.
    QString letterJumpKey = QStringLiteral("auto");
    // The letters, the first row's first: A-Z and 0-9, each once
    // (normalizedJumpKeys); the home row first unless the user chose others.
    QString letterJumpKeys = defaultJumpKeys();
    static QString defaultJumpKeys() { return QStringLiteral("ASDFGHJKLQWERTYUIOPZXCVBNM"); }
    // Upper case, A-Z and 0-9 only, each once; the default for none left.
    static QString normalizedJumpKeys(const QString& keys);
    bool shortcutHelp = true;
    bool footerHints = true;
    bool pureSearch = false; // empty floating launcher: just the input, without start results or chrome
    // The search panel with nothing typed and no filter chosen lists every
    // file, as Everything does; off: nothing until something is typed (GitHub #321).
    bool panelListsAll = true;
    // The launcher's scopes (全部, 文件, 内容…) as one key that says the
    // current one and goes to the next when clicked, in place of the tabs
    // side by side (GitHub #185, #244). Tab moves through them either way.
    bool scopeButton = false;
    // The search box fades in rising a little from the taskbar's side, and
    // fades out (Placement::slideIn, slideOut); off: there and gone at once
    // (GitHub #365). Windows' own "animation effects" off: never animated.
    bool openAnimation = true;
    // The shadow around the search box (GitHub #412): standard | light | none.
    // light: smaller and paler, a popup's (Windows 11 with round corners; else
    // none); none: no shadow, and square, as Windows rounds only the windows it
    // shadows (win::setWindowShadow). Only the launcher's: the others keep theirs.
    QString searchShadow = QStringLiteral("standard");
    // The settings window, the screenshot plugin's settings and picture text
    // search open at the size their user dragged them to, maximized if left
    // so, the next run too (SavedWindowSize, state.ini; GitHub #401). Off:
    // each run at their default size, and what was saved is forgotten.
    bool rememberWindowSize = true;
    // Wheel overscroll at the top/bottom of a settings page to flip to the
    // previous or next tab/page (GitHub #445): off | light | standard | steady.
    static constexpr QStringView kSettingsEdgeScrollModes[] {u"off", u"light", u"standard", u"steady"};
    static bool isSettingsEdgeScrollMode(QStringView mode) noexcept
    {
        return std::ranges::find(kSettingsEdgeScrollModes, mode) != std::end(kSettingsEdgeScrollModes);
    }
    QString settingsEdgeScroll = QStringLiteral("standard");
    // The settings window's 捐赠 button stands on the 拾穗计划 page instead of
    // in its title bar: moved there by the × beside it, after a word from the
    // author (DonateMoveDialog), put back by the arrow beside it there (GitHub #402).
    bool donateOnGleaningPage = false;
    // The works of the 拾穗计划 page (Gleaning.works, by id) the user has been
    // shown: the works not in it are new, told of once in a card as the
    // settings window opens (NewWorkDialog), the page's entry in the settings'
    // list wearing a 新 until then or until the page is opened. Bookkeeping, per
    // computer. Empty until the settings window is first opened, which puts
    // the works then there into it: a new install, or an update, brings a
    // badge for what was always on the page, but not for a work added later.
    QStringList gleaningSeenWorks;
    // A tip comes up on the icon or button the mouse rests on: the kinds of
    // file, the +, the row's buttons (HoverTip, SystemTheme::hoverTips), the
    // full path on a folder menu's row (MenuPathTip, GitHub #413); off, only
    // an "i" and a cut-off name still say their words (GitHub #368).
    bool hoverTips = true;
    // Which categories of hover tips show while `hoverTips` is on (GitHub #440):
    // interface controls / type strip, result & clipboard row actions + full
    // dates, and folder menu full path tips. At least one stays on.
    bool hoverTipsInterface = true;
    bool hoverTipsActions = true;
    bool hoverTipsPaths = true;
    // auto | builtin: what Alt+P on a row shows the file with. auto: QuickLook
    // or Seer when one is running in the background (FilePreview), else
    // Win顺's own preview window; builtin: always that.
    QString previewWith = QStringLiteral("auto");
    QString previewHotkey = QStringLiteral("Alt+P"); // local; empty disables keyboard preview
    // 空格预览 (GitHub #637): Space on a file selected in File Explorer or on
    // the desktop shows it (QuickLook). On: Space does nothing worth keeping
    // there, it is left to a name being typed or renamed, and to QuickLook or
    // Seer while one runs.
    bool spacePreview = true;
    // What Space does not open (GitHub #691): folders when off, and files with
    // one of these extensions (as fileExtensions keeps them).
    bool spacePreviewFolders = true;
    QStringList spacePreviewSkipTypes;
    // A second key that opens the result as Enter does (GitHub #293); local,
    // empty: none. Never Space, nor the preview's (previewkeys::normalizedOpen).
    QString openHotkey;
    QString revealHotkey; // optional, only for rows with a file location (#937)
    QString terminalHotkey;
    QList<rowactions::Program> resultPrograms;
    QStringList activeGlobalHotkeys() const;
    bool fileHotkeyTaken(const QString& key, const QString* except = nullptr) const;
    // What 在终端中打开 starts (GitHub #386; shell::installedTerminals): cmd,
    // powershell, pwsh, wt, gitbash, wsl, or custom: terminalCommand, run in
    // the folder with {query} for it.
    QString terminal = QStringLiteral("cmd");
    QString terminalCommand;
    // An open preview shows the row the mouse rests on; off: only the current
    // row (big files are not opened one after another by a passing pointer,
    // GitHub #224).
    bool previewFollowsPointer = true;
    // A preview left open comes back with the launcher next time; off: it
    // closes with the launcher, the preview key brings it again (GitHub #258).
    bool previewRestore = true;

    // [FileTypes]: what 文件 can be narrowed to, in the strip under the
    // search box (图片: jpg, png…), in its user's order. Written as an
    // array: size=, 1\Id=, 1\Name=, 1\Extensions=; a built-in one keeps
    // its Id and no Name until renamed, so it shows in either language.
    // [QuickFilters]: queries saved under a name, switched on in the search
    // panel's side bar to narrow whatever is typed (QuickFilter). An array:
    // size=, 1\Name=, 1\Query=, 1\Keyword= (when it has one). None at first.
    QuickFilters quickFilters;
    // What is wrong with one's query, to say to its user; empty when it can be saved.
    static QString quickFilterProblem(const QString& query);
    FileTypes fileTypes;
    static FileTypes defaultFileTypes();
    FileTypes namedFileTypes() const; // each with its name, a built-in one's in the language shown
    // Moves a chip of 文件's strip from place `from` to place `to`, the places
    // counted after 不限 (文件夹 at folderChipAt, the kinds around it): the
    // kinds' order and folderChipAt. False when there is no such place or it stays.
    bool moveStripChip(int from, int to);
    // "jpg, .PNG *.gif" → {"jpg", "png", "gif"}: lower case, no dots, each once.
    static QStringList fileExtensions(const QString& text);
    // A kind of file's: fileExtensions, or with "*" (or "*.*") among them
    // {kEveryFileExtension} alone, every file.
    static QStringList fileTypeExtensions(const QString& text);
    // "~$*; Thumbs.db，*.tmp~" → {"~$*", "Thumbs.db", "*.tmp~"}: one name or
    // pattern each, between commas, semicolons or lines (a name may have
    // spaces), each once; what has a folder in it is none, nor wildcards
    // alone ("*": every file).
    static QStringList fileNamePatterns(const QString& text);
    // The extensions of content search's list, as the settings window takes
    // them: like fileExtensions but "tar.gz" stays whole.
    static QStringList contentExtensionList(const QString& text);
    // A program as the exclusion lists keep it: its file name, ".exe" added
    // ("KeePass", a pasted path); empty for none.
    static QString programFileName(const QString& text);
    // A folder name as 跳过的文件夹名称 keeps it: '/' separated, none at the end; empty for none.
    static QString excludedFolderName(const QString& text);
    // A shortcut ("Ctrl+Alt+V") as text to compare: modifiers in Windows' order,
    // lower case, aliases folded ("Control" and "Meta" as ctrl and win); empty
    // for what is not a modifier or two and one key.
    static QString normalizedHotkey(const QString& shortcut);
    // Win顺's own shortcuts that work anywhere (registered with Windows), set or not.
    QStringList globalHotkeys() const { return {hotkey, panelHotkey, settingsHotkey, clipboardHotkey, folderMenuHotkey, pastePlainHotkey}; }
    // The shortcuts of plugins' commands (PluginConfig::hotkeys), of the
    // plugins that are on: (plugin, command, keys), in the order kept.
    struct CommandHotkey {
        QString plugin;
        QString command;
        QString keys;

        bool operator==(const CommandHotkey&) const = default;
    };
    QList<CommandHotkey> commandHotkeys() const;
    // The rule for a shortcut a person (settings window) or AI sets: Ctrl, Alt
    // or Win held with its key, or a function key (F1 to F24) alone or with
    // Shift. A bare letter, Enter, Space, PrintScreen or Shift+letter would
    // take that key from every program.
    static bool hotkeyAllowed(const QString& shortcut);
    static bool dialogJumpHotkeyAllowed(const QString& shortcut);
    bool dialogJumpHotkeyTaken(const QString& shortcut) const;

    // [Appearance]
    QString theme = QStringLiteral("system"); // system | light | dark
    QString language = QStringLiteral("system"); // system | zh | zh_TW | en | ru
    QString transparency; // off | on: Mica behind the windows, where Windows 11 has it; defaults() picks by memory
    int glassTransparency = 50; // 0..100, liquid background; 50 preserves the theme's default
    int glassClarity = 50; // 0..100, liquid reading surfaces; higher is more opaque
    QString taskbarIcon = QStringLiteral("color"); // color | mono: the tray's and the taskbar box's icon (monologo)
    QString uiSize = QStringLiteral("standard"); // dense | compact | standard | roomy: type and row heights (uisize::)
    int maxRows = 8; // MaxRows=: the most rows the search box shows before its list scrolls, 4..20 (fewer where the screen has no room)
    QString uiFont; // empty: bundled default; otherwise an installed font family
    QString corners; // round | square: defaults() picks by Windows version
    QString uiStyle = QStringLiteral("fluent"); // fluent | brand | tactile | liquid: 界面风格 (Theme.style, themes/)
    QString seasonalTheme = QStringLiteral("auto"); // auto | off | christmas | spring: 节日装饰 (SeasonalTheme.h)
    bool seasonalFullTheme = false; // during active holiday, switch full UI palette to warm christmas/spring theme
    QString seasonalPrompted; // e.g. "christmas-2026" | "spring-2027": last holiday season prompt answered/dismissed

    // [Update]
    bool autoUpdate = true; // look for new versions of Win顺 now and then, and remind (see Updater)
    bool updateNotify = false; // ... with a notification too, not only the badge (GitHub #722)
    // Plugin updates that ask for nothing new put in place by themselves, and
    // taken along when Win顺 updates (PluginUpdates). Unset: as autoUpdate,
    // which covered both before 0.56.0.
    bool pluginAutoUpdate = true;
    bool usageReport = true; // once a day, this computer counted as a user (Updater::setReporting)

    // [Backup]
    QString backupFolder; // where the settings are backed up (see Backup); empty: not
    int backupKeep = 10; // Keep=: this computer's backups the folder keeps (3, 5 or 10)

    // [Sync] Enabled=: 多台电脑同步, the settings and favorites kept the same
    // with other computers' (see SettingsSync).
    bool settingsSync = false;
    // [Sync] Favorites=: 收藏也同步. Off, this computer's favorites are its own.
    bool settingsSyncFavorites = true;

    // [Apps] (#505): PortableFolders=: folders whose programs are listed as
    // apps (green software, unpacked and run where it lies); Hidden=: apps
    // left out, by launch path; [AppNames]: what the user calls apps (Path=,
    // Name=; a program file named so is listed as an app too).
    QStringList portableFolders;
    QStringList hiddenApps;
    QList<AppName> appNames;
    UserApps userApps() const { return {portableFolders, appNames, hiddenApps}; }
    // The app of that launch path called `name` (cleanAppName), or by its own
    // name again when empty. Whether that changed anything.
    bool setAppName(const QString& path, const QString& name);

    // [Index]
    QStringList excludedPaths;
    QStringList excludedNames;
    // File types (extensions, lower case, no dot) left out of search results.
    // Not of the index: the files stay in it, so a change needs no rescan.
    QStringList excludedTypes;
    // And files so named (GitHub #132): wildcards against the whole name,
    // any case ("~$*": the lock files Office and WPS leave next to an open
    // document), as fileNamePatterns() keeps them. Search results only too.
    QStringList excludedFileNames;
    bool includeRemovableDrives = false;
    // GitHub #714: the data folder (ownFolders) searched by name too, ranked
    // with the program folders; its files are not read for words.
    bool searchOwnData = false;
    std::optional<QStringList> selectedDrives; // unset: all eligible disks; empty: no local disks
    bool rescanOnStartup = true;
    // auto | service | direct | walk: where NTFS volumes are read from
    // (GitHub #21; App::volumeAccessFor). auto: directly when running as
    // administrator, else through the index service (WinShunService.exe)
    // once it answers, else by walking the folders. direct (管理员直读) has
    // Win顺 itself run as administrator: its logon task runs elevated and
    // the setting restarts it so, which only means something on an
    // administrator's account; service and walk never read the volumes
    // themselves, and the task runs with the user's normal rights.
    QString indexAccess = QStringLiteral("auto");
    // auto | drives | folders: how much of the disks the index holds
    // (GitHub #52; App::foldersInEffect). drives: every fixed disk, whole.
    // folders: only indexFolders, while the disks are walked (with the index
    // service or 管理员直读 they are read whole all the same). auto: folders
    // when indexAccess is walk, or when Win顺 runs without administrator
    // rights and the service is not installed or is disabled; else drives.
    // An older file without the key indexed whole disks, and keeps doing so.
    QString indexScope = QStringLiteral("auto");
    // The folders indexed when that is folders, as written (%VARS% kept);
    // "D:\" stands for that whole drive. Kept as the user left it, nested
    // ones too (IndexService takes the outer one). defaults(): the user's
    // known folders (defaultIndexFolders).
    QStringList indexFolders;
    // indexFolders was set: it is in the file (as the user or App left it,
    // an empty list too). Until then it is the account's known folders as
    // they are when the settings are read, not written into the file: App
    // takes them for good (chooseDefaultIndexFolders) the first time only
    // the chosen folders are indexed, so a known folder moved meanwhile (to
    // OneDrive, say) is taken where it is then (GitHub #52 review). save()
    // writes a list changed from them in any case.
    bool indexFoldersChosen = false;
    // Hours between two walks of each of indexFolders (IndexService's
    // folderVerifyEvery, at least 60 times as long as the last one took); 0:
    // only when Win顺 starts.
    int folderVerifyHours = 24;
    // GitHub #532: whether directory links pointing to a folder already on an
    // indexed disk are automatically walked under their link paths too. False
    // by default so files appear once at their real path (links to unindexed
    // drives/volumes/shares and folders explicitly added to indexFolders still work).
    bool followIndexedLinks = false;
    // The note under the results that only the chosen folders are indexed
    // (Launcher) was closed with 不再提示, or its button taken: not shown again.
    bool folderHintDismissed = false;
    // Where the index files (index.bin, content\) are kept, '/' separated;
    // %VARS% are expanded. Empty: dataDir(), the default.
    QString indexFolder;

    // [Content]
    // Off: no 内容 tab, 全部 finds names only, and no file is read for its
    // text (no content index either).
    bool contentSearch = true;
    QStringList contentExtensions;
    // Larger files are not searched, by kind (ContentSizeLimits::Kind): plain
    // text and logs, source code, data and web pages, documents. In MB
    // (roundedSizeMB). What people write is small; the large ones are mostly
    // logs, generated code, exported data and documents full of pictures.
    // Measured 2026-10-19 on a developer's PC (470k files outside system and
    // program folders), these leave out 0.25% of text and logs (92% of their
    // bytes), 0.1% of code (19%), 1.5% of data (71%) and 0.25% of documents
    // (10%). Changing them: bump kContentDefaultsVersion in Settings.cpp and
    // keep the old ones there.
    std::array<double, ContentSizeLimits::kKinds> contentMaxSizeMB {2, 1, 2, 50};
    // Which files have which Chinese, Japanese and Korean characters. Off
    // for new installs (内容 reads the files then, slower); the 内容 strip
    // has a switch for it. An ini from before without the key keeps it on.
    bool contentIndex = false;
    // Its 暂停 (the settings' row, the tray menu): no file read for it until
    // 继续, across restarts too; what it holds is kept. Goes with the index
    // it held: off while the index is off (settle()).
    bool contentIndexPaused = false;
    // Its large rounds (a first build, a folder copied in) only while the
    // computer is idle (ContentIndexer::setIdleOnly), for laptops that run
    // hot. Kept while the index is off: a liking, not a state of the index.
    bool contentIndexWhenIdle = false;
    bool contentInLowPriority = false; // 内容 also looks in system, program and tool folders
    QStringList contentFolders; // local folders; empty uses the whole local file index
    bool contentDocuments = true; // and in Word, Excel, PowerPoint and PDF files (documentExtensions())

    // [Clipboard]
    bool clipboard = true; // keep a history of what is copied (Win+V page); at first as Windows' own clipboard history is
    bool clipboardWinV = false; // Win+V opens it, instead of Windows' clipboard history (see winv::)
    QString clipboardHotkey; // another shortcut for it; empty = none
    QString clipboardDoubleTap; // a double tap of its own, a key as tapkey names it; empty = none (clipboardTapKey)
    // Anywhere: what the clipboard holds pasted as plain text into the window
    // in front, as PureText (GitHub #408); the clipboard keeps the plain text.
    // Works with the history off too. Empty = none (the default).
    QString pastePlainHotkey;
    int clipboardMaxItems = 300; // entries kept outside groups, 0 = no limit
    int clipboardMaxDays = 30; // since last copied or pasted; 0 = no limit
    // keep | hide | clean: entries of copied files deleted or moved since,
    // left as they are, hidden from the list, or cleaned out (MissingFiles, GitHub #54)
    QString clipboardMissingFiles = QStringLiteral("keep");
    bool clipboardImages = true;
    // What is copied in a browser's private window is kept too (GitHub #789).
    // Off, as with Win+V: the browser asks for that by marking those copies.
    bool clipboardPrivateWindows = false;
    bool clipboardCopySound = false; // a soft pop as something is copied (CopySound), while the history is on
    // Win顺 screenshots handed over via clipboard_add_image (winshun.capture):
    // "all" (copy, pin and save), "copied" (only screenshots explicitly copied),
    // or "off" (never recorded into clipboard history; copying still writes the system clipboard).
    QString clipboardScreenshots = QStringLiteral("all");
    QStringList clipboardExcludedApps; // program files whose copies are not kept, "KeePass.exe"
    QStringList clipboardShiftInsertApps; // extra program files pasted with Shift+Insert instead of Ctrl+V (GitHub #771)
    QString clipboardNumberKeys = QStringLiteral("alt"); // alt | ctrl | off: Alt+1…9 pastes the nth row
    QString clipboardQuickPaste = QStringLiteral("off"); // off | ctrl | alt: the first nine of All, without opening the window
    // What a click on a row does: none (only selects it, a double click pastes;
    // GitHub #753) | select (picks and previews it, a double click pastes) |
    // copy (onto the clipboard, and the window goes) | paste (Windows' way).
    QString clipboardClickAction = QStringLiteral("select");
    // The usual paste of words (a click, Enter, Alt+1…9, the quick paste keys) drops their formatting;
    // Shift+Enter and 保留格式粘贴 keep it. Off: the other way round. Files and pictures go as they are.
    bool clipboardPlainByDefault = false;
    // Type plain text into the target window keystroke-by-keystroke via SendInput
    // instead of Ctrl+V (for remote desktops, VMs, or paste-disabled inputs; #624).
    bool clipboardTypeTextPaste = false;
    QString clipboardUiSize = QStringLiteral("follow"); // follow (界面大小) | dense | compact | standard | roomy: its own type and row heights
    // A picture's thumbnail in the list: "small" on a row as high as any other (GitHub #328),
    // "standard" on a taller one, "large" enough to make out its details (forum #137).
    QString clipboardPictureSize = QStringLiteral("standard");
    // The clipboard window opens pinned, as after Ctrl+T: it stays up after a
    // paste, for pasting several entries one after another (a chat request,
    // 2026-11-27). Ctrl+T unpins it for that opening.
    bool clipboardKeepPinned = false;
    bool clipboardKeepPlace = false; // pasting from the history leaves the entry where it is (GitHub #122); off: it moves to the top
    // What was copied before, copied again, is a new entry (Ditto's "allow
    // duplicates", ClipStore::setKeepsDuplicates); off: the old one moves to the top.
    bool clipboardDuplicates = false;
    // Where the window opens: "caret" by the text caret or under a field of
    // ours, "pointer" always beside the mouse, over our fields too (GitHub
    // #105), "last" where its user last moved it (GitHub #376; Placement's
    // spot, kept per work area).
    QString clipboardOpenAt = QStringLiteral("caret");
    // A side preview left open comes back with the window next time (as before
    // GitHub #174); off: it closes with the window, as the hover preview does.
    bool clipboardPreviewRestore = false;
    // A link's preview reads its page, for the title and what the page says
    // of itself (GitHub #573, Clipboard::setLinkTitles): asked when the user
    // looks at the preview, never when the link is copied. Off: no page is
    // asked for.
    bool clipboardLinkTitles = true;
    // A text copied that holds a key or a token (secrets::find: sk-…,
    // ghp_…, a JWT, API_KEY=…) goes into the history kept from view, the
    // key down to its first and last four characters (GitHub #590: for a
    // screen shared or recorded). Pasted whole as ever; 显示内容 shows one.
    // Off by default: most people want to see what they copied.
    bool clipboardMaskSecrets = false;
    // The tab the window opens on (GitHub #404): "all", "last" (the one it
    // was left on), a kind ("text", "links", "images", "files"), "pinned"
    // (固定) or a group of the user's, "group:<id>". A group since removed
    // opens on 全部. Clipboard::tabKey.
    QString clipboardOpenTab = QStringLiteral("all");
    bool clipboardPauseInFullScreen = false; // only global opening hotkeys, not recording or menu actions (#121)
    // Opened over the caret (or a search box; Placement::above), the window
    // turned upside down: the newest entry by the caret, older ones upwards.
    bool clipboardFlipAbove = true;
    QString clipboardSearchBoxSide = QStringLiteral("near"); // near | far: the search box's end, by the caret or away from it
    // The window's search box; off, typing searches nothing and the row keeps only its buttons (feedback 2026-11-08).
    bool clipboardSearchBox = true;
    // 简洁样式: as Windows' own history, each row only what was copied; the window's buttons,
    // the rows' signs, sources and times, and the footer out of the way (feedback 2026-11-30).
    bool clipboardSimple = false;
    bool clipboardHoverPreview = true;
    bool clipboardRowButtons = true;
    // The clipboard's hotkey held after it opened the window, as Ditto's
    // "Move selection on open hot key" (GitHub #107, hotkeysteps): its key
    // again moves to the next older entry, letting go pastes it. Off: Win+V
    // pressed again closes the window, as Windows' own (and Win顺) always did.
    bool clipboardHoldToStep = false;
    // Into a program run as administrator, the index service's helper
    // presses the paste keys (GitHub #277); needs that service.
    bool clipboardPasteElevated = true;
    // Customizable keys inside the clipboard window (GitHub #530):
    // Clipboard/Keys/<id>, only those not at their default; empty is no key.
    ClipboardKeys clipboardKeys;

    // [Taskbar]: Win顺 in the place of Windows' search (see taskbar::)
    bool taskbarWinS = false; // Win+S opens it over the taskbar, instead of Windows' search (see winv::)
    // Win+Shift+S taken from Windows for the screenshot plugin (GitHub #820). Explorer
    // gives up every Win+S key at once: Win+S itself then goes on to Windows' search.
    bool winShiftS = false;
    bool taskbarStartTyping = false; // typing in the Start menu searches with Win顺 (TypeToSearch)
    bool taskbarSearchBox = false; // Win顺's own search box on the taskbar (taskbar::SearchBox)
    QString taskbarSearchBoxStyle = QStringLiteral("box"); // box | label | icon: the widest form it takes, as Windows' own
    QString taskbarSearchBoxSide = QStringLiteral("auto"); // auto | tray: where on the taskbar (taskbar::Side, GitHub #271)
    // Notification-area icon clicks (TrayAction.h): built-in action id or plugin:<id>/<key>.
    QString trayLeftAction = QStringLiteral("launcher");
    QString trayMiddleAction = QStringLiteral("settings");

    // [Capture]: the screenshot is a plugin of the plugin library since
    // 0.17 (winshun.capture, GitHub #138), with its settings in its own
    // capture.ini. What Win顺 keeps of the group: Enabled, read only, which
    // MovedPlugins acts on (the plugin installed and the group moved to it);
    // PrintScreenBefore (what PrintScreenKeyForSnippingEnabled was before an
    // older Win顺 took PrtScn: "absent" or the number), put back while the
    // plugin is not there to keep it (App::restorePrintScreen); Keyword,
    // typed first in the search box with a space after it: the screenshot
    // history (jt) of the clipboard history's screenshots, while the plugin
    // is on. Plugins' keywords alike give way to it; a web search's or a
    // favorite's alike is refused when set.
    bool captureEnabled = false;
    QString capturePrintScreenBefore;
    QString captureKeyword = QStringLiteral("jt");

    // [PasteFile]: 粘贴为文件 (the PasteEx request): the words or the
    // picture on the clipboard made a file in the folder shown, selected for
    // its name to be typed (src/stub/PasteAsFile, core/PasteFile). A card on
    // the 插件 page, off until turned on; while off, nothing of it runs.
    bool pasteFileEnabled = false;
    // Ctrl+V on the files of an Explorer folder or the desktop, when what is
    // copied is words or a picture and no files: Explorer pastes nothing then
    // (TypeToSearch).
    bool pasteFileCtrlV = true;
    bool pasteFileMenu = true; // "粘贴为文件" in the right-click menu of a folder's empty space (shellmenu::)

    // The web plugin's editable data, kept in [Plugin.winshun.web] Setting.*.
    // Loaded regardless of enabled/installed state, so disabling loses no data.
    // Keywords the user gives web pages ("gh" opens GitHub, "gh
    // WinShun" searches it; see WebShortcut). At first just one, "winshun".
    // Written as an array: size=, 1\Keyword=, 1\Name=, 1\Url=, 1\Home=,
    // 1\Icon=, 1\Suggest= (written even empty: an entry without it is one
    // from before suggestions, and gets the one Win顺 knows for its site).
    WebShortcuts webShortcuts;
    // Suggestions=: the sites' search suggestions under a keyword's search
    // (WebSuggester). On: only words typed after a site's keyword go out,
    // to that site, which the user is about to search anyway.
    bool webSuggestions = true;
    // The program the sites open in, its full path; empty: Windows' default
    // browser (the web plugin's "browser").
    QString webBrowser;
    // Nothing found on this PC: a row that searches the first site of the
    // list for the words typed, so Enter looks them up (GitHub #320).
    bool webFallback = true;

    // [Shares]: network shares searched too, written as an array: size=,
    // 1\Path=, 1\Name=. A mapped drive (Z:\...) is kept as the share it maps.
    QList<NetworkShare> shares;

    // [Network]: how shares are read
    // Read in full again, also when the server tells of changes: Samba (most NAS)
    // tells only of those made over the network, and some tell of none while
    // seeming to. 0: on start only.
    int networkVerifyHours = 1;
    int networkVerifyHoursUnwatched = 1; // when it does not
    int networkThreads = 16; // folders read at a time from a server (half that when verifying)
    QStringList networkExcludedNames; // folders NAS boxes and Macs keep for themselves; on top of [Index]
    QStringList networkExcludedFiles; // file names left out on shares; '*' at the start only
    // Global automatic scan window for all network/WSL locations unless overridden per location.
    bool networkScanScheduled = false;
    int networkScanFrom = 22 * 60;
    int networkScanUntil = 7 * 60;

    // [Mcp]: AI clients (Claude, Cursor, VS Code …) use Win顺 through
    // WinShunMcp.exe (src/mcp). The switch covers the read-only tools (off
    // until a client is connected from the settings, which turns it on);
    // opening things and reading the clipboard history have switches of their own.
    bool mcp = false;
    bool mcpAllowOpen = false; // open_item, show_in_folder
    bool mcpClipboard = false; // clipboard_history, clipboard_get, screenshot_history
    // Screenshot=: take_screenshot; even on, every call waits for the user
    // to click 允许 on the screen (App::confirmScreenshot).
    bool mcpScreenshot = false;
    QStringList mcpExcludedPaths; // folders AI never sees, on top of the index's exclusions
    // Plugins=: the plugins' commands as tools (plugin::AiBridge; queries
    // only); PluginActions=: their actions too (plugin_<id>_<command>_run).
    bool mcpPlugins = false;
    bool mcpPluginActions = false;
    // Settings=: whether AI may change Win顺's settings (change_settings, see
    // AiSettings): ask (the user allows each change on the screen), auto
    // (changes at once, the user is told and can undo) or off. Never
    // changed by an AI: only the user's own click sets it.
    QString mcpSettings = QStringLiteral("ask");

    // [Plugins]: the plugin system's own (the plugin design, §5.5).
    bool pluginDeveloperMode = false; // DeveloperMode=: the log pane, scripts reloaded as they change
    // GalleryHidden=: the library's plugins put away as 不感兴趣 (GitHub #442), by id;
    // one installed all the same shows as any other.
    QStringList pluginGalleryHidden;
    // GalleryOrder=: how the library is ordered (its 排序): installs (the
    // most installed first), newest (the last listed) or updated.
    QString pluginGalleryOrder = QStringLiteral("installs");
    bool pluginBuiltinsExpanded = false; // BuiltinsExpanded=: keep installed plugins within reach
    int pluginMaxResident = 8; // MaxResident=: resident plugins running at once, the longest unused leaving past it; 0: no limit (GitHub #252)

    // [Plugin.<id>]: one section per plugin the user set anything for.
    QList<PluginConfig> plugins;
    const PluginConfig* plugin(QStringView id) const; // nothing when the user set nothing for it
    PluginConfig& pluginConfig(const QString& id); // the section, made when there is none
    const WebShortcuts& webShortcutsInUse() const; // Disabled plugin data reserves no keywords.

    static Settings defaults();
    static bool exists(); // false on the very first run

    // WinShun.ini is written on ini::write()'s thread (QSettings' sync may
    // wait 30 s for its lock file; diagnostics 2026-11-30). load() reads what
    // this program asked to be written so far (it waits for that, up to 3 s).
    void load();
    void save() const;
    // What follows from the other settings, after load() and each edit
    // (App::settingsEdited): the content index's 暂停 goes with the index it
    // held, so that one turned off, cleared and on again is read at once.
    void settle()
    {
        if (!contentSearch || !contentIndex)
            contentIndexPaused = false;
    }
    // Waits up to 3 s: false when it could not be written (the welcome screen
    // must not continue after a failed save); still on its way then: true.
    bool saveChecked() const;
    void writeTo(QSettings& s) const; // every key, as save() writes them

    bool operator==(const Settings&) const = default;

    // Win顺's own folders, as the index names them (OwnFolders). A drive's root
    // is never one (an empty drive chosen for the index): that would leave the
    // whole drive out.
    [[nodiscard]] OwnFolders ownFolders() const;
    // Those of them the index leaves out: not the data folder with searchOwnData.
    [[nodiscard]] OwnFolders unindexedFolders() const;
    // What the index leaves out. With everythingCompat, the folders the user
    // excluded are not left out of it but of Win顺's own searches
    // (hiddenRules; GitHub #351): the programs asking over the Everything
    // interface see the disks whole (Total Commander's folder sizes). A
    // whole drive stays out (a cloud drive mounted as a disk, GitHub #17).
    CrawlRules crawlRules() const;
    CrawlRules hiddenRules() const; // only its excluded paths and names; none without everythingCompat
    ShareIndexer::Options shareOptions() const;
    ShareScan effectiveShareScan(const NetworkShare& share) const noexcept;
    ContentSizeLimits contentSizeLimits() const;
    QString indexDir() const; // indexFolder expanded, with native separators; dataDir() when it is empty
    // indexFolders as IndexService takes them (Options::folders): expanded,
    // full, the drive letter upper case, "D:" for a whole drive. Network
    // places (a share, a mapped drive) are left out: those are 网络共享's.
    std::vector<std::wstring> indexFolderPaths() const;
    static std::wstring indexFolderPath(const QString& folder); // one of them; empty when it is left out
    // Cleans a typed/pasted/dropped folder path (trims whitespace, strips
    // matching surrounding quotes, converts file:/// URLs, native separators,
    // removes trailing backslash except drive root) without expanding %VAR% (#421).
    static QString cleanFolderPath(const QString& text);
    // True when `text` contains a %VAR% environment variable reference.
    static bool hasEnvVar(QStringView text);
    // If `text` contains %VAR% and expands cleanly to a different path with no
    // unresolved %VAR% remaining, returns that expanded path; otherwise empty.
    static QString resolvedEnvPath(const QString& text);
    // Normalized expanded comparison key for an excluded folder path: as the
    // index names the folder, so one on a mapped drive is its share's
    // ("Z:\rushes" -> "\\nas\video\rushes").
    static std::wstring excludedCompareKey(const QString& path);
    // Whether a share (NetworkShare::path) lies in a folder of excludedPaths,
    // or is one: it is then not read (shareOptions() leaves it out).
    bool excludesShare(const QString& share) const;
    // GitHub #52: the first time only the chosen folders are indexed, a list
    // never set (indexFoldersChosen) is taken for good as it is: the
    // account's known folders as load() found them, or as changed since.
    // True when it was (to be saved). Not while it is empty (the known
    // folders all on a server, say): until then, it follows them.
    bool chooseDefaultIndexFolders();
    // Whether only indexFolders are indexed now (App::foldersInEffect).
    // Never while the disks are read whole (`walked` false: through the index
    // service, or as administrator), nor with drives. While the index service
    // is wanted and only on its way (stopped, starting, not answering yet),
    // whole disks for folders and auto alike: the chosen folders alone would
    // drop the rest of each disk, to be read again once the service is there
    // (at every login, when Win顺 comes up first). Else folders; auto only
    // when the walk is for good: told to walk, or the service not installed
    // or disabled and Win顺 not running as administrator.
    bool foldersInEffect(bool walked, bool elevated, bool serviceWanted, ntfs::ServiceState service) const;
    // The folders a new list starts with (GitHub #52): the user's desktop,
    // documents, downloads, pictures, videos and music, and OneDrive's root;
    // none inside another (OneDrive's root holds a desktop it backs up),
    // none that is not there, none on a network.
    static QStringList defaultIndexFolders();
    // ... the same known folders by name (桌面, 文档 …), on a network too,
    // for the settings to offer: {name, path, network}.
    struct KnownFolder {
        enum Id { Other, Desktop, Downloads };
        QString name; // translated
        QString path; // native separators
        bool network = false; // a share or a mapped drive: 网络共享's
        Id id = Other;
    };
    static std::vector<KnownFolder> knownFolders();
    static QString localDocuments(); // 文档; empty when it is on a server
    // A share's place, not one of this PC's disks: "\\host\..." or on a mapped drive.
    static bool isNetworkPath(const QString& path);

    // Whether a picture handed to clipboard_add_image goes into the clipboard history.
    // Non-screenshot pictures follow clipboardImages; Win顺 screenshots follow
    // clipboardScreenshots ("all", "copied", "off") independently.
    bool shouldRecordClipboardImage(bool copy, bool screenshot, bool paused = false) const noexcept
    {
        if (!clipboard || paused)
            return false;
        if (!screenshot)
            return clipboardImages;
        if (clipboardScreenshots == QLatin1StringView("all"))
            return true;
        if (clipboardScreenshots == QLatin1StringView("copied"))
            return copy;
        return false;
    }

    static QString filePath();
    static QString storedRenderer(); // just [Launcher] Renderer; works before QGuiApplication exists
    static QString resolveRenderer(const QString& renderer); // anything but software or d3d11 (an old "auto") -> defaultRenderer()
    static QString defaultRenderer(); // d3d11 with 8 GB of RAM or more, else software
    static bool lowMemory(); // 16 GB of RAM or less: transparency starts off
    static QString dataDir(); // %LOCALAPPDATA%\WinShun, or the profile's folder
    // The hidden --profile <folder>: the settings and all data in that folder
    // instead, for screenshots of made-up files with a history and clipboard
    // of their own (tools/make_screenshots.py). Before anything reads them.
    static void useProfile(const QString& folder);
    static QString profile(); // empty without --profile
    // A portable copy (GitHub #19): "data" beside WinShun.exe, when that
    // folder exists, else empty. Used as the profile; works before
    // QCoreApplication exists.
    static QString portableFolder();
    // `profile` is this portable copy's own "data" folder (what portableFolder()
    // gave). So too when a restart or an elevated start names it with --profile
    // (main.cpp adds that for every profile): still the same portable copy, not
    // a test run of another one (GitHub #655).
    static bool isPortableProfile(const QString& profile, const QString& portableFolder);
    // A portable copy that is removed by deleting its folder (not Scoop's,
    // whose uninstall cleans up). A new one adds nothing to Windows unless
    // asked: no right-click entries, no winshun:// (GitHub #643); and the
    // settings offer 清理并退出. Told once at start, before anything loads.
    static void setRemovedByDeleting(bool on);
    static bool removedByDeleting();
    static bool windowsClipboardHistory();// Windows' own clipboard history is on (Settings > System > Clipboard)
    static bool hasClipboardSettings(); // the file has a [Clipboard] section: written by a version with the clipboard history
    static QString resolveLanguage(const QString& language); // Windows display language, falling back to en
    // What is typed or written for a share, as it is kept: "\\host" (all SMB
    // shares on that server) or "\\host\share[\folder]" (a mapped drive's share
    // instead of the letter); empty when it is no share or SMB server.
    static QString sharePath(const QString& text);
};

} // namespace ws
