#pragma once
#include "platform/OcrPackage.h"

#include "ClipImport.h"
#include "IndexService.h"
#include "ReceivedFolders.h"
#include "Settings.h"
#include "Unc.h"
#include "Wsl.h"

#include <QDir>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <vector>

class QTimer;

namespace ws {

class CliSetup;
class FavoritesSettings;
class UserAppsSettings;
class PluginSettings;
class HealthMonitor;
class OcrPackage;
class ShortcutCapture;
class SystemCatalog;

// The view-model behind the settings window. Every change is saved right
// away and reported through edited(); there is no OK / Cancel step.
class SettingsEditor : public QObject {
    Q_OBJECT
    Q_MOC_INCLUDE("HealthMonitor.h")
    Q_MOC_INCLUDE("UserAppsSettings.h")
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(bool doubleCtrl READ doubleCtrl WRITE setDoubleCtrl NOTIFY changed FINAL)
    Q_PROPERTY(QString doubleTapAction READ doubleTapAction WRITE setDoubleTapAction NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList doubleTapActions READ doubleTapActions NOTIFY doubleTapActionsChanged FINAL)
    Q_PROPERTY(QString doubleTapKey READ doubleTapKey WRITE setDoubleTapKey NOTIFY changed FINAL) // ctrl | alt | shift
    // Why a double tap goes unheard over administrators' windows now, said
    // under it; empty while it is heard there (App::refreshDoubleTapNote).
    Q_PROPERTY(QString doubleTapNote READ doubleTapNote NOTIFY doubleTapNoteChanged FINAL)
    Q_PROPERTY(QString doubleCtrlKey READ doubleCtrlKey WRITE setDoubleCtrlKey NOTIFY changed FINAL) // both | left | right
    // The Ctrl PowerToys' Find My Mouse also opens on with a double tap,
    // when that is one Win顺 listens to as well: left | right; empty when
    // none (refreshDoubleCtrlClash).
    Q_PROPERTY(QString doubleCtrlClash READ doubleCtrlClash NOTIFY doubleCtrlClashChanged FINAL)
    // Pulse runs and takes a double Ctrl too, which Win顺 listens to.
    Q_PROPERTY(bool pulseCtrlClash READ pulseCtrlClash NOTIFY doubleCtrlClashChanged FINAL)
    Q_PROPERTY(bool doubleCtrlPauseInGames READ doubleCtrlPauseInGames WRITE setDoubleCtrlPauseInGames NOTIFY changed FINAL)
    Q_PROPERTY(bool doubleCtrlPauseInFullScreen READ doubleCtrlPauseInFullScreen WRITE setDoubleCtrlPauseInFullScreen
            NOTIFY changed FINAL)
    Q_PROPERTY(QStringList doubleCtrlExcludedApps READ doubleCtrlExcludedApps NOTIFY changed FINAL)
    Q_PROPERTY(QString hotkey READ hotkey WRITE setHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString panelHotkey READ panelHotkey WRITE setPanelHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString panelHotkeyError READ panelHotkeyError NOTIFY hotkeyErrorChanged FINAL)
    Q_PROPERTY(QString settingsHotkey READ settingsHotkey WRITE setSettingsHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString settingsHotkeyError READ settingsHotkeyError NOTIFY hotkeyErrorChanged FINAL)
    Q_PROPERTY(QString shortcutAgain READ shortcutAgain WRITE setShortcutAgain NOTIFY changed FINAL) // close | panel
    Q_PROPERTY(QString hotkeyError READ hotkeyError NOTIFY hotkeyErrorChanged FINAL)
    Q_PROPERTY(bool recordingHotkey READ recordingHotkey WRITE setRecordingHotkey NOTIFY recordingHotkeyChanged FINAL)
    Q_PROPERTY(bool autostart READ autostart WRITE setAutostart NOTIFY autostartChanged FINAL)
    Q_PROPERTY(bool recordHistory READ recordHistory WRITE setRecordHistory NOTIFY changed FINAL)
    Q_PROPERTY(bool rememberAdmin READ rememberAdmin WRITE setRememberAdmin NOTIFY changed FINAL)
    Q_PROPERTY(int historyCount READ historyCount NOTIFY historyCountChanged FINAL)
    // The launcher is wider or narrower than at first (dragged at its edge; Placement).
    Q_PROPERTY(bool launcherWidthSet READ launcherWidthSet NOTIFY launcherWidthSetChanged FINAL)
    Q_PROPERTY(bool dialogJump READ dialogJump WRITE setDialogJump NOTIFY changed FINAL)
    Q_PROPERTY(QString dialogJumpHotkey READ dialogJumpHotkey WRITE setDialogJumpHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString dialogJumpHotkeyError READ dialogJumpHotkeyError NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBar READ dialogBar WRITE setDialogBar NOTIFY changed FINAL)
    Q_PROPERTY(QString dialogBarPlace READ dialogBarPlace WRITE setDialogBarPlace NOTIFY changed FINAL)
    // What the dialog bar searches: "all" (the whole PC), "first" (the
    // dialog's folder first, then everywhere else) or "only" (that folder,
    // GitHub #286). "only" keeps the other one for Ctrl+Shift+D to go back to.
    Q_PROPERTY(QString dialogBarScope READ dialogBarScope WRITE setDialogBarScope NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBarSuggestions READ dialogBarSuggestions WRITE setDialogBarSuggestions NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBarSuggestOpen READ dialogBarSuggestOpen WRITE setDialogBarSuggestOpen NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBarSuggestClipboard READ dialogBarSuggestClipboard WRITE setDialogBarSuggestClipboard NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBarSuggestFavorites READ dialogBarSuggestFavorites WRITE setDialogBarSuggestFavorites NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBarSuggestRecent READ dialogBarSuggestRecent WRITE setDialogBarSuggestRecent NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogBarHover READ dialogBarHover WRITE setDialogBarHover NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogTyping READ dialogTyping WRITE setDialogTyping NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogAutoJump READ dialogAutoJump WRITE setDialogAutoJump NOTIFY changed FINAL)
    Q_PROPERTY(QString dialogAutoJumpWhen READ dialogAutoJumpWhen WRITE setDialogAutoJumpWhen NOTIFY changed FINAL)
    Q_PROPERTY(bool dialogRememberFolder READ dialogRememberFolder WRITE setDialogRememberFolder NOTIFY changed FINAL)
    Q_PROPERTY(QStringList dialogBarExcludedApps READ dialogBarExcludedApps NOTIFY changed FINAL)
    // Where folders open (Settings::fileManager), and what there is to choose
    // from: "explorer" and the others installed, looked for again as the
    // window comes to the front (refreshFileManagers).
    Q_PROPERTY(QString fileManager READ fileManager WRITE setFileManager NOTIFY changed FINAL)
    Q_PROPERTY(QStringList fileManagers READ fileManagers NOTIFY fileManagersChanged FINAL)
    // The command lines of "custom" (Settings::fileManagerOpenCommand,
    // fileManagerRevealCommand), and what is wrong with them: no open
    // command, a program not found (empty: nothing).
    Q_PROPERTY(QString fileManagerOpenCommand READ fileManagerOpenCommand WRITE setFileManagerOpenCommand NOTIFY changed FINAL)
    Q_PROPERTY(QString fileManagerRevealCommand READ fileManagerRevealCommand WRITE setFileManagerRevealCommand NOTIFY changed FINAL)
    Q_PROPERTY(QString fileManagerProblem READ fileManagerProblem NOTIFY changed FINAL)
    Q_PROPERTY(bool openInOriginTab READ openInOriginTab WRITE setOpenInOriginTab NOTIFY changed FINAL)
    Q_PROPERTY(bool explorerMenu READ explorerMenu WRITE setExplorerMenu NOTIFY changed FINAL)
    Q_PROPERTY(bool explorerPinPicture READ explorerPinPicture WRITE setExplorerPinPicture NOTIFY changed FINAL)
    Q_PROPERTY(bool explorerHangPicture READ explorerHangPicture WRITE setExplorerHangPicture NOTIFY changed FINAL)
    Q_PROPERTY(bool uriProtocol READ uriProtocol WRITE setUriProtocol NOTIFY changed FINAL)
    Q_PROPERTY(bool removedByDeleting READ removedByDeleting CONSTANT FINAL) // a portable copy: 清理并退出 is there
    Q_PROPERTY(bool explorerTyping READ explorerTyping WRITE setExplorerTyping NOTIFY changed FINAL)
    Q_PROPERTY(bool explorerTypingFrame READ explorerTypingFrame WRITE setExplorerTypingFrame NOTIFY changed FINAL)
    Q_PROPERTY(bool desktopTyping READ desktopTyping WRITE setDesktopTyping NOTIFY changed FINAL)
    Q_PROPERTY(bool spacePreview READ spacePreview WRITE setSpacePreview NOTIFY changed FINAL)
    Q_PROPERTY(bool spacePreviewFolders READ spacePreviewFolders WRITE setSpacePreviewFolders NOTIFY changed FINAL)
    Q_PROPERTY(QStringList spacePreviewSkipTypes READ spacePreviewSkipTypes NOTIFY changed FINAL)
    Q_PROPERTY(bool opusTyping READ opusTyping WRITE setOpusTyping NOTIFY changed FINAL)
    Q_PROPERTY(bool oneCommanderTyping READ oneCommanderTyping WRITE setOneCommanderTyping NOTIFY changed FINAL)
    Q_PROPERTY(bool arkeTyping READ arkeTyping WRITE setArkeTyping NOTIFY changed FINAL)
    Q_PROPERTY(bool everythingCompat READ everythingCompat WRITE setEverythingCompat NOTIFY changed FINAL)
    Q_PROPERTY(QString opusTypingScope READ opusTypingScope WRITE setOpusTypingScope NOTIFY changed FINAL) // folder | all (GitHub #82)
    Q_PROPERTY(QString folderTyping READ folderTyping WRITE setFolderTyping NOTIFY changed FINAL) // first | only | level (GitHub #110, #182)
    // The folder menu on a double click (Settings::folderMenu: on unless "off").
    Q_PROPERTY(bool folderMenu READ folderMenu WRITE setFolderMenu NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuDouble READ folderMenuDouble WRITE setFolderMenuDouble NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuMiddle READ folderMenuMiddle WRITE setFolderMenuMiddle NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuExplorer READ folderMenuExplorer WRITE setFolderMenuExplorer NOTIFY changed FINAL)
    // The groups it lists (GitHub #51); the last one on cannot be switched off.
    Q_PROPERTY(bool folderMenuFavorites READ folderMenuFavorites WRITE setFolderMenuFavorites NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuRecent READ folderMenuRecent WRITE setFolderMenuRecent NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuWindows READ folderMenuWindows WRITE setFolderMenuWindows NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuFavoriteFolders READ folderMenuFavoriteFolders WRITE setFolderMenuFavoriteFolders NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuFavoriteFiles READ folderMenuFavoriteFiles WRITE setFolderMenuFavoriteFiles NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuFavoriteApps READ folderMenuFavoriteApps WRITE setFolderMenuFavoriteApps NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuFavoritePlaces READ folderMenuFavoritePlaces WRITE setFolderMenuFavoritePlaces NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuFavoriteCommands READ folderMenuFavoriteCommands WRITE setFolderMenuFavoriteCommands NOTIFY changed FINAL)
    Q_PROPERTY(int folderMenuFavoritesInline READ folderMenuFavoritesInline WRITE setFolderMenuFavoritesInline NOTIFY changed FINAL)
    Q_PROPERTY(int folderMenuRecentInline READ folderMenuRecentInline WRITE setFolderMenuRecentInline NOTIFY changed FINAL)
    Q_PROPERTY(int folderMenuWindowsInline READ folderMenuWindowsInline WRITE setFolderMenuWindowsInline NOTIFY changed FINAL)
    // The actions under the lists (GitHub #200).
    Q_PROPERTY(bool folderMenuItemSearch READ folderMenuItemSearch WRITE setFolderMenuItemSearch NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuItemCopyPath READ folderMenuItemCopyPath WRITE setFolderMenuItemCopyPath NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuItemCmd READ folderMenuItemCmd WRITE setFolderMenuItemCmd NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuItemPowerShell READ folderMenuItemPowerShell WRITE setFolderMenuItemPowerShell NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuItemFavorite READ folderMenuItemFavorite WRITE setFolderMenuItemFavorite NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuItemSettings READ folderMenuItemSettings WRITE setFolderMenuItemSettings NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuFiles READ folderMenuFiles WRITE setFolderMenuFiles NOTIFY changed FINAL)
    // The folder menu in Directory Opus, which runs commands of its settings
    // on a double and a middle click on blank space (refreshOpusFolderMenu):
    // on | stale (another copy's WinShunSearch.exe, or the command of before
    // GitHub #416) | off | taken (a command of the user's own:
    // opusFolderMenuTaken) | manual (no settings file, or one not understood:
    // set up by hand) | busy (setOpusFolderMenu at work).
    Q_PROPERTY(QString opusFolderMenu READ opusFolderMenu NOTIFY opusFolderMenuChanged FINAL)
    Q_PROPERTY(QString opusFolderMenuTaken READ opusFolderMenuTaken NOTIFY opusFolderMenuChanged FINAL)
    Q_PROPERTY(QString opusFolderMenuProblem READ opusFolderMenuProblem NOTIFY opusFolderMenuChanged FINAL)
    Q_PROPERTY(bool opusRunning READ opusRunning NOTIFY opusFolderMenuChanged FINAL) // setting it restarts Opus
    Q_PROPERTY(bool folderMenuDesktop READ folderMenuDesktop WRITE setFolderMenuDesktop NOTIFY changed FINAL)
    Q_PROPERTY(bool folderMenuArke READ folderMenuArke WRITE setFolderMenuArke NOTIFY changed FINAL)
    // Space in Arke shows Win顺's preview (GitHub #669): whether Arke's
    // 空格键用的预览程序 is this copy's command (read again as the window
    // comes to the front).
    Q_PROPERTY(bool arkePreviewConnected READ arkePreviewConnected NOTIFY arkePreviewChanged FINAL)
    // The hotkey that brings the folder menu up anywhere (GitHub #25); its
    // error as the app found it (taken, not understood), like hotkeyError.
    Q_PROPERTY(QString folderMenuHotkey READ folderMenuHotkey WRITE setFolderMenuHotkey NOTIFY changed FINAL)
    Q_PROPERTY(bool dropPie READ dropPie WRITE setDropPie NOTIFY changed FINAL) // 拖放圆盘
    Q_PROPERTY(QString dropPieHotkey READ dropPieHotkey WRITE setDropPieHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString dropPieHotkeyError READ dropPieHotkeyError NOTIFY hotkeyErrorChanged FINAL)
    Q_PROPERTY(QString folderMenuHotkeyError READ folderMenuHotkeyError NOTIFY hotkeyErrorChanged FINAL)
    // 粘贴为纯文本 anywhere (GitHub #408); empty = none.
    Q_PROPERTY(QString pastePlainHotkey READ pastePlainHotkey WRITE setPastePlainHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString pastePlainHotkeyError READ pastePlainHotkeyError NOTIFY hotkeyErrorChanged FINAL)
    // The screenshot history's keyword (jt): set through saveCaptureKeyword.
    Q_PROPERTY(QString captureKeyword READ captureKeyword NOTIFY changed FINAL)
    // The screenshot plugin, as App reads it: installed, on (the history works), and the shortcuts it holds.
    Q_PROPERTY(bool screenshotInstalled READ screenshotInstalled NOTIFY screenshotPluginChanged FINAL)
    Q_PROPERTY(bool screenshotHistory READ screenshotHistory NOTIFY screenshotPluginChanged FINAL)
    Q_PROPERTY(QStringList screenshotHotkeys READ screenshotHotkeys NOTIFY screenshotPluginChanged FINAL)
    // 粘贴为文件's card on the 插件 page ([PasteFile]): its switch, Ctrl+V in
    // Explorer and on the desktop, the right-click menu's verb.
    Q_PROPERTY(bool pasteFileEnabled READ pasteFileEnabled WRITE setPasteFileEnabled NOTIFY changed FINAL)
    Q_PROPERTY(bool pasteFileCtrlV READ pasteFileCtrlV WRITE setPasteFileCtrlV NOTIFY changed FINAL)
    Q_PROPERTY(bool pasteFileMenu READ pasteFileMenu WRITE setPasteFileMenu NOTIFY changed FINAL)
    Q_PROPERTY(bool includeRemovableDrives READ includeRemovableDrives WRITE setIncludeRemovableDrives NOTIFY changed FINAL)
    Q_PROPERTY(bool searchOwnData READ searchOwnData WRITE setSearchOwnData NOTIFY changed FINAL)
    Q_PROPERTY(bool rescanOnStartup READ rescanOnStartup WRITE setRescanOnStartup NOTIFY changed FINAL)
    // 索引方式 (Settings::indexAccess, GitHub #21): auto | service | direct |
    // walk, and, as the app has it (setIndexAccessState): the way in use
    // (direct | service | walk) and what it says, notes worth reading, what
    // this copy and account can offer (direct wants an administrator; the
    // service's install buttons are a portable copy's), and how installing
    // or uninstalling the service goes.
    Q_PROPERTY(QString indexAccess READ indexAccess WRITE setIndexAccess NOTIFY changed FINAL)
    Q_PROPERTY(QString indexAccessEffective READ indexAccessEffective NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(QString indexAccessStatus READ indexAccessStatus NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(QString indexAccessNote READ indexAccessNote NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool isAdministrator READ isAdministrator NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool isElevated READ isElevated NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool isPortable READ isPortable NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceInstalled READ indexServiceInstalled NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceShipped READ indexServiceShipped NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceBusy READ indexServiceBusy NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(QString indexServiceState READ indexServiceState NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceInstallable READ indexServiceInstallable NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceBinaryMissing READ indexServiceBinaryMissing NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceUnsafeLocation READ indexServiceUnsafeLocation NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceUnreachable READ indexServiceUnreachable NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(QString indexServiceMessage READ indexServiceMessage NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool indexServiceUpdatable READ indexServiceUpdatable NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(QString indexServiceVersion READ indexServiceVersion NOTIFY indexAccessStateChanged FINAL)
    // 索引哪些地方 (Settings::indexScope, GitHub #52): auto | drives | folders,
    // and, as the app has it (setIndexAccessState): only the chosen folders
    // are indexed now, they could be (not while the disks are read whole, by
    // the index service or 管理员直读), and what that comes to, said.
    Q_PROPERTY(QString indexScope READ indexScope WRITE setIndexScope NOTIFY changed FINAL)
    Q_PROPERTY(bool allDrives READ allDrives WRITE setAllDrives NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList drives READ drives NOTIFY drivesChanged FINAL)
    Q_PROPERTY(bool foldersInEffect READ foldersInEffect NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(bool foldersPossible READ foldersPossible NOTIFY indexAccessStateChanged FINAL)
    Q_PROPERTY(QString indexScopeStatus READ indexScopeStatus NOTIFY indexAccessStateChanged FINAL)
    // The chosen folders, each as a ShareCard shows it: {path, name, tone (ok
    // | busy | idle | warn | error), status, busy, verifiable, network,
    // signIn, suspect}, as the app reports them (setFolderStatuses). The
    // known folders not chosen yet: [{name, path, network}].
    Q_PROPERTY(QVariantList folders READ folders NOTIFY foldersChanged FINAL)
    Q_PROPERTY(QVariantList commonFolders READ commonFolders NOTIFY foldersChanged FINAL)
    Q_PROPERTY(int folderVerifyHours READ folderVerifyHours WRITE setFolderVerifyHours NOTIFY changed FINAL)
    Q_PROPERTY(bool followIndexedLinks READ followIndexedLinks WRITE setFollowIndexedLinks NOTIFY changed FINAL)
    Q_PROPERTY(QStringList excludedPaths READ excludedPaths NOTIFY changed FINAL) // expanded, for display
    Q_PROPERTY(QStringList excludedNames READ excludedNames NOTIFY changed FINAL)
    Q_PROPERTY(QStringList excludedTypes READ excludedTypes NOTIFY changed FINAL)
    Q_PROPERTY(QStringList excludedFileNames READ excludedFileNames NOTIFY changed FINAL)
    Q_PROPERTY(bool contentSearch READ contentSearch WRITE setContentSearch NOTIFY changed FINAL)
    Q_PROPERTY(QStringList contentExtensions READ contentExtensions NOTIFY changed FINAL)
    // Size limits in MB by kind of file (ContentSizeLimits::Kind: text, code, data),
    // and the listed extensions of each kind (".c .cpp .h").
    Q_PROPERTY(QList<double> contentMaxSizeMB READ contentMaxSizeMB NOTIFY changed FINAL)
    Q_PROPERTY(QStringList contentKindExtensions READ contentKindExtensions NOTIFY changed FINAL)
    Q_PROPERTY(bool contentIndex READ contentIndex WRITE setContentIndex NOTIFY changed FINAL)
    Q_PROPERTY(bool contentIndexPaused READ contentIndexPaused WRITE setContentIndexPaused NOTIFY changed FINAL)
    Q_PROPERTY(bool contentIndexWhenIdle READ contentIndexWhenIdle WRITE setContentIndexWhenIdle NOTIFY changed FINAL)
    Q_PROPERTY(bool contentInLowPriority READ contentInLowPriority WRITE setContentInLowPriority NOTIFY changed FINAL)
    Q_PROPERTY(QStringList contentFolders READ contentFolders NOTIFY changed FINAL)
    Q_PROPERTY(bool contentDocuments READ contentDocuments WRITE setContentDocuments NOTIFY changed FINAL)
    // The content index's line under its row (PluginReport): the words, the
    // dot's tone (busy: being read, idle: paused or waiting, ok: there) and
    // how far this pass is (0…1; below 0: no bar).
    Q_PROPERTY(QString contentIndexStatus READ contentIndexStatus NOTIFY contentIndexStatusChanged FINAL)
    Q_PROPERTY(QString contentIndexTone READ contentIndexTone NOTIFY contentIndexStatusChanged FINAL)
    Q_PROPERTY(double contentIndexProgress READ contentIndexProgress NOTIFY contentIndexStatusChanged FINAL)
    // The 运行状况 page's readings and charts (App's HealthMonitor).
    Q_PROPERTY(ws::HealthMonitor* monitor READ monitor NOTIFY monitorChanged FINAL)
    // 结果列表
    // 文件和文件夹的顺序 as its tabs are: 0 files first, 1 folders first, 2 mixed.
    Q_PROPERTY(int kindOrder READ kindOrder WRITE setKindOrder NOTIFY changed FINAL)
    // 优先显示的文件类型 as shown and typed: "exe; bat; cmd"; written, read as
    // Settings::fileExtensions does (dots, spaces, commas, any case).
    Q_PROPERTY(QString preferredTypes READ preferredTypes WRITE setPreferredTypes NOTIFY changed FINAL)
    Q_PROPERTY(bool preferredTypesDefault READ preferredTypesDefault NOTIFY changed FINAL)
    Q_PROPERTY(QStringList preferredFolders READ preferredFolders NOTIFY changed FINAL)
    // Those of them the index does not hold (gone, left out, on a disk not indexed): no use now.
    Q_PROPERTY(QStringList idlePreferredFolders READ idlePreferredFolders NOTIFY idleFoldersChanged FINAL)
    // 最近修改 lists the files in these alone (Settings::newestFolders), those the
    // index does not hold, and the usual ones not chosen yet, a click away:
    // {name, paths}, 微信收到的文件 with a path for each account.
    Q_PROPERTY(QStringList newestFolders READ newestFolders NOTIFY changed FINAL)
    Q_PROPERTY(QStringList idleNewestFolders READ idleNewestFolders NOTIFY idleFoldersChanged FINAL)
    Q_PROPERTY(QVariantList newestFolderOffers READ newestFolderOffers NOTIFY changed FINAL)
    Q_PROPERTY(bool showModified READ showModified WRITE setShowModified NOTIFY changed FINAL)
    Q_PROPERTY(bool showModifiedTime READ showModifiedTime WRITE setShowModifiedTime NOTIFY changed FINAL)
    Q_PROPERTY(bool showFileSize READ showFileSize WRITE setShowFileSize NOTIFY changed FINAL)
    Q_PROPERTY(bool liveRefresh READ liveRefresh WRITE setLiveRefresh NOTIFY changed FINAL)
    Q_PROPERTY(bool typeCounts READ typeCounts WRITE setTypeCounts NOTIFY changed FINAL)
    Q_PROPERTY(bool typeKeywordSpace READ typeKeywordSpace WRITE setTypeKeywordSpace NOTIFY changed FINAL)
    Q_PROPERTY(bool doubleClickToOpen READ doubleClickToOpen WRITE setDoubleClickToOpen NOTIFY changed FINAL)
    Q_PROPERTY(bool defaultSystemMenu READ defaultSystemMenu WRITE setDefaultSystemMenu NOTIFY changed FINAL)
    Q_PROPERTY(bool clickPreviews READ clickPreviews WRITE setClickPreviews NOTIFY changed FINAL)
    Q_PROPERTY(bool tabEntersFavoriteFolder READ tabEntersFavoriteFolder WRITE setTabEntersFavoriteFolder NOTIFY changed FINAL)
    Q_PROPERTY(bool searchApps READ searchApps WRITE setSearchApps NOTIFY changed FINAL)
    Q_PROPERTY(bool searchWindows READ searchWindows WRITE setSearchWindows NOTIFY changed FINAL)
    Q_PROPERTY(bool matchChineseVariants READ matchChineseVariants WRITE setMatchChineseVariants NOTIFY changed FINAL)
    Q_PROPERTY(bool searchSystem READ searchSystem WRITE setSearchSystem NOTIFY changed FINAL)
    Q_PROPERTY(bool regexMode READ regexMode WRITE setRegexMode NOTIFY changed FINAL)
    Q_PROPERTY(QString fuzzyMode READ fuzzyMode WRITE setFuzzyMode NOTIFY changed FINAL) // off | fallback | on
    Q_PROPERTY(bool thumbnails READ thumbnails WRITE setThumbnails NOTIFY changed FINAL)
    // A result row's buttons (Settings::rowActions): those shown, in their
    // order; all there are, those shown first; and whether it is as it came.
    Q_PROPERTY(QStringList rowActions READ rowActions WRITE setRowActions NOTIFY changed FINAL)
    Q_PROPERTY(QStringList rowActionChoices READ rowActionChoices NOTIFY changed FINAL)
    Q_PROPERTY(bool rowActionsDefault READ rowActionsDefault NOTIFY changed FINAL)
    Q_PROPERTY(bool webSuggestions READ webSuggestions WRITE setWebSuggestions NOTIFY changed FINAL)
    Q_PROPERTY(bool webFallback READ webFallback WRITE setWebFallback NOTIFY changed FINAL)
    Q_PROPERTY(QString webBrowser READ webBrowser WRITE setWebBrowser NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList webBrowsers READ webBrowsers NOTIFY changed FINAL)
    Q_PROPERTY(QString sort READ sort WRITE setSort NOTIFY changed FINAL) // match | newest | oldest | name | folder | type | largest | smallest (kSortNames)
    Q_PROPERTY(QString startList READ startList WRITE setStartList NOTIFY changed FINAL) // opened | modified | none
    Q_PROPERTY(int recentItems READ recentItems WRITE setRecentItems NOTIFY changed FINAL)
    Q_PROPERTY(QString homeApps READ homeApps WRITE setHomeApps NOTIFY changed FINAL) // frequent | favorites | none
    Q_PROPERTY(int homeAppsHidden READ homeAppsHidden NOTIFY changed FINAL) // how many were taken out of the row
    Q_PROPERTY(int maxRows READ maxRows WRITE setMaxRows NOTIFY changed FINAL) // Settings::maxRows, 4..20
    Q_PROPERTY(bool mergeFileScope READ mergeFileScope WRITE setMergeFileScope NOTIFY changed FINAL)
    Q_PROPERTY(bool appsTab READ appsTab WRITE setAppsTab NOTIFY changed FINAL)
    Q_PROPERTY(QString queryHistoryKeys READ queryHistoryKeys WRITE setQueryHistoryKeys NOTIFY changed FINAL)
    Q_PROPERTY(bool queryHistoryHover READ queryHistoryHover WRITE setQueryHistoryHover NOTIFY changed FINAL)
    Q_PROPERTY(QString logoRightClick READ logoRightClick WRITE setLogoRightClick NOTIFY changed FINAL)
    Q_PROPERTY(bool searchLogo READ searchLogo WRITE setSearchLogo NOTIFY changed FINAL)
    Q_PROPERTY(bool favoritesOnStart READ favoritesOnStart WRITE setFavoritesOnStart NOTIFY changed FINAL)
    Q_PROPERTY(QString favoriteStyle READ favoriteStyle WRITE setFavoriteStyle NOTIFY changed FINAL) // list | tiles | icons
    Q_PROPERTY(bool favoriteTiles READ favoriteTiles NOTIFY changed FINAL)
    Q_PROPERTY(bool favoriteIconsOnly READ favoriteIconsOnly NOTIFY changed FINAL)
    Q_PROPERTY(int favoriteTileLines READ favoriteTileLines WRITE setFavoriteTileLines NOTIFY changed FINAL) // 1..10
    Q_PROPERTY(int clearAfterMinutes READ clearAfterMinutes WRITE setClearAfterMinutes NOTIFY changed FINAL) // -1=never, 0=every open, 1..1440=minutes closed
    Q_PROPERTY(QString openMode READ openMode WRITE setOpenMode NOTIFY changed FINAL) // box | panel | fullscreen
    Q_PROPERTY(bool autoPanelForContent READ autoPanelForContent WRITE setAutoPanelForContent NOTIFY changed FINAL)
    Q_PROPERTY(bool reopenWhereLeft READ reopenWhereLeft WRITE setReopenWhereLeft NOTIFY changed FINAL)
    Q_PROPERTY(bool pinnedOnTop READ pinnedOnTop WRITE setPinnedOnTop NOTIFY changed FINAL)
    Q_PROPERTY(bool keepPinned READ keepPinned WRITE setKeepPinned NOTIFY changed FINAL)
    Q_PROPERTY(bool pinnedCloses READ pinnedCloses WRITE setPinnedCloses NOTIFY changed FINAL)
    Q_PROPERTY(bool englishOnOpen READ englishOnOpen WRITE setEnglishOnOpen NOTIFY changed FINAL)
    Q_PROPERTY(int clipboardFillSeconds READ clipboardFillSeconds WRITE setClipboardFillSeconds NOTIFY changed FINAL) // seconds, 0: off
    Q_PROPERTY(QString numberKeys READ numberKeys WRITE setNumberKeys NOTIFY changed FINAL) // ctrl | alt | off
    Q_PROPERTY(QString numberHints READ numberHints WRITE setNumberHints NOTIFY changed FINAL) // held | always | off
    Q_PROPERTY(bool letterJump READ letterJump WRITE setLetterJump NOTIFY changed FINAL)
    Q_PROPERTY(bool letterJumpLauncherOnOpen READ letterJumpLauncherOnOpen WRITE setLetterJumpLauncherOnOpen NOTIFY changed FINAL)
    Q_PROPERTY(bool letterJumpDialogBarOnOpen READ letterJumpDialogBarOnOpen WRITE setLetterJumpDialogBarOnOpen NOTIFY changed FINAL)
    Q_PROPERTY(bool letterJumpClipboardOnOpen READ letterJumpClipboardOnOpen WRITE setLetterJumpClipboardOnOpen NOTIFY changed FINAL)
    Q_PROPERTY(int letterJumpOnOpenDelayMs READ letterJumpOnOpenDelayMs WRITE setLetterJumpOnOpenDelayMs NOTIFY changed FINAL)
    Q_PROPERTY(QString letterJumpKey READ letterJumpKey WRITE setLetterJumpKey NOTIFY changed FINAL) // auto | ctrl | alt | shift
    Q_PROPERTY(QString letterJumpKeys READ letterJumpKeys WRITE setLetterJumpKeys NOTIFY changed FINAL)
    Q_PROPERTY(QString defaultLetterJumpKeys READ defaultLetterJumpKeys CONSTANT FINAL)
    Q_PROPERTY(bool shortcutHelp READ shortcutHelp WRITE setShortcutHelp NOTIFY changed FINAL)
    Q_PROPERTY(bool footerHints READ footerHints WRITE setFooterHints NOTIFY changed FINAL)
    Q_PROPERTY(bool pureSearch READ pureSearch WRITE setPureSearch NOTIFY changed FINAL)
    Q_PROPERTY(bool panelListsAll READ panelListsAll WRITE setPanelListsAll NOTIFY changed FINAL)
    Q_PROPERTY(bool scopeButton READ scopeButton WRITE setScopeButton NOTIFY changed FINAL)
    Q_PROPERTY(bool openAnimation READ openAnimation WRITE setOpenAnimation NOTIFY changed FINAL)
    Q_PROPERTY(QString searchShadow READ searchShadow WRITE setSearchShadow NOTIFY changed FINAL) // standard | light | none
    Q_PROPERTY(bool rememberWindowSize READ rememberWindowSize WRITE setRememberWindowSize NOTIFY changed FINAL)
    Q_PROPERTY(QString settingsEdgeScroll READ settingsEdgeScroll WRITE setSettingsEdgeScroll NOTIFY changed FINAL) // off | light | standard | steady
    Q_PROPERTY(bool donateOnGleaningPage READ donateOnGleaningPage WRITE setDonateOnGleaningPage NOTIFY changed FINAL)
    Q_PROPERTY(QStringList gleaningSeenWorks READ gleaningSeenWorks NOTIFY changed FINAL) // ids of the works the 拾穗计划 page has shown
    Q_PROPERTY(bool hoverTips READ hoverTips WRITE setHoverTips NOTIFY changed FINAL)
    Q_PROPERTY(bool hoverTipsInterface READ hoverTipsInterface WRITE setHoverTipsInterface NOTIFY changed FINAL)
    Q_PROPERTY(bool hoverTipsActions READ hoverTipsActions WRITE setHoverTipsActions NOTIFY changed FINAL)
    Q_PROPERTY(bool hoverTipsPaths READ hoverTipsPaths WRITE setHoverTipsPaths NOTIFY changed FINAL)
    Q_PROPERTY(QString previewWith READ previewWith WRITE setPreviewWith NOTIFY changed FINAL) // auto | builtin
    Q_PROPERTY(QString previewHotkey READ previewHotkey WRITE setPreviewHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString previewHotkeyError READ previewHotkeyError NOTIFY changed FINAL)
    Q_PROPERTY(QString openHotkey READ openHotkey WRITE setOpenHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString openHotkeyError READ openHotkeyError NOTIFY changed FINAL)
    Q_PROPERTY(QString revealHotkey READ revealHotkey WRITE setRevealHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QString revealHotkeyError READ revealHotkeyError NOTIFY changed FINAL)
    Q_PROPERTY(QString terminalHotkey READ terminalHotkey NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList resultPrograms READ resultPrograms NOTIFY changed FINAL)
    Q_PROPERTY(QString fileActionError READ fileActionError NOTIFY changed FINAL)
    Q_PROPERTY(QString terminal READ terminal WRITE setTerminal NOTIFY changed FINAL) // Settings::terminal
    Q_PROPERTY(QString terminalCommand READ terminalCommand WRITE setTerminalCommand NOTIFY changed FINAL)
    // {id, name}: the terminals found on this computer (shell::installedTerminals), and the one
    // chosen if it is not among them any more. Read as the settings open.
    Q_PROPERTY(QVariantList terminals READ terminals CONSTANT FINAL)
    Q_PROPERTY(bool previewFollowsPointer READ previewFollowsPointer WRITE setPreviewFollowsPointer NOTIFY changed FINAL)
    Q_PROPERTY(bool previewRestore READ previewRestore WRITE setPreviewRestore NOTIFY changed FINAL)
    // Which of the chosen number keys are other programs' hotkeys, or Win顺's
    // own shortcuts, said for the user; empty when none (refreshNumberKeys).
    Q_PROPERTY(QString numberKeysNote READ numberKeysNote NOTIFY numberKeysNoteChanged FINAL)
    // 剪贴板
    Q_PROPERTY(bool clipboard READ clipboard WRITE setClipboard NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardWinV READ clipboardWinV WRITE setClipboardWinV NOTIFY changed FINAL)
    // Where taking Win+V over stands (set by the app): off | on | waiting
    // (Explorer still holds it: restart Explorer) | releasing (Explorer gets
    // it back once it restarts) | failed (the registry could not be written).
    Q_PROPERTY(QString winVState READ winVState NOTIFY winVStateChanged FINAL)
    Q_PROPERTY(bool canRestartExplorer READ canRestartExplorer NOTIFY winVStateChanged FINAL)
    Q_PROPERTY(QString clipboardHotkey READ clipboardHotkey WRITE setClipboardHotkey NOTIFY changed FINAL)
    // The clipboard's own double tap: the key as set (tapkey), its name, why
    // it does nothing or clashes (empty: it works), and the name of the one in
    // force (empty: none).
    Q_PROPERTY(QString clipboardDoubleTap READ clipboardDoubleTap WRITE setClipboardDoubleTap NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardDoubleTapName READ clipboardDoubleTapName NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardDoubleTapProblem READ clipboardDoubleTapProblem NOTIFY doubleCtrlClashChanged FINAL)
    Q_PROPERTY(QString clipboardTapInForce READ clipboardTapInForce NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardHotkeyError READ clipboardHotkeyError NOTIFY hotkeyErrorChanged FINAL)
    Q_PROPERTY(int clipboardMaxItems READ clipboardMaxItems WRITE setClipboardMaxItems NOTIFY changed FINAL)
    Q_PROPERTY(int clipboardMaxDays READ clipboardMaxDays WRITE setClipboardMaxDays NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardMissingFiles READ clipboardMissingFiles WRITE setClipboardMissingFiles NOTIFY changed FINAL) // keep | hide | clean
    Q_PROPERTY(bool clipboardImages READ clipboardImages WRITE setClipboardImages NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardPrivateWindows READ clipboardPrivateWindows WRITE setClipboardPrivateWindows NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardCopySound READ clipboardCopySound WRITE setClipboardCopySound NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardScreenshots READ clipboardScreenshots WRITE setClipboardScreenshots NOTIFY changed FINAL) // all | copied | off
    Q_PROPERTY(QString clipboardClickAction READ clipboardClickAction WRITE setClipboardClickAction NOTIFY changed FINAL) // none | select | copy | paste
    Q_PROPERTY(bool clipboardPlainByDefault READ clipboardPlainByDefault WRITE setClipboardPlainByDefault NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardTypeTextPaste READ clipboardTypeTextPaste WRITE setClipboardTypeTextPaste NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardUiSize READ clipboardUiSize WRITE setClipboardUiSize NOTIFY changed FINAL) // follow | dense | compact | standard | roomy
    Q_PROPERTY(QString clipboardPictureSize READ clipboardPictureSize WRITE setClipboardPictureSize NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardKeepPlace READ clipboardKeepPlace WRITE setClipboardKeepPlace NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardKeepPinned READ clipboardKeepPinned WRITE setClipboardKeepPinned NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardDuplicates READ clipboardDuplicates WRITE setClipboardDuplicates NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardOpenAt READ clipboardOpenAt WRITE setClipboardOpenAt NOTIFY changed FINAL) // caret | pointer | last
    Q_PROPERTY(bool clipboardPreviewRestore READ clipboardPreviewRestore WRITE setClipboardPreviewRestore NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardLinkTitles READ clipboardLinkTitles WRITE setClipboardLinkTitles NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardMaskSecrets READ clipboardMaskSecrets WRITE setClipboardMaskSecrets NOTIFY changed FINAL)
    // The tab the clipboard opens on (GitHub #404, Settings::clipboardOpenTab),
    // out of clipboardOpenTabs: [{value, text}] (Clipboard::openTabChoices, set by the app).
    Q_PROPERTY(QString clipboardOpenTab READ clipboardOpenTab WRITE setClipboardOpenTab NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList clipboardOpenTabs READ clipboardOpenTabs NOTIFY clipboardOpenTabsChanged FINAL)
    // The clipboard entries with a shortcut of their own (Clip::hotkey), set
    // by the app: [{id, title, detail, hotkey, error}]; also the one 设置快捷键
    // was chosen for, with no keys yet (App::entryHotkeyRows).
    Q_PROPERTY(QVariantList clipboardEntryHotkeys READ clipboardEntryHotkeys NOTIFY clipboardEntryHotkeysChanged FINAL)
    Q_PROPERTY(bool clipboardPauseInFullScreen READ clipboardPauseInFullScreen WRITE setClipboardPauseInFullScreen NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardFlipAbove READ clipboardFlipAbove WRITE setClipboardFlipAbove NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardHoldToStep READ clipboardHoldToStep WRITE setClipboardHoldToStep NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardPasteElevated READ clipboardPasteElevated WRITE setClipboardPasteElevated NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardSearchBoxSide READ clipboardSearchBoxSide WRITE setClipboardSearchBoxSide NOTIFY changed FINAL) // near | far
    Q_PROPERTY(bool clipboardSearchBox READ clipboardSearchBox WRITE setClipboardSearchBox NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardSimple READ clipboardSimple WRITE setClipboardSimple NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardHoverPreview READ clipboardHoverPreview WRITE setClipboardHoverPreview NOTIFY changed FINAL)
    Q_PROPERTY(bool clipboardRowButtons READ clipboardRowButtons WRITE setClipboardRowButtons NOTIFY changed FINAL)
    Q_PROPERTY(QStringList clipboardExcludedApps READ clipboardExcludedApps NOTIFY changed FINAL)
    Q_PROPERTY(QStringList clipboardShiftInsertApps READ clipboardShiftInsertApps NOTIFY changed FINAL)
    Q_PROPERTY(int clipboardCount READ clipboardCount NOTIFY clipboardCountChanged FINAL)
    Q_PROPERTY(bool clipboardImporting READ clipboardImporting NOTIFY clipboardImportChanged FINAL)
    Q_PROPERTY(QString clipboardImportMessage READ clipboardImportMessage NOTIFY clipboardImportChanged FINAL)
    Q_PROPERTY(bool clipboardBackupBusy READ clipboardBackupBusy NOTIFY clipboardBackupChanged FINAL)
    Q_PROPERTY(QString clipboardBackupMessage READ clipboardBackupMessage NOTIFY clipboardBackupChanged FINAL)
    Q_PROPERTY(QString clipboardNumberKeys READ clipboardNumberKeys WRITE setClipboardNumberKeys NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardNumberKeysNote READ clipboardNumberKeysNote NOTIFY numberKeysNoteChanged FINAL)
    Q_PROPERTY(QString clipboardQuickPaste READ clipboardQuickPaste WRITE setClipboardQuickPaste NOTIFY changed FINAL)
    Q_PROPERTY(QString clipboardQuickPasteError READ clipboardQuickPasteError NOTIFY hotkeyErrorChanged FINAL)
    // Customizable keys inside the clipboard panel (#530), keyed by clipkeys::ActionInfo::id:
    // {text, changed, defaultText, conflict}.
    Q_PROPERTY(QVariantMap clipboardKeys READ clipboardKeys NOTIFY clipboardKeysChanged FINAL)
    Q_PROPERTY(bool clipboardKeysCustomized READ clipboardKeysCustomized NOTIFY clipboardKeysChanged FINAL)
    // Optional Windows search shortcuts (taskbar::)
    Q_PROPERTY(bool taskbarWinS READ taskbarWinS WRITE setTaskbarWinS NOTIFY changed FINAL)
    Q_PROPERTY(bool winShiftS READ winShiftS NOTIFY changed FINAL) // Settings::winShiftS: Explorer has given up the S keys for it
    Q_PROPERTY(QString winSState READ winSState NOTIFY winSStateChanged FINAL) // as winVState, for Win+S
    Q_PROPERTY(bool taskbarStartTyping READ taskbarStartTyping WRITE setTaskbarStartTyping NOTIFY changed FINAL)
    // Win顺's own search box on the taskbar: the setting, whether Windows has
    // the taskbar for it (11), whether it is on the taskbar now (not where
    // the icons leave no room for it).
    Q_PROPERTY(bool taskbarSearchBox READ taskbarSearchBox WRITE setTaskbarSearchBox NOTIFY changed FINAL)
    Q_PROPERTY(QString taskbarSearchBoxStyle READ taskbarSearchBoxStyle WRITE setTaskbarSearchBoxStyle NOTIFY changed FINAL) // box | label | icon
    Q_PROPERTY(QString taskbarSearchBoxSide READ taskbarSearchBoxSide WRITE setTaskbarSearchBoxSide NOTIFY changed FINAL) // auto | tray
    Q_PROPERTY(QString trayLeftAction READ trayLeftAction WRITE setTrayLeftAction NOTIFY changed FINAL)
    Q_PROPERTY(QString trayMiddleAction READ trayMiddleAction WRITE setTrayMiddleAction NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList trayLeftActions READ trayLeftActions NOTIFY trayActionsChanged FINAL)
    Q_PROPERTY(QVariantList trayMiddleActions READ trayMiddleActions NOTIFY trayActionsChanged FINAL)
    Q_PROPERTY(bool searchBoxSupported READ searchBoxSupported CONSTANT FINAL)
    Q_PROPERTY(bool searchBoxCanChooseSide READ searchBoxCanChooseSide NOTIFY taskbarStateChanged FINAL)
    Q_PROPERTY(bool searchBoxShown READ searchBoxShown NOTIFY searchBoxShownChanged FINAL)
    Q_PROPERTY(QString searchBoxHidden READ searchBoxHidden NOTIFY searchBoxShownChanged FINAL)
    Q_PROPERTY(QString searchBoxForm READ searchBoxForm NOTIFY searchBoxFormChanged FINAL) // "" | box | label | icon
    // Read again as the window comes to the front (refreshTaskbarState): the
    // user pins the button and hides Windows' search outside Win顺.
    Q_PROPERTY(bool taskbarButtonPinned READ taskbarButtonPinned NOTIFY taskbarStateChanged FINAL)
    Q_PROPERTY(bool windowsSearchShown READ windowsSearchShown NOTIFY taskbarStateChanged FINAL)
    Q_PROPERTY(bool windowsTaskbarSearchInSettings READ windowsTaskbarSearchInSettings NOTIFY taskbarStateChanged FINAL)
    // 网页搜索: for each, {keyword, name, url, home, searches, shownUrl, shownHome, homeUrl}
    Q_PROPERTY(QVariantList webShortcuts READ webShortcuts NOTIFY changed FINAL)
    // The kinds of file 文件 narrows to: [{name, extensions: [..]}], named
    // in the language shown; fileTypesDefault while they are as they came.
    Q_PROPERTY(QVariantList fileTypes READ fileTypes NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList quickFilters READ quickFilters NOTIFY changed FINAL)
    Q_PROPERTY(bool fileTypesDefault READ fileTypesDefault NOTIFY changed FINAL)
    Q_PROPERTY(QString folderKeyword READ folderKeyword NOTIFY changed FINAL)
    // Where 文件夹 stands among them in the strip (Settings::folderChipAt).
    Q_PROPERTY(int folderChipAt READ folderChipAt NOTIFY changed FINAL)
    // Counts the sites' icons that arrived: a binding on webIconUrl() reads it
    // to be asked again (without the list made anew, and a form open in it lost).
    Q_PROPERTY(int siteIconsArrived READ siteIconsArrived NOTIFY siteIconArrived FINAL)
    // 网络共享: for each, {path, name, tone (ok | busy | idle | warn | error),
    // status (where it stands, said for the user), signIn (it needs a user
    // name and password), suspect (a pass found much less: accept it?), busy
    // (being read), content (its files' contents indexed too, GitHub #114),
    // contentStatus (how far those are read; empty while off)}. As the app
    // reports (setShareStatuses, setShareContentStatuses).
    Q_PROPERTY(QVariantList shares READ shares NOTIFY sharesChanged FINAL)
    // Shares the user opened in File Explorer or mapped, not added yet: [{path, drive}]
    Q_PROPERTY(QVariantList knownShares READ knownShares NOTIFY sharesChanged FINAL)
    Q_PROPERTY(QVariantList wslFolders READ wslFolders NOTIFY sharesChanged FINAL)
    // Global automatic scan time window for all network/WSL locations following global.
    Q_PROPERTY(bool networkScanScheduled READ networkScanScheduled NOTIFY changed FINAL)
    Q_PROPERTY(QString networkScanFrom READ networkScanFrom NOTIFY changed FINAL)
    Q_PROPERTY(QString networkScanUntil READ networkScanUntil NOTIFY changed FINAL)
    Q_PROPERTY(int customShareScheduleCount READ customShareScheduleCount NOTIFY sharesChanged FINAL)
    Q_PROPERTY(QString renderer READ renderer WRITE setRenderer NOTIFY changed FINAL)
    Q_PROPERTY(QString proxyMode READ proxyMode WRITE setProxyMode NOTIFY changed FINAL) // system | none | manual
    Q_PROPERTY(QString proxyAddress READ proxyAddress WRITE setProxyAddress NOTIFY changed FINAL)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY changed FINAL)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY changed FINAL)
    Q_PROPERTY(QString transparency READ transparency WRITE setTransparency NOTIFY changed FINAL)
    Q_PROPERTY(int glassTransparency READ glassTransparency WRITE setGlassTransparency NOTIFY changed FINAL)
    Q_PROPERTY(int glassClarity READ glassClarity WRITE setGlassClarity NOTIFY changed FINAL)
    Q_PROPERTY(QString taskbarIcon READ taskbarIcon WRITE setTaskbarIcon NOTIFY changed FINAL) // color | mono
    Q_PROPERTY(QString uiSize READ uiSize WRITE setUiSize NOTIFY changed FINAL) // dense | compact | standard | roomy
    Q_PROPERTY(QString uiFont READ uiFont WRITE setUiFont NOTIFY changed FINAL)
    Q_PROPERTY(QStringList uiFonts READ uiFonts CONSTANT FINAL)
    Q_PROPERTY(bool uiFontAvailable READ uiFontAvailable NOTIFY changed FINAL)
    Q_PROPERTY(QString uiFontPreview READ uiFontPreview NOTIFY changed FINAL)
    Q_PROPERTY(int uiFontPreviewWeight READ uiFontPreviewWeight NOTIFY changed FINAL)
    Q_PROPERTY(bool fontRestartRequired READ fontRestartRequired NOTIFY changed FINAL)
    Q_PROPERTY(QString corners READ corners WRITE setCorners NOTIFY changed FINAL) // round | square
    Q_PROPERTY(QString uiStyle READ uiStyle WRITE setUiStyle NOTIFY changed FINAL) // fluent | brand | tactile | liquid
    Q_PROPERTY(QString seasonalTheme READ seasonalTheme WRITE setSeasonalTheme NOTIFY changed FINAL) // auto | off | christmas | spring
    Q_PROPERTY(bool seasonalFullTheme READ seasonalFullTheme WRITE setSeasonalFullTheme NOTIFY changed FINAL)
    Q_PROPERTY(bool autoUpdate READ autoUpdate WRITE setAutoUpdate NOTIFY changed FINAL)
    Q_PROPERTY(bool updateNotify READ updateNotify WRITE setUpdateNotify NOTIFY changed FINAL)
    Q_PROPERTY(bool pluginAutoUpdate READ pluginAutoUpdate WRITE setPluginAutoUpdate NOTIFY changed FINAL)
    Q_PROPERTY(bool usageReport READ usageReport WRITE setUsageReport NOTIFY changed FINAL)
    Q_PROPERTY(bool settingsSync READ settingsSync WRITE setSettingsSync NOTIFY changed FINAL) // 多台电脑同步 (see SettingsSync)
    Q_PROPERTY(bool settingsSyncFavorites READ settingsSyncFavorites WRITE setSettingsSyncFavorites NOTIFY changed FINAL) // 收藏也同步
    Q_PROPERTY(QString backupFolder READ backupFolder NOTIFY changed FINAL) // empty: no backups (see Backup)
    Q_PROPERTY(int backupKeep READ backupKeep WRITE setBackupKeep NOTIFY changed FINAL) // 保留几份: 3, 5, 10
    Q_PROPERTY(bool restartRequired READ restartRequired NOTIFY changed FINAL)
    Q_PROPERTY(bool isDefault READ isDefault NOTIFY changed FINAL)
    Q_PROPERTY(QString pluginFolder MEMBER m_pluginFolder NOTIFY pluginStorageChanged FINAL)
    Q_PROPERTY(QString pluginSize MEMBER m_pluginSize NOTIFY pluginStorageChanged FINAL)
    Q_PROPERTY(QString pluginTarget MEMBER m_pluginTarget NOTIFY pluginStorageChanged FINAL)
    Q_PROPERTY(QString pluginProblem MEMBER m_pluginProblem NOTIFY pluginStorageChanged FINAL)
    Q_PROPERTY(QString dataFolder READ dataFolder CONSTANT FINAL)
    Q_PROPERTY(QString diagnosticsStatus READ diagnosticsStatus NOTIFY diagnosticsChanged FINAL)
    Q_PROPERTY(bool diagnosticsBusy READ diagnosticsBusy NOTIFY diagnosticsChanged FINAL)
    // Rules for file windows programs draw themselves (DialogRuleStore, GitHub #272).
    Q_PROPERTY(QString dialogRuleStatus READ dialogRuleStatus NOTIFY dialogRuleStatusChanged FINAL)
    Q_PROPERTY(bool dialogRuleLearning READ dialogRuleLearning NOTIFY dialogRuleStatusChanged FINAL)
    // 索引位置 (set by the app): where the index files are, and how moving them goes
    Q_PROPERTY(QString indexFolder READ indexFolder NOTIFY indexFolderChanged FINAL)
    Q_PROPERTY(bool indexFolderIsDefault READ indexFolderIsDefault NOTIFY indexFolderChanged FINAL)
    Q_PROPERTY(QString indexSize READ indexSize NOTIFY indexFolderChanged FINAL)
    Q_PROPERTY(int indexMoveProgress READ indexMoveProgress NOTIFY indexFolderChanged FINAL) // -1: not moving
    Q_PROPERTY(QString indexFolderProblem READ indexFolderProblem NOTIFY indexFolderChanged FINAL)
    Q_PROPERTY(QString indexFolderNote READ indexFolderNote NOTIFY indexFolderChanged FINAL)
    // AI 助手 (the MCP server, src/mcp): the switches, the folders AI never
    // sees, who is connected (set by the app), the clients found on this PC
    // and how the last connection made went (McpClients).
    Q_PROPERTY(bool mcp READ mcp WRITE setMcp NOTIFY changed FINAL)
    Q_PROPERTY(bool mcpAllowOpen READ mcpAllowOpen WRITE setMcpAllowOpen NOTIFY changed FINAL)
    Q_PROPERTY(bool mcpClipboard READ mcpClipboard WRITE setMcpClipboard NOTIFY changed FINAL)
    Q_PROPERTY(bool mcpScreenshot READ mcpScreenshot WRITE setMcpScreenshot NOTIFY changed FINAL) // take_screenshot
    Q_PROPERTY(bool mcpPlugins READ mcpPlugins WRITE setMcpPlugins NOTIFY changed FINAL) // the plugins' commands as tools
    // change_settings: "ask" (each change asked of the user), "auto" (made at once, the user told) or "off"
    Q_PROPERTY(QString mcpSettings READ mcpSettings WRITE setMcpSettings NOTIFY changed FINAL)
    Q_PROPERTY(bool mcpPluginActions READ mcpPluginActions WRITE setMcpPluginActions NOTIFY changed FINAL) // and their actions
    Q_PROPERTY(QStringList mcpExcludedPaths READ mcpExcludedPaths NOTIFY changed FINAL) // expanded, for display
    Q_PROPERTY(QString mcpStatus READ mcpStatus NOTIFY mcpStatusChanged FINAL)
    Q_PROPERTY(QString cliTally READ cliTally NOTIFY cliTallyChanged FINAL) // empty: ws has not been run yet
    Q_PROPERTY(QVariantList mcpClients READ mcpClients NOTIFY mcpClientsChanged FINAL)
    Q_PROPERTY(QString mcpRelayPath READ mcpRelayPath NOTIFY mcpClientsChanged FINAL) // empty: WinShunMcp.exe is missing
    Q_PROPERTY(QString mcpMessage READ mcpMessage NOTIFY mcpMessageChanged FINAL)
    Q_PROPERTY(bool mcpSkillBusy READ mcpSkillBusy NOTIFY mcpMessageChanged FINAL) // 装 Skill is running: its button waits
    // AI 助手 → 命令行 (ws): whether it can be used from a terminal, and the button that sets it up.
    Q_PROPERTY(ws::CliSetup* cli READ cli CONSTANT FINAL)
    // 插件: the page's own view-model (PluginSettings), which edits the
    // [Plugin.<id>] sections here.
    Q_PROPERTY(ws::PluginSettings* plugins READ plugins CONSTANT FINAL)
    Q_PROPERTY(bool pluginBuiltinsExpanded READ pluginBuiltinsExpanded WRITE setPluginBuiltinsExpanded NOTIFY changed FINAL)
    Q_PROPERTY(ws::OcrPackage* ocrPackage READ ocrPackage CONSTANT FINAL)
    // 收藏夹: the page's own view-model (FavoritesSettings), on the app's
    // favorites (not in the INI: 恢复默认设置 leaves them).
    Q_PROPERTY(ws::FavoritesSettings* favorites READ favorites CONSTANT FINAL)
    Q_PROPERTY(ws::UserAppsSettings* userApps READ userApps CONSTANT FINAL) // 搜索范围 › 应用 (#505)

public:
    SettingsEditor(const Settings& settings, const QString& runningRenderer, QObject* parent = nullptr);
    ~SettingsEditor() override;

    bool doubleCtrl() const { return m_settings.doubleCtrl; }
    void setDoubleCtrl(bool on);
    QString doubleTapAction() const { return m_settings.doubleTapAction; }
    void setDoubleTapAction(const QString& action);
    QVariantList doubleTapActions() const;
    void setDoubleTapPluginActions(const QVariantList& actions);
    QString doubleTapNote() const { return m_doubleTapNote; }
    void setDoubleTapNote(const QString& note) // set by the app
    {
        if (note == m_doubleTapNote)
            return;
        m_doubleTapNote = note;
        emit doubleTapNoteChanged();
    }
    QString doubleTapKey() const { return m_settings.doubleTapKey; }
    void setDoubleTapKey(const QString& key);
    QString doubleCtrlKey() const { return m_settings.doubleCtrlKey; }
    void setDoubleCtrlKey(const QString& key);
    QString doubleCtrlClash() const { return m_doubleCtrlClash; }
    bool pulseCtrlClash() const { return m_pulseCtrlClash; }
    Q_INVOKABLE void refreshDoubleCtrlClash();
    bool doubleCtrlPauseInGames() const { return m_settings.doubleCtrlPauseInGames; }
    void setDoubleCtrlPauseInGames(bool on);
    bool doubleCtrlPauseInFullScreen() const { return m_settings.doubleCtrlPauseInFullScreen; }
    void setDoubleCtrlPauseInFullScreen(bool on);
    QStringList doubleCtrlExcludedApps() const { return m_settings.doubleCtrlExcludedApps; }
    QString hotkey() const { return m_settings.hotkey; }
    QString shortcutAgain() const { return m_settings.shortcutAgain; }
    void setShortcutAgain(const QString& what);
    void setHotkey(const QString& hotkey);
    QString panelHotkey() const { return m_settings.panelHotkey; }
    void setPanelHotkey(const QString& hotkey);
    QString panelHotkeyError() const { return m_panelHotkeyError; }
    void setPanelHotkeyError(const QString& error);
    QString settingsHotkey() const { return m_settings.settingsHotkey; }
    void setSettingsHotkey(const QString& hotkey);
    QString settingsHotkeyError() const { return m_settingsHotkeyError; }
    void setSettingsHotkeyError(const QString& error);
    QString hotkeyError() const { return m_hotkeyError; }
    void setHotkeyError(const QString& error);
    bool recordingHotkey() const { return m_recordingHotkey; }
    void setRecordingHotkey(bool recording);
    bool autostart() const { return m_autostart; } // as last read (autostart::isEnabled), never asked of Task Scheduler here
    void setAutostart(bool on);
    void refreshAutostart(); // changed or read again elsewhere (the tray menu, the task itself)
    bool recordHistory() const { return m_settings.recordHistory; }
    void setRecordHistory(bool on);
    bool rememberAdmin() const { return m_settings.rememberAdmin; }
    void setRememberAdmin(bool on);
    int historyCount() const { return m_historyCount; }
    void setHistoryCount(int count); // set by the app
    bool launcherWidthSet() const { return m_launcherWidthSet; }
    void setLauncherWidthSet(bool set); // ... too
    bool dialogJump() const { return m_settings.dialogJump; }
    void setDialogJump(bool on);
    QString dialogJumpHotkey() const { return m_settings.dialogJumpHotkey; }
    void setDialogJumpHotkey(const QString& shortcut);
    QString dialogJumpHotkeyError() const;
    bool dialogBar() const { return m_settings.dialogBar; }
    void setDialogBar(bool on);
    QString dialogBarPlace() const { return m_settings.dialogBarPlace; }
    void setDialogBarPlace(const QString& place);
    QString dialogBarScope() const;
    void setDialogBarScope(const QString& scope);
    bool dialogBarSuggestions() const { return m_settings.dialogBarSuggestions; }
    void setDialogBarSuggestions(bool on);
    bool dialogBarSuggestOpen() const { return m_settings.dialogBarSuggestOpen; }
    void setDialogBarSuggestOpen(bool on);
    bool dialogBarSuggestClipboard() const { return m_settings.dialogBarSuggestClipboard; }
    void setDialogBarSuggestClipboard(bool on);
    bool dialogBarSuggestFavorites() const { return m_settings.dialogBarSuggestFavorites; }
    void setDialogBarSuggestFavorites(bool on);
    bool dialogBarSuggestRecent() const { return m_settings.dialogBarSuggestRecent; }
    void setDialogBarSuggestRecent(bool on);
    bool dialogBarHover() const { return m_settings.dialogBarHover; }
    void setDialogBarHover(bool on);
    bool dialogTyping() const { return m_settings.dialogTyping; }
    void setDialogTyping(bool on);
    bool dialogAutoJump() const { return m_settings.dialogAutoJump; }
    void setDialogAutoJump(bool on);
    QString dialogAutoJumpWhen() const { return m_settings.dialogAutoJumpWhen; }
    void setDialogAutoJumpWhen(const QString& when);
    bool dialogRememberFolder() const { return m_settings.dialogRememberFolder; }
    void setDialogRememberFolder(bool on); // "open", "back"
    QStringList dialogBarExcludedApps() const { return m_settings.dialogBarExcludedApps; }
    QString fileManager() const { return m_settings.fileManager; }
    void setFileManager(const QString& manager);
    QStringList fileManagers() const { return m_fileManagers; }
    QString fileManagerOpenCommand() const { return m_settings.fileManagerOpenCommand; }
    void setFileManagerOpenCommand(const QString& command);
    QString fileManagerRevealCommand() const { return m_settings.fileManagerRevealCommand; }
    void setFileManagerRevealCommand(const QString& command);
    QString fileManagerProblem() const;
    bool openInOriginTab() const { return m_settings.openInOriginTab; }
    void setOpenInOriginTab(bool on);
    // Asks for a program: a command line running it with {path}, to fill a
    // command in with; empty when none was picked.
    Q_INVOKABLE QString pickFileManagerProgram();
    bool explorerMenu() const { return m_settings.explorerMenu; }
    void setExplorerMenu(bool on);
    bool explorerPinPicture() const { return m_settings.explorerPinPicture; }
    void setExplorerPinPicture(bool on);
    bool explorerHangPicture() const { return m_settings.explorerHangPicture; }
    void setExplorerHangPicture(bool on);
    bool uriProtocol() const { return m_settings.uriProtocol; }
    void setUriProtocol(bool on);
    bool explorerTyping() const { return m_settings.explorerTyping; }
    void setExplorerTyping(bool on);
    bool explorerTypingFrame() const { return m_settings.explorerTypingFrame; }
    void setExplorerTypingFrame(bool on);
    bool desktopTyping() const { return m_settings.desktopTyping; }
    void setDesktopTyping(bool on);
    bool spacePreview() const { return m_settings.spacePreview; }
    void setSpacePreview(bool on);
    bool spacePreviewFolders() const { return m_settings.spacePreviewFolders; }
    void setSpacePreviewFolders(bool on);
    QStringList spacePreviewSkipTypes() const { return m_settings.spacePreviewSkipTypes; }
    Q_INVOKABLE bool addSpacePreviewSkipTypes(const QString& text); // "exe, .lnk *.url"
    Q_INVOKABLE void removeSpacePreviewSkipType(int index);
    bool opusTyping() const { return m_settings.opusTyping; }
    void setOpusTyping(bool on);
    bool oneCommanderTyping() const { return m_settings.oneCommanderTyping; }
    bool arkeTyping() const { return m_settings.arkeTyping; }
    void setOneCommanderTyping(bool on);
    void setArkeTyping(bool on);
    bool everythingCompat() const { return m_settings.everythingCompat; }
    void setEverythingCompat(bool on);
    QString opusTypingScope() const { return m_settings.opusTypingScope; }
    void setOpusTypingScope(const QString& scope);
    QString folderTyping() const { return m_settings.folderTyping; }
    void setFolderTyping(const QString& how);
    bool folderMenu() const { return m_settings.folderMenu != u"off"; }
    void setFolderMenu(bool on);
    bool folderMenuExplorer() const { return m_settings.folderMenuExplorer; }
    bool folderMenuDouble() const { return m_settings.folderMenuDouble; }
    void setFolderMenuDouble(bool on);
    bool folderMenuMiddle() const { return m_settings.folderMenuMiddle; }
    void setFolderMenuMiddle(bool on);
    void setFolderMenuExplorer(bool on);
    bool folderMenuDesktop() const { return m_settings.folderMenuDesktop; }
    void setFolderMenuDesktop(bool on);
    bool folderMenuArke() const { return m_settings.folderMenuArke; }
    void setFolderMenuArke(bool on);
    bool arkePreviewConnected() const { return m_arkePreviewConnected; }
    // The command for it copied, and Arke's settings opened to paste it into.
    Q_INVOKABLE QString connectArkePreview(); // empty on success, otherwise what to do next
    bool folderMenuFavorites() const { return m_settings.folderMenuFavorites; }
    void setFolderMenuFavorites(bool on);
    bool folderMenuRecent() const { return m_settings.folderMenuRecent; }
    void setFolderMenuRecent(bool on);
    bool folderMenuWindows() const { return m_settings.folderMenuWindows; }
    void setFolderMenuWindows(bool on);
    bool folderMenuFavoriteFolders() const { return m_settings.folderMenuFavoriteFolders; }
    void setFolderMenuFavoriteFolders(bool on);
    bool folderMenuFavoriteFiles() const { return m_settings.folderMenuFavoriteFiles; }
    void setFolderMenuFavoriteFiles(bool on);
    bool folderMenuFavoriteApps() const { return m_settings.folderMenuFavoriteApps; }
    void setFolderMenuFavoriteApps(bool on);
    bool folderMenuFavoritePlaces() const { return m_settings.folderMenuFavoritePlaces; }
    void setFolderMenuFavoritePlaces(bool on);
    bool folderMenuFavoriteCommands() const { return m_settings.folderMenuFavoriteCommands; }
    void setFolderMenuFavoriteCommands(bool on);
    int folderMenuFavoritesInline() const { return m_settings.folderMenuFavoritesInline; }
    int folderMenuRecentInline() const { return m_settings.folderMenuRecentInline; }
    int folderMenuWindowsInline() const { return m_settings.folderMenuWindowsInline; }
    void setFolderMenuFavoritesInline(int count);
    void setFolderMenuRecentInline(int count);
    void setFolderMenuWindowsInline(int count);
    bool folderMenuItemSearch() const { return m_settings.folderMenuItemSearch; }
    void setFolderMenuItemSearch(bool on);
    bool folderMenuItemCopyPath() const { return m_settings.folderMenuItemCopyPath; }
    void setFolderMenuItemCopyPath(bool on);
    bool folderMenuItemCmd() const { return m_settings.folderMenuItemCmd; }
    void setFolderMenuItemCmd(bool on);
    bool folderMenuItemPowerShell() const { return m_settings.folderMenuItemPowerShell; }
    void setFolderMenuItemPowerShell(bool on);
    bool folderMenuItemFavorite() const { return m_settings.folderMenuItemFavorite; }
    void setFolderMenuItemFavorite(bool on);
    bool folderMenuItemSettings() const { return m_settings.folderMenuItemSettings; }
    bool folderMenuFiles() const { return m_settings.folderMenuFiles; }
    void setFolderMenuItemSettings(bool on);
    void setFolderMenuFiles(bool on);
    QString folderMenuHotkey() const { return m_settings.folderMenuHotkey; }
    bool dropPie() const { return m_settings.dropPie; }
    QString dropPieHotkey() const { return m_settings.dropPieHotkey; }
    void setDropPieHotkey(const QString& hotkey);
    QString dropPieHotkeyError() const { return m_dropPieHotkeyError; }
    void setDropPieHotkeyError(const QString& error);
    void setDropPie(bool on);
    void setFolderMenuHotkey(const QString& hotkey);
    QString folderMenuHotkeyError() const { return m_folderMenuHotkeyError; }
    void setFolderMenuHotkeyError(const QString& error);
    QString pastePlainHotkey() const { return m_settings.pastePlainHotkey; }
    void setPastePlainHotkey(const QString& hotkey);
    QString pastePlainHotkeyError() const { return m_pastePlainHotkeyError; }
    void setPastePlainHotkeyError(const QString& error);
    QString captureKeyword() const { return m_settings.captureKeyword; }
    bool screenshotInstalled() const { return m_screenshotInstalled; }
    bool screenshotHistory() const { return m_screenshotHistory; }
    QStringList screenshotHotkeys() const { return m_screenshotHotkeys; }
    void setScreenshotPlugin(bool installed, bool on, const QStringList& hotkeys);
    bool pasteFileEnabled() const { return m_settings.pasteFileEnabled; }
    void setPasteFileEnabled(bool on);
    bool pasteFileCtrlV() const { return m_settings.pasteFileCtrlV; }
    void setPasteFileCtrlV(bool on);
    bool pasteFileMenu() const { return m_settings.pasteFileMenu; }
    void setPasteFileMenu(bool on);
    // Saved if no web search or favorite has it (they keep theirs; a
    // plugin's alike gives way): empty, else what is wrong.
    Q_INVOKABLE QString saveCaptureKeyword(const QString& keyword);
    // The keyword is the screenshot history's (the plugin on): what a web
    // search or a favorite given it is told; empty when it is free.
    QString captureKeywordTaken(const QString& keyword) const;
    Q_INVOKABLE void refreshFileManagers();
    // The command Directory Opus runs for a double click on blank space (or
    // a middle click), to bring up the folder menu there
    // (FolderMenu::requested): for its Preferences > File Displays > Mouse >
    // Background Events.
    Q_INVOKABLE QString opusFolderMenuCommand(bool middle = false) const;
    Q_INVOKABLE void openOpusPreferences() const;
    // While `on`: what `window`'s engine is making in the background (a
    // settings page the pointer rests on: SettingsWindow.hoverNav) made on
    // whenever the event loop is idle, 8 ms at a time, input and frames in
    // between. The window's own pace, a third of a frame now and then, took
    // ~450 ms for a page made in ~100 (2026-11-19). Stops by itself when nothing is left.
    Q_INVOKABLE void hurryIncubation(QObject* window, bool on);
    QString opusFolderMenu() const { return m_opusFolderMenu; }
    QString opusFolderMenuTaken() const { return m_opusFolderMenuTaken; }
    QString opusFolderMenuProblem() const { return m_opusFolderMenuProblem; }
    bool opusRunning() const { return m_opusRunning; }
    Q_INVOKABLE void refreshOpusFolderMenu();
    // Puts those commands into Opus's settings, a single middle click made
    // to run its (what was there comes back with `on` false), closing and
    // starting again an Opus that runs.
    Q_INVOKABLE void setOpusFolderMenu(bool on);
    bool includeRemovableDrives() const { return m_settings.includeRemovableDrives; }
    void setIncludeRemovableDrives(bool on);
    bool searchOwnData() const { return m_settings.searchOwnData; }
    void setSearchOwnData(bool on);
    bool rescanOnStartup() const { return m_settings.rescanOnStartup; }
    void setRescanOnStartup(bool on);
    QString indexAccess() const { return m_settings.indexAccess; }
    void setIndexAccess(const QString& mode); // "auto", "service", "direct" (administrators only), "walk"
    struct IndexAccessState {
        QString effective; // direct | service | walk: the way in use
        QString status; // what is in use, or why not what was asked for, said for the user
        QString note; // worth reading: the mode taken from an old task, the task's level not the mode's ...
        bool elevated = false; // Win顺 runs as administrator now
        bool administrator = false; // the account is an administrator's (direct means something)
        bool portable = false; // a portable copy: the service is installed from here
        bool serviceInstalled = false;
        bool serviceShipped = false; // WinShunService.exe is beside this copy (an install for one user has none)
        QString serviceState; // the SCM's word: not_installed | disabled | stopped | starting | running | unknown
        bool serviceInstallable = false; // the account can install it (an administrator's); else it is not offered (GitHub #52)
        bool serviceBinaryMissing = false; // WinShunService.exe missing on disk (e.g. quarantined by antivirus, GitHub #860)
        bool serviceUnsafeLocation = false; // installed from a user-writable folder (an old portable copy): offer to repair
        bool serviceUnreachable = false; // installed and running in SCM, wanted, yet failed to connect or protocol mismatched
        bool serviceBusy = false; // --install / --uninstall running
        QString serviceMessage; // how the last install or uninstall went
        bool serviceUpdate = false; // this copy's own service is older than it: one click updates it (ServiceUpdate.h)
        QString serviceVersion; // the running service's, from its last handshake; empty when unknown
        bool foldersInEffect = false; // only the chosen folders are indexed (App::foldersInEffect)
        bool foldersPossible = true; // the disks are walked: choosing folders takes effect
        QString scopeStatus; // what is indexed now, said for the user
        bool operator==(const IndexAccessState&) const = default;
    };
    void setIndexAccessState(const IndexAccessState& state); // set by the app
    QString indexAccessEffective() const { return m_indexAccessState.effective; }
    QString indexAccessStatus() const { return m_indexAccessState.status; }
    QString indexAccessNote() const { return m_indexAccessState.note; }
    bool isAdministrator() const { return m_indexAccessState.administrator; }
    bool isElevated() const { return m_indexAccessState.elevated; }
    bool isPortable() const { return m_indexAccessState.portable; }
    bool indexServiceInstalled() const { return m_indexAccessState.serviceInstalled; }
    bool indexServiceShipped() const { return m_indexAccessState.serviceShipped; }
    bool indexServiceBusy() const { return m_indexAccessState.serviceBusy; }
    QString indexServiceState() const { return m_indexAccessState.serviceState; }
    bool indexServiceInstallable() const { return m_indexAccessState.serviceInstallable; }
    bool indexServiceBinaryMissing() const { return m_indexAccessState.serviceBinaryMissing; }
    bool indexServiceUnsafeLocation() const { return m_indexAccessState.serviceUnsafeLocation; }
    bool indexServiceUnreachable() const { return m_indexAccessState.serviceUnreachable; }
    QString indexServiceMessage() const { return m_indexAccessState.serviceMessage; }
    bool indexServiceUpdatable() const { return m_indexAccessState.serviceUpdate; }
    QString indexServiceVersion() const { return m_indexAccessState.serviceVersion; }
    // The app restarts Win顺 as administrator (UAC asks once), installs or
    // uninstalls the index service (WinShunService.exe, elevated, UAC once).
    Q_INVOKABLE void restartAsAdministrator() { emit elevatedRestartRequested(); }
    Q_INVOKABLE void installIndexService() { emit indexServiceInstallRequested(true); }
    Q_INVOKABLE void uninstallIndexService() { emit indexServiceInstallRequested(false); }
    QString indexScope() const { return m_settings.indexScope; }
    bool allDrives() const { return !m_settings.selectedDrives; }
    void setAllDrives(bool all);
    QVariantList drives() const;
    Q_INVOKABLE void setDriveSelected(const QString& root, bool selected);
    Q_INVOKABLE void refreshDrives() { emit drivesChanged(); }
    void setIndexScope(const QString& scope); // "auto", "drives", "folders"
    bool foldersInEffect() const { return m_indexAccessState.foldersInEffect; }
    bool foldersPossible() const { return m_indexAccessState.foldersPossible; }
    QString indexScopeStatus() const { return m_indexAccessState.scopeStatus; }
    int folderVerifyHours() const { return m_settings.folderVerifyHours; }
    void setFolderVerifyHours(int hours); // 0: only at startup
    bool followIndexedLinks() const { return m_settings.followIndexedLinks; }
    void setFollowIndexedLinks(bool on);
    QVariantList folders() const;
    QVariantList commonFolders() const;
    void setFolderStatuses(std::vector<IndexService::FolderStatus> statuses); // set by the app
    // The language changed: the folders (Windows' own names, their states) in the new one.
    void retranslateFolders();
    // Adds a folder to index: a path, or a file:/// URL (dropped). Returns
    // why it cannot be ("已经包含在 C:\a 里", a network place: 网络共享's),
    // or an empty string once it is. One that holds folders added takes
    // their place; a drive's root is that whole drive.
    Q_INVOKABLE QString addFolder(const QString& text);
    // The same on `settings` alone, for the launcher's "加入索引" when no
    // settings window is open: `added` says it went in (else the text is
    // returned as the reason, or is empty for a path that came to nothing).
    // The caller saves.
    static QString addFolderTo(Settings& settings, const QString& text, bool& added);
    Q_INVOKABLE void removeFolder(int index);
    Q_INVOKABLE void verifyFolder(int index); // walked again now
    Q_INVOKABLE bool isNetworkFolder(const QString& text) const; // a share's place (path or file:// URL)
    Q_INVOKABLE QString localPath(const QString& text) const; // a path or a file:/// URL, with native separators
    Q_INVOKABLE QString pickFolder(const QString& title); // asks for one; empty when none was chosen
    // If `text` contains %VAR% and expands cleanly to a different path, returns
    // that expanded path (for tooltips); otherwise empty.
    Q_INVOKABLE QString resolveEnvPath(const QString& text) const;
    QStringList excludedPaths() const;
    QStringList excludedNames() const { return m_settings.excludedNames; }
    QStringList excludedTypes() const { return m_settings.excludedTypes; }
    QStringList excludedFileNames() const { return m_settings.excludedFileNames; }
    bool contentSearch() const { return m_settings.contentSearch; }
    void setContentSearch(bool on);
    QStringList contentExtensions() const { return m_settings.contentExtensions; }
    QList<double> contentMaxSizeMB() const { return {m_settings.contentMaxSizeMB.begin(), m_settings.contentMaxSizeMB.end()}; }
    Q_INVOKABLE void setContentMaxSizeMB(int kind, double mb);
    QStringList contentKindExtensions() const;
    bool contentIndex() const { return m_settings.contentIndex; }
    void setContentIndex(bool on);
    bool contentIndexPaused() const { return m_settings.contentIndexPaused; }
    void setContentIndexPaused(bool paused);
    bool contentIndexWhenIdle() const { return m_settings.contentIndexWhenIdle; }
    void setContentIndexWhenIdle(bool on);
    bool contentInLowPriority() const { return m_settings.contentInLowPriority; }
    void setContentInLowPriority(bool on);
    QStringList contentFolders() const { return m_settings.contentFolders; }
    Q_INVOKABLE QString addContentFolder();
    Q_INVOKABLE void removeContentFolder(int index);
    bool contentDocuments() const { return m_settings.contentDocuments; }
    void setContentDocuments(bool on);
    HealthMonitor* monitor() const { return m_monitor; }
    void setMonitor(HealthMonitor* monitor);
    Q_INVOKABLE void giveMemoryBack() { emit giveBackMemoryRequested(); }
    // 功能一览's rows: "search", "content", "settings" (the search box, as the
    // row says), "clipboard", or a plugin row's winshun:plugin/ link. App does it.
    Q_INVOKABLE void tryFeature(const QString& what) { emit featureRequested(what); }
    // The window put pages away (SettingsWindow.dropPages).
    Q_INVOKABLE void pagesPutAway() { emit pagesWentAway(); }
    QString contentIndexStatus() const { return m_contentIndexStatus; }
    QString contentIndexTone() const { return m_contentIndexTone; }
    double contentIndexProgress() const { return m_contentIndexProgress; }
    // "已收录 … 个文件"; set by the app (App::refreshContentIndexStatus).
    void setContentIndexStatus(const QString& status, const QString& tone = QStringLiteral("ok"), double progress = -1);
    QString renderer() const { return m_settings.renderer; }
    void setRenderer(const QString& renderer);
    QString proxyMode() const { return m_settings.proxyMode; }
    void setProxyMode(const QString& mode);
    QString proxyAddress() const { return m_settings.proxyAddress; }
    void setProxyAddress(const QString& address); // as typed, trimmed; a bad one is kept and not used (see proxyProblem)
    // Why `address` cannot be a proxy, in plain words; empty when it can.
    Q_INVOKABLE QString proxyProblem(const QString& address) const;
    QString theme() const { return m_settings.theme; }
    void setTheme(const QString& theme);
    QString language() const { return m_settings.language; }
    void setLanguage(const QString& language);
    QString transparency() const { return m_settings.transparency; }
    void setTransparency(const QString& transparency);
    int glassTransparency() const { return m_settings.glassTransparency; }
    int glassClarity() const { return m_settings.glassClarity; }
    void setGlassTransparency(int value);
    void setGlassClarity(int value);
    Q_INVOKABLE void previewGlassAppearance(int transparency, int clarity);
    Q_INVOKABLE void resetGlassAppearance();
    QString taskbarIcon() const { return m_settings.taskbarIcon; }
    void setTaskbarIcon(const QString& style);
    QString uiSize() const { return m_settings.uiSize; }
    QString uiFont() const { return m_settings.uiFont; }
    QStringList uiFonts() const;
    bool uiFontAvailable() const;
    QString uiFontPreview() const;
    int uiFontPreviewWeight() const;
    bool fontRestartRequired() const;
    void setUiFont(const QString& family);
    void setUiSize(const QString& size);
    // Ctrl++ / Ctrl+- / Ctrl+0 in SettingsWindow: step 界面大小 larger (+1),
    // smaller (-1), or back to Standard (0). Returns {size, level, count, changed,
    // atLimit, message} for immediate on-screen confirmation.
    Q_INVOKABLE QVariantMap stepUiSize(int delta);
    QString corners() const { return m_settings.corners; }
    void setCorners(const QString& corners);
    QString uiStyle() const { return m_settings.uiStyle; }
    void setUiStyle(const QString& style);
    QString seasonalTheme() const { return m_settings.seasonalTheme; }
    void setSeasonalTheme(const QString& mode);
    bool seasonalFullTheme() const { return m_settings.seasonalFullTheme; }
    void setSeasonalFullTheme(bool on);
    bool autoUpdate() const { return m_settings.autoUpdate; }
    bool updateNotify() const { return m_settings.updateNotify; }
    void setUpdateNotify(bool on);
    bool pluginAutoUpdate() const { return m_settings.pluginAutoUpdate; }
    bool usageReport() const { return m_settings.usageReport; }
    bool settingsSync() const { return m_settings.settingsSync; }
    void setSettingsSync(bool on);
    bool settingsSyncFavorites() const { return m_settings.settingsSyncFavorites; }
    void setSettingsSyncFavorites(bool on);
    QString backupFolder() const { return QDir::toNativeSeparators(m_settings.backupFolder); }
    int backupKeep() const { return m_settings.backupKeep; }
    void setBackupKeep(int keep);
    void setAutoUpdate(bool on);
    void setPluginAutoUpdate(bool on);
    void setUsageReport(bool on);
    bool restartRequired() const { return Settings::resolveRenderer(m_settings.renderer) != m_runningRenderer; }
    bool isDefault() const;
    QString pluginFolder() const { return m_pluginFolder; }
    QString dataFolder() const { return Settings::dataDir(); }
    QString diagnosticsStatus() const { return m_diagnosticsStatus; }
    bool diagnosticsBusy() const { return m_diagnosticsBusy; }
    QString dialogRuleStatus() const { return m_dialogRuleStatus; }
    bool dialogRuleLearning() const { return m_dialogRuleLearning; }
    void setDialogRuleStatus(const QString& text, bool learning);
    void finishDiagnosticsExport(const QString& error);

    // 索引位置, as the app has it.
    struct IndexFolderState {
        QString folder; // where the index files are, with native separators
        bool isDefault = true; // that is Settings::dataDir()
        QString size; // of the files there, "420 MB"
        int moveProgress = -1; // percent, while they are being moved
        QString problem; // why they could not be moved, or are not where the settings say
        QString note; // worth knowing, nothing wrong: they are on a hard disk
        bool operator==(const IndexFolderState&) const = default;
    };
    void setIndexFolderState(const IndexFolderState& state);
    QString indexFolder() const { return m_indexFolderState.folder; }
    bool indexFolderIsDefault() const { return m_indexFolderState.isDefault; }
    QString indexSize() const { return m_indexFolderState.size; }
    int indexMoveProgress() const { return m_indexFolderState.moveProgress; }
    QString indexFolderProblem() const { return m_indexFolderState.problem; }
    QString indexFolderNote() const { return m_indexFolderState.note; }

    bool clipboard() const { return m_settings.clipboard; }
    void setClipboard(bool on);
    bool clipboardWinV() const { return m_settings.clipboardWinV; }
    void setClipboardWinV(bool on);
    QString winVState() const { return m_winVState; }
    void setWinVState(const QString& state, bool canRestartExplorer); // set by the app
    bool canRestartExplorer() const { return m_canRestartExplorer; }
    QString clipboardHotkey() const { return m_settings.clipboardHotkey; }
    void setClipboardHotkey(const QString& hotkey);
    QString clipboardHotkeyError() const { return m_clipboardHotkeyError; }
    void setClipboardHotkeyError(const QString& error);
    QString clipboardDoubleTap() const { return m_settings.clipboardDoubleTap; }
    void setClipboardDoubleTap(const QString& key);
    QString clipboardDoubleTapName() const { return tapKeyName(m_settings.clipboardDoubleTap); }
    QString clipboardDoubleTapProblem() const;
    QString clipboardTapInForce() const { return tapKeyName(m_settings.clipboardTapKey()); }
    // A press in the row's recorder (Qt's key and scan code): set as the
    // clipboard's double tap, or why that key cannot be.
    Q_INVOKABLE QString recordClipboardDoubleTap(int key, int scanCode);
    // "Ctrl", "右 Alt", "Caps Lock", "F8"; empty for none.
    static QString tapKeyName(const QString& key);
    int clipboardMaxItems() const { return m_settings.clipboardMaxItems; }
    void setClipboardMaxItems(int items);
    int clipboardMaxDays() const { return m_settings.clipboardMaxDays; }
    void setClipboardMaxDays(int days);
    QString clipboardMissingFiles() const { return m_settings.clipboardMissingFiles; }
    void setClipboardMissingFiles(const QString& mode);
    bool clipboardImages() const { return m_settings.clipboardImages; }
    void setClipboardImages(bool on);
    bool clipboardPrivateWindows() const { return m_settings.clipboardPrivateWindows; }
    void setClipboardPrivateWindows(bool on);
    bool clipboardCopySound() const { return m_settings.clipboardCopySound; }
    void setClipboardCopySound(bool on);
    QString clipboardScreenshots() const { return m_settings.clipboardScreenshots; }
    void setClipboardScreenshots(const QString& mode);
    QString clipboardClickAction() const { return m_settings.clipboardClickAction; }
    void setClipboardClickAction(const QString& action);
    bool clipboardPlainByDefault() const { return m_settings.clipboardPlainByDefault; }
    void setClipboardPlainByDefault(bool on);
    bool clipboardTypeTextPaste() const { return m_settings.clipboardTypeTextPaste; }
    void setClipboardTypeTextPaste(bool on);
    QString clipboardUiSize() const { return m_settings.clipboardUiSize; }
    void setClipboardUiSize(const QString& size);
    QString clipboardPictureSize() const { return m_settings.clipboardPictureSize; }
    void setClipboardPictureSize(const QString& size);
    bool clipboardKeepPlace() const { return m_settings.clipboardKeepPlace; }
    void setClipboardKeepPlace(bool on);
    bool clipboardKeepPinned() const { return m_settings.clipboardKeepPinned; }
    void setClipboardKeepPinned(bool on);
    bool clipboardDuplicates() const { return m_settings.clipboardDuplicates; }
    void setClipboardDuplicates(bool on);
    QString clipboardOpenAt() const { return m_settings.clipboardOpenAt; }
    bool clipboardPreviewRestore() const { return m_settings.clipboardPreviewRestore; }
    void setClipboardPreviewRestore(bool on);
    bool clipboardLinkTitles() const { return m_settings.clipboardLinkTitles; }
    void setClipboardLinkTitles(bool on);
    bool clipboardMaskSecrets() const { return m_settings.clipboardMaskSecrets; }
    void setClipboardMaskSecrets(bool on);
    QString clipboardOpenTab() const { return m_settings.clipboardOpenTab; }
    void setClipboardOpenTab(const QString& key);
    QVariantList clipboardOpenTabs() const { return m_clipboardOpenTabs; }
    void setClipboardOpenTabs(const QVariantList& tabs); // set by the app
    QVariantList clipboardEntryHotkeys() const { return m_clipboardEntryHotkeys; }
    void setClipboardEntryHotkeys(const QVariantList& rows); // set by the app
    // Keys recorded for an entry; empty takes its shortcut away. The app
    // keeps them in the history and says in the list whether they work.
    Q_INVOKABLE void setClipboardEntryHotkey(qint64 id, const QString& hotkey)
    {
        emit clipboardEntryHotkeyRequested(id, hotkey.trimmed());
    }
    bool clipboardPauseInFullScreen() const { return m_settings.clipboardPauseInFullScreen; }
    void setClipboardPauseInFullScreen(bool on);
    void setClipboardOpenAt(const QString& at);
    bool clipboardFlipAbove() const { return m_settings.clipboardFlipAbove; }
    void setClipboardFlipAbove(bool on);
    bool clipboardHoldToStep() const { return m_settings.clipboardHoldToStep; }
    bool clipboardPasteElevated() const { return m_settings.clipboardPasteElevated; }
    void setClipboardPasteElevated(bool on);
    void setClipboardHoldToStep(bool on);
    QString clipboardSearchBoxSide() const { return m_settings.clipboardSearchBoxSide; }
    void setClipboardSearchBoxSide(const QString& side);
    bool clipboardSearchBox() const { return m_settings.clipboardSearchBox; }
    bool clipboardSimple() const { return m_settings.clipboardSimple; }
    void setClipboardSimple(bool on);
    bool clipboardHoverPreview() const { return m_settings.clipboardHoverPreview; }
    void setClipboardHoverPreview(bool on);
    bool clipboardRowButtons() const { return m_settings.clipboardRowButtons; }
    void setClipboardRowButtons(bool on);
    void setClipboardSearchBox(bool on);
    QStringList clipboardExcludedApps() const { return m_settings.clipboardExcludedApps; }
    QStringList clipboardShiftInsertApps() const { return m_settings.clipboardShiftInsertApps; }
    int clipboardCount() const { return m_clipboardCount; }
    void setClipboardCount(int count); // set by the app
    QString clipboardNumberKeys() const { return m_settings.clipboardNumberKeys; }
    void setClipboardNumberKeys(const QString& keys);
    QString clipboardNumberKeysNote() const { return m_clipboardNumberKeysNote; }
    QString clipboardQuickPaste() const { return m_settings.clipboardQuickPaste; }
    void setClipboardQuickPaste(const QString& keys);
    QString clipboardQuickPasteError() const { return m_clipboardQuickPasteError; }
    void setClipboardQuickPasteError(const QString& error);
    QVariantMap clipboardKeys() const;
    bool clipboardKeysCustomized() const { return m_settings.clipboardKeys != ClipboardKeys::defaults(); }
    Q_INVOKABLE QString setClipboardKey(const QString& id, int key, int modifiers, int scanCode = 0);
    Q_INVOKABLE void clearClipboardKey(const QString& id);
    Q_INVOKABLE void resetClipboardKey(const QString& id);
    Q_INVOKABLE void resetAllClipboardKeys();
    // Checks whether another program holds this chord as a global hotkey (RegisterHotKey).
    void setHotkeyProbe(std::function<bool(unsigned modifiers, unsigned vk)> probe) { m_hotkeyProbe = std::move(probe); }
    QString clipboardKeyConflict(QKeyCombination key, bool askSystem) const;

    int kindOrder() const { return static_cast<int>(m_settings.resultKindOrder()); }
    void setKindOrder(int order);
    QString preferredTypes() const { return m_settings.preferredTypes.join(u"; "); }
    void setPreferredTypes(const QString& text);
    bool preferredTypesDefault() const { return m_settings.preferredTypes == Settings::defaultPreferredTypes(); }
    Q_INVOKABLE void resetPreferredTypes();
    QStringList preferredFolders() const { return m_settings.preferredFolders; }
    QStringList idlePreferredFolders() const { return m_idlePreferredFolders; }
    void setIdleFolders(const QStringList& preferred, const QStringList& newest); // set by the app, which has the index
    Q_INVOKABLE QString addPreferredFolder(); // asks for one; what is wrong with it, if anything
    Q_INVOKABLE void removePreferredFolder(int index);
    QStringList newestFolders() const { return m_settings.newestFolders; }
    QStringList idleNewestFolders() const { return m_idleNewestFolders; }
    QVariantList newestFolderOffers() const;
    void setReceivedFolders(std::vector<receivedfolders::Found> folders);
    Q_INVOKABLE QString addNewestFolder(); // as addPreferredFolder
    Q_INVOKABLE void addNewestFolders(const QStringList& folders); // an offer's
    Q_INVOKABLE void removeNewestFolder(int index);
    bool showModified() const { return m_settings.showModified; }
    void setShowModified(bool on);
    bool showModifiedTime() const { return m_settings.showModifiedTime; }
    void setShowModifiedTime(bool on);
    bool showFileSize() const { return m_settings.showFileSize; }
    void setShowFileSize(bool on);
    bool liveRefresh() const { return m_settings.liveRefresh; }
    void setLiveRefresh(bool on);
    bool typeCounts() const { return m_settings.typeCounts; }
    void setTypeCounts(bool on);
    bool typeKeywordSpace() const { return m_settings.typeKeywordSpace; }
    void setTypeKeywordSpace(bool on);
    bool doubleClickToOpen() const { return m_settings.doubleClickToOpen; }
    void setDoubleClickToOpen(bool on);
    bool defaultSystemMenu() const { return m_settings.defaultSystemMenu; }
    void setDefaultSystemMenu(bool on);
    bool clickPreviews() const { return m_settings.clickPreviews; }
    void setClickPreviews(bool on);
    bool tabEntersFavoriteFolder() const { return m_settings.tabEntersFavoriteFolder; }
    void setTabEntersFavoriteFolder(bool on);
    bool searchApps() const { return m_settings.searchApps; }
    void setSearchApps(bool on);
    bool searchWindows() const { return m_settings.searchWindows; }
    void setSearchWindows(bool on);
    bool searchSystem() const { return m_settings.searchSystem; }
    void setSearchSystem(bool on);
    bool matchChineseVariants() const { return m_settings.matchChineseVariants; }
    void setMatchChineseVariants(bool on);
    bool regexMode() const { return m_settings.regexMode; }
    void setRegexMode(bool on);
    QString fuzzyMode() const { return m_settings.fuzzyMode; }
    void setFuzzyMode(const QString& mode);
    bool thumbnails() const { return m_settings.thumbnails; }
    void setThumbnails(bool on);
    QStringList rowActions() const { return m_settings.rowActions; }
    void setRowActions(const QStringList& order);
    QStringList rowActionChoices() const;
    bool rowActionsDefault() const { return m_settings.rowActions == rowactions::defaults(); }
    Q_INVOKABLE void toggleRowAction(const QString& id); // shown (at the end) or not
    Q_INVOKABLE void moveRowAction(const QString& id, int by); // among those shown: -1 left, 1 right
    Q_INVOKABLE void resetRowActions() { setRowActions(rowactions::defaults()); }
    bool webSuggestions() const { return m_settings.webSuggestions; }
    void setWebSuggestions(bool on);
    bool webFallback() const { return m_settings.webFallback; }
    void setWebFallback(bool on);
    // 用哪个浏览器打开: the program the sites open in, empty for Windows'
    // default browser; the choices ({text, value}): the default, the
    // browsers Windows lists, and the program picked when it is none of them.
    QString webBrowser() const { return m_settings.webBrowser; }
    void setWebBrowser(const QString& program);
    QVariantList webBrowsers() const;
    // Asks for a browser's program and makes it the one; false when none was picked.
    Q_INVOKABLE bool chooseWebBrowser();
    QString sort() const { return m_settings.sort; }
    void setSort(const QString& sort);
    QString startList() const { return m_settings.startList; }
    void setStartList(const QString& list);
    int recentItems() const { return m_settings.recentItems; }
    void setRecentItems(int count);
    QString homeApps() const { return m_settings.homeApps; }
    void setHomeApps(const QString& apps);
    int homeAppsHidden() const { return static_cast<int>(m_settings.homeAppsHidden.size()); }
    Q_INVOKABLE void restoreHomeApps(); // the apps taken out of the row may show in it again
    int maxRows() const { return m_settings.maxRows; }
    void setMaxRows(int rows);
    bool favoritesOnStart() const { return m_settings.favoritesOnStart; }
    void setFavoritesOnStart(bool on);
    QString favoriteStyle() const { return m_settings.favoriteStyle; }
    void setFavoriteStyle(const QString& style);
    bool favoriteTiles() const { return m_settings.favoriteTiles(); }
    bool favoriteIconsOnly() const { return m_settings.favoriteIconsOnly(); }
    int favoriteTileLines() const { return m_settings.favoriteTileLines; }
    void setFavoriteTileLines(int lines);
    int clearAfterMinutes() const { return m_settings.clearAfterMinutes; }
    void setClearAfterMinutes(int minutes);
    QString openMode() const { return m_settings.openMode; }
    void setOpenMode(const QString& mode);
    bool autoPanelForContent() const { return m_settings.autoPanelForContent; }
    void setAutoPanelForContent(bool on);
    bool reopenWhereLeft() const { return m_settings.reopenWhereLeft; }
    bool pinnedOnTop() const { return m_settings.pinnedOnTop; }
    void setPinnedOnTop(bool on);
    bool keepPinned() const { return m_settings.keepPinned; }
    void setKeepPinned(bool on);
    bool pinnedCloses() const { return m_settings.pinnedCloses; }
    void setPinnedCloses(bool on);
    void setReopenWhereLeft(bool on);
    bool englishOnOpen() const { return m_settings.englishOnOpen; }
    void setEnglishOnOpen(bool on);
    int clipboardFillSeconds() const { return m_settings.clipboardFillSeconds; }
    void setClipboardFillSeconds(int seconds);
    QString numberKeys() const { return m_settings.numberKeys; }
    void setNumberKeys(const QString& keys);
    QString numberHints() const { return m_settings.numberHints; }
    void setNumberHints(const QString& hints);
    bool letterJump() const { return m_settings.letterJump; }
    void setLetterJump(bool on);
    bool letterJumpLauncherOnOpen() const { return m_settings.letterJumpLauncherOnOpen; }
    void setLetterJumpLauncherOnOpen(bool on);
    bool letterJumpDialogBarOnOpen() const { return m_settings.letterJumpDialogBarOnOpen; }
    void setLetterJumpDialogBarOnOpen(bool on);
    bool letterJumpClipboardOnOpen() const { return m_settings.letterJumpClipboardOnOpen; }
    void setLetterJumpClipboardOnOpen(bool on);
    int letterJumpOnOpenDelayMs() const { return m_settings.letterJumpOnOpenDelayMs; }
    void setLetterJumpOnOpenDelayMs(int delayMs);
    QString letterJumpKey() const { return m_settings.letterJumpKey; }
    void setLetterJumpKey(const QString& key);
    QString letterJumpKeys() const { return m_settings.letterJumpKeys; }
    void setLetterJumpKeys(const QString& keys);
    static QString defaultLetterJumpKeys() { return Settings::defaultJumpKeys(); }
    bool shortcutHelp() const { return m_settings.shortcutHelp; }
    void setShortcutHelp(bool on);
    bool footerHints() const { return m_settings.footerHints; }
    void setFooterHints(bool on);
    bool pureSearch() const { return m_settings.pureSearch; }
    bool scopeButton() const { return m_settings.scopeButton; }
    void setScopeButton(bool on);
    bool openAnimation() const { return m_settings.openAnimation; }
    void setOpenAnimation(bool on);
    QString searchShadow() const { return m_settings.searchShadow; }
    void setSearchShadow(const QString& shadow);
    bool rememberWindowSize() const { return m_settings.rememberWindowSize; }
    void setRememberWindowSize(bool on);
    QString settingsEdgeScroll() const { return m_settings.settingsEdgeScroll; }
    void setSettingsEdgeScroll(const QString& mode);
    bool donateOnGleaningPage() const { return m_settings.donateOnGleaningPage; }
    void setDonateOnGleaningPage(bool on);
    QStringList gleaningSeenWorks() const { return m_settings.gleaningSeenWorks; }
    // The page has shown these works (ids): added to the seen ones, in order; saved only when something is new.
    Q_INVOKABLE void markGleaningSeen(const QStringList& ids);
    bool hoverTips() const { return m_settings.hoverTips; }
    void setHoverTips(bool on);
    bool hoverTipsInterface() const { return m_settings.hoverTipsInterface; }
    void setHoverTipsInterface(bool on);
    bool hoverTipsActions() const { return m_settings.hoverTipsActions; }
    void setHoverTipsActions(bool on);
    bool hoverTipsPaths() const { return m_settings.hoverTipsPaths; }
    void setHoverTipsPaths(bool on);
    void setPureSearch(bool on);
    bool panelListsAll() const { return m_settings.panelListsAll; }
    void setPanelListsAll(bool on);
    QString numberKeysNote() const { return m_numberKeysNote; }
    QString previewWith() const { return m_settings.previewWith; }
    void setPreviewWith(const QString& with);
    QString previewHotkey() const { return m_settings.previewHotkey; }
    void setPreviewHotkey(const QString& shortcut);
    QString previewHotkeyError() const;
    QString openHotkey() const { return m_settings.openHotkey; }
    void setOpenHotkey(const QString& shortcut);
    QString openHotkeyError() const { return m_openHotkeyError; }
    QString revealHotkey() const { return m_settings.revealHotkey; }
    void setRevealHotkey(const QString& shortcut);
    QString revealHotkeyError() const { return m_revealHotkeyError; }
    QString terminalHotkey() const { return m_settings.terminalHotkey; }
    QVariantList resultPrograms() const;
    QString fileActionError() const { return m_fileActionError; }
    Q_INVOKABLE void addResultProgram();
    Q_INVOKABLE void removeResultProgram(int index);
    Q_INVOKABLE void setFileActionKey(int index, const QString& shortcut); // -1: terminal
    QString terminal() const { return m_settings.terminal; }
    void setTerminal(const QString& id);
    QString terminalCommand() const { return m_settings.terminalCommand; }
    void setTerminalCommand(const QString& command);
    QVariantList terminals() const;
    bool previewFollowsPointer() const { return m_settings.previewFollowsPointer; }
    void setPreviewFollowsPointer(bool on);
    bool previewRestore() const { return m_settings.previewRestore; }
    void setPreviewRestore(bool on);
    // Looks again at which number keys are taken (as the window comes to the
    // front: a program may have been started or closed meanwhile).
    Q_INVOKABLE void refreshNumberKeys();

    bool taskbarWinS() const { return m_settings.taskbarWinS; }
    bool winShiftS() const { return m_settings.winShiftS; }
    void setTaskbarWinS(bool on);
    QString winSState() const { return m_winSState; }
    void setWinSState(const QString& state, bool canRestartExplorer); // set by the app
    bool taskbarStartTyping() const { return m_settings.taskbarStartTyping; }
    void setTaskbarStartTyping(bool on);
    bool taskbarSearchBox() const { return m_settings.taskbarSearchBox; }
    void setTaskbarSearchBox(bool on);
    QString taskbarSearchBoxStyle() const { return m_settings.taskbarSearchBoxStyle; }
    void setTaskbarSearchBoxStyle(const QString& style);
    QString taskbarSearchBoxSide() const { return m_settings.taskbarSearchBoxSide; }
    void setTaskbarSearchBoxSide(const QString& side);
    QString trayLeftAction() const { return m_settings.trayLeftAction; }
    void setTrayLeftAction(const QString& action);
    QString trayMiddleAction() const { return m_settings.trayMiddleAction; }
    void setTrayMiddleAction(const QString& action);
    QVariantList trayLeftActions() const;
    QVariantList trayMiddleActions() const;
    bool searchBoxSupported() const;
    bool searchBoxCanChooseSide() const { return m_searchBoxCanChooseSide; }
    bool searchBoxShown() const { return m_searchBoxHidden.isEmpty(); }
    QString searchBoxHidden() const { return m_searchBoxHidden; } // why not: "pending", "noroom"... (App)
    void setSearchBoxShown(const QString& hidden); // set by the app: empty when shown
    QString searchBoxForm() const { return m_searchBoxForm; } // "" | "box" | "label" | "icon"
    void setSearchBoxForm(const QString& form); // set by the app
    // Set by the app: the box measured Windows 10's taskbar (StartAllBack,
    // ExplorerPatcher), where Windows' search is another thing (refreshTaskbarState).
    void setClassicTaskbar(bool classic);
    bool taskbarButtonPinned() const { return m_taskbarButtonPinned; }
    bool windowsSearchShown() const { return m_windowsSearchShown; }
    bool windowsTaskbarSearchInSettings() const { return m_windowsTaskbarSearchInSettings; }
    Q_INVOKABLE void refreshTaskbarState();
    // Has the taskbar button ask Windows to pin it (WinShunSearch.exe --pin):
    // the user says yes in Windows' own dialog. Where Windows does not ask,
    // the button's Start menu shortcut is selected in File Explorer for the
    // user to pin. False when there is no button program.
    Q_INVOKABLE bool pinTaskbarButton();
    // The Start menu shortcut to the taskbar button, selected in Explorer for
    // the user to pin. False when there is none.
    Q_INVOKABLE bool showTaskbarButton();

    QVariantList webShortcuts() const;
    QVariantList fileTypes() const;
    bool fileTypesDefault() const
    {
        return m_settings.fileTypes == Settings::defaultFileTypes() && m_settings.folderKeyword == u"folder" && m_settings.folderChipAt == 0;
    }
    // Each returns what is wrong ("已有这个类型"), empty when done.
    Q_INVOKABLE QString addFileType(const QString& name, const QString& extensions);
    Q_INVOKABLE QString renameFileType(int index, const QString& name);
    Q_INVOKABLE QString setFileTypeExtensions(int index, const QString& text); // "jpg, .PNG *.gif"
    Q_INVOKABLE QString setFileTypeKeyword(int index, const QString& text); // -1: folders
    Q_INVOKABLE QString setFileTypeFolder(int index, const QString& text);
    Q_INVOKABLE QString chooseFileTypeFolder(int index);
    QString folderKeyword() const { return m_settings.folderKeyword; }
    int folderChipAt() const { return m_settings.folderChipAt; }
    Q_INVOKABLE void removeFileType(int index);
    // A chip of the strip after 不限 (文件夹 or a kind) to another place (Settings::moveStripChip).
    Q_INVOKABLE void moveStripChip(int from, int to);
    Q_INVOKABLE void resetFileTypes();
    // The search panel's quick filters: [{name, query}]. Each returns what
    // is wrong ("已有这个名字", a query that cannot be read), empty when done.
    QVariantList quickFilters() const;
    Q_INVOKABLE QString addQuickFilter(const QString& name, const QString& query);
    Q_INVOKABLE QString renameQuickFilter(int index, const QString& name);
    Q_INVOKABLE QString setQuickFilterQuery(int index, const QString& query);
    Q_INVOKABLE QString setQuickFilterKeyword(int index, const QString& text); // ":NoBin" is nobin; empty: none
    Q_INVOKABLE void setQuickFilterSort(int index, const QString& sort); // a kSortNames name; empty: the order as it is (GitHub #392)
    Q_INVOKABLE void removeQuickFilter(int index);
    Q_INVOKABLE void moveQuickFilter(int index, int delta); // up (-1) or down (1) the chips

    QVariantList shares() const;
    QVariantList knownShares() const;
    QVariantList wslFolders() const;
    bool networkScanScheduled() const { return m_settings.networkScanScheduled; }
    QString networkScanFrom() const;
    QString networkScanUntil() const;
    int customShareScheduleCount() const;
    Q_INVOKABLE void setNetworkScanSchedule(bool scheduled, const QString& from, const QString& until);
    Q_INVOKABLE void resetAllShareSchedules();
    Q_INVOKABLE bool isWslPath(const QString& text) const;
    Q_INVOKABLE bool shareCovered(const QString& text) const;
    Q_INVOKABLE void startWslShare(int index);
    void setShareStatuses(std::vector<ShareIndexer::Status> statuses); // set by the app
    void setShareContentStatuses(std::vector<remotecontent::Indexer::Status> statuses); // set by the app
    Q_INVOKABLE void setShareContent(int index, bool on); // its files' contents indexed too (GitHub #114)
    Q_INVOKABLE void setShareScan(int index, bool scheduled, const QString& from, const QString& until, int depth);
    // mode: "global" (follow global schedule) | "always" (override: no window limit) | "custom" (override: from..until).
    Q_INVOKABLE void setShareScanMode(int index, const QString& mode, const QString& from, const QString& until, int depth);
    // "\\host", "\\host\": a server, whose shares can be listed; its name, else empty.
    Q_INVOKABLE QString serverOf(const QString& text) const;
    // Adds a share typed or chosen ("\\host\share[\folder]", or a mapped "Z:\...").
    // Returns why it cannot be, or an empty string once it is.
    Q_INVOKABLE QString addShare(const QString& text);
    Q_INVOKABLE void removeShare(int index);
    Q_INVOKABLE void verifyShare(int index);
    Q_INVOKABLE void signInToShare(int index);
    Q_INVOKABLE void acceptShareMissing(int index);
    // The shares of a server, in the background: serverSharesListed().
    Q_INVOKABLE void listServerShares(const QString& server);
    Q_INVOKABLE void signInToServer(const QString& server); // to list its shares
    void setSignedIn(const QString& path, const QString& problem); // set by the app: how signing in went
    // Why signing in to an http WebDAV address fails (webdav::httpSignInBlocked):
    // `failed`, once it did; else, as it asks for a sign-in.
    static QString httpSignInText(bool failed);

    void setSettings(const Settings& settings); // the file was changed outside this editor
    void setWindow(QWindow* window) { m_window = window; }
    void showPluginPage(const QString& pluginId); // the window's 插件 page at that plugin's card
    void setPlaces(SystemCatalog* places) { m_places = places; }

    // For a search of the settings that found nothing: the settings and
    // tools of Windows that fit `query` (as the launcher finds them), best
    // first, at most `max`: [{name, icon (an image URL), command}].
    Q_INVOKABLE QVariantList findWindowsSettings(const QString& query, int max) const;
    Q_INVOKABLE void openWindowsSetting(const QString& command);

    Q_INVOKABLE void addExcludedFolder(); // asks for the folder
    // Adds a typed/pasted excluded folder (supports %VAR% without auto-expanding,
    // GitHub #421). Returns why it cannot be added, or empty once added.
    Q_INVOKABLE QString addExcludedPath(const QString& text);
    static QString addExcludedPathTo(Settings& settings, const QString& text, bool& added);
    // The way back from the two above (撤销 under the search results): the
    // folder as it was added, case aside. False when it is not there.
    static bool removeExcludedPathFrom(Settings& settings, const QString& text);
    bool removeExcludedFolder(const QString& text);
    Q_INVOKABLE void removeExcludedPath(int index);
    Q_INVOKABLE bool addExcludedName(const QString& name);
    Q_INVOKABLE void removeExcludedName(int index);
    Q_INVOKABLE bool addExcludedTypes(const QString& text); // "wbk, .bak *.tmp"
    Q_INVOKABLE void removeExcludedType(int index);
    Q_INVOKABLE bool addExcludedFileNames(const QString& text); // "~$*; Thumbs.db"
    Q_INVOKABLE void removeExcludedFileName(int index);
    Q_INVOKABLE void removeDialogBarExcludedApp(int index);
    Q_INVOKABLE bool addContentExtensions(const QString& text); // "md, .log *.csv"
    Q_INVOKABLE void removeContentExtension(int index);
    Q_INVOKABLE bool addClipboardExcludedApp(const QString& name); // "KeePass", "keepass.exe"
    Q_INVOKABLE void removeClipboardExcludedApp(int index);
    Q_INVOKABLE bool addClipboardShiftInsertApp(const QString& name); // "xshell", "motty.exe"
    Q_INVOKABLE void removeClipboardShiftInsertApp(int index);
    Q_INVOKABLE bool addDoubleCtrlExcludedApp(const QString& name); // "TheFinals", "thefinals.exe"
    Q_INVOKABLE void removeDoubleCtrlExcludedApp(int index);
    // Adds a web shortcut (`index` -1) or changes the one at `index`. Returns
    // why it cannot be saved, or an empty string once it is.
    // `icon`: a picture chosen with pickWebIcon or webIconFromSvg, empty for
    // the site's own. `suggest`: its suggestion address, empty for none.
    Q_INVOKABLE QString saveWebShortcut(int index, const QString& keyword, const QString& name, const QString& url,
        const QString& home, const QString& icon = {}, const QString& suggest = {});
    // The suggestion address Win顺 knows for a search address's site
    // (knownSuggestUrl), offered in the form of a new shortcut; empty if none.
    Q_INVOKABLE QString knownSuggestUrl(const QString& url) const;
    Q_INVOKABLE void removeWebShortcut(int index);
    // To the top of the list: the first that searches is the one a search
    // without a keyword uses (the row for nothing found, the OCR's 网页搜索).
    Q_INVOKABLE void moveWebShortcutFirst(int index);
    Q_INVOKABLE void openWebShortcut(int index); // its site, to try it
    // Asks for a PNG, ICO or SVG to show for a shortcut and keeps it: {icon: its
    // name} to save with it, {error: why not}, or {} when cancelled.
    Q_INVOKABLE QVariantMap pickWebIcon();
    // SVG-looking clipboard text for the form's editable field; unrelated
    // text and oversized contents leave it empty.
    Q_INVOKABLE QString webIconClipboardText() const;
    // The field's SVG code, checked, drawn and kept as a picked one is; with
    // a .svg picked, both answer {icon, svg: its code} for the field.
    Q_INVOKABLE QVariantMap webIconFromSvg(const QString& text);
    // The SVG code a kept icon was drawn from, for the field; empty if none.
    Q_INVOKABLE QString webIconSvg(const QString& icon) const;
    // Asks for a file and adds the shortcuts in it (a keyword already here is
    // replaced), or writes them all to one: what came of it, to show.
    Q_INVOKABLE QString importWebShortcuts();
    Q_INVOKABLE QString exportWebShortcuts();
    // The icon of a shortcut's site (FileIconProvider::webIconUrl), by its home page.
    Q_INVOKABLE QString webIconUrl(const QString& homeUrl, bool dark) const;
    int siteIconsArrived() const { return m_siteIconsArrived; }
    Q_INVOKABLE void clearClipboard() { emit clipboardClearRequested(); } // what is in no group
    // Importing clipboard history from Ditto, a text file or a CSV file
    // (ClipImport): the file is picked here ("" if none), the app does the
    // import on a thread of its own and reports back. `split`: 0 a line each,
    // 1 paragraphs, 2 the whole file (text files only).
    Q_INVOKABLE QString pickClipboardImportFile();
    Q_INVOKABLE bool clipboardImportAsksSplit(const QString& path) const; // a plain text file
    Q_INVOKABLE QString dittoDatabase() const; // Ditto's own database, "" if there is none
    Q_INVOKABLE QString copyqData() const; // the folder of CopyQ's tabs, "" if there is none
    Q_INVOKABLE void importClipboard(const QString& path, int split);
    Q_INVOKABLE void cancelClipboardImport() { emit clipboardImportCancelled(); }
    bool clipboardImporting() const { return m_clipboardImporting; }
    QString clipboardImportMessage() const { return m_clipboardImportMessage; }
    // Set by the app: running (with how far it is), and how it ended.
    void setClipboardImportProgress(int done, int total);
    void setClipboardImportDone(const clipimport::Report& report, const QString& group);
    // Backing the clipboard history up into a zip and restoring one
    // (ClipBackupFiles.h): the file is picked here, the app does the work on
    // a thread and reports back. A restore replaces the history there is and
    // restarts Win顺: the page asks before restoreClipboard().
    Q_INVOKABLE void backUpClipboard();
    Q_INVOKABLE QString pickClipboardBackup(); // the backup to restore, "" if none
    Q_INVOKABLE void restoreClipboard(const QString& path);
    bool clipboardBackupBusy() const { return m_clipboardBackupBusy; }
    QString clipboardBackupMessage() const { return m_clipboardBackupMessage; }
    // Set by the app: how it ended. `stays`: through the window's next
    // opening (what the start did with a backup: told once it is seen).
    void setClipboardBackupDone(const QString& message, bool stays = false);
    Q_INVOKABLE void restartExplorer() { emit explorerRestartRequested(); }
    // "S" or "V": the letter out of Windows' DisabledHotkeys, though it is not ours.
    Q_INVOKABLE void giveBackToWindows(const QString& letter) { emit giveBackRequested(letter); }
    Q_INVOKABLE void restoreDefaults();
    Q_INVOKABLE void clearHistory() { emit historyClearRequested(); }
    Q_INVOKABLE void resetLauncherWidth() { emit launcherWidthResetRequested(); }
    Q_INVOKABLE void openDataFolder();
    Q_INVOKABLE void measurePlugins();
    Q_INVOKABLE void choosePluginFolder(bool reset);
    Q_INVOKABLE void finishPluginMove(bool confirmed);
    Q_INVOKABLE void exportDiagnostics();
    Q_INVOKABLE void learnDialogRule(); // a rule for the window the user brings to the front next
    Q_INVOKABLE void openDialogRules(); // dialogs.json in the editor
    // Automatic backups of the settings: into a folder asked for here; off.
    // Returns whether they are on now.
    Q_INVOKABLE bool chooseBackupFolder();
    Q_INVOKABLE void stopBackups();
    // The app moves the index files once the setting changes (App::applyIndexFolder).
    Q_INVOKABLE void chooseIndexFolder(); // asks for the folder
    Q_INVOKABLE void resetIndexFolder() { setIndexFolder({}); } // back to the default place
    Q_INVOKABLE void openIndexFolder();
    Q_INVOKABLE void restart() { emit restartRequested(); } // after changing the renderer
    bool removedByDeleting() const { return Settings::removedByDeleting(); }
    // 删除便携版 › 清理并退出 (GitHub #643): takes back what this copy added to
    // Windows and quits, saying so in a box (UninstallCleanup.h).
    Q_INVOKABLE void cleanUpAndQuit();

    // 拾穗计划 page
    Q_INVOKABLE void openUrl(const QString& url);
    Q_INVOKABLE void copyText(const QString& text);

    // AI 助手 page
    bool mcp() const { return m_settings.mcp; }
    void setMcp(bool on);
    bool mcpAllowOpen() const { return m_settings.mcpAllowOpen; }
    void setMcpAllowOpen(bool on);
    bool mcpClipboard() const { return m_settings.mcpClipboard; }
    void setMcpClipboard(bool on);
    bool mcpScreenshot() const { return m_settings.mcpScreenshot; }
    void setMcpScreenshot(bool on);
    bool mcpPlugins() const { return m_settings.mcpPlugins; }
    QString mcpSettings() const { return m_settings.mcpSettings; }
    void setMcpSettings(const QString& mode);
    void setMcpPlugins(bool on);
    bool mcpPluginActions() const { return m_settings.mcpPluginActions; }
    void setMcpPluginActions(bool on);
    QStringList mcpExcludedPaths() const;
    Q_INVOKABLE void addMcpExcludedFolder(); // asks for the folder
    Q_INVOKABLE void removeMcpExcludedPath(int index);
    QString mcpStatus() const { return m_mcpStatus; }
    void setMcpStatus(const QString& status); // set by the app: who is connected
    QString cliTally() const { return m_cliTally; }
    // Set by the app: how often ws was run and when last. Not part of mcpStatus: that is a
    // row's text, and a line that comes with the first run pushes the rows below it down.
    void setCliTally(const QString& tally);
    QVariantList mcpClients() const { return m_mcpClients; }
    QString mcpRelayPath() const { return m_mcpRelayPath; }
    Q_INVOKABLE void refreshMcpClients(); // looks again (the window opens); it walks the PATH for `claude`, which a dead share stalls
    // Only whether Claude Code's Skill file is there (one path): for the window coming to the front
    // and the page showing, where refreshMcpClients() would stall the GUI thread on that PATH.
    Q_INVOKABLE void refreshSkillState();

    // The window is kept while hidden (App::showSettings): what may change
    // outside Win顺 meanwhile is read again as it comes back.
    // The window activated (SettingsWindow.onActiveChanged): the taskbar,
    // file managers, number keys, double Ctrl clash, Opus, ws on the PATH.
    // Skipped while it opens: finishOpening() reads them after the first frame.
    Q_INVOKABLE void windowActivated();
    void beginOpening() { m_opening = true; }
    // After the first frame of an opening: all of windowActivated()'s, and
    // the AI clients and the shares, WSL and known folders offered.
    void finishOpening();
    bool opening() const { return m_opening; }
    // Hidden: the lines about how the last action went (诊断包, 导入, AI
    // client, plugin, favorite, ws), gone as with a window made anew; not
    // while that action still runs.
    Q_INVOKABLE void forgetMessages();
    Q_INVOKABLE void connectMcpClient(const QString& id); // writes Win顺 into its configuration; mcpMessage says how it went
    Q_INVOKABLE void copyMcpSnippet(const QString& id); // its configuration (or command) to the clipboard; "": the generic JSON
    Q_INVOKABLE void installMcpSkill(const QString& id); // Claude Code's Skill for ws; mcpMessage says how it went
    CliSetup* cli() const { return m_cli; }
    QString mcpMessage() const { return m_mcpMessage; }
    bool mcpSkillBusy() const { return m_mcpSkillBusy; }
    Q_INVOKABLE void clearMcpMessage() { setMcpMessage({}); }
    Q_INVOKABLE void openMcpLog(); // mcp.log, or the data folder while there is none

    // 插件 page
    PluginSettings* plugins() const { return m_plugins; }
    bool pluginBuiltinsExpanded() const { return m_settings.pluginBuiltinsExpanded; }
    bool mergeFileScope() const { return m_settings.mergeFileScope; }
    QString queryHistoryKeys() const { return m_settings.queryHistoryKeys; }
    void setMergeFileScope(bool merged);
    bool appsTab() const { return m_settings.appsTab; }
    void setAppsTab(bool on);
    void setQueryHistoryKeys(const QString& keys);
    bool queryHistoryHover() const { return m_settings.queryHistoryHover; }
    void setQueryHistoryHover(bool on);
    QString logoRightClick() const { return m_settings.logoRightClick; }
    void setLogoRightClick(const QString& action);
    bool searchLogo() const { return m_settings.searchLogo; }
    void setSearchLogo(bool on);
    void setPluginBuiltinsExpanded(bool expanded);
    OcrPackage* ocrPackage() const { return m_ocrPackage; }
    void useOcrPackage(OcrPackage* package); // before the settings window is created

    // 收藏夹 page
    FavoritesSettings* favorites() const { return m_favorites; }
    UserAppsSettings* userApps() const { return m_userApps; }

signals:
    void screenshotPluginChanged();
    void diagnosticsChanged();
    void diagnosticsExportRequested();
    void dialogRuleStatusChanged();
    void dialogRuleLearnRequested();
    void dialogRulesFileRequested();
    void historyCountChanged();
    void historyClearRequested();
    void launcherWidthSetChanged();
    void launcherWidthResetRequested();
    void changed();
    void hotkeyErrorChanged();
    void contentIndexStatusChanged();
    void monitorChanged();
    void giveBackMemoryRequested();
    void pagesWentAway();
    void pluginStorageChanged();
    void pluginMoveRequested(const QString& target);
    void indexFolderChanged();
    void recordingHotkeyChanged(); // the app suspends its hotkeys meanwhile
    void autostartChanged();
    void autostartRequested(bool on); // the switch: App writes it, then refreshAutostart()
    void winVStateChanged();
    void winSStateChanged();
    void searchBoxShownChanged();
    void searchBoxFormChanged();
    void taskbarStateChanged();
    void fileManagersChanged();
    void arkePreviewChanged();
    void clipboardCountChanged();
    void clipboardOpenTabsChanged();
    void clipboardEntryHotkeysChanged();
    void clipboardKeysChanged();
    void clipboardEntryHotkeyRequested(qint64 id, const QString& hotkey);
    void numberKeysNoteChanged();
    void doubleCtrlClashChanged();
    void doubleTapActionsChanged();
    void doubleTapNoteChanged();
    void trayActionsChanged();
    void opusFolderMenuChanged();
    void opusRestarted(); // setOpusFolderMenu started Opus again: it came to the front
    void clipboardClearRequested();
    void clipboardImportChanged();
    void clipboardImportRequested(const QString& path, int split);
    void clipboardImportCancelled();
    void clipboardBackupChanged();
    void clipboardBackupRequested(const QString& path);
    void clipboardRestoreRequested(const QString& path);
    void copySoundRequested(); // 复制提示音 switched on: to be heard once
    void explorerRestartRequested(); // Win+V changes hands when Explorer starts again
    void giveBackRequested(const QString& letter);
    void edited(const ws::Settings& settings);
    void restartRequested();
    void sharesChanged();
    void siteIconArrived();
    // `problem` is empty when the server answered; `signIn` when it wants a user name first.
    void serverSharesListed(const QString& server, const QStringList& shares, const QString& problem, bool signIn);
    void shareVerifyRequested(const QString& path);
    void shareAcceptRequested(const QString& path);
    void foldersChanged();
    void drivesChanged();
    void folderVerifyRequested(const QString& path); // as IndexService has it (FolderStatus::path)
    void idleFoldersChanged();
    void signInRequested(const QString& path); // a share, or "\\host"
    void signedIn(const QString& path, const QString& problem); // empty problem: connected
    void mcpStatusChanged();
    void cliTallyChanged();
    void mcpClientsChanged();
    void mcpMessageChanged();
    void indexAccessStateChanged();
    void elevatedRestartRequested();
    void indexServiceInstallRequested(bool install); // false: uninstall
    // A favorite that is a page or an option of these settings, tried here
    // (FavoritesSettings; GitHub #601): its command, "winshun:settings/…".
    void settingsPlaceRequested(const QString& command);
    // 功能一览's 试一下 (tryFeature).
    void featureRequested(const QString& what);

private:
    friend class PluginSettings; // edits m_settings' plugin sections and commits
    friend class FavoritesSettings; // reads the web shortcuts' keywords and the window
    friend class UserAppsSettings; // edits m_settings' [Apps] and commits
    QTimer* m_incubationHurry = nullptr; // hurryIncubation's, made on its first use
    QPointer<QObject> m_incubationWindow;
    void commit();
    void setResultHotkey(QString& binding, QString& error, const QString& shortcut);
    void refreshKnownPlaces(); // m_knownShares, m_knownWsl, m_knownFolders read again; told when they changed
    void refreshOnReturn(); // windowActivated()'s (sync)
    void refreshOnReturnAsync(bool full, bool knownPlaces = false); // off the GUI thread, coalescing overlapping activations
    void applyTaskbarState(bool pinned, bool shown, bool inSettings, bool canChooseSide);
    void applyFileManagers(const QStringList& managers);
    void applyArkePreview(bool connected);
    void applyDoubleCtrlClash(const QString& powerToysCtrl, bool pulseCtrl);
    void applyOpusFolderMenu(const QString& state, const QString& taken, bool running);
    void applyMcpClients(QVariantList clients, QString relayPath);
    void applySkillState(const QString& file, bool there);
    void applyKnownPlaces(std::vector<unc::Known> shares, std::vector<wsl::Distribution> wsl,
        std::vector<Settings::KnownFolder> folders);
    void noteDerivedChanges(); // foldersChanged / drivesChanged / clipboardKeysChanged / doubleCtrlClashChanged when their inputs changed
    // m_settings.indexFolders as IndexService has them (Settings::indexFolderPath),
    // worked out when they change, not each time the cards are: no disk is read for those.
    const std::vector<std::wstring>& folderKeys() const;
    QVariantMap keepSvgIcon(QByteArrayView svg); // pickWebIcon's and webIconFromSvg's answer for SVG code
    void setIndexFolder(const QString& folder);
    void setMcpMessage(const QString& message);
    QVariantList trayActionsFor(const QString& current) const;

    Settings m_settings;
    QString m_runningRenderer; // resolved: never "auto"
    QString m_hotkeyError;
    QString m_panelHotkeyError;
    QString m_dropPieHotkeyError;
    QString m_settingsHotkeyError;
    QString m_previewHotkeyError;
    QString m_dialogJumpHotkeyError;
    QString m_openHotkeyError;
    QString m_revealHotkeyError;
    QString m_fileActionError;
    QString m_numberKeysNote;
    QString m_clipboardNumberKeysNote;
    QString m_clipboardQuickPasteError;
    QString m_doubleCtrlClash;
    bool m_pulseCtrlClash = false;
    QString m_powerToysCtrl;
    bool m_pulseCtrl = false;
    QVariantList m_doubleTapPluginActions;
    QString m_doubleTapNote;
    QString m_folderMenuHotkeyError;
    QString m_pastePlainHotkeyError;
    bool m_screenshotInstalled = false;
    bool m_screenshotHistory = false;
    QStringList m_screenshotHotkeys;
    QString m_opusFolderMenu = QStringLiteral("manual");
    QString m_opusFolderMenuTaken;
    QString m_opusFolderMenuProblem;
    bool m_opusRunning = false;
    int m_historyCount = 0;
    bool m_launcherWidthSet = false;
    int m_siteIconsArrived = 0;
    QString m_contentIndexStatus;
    QString m_contentIndexTone = QStringLiteral("ok");
    double m_contentIndexProgress = -1;
    HealthMonitor* m_monitor = nullptr; // App's
    QString m_pluginFolder;
    QString m_pluginSize, m_pluginTarget, m_pluginProblem;
    int m_pluginCheck = 0;
    bool m_measuringPlugins = false;
    IndexFolderState m_indexFolderState;
    IndexAccessState m_indexAccessState;
    QStringList m_fileManagers {QStringLiteral("explorer")};
    void refreshArkePreview();
    bool arkePlace() const; // Arke there, and the folder menu's places include it
    bool m_arkePreviewConnected = false;
    bool m_recordingHotkey = false;
    QString m_winVState = QStringLiteral("off");
    QString m_winSState = QStringLiteral("off");
    bool m_canRestartExplorer = false;
    bool m_taskbarButtonPinned = false;
    bool m_windowsSearchShown = true;
    bool m_windowsTaskbarSearchInSettings = true;
    bool m_searchBoxCanChooseSide = true;
    QString m_searchBoxHidden = QStringLiteral("pending");
    QString m_searchBoxForm;
    bool m_classicTaskbar = false;
    QString m_clipboardHotkeyError;
    int m_clipboardCount = 0;
    QVariantList m_clipboardOpenTabs;
    QVariantList m_clipboardEntryHotkeys;
    std::function<bool(unsigned, unsigned)> m_hotkeyProbe;
    bool m_clipboardImporting = false;
    QString m_clipboardImportMessage;
    bool m_clipboardBackupBusy = false;
    bool m_clipboardBackupStays = false;
    QString m_clipboardBackupMessage;
    QPointer<QWindow> m_window;
    QString m_pickedWebIcon; // chosen in a form not saved yet: kept from pruning
    QString m_diagnosticsStatus;
    bool m_diagnosticsBusy = false;
    QString m_dialogRuleStatus;
    bool m_dialogRuleLearning = false;
    std::vector<ShareIndexer::Status> m_shareStatuses;
    std::vector<remotecontent::Indexer::Status> m_shareContentStatuses;
    std::vector<unc::Known> m_knownShares; // read with the window, again as it opens (refreshKnownPlaces)
    std::vector<wsl::Distribution> m_knownWsl;
    QStringList m_wslStarting;
    QHash<QString, QString> m_wslStartProblems;
    std::vector<IndexService::FolderStatus> m_folderStatuses;
    QStringList m_idlePreferredFolders;
    QStringList m_idleNewestFolders;
    std::vector<receivedfolders::Found> m_receivedFolders; // read as the window opens
    std::vector<Settings::KnownFolder> m_knownFolders; // read with the window, again as it opens (refreshKnownPlaces)
    QStringList m_foldersAnnounced; // as foldersChanged() last had them
    QList<NetworkShare> m_sharesAnnounced;
    std::optional<QStringList> m_selectedDrivesAnnounced;
    bool m_includeRemovableAnnounced = false;
    struct ClipboardKeysDeps {
        ClipboardKeys keys;
        QString numberKeys;
        QString quickPaste;
        QString hotkey;
        QString panelHotkey;
        QString settingsHotkey;
        QString clipboardHotkey;
        QString folderMenuHotkey;
        QString pastePlainHotkey;
        QString dropPieHotkey;
        QList<Settings::CommandHotkey> commandHotkeys;

        bool operator==(const ClipboardKeysDeps&) const = default;
    };
    static ClipboardKeysDeps clipboardKeysDepsOf(const Settings& settings);
    ClipboardKeysDeps m_clipboardKeysAnnounced;
    bool m_doubleCtrlAnnounced = false;
    QString m_doubleTapKeyAnnounced;
    QString m_doubleCtrlKeyAnnounced;
    QString m_clipboardDoubleTapAnnounced;
    QElapsedTimer m_lastReturnRefresh;
    bool m_returnRefreshInFlight = false;
    bool m_returnRefreshPending = false;
    bool m_returnRefreshPendingFull = false;
    bool m_returnRefreshPendingKnownPlaces = false;
    mutable QStringList m_folderKeysOf; // folderKeys(): of these
    mutable std::vector<std::wstring> m_folderKeys;
    SystemCatalog* m_places = nullptr; // the app's; outlives the window
    std::unique_ptr<ShortcutCapture> m_capture; // while recording a hotkey
    struct TaskbarWatch; // the taskbar's pinned programs and Windows' search box setting
    std::unique_ptr<TaskbarWatch> m_taskbarWatch;
    QString m_mcpStatus;
    QString m_cliTally;
    QVariantList m_mcpClients;
    QString m_mcpRelayPath;
    QString m_mcpMessage;
    bool m_mcpSkillBusy = false; // installMcpSkill is waiting for ws
    bool m_autostart = false;
    bool m_opening = false; // shown, its first frame not drawn yet (beginOpening)
    bool m_knownPlacesFresh = true; // read by the constructor, for the first opening
    PluginSettings* m_plugins = nullptr; // a child
    OcrPackage* m_ocrPackage = nullptr;
    FavoritesSettings* m_favorites = nullptr; // a child
    UserAppsSettings* m_userApps = nullptr; // a child
    CliSetup* m_cli = nullptr; // a child
};

} // namespace ws
