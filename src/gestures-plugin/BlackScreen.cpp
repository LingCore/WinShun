#include "BlackScreen.h"

#include <windowsx.h>
#include <powrprof.h>

#include <cmath>
#include <cstdlib>
#include <utility>

namespace gestures {

namespace {

constexpr wchar_t kClass[] = L"WinShun.Gestures.BlackScreen";
constexpr UINT_PTR kWordsTimer = 1;

} // namespace

BlackScreen::~BlackScreen()
{
    close();
}

bool BlackScreen::displayOffSleeps()
{
    // AoAc: "always on, always connected", Modern Standby. There the display
    // going off is the computer going into standby.
    SYSTEM_POWER_CAPABILITIES capabilities {};
    return ::CallNtPowerInformation(SystemPowerCapabilities, nullptr, 0, &capabilities, sizeof capabilities) == 0
        && capabilities.AoAc != FALSE;
}

bool BlackScreen::show(const RECT& area, const RECT& words, std::wstring lead, std::wstring how, double scale)
{
    close();
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    static const ATOM registered = [instance] {
        WNDCLASSEXW wc {sizeof wc};
        wc.hInstance = instance;
        wc.lpszClassName = kClass;
        wc.lpfnWndProc = &BlackScreen::proc;
        return ::RegisterClassExW(&wc);
    }();
    if (!registered)
        return false;
    m_words = {words.left - area.left, words.top - area.top, words.right - area.left, words.bottom - area.top};
    m_lead = std::move(lead);
    m_how = std::move(how);
    m_scale = scale;
    m_rest.reset();
    m_wordsShown = true;
    m_since = ::GetTickCount64();
    m_window = ::CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"", WS_POPUP, area.left, area.top,
        area.right - area.left, area.bottom - area.top, nullptr, nullptr, instance, this);
    if (!m_window)
        return false;
    ::ShowWindow(m_window, SW_SHOWNOACTIVATE);
    ::UpdateWindow(m_window);
    ::SetTimer(m_window, kWordsTimer, kWordsMs, nullptr);
    return true;
}

void BlackScreen::close()
{
    // Forgotten first: destroying it deactivates it, which asks to close it.
    if (const HWND window = std::exchange(m_window, nullptr)) {
        ::SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        ::DestroyWindow(window);
    }
}

LRESULT CALLBACK BlackScreen::proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
        ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    auto* self = reinterpret_cast<BlackScreen*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
    // Not self->m_window until CreateWindowExW has returned.
    if (self && self->m_window == window)
        return self->handle(message, wParam, lParam);
    return ::DefWindowProcW(window, message, wParam, lParam);
}

LRESULT BlackScreen::handle(UINT message, WPARAM wParam, LPARAM lParam)
{
    const bool settled = ::GetTickCount64() - m_since >= kSettleMs;
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT painted {};
        paint(::BeginPaint(m_window, &painted));
        ::EndPaint(m_window, &painted);
        return 0;
    }
    case WM_PRINTCLIENT:
        paint(reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_SETCURSOR:
        ::SetCursor(nullptr);
        return TRUE;
    case WM_TIMER:
        ::KillTimer(m_window, kWordsTimer);
        m_wordsShown = false;
        ::InvalidateRect(m_window, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        const POINT at {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const long reach = std::lround(kWakeDistance * m_scale);
        if (!settled || !m_rest)
            m_rest = at;
        else if (std::labs(at.x - m_rest->x) > reach || std::labs(at.y - m_rest->y) > reach)
            close();
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        if (settled)
            close();
        return 0;
    case WM_ACTIVATE: // another window took over: the Windows key, Alt+Tab, a prompt
        if (LOWORD(wParam) == WA_INACTIVE && settled) {
            close();
            return 0;
        }
        break;
    case WM_CLOSE:
        close();
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(m_window, message, wParam, lParam);
}

void BlackScreen::paint(HDC dc) const
{
    RECT all {};
    ::GetClientRect(m_window, &all);
    ::FillRect(dc, &all, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
    if (!m_wordsShown)
        return;
    const auto line = [&](const std::wstring& text, int pixels, COLORREF colour, LONG top) {
        const HFONT font = ::CreateFontW(-static_cast<int>(std::lround(pixels * m_scale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        const HGDIOBJ before = ::SelectObject(dc, font);
        ::SetTextColor(dc, colour);
        const LONG side = static_cast<LONG>(std::lround(24 * m_scale));
        RECT box {m_words.left + side, top, m_words.right - side, top};
        ::DrawTextW(dc, text.c_str(), -1, &box, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
        const LONG height = box.bottom - box.top;
        box = {m_words.left + side, top, m_words.right - side, top + height};
        ::DrawTextW(dc, text.c_str(), -1, &box, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        ::SelectObject(dc, before);
        ::DeleteObject(font);
        return box.bottom;
    };
    ::SetBkMode(dc, TRANSPARENT);
    const LONG middle = (m_words.top + m_words.bottom) / 2;
    const LONG under = line(m_lead, 20, RGB(190, 190, 190), middle - static_cast<LONG>(std::lround(30 * m_scale)));
    line(m_how, 15, RGB(130, 130, 130), under + static_cast<LONG>(std::lround(12 * m_scale)));
}

} // namespace gestures
