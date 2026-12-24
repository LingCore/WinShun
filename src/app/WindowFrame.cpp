#include "WindowFrame.h"

#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <QScreen>
#include <QQuickWindow>
#include <QStyleHints>
#include <QWindow>

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace ws {

namespace {

// Logical pixels along the left and right edges that widen a window with
// side sizing: the inset of the launcher's rows, whose highlight starts
// there, so a click on a row never sizes the window instead.
constexpr qreal kSideEdge = 6;

int resizeEdge(UINT dpi)
{
    return ::GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

bool withinDragDistance(HWND hwnd, QPoint from, QPoint to)
{
    const UINT dpi = ::GetDpiForWindow(hwnd);
    return std::abs(to.x() - from.x()) < ::GetSystemMetricsForDpi(SM_CXDRAG, dpi)
        && std::abs(to.y() - from.y()) < ::GetSystemMetricsForDpi(SM_CYDRAG, dpi);
}

// Only where it is on the screen: an ancestor that clips cuts it, as it does
// the picture. The type strip, closed, is 0 high and its chips and + rest above
// it, over the search bar's lower half (#162, #173): counted whole, they made
// that half of the logo a control's, not the handle's.
bool covers(const QPointer<QQuickItem>& item, QPointF pos)
{
    if (!item || !item->isVisible())
        return false;
    QRectF area = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    for (const QQuickItem* above = item->parentItem(); above && area.contains(pos); above = above->parentItem()) {
        if (above->clip())
            area &= above->mapRectToScene(QRectF(0, 0, above->width(), above->height()));
    }
    return area.contains(pos);
}

bool anyCovers(const QList<QPointer<QQuickItem>>& items, QPointF pos)
{
    return std::any_of(items.begin(), items.end(), [pos](const QPointer<QQuickItem>& item) { return covers(item, pos); });
}

// The window menu, as a right click on the system title bar opens it.
void showWindowMenu(HWND hwnd, POINT pos)
{
    const HMENU menu = ::GetSystemMenu(hwnd, FALSE);
    if (!menu)
        return;
    const bool maximized = ::IsZoomed(hwnd);
    const bool sizable = ::GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_MAXIMIZEBOX; // not a window of one size (setFixedSize)
    const auto enable = [menu](UINT command, bool on) {
        ::EnableMenuItem(menu, command, MF_BYCOMMAND | (on ? MF_ENABLED : MF_GRAYED));
    };
    enable(SC_RESTORE, maximized);
    enable(SC_MOVE, !maximized);
    enable(SC_SIZE, sizable && !maximized);
    enable(SC_MINIMIZE, true);
    enable(SC_MAXIMIZE, sizable && !maximized);
    const UINT align = ::GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const BOOL command = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | align, pos.x, pos.y, 0, hwnd, nullptr);
    if (command)
        ::PostMessageW(hwnd, WM_SYSCOMMAND, static_cast<WPARAM>(command), 0);
}

} // namespace

struct WindowFrame::Hook {
    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
    {
        auto* self = reinterpret_cast<WindowFrame*>(data);
        switch (message) {
        case WM_GETMINMAXINFO: {
            const LRESULT result = ::DefSubclassProc(hwnd, message, wParam, lParam);
            // Fixed-size windows with no minimum (such as a small pin's canvas
            // window) must not be inflated to SM_CXMINTRACK (~136 px) by Windows.
            if (self->m_fixedSize && self->m_window
                && self->m_window->minimumWidth() <= 0 && self->m_window->minimumHeight() <= 0) {
                auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
                mmi->ptMinTrackSize.x = 1;
                mmi->ptMinTrackSize.y = 1;
            }
            return result;
        }
        case WM_NCCALCSIZE:
            if (!self->m_ownFrame && !self->m_resizable)
                break;
            // All of it is client area. Maximised, a window overhangs the
            // monitor by its frame: then its client area is the work area, and
            // Qt counts the overhang as the frame (QTBUG-113736).
            if (wParam && ::IsZoomed(hwnd)) {
                RECT& rect = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0];
                MONITORINFO info {sizeof info};
                const RECT window = rect;
                if (::GetMonitorInfoW(::MonitorFromRect(&window, MONITOR_DEFAULTTONEAREST), &info))
                    ::IntersectRect(&rect, &window, &info.rcWork);
            }
            return 0;
        case WM_NCPAINT:
        case 0x00AE: // WM_NCUAHDRAWCAPTION
        case 0x00AF: // WM_NCUAHDRAWFRAME
            if (self->m_ownFrame || self->m_resizable)
                return 0; // No GDI non-client chrome on frameless/layered windows (DWM owns outer border & shadow).
            break;
        case WM_PRINT:
            if ((self->m_ownFrame || self->m_resizable) && (lParam & PRF_NONCLIENT))
                lParam &= ~static_cast<LPARAM>(PRF_NONCLIENT);
            break;
        case WM_NCACTIVATE: {
            // DWM learns from the default handling whether the frame is
            // active, which the Mica backdrop depends on; Qt keeps the
            // message from it for a frameless window. -1: nothing to repaint.
            // The frame's dark mode too, in case Qt has set it back (see
            // win::setDarkFrame). Acrylic and non-activating windows keep the
            // visual frame state only; Qt and WM_ACTIVATE retain real focus.
            ::DefSubclassProc(hwnd, message, wParam, static_cast<LPARAM>(-1));
            win::setDarkFrame(self->m_window, QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
            const LRESULT result = ::DefWindowProcW(hwnd, message, win::backdropFrameActive(hwnd, self->m_noActivate || wParam), -1);
            return wParam ? result : TRUE; // always let another window receive activation
        }
        case WM_MOUSEACTIVATE:
        case WM_POINTERACTIVATE: // touch and pen
            if (self->m_noActivate)
                return MA_NOACTIVATE; // PA_NOACTIVATE is the same
            break;
        case WM_NCHITTEST:
            return self->hitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        // Over drag areas and the maximise button the mouse messages are
        // non-client ones: QML hears of them from here.
        case WM_NCMOUSEMOVE:
            if (self->m_handleButton != Qt::NoButton
                && !withinDragDistance(hwnd, self->m_handlePress, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}))
                self->m_handleButton = Qt::NoButton;
            if (wParam == HTCAPTION || wParam == HTMAXBUTTON)
                self->trackLeave();
            self->setPointer(wParam == HTCAPTION ? self->toWindow(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)) : QPointF(-1, -1));
            self->setMaximizeState(wParam == HTMAXBUTTON, wParam == HTMAXBUTTON && self->m_maximizePressed);
            break;
        case WM_NCMOUSELEAVE:
            self->m_trackingLeave = false;
            self->setPointer({-1, -1});
            self->setMaximizeState(false, false);
            break;
        case WM_MOUSEMOVE: // into the client area
            self->m_handleButton = Qt::NoButton;
            self->setPointer({-1, -1});
            self->setMaximizeState(false, false);
            break;
        case WM_NCLBUTTONDOWN:
            if (wParam == HTMAXBUTTON) {
                self->setMaximizeState(true, true);
                return 0; // not to the system, which would track a button of its own
            }
            if ((wParam == HTLEFT || wParam == HTRIGHT) && self->sidesOnly()) {
                emit self->sideGrabbed(wParam == HTLEFT); // followed from here (setSideSizing)
                return 0;
            }
            // The system's way there puts the window in front first (measured:
            // Windows reported it in front during the drag); straight to
            // moving it, the program behind keeps the front.
            if (wParam == HTCAPTION && self->m_noActivate)
                return ::DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, lParam);
            if (self->m_noActivate && self->m_resizable && wParam >= HTLEFT && wParam <= HTBOTTOMRIGHT)
                return ::DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_SIZE | (wParam - HTLEFT + WMSZ_LEFT), lParam);
            // A handle: dragged, it moves the window as the rest does; let go
            // before the pointer has gone the system's drag distance, a click.
            // Told apart here, before the move loop, which takes the release
            // and leaves no trace of a click (DragDetect follows the mouse
            // until one or the other, the button's release included).
            if (wParam == HTCAPTION && self->onHandle(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) {
                const POINT at {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                if (::DragDetect(hwnd, at)) {
                    // The move loop starts from where the pointer is now, past
                    // the drag distance: the window catches up with it first,
                    // or it would trail the pointer by that much all the way
                    // (measured: 288 of 300 px).
                    POINT now {};
                    RECT rect {};
                    if (::GetCursorPos(&now) && ::GetWindowRect(hwnd, &rect))
                        ::SetWindowPos(hwnd, nullptr, rect.left + now.x - at.x, rect.top + now.y - at.y, 0, 0,
                            SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
                    break; // the move loop, as for any press on the drag area
                }
                if (!(::GetAsyncKeyState(VK_ESCAPE) & 0x8000)) // Esc ends it too: no click then
                    QMetaObject::invokeMethod(self, [self] { emit self->handleClicked(Qt::LeftButton); }, Qt::QueuedConnection);
                return 0;
            }
            break;
        case WM_NCLBUTTONDBLCLK:
            if (wParam == HTMAXBUTTON) {
                self->setMaximizeState(true, true);
                return 0;
            }
            if ((wParam == HTLEFT || wParam == HTRIGHT) && self->sidesOnly()) {
                emit self->sideDoubleClicked();
                return 0;
            }
            // Its first click did what a click there does; the second is not
            // a double click on the title bar (the launcher's goes home).
            if (wParam == HTCAPTION && self->onHandle(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)))
                return 0;
            if (wParam == HTCAPTION) {
                if (self->m_captionDoubleClick) {
                    QMetaObject::invokeMethod(self, [self] { emit self->doubleClicked(); }, Qt::QueuedConnection);
                    return 0;
                }
                emit self->doubleClicked();
                if (!self->m_ownFrame || self->m_fixedSize)
                    return 0; // nothing to maximise
            }
            break;
        case WM_NCLBUTTONUP:
            if (wParam == HTMAXBUTTON && self->m_maximizePressed) {
                self->setMaximizeState(false, false); // the window changes under the pointer
                ::ShowWindow(hwnd, ::IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            self->setMaximizeState(wParam == HTMAXBUTTON, false);
            break;
        case WM_NCRBUTTONDOWN:
        case WM_NCRBUTTONDBLCLK:
        case WM_NCMBUTTONDOWN:
        case WM_NCMBUTTONDBLCLK:
            self->m_handleButton = Qt::NoButton;
            if (message == WM_NCMBUTTONDOWN || message == WM_NCMBUTTONDBLCLK) {
                self->m_captionMiddlePressed = self->m_captionMiddleClick && wParam == HTCAPTION;
                if (self->m_captionMiddlePressed) {
                    self->m_captionMiddlePress = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                    return 0;
                }
            }
            if (wParam == HTCAPTION && self->onHandle(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam))) {
                self->m_handleButton = message == WM_NCRBUTTONDOWN || message == WM_NCRBUTTONDBLCLK
                    ? Qt::RightButton : Qt::MiddleButton;
                self->m_handlePress = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                return 0;
            }
            break;
        case WM_NCRBUTTONUP:
        case WM_NCMBUTTONUP: {
            const auto button = message == WM_NCRBUTTONUP ? Qt::RightButton : Qt::MiddleButton;
            const auto pressed = std::exchange(self->m_handleButton, Qt::NoButton);
            const QPoint point(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (button == Qt::MiddleButton && std::exchange(self->m_captionMiddlePressed, false)) {
                if (wParam == HTCAPTION && withinDragDistance(hwnd, self->m_captionMiddlePress, point))
                    QMetaObject::invokeMethod(self, [self] { emit self->captionMiddleClicked(); }, Qt::QueuedConnection);
                return 0;
            }
            if (pressed == button && wParam == HTCAPTION && self->onHandle(point.x(), point.y())
                && withinDragDistance(hwnd, self->m_handlePress, point)) {
                QMetaObject::invokeMethod(self, [self, button] { emit self->handleClicked(button); }, Qt::QueuedConnection);
                return 0;
            }
            // The window menu with our own frame, nothing otherwise. Not to Qt:
            // it would take the context menu message that follows for one inside
            // the window, which all of it is.
            if (wParam == HTCAPTION) {
                if (button == Qt::RightButton && self->m_ownFrame)
                    showWindowMenu(hwnd, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
                return 0;
            }
            break;
        }
        case WM_XBUTTONDOWN:
        case WM_XBUTTONDBLCLK:
        case WM_NCXBUTTONDOWN:
        case WM_NCXBUTTONDBLCLK:
            if (self->m_browserNavigation) {
                const WORD button = GET_XBUTTON_WPARAM(wParam);
                if (button == XBUTTON1 || button == XBUTTON2) {
                    self->m_xButtonDown = button;
                    return TRUE;
                }
            }
            break;
        case WM_XBUTTONUP:
        case WM_NCXBUTTONUP:
            if (self->m_browserNavigation) {
                const WORD button = GET_XBUTTON_WPARAM(wParam);
                const int pressed = std::exchange(self->m_xButtonDown, 0);
                if (button == XBUTTON1 || button == XBUTTON2) {
                    if (pressed == button) {
                        const bool back = (button == XBUTTON1);
                        QMetaObject::invokeMethod(self, [self, back] {
                            if (back)
                                emit self->navigateBack();
                            else
                                emit self->navigateForward();
                        }, Qt::QueuedConnection);
                    }
                    return TRUE;
                }
            }
            break;
        case WM_APPCOMMAND:
            if (self->m_browserNavigation) {
                const UINT cmd = GET_APPCOMMAND_LPARAM(lParam);
                if (cmd == APPCOMMAND_BROWSER_BACKWARD || cmd == APPCOMMAND_BROWSER_FORWARD) {
                    const bool back = (cmd == APPCOMMAND_BROWSER_BACKWARD);
                    QMetaObject::invokeMethod(self, [self, back] {
                        if (back)
                            emit self->navigateBack();
                        else
                            emit self->navigateForward();
                    }, Qt::QueuedConnection);
                    return TRUE;
                }
            }
            break;
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
        case WM_CANCELMODE:
            self->m_captionMiddlePressed = false;
            self->m_handleButton = Qt::NoButton;
            self->m_xButtonDown = 0;
            break;
        case WM_NCDESTROY:
            ::RemoveWindowSubclass(hwnd, &Hook::proc, 0);
            self->m_hwnd = 0;
            break;
        default:
            break;
        }
        return ::DefSubclassProc(hwnd, message, wParam, lParam);
    }
};

WindowFrame::WindowFrame(bool ownFrame, QObject* parent)
    : QObject(parent)
    , m_ownFrame(ownFrame)
{
}

WindowFrame::~WindowFrame()
{
    if (m_hwnd)
        ::RemoveWindowSubclass(reinterpret_cast<HWND>(m_hwnd), &Hook::proc, 0);
}

void WindowFrame::setWindow(QWindow* window)
{
    m_window = window;
    // Hooked first: a window not made yet gets its native handle here, its
    // first, before the filter would take that for one made anew.
    attach();
    window->installEventFilter(this);
    // The frame's dark mode as it is shown too, not only as it activates
    // (WM_NCACTIVATE above): the clipboard and the preview open without the focus.
    win::keepDarkFrameOnShow(window);
    connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
        if (!visible) { // no leave message comes then
            m_captionMiddlePressed = false;
            m_handleButton = Qt::NoButton;
            m_xButtonDown = 0;
            m_trackingLeave = false;
            setPointer({-1, -1});
            setMaximizeState(false, false);
        }
    });
    if (auto* quick = qobject_cast<QQuickWindow*>(window)) { // afterNextFrame; both on the render thread
        connect(quick, &QQuickWindow::afterSynchronizing, this, [this] {
            if (m_frameArmed.exchange(false))
                m_frameSynced.store(true);
        }, Qt::DirectConnection);
        connect(quick, &QQuickWindow::frameSwapped, this, [this] {
            if (!m_frameSynced.exchange(false))
                return;
            // Handed over, not yet shown: a resize now would drop it, and the
            // screen keep the frame before (measured, 240 Hz). Shown once DWM
            // has composed again.
            ::DwmFlush();
            QMetaObject::invokeMethod(this, &WindowFrame::frameShown, Qt::QueuedConnection);
        }, Qt::DirectConnection);
    }
}

void WindowFrame::attach()
{
    m_hwnd = m_window->winId();
    const HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    ::SetWindowSubclass(hwnd, &Hook::proc, 0, reinterpret_cast<DWORD_PTR>(this));
    if (m_noActivate)
        ::SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
    const LONG_PTR was = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR style = was;
    // For Windows a normal window (snapping, the animations, the window menu);
    // the frame itself is client area from now on (WM_NCCALCSIZE).
    if (m_ownFrame)
        style = (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW;
    if (m_resizable) // see setResizable
        style |= WS_THICKFRAME;
    if (m_fixedSize) // see setFixedSize
        style &= ~WS_MAXIMIZEBOX;
    if (style == was)
        return;
    ::SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

bool WindowFrame::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_window && m_browserNavigation) {
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
            const auto button = static_cast<QMouseEvent*>(event)->button();
            if (button == Qt::BackButton || button == Qt::ForwardButton)
                return true;
        }
        if (event->type() == QEvent::MouseButtonRelease) {
            const auto button = static_cast<QMouseEvent*>(event)->button();
            if (button == Qt::BackButton) {
                emit navigateBack();
                return true;
            }
            if (button == Qt::ForwardButton) {
                emit navigateForward();
                return true;
            }
        }
    }
    if (watched == m_window && event->type() == QEvent::PlatformSurface
        && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated
        && m_window->winId() != m_hwnd) {
        qWarning("Window frame: the window has a new native handle (%ls), hooked again",
            qUtf16Printable(m_window->objectName().isEmpty() ? m_window->title() : m_window->objectName()));
        m_handleButton = Qt::NoButton;
        m_xButtonDown = 0;
        m_trackingLeave = false;
        setPointer({-1, -1});
        setMaximizeState(false, false);
        attach();
    }
    return QObject::eventFilter(watched, event);
}

void WindowFrame::setBrowserNavigation(bool on)
{
    if (on == m_browserNavigation)
        return;
    m_browserNavigation = on;
    m_xButtonDown = 0;
    emit browserNavigationChanged();
}

void WindowFrame::afterNextFrame()
{
    // This thread waits while the scene is synchronised, so the first
    // synchronisation after this takes the scene as it is now.
    m_frameArmed.store(true);
    if (auto* quick = qobject_cast<QQuickWindow*>(m_window.data()))
        quick->update();
}

void WindowFrame::setNoActivate(bool on)
{
    if (on == m_noActivate || !m_hwnd)
        return;
    m_noActivate = on;
    const HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    const LONG_PTR exStyle = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    ::SetWindowLongPtrW(hwnd, GWL_EXSTYLE, on ? exStyle | WS_EX_NOACTIVATE : exStyle & ~WS_EX_NOACTIVATE);
    // The frame drawn as active (see WM_NCACTIVATE above), or as it is again.
    ::DefWindowProcW(hwnd, WM_NCACTIVATE, win::backdropFrameActive(hwnd, on || ::GetForegroundWindow() == hwnd), -1);
}

void WindowFrame::addDragArea(QQuickItem* item)
{
    if (item)
        m_dragAreas.append(item);
}

void WindowFrame::addControl(QQuickItem* item)
{
    if (item)
        m_controls.append(item);
}

void WindowFrame::addPopup(QQuickItem* item)
{
    // Added each time it opens, and a plugin card's menu goes with its card:
    // the ones gone leave the list here.
    m_popups.removeIf([](const QPointer<QQuickItem>& popup) { return popup.isNull(); });
    if (item && !m_popups.contains(item))
        m_popups.append(item);
}

void WindowFrame::addHandle(QQuickItem* item)
{
    if (item)
        m_handles.append(item);
}

bool WindowFrame::onHandle(int screenX, int screenY) const
{
    return anyCovers(m_handles, toWindow(screenX, screenY));
}

QPointF WindowFrame::toWindow(int screenX, int screenY) const
{
    POINT point {screenX, screenY};
    ::ScreenToClient(reinterpret_cast<HWND>(m_hwnd), &point);
    const qreal dpr = m_window ? m_window->devicePixelRatio() : 1.0;
    return {point.x / dpr, point.y / dpr};
}

int WindowFrame::hitTest(int screenX, int screenY) const
{
    const HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    const QPointF pos = toWindow(screenX, screenY);
    if (anyCovers(m_popups, pos))
        return HTCLIENT; // an open menu over a drag area or the title bar: the press is the menu's
    const bool onMaximize = m_ownFrame && covers(m_maximizeButton, pos);
    const bool onControl = onMaximize || anyCovers(m_controls, pos);
    // The grip, and the Logo (a handle): all of what shows of them is theirs.
    // In the dense size the Logo's box reaches into the panel's top resize
    // edge, where its upper rows resized the window while lit as the Logo's.
    if (!onControl && (anyCovers(m_dragHandles, pos) || anyCovers(m_handles, pos)))
        return HTCAPTION;
    if ((m_ownFrame || m_resizable) && !m_fixedSize && !::IsZoomed(hwnd)) {
        // Resize edges as thick as the system frame, inside the window.
        POINT point {screenX, screenY};
        ::ScreenToClient(hwnd, &point);
        RECT client {};
        ::GetClientRect(hwnd, &client);
        const UINT dpi = ::GetDpiForWindow(hwnd);
        const int edge = resizeEdge(dpi);
        const bool top = point.y < edge;
        // Caption buttons reach the window's edge, as on the system's title
        // bar: beside them only the corner above resizes.
        const bool sides = top || !onControl;
        const bool left = sides && point.x < edge;
        const bool right = sides && point.x >= client.right - edge;
        if (top)
            return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (point.y >= client.bottom - edge)
            return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left)
            return HTLEFT;
        if (right)
            return HTRIGHT;
    }
    if (sidesOnly() && !onControl && !::IsZoomed(hwnd)) {
        POINT point {screenX, screenY};
        ::ScreenToClient(hwnd, &point);
        RECT client {};
        ::GetClientRect(hwnd, &client);
        const qreal dpr = m_window ? m_window->devicePixelRatio() : 1.0;
        const LONG edge = std::max(2L, std::lround(kSideEdge * dpr));
        if (point.x < edge)
            return HTLEFT;
        if (point.x >= client.right - edge)
            return HTRIGHT;
    }
    if (onMaximize)
        return HTMAXBUTTON;
    if (onControl)
        return HTCLIENT;
    if (anyCovers(m_dragAreas, pos))
        return HTCAPTION;
    return HTCLIENT;
}

QRect WindowFrame::availableArea(QQuickItem* item) const
{
    QScreen* screen = item && item->window() ? item->window()->screen() : QGuiApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect();
}

qreal WindowFrame::resizeMargin(qreal devicePixelRatio) const
{
    const qreal dpr = std::max(qreal(1), devicePixelRatio);
    const UINT dpi = m_hwnd ? ::GetDpiForWindow(reinterpret_cast<HWND>(m_hwnd)) : ::GetDpiForSystem();
    return std::max(kSideEdge, resizeEdge(dpi) / dpr);
}

void WindowFrame::setFixedSize(bool on)
{
    if (on == m_fixedSize)
        return;
    m_fixedSize = on;
    if (!m_hwnd)
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    const LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
    ::SetWindowLongPtrW(hwnd, GWL_STYLE, on ? style & ~WS_MAXIMIZEBOX : style | WS_MAXIMIZEBOX);
}

void WindowFrame::setResizable(bool on)
{
    if (on == m_resizable || !m_hwnd || m_ownFrame)
        return;
    m_resizable = on;
    // The sizing frame (what lets the system size it at the edges): with
    // WM_NCCALCSIZE answered above, none of it shows. Qt keeps the window
    // frameless in its own terms, so its geometry stays the whole window.
    const HWND hwnd = reinterpret_cast<HWND>(m_hwnd);
    const LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
    ::SetWindowLongPtrW(hwnd, GWL_STYLE, on ? style | WS_THICKFRAME : style & ~WS_THICKFRAME);
    ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

void WindowFrame::setPointer(QPointF pointer)
{
    if (m_pointer == pointer)
        return;
    m_pointer = pointer;
    emit pointerChanged();
}

void WindowFrame::setMaximizeState(bool hovered, bool pressed)
{
    if (hovered == m_maximizeHovered && pressed == m_maximizePressed)
        return;
    m_maximizeHovered = hovered;
    m_maximizePressed = pressed;
    emit maximizeButtonChanged();
}

// Asks for WM_NCMOUSELEAVE once the pointer is over the non-client parts.
void WindowFrame::trackLeave()
{
    if (m_trackingLeave)
        return;
    TRACKMOUSEEVENT track {sizeof track, TME_LEAVE | TME_NONCLIENT, reinterpret_cast<HWND>(m_hwnd), 0};
    m_trackingLeave = ::TrackMouseEvent(&track) != FALSE;
}

} // namespace ws

#include "moc_WindowFrame.cpp"
