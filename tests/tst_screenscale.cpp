#include "platform/ScreenScale.h"

#include <QGuiApplication>
#include <QScreen>
#include <QSignalSpy>
#include <QTest>

#include <windows.h>

using namespace ws;

class ScreenScaleTest : public QObject {
    Q_OBJECT

private slots:
    // A monitor at 125% that Qt wrote down at 96 DPI as the PC went to sleep
    // (website feedback 534ead82) differs; one Windows cannot be asked about
    // is not said to.
    void differsWhereQtIsNotTheMonitor()
    {
        QVERIFY(screenscale::differs(96, 120));
        QVERIFY(screenscale::differs(120, 96));
        QVERIFY(!screenscale::differs(120, 120));
        QVERIFY(!screenscale::differs(96, 96));
        QVERIFY(!screenscale::differs(96, 0));
        QVERIFY(!screenscale::differs(0, 120));
    }

    // As this PC runs now, Qt has every screen at its monitor's scale:
    // nothing is stale, and nothing is told.
    void nothingStaleAsItRuns()
    {
        if (qEnvironmentVariableIsSet("QT_SCALE_FACTOR") || qEnvironmentVariableIsSet("QT_FONT_DPI"))
            QSKIP("the scale is set by hand in this run");
        QVERIFY(!QGuiApplication::screens().isEmpty());
        QCOMPARE(screenscale::staleScreens(), 0);
        QCOMPARE(screenscale::reconcile(), 0);
    }

    // Qt still has its observer of display changes, by the name looked for,
    // and takes the message: told to read the monitors again, it finds them
    // as they are (no screen changes, none goes).
    void qtCanBeToldToReadTheMonitorsAgain()
    {
        if (QGuiApplication::platformName() != u"windows")
            QSKIP("not on the Windows platform plugin");
        const QList<QScreen*> before = QGuiApplication::screens();
        QSignalSpy removed(qGuiApp, &QGuiApplication::screenRemoved);
        QVERIFY(screenscale::reread());
        QTest::qWait(200);
        QCOMPARE(QGuiApplication::screens(), before);
        QCOMPARE(removed.size(), 0);
    }

    // A scale set by hand (previews, tests) is no monitor's: never stale.
    void scaleSetByHandIsLeftAlone()
    {
        const bool had = qEnvironmentVariableIsSet("QT_FONT_DPI");
        const QByteArray was = qgetenv("QT_FONT_DPI");
        qputenv("QT_FONT_DPI", "72");
        const int stale = screenscale::staleScreens();
        if (had)
            qputenv("QT_FONT_DPI", was);
        else
            qunsetenv("QT_FONT_DPI");
        QCOMPARE(stale, 0);
    }
};

QTEST_MAIN(ScreenScaleTest)
#include "tst_screenscale.moc"
