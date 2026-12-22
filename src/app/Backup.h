#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <QWindow>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <optional>

namespace ws {

// Backing up the settings (GitHub #17; what a backup holds: BackupFiles.h)
// into a folder the user chose. One in a synced folder (OneDrive, 坚果云, a
// WebDAV drive mounted with alist, RaiDrive or rclone) takes them to the
// cloud as well: Win顺 itself speaks no WebDAV; the cloud backup plugin
// (src/cloudbackup-plugin, GitHub #276) does, with exportFor/offer
// through the tools backup_export and backup_restore. Automatic while a folder is
// set: a few minutes after start, a minute after the settings change, and
// every half hour; each time only when something changed since the newest
// backup there. With a backup password set, every backup holds the
// plugins' passwords too, sealed with it (BackupSecrets.h, GitHub #502).
//
// Restoring is two steps (GitHub #502): a backup chosen (a file, or one a
// plugin fetched) is checked and unpacked beside the data, and waits on the
// settings page (`pending`) for the user to choose which of its parts to
// take; confirmed, what there is now is backed up, the passwords chosen go
// into the Credential Manager, and Win顺 restarts, putting the rest in place
// before reading anything (applyRestored).
// GUI thread; the files are read and written on a thread of their own.
class Backup : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(QString folder READ folder NOTIFY changed FINAL) // empty: no backups
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(QDateTime last READ last NOTIFY changed FINAL) // of the newest backup there; invalid when none
    Q_PROPERTY(QString problem READ problem NOTIFY changed FINAL) // why the last one failed
    Q_PROPERTY(QString message READ message NOTIFY changed FINAL) // result of an explicit operation
    // The backup waiting to be restored; empty when none. "when" (date),
    // "computer" (where it was made; "" when the backup does not say),
    // "thisComputer" (bool), "version", "from" (its file's name, or the
    // plugin that fetched it), "parts" (what it has: "settings", "places",
    // "favorites", "plugins", "secrets"), "unlocked" (its passwords opened
    // with this computer's backup password), "problem" (why the last
    // confirmation did nothing).
    Q_PROPERTY(QVariantMap pending READ pending NOTIFY pendingChanged FINAL)
    Q_PROPERTY(bool sealing READ sealing NOTIFY sealingChanged FINAL) // a backup password is set
    // 多台电脑同步, on the same part of the settings page: SettingsSync::state().
    Q_PROPERTY(QVariantMap sync READ sync NOTIFY syncChanged FINAL)
    // Whether the official cloud backup plugin (winshun.cloudbackup) is
    // installed, enabled and configured with a WebDAV or GitHub target.
    Q_PROPERTY(QVariantMap cloud READ cloud NOTIFY cloudChanged FINAL)

public:
    explicit Backup(QObject* parent = nullptr);

    void setFolder(const QString& folder); // from the settings
    void setKeep(int keep) { m_keep = keep; } // from the settings: 保留几份
    QString folder() const { return m_folder; }
    bool busy() const { return m_busy; }
    QDateTime last() const { return m_last; }
    QString problem() const { return m_problem; }
    QString message() const { return m_message; }
    QVariantMap pending() const { return m_pending; }
    bool sealing() const { return m_sealing; }
    QVariantMap sync() const { return m_sync; }
    void setSync(const QVariantMap& state)
    {
        if (state == m_sync)
            return;
        m_sync = state;
        emit syncChanged();
    }
    QVariantMap cloud() const { return m_cloud; }
    void setCloud(const QVariantMap& state)
    {
        if (state == m_cloud)
            return;
        m_cloud = state;
        emit cloudChanged();
    }

    void soon(); // the settings changed: a backup in a minute
    Q_INVOKABLE void backUpNow();
    Q_INVOKABLE void exportBackup(QWindow* window);
    Q_INVOKABLE void openFolder();
    // Asks which backup (a dialog owned by `window`) and offers it (offer()).
    Q_INVOKABLE void restore(QWindow* window);
    // The pending backup restored, the `parts` named ("settings", …) only;
    // `password` opens its passwords when this computer's did not. Wrong, or
    // nothing chosen: said in pending's "problem", nothing changed.
    Q_INVOKABLE void confirmRestore(const QStringList& parts, const QString& password);
    Q_INVOKABLE void cancelRestore();
    // The backup password (BackupSecrets): set (at least
    // backupsecrets::kShortest characters), or removed with "". Empty when
    // done, else why.
    Q_INVOKABLE QString setPassword(const QString& password);

    // For a plugin with the winshun:backup permission (the cloud backup
    // plugin, GitHub #276). A backup of what there is now, as 导出备份 makes
    // it (without this computer's own locations), written to `file`; not
    // written when its hash is `unlessHash` (what the plugin uploaded last).
    // `done` on the GUI thread. Touches neither the folder nor what the
    // settings page shows.
    struct Exported {
        QString problem; // empty: fine
        QString hash;
        QDateTime when;
        bool written = false;
    };
    void exportFor(const QString& file, const QString& unlessHash, std::function<void(Exported)> done);
    // The backup at `file` checked, unpacked and made `pending` (`from`
    // names where it came from); `done` hears why it could not be (empty:
    // it waits for the user's word). False while another one runs.
    bool offer(const QString& file, const QString& from, std::function<void(QString)> done);
    // Win顺's tools backup_export and backup_restore themselves: `arguments`
    // as the plugin sent them ({file, unless} and {file}), `dataDir` its data
    // folder, which the file has to be in. `done` on the GUI thread: the
    // result ({hash, when, written}; {pending: true}: offered, restoreOffered()),
    // or why not.
    using ToolDone = std::function<void(const QJsonObject& result, const QString& error)>;
    void exportTool(const QString& dataDir, const QJsonObject& arguments, ToolDone done);
    void restoreTool(const QString& dataDir, const QJsonObject& arguments, const QString& from, ToolDone done);

    // At start, before anything reads the settings: a backup being restored
    // is put in place; one that was never confirmed is let go.
    static void applyRestored();

signals:
    void changed();
    void pendingChanged();
    void sealingChanged();
    void syncChanged();
    void cloudChanged();
    void restartRequested();
    // A plugin's backup waits on the settings page: it is to be shown.
    void restoreOffered();

private:
    // A backup into the folder (or, with nowhere chosen, the data folder's
    // "backups"; or `exporting`, a file of the user's). With `restoring`,
    // the pending backup is then staged with those parts (and its
    // `secrets`, opened, put into the Credential Manager) and Win顺 restarts.
    struct Restoring {
        int parts = 0; // backupfiles::Parts
        QString password;
    };
    void run(const QString& exporting = {}, std::optional<Restoring> restoring = std::nullopt, bool asked = false);
    void readLast();
    void setPending(QVariantMap pending);

    QString m_folder;
    int m_keep = 10;
    bool m_busy = false;
    bool m_sealing = false;
    QDateTime m_last;
    QString m_problem;
    QString m_message;
    QVariantMap m_pending;
    QVariantMap m_sync;
    QVariantMap m_cloud;
    QTimer m_timer;
};

} // namespace ws
