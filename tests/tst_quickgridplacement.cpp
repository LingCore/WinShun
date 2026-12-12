#include "quickgrid/QuickGridPlacement.h"

#include <QtTest/QtTest>

using namespace ws;
using namespace ws::quickgridplacement;

class QuickGridPlacementTest final : public QObject {
    Q_OBJECT

private slots:
    void prefersRightWhenSpaceAvailable()
    {
        const QRect area(0, 0, 1920, 1040);
        const QRect launcher(580, 220, 760, 380);
        const QuickGridPlacement p = placeQuickGrid(area, launcher, 3, 3, 68);

        QVERIFY(p.valid());
        QCOMPARE(p.side, QuickGridSide::Right);
        QCOMPARE(p.compact, false);
        QCOMPARE(p.rect.left(), launcher.right() + 1 + kGap);
        QCOMPARE(p.rect.top(), launcher.top());
        QCOMPARE(p.rect.width(), 236);
        QCOMPARE(p.rect.height(), 236);
        QVERIFY(!p.rect.intersects(launcher));
    }

    void fallsBackToLeftNearRightEdge()
    {
        const QRect area(0, 0, 1920, 1040);
        const QRect launcher(1120, 200, 760, 320); // only 40 px left on right
        const QuickGridPlacement p = placeQuickGrid(area, launcher, 3, 3, 68);

        QVERIFY(p.valid());
        QCOMPARE(p.side, QuickGridSide::Left);
        QCOMPARE(p.rect.right(), launcher.left() - kGap - 1);
        QCOMPARE(p.rect.width(), 236);
        QCOMPARE(p.rect.height(), 236);
        QVERIFY(!p.rect.intersects(launcher));
    }

    void hidesWhenNeitherSideFitsAndNeverCoversLauncher()
    {
        const QRect area(0, 0, 900, 600);
        const QRect launcher(70, 100, 760, 300); // 70px left, 70px right
        const QuickGridPlacement p = placeQuickGrid(area, launcher, 3, 3, 68);

        QVERIFY(!p.valid());
        QCOMPARE(p.side, QuickGridSide::None);
    }

    void supportsNegativeSecondaryMonitorCoordinates()
    {
        const QRect area(-1920, 0, 1920, 1040);
        const QRect launcher(-1300, 200, 760, 300);
        const QuickGridPlacement p = placeQuickGrid(area, launcher, 3, 5, 68);

        QVERIFY(p.valid());
        QCOMPARE(p.side, QuickGridSide::Right);
        QCOMPARE(p.rect.width(), 236);  // 3 cols of 68
        QCOMPARE(p.rect.height(), 384); // 5 rows of 68
        QVERIFY(area.contains(p.rect));
        QVERIFY(!p.rect.intersects(launcher));
    }

    void supportsRectangularColumnsByRowsWithSquareTiles()
    {
        const QRect area(0, 0, 1920, 1040);
        const QRect launcher(580, 180, 760, 360);

        const QuickGridPlacement dock = placeQuickGrid(area, launcher, 1, 6, 68);
        QVERIFY(dock.valid());
        QCOMPARE(dock.rect.width(), panelSideForTile(1, 68));  // 88
        QCOMPARE(dock.rect.height(), panelSideForTile(6, 68)); // 458

        const QuickGridPlacement wide = placeQuickGrid(area, launcher, 5, 2, 68);
        QVERIFY(wide.valid());
        QCOMPARE(wide.rect.width(), panelSideForTile(5, 68));  // 384
        QCOMPARE(wide.rect.height(), panelSideForTile(2, 68)); // 162
    }

    void respectsHysteresisFromLeftToRight()
    {
        const QRect area(0, 0, 1920, 1040);
        // Right room = 1920 - 8 - (1670 + 6) = 236 (fits targetWidth, but < targetWidth + hysteresis)
        const QRect launcher(910, 200, 760, 300);
        const QuickGridPlacement stayedLeft = placeQuickGrid(area, launcher, 3, 4, 68, kMinTile, QuickGridSide::Left);
        QCOMPARE(stayedLeft.side, QuickGridSide::Left);

        const QuickGridPlacement shiftedRight = placeQuickGrid(area, QRect(880, 200, 760, 300), 3, 4, 68, kMinTile, QuickGridSide::Left);
        QCOMPARE(shiftedRight.side, QuickGridSide::Right);
    }

    void shrinksProportionallyToLargerSideAndRejectsBelowMinTile()
    {
        // Work area shorter than 3-row minHeight (164) + 2*8 = 180
        const QuickGridPlacement tooShort = placeQuickGrid(QRect(0, 0, 1920, 170), QRect(500, 10, 760, 150), 3, 3, 68);
        QVERIFY(!tooShort.valid());

        // 4x3 preferredW = 310, minW = 214. Left room = 260 (tile=55 -> 258x197), Right room = 226 (tile=47 -> 226x173).
        const QRect area(0, 0, 1273, 800);
        const QRect launcher(274, 150, 760, 300);
        const QuickGridPlacement compact = placeQuickGrid(area, launcher, 4, 3, 68);
        QVERIFY(compact.valid());
        QCOMPARE(compact.compact, true);
        QCOMPARE(compact.side, QuickGridSide::Left);
        QCOMPARE(compact.rect.width(), panelSideForTile(4, 55));
        QCOMPARE(compact.rect.height(), panelSideForTile(3, 55));
        QVERIFY(area.contains(compact.rect));
        QVERIFY(!compact.rect.intersects(launcher));

        // Symmetric scaled-mode hysteresis: 4x4 leftRoom=217 (tile 44 -> 214), rightRoom=219 (tile 45 -> 218).
        const QRect narrowArea(0, 0, 1224, 800);
        const QRect narrowLauncher(231, 150, 760, 300);
        const QuickGridPlacement stayedScaledLeft = placeQuickGrid(narrowArea, narrowLauncher, 4, 4, 68, kMinTile, QuickGridSide::Left);
        QVERIFY(stayedScaledLeft.valid());
        QCOMPARE(stayedScaledLeft.side, QuickGridSide::Left);
        QCOMPARE(stayedScaledLeft.rect.width(), panelSideForTile(4, 44));
    }
};

QTEST_MAIN(QuickGridPlacementTest)
#include "tst_quickgridplacement.moc"
