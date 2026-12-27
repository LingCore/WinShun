#include "Session.h"

#include "Rules.h"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <optional>
#include <ranges>

namespace tabs {

namespace {

constexpr std::string_view kHeader = "WinShun.ExplorerTabs.Session 1";

std::string utf8(std::wstring_view w)
{
    if (w.empty())
        return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(std::string_view s)
{
    if (s.empty())
        return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void write(std::string& out, std::string_view keyword, const std::vector<SavedWindow>& windows)
{
    for (const SavedWindow& w : windows) {
        out += keyword;
        for (const int value : {w.left, w.top, w.right, w.bottom, w.maximized ? 1 : 0, w.active})
            out += ' ' + std::to_string(value);
        out += '\n';
        for (const std::wstring& tab : w.tabs)
            out += "tab " + utf8(tab) + '\n';
    }
}

// "window 10 20 810 620 0 1": six whole numbers, nothing else.
std::optional<SavedWindow> windowFrom(std::string_view numbers)
{
    int values[6] {};
    for (int& value : values) {
        while (numbers.starts_with(' '))
            numbers.remove_prefix(1);
        const auto [end, error] = std::from_chars(numbers.data(), numbers.data() + numbers.size(), value);
        if (error != std::errc())
            return std::nullopt;
        numbers.remove_prefix(static_cast<std::size_t>(end - numbers.data()));
    }
    if (!numbers.empty())
        return std::nullopt;
    SavedWindow w;
    w.left = values[0];
    w.top = values[1];
    w.right = values[2];
    w.bottom = values[3];
    w.maximized = values[4] != 0;
    w.active = values[5];
    return w;
}

// Windows without a tab are no windows; the tab in front is one of them.
void tidy(std::vector<SavedWindow>& windows)
{
    std::erase_if(windows, [](const SavedWindow& w) { return w.tabs.empty(); });
    for (SavedWindow& w : windows) {
        if (w.active < -1 || w.active >= static_cast<int>(w.tabs.size()))
            w.active = 0;
    }
}

bool sameTabs(const SavedWindow& a, const SavedWindow& b)
{
    return std::ranges::equal(a.tabs, b.tabs, [](const std::wstring& x, const std::wstring& y) { return samePlace(x, y); });
}

bool shownIn(const std::wstring& place, const std::vector<SavedWindow>& windows)
{
    return std::ranges::any_of(windows, [&](const SavedWindow& w) {
        return std::ranges::any_of(w.tabs, [&](const std::wstring& tab) { return samePlace(tab, place); });
    });
}

// Whether a tab's own window is among those of `windows`, placed or not.
bool tabOpenIn(std::uintptr_t tab, const std::vector<SavedWindow>& windows)
{
    return std::ranges::any_of(windows, [&](const SavedWindow& w) {
        return std::ranges::find(w.tabIds, tab) != w.tabIds.end() || std::ranges::find(w.unplaced, tab) != w.unplaced.end();
    });
}

// `windows` closed at `time`: the latest of `closed`, in place of an entry
// with the same windows and tabs. `tabsOnly`: tabs closed in a window that
// is still there, which they keep the name of.
void close(std::vector<ClosedWindows>& closed, std::vector<SavedWindow> windows, long long time, bool tabsOnly = false)
{
    if (windows.empty())
        return;
    for (SavedWindow& window : windows) {
        if (!tabsOnly)
            window.id = 0;
        window.tabIds.clear();
        window.unplaced.clear();
    }
    std::erase_if(closed, [&](const ClosedWindows& c) { return std::ranges::equal(c.windows, windows, sameTabs); });
    if (!closed.empty() && time <= closed.front().at)
        time = closed.front().at + 1; // names the entry: no two the same
    closed.insert(closed.begin(), {std::move(windows), time});
    if (closed.size() > kClosedKept)
        closed.resize(kClosedKept);
}

} // namespace

std::string serialize(const Session& session)
{
    std::string out(kHeader);
    out += '\n';
    out += session.open ? "open 1\n" : "open 0\n";
    write(out, "window", session.windows);
    write(out, "previous", session.previous);
    // Lines of their own, tabs too: a version before 1.2.0 passes them over
    // whole (it would take a "tab" line for the window above).
    for (const ClosedWindows& c : session.closed) {
        out += "closed " + std::to_string(c.at) + '\n';
        for (const SavedWindow& w : c.windows) {
            out += "closedwindow";
            for (const int value : {w.left, w.top, w.right, w.bottom, w.maximized ? 1 : 0, w.active})
                out += ' ' + std::to_string(value);
            out += '\n';
            for (const std::wstring& tab : w.tabs)
                out += "closedtab " + utf8(tab) + '\n';
        }
    }
    return out;
}

Session parseSession(std::string_view text)
{
    Session session;
    std::vector<SavedWindow>* list = nullptr; // the one the last window line went to
    bool first = true;
    for (const auto part : text | std::views::split('\n')) {
        std::string_view line(part.begin(), part.end());
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        if (first) {
            first = false;
            if (line != kHeader)
                return {};
            continue;
        }
        if (line == "open 1" || line == "open 0") {
            session.open = line == "open 1";
        } else if (line.starts_with("window ") || line.starts_with("previous ")) {
            const bool current = line.starts_with("window ");
            list = nullptr;
            if (const auto w = windowFrom(line.substr(line.find(' ')))) {
                list = current ? &session.windows : &session.previous;
                list->push_back(*w);
            }
        } else if (line.starts_with("tab ") && list) {
            if (std::wstring place = wide(line.substr(4)); !place.empty())
                list->back().tabs.push_back(std::move(place));
        } else if (line.starts_with("closed ")) {
            // "closed 1733300000": when; its windows and their tabs follow.
            list = nullptr;
            const std::string_view number = line.substr(7);
            long long at = 0;
            const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), at);
            if (error == std::errc() && end == number.data() + number.size())
                session.closed.push_back({{}, at});
            else
                session.closed.push_back({{}, -1}); // not read: what follows goes with it
        } else if (line.starts_with("closedwindow ") && !session.closed.empty()) {
            list = nullptr;
            if (const auto w = windowFrom(line.substr(12))) {
                list = &session.closed.back().windows;
                list->push_back(*w);
            }
        } else if (line.starts_with("closedtab ") && list && !session.closed.empty() && list == &session.closed.back().windows) {
            if (std::wstring place = wide(line.substr(10)); !place.empty())
                list->back().tabs.push_back(std::move(place));
        }
    }
    tidy(session.windows);
    tidy(session.previous);
    for (ClosedWindows& c : session.closed)
        tidy(c.windows);
    std::erase_if(session.closed, [](const ClosedWindows& c) { return c.at < 0 || c.windows.empty(); });
    if (session.closed.size() > kClosedKept)
        session.closed.resize(kClosedKept);
    if (session.windows.empty())
        session.open = false;
    return session;
}

Session noted(Session stored, std::vector<SavedWindow> now, long long time)
{
    tidy(now);
    if (stored.open) {
        std::vector<SavedWindow> gone;
        std::vector<SavedWindow> lost; // the tabs gone from a window that stayed, a window each
        for (const SavedWindow& was : stored.windows) {
            if (!was.id)
                continue;
            const auto still = std::ranges::find(now, was.id, &SavedWindow::id);
            if (still == now.end()) {
                // Only a vanished window might have become tabs elsewhere.
                if (!std::ranges::all_of(was.tabs, [&](const std::wstring& tab) { return shownIn(tab, now); }))
                    gone.push_back(was);
                continue;
            }
            if (was.tabIds.size() != was.tabs.size() || still->tabIds.size() != still->tabs.size()
                || was.tabIds == still->tabIds)
                continue;
            SavedWindow tabs;
            tabs.id = was.id;
            for (std::size_t i = 0; i < was.tabs.size(); ++i) {
                if (i < still->tabIds.size() && was.tabIds[i] == still->tabIds[i])
                    continue;
                if (!tabOpenIn(was.tabIds[i], now) && !shownIn(was.tabs[i], now))
                    tabs.tabs.push_back(was.tabs[i]);
            }
            if (!tabs.tabs.empty())
                lost.push_back(std::move(tabs));
        }
        close(stored.closed, std::move(gone), time);
        for (SavedWindow& tabs : lost)
            close(stored.closed, {std::move(tabs)}, time, true);
    }
    stored.open = !now.empty();
    if (stored.open)
        stored.windows = std::move(now);
    return stored;
}

Session withoutClosed(Session session, long long at)
{
    std::erase_if(session.closed, [&](const ClosedWindows& c) { return c.at == at; });
    return session;
}

Session newLogon(Session stored, long long time)
{
    for (SavedWindow& window : stored.windows) {
        window.id = 0; // the windows of a logon that is over
        window.tabIds.clear();
        window.unplaced.clear();
    }
    for (ClosedWindows& closed : stored.closed) {
        for (SavedWindow& window : closed.windows)
            window.id = 0;
    }
    stored.previous = stored.windows;
    if (stored.open)
        close(stored.closed, stored.windows, time);
    return stored;
}

std::vector<ClosedWindows> closedToOpen(const Session& session)
{
    std::vector<ClosedWindows> left = session.closed;
    if (session.open) {
        std::erase_if(left, [&](const ClosedWindows& c) {
            return std::ranges::all_of(c.windows, [&](const SavedWindow& w) {
                return std::ranges::all_of(w.tabs, [&](const std::wstring& tab) { return shownIn(tab, session.windows); });
            });
        });
    }
    return left;
}

std::wstring leafName(std::wstring_view place)
{
    if (place.size() < 3 || place.starts_with(L"::"))
        return {};
    while (place.size() > 3 && (place.back() == L'\\' || place.back() == L'/'))
        place.remove_suffix(1);
    const std::size_t slash = place.find_last_of(L"\\/");
    if (slash == std::wstring_view::npos)
        return {};
    // "D:\" and "\\server\share" are their own names.
    const bool root = slash == place.size() - 1 || (place.starts_with(L"\\\\") && place.find_first_of(L"\\/", 2) == slash);
    return std::wstring(root ? place : place.substr(slash + 1));
}

int tabCount(const std::vector<SavedWindow>& windows)
{
    int count = 0;
    for (const SavedWindow& w : windows)
        count += static_cast<int>(w.tabs.size());
    return count;
}

std::vector<Reopen> planRestore(const std::vector<SavedWindow>& saved, const std::vector<OpenWindow>& open)
{
    const auto holder = [&](const std::wstring& place) -> const OpenWindow* {
        const auto it = std::ranges::find_if(open, [&](const OpenWindow& w) {
            return std::ranges::any_of(w.tabs, [&](const std::wstring& tab) { return !tab.empty() && samePlace(tab, place); });
        });
        return it != open.end() ? &*it : nullptr;
    };
    std::vector<Reopen> plan;
    for (const SavedWindow& window : saved) {
        Reopen reopen;
        reopen.window = window;
        reopen.window.tabs.clear();
        reopen.window.active = -1;
        for (std::size_t i = 0; i < window.tabs.size(); ++i) {
            const std::wstring& place = window.tabs[i];
            if (place.empty() || tabsCannotHost(place))
                continue;
            if (const OpenWindow* there = holder(place)) {
                if (!reopen.into)
                    reopen.into = there->id;
                continue;
            }
            if (static_cast<int>(i) == window.active)
                reopen.window.active = static_cast<int>(reopen.window.tabs.size());
            reopen.window.tabs.push_back(place);
        }
        if (reopen.window.tabs.empty())
            continue;
        if (!window.placed() && !open.empty()) {
            // Tabs closed in a window: back where they were, or with the window in front.
            const bool there = std::ranges::any_of(open, [&](const OpenWindow& w) { return w.id == window.id; });
            if (!there || !window.id)
                reopen.into = reopen.into ? reopen.into : open.back().id;
            else
                reopen.into = window.id;
            reopen.front = true;
        }
        if (reopen.into)
            reopen.window.active = -1; // the user's window: what is in front there stays (unless `front`)
        plan.push_back(std::move(reopen));
    }
    return plan;
}

} // namespace tabs
