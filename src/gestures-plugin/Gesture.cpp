#include "Gesture.h"

#include "winshun.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <span>
#include <utility>

namespace gestures {

namespace {

std::wstring trimmed(std::wstring_view text)
{
    const auto space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000; };
    std::size_t start = 0;
    std::size_t end = text.size();
    while (start < end && space(text[start]))
        ++start;
    while (end > start && space(text[end - 1]))
        --end;
    return std::wstring(text.substr(start, end - start));
}

// Lower case for ASCII letters only: what the names and keys are written in.
std::wstring lowered(std::wstring_view text)
{
    std::wstring out(text);
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return out;
}

const std::vector<BuiltinInfo> kBuiltins = {
    {Builtin::Back, "back", Category::Page, L"后退", L"Back"},
    {Builtin::Forward, "forward", Category::Page, L"前进", L"Forward"},
    {Builtin::Refresh, "refresh", Category::Page, L"刷新", L"Refresh"},
    {Builtin::Top, "top", Category::Page, L"回到顶部", L"To the top"},
    {Builtin::Bottom, "bottom", Category::Page, L"到底部", L"To the bottom"},
    {Builtin::NewTab, "newtab", Category::Tabs, L"新建标签页", L"New tab"},
    {Builtin::CloseTab, "closetab", Category::Tabs, L"关闭标签页", L"Close the tab"},
    {Builtin::ReopenTab, "reopentab", Category::Tabs, L"重新打开关掉的标签页", L"Reopen the closed tab"},
    {Builtin::PrevTab, "prevtab", Category::Tabs, L"上一个标签页", L"Previous tab"},
    {Builtin::NextTab, "nexttab", Category::Tabs, L"下一个标签页", L"Next tab"},
    {Builtin::Close, "close", Category::Window, L"关闭窗口", L"Close the window"},
    {Builtin::Minimize, "minimize", Category::Window, L"最小化", L"Minimize"},
    {Builtin::Maximize, "maximize", Category::Window, L"最大化或还原", L"Maximize or restore"},
    {Builtin::Topmost, "topmost", Category::Window, L"置顶或取消置顶", L"Keep on top, or not"},
    {Builtin::Desktop, "desktop", Category::Window, L"显示桌面", L"Show the desktop"},
    {Builtin::TaskView, "taskview", Category::Window, L"任务视图", L"Task view"},
    {Builtin::LastWindow, "lastwindow", Category::Window, L"切到上一个窗口", L"The window before"},
    {Builtin::ExcludeProgram, "excludeprogram", Category::Window, L"这个程序里不用手势", L"No gestures in this program"},
    {Builtin::Copy, "copy", Category::Text, L"复制", L"Copy"},
    {Builtin::Cut, "cut", Category::Text, L"剪切", L"Cut"},
    {Builtin::Paste, "paste", Category::Text, L"粘贴", L"Paste"},
    {Builtin::Undo, "undo", Category::Text, L"撤销", L"Undo"},
    {Builtin::Redo, "redo", Category::Text, L"重做", L"Redo"},
    {Builtin::SelectAll, "selectall", Category::Text, L"全选", L"Select all"},
    {Builtin::WebSearch, "websearch", Category::Text, L"网页搜索", L"Search the web"},
    {Builtin::FindInWinShun, "findwinshun", Category::Text, L"用 Win顺 搜", L"Find with WinShun"},
    {Builtin::Translate, "translate", Category::Text, L"翻译", L"Translate"},
    {Builtin::QrCode, "qrcode", Category::Text, L"生成二维码", L"Show a QR code"},
    {Builtin::ChineseAmount, "chineseamount", Category::Text, L"大写金额", L"Chinese RMB uppercase"},
    {Builtin::LeftClick, "leftclick", Category::Mouse, L"左键单击", L"Left click"},
    {Builtin::RightClick, "rightclick", Category::Mouse, L"右键单击", L"Right click"},
    {Builtin::MiddleClick, "middleclick", Category::Mouse, L"中键单击", L"Middle click"},
    {Builtin::MouseBack, "mouseback", Category::Mouse, L"鼠标后退键", L"Back button"},
    {Builtin::MouseForward, "mouseforward", Category::Mouse, L"鼠标前进键", L"Forward button"},
    {Builtin::WheelUp, "wheelup", Category::Mouse, L"滚轮向上一格", L"Wheel up one notch"},
    {Builtin::WheelDown, "wheeldown", Category::Mouse, L"滚轮向下一格", L"Wheel down one notch"},
    {Builtin::ScrollUp, "scrollup", Category::Mouse, L"向上滚五格", L"Scroll up five notches"},
    {Builtin::ScrollDown, "scrolldown", Category::Mouse, L"向下滚五格", L"Scroll down five notches"},
    {Builtin::Search, "search", Category::WinShun, L"Win顺 搜索框", L"WinShun search"},
    {Builtin::Screenshot, "screenshot", Category::WinShun, L"截图", L"Screenshot"},
    {Builtin::PinPicture, "pin", Category::WinShun, L"贴图", L"Pin a picture"},
    {Builtin::ReadText, "ocr", Category::WinShun, L"识别文字", L"Read text on screen"},
    {Builtin::Mute, "mute", Category::System, L"静音", L"Mute"},
    {Builtin::VolumeUp, "volumeup", Category::System, L"音量加", L"Volume up"},
    {Builtin::VolumeDown, "volumedown", Category::System, L"音量减", L"Volume down"},
    {Builtin::BrightnessUp, "brightnessup", Category::System, L"亮度加", L"Brightness up"},
    {Builtin::BrightnessDown, "brightnessdown", Category::System, L"亮度减", L"Brightness down"},
    {Builtin::PlayPause, "playpause", Category::System, L"播放或暂停", L"Play or pause"},
    {Builtin::NextTrack, "nexttrack", Category::System, L"下一首", L"Next track"},
    {Builtin::PrevTrack, "prevtrack", Category::System, L"上一首", L"Previous track"},
    {Builtin::Lock, "lock", Category::System, L"锁屏", L"Lock"},
    {Builtin::ScreenOff, "screenoff", Category::System, L"关闭屏幕", L"Turn the screen off"},
    {Builtin::Sleep, "sleep", Category::System, L"睡眠", L"Sleep"},
    {Builtin::Shutdown, "shutdown", Category::System, L"关机", L"Shut down"},
    {Builtin::Restart, "restart", Category::System, L"重启", L"Restart"},
    {Builtin::SignOut, "signout", Category::System, L"注销", L"Sign out"},
};

// Other names 1.0's settings took (and some one may well write).
struct Alias {
    const wchar_t* text;
    Builtin builtin;
};
const Alias kAliases[] = {
    {L"返回", Builtin::Back}, {L"顶部", Builtin::Top}, {L"底部", Builtin::Bottom}, {L"关闭", Builtin::Close},
    {L"关闭标签", Builtin::CloseTab}, {L"最大化", Builtin::Maximize}, {L"搜索框", Builtin::Search},
    {L"打开搜索框", Builtin::Search}, {L"win顺", Builtin::Search}, {L"置顶", Builtin::Topmost},
    {L"新标签页", Builtin::NewTab}, {L"重新打开标签页", Builtin::ReopenTab}, {L"播放", Builtin::PlayPause},
    {L"暂停", Builtin::PlayPause}, {L"搜索", Builtin::WebSearch}, {L"关屏", Builtin::ScreenOff},
};

struct KeyName {
    const wchar_t* text;
    std::uint16_t vk;
};

const KeyName kKeys[] = {
    {L"left", VK_LEFT}, {L"right", VK_RIGHT}, {L"up", VK_UP}, {L"down", VK_DOWN},
    {L"home", VK_HOME}, {L"end", VK_END}, {L"pgup", VK_PRIOR}, {L"pageup", VK_PRIOR}, {L"pgdn", VK_NEXT},
    {L"pgdown", VK_NEXT}, {L"pagedown", VK_NEXT}, {L"enter", VK_RETURN}, {L"return", VK_RETURN}, {L"esc", VK_ESCAPE},
    {L"escape", VK_ESCAPE}, {L"tab", VK_TAB}, {L"space", VK_SPACE}, {L"backspace", VK_BACK},
    {L"delete", VK_DELETE}, {L"del", VK_DELETE}, {L"insert", VK_INSERT}, {L"ins", VK_INSERT},
    {L"apps", VK_APPS}, {L"menu", VK_APPS}, {L"printscreen", VK_SNAPSHOT}, {L"prtsc", VK_SNAPSHOT},
    {L"browserback", VK_BROWSER_BACK}, {L"browserforward", VK_BROWSER_FORWARD},
    {L"volumeup", VK_VOLUME_UP}, {L"volumedown", VK_VOLUME_DOWN}, {L"mute", VK_VOLUME_MUTE},
    {L"playpause", VK_MEDIA_PLAY_PAUSE}, {L"nexttrack", VK_MEDIA_NEXT_TRACK}, {L"prevtrack", VK_MEDIA_PREV_TRACK},
    {L"←", VK_LEFT}, {L"→", VK_RIGHT}, {L"↑", VK_UP}, {L"↓", VK_DOWN},
    {L"-", VK_OEM_MINUS}, {L"=", VK_OEM_PLUS}, {L",", VK_OEM_COMMA}, {L".", VK_OEM_PERIOD},
    {L"/", VK_OEM_2}, {L";", VK_OEM_1}, {L"[", VK_OEM_4}, {L"]", VK_OEM_6}, {L"`", VK_OEM_3},
    {L"'", VK_OEM_7}, {L"\\", VK_OEM_5},
};

std::uint16_t modifierKey(const std::wstring& token)
{
    if (token == L"ctrl" || token == L"control" || token == L"ctl")
        return VK_CONTROL;
    if (token == L"shift")
        return VK_SHIFT;
    if (token == L"alt")
        return VK_MENU;
    if (token == L"win" || token == L"windows")
        return VK_LWIN;
    return 0;
}

std::uint16_t plainKey(const std::wstring& token)
{
    if (token.size() == 1) {
        const wchar_t c = token[0];
        if (c >= L'a' && c <= L'z')
            return static_cast<std::uint16_t>(c - L'a' + 'A');
        if (c >= L'0' && c <= L'9')
            return static_cast<std::uint16_t>(c);
    }
    if (token.size() >= 2 && token[0] == L'f' && std::all_of(token.begin() + 1, token.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
        const int n = std::wcstol(token.c_str() + 1, nullptr, 10);
        if (n >= 1 && n <= 24)
            return static_cast<std::uint16_t>(VK_F1 + n - 1);
    }
    for (const KeyName& k : kKeys) {
        if (token == k.text)
            return k.vk;
    }
    return 0;
}

// "Ctrl+Shift+T" -> {VK_CONTROL, VK_SHIFT, 'T'}: modifiers, then one key.
bool parseKeys(const std::wstring& text, std::vector<std::uint16_t>& keys)
{
    std::vector<std::wstring> tokens;
    std::wstring token;
    for (const wchar_t c : text) {
        if (c == L'+' && !trimmed(token).empty()) {
            tokens.push_back(lowered(trimmed(token)));
            token.clear();
        } else {
            token += c;
        }
    }
    tokens.push_back(lowered(trimmed(token)));
    keys.clear();
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].empty())
            return false;
        const bool last = i + 1 == tokens.size();
        if (const std::uint16_t m = modifierKey(tokens[i]); m != 0 && !last) {
            if (std::ranges::find(keys, m) != keys.end())
                return false;
            keys.push_back(m);
            continue;
        }
        if (!last)
            return false;
        const std::uint16_t vk = tokens[i] == L"+" ? std::uint16_t(VK_OEM_PLUS) : plainKey(tokens[i]);
        if (vk == 0)
            return false;
        keys.push_back(vk);
    }
    return !keys.empty();
}

bool endsWith(const std::wstring& text, std::wstring_view end)
{
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

std::wstring withoutQuotes(std::wstring text)
{
    text = trimmed(text);
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = trimmed(std::wstring_view(text).substr(1, text.size() - 2));
    return text;
}

// A stroke as kept: one to kMaxDirections of L R U D, no letter twice in a
// row; or a circle; or one slant.
bool validStroke(std::string_view on)
{
    if (on == kClockwise || on == kCounterClockwise || isSlant(on))
        return true;
    if (on.empty() || on.size() > kMaxDirections)
        return false;
    for (std::size_t i = 0; i < on.size(); ++i) {
        if (on[i] != 'L' && on[i] != 'R' && on[i] != 'U' && on[i] != 'D')
            return false;
        if (i > 0 && on[i] == on[i - 1])
            return false;
    }
    return true;
}

std::optional<MouseButton> buttonByShortId(std::string_view id)
{
    if (id == "r")
        return MouseButton::Right;
    if (id == "m")
        return MouseButton::Middle;
    if (id == "x1")
        return MouseButton::X1;
    if (id == "x2")
        return MouseButton::X2;
    if (id == "l")
        return MouseButton::Left;
    return std::nullopt;
}

std::uint8_t buttonBit(MouseButton button)
{
    return button == MouseButton::Any ? 0 : static_cast<std::uint8_t>(1u << static_cast<unsigned>(button));
}

bool sameApps(std::vector<std::wstring> a, std::vector<std::wstring> b)
{
    std::ranges::sort(a);
    std::ranges::sort(b);
    return a == b;
}

int indexOf(std::span<const std::string_view> list, std::string_view value)
{
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i] == value)
            return static_cast<int>(i);
    }
    return -1;
}

Rule plainRule(std::string on, Action action)
{
    Rule r;
    r.on = std::move(on);
    r.action = std::move(action);
    return r;
}

// The rule for `on` everywhere, with nothing more to it, made or replaced;
// a rule that does nothing is taken out instead (nothing set: the same).
void setPlain(std::vector<Rule>& rules, const std::string& on, Action action)
{
    const auto plain = [&](const Rule& r) { return r.on == on && r.where == Zone::Anywhere && !r.selection && r.apps.empty() && r.group.empty(); };
    const auto found = std::ranges::find_if(rules, plain);
    if (action.kind == Action::Kind::Nothing) {
        if (found != rules.end())
            rules.erase(found);
        return;
    }
    if (found != rules.end())
        found->action = std::move(action);
    else
        rules.push_back(plainRule(on, std::move(action)));
}

} // namespace

// ---- what is drawn ----

namespace {

// Of a stroke of a shape (Recognizer::shape): the most that the hooks about
// it may be, and how much of it says where it goes: not the last of it, a
// flick outwards is part of that end.
constexpr double kFlick = 0.3;
constexpr double kBody = 0.85;

} // namespace

void Recognizer::reset(int x, int y, int stroke)
{
    m_x = m_startX = m_lastX = m_segmentX = m_left = m_right = x;
    m_y = m_startY = m_lastY = m_segmentY = m_top = m_bottom = y;
    m_stroke = std::max(stroke, 4);
    m_directions.clear();
    m_strokes.clear();
    m_tail = 0;
    m_hasHeading = false;
    m_heading = 0;
    m_turned = 0;
    m_trail.assign(1, {x, y});
}

bool Recognizer::add(int x, int y)
{
    const std::string before = gesture();
    advance(x, y);
    return gesture() != before;
}

void Recognizer::advance(int x, int y)
{
    m_lastX = x;
    m_lastY = y;
    m_left = std::min(m_left, x);
    m_right = std::max(m_right, x);
    m_top = std::min(m_top, y);
    m_bottom = std::max(m_bottom, y);

    // The turning, from segment to segment of half a stroke: a circle turns
    // a little at each; a sharp turn back (a zigzag) is no part of one.
    const int sx = x - m_segmentX;
    const int sy = y - m_segmentY;
    const int half = m_stroke / 2;
    if (sx * sx + sy * sy >= half * half) {
        const double heading = std::atan2(static_cast<double>(sy), static_cast<double>(sx));
        if (m_hasHeading) {
            double turn = heading - m_heading;
            while (turn > std::numbers::pi)
                turn -= 2 * std::numbers::pi;
            while (turn <= -std::numbers::pi)
                turn += 2 * std::numbers::pi;
            if (std::abs(turn) < 2 * std::numbers::pi / 3)
                m_turned += turn;
        }
        m_heading = heading;
        m_hasHeading = true;
        m_segmentX = x;
        m_segmentY = y;
        if (m_trail.size() <= kTrailMost)
            m_trail.emplace_back(x, y);
    }

    const int dx = x - m_x;
    const int dy = y - m_y;
    const int ax = std::abs(dx);
    const int ay = std::abs(dy);
    if (std::max(ax, ay) >= m_stroke) {
        char d = 0;
        // Clearly more along one axis: a quarter more (about 39 degrees off
        // it at most). A slant in between moves the point on once it is long.
        if (ax * 4 > ay * 5)
            d = dx > 0 ? 'R' : 'L';
        else if (ay * 4 > ax * 5)
            d = dy > 0 ? 'D' : 'U';
        if (d != 0) {
            m_x = x;
            m_y = y;
            if (m_directions.empty() || m_directions.back() != d) {
                m_directions += d;
                m_strokes.push_back({d, 0});
            }
            m_strokes.back().length += d == 'L' || d == 'R' ? ax : ay;
        } else if (std::max(ax, ay) >= m_stroke * 3) {
            m_x = x;
            m_y = y;
        }
    }
    m_tail = 0;
    if (!m_strokes.empty()) {
        switch (m_strokes.back().direction) {
        case 'L': m_tail = std::max(m_x - x, 0); break;
        case 'R': m_tail = std::max(x - m_x, 0); break;
        case 'U': m_tail = std::max(m_y - y, 0); break;
        default: m_tail = std::max(y - m_y, 0); break;
        }
    }
}

std::string_view Recognizer::circle() const
{
    constexpr double kFullTurn = 300.0 / 180.0 * std::numbers::pi;
    if (std::abs(m_turned) < kFullTurn)
        return {};
    const int w = m_right - m_left;
    const int h = m_bottom - m_top;
    const int small = std::min(w, h);
    const int large = std::max(w, h);
    if (small < 2 * m_stroke || large > 3 * small)
        return {};
    const double away = std::hypot(static_cast<double>(m_lastX - m_startX), static_cast<double>(m_lastY - m_startY));
    if (away > 0.45 * large)
        return {};
    return m_turned > 0 ? kClockwise : kCounterClockwise;
}

std::string Recognizer::strokes(int share) const
{
    if (m_strokes.size() <= 1)
        return m_directions;
    // Again once strokes have joined across one left out (a wobble halfway
    // down a stroke): what is left is measured against the whole of it.
    std::vector<Stroke> kept = m_strokes;
    if (!kept.empty())
        kept.back().length += m_tail;
    for (;;) {
        int longest = 0;
        for (const Stroke& s : kept)
            longest = std::max(longest, s.length);
        std::vector<Stroke> next;
        for (std::size_t i = 0; i < kept.size(); ++i) {
            const Stroke& s = kept[i];
            // Between two strokes the same way it is measured against both: without it they are one.
            const bool across = i > 0 && i + 1 < kept.size() && kept[i - 1].direction == kept[i + 1].direction;
            if (s.length * share < std::max(longest, across ? kept[i - 1].length + kept[i + 1].length : 0))
                continue;
            if (!next.empty() && next.back().direction == s.direction)
                next.back().length += s.length;
            else
                next.push_back(s);
        }
        if (next.size() == kept.size())
            break;
        kept = std::move(next);
    }
    std::string out;
    for (const Stroke& s : kept)
        out += s.direction;
    return out;
}

std::string Recognizer::gesture() const
{
    if (const std::string_view c = circle(); !c.empty())
        return std::string(c);
    return strokes(kHookShare);
}

std::string Recognizer::loose() const
{
    if (const std::string_view c = circle(); !c.empty())
        return std::string(c);
    return strokes(kLooseShare);
}

std::vector<std::pair<int, int>> Recognizer::wholeTrail() const
{
    if (m_trail.empty() || m_trail.size() > kTrailMost)
        return {};
    std::vector<std::pair<int, int>> points = m_trail;
    if (points.back() != std::pair {m_lastX, m_lastY})
        points.emplace_back(m_lastX, m_lastY);
    return points;
}

std::string Recognizer::slant() const
{
    const std::vector<std::pair<int, int>> points = wholeTrail();
    if (points.empty())
        return {};
    const auto from = [&](std::size_t i) {
        return std::hypot(static_cast<double>(points[i].first - m_startX), static_cast<double>(points[i].second - m_startY));
    };
    const auto step = [&](std::size_t i) { // from the point before
        return std::hypot(static_cast<double>(points[i].first - points[i - 1].first),
            static_cast<double>(points[i].second - points[i - 1].second));
    };
    // Where it was farthest from its start: the stroke's end. What came
    // after is the way back of a V (no slant), or the flick of letting go.
    std::size_t farthest = 0;
    double farthestSquared = 0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const double dx = double(points[i].first) - m_startX;
        const double dy = double(points[i].second) - m_startY;
        const double squared = dx * dx + dy * dy;
        if (squared > farthestSquared) {
            farthestSquared = squared;
            farthest = i;
        }
    }
    const double reach = from(farthest);
    if (reach < m_stroke)
        return {};
    double after = 0;
    for (std::size_t i = farthest + 1; i < points.size(); ++i)
        after += step(i);
    if (after > kFlick * reach)
        return {};
    // Its direction, and straight that far: a ↓→ with arms alike ends 0.71 of
    // its way off, a curve less than this.
    constexpr double kStraight = 0.92;
    std::size_t body = farthest;
    while (body > 1 && from(body) > kBody * reach)
        --body;
    double way = 0;
    for (std::size_t i = 1; i <= body; ++i)
        way += step(i);
    if (from(body) < kStraight * way)
        return {};
    const int dx = points[body].first - m_startX;
    const int dy = points[body].second - m_startY;
    const int along = std::max(std::abs(dx), std::abs(dy));
    const int across = std::min(std::abs(dx), std::abs(dy));
    // Within 22.5 degrees of the diagonal (tan 22.5° = 0.414): the eighth of
    // the circle that is nearer to it than to either axis.
    if (across * 1000 < along * 414)
        return {};
    return dx > 0 ? (dy > 0 ? "3" : "9") : (dy > 0 ? "1" : "7");
}

std::string Recognizer::vee() const
{
    const std::vector<std::pair<int, int>> points = wholeTrail();
    if (points.empty())
        return {};
    const auto apart = [&](std::size_t a, std::size_t b) {
        return std::hypot(static_cast<double>(points[a].first - points[b].first), static_cast<double>(points[a].second - points[b].second));
    };
    const auto way = [&](std::size_t from, std::size_t to) {
        double gone = 0;
        for (std::size_t i = from; i < to; ++i)
            gone += apart(i, i + 1);
        return gone;
    };
    // An arm is straight when it is nowhere off its line by more than a
    // seventh of its length (a flat bottom or a bowl is), and does not go
    // back and forth along it. Not by its way alone: a hand's shake makes
    // that longer, and one V in thirty was none for it.
    const auto straight = [&](std::size_t from, std::size_t to) {
        const double length = apart(from, to);
        if (length < 0.8 * way(from, to))
            return false;
        const double dx = points[to].first - points[from].first;
        const double dy = points[to].second - points[from].second;
        for (std::size_t i = from; i < to; ++i) {
            const double off = dx * (points[i].second - points[from].second) - dy * (points[i].first - points[from].first);
            if (std::abs(off) * 7 > length * length)
                return false;
        }
        return true;
    };
    constexpr double kWidest = std::numbers::pi / 3; // off the vertical
    constexpr double kAlike = std::numbers::pi / 6; // between one arm and the other: the two of a ↓→ are 90 degrees apart
    for (const int down : {1, -1}) { // a V; one upside down
        // Its tip, the lowest it went (the highest), and the arms' ends: the
        // farthest from the tip on either side, what is beyond them a hook.
        std::size_t tip = 0;
        for (std::size_t i = 1; i < points.size(); ++i) {
            if (points[i].second * down > points[tip].second * down)
                tip = i;
        }
        if (tip == 0 || tip + 1 == points.size())
            continue; // An endpoint leaves one arm with zero length.
        std::size_t start = tip;
        std::size_t end = tip;
        for (std::size_t i = 0; i < points.size(); ++i) {
            std::size_t& side = i < tip ? start : end;
            if (apart(i, tip) > apart(side, tip))
                side = i;
        }
        const double first = apart(start, tip);
        const double second = apart(tip, end);
        const double longer = std::max(first, second);
        if (std::min(first, second) < std::max(2.0 * m_stroke, longer / 2))
            continue;
        if (way(0, start) + way(end, points.size() - 1) > kFlick * longer)
            continue;
        while (start + 1 < tip && apart(start, tip) > kBody * first)
            ++start;
        while (end - 1 > tip && apart(tip, end) > kBody * second)
            --end;
        if (!straight(start, tip) || !straight(tip, end))
            continue;
        // Off the vertical, to the right positive: an arm down to the right
        // and one up to the right lean the same way.
        const auto lean = [&](std::size_t from, std::size_t to) {
            return std::atan2(static_cast<double>(points[to].first - points[from].first),
                std::abs(static_cast<double>(points[to].second - points[from].second)));
        };
        const double in = lean(start, tip);
        const double out = lean(tip, end);
        if (in * out > 0 && std::max(std::abs(in), std::abs(out)) <= kWidest && std::abs(in - out) <= kAlike)
            return down > 0 ? "DU" : "UD";
    }
    return {};
}

std::string Recognizer::shape() const
{
    std::string slanted = slant();
    return slanted.empty() ? vee() : slanted;
}

std::string arrows(std::string_view gesture)
{
    if (gesture == kClockwise)
        return "\xE2\x86\xBB"; // ↻
    if (gesture == kCounterClockwise)
        return "\xE2\x86\xBA"; // ↺
    if (isSlant(gesture)) {
        switch (gesture.front()) {
        case '7': return "\xE2\x86\x96"; // ↖
        case '9': return "\xE2\x86\x97"; // ↗
        case '3': return "\xE2\x86\x98"; // ↘
        default: return "\xE2\x86\x99"; // ↙
        }
    }
    std::string out;
    for (const char d : gesture) {
        switch (d) {
        case 'L': out += "\xE2\x86\x90"; break; // ←
        case 'U': out += "\xE2\x86\x91"; break; // ↑
        case 'R': out += "\xE2\x86\x92"; break; // →
        case 'D': out += "\xE2\x86\x93"; break; // ↓
        default: break;
        }
    }
    return out;
}

std::string parseDirections(std::wstring_view text)
{
    const std::wstring whole = lowered(trimmed(text));
    if (whole == L"\x21BB" || whole == L"cw" || whole == L"顺时针" || whole == L"顺时针画圈" || whole == L"画圈")
        return std::string(kClockwise);
    if (whole == L"\x21BA" || whole == L"ccw" || whole == L"逆时针" || whole == L"逆时针画圈")
        return std::string(kCounterClockwise);
    // A slant: its arrow or its digit, and nothing with it.
    if (whole.size() == 1) {
        switch (whole.front()) {
        case 0x2196: case L'7': return "7"; // ↖
        case 0x2197: case L'9': return "9"; // ↗
        case 0x2198: case L'3': return "3"; // ↘
        case 0x2199: case L'1': return "1"; // ↙
        default: break;
        }
    }
    std::string out;
    for (const wchar_t c : text) {
        char d = 0;
        switch (c) {
        case L'L': case L'l': case 0x2190: case L'左': d = 'L'; break;
        case L'U': case L'u': case 0x2191: case L'上': d = 'U'; break;
        case L'R': case L'r': case 0x2192: case L'右': d = 'R'; break;
        case L'D': case L'd': case 0x2193: case L'下': d = 'D'; break;
        case L' ': case L'\t': case L'-': case 0x3000: continue;
        default: return {};
        }
        if (!out.empty() && out.back() == d)
            return {}; // the same twice is one direction: a typo
        out += d;
    }
    return out.size() <= kMaxDirections ? out : std::string();
}

// ---- what a rule does ----

const std::vector<BuiltinInfo>& builtins()
{
    return kBuiltins;
}

const BuiltinInfo& info(Builtin builtin)
{
    for (const BuiltinInfo& b : kBuiltins) {
        if (b.builtin == builtin)
            return b;
    }
    return kBuiltins.front();
}

std::optional<Builtin> builtinById(std::string_view id)
{
    for (const BuiltinInfo& b : kBuiltins) {
        if (id == b.id)
            return b.builtin;
    }
    return std::nullopt;
}

const wchar_t* categoryTitle(Category category, bool chinese)
{
    switch (category) {
    case Category::Page: return chinese ? L"网页" : L"Pages";
    case Category::Tabs: return chinese ? L"标签页" : L"Tabs";
    case Category::Window: return chinese ? L"窗口" : L"Windows";
    case Category::Text: return chinese ? L"文字" : L"Text";
    case Category::Mouse: return chinese ? L"鼠标" : L"Mouse";
    case Category::WinShun: return L"Win顺";
    case Category::System: return chinese ? L"系统" : L"System";
    }
    return L"";
}

bool takesSelection(Builtin builtin)
{
    return builtin == Builtin::WebSearch || builtin == Builtin::FindInWinShun || builtin == Builtin::Translate
        || builtin == Builtin::QrCode || builtin == Builtin::ChineseAmount;
}

int wheelNotches(Builtin builtin)
{
    switch (builtin) {
    case Builtin::WheelUp: return 1;
    case Builtin::WheelDown: return -1;
    case Builtin::ScrollUp: return 5;
    case Builtin::ScrollDown: return -5;
    default: return 0;
    }
}

const char* screenshotItem(Builtin builtin)
{
    switch (builtin) {
    case Builtin::Screenshot: return "start";
    case Builtin::PinPicture: return "last";
    case Builtin::ReadText: return "ocr";
    default: return nullptr;
    }
}

bool asksFirst(Builtin builtin)
{
    return builtin == Builtin::Shutdown || builtin == Builtin::Restart || builtin == Builtin::SignOut || builtin == Builtin::Sleep;
}

Action builtinAction(Builtin builtin)
{
    Action a;
    a.kind = Action::Kind::Builtin;
    a.builtin = builtin;
    return a;
}

Action keysAction(std::wstring_view written)
{
    Action a;
    a.text = trimmed(written);
    if (a.text.empty())
        return a;
    a.kind = parseKeys(a.text, a.keys) ? Action::Kind::Keys : Action::Kind::Invalid;
    if (a.kind == Action::Kind::Invalid)
        a.keys.clear();
    return a;
}

Action openAction(std::wstring_view written)
{
    Action a;
    a.text = trimmed(written);
    a.target = withoutQuotes(a.text);
    if (!a.target.empty())
        a.kind = Action::Kind::Open;
    return a;
}

Action typeAction(std::wstring_view words)
{
    Action a;
    if (words.empty())
        return a;
    a.kind = Action::Kind::Type;
    a.target = std::wstring(words);
    a.text = a.target;
    return a;
}

Action parseAction(std::wstring_view written)
{
    Action a;
    a.text = trimmed(written);
    if (a.text.empty())
        return a;
    const std::wstring low = lowered(a.text);
    for (const BuiltinInfo& b : kBuiltins) {
        if (low == lowered(b.zh) || low == winshun::wide(b.id))
            return builtinAction(b.builtin);
    }
    for (const Alias& n : kAliases) {
        if (low == n.text)
            return builtinAction(n.builtin);
    }
    const bool pathLike = low.find_first_of(L"\\/:") != std::wstring::npos || low.front() == L'"' || endsWith(low, L".exe")
        || endsWith(low, L".lnk") || endsWith(low, L".bat") || endsWith(low, L".cmd");
    // A lone / or : is a key; "Ctrl+/" too.
    if (pathLike && a.text.size() > 1 && a.text.find(L'+') == std::wstring::npos)
        return openAction(a.text);
    if (Action keys = keysAction(a.text); keys.kind == Action::Kind::Keys)
        return keys;
    if (pathLike)
        return openAction(a.text);
    a.kind = Action::Kind::Invalid;
    return a;
}

Action runAction(std::wstring_view line, bool hidden, bool admin)
{
    Action a;
    a.text = trimmed(line);
    if (a.text.empty())
        return a;
    a.kind = Action::Kind::Run;
    a.target = a.text;
    a.hidden = hidden;
    a.admin = admin;
    return a;
}

namespace {

// `words` on one line and cut to `most` characters (never inside a surrogate
// pair), with "…" when cut.
std::wstring shortened(std::wstring_view words, std::size_t most)
{
    std::wstring out;
    for (const wchar_t c : words) {
        if (out.size() >= most) {
            if (!out.empty() && IS_HIGH_SURROGATE(out.back()))
                out.pop_back();
            out += L"…";
            break;
        }
        out += c == L'\r' || c == L'\n' || c == L'\t' ? L' ' : c;
    }
    return out;
}

// The words selected as one line: every run of spaces and line breaks one
// space, none at the ends.
std::wstring oneLine(std::wstring_view words)
{
    std::wstring out;
    bool space = false;
    for (const wchar_t c : words) {
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000) {
            space = !out.empty();
            continue;
        }
        if (space)
            out += L' ';
        space = false;
        out += c;
    }
    return out;
}

std::wstring percentEncoded(std::wstring_view text)
{
    std::wstring encoded;
    for (const char c : winshun::utf8(std::wstring(text))) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') || byte == '-'
            || byte == '_' || byte == '.' || byte == '~') {
            encoded += static_cast<wchar_t>(byte);
        } else {
            constexpr wchar_t kHex[] = L"0123456789ABCDEF";
            encoded += L'%';
            encoded += kHex[byte >> 4];
            encoded += kHex[byte & 15];
        }
    }
    return encoded;
}

std::wstring replaceMarks(std::wstring_view text,
    std::span<const std::pair<std::wstring_view, std::wstring>> marks)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        bool matched = false;
        for (const auto& [mark, value] : marks) {
            if (!mark.empty() && text.substr(i, mark.size()) == mark) {
                out += value;
                i += mark.size();
                matched = true;
                break;
            }
        }
        if (!matched)
            out += text[i++];
    }
    return out;
}

} // namespace

bool isWebAddress(std::wstring_view target)
{
    const std::wstring low = lowered(std::wstring(target.substr(0, 8)));
    return low.starts_with(L"http://") || low.starts_with(L"https://");
}

bool worthLookingUp(std::wstring_view words)
{
    constexpr std::size_t kMost = 40;
    while (!words.empty() && (words.front() == L' ' || words.front() == L'\t'))
        words.remove_prefix(1);
    while (!words.empty() && (words.back() == L' ' || words.back() == L'\t'))
        words.remove_suffix(1);
    return !words.empty() && words.size() <= kMost && words.find_first_of(L"\r\n") == std::wstring_view::npos;
}

bool needsWords(const Action& action)
{
    switch (action.kind) {
    case Action::Kind::Builtin:
        return takesSelection(action.builtin);
    case Action::Kind::Open:
    case Action::Kind::Run:
        return action.target.find(kQueryMark) != std::wstring::npos;
    default:
        return false;
    }
}

bool needsProcessPath(const Action& action)
{
    if (action.kind != Action::Kind::Open && action.kind != Action::Kind::Run)
        return false;
    return action.target.find(kProcessPathMark) != std::wstring::npos
        || action.target.find(kProcessDirMark) != std::wstring::npos;
}

std::wstring processDirOf(std::wstring_view processPath)
{
    const std::size_t slash = processPath.find_last_of(L"\\/");
    if (slash == std::wstring_view::npos || slash == 0)
        return {};
    if (slash == 1 && (processPath[0] == L'\\' || processPath[0] == L'/'))
        return {};
    if (slash == 2 && processPath[1] == L':')
        return std::wstring(processPath.substr(0, 3));
    std::size_t end = slash;
    while (end > 0 && (processPath[end - 1] == L'\\' || processPath[end - 1] == L'/'))
        --end;
    if (end == 0)
        return {};
    if (end == 2 && processPath[1] == L':')
        return std::wstring(processPath.substr(0, 3));
    return std::wstring(processPath.substr(0, end));
}

std::wstring addressWithWords(std::wstring_view address, std::wstring_view words)
{
    const std::pair<std::wstring_view, std::wstring> marks[] = {
        {kQueryMark, percentEncoded(oneLine(words))},
    };
    return replaceMarks(address, marks);
}

std::wstring addressWithVars(std::wstring_view address, std::wstring_view words, std::wstring_view processPath)
{
    const std::pair<std::wstring_view, std::wstring> marks[] = {
        {kQueryMark, percentEncoded(oneLine(words))},
        {kProcessPathMark, percentEncoded(processPath)},
        {kProcessDirMark, percentEncoded(processDirOf(processPath))},
    };
    return replaceMarks(address, marks);
}

std::wstring pathWithWords(std::wstring_view path, std::wstring_view words)
{
    const std::pair<std::wstring_view, std::wstring> marks[] = {
        {kQueryMark, oneLine(words)},
    };
    return replaceMarks(path, marks);
}

std::wstring pathWithVars(std::wstring_view path, std::wstring_view words, std::wstring_view processPath)
{
    const std::pair<std::wstring_view, std::wstring> marks[] = {
        {kQueryMark, oneLine(words)},
        {kProcessPathMark, std::wstring(processPath)},
        {kProcessDirMark, processDirOf(processPath)},
    };
    return replaceMarks(path, marks);
}

std::wstring commandWithProcess(std::wstring_view line, std::wstring_view processPath)
{
    const std::pair<std::wstring_view, std::wstring> marks[] = {
        {kProcessPathMark, std::wstring(processPath)},
        {kProcessDirMark, processDirOf(processPath)},
    };
    return replaceMarks(line, marks);
}

const std::vector<Place>& places()
{
    static const std::vector<Place> all {
        {L"shell:Downloads", L"下载", L"Downloads", L"打开下载文件夹", L"Open Downloads"},
        {L"shell:Desktop", L"桌面", L"Desktop", L"打开桌面文件夹", L"Open the Desktop folder"},
        {L"shell:Personal", L"文档", L"Documents", L"打开文档文件夹", L"Open Documents"},
        {L"shell:MyComputerFolder", L"此电脑", L"This PC", L"打开此电脑", L"Open This PC"},
        {L"shell:RecycleBinFolder", L"回收站", L"Recycle Bin", L"打开回收站", L"Open the Recycle Bin"},
    };
    return all;
}

const Place* placeFor(std::wstring_view target)
{
    const std::wstring low = lowered(std::wstring(target));
    for (const Place& place : places()) {
        if (low == lowered(place.target))
            return &place;
    }
    return nullptr;
}

std::wstring actionTitle(const Action& action, bool chinese)
{
    switch (action.kind) {
    case Action::Kind::Nothing:
        return {};
    case Action::Kind::Builtin:
        return chinese ? info(action.builtin).zh : info(action.builtin).en;
    case Action::Kind::Keys:
        return action.text;
    case Action::Kind::Open: {
        if (const Place* place = placeFor(action.target))
            return chinese ? place->zhTitle : place->enTitle;
        if (isWebAddress(action.target)) {
            // An address that takes the words is a search on that site.
            if (needsWords(action)) {
                const std::size_t from = action.target.find(L"://") + 3;
                const std::wstring site = action.target.substr(from, action.target.find_first_of(L"/?#", from) - from);
                return chinese ? L"在 " + site + L" 搜索" : L"Search " + site;
            }
            return (chinese ? L"打开 " : L"Open ") + action.target;
        }
        // A file or folder by its own name (a folder's path may end in \).
        std::wstring path = action.target;
        while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/'))
            path.pop_back();
        const std::size_t slash = path.find_last_of(L"\\/");
        const bool named = slash != std::wstring::npos && slash + 1 < path.size();
        return (chinese ? L"打开 " : L"Open ") + (named && path.find(L"://") == std::wstring::npos ? path.substr(slash + 1) : path);
    }
    case Action::Kind::Type: {
        const std::wstring words = shortened(action.target, 12);
        return chinese ? L"输入「" + words + L"」" : L"Type “" + words + L"”";
    }
    case Action::Kind::Run:
        return (chinese ? L"运行 " : L"Run ") + shortened(action.target, 24);
    case Action::Kind::Invalid:
        return (chinese ? L"看不懂：" : L"Not understood: ") + action.text;
    }
    return {};
}

// ---- mouse buttons ----

const char* buttonId(MouseButton button)
{
    switch (button) {
    case MouseButton::Any: return "";
    case MouseButton::Right: return "right";
    case MouseButton::Middle: return "middle";
    case MouseButton::X1: return "x1";
    case MouseButton::X2: return "x2";
    case MouseButton::Left: return "left";
    }
    return "";
}

const char* buttonShortId(MouseButton button)
{
    switch (button) {
    case MouseButton::Any: return "";
    case MouseButton::Right: return "r";
    case MouseButton::Middle: return "m";
    case MouseButton::X1: return "x1";
    case MouseButton::X2: return "x2";
    case MouseButton::Left: return "l";
    }
    return "";
}

std::optional<MouseButton> buttonById(std::string_view id)
{
    std::string low;
    low.reserve(id.size());
    for (const char c : id) {
        if (c >= 'A' && c <= 'Z')
            low += static_cast<char>(c - 'A' + 'a');
        else if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            low += c;
    }
    if (low == "right" || low == "r")
        return MouseButton::Right;
    if (low == "middle" || low == "m")
        return MouseButton::Middle;
    if (low == "x1" || low == "back")
        return MouseButton::X1;
    if (low == "x2" || low == "forward")
        return MouseButton::X2;
    if (low == "left" || low == "l")
        return MouseButton::Left;
    return std::nullopt;
}

bool isTriggerButton(MouseButton button)
{
    return button == MouseButton::Right || button == MouseButton::Middle || button == MouseButton::X1 || button == MouseButton::X2;
}

std::vector<MouseButton> defaultTriggerButtons()
{
    return {MouseButton::Right};
}

std::vector<MouseButton> parseTriggerButtons(std::string_view text)
{
    std::uint8_t seen = 0;
    std::string token;
    const auto flush = [&] {
        if (const auto btn = buttonById(token); btn && isTriggerButton(*btn))
            seen |= buttonBit(*btn);
        token.clear();
    };
    for (const char c : text) {
        if (c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            flush();
        else
            token += c;
    }
    flush();
    std::vector<MouseButton> out;
    for (const MouseButton b : {MouseButton::Right, MouseButton::Middle, MouseButton::X1, MouseButton::X2}) {
        if (seen & buttonBit(b))
            out.push_back(b);
    }
    if (out.empty())
        return defaultTriggerButtons();
    return out;
}

std::string formatTriggerButtons(const std::vector<MouseButton>& buttons)
{
    std::uint8_t seen = 0;
    for (const MouseButton b : buttons) {
        if (isTriggerButton(b))
            seen |= buttonBit(b);
    }
    std::string out;
    for (const MouseButton b : {MouseButton::Right, MouseButton::Middle, MouseButton::X1, MouseButton::X2}) {
        if (seen & buttonBit(b)) {
            if (!out.empty())
                out += ',';
            out += buttonId(b);
        }
    }
    return out.empty() ? std::string(buttonId(MouseButton::Right)) : out;
}

bool hasTriggerButton(const std::vector<MouseButton>& buttons, MouseButton button)
{
    return isTriggerButton(button) && std::ranges::find(buttons, button) != buttons.end();
}

const wchar_t* buttonTitle(MouseButton button, bool chinese)
{
    switch (button) {
    case MouseButton::Any: return chinese ? L"任意触发键" : L"Any trigger button";
    case MouseButton::Right: return chinese ? L"右键" : L"Right button";
    case MouseButton::Middle: return chinese ? L"中键" : L"Middle button";
    case MouseButton::X1: return chinese ? L"侧键（后退）" : L"Side 1 (Back)";
    case MouseButton::X2: return chinese ? L"侧键（前进）" : L"Side 2 (Forward)";
    case MouseButton::Left: return chinese ? L"左键" : L"Left button";
    }
    return L"";
}

const wchar_t* buttonShortTitle(MouseButton button, bool chinese)
{
    switch (button) {
    case MouseButton::Any: return L"";
    case MouseButton::Right: return chinese ? L"右" : L"R";
    case MouseButton::Middle: return chinese ? L"中" : L"M";
    case MouseButton::X1: return chinese ? L"侧1" : L"X1";
    case MouseButton::X2: return chinese ? L"侧2" : L"X2";
    case MouseButton::Left: return chinese ? L"左" : L"L";
    }
    return L"";
}

// ---- keys held with the button ----

namespace {

constexpr Modifiers kAllModifiers = kModCtrl | kModAlt | kModShift;

struct ModifierName {
    Modifiers bit;
    std::string_view id;
    const wchar_t* title;
};
// In Windows' order, as shortcuts are written.
constexpr ModifierName kModifierNames[] = {
    {kModCtrl, "ctrl", L"Ctrl"},
    {kModAlt, "alt", L"Alt"},
    {kModShift, "shift", L"Shift"},
};

} // namespace

std::string modifiersId(Modifiers modifiers)
{
    std::string out;
    for (const ModifierName& m : kModifierNames) {
        if (modifiers & m.bit) {
            if (!out.empty())
                out += '+';
            out += m.id;
        }
    }
    return out;
}

std::optional<Modifiers> parseModifiers(std::string_view id)
{
    Modifiers out = 0;
    std::string token;
    const auto take = [&]() -> bool {
        for (const ModifierName& m : kModifierNames) {
            if (token == m.id) {
                if (out & m.bit)
                    return false; // twice
                out |= m.bit;
                token.clear();
                return true;
            }
        }
        return false;
    };
    for (const char c : id) {
        if (c == '+') {
            if (!take())
                return std::nullopt;
        } else {
            token += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    if (!take())
        return std::nullopt;
    return out;
}

std::wstring modifiersTitle(Modifiers modifiers)
{
    std::wstring out;
    for (const ModifierName& m : kModifierNames) {
        if (modifiers & m.bit) {
            if (!out.empty())
                out += L'+';
            out += m.title;
        }
    }
    return out;
}

// ---- the rules ----

const char* zoneId(Zone zone)
{
    switch (zone) {
    case Zone::Anywhere: return "";
    case Zone::TopLeft: return "tl";
    case Zone::TopRight: return "tr";
    case Zone::BottomLeft: return "bl";
    case Zone::BottomRight: return "br";
    }
    return "";
}

std::optional<Zone> zoneById(std::string_view id)
{
    for (const Zone z : {Zone::Anywhere, Zone::TopLeft, Zone::TopRight, Zone::BottomLeft, Zone::BottomRight}) {
        if (id == zoneId(z))
            return z;
    }
    return std::nullopt;
}

const wchar_t* zoneTitle(Zone zone, bool chinese)
{
    switch (zone) {
    case Zone::Anywhere: return L"";
    case Zone::TopLeft: return chinese ? L"左上角" : L"Top left";
    case Zone::TopRight: return chinese ? L"右上角" : L"Top right";
    case Zone::BottomLeft: return chinese ? L"左下角" : L"Bottom left";
    case Zone::BottomRight: return chinese ? L"右下角" : L"Bottom right";
    }
    return L"";
}

std::string chordKeyName(std::uint16_t vk)
{
    if (vk >= 'A' && vk <= 'Z')
        return std::string(1, static_cast<char>(vk));
    if (vk >= '0' && vk <= '9')
        return std::string(1, static_cast<char>(vk));
    if (vk >= VK_F1 && vk <= VK_F24)
        return "F" + std::to_string(vk - VK_F1 + 1);
    switch (vk) {
    case VK_LEFT: return "Left";
    case VK_RIGHT: return "Right";
    case VK_UP: return "Up";
    case VK_DOWN: return "Down";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "PgUp";
    case VK_NEXT: return "PgDn";
    case VK_RETURN: return "Enter";
    case VK_TAB: return "Tab";
    case VK_SPACE: return "Space";
    case VK_BACK: return "Backspace";
    case VK_DELETE: return "Delete";
    case VK_INSERT: return "Insert";
    case VK_OEM_MINUS: return "-";
    case VK_OEM_PLUS: return "=";
    case VK_OEM_COMMA: return ",";
    case VK_OEM_PERIOD: return ".";
    case VK_OEM_2: return "/";
    case VK_OEM_1: return ";";
    case VK_OEM_4: return "[";
    case VK_OEM_6: return "]";
    case VK_OEM_3: return "`";
    case VK_OEM_7: return "'";
    case VK_OEM_5: return "\\";
    default: return {};
    }
}

std::string parseChordKey(std::string_view name)
{
    const std::wstring low = lowered(trimmed(winshun::wide(std::string(name))));
    if (low.empty())
        return {};
    const std::uint16_t vk = plainKey(low);
    return vk ? chordKeyName(vk) : std::string();
}

std::optional<ParsedGesture> parseGestureTrigger(std::string_view on)
{
    if (on.empty())
        return std::nullopt;
    ParsedGesture out;
    // Before the stroke: the keys held ("shift:"), then the trigger button ("r:"), each optional.
    // Only consume a leading segment before ':' when it actually names modifiers or a trigger button,
    // so "+k:Q" (which starts with "+k:") falls straight through to body parsing.
    const auto takeTrigger = [&](std::string_view head) {
        const auto btn = buttonByShortId(head);
        if (!btn || !isTriggerButton(*btn))
            return false;
        out.trigger = *btn;
        return true;
    };
    if (std::size_t colon = on.find(':'); colon != std::string_view::npos) {
        const std::string_view head = on.substr(0, colon);
        if (takeTrigger(head)) {
            on.remove_prefix(colon + 1);
        } else if (const auto keys = parseModifiers(head)) {
            out.modifiers = *keys;
            on.remove_prefix(colon + 1);
            if (const std::size_t nextColon = on.find(':'); nextColon != std::string_view::npos) {
                if (takeTrigger(on.substr(0, nextColon)))
                    on.remove_prefix(nextColon + 1);
            }
        }
    }
    if (const std::size_t plus = on.find('+'); plus != std::string_view::npos) {
        const std::string_view suffix = on.substr(plus + 1);
        if (suffix.starts_with("k:")) {
            const std::string key = parseChordKey(suffix.substr(2));
            if (key.empty())
                return std::nullopt;
            out.chordKey = key;
            on = on.substr(0, plus);
        } else {
            if (suffix.find('+') != std::string_view::npos || suffix.find(':') != std::string_view::npos)
                return std::nullopt;
            const auto chord = buttonByShortId(suffix);
            if (!chord)
                return std::nullopt;
            out.chord = *chord;
            on = on.substr(0, plus);
        }
    }
    if (on.find(':') != std::string_view::npos)
        return std::nullopt;
    if (out.trigger != MouseButton::Any && out.chord == out.trigger)
        return std::nullopt;
    const bool hasChord = out.chord != MouseButton::Any || !out.chordKey.empty();
    if (!hasChord) {
        if (!validStroke(on))
            return std::nullopt;
    } else if (!on.empty() && !validStroke(on)) {
        return std::nullopt;
    }
    out.stroke = std::string(on);
    return out;
}

std::string formatGestureTrigger(MouseButton trigger, std::string_view stroke, MouseButton chord, Modifiers modifiers,
    std::string_view chordKey)
{
    if ((trigger != MouseButton::Any && !isTriggerButton(trigger)) || (modifiers & ~kAllModifiers))
        return {};
    if (chord != MouseButton::Any && !chordKey.empty())
        return {};
    if (trigger != MouseButton::Any && chord == trigger)
        return {};
    std::string key;
    if (!chordKey.empty()) {
        key = parseChordKey(chordKey);
        if (key.empty())
            return {};
    }
    const bool hasChord = chord != MouseButton::Any || !key.empty();
    if (!hasChord) {
        if (!validStroke(stroke))
            return {};
    } else if (!stroke.empty() && !validStroke(stroke)) {
        return {};
    }
    std::string out;
    if (modifiers != 0) {
        out += modifiersId(modifiers);
        out += ':';
    }
    if (trigger != MouseButton::Any) {
        out += buttonShortId(trigger);
        out += ':';
    }
    out += stroke;
    if (chord != MouseButton::Any) {
        out += '+';
        out += buttonShortId(chord);
    } else if (!key.empty()) {
        out += "+k:";
        out += key;
    }
    return out;
}

std::wstring gestureBadge(std::string_view on, bool chinese)
{
    const auto parsed = parseGestureTrigger(on);
    if (!parsed)
        return winshun::wide(arrows(on));
    std::wstring out;
    if (parsed->trigger != MouseButton::Any)
        out += buttonShortTitle(parsed->trigger, chinese);
    if (!parsed->stroke.empty()) {
        if (!out.empty())
            out += L' ';
        out += winshun::wide(arrows(parsed->stroke));
    }
    if (parsed->chord != MouseButton::Any) {
        out += L'+';
        out += buttonShortTitle(parsed->chord, chinese);
    } else if (!parsed->chordKey.empty()) {
        out += L'+';
        out += winshun::wide(parsed->chordKey);
    }
    // The keys before it, a space apart ("Shift +左", not "Shift+左": a chord is not a key).
    if (parsed->modifiers != 0)
        out = modifiersTitle(parsed->modifiers) + L' ' + out;
    return out;
}

std::optional<ParsedWheel> parseWheelTrigger(std::string_view on)
{
    if (on == kWheelUp)
        return ParsedWheel {MouseButton::Any, true, 0};
    if (on == kWheelDown)
        return ParsedWheel {MouseButton::Any, false, 0};
    Modifiers modifiers = 0;
    MouseButton trigger = MouseButton::Any;
    const auto parseTail = [&](std::string_view rest) -> std::optional<ParsedWheel> {
        if (rest == kWheelUp)
            return ParsedWheel {trigger, true, modifiers};
        if (rest == kWheelDown)
            return ParsedWheel {trigger, false, modifiers};
        return std::nullopt;
    };
    const std::size_t colon = on.find(':');
    if (colon == std::string_view::npos)
        return std::nullopt;
    const std::string_view head = on.substr(0, colon);
    std::string_view rest = on.substr(colon + 1);
    if (const auto btn = buttonByShortId(head)) {
        if (!isTriggerButton(*btn))
            return std::nullopt;
        trigger = *btn;
        return parseTail(rest);
    }
    if (const auto keys = parseModifiers(head)) {
        modifiers = *keys;
        if (auto direct = parseTail(rest))
            return direct;
        const std::size_t nextColon = rest.find(':');
        if (nextColon == std::string_view::npos)
            return std::nullopt;
        const auto btn = buttonByShortId(rest.substr(0, nextColon));
        if (!btn || !isTriggerButton(*btn))
            return std::nullopt;
        trigger = *btn;
        return parseTail(rest.substr(nextColon + 1));
    }
    return std::nullopt;
}

std::string formatWheelTrigger(MouseButton trigger, bool up, Modifiers modifiers)
{
    if ((trigger != MouseButton::Any && !isTriggerButton(trigger)) || (modifiers & ~kAllModifiers))
        return {};
    std::string out;
    if (modifiers != 0) {
        out += modifiersId(modifiers);
        out += ':';
    }
    if (trigger != MouseButton::Any) {
        out += buttonShortId(trigger);
        out += ':';
    }
    out += up ? kWheelUp : kWheelDown;
    return out;
}

std::optional<ParsedEdgeWheel> parseEdgeWheelTrigger(std::string_view on)
{
    const int i = indexOf(kEdgeWheels, on);
    return i >= 0 ? std::optional(ParsedEdgeWheel {i / 2, i % 2 == 0}) : std::nullopt;
}

TriggerKind triggerKind(std::string_view on)
{
    if (indexOf(kCorners, on) >= 0)
        return TriggerKind::Corner;
    if (indexOf(kEdges, on) >= 0)
        return TriggerKind::Edge;
    if (indexOf(kEdgeWheels, on) >= 0)
        return TriggerKind::EdgeWheel;
    if (parseWheelTrigger(on).has_value())
        return TriggerKind::Wheel;
    if (on.starts_with(kKeyPrefix)) // only as keyTrigger writes it
        return keyTrigger(winshun::wide(std::string(on.substr(kKeyPrefix.size())))) == on ? TriggerKind::Key : TriggerKind::Unknown;
    if (on.starts_with(kBarPrefix))
        return barNumber(on) ? TriggerKind::Bar : TriggerKind::Unknown;
    return parseGestureTrigger(on).has_value() ? TriggerKind::Gesture : TriggerKind::Unknown;
}

std::string barTrigger(int number)
{
    return std::string(kBarPrefix) + std::to_string(number);
}

int barNumber(std::string_view on)
{
    for (int n = 1; n <= kMaxBarButtons; ++n) {
        if (on == barTrigger(n))
            return n;
    }
    return 0;
}

std::vector<Rule> barButtons(const std::vector<Rule>& rules)
{
    std::vector<Rule> buttons;
    for (int n = 1; n <= kMaxBarButtons; ++n) {
        const std::string on = barTrigger(n);
        const auto it = std::ranges::find_if(rules, [&](const Rule& r) {
            return r.on == on && r.action.kind != Action::Kind::Nothing && r.action.kind != Action::Kind::Invalid;
        });
        if (it != rules.end())
            buttons.push_back(*it);
    }
    return buttons;
}

Settings activeSettings(Settings settings)
{
    if (settings.barOnly) {
        settings.buttons.clear();
        settings.rules = barButtons(settings.rules);
        settings.groups.clear();
    }
    return settings;
}

void SelectWatch::down(int x, int y, std::int64_t ms, bool textPointer, bool shift, const Limits& limits)
{
    const bool twice = m_before && ms - m_ms <= limits.doubleMs && std::abs(x - m_x) <= limits.doubleX
        && std::abs(y - m_y) <= limits.doubleY;
    m_again = twice || shift;
    m_pressed = m_before = true;
    m_text = textPointer;
    m_x = x;
    m_y = y;
    m_ms = ms;
}

std::optional<SelectWatch::Span> SelectWatch::up(int x, int y, bool textPointer, const Limits& limits)
{
    if (!m_pressed)
        return std::nullopt;
    m_pressed = false;
    const bool dragged = std::abs(x - m_x) >= limits.drag || std::abs(y - m_y) >= limits.drag;
    if (dragged)
        m_before = false; // a drag is no first press of a double click
    if ((!dragged && !m_again) || (!m_text && !textPointer))
        return std::nullopt;
    return Span {m_x, m_y, x, y};
}

void SelectWatch::reset()
{
    m_pressed = m_before = false;
}

std::string keyTrigger(std::wstring_view keys)
{
    std::vector<std::uint16_t> vks;
    if (!parseKeys(std::wstring(keys), vks))
        return {};
    const std::uint16_t key = vks.back();
    const auto held = [&](std::uint16_t vk) { return std::find(vks.begin(), vks.end() - 1, vk) != vks.end() - 1; };
    if (key == VK_CONTROL || key == VK_SHIFT || key == VK_MENU || key == VK_LWIN)
        return {}; // a modifier alone
    const bool function = key >= VK_F1 && key <= VK_F24;
    if (!function && !held(VK_CONTROL) && !held(VK_MENU) && !held(VK_LWIN))
        return {};
    // The key as it was written (parseKeys read it), its first letter up: "T", "F5", "Space", "/".
    const std::size_t plus = keys.size() > 1 && keys.back() == L'+' ? keys.size() - 1 : keys.find_last_of(L'+');
    std::wstring name = trimmed(plus == std::wstring_view::npos ? keys : keys.substr(plus + 1));
    if (name.empty())
        name = L"+";
    name = lowered(name);
    if (name == L"pgdown")
        name = L"pgdn"; // The shared recorder's spelling uses the existing saved trigger.
    if (!name.empty() && name[0] >= L'a' && name[0] <= L'z')
        name[0] = static_cast<wchar_t>(name[0] - L'a' + L'A');
    std::wstring out;
    for (const auto& [vk, word] : {std::pair {std::uint16_t(VK_LWIN), L"Win"}, std::pair {std::uint16_t(VK_CONTROL), L"Ctrl"},
             std::pair {std::uint16_t(VK_MENU), L"Alt"}, std::pair {std::uint16_t(VK_SHIFT), L"Shift"}}) {
        if (held(vk))
            out += std::wstring(word) + L"+";
    }
    return std::string(kKeyPrefix) + winshun::utf8(out + name);
}

bool hotkeyOf(std::string_view on, unsigned* modifiers, unsigned* vk)
{
    if (triggerKind(on) != TriggerKind::Key)
        return false;
    std::vector<std::uint16_t> vks;
    if (!parseKeys(winshun::wide(std::string(on.substr(kKeyPrefix.size()))), vks))
        return false;
    unsigned mods = 0;
    for (std::size_t i = 0; i + 1 < vks.size(); ++i) {
        switch (vks[i]) {
        case VK_CONTROL: mods |= MOD_CONTROL; break;
        case VK_SHIFT: mods |= MOD_SHIFT; break;
        case VK_MENU: mods |= MOD_ALT; break;
        case VK_LWIN: mods |= MOD_WIN; break;
        default: break;
        }
    }
    *modifiers = mods;
    *vk = vks.back();
    return true;
}

bool shortcutNeedsMask(unsigned modifiers) noexcept
{
    return (modifiers & (MOD_ALT | MOD_WIN | MOD_SHIFT)) != 0;
}

std::wstring triggerTitle(std::string_view on, bool chinese)
{
    static constexpr const wchar_t* kCornerTitles[2][4] = {
        {L"Top left corner", L"Top right corner", L"Bottom left corner", L"Bottom right corner"},
        {L"左上角", L"右上角", L"左下角", L"右下角"},
    };
    static constexpr const wchar_t* kEdgeTitles[2][4] = {
        {L"Top edge", L"Bottom edge", L"Left edge", L"Right edge"},
        {L"上边", L"下边", L"左边", L"右边"},
    };
    if (const int i = indexOf(kCorners, on); i >= 0)
        return kCornerTitles[chinese][i];
    if (const int i = indexOf(kEdges, on); i >= 0)
        return kEdgeTitles[chinese][i];
    if (const auto e = parseEdgeWheelTrigger(on)) {
        const std::wstring edge = kEdgeTitles[chinese][e->edge];
        if (chinese)
            return L"贴着" + edge + (e->up ? L"向上滚" : L"向下滚");
        return edge + (e->up ? L" + wheel up" : L" + wheel down");
    }
    if (const auto w = parseWheelTrigger(on)) {
        const std::wstring keys = modifiersTitle(w->modifiers);
        if (w->trigger == MouseButton::Any) {
            if (!keys.empty()) {
                if (w->up)
                    return chinese ? L"按住 " + keys + L" 和手势键向上滚" : keys + L" + trigger + wheel up";
                return chinese ? L"按住 " + keys + L" 和手势键向下滚" : keys + L" + trigger + wheel down";
            }
            if (w->up)
                return chinese ? L"按住手势键向上滚" : L"Hold trigger + wheel up";
            return chinese ? L"按住手势键向下滚" : L"Hold trigger + wheel down";
        }
        const std::wstring btn = buttonTitle(w->trigger, chinese);
        if (!keys.empty()) {
            if (w->up)
                return chinese ? L"按住 " + keys + L" 和" + btn + L"向上滚" : keys + L" + " + btn + L" + wheel up";
            return chinese ? L"按住 " + keys + L" 和" + btn + L"向下滚" : keys + L" + " + btn + L" + wheel down";
        }
        if (w->up)
            return chinese ? L"按住" + btn + L"向上滚" : btn + L" + wheel up";
        return chinese ? L"按住" + btn + L"向下滚" : btn + L" + wheel down";
    }
    if (on.starts_with(kKeyPrefix))
        return winshun::wide(std::string(on.substr(kKeyPrefix.size())));
    if (barNumber(on))
        return chinese ? L"划词工具条" : L"Selection bar";
    return gestureBadge(on, chinese);
}

MouseButton Rule::triggerButton() const
{
    if (const auto g = parseGestureTrigger(on))
        return g->trigger;
    if (const auto w = parseWheelTrigger(on))
        return w->trigger;
    return MouseButton::Any;
}

Modifiers Rule::modifiers() const
{
    if (const auto g = parseGestureTrigger(on))
        return g->modifiers;
    if (const auto w = parseWheelTrigger(on))
        return w->modifiers;
    return Modifiers {0};
}

std::wstring cleanName(std::wstring_view text)
{
    const auto invisible = [](wchar_t c) {
        return c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xAD || (c >= 0x200B && c <= 0x200F)
            || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF;
    };
    std::wstring name;
    for (const wchar_t c : text) {
        const bool space = c == L' ' || c == L'\r' || c == L'\n' || c == L'\t' || c == 0x2028 || c == 0x2029;
        if (space) {
            if (!name.empty() && name.back() != L' ') // one between words
                name += L' ';
        } else if (!invisible(c)) {
            name += c;
        }
    }
    name = trimmed(name);
    if (name.size() > kMaxNameLength) {
        std::size_t cut = kMaxNameLength;
        if (name[cut - 1] >= 0xD800 && name[cut - 1] <= 0xDBFF) // the first half of a pair
            --cut;
        name = trimmed(name.substr(0, cut));
    }
    return name;
}

std::wstring ruleTitle(const Rule& rule, bool chinese)
{
    const Action::Kind kind = rule.action.kind;
    if (!rule.name.empty() && kind != Action::Kind::Nothing && kind != Action::Kind::Invalid)
        return rule.name;
    return actionTitle(rule.action, chinese);
}

bool Rule::sameCase(const Rule& other) const
{
    return on == other.on && where == other.where && selection == other.selection && group == other.group && sameApps(apps, other.apps);
}

namespace {

int groupIndex(const std::vector<AppGroup>& groups, std::string_view id)
{
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (groups[i].id == id)
            return static_cast<int>(i);
    }
    return -1;
}

} // namespace

bool ruleAppliesToProgram(const Rule& rule, std::wstring_view program, const std::vector<AppGroup>& groups)
{
    if (!rule.apps.empty())
        return listed(rule.apps, program);
    if (!rule.group.empty()) {
        const int idx = groupIndex(groups, rule.group);
        return idx >= 0 && listed(groups[static_cast<std::size_t>(idx)].apps, program);
    }
    return true;
}

std::string settled(const std::vector<Rule>& rules, const std::string& gesture, const std::string& loose, const Context& context,
    const std::string& shape, const std::vector<AppGroup>& groups)
{
    if (!shape.empty() && match(rules, shape, context, groups))
        return shape;
    if (loose.empty() || loose == gesture || match(rules, gesture, context, groups) || !match(rules, loose, context, groups))
        return gesture;
    return loose;
}

const Rule* match(const std::vector<Rule>& rules, std::string_view on, const Context& context, const std::vector<AppGroup>& groups)
{
    const auto g = parseGestureTrigger(on);
    const auto w = !g ? parseWheelTrigger(on) : std::nullopt;
    const Rule* best = nullptr;
    int bestGroupOrder = -1;
    for (const Rule& r : rules) {
        if (g) {
            const auto rg = parseGestureTrigger(r.on);
            if (!rg || rg->stroke != g->stroke || rg->chord != g->chord || rg->chordKey != g->chordKey)
                continue;
            if (rg->modifiers != (g->modifiers | context.modifiers))
                continue; // the keys held: exactly those, none for none
            const MouseButton active = g->trigger != MouseButton::Any ? g->trigger : context.button;
            if (rg->trigger != MouseButton::Any && active != MouseButton::Any && rg->trigger != active)
                continue;
            if (rg->trigger != MouseButton::Any && active == MouseButton::Any)
                continue;
            if (rg->chord != MouseButton::Any && active != MouseButton::Any && rg->chord == active)
                continue;
        } else if (w) {
            const auto rw = parseWheelTrigger(r.on);
            if (!rw || rw->up != w->up)
                continue;
            if (rw->modifiers != (w->modifiers | context.modifiers))
                continue; // exact modifier match: plain wheel rules still leave Ctrl/Shift+wheel to the app (#769)
            const MouseButton active = w->trigger != MouseButton::Any ? w->trigger : context.button;
            if (rw->trigger != MouseButton::Any && active != MouseButton::Any && rw->trigger != active)
                continue;
            if (rw->trigger != MouseButton::Any && active == MouseButton::Any)
                continue;
        } else if (r.on != on) {
            continue;
        }
        if (r.where != Zone::Anywhere && r.where != context.zone)
            continue;
        if (r.selection && !context.selection)
            continue;
        if (!ruleAppliesToProgram(r, context.program, groups))
            continue;
        const int order = !r.group.empty() ? groupIndex(groups, r.group) : -1;
        if (!best || r.specificity() > best->specificity()
            || (r.specificity() == best->specificity() && !r.group.empty() && !best->group.empty() && order > bestGroupOrder)) {
            best = &r;
            bestGroupOrder = order;
        }
    }
    return best;
}

bool chordMatches(const std::vector<Rule>& rules, std::string_view stroke, MouseButton chord, const Context& context,
    const std::vector<AppGroup>& groups)
{
    if (chord == MouseButton::Any)
        return false;
    if (context.button != MouseButton::Any && chord == context.button)
        return false;
    const std::string probe = formatGestureTrigger(MouseButton::Any, stroke, chord);
    if (probe.empty())
        return false;
    Context plain = context;
    plain.selection = false;
    if (const Rule* r = match(rules, probe, plain, groups); r && r->action.kind != Action::Kind::Nothing)
        return true;
    Context withWords = context;
    withWords.selection = true;
    if (const Rule* r = match(rules, probe, withWords, groups); r && r->action.kind != Action::Kind::Nothing)
        return true;
    return false;
}

bool chordKeyMatches(const std::vector<Rule>& rules, std::string_view stroke, std::string_view chordKey, const Context& context,
    const std::vector<AppGroup>& groups)
{
    const std::string probe = formatGestureTrigger(MouseButton::Any, stroke, MouseButton::Any, 0, chordKey);
    if (probe.empty())
        return false;
    Context plain = context;
    plain.selection = false;
    if (const Rule* r = match(rules, probe, plain, groups); r && r->action.kind != Action::Kind::Nothing)
        return true;
    Context withWords = context;
    withWords.selection = true;
    if (const Rule* r = match(rules, probe, withWords, groups); r && r->action.kind != Action::Kind::Nothing)
        return true;
    return false;
}

bool anyKeyChord(const std::vector<Rule>& rules)
{
    return std::ranges::any_of(rules, [](const Rule& r) {
        if (r.action.kind == Action::Kind::Nothing)
            return false;
        const auto parsed = parseGestureTrigger(r.on);
        return parsed && !parsed->chordKey.empty();
    });
}

bool selectionMatters(const std::vector<Rule>& rules, std::string_view prefix, std::wstring_view program, MouseButton button,
    Modifiers modifiers, const std::vector<AppGroup>& groups)
{
    return std::ranges::any_of(rules, [&](const Rule& r) {
        if (!r.selection || r.action.kind == Action::Kind::Nothing)
            return false;
        const auto parsed = parseGestureTrigger(r.on);
        if (!parsed || parsed->modifiers != modifiers)
            return false;
        if (parsed->trigger != MouseButton::Any && button != MouseButton::Any && parsed->trigger != button)
            return false;
        if (!ruleAppliesToProgram(r, program, groups))
            return false;
        if (prefix.empty())
            return true;
        const bool circle = parsed->stroke == kClockwise || parsed->stroke == kCounterClockwise;
        return circle || std::string_view(parsed->stroke).starts_with(prefix);
    });
}

bool modifiersMatter(const std::vector<Rule>& rules, Modifiers modifiers, MouseButton button, std::wstring_view program,
    const std::vector<AppGroup>& groups)
{
    return std::ranges::any_of(rules, [&](const Rule& r) {
        if (r.action.kind == Action::Kind::Nothing)
            return false;
        Modifiers ruleMods = 0;
        MouseButton ruleTrigger = MouseButton::Any;
        if (const auto parsed = parseGestureTrigger(r.on)) {
            ruleMods = parsed->modifiers;
            ruleTrigger = parsed->trigger;
        } else if (const auto wheel = parseWheelTrigger(r.on)) {
            ruleMods = wheel->modifiers;
            ruleTrigger = wheel->trigger;
        } else {
            return false;
        }
        if (ruleMods != modifiers)
            return false;
        if (ruleTrigger != MouseButton::Any && button != MouseButton::Any && ruleTrigger != button)
            return false;
        return ruleAppliesToProgram(r, program, groups);
    });
}

bool anyFor(const std::vector<Rule>& rules, TriggerKind kind)
{
    return std::ranges::any_of(rules, [&](const Rule& r) { return r.action.kind != Action::Kind::Nothing && triggerKind(r.on) == kind; });
}

std::string rulesJson(const std::vector<Rule>& rules, const std::vector<AppGroup>& groups)
{
    winshun::Json list = winshun::Json::Array {};
    for (const Rule& r : rules) {
        winshun::Json o = winshun::Json::Object {};
        o.set("on", r.on);
        if (r.where != Zone::Anywhere)
            o.set("where", zoneId(r.where));
        if (r.selection)
            o.set("selection", true);
        if (!r.group.empty()) {
            o.set("group", r.group);
        } else if (!r.apps.empty()) {
            winshun::Json apps = winshun::Json::Array {};
            for (const std::wstring& app : r.apps)
                apps.push(winshun::utf8(app));
            o.set("apps", apps);
        }
        switch (r.action.kind) {
        case Action::Kind::Nothing:
            break;
        case Action::Kind::Builtin:
            o.set("do", info(r.action.builtin).id);
            break;
        case Action::Kind::Keys:
            o.set("keys", winshun::utf8(r.action.text));
            break;
        case Action::Kind::Open:
            o.set("open", winshun::utf8(r.action.text));
            break;
        case Action::Kind::Type:
            o.set("type", winshun::utf8(r.action.target));
            break;
        case Action::Kind::Run:
            o.set("run", winshun::utf8(r.action.target));
            if (r.action.hidden)
                o.set("hidden", true);
            if (r.action.admin)
                o.set("admin", true);
            break;
        case Action::Kind::Invalid:
            o.set("do", winshun::utf8(r.action.text)); // kept as written, shown as not understood
            break;
        }
        if (!r.name.empty())
            o.set("name", winshun::utf8(r.name));
        list.push(o);
    }
    winshun::Json root = winshun::Json::Object {};
    root.set("version", 2);
    root.set("rules", list);
    if (!groups.empty()) {
        winshun::Json groupList = winshun::Json::Array {};
        for (const AppGroup& g : groups) {
            if (g.id.empty())
                continue;
            winshun::Json go = winshun::Json::Object {};
            go.set("id", g.id);
            go.set("name", winshun::utf8(g.name));
            winshun::Json apps = winshun::Json::Array {};
            for (const std::wstring& app : g.apps)
                apps.push(winshun::utf8(app));
            go.set("apps", apps);
            groupList.push(go);
        }
        if (!groupList.toArray().empty())
            root.set("groups", groupList);
    }
    return root.dump();
}

std::optional<RulesData> parseRulesData(std::string_view json)
{
    const std::optional<winshun::Json> root = winshun::Json::parse(std::string(json));
    if (!root || !root->isObject() || !(*root)["rules"].isArray())
        return std::nullopt;
    RulesData data;
    if ((*root)["groups"].isArray()) {
        for (const winshun::Json& go : (*root)["groups"].toArray()) {
            if (!go.isObject())
                continue;
            std::string id = winshun::utf8(trimmed(winshun::wide(go["id"].toString())));
            if (id.empty() || groupIndex(data.groups, id) >= 0)
                continue;
            AppGroup g;
            g.id = std::move(id);
            g.name = cleanName(winshun::wide(go["name"].toString()));
            if (g.name.empty())
                g.name = cleanName(winshun::wide(g.id));
            if (go["apps"].isArray()) {
                for (const winshun::Json& app : go["apps"].toArray()) {
                    for (std::wstring& name : programList(winshun::wide(app.toString()))) {
                        if (std::ranges::find(g.apps, name) == g.apps.end())
                            g.apps.push_back(std::move(name));
                    }
                }
            }
            data.groups.push_back(std::move(g));
        }
    }
    for (const winshun::Json& o : (*root)["rules"].toArray()) {
        if (!o.isObject())
            continue;
        Rule r;
        r.on = o["on"].toString();
        // A shortcut as written by hand: "key:alt+ctrl+t" is "key:Ctrl+Alt+T".
        if (std::string_view(r.on).starts_with(kKeyPrefix))
            r.on = keyTrigger(winshun::wide(r.on.substr(kKeyPrefix.size())));
        const TriggerKind kind = triggerKind(r.on);
        if (kind == TriggerKind::Unknown)
            continue;
        if (kind == TriggerKind::Gesture) {
            // Written by hand: "Shift+Ctrl:DR" is "ctrl+shift:DR", "r:+k:space" is "r:+k:Space".
            const auto g = parseGestureTrigger(r.on);
            r.on = formatGestureTrigger(g->trigger, g->stroke, g->chord, g->modifiers, g->chordKey);
            r.where = zoneById(o["where"].toString()).value_or(Zone::Anywhere);
        } else if (kind == TriggerKind::Wheel) {
            // Written by hand: "Shift+Ctrl:wheel:up" is "ctrl+shift:wheel:up".
            const auto w = parseWheelTrigger(r.on);
            r.on = formatWheelTrigger(w->trigger, w->up, w->modifiers);
        }
        if (kind == TriggerKind::Gesture || kind == TriggerKind::Key)
            r.selection = o["selection"].toBool();
        if (kind == TriggerKind::Gesture || kind == TriggerKind::Wheel || kind == TriggerKind::Key) {
            if (o["group"].isString()) {
                const std::string gid = winshun::utf8(trimmed(winshun::wide(o["group"].toString())));
                if (!gid.empty()) {
                    // Never drop an unknown group id silently into a global rule.
                    if (groupIndex(data.groups, gid) < 0)
                        continue;
                    r.group = gid;
                }
            }
            if (r.group.empty()) {
                for (const winshun::Json& app : o["apps"].toArray()) {
                    for (std::wstring& name : programList(winshun::wide(app.toString()))) {
                        if (std::ranges::find(r.apps, name) == r.apps.end())
                            r.apps.push_back(std::move(name));
                    }
                }
            }
        }
        if (o["do"].isString()) {
            if (const std::optional<Builtin> b = builtinById(o["do"].toString()))
                r.action = builtinAction(*b);
            else
                r.action = {.kind = Action::Kind::Invalid, .text = winshun::wide(o["do"].toString())};
        } else if (o["keys"].isString()) {
            r.action = keysAction(winshun::wide(o["keys"].toString()));
        } else if (o["open"].isString()) {
            r.action = openAction(winshun::wide(o["open"].toString()));
        } else if (o["type"].isString()) {
            r.action = typeAction(winshun::wide(o["type"].toString()));
        } else if (o["run"].isString()) {
            r.action = runAction(winshun::wide(o["run"].toString()), o["hidden"].toBool(), o["admin"].toBool());
        }
        if (o["name"].isString())
            r.name = cleanName(winshun::wide(o["name"].toString()));
        // The same case twice: the later one, as it would be saved.
        std::erase_if(data.rules, [&](const Rule& other) { return other.sameCase(r); });
        data.rules.push_back(std::move(r));
    }
    return data;
}

std::optional<std::vector<Rule>> parseRules(std::string_view json)
{
    if (auto data = parseRulesData(json))
        return std::move(data->rules);
    return std::nullopt;
}

std::vector<Rule> defaultBarRules()
{
    std::vector<Rule> rules;
    for (const Builtin b : {Builtin::Copy, Builtin::WebSearch, Builtin::Translate, Builtin::QrCode})
        rules.push_back(plainRule(barTrigger(static_cast<int>(rules.size()) + 1), builtinAction(b)));
    return rules;
}

std::vector<Rule> defaultRules()
{
    std::vector<Rule> rules;
    for (const Slot& slot : legacySlots())
        rules.push_back(plainRule(slot.directions, parseAction(slot.fallback)));
    const auto selected = [&](const char* on, Builtin b) {
        Rule r = plainRule(on, builtinAction(b));
        r.selection = true;
        rules.push_back(std::move(r));
    };
    selected("D", Builtin::Copy);
    selected("U", Builtin::WebSearch);
    selected("R", Builtin::Translate);
    rules.push_back(plainRule(std::string(kWheelUp), builtinAction(Builtin::PrevTab)));
    rules.push_back(plainRule(std::string(kWheelDown), builtinAction(Builtin::NextTab)));
    return rules;
}

std::vector<std::wstring> programList(std::wstring_view text)
{
    std::vector<std::wstring> out;
    std::wstring item;
    const auto flush = [&] {
        std::wstring name = trimmed(item);
        while (!name.empty() && name.back() == L'"')
            name.pop_back();
        while (!name.empty() && name.front() == L'"')
            name.erase(0, 1);
        if (const std::size_t slash = name.find_last_of(L"\\/"); slash != std::wstring::npos)
            name.erase(0, slash + 1);
        name = lowered(trimmed(name));
        if (!name.empty()) {
            if (name.find(L'.') == std::wstring::npos)
                name += L".exe";
            if (std::ranges::find(out, name) == out.end())
                out.push_back(name);
        }
        item.clear();
    };
    for (const wchar_t c : text) {
        if (c == L';' || c == L'；' || c == L',' || c == L'，' || c == L'\n' || c == L'\r')
            flush();
        else
            item += c;
    }
    flush();
    return out;
}

bool listed(const std::vector<std::wstring>& list, std::wstring_view exe)
{
    std::wstring name(exe);
    if (const std::size_t slash = name.find_last_of(L"\\/"); slash != std::wstring::npos)
        name.erase(0, slash + 1);
    name = lowered(name);
    return std::ranges::find(list, name) != list.end();
}

std::wstring programText(const std::vector<std::wstring>& list)
{
    std::wstring out;
    for (const std::wstring& name : list) {
        if (!out.empty())
            out += L';';
        out += name;
    }
    return out;
}

std::wstring programTextWith(const std::vector<std::wstring>& list, std::wstring_view exe)
{
    const std::vector<std::wstring> one = programList(exe);
    if (one.size() != 1 || listed(list, one.front()))
        return {};
    std::vector<std::wstring> next = list;
    next.push_back(one.front());
    return programText(next);
}

// ---- 1.0's settings ----

const std::vector<Slot>& legacySlots()
{
    static const std::vector<Slot> list = {
        {"left", "L", L"后退"},
        {"right", "R", L"前进"},
        {"up", "U", L"回到顶部"},
        {"down", "D", L"到底部"},
        {"downRight", "DR", L"关闭窗口"},
        {"downLeft", "DL", L"最小化"},
        {"upDown", "UD", L"搜索框"},
    };
    return list;
}

std::vector<std::pair<std::string, std::wstring>> parseMore(std::wstring_view text)
{
    std::vector<std::pair<std::string, std::wstring>> out;
    std::wstring item;
    const auto flush = [&] {
        const std::size_t eq = item.find(L'=');
        if (eq != std::wstring::npos) {
            const std::string directions = parseDirections(trimmed(std::wstring_view(item).substr(0, eq)));
            const std::wstring action = trimmed(std::wstring_view(item).substr(eq + 1));
            if (!directions.empty() && !action.empty())
                out.emplace_back(directions, action);
        }
        item.clear();
    };
    for (const wchar_t c : text) {
        if (c == L';' || c == L'；' || c == L'\n' || c == L'\r')
            flush();
        else
            item += c;
    }
    flush();
    return out;
}

std::optional<std::vector<Rule>> migrate(const std::vector<std::pair<std::string, std::wstring>>& kept, std::wstring_view more)
{
    std::vector<Rule> rules = defaultRules();
    bool changed = false;
    for (const Slot& slot : legacySlots()) {
        const auto found = std::ranges::find_if(kept, [&](const auto& s) { return s.first == slot.key; });
        if (found == kept.end() || trimmed(found->second) == slot.fallback)
            continue;
        changed = true;
        setPlain(rules, slot.directions, parseAction(found->second));
    }
    for (const auto& [directions, text] : parseMore(more)) {
        changed = true;
        setPlain(rules, directions, parseAction(text));
    }
    if (!changed)
        return std::nullopt;
    return rules;
}

// ---- the screen's corners and edges ----

Zone zoneAt(int x, int y, const Rect& screen)
{
    const int fx = (screen.right - screen.left) / 5;
    const int fy = (screen.bottom - screen.top) / 5;
    const bool left = x < screen.left + fx;
    const bool right = x >= screen.right - fx;
    const bool top = y < screen.top + fy;
    const bool bottom = y >= screen.bottom - fy;
    if (top && left)
        return Zone::TopLeft;
    if (top && right)
        return Zone::TopRight;
    if (bottom && left)
        return Zone::BottomLeft;
    if (bottom && right)
        return Zone::BottomRight;
    return Zone::Anywhere;
}

bool CornerWatch::move(int x, int y, const Screen& screen, std::int64_t ms)
{
    const Rect& b = screen.bounds;
    // Two pixels: where a pointer pushed into the corner stops (on its last pixel).
    const bool left = screen.hardLeft && x - b.left < 2;
    const bool right = screen.hardRight && b.right - 1 - x < 2;
    const bool top = screen.hardTop && y - b.top < 2;
    const bool bottom = screen.hardBottom && b.bottom - 1 - y < 2;
    int corner = -1;
    if (top && left)
        corner = 0;
    else if (top && right)
        corner = 1;
    else if (bottom && left)
        corner = 2;
    else if (bottom && right)
        corner = 3;

    if (m_spent >= 0) {
        const int rearm = static_cast<int>(std::lround(kRearm * screen.scale));
        if (std::abs(x - m_spentX) > rearm || std::abs(y - m_spentY) > rearm)
            m_spent = -1;
    }
    if (corner < 0 || corner == m_spent) {
        m_corner = -1;
        return false;
    }
    m_cornerX = x;
    m_cornerY = y;
    if (corner == m_corner)
        return false;
    m_corner = corner;
    m_since = ms;
    return true;
}

std::string_view CornerWatch::due(std::int64_t ms, int dwellMs)
{
    if (m_corner < 0 || m_corner == m_spent || ms - m_since < dwellMs)
        return {};
    m_spent = std::exchange(m_corner, -1);
    m_spentX = m_cornerX;
    m_spentY = m_cornerY;
    return kCorners[m_spent];
}

void CornerWatch::reset()
{
    m_corner = -1;
}

std::string_view RubWatch::move(int x, int y, const Screen& screen, std::int64_t ms)
{
    if (ms < m_quietUntil) {
        m_edge = -1;
        return {};
    }
    const Rect& b = screen.bounds;
    const int close = std::max(1, static_cast<int>(std::lround(kNear * screen.scale)));
    const bool on[4] = {
        screen.hardTop && y - b.top < close,
        screen.hardBottom && b.bottom - 1 - y < close,
        screen.hardLeft && x - b.left < close,
        screen.hardRight && b.right - 1 - x < close,
    };
    int edge = m_edge >= 0 && on[m_edge] ? m_edge : -1;
    for (int i = 0; edge < 0 && i < 4; ++i) {
        if (on[i])
            edge = i;
    }
    if (edge < 0) {
        m_edge = -1;
        return {};
    }
    const int along = edge < 2 ? x : y; // top and bottom: across; left and right: up and down
    if (edge != m_edge) {
        m_edge = edge;
        m_direction = 0;
        m_anchor = m_extreme = along;
        m_turns.clear();
        return {};
    }
    const int leg = static_cast<int>(std::lround(kLeg * screen.scale));
    if (m_direction == 0) {
        if (std::abs(along - m_anchor) >= leg) {
            m_direction = along > m_anchor ? 1 : -1;
            m_extreme = along;
        }
        return {};
    }
    if ((along - m_extreme) * m_direction > 0) {
        m_extreme = along;
        return {};
    }
    if (std::abs(along - m_extreme) < leg)
        return {};
    // Back the other way, a whole leg: a turn.
    m_direction = -m_direction;
    m_extreme = along;
    m_turns.push_back(ms);
    std::erase_if(m_turns, [&](std::int64_t t) { return ms - t > kWithinMs; });
    if (static_cast<int>(m_turns.size()) < kTurns)
        return {};
    const std::string_view rubbed = kEdges[edge];
    reset();
    m_quietUntil = ms + kQuietMs;
    return rubbed;
}

void RubWatch::reset()
{
    m_edge = -1;
    m_direction = 0;
    m_turns.clear();
}

int edgeTouched(int x, int y, const Screen& screen)
{
    const Rect& b = screen.bounds;
    const bool on[4] = {
        screen.hardTop && y - b.top < 2,
        screen.hardBottom && b.bottom - 1 - y < 2,
        screen.hardLeft && x - b.left < 2,
        screen.hardRight && b.right - 1 - x < 2,
    };
    int edge = -1;
    for (int i = 0; i < 4; ++i) {
        if (!on[i])
            continue;
        if (edge >= 0)
            return -1; // a corner
        edge = i;
    }
    return edge;
}

Rect edgeMarkRect(int edge, int x, int y, const Screen& screen)
{
    const Rect& b = screen.bounds;
    const int thick = std::max(2, static_cast<int>(std::lround(3 * screen.scale)));
    const bool across = edge < 2; // top and bottom: it lies across
    const int room = across ? b.right - b.left : b.bottom - b.top;
    const int length = std::min(static_cast<int>(std::lround(96 * screen.scale)), room);
    const int low = across ? b.left : b.top;
    const int from = std::clamp((across ? x : y) - length / 2, low, low + room - length);
    switch (edge) {
    case 0: return {from, b.top, from + length, b.top + thick};
    case 1: return {from, b.bottom - thick, from + length, b.bottom};
    case 2: return {b.left, from, b.left + thick, from + length};
    default: return {b.right - thick, from, b.right, from + length};
    }
}

int WheelNotches::add(int delta, int where)
{
    if (where != m_where || (delta > 0) != (m_sum > 0))
        m_sum = 0;
    m_where = where;
    m_sum += delta;
    const int notches = m_sum / kNotch; // towards zero: the rest keeps its sign
    m_sum -= notches * kNotch;
    return notches;
}

void WheelNotches::reset()
{
    m_sum = 0;
    m_where = -1;
}

KeyPresses pressesOf(const std::vector<std::uint16_t>& keys)
{
    KeyPresses presses;
    presses.held = keys.size() > 1;
    std::vector<KeyStroke>& ups = presses.held ? presses.then : presses.first;
    for (const std::uint16_t vk : keys)
        presses.first.push_back({vk, false});
    for (auto it = keys.rbegin(); it != keys.rend(); ++it)
        ups.push_back({*it, true});
    return presses;
}

std::optional<std::vector<std::uint16_t>> keysUnderHeld(const std::vector<std::uint16_t>& keys, Modifiers held)
{
    std::vector<std::uint16_t> rest = keys;
    for (const auto& [bit, vk] : {std::pair {kModCtrl, std::uint16_t(VK_CONTROL)}, std::pair {kModAlt, std::uint16_t(VK_MENU)},
             std::pair {kModShift, std::uint16_t(VK_SHIFT)}}) {
        if ((held & bit) && std::erase(rest, vk) == 0)
            return std::nullopt;
    }
    if (rest.empty())
        return std::nullopt;
    return rest;
}

// ---- mouse button & chord state machine ----

namespace {

// Whether another button pressed while `held` is held (nothing drawn) would make a chord there.
bool chordSet(const std::vector<Rule>& rules, const std::vector<AppGroup>& groups, MouseButton held, Context context)
{
    context.button = held;
    return std::ranges::any_of(std::initializer_list<MouseButton> {MouseButton::Left, MouseButton::Right, MouseButton::Middle, MouseButton::X1, MouseButton::X2},
        [&](MouseButton second) { return second != held && chordMatches(rules, "", second, context, groups); });
}

// Whether any active trigger-button + keyboard-key chord applies for `held` in `context`
// (plain or after a stroke): installs WH_KEYBOARD_LL on demand only when true.
bool keyChordSet(const std::vector<Rule>& rules, const std::vector<AppGroup>& groups, MouseButton held, const Context& context)
{
    return std::ranges::any_of(rules, [&](const Rule& r) {
        if (r.action.kind == Action::Kind::Nothing)
            return false;
        const auto parsed = parseGestureTrigger(r.on);
        if (!parsed || parsed->chordKey.empty())
            return false;
        if (parsed->modifiers != context.modifiers)
            return false;
        if (parsed->trigger != MouseButton::Any && parsed->trigger != held)
            return false;
        if (r.where != Zone::Anywhere && r.where != context.zone)
            return false;
        return ruleAppliesToProgram(r, context.program, groups);
    });
}

// Whether a key chord with no stroke (held still, press key) is set for `held` in `context`.
bool bareKeyChordSet(const std::vector<Rule>& rules, const std::vector<AppGroup>& groups, MouseButton held, const Context& context)
{
    return std::ranges::any_of(rules, [&](const Rule& r) {
        if (r.action.kind == Action::Kind::Nothing)
            return false;
        const auto parsed = parseGestureTrigger(r.on);
        if (!parsed || parsed->chordKey.empty() || !parsed->stroke.empty())
            return false;
        if (parsed->modifiers != context.modifiers)
            return false;
        if (parsed->trigger != MouseButton::Any && parsed->trigger != held)
            return false;
        if (r.where != Zone::Anywhere && r.where != context.zone)
            return false;
        return ruleAppliesToProgram(r, context.program, groups);
    });
}

// Whether the wheel does something there while `held` is held: also with keys, which may be pressed after it.
bool wheelSet(const std::vector<Rule>& rules, const std::vector<AppGroup>& groups, MouseButton held, Context context)
{
    context.button = held;
    for (Modifiers keys = 0; keys <= (kModCtrl | kModAlt | kModShift); ++keys) {
        context.modifiers = keys;
        for (const std::string_view on : {kWheelUp, kWheelDown}) {
            if (const Rule* rule = match(rules, on, context, groups); rule && rule->action.kind != Action::Kind::Nothing)
                return true;
        }
    }
    return false;
}

} // namespace

bool GestureSession::isKeySwallowed(std::uint16_t vk) const noexcept
{
    return std::ranges::find(m_swallowedKeys, vk) != m_swallowedKeys.end();
}

bool GestureSession::wantsTriggerCheck(MouseButton btn, const std::vector<MouseButton>& enabledButtons, bool activeStillDown) const
{
    if (!hasTriggerButton(enabledButtons, btn))
        return false;
    if (m_state == State::Idle)
        return true;
    if (m_state == State::Through)
        return !activeStillDown || btn == m_activeButton;
    return btn == m_activeButton;
}

SessionResult GestureSession::onButtonDown(MouseButton btn, int x, int y, int startDistance, int stroke, bool eligible,
    const Settings& settings, const Context& context, bool activeStillDown)
{
    SessionResult res;
    if (wantsTriggerCheck(btn, settings.buttons, activeStillDown)) {
        if (m_state != State::Idle && m_state != State::Through) {
            // A release never seen (the hook was late or an elevated window took focus): start over.
            res.stopHoldTimer = true;
            res.cancelBefore = true;
        }
        resetSession();
        res.resetScreenWatches = true;
        if (!eligible)
            return res;
        m_state = State::Pressed;
        m_activeButton = btn;
        m_downX = x;
        m_downY = y;
        m_startDistance = std::max(startDistance, 1);
        m_wheelDelta = 0;
        m_chordsSet = chordSet(settings.rules, settings.groups, btn, context)
            || bareKeyChordSet(settings.rules, settings.groups, btn, context);
        m_keyChordsSet = keyChordSet(settings.rules, settings.groups, btn, context);
        m_wheelSet = wheelSet(settings.rules, settings.groups, btn, context);
        m_recognizer.reset(x, y, stroke);
        res.startHoldTimer = true;
        res.swallow = true;
        return res;
    }

    if ((m_state == State::Pressed || m_state == State::Held || m_state == State::Gesturing || m_state == State::Rocked)
        && btn != MouseButton::Any && btn != m_activeButton && m_chordButton == MouseButton::Any && m_chordKey == 0) {
        const bool tooLong = m_state == State::Gesturing && m_recognizer.tooLong();
        std::string strokeStr = (m_state == State::Gesturing && !tooLong) ? m_recognizer.gesture() : std::string();
        Context ctx = context;
        ctx.button = m_activeButton;
        if (m_state == State::Gesturing) {
            if (const std::string vee = m_recognizer.vee(); !vee.empty() && chordMatches(settings.rules, vee, btn, ctx, settings.groups))
                strokeStr = vee;
        }
        if (!tooLong && chordMatches(settings.rules, strokeStr, btn, ctx, settings.groups)) {
            m_swallowedButtons |= buttonBit(btn);
            res.stopHoldTimer = true;
            res.startBeforeMove = m_state != State::Gesturing;
            m_state = State::Gesturing;
            m_chordButton = btn;
            m_chordStroke = strokeStr;
            res.event = SessionResult::Event::Move;
            res.button = m_activeButton;
            res.gesture = formatGestureTrigger(MouseButton::Any, m_chordStroke, m_chordButton);
            res.swallow = true;
            return res;
        }
        // Unmatched left click while drawing: keep the existing cancel-on-left-click behavior.
        if (btn == MouseButton::Left && (m_state == State::Pressed || m_state == State::Held || m_state == State::Gesturing)) {
            res.stopHoldTimer = true;
            m_state = State::Canceled;
            res.event = SessionResult::Event::Cancel;
            return res;
        }
    }
    return res;
}

SessionResult GestureSession::onButtonUp(MouseButton btn, int x, int y)
{
    SessionResult res;
    if (const std::uint8_t bit = buttonBit(btn); bit && (m_swallowedButtons & bit)) {
        m_swallowedButtons &= static_cast<std::uint8_t>(~bit);
        res.swallow = true;
        if (m_state == State::Gesturing && m_chordButton == btn) {
            res.event = SessionResult::Event::End;
            res.button = m_activeButton;
            res.gesture = formatGestureTrigger(MouseButton::Any, m_chordStroke, m_chordButton);
            m_chordButton = MouseButton::Any;
            m_chordStroke.clear();
            m_state = State::Rocked;
        }
        return res;
    }

    if (btn != MouseButton::Any && btn == m_activeButton) {
        res.stopHoldTimer = true;
        const MouseButton released = std::exchange(m_activeButton, MouseButton::Any);
        const MouseButton chord = std::exchange(m_chordButton, MouseButton::Any);
        const std::uint16_t chordKey = std::exchange(m_chordKey, std::uint16_t {0});
        const std::string chordKeyNameStr = std::exchange(m_chordKeyName, {});
        const std::string chordStroke = std::exchange(m_chordStroke, {});
        m_keyChordsSet = false;
        switch (std::exchange(m_state, State::Idle)) {
        case State::Pressed:
        case State::Held:
            res.event = SessionResult::Event::Click;
            res.button = released;
            res.swallow = true;
            break;
        case State::Gesturing:
            res.event = SessionResult::Event::End;
            res.button = released;
            if (chord != MouseButton::Any) {
                res.gesture = formatGestureTrigger(MouseButton::Any, chordStroke, chord);
            } else if (chordKey != 0 && !chordKeyNameStr.empty()) {
                res.gesture = formatGestureTrigger(MouseButton::Any, chordStroke, MouseButton::Any, 0, chordKeyNameStr);
            } else {
                m_recognizer.advance(x, y);
                res.gesture = m_recognizer.gesture();
                res.loose = m_recognizer.loose();
                res.shape = m_recognizer.shape();
            }
            res.swallow = true;
            break;
        case State::Wheeling:
        case State::Rocked:
        case State::Canceled:
            res.swallow = true;
            break;
        case State::Idle:
        case State::Through:
            break;
        }
    }
    return res;
}

SessionResult GestureSession::onKeyDown(std::uint16_t vk, bool wasDown, const Settings& settings, const Context& context)
{
    SessionResult res;
    if (isKeySwallowed(vk)) {
        res.swallow = true;
        return res;
    }
    if (m_state != State::Pressed && m_state != State::Held && m_state != State::Gesturing && m_state != State::Rocked)
        return res;
    if (wasDown)
        return res;
    if (vk == VK_ESCAPE) {
        if (m_state == State::Pressed || m_state == State::Held || m_state == State::Gesturing) {
            m_swallowedKeys.push_back(vk);
            res = onAbort();
            res.swallow = true;
        }
        return res;
    }
    if (m_chordButton != MouseButton::Any || m_chordKey != 0)
        return res;
    const std::string keyName = chordKeyName(vk);
    if (keyName.empty())
        return res;
    const bool tooLong = m_state == State::Gesturing && m_recognizer.tooLong();
    std::string strokeStr = (m_state == State::Gesturing && !tooLong) ? m_recognizer.gesture() : std::string();
    Context ctx = context;
    ctx.button = m_activeButton;
    if (m_state == State::Gesturing) {
        if (const std::string vee = m_recognizer.vee(); !vee.empty() && chordKeyMatches(settings.rules, vee, keyName, ctx, settings.groups))
            strokeStr = vee;
    }
    if (!tooLong && chordKeyMatches(settings.rules, strokeStr, keyName, ctx, settings.groups)) {
        m_swallowedKeys.push_back(vk);
        res.stopHoldTimer = true;
        res.startBeforeMove = m_state != State::Gesturing;
        m_state = State::Gesturing;
        m_chordKey = vk;
        m_chordKeyName = keyName;
        m_chordStroke = std::move(strokeStr);
        res.event = SessionResult::Event::Move;
        res.button = m_activeButton;
        res.gesture = formatGestureTrigger(MouseButton::Any, m_chordStroke, MouseButton::Any, 0, m_chordKeyName);
        res.swallow = true;
    }
    return res;
}

SessionResult GestureSession::onKeyUp(std::uint16_t vk)
{
    SessionResult res;
    const auto it = std::ranges::find(m_swallowedKeys, vk);
    if (it == m_swallowedKeys.end())
        return res;
    m_swallowedKeys.erase(it);
    res.swallow = true;
    if (m_state == State::Gesturing && m_chordKey == vk) {
        res.event = SessionResult::Event::End;
        res.button = m_activeButton;
        res.gesture = formatGestureTrigger(MouseButton::Any, m_chordStroke, MouseButton::Any, 0, m_chordKeyName);
        m_chordKey = 0;
        m_chordKeyName.clear();
        m_chordStroke.clear();
        m_state = State::Rocked;
    }
    return res;
}

SessionResult GestureSession::onMove(int x, int y)
{
    SessionResult res;
    if (m_state == State::Idle) {
        res.watchScreen = true;
        return res;
    }
    if (m_state == State::Pressed || m_state == State::Held) {
        const int dx = x - m_downX;
        const int dy = y - m_downY;
        if (dx * dx + dy * dy < m_startDistance * m_startDistance)
            return res;
        if (m_state == State::Held) {
            // Held still, then moved: an ordinary drag. This move is held
            // back, so the press goes through where it was.
            m_state = State::Through;
            m_keyChordsSet = false;
            res.stopHoldTimer = true;
            res.event = SessionResult::Event::PressThrough;
            res.button = m_activeButton;
            res.swallow = true;
            return res;
        }
        res.stopHoldTimer = true;
        m_state = State::Gesturing;
        res.startBeforeMove = true;
    }
    if (m_state == State::Gesturing) {
        if (m_chordButton != MouseButton::Any || m_chordKey != 0)
            return res; // freeze stroke once a secondary mouse or keyboard chord is armed
        m_recognizer.advance(x, y);
        res.event = SessionResult::Event::Move;
        res.button = m_activeButton;
        res.gesture = m_recognizer.gesture();
        res.loose = m_recognizer.loose();
        res.shape = m_recognizer.shape();
    }
    return res;
}

SessionResult GestureSession::onWheel(int delta, bool hasWheelRules, const Settings& settings, const Context& context)
{
    SessionResult res;
    if (m_state != State::Pressed && m_state != State::Held && m_state != State::Gesturing && m_state != State::Wheeling
        && m_state != State::Rocked)
        return res;
    if (!hasWheelRules || delta == 0 || m_chordButton != MouseButton::Any || m_chordKey != 0)
        return res;
    const bool up = delta > 0;
    Context ctx = context;
    ctx.button = m_activeButton;
    const Rule* rule = match(settings.rules, up ? kWheelUp : kWheelDown, ctx, settings.groups);
    if (!rule || rule->action.kind == Action::Kind::Nothing)
        return res;
    if (m_state != State::Wheeling) {
        res.stopHoldTimer = true;
        if (m_state == State::Gesturing)
            res.cancelBefore = true;
        m_state = State::Wheeling;
        m_wheelDelta = 0;
    }
    if (m_wheelDelta != 0 && (m_wheelDelta > 0) != up)
        m_wheelDelta = 0;
    m_wheelDelta += delta;
    int notches = 0;
    while (std::abs(m_wheelDelta) >= WHEEL_DELTA) {
        ++notches;
        m_wheelDelta += up ? -WHEEL_DELTA : WHEEL_DELTA;
    }
    if (notches > 0) {
        res.event = SessionResult::Event::Wheel;
        res.button = m_activeButton;
        res.wheelUp = up;
        res.wheelNotches = notches;
    }
    res.swallow = true;
    return res;
}

SessionResult GestureSession::onHoldTimer()
{
    SessionResult res;
    res.stopHoldTimer = true;
    if (m_state != State::Pressed && m_state != State::Held)
        return res;
    // A chord set for this button: holding still is how one waits to press
    // the second (GitHub #436: past the hold time a side button went
    // through, and the browser went back).
    if (m_chordsSet) {
        m_state = State::Held;
        return res;
    }
    // The wheel set for it: the finger is not on it yet after the hold time,
    // and the press had gone through with the wheel after it (GitHub #769).
    // It is by default, so not for good as with a chord: a program that does
    // something while its button is held still gets it, a little later.
    if (m_wheelSet && m_state == State::Pressed) {
        m_state = State::Held;
        res.startHoldTimer = true;
        res.longHold = true;
        return res;
    }
    m_state = State::Through;
    m_keyChordsSet = false;
    res.event = SessionResult::Event::PressThrough;
    res.button = m_activeButton;
    return res;
}

SessionResult GestureSession::onAbort()
{
    SessionResult res;
    if (m_state == State::Pressed || m_state == State::Held || m_state == State::Gesturing) {
        res.stopHoldTimer = true;
        m_chordButton = MouseButton::Any;
        m_chordKey = 0;
        m_chordKeyName.clear();
        m_chordStroke.clear();
        m_keyChordsSet = false;
        m_state = State::Canceled;
        res.event = SessionResult::Event::Cancel;
    }
    return res;
}

void GestureSession::resetSession()
{
    m_state = State::Idle;
    m_activeButton = MouseButton::Any;
    m_chordButton = MouseButton::Any;
    m_chordKey = 0;
    m_chordKeyName.clear();
    m_chordStroke.clear();
    m_swallowedButtons = 0;
    m_wheelDelta = 0;
    m_chordsSet = false;
    m_keyChordsSet = false;
    m_wheelSet = false;
}

void GestureSession::reset()
{
    resetSession();
    m_swallowedKeys.clear();
}

std::optional<DragCombo> parseDragCombo(std::string_view text)
{
    std::string compact;
    compact.reserve(text.size());
    for (const char c : text) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            compact += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    const std::size_t plus = compact.rfind('+');
    if (plus == std::string::npos || plus == 0 || plus + 1 >= compact.size())
        return std::nullopt;
    const auto mods = parseModifiers(std::string_view(compact).substr(0, plus));
    const auto btn = buttonById(std::string_view(compact).substr(plus + 1));
    if (!mods || !btn || !isAllowedDragModifiers(*mods) || !isAllowedDragButton(*btn))
        return std::nullopt;
    return DragCombo {*mods, *btn};
}

DragCombo parseDragComboOr(std::string_view text, DragCombo fallback)
{
    return parseDragCombo(text).value_or(fallback);
}

std::string formatDragCombo(DragCombo combo)
{
    if (!isAllowedDragModifiers(combo.modifiers) || !isAllowedDragButton(combo.button))
        return {};
    return modifiersId(combo.modifiers) + '+' + buttonId(combo.button);
}

DragCombo nonConflictingDragCombo(DragCombo preferred, DragCombo taken) noexcept
{
    if (preferred != taken)
        return preferred;
    for (const MouseButton btn : {MouseButton::Middle, MouseButton::Right, MouseButton::Left, MouseButton::X1, MouseButton::X2}) {
        if (btn != taken.button)
            return DragCombo {preferred.modifiers, btn};
    }
    return preferred;
}

void WindowDrag::press(int x, int y, int startDistance) noexcept
{
    m_state = State::Pressed;
    m_x = x;
    m_y = y;
    m_start = startDistance;
}

WindowDrag::Step WindowDrag::move(int x, int y) noexcept
{
    if (m_state == State::Moving)
        return Step::Move;
    if (m_state != State::Pressed || (std::abs(x - m_x) < m_start && std::abs(y - m_y) < m_start))
        return Step::None;
    m_state = State::Moving;
    return Step::Begin;
}

WindowDrag::Step WindowDrag::release() noexcept
{
    const State was = std::exchange(m_state, State::Idle);
    return was == State::Moving ? Step::End
        : was == State::Pressed ? Step::Click
        : was == State::Canceled ? Step::Cancel
                                 : Step::None;
}

void WindowDrag::cancel() noexcept
{
    if (m_state == State::Pressed || m_state == State::Moving)
        m_state = State::Canceled;
}

Grab grabAt(int x, int y, const Rect& window, int width, int height)
{
    const auto share = [](int from, int side, int newSide) {
        return side <= 0 ? 0 : static_cast<int>(std::lround(static_cast<double>(std::clamp(from, 0, side)) * newSide / side));
    };
    const int w = std::max(width, 1);
    const int h = std::max(height, 1);
    return {share(x - window.left, window.right - window.left, w), share(y - window.top, window.bottom - window.top, h), w, h};
}

Rect draggedTo(const Grab& grab, int x, int y, int width, int height)
{
    const int left = x - static_cast<int>(std::lround(static_cast<double>(grab.x) * width / grab.width));
    const int top = y - static_cast<int>(std::lround(static_cast<double>(grab.y) * height / grab.height));
    return {left, top, left + width, top + height};
}

ResizeEdges resizeEdgesAt(int x, int y, const Rect& window) noexcept
{
    const int w = window.right - window.left;
    const int h = window.bottom - window.top;
    if (w <= 0 || h <= 0)
        return kResizeRight | kResizeBottom;
    const int rx = std::clamp(x - window.left, 0, w);
    const int ry = std::clamp(y - window.top, 0, h);
    ResizeEdges edges = 0;
    if (rx * 3 < w)
        edges |= kResizeLeft;
    else if (rx * 3 >= w * 2)
        edges |= kResizeRight;
    if (ry * 3 < h)
        edges |= kResizeTop;
    else if (ry * 3 >= h * 2)
        edges |= kResizeBottom;
    return edges ? edges : static_cast<ResizeEdges>(kResizeRight | kResizeBottom);
}

Rect resizedTo(const ResizeGrab& grab, int x, int y, const ResizeLimits& limits) noexcept
{
    const int dx = x - grab.downX;
    const int dy = y - grab.downY;
    const int minW = std::max(limits.minWidth, 1);
    const int minH = std::max(limits.minHeight, 1);
    const int maxW = limits.maxWidth > 0 ? std::max(limits.maxWidth, minW) : 0;
    const int maxH = limits.maxHeight > 0 ? std::max(limits.maxHeight, minH) : 0;
    const auto clampW = [=](int w) {
        w = std::max(w, minW);
        return maxW > 0 ? std::min(w, maxW) : w;
    };
    const auto clampH = [=](int h) {
        h = std::max(h, minH);
        return maxH > 0 ? std::min(h, maxH) : h;
    };

    Rect out = grab.origin;
    if (grab.edges & kResizeLeft) {
        const int w = clampW(grab.origin.right - (grab.origin.left + dx));
        out.left = grab.origin.right - w;
    } else if (grab.edges & kResizeRight) {
        const int w = clampW((grab.origin.right + dx) - grab.origin.left);
        out.right = grab.origin.left + w;
    }
    if (grab.edges & kResizeTop) {
        const int h = clampH(grab.origin.bottom - (grab.origin.top + dy));
        out.top = grab.origin.bottom - h;
    } else if (grab.edges & kResizeBottom) {
        const int h = clampH((grab.origin.bottom + dy) - grab.origin.top);
        out.bottom = grab.origin.top + h;
    }
    return out;
}

} // namespace gestures
