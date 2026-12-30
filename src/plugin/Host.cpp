#include "Host.h"


#include "Programs.h"
#include "Session.h"
#include "ToastPolicy.h"
#include "ZeroCode.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUrl>

#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::plugin {

namespace {

constexpr int kCrashesToDisable = 3; // in m_crashWindow
constexpr int kSessionEndPollMs = 2000; // while Windows ends the session: looked at again then (crashed())
constexpr int kTimeoutsToRestart = 3; // a resident plugin that misses three in a row is hung
constexpr int kShutdownGraceMs = 2000;
constexpr qint64 kLogRotateBytes = 1 << 20;
constexpr qsizetype kMaxOutputBytes = 16 << 20; // cumulative stdout of one once process

// An exit code as it is looked up: Windows' status codes in hex
// (0xC0000142, not 3221225794), a program's own (3) as a number.
QString exitCodeText(quint32 code)
{
    return code >= 0x40000000u ? u"0x"_s + QString::number(code, 16).toUpper() : QString::number(code);
}

// "：目录名称无效。": what Windows says of a start error, in the user's
// language, so a report says more than a number. Empty when it has nothing.
QString systemErrorText(quint32 error)
{
    wchar_t* buffer = nullptr;
    const DWORD length = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0,
        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    QString text = length ? QString::fromWCharArray(buffer, static_cast<qsizetype>(length)).trimmed() : QString();
    ::LocalFree(buffer);
    while (text.endsWith(u'。') || text.endsWith(u'.'))
        text.chop(1);
    return text.isEmpty() ? QString() : u"：%1"_s.arg(text);
}

const char* kindName(Match::Kind kind)
{
    switch (kind) {
    case Match::Kind::Keyword: return "keyword";
    case Match::Kind::Regex: return "regex";
    case Match::Kind::Push: return "push";
    case Match::Kind::Content: return "content";
    }
    return "keyword";
}

// `text` cut to `most` characters with "…", never inside a surrogate pair.
QString capped(QString text, qsizetype most)
{
    text = text.trimmed();
    if (text.size() <= most)
        return text;
    qsizetype cut = most - 1;
    if (cut > 0 && text.at(cut - 1).isHighSurrogate())
        --cut;
    return text.left(cut) + u'…';
}

// Which permission a tool of Win顺's needs (the plugin design, §6.3).
std::optional<Permission> permissionFor(const QString& tool)
{
    if (tool == u"search_files" || tool == u"search_content" || tool == u"recent_files" || tool == u"list_folder"
        || tool == u"get_file_info" || tool == u"list_files")
        return Permission::WinshunSearch;
    if (tool == u"open_item" || tool == u"show_in_folder")
        return Permission::WinshunOpen;
    if (tool == u"clipboard_history" || tool == u"clipboard_get")
        return Permission::ClipboardRead;
    if (tool == u"read_file_text" || tool == u"list_documents")
        return Permission::WinshunContent;
    if (tool == u"index_status")
        return std::nullopt;
    if (tool == u"backup_export" || tool == u"backup_restore")
        return Permission::WinshunBackup;
    return Permission::WinshunHistory; // unknown names: the strictest, and the bridge says "unknown" anyway
}

// Why a plugin that is not enabled() does nothing: off, or a newer version
// waiting for the user's OK on more permissions (Catalog::setConfirmed).
QString offText(const Catalog& catalog, const QString& id)
{
    return catalog.awaitingConsent(id).isEmpty() ? u"插件已停用"_s : u"插件的新版本要更多权限，要先在设置里同意"_s;
}

} // namespace

bool isLabelledLow(const QString& path)
{
    std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PACL sacl = nullptr;
    if (::GetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr,
                                &sacl, &descriptor)
        != ERROR_SUCCESS)
        return false;
    bool low = false;
    for (DWORD i = 0; sacl && i < sacl->AceCount && !low; ++i) {
        void* ace = nullptr;
        if (!::GetAce(sacl, i, &ace) || static_cast<ACE_HEADER*>(ace)->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            continue;
        const auto* label = static_cast<SYSTEM_MANDATORY_LABEL_ACE*>(ace);
        const PSID sid = const_cast<DWORD*>(&label->SidStart);
        const DWORD rid = *::GetSidSubAuthority(sid, *::GetSidSubAuthorityCount(sid) - 1);
        constexpr BYTE kInherits = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
        low = rid <= SECURITY_MANDATORY_LOW_RID && (label->Header.AceFlags & kInherits) == kInherits;
    }
    ::LocalFree(descriptor);
    return low;
}

namespace {

// Full control on `path` (and what is in it) for the user this runs as. A
// folder made by an unelevated process on a drive with Windows' default
// root ACL (Authenticated Users: Modify, as on a second disk) is the user's
// own, but the user lacks WRITE_OWNER on it, which a label needs; as its
// owner the user may still change its DACL (implicit WRITE_DAC).
bool grantSelfFullControl(const std::wstring& path)
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD size = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<std::byte> buffer(size);
    const bool haveUser = size && ::GetTokenInformation(token, TokenUser, buffer.data(), size, &size);
    ::CloseHandle(token);
    if (!haveUser)
        return false;
    const PSID user = reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;

    std::wstring native = path;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PACL dacl = nullptr;
    if (::GetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
                                &descriptor)
        != ERROR_SUCCESS)
        return false;
    EXPLICIT_ACCESS_W access {};
    access.grfAccessPermissions = FILE_ALL_ACCESS;
    access.grfAccessMode = GRANT_ACCESS;
    access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    access.Trustee.ptstrName = static_cast<LPWSTR>(user);
    PACL updated = nullptr;
    bool ok = ::SetEntriesInAclW(1, &access, dacl, &updated) == ERROR_SUCCESS;
    if (ok)
        ok = ::SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, updated, nullptr)
            == ERROR_SUCCESS;
    ::LocalFree(updated);
    ::LocalFree(descriptor);
    return ok;
}

} // namespace

bool labelLow(const QString& path)
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"S:(ML;OICI;NW;;;LW)", SDDL_REVISION_1, &descriptor, nullptr))
        return false;
    PACL sacl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    bool ok = ::GetSecurityDescriptorSacl(descriptor, &present, &sacl, &defaulted) && present;
    if (ok) {
        std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        const auto label = [&] {
            return ::SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr,
                                           sacl);
        };
        DWORD result = label();
        if (result == ERROR_ACCESS_DENIED && grantSelfFullControl(native))
            result = label();
        ok = result == ERROR_SUCCESS;
    }
    ::LocalFree(descriptor);
    return ok;
}

ToolBridge toolBridge(mcp::ToolHost* host)
{
    ToolBridge bridge;
    if (!host)
        return bridge;
    bridge.call = [host](std::uint64_t callId, const QString& client, const QString& tool, const QJsonObject& arguments,
                      std::function<void(mcp::ToolResult)> done) { host->call(callId, client, tool, arguments, std::move(done)); };
    bridge.cancel = [host](std::uint64_t callId) { host->cancel(callId); };
    bridge.known = [host](const QString& tool) { return host->known(tool); };
    return bridge;
}

// A query a plugin is to answer: what Catalog::match found, kept by value
// (the catalog may rescan meanwhile).
struct Host::Pending {
    std::uint64_t queryId = 0;
    QString commandId;
    Match::Kind kind = Match::Kind::Keyword;
    QString keyword;
    QString text;
    QString raw;
    QJsonObject filters;
    QStringList captures;
    int limit = kMaxItems;
    // Actions (once plugins start a process for them too).
    std::uint64_t requestId = 0;
    QString actionId;
    QJsonObject item;
    QStringList files; // a `files` trigger's action: the paths chosen
    std::uint64_t commandCall = 0; // a callCommand() query: its answer goes to the call, not the signals
};

struct Host::OnceRun {
    RunKind kind = RunKind::Query;
    std::uint64_t queryId = 0; // Query
    std::uint64_t requestId = 0; // Action
    std::uint64_t commandCall = 0; // Query for callCommand(): the call's id
    QString commandId;
    QByteArray output; // its stdout so far
    QTimer timer; // the query's timeout
    bool discarded = false; // superseded: whatever it says is dropped
    quint32 pid = 0;
    Pending query; // Query: what it was started for (a `rerun` starts it again)
};

// A command asked from outside the launcher (callCommand): one query with
// a timer of its own, waiting for the plugin to start if it must.
struct Host::CommandCall {
    std::uint64_t id = 0;
    QString pluginId;
    QString commandId;
    QString text;
    int limit = kMaxItems;
    CommandReply reply;
    CommandPartial partial;
    QTimer timer;
    std::uint64_t rpcId = 0; // resident: the query request, once sent
    bool waitingForStart = false; // resident: sent when initialize is answered
};

struct Host::Plugin {
    QString id;
    enum class Phase { Stopped, Starting, Ready, ShuttingDown, Backoff };
    Phase phase = Phase::Stopped;
    std::uint64_t instance = 0; // the resident process
    quint32 pid = 0;
    std::unique_ptr<Session> session;
    // The look its initialize carried, until it is answered (setAppearance).
    QJsonObject initAppearance;
    QString initTheme;
    bool restartAfterStop = false; // a shutdown we asked for, to start again (hung)
    QString error;
    // The resident query in flight, and the one waiting for the process.
    struct Inflight {
        std::uint64_t queryId = 0;
        QString commandId;
        std::uint64_t requestId = 0;
    };
    std::optional<Inflight> inflight;
    QTimer queryTimer;
    std::optional<Pending> pending;
    std::vector<SettingsReply> settingsPending;
    std::map<std::uint64_t, std::vector<SettingsReply>> settingsInFlight;
    int timeouts = 0;
    std::map<std::uint64_t, std::uint64_t> actions; // our request id -> JSON-RPC id (resident)
    std::map<std::uint64_t, std::uint64_t> toolCalls; // the bridge's call id -> nothing (to cancel)
    // Once plugins, and resident ones with a debounceMs.
    QTimer debounce;
    std::optional<Pending> waiting;
    std::map<std::uint64_t, std::unique_ptr<OnceRun>> runs; // instance -> run
    // Crashes and rest.
    QList<qint64> crashTimes;
    int backoffStep = 0;
    QTimer backoff;
    bool disabledByCrashes = false;
    bool startFailed = false; // the last failure was a start Windows refused (State::startFailed)
    QTimer idle;
    qint64 lastUsed = 0;
    // Developer mode's trace: when each request of ours went out, by its
    // JSON-RPC id, for the time to its response.
    std::map<std::uint64_t, qint64> sentAt;
    bool restartWhenGone = false; // reload(): start again once the process has left
    // A final answer's `rerun`: the query, sent again when `rerun` fires
    // while it is still the launcher's (cancel, cancelAll and the process
    // leaving forget it).
    std::optional<Pending> lastQuery;
    QTimer rerun;
    std::uint64_t rerunQuery = 0; // the query whose answer asked for `rerun`, every rerunMs
    int rerunMs = 0;
    // winshun/refresh while that query was in flight: its answer may predate
    // the change, so it is asked again right after that answer (onRefresh).
    bool refreshAfterReply = false;
    QElapsedTimer lastQuerySent; // for kRefreshGapMs
    // Toasts: one shown every kToastGapMs at most; the newest of those that
    // came meanwhile waits for `toastGap`.
    struct Toast {
        QString title;
        QString text;
        QJsonArray click;
        bool silent = false;
    };
    std::optional<Toast> toastWaiting;
    QTimer toastGap;
    QElapsedTimer lastToast; // monotonic: a clock set back must not hold toasts back
    bool toastRefusedLogged = false;
    bool elevated = false; // the resident process is the elevated runner's
    bool inProcess = false; // it runs inside the runner (pid: the runner's)
    std::optional<Host::Report> report; // winshun/status: how its work stands, while the process runs
    QElapsedTimer lastUserTrigger; // monotonic: last explicit user interaction for foreground gating
};

static bool processElevated()
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation {};
    DWORD size = 0;
    const bool elevated = ::GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) && elevation.TokenIsElevated;
    ::CloseHandle(token);
    return elevated;
}

Host::Host(Options options, QObject* parent)
    : QObject(parent)
    , m_options(std::move(options))
    , m_catalog(m_options.userPluginDir, m_options.bundledPluginDir)
{
    qRegisterMetaType<Items>();
    qRegisterMetaType<Effects>();
    if (m_options.dataRoot.isEmpty())
        m_options.dataRoot = m_options.userPluginDir;
    m_hostElevated = m_options.elevatedHost.value_or(processElevated());
    m_preload.setSingleShot(true);
    connect(&m_preload, &QTimer::timeout, this, &Host::preload);
    m_runnerBackoff.setSingleShot(true);
    connect(&m_runnerBackoff, &QTimer::timeout, this, [this] {
        // Start it again only for someone who needs it: the next query does.
        for (auto& [id, p] : m_plugins) {
            if (hasQueuedWork(*p) || p->waiting)
                ensureRunner();
        }
        preload(); // eager listeners also need recovery without another query
    });
    connect(&m_catalog, &Catalog::changed, this, [this] {
        m_cache.clear(); // manifests, commands, permissions or enabled state changed
        // A plugin that changed or went: its process is stale.
        for (auto& [id, p] : m_plugins) {
            const Entry* e = m_catalog.find(id);
            if (!e || !e->manifest || !m_catalog.enabled(id)) {
                stop(id); // once processes and queued work must stop as well
            }
            emit stateChanged(id);
        }
        // Apply all settings and permission changes before initialize is sent.
        // Eager plugins provide hotkeys and listeners even without a query.
        if (!m_shuttingDown)
            m_preload.start(0);
    });
    connect(&m_catalog, &Catalog::scriptsChanged, this, [this](const QStringList& ids) {
        if (!m_developerMode)
            return;
        for (const QString& id : ids) {
            const Entry* e = entry(id);
            if (!e || !m_catalog.enabled(id) || !e->manifest->resident())
                continue;
            Plugin& p = plugin(id);
            const bool running = p.phase == Plugin::Phase::Starting || p.phase == Plugin::Phase::Ready;
            log(u"%1: 脚本改了，重新加载"_s.arg(id));
            if (running) {
                p.restartWhenGone = true;
                stopResident(p, false);
            }
            emit reloaded(id);
        }
    });
    m_catalog.scan();
}

void Host::setDeveloperMode(bool on)
{
    if (m_developerMode == on)
        return;
    m_developerMode = on;
    log(on ? u"开发者模式：开"_s : u"开发者模式：关"_s);
}

void Host::stop(const QString& id)
{
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end())
        return;
    Plugin& p = *it->second;
    p.restartWhenGone = false;
    const auto pending = p.pending;
    const auto waiting = p.waiting;
    const auto inflight = p.inflight;
    p.pending.reset();
    p.waiting.reset();
    stopRerun(p);
    p.debounce.stop();
    p.backoff.stop();
    if (p.phase == Plugin::Phase::Backoff) {
        p.phase = Plugin::Phase::Stopped;
        emit stateChanged(id);
    }
    for (auto& [instance, run] : p.runs) {
        if (!run->discarded) {
            run->discarded = true;
            run->timer.stop();
            if (run->commandCall)
                finishCommand(run->commandCall, false, {}, u"插件已停止"_s);
            else if (run->kind == RunKind::Query)
                emit queryFailed(run->queryId, id, u"插件已停止"_s);
            else
                emit actionDone(run->requestId, id, {}, false, u"插件已停止"_s);
            stopInstance(instance);
        }
    }
    stopResident(p, false);
    failSettings(p, u"插件已停止"_s);
    QSet<std::uint64_t> failed;
    const auto failQuery = [&](std::uint64_t queryId) {
        if (!failed.contains(queryId)) {
            failed.insert(queryId);
            emit queryFailed(queryId, id, u"插件已停止"_s);
        }
    };
    if (pending && !pending->commandCall)
        failQuery(pending->queryId);
    if (waiting && !waiting->commandCall)
        failQuery(waiting->queryId);
    if (inflight)
        failQuery(inflight->queryId);
    failCommandCalls(id, u"插件已停止"_s);
}

void Host::reload(const QString& id)
{
    bool shouldStart = false;
    if (const auto it = m_plugins.find(id); it != m_plugins.end()) {
        Plugin& p = *it->second;
        const bool running = p.phase == Plugin::Phase::Starting || p.phase == Plugin::Phase::Ready;
        shouldStart = running || p.phase == Plugin::Phase::Backoff || p.disabledByCrashes;
        p.disabledByCrashes = false;
        p.startFailed = false;
        p.crashTimes.clear();
        p.backoffStep = 0;
        p.error.clear();
        stop(id);
        p.restartWhenGone = running;
    }
    log(u"%1: 重新加载"_s.arg(id));
    m_catalog.scan();
    if (!m_shuttingDown && m_catalog.enabled(id)) {
        if (const Entry* e = entry(id); e && e->manifest->resident()) {
            const bool eager = e->manifest->runtime->start == StartWhen::Eager;
            if (shouldStart || eager) {
                Plugin& p = plugin(id);
                if (p.phase == Plugin::Phase::Stopped)
                    startResident(p);
                else if (p.phase == Plugin::Phase::ShuttingDown)
                    p.restartWhenGone = true;
            }
        }
    }
    emit stateChanged(id);
}

// Passwords among a plugin's settings, wherever they appear in a line
// (initialize, settingsChanged, WS_SETTINGS): never in a log or a trace.
QString Host::redact(const QString& id, QString text) const
{
    const Entry* e = entry(id);
    if (!e)
        return text;
    const QJsonObject settings = pluginSettings(id);
    for (const Setting& s : e->manifest->settings) {
        if (s.type != u"password")
            continue;
        const QString value = settings.value(s.key).toString();
        if (value.size() >= 1)
            text.replace(value, u"••••••"_s);
    }
    return text;
}

void Host::trace(Plugin& p, const QString& direction, const QByteArray& line)
{
    if (!m_developerMode)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QString summary;
    int elapsed = -1;
    const QJsonDocument document = QJsonDocument::fromJson(line);
    if (document.isObject()) {
        const QJsonObject o = document.object();
        const QString method = o.value(u"method"_s).toString();
        const QJsonValue id = o.value(u"id"_s);
        if (!method.isEmpty())
            summary = method + (id.isUndefined() ? QString() : u" #%1"_s.arg(id.toVariant().toString()));
        else if (o.contains(u"error"_s))
            summary = u"error #%1"_s.arg(id.toVariant().toString());
        else
            summary = u"result #%1"_s.arg(id.toVariant().toString());
        if (id.isDouble() && direction == u"→" && !method.isEmpty())
            p.sentAt[static_cast<std::uint64_t>(id.toDouble())] = now;
        else if (id.isDouble() && direction == u"←" && method.isEmpty()) {
            if (const auto it = p.sentAt.find(static_cast<std::uint64_t>(id.toDouble())); it != p.sentAt.end()) {
                elapsed = static_cast<int>(now - it->second);
                p.sentAt.erase(it);
            }
        }
    } else
        summary = QString::fromUtf8(line.left(60));
    emit traced(p.id, direction, redact(p.id, summary), redact(p.id, QString::fromUtf8(line)), elapsed);
}

void Host::traceEvent(const QString& id, const QString& text)
{
    if (m_developerMode)
        emit traced(id, u"·"_s, text, text, -1);
}

Host::~Host()
{
    shutdown();
}

int Host::backoffDelayMs(int step)
{
    static constexpr int kDelays[] = {1000, 5000, 30000};
    return kDelays[std::clamp(step, 0, 2)];
}

Host::Plugin& Host::plugin(const QString& id)
{
    auto it = m_plugins.find(id);
    if (it == m_plugins.end()) {
        auto p = std::make_unique<Plugin>();
        p->id = id;
        p->queryTimer.setSingleShot(true);
        p->debounce.setSingleShot(true);
        p->backoff.setSingleShot(true);
        p->idle.setSingleShot(true);
        p->rerun.setSingleShot(true);
        p->toastGap.setSingleShot(true);
        Plugin* raw = p.get();
        connect(&raw->queryTimer, &QTimer::timeout, this, [this, id] { onQueryTimeout(id); });
        connect(&raw->rerun, &QTimer::timeout, this, [this, raw] {
            // Still the launcher's (cancel() and cancelAll() forget it), and
            // nothing else asked meanwhile: the same query again.
            if (raw->lastQuery && raw->phase == Plugin::Phase::Ready && raw->session && !raw->inflight) {
                const Pending q = *raw->lastQuery;
                sendQuery(*raw, q);
            }
        });
        connect(&raw->toastGap, &QTimer::timeout, this, [this, raw] { showToast(*raw); });
        connect(&raw->debounce, &QTimer::timeout, this, [this, raw] {
            if (raw->waiting) {
                const Pending q = *raw->waiting;
                raw->waiting.reset();
                const Entry* e = entry(raw->id);
                if (e && e->manifest && e->manifest->resident())
                    sendOrHold(*raw, q);
                else
                    launchOnce(*raw, q);
            }
        });
        connect(&raw->backoff, &QTimer::timeout, this, [this, raw] {
            if (raw->phase != Plugin::Phase::Backoff)
                return;
            if (sessionEnding()) { // nothing starts while Windows ends the session (crashed())
                raw->backoff.start(static_cast<int>(kSessionEndPollMs * m_backoffScale));
                return;
            }
            raw->phase = Plugin::Phase::Stopped;
            const Entry* e = entry(raw->id);
            const bool eager = e && e->manifest && e->manifest->runtime && e->manifest->runtime->start == StartWhen::Eager;
            const bool called = std::any_of(m_commandCalls.begin(), m_commandCalls.end(),
                [raw](const auto& call) { return call.second->pluginId == raw->id && call.second->waitingForStart; });
            if (hasQueuedWork(*raw) || eager || called)
                startResident(*raw);
            emit stateChanged(raw->id);
        });
        connect(&raw->idle, &QTimer::timeout, this, [this, raw] {
            if (raw->phase == Plugin::Phase::Ready && !raw->inflight && raw->actions.empty()
                && (!raw->session || raw->session->pending() == 0) && !hasWindow(raw->id)) {
                log(u"%1: 空闲，退出"_s.arg(raw->id));
                stopResident(*raw, false);
            } else if (raw->phase == Plugin::Phase::Ready)
                touch(*raw);
        });
        it = m_plugins.emplace(id, std::move(p)).first;
    }
    return *it->second;
}

const Entry* Host::entry(const QString& id) const
{
    const Entry* e = m_catalog.find(id);
    return e && e->manifest ? e : nullptr;
}

void Host::writeLogLine(const QString& line)
{
    const QString stamped = QDateTime::currentDateTime().toString(u"yyyy-MM-dd HH:mm:ss.zzz "_s) + line;
    emit logged(stamped);
    if (m_options.logPath.isEmpty())
        return;
    if (QFileInfo(m_options.logPath).size() > kLogRotateBytes) {
        QFile::remove(m_options.logPath + u".1"_s);
        QFile::rename(m_options.logPath, m_options.logPath + u".1"_s);
    }
    QFile file(m_options.logPath);
    if (file.open(QIODevice::Append | QIODevice::Text))
        file.write((stamped + u'\n').toUtf8());
}

void Host::flushLogRepeats(const std::vector<ws::diagnostics::RepeatFilter::Repeat>& repeats)
{
    for (const auto& repeat : repeats) {
        const double seconds
            = static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(repeat.span).count()) / 1000.0;
        writeLogLine(
            repeat.message + u" [%1 more times in %2 s, not written]"_s.arg(repeat.times).arg(seconds, 0, 'f', 1));
    }
}

void Host::log(const QString& line)
{
    // Collapse stderr/log floods from a misbehaving plugin so it cannot peg
    // the host thread or churn plugins.log through endless 1 MB rotations.
    const auto verdict = m_logRepeats.check(line, QtInfoMsg, std::chrono::steady_clock::now());
    flushLogRepeats(verdict.repeats);
    if (verdict.write)
        writeLogLine(line);
}

void Host::setEnabled(const QString& id, bool on)
{
    if (on) {
        Plugin& p = plugin(id);
        p.disabledByCrashes = false;
        p.startFailed = false;
        p.crashTimes.clear();
        p.backoffStep = 0;
        p.error.clear();
        const Entry* e = entry(id);
        if (p.phase == Plugin::Phase::ShuttingDown && e && e->manifest && e->manifest->resident()
            && e->manifest->runtime->start == StartWhen::Eager)
            p.restartWhenGone = true; // re-enabled before its old shutdown response arrived
    }
    m_catalog.setEnabled(id, on);
    emit stateChanged(id);
}

QJsonObject Host::pluginSettings(const QString& id) const
{
    QJsonObject settings;
    if (const Entry* e = entry(id)) {
        for (const Setting& s : e->manifest->settings) {
            if (!s.defaultValue.isUndefined())
                settings.insert(s.key, s.defaultValue);
        }
    }
    const QJsonObject user = m_settings.value(id);
    for (auto it = user.begin(); it != user.end(); ++it)
        settings.insert(it.key(), it.value());
    return settings;
}

void Host::setAppearance(const QString& locale, const QString& theme, const QJsonObject& look)
{
    if (locale != m_options.locale)
        m_cache.clear();
    m_options.locale = locale;
    // The theme in use too: with "system" the settings stay the same when
    // Windows turns dark.
    const bool same = look == m_options.appearance && theme == m_options.theme;
    m_options.theme = theme;
    if (same)
        return;
    m_options.appearance = look;
    QJsonObject sent = look;
    sent.insert(u"theme"_s, theme);
    for (const auto& [id, p] : m_plugins) {
        const Entry* e = entry(id);
        if (p->phase == Plugin::Phase::Ready && p->session && e && e->manifest->permissions.has(Permission::Ui))
            p->session->notify(u"appearance"_s, sent);
    }
}

bool Host::request(const QString& id, const QString& method, const QJsonObject& params, Reply reply, bool foreground)
{
    const auto it = m_plugins.find(id);
    Plugin* p = it == m_plugins.end() ? nullptr : it->second.get();
    const Entry* e = entry(id);
    if (!p || p->phase != Plugin::Phase::Ready || !p->session || !e || !e->manifest->runtime) {
        if (reply)
            reply(false, {});
        return false;
    }
    touch(*p);
    if (foreground) {
        p->lastUserTrigger.restart();
        if (p->pid)
            ::AllowSetForegroundWindow(p->pid);
    }
    // Answered or timed out, whichever is first; the other finds it taken.
    auto pending = std::make_shared<Reply>(std::move(reply));
    const std::uint64_t instance = p->instance;
    const std::uint64_t requestId = p->session->request(method, params, [pending](const jsonrpc::Message& response) {
        if (Reply done = std::exchange(*pending, {}))
            done(!response.failed, response.result);
    });
    QTimer::singleShot(e->manifest->runtime->timeoutMs, this, [this, id, method, instance, requestId, pending] {
        Reply done = std::exchange(*pending, {});
        const auto at = m_plugins.find(id);
        if (at != m_plugins.end() && at->second->instance == instance && at->second->session)
            at->second->session->forget(requestId);
        if (!done)
            return;
        log(u"%1: %2 没有及时回答"_s.arg(id, method));
        done(false, {});
    });
    return true;
}

bool Host::requestSettings(const QString& id, SettingsReply reply)
{
    const Entry* e = m_catalog.find(id);
    QString error;
    if (m_shuttingDown)
        error = u"Win顺 正在退出"_s;
    else if (!e)
        error = u"插件不存在"_s;
    else if (!e->manifest)
        error = e->error.isEmpty() ? u"插件不可用"_s : e->error;
    else if (!e->manifest->settingsWindow)
        error = u"插件没有设置窗口"_s;
    else if (!m_catalog.enabled(id))
        error = offText(m_catalog, id);
    if (!error.isEmpty()) {
        if (reply)
            reply(false, error);
        return false;
    }
    Plugin& p = plugin(id);
    if (p.disabledByCrashes) {
        if (reply)
            reply(false, disabledReason(p));
        return false;
    }
    p.settingsPending.push_back(std::move(reply));
    if (p.phase == Plugin::Phase::Ready && p.session)
        sendSettings(p);
    else if (p.phase == Plugin::Phase::Stopped)
        startResident(p);
    return true;
}

bool Host::notify(const QString& id, const QString& method, const QJsonObject& params, bool foreground)
{
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end() || it->second->phase != Plugin::Phase::Ready || !it->second->session)
        return false;
    touch(*it->second);
    if (foreground) {
        it->second->lastUserTrigger.restart();
        if (it->second->pid)
            ::AllowSetForegroundWindow(it->second->pid);
    }
    it->second->session->notify(method, params);
    return true;
}

std::function<void(const QJsonObject&)> Host::notifier(const QString& id, const QString& method)
{
    return [this, id, method, instance = plugin(id).instance](const QJsonObject& params) {
        const auto it = m_plugins.find(id);
        if (it != m_plugins.end() && it->second->instance == instance && m_catalog.enabled(id))
            notify(id, method, params);
    };
}

bool Host::hasQueuedWork(const Plugin& p) const
{
    return p.pending.has_value() || !p.settingsPending.empty();
}

int Host::pendingRequestsForTests(const QString& id) const
{
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end() || !it->second->session)
        return 0;
    return it->second->session->pending();
}

void Host::sendSettings(Plugin& p)
{
    if (p.settingsPending.empty() || p.phase != Plugin::Phase::Ready || !p.session)
        return;
    const Entry* e = entry(p.id);
    if (!e || !e->manifest->settingsWindow) {
        failSettings(p, u"插件没有设置窗口"_s);
        return;
    }
    const int timeoutMs = e->manifest->runtime->timeoutMs;
    auto replies = std::exchange(p.settingsPending, {});
    touch(p);
    p.lastUserTrigger.restart();
    if (p.pid)
        ::AllowSetForegroundWindow(p.pid);
    const std::uint64_t instance = p.instance;
    const std::uint64_t requestId = p.session->request(u"showSettings"_s, {}, [this, &p](const jsonrpc::Message& response) {
        const QString error = response.failed ? response.error.value(u"message"_s).toString() : QString();
        finishSettingsRequest(p, static_cast<std::uint64_t>(response.id.toDouble()), !response.failed, error);
    });
    p.settingsInFlight.emplace(requestId, std::move(replies));
    QTimer::singleShot(timeoutMs, this, [this, &p, instance, requestId] {
        if (p.instance != instance || !p.settingsInFlight.contains(requestId))
            return;
        p.session->forget(requestId);
        log(u"%1: showSettings 没有及时回答"_s.arg(p.id));
        finishSettingsRequest(p, requestId, false, u"设置请求超时"_s);
    });
}

void Host::finishSettingsRequest(Plugin& p, std::uint64_t requestId, bool ok, const QString& error)
{
    auto request = p.settingsInFlight.extract(requestId);
    if (request.empty())
        return;
    touch(p);
    for (auto& reply : request.mapped()) {
        if (reply)
            reply(ok, error);
    }
}

void Host::failSettings(Plugin& p, const QString& error)
{
    std::vector<SettingsReply> replies = std::exchange(p.settingsPending, {});
    auto inFlight = std::exchange(p.settingsInFlight, {});
    for (auto& [requestId, waiting] : inFlight) {
        if (p.session)
            p.session->forget(requestId);
        std::move(waiting.begin(), waiting.end(), std::back_inserter(replies));
    }
    for (auto& reply : replies) {
        if (reply)
            reply(false, error);
    }
}

void Host::setPluginSettings(const QString& id, const QJsonObject& settings)
{
    if (const auto have = m_settings.constFind(id); have != m_settings.constEnd() && *have == settings)
        return; // nothing new to tell
    m_cache.clear(); // cached translations and other answers used the old settings
    m_settings[id] = settings;
    m_catalog.setPluginSettings(id, settings); // the result menu's `if` entries follow the switches
    const auto it = m_plugins.find(id);
    if (it != m_plugins.end() && it->second->phase == Plugin::Phase::Ready && it->second->session)
        it->second->session->notify(u"settingsChanged"_s, {{u"settings"_s, pluginSettings(id)}});
    if (const Entry* e = entry(id); e && e->manifest && e->manifest->searchPlaceholder)
        emit placeholderSettingsChanged(id);
}

QString Host::dataDir(const QString& id) const
{
    return QDir::toNativeSeparators(QDir(m_options.dataRoot).filePath(id + u".data"_s));
}

QString Host::dataDirFor(const Entry& e)
{
    const QString dir = QDir::toNativeSeparators(QDir(m_options.dataRoot).filePath(e.id + u".data"_s));
    const bool made = !QFileInfo::exists(dir) && QDir().mkpath(dir);
    // An existing folder too: one a failed label left behind (before labelLow
    // could grant itself the right) would stay unwritable for good.
    if (e.manifest->runtime && e.manifest->runtime->sandbox == SandboxLevel::Strict && (made || !isLabelledLow(dir))
        && !labelLow(dir))
        log(u"%1: 无法给 %2 打低完整性标签"_s.arg(e.id, dir));
    return dir;
}

QString Host::cacheKey(const QString& pluginId, const Pending& q) const
{
    const QJsonObject key {{u"plugin"_s, pluginId}, {u"command"_s, q.commandId}, {u"kind"_s, int(q.kind)},
        {u"keyword"_s, q.keyword}, {u"text"_s, q.text}, {u"raw"_s, q.raw}, {u"filters"_s, q.filters},
        {u"captures"_s, QJsonArray::fromStringList(q.captures)}, {u"limit"_s, q.limit}};
    return QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact));
}

std::optional<Items> Host::cached(const QString& key)
{
    const CachedResult* result = m_cache.object(key);
    if (!result)
        return std::nullopt;
    if (result->expires.hasExpired()) {
        m_cache.remove(key);
        return std::nullopt;
    }
    return result->items;
}

void Host::remember(const QString& pluginId, const Pending& query, const QueryResult& result)
{
    if (result.rerun > 0)
        return; // live lists must reach the plugin on every rerun
    const Entry* e = entry(pluginId);
    const Command* command = e ? e->manifest->command(query.commandId) : nullptr;
    const int seconds = std::clamp(result.cacheSeconds > 0 ? result.cacheSeconds : command ? command->cacheSeconds : 0, 0, 86400);
    if (seconds == 0)
        return;
    const QString key = cacheKey(pluginId, query);
    QJsonArray items;
    for (const Item& item : result.items)
        items.append(itemToJson(item));
    const qsizetype bytes = key.size() * 2 + QJsonDocument(items).toJson(QJsonDocument::Compact).size();
    const int cost = static_cast<int>((bytes + 1023) / 1024);
    if (cost > m_cache.maxCost())
        return;
    m_cache.insert(key, new CachedResult {result.items, QDeadlineTimer(std::chrono::seconds(seconds))}, std::max(1, cost));
}

void Host::touch(Plugin& p)
{
    p.lastUsed = QDateTime::currentMSecsSinceEpoch();
    const Entry* e = entry(p.id);
    if (e && e->manifest->runtime && e->manifest->runtime->idleExitSec > 0 && p.phase == Plugin::Phase::Ready)
        p.idle.start(e->manifest->runtime->idleExitSec * 1000);
}

// ---- the runner ---------------------------------------------------------------

static QString runnerTokenSummary(const QJsonObject& facts)
{
    QStringList parts;
    if (const QJsonValue integrity = facts.value(u"integrity"_s); integrity.isDouble())
        parts << u"完整性 %1"_s.arg(static_cast<quint32>(integrity.toDouble()));
    if (const QString admins = facts.value(u"admins"_s).toString(); !admins.isEmpty())
        parts << u"管理员组 %1"_s.arg(admins);
    if (facts.contains(u"elevated"_s))
        parts << (facts.value(u"elevated"_s).toBool() ? u"提权"_s : u"未提权"_s);
    return parts.isEmpty() ? QString() : u"，"_s + parts.join(u"，"_s);
}

bool Host::ensureRunner()
{
    if (m_runner && m_runner->running())
        return true;
    if (m_runnerBackoff.isActive())
        return false;
    if (!m_runner) {
        m_runner = std::make_unique<Runner>(m_options.runnerExe, this);
        connect(m_runner.get(), &Runner::ready, this, [this] {
            m_runnerRestarts = 0;
            log(u"runner 就绪（pid %1，令牌来源 %2%3）"_s.arg(m_runner->pid())
                    .arg(static_cast<int>(m_runner->tokenSource()))
                    .arg(runnerTokenSummary(m_runner->facts())));
            // Back after a crash: whatever waited for it goes on now.
            for (auto& [id, p] : m_plugins) {
                const Entry* e = entry(id);
                if (!e || !m_catalog.enabled(id) || p->disabledByCrashes)
                    continue;
                if (p->waiting && !p->debounce.isActive())
                    p->debounce.start(0);
                const bool eager = e->manifest->resident() && e->manifest->runtime->start == StartWhen::Eager;
                if (p->phase == Plugin::Phase::Stopped && (hasQueuedWork(*p) || eager))
                    startResident(*p);
            }
        });
        connect(m_runner.get(), &Runner::exited, this, &Host::onRunnerExited);
        connectRunner(m_runner.get());
    }
    QString error;
    if (!m_runner->start(&error)) {
        log(u"runner 启动失败：%1"_s.arg(error));
        const int delay = backoffDelayMs(m_runnerRestarts++);
        m_runnerBackoff.start(static_cast<int>(delay * m_backoffScale));
        for (auto& [id, p] : m_plugins)
            failSettings(*p, u"启动失败：%1"_s.arg(error));
        return false;
    }
    return true;
}

void Host::connectRunner(Runner* runner)
{
    // Each runner speaks only for the instances it started: the one with
    // the user's normal rights (its pipe is theirs to reach) must not pass
    // for the elevated runner's plugins, nor the other way round.
    const auto ours = [this, runner](std::uint64_t instance) {
        if (runnerFor(instance) == runner)
            return true;
        log(u"runner 发来了不属于它的实例 %1，不理"_s.arg(instance));
        return false;
    };
    connect(runner, &Runner::started, this, [this, ours](std::uint64_t instance, quint32 pid) {
        if (ours(instance))
            onStarted(instance, pid);
    });
    connect(runner, &Runner::failed, this,
        [this, ours](std::uint64_t instance, const QString& stage, quint32 error, const QString& cause, const QString& program) {
            if (ours(instance))
                onFailed(instance, stage, error, cause, program);
    });
    connect(runner, &Runner::line, this, [this, ours](std::uint64_t instance, const QByteArray& line) {
        if (ours(instance))
            onLine(instance, line);
    });
    connect(runner, &Runner::stderrLine, this, [this, ours](std::uint64_t instance, const QString& text) {
        if (!ours(instance))
            return;
        const auto it = m_owners.find(instance);
        const QString id = it == m_owners.end() ? u"?"_s : it->second;
        log(u"%1 stderr: %2"_s.arg(id, text));
        if (m_developerMode && it != m_owners.end())
            emit traced(id, u"stderr"_s, redact(id, text.left(60)), redact(id, text), -1);
    });
    connect(runner, &Runner::instanceExited, this,
        [this, ours](std::uint64_t instance, quint32 code, const QStringList& stderrTail, bool overlong) {
            if (ours(instance))
                onInstanceExited(instance, code, stderrTail, overlong);
        });
    connect(runner, &Runner::logged, this, [this](const QString& text) { log(u"runner: "_s + text); });
}

// The second runner: Win顺's own token, for the plugins that follow it as
// administrator (`elevated`). Made at the first such start; its requests
// wait in it until it has said hello. Not started: the caller runs the
// plugin on the first runner, with the user's normal rights.
bool Host::ensureElevatedRunner()
{
    if (m_elevatedRunner && m_elevatedRunner->running())
        return true;
    if (!m_elevatedRunner) {
        m_elevatedRunner = std::make_unique<Runner>(m_options.runnerExe, true, kElevatedInstances, this);
        connect(m_elevatedRunner.get(), &Runner::ready, this, [this] {
            log(u"管理员 runner 就绪（pid %1，令牌来源 %2%3）"_s.arg(m_elevatedRunner->pid())
                    .arg(static_cast<int>(m_elevatedRunner->tokenSource()))
                    .arg(runnerTokenSummary(m_elevatedRunner->facts())));
        });
        connect(m_elevatedRunner.get(), &Runner::exited, this, &Host::onElevatedRunnerExited);
        connectRunner(m_elevatedRunner.get());
    }
    QString error;
    if (!m_elevatedRunner->start(&error)) {
        log(u"管理员 runner 启动失败：%1"_s.arg(error));
        return false;
    }
    return true;
}

Runner* Host::runnerFor(std::uint64_t instance) const
{
    return instance >= kElevatedInstances ? m_elevatedRunner.get() : m_runner.get();
}

void Host::stopInstance(std::uint64_t instance)
{
    if (Runner* runner = runnerFor(instance))
        runner->stop(instance);
}

void Host::sendInstance(std::uint64_t instance, const QByteArray& line)
{
    if (Runner* runner = runnerFor(instance))
        runner->send(instance, line);
}

std::uint64_t Host::launchSpec(const Runner::Spec& spec)
{
    // specFor made sure of the elevated runner (else the spec is not elevated).
    if (spec.elevated && m_elevatedRunner)
        return m_elevatedRunner->launch(spec);
    return m_runner->launch(spec);
}

void Host::onRunnerExited()
{
    if (m_shuttingDown)
        return;
    log(u"runner 退出了"_s);
    // Reuse the normal exit path: release hotkeys, fail session requests,
    // cancel tools and stop timers before scheduling recovery. Start the
    // runner backoff first so callbacks cannot restart it during cleanup.
    const int delay = backoffDelayMs(m_runnerRestarts++);
    m_runnerBackoff.start(static_cast<int>(delay * m_backoffScale));
    runnerGone(false);
}

void Host::onElevatedRunnerExited()
{
    if (m_shuttingDown)
        return;
    // Its plugins exit as crashed ones do: each restarts after its own
    // backoff, which starts this runner again.
    log(u"管理员 runner 退出了"_s);
    runnerGone(true);
}

void Host::runnerGone(bool elevated)
{
    std::vector<std::uint64_t> instances;
    for (const auto& [instance, id] : m_owners) {
        if ((instance >= kElevatedInstances) == elevated)
            instances.push_back(instance);
    }
    for (const std::uint64_t instance : instances)
        onInstanceExited(instance, ERROR_BROKEN_PIPE, {}, false);
    if (!elevated)
        failCommandCalls({}, u"插件进程退出了"_s);
}

// ---- elevated plugins ---------------------------------------------------------

bool Host::runsElevated(const QString& id) const
{
    const Entry* e = m_catalog.find(id);
    return m_hostElevated && e && e->manifest && e->manifest->permissions.has(Permission::Elevated);
}

// ---- queries ------------------------------------------------------------------

bool Host::query(const QString& text, Scope scope, std::uint64_t queryId, const QJsonObject& filters)
{
    cancelAll();
    if (scope != Scope::All && scope != Scope::Content)
        return false;
    std::vector<Match> matches = scope == Scope::All ? m_catalog.match(text) : std::vector<Match> {};
    // A keyword takes the list, unless it is an instant command's typed
    // alone: the word is searched for too (Match::alone).
    const bool keyword = std::ranges::any_of(
        matches, [](const Match& match) { return match.kind == Match::Kind::Keyword && !match.alone; });
    if (!keyword && (scope == Scope::Content || filters.value(u"contentEnabled"_s).toBool())) {
        auto providers = m_catalog.contentMatches(filters.value(u"contentWords"_s).toString(text));
        matches.insert(matches.end(), providers.begin(), providers.end());
    }
    bool any = false;
    QSet<QString> dispatched;
    for (const Match& m : matches) {
        if (m.command->zeroCode()) {
            emit queryTaken(queryId, m.entry->id);
            const Items items = inUsersKeywords(m.entry->id, runZeroCode(*m.command, m.text, m_options.locale));
            emit results(queryId, m.entry->id, m.command->id, items, false, true);
            emit queryFinished(queryId, m.entry->id);
            any = true;
            continue;
        }
        // A process has one launcher query slot. Prefer the keyword, then
        // the first regex/push, rather than silently replacing its query.
        if (dispatched.contains(m.entry->id))
            continue;
        dispatched.insert(m.entry->id);
        Plugin& p = plugin(m.entry->id);
        if (p.disabledByCrashes)
            continue;
        emit queryTaken(queryId, m.entry->id);
        Pending q;
        q.queryId = queryId;
        q.commandId = m.command->id;
        q.kind = m.kind;
        q.keyword = m.keyword;
        q.text = m.text;
        q.raw = text;
        q.filters = filters;
        q.captures = m.captures;
        q.limit = m.kind == Match::Kind::Push ? m.maxItems : kMaxItems;
        any = true;
        if (const auto answer = cached(cacheKey(p.id, q))) {
            emit results(queryId, p.id, q.commandId, inUsersKeywords(p.id, *answer), false, true);
            emit queryFinished(queryId, p.id);
            continue;
        }
        if (m.entry->manifest->resident()) {
            if (const int debounce = m.entry->manifest->runtime->debounceMs; debounce > 0) {
                // Asked only once typing pauses (翻译 goes online, and pays,
                // for every query); the process starts meanwhile.
                p.waiting = q;
                p.debounce.start(debounce);
                if (p.phase == Plugin::Phase::Stopped)
                    startResident(p);
            } else {
                sendOrHold(p, q);
            }
        } else {
            const int debounce = m.entry->manifest->runtime->debounceMs;
            p.waiting = q;
            p.debounce.start(debounce);
        }
    }
    return any;
}

void Host::dropInflight(Plugin& p, bool tellPlugin)
{
    if (!p.inflight)
        return;
    if (tellPlugin && p.session)
        p.session->notify(u"cancel"_s, {{u"queryId"_s, static_cast<double>(p.inflight->queryId)}});
    if (p.session)
        p.session->forget(p.inflight->requestId);
    p.inflight.reset();
    p.queryTimer.stop();
    p.refreshAfterReply = false;
}

void Host::stopRerun(Plugin& p)
{
    p.rerun.stop();
    p.lastQuery.reset();
    p.refreshAfterReply = false;
}

// winshun/refresh: the rows the launcher shows changed by themselves (传: a
// request came). Only a list still shown whose last answer asked for
// `rerun`, as the rerun timer would send it; else nothing.
void Host::onRefresh(const QString& id)
{
    m_cache.clear();
    Plugin& p = plugin(id);
    if (p.phase != Plugin::Phase::Ready || !p.session || !p.lastQuery)
        return;
    if (p.inflight) {
        // Its answer may be from before the change (a key typed just then,
        // or the first query): onQueryReply asks again if it wants `rerun`.
        if (p.inflight->queryId == p.lastQuery->queryId)
            p.refreshAfterReply = true;
        return;
    }
    if (p.rerunMs <= 0 || p.rerunQuery != p.lastQuery->queryId || !p.rerun.isActive())
        return;
    const qint64 since = p.lastQuerySent.isValid() ? p.lastQuerySent.elapsed() : kRefreshGapMs;
    const int wait = static_cast<int>(std::max<qint64>(0, kRefreshGapMs - since));
    if (p.rerun.remainingTime() > wait) // a burst of them: the first one decides
        p.rerun.start(wait);
}

std::optional<Host::Report> Host::reportFrom(const QJsonObject& params)
{
    Report report;
    report.badge = std::clamp(params.value(u"badge"_s).toInt(), 0, 99);
    report.text = params.value(u"text"_s).toString().simplified().left(kReportText);
    if (report.text.isEmpty())
        return std::nullopt;
    const QJsonValue progress = params.value(u"progress"_s);
    if (progress.isDouble() && std::isfinite(progress.toDouble()))
        report.progress = std::clamp(progress.toDouble(), 0.0, 1.0);
    static constexpr std::array<QStringView, 5> kTones {u"ok", u"busy", u"idle", u"warn", u"error"};
    report.tone = params.value(u"tone"_s).toString();
    if (std::ranges::find(kTones, QStringView(report.tone)) == kTones.end())
        report.tone = report.progress >= 0 ? u"busy"_s : u"ok"_s;
    for (const QJsonValue& value : params.value(u"actions"_s).toArray()) {
        const QJsonObject action = value.toObject();
        const QString id = action.value(u"id"_s).toString();
        const QString title = action.value(u"title"_s).toString().simplified().left(16);
        if (id.isEmpty() || id.size() > 32 || title.isEmpty()
            || std::ranges::find(report.actions, id, &Report::Action::id) != report.actions.end())
            continue;
        report.actions.append({id, title});
        if (report.actions.size() >= kReportActions)
            break;
    }
    const QJsonObject choice = params.value(u"choiceAction"_s).toObject();
    if (!choice.isEmpty()) {
        Report::ChoiceAction a {choice.value(u"key"_s).toString(), choice.value(u"value"_s).toString(),
            {choice.value(u"id"_s).toString(), choice.value(u"title"_s).toString().simplified().left(40)}};
        if (!a.key.isEmpty() && !a.value.isEmpty() && !a.button.id.isEmpty() && a.button.id.size() <= 32
            && !a.button.title.isEmpty() && std::ranges::find(report.actions, a.button.id, &Report::Action::id) == report.actions.end())
            report.choiceAction = std::move(a);
    }
    return report;
}

void Host::onStatus(const QString& id, const QJsonObject& params)
{
    Plugin& p = plugin(id);
    std::optional<Report> report = reportFrom(params);
    if (report == p.report)
        return;
    p.report = std::move(report);
    emit reportChanged(id);
}

void Host::statusAction(const QString& pluginId, const QString& actionId)
{
    Plugin& p = plugin(pluginId);
    if (p.phase != Plugin::Phase::Ready || !p.session || !p.report || !m_catalog.enabled(pluginId))
        return;
    if (std::ranges::find(p.report->actions, actionId, &Report::Action::id) == p.report->actions.end()) {
        const auto& choice = p.report->choiceAction;
        const Entry* e = entry(pluginId);
        if (!choice || choice->button.id != actionId || !e)
            return;
        const QJsonObject values = pluginSettings(pluginId);
        const auto& fields = e->manifest->settings;
        const auto field = std::ranges::find(fields, choice->key, &Setting::key);
        if (field == fields.end() || field->hidden || field->type != u"choice" || !field->shownWith(values)
            || values.value(choice->key).toVariant().toString() != choice->value)
            return;
    }
    touch(p);
    p.lastUserTrigger.restart();
    const QJsonObject params {{u"command"_s, QString()}, {u"action"_s, actionId}, {u"trigger"_s, u"status"_s},
        {u"item"_s, QJsonObject()}, {u"text"_s, QString()}};
    p.session->request(u"action"_s, params, [this, pluginId](const jsonrpc::Message& response) {
        if (response.failed)
            return;
        for (const Effect& effect : inUsersKeywords(pluginId, parseEffects(response.result))) {
            if (effect.kind == Effect::Kind::Notify && !effect.text.isEmpty())
                emit notice(pluginId, effect.text);
            if (effect.kind == Effect::Kind::Open && effect.open.kind == Open::Kind::Url) {
                // Another plugin's card (statusCards): its own is the one on show.
                static constexpr QStringView kCard = u"winshun:settings/plugin/";
                if (effect.open.target.startsWith(kCard, Qt::CaseInsensitive)) {
                    const QString card = effect.open.target.mid(kCard.size());
                    if (validPluginId(card) && card != pluginId)
                        emit statusCard(pluginId, card);
                    continue;
                }
                const QUrl url(effect.open.target, QUrl::StrictMode);
                if (url.isValid() && (url.scheme() == u"https" || url.scheme() == u"http") && !url.host().isEmpty())
                    emit statusLink(pluginId, url.toString());
            }
            if (effect.kind == Effect::Kind::SetQuery && !effect.text.trimmed().isEmpty())
                emit statusQuery(pluginId, effect.text);
            if (effect.kind == Effect::Kind::Copy && !effect.text.isEmpty())
                emit statusCopy(pluginId, effect.text);
        }
    });
}

void Host::cancel(std::uint64_t queryId)
{
    for (auto& [id, p] : m_plugins) {
        if (p->lastQuery && p->lastQuery->queryId == queryId)
            stopRerun(*p);
        if (p->inflight && p->inflight->queryId == queryId)
            dropInflight(*p, true);
        if (p->pending && p->pending->queryId == queryId)
            p->pending.reset();
        if (p->waiting && p->waiting->queryId == queryId) {
            p->waiting.reset();
            p->debounce.stop();
        }
        for (auto& [instance, run] : p->runs) {
            if (run->kind == RunKind::Query && run->queryId == queryId && !run->discarded && !run->commandCall) {
                run->discarded = true;
                run->timer.stop();
                stopInstance(instance);
            }
        }
    }
}

void Host::cancelAll()
{
    for (auto& [id, p] : m_plugins) {
        stopRerun(*p);
        dropInflight(*p, true);
        p->pending.reset();
        if (p->waiting) {
            p->waiting.reset();
            p->debounce.stop();
        }
        for (auto& [instance, run] : p->runs) {
            if (run->kind == RunKind::Query && !run->discarded && !run->commandCall) {
                run->discarded = true;
                run->timer.stop();
                stopInstance(instance);
            }
        }
    }
}

// ---- resident plugins -------------------------------------------------------

// The two small plugins that come with Win顺 and stay running run inside
// the runner, on threads of its own (runner/InProcess.h): two processes
// fewer. Only the bundled copies, resident, with the user's normal rights;
// WINSHUN_PLUGINS_APART=1 starts them as programs again (to tell a fault
// of theirs from the runner's).
static QString inProcessKind(const Entry& e, bool elevated)
{
    if (elevated || e.source != Entry::Source::Bundled || !e.manifest || !e.manifest->runtime
        || e.manifest->runtime->mode != RunMode::Resident || qEnvironmentVariableIntValue("WINSHUN_PLUGINS_APART") == 1)
        return {};
    if (e.id == u"winshun.tools")
        return u"tools"_s;
    if (e.id == u"winshun.switches")
        return u"switches"_s;
    return {};
}

Runner::Spec Host::specFor(Plugin& p, const Entry& e, RunKind kind, const Pending* q, QString* error)
{
    Runner::Spec spec;
    // `elevated`, with Win顺 elevated: on the elevated runner; else with the
    // user's normal rights. From its own folder either way.
    const QString dir = e.dir;
    if (runsElevated(e.id)) {
        spec.elevated = ensureElevatedRunner();
        if (!spec.elevated)
            log(u"%1: 管理员 runner 起不来，以普通权限运行"_s.arg(e.id));
    }
    const Runtime& runtime = *e.manifest->runtime;
    const QString appDir = QDir::toNativeSeparators(m_options.appDir.isEmpty() ? QFileInfo(m_options.runnerExe).absolutePath() : m_options.appDir);
    if (!runtime.hostQtVersion.isEmpty()) {
        // Elevated too (GitHub #255): Win顺's own folder, which the elevated
        // runner itself runs from.
        const QString problem = programs::hostQtProblem(runtime, appDir);
        if (!problem.isEmpty()) {
            if (error)
                *error = problem;
            return {};
        }
        spec.qtDir = appDir;
    }
    const std::optional<programs::Launch> launch = programs::launchFor(runtime, dir, error);
    if (!launch)
        return spec;
    spec.exe = launch->exe;
    spec.args = launch->args;
    spec.cwd = launch->cwd;
    spec.env = launch->env;
    spec.env += runtime.env;
    spec.env.push_back({u"WS_PLUGIN_DIR"_s, dir});
    const QString dataDir = dataDirFor(e);
    spec.env.push_back({u"WS_DATA_DIR"_s, dataDir});
    // Low integrity cannot write the user's TEMP (nor C:\Windows\TEMP when
    // Win顺 is elevated): a folder inside the low labelled data folder.
    if (runtime.sandbox == SandboxLevel::Strict) {
        if (const QString temp = QDir::toNativeSeparators(QDir(dataDir).filePath(u"tmp"_s)); QDir().mkpath(temp)) {
            spec.env.push_back({u"TEMP"_s, temp});
            spec.env.push_back({u"TMP"_s, temp});
        }
    }
    spec.env.push_back({u"WS_COMPONENTS_DIR"_s, QDir::toNativeSeparators(m_options.profileDir.isEmpty()
        ? QDir(m_options.dataRoot).absoluteFilePath(u"../components"_s) : QDir(m_options.profileDir).filePath(u"components"_s))});
    spec.env.push_back({u"WS_APP_DIR"_s, appDir});
    spec.env.push_back({u"WS_LOCALE"_s, m_options.locale});
    spec.env.push_back({u"WS_THEME"_s, m_options.theme});
    spec.env.push_back({u"WS_VERSION"_s, m_options.version});
    spec.env.push_back({u"WS_SETTINGS"_s, QString::fromUtf8(QJsonDocument(pluginSettings(e.id)).toJson(QJsonDocument::Compact))});
    if (q) {
        spec.env.push_back({u"WS_COMMAND"_s, q->commandId});
        spec.env.push_back({u"WS_TEXT"_s, q->raw});
        spec.env.push_back({u"WS_QUERY"_s, q->text});
        spec.env.push_back({u"WS_FILTERS"_s, QString::fromUtf8(QJsonDocument(q->filters).toJson(QJsonDocument::Compact))});
        spec.env.push_back({u"WS_TRIGGER"_s, q->files.isEmpty() ? QString::fromLatin1(kindName(q->kind)) : u"files"_s});
        if (!q->keyword.isEmpty())
            spec.env.push_back({u"WS_KEYWORD"_s, q->keyword});
        spec.env.push_back({u"WS_MATCH"_s, QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(q->captures)).toJson(QJsonDocument::Compact))});
        if (kind == RunKind::Action) {
            spec.env.push_back({u"WS_ACTION"_s, q->actionId});
            spec.env.push_back({u"WS_ITEM"_s, QString::fromUtf8(QJsonDocument(q->item).toJson(QJsonDocument::Compact))});
            if (!q->files.isEmpty())
                spec.env.push_back({u"WS_FILES"_s, QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(q->files)).toJson(QJsonDocument::Compact))});
        }
    }
    const Permissions& permissions = e.manifest->permissions;
    spec.memoryMB = runtime.memoryMB;
    spec.processes = permissions.has(Permission::Processes);
    spec.clipboardRead = permissions.has(Permission::ClipboardRead);
    spec.clipboardWrite = permissions.has(Permission::ClipboardWrite);
    spec.ui = permissions.has(Permission::Ui);
    spec.strict = runtime.sandbox == SandboxLevel::Strict;
    spec.oem = runtime.encoding == Encoding::Oem;
    spec.stdinOpen = runtime.mode == RunMode::Resident;
    spec.inProcess = inProcessKind(e, spec.elevated);
    (void)p;
    return spec;
}

void Host::evictIfCrowded(const QString& starting)
{
    // Resident processes beyond the cap: the one unused longest goes,
    // unless it is eager or busy.
    for (;;) {
        int running = 0;
        Plugin* oldest = nullptr;
        for (auto& [id, p] : m_plugins) {
            if (p->phase != Plugin::Phase::Starting && p->phase != Plugin::Phase::Ready)
                continue;
            ++running;
            if (id == starting || p->inflight || !p->actions.empty() || !p->settingsPending.empty()
                || (p->session && p->session->pending() > 0) || hasWindow(id))
                continue;
            const Entry* e = entry(id);
            if (e && e->manifest->runtime && e->manifest->runtime->start == StartWhen::Eager)
                continue;
            if (!oldest || p->lastUsed < oldest->lastUsed)
                oldest = p.get();
        }
        if (m_options.maxResident <= 0 || running < m_options.maxResident || !oldest)
            return; // no cap, or room under it
        log(u"%1: 常驻的太多，退出"_s.arg(oldest->id));
        stopResident(*oldest, false);
    }
}

void Host::setMaxResident(int limit)
{
    m_options.maxResident = std::max(0, limit);
}

void Host::startResident(Plugin& p)
{
    const Entry* e = entry(p.id);
    if (p.phase != Plugin::Phase::Stopped)
        return;
    if (m_shuttingDown || !e || !m_catalog.enabled(p.id) || p.disabledByCrashes) {
        failSettings(p, m_shuttingDown ? u"Win顺 正在退出"_s : u"插件已停用"_s);
        return;
    }
    if (!ensureRunner())
        return; // the pending query waits for the runner's return
    QString error;
    Runner::Spec spec = specFor(p, *e, RunKind::Query, nullptr, &error);
    if (spec.exe.isEmpty()) {
        p.error = error;
        log(u"%1: 启动不了：%2"_s.arg(p.id, error));
        failSettings(p, error);
        if (p.pending) {
            emit queryFailed(p.pending->queryId, p.id, error);
            p.pending.reset();
        }
        emit stateChanged(p.id);
        return;
    }
    evictIfCrowded(p.id);
    p.instance = launchSpec(spec);
    p.elevated = p.instance >= kElevatedInstances;
    p.inProcess = !spec.inProcess.isEmpty();
    p.phase = Plugin::Phase::Starting;
    p.restartAfterStop = false;
    p.timeouts = 0;
    m_owners[p.instance] = p.id;
    log(spec.inProcess.isEmpty() ? u"%1: 启动 %2"_s.arg(p.id, spec.exe) : u"%1: 在插件进程里启动"_s.arg(p.id));
    emit stateChanged(p.id);
}

void Host::onStarted(std::uint64_t instance, quint32 pid)
{
    const auto owner = m_owners.find(instance);
    if (owner == m_owners.end())
        return;
    Plugin& p = plugin(owner->second);
    if (const auto run = p.runs.find(instance); run != p.runs.end()) {
        run->second->pid = pid;
        // Started for the user's choice: it may put its window in front, as
        // a resident plugin's action may (GitHub #249).
        if (run->second->kind == RunKind::Action)
            ::AllowSetForegroundWindow(pid);
        emit processStarted(p.id, pid);
        traceEvent(p.id, u"进程 %1 启动（一次性）"_s.arg(pid));
        return;
    }
    if (p.instance != instance || p.phase != Plugin::Phase::Starting)
        return;
    p.pid = pid;
    p.startFailed = false;
    emit processStarted(p.id, pid);
    traceEvent(p.id, u"进程 %1 启动"_s.arg(pid));
    const Entry* e = entry(p.id);
    if (!e) {
        stopResident(p, false);
        return;
    }
    const QString pluginId = p.id;
    p.session = std::make_unique<Session>([this, instance, pluginId](const QByteArray& line) {
        if (m_developerMode)
            trace(plugin(pluginId), u"→"_s, line);
        sendInstance(instance, line);
    });
    Session::Handlers handlers;
    const QString id = p.id;
    handlers.partial = [this, id](const QJsonObject& params) {
        Plugin& q = plugin(id);
        const auto queryId = static_cast<std::uint64_t>(params.value(u"queryId"_s).toDouble());
        if (const auto it = m_commandCalls.find(queryId); it != m_commandCalls.end()) {
            const CommandCall& call = *it->second;
            if (call.pluginId == id && call.rpcId && call.partial && params.value(u"replace"_s).toBool()) {
                const auto deliver = call.partial; // may cancel the call
                deliver(parseResult(params.value(u"items"_s)).items);
            }
            return;
        }
        if (!q.inflight || q.inflight->queryId != queryId)
            return;
        const QueryResult result = parseResult(params.value(u"items"_s));
        emit results(queryId, id, q.inflight->commandId, inUsersKeywords(id, result.items), true, params.value(u"replace"_s).toBool());
    };
    handlers.log = [this, id](const QString& level, const QString& text) { log(u"%1 [%2] %3"_s.arg(id, level, text)); };
    handlers.notify = [this, id](const QString& text) { emit notice(id, text); };
    handlers.toast = [this, id](const QString& title, const QString& text, const QJsonArray& click, bool silent) {
        onToast(id, title, text, click, silent);
    };
    handlers.progress = [this, id](std::uint64_t queryId, const QString& text) {
        Plugin& q = plugin(id);
        if (q.inflight && q.inflight->queryId == queryId)
            emit progress(queryId, id, text);
    };
    handlers.refresh = [this, id] { onRefresh(id); };
    handlers.settingsUpdate = [this, id](const QJsonObject& values) {
        emit settingsUpdateRequested(id, values);
    };
    handlers.status = [this, id](const QJsonObject& params) { onStatus(id, params); };
    handlers.hotkeys = [this, id](const QStringList& keys, const QHash<QString, QString>& commands) {
        emit hotkeysChanged(id, keys, commands);
    };
    handlers.systemSwitchesChanged = [this, id](const QStringList& ids) {
        const Entry* e = entry(id);
        if (e && m_catalog.enabled(id) && e->manifest->systemSwitches
            && e->manifest->permissions.has(Permission::SystemSettings))
            emit systemSwitchesChanged(id, ids);
    };
    handlers.toolCall = [this, id](const QJsonValue& requestId, const QString& tool, const QJsonObject& arguments) {
        onToolCall(id, requestId, tool, arguments);
    };
    handlers.protocolError = [this, id](const QString& problem, const QByteArray& line) {
        log(u"%1: 协议错误：%2：%3"_s.arg(id, problem, QString::fromUtf8(line.left(200))));
    };
    p.session->setHandlers(std::move(handlers));

    const bool hostHotkeys = std::ranges::any_of(m_appTools, [](const AppTool& tool) {
        return tool.name == u"register_hotkeys" && bool(tool.run);
    });
    const bool hostUi = std::ranges::any_of(m_appTools, [](const AppTool& tool) {
        return tool.name == u"ui_open" && bool(tool.run);
    });
    // picture_edit (0.76.0): a picture of the plugin's own into the annotation editor and back.
    const bool pictureEdit = std::ranges::any_of(m_appTools, [](const AppTool& tool) {
        return tool.name == u"picture_edit" && bool(tool.run);
    });
    // sync_export and sync_merge (0.82.0): 多台电脑同步 carried by a plugin.
    const bool settingsSync = std::ranges::any_of(m_appTools, [](const AppTool& tool) {
        return tool.name == u"sync_export" && bool(tool.run);
    });
    const QJsonObject params {{u"protocolVersion"_s, QString::fromLatin1(kProtocolVersion)}, {u"winshun"_s, m_options.version},
        {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, hostHotkeys}, {u"hostUi"_s, hostUi}, {u"details"_s, true},
                                          {u"pictureEdit"_s, pictureEdit}, {u"settingsSync"_s, settingsSync},
                                          {u"settingsLinks"_s, true}, {u"commandLinks"_s, true}, {u"statusLinks"_s, true}, {u"statusCards"_s, true},
                                          {u"statusCopy"_s, true}, {u"statusChoiceAction"_s, true}}},
        {u"pluginDir"_s, e->dir}, {u"dataDir"_s, dataDirFor(*e)}, {u"locale"_s, m_options.locale}, {u"theme"_s, m_options.theme},
        {u"appearance"_s, m_options.appearance}, {u"settings"_s, pluginSettings(p.id)}};
    p.initAppearance = m_options.appearance;
    p.initTheme = m_options.theme;
    p.session->request(u"initialize"_s, params, [this, id, instance](const jsonrpc::Message& response) {
        Plugin& q = plugin(id);
        if (q.instance != instance || q.phase != Plugin::Phase::Starting)
            return;
        if (response.failed) {
            q.error = u"initialize 失败：%1"_s.arg(response.error.value(u"message"_s).toString());
            log(u"%1: %2"_s.arg(id, q.error));
            failSettings(q, q.error);
            stopResident(q, false);
            return;
        }
        const QString version = response.result.toObject().value(u"protocolVersion"_s).toString();
        if (!version.isEmpty() && version != QLatin1StringView(kProtocolVersion))
            log(u"%1: 插件说的协议版本是 %2，Win顺 的是 %3"_s.arg(id, version, QLatin1StringView(kProtocolVersion)));
        q.phase = Plugin::Phase::Ready;
        q.error.clear();
        touch(q);
        // The look changed while it started (setAppearance tells only the
        // ready ones): the one in effect now.
        if ((q.initAppearance != m_options.appearance || q.initTheme != m_options.theme) && q.session) {
            const Entry* started = entry(id);
            if (started && started->manifest->permissions.has(Permission::Ui)) {
                QJsonObject sent = m_options.appearance;
                sent.insert(u"theme"_s, m_options.theme);
                q.session->notify(u"appearance"_s, sent);
            }
        }
        q.initAppearance = {};
        q.initTheme.clear();
        emit stateChanged(id);
        sendSettings(q);
        if (q.pending) {
            const Pending pending = *q.pending;
            q.pending.reset();
            sendQuery(q, pending);
        }
        flushCommandCalls(q);
    });
    p.queryTimer.start(e->manifest->runtime->timeoutMs * 2); // initialize: twice a query's time
}

void Host::sendOrHold(Plugin& p, const Pending& q)
{
    if (p.disabledByCrashes) { // since its debounce started
        emit queryFailed(q.queryId, p.id, disabledReason(p));
        return;
    }
    if (p.phase == Plugin::Phase::Ready) {
        sendQuery(p, q);
        return;
    }
    p.pending = q; // the newest waits for the process
    if (p.phase == Plugin::Phase::Stopped)
        startResident(p);
}

void Host::sendQuery(Plugin& p, const Pending& q)
{
    if (!p.session)
        return;
    dropInflight(p, true);
    touch(p);
    p.rerun.stop();
    p.refreshAfterReply = false; // this query is the asking again, including after reconnecting
    p.lastQuery = q;
    QJsonObject params {{u"queryId"_s, static_cast<double>(q.queryId)}, {u"command"_s, q.commandId},
        {u"trigger"_s, QString::fromLatin1(kindName(q.kind))}, {u"text"_s, q.text}, {u"raw"_s, q.raw}, {u"limit"_s, q.limit}};
    if (!q.keyword.isEmpty())
        params.insert(u"keyword"_s, q.keyword);
    if (!q.captures.isEmpty())
        params.insert(u"match"_s, QJsonArray::fromStringList(q.captures));
    params.insert(u"filters"_s, q.filters);
    const QString id = p.id;
    const std::uint64_t queryId = q.queryId;
    const std::uint64_t requestId = p.session->request(u"query"_s, params, [this, id, queryId](const jsonrpc::Message& response) {
        onQueryReply(id, queryId, response);
    });
    p.inflight = Plugin::Inflight {q.queryId, q.commandId, requestId};
    p.lastQuerySent.start();
    const Entry* e = entry(p.id);
    p.queryTimer.start(e ? e->manifest->runtime->timeoutMs : 1500);
}

void Host::onQueryReply(const QString& id, std::uint64_t queryId, const jsonrpc::Message& response)
{
    Plugin& p = plugin(id);
    if (!p.inflight || p.inflight->queryId != queryId)
        return; // a reply to a query since cancelled
    const QString commandId = p.inflight->commandId;
    p.inflight.reset();
    p.queryTimer.stop();
    touch(p);
    if (response.failed) {
        stopRerun(p);
        emit queryFailed(queryId, id, response.error.value(u"message"_s).toString());
        return;
    }
    p.timeouts = 0;
    p.backoffStep = 0;
    const QueryResult result = parseResult(response.result);
    if (p.lastQuery)
        remember(id, *p.lastQuery, result);
    emit results(queryId, id, commandId, inUsersKeywords(id, result.items), false, true);
    emit queryFinished(queryId, id);
    // Asked again in a while (a list that changes by itself: progress, devices
    // coming and going), unless the launcher moved on meanwhile.
    Plugin& again = plugin(id);
    const bool refreshed = std::exchange(again.refreshAfterReply, false);
    if (result.rerun > 0 && again.lastQuery && again.lastQuery->queryId == queryId && !again.inflight) {
        again.rerunQuery = queryId;
        again.rerunMs = static_cast<int>(std::clamp(result.rerun, kRerunMin, kRerunMax) * 1000);
        // A refresh came while this was being answered: the answer may be
        // from before the change, so it is asked again now (onRefresh).
        again.rerun.start(refreshed ? static_cast<int>(std::max<qint64>(0, kRefreshGapMs - again.lastQuerySent.elapsed())) : again.rerunMs);
    } else if (again.lastQuery && again.lastQuery->queryId == queryId) {
        again.rerunQuery = 0; // this answer did not ask for `rerun`: a refresh does nothing
        again.rerunMs = 0;
    }
}

void Host::onQueryTimeout(const QString& id)
{
    Plugin& p = plugin(id);
    if (p.phase == Plugin::Phase::Starting) {
        p.error = u"initialize 没有回应"_s;
        log(u"%1: %2"_s.arg(id, p.error));
        failSettings(p, p.error);
        if (p.pending) {
            emit queryFailed(p.pending->queryId, id, p.error);
            p.pending.reset();
        }
        failCommandCalls(id, p.error);
        stopResident(p, true);
        return;
    }
    if (!p.inflight)
        return;
    const std::uint64_t queryId = p.inflight->queryId;
    dropInflight(p, true);
    log(u"%1: 查询 %2 超时"_s.arg(id).arg(queryId));
    traceEvent(id, u"查询 %1 超时"_s.arg(queryId));
    emit queryFailed(queryId, id, u"没有响应"_s);
    if (++p.timeouts >= kTimeoutsToRestart) {
        log(u"%1: 连续 %2 次没有响应，重启"_s.arg(id).arg(p.timeouts));
        p.timeouts = 0;
        stopResident(p, true);
    } else if (p.lastQuery && p.lastQuery->queryId == queryId && p.rerunQuery == queryId && p.rerunMs > 0) {
        // A list that changes by itself answered late once: asked again as
        // before, so it does not freeze until the next key.
        p.rerun.start(p.rerunMs);
    }
}

// A shutdown request, then the job is ended; `restartAfter`: the process
// comes back after a backoff (it hung), else it stays down until needed.
void Host::stopResident(Plugin& p, bool restartAfter)
{
    if (p.phase == Plugin::Phase::Stopped || p.phase == Plugin::Phase::Backoff)
        return;
    p.idle.stop();
    dropInflight(p, false);
    stopRerun(p);
    p.restartAfterStop = restartAfter;
    if (p.phase == Plugin::Phase::ShuttingDown)
        return;
    const std::uint64_t instance = p.instance;
    p.phase = Plugin::Phase::ShuttingDown;
    emit stateChanged(p.id);
    if (p.session && !restartAfter) {
        p.session->request(u"shutdown"_s, {}, [this, instance](const jsonrpc::Message&) {
            stopInstance(instance);
        });
        QTimer::singleShot(kShutdownGraceMs, this, [this, instance] {
            if (m_owners.count(instance))
                stopInstance(instance);
        });
    } else
        stopInstance(instance);
}

QString Host::disabledReason(const Plugin& p)
{
    if (!p.startFailed)
        return u"插件连续崩溃，已停用"_s;
    return p.error.isEmpty() ? u"插件启动不了，已停用"_s : u"插件启动不了，已停用：%1"_s.arg(p.error);
}

bool Host::sessionEnding() const
{
    return m_sessionEnding ? m_sessionEnding() : ::GetSystemMetrics(SM_SHUTTINGDOWN) != 0;
}

void Host::crashed(Plugin& p, const QString& why)
{
    p.error = why;
    // Windows ending the session ends the plugins itself (0x40010004), and
    // one started meanwhile dies in the loader (0xC0000142, 0xC000026B).
    // Not the plugin's crash: nothing counts and nothing starts until the
    // session goes on or ends. 2026-12-21: three such in half a minute of a
    // shutdown that was then called off left the screenshot plugin
    // "连续崩溃，已停用" for the rest of the session.
    if (sessionEnding()) {
        failCommandCalls(p.id, why);
        p.phase = Plugin::Phase::Backoff;
        p.backoff.start(static_cast<int>(kSessionEndPollMs * m_backoffScale));
        log(u"%1: %2，Windows 正在关机或注销：不算崩溃，会话继续时再启动"_s.arg(p.id, why));
        emit stateChanged(p.id);
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    p.crashTimes.push_back(now);
    p.crashTimes.removeIf([now, window = m_crashWindow.count()](qint64 t) { return now - t > window; });
    if (p.crashTimes.size() >= kCrashesToDisable) {
        p.disabledByCrashes = true;
        p.phase = Plugin::Phase::Stopped;
        const QString reason = disabledReason(p);
        log(u"%1: %2 分钟内%3 %4 次，已停用"_s.arg(p.id).arg(std::chrono::duration_cast<std::chrono::minutes>(m_crashWindow).count())
                .arg(p.startFailed ? u"启动失败"_s : u"崩溃"_s).arg(p.crashTimes.size()));
        if (p.pending) {
            emit queryFailed(p.pending->queryId, p.id, reason);
            p.pending.reset();
        }
        failSettings(p, reason);
        failCommandCalls(p.id, reason);
        emit disabledAfterCrashes(p.id);
        emit stateChanged(p.id);
        return;
    }
    failCommandCalls(p.id, why);
    if (p.crashTimes.size() == 1)
        p.backoffStep = 0; // none before it for five minutes: the waits start again (a query answered is not the only sign of health, GitHub #791)
    const int delay = backoffDelayMs(p.backoffStep++);
    p.phase = Plugin::Phase::Backoff;
    p.backoff.start(static_cast<int>(delay * m_backoffScale));
    log(u"%1: %2，%3 秒后重启"_s.arg(p.id, why).arg(delay / 1000));
    emit restartScheduled(p.id, delay);
    emit stateChanged(p.id);
}

QString Host::refusedStartText(const QString& cause, const QString& program)
{
    // Who refused, in words (the runner looked: explainDenial). "Crashed"
    // said of these before, and the raw "CreateProcessW（错误 5）" left the
    // user nothing to do (2026-11-30).
    if (cause == u"permissions")
        return u"这个账户没有运行 %1 的权限（错误 5），插件文件夹的权限可能被改过"_s.arg(program);
    if (cause == u"imageRule")
        return u"%1 在网络位置上或带低完整性标记，严格沙箱的插件不能从这样的文件启动（错误 5）"_s.arg(program);
    if (cause == u"deleting")
        return u"%1 正在被删除或占用（错误 5），可能正在更新或被安全软件移除，稍后点重试启动"_s.arg(program);
    if (cause == u"blocked")
        return u"Windows 拒绝运行 %1（错误 5），多半是安全软件拦下了：在安全软件里放行它，再点重试启动"_s.arg(program);
    return {};
}

void Host::onFailed(std::uint64_t instance, const QString& stage, quint32 error, const QString& cause, const QString& program)
{
    const auto owner = m_owners.find(instance);
    if (owner == m_owners.end())
        return;
    Plugin& p = plugin(owner->second);
    m_owners.erase(owner);
    const QString refused = refusedStartText(cause, program);
    const QString why = refused.isEmpty() ? u"启动失败：%1（错误 %2%3）"_s.arg(stage).arg(error).arg(systemErrorText(error)) : refused;
    log(u"%1: %2"_s.arg(p.id, why));
    if (const auto run = p.runs.find(instance); run != p.runs.end()) {
        if (!run->second->discarded) {
            if (run->second->commandCall)
                finishCommand(run->second->commandCall, false, {}, why);
            else if (run->second->kind == RunKind::Query)
                emit queryFailed(run->second->queryId, p.id, why);
            else
                emit actionDone(run->second->requestId, p.id, {}, false, why);
        }
        p.runs.erase(run);
        return;
    }
    if (p.instance != instance)
        return;
    p.instance = 0;
    p.session.reset();
    p.phase = Plugin::Phase::Stopped;
    p.startFailed = true;
    failSettings(p, why);
    crashed(p, why);
}

void Host::onLine(std::uint64_t instance, const QByteArray& line)
{
    const auto owner = m_owners.find(instance);
    if (owner == m_owners.end())
        return;
    Plugin& p = plugin(owner->second);
    if (const auto run = p.runs.find(instance); run != p.runs.end()) {
        OnceRun& once = *run->second;
        if (once.discarded)
            return;
        if (line.size() >= kMaxOutputBytes || once.output.size() > kMaxOutputBytes - line.size() - 1) {
            once.discarded = true;
            once.timer.stop();
            once.output.clear();
            stopInstance(instance);
            const QString why = u"输出总量超过 16 MB"_s;
            log(u"%1: %2"_s.arg(p.id, why));
            if (once.commandCall)
                finishCommand(once.commandCall, false, {}, why);
            else if (once.kind == RunKind::Query)
                emit queryFailed(once.queryId, p.id, why);
            else
                emit actionDone(once.requestId, p.id, {}, false, why);
            return;
        }
        if (m_developerMode)
            trace(p, u"←"_s, line);
        once.output += line;
        once.output += '\n';
        return;
    }
    if (p.instance == instance && p.session) {
        if (m_developerMode)
            trace(p, u"←"_s, line);
        p.session->receive(line);
    }
}

void Host::onInstanceExited(std::uint64_t instance, quint32 code, const QStringList& stderrTail, bool overlong)
{
    const auto owner = m_owners.find(instance);
    if (owner == m_owners.end())
        return;
    Plugin& p = plugin(owner->second);
    m_owners.erase(owner);
    if (p.runs.count(instance)) {
        finishOnce(p, instance, code, stderrTail, overlong);
        return;
    }
    if (p.instance != instance)
        return;
    emit processExited(p.id, code);
    emit hotkeysChanged(p.id, {}, {}); // the process held them
    if (std::exchange(p.report, std::nullopt))
        emit reportChanged(p.id); // and what it said of itself
    traceEvent(p.id, u"进程退出（代码 %1）"_s.arg(code));
    const Plugin::Phase was = p.phase;
    p.instance = 0;
    p.pid = 0;
    p.phase = Plugin::Phase::Stopped;
    p.idle.stop();
    p.queryTimer.stop();
    stopRerun(p);
    p.sentAt.clear();
    if (p.session)
        p.session->failAll(jsonrpc::kUnavailable, u"插件进程退出了"_s); // the query in flight fails through its reply
    p.session.reset();
    const auto toolCalls = std::exchange(p.toolCalls, {});
    for (const auto& [callId, unused] : toolCalls) {
        if (m_bridge.cancel)
            m_bridge.cancel(callId);
    }
    if (p.inflight) {
        emit queryFailed(p.inflight->queryId, p.id, u"插件进程退出了"_s);
        p.inflight.reset();
    }
    for (const auto& [requestId, rpcId] : p.actions)
        emit actionDone(requestId, p.id, {}, false, u"插件进程退出了"_s);
    p.actions.clear();
    failCommandCalls(p.id, u"插件进程退出了"_s); // the ones sent failed through their replies already; the waiting ones here
    if (was == Plugin::Phase::ShuttingDown && !p.restartAfterStop) {
        log(u"%1: 退出（代码 %2）"_s.arg(p.id).arg(code));
        emit stateChanged(p.id);
        const bool restart = std::exchange(p.restartWhenGone, false);
        if (!m_shuttingDown && (hasQueuedWork(p) || restart))
            startResident(p); // asked for again while it was leaving, or reloaded
        return;
    }
    QString why = was == Plugin::Phase::ShuttingDown ? u"挂死后重启"_s : u"崩溃（退出码 %1）"_s.arg(exitCodeText(code));
    if (overlong)
        why = u"一行超过 16 MB"_s;
    if (!stderrTail.isEmpty())
        log(u"%1: stderr 末尾：%2"_s.arg(p.id, stderrTail.join(u" | "_s)));
    crashed(p, why);
}

void Host::onToolCall(const QString& id, const QJsonValue& requestId, const QString& tool, const QJsonObject& arguments)
{
    Plugin& p = plugin(id);
    if (!p.session)
        return;
    // Turned off, or a newer manifest waiting for the user's OK, while the
    // process is on its way out: its permissions are not the user's word.
    if (!m_catalog.enabled(id)) {
        p.session->respondError(requestId, jsonrpc::kUnavailable, u"The plugin is off in Win顺's settings, or waits for the user to allow new permissions"_s);
        return;
    }
    const Entry* e = entry(id);
    // Win顺's own for plugins (setAppTools): not the AI's, so not through the bridge.
    if (const auto app = std::ranges::find(m_appTools, tool, &AppTool::name); app != m_appTools.end() && app->run) {
        if (!e || !e->manifest->permissions.has(app->permission)) {
            p.session->respondError(requestId, kPermissionDenied,
                u"The plugin's manifest does not ask for the '%1' permission, which '%2' needs"_s.arg(permissionName(app->permission), tool));
            return;
        }
        const std::uint64_t instance = p.instance;
        app->run(id, dataDirFor(*e), arguments, [this, id, instance, requestId](mcp::ToolResult result) {
            Plugin& q = plugin(id);
            if (q.instance != instance || !q.session)
                return;
            if (result.isError)
                q.session->respondError(requestId, kToolFailed, result.errorText);
            else
                q.session->respond(requestId, result.structured);
        });
        return;
    }
    const std::optional<Permission> needed = permissionFor(tool);
    if (!m_bridge.call || !m_bridge.known) {
        p.session->respondError(requestId, jsonrpc::kUnavailable, u"Win顺's tools are not available here"_s);
        return;
    }
    switch (m_bridge.known(tool)) {
    case mcp::ToolHost::Known::No:
        p.session->respondError(requestId, jsonrpc::kInvalidParams, u"Unknown tool: "_s + tool);
        return;
    case mcp::ToolHost::Known::Off:
        p.session->respondError(requestId, jsonrpc::kUnavailable, u"The tool '%1' is turned off in Win顺's settings"_s.arg(tool));
        return;
    case mcp::ToolHost::Known::Yes:
        break;
    }
    if (needed && (!e || !e->manifest->permissions.has(*needed))) {
        p.session->respondError(requestId, kPermissionDenied,
            u"The plugin's manifest does not ask for the '%1' permission, which '%2' needs"_s.arg(permissionName(*needed), tool));
        return;
    }
    const std::uint64_t callId = m_nextToolCall++;
    p.toolCalls[callId] = 0;
    const std::uint64_t instance = p.instance;
    m_bridge.call(callId, u"plugin:"_s + id, tool, arguments, [this, id, instance, requestId, callId](mcp::ToolResult result) {
        Plugin& q = plugin(id);
        q.toolCalls.erase(callId);
        if (q.instance != instance || !q.session)
            return;
        if (result.isError)
            q.session->respondError(requestId, kToolFailed, result.errorText);
        else
            q.session->respond(requestId, result.structured);
    });
}

// ---- once plugins -------------------------------------------------------------

void Host::launchOnce(Plugin& p, const Pending& q)
{
    const Entry* e = entry(p.id);
    if (!e || !m_catalog.enabled(p.id))
        return;
    const RunKind kind = q.actionId.isEmpty() ? RunKind::Query : RunKind::Action;
    const auto fail = [&](const QString& why) {
        log(u"%1: %2"_s.arg(p.id, why));
        if (q.commandCall)
            finishCommand(q.commandCall, false, {}, why);
        else if (kind == RunKind::Query)
            emit queryFailed(q.queryId, p.id, why);
        else
            emit actionDone(q.requestId, p.id, {}, false, why);
    };
    if (!ensureRunner()) {
        if (kind == RunKind::Query)
            p.waiting = q; // until the runner is back
        else
            fail(u"runner 没有运行"_s);
        return;
    }
    QString error;
    const Runner::Spec spec = specFor(p, *e, kind, &q, &error);
    if (spec.exe.isEmpty()) {
        p.error = error;
        fail(error);
        emit stateChanged(p.id);
        return;
    }
    touch(p);
    const std::uint64_t instance = launchSpec(spec);
    traceEvent(p.id, u"起进程：%1 %2"_s.arg(spec.exe, spec.args.join(u' ')));
    auto run = std::make_unique<OnceRun>();
    run->kind = kind;
    run->queryId = q.queryId;
    run->requestId = q.requestId;
    run->commandCall = q.commandCall;
    run->commandId = q.commandId;
    if (kind == RunKind::Query && !q.commandCall) {
        p.lastQuery = q; // cancellation from a result slot must invalidate rerun
        run->query = q;
    }
    run->timer.setSingleShot(true);
    const QString id = p.id;
    connect(&run->timer, &QTimer::timeout, this, [this, id, instance] {
        Plugin& q = plugin(id);
        const auto it = q.runs.find(instance);
        if (it == q.runs.end() || it->second->discarded)
            return;
        it->second->discarded = true;
        log(u"%1: 进程超时，结束"_s.arg(id));
        if (it->second->commandCall)
            finishCommand(it->second->commandCall, false, {}, u"没有响应"_s);
        else if (it->second->kind == RunKind::Query)
            emit queryFailed(it->second->queryId, id, u"没有响应"_s);
        else
            emit actionDone(it->second->requestId, id, {}, false, u"没有响应"_s);
        stopInstance(instance);
    });
    run->timer.start(e->manifest->runtime->timeoutMs);
    p.runs[instance] = std::move(run);
    m_owners[instance] = p.id;
}

void Host::finishOnce(Plugin& p, std::uint64_t instance, quint32 code, const QStringList& stderrTail, bool overlong)
{
    const auto it = p.runs.find(instance);
    if (it == p.runs.end())
        return;
    std::unique_ptr<OnceRun> run = std::move(it->second);
    p.runs.erase(it);
    run->timer.stop();
    emit processExited(p.id, code);
    if (run->discarded)
        return;
    const auto fail = [&](const QString& why) {
        if (run->commandCall)
            finishCommand(run->commandCall, false, {}, why);
        else if (run->kind == RunKind::Query)
            emit queryFailed(run->queryId, p.id, why);
        else
            emit actionDone(run->requestId, p.id, {}, false, why);
    };
    if (overlong) {
        log(u"%1: 一行超过 16 MB"_s.arg(p.id));
        fail(u"输出的一行超过 16 MB"_s);
        return;
    }
    if (code != 0) {
        const QString why = u"退出码 %1%2"_s.arg(exitCodeText(code), stderrTail.isEmpty() ? QString() : u"：%1"_s.arg(stderrTail.last()));
        log(u"%1: %2"_s.arg(p.id, why));
        fail(why);
        return;
    }
    if (run->commandCall) {
        finishCommand(run->commandCall, true, parseOutput(run->output).items, {});
    } else if (run->kind == RunKind::Query) {
        const QueryResult result = parseOutput(run->output);
        remember(p.id, run->query, result);
        emit results(run->queryId, p.id, run->commandId, inUsersKeywords(p.id, result.items), false, true);
        emit queryFinished(run->queryId, p.id);
        // `rerun`: started again then, as a query waiting for its debounce
        // (cancel() and cancelAll() forget it), at most once a second.
        Plugin& again = plugin(p.id);
        if (result.rerun > 0 && !again.waiting && again.lastQuery && again.lastQuery->queryId == run->queryId
            && m_catalog.enabled(p.id)) {
            again.waiting = run->query;
            again.debounce.start(static_cast<int>(std::clamp(result.rerun, 1.0, kRerunMax) * 1000));
        }
    } else {
        const QByteArray trimmed = run->output.trimmed();
        Effects effects;
        if (trimmed.isEmpty())
            effects.push_back(Effect {});
        else {
            const QJsonDocument document = QJsonDocument::fromJson(trimmed);
            effects = parseEffects(document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object()));
        }
        emit actionDone(run->requestId, p.id, inUsersKeywords(p.id, std::move(effects)), true, {});
    }
}

// ---- toasts (winshun/notify with "toast") ----------------------------------------

void Host::onToast(const QString& id, const QString& title, const QString& text, const QJsonArray& click, bool silent)
{
    Plugin& p = plugin(id);
    const Entry* e = entry(id);
    if (!e || !e->manifest || !e->manifest->permissions.has(Permission::Notifications)) {
        // Not declared: the launcher's footer, as a plain notify would be.
        if (!p.toastRefusedLogged) {
            p.toastRefusedLogged = true;
            log(u"%1: 没有 notifications 权限，系统通知改成了启动器里的提示"_s.arg(id));
        }
        const QString shown = text.trimmed().isEmpty() ? title : text;
        if (!shown.trimmed().isEmpty())
            emit notice(id, shown);
        return;
    }
    if (title.trimmed().isEmpty() && text.trimmed().isEmpty())
        return;
    // The newest waits: what came before it is out of date (a progress, a
    // count), and a plugin cannot flood the Action Center.
    // Of its click the first few only: a click does one of each kind at most (toastClick).
    QJsonArray clickRead;
    for (qsizetype i = 0; i < click.size() && i < kToastClickMost; ++i)
        clickRead.append(click.at(i));
    p.toastWaiting = Plugin::Toast {capped(title, 64), capped(text, 200), clickRead, silent};
    const qint64 since = p.lastToast.isValid() ? p.lastToast.elapsed() : kToastGapMs;
    if (since >= kToastGapMs) {
        p.toastGap.stop();
        showToast(p);
    } else if (!p.toastGap.isActive())
        p.toastGap.start(static_cast<int>(kToastGapMs - since));
}

void Host::showToast(Plugin& p)
{
    if (!p.toastWaiting)
        return;
    const Plugin::Toast toast = *std::exchange(p.toastWaiting, std::nullopt);
    const Entry* e = entry(p.id);
    if (!e || !e->manifest || !e->manifest->permissions.has(Permission::Notifications) || !m_catalog.enabled(p.id))
        return; // turned off or gone meanwhile
    p.lastToast.start();
    // No click effects: nothing to do on a click (parseEffects would make
    // that a Hide). Of the rest only what cannot surprise (ToastPolicy): its
    // own list, a local file or folder, a copy with clipboard:write.
    const Effects asked = toast.click.isEmpty() ? Effects {} : inUsersKeywords(p.id, parseEffects(QJsonValue(toast.click)));
    const QString id = p.id;
    const Effects click = toastClick(asked, [this, &id](const QString& query) { return opensOwnList(id, query); },
        e->manifest->permissions.has(Permission::ClipboardWrite));
    // An open beside a reveal is its stand-in for older hosts: not refused.
    const bool revealed = std::ranges::any_of(click, [](const Effect& c) { return c.kind == Effect::Kind::Reveal; });
    const qsizetype standIns = revealed ? std::ranges::count_if(asked, [](const Effect& c) { return c.kind == Effect::Kind::Open; }) : 0;
    if (click.size() + standIns < asked.size() && !(asked.size() == 1 && asked.first().kind == Effect::Kind::Hide))
        log(u"%1: 系统通知的点击只留下打开自己的列表、本机文件或文件夹、复制（要 clipboard:write），每样一个"_s.arg(p.id));
    constexpr bool oneLine = false; // the text keeps its line breaks
    const QString heading = toastWords(toast.title);
    const QString words = toastWords(toast.text, oneLine);
    if (heading.isEmpty() && words.isEmpty()) {
        log(u"%1: 系统通知里没有能显示的字，没有弹出"_s.arg(p.id));
        return;
    }
    log(u"%1: 系统通知"_s.arg(p.id)); // never its words: they may be private
    // Its name first, which it cannot leave out: never taken for Win顺's own
    // (toastName: one the user put in shows in 插件「…」, its id when its
    // name shows nothing). No text: the title is the text too (a tray
    // notification without one is taken away instead of shown).
    const ToastFrom from = e->source == Entry::Source::Bundled ? ToastFrom::Bundled : ToastFrom::User;
    emit toastRequested(p.id, toastTitle(from, p.id, e->manifest->name.pick(m_options.locale), toast.title, m_options.locale),
        words.isEmpty() ? heading : words, click, toast.silent);
}

// `query` opens one of this plugin's commands: its keyword (with a space for
// a list), as the launcher would read it (Catalog::match, hint).
bool Host::opensOwnList(const QString& id, const QString& query) const
{
    for (const Match& m : m_catalog.match(query)) {
        if (m.kind == Match::Kind::Keyword)
            return m.entry && m.entry->id == id;
    }
    const std::optional<Match> alone = m_catalog.hint(query);
    return alone && alone->entry && alone->entry->id == id;
}

Items Host::inUsersKeywords(const QString& id, Items items) const
{
    for (Item& item : items)
        if (!item.setQuery.isEmpty())
            item.setQuery = m_catalog.inUsersKeywords(id, item.setQuery);
    return items;
}

Effects Host::inUsersKeywords(const QString& id, Effects effects) const
{
    for (Effect& effect : effects)
        if (effect.kind == Effect::Kind::SetQuery)
            effect.text = m_catalog.inUsersKeywords(id, effect.text);
    return effects;
}

// ---- actions ------------------------------------------------------------------

void Host::action(std::uint64_t requestId, const QString& pluginId, const QString& commandId, const QString& actionId,
    const Item& item, const QString& text)
{
    action(requestId, pluginId, commandId, actionId, itemToJson(item), text);
}

void Host::action(std::uint64_t requestId, const QString& pluginId, const QString& commandId, const QString& actionId,
    const QJsonObject& item, const QString& text, const QStringList& files)
{
    const Entry* e = entry(pluginId);
    const Command* command = e ? e->manifest->command(commandId) : nullptr;
    if (!command) {
        emit actionDone(requestId, pluginId, {}, false, u"没有这个命令"_s);
        return;
    }
    // Off, or waiting for the user's OK on a newer version's permissions:
    // its rows still on show, a `files` command, an AI's _run do nothing
    // (a once plugin's launchOnce would just return, with no answer).
    if (!m_catalog.enabled(pluginId)) {
        emit actionDone(requestId, pluginId, {}, false, offText(m_catalog, pluginId));
        return;
    }
    m_cache.clear(); // an action can change what subsequent queries return
    if (command->zeroCode()) {
        emit actionDone(requestId, pluginId, {Effect {}}, true, {});
        return;
    }
    Plugin& p = plugin(pluginId);
    if (p.disabledByCrashes) {
        emit actionDone(requestId, pluginId, {}, false, disabledReason(p));
        return;
    }
    Pending q;
    q.requestId = requestId;
    q.commandId = commandId;
    q.actionId = actionId.isEmpty() ? u"default"_s : actionId;
    q.item = item;
    q.text = text;
    q.raw = text;
    q.files = files;
    if (!e->manifest->resident()) {
        // WS_FILES is one environment variable: 32,767 characters at most.
        if (!files.isEmpty() && QJsonDocument(QJsonArray::fromStringList(files)).toJson(QJsonDocument::Compact).size() > 32000) {
            emit actionDone(requestId, pluginId, {}, false, u"选的文件太多了，少选一些再试"_s);
            return;
        }
        launchOnce(p, q);
        return;
    }
    if (p.phase != Plugin::Phase::Ready || !p.session) {
        // Not running: start it, and act once it is. One action waits at a time.
        if (p.phase == Plugin::Phase::Stopped)
            startResident(p);
        QTimer::singleShot(0, this, [this, requestId, pluginId, commandId, actionId, item, text, files, tries = 0]() mutable {
            Plugin& q = plugin(pluginId);
            if (q.phase == Plugin::Phase::Ready && q.session) {
                action(requestId, pluginId, commandId, actionId, item, text, files);
                return;
            }
            if (q.phase == Plugin::Phase::Stopped || q.disabledByCrashes || ++tries > 100) {
                emit actionDone(requestId, pluginId, {}, false, q.error.isEmpty() ? u"插件没有启动"_s : q.error);
                return;
            }
            // Still starting: look again shortly.
            QTimer::singleShot(50, this, [this, requestId, pluginId, commandId, actionId, item, text, files] {
                action(requestId, pluginId, commandId, actionId, item, text, files);
            });
        });
        return;
    }
    touch(p);
    p.lastUserTrigger.restart();
    // The user just chose it (Enter, a click on a row): the plugin may bring
    // a window of its own to the front, as for a menu's or showSettings.
    // Without this it depended on luck, Windows refusing a background
    // process the foreground (GitHub #249).
    if (p.pid)
        ::AllowSetForegroundWindow(p.pid);
    QJsonObject params {{u"command"_s, commandId}, {u"action"_s, q.actionId}, {u"item"_s, q.item}, {u"text"_s, text}};
    if (m_options.launcherVisible && e->manifest->permissions.has(Permission::Ui))
        params.insert(u"launcherVisible"_s, m_options.launcherVisible());
    if (!files.isEmpty()) {
        params.insert(u"trigger"_s, u"files"_s);
        params.insert(u"files"_s, QJsonArray::fromStringList(files));
    }
    const std::uint64_t rpcId = p.session->request(u"action"_s, params, [this, pluginId, requestId](const jsonrpc::Message& response) {
        Plugin& q = plugin(pluginId);
        q.actions.erase(requestId);
        touch(q);
        if (response.failed) {
            emit actionDone(requestId, pluginId, {}, false, response.error.value(u"message"_s).toString());
            return;
        }
        emit actionDone(requestId, pluginId, inUsersKeywords(pluginId, parseEffects(response.result)), true, {});
    });
    p.actions[requestId] = rpcId;
    const std::uint64_t instance = p.instance;
    QTimer::singleShot(e->manifest->runtime->timeoutMs, this, [this, pluginId, instance, requestId, rpcId] {
        Plugin& q = plugin(pluginId);
        const auto action = q.actions.find(requestId);
        if (q.instance != instance || action == q.actions.end() || action->second != rpcId)
            return;
        q.actions.erase(action);
        if (q.session)
            q.session->forget(rpcId);
        touch(q);
        emit actionDone(requestId, pluginId, {}, false, u"没有响应"_s);
    });
}

// ---- command calls (the AI's) ---------------------------------------------------

std::uint64_t Host::callCommand(const QString& pluginId, const QString& commandId, const QString& text, int limit, CommandReply reply,
    CommandPartial partial)
{
    const std::uint64_t id = m_nextCommandCall++;
    const Entry* e = entry(pluginId);
    const Command* command = e ? e->manifest->command(commandId) : nullptr;
    if (!command || !m_catalog.enabled(pluginId)) {
        reply(false, {}, !command ? u"没有这个命令"_s : offText(m_catalog, pluginId));
        return id;
    }
    if (command->zeroCode()) {
        Items items = runZeroCode(*command, text, m_options.locale);
        if (items.size() > limit)
            items.resize(limit);
        reply(true, items, {});
        return id;
    }
    Plugin& p = plugin(pluginId);
    if (p.disabledByCrashes) {
        reply(false, {}, disabledReason(p));
        return id;
    }
    auto call = std::make_unique<CommandCall>();
    call->id = id;
    call->pluginId = pluginId;
    call->commandId = commandId;
    call->text = text;
    call->limit = std::clamp(limit, 1, kMaxItems);
    call->reply = std::move(reply);
    call->partial = std::move(partial);
    call->timer.setSingleShot(true);
    connect(&call->timer, &QTimer::timeout, this, [this, id] {
        const auto it = m_commandCalls.find(id);
        if (it == m_commandCalls.end())
            return;
        CommandCall& c = *it->second;
        log(u"%1: 工具调用 %2 超时"_s.arg(c.pluginId).arg(id));
        Plugin& q = plugin(c.pluginId);
        if (c.rpcId && q.session) {
            q.session->forget(c.rpcId);
            q.session->notify(u"cancel"_s, {{u"queryId"_s, static_cast<double>(id)}});
        }
        for (auto& [instance, run] : q.runs) {
            if (run->commandCall == id && !run->discarded) {
                run->discarded = true;
                run->timer.stop();
                stopInstance(instance);
            }
        }
        finishCommand(id, false, {}, u"没有响应"_s);
    });
    // The AI is not typing: a start and a query may both take their time.
    call->timer.start(e->manifest->runtime->timeoutMs * 3);
    CommandCall& c = *m_commandCalls.emplace(id, std::move(call)).first->second;
    if (e->manifest->resident()) {
        if (p.phase == Plugin::Phase::Ready && p.session) {
            sendCommand(p, c);
            return id;
        }
        c.waitingForStart = true;
        if (p.phase == Plugin::Phase::Stopped)
            startResident(p);
        if (p.phase == Plugin::Phase::Stopped) // it would not start: the error says why
            finishCommand(id, false, {}, p.error.isEmpty() ? u"插件没有启动"_s : p.error);
        return id;
    }
    Pending q;
    q.queryId = id;
    q.commandCall = id;
    q.commandId = commandId;
    q.kind = Match::Kind::Keyword;
    q.keyword = command->keywords.isEmpty() ? QString() : command->keywords.first();
    q.text = text;
    q.raw = q.keyword.isEmpty() ? text : q.keyword + u' ' + text;
    q.limit = c.limit;
    launchOnce(p, q);
    return id;
}

void Host::sendCommand(Plugin& p, CommandCall& call)
{
    if (!p.session)
        return;
    call.waitingForStart = false;
    touch(p);
    const Entry* e = entry(p.id);
    const Command* command = e ? e->manifest->command(call.commandId) : nullptr;
    const QString keyword = command && !command->keywords.isEmpty() ? command->keywords.first() : QString();
    QJsonObject params {{u"queryId"_s, static_cast<double>(call.id)}, {u"command"_s, call.commandId}, {u"trigger"_s, u"keyword"_s},
        {u"text"_s, call.text}, {u"raw"_s, keyword.isEmpty() ? call.text : keyword + u' ' + call.text}, {u"limit"_s, call.limit},
        // Not typed by the user: a plugin leaves what is theirs alone to see out of it.
        {u"source"_s, u"command"_s}};
    if (!keyword.isEmpty())
        params.insert(u"keyword"_s, keyword);
    if (call.partial)
        params.insert(u"acceptPartial"_s, true);
    const std::uint64_t id = call.id;
    call.rpcId = p.session->request(u"query"_s, params, [this, id](const jsonrpc::Message& response) {
        const auto it = m_commandCalls.find(id);
        if (it == m_commandCalls.end())
            return;
        if (response.failed) {
            finishCommand(id, false, {}, response.error.value(u"message"_s).toString());
            return;
        }
        QueryResult result = parseResult(response.result);
        if (result.items.size() > it->second->limit)
            result.items.resize(it->second->limit);
        finishCommand(id, true, result.items, {});
    });
}

void Host::finishCommand(std::uint64_t callId, bool ok, const Items& items, const QString& error)
{
    const auto it = m_commandCalls.find(callId);
    if (it == m_commandCalls.end())
        return;
    std::unique_ptr<CommandCall> call = std::move(it->second);
    m_commandCalls.erase(it);
    call->timer.stop();
    if (call->reply)
        call->reply(ok, items, error);
}

void Host::flushCommandCalls(Plugin& p)
{
    std::vector<std::uint64_t> ids;
    for (const auto& [id, call] : m_commandCalls) {
        if (call->pluginId == p.id && call->waitingForStart)
            ids.push_back(id);
    }
    for (const std::uint64_t id : ids) {
        if (const auto it = m_commandCalls.find(id); it != m_commandCalls.end())
            sendCommand(p, *it->second);
    }
}

void Host::failCommandCalls(const QString& pluginId, const QString& why)
{
    std::vector<std::uint64_t> ids;
    for (const auto& [id, call] : m_commandCalls) {
        if (pluginId.isEmpty() || call->pluginId == pluginId)
            ids.push_back(id);
    }
    for (const std::uint64_t id : ids)
        finishCommand(id, false, {}, why);
}

void Host::cancelCommand(std::uint64_t callId)
{
    const auto it = m_commandCalls.find(callId);
    if (it == m_commandCalls.end())
        return;
    std::unique_ptr<CommandCall> call = std::move(it->second);
    m_commandCalls.erase(it);
    call->timer.stop();
    Plugin& p = plugin(call->pluginId);
    if (call->rpcId && p.session) {
        p.session->forget(call->rpcId);
        p.session->notify(u"cancel"_s, {{u"queryId"_s, static_cast<double>(callId)}});
    }
    for (auto& [instance, run] : p.runs) {
        if (run->commandCall == callId && !run->discarded) {
            run->discarded = true;
            run->timer.stop();
            stopInstance(instance);
        }
    }
}

// ---- lifecycle ----------------------------------------------------------------

void Host::preload()
{
    if (m_shuttingDown)
        return;
    for (const Entry& e : m_catalog.entries()) {
        if (!e.manifest || !m_catalog.enabled(e.id) || !e.manifest->resident() || e.manifest->runtime->start != StartWhen::Eager)
            continue;
        Plugin& p = plugin(e.id);
        if (p.phase == Plugin::Phase::Stopped && !p.disabledByCrashes)
            startResident(p);
    }
}

void Host::shutdown(bool grace)
{
    if (m_shuttingDown)
        return;
    m_shuttingDown = true;
    m_preload.stop();
    m_runnerBackoff.stop();
    for (auto& [id, p] : m_plugins) {
        failSettings(*p, u"Win顺 正在退出"_s);
        p->backoff.stop();
        p->debounce.stop();
        p->queryTimer.stop();
    }
    if ((m_runner && m_runner->running()) || (m_elevatedRunner && m_elevatedRunner->running())) {
        // Resident plugins get their shutdown request and a moment to go.
        int waiting = 0;
        for (auto& [id, p] : m_plugins) {
            p->idle.stop();
            dropInflight(*p, false);
            if (grace && p->phase == Plugin::Phase::Ready && p->session) {
                ++waiting;
                p->phase = Plugin::Phase::ShuttingDown;
                p->session->request(u"shutdown"_s, {}, [&waiting](const jsonrpc::Message&) { --waiting; });
            }
        }
        if (waiting > 0) {
            QDeadlineTimer deadline(kShutdownGraceMs);
            while (waiting > 0 && !deadline.hasExpired())
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        }
        // Each runner's shutdown ends its job: every plugin with it.
        if (m_runner)
            m_runner->shutdown();
        if (m_elevatedRunner)
            m_elevatedRunner->shutdown();
    }
    m_runner.reset();
    m_elevatedRunner.reset();
    for (auto& [id, p] : m_plugins) {
        p->phase = Plugin::Phase::Stopped;
        p->session.reset();
        p->runs.clear();
    }
    m_owners.clear();
    failCommandCalls({}, u"Win顺 正在退出"_s);
    flushLogRepeats(m_logRepeats.takeAll());
}

namespace {

struct WindowsOfProcess {
    DWORD pid = 0;
    bool visible = false;
};

BOOL CALLBACK noteVisibleWindow(HWND window, LPARAM param)
{
    auto* found = reinterpret_cast<WindowsOfProcess*>(param);
    DWORD owner = 0;
    ::GetWindowThreadProcessId(window, &owner);
    if (owner != found->pid || !::IsWindowVisible(window))
        return TRUE;
    found->visible = true;
    return FALSE; // one is all it takes
}

} // namespace

bool Host::ownWindowUp(quint32 pid) const
{
    if (m_ownWindowQuery)
        return m_ownWindowQuery(pid);
    if (pid == 0) // it runs inside the runner: no window of its own
        return false;
    WindowsOfProcess found {static_cast<DWORD>(pid), false};
    ::EnumWindows(&noteVisibleWindow, reinterpret_cast<LPARAM>(&found));
    return found.visible;
}

bool Host::hasHostWindow(const QString& id) const
{
    return m_hasHostWindow && m_hasHostWindow(id);
}

bool Host::hasWindow(const QString& id) const
{
    if (hasHostWindow(id))
        return true;
    const auto it = m_plugins.find(id);
    return it != m_plugins.end() && ownWindowUp(it->second->pid);
}

void Host::noteUserTrigger(const QString& id)
{
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end())
        return;
    it->second->lastUserTrigger.restart();
    touch(*it->second);
    // A press in its window: what it opens for that (a file dialog) comes to the front.
    if (it->second->pid)
        ::AllowSetForegroundWindow(it->second->pid);
}

bool Host::userRecentlyTriggered(const QString& id, qint64 withinMs) const
{
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end())
        return false;
    return it->second->lastUserTrigger.isValid() && it->second->lastUserTrigger.elapsed() <= withinMs;
}

bool Host::quiet(const QString& id) const
{
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end())
        return false;
    const Plugin& p = *it->second;
    const bool calls = std::ranges::any_of(m_commandCalls, [&id](const auto& call) { return call.second->pluginId == id; });
    return p.phase == Plugin::Phase::Ready && !p.inflight && !p.pending && !p.waiting && p.actions.empty() && p.toolCalls.empty()
        && p.settingsPending.empty() && p.settingsInFlight.empty() && p.runs.empty() && !(p.session && p.session->pending() > 0)
        && !calls && !(p.report && p.report->tone == u"busy") && !hasWindow(id);
}

Host::State Host::state(const QString& id) const
{
    State s;
    const Entry* e = m_catalog.find(id);
    if (!e)
        return s;
    if (!e->manifest) {
        s.status = State::Status::Unusable;
        s.error = e->error;
        return s;
    }
    if (!m_catalog.enabled(id))
        return s;
    s.status = State::Status::Ready;
    const auto it = m_plugins.find(id);
    if (it == m_plugins.end())
        return s;
    const Plugin& p = *it->second;
    s.pid = p.inProcess ? 0 : p.pid; // the runner's own memory is not this plugin's
    s.error = p.error;
    s.startFailed = p.startFailed;
    s.timeouts = p.timeouts;
    s.report = p.report;
    s.elevated = p.elevated && (p.phase == Plugin::Phase::Starting || p.phase == Plugin::Phase::Ready);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    s.crashes = static_cast<int>(std::count_if(p.crashTimes.begin(), p.crashTimes.end(), [now, window = m_crashWindow.count()](qint64 t) { return now - t <= window; }));
    if (p.disabledByCrashes)
        s.status = State::Status::Crashed;
    else if (p.phase == Plugin::Phase::Backoff)
        s.status = State::Status::Backoff;
    else if (p.phase == Plugin::Phase::Starting)
        s.status = State::Status::Starting;
    else if (p.phase == Plugin::Phase::Ready || p.phase == Plugin::Phase::ShuttingDown)
        s.status = State::Status::Running;
    else if (!p.runs.empty())
        s.status = State::Status::Running;
    return s;
}

} // namespace ws::plugin

#include "moc_Host.cpp"
