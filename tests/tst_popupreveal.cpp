#include "PopupReveal.h"

#include "DiagnosticLog.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <dwmapi.h>

#include <atomic>
#include <thread>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace {

DWORD cloakOf(QWindow& window)
{
    DWORD value = 0;
    ::DwmGetWindowAttribute(reinterpret_cast<HWND>(window.winId()), DWMWA_CLOAKED, &value, sizeof value);
    return value;
}

// Kept off the screen by its own cloak (PopupReveal's).
bool ownCloak(QWindow& window)
{
    return cloakOf(window) & DWM_CLOAKED_APP;
}

// A popup as the menus are: a tool window that never takes the focus. Far
// off the screen, so that nothing of the test is seen; Qt draws nothing
// there, and the render thread's frames are stood in for (frame()).
struct Popup {
    QQuickWindow window;
    ws::PopupReveal reveal;
    std::atomic<int> frames {0};
    std::atomic<int> framesSeen {0}; // drawn while not cloaked by the reveal

    Popup()
    {
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        window.setGeometry(12000, 12000, 240, 120);
        window.setProperty("_q_showWithoutActivating", true);
        window.create();
        QObject::connect(&window, &QQuickWindow::frameSwapped, &window, [this, hwnd = reinterpret_cast<HWND>(window.winId())] {
            ++frames;
            DWORD value = 0;
            ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &value, sizeof value);
            if (!(value & DWM_CLOAKED_APP))
                ++framesSeen;
        }, Qt::DirectConnection);
        reveal.setWindow(&window);
    }
    ~Popup() { window.hide(); }

    // A frame from the render thread, and the GUI thread's turn after it.
    void frame()
    {
        std::thread render([this] {
            emit window.afterSynchronizing();
            emit window.frameSwapped();
        });
        render.join();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    }
};

} // namespace

class PopupRevealTest : public QObject {
    Q_OBJECT

private slots:
    void seenOnlyOnceDrawn()
    {
        Popup popup;
        popup.reveal.show();
        QVERIFY(popup.window.isVisible());
        QVERIFY(ownCloak(popup.window)); // a first frame sets up the graphics: never seen white
        QTest::qWait(50);
        QVERIFY(ownCloak(popup.window)); // waits for that frame
        popup.frame();
        QVERIFY(!ownCloak(popup.window));
        QCOMPARE(popup.framesSeen.load(), 0); // its frame was drawn unseen
    }

    void shownAgainSeenWithItsNewFrame()
    {
        Popup popup;
        popup.reveal.show();
        popup.frame();
        popup.window.hide();
        popup.reveal.show();
        QVERIFY(ownCloak(popup.window)); // not as it looked when last hidden
        popup.frame();
        QVERIFY(!ownCloak(popup.window));
        QCOMPARE(popup.framesSeen.load(), 0);
    }

    void aFrameFromBeforeDoesNotReveal()
    {
        Popup popup;
        popup.reveal.show();
        std::thread sync([&popup] { emit popup.window.afterSynchronizing(); }); // last showing's frame, synchronized
        sync.join();
        popup.window.hide();
        popup.reveal.show();
        std::thread swap([&popup] { emit popup.window.frameSwapped(); }); // ...reaching the screen only now
        swap.join();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(ownCloak(popup.window));
        popup.frame();
        QVERIFY(!ownCloak(popup.window));
    }

    void alreadyUpStaysSeen()
    {
        Popup popup;
        popup.reveal.show();
        popup.frame();
        popup.reveal.show(); // a new place or new entries while it is up
        QVERIFY(!ownCloak(popup.window));
        QVERIFY(popup.window.isVisible());
    }

    void prewarmDrawsUnseenThenHides()
    {
        Popup popup;
        QSignalSpy prewarming(&popup.reveal, &ws::PopupReveal::prewarmingChanged);
        popup.reveal.prewarm();
        QVERIFY(popup.reveal.prewarming());
        QVERIFY(popup.window.isVisible());
        QVERIFY(ownCloak(popup.window));
        popup.frame();
        QVERIFY(!popup.window.isVisible());
        QVERIFY(!popup.reveal.prewarming());
        QCOMPARE(prewarming.count(), 2);
        QVERIFY(!ownCloak(popup.window));
        QCOMPARE(popup.frames.load(), 1);
        QCOMPARE(popup.framesSeen.load(), 0);
    }

    void prewarmLeavesAShownWindowAlone()
    {
        Popup popup;
        popup.reveal.show();
        popup.frame();
        popup.reveal.prewarm();
        QVERIFY(!popup.reveal.prewarming());
        QVERIFY(!ownCloak(popup.window));
        popup.frame();
        QVERIFY(popup.window.isVisible());
    }

    void shownWhileDrawnAheadStaysUp()
    {
        Popup popup;
        popup.reveal.prewarm();
        std::thread sync([&popup] { emit popup.window.afterSynchronizing(); }); // the frame drawn ahead
        sync.join();
        popup.reveal.show(); // a right-click before it reached the screen
        QVERIFY(!popup.reveal.prewarming());
        std::thread swap([&popup] { emit popup.window.frameSwapped(); });
        swap.join();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(popup.window.isVisible()); // not hidden as the frame drawn ahead comes
        QVERIFY(ownCloak(popup.window)); // nor seen with it: what it shows now is in the next one
        popup.frame();
        QVERIFY(popup.window.isVisible());
        QVERIFY(!ownCloak(popup.window));
        QCOMPARE(popup.framesSeen.load(), 0);
    }

    void hiddenBeforeItsFrameIsNotLeftCloaked()
    {
        Popup popup;
        popup.reveal.show();
        popup.window.hide(); // dismissed at once
        QVERIFY(!ownCloak(popup.window));
        popup.reveal.prewarm();
        popup.window.hide();
        QVERIFY(!popup.reveal.prewarming());
        QVERIFY(!ownCloak(popup.window));
        popup.frame(); // a frame on its way when it went
        QVERIFY(!popup.window.isVisible());
        QVERIFY(!ownCloak(popup.window));
    }

    void seenAfterTheWaitWithoutAFrame()
    {
        QTemporaryDir data;
        ws::diagnostics::initialize(data.path());
        Popup popup;
        popup.window.setObjectName(u"probeMenu"_s);
        popup.reveal.setWait(80ms);
        popup.reveal.show();
        QVERIFY(ownCloak(popup.window));
        QTRY_VERIFY_WITH_TIMEOUT(!ownCloak(popup.window), 2000);
        QVERIFY(popup.window.isVisible());
        ws::diagnostics::initialize({});
        // A wait as long as that is told in the diagnostics.
        QFile journal(QDir(data.path()).filePath(u"diagnostics/events.jsonl"_s));
        QVERIFY(journal.open(QIODevice::ReadOnly));
        const QJsonObject entry = QJsonDocument::fromJson(journal.readLine()).object();
        QCOMPARE(entry.value(u"event"_s).toString(), u"popup-slow"_s);
        const QJsonObject details = entry.value(u"details"_s).toObject();
        QCOMPARE(details.value(u"window"_s).toString(), u"probeMenu"_s);
        QVERIFY(details.value(u"timed_out"_s).toBool());
        QVERIFY(!details.value(u"prewarm"_s).toBool());
    }

    void aQuickFrameIsNotTold()
    {
        QTemporaryDir data;
        ws::diagnostics::initialize(data.path());
        Popup popup;
        popup.reveal.show();
        popup.frame();
        QVERIFY(!ownCloak(popup.window));
        ws::diagnostics::initialize({});
        QVERIFY(!QFileInfo::exists(QDir(data.path()).filePath(u"diagnostics/events.jsonl"_s)));
    }

    void prewarmEndsWithoutAFrame()
    {
        Popup popup;
        popup.reveal.setWait(80ms);
        popup.reveal.prewarm();
        QTRY_VERIFY_WITH_TIMEOUT(!popup.window.isVisible(), 2000);
        QVERIFY(!popup.reveal.prewarming());
        QVERIFY(!ownCloak(popup.window));
    }
};

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    PopupRevealTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_popupreveal.moc"
