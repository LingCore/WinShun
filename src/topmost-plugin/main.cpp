// WinShunTopmost.exe: the winshun.topmost plugin in the plugin library
// (package/, "窗口置顶"; not in the setup). A resident C++ plugin on the
// single-header SDK (src/plugins-sdk/winshun.h), started with Win顺 and kept
// running for its shortcut: the window in front goes on top of the others,
// or comes off it again. The keyword 置顶 / top lists the windows to do the
// same from the search box. Pins.cpp is the windows, Note.cpp the word said
// on the window, Border.cpp the line round a window it keeps on top.

#include "winshun.h"

#include "Border.h"
#include "Note.h"
#include "Pins.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

namespace {

constexpr const char* kIcon = "ph:push-pin";
constexpr const char* kOffIcon = "ph:push-pin-slash";
constexpr const char* kProblemIcon = "ph:warning";
constexpr ULONGLONG kRestoreWaitMs = 150;

struct Tracked {
    HWND hwnd = nullptr;
    DWORD pid = 0;
};

bool stillMine(const Tracked& t)
{
    if (!t.hwnd || !::IsWindow(t.hwnd) || !topmost::pinned(t.hwnd))
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(t.hwnd, &pid);
    return pid == t.pid;
}

class Topmost : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.topmost"; }

    void initialized() override
    {
        m_note = std::make_unique<topmost::Note>();
        m_borders = std::make_unique<topmost::Borders>();
        applyLook();
        applyBorder();
        applyHotkey();
    }

    void settingsChanged(const Json&) override
    {
        applyBorder();
        applyHotkey();
    }

    void appearanceChanged() override { applyLook(); }

    // The windows this plugin put on top come off it as it stops (turned off,
    // removed, Win顺 quitting): nothing is left on top with no way to undo it.
    void shuttingDown() override
    {
        m_borders.reset();
        m_note.reset();
        for (const Tracked& t : m_mine) {
            if (stillMine(t))
                topmost::setPinned(t.hwnd, false);
        }
        m_mine.clear();
    }

    void hotkey(const std::string&) override
    {
        const HWND fallback = m_borders ? m_borders->lastActive() : nullptr;
        const HWND hwnd = topmost::current(fallback);
        if (!hwnd) {
            log("info", "hotkey: no pinnable window (front: " + topmost::describeFacts(::GetForegroundWindow())
                    + "; fallback: " + topmost::describeFacts(fallback) + ")");
            say(nullptr, topmost::Tone::Problem, chinese() ? L"前面没有可以置顶的窗口" : L"No window in front to keep on top");
            return;
        }
        toggle(hwnd, !topmost::pinned(hwnd), false);
    }

    Items query(const Query& q) override
    {
        const bool zh = chinese();
        const std::wstring filter = topmost::lowered(winshun::wide(winshun::trim(q.text)));
        pruneMine();
        std::vector<topmost::Window> all = topmost::windows();
        // Also surface any window this plugin itself put on top that does not
        // appear in the standard Alt+Tab list (e.g. a floating tool window, an
        // owned secondary window, an untitled frameless window, or one on
        // another virtual desktop), so the user can always see and unpin it.
        for (const Tracked& t : m_mine) {
            if (std::ranges::any_of(all, [&](const topmost::Window& w) { return w.hwnd == t.hwnd; }))
                continue;
            topmost::Window w = topmost::describe(t.hwnd);
            if (w.title.empty())
                w.title = !w.program.empty() ? w.program : (zh ? L"(无标题窗口)" : L"(Untitled window)");
            all.push_back(std::move(w));
        }
        // Those on top first, each group front to back.
        std::ranges::stable_partition(all, [](const topmost::Window& w) { return w.pinned; });
        const auto onTop = std::ranges::count_if(all, [](const topmost::Window& w) { return w.pinned; });

        Items items;
        items.reserve(all.size() + 1);
        for (const topmost::Window& w : all) {
            if (!topmost::matches(w, filter))
                continue;
            const std::string program = winshun::utf8(w.program);
            // Each its own id: Win顺 lists one row per id (the first), so a
            // shared "window" left a single window in the list.
            Item row("window:" + std::to_string(reinterpret_cast<std::uintptr_t>(w.hwnd)), winshun::utf8(w.title));
            if (w.pinned)
                row.subtitle = (zh ? "已置顶 · Enter 取消置顶" : "On top · Enter to take it off") + (program.empty() ? "" : " · " + program);
            else
                row.subtitle = (zh ? "Enter 置顶" : "Enter to keep it on top") + (program.empty() ? "" : " · " + program);
            row.icon = w.path.empty() ? std::string(w.pinned ? kIcon : kOffIcon) : "file:" + winshun::utf8(w.path);
            row.data = Json::Object {{"window", std::to_string(reinterpret_cast<std::uintptr_t>(w.hwnd))},
                {"pid", static_cast<unsigned long long>(w.pid)}, {"on", !w.pinned}};
            items.push_back(std::move(row));
        }
        if (onTop > 1 && filter.empty()) {
            Item none("none", zh ? "全部取消置顶" : "Take every window off the top",
                zh ? std::to_string(onTop) + " 个窗口置顶着" : std::to_string(onTop) + " windows are on top");
            none.icon = kOffIcon;
            none.favorite = true; // the same each time: can be kept in Win顺's favorites
            items.push_back(none);
        }
        if (items.empty()) {
            Item nothing("nothing", all.empty() ? (zh ? "没有打开的窗口" : "No open windows") : (zh ? "没有这样的窗口" : "No such window"));
            nothing.icon = kProblemIcon;
            nothing.valid = false;
            items.push_back(nothing);
        }
        return items;
    }

    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        if (!a.action.empty() && a.action != "default")
            return {};
        const std::string id = a.item["id"].toString();
        if (id == "none") {
            unpinAll();
        } else if (id.starts_with("window")) { // "window:<handle>"; "window" from 1.1.0's rows
            const Json& data = a.item["data"];
            const HWND hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(std::strtoull(data["window"].toString().c_str(), nullptr, 10)));
            DWORD pid = 0;
            ::GetWindowThreadProcessId(hwnd, &pid);
            // The same window still: a handle can be another window's by now.
            if (!hwnd || !::IsWindow(hwnd) || pid != static_cast<DWORD>(data["pid"].toInt()))
                say(nullptr, topmost::Tone::Problem, chinese() ? L"这个窗口已经关了" : L"That window has closed");
            else {
                const bool on = data["on"].toBool();
                // Put on top from the list, it is brought to the front too:
                // that is why it was chosen.
                toggle(hwnd, on, on);
            }
        }
        return {winshun::effect::hide()};
    }

private:
    void pruneMine()
    {
        std::erase_if(m_mine, [](const Tracked& t) { return !stillMine(t); });
    }

    void unpinAll()
    {
        const bool zh = chinese();
        pruneMine();
        std::vector<HWND> targets;
        for (const topmost::Window& w : topmost::windows()) {
            if (w.pinned)
                targets.push_back(w.hwnd);
        }
        for (const Tracked& t : m_mine) {
            if (std::ranges::find(targets, t.hwnd) == targets.end())
                targets.push_back(t.hwnd);
        }
        if (targets.empty()) {
            if (m_borders)
                m_borders->clear();
            say(nullptr, topmost::Tone::Off, zh ? L"目前没有置顶的窗口" : L"No windows are on top");
            return;
        }
        int done = 0;
        int failed = 0;
        for (const HWND hwnd : targets) {
            const topmost::Result r = topmost::setPinned(hwnd, false);
            if (r == topmost::Result::Done || r == topmost::Result::Gone) {
                std::erase_if(m_mine, [hwnd](const Tracked& t) { return t.hwnd == hwnd; });
                if (m_borders)
                    m_borders->remove(hwnd);
                if (r == topmost::Result::Done)
                    ++done;
            } else {
                ++failed;
                log("warning", "unpinAll: could not unpin window (" + topmost::describeFacts(hwnd) + ")");
            }
        }
        if (failed == 0)
            say(nullptr, topmost::Tone::Off, zh ? L"已全部取消置顶" : L"No window is on top now");
        else if (done > 0)
            say(nullptr, topmost::Tone::Problem,
                zh ? L"已取消部分窗口置顶，仍有窗口无法修改" : L"Took some windows off the top; others could not be changed");
        else {
            const bool elevated = topmost::ownProcessElevated();
            say(nullptr, topmost::Tone::Problem,
                elevated ? (zh ? L"没能取消置顶（可能是系统保护窗口或程序无响应）"
                               : L"Could not take windows off the top (protected system window or not responding)")
                         : (zh ? L"没能取消置顶（可能是管理员窗口或程序无响应）"
                               : L"Could not take windows off the top (administrator or not responding)"));
        }
    }

    topmost::Look look() const
    {
        topmost::Look l;
        l.dark = theme() == "dark";
        l.rounded = appearance()["corners"].toString() != "square";
        const Json& native = appearance()["nativeLook"];
        if (!native.isObject())
            return l;
        if (native["rounded"].isBool())
            l.rounded = native["rounded"].toBool();
        if (native["dark"].isBool() && native["dark"].toBool() != l.dark)
            return l; // written for the other theme, a moment before it changes
        l.accent = topmost::argbOf(native["accent"].toString());
        l.accentFill = topmost::argbOf(native["accentFill"].toString());
        l.dangerFill = topmost::argbOf(native["dangerFill"].toString());
        l.background = topmost::argbOf(native["background"].toString());
        l.edge = topmost::argbOf(native["windowEdge"].toString());
        l.text = topmost::argbOf(native["text"].toString());
        return l;
    }

    void applyLook()
    {
        const topmost::Look l = look();
        if (m_note)
            m_note->setLook(l);
        // The accent that reads on the theme's own windows: a line, not a fill.
        if (m_borders)
            m_borders->setColour(l.accent ? (l.accent | 0xFF000000u) : l.dark ? 0xFF4CC2FF : 0xFF0F6CBD);
    }

    // The line round the windows this plugin keeps on top, by its setting
    // (on unless turned off).
    void applyBorder()
    {
        const Json& setting = settings()["border"];
        const bool on = !setting.isBool() || setting.toBool();
        if (on == m_border || !m_borders)
            return;
        m_border = on;
        if (!on) {
            m_borders->clear();
            return;
        }
        pruneMine();
        for (const Tracked& t : m_mine)
            m_borders->add(t.hwnd); // one no longer on top gets none
    }

    void say(HWND window, topmost::Tone tone, std::wstring text)
    {
        if (m_note)
            m_note->show(window, tone, std::move(text));
    }

    // True when the window is as asked now. What could not be done is said
    // on the window, with the reason.
    bool toggle(HWND hwnd, bool on, bool bringToFront)
    {
        const bool zh = chinese();
        switch (topmost::setPinned(hwnd, on)) {
        case topmost::Result::Done:
            // Without this one, and without those that closed or were taken
            // off by another program meanwhile.
            pruneMine();
            std::erase_if(m_mine, [hwnd](const Tracked& t) { return t.hwnd == hwnd; });
            if (on) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(hwnd, &pid);
                m_mine.push_back({hwnd, pid});
                if (bringToFront) {
                    if (::IsIconic(hwnd)) {
                        ::ShowWindowAsync(hwnd, SW_RESTORE);
                        const ULONGLONG until = ::GetTickCount64() + kRestoreWaitMs;
                        while (::IsWindow(hwnd) && ::IsIconic(hwnd) && ::GetTickCount64() < until)
                            ::Sleep(10);
                    }
                    ::SetForegroundWindow(hwnd);
                }
            }
            if (m_borders && on && m_border)
                m_borders->add(hwnd);
            else if (m_borders)
                m_borders->remove(hwnd);
            // Shown after SetForegroundWindow so the newly-activated topmost
            // window does not immediately rise above the feedback pill.
            say(hwnd, on ? topmost::Tone::On : topmost::Tone::Off, on ? (zh ? L"已置顶" : L"On top") : (zh ? L"已取消置顶" : L"No longer on top"));
            return true;
        case topmost::Result::Gone:
            say(nullptr, topmost::Tone::Problem, zh ? L"这个窗口已经关了" : L"That window has closed");
            return false;
        case topmost::Result::Hung:
            say(hwnd, topmost::Tone::Problem, zh ? L"这个程序没有响应，没能改" : L"The program is not responding; nothing changed");
            log("warning", "the window's program does not answer (" + topmost::describeFacts(hwnd) + ")");
            return false;
        case topmost::Result::Elevated: {
            const bool elevated = topmost::ownProcessElevated();
            say(hwnd, topmost::Tone::Problem,
                elevated ? (zh ? L"系统保护窗口，Windows 不让改它的置顶"
                               : L"Protected system window: Windows will not let it be changed")
                         : (zh ? L"管理员窗口改不了（以管理员身份运行 Win顺 后就能置顶）"
                               : L"Run as administrator: start WinShun as administrator to keep it on top"));
            log("warning", "Windows refused the change: higher integrity / UIAccess (" + topmost::describeFacts(hwnd) + ")");
            return false;
        }
        case topmost::Result::Refused:
            say(hwnd, topmost::Tone::Problem,
                zh ? L"这个窗口没有接受置顶更改" : L"This window did not accept the topmost change");
            log("warning", "the window did not accept the topmost change (" + topmost::describeFacts(hwnd) + ")");
            return false;
        }
        return false;
    }

    // The one shortcut, held by Win顺 for the plugin. Not had: said in the
    // log and, once per key, on screen.
    void applyHotkey()
    {
        const std::string key = winshun::trim(settings()["hotkey"].toString());
        if (key == m_hotkey)
            return;
        m_hotkey = key;
        const auto refused = registerHotkeys(key.empty() ? std::vector<std::string> {} : std::vector<std::string> {key});
        if (const auto found = refused.find(key); !key.empty() && found != refused.end()) {
            log("warning", "the shortcut " + key + " could not be registered: " + std::to_string(found->second));
            const std::wstring wide = winshun::wide(key);
            if (found->second == ERROR_NOT_SUPPORTED) // a Win顺 from before plugins' shortcuts (minWinShun keeps it from being installed there)
                say(nullptr, topmost::Tone::Problem,
                    chinese() ? L"这个版本的 Win顺 还不能替插件注册快捷键，更新后再用" : L"This WinShun cannot hold a plugin's shortcut yet; update it first");
            else
                say(nullptr, topmost::Tone::Problem,
                    chinese() ? L"窗口置顶的快捷键 " + wide + L" 用不了（多半被别的程序占着），到插件设置里换一个"
                              : L"The shortcut " + wide + L" could not be had (another program may hold it); choose another in the plugin's settings");
        }
    }

    std::unique_ptr<topmost::Note> m_note;
    std::unique_ptr<topmost::Borders> m_borders;
    bool m_border = false; // lines are drawn; set from the setting
    std::vector<Tracked> m_mine; // put on top by this plugin, still on top as far as it knows
    std::string m_hotkey = "\x01"; // none asked for yet
};

} // namespace

int main()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Topmost plugin;
    return plugin.serve();
}
