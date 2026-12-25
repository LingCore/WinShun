#include "SettingsSync.h"

#include "BackupFiles.h"
#include "Favorites.h"
#include "HeldFile.h"
#include "platform/IniStore.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QPointer>
#include <QSaveFile>
#include <QThreadPool>
#include <QUuid>

#include <chrono>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr auto kAtStart = 15s; // login settles first
constexpr auto kTurnedOn = 1s;
constexpr auto kAfterEdit = 5s;
constexpr auto kEvery = 1min;
constexpr qint64 kPluginSilentSecs = 150; // the cloud set up and the plugin never asked: an old one
constexpr qint64 kCopySecs = 24 * 3600;

QByteArray readAll(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.size() <= (8 << 20) ? file.readAll() : QByteArray();
}

bool writeAtomic(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

struct Read {
    QList<settingssync::Published> files;
    QString problem;
};

Read readFolder(const QString& folder)
{
    Read read;
    const QDir dir(folder);
    if (!dir.exists() && !QDir().mkpath(folder)) {
        read.problem = SettingsSync::tr("打不开 %1").arg(QDir::toNativeSeparators(folder));
        return read;
    }
    const QStringList names = dir.entryList(QDir::Files);
    for (const QString& name : names) {
        if (!settingssync::isFileName(name))
            continue;
        // One half downloaded by the sync drive is read the next time.
        if (auto published = settingssync::unpack(readAll(dir.filePath(name))))
            read.files.append(*published);
    }
    return read;
}

} // namespace

SettingsSync::SettingsSync(Host host, QString computer, QObject* parent)
    : QObject(parent)
    , m_host(std::move(host))
    , m_computer(std::move(computer))
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        m_timer.start(kEvery);
        syncNow();
    });
}

QString SettingsSync::statePath() const
{
    return QDir(m_host.dataDir).filePath(u"sync/state.json"_s);
}

bool SettingsSync::load()
{
    if (m_loaded)
        return true;
    if (fileHeld(QDir::toNativeSeparators(statePath()).toStdWString(), 500ms))
        return false;
    m_loaded = true;
    m_state = settingssync::readState(statePath());
    // A data folder copied from another computer: two must not write one file.
    if (!m_state.computer.isEmpty() && m_state.computer != m_computer)
        m_state = {};
    m_state.computer = m_computer;
    if (m_state.ledger.device.isEmpty())
        m_state.ledger.device = QUuid::createUuid().toString(QUuid::Id128);
    return true;
}

void SettingsSync::forget()
{
    if (!QFile::exists(statePath()) || !load())
        return;
    // The name of its file stays: turned on again, it writes over its own.
    const QString device = m_state.ledger.device;
    m_state = {};
    m_state.ledger.device = device;
    m_state.computer = m_computer;
    settingssync::writeState(statePath(), m_state);
}

void SettingsSync::configure(bool on, const QString& folder, bool cloud, bool favorites)
{
    const bool first = !m_configured;
    m_configured = true;
    if (!first && on == m_on && folder == m_folder && cloud == m_cloud && favorites == m_favorites)
        return;
    const bool turnedOn = on && !m_on;
    const bool placeChanged = folder != m_folder;
    const bool favoritesChanged = favorites != m_favorites;
    m_on = on;
    m_folder = folder;
    m_cloud = cloud;
    m_favorites = favorites;
    if (!on) {
        m_timer.stop();
        m_problem.clear();
        m_cloudProblem.clear();
        forget();
    } else {
        if (turnedOn || placeChanged) {
            m_since = QDateTime::currentDateTime();
            m_problem.clear();
            load();
            m_timer.start(first ? kAtStart : kTurnedOn);
        } else if (favoritesChanged) {
            soon();
        }
        // Forgotten at once: what is changed from here on is this computer's.
        if (!favorites && QFile::exists(statePath()) && load()) {
            settingssync::forgetFavorites(m_state.ledger);
            settingssync::writeState(statePath(), m_state);
        }
    }
    emit stateChanged();
}

void SettingsSync::soon()
{
    // Not later than it was going to be: edits in a row must not put it off.
    if (m_on && (!m_timer.isActive() || m_timer.remainingTimeAsDuration() > kAfterEdit))
        m_timer.start(kAfterEdit);
}

void SettingsSync::syncNow(std::function<void()> done)
{
    if (!m_on || m_busy) {
        if (done)
            done();
        return;
    }
    if (m_folder.isEmpty()) {
        take({});
        emit stateChanged();
        if (done)
            done();
        return;
    }
    m_busy = true;
    const QString folder = QDir::fromNativeSeparators(m_folder);
    QThreadPool::globalInstance()->start([self = QPointer(this), folder, done = std::move(done)]() mutable {
        const Read read = readFolder(folder);
        QMetaObject::invokeMethod(qApp, [self, folder, read, done = std::move(done)]() mutable {
            if (!self)
                return;
            // With the folder gone, what changed here is still noted, with its time.
            const bool took = self->m_on && self->take(read.files);
            if (!took || !read.problem.isEmpty()) {
                self->m_busy = false;
                if (!read.problem.isEmpty())
                    self->m_problem = read.problem;
                emit self->stateChanged();
                if (done)
                    done();
                return;
            }
            const QString path = QDir(folder).filePath(settingssync::fileName(self->m_state.ledger.device));
            const QByteArray bytes = settingssync::pack(self->m_state.ledger, self->m_computer);
            QThreadPool::globalInstance()->start([self, path, bytes, done = std::move(done)]() mutable {
                // Written only when it differs: a sync drive uploads every write.
                const bool written = readAll(path) == bytes || writeAtomic(path, bytes);
                QMetaObject::invokeMethod(qApp, [self, path, written, done = std::move(done)] {
                    if (!self)
                        return;
                    self->m_busy = false;
                    if (!written)
                        self->m_problem = SettingsSync::tr("写不进 %1").arg(QDir::toNativeSeparators(path));
                    emit self->stateChanged();
                    if (done)
                        done();
                });
            });
        });
    });
}

settingssync::Values SettingsSync::here(QStringList* kept) const
{
    settingssync::Values values = settingssync::settingsValues(m_host.settingsFile, kept);
    if (!values.isEmpty() && m_favorites)
        values.insert(settingssync::favoriteValues(m_host.favorites->contents()));
    return values;
}

bool SettingsSync::take(const QList<settingssync::Published>& others)
{
    if (!load() || (m_favorites && m_host.favorites->held())) {
        m_problem = tr("收藏或同步记录正被别的程序占用，稍后会自动再试");
        return false;
    }
    if (m_favorites && m_host.favorites->readOnly()) {
        m_problem = tr("收藏是更新版本的 Win顺 存的，这台电脑更新后才能同步");
        return false;
    }
    ini::flush(m_host.settingsFile, 3s);
    QStringList kept;
    const settingssync::Values before = here(&kept);
    // Read as nothing, everything would count as removed, on every computer.
    if (before.isEmpty()) {
        m_problem = tr("设置文件读不出来");
        return false;
    }
    // The same when the favorites were lost: start over as a new computer,
    // which takes them back from the others.
    settingssync::Ledger& ledger = m_state.ledger;
    if (!m_favorites)
        settingssync::forgetFavorites(ledger);
    const auto next = ledger.seen.lowerBound(u"fav:"_s);
    const bool hadFavorites = next != ledger.seen.end() && next.key().startsWith(u"fav:"_s);
    const bool gone = !QFile::exists(QDir(m_host.dataDir).filePath(u"favorites.json"_s));
    if (hadFavorites && (gone || (m_host.favorites->lostFile() && !m_recovered)))
        ledger = settingssync::Ledger {ledger.device};
    m_recovered = m_host.favorites->lostFile();

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    settingssync::note(ledger, before, now, QCoreApplication::applicationVersion(), kept);
    QStringList changed;
    for (const settingssync::Published& other : others) {
        if (other.device == ledger.device)
            continue;
        if (!other.computer.isEmpty() && !m_state.others.contains(other.computer))
            m_state.others.append(other.computer);
        const QStringList theirs = settingssync::merge(ledger, other.entries, m_favorites);
        if (!theirs.isEmpty()) {
            changed += theirs;
            m_state.from = other.computer;
        }
    }
    if (!changed.isEmpty()) {
        changed += settingssync::joinGroups(ledger, now);
        changed.removeDuplicates();
        keepCopy();
        apply(changed);
        QStringList stillKept;
        settingssync::settle(ledger, here(&stillKept));
        m_state.received = now;
    }
    m_problem.clear();
    if (!settingssync::writeState(statePath(), m_state))
        m_problem = tr("写不进 %1").arg(QDir::toNativeSeparators(statePath()));
    return true;
}

void SettingsSync::apply(const QStringList& keys)
{
    QStringList settings;
    bool favorites = false;
    for (const QString& key : keys) {
        if (settingssync::isFavoriteKey(key))
            favorites = true;
        else
            settings.append(key);
    }
    if (favorites)
        m_host.favorites->replaceAll(settingssync::favoritesOf(m_state.ledger, m_host.favorites->contents()));
    if (!settings.isEmpty()) {
        ini::writeAndWait(
            m_host.settingsFile,
            [entries = m_state.ledger.entries, settings](QSettings& s) { settingssync::writeSettings(s, entries, settings); }, 3s);
        if (m_host.settingsWritten)
            m_host.settingsWritten();
        ini::flush(m_host.settingsFile, 3s);
    }
}

// What there was before another computer's changes: 从备份恢复 can bring it back.
void SettingsSync::keepCopy()
{
    const QDateTime now = QDateTime::currentDateTime();
    if (m_copied.isValid() && m_copied.secsTo(now) < kCopySecs)
        return;
    const QString problem = backupfiles::write(QDir(m_host.dataDir).filePath(u"backups"_s),
        backupfiles::pack(backupfiles::collect(m_host.settingsFile, m_host.dataDir), QCoreApplication::applicationVersion(), now,
            false, {}, {}, false, backupfiles::libraryPlugins(m_host.dataDir)),
        now);
    if (problem.isEmpty())
        m_copied = now;
    else
        qWarning().noquote() << u"Settings sync: no copy kept before the changes: %1"_s.arg(problem);
}

QVariantMap SettingsSync::state() const
{
    QString problem = !m_problem.isEmpty() ? m_problem : m_cloudProblem;
    if (problem.isEmpty() && m_on && m_cloud && m_folder.isEmpty() && !m_pluginAsked.isValid()
        && m_since.secsTo(QDateTime::currentDateTime()) > kPluginSilentSecs)
        problem = tr("云备份插件还不支持同步，请到插件库把它更新到 1.3.0 或更新版");
    return {
        {u"on"_s, m_on},
        {u"place"_s, !m_folder.isEmpty() || m_cloud},
        {u"others"_s, m_state.others},
        {u"received"_s, m_state.received > 0 ? QDateTime::fromMSecsSinceEpoch(m_state.received) : QDateTime()},
        {u"from"_s, m_state.from},
        {u"problem"_s, m_on ? problem : QString()},
    };
}

void SettingsSync::exportTool(const QString& pluginData, const QJsonObject& arguments, ToolDone done)
{
    const QString file = arguments.value(u"file"_s).toString();
    if (!backupfiles::insideFolder(file, pluginData)) {
        done({}, u"file must be a file in the plugin's data folder"_s);
        return;
    }
    m_pluginAsked = QDateTime::currentDateTime();
    const QString cloudProblem = arguments.value(u"problem"_s).toString().left(300);
    const bool told = cloudProblem != m_cloudProblem;
    m_cloudProblem = cloudProblem;
    if (!m_on) {
        done({{u"enabled"_s, false}}, {});
        return;
    }
    const qint64 received = m_state.received;
    if (!take({})) {
        emit stateChanged();
        done({}, m_problem);
        return;
    }
    if (told || received != m_state.received)
        emit stateChanged();
    const QString hash = settingssync::hashOf(m_state.ledger.entries);
    const bool wanted = hash != arguments.value(u"unless"_s).toString();
    if (wanted && !writeAtomic(file, settingssync::pack(m_state.ledger, m_computer))) {
        done({}, tr("写不进 %1").arg(QDir::toNativeSeparators(file)));
        return;
    }
    done({{u"enabled"_s, true}, {u"hash"_s, hash}, {u"name"_s, settingssync::fileName(m_state.ledger.device)}, {u"written"_s, wanted}}, {});
}

void SettingsSync::mergeTool(const QString& pluginData, const QJsonObject& arguments, ToolDone done)
{
    if (!m_on) {
        done({}, u"settings sync is off"_s);
        return;
    }
    QList<settingssync::Published> others;
    const QJsonArray files = arguments.value(u"files"_s).toArray();
    for (const QJsonValue& value : files) {
        const QString file = value.toString();
        if (!backupfiles::insideFolder(file, pluginData)) {
            done({}, u"files must be files in the plugin's data folder"_s);
            return;
        }
        if (auto published = settingssync::unpack(readAll(file)))
            others.append(*published);
    }
    const bool took = take(others);
    emit stateChanged();
    if (took)
        done({{u"merged"_s, others.size()}}, {});
    else
        done({}, m_problem);
}

} // namespace ws

#include "moc_SettingsSync.cpp"
