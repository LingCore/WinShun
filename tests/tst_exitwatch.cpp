#include "platform/ExitWatch.h"

#include <QElapsedTimer>
#include <QTest>

#include <atomic>
#include <chrono>

using namespace std::chrono_literals;
using namespace ws;

// The bound on Win顺's way out (main): a teardown that does not end is cut
// short once, one that ends in time is not, and never both.
class TestExitWatch : public QObject {
    Q_OBJECT

private slots:
    void endsInTime()
    {
        std::atomic<int> cut {0};
        ExitWatch watch;
        watch.arm(10s, [&] { ++cut; });
        QElapsedTimer timer;
        timer.start();
        QVERIFY(watch.done());
        QVERIFY2(timer.elapsed() < 1000, "done() waited for the bound");
        QCOMPARE(cut.load(), 0);
    }

    void cutShortAfterTheBound()
    {
        std::atomic<int> cut {0};
        ExitWatch watch;
        QElapsedTimer timer;
        timer.start();
        watch.arm(100ms, [&] { ++cut; });
        QTRY_COMPARE(cut.load(), 1);
        QVERIFY(timer.elapsed() >= 90);
        QVERIFY(!watch.done()); // what follows in main was the watch's to do
        QCOMPARE(cut.load(), 1);
    }

    // done() just as the bound passes: one of the two goes on, never both.
    void neverBoth()
    {
        for (int i = 0; i < 200; ++i) {
            std::atomic<int> cut {0};
            ExitWatch watch;
            watch.arm(1ms, [&] { ++cut; });
            std::this_thread::sleep_for(std::chrono::microseconds(500 + (i % 10) * 100));
            const bool inTime = watch.done();
            QCOMPARE(cut.load(), inTime ? 0 : 1);
        }
    }

    void neverArmed()
    {
        ExitWatch watch;
        QVERIFY(watch.done());
    }
};

QTEST_GUILESS_MAIN(TestExitWatch)
#include "tst_exitwatch.moc"
