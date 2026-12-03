// WinShunKill.exe: the winshun.kill plugin ("结束进程") that comes with Win顺,
// a resident C++ plugin on the single-header SDK (src/plugins-sdk/winshun.h).
// `kill <name or PID>` lists the processes so named, the biggest first (a
// name is looked for in the process's name, its window's title and its
// program's description: `kill 微信`, `kill 记事本`); Enter ends one,
// Ctrl+Enter ends it with its children. It was a PowerShell script; as a
// program of its own it may declare `elevated`: while Win顺 runs as
// administrator, so does it, and it ends processes run as administrator too
// (GitHub #517). No Qt, the C runtime linked in. The processes are
// Processes.cpp's, which tests/tst_kill.cpp builds in again.

#include "Processes.h"

#include "winshun.h"

#include <algorithm>
#include <cstdlib>
#include <unordered_map>

namespace {

using winshun::utf8;
using winshun::wide;

// `pattern` with %2 and %1 put in (%2 first: a name with "%2" in it stays as it is).
std::string fill(std::string pattern, const std::string& first, const std::string& second = {})
{
    if (const std::size_t at = pattern.find("%2"); at != std::string::npos)
        pattern.replace(at, 2, second);
    if (const std::size_t at = pattern.find("%1"); at != std::string::npos)
        pattern.replace(at, 2, first);
    return pattern;
}

bool allDigits(const std::string& s)
{
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

class Kill : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.kill"; }

    winshun::Items query(const winshun::Query& q) override { return rows(q.text); }

    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        const winshun::Json& data = a.item["data"];
        const auto pid = static_cast<unsigned long>(data["pid"].toInt());
        const std::string title = a.item["title"].toString();
        if (pid == 0)
            return {winshun::effect::keep()};
        const std::uint64_t started = std::strtoull(data["started"].toString().c_str(), nullptr, 10);
        const bool children = a.action == "killTree";
        const kill::Ending ending = kill::end(pid, started, children);
        std::string said;
        switch (ending.outcome) {
        case kill::Outcome::Ended:
            if (ending.childrenLeft > 0)
                said = fill(say("已结束 %1，有 %2 个子进程没能结束", "Ended %1; %2 of its child processes could not be ended"), title,
                    std::to_string(ending.childrenLeft));
            else
                said = fill(say("已结束 %1", "Ended %1"), title);
            return {winshun::effect::notify(said), winshun::effect::hide()};
        case kill::Outcome::Gone: // the list is read again: the row goes
            return {winshun::effect::notify(fill(say("%1 已经退出了", "%1 has already exited"), title)),
                winshun::effect::replace(rows(a.text)), winshun::effect::keep()};
        case kill::Outcome::Denied:
            said = kill::factsOf(pid).reach == kill::Reach::NeedsAdmin
                ? fill(say("要结束 %1，先以管理员身份运行 Win顺", "To end %1, run Win顺 as administrator first"), title)
                : fill(say("%1 受 Windows 保护，结束不了", "%1 is protected by Windows and cannot be ended"), title);
            break;
        case kill::Outcome::Critical:
            said = fill(say("%1 是 Windows 必需的进程，结束它电脑会蓝屏，没有结束",
                            "%1 is one Windows cannot run without (ending it stops the PC with a blue screen); not ended"),
                title);
            break;
        case kill::Outcome::Failed:
            said = fill(say("没有结束 %1：%2", "Could not end %1: %2"), title, utf8(kill::errorText(ending.error)));
            break;
        }
        return {winshun::effect::notify(said), winshun::effect::keep()};
    }

private:
    std::string say(const char* zh, const char* en) const { return chinese() ? zh : en; }

    winshun::Items rows(const std::string& typed)
    {
        const std::string text = winshun::trim(typed);
        const winshun::Json& s = settings();
        long long most = s["maxRows"].toInt(30);
        if (most <= 0)
            most = 30;
        const auto titles = kill::windowTitles();
        const auto titleOf = [&](unsigned long pid) {
            const auto it = titles.find(pid);
            return it == titles.end() ? std::wstring() : it->second;
        };
        // Its window's title and its program's description: read for the
        // processes whose name does not have the words only.
        const auto moreWords = [&](unsigned long pid) {
            std::wstring words = titleOf(pid);
            if (const std::wstring path = kill::pathOf(pid); !path.empty())
                words += L'\n' + description(path);
            return words;
        };
        const std::vector<kill::Process> picked = kill::pick(kill::snapshot(), wide(text), s["showSystem"].toBool(),
            static_cast<std::size_t>(std::min<long long>(most, 200)), ::GetCurrentProcessId(), moreWords);

        winshun::Items items;
        int n = 0;
        for (const kill::Process& p : picked) {
            const kill::Facts facts = kill::factsOf(p.pid);
            const std::wstring windowTitle = titleOf(p.pid);
            const std::wstring about = description(facts.path);
            std::string subtitle = "PID " + std::to_string(p.pid) + " · " + std::to_string(p.workingSet >> 20) + " MB";
            if (const std::string note = reachNote(facts.reach); !note.empty())
                subtitle += " · " + note;
            // What it is: its window, else what its program says it is, else where it is.
            if (const std::wstring& what = !windowTitle.empty() ? windowTitle : !about.empty() ? about : facts.path; !what.empty())
                subtitle += " · " + utf8(what);
            const std::string name = utf8(p.name);
            items.push_back(winshun::Item("pid-" + std::to_string(p.pid), name, subtitle)
                    .withIcon(facts.path.empty() ? "glyph:U+E7F8" : "file:" + utf8(facts.path))
                    .withCopy(std::to_string(p.pid))
                    .withScore(std::max(1, 90 - n))
                    .withData(winshun::Json::Object {{"pid", p.pid}, {"started", std::to_string(facts.started)},
                        {"path", utf8(facts.path)}}));
            items.back().match = name + " " + std::to_string(p.pid) + " " + utf8(windowTitle) + " " + utf8(about);
            ++n;
        }
        if (items.empty()) {
            const std::string none = text.empty() ? say("没有可以列出的进程", "No process to list")
                : allDigits(text)                 ? fill(say("没有 PID 为 %1 的进程", "No process with PID %1"), text)
                                                  : fill(say("没有叫 %1 的进程", "No process named %1"), text);
            items.push_back(winshun::Item("none", none).withIcon("glyph:U+E711").invalid());
        }
        return items;
    }

    std::string reachNote(kill::Reach reach) const
    {
        switch (reach) {
        case kill::Reach::Endable: return {};
        case kill::Reach::NeedsAdmin: return say("以管理员身份运行 Win顺 才能结束", "needs Win顺 run as administrator to end");
        case kill::Reach::Protected: return say("受 Windows 保护，结束不了", "protected by Windows; cannot be ended");
        case kill::Reach::Critical: return say("Windows 必需的进程，不能结束", "Windows needs it; cannot be ended");
        }
        return {};
    }

    // By program, kept while the plugin runs (many processes share one:
    // read once each).
    std::wstring description(const std::wstring& path)
    {
        if (path.empty())
            return {};
        const std::wstring key = kill::lower(path);
        if (const auto it = m_descriptions.find(key); it != m_descriptions.end())
            return it->second;
        if (m_descriptions.size() > 4000)
            m_descriptions.clear();
        return m_descriptions.emplace(key, kill::descriptionOf(path)).first->second;
    }

    std::unordered_map<std::wstring, std::wstring> m_descriptions;
};

} // namespace

int main()
{
    Kill plugin;
    return plugin.serve();
}
