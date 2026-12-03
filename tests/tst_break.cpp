// The clock of the break-reminder plugin (src/break-plugin/Schedule): when
// the notice shows, when the break starts and ends, which ones are long,
// what counts as being away, and what postpone, skip and strict allow.
// Driven with made-up times; one tick a second unless a test says so. And
// what its keyboard hook keeps from the program underneath (Keys.h).

#include "Core.h"
#include "Keys.h"
#include "Layout.h"
#include "Schedule.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace brk;

namespace {

constexpr std::int64_t kSec = 1000;
constexpr std::int64_t kMin = 60 * kSec;

Config config()
{
    Config c;
    c.intervalMs = 20 * kMin;
    c.shortMs = 20 * kSec;
    c.longEvery = 2;
    c.longMs = 5 * kMin;
    c.headsUpMs = 30 * kSec;
    c.snoozeMs = 5 * kMin;
    c.resetIdleMs = 5 * kMin;
    return c;
}

// A user at the PC who typed `idle` ms ago, ticked from `from` to `to`.
struct Run {
    Schedule s;
    std::int64_t now = 0;
    std::int64_t idle = 0;
    bool quiet = false;
    bool locked = false;
    bool keptOn = false;

    explicit Run(Config c = config()) { s.configure(c, 0); }
    void step(std::int64_t ms)
    {
        const std::int64_t end = now + ms;
        while (now < end) {
            now = std::min(end, now + kSec);
            s.tick({now, 1'700'000'000'000 + now, idle, quiet, locked, keptOn});
        }
    }
    // Ticks until the phase is `p` (or `limit` passes); the time it took.
    std::int64_t until(Phase p, std::int64_t limit = 3 * 60 * kMin)
    {
        const std::int64_t start = now;
        while (s.phase() != p && now - start < limit)
            step(kSec);
        return now - start;
    }
    State state() const { return s.state(now, 1'700'000'000'000 + now); }
};

} // namespace

class TestBreak : public QObject {
    Q_OBJECT

private slots:
    void noticeThenBreakThenWork()
    {
        Run r;
        QCOMPARE(r.until(Phase::HeadsUp), 20 * kMin - 30 * kSec);
        QCOMPARE(r.state().next, Kind::Short);
        QVERIFY(r.state().canPostpone);
        r.idle = 2 * kSec; // not typing: the break starts the tick after it is due
        QCOMPARE(r.until(Phase::OnBreak), 31 * kSec);
        QCOMPARE(r.state().breakLengthMs, 20 * kSec);
        QCOMPARE(r.until(Phase::Working), 20 * kSec);
        QCOMPARE(r.state().untilDueMs, 20 * kMin);
    }

    void everySecondBreakIsLong()
    {
        Run r;
        r.idle = 2 * kSec;
        QList<Kind> kinds;
        for (int i = 0; i < 4; ++i) {
            r.until(Phase::OnBreak);
            kinds << r.state().next;
            r.until(Phase::Working);
        }
        QCOMPARE(kinds, (QList<Kind> {Kind::Short, Kind::Long, Kind::Short, Kind::Long}));
    }

    void noLongBreaksWithZero()
    {
        Config c = config();
        c.longEvery = 0;
        Run r(c);
        r.idle = 2 * kSec;
        for (int i = 0; i < 3; ++i) {
            r.until(Phase::OnBreak);
            QCOMPARE(r.state().next, Kind::Short);
            r.until(Phase::Working);
        }
    }

    void waitsForAPauseInTyping()
    {
        Run r;
        r.until(Phase::Pending);
        r.idle = 0; // still typing
        r.step(10 * kSec);
        QCOMPARE(r.s.phase(), Phase::Pending);
        r.idle = 2 * kSec;
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::OnBreak);

        Run typing; // never stops: the break starts after 15 seconds anyway
        typing.until(Phase::Pending);
        QCOMPARE(typing.until(Phase::OnBreak), Schedule::kPendingMaxMs);
    }

    void awayCountsAsABreak()
    {
        Run r;
        r.idle = 2 * kSec;
        r.until(Phase::OnBreak);
        r.until(Phase::Working);
        QCOMPARE(r.state().next, Kind::Long); // one short break taken
        r.idle = 0;
        r.step(15 * kMin);
        r.idle = 5 * kMin; // left the PC
        r.step(kSec);
        QCOMPARE(r.state().workedMs, 0);
        r.step(10 * kMin); // still away: the count waits for them
        r.idle = 0;
        r.step(kSec);
        QCOMPARE(r.state().untilDueMs, 20 * kMin - kSec);
        QCOMPARE(r.state().next, Kind::Short); // the cycle started over
    }

    void briefAbsenceDelaysTheNotice()
    {
        Run r;
        r.step(19 * kMin);
        r.idle = 60 * kSec; // away for a minute or so, not long enough to count
        r.step(2 * kMin); // past the notice and the due time
        QCOMPARE(r.s.phase(), Phase::Working);
        r.idle = 0;
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::HeadsUp);
        QCOMPARE(r.state().untilDueMs, 30 * kSec); // the whole notice
    }

    void quietHoldsTheBreakBack()
    {
        Run r;
        r.quiet = true;
        r.step(25 * kMin);
        QCOMPARE(r.s.phase(), Phase::Working);
        QVERIFY(r.state().waiting);
        r.quiet = false;
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::HeadsUp);
        QCOMPARE(r.state().untilDueMs, 30 * kSec);
        r.quiet = true; // a full-screen program again during the notice
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::Working);
    }

    void postponeOnce()
    {
        Run r;
        r.until(Phase::HeadsUp);
        QVERIFY(r.s.postpone(r.now));
        QCOMPARE(r.state().untilDueMs, 5 * kMin);
        r.until(Phase::HeadsUp);
        QVERIFY(!r.state().canPostpone);
        QVERIFY(!r.s.postpone(r.now));
        r.idle = 2 * kSec;
        r.until(Phase::OnBreak);
        QVERIFY(!r.s.postpone(r.now));
        r.until(Phase::Working);
        r.until(Phase::HeadsUp);
        QVERIFY(r.state().canPostpone); // a new break, a new postpone
    }

    void strictBreaks()
    {
        Config c = config();
        c.strict = Strict::LongOnly;
        Run r(c);
        r.idle = 2 * kSec;
        r.until(Phase::OnBreak);
        QVERIFY(!r.state().strict); // the short one
        QVERIFY(r.s.skip(r.now));
        r.until(Phase::HeadsUp);
        QCOMPARE(r.state().next, Kind::Long);
        QVERIFY(r.state().strict);
        QVERIFY(!r.state().canPostpone);
        QVERIFY(!r.s.skip(r.now));
        r.until(Phase::OnBreak);
        QVERIFY(!r.s.skip(r.now));
        QVERIFY(!r.s.postpone(r.now));
        QVERIFY(r.s.skip(r.now, true)); // the long Esc
        QCOMPARE(r.s.phase(), Phase::Working);
        QCOMPARE(r.state().next, Kind::Short); // the skipped long one still ended the cycle
    }

    void lockingEndsTheBreak()
    {
        Run r;
        r.idle = 2 * kSec;
        r.until(Phase::OnBreak);
        r.locked = true;
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::Working);
        for (int i = 0; i < 30 * 60; ++i) { // locked through the next due time: no notice, ever
            r.step(kSec);
            QCOMPARE(r.s.phase(), Phase::Working);
        }
        QVERIFY(r.state().waiting);
        r.locked = false;
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::HeadsUp); // back: the notice, whole
        QCOMPARE(r.state().untilDueMs, 30 * kSec);
    }

    // A video or a call keeps the display on: whoever watches is there,
    // touching nothing or not; a pause in typing is still a pause.
    void displayKeptOnIsSomeoneThere()
    {
        Run r;
        r.keptOn = true;
        r.idle = 10 * kMin; // a film: no input for ten minutes
        r.step(19 * kMin + 30 * kSec);
        QCOMPARE(r.s.phase(), Phase::HeadsUp); // not away: the notice, the count went on
        QCOMPARE(r.until(Phase::OnBreak), 31 * kSec); // not typing: at once when due
        r.until(Phase::Working);

        Run typing; // typing beside a video: waits for the pause as ever
        typing.keptOn = true;
        typing.until(Phase::Pending);
        typing.step(5 * kSec);
        QCOMPARE(typing.s.phase(), Phase::Pending);
        typing.idle = 2 * kSec;
        typing.step(kSec);
        QCOMPARE(typing.s.phase(), Phase::OnBreak);
    }

    // Locked or asleep through a pause (Win顺 restarts the count then), or
    // a break asked for: the pause goes on.
    void pauseOutlivesARestart()
    {
        Run r;
        r.step(10 * kMin);
        r.s.pause(1'700'000'000'000 + r.now + 60 * kMin);
        r.s.restart(r.now);
        QCOMPARE(r.s.phase(), Phase::Paused);
        r.s.breakNow(Kind::Short, r.now);
        QCOMPARE(r.s.phase(), Phase::Paused);
        r.step(30 * kMin);
        QCOMPARE(r.s.phase(), Phase::Paused);
        r.step(31 * kMin);
        QCOMPARE(r.s.phase(), Phase::Working);
        QCOMPARE(r.state().next, Kind::Short);
    }

    // The keyboard hook (Keys.h): what reaches the program underneath.
    void keysOnTheBreakScreen()
    {
        constexpr unsigned kA = 'A', kB = 'B', kCtrl = 0xA2, kEsc = 0x1B, kVolumeUp = 0xAF;
        KeyGate g;
        g.close();
        // Pressed on the screen: kept, its repeats and its up too.
        QVERIFY(g.key(kA, true, false));
        QVERIFY(g.key(kA, true, false));
        QVERIFY(g.key(kA, false, false));
        // Volume and media keys go through.
        QVERIFY(!g.key(kVolumeUp, true, false));
        QVERIFY(!g.key(kVolumeUp, false, false));
        // Ctrl held since before the screen: its repeats are kept, its up
        // goes through (else Windows has it down after the break).
        QVERIFY(g.key(kCtrl, true, true));
        QVERIFY(g.key(kCtrl, true, true));
        QVERIFY(!g.key(kCtrl, false, true));
        QVERIFY(g.empty());
        // Esc held as the screen goes (the long Esc of a strict break): its
        // repeats and its up are still kept, other keys go through.
        QVERIFY(g.key(kEsc, true, false));
        QVERIFY(g.took(kEsc));
        g.drain();
        QVERIFY(g.key(kEsc, true, false));
        QVERIFY(!g.key(kB, true, false));
        QVERIFY(!g.key(kB, false, false));
        QVERIFY(!g.empty());
        QVERIFY(g.key(kEsc, false, false));
        QVERIFY(g.empty());
        // Up again: the next screen keeps keys again.
        g.close();
        QVERIFY(g.key(kB, true, false));
    }

    void pauseAndResume()
    {
        Run r;
        r.step(10 * kMin);
        const std::int64_t wall = 1'700'000'000'000 + r.now;
        r.s.pause(wall + 60 * kMin);
        r.step(30 * kMin);
        QCOMPARE(r.s.phase(), Phase::Paused);
        r.step(31 * kMin);
        QCOMPARE(r.s.phase(), Phase::Working); // ended by itself
        QVERIFY(r.state().untilDueMs >= 18 * kMin);

        r.s.pause(1'700'000'000'000 + r.now + 60 * kMin);
        r.s.resume(r.now);
        QCOMPARE(r.s.phase(), Phase::Working);
    }

    void manualPauseWaitsForResume()
    {
        Run r;
        r.s.pause();
        QCOMPARE(r.state().pausedUntil, Schedule::kManualPause);
        r.s.tick({10 * kMin, 9'000'000'000'000, 0, false, false, false});
        QCOMPARE(r.s.phase(), Phase::Paused);
        r.s.restart(r.now);
        r.s.breakNow(Kind::Short, r.now);
        r.s.configure(config(), r.now);
        QCOMPARE(r.s.phase(), Phase::Paused);

        Run restarted;
        restarted.s.pause(r.state().pausedUntil);
        restarted.step(24 * 60 * kMin);
        QCOMPARE(restarted.s.phase(), Phase::Paused);
        restarted.s.resume(restarted.now);
        QCOMPARE(restarted.s.phase(), Phase::Working);
        QCOMPARE(restarted.state().untilDueMs, 20 * kMin);
    }

    void breakNowAndRestart()
    {
        Run r;
        r.s.breakNow(Kind::Long, r.now);
        QCOMPARE(r.state().breakLengthMs, 5 * kMin);
        r.until(Phase::Working);
        QCOMPARE(r.state().next, Kind::Short);
        r.step(12 * kMin);
        r.s.restart(r.now);
        QCOMPARE(r.state().untilDueMs, 20 * kMin);
    }

    void newIntervalCountsFromTheSameStart()
    {
        Run r;
        r.step(10 * kMin);
        Config c = config();
        c.intervalMs = 15 * kMin;
        r.s.configure(c, r.now);
        QCOMPARE(r.state().untilDueMs, 5 * kMin);
    }

    void noNoticeWhenZero()
    {
        Config c = config();
        c.headsUpMs = 0;
        Run r(c);
        QCOMPARE(r.until(Phase::Pending), 20 * kMin);
        // Nor while the break waits for a pause in typing: set to 0, the
        // bar never shows (it did, "马上开始…", for those seconds).
        QVERIFY(!r.state().notice);
        r.idle = 0;
        r.step(5 * kSec);
        QCOMPARE(r.s.phase(), Phase::Pending);
        QVERIFY(!r.state().notice);
        r.idle = 2 * kSec;
        r.step(kSec);
        QCOMPARE(r.s.phase(), Phase::OnBreak);

        Run with; // with a notice, the bar stays through that wait
        with.until(Phase::HeadsUp);
        QVERIFY(with.state().notice);
        with.until(Phase::Pending);
        QVERIFY(with.state().notice);
    }

    // The notice's look from Win顺's appearance (Core.h lookOf): the
    // style's colours when sent for the theme in use, else its own; the
    // corners setting either way.
    void lookFromAppearance()
    {
        QCOMPARE(argbOf("#1B1B1B"), 0xFF1B1B1Bu);
        QCOMPARE(argbOf("#0d000000"), 0x0D000000u);
        QCOMPARE(argbOf("transparent"), 0u);
        QCOMPARE(argbOf("#12345"), 0u);
        QCOMPARE(argbOf("#GG0000"), 0u);

        const auto parse = [](const char* json, bool light) {
            return lookOf(Fake {QJsonDocument::fromJson(json).object()}, light);
        };
        // An older Win顺: the corners alone.
        Look old = parse(R"({"corners":"square","uiStyle":"brand"})", true);
        QVERIFY(!old.rounded);
        QCOMPARE(old.background, 0u);
        QVERIFY(parse(R"({"corners":"round"})", true).rounded);
        QVERIFY(parse(R"({})", true).rounded);

        const char* brandLight = R"({"corners":"round","nativeLook":{"dark":false,"rounded":true,
            "background":"#fffdfcfd","windowEdge":"#ffb4b4b4","text":"#ff1b1b20","tagFill":"#0b000000"}})";
        const Look look = parse(brandLight, true);
        QVERIFY(look.rounded);
        QCOMPARE(look.background, 0xFFFDFCFDu);
        QCOMPARE(look.edge, 0xFFB4B4B4u);
        QCOMPARE(look.ink, 0xFF1B1B20u);
        QCOMPARE(look.button, 0x0B000000u);
        // Sent for light while dark is in use (a moment before it changes): its own colours.
        const Look other = parse(brandLight, false);
        QCOMPARE(other.background, 0u);
        QCOMPARE(other.ink, 0u);
        // nativeLook's own rounded wins over corners.
        QVERIFY(!parse(R"({"corners":"round","nativeLook":{"rounded":false,"dark":true}})", false).rounded);
    }

    // Multi-monitor & mixed-DPI notice bar layout: always stays strictly
    // inside the single target monitor (including negative left-monitor
    // coordinates), never straddling a bezel between side-by-side screens.
    void pillStaysInsideSingleMonitorAcrossDualScreens()
    {
        const struct Case {
            Rect work;
            std::uint32_t dpi;
        } cases[] {
            {{0, 0, 1920, 1040}, 96}, // primary left, 100%
            {{1920, 0, 3840, 1040}, 96}, // secondary right, 100%
            {{-1920, 0, 0, 1040}, 96}, // secondary left (negative X), 100%
            {{-2560, 0, 0, 1380}, 144}, // secondary left 2K, 150%
            {{0, 0, 2560, 1540}, 144}, // primary 2560x1600, 150%
            {{2560, 0, 6400, 2100}, 192}, // secondary right 4K, 200%
            {{2560, 0, 4480, 1040}, 120}, // mixed 125%
            {{0, 0, 1920, 1040}, 168}, // 175%
        };
        for (const auto& c : cases) {
            const float s = dpiScaleOf(c.dpi);
            const std::vector<float> buttons {100.f * s, 56.f * s, 104.f * s};
            const PillLayout l = layoutPill(c.work, c.dpi, 180.f * s, 20.f * s, buttons, true);
            QVERIFY(!l.stacked);
            QVERIFY(l.surfaceWidth > 0 && l.surfaceHeight > 0);
            QVERIFY(l.pos.x >= c.work.left);
            QVERIFY(l.pos.x + l.surfaceWidth <= c.work.right);
            QVERIFY(l.pos.y >= c.work.top);
            QVERIFY(l.pos.y + l.surfaceHeight <= c.work.bottom);
            QCOMPARE(l.buttons.size(), buttons.size());
            for (const RectF& b : l.buttons) {
                QVERIFY(b.left >= l.body.left);
                QVERIFY(b.right <= l.body.right);
                QVERIFY(b.top >= l.body.top);
                QVERIFY(b.bottom <= l.body.bottom);
                // Absolute screen coordinates of every button stay inside the single monitor.
                QVERIFY(l.pos.x + static_cast<int>(std::floor(b.left)) >= c.work.left);
                QVERIFY(l.pos.x + static_cast<int>(std::ceil(b.right)) <= c.work.right);
            }
        }
        // Empty work area (e.g. failed GetMonitorInfoW) produces an empty layout
        // instead of placing at x = -w/2 across x = 0.
        const PillLayout empty = layoutPill({}, 96, 180.f, 20.f, {100.f, 56.f, 104.f}, true);
        QCOMPARE(empty.surfaceWidth, 0);
        QCOMPARE(empty.surfaceHeight, 0);
    }

    // Narrow / portrait / high-DPI monitors: the notice switches cleanly to a
    // stacked card and wraps buttons into centered rows so nothing spills onto
    // an adjacent monitor.
    void pillWrapsCleanlyOnNarrowOrPortraitMonitors()
    {
        // Right-side portrait 1080x1920 at 200% DPI next to a 1920px primary monitor.
        const Rect portrait {1920, 0, 3000, 1860};
        const std::uint32_t dpi = 192;
        const float s = dpiScaleOf(dpi);
        const std::vector<float> buttons {110.f * s, 60.f * s, 114.f * s};
        QVERIFY(!pillFitsSingleRow(portrait, dpi, 240.f * s, buttons));
        const PillLayout l = layoutPill(portrait, dpi, 420.f, 44.f, buttons, true, true);
        QVERIFY(l.stacked);
        QVERIFY(l.pos.x >= portrait.left);
        QVERIFY(l.pos.x + l.surfaceWidth <= portrait.right);
        QVERIFY(l.pos.y >= portrait.top);
        QVERIFY(l.pos.y + l.surfaceHeight <= portrait.bottom);
        QCOMPARE(l.buttons.size(), buttons.size());
        for (const RectF& b : l.buttons) {
            QVERIFY(b.left >= l.body.left);
            QVERIFY(b.right <= l.body.right);
            QVERIFY(b.top >= l.body.top);
            QVERIFY(b.bottom <= l.body.bottom);
        }

        // Extra-narrow monitor forces buttons themselves onto two rows without overlap.
        const Rect narrow {0, 0, 520, 900};
        const PillLayout twoRows = layoutPill(narrow, 144, 300.f, 32.f, {180.f, 140.f, 200.f}, false, true);
        QVERIFY(twoRows.stacked);
        QCOMPARE(twoRows.bodyRadius, 0.f);
        QCOMPARE(twoRows.buttonRadius, 0.f);
        QVERIFY(twoRows.pos.x >= narrow.left);
        QVERIFY(twoRows.pos.x + twoRows.surfaceWidth <= narrow.right);
        QVERIFY(twoRows.buttons[2].top > twoRows.buttons[0].bottom);
    }

    // Break screen content + glow always stay strictly inside each monitor,
    // even at 200% on 1080p or on portrait / compact screens.
    void breakScreenStaysInsideMonitorAcrossScalesAndLayouts()
    {
        // Standard 1920x1080 @ 100%: keeps exact 640x380 + 30% glow proportions.
        const Rect fullHd {0, 0, 1920, 1080};
        const BreakScreenFrame stdFrame = layoutBreakScreen(fullHd, 96);
        QCOMPARE(stdFrame.scale, 1.f);
        QCOMPARE(stdFrame.width, 640);
        QCOMPARE(stdFrame.height, 380);
        QCOMPARE(stdFrame.ex, 192);
        QCOMPARE(stdFrame.ey, 114);
        QVERIFY(stdFrame.pos.x >= fullHd.left);
        QVERIFY(stdFrame.pos.x + stdFrame.surfaceWidth <= fullHd.right);

        // Tricky monitors that previously overflowed onto neighboring screens.
        const struct Case {
            Rect monitor;
            std::uint32_t dpi;
        } cases[] {
            {{0, 0, 1920, 1080}, 192}, // 1080p @ 200% (previously 2048 > 1920)
            {{1920, 0, 3000, 1920}, 144}, // right portrait 1080x1920 @ 150% (previously 1536 > 1080)
            {{1920, 0, 3000, 1920}, 192}, // right portrait 1080x1920 @ 200% (previously 2048 > 1080)
            {{-1366, 0, 0, 768}, 144}, // left compact laptop @ 150% (previously 1536 > 1366)
            {{-2560, 0, 0, 1440}, 144}, // left 2K @ 150%
            {{0, 0, 800, 600}, 96}, // small 800x600
        };
        for (const auto& c : cases) {
            BreakScreenFrame f = layoutBreakScreen(c.monitor, c.dpi);
            const std::vector<float> btns {140.f * f.scale, 80.f * f.scale, 145.f * f.scale};
            const BreakButtonsLayout bl = layoutBreakButtons(static_cast<float>(f.width), f.scale, btns);
            if (bl.bottomNeeded > static_cast<float>(f.height))
                f = layoutBreakScreen(c.monitor, c.dpi, bl.bottomNeeded);
            QVERIFY(f.surfaceWidth > 0 && f.surfaceWidth <= c.monitor.width());
            QVERIFY(f.surfaceHeight > 0 && f.surfaceHeight <= c.monitor.height());
            QVERIFY(f.pos.x >= c.monitor.left);
            QVERIFY(f.pos.x + f.surfaceWidth <= c.monitor.right);
            QVERIFY(f.pos.y >= c.monitor.top);
            QVERIFY(f.pos.y + f.surfaceHeight <= c.monitor.bottom);
            QCOMPARE(bl.buttons.size(), btns.size());
            for (const RectF& b : bl.buttons) {
                QVERIFY(b.left >= 0.f && b.right <= static_cast<float>(f.width));
                QVERIFY(f.pos.x + f.ex + static_cast<int>(std::floor(b.left)) >= c.monitor.left);
                QVERIFY(f.pos.x + f.ex + static_cast<int>(std::ceil(b.right)) <= c.monitor.right);
            }
            QVERIFY(bl.hintTop > bl.buttons.back().bottom);
        }

        // Narrow content wraps buttons into 2 centered rows cleanly.
        const BreakButtonsLayout wrapped = layoutBreakButtons(300.f, 1.f, {150.f, 120.f, 160.f});
        QCOMPARE(wrapped.buttons.size(), 3u);
        QVERIFY(wrapped.buttons[1].top > wrapped.buttons[0].bottom);
        QVERIFY(wrapped.hintTop > wrapped.buttons[2].bottom);
    }

    void noticeMonitorSelectionPrefersCursorForDesktopOrHiddenForeground()
    {
        QVERIFY(!shouldPreferCursorMonitor(true, true, false, false)); // normal visible app window
        QVERIFY(shouldPreferCursorMonitor(false, false, false, false)); // no foreground window
        QVERIFY(shouldPreferCursorMonitor(true, false, false, false)); // hidden foreground window
        QVERIFY(shouldPreferCursorMonitor(true, true, true, false)); // minimized foreground window
        QVERIFY(shouldPreferCursorMonitor(true, true, false, true)); // spanning desktop (Progman/WorkerW)
    }

private:
    // winshun::Json's few calls lookOf makes, over Qt's JSON.
    struct Fake {
        QJsonValue v;
        Fake operator[](const char* key) const { return {v.toObject().value(QLatin1StringView(key))}; }
        std::string toString() const { return v.toString().toStdString(); }
        bool isObject() const { return v.isObject(); }
        bool isBool() const { return v.isBool(); }
        bool toBool() const { return v.toBool(); }
    };
};

QTEST_GUILESS_MAIN(TestBreak)
#include "tst_break.moc"
