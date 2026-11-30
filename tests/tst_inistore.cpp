#include "platform/IniStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

using namespace ws;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace {

// What the writer reported, from its thread.
class Reports {
public:
    Reports()
    {
        ini::setLockReporter([this](const ini::LockWait& wait) {
            const std::lock_guard lock(m_mutex);
            m_waits.push_back(wait);
        });
    }
    ~Reports() { ini::setLockReporter({}); }
    std::vector<ini::LockWait> waits()
    {
        const std::lock_guard lock(m_mutex);
        return m_waits;
    }

private:
    std::mutex m_mutex;
    std::vector<ini::LockWait> m_waits;
};

// A lock file as QLockFile leaves it, held by no one: this process's id and
// program, so that QLockFile takes it for a live lock until it is 30 s old.
void leaveLock(const QString& lockPath)
{
    QFile file(lockPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QString program = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
    file.write(QByteArray::number(QCoreApplication::applicationPid()) + '\n' + program.toUtf8() + "\nhost\n");
}

// QSettings' own write of `file`, on a thread of its own: done or not.
class QtWrite {
public:
    explicit QtWrite(const QString& file)
        : m_thread([this, file] {
            QSettings(file, QSettings::IniFormat).setValue(u"Qt/Wrote"_s, true);
            m_done = true;
        })
    {
    }
    ~QtWrite() { m_thread.join(); }
    bool done() const { return m_done; }

private:
    std::atomic_bool m_done = false;
    std::thread m_thread;
};

} // namespace

class TestIniStore : public QObject {
    Q_OBJECT

private slots:
    // The diagnostics of 2026-11-30: the GUI thread 12–25 s in ~QSettings →
    // QLockFile::tryLock. QSettings waits for a held lock however long it is
    // held; the store's caller does not, and the change is on disk once the
    // lock is free.
    void heldLockDoesNotHoldTheCaller()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"state.ini"_s);
        Reports reports;
        ini::Store& store = ini::Store::of(file);
        QVERIFY(!store.contains(u"Hints/PinAfterOpen"_s)); // read before QSettings below holds the file's mutex
        QLockFile held(file + u".lock"_s);
        QVERIFY(held.tryLock(0));

        {
            QtWrite qt(file); // what the program did until now
            QTest::qWait(600);
            QVERIFY2(!qt.done(), "QSettings no longer waits for a held lock: this test shows nothing");
            QElapsedTimer took;
            took.start();
            store.setValue(u"Hints/PinAfterOpen"_s, 2);
            store.setValue(u"Launcher/PreviewOpen"_s, true);
            QVERIFY2(took.elapsed() < 100, qPrintable(u"the caller waited %1 ms"_s.arg(took.elapsed())));
            QCOMPARE(store.value(u"Hints/PinAfterOpen"_s).toInt(), 2); // from memory, at once
            QCOMPARE(store.value(u"launcher/previewopen"_s).toBool(), true); // any case, as QSettings
            QVERIFY(!ini::flush(1500ms)); // still held
            // Per file, any spelling of its path; another file has nothing on its way.
            QVERIFY(ini::pending(QDir::toNativeSeparators(file).toUpper()));
            QVERIFY(!ini::flush(file, 100ms));
            QVERIFY(!ini::pending(dir.filePath(u"WinShun.ini"_s)));
            QVERIFY(ini::flush(dir.filePath(u"WinShun.ini"_s), 0ms));
            held.unlock();
            QVERIFY(ini::flush(file, 10s));
            QVERIFY(!ini::pending(file));
            QVERIFY(ini::flush(10s));
        }
        const QSettings disk(file, QSettings::IniFormat);
        QCOMPARE(disk.value(u"Hints/PinAfterOpen"_s).toInt(), 2);
        QCOMPARE(disk.value(u"Launcher/PreviewOpen"_s).toBool(), true);
        QCOMPARE(disk.value(u"Qt/Wrote"_s).toBool(), true);

        // Held over a second: reported, with this process among those that
        // have it open, and once more with how long in all.
        const auto waits = reports.waits();
        QVERIFY(waits.size() >= 2);
        QCOMPARE(waits.front().file, u"state.ini"_s);
        QCOMPARE(waits.front().leftover, false);
        QCOMPARE(waits.front().lockPid, QCoreApplication::applicationPid());
        bool here = false;
        for (const auto& [pid, name] : waits.front().holders)
            here = here || pid == ::GetCurrentProcessId();
        QVERIFY2(here, "the holders do not have this process");
        QVERIFY(waits.back().waitedMs >= 1500);
    }

    // A lock file left behind (its process ended, or its deletion did not
    // happen) with a live process's id: QSettings waits until it is 30 s
    // old; the writer removes it at once, and says so.
    void leftoverLockIsRemoved()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"update.ini"_s);
        const QString lock = file + u".lock"_s;
        Reports reports;

        leaveLock(lock);
        {
            QtWrite qt(file);
            QTest::qWait(1500);
            QVERIFY2(!qt.done(), "QSettings no longer waits for a lock left behind: this test shows nothing");
            QFile::remove(lock); // so that it ends
        }

        leaveLock(lock);
        QElapsedTimer took;
        took.start();
        ini::Store::of(file).setValue(u"Usage/LastReport"_s, QDate(2026, 11, 30));
        QVERIFY(ini::flush(5s));
        QVERIFY2(took.elapsed() < 2000, qPrintable(u"written after %1 ms"_s.arg(took.elapsed())));
        QVERIFY(!QFile::exists(lock));
        QCOMPARE(QSettings(file, QSettings::IniFormat).value(u"Usage/LastReport"_s).toDate(), QDate(2026, 11, 30));

        const auto waits = reports.waits();
        QCOMPARE(waits.size(), std::size_t(1));
        QCOMPARE(waits.front().leftover, true);
        QCOMPARE(waits.front().lockPid, QCoreApplication::applicationPid());
        QCOMPARE(waits.front().lockProgram, QFileInfo(QCoreApplication::applicationFilePath()).fileName());
    }

    // Reads as QSettings gives them: groups, keys under a group, removal of a
    // group, and what another writer put into the file meanwhile.
    void readsAsQSettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"state.ini"_s);
        {
            QSettings before(file, QSettings::IniFormat);
            before.setValue(u"Launcher/CenterX"_s, 0.5);
            before.setValue(u"Launcher/Top"_s, 120);
            before.setValue(u"SearchBox/Old"_s, u"x"_s);
            before.setValue(u"PluginUpdates/Staged/winshun.capture"_s, u"1.1.46"_s);
            before.setValue(u"LastChecked"_s, QDateTime(QDate(2026, 11, 30), QTime(10, 0)));
        }
        ini::Store& store = ini::Store::of(file);
        bool ok = false;
        QCOMPARE(store.value(u"Launcher/CenterX"_s).toDouble(&ok), 0.5);
        QVERIFY(ok);
        QCOMPARE(store.value(u"Launcher/Top"_s).toInt(), 120);
        QCOMPARE(store.value(u"Missing"_s, 7).toInt(), 7);
        QCOMPARE(store.value(u"LastChecked"_s).toDateTime(), QDateTime(QDate(2026, 11, 30), QTime(10, 0)));
        QCOMPARE(store.childKeys(u"PluginUpdates/Staged"_s), QStringList {u"winshun.capture"_s});
        QStringList groups = store.childGroups();
        groups.sort();
        QCOMPARE(groups, (QStringList {u"Launcher"_s, u"PluginUpdates"_s, u"SearchBox"_s}));
        QVERIFY(store.contains(u"SearchBox/Old"_s));

        store.remove(u"SearchBox"_s);
        QVERIFY(!store.contains(u"SearchBox/Old"_s));
        QVERIFY(!store.childGroups().contains(u"SearchBox"_s));
        QVERIFY(ini::flush(5s));
        QVERIFY(!QSettings(file, QSettings::IniFormat).contains(u"SearchBox/Old"_s));

        // Changed on disk by someone else, nothing on its way: read again.
        QTest::qWait(20); // another time stamp
        QSettings(file, QSettings::IniFormat).setValue(u"Launcher/Top"_s, 300);
        QCOMPARE(store.value(u"Launcher/Top"_s).toInt(), 300);
    }

    // The few places that must know the file was written (the welcome
    // screen, an update about to restart): a definite failure says false.
    void writeAndWaitSaysFailure()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"WinShun.ini"_s);
        QVERIFY(ini::writeAndWait(file, [](QSettings& s) { s.setValue(u"Setup/Completed"_s, true); }, 5s));
        QCOMPARE(QSettings(file, QSettings::IniFormat).value(u"Setup/Completed"_s).toBool(), true);
        QVERIFY(::SetFileAttributesW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(file).utf16()), FILE_ATTRIBUTE_READONLY));
        QVERIFY(!ini::writeAndWait(file, [](QSettings& s) { s.setValue(u"Setup/Completed"_s, false); }, 5s));
        ::SetFileAttributesW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(file).utf16()), FILE_ATTRIBUTE_NORMAL);
    }
};

QTEST_GUILESS_MAIN(TestIniStore)
#include "tst_inistore.moc"
