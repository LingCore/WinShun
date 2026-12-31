#pragma once

#include "ComWorker.h"
#include "FileDialog.h"
#include "JumpTargets.h"

#include <QTimer>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace ws {

namespace preview { struct DialogJumpProbe; }

// Follows the Open and Save dialogs of other programs (see filedialog): which
// one is in front, and where it is. For Listary's Ctrl+G, which takes the
// dialog to the folder shown in the file manager window used last (File
// Explorer, Total Commander, Directory Opus: filemanager) and, pressed
// again, to the other windows' and tabs' folders in turn (jumptargets), for
// the search bar under the dialog (DialogBar), and for going there by itself.
//
// Ctrl+G is a hotkey only while such a dialog (or that bar) is in front: a
// WinEvent hook follows the foreground window, so everywhere else the key
// keeps its meaning.
class DialogJump {
public:
    struct Callbacks {
        // An empty shortcut drops the current registration.
        std::function<bool(const QString& shortcut)> setHotkey;
        // A file dialog came to the front (again), or none is in front now
        // (nullptr). A companion coming to the front changes nothing.
        std::function<void(HWND dialog)> dialogChanged;
        // The one in front: shown, hidden, moved, resized, minimised; or its
        // thread put windows in another Z-order (it came up over the bar).
        std::function<void()> dialogMoved;
        // Its thread put windows in another Z-order, which it does often:
        // when set, told this instead of dialogMoved, to skip what needs
        // nothing (the bar still right above it). Unset: dialogMoved.
        std::function<void()> dialogRestacked;
        // The one in front taken by its frame (true) and let go (false):
        // moved or sized by the user. Each move of a window beside it costs
        // the dialog's own drag ~2 ms (docs/pitfalls.md, #222).
        std::function<void(bool dragged)> dialogDragged;
        // Whether the user keeps Win顺 out of this program's dialogs (the
        // bar's 在 … 中不再显示): none of them goes by itself then. Ctrl+G,
        // asked for, still works. Unset: no program is kept out.
        std::function<bool(HWND dialog)> keptOut;
        // The dialog went to the file manager's folder by itself (setAutoJump), from
        // `from` (empty: no folder on disk). Called on another thread.
        std::function<void(HWND dialog, std::wstring from)> autoJumped;
        // A Tessoa picker refused the bar's destination. Called on the worker thread.
        std::function<void(HWND dialog, std::wstring path)> copyPickerPath;
        // Whether the index service can navigate an elevated (higher-integrity)
        // dialog for us (ServiceDialogNav, GitHub #104).
        std::function<bool()> elevatedNavAvailable;
        // Ask the service's helper to take an elevated `dialog` to `folder`
        // (folder only: never a file name, never Open). May be called on the
        // worker thread; it returns at once (the request runs in the service).
        std::function<void(HWND dialog, std::wstring folder)> navigateElevated;
        // Whether `window` belongs to a companion whose HWND is dynamic
        // (DialogBar's preview window, a COM preview handler popup, or an
        // external previewer like QuickLook/Seer; GitHub #836).
        std::function<bool(HWND window)> ownsCompanion;
        // Per-program remembered folder (called on the worker thread).
        std::function<std::wstring(const QString& program)> rememberedFolder;
        std::function<void(const QString& program, const std::wstring& folder)> rememberFolder;
    };

    explicit DialogJump(Callbacks callbacks);
    ~DialogJump();

    DialogJump(const DialogJump&) = delete;
    DialogJump& operator=(const DialogJump&) = delete;

    void setHotkey(const QString& shortcut);
    bool registered() const { return m_registered; }
    // On: a dialog goes by itself to the folder shown in the file manager
    // when it comes up (`atOpen`), and each time the user comes back to it
    // from the file manager, unless that folder is the one it was sent to
    // last (the file manager only looked at). Not at open: it opens where
    // Windows left it, and goes when the user comes back. A window with a
    // path box of its own goes only on the way back (jumptargets::goesByItself).
    void setAutoJump(bool on, bool atOpen = true)
    {
        m_autoJump = on;
        m_atOpen = atOpen;
    }
    // On: remember each program's last folder used in Open / Save dialogs and
    // automatically restore it when that program next opens a dialog (unless
    // setAutoJump already jumped to an open file manager folder).
    void setRememberFolder(bool on)
    {
        m_rememberFolder = on;
        if (!on)
            m_rememberTimer.stop();
    }
    // Windows of ours that go with the dialog (the bar; the clipboard, opened
    // from the bar or over the dialog): while one is in front, the dialog
    // still counts as in front.
    void setCompanions(std::vector<HWND> windows) { m_companions = std::move(windows); }
    bool isCompanion(HWND window) const
    {
        return window
            && (std::find(m_companions.begin(), m_companions.end(), window) != m_companions.end()
                || (m_callbacks.ownsCompanion && m_callbacks.ownsCompanion(window)));
    }
    HWND dialog() const { return m_dialog; }
    // How long the current dialog waited in await() before becoming recognisable (0 if immediate).
    qint64 lastAwaitMs() const { return m_lastAwaitMs; }

    // Ctrl+G was pressed: to the folder shown in the file manager window
    // used last; again while the dialog is still there, to the next one.
    void jump();

    // Queued on the same worker as previous moves.
    void go(HWND dialog, std::wstring path, filedialog::Destination destination);

    // Re-evaluate Ctrl+G for the dialog in front: the service's ability to
    // navigate elevated dialogs changed (ServiceDialogNav availability).
    void refreshElevated();

    // What counts as a file dialog changed (the user's rules, DialogRules):
    // the window in front is looked at again, as if it had just come there.
    void lookAgain() { follow(::GetForegroundWindow()); }

private:
    friend struct preview::DialogJumpProbe;
    static void CALLBACK onForeground(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD);
    static void CALLBACK onLocation(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG, DWORD, DWORD);
    static void CALLBACK onPending(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG, DWORD, DWORD);
    void follow(HWND foreground);
    // A dialog not taken yet: in front but still making its controls, or
    // named by a foreground event while another window is in front. Looked
    // at again (recheck) when a control of it is made, shown or focused, when
    // its thread restacks its windows (it came up), and after ever longer
    // pauses; taken once it is in front as a file dialog. Given up when it
    // goes, when another is awaited (but a file dialog left behind is kept
    // over one that is neither in front nor a file dialog yet), or when a few
    // seconds after it was named or came up it is still no file dialog. A
    // file dialog left behind is looked at once a second till it comes up.
    void await(HWND candidate, bool fromManager);
    void recheck();
    void stopAwaiting();
    void setDialog(HWND dialog, bool fromManager);
    void probeKingsoft(HWND hwnd, bool fromManager, bool allowRetry);
    void setRegistered(bool on);
    // A dialog we can take over: a normal one, or an elevated one the service
    // can drive for us. `elevatedNav`: elevated AND the service can.
    bool canFollow(HWND dialog) const;
    bool elevatedNav(HWND dialog) const;
    void autoJump(HWND dialog, bool first, bool fallbackRemember, std::atomic<bool>& told); // on the worker
    void rememberJump(HWND dialog); // on the worker
    void recordCurrentFolder(HWND dialog); // on the worker
    // On the worker: the dialog was sent to `folder` (or found there), with
    // `front` the folder in front in the file manager.
    void noteSent(HWND dialog, const std::wstring& folder, const std::wstring& front);

    Callbacks m_callbacks;
    HWINEVENTHOOK m_foregroundHook = nullptr;
    HWINEVENTHOOK m_locationHook = nullptr; // the dialog's thread
    HWINEVENTHOOK m_dragHook = nullptr; // the dialog's thread: taken by its frame, let go
    HWND m_dialog = nullptr; // the file dialog in front
    std::vector<HWND> m_companions;
    QString m_hotkey;
    bool m_registered = false;
    bool m_warned = false;
    bool m_autoJump = false;
    bool m_atOpen = true;
    bool m_rememberFolder = false;
    QTimer m_rememberTimer; // debounced folder snapshot after dialog UI updates
    HWND m_lastDialog = nullptr; // the file dialog in front last, maybe still open behind others
    // Dialogs a file manager came to the front after (and none of them since).
    std::vector<HWND> m_wentToManager;
    HWND m_pending = nullptr; // the dialog awaited
    bool m_pendingFromManager = false;
    HWINEVENTHOOK m_pendingHook = nullptr; // the awaited dialog's thread: windows made, shown, focused
    std::chrono::steady_clock::time_point m_pendingSince;
    std::chrono::steady_clock::time_point m_pendingUntil;
    std::chrono::milliseconds m_pendingStep {};
    bool m_pendingFront = false; // in front at the last look
    qint64 m_lastAwaitMs = 0;
    QTimer m_recheck; // single shot: the next look at the awaited dialog
    HWND m_probing = nullptr; // WPS Office's window being probed, while in front
    bool m_probingFromManager = false;
    std::vector<HWND> m_seen; // the dialogs that came up, for setAutoJump
    // On the worker: the folder each dialog was last sent to, by itself or
    // by Ctrl+G (or found in already). Back from a file manager, a dialog
    // goes only to another folder than that one; Ctrl+G pressed again while
    // it is still there goes to the next.
    std::vector<std::pair<HWND, jumptargets::Sent>> m_sentTo;
    ComWorker m_worker; // last: done with its task before the members above go
};

} // namespace ws
