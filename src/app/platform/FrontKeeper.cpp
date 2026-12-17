#include "FrontKeeper.h"

#include "Foreground.h"

#include <algorithm>
#include <chrono>
#include <vector>

using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr auto kFor = 2s; // WPS does it 10 to 20 ms after it is told to let go; a large document on a slow PC takes longer

std::vector<FrontKeeper*> g_keeping; // the GUI thread's only

// Pressed since this was last asked: what comes in front now is the user's doing.
bool userWentOn()
{
    bool pressed = false;
    for (const int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_RETURN, VK_MENU, VK_LWIN, VK_RWIN})
        pressed |= (::GetAsyncKeyState(key) & 1) != 0;
    return pressed;
}

DWORD processOf(HWND window)
{
    DWORD process = 0;
    if (window)
        ::GetWindowThreadProcessId(window, &process);
    return process;
}

} // namespace

FrontKeeper::FrontKeeper()
{
    m_end.setSingleShot(true);
    m_end.setInterval(kFor);
    m_end.callOnTimeout([this] { stop(); });
}

FrontKeeper::~FrontKeeper()
{
    stop();
}

void FrontKeeper::keep(HWND popup)
{
    m_popup = popup;
    m_previewer = 0;
    previewer(); // its page is about to go
    const HWND front = ::GetForegroundWindow();
    m_front = front && front != popup && ::IsWindowVisible(front) ? front : nullptr;
    userWentOn(); // from here on
    m_end.start();
    if (m_hook)
        return;
    g_keeping.push_back(this);
    m_hook = ::SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &FrontKeeper::onForeground, 0, 0,
        WINEVENT_OUTOFCONTEXT);
}

void FrontKeeper::stop()
{
    m_end.stop();
    if (m_hook)
        ::UnhookWinEvent(std::exchange(m_hook, nullptr));
    std::erase(g_keeping, this);
}

DWORD FrontKeeper::previewer()
{
    if (!m_previewer && m_popup) // closed while it was still opening the file: there for a moment, then
        m_previewer = processOf(::GetWindow(m_popup, GW_CHILD));
    return m_previewer;
}

void CALLBACK FrontKeeper::onForeground(HWINEVENTHOOK hook, DWORD, HWND window, LONG, LONG, DWORD, DWORD)
{
    const auto at = std::ranges::find(g_keeping, hook, &FrontKeeper::m_hook);
    if (at != g_keeping.end())
        (*at)->cameInFront(window);
}

void FrontKeeper::cameInFront(HWND window)
{
    switch (frontStep({.userWentOn = userWentOn(),
        .inFront = window && window == ::GetForegroundWindow(),
        .visible = ::IsWindowVisible(window) != FALSE,
        .previewers = processOf(window) == previewer(),
        .keptIsThere = ::IsWindowVisible(m_front) && !::IsIconic(m_front),
        .keptIsOurs = processOf(m_front) == ::GetCurrentProcessId()})) {
    case FrontStep::Leave:
        break;
    case FrontStep::Follow:
        m_front = window;
        break;
    case FrontStep::GiveBack:
        qInfo("Preview: the previewer took the front as it let go of the file; given back");
        foreground::give(m_front);
        break;
    case FrontStep::Stop:
        stop();
        break;
    }
}

} // namespace ws
