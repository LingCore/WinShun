#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace ws::hotkeysteps {

// The clipboard's hotkey held after it opened the window, as Ditto's "Move
// selection on open hot key" (GitHub #107, Settings::clipboardHoldToStep):
// its key pressed again while its modifiers stay down moves the selection one
// row older; letting go of the whole hotkey pastes that row, as Enter would.
// Its modifiers held a second (kHoldMs) without a step, the first row: the
// key itself may go up at once, as the settings say it (按住 Win 约一秒再松开,
// GitHub #199). Esc while held: nothing pasted. A press and a quick release
// opens the window as ever.
//
// A row chosen while it is held, by its number key (Ctrl+4 of the number
// keys, Clipboard.numberKeys) or the mouse (a click, Ctrl+click for several),
// is picked, not pasted at once: letting go pastes it, as Enter would
// (GitHub #539). So a number key's chord is no other key here (Note::Number)
// and Hold::pick() makes letting go paste.
//
// Two halves, both pure: Watch decides on the hook's thread, key by key and
// at once (HoldWatch), and tells the GUI thread what it saw (Note); Hold
// takes those notes and the hotkey's own presses (WM_HOTKEY) in the order
// they came on the GUI thread and says what each comes to (App). A press is
// a step only if the hook said so just before its WM_HOTKEY: the note is
// posted inside the hook, before Windows matches the hotkey, so the two
// arrive in order however late the GUI thread gets to them (measured: 246
// of 246 presses, bursts and a GUI thread stalled 250 ms included). No clock
// is compared for that: a WM_HOTKEY's time is up to a tick (16 ms) later.

// RegisterHotKey's modifier bits (MOD_ALT, MOD_CONTROL, MOD_SHIFT, MOD_WIN).
inline constexpr unsigned kAlt = 0x1;
inline constexpr unsigned kCtrl = 0x2;
inline constexpr unsigned kShift = 0x4;
inline constexpr unsigned kWin = 0x8;
inline constexpr unsigned kModifiers = kAlt | kCtrl | kShift | kWin;

// The opening press handled later than this after it was made: whether its
// keys stayed down in between is not known (GetAsyncKeyState cannot tell a
// key let go and pressed again), so no hold.
inline constexpr std::uint64_t kArmWithinMs = 50;
// The hotkey's modifiers held this long from the opening press with no step
// (its key let go or not): letting go pastes the first row (Ditto waits 20
// ticks of 50 ms).
inline constexpr std::uint64_t kHoldMs = 1000;
// All the keys up, as GetAsyncKeyState has it, and no word from the hook
// for this long: Windows dropped the hook (timed out, the secure desktop).
// The hold ends without a paste.
inline constexpr std::uint64_t kSilentMs = 150;
// How often the GUI thread looks at the keys itself (Hold::poll).
inline constexpr std::uint64_t kPollMs = 50;
// A watch done with stays this long at most, for the release of an Esc it
// took (HoldWatch::drain); held longer, that release is the program's.
inline constexpr std::uint64_t kDrainCapMs = 2000;
// A press of a key the hook has as down, this long after its last press or
// repeat, is a press: its release went by unseen (the secure desktop, a
// hook before this one). Repeats come within the keyboard delay (≤ 1 s).
inline constexpr std::uint32_t kRepeatWithinMs = 1500;

inline constexpr unsigned kVkEscape = 0x1B;

// Which modifier a key is, either side (the generic code as the left side).
constexpr unsigned modifierOf(unsigned vk) noexcept
{
    switch (vk) {
    case 0x10: // VK_SHIFT
    case 0xA0: // VK_LSHIFT
    case 0xA1: // VK_RSHIFT
        return kShift;
    case 0x11: // VK_CONTROL
    case 0xA2:
    case 0xA3:
        return kCtrl;
    case 0x12: // VK_MENU
    case 0xA4:
    case 0xA5:
        return kAlt;
    case 0x5B: // VK_LWIN
    case 0x5C:
        return kWin;
    default:
        return 0;
    }
}

// A number key's chord (GitHub #539): 1–9, the keypad's too, with the number
// keys' modifier (`mask`: kCtrl or kAlt; 0, none) and no other among those
// `held` but Shift (the other way of pasting, as the clipboard page takes it).
constexpr bool numberChord(unsigned vk, unsigned held, unsigned mask) noexcept
{
    const bool digit = (vk >= 0x31 && vk <= 0x39) || (vk >= 0x61 && vk <= 0x69); // '1'..'9', VK_NUMPAD1..9
    return digit && mask != 0 && (held & kModifiers & ~kShift) == mask;
}

// While the hotkey is held, a digit pressed with its own modifiers (`mask`)
// is a row's number too, whatever the number keys are set to: Ctrl+` held,
// 3 picks the third row. It went to the program before, as its Ctrl+3 (the
// third tab of a browser), and ended the hold (GitHub #539). 1–9 of the top
// row, as the window's own keys are routed. Shift besides them is the other
// way of pasting, as with a number key. Not for a hotkey with Win: its
// digits are the taskbar's.
constexpr bool heldNumberChord(unsigned vk, unsigned held, unsigned mask) noexcept
{
    held &= kModifiers;
    mask &= kModifiers;
    return vk >= 0x31 && vk <= 0x39 && mask != 0 && !(mask & kWin) && (held == mask || held == (mask | kShift));
}

// The row a step goes to from the one the hold is on (`from`; -1: its entry
// is gone from the list), of `count` rows: the next older one, wrapping to
// the first after the last (GitHub #107, #137); -1 with no rows.
constexpr int stepRow(int from, int count) noexcept
{
    if (count <= 0)
        return -1;
    return from < 0 || from >= count - 1 ? 0 : from + 1;
}

// The eight sides of the four modifiers; a modifier is held while either
// of its sides is down (left Ctrl let go, right Ctrl still down: held).
class Sides {
public:
    void set(unsigned vk, bool down) noexcept
    {
        const unsigned bit = sideBit(vk);
        m_down = down ? (m_down | bit) : (m_down & ~bit);
    }
    // The modifiers (k... bits) with a side down.
    unsigned held() const noexcept
    {
        unsigned modifiers = 0;
        for (const auto& [modifier, sides] : kPairs) {
            if (m_down & sides)
                modifiers |= modifier;
        }
        return modifiers;
    }

private:
    static constexpr unsigned sideBit(unsigned vk) noexcept
    {
        switch (vk) {
        case 0x10:
        case 0xA0:
            return 1u << 0;
        case 0xA1:
            return 1u << 1;
        case 0x11:
        case 0xA2:
            return 1u << 2;
        case 0xA3:
            return 1u << 3;
        case 0x12:
        case 0xA4:
            return 1u << 4;
        case 0xA5:
            return 1u << 5;
        case 0x5B:
            return 1u << 6;
        case 0x5C:
            return 1u << 7;
        default:
            return 0;
        }
    }
    static constexpr std::array<std::pair<unsigned, unsigned>, 4> kPairs {
        {{kShift, 0x03}, {kCtrl, 0x0C}, {kAlt, 0x30}, {kWin, 0xC0}}};
    unsigned m_down = 0;
};

// What the hook saw, for the GUI thread (in the order of the keys).
enum class Note : std::uint8_t {
    None,
    Step, // the hotkey's key pressed again, its modifiers down since the opening press
    Fresh, // ... pressed again after one of them was let go
    Lifted, // one of its modifiers let go (once): the second's count stops there
    AllUp, // the key and its modifiers all up (once): the hold is over
    Escape, // Esc pressed while it was held (taken from the program)
    Other, // another key pressed: the hold means nothing any more (once)
    Number, // a number key's chord (numberChord): the window's, to pick a row with; the hold goes on
};

// The hook's side (HoldWatch's thread): every key event in the system, in
// order, from the opening press of the hotkey (`mask`, `vk`) on.
class Watch {
public:
    struct Answer {
        bool take = false; // kept from the program and the hooks before this one
        Note note = Note::None;
        Note then = Note::None; // a second one, after `note` (Lifted, then AllUp)
    };

    // `sides`: the modifiers' sides down as the hook went in
    // (GetAsyncKeyState); `keyDown`: the hotkey's key too; `numberMask`:
    // the number keys' modifier (numberChord), 0 when they are off.
    Watch(unsigned mask, unsigned vk, Sides sides, bool keyDown, std::uint32_t now, unsigned numberMask = 0) noexcept
        : m_mask(mask & kModifiers)
        , m_vk(vk)
        , m_numberMask(numberMask & kModifiers)
        , m_sides(sides)
        , m_keyDown(keyDown)
        , m_keyAt(now)
    {
    }

    // Whether it is a hold at all: the modifiers all still down as it began.
    bool holding() const noexcept { return m_mask != 0 && (m_sides.held() & m_mask) == m_mask; }
    // As it begins: nothing to tell, the modifiers being down (holding). The
    // key let go already (a quick tap of it) changes nothing: the modifiers
    // are what is held (#199).
    Note start() noexcept { return Note::None; }
    // Nothing more to tell: the GUI thread is done with the hold. The
    // release of an Esc taken is still taken.
    void stop() noexcept { m_done = true; }
    bool holdsTaken() const noexcept { return m_escTaken; }

    Answer key(unsigned vk, bool down, std::uint32_t time) noexcept
    {
        Answer answer;
        // 0xFF: the extra part of an escaped key sequence; 0xE8: unassigned,
        // what programs (AutoHotkey) send to mask a Win or Alt. Not keys.
        if (vk == 0 || vk == 0xFF || vk == 0xE8)
            return answer;
        if (const unsigned modifier = modifierOf(vk)) {
            m_sides.set(vk, down);
            if (!down && !m_done && (m_mask & modifier) && !(m_sides.held() & modifier)) {
                m_broken = true;
                answer.note = lift();
                answer.then = finish();
                if (answer.note == Note::None)
                    std::swap(answer.note, answer.then);
            }
            return answer;
        }
        if (vk == kVkEscape) {
            if (!down) {
                answer.take = std::exchange(m_escTaken, false);
                return answer;
            }
            if (m_escTaken) { // its repeat
                answer.take = true;
                return answer;
            }
            if (m_done)
                return answer;
            // Ctrl+Esc, Alt+Esc, Win+Esc are Windows' (Start, the next
            // window, Magnifier): taken, they mean the window's Esc.
            m_escTaken = true;
            answer.take = true;
            answer.note = Note::Escape;
            return answer;
        }
        if (vk == m_vk) {
            if (!down) {
                m_keyDown = false;
                if (!m_done)
                    answer.note = finish(); // the modifiers let go first: all of it up now
                return answer;
            }
            const bool repeat = m_keyDown && time - m_keyAt < kRepeatWithinMs;
            m_keyDown = true;
            m_keyAt = time;
            if (m_done)
                return answer;
            if (repeat) {
                // Held: with the modifiers, Windows keeps the repeats for the
                // hotkey (MOD_NOREPEAT, nothing reaches the program); with
                // some let go they would type into it (`) or be another
                // chord (Ctrl+V of Ctrl+Shift+V). Not while it is held.
                answer.take = true;
                return answer;
            }
            // Exactly the hotkey's modifiers, or it is another chord.
            if (m_sides.held() == m_mask)
                answer.note = m_broken ? Note::Fresh : Note::Step;
            return answer;
        }
        if (down && !m_done) {
            if (numberChord(vk, m_sides.held(), m_numberMask) || heldNumberChord(vk, m_sides.held(), m_mask)) {
                answer.note = Note::Number; // on to the window, which picks its row
                return answer;
            }
            m_done = true;
            answer.note = Note::Other;
        }
        return answer;
    }

private:
    Note lift() noexcept { return std::exchange(m_lifted, true) ? Note::None : Note::Lifted; }
    Note finish() noexcept
    {
        if (m_done || m_keyDown || (m_sides.held() & m_mask))
            return Note::None;
        m_done = true;
        return Note::AllUp;
    }

    unsigned m_mask;
    unsigned m_vk;
    unsigned m_numberMask;
    Sides m_sides;
    bool m_keyDown;
    std::uint32_t m_keyAt; // its last press or repeat (the hook's clock)
    bool m_broken = false; // one of the modifiers was let go
    bool m_lifted = false;
    bool m_done = false;
    bool m_escTaken = false; // its release is taken too
};

// Watch's part where no hook hears the keys: the window has the keyboard
// itself (over an administrator's program Windows keeps the keys from an
// ordinary process's hook, so the clipboard takes the focus, GitHub #287).
// Told what the window sees, on the GUI thread: its hotkey's WM_HOTKEY, the
// keys as GetAsyncKeyState has them once it is in front, another key's press.
// The same notes come of it. Esc is the window's own there (it closes).
class OwnWatch {
public:
    // `numberMask`: the number keys' modifier (numberChord), 0 when off.
    OwnWatch(unsigned mask, unsigned vk, unsigned numberMask = 0) noexcept
        : m_mask(mask & kModifiers)
        , m_vk(vk)
        , m_numberMask(numberMask & kModifiers)
    {
    }

    unsigned vk() const noexcept { return m_vk; }
    // The whole hotkey was seen down by the window itself: when it is let
    // go is known from then on. Let go before that (while the window was on
    // its way to the front), it was held for no time the window can vouch
    // for: a step made still counts, a second's hold does not.
    bool seen() const noexcept { return m_seen; }

    // Its WM_HOTKEY again: Windows sends one only for the whole hotkey.
    Note pressed() const noexcept { return m_done ? Note::None : m_lifted ? Note::Fresh : Note::Step; }

    struct Answer {
        Note note = Note::None;
        Note then = Note::None; // after `note` (Lifted, then AllUp)
    };
    // The keys now: `held`, the modifiers down (k... bits); `keyDown`, the
    // hotkey's key.
    Answer keys(unsigned held, bool keyDown) noexcept
    {
        Answer answer;
        if (m_done)
            return answer;
        held &= m_mask;
        if (held == m_mask) {
            if (!m_lifted)
                m_seen = true;
            return answer;
        }
        if (!std::exchange(m_lifted, true))
            answer.note = Note::Lifted;
        if (held == 0 && !keyDown) {
            m_done = true;
            (answer.note == Note::None ? answer.note : answer.then) = Note::AllUp;
        }
        return answer;
    }
    // A key's press in the window (`vk`, the modifiers `held`): not a
    // modifier, not the hotkey's key. A number key's chord is the window's
    // to pick a row with; any other ends the hold.
    Note other(unsigned vk = 0, unsigned held = 0) noexcept
    {
        if (m_done)
            return Note::None;
        if (numberChord(vk, held, m_numberMask) || heldNumberChord(vk, held, m_mask))
            return Note::Number;
        m_done = true;
        return Note::Other;
    }

private:
    unsigned m_mask;
    unsigned m_vk;
    unsigned m_numberMask;
    bool m_seen = false;
    bool m_lifted = false; // one of the modifiers was let go
    bool m_done = false;
};

// The GUI thread's side of one hold (App), on the 64-bit tick clock.
class Hold {
public:
    explicit Hold(std::uint64_t openedAt) noexcept
        : m_openedAt(openedAt)
    {
    }

    enum class Press {
        Normal, // what pressing it again does without this (close it, or raise it)
        Step, // one row older; the hint shows
    };
    // The hotkey's WM_HOTKEY: a step only if the hook told of it just now.
    Press press() noexcept
    {
        if (std::exchange(m_stepNoted, false) && !m_over && !m_cancelled) {
            ++m_steps;
            return Press::Step;
        }
        return Press::Normal;
    }

    enum class Outcome {
        None,
        Paste, // the row stepped to (or the first) goes in, as Enter
        Cancel, // nothing pasted; the window stays as it is
        Close, // as the window's Esc: nothing was waiting to be pasted
        End, // the hold is over, nothing pasted, the window stays
    };
    // `at`: the key's time (the hook's, on this clock).
    Outcome note(Note note, std::uint64_t at) noexcept
    {
        if (m_over)
            return Outcome::None;
        m_stepNoted = note == Note::Step;
        switch (note) {
        case Note::None:
        case Note::Step:
        case Note::Fresh:
        case Note::Number: // the window picks the row, if it has one (pick)
            return Outcome::None;
        case Note::Lifted:
            if (!m_liftedAt)
                m_liftedAt = at;
            return Outcome::None;
        case Note::AllUp:
            if (!m_liftedAt)
                m_liftedAt = at;
            m_over = true;
            return !m_cancelled && pending(at) ? Outcome::Paste : Outcome::End;
        case Note::Escape:
            if (!m_cancelled && pending(at)) {
                m_cancelled = true; // the next one closes it
                return Outcome::Cancel;
            }
            m_over = true;
            return Outcome::Close;
        case Note::Other:
            m_over = true;
            return Outcome::End;
        }
        return Outcome::None;
    }

    // The GUI thread's own look at the keys every kPollMs (GetAsyncKeyState),
    // for what the hook may never tell: how much of the hotkey is down.
    enum class Held {
        None,
        Part,
        Whole, // all its modifiers (its key down or not)
    };
    enum class Poll {
        None,
        Hint, // the modifiers held a second, no step: letting go pastes the first entry (once)
        Silent, // all of it up kSilentMs, no word from the hook: Windows dropped it (timed out, the secure desktop)
    };
    Poll poll(Held held, std::uint64_t now) noexcept
    {
        if (m_over)
            return Poll::None;
        if (held != Held::None)
            m_upSince.reset();
        else if (!m_upSince)
            m_upSince = now;
        else if (now >= *m_upSince + kSilentMs)
            return Poll::Silent;
        if (held == Held::Whole && m_steps == 0 && !m_hinted && hint(now)) {
            m_hinted = true;
            return Poll::Hint;
        }
        return Poll::None;
    }

    // A row picked in the window while held (its number key, the mouse):
    // letting go pastes it, as a step would. Not once Esc said nothing.
    void pick() noexcept
    {
        if (!m_over && !m_cancelled)
            m_picked = true;
    }

    // Letting go would paste: a step made, a row picked, or the modifiers held a second.
    bool hint(std::uint64_t now) const noexcept { return !m_over && !m_cancelled && pending(now); }
    bool cancelled() const noexcept { return m_cancelled; }
    bool picked() const noexcept { return m_picked; }
    int steps() const noexcept { return m_steps; }
    // How long its modifiers were all down from the opening press, by `now`.
    std::uint64_t heldFor(std::uint64_t now) const noexcept
    {
        const std::uint64_t until = m_liftedAt.value_or(now);
        return until > m_openedAt ? until - m_openedAt : 0;
    }

private:
    bool pending(std::uint64_t now) const noexcept { return m_steps > 0 || m_picked || heldFor(now) >= kHoldMs; }

    std::uint64_t m_openedAt;
    std::optional<std::uint64_t> m_liftedAt;
    std::optional<std::uint64_t> m_upSince; // poll: all of it up since
    int m_steps = 0;
    bool m_picked = false;
    bool m_stepNoted = false;
    bool m_cancelled = false;
    bool m_over = false;
    bool m_hinted = false; // poll: Hint told
};

} // namespace ws::hotkeysteps
