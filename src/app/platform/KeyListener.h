#pragma once

#include "DoubleClickDetector.h"
#include "DoubleTapDetector.h"
#include "HotkeyPresses.h"
#include "KeyPresses.h"
#include "TapTeller.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace ws {

// Whether a window of class `name` lists files, so that a press on it may
// become a drag of them: File Explorer's view and the file dialogs'
// (DirectUIHWND), the desktop and older lists (SysListView32), folder trees,
// Total Commander's panels (64 and 32 bit), Directory Opus's file displays.
// Held there, the drop pie's key is the pie's before the pointer has moved.
// Programs that draw everything in one window (OneCommander, Files) cannot be
// told this way: there the key works once the drag has begun.
bool listsFilesClass(std::wstring_view name) noexcept;

// The middle button while a file is held (GitHub #723): the drop pie's, for
// keyboards whose key under Esc takes Fn, and taken from the program, which
// would end its drag on it. `wanted` while a file is held; a press taken has
// its release taken too, whenever it comes.
struct MiddleTake {
    bool wanted = false;
    bool taken = false;

    // Whether to swallow the mouse `message`: `primaryHeld` as the button that
    // holds the file is down, `own` for input of Win顺's (a click put back).
    bool take(UINT message, bool primaryHeld, bool own) noexcept
    {
        if (own)
            return false;
        if (message == WM_MBUTTONDOWN && wanted && primaryHeld)
            return taken = true;
        if (message == WM_MBUTTONUP && taken) {
            taken = false;
            return true;
        }
        return false;
    }
};

// Global "double-tap Ctrl" (or Alt, or Shift) detection through Raw Input. The mouse is
// listened to as well, from a press of the key until a second tap can no
// longer follow: a key held for a click, a drag or the wheel is not a tap.
//
// Key presses reach a hidden window on its own thread as WM_INPUT messages,
// after the fact. Unlike a low-level keyboard hook, which every key press in
// the system waits on, this never slows anyone's typing, and Windows cannot
// quietly drop it the way it drops a hook that answers too slowly.
//
// With `doubleClicks`, the mouse is listened to all the time, for double
// clicks of the left button (the folder menu, GitHub #22). Windows keeps one
// mouse registration per process: this is the only one, or the next Ctrl
// press here would replace another's and take it away again. Likewise with
// `dragMenu` (the drop pie), which follows the pointer while the primary
// button is held.
class KeyListener {
public:
    struct Tap {
        // Who told of it: this process's own Raw Input; the service's
        // UIAccess listener; or this process's own, standing in for that
        // listener's word of the same tap, which was late (kBackupMs;
        // GitHub #111).
        enum class From : std::uint8_t { Own, Helper, OwnBackup };
        std::string sent;
        std::uint32_t key = 0; // VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU, VK_LSHIFT or VK_RSHIFT
        std::uint32_t time = 0; // the second release, on the input's clock, shared by both listeners
        // The first press, where it began (the same clock): pressed again or
        // not goes by it (seenBy, GitHub #111). None from a UIAccess listener
        // from before it (keyproto::tapTimes) with no word of this process's
        // own to take it from.
        std::optional<std::uint32_t> firstPress;
        From from = From::Own;
        std::uint32_t toldAt = 0; // the same clock as it was told (deliver): how late its listener was
        // Its first press held up by a program's slow hook: how long it
        // seemed (DoubleTapDetector::queuedMs, GitHub #111); else 0.
        std::uint32_t queuedMs = 0;
        // The last keys this process saw as it was told, oldest first, for
        // the diagnostics journal: "LAlt↓ +0, key↑ +31, LAlt↑ +47…"
        // (modifiers by name, any other only as "key"). A double tap that
        // should not have been one is read from it (GitHub #606).
        std::string keys;
    };
    // For the diagnostics journal (GitHub #111: "double Ctrl sometimes does
    // nothing"): a double tap of the key set that came to nothing. A near
    // miss (DoubleTapDetector::MissReason, with its `ms`); a word of a tap
    // dropped as too old, by either listener (TapTeller; `ms`: how old); the
    // UIAccess listener's dropped while the keyboard's Raw Input was set
    // aside (a shortcut being recorded, keys held for the launcher); a
    // double Alt during which another window came to the front (Switched;
    // `ms`: how long before its second release). Never one told after all,
    // by either listener.
    struct Note {
        enum class Kind : std::uint8_t { NearMiss, Late, SetAside, Switched };
        Kind kind = Kind::NearMiss;
        std::uint32_t key = 0; // as Tap::key
        DoubleTapDetector::MissReason miss = DoubleTapDetector::MissReason::None;
        std::uint32_t ms = 0;
        DoubleTapDetector::Cause by = DoubleTapDetector::Cause::None; // what spoiled it (never which key)
    };
    struct Callbacks {
        // None: keyboards not listened to. A double Ctrl, Alt or Shift
        // (setKeys; the name is from before Alt). `sent` describes the last keys when
        // a program made some of the taps (SendInput), for the log: which
        // modifier keys, how far apart; empty otherwise.
        std::function<void(const Tap&)> doubleCtrl;
        // A physical Space that reached Raw Input, after the keyboard hooks.
        // Observes an existing registration only. Never asks for one.
        std::function<void(HWND, DWORD)> spacePassed;
        // Caps Lock let go, as Raw Input saw it after the keyboard hooks, with
        // the event's time. A typing hook that missed the release clears its
        // chord state from this (GitHub #875). Unlike spacePassed, this asks
        // for a keyboard registration when none is active.
        std::function<void(DWORD)> capsLockReleased;
        // With doubleCtrl: whether Windows keeps the keys pressed in
        // `window` from this process's Raw Input (a window run as
        // administrator, this process with normal rights:
        // integrity::higherThanOurs). Asked as a window comes to the front,
        // on the listener thread. None: every window's keys are seen (the
        // service's UIAccess listener).
        std::function<bool(HWND window)> keysUnseenIn;
        // With doubleCtrl: whether `window`, the one in front, must not take
        // a lone Alt (loneAltTakesKeyboard). Asked on the listener thread as
        // an Alt whose double tap counts goes down by itself; true: a key
        // that means nothing is sent while it is held. None: every program
        // gets its Alt as pressed (the service's listener).
        std::function<bool(HWND window)> keepLoneAltFrom;
        // A double click with no other button or modifier held: the window
        // under the pointer and where (physical pixels). None: the mouse only
        // around a press of the key.
        std::function<void(HWND window, POINT pt)> doubleClick;
        std::function<void(HWND window, POINT pt)> middleClick; // opt-in blank-space menu; observed, never swallowed
        // Recording's optional click feedback. It observes presses on this
        // same Raw Input registration, including a touchpad's short taps.
        std::function<void(POINT pt, bool secondary, std::uint32_t time)> mousePress;
        // The key under Esc pressed (` on most layouts, · in a Chinese input
        // method) with a file held or dragged, once an OLE drag is under way
        // (told by its source thread's capture window; a file held still,
        // the drag is begun for it): where the pointer is (physical pixels),
        // the source's capture window and process. With it the mouse is
        // listened to all the time, as for doubleClick, and keyboards too;
        // from a press on a list of files or a drag's start until the button
        // is let go, the key is this listener's hotkey, so nothing types it.
        std::function<void(POINT pt, HWND captureWindow, DWORD sourcePid)> dragMenu;
        // The primary button let go (with dragMenu): the drag is over.
        std::function<void()> leftButtonUp;
        // With dragMenu: Tab (back: Shift+Tab, with or without Ctrl, which is
        // held to copy) pressed while the pie holds them (holdDragPages). On
        // the listener thread.
        std::function<void(bool back)> dragMenuPage;
        // With dragMenu: the key's plain hotkey refused (its virtual key and
        // Windows' error; ERROR_HOTKEY_ALREADY_REGISTERED: another program
        // has it, and it alone hears the key then). Once per listener, on
        // the listener thread (GitHub #150).
        std::function<void(unsigned vk, unsigned long error)> dragKeyRefused;
        // Lines for the log (on the listener thread): that double Alt over
        // administrator windows needs the service updated, once; with
        // WINSHUN_KEYLOG=1 also every key event and what came of it, the
        // modifiers by name, any other key only as "key".
        std::function<void(const std::string&)> log;
        // What came to nothing (Note), on the listener thread; as often as
        // the user presses keys: the receiver keeps count.
        std::function<void(const Note&)> note;
        // A hotkey of the UI's with no modifier (F1, PrintScreen), pressed
        // over a window run as administrator: the service's UIAccess listener
        // held it back from that window and tells of it (keyproto::kHotkey,
        // GitHub #243; the UI's own RegisterHotKey does not fire there). Its
        // virtual key, and whether a program sent it. On the listener thread.
        std::function<void(std::uint32_t vk, bool sent)> plainHotkey;
    };

    // Whose double taps count: the keys set (the search's and the
    // clipboard's own), or all for the UIAccess listener, whose GUI keeps
    // the ones set. Other: the one without a pair (setOtherKey), which that
    // listener does not tell of: this process's own Raw Input alone does.
    enum class Keys : std::uint8_t { None = 0, Ctrl = 1, Alt = 2, Shift = 4, All = 7, Other = 8 };
    friend constexpr Keys operator|(Keys a, Keys b) noexcept
    {
        return static_cast<Keys>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
    }

    // The callbacks run on the listener thread: post to the GUI thread from them.
    explicit KeyListener(Callbacks callbacks);
    ~KeyListener();

    KeyListener(const KeyListener&) = delete;
    KeyListener& operator=(const KeyListener&) = delete;

    bool isActive() const noexcept { return m_active.load(); }
    HWND window() const noexcept { return m_window.load(); }
    void setServiceProcess(DWORD pid) noexcept { m_servicePid = pid; }
    bool serviceActive() const noexcept;
    // The service's UIAccess listener tells of the double taps of the key
    // set, so they are heard over administrator windows too; from any thread.
    bool serviceTells() const noexcept;

    // Whether the folder menu is up (from any thread): a double click whose
    // first press closed it is not reported (DoubleClickDetector).
    void setMenuOpen(bool open) noexcept { m_menuOpen = open; }

    // The drop pie's page keys: while `on` (the pie is up with more than one
    // page) Tab and Shift+Tab are this listener's hotkeys, so the drag's
    // source and the program in front never see them; let go when it is off.
    // Registered on the listener's own thread (a hotkey belongs to the thread
    // of its window), so this only asks. From any thread.
    void holdDragPages(bool on);

    // Which keys' double taps count, and which of a key's two (from any
    // thread); the next press goes by them. `side` is for the pairs `of`;
    // the others keep theirs.
    void setKeys(Keys keys) noexcept { m_keys = keys; }
    void setOtherKey(std::uint32_t vk) noexcept { m_other = vk; }
    void setSide(DoubleTapDetector::Side side, Keys of = Keys::All) noexcept
    {
        for (std::size_t pair = 0; pair < m_sides.size(); ++pair) {
            if (static_cast<std::uint8_t>(of) & (1u << pair))
                m_sides[pair] = side;
        }
    }

    // The last press of a key other than a modifier at or before `time` (the
    // input's clock), as this process's Raw Input saw it: a key's first, not
    // its repeats (KeyPresses). When only, never which key: nothing typed is
    // kept. None if older than KeyPresses::kKeptMs before the newest, or not
    // seen (an administrator's window in front: UIPI). From any thread. For
    // PointerWatch: whether Windows hid the pointer for typing (GameGuard).
    std::optional<std::uint32_t> keyDownAtOrBefore(std::uint32_t time) const;

    // A key a low-level hook of this process let go on, while the keyboard's
    // Raw Input is set aside for it (KeyboardRawInputAside): handed to the
    // listener whose registration that is, as its Raw Input would have heard
    // it (numberkeys::Hook, which lives as long as a window of Win顺's is in
    // front). Nothing otherwise. On the hook's thread, at once.
    static void hookedKey(const KBDLLHOOKSTRUCT& event);

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void CALLBACK onForeground(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child,
        DWORD thread, DWORD time);
    void onInput(HRAWINPUT input);
    void onKeyboard(const RAWKEYBOARD& key, bool device, std::uint32_t time, std::uint32_t late = 0);
    void maskLoneAlt(std::uint32_t vk, bool up, ULONG extra); // Callbacks::keepLoneAltFrom
    void onServiceTap(std::uint32_t key, std::uint32_t time, std::uint32_t span, bool sent);
    void holdBackup(Tap tap);
    void onBackupTimer();
    bool quietSince(std::uint32_t time) const;
    void dropped(const Note& note, std::uint32_t time);
    void note(const Note& note) const;
    void onMouse(const RAWMOUSE& mouse);
    void onDrag(const RAWMOUSE& mouse);
    void onDragKey(const RAWKEYBOARD& key);
    void onDragKeyPressed(bool middle = false); // the key, or the middle button
    static LRESULT CALLBACK mouseHook(int code, WPARAM wParam, LPARAM lParam); // m_middleHook
    void guardMiddle(bool on);
    void replayMiddle();
    // The window holding the mouse for an OLE drag, and its process; none
    // when no drag is under way.
    struct DragSource {
        HWND capture = nullptr;
        DWORD pid = 0;
    };
    DragSource oleDrag() const;
    void guardDragKey(bool on);
    void guardDragPages(bool on);
    void startDrag();
    void onStartDragTimer();
    void endStartDrag(); // the timer and the cover, if a drag is being started
    void replayDragKey();
    void listenToMouse(bool on);
    bool registerKeyboard(HWND window);
    void removeKeyboard(HWND window);
    bool mouseWanted() const noexcept { return m_callbacks.doubleClick || m_callbacks.middleClick || m_callbacks.dragMenu || m_callbacks.mousePress; }
    bool keyboardWanted() const noexcept
    {
        return m_callbacks.doubleCtrl || m_callbacks.dragMenu || m_callbacks.capsLockReleased;
    }
    void followService();
    void frontChanged(HWND front);
    bool keyHeld() const;
    bool wanted(std::uint32_t key) const noexcept;
    DoubleTapDetector::Side sideOf(DoubleTapDetector::Key key) const noexcept;
    std::string sentTrace(DoubleTapDetector::Key key) const;
    std::string recentTrace() const;
    void deliver(Tap tap);
    void log(const std::string& line) const;

    // The last keys, for sentTrace: modifiers by name, any other only as
    // "a key" (nothing typed is kept).
    struct Recent {
        std::uint8_t key = 0; // 0 none, else an index into the names
        bool up = false;
        bool sent = false; // no device: SendInput
        std::uint32_t time = 0;
    };

    Callbacks m_callbacks;
    // Ctrl's, Alt's, Shift's, the other key's; only touched on the listener thread
    std::array<DoubleTapDetector, 4> m_detectors;
    DoubleClickDetector m_clicks; // likewise
    // The primary button held, and whether the pointer has left the drag
    // rectangle round the press (a drag has begun); listener thread only.
    bool m_pressed = false;
    bool m_dragging = false;
    SIZE m_dragRect {4, 4}; // SM_CXDRAG, SM_CYDRAG at the monitor pressed on
    POINT m_pressedAt {}; // where the primary button went down (physical pixels)
    bool m_dragKeyDown = false; // the drop pie's key, listener thread only: its repeats are not presses
    HotkeyPresses m_dragKeyPresses; // ... nor those of its hotkeys; likewise
    bool m_dragFound = false; // an OLE drag seen while the button is held; listener thread only
    std::uint32_t m_dragLooked = 0; // when it was last looked for (message time)
    bool m_dragKeyGuarded = false; // the drop pie's key held back from the drag's source
    // The middle button with it (guardMiddle): a low-level hook on this thread
    // while a file is held, and whether the drag being started is for it.
    MiddleTake m_middle;
    HHOOK m_middleHook = nullptr;
    bool m_startedByMiddle = false;
    bool m_dragConflictLogged = false; // at most one hotkey-conflict note per primary-button press
    bool m_dragKeyRefusedTold = false; // dragKeyRefused, once
    bool m_dragPagesGuarded = false; // the pie's Tab and Shift+Tab are hotkeys of this window; listener thread only
    bool m_dragPagesRefusedLogged = false; // at most one line in the log for a refused page key
    // The key pressed on a file still held, not dragged yet: the drag being
    // started for it (startDrag). Listener thread only.
    bool m_starting = false;
    int m_startTicks = 0;
    POINT m_startFrom {};
    POINT m_startTo {}; // where the pointer was taken for it
    // The window pressed on, and whether it is Arke's, whose drag is no
    // Windows drag inside it; the window put over the pointer to make it one.
    HWND m_pressedWindow = nullptr;
    bool m_pressedInArke = false;
    HWND m_cover = nullptr;
    bool m_mouseOn = false; // listener thread only
    std::array<Recent, 10> m_recent {}; // listener thread only; a ring
    std::size_t m_recentNext = 0;
    std::atomic<bool> m_menuOpen {false};
    std::atomic<Keys> m_keys {Keys::Ctrl};
    std::array<std::atomic<DoubleTapDetector::Side>, 3> m_sides {}; // Ctrl's, Alt's, Shift's: Both to begin with
    std::atomic<std::uint32_t> m_other {0};
    std::atomic<HWND> m_window {nullptr};
    std::atomic<bool> m_active {false};
    std::atomic<DWORD> m_servicePid {0};
    std::atomic<DWORD> m_readyPid {0};
    std::atomic<LPARAM> m_serviceReports {0}; // the taps it tells of besides Ctrl's (keyproto::kReportsAlt, kReportsShift)
    std::atomic<ULONGLONG> m_heartbeat {0};
    bool m_usingService = false; // listener thread only
    bool m_keyLog = false; // WINSHUN_KEYLOG=1
    bool m_oldServiceLogged = false; // listener thread only
    std::array<bool, 2> m_altDown {}; // the left and the right Alt, so a repeat is no new press; listener thread only
    TapTeller m_teller; // which taps are told; listener thread only
    // While the UIAccess listener tells of the taps, this process's own word
    // of one, until that listener's word of it comes or kBackupMs pass
    // (holdBackup). Listener thread only.
    std::optional<Tap> m_backup;
    // When a window last came to the front (EVENT_SYSTEM_FOREGROUND, the
    // input's clock), for a word that came late (quietSince) and for a
    // double Alt that switched windows (switchedSince). Listener thread only.
    HWINEVENTHOOK m_foregroundHook = nullptr;
    std::uint32_t m_foregroundAt = 0;
    // The window in front is one whose keys this process is not given
    // (Callbacks::keysUnseenIn): what comes of the keyboard meanwhile is no
    // tap (frontChanged, GitHub #606). Listener thread only.
    bool m_frontUnseen = false;
    // The presses of keys other than the modifiers (keyDownAtOrBefore).
    mutable std::mutex m_pressesMutex;
    KeyPresses m_presses; // guarded by m_pressesMutex
    std::jthread m_thread;
};

// The process's Raw Input registration for keyboards (KeyListener's), if any:
// Windows keeps one per process. `error`: Windows could not say
// (GetLastError), which is not the same as none.
struct KeyboardRawInput {
    std::optional<RAWINPUTDEVICE> registration;
    DWORD error = 0;
};
KeyboardRawInput keyboardRawInput();

// ... set aside while one of these lives. While a process takes the
// keyboard's Raw Input, Windows calls no low-level keyboard hook of that
// process's first in line with one of its windows in front, nor any hook
// after it (docs/pitfalls.md). A hook of Win顺's that must see the keys typed
// into its own windows holds one meanwhile, made before the hook and gone
// after it: ShortcutCapture's while it records, TypeToSearch's while it holds
// keys for the launcher (GitHub #66). The two can overlap (a shortcut
// recorded while a hold is still on), on their own threads: the set-aside is
// shared and counted (searchtyping::RawInputAside). The first takes the
// registration away, the last puts it back, as KeyListener has it then (it
// may register or remove its window meanwhile), and one Windows refuses is
// tried again by the next. `log`: the set-aside and its return (warning
// false), and what Windows refused or could not say (true); on the holder's
// thread, from inside its hook for TypeToSearch's.
class KeyboardRawInputAside {
public:
    using Log = void (*)(bool warning, const std::string& line);

    explicit KeyboardRawInputAside(Log log = nullptr);
    ~KeyboardRawInputAside();

    KeyboardRawInputAside(const KeyboardRawInputAside&) = delete;
    KeyboardRawInputAside& operator=(const KeyboardRawInputAside&) = delete;

private:
    Log m_log;
};

} // namespace ws
