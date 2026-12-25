#include "Backup.h"

#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "Settings.h"
#include "platform/Shell.h"

#include <QCoreApplication>
#include <QDir>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>
#include <QWindow>

#include <chrono>
#include <memory>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr auto kFirst = 3min; // after start: login settles first
constexpr auto kAfterEdit = 1min; // several changes in a row make one backup
constexpr auto kEvery = 30min;
QString restoreProblem;

// Beside the data: a backup being unpacked, one waiting for the user's word,
// and one confirmed, put in place by the next start.
QString unpackingFolder()
{
    return QDir(Settings::dataDir()).filePath(u"restore.part"_s);
}

QString pendingFolder()
{
    return QDir(Settings::dataDir()).filePath(u"restore.pending"_s);
}

QString stagedFolder()
{
    return QDir(Settings::dataDir()).filePath(u"restore"_s);
}

// The folder `from` renamed to `to`, whatever was at `to` removed first; both
// patiently (backupfiles::patiently): `from` was written a moment ago.
bool replaceFolder(const QString& from, const QString& to)
{
    return backupfiles::patiently([&] { return !QFileInfo::exists(to) || QDir(to).removeRecursively(); })
        && backupfiles::patiently([&] { return QDir().rename(from, to); });
}

// The parts as the settings page names them.
constexpr std::pair<const char16_t*, backupfiles::Part> kPartNames[] {{u"settings", backupfiles::Part::Settings},
    {u"places", backupfiles::Part::Places}, {u"favorites", backupfiles::Part::Favorites},
    {u"plugins", backupfiles::Part::Plugins}, {u"secrets", backupfiles::Part::Secrets}};

QStringList partNames(backupfiles::Parts parts)
{
    QStringList names;
    for (const auto& [name, part] : kPartNames) {
        if (parts.testFlag(part))
            names.append(QString::fromUtf16(name));
    }
    return names;
}

backupfiles::Parts partsNamed(const QStringList& names)
{
    backupfiles::Parts parts;
    for (const auto& [name, part] : kPartNames) {
        if (names.contains(QString::fromUtf16(name)))
            parts |= part;
    }
    return parts;
}

QByteArray readAll(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

Backup::Backup(QObject* parent)
    : QObject(parent)
    , m_sealing(backupsecrets::hasPassword())
    , m_problem(restoreProblem)
    , m_cloud({{u"installed"_s, false}, {u"enabled"_s, false}, {u"ready"_s, false}})
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        m_timer.start(kEvery);
        if (!m_folder.isEmpty())
            run();
    });
}

void Backup::setFolder(const QString& folder)
{
    if (folder == m_folder)
        return;
    const bool first = m_folder.isEmpty();
    m_folder = folder;
    readLast();
    if (m_folder.isEmpty())
        m_timer.stop();
    else if (first)
        m_timer.start(kFirst);
    emit changed();
}

void Backup::soon()
{
    if (!m_folder.isEmpty())
        m_timer.start(kAfterEdit);
}

void Backup::backUpNow()
{
    run({}, std::nullopt, true);
}

void Backup::exportBackup(QWindow* window)
{
    if (m_busy)
        return;
    const HWND owner = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    const QString path = shell::pickSaveFile(
        owner, tr("导出设置备份"), backupfiles::fileName(QDateTime::currentDateTime()), tr("Win顺 备份"), u"zip"_s);
    if (!path.isEmpty())
        run(path);
}

void Backup::openFolder()
{
    if (!m_folder.isEmpty())
        shell::open(m_folder);
}

void Backup::restore(QWindow* window)
{
    if (m_busy)
        return;
    const HWND owner = window ? reinterpret_cast<HWND>(window->winId()) : nullptr;
    const QString file
        = shell::pickFile(owner, tr("选择要恢复的备份"), {{tr("Win顺 备份"), u"*.zip"_s}, {tr("所有文件"), u"*.*"_s}});
    if (!file.isEmpty())
        offer(file, QFileInfo(file).fileName(), {});
}

void Backup::exportFor(const QString& file, const QString& unlessHash, std::function<void(Exported)> done)
{
    const QString settingsFile = Settings::filePath();
    const QString dataFolder = Settings::dataDir();
    const QString version = QCoreApplication::applicationVersion();
    QThreadPool::globalInstance()->start([file, unlessHash, settingsFile, dataFolder, version, done = std::move(done)]() mutable {
        Exported result;
        result.when = QDateTime::currentDateTime();
        const backupfiles::Packed packed = backupfiles::pack(
            backupfiles::collect(settingsFile, dataFolder), version, result.when, true, backupsecrets::sealedNow(), {},
            false, backupfiles::libraryPlugins(dataFolder));
        result.hash = packed.changes; // nothing to upload again while only the remembered differs
        if (packed.zip.isEmpty())
            result.problem = Backup::tr("有文件读不出来");
        else if (packed.changes != unlessHash) {
            result.problem = backupfiles::exportTo(file, packed);
            result.written = result.problem.isEmpty();
        }
        QMetaObject::invokeMethod(qApp, [result, done = std::move(done)] { done(result); });
    });
}

bool Backup::offer(const QString& file, const QString& from, std::function<void(QString)> done)
{
    if (m_busy)
        return false;
    m_busy = true;
    m_problem.clear();
    m_message.clear();
    emit changed();
    const QString part = unpackingFolder();
    const QString pending = pendingFolder();
    QThreadPool::globalInstance()->start([self = QPointer(this), file, from, part, pending, done = std::move(done)]() mutable {
        QString problem = backupfiles::unpack(file, part);
        if (problem.isEmpty() && !replaceFolder(part, pending))
            problem = Backup::tr("写不进 %1").arg(QDir::toNativeSeparators(QFileInfo(pending).path()));
        QVariantMap offered;
        if (problem.isEmpty()) {
            const backupfiles::Summary summary = backupfiles::describe(pending);
            const bool here = summary.computer.isEmpty()
                ? !summary.portable
                : summary.computer.compare(backupfiles::computerName(), Qt::CaseInsensitive) == 0;
            // Sealed with the backup password this computer has (its own
            // backup, or the same password typed here): nothing to ask.
            bool unlocked = false;
            if (summary.parts.testFlag(backupfiles::Part::Secrets)) {
                if (const std::optional<QString> password = backupsecrets::password())
                    unlocked = backupsecrets::open(readAll(QDir(pending).filePath(u"secrets.bin"_s)), *password).has_value();
            }
            offered = {{u"when"_s, summary.created}, {u"computer"_s, summary.computer}, {u"thisComputer"_s, here},
                {u"version"_s, summary.version}, {u"from"_s, from}, {u"parts"_s, partNames(summary.parts)},
                {u"unlocked"_s, unlocked}, {u"problem"_s, QString()}};
        } else {
            QDir(part).removeRecursively();
        }
        QMetaObject::invokeMethod(qApp, [self, problem, offered, done = std::move(done)] {
            if (self) {
                self->m_busy = false;
                self->m_problem = problem;
                emit self->changed();
                if (!offered.isEmpty())
                    self->setPending(offered);
            }
            if (done)
                done(problem);
        });
    });
    return true;
}

void Backup::confirmRestore(const QStringList& parts, const QString& password)
{
    if (m_busy || m_pending.isEmpty())
        return;
    const backupfiles::Parts chosen = partsNamed(parts) & partsNamed(m_pending.value(u"parts"_s).toStringList());
    if (!chosen) {
        QVariantMap pending = m_pending;
        pending.insert(u"problem"_s, tr("至少选一项要恢复的内容"));
        setPending(pending);
        return;
    }
    run({}, Restoring {static_cast<int>(chosen.toInt()), password});
}

void Backup::cancelRestore()
{
    if (m_busy || m_pending.isEmpty())
        return;
    setPending({});
    QThreadPool::globalInstance()->start([pending = pendingFolder()] { QDir(pending).removeRecursively(); });
}

QString Backup::setPassword(const QString& password)
{
    const QString problem = backupsecrets::setPassword(password);
    const bool sealing = backupsecrets::hasPassword();
    if (sealing != m_sealing) {
        m_sealing = sealing;
        emit sealingChanged();
    }
    if (problem.isEmpty())
        soon(); // the passwords go into the next backup, or leave it
    return problem;
}

void Backup::exportTool(const QString& dataDir, const QJsonObject& arguments, ToolDone done)
{
    const QString file = arguments.value(u"file"_s).toString();
    if (!backupfiles::insideFolder(file, dataDir)) {
        done({}, u"file must be a file in the plugin's data folder"_s);
        return;
    }
    exportFor(file, arguments.value(u"unless"_s).toString(), [done = std::move(done)](const Exported& e) {
        if (!e.problem.isEmpty())
            done({}, e.problem);
        else
            done({{u"hash"_s, e.hash}, {u"when"_s, e.when.toString(Qt::ISODate)}, {u"written"_s, e.written}}, {});
    });
}

void Backup::restoreTool(const QString& dataDir, const QJsonObject& arguments, const QString& from, ToolDone done)
{
    const QString file = arguments.value(u"file"_s).toString();
    if (!backupfiles::insideFolder(file, dataDir)) {
        done({}, u"file must be a file in the plugin's data folder"_s);
        return;
    }
    // Answered once: when it waits on the settings page, or here when
    // another one is under way.
    const auto answer = std::make_shared<ToolDone>(std::move(done));
    if (!offer(file, from, [self = QPointer(this), answer](const QString& problem) {
            (*answer)(problem.isEmpty() ? QJsonObject {{u"pending"_s, true}} : QJsonObject(), problem);
            if (problem.isEmpty() && self)
                emit self->restoreOffered();
        }))
        (*answer)({}, tr("另一个备份正在进行，稍后再试"));
}

void Backup::run(const QString& exporting, std::optional<Restoring> restoring, bool asked)
{
    if (m_busy)
        return;
    m_busy = true;
    m_problem.clear();
    m_message.clear();
    emit changed();
    // A restore's safety copy is local: an offline sync drive must not
    // prevent migration.
    const QString folder = m_folder.isEmpty() || restoring ? QDir(Settings::dataDir()).filePath(u"backups"_s)
                                                           : QDir::fromNativeSeparators(m_folder);
    const QString settingsFile = Settings::filePath();
    const QString dataFolder = Settings::dataDir();
    const QString version = QCoreApplication::applicationVersion();
    const QString pending = pendingFolder();
    const QString staged = stagedFolder();
    // The safety copy before a restore is kept as ever.
    const backupfiles::Retention retention = restoring ? backupfiles::Retention {}
                                                       : backupfiles::Retention {.keep = m_keep, .coalesce = true};
    QThreadPool::globalInstance()->start([self = QPointer(this), folder, settingsFile, dataFolder, version, exporting,
                                             restoring, pending, staged, retention, asked]() mutable {
        QString problem;
        QString message;
        // The passwords chosen, opened before anything is written: a wrong
        // password changes nothing.
        backupfiles::Parts parts;
        std::optional<backupsecrets::Values> secrets;
        if (restoring) {
            parts = backupfiles::Parts::fromInt(static_cast<unsigned>(restoring->parts));
            if (!QFileInfo(pending).isDir())
                problem = Backup::tr("这份备份已经不在了，请重新选择");
            else if (parts.testFlag(backupfiles::Part::Secrets)) {
                const QByteArray sealed = readAll(QDir(pending).filePath(u"secrets.bin"_s));
                const std::optional<QString> own = backupsecrets::password();
                secrets = backupsecrets::open(sealed, restoring->password);
                if (!secrets && own)
                    secrets = backupsecrets::open(sealed, *own);
                if (!secrets)
                    problem = restoring->password.isEmpty() ? Backup::tr("请输入这份备份的备份密码")
                                                           : Backup::tr("备份密码不对");
            }
        }
        // Nothing written when nothing changed since the newest backup this
        // computer made (another's in the same folder is no change here).
        const QDateTime now = QDateTime::currentDateTime();
        if (problem.isEmpty()) {
            const backupfiles::Packed packed = backupfiles::pack(backupfiles::collect(settingsFile, dataFolder), version, now,
                !exporting.isEmpty(), backupsecrets::sealedNow(), {}, asked, backupfiles::libraryPlugins(dataFolder));
            if (packed.zip.isEmpty())
                problem = Backup::tr("有文件读不出来");
            else if (!exporting.isEmpty()) {
                problem = backupfiles::exportTo(exporting, packed);
                message = Backup::tr("备份已导出：%1").arg(QDir::toNativeSeparators(exporting));
            } else {
                const auto newest = backupfiles::newestOf(folder, backupfiles::computerName());
                if (!newest || backupfiles::changesOf(newest->path) != packed.changes) {
                    if (newest) {
                        qInfo().noquote() << u"Backup: another one, changed since the last: "_s
                                + backupfiles::differences(newest->path, packed).join(u", "_s);
                    }
                    problem = backupfiles::write(folder, packed, now, retention);
                }
                message = Backup::tr("备份已保存到：%1").arg(QDir::toNativeSeparators(folder));
            }
        }
        // The backup to restore: staged with the parts chosen, applied by
        // the next start; its passwords into the Credential Manager now
        // (all or none; none, and the staging is undone).
        bool restart = false;
        if (restoring && problem.isEmpty()) {
            problem = backupfiles::choose(pending, parts);
            if (problem.isEmpty() && !replaceFolder(pending, staged))
                problem = Backup::tr("写不进 %1").arg(QDir::toNativeSeparators(dataFolder));
            if (problem.isEmpty() && secrets) {
                problem = backupsecrets::write(*secrets);
                if (!problem.isEmpty())
                    replaceFolder(staged, pending);
            }
            restart = problem.isEmpty();
        }
        const auto found = exporting.isEmpty() ? backupfiles::newestOf(folder, backupfiles::computerName()) : std::nullopt;
        const QDateTime last = found ? found->when : QDateTime();
        QMetaObject::invokeMethod(
            qApp, [self, folder, problem, message, restart, last, restoring = restoring.has_value(), exported = !exporting.isEmpty()] {
                if (!self)
                    return;
                self->m_busy = false;
                if (restoring) {
                    // Said beside the backup waiting, which stays until it is restored.
                    QVariantMap pending = self->m_pending;
                    pending.insert(u"problem"_s, problem);
                    self->setPending(restart ? QVariantMap() : pending);
                } else {
                    self->m_problem = problem;
                    self->m_message = problem.isEmpty() ? message : QString();
                }
                if (!exported && QDir::fromNativeSeparators(self->m_folder) == folder)
                    self->m_last = last;
                emit self->changed();
                if (restart)
                    emit self->restartRequested();
            });
    });
}

void Backup::setPending(QVariantMap pending)
{
    if (pending == m_pending)
        return;
    m_pending = std::move(pending);
    emit pendingChanged();
}

// Off the GUI thread: the folder may be on a drive that answers slowly.
void Backup::readLast()
{
    m_last = {};
    if (m_folder.isEmpty())
        return;
    QThreadPool::globalInstance()->start([self = QPointer(this), folder = m_folder] {
        const auto found = backupfiles::newestOf(folder, backupfiles::computerName());
        const QDateTime last = found ? found->when : QDateTime();
        QMetaObject::invokeMethod(qApp, [self, folder, last] {
            if (!self || self->m_folder != folder || self->m_last == last)
                return;
            self->m_last = last;
            emit self->changed();
        });
    });
}

void Backup::applyRestored()
{
    QDir(unpackingFolder()).removeRecursively(); // one cut short
    QDir(pendingFolder()).removeRecursively(); // never confirmed
    const QString staged = stagedFolder();
    if (QFileInfo(staged).isDir()) {
        restoreProblem = backupfiles::apply(staged, Settings::filePath(), Settings::dataDir());
        if (!restoreProblem.isEmpty())
            qWarning().noquote() << restoreProblem;
    }
}

} // namespace ws

#include "moc_Backup.cpp"
