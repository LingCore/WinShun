// WinShunUninstall.exe: the winshun.uninstall plugin ("应用卸载") that comes
// with Win顺 (plugins/winshun.uninstall), a resident C++ plugin on the
// single-header SDK (src/plugins-sdk/winshun.h).
// `un <query>` lists installed desktop apps (Registry Uninstall, including
// MSI/Inno/NSIS/WinGet/Package Cache), removable Store/MSIX packages, and
// unregistered portable desktop apps; Enter uninstalls (or moves portable apps
// to the Recycle Bin), Ctrl+Enter opens the install folder.

#include "Catalog.h"

#include "IdleTrim.h"
#include "winshun.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace {

using winshun::utf8;
using winshun::wide;

std::string fill(std::string pattern, const std::string& first, const std::string& second = {})
{
    if (const std::size_t at = pattern.find("%2"); at != std::string::npos)
        pattern.replace(at, 2, second);
    if (const std::size_t at = pattern.find("%1"); at != std::string::npos)
        pattern.replace(at, 2, first);
    return pattern;
}

std::string formatSize(unsigned long sizeKb)
{
    if (sizeKb == 0)
        return {};
    if (sizeKb >= 1024 * 1024) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(sizeKb) / (1024.0 * 1024.0));
        return buf;
    }
    if (sizeKb >= 1024)
        return std::to_string((sizeKb + 512) / 1024) + " MB";
    return std::to_string(sizeKb) + " KB";
}

class UninstallPlugin : public winshun::Plugin {
public:
    ~UninstallPlugin() override { joinWorker(); }

protected:
    std::string name() const override { return "winshun.uninstall"; }

    void initialized() override { wsplugin::trimWhenIdle(); }

    void shuttingDown() override { joinWorker(); }

    winshun::Items query(const winshun::Query& q) override
    {
        const wsplugin::Working working;
        const std::string text = winshun::trim(q.text);
        const winshun::Json& s = settings();
        const bool showRuntimes = s["showRuntimes"].toBool(false);
        long long maxRows = s["maxRows"].toInt(40);
        if (maxRows <= 0)
            maxRows = 40;
        std::wstring activeId;
        {
            std::lock_guard lock(m_cacheMutex);
            activeId = m_activeId;
        }
        const auto entries = snapshot();
        const auto matches = uninstall::search(entries, wide(text), showRuntimes,
            static_cast<std::size_t>(std::min<long long>(maxRows, 200)));

        winshun::Items items;
        items.reserve(matches.size());
        for (const uninstall::Match& m : matches) {
            const uninstall::Entry& e = *m.entry;
            const std::string title = utf8(e.name);
            std::string subtitle = (!activeId.empty() && e.id == activeId)
                ? (e.kind == uninstall::Kind::Portable ? say("正在移到回收站…", "Moving to Recycle Bin…")
                                                       : say("正在卸载…", "Uninstalling…"))
                : kindLabel(e);
            if (!e.version.empty())
                subtitle += " · " + utf8(e.version);
            if (!e.publisher.empty())
                subtitle += " · " + utf8(e.publisher);
            if (const std::string sz = formatSize(e.sizeKb); !sz.empty())
                subtitle += " · " + sz;
            if (e.kind == uninstall::Kind::Portable && !e.folder.empty())
                subtitle += " · " + utf8(e.folder);

            std::string icon;
            if (e.kind == uninstall::Kind::Package && !e.target.empty())
                icon = "app:" + utf8(e.target);
            else if (!e.iconPath.empty())
                icon = "file:" + utf8(e.iconPath);
            else
                icon = "ph:trash";

            std::string matchText = title;
            for (const auto& a : e.aliases)
                matchText += " " + utf8(a);
            if (!e.publisher.empty())
                matchText += " " + utf8(e.publisher);

            winshun::Item item(utf8(e.id), title, subtitle);
            item.withIcon(icon)
                .withScore(std::clamp(m.score, 1, 100))
                .withCopy(title)
                .withData(winshun::Json::Object {{"entryId", utf8(e.id)}});
            item.match = std::move(matchText);
            items.push_back(std::move(item));
        }
        if (items.empty()) {
            const std::string none = text.empty()
                ? say("没有找到可卸载的应用", "No uninstallable apps found")
                : fill(say("没有找到与「%1」匹配的应用", "No installed app matching '%1'"), text);
            items.push_back(winshun::Item("none", none).withIcon("ph:trash").invalid());
        }
        return items;
    }

    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        const wsplugin::Working working;
        const std::string entryId = a.item["data"]["entryId"].toString();
        if (entryId.empty())
            return {winshun::effect::keep()};

        const auto found = findById(wide(entryId));
        if (!found) {
            invalidateCache();
            return {winshun::effect::notify(say("该应用的安装记录已变更，请重新搜索", "App installation changed; search again")),
                winshun::effect::keep()};
        }

        if (a.action == "openFolder") {
            const std::wstring folder = uninstall::openableFolder(*found);
            if (folder.empty())
                return {winshun::effect::notify(say("该应用没有可打开的安装位置", "No install folder available for this app")),
                    winshun::effect::keep()};
            return {winshun::effect::openPath(utf8(folder)), winshun::effect::hide()};
        }

        bool expected = false;
        if (!m_uninstalling.compare_exchange_strong(expected, true)) {
            return {winshun::effect::notify(say("正在卸载另一个应用，请稍候", "Another uninstall is already in progress")),
                winshun::effect::keep()};
        }

        joinWorker();
        const uninstall::Entry target = *found;
        {
            std::lock_guard lock(m_cacheMutex);
            m_activeId = target.id;
        }

        m_worker = std::thread([this, target] {
            const wsplugin::Working bgWork;
            try {
                (void)uninstall::run(target);
            } catch (...) {
            }
            {
                std::lock_guard lock(m_cacheMutex);
                m_activeId.clear();
                m_cacheValid = false;
            }
            m_uninstalling.store(false);
            refresh();
        });

        return {winshun::effect::hide()};
    }

private:
    std::string say(const char* zh, const char* en) const { return chinese() ? zh : en; }

    std::string kindLabel(const uninstall::Entry& e) const
    {
        switch (e.kind) {
        case uninstall::Kind::Desktop:
            if (e.runtime)
                return say("运行库 / 组件", "Runtime / Component");
            if (e.command.winget)
                return say("WinGet 应用", "WinGet app");
            return say("桌面应用", "Desktop app");
        case uninstall::Kind::Package:
            return say("商店 / MSIX 应用", "Store / MSIX app");
        case uninstall::Kind::Portable:
            return e.wholeFolder ? say("绿色应用 · 移到回收站（文件夹）", "Portable · Recycle folder")
                                 : say("绿色应用 · 移到回收站（文件）", "Portable · Recycle file");
        }
        return {};
    }

    std::vector<uninstall::Entry> snapshot()
    {
        const std::uint64_t fp = uninstall::catalogFingerprint();
        {
            std::lock_guard lock(m_cacheMutex);
            if (m_cacheValid && m_fingerprint == fp)
                return m_cache;
        }
        auto fresh = uninstall::scanAll();
        std::lock_guard lock(m_cacheMutex);
        m_cache = fresh;
        m_fingerprint = fp;
        m_cacheValid = true;
        return fresh;
    }

    std::optional<uninstall::Entry> findById(const std::wstring& id)
    {
        const auto entries = snapshot();
        for (const auto& e : entries) {
            if (e.id == id)
                return e;
        }
        return std::nullopt;
    }

    void invalidateCache()
    {
        std::lock_guard lock(m_cacheMutex);
        m_cacheValid = false;
    }

    void joinWorker()
    {
        if (m_worker.joinable())
            m_worker.join();
    }

    std::mutex m_cacheMutex;
    std::vector<uninstall::Entry> m_cache;
    std::wstring m_activeId;
    std::uint64_t m_fingerprint = 0;
    bool m_cacheValid = false;
    std::atomic_bool m_uninstalling {false};
    std::thread m_worker;
};

} // namespace

int main()
{
    UninstallPlugin plugin;
    return plugin.serve();
}
