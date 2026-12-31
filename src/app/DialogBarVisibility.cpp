#include "DialogBarVisibility.h"

#include "platform/DialogOwner.h"
#include "platform/WindowEffects.h"

#include <QEvent>
#include <QVariant>

#include <dwmapi.h>

namespace ws {

void DialogBarVisibility::setWindow(QQuickWindow* window)
{
    m_window = window;
    window->installEventFilter(this);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(300);
    connect(&m_timeout, &QTimer::timeout, this, [this] { reveal(m_pending.load(), true); });
    connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
        if (!visible) {
            cancel(); // close/Alt+F4 can hide the bar without DialogBar::hideWindow
            win::setCloaked(m_window, false);
        }
    });
    connect(window, &QQuickWindow::afterSynchronizing, this, [this] {
        m_synchronized = m_pending.load();
    }, Qt::DirectConnection);
    connect(window, &QQuickWindow::frameSwapped, this, [this] {
        // Only the GUI thread reveals the opening represented by this frame.
        if (const quint64 generation = m_synchronized.exchange(0))
            QMetaObject::invokeMethod(this, [this, generation] { reveal(generation, false); }, Qt::QueuedConnection);
    }, Qt::DirectConnection);
}

bool DialogBarVisibility::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_window && event->type() == QEvent::Close) {
        // QWindow::close() destroys the HWND. Keep the bar's native identity:
        // DialogJump still recognises it as the file dialog's companion.
        event->ignore();
        hide();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void DialogBarVisibility::show(HWND dialog, bool elevated)
{
    if (!m_window)
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    // On top by the dialog (again, when the bar is up already: a dialog that
    // is topmost itself may have come up over it).
    win::followDialog(hwnd, dialog, elevated);
    if (m_pending.load() || isRevealed())
        return;
    win::setCloaked(m_window, true);
    m_shownAt = std::chrono::steady_clock::now();
    m_pending = ++m_generation;
    m_timeout.start();
    m_window->setProperty("_q_showWithoutActivating", true);
    m_window->show();
    m_window->setProperty("_q_showWithoutActivating", QVariant());
    // Qt can still consider a natively hidden window visible: show() then
    // does nothing. Recover it without taking focus from the file dialog.
    if (!::IsWindowVisible(hwnd) || ::IsIconic(hwnd))
        ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    // Showing may put it elsewhere in the Z-order: back over the dialog while
    // the bar is still cloaked, before the first frame reveals it.
    win::followDialog(hwnd, dialog, elevated);
    m_window->update(); // a fresh frame even if its query and size did not change
}

void DialogBarVisibility::hide()
{
    cancel(); // also when Qt already hid it: cancel any pending reveal
    if (m_window) {
        m_window->hide();
        win::setCloaked(m_window, false);
    }
}

void DialogBarVisibility::cancel()
{
    m_pending = 0;
    m_timeout.stop();
}

void DialogBarVisibility::reveal(quint64 generation, bool timedOut)
{
    // A frame from before a drag, foreground switch, or close belongs to
    // that opening. It must not reveal the next one or stop its timeout.
    if (!generation || generation != m_pending.load() || !m_window || !m_window->isVisible())
        return;
    m_timeout.stop();
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!::IsWindowVisible(hwnd) || ::IsIconic(hwnd))
        ::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    win::setCloaked(m_window, false);
    m_pending = 0;
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - m_shownAt).count();
    if (m_onRevealed)
        m_onRevealed(std::max<qint64>(0, elapsed), timedOut);
    QMetaObject::invokeMethod(m_window, "presentNumberHints");
    m_window->update(); // the timeout path may not have painted a frame yet
}

bool DialogBarVisibility::isRevealed() const
{
    if (!m_window || !m_window->isVisible() || m_pending.load())
        return false;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!::IsWindowVisible(hwnd) || ::IsIconic(hwnd))
        return false;
    DWORD cloaked = 0;
    ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    return cloaked == 0;
}

QJsonObject DialogBarVisibility::openingState() const
{
    using namespace Qt::StringLiterals;
    // Do not create a native window just to diagnose a missing one.
    const HWND bar = m_window && m_window->handle() ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    QJsonObject state {{u"qt_visible"_s, m_window && m_window->isVisible()},
        {u"pending"_s, m_pending.load() != 0}, {u"native_visible"_s, ::IsWindowVisible(bar) != FALSE}};
    if (!bar)
        return state;
    state.insert(u"iconic"_s, ::IsIconic(bar) != FALSE);
    state.insert(u"topmost"_s, (::GetWindowLongPtrW(bar, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
    state.insert(u"bar_front"_s, ::GetForegroundWindow() == bar);
    DWORD cloaked = 0;
    if (SUCCEEDED(::DwmGetWindowAttribute(bar, DWMWA_CLOAKED, &cloaked, sizeof cloaked)))
        state.insert(u"cloaked"_s, static_cast<int>(cloaked));
    RECT rect {};
    if (::GetWindowRect(bar, &rect)) {
        const bool onScreen = ::MonitorFromRect(&rect, MONITOR_DEFAULTTONULL) != nullptr;
        state.insert(u"on_screen"_s, onScreen);
        // A hit at the centre is one observation, not proof of full visibility.
        if (onScreen && ::IsWindowVisible(bar) && !::IsIconic(bar)) {
            const POINT centre {(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
            state.insert(u"centre_hit"_s, ::GetAncestor(::WindowFromPoint(centre), GA_ROOT) == bar);
        }
    }
    return state;
}

} // namespace ws
