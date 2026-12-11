#pragma once

#include "OwnInput.h" // kOwnInput: the paste keys, KeyRouter's masking key

#include <QJsonObject>
#include <QString>
#include <qnamespace.h>

#include <windows.h>

#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <functional>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ws {

// The clipboard window over another program, the way Windows' own Win+V
// panel is: that program keeps the foreground and its text field the
// keyboard, so whatever closes when it loses the focus stays open (VS Code's
// command palette, a browser's address bar suggestions, an autocomplete
// list, an input method's composition), and the paste lands where the caret
// still is. The window is shown without being activated (WindowFrame::
// setNoActivate); the keys it uses are taken from the keyboard here, before
// that program sees them, and handed to it.
//
// A low-level keyboard hook, which every key press in the system waits on:
// it lives only while the window is up, on a thread of its own, and decides
// at once from the key alone. It takes only what the window acts on (typing
// for its search, arrows, Enter, Esc, Tab, Delete, Alt+1…9, Alt+P, the Ctrl
// keys of a text field and of the list; Ctrl+1…9 in their place when the
// settings say so) and passes on the rest: Win
// combinations, Alt+Tab, media keys, F keys, other programs' hotkeys. Keys
// pressed before it started are left alone up to their release. The number
// keys are the window's even when another program holds them as global
// hotkeys (PixPin's Ctrl+1…, GitHub #175): Windows hands those over only
// after the hooks. Win顺's own shortcuts among them stay what they are.
//
// Installed when the window shows, it is the newest hook, called before
// those of a key remapper (AutoHotkey, PowerToys): a key it wants goes to
// them first, and is taken only if none of them took it. Their replacement
// keys come back as keys of their own (GitHub #9).
//
// Shift, Ctrl and Alt are passed on too (Alt+Tab, other programs' hotkeys,
// a Ctrl+click on the window need them), and seen here: the program must
// not take them for pressed alone. Alt alone opens the menu bar (VS Code's
// takes the focus from the command palette), Shift alone switches a Chinese
// input method between Chinese and English. So while one is held, a key
// taken is replaced by one that means nothing (vkE8, as AutoHotkey masks
// the Start menu). Shift and Alt presses are also masked (kOwnMask); their
// original releases always pass through. A double Ctrl or Alt stays one.
//
// No input method composes the keys taken: they reach the window without
// one, and its search finds Chinese by the pinyin typed. A Shift pressed
// and let go alone is still meant for one (Chinese input methods switch to
// Chinese on it): its release goes on masked all the same, and the
// clipboard is told (shiftTapped), which says that pinyin will do (App).
// It never takes the focus for one: what closes without it would close.
//
// Clicks are not taken (the window does not activate on them); a button
// pressed outside Win顺's windows, or another window coming to the front,
// tells the window to go, as a menu would. A window that came to the front
// unannounced (before the router listened, or with its event lost) is told
// of as soon as the router starts, or at the next key it lets go by.
//
// Hooks that are no longer called (Windows may take out one that answers
// late, without telling) leave every key to the program, typing and the
// window's own keys alike (GitHub #86): the router notices by the input
// going on past the hooks' last call, and puts new ones in. One late answer
// costs that key only: its press is the program's by then, and so is its
// release.
//
// Done (drain), it takes no more keys, but stays until the keys it took are
// let go: their releases are its too (Enter pasted, Esc closed), and would
// reach the program alone otherwise.
class KeyRouter {
public:
    struct Key {
        int key = 0; // Qt::Key
        // Held before the key, as QKeyEvent wants them: its modifiers() then
        // counts a modifier's own press in and its release out.
        Qt::KeyboardModifiers modifiers;
        QString text; // typed, for a text field
        quint32 vk = 0;
        quint32 scanCode = 0;
        bool press = true;
        bool autoRepeat = false;
    };
    struct Callbacks {
        std::function<void(const Key&)> key; // taken, or Shift, Ctrl or Alt (seen, passed on)
        std::function<void(HWND)> clickedAway; // a mouse button pressed outside Win顺's windows (on that one)
        std::function<void(HWND)> foregroundChanged; // the top-level window now in front
        std::function<void()> drained; // after drain(): the keys it took are all let go
        // Shift pressed with nothing else held and let go with no other key
        // or click between, as a Chinese input method is switched; told
        // once its release has gone on masked (Policy::Clipboard).
        std::function<void()> shiftTapped;
    };

    struct Chord {
        UINT vk = 0;
        Qt::KeyboardModifiers modifiers;
        bool operator==(const Chord&) const = default;
    };

    // Which keys it takes: the clipboard's (above), or a menu's (the folder
    // menu, GitHub #22): arrows, Home, End, Page Up and Down, Enter, Esc and
    // what types a character, without Ctrl or Alt.
    enum class Policy { Clipboard, Menu };
    static bool wantsKey(const Key& key, Qt::KeyboardModifier numberKeys = Qt::AltModifier, Policy policy = Policy::Clipboard,
        const std::vector<Chord>* customChords = nullptr, Qt::KeyboardModifiers holdModifiers = Qt::NoModifier);
    // The clipboard's hotkey is held with these modifiers (none: not held):
    // a digit with them, Shift or not, is the window's too, a row's number
    // whatever the number keys are (hotkeysteps::heldNumberChord, GitHub
    // #539). From the GUI thread; takes effect with the next key.
    void setHoldModifiers(Qt::KeyboardModifiers modifiers) { m_holdModifiers = modifiers.toInt(); }

    // Keys are taken while `target` (top level) is in front and `window` is
    // shown. The callbacks run on the router's thread: post to the GUI thread.
    // `numberKeys`: the modifier that pastes a row with a digit (Alt, Ctrl,
    // or none: Settings::clipboardNumberKeys); `ownDigits`: 1 << n for each
    // digit n whose chord with it is one of Win顺's own shortcuts.
    KeyRouter(HWND target, HWND window, Callbacks callbacks, Qt::KeyboardModifier numberKeys = Qt::AltModifier,
        unsigned ownDigits = 0, Policy policy = Policy::Clipboard, std::optional<std::vector<Chord>> customChords = std::nullopt);
    ~KeyRouter();

    KeyRouter(const KeyRouter&) = delete;
    KeyRouter& operator=(const KeyRouter&) = delete;

    bool isActive() const noexcept { return m_active.load(); }
    // True once the hook thread has unhooked everything and exited its loop, so
    // destroying this router joins an exiting thread without blocking on hooks.
    bool isFinished() const noexcept { return m_finished.load(std::memory_order_acquire); }
    // Approximate session totals, readable from the GUI thread. No keys,
    // text, window titles or identifiers; never writes logs from a hook.
    QJsonObject diagnosticStatus() const;
    // Keys other than modifiers pressed since it started, taken or not (a
    // held key's repeats too). Any thread.
    quint64 keyPresses() const noexcept { return m_counts[Presses].load(std::memory_order_relaxed); }
    // Puts the hooks in again, without activating the window: a click in
    // the search field asks for it. Hooks Windows took out after a late
    // answer come back on their own (hooks_recovered counts them), within
    // a second of the next key.
    void refresh();
    // No more keys taken, no more callbacks but `drained`. Mouse and foreground
    // hooks come off at once; the keyboard hook stays until every taken key is
    // let go (or `cap` elapses), then comes off and the hook thread exits
    // before `drained` is called.
    void drain(std::chrono::milliseconds cap = std::chrono::seconds(2));
    // Takes the hooks out with nothing said, as Windows may a late one.
    void loseHooksForTest();

private:
    static LRESULT CALLBACK keyboardProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK mouseProc(int code, WPARAM wParam, LPARAM lParam);
    static void CALLBACK foregroundProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child,
                                        DWORD thread, DWORD time);
    LRESULT handleKey(int code, WPARAM message, LPARAM lParam); // the hook's answer: nonzero, taken
    void handleModifier(bool press, const KBDLLHOOKSTRUCT& event);
    void handleMouse(WPARAM message, const MSLLHOOKSTRUCT& event);
    // Whether `front`, the window Windows has in front, is the target or a
    // part of it. The owner names its target one of two ways: the top-level
    // window (GA_ROOT: the clipboard, the launcher) or the window as one of
    // its own (folderview::frameOf: the folder menu). They differ for a
    // window given a parent and left without WS_CHILD (a desktop organiser's
    // over the desktop, File Explorer's in a Clover tab): either one counts.
    bool isTargets(HWND front) const;
    enum class Availability { Ready, OtherForeground, Hidden, Hung };
    Availability availability() const;
    bool taking() const { return availability() == Availability::Ready; }
    enum Counter : std::size_t {
        Presses, Routed, OtherForeground, Hidden, Hung, WinHeld, AlreadyHeld,
        NotWanted, GlobalHotkey, OtherHook, Refreshes, RefreshFailed, Recovered, ForegroundMissed, LateAnswers, CounterCount
    };
    void count(Counter counter) { m_counts[counter].fetch_add(1, std::memory_order_relaxed); }
    void unhookPassive(); // router thread: mouse, foreground, recovery timer
    void unhookAll(); // router thread: passive hooks + keyboard
    void stopNow(); // router thread: unhook everything and leave the loop
    void onDrainingInHook(); // router thread: shed unused hooks while draining
    void checkDrained();
    bool hooksDropped(); // router thread
    void tellOtherForeground(bool starting); // router thread
    Key translate(const KBDLLHOOKSTRUCT& event, bool press, bool autoRepeat) const;
    bool heldAsHotkey(const Key& key); // router thread

    const HWND m_target;
    const HWND m_window;
    const Qt::KeyboardModifier m_numberKeys;
    const unsigned m_ownDigits;
    const Policy m_policy;
    const std::optional<std::vector<Chord>> m_customChords;
    const DWORD m_process;
    DWORD m_windowProcess = 0;
    Callbacks m_callbacks;
    std::bitset<256> m_taken; // keys held whose press was taken; only touched on the router thread
    std::unordered_map<UINT, bool> m_hotkeys; // heldAsHotkey's answers by chord; router thread
    HWND m_toldFront = nullptr; // the window in front last said by tellOtherForeground; router thread
    DWORD m_calledAt = 0; // GetTickCount as a hook was last called or answered; router thread
    UINT m_lonelyShift = 0; // the Shift down with nothing else so far (its key), else 0; router thread
    HHOOK m_keyboard = nullptr; // router thread only
    HHOOK m_mouse = nullptr; // router thread only
    HWINEVENTHOOK m_foreground = nullptr; // router thread only
    UINT_PTR m_watch = 0; // router thread only
    UINT_PTR m_drainCap = 0; // router thread only: caps how long drain waits for held keys
    bool m_stopping = false; // router thread only
    std::atomic<int> m_holdModifiers {0}; // Qt::KeyboardModifiers of the hotkey held (setHoldModifiers)
    std::atomic<bool> m_draining {false}; // takes effect at once, from the GUI thread
    std::atomic<bool> m_quit {false}; // destructor in progress: leave the loop without firing `drained`
    std::atomic<bool> m_finished {false}; // hook thread has unhooked everything and left its loop
    std::atomic<bool> m_drainedTold {false};
    std::atomic<DWORD> m_threadId {0};
    std::atomic<bool> m_active {false};
    std::array<std::atomic<quint64>, CounterCount> m_counts {};
    const char* m_setupStep = "ready"; // written before the constructor's ready latch
    DWORD m_setupError = 0;
    std::atomic<DWORD> m_refreshError {0};
    std::atomic<DWORD> m_refreshUnhookError {0};
    std::jthread m_thread;
};

} // namespace ws
