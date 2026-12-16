#include "OcrBubbleWatch.h"

#include <chrono>

using namespace std::chrono_literals;

namespace ws::captureplugin {

OcrBubbleWatch::OcrBubbleWatch(QObject* parent)
    : QObject(parent)
{
    m_poll.setInterval(25ms);
    connect(&m_poll, &QTimer::timeout, this, &OcrBubbleWatch::checkPoll);
}

OcrBubbleWatch::~OcrBubbleWatch()
{
    stop();
}

void OcrBubbleWatch::start(HWND bubble)
{
    stop();
    if (!bubble)
        return;
    m_bubble = bubble;
    m_initialForeground = ::GetForegroundWindow();
    m_wasDown = anyMouseButtonDown();
    m_active = true;
    s_active = this;
    m_winEvent = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        &OcrBubbleWatch::foregroundProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    m_poll.start();
}

void OcrBubbleWatch::stop()
{
    m_poll.stop();
    if (m_winEvent) {
        ::UnhookWinEvent(m_winEvent);
        m_winEvent = nullptr;
    }
    if (s_active == this)
        s_active = nullptr;
    m_bubble = nullptr;
    m_initialForeground = nullptr;
    m_active = false;
    m_wasDown = false;
}

bool OcrBubbleWatch::anyMouseButtonDown() noexcept
{
    return ((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON) | ::GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
}

void CALLBACK OcrBubbleWatch::foregroundProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD)
{
    if (s_active)
        s_active->handleForeground(hwnd);
}

void OcrBubbleWatch::handleForeground(HWND hwnd)
{
    if (!m_active)
        return;
    const HWND front = ::GetForegroundWindow();
    if (shouldDismissOnForeground(m_bubble, m_initialForeground, front ? front : hwnd))
        triggerDismiss();
}

void OcrBubbleWatch::checkPoll()
{
    if (!m_active || !m_bubble || !::IsWindowVisible(m_bubble)) {
        stop();
        return;
    }
    if (shouldDismissOnForeground(m_bubble, m_initialForeground, ::GetForegroundWindow())) {
        triggerDismiss();
        return;
    }
    const bool nowDown = anyMouseButtonDown();
    const bool wasDown = m_wasDown;
    m_wasDown = nowDown;
    if (!nowDown || wasDown)
        return;
    POINT pt {};
    RECT rc {};
    if (!::GetCursorPos(&pt) || !::GetWindowRect(m_bubble, &rc))
        return;
    if (shouldDismissOnClick(wasDown, nowDown, ::PtInRect(&rc, pt) != FALSE))
        triggerDismiss();
}

void OcrBubbleWatch::triggerDismiss()
{
    stop();
    emit outsideActivated();
}

} // namespace ws::captureplugin

#include "moc_OcrBubbleWatch.cpp"
