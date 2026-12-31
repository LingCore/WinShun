// The rules of the winshun.gestures plugin ("鼠标手势"), as plain C++ (no
// windows: only the VK_ names from windows.h and the SDK's Json) so the
// tests (tests/tst_gestures.cpp) and the settings window build them in too:
// what a drag with the right button draws, the screen's corners and edges
// the pointer is pushed into or rubbed along, the rules the user set and
// which of them a gesture means where it is drawn.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gestures {

// ---- what is drawn ----

// A gesture drawn is its directions in order, one letter each: L R U D
// ("DR" = down, then right), at most this many; or a circle, "cw"
// (clockwise) or "ccw".
constexpr std::size_t kMaxDirections = 6;
inline constexpr std::string_view kClockwise = "cw";
inline constexpr std::string_view kCounterClockwise = "ccw";
// One straight slanted stroke (GitHub #616), a gesture of its own: written
// as the digit that lies that way on the number pad, 9 ↗ 3 ↘ 1 ↙ 7 ↖. Never
// part of a longer gesture: with a slant between the four directions each
// would have half the room, and a ↓ or → drawn by a hasty hand would read
// as a slant (WGestures, which has eight directions as an option, takes a
// slant as the first stroke alone for that). Read only where a rule is set
// for it (settled()): who has none draws as before.
inline constexpr std::string_view kSlants = "9317";
constexpr bool isSlant(std::string_view stroke) noexcept
{
    return stroke.size() == 1 && kSlants.find(stroke.front()) != std::string_view::npos;
}

// The directions of a drag (screen pixels, y down), and whether it went
// round. A direction counts once the pointer has gone `stroke` pixels along
// it from where the last one was confirmed, clearly more along one axis than
// the other; the same direction again only moves that point on, a slant
// counts for nothing. A circle: turned 300 degrees or more one way, ended
// near where it started, not too flat.
//
// A gesture is read by its strokes' sizes beside each other, as a hand draws
// it, not by every 24 pixels it went: a stroke under a fifth of the longest
// is no stroke of it (kHookShare). That is the hook a hand makes as the
// button is let go, the tick back at a corner it overshot, a wobble across
// a long stroke; counted, ↓← with a flick at its end read as ↓←↑, a gesture
// nobody has set, and nothing came of it (a user: "sometimes ↓← does
// nothing"). loose() leaves out more (under a third), for when what
// gesture() reads has no rule: settled().
class Recognizer {
public:
    void reset(int x, int y, int stroke);
    // True when what it reads as (gesture()) changed.
    bool add(int x, int y);
    // On the hook thread the session reads the resulting gesture itself.
    void advance(int x, int y);
    // Every direction it went, the short strokes too.
    const std::string& directions() const { return m_directions; }
    // "cw" or "ccw" when it is a circle, else the directions of its strokes.
    std::string gesture() const;
    // The same with only its long strokes; gesture() when it is a circle.
    std::string loose() const;
    // The slant it is when the whole of it is one straight stroke within
    // 22.5 degrees of a diagonal ("9" "3" "1" "7", isSlant); else empty. By
    // the way from where it began to near where it was farthest, not by its
    // steps: a slant drawn by hand wavers from one side of the diagonal to
    // the other. The last of the way is left out of the direction, and a
    // short way back after it is forgiven: the flick as the button goes up,
    // which would tip a ↓ a little off its axis into a slant, or a slant out
    // of being one.
    std::string slant() const;
    // "DU" when the whole of it is a V, "UD" when it is one upside down;
    // else empty. Two straight arms about alike, each up to 60 degrees off
    // the vertical and leaning the same way; a hook before or after them is
    // forgiven. By its steps alone (gesture()) a V is ↓↑ only while its arms
    // are steep: opened 80 degrees, one arm or both favour neither axis or
    // the other one, and it read as ↓→, which closes the window.
    std::string vee() const;
    // What the whole of it is by its shape, not its steps: slant() or vee() (no drawing is both); else empty.
    std::string shape() const;
    bool tooLong() const { return circle().empty() && strokes(kHookShare).size() > kMaxDirections; }

    // A stroke shorter than the longest over this is none of the gesture's
    // (kHookShare), or of what it loosely reads as (kLooseShare).
    static constexpr int kHookShare = 5;
    static constexpr int kLooseShare = 3;

private:
    std::string_view circle() const;
    // m_trail to where the pointer is; empty when it went on too long to be a shape.
    std::vector<std::pair<int, int>> wholeTrail() const;
    // The directions of the strokes at least a `share`th of the longest;
    // what is left next to its like is one stroke.
    std::string strokes(int share) const;
    struct Stroke {
        char direction = 0;
        int length = 0; // along its axis
    };
    std::vector<Stroke> m_strokes; // as m_directions, with how far each went
    // How far the last stroke has gone on past where it was last confirmed:
    // part of its length. Without it a stroke is measured a `stroke` short,
    // and a short one meant reads as a hook.
    int m_tail = 0;
    int m_x = 0; // where the last direction was confirmed
    int m_y = 0;
    int m_stroke = 20;
    std::string m_directions;
    // The turning: from point to point once `m_stroke / 2` apart.
    int m_startX = 0;
    int m_startY = 0;
    int m_lastX = 0;
    int m_lastY = 0;
    int m_left = 0;
    int m_top = 0;
    int m_right = 0;
    int m_bottom = 0;
    int m_segmentX = 0;
    int m_segmentY = 0;
    bool m_hasHeading = false;
    double m_heading = 0; // radians, of the last segment
    double m_turned = 0; // radians, clockwise on the screen positive
    // Where it went, a point each half stroke (the segments of the turning),
    // from where it began: for shape(). Not past kTrailMost: that is no one
    // stroke, nor two.
    static constexpr std::size_t kTrailMost = 256;
    std::vector<std::pair<int, int>> m_trail;
};

// "DR" -> "↓→", "cw" -> "↻", "3" -> "↘" (UTF-8), for the hint and the settings.
std::string arrows(std::string_view gesture);
// What the user wrote for a gesture: arrows (↓→), letters (DR, dr), 上下左右,
// ↻ ↺ or 顺时针 / 逆时针 (画圈); spaces and dashes between are fine. A slant
// is its arrow or its digit alone (↘, 3). Empty when it is none of these or
// too long.
std::string parseDirections(std::wstring_view text);

// ---- what a rule does ----

enum class Builtin {
    // 网页
    Back, Forward, Refresh, Top, Bottom,
    // 标签页
    NewTab, CloseTab, ReopenTab, PrevTab, NextTab,
    // 窗口
    Close, Minimize, Maximize, Topmost, Desktop, TaskView, LastWindow, ExcludeProgram,
    // 文字
    Copy, Cut, Paste, Undo, Redo, SelectAll, WebSearch, FindInWinShun, Translate, QrCode, ChineseAmount,
    // 鼠标 (GitHub #721): where the gesture began
    LeftClick, RightClick, MiddleClick, MouseBack, MouseForward, WheelUp, WheelDown, ScrollUp, ScrollDown,
    // Win顺
    Search, Screenshot, PinPicture, ReadText,
    // 系统
    Mute, VolumeUp, VolumeDown, BrightnessUp, BrightnessDown, PlayPause, NextTrack, PrevTrack, Lock, ScreenOff, Sleep, Shutdown, Restart,
    SignOut,
};

enum class Category { Page, Tabs, Window, Text, Mouse, WinShun, System };

struct BuiltinInfo {
    Builtin builtin;
    const char* id; // as kept in the rules: "copy"
    Category category;
    const wchar_t* zh; // its title
    const wchar_t* en;
};
// All of them, in the order the settings show them.
const std::vector<BuiltinInfo>& builtins();
const BuiltinInfo& info(Builtin builtin);
std::optional<Builtin> builtinById(std::string_view id);
const wchar_t* categoryTitle(Category category, bool chinese);

// Done on the words selected where the gesture is drawn.
bool takesSelection(Builtin builtin);
// The notches a wheel action turns, up positive: ±1 for 滚轮向上/下一格, ±5
// for 向上/下滚五格; 0 for the others.
int wheelNotches(Builtin builtin);
// Asked first, with a few seconds to change one's mind: 关机 重启 注销 睡眠.
bool asksFirst(Builtin builtin);
// Done by the screenshot plugin: the id its `cap` list has for it ("start",
// 开始截图; "last", 贴图; "ocr", 识别屏幕文字), which Win顺's screenshot tool
// takes. Null for the others.
const char* screenshotItem(Builtin builtin);

struct Action {
    enum class Kind {
        Nothing, // does nothing (a rule that keeps a gesture off somewhere)
        Builtin,
        Keys, // pressed in order, let go in reverse
        Open, // a program, shortcut, file, folder or web address
        Type, // these words typed where the caret is
        Run, // a command line, as the Run box or a command prompt takes it
        Invalid, // none of these: shown as such in the hint
    };
    Kind kind = Kind::Nothing;
    Builtin builtin = Builtin::Back;
    std::vector<std::uint16_t> keys; // virtual keys, modifiers first
    std::wstring target; // Open: the path or address, quotes taken off; Type: the words; Run: the line
    std::wstring text; // Keys, Open and Run as written, trimmed; Invalid: what was not understood
    bool hidden = false; // Run: no window
    bool admin = false; // Run: as administrator (Windows asks first)
    bool operator==(const Action&) const = default;
};

// One action as the 1.0 settings had it written:
// - a name: 后退 前进 回到顶部 到底部 刷新 关闭窗口 关闭标签页 最小化 最大化
//   搜索框 …, in Chinese or as its id (back, forward, top, …);
// - keys joined by +: Ctrl+W, Alt+Left, Ctrl+Shift+T, F5, Win+D;
// - anything with a \ / or : in it, or a name ending in .exe .lnk .bat .cmd:
//   opened, as a double click would.
Action parseAction(std::wstring_view text);
Action keysAction(std::wstring_view keys); // Invalid when they do not read
Action openAction(std::wstring_view target);
Action typeAction(std::wstring_view words);
Action runAction(std::wstring_view line, bool hidden = false, bool admin = false);
Action builtinAction(Builtin builtin);

// Its title in the hint and the settings: the builtin's name in the
// language, the keys or the target as written. Empty for Nothing.
std::wstring actionTitle(const Action& action, bool chinese);

// ---- the words selected and the target window's program, in an address or a command ----

// In an address or a command line: where the words selected go, or the
// target window's executable path and folder.
inline constexpr std::wstring_view kQueryMark = L"{query}";
inline constexpr std::wstring_view kProcessPathMark = L"{process_path}";
inline constexpr std::wstring_view kProcessDirMark = L"{process_dir}";
// An http or https address.
bool isWebAddress(std::wstring_view target);
// Whether words that are translated are short enough to be a word or a phrase
// worth looking up in a dictionary too (GitHub #731): on one line, up to 40
// characters. A sentence is not asked of it.
bool worthLookingUp(std::wstring_view words);
// Whether doing it takes the words selected: a built-in that works on them, or
// an address or command with {query} in it.
bool needsWords(const Action& action);
// Whether doing it takes the target window's program path: an Open or Run
// action with {process_path} or {process_dir} in it.
bool needsProcessPath(const Action& action);
// The folder holding `processPath` (no trailing slash unless a drive root like C:\).
std::wstring processDirOf(std::wstring_view processPath);
// `address` with every {query} replaced by `words` as an address carries them:
// on one line, UTF-8, percent-encoded.
std::wstring addressWithWords(std::wstring_view address, std::wstring_view words);
// The same, also replacing {process_path} and {process_dir} in one pass.
std::wstring addressWithVars(std::wstring_view address, std::wstring_view words, std::wstring_view processPath);
// The same, as they are (on one line): a path with {query} in it.
std::wstring pathWithWords(std::wstring_view path, std::wstring_view words);
// The same, also replacing {process_path} and {process_dir} in one pass.
std::wstring pathWithVars(std::wstring_view path, std::wstring_view words, std::wstring_view processPath);
// A command line with {process_path} and {process_dir} replaced in one pass ({query} stays for the host).
std::wstring commandWithProcess(std::wstring_view line, std::wstring_view processPath);

// ---- places in Windows ----

// A folder of Windows' own that 打开 offers by name, kept in the rule as the
// shell writes it (Win顺 opens it as the Run box does).
struct Place {
    const wchar_t* target; // "shell:Downloads"
    const wchar_t* zh; // the button: 下载
    const wchar_t* en;
    const wchar_t* zhTitle; // the hint: 打开下载文件夹
    const wchar_t* enTitle;
};
const std::vector<Place>& places();
// The place a target means (in any case), or null.
const Place* placeFor(std::wstring_view target);

// A shortcut's keys as they are pressed (the engine's sendKeys): `first`,
// then, when `held`, a pause, then `then`. With Ctrl, Alt, Shift or Win the
// keys stay down over the pause (all down first, let go in reverse after
// it), so a program that asks GetAsyncKeyState whether Ctrl is held when it
// reads the key sees it held (WPS's spreadsheet, GitHub #472). A lone key is
// pressed and let go in one go.
struct KeyStroke {
    std::uint16_t vk = 0;
    bool up = false;
    bool operator==(const KeyStroke&) const = default;
};
struct KeyPresses {
    std::vector<KeyStroke> first;
    std::vector<KeyStroke> then;
    bool held = false;
};
KeyPresses pressesOf(const std::vector<std::uint16_t>& keys);

// ---- mouse buttons ----

// A mouse button involved in a gesture: Right, Middle, X1 (side back) and X2
// (side forward) may start a gesture or wheel rule; Left is only ever a
// secondary chord button while a trigger button is held (never held back on
// its own, so clicks and drags have zero latency).
enum class MouseButton : std::uint8_t {
    Any = 0, // matches any enabled trigger button (or no chord)
    Right,
    Middle,
    X1,
    X2,
    Left,
};

const char* buttonId(MouseButton button); // "", "right", "middle", "x1", "x2", "left"
const char* buttonShortId(MouseButton button); // "", "r", "m", "x1", "x2", "l"
std::optional<MouseButton> buttonById(std::string_view id);
bool isTriggerButton(MouseButton button);
std::vector<MouseButton> defaultTriggerButtons(); // {Right}
// "right, x1; middle" -> canonical list in Right/Middle/X1/X2 order; falls back to {Right} when empty.
std::vector<MouseButton> parseTriggerButtons(std::string_view text);
std::string formatTriggerButtons(const std::vector<MouseButton>& buttons);
bool hasTriggerButton(const std::vector<MouseButton>& buttons, MouseButton button);
const wchar_t* buttonTitle(MouseButton button, bool chinese); // 右键 / Right button ...
const wchar_t* buttonShortTitle(MouseButton button, bool chinese); // 右 / R, 侧1 / X1 ...

// ---- keys held with the button ----

// Ctrl, Alt and Shift held when the trigger button goes down make a gesture
// of their own ("shift:DR" is not "DR"); Win is left to Windows. A set of
// them as bits.
using Modifiers = std::uint8_t;
inline constexpr Modifiers kModCtrl = 1;
inline constexpr Modifiers kModAlt = 2;
inline constexpr Modifiers kModShift = 4;
// As the rules keep them: "ctrl+shift" (lower case, in Windows' order Ctrl,
// Alt, Shift); "" for none.
std::string modifiersId(Modifiers modifiers);
// "Shift+Ctrl", "alt" (any case, any order, each once) -> the set; null for
// anything else, an empty text among it.
std::optional<Modifiers> parseModifiers(std::string_view id);
// "Ctrl+Shift", for the hint and the settings; empty for none.
std::wstring modifiersTitle(Modifiers modifiers);
// A shortcut's keys (an action's `keys`) for a hand that still holds `held`:
// the rest of them, when every key held is one of the shortcut's own. Ctrl
// held and Ctrl+Up to press: Up alone, at once, as on the keyboard (the
// gesture drawn with Ctrl needs no letting go first, GitHub #472). Null when
// a key is held that the shortcut has not (it would change it: Shift under
// Ctrl+W), or nothing but those held is left.
std::optional<std::vector<std::uint16_t>> keysUnderHeld(const std::vector<std::uint16_t>& keys, Modifiers held);

// ---- the rules ----

enum class Zone { Anywhere, TopLeft, TopRight, BottomLeft, BottomRight };
const char* zoneId(Zone zone); // "", "tl", "tr", "bl", "br"
std::optional<Zone> zoneById(std::string_view id);
const wchar_t* zoneTitle(Zone zone, bool chinese); // 左上角 …; empty for Anywhere

// A gesture trigger parsed:
// [ keys ":" ] [ (r|m|x1|x2) ":" ] [ stroke ] [ "+" (l|r|m|x1|x2) | "+k:" Key ],
// keys being Ctrl, Alt and Shift held ("shift", "ctrl+alt"). Either stroke is
// non-empty ("DR", "cw", "m:U", "D+l", "D+k:Q", "shift:DR"), chord is non-Any
// ("+l", "r:+l", "x1:+r", "ctrl:r:+l"), or chordKey is non-empty ("+k:Q",
// "r:+k:Space", "m:+k:1"). `chord` and `chordKey` are mutually exclusive.
struct ParsedGesture {
    MouseButton trigger = MouseButton::Any;
    std::string stroke;
    MouseButton chord = MouseButton::Any;
    Modifiers modifiers = 0;
    std::string chordKey;
    bool operator==(const ParsedGesture&) const = default;
};
// Canonical key name for a keyboard chord pressed while a trigger button is held
// ("Q", "Space", "1", "F2", "/"; empty for Esc, modifiers, media or unsupported keys).
std::string chordKeyName(std::uint16_t vk);
std::string parseChordKey(std::string_view name);
std::optional<ParsedGesture> parseGestureTrigger(std::string_view on);
// Empty when the parts make no trigger.
std::string formatGestureTrigger(MouseButton trigger, std::string_view stroke, MouseButton chord = MouseButton::Any,
    Modifiers modifiers = 0, std::string_view chordKey = {});
// Compact label for the HUD chip and rule tile: "↓→", "↓+左", "右+左", "右+Q", "侧1 ↑", "Shift ↓→".
std::wstring gestureBadge(std::string_view on, bool chinese);

struct ParsedWheel {
    MouseButton trigger = MouseButton::Any;
    bool up = true;
    Modifiers modifiers = 0;
    bool operator==(const ParsedWheel&) const = default;
};
std::optional<ParsedWheel> parseWheelTrigger(std::string_view on);
std::string formatWheelTrigger(MouseButton trigger, bool up, Modifiers modifiers = 0);

// What sets a rule off ("on"): a gesture drawn or chorded ("DR", "cw", "m:U",
// "D+l", "r:+l", "shift:DR"), the pointer pushed into a corner ("corner:tl" …) or rubbed
// along an edge ("edge:top" …), the wheel turned with the pointer pushed
// against an edge ("edgewheel:left:up" …, GitHub #570), the wheel turned with
// a trigger button held ("wheel:up" / "wheel:down" or "<btn>:wheel:up|down"),
// a shortcut pressed ("key:Ctrl+Alt+T"), or a button of the bar that comes up
// by words just selected ("bar:1" …, in the order of their numbers).
enum class TriggerKind { Gesture, Corner, Edge, EdgeWheel, Wheel, Key, Bar, Unknown };
TriggerKind triggerKind(std::string_view on);
inline constexpr std::string_view kCorners[] = {"corner:tl", "corner:tr", "corner:bl", "corner:br"};
inline constexpr std::string_view kEdges[] = {"edge:top", "edge:bottom", "edge:left", "edge:right"};
// The wheel at an edge: kEdges' order, up then down for each.
inline constexpr std::string_view kEdgeWheels[] = {"edgewheel:top:up", "edgewheel:top:down", "edgewheel:bottom:up",
    "edgewheel:bottom:down", "edgewheel:left:up", "edgewheel:left:down", "edgewheel:right:up", "edgewheel:right:down"};
// The trigger of the wheel turned at `edge` (an index into kEdges).
constexpr std::string_view edgeWheelTrigger(int edge, bool up)
{
    return kEdgeWheels[edge * 2 + (up ? 0 : 1)];
}
struct ParsedEdgeWheel {
    int edge = 0; // an index into kEdges
    bool up = true;
    bool operator==(const ParsedEdgeWheel&) const = default;
};
std::optional<ParsedEdgeWheel> parseEdgeWheelTrigger(std::string_view on);
inline constexpr std::string_view kWheelUp = "wheel:up";
inline constexpr std::string_view kWheelDown = "wheel:down";
inline constexpr std::string_view kKeyPrefix = "key:";
inline constexpr std::string_view kBarPrefix = "bar:";
inline constexpr int kMaxBarButtons = 8;
std::string barTrigger(int number); // 3 -> "bar:3"
int barNumber(std::string_view on); // "bar:3" -> 3; 0 when it is no button of the bar
// "↓→", "↓+左", "左上角", "上边", "贴着左边向上滚", "按住手势键向上滚", "Ctrl+Alt+T" …: the trigger as the hint and the settings name it.
std::wstring triggerTitle(std::string_view on, bool chinese);
// A shortcut as a trigger: "ctrl + alt+t" -> "key:Ctrl+Alt+T" (the modifiers
// in Windows' order Win, Ctrl, Alt, Shift, as the shortcut recorder writes
// them). Empty when it is no key, or one that would get in the way of
// typing: Ctrl, Alt or Win held with it, or F1 to F24 alone.
std::string keyTrigger(std::wstring_view keys);
// What RegisterHotKey takes for a "key:" trigger (MOD_ALT … without
// MOD_NOREPEAT, and the virtual key); false when it is none.
bool hotkeyOf(std::string_view on, unsigned* modifiers, unsigned* vk);
// Whether releasing the modifiers of a RegisterHotKey chord (whose main key
// Windows swallowed) could trigger a bare-modifier action in the foreground
// window (Alt menu bar / browser menu button, Win Start menu, Shift IME switch).
bool shortcutNeedsMask(unsigned modifiers) noexcept;

// A named group of programs (GitHub #826): rules targeting a group apply to
// every program listed in it, with lower priority than a single-program rule.
struct AppGroup {
    std::string id; // non-empty unique identifier (e.g. "g1")
    std::wstring name; // display name, cleaned with cleanName()
    std::vector<std::wstring> apps; // file names, lower case, ".exe" added
    bool operator==(const AppGroup&) const = default;
};

struct Rule {
    std::string on;
    // Only a gesture drawn: started in this corner of its screen (the
    // fifth of its width and height there).
    Zone where = Zone::Anywhere;
    // Only a gesture drawn or a shortcut: while words are selected in the
    // window under the pointer (a shortcut: in the window in front).
    bool selection = false;
    // Only a gesture drawn, the wheel or a shortcut: in these programs (file
    // names, lower case, ".exe" added); empty: in all of them (unless `group` is set).
    std::vector<std::wstring> apps;
    // Only a gesture drawn, the wheel or a shortcut: in this program group's id
    // (AppGroup::id); mutually exclusive with `apps`.
    std::string group;
    Action action;
    // Its own words for the hint, in place of the action's title ("上移段落"
    // for Ctrl+Up, GitHub #472): cleanName's; empty for none.
    std::wstring name;
    bool operator==(const Rule&) const = default;
    MouseButton triggerButton() const;
    // The keys a gesture is drawn with (none for the other triggers).
    Modifiers modifiers() const;
    // More specific rules win: single program (32) > multi-program (16) >
    // program group (8) > global (0), then trigger button (4) > selection (2) > corner (1).
    int specificity() const
    {
        const int scope = !apps.empty() ? (apps.size() == 1 ? 32 : 16) : (!group.empty() ? 8 : 0);
        return scope + (triggerButton() == MouseButton::Any ? 0 : 4) + (selection ? 2 : 0)
            + (where == Zone::Anywhere ? 0 : 1);
    }
    // Whether two rules are for the same thing (the later one replaces the other).
    bool sameCase(const Rule& other) const;
};

// Whether `rule` applies in `program` (a global rule, a direct app match, or a matching group).
bool ruleAppliesToProgram(const Rule& rule, std::wstring_view program, const std::vector<AppGroup>& groups = {});

// A rule's name as kept: trimmed, on one line (breaks and tabs are spaces, one between words),
// without control or invisible characters (zero width, direction marks), at
// most kMaxNameLength UTF-16 units and no half of a pair.
inline constexpr std::size_t kMaxNameLength = 32;
std::wstring cleanName(std::wstring_view text);
// What the hints say a rule does (the trail's, a corner's, a shortcut's):
// its name when it has one and its action reads, else the action's title
// (empty for Nothing). Not the card that asks first (关机 …): that one says
// what will be done.
std::wstring ruleTitle(const Rule& rule, bool chinese);

// Where and over what a trigger happens.
struct Context {
    Zone zone = Zone::Anywhere; // the corner of its screen a gesture was started in
    bool selection = false; // words selected in the window under the pointer
    std::wstring program; // that window's program, a file name in lower case
    MouseButton button = MouseButton::Any; // the trigger button held (Right/Middle/X1/X2), or Any
    // Ctrl, Alt, Shift held when it went down: only the gestures drawn with
    // exactly these keys hold (and no wheel rule).
    Modifiers modifiers = 0;
};

// The rule for `on` in `context`, the most specific that holds (for equally
// specific group rules, the group appearing later in `groups` wins; otherwise
// the first); null when none. The keys of a gesture are those in `on` and the context's.
const Rule* match(const std::vector<Rule>& rules, std::string_view on, const Context& context,
    const std::vector<AppGroup>& groups = {});
// What a drawing is taken as: `gesture` as it reads (Recognizer::gesture);
// when no rule holds for that and one does for `loose`, its long strokes
// alone (Recognizer::loose), that one. Drawn carelessly, a gesture lands on
// the nearest one that is set rather than on one that is not; a gesture
// that is set is never read as another. Before either: `shape`
// (Recognizer::shape) where a rule holds for it, so that a slant is one only
// for who set one, and only that way of the four, and a wide V is ↓↑ only
// for who set that.
std::string settled(const std::vector<Rule>& rules, const std::string& gesture, const std::string& loose, const Context& context,
    const std::string& shape = {}, const std::vector<AppGroup>& groups = {});
// Whether pressing `chord` right now (with `stroke` drawn so far while holding
// `context.button`) could trigger an active (non-Nothing) rule (either plain
// or with selected text).
bool chordMatches(const std::vector<Rule>& rules, std::string_view stroke, MouseButton chord, const Context& context,
    const std::vector<AppGroup>& groups = {});
// Whether pressing keyboard key `chordKey` right now (with `stroke` drawn so
// far while holding `context.button`) could trigger an active (non-Nothing) rule.
bool chordKeyMatches(const std::vector<Rule>& rules, std::string_view stroke, std::string_view chordKey, const Context& context,
    const std::vector<AppGroup>& groups = {});
// Whether any active (non-Nothing) rule uses a trigger-button + keyboard-key chord.
bool anyKeyChord(const std::vector<Rule>& rules);
// Whether a rule for words selected could hold for a gesture started with
// `prefix` (directions so far; empty: any) in `program`: then it is worth
// asking for the selection.
bool selectionMatters(const std::vector<Rule>& rules, std::string_view prefix, std::wstring_view program,
    MouseButton button = MouseButton::Any, Modifiers modifiers = 0, const std::vector<AppGroup>& groups = {});
// Whether a gesture drawn with `modifiers` held and `button` (Any: any) could
// do something in `program`: only then is a press with those keys taken
// (else Shift + right click, Ctrl + right drag and the like stay the
// program's).
bool modifiersMatter(const std::vector<Rule>& rules, Modifiers modifiers, MouseButton button, std::wstring_view program,
    const std::vector<AppGroup>& groups = {});
// Whether any rule that does something is set off by this kind of trigger:
// the corners and edges are watched only then.
bool anyFor(const std::vector<Rule>& rules, TriggerKind kind);

// Both the rules and program groups kept together in the setting "rules".
struct RulesData {
    std::vector<Rule> rules;
    std::vector<AppGroup> groups;
    bool operator==(const RulesData&) const = default;
};

// The rules kept in the setting "rules":
// {"version": 2, "rules": [{"on": "DR", "do": "close"}, {"on": "cw", "where": "br", "do": "shutdown"},
//  {"on": "D", "selection": true, "do": "copy"}, {"on": "L", "apps": ["photoshop.exe"], "keys": "Ctrl+Z"},
//  {"on": "UD", "group": "g1", "do": "refresh"},
//  {"on": "corner:tl", "open": "C:\\…"}, {"on": "edge:top", "type": "…"}, {"on": "R", "apps": [...]},
//  {"on": "9", "run": "ipconfig /all"}, {"on": "3", "run": "backup.bat", "hidden": true, "admin": true}],
//  "groups": [{"id": "g1", "name": "浏览器", "apps": ["chrome.exe", "msedge.exe"]}]}
// A rule may have a "name" ({"on": "ctrl:U", "keys": "Ctrl+Up", "name": "上移段落"}), shown by the hints.
// A rule with no "do", "keys", "open", "type" or "run" does nothing. Rules that
// do not read (or reference an unknown group) are left out.
std::string rulesJson(const std::vector<Rule>& rules, const std::vector<AppGroup>& groups = {});
// Null when the text is not this JSON at all (then the defaults hold).
std::optional<RulesData> parseRulesData(std::string_view json);
std::optional<std::vector<Rule>> parseRules(std::string_view json);
std::vector<Rule> defaultRules();

// The bar's buttons that do something, in their order.
std::vector<Rule> barButtons(const std::vector<Rule>& rules);
// What the bar holds when it is first turned on: 复制, 网页搜索, 翻译, 二维码.
std::vector<Rule> defaultBarRules();

// How long the pointer stays in a corner before its rule is done, ms: the
// default (GitHub #651: too soon for some hands, who meant 还原 and got 关闭
// at the same corner) and what the settings allow.
inline constexpr int kDefaultCornerDwellMs = 150;
inline constexpr int kMinCornerDwellMs = 100;
inline constexpr int kMaxCornerDwellMs = 2000;
constexpr int clampCornerDwell(int ms) noexcept
{
    return ms < kMinCornerDwellMs ? kMinCornerDwellMs : ms > kMaxCornerDwellMs ? kMaxCornerDwellMs : ms;
}

// A constrained modifier + mouse button combination for moving or resizing a
// window (GitHub #829). Bare buttons and Win are disallowed so normal clicks,
// selections and Windows shortcuts are never hijacked.
struct DragCombo {
    Modifiers modifiers = kModAlt;
    MouseButton button = MouseButton::Middle;
    bool operator==(const DragCombo&) const = default;
};

inline constexpr DragCombo kDefaultMoveCombo {kModAlt, MouseButton::Middle};
inline constexpr DragCombo kDefaultResizeCombo {kModAlt, MouseButton::Right};

constexpr bool isAllowedDragModifiers(Modifiers mods) noexcept
{
    return mods == kModAlt || mods == (kModCtrl | kModAlt) || mods == (kModCtrl | kModShift) || mods == (kModAlt | kModShift);
}

constexpr bool isAllowedDragButton(MouseButton button) noexcept
{
    return button == MouseButton::Left || button == MouseButton::Middle || button == MouseButton::Right
        || button == MouseButton::X1 || button == MouseButton::X2;
}

// "alt+middle", "ctrl+alt+left" (case-insensitive, spaces ignored) -> DragCombo;
// null when invalid or outside the allowed modifier/button set.
std::optional<DragCombo> parseDragCombo(std::string_view text);
DragCombo parseDragComboOr(std::string_view text, DragCombo fallback);
std::string formatDragCombo(DragCombo combo); // canonical "alt+middle", "ctrl+alt+left"
// When `preferred == taken`, picks another mouse button with the same modifiers.
DragCombo nonConflictingDragCombo(DragCombo preferred, DragCombo taken) noexcept;

struct Settings {
    std::vector<Rule> rules;
    std::vector<AppGroup> groups;
    std::vector<std::wstring> excluded; // programs whose windows keep trigger buttons
    // The corners and edges work in those programs too (they take nothing of
    // the program's: Photoshop's right button is its own, the volume at the
    // screen's edge is not). Off: left alone there as the gestures are.
    bool cornersInExcluded = false;
    int cornerDwellMs = kDefaultCornerDwellMs; // clampCornerDwell()
    std::vector<MouseButton> buttons = defaultTriggerButtons(); // enabled trigger buttons
    bool trail = true; // draw the line of the drag (and the mark at a screen's edge)
    // The words: what the drag will do, by the line's end, and the small notes ("Copied"). Apart from the
    // trail since #747; before, the trail's switch held both.
    bool hints = true;
    bool fullScreen = false; // gestures, corners and edges over a full-screen window too
    int brightnessStep = 5; // percent per BrightnessUp / BrightnessDown action (1..25)
    bool bar = false; // the bar of buttons by words just selected (划词工具条)
    bool barOnly = false;
    bool altDrag = false; // modifier + mouse button moves the window under the pointer (WindowDrag)
    DragCombo dragCombo = kDefaultMoveCombo; // Alt + middle by default (#717, #829)
    bool altResize = false; // modifier + mouse button resizes the window under the pointer (#829)
    DragCombo resizeCombo = kDefaultResizeCombo; // Alt + right by default (#829)
};

// Only the engine and the launcher's status list see this copy. Keep every
// configured rule and trigger button in the editor and in storage.
Settings activeSettings(Settings settings);

// ---- mouse button & chord state machine (hook thread) ----

struct SessionResult {
    enum class Event { None, Move, End, Cancel, Click, PressThrough, Wheel };
    bool swallow = false; // hook should return 1
    bool startHoldTimer = false;
    bool stopHoldTimer = false;
    bool longHold = false; // the hold timer started is the second, longer one (onHoldTimer())
    bool resetScreenWatches = false;
    bool watchScreen = false;
    bool cancelBefore = false; // cancel an earlier stale or gesturing session before proceeding
    bool startBeforeMove = false; // post kStart before kMove
    Event event = Event::None;
    MouseButton button = MouseButton::Any; // active trigger button for the emitted event
    std::string gesture; // for Move / End
    std::string loose; // for Move / End, drawn: its long strokes alone (settled())
    std::string shape; // ... and the slant or the V it is, when it is one (settled())
    bool wheelUp = false; // for Wheel
    int wheelNotches = 0; // for Wheel
};

// Pure-logic state machine for the low-level mouse hook: manages multi-button
// triggers (Right/Middle/X1/X2), plain click replay, hold-still pass-through,
// strokes, pure rockers, stroke+chord combos (with symmetric simultaneous
// release and repeat rockers), wheel gestures, and Esc / unmatched-left cancel.
class GestureSession {
public:
    // Held: still past the hold time with a chord or the wheel set for the
    // button: it waits for the second button, or a while for the wheel, and
    // goes through once the pointer moves.
    enum class State { Idle, Pressed, Held, Gesturing, Wheeling, Rocked, Through, Canceled };

    State state() const { return m_state; }
    MouseButton activeButton() const { return m_activeButton; }
    MouseButton chordButton() const { return m_chordButton; }
    bool wantsKeyHook() const noexcept
    {
        return m_keyChordsSet
            && (m_state == State::Pressed || m_state == State::Held || m_state == State::Gesturing || m_state == State::Rocked);
    }
    bool hasSwallowedKeys() const noexcept { return !m_swallowedKeys.empty(); }
    bool isKeySwallowed(std::uint16_t vk) const noexcept;
    void clearSwallowedKeys() { m_swallowedKeys.clear(); }

    // True when `btn` down should run eligibility checks (window/process/exclusions)
    // to potentially begin a new trigger session.
    bool wantsTriggerCheck(MouseButton btn, const std::vector<MouseButton>& enabledButtons, bool activeStillDown = true) const;

    SessionResult onButtonDown(MouseButton btn, int x, int y, int startDistance, int stroke, bool eligible,
        const Settings& settings, const Context& context, bool activeStillDown = true);
    SessionResult onButtonUp(MouseButton btn, int x, int y);
    SessionResult onKeyDown(std::uint16_t vk, bool wasDown, const Settings& settings, const Context& context);
    SessionResult onKeyUp(std::uint16_t vk);
    SessionResult onMove(int x, int y);
    SessionResult onWheel(int delta, bool hasWheelRules, const Settings& settings, const Context& context);
    SessionResult onHoldTimer();
    SessionResult onAbort();
    void reset();

private:
    void resetSession();
    State m_state = State::Idle;
    MouseButton m_activeButton = MouseButton::Any;
    MouseButton m_chordButton = MouseButton::Any;
    std::uint16_t m_chordKey = 0;
    std::string m_chordKeyName;
    std::string m_chordStroke;
    std::uint8_t m_swallowedButtons = 0;
    std::vector<std::uint16_t> m_swallowedKeys;
    int m_downX = 0;
    int m_downY = 0;
    int m_startDistance = 6;
    int m_wheelDelta = 0;
    bool m_chordsSet = false; // a chord is set for the button pressed, there: held still, it waits (State::Held)
    bool m_keyChordsSet = false; // a keyboard chord is set for the button pressed, there
    bool m_wheelSet = false; // ... the wheel is: it waits too, though not for good (SessionResult::longHold)
    Recognizer m_recognizer;
};

// "a.exe; B.EXE, c" -> {"a.exe", "b.exe", "c.exe"}: separated by ; , or
// line breaks, trimmed, lower case (ASCII), ".exe" added when there is no
// dot; a path counts by its file name.
std::vector<std::wstring> programList(std::wstring_view text);
// Whether `exe` (a file name or a path) is in the list.
bool listed(const std::vector<std::wstring>& list, std::wstring_view exe);
// The list as the setting keeps it: "a.exe;b.exe".
std::wstring programText(const std::vector<std::wstring>& list);
// The text of `list` with `exe` (a file name or a path) added; empty when it
// is in the list already or is no program name (nothing to keep).
std::wstring programTextWith(const std::vector<std::wstring>& list, std::wstring_view exe);

// ---- 1.0's settings ----

// The 1.0 setting keys of the seven gestures, their directions and default actions.
struct Slot {
    const char* key;
    const char* directions;
    const wchar_t* fallback;
};
const std::vector<Slot>& legacySlots();
// "↑←=Ctrl+Shift+T; DU = notepad.exe" -> {"UL": …, "DU": …}: 1.0's "more"
// setting, separated by ; or line breaks, each directions = action.
std::vector<std::pair<std::string, std::wstring>> parseMore(std::wstring_view text);
// The rules 1.0's settings meant: the defaults with the gestures written
// in its seven slots and "more" in place of the plain ones. Null when they
// are all as they came, so nothing needs keeping.
std::optional<std::vector<Rule>> migrate(const std::vector<std::pair<std::string, std::wstring>>& slots, std::wstring_view more);

// ---- the screen's corners and edges ----

struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

// Whether a window covers its screen as a full-screen program does (a game, a
// slide show, a video), where gestures are off. A maximized window that keeps
// its title bar or sizing border is not one, though it covers the screen too
// where the taskbar hides itself or on a screen without one: gestures did
// nothing in any program maximized there (GitHub #635).
constexpr bool coversAsFullScreen(const Rect& window, const Rect& screen, bool maximizedWithFrame)
{
    return !maximizedWithFrame && window.left <= screen.left && window.top <= screen.top && window.right >= screen.right
        && window.bottom >= screen.bottom;
}

// The screen the pointer is on and which of its sides end the desktop
// there (no other screen beyond them, where the pointer is): only those
// stop the pointer, so only those have corners and edges.
struct Screen {
    Rect bounds;
    bool hardLeft = false;
    bool hardTop = false;
    bool hardRight = false;
    bool hardBottom = false;
    double scale = 1.0; // its DPI / 96
};

// The corner a point is in on `screen` (Anywhere: none): the gesture zones,
// a fifth of its width and height.
Zone zoneAt(int x, int y, const Rect& screen);

// The pointer pushed into a corner: in it (2 pixels) for the dwell time (the
// setting, 150 ms to begin with). Once done, it waits for the pointer to go
// kRearm logical pixels away.
class CornerWatch {
public:
    static constexpr int kDwellMs = kDefaultCornerDwellMs;
    static constexpr int kRearm = 50;
    // A move. True when it just came into a corner: ask due() after the dwell time.
    bool move(int x, int y, const Screen& screen, std::int64_t ms);
    // The corner ("corner:tl" …) whose time has come (it has been in it for
    // `dwellMs`), empty for none.
    std::string_view due(std::int64_t ms, int dwellMs = kDwellMs);
    void reset();

private:
    int m_corner = -1; // index into kCorners while in one
    std::int64_t m_since = 0; // when it came into it
    int m_cornerX = 0;
    int m_cornerY = 0;
    int m_spent = -1; // the corner just done, until the pointer goes away from where it was
    int m_spentX = 0;
    int m_spentY = 0;
};

// The pointer rubbed along an edge: there and back, kTurns turns of it
// within kWithinMs, each leg kLeg logical pixels or more, all within kNear
// logical pixels of the edge. After one, nothing for kQuietMs.
class RubWatch {
public:
    static constexpr int kTurns = 3;
    static constexpr int kWithinMs = 1000;
    static constexpr int kLeg = 24;
    static constexpr int kNear = 6;
    static constexpr int kQuietMs = 1000;
    // A move: the edge ("edge:top" …) rubbed just now, empty for none.
    std::string_view move(int x, int y, const Screen& screen, std::int64_t ms);
    void reset();

private:
    int m_edge = -1; // index into kEdges
    int m_direction = 0; // along the edge: +1, -1, 0 (not yet)
    int m_anchor = 0; // where it came to the edge
    int m_extreme = 0; // the farthest along the current leg
    std::vector<std::int64_t> m_turns; // when it turned, the last kWithinMs
    std::int64_t m_quietUntil = 0;
};

// The side of its screen the pointer is pushed against, for the wheel turned
// there (GitHub #570): an index into kEdges, -1 for none. Against it: on its
// last two pixels, where a pointer pushed at the side stops (as a corner's),
// so the wheel over a scroll bar or a window's frame a little inside stays
// theirs. Only a side that ends the desktop; in a corner (two sides) none:
// that is the corner's.
int edgeTouched(int x, int y, const Screen& screen);

// Where the mark of an edge touched is drawn (EdgeMark): a short bar on the
// screen's last pixels there, centred on the pointer along the edge and kept
// within the screen. Screen pixels; `edge` an index into kEdges.
Rect edgeMarkRect(int edge, int x, int y, const Screen& screen);

// Whether the left button just selected words, as far as can be told without
// asking the program: dragged some way, double-clicked, or Shift+clicked,
// with the pointer for text (the I-beam) at one end of it. The bar of buttons
// comes up then. Nothing is read to find this out: asked for their selection,
// browsers would turn their accessibility on (docs/pitfalls.md).
class SelectWatch {
public:
    struct Limits {
        int drag = 6; // pixels moved for a drag
        int doubleX = 4; // how far apart the two presses of a double click may be
        int doubleY = 4;
        std::int64_t doubleMs = 500;
    };
    struct Span {
        int fromX = 0; // where the button went down
        int fromY = 0;
        int toX = 0; // and came up
        int toY = 0;
    };
    void down(int x, int y, std::int64_t ms, bool textPointer, bool shift, const Limits& limits);
    // The button let go: the span selected over, when it looks like one was.
    std::optional<Span> up(int x, int y, bool textPointer, const Limits& limits);
    void reset();

private:
    bool m_pressed = false;
    bool m_text = false; // the I-beam when it went down
    bool m_again = false; // a second press of a double click, or one with Shift
    bool m_before = false; // there was a press before, for a double click
    int m_x = 0;
    int m_y = 0;
    std::int64_t m_ms = 0;
};

// Whole notches of a wheel that may turn in parts (a touchpad, a wheel
// without steps): add() gives those reached with this turn, positive up.
// Turned the other way, or at another place (`where`), it starts again.
class WheelNotches {
public:
    static constexpr int kNotch = 120; // WHEEL_DELTA
    int add(int delta, int where);
    void reset();

private:
    int m_sum = 0;
    int m_where = -1;
};

// ---- modifier + mouse button: move or resize the window under the pointer ----

// The settings "altDrag" / "altResize" (GitHub #717, #829). The press is held
// back; once the pointer has gone `startDistance` pixels the window follows
// until the button is let go; let go before that, the click is sent on to the
// program; canceled with Esc, moves are ignored and the release is swallowed.
class WindowDrag {
public:
    enum class State { Idle, Pressed, Moving, Canceled };
    enum class Step { None, Begin, Move, End, Click, Cancel };

    State state() const noexcept { return m_state; }
    void press(int x, int y, int startDistance) noexcept;
    // The pointer moved: Begin once it has gone far enough, Move from then on.
    Step move(int x, int y) noexcept;
    // The button let go: End when moving, Click before moving, Cancel after cancel().
    Step release() noexcept;
    // Esc pressed while dragging: stop moving and swallow the eventual release.
    void cancel() noexcept;
    // The release never came (a secure desktop came up) or another button was
    // pressed: the window stays where it is.
    void drop() noexcept { m_state = State::Idle; }

private:
    State m_state = State::Idle;
    int m_x = 0;
    int m_y = 0;
    int m_start = 0;
};

// Where the pointer holds the window it moves: (x, y) from its corner, of
// `width` by `height`.
struct Grab {
    int x = 0;
    int y = 0;
    int width = 1;
    int height = 1;
};
// (x, y) in `window`, as that window will be once it is `width` by `height`
// (a maximized one restored): the same share of each side.
Grab grabAt(int x, int y, const Rect& window, int width, int height);
// Where the window goes with the pointer at (x, y) while it is `width` by
// `height`: what it is by now may differ (crossed to a screen of another
// DPI), and the same share of each side stays under the pointer.
Rect draggedTo(const Grab& grab, int x, int y, int width, int height);

// Which sides of a window a resize drag moves (bitmask, GitHub #829).
using ResizeEdges = std::uint8_t;
inline constexpr ResizeEdges kResizeLeft = 1;
inline constexpr ResizeEdges kResizeRight = 2;
inline constexpr ResizeEdges kResizeTop = 4;
inline constexpr ResizeEdges kResizeBottom = 8;

struct ResizeLimits {
    int minWidth = 120;
    int minHeight = 80;
    int maxWidth = 0; // <= 0: unconstrained
    int maxHeight = 0; // <= 0: unconstrained
};

struct ResizeGrab {
    Rect origin; // window rect when the resize began (restored on Esc)
    int downX = 0;
    int downY = 0;
    ResizeEdges edges = kResizeRight | kResizeBottom;
};

// 3x3 proportional hit-test inside `window`: outer thirds select their edges/corners;
// the center cell defaults to bottom-right so small windows never have overlapping edges.
ResizeEdges resizeEdgesAt(int x, int y, const Rect& window) noexcept;
// New window rect as the pointer moves from (grab.downX, grab.downY) to (x, y),
// clamping to `limits` while keeping the opposite anchor edges fixed.
Rect resizedTo(const ResizeGrab& grab, int x, int y, const ResizeLimits& limits = {}) noexcept;

} // namespace gestures
