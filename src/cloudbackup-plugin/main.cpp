// WinShunCloudBackup.exe: the winshun.cloudbackup plugin ("云备份", GitHub
// #276) in the plugin library. Win顺's settings backup kept on a WebDAV server
// or in a private GitHub repository, either or both: uploaded by itself when
// the settings changed (a while after start, then every half hour), listed
// in the launcher ("cloud"), where each one is restored, saved to this
// computer or removed (GitHub #502).
//
// Win顺 makes the backup and restores it (the tools backup_export and
// backup_restore, the winshun:backup permission: since 0.54.0 the restore
// waits on Win顺's settings page, where the user chooses what of it to take);
// this plugin only carries the file. It carries the settings sync files too
// (多台电脑同步, 1.3.0: the tools sync_export and sync_merge, a Win顺 with
// the capability settingsSync). Where they go and how is in Cloud.cpp,
// the requests in Http.cpp. All of the network runs on one worker thread; the
// protocol thread answers queries from what the worker last learned.

#include "winshun.h"

#include "Cloud.h"

#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

using winshun::Effects;
using winshun::Item;
using winshun::Items;
using winshun::Json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

constexpr auto kFirst = 2min; // after start: login settles, Win顺's own backup comes first
constexpr auto kEvery = 30min;
constexpr auto kAfterSettings = 8s; // an address or a password being typed makes one try
constexpr auto kListingFor = 60s; // how long a listing answers the launcher
constexpr auto kAskingFor = 45s; // how long "remove this one?" stays in place of the list
constexpr auto kSyncCheck = 20s; // Win顺 asked what changed here (it answers at once)
constexpr auto kSyncPoll = 3min; // the other computers' files looked for
constexpr std::size_t kMaxRows = 40;

// What is known of one place ("webdav", "github").
struct Place {
    std::string id; // Target::id() the rest belongs to
    std::string hash; // of the backup uploaded last (backup_export's)
    std::string name; // its file there
    std::string error; // why the last try failed
    std::vector<cb::Remote> backups; // newest first
    bool listed = false;
    Clock::time_point triedAt; // the last look there, whatever came of it
};

struct Wanted {
    std::string place;
    std::string name;
    std::string sha;
};

// How settings sync stands.
struct Syncing {
    bool on = false; // the switch in Win顺, as last asked
    std::string problem; // why the last look at the cloud failed
    Clock::time_point pollAt; // the next one
    std::map<std::string, std::string> uploaded; // a place's id -> the hash of this computer's file there
    std::map<std::string, std::string> taken; // a place's id and a file there -> its stamp when Win顺 took it
};

std::string readFile(const std::string& path)
{
    std::string bytes;
    FILE* f = nullptr;
    if (_wfopen_s(&f, winshun::wide(path).c_str(), L"rb") != 0 || !f)
        return bytes;
    char chunk[64 * 1024];
    for (std::size_t got; (got = std::fread(chunk, 1, sizeof chunk, f)) > 0;)
        bytes.append(chunk, got);
    std::fclose(f);
    return bytes;
}

bool writeFile(const std::string& path, const std::string& bytes)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, winshun::wide(path).c_str(), L"wb") != 0 || !f)
        return false;
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return std::fclose(f) == 0 && ok;
}

void removeFile(const std::string& path)
{
    ::DeleteFileW(winshun::wide(path).c_str());
}

std::string computerName()
{
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    return ::GetComputerNameW(name, &size) ? winshun::utf8(std::wstring(name, size)) : std::string();
}

std::string sizeText(long long bytes)
{
    char text[32];
    if (bytes >= 1024 * 1024)
        std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else
        std::snprintf(text, sizeof text, "%lld KB", std::max(1ll, bytes / 1024));
    return text;
}

// A time the tests shorten: milliseconds in `variable`, else `usual`.
Clock::duration testable(const wchar_t* variable, Clock::duration usual)
{
    wchar_t text[16] {};
    const DWORD length = ::GetEnvironmentVariableW(variable, text, 16);
    const int ms = length > 0 && length < 16 ? _wtoi(text) : 0;
    return ms > 0 ? Clock::duration(std::chrono::milliseconds(ms)) : usual;
}

// tests/tst_cloudbackup: a folder of the test's own, and no File Explorer window.
std::wstring testDownloads()
{
    wchar_t folder[MAX_PATH] {};
    const DWORD length = ::GetEnvironmentVariableW(L"WINSHUN_TEST_DOWNLOADS", folder, MAX_PATH);
    return length > 0 && length < MAX_PATH ? std::wstring(folder, length) : std::wstring();
}

std::wstring downloadsFolder()
{
    if (std::wstring test = testDownloads(); !test.empty())
        return test;
    PWSTR path = nullptr;
    std::wstring folder;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_CREATE, nullptr, &path)))
        folder = path;
    ::CoTaskMemFree(path);
    return folder;
}

// `name` in `folder`, or "name (2).zip" and on when that is taken.
std::filesystem::path freePath(const std::filesystem::path& folder, const std::string& name)
{
    const std::filesystem::path wanted = folder / winshun::wide(name);
    std::error_code error;
    std::filesystem::path path = wanted;
    for (int n = 2; std::filesystem::exists(path, error) && n < 1000; ++n)
        path = folder / (wanted.stem().wstring() + L" (" + std::to_wstring(n) + L")" + wanted.extension().wstring());
    return path;
}

// Selected in File Explorer (the shell does it: no program started here).
void showInFolder(const std::filesystem::path& file)
{
    if (!testDownloads().empty())
        return;
    if (PIDLIST_ABSOLUTE item = ::ILCreateFromPathW(file.c_str())) {
        ::SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        ::ILFree(item);
    }
}

class CloudBackup : public winshun::Plugin {
public:
    ~CloudBackup() override { stop(); }

protected:
    std::string name() const override { return "winshun.cloudbackup"; }

    void initialized() override
    {
        // Left by a run that Win顺 ended (a restore restarts it).
        removeFile(uploadFile());
        removeFile(restoreFile());
        {
            const std::lock_guard lock(m_mutex);
            m_config = cb::settingsFrom(settings());
            m_zh = chinese();
            loadState();
            m_nextAuto = Clock::now() + kFirst;
            m_canSync = capabilities()["settingsSync"].toBool();
            m_syncCheck = testable(L"WINSHUN_TEST_SYNC_CHECK_MS", kSyncCheck);
            m_syncPoll = testable(L"WINSHUN_TEST_SYNC_POLL_MS", kSyncPoll);
            m_nextSync = Clock::now() + m_syncCheck;
        }
        publishStatus();
        m_worker = std::thread([this] { work(); });
    }

    void settingsChanged(const Json& settings) override
    {
        {
            const std::lock_guard lock(m_mutex);
            m_config = cb::settingsFrom(settings);
            m_zh = chinese();
            for (auto& [key, place] : m_places) {
                place.listed = false; // perhaps another place now: asked again
                place.triedAt = {};
                place.error.clear(); // of the address or the password before
            }
            m_nextAuto = Clock::now() + kAfterSettings;
            m_resetSync = true; // another place, perhaps: nothing is there yet
            m_nextSync = Clock::now() + std::min<Clock::duration>(kAfterSettings, m_syncCheck);
            m_cv.notify_all();
        }
        publishStatus();
    }

    void shuttingDown() override { stop(); }

    Items query(const winshun::Query& q) override
    {
        const std::lock_guard lock(m_mutex);
        return rows(q.text);
    }

    Json queryResult(const winshun::Query& q) override
    {
        const std::lock_guard lock(m_mutex);
        // Other words in the box: the question asked under the old ones is gone.
        if (q.text != m_queryText)
            m_asking.reset();
        m_queryText = q.text;
        // A listing that is old (or none yet): read again, the rows follow.
        bool stale = false;
        for (const char* key : {"webdav", "github"}) {
            if (!configured(key))
                continue;
            const Place& place = m_places[key];
            stale = stale || Clock::now() - place.triedAt > kListingFor;
        }
        if (stale && !m_working) {
            m_wantList = true;
            m_cv.notify_all();
        }
        const bool busy = m_working || m_wantList || m_wantTest || m_wantNow;
        return Json::Object {{"items", winshun::itemsJson(rows(q.text))}, {"rerun", busy ? 1 : 30}};
    }

    Effects action(const winshun::ActionRequest& a) override
    {
        const std::lock_guard lock(m_mutex);
        const bool zh = m_zh;
        // The card's buttons (publishStatus): 立即备份; 测试连接 (GitHub
        // #495), which tests connectivity and write access without uploading a
        // backup; 查看备份 (GitHub #502), which shows the list in the launcher
        // (Win顺 0.54.0).
        if (a.trigger == "status") {
            if (a.action == "backup") {
                m_wantNow = true;
                m_cv.notify_all();
                return {winshun::effect::notify(zh ? "正在备份到云端…" : "Backing up to the cloud…")};
            }
            if (a.action == "test") {
                m_wantTest = true;
                m_cv.notify_all();
                return {};
            }
            if (a.action == "list") {
                m_wantList = true;
                m_cv.notify_all();
                return {winshun::effect::setQuery("cloud ")};
            }
            return {};
        }
        // Which of a row's actions (a backup's row has three), else what its data says.
        const Json& data = a.item["data"];
        const std::string what = a.action.empty() || a.action == "default" ? data["do"].toString() : a.action;
        const Wanted wanted {data["place"].toString(), data["name"].toString(), data["sha"].toString()};
        if (what == "backup") {
            m_wantNow = true;
            m_cv.notify_all();
            return {winshun::effect::notify(zh ? "正在备份到云端…" : "Backing up to the cloud…"), winshun::effect::keep()};
        }
        if (what == "ask") {
            // Kept while the launcher asks again (a rerun, the worker's
            // refresh): the two rows must not turn back into the list under
            // the keyboard.
            m_asking = wanted;
            m_askedAt = Clock::now();
            return {winshun::effect::replace(rows(m_queryText)), winshun::effect::keep()};
        }
        if (what == "back") {
            m_asking.reset();
            return {winshun::effect::replace(rows(m_queryText)), winshun::effect::keep()};
        }
        if (what == "remove") {
            m_asking.reset();
            m_remove = wanted;
            m_cv.notify_all();
            return {winshun::effect::notify(zh ? "正在删除这份备份…" : "Removing the backup…"),
                winshun::effect::replace(rows(m_queryText)), winshun::effect::keep()};
        }
        if (what == "save") {
            m_save = wanted;
            m_cv.notify_all();
            return {winshun::effect::notify(zh ? "正在下载到「下载」文件夹…" : "Downloading into Downloads…"), winshun::effect::keep()};
        }
        if (what == "restore") {
            // Win顺 asks what of it to take (its settings page): the question is its.
            m_restore = wanted;
            m_cv.notify_all();
            return {winshun::effect::notify(zh ? "正在下载备份，下载完在设置里选要恢复的内容"
                                               : "Downloading the backup; then choose in the settings what of it to restore"),
                winshun::effect::hide()};
        }
        return {winshun::effect::keep()};
    }

private:
    std::string uploadFile() const { return dataDir() + "\\upload.zip"; }
    std::string restoreFile() const { return dataDir() + "\\restore.zip"; }
    std::string stateFile() const { return dataDir() + "\\state.json"; }

    void stop()
    {
        m_stop = true;
        {
            const std::lock_guard lock(m_mutex);
            m_cv.notify_all();
        }
        if (m_worker.joinable())
            m_worker.join();
    }

    // ---- the rows (m_mutex held) ----------------------------------------------------

    bool configured(const std::string& key) const { return key == "webdav" ? m_config.webdav() : m_config.github(); }

    // "Remove this one?": the backup asked about and the way back. The way
    // back is where the keyboard lands (the row it was on is gone), so a
    // second Enter by habit removes nothing.
    Items askingRows() const
    {
        const bool zh = m_zh;
        const auto parsed = cb::parseName(m_asking->name);
        const std::string when = parsed ? parsed->when : m_asking->name;
        const std::string label = m_asking->place == "webdav" ? "WebDAV" : "GitHub";
        Items confirm;
        confirm.push_back(Item("confirm", zh ? "删除 " + when + " 的备份？" : "Remove the backup of " + when + "?",
            zh ? "Enter 确认：从 " + label + " 删掉这份备份，删了找不回来"
               : "Enter confirms: the backup is removed from " + label + " for good")
            .withIcon("ph:trash")
            .withData(Json::Object {{"do", "remove"}, {"place", m_asking->place}, {"name", m_asking->name}, {"sha", m_asking->sha}})
            .withActions({{"remove", zh ? "确认删除" : "Remove", "Enter"}}));
        confirm.push_back(Item("back", zh ? "不删除" : "Do not remove", zh ? "Enter 回到列表" : "Enter goes back to the list")
            .withIcon("ph:arrow-u-up-left").withData(Json::Object {{"do", "back"}})
            .withActions({{"back", zh ? "返回" : "Back", "Enter"}}));
        return confirm;
    }

    Items rows(const std::string& text)
    {
        if (m_asking && Clock::now() - m_askedAt > kAskingFor)
            m_asking.reset();
        if (m_asking)
            return askingRows();
        const bool zh = m_zh;
        Items items;
        if (!m_config.webdav() && !m_config.github()) {
            // "winshun:settings" is Win顺's own: its settings at this plugin's card.
            items.push_back(Item("setup", zh ? "还没有设置云备份" : "Cloud backup is not set up",
                zh ? "Enter 打开设置 → 插件 → 云备份：填 WebDAV 的地址和账号，或 GitHub 私有仓库和令牌；没填之前不联网"
                   : "Enter opens Settings → Plugins → Cloud Backup: a WebDAV address and account, or a private GitHub repository and a token; nothing is sent until then")
                .withIcon("ph:cloud-slash").withUrl("winshun:settings")
                .withActions({{"settings", zh ? "打开设置" : "Open settings", "Enter"}}));
            return items;
        }
        struct Row {
            std::string place;
            std::string label;
            cb::Remote backup;
            std::optional<cb::Name> parsed;
        };
        std::vector<Row> backups;
        bool reading = false;
        for (const char* key : {"webdav", "github"}) {
            if (!configured(key))
                continue;
            const Place& place = m_places[key];
            const std::string label = std::string(key) == "webdav" ? "WebDAV" : "GitHub";
            const Json data = Json::Object {{"do", "backup"}};
            const std::string again = zh ? "Enter 立即备份" : "Enter backs up now";
            // How many there are (GitHub #502), once they were read.
            const std::string count = !place.listed ? std::string()
                : zh ? " · 云端 " + std::to_string(place.backups.size()) + " 份"
                     : " · " + std::to_string(place.backups.size()) + (place.backups.size() == 1 ? " backup" : " backups") + " there";
            if (m_working && m_busyPlace == key) {
                items.push_back(Item(std::string("status:") + key, label + " · " + m_busyText).withIcon("ph:cloud-arrow-up").invalid());
            } else if (!place.error.empty()) {
                items.push_back(Item(std::string("status:") + key, label + (zh ? " · 没备份成功" : " · the backup failed"),
                    place.error + (zh ? " · Enter 再试一次" : " · Enter tries again")).withIcon("ph:cloud-warning").withData(data)
                    .withActions({{"backup", zh ? "再试一次" : "Try again", "Enter"}}));
            } else if (const auto last = cb::parseName(place.name)) {
                items.push_back(Item(std::string("status:") + key,
                    label + (zh ? " · 已备份（" + last->when + "）" : " · backed up (" + last->when + ")") + count,
                    again + (m_config.automatic ? (zh ? " · 设置变了会自动备份" : " · changed settings are backed up by themselves")
                                                : (zh ? " · 自动备份关着" : " · automatic backup is off")))
                    .withIcon("ph:cloud-check").withData(data).withActions({{"backup", zh ? "立即备份" : "Back up now", "Enter"}}));
            } else {
                items.push_back(Item(std::string("status:") + key,
                    label + (place.listed && !place.backups.empty() ? count : zh ? " · 还没有备份过" : " · no backup yet"), again)
                    .withIcon("ph:cloud").withData(data).withActions({{"backup", zh ? "立即备份" : "Back up now", "Enter"}}));
            }
            reading = reading || (!place.listed && place.error.empty());
            // Each provider is newest first. Anything past its first
            // kMaxRows cannot make the combined list, even on ties.
            const auto take = std::min(kMaxRows, place.backups.size());
            for (std::size_t i = 0; i < take; ++i)
                backups.push_back({key, label, place.backups[i], std::nullopt});
        }
        std::stable_sort(backups.begin(), backups.end(), [](const Row& a, const Row& b) { return a.backup.name > b.backup.name; });
        if (backups.size() > kMaxRows)
            backups.resize(kMaxRows);
        std::map<std::string, int> sameMinute;
        for (Row& row : backups) {
            row.parsed = cb::parseName(row.backup.name);
            if (row.parsed)
                ++sameMinute[row.place + row.parsed->when];
        }
        for (const Row& row : backups) {
            const auto& parsed = row.parsed;
            if (!parsed)
                continue;
            std::string title = parsed->when;
            if (sameMinute[row.place + parsed->when] > 1)
                title += ":" + parsed->second;
            if (!parsed->computer.empty())
                title += " · " + parsed->computer;
            std::string subtitle = row.label;
            if (row.backup.size >= 0)
                subtitle += " · " + sizeText(row.backup.size);
            subtitle += zh ? " · Enter 恢复 · Ctrl+Enter 存到本机 · Shift+Enter 删除"
                           : " · Enter restores · Ctrl+Enter saves to this PC · Shift+Enter removes";
            if (!text.empty() && title.find(text) == std::string::npos && subtitle.find(text) == std::string::npos)
                continue;
            // The order makes the keys (Enter, Ctrl+Enter, Shift+Enter: the
            // action's id says which); the data is the backup.
            items.push_back(Item("backup:" + row.place + ":" + row.backup.name, title, subtitle)
                .withIcon("ph:clock-counter-clockwise")
                .withData(Json::Object {{"do", "restore"}, {"place", row.place}, {"name", row.backup.name}, {"sha", row.backup.sha}})
                .withActions({{"restore", zh ? "恢复" : "Restore", "Enter"}, {"save", zh ? "存到本机" : "Save to this PC", "Ctrl+Enter"},
                    {"ask", zh ? "删除" : "Remove", "Shift+Enter"}}));
        }
        if (reading && backups.empty())
            items.push_back(Item("reading", zh ? "正在读取云端的备份…" : "Reading the backups in the cloud…").withIcon("ph:cloud").invalid());
        return items;
    }

    // ---- the worker -------------------------------------------------------------------

    void work()
    {
        // The shell selects a saved backup in File Explorer from here.
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        std::unique_lock lock(m_mutex);
        for (;;) {
            const auto syncDue = [this] { return syncs() && Clock::now() >= m_nextSync; };
            while (!(m_stop || m_restore || m_save || m_remove || m_wantNow || m_wantTest || m_wantList || Clock::now() >= m_nextAuto || syncDue()))
                m_cv.wait_until(lock, syncs() ? std::min(m_nextAuto, m_nextSync) : m_nextAuto);
            if (m_stop)
                break;
            const cb::Settings config = m_config;
            const bool zh = m_zh;
            bool quietSync = false;
            try {
                if (m_restore) {
                    const Wanted wanted = *m_restore;
                    m_restore.reset();
                    m_working = true;
                    lock.unlock();
                    restore(config, zh, wanted);
                } else if (m_save) {
                    const Wanted wanted = *m_save;
                    m_save.reset();
                    m_working = true;
                    lock.unlock();
                    save(config, zh, wanted);
                } else if (m_remove) {
                    const Wanted wanted = *m_remove;
                    m_remove.reset();
                    m_working = true;
                    lock.unlock();
                    remove(config, zh, wanted);
                } else if (m_wantNow || Clock::now() >= m_nextAuto) {
                    const bool manual = m_wantNow;
                    m_wantNow = false;
                    m_nextAuto = Clock::now() + (config.automatic ? Clock::duration(kEvery) : Clock::duration(24h));
                    if (!manual && !config.automatic)
                        continue;
                    m_wantList = false; // a backup lists as well
                    m_wantTest = false;
                    m_working = true;
                    lock.unlock();
                    backUp(config, zh, manual);
                } else if (m_wantTest) {
                    m_wantTest = false;
                    m_wantList = false;
                    m_working = true;
                    lock.unlock();
                    for (const auto& target : targets(config, zh)) {
                        std::vector<cb::Remote> backups;
                        busy(target->key(), zh ? "正在测试连接与写入…" : "Testing connection and write access…");
                        listed(*target, target->verify(backups), backups);
                    }
                } else if (syncDue()) {
                    // Quietly: the launcher's rows are about backups.
                    quietSync = true;
                    m_nextSync = Clock::now() + m_syncCheck;
                    const bool reset = std::exchange(m_resetSync, false);
                    lock.unlock();
                    if (reset)
                        m_sync = {};
                    syncSettings(config, zh);
                } else {
                    m_wantList = false;
                    m_working = true;
                    lock.unlock();
                    for (const auto& target : targets(config, zh)) {
                        std::vector<cb::Remote> backups;
                        busy(target->key(), zh ? "正在读取…" : "Reading…");
                        listed(*target, target->list(backups), backups);
                    }
                }
            } catch (const std::exception& e) {
                std::fprintf(stderr, "[cloudbackup] worker threw: %s\n", e.what());
                std::fflush(stderr);
            } catch (...) {
                std::fprintf(stderr, "[cloudbackup] worker threw an unknown exception\n");
                std::fflush(stderr);
            }
            if (!lock.owns_lock())
                lock.lock();
            if (quietSync)
                continue;
            m_working = false;
            m_busyPlace.clear();
            m_busyProgress = -1.0;
            lock.unlock();
            refresh(); // the rows changed: the launcher asks again
            publishStatus();
            lock.lock();
        }
        lock.unlock();
        if (SUCCEEDED(com))
            ::CoUninitialize();
    }

    std::vector<std::unique_ptr<cb::Target>> targets(const cb::Settings& config, bool zh) const
    {
        std::vector<std::unique_ptr<cb::Target>> all;
        if (auto webdav = cb::webdavTarget(config, zh, &m_stop))
            all.push_back(std::move(webdav));
        if (auto github = cb::githubTarget(config, zh, &m_stop))
            all.push_back(std::move(github));
        return all;
    }

    void busy(const std::string& place, const std::string& text, double progress = -1.0, bool refreshRows = true)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_busyPlace = place;
            m_busyText = text;
            m_busyProgress = progress;
        }
        if (refreshRows)
            refresh();
        publishStatus();
    }

    cb::ProgressFn transferProgress(const std::string& place, const std::string& verb, bool zh)
    {
        auto lastEmit = std::make_shared<Clock::time_point>();
        return [this, place, verb, zh, lastEmit](std::uint64_t done, std::uint64_t total) {
            const auto now = Clock::now();
            const bool finished = total > 0 && done >= total;
            if (!finished && *lastEmit != Clock::time_point {} && now - *lastEmit < 400ms)
                return;
            *lastEmit = now;
            if (total == 0) {
                busy(place, verb + "…", -1.0, false);
                return;
            }
            const double ratio = std::clamp(static_cast<double>(done) / static_cast<double>(total), 0.0, 1.0);
            const int percent = static_cast<int>(ratio * 100.0 + 0.5);
            std::string label = verb + " " + std::to_string(percent) + "%";
            if (total >= 1024u * 1024u) {
                char detail[64];
                std::snprintf(detail, sizeof detail, zh ? "（%.1f / %.1f MB）" : " (%.1f / %.1f MB)",
                    static_cast<double>(done) / (1024.0 * 1024.0), static_cast<double>(total) / (1024.0 * 1024.0));
                label += detail;
            }
            label += "…";
            busy(place, label, ratio, false);
        };
    }

    // The line on the plugin's card in the settings (winshun/status): each
    // place set up, whether it was reached the last time it was tried, and
    // how many backups it has, the newest when (GitHub #502). Its buttons:
    // 立即备份, and 测试连接 (GitHub #495: an address or a password typed
    // in, and nothing said whether it works until a backup was due) until
    // every place was reached, then 查看备份: the list in the launcher (a
    // button's setQuery, Win顺 0.54.0's statusLinks). Said when it changed.
    void publishStatus()
    {
        std::string text;
        std::string tone = "idle";
        double progress = -1.0;
        std::vector<std::pair<std::string, std::string>> buttons;
        const bool showsList = capabilities()["statusLinks"].toBool();
        const std::lock_guard said(m_statusMutex);
        {
            const std::lock_guard lock(m_mutex);
            const bool zh = m_zh;
            const auto label = [](const std::string& key) { return key == "webdav" ? std::string("WebDAV") : std::string("GitHub"); };
            if (m_working && !m_busyPlace.empty()) {
                text = label(m_busyPlace) + " · " + m_busyText;
                tone = "busy";
                progress = m_busyProgress;
            } else {
                bool failed = false;
                bool reached = true;
                for (const char* key : {"webdav", "github"}) {
                    if (!configured(key))
                        continue;
                    const Place& place = m_places[key];
                    if (!text.empty())
                        text += zh ? "；" : "; ";
                    if (!place.error.empty()) {
                        text += label(key) + (zh ? "：" : ": ") + place.error;
                        failed = true;
                    } else if (place.listed) {
                        text += label(key) + (zh ? " 连接正常" : " reached");
                        const auto newest = place.backups.empty() ? std::nullopt : cb::parseName(place.backups.front().name);
                        const std::string count = std::to_string(place.backups.size());
                        if (place.backups.empty())
                            text += zh ? " · 还没有备份" : " · no backup yet";
                        else if (newest)
                            text += zh ? " · " + count + " 份备份，最新 " + newest->when
                                       : " · " + count + (place.backups.size() == 1 ? " backup" : " backups") + ", the newest " + newest->when;
                    } else {
                        text += label(key) + (zh ? " 还没有连接过" : " not tried yet");
                        reached = false;
                    }
                }
                if (!text.empty()) {
                    tone = failed ? "error" : reached ? "ok" : "idle";
                    buttons.push_back({"backup", zh ? "立即备份" : "Back up now"});
                    if (reached && !failed && showsList)
                        buttons.push_back({"list", zh ? "查看备份" : "Show backups"});
                    else
                        buttons.push_back({"test", zh ? "测试连接" : "Test connection"});
                }
            }
        }
        const int pct = progress >= 0 ? static_cast<int>(progress * 100.0 + 0.5) : -1;
        const std::string now = tone + '\n' + std::to_string(pct) + '\n' + text;
        if (now == m_statusSaid)
            return;
        m_statusSaid = now;
        status(text, progress, tone, buttons); // no place set up: an empty text takes the line away
    }

    // A listing's outcome into the place; the place as it is then.
    Place listed(const cb::Target& target, const cb::Outcome& outcome, const std::vector<cb::Remote>& backups)
    {
        const std::lock_guard lock(m_mutex);
        Place& place = m_places[target.key()];
        if (place.id != target.id()) {
            place = {};
            place.id = target.id();
        }
        if (m_stop)
            return place;
        place.error = outcome.error;
        place.triedAt = Clock::now();
        if (outcome.ok()) {
            place.backups = backups;
            place.listed = true;
        }
        return place;
    }

    void failed(const cb::Target& target, const std::string& error)
    {
        const std::lock_guard lock(m_mutex);
        m_places[target.key()].error = error;
    }

    // ---- 多台电脑同步 --------------------------------------------------------------

    bool syncs() const { return m_canSync && (m_config.webdav() || m_config.github()); } // m_mutex held

    // Win顺 makes this computer's file and takes the others'; this carries
    // them. Win顺 is asked often (it says whether the switch is on, and
    // writes the file when something changed here); the cloud when something
    // did, and every few minutes for the others' changes.
    void syncSettings(const cb::Settings& config, bool zh)
    {
        const auto all = targets(config, zh);
        if (all.empty())
            return;
        std::string everywhere; // the hash of what every place has, if one
        for (const auto& target : all) {
            const std::string hash = m_sync.uploaded[target->id()];
            if (hash.empty() || (!everywhere.empty() && hash != everywhere)) {
                everywhere.clear();
                break;
            }
            everywhere = hash;
        }
        const std::string up = dataDir() + "\\sync-up.json";
        const auto exported = [&](const std::string& unless) {
            return tool("sync_export", Json::Object {{"file", up}, {"unless", unless}, {"problem", m_sync.problem}}, &m_stop);
        };
        Json mine = exported(everywhere);
        if (m_stop)
            return;
        if (mine.has("error") || !mine["enabled"].toBool()) {
            removeFile(up);
            m_sync = {};
            return;
        }
        const bool turnedOn = !std::exchange(m_sync.on, true);
        const bool changed = mine["written"].toBool() && m_sync.problem.empty(); // after a failure: at the next poll
        if (!turnedOn && !changed && Clock::now() < m_sync.pollAt) {
            removeFile(up);
            return;
        }
        m_sync.pollAt = Clock::now() + m_syncPoll;

        const std::string own = mine["name"].toString();
        std::string problem;
        const auto wrong = [&](const cb::Target& target, const std::string& why) {
            problem = target.label() + (zh ? "：" : ": ") + why;
        };
        Json::Array files; // the others', downloaded
        std::vector<std::pair<std::string, std::string>> fetched; // their keys in m_sync.taken, and stamps
        std::vector<std::pair<cb::Target*, std::optional<cb::Remote>>> reached; // each place, and this computer's file there
        for (const auto& target : all) {
            std::vector<cb::Remote> backups;
            std::vector<cb::Remote> theirs;
            const cb::Outcome listed = target->list(backups, &theirs);
            if (m_stop)
                return;
            if (!listed.ok()) {
                wrong(*target, listed.error);
                continue;
            }
            std::optional<cb::Remote> there;
            for (const cb::Remote& file : theirs) {
                if (file.name == own) {
                    there = file;
                    continue;
                }
                const std::string key = target->id() + "/" + file.name;
                if (!file.stamp.empty() && m_sync.taken[key] == file.stamp)
                    continue;
                std::string bytes;
                const cb::Outcome got = target->download(file, bytes);
                if (m_stop)
                    return;
                const std::string path = dataDir() + "\\sync-in-" + std::to_string(files.size()) + ".json";
                if (!got.ok())
                    wrong(*target, got.error);
                else if (writeFile(path, bytes)) {
                    files.emplace_back(path);
                    fetched.emplace_back(key, file.stamp);
                }
            }
            reached.emplace_back(target.get(), there);
        }
        if (!files.empty()) {
            const Json merged = tool("sync_merge", Json::Object {{"files", files}}, &m_stop);
            for (const Json& path : files)
                removeFile(path.toString());
            if (m_stop)
                return;
            if (merged.has("error"))
                problem = merged["error"]["message"].toString();
            else {
                for (const auto& [key, stamp] : fetched)
                    m_sync.taken[key] = stamp;
            }
        }
        // This computer's file, with what it took from the others in it.
        mine = exported({});
        if (m_stop)
            return;
        const std::string bytes = mine["written"].toBool() ? readFile(up) : std::string();
        removeFile(up);
        const std::string hash = mine["hash"].toString();
        for (const auto& [target, there] : reached) {
            if (bytes.empty() || (there && m_sync.uploaded[target->id()] == hash))
                continue;
            const cb::Outcome sent = target->upload(own, bytes, there ? there->sha : std::string());
            if (m_stop)
                return;
            if (sent.ok())
                m_sync.uploaded[target->id()] = hash;
            else
                wrong(*target, sent.error);
        }
        m_sync.problem = problem; // told to Win顺 at the next look
    }

    // ---- backups ----------------------------------------------------------------------

    // Only the newest kept, of this computer's: another's in the same place
    // are its own to count.
    void prune(cb::Target& target, std::vector<cb::Remote>& backups, const std::string& newest, int keep)
    {
        const auto computer = [](const std::string& name) {
            const auto parsed = cb::parseName(name);
            return parsed ? parsed->computer : std::string();
        };
        const std::string own = computer(newest);
        int count = 0;
        std::vector<cb::Remote> left;
        for (const cb::Remote& backup : backups) {
            if (computer(backup.name) == own && ++count > keep && backup.name != newest) {
                if (!m_stop)
                    target.remove(backup);
                continue;
            }
            left.push_back(backup);
        }
        backups = std::move(left);
    }

    void backUp(const cb::Settings& config, bool zh, bool manual)
    {
        const auto all = targets(config, zh);
        if (all.empty())
            return;
        struct Live {
            cb::Target* target;
            bool need; // nothing of ours there (or what was uploaded is gone)
            std::vector<cb::Remote> backups;
        };
        std::vector<Live> live;
        std::vector<std::string> errors;
        std::string common;
        bool same = true;
        for (const auto& target : all) {
            busy(target->key(), zh ? "正在连接…" : "Connecting…");
            std::vector<cb::Remote> backups;
            const cb::Outcome outcome = target->list(backups);
            if (m_stop)
                return;
            const Place place = listed(*target, outcome, backups);
            if (!outcome.ok()) {
                errors.push_back(target->label() + (zh ? "：" : ": ") + outcome.error);
                continue;
            }
            const bool there = std::any_of(backups.begin(), backups.end(), [&](const cb::Remote& b) { return b.name == place.name; });
            const bool need = place.hash.empty() || !there;
            if (need || (!live.empty() && common != place.hash))
                same = false;
            common = place.hash;
            live.push_back({target.get(), need, backups});
        }
        int uploaded = 0;
        if (!live.empty()) {
            busy(live.front().target->key(), zh ? "正在打包备份…" : "Packing backup…");
            // Win顺 packs what there is now; not written when it is what every
            // place has already.
            const std::string zipPath = uploadFile();
            const Json packed = tool("backup_export",
                Json::Object {{"file", zipPath}, {"unless", same ? common : std::string()}}, &m_stop);
            if (m_stop) {
                removeFile(zipPath);
                return;
            }
            if (packed.has("error")) {
                removeFile(zipPath);
                const std::string why = (zh ? "Win顺 没能做出备份：" : "Win顺 could not make the backup: ") + packed["error"]["message"].toString();
                for (const Live& l : live)
                    failed(*l.target, why);
                errors.push_back(why);
                live.clear();
            }
            const std::string hash = packed["hash"].toString();
            const bool written = packed["written"].toBool();
            std::error_code sizeErr;
            const std::uint64_t fileBytes = written ? std::filesystem::file_size(winshun::wide(zipPath), sizeErr) : 0;
            const bool hasFile = written && !sizeErr && fileBytes > 0;
            SYSTEMTIME now {};
            ::GetLocalTime(&now);
            std::string name = cb::backupName(now, computerName());
            // Two in the same second: the next free one, as Win顺's own folder does.
            const auto taken = [&live](const std::string& wanted) {
                for (const Live& l : live) {
                    if (std::any_of(l.backups.begin(), l.backups.end(), [&](const cb::Remote& b) { return b.name == wanted; }))
                        return true;
                }
                return false;
            };
            while (taken(name)) {
                FILETIME ticks {};
                ::SystemTimeToFileTime(&now, &ticks);
                ULARGE_INTEGER t {{ticks.dwLowDateTime, ticks.dwHighDateTime}};
                t.QuadPart += 10'000'000;
                ticks = {t.LowPart, t.HighPart};
                ::FileTimeToSystemTime(&ticks, &now);
                name = cb::backupName(now, computerName());
            }
            for (Live& l : live) {
                {
                    const std::lock_guard lock(m_mutex);
                    if (!l.need && m_places[l.target->key()].hash == hash)
                        continue; // nothing changed since the one there
                }
                if (!hasFile) {
                    const std::string why = zh ? "备份文件读不出来" : "The backup file could not be read";
                    failed(*l.target, why);
                    errors.push_back(l.target->label() + (zh ? "：" : ": ") + why);
                    continue;
                }
                busy(l.target->key(), zh ? "正在上传…" : "Uploading…", 0.0);
                const cb::Outcome outcome = l.target->uploadFile(name, zipPath, {},
                    transferProgress(l.target->key(), zh ? "正在上传" : "Uploading", zh));
                if (m_stop) {
                    removeFile(zipPath);
                    return;
                }
                if (!outcome.ok()) {
                    failed(*l.target, outcome.error);
                    errors.push_back(l.target->label() + (zh ? "：" : ": ") + outcome.error);
                    continue;
                }
                ++uploaded;
                // Only the newest kept, as in a backup folder on this computer.
                std::vector<cb::Remote> backups;
                if (l.target->list(backups).ok()) {
                    prune(*l.target, backups, name, config.keep);
                } else {
                    backups = l.backups;
                    // Another machine's clock can be ahead of ours.
                    const auto at = std::lower_bound(backups.begin(), backups.end(), name,
                        [](const cb::Remote& remote, const std::string& value) { return remote.name > value; });
                    backups.insert(at, cb::Remote {name, static_cast<long long>(fileBytes), {}});
                }
                const std::lock_guard lock(m_mutex);
                Place& place = m_places[l.target->key()];
                place.hash = hash;
                place.name = name;
                place.error.clear();
                place.backups = std::move(backups);
                place.listed = true;
                place.triedAt = Clock::now();
            }
            removeFile(zipPath);
            const std::lock_guard lock(m_mutex);
            saveState();
        }
        report(zh, manual, uploaded, errors);
    }

    // What a backup came to: asked for, always a line in the launcher; by
    // itself, only a failure, and the same one once (not every half hour).
    void report(bool zh, bool manual, int uploaded, const std::vector<std::string>& errors)
    {
        if (errors.empty()) {
            m_toasted.clear();
            if (manual)
                notifyUser(uploaded > 0 ? (zh ? "已备份到云端" : "Backed up to the cloud") : (zh ? "云端已经是最新的备份" : "The cloud has the newest backup already"));
            return;
        }
        if (manual) {
            notifyUser(errors.front());
            return;
        }
        if (errors.front() == m_toasted)
            return;
        m_toasted = errors.front();
        toast(zh ? "云备份没成功" : "The cloud backup failed", errors.front(), {winshun::effect::setQuery("cloud ")});
    }

    void restore(const cb::Settings& config, bool zh, const Wanted& wanted)
    {
        const auto tell = [&](const std::string& why) {
            notifyUser(why);
            toast(zh ? "备份没能恢复" : "The backup was not restored", why, {winshun::effect::setQuery("cloud ")});
        };
        for (const auto& target : targets(config, zh)) {
            if (target->key() != wanted.place)
                continue;
            busy(target->key(), zh ? "正在下载备份…" : "Downloading the backup…", 0.0);
            std::string bytes;
            const cb::Outcome outcome = target->download({wanted.name, -1, wanted.sha}, bytes,
                transferProgress(target->key(), zh ? "正在下载备份" : "Downloading", zh));
            if (m_stop)
                return;
            if (!outcome.ok())
                return tell(outcome.error);
            if (!writeFile(restoreFile(), bytes))
                return tell(zh ? "备份存不到这台电脑上" : "The backup could not be saved on this computer");
            // Win顺 checks it and shows it on its settings page, where the
            // user chooses what of it to take (0.54.0; before, it restarted
            // with all of it). It has its own copy by the time it answers.
            const Json answer = tool("backup_restore", Json::Object {{"file", restoreFile()}}, &m_stop);
            removeFile(restoreFile());
            if (answer.has("error") && !m_stop)
                tell(answer["error"]["message"].toString());
            return;
        }
        tell(zh ? "这个备份所在的地方已经不在设置里了" : "The place of this backup is no longer in the settings");
    }

    // A backup copied into Downloads, as it is in the cloud (GitHub #502): to
    // keep one the cloud's limit would remove, or to restore it from the
    // settings page later.
    void save(const cb::Settings& config, bool zh, const Wanted& wanted)
    {
        const auto tell = [&](const std::string& why) {
            notifyUser(why);
            toast(zh ? "备份没能存到本机" : "The backup was not saved", why, {winshun::effect::setQuery("cloud ")});
        };
        // The file is named after it: only a name of a backup's (the item's
        // data comes back through Win顺), never a path.
        if (!cb::parseName(wanted.name))
            return tell(zh ? "这不是云端的备份" : "This is not a backup in the cloud");
        for (const auto& target : targets(config, zh)) {
            if (target->key() != wanted.place)
                continue;
            busy(target->key(), zh ? "正在下载备份…" : "Downloading the backup…", 0.0);
            std::string bytes;
            const cb::Outcome outcome = target->download({wanted.name, -1, wanted.sha}, bytes,
                transferProgress(target->key(), zh ? "正在下载备份" : "Downloading", zh));
            if (m_stop)
                return;
            if (!outcome.ok())
                return tell(outcome.error);
            const std::wstring downloads = downloadsFolder();
            const std::filesystem::path file = freePath(downloads, wanted.name);
            if (downloads.empty() || !writeFile(winshun::utf8(file.wstring()), bytes))
                return tell(zh ? "写不进「下载」文件夹" : "Downloads could not be written to");
            showInFolder(file);
            notifyUser((zh ? "已存到「下载」：" : "Saved to Downloads: ") + winshun::utf8(file.filename().wstring()));
            return;
        }
        tell(zh ? "这个备份所在的地方已经不在设置里了" : "The place of this backup is no longer in the settings");
    }

    // One backup removed from the cloud, asked and confirmed in the launcher
    // (GitHub #502); the list read again after.
    void remove(const cb::Settings& config, bool zh, const Wanted& wanted)
    {
        for (const auto& target : targets(config, zh)) {
            if (target->key() != wanted.place)
                continue;
            busy(target->key(), zh ? "正在删除…" : "Removing…");
            const cb::Outcome outcome = target->remove({wanted.name, -1, wanted.sha});
            if (m_stop)
                return;
            std::vector<cb::Remote> backups;
            listed(*target, target->list(backups), backups);
            if (!outcome.ok())
                return notifyUser((zh ? "没删掉：" : "Not removed: ") + outcome.error);
            notifyUser(zh ? "已从 " + target->label() + " 删除这份备份" : "Removed from " + target->label());
            return;
        }
        notifyUser(zh ? "这个备份所在的地方已经不在设置里了" : "The place of this backup is no longer in the settings");
    }

    // ---- what was uploaded, kept between runs (m_mutex held) ---------------------------

    void loadState()
    {
        const auto state = Json::parse(readFile(stateFile()));
        if (!state || !state->isObject())
            return;
        for (const char* key : {"webdav", "github"}) {
            const Json& saved = (*state)[key];
            if (!saved.isObject())
                continue;
            Place& place = m_places[key];
            place.id = saved["id"].toString();
            place.hash = saved["hash"].toString();
            place.name = saved["name"].toString();
        }
    }

    void saveState()
    {
        Json::Object state;
        for (const auto& [key, place] : m_places)
            state[key] = Json::Object {{"id", place.id}, {"hash", place.hash}, {"name", place.name}};
        writeFile(stateFile(), Json(std::move(state)).dump());
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_worker;
    mutable std::atomic_bool m_stop = false;
    cb::Settings m_config;
    bool m_zh = true;
    std::map<std::string, Place> m_places;
    Clock::time_point m_nextAuto = Clock::now() + kFirst;
    bool m_canSync = false; // this Win顺 has settings sync
    bool m_resetSync = false; // the settings changed: what is known of the places goes
    Clock::time_point m_nextSync; // the next look
    Clock::duration m_syncCheck = kSyncCheck;
    Clock::duration m_syncPoll = kSyncPoll;
    Syncing m_sync; // the worker's alone
    bool m_wantNow = false; // the user asked for a backup
    bool m_wantTest = false; // the user clicked "测试连接" (real read + write probe)
    bool m_wantList = false; // the launcher shows a listing that is old
    std::optional<Wanted> m_restore;
    std::optional<Wanted> m_save; // into Downloads
    std::optional<Wanted> m_remove;
    std::optional<Wanted> m_asking; // "remove this one?" is shown instead of the list
    Clock::time_point m_askedAt;
    std::string m_queryText; // the words of the last query
    bool m_working = false;
    std::string m_busyPlace; // what the worker is at, for the rows
    std::string m_busyText;
    double m_busyProgress = -1.0;
    std::string m_toasted; // worker only: the failure a notification told of
    std::mutex m_statusMutex; // m_statusSaid, and the order the lines are sent in
    std::string m_statusSaid; // the card's line as last told (publishStatus)
};

} // namespace

int main()
{
    return CloudBackup().serve();
}
