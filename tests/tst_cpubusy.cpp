#include "platform/CpuBusy.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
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

struct Noted {
    QString event;
    QJsonObject details;
};

// What the watch wrote down, from its own thread.
class Notes {
public:
    CpuBusyWatch::Sink sink()
    {
        return [this](const QString& event, QJsonObject details) {
            const std::lock_guard lock(m_mutex);
            m_notes.push_back({event, std::move(details)});
        };
    }
    std::vector<Noted> all()
    {
        const std::lock_guard lock(m_mutex);
        return m_notes;
    }
    std::vector<Noted> of(const QString& event)
    {
        std::vector<Noted> some;
        for (const Noted& note : all()) {
            if (note.event == event)
                some.push_back(note);
        }
        return some;
    }
    int count(const QString& event) { return static_cast<int>(of(event).size()); }
    QByteArray text()
    {
        QByteArray text;
        for (const Noted& note : all())
            text += note.event.toUtf8() + ' ' + QJsonDocument(note.details).toJson(QJsonDocument::Compact) + '\n';
        return text;
    }

private:
    std::mutex m_mutex;
    std::vector<Noted> m_notes;
};

// Readings a tenth of a second apart, busy after two of them.
CpuBusyWatch::Options quick()
{
    return {.every = 100ms, .cores = 0.5, .readings = 2, .look = 150ms, .between = 10ms, .threads = 3, .looks = 3,
        .again = 60'000ms, .episodes = 8, .context = {}};
}

// A loop gone wrong: computes until told to stop.
Q_NEVER_INLINE void spin(const std::atomic<bool>& stop)
{
    volatile quint64 sum = 0;
    while (!stop.load(std::memory_order_relaxed)) {
        for (int i = 0; i < 10'000; ++i)
            sum = sum + static_cast<quint64>(i);
    }
}

// A thread of the program's that computes without end, under a name of its own.
class Spinner {
public:
    Spinner()
        : m_thread([this] {
            ::SetThreadDescription(::GetCurrentThread(), L"TestSpinner");
            spin(m_stop);
        })
    {
    }
    ~Spinner() { stop(); }
    void stop()
    {
        m_stop.store(true);
        if (m_thread.joinable())
            m_thread.join();
    }

private:
    std::atomic<bool> m_stop {false};
    std::thread m_thread;
};

bool hasCallOf(const QJsonObject& thread, QLatin1StringView module)
{
    for (const QJsonValue calls : thread.value(u"calls"_s).toArray()) {
        for (const QJsonValue call : calls.toArray()) {
            if (call.toString().startsWith(module, Qt::CaseInsensitive))
                return true;
        }
    }
    return false;
}

} // namespace

class CpuBusyTest : public QObject {
    Q_OBJECT

private slots:
    // At rest: nothing is written.
    void quietAtRest()
    {
        Notes notes;
        {
            CpuBusyWatch watch(notes.sink(), quick());
            QTest::qWait(700);
        }
        QVERIFY2(notes.all().empty(), notes.text().constData());
    }

    // A short burst (a search, a window opening) is not what this is for.
    void quietForAShortBurst()
    {
        Notes notes;
        {
            CpuBusyWatch::Options options = quick();
            options.readings = 6;
            CpuBusyWatch watch(notes.sink(), options);
            {
                Spinner spinner;
                QTest::qWait(250);
            }
            QTest::qWait(500);
        }
        QVERIFY2(notes.all().empty(), notes.text().constData());
    }

    // A thread that computes on and on: how much, which thread, in which calls; and when it was over.
    void writesDownTheBusyThread()
    {
        Notes notes;
        std::atomic<qint64> frames {0};
        CpuBusyWatch::Options options = quick();
        options.context = [&frames] { return QJsonObject {{u"launcher"_s, frames.fetch_add(40) + 40}, {u"settings"_s, 7}}; };
        CpuBusyWatch watch(notes.sink(), options);
        Spinner spinner;
        QTRY_VERIFY2_WITH_TIMEOUT(notes.count(u"cpu-busy-thread"_s) >= 1, notes.text().constData(), 10'000);

        const std::vector<Noted> busy = notes.of(u"cpu-busy"_s);
        QCOMPARE(busy.size(), 1u);
        const QJsonObject first = busy[0].details;
        QCOMPARE(first.value(u"episode"_s).toInt(), 1);
        QCOMPARE(first.value(u"sample"_s).toInt(), 1);
        QVERIFY2(first.value(u"cores"_s).toDouble() >= 0.5, notes.text().constData());
        QVERIFY2(first.value(u"cores"_s).toDouble() < 2.5, notes.text().constData()); // one thread spins
        QVERIFY(first.value(u"processors"_s).toInt() >= 1);
        // What counted up while it was busy: the window that kept drawing; the one that did not is left out.
        const QJsonObject counted = first.value(u"counted"_s).toObject();
        QVERIFY2(counted.value(u"launcher"_s).toInt() >= 80, notes.text().constData());
        QVERIFY2(!counted.contains(u"settings"_s), notes.text().constData());

        const QJsonObject top = notes.of(u"cpu-busy-thread"_s)[0].details;
        QCOMPARE(top.value(u"rank"_s).toInt(), 1);
        QCOMPARE(top.value(u"name"_s).toString(), u"TestSpinner"_s);
        QVERIFY2(top.value(u"ms"_s).toInt() * 2 >= top.value(u"of_ms"_s).toInt(), notes.text().constData());
        QVERIFY2(hasCallOf(top, "tst_cpubusy.exe+"_L1), notes.text().constData());
        // A thread at rest is not among the busiest: this one, waiting here.
        for (const Noted& thread : notes.of(u"cpu-busy-thread"_s))
            QVERIFY2(thread.details.value(u"ms"_s).toInt() > 0, notes.text().constData());

        spinner.stop();
        QTRY_VERIFY2_WITH_TIMEOUT(notes.count(u"cpu-busy-end"_s) == 1, notes.text().constData(), 10'000);
        const QJsonObject end = notes.of(u"cpu-busy-end"_s)[0].details;
        QCOMPARE(end.value(u"episode"_s).toInt(), 1);
        QCOMPARE(end.value(u"samples"_s).toInt(), 1);
        QCOMPARE(notes.count(u"cpu-busy"_s), 1); // written once while it lasted
    }

    // Lasting: written down again after `again`, as the same episode.
    void againWhileItLasts()
    {
        Notes notes;
        CpuBusyWatch::Options options = quick();
        options.again = 400ms;
        CpuBusyWatch watch(notes.sink(), options);
        Spinner spinner;
        QTRY_VERIFY2_WITH_TIMEOUT(notes.count(u"cpu-busy"_s) >= 2, notes.text().constData(), 15'000);
        const std::vector<Noted> busy = notes.of(u"cpu-busy"_s);
        QCOMPARE(busy[1].details.value(u"episode"_s).toInt(), 1);
        QCOMPARE(busy[1].details.value(u"sample"_s).toInt(), 2);
        QVERIFY(busy[1].details.value(u"seconds"_s).toInt() >= busy[0].details.value(u"seconds"_s).toInt());
    }

    // No more episodes than asked for in one run: a journal is not filled with them.
    void onlySoManyEpisodes()
    {
        Notes notes;
        CpuBusyWatch::Options options = quick();
        options.episodes = 1;
        CpuBusyWatch watch(notes.sink(), options);
        for (int i = 0; i < 2; ++i) {
            Spinner spinner;
            if (i == 0)
                QTRY_VERIFY2_WITH_TIMEOUT(notes.count(u"cpu-busy"_s) == 1, notes.text().constData(), 10'000);
            else
                QTest::qWait(900);
            spinner.stop();
            if (i == 0)
                QTRY_VERIFY2_WITH_TIMEOUT(notes.count(u"cpu-busy-end"_s) == 1, notes.text().constData(), 10'000);
        }
        QTest::qWait(300);
        QCOMPARE(notes.count(u"cpu-busy"_s), 1);
        QCOMPARE(notes.count(u"cpu-busy-end"_s), 1);
    }

    // Ending while a look is under way does not wait it out.
    void endsAtOnce()
    {
        Notes notes;
        CpuBusyWatch::Options options = quick();
        options.look = 30'000ms;
        Spinner spinner;
        QElapsedTimer timer;
        {
            CpuBusyWatch watch(notes.sink(), options);
            QTRY_VERIFY2_WITH_TIMEOUT(notes.count(u"cpu-busy"_s) == 1, notes.text().constData(), 10'000);
            timer.start();
        }
        QVERIFY2(timer.elapsed() < 3000, QByteArray::number(timer.elapsed()).constData());
        QCOMPARE(notes.count(u"cpu-busy-thread"_s), 0);
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    CpuBusyTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_cpubusy.moc"
