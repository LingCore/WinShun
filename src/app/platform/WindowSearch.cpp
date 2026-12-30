#include "WindowSearch.h"
#include "Query.h"
#include "TrayPrograms.h"
#include "Win32Util.h"

#include <QFileInfo>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::windowsearch {
namespace {

bool taskWindow(HWND window)
{
    if (!::IsWindow(window) || !::IsWindowVisible(window) || !::IsWindowEnabled(window)
        || window == ::GetShellWindow())
        return false;
    const auto style = ::GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))
        return false;
    if (::GetWindow(window, GW_OWNER) && !(style & WS_EX_APPWINDOW))
        return false;
    DWORD cloaked = 0;
    return FAILED(::DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
}

// GetWindowText sends WM_GETTEXT to a window of this process, which waits
// for the thread that owns it; InternalGetWindowText reads the caption kept
// by the system, as GetWindowText does for other processes' windows.
QString caption(HWND window, DWORD process)
{
    std::array<wchar_t, 2048> text {};
    const int size = static_cast<int>(text.size());
    const int length = process == ::GetCurrentProcessId() ? ::InternalGetWindowText(window, text.data(), size)
                                                          : ::GetWindowTextW(window, text.data(), size);
    return QString::fromWCharArray(text.data(), length).trimmed();
}

} // namespace

SearchResults snapshot(Own own)
{
    struct Context { DWORD excluded; SearchResults rows; } context {own == Own::Excluded ? ::GetCurrentProcessId() : 0, {}};
    ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& context = *reinterpret_cast<Context*>(data);
        DWORD pid = 0;
        const DWORD tid = ::GetWindowThreadProcessId(window, &pid);
        if (!pid || pid == context.excluded || !taskWindow(window))
            return TRUE;
        const QString title = caption(window, pid);
        if (title.isEmpty())
            return TRUE;
        SearchResult row;
        row.name = title;
        row.app = AppKind::Window;
        row.windowHandle = reinterpret_cast<quintptr>(window);
        row.windowProcess = pid;
        row.windowThread = tid;
        row.path = u"winshun-window:%1/%2/%3"_s.arg(pid).arg(tid).arg(row.windowHandle);
        if (win32::UniqueHandle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)); process.valid()) {
            std::array<wchar_t, 32768> path {};
            DWORD length = static_cast<DWORD>(path.size());
            if (::QueryFullProcessImageNameW(process.get(), 0, path.data(), &length))
                row.target = QString::fromWCharArray(path.data(), static_cast<int>(length));
        }
        context.rows.append(std::move(row));
        return context.rows.size() < 256; // no unbounded caption/process scan per key
    }, reinterpret_cast<LPARAM>(&context));
    return context.rows;
}

SearchResults matching(const SearchResults& windows, const QString& text, bool regex, const AppList* apps)
{
    const auto query = parseQuery(text, regex);
    if (query.isEmpty() || !query.error.isEmpty() || query.hasFilters())
        return {};
    const NameMatcher matcher(query);

    std::string_view initials;
    if (!regex && query.alternatives.empty() && query.terms.size() == 1 && query.extensions.empty()
        && !query.filter.any()) {
        const QueryTerm& t = query.terms.front();
        const auto isAsciiAlnum = [](char c) {
            const auto u = static_cast<unsigned char>(c);
            return (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9');
        };
        if (!t.negated && !t.wildcard && !t.regex && !t.fuzzy && t.ancestors.empty() && t.text.size() >= 2
            && std::ranges::all_of(t.text, isAsciiAlnum))
            initials = t.text;
    }

    std::vector<std::optional<std::size_t>> matchedApps;
    if (apps && !apps->empty() && !windows.isEmpty()) {
        QStringList targets;
        targets.reserve(windows.size());
        for (const auto& window : windows)
            targets.append(window.target);
        matchedApps = tray::appsFor(*apps, targets);
    }

    const AppAliases& builtInAliases = AppAliases::builtIn();
    SearchResults rows;
    for (qsizetype i = 0; i < windows.size(); ++i) {
        const auto& window = windows[i];
        const QString exeName = QFileInfo(window.target).completeBaseName();
        std::vector<std::string> programNames;
        const auto addName = [&](const std::string& candidate) {
            if (!candidate.empty() && std::ranges::find(programNames, candidate) == programNames.end())
                programNames.push_back(candidate);
        };
        addName(exeName.toStdString());

        bool abbreviationHit = false;
        int initialsScore = -1;
        const AppInfo* app = (i < static_cast<qsizetype>(matchedApps.size()) && matchedApps[static_cast<std::size_t>(i)])
            ? &(*apps)[*matchedApps[static_cast<std::size_t>(i)]]
            : nullptr;
        if (app) {
            addName(app->nameUtf8.empty() ? app->name.toStdString() : app->nameUtf8);
            if (!app->otherNamesUtf8.empty()) {
                for (const std::string& other : app->otherNamesUtf8)
                    addName(other);
            } else {
                for (const QString& other : app->otherNames)
                    addName(other.toStdString());
            }
            for (const std::string& alias : app->aliases)
                addName(alias);
            addName(app->program);
            if (!initials.empty()) {
                if (std::ranges::find(app->abbreviations, initials) != app->abbreviations.end())
                    abbreviationHit = true;
                if (!app->initials.empty() && app->initials.starts_with(initials))
                    initialsScore = initials.size() == app->initials.size() ? 45 : 30;
            }
        } else if (!window.target.isEmpty()) {
            // Portable or unlisted program: still recognize its built-in names/aliases
            // (e.g. Weixin.exe -> 微信 / WeChat, GitHub #859).
            if (const AppAliases::Entry* entry = builtInAliases.find({}, exeName, window.target, {})) {
                for (const QString& other : entry->names)
                    addName(other.toStdString());
                for (const QString& alias : entry->aliases)
                    addName(alias.toStdString());
                if (!initials.empty()
                    && std::ranges::find(entry->abbreviations, initials) != entry->abbreviations.end())
                    abbreviationHit = true;
            }
        }

        const std::string title = window.name.toStdString();
        int score = matcher.matchName(title);
        int programScore = -1;
        for (const std::string& name : programNames) {
            programScore = std::max(programScore, matcher.matchName(name));
            score = std::max(score, matcher.matchName(title + ' ' + name));
        }
        if ((abbreviationHit || initialsScore >= 0)
            && matcher.passesNameFilters(programNames.empty() ? title : programNames.front())) {
            if (abbreviationHit)
                programScore = std::max(programScore, 112);
            if (initialsScore >= 0)
                programScore = std::max(programScore, initialsScore);
        }
        score = std::max(score, programScore);
        if (score < 0)
            continue;
        auto row = window;
        row.score = score;
        // By what it says alone, not by what it is (placeWindows, GitHub #591, #859).
        row.windowByTitle = programScore < 0;
        rows.append(std::move(row));
    }
    // Equal matches retain front-to-back order; multiple documents/windows
    // from one application remain distinct and selectable.
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.score > b.score; });
    if (rows.size() > 8)
        rows.resize(8);
    return rows;
}

bool current(const SearchResult& row)
{
    if (!row.isWindow() || !row.windowHandle || !row.windowProcess)
        return false;
    const HWND window = reinterpret_cast<HWND>(row.windowHandle);
    DWORD pid = 0;
    const DWORD tid = ::GetWindowThreadProcessId(window, &pid);
    return pid == row.windowProcess && tid == row.windowThread && taskWindow(window)
        && caption(window, pid) == row.name;
}

Activation activate(const SearchResult& row)
{
    if (!current(row))
        return Activation::Gone;
    const HWND window = reinterpret_cast<HWND>(row.windowHandle);
    if (::IsIconic(window))
        ::ShowWindowAsync(window, SW_RESTORE);
    return ::SetForegroundWindow(window) ? Activation::Switched : Activation::Refused;
}

bool closeWindow(const SearchResult& row)
{
    if (!current(row))
        return false;
    return ::PostMessageW(reinterpret_cast<HWND>(row.windowHandle), WM_CLOSE, 0, 0) != 0;
}

} // namespace ws::windowsearch
