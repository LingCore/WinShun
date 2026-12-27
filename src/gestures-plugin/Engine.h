// The working part of the winshun.gestures plugin: a low-level mouse hook
// on a thread of its own that takes the right button over (Gesture.h reads
// the drag) and watches the screen's corners and edges, and the window
// thread that draws the trail and does what the rules say.
//
// A press of the right button is held back. Let go without moving: the
// press and the release are sent again, so the program gets its plain right
// click. Moved a few pixels: a gesture, drawn while it goes on, done when
// the button is let go (Esc or the left button first: nothing). The wheel
// turned meanwhile: the wheel's rule, once a notch, and nothing on release.
// Held still a moment: the press is sent after all and the rest goes
// through, so a drag with the right button still works (hold, then drag).
// Never taken: a window of an administrator's program (Windows would drop
// the click sent again, UIPI; while one is in front the hook sees nothing
// anyway), a program in the exclusions, a full-screen window unless asked,
// a press with Win held, one with Ctrl, Alt or Shift held unless a gesture
// is set for those keys there ("shift:DR"; it then acts once they are let
// go), touch and pen, and input other programs send.
//
// The rules' shortcuts ("key:Ctrl+Alt+T") are hotkeys of the window thread
// (RegisterHotKey): pressed, the rule acts on the window in front, at the
// pointer, with the words selected there; let go while paused and while the
// settings window records a key.
#pragma once

#include "Brightness.h"
#include "Cards.h"
#include "BlackScreen.h"
#include "EdgeMark.h"
#include "Gesture.h"
#include "Look.h"
#include "Selection.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace gestures {

// Pass a gesture's foreground permission to the process performing its action.
bool allowForeground(DWORD process);

// What a translation came back as (the host's translate_text).
struct Translation {
    enum class State { Ok, NoService, NoPlugin, Failed };
    State state = State::Failed;
    std::wstring text; // Ok: the translation; Failed: why; NoService: what to set, when said
    // Ok: what the translator's dictionary says of the words (a line each, the
    // word and its reading first), when it knows them (GitHub #731).
    std::wstring dictionary;
};

// What the engine asks of Win顺. Called on the window thread, except where
// it says so; those that wait for Win顺 are given a thread of their own.
struct EngineOptions {
    std::function<void(const std::string&)> log;
    std::function<void()> showSearch; // Win顺's search box, shown or hidden
    std::function<void(const std::wstring& target)> open;
    // A command line run by Win顺 as the Run box runs it, with the user's
    // normal rights; `words` go where the line has {query}.
    std::function<void(const std::wstring& line, const std::wstring& words, bool hidden, bool admin)> run;
    // 截图, 贴图, 识别文字: a function of the screenshot plugin (screenshotItem),
    // started by Win顺.
    std::function<void(const std::string& item)> screenshot;
    std::function<void(const std::wstring& words)> findInWinShun; // the search box with these words
    std::function<void(const std::wstring& words)> webSearch; // Win顺's web search
    // On a thread of its own; `done` may be called on any thread.
    std::function<void(const std::wstring& words, std::function<void(Translation)> done)> translate;
    std::function<void()> translateSetup; // the translate plugin's card, or the library's entry
    std::function<void(const std::wstring& words)> copy;
    // The words selected in `root` when it is the window in front, asked of
    // Win顺 (SelectionReader); on the reader's thread, waiting for the answer.
    // `copy`: Win顺 may press Ctrl+C there and put the clipboard back (an
    // action on the words about to be done, never while a gesture is drawn).
    std::function<Selected(HWND root, bool copy)> selectedText;
    // The shortcuts of the rules were registered (on the window thread):
    // those another program holds, as the rules write them ("key:Ctrl+Alt+T").
    std::function<void(const std::vector<std::string>& taken)> shortcutsRegistered;
    // "shutdown", "restart", "sleep": done by Win顺 (this plugin has no right
    // to). On a thread of its own; the error's words, empty when done.
    std::function<std::wstring(const std::string& what)> power;
    // 这个程序里不用手势: the new list of programs left alone, as the setting
    // keeps it ("a.exe;b.exe"), to be kept by Win顺 (it comes back through
    // Engine::configure); on any thread.
    std::function<void(const std::wstring& text)> saveExcluded;
    // A test's: input sent with this in dwExtraInfo is read as a hand's
    // (tests/tst_gestureclick.cpp). 0, as the plugin leaves it: none is.
    ULONG_PTR handInput = 0;
};

class Engine {
public:
    explicit Engine(EngineOptions options);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void start();
    void stop();
    void configure(Settings settings, Look look);
    // Paused: the right button is plain again and the shortcuts are let go.
    void setPaused(bool paused);
    bool paused() const { return m_paused; }
    // The settings window records a key: the shortcuts are let go meanwhile,
    // so the keys pressed reach it.
    void setRecording(bool recording);
    int performed() const { return m_performed; }
    // A process whose windows keep their right button: the settings
    // window, where gestures are drawn to be set.
    void setOwnWindowsOf(DWORD pid) { m_ownProcess = pid; }

    // The hook thread's side (static: one hook per process).
    static LRESULT CALLBACK mouseProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK keyProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

private:
    struct Shared {
        Settings settings;
        Look look;
        bool corners = false; // any rule for a corner, an edge: watched then
        bool edges = false;
        bool wheel = false;
        bool bar = false; // the selection bar is on and has a button
        // The wheel at an edge: which of kEdgeWheels do something.
        bool edgeWheel = false;
        std::array<bool, 8> edgeWheelOn {};
    };
    std::shared_ptr<const Shared> shared() const;

    // Where a gesture, a turn of the wheel, a corner or an edge happens.
    struct Target {
        HWND under = nullptr; // the window under the pointer (a gesture's, where it began)
        HWND root = nullptr; // its top-level window
        POINT at {}; // where it ended
        std::optional<POINT> from; // where a gesture began, a mouse action's place; none: at
        Context context;
        std::wstring words; // the words selected there, for an action on them
        bool wordsRead = false; // asked for with a copy allowed already: none means none
        bool onlyWithWords = false; // its rule is for words selected, not seen yet (ruleFor)
    };

    // The hook thread.
    void hookThread(std::promise<bool>* ready);
    bool onMouse(WPARAM message, const MSLLHOOKSTRUCT& info);
    bool onKey(WPARAM message, const KBDLLHOOKSTRUCT& info);
    void syncKeyHook();
    void onKeyDrainTimer();
    void applySessionResult(const SessionResult& res, POINT at, Modifiers wheelModifiers = 0);
    void onHoldTimer();
    void onDwellTimer();
    void watchSelect(bool down, const MSLLHOOKSTRUCT& info);
    void watchScreen(POINT pt);
    std::optional<Screen> screenAt(POINT pt);
    bool edgeWheeled(const Shared& s, POINT pt, int delta);
    void touchEdge(int edge, POINT pt);
    bool eligible(POINT pt, MouseButton button, HWND& under, std::wstring& program, Modifiers& modifiers);
    // The top-level window under `pt` a press there may be taken from (null:
    // left alone), the window itself in `under` and its program.
    HWND takeableAt(POINT pt, HWND& under, std::wstring& program);
    // Modifier + mouse button moves or resizes a window (WindowDrag, #717, #829).
    // No value: the message is not part of that; else whether it is held back.
    enum class DragMode : std::uint8_t { None, Move, Resize };
    std::optional<bool> dragWindow(WPARAM message, const MSLLHOOKSTRUCT& info);
    HWND dragTargetAt(POINT pt, DragMode mode, MouseButton button, Modifiers expectedMods);
    void dragPointerTo(POINT pt);
    bool frontEligible(std::wstring* program);
    void endPress();

    // The window thread.
    void windowThread(std::promise<bool>* ready);
    LRESULT onWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void dragBegan(HWND root, POINT down, DragMode mode, Modifiers modifiers);
    void dragTo(POINT at);
    void dragEnded(bool restore);
    void began(POINT down, HWND under, MouseButton button, Modifiers modifiers);
    void render();
    void hideTrail();
    void unregisterEscape();
    // What the hint by the trail says, in its parts: the arrows on a chip,
    // then the corner the rule is for, what letting go does and the words
    // it does it on.
    struct Hint {
        std::wstring arrows;
        std::wstring zone;
        std::wstring action;
        std::wstring words;
        bool known = false; // an action that does something
    };
    Hint hintFor(const std::string& gesture) const;
    // The rule of `s` (which the caller holds: it points into it) that
    // `gesture` means here. `forWords`: one for words selected, in a window
    // that does not tell them while the gesture is drawn (a browser): it holds
    // once they turn out to be there (readWords).
    const Rule* ruleFor(const Shared& s, const std::string& gesture, bool* forWords = nullptr) const;
    void finish(const std::string& gesture, POINT end);
    void heldKeysLetGo();
    void perform(const Rule& rule, const Target& target);
    void readWords(const Rule& rule, const Target& target);
    void noWords(POINT at, bool readable);
    void performBuiltin(Builtin builtin, const Target& target);
    void excludeProgram(const Target& target); // 这个程序里不用手势
    void textAction(Builtin builtin, const Target& target);
    void showQrCode(const Target& target);
    void copyChineseAmount(const Target& target);
    void offerBar(); // the bar of buttons by words just selected (m_span)
    void screenOff(); // 关闭屏幕: the display off, or black where that would sleep the PC
    void askFirst(Builtin builtin, const Target& target);
    void triggered(std::string_view on, POINT at);
    void markEdge(int edge, POINT at);
    void wheel(bool up, POINT at, HWND root, MouseButton button, Modifiers modifiers);
    void registerShortcuts();
    void shortcutLetGo();
    void shortcutPressed(const std::string& on);
    void post(std::function<void()> work);
    bool bringToFront(HWND root);
    void keysTo(HWND root, const std::vector<std::uint16_t>& keys);
    void sendKeys(const std::vector<std::uint16_t>& keys);
    void typeText(const std::wstring& words);
    void sendButton(DWORD down, DWORD up, DWORD data, bool replayed = false);
    void sendWheel(int notches);
    void whereBegun(const Target& target, const std::function<void()>& act); // a mouse action
    void replayButton(MouseButton button, bool click);
    void note(POINT at, NoteIcon icon, const std::wstring& text, const std::wstring& lead = {});

    EngineOptions m_options;
    mutable std::mutex m_mutex;
    std::shared_ptr<const Shared> m_shared;
    std::atomic_bool m_paused {false};
    std::atomic_bool m_recording {false};
    std::atomic_int m_performed {0};
    std::atomic<DWORD> m_ownProcess {0};
    std::atomic_bool m_bubbleShown {false}; // the hook tells the window thread of presses then
    std::atomic_bool m_barShown {false}; // ... and so it does while the bar is up, and of the wheel

    std::thread m_hookThread;
    std::thread m_windowThread;
    DWORD m_hookThreadId = 0;
    HWND m_window = nullptr; // the trail; messages from the hook thread

    // Hook thread only.
    GestureSession m_session;
    HHOOK m_keyHook = nullptr; // WH_KEYBOARD_LL: installed on demand only while a trigger button is held with key-chord rules
    UINT_PTR m_keyDrainTimer = 0;
    POINT m_down {};
    POINT m_lastMouse {};
    HWND m_under = nullptr;
    // Its top-level window, as it was then: a browser moves the window of a
    // tab's page to a hidden window of its own when the tab changes, so
    // m_under's top-level window can be another one by the next notch.
    HWND m_pressedRoot = nullptr;
    DWORD m_aboveSaid = 0; // the last program logged as run with higher rights (hook thread)
    std::wstring m_program; // of the window pressed on, a file name in lower case
    Modifiers m_modifiers = 0; // Ctrl, Alt, Shift held when it was pressed
    Zone m_downZone = Zone::Anywhere;
    UINT_PTR m_holdTimer = 0;
    UINT_PTR m_dwellTimer = 0;
    CornerWatch m_cornerWatch;
    RubWatch m_rubWatch;
    HMONITOR m_monitor = nullptr; // the screen the pointer was last on
    Rect m_monitorRect;
    double m_monitorScale = 1.0;
    // The side the pointer is pushed against where the wheel does something
    // (an index into kEdges, -1 none), and where along it the mark was last put.
    int m_touched = -1;
    POINT m_touchedAt {};
    WheelNotches m_edgeNotches;
    SelectWatch m_select; // the left button's presses, while the bar is on
    WindowDrag m_drag;
    DragMode m_dragMode = DragMode::None;
    MouseButton m_dragButton = MouseButton::Any;
    Modifiers m_dragModifiers = 0;
    HWND m_dragRoot = nullptr; // the window it was taken on, and where
    POINT m_dragDown {};

    // The pointer's latest place while a window is dragged, and whether the
    // window thread has been told: it moves the window there, skipping those
    // it had no time for.
    std::atomic<std::uint64_t> m_dragAt {0};
    std::atomic_bool m_dragPosted {false};

    // The pointer put elsewhere for a moment by whereBegun, and where the
    // hand has it: a notch turned meanwhile counts as turned there.
    std::atomic<std::uint64_t> m_handAt {0};
    std::atomic_bool m_pointerAway {false};

    // Window thread only.
    SelectWatch::Span m_span; // what was last selected over, for offerBar
    HWND m_barRoot = nullptr; // the window the bar is up for
    std::vector<std::string> m_shortcuts; // registered: hotkey id - 1 -> its trigger ("key:Ctrl+Alt+T")
    std::vector<std::string> m_shortcutsTaken; // told last (shortcutsRegistered)
    std::string m_shortcutHeld; // pressed, its Ctrl, Alt, Shift or Win not let go yet (shortcutLetGo)
    ULONGLONG m_shortcutAt = 0; // when (GetTickCount64)
    // Gestures done while keys were still held, in order, waiting for them to be let go (heldKeysLetGo).
    std::vector<std::pair<Rule, Target>> m_heldKeysWaiting;
    ULONGLONG m_heldKeysSince = 0; // when the first began to wait (GetTickCount64)
    std::vector<POINT> m_points;
    std::string m_gesture; // what it reads as so far: directions or a circle
    std::string m_loose; // ... and by its long strokes alone (Recognizer::loose)
    std::string m_shape; // ... and the slant or the V it is, when the whole of it is one (Recognizer::shape)
    // What it is taken as, for the hint and for doing it: `shape` where that is set, else `gesture`, or `loose` when only that is set (settled()).
    std::string taken(const std::string& gesture, const std::string& loose, const std::string& shape) const;
    Target m_target; // the gesture's, from its start
    bool m_drawing = false;
    // The words selected where the gesture began: asked once it begins,
    // answered (m_selectionKnown) on the reader's thread a moment later.
    SelectionReader m_reader;
    int m_ask = 0; // which gesture the answer is for
    bool m_selectionAsked = false;
    bool m_selectionKnown = false;
    bool m_selectionUnread = false; // the window does not tell them (a browser): not known whether there are any
    std::wstring m_selection;
    std::string m_pendingGesture; // let go before the answer came: done once it does
    std::string m_pendingLoose;
    std::string m_pendingShape;
    POINT m_pendingEnd {};
    bool m_pending = false;
    bool m_escape = false; // Esc registered while drawing
    bool m_escapeWithKeys = false; // and Esc with the keys it is drawn with
    double m_scale = 1.0;
    bool m_dirty = false;
    bool m_shown = false;
    bool m_timer = false;
    HDC m_memory = nullptr;
    HBITMAP m_bitmap = nullptr;
    void* m_bits = nullptr;
    SIZE m_capacity {};
    HWND m_moving = nullptr; // the window being moved or resized
    DragMode m_movingMode = DragMode::None;
    Grab m_grab;
    ResizeGrab m_resizeGrab;
    ResizeLimits m_resizeLimits;
    Rect m_moveOrigin {};
    bool m_moveWasMaximized = false;
    ULONG_PTR m_gdiplus = 0;
    Cards m_cards;
    EdgeMark m_edgeMark;
    BlackScreen m_black;
    Brightness m_brightness; // after the windows it tells: gone before them
};

} // namespace gestures
