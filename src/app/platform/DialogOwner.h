#pragma once

#include <windows.h>

namespace ws::win {

namespace detail {

constexpr UINT kZOrderOnly = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;

inline bool isTopmost(HWND hwnd)
{
    return ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST;
}

inline void setOwner(HWND hwnd, HWND owner)
{
    ::SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
}

// Into the topmost band or out of it. Demoting an owned window also demotes
// its owners: detached for that, then owned again.
inline void setTopmost(HWND hwnd, bool topmost, UINT flags)
{
    if (isTopmost(hwnd) == topmost)
        return;
    const HWND owner = topmost ? nullptr : ::GetWindow(hwnd, GW_OWNER);
    if (owner)
        setOwner(hwnd, nullptr);
    ::SetWindowPos(hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, flags);
    if (owner)
        setOwner(hwnd, owner);
}

// Right above `target`. No other window moves, but the ones `hwnd` owns
// unless `flags` has SWP_NOOWNERZORDER.
inline void stackAbove(HWND hwnd, HWND target, UINT flags)
{
    const HWND above = ::GetWindow(target, GW_HWNDPREV);
    if (above == hwnd)
        return;
    // First in its band: the top of that band is right above it.
    const HWND after = above && isTopmost(above) == isTopmost(hwnd) ? above : HWND_TOP;
    if (!::SetWindowPos(hwnd, after, 0, 0, 0, 0, flags) && after != HWND_TOP)
        ::SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, flags); // that window just went away
}

} // namespace detail

// The bar by another program's dialog: right above it, topmost only when the
// dialog is, and never owned by it. An owner on another thread joins the two
// threads' input: while that program hung, the bar took 2.9 s to come to the
// front, unowned 30 ms (#95). Windows does not keep it above the dialog then:
// DialogBar does this again whenever the dialog comes to the front, shows,
// moves or is let go of. Without SWP_NOOWNERZORDER the bar's own logo and
// menus come along, and with no owner nothing else moves. An elevated
// dialog: topmost, as before #95, the bar showing only while it is in front;
// its program can raise windows over it that we may not hear of across UIPI.
// topmost: the bar is over the taskbar (#362), which is topmost itself.
inline void followDialog(HWND companion, HWND dialog, bool elevated, bool topmost = false)
{
    using namespace detail;
    if (!::IsWindow(companion))
        return;
    if (!::IsWindow(dialog))
        dialog = nullptr;
    if (::GetWindow(companion, GW_OWNER))
        setOwner(companion, nullptr); // first: a demotion would take an owner along
    setTopmost(companion, dialog && (elevated || topmost || isTopmost(dialog)), kZOrderOnly);
    if (dialog && !elevated)
        stackAbove(companion, dialog, kZOrderOnly);
}

// Whether the dialog's program has a window over the companion: one of its
// process, on show, above the companion in Z order and across it. An editor
// keeps its floating panels in front of every window it owns (Photoshop: its
// tool panel lay over the bar's end, and the bar flickered as panels were
// raised); the bar, unowned (#95), is not one of them. Then the bar goes
// topmost (followDialog's `topmost`), where no window of that band reaches
// it. Not what the dialog itself puts there: a list dropped down from it, its
// menu, a tip are owned by it and are to lie over the bar. Not a window that
// only touches it either (the invisible sizing border round a window).
inline bool coveredByProgram(HWND companion, HWND dialog)
{
    constexpr int kTouching = 8; // physical pixels, each way
    RECT own {};
    DWORD program = 0;
    if (!::IsWindow(companion) || !::IsWindow(dialog) || !::GetWindowRect(companion, &own)
        || !::GetWindowThreadProcessId(dialog, &program))
        return false;
    for (HWND above = ::GetWindow(companion, GW_HWNDPREV); above; above = ::GetWindow(above, GW_HWNDPREV)) {
        DWORD process = 0;
        RECT rect {};
        RECT crossing {};
        if (above == dialog || !::IsWindowVisible(above) || ::IsIconic(above)
            || (::GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TRANSPARENT) // drawn over, clicked through: no panel
            || !::GetWindowThreadProcessId(above, &process) || process != program || !::GetWindowRect(above, &rect)
            || !::IntersectRect(&crossing, &rect, &own) || crossing.right - crossing.left <= kTouching
            || crossing.bottom - crossing.top <= kTouching)
            continue;
        bool ofDialog = false;
        for (HWND owner = ::GetWindow(above, GW_OWNER); owner && !ofDialog; owner = ::GetWindow(owner, GW_OWNER))
            ofDialog = owner == dialog;
        if (!ofDialog)
            return true;
    }
    return false;
}

// The logo and the menus by the bar: owned by it, on the same thread (so no
// input is joined), right above it, topmost only when it is. The bar stays
// where followDialog put it (SWP_NOOWNERZORDER).
inline void followOwner(HWND companion, HWND owner)
{
    using namespace detail;
    if (!::IsWindow(companion))
        return;
    if (!::IsWindow(owner))
        owner = nullptr;
    if (::GetWindow(companion, GW_OWNER) != owner)
        setOwner(companion, owner);
    constexpr UINT flags = kZOrderOnly | SWP_NOOWNERZORDER;
    setTopmost(companion, owner && isTopmost(owner), flags);
    if (owner)
        stackAbove(companion, owner, flags);
}

} // namespace ws::win
