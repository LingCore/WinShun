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

// The bar by another program's dialog: topmost while it follows one, never
// owned by it. An owner on another thread joins the two threads' input: while
// that program hung, the bar took 2.9 s to come to the front, unowned 30 ms
// (#95). Unowned and merely put right above the dialog, as it was until
// 0.78.1, it lay under whatever the program keeps in front of the windows it
// owns: an editor's floating panels covered it, and it flickered as they were
// raised (Photoshop's Save As). In the topmost band no window of the program
// reaches it; DialogBar hides it whenever the dialog is not in front, so it
// is over no other program (as Flow Launcher's window by a dialog is).
// Put there once, it stays where it is among the topmost windows: what the
// dialog shows later (a list dropped down, a menu, a tip: topmost themselves)
// comes over it. Only a dialog that is topmost itself can come up over the
// bar: right above that one then, the bar's own logo and menus coming along
// (no SWP_NOOWNERZORDER). An elevated dialog's Z order is not ours to read
// across UIPI: on top, no more.
inline void followDialog(HWND companion, HWND dialog, bool elevated)
{
    using namespace detail;
    if (!::IsWindow(companion))
        return;
    if (!::IsWindow(dialog))
        dialog = nullptr;
    if (::GetWindow(companion, GW_OWNER))
        setOwner(companion, nullptr); // first: a demotion would take an owner along
    setTopmost(companion, dialog != nullptr, kZOrderOnly);
    if (dialog && !elevated && isTopmost(dialog))
        stackAbove(companion, dialog, kZOrderOnly);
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
