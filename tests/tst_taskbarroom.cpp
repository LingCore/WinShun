// The stretch of the taskbar Win顺's search box goes in (taskbar::stretchFor,
// TaskbarRoom.h): by how Windows lays the icons out, and by the side the user
// chose (GitHub #271).

#include "platform/TaskbarRoom.h"

#include <QTest>

#include <array>

using namespace ws::taskbar;

namespace {
// A 2560 px taskbar, 72 high, as at 150%.
constexpr RECT kBar {0, 1368, 2560, 1440};
constexpr RECT kTray {2130, 1368, 2560, 1440}; // the tray and the clock
constexpr RECT kWidgets {0, 1368, 190, 1440}; // the widgets' button, at the left end with centred icons
constexpr RECT kCentredIcons {980, 1368, 1580, 1440};
constexpr RECT kLeftIcons {0, 1368, 600, 1440};

constexpr RECT kBar200 {0, 1504, 2560, 1600}; // 2560 px, 96 high, as at 200%

// A child of the taskbar frame, on kBar200.
void add(FrameContents& contents, const wchar_t* id, LONG left, LONG right)
{
    contents.add(id, RECT {left, kBar200.top, right, kBar200.bottom});
}

// Checked while compiling too: the choice is arithmetic alone.
static_assert(stretchFor(kBar, kCentredIcons, true, std::array {kTray}, Side::Auto).leftOfIcons);
static_assert(!stretchFor(kBar, kCentredIcons, true, std::array {kTray}, Side::Tray).leftOfIcons);
} // namespace

class TaskbarRoomTest : public QObject {
    Q_OBJECT

private slots:
    void stretches_data()
    {
        QTest::addColumn<bool>("icons");
        QTest::addColumn<bool>("centred");
        QTest::addColumn<bool>("widgets");
        QTest::addColumn<int>("side");
        QTest::addColumn<bool>("leftOfIcons");
        QTest::addColumn<double>("from");
        QTest::addColumn<double>("to");

        const int automatic = static_cast<int>(Side::Auto);
        const int tray = static_cast<int>(Side::Tray);
        // Windows 11's default: left of the centred icons, from the taskbar's end.
        QTest::newRow("centred, auto") << true << true << false << automatic << true << 0.0 << 980.0;
        // ... or from the widgets' button there.
        QTest::newRow("centred, auto, widgets") << true << true << true << automatic << true << 190.0 << 980.0;
        // #271: beside the tray although the icons are centred; what is at the left end does not count.
        QTest::newRow("centred, tray") << true << true << false << tray << false << 1580.0 << 2130.0;
        QTest::newRow("centred, tray, widgets") << true << true << true << tray << false << 1580.0 << 2130.0;
        // Icons at the left: right of them either way (there is no left of them).
        QTest::newRow("left, auto") << true << false << false << automatic << false << 600.0 << 2130.0;
        QTest::newRow("left, tray") << true << false << false << tray << false << 600.0 << 2130.0;
        // No icons read: the bar up to the tray, the box at its right end.
        QTest::newRow("no icons, auto") << false << true << false << automatic << false << 0.0 << 2130.0;
        QTest::newRow("no icons, tray") << false << false << false << tray << false << 0.0 << 2130.0;
    }

    void stretches()
    {
        QFETCH(bool, icons);
        QFETCH(bool, centred);
        QFETCH(bool, widgets);
        QFETCH(int, side);
        std::vector<RECT> obstacles {kTray};
        if (widgets)
            obstacles.push_back(kWidgets);
        const std::optional<RECT> read = icons ? std::optional<RECT>(centred ? kCentredIcons : kLeftIcons) : std::nullopt;
        const Stretch stretch = stretchFor(kBar, read, centred, obstacles, static_cast<Side>(side));
        QTEST(stretch.leftOfIcons, "leftOfIcons");
        QTEST(stretch.from, "from");
        QTEST(stretch.to, "to");
    }

    // Icons that fill the taskbar up to the tray leave nothing: the stretch
    // is empty, and the caller hides the box (no room) rather than cover them.
    // A user's log: icons at the left of a 1920 px taskbar, the box beside
    // the tray at 1273; every so often a settled reading put it at 1672, the
    // taskbar's right end, over the tray, until the taskbar next changed. One
    // search for the tray's icons had come back with none.
    void emptyTraySearchIsNotAReading()
    {
        constexpr RECT bar {0, 1032, 1920, 1080};
        const std::vector<RECT> tray {{1521, 1032, 1700, 1080}, {1700, 1032, 1908, 1080}};
        TrayIcons icons;
        QVERIFY(icons.searchDue(bar)); // never searched
        icons.found(bar, tray);
        QVERIFY(icons.counts(0));
        QVERIFY(icons.searchDue(bar)); // the first find: a second has to agree
        icons.found(bar, tray);
        QVERIFY(icons.counts(0));
        QVERIFY(!icons.searchDue(bar)); // gone by as found from here on

        icons.found(bar, {}); // the search that found nothing
        QVERIFY(!icons.counts(0)); // the tray was there: not a reading
        QVERIFY(icons.searchDue(bar)); // looked for again at the next
        icons.found(bar, tray);
        QVERIFY(icons.counts(0));
        QCOMPARE(icons.outside().size(), tray.size());
    }

    // Icons that are the frame's own children are the tray as well.
    void trayInTheFrameCounts()
    {
        constexpr RECT bar {0, 1032, 1920, 1080};
        TrayIcons icons;
        icons.found(bar, {});
        QVERIFY(icons.counts(3));
        icons.found(bar, {});
        QVERIFY(icons.counts(3));
        QVERIFY(!icons.searchDue(bar));
        QVERIFY(!icons.counts(0)); // the frame caught without them
        QVERIFY(icons.searchDue(bar));
    }

    // A taskbar whose tray was never read (its icons under another name):
    // readings count as before, the box is not taken off it.
    void trayNeverReadStillCounts()
    {
        constexpr RECT bar {0, 1032, 1920, 1080};
        TrayIcons icons;
        icons.found(bar, {});
        QVERIFY(icons.counts(0));
        icons.found(bar, {});
        QVERIFY(icons.counts(0));
        QVERIFY(!icons.searchDue(bar));
    }

    // The same log, the screen gone from 2560 to 1920 px wide: the box went
    // by the icons found on the wide taskbar, past the narrow one's end, and
    // sat at 1672 over the tray for a second.
    void trayOfAnotherBarIsSearchedAgain()
    {
        constexpr RECT wide {0, 1032, 2560, 1080};
        constexpr RECT narrow {0, 1032, 1920, 1080};
        const std::vector<RECT> tray {{2161, 1032, 2548, 1080}};
        TrayIcons icons;
        icons.found(wide, tray);
        icons.found(wide, tray);
        QVERIFY(!icons.searchDue(wide));
        QVERIFY(icons.searchDue(narrow));
    }

    // Some of the icons missing from one search: no reading settles by it
    // until a second search says the same.
    void changedTrayIsConfirmed()
    {
        constexpr RECT bar {0, 1032, 1920, 1080};
        const std::vector<RECT> tray {{1521, 1032, 1700, 1080}, {1700, 1032, 1908, 1080}};
        const std::vector<RECT> part {{1700, 1032, 1908, 1080}};
        TrayIcons icons;
        icons.found(bar, tray);
        icons.found(bar, tray);
        icons.found(bar, part);
        QVERIFY(icons.searchDue(bar));
        icons.found(bar, tray);
        QVERIFY(icons.searchDue(bar));
        icons.found(bar, tray);
        QVERIFY(!icons.searchDue(bar));
        icons.failed();
        QVERIFY(icons.searchDue(bar));
    }

    // Windows 11 26H2 (26300): on some PCs the tray's icons, other programs'
    // (NotifyItemIcon) among them, are the taskbar frame's own children. A
    // user's log right after the update: "no room: -32 px right of the icons",
    // on a taskbar with room to spare. 2560 px at 200 %, icons at the left.
    void trayInsideTheFrame_data()
    {
        QTest::addColumn<bool>("trayWindow"); // TrayNotifyWnd there to go by
        QTest::newRow("by the icons' names and the tray's window") << true;
        QTest::newRow("by the icons' names alone") << false;
    }

    void trayInsideTheFrame()
    {
        QFETCH(bool, trayWindow);
        const std::optional<RECT> window = trayWindow ? std::optional<RECT>({1614, 1504, 2560, 1600}) : std::nullopt;
        FrameContents contents(kBar200, window);
        add(contents, L"StartButton", 0, 88);
        add(contents, L"Appid: Microsoft.Windows.Explorer", 88, 176);
        add(contents, L"Appid: Microsoft.VisualStudioCode", 176, 1320);
        add(contents, L"SystemTrayIcon", 1614, 1662); // the ^
        add(contents, L"NotifyItemIcon", 1662, 1710);
        add(contents, L"NotifyItemIcon", 1710, 1758);
        add(contents, L"SystemTrayIcon", 1758, 2560); // network, volume, the clock
        QCOMPARE(contents.trayIcons(), std::size_t(4));
        const Stretch stretch = stretchFor(kBar200, contents.icons(), false, contents.obstacles(), Side::Auto);
        QCOMPARE(stretch.from, 1320.0);
        QCOMPARE(stretch.to, 1614.0);
    }

    // Under a name not known yet, what is in the tray's window is the tray's
    // all the same; a program's button never is, whatever the window says.
    void trayByItsWindow()
    {
        FrameContents contents(kBar200, RECT {1614, 1504, 2560, 1600});
        add(contents, L"StartButton", 0, 88);
        add(contents, L"Appid: Microsoft.Windows.Explorer", 88, 1320);
        add(contents, L"SomethingNewInTheTray", 1614, 1710);
        add(contents, L"", 1710, 2560);
        add(contents, L"Appid: Microsoft.VisualStudioCode", 1600, 1688); // over the tray's left end
        QCOMPARE(contents.icons()->right, 1688L);

        FrameContents apart(kBar200, RECT {1614, 1504, 2560, 1600});
        add(apart, L"StartButton", 0, 88);
        add(apart, L"SomethingNewInTheTray", 1614, 1710);
        QCOMPARE(apart.icons()->right, 88L);
    }

    // Nothing of the tray read at all: its window alone keeps the box off it.
    void trayWindowAlone()
    {
        FrameContents contents(kBar200, RECT {1614, 1504, 2560, 1600});
        add(contents, L"StartButton", 0, 88);
        QCOMPARE(stretchFor(kBar200, contents.icons(), false, contents.obstacles(), Side::Auto).to, 1614.0);
    }

    // A tray window that cannot be the tray is not gone by: across the
    // taskbar, empty, or not on it.
    void trayWindowSense()
    {
        for (const RECT& window : {RECT {0, 1504, 2560, 1600}, RECT {2000, 1504, 2000, 1600},
                 RECT {2000, 0, 2560, 96}, RECT {2560, 1504, 3000, 1600}}) {
            const FrameContents contents(kBar200, window);
            QVERIFY(contents.obstacles().empty());
        }
    }

    // For the log: the runs of one kind, and no program's name.
    void contentsForTheLog()
    {
        FrameContents contents(kBar200, RECT {1614, 1504, 2560, 1600});
        add(contents, L"StartButton", 0, 88);
        add(contents, L"Appid: Microsoft.Windows.Explorer", 88, 176);
        add(contents, L"Appid: com.example.private", 176, 264);
        add(contents, L"NotifyItemIcon", 1614, 1662);
        QCOMPARE(contents.text(), std::wstring(L"StartButton 0-88, app x2 88-264, NotifyItemIcon 1614-1662; tray window 1614-2560"));
        QCOMPARE(FrameContents(kBar200, std::nullopt).text(), std::wstring(L"; tray window none"));
    }

    void noRoom()
    {
        const RECT full {980, 1368, 2130, 1440};
        const Stretch stretch = stretchFor(kBar, full, true, std::array {kTray}, Side::Tray);
        QVERIFY(!stretch.leftOfIcons);
        QCOMPARE(stretch.to - stretch.from, 0.0);
    }

    void fitShapeTiers()
    {
        // At 100% DPI: full box 240, compact box 168, label 78, icon button 44 with 8 px gap reclaimed per end.
        constexpr ShapeLimits limits {240, 168, 78, 44, 8};

        // Wide stretch: full box; moderate stretch: compact typing box; tight stretch: label; very tight: icon.
        const auto full = fitShape(260, Form::Box, Form::Box, limits);
        QVERIFY(full && full->form == Form::Box && full->width == 240);

        const auto compact = fitShape(200, Form::Box, Form::Box, limits);
        QVERIFY(compact && compact->form == Form::Box && compact->width == 168);

        const auto label = fitShape(140, Form::Box, Form::Box, limits);
        QVERIFY(label && label->form == Form::Label && label->width == 78);

        // 32 px between gaps + 2 * 8 px reclaimed = 48 >= 44 -> icon fits.
        const auto icon = fitShape(32, Form::Box, Form::Box, limits);
        QVERIFY(icon && icon->form == Form::Icon && icon->width == 44);

        const auto none = fitShape(20, Form::Box, Form::Box, limits);
        QVERIFY(!none.has_value());

        // User's style caps the widest form even with abundant space.
        const auto styledLabel = fitShape(300, Form::Label, Form::Box, limits);
        QVERIFY(styledLabel && styledLabel->form == Form::Label && styledLabel->width == 78);
        const auto styledIcon = fitShape(300, Form::Icon, Form::Box, limits);
        QVERIFY(styledIcon && styledIcon->form == Form::Icon && styledIcon->width == 44);

        // Provisional crowded cap: never widen from compact 168 to full 240 before a settled reading.
        const auto cappedCompact = fitShape(300, Form::Box, Form::Box, limits, 168);
        QVERIFY(cappedCompact && cappedCompact->form == Form::Box && cappedCompact->width == 168);
        const auto cappedLabel = fitShape(300, Form::Box, Form::Label, limits);
        QVERIFY(cappedLabel && cappedLabel->form == Form::Label && cappedLabel->width == 78);
    }

    // Windows 10 native layout: Start, Windows search box, Task View on the left;
    // News & Interests, optional DeskBand / overflow pager, and tray on the right.
    void classicWindows10Layouts()
    {
        constexpr RECT bar {0, 1040, 1920, 1080}; // 1080p 100% DPI, 40 px bar
        constexpr RECT start {0, 1040, 48, 1080};
        constexpr RECT winSearch {48, 1040, 392, 1080};
        constexpr RECT taskView {392, 1040, 440, 1080};
        constexpr RECT icons {440, 1040, 740, 1080};
        constexpr RECT news {1560, 1040, 1710, 1080}; // DynamicContent1
        constexpr RECT tray {1710, 1040, 1920, 1080};
        constexpr RECT deskBand {1420, 1040, 1560, 1080}; // e.g. TrafficMonitor in ReBarWindow32

        const Stretch normal = stretchFor(bar, icons, false, std::array {start, winSearch, taskView, news, tray}, Side::Auto);
        QVERIFY(!normal.leftOfIcons);
        QCOMPARE(normal.from, 740.0);
        QCOMPARE(normal.to, 1560.0);

        const Stretch withBand = stretchFor(
            bar, icons, false, std::array {start, winSearch, taskView, deskBand, news, tray}, Side::Auto);
        QVERIFY(!withBand.leftOfIcons);
        QCOMPARE(withBand.from, 740.0);
        QCOMPARE(withBand.to, 1420.0);

        // Overflow pager right of a full task list leaves zero room.
        constexpr RECT fullIcons {440, 1040, 1540, 1080};
        constexpr RECT pager {1540, 1040, 1560, 1080};
        const Stretch overflowed = stretchFor(
            bar, fullIcons, false, std::array {start, winSearch, taskView, pager, news, tray}, Side::Auto);
        QVERIFY(!overflowed.leftOfIcons);
        QCOMPARE(overflowed.to - overflowed.from, 0.0);

        // Empty classic task list (zero-width anchor at listRect.left): box still fits beside tray.
        constexpr RECT emptyIcons {440, 1040, 440, 1080};
        const Stretch empty = stretchFor(bar, emptyIcons, false, std::array {start, winSearch, taskView, tray}, Side::Auto);
        QVERIFY(!empty.leftOfIcons);
        QCOMPARE(empty.from, 440.0);
        QCOMPARE(empty.to, 1710.0);

        // StartIsBack++ with centred icons on Windows 10: Auto goes left of icons, clear of Start.
        constexpr RECT centred {800, 1040, 1120, 1080};
        const Stretch centredAuto = stretchFor(bar, centred, true, std::array {start, tray}, Side::Auto);
        QVERIFY(centredAuto.leftOfIcons);
        QCOMPARE(centredAuto.from, 48.0);
        QCOMPARE(centredAuto.to, 800.0);

        const Stretch centredTray = stretchFor(bar, centred, true, std::array {start, tray}, Side::Tray);
        QVERIFY(!centredTray.leftOfIcons);
        QCOMPARE(centredTray.from, 1120.0);
        QCOMPARE(centredTray.to, 1710.0);
    }

    void boxAndButtonHeights()
    {
        // Windows 11 48 DIP taskbar across scales.
        QCOMPARE(boxHeight(48, 1.0), 32L);
        QCOMPARE(boxHeight(60, 1.25), 40L);
        QCOMPARE(boxHeight(72, 1.5), 48L);
        QCOMPARE(boxHeight(84, 1.75), 56L);
        QCOMPARE(buttonPlate(48, 1.0), 40L);
        QCOMPARE(buttonGlyph(48, 1.0), 24);

        // Windows 10 40 DIP default taskbar.
        QCOMPARE(boxHeight(40, 1.0), 27L);
        QCOMPARE(boxHeight(50, 1.25), 33L);
        QCOMPARE(boxHeight(60, 1.5), 40L);
        QCOMPARE(boxHeight(70, 1.75), 47L);
        QCOMPARE(buttonPlate(40, 1.0), 32L);
        QCOMPARE(buttonGlyph(40, 1.0), 19);

        // Windows 10 30 DIP small taskbar: box keeps at least 24 DIPs (not 20),
        // button plate uses 2 DIP margin -> 26 DIPs and 16 DIP glyph.
        QCOMPARE(boxHeight(30, 1.0), 24L);
        QCOMPARE(boxHeight(38, 1.25), 30L);
        QCOMPARE(boxHeight(45, 1.5), 35L);
        QCOMPARE(boxHeight(53, 1.75), 42L);
        QCOMPARE(buttonPlate(30, 1.0), 26L);
        QCOMPARE(buttonGlyph(30, 1.0), 16);
        QCOMPARE(buttonPlate(45, 1.5), 39L);
        QCOMPARE(buttonGlyph(45, 1.5), 23);

        // Multi-row Windows 10 taskbar (80 / 120 DIPs): capped at 32 DIPs.
        QCOMPARE(boxHeight(80, 1.0), 32L);
        QCOMPARE(boxHeight(120, 1.0), 32L);
        QCOMPARE(boxHeight(120, 1.5), 48L);
        QCOMPARE(buttonPlate(80, 1.0), 40L);
        QCOMPARE(buttonGlyph(80, 1.0), 24);

        // Degenerate tiny bar stays positive and within bounds.
        QVERIFY(boxHeight(10, 1.0) >= 1 && boxHeight(10, 1.0) <= 10);
        QVERIFY(buttonPlate(10, 1.0) >= 1 && buttonPlate(10, 1.0) <= 10);
    }

    void tooltipVerticalPlacement()
    {
        constexpr RECT monitor {0, 0, 1920, 1080};
        // Bottom taskbar: tooltip sits above it.
        constexpr RECT bottomBar {0, 1040, 1920, 1080};
        QCOMPARE(tooltipY(bottomBar, monitor, 28, 12), 1000L);

        // Top taskbar (Windows 10): tooltip sits below it, never negative / off-screen.
        constexpr RECT topBar {0, 0, 1920, 40};
        QCOMPARE(tooltipY(topBar, monitor, 28, 12), 52L);

        // Negative-coordinate secondary monitor above primary, top taskbar there.
        constexpr RECT upperMonitor {0, -1080, 1920, 0};
        constexpr RECT upperTopBar {0, -1080, 1920, -1040};
        QCOMPARE(tooltipY(upperTopBar, upperMonitor, 28, 12), -1028L);

        // Clamped onto monitor if gap + tipHeight would exceed it.
        constexpr RECT tinyMonitor {0, 0, 800, 60};
        QCOMPARE(tooltipY(RECT {0, 0, 800, 40}, tinyMonitor, 28, 12), 32L);
    }

    void horizontalClamping()
    {
        constexpr RECT list {440, 1040, 1560, 1080};

        // Normal button inside list stays unchanged.
        const auto normal = clampHorizontal(RECT {450, 1040, 500, 1080}, list);
        QVERIFY(normal && normal->left == 450 && normal->right == 500);

        // Vertically scrolled page-2 button still preserves its horizontal span.
        const auto page2 = clampHorizontal(RECT {450, 1080, 1500, 1120}, list);
        QVERIFY(page2 && page2->left == 450 && page2->right == 1500);

        // Button bleeding past listRect is clamped to list bounds.
        const auto bleeding = clampHorizontal(RECT {1500, 1040, 1700, 1080}, list);
        QVERIFY(bleeding && bleeding->left == 1500 && bleeding->right == 1560);

        // Completely off-list / bogus / empty coordinates are dropped.
        QVERIFY(!clampHorizontal(RECT {-32000, -32000, -31950, -31960}, list).has_value());
        QVERIFY(!clampHorizontal(RECT {1600, 1040, 1700, 1080}, list).has_value());
        QVERIFY(!clampHorizontal(RECT {500, 1040, 500, 1080}, list).has_value());
    }
};

QTEST_APPLESS_MAIN(TaskbarRoomTest)
#include "tst_taskbarroom.moc"
