#pragma once

// The view-model of the settings window's 插件 page (the plugin design,
// §5.1–5.5): a card per plugin (name, state, switch, keywords, permissions,
// its declared settings), installing and removing plugins, developer mode
// with the log of what goes to and from them, and new plugins from
// templates. What the user sets goes into Settings ([Plugin.<id>]) through
// SettingsEditor, whose commit the app applies (App::applyPlugins);
// passwords go to the Credential Manager (plugin::Secrets), never into the
// INI. Without a host (the offscreen preview: loadPreview) it shows made-up
// plugins. The 插件库 tab's plugins to install are its `gallery`'s.

#include "Install.h"
#include "PluginGallery.h"
#include "PluginInstalled.h"

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <optional>
#include <vector>

namespace ws {

class SettingsEditor;
class PluginUpdates;
struct PluginConfig;

namespace plugin {
class Host;
}

// The cards, one per plugin found.
class PluginListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS

public:
    struct Card {
        QString id;
        QString name;
        QString version;
        QString author;
        QString homepage;
        // Where its problems go (plugin::gallery::issuesAddress): the issues of
        // its author's repository, else its homepage; empty: nowhere known.
        QString feedback;
        // External purchase/license and sponsor links from the library entry (https:// only).
        QString purchaseUrl;
        QString sponsorUrl;
        QString description;
        bool bundled = false;
        QString icon; // an image URL
        bool enabled = false;
        bool usable = true; // false: the manifest is wrong, or the program is missing (`error` says)
        QString status; // where it stands, said for the user
        QString tone; // ok | busy | idle | warn | error (ShareCard's)
        QString error;
        bool crashed = false; // stopped after repeated crashes or start refusals: card offers 重试启动
        // What its running process says of its own work (winshun/status,
        // GitHub #458): a line under the description, a bar when it says
        // how far along, and its buttons [{id, title}]. Empty: nothing.
        QString report;
        QString reportTone; // ok | busy | idle | warn | error
        double progress = -1; // 0…1; below 0: no bar
        QVariantList reportActions;
        bool resident = false;
        QVariantList keywords; // [{command, title, keyword, defaults, conflict, user, hotkey, hotkeyError}]
        QVariantList permissions; // [{name, text, enforced, note}]
        QVariantList settings; // [{key, type, title, hint, value, options, optionIndex; a number's unit, slider, min, max, step, decimals}]
        QStringList otherTerms; // the titles of the rows another choice shows (showWhen): the settings search finds the card by them
        bool hasReadme = false;
        bool settingsWindow = false; // the plugin draws its own settings window (manifest settingsWindow): 设置 on the card
        bool webSearch = false;
        bool hasData = false;
        bool aiExpose = false; // the manifest offers its commands to the AI (ai.expose): the card shows the switch
        bool aiEnabled = true; // the switch: [Plugin.<id>] Ai=
        QString aiNote; // under the switch: the tool names, or why they are not on offer yet
        // The `elevated` permission: "elevated" while Win顺 runs as
        // administrator (a shield by the name, the note its tooltip), "host"
        // while it runs with normal rights on an administrator's account
        // (the note and 以管理员身份重新启动); empty otherwise.
        QString elevation;
        QString elevationNote;
        // A newer version already downloaded, put in place when Win顺 starts
        // again or at 立即更新 (PluginUpdates: its program was running). Empty: none.
        QString staged;
        friend bool operator==(const Card&, const Card&) = default;
    };
    enum Role {
        IdRole = Qt::UserRole + 1,
        NameRole,
        VersionRole,
        AuthorRole,
        HomepageRole,
        DescriptionRole,
        BundledRole,
        IconRole,
        EnabledRole,
        UsableRole,
        StatusRole,
        ToneRole,
        ErrorRole,
        CrashedRole,
        ResidentRole,
        KeywordsRole,
        PermissionsRole,
        SettingsRole,
        HasReadmeRole,
        SettingsWindowRole,
        HasDataRole,
        AiExposeRole,
        AiEnabledRole,
        AiNoteRole,
        WebSearchRole,
        ElevationRole,
        ElevationNoteRole,
        FeedbackRole,
        StagedRole,
        ReportRole,
        ReportToneRole,
        ProgressRole,
        ReportActionsRole,
        OfficialRole, // Win顺's own (plugin::officialPluginId): the green 官方 tag
        PurchaseUrlRole,
        SponsorUrlRole,
    };

    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // The cards as they are now: rows of the same ids are changed in
    // place (the delegates stay, with what they have unfolded, and only
    // the roles that differ are announced: a status line read every two
    // seconds must not rebuild the boxes being typed in), others reset
    // the list. True when the rows themselves changed.
    bool setCards(std::vector<Card> cards);
    const Card* card(const QString& id) const;

private:
    std::vector<Card> m_cards;
};

// Developer mode's log: the last 500 lines to and from the plugins.
class PluginLogModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS

public:
    struct Line {
        QString time; // "HH:mm:ss.zzz"
        QString plugin;
        QString direction; // → ← stderr ·
        QString summary;
        QString detail;
        int elapsedMs = -1;
    };
    enum Role { TimeRole = Qt::UserRole + 1, PluginRole, DirectionRole, SummaryRole, DetailRole, ElapsedRole };
    static constexpr int kMaxLines = 500;

    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void append(Line line);
    void clear();
    void setFilter(const QString& pluginId); // empty: every plugin
    QString filter() const { return m_filter; }
    QStringList plugins() const; // the ids seen

private:
    bool shown(const Line& line) const { return m_filter.isEmpty() || line.plugin == m_filter; }
    void rebuild();

    std::vector<Line> m_all; // newest last
    std::vector<int> m_shown; // indices into m_all
    QString m_filter;
};

class PluginSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by SettingsEditor")
    Q_PROPERTY(ws::PluginListModel* list READ list CONSTANT FINAL)
    Q_PROPERTY(int count READ count NOTIFY listChanged FINAL)
    Q_PROPERTY(ws::PluginLogModel* log READ log CONSTANT FINAL)
    Q_PROPERTY(QVariantList logPlugins READ logPlugins NOTIFY logPluginsChanged FINAL) // [{id, name}] for the filter
    Q_PROPERTY(QString logFilter READ logFilter WRITE setLogFilter NOTIFY logFilterChanged FINAL)
    Q_PROPERTY(bool developerMode READ developerMode WRITE setDeveloperMode NOTIFY developerModeChanged FINAL)
    // How many resident plugins run at once before the longest unused leaves; 0: no limit (Settings::pluginMaxResident, GitHub #252).
    Q_PROPERTY(int residentLimit READ residentLimit WRITE setResidentLimit NOTIFY residentLimitChanged FINAL)
    // Why plugins may not see the network places the user signed in to in
    // File Explorer (Runner::TokenSource::Restricted); empty when they do.
    Q_PROPERTY(QString restrictedNote READ restrictedNote NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged FINAL) // how the last install or removal went
    Q_PROPERTY(QString recoveryMessage READ recoveryMessage NOTIFY recoveryChanged FINAL)
    Q_PROPERTY(bool recovering READ recovering NOTIFY recoveryChanged FINAL)
    Q_PROPERTY(QString userDir READ userDir NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL) // the page is on show: memory figures are read
    // A card's hotkey recorder has the keyboard (SettingsWindow suspends the global hotkeys).
    Q_PROPERTY(bool recordingHotkey READ recordingHotkey WRITE setRecordingHotkey NOTIFY recordingHotkeyChanged FINAL)
    Q_PROPERTY(QString templateAuthor READ templateAuthor CONSTANT FINAL) // "<author>." of a new plugin's id
    // The made-up plugins of the offscreen preview (loadPreview): no frames, so no animations.
    Q_PROPERTY(bool preview READ preview NOTIFY listChanged FINAL)
    Q_PROPERTY(ws::PluginGallery* gallery READ gallery CONSTANT FINAL) // the 插件库 tab

public:
    explicit PluginSettings(SettingsEditor* editor, QObject* parent = nullptr);
    ~PluginSettings() override;

    void setHost(plugin::Host* host); // the app's; null for none
    void setUpdates(PluginUpdates* updates); // the background updates: told what is changed here, asked before a plugin is
    void setLocale(const QString& locale);
    // Without a host: five made-up plugins in every state, for the
    // offscreen preview of the page (main.cpp --preview-plugins). `elevated`:
    // as if Win顺 ran as administrator, the first two asking for `elevated`.
    void loadPreview(bool elevated = false, int logPlugins = 2, bool hostNormal = false); // `logPlugins`: how many plugins the made-up developer log has lines from

    PluginListModel* list() { return &m_list; }
    int count() const { return m_list.rowCount(); }
    Q_INVOKABLE bool hasPlugin(const QString& id) const;
    // Whether the plugin can open its standalone settings window right now
    // (installed, usable, enabled, and not crashed).
    Q_INVOKABLE bool canShowSettings(const QString& id) const;
    // What the settings search finds the card at `row` by: searchTitles(), the titles of what it
    // holds (its name, commands, settings), counted nearly as a row's own title; searchValues(),
    // descriptions and what the user filled in (the commands' keywords, the sites), at the bottom;
    // searchTerms() both.
    Q_INVOKABLE QStringList searchTitles(int row) const;
    Q_INVOKABLE QStringList searchValues(int row) const;
    Q_INVOKABLE QStringList searchTerms(int row) const;
    // Whether the card at `row` fits the words typed over the installed
    // ones, as the library's filter takes them (gallery::fitsFilter): looked
    // for in its id, its description and searchTerms().
    Q_INVOKABLE bool fitsFilter(int row, const QString& filter) const;
    PluginLogModel* log() { return &m_log; }
    QVariantList logPlugins() const;
    QString logFilter() const { return m_log.filter(); }
    void setLogFilter(const QString& id);
    bool developerMode() const;
    void setDeveloperMode(bool on);
    // The library's plugins put away as 不感兴趣 (Settings::pluginGalleryHidden, GitHub #442), for PluginGallery.
    const QStringList& galleryHidden() const;
    void setGalleryHidden(const QStringList& ids);
    // How the library is ordered (Settings::pluginGalleryOrder), for PluginGallery.
    const QString& galleryOrder() const;
    void setGalleryOrder(const QString& order);
    int residentLimit() const;
    void setResidentLimit(int limit);
    QString restrictedNote() const { return m_restrictedNote; }
    QString message() const { return m_message; }
    QString recoveryMessage() const { return m_recoveryMessage; }
    bool recovering() const { return m_recovering; }
    void setRecoveryState(const QString& message, bool busy = false);
    Q_INVOKABLE void retryRecovery();
    QString userDir() const { return m_userDir; }
    bool active() const { return m_active; }
    bool preview() const { return m_preview != nullptr; }
    void setActive(bool on);
    bool recordingHotkey() const { return m_recordingHotkey; }
    void setRecordingHotkey(bool on);
    QString templateAuthor() const;
    PluginGallery* gallery() { return &m_gallery; }
    // What a permission lets a plugin do, as the cards and the dialog say it.
    static QString permissionText(plugin::Permission p);
    // What the 插件库 tells the install dialog about a package before putting it in place.
    struct LibraryNotice {
        bool unreviewed = false;
        bool closedSource = false;
        bool paid = false;
        bool pricingUpgrade = false;
        QString pricingHeadline;
        QString pricingTrial;
        QString purchaseUrl;
    };
    // install(), for a package downloaded from the 插件库: it must be
    // `expectedId`, and is called `name` in what is said of it.
    PluginInstalled installFrom(const QString& path, const QString& expectedId, const QString& name, bool enableAfterInstall = false,
        const LibraryNotice& notice = {});
    // 全部更新's: the package at `path` put over the installed `id` without a question, when the list's `version` is not
    // wider than what the user allowed (plugin::updates::review). Empty on success, else why not.
    QString installUpdate(const QString& path, const QString& id, const QString& version);

    // The switch: turning on asks first (confirmationNeeded) when the plugin
    // was never confirmed or asks for more permissions than it did.
    Q_INVOKABLE void setEnabled(const QString& id, bool on);
    Q_INVOKABLE void confirmEnable(const QString& id); // the dialog's yes
    Q_INVOKABLE void declineEnable(const QString& id); // its no: one waiting for the OK goes off
    Q_INVOKABLE void setAiEnabled(const QString& id, bool on); // the card's "给 AI 用" switch
    // The card of an `elevated` plugin while Win顺 runs with normal rights
    // (GitHub #288): Win顺 started again as administrator, UAC asks.
    Q_INVOKABLE void restartAsAdministrator() { emit elevatedRestartRequested(); }
    // What the catalog is told of the keywords kept in the settings
    // (Catalog::setKeywordOverrides): "plugin/command" -> the user's words.
    static QHash<QString, QStringList> keywordOverrides(const QList<PluginConfig>& plugins);
    // The user's keywords for a command: words apart by spaces, each one a
    // keyword (plugin::typedKeywords); none: the command has no keyword.
    // The manifest's own typed again is 默认 (resetKeyword). Says why when
    // it is not taken, for the card to show under the box; empty: taken.
    Q_INVOKABLE QString setKeyword(const QString& id, const QString& command, const QString& keyword);
    Q_INVOKABLE void resetKeyword(const QString& id, const QString& command); // back to the manifest's
    // A command's own shortcut (PluginConfig::hotkeys, GitHub #466): pressed
    // anywhere, the launcher opens with the command's keyword typed. None:
    // the command has no shortcut. Whether the keys work is App's to find
    // (applyCommandHotkeys), which says why not through
    // setCommandHotkeyErrors ("plugin/command" -> the reason), shown under
    // the row.
    Q_INVOKABLE void setCommandHotkey(const QString& id, const QString& command, const QString& hotkey);
    void setCommandHotkeyErrors(QHash<QString, QString> errors);
    // plugin -> command -> the shortcut the plugin keeps in its own settings
    // ("": none set): its card shows that one and opens them to change it.
    void setOwnShortcuts(QHash<QString, QHash<QString, QString>> shortcuts);
    // A shortcut a plugin holds through its own setting (type "hotkey",
    // register_hotkeys; 窗口置顶's) that Windows would not give it:
    // "plugin/key" (the key normalized) -> the reason, shown under the row
    // (GitHub #518: only a note on the screen said so before).
    void setSettingHotkeyErrors(QHash<QString, QString> errors);
    Q_INVOKABLE void setSettingValue(const QString& id, const QString& key, const QVariant& value);
    // Live-previews a slider/range value for one resident plugin without writing
    // WinShun.ini, re-running App::applyPlugins(), or rebuilding the plugin list.
    Q_INVOKABLE void previewSettingValue(const QString& id, const QString& key, const QVariant& value);
    Q_INVOKABLE void pickFolderSetting(const QString& id, const QString& key);
    Q_INVOKABLE void pickFileSetting(const QString& id, const QString& key);
    // Installing: a folder or an archive chosen, or dropped on the page.
    Q_INVOKABLE void installFromFolder();
    Q_INVOKABLE void installFromArchive();
    Q_INVOKABLE void install(const QString& path); // installQuestion() when the id is installed already, or a folder of its name is no plugin
    Q_INVOKABLE void confirmInstall();
    Q_INVOKABLE void openPendingFolder(); // the question's folder (foreignFolder), for a look before answering
    Q_INVOKABLE void cancelInstall();
    Q_INVOKABLE void declineInstall(); // the answer no to 更新并允许: the installed version stays, and this one stops being counted
    // Removing: uninstallQuestion() first (whether to take its data too).
    Q_INVOKABLE void uninstall(const QString& id);
    Q_INVOKABLE void confirmUninstall(const QString& id, bool withData);
    Q_INVOKABLE void reload(const QString& id);
    Q_INVOKABLE void openFolder(const QString& id);
    Q_INVOKABLE void openReadme(const QString& id);
    Q_INVOKABLE void openReadmeLink(const QString& link);
    Q_INVOKABLE void statusAction(const QString& id, const QString& action); // a button of its report (暂停)
    Q_INVOKABLE void showSettings(const QString& id); // the plugin's own settings window (settingsWindow)
    Q_INVOKABLE void openHomepage(const QString& id);
    Q_INVOKABLE void reportProblem(const QString& id); // its author's issues (the card's feedback)
    Q_INVOKABLE void openPurchaseUrl(const QString& id);
    Q_INVOKABLE void openSponsorUrl(const QString& id);
    Q_INVOKABLE void openInstallSource();
    Q_INVOKABLE void openInstallPurchase();
    Q_INVOKABLE void openLog();
    Q_INVOKABLE void openUserDir();
    Q_INVOKABLE void clearLog();
    Q_INVOKABLE void clearMessage();
    // A new plugin from a template: `kind` powershell | python |
    // python-resident | cpp | zero, `name` the part after "<author>." in its
    // id. Each is written on its SDK file (src/plugins-sdk, copied in). Why
    // it could not be made, or empty once it is (and its folder is opened).
    Q_INVOKABLE QString createFromTemplate(const QString& kind, const QString& name);
    Q_INVOKABLE void copyDevelopmentPrompt();
    static QStringList templateKinds()
    {
        return {QStringLiteral("powershell"), QStringLiteral("python"), QStringLiteral("python-resident"),
            QStringLiteral("python-ui"), QStringLiteral("cpp"), QStringLiteral("zero")};
    }
    // The wording of the permission dialog (the plugin design, §3.3).
    Q_INVOKABLE QString permissionsNote() const;

    Q_INVOKABLE QString pluginName(const QString& id) const; // as shown; the id, for one not installed

signals:
    // A plugin's 使用说明, installed or in the library. `about`: name, icon, version.
    void readmeRequested(const QVariantMap& about, const QString& html);
    // A library entry's 更新内容 (GitHub #337). `about`: id, name, icon,
    // version, installedVersion, stage and staged of its row, as it was.
    void notesRequested(const QVariantMap& about, const QString& html);
    void webSettingsRequested();
    void listChanged();
    void logPluginsChanged();
    void logFilterChanged();
    void developerModeChanged();
    void residentLimitChanged();
    void stateChanged();
    void messageChanged();
    void recoveryChanged();
    void recoveryRequested();
    void elevatedRestartRequested();
    void activeChanged();
    void recordingHotkeyChanged();
    // The dialogs: {id, name, version, author, homepage, source, permissions: [{name, text, enforced, note}], more: bool (asked again for new ones)}.
    void confirmationNeeded(const QVariantMap& info);
    // {id, name, installedVersion, newVersion, downgrade: bool}; or, for a folder of the id's name that is no installed
    // plugin (GitHub #253), {id, name, newVersion, newInstall: true, foreignFolder: path, asideName: what it is renamed to}
    void installQuestion(const QVariantMap& info);
    // {id, name, hasData}
    void uninstallQuestion(const QVariantMap& info);

private:
    friend class PluginGallery; // reads the host, the language and the cards (their icons)
    struct Preview;
    // A button's or a drop's work, done once its handler has returned:
    // waiting for a plugin's program to leave runs events, in which the button
    // may go (its question faded out, its row made anew), and Qt ends Win顺
    // for that (GitHub #715).
    template <class Work> void afterTheHandler(Work work)
    {
        QMetaObject::invokeMethod(this, std::move(work), Qt::QueuedConnection);
    }
    void installPending(); // confirmInstall(), after the handler
    void uninstallNow(const QString& id, bool withData); // confirmUninstall(), likewise
    void rebuild(); // the cards from the host and the settings
    void updateCards(); // as rebuild(), with what is on disk as last looked
    PluginListModel::Card cardFor(const QString& id) const;
    // What a card says that only the disk knows.
    struct OnDisk {
        bool readme = false;
        bool data = false; // the plugin has kept data
    };
    mutable QHash<QString, OnDisk> m_onDisk; // by plugin id
    void setMessage(const QString& message);
    void readMemory(); // the resident processes' working sets, into the status lines
    PluginInstalled finishInstall(plugin::install::Candidate candidate, bool enableAfterInstall = false, bool allow = false,
        const QString& asideForeignTo = {}, bool fromLibrary = false, bool paid = false);
    PluginInstalled notInstalled(const QString& id, const QString& message); // said on the page, and to who asked
    void releaseClaim(); // the plugin an install here has been changing
    QVariantList permissionRows(const QString& id) const; // [{name, text, enforced, note}]
    QVariantList permissionRows(const plugin::Manifest& manifest) const;
    void applyPluginSettings(const QString& id); // the host hears the values (secrets included)

    SettingsEditor* m_editor;
    QPointer<plugin::Host> m_host;
    QPointer<PluginUpdates> m_updates;
    static QString normalRightsNote();
    QString m_installClaim; // the plugin of m_pendingInstall, or being installed
    QString m_locale = QStringLiteral("zh");
    QString m_userDir;
    QString m_dataRoot;
    QString m_logPath;
    QString m_restrictedNote;
    QString m_message;
    QString m_recoveryMessage;
    bool m_recovering = false;
    PluginListModel m_list;
    PluginLogModel m_log;
    QTimer m_memoryTimer;
    bool m_active = false;
    bool m_recordingHotkey = false;
    QHash<QString, QString> m_commandHotkeyErrors; // "plugin/command" -> why its keys do not work
    QHash<QString, QHash<QString, QString>> m_ownShortcuts; // setOwnShortcuts
    QHash<QString, QString> m_settingHotkeyErrors; // "plugin/key" -> why the plugin could not have it
    std::optional<plugin::install::Candidate> m_pendingInstall; // waiting for the user's answer
    bool m_pendingEnable = false;
    bool m_pendingAllow = false; // ... and the question is 更新并允许 (a yes also confirms the new permissions)
    bool m_pendingFromLibrary = false; // ... for a package the 插件库 downloaded: a no also stops that version being counted
    bool m_pendingPaid = false; // ... whether the library entry has paid features (remembered once installed)
    bool m_pendingPricingUpgrade = false; // ... free -> freemium/paid upgrade: a no dismisses this version
    QString m_pendingPurchaseUrl; // ... its external https:// purchase/license page
    QString m_pendingAside; // ... over a folder that is no plugin: the name it is renamed to on a yes (install::asideName)
    std::unique_ptr<Preview> m_preview; // loadPreview(): no host
    PluginGallery m_gallery {this};
};

} // namespace ws
