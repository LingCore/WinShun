#pragma once

// The plugins the user has installed, kept up to date in the background (the
// plugin updates design, §4.2): the plugin library's list is fetched with its
// signature now and then (once a day, soon after Win顺 itself changed
// version, within the hour of the published list changing, and when the
// 插件库 tab shows a newer version than the list checked; while either the
// 自动更新插件 or the 自动检查更新 switch is on), each installed plugin judged
// against it (plugin::updates::decide), and what may be put in place without
// asking is downloaded, checked again and swapped in -- at once when the
// plugin is not running, else kept aside (plugin::updates::stage) until it
// stops, until the user is away and it does nothing (no window of its own,
// nothing asked of it: then it is stopped, swapped and started again), or
// until the next start (prepare), whichever comes first.
// Win顺 updating itself takes the plugins along (follow): the list judged for
// the version coming, and what it allows kept aside for that version's first
// start, so that one restart switches both.
// What needs the user (a newer version that asks for more, an unsigned list,
// a failure, every newer one with 自动更新插件 off) is counted for the badges
// (the settings' 插件, the tray icon) and the tray line, and a version that
// needs a yes to new permissions is told once by a signal.

#include "Download.h"
#include "Gallery.h"
#include "IndexSignature.h"
#include "Updates.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace ws::plugin {
class Catalog;
class Host;
struct Entry;
}

namespace ws::ini {
class Store;
}

namespace ws {

struct PluginConfig;

class PluginUpdates : public QObject {
    Q_OBJECT

public:
    struct Options {
        QString dataDir, userDir, bundledDir;
        QString source; // WINSHUN_PLUGIN_INDEX or gallery::kIndexUrl
        plugin::gallery::Fetcher web; // empty: WinHTTP
        QList<plugin::signing::PublicKey> keys = plugin::signing::indexKeys();
        std::function<QDateTime()> now = [] { return QDateTime::currentDateTime(); };
        QString appVersion; // empty: this build's
        std::function<qint64()> idleMs; // since the user's last key or mouse move; empty: Windows'
        // The published list's tag (its ETag) now, asked with the one known:
        // whether it changed since, at the cost of an answer's head. Nothing
        // when it cannot be learnt. Empty: publishedTag() for the published
        // list, none for another source (the daily check alone).
        std::function<std::optional<QString>(const QString& known)> listTag;
    };
    // How long the user is away before a running plugin's new version is put in place.
    static constexpr qint64 kAwayMs = 10 * 60 * 1000;
    // A window of the process on screen (minimized or on another desktop
    // counts): something of the plugin's the user has open (a picture pinned,
    // a recording's frame, an editor, a pinned window's border).
    static bool showsWindow(quint32 pid);
    // `host` may be null (tests): the catalog is then read here, and nothing is stopped.
    PluginUpdates(plugin::Host* host, Options options, QObject* parent = nullptr);
    ~PluginUpdates() override;

    static QString defaultSource(); // WINSHUN_PLUGIN_INDEX, or the published list
    // `url`'s ETag, asked with If-None-Match `known` (a 304 then, no body):
    // Options::listTag's default. Blocking: off the GUI thread.
    static std::optional<QString> publishedTag(const QString& url, const QString& known);
    // At start, before the Host is made (GUI thread): see plugin::updates::prepare.
    static QList<plugin::updates::Applied> prepare(const QString& dataDir, const QString& userDir, QStringView appVersion,
        const std::function<std::pair<bool, QStringList>(const QString&)>& switchOf);

    bool automatic() const { return m_automatic; }
    void setAutomatic(bool on); // the 自动更新插件 switch: whether installs are allowed (and checks made)
    // The 自动检查更新 switch: checks made with 自动更新插件 off too, so that
    // the user is told of newer versions (counted, not installed).
    void setChecks(bool on);
    void setPolicy(bool developerMode, const QList<PluginConfig>& plugins); // which are on, and what they were allowed
    void setBusy(std::function<bool()> busy); // true: not now (recovery running, Win顺 updating itself)
    void setRunning(std::function<bool(const QString&)> running); // tests; default: the host's state
    // Tests; default: the host says it does nothing (Host::quiet) and its
    // process shows no window (a picture pinned, a recording, an editor).
    void setQuiet(std::function<bool(const QString&)> quiet);

    // Win顺 is about to become `appVersion` (the user is installing it): the
    // list fetched now and judged for that version, and what it allows
    // without asking downloaded and kept aside for that version's first start
    // (prepare), never put in place under this one. followed() once that is
    // done, the list or a package failing included. False when there is
    // nothing to do (the switch off, developer mode, no plugins of the user's).
    bool follow(const QString& appVersion);
    // The update did not come about: judged for this version again, and what
    // was kept aside for the other one that this one cannot run goes.
    void unfollow();
    bool following() const { return m_followPending; } // follow()'s work under way
    struct FollowProgress {
        bool checking = false;
        int current = 0; // 1-based index of the plugin currently downloading, or 0
        int total = 0; // plugins queued for this follow pass
        qint64 received = 0; // bytes downloaded for the current plugin
        qint64 itemSize = 0; // expected bytes of the current plugin
    };
    FollowProgress followProgress() const;
    // The 插件库 tab's list: hints only, never installed from. One with a
    // newer version of a plugin of the user's than the list checked has (or
    // than the one installed, before any) starts a check at once.
    void setList(const QByteArray& bytes);

    int count() const; // badge and tray line
    bool waiting(const QString& id) const { return m_waiting.contains(id); } // one of those counted (what 只看可更新 shows)
    bool idle() const { return !m_checking && !m_probing && !m_working && m_queue.isEmpty(); } // no check or download under way
    QString stagedVersion(const QString& id) const;
    QString problem(const QString& id) const;
    QStringList more(const QString& id) const; // permissions the listed version adds
    bool knownPaid(const QString& id) const; // installed copy was already known/accepted as freemium or paid
    void recordPricing(const QString& id, bool paid); // remember accepted pricing after a library install/update
    bool claim(const QString& id); // false: someone else is changing this plugin
    void release(const QString& id);
    bool claimed(const QString& id) const;
    void forget(const QString& id, bool keepPricing = false); // after an uninstall or a manual install: what is remembered of the plugin goes
    void dismiss(const QString& id, const QString& version); // the user said no to this version
    QString applyNow(const QString& id); // a staged version, now: its program is stopped. Empty or why not
    void checkNow(); // fetches the list (whatever the clock says)
    void rescan(); // the plugins folder was changed by someone else (tests; the app's Host scans itself)
    // The hourly beat: staged versions of plugins that stopped; the check
    // when due (daily, another Win顺, an unchecked list saying something
    // waits, 自动更新插件 just turned on) or when the published list's tag moved.
    void tick();
    // While versions are kept aside (a few minutes apart): those of plugins
    // that stopped, and, the user away for kAwayMs, those of running plugins
    // that are quiet, put in place (the plugin stopped and started again).
    void applyWhenQuiet();
    // For a diagnostics export: the switch, the last check, and each plugin
    // of the user's against the list (versions, verdict, kept aside, failed,
    // last updated). Ids and versions only.
    QJsonObject facts() const;
    // The plugin's entry in the list now held, when that list's signature
    // checked against a published key (not the unsigned local file a
    // development variable may name): what may become a copy run as
    // administrator (plugin::elevation). Nothing otherwise.
    std::optional<plugin::gallery::Item> signedItem(const QString& id) const;
    const plugin::gallery::Fetcher& web() const { return m_options.web; }

signals:
    void changed(); // count() or what the rows show
    void automaticChanged(); // the 自动更新 switch
    void consentNeeded(const QStringList& ids); // enabled plugins whose newer version asks for permissions, once per version
    void followed(); // follow()'s work is done
    void followProgressChanged(); // stage or plugin index/total during follow() changed

private:
    struct Downloaded;
    struct Verdict {
        plugin::updates::Decision decision;
        QString version; // the listed one
        bool developerCopy = false;
        bool forTheCheck = false; // asked only because the list is not checked: a check lets it in by itself
    };
    plugin::Catalog& catalog() const;
    bool checks() const { return m_automatic || m_checks; }
    void armTimers();
    bool offersNewer(const plugin::gallery::Index& index) const; // setList: newer than known for a plugin of the user's
    bool isRunning(const QString& id) const;
    bool isQuiet(const QString& id) const;
    QString judgedFor() const { return m_target.isEmpty() ? m_options.appVersion : m_target; } // the Win顺 version the list is judged for
    QStringList stagedIds() const;
    void armQuiet(); // applyWhenQuiet's timer runs while something is kept aside
    void settleFollow(); // followed(), once nothing is left to do for it
    plugin::updates::Installed installedOf(const plugin::Entry& entry) const;
    plugin::updates::Policy policy() const;
    plugin::updates::History historyOf(const QString& id) const;
    void startCheck();
    void finishCheck(const plugin::updates::SignedList& fetched);
    void setIndex(plugin::gallery::Index index, bool trusted);
    void evaluate(bool installs);
    void startNext();
    void finishDownload(const Downloaded& d);
    void applyStaged();
    void recordFailure(const QString& id, const QString& version, const QString& why);
    void recordUpdated(const QString& id, const QString& version, const QString& from);
    void clearStage(const QString& id);
    ini::Store& state() const; // update.ini
    QString stagingRoot() const;
    bool hasUserPlugins() const;

    plugin::Host* m_host;
    Options m_options;
    std::unique_ptr<plugin::Catalog> m_ownCatalog; // without a host
    QTimer m_hourly;
    QTimer m_first;
    QTimer m_quiet; // applyWhenQuiet
    QString m_target; // follow(): the Win顺 version coming
    bool m_followPending = false;
    bool m_customWeb = false;
    int m_followTotal = 0;
    int m_followDone = 0;
    qint64 m_followItemSize = 0;
    std::shared_ptr<std::atomic<qint64>> m_followReceived;
    bool m_automatic = false;
    bool m_checks = false; // 自动检查更新
    bool m_recheck = false; // the next beat checks whatever the tag says (自动更新插件 turned on)
    bool m_probing = false; // the list's tag asked for
    bool m_fetched = false; // a check brought a list this run (trusted or not)
    QString m_pendingTag; // the tag the check under way was started for: kept once it succeeds
    bool m_developerMode = false;
    QHash<QString, std::pair<bool, QStringList>> m_switches; // id -> enabled, confirmed
    std::function<bool()> m_busy;
    std::function<bool(const QString&)> m_running;
    std::function<bool(const QString&)> m_quietOf;
    plugin::gallery::Index m_index;
    bool m_hasIndex = false;
    bool m_trusted = false; // the list now held checked against a key
    bool m_signed = false; // ... and that by a signature (not "local")
    QHash<QString, Verdict> m_verdicts;
    QHash<QString, QString> m_problems; // id -> why its last try failed (this run)
    QString m_signature; // of the verdicts shown, to tell when they changed
    int m_count = 0;
    QSet<QString> m_waiting; // the ids behind m_count
    bool m_unconfirmed = false; // newer versions in a list kept or hinted, not counted: they wait for a check, not the user
    QSet<QString> m_claims;
    QStringList m_queue;
    bool m_checking = false;
    bool m_working = false;
    std::shared_ptr<std::atomic_bool> m_cancel = std::make_shared<std::atomic_bool>(false);
};

} // namespace ws
