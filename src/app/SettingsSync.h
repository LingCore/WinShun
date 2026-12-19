#pragma once

#include "SettingsSyncFiles.h"

#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

#include <functional>

namespace ws {

class Favorites;

// 多台电脑同步, this computer's side of it (SettingsSyncFiles.h says what goes
// and how it merges). While on, a round every minute and a few seconds after
// something changes here: what changed is noted with the time, the other
// computers' files are merged and applied without a restart (a copy of what
// there was goes into the data folder's "backups" first), and this
// computer's file is written when it differs. The files in a synced folder
// (the backup folder) are read and written here; WebDAV and GitHub are the
// cloud backup plugin's, through the tools sync_export and sync_merge.
// Turned off, what was remembered is forgotten: turned on again, this
// computer joins as a new one does.
// GUI thread; the folder is read and written on a thread of its own.
class SettingsSync : public QObject {
    Q_OBJECT

public:
    struct Host {
        QString settingsFile; // Settings::filePath()
        QString dataDir; // favorites.json is in it
        Favorites* favorites = nullptr;
        std::function<void()> settingsWritten; // read the settings file again and apply it
    };
    SettingsSync(Host host, QString computer, QObject* parent = nullptr);

    // From the settings. `cloud`: the cloud backup plugin is on and set up.
    // `favorites` (收藏也同步): off, this computer's favorites are its own,
    // neither sent nor taken; on again, they join as a new computer's do.
    void configure(bool on, const QString& folder, bool cloud, bool favorites = true);
    void soon(); // something changed here
    // One round now. `done` once the folder has been read and written.
    void syncNow(std::function<void()> done = {});

    // For the settings page: "on", "place" (there is somewhere to sync
    // through), "others" (the other computers' names), "received" (when
    // something of theirs was last taken) and "from", "problem".
    QVariantMap state() const;

    // The plugin's tools. sync_export {file, unless, problem}: this
    // computer's file written to `file` (in the plugin's data folder)
    // unless its hash is `unless`; {enabled, hash, name, written}.
    // sync_merge {files}: other computers' files taken; {merged}.
    // `problem`: why the plugin's last try failed, for the settings page.
    using ToolDone = std::function<void(const QJsonObject& result, const QString& error)>;
    void exportTool(const QString& pluginData, const QJsonObject& arguments, ToolDone done);
    void mergeTool(const QString& pluginData, const QJsonObject& arguments, ToolDone done);

signals:
    void stateChanged();

private:
    QString statePath() const;
    bool load(); // the ledger, once; false: another program holds it (HeldFile.h), nothing may be taken or written
    void forget();
    settingssync::Values here(QStringList* kept) const;
    // What is here noted, `others` merged and applied. False when what is
    // here cannot be read (problem says why): nothing is changed then.
    bool take(const QList<settingssync::Published>& others);
    void apply(const QStringList& keys);
    void keepCopy();

    Host m_host;
    QString m_computer;
    settingssync::State m_state;
    QString m_folder;
    bool m_loaded = false;
    bool m_configured = false;
    bool m_on = false;
    bool m_cloud = false;
    bool m_favorites = true;
    bool m_busy = false;
    bool m_recovered = false; // started anew after favorites.json was lost
    QString m_problem; // of this computer, or of the folder
    QString m_cloudProblem; // as the plugin last told
    QDateTime m_since; // turned on
    QDateTime m_pluginAsked; // when the plugin last asked
    QDateTime m_copied; // when a copy was last kept
    QTimer m_timer;
};

} // namespace ws
