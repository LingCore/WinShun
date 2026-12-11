#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace ws::diagnostics {

// Only the three owned journal files and the last exported archive are
// cleaned. User files in the same folder are never enumerated or removed.
class Log {
public:
    struct Limits {
        qint64 fileBytes = 1 << 20;
        qint64 entryBytes = 8 << 10;
        int days = 7;
    };
    struct File {
        QString name;
        QByteArray bytes;
    };
    explicit Log(QString folder, Limits limits = {});
    // On disk before it returns. The program's own events go through record().
    bool append(const QString& event, QJsonObject details = {});
    QByteArray line(const QString& event, QJsonObject details) const; // append()'s two halves
    bool write(const QByteArray& line);
    std::vector<File> snapshot(); // bounded copies, consistent with rotation
    QString folder() const { return m_folder; }
    QString archivePath() const;
    void prune();

private:
    void pruneLocked();
    QString path(int generation) const;
    const QString m_folder;
    const Limits m_limits;
    std::mutex m_mutex;
};

void initialize(const QString& dataFolder); // empty disables it (isolated tests)
std::shared_ptr<Log> current();
bool enabled();
// Returns without touching the disk: the line is written on a thread of its
// own. A disk that takes seconds to answer must not hold up whoever has
// something to note, the GUI thread above all (a user's search window stood
// still for 49 s making the journal's folder).
void record(const QString& event, QJsonObject details = {});
// Waits, `limit` at most, until what record() was given is on disk.
bool flush(std::chrono::milliseconds limit = std::chrono::seconds(2));
// For tests: run before each line is written (a disk that is slow to answer).
void setBeforeWriteForTest(std::function<void()> hook);

} // namespace ws::diagnostics
