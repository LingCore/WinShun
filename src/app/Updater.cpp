#include "Updater.h"

#include "Diagnostics.h"
#include "Settings.h"
#include "UpdateDelta.h"
#include "UsageReport.h"
#include "platform/Http.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/Shell.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QOperatingSystemVersion>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUuid>
#include <QVariantMap>

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

// Checked at every start, then every 10 minutes (looked at every 5, so a
// sleeping PC catches up when it wakes), so that a version the publisher
// pushes at once (release::Push::Now) reaches everyone within minutes of
// lcstp.com having it. Cheap: from the second check of a run on, the
// request carries the last answer's ETag, and an unchanged answer is a 304
// without a body.
constexpr auto kInterval = std::chrono::minutes(10);
constexpr auto kLook = std::chrono::minutes(5);
// The packages are 40-60 MB; a hundred times more is no update of ours.
constexpr qint64 kMaxPackageBytes = 400LL << 20;
// Where the downloads page is, for a copy that cannot update itself.
constexpr auto kDownloadsPage = "https://lcstp.com/projects/winshun#downloads";
// The portable copy's new files and its old ones while they are swapped:
// inside the program folder, so on its volume (moves are renames) and
// known to be writable. WinShunUpdate.exe removes both when it is done.
constexpr auto kStageFolder = ".winshun-update-new";
constexpr auto kBackupFolder = ".winshun-update-old";

// Where the checks are remembered: next to the index, not in the settings
// file the user edits. In memory, written off this thread (ini::Store).
ini::Store& state()
{
    return ini::Store::of(Settings::dataDir() + u"\\update.ini"_s);
}

QString appDir()
{
    return QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
}

QString localData()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
}

// The downloads, the helper's copy and the logs (update::updatesFolder):
// %LOCALAPPDATA%\WinShun\Updates, a portable copy's own data\Updates.
QString updatesDir()
{
    static const QString folder = update::updatesFolder(update::installKind(appDir(), !Settings::portableFolder().isEmpty()),
        Settings::profile(), Settings::portableFolder(), localData());
    return folder;
}

// The update service: the latest version for this Windows and package.
// Tests point it at a fake one (WINSHUN_UPDATE_FEED, an http: or https:
// URL; a portable copy adds package=portable when it is not there).
QString feedUrl(bool portable)
{
    QString url = qEnvironmentVariable("WINSHUN_UPDATE_FEED");
    if (url.isEmpty()) {
        const QOperatingSystemVersion os = QOperatingSystemVersion::current();
        url = u"https://lcstp.com/updates/winshun/stable.json?platform=windows&arch=x64&osVersion=%1.%2.%3"_s
                  .arg(os.majorVersion())
                  .arg(os.minorVersion())
                  .arg(os.microVersion());
    }
    if (portable && !url.contains(u"package="_s))
        url += (url.contains(u'?') ? u"&"_s : u"?"_s) + u"package=portable"_s;
    return url;
}

// A fake service on this computer (tests) may send its packages over plain
// http from there too; the real one never does.
bool loopbackHttpAllowed()
{
    const QString custom = qEnvironmentVariable("WINSHUN_UPDATE_FEED");
    return !custom.isEmpty() && release::loopbackHttpUrl(custom);
}

// One argument on a command line: quoted, with the backslashes before the
// closing quote doubled ("C:\" would otherwise escape it).
QString quoted(const QString& path)
{
    QString text = QDir::toNativeSeparators(path);
    qsizetype trailing = 0;
    while (trailing < text.size() && text[text.size() - 1 - trailing] == u'\\')
        ++trailing;
    return u'"' + text + QString(trailing, u'\\') + u'"';
}

using update::helperRunning;

// A download's file name. Named here, not after the service's "name":
// nothing it sends becomes a path.
QString packageFile(const QString& version, const QString& kind)
{
    static const QRegularExpression unsafe(u"[^0-9A-Za-z.\\-]"_s);
    return updatesDir() + u"\\WinShun-%1-x64-%2"_s.arg(QString(version).remove(unsafe), kind);
}

// Delta updates (UpdateDelta.h) unless a test asks for the full package.
bool deltaAllowed()
{
    return !qEnvironmentVariableIsSet("WINSHUN_UPDATE_NODELTA");
}

QString kindName(update::Kind kind)
{
    switch (kind) {
    case update::Kind::AllUsers:
        return u"all-users"_s;
    case update::Kind::CurrentUser:
        return u"current-user"_s;
    case update::Kind::Portable:
        return u"portable"_s;
    case update::Kind::Scoop:
        return u"scoop"_s;
    case update::Kind::None:
        return u"none"_s;
    }
    return {};
}

// Structured lifecycle event for the in-app update: lets a diagnostics bundle
// distinguish a normal wait for plugin updates from a timeout or failure,
// without any file paths or personal data.
void recordInstall(const QString& version, const QString& event, QJsonObject extra = {})
{
    extra.insert(u"version"_s, version);
    extra.insert(u"event"_s, event);
    diagnostics::record(u"update-install"_s, std::move(extra));
}

} // namespace

struct Updater::Job {
    release::Info release;
    release::Asset asset; // what is downloaded: the delta package, or the full one
    release::Asset full; // the full package, should the delta not do
    bool delta = false;
    update::Kind kind = update::Kind::None;
    QString file; // the package, in updatesDir(); a delta's Setup once it is built
    QString deltaDir; // installed, delta: the Setup and its "payload", in updatesDir()
    QString stage; // portable: the new files, unpacked
    QString backup;
    std::atomic<bool> cancel {false};
    std::atomic<qint64> received {0};
    // Held from its check until Setup has ended (or the zip is unpacked):
    // nobody can change it in between.
    update::HeldFile held;
    // A delta's files built for Setup and the Setup itself, held likewise.
    std::vector<std::unique_ptr<update::HeldFile>> holds;
};

Updater::Updater(QObject* parent)
    : QObject(parent)
{
    m_lastChecked = state().value(u"LastChecked"_s).toDateTime();
    m_kind = update::installKind(appDir(), !Settings::portableFolder().isEmpty());
    if (m_kind == update::Kind::Scoop)
        m_scoop = scoop::detect(appDir());
    m_timer.setInterval(kLook);
    connect(&m_timer, &QTimer::timeout, this, &Updater::checkIfDue);
    m_reportTimer.setInterval(1h);
    connect(&m_reportTimer, &QTimer::timeout, this, &Updater::reportIfDue);
    m_progressTimer.setInterval(200);
    connect(&m_progressTimer, &QTimer::timeout, this, [this] {
        if (m_stage == Stage::Downloading && m_job && m_job->received != m_received) {
            m_received = m_job->received;
            emit installChanged();
        } else if (m_stage == Stage::Plugins) {
            refreshPluginProgress();
        }
    });
    m_pluginWait.setSingleShot(true);
    m_pluginWait.setInterval(kPluginWaitMs);
    connect(&m_pluginWait, &QTimer::timeout, this, [this] {
        if (m_stage != Stage::Plugins)
            return;
        const auto waitMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - m_pluginWaitStarted).count();
        recordInstall(m_job ? m_job->release.version : QString(), u"plugins-timeout"_s,
            {{u"wait_ms"_s, static_cast<qint64>(waitMs)}});
        qInfo() << "Update: the plugins were not ready in time, the new version fetches the rest";
        switchOver();
    });
}

void Updater::setPluginsPending(std::function<bool()> pending)
{
    m_pluginsPending = std::move(pending);
}

void Updater::setPluginsProgress(std::function<PluginProgress()> progress)
{
    m_pluginsProgress = std::move(progress);
}

void Updater::refreshPluginProgress()
{
    if (m_stage != Stage::Plugins || !m_pluginsProgress)
        return;
    const PluginProgress p = m_pluginsProgress();
    const int index = p.checking ? 0 : p.current;
    const int count = p.checking ? 0 : p.total;
    const qint64 received = count > 0 ? p.received : 0;
    const qint64 total = count > 0 ? p.itemSize : 0;
    if (index == m_pluginIndex && count == m_pluginCount && received == m_received && total == m_total)
        return;
    m_pluginIndex = index;
    m_pluginCount = count;
    m_received = received;
    m_total = total;
    emit installChanged();
}

void Updater::pluginsReady()
{
    if (m_stage != Stage::Plugins)
        return;
    const auto waitMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - m_pluginWaitStarted).count();
    recordInstall(m_job ? m_job->release.version : QString(), u"plugins-ready"_s,
        {{u"wait_ms"_s, static_cast<qint64>(waitMs)}});
    switchOver();
}

void Updater::afterStart()
{
    // After the tray icon is up, which shows the notice.
    QTimer::singleShot(3s, this, [this] {
        reportLastUpdate();
        cleanUp();
    });
}

Updater::~Updater()
{
    if (m_job)
        m_job->cancel = true;
}

QString Updater::currentVersion() const
{
    return QCoreApplication::applicationVersion();
}

bool Updater::skipped() const
{
    return m_release && state().value(u"SkippedVersion"_s).toString() == m_release->version;
}

QString Updater::summary() const
{
    return m_release ? release::summary(m_release->notes, m_chinese) : QString();
}

QVariantList Updater::highlights() const
{
    QVariantList list;
    if (!m_release)
        return list;
    for (const release::Highlight& h : release::highlights(m_release->notes, m_chinese))
        list.append(QVariantMap {{u"symbol"_s, h.symbol}, {u"text"_s, h.text}});
    return list;
}

QString Updater::installStage() const
{
    switch (m_stage) {
    case Stage::Idle:
        return {};
    case Stage::Downloading:
        return u"downloading"_s;
    case Stage::Verifying:
        return u"verifying"_s;
    case Stage::Plugins:
        return u"plugins"_s;
    case Stage::Installing:
        return u"installing"_s;
    }
    return {};
}

double Updater::installProgress() const
{
    return m_total > 0 ? std::clamp(static_cast<double>(m_received) / static_cast<double>(m_total), 0.0, 1.0) : 0.0;
}

void Updater::setAutomatic(bool on)
{
    if (!on) {
        m_timer.stop();
        return;
    }
    if (m_timer.isActive())
        return;
    m_timer.start();
    // Right after logging in the network may not be up yet.
    QTimer::singleShot(20s, this, &Updater::checkIfDue);
}

void Updater::setReporting(bool on)
{
    if (!on) {
        m_reportTimer.stop();
        return;
    }
    if (m_reportTimer.isActive())
        return;
    m_reportTimer.start();
    // After the update check's 20 s: the network has had its time to come up.
    QTimer::singleShot(30s, this, &Updater::reportIfDue);
}

void Updater::reportIfDue()
{
    if (!m_reportTimer.isActive() || m_reporting)
        return; // turned off meanwhile, or one on its way
    const QDate today = QDate::currentDate();
    if (!usage::due(state().value(u"Usage/LastReport"_s).toDate(), today))
        return;
    const QString url = usage::reportUrl(feedUrl(false));
    if (url.isEmpty())
        return;
    // Remembered before it is sent: a failure waits for tomorrow, as
    // MacShun's does, rather than asking again every hour of a day offline.
    state().setValue(u"Usage/LastReport"_s, today);
    m_reporting = true;
    const QOperatingSystemVersion os = QOperatingSystemVersion::current();
    const QString osVersion = u"%1.%2.%3"_s.arg(os.majorVersion()).arg(os.minorVersion()).arg(os.microVersion());
    const QString version = currentVersion();
    QThreadPool::globalInstance()->start([self = QPointer(this), url, osVersion, version] {
        const QString id = usage::installId(usage::kProject, usage::machineGuid());
        int status = 0;
        if (!id.isEmpty()) {
            const QByteArray body = usage::reportBody(id, version, osVersion);
            status = http::post(url, {{u"Content-Type"_s, u"application/json"_s}}, body, 15000, 4096).status;
        }
        QMetaObject::invokeMethod(qApp, [self, status, hasId = !id.isEmpty()] {
            if (!self)
                return;
            self->m_reporting = false;
            if (!hasId)
                qInfo().noquote() << "Usage report: no machine identifier, not sent";
            else if (status < 200 || status >= 300)
                qInfo().noquote() << "Usage report not taken:" << status;
        }, Qt::QueuedConnection);
    });
}

void Updater::fetchUserCounts()
{
    if (m_userCountsAsked.isValid() && m_userCountsAsked.secsTo(QDateTime::currentDateTime()) < 600)
        return;
    const QString url = usage::projectsUrl(feedUrl(false));
    if (url.isEmpty())
        return;
    m_userCountsAsked = QDateTime::currentDateTime();
    QThreadPool::globalInstance()->start([self = QPointer(this), url] {
        const http::Response response = http::get(url, {}, 15000, 1 << 20);
        const QHash<QString, int> counts = response.status == 200 ? usage::userCounts(response.body) : QHash<QString, int>();
        QMetaObject::invokeMethod(qApp, [self, counts, status = response.status] {
            if (!self)
                return;
            if (status != 200) {
                self->m_userCountsAsked = {}; // the next opening asks again
                return;
            }
            QVariantMap map;
            for (auto it = counts.begin(); it != counts.end(); ++it)
                map.insert(it.key(), it.value());
            if (map != self->m_userCounts) {
                self->m_userCounts = map;
                emit self->userCountsChanged();
            }
        }, Qt::QueuedConnection);
    });
}

void Updater::setChinese(bool chinese)
{
    if (m_chinese == chinese)
        return;
    m_chinese = chinese;
    emit changed();
}

void Updater::checkIfDue()
{
    if (!m_timer.isActive())
        return; // turned off meanwhile
    const bool due = !m_checkedThisRun || !m_lastChecked.isValid()
        || m_lastChecked.secsTo(QDateTime::currentDateTime()) >= std::chrono::seconds(kInterval).count();
    if (due)
        check(false);
}

void Updater::check(bool manual)
{
    if (m_checking || (manual && m_stage != Stage::Idle))
        return;
    m_checking = true;
    if (manual) {
        // Do not offer the previous package while checking, or report it as
        // current if the request fails. A 304 needs that same cached answer.
        m_release.reset();
        m_etag.clear();
        m_problem.clear();
        if (!m_installProblem.isEmpty()) {
            m_installProblem.clear();
            emit installChanged();
        }
    }
    emit changed();

    // Scoop installs the portable zip.
    const QString url = feedUrl(m_kind == update::Kind::Portable || m_kind == update::Kind::Scoop);
    // The answer this run already has, unless the user asks: a 304 then.
    QList<std::pair<QString, QString>> headers;
    if (!manual && m_checkedThisRun && !m_etag.isEmpty())
        headers.append({u"If-None-Match"_s, m_etag});
    QThreadPool::globalInstance()->start([self = QPointer(this), url, headers, manual] {
        const http::Response response = http::get(url, headers, 20000, 1 << 20);
        QMetaObject::invokeMethod(qApp, [self, response, manual] {
            if (self)
                self->finishCheck(response.status, response.body, response.error, response.etag, manual);
        }, Qt::QueuedConnection);
    });
}

void Updater::finishCheck(int status, const QByteArray& body, unsigned long error, const QString& etag, bool manual)
{
    m_checking = false;
    if (status == 304 && m_checkedThisRun) {
        // Nothing new since the last answer; a normal version's turn
        // (release::announceDue) may have come meanwhile.
        m_failedHow.clear();
        m_lastChecked = QDateTime::currentDateTime();
        state().setValue(u"LastChecked"_s, m_lastChecked);
        emit changed();
        announceIfDue();
        return;
    }
    std::optional<release::Info> latest;
    const release::Answer answer = release::judge(status, body, currentVersion(), &latest);
    // What the service said, for a report of "it only finds an older version"
    // (GitHub #487): each check asked for by hand, and the automatic ones
    // whose answer is another than the last (every 10 minutes otherwise).
    const QString said = answer == release::Answer::Invalid ? u"invalid %1 %2"_s.arg(status).arg(error)
                         : latest ? latest->version : u"up to date"_s;
    if (manual || said != m_lastSaid) {
        m_lastSaid = said;
        diagnostics::record(u"update-check"_s,
            {{u"manual"_s, manual}, {u"status"_s, status}, {u"answer"_s, said}, {u"current"_s, currentVersion()},
                {u"installing"_s, m_stage != Stage::Idle}, {u"shown"_s, m_release ? m_release->version : QString()},
                {u"skipped"_s, state().value(u"SkippedVersion"_s).toString()}});
    }
    if (answer == release::Answer::Invalid) {
        QString problem;
        if (status == 403 || status == 429)
            problem = tr("更新服务器暂时不让查（访问太频繁），过一会儿再试。");
        else if (status != 0 && status != 200)
            problem = tr("更新服务器返回了错误（%1）。").arg(status);
        else if (status == 200)
            problem = tr("没看懂更新服务器的回答，过一会儿再试。");
        else if (error == ERROR_WINHTTP_TIMEOUT)
            problem = tr("连接更新服务器超时，请检查网络（或代理）后重试。");
        else
            problem = tr("连不上更新服务器，请检查网络（或代理）后重试。");
        // Once for each way of failing: a PC offline for an evening wrote the
        // same line every five minutes (552 of them in one user's log). Asked
        // for by hand, it is said each time.
        const QString how = u"%1 %2"_s.arg(status).arg(error);
        if (manual || how != std::exchange(m_failedHow, how))
            qWarning().noquote() << "Update check failed:" << status << error
                                 << (manual ? "" : "(said once while it goes on failing so)");
        if (manual)
            m_problem = problem;
        emit changed();
        return;
    }

    m_failedHow.clear(); // answered: the next failure is said again
    m_checkedThisRun = true;
    m_etag = etag;
    m_lastChecked = QDateTime::currentDateTime();
    state().setValue(u"LastChecked"_s, m_lastChecked);
    m_problem.clear();
    if (m_stage != Stage::Idle) { // the version being installed stays the one shown
        emit changed();
        return;
    }
    if (answer == release::Answer::UpToDate) {
        m_release.reset();
        emit changed();
        return;
    }
    m_release = latest;
    // The whole chain without a click, for tools/verify-installed-upgrade.ps1:
    // only from a fake service on this computer (WINSHUN_UPDATE_FEED on the
    // loopback), never the real one.
    if (loopbackHttpAllowed() && qEnvironmentVariableIsSet("WINSHUN_UPDATE_AUTOINSTALL")) {
        emit changed();
        qWarning().noquote() << "Update: installing" << latest->version << "at once (WINSHUN_UPDATE_AUTOINSTALL)";
        install();
        return;
    }
    if (manual) {
        ini::Store& s = state();
        s.setValue(u"PromptedVersion"_s, latest->version);
        s.setValue(u"PromptedAt"_s, QDateTime::currentDateTime());
        emit changed();
        emit found(true);
        return;
    }
    emit changed();
    announceIfDue();
}

bool Updater::urgent() const
{
    return m_release && release::push(m_release->notes) == release::Push::Now;
}

bool Updater::badge() const
{
    if (!m_release)
        return false;
    const ini::Store& s = state();
    return release::badgeVisible(*m_release, rolloutSlot(), QDateTime::currentDateTimeUtc(),
        s.value(u"PromptedVersion"_s).toString(), s.value(u"SkippedVersion"_s).toString());
}

// This copy's moment within a day of a normal version's publishing
// (release::announceDue): drawn once, kept beside the checks.
int Updater::rolloutSlot() const
{
    ini::Store& s = state();
    bool ok = false;
    const int kept = s.value(u"RolloutSlot"_s).toInt(&ok);
    if (ok && kept >= 0 && kept < release::kRolloutSeconds)
        return kept;
    const int slot = static_cast<int>(QRandomGenerator::global()->bounded(release::kRolloutSeconds));
    s.setValue(u"RolloutSlot"_s, slot);
    return slot;
}

// The automatic notice (found(false)): when the version's push says its
// turn has come here, it is wanted or pushed at once, and the reminders
// allow one. The tray badge and the footer's word do not wait for it.
void Updater::announceIfDue()
{
    if (!m_release || m_stage != Stage::Idle)
        return;
    ini::Store& s = state();
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (!release::noticeDue(*m_release, rolloutSlot(), now, s.value(u"PromptedVersion"_s).toString(),
            s.value(u"PromptedAt"_s).toDateTime(), s.value(u"SkippedVersion"_s).toString(),
            !m_noticeShowable || m_noticeShowable(), m_notify, s.value(u"NotifiedAt"_s).toDateTime()))
        return;
    s.setValue(u"PromptedVersion"_s, m_release->version);
    s.setValue(u"PromptedAt"_s, QDateTime::currentDateTime());
    s.setValue(u"NotifiedAt"_s, QDateTime::currentDateTime());
    emit found(false);
}

void Updater::openDownloadPage()
{
    shell::openUrl(release::releasePage(m_release ? m_release->pageUrl : QString()));
}

void Updater::openDownloads()
{
    shell::openUrl(QString::fromLatin1(kDownloadsPage));
}

void Updater::showFoundForPreview(const QString& version, const QString& notes)
{
    release::Info info;
    info.version = version;
    info.notes = notes;
    m_release = info;
    m_kind = update::Kind::AllUsers;
    emit changed();
}

void Updater::showFailedForPreview(const QString& version, const QString& notes, bool blocked)
{
    showFoundForPreview(version, notes);
    if (blocked)
        failBlocked();
    else
        fail(tr("下载的安装包没有通过检查（已删除），没有安装。请重试。"));
}

void Updater::showStageForPreview(const QString& version, const QString& notes, const QString& stage)
{
    showFoundForPreview(version, notes);
    m_installProblem.clear();
    m_progressTimer.stop();
    m_pluginWait.stop();
    m_pluginIndex = 0;
    m_pluginCount = 0;
    m_received = 0;
    m_total = 0;
    if (stage == u"downloading"_s) {
        m_stage = Stage::Downloading;
        m_total = 10LL << 20;
        m_received = 4404019; // ~4.2 MB
    } else if (stage == u"verifying"_s) {
        m_stage = Stage::Verifying;
    } else if (stage == u"plugins"_s) {
        m_stage = Stage::Plugins;
    } else if (stage == u"plugins-downloading"_s) {
        m_stage = Stage::Plugins;
        m_pluginIndex = 1;
        m_pluginCount = 2;
        m_total = 12LL << 20;
        m_received = 4404019; // ~4.2 MB
    } else if (stage == u"installing"_s) {
        m_stage = Stage::Installing;
    } else {
        m_stage = Stage::Idle;
    }
    emit installChanged();
}

void Updater::skip()
{
    if (!m_release)
        return;
    state().setValue(u"SkippedVersion"_s, m_release->version);
    emit changed();
}

void Updater::noteShown()
{
    if (!m_release)
        return;
    ini::Store& s = state();
    if (s.value(u"PromptedVersion"_s).toString() == m_release->version)
        return;
    s.setValue(u"PromptedVersion"_s, m_release->version);
    s.setValue(u"PromptedAt"_s, QDateTime::currentDateTime());
    emit changed();
}

void Updater::setStage(Stage stage)
{
    m_stage = stage;
    if (stage == Stage::Downloading || stage == Stage::Plugins)
        m_progressTimer.start();
    else
        m_progressTimer.stop();
    if (stage == Stage::Plugins) {
        m_pluginIndex = 0;
        m_pluginCount = 0;
        m_received = 0;
        m_total = 0;
        if (m_pluginsProgress) {
            const PluginProgress p = m_pluginsProgress();
            if (!p.checking && p.total > 0) {
                m_pluginIndex = p.current;
                m_pluginCount = p.total;
                m_received = p.received;
                m_total = p.itemSize;
            }
        }
    } else {
        m_pluginIndex = 0;
        m_pluginCount = 0;
    }
    if (stage == Stage::Idle)
        m_job.reset();
    emit installChanged();
}

void Updater::fail(const QString& problem)
{
    if (m_job)
        recordInstall(m_job->release.version, u"failed"_s, {{u"stage"_s, installStage()}, {u"delta"_s, m_job->delta}});
    m_installProblem = problem;
    setStage(Stage::Idle);
}

void Updater::setPending(const QString& version)
{
    // On disk before the program ends for the update: main() waits for the
    // settings writer as it ends.
    ini::Store& s = state();
    if (version.isEmpty()) {
        s.remove(u"PendingVersion"_s);
        s.remove(u"PendingAt"_s);
    } else {
        s.setValue(u"PendingVersion"_s, version);
        s.setValue(u"PendingAt"_s, QDateTime::currentDateTime());
    }
}

void Updater::install()
{
    if (!m_release || m_stage != Stage::Idle)
        return;
    m_installProblem.clear();
    if (m_kind == update::Kind::Scoop) {
        updateWithScoop();
        return;
    }
    // A copy that cannot put an update in place itself: the downloads page,
    // never administrator rights for a portable copy.
    if (m_kind == update::Kind::None) {
        m_installProblem = tr("这份 Win顺 既不是安装版，也不是便携版，没法在这里更新。已打开下载页。");
        emit installChanged();
        shell::openUrl(QString::fromLatin1(kDownloadsPage));
        return;
    }
    if (m_kind == update::Kind::Portable && !update::folderWritable(appDir())) {
        m_installProblem = tr("便携版所在的文件夹（%1）不能写入，没法在这里更新。已打开下载页：请把新的便携包解压到自己能写入的文件夹。")
                               .arg(appDir());
        emit installChanged();
        shell::openUrl(QString::fromLatin1(kDownloadsPage));
        return;
    }
    const release::Package package
        = m_kind == update::Kind::Portable ? release::Package::Portable : release::Package::Setup;
    const std::optional<release::Asset> asset = release::packageAsset(*m_release, package);
    if (!asset || asset->size > kMaxPackageBytes) {
        qWarning() << "Update: no usable asset for" << m_release->version;
        fail(tr("更新服务器给出的安装包信息不完整（没有校验值），为了安全没有下载。请稍后再试。"));
        return;
    }
    if (!QDir().mkpath(updatesDir())) {
        fail(tr("没法创建下载文件夹 %1。").arg(updatesDir()));
        return;
    }

    auto job = std::make_shared<Job>();
    job->release = *m_release;
    job->asset = *asset;
    job->full = *asset;
    job->kind = m_kind;
    job->file = packageFile(job->release.version, package == release::Package::Setup ? u"setup.exe"_s : u"portable.zip"_s);
    job->stage = appDir() + u'\\' + QLatin1StringView(kStageFolder);
    job->backup = appDir() + u'\\' + QLatin1StringView(kBackupFolder);
    // Only the files that changed, when the release has a package for
    // this version: a few MB instead of the whole program.
    if (deltaAllowed()) {
        if (const auto delta = update::delta::offer(*m_release, *asset, currentVersion()); delta && delta->size < asset->size) {
            job->delta = true;
            job->asset = *delta;
            job->file = packageFile(job->release.version, u"delta.zip"_s);
            job->deltaDir = packageFile(job->release.version, u"delta"_s);
        }
    }
    m_job = job;
    // Before the download: one that fails at once comes back to Idle after
    // it, which is what lets the plugins go (installChanged).
    emit installStarted(job->release.version);
    startDownload(job);
}

void Updater::startDownload(const std::shared_ptr<Job>& job)
{
    const QStringList urls = release::downloadUrls(job->asset, loopbackHttpAllowed());
    if (urls.isEmpty()) {
        if (job->delta)
            fallBackToFull(job, u"no download address"_s);
        else
            fail(tr("更新服务器没有给出可用的下载地址，请稍后再试。"));
        return;
    }
    if (job->delta)
        qInfo().noquote() << "Update: delta package" << job->asset.name << job->asset.size << "bytes";
    job->received = 0;
    m_received = 0;
    m_total = job->asset.size;
    setStage(Stage::Downloading);

    QThreadPool::globalInstance()->start([self = QPointer(this), job, urls] {
        const update::DownloadResult result = update::download(job->asset, urls, job->file,
            [job](qint64 received, qint64) {
                job->received = received;
                return !job->cancel;
            });
        QMetaObject::invokeMethod(qApp, [self, job, result] {
            if (self)
                self->downloaded(job, result);
        }, Qt::QueuedConnection);
    });
}

// The delta package did not do (not downloaded, or not fitting the files
// here): the full package then, as if there had been none.
void Updater::fallBackToFull(const std::shared_ptr<Job>& job, const QString& why)
{
    qWarning().noquote() << "Update: the delta package did not do, downloading the full one:" << why;
    job->holds.clear();
    job->held.close();
    QFile::remove(job->file);
    if (!job->deltaDir.isEmpty())
        QDir(job->deltaDir).removeRecursively();
    if (job->kind == update::Kind::Portable && !helperRunning()) {
        QDir(job->stage).removeRecursively();
        job->stage = appDir() + u'\\' + QLatin1StringView(kStageFolder);
    }
    job->delta = false;
    job->asset = job->full;
    job->deltaDir.clear();
    job->file = packageFile(job->release.version, job->kind == update::Kind::Portable ? u"portable.zip"_s : u"setup.exe"_s);
    startDownload(job);
}

void Updater::cancelInstall()
{
    if (!m_job || m_stage != Stage::Downloading)
        return;
    recordInstall(m_job->release.version, u"cancelled"_s, {{u"delta"_s, m_job->delta}});
    m_job->cancel = true;
    m_installProblem.clear();
    setStage(Stage::Idle); // the worker ends by itself and cleans up after it
}

void Updater::skipPluginsWait()
{
    if (m_stage != Stage::Plugins)
        return;
    const auto waitMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - m_pluginWaitStarted).count();
    recordInstall(m_job ? m_job->release.version : QString(), u"plugins-skipped"_s,
        {{u"wait_ms"_s, static_cast<qint64>(waitMs)}});
    qInfo() << "Update: user skipped waiting for plugins, installing now";
    switchOver();
}

void Updater::downloaded(const std::shared_ptr<Job>& job, const update::DownloadResult& result)
{
    if (job != m_job || job->cancel || result.cancelled) {
        QFile::remove(job->file);
        return;
    }
    const QString why = result.failures.join(u'\n');
    if (!result.ok && job->delta) {
        fallBackToFull(job, why);
        return;
    }
    if (!result.ok) {
        qWarning().noquote() << u"Update download failed:\n"_s + why;
        if (result.blocked)
            failBlocked();
        else
            fail(tr("下载没有成功：几个下载地址都连不上，或下载到的文件没有通过校验（已删除）。请检查网络后重试。"));
        return;
    }
    m_received = m_total;
    setStage(Stage::Verifying);
    QThreadPool::globalInstance()->start([self = QPointer(this), job] {
        // Checked again on the file as it is now, held so that it stays so.
        // A new program file is read by the security software first, which
        // may hold it for a while (waited out) or take it away.
        Verdict verdict;
        const auto refused = [&verdict](const QString& what, unsigned long error) {
            verdict.why = u"%1 (Windows error %2)"_s.arg(what).arg(error);
            verdict.blocked = update::blockedOnThisComputer(error);
        };
        const auto checkVersion = [&](const QString& file, const QString& what) {
            unsigned long error = 0;
            const QString version = update::fileVersion(file, &error, update::kHoldWait, &job->cancel);
            if (version.isEmpty() && error != 0)
                refused(u"cannot read the version of %1"_s.arg(what), error);
            else if (!release::sameVersion(version, job->release.version))
                verdict.why = u"%1 is version %2, not %3"_s.arg(what, version, job->release.version);
        };
        QByteArray bytes;
        const bool portable = job->kind == update::Kind::Portable;
        if (!job->held.open(job->file, update::kHoldWait, &job->cancel)) {
            refused(u"cannot hold the file"_s, job->held.error());
        } else if (const QByteArray digest = job->held.sha256(portable || job->delta ? &bytes : nullptr, kMaxPackageBytes);
                   digest != job->asset.sha256.toLatin1()) {
            // Right when it was downloaded: unreadable now is this computer's doing.
            verdict.blocked = digest.isEmpty();
            verdict.why = digest.isEmpty() ? u"cannot read the file"_s
                                           : u"SHA-256 is %1, not %2"_s.arg(QString::fromLatin1(digest), job->asset.sha256);
        }
        if (verdict.why.isEmpty() && job->delta) {
            // The new version's files from the ones here and the patches,
            // each checked (UpdateDelta.h); held for Setup until it ends.
            job->held.close();
            QFile::remove(job->file); // used: no longer needed
            update::delta::ApplyOptions options;
            options.cancel = &job->cancel;
            if (portable) {
                if (!helperRunning())
                    job->stage = update::prepareStageFolder(job->stage); // left by an update that did not finish
                verdict.why = update::delta::apply(bytes, appDir(), job->stage, options);
                if (verdict.why.isEmpty())
                    checkVersion(job->stage + u"\\WinShun.exe"_s, u"WinShun.exe"_s);
            } else {
                QDir(job->deltaDir).removeRecursively();
                options.setupTarget = job->deltaDir + u"\\WinShun-setup.exe"_s;
                options.hold = &job->holds;
                if (job->kind == update::Kind::CurrentUser)
                    options.skip = {u"WinShunService.exe"_s}; // Setup leaves it out for the user alone
                verdict.why = update::delta::apply(bytes, appDir(), job->deltaDir + u"\\payload"_s, options);
                if (verdict.why.isEmpty()) {
                    job->file = options.setupTarget;
                    checkVersion(job->file, u"Setup"_s);
                }
            }
            bytes.clear();
            if (job->cancel && verdict.why.isEmpty())
                verdict.why = u"cancelled"_s;
            QMetaObject::invokeMethod(qApp, [self, job, verdict] {
                if (self)
                    self->verified(job, verdict);
            }, Qt::QueuedConnection);
            return;
        }
        // Where a publisher check belongs once the packages are signed: the
        // certificate (its thumbprint) fixed in this program, and
        // WinVerifyTrust on the held file compared with it, never with
        // anything the service's answer names (whoever could change that
        // could name their own). They are not signed yet, so nothing is
        // checked here: what makes them trustworthy is https to lcstp.com,
        // the SHA-256 it gave and the version below.
        if (verdict.why.isEmpty() && !portable)
            checkVersion(job->file, u"Setup"_s);
        if (verdict.why.isEmpty() && portable) {
            if (!helperRunning())
                job->stage = update::prepareStageFolder(job->stage); // left by an update that did not finish
            bool writeFailed = false;
            verdict.why = update::unpackPortable(bytes, job->stage, &writeFailed);
            verdict.blocked = writeFailed;
            bytes.clear();
            job->held.close();
            QFile::remove(job->file); // unpacked: no longer needed
            if (verdict.why.isEmpty())
                checkVersion(job->stage + u"\\WinShun.exe"_s, u"WinShun.exe"_s);
        }
        if (job->cancel && verdict.why.isEmpty())
            verdict.why = u"cancelled"_s;
        QMetaObject::invokeMethod(qApp, [self, job, verdict] {
            if (self)
                self->verified(job, verdict);
        }, Qt::QueuedConnection);
    });
}

void Updater::verified(const std::shared_ptr<Job>& job, const Verdict& verdict)
{
    const auto discard = [job] {
        job->holds.clear();
        job->held.close();
        QFile::remove(job->file);
        if (!job->deltaDir.isEmpty())
            QDir(job->deltaDir).removeRecursively();
        if (job->kind == update::Kind::Portable)
            QDir(job->stage).removeRecursively();
    };
    if (job != m_job || job->cancel) {
        discard();
        return;
    }
    if (!verdict.why.isEmpty() && job->delta) {
        fallBackToFull(job, verdict.why);
        return;
    }
    if (!verdict.why.isEmpty()) {
        qWarning().noquote() << "Update check of the package failed:" << verdict.why;
        discard();
        if (verdict.blocked)
            failBlocked();
        else
            fail(tr("下载的安装包没有通过检查（已删除），没有安装。请重试。"));
        return;
    }
    // The plugins coming along, when still on their way: one restart for both.
    if (m_pluginsPending && m_pluginsPending()) {
        m_pluginWaitStarted = std::chrono::steady_clock::now();
        recordInstall(job->release.version, u"plugins-wait"_s, {{u"delta"_s, job->delta}});
        setStage(Stage::Plugins);
        m_pluginWait.start();
        return;
    }
    switchOver();
}

void Updater::switchOver()
{
    m_pluginWait.stop();
    const std::shared_ptr<Job> job = m_job;
    if (!job || job->cancel)
        return;
    recordInstall(job->release.version, u"installing"_s, {{u"kind"_s, kindName(job->kind)}, {u"delta"_s, job->delta}});
    setStage(Stage::Installing);
    if (job->kind == update::Kind::Portable)
        runPortableSwap(job);
    else
        runSetup(job);
}

// The package was right, but something on this computer took it away or
// kept Win顺 from it: as good as always security software, to which a new
// unsigned program from the internet is suspect. Retrying can do (a scan
// that took longer than kHoldWait); else the package by hand.
void Updater::failBlocked()
{
    fail(tr("更新已经下载好，但被这台电脑上的程序拦下了（多半是安全软件删除、隔离或一直占着它），这次没有更新，旧版本照常可用。可以在安全软件里放行后重试，或打开下载页手动下载。"));
}

void Updater::runSetup(const std::shared_ptr<Job>& job)
{
    // The way this copy was installed. Not elevated here, also for all
    // users: Setup asks for administrator rights itself, and keeps the
    // user's own for its [Run] entries (runasoriginaluser: Win顺, its
    // autostart task). Started elevated, it would have no other rights to
    // give them, and Win顺 would come back as administrator (GitHub #21).
    // It closes Win顺 itself (--quit: the usual way out, which saves the
    // index, settings and clipboard), installs, re-registers the index
    // service and starts the new version in the tray ([Run] --background,
    // which a silent Setup runs too).
    const QString log = updatesDir() + u"\\setup.log"_s;
    const QString args = u"/SILENT /SUPPRESSMSGBOXES /NORESTART /SP- %1 /LOG=%2"_s.arg(
        job->kind == update::Kind::AllUsers ? u"/ALLUSERS"_s : u"/CURRENTUSER"_s, quoted(log));
    setPending(job->release.version);
    update::rememberElevation(Settings::dataDir(), integrity::processElevated()); // #363
    shell::StartFailure failure;
    auto setup = std::make_shared<win32::UniqueHandle>(
        shell::startUnelevated(QDir::toNativeSeparators(job->file).toStdWString(), args.toStdWString(), {}, &failure));
    if (!setup->valid()) {
        qWarning() << "Update: Setup did not start:" << (failure.step ? failure.step : "?") << "error" << failure.error;
        setPending({});
        job->held.close();
        job->holds.clear();
        QFile::remove(job->file);
        if (!job->deltaDir.isEmpty())
            QDir(job->deltaDir).removeRecursively();
        if (update::blockedOnThisComputer(failure.error))
            failBlocked(); // refused to run (ERROR_VIRUS_INFECTED, ACCESS_DENIED by a policy or security software)
        else
            fail(tr("安装程序没能启动，旧版本照常可用。请重试。"));
        return;
    }
    // A Setup that fails after it has closed Win顺 starts nothing: the
    // helper, outside the program folder, starts the installed copy then.
    const QString helper = updatesDir() + u"\\WinShunUpdate.exe"_s;
    QFile::remove(helper);
    if (QFile::copy(appDir() + u"\\WinShunUpdate.exe"_s, helper)) {
        const QString helperArgs = u"--watch-setup --pid %1 --start %2 --log %3"_s.arg(::GetProcessId(setup->get()))
                                       .arg(quoted(appDir() + u"\\WinShun.exe"_s), quoted(updatesDir() + u"\\update.log"_s));
        if (!shell::startUnelevated(helper.toStdWString(), helperArgs.toStdWString()).valid())
            qWarning() << "Update: the helper did not start" << ::GetLastError();
    }
    // Setup ending while Win顺 still runs did not get far: the prompt
    // declined, refused (InitializeSetup), or failed before closing it.
    // A thread of its own, not the pool's: Setup normally ends this process
    // while it waits, and the pool would hold up the exit until Setup ends.
    std::thread([self = QPointer(this), setup] {
        ::WaitForSingleObject(setup->get(), INFINITE);
        DWORD code = 0;
        ::GetExitCodeProcess(setup->get(), &code);
        if (QCoreApplication* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(app, [self, code] {
                if (self)
                    self->setupEnded(code);
            }, Qt::QueuedConnection);
    }).detach();
}

void Updater::setupEnded(unsigned long exitCode)
{
    if (!m_job)
        return;
    recordInstall(m_job->release.version, u"setup-ended"_s, {{u"exit_code"_s, static_cast<qint64>(exitCode)}});
    qWarning() << "Update: Setup ended with" << exitCode << "while this version still runs";
    setPending({});
    m_job->held.close();
    m_job->holds.clear();
    QFile::remove(m_job->file);
    if (!m_job->deltaDir.isEmpty())
        QDir(m_job->deltaDir).removeRecursively();
    if (exitCode == 0) {
        setStage(Stage::Idle);
        return;
    }
    // Inno Setup: 1 it could not start, 2 cancelled before installing (also
    // the administrator prompt declined), 5 PrepareToInstall stopped.
    fail(tr("没有安装（安装程序退出代码 %1，可能是在系统提示里选了“否”）。旧版本照常可用，可以重试。").arg(exitCode));
}

void Updater::runPortableSwap(const std::shared_ptr<Job>& job)
{
    const auto give_up = [this, job](const QString& problem) {
        setPending({});
        QDir(job->stage).removeRecursively();
        fail(problem);
    };
    // A copy of the one helper file, run from outside the folder it replaces.
    const QString helper = updatesDir() + u"\\WinShunUpdate.exe"_s;
    QFile::remove(helper);
    if (!QFile::copy(appDir() + u"\\WinShunUpdate.exe"_s, helper)) {
        give_up(tr("便携版里缺少 WinShunUpdate.exe，没法在这里更新。请从下载页下载新的便携包。"));
        return;
    }
    const QString ready = u"Local\\WinShun.UpdateReady.%1.%2"_s.arg(::GetCurrentProcessId())
                              .arg(QUuid::createUuid().toString(QUuid::Id128));
    const HANDLE event = ::CreateEventW(nullptr, TRUE, FALSE, reinterpret_cast<const wchar_t*>(ready.utf16()));
    if (!event) {
        give_up(tr("更新助手没能启动，旧版本照常可用。请重试。"));
        return;
    }
    setPending(job->release.version);
    update::rememberElevation(Settings::dataDir(), integrity::processElevated()); // #363
    const QString args = u"--portable --pid %1 --ready %2 --app %3 --stage %4 --backup %5 --log %6"_s
                             .arg(::GetCurrentProcessId())
                             .arg(ready, quoted(appDir()), quoted(job->stage), quoted(job->backup),
                                 quoted(updatesDir() + u"\\update.log"_s));
    auto process = std::make_shared<win32::UniqueHandle>(shell::startUnelevated(helper.toStdWString(), args.toStdWString()));
    if (!process->valid()) {
        ::CloseHandle(event);
        give_up(tr("更新助手没能启动，旧版本照常可用。请重试。"));
        return;
    }
    // It holds this process first; then Win顺 quits the usual way (the
    // index, settings and clipboard saved) and it does the rest.
    QThreadPool::globalInstance()->start([self = QPointer(this), event, process, give_up] {
        const HANDLE both[] = {event, process->get()};
        const DWORD woke = ::WaitForMultipleObjects(2, both, FALSE, 15000);
        const bool held = woke == WAIT_OBJECT_0;
        if (!held)
            ::TerminateProcess(process->get(), 1);
        ::CloseHandle(event);
        QMetaObject::invokeMethod(qApp, [self, held, give_up] {
            if (!self)
                return;
            if (held)
                QCoreApplication::exit(0); // as App::handleCommand("quit")
            else
                give_up(tr("更新助手没有响应，旧版本照常可用。请重试。"));
        }, Qt::QueuedConnection);
    });
}

bool Updater::scoopRuns() const
{
    return m_scoop && !m_scoop->global
        && (QFileInfo::exists(m_scoop->root + u"\\shims\\scoop.ps1"_s)
            || QFileInfo::exists(m_scoop->root + u"\\apps\\scoop\\current\\bin\\scoop.ps1"_s));
}

void Updater::copyScoopCommand()
{
    shell::copyText(scoopCommand());
}

namespace {

// A PowerShell string literal.
QString psQuote(const QString& text)
{
    QString escaped = text;
    escaped.replace(u'\'', u"''"_s);
    return u'\'' + escaped + u'\'';
}

} // namespace

// `scoop update winshun` in a window the user can see: Win顺 has quit first
// (Scoop refuses to update while a process of the app runs, and says so
// without failing), and the new version is started from "current". The
// script waits for this process and for everything else that runs from the
// app's folder (the plugin host, an AI tool's relay). It is judged by the
// version in current\scoop-manifest.json: Scoop's exit code does not tell
// "updated" from "already the latest" or "skipped". PSModulePath is the
// machine's and user's own: one inherited from a PowerShell 7 terminal puts its
// Microsoft.PowerShell.Utility first, and Windows PowerShell then lacks
// Get-FileHash (Scoop's hash check fails). A plain `scoop update`
// goes first, as `scoop update <app>` reads the buckets as they were synced.
void Updater::updateWithScoop()
{
    if (!scoopRuns() || !m_release) {
        m_installProblem = tr("这份 Win顺 要用 Scoop 更新，请在 PowerShell 里运行下面的命令。");
        emit installChanged();
        return;
    }
    const scoop::Install& install = *m_scoop;
    const QString exe = install.current() + u"\\WinShun.exe"_s;
    const QString command = scoop::updateCommand(install);
    const QString script = uR"PS($ErrorActionPreference = 'Continue'
$Host.UI.RawUI.WindowTitle = 'Win顺 - Scoop'
$id = %1; $root = %2; $app = %3; $exe = %4; $before = %5
$appDir = Join-Path $root "apps\$app"
$env:SCOOP = $root
$env:PSModulePath = (('Machine', 'User') | ForEach-Object { [Environment]::GetEnvironmentVariable('PSModulePath', $_) } | Where-Object { $_ }) -join ';'
$scoop = Join-Path $root 'shims\scoop.ps1'
if (-not (Test-Path $scoop)) { $scoop = Join-Path $root 'apps\scoop\current\bin\scoop.ps1' }
function Installed {
  foreach ($n in 'scoop-manifest.json', 'manifest.json') {
    $f = Join-Path $appDir "current\$n"
    if (Test-Path $f) { try { return (Get-Content $f -Raw | ConvertFrom-Json).version } catch {} }
  }
}
function Left { @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$appDir\*" }) }
Write-Host %6
try { Wait-Process -Id $id -Timeout 60 -ErrorAction Stop } catch {}
for ($i = 0; $i -lt 60 -and (Left).Count -gt 0; $i++) { Start-Sleep -Milliseconds 500 }
$ok = $false
if ((Left).Count -gt 0) {
  Write-Host %7 -ForegroundColor Red
  Left | ForEach-Object { Write-Host ("  " + $_.Name + " (" + $_.Id + ")") }
} else {
  Write-Host %8
  & $scoop update
  & $scoop update $app
  $now = Installed
  $ok = $now -and ($now -ne $before)
}
if ($ok) { Write-Host %9 -ForegroundColor Green; Start-Process $exe; Start-Sleep -Seconds 2; exit 0 }
Write-Host ''
Write-Host %10 -ForegroundColor Red
if (Test-Path $exe) { Start-Process $exe }
Read-Host %11 | Out-Null
)PS"_s
        .arg(QString::number(::GetCurrentProcessId()), psQuote(install.root), psQuote(install.name), psQuote(exe),
            psQuote(currentVersion()), psQuote(tr("正在等 Win顺 退出…")),
            psQuote(tr("还有这些程序在 Win顺 的文件夹里运行，Scoop 没法更新（比如 AI 工具启动的 WinShunMcp.exe），请先关掉它们：")),
            psQuote(tr("正在用 Scoop 更新 Win顺…")))
        .arg(psQuote(tr("更新完成，正在重新打开 Win顺。")),
            psQuote(tr("没有更新成功：看上面 Scoop 的提示，或者软件源里还没有新版本。稍后可以在 PowerShell 里运行：%1。原来的 Win顺 会重新打开。").arg(command)),
            psQuote(tr("按 Enter 关闭这个窗口")));
    const QByteArray encoded = QByteArray(reinterpret_cast<const char*>(script.utf16()), script.size() * 2).toBase64();
    wchar_t system[MAX_PATH] {};
    ::GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring powershell = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    const std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + QString::fromLatin1(encoded).toStdWString();
    if (!shell::startUnelevated(powershell, args, install.root.toStdWString()).valid()) {
        m_installProblem = tr("没能打开 PowerShell。请自己运行：%1").arg(command);
        emit installChanged();
        return;
    }
    // The next start tells how it went (reportLastUpdate), as for the others.
    setPending(m_release->version);
    setStage(Stage::Installing);
    QMetaObject::invokeMethod(qApp, [] { QCoreApplication::exit(0); }, Qt::QueuedConnection); // as App::handleCommand("quit")
}

// How the update asked for last time went: this version is the one it
// asked for (or newer), or it is not, and the old one was kept or put back.
void Updater::reportLastUpdate()
{
    const ini::Store& s = state();
    const QString pending = s.value(u"PendingVersion"_s).toString();
    if (pending.isEmpty() || m_stage != Stage::Idle)
        return;
    setPending({});
    const QString current = currentVersion();
    if (release::sameVersion(current, pending) || release::isNewer(current, pending)) {
        recordInstall(pending, u"updated"_s, {{u"current"_s, current}, {u"kind"_s, kindName(m_kind)}});
        emit notice(tr("Win顺 已更新到 %1").arg(current),
            m_pluginsUpdated > 0 ? tr("%n 个插件也一起更新了。设置、索引和剪贴板记录都还在。", "", m_pluginsUpdated)
                                 : tr("设置、索引和剪贴板记录都还在。"));
        return;
    }
    // What held the files, when that was why (GitHub #300): the log of the
    // Setup just run, not one left by an update long ago.
    QString holders;
    std::optional<update::PortableFailure> portableFailure;
    if (m_kind == update::Kind::Portable) {
        if (QFile log(updatesDir() + u"\\update.log"_s);
            QFileInfo(log).lastModified().secsTo(QDateTime::currentDateTime()) < 30 * 60 && log.open(QIODevice::ReadOnly)) {
            if (log.size() > (256 << 10))
                log.seek(log.size() - (256 << 10));
            portableFailure = update::portableUpdateFailure(log.readAll());
            if (portableFailure && !portableFailure->holder.isEmpty())
                holders = portableFailure->holder;
        }
    } else if (QFile log(updatesDir() + u"\\setup.log"_s);
               QFileInfo(log).lastModified().secsTo(QDateTime::currentDateTime()) < 30 * 60 && log.open(QIODevice::ReadOnly)) {
        holders = update::setupBlockedBy(log.readAll());
    }
    QJsonObject details {{u"current"_s, current}, {u"kind"_s, kindName(m_kind)}};
    if (!holders.isEmpty())
        details.insert(u"holders"_s, holders);
    if (portableFailure) {
        if (!portableFailure->stage.isEmpty())
            details.insert(u"stage"_s, portableFailure->stage);
        if (portableFailure->error != 0)
            details.insert(u"error"_s, static_cast<qint64>(portableFailure->error));
    }
    recordInstall(pending, u"not-updated"_s, details);
    qWarning().noquote() << "Update: still" << current << "after trying" << pending << "(" << kindName(m_kind) << ")"
                         << (portableFailure ? u"stage=%1 error=%2"_s.arg(portableFailure->stage).arg(portableFailure->error)
                                             : QString())
                         << (holders.isEmpty() ? QString() : u"holders=%1"_s.arg(holders));
    QString detail;
    if (!holders.isEmpty()) {
        detail = tr("%1 还占着 Win顺 的文件。关掉它（关不掉就重启电脑）再试；现在仍是 %2，照常可用。").arg(holders, current);
    } else if (portableFailure && portableFailure->stage == u"swap"_s && portableFailure->error != 0) {
        detail = tr("替换文件失败（错误 %1，可能是文件被占用或安全软件拦截）。现在仍是 %2，照常可用；如需排查可在设置里导出诊断日志。")
                     .arg(portableFailure->error)
                     .arg(current);
    } else if (portableFailure && (portableFailure->stage == u"start"_s || portableFailure->stage == u"startup"_s)) {
        detail = tr("新版本没能正常启动（代码 %1，可能是安全软件拦截），已自动回退到 %2。如需排查可在设置里导出诊断日志。")
                     .arg(portableFailure->error)
                     .arg(current);
    } else if (portableFailure && portableFailure->stage == u"startup-timeout"_s) {
        detail = tr("新版本启动超时（可能是安全软件拦截），已自动回退到 %1。如需排查可在设置里导出诊断日志。").arg(current);
    } else if (portableFailure && portableFailure->stage == u"wait-exit"_s) {
        detail = tr("旧版 Win顺 退出超时，没有替换文件。请先手动退出 Win顺 再试；现在仍是 %1，如需排查可在设置里导出诊断日志。").arg(current);
    } else if (portableFailure && portableFailure->stage == u"backup"_s) {
        detail = tr("无法准备备份目录（可能是上次残留的备份目录被占用或安全软件拦截）。现在仍是 %1，照常可用；如需排查可在设置里导出诊断日志。").arg(current);
    } else {
        detail = tr("现在仍是 %1，照常可用。可以稍后再试一次。").arg(current);
    }
    emit notice(tr("Win顺 没有更新到 %1").arg(pending), detail);
}

// What earlier updates left: downloads (their Setup may still be ending
// when the new version starts: tried again later), a portable copy's stage
// and backup. Not while the helper is at work. The logs stay.
void Updater::cleanUp()
{
    if (m_stage != Stage::Idle)
        return;
    if (helperRunning()) {
        QTimer::singleShot(1min, this, &Updater::cleanUp);
        return;
    }
    bool all = true;
    QDir updates(updatesDir());
    for (const QFileInfo& entry : updates.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
        if (entry.suffix().compare(u"log"_s, Qt::CaseInsensitive) == 0) {
            if (entry.size() > (1 << 20))
                QFile::remove(entry.absoluteFilePath());
            continue;
        }
        all = QFile::remove(entry.absoluteFilePath()) && all;
    }
    // A delta update's Setup and files (that Setup may still be ending).
    for (const QFileInfo& entry : updates.entryInfoList({u"WinShun-*-x64-delta"_s}, QDir::Dirs | QDir::NoDotAndDotDot))
        all = QDir(entry.absoluteFilePath()).removeRecursively() && all;
    if (m_kind == update::Kind::Portable) {
        const QDir app(appDir());
        const QStringList patterns {QString::fromLatin1(kStageFolder) + u'*', QString::fromLatin1(kBackupFolder) + u'*'};
        for (const QFileInfo& entry : app.entryInfoList(patterns, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)) {
            if (entry.isSymLink() || entry.isJunction())
                continue; // never follow a reparse point into user data
            all = QDir(entry.absoluteFilePath()).removeRecursively() && all;
        }
        // Versions before 0.51 kept a portable copy's downloads on the system drive (GitHub #484).
        if (Settings::isPortableProfile(Settings::profile(), Settings::portableFolder()))
            update::removeStrayUpdates(localData() + u"/WinShun"_s);
    }
    static int retries = 0;
    if (!all && retries++ < 3)
        QTimer::singleShot(2min, this, &Updater::cleanUp);
}

} // namespace ws

#include "moc_Updater.cpp"
