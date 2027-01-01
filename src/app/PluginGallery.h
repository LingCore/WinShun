#pragma once

// The 插件 page's 插件库 tab: the plugins the WinShun-plugins repository
// publishes (plugin::gallery), each with what it is here -- 安装, 更新到,
// 已安装, 随 Win顺 自带, 需要更新 Win顺 -- and installing one: the package
// downloaded (one at a time, with its progress, cancellable), checked
// against the list, then handed to the page's own install
// (PluginSettings::installFrom), which asks what it always asks. The explicit
// install-and-enable action continues to the normal permission dialog. The list is fetched only when the
// tab is opened (once in a while) or 刷新 is pressed; the last good copy is
// kept (plugin-index.json in the data folder) and shown meanwhile. With
// WINSHUN_PLUGIN_INDEX set (an address or a file), that list instead, and
// nothing kept.

#include "Gallery.h"
#include "PluginInstalled.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace ws {

class PluginSettings;
class PluginUpdates;

// The list's plugins, filtered by `shown` (the delegates stay while the
// filter changes).
class PluginGalleryModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS

public:
    struct Row {
        QString id;
        QString name;
        QString description;
        QString reviewLabel;
        bool unreviewed = false;
        bool closedSource = false;
        QString pricingModel; // free | freemium | paid
        bool paid = false; // freemium or paid
        QString pricingTag; // compact tag on the tile, e.g. "含付费 · ¥19", "¥29 买断"
        QString pricingTip; // tooltip on the pricing tag
        QString pricingSummary; // full transparent description for the "i" tip
        QString purchaseUrl; // https:// external purchase/license page
        QString sponsorUrl; // https:// optional sponsor/donation page
        bool pricingUpgrade = false; // update changes from free to freemium/paid: asks before updating
        QString author;
        QString homepage; // its page on the web, to look at before installing; empty: none given, or not an http(s) address
        QString version; // the list's
        QString icon; // an image URL: the installed copy's icon, else the plugins' glyph
        QStringList keywords;
        QVariantList permissions; // [{text, risky}]
        QString needs; // what has to be installed first ("需要 Python 3"); empty: nothing
        bool needsMissing = false; // ... and it is not on this computer
        QString stage; // install | update | installed | bundled | app (needs a newer Win顺)
        QString installedVersion; // the user's copy's
        QString minWinShun;
        bool busy = false; // being downloaded
        double progress = 0; // 0–1
        QString problem; // why the last install from here did not happen
        bool shown = true; // fits the filter (and, with updatesOnly, has a newer version to go to), and not put away
        bool hidden = false; // put away as 不感兴趣 and not installed (GitHub #442)
        bool updatable = false; // the user's copy, not Win顺's own and not a copy in development, with a newer version in the list
        bool needsYou = false; // ... and the background service counts it (badge, 插件 page notice): what 只看可更新 shows
        bool allUpdate = false; // ... and 全部更新 may do it: nothing staged, no new permissions, not a copy in development
        QString staged; // a newer version kept aside for the next start (empty: none)
        QString morePermissions; // the permissions the list's version adds to the installed one, named; empty: none
        bool hasReadme = false; // the list names its README: 说明 shows it before installing (GitHub #304)
        bool readmeBusy = false; // ... and it is on its way
        bool hasNotes = false; // the list says what changed in its version: 更新内容 (GitHub #337)
        bool installed = false; // installed locally (user copy or bundled)
        bool pluginEnabled = false; // the installed copy is currently enabled
        bool settingsWindow = false; // the installed copy opens its own standalone settings window
        QString installs; // "1,021 次安装": about how many times it is installed; empty: no count (one that comes with Win顺)
        QString installCount; // the number alone, "1,021", as the tile shows it by the name
        QStringList categories; // the kinds it is listed under (gallery::kCategories)
        plugin::gallery::Rank rank; // what 排序 orders it by
        QString words; // what the filter looks in: the id, the names, descriptions, keywords and kinds, lower-cased
        friend bool operator==(const Row&, const Row&) = default;
    };
    enum Role {
        IdRole = Qt::UserRole + 1,
        NameRole,
        DescriptionRole,
        ReviewLabelRole,
        UnreviewedRole,
        AuthorRole,
        HomepageRole,
        VersionRole,
        IconRole,
        KeywordsRole,
        PermissionsRole,
        NeedsRole,
        NeedsMissingRole,
        StageRole,
        InstalledVersionRole,
        MinWinShunRole,
        BusyRole,
        ProgressRole,
        ProblemRole,
        ShownRole,
        StagedRole,
        MorePermissionsRole,
        HasReadmeRole,
        ReadmeBusyRole,
        HasNotesRole,
        InstalledRole,
        PluginEnabledRole,
        SettingsWindowRole,
        HiddenRole,
        InstallsRole,
        InstallCountRole,
        OfficialRole, // Win顺's own (plugin::officialPluginId): the green 官方 tag
        ClosedSourceRole,
        PricingModelRole,
        PaidRole,
        PricingTagRole,
        PricingTipRole,
        PricingSummaryRole,
        PurchaseUrlRole,
        SponsorUrlRole,
        PricingUpgradeRole,
    };

    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // As many rows as before are changed in place, only the roles that
    // differ announced: the same plugins in another order (排序) rebind the
    // tiles there are, rather than make them all again. Another number of
    // rows resets the list.
    void setRows(std::vector<Row> rows);
    void setProgress(const QString& id, double progress); // a download's, often: that row alone
    const std::vector<Row>& rows() const { return m_rows; }

private:
    std::vector<Row> m_rows;
};

class PluginGallery : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by PluginSettings")
    Q_PROPERTY(ws::PluginGalleryModel* list READ list CONSTANT FINAL)
    Q_PROPERTY(int count READ count NOTIFY listChanged FINAL)
    Q_PROPERTY(int shownCount READ shownCount NOTIFY listChanged FINAL) // those that fit the filter
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged FINAL)
    // The kinds of plugin to list alone: [{key, label}] of those the list's
    // plugins are of, in gallery::kCategories' order, then 其他 for those of
    // none; empty when the list names no kinds (an older list).
    Q_PROPERTY(QVariantList categories READ categories NOTIFY listChanged FINAL)
    Q_PROPERTY(QString category READ category WRITE setCategory NOTIFY categoryChanged FINAL) // the kind listed alone; empty: all
    Q_PROPERTY(bool officialOnly READ officialOnly WRITE setOfficialOnly NOTIFY officialOnlyChanged FINAL) // 只看官方: Win顺's own alone
    Q_PROPERTY(bool hasOfficial READ hasOfficial NOTIFY listChanged FINAL) // at least one official plugin in the list
    Q_PROPERTY(bool freeOnly READ freeOnly WRITE setFreeOnly NOTIFY freeOnlyChanged FINAL) // 只看免费: exclude paid/freemium plugins
    Q_PROPERTY(bool hasPaid READ hasPaid NOTIFY listChanged FINAL) // at least one paid/freemium plugin in the list
    Q_PROPERTY(bool hasHiddenMatches READ hasHiddenMatches NOTIFY listChanged FINAL) // matching rows exist, all put away as 不感兴趣
    // 排序: installs (the most installed first), newest (the last listed) or updated; kept in the settings.
    Q_PROPERTY(QString order READ order WRITE setOrder NOTIFY orderChanged FINAL)
    // Only the plugins with a newer version (the tray line and the badge lead here).
    Q_PROPERTY(bool updatesOnly READ updatesOnly WRITE setUpdatesOnly NOTIFY updatesOnlyChanged FINAL)
    // 不感兴趣 (GitHub #442): how many the user put away, and the view of those alone, to bring one back.
    Q_PROPERTY(int hiddenCount READ hiddenCount NOTIFY listChanged FINAL)
    Q_PROPERTY(bool hiddenOnly READ hiddenOnly WRITE setHiddenOnly NOTIFY hiddenOnlyChanged FINAL)
    // The tab is on show: the list is read from the copy kept, and fetched
    // when this run has not fetched it lately.
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(bool fetching READ fetching NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged FINAL) // how many, from when, or that it is being fetched
    Q_PROPERTY(QString problem READ problem NOTIFY stateChanged FINAL) // why the last fetch failed; empty when it did not
    // ... and it is that GitHub could not be reached: the page offers the proxy setting (GitHub #84).
    Q_PROPERTY(bool problemIsConnection READ problemIsConnection NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool downloading READ downloading NOTIFY stateChanged FINAL) // a package is on its way (one at a time)
    // The nav badge: updates waiting for the user (the background service's count; in the preview, the rows with a newer version).
    Q_PROPERTY(int updateCount READ updateCount NOTIFY updateCountChanged FINAL)
    Q_PROPERTY(int updatableCount READ updatableCount NOTIFY listChanged FINAL) // those 全部更新 would do
    Q_PROPERTY(bool automaticUpdates READ automaticUpdates NOTIFY stateChanged FINAL) // the 自动更新 switch: with it off every update waits for the user
    Q_PROPERTY(bool updatingAll READ updatingAll NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString updateStatus READ updateStatus NOTIFY stateChanged FINAL) // 全部更新: how far it is, then what came of it
    Q_PROPERTY(bool updateFailed READ updateFailed NOTIFY stateChanged FINAL) // ... and some were not updated

public:
    explicit PluginGallery(PluginSettings* settings);
    ~PluginGallery() override;

    PluginGalleryModel* list() { return &m_list; }
    int count() const { return static_cast<int>(m_list.rows().size()); }
    int shownCount() const;
    QString filter() const { return m_filter; }
    void setFilter(const QString& filter);
    QVariantList categories() const { return m_categories; }
    QString category() const { return m_category; }
    void setCategory(const QString& category);
    bool officialOnly() const { return m_officialOnly; }
    void setOfficialOnly(bool on);
    bool hasOfficial() const { return m_hasOfficial; }
    bool freeOnly() const { return m_freeOnly; }
    void setFreeOnly(bool on);
    bool hasPaid() const { return m_hasPaid; }
    bool hasHiddenMatches() const { return m_hasHiddenMatches; }
    QString order() const;
    void setOrder(const QString& order);
    bool updatesOnly() const { return m_updatesOnly; }
    void setUpdatesOnly(bool on);
    int hiddenCount() const;
    bool hiddenOnly() const { return m_hiddenOnly; }
    void setHiddenOnly(bool on);
    void setUpdates(PluginUpdates* updates); // the background updates hear each list fetched here
    bool active() const { return m_active; }
    void setActive(bool on);
    bool fetching() const { return m_fetching; }
    QString status() const;
    QString problem() const { return m_problem; }
    bool problemIsConnection() const { return m_problemIsConnection; }
    bool downloading() const { return !m_downloadId.isEmpty(); }
    int updateCount() const;
    int updatableCount() const;
    bool automaticUpdates() const;
    bool updatingAll() const { return m_updatingAll; }
    QString updateStatus() const { return m_updateStatus; }
    bool updateFailed() const { return !m_updateFailures.isEmpty(); }

    Q_INVOKABLE void refresh(); // 刷新
    Q_INVOKABLE void setHidden(const QString& id, bool hidden); // 不感兴趣, 恢复显示: kept in the settings
    Q_INVOKABLE void install(const QString& id); // 安装, 更新到
    Q_INVOKABLE void installAndEnable(const QString& id); // the library's explicit install-and-enable action
    Q_INVOKABLE void cancel(const QString& id); // the download
    Q_INVOKABLE void readList(); // the list kept from the last fetch, if not read yet (the 插件 page's notice counts from it)
    Q_INVOKABLE void updateAll(); // 全部更新: the ones that need no new permission, one after the other
    Q_INVOKABLE void applyNow(const QString& id); // 立即更新: a version kept aside for the next start, now
    Q_INVOKABLE void openRepository(); // 看看怎么投稿
    Q_INVOKABLE void openReadme(const QString& id); // the entry's 说明: its README, fetched and shown as the installed ones' is (GitHub #304)
    Q_INVOKABLE void openNotes(const QString& id); // 更新内容: what changed in the list's version (GitHub #337)
    Q_INVOKABLE void openHomepage(const QString& id); // the entry's 主页: the plugin's own page, in the browser (GitHub #248)
    Q_INVOKABLE void openPurchaseUrl(const QString& id); // the entry's 获取授权: external https:// purchase/license page
    Q_INVOKABLE void openSponsorUrl(const QString& id); // the entry's 赞赏作者: external https:// sponsor/donation page
    Q_INVOKABLE void openSettings(const QString& id); // the installed plugin's own standalone settings window (settingsWindow)
    // Uninstalled plugins in the cached/offline library that fit `query` (by
    // name, pinyin, keywords, category or description), best first, at most
    // `max`: [{id, name, description, icon, official, installs}]. Never hits the network.
    Q_INVOKABLE QVariantList findPlugins(const QString& query, int max = 4, bool dark = false);
    static QString formatPricingTag(const plugin::gallery::Pricing& pricing, const QString& locale);
    static QString formatPricingHeadline(const plugin::gallery::Pricing& pricing, const QString& locale);
    // Reads the cached plugin-index.json (else the offline setup's index) with
    // no network I/O. Used by the launcher's help/settings search too.
    static std::optional<plugin::gallery::Index> loadLocalIndex(const QString& cachePath, const QString& appDir);
    // ws plugin install <id> (PluginCommands): as the row's 安装 or 更新到,
    // on the page, where its progress and its questions show; the list is
    // fetched first when this run has not fetched it lately. `done` once:
    // installed, the page asking the user first, or why not.
    void installFor(const QString& id, std::function<void(PluginInstalled)> done);

    // The repository the library lists `id` from ("owner/name"), for where
    // its problems go (PluginSettings, 向作者反馈问题): the list shown, else
    // the copy kept from the last fetch (read once); empty: not listed.
    QString repoOf(const QString& id) const;
    // External https:// purchase and sponsor links from the library (or kept cache),
    // for the installed plugin card's "…" menu.
    QString purchaseUrlOf(const QString& id) const;
    QString sponsorUrlOf(const QString& id) const;

    // The rows again: the list, or what is installed (the catalog), or the
    // language changed.
    void rebuild();
    // Made-up plugins in every state, and no network (the offscreen previews).
    void loadPreview();

signals:
    void listChanged();
    void filterChanged();
    void categoryChanged();
    void officialOnlyChanged();
    void freeOnlyChanged();
    void orderChanged();
    void updatesOnlyChanged();
    void hiddenOnlyChanged();
    void activeChanged();
    void stateChanged();
    void updateCountChanged();
    void indexUpdated(); // a fresh list was fetched and saved to disk

private:
    struct Download;
    static QString categoryLabel(QStringView key); // a kind's name (gallery::kCategories, or 其他)
    void beginInstall(const QString& id, bool enableAfterInstall, bool bulk = false);
    void startFor(const QString& id); // installFor, once the list is here
    void settle(PluginInstalled outcome); // installFor's answer
    void nextUpdate(); // 全部更新's next plugin, or its summary
    void noteUpdate(const QString& id, const QString& problem); // one of them done; empty: updated
    QString source() const; // the list's address or file
    bool keeping() const; // the list is the published one: its copy is kept
    QString cachePath() const;
    void readCache();
    bool useOfflineList(); // the offline setup's list stands in for the published one; false: there is none
    void finishFetch(const QString& source, const plugin::gallery::Fetched& fetched);
    void finishDownload(const QString& id, const Download& download);
    void setRowProgress(const QString& id, double progress);
    QString networkProblem(const plugin::gallery::Fetched& fetched) const;
    static bool connectionFailed(const plugin::gallery::Fetched& fetched); // no answer: the network, the proxy or GitHub

    PluginSettings* m_settings;
    plugin::gallery::Index m_index;
    bool m_hasIndex = false;
    bool m_offlineList = false; // m_index is the offline setup's list: no published one could be had
    QDateTime m_listTime; // when the list shown was fetched (the kept copy's time until this run fetches it)
    QElapsedTimer m_fetchedThisRun; // invalid: not fetched in this run
    bool m_cacheRead = false;
    struct KeptEntry {
        QString repo;
        QString purchaseUrl;
        QString sponsorUrl;
    };
    void ensureKeptMeta() const;
    static QString billingLabel(plugin::gallery::Billing billing);
    mutable std::optional<QHash<QString, KeptEntry>> m_keptMeta; // repoOf / purchaseUrlOf / sponsorUrlOf before the list is read
    bool m_active = false;
    bool m_fetching = false;
    QString m_problem;
    bool m_problemIsConnection = false;
    QString m_filter;
    QString m_category;
    QVariantList m_categories;
    bool m_officialOnly = false;
    bool m_hasOfficial = false;
    bool m_freeOnly = false;
    bool m_hasPaid = false;
    bool m_hasHiddenMatches = false;
    bool m_updatesOnly = false;
    bool m_hiddenOnly = false;
    int m_announcedCount = -1; // updateCount() as last announced
    bool m_updatingAll = false;
    QStringList m_updateQueue;
    int m_updateTotal = 0;
    int m_updateDone = 0; // updated
    QStringList m_updateFailures; // "<name> was not updated: why", for the summary
    QString m_updateStatus;
    QPointer<PluginUpdates> m_updates;
    // The download: its plugin, what stops it, and its number (a result
    // from one cancelled meanwhile is let go of).
    QString m_downloadId;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_generation = 0;
    double m_progress = 0;
    QHash<QString, QString> m_problems; // by plugin: why its last install from here did not happen
    QString m_readmeId; // the plugin whose README is being fetched (one at a time); empty: none
    QString m_installFor; // installFor's plugin, until its answer is given
    std::function<void(PluginInstalled)> m_installDone;
    bool m_preview = false;
    std::vector<PluginGalleryModel::Row> m_previewRows; // loadPreview()'s
    PluginGalleryModel m_list;
};

} // namespace ws
