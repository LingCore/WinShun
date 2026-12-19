// Annotations lining up with one another (src/capture/Align, through
// AnnotationModel): drawn, moved and resized with the mouse as CaptureSession
// routes it, what is shown meanwhile, Alt, and what never gives way.
#include "AnnotationModel.h"

#include "Annotation.h"
#include "AnnotationStyles.h"

#include <QImage>
#include <QTest>

using namespace ws::capture;
using namespace ws::capture::annot;
using namespace Qt::StringLiterals;

namespace {

int toolIndex(Kind kind)
{
    const QList<ToolInfo>& list = tools();
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (list[i].kind == kind)
            return int(i);
    }
    return -1;
}

void press(AnnotationModel& m, QPoint p, Qt::KeyboardModifiers modifiers = {})
{
    if (!m.pressFirst(p, modifiers))
        m.pressSecond(p, modifiers);
}

void drag(AnnotationModel& m, QPoint from, QPoint to, Qt::KeyboardModifiers modifiers = {})
{
    press(m, from, modifiers);
    for (int i = 1; i <= 6; ++i)
        m.move(from + (to - from) * i / 6, modifiers);
    m.release(to);
}

struct Rig {
    explicit Rig(QSize size)
    {
        QImage base(size, QImage::Format_RGB32);
        base.fill(Qt::white);
        model.begin(base, 1.0, StyleMemory());
        model.setSelection(QRect(QPoint(0, 0), size));
    }
    AnnotationModel model;
};

} // namespace

class TestAlign : public QObject {
    Q_OBJECT

private slots:
    // Frames round a row of buttons, each drawn by a hand that is a few pixels
    // off: level, and as large as the first (官网 b2455c72).
    void framesDrawnInARowComeOutLevelAndAlike()
    {
        Rig rig(QSize(800, 300));
        AnnotationModel& m = rig.model;
        m.setTool(toolIndex(Kind::Rect));
        drag(m, QPoint(50, 100), QPoint(149, 139));
        drag(m, QPoint(250, 103), QPoint(352, 136));
        drag(m, QPoint(549, 143), QPoint(453, 97)); // from the other corner
        const auto box = [&](int i) { return itemBox(m.document().items[i]); };
        QCOMPARE(box(0), QRect(50, 100, 100, 40));
        QCOMPARE(box(1), QRect(250, 100, 100, 40));
        QCOMPARE(box(2), QRect(450, 100, 100, 40));
        QCOMPARE(m.guides(), QVariantList());

        // Not near anything: where it was drawn, to the pixel.
        drag(m, QPoint(600, 160), QPoint(662, 222));
        QCOMPARE(box(3), QRect(600, 160, 63, 63));
        // Near, with Alt: the same.
        drag(m, QPoint(700, 103), QPoint(760, 137), Qt::AltModifier);
        QCOMPARE(box(4), QRect(700, 103, 61, 35));
    }

    void aDraggedBoxHoldsToItsNeighbours()
    {
        Rig rig(QSize(800, 300));
        AnnotationModel& m = rig.model;
        m.setTool(toolIndex(Kind::Rect));
        drag(m, QPoint(50, 100), QPoint(149, 139));
        drag(m, QPoint(300, 200), QPoint(359, 259));
        const quint32 id = m.document().items[1].id;
        const auto box = [&] { return itemBox(*findItem(m.document(), id)); };
        const QRect start = box();
        // Its top comes within reach of the other's: level, a line through both.
        const QPoint grip(300, 215); // on its edge, between two handles
        press(m, grip);
        m.move(grip + QPoint(10, -97), {});
        QCOMPARE(box(), start.translated(10, -100));
        QCOMPARE(m.guides().size(), qsizetype(1));
        const QVariantMap line = m.guides().first().toMap();
        QCOMPARE(line.value(u"upright"_s).toBool(), false);
        QCOMPARE(line.value(u"size"_s).toBool(), false);
        QCOMPARE(QPoint(line.value(u"x"_s).toInt(), line.value(u"y"_s).toInt()), QPoint(50, 100));
        QCOMPARE(line.value(u"length"_s).toInt(), 320);
        // Alt lets go at once, the mouse still.
        QVERIFY(m.key(Qt::Key_Alt, Qt::AltModifier));
        QCOMPARE(box(), start.translated(10, -97));
        QCOMPARE(m.guides(), QVariantList());
        // Middle to middle, as a smaller one is put beside a larger one.
        m.move(grip + QPoint(10, -108), {});
        QCOMPARE(box(), start.translated(10, -110));
        m.release(grip + QPoint(10, -108));
        QCOMPARE(m.guides(), QVariantList());
        m.undo(); // one step
        QCOMPARE(box(), start);
    }

    void aResizedBoxHoldsToEdgesAndSizes()
    {
        Rig rig(QSize(800, 300));
        AnnotationModel& m = rig.model;
        m.setTool(toolIndex(Kind::Rect));
        drag(m, QPoint(50, 100), QPoint(149, 139));
        drag(m, QPoint(300, 200), QPoint(359, 259));
        const auto box = [&] { return itemBox(m.document().items[1]); };
        press(m, QPoint(359, 230)); // its right edge
        m.move(QPoint(396, 230), {});
        QCOMPARE(box(), QRect(300, 200, 100, 60)); // as wide as the other
        QCOMPARE(m.guides().size(), qsizetype(2)); // a mark under each
        QCOMPARE(m.guides()[0].toMap().value(u"size"_s).toBool(), true);
        QCOMPARE(m.guides()[0].toMap().value(u"y"_s).toInt(), 140);
        QCOMPARE(m.guides()[1].toMap().value(u"y"_s).toInt(), 260);
        m.release(QPoint(396, 230));
        press(m, QPoint(350, 200)); // its top edge, up past the other's bottom
        m.move(QPoint(350, 143), {});
        QCOMPARE(box(), QRect(300, 140, 100, 120));
        m.release(QPoint(350, 143));
    }

    // A redaction covers what it was put on: it never gives way to a line.
    void redactionsStayWhereTheyArePut()
    {
        Rig rig(QSize(800, 300));
        AnnotationModel& m = rig.model;
        m.setTool(toolIndex(Kind::Rect));
        drag(m, QPoint(50, 100), QPoint(149, 139));
        m.setTool(toolIndex(Kind::Redact));
        drag(m, QPoint(250, 103), QPoint(352, 142));
        QCOMPARE(itemBox(m.document().items[0]), QRect(250, 103, 103, 40));
        drag(m, QPoint(300, 120), QPoint(300, 118));
        QCOMPARE(itemBox(m.document().items[0]).height(), 40);
        // Nor does a frame hold to one.
        m.setTool(toolIndex(Kind::Rect));
        drag(m, QPoint(400, 60), QPoint(520, 145));
        QCOMPARE(itemBox(m.document().items[2]), QRect(400, 60, 121, 86));
    }
};

QTEST_MAIN(TestAlign)
#include "tst_align.moc"
