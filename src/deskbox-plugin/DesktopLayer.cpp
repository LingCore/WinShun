#include "DesktopLayer.h"

#include <shellscalingapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>

namespace deskbox {
namespace {

constexpr UINT kCmdToggleDesktopIcons = 0x7402;

BOOL CALLBACK enumMonitorsProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam)
{
    auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(lParam);
    MONITORINFOEXW mi {};
    mi.cbSize = sizeof(mi);
    if (!::GetMonitorInfoW(hMon, &mi))
        return TRUE;
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(::GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0)
        dpiX = 96;
    MonitorInfo info;
    info.handle = hMon;
    info.workArea = RectI {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    info.fullArea = RectI {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
    info.dpi = dpiX;
    info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    list->push_back(info);
    return TRUE;
}

struct DefViewSearch {
    HWND defView = nullptr;
    HWND host = nullptr;
};

BOOL CALLBACK enumWorkerWProc(HWND hwnd, LPARAM lParam)
{
    auto* search = reinterpret_cast<DefViewSearch*>(lParam);
    if (HWND dv = ::FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr)) {
        search->defView = dv;
        search->host = hwnd;
        return FALSE;
    }
    return TRUE;
}

} // namespace

static int desktopIconAnchorY(UINT dpi)
{
    return ::MulDiv(23, dpi, 96);
}

std::optional<RectI> desktopIconRect(DesktopPosition point, const RectI& work, UINT dpi, const std::vector<RectI>& occupied)
{
    const int w = ::MulDiv(kDesktopIconWidth, dpi, 96);
    const int h = ::MulDiv(kDesktopIconHeight, dpi, 96);
    if (w <= 0 || h <= 0 || work.width() < w || work.height() < h)
        return std::nullopt;
    // Align the icon (above its caption) with the pointer. Only search for another slot on collision.
    const int x = std::clamp(point.x, work.left + w / 2, work.right - w + w / 2) - w / 2;
    const int anchor = desktopIconAnchorY(dpi);
    const int y = std::clamp(point.y, work.top + anchor, work.bottom - h + anchor) - anchor;
    auto free = [&](const RectI& r) {
        return std::ranges::none_of(occupied, [&](const RectI& o) {
            return r.left < o.right && o.left < r.right && r.top < o.bottom && o.top < r.bottom;
        });
    };
    const RectI wanted {x, y, x + w, y + h};
    if (free(wanted))
        return wanted;

    std::optional<RectI> closest;
    double distance = 0;
    for (int top = work.top; top + h <= work.bottom; top += h) {
        for (int left = work.left; left + w <= work.right; left += w) {
            const double dx = left - x, dy = top - y;
            const double d = dx * dx + dy * dy;
            const RectI slot {left, top, left + w, top + h};
            if ((!closest || d < distance) && free(slot)) {
                closest = slot;
                distance = d;
            }
        }
    }
    return closest;
}

std::vector<DesktopPosition> desktopGroupPositions(DesktopPosition point, const RectI& work, UINT dpi,
    std::vector<RectI> occupied, std::size_t count)
{
    std::vector<DesktopPosition> result;
    while (result.size() < count) {
        const auto rect = desktopIconRect(point, work, dpi, occupied);
        if (!rect)
            break; // Keep any overflow in the source box.
        result.push_back({rect->left + rect->width() / 2, rect->top + desktopIconAnchorY(dpi)});
        occupied.push_back(*rect);
    }
    return result;
}

std::vector<MonitorInfo> enumerateMonitors()
{
    std::vector<MonitorInfo> out;
    ::EnumDisplayMonitors(nullptr, nullptr, enumMonitorsProc, reinterpret_cast<LPARAM>(&out));
    return out;
}

RectI primaryWorkAreaLogical()
{
    const auto monitors = enumerateMonitors();
    for (const MonitorInfo& m : monitors) {
        if (m.primary) {
            const double scale = static_cast<double>(m.dpi) / 96.0;
            return RectI {
                static_cast<int>(std::lround(m.workArea.left / scale)),
                static_cast<int>(std::lround(m.workArea.top / scale)),
                static_cast<int>(std::lround(m.workArea.right / scale)),
                static_cast<int>(std::lround(m.workArea.bottom / scale)),
            };
        }
    }
    RECT rc {};
    if (::SystemParametersInfoW(SPI_GETWORKAREA, 0, &rc, 0))
        return RectI {rc.left, rc.top, rc.right, rc.bottom};
    return RectI {0, 0, 1920, 1040};
}

RectI workAreaLogicalForRect(const RECT& physicalRect, UINT* dpiOut)
{
    HMONITOR hMon = ::MonitorFromRect(&physicalRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);
    if (hMon && ::GetMonitorInfoW(hMon, &mi)) {
        UINT dpiX = 96, dpiY = 96;
        if (FAILED(::GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX < 96)
            dpiX = 96;
        if (dpiOut)
            *dpiOut = dpiX;
        const double scale = static_cast<double>(dpiX) / 96.0;
        return RectI {
            static_cast<int>(std::lround(mi.rcWork.left / scale)),
            static_cast<int>(std::lround(mi.rcWork.top / scale)),
            static_cast<int>(std::lround(mi.rcWork.right / scale)),
            static_cast<int>(std::lround(mi.rcWork.bottom / scale)),
        };
    }
    if (dpiOut)
        *dpiOut = 96;
    return primaryWorkAreaLogical();
}

RectI workAreaLogicalForWindow(HWND hwnd)
{
    RECT rc {};
    if (hwnd && ::GetWindowRect(hwnd, &rc))
        return workAreaLogicalForRect(rc);
    return primaryWorkAreaLogical();
}

RectI workAreaLogicalForBox(const std::vector<MonitorInfo>& monitors, int boxX, int boxY, int boxW, int boxH, UINT* dpiOut)
{
    if (monitors.empty()) {
        if (dpiOut) *dpiOut = 96;
        return primaryWorkAreaLogical();
    }
    const double cx = static_cast<double>(boxX) + static_cast<double>(std::max(1, boxW)) * 0.5;
    const double cy = static_cast<double>(boxY) + static_cast<double>(std::max(1, boxH)) * 0.5;

    std::size_t bestIdx = 0;
    double bestDistSq = -1.0;
    RectI bestLogical {};
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        const MonitorInfo& m = monitors[i];
        const UINT dpi = m.dpi >= 96 ? m.dpi : 96;
        const double scale = static_cast<double>(dpi) / 96.0;
        const RectI logical {
            static_cast<int>(std::lround(m.workArea.left / scale)),
            static_cast<int>(std::lround(m.workArea.top / scale)),
            static_cast<int>(std::lround(m.workArea.right / scale)),
            static_cast<int>(std::lround(m.workArea.bottom / scale)),
        };
        const double dx = cx < logical.left ? (logical.left - cx) : (cx > logical.right ? (cx - logical.right) : 0.0);
        const double dy = cy < logical.top ? (logical.top - cy) : (cy > logical.bottom ? (cy - logical.bottom) : 0.0);
        const double distSq = dx * dx + dy * dy;
        if (bestDistSq < 0.0 || distSq < bestDistSq || (distSq == bestDistSq && m.primary)) {
            bestDistSq = distSq;
            bestIdx = i;
            bestLogical = logical;
        }
    }
    if (dpiOut)
        *dpiOut = monitors[bestIdx].dpi >= 96 ? monitors[bestIdx].dpi : 96;
    return bestLogical;
}

std::wstring publicDesktopFolder()
{
    PWSTR raw = nullptr;
    if (FAILED(::SHGetKnownFolderPath(FOLDERID_PublicDesktop, KF_FLAG_DEFAULT, nullptr, &raw)) || !raw)
        return {};
    std::wstring w(raw);
    ::CoTaskMemFree(raw);
    return w;
}

UINT dpiForRect(const RectI& physicalRect)
{
    const RECT rc {physicalRect.left, physicalRect.top, physicalRect.right, physicalRect.bottom};
    HMONITOR hMon = ::MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96, dpiY = 96;
    if (hMon && SUCCEEDED(::GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX >= 96)
        return dpiX;
    return 96;
}

UINT dpiForWindow(HWND hwnd)
{
    if (hwnd) {
        const UINT dpi = ::GetDpiForWindow(hwnd);
        if (dpi >= 96)
            return dpi;
    }
    return 96;
}

HWND findShellDefView()
{
    // Works on both Win11 24H2/25H2 (SHELLDLL_DefView directly under Progman)
    // and Win10 / Win11 <= 23H2 (SHELLDLL_DefView inside a top-level WorkerW).
    if (HWND progman = ::FindWindowW(L"Progman", L"Program Manager")) {
        if (HWND dv = ::FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr))
            return dv;
    }
    DefViewSearch search;
    ::EnumWindows(enumWorkerWProc, reinterpret_cast<LPARAM>(&search));
    return search.defView;
}

HWND findDesktopHost()
{
    if (HWND dv = findShellDefView()) {
        if (HWND parent = ::GetParent(dv))
            return parent;
    }
    return ::FindWindowW(L"Progman", L"Program Manager");
}

void attachToDesktopLayer(HWND hwnd)
{
    if (!hwnd || !::IsWindow(hwnd))
        return;
    // Owner (GWLP_HWNDPARENT) rather than SetParent: avoids Win11 24H2/25H2
    // Progman child clipping while ensuring Win+D keeps boxes visible above
    // the desktop canvas and below all normal application windows.
    if (HWND host = findDesktopHost(); host && ::IsWindow(host)) {
        ::SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(host));
    }
    ::SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void setPeekLayer(HWND hwnd, bool peek, bool activate)
{
    if (!hwnd || !::IsWindow(hwnd))
        return;
    if (peek) {
        ::SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, 0);
        ::SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | (activate ? 0u : SWP_NOACTIVATE) | SWP_SHOWWINDOW);
        if (activate)
            ::SetForegroundWindow(hwnd);
    } else {
        ::SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        attachToDesktopLayer(hwnd);
    }
}

bool desktopIconsVisible()
{
    HWND dv = findShellDefView();
    if (!dv)
        return true;
    HWND lv = ::FindWindowExW(dv, nullptr, L"SysListView32", nullptr);
    if (!lv)
        return true;
    return ::IsWindowVisible(lv) != FALSE;
}

bool setDesktopIconsVisible(bool visible)
{
    HWND dv = findShellDefView();
    if (!dv)
        return false;
    if (desktopIconsVisible() == visible)
        return true;
    ::SendMessageTimeoutW(dv, WM_COMMAND, kCmdToggleDesktopIcons, 0, SMTO_ABORTIFHUNG, 500, nullptr);
    for (int i = 0; i < 10; ++i) {
        if (desktopIconsVisible() == visible)
            return true;
        ::Sleep(15);
    }
    return desktopIconsVisible() == visible;
}

UINT taskbarCreatedMessage()
{
    static const UINT msg = ::RegisterWindowMessageW(L"TaskbarCreated");
    return msg;
}

namespace {

bool regWriteSz(const std::wstring& keyPath, const wchar_t* valueName, const std::wstring& data)
{
    const DWORD bytes = static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t));
    return ::RegSetKeyValueW(HKEY_CURRENT_USER, keyPath.c_str(), valueName, REG_SZ, data.c_str(), bytes) == ERROR_SUCCESS;
}

} // namespace

bool windowsExplorerMenuIsDark(bool fallbackDark)
{
    DWORD val = fallbackDark ? 0u : 1u;
    DWORD size = sizeof(val);
    const LONG rc = ::RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &size);
    if (rc != ERROR_SUCCESS)
        return fallbackDark;
    return val == 0u;
}

bool applyDesktopContextMenu(bool enabled, const std::wstring& exePath, const std::wstring& iconSpec,
    bool chinese, const std::array<std::wstring, 5>& subIcons, const wchar_t* baseKeyPath)
{
    if (!baseKeyPath || !baseKeyPath[0])
        return false;
    const std::wstring root(baseKeyPath);
    if (!enabled) {
        const LONG rc = ::RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
        return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
    }
    if (exePath.empty())
        return false;

    ::RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
    bool ok = true;
    ok &= regWriteSz(root, L"MUIVerb", chinese ? L"\u684c\u9762\u76d2\u5b50" : L"Desktop Boxes");
    if (!iconSpec.empty())
        ok &= regWriteSz(root, L"Icon", iconSpec);
    // Empty SubCommands tells Explorer to cascade verbs listed under `<root>\shell\*`.
    ok &= regWriteSz(root, L"SubCommands", L"");

    struct SubVerb {
        const wchar_t* key;
        const wchar_t* zhTitle;
        const wchar_t* enTitle;
        const wchar_t* cmdArg;
    };
    constexpr SubVerb kVerbs[5] = {
        {L"001", L"\u4e00\u952e\u6309\u7c7b\u578b\u5206\u76d2\u6574\u7406\u684c\u9762", L"Auto-Categorize Desktop", L"auto-categorize"},
        {L"002", L"\u9690\u85cf / \u663e\u793a\u5168\u90e8\u684c\u9762\u76d2\u5b50", L"Hide / Show All Boxes", L"toggle"},
        {L"003", L"\u901f\u89c8\u684c\u9762\u76d2\u5b50\uff08\u7f6e\u9876\u6d6e\u51fa\uff09", L"Peek Boxes on Top", L"peek"},
        {L"004", L"\u5207\u6362\u9690\u79c1\u906e\u853d\u6a21\u5f0f", L"Toggle Privacy Shield", L"privacy"},
        {L"005", L"\u7ba1\u7406\u684c\u9762\u76d2\u5b50\u4e0e\u89c4\u5219\u2026", L"Manage Desktop Boxes\u2026", L"manage"},
    };
    for (std::size_t i = 0; i < 5; ++i) {
        const SubVerb& v = kVerbs[i];
        const std::wstring verbKey = root + L"\\shell\\" + v.key;
        ok &= regWriteSz(verbKey, L"MUIVerb", chinese ? v.zhTitle : v.enTitle);
        if (!subIcons[i].empty())
            ok &= regWriteSz(verbKey, L"Icon", subIcons[i]);
        ok &= regWriteSz(verbKey + L"\\command", nullptr, L"\"" + exePath + L"\" --cmd " + v.cmdArg);
    }
    return ok;
}

bool sendRunningHostCommand(std::string_view cmd)
{
    if (cmd.empty() || cmd.size() > 64)
        return false;
    HWND target = ::FindWindowW(kDeskBoxHostWindowClass, nullptr);
    if (!target || !::IsWindow(target))
        return false;
    COPYDATASTRUCT cds {};
    cds.dwData = kCopyDataDeskBoxCmd;
    cds.cbData = static_cast<DWORD>(cmd.size());
    cds.lpData = const_cast<char*>(cmd.data());
    DWORD_PTR result = 0;
    return ::SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
               SMTO_ABORTIFHUNG, 1500, &result) != 0;
}

} // namespace deskbox
