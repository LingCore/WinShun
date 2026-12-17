#pragma once

#include <QTimer>

#include <windows.h>

namespace ws {

// What a window coming to the front means while a previewer lets go (FrontKeeper).
struct FrontTaken {
    bool userWentOn = false; // a click, Enter, Alt or the Windows key since
    bool inFront = false; // it still is
    bool visible = false;
    bool previewers = false; // of the process the page was in
    bool keptIsThere = false; // the window that had the front, to be seen still
    bool keptIsOurs = false; // ... and one of Win顺's own
};
enum class FrontStep {
    Leave,
    Follow, // the front is this window's by rights now
    GiveBack,
    Stop, // the user is going elsewhere: nothing more is ours to say
};
constexpr FrontStep frontStep(const FrontTaken& now)
{
    if (now.userWentOn)
        return FrontStep::Stop;
    if (!now.inFront)
        return FrontStep::Leave; // refused the front, or it has changed again since
    if (now.visible)
        return FrontStep::Follow; // the search box gone, say: the window it was over
    // Win顺's own take it back themselves (App::launcherLostFront): given it here too, the search box was told
    // of the loss once it had the front again, and closed. Once it has gone, the window under it is kept.
    return now.previewers && now.keptIsThere && !now.keptIsOurs ? FrontStep::GiveBack : FrontStep::Leave;
}

// Keeps the front where it is while a previewer lets go of its file (PreviewHost).
// WPS's, told to, activates a window it never shows and drops it some 70 ms
// later, and Windows then brings up the next one: another program's, over the
// folder the file was previewed from, or over the one the clipboard panel was
// opened for (GitHub #750). Windows refuses the front to WPS by itself; not where
// its lock is off (ForegroundLockTimeout 0, which tuning tools set).
//
// Given back at once, and only from a window nobody can see of the very process
// the page was in: not from the document opened meanwhile (another process
// of WPS), nor from a window that is activated before it is shown (Explorer's
// copying, after a paste). Nor for a window of Win顺's own: those see to it.
class FrontKeeper {
public:
    FrontKeeper();
    ~FrontKeeper();
    FrontKeeper(const FrontKeeper&) = delete;
    FrontKeeper& operator=(const FrontKeeper&) = delete;

    // From now on, for a moment. `popup`: the window the previewer's page is in, or will be.
    void keep(HWND popup);

private:
    static void CALLBACK onForeground(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child, DWORD thread, DWORD time);
    void cameInFront(HWND window);
    DWORD previewer();
    void stop();

    QTimer m_end;
    HWINEVENTHOOK m_hook = nullptr;
    HWND m_popup = nullptr;
    DWORD m_previewer = 0; // its process; 0: no page yet
    HWND m_front = nullptr; // the window that has the front by rights
};

} // namespace ws
