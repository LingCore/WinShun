// Space-hold-to-move gestures in CaptureSession (selection drawing, edge/corner
// resizing, multi-monitor carry, and drawing annotations while capturing).
#include "CaptureSession.h"
#include "Geometry.h"

#include <QGuiApplication>
#include <QSignalSpy>
#include <QTest>

using namespace ws::capture;

namespace {

// One monitor of 1000 × 800 physical pixels at the virtual desktop's origin.
struct Rig {
    CaptureScreen screen {0};
    CaptureSession session;

    explicit Rig(qreal dpr = 1.0)
    {
        screen.setGeometry(QRect(0, 0, 1000, 800), dpr, QSize(qRound(1000 / dpr), qRound(800 / dpr)));
        QImage image(1000, 800, QImage::Format_RGB32);
        image.fill(qRgb(0x12, 0x34, 0x56));
        screen.setImage(image);
    }
    void begin()
    {
        session.begin({&screen}, {});
    }
    // A second monitor to the right of the first, shorter and lower (#409):
    // the desktop is 1800 × 800, with gaps above and below `other`.
    void beginTwo(CaptureScreen& other)
    {
        other.setGeometry(QRect(1000, 100, 800, 600), 1.0, QSize(800, 600));
        QImage image(800, 600, QImage::Format_RGB32);
        image.fill(qRgb(0x20, 0x80, 0x20));
        other.setImage(image);
        session.begin({&screen, &other}, {});
    }
};

} // namespace

class TestCaptureSpace : public QObject {
    Q_OBJECT

private slots:
    // Space held while a box is dragged out: it keeps its size and goes with the
    // pointer, the corner pressed with it; let go, the pointer stretches it again.
    void spaceMovesTheDraggedBox()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {299, 199});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100));
        QVERIFY(rig.session.key(Qt::Key_Space, Qt::NoModifier));
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        rig.session.pointerMove(0, {349, 239});
        QCOMPARE(rig.session.selectionRect(), QRect(150, 140, 200, 100));
        rig.session.pointerMove(0, {329, 229});
        QCOMPARE(rig.session.selectionRect(), QRect(130, 130, 200, 100));
        rig.session.keyReleased(Qt::Key_Space);
        QCOMPARE(rig.screen.cursorShape(), int(Qt::CrossCursor));
        QCOMPARE(rig.session.selectionRect(), QRect(130, 130, 200, 100)); // the pointer is still at its corner
        rig.session.pointerMove(0, {399, 259}); // stretched from the corner it was carried to
        QCOMPARE(rig.session.selectionRect(), QRect(130, 130, 270, 130));
        rig.session.pointerRelease(0, {399, 259}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), QRect(130, 130, 270, 130));
    }

    void spaceMoveStopsAtTheScreenEdge()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {299, 199});
        rig.session.key(Qt::Key_Space, Qt::NoModifier);
        rig.session.pointerMove(0, {1500, 1200});
        QCOMPARE(rig.session.selectionRect(), QRect(800, 700, 200, 100)); // not shrunk against the edge
        rig.session.pointerMove(0, {-500, -500});
        QCOMPARE(rig.session.selectionRect(), QRect(0, 0, 200, 100));
    }

    // The mouse let go with Space still down (no release of it comes with the
    // box at rest): the next drag stretches as ever until Space is pressed again.
    void spaceDoesNotOutlastTheDrag()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {299, 199});
        rig.session.key(Qt::Key_Space, Qt::NoModifier);
        rig.session.pointerRelease(0, {299, 199}, Qt::LeftButton);
        rig.session.pointerMove(0, {600, 500});
        rig.session.pointerPress(0, {600, 500}, Qt::LeftButton);
        rig.session.pointerMove(0, {699, 599});
        rig.session.pointerMove(0, {759, 639});
        QCOMPARE(rig.session.selectionRect(), QRect(600, 500, 160, 140));
        rig.session.pointerRelease(0, {759, 639}, Qt::LeftButton);
    }

    void spaceMovesTheBoxAcrossMonitors()
    {
        Rig rig;
        CaptureScreen other {1};
        rig.beginTwo(other);
        rig.session.pointerMove(0, {800, 300});
        rig.session.pointerPress(0, {800, 300}, Qt::LeftButton);
        rig.session.pointerMove(1, {100, 400}); // desktop (1100, 500)
        QCOMPARE(rig.session.selectionScreen(), CaptureSession::kDesktop);
        QCOMPARE(rig.session.selectionRect(), QRect(800, 300, 301, 201));
        rig.session.key(Qt::Key_Space, Qt::NoModifier);
        rig.session.pointerMove(1, {150, 420});
        QCOMPARE(rig.session.selectionRect(), QRect(850, 320, 301, 201)); // still over both
        rig.session.pointerMove(1, {500, 420}); // wholly on the second monitor now
        QCOMPARE(rig.session.selectionScreen(), 1);
        QCOMPARE(rig.session.selectionRect(), QRect(200, 220, 301, 201));
        rig.session.pointerRelease(1, {500, 420}, Qt::LeftButton);
    }

    // Space held while resizing a selection's edge or corner carries the box,
    // resumes resizing once let go, and Esc restores the original selection.
    void spaceMovesAdjustedSelectionAndEscRestores()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {299, 199});
        rig.session.pointerRelease(0, {299, 199}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100));

        // Grab BottomRight corner, grow by +50,+40, carry by +60,+30 with Space, then Esc cancels all.
        rig.session.pointerMove(0, {299, 199});
        rig.session.pointerPress(0, {299, 199}, Qt::LeftButton);
        rig.session.pointerMove(0, {349, 239});
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 250, 140));
        QVERIFY(rig.session.key(Qt::Key_Space, Qt::NoModifier));
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        rig.session.pointerMove(0, {409, 269});
        QCOMPARE(rig.session.selectionRect(), QRect(160, 130, 250, 140));
        rig.session.keyReleased(Qt::Key_Space);
        QCOMPARE(rig.session.selectionRect(), QRect(160, 130, 250, 140)); // zero jump
        rig.session.pointerMove(0, {429, 279}); // continues resizing from carried position
        QCOMPARE(rig.session.selectionRect(), QRect(160, 130, 270, 150));
        QVERIFY(rig.session.key(Qt::Key_Escape, Qt::NoModifier));
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 200, 100)); // Esc restores untouched start

        // Commit a resize + Space carry.
        rig.session.pointerMove(0, {299, 199});
        rig.session.pointerPress(0, {299, 199}, Qt::LeftButton);
        rig.session.pointerMove(0, {349, 239});
        QVERIFY(rig.session.key(Qt::Key_Space, Qt::NoModifier));
        rig.session.pointerMove(0, {409, 269});
        rig.session.keyReleased(Qt::Key_Space);
        rig.session.pointerMove(0, {429, 279});
        rig.session.pointerRelease(0, {429, 279}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), QRect(160, 130, 270, 150));
    }

    // Space held while drawing annotations (rect, arrow) in the capture
    // overlay moves the annotation and switches cursor to SizeAll.
    void spaceMovesAnnotationInCaptureSession()
    {
        Rig rig;
        rig.begin();
        rig.session.pointerMove(0, {50, 50});
        rig.session.pointerPress(0, {50, 50}, Qt::LeftButton);
        rig.session.pointerMove(0, {549, 449});
        rig.session.pointerRelease(0, {549, 449}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), QRect(50, 50, 500, 400));

        // Rectangle tool (digit 1).
        QVERIFY(rig.session.key(Qt::Key_1, Qt::NoModifier));
        rig.session.pointerMove(0, {100, 100});
        rig.session.pointerPress(0, {100, 100}, Qt::LeftButton);
        rig.session.pointerMove(0, {199, 179});
        QCOMPARE(annot::itemBox(rig.session.annotation()->document().items.last()), QRect(100, 100, 100, 80));
        QVERIFY(rig.session.key(Qt::Key_Space, Qt::NoModifier));
        QCOMPARE(rig.screen.cursorShape(), int(Qt::SizeAllCursor));
        rig.session.pointerMove(0, {249, 209}); // +50, +30
        QCOMPARE(annot::itemBox(rig.session.annotation()->document().items.last()), QRect(150, 130, 100, 80));
        rig.session.keyReleased(Qt::Key_Space);
        QCOMPARE(rig.screen.cursorShape(), int(Qt::CrossCursor));
        rig.session.pointerMove(0, {279, 229}); // stretches from carried corner (150, 130)
        rig.session.pointerRelease(0, {279, 229}, Qt::LeftButton);
        QCOMPARE(annot::itemBox(rig.session.annotation()->document().items.last()), QRect(150, 130, 130, 100));

        // Arrow tool (digit 3).
        QVERIFY(rig.session.key(Qt::Key_3, Qt::NoModifier));
        rig.session.pointerMove(0, {120, 120});
        rig.session.pointerPress(0, {120, 120}, Qt::LeftButton);
        rig.session.pointerMove(0, {220, 160});
        QVERIFY(rig.session.key(Qt::Key_Space, Qt::NoModifier));
        rig.session.pointerMove(0, {260, 180}); // +40, +20
        rig.session.keyReleased(Qt::Key_Space);
        rig.session.pointerRelease(0, {260, 180}, Qt::LeftButton);
        const annot::Item& arrow = rig.session.annotation()->document().items.last();
        QCOMPARE(arrow.kind, annot::Kind::Arrow);
        QCOMPARE(arrow.points[0], QPointF(160.5, 140.5));
        QCOMPARE(arrow.points[1], QPointF(260.5, 180.5));
    }

    // Fallback when a taskbar stays above the capture overlay (#834):
    // subtractTaskbar trims the docked edge and CaptureScreen::placeToolbar
    // moves the toolbar clear of it.
    void toolbarAvoidsTaskbarAboveOverlay()
    {
        const QRect screen(0, 0, 1920, 1080);
        QCOMPARE(subtractTaskbar(screen, QRect(0, 1020, 1920, 60)), QRect(0, 0, 1920, 1020)); // bottom
        QCOMPARE(subtractTaskbar(screen, QRect(0, 0, 1920, 48)), QRect(0, 48, 1920, 1032)); // top
        QCOMPARE(subtractTaskbar(screen, QRect(0, 0, 64, 1080)), QRect(64, 0, 1856, 1080)); // left
        QCOMPARE(subtractTaskbar(screen, QRect(1856, 0, 64, 1080)), QRect(0, 0, 1856, 1080)); // right
        QCOMPARE(subtractTaskbar(screen, QRect()), screen);
        QCOMPARE(subtractTaskbar(screen, QRect(400, 400, 200, 48)), screen); // floating in the middle

        CaptureScreen cs(0);
        // Capture::buildOverlays instantiates CaptureOverlay.qml before calling
        // setGeometry(): QML binds toolbarBounds and annotationArea while m_rect
        // is still empty, so setGeometry() must notify both when the size arrives.
        QSignalSpy spy(&cs, &CaptureScreen::toolbarBoundsChanged);
        QSignalSpy areaSpy(&cs, &CaptureScreen::changed);
        QCOMPARE(cs.toolbarBounds(), QRect(0, 0, 0, 0));
        QCOMPARE(cs.annotationArea(), QRect(0, 0, 0, 0));
        cs.setGeometry(screen, 1.0, screen.size());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(areaSpy.count(), 1);
        QCOMPARE(cs.toolbarBounds(), screen);
        QCOMPARE(cs.annotationArea(), screen);
        // Moving the monitor origin without changing its size keeps bounds() the same.
        cs.setGeometry(screen.translated(1920, 0), 1.0, screen.size());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(areaSpy.count(), 1);
        QCOMPARE(cs.toolbarBounds(), screen);
        cs.setGeometry(screen, 1.0, screen.size());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(areaSpy.count(), 1);

        // Selection near the bottom: normally the toolbar fits below it, in the taskbar band.
        const QRect nearBottom(200, 700, 600, 260); // bottom = 960
        const QPointF normal = cs.placeToolbar(nearBottom, 300, 90);
        QCOMPARE(normal.y(), 968.0); // 960 + 8 gap, reaches 1058 (would sit under a 60 px taskbar at y=1020)

        spy.clear();
        cs.setToolbarBounds(subtractTaskbar(screen, QRect(0, 1020, 1920, 60)));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(cs.toolbarBounds(), QRect(0, 0, 1920, 1020));
        const QPointF cleared = cs.placeToolbar(nearBottom, 300, 90);
        // No room below (968 + 90 > 1020), so it moves above the selection (700 - 8 - 90 = 602).
        QCOMPARE(cleared.y(), 602.0);
        QVERIFY(cleared.y() + 90 <= 1020.0);

        // Full-height selection: inside at the bottom of the unobstructed area, still above the taskbar.
        const QPointF fullCleared = cs.placeToolbar(screen, 300, 90);
        QVERIFY(fullCleared.y() + 90 <= 1020.0);

        // Once the taskbar is back behind the overlay, the full monitor is restored.
        cs.setToolbarBounds({});
        QCOMPARE(spy.count(), 2);
        QCOMPARE(cs.toolbarBounds(), screen);
        QCOMPARE(cs.placeToolbar(nearBottom, 300, 90), normal);

        // Monitor resolution change also notifies toolbarBounds listeners.
        const QRect bigger(0, 0, 2560, 1440);
        cs.setGeometry(bigger, 1.0, bigger.size());
        QCOMPARE(spy.count(), 3);
        QCOMPARE(cs.toolbarBounds(), bigger);
    }

    // Taking a screenshot during an active recording is allowed; trying to start
    // a second recording from the toolbar or Ctrl+R warns and keeps the selection.
    void captureWhileRecordingBlocksSecondRecordingButAllowsSnapshotActions()
    {
        const auto drag = [](Rig& r, QPoint a, QPoint b) {
            r.session.pointerMove(0, a);
            r.session.pointerPress(0, a, Qt::LeftButton);
            r.session.pointerMove(0, b);
            r.session.pointerRelease(0, b, Qt::LeftButton);
        };

        Rig rig;
        rig.begin();
        CaptureSession& s = rig.session;
        s.setRecordingActive(true);
        drag(rig, {40, 40}, {220, 180});
        QSignalSpy finished(&s, &CaptureSession::finished);

        s.act(static_cast<int>(CaptureSession::Action::Record));
        QCOMPARE(finished.count(), 0);
        QVERIFY(s.active() && s.hasSelection());
        QVERIFY(!rig.screen.notice().isEmpty());

        QVERIFY(s.key(Qt::Key_R, Qt::ControlModifier));
        QCOMPARE(finished.count(), 0);
        QVERIFY(s.active() && s.hasSelection());

        s.act(static_cast<int>(CaptureSession::Action::Pin));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Pin);

        Rig idle;
        idle.begin();
        idle.session.setRecordingActive(false);
        drag(idle, {40, 40}, {220, 180});
        QSignalSpy idleFinished(&idle.session, &CaptureSession::finished);
        idle.session.act(static_cast<int>(CaptureSession::Action::Record));
        QCOMPARE(idleFinished.count(), 1);
        QCOMPARE(idleFinished[0][0].value<CaptureSession::Action>(), CaptureSession::Action::Record);
    }
};

QTEST_GUILESS_MAIN(TestCaptureSpace)
#include "tst_capturespace.moc"
