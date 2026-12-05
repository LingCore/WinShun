// WinShunExplorerTabs.exe: the winshun.explorer-tabs plugin in the plugin
// library (package/, "资源管理器标签页"; not in the setup). A resident C++
// plugin on the single-header SDK (src/plugins-sdk/winshun.h), started with
// Win顺 and kept running: a folder window that opens while another File
// Explorer window is there becomes a tab of that window instead (as
// ExplorerTabUtility does). The rules are Rules.cpp, the watching and moving
// Engine.cpp. The keyword 标签页 / tabs says whether it is on and pauses it.
//
// Dev-only switches, from runtime.env of a test copy of the manifest (the
// runner gives a plugin the user's default environment, not Win顺's):
//   WINSHUN_TABS_TEST_ROOT  act only on folders under this folder, and only
//                           use windows whose tabs are all under it
//   WINSHUN_TABS_TEST_MARK  a window whose title has this may be hidden
//                           before its folder is known (else only after)
//   WINSHUN_TABS_BYPASS=1   as if Ctrl+Shift were held
//   WINSHUN_TABS_FAIL=1     every navigation of the new tab fails
//   WINSHUN_TABS_TRACE      a file for one timing line per window
//   WINSHUN_TABS_LOGON=1    this start counts as the first after a logon
//                           (the tabs kept from before are opened again)

#include "winshun.h"

#include "Engine.h"
#include "Keeper.h"
#include "ReopenKey.h"

#include <shlobj.h>

#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

namespace {

constexpr const char* kIcon = "glyph:U+E838"; // FolderOpen
constexpr const char* kPauseIcon = "glyph:U+E769"; // Pause
constexpr const char* kPlayIcon = "glyph:U+E768"; // Play
constexpr const char* kRestoreIcon = "glyph:U+E81C"; // History

// The Windows build (RtlGetVersion does not lie to a program without a
// manifest), 0 when it cannot be read.
unsigned windowsBuild()
{
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    const auto get = ntdll ? reinterpret_cast<Fn>(reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlGetVersion"))) : nullptr;
    OSVERSIONINFOW v {sizeof v};
    return get && get(&v) == 0 ? v.dwBuildNumber : 0;
}


// What a tab's place goes by: a folder's own name; for a place that is no
// path (此电脑, 主文件夹) what the shell calls it.
std::string placeName(const std::wstring& place)
{
    if (const std::wstring leaf = tabs::leafName(place); !leaf.empty())
        return winshun::utf8(leaf);
    std::wstring name = place;
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    PIDLIST_ABSOLUTE pidl = nullptr;
    PWSTR text = nullptr;
    if (SUCCEEDED(::SHParseDisplayName(place.c_str(), nullptr, &pidl, 0, nullptr))
        && SUCCEEDED(::SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &text)) && text && *text)
        name = text;
    ::CoTaskMemFree(text);
    ::CoTaskMemFree(pidl);
    if (SUCCEEDED(com))
        ::CoUninitialize();
    return winshun::utf8(name);
}

// What was closed, in a row: "文档、下载、图片 等 5 个标签页", the first three
// by name; "2 个窗口：…" before it when it was more than one window.
std::string tabNames(const tabs::ClosedWindows& closed, bool zh)
{
    constexpr std::size_t kNamed = 3;
    std::vector<std::wstring> places;
    for (const tabs::SavedWindow& window : closed.windows)
        places.insert(places.end(), window.tabs.begin(), window.tabs.end());
    std::string names;
    for (std::size_t i = 0; i < places.size() && i < kNamed; ++i)
        names += (i ? (zh ? "、" : ", ") : "") + placeName(places[i]);
    const std::string count = std::to_string(places.size());
    if (places.size() > kNamed)
        names += zh ? " 等 " + count + " 个标签页" : " and more, " + count + " tabs";
    else if (places.size() > 1)
        names += zh ? "（" + count + " 个标签页）" : " (" + count + " tabs)";
    if (closed.windows.size() < 2)
        return names;
    const std::string windows = std::to_string(closed.windows.size());
    return (zh ? windows + " 个窗口：" : windows + " windows: ") + names;
}

// How long ago, in whole minutes, hours or days.
std::string ago(long long seconds, bool zh)
{
    if (seconds < 60)
        return zh ? "刚刚关掉" : "closed just now";
    const long long minutes = seconds / 60;
    const std::string amount = minutes < 60 ? std::to_string(minutes) + (zh ? " 分钟" : " min")
        : minutes < 60 * 24 ? std::to_string(minutes / 60) + (zh ? " 小时" : " h")
                            : std::to_string(minutes / (60 * 24)) + (zh ? " 天" : " d");
    return zh ? amount + "前关掉" : "closed " + amount + " ago";
}

tabs::Settings settingsFrom(const Json& s)
{
    tabs::Settings out;
    if (s["merge"].isBool())
        out.merge = s["merge"].toBool();
    if (s["reuse"].isBool())
        out.reuse = s["reuse"].toBool();
    out.target = s["target"].toString() == "first" ? tabs::Target::First : tabs::Target::Recent;
    out.windowsFor = tabs::programList(winshun::wide(s["windowsFor"].toString()));
    return out;
}

// The setting "reopenKey"; on where it is not there (a manifest from before 1.3.0).
bool reopenKeyOn(const Json& s)
{
    return !s["reopenKey"].isBool() || s["reopenKey"].toBool();
}

class ExplorerTabs : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.explorer-tabs"; }

    void initialized() override
    {
        // Explorer has no tabs before Windows 11 22H2: the new-tab command does
        // nothing there, and waiting for a tab would only keep every new
        // window hidden for seconds. Touch nothing, as if not installed.
        const unsigned build = windowsBuild();
        if (!tabs::explorerHasTabs(build)) {
            m_unsupported = true;
            log("info", "File Explorer has no tabs on this Windows (build " + std::to_string(build)
                    + ", tabs need 22621 = Windows 11 22H2); not touching any window");
            return;
        }
        tabs::Options o;
        o.settings = settingsFrom(settings());
        o.restriction.root = winshun::wide(winshun::env("WINSHUN_TABS_TEST_ROOT"));
        o.testMark = winshun::wide(winshun::env("WINSHUN_TABS_TEST_MARK"));
        o.forceBypass = winshun::env("WINSHUN_TABS_BYPASS") == "1";
        o.failNavigation = winshun::env("WINSHUN_TABS_FAIL") == "1";
        o.trace = winshun::wide(winshun::env("WINSHUN_TABS_TRACE"));
        if (!dataDir().empty()) {
            ::CreateDirectoryW(winshun::wide(dataDir()).c_str(), nullptr);
            o.journal = winshun::wide(dataDir()) + L"\\hidden.txt";
            m_pauseFile = winshun::wide(dataDir()) + L"\\paused";
        }
        o.log = [this](const std::string& text) { log("info", text); };
        if (o.restriction.active())
            log("info", "restricted to " + winshun::utf8(o.restriction.root));
        m_engine = std::make_unique<tabs::Engine>(std::move(o));
        // Paused stays paused (a file in the data folder) until resumed.
        if (!m_pauseFile.empty() && ::GetFileAttributesW(m_pauseFile.c_str()) != INVALID_FILE_ATTRIBUTES)
            m_engine->setPaused(true);
        m_engine->start();
        // The open tabs are kept whether or not they come back by themselves:
        // the keyword's second row brings them back when asked.
        if (!dataDir().empty()) {
            tabs::KeeperOptions k;
            k.file = winshun::wide(dataDir()) + L"\\session.txt";
            k.restoreAtLogon = settings()["restore"].toBool();
            k.reopenWithExplorer = settings()["reopen"].toBool();
            k.restriction.root = winshun::wide(winshun::env("WINSHUN_TABS_TEST_ROOT"));
            k.asIfLogon = winshun::env("WINSHUN_TABS_LOGON") == "1";
            k.hold = [engine = m_engine.get()](bool held) { engine->setHeld(held); };
            k.log = [this](const std::string& text) { log("info", text); };
            m_keeper = std::make_unique<tabs::Keeper>(std::move(k));
            m_keeper->start();
            // Ctrl+Shift+T in File Explorer: what was closed last, a tab or a window (GitHub #572).
            m_reopenKey = std::make_unique<tabs::ReopenKey>([keeper = m_keeper.get()] { keeper->reopenLatest(); },
                [this](const std::string& text) { log("info", text); });
            m_reopenKey->setEnabled(reopenKeyOn(settings()));
        }
    }

    void settingsChanged(const Json& s) override
    {
        if (m_engine)
            m_engine->configure(settingsFrom(s));
        if (m_keeper)
            m_keeper->setReopenWithExplorer(s["reopen"].toBool());
        if (m_reopenKey)
            m_reopenKey->setEnabled(reopenKeyOn(s));
    }

    void shuttingDown() override
    {
        m_reopenKey.reset(); // first: it asks the keeper
        if (m_keeper)
            m_keeper->stop(); // first: it may be holding the engine
        if (m_engine)
            m_engine->stop();
    }

    Items query(const Query& q) override
    {
        (void)q;
        const bool zh = chinese();
        const bool on = settingsFrom(settings()).merge;
        const bool paused = m_engine && m_engine->paused();
        const int merged = m_engine ? m_engine->merged() : 0;
        Items items;
        Item status("status", "");
        if (m_unsupported) {
            status.title = zh ? "资源管理器标签页需要 Windows 11 22H2 或更新" : "Explorer tabs need Windows 11 22H2 or newer";
            status.subtitle = zh ? "这台电脑上不会生效，新开的文件夹窗口照常是窗口" : "Not active on this computer: folder windows stay windows";
            status.icon = kIcon;
            status.valid = false;
        } else if (!on) {
            status.title = zh ? "新开的文件夹窗口不并成标签页" : "New folder windows stay windows";
            status.subtitle = zh ? "在设置 → 插件 → 资源管理器标签页里打开" : "Turn it on in Settings → Plugins → Explorer tabs";
            status.icon = kIcon;
            status.valid = false;
        } else if (paused) {
            status.title = zh ? "资源管理器标签页已暂停" : "Explorer tabs paused";
            status.subtitle = zh ? "Enter 恢复：新开的文件夹窗口再并成标签页" : "Enter to resume: new folder windows become tabs again";
            status.icon = kPlayIcon;
        } else {
            status.title = zh ? "新开的文件夹窗口会并成标签页" : "New folder windows become tabs";
            const std::string count = std::to_string(merged);
            status.subtitle = zh ? "Win顺 启动后已并入 " + count + " 个 · 按住 Ctrl+Shift 打开就是新窗口 · Enter 暂停"
                                 : count + " merged since WinShun started · hold Ctrl+Shift for a window · Enter to pause";
            status.icon = kPauseIcon;
        }
        items.push_back(status);
        // "Last time" is the window closed last (GitHub #567); with none
        // closed since (or all of them open again), what the logon before left.
        // The windows open when the last logon ended are among the closed ones
        // (from 1.2.0 on; a file kept by a version before has only those).
        const std::vector<tabs::ClosedWindows> closed = m_keeper ? m_keeper->closed() : std::vector<tabs::ClosedWindows>();
        const tabs::Keeper::Left left = m_keeper ? m_keeper->left() : tabs::Keeper::Left {};
        const std::string skipped = zh ? " · 已经开着的不重复打开" : " · those open already are skipped";
        if (!closed.empty() || left.tabs > 0) {
            Item restore("restore", zh ? "打开上次的标签页" : "Open the tabs from last time");
            if (closed.empty())
                restore.subtitle = (zh ? "上次登录留下 " + std::to_string(left.windows) + " 个窗口、" + std::to_string(left.tabs) + " 个标签页"
                                       : std::to_string(left.windows) + " window(s), " + std::to_string(left.tabs) + " tab(s) left by the last logon")
                    + skipped;
            else
                restore.subtitle = (zh ? "上次关掉的：" : "Closed last: ") + tabNames(closed.front(), zh) + skipped;
            restore.icon = kRestoreIcon;
            restore.favorite = true; // the same each time: can be kept in Win顺's favorites
            items.push_back(restore);
        }
        const long long now = std::time(nullptr);
        for (std::size_t i = 1; i < closed.size(); ++i) {
            Item earlier("closed:" + std::to_string(closed[i].at), zh ? "打开更早关掉的标签页" : "Open tabs closed earlier");
            earlier.subtitle = tabNames(closed[i], zh) + " · " + ago(now - closed[i].at, zh);
            earlier.icon = kRestoreIcon;
            items.push_back(earlier);
        }
        return items;
    }

    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        winshun::Effects effects;
        const std::string id = a.item["id"].toString();
        if ((id == "restore" || id.starts_with("closed:")) && a.action == "default" && m_keeper) {
            // 0: what the logon before left; else the closed entry of that time.
            long long at = 0;
            if (id == "restore") {
                const std::vector<tabs::ClosedWindows> closed = m_keeper->closed();
                if (closed.empty() && m_keeper->left().tabs == 0) // chosen from the favorites, when nothing was left: said, the window kept to say it
                    return {winshun::effect::notify(chinese() ? "上次没有留下标签页" : "No tabs were left from last time"), winshun::effect::keep()};
                at = closed.empty() ? 0 : closed.front().at;
            } else {
                at = std::strtoll(id.c_str() + 7, nullptr, 10);
            }
            if (!m_keeper->restoring())
                m_keeper->restore(at);
        } else if (id == "status" && a.action == "default" && m_engine) {
            const bool zh = chinese();
            const bool pause = !m_engine->paused();
            m_engine->setPaused(pause);
            if (!m_pauseFile.empty()) {
                if (pause) {
                    if (const HANDLE f = ::CreateFileW(m_pauseFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                        f != INVALID_HANDLE_VALUE)
                        ::CloseHandle(f);
                } else
                    ::DeleteFileW(m_pauseFile.c_str());
            }
            if (pause)
                effects.push_back(winshun::effect::notify(zh ? "已暂停：新开的文件夹窗口照常是窗口，直到你恢复"
                                                             : "Paused: folder windows stay windows until you resume"));
            else
                effects.push_back(winshun::effect::notify(zh ? "已恢复：新开的文件夹窗口会并成标签页" : "Resumed: new folder windows become tabs"));
        }
        effects.push_back(winshun::effect::hide());
        return effects;
    }

private:
    std::unique_ptr<tabs::Engine> m_engine;
    std::unique_ptr<tabs::Keeper> m_keeper; // after the engine: gone before it
    std::unique_ptr<tabs::ReopenKey> m_reopenKey; // after the keeper: gone before it
    bool m_unsupported = false; // Explorer here has no tabs (before Windows 11 22H2)
    std::wstring m_pauseFile; // <dataDir>\paused: there while paused (survives a restart)
};

} // namespace

int main()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ExplorerTabs plugin;
    const int code = plugin.serve();
    return code;
}
