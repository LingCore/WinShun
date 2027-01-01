#include "PluginUpdates.h"

#include "Version.h"
#include "Catalog.h"
#include "Host.h"
#include "Settings.h"
#include "platform/Http.h"
#include "platform/IniStore.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>
#include <QScopeGuard>
#include <QThreadPool>

#include <algorithm>

#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws {

namespace gallery = plugin::gallery;
namespace updates = plugin::updates;

namespace {

constexpr int kHourMs = 60 * 60 * 1000;
constexpr int kFirstCheckMs = 90 * 1000;
constexpr int kDaySecs = 24 * 3600;
constexpr int kTimeoutMs = 30000;
// While the user is actively waiting in UpdateDialog (60 s budget total),
// skip unreachable mirrors/GitHub faster so the coherent CNB copy is reached
// well inside the wait window.
constexpr int kFollowListTimeoutMs = 8000;
constexpr int kQuietLookMs = 3 * 60 * 1000;

qint64 windowsIdleMs()
{
    LASTINPUTINFO info {sizeof(info), 0};
    if (!::GetLastInputInfo(&info))
        return 0;
    return static_cast<DWORD>(::GetTickCount() - info.dwTime); // both wrap after 49.7 days, together
}

QString actionName(updates::Action action)
{
    switch (action) {
    case updates::Action::None:
        return u"none"_s;
    case updates::Action::Install:
        return u"install"_s;
    case updates::Action::Ask:
        return u"ask"_s;
    case updates::Action::NeedsNewerApp:
        return u"needs-newer-app"_s;
    }
    return {};
}

gallery::Fetcher webFetcher(int timeoutMs)
{
    return [timeoutMs](const QString& url, qint64 maxBytes, const gallery::Progress& progress) {
        http::Response r = http::get(url, {}, timeoutMs, maxBytes, http::Session::Own, progress);
        return gallery::Fetched {r.status, std::move(r.body), r.error};
    };
}

QString key(const char* what, const QString& id = {})
{
    QString k = u"PluginUpdates/"_s + QLatin1StringView(what);
    return id.isEmpty() ? k : k + u'/' + id;
}

} // namespace

// What the worker brings back for the GUI thread.
struct PluginUpdates::Downloaded {
    gallery::Item item;
    std::optional<plugin::install::Candidate> candidate; // unpacked under the staging root
    QString error;
};

PluginUpdates::PluginUpdates(plugin::Host* host, Options options, QObject* parent)
    : QObject(parent)
    , m_host(host)
    , m_options(std::move(options))
{
    m_customWeb = static_cast<bool>(m_options.web);
    if (!m_options.web)
        m_options.web = webFetcher(kTimeoutMs);
    if (m_options.appVersion.isEmpty())
        m_options.appVersion = QStringLiteral(WINSHUN_VERSION);
    if (!m_options.idleMs)
        m_options.idleMs = windowsIdleMs;
    if (!m_options.listTag && !m_customWeb && m_options.source == gallery::kIndexUrl)
        m_options.listTag = [url = m_options.source](const QString& known) { return publishedTag(url, known); };
    if (!m_host) {
        m_ownCatalog = std::make_unique<plugin::Catalog>(m_options.userDir, m_options.bundledDir);
        m_ownCatalog->scan();
    }
    m_hourly.setInterval(kHourMs);
    connect(&m_hourly, &QTimer::timeout, this, &PluginUpdates::tick);
    m_first.setSingleShot(true);
    connect(&m_first, &QTimer::timeout, this, &PluginUpdates::tick);
    m_quiet.setInterval(kQuietLookMs);
    connect(&m_quiet, &QTimer::timeout, this, &PluginUpdates::applyWhenQuiet);
    armQuiet(); // what the last start could not put in place
    connect(&catalog(), &plugin::Catalog::changed, this, [this] { evaluate(false); });
    // The list kept from the last time, for hints until a signed one comes.
    if (m_options.source == gallery::kIndexUrl) {
        QFile file(m_options.dataDir + u"/plugin-index.json"_s);
        if (file.open(QIODevice::ReadOnly)) {
            if (std::optional<gallery::Index> index = gallery::parse(file.read(gallery::kMaxIndexBytes), m_options.source, nullptr))
                setIndex(std::move(*index), false);
        }
    }
}

PluginUpdates::~PluginUpdates()
{
    m_cancel->store(true); // a worker's result, should it still come, is let go of
}

QString PluginUpdates::defaultSource()
{
    const QString given = qEnvironmentVariable("WINSHUN_PLUGIN_INDEX");
    return given.isEmpty() ? QString(gallery::kIndexUrl) : given;
}

std::optional<QString> PluginUpdates::publishedTag(const QString& url, const QString& known)
{
    QList<std::pair<QString, QString>> headers;
    if (!known.isEmpty())
        headers.append({u"If-None-Match"_s, known});
    // Only the head is wanted: a body, should one come, ends the call at its first piece.
    const http::Response r = http::stream(url, headers, kTimeoutMs, [](const char*, qsizetype) { return false; });
    if (r.status == 304 && !known.isEmpty())
        return known;
    if (r.status == 200 && !r.etag.isEmpty())
        return r.etag;
    return std::nullopt;
}

QList<updates::Applied> PluginUpdates::prepare(const QString& dataDir, const QString& userDir, QStringView appVersion,
    const std::function<std::pair<bool, QStringList>(const QString&)>& switchOf)
{
    QSettings state(dataDir + u"/update.ini"_s, QSettings::IniFormat);
    return updates::prepare(dataDir + u"/plugin-updates"_s, userDir, state, appVersion, switchOf);
}

plugin::Catalog& PluginUpdates::catalog() const
{
    return m_host ? m_host->catalog() : *m_ownCatalog;
}

// In memory, written off the GUI thread (ini::Store): QSettings' sync may
// wait 30 s for its lock file.
ini::Store& PluginUpdates::state() const
{
    return ini::Store::of(m_options.dataDir + u"/update.ini"_s);
}

QString PluginUpdates::stagingRoot() const
{
    return m_options.dataDir + u"/plugin-updates"_s;
}

bool PluginUpdates::isRunning(const QString& id) const
{
    if (m_running)
        return m_running(id);
    if (!m_host)
        return false;
    const plugin::Host::State::Status s = m_host->state(id).status;
    return s == plugin::Host::State::Status::Running || s == plugin::Host::State::Status::Starting;
}

bool PluginUpdates::showsWindow(quint32 pid)
{
    struct Look {
        DWORD pid;
        bool found = false;
    } look {pid};
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto* look = reinterpret_cast<Look*>(param);
            DWORD owner = 0;
            ::GetWindowThreadProcessId(hwnd, &owner);
            if (owner != look->pid || !::IsWindowVisible(hwnd))
                return TRUE;
            RECT r {};
            if (::GetWindowRect(hwnd, &r) && r.right > r.left && r.bottom > r.top) {
                look->found = true;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&look));
    return look.found;
}

bool PluginUpdates::isQuiet(const QString& id) const
{
    if (m_quietOf)
        return m_quietOf(id);
    if (!m_host || !m_host->quiet(id))
        return false;
    const quint32 pid = m_host->state(id).pid;
    return pid != 0 && !showsWindow(pid);
}

QStringList PluginUpdates::stagedIds() const
{
    return state().childKeys(key("Staged"));
}

void PluginUpdates::armQuiet()
{
    if (m_target.isEmpty() && !stagedIds().isEmpty()) {
        if (!m_quiet.isActive())
            m_quiet.start();
    } else
        m_quiet.stop();
}

bool PluginUpdates::hasUserPlugins() const
{
    return std::ranges::any_of(catalog().entries(), [](const plugin::Entry& e) { return e.source == plugin::Entry::Source::User; });
}

updates::Policy PluginUpdates::policy() const
{
    return {m_automatic, m_developerMode, m_trusted, judgedFor()};
}

updates::Installed PluginUpdates::installedOf(const plugin::Entry& entry) const
{
    updates::Installed in;
    in.local = gallery::localOf(catalog(), m_options.bundledDir, entry.id);
    in.manifest = entry.manifest ? &*entry.manifest : nullptr;
    in.developerCopy = updates::developerCopy(entry.dir);
    const auto [enabled, confirmed] = m_switches.value(entry.id);
    in.enabled = enabled;
    in.paid = knownPaid(entry.id);
    in.confirmed = confirmed;
    return in;
}

updates::History PluginUpdates::historyOf(const QString& id) const
{
    const ini::Store& s = state();
    updates::History h;
    h.widened = s.value(key("Widened", id)).toString();
    h.dismissed = s.value(key("Dismissed", id)).toString();
    h.failedVersion = s.value(key("Failed", id)).toString();
    h.failedAt = s.value(key("FailedAt", id)).toDateTime();
    return h;
}

void PluginUpdates::armTimers()
{
    if (!checks()) {
        m_hourly.stop();
        m_first.stop();
    } else if (!m_hourly.isActive()) {
        m_hourly.start();
        m_first.start(kFirstCheckMs);
    }
}

void PluginUpdates::setAutomatic(bool on)
{
    if (m_automatic == on && m_hourly.isActive() == checks())
        return;
    const bool switched = m_automatic != on;
    m_automatic = on;
    if (switched)
        emit automaticChanged();
    armTimers();
    evaluate(false);
    // What waited for the user that the list held now allows without asking
    // (turned on in the settings): checked soon, whatever the list's tag says.
    if (switched && on
        && std::any_of(m_verdicts.cbegin(), m_verdicts.cend(), [](const Verdict& v) { return v.decision.action == updates::Action::Install; })) {
        m_recheck = true;
        m_first.start(kFirstCheckMs);
    }
}

void PluginUpdates::setChecks(bool on)
{
    if (m_checks == on)
        return;
    m_checks = on;
    armTimers();
}

void PluginUpdates::setPolicy(bool developerMode, const QList<PluginConfig>& plugins)
{
    m_developerMode = developerMode;
    m_switches.clear();
    for (const PluginConfig& c : plugins)
        m_switches.insert(c.id, {c.enabled, c.confirmed});
    evaluate(false);
}

void PluginUpdates::setBusy(std::function<bool()> busy)
{
    m_busy = std::move(busy);
}

void PluginUpdates::setRunning(std::function<bool(const QString&)> running)
{
    m_running = std::move(running);
}

void PluginUpdates::setQuiet(std::function<bool(const QString&)> quiet)
{
    m_quietOf = std::move(quiet);
}

bool PluginUpdates::follow(const QString& appVersion)
{
    if (!m_automatic || m_developerMode || appVersion.isEmpty() || plugin::compareVersions(appVersion, m_options.appVersion) <= 0
        || !hasUserPlugins())
        return false;
    m_target = appVersion;
    m_followPending = true;
    m_followTotal = m_queue.size() + (m_working ? 1 : 0);
    m_followDone = 0;
    if (!m_working) {
        m_followItemSize = 0;
        m_followReceived.reset();
    }
    armQuiet(); // nothing is put in place now: the next start does it
    qInfo().noquote() << "Plugin updates: WinShun" << appVersion << "is being installed, the plugins come along";
    evaluate(false);
    startCheck(); // a list of now: plugins are often published with the release
    emit followProgressChanged();
    return true;
}

void PluginUpdates::unfollow()
{
    if (m_target.isEmpty())
        return;
    qInfo().noquote() << "Plugin updates: WinShun stays" << m_options.appVersion << "- judged for it again";
    m_target.clear();
    m_followPending = false;
    m_followTotal = 0;
    m_followDone = 0;
    m_followItemSize = 0;
    m_followReceived.reset();
    emit followProgressChanged();
    evaluate(false);
    applyStaged(); // what this version cannot run goes; plugins not running get theirs now
    armQuiet();
}

PluginUpdates::FollowProgress PluginUpdates::followProgress() const
{
    FollowProgress p;
    p.checking = m_checking;
    p.total = m_followTotal;
    if (m_working && m_followTotal > 0) {
        p.current = std::min(m_followDone + 1, m_followTotal);
        p.itemSize = m_followItemSize;
        p.received = m_followReceived ? m_followReceived->load(std::memory_order_relaxed) : 0;
    }
    return p;
}

void PluginUpdates::settleFollow()
{
    if (!m_followPending || m_checking || m_working || !m_queue.isEmpty())
        return;
    m_followPending = false;
    m_followTotal = 0;
    m_followDone = 0;
    m_followItemSize = 0;
    m_followReceived.reset();
    emit followProgressChanged();
    qInfo().noquote() << "Plugin updates: ready for WinShun" << m_target;
    emit followed();
}

void PluginUpdates::setList(const QByteArray& bytes)
{
    std::optional<gallery::Index> index = gallery::parse(bytes, m_options.source, nullptr);
    if (!index)
        return;
    const bool newer = offersNewer(*index);
    if (!m_trusted) // a checked list is better than a hint
        setIndex(std::move(*index), false);
    // The list moved on since the check (or none was made this run): checked
    // now, so that what it allows goes in by itself, as after any check,
    // rather than showing as waiting for the user until the next one.
    if (newer && !m_checking && hasUserPlugins()) {
        qInfo().noquote() << "Plugin updates: the library tab's list has newer versions: checking now";
        startCheck();
    }
}

bool PluginUpdates::offersNewer(const gallery::Index& index) const
{
    for (const plugin::Entry& e : catalog().entries()) {
        if (e.source != plugin::Entry::Source::User || !e.manifest)
            continue;
        const gallery::Item* item = index.find(e.id);
        if (!item)
            continue;
        const gallery::Item* known = m_trusted ? m_index.find(e.id) : nullptr;
        if (plugin::compareVersions(item->version, known ? known->version : e.manifest->version) > 0)
            return true;
    }
    return false;
}

int PluginUpdates::count() const
{
    return m_count;
}

QString PluginUpdates::stagedVersion(const QString& id) const
{
    return state().value(key("Staged", id)).toString();
}

QString PluginUpdates::problem(const QString& id) const
{
    return m_problems.value(id);
}

QStringList PluginUpdates::more(const QString& id) const
{
    return m_verdicts.value(id).decision.more;
}

bool PluginUpdates::knownPaid(const QString& id) const
{
    return state().value(key("Paid", id)).toBool();
}

void PluginUpdates::recordPricing(const QString& id, bool paid)
{
    ini::Store& s = state();
    if (paid)
        s.setValue(key("Paid", id), true);
    else
        s.remove(key("Paid", id));
    evaluate(false);
}

bool PluginUpdates::claim(const QString& id)
{
    if (m_claims.contains(id))
        return false;
    m_claims.insert(id);
    return true;
}

void PluginUpdates::release(const QString& id)
{
    m_claims.remove(id);
}

bool PluginUpdates::claimed(const QString& id) const
{
    return m_claims.contains(id);
}

void PluginUpdates::clearStage(const QString& id)
{
    ini::Store& s = state();
    const QString dir = s.value(key("StagedDir", id)).toString();
    if (!dir.isEmpty() && QFileInfo::exists(dir) && !QFileInfo(dir).isJunction() && !QFileInfo(dir).isSymLink())
        QDir(dir).removeRecursively();
    if (!dir.isEmpty())
        QDir().rmdir(QFileInfo(dir).dir().path()); // the plugin's staging folder, if empty now
    for (const char* what : {"Staged", "StagedFrom", "StagedDir", "StagedTries"})
        s.remove(key(what, id));
    armQuiet();
}

void PluginUpdates::forget(const QString& id, bool keepPricing)
{
    clearStage(id);
    ini::Store& s = state();
    for (const char* what : {"Failed", "FailedAt", "Widened", "Dismissed", "Notified"})
        s.remove(key(what, id));
    if (!keepPricing)
        s.remove(key("Paid", id));
    m_problems.remove(id);
    evaluate(false);
}

void PluginUpdates::dismiss(const QString& id, const QString& version)
{
    ini::Store& s = state();
    s.setValue(key("Dismissed", id), version);
    evaluate(false);
}

void PluginUpdates::recordFailure(const QString& id, const QString& version, const QString& why)
{
    ini::Store& s = state();
    s.setValue(key("Failed", id), version);
    s.setValue(key("FailedAt", id), m_options.now());
    m_problems.insert(id, why);
    qWarning().noquote() << "Plugin updates:" << id << version << "not updated -" << why;
    evaluate(false);
}

void PluginUpdates::recordUpdated(const QString& id, const QString& version, const QString& from)
{
    ini::Store& s = state();
    s.setValue(key("Updated", id), version);
    s.setValue(key("UpdatedFrom", id), from);
    s.setValue(key("UpdatedAt", id), m_options.now());
    for (const char* what : {"Failed", "FailedAt", "Widened"})
        s.remove(key(what, id));
    m_problems.remove(id);
    qInfo().noquote() << "Plugin updates: updated" << id << from << "->" << version;
    evaluate(false);
}

void PluginUpdates::rescan()
{
    catalog().scan();
}

void PluginUpdates::tick()
{
    applyStaged();
    if (!checks() || m_checking || m_probing || m_working)
        return;
    if (m_busy && m_busy())
        return;
    if (!hasUserPlugins())
        return; // nothing of the user's to update: no network
    // Once a day; at once when Win顺 is another version than the one that
    // checked (a newer one may let newer plugins in); when the list held came
    // unchecked (kept from the last run, or the 插件库 tab's) and says
    // something waits; and when 自动更新插件 was just turned on.
    const ini::Store& s = state();
    const QDateTime checked = s.value(key("Checked")).toDateTime();
    const bool due = !checked.isValid() || checked.secsTo(m_options.now()) >= kDaySecs
        || s.value(key("CheckedBy")).toString() != m_options.appVersion
        || (!m_trusted && !m_fetched && (m_count > 0 || m_unconfirmed)) || m_recheck;
    if (!m_options.listTag) {
        if (due)
            startCheck();
        return;
    }
    // Else every beat asks whether the published list changed (a 304 of a
    // few hundred bytes when it did not): a version published after the last
    // check comes within the hour, not the next day. When that cannot be
    // asked (GitHub out of reach: the list comes by a relay or the CNB copy),
    // the daily check alone.
    m_probing = true;
    const QString known = s.value(key("ListTag")).toString();
    QThreadPool::globalInstance()->start([self = QPointer(this), cancel = m_cancel, ask = m_options.listTag, known, due] {
        auto tag = std::make_shared<std::optional<QString>>(ask(known));
        if (cancel->load())
            return;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, tag, known, due] {
            if (!self)
                return;
            self->m_probing = false;
            const bool moved = tag->has_value() && **tag != known;
            if (!due && !moved)
                return;
            if (self->m_checking || self->m_working)
                return;
            if (moved && !due)
                qInfo().noquote() << "Plugin updates: the published list changed: checking now";
            self->m_pendingTag = tag->value_or(QString());
            self->startCheck();
        }, Qt::QueuedConnection);
    });
}

void PluginUpdates::applyWhenQuiet()
{
    if (!m_target.isEmpty())
        return; // Win顺 is updating itself: its next start puts them in place
    applyStaged(); // those whose plugin stopped meanwhile
    if (m_options.idleMs() >= kAwayMs && !m_developerMode) {
        for (const QString& id : stagedIds()) {
            const plugin::Entry* e = catalog().find(id);
            if (!e || claimed(id) || !isRunning(id) || updates::developerCopy(e->dir) || !isQuiet(id))
                continue;
            qInfo().noquote() << "Plugin updates: the user is away and" << id << "does nothing: its new version now";
            applyNow(id); // stopped, swapped, started again as it was (Host: eager ones at once)
        }
    }
    armQuiet();
}

QJsonObject PluginUpdates::facts() const
{
    const ini::Store& s = state();
    const auto time = [&s](const char* what, const QString& id = {}) {
        const QDateTime at = s.value(key(what, id)).toDateTime();
        return at.isValid() ? at.toString(Qt::ISODate) : QString();
    };
    QJsonObject out {{u"automatic"_s, m_automatic}, {u"checks"_s, m_checks}, {u"developer_mode"_s, m_developerMode},
        {u"checked"_s, time("Checked")}, {u"checked_by"_s, s.value(key("CheckedBy")).toString()},
        {u"list_tag"_s, s.value(key("ListTag")).toString()}, {u"count"_s, m_count},
        {u"list"_s, !m_hasIndex ? u"none"_s : !m_trusted ? u"unchecked"_s : m_signed ? u"signed"_s : u"local"_s}};
    if (!m_target.isEmpty())
        out[u"following"_s] = m_target;
    QJsonArray plugins;
    for (const plugin::Entry& e : catalog().entries()) {
        if (e.source != plugin::Entry::Source::User)
            continue;
        QJsonObject p {{u"id"_s, e.id}, {u"installed"_s, e.manifest ? e.manifest->version : QString()}};
        if (const auto it = m_verdicts.constFind(e.id); it != m_verdicts.cend()) {
            p[u"listed"_s] = it->version;
            p[u"verdict"_s] = actionName(it->decision.action);
            p[u"why"_s] = it->decision.why;
        }
        for (const auto& [what, name] : {std::pair {"Staged", "staged"}, std::pair {"Failed", "failed"}, std::pair {"Dismissed", "dismissed"},
                 std::pair {"Widened", "widened"}, std::pair {"Updated", "updated"}, std::pair {"UpdatedFrom", "updated_from"}}) {
            if (const QString value = s.value(key(what, e.id)).toString(); !value.isEmpty())
                p[QLatin1StringView(name)] = value;
        }
        for (const auto& [what, name] : {std::pair {"FailedAt", "failed_at"}, std::pair {"UpdatedAt", "updated_at"}}) {
            if (const QString at = time(what, e.id); !at.isEmpty())
                p[QLatin1StringView(name)] = at;
        }
        plugins.append(p);
    }
    out[u"plugins"_s] = plugins;
    return out;
}

void PluginUpdates::checkNow()
{
    startCheck();
}

void PluginUpdates::startCheck()
{
    if (m_checking)
        return;
    m_checking = true;
    m_recheck = false;
    const gallery::Fetcher fetcher = (!m_target.isEmpty() && !m_customWeb) ? webFetcher(kFollowListTimeoutMs) : m_options.web;
    // A tag just had from the origin (tick): the list from there too.
    const bool originFirst = !m_pendingTag.isEmpty();
    QThreadPool::globalInstance()->start([self = QPointer(this), cancel = m_cancel, source = m_options.source, web = fetcher,
                                             keys = m_options.keys, originFirst] {
        auto list = std::make_shared<updates::SignedList>(updates::fetchSigned(source, web, keys, originFirst));
        if (cancel->load())
            return;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, list] {
            if (self)
                self->finishCheck(*list);
        }, Qt::QueuedConnection);
    });
}

void PluginUpdates::finishCheck(const updates::SignedList& fetched)
{
    m_checking = false;
    const QString tag = std::exchange(m_pendingTag, {});
    const auto settle = qScopeGuard([this] { settleFollow(); });
    if (fetched.list.body.isEmpty()) {
        // Not a check: tried again at the next hourly beat.
        qInfo().noquote() << "Plugin updates: no list from" << m_options.source << "-" << fetched.why;
        return;
    }
    std::optional<gallery::Index> index = gallery::parse(fetched.list.body, m_options.source, nullptr);
    if (!index) {
        qWarning().noquote() << "Plugin updates: the list from" << m_options.source << "makes no sense";
        return;
    }
    m_fetched = true;
    {
        ini::Store& s = state();
        s.setValue(key("Checked"), m_options.now());
        s.setValue(key("CheckedBy"), judgedFor());
        if (!tag.isEmpty())
            s.setValue(key("ListTag"), tag); // the next beats ask against it
    }
    qInfo().noquote() << "Plugin updates: list of" << index->items.size() << "from" << m_options.source
                      << (fetched.trusted ? u"signed by "_s + fetched.key : u"not trusted: "_s + fetched.why);
    if (m_options.source == gallery::kIndexUrl) { // kept for the hints, as the 插件库 tab keeps it
        QDir().mkpath(m_options.dataDir);
        QSaveFile file(m_options.dataDir + u"/plugin-index.json"_s);
        if (!file.open(QIODevice::WriteOnly) || file.write(fetched.list.body) != fetched.list.body.size() || !file.commit())
            qWarning().noquote() << "Plugin updates: the list could not be kept:" << file.errorString();
    }
    m_trusted = false; // setIndex() says
    m_signed = fetched.trusted && !fetched.key.isEmpty() && fetched.key != u"local"_s;
    setIndex(std::move(*index), fetched.trusted);
    startNext();
}

std::optional<gallery::Item> PluginUpdates::signedItem(const QString& id) const
{
    if (!m_trusted || !m_signed)
        return std::nullopt;
    const gallery::Item* item = m_index.find(id);
    return item ? std::optional<gallery::Item>(*item) : std::nullopt;
}

void PluginUpdates::setIndex(gallery::Index index, bool trusted)
{
    m_index = std::move(index);
    m_hasIndex = true;
    m_trusted = trusted;
    if (!trusted)
        m_signed = false;
    evaluate(trusted);
}

// Every plugin of the user's against the list: the counts, the queue of what
// may be installed (`installs`: only right after a checked list came), and the
// one notification a version that wants a yes is owed.
void PluginUpdates::evaluate(bool installs)
{
    m_verdicts.clear();
    if (m_hasIndex) {
        const ini::Store& s = state();
        const QDateTime now = m_options.now();
        for (const plugin::Entry& e : catalog().entries()) {
            if (e.source != plugin::Entry::Source::User)
                continue;
            const gallery::Item* item = m_index.find(e.id);
            if (!item)
                continue;
            const updates::Installed in = installedOf(e);
            Verdict v;
            const updates::History history = historyOf(e.id);
            v.decision = updates::decide(*item, in, policy(), history, now);
            v.version = item->version;
            v.developerCopy = in.developerCopy;
            if (!m_trusted && v.decision.action == updates::Action::Ask) {
                updates::Policy checked = policy();
                checked.trusted = true;
                v.forTheCheck = updates::decide(*item, in, checked, history, now).action == updates::Action::Install;
            }
            m_verdicts.insert(e.id, v);
            if (installs && v.decision.action == updates::Action::Install && s.value(key("Staged", e.id)).toString() != item->version
                && !m_queue.contains(e.id)) {
                m_queue.push_back(e.id);
                if (!m_target.isEmpty())
                    ++m_followTotal;
                qInfo().noquote() << "Plugin updates:" << e.id << v.decision.why;
            }
        }
    }
    int count = 0;
    QSet<QString> waiting;
    QStringList consent;
    QStringList signature;
    bool unconfirmed = false;
    ini::Store& s = state();
    for (auto it = m_verdicts.cbegin(); it != m_verdicts.cend(); ++it) {
        const QString& id = it.key();
        const Verdict& v = it.value();
        const bool dismissed = s.value(key("Dismissed", id)).toString() == v.version;
        // A copy in development (a link, or a .git folder) is the author's to move; no badge for it.
        if (v.decision.action == updates::Action::Ask && !dismissed && !v.developerCopy && s.value(key("Staged", id)).toString() != v.version) {
            // In the list kept from the last run or the 插件库 tab's, not yet
            // checked, one that a check lets in by itself waits for that check
            // (the next beat), not for the user: no badge for a minute. After a
            // check whose list failed its signature it does wait for the user.
            if (v.forTheCheck && !m_fetched) {
                unconfirmed = true;
                continue;
            }
            ++count;
            waiting.insert(id);
            signature.push_back(id + u'=' + v.version);
        }
        if (m_trusted && v.decision.action == updates::Action::Ask && v.decision.needsConsent && !dismissed && !v.developerCopy
            && s.value(key("Notified", id)).toString() != v.version)
            consent.push_back(id);
    }
    signature.sort();
    const QString joined = signature.join(u',');
    const bool differs = joined != m_signature || count != m_count;
    m_signature = joined;
    m_count = count;
    m_waiting = std::move(waiting);
    m_unconfirmed = unconfirmed;
    if (!consent.isEmpty()) {
        consent.sort();
        for (const QString& id : std::as_const(consent))
            s.setValue(key("Notified", id), m_verdicts.value(id).version);
        qInfo().noquote() << "Plugin updates: new permissions to agree to:" << consent.join(u", "_s);
        emit consentNeeded(consent);
    }
    if (differs)
        emit changed();
}

void PluginUpdates::startNext()
{
    if (m_working)
        return;
    while (!m_queue.isEmpty()) {
        const QString id = m_queue.takeFirst();
        const gallery::Item* found = m_index.find(id);
        if (!found || m_verdicts.value(id).decision.action != updates::Action::Install) {
            if (!m_target.isEmpty() && m_followTotal > 0)
                --m_followTotal;
            continue;
        }
        if (claimed(id)) {
            if (!m_target.isEmpty() && m_followTotal > 0)
                --m_followTotal;
            qInfo().noquote() << "Plugin updates:" << id << "is being changed, later";
            continue;
        }
        m_working = true;
        auto received = std::make_shared<std::atomic<qint64>>(0);
        if (!m_target.isEmpty()) {
            m_followItemSize = found->size;
            m_followReceived = received;
            emit followProgressChanged();
        }
        const QString root = stagingRoot();
        QThreadPool::globalInstance()->start([self = QPointer(this), cancel = m_cancel, received, item = *found, web = m_options.web, root] {
            auto d = std::make_shared<Downloaded>();
            d->item = item;
            const gallery::Fetched f = gallery::fetchPackage(item, web, [cancel, received](qint64 got) {
                received->store(got, std::memory_order_relaxed);
                return !cancel->load();
            });
            if (cancel->load())
                return;
            if (f.status != 200 || f.error != 0)
                d->error = u"download failed (%1, %2)"_s.arg(f.status).arg(f.error);
            else if (gallery::check(item, f.body) != gallery::Problem::None)
                d->error = u"the package does not match the list (size or SHA-256)"_s;
            else {
                QString saveError;
                const QString path = gallery::saveTemporary(item, f.body, &saveError);
                if (path.isEmpty())
                    d->error = saveError;
                else {
                    const QString parent = root + u'/' + item.id;
                    QDir().mkpath(parent);
                    d->candidate = plugin::install::inspect(path, parent);
                    QFile::remove(path);
                    if (!d->candidate)
                        d->error = u"the package cannot be read"_s;
                    else if (!d->candidate->manifest) {
                        d->error = d->candidate->error;
                        plugin::install::discard(*d->candidate);
                    }
                }
            }
            QMetaObject::invokeMethod(QCoreApplication::instance(), [self, d] {
                if (self)
                    self->finishDownload(*d);
                else if (d->candidate)
                    plugin::install::discard(*d->candidate);
            }, Qt::QueuedConnection);
        });
        return;
    }
    settleFollow();
}

void PluginUpdates::finishDownload(const Downloaded& downloaded)
{
    m_working = false;
    if (!m_target.isEmpty()) {
        ++m_followDone;
        m_followItemSize = 0;
        m_followReceived.reset();
        emit followProgressChanged();
    }
    const gallery::Item& item = downloaded.item;
    const QString& id = item.id;
    std::optional<plugin::install::Candidate> candidate = downloaded.candidate;
    const auto drop = [&] {
        if (candidate)
            plugin::install::discard(*candidate);
    };
    const auto done = qScopeGuard([&] { startNext(); });

    if (!downloaded.error.isEmpty()) {
        drop();
        recordFailure(id, item.version, downloaded.error);
        return;
    }
    const plugin::Entry* e = catalog().find(id);
    if (!e || e->source != plugin::Entry::Source::User || !e->manifest || !candidate || !candidate->manifest || !m_automatic
        || m_developerMode || updates::developerCopy(e->dir)) {
        drop(); // it changed while the package came: not now
        qInfo().noquote() << "Plugin updates:" << id << "changed meanwhile, not updated now";
        return;
    }
    if (!claim(id)) {
        drop();
        qInfo().noquote() << "Plugin updates:" << id << "is being changed, later";
        return;
    }
    const auto releaseIt = qScopeGuard([&] { release(id); });
    const QString from = e->manifest->version;
    if (const QString& needs = candidate->manifest->minWinShun; !needs.isEmpty() && plugin::compareVersions(needs, judgedFor()) > 0) {
        // Fetched for a Win顺 update that did not come about (unfollow): not
        // a failure of the package, which the next update takes along again.
        drop();
        qInfo().noquote() << "Plugin updates:" << id << item.version << "needs WinShun" << needs << "- not now";
        return;
    }
    const auto [enabled, confirmed] = m_switches.value(id);
    if (const QString why = updates::review(*e->manifest, *candidate->manifest, id, item.version, judgedFor(), confirmed, enabled);
        !why.isEmpty()) {
        const bool wider = candidate->manifest->id == id && candidate->manifest->version == item.version
            && !updates::widening(*e->manifest, *candidate->manifest, confirmed, enabled).isEmpty();
        drop();
        if (wider) { // asks for more than the list said: not again until a newer one
            ini::Store& s = state();
            s.setValue(key("Widened", id), item.version);
            m_problems.insert(id, why);
            qWarning().noquote() << "Plugin updates:" << id << item.version << "package" << why;
            evaluate(false);
        } else
            recordFailure(id, item.version, why);
        return;
    }
    // Kept aside: for the version of Win顺 coming (its first start puts it
    // in place), or until the running plugin stops or is quiet.
    if (const bool following = !m_target.isEmpty(); following || isRunning(id)) {
        ini::Store& s = state();
        if (const QString error = updates::stage(*candidate, from, s); !error.isEmpty()) {
            drop();
            recordFailure(id, item.version, error);
            return;
        }
        qInfo().noquote() << "Plugin updates:" << id << item.version
                          << (following ? u"kept for WinShun "_s + m_target : u"is running, kept until it stops or is quiet"_s);
        armQuiet();
        evaluate(false);
        emit changed();
        return;
    }
    QString placeError;
    if (plugin::install::place(*candidate, m_options.userDir, &placeError).isEmpty()) {
        drop();
        recordFailure(id, item.version, placeError);
        return;
    }
    drop(); // the folder moved in: nothing left to remove
    clearStage(id);
    catalog().scan();
    recordUpdated(id, item.version, from);
}

// The versions kept aside, of plugins that are not running now. Not while
// Win顺 updates itself: those are for the version coming.
void PluginUpdates::applyStaged()
{
    if (!m_target.isEmpty())
        return;
    for (const QString& id : stagedIds()) {
        if (claimed(id) || isRunning(id))
            continue;
        const plugin::Entry* e = catalog().find(id);
        const ini::Store& s = state();
        const QString version = s.value(key("Staged", id)).toString();
        const QString from = s.value(key("StagedFrom", id)).toString();
        const QString dir = s.value(key("StagedDir", id)).toString();
        if (!e || e->source != plugin::Entry::Source::User || !e->manifest || plugin::compareVersions(e->manifest->version, from) != 0) {
            qInfo().noquote() << "Plugin updates: dropped the staged" << id << version << "- the plugin is not as it was";
            clearStage(id);
            continue;
        }
        if (m_developerMode || updates::developerCopy(e->dir))
            continue;
        if (!claim(id))
            continue;
        const auto releaseIt = qScopeGuard([&] { release(id); });
        std::optional<plugin::install::Candidate> candidate = plugin::install::adopt(dir);
        const auto [enabled, confirmed] = m_switches.value(id);
        QString why;
        if (!candidate || !candidate->manifest)
            why = u"the staged folder is gone"_s;
        else
            why = updates::review(*e->manifest, *candidate->manifest, id, version, m_options.appVersion, confirmed, enabled);
        if (!why.isEmpty()) {
            qInfo().noquote() << "Plugin updates: dropped the staged" << id << version << "-" << why;
            clearStage(id);
            continue;
        }
        QString placeError;
        if (plugin::install::place(*candidate, m_options.userDir, &placeError).isEmpty()) {
            qWarning().noquote() << "Plugin updates: could not apply the staged" << id << version << "-" << placeError;
            continue; // the next beat, or the next start
        }
        clearStage(id);
        catalog().scan();
        recordUpdated(id, version, from);
    }
}

QString PluginUpdates::applyNow(const QString& id)
{
    const ini::Store& s = state();
    const QString version = s.value(key("Staged", id)).toString();
    const QString dir = s.value(key("StagedDir", id)).toString();
    if (version.isEmpty())
        return tr("没有等着更新的版本");
    if (!m_target.isEmpty())
        return tr("Win顺 正在更新，重新打开时这个插件一起换上新版本");
    const plugin::Entry* e = catalog().find(id);
    if (!e || e->source != plugin::Entry::Source::User || !e->manifest) {
        clearStage(id);
        return tr("这个插件已经不在了");
    }
    if (!claim(id))
        return tr("正在更新这个插件，稍后再试");
    const auto releaseIt = qScopeGuard([&] { release(id); });
    const QString from = e->manifest->version;
    std::optional<plugin::install::Candidate> candidate = plugin::install::adopt(dir);
    const auto [enabled, confirmed] = m_switches.value(id);
    QString why;
    if (!candidate || !candidate->manifest)
        why = u"the staged folder is gone"_s;
    else
        why = updates::review(*e->manifest, *candidate->manifest, id, version, m_options.appVersion, confirmed, enabled);
    if (why.isEmpty()) {
        if (m_host) {
            why = updates::replace(*m_host, *candidate, m_options.userDir); // the program is asked to leave first
        } else {
            plugin::install::place(*candidate, m_options.userDir, &why);
            plugin::install::discard(*candidate);
        }
    }
    clearStage(id);
    catalog().scan();
    if (!why.isEmpty()) {
        recordFailure(id, version, why);
        return why;
    }
    recordUpdated(id, version, from);
    return {};
}

} // namespace ws

#include "moc_PluginUpdates.cpp"
