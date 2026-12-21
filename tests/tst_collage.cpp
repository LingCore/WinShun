#include "Collage.h"

#include <QImage>
#include <QtTest>

#include <vector>

using namespace ws::capture;
using collage::Align;
using collage::Background;
using collage::Direction;
using collage::Layout;

namespace {

QImage solid(QSize size, QColor color)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    return image;
}

} // namespace

class CollageTest : public QObject {
    Q_OBJECT

private slots:
    // Down: as wide as the widest, one under the other, the gap between and
    // the margin round; a narrower one by the edge chosen.
    void placesDownAndAcross()
    {
        const std::vector<QSize> sizes {{100, 50}, {60, 30}};
        Layout layout;
        layout.gap = 10;
        layout.margin = 5;
        auto placement = collage::place(sizes, layout);
        QCOMPARE(placement.size, QSize(110, 100));
        QCOMPARE(placement.rects, (std::vector<QRect> {{5, 5, 100, 50}, {5, 65, 60, 30}}));

        layout.align = Align::Middle;
        QCOMPARE(collage::place(sizes, layout).rects[1], QRect(25, 65, 60, 30));
        layout.align = Align::End;
        QCOMPARE(collage::place(sizes, layout).rects[1], QRect(45, 65, 60, 30));

        // Across: one after the other, as tall as the tallest, the shorter at the bottom.
        layout.direction = Direction::Across;
        placement = collage::place(sizes, layout);
        QCOMPARE(placement.size, QSize(5 + 100 + 10 + 60 + 5, 60));
        QCOMPARE(placement.rects, (std::vector<QRect> {{5, 5, 100, 50}, {115, 25, 60, 30}}));

        // One alone: itself and the margin; none: nothing.
        QCOMPARE(collage::place(std::vector<QSize> {{40, 20}}, layout).size, QSize(50, 30));
        QVERIFY(collage::place({}, layout).size.isEmpty());
    }

    // Gaps and margins stay within 0..kMaxSpace; a whole longer than a
    // picture may be is not placed.
    void keepsWithinBounds()
    {
        Layout layout;
        layout.gap = -4;
        layout.margin = 100000;
        const std::vector<QSize> two {{10, 10}, {10, 10}};
        QCOMPARE(collage::place(two, layout).size,
            QSize(10 + 2 * collage::kMaxSpace, 20 + 2 * collage::kMaxSpace));
        layout.margin = 0;
        const std::vector<QSize> tall {{10, collage::kMaxSide}, {10, 1}};
        QVERIFY(collage::place(tall, layout).size.isEmpty());
        QVERIFY(collage::compose(std::vector<QImage> {}, layout).isNull());
    }

    // The pixels: each picture where it was placed, the background in the
    // gap and round them, see-through when that is the background.
    void composesThePixels()
    {
        const std::vector<QImage> pictures {solid({20, 10}, Qt::red), solid({10, 10}, Qt::blue)};
        Layout layout;
        layout.gap = 4;
        layout.margin = 2;
        layout.background = Background::Black;
        QImage whole = collage::compose(pictures, layout);
        QCOMPARE(whole.size(), QSize(24, 28));
        QCOMPARE(whole.pixelColor(0, 0), QColor(Qt::black)); // margin
        QCOMPARE(whole.pixelColor(2, 2), QColor(Qt::red));
        QCOMPARE(whole.pixelColor(21, 11), QColor(Qt::red));
        QCOMPARE(whole.pixelColor(5, 13), QColor(Qt::black)); // the gap
        QCOMPARE(whole.pixelColor(2, 16), QColor(Qt::blue));
        QCOMPARE(whole.pixelColor(15, 20), QColor(Qt::black)); // beside the narrower one

        layout.background = Background::Clear;
        whole = collage::compose(pictures, layout);
        QVERIFY(whole.hasAlphaChannel());
        QCOMPARE(whole.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(whole.pixelColor(2, 16), QColor(Qt::blue));

        // A preview at half the size; the picture's device pixel ratio kept.
        QImage first = pictures[0];
        first.setDevicePixelRatio(1.5);
        whole = collage::compose(std::vector<QImage> {first, pictures[1]}, layout, 0.5);
        QCOMPARE(whole.size(), QSize(12, 14));
        QCOMPARE(whole.devicePixelRatio(), 1.5);
    }
};

QTEST_MAIN(CollageTest)
#include "tst_collage.moc"
