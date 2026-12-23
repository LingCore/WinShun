#include "OcrBubbleWatch.h"

#include <dwmapi.h>

#include <chrono>

using namespace std::chrono_literals;

namespace ws::captureplugin {

namespace {

// A cloaked or hidden window of our own process (such as CaptureOverlay during
// its two-frame cloaked hide right after quick OCR finishes) is not the user's
// foreground window: wait until Windows restores the real one before latching.
bool isTransientOwnForeground(HWND hwnd) noexcept
{
    if (!hwnd)
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ::GetCurrentProcessId())
        return false;
    if (!::IsWindowVisible(hwnd))
        return true;
    DWORD cloaked = 0;
    return SUCCEEDED(::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0;
}

} // namespace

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
    const HWND front = ::GetForegroundWindow();
    m_initialForeground = (front && front != bubble && !isTransientOwnForeground(front)) ? front : nullptr;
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
    const HWND current = front ? front : hwnd;
    if (!m_initialForeground) {
        if (current && current != m_bubble && !isTransientOwnForeground(current))
            m_initialForeground = current;
        return;
    }
    if (shouldDismissOnForeground(m_bubble, m_initialForeground, current))
        triggerDismiss();
}

void OcrBubbleWatch::checkPoll()
{
    if (!m_active || !m_bubble || !::IsWindowVisible(m_bubble)) {
        stop();
        return;
    }
    const HWND front = ::GetForegroundWindow();
    if (!m_initialForeground) {
        if (front && front != m_bubble && !isTransientOwnForeground(front))
            m_initialForeground = front;
    } else if (shouldDismissOnForeground(m_bubble, m_initialForeground, front)) {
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
