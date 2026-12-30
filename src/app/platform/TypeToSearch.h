#pragma once

#include "FolderViewHit.h" // DesktopFocus
#include "KeyListener.h" // KeyboardRawInputAside
#include "KeyRouter.h" // KeyRouter::Key
#include "SearchTyping.h"
#include "SpacePreview.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ws {

// Typing somewhere else searches with Win顺: in the Start menu instead of
// Windows (a setting, off by default; EverythingToolbar does the same), and
// in a File Explorer or Directory Opus file display, in the folder it shows
// (independent settings, off by default, as Listary does it; it takes the
// place of the file manager's own jump to a name by its first letters).
//
// Windows' search takes over the Start menu as soon as one types there. Here
// the first key that types something while the Start menu (or Windows'
// search) is in front is taken from it, and the launcher is asked for: it
// opens over the taskbar. In Explorer, the first key typed while the files
// and folders shown have the keyboard (not a name being renamed, the address
// bar, its search box or the navigation pane) and no menu of the window's is
// open (its keys are the menu's: 属性(R), GitHub #37) is taken the same way,
// and the launcher is asked for with that window's folder (typedInExplorer).
// Opus uses the same handoff for a letter or digit in its file display
// (typedInOpus); symbols keep its own find modes. OneCommander and Arke likewise
// (typedInPane) have one HWND each. UI Automation checks the focused
// control off the hook thread, after the foreground and menu checks here,
// and keys typed elsewhere in it (its sidebar, a toolbar) are given back,
// those after them then let through at once until its focus moves
// (giveBack's notFileList, an out-of-context focus event of its process)
// or two seconds pass without a key. OneCommander rename and address fields are
// windows of their own (WPF popups): never in front as its main window.
// On the desktop (one
// more setting, off by default, GitHub #314) a key typed while its icons
// have the keyboard is taken likewise, and the launcher is asked for as its
// hotkey would open it, to search the whole PC (typedOnDesktop). That
// key and the ones typed after it are held back until the launcher has the
// keyboard (deliver), then typed again in order (SendInput, marked as
// Win顺's own): they go through the input method as if typed into the search
// box, each with Shift as it was pressed (searchtyping::Hold, which decides
// it all; Shift itself goes on as it comes unless keys typed again are on
// their way, a mask key keeping it from looking pressed alone to an input
// method, GitHub #103). Only while a window of Win顺's is really in front:
// the Start menu can take the front back from the launcher, and the keys then
// wait (and the launcher is asked for again) rather than go into Windows'
// search (GitHub #66). The hold lasts until those have gone down the hook
// chain: a key typed in the meantime follows them instead of slipping in
// among them (GitHub #39), also once the launcher is in front, for which the
// process's keyboard Raw Input is set aside meanwhile (KeyboardRawInputAside).
// When the folder turns out to be none (This PC, Home, the Recycle Bin), the
// keys are given back (giveBack), but only if the original window and file
// display still have the focus. Expired requests cannot open a launcher.
// However the hold ends, Shift is left as the user holds it.
//
// A low-level keyboard hook, which every key press in the system waits on
// (see KeyListener for why that matters): installed only while the Start
// menu, Windows' search, the desktop or an opted-in file manager window is in
// front, as an out-of-context event on the foreground tells, and while keys are
// held back. Also while one of those waits behind another window and can come
// to the front with no event (a folder window opened in the background; the
// desktop after it was asked to select a file there, GitHub #648): each key
// then looks at what really is in front (searchtyping::waitingBehind). On a
// thread of its own, deciding at once from the key and the window with the
// focus alone (core/TypeToSearch.h; no messages sent). Win,
// Ctrl and Alt combinations stay Windows'. Left Alt pressed in the Start
// menu leaves its search alone until it closes: a way to Windows' own search
// when it is wanted. An elevated Explorer is left alone: Windows would show
// the hook none of its keys, nor take them back (UIPI).
//
// Windows can refuse the launcher the front over the window typed in, and
// SendInput the keys typed again (GitHub #203, one Windows 10: every time).
// The launcher then takes its keys from a KeyRouter of its own while that
// window keeps the focus (App's launcher routing): the keys held are handed
// over to it instead (handOver, handedOver), and meanwhile no key starts a
// hold, nor is Ctrl+V pasted as a file (setRouted): they are its. The same
// goes for the clipboard and the folder menu shown over a folder: their
// KeyRouter asks the hooks after it first, and the first digit or letter
// typed for their search, or for a row's letter (字母直达), was taken here
// for a search of the folder instead (GitHub #385).
//
// 粘贴为文件 (a third setting, off by default) takes Ctrl+V from the files
// and folders of an Explorer folder window or the desktop's icons when the
// clipboard holds words or a picture and no files (pastefile::takesCtrlV:
// Explorer pastes none of those, so the key did nothing there): the press,
// its repeats and V's release go to nobody else, and WinShunSearch.exe is
// started to make the file there (pastedInto). The clipboard panel's own
// Ctrl+V counts as well. With files on the clipboard, or anything else having
// the focus, Ctrl+V stays Explorer's.
//
// 空格预览 (a setting, on by default, GitHub #637) takes Space from the files
// of an Explorer folder window, a Directory Opus file display (its own switch
// for typing aside) or the desktop's icons to show the selected one
// (QuickLook, App), and while that preview is up, the keys that close it or act
// on it; which ones, and when, is spacepreview::Keys' (core/SpacePreview.h).
class TypeToSearch {
public:
    using RequestId = std::uint64_t;
    struct Surfaces {
        bool startMenu = false;
        bool explorer = false; // typing searches the folder
        bool opus = false; // independent opt-in for Directory Opus
        bool oneCommander = false;
        bool arke = false;
        bool desktop = false; // typing with the desktop's icons focused opens the launcher
        bool pasteFile = false; // Ctrl+V pastes the clipboard as a file
        bool preview = false; // Space on a file shows it
        bool dialog = false; // typing in an Open or Save dialog's file list (setDialog)
        bool operator==(const Surfaces&) const = default;
    };
    enum class Pane { OneCommander, Arke };
    struct Callbacks {
        // The first key was taken: show the launcher. On the hook's thread.
        std::function<void()> typed; // in the Start menu: over the taskbar (asked for again)
        // ... the first time: App looks first whether a text box of the Start
        // menu's own has the keyboard (a folder's name being changed), then
        // shows it or gives the keys back (giveBack, notFileList).
        std::function<void(RequestId request)> typedInStart;
        // ... in the Explorer window `root`, whose tab (ShellTabWindowClass,
        // one per tab; `root` itself should it have none) shows the folder
        // to search; `vk` is the key, for the log.
        std::function<void(HWND root, HWND tab, unsigned vk, RequestId request)> typedInExplorer;
        // ... in Opus's focused file display; `tab` is its native window.
        std::function<void(HWND root, HWND tab, unsigned vk, RequestId request)> typedInOpus;
        // ... in OneCommander or Arke's main window `root`, no menu of it open.
        std::function<void(Pane pane, HWND root, unsigned vk, RequestId request)> typedInPane;
        // ... with the desktop (`desktop`: Progman/WorkerW, or a third-party
        // window anchored to the desktop layer) having the keyboard. When
        // `attached` is true, `focus` is a third-party desktop-hosted surface
        // that App checks via UIA off the hook thread before opening.
        std::function<void(HWND desktop, HWND focus, bool attached, unsigned vk, RequestId request)> typedOnDesktop;
        // ... in the file list of the Open or Save dialog `dialog` (setDialog):
        // its search bar is asked for, the keys follow once it has the keyboard.
        std::function<void(HWND dialog, unsigned vk, RequestId request)> typedInDialog;
        // Ctrl+V was taken in `view`: the Explorer tab, or the desktop's
        // window (Progman or WorkerW). On the hook's thread.
        std::function<void(HWND view)> pastedInto;
        // A key of 空格预览's: `root` the Explorer window or the desktop it
        // was typed in, `tab` the Explorer tab (null on the desktop); both
        // null for a key let go. On the hook's thread.
        std::function<void(spacepreview::Act act, HWND root, HWND tab, unsigned vk)> preview;
        // Space pressed while Explorer, Opus or the desktop was in front, and
        // not taken for a preview: privacy-safe reason for diagnostics (#831).
        // Repeats throttled on the hook's thread and in QuickLook.
        struct PreviewIgnored {
            const char* why = "";
            const char* surface = "";
            unsigned routed = 0;
            unsigned guiFlags = 0;
            unsigned modifiers = 0; // bit 0:Ctrl 1:Shift 2:Alt 3:Win 4:CapsLock 5:LBtn 6:RBtn 7:MBtn
            bool showing = false;
            bool sameRoot = false;
            std::wstring focusClass;
            std::wstring parentClass;
        };
        std::function<void(PreviewIgnored)> previewIgnored;
        // The keys held for the launcher, handed over (handOver): as
        // KeyRouter routes keys, in order. On the hook's thread.
        std::function<void(std::vector<KeyRouter::Key> keys)> handedOver;
    };

    TypeToSearch(Surfaces surfaces, Callbacks callbacks);
    ~TypeToSearch();

    TypeToSearch(const TypeToSearch&) = delete;
    TypeToSearch& operator=(const TypeToSearch&) = delete;

    Surfaces surfaces() const noexcept { return m_surfaces; }

    // The dialog whose file list takes typing (the one the search bar is under,
    // GitHub #686), or none. Any thread.
    void setDialog(HWND dialog) noexcept;

    // The launcher has the keyboard: the keys held back are typed into it.
    // `ready` false: it went before it was ready (hidden): the keys stay for
    // it, typed once it says so again (shown anew, asked for again from the
    // Start menu; searchtyping::delivery). Any thread.
    void deliver(bool ready = true);
    // The launcher is not coming (no folder there): the keys held back go on
    // to the window they were typed in. Any thread. `notFileList`: typed in
    // OneCommander, something other than a file list has its keyboard (in the
    // Start menu, a text box of its own); the keys after them go straight to
    // it until its focus moves.
    void giveBack(RequestId request = 0, bool notFileList = false);
    // The launcher is up, refused the front, its keys routed to it (App):
    // the keys held back go to it as they are (handedOver), and the hold
    // ends. Any thread.
    void handOver();
    // The windows of Win顺's that take their keys through a KeyRouter over the
    // program in front. While one does, the keys typed are all its: none
    // starts a hold, and Ctrl+V is not pasted as a file (but for the
    // clipboard's and the menu's own paste: input of Win顺's). Any thread.
    enum class Router : unsigned { Launcher = 1, Clipboard = 2, FolderMenu = 4 };
    void setRouted(Router router, bool routed) noexcept
    {
        const auto bit = static_cast<unsigned>(router);
        if (routed)
            m_routed.fetch_or(bit);
        else
            m_routed.fetch_and(~bit);
    }
    // How 空格预览 stands, as App tells: up or not, text picked in it, the
    // file still open in it, whether selectable text/Markdown is shown (#755),
    // whether the file list is single-column (#762), and whether the preview
    // can scroll/page or zoom (#795). The hook takes Space as showing it from
    // the press on, until told otherwise. Any thread.
    void setPreview(bool showing, bool textPicked, bool holdsFile, bool hasText = false, bool singleColumn = false,
        bool canScroll = false, bool canZoom = false) noexcept
    {
        m_previewState = (showing ? kPreviewShowing : 0u) | (textPicked ? kPreviewTextPicked : 0u)
            | (holdsFile ? kPreviewHoldsFile : 0u) | (hasText ? kPreviewHasText : 0u)
            | (singleColumn ? kPreviewSingleColumn : 0u) | (canScroll ? kPreviewCanScroll : 0u)
            | (canZoom ? kPreviewCanZoom : 0u);
    }
    // A delayed folder query belongs only to the hold that asked for it,
    // even after a timeout or a settings change made a new hook instance.
    bool pending(RequestId request) const noexcept { return request && m_pendingRequest.load() == request; }

    // The last hold, for the diagnostics of a handoff (App, GitHub #103): its
    // first key, when its keys were first typed again into the launcher and
    // how many presses that was. Never which keys. Any thread.
    struct Timing {
        std::chrono::steady_clock::time_point firstKey {};
        std::chrono::steady_clock::time_point sent {}; // epoch: not typed again (yet)
        int presses = 0;
    };
    Timing timing() const noexcept;
    // Re-read the foreground window on the hook's thread (e.g. when one of
    // Win顺's own windows leaves or enters the foreground without an external
    // EVENT_SYSTEM_FOREGROUND, GitHub #770). Any thread.
    void checkFront() noexcept;
    void checkSpace(HWND front, DWORD time) noexcept;
    // Raw Input saw Caps Lock let go, perhaps after a low-level hook missed it
    // (GitHub #875). Any thread.
    void capsLockReleased(DWORD time) noexcept;
    // Whether WH_KEYBOARD_LL is currently installed (diagnostics / tests).
    bool isHooked() const noexcept { return m_hooked.load(std::memory_order_acquire); }
    // Snapshot for summary.json (any thread, lock-free; no titles or paths).
    struct DiagnosticStatus {
        bool hooked = false;
        std::uint64_t hookEvents = 0;
        bool frontOurs = false;
        bool explorerFront = false;
        bool opusFront = false;
        bool paneFront = false;
        bool desktopFront = false;
        bool dialogFront = false;
        bool waitingBehind = false;
        unsigned routed = 0;
        unsigned previewState = 0;
    };
    DiagnosticStatus diagnosticStatus() const noexcept
    {
        return {
            .hooked = m_hooked.load(std::memory_order_acquire),
            .hookEvents = m_hookEvents.load(std::memory_order_relaxed),
            .frontOurs = m_diagFrontOurs.load(std::memory_order_relaxed),
            .explorerFront = m_diagExplorerFront.load(std::memory_order_relaxed),
            .opusFront = m_diagOpusFront.load(std::memory_order_relaxed),
            .paneFront = m_diagPaneFront.load(std::memory_order_relaxed),
            .desktopFront = m_diagDesktopFront.load(std::memory_order_relaxed),
            .dialogFront = m_diagDialogFront.load(std::memory_order_relaxed),
            .waitingBehind = m_diagBehind.load(std::memory_order_relaxed),
            .routed = m_routed.load(std::memory_order_relaxed),
            .previewState = m_previewState.load(std::memory_order_relaxed),
        };
    }

private:
    static LRESULT CALLBACK keyboardProc(int code, WPARAM wParam, LPARAM lParam);
    static void CALLBACK foregroundProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD);
    static void CALLBACK focusProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD); // OneCommander's
    static void CALLBACK ownFrontProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);
    bool handleKey(WPARAM message, const KBDLLHOOKSTRUCT& event); // true: taken
    bool startsHold(UINT vk, bool press);
    bool stillElsewhere(DWORD process); // keys were just given back there (m_elsewhereAt)
    void passedOn(WPARAM message, const KBDLLHOOKSTRUCT& event, bool delivered); // delivered: no hook after took it
    bool handlePaste(bool press); // V with Ctrl alone held, or let go; true: taken
    bool handlePreviewKey(UINT vk, bool press); // 空格预览's; true: taken
    void lookAtFront(); // at a key: another window in front than the one last seen, with no event to say so
    void spacePassed(HWND front, DWORD time);
    bool explorerFocused(HWND& tab) const; // the view of m_explorer's folder has the focus: its tab
    bool opusFocused(HWND& tab) const;
    bool paneFocused(); // its main window in front, no menu, not known to be typed in elsewhere
    bool dialogFocused(HWND& view) const; // m_dialog's file list has the focus: it
    void watchFocusProcess(DWORD process); // EVENT_OBJECT_FOCUS while OneCommander, Arke or an attached desktop is in front
    void watchOwnFront(bool on); // EVENT_OBJECT_HIDE/MINIMIZESTART while our window is in front with m_behind waiting (#770)
    void stopDialogCheck(); // cancel delayed #32770 shell-dialog recheck timer
    bool sourceFocused() const; // keys returned only to their original file display
    folderview::DesktopFocus desktopFocus(HWND& focusWindow); // m_desktop is in front and ready for desktop typing/paste
    void foregroundChanged(HWND window, HWND named); // window: in front now; named: the event's
    // What a window is for the keys typed over it: None when they do not
    // count (what for is not switched on, or Windows would not show them to us).
    enum class Place { None, Explorer, Opus, OneCommander, Arke, Desktop, AttachedDesktop, Dialog };
    Place placeOf(HWND window) const;
    static bool activeBehind(HWND window); // the active window of its thread (not in front: it comes silently)
    HWND openedBehind(HWND front) const; // one that came to wait behind another before the start, or none
    bool wantsHook() const; // something in front or waiting behind whose keys count, or keys are held
    void setHooked(bool hooked);
    bool installHook();
    searchtyping::Hold::Front front() const;
    void apply(searchtyping::Hold::Step step);
    void handOverHeld(); // handOver, on the hook's thread
    void restartTimer(UINT ms);
    void endHolding();

    const Surfaces m_surfaces;
    Callbacks m_callbacks;
    std::atomic<DWORD> m_threadId = 0;
    std::atomic<RequestId> m_pendingRequest = 0;
    std::atomic<unsigned> m_routed = 0; // Router bits
    std::atomic<HWND> m_dialogGiven = nullptr; // setDialog
    static constexpr unsigned kPreviewShowing = 1, kPreviewTextPicked = 2, kPreviewHoldsFile = 4, kPreviewHasText = 8,
                              kPreviewSingleColumn = 16, kPreviewCanScroll = 32, kPreviewCanZoom = 64;
    std::atomic<unsigned> m_previewState = 0; // setPreview
    // timing(): steady_clock ticks, written on the hook's thread.
    std::atomic<std::chrono::steady_clock::rep> m_firstKeyAt = 0;
    std::atomic<std::chrono::steady_clock::rep> m_sentAt = 0;
    std::atomic<int> m_sentPresses = 0;
    std::atomic<bool> m_hooked = false;
    std::atomic<std::uint64_t> m_hookEvents = 0;
    std::atomic<bool> m_diagFrontOurs = false;
    std::atomic<bool> m_diagExplorerFront = false;
    std::atomic<bool> m_diagOpusFront = false;
    std::atomic<bool> m_diagPaneFront = false;
    std::atomic<bool> m_diagDesktopFront = false;
    std::atomic<bool> m_diagDialogFront = false;
    std::atomic<bool> m_diagBehind = false;

    // The hook's thread only.
    HHOOK m_hook = nullptr;
    std::optional<DWORD> m_lastSpace;
    DWORD m_ignoreSince = 0;
    std::uint32_t m_reportedIgnoreMask = 0; // bit per why, for Callbacks::previewIgnored
    HWND m_front = nullptr; // the window in front as last seen (foregroundChanged), whose the state below is
    bool m_frontOurs = false; // m_front belongs to Win顺's own process (never keep WH_KEYBOARD_LL without RawInputAside, #770)
    // One whose keys count that may come to the front with no event
    // (searchtyping::waitingBehind): the hook stays while another process is in
    // front, and while ours is in front watchOwnFront/checkFront re-checks it.
    HWND m_behind = nullptr;
    HWINEVENTHOOK m_ownHideHook = nullptr;
    HWINEVENTHOOK m_ownMinHook = nullptr;
    UINT_PTR m_ownFrontCheckTimer = 0;
    int m_ownFrontCheckAttempts = 0;
    UINT_PTR m_dialogCheckTimer = 0;
    int m_dialogCheckAttempts = 0;
    bool m_startInFront = false;
    HWND m_explorer = nullptr; // the Explorer folder window in front, when typing there counts
    HWND m_opus = nullptr; // the Opus lister in front, while typing or Space there is wanted
    Pane m_pane = Pane::OneCommander;
    HWND m_paneWindow = nullptr; // OneCommander or Arke in front, if opted in
    DWORD m_focusProcess = 0; // process whose focus events m_focusHook watches (OneCommander, Arke or attached desktop)
    HWINEVENTHOOK m_focusHook = nullptr;
    unsigned m_focusMoves = 0; // its focus events so far
    unsigned m_focusMovesAtHold = 0; // ... when the hold began
    // Keys go straight to OneCommander, Arke / an attached desktop window (giveBack's
    // notFileList): while no focus event came since (m_focusMoves) and a key
    // came in the last 2 s.
    std::optional<unsigned> m_elsewhereAt;
    DWORD m_elsewhereKey = 0; // GetTickCount of the last key let through so
    HWND m_sourceWindow = nullptr; // the hold's originating folder window and focus
    HWND m_sourceFocus = nullptr;
    HWND m_desktop = nullptr; // the desktop host in front, when typing or pasting there counts
    HWND m_dialog = nullptr; // the dialog of m_dialogGiven, in front
    bool m_desktopAttached = false; // m_desktop itself is a third-party window anchored to Progman/WorkerW
    bool m_pasteTaken = false; // Ctrl+V taken, V not let go yet: its repeats and release are taken too
    spacepreview::Keys m_previewKeys;
    bool m_windowsSearch = false; // Left Alt in the Start menu: its own search this time
    bool m_capsLockHeld = false; // Caps Lock down, seen going by here: a chord, as CapsLock+ has it
    std::optional<DWORD> m_capsLockEventAt; // when it last went down or up here
    // The keys held back for the launcher (or the file display they were
    // typed in), the keys typed again, Shift, and how the hold ends.
    searchtyping::Hold m_hold;
    UINT_PTR m_timer = 0; // while holding: the hold's one (Step::timerMs)
    UINT_PTR m_frontTimer = 0; // ... waiting for Win顺 to be in front: looks again
    std::optional<KeyboardRawInputAside> m_rawInputAside; // while holding (GitHub #66)

    std::jthread m_thread; // last: joined before the members above go
};

// The launcher's window for a moment after the keys held for it went (App,
// for the diagnostics of a handoff, GitHub #103): when the first of them
// reached it and whether the input method took it (VK_PROCESSKEY), how many
// presses came, when the input method began a composition, when it showed or
// changed its candidates (one with a window of its own writes nothing into the
// field until a word is chosen), when the field first got a composition or
// text (App tells, from the field's events: Qt takes a key's WM_CHAR out of
// the queue itself, it never comes to the window), and when the first frame
// with that was on the screen. Times and counts alone, never which keys. A
// subclass of the window while it watches (GUI thread), beside
// shellcontext::watchKeys' own.
class LauncherKeysWatch {
public:
    using Clock = std::chrono::steady_clock;
    struct Seen {
        Clock::time_point key {}; // epoch: none came
        bool imeTook = false;
        int keys = 0;
        Clock::time_point composition {}; // WM_IME_STARTCOMPOSITION
        Clock::time_point candidates {}; // IMN_OPENCANDIDATE or IMN_CHANGECANDIDATE
        Clock::time_point preedit {}; // the field got a composition (fieldGot)
        Clock::time_point text {}; // ... text: a key's character, or the input method's committed
        Clock::time_point drawn {}; // the first frame drawn after either
    };

    LauncherKeysWatch() = default;
    ~LauncherKeysWatch() { stop(); }
    LauncherKeysWatch(const LauncherKeysWatch&) = delete;
    LauncherKeysWatch& operator=(const LauncherKeysWatch&) = delete;

    void start(HWND window);
    Seen stop(); // what it saw; the subclass goes
    bool watching() const noexcept { return m_window != nullptr; }
    void fieldGot(bool text); // the launcher's field got a composition (false) or text (true); GUI thread
    // The window's scene graph (render thread, Qt::DirectConnection): its
    // state synchronized for a frame, and that frame on the screen.
    void synchronized() noexcept;
    void frameSwapped() noexcept;

private:
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data);
    void changed(); // the field's text changed: its next frame is the one that shows it

    HWND m_window = nullptr;
    Seen m_seen;
    std::atomic<bool> m_changed = false; // GUI thread sets, render thread takes (synchronized)
    std::atomic<bool> m_inFrame = false; // ... the frame being drawn has it
    std::atomic<Clock::rep> m_drawn = 0;
};

// The input method the calling thread types with: its keyboard layout, and
// the text service's CLSID and name when one is on (TSF). For the
// diagnostics; nothing typed.
struct InputMethodInfo {
    std::uintptr_t layout = 0; // HKL
    std::wstring service; // "{...}", empty for a keyboard layout alone
    std::wstring name;
};
InputMethodInfo activeInputMethod();

bool isCloaked(HWND window); // DWM keeps it off the screen (cloaked by us, or by the shell)

} // namespace ws
