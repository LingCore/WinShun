// Wallpaper-layer Z-order attachment, Peek topmost promotion, multi-monitor
// work areas, and opt-in system desktop icon visibility for winshun.deskbox.
// Zero Explorer DLL injection; handles Win10 and Win11 24H2/25H2 layouts.
#pragma once

#include "Model.h"

#include <windows.h>

#include <array>
#include <span>
#include <vector>

namespace deskbox {

struct MonitorInfo {
    HMONITOR handle = nullptr;
    RectI workArea; // physical pixels
    RectI fullArea; // physical pixels
    UINT dpi = 96;
    bool primary = false;
};

// Explorer reports icon size in logical units and grid spacing in desktop pixels.
struct DesktopView {
    int iconSize = 48;
    int spacingX = 0;
    int spacingY = 0;
    UINT dpi = 96;
    bool operator==(const DesktopView&) const = default;
};

struct DesktopIconMetrics {
    int width = 0;
    int height = 0;
    int iconPx = 0;
    int padding = 0;
    int fontPx = 0;
    int linePx = 0;
    LOGFONTW font {};
    int anchorY() const { return padding + iconPx / 2; }
};

// Called off the UI thread, in an initialized COM apartment. Reads only.
std::optional<DesktopView> explorerDesktopView();
DesktopView savedDesktopView();
DesktopIconMetrics desktopIconMetrics(const DesktopView& view, UINT dpi);
std::optional<RectI> desktopIconRect(DesktopPosition point, const RectI& work, const DesktopIconMetrics& metrics,
    const std::vector<RectI>& occupied);
std::vector<DesktopPosition> desktopGroupPositions(DesktopPosition point, const RectI& work, const DesktopIconMetrics& metrics,
    std::vector<RectI> occupied, std::size_t count);

// Enumerates all active monitors with PerMonitorV2 DPI and work areas.
std::vector<MonitorInfo> enumerateMonitors();
RectI primaryWorkAreaLogical();
RectI boxPixelRect(const RectI& logical, UINT dpi);
// Work area (in logical coordinates at that monitor's DPI) of the monitor containing `hwnd` or `screenPt`.
RectI workAreaLogicalForWindow(HWND hwnd);
RectI workAreaLogicalForRect(const RECT& physicalRect, UINT* dpiOut = nullptr);
// Picks the monitor whose logical work area contains (or is closest to) the box center,
// preserving multi-monitor layouts instead of snapping secondary-monitor boxes back to primary.
RectI workAreaLogicalForBox(const std::vector<MonitorInfo>& monitors, int boxX, int boxY, int boxW, int boxH, UINT* dpiOut = nullptr);
UINT dpiForRect(const RectI& physicalRect);
UINT dpiForWindow(HWND hwnd);

// Public Desktop path (C:\Users\Public\Desktop), merged with user Desktop for complete desktop view.
std::wstring publicDesktopFolder();

// Finds Explorer's SHELLDLL_DefView and its immediate host window (Progman or WorkerW).
HWND findShellDefView();
HWND findDesktopHost();

// Keep the desktop host and other windows in place while attaching a box.
void positionAboveDesktop(HWND hwnd, HWND host);

// Popups and Shell dialogs owned by a desktop-attached box raise Explorer's
// entire owner group over applications when activated. Only detached Peek
// boxes may own them.
HWND detachedPopupOwner(HWND owner);

// True when a visible desktop box is separated from `host` by a visible
// foreign window (e.g. clicking the desktop raises owned boxes over apps while
// Progman stays at the bottom), is below `host`, or still carries WS_EX_TOPMOST.
bool boxSeparatedFromDesktop(HWND hwnd, HWND host, std::span<const HWND> group);

// Restores any visible desktop boxes (except those temporarily detached during
// activation) that drifted away from `host` or lost their owner, preserving
// their relative Z order.
void keepBoxesAboveDesktop(std::span<const HWND> visibleBoxes, std::span<const HWND> pendingOwnerRestore, HWND host);

// Handles WM_WINDOWPOSCHANGING on a box window. Returns true when the box's
// desktop owner was detached and `restoreMessage` posted so activation does
// not register the box as Explorer's last active popup.
bool handleBoxWindowPosChanging(HWND hwnd, WINDOWPOS& pos, bool peekActive, UINT restoreMessage);

// Handles WM_WINDOWPOSCHANGED on a box window so clicking the desktop (which
// sends SWP_NOACTIVATE Z-order raises to owned boxes while Progman stays at
// bottom) cannot leave boxes above normal applications, while Win+D raises
// Progman and boxes together cleanly.
void handleBoxWindowPosChanged(HWND hwnd, const WINDOWPOS& pos, bool peekActive,
    std::span<const HWND> visibleBoxes, std::span<const HWND> pendingOwnerRestore, HWND host);

// Show on the desktop, or detach and promote to topmost for Peek.
void showBoxWindow(HWND hwnd, bool peek, bool activate = false);

// Queries or toggles Windows' native desktop icons (via SHELLDLL_DefView 0x7402).
bool desktopIconsVisible();
bool setDesktopIconsVisible(bool visible);

// Registers the "TaskbarCreated" message ID to detect explorer.exe restarts.
UINT taskbarCreatedMessage();

// WM_COPYDATA identifier & window class used by `WinShunDeskBox.exe --cmd <verb>`
// (launched from the HKCU desktop background right-click menu) to relay commands
// to the running resident WinShunDeskBox instance in <5 ms.
inline constexpr ULONG_PTR kCopyDataDeskBoxCmd = 0x57534442u; // 'WSDB'
inline constexpr wchar_t kDeskBoxHostWindowClass[] = L"WinShunDeskBoxHost";
inline constexpr wchar_t kDesktopBgMenuRegPath[] = L"Software\\Classes\\DesktopBackground\\Shell\\WinShun.DeskBox";

// Returns whether Windows Explorer's context menu uses dark mode (`AppsUseLightTheme == 0`).
bool windowsExplorerMenuIsDark(bool fallbackDark);

// Installs or cleanly removes our zero-DLL-injection HKCU cascading submenu under
// `baseKeyPath` (defaults to `kDesktopBgMenuRegPath`).
// `subIcons` optionally provides per-verb `.ico` paths for the 5 child actions (001..005).
// Appears in Win10 desktop right-click & Win11 "显示更多选项" / Shift+right-click.
bool applyDesktopContextMenu(bool enabled, const std::wstring& exePath, const std::wstring& iconSpec,
    bool chinese, const std::array<std::wstring, 5>& subIcons = {},
    const wchar_t* baseKeyPath = kDesktopBgMenuRegPath);

// Sends a UTF-8 command ("auto-categorize" | "toggle" | "peek" | "privacy" | "manage")
// to the running WinShunDeskBoxHost window. Returns true if delivered.
bool sendRunningHostCommand(std::string_view cmd);

} // namespace deskbox
