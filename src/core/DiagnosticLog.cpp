#include "DiagnosticLog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <system_error>
#include <thread>

using namespace Qt::StringLiterals;

namespace ws::diagnostics {
namespace {
std::atomic<std::shared_ptr<Log>> g_log;
std::atomic<std::shared_ptr<std::function<void()>>> g_beforeWrite;
constexpr int kBackups = 2;
// Lines waiting to be written, at most: a disk that has stopped answering
// does not grow the process. The newest are kept.
constexpr std::size_t kMaxWaiting = 1000;

// The thread record()'s lines are written on, in the order they came. Never
// destroyed: what is recorded on the way out still finds it.
class Writer {
public:
    static Writer& instance()
    {
        static Writer* const writer = new Writer;
        return *writer;
    }

    void post(std::shared_ptr<Log> log, QByteArray bytes)
    {
        std::unique_lock lock(m_mutex);
        if (!m_running) {
            try {
                std::thread([this] { run(); }).detach();
                m_running = true;
            } catch (const std::system_error&) {
                lock.unlock();
                log->write(bytes); // no thread to be had: here and now
                return;
            }
        }
        if (m_waiting.size() >= kMaxWaiting)
            m_waiting.pop_front();
        m_waiting.push_back({std::move(log), std::move(bytes)});
        m_more.notify_one();
    }

    bool wait(std::chrono::milliseconds limit)
    {
        std::unique_lock lock(m_mutex);
        return m_done.wait_for(lock, limit, [this] { return m_waiting.empty() && !m_writing; });
    }

private:
    struct Line {
        std::shared_ptr<Log> log;
        QByteArray bytes;
    };

    void run()
    {
        std::unique_lock lock(m_mutex);
        for (;;) {
            m_more.wait(lock, [this] { return !m_waiting.empty(); });
            Line next = std::move(m_waiting.front());
            m_waiting.pop_front();
            m_writing = true;
            lock.unlock();
            try {
                next.log->write(next.bytes);
            } catch (const std::exception&) {
                // Out of memory: this line is lost, the program is not.
            }
            next = {};
            lock.lock();
            m_writing = false;
            if (m_waiting.empty())
                m_done.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_more;
    std::condition_variable m_done;
    std::deque<Line> m_waiting;
    bool m_running = false;
    bool m_writing = false;
};

void flushAtExit()
{
    flush();
}
} // namespace

Log::Log(QString folder, Limits limits)
    : m_folder(QDir::cleanPath(std::move(folder)))
    , m_limits {std::max<qint64>(256, limits.fileBytes),
          std::clamp<qint64>(limits.entryBytes, 256, std::max<qint64>(256, limits.fileBytes)), std::max(1, limits.days)}
{
    QDir().mkpath(m_folder);
    prune();
}

QString Log::path(int generation) const
{
    return QDir(m_folder).filePath(generation == 0 ? u"events.jsonl"_s : u"events.%1.jsonl"_s.arg(generation));
}

QString Log::archivePath() const
{
    return QDir(m_folder).filePath(u"WinShun-diagnostics.zip"_s);
}

void Log::pruneLocked()
{
    const QDateTime oldest = QDateTime::currentDateTimeUtc().addDays(-m_limits.days);
    for (int i = 0; i <= kBackups; ++i) {
        const QFileInfo file(path(i));
        if (file.exists() && file.lastModified().toUTC() < oldest)
            QFile::remove(file.filePath());
    }
    const QFileInfo archive(archivePath());
    if (archive.exists() && archive.lastModified().toUTC() < oldest)
        QFile::remove(archive.filePath());
}

void Log::prune()
{
    const std::lock_guard lock(m_mutex);
    pruneLocked();
}

QByteArray Log::line(const QString& event, QJsonObject details) const
{
    QJsonObject entry {{u"time"_s, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {u"event"_s, event.left(128)}, {u"details"_s, details}};
    QByteArray bytes = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > m_limits.entryBytes) {
        // Keep valid UTF-8 and valid JSON even for a giant Qt error message.
        const QString message = details.value(u"message"_s).toString();
        entry[u"details"_s] = QJsonObject {{u"truncated"_s, true}};
        if (!message.isEmpty())
            entry[u"details"_s] = QJsonObject {{u"truncated"_s, true}, {u"message"_s, message.left(512)}};
        bytes = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
        if (bytes.size() > m_limits.entryBytes) {
            entry[u"details"_s] = QJsonObject {{u"truncated"_s, true}};
            entry[u"event"_s] = u"truncated-event"_s;
            bytes = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
        }
    }
    return bytes;
}

bool Log::write(const QByteArray& bytes)
{
    if (const auto hook = g_beforeWrite.load())
        (*hook)();
    const std::lock_guard lock(m_mutex);
    if (!QDir().mkpath(m_folder))
        return false;
    pruneLocked();
    for (int i = 0; i <= kBackups; ++i) {
        const QFileInfo target(path(i));
        if (target.exists() && !target.isFile())
            return false;
    }
    if (QFileInfo(path(0)).size() + bytes.size() > m_limits.fileBytes) {
        QFile::remove(path(kBackups));
        for (int i = kBackups - 1; i >= 0; --i) {
            if (QFileInfo::exists(path(i)) && !QFile::rename(path(i), path(i + 1)))
                return false; // do not grow an unrotatable file without bound
        }
    }
    QFile file(path(0));
    return file.open(QIODevice::WriteOnly | QIODevice::Append) && file.write(bytes) == bytes.size();
}

bool Log::append(const QString& event, QJsonObject details)
{
    return write(line(event, std::move(details)));
}

std::vector<Log::File> Log::snapshot()
{
    flush(); // with what was recorded just before
    const std::lock_guard lock(m_mutex);
    pruneLocked();
    std::vector<File> files;
    for (int i = kBackups; i >= 0; --i) {
        QFile file(path(i));
        if (file.open(QIODevice::ReadOnly))
            files.push_back({QFileInfo(file).fileName(), file.read(m_limits.fileBytes)});
    }
    return files;
}

void initialize(const QString& dataFolder)
{
    // What is still waiting when the application goes.
    static const bool once = (qAddPostRoutine(flushAtExit), true);
    Q_UNUSED(once);
    flush();
    g_log.store(dataFolder.isEmpty() ? nullptr : std::make_shared<Log>(QDir(dataFolder).filePath(u"diagnostics"_s)));
}

std::shared_ptr<Log> current()
{
    return g_log.load();
}

bool enabled()
{
    return static_cast<bool>(g_log.load());
}

void record(const QString& event, QJsonObject details)
{
    if (const auto log = current()) {
        QByteArray bytes = log->line(event, std::move(details)); // the time is now's
        Writer::instance().post(log, std::move(bytes));
    }
}

bool flush(std::chrono::milliseconds limit)
{
    return Writer::instance().wait(limit);
}

void setBeforeWriteForTest(std::function<void()> hook)
{
    g_beforeWrite.store(hook ? std::make_shared<std::function<void()>>(std::move(hook)) : nullptr);
}
} // namespace ws::diagnostics
