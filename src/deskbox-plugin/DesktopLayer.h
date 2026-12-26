// Wallpaper-layer Z-order attachment, Peek topmost promotion, multi-monitor
// work areas, and opt-in system desktop icon visibility for winshun.deskbox.
// Zero Explorer DLL injection; handles Win10 and Win11 24H2/25H2 layouts.
#pragma once

#include "Model.h"

#include <windows.h>

#include <array>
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

// Place a box directly above its owner without moving the owner itself.
void positionAboveDesktop(HWND hwnd);

// Attaches `hwnd` (a WS_POPUP | WS_EX_TOOLWINDOW) to the desktop layer so it
// sits below all normal app windows and survives Win+D (Show Desktop).
void attachToDesktopLayer(HWND hwnd);

// Promotes `hwnd` to topmost for Peek mode, or returns it to the desktop layer.
void setPeekLayer(HWND hwnd, bool peek, bool activate = false);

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
