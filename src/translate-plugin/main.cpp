// WinShunTranslate.exe: the winshun.translate plugin ("翻译") in the plugin
// library. "tr sentence" translates Chinese to English and anything else to
// Chinese (or into the language the settings name) with a free model (Zhipu
// GLM, the default; SiliconFlow's Hunyuan-MT), the user's own DeepL,
// Microsoft or OpenAI-compatible chat service, or the model on this
// computer (the 本地模型 plugin, winshun.localmodel). A service's key is
// the one Win顺 keeps in the Credential Manager and hands over in the
// settings; without a service (or a key, where one is needed) nothing goes
// online, and the rows and the card say what to set and where the key is got.
//
// The decisions and the wording are in Translate.cpp, the WinHTTP POST in
// Http.cpp. Win顺 drops a launcher query after 10 s (and restarts a plugin
// after three of those in a row), a command call (translate_text, AI, ws)
// after 30 s. So in the launcher a chat service's answer runs as a job of
// its own and streams: each query answers at once with what has come so far
// and asks to be asked again (rerun) until it is all there, however long a
// local model takes to load. DeepL, Microsoft and command calls answer
// within their time in one request.
//
// While the service chosen waits for its key, the local models translate
// in its place when they can (who downloaded a model gets translations at
// once, the rows saying so), and the card says how to have either for good.

#include "winshun.h"

#include "Http.h"
#include "Dictionary.h"
#include "LocalModels.h"
#include "Translate.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>

using winshun::Item;
using winshun::Items;
using winshun::Json;

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Less than the 10 s the host waits: the answer (an error row, at worst) must
// reach it in time.
constexpr int kBudgetMs = 9000;
// A command call: the host waits 30 s.
constexpr int kCommandBudgetMs = 25000;
// A streamed answer in the launcher: a local model may load first.
constexpr int kJobBudgetMs = 60000;
constexpr int kLocalJobBudgetMs = 180000;
// How long a launcher query waits for its job before it answers with what
// has come: a quick service's translation comes in the first answer.
constexpr auto kFirstWait = 1500ms;
constexpr auto kUpdateWait = 600ms;
// Typed in the launcher: nothing is sent until the words have stood this
// long. Each key otherwise sent a request, and a free plan takes one at a
// time (Zhipu's), counting a dropped one until its model is done: the
// sentence typed last then got "429, too many requests".
constexpr auto kSettle = 500ms;

// Waits `time` unless `canceled` comes first (false then).
bool sleepUnlessCanceled(std::chrono::milliseconds time, const std::atomic_bool& canceled)
{
    const auto until = Clock::now() + time;
    while (Clock::now() < until) {
        if (canceled)
            return false;
        std::this_thread::sleep_for(20ms);
    }
    return !canceled;
}

struct Outcome {
    Items items;
    bool cacheable = false; // only a translation is worth keeping
};

// A chat service's answer on its way, for the launcher's queries about the
// same text: the reply so far, then the outcome.
struct Job {
    std::string key; // the command, the text and the settings it is for
    std::string text;
    std::string target;
    wsplugin::dict::Options dictionary; // for the row under a single word's translation
    bool local = false;
    Clock::time_point started = Clock::now();
    std::atomic_bool canceled = false;
    std::mutex mutex; // the fields below
    std::condition_variable changed;
    std::string sofar;
    int version = 0; // up by one at each change
    bool busy = false; // the service said it was busy: asked again in a moment
    bool thinking = false; // the model reasons, none of the answer has come yet
    bool done = false;
    Clock::time_point finished;
    Outcome outcome;
    std::thread thread;

    // Done a while ago: whoever wanted it has gone, and a later query is
    // asked anew (the model may run by now).
    bool stale()
    {
        const std::lock_guard lock(mutex);
        return done && Clock::now() - finished > 10s;
    }
};

class Translate : public winshun::Plugin {
public:
    ~Translate() override
    {
        stopDictionaryWorker();
        stopWorker();
        stopCommandRuns();
        stopJob();
        stopTest();
    }

protected:
    std::string name() const override { return "winshun.translate"; }

    Items query(const winshun::Query& q) override
    {
        if (q.command == "dictol")
            return wsplugin::dict::lookupOnline(q, chinese());
        if (q.command == "dict") {
            auto rows = withDownload(wsplugin::dict::lookup(q, dataDir(), chinese(), dictionaryOptions(settings())), chinese());
            if (dictionaryOptions(settings()).autoOnline && wsplugin::dict::englishQuery(q.text) && !downloading(rows)) {
                winshun::Query online = q;
                online.text = wsplugin::dict::onlineTerm(q);
                return wsplugin::dict::withOnline(rows, wsplugin::dict::lookupOnline(online, chinese()), dictionaryOptions(settings()).rowsPerSource);
            }
            return rows;
        }
        const tr::Settings s = serviceFor(tr::settingsFrom(settings()), q);
        if (auto early = gate(q, s, chinese()))
            return *early;
        Outcome outcome = once(q, s, chinese(), q.source == "command" ? kCommandBudgetMs : kBudgetMs, links(), m_canceled);
        addDictionaryRow(outcome, q, s, chinese(), dictionaryOptions(settings()));
        return outcome.items;
    }

    void queryAsync(const winshun::Query& q, std::function<void(Json)> reply) override
    {
        const Json settingsSnapshot = settings();
        const tr::Settings snapshot = tr::settingsFrom(settingsSnapshot);
        const bool zh = chinese();
        const bool settingsLinks = links();
        const wsplugin::dict::Options dictionary = dictionaryOptions(settingsSnapshot);

        // Command calls (screenshot translation batches/per-block fallback, gestures,
        // MCP, ws) run independently and concurrently: a new command must never
        // cancel another in-flight command or the launcher's interactive query.
        if (q.source == "command" && q.command != "dict" && q.command != "dictol") {
            reapFinishedCommands();
            auto run = std::make_shared<CommandRun>();
            run->queryId = q.queryId;
            {
                const std::lock_guard lock(m_commandMutex);
                m_commandRuns.push_back(run);
            }
            run->thread = std::thread([this, run, q, snapshot, zh, settingsLinks, dictionary, reply = std::move(reply)] {
                Json answer;
                try {
                    answer = respondCommand(q, serviceFor(snapshot, q), zh, settingsLinks, dictionary, run->canceled);
                } catch (const std::exception&) {
                    answer = itemsAnswer({{tr::failedRow(zh ? "无法完成请求" : "Could not complete the request", zh)}});
                }
                if (!run->canceled)
                    reply(std::move(answer));
                run->finished = true;
            });
            return;
        }

        stopWorker();
        m_queryId = q.queryId;
        m_canceled = false;
        if (q.command == "dictol") {
            m_worker = std::thread([this, q, zh, reply = std::move(reply)] {
                const Items items = wsplugin::dict::lookupOnline(q, zh, &m_canceled);
                if (!m_canceled)
                    reply(itemsAnswer(Outcome {items, false}));
            });
            return;
        }
        if (q.command == "dict") {
            const std::string root = dataDir();
            const bool english = wsplugin::dict::englishQuery(q.text);
            if (dictionary.autoOnline && english) {
                m_worker = std::thread([this, q, zh, dictionary, root, reply = std::move(reply)] {
                    const Items local = withDownload(wsplugin::dict::lookup(q, root, zh, dictionary), zh);
                    if (m_canceled)
                        return;
                    if (downloading(local)) { // nothing online every second meanwhile
                        reply(dictionaryAnswer(local));
                        return;
                    }
                    winshun::Query online = q;
                    online.text = wsplugin::dict::onlineTerm(q);
                    const Items remote = wsplugin::dict::lookupOnline(online, zh, &m_canceled);
                    if (!m_canceled)
                        reply(itemsAnswer(Outcome {wsplugin::dict::withOnline(local, remote, dictionary.rowsPerSource), false}));
                });
                return;
            }
            reply(dictionaryAnswer(withDownload(wsplugin::dict::lookup(q, root, zh, dictionary), zh)));
            return;
        }
        m_worker = std::thread([this, q, snapshot, zh, settingsLinks, dictionary, reply = std::move(reply)] {
            Json answer;
            try {
                answer = respond(q, serviceFor(snapshot, q), zh, settingsLinks, dictionary);
            } catch (const std::exception&) {
                answer = itemsAnswer({{tr::failedRow(zh ? "无法完成请求" : "Could not complete the request", zh)}});
            }
            reply(std::move(answer));
        });
    }

    void cancel(long long queryId) override
    {
        if (queryId == m_queryId) {
            m_canceled = true;
            wakeWaiter();
        }
        const std::lock_guard lock(m_commandMutex);
        for (const auto& run : m_commandRuns) {
            if (run->queryId == queryId)
                run->canceled = true;
        }
    }

    void initialized() override
    {
        m_keyButton = statusLinks(); // read here, before any query thread runs
        m_service = serviceOf(tr::settingsFrom(settings()));
        publishUntried(tr::settingsFrom(settings()));
    }

    void settingsChanged(const Json&) override
    {
        stopWorker();
        stopCommandRuns();
        stopJob();
        clearCommandCache();
        // Another service, key, address or model: what the last test said is
        // not about it. One that can be asked is tested at once, so a key
        // just pasted says straight away whether it works (no button to
        // find); the target language alone changes nothing on the card.
        const tr::Settings s = tr::settingsFrom(settings());
        const std::string service = serviceOf(s);
        if (service == m_service)
            return;
        m_service = service;
        stopTest();
        winshun::Query probe;
        probe.text = kTestWord;
        if (gate(probe, s, chinese()))
            publishUntried(s); // nothing to test yet: what is missing
        else
            startTest();
    }
    void shuttingDown() override
    {
        stopDictionaryWorker();
        stopWorker();
        stopCommandRuns();
        stopJob();
        stopTest();
    }

    // 测试连接 on the plugin's card (winshun/status's button, GitHub #495),
    // and 获取密钥 there: the service's key page in the browser (Win顺 0.54.0
    // opens a status button's link: capability statusLinks).
    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        if (a.trigger == "status" && a.action == "test")
            startTest();
        if (a.trigger == "status" && a.action == "key") {
            if (const std::string page = tr::keyPage(tr::settingsFrom(settings())); !page.empty())
                return {winshun::effect::openUrl(page)};
        }
        // 用本地模型 / 就用本地模型: the service becomes the local models for
        // good (the card's choice follows, and the test that a change starts).
        if (a.trigger == "status" && a.action == "uselocal")
            updateSettings(Json::Object {{"provider", "local"}});
        // 打开本地模型: their card, where the model is downloaded or chosen.
        if (a.trigger == "status" && a.action == "localmodel")
            return {winshun::effect::openUrl(wsplugin::kLocalModelsCard)};
        if (a.command == "dict" && a.action == "download") {
            startDictionaryDownload(wsplugin::dict::bookFromId(a.item["data"]["book"].toString()));
            return {winshun::effect::keep()}; // the row says how far it is, then the words are there
        }
        if ((a.command == "dict" || a.command == "dictol") && a.action == "online") {
            const std::string term = a.item["data"]["onlineTerm"].toString();
            if (!term.empty())
                return {winshun::effect::setQuery("dictol " + term)};
        }
        if (a.command == "tr" && a.action == "dictionary") {
            // "dict": Win顺 puts the user's keyword for it in its place.
            if (const std::string word = a.item["data"]["word"].toString(); !word.empty())
                return {winshun::effect::setQuery("dict " + word)};
        }
        if (a.command == "dict" && a.action == "copy")
            return {winshun::effect::copy(a.item["copy"].toString()), winshun::effect::hide()};
        return {};
    }

private:
    static wsplugin::dict::Options dictionaryOptions(const Json& values)
    {
        wsplugin::dict::Options options;
        if (values["showChinese"].isBool())
            options.showChinese = values["showChinese"].toBool();
        if (values["showEnglish"].isBool())
            options.showEnglish = values["showEnglish"].toBool();
        options.autoOnline = values["autoOnline"].toBool();
        if (values["dictionaryRows"].isNumber())
            options.rowsPerSource = std::clamp(static_cast<int>(values["dictionaryRows"].toNumber()), 2, 10);
        return options;
    }
    bool links() const { return capabilities()["settingsLinks"].toBool(); }
    bool statusLinks() const { return capabilities()["statusLinks"].toBool(); }
    bool statusCards() const { return capabilities()["statusCards"].toBool(); }

    // The dictionary being downloaded, or whose download did not finish, and
    // what its row says meanwhile.
    struct Download {
        std::optional<wsplugin::dict::Book> book;
        bool busy = false;
        std::string line;
    };

    // The box is asked to query again: how far it is, or that it is over.
    void showDownload(std::optional<wsplugin::dict::Book> book, bool busy, std::string line)
    {
        {
            const std::lock_guard lock(m_downloadMutex);
            m_download = {book, busy, std::move(line)};
        }
        refresh();
    }

    // The download row of a dictionary on its way says how far it is; of one
    // that did not arrive, why, and Enter there tries again.
    Items withDownload(Items rows, bool zh)
    {
        Download now;
        {
            const std::lock_guard lock(m_downloadMutex);
            now = m_download;
        }
        if (!now.book)
            return rows;
        for (Item& row : rows) {
            if (row.id != "download")
                continue;
            const auto book = wsplugin::dict::bookFromId(row.data["book"].toString());
            if (book != *now.book) {
                if (now.busy)
                    row.subtitle = zh ? "另一本词库正在下载，下完再按 Enter" : "Another dictionary is downloading: press Enter once it is done";
            } else if (now.busy) {
                const std::string name = wsplugin::dict::source(book).name;
                row = Item("downloading", zh ? "正在下载" + name + "离线词库" : "Downloading the offline " + name + " dictionary", now.line)
                          .withIcon("glyph:U+E8C1").invalid();
            } else {
                row.subtitle = now.line;
            }
        }
        return rows;
    }

    static bool downloading(const Items& rows)
    {
        return std::any_of(rows.begin(), rows.end(), [](const Item& row) { return row.id == "downloading"; });
    }

    // Asked again every second while a download is offered or under way: the
    // box then shows it start, go on and end.
    static Json dictionaryAnswer(const Items& rows)
    {
        Json answer = itemsAnswer(Outcome {rows, false});
        if (std::any_of(rows.begin(), rows.end(), [](const Item& row) { return row.id == "download" || row.id == "downloading"; }))
            answer.set("rerun", 1);
        return answer;
    }

    void startDictionaryDownload(wsplugin::dict::Book book)
    {
        if (m_dictionaryBusy.exchange(true))
            return;
        if (m_dictionaryWorker.joinable())
            m_dictionaryWorker.join();
        m_dictionaryCanceled = false;
        const std::string root = dataDir();
        const std::string locale = chinese() ? "zh" : "en";
        status(chinese() ? "正在下载离线词库…" : "Downloading the offline dictionary…", 0, "busy");
        showDownload(book, true, chinese() ? "正在连接…" : "Connecting…");
        m_dictionaryWorker = std::thread([this, book, root, locale] {
            const std::string host = book == wsplugin::dict::Book::Chinese ? "mdbg.net" : "GitHub";
            std::string error;
            auto lastProgress = Clock::now();
            const auto progress = [this, book, locale, &lastProgress](std::size_t bytes, bool importing, std::size_t rows) {
                if (Clock::now() - lastProgress < 1s)
                    return;
                const bool zh = locale == "zh";
                // The row's line has the title over it; the status stands alone.
                const std::string line = importing
                    ? std::format("{}{}{}", zh ? "正在建立索引：" : "Indexing: ", rows, zh ? " 条" : " entries")
                    : std::format("{}{:.1f} MB", zh ? "已下载 " : "Downloaded ", bytes / (1024.0 * 1024.0));
                status((zh ? "离线词库：" : "Offline dictionary: ") + line, -1, "busy");
                showDownload(book, true, line);
                lastProgress = Clock::now();
            };
            const bool ok = wsplugin::dict::download(book, root, m_dictionaryCanceled, error, progress);
            if (m_dictionaryCanceled) {
                m_dictionaryBusy = false;
                return;
            }
            m_dictionaryBusy = false; // before the box hears of it: Enter may try again
            if (ok) {
                status(locale == "zh" ? "离线词库已下载，查词可离线使用" : "Offline dictionary downloaded and ready", -1, "ok");
                showDownload(std::nullopt, false, {});
            } else {
                // A download that did not finish is nearly always the network (GitHub is slow or blocked in places):
                // say so, and that Enter tries again, instead of the internal code.
                const bool network = error.starts_with("Dictionary download incomplete");
                const std::string why = network
                    ? (locale == "zh" ? "词库没下载完整，可能连不上 " + host + "；回车可重试"
                                      : "Did not finish: " + host + " may be unreachable. Enter tries again")
                    : (locale == "zh" ? "词库下载失败：" : "Dictionary download failed: ") + error;
                status(why, -1, "error");
                showDownload(book, false, why);
            }
        });
    }

    // What the local models plugin offers now: asked at most every few
    // seconds (the card, a run of queries), quick when it is not there.
    wsplugin::LocalModels localModels(const std::string& endpoint)
    {
        const std::lock_guard lock(m_localMutex);
        if (endpoint != m_localEndpoint || Clock::now() - m_localAsked > 5s) {
            m_local = wsplugin::probeLocalModels(endpoint, 1500);
            m_localEndpoint = endpoint;
            m_localAsked = Clock::now();
        }
        return m_local;
    }

    // The service a query goes to: the one chosen, or the local models in
    // its place while it waits for its key and they have a model that can
    // do this (a dictionary is no translation model's). The card follows
    // what is seen here: a model downloaded since it last said.
    tr::Settings serviceFor(const tr::Settings& chosen, const winshun::Query& q)
    {
        if (!tr::awaitingKey(chosen))
            return chosen;
        const wsplugin::LocalModels local = localModels(chosen.localModels);
        if (m_cardLocal.load() != (local.chat.empty() ? 0 : 1))
            publishUntried(chosen, local);
        if (local.chat.empty() || (q.command == "aidict" && wsplugin::translationOnlyModel(local.chat)))
            return chosen;
        return tr::standIn(chosen);
    }

    // What a connection test is about: the service, its key, address and
    // model, and the fields of the user's own that go with each request.
    static std::string serviceOf(const tr::Settings& s)
    {
        return s.provider + '\n' + s.appId + '\n' + s.key + '\n' + s.endpoint + '\n' + s.model + '\n' + s.region + '\n' + s.extra;
    }

    static Json itemsAnswer(const Outcome& o)
    {
        return Json::Object {{"items", winshun::itemsJson(o.items)}, {"cache", o.cacheable ? 300 : 0}};
    }

    void stopWorker()
    {
        m_canceled = true;
        wakeWaiter();
        if (m_worker.joinable())
            m_worker.join();
    }

    // A query waiting for its job (fromJob) hears m_canceled now. The job's
    // lock is taken first, so the flag is seen before the wait or wakes it.
    void wakeWaiter()
    {
        const std::lock_guard jobs(m_jobMutex);
        if (!m_job)
            return;
        { const std::lock_guard lock(m_job->mutex); }
        m_job->changed.notify_all();
    }

    void stopJob()
    {
        std::shared_ptr<Job> job;
        {
            const std::lock_guard lock(m_jobMutex);
            job = std::move(m_job);
        }
        if (job) {
            job->canceled = true;
            if (job->thread.joinable())
                job->thread.join();
        }
    }

    // What is answered before anything is sent: a hint, what to set up.
    std::optional<Items> gate(const winshun::Query& q, const tr::Settings& settings, bool zh)
    {
        const std::string text = (q.command == "aidict" ? winshun::trim(q.text) : tr::translationInput(q.text, settings.target).text);
        const bool dictionary = q.command == "aidict";
        if (text.empty()) {
            if (dictionary)
                return Items {Item("hint", zh ? "输入要查的单词" : "Type a word to look up").invalid()};
            // Nothing typed yet: what is on the screen can be translated too
            // (the screenshot plugin's 截图翻译), found here where translation is looked for.
            return capabilities()["commandLinks"].toBool() ? Items {tr::hintRow(zh), tr::screenRow(zh)} : Items {tr::hintRow(zh)};
        }
        if (q.command == "dict")
            return std::nullopt;
        if (unset(settings))
            return tr::setupRows(settings, zh, m_keyButton);
        if (dictionary && !tr::chatService(settings))
            return Items {Item("setup", zh ? "AI 词典需要 OpenAI 兼容的模型服务" : "AI dictionary needs an OpenAI-compatible model",
                zh ? "Enter 打开翻译设置，选择模型服务" : "Enter opens the translation settings")
                    .withUrl("winshun:settings")};
        // A translation model at a service (Hunyuan-MT) translates and does nothing else.
        if (dictionary && tr::translationModel(settings) && settings.provider != "local")
            return Items {Item("setup", zh ? "这个模型只会翻译，AI 词典要用通用模型" : "This model only translates: the dictionary needs a general model",
                zh ? "Enter 打开翻译设置：选“智谱 GLM”（免费），或在“模型”里填一个通用模型"
                   : "Enter opens the translation settings: choose Zhipu GLM (free), or enter a general model")
                    .withUrl("winshun:settings")};
        // The local models' own choice may be one (HY-MT): said before a
        // dictionary comes back as nonsense.
        if (dictionary && settings.provider == "local") {
            if (const std::string model = localModels(settings.localModels).chat; wsplugin::translationOnlyModel(model))
                return Items {tr::localDictionaryRow(model, zh, links())};
        }
        if (settings.provider == "doubao" && settings.model.empty())
            return Items {Item("setup", zh ? "请填写方舟模型或推理接入点 ID" : "Enter the Ark model or endpoint ID").withUrl("winshun:settings")};
        return std::nullopt;
    }

    // Nothing can be sent yet: no service, or its credentials not given.
    static bool unset(const tr::Settings& settings)
    {
        return settings.provider == "none" || tr::awaitingKey(settings);
    }

    struct CommandRun {
        long long queryId = 0;
        std::atomic_bool canceled = false;
        std::atomic_bool finished = false;
        std::thread thread;
    };

    struct CachedTranslation {
        Outcome outcome;
        Clock::time_point stored;
    };

    static constexpr std::size_t kCommandCacheMax = 64;
    static constexpr auto kCommandCacheTtl = 300s;

    void reapFinishedCommands()
    {
        std::vector<std::shared_ptr<CommandRun>> done;
        {
            const std::lock_guard lock(m_commandMutex);
            auto it = m_commandRuns.begin();
            while (it != m_commandRuns.end()) {
                if ((*it)->finished.load()) {
                    done.push_back(std::move(*it));
                    it = m_commandRuns.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (auto& run : done) {
            if (run->thread.joinable())
                run->thread.join();
        }
    }

    void stopCommandRuns()
    {
        std::vector<std::shared_ptr<CommandRun>> runs;
        {
            const std::lock_guard lock(m_commandMutex);
            runs = std::move(m_commandRuns);
        }
        for (auto& run : runs)
            run->canceled = true;
        for (auto& run : runs) {
            if (run->thread.joinable())
                run->thread.join();
        }
    }

    void clearCommandCache()
    {
        const std::lock_guard lock(m_cacheMutex);
        m_commandCache.clear();
        m_cacheOrder.clear();
    }

    static std::string commandCacheKey(const tr::Settings& s, const std::string& command, const std::string& text,
        const std::string& target, bool zh)
    {
        return command + '\n' + s.provider + '\n' + s.endpoint + '\n' + s.model + '\n' + s.style + '\n' + target + '\n'
            + (zh ? "1" : "0") + '\n' + text;
    }

    std::optional<Outcome> lookupCommandCache(const std::string& key)
    {
        const std::lock_guard lock(m_cacheMutex);
        const auto it = m_commandCache.find(key);
        if (it == m_commandCache.end())
            return std::nullopt;
        if (Clock::now() - it->second.stored > kCommandCacheTtl) {
            m_commandCache.erase(it);
            return std::nullopt;
        }
        return it->second.outcome;
    }

    void storeCommandCache(const std::string& key, const Outcome& outcome)
    {
        if (!outcome.cacheable)
            return;
        const std::lock_guard lock(m_cacheMutex);
        m_commandCache[key] = CachedTranslation {outcome, Clock::now()};
        m_cacheOrder.push_back(key);
        while (m_commandCache.size() > kCommandCacheMax && !m_cacheOrder.empty()) {
            const std::string oldest = std::move(m_cacheOrder.front());
            m_cacheOrder.pop_front();
            if (oldest != key)
                m_commandCache.erase(oldest);
        }
    }

    Json respondCommand(const winshun::Query& q, const tr::Settings& settings, bool zh, bool settingsLinks,
        const wsplugin::dict::Options& dictionary, const std::atomic_bool& canceled)
    {
        if (auto early = gate(q, settings, zh))
            return itemsAnswer({std::move(*early)});
        const tr::TranslationInput input = q.command == "aidict"
            ? tr::TranslationInput {winshun::trim(q.text), settings.target.empty() ? "auto" : settings.target}
            : tr::translationInput(q.text, settings.target);
        const std::string target = input.target == "auto" ? tr::targetOf(input.text, input.target) : input.target;
        const std::string key = commandCacheKey(settings, q.command, input.text, target, zh);
        if (auto hit = lookupCommandCache(key))
            return itemsAnswer(*hit);
        Outcome outcome = once(q, settings, zh, kCommandBudgetMs, settingsLinks, canceled);
        if (canceled)
            return {};
        storeCommandCache(key, outcome);
        addDictionaryRow(outcome, q, settings, zh, dictionary);
        return itemsAnswer(outcome);
    }

    Json respond(const winshun::Query& q, const tr::Settings& settings, bool zh, bool settingsLinks,
        const wsplugin::dict::Options& dictionary)
    {
        if (auto early = gate(q, settings, zh))
            return itemsAnswer({std::move(*early)});
        // Typed in the launcher, to a chat service: a job that streams.
        if (q.source != "command" && tr::chatService(settings))
            return fromJob(q, settings, zh, settingsLinks, dictionary);
        Outcome outcome = once(q, settings, zh, q.source == "command" ? kCommandBudgetMs : kBudgetMs, settingsLinks, m_canceled);
        addDictionaryRow(outcome, q, settings, zh, dictionary);
        return itemsAnswer(outcome);
    }

    // Under a translation typed in the launcher: the dictionary's row, when
    // what was translated is a single word.
    void addDictionaryRow(Outcome& outcome, const winshun::Query& q, const tr::Settings& settings, bool zh,
        const wsplugin::dict::Options& dictionary) const
    {
        if (q.command != "tr" || q.source == "command" || !outcome.cacheable) // cacheable: a translation came
            return;
        if (auto row = wsplugin::dict::wordRow(tr::translationInput(q.text, settings.target).text, dataDir(), zh, dictionary))
            outcome.items.push_back(std::move(*row));
    }

    // The rows for what a service answered (or did not).
    static Outcome conclude(const winshun::Query& q, const tr::Settings& settings, const tr::Response& response, const tr::StreamReader* stream,
        const std::string& text, const std::string& target, bool zh, bool settingsLinks)
    {
        const bool dictionary = q.command == "aidict";
        if (response.error) {
            if (tr::notConnected(response) && tr::loopback(settings.endpoint))
                return {{tr::notRunningRow(settings, response.host, zh, settingsLinks)}};
            return {{tr::failedRow(tr::networkError(response, zh), zh)}};
        }
        if (response.status < 200 || response.status > 299) {
            if (const std::string message = tr::localModelMessage(response.body); !message.empty())
                return {{tr::localModelRow(message, zh, settingsLinks)}};
            return {{tr::statusRow(static_cast<long>(response.status), response.body, zh)}};
        }
        const std::size_t lines = dictionary ? 1 : tr::linesOf(text).size();
        tr::Answer answer;
        if (stream && stream->events()) {
            if (!stream->error().empty())
                return {{tr::failedRow(stream->error(), zh)}};
            if (q.acceptPartial && !stream->complete())
                return {{tr::failedRow(zh ? "译文传输中断，请重试" : "The translation stream ended early. Try again.", zh)}};
            answer = tr::answerFromText(settings, stream->text(), lines);
        } else {
            answer = tr::parseAnswer(settings, response.body, zh, lines);
        }
        if (!answer.ok) {
            if (answer.setup)
                return {{Item("setup", tr::cut(answer.error), tr::cut(answer.hint)).withIcon("glyph:U+E8C1").withUrl("winshun:settings")}};
            return {{tr::failedRow(answer.error, zh)}};
        }
        if (answer.text.empty())
            return {{tr::emptyRow(text, zh)}};
        if (dictionary) {
            auto rows = tr::dictionaryRows(text, answer.text, zh);
            const bool valid = !rows.empty() && rows[0].id == "word";
            return {std::move(rows), valid};
        }
        return {tr::resultRows(text, answer.text, target, answer.detected, zh, tr::standInNote(settings, zh)), true};
    }

    // One request, answered within `budgetMs`.
    Outcome once(const winshun::Query& q, const tr::Settings& settings, bool zh, int budgetMs, bool settingsLinks,
        const std::atomic_bool& canceled)
    {
        const tr::TranslationInput input = q.command == "aidict"
            ? tr::TranslationInput {winshun::trim(q.text), settings.target.empty() ? "auto" : settings.target}
            : tr::translationInput(q.text, settings.target);
        const std::string& text = input.text;
        const std::string target = input.target == "auto" ? tr::targetOf(text, input.target) : input.target;
        if (q.source != "command")
            partial(q.queryId, {tr::workingRow(text, zh)});
        const auto started = Clock::now();
        if (q.source != "command" && !sleepUnlessCanceled(kSettle, canceled)) // typed: wait for the typing to pause
            return {};
        const auto lines = tr::linesOf(text).size();
        bool preview = q.acceptPartial && q.command == "tr" && tr::chatService(settings);
        const auto service = settings.provider + '\n' + settings.endpoint + '\n' + settings.model;
        tr::BatchGate* batchGate = nullptr;
        if (q.acceptPartial) {
            // Local inference and a known single-slot service start serial.
            // All other services can use the capture plugin's full parallelism
            // until they signal a rate limit. Entries live until shutdown.
            const bool serial = settings.provider == "local"
                || (settings.provider == "zhipu" && settings.model == "glm-4.7-flash");
            const std::lock_guard lock(m_serviceMutex);
            batchGate = &m_batchGates.try_emplace(service, serial ? 1 : 3).first->second;
            preview = preview && !m_noStream.contains(service);
        }
        tr::StreamReader stream;
        std::string shown;
        auto last = started - 150ms;
        tr::OnData receive;
        if (preview) {
            const bool numbered = tr::translationModel(settings);
            receive = [&, numbered](std::string_view chunk) {
                stream.feed(chunk);
                const auto now = Clock::now();
                if (canceled || now - last < 150ms)
                    return;
                const std::string prefix = stream.preview(lines, numbered);
                if (prefix.empty() || prefix == shown)
                    return;
                last = now;
                shown = prefix;
                partial(q.queryId, {Item("t", prefix).withCopy(prefix)}, true);
            };
        }
        const auto left = [&] {
            return budgetMs - static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count());
        };
        const tr::Request request = tr::buildRequest(settings, text, target, q.command == "aidict", preview);
        int retries = 0;
        tr::Response response = send(settings, request, left(), &canceled, receive, 1000, [&] { ++retries; }, batchGate);
        if (preview && tr::refusedRequest(response.status) && !canceled && left() >= 1000) {
            // A compatible endpoint may only accept a regular completion.
            response = send(settings, tr::buildRequest(settings, text, target), left(), &canceled, {}, 1000, [&] { ++retries; }, batchGate);
            if (!response.error && response.status >= 200 && response.status < 300) {
                const std::lock_guard lock(m_serviceMutex);
                m_noStream.insert(service);
            }
        }
        logRequest(settings, started, response, retries);
        if (canceled)
            return {};
        Outcome outcome = conclude(q, settings, response, &stream, text, target, zh, settingsLinks);
        if (q.acceptPartial && lines > 1 && outcome.cacheable
            && tr::linesOf(outcome.items.front().copy).size() != lines)
            outcome.cacheable = false; // a malformed batch must not poison the next try
        return outcome;
    }

    // One request to a service, a busy one asked again (postRetrying). A
    // service that refuses the request sent with what keeps its model from
    // thinking first (Request::plainBody: a field it does not know, #611) is
    // asked once more without it; when that is answered, this address and
    // model are asked without it from then on.
    tr::Response send(const tr::Settings& settings, const tr::Request& request, int budgetMs, const std::atomic_bool* canceled,
        const tr::OnData& onData = {}, int retryMs = 1000, const std::function<void()>& onRetry = {}, tr::BatchGate* batchGate = nullptr)
    {
        const auto started = Clock::now();
        const std::string service = settings.endpoint + '\n' + settings.model;
        bool plain = false;
        if (!request.plainBody.empty()) {
            const std::lock_guard lock(m_serviceMutex);
            plain = m_plainOnly.contains(service);
        }
        tr::Response response = tr::postRetrying(request.url, plain ? request.plainBody : request.body, request.authorization, budgetMs,
            canceled, request.headers, onData, retryMs, onRetry, batchGate);
        if (plain || request.plainBody.empty() || response.error || !tr::refusedRequest(static_cast<long>(response.status))
            || (batchGate && onData && response.body.find("stream") != std::string::npos)
            || (canceled && canceled->load()))
            return response;
        const int left = budgetMs - static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count());
        if (left < 1000) // no time for another answer
            return response;
        response = tr::postRetrying(request.url, request.plainBody, request.authorization, left, canceled, request.headers, onData, retryMs,
            onRetry, batchGate);
        if (!response.error && response.status >= 200 && response.status <= 299) {
            {
                const std::lock_guard lock(m_serviceMutex);
                m_plainOnly.insert(service);
            }
            log("info", "request provider=" + settings.provider + " refused with the fields that turn thinking off: sent without them from now on");
        }
        return response;
    }

    void logRequest(const tr::Settings& settings, Clock::time_point started, const tr::Response& response, int retries = 0)
    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
        log("info", "request provider=" + settings.provider + (settings.standingFor.empty() ? "" : " standingFor=" + settings.standingFor)
                + " durationMs=" + std::to_string(elapsed) + " status=" + std::to_string(response.status) + " error=" + std::to_string(response.error)
                + " busyRetries=" + std::to_string(retries) + (response.queueTimeout ? " stage=queue" : ""));
    }

    // The launcher's query to a chat service: the job for this text (started
    // when there is none), its outcome when it has one within a moment, else
    // what has come so far and `rerun` (the job's refresh() asks sooner).
    Json fromJob(const winshun::Query& q, const tr::Settings& settings, bool zh, bool settingsLinks,
        const wsplugin::dict::Options& dictionary)
    {
        const tr::TranslationInput input = q.command == "aidict"
            ? tr::TranslationInput {winshun::trim(q.text), settings.target.empty() ? "auto" : settings.target}
            : tr::translationInput(q.text, settings.target);
        const std::string& text = input.text;
        const std::string target = input.target == "auto" ? tr::targetOf(text, input.target) : input.target;
        const std::string key = q.command + '\n' + text + '\n' + target + '\n' + settings.provider + '\n' + settings.endpoint + '\n' + settings.model + '\n'
            + settings.extra + '\n' + (zh ? "zh" : "en");
        std::shared_ptr<Job> job;
        std::shared_ptr<Job> old;
        bool fresh = false;
        {
            const std::lock_guard lock(m_jobMutex);
            if (m_job && m_job->key == key && !m_job->canceled && !m_job->stale()) {
                job = m_job;
            } else {
                old = std::move(m_job);
                job = std::make_shared<Job>();
                job->key = key;
                job->text = text;
                job->target = target;
                job->local = settings.provider == "local";
                job->dictionary = dictionary;
                m_job = job;
                fresh = true;
            }
        }
        if (old) { // another text now: that one is not wanted any more
            old->canceled = true;
            if (old->thread.joinable())
                old->thread.join();
        }
        if (fresh) {
            partial(q.queryId, {tr::streamingRow(text, {}, job->target, tr::Waiting::Nothing, zh)});
            // Every owner joins the thread before it lets go of the job.
            job->thread = std::thread([this, raw = job.get(), q, settings, zh, settingsLinks] { runJob(*raw, q, settings, zh, settingsLinks); });
        }

        std::unique_lock lock(job->mutex);
        const int seen = job->version;
        const auto deadline = Clock::now() + (fresh ? kFirstWait : kUpdateWait);
        job->changed.wait_until(lock, deadline, [&] { return job->done || (!fresh && job->version != seen) || m_canceled; });
        if (job->done) {
            // Said once: the same text asked again later (the model started
            // since, say) is asked anew; a translation is in the host's cache.
            Json answer = itemsAnswer(job->outcome);
            lock.unlock();
            {
                const std::lock_guard jobs(m_jobMutex);
                if (m_job == job)
                    m_job.reset();
            }
            if (job->thread.joinable())
                job->thread.join(); // it has ended or is about to
            return answer;
        }
        const tr::Waiting waiting = job->busy ? tr::Waiting::Busy
            : job->thinking                   ? tr::Waiting::Thinking
            : job->local && Clock::now() - job->started > 1500ms ? tr::Waiting::LocalModel
                                                                 : tr::Waiting::Nothing;
        Json::Object answer {{"items", winshun::itemsJson({tr::streamingRow(text, job->sofar, job->target, waiting, zh)})}, {"rerun", 2}};
        return Json(std::move(answer));
    }

    void runJob(Job& job, const winshun::Query& q, const tr::Settings& settings, bool zh, bool settingsLinks)
    {
        const bool dictionary = q.command == "aidict";
        if (!sleepUnlessCanceled(kSettle, job.canceled)) // other words typed meanwhile: this job is not wanted
            return;
        const tr::Request request = tr::buildRequest(settings, job.text, job.target, dictionary, !dictionary);
        tr::StreamReader stream;
        auto told = Clock::now();
        const auto started = Clock::now();
        // Busy (a free plan's one request at a time): the row says it waits.
        const auto busy = [&] {
            {
                const std::lock_guard lock(job.mutex);
                job.busy = true;
                ++job.version;
            }
            job.changed.notify_all();
            refresh();
        };
        const tr::Response response = send(settings, request, job.local ? kLocalJobBudgetMs : kJobBudgetMs, &job.canceled,
            [&](std::string_view chunk) {
                const auto previous = stream.text().size();
                const bool thinking = stream.thinking();
                stream.feed(chunk);
                if (previous == stream.text().size() && thinking == stream.thinking())
                    return;
                bool tell = false;
                {
                    const std::lock_guard lock(job.mutex);
                    // That the model began to think is said at once: it is
                    // what the row waits for, perhaps for seconds.
                    const bool began = stream.thinking() && !job.thinking;
                    // StreamReader only appends. Copy just this chunk's new answer bytes.
                    job.sofar.append(stream.text(), previous);
                    job.thinking = stream.thinking();
                    job.busy = false;
                    ++job.version;
                    tell = began || Clock::now() - told >= 250ms;
                }
                job.changed.notify_all();
                if (tell) {
                    told = Clock::now();
                    refresh(); // the launcher asks again now
                }
            }, 1000, busy);
        logRequest(settings, started, response);
        if (job.canceled)
            return;
        Outcome outcome = conclude(q, settings, response, &stream, job.text, job.target, zh, settingsLinks);
        addDictionaryRow(outcome, q, settings, zh, job.dictionary);
        {
            const std::lock_guard lock(job.mutex);
            job.outcome = std::move(outcome);
            job.done = true;
            job.finished = Clock::now();
            ++job.version;
        }
        job.changed.notify_all();
        refresh();
    }

    // ---- 测试连接 (GitHub #495) ----------------------------------------------------------
    // A key, an address and a model typed in, and nothing said whether they
    // work until something was translated: the card has a line and a button
    // (winshun/status). The test sends one word to the service chosen, as a
    // translation is sent, and the line says how it went.

    std::vector<std::pair<std::string, std::string>> testButton(bool zh) const
    {
        return {{"test", zh ? "测试连接" : "Test connection"}};
    }

    // Nothing tested yet for these settings. Nothing to test yet (no
    // service chosen, its key missing): what is missing, and a button to the
    // page where the key is got (free for a free service). With a model of
    // the local models' ready, it says they translate meanwhile (or could,
    // no service chosen), and a button makes them the service.
    void publishUntried(const tr::Settings& s)
    {
        publishUntried(s, unset(s) ? localModels(s.localModels) : wsplugin::LocalModels {});
    }
    void publishUntried(const tr::Settings& s, const wsplugin::LocalModels& local)
    {
        using Buttons = std::vector<std::pair<std::string, std::string>>;
        const bool zh = chinese();
        if (unset(s)) {
            const bool localReady = !local.chat.empty();
            m_cardLocal = localReady ? 1 : 0;
            const bool keyButton = statusLinks() && s.provider != "none" && !tr::keyPage(s).empty();
            Buttons buttons;
            if (keyButton)
                buttons.push_back({"key", zh ? "获取密钥" : "Get a key"});
            if (localReady)
                buttons.push_back({"uselocal", s.provider == "none" ? (zh ? "用本地模型" : "Use local model") : (zh ? "就用本地模型" : "Keep local model")});
            status(localReady ? tr::localReadyStatus(s, zh, keyButton) : tr::setupStatus(s, zh, keyButton), -1,
                localReady && s.provider != "none" ? "ok" : "idle", buttons);
            return;
        }
        m_cardLocal = -1;
        winshun::Query q;
        q.text = kTestWord;
        if (gate(q, s, zh))
            status({});
        else
            status(zh ? "填好后可以测试一下能不能连上" : "Test whether the service can be reached", -1, "idle", testButton(zh));
    }

    void stopTest()
    {
        m_testCanceled = true;
        if (m_tester.joinable())
            m_tester.join();
    }

    void stopDictionaryWorker()
    {
        m_dictionaryCanceled = true;
        if (m_dictionaryWorker.joinable())
            m_dictionaryWorker.join();
    }

    void startTest()
    {
        stopTest();
        m_testCanceled = false;
        const tr::Settings s = tr::settingsFrom(settings());
        const bool zh = chinese();
        const bool settingsLinks = links();
        // The local models not ready: their card is a click away (Win顺 0.57.0
        // opens another plugin's card from a card's button: statusCards).
        const bool localCard = s.provider == "local" && statusCards();
        status(zh ? "正在测试连接…" : "Testing the connection…", -1, "busy");
        m_tester = std::thread([this, s, zh, settingsLinks, localCard] {
            winshun::Query q;
            q.text = kTestWord;
            q.source = "command";
            Outcome outcome;
            const auto started = Clock::now();
            if (auto early = gate(q, s, zh)) {
                outcome.items = std::move(*early);
            } else {
                const std::string target = tr::targetOf(q.text, s.target);
                const tr::Request request = tr::buildRequest(s, q.text, target);
                const tr::Response response = send(s, request, s.provider == "local" ? kLocalJobBudgetMs : kCommandBudgetMs, &m_testCanceled);
                logRequest(s, started, response);
                if (m_testCanceled)
                    return;
                outcome = conclude(q, s, response, nullptr, q.text, target, zh, settingsLinks);
            }
            if (m_testCanceled)
                return;
            if (outcome.cacheable) { // a translation came
                char seconds[32];
                std::snprintf(seconds, sizeof seconds, "%.1f", std::chrono::duration<double>(Clock::now() - started).count());
                status(zh ? std::string("连接正常，用时 ") + seconds + " 秒，可以翻译了" : std::string("Reached in ") + seconds + " s: ready to translate",
                    -1, "ok", testButton(zh));
                return;
            }
            // The row a translation would have shown: what is wrong, and what to do.
            // A local model's trouble says what to do on its own card: the
            // row's "Enter opens…" is no button's to say.
            std::string why = outcome.items.empty() ? std::string(zh ? "没有回答" : "No answer") : outcome.items.front().title;
            if (!outcome.items.empty() && !outcome.items.front().subtitle.empty() && !(localCard && outcome.items.front().id == "setup"))
                why += (zh ? "：" : ": ") + outcome.items.front().subtitle;
            auto buttons = testButton(zh);
            if (localCard)
                buttons.push_back({"localmodel", zh ? "打开本地模型" : "Open Local models"});
            status((zh ? "没有连上 · " : "Not reached · ") + tr::cut(why, 160), -1, "error", buttons);
        });
    }

    static constexpr const char* kTestWord = "hello";
    std::mutex m_localMutex; // localModels
    wsplugin::LocalModels m_local;
    std::string m_localEndpoint;
    Clock::time_point m_localAsked {};
    std::atomic_int m_cardLocal = -1; // the card's line says the local models can translate (1), cannot (0), says nothing of them (-1)
    std::string m_service; // serviceOf the settings last seen
    bool m_keyButton = false; // the card can open the key page (statusLinks): the rows say to use it
    std::thread m_tester;
    std::atomic_bool m_testCanceled = false;
    std::thread m_dictionaryWorker;
    std::atomic_bool m_dictionaryCanceled = false;
    std::atomic_bool m_dictionaryBusy = false;
    std::mutex m_downloadMutex; // m_download
    Download m_download;
    std::thread m_worker;
    std::atomic_bool m_canceled = false;
    long long m_queryId = 0;
    std::mutex m_commandMutex;
    std::vector<std::shared_ptr<CommandRun>> m_commandRuns;
    std::mutex m_cacheMutex;
    std::unordered_map<std::string, CachedTranslation> m_commandCache;
    std::deque<std::string> m_cacheOrder;
    std::mutex m_jobMutex;
    std::shared_ptr<Job> m_job;
    std::mutex m_serviceMutex; // service limits and capabilities
    std::map<std::string, tr::BatchGate> m_batchGates;
    std::set<std::string> m_noStream; // endpoints/models that only accepted a regular completion
    std::set<std::string> m_plainOnly; // the addresses and models that refused the fields that turn thinking off (send)
};

} // namespace

int main()
{
    return Translate().serve();
}
