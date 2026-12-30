#pragma once

// The plugin system's face to the launcher (the plugin design, §2): on the
// GUI thread, like McpServer. A query goes in with its id; items come back
// as signals, and only for the newest query. Behind it: the catalog, the
// runner that starts plugin processes with the user's normal rights, a
// JSON-RPC session per resident plugin, zero-code commands done in place,
// debouncing of once plugins, timeouts, restarts with backoff (1, 5, 30 s;
// three crashes in five minutes and the plugin is off), idle exits, and a
// cap on resident processes.

#include "Catalog.h"
#include "Items.h"
#include "JsonRpc.h"
#include "McpTools.h"
#include "RepeatFilter.h"
#include "Runner.h"
#include "SearchTypes.h"

#include <QHash>
#include <QCache>
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace ws::plugin {

// What answers a plugin's winshun/tool: the MCP tools (ToolHost) in the
// app; a fake in tests; nothing in wsbench.
struct ToolBridge {
    std::function<void(std::uint64_t callId, const QString& client, const QString& tool, const QJsonObject& arguments,
        std::function<void(mcp::ToolResult)> done)>
        call;
    std::function<void(std::uint64_t callId)> cancel;
    std::function<mcp::ToolHost::Known(const QString& tool)> known;
};
ToolBridge toolBridge(mcp::ToolHost* host);

// A strict plugin's data folder: a low integrity label (inherited by what is
// made in it), the only place of the user's such a plugin may write to.
// labelLow also works where the user lacks WRITE_OWNER (an unelevated copy's
// folder on a second disk): it grants the user, the folder's owner, full
// control first.
bool labelLow(const QString& path);
bool isLabelledLow(const QString& path); // an inherited low (or lower) label

inline constexpr int kToolFailed = -32002; // winshun/tool: the tool ran and failed (message says how)

class Host : public QObject {
    Q_OBJECT

public:
    struct Options {
        QString userPluginDir; // %LOCALAPPDATA%\WinShun\plugins
        QString bundledPluginDir; // <install dir>\plugins; may be empty
        QString profileDir; // shared components stay with the profile when plugins move
        QString dataRoot; // where <id>.data folders go; empty: userPluginDir
        QString logPath; // plugins.log; empty: no file
        QString runnerExe; // WinShunPluginHost.exe
        // Win顺's own folder, told to plugins as WS_APP_DIR: where its Qt is,
        // for a plugin built on it (winshun.capture, GitHub #138). Empty: the runner's.
        QString appDir;
        QString locale = QStringLiteral("zh");
        QString theme = QStringLiteral("light");
        QJsonObject appearance; // setAppearance's `look`
        QString version; // of Win顺
        int maxResident = 8;
        // The `elevated` permission: whether Win顺 counts as elevated
        // (empty: its token says; tests play one).
        std::optional<bool> elevatedHost;
        // Sampled when dispatching an action, including after a cold start.
        // An empty callback means the launcher state is unknown.
        std::function<bool()> launcherVisible;
    };

    explicit Host(Options options, QObject* parent = nullptr);
    ~Host() override; // shutdown()

    Catalog& catalog() noexcept { return m_catalog; }
    const Options& options() const noexcept { return m_options; }
    void setToolBridge(ToolBridge bridge) { m_bridge = std::move(bridge); }
    // The interface's language and theme changed: for the plugins started
    // from now on (the ones running keep what they were told). `look`, for
    // the plugins with windows of their own (initialize's appearance): the
    // language and Win顺's 外观 settings (themeSetting, corners, uiSize,
    // transparency, renderer); the running ones with the `ui` permission
    // hear appearance when it changes.
    void setAppearance(const QString& locale, const QString& theme, const QJsonObject& look = {});

    // Win顺's tools for plugins alone, not the AI's (the screenshot plugin,
    // GitHub #138: a picture into the clipboard history, the launcher with a
    // text), answered by the app: held to the manifest's permission as the
    // others are (onToolCall); `run` learns who asks and its data folder.
    struct AppTool {
        QString name;
        Permission permission;
        std::function<void(const QString& pluginId, const QString& dataDir, const QJsonObject& arguments,
            std::function<void(mcp::ToolResult)> done)>
            run;
    };
    void setAppTools(std::vector<AppTool> tools) { m_appTools = std::move(tools); }
    // Whether the host currently holds a visible host-rendered UI window for
    // `id` (PluginUiManager): keeps the resident process from idle exit,
    // eviction and background quiet updates while the user is using it.
    void setHasHostWindow(std::function<bool(const QString&)> query) { m_hasHostWindow = std::move(query); }
    bool hasHostWindow(const QString& id) const;
    // Whether `id` has any window on screen: one the host renders for it, or
    // one its own process drew (the JSON window, the models window). A plugin
    // the user is looking at is in use: asking it to shut down would close
    // what is being edited. Keeps it from idle exit and eviction.
    void setOwnWindowQuery(std::function<bool(quint32 pid)> query) { m_ownWindowQuery = std::move(query); }
    bool hasWindow(const QString& id) const;
    // Records an explicit user interaction with `id` (action, settings button,
    // tray menu, hotkey, status button, host UI interaction), used to gate
    // foreground activation of host-rendered plugin windows.
    void noteUserTrigger(const QString& id);
    bool userRecentlyTriggered(const QString& id, qint64 withinMs = 15000) const;

    // What Win顺 asks of a resident plugin besides queries, for what its
    // manifest declares (trayMenu, pictures, settingsWindow): only
    // while it runs and is ready, else false (and `reply` at once, failed).
    // `reply` once, on this thread: failed for an error, the plugin gone or
    // no answer within its timeoutMs. `foreground`: for what the user just
    // chose, the plugin may bring a window of its own to the front.
    using Reply = std::function<void(bool ok, const QJsonValue& result)>;
    using SettingsReply = std::function<void(bool ok, const QString& error)>;
    bool request(const QString& id, const QString& method, const QJsonObject& params, Reply reply, bool foreground = false);
    bool requestSettings(const QString& id, SettingsReply reply);
    bool notify(const QString& id, const QString& method, const QJsonObject& params, bool foreground = false);
    // For async tool updates: never send an earlier caller's data to a restarted plugin.
    std::function<void(const QJsonObject&)> notifier(const QString& id, const QString& method);
    // A plugin's data folder (<id>.data, WS_DATA_DIR), as it is told to it;
    // not made here.
    QString dataDir(const QString& id) const;

    // From the settings (stage 2 wires the INI): which plugins are on,
    // keywords the user changed, the [WebSearch] keywords, each plugin's
    // settings (resident ones hear settingsChanged).
    void setEnabled(const QString& id, bool on);
    void setKeywordOverrides(const QHash<QString, QStringList>& overrides) { m_catalog.setKeywordOverrides(overrides); }
    void setWebKeywords(const QList<std::pair<QString, QString>>& keywords) { m_catalog.setWebKeywords(keywords); }
    void setFavoriteKeywords(const QList<std::pair<QString, QString>>& keywords) { m_catalog.setFavoriteKeywords(keywords); }
    void setBuiltinKeywords(const QList<std::pair<QString, QString>>& keywords) { m_catalog.setBuiltinKeywords(keywords); }
    void setPluginSettings(const QString& id, const QJsonObject& settings);
    QJsonObject pluginSettings(const QString& id) const; // the manifest's defaults under the user's values

    // A query: true when some plugin took it (queryTaken() for each, then
    // results() and the rest follow for `queryId`). Every earlier query is
    // cancelled. Plugins only answer in 全部.
    bool query(const QString& text, Scope scope, std::uint64_t queryId, const QJsonObject& filters = {});
    void cancel(std::uint64_t queryId);
    void cancelAll();
    // An action on an item (one with no declarative open/copy, or any
    // other the launcher wants the plugin to do): actionDone() follows.
    // `item`: as the plugin gave it (itemToJson), sent back as it came.
    void action(std::uint64_t requestId, const QString& pluginId, const QString& commandId, const QString& actionId,
        const Item& item, const QString& text);
    // `files`: a `files` trigger chosen on the result menu (Catalog::
    // fileCommands; GitHub #113): the action "files" with these paths, no
    // item (resident: params trigger "files" and files; once: WS_TRIGGER and
    // WS_FILES).
    void action(std::uint64_t requestId, const QString& pluginId, const QString& commandId, const QString& actionId,
        const QJsonObject& item, const QString& text, const QStringList& files = {});
    // A command asked from outside the launcher (an AI's tool call through
    // AiBridge, the plugin design §6.2): one query, answered by `reply`
    // once, on this thread. Unlike query(), it cancels nothing of the
    // launcher's and is cancelled by none of its keys; a plugin not running
    // is started and the call waits for its initialize. The call's id, for
    // cancelCommand().
    using CommandReply = std::function<void(bool ok, const ws::plugin::Items& items, const QString& error)>;
    // A resident command may also send replacement snapshots before its single final reply.
    using CommandPartial = std::function<void(const Items&)>;
    std::uint64_t callCommand(const QString& pluginId, const QString& commandId, const QString& text, int limit, CommandReply reply,
        CommandPartial partial = {});
    void cancelCommand(std::uint64_t callId); // the reply is not given
    void preload(); // starts the resident plugins that want starting early (eager)
    void shutdown(bool grace = true); // on exit: shutdown requests, two seconds (not without grace), then everything ends
    // Ends a plugin's processes (before its folder is replaced or removed):
    // the resident one is asked to shut down, once ones are ended. It comes
    // back when next asked for. stateChanged() follows as they go.
    void stop(const QString& id);
    // The settings page's "重新加载": its process ends and, if it was
    // running, starts again; the catalog reads its folder again.
    void reload(const QString& id);
    // Developer mode (the plugin design, §5.3): a script changing under a
    // plugin's folder restarts its resident process (reloaded() tells), and
    // every line to and from the plugins is traced().
    void setDeveloperMode(bool on);
    // Options::maxResident changed by the user (GitHub #252): counts from the
    // next resident start on; nothing running is stopped for it.
    void setMaxResident(int limit);
    bool developerMode() const noexcept { return m_developerMode; }

    // winshun/status (GitHub #458): how a resident plugin's long work stands
    // (an index being built), for its card in the settings: a line, how far
    // along, and a button or two. Gone when its process is.
    struct Report {
        struct Action {
            QString id;
            QString title;
            friend bool operator==(const Action&, const Action&) = default;
        };
        QString text; // one line, kReportText characters at most
        QString tone; // ok | busy | idle | warn | error (the card's tones)
        double progress = -1; // 0…1; below 0: no bar
        QList<Action> actions; // kReportActions at most
        struct ChoiceAction {
            QString key;
            QString value;
            Action button;
            friend bool operator==(const ChoiceAction&, const ChoiceAction&) = default;
        };
        std::optional<ChoiceAction> choiceAction; // beside this choice while it has this value
        int badge = 0; // pending items, e.g. the clipboard sync inbox
        friend bool operator==(const Report&, const Report&) = default;
    };
    static constexpr qsizetype kReportText = 200;
    static constexpr qsizetype kReportActions = 2;
    // What a winshun/status says; nullopt: nothing to show (no text).
    static std::optional<Report> reportFrom(const QJsonObject& params);

    struct State {
        enum class Status { Off, Ready, Starting, Running, Backoff, Crashed, Unusable };
        Status status = Status::Off;
        quint32 pid = 0;
        int crashes = 0; // within the last five minutes
        int timeouts = 0; // in a row, of the resident process
        QString error; // Unusable (manifest, missing program) or the last crash
        bool startFailed = false; // that last failure: its process would not start (Windows refused), not a crash
        bool elevated = false; // its resident process runs as administrator (the elevated runner)
        std::optional<Report> report; // what its resident process says of itself (winshun/status), while it runs
    };
    State state(const QString& id) const;
    // Its resident process is up and doing nothing for anyone: no query,
    // action, settings, request or AI call waiting on it, and not saying it
    // is busy (winshun/status "busy"). Whether it shows a window is not
    // looked at here. False when it is not running.
    bool quiet(const QString& id) const;
    // Whether a window of the plugin's own process is on screen, by pid.
    bool ownWindowUp(quint32 pid) const;
    // A click on one of its report's buttons (the card's 暂停): the action
    // `actionId` with "trigger": "status", no command and no item. Only what
    // the report on show offers, and only while the process runs; a `notify`
    // among the effects is the footer's (notice()), an `open` of an http or
    // https address is statusLink()'s (a key's page: capability statusLinks,
    // 0.54.0), a `setQuery` statusQuery()'s (查看备份, GitHub #502: the
    // same capability), an `open` of "winshun:settings/plugin/<id>"
    // statusCard()'s and a `copy` statusCopy()'s (0.57.0: statusCards,
    // statusCopy); the rest are dropped.
    void statusAction(const QString& pluginId, const QString& actionId);
    Runner::TokenSource tokenSource() const { return m_runner ? m_runner->tokenSource() : Runner::TokenSource::None; }
    QJsonObject runnerFacts() const { return m_runner ? m_runner->facts() : QJsonObject(); }
    bool runnerReady() const { return m_runner && m_runner->isReady(); }

    // The `elevated` permission: while Win顺 runs as administrator, a
    // plugin that asks for it runs so too, from its own folder, on the
    // second runner (with Win顺's token); the others with the user's normal
    // rights, as when Win顺 is not elevated.
    bool hostElevated() const noexcept { return m_hostElevated; }
    bool runsElevated(const QString& id) const;
    static constexpr std::uint64_t kElevatedInstances = std::uint64_t {1} << 48; // the elevated runner's first instance

    // Tests: the backoff delays multiplied by this (1 = the real ones).
    void setBackoffScale(double scale) { m_backoffScale = scale; }
    // Tests: how long a crash counts (five minutes).
    void setCrashWindow(std::chrono::milliseconds window) { m_crashWindow = window; }
    // Tests: whether Windows is ending the session (else SM_SHUTTINGDOWN says).
    void setSessionEnding(std::function<bool()> ending) { m_sessionEnding = std::move(ending); }
    // Tests: requests still waiting for a reply in the resident session.
    int pendingRequestsForTests(const QString& id) const;
    static int backoffDelayMs(int step); // 1000, 5000, 30000, 30000 …
    // What a refused start (error 5) says, by the runner's cause
    // ("permissions", "imageRule", "deleting", "blocked"); empty for any other cause.
    static QString refusedStartText(const QString& cause, const QString& program);
    static constexpr int kToastGapMs = 2000;
    // A final answer's `rerun` (seconds): the same query is sent again then,
    // while it is still the launcher's (no new key, not hidden), its rows
    // merged in place. Within these bounds.
    static constexpr double kRerunMin = 0.5;
    static constexpr double kRerunMax = 60;
    // A resident plugin's winshun/refresh (what the launcher shows changed by
    // itself, GitHub #113): while its `rerun` is armed, the query is sent again
    // now, though not sooner than this after the last one went out (a plugin
    // saying it again and again gets one query, not a storm).
    static constexpr int kRefreshGapMs = 100;

signals:
    // A plugin is answering `queryId` (zero-code: at once, within query()).
    void queryTaken(std::uint64_t queryId, const QString& pluginId);
    // Items for `queryId` from one command. `partial`: more follow (a
    // query/partial); `replace`: these replace what came before for this
    // query, else they are appended.
    void results(std::uint64_t queryId, const QString& pluginId, const QString& commandId, const ws::plugin::Items& items,
        bool partial, bool replace);
    void queryFinished(std::uint64_t queryId, const QString& pluginId); // the final answer came (results() just before it)
    void queryFailed(std::uint64_t queryId, const QString& pluginId, const QString& why); // timed out, crashed, errored
    void progress(std::uint64_t queryId, const QString& pluginId, const QString& text);
    void notice(const QString& pluginId, const QString& text); // winshun/notify: for the footer
    // A status button's `open` of an http or https address (statusAction):
    // the user clicked it, so it is opened as a row's link would be.
    void statusLink(const QString& pluginId, const QString& url);
    // A status button's `setQuery`: the launcher shown with those words (its
    // own list, the plugin's keyword first), as a notification's click shows it.
    void statusQuery(const QString& pluginId, const QString& text);
    // A status button's `open` of another plugin's card,
    // "winshun:settings/plugin/<id>" (capability statusCards): that card in
    // the settings, or the plugin's entry in the library when it is not
    // installed (翻译's 打开本地模型).
    void statusCard(const QString& pluginId, const QString& cardId);
    // A status button's `copy` (capability statusCopy): the text on the
    // clipboard (本地模型's 复制接口地址).
    void statusCopy(const QString& pluginId, const QString& text);
    // winshun/hotkeys: the shortcuts a plugin registers itself; empty when it
    // says so, or its process ended. `commands`: Session::Handlers::hotkeys.
    void hotkeysChanged(const QString& pluginId, const QStringList& keys, const QHash<QString, QString>& commands);
    void settingsUpdateRequested(const QString& pluginId, const QJsonObject& settings);
    // winshun/status: state(pluginId).report is another (or gone). Not a
    // stateChanged(): it comes every second while an index is built.
    void reportChanged(const QString& pluginId);
    // winshun/notify with "toast" from a plugin with the "notifications"
    // permission: a system notification. At most one per plugin every
    // kToastGapMs (a newer one waiting replaces the one before it); the
    // title begins with the plugin's name ("局域网传输：…"; one the user put
    // in "插件「…」：…", its id when the name shows nothing: ToastPolicy),
    // title and text cut to 63 and 200 characters, without the characters
    // that do not show or turn words around; no text, the title is the text. `click`: the effects of a click, only those
    // that cannot surprise, one of each (toastClick: its own list, a local
    // file or folder, a copy with clipboard:write; empty: nothing to do),
    // carried out while the plugin is on, as an action's are.
    void toastRequested(
        const QString& pluginId, const QString& title, const QString& text, const ws::plugin::Effects& click, bool silent);
    // `pluginId`: whose action it was, so the launcher carries out a
    // plugin-supplied `open` effect only while that plugin is on, whatever asked.
    void actionDone(std::uint64_t requestId, const QString& pluginId, const ws::plugin::Effects& effects, bool ok, const QString& error);
    void processStarted(const QString& pluginId, quint32 pid);
    void systemSwitchesChanged(const QString& pluginId, const QStringList& ids);
    void processExited(const QString& pluginId, quint32 code);
    void restartScheduled(const QString& pluginId, int delayMs); // the real delay
    void disabledAfterCrashes(const QString& pluginId);
    void stateChanged(const QString& pluginId);
    void placeholderSettingsChanged(const QString& pluginId);
    void logged(const QString& line); // what went to plugins.log
    // Developer mode: one line of traffic. `direction`: "→" (to the plugin),
    // "←" (from it), "stderr", or "·" (an event: started, exited, timed
    // out); `summary` is the method or id in a few words, `detail` the whole
    // line (passwords among the settings replaced by dots); `elapsedMs` the
    // time from a request to this, its response, else -1.
    void traced(const QString& pluginId, const QString& direction, const QString& summary, const QString& detail, int elapsedMs);
    void reloaded(const QString& pluginId); // developer mode: its scripts changed and it was restarted

private:
    struct Plugin;
    struct Pending;
    struct OnceRun;
    struct CommandCall;
    enum class RunKind { Query, Action };

    Plugin& plugin(const QString& id);
    const Entry* entry(const QString& id) const;
    bool ensureRunner();
    void onRunnerExited();
    bool ensureElevatedRunner();
    void connectRunner(Runner* runner);
    void onElevatedRunnerExited();
    void runnerGone(bool elevated); // its instances have exited
    Runner* runnerFor(std::uint64_t instance) const;
    void stopInstance(std::uint64_t instance);
    void sendInstance(std::uint64_t instance, const QByteArray& line);
    std::uint64_t launchSpec(const Runner::Spec& spec); // on the runner the spec asks for
    void onStarted(std::uint64_t instance, quint32 pid);
    void onFailed(std::uint64_t instance, const QString& stage, quint32 error, const QString& cause, const QString& program);
    void onLine(std::uint64_t instance, const QByteArray& line);
    void onInstanceExited(std::uint64_t instance, quint32 code, const QStringList& stderrTail, bool overlong);

    // Resident plugins.
    void startResident(Plugin& p);
    bool hasQueuedWork(const Plugin& p) const;
    void sendSettings(Plugin& p);
    void finishSettingsRequest(Plugin& p, std::uint64_t requestId, bool ok, const QString& error);
    void failSettings(Plugin& p, const QString& error);
    void sendOrHold(Plugin& p, const Pending& q); // now, or once the process is ready
    void sendQuery(Plugin& p, const Pending& q);
    void onQueryReply(const QString& id, std::uint64_t queryId, const jsonrpc::Message& response);
    void onQueryTimeout(const QString& id);
    void stopResident(Plugin& p, bool restartAfter);
    static QString disabledReason(const Plugin& p);
    bool sessionEnding() const; // Windows shuts down, restarts or signs out
    void crashed(Plugin& p, const QString& why);
    void evictIfCrowded(const QString& starting);
    void dropInflight(Plugin& p, bool tellPlugin);
    void stopRerun(Plugin& p);
    void onRefresh(const QString& id);
    void onStatus(const QString& id, const QJsonObject& params);
    void onToolCall(const QString& id, const QJsonValue& requestId, const QString& tool, const QJsonObject& arguments);
    void onToast(const QString& id, const QString& title, const QString& text, const QJsonArray& click, bool silent);
    void showToast(Plugin& p);
    bool opensOwnList(const QString& id, const QString& query) const; // a toast click's setQuery (ToastPolicy)
    // What a plugin sends for the search box, with the user's keyword where it
    // wrote one its manifest declares (Catalog::inUsersKeywords).
    Items inUsersKeywords(const QString& id, Items items) const;
    Effects inUsersKeywords(const QString& id, Effects effects) const;

    // Once plugins.
    void launchOnce(Plugin& p, const Pending& q);
    void finishOnce(Plugin& p, std::uint64_t instance, quint32 code, const QStringList& stderrTail, bool overlong);

    // Command calls (callCommand).
    void sendCommand(Plugin& p, CommandCall& call);
    void finishCommand(std::uint64_t callId, bool ok, const Items& items, const QString& error);
    void flushCommandCalls(Plugin& p); // the plugin is ready: the calls that waited for it go
    void failCommandCalls(const QString& pluginId, const QString& why); // empty id: every plugin's

    Runner::Spec specFor(Plugin& p, const Entry& e, RunKind kind, const Pending* q, QString* error);
    QString dataDirFor(const Entry& e);
    QString cacheKey(const QString& pluginId, const Pending& query) const;
    std::optional<Items> cached(const QString& key);
    void remember(const QString& pluginId, const Pending& query, const QueryResult& result);
    void log(const QString& line);
    void writeLogLine(const QString& line);
    void flushLogRepeats(const std::vector<ws::diagnostics::RepeatFilter::Repeat>& repeats);
    void touch(Plugin& p);
    // Developer mode's trace of a line (see traced()); `line` is a JSON-RPC
    // message or anything else.
    void trace(Plugin& p, const QString& direction, const QByteArray& line);
    void traceEvent(const QString& id, const QString& text);
    QString redact(const QString& id, QString text) const; // passwords among the plugin's settings replaced

    Options m_options;
    Catalog m_catalog;
    ToolBridge m_bridge;
    std::vector<AppTool> m_appTools;
    std::function<bool(const QString&)> m_hasHostWindow;
    std::function<bool(quint32 pid)> m_ownWindowQuery;
    std::unique_ptr<Runner> m_runner;
    std::unique_ptr<Runner> m_elevatedRunner; // made when a plugin first starts elevated
    bool m_hostElevated = false;
    int m_runnerRestarts = 0;
    QTimer m_runnerBackoff;
    QTimer m_preload; // coalesces catalog/configuration changes before starting eager plugins
    std::map<QString, std::unique_ptr<Plugin>> m_plugins;
    std::map<std::uint64_t, QString> m_owners; // instance -> plugin
    QHash<QString, QJsonObject> m_settings;
    struct CachedResult {
        Items items;
        QDeadlineTimer expires;
    };
    QCache<QString, CachedResult> m_cache {2048}; // 2 MiB of serialized query/results, LRU
    std::uint64_t m_nextToolCall = 1;
    std::map<std::uint64_t, std::unique_ptr<CommandCall>> m_commandCalls;
    std::uint64_t m_nextCommandCall = std::uint64_t {1} << 40; // apart from the launcher's query ids
    double m_backoffScale = 1;
    std::chrono::milliseconds m_crashWindow = std::chrono::minutes(5); // three crashes in it: off
    std::function<bool()> m_sessionEnding; // tests' (setSessionEnding); empty: Windows'
    bool m_shuttingDown = false;
    bool m_developerMode = false;
    ws::diagnostics::RepeatFilter m_logRepeats;
};

} // namespace ws::plugin
