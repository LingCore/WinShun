#pragma once

// What the files App is written in share: App*.cpp, one for each part of what it looks after.

#include "App.h"
#include "Catalog.h"
#include "Favorites.h"
#include "HealthMonitor.h"
#include "QuickLook.h"
#include "ServiceVolumeAccess.h"
#include "platform/HotPages.h"
#include "platform/WinV.h"

#include <windows.h>

#include <chrono>

namespace ws::appparts {

using namespace std::chrono_literals;

bool localSendNeedsUpdate(const plugin::Catalog& catalog);

constexpr int kDialogJumpHotkeyId = 2; // Ctrl+G, while a file dialog is in front
constexpr int kWinVHotkeyId = 3; // Win+V: the clipboard history, once Explorer gave it up (winv::)
constexpr int kClipboardHotkeyId = 4; // another shortcut for the clipboard history
constexpr int kWinSHotkeyId = 5; // Win+S: the launcher over the taskbar, once Explorer gave it up (winv::)
constexpr int kScreenClipHotkeyId = 6; // Win+Shift+S, which Explorer gives up with Win+S: the screen capture
constexpr int kFolderMenuHotkeyId = 7; // the folder menu in the window in front (GitHub #25)
constexpr int kPanelHotkeyId = 8; // directly open the full search panel (#206)
constexpr int kPastePlainHotkeyId = 9; // the clipboard pasted as plain text into the window in front (#408)
constexpr int kSettingsHotkeyId = 10; // directly open or toggle the settings window
constexpr int kDropPieHotkeyId = 16; // the drop pie for the files selected (GitHub #687)
constexpr int kQuickPasteHotkeyId = 20; // + 1…9: paste without opening the clipboard
// + 0…std::size(kPreviewHolds)-1: hotkeys held while another program's preview is up (#669, #755, #795).
constexpr int kPreviewHotkeyId = 40;
struct PreviewHold {
    unsigned when;
    UINT modifiers;
    UINT vk;
    bool repeats = false;
};
inline constexpr PreviewHold kPreviewHolds[] {
    {QuickLook::HoldEscape, 0, VK_ESCAPE, false},
    {QuickLook::HoldFileKeys, 0, VK_DELETE, false},
    {QuickLook::HoldFileKeys, 0, VK_F2, false},
    {QuickLook::HoldCopy, MOD_CONTROL, 'C', false},
    {QuickLook::HoldSelectAll, MOD_CONTROL, 'A', false},
    {QuickLook::HoldScroll, MOD_CONTROL, 'J', true},
    {QuickLook::HoldScroll, MOD_CONTROL, 'N', true},
    {QuickLook::HoldScroll, MOD_CONTROL, 'K', true},
    {QuickLook::HoldScroll, MOD_CONTROL, 'P', true},
    {QuickLook::HoldScroll, MOD_CONTROL, 'U', true},
    {QuickLook::HoldScroll, MOD_CONTROL, 'D', true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_DOWN, true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_UP, true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_LEFT, true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_RIGHT, true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_NEXT, true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_PRIOR, true},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_HOME, false},
    {QuickLook::HoldScroll, MOD_CONTROL, VK_END, false},
    {QuickLook::HoldZoom, MOD_CONTROL, VK_OEM_PLUS, true},
    {QuickLook::HoldZoom, MOD_CONTROL | MOD_SHIFT, VK_OEM_PLUS, true},
    {QuickLook::HoldZoom, MOD_CONTROL, VK_ADD, true},
    {QuickLook::HoldZoom, MOD_CONTROL, VK_OEM_MINUS, true},
    {QuickLook::HoldZoom, MOD_CONTROL, VK_SUBTRACT, true},
    {QuickLook::HoldZoom, MOD_CONTROL, '0', false},
    {QuickLook::HoldZoom, MOD_CONTROL, VK_NUMPAD0, false},
};
// + 0…kEntryHotkeys - 1: entries' own shortcuts (Clip::hotkey), pasting each anywhere.
constexpr int kEntryHotkeyId = 100;
static_assert(kPreviewHotkeyId + int(std::size(kPreviewHolds)) <= kEntryHotkeyId);
constexpr int kEntryHotkeys = 200;
// PluginHotkeys' owner of the commands' shortcuts (applyCommandHotkeys): no
// plugin's id, which has no colon. As many as one owner may register.
constexpr QLatin1StringView kCommandKeysOwner(":commands");

// And of the favorites' own shortcuts (applyFavoriteHotkeys).
constexpr QLatin1StringView kFavoriteKeysOwner(":favorites");

// The screen a monitor is, as Qt knows it; the primary when none is.
QScreen* screenOf(HMONITOR monitor);

// Qt's screens at the scale Windows has for them (platform/ScreenScale.h:
// after a sleep or hibernation Qt may have every monitor at 100%, and the
// windows a size too small). Before a window is shown and a while after
// waking; said in the log when it had to be put right, with `when`. Not
// asked again within ten seconds: a monitor still dark stays unread.
void reconcileScreenScale(const char* when);

// The favorites' keywords (keyword, name), which the plugins' give way to.
QList<std::pair<QString, QString>> favoriteKeywords(const Favorites& favorites);

constexpr auto kServiceRecheck = 5min;

// Where the index reads NTFS volumes from (Settings::indexAccess, GitHub
// #21): the volumes themselves when running as administrator (unless told
// service or walk), else the index service (WinShunService.exe) when it
// answers, else nowhere: the volumes are walked and watched. `wantsService`:
// the service would be used, so it is looked for again while it is not
// (App::startServiceRetry); a portable copy too, for one installed from its
// settings. WINSHUN_PIPE names another pipe, for tests with
// `WinShunService.exe --console --pipe NAME`.
struct AccessChoice {
    std::shared_ptr<ntfs::VolumeAccess> access;
    bool wantsService = false;
    QString why; // the service wanted and not used: why (English, from the pipe client)
    ntfs::ServiceState state = ntfs::ServiceState::Unknown; // the SCM's word, when the service is wanted
};

// Not installed, disabled or stopped: nothing listens on the pipe, so it is
// not asked (WINSHUN_SERVICE pretends one of these on a computer that has it).
bool serviceAbsent(ntfs::ServiceState state);

// Never there (or switched off by someone): no waiting for it at start, and
// looked for again only now and then.
bool serviceLongAbsent(ntfs::ServiceState state);

inline const QString kServiceNotRunning = QStringLiteral("the index service is not running");

AccessChoice chooseVolumeAccess(const QString& mode);

bool isDarkMode();


// What is remembered between runs that is not a setting: the windows'
// spots and sizes, the launcher's last choices.
QString statePath();

// Rounded corners and the shadow, for our windows without a system title bar
// (the launcher, the clipboard, the bar by file dialogs, the settings
// window). Windows 11 draws their borders; WindowEdge.qml is the Windows 10 fallback.
void styleWindow(QWindow* window, bool backdrop = false);

inline App* g_launcherApp = nullptr; // for foregroundChanged, a hook's callback

// The pages that stay when the memory is given back (IdleTrim's `keep`), as
// blocks for the 运行状况 page and the diagnostics package: addresses to ask
// Windows about, never read. Any thread.
// `imagesOnly`: as the lean giving back leaves them (only the program images'
// pages), not those Windows being short of memory leaves (Heap pages too).
HealthMonitor::Blocks keptBlocks(const std::shared_ptr<HotPages>& launcher, const std::shared_ptr<HotPages>& clipboard,
    const std::shared_ptr<HotPages>& bar, std::size_t most, bool imagesOnly = true);

const plugin::Command* commandOf(const plugin::Catalog& catalog, const QString& pluginId, const QString& commandId);

// The item a plugin command's own shortcut runs (Command::shortcutRuns);
// empty: it opens the search box.
QString shortcutRuns(const plugin::Catalog& catalog, const QString& pluginId, const QString& commandId);

// How a reconcile of Explorer's DisabledHotkeys came about (winv::Origin).
winv::Origin winKeyOrigin(bool initial);

// For the settings page: empty while the box is on the taskbar.
QString searchBoxHiddenName(taskbar::SearchBox::Hidden why);

QString searchBoxFormName(std::optional<taskbar::Form> form);

} // namespace ws::appparts
