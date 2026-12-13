#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace ws {

// Whether a double Ctrl should leave the window in front alone. Games use
// Ctrl to crouch, and players press it twice in a row; opening Win顺 then
// takes the keyboard from the game, and one in exclusive full screen drops
// out of it. Pure logic (the facts come from platform/Foreground), so it is
// unit-tested.
struct ForegroundFacts {
    QString program; // "TheFinals.exe"; empty for Win顺's own windows and the desktop
    bool coversMonitor = false; // all of the monitor it is on, and not just maximized
    bool exclusiveFullScreen = false; // Direct3D's own full screen
    bool cursorHidden = false; // by the program (not by Windows, for touch)
    bool cursorConfined = false; // kept to less than the whole desktop (ClipCursor)
    bool cursorCaptured = false; // a window of the program has the mouse (SetCapture)
    // Hidden by Windows on a key press, its "hide pointer while typing"
    // (hiddenForTyping), and not moved since; it comes back as soon as the
    // mouse moves.
    bool cursorHiddenByTyping = false;
};

// Windows' "hide pointer while typing" (SPI_GETMOUSEVANISH) hides it on a
// key press in whatever window has the focus; a program hides it with
// ShowCursor(FALSE) or SetCursor(nullptr). Both look the same afterwards
// (GetCursorInfo: not showing, no cursor) and Windows tells both alike
// (EVENT_OBJECT_HIDE for OBJID_CURSOR on the program's thread, measured
// 2026-10-27), but Windows' comes as the program handles a key press: on
// the press's tick of the clock or the next (0–15 ms, measured). So a hide
// counts as Windows' when a key other than a modifier was pressed in this
// foreground window shortly before it, with the setting on. Not when the
// hide came first in this window (a game hides it as it comes to the front,
// often right after Alt+Tab, whose keys went down before the switch, or
// Win+1, on the very tick of it), nor after the mouse: a game that hides it
// at a click. Times on the 32-bit tick clock, `keyAt` the last press at or
// before `hideAt`: a key's first, not its repeats while held (KeyPresses).
// A game played with the keys, hiding the pointer itself while one was
// held, passed for typing on the repeat just before (GitHub #111).
//
// kTypingHideMs leaves a program a few frames behind with the key (a busy
// page or editor, an input method that takes it first); a game that hides
// the pointer itself passes only on a key pressed anew within it.
inline constexpr std::uint32_t kTypingHideMs = 100;

constexpr bool hiddenForTyping(bool vanishOn, std::uint32_t hideAt, std::optional<std::uint32_t> keyAt,
    std::uint32_t foregroundAt) noexcept
{
    if (!vanishOn || !keyAt)
        return false;
    const auto sinceKey = static_cast<std::int32_t>(hideAt - *keyAt);
    const auto keyInWindow = static_cast<std::int32_t>(*keyAt - foregroundAt);
    return keyInWindow > 0 && sinceKey >= 0 && static_cast<std::uint32_t>(sinceKey) <= kTypingHideMs;
}

struct GameGuardOptions {
    bool games = true; // not while a game is played
    bool fullScreen = false; // not over anything full screen: videos, slide shows, F11 pages
    QStringList programs; // not over these program files, "TheFinals.exe"
};

enum class IgnoreReason { None, Listed, FullScreen, ExclusiveFullScreen, MouseTaken };

// A real application covering its monitor. The shell and our own windows
// have no program in ForegroundFacts and must remain usable (GitHub #121).
inline bool fullScreenShortcutBlocked(const ForegroundFacts& facts, bool enabled) noexcept
{
    return enabled && !facts.program.isEmpty() && facts.coversMonitor;
}

inline IgnoreReason doubleCtrlIgnoreReason(const ForegroundFacts& facts, const GameGuardOptions& options)
{
    if (facts.program.isEmpty())
        return IgnoreReason::None;
    if (options.programs.contains(facts.program, Qt::CaseInsensitive))
        return IgnoreReason::Listed;
    if (fullScreenShortcutBlocked(facts, options.fullScreen))
        return IgnoreReason::FullScreen;
    if (!options.games)
        return IgnoreReason::None;
    if (facts.exclusiveFullScreen)
        return IgnoreReason::ExclusiveFullScreen;
    // Turning the view with the mouse: the cursor hidden, and kept in the
    // window (confined or captured), or hidden by a program that fills the
    // screen. Whether it is a game does not matter, that the mouse is taken
    // does. A full-screen video that has hidden the cursor counts too;
    // moving the mouse brings it back. Not one Windows hid on a key press
    // ("hide pointer while typing"): typing in a page or an editor at full
    // screen, double Ctrl did nothing (GitHub #111).
    if (facts.cursorHidden
        && (facts.cursorConfined || facts.cursorCaptured || (facts.coversMonitor && !facts.cursorHiddenByTyping)))
        return IgnoreReason::MouseTaken;
    return IgnoreReason::None;
}

// A capture hotkey pressed in a game or over a full-screen program (截图设置
// "游戏和全屏程序里按截图快捷键"): taken at once, only when pressed again
// while the hint is up, or not at all. "In a game" is 双击 Ctrl's rule with
// both of its switches on, so the two agree on what a game is.
enum class GuardedKeys { Go = 0, Again = 1, Ignore = 2 };
enum class KeyVerdict { Go, Hint, Ignore };

struct KeyAgain {
    int id = -1; // the key waited for
    qint64 at = 0; // when it was first pressed (ms)
};
inline constexpr qint64 kKeyAgainMs = 1500; // as long as the hint stays: seen, it still counts

inline bool shortcutGuarded(const ForegroundFacts& facts)
{
    return doubleCtrlIgnoreReason(facts, {true, true, {}}) != IgnoreReason::None;
}

// The same key a second time within kKeyAgainMs goes; another key, or one
// later, starts over with its own hint. The game hears every press (see
// guardedKeysListened), so a key it uses too still works there; mashing it
// does start a capture, and Ignore is for that.
inline KeyVerdict guardedKeyPress(GuardedKeys mode, bool guarded, int id, qint64 now, KeyAgain& waited) noexcept
{
    const KeyAgain before = std::exchange(waited, {});
    if (!guarded || mode == GuardedKeys::Go)
        return KeyVerdict::Go;
    if (mode == GuardedKeys::Ignore)
        return KeyVerdict::Ignore;
    if (before.id == id && now - before.at <= kKeyAgainMs)
        return KeyVerdict::Go;
    waited = {id, now};
    return KeyVerdict::Hint;
}

// Both choices have to give the key up, not only leave the press unanswered:
// Windows keeps a key registered as a hotkey from the program in front
// whatever is done with it, so the game lost a key it uses too (不响应,
// reported 2026-12-10; 再按一次, GitHub #676, whose first press the game never
// heard; ShareX and Flow Launcher ignore the press and have the same
// complaint). Sent again it is an injected key, which games reading raw input
// do not take, and a keyboard hook in front of a game costs it time on every
// key. So while a game is in front those hotkeys are not registered at all,
// and are again once it is not.
//
// Except 再按一次 over a program of higher integrity than this one (run as
// administrator, ours not): Windows (UIPI) lets no raw input of ours see its
// keys, so the presses would go unheard, no hint and no capture. There the
// key stays held as before: the first press is the hint's, the game does not
// hear it, and the second one captures. `outranked`: that program is in front.
constexpr bool guardedKeysLetGo(GuardedKeys mode, bool guarded, bool outranked) noexcept
{
    if (!guarded)
        return false;
    return mode == GuardedKeys::Ignore || (mode == GuardedKeys::Again && !outranked);
}

// 再按一次 still has to see the presses it gave up: read from the keyboard's
// raw input, which takes nothing from the game and costs it no time (RawKeys).
// 不响应 does not look at them at all. `letGo`: guardedKeysLetGo's answer.
constexpr bool guardedKeysListened(GuardedKeys mode, bool letGo) noexcept
{
    return letGo && mode == GuardedKeys::Again;
}

// A key listened for: its modifiers as RegisterHotKey takes them (MOD_ALT 1,
// MOD_CONTROL 2, MOD_SHIFT 4, MOD_WIN 8) and its virtual-key code.
struct ListenedKey {
    int id = -1;
    unsigned modifiers = 0;
    unsigned vk = 0;
};
inline constexpr unsigned kListenedModifiers = 0xF;

// The key a press completes: its key with exactly its modifiers held, as a
// hotkey would have taken it (Ctrl+Alt+Shift+A is not Ctrl+Alt+A).
constexpr std::optional<int> listenedKeyPressed(std::span<const ListenedKey> keys, unsigned vk, unsigned held) noexcept
{
    for (const ListenedKey& key : keys) {
        if (key.vk == vk && (key.modifiers & kListenedModifiers) == (held & kListenedModifiers))
            return key.id;
    }
    return std::nullopt;
}

constexpr bool isListenedKey(std::span<const ListenedKey> keys, unsigned vk) noexcept
{
    for (const ListenedKey& key : keys) {
        if (key.vk == vk)
            return true;
    }
    return false;
}

// Which of the screenshot plugin's keys 不响应 gives back. Those that start a
// capture, whatever they are. The pins' and the presenter's too when one key
// alone (F3, Pause, no Ctrl, Alt, Shift or Win): that is a key a game uses as
// well, and held as a hotkey it never reaches the game. With a modifier they
// rarely meet a game's keys and keep working over it, as pinning over a game
// does. The presenter's not while it is open: drawn over a game in "Through"
// (the game in front, the mouse passing through) its key is the way back to
// drawing, and the game in front would otherwise let it go for good.
enum class GameKey { StartsCapture, Pins, Presenter };

constexpr bool keyLetGoInGame(GameKey kind, bool alone, bool presenterOpen) noexcept
{
    switch (kind) {
    case GameKey::StartsCapture: return true;
    case GameKey::Pins: return alone;
    case GameKey::Presenter: return alone && !presenterOpen;
    }
    return false;
}

// The hint cannot stand over a game in exclusive full screen: unseen on
// Windows 10, and Windows 11 takes the game out of full screen for it (as
// for the clipboard below, GitHub #452). There the second press goes unsaid.
inline bool keyAgainHintShown(const ForegroundFacts& facts) noexcept
{
    return !facts.exclusiveFullScreen;
}

// The clipboard opens over the program in front without taking its focus,
// and goes as a menu when another program comes to the front. A game in
// exclusive full screen cannot have a window over it. What Windows does with
// one shown there without the focus differs: Windows 11 takes the game out of
// full screen, Windows 10 22H2 leaves it, the panel up unseen with the game's
// keys. So over one the panel opens with the focus, which takes the game out
// of full screen everywhere (GitHub #452). The shell and Win顺's own windows
// have no program in ForegroundFacts.
inline bool panelTakesFocus(const ForegroundFacts& over) noexcept
{
    return over.exclusiveFullScreen && !over.program.isEmpty();
}

// Where the panel did open without the focus over a full-screen window (one
// covering its monitor that Direct3D's state did not tell), that window may
// still leave full screen as the panel shows and minimize itself, and whatever
// was behind it comes to the front. That is the panel's own doing, not its
// user going elsewhere: it stays, with the focus.
//
// Told from a switch of programs (Alt+Tab, Win+D out of a full-screen game
// minimize it too) by the keys: none pressed since it opened. And soon: the
// change of display mode on the way out takes a second or two at most.
struct PanelFrontMove {
    bool overFullScreen = false; // it opened over a window covering its monitor, or in Direct3D's full screen
    bool targetMinimized = false; // that window, as the front moved
    bool keyPressed = false; // a key other than a modifier since it opened
    std::uint64_t shownMs = 0; // since it opened
};

inline constexpr std::uint64_t kFullScreenExitMs = 3000;

constexpr bool leftFullScreenForPanel(const PanelFrontMove& move) noexcept
{
    return move.overFullScreen && move.targetMinimized && !move.keyPressed && move.shownMs <= kFullScreenExitMs;
}

// Where the panel took the focus over a game in exclusive full screen
// (panelTakesFocus), the game is to leave full screen and minimize. Not
// every game does by itself: one stayed on the screen for seconds with the
// panel in front, unseen behind it (GitHub #452, an Unreal game on Windows
// 10), so the panel asks the game's window to minimize as it opens
// (App::showClipboard), which every game answers alike. On
// Windows 10 the front then moves once more, a moment later (GitHub #452:
// gone 220-650 ms after it opened, as the display mode came back), to the
// game itself, minimized, or to what was behind it. Nobody chose that: the
// panel takes the front back, twice at most in one opening. Windows may
// also activate an unrelated window behind the game during the transition.
// Only an early loss with no input after the opening chord can be treated
// that way. The Start menu and explicit user input take precedence.
enum class FrontTaker : std::uint8_t {
    None, // no window in front
    Ours, // another window of Win顺's
    Target, // the window it opened over (the game), or another of that program's
    Shell, // the desktop or the taskbar
    Other,
};

struct PanelFocusLoss {
    bool focusTaken = false; // it opened with the focus over a game in exclusive full screen
    bool targetMinimized = false; // the game, now
    FrontTaker taker = FrontTaker::Other;
    bool inputHeld = false; // what is held says its user went elsewhere (heldSaysElsewhere)
    bool openingInputOnly = false; // no input beyond the brief release of the opening chord
    std::uint64_t shownMs = 0; // since it opened
    int takenBack = 0; // times it took the front back in this opening
};

// What is held as the front moves, and whether it says the user went
// elsewhere (PanelFocusLoss::inputHeld): a mouse button does (a click on
// another window), Alt or the Windows key does (Alt+Tab, Win+D) unless the
// shortcut that opened the panel has that key itself: its user still holds
// it, or presses it again because nothing came (GitHub #452: 15 losses of
// 15 had "input held" with nothing pressed but the shortcut).
using HeldInput = std::uint8_t;
inline constexpr HeldInput kHeldMouse = 1;
inline constexpr HeldInput kHeldAlt = 2;
inline constexpr HeldInput kHeldWin = 4;

constexpr bool heldSaysElsewhere(HeldInput held, HeldInput openingShortcut) noexcept
{
    return (held & kHeldMouse) != 0 || (held & ~openingShortcut & (kHeldAlt | kHeldWin)) != 0;
}

// "alt+win", for the diagnostics; "" for none.
constexpr const char* heldInputName(HeldInput held) noexcept
{
    constexpr const char* names[] {"", "mouse", "alt", "mouse+alt", "win", "mouse+win", "alt+win", "mouse+alt+win"};
    return names[held & 7];
}

inline constexpr int kMostFrontTakenBack = 2;
inline constexpr std::uint64_t kClipboardHotkeyReleaseMs = 150;
inline constexpr std::uint64_t kEarlyGameFocusLossMs = 1000;

constexpr bool panelTakesFrontBack(const PanelFocusLoss& loss) noexcept
{
    if (!loss.focusTaken || !loss.targetMinimized || loss.inputHeld || loss.shownMs > kFullScreenExitMs
        || loss.takenBack >= kMostFrontTakenBack)
        return false;
    if (loss.taker == FrontTaker::Other)
        return loss.openingInputOnly && loss.shownMs > kClipboardHotkeyReleaseMs && loss.shownMs <= kEarlyGameFocusLossMs;
    return loss.taker != FrontTaker::Ours;
}

// For the diagnostics ("clipboard-hidden", "clipboard-kept"): no program's name.
constexpr const char* frontTakerName(FrontTaker taker) noexcept
{
    switch (taker) {
    case FrontTaker::None: return "none";
    case FrontTaker::Ours: return "ours";
    case FrontTaker::Target: return "target";
    case FrontTaker::Shell: return "shell";
    case FrontTaker::Other: break;
    }
    return "other";
}

} // namespace ws
