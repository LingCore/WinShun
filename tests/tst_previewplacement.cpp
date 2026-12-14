#include "PreviewPlacement.h"

#include <QTest>

using namespace ws;

namespace {

constexpr QSize kText {820, 870}; // a long text file's window on a 1080p screen

// As FilePreview's: as large as it would like to be, within the room.
auto fitting(QSize want)
{
    return [want](QSize room) {
        return want.boundedTo(room).expandedTo(QSize(std::min(360, room.width()), std::min(280, room.height())));
    };
}

QRect centred(const QRect& area, int width, int top, int height)
{
    return {area.left() + (area.width() - width) / 2, top, width, height};
}

} // namespace

Q_DECLARE_METATYPE(ws::PreviewSide)

class TestPreviewPlacement : public QObject {
    Q_OBJECT
private slots:
    void beside_data()
    {
        QTest::addColumn<QRect>("area");
        QTest::addColumn<QRect>("launcher");
        QTest::addColumn<PreviewSide>("side");
        const QRect fullHd(0, 0, 1920, 1040);
        // GitHub #186: the launcher in the middle of a 1080p screen, low
        // down; there was room on both sides, yet it was covered.
        QTest::newRow("#186 middle of 1080p") << fullHd << centred(fullHd, 755, 400, 560) << PreviewSide::Right;
        QTest::newRow("middle of 1080p, high") << fullHd << centred(fullHd, 755, 120, 560) << PreviewSide::Right;
        // 2560×1440 at 150 %, a 48 px taskbar.
        const QRect qhd(0, 0, 1707, 928);
        QTest::newRow("middle of 1440p at 150%") << qhd << centred(qhd, 755, 300, 500) << PreviewSide::Right;
        QTest::newRow("at the left edge") << fullHd << QRect(8, 200, 755, 560) << PreviewSide::Right;
        QTest::newRow("at the right edge") << fullHd << QRect(1157, 200, 755, 560) << PreviewSide::Left;
        QTest::newRow("more room on the left") << fullHd << QRect(1000, 200, 755, 560) << PreviewSide::Left;
        // A monitor left of the main one (negative coordinates).
        const QRect second(-1920, 0, 1920, 1040);
        QTest::newRow("monitor on the left") << second << centred(second, 755, 400, 560) << PreviewSide::Right;
        // Wide and short at the top: below it.
        const QRect small(0, 0, 1366, 728);
        QTest::newRow("wide, short, at the top") << small << QRect(8, 8, 1350, 200) << PreviewSide::Below;
    }

    void beside()
    {
        QFETCH(QRect, area);
        QFETCH(QRect, launcher);
        QFETCH(PreviewSide, side);
        const auto [rect, chosen] = placePreview(area, launcher, PreviewSide::None, kText, fitting(kText));
        QCOMPARE(chosen, side);
        QVERIFY2(!rect.intersects(launcher), "over the list while there is room beside it");
        QVERIFY(area.adjusted(8, 8, -8, -8).contains(rect));
        QVERIFY(rect.width() >= 360 && rect.height() >= 280);
        switch (side) {
        case PreviewSide::Right: QCOMPARE(rect.left(), launcher.right() + 1 + 8); break;
        case PreviewSide::Left: QCOMPARE(rect.right(), launcher.left() - 1 - 8); break;
        case PreviewSide::Below: QCOMPARE(rect.top(), launcher.bottom() + 1 + 8); break;
        default: break;
        }
        // Level with the launcher, unless that would take it off the screen.
        if (side != PreviewSide::Below)
            QCOMPARE(rect.top(), std::min(launcher.top(), area.bottom() - 8 + 1 - rect.height()));
    }

    void noRoomCoversTheFarSideOnly_data()
    {
        QTest::addColumn<QRect>("area");
        QTest::addColumn<QRect>("launcher");
        QTest::addColumn<bool>("toRight");
        const QRect small(0, 0, 1366, 728);
        QTest::newRow("middle of 1366x768") << small << centred(small, 755, 200, 500) << true;
        QTest::newRow("a bit right on 1366x768") << small << QRect(330, 200, 755, 500) << false;
        QTest::newRow("as wide as the screen") << QRect(0, 0, 1280, 680) << QRect(8, 8, 1264, 664) << true;
    }

    void noRoomCoversTheFarSideOnly()
    {
        QFETCH(QRect, area);
        QFETCH(QRect, launcher);
        QFETCH(bool, toRight);
        const auto [rect, side] = placePreview(area, launcher, PreviewSide::None, kText, fitting(kText));
        QCOMPARE(side, toRight ? PreviewSide::Over : PreviewSide::OverLeft);
        const QRect inner = area.adjusted(8, 8, -8, -8);
        QVERIFY(inner.contains(rect));
        QCOMPARE(rect.width(), 480); // readable, and no wider than that
        const int names = launcher.width() * 40 / 100;
        if (toRight) {
            QCOMPARE(rect.right(), inner.right());
            QVERIFY2(rect.left() >= launcher.left() + names, "over the names");
        } else {
            QCOMPARE(rect.left(), inner.left());
            QVERIFY2(rect.right() <= launcher.right() - names, "over the names");
        }
    }

    void staysOnItsSide()
    {
        const QRect area(0, 0, 1920, 1040);
        const QRect launcher(700, 200, 755, 560); // more room on the left
        QCOMPARE(placePreview(area, launcher, PreviewSide::None, kText, fitting(kText)).side, PreviewSide::Left);
        // Chosen before (a small picture first): kept while it has room.
        const auto [rect, side] = placePreview(area, launcher, PreviewSide::Right, kText, fitting(kText));
        QCOMPARE(side, PreviewSide::Right);
        QVERIFY(!rect.intersects(launcher));
        // No longer any room there: chosen again.
        const QRect atTheRight(1157, 200, 755, 560);
        QCOMPARE(placePreview(area, atTheRight, PreviewSide::Right, kText, fitting(kText)).side, PreviewSide::Left);
    }

    void smallFileStaysSmall()
    {
        const QRect area(0, 0, 1920, 1040);
        const QRect launcher = centred(area, 755, 400, 560);
        const QSize facts(560, 460);
        const auto [rect, side] = placePreview(area, launcher, PreviewSide::None, kText, fitting(facts));
        QCOMPARE(side, PreviewSide::Right);
        QCOMPARE(rect.size(), facts);
        QCOMPARE(rect.top(), launcher.top());
    }

    void portraitBottomUsesSpaceAbove()
    {
        const QRect area(-1080, -120, 1080, 1880);
        const QRect launcher(-1040, 1530, 1000, 220);
        const auto [rect, side] = placePreview(area, launcher, PreviewSide::None, kText, fitting(kText));
        QCOMPARE(side, PreviewSide::Above);
        QVERIFY(area.adjusted(8, 8, -8, -8).contains(rect));
        QVERIFY(!rect.intersects(launcher));
        QCOMPARE(rect.bottom(), launcher.top() - 9);
    }

    void smallMovesDoNotFlipSides()
    {
        const QRect area(0, 0, 1920, 1040);
        PreviewSide side = PreviewSide::Right;
        // Cross the 360px room boundary repeatedly, as while dragging near
        // an edge. A small overlap is allowed; the screen edge is not.
        for (int x : {790, 800, 812, 799, 820, 800, 790}) {
            const QRect launcher(x, 150, 755, 550);
            const auto placed = placePreview(area, launcher, side, kText, fitting(kText));
            QCOMPARE(placed.side, PreviewSide::Right);
            QCOMPARE(placed.rect.width(), previewplacement::kSmallest.width());
            QVERIFY(area.adjusted(8, 8, -8, -8).contains(placed.rect));
            QVERIFY(placed.rect.intersected(launcher).width() <= previewplacement::kSideTolerance);
            side = placed.side;
        }
        QCOMPARE(placePreview(area, QRect(1157, 150, 755, 550), side, kText, fitting(kText)).side, PreviewSide::Left);
    }

    void overlayKeepsItsEdge()
    {
        const QRect area(0, 0, 1280, 680);
        PreviewSide side = PreviewSide::Over;
        for (int x : {260, 270, 255, 275}) {
            const auto placed = placePreview(area, QRect(x, 80, 755, 560), side, kText, fitting(kText));
            QCOMPARE(placed.side, side);
            QCOMPARE(placed.rect.right(), area.right() - 8);
            QVERIFY(area.contains(placed.rect));
        }
    }

    void noLauncherInTheMiddle()
    {
        const QRect area(0, 0, 1920, 1040);
        const auto [rect, side] = placePreview(area, QRect(), PreviewSide::None, kText, fitting(QSize(560, 460)));
        QCOMPARE(side, PreviewSide::Over);
        QCOMPARE(rect.size(), QSize(560, 460));
        QVERIFY(qAbs(rect.center().x() - area.center().x()) <= 1 && qAbs(rect.center().y() - area.center().y()) <= 1);
    }

    // 空格预览 固定 (GitHub #691): a pane as tall as the folder window, right
    // of it where there is room, else over its right side, never most of it.
    void paneBesideTheFolderWindow()
    {
        const QRect area(0, 0, 2560, 1392);
        // Room on the right: beside it, as wide as it was or as the room.
        const QRect left = paneBeside(area, QRect(100, 100, 1200, 900), 960);
        QCOMPARE(left, QRect(1308, 100, 960, 900));
        QCOMPARE(paneBeside(area, QRect(100, 100, 2000, 900), 960), QRect(2108, 100, 444, 900));
        // Maximized: over its right side, at most 45 % of it.
        const QRect over = paneBeside(area, area, 1600);
        QCOMPARE(over.width(), 2560 * 45 / 100);
        QCOMPARE(over.right(), area.right() - 8);
        QCOMPARE(over.height(), area.height() - 16);
        QCOMPARE(paneBeside(area, area, 500).width(), 500);
        // A small window near the bottom: all of the pane stays on the screen,
        // and it is never less than can be read.
        const QRect low = paneBeside(area, QRect(1900, 1250, 500, 120), 960);
        QCOMPARE(low.size(), QSize(360, 280));
        QVERIFY(area.contains(low));
        // A second screen left of the first, above it.
        const QRect second(-1280, -200, 1280, 984);
        QCOMPARE(paneBeside(second, QRect(-1200, -100, 700, 600), 960), QRect(-492, -100, 484, 600));
    }

    // Enlarged: the work area's whole height, the launcher's names never under it.
    void enlargedLeavesTheNames_data()
    {
        QTest::addColumn<QRect>("area");
        QTest::addColumn<QRect>("launcher");
        QTest::addColumn<bool>("overIt");

        const QRect laptop(0, 0, 1536, 816); // 1920×1080 at 125%
        const QRect wide(0, 0, 2560, 1392);
        const QRect second(1920, -200, 1280, 984); // a second screen, right of and above the first
        QTest::newRow("laptop, centred") << laptop << centred(laptop, 800, 160, 520) << true;
        QTest::newRow("laptop, nothing typed") << laptop << centred(laptop, 800, 160, 96) << true;
        QTest::newRow("wide, centred") << wide << centred(wide, 800, 280, 520) << true;
        QTest::newRow("at the left edge") << laptop << QRect(8, 160, 800, 520) << true;
        QTest::newRow("at the right edge") << laptop << QRect(728, 160, 800, 520) << false;
        QTest::newRow("second screen") << second << centred(second, 760, 0, 520) << true;
        QTest::newRow("the search panel") << laptop << QRect(100, 60, 1300, 700) << true;
    }
    void enlargedLeavesTheNames()
    {
        QFETCH(QRect, area);
        QFETCH(QRect, launcher);
        QFETCH(bool, overIt);

        const QRect rect = enlargedPreview(area, launcher);
        const QRect inner = area.adjusted(8, 8, -8, -8);
        QVERIFY(inner.contains(rect));
        QCOMPARE(rect.top(), inner.top());
        QCOMPARE(rect.bottom(), inner.bottom());
        QCOMPARE(rect.intersects(launcher), overIt);
        const QRect names(launcher.topLeft(), QSize(launcher.width() * 40 / 100, launcher.height()));
        QVERIFY(!rect.intersects(names));
        // More room than the window a document gets by itself there, and never less tall.
        const auto usual = placePreview(area, launcher, PreviewSide::None, kText, fitting(QSize(900, inner.height() * 90 / 100)));
        QVERIFY(qint64(rect.width()) * rect.height() >= qint64(usual.rect.width()) * usual.rect.height());
        QVERIFY(rect.height() >= usual.rect.height());
        QVERIFY(rect.width() >= 480);
    }

    // GitHub #186: a size its user dragged the window to. That size for
    // every file, on the side it is on, as much of it as the room has; with
    // no room beside the launcher, still never over the names.
    void chosenSize_data()
    {
        QTest::addColumn<QRect>("area");
        QTest::addColumn<QRect>("launcher");
        QTest::addColumn<QSize>("chosen");
        QTest::addColumn<QSize>("size");
        QTest::addColumn<PreviewSide>("side");
        const QRect fullHd(0, 0, 1920, 1040);
        QTest::newRow("fits beside") << fullHd << centred(fullHd, 755, 400, 560) << QSize(500, 420) << QSize(500, 420) << PreviewSide::Right;
        // 567 px beside the launcher: as wide as that, as tall as chosen.
        QTest::newRow("wider than the room") << fullHd << centred(fullHd, 755, 400, 560) << QSize(900, 700) << QSize(567, 700) << PreviewSide::Right;
        QTest::newRow("taller than the screen") << fullHd << centred(fullHd, 755, 400, 560) << QSize(500, 2000) << QSize(500, 1024) << PreviewSide::Right;
        QTest::newRow("launcher at the right edge") << fullHd << QRect(1157, 200, 755, 560) << QSize(640, 480) << QSize(640, 480) << PreviewSide::Left;
        // Saved under what a window can be (a file edited by hand).
        QTest::newRow("smaller than any") << fullHd << centred(fullHd, 755, 400, 560) << QSize(120, 90) << QSize(360, 280) << PreviewSide::Right;
        // A portrait monitor, the launcher at its foot (the report's own): above it.
        const QRect portrait(1920, 0, 1080, 1880);
        QTest::newRow("portrait, at the foot") << portrait << QRect(2080, 1300, 755, 560) << QSize(700, 600) << QSize(700, 600) << PreviewSide::Above;
    }

    void chosenSize()
    {
        QFETCH(QRect, area);
        QFETCH(QRect, launcher);
        QFETCH(QSize, chosen);
        QFETCH(QSize, size);
        QFETCH(PreviewSide, side);
        const auto fit = [chosen](QSize room) { return chosenPreview(chosen, room); };
        const PreviewPlacement first = placePreview(area, launcher, PreviewSide::None, chosen, fit);
        QCOMPARE(first.side, side);
        QCOMPARE(first.rect.size(), size);
        QVERIFY(area.adjusted(8, 8, -8, -8).contains(first.rect));
        QVERIFY(!first.rect.intersects(launcher));
        // The next file, the launcher taller by a row: where it was.
        const QRect grown = launcher.adjusted(0, 0, 0, side == PreviewSide::Above ? 0 : 44);
        const PreviewPlacement next = placePreview(area, grown, first.side, chosen, fit);
        QCOMPARE(next.side, first.side);
        QCOMPARE(next.rect, first.rect);
    }

    void chosenSizeWithoutRoom()
    {
        // 1366×768, the launcher nearly as wide: in front of it, the names in sight.
        const QRect area(0, 0, 1366, 728);
        const QRect launcher(20, 40, 1286, 600);
        const QSize chosen(900, 500);
        const PreviewPlacement place = placePreview(area, launcher, PreviewSide::None, chosen,
            [chosen](QSize room) { return chosenPreview(chosen, room); });
        QCOMPARE(place.side, PreviewSide::Over);
        QVERIFY(area.adjusted(8, 8, -8, -8).contains(place.rect));
        QCOMPARE(place.rect.height(), 500);
        const QRect names(launcher.topLeft(), QSize(launcher.width() * 40 / 100, launcher.height()));
        QVERIFY(!place.rect.intersects(names));
    }

    void enlargedWithoutLauncher()
    {
        const QRect area(0, 0, 1920, 1040);
        QCOMPARE(enlargedPreview(area, QRect()), area.adjusted(8, 8, -8, -8));
    }

    // 空格预览: in the middle of its screen, or where it was dragged, all of
    // it on the screen either way.
    void centredOnItsScreen()
    {
        // A second monitor to the right, its taskbar at the bottom.
        const QRect area(1920, 0, 1920, 1040);
        const QRect middle = centredPreview(area, QSize(960, 600));
        QCOMPARE(middle.size(), QSize(960, 600));
        QCOMPARE(middle.center(), area.adjusted(8, 8, -8, -8).center());
        const QRect dragged = centredPreview(area, QSize(600, 400), QPoint(2500, 300));
        QCOMPARE(dragged.center(), QPoint(2500, 300));
        // Dragged to a corner, then a larger file: pushed back on.
        const QRect corner = centredPreview(area, QSize(960, 600), QPoint(3830, 1030));
        QVERIFY(area.adjusted(8, 8, -8, -8).contains(corner));
        QCOMPARE(corner.size(), QSize(960, 600));
        // Larger than the screen: as much as there is room for.
        QCOMPARE(centredPreview(area, QSize(4000, 3000)), area.adjusted(8, 8, -8, -8));
    }

    // GitHub #691: where it was put is kept as a share of the screen.
    void keptWhereItWasPut()
    {
        const QRect area(1920, 0, 1920, 1040);
        const QPoint put(3360, 260);
        const QPointF spot = spotOf(area, put);
        QCOMPARE(pointOf(area, spot), put);
        // A smaller screen at the left, later: the same place on it.
        QCOMPARE(pointOf(QRect(-1280, 0, 1280, 680), spot), QPoint(-320, 170));
    }
};

QTEST_APPLESS_MAIN(TestPreviewPlacement)
#include "tst_previewplacement.moc"
