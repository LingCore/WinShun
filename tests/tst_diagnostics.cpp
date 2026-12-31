#include "DiagnosticLog.h"
#include "Diagnostics.h"
#include "ContentIndexer.h"
#include "Log.h"
#include "RepeatFilter.h"
#include "Wtf8.h"
#include "platform/CpuBusy.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>
#include <QScopeGuard>

#include <atomic>
#include <thread>

#include <miniz.h>
#include <windows.h>

using namespace Qt::StringLiterals;
using namespace ws;

namespace {
void write(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(bytes), bytes.size());
}
QList<QJsonObject> events(const std::vector<diagnostics::Log::File>& files)
{
    QList<QJsonObject> out;
    for (const auto& file : files) {
        for (const QByteArray& line : file.bytes.split('\n')) {
            if (!line.isEmpty())
                out.append(QJsonDocument::fromJson(line).object());
        }
    }
    return out;
}
QMap<QString, QByteArray> unpack(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray bytes = file.readAll();
    mz_zip_archive zip {};
    if (!mz_zip_reader_init_mem(&zip, bytes.constData(), static_cast<size_t>(bytes.size()), 0))
        return {};
    QMap<QString, QByteArray> files;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
        mz_zip_archive_file_stat stat {};
        if (!mz_zip_reader_file_stat(&zip, i, &stat))
            break;
        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
        if (data) {
            files[QString::fromUtf8(stat.m_filename)]
                = QByteArray(static_cast<const char*>(data), static_cast<qsizetype>(size));
            mz_free(data);
        }
    }
    mz_zip_reader_end(&zip);
    return files;
}
} // namespace

class DiagnosticsTest : public QObject {
    Q_OBJECT
private slots:
    void cleanup()
    {
        diagnostics::setBeforeWriteForTest({});
        diagnostics::initialize({});
    }
    // A disk that takes seconds to answer: whoever records an event is not
    // held up (a user's search window stood still for 49 s making the
    // journal's folder), and nothing is lost or put out of order.
    void recordDoesNotWaitForTheDisk()
    {
        QTemporaryDir dir;
        diagnostics::initialize(dir.path());
        std::atomic<bool> answers = false;
        diagnostics::setBeforeWriteForTest([&] {
            for (int i = 0; i < 200 && !answers; ++i) // 2 s at most
                ::Sleep(10);
        });
        QElapsedTimer called;
        called.start();
        for (int i = 0; i < 3; ++i)
            diagnostics::record(u"slow-disk"_s, {{u"number"_s, i}});
        const qint64 took = called.elapsed();
        answers = true;
        QVERIFY2(took < 500, qPrintable(u"record() took %1 ms"_s.arg(took)));
        // What was recorded is in the very next export, in order.
        const auto records = events(diagnostics::current()->snapshot());
        QCOMPARE(records.size(), 3);
        for (int i = 0; i < 3; ++i)
            QCOMPARE(records[i].value(u"details"_s).toObject().value(u"number"_s).toInt(-1), i);
    }
    void boundedRotationAndUnicode()
    {
        QTemporaryDir dir;
        diagnostics::Log log(dir.path(), {1024, 512, 7});
        for (int i = 0; i < 100; ++i)
            QVERIFY(log.append(u"progress"_s, {{u"number"_s, i}, {u"message"_s, u"中文内容"_s.repeated(300)}}));
        const auto files = log.snapshot();
        QCOMPARE(files.size(), std::size_t(3));
        qint64 bytes = 0;
        for (const auto& file : files) {
            QVERIFY(file.bytes.size() <= 1024);
            bytes += file.bytes.size();
            for (const QByteArray& line : file.bytes.split('\n')) {
                if (line.isEmpty())
                    continue;
                QVERIFY(line.size() + 1 <= 512);
                QJsonParseError error;
                QVERIFY(QJsonDocument::fromJson(line, &error).isObject());
                QCOMPARE(error.error, QJsonParseError::NoError);
            }
        }
        QVERIFY(bytes <= 3072);
        QVERIFY(events(files).last().value(u"details"_s).toObject().value(u"truncated"_s).toBool());
        diagnostics::Log tiny(dir.filePath(u"tiny"_s), {256, 256, 7});
        QVERIFY(tiny.append(QString(500, u'\n'), {{u"message"_s, QString(1000, u'\t')}}));
        for (const auto& file : tiny.snapshot()) {
            QVERIFY(file.bytes.size() <= 256);
            QVERIFY(QJsonDocument::fromJson(file.bytes.trimmed()).isObject());
        }
    }
    void concurrentWritersKeepCompleteRecords()
    {
        QTemporaryDir dir;
        diagnostics::Log log(dir.path(), {1 << 20, 8192, 7});
        std::atomic<int> failures = 0;
        {
            std::vector<std::jthread> threads;
            for (int t = 0; t < 6; ++t)
                threads.emplace_back([&, t] {
                    for (int i = 0; i < 100; ++i) {
                        if (!log.append(u"writer"_s, {{u"thread"_s, t}, {u"number"_s, i}}))
                            ++failures;
                    }
                });
        }
        QCOMPARE(failures.load(), 0);
        const auto records = events(log.snapshot());
        QCOMPARE(records.size(), 600);
        QSet<QString> pairs;
        for (const auto& record : records) {
            const auto details = record.value(u"details"_s).toObject();
            pairs.insert(QString::number(details.value(u"thread"_s).toInt()) + u':'
                + QString::number(details.value(u"number"_s).toInt()));
        }
        QCOMPARE(pairs.size(), 600);
    }
    void failedRotationDoesNotGrowTheLog()
    {
        QTemporaryDir dir;
        diagnostics::Log log(dir.path(), {256, 256, 7});
        QVERIFY(log.append(u"first"_s));
        QVERIFY(QDir().mkpath(dir.filePath(u"events.1.jsonl"_s)));
        bool refused = false;
        for (int i = 0; i < 10; ++i)
            refused |= !log.append(u"more"_s);
        QVERIFY(refused);
        QVERIFY(QFileInfo(dir.filePath(u"events.jsonl"_s)).size() <= 256);
        QVERIFY(QFileInfo(dir.filePath(u"events.1.jsonl"_s)).isDir());
    }
    void expiryOnlyRemovesOwnedFiles()
    {
        QTemporaryDir dir;
        diagnostics::Log log(dir.path());
        QVERIFY(log.append(u"old"_s));
        write(log.archivePath(), "old archive");
        const QString unrelated = QDir(dir.path()).filePath(u"user-notes.log"_s);
        write(unrelated, "keep");
        for (const QString& path : {QDir(dir.path()).filePath(u"events.jsonl"_s), log.archivePath(), unrelated}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTimeUtc().addDays(-8), QFileDevice::FileModificationTime));
        }
        log.prune();
        QVERIFY(log.snapshot().empty());
        QVERIFY(!QFileInfo::exists(log.archivePath()));
        QVERIFY(QFileInfo::exists(unrelated));
        QVERIFY(log.append(u"new"_s));
        QCOMPARE(events(log.snapshot()).last().value(u"event"_s).toString(), u"new"_s);
    }
    void exportWhitelistsAndOverwrites()
    {
        QTemporaryDir dir;
        const QString data = dir.filePath(u"portable/data"_s);
        const QString service = dir.filePath(u"service"_s);
        diagnostics::Log log(data + u"/diagnostics"_s);
        QVERIFY(log.append(u"content-progress"_s, {{u"done"_s, 12}}));
        write(data + u"/WinShun.log"_s, "app warning");
        write(service + u"/service.log"_s, "service warning");
        write(data + u"/plugins.log"_s, QByteArray(300 * 1024, 'p') + "plugin log tail");
        // The screenshot plugin's journal goes along; its settings and pictures do not.
        write(data + u"/plugins/winshun.capture.data/diagnostics/events.jsonl"_s, "capture journal");
        write(data + u"/plugins/winshun.calendar.data/diagnostics/events.jsonl"_s, "clock journal");
        write(data + u"/plugins/winshun.calendar.data/diagnostics/events.1.jsonl"_s, "previous clock journal");
        for (const QString& name : {u"WinShun.ini"_s, u"clipboard/clipboard.db"_s, u"history.txt"_s, u"mcp.log"_s,
                 u"plugins/winshun.calendar.data/calendar.json"_s,
                 u"content/document.texts"_s, u"plugins/winshun.capture.data/capture.ini"_s,
                 u"plugins/winshun.capture.data/capture-history/1.png"_s})
            write(data + u'/' + name, "PRIVATE_DATA_DO_NOT_EXPORT");
        const QJsonObject clipboard {{u"max_read_records"_s, 16},
            {u"recent_reads"_s, QJsonArray {QJsonObject {{u"outcome"_s, u"captured"_s}, {u"sequence_after"_s, 42}}}}};
        const auto first = diagnostics::exportArchive(log, data, service, {{u"run"_s, 1}, {u"clipboard"_s, clipboard}});
        QVERIFY2(first.error.isEmpty(), qPrintable(first.error));
        auto files = unpack(first.path);
        QCOMPARE(files.size(), 8);
        QCOMPARE(files[u"calendar/events.jsonl"_s], QByteArray("clock journal"));
        QCOMPARE(files[u"calendar/events.1.jsonl"_s], QByteArray("previous clock journal"));
        QCOMPARE(files[u"capture/events.jsonl"_s], QByteArray("capture journal"));
        QVERIFY(files.contains(u"app/plugins.log"_s));
        QVERIFY(files[u"app/plugins.log"_s].endsWith("plugin log tail"));
        QCOMPARE(files[u"app/plugins.log"_s].size(), 256 * 1024); // only its newest part
        QVERIFY(files.contains(u"summary.json"_s));
        QVERIFY(files.contains(u"events.jsonl"_s));
        QVERIFY(files.contains(u"app/WinShun.log"_s));
        QVERIFY(files.contains(u"service/service.log"_s));
        const auto summary = QJsonDocument::fromJson(files[u"summary.json"_s]).object();
        QCOMPARE(summary[u"clipboard"_s].toObject(), clipboard);
        QVERIFY(summary[u"privacy"_s].toString().contains(u"256 KB"));
        QVERIFY(summary[u"privacy"_s].toString().contains(u"without payloads or content hashes"));
        for (const auto& bytes : files)
            QVERIFY(!bytes.contains("PRIVATE_DATA_DO_NOT_EXPORT"));
        const auto second = diagnostics::exportArchive(log, data, service, {{u"run"_s, 2}});
        QCOMPARE(second.path, first.path);
        QVERIFY(second.error.isEmpty());
        files = unpack(second.path);
        QCOMPARE(QJsonDocument::fromJson(files[u"summary.json"_s]).object().value(u"run"_s).toInt(), 2);
        QCOMPARE(QDir(log.folder()).entryList({u"*.zip"_s}, QDir::Files).size(), 1);
    }

    // GitHub #858: update.log and setup.log go into the diagnostics bundle,
    // bounded to 256 KB each, while installers/helpers beside them stay out.
    void exportIncludesUpdateLogsBounded()
    {
        QTemporaryDir dir;
        const QString data = dir.filePath(u"data"_s);
        const QString updates = dir.filePath(u"Updates"_s);
        diagnostics::Log log(data + u"/diagnostics"_s);
        write(updates + u"/update.log"_s, QByteArray(300 * 1024, 'u') + "portable update tail");
        write(updates + u"/setup.log"_s, "setup log line");
        write(updates + u"/WinShunUpdate.exe"_s, "DO_NOT_PACK_BINARY");
        const auto exported = diagnostics::exportArchive(log, data, {}, {}, updates);
        QVERIFY2(exported.error.isEmpty(), qPrintable(exported.error));
        const auto files = unpack(exported.path);
        QVERIFY(files.contains(u"app/update.log"_s));
        QCOMPARE(files[u"app/update.log"_s].size(), 256 * 1024);
        QVERIFY(files[u"app/update.log"_s].endsWith("portable update tail"));
        QCOMPARE(files[u"app/setup.log"_s], QByteArray("setup log line"));
        QVERIFY(!files.contains(u"app/WinShunUpdate.exe"_s));
        for (const auto& bytes : files)
            QVERIFY(!bytes.contains("DO_NOT_PACK_BINARY"));
    }
    // GitHub #203: what this copy runs with, as UIPI weighs it, for the
    // summary and the journal's "front-refused".
    void rightsSayWhatACopyRunsWith()
    {
        const QJsonObject own = diagnostics::rightsOf(0);
        static const QStringList levels {u"low"_s, u"medium"_s, u"medium-plus"_s, u"high"_s, u"system"_s};
        QVERIFY2(levels.contains(own.value(u"integrity"_s).toString()), qPrintable(own.value(u"integrity"_s).toString()));
        QVERIFY(own.value(u"elevated"_s).isBool());
        QVERIFY(own.value(u"ui_access"_s).isBool());
        QCOMPARE(diagnostics::rightsOf(::GetCurrentProcessId()), own);
        const QJsonObject env = diagnostics::environment();
        QCOMPARE(env.value(u"rights"_s).toObject(), own);
        QVERIFY(env.value(u"portable_os"_s).isBool());
        // A process that cannot be asked (gone): just that, nothing made up.
        QCOMPARE(diagnostics::rightsOf(0xFFFFFFF0), (QJsonObject {{u"integrity"_s, u"unknown"_s}}));
    }
    void serviceLogRotationAndLockedFileStayBounded()
    {
        QTemporaryDir dir;
        const QString previous = qEnvironmentVariable("ProgramData");
        const auto restore = qScopeGuard([&] {
            ::SetEnvironmentVariableW(
                L"ProgramData", previous.isEmpty() ? nullptr : reinterpret_cast<const wchar_t*>(previous.utf16()));
        });
        QVERIFY(::SetEnvironmentVariableW(L"ProgramData", reinterpret_cast<const wchar_t*>(dir.path().utf16())));
        const QString path = dir.filePath(u"WinShun/service.log"_s);
        write(path, QByteArray(1 << 20, 'x'));
        service::log::write(L"diagnostic test: %ls", L"中文");
        QCOMPARE(QFileInfo(dir.filePath(u"WinShun/service.old.log"_s)).size(), qint64(1 << 20));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains(u"中文"_s.toUtf8()));
        file.close();
        write(path, QByteArray(1 << 20, 'x'));
        const win32::UniqueHandle locked(::CreateFileW(reinterpret_cast<const wchar_t*>(path.utf16()), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        QVERIFY(locked.valid());
        for (int i = 0; i < 20; ++i)
            service::log::write(L"must not grow while rotation is blocked");
        QCOMPARE(QFileInfo(path).size(), qint64(1 << 20));
    }

    void exportBoundsOldGiantLogsAndReportsFailure()
    {
        QTemporaryDir dir;
        diagnostics::Log log(dir.filePath(u"diagnostics"_s));
        write(dir.filePath(u"WinShun.log"_s), QByteArray(2 << 20, 'x') + "newest error");
        const auto result = diagnostics::exportArchive(log, dir.path(), {}, {});
        QVERIFY(result.error.isEmpty());
        const auto files = unpack(result.path);
        QCOMPARE(files[u"app/WinShun.log"_s].size(), 1 << 20);
        QVERIFY(files[u"app/WinShun.log"_s].endsWith("newest error"));
        QFile previousArchive(result.path);
        QVERIFY(previousArchive.open(QIODevice::ReadOnly));
        const QByteArray previousBytes = previousArchive.readAll();
        previousArchive.close();
        {
            const win32::UniqueHandle locked(::CreateFileW(reinterpret_cast<const wchar_t*>(result.path.utf16()),
                GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
            QVERIFY(locked.valid());
            const auto failedReplace = diagnostics::exportArchive(log, dir.path(), {}, {{u"changed"_s, true}});
            QVERIFY(!failedReplace.error.isEmpty());
            QVERIFY(previousArchive.open(QIODevice::ReadOnly));
            QCOMPARE(previousArchive.readAll(), previousBytes);
            previousArchive.close();
        }
        diagnostics::Log blocked(dir.filePath(u"blocked"_s));
        QVERIFY(QDir().mkpath(blocked.archivePath()));
        const auto failed = diagnostics::exportArchive(blocked, dir.path(), {}, {});
        QVERIFY(failed.path.isEmpty());
        QVERIFY(!failed.error.isEmpty());
        QVERIFY(QFileInfo(blocked.archivePath()).isDir());
    }
    void realIndexerRecordsPauseResumeAndCompletion()
    {
        QTemporaryDir dir;
        diagnostics::initialize(dir.filePath(u"profile"_s));
        const QString root = dir.filePath(u"files"_s);
        write(root + u"/private-name.txt"_s, "PRIVATE_DOCUMENT_BODY");
        const std::string rootName = wtf8::fromUtf16(wtf8::view(QDir::toNativeSeparators(root)));
        auto index = std::make_shared<FileIndex>();
        {
            auto lock = index->writeLock();
            const auto id = index->addRoot(rootName);
            index->add(id, "private-name.txt", 0);
        }
        auto content = std::make_shared<ContentIndex>(dir.filePath(u"content"_s));
        std::atomic<bool> ready = false;
        ContentIndexer::Source source;
        source.index = [&] { return index; };
        source.volumes = [&] { return std::vector<ContentIndexer::Volume> {{rootName, false}}; };
        source.ready = [&] { return ready.load(); };
        ContentIndexer::Options options;
        options.extensions = {u"txt"_s};
        using namespace std::chrono_literals;
        ContentIndexer indexer(content, source, options, {0ms, 0ms, 1h, 0ms, 100ms});
        indexer.setSearchBoxOpen(true);
        ready = true;
        indexer.wake();
        QTRY_VERIFY_WITH_TIMEOUT(indexer.reading(), 3000);
        QCOMPARE(indexer.diagnosticStatus().value(u"phase"_s).toString(), u"paused-search-window"_s);
        QTest::qWait(650);
        QCOMPARE(indexer.progress().done, std::size_t(0));
        indexer.setSearchBoxOpen(false);
        QTRY_VERIFY_WITH_TIMEOUT(content->stats().documents == 1 && !indexer.reading(), 8000);
        indexer.stop();
        const auto logs = diagnostics::current()->snapshot();
        QStringList kinds;
        bool pause = false;
        bool heartbeat = false;
        for (const auto& record : events(logs)) {
            kinds.append(record.value(u"event"_s).toString());
            pause |= record.value(u"details"_s).toObject().value(u"phase"_s).toString() == u"paused-search-window"_s;
            heartbeat |= record.value(u"event"_s).toString() == u"content-progress"_s
                && record.value(u"details"_s).toObject().value(u"done"_s).toInt() == 0;
        }
        QVERIFY(kinds.contains(u"content-start"_s));
        QVERIFY(kinds.contains(u"content-finished"_s));
        QVERIFY(pause);
        QVERIFY(heartbeat);
        for (const auto& file : logs) {
            QVERIFY(!file.bytes.contains("PRIVATE_DOCUMENT_BODY"));
            QVERIFY(!file.bytes.contains("private-name.txt"));
        }
    }

    // GitHub #96: a Qt warning ~800 times a second for minutes.
    void repeatFilterCollapsesAStorm()
    {
        using namespace std::chrono_literals;
        diagnostics::RepeatFilter filter; // 3 copies per 10 s
        const auto start = diagnostics::RepeatFilter::Clock::time_point {} + 1h;
        const QString font = u"QFontEngineFT: Failed to create FreeType font engine"_s;
        int written = 0;
        for (int i = 0; i < 8000; ++i) { // 10 s of it, one a millisecond...
            const auto verdict = filter.check(font, QtWarningMsg, start + std::chrono::microseconds(i * 1250));
            written += verdict.write;
            QVERIFY(verdict.repeats.empty());
        }
        QCOMPARE(written, 3);
        const auto next = filter.check(font, QtWarningMsg, start + 10s); // ...and on
        QVERIFY(next.write); // a new window, its first copy
        QCOMPARE(next.repeats.size(), std::size_t(1));
        QCOMPARE(next.repeats[0].message, font);
        QCOMPARE(next.repeats[0].kind, int(QtWarningMsg));
        QCOMPARE(next.repeats[0].times, 7997);
        QVERIFY(next.repeats[0].span > 9s);
        // It stops: the count comes with the next other message once the
        // window is over, or at exit.
        QVERIFY(filter.check(font, QtWarningMsg, start + 10s + 1ms).write);
        QVERIFY(filter.check(font, QtWarningMsg, start + 10s + 2ms).write);
        QVERIFY(!filter.check(font, QtWarningMsg, start + 10s + 3ms).write);
        const auto before = filter.check(u"Idle trim: 420 MB"_s, QtWarningMsg, start + 15s);
        QVERIFY(before.write);
        QVERIFY(before.repeats.empty()); // its window still open
        const auto other = filter.check(u"Update check failed: 0 12002"_s, QtWarningMsg, start + 25s);
        QVERIFY(other.write);
        QCOMPARE(other.repeats.size(), std::size_t(1));
        QCOMPARE(other.repeats[0].times, 1);
        QVERIFY(filter.check(u"Update check failed: 0 12002"_s, QtWarningMsg, start + 25s).write); // its 2nd copy
        QVERIFY(filter.takeAll().empty()); // nothing left out
    }
    void repeatFilterKeepsMessagesApart()
    {
        using namespace std::chrono_literals;
        diagnostics::RepeatFilter filter({2, 10s, 64});
        const auto start = diagnostics::RepeatFilter::Clock::time_point {} + 1h;
        const QString a = u"QFontEngineFT: Failed to create FreeType font engine"_s;
        const QString b = u"Failed to compute left/right minimum bearings for \"MS Sans Serif\""_s;
        int writtenA = 0;
        int writtenB = 0;
        for (int i = 0; i < 100; ++i) { // interleaved, as Qt gives them
            writtenA += filter.check(a, QtWarningMsg, start + i * 1ms).write;
            writtenB += filter.check(b, QtCriticalMsg, start + i * 1ms).write;
        }
        QCOMPARE(writtenA, 2);
        QCOMPARE(writtenB, 2);
        // Once a minute, never held back; the first one after the storms
        // hands over both counts, each with its own level.
        for (int i = 0; i < 5; ++i) {
            const auto verdict = filter.check(u"Idle trim: 40 MB"_s, QtWarningMsg, start + i * 1min);
            QVERIFY(verdict.write);
            QCOMPARE(verdict.repeats.size(), std::size_t(i == 1 ? 2 : 0));
            for (const auto& repeat : verdict.repeats) {
                QCOMPARE(repeat.times, 98);
                QCOMPARE(repeat.kind, int(repeat.message == a ? QtWarningMsg : QtCriticalMsg));
            }
        }
        QVERIFY(filter.takeAll().empty());
        diagnostics::RepeatFilter atExit({2, 10s, 64});
        for (int i = 0; i < 50; ++i)
            atExit.check(a, QtWarningMsg, start + i * 1ms);
        const auto left = atExit.takeAll();
        QCOMPARE(left.size(), std::size_t(1));
        QCOMPARE(left[0].times, 48);
        QVERIFY(atExit.takeAll().empty());
    }
    void repeatFilterFollowsALimitedNumber()
    {
        using namespace std::chrono_literals;
        diagnostics::RepeatFilter filter({1, 10s, 4});
        const auto start = diagnostics::RepeatFilter::Clock::time_point {} + 1h;
        for (int i = 0; i < 4; ++i)
            QVERIFY(filter.check(u"message %1"_s.arg(i), QtWarningMsg, start).write);
        // Not followed: every copy written, as before.
        for (int i = 0; i < 5; ++i)
            QVERIFY(filter.check(u"one more"_s, QtWarningMsg, start + 1ms).write);
        QVERIFY(!filter.check(u"message 0"_s, QtWarningMsg, start + 2ms).write);
        // The windows over: room again.
        QVERIFY(filter.check(u"one more"_s, QtWarningMsg, start + 11s).write);
        QVERIFY(!filter.check(u"one more"_s, QtWarningMsg, start + 11s).write);
        const auto left = filter.takeAll();
        QCOMPARE(left.size(), std::size_t(1));
        QCOMPARE(left[0].message, u"one more"_s);
    }
    // A full table must not mean no throttling: a storm whose text varies.
    void repeatFilterCapsWhatTheTableCannotFollow()
    {
        using namespace std::chrono_literals;
        diagnostics::RepeatFilter filter({1, 10s, 4, 5});
        const auto start = diagnostics::RepeatFilter::Clock::time_point {} + 1h;
        for (int i = 0; i < 4; ++i)
            QVERIFY(filter.check(u"message %1"_s.arg(i), QtWarningMsg, start).write);
        int written = 0;
        for (int i = 0; i < 1000; ++i) // "font X failed", a new X each time
            written += filter.check(u"font %1 failed"_s.arg(i), QtWarningMsg, start + i * 1ms).write;
        QCOMPARE(written, 5);
        // The window over: the count comes with the next message, a new window starts.
        const auto next = filter.check(u"font again failed"_s, QtWarningMsg, start + 11s);
        QVERIFY(next.write);
        QCOMPARE(next.repeats.size(), std::size_t(1));
        QCOMPARE(next.repeats[0].times, 995);
    }
    void repeatFilterOtherCountComesBack()
    {
        using namespace std::chrono_literals;
        diagnostics::RepeatFilter filter({1, 10s, 2, 3});
        const auto start = diagnostics::RepeatFilter::Clock::time_point {} + 1h;
        for (int i = 0; i < 2; ++i)
            filter.check(u"message %1"_s.arg(i), QtWarningMsg, start);
        for (int i = 0; i < 10; ++i)
            filter.check(u"other %1"_s.arg(i), QtCriticalMsg, start + i * 1ms);
        const auto next = filter.check(u"later"_s, QtWarningMsg, start + 20s);
        QVERIFY(next.write);
        QCOMPARE(next.repeats.size(), std::size_t(1));
        QCOMPARE(next.repeats[0].message, diagnostics::RepeatFilter::otherMessages());
        QCOMPARE(next.repeats[0].times, 7);
        QCOMPARE(next.repeats[0].kind, int(QtCriticalMsg));
        // At exit too.
        for (int i = 0; i < 2; ++i)
            filter.check(u"kept %1"_s.arg(i), QtWarningMsg, start + 30s);
        for (int i = 0; i < 6; ++i)
            filter.check(u"x %1"_s.arg(i), QtWarningMsg, start + 30s);
        const auto left = filter.takeAll();
        QCOMPARE(left.size(), std::size_t(1));
        QCOMPARE(left[0].times, 3);
    }
    // The crash's cause is never left out, even when its text is a storm's.
    void repeatFilterAlwaysWritesFatal()
    {
        using namespace std::chrono_literals;
        diagnostics::RepeatFilter filter({1, 10s, 2, 1});
        const auto start = diagnostics::RepeatFilter::Clock::time_point {} + 1h;
        const QString text = u"out of memory"_s;
        for (int i = 0; i < 5; ++i)
            filter.check(text, QtWarningMsg, start + i * 1ms);
        QVERIFY(!filter.check(text, QtWarningMsg, start + 6ms).write);
        QVERIFY(filter.check(text, QtFatalMsg, start + 7ms).write);
        // ...also with the table full of others.
        filter.check(u"a"_s, QtWarningMsg, start);
        QVERIFY(filter.check(u"never seen fatal"_s, QtFatalMsg, start + 8ms).write);
        QVERIFY(filter.check(u"never seen fatal 2"_s, QtFatalMsg, start + 9ms).write);
    }

    void writeWindowCountsBulkReadsInTheSameInterval()
    {
        using W = CpuBusyWatch::WriteWindow;
        constexpr std::uint64_t mb = 1ULL << 20;
        W window;
        window.push(0, 0, 0, 0);
        // Two pauses from feedback ef31662c. Most input came from the index service.
        window.push(110'000, 1148 * mb, 98 * mb, 5'404'727'164ULL);
        auto d = window.delta();
        QVERIFY(!W::isWriteStorm(d.writeBytes, d.readBytes, 1024 * mb, 2048 * mb));
        window.push(0, 0, 0, 0);
        window.push(131'000, 1506 * mb, 55 * mb, 5'023'761'005ULL);
        d = window.delta();
        QVERIFY(!W::isWriteStorm(d.writeBytes, d.readBytes, 1024 * mb, 2048 * mb));

        // Earlier progress must not excuse a later loop. Direct reads can appear in both counters.
        window.push(731'000, 2530 * mb, 311 * mb, 5'023'761'005ULL + 256 * mb);
        d = window.delta();
        QCOMPARE(d.readBytes, 256 * mb);
        QVERIFY(W::isWriteStorm(d.writeBytes, d.readBytes, 1024 * mb, 2048 * mb));
    }

    void writeWindowDetectsWriteAmplificationNotNormalIndexing()
    {
        using W = CpuBusyWatch::WriteWindow;
        constexpr std::uint64_t kMB = 1ULL << 20;
        constexpr std::uint64_t kLogBytes = 512 * kMB;
        constexpr std::uint64_t kUnconditional = 2048 * kMB;

        // Rolling 10-minute window prunes samples older than the window.
        W win(600'000);
        win.push(0, 100 * kMB, 10 * kMB);
        win.push(300'000, 400 * kMB, 20 * kMB);
        win.push(600'000, 700 * kMB, 30 * kMB);
        auto d = win.delta();
        QCOMPARE(d.ms, qint64(600'000));
        QCOMPARE(d.writeBytes, 600 * kMB);
        QCOMPARE(d.readBytes, 20 * kMB);
        QVERIFY(W::isWriteStorm(d.writeBytes, d.readBytes, kLogBytes, kUnconditional));

        // 5 minutes later, the t=0 sample drops out: remaining delta is 300 MB (below 512 MB).
        win.push(900'000, 700 * kMB, 30 * kMB);
        d = win.delta();
        QCOMPARE(d.writeBytes, 300 * kMB);
        QVERIFY(!W::isWriteStorm(d.writeBytes, d.readBytes, kLogBytes, kUnconditional));

        // Legitimate first-time content indexing reads far more than it writes: never flagged.
        QVERIFY(!W::isWriteStorm(600 * kMB, 10'000 * kMB, kLogBytes, kUnconditional));
        // Legitimate backup (1:1 read:write below unconditional ceiling): never flagged.
        QVERIFY(!W::isWriteStorm(1500 * kMB, 1500 * kMB, kLogBytes, kUnconditional));
        // Runaway write amplification (Write >= 4x Read): flagged immediately.
        QVERIFY(W::isWriteStorm(512 * kMB, 128 * kMB, kLogBytes, kUnconditional));
        QVERIFY(!W::isWriteStorm(512 * kMB, 129 * kMB, kLogBytes, kUnconditional));
        // Unconditional cap (>= 2 GB in 10 min) always flags.
        QVERIFY(W::isWriteStorm(kUnconditional, kUnconditional, kLogBytes, kUnconditional));

        // Backward clock jump resets safely without underflow.
        win.push(100, 50 * kMB, 5 * kMB);
        QCOMPARE(win.delta().writeBytes, std::uint64_t(0));
    }

    void storageSummaryCountsCategoriesWithoutPaths()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString appDir = root.filePath(u"WinShun"_s);
        const QString dataDir = appDir + u"/data"_s;
        const auto put = [](const QString& path, int size) {
            write(path, QByteArray(size, 'x'));
        };
        put(appDir + u"/WinShun.exe"_s, 1000);
        put(dataDir + u"/index.bin"_s, 200);
        put(dataDir + u"/scope.json"_s, 50);
        put(dataDir + u"/content/1.grams"_s, 300);
        put(dataDir + u"/content/2.texts"_s, 400);
        put(dataDir + u"/clipboard/clipboard.db"_s, 150);
        put(dataDir + u"/clipboard/images/1.png"_s, 250);
        put(dataDir + u"/components/ppocr-v6-ort1.30.0-x64/onnxruntime.dll"_s, 500);
        put(dataDir + u"/plugins/winshun.capture/WinShunCapture.exe"_s, 600);
        put(dataDir + u"/plugins/winshun.capture.data/capture.ini"_s, 75);
        put(dataDir + u"/plugins/winshun.localmodel.data/model.gguf"_s, 2'000'000);
        put(dataDir + u"/Updates/setup.log"_s, 90);
        put(dataDir + u"/backups/WinShun-2026-01-01-000000.zip"_s, 120);
        put(dataDir + u"/diagnostics/events.jsonl"_s, 80);
        put(dataDir + u"/plugins.log"_s, 40);

        const QJsonObject summary = diagnostics::storageSummary(appDir, dataDir, dataDir, true, u"portable"_s);
        QCOMPARE(summary.value(u"install_kind"_s).toString(), u"portable"_s);
        QCOMPARE(summary.value(u"portable"_s).toBool(), true);
        QCOMPARE(summary.value(u"index_in_data"_s).toBool(), true);
        // Portable data\ must not be double-counted into app_bytes.
        QCOMPARE(summary.value(u"app_bytes"_s).toInteger(), qint64(1000));
        QCOMPARE(summary.value(u"index_bytes"_s).toInteger(), qint64(200 + 50 + 300 + 400));
        QCOMPARE(summary.value(u"content_bytes"_s).toInteger(), qint64(300 + 400));
        QCOMPARE(summary.value(u"clipboard_bytes"_s).toInteger(), qint64(400));
        QCOMPARE(summary.value(u"components_bytes"_s).toInteger(), qint64(500));
        QCOMPARE(summary.value(u"plugins_bytes"_s).toInteger(), qint64(600 + 75 + 2'000'000));
        QCOMPARE(summary.value(u"updates_bytes"_s).toInteger(), qint64(90));
        QCOMPARE(summary.value(u"backups_bytes"_s).toInteger(), qint64(120));
        QCOMPARE(summary.value(u"logs_bytes"_s).toInteger(), qint64(120));
        QCOMPARE(summary.value(u"data_bytes"_s).toInteger(),
            qint64(200 + 50 + 300 + 400 + 150 + 250 + 500 + 600 + 75 + 2'000'000 + 90 + 120 + 80 + 40));
        // Only plugins >= 1 MB appear in plugin_bytes to keep summary.json compact.
        const QJsonObject byPlugin = summary.value(u"plugin_bytes"_s).toObject();
        QCOMPARE(byPlugin.value(u"winshun.localmodel"_s).toInteger(), qint64(2'000'000));
        QVERIFY(!byPlugin.contains(u"winshun.capture"_s));
        // Privacy: no absolute paths in serialized JSON.
        const QByteArray text = QJsonDocument(summary).toJson(QJsonDocument::Compact);
        QVERIFY(!text.contains(root.path().toUtf8()));
    }
};
QTEST_GUILESS_MAIN(DiagnosticsTest)
#include "tst_diagnostics.moc"
