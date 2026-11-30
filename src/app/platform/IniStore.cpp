#include "IniStore.h"

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include <windows.h>
#include <restartmanager.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "rstrtmgr.lib")

using namespace Qt::StringLiterals;

namespace ws::ini {

namespace {

using namespace std::chrono_literals;

constexpr auto kReportAfter = 1s; // a lock held this long is reported, with who holds it
constexpr auto kReportAgain = 30s; // still held: once more (the program may be ended before it is free)
constexpr int kLeftoversReported = 5; // per run; then only counted

QString programOf(DWORD pid)
{
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = DWORD(std::size(path));
    const bool ok = ::QueryFullProcessImageNameW(process, 0, path, &size);
    ::CloseHandle(process);
    return ok ? QFileInfo(QString::fromWCharArray(path, int(size))).fileName() : QString();
}

// The programs with the file open, as Restart Manager sees them (handles
// opened in user mode; a driver's own references are not among them).
QList<std::pair<quint32, QString>> holdersOf(const std::wstring& path)
{
    QList<std::pair<quint32, QString>> holders;
    DWORD session = 0;
    wchar_t key[CCH_RM_SESSION_KEY + 1] = {};
    if (::RmStartSession(&session, 0, key) != ERROR_SUCCESS)
        return holders;
    const wchar_t* files[] = {path.c_str()};
    if (::RmRegisterResources(session, 1, files, 0, nullptr, 0, nullptr) == ERROR_SUCCESS) {
        RM_PROCESS_INFO info[8] = {};
        UINT needed = 0;
        UINT count = UINT(std::size(info));
        DWORD reasons = 0;
        const DWORD result = ::RmGetList(session, &needed, &count, info, &reasons);
        if (result == ERROR_SUCCESS || result == ERROR_MORE_DATA) {
            for (UINT i = 0; i < count && i < UINT(std::size(info)); ++i) {
                const DWORD pid = info[i].Process.dwProcessId;
                QString name = programOf(pid);
                if (name.isEmpty())
                    name = QString::fromWCharArray(info[i].strAppName);
                holders.append({quint32(pid), name});
            }
        }
    }
    ::RmEndSession(session);
    return holders;
}

// What QLockFile wrote into it: the process's id, then its program.
void readLockFile(HANDLE file, LockWait& wait)
{
    char bytes[512] = {};
    DWORD read = 0;
    if (!::ReadFile(file, bytes, DWORD(sizeof(bytes) - 1), &read, nullptr))
        return;
    const QList<QByteArray> lines = QByteArray(bytes, int(read)).split('\n');
    if (!lines.isEmpty())
        wait.lockPid = lines.at(0).trimmed().toLongLong();
    if (lines.size() > 1)
        wait.lockProgram = QString::fromUtf8(lines.at(1).trimmed());
}

void readLockFile(const std::wstring& path, LockWait& wait)
{
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    readLockFile(file, wait);
    ::CloseHandle(file);
}

// One file however its path is written.
QString keyOf(const QString& file)
{
    return QFileInfo(file).absoluteFilePath().toLower();
}

class Writer {
public:
    void post(QString file, std::function<void(QSettings&)> change, std::function<void(QSettings::Status)> done)
    {
        {
            const std::lock_guard lock(m_mutex);
            QString key = keyOf(file);
            m_jobs.push_back({std::move(file), std::move(key), std::move(change), std::move(done)});
            if (!m_thread.joinable())
                m_thread = std::thread([this] { run(); });
        }
        m_wake.notify_one();
    }

    bool flush(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        return m_idle.wait_for(lock, timeout, [this] { return m_jobs.empty() && !m_busy; });
    }

    bool flush(const QString& file, std::chrono::milliseconds timeout)
    {
        const QString key = keyOf(file);
        std::unique_lock lock(m_mutex);
        return m_idle.wait_for(lock, timeout, [this, &key] { return !pendingLocked(key); });
    }

    bool pending(const QString& file)
    {
        const QString key = keyOf(file);
        const std::lock_guard lock(m_mutex);
        return pendingLocked(key);
    }

    void setReporter(LockReporter reporter)
    {
        const std::lock_guard lock(m_mutex);
        m_reporter = std::move(reporter);
    }

private:
    struct Job {
        QString file;
        QString key; // keyOf(file)
        std::function<void(QSettings&)> change;
        std::function<void(QSettings::Status)> done;
    };

    void run()
    {
        ::SetThreadDescription(::GetCurrentThread(), L"WinShun settings writer");
        for (;;) {
            std::vector<Job> batch;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return !m_jobs.empty(); });
                // What comes for one file in a row: one QSettings, one sync.
                m_busyKey = m_jobs.front().key;
                while (!m_jobs.empty() && m_jobs.front().key == m_busyKey) {
                    batch.push_back(std::move(m_jobs.front()));
                    m_jobs.pop_front();
                }
                m_busy = true;
            }
            const QString& file = batch.front().file;
            waitForLock(file);
            QSettings::Status status = QSettings::NoError;
            {
                QSettings settings(file, QSettings::IniFormat);
                for (Job& job : batch)
                    job.change(settings);
                settings.sync();
                status = settings.status();
            }
            if (status != QSettings::NoError)
                qWarning().noquote() << "Could not write" << QFileInfo(file).fileName() << "status" << int(status);
            for (Job& job : batch) {
                if (job.done)
                    job.done(status);
            }
            batch.clear(); // what the jobs hold goes before the next is waited for
            {
                const std::lock_guard lock(m_mutex);
                m_busy = false;
            }
            m_idle.notify_all();
        }
    }

    bool pendingLocked(const QString& key) const
    {
        return (m_busy && m_busyKey == key) || std::any_of(m_jobs.cbegin(), m_jobs.cend(), [&key](const Job& job) { return job.key == key; });
    }

    void report(const LockWait& wait)
    {
        LockReporter reporter;
        {
            const std::lock_guard lock(m_mutex);
            reporter = m_reporter;
        }
        if (reporter) {
            reporter(wait);
            return;
        }
        QStringList holders;
        for (const auto& [pid, name] : wait.holders)
            holders << u"%1 (%2)"_s.arg(name).arg(pid);
        qWarning().noquote() << (wait.leftover ? "Settings lock left behind, removed:" : "Settings lock held:") << wait.file
                             << "for" << wait.waitedMs << "ms, the lock says" << wait.lockProgram << wait.lockPid << "open in"
                             << holders.join(u", ");
    }

    // Until "<file>.lock" can be taken at once. QLockFile keeps a lock's file
    // open as long as it holds it, without letting others delete it: opened
    // here with no sharing, it is one no one holds, left behind (a process
    // ended while it held it, or a deletion that did not happen); it goes
    // when this handle closes. Held, or being deleted: looked at again.
    void waitForLock(const QString& file)
    {
        const std::wstring path = QDir::toNativeSeparators(file + u".lock"_s).toStdWString();
        QElapsedTimer waited;
        waited.start();
        auto pause = 20ms;
        bool reported = false;
        bool reportedAgain = false;
        LockWait wait;
        wait.file = QFileInfo(file).fileName();
        for (;;) {
            const HANDLE lock = ::CreateFileW(path.c_str(), GENERIC_READ | DELETE, 0, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (lock != INVALID_HANDLE_VALUE) {
                LockWait left = wait;
                left.leftover = true;
                left.waitedMs = waited.elapsed();
                readLockFile(lock, left);
                ::CloseHandle(lock); // deleted now
                if (++m_leftovers <= kLeftoversReported)
                    report(left);
                break;
            }
            const DWORD error = ::GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                break;
            // ERROR_SHARING_VIOLATION: held; ERROR_ACCESS_DENIED: being deleted.
            const auto elapsed = std::chrono::milliseconds(waited.elapsed());
            if ((!reported && elapsed >= kReportAfter) || (!reportedAgain && elapsed >= kReportAgain)) {
                (reported ? reportedAgain : reported) = true;
                wait.waitedMs = elapsed.count();
                readLockFile(path, wait);
                wait.holders = holdersOf(path);
                report(wait);
            }
            std::this_thread::sleep_for(pause);
            pause = std::min(pause * 2, std::chrono::milliseconds(200));
        }
        if (reported) {
            wait.waitedMs = waited.elapsed(); // and how long in all, now that it is free
            wait.holders.clear();
            report(wait);
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    std::deque<Job> m_jobs;
    bool m_busy = false;
    QString m_busyKey; // the file being written, while m_busy
    LockReporter m_reporter;
    int m_leftovers = 0; // the writer thread's
    std::thread m_thread; // never joined: the program may end while a lock is held (flush has a timeout)
};

Writer& writer()
{
    static Writer* const instance = new Writer; // never destroyed: its thread may outlive main()
    return *instance;
}

// QSettings' keys in an INI file: no slash at either end or twice, any case.
QString folded(const QString& key)
{
    QString normal;
    normal.reserve(key.size());
    for (const QChar c : key) {
        if (c == u'/' && (normal.isEmpty() || normal.endsWith(u'/')))
            continue;
        normal += c.toLower();
    }
    if (normal.endsWith(u'/'))
        normal.chop(1);
    return normal;
}

} // namespace

void setLockReporter(LockReporter reporter)
{
    writer().setReporter(std::move(reporter));
}

void write(const QString& file, std::function<void(QSettings&)> change, std::function<void(QSettings::Status)> done)
{
    writer().post(file, std::move(change), std::move(done));
}

bool flush(std::chrono::milliseconds timeout)
{
    return writer().flush(timeout);
}

bool flush(const QString& file, std::chrono::milliseconds timeout)
{
    return writer().flush(file, timeout);
}

bool pending(const QString& file)
{
    return writer().pending(file);
}

bool writeAndWait(const QString& file, std::function<void(QSettings&)> change, std::chrono::milliseconds timeout)
{
    auto status = std::make_shared<std::promise<QSettings::Status>>();
    std::future<QSettings::Status> written = status->get_future();
    write(file, std::move(change), [status](QSettings::Status s) { status->set_value(s); });
    if (written.wait_for(timeout) != std::future_status::ready)
        return true; // on its way
    return written.get() == QSettings::NoError;
}

Store& Store::of(const QString& file)
{
    static QMutex mutex;
    static auto* const stores = new std::map<QString, std::unique_ptr<Store>>; // never destroyed, as the writer
    const QString path = QFileInfo(file).absoluteFilePath();
    const QMutexLocker locked(&mutex);
    auto& store = (*stores)[keyOf(path)];
    if (!store)
        store.reset(new Store(path));
    return *store;
}

Store::Store(QString file)
    : m_file(std::move(file))
{
}

// Read once, and again when the file changed on disk (a hand edit, a backup
// put back, a test) while nothing is on its way to it.
void Store::freshLocked() const
{
    if (m_loaded && m_pending > 0)
        return;
    const QFileInfo info(m_file);
    const bool exists = info.exists();
    const qint64 size = exists ? info.size() : -1;
    const QDateTime modified = exists ? info.lastModified(QTimeZone::UTC) : QDateTime();
    if (m_loaded && size == m_size && modified == m_modified)
        return;
    m_values.clear();
    if (exists) {
        const QSettings file(m_file, QSettings::IniFormat);
        for (const QString& key : file.allKeys())
            m_values.insert(folded(key), {key, file.value(key)});
    }
    m_loaded = true;
    m_size = size;
    m_modified = modified;
}

void Store::written(QSettings::Status status)
{
    const QMutexLocker locked(&m_mutex);
    // All on disk: read again when next asked, as QSettings has the file now
    // (its cache, not the disk), with whatever else was written meanwhile
    // (the staging of a plugin update writes through a QSettings of its own).
    // Not written (the writer says so): what is in memory stays; QSettings
    // keeps the change to try with the next.
    if (--m_pending == 0 && status == QSettings::NoError)
        m_loaded = false;
}

QVariant Store::value(const QString& key, const QVariant& fallback) const
{
    const QMutexLocker locked(&m_mutex);
    freshLocked();
    const auto it = m_values.constFind(folded(key));
    return it == m_values.cend() ? fallback : it->value;
}

bool Store::contains(const QString& key) const
{
    const QMutexLocker locked(&m_mutex);
    freshLocked();
    return m_values.contains(folded(key));
}

QStringList Store::childKeys(const QString& group) const
{
    const QMutexLocker locked(&m_mutex);
    freshLocked();
    const QString prefix = folded(group) + u'/';
    const auto& values = std::as_const(m_values);
    QStringList keys;
    for (auto it = values.lowerBound(prefix); it != values.cend() && it.key().startsWith(prefix); ++it) {
        if (!it.key().sliced(prefix.size()).contains(u'/'))
            keys << it->key.sliced(it->key.lastIndexOf(u'/') + 1);
    }
    return keys;
}

QStringList Store::childGroups() const
{
    const QMutexLocker locked(&m_mutex);
    freshLocked();
    QStringList groups;
    QSet<QString> seen;
    for (auto it = m_values.cbegin(); it != m_values.cend(); ++it) {
        const qsizetype slash = it.key().indexOf(u'/');
        if (slash <= 0 || seen.contains(it.key().first(slash)))
            continue;
        seen.insert(it.key().first(slash));
        const QString& key = it->key;
        const qsizetype start = key.indexOf(QRegularExpression(u"[^/]"_s));
        groups << key.sliced(start, key.indexOf(u'/', start) - start);
    }
    return groups;
}

void Store::setValue(const QString& key, const QVariant& value)
{
    {
        const QMutexLocker locked(&m_mutex);
        freshLocked();
        Entry& entry = m_values[folded(key)];
        if (entry.key.isEmpty())
            entry.key = key;
        entry.value = value;
        ++m_pending;
    }
    write(m_file, [key, value](QSettings& s) { s.setValue(key, value); }, [this](QSettings::Status s) { written(s); });
}

void Store::remove(const QString& key)
{
    {
        const QMutexLocker locked(&m_mutex);
        freshLocked();
        const QString exact = folded(key);
        const QString under = exact + u'/';
        m_values.remove(exact);
        for (auto it = m_values.lowerBound(under); it != m_values.end() && it.key().startsWith(under);)
            it = m_values.erase(it);
        ++m_pending;
    }
    write(m_file, [key](QSettings& s) { s.remove(key); }, [this](QSettings::Status s) { written(s); });
}

} // namespace ws::ini
