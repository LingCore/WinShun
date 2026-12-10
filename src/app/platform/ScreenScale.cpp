#include "ScreenScale.h"

#include <QGuiApplication>
#include <QScreen>

#include <windows.h>
#include <shellscalingapi.h>

#include <cwchar>
#include <string_view>

namespace ws::screenscale {

namespace {

// Qt's hidden top-level window that hears WM_DISPLAYCHANGE for it
// (QWindowsScreenManager): its class is named "Qt<version>ScreenChangeObserverWindow".
constexpr std::wstring_view kObserverClass = L"ScreenChangeObserverWindow";

BOOL CALLBACK findObserver(HWND window, LPARAM found)
{
    wchar_t name[128] {};
    const int length = ::GetClassNameW(window, name, 128);
    if (length <= 0 || !std::wstring_view(name, static_cast<std::size_t>(length)).ends_with(kObserverClass))
        return TRUE;
    *reinterpret_cast<HWND*>(found) = window;
    return FALSE;
}

} // namespace

int staleScreens()
{
    // A scale or a DPI given by hand is no monitor's: nothing to compare.
    if (qEnvironmentVariableIsSet("QT_SCALE_FACTOR") || qEnvironmentVariableIsSet("QT_SCREEN_SCALE_FACTORS")
        || qEnvironmentVariableIsSet("QT_FONT_DPI"))
        return 0;
    int stale = 0;
    for (const QScreen* screen : QGuiApplication::screens()) {
        const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (!native || !native->handle())
            continue;
        UINT dpiX = 0;
        UINT dpiY = 0;
        if (FAILED(::GetDpiForMonitor(native->handle(), MDT_EFFECTIVE_DPI, &dpiX, &dpiY)))
            continue;
        // What Qt read from the monitor: the DPI it gives its text, times the
        // scale it draws at (96 x 1.25 for a monitor at 120).
        const int qtDpi = qRound(screen->logicalDotsPerInchX() * screen->devicePixelRatio());
        if (differs(qtDpi, dpiX))
            ++stale;
    }
    return stale;
}

bool reread()
{
    HWND observer = nullptr;
    ::EnumThreadWindows(::GetCurrentThreadId(), &findObserver, reinterpret_cast<LPARAM>(&observer));
    if (!observer)
        return false;
    // As Windows sends it: the colour depth, and the primary screen's size.
    const HDC screen = ::GetDC(nullptr);
    const int depth = screen ? ::GetDeviceCaps(screen, BITSPIXEL) : 32;
    if (screen)
        ::ReleaseDC(nullptr, screen);
    ::SendMessageW(observer, WM_DISPLAYCHANGE, static_cast<WPARAM>(depth),
        MAKELPARAM(::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)));
    return true;
}

int reconcile()
{
    const int stale = staleScreens();
    if (stale == 0)
        return 0;
    return reread() ? stale : -1;
}

} // namespace ws::screenscale
