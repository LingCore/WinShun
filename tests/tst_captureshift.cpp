// Elements added to the capture's selection with Shift held (GitHub #776):
// with a drawing tool in hand too, and with the toolbar and the size box out
// of their way (CaptureSession::toolsAside).
#include "CaptureSession.h"

#include <QSignalSpy>
#include <QTest>

#include <vector>

using namespace ws::capture;

namespace {

// A window with three lines of a list in it, under each other.
struct Rig {
    CaptureScreen screen {0};
    CaptureSession session;

    Rig()
    {
        screen.setGeometry(QRect(0, 0, 1000, 800), 1.0, QSize(1000, 800));
        QImage image(1000, 800, QImage::Format_RGB32);
        image.fill(qRgb(0x12, 0x34, 0x56));
        screen.setImage(image);
    }
    void begin()
    {
        session.begin({&screen}, {{QRect(0, 0, 1000, 700)},
            [](std::size_t) { return std::vector<QRect> {{100, 100, 400, 40}, {100, 144, 400, 40}, {100, 188, 400, 40}}; }});
    }
    void click(QPoint at)
    {
        session.pointerMove(0, at);
        session.pointerPress(0, at, Qt::LeftButton);
        session.pointerRelease(0, at, Qt::LeftButton);
    }
};
// A kind's place among the tools (AnnotationModel::setTool).
int toolOf(annot::Kind kind)
{
    for (qsizetype i = 0; i < annot::tools().size(); ++i) {
        if (annot::tools()[i].kind == kind)
            return int(i);
    }
    return -1;
}

} // namespace

class CaptureShiftTest : public QObject {
    Q_OBJECT

private slots:
    // GitHub #776: with a tool taken up the element under Shift is outlined
    // as without one, and the click adds it; it said 只能在选区里画.
    void shiftClickAddsAnElementWithAToolToo()
    {
        using annot::Kind;
        for (const bool eraser : {false, true}) {
            Rig rig;
            rig.begin();
            rig.click({150, 120});
            AnnotationModel* annot = rig.session.annotation();
            if (eraser)
                annot->setErasing(true);
            else
                annot->setTool(toolOf(Kind::Rect));
            QSignalSpy notice(annot, &AnnotationModel::notice);
            const auto shiftPress = [&](QPoint pt) {
                rig.session.pointerMove(0, pt, Qt::ShiftModifier);
                rig.session.pointerPress(0, pt, Qt::LeftButton, Qt::ShiftModifier);
            };
            shiftPress({150, 160});
            rig.session.pointerRelease(0, {150, 160}, Qt::LeftButton);
            QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 84));
            QCOMPARE(notice.count(), 0);
            // Dragged there instead: a drawing begun beside it, not a new selection.
            shiftPress({600, 300});
            rig.session.pointerMove(0, {700, 400}, Qt::ShiftModifier);
            QVERIFY(!rig.screen.notice().isEmpty());
            rig.session.pointerRelease(0, {700, 400}, Qt::LeftButton);
            QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 84));
            QCOMPARE(annot->erasing(), eraser); // still taken up
            QCOMPARE(annot->tool(), eraser ? -1 : toolOf(Kind::Rect));
            if (eraser)
                continue;
            // Inside, Shift is the shape's own: a square.
            shiftPress({200, 110});
            rig.session.pointerMove(0, {240, 130}, Qt::ShiftModifier);
            rig.session.pointerRelease(0, {240, 130}, Qt::LeftButton);
            QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 84));
            QCOMPARE(annot->itemCount(), 1);
            // What is drawn stays, and the next one is added to the selection round it.
            shiftPress({150, 200});
            rig.session.pointerRelease(0, {150, 200}, Qt::LeftButton);
            QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 128));
            QCOMPARE(annot->itemCount(), 1);
            // Without Shift it is said as before.
            rig.click({700, 500});
            QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 128));
            QCOMPARE(notice.count(), 1);
        }
    }

    // #776: the element to add under the toolbar. With Shift held the toolbar
    // and the size box go as the pointer comes onto them, and once an element
    // was added; they are back when Shift is let go. A Shift pressed for a key
    // moves nothing.
    void toolsStepAsideForShift()
    {
        Rig rig;
        rig.begin();
        rig.click({150, 120});
        QSignalSpy changed(&rig.session, &CaptureSession::toolsAsideChanged);
        const auto onto = [&](QPoint pt, Qt::KeyboardModifiers modifiers) { // the toolbar has the pointer
            rig.session.mouseLeft(0);
            rig.session.pointerOverTools(0, pt, modifiers);
        };
        // At rest on the toolbar, Shift for Shift+C: nothing; a hand's tremble neither.
        onto({150, 160}, Qt::NoModifier);
        rig.session.keyPressed(Qt::Key_Shift, Qt::ShiftModifier, false);
        rig.session.pointerOverTools(0, {151, 160}, Qt::ShiftModifier);
        QVERIFY(!rig.session.toolsAside() && !rig.screen.hoverAdds());
        // Moved on it: what lies under it is outlined, and a click adds it.
        rig.session.pointerOverTools(0, {170, 160}, Qt::ShiftModifier);
        QVERIFY(rig.session.toolsAside());
        QVERIFY(rig.screen.hover() == QRect(100, 144, 400, 40) && rig.screen.hoverAdds());
        rig.session.pointerPress(0, {170, 160}, Qt::LeftButton, Qt::ShiftModifier);
        rig.session.pointerRelease(0, {170, 160}, Qt::LeftButton);
        QCOMPARE(rig.session.selectionRect(), QRect(100, 100, 400, 84));
        QVERIFY(rig.session.toolsAside()); // for the next one
        rig.session.pointerMove(0, {150, 120}, Qt::ShiftModifier); // over the selection on the way
        QVERIFY(rig.session.toolsAside());
        rig.session.keyReleased(Qt::Key_Shift);
        QVERIFY(!rig.session.toolsAside() && !rig.screen.hoverAdds());
        QCOMPARE(changed.count(), 2);

        // Come onto it with Shift held already: at once. Shift let go elsewhere: the next move says so.
        rig.session.pointerMove(0, {600, 300});
        rig.session.pointerMove(0, {600, 250}, Qt::ShiftModifier);
        QVERIFY(!rig.session.toolsAside());
        onto({450, 200}, Qt::ShiftModifier);
        QVERIFY(rig.session.toolsAside());
        rig.session.pointerMove(0, {450, 201});
        QVERIFY(!rig.session.toolsAside());

        // An element added in plain sight: the toolbar would come down over the next one.
        rig.session.pointerMove(0, {150, 200}, Qt::ShiftModifier);
        rig.session.pointerPress(0, {150, 200}, Qt::LeftButton, Qt::ShiftModifier);
        QVERIFY(!rig.session.toolsAside());
        rig.session.pointerRelease(0, {150, 200}, Qt::LeftButton);
        QVERIFY(rig.session.toolsAside());
        rig.session.keyReleased(Qt::Key_Shift);
        QVERIFY(!rig.session.toolsAside());
        // Shift let go with the button still down: they stay.
        rig.session.pointerPress(0, {600, 400}, Qt::LeftButton, Qt::ShiftModifier);
        rig.session.keyReleased(Qt::Key_Shift);
        rig.session.pointerRelease(0, {600, 400}, Qt::LeftButton);
        QVERIFY(!rig.session.toolsAside());

        // Nothing to add: over the selection itself (the toolbar lies in it), and while a size is typed.
        onto({300, 120}, Qt::ShiftModifier);
        QVERIFY(!rig.session.toolsAside());
        rig.session.setSizeEditing(true);
        onto({150, 600}, Qt::ShiftModifier);
        QVERIFY(!rig.session.toolsAside());
        // Another capture begins with them in place.
        rig.session.setSizeEditing(false);
        onto({750, 750}, Qt::ShiftModifier);
        rig.begin();
        QVERIFY(!rig.session.toolsAside());
    }

    void toolbarHiddenRestoresFromHint()
    {
        Rig rig;
        rig.begin();
        rig.session.setToolbarHidden(true);
        QVERIFY(!rig.session.toolbarHidden()); // nothing selected: stays visible
        rig.click({150, 120});
        QSignalSpy hidden(&rig.session, &CaptureSession::toolbarHiddenChanged);
        QVERIFY(rig.session.key(Qt::Key_H, Qt::NoModifier));
        QVERIFY(rig.session.toolbarHidden());
        rig.session.setToolbarHidden(false);
        QVERIFY(!rig.session.toolbarHidden());
        rig.session.setToolbarHidden(false); // no-op: no duplicate signal
        QCOMPARE(hidden.count(), 2);
    }
};

QTEST_MAIN(CaptureShiftTest)
#include "tst_captureshift.moc"
