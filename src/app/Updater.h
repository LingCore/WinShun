#pragma once

#include "Release.h"
#include "ScoopInstall.h"
#include "UpdatePackage.h"

#include <QDateTime>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace ws {

// Checking for updates, and putting one in place. The update service
// (lcstp.com, "拾穗发布服务") answers which version is the latest for this
// Windows and package, in the format of GitHub's releases API, with the
// package's size, SHA-256 (read from GitHub by the service) and mirrors.
// The request carries the platform, the Windows version and the package
// kind, nothing personal.
//
// "Download and install": the package is downloaded from the mirrors, then
// GitHub (UpdatePackage: https only, every source checked by size and
// SHA-256), held against changes, hashed again and its version resource
// compared with the release's. The Setup is unsigned: what makes it
// trustworthy is the https answer of lcstp.com, the digest and the version,
// nothing else (see verifyPublisher). Then
// - installed: the Setup runs silently in the mode this copy was installed
//   in (for all users: it asks for administrator rights itself, so that
//   its [Run] starts Win顺 with the user's normal ones); it closes Win顺 the
//   usual way (--quit, which saves), installs, and starts the new version;
// - portable: the zip is unpacked beside the program and checked, then
//   WinShunUpdate.exe (src/updater), run from the Updates folder, waits for
//   Win顺 to quit, swaps the files (never "data"), starts the new version,
//   and rolls back when anything fails;
// - Scoop: Scoop owns the files, so nothing is swapped. A visible PowerShell
//   window waits for Win顺 to quit, runs `scoop update winshun` and starts
//   the new version from "current" (a global install, which needs
//   administrator rights, is shown the command to copy instead).
// The next start compares its version with the one asked for and says how
// it went (notice()). GUI thread only.
class Updater : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT FINAL)
    Q_PROPERTY(bool checking READ checking NOTIFY changed FINAL)
    Q_PROPERTY(bool available READ available NOTIFY changed FINAL) // a newer version is out
    Q_PROPERTY(QString availableVersion READ availableVersion NOTIFY changed FINAL)
    Q_PROPERTY(bool skipped READ skipped NOTIFY changed FINAL) // the user skipped that version
    // The publisher pushed it at once (release::Push::Now): an important update.
    Q_PROPERTY(bool urgent READ urgent NOTIFY changed FINAL)
    // Whether the tray icon should carry an update badge (rollout turn arrived
    // or the user already viewed this version, and not skipped).
    Q_PROPERTY(bool badge READ badge NOTIFY changed FINAL)
    // From its release notes, in the UI language (see release::summary).
    Q_PROPERTY(QString summary READ summary NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList highlights READ highlights NOTIFY changed FINAL) // [{symbol, text}]
    Q_PROPERTY(QString problem READ problem NOTIFY changed FINAL) // why the last manual check failed
    Q_PROPERTY(QDateTime lastChecked READ lastChecked NOTIFY changed FINAL)
    Q_PROPERTY(bool portable READ portable CONSTANT FINAL) // "download and update" rather than "install"
    Q_PROPERTY(bool scoop READ scoop CONSTANT FINAL) // installed by Scoop: updated with `scoop update`
    Q_PROPERTY(bool scoopRuns READ scoopRuns CONSTANT FINAL) // ... and Win顺 can run it (not global, scoop found)
    Q_PROPERTY(QString scoopCommand READ scoopCommand CONSTANT FINAL) // "scoop update winshun"
    // "", "downloading", "verifying", "plugins" (the plugins coming along are
    // still on their way), "installing" (Setup runs, or Win顺 is about to quit)
    Q_PROPERTY(QString installStage READ installStage NOTIFY installChanged FINAL)
    Q_PROPERTY(double installProgress READ installProgress NOTIFY installChanged FINAL) // 0..1 while downloading
    Q_PROPERTY(double downloadedMB READ downloadedMB NOTIFY installChanged FINAL)
    Q_PROPERTY(double packageMB READ packageMB NOTIFY installChanged FINAL)
    // While Stage::Plugins is downloading plugins: 1-based index and total (0 while checking list).
    Q_PROPERTY(int pluginIndex READ pluginIndex NOTIFY installChanged FINAL)
    Q_PROPERTY(int pluginCount READ pluginCount NOTIFY installChanged FINAL)
    Q_PROPERTY(QString installProblem READ installProblem NOTIFY installChanged FINAL) // why the last attempt failed
    // How many computers use each of the author's works, as the 拾穗 service
    // counts them (usage::userCounts): {"winshun": 1234, ...}; empty until
    // fetchUserCounts() has an answer. For the 拾穗计划 page.
    Q_PROPERTY(QVariantMap userCounts READ userCounts NOTIFY userCountsChanged FINAL)

public:
    explicit Updater(QObject* parent = nullptr);
    ~Updater() override;

    QString currentVersion() const;
    bool checking() const { return m_checking; }
    bool available() const { return m_release.has_value(); }
    QString availableVersion() const { return m_release ? m_release->version : QString(); }
    bool skipped() const;
    bool urgent() const;
    bool badge() const;
    QString summary() const;
    QVariantList highlights() const;
    QString problem() const { return m_problem; }
    QDateTime lastChecked() const { return m_lastChecked; }
    bool portable() const { return m_kind == update::Kind::Portable; }
    bool scoop() const { return m_kind == update::Kind::Scoop; }
    bool scoopRuns() const;
    QString scoopCommand() const { return m_scoop ? scoop::updateCommand(*m_scoop) : QString(); }
    QString installStage() const;
    double installProgress() const;
    double downloadedMB() const { return m_received / 1048576.0; }
    double packageMB() const { return m_total / 1048576.0; }
    int pluginIndex() const { return m_pluginIndex; }
    int pluginCount() const { return m_pluginCount; }
    QString installProblem() const { return m_installProblem; }
    QVariantMap userCounts() const { return m_userCounts; }

    void setAutomatic(bool on); // at startup and when the setting changes
    void setNotify(bool on) { m_notify = on; } // 有新版本时弹出通知 (release::noticeDue), likewise
    // At start, once notice() is connected: how the last update went, and
    // what it left removed. (Not for a preview's Updater.)
    void afterStart();
    void setChinese(bool chinese); // which half of the release notes to show
    // The daily usage report (设置 › 常规 › 发送匿名统计): 30 s after it is
    // turned on (at start), then hourly, the day's one report when it is
    // still due (usage::due). Off stops it; nothing more is sent.
    void setReporting(bool on);

    // The plugins coming along with an update (PluginUpdates::follow, from
    // installStarted()): while `pending` says they are still on their way,
    // the package checked waits for pluginsReady() before it is put in
    // place, kPluginWaitMs at most (what is not ready by then the new
    // version fetches itself).
    struct PluginProgress {
        bool checking = false;
        int current = 0; // 1-based while downloading, 0 while checking
        int total = 0;
        qint64 received = 0;
        qint64 itemSize = 0;
    };
    void setPluginsPending(std::function<bool()> pending);
    void setPluginsProgress(std::function<PluginProgress()> progress);
    void refreshPluginProgress();
    void pluginsReady();
    static constexpr int kPluginWaitMs = 60'000;
    // At start, before afterStart(): how many plugins this start put in
    // place that the last one kept aside, for the "updated" notice.
    void setPluginsUpdated(int count) { m_pluginsUpdated = count; }
    // Whether the automatic notice (found(false)) has somewhere to show now.
    // While it has not, none goes out and none is counted: the next check
    // tries again, not the next reminder days later. Not set: always.
    void setNoticeShowable(std::function<bool()> showable) { m_noticeShowable = std::move(showable); }

    // `manual`: the user asked, so a failure is reported and a newer version
    // is always shown (found()), even a skipped one.
    Q_INVOKABLE void check(bool manual);
    Q_INVOKABLE void openDownloadPage(); // the release's page on lcstp.com (never another site)
    Q_INVOKABLE void openDownloads(); // the downloads on lcstp.com: the package by hand, when updating here failed
    Q_INVOKABLE void skip(); // no more reminders for this version; manual checks still show it
    Q_INVOKABLE void noteShown(); // the update dialog opened for the known version: keep the tray badge on until skipped
    Q_INVOKABLE void install(); // download, check and install the newer version
    Q_INVOKABLE void cancelInstall(); // while downloading
    Q_INVOKABLE void skipPluginsWait(); // while waiting for plugins: install Win顺 now
    Q_INVOKABLE void copyScoopCommand(); // for a Scoop copy that cannot run it itself
    // Asks the service for userCounts, when the page showing them opens; at
    // most once in ten minutes. A failure leaves the counts as they were.
    Q_INVOKABLE void fetchUserCounts();
    // --preview-settings --update-notes: a newer version, `notes` its
    // release notes; no network.
    void showFoundForPreview(const QString& version, const QString& notes);
    // --preview-settings --update-failed: such a version whose install
    // failed, blocked here or not.
    void showFailedForPreview(const QString& version, const QString& notes, bool blocked);
    // --preview-settings --update-stages: such a version at one of the
    // install stages ("downloading", "verifying", "plugins", "installing").
    void showStageForPreview(const QString& version, const QString& notes, const QString& stage);

signals:
    void changed();
    void installChanged();
    void userCountsChanged();
    // A newer version: asked for, or an automatic check that should remind.
    void found(bool manual);
    // After an update, at the next start: how it went (a tray notification).
    void notice(const QString& title, const QString& text);
    // install() began to download `version` to put it in place (not for
    // Scoop, which quits at once): the time for the plugins to come along.
    void installStarted(const QString& version);

private:
    enum class Stage { Idle, Downloading, Verifying, Plugins, Installing };
    struct Job; // a download and check under way
    // What the check of a downloaded package found: nothing in `why` when it
    // is good. `blocked`: the trouble was on this computer (the file held,
    // removed or refused, as security software does), not in the package.
    struct Verdict {
        QString why;
        bool blocked = false;
    };

    void checkIfDue();
    void finishCheck(int status, const QByteArray& body, unsigned long error, const QString& etag, bool manual);
    void announceIfDue();
    int rolloutSlot() const;
    void setStage(Stage stage);
    void fail(const QString& problem);
    void startDownload(const std::shared_ptr<Job>& job);
    void fallBackToFull(const std::shared_ptr<Job>& job, const QString& why);
    void downloaded(const std::shared_ptr<Job>& job, const update::DownloadResult& result);
    void verified(const std::shared_ptr<Job>& job, const Verdict& verdict);
    void failBlocked();
    void switchOver(); // the checked package of m_job put in place
    void runSetup(const std::shared_ptr<Job>& job);
    void runPortableSwap(const std::shared_ptr<Job>& job);
    void updateWithScoop();
    void setupEnded(unsigned long exitCode);
    void reportLastUpdate(); // at start
    void cleanUp(); // what earlier updates left
    void setPending(const QString& version);
    void reportIfDue();

    std::optional<release::Info> m_release; // newer than this one
    update::Kind m_kind = update::Kind::None;
    std::optional<scoop::Install> m_scoop; // when m_kind is Scoop
    bool m_checking = false;
    bool m_checkedThisRun = false;
    bool m_notify = false;
    QString m_etag; // of this run's last answer from the service
    QString m_lastSaid; // the answer last written to the journal (update-check)
    // How the last check failed (its status and error), empty once one is
    // answered: said in the log once, not every few minutes of an evening offline.
    QString m_failedHow;
    bool m_chinese = true;
    QString m_problem;
    QDateTime m_lastChecked;
    QTimer m_timer;
    Stage m_stage = Stage::Idle;
    qint64 m_received = 0;
    qint64 m_total = 0;
    int m_pluginIndex = 0;
    int m_pluginCount = 0;
    QString m_installProblem;
    std::shared_ptr<Job> m_job;
    QTimer m_progressTimer; // the download's bytes, shown a few times a second
    std::function<bool()> m_pluginsPending;
    std::function<PluginProgress()> m_pluginsProgress;
    std::function<bool()> m_noticeShowable;
    QTimer m_pluginWait; // kPluginWaitMs, in Stage::Plugins
    std::chrono::steady_clock::time_point m_pluginWaitStarted {};
    int m_pluginsUpdated = 0;
    QTimer m_reportTimer; // the usage report's hourly look
    bool m_reporting = false; // a report on its way
    QVariantMap m_userCounts;
    QDateTime m_userCountsAsked;
};

} // namespace ws
