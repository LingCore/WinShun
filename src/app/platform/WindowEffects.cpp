#include "WindowEffects.h"

#include "Foreground.h"
#include "OwnInput.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QEvent>
#include <QGuiApplication>
#include <QIcon>
#include <QPlatformSurfaceEvent>
#include <QResizeEvent>
#include <QScopeGuard>
#include <QScreen>
#include <QOperatingSystemVersion>
#include <QStyleHints>
#include <QVariantAnimation>
#include <QWindow>

#include <dwmapi.h>
#include <commctrl.h>
#include <windows.h>
#include <msctf.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <atomic>
#include <cwchar>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::win {

namespace {

// Values from the Windows 11 SDK; spelled out so older SDKs still build.
constexpr DWORD kUseImmersiveDarkMode = 20; // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kBorderColor = 34; // DWMWA_BORDER_COLOR
constexpr DWORD kSystemBackdropType = 38; // DWMWA_SYSTEMBACKDROP_TYPE
constexpr int kCornerRound = 2; // DWMWCP_ROUND
constexpr int kCornerSquare = 1; // DWMWCP_DONOTROUND
constexpr int kCornerSmall = 3; // DWMWCP_ROUNDSMALL
constexpr wchar_t kCornerStyle[] = L"WinShun.CornerStyle";
constexpr wchar_t kShadow[] = L"WinShun.Shadow"; // WindowShadow + 1; none for Standard
bool g_compositedPreview = false;
std::atomic<bool> g_round {true};
std::mutex g_cornerMutex; // preview HWNDs are created on another thread
constexpr COLORREF kColorDefault = 0xFFFFFFFF; // DWMWA_COLOR_DEFAULT
constexpr int kBackdropMica = 2; // DWMSBT_MAINWINDOW
constexpr int kBackdropAcrylic = 3; // DWMSBT_TRANSIENTWINDOW
constexpr int kBackdropNone = 1; // DWMSBT_NONE
constexpr wchar_t kBackdropWindow[] = L"WinShun.Backdrop";
std::atomic<BackdropMaterial> g_backdropMaterial {BackdropMaterial::Mica};

void applyBackdrop(HWND window)
{
    const BackdropMaterial material = g_backdropMaterial.load();
    const int value = material == BackdropMaterial::None ? kBackdropNone
        : material == BackdropMaterial::Acrylic          ? kBackdropAcrylic
                                                         : kBackdropMica;
    ::DwmSetWindowAttribute(window, kSystemBackdropType, &value, sizeof value);
    ::DefWindowProcW(window, WM_NCACTIVATE,
        backdropFrameActive(window, ::GetForegroundWindow() == window
            || (::GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_NOACTIVATE)), -1);
}

WindowShadow shadowOf(HWND window)
{
    const auto value = reinterpret_cast<INT_PTR>(::GetPropW(window, kShadow));
    return value == INT_PTR(WindowShadow::Light) + 1 ? WindowShadow::Light
        : value == INT_PTR(WindowShadow::None) + 1   ? WindowShadow::None
                                                     : WindowShadow::Standard;
}

constexpr UINT kNcUahDrawCaption = 0x00AE;
constexpr UINT kNcUahDrawFrame = 0x00AF;

// Disable uxtheme's visual-style non-client hook on a frameless HWND. When a
// layered D3D11 window (WS_EX_LAYERED + SetLayeredWindowAttributes from fade
// animations) carries WS_CAPTION, DWMWA_NCRENDERING_ENABLED is FALSE, so
// uxtheme's ThemeDefWindowProc intercepts DefWindowProcW(WM_NCACTIVATE, ...,
// -1), ignores lParam == -1, and paints the legacy Windows 7 Aero Basic title
// bar and borders directly into the GDI redirection bitmap, bleeding through
// Mica/Acrylic surfaces. Clearing the HWND theme lets user32's DefWindowProcW
// honour lParam == -1 without painting any non-client chrome while preserving
// DWM corners, shadow, dark frame and Mica/Acrylic backdrop.
void disableLegacyFrameTheme(HWND hwnd)
{
    using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    static const HMODULE uxtheme = ::LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const auto setTheme = uxtheme
        ? reinterpret_cast<SetWindowThemeFn>(::GetProcAddress(uxtheme, "SetWindowTheme"))
        : nullptr;
    if (setTheme)
        setTheme(hwnd, L"", L"");
}

LRESULT CALLBACK nativeFrameProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCCALCSIZE:
        if (!::IsZoomed(window))
            return 0; // Keep the native frame entirely in the client area.
        break;
    case WM_NCPAINT:
    case kNcUahDrawCaption:
    case kNcUahDrawFrame:
        // The entire window is client area (WM_NCCALCSIZE returns 0); DWM
        // renders the outer rounded border, shadow and backdrop itself.
        return 0;
    case WM_NCACTIVATE:
        // Pass -1 so user32's DefWindowProcW updates DWM's active frame state
        // without drawing a classic border even on windows without WindowFrame.
        return ::DefSubclassProc(window, message, wParam, static_cast<LPARAM>(-1));
    case WM_PRINT:
        if (lParam & PRF_NONCLIENT)
            lParam &= ~static_cast<LPARAM>(PRF_NONCLIENT);
        break;
    case WM_STYLECHANGING:
        if (static_cast<int>(wParam) == GWL_STYLE) {
            auto* styles = reinterpret_cast<STYLESTRUCT*>(lParam);
            // The caption is what gives the full shadow (setWindowShadow).
            if (styles->styleNew & WS_CHILD)
                break;
            if (shadowOf(window) == WindowShadow::Standard)
                styles->styleNew |= WS_CAPTION;
            else
                styles->styleNew &= ~WS_CAPTION;
        }
        break;
    case WM_NCDESTROY:
        ::RemoveWindowSubclass(window, nativeFrameProc, id);
        break;
    }
    return ::DefSubclassProc(window, message, wParam, lParam);
}

// Windows 10 has no DWM corner preference, and drawn corners conflict with
// DWM's frame there: a window region turns its shadow off, and its border
// shows through the corners' transparent pixels (GitHub #165; QWindowKit and
// Telegram Desktop came to the same). Square there, with DWM's frame and
// shadow, as VS Code and Windows Terminal; the setting still rounds the
// controls inside (Theme.qml).
void applyWindowCorners(HWND window, int style)
{
    const int value = g_round.load() && nativeWindowCorners() && shadowOf(window) != WindowShadow::None ? style : kCornerSquare;
    ::DwmSetWindowAttribute(window, kCornerPreference, &value, sizeof value);
}

// Before Windows 10 20H1 (build 18985) the same attribute was 19: on 1809
// to 1909 a frame asked with 20 stayed light.
DWORD darkModeAttribute()
{
    static const DWORD attribute = QOperatingSystemVersion::current().microVersion() >= 18985 ? kUseImmersiveDarkMode : 19;
    return attribute;
}

void applyDarkFrame(HWND hwnd, bool dark)
{
    if (!hwnd)
        return;
    const BOOL value = dark;
    ::DwmSetWindowAttribute(hwnd, darkModeAttribute(), &value, sizeof value);
}

constexpr wchar_t kAppIconResource[] = L"IDI_ICON1"; // in every program: resources/version.rc.in

struct CachedAppIcon {
    int width = 0;
    int height = 0;
    HICON icon = nullptr;
};

struct AppIconCache {
    std::mutex mutex;
    std::vector<CachedAppIcon> entries;

    ~AppIconCache()
    {
        for (const auto& entry : entries) {
            if (entry.icon)
                ::DestroyIcon(entry.icon);
        }
    }

    HICON load(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return nullptr;
        std::lock_guard lock(mutex);
        for (const auto& entry : entries) {
            if (entry.width == width && entry.height == height)
                return entry.icon;
        }
        const auto icon = static_cast<HICON>(::LoadImageW(
            ::GetModuleHandleW(nullptr), kAppIconResource, IMAGE_ICON, width, height, LR_DEFAULTCOLOR));
        entries.push_back({width, height, icon});
        return icon;
    }
};

HICON loadAppIcon(int width, int height)
{
    static AppIconCache cache;
    return cache.load(width, height);
}

UINT resolveWindowDpi(HWND hwnd, UINT dpi = 0)
{
    if (dpi)
        return dpi;
    if (hwnd) {
        if (const UINT windowDpi = ::GetDpiForWindow(hwnd))
            return windowDpi;
    }
    if (const UINT systemDpi = ::GetDpiForSystem())
        return systemDpi;
    return 96;
}

void setIconSlotIfNeeded(HWND hwnd, WPARAM slot, HICON icon)
{
    if (!hwnd || !icon)
        return;
    if (reinterpret_cast<HICON>(::SendMessageW(hwnd, WM_GETICON, slot, 0)) == icon)
        return;
    ::SendMessageW(hwnd, WM_SETICON, slot, reinterpret_cast<LPARAM>(icon));
}

void applyAppIconToHwnd(const QWindow* window, HWND hwnd, UINT dpi = 0)
{
    if (!hwnd || (window && !window->icon().isNull()))
        return;
    const UINT resolved = resolveWindowDpi(hwnd, dpi);
    const HICON bigIcon = loadAppIcon(
        ::GetSystemMetricsForDpi(SM_CXICON, resolved), ::GetSystemMetricsForDpi(SM_CYICON, resolved));
    const HICON smallIcon = loadAppIcon(
        ::GetSystemMetricsForDpi(SM_CXSMICON, resolved), ::GetSystemMetricsForDpi(SM_CYSMICON, resolved));
    setIconSlotIfNeeded(hwnd, ICON_BIG, bigIcon);
    setIconSlotIfNeeded(hwnd, ICON_SMALL, smallIcon);
}

void applyTaskbarWindowToHwnd(QWindow* window, HWND hwnd, bool on)
{
    if (!window || !hwnd)
        return;
    // Qt's tool-window class carries no icon (unlike QWindowIcon): give the
    // HWND the executable's IDI_ICON1 before AddTab/show so the taskbar
    // button, thumbnail preview and Alt+Tab never show the generic fallback.
    if (on)
        applyAppIconToHwnd(window, hwnd);
    const Qt::WindowFlags flags = window->flags();
    const LONG_PTR exStyle = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR wantedEx = exStyle & ~(WS_EX_TOOLWINDOW | WS_EX_APPWINDOW);
    if (on)
        wantedEx |= WS_EX_APPWINDOW;
    else if ((flags & Qt::WindowType_Mask) == Qt::Tool)
        wantedEx |= WS_EX_TOOLWINDOW;
    // The minimize box: what the taskbar's button and Win+D go by; the
    // window menu with it, as their minimizing needs (none of it drawn: no
    // caption, see nativeFrameProc).
    LONG_PTR wanted = style & ~(WS_MINIMIZEBOX | WS_SYSMENU);
    if (on || (flags & Qt::WindowMinimizeButtonHint))
        wanted |= WS_MINIMIZEBOX;
    if (on || (flags & Qt::WindowSystemMenuHint))
        wanted |= WS_SYSMENU;
    if (wantedEx == exStyle && wanted == style)
        return;
    ::SetWindowLongPtrW(hwnd, GWL_EXSTYLE, wantedEx);
    ::SetWindowLongPtrW(hwnd, GWL_STYLE, wanted);
    ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    // The taskbar looks at the styles as a window is shown; one on the
    // screen already is added or taken away by hand.
    if (!::IsWindowVisible(hwnd))
        return;
    Microsoft::WRL::ComPtr<ITaskbarList> taskbar;
    if (FAILED(::CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar)))
        || FAILED(taskbar->HrInit())) {
        qWarning("Taskbar button: no ITaskbarList");
        return;
    }
    if (FAILED(on ? taskbar->AddTab(hwnd) : taskbar->DeleteTab(hwnd)))
        qWarning("Taskbar button: could not %s it", on ? "add" : "remove");
}

void applyFramelessToHwnd(HWND hwnd, bool backdrop, WindowShadow shadow)
{
    if (!hwnd)
        return;
    {
        std::lock_guard lock(g_cornerMutex);
        if (shadow == WindowShadow::Standard)
            ::RemovePropW(hwnd, kShadow);
        else
            ::SetPropW(hwnd, kShadow, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(shadow) + 1));
    }
    // Prevent uxtheme from painting an Aero Basic non-client frame into the
    // GDI redirection surface of layered D3D11 windows when WS_CAPTION is set.
    disableLegacyFrameTheme(hwnd);
    // Retain a fixed native frame for DWM's border and shadow, while
    // Qt/WindowFrame still own hit testing and resizing.
    if (::SetWindowSubclass(hwnd, nativeFrameProc, 0, 0)) {
        const LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
        const LONG_PTR wanted = shadow == WindowShadow::Standard ? (style | WS_CAPTION) : (style & ~WS_CAPTION);
        ::SetWindowLongPtrW(hwnd, GWL_STYLE, wanted);
        ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    }
    setWindowCorners(hwnd);
    // Windows 10 draws no border here; the preview of it on Windows 11 neither.
    constexpr COLORREF noBorder = 0xFFFFFFFE; // DWMWA_COLOR_NONE
    ::DwmSetWindowAttribute(hwnd, kBorderColor, g_compositedPreview ? &noBorder : &kColorDefault, sizeof kColorDefault);
    // Extend a single pixel for DWM's shadow when the native frame/corner
    // style supports it, without exposing the system's caption buttons.
    const MARGINS margins {0, 0, 1, 0};
    ::DwmExtendFrameIntoClientArea(hwnd, &margins);
    // The backdrop fills the whole window, frame extended or not; extended,
    // DWM would also draw its caption buttons on it, next to ours.
    if (backdrop && backdropSupported()) {
        ::SetPropW(hwnd, kBackdropWindow, reinterpret_cast<HANDLE>(INT_PTR(1)));
        applyBackdrop(hwnd);
    } else {
        ::RemovePropW(hwnd, kBackdropWindow);
        ::DwmSetWindowAttribute(hwnd, kSystemBackdropType, &kBackdropNone, sizeof kBackdropNone);
    }
}

constexpr QLatin1StringView kStyleKeeperName("__ws_framelessStyleKeeper");

// Qt can destroy and recreate a QWindow's native HWND (for example when a
// reusable window is closed without intercepting QEvent::Close and opened
// again, or after flag/display/graphics changes). Subclasses, window
// properties, DWM attributes, taskbar styles and WM_SETICON handles die with
// the old HWND, so re-apply them whenever Qt creates a new platform surface,
// and refresh the DPI-matched app icon when the window's scale changes.
class FramelessStyleKeeper final : public QObject {
public:
    explicit FramelessStyleKeeper(QWindow* window)
        : QObject(window)
        , m_window(window)
    {
        setObjectName(kStyleKeeperName);
        window->installEventFilter(this);
    }

    bool styled = false;
    bool backdrop = false;
    WindowShadow shadow = WindowShadow::Standard;
    std::optional<bool> darkFrame;
    bool appIcon = false;
    std::optional<bool> taskbarWindow;
    WId hwnd = 0;
    bool applying = false;

    void applyTo(HWND native)
    {
        if (!native)
            return;
        const bool wasApplying = std::exchange(applying, true);
        const auto done = qScopeGuard([this, wasApplying] { applying = wasApplying; });
        hwnd = reinterpret_cast<WId>(native);
        if (styled)
            applyFramelessToHwnd(native, backdrop, shadow);
        if (darkFrame.has_value())
            applyDarkFrame(native, *darkFrame);
        if (appIcon)
            applyAppIconToHwnd(m_window, native);
        if (taskbarWindow.has_value())
            applyTaskbarWindowToHwnd(m_window, native, *taskbarWindow);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != m_window)
            return QObject::eventFilter(watched, event);
        if (event->type() == QEvent::DevicePixelRatioChange) {
            if (appIcon && !applying && m_window->handle()) {
                if (const HWND native = reinterpret_cast<HWND>(m_window->winId()))
                    applyAppIconToHwnd(m_window, native);
            }
            return QObject::eventFilter(watched, event);
        }
        if (event->type() == QEvent::Resize) {
            // Sent by its geometry to a screen of another scale, a window is
            // sized by Windows before it hears of that scale, and Qt (6.12)
            // works the size it tells out in the scale of the screen left:
            // two thirds of the window from 150% to 100%, for good, as nothing
            // follows until the size changes again. The content was laid out
            // in that, our edge drawn across the window (#631). The window's
            // own size is read from Windows in the scale it has now: that one
            // is told instead.
            const auto* told = static_cast<QResizeEvent*>(event);
            const QSize real = m_window->size();
            if (m_window->handle() && told->size() != real) {
                QResizeEvent right(real, told->oldSize());
                QCoreApplication::sendEvent(m_window, &right);
                return true;
            }
            return QObject::eventFilter(watched, event);
        }
        if (event->type() != QEvent::PlatformSurface)
            return QObject::eventFilter(watched, event);
        const auto kind = static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType();
        if (kind == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
            hwnd = 0;
        } else if (kind == QPlatformSurfaceEvent::SurfaceCreated && !applying && m_window->handle()) {
            const WId id = m_window->winId();
            if (id && id != hwnd)
                applyTo(reinterpret_cast<HWND>(id));
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QWindow* m_window;
};

FramelessStyleKeeper* styleKeeperFor(QWindow* window, bool create)
{
    if (!window)
        return nullptr;
    if (QObject* existing = window->findChild<QObject*>(kStyleKeeperName, Qt::FindDirectChildrenOnly))
        return static_cast<FramelessStyleKeeper*>(existing);
    return create ? new FramelessStyleKeeper(window) : nullptr;
}

HWND handleOf(QWindow* window)
{
    return window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
}

template <typename Apply>
void applyKeeping(QWindow* window, FramelessStyleKeeper* keeper, Apply&& applyExisting)
{
    const bool fresh = !window->handle();
    const HWND hwnd = handleOf(window);
    if (!hwnd)
        return;
    const auto id = reinterpret_cast<WId>(hwnd);
    if (fresh && keeper->hwnd != id) {
        keeper->applyTo(hwnd);
    } else if (!fresh) {
        keeper->hwnd = id;
        applyExisting(hwnd);
    }
}

using foreground::programOf;

// "Notepad (notepad.exe)", for the log.
QString describe(HWND hwnd)
{
    if (!hwnd)
        return u"no window"_s;
    wchar_t className[256] {};
    ::GetClassNameW(hwnd, className, static_cast<int>(std::size(className)));
    return QString::fromWCharArray(className) + u" ("_s + programOf(hwnd) + u')';
}

bool activate(HWND hwnd)
{
    ::SetForegroundWindow(hwnd);
    ::BringWindowToTop(hwnd);
    ::SetFocus(hwnd);
    return ::GetForegroundWindow() == hwnd;
}

// A shortcut's keys are let go of within this; held longer, they are held
// for something else, and no Esc goes into them.
constexpr int kKeysUpWaitMs = 1500;
// Task View gives up the foreground 390 ms after Esc with a few windows open,
// 830 to 1055 ms with many (measured 2026-12-03 and 12-06, the same PC): real
// time (waitWhile). The 1000 counted in steps before ran 1560, which is what
// made it enough; 1000 of real time left Task View in front, refused.
constexpr int kShellViewCloseMs = 2000;

// What bringToFront closed on its way, the last time (lastFrontWork). The
// GUI thread's alone.
FrontWork g_frontWork;

// Sleeps in steps of 10 ms while `still()` holds, `capMs` of real time at
// most: how long. Counted as 10 ms a step (as it was), a wait ran half as
// long again where the system's timer ticks every 15.6 ms: 300 took 470,
// and Task View's 1000 took 1560.
template <class Still>
int waitWhile(int capMs, Still&& still)
{
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < capMs && still())
        ::Sleep(10);
    return static_cast<int>(waited.elapsed());
}

// The window's band of the Z order (user32's GetWindowBand, Windows 8 on,
// not documented); 0: not known.
DWORD bandOf(HWND window)
{
    using GetWindowBand = BOOL(WINAPI*)(HWND, DWORD*);
    static const auto get = reinterpret_cast<GetWindowBand>(
        reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "GetWindowBand")));
    DWORD band = 0;
    return get && get(window, &band) ? band : 0;
}

bool modifiersHeld()
{
    for (const int key : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
        if (::GetAsyncKeyState(key) & 0x8000)
            return true;
    }
    return false;
}

void sendEscape()
{
    INPUT esc[2] {};
    esc[0].type = esc[1].type = INPUT_KEYBOARD;
    esc[0].ki.wVk = esc[1].ki.wVk = VK_ESCAPE;
    esc[1].ki.dwFlags = KEYEVENTF_KEYUP;
    esc[0].ki.dwExtraInfo = esc[1].ki.dwExtraInfo = kOwnInput; // TypeToSearch lets it through to the Start menu
    ::SendInput(2, esc, sizeof esc[0]);
}

// Windows' Start menu, search, notification center and quick settings keep
// the foreground while they are open: no SetForegroundWindow gets past them,
// not with the input shared, after an input sent, or after Alt (measured
// 2026-10-09). Esc closes them as it would for the user, and the window that
// was in front before gets the foreground back. Returns the window in front then.
HWND closeShellFlyout(HWND foreground)
{
    if (!isShellFlyout(foreground))
        return foreground;
    // More than once (foreground::flyoutStep): Start with words in its search
    // box only clears them at the first. The search may hand the foreground
    // to the Start menu itself: a flyout in front after one is closed too.
    using foreground::FlyoutStep;
    HWND front = foreground;
    int presses = 0;
    QElapsedTimer all;
    all.start();
    while (isShellFlyout(front) && presses < foreground::kFlyoutEscPresses) {
        sendEscape();
        ++presses;
        QElapsedTimer waited; // real time, not steps counted: see waitWhile
        waited.start();
        while (foreground::flyoutStep(::GetForegroundWindow() == front, waited.elapsed(), presses) == FlyoutStep::Wait)
            ::Sleep(10);
        front = ::GetForegroundWindow();
    }
    g_frontWork.flyoutEscs = presses;
    g_frontWork.flyoutMs = static_cast<int>(all.elapsed());
    if (isShellFlyout(front))
        qWarning().noquote() << describe(front) << "still in front after" << presses << "Esc," << all.elapsed() << "ms";
    return front;
}

} // namespace

bool isShellFlyout(HWND window)
{
    return window && foreground::isShellFlyout(programOf(window));
}

bool isShellView(HWND window)
{
    if (!window || !::IsWindowVisible(window)) // Explorer's ForegroundStaging windows: band 16, never shown
        return false;
    const DWORD band = bandOf(window);
    if (band == 0 || band == foreground::kDesktopBand)
        return false; // nearly every window: its program is not asked for
    DWORD cloaked = 0;
    wchar_t name[32] {};
    ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
    return foreground::isShellView({.explorer = programOf(window).compare(u"explorer.exe", Qt::CaseInsensitive) == 0,
        .visible = true,
        .cloaked = SUCCEEDED(::DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0,
        .taskbar = std::wcscmp(name, L"Shell_TrayWnd") == 0 || std::wcscmp(name, L"Shell_SecondaryTrayWnd") == 0,
        .band = band});
}

HWND closeShellView(HWND foreground)
{
    if (!isShellView(foreground))
        return foreground;
    const QString view = u"%1, band %2"_s.arg(describe(foreground)).arg(bandOf(foreground));
    int waited = waitWhile(kKeysUpWaitMs, [] { return modifiersHeld(); });
    // Closed meanwhile (a click on one of its windows), or a key held for
    // something else: as it is.
    if (::GetForegroundWindow() != foreground || modifiersHeld())
        return ::GetForegroundWindow();
    sendEscape(); // and sent by this process, the latest input: it may set the foreground then
    waited += waitWhile(kShellViewCloseMs, [foreground] { return ::GetForegroundWindow() == foreground; });
    g_frontWork.view = view;
    g_frontWork.viewMs = waited;
    // One that Esc does not close is no view of Explorer's: said, with what
    // it is, so that it can be told apart (isShellView).
    if (::GetForegroundWindow() == foreground)
        qWarning().noquote() << view << "still in front" << waited << "ms after it was to be closed with Esc";
    return ::GetForegroundWindow();
}

FrontWork lastFrontWork()
{
    return g_frontWork;
}

bool hiddenWindowInFront()
{
    const HWND front = ::GetForegroundWindow();
    DWORD pid = 0;
    return front && ::GetWindowThreadProcessId(front, &pid) && pid != ::GetCurrentProcessId() && !::IsWindowVisible(front);
}

QRect shellFlyoutBounds(HWND window)
{
    if (!isShellFlyout(window))
        return {};
    const auto visibleBounds = [](HWND candidate) -> QRect {
        RECT rect {}, region {};
        if (!::GetWindowRect(candidate, &rect))
            return {};
        // Immersive hosts can cover a monitor while their window region
        // contains just Start and its sidebar. Region coordinates are local
        // to the window; DWM frame/client bounds still describe the full host.
        const int kind = ::GetWindowRgnBox(candidate, &region);
        if (kind == NULLREGION)
            return {};
        if (kind == SIMPLEREGION || kind == COMPLEXREGION)
            return {rect.left + region.left, rect.top + region.top,
                region.right - region.left, region.bottom - region.top};
        MONITORINFO monitor {sizeof monitor};
        if (::GetMonitorInfoW(::MonitorFromWindow(candidate, MONITOR_DEFAULTTONEAREST), &monitor)
            && ::EqualRect(&rect, &monitor.rcWork))
            return {}; // an unbounded transparent companion is not its content
        return {rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top};
    };
    DWORD host = 0;
    QRect bounds = visibleBounds(window);
    RECT primary {};
    if (!::GetWindowRect(window, &primary))
        return {};
    ::GetWindowThreadProcessId(window, &host);
    // Start from the flyout's own Z-order list: desktop enumeration can omit
    // immersive Shell windows in other display bands.
    for (HWND candidate = ::GetWindow(window, GW_HWNDFIRST); candidate; candidate = ::GetWindow(candidate, GW_HWNDNEXT)) {
        DWORD pid = 0, cloaked = 0;
        ::GetWindowThreadProcessId(candidate, &pid);
        if (pid != host || !::IsWindowVisible(candidate) || ::IsIconic(candidate))
            continue;
        if (SUCCEEDED(::DwmGetWindowAttribute(candidate, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            continue;
        bounds = bounds.united(visibleBounds(candidate));
    }
    // Search can own the foreground while a Start-hosted sidebar is visible
    // next to it. Its native root may span the whole screen, so using that
    // root's full rectangle would incorrectly leave nowhere for our panel.
    // Hit-test adjacent strips, then use the companion's actual window region.
    const int gap = std::max(1, int(::GetDpiForWindow(window)) / 8);
    for (const bool right : {false, true}) {
        for (int row : {1, 2, 3}) {
            const POINT point {right ? primary.right + gap : primary.left - gap,
                primary.top + (primary.bottom - primary.top) * row / 4};
            const HWND hit = ::GetAncestor(::WindowFromPoint(point), GA_ROOT);
            if (!isShellFlyout(hit))
                continue;
            bounds = bounds.united(visibleBounds(hit));
            break;
        }
    }
    return bounds;
}

bool nativeWindowCorners()
{
    return !g_compositedPreview && QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11;
}

void useCompositedFramesForPreview() { g_compositedPreview = true; }

void styleFramelessWindow(QWindow* window, bool backdrop)
{
    if (!window)
        return;
    FramelessStyleKeeper* keeper = styleKeeperFor(window, true);
    keeper->styled = true;
    keeper->backdrop = backdrop;
    keeper->appIcon = true;
    applyKeeping(window, keeper, [window, backdrop, shadow = keeper->shadow](HWND hwnd) {
        applyFramelessToHwnd(hwnd, backdrop, shadow);
        applyAppIconToHwnd(window, hwnd);
    });
}

void setBackdropMaterial(BackdropMaterial material)
{
    if (g_backdropMaterial.exchange(material) == material || !backdropSupported())
        return;
    ::EnumWindows([](HWND window, LPARAM) -> BOOL {
        DWORD process = 0;
        ::GetWindowThreadProcessId(window, &process);
        if (process == ::GetCurrentProcessId() && ::GetPropW(window, kBackdropWindow))
            applyBackdrop(window);
        return TRUE;
    }, 0);
}

static qint64 clockTicks()
{
    LARGE_INTEGER ticks {};
    ::QueryPerformanceCounter(&ticks);
    return ticks.QuadPart;
}

static qint64 ticksPerSecond()
{
    static const qint64 frequency = [] {
        LARGE_INTEGER ticks {};
        ::QueryPerformanceFrequency(&ticks);
        return ticks.QuadPart;
    }();
    return frequency;
}

// DWM's last frame and how long one takes, in clockTicks; a frame of 0: it does not say.
static std::pair<qint64, qint64> compositionTiming()
{
    DWM_TIMING_INFO timing {};
    timing.cbSize = sizeof timing;
    if (FAILED(::DwmGetCompositionTimingInfo(nullptr, &timing)))
        return {};
    return {static_cast<qint64>(timing.qpcVBlank), static_cast<qint64>(timing.qpcRefreshPeriod)};
}

double nextFrameTime()
{
    qint64 time = clockTicks();
    if (const auto [last, frame] = compositionTiming(); frame > 0 && time >= last)
        time += frame - (time - last) % frame;
    return 1000.0 * static_cast<double>(time) / static_cast<double>(ticksPerSecond());
}

void waitForComposition()
{
    static qint64 returned = 0; // the last time
    static qint64 notBefore = 0;
    const qint64 frame = compositionTiming().second;
    if (frame <= 0)
        return;
    const qint64 from = clockTicks();
    const qint64 since = from - returned;
    // Steps slower than the screen: waiting too would cost every other one. Not on a fast screen, its frames are short.
    const bool late = since > std::max(frame * 3 / 2, ticksPerSecond() / 60) && since < ticksPerSecond() / 5; // past that, another motion
    if (!late && from >= notBefore)
        ::DwmFlush();
    returned = clockTicks();
    if (returned - from > ticksPerSecond() / 8) // a screen asleep, or a full-screen game's: not again for a while
        notBefore = returned + 10 * ticksPerSecond();
}

bool backdropFrameActive(HWND window, bool active)
{
    return active || (g_backdropMaterial.load() == BackdropMaterial::Acrylic
        && ::GetPropW(window, kBackdropWindow) && materialsEnabled());
}

void setDarkFrame(QWindow* window, bool dark)
{
    if (!window)
        return;
    FramelessStyleKeeper* keeper = styleKeeperFor(window, true);
    keeper->darkFrame = dark;
    applyKeeping(window, keeper, [dark](HWND hwnd) { applyDarkFrame(hwnd, dark); });
}

bool isDarkFrame(QWindow* window)
{
    BOOL value = FALSE;
    if (const HWND hwnd = handleOf(window))
        ::DwmGetWindowAttribute(hwnd, darkModeAttribute(), &value, sizeof value);
    return value;
}

void keepDarkFrameOnShow(QWindow* window)
{
    // visibleChanged comes before the native window is shown. Read first: set
    // only when it is wrong. Not created yet, there is nothing to keep (ours
    // are created, and set, before their first show).
    QObject::connect(window, &QWindow::visibleChanged, window, [window](bool visible) {
        const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        if (visible && window->handle() && isDarkFrame(window) != dark)
            setDarkFrame(window, dark);
    });
}

bool roundedCorners()
{
    return g_round.load();
}

void setWindowCorners(HWND window, bool smallCorners)
{
    if (!window)
        return;
    std::lock_guard lock(g_cornerMutex);
    const int style = smallCorners ? kCornerSmall : kCornerRound;
    ::SetPropW(window, kCornerStyle, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(style)));
    applyWindowCorners(window, style);
}

void setWindowShadow(QWindow* window, WindowShadow shadow)
{
    if (!window)
        return;
    if (FramelessStyleKeeper* keeper = styleKeeperFor(window, true))
        keeper->shadow = shadow;
    const HWND hwnd = handleOf(window);
    if (!hwnd)
        return;
    {
        std::lock_guard lock(g_cornerMutex);
        if (shadow == WindowShadow::Standard)
            ::RemovePropW(hwnd, kShadow);
        else
            ::SetPropW(hwnd, kShadow, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(shadow) + 1));
        const auto corners = reinterpret_cast<INT_PTR>(::GetPropW(hwnd, kCornerStyle));
        applyWindowCorners(hwnd, corners ? static_cast<int>(corners) : kCornerRound);
    }
    // nativeFrameProc adds the caption or takes it away, as the property says.
    const LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
    const bool caption = (style & WS_CAPTION) == WS_CAPTION;
    if (caption == (shadow == WindowShadow::Standard))
        return;
    ::SetWindowLongPtrW(hwnd, GWL_STYLE, caption ? style & ~WS_CAPTION : style | WS_CAPTION);
    ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

bool nativeBorder(WindowShadow shadow)
{
    return nativeWindowCorners()
        && (shadow == WindowShadow::Standard || (shadow == WindowShadow::Light && g_round.load()));
}

bool setRoundedCorners(bool on)
{
    std::lock_guard lock(g_cornerMutex);
    if (g_round.exchange(on) == on)
        return false;
    // Includes hidden menus and the preview worker's non-Qt popup. Window
    // properties die with the HWND, so destroyed windows cannot stay registered.
    ::EnumWindows(
        [](HWND window, LPARAM) -> BOOL {
            DWORD process = 0;
            ::GetWindowThreadProcessId(window, &process);
            if (process == ::GetCurrentProcessId()) {
                const auto style = reinterpret_cast<INT_PTR>(::GetPropW(window, kCornerStyle));
                if (style == kCornerRound || style == kCornerSmall) {
                    applyWindowCorners(window, static_cast<int>(style));
                }
            }
            return TRUE;
        },
        0);
    return true;
}

bool backdropSupported()
{
    static const bool supported = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11_22H2;
    return nativeWindowCorners() && supported;
}

bool materialsEnabled()
{
    HIGHCONTRASTW contrast {sizeof contrast};
    if (::SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof contrast, &contrast, 0)
        && (contrast.dwFlags & HCF_HIGHCONTRASTON))
        return false;
    DWORD transparency = 1;
    DWORD size = sizeof transparency;
    ::RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &transparency, &size);
    return transparency != 0;
}

bool energySaverOn()
{
    SYSTEM_POWER_STATUS power {};
    return ::GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1;
}

void setCloaked(QWindow* window, bool cloaked)
{
    if (const HWND hwnd = handleOf(window)) {
        const BOOL value = cloaked;
        ::DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &value, sizeof value);
    }
}

void setTaskbarWindow(QWindow* window, bool on)
{
    if (!window)
        return;
    FramelessStyleKeeper* keeper = styleKeeperFor(window, true);
    keeper->taskbarWindow = on;
    if (on)
        keeper->appIcon = true;
    applyKeeping(window, keeper, [window, on](HWND hwnd) { applyTaskbarWindowToHwnd(window, hwnd, on); });
}

namespace {
constexpr UINT kStackOnly = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
}

bool isOnTop(QWindow* window)
{
    const HWND hwnd = handleOf(window);
    return hwnd && (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
}

void setOnTop(QWindow* window, bool on)
{
    if (const HWND hwnd = handleOf(window))
        ::SetWindowPos(hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, kStackOnly);
}

void stackBy(QWindow* window, QWindow* by, bool over)
{
    const HWND hwnd = handleOf(window);
    if (!hwnd)
        return;
    const HWND anchor = by && by->isVisible() ? handleOf(by) : nullptr;
    const bool onTop = !anchor || isOnTop(by);
    // Its band first: a window placed after one of the other band may or may
    // not change band with it, by where that one stands in its own.
    if (onTop != isOnTop(window))
        ::SetWindowPos(hwnd, onTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, kStackOnly);
    if (!anchor)
        return;
    if (!over) {
        ::SetWindowPos(hwnd, anchor, 0, 0, 0, 0, kStackOnly);
        return;
    }
    // Just over it: after the window above it. None there, or one of the
    // band over this one (`by` is the first of its own): the first of the band.
    const HWND above = ::GetWindow(anchor, GW_HWNDPREV);
    if (above == hwnd)
        return;
    const bool aboveOnTop = above && (::GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST);
    ::SetWindowPos(hwnd, above && aboveOnTop == onTop ? above : onTop ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0, kStackOnly);
}

void setAppIcon(QWindow* window)
{
    if (!window)
        return;
    FramelessStyleKeeper* keeper = styleKeeperFor(window, true);
    keeper->appIcon = true;
    applyKeeping(window, keeper, [window](HWND hwnd) { applyAppIconToHwnd(window, hwnd); });
}

void expectActivation(QWindow* window)
{
    if (const HWND hwnd = handleOf(window); hwnd && ::GetPropW(hwnd, kBackdropWindow))
        ::DefWindowProcW(hwnd, WM_NCACTIVATE, TRUE, -1);
}

void moveToMonitorOf(QWindow* window, const QPoint& logicalPoint)
{
    const HWND hwnd = handleOf(window);
    QScreen* screen = QGuiApplication::screenAt(logicalPoint);
    if (!hwnd || !screen)
        return;
    // The screen's own corner in device pixels: its logical corner is the same point (Qt scales a screen about it).
    const QPoint corner = screen->geometry().topLeft();
    const POINT inside {corner.x() + 8, corner.y() + 8};
    const HMONITOR target = ::MonitorFromPoint(inside, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info {sizeof info};
    if (target == ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) || !::GetMonitorInfoW(target, &info))
        return;
    ::SetWindowPos(hwnd, nullptr, info.rcWork.left, info.rcWork.top, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

void showInItsState(QWindow* window)
{
    if (!window)
        return;
    if (window->windowStates() & Qt::WindowMinimized)
        window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
    window->setVisible(true);
}

void disableTransitions(QWindow* window)
{
    if (const HWND hwnd = handleOf(window)) {
        const BOOL value = TRUE;
        ::DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &value, sizeof value);
    }
}

namespace {

// fadeOutCopy's picture: layered, transparent to the mouse, never active,
// over every window; its opacity stepped down by an animation it owns.
class FadingCopy : public QVariantAnimation {
public:
    FadingCopy(HWND window, std::function<void()> done)
        : QVariantAnimation(qApp)
        , m_window(window)
        , m_done(std::move(done))
    {
        setStartValue(255);
        setEndValue(0);
        connect(this, &QVariantAnimation::valueChanged, this, [this](const QVariant& alpha) {
            if (!m_window)
                return;
            BLENDFUNCTION blend {AC_SRC_OVER, 0, static_cast<BYTE>(alpha.toInt()), 0};
            ::UpdateLayeredWindow(m_window, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
        });
        connect(this, &QVariantAnimation::finished, this, [this] {
            if (const HWND w = std::exchange(m_window, nullptr))
                ::DestroyWindow(w);
            if (auto done = std::exchange(m_done, {}))
                done();
        });
    }
    ~FadingCopy() override
    {
        if (m_window)
            ::DestroyWindow(m_window);
    }

private:
    HWND m_window;
    std::function<void()> m_done;
};

} // namespace

bool fadeOutCopy(QWindow* window, std::chrono::milliseconds duration, std::function<void()> done)
{
    const HWND hwnd = handleOf(window);
    RECT bounds {};
    DWORD cloaked = 0;
    if (!hwnd || !::IsWindowVisible(hwnd) || ::IsIconic(hwnd) || !::GetWindowRect(hwnd, &bounds)
        || (SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked))
        return false;
    // With the shadow DWM draws outside GetWindowRect, on the screens only.
    const int reach = ::MulDiv(40, static_cast<int>(::GetDpiForWindow(hwnd)), 96);
    const RECT around {bounds.left - reach, bounds.top - reach, bounds.right + reach, bounds.bottom + reach};
    const int left = ::GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int top = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
    const RECT screens {left, top, left + ::GetSystemMetrics(SM_CXVIRTUALSCREEN), top + ::GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    RECT area {};
    if (!::IntersectRect(&area, &around, &screens))
        return false;
    static const wchar_t* const name = L"WinShun.FadingCopy";
    static const bool registered = [] {
        WNDCLASSEXW c {sizeof(WNDCLASSEXW)};
        c.lpfnWndProc = ::DefWindowProcW;
        c.hInstance = ::GetModuleHandleW(nullptr);
        c.lpszClassName = name;
        return ::RegisterClassExW(&c) != 0;
    }();
    if (!registered)
        return false;
    POINT at {area.left, area.top};
    SIZE size {area.right - area.left, area.bottom - area.top};
    const HWND copy = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        name, L"", WS_POPUP, at.x, at.y, size.cx, size.cy, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (!copy)
        return false;
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    void* bits = nullptr;
    const HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool shown = false;
    if (bitmap && bits) {
        const HGDIOBJ old = ::SelectObject(memory, bitmap);
        POINT origin {};
        BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, 0}; // whole: the pixels' alpha is the screen's, meaningless
        shown = ::BitBlt(memory, 0, 0, size.cx, size.cy, screen, at.x, at.y, SRCCOPY)
            && ::UpdateLayeredWindow(copy, screen, &at, &size, memory, &origin, 0, &blend, ULW_ALPHA);
        ::SelectObject(memory, old);
    }
    if (bitmap)
        ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    if (!shown) {
        ::DestroyWindow(copy);
        return false;
    }
    ::ShowWindow(copy, SW_SHOWNOACTIVATE);
    auto* fading = new FadingCopy(copy, std::move(done));
    fading->setDuration(static_cast<int>(duration.count()));
    fading->start(QAbstractAnimation::DeleteWhenStopped);
    return true;
}

Front bringToFront(QWindow* window, ShellFlyout flyout)
{
    const HWND hwnd = handleOf(window);
    if (!hwnd)
        return Front::Refused;
    // STARTF_USESHOWWINDOW/SW_HIDE can hide the first normal window even
    // after QWindow::show() marked it visible. A later show() then does
    // nothing. Honour this explicit request at the native boundary too.
    if (::IsIconic(hwnd))
        ::ShowWindow(hwnd, SW_RESTORE);
    else if (!::IsWindowVisible(hwnd))
        ::ShowWindow(hwnd, SW_SHOW);
    g_frontWork = {};
    if (::GetForegroundWindow() == hwnd)
        return Front::Already;
    if (flyout == ShellFlyout::Dismiss)
        closeShellFlyout(::GetForegroundWindow());
    // Task View and its kind are closed whatever is asked: nothing of ours
    // ever comes over them, kept or not. What counts as such a view must be
    // right (foreground::isShellView): one that is none gets an Esc and is
    // waited on for nothing, the launcher late by as much.
    closeShellView(::GetForegroundWindow());
    // Directly: Windows allows it to the process that got the latest input
    // (a hotkey, a click on its window or its tray icon) or that one let
    // (the UIAccess listener's AllowSetForegroundWindow, a command line's).
    // The window in front learns that it lost the focus on its own thread,
    // in its own time: busy, slow to deactivate or hanging, ours is in front
    // within 15 ms all the same (measured, GitHub #111). Never with the
    // input attached to its thread (AttachThreadInput), as before: that made
    // its deactivation ours to wait for, the 2 s of a busy program, 8.8 s of
    // a hanging one (#111), 6.9 s in #95, the GUI thread frozen meanwhile;
    // and it got the window to the front in no case this does not (#111).
    //
    // Otherwise (the latest input went elsewhere: a double Ctrl seen through
    // Raw Input, keys routed to the clipboard) the process that sent the
    // latest input may set the foreground: one that does nothing, a mouse
    // event without a move, a button or the wheel. PowerToys Run does the
    // same ("Send empty mouse event. This makes this thread the last to send
    // input, and hence allows it to pass foreground permission checks",
    // microsoft/PowerToys#4270). Not a key: a lone Shift, Alt or Ctrl
    // switches an input method or opens a menu bar, and a game sees any key.
    // It reaches Raw Input alone, as no move from no device, marked as ours
    // for Win顺's listeners; no low-level hook, no pointer move or shape
    // (measured 2026-10-27). Over an administrator's window, or the ghost of
    // a hung one, UIPI drops it and Windows refuses: only the UIAccess
    // listener's grant gets past those.
    //
    // Which of the two, asked before trying: AllowSetForegroundWindow for
    // this process succeeds only when it may set the foreground, and gives
    // it nothing it did not have. Trying is not free: a refused
    // SetForegroundWindow still makes the window the active one of its own
    // thread, in the background (WM_ACTIVATE and WM_SETFOCUS inside the
    // refused call, measured 2026-10-28), and Qt's work for that came before
    // the window got to the front: the first double Ctrl after the start,
    // without the UIAccess listener, took 10–26 ms instead of 5–10 (#111);
    // asked first, 7–8. A wrong answer costs nothing more: a wrong "no"
    // sends one empty input more (without the UIAccess listener it says no
    // every time, though Windows lets a direct try through after the first:
    // in front in 6–13 ms all the same, measured), a wrong "yes" ends up
    // sending it after all.
    bool sent = false;
    const auto sendNothing = [&sent] {
        INPUT nothing {};
        nothing.type = INPUT_MOUSE;
        nothing.mi.dwExtraInfo = kOwnInput;
        ::SendInput(1, &nothing, sizeof nothing); // a UIPI drop is not told (SendInput's documentation)
        sent = true;
    };
    if (!::AllowSetForegroundWindow(::GetCurrentProcessId()))
        sendNothing();
    if (activate(hwnd))
        return sent ? Front::Input : Front::Direct;
    if (!sent) {
        sendNothing();
        if (activate(hwnd))
            return Front::Input;
    }
    qWarning().noquote() << "Could not bring the window to the front over" << describe(::GetForegroundWindow());
    return Front::Refused;
}

void setMenuTheme(bool dark)
{
    // uxtheme exports these by ordinal only (stable since Windows 10 1903).
    using SetPreferredAppMode = int(WINAPI*)(int);
    using FlushMenuThemes = void(WINAPI*)();
    static const HMODULE uxtheme = ::LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme)
        return;
    static const auto setMode = reinterpret_cast<SetPreferredAppMode>(::GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    static const auto flush = reinterpret_cast<FlushMenuThemes>(::GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
    // Windows 10 1809's 135 is AllowDarkModeForApp(BOOL): 3 (ForceLight)
    // allowed dark menus all the same.
    static const bool appMode = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows10_1903;
    if (setMode)
        setMode(appMode ? (dark ? 2 /* ForceDark */ : 3 /* ForceLight */) : (dark ? TRUE : FALSE));
    if (flush)
        flush();
}

bool textInputThread(::ITfThreadMgr** outManager, DWORD* outClient)
{
    // Kept active for the life of the thread, and never released: COM is
    // gone by the time statics are destroyed.
    static ::ITfThreadMgr* manager = nullptr;
    static TfClientId client = TF_CLIENTID_NULL;
    if (!manager) {
        ::ITfThreadMgr* created = nullptr;
        TfClientId id = TF_CLIENTID_NULL;
        if (FAILED(::CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&created))))
            return false;
        if (FAILED(created->Activate(&id))) {
            created->Release();
            return false;
        }
        manager = created;
        client = id;
    }
    if (outManager)
        *outManager = manager;
    if (outClient)
        *outClient = client;
    return true;
}

void prepareTextInput()
{
    textInputThread(nullptr, nullptr);
}

bool isChineseLayout(HKL layout)
{
    // Its low word is the input language.
    return PRIMARYLANGID(static_cast<LANGID>(reinterpret_cast<UINT_PTR>(layout) & 0xFFFF)) == LANG_CHINESE;
}

} // namespace ws::win
