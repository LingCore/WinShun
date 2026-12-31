// The mouse-gestures plugin (src/gestures-plugin) without any window: the
// rules (Gesture) -- the directions a drag draws (a stroke long enough,
// clearly along one axis, the same direction once, a slant for nothing, a
// stroke short beside the others for nothing: a hook, a tick at a corner)
// and the circles, the actions as written (names, keys, things to open,
// nonsense), the rules kept as JSON and which of them holds where, 1.0's
// settings read into rules, the screen's corners pushed into and edges
// rubbed along, and the programs left alone.

#include "BlackScreen.h"
#include "Brightness.h"
#include "EditorWire.h"
#include "Gesture.h"

#include <QImage>
#include <QTest>

#include <cmath>
#include <cstring>
#include <random>

#include <windows.h>

using namespace gestures;

namespace {

// Straight strokes, from where the last ended, in steps of 8.
struct Drawing {
    Recognizer r;
    int x = 500;
    int y = 500;
    Drawing() { r.reset(x, y, 24); }
    Drawing& go(int dx, int dy)
    {
        const int steps = std::max(1, std::max(std::abs(dx), std::abs(dy)) / 8);
        for (int i = 1; i <= steps; ++i)
            r.add(x + dx * i / steps, y + dy * i / steps);
        x += dx;
        y += dy;
        return *this;
    }
};

// A hand in a hurry: strokes of any size, off the axis, shaking, round at
// the corner or past it and back, a flick as the button goes up. It is made
// up (the sizes of its hooks are a guess, not measured from people): it
// shows two readings side by side, not how often a real hand misses.
struct Hand {
    std::mt19937 random;
    Recognizer r;
    double x = 0;
    double y = 0;
    explicit Hand(unsigned seed) : random(seed) { }
    double between(double from, double to) { return std::uniform_real_distribution<double>(from, to)(random); }
    bool chance(double p) { return between(0, 1) < p; }
    void press()
    {
        x = y = 1000;
        r.reset(1000, 1000, 24);
    }
    void stroke(double degrees, double length) // 0 to the right, 90 down
    {
        const double angle = degrees * 3.14159265358979 / 180;
        const double step = between(4, 9);
        for (double gone = step; gone < length + step; gone += step) {
            const double at = std::min(gone, length);
            r.add(static_cast<int>(std::lround(x + std::cos(angle) * at + between(-2, 2))),
                static_cast<int>(std::lround(y + std::sin(angle) * at + between(-2, 2))));
        }
        x += std::cos(angle) * length;
        y += std::sin(angle) * length;
    }
    void flick(double size) // as it is let go, every other time
    {
        if (chance(0.5))
            stroke(between(0, 360), between(12, 0.16 * size));
    }
    void draw(std::string_view meant) // L R U D
    {
        const auto heading = [](char d) { return d == 'R' ? 0.0 : d == 'D' ? 90.0 : d == 'L' ? 180.0 : -90.0; };
        press();
        const double size = between(90, 320);
        if (chance(0.25)) // the hand was moving as the button went down
            stroke(between(0, 360), between(10, 30));
        for (std::size_t i = 0; i < meant.size(); ++i) {
            const double length = size * between(0.75, 1.25);
            stroke(heading(meant[i]) + between(-20, 20), length);
            if (i + 1 < meant.size() && chance(0.35)) // past the corner and back
                stroke(heading(meant[i]) + 180 + between(-25, 25), between(12, 0.14 * size));
        }
        flick(size);
    }
};

Rule doing(const char* on, Builtin builtin)
{
    Rule rule;
    rule.on = on;
    rule.action = builtinAction(builtin);
    return rule;
}

} // namespace

class GesturesTest : public QObject {
    Q_OBJECT

private slots:
    void directionsOfADrag()
    {
        Recognizer r;
        r.reset(100, 100, 20);
        QVERIFY(!r.add(110, 102)); // not far enough yet
        QVERIFY(r.add(100, 125)); // down
        QCOMPARE(r.directions(), std::string("D"));
        QVERIFY(!r.add(102, 160)); // more of the same
        QVERIFY(r.add(140, 162)); // then right
        QCOMPARE(r.directions(), std::string("DR"));
        QVERIFY(!r.add(141, 163));
        QCOMPARE(r.directions(), std::string("DR"));
    }

    void aSlantCountsForNothing()
    {
        Recognizer r;
        r.reset(0, 0, 20);
        QVERIFY(!r.add(22, 22)); // 45 degrees
        QVERIFY(!r.add(30, 28));
        QVERIFY(r.directions().empty());
        // Long enough, the point moves on: what follows counts from there.
        QVERIFY(!r.add(70, 70));
        QVERIFY(r.add(70, 40)); // up from (70, 70)
        QCOMPARE(r.directions(), std::string("U"));
    }

    // A user: "sometimes ↓← does nothing". A hand does not stop dead as the
    // button is let go, and overshoots a corner: read every 24 pixels, the
    // flick made ↓← a ↓←↑ nobody has set. A stroke is one by its size
    // beside the gesture's longest.
    void shortStrokesAreNoneOfTheGesture()
    {
        QCOMPARE(Drawing().go(0, 200).go(-200, 0).r.gesture(), std::string("DL"));
        { // a flick up as it is let go
            Drawing d;
            d.go(0, 200).go(-200, 0).go(-6, -32);
            QCOMPARE(d.r.directions(), std::string("DLU")); // every direction it went
            QCOMPARE(d.r.gesture(), std::string("DL"));
            QVERIFY(!d.r.tooLong());
        }
        // The corner overshot and come back from; a hook as it starts; a wobble across a long stroke.
        QCOMPARE(Drawing().go(0, 220).go(4, -30).go(-200, 0).r.gesture(), std::string("DL"));
        QCOMPARE(Drawing().go(30, 4).go(0, 200).go(-200, 0).r.gesture(), std::string("DL"));
        QCOMPARE(Drawing().go(0, 150).go(30, 6).go(0, 150).r.gesture(), std::string("D"));
        // Six strokes, and a shake at each corner: still six.
        {
            Drawing d;
            for (int i = 0; i < 6; ++i)
                d.go(i % 2 ? -200 : 200, 0).go(0, i % 2 ? 26 : -26);
            QCOMPARE(d.r.gesture(), std::string("RLRLRL"));
            QVERIFY(!d.r.tooLong());
        }
        // A short stroke meant: a fifth of the longest or more is one...
        QCOMPARE(Drawing().go(0, 200).go(-56, 0).r.gesture(), std::string("DL"));
        QCOMPARE(Drawing().go(0, 56).go(-200, 0).r.gesture(), std::string("DL"));
        // ... and loosely read, only from a third.
        QCOMPARE(Drawing().go(0, 200).go(-56, 0).r.loose(), std::string("D"));
        QCOMPARE(Drawing().go(0, 200).go(-80, 0).r.loose(), std::string("DL"));
        // Measured to where the pointer is, not to where a direction last counted (every 24 pixels):
        // on a real screen a stroke a quarter of the other read as a hook (64 of 240 pixels at 150%).
        {
            Drawing d;
            d.r.reset(d.x, d.y, 36);
            QCOMPARE(d.go(0, 240).go(64, 0).r.gesture(), std::string("DR"));
        }
        // Small gestures as large ones: by the strokes beside each other, not by pixels.
        QCOMPARE(Drawing().go(0, 48).go(-48, 0).r.gesture(), std::string("DL"));
        QCOMPARE(Drawing().go(0, 600).go(-600, 0).go(0, -100).r.gesture(), std::string("DL"));
    }

    // What has no rule as it reads is taken as its long strokes, when those are set; never the other way.
    void settledOnAGestureThatIsSet()
    {
        const std::vector<Rule> rules = defaultRules(); // ↓← minimizes, ↓ goes to the bottom; ↓←↑ is not set
        const Context context;
        QVERIFY(match(rules, "DL", context) && match(rules, "D", context) && !match(rules, "DLU", context));
        QCOMPARE(settled(rules, "DLU", "DL", context), std::string("DL"));
        QCOMPARE(settled(rules, "DL", "D", context), std::string("DL")); // set as it reads: that
        QCOMPARE(settled(rules, "DLU", "DLU", context), std::string("DLU"));
        QCOMPARE(settled(rules, "DLU", "LU", context), std::string("DLU")); // neither is set: as it reads
        QCOMPARE(settled(rules, "DLU", "", context), std::string("DLU"));
        std::vector<Rule> more = rules;
        Rule own;
        own.on = "DLU";
        own.action = builtinAction(Builtin::Refresh);
        more.push_back(own);
        QCOMPARE(settled(more, "DLU", "DL", context), std::string("DLU")); // the user's own ↓←↑ stays theirs
    }

    // Each of the gestures set at first, drawn 400 times by a hand in a
    // hurry. Read as every 24 pixels went, about one in seven came to a
    // gesture that is not set.
    void drawnInAHurry()
    {
        const std::vector<Rule> rules = defaultRules();
        const Context context;
        Hand hand(20261208);
        int drawn = 0;
        int readAsBefore = 0; // every direction it went: what was matched before
        int taken = 0;
        int another = 0; // taken as a different gesture that is set: worse than nothing
        for (const char* meant : {"L", "R", "U", "D", "DR", "DL", "UD"}) {
            for (int n = 0; n < 400; ++n) {
                hand.draw(meant);
                ++drawn;
                readAsBefore += hand.r.directions() == meant;
                const std::string as = settled(rules, hand.r.gesture(), hand.r.loose(), context, hand.r.shape());
                taken += as == meant;
                another += as != meant && match(rules, as, context) != nullptr;
            }
        }
        qInfo("drawn %d: every direction read %d (%.1f%%), taken as meant %d (%.1f%%), as another gesture %d", drawn,
            readAsBefore, 100.0 * readAsBefore / drawn, taken, 100.0 * taken / drawn, another);
        QVERIFY2(taken >= drawn * 97 / 100, qPrintable(QString::number(taken)));
        QVERIFY2(another <= drawn / 100, qPrintable(QString::number(another)));
        QVERIFY(readAsBefore < taken);
    }

    // GitHub #616: one straight slanted stroke is a gesture of its own (↗ ↘
    // ↙ ↖, written 9 3 1 7), read by where it began and ended. Only where a
    // rule is set for it: who has none draws as before, and who has ↘ alone
    // still has the other three slants read as they were.
    void slants()
    {
        QCOMPARE(Drawing().go(200, 200).r.slant(), std::string("3"));
        QCOMPARE(Drawing().go(200, -200).r.slant(), std::string("9"));
        QCOMPARE(Drawing().go(-200, 200).r.slant(), std::string("1"));
        QCOMPARE(Drawing().go(-200, -200).r.slant(), std::string("7"));
        // The eighth of the circle about the diagonal: 30 and 60 degrees are in it, 20 and 70 are not.
        QCOMPARE(Drawing().go(200, 115).r.slant(), std::string("3"));
        QCOMPARE(Drawing().go(115, 200).r.slant(), std::string("3"));
        QVERIFY(Drawing().go(200, 73).r.slant().empty());
        QVERIFY(Drawing().go(73, 200).r.slant().empty());
        QVERIFY(Drawing().go(0, 200).r.slant().empty());
        QVERIFY(Drawing().go(16, 16).r.slant().empty()); // not a stroke yet
        // One straight stroke: a corner, a V and a circle are none; a hook as the button is let go is forgiven.
        QVERIFY(Drawing().go(0, 200).go(200, 0).r.slant().empty());
        QVERIFY(Drawing().go(80, 200).go(80, -200).r.slant().empty()); // the V of the issue: ↓↑ as before
        QCOMPARE(Drawing().go(80, 200).go(80, -200).r.gesture(), std::string("DU"));
        QCOMPARE(Drawing().go(200, 200).go(-6, -20).r.slant(), std::string("3"));
        // Wavering from one side of the diagonal to the other: still one slant.
        QCOMPARE(Drawing().go(60, 40).go(40, 60).go(60, 45).go(45, 60).r.slant(), std::string("3"));

        // Written and shown.
        QCOMPARE(arrows("3"), std::string("\xE2\x86\x98"));
        QCOMPARE(arrows("7"), std::string("\xE2\x86\x96"));
        QCOMPARE(parseDirections(L"\x2198"), std::string("3"));
        QCOMPARE(parseDirections(L" 9 "), std::string("9"));
        QCOMPARE(parseDirections(L"\x2199"), std::string("1"));
        QVERIFY(parseDirections(L"3D").empty()); // never part of a longer gesture
        QVERIFY(parseDirections(L"\x2198\x2197").empty());
        QVERIFY(isSlant("3") && !isSlant("D") && !isSlant("33") && !isSlant(""));
        QCOMPARE(formatGestureTrigger(MouseButton::Right, "3", MouseButton::Any, 0), std::string("r:3"));
        QVERIFY(formatGestureTrigger(MouseButton::Any, "3D", MouseButton::Any, 0).empty());
        const auto parsed = parseGestureTrigger("shift:r:9");
        QVERIFY(parsed && parsed->stroke == "9" && parsed->trigger == MouseButton::Right);
        QVERIFY(!parseGestureTrigger("D3"));
        QCOMPARE(gestureBadge("3", true), std::wstring(L"\x2198"));

        // Taken as a slant only where one is set.
        std::vector<Rule> rules = defaultRules();
        const Context context;
        QVERIFY(match(rules, "D", context) && match(rules, "R", context));
        QCOMPARE(settled(rules, "D", "D", context, "3"), std::string("D")); // no rule for ↘: as it reads
        QCOMPARE(settled(rules, "", "", context, "3"), std::string());
        rules.push_back(doing("3", Builtin::Refresh));
        QVERIFY(match(rules, "3", context));
        QCOMPARE(settled(rules, "D", "D", context, "3"), std::string("3"));
        QCOMPARE(settled(rules, "", "", context, "3"), std::string("3")); // at 45 degrees no direction is read at all
        QCOMPARE(settled(rules, "R", "R", context, "9"), std::string("R")); // ↗ is not set: → as before
        QCOMPARE(settled(rules, "DL", "DL", context, ""), std::string("DL"));
        // Kept in the settings as it is written.
        const auto back = parseRules(rulesJson(rules));
        QVERIFY(back && std::ranges::any_of(*back, [](const Rule& r) { return r.on == "3" && r.action.builtin == Builtin::Refresh; }));

        // A hand in a hurry, with ↘ set beside the gestures set at first: ↓
        // and → up to 20 degrees off their axis stay ↓ and →, a ↘ up to 15
        // degrees off the diagonal is ↘.
        Hand hand(20261208);
        int drawn = 0;
        int taken = 0;
        int another = 0;
        for (const auto& [meant, heading, spread] : {std::tuple {"D", 90.0, 20.0}, std::tuple {"R", 0.0, 20.0}, std::tuple {"3", 45.0, 15.0}}) {
            for (int n = 0; n < 400; ++n) {
                hand.press();
                const double size = hand.between(90, 320);
                hand.stroke(heading + hand.between(-spread, spread), size);
                hand.flick(size);
                const std::string as = settled(rules, hand.r.gesture(), hand.r.loose(), context, hand.r.shape());
                ++drawn;
                taken += as == meant;
                another += as != meant && match(rules, as, context) != nullptr;
            }
        }
        qInfo("with a slant set, drawn %d: taken as meant %d (%.1f%%), as another gesture %d", drawn, taken, 100.0 * taken / drawn, another);
        QVERIFY2(taken >= drawn * 95 / 100, qPrintable(QString::number(taken)));
        QVERIFY2(another <= drawn * 2 / 100, qPrintable(QString::number(another)));
    }

    // A V is ↓↑, and one upside down ↑↓, however wide a hand opens it: by its
    // steps alone one 80 degrees open was mostly another gesture that is set
    // (↓→, which closes the window, three times in ten). Only where ↓↑ is
    // set: who has not set it draws as before.
    void vees()
    {
        for (const int half : {60, 100, 170, 240}) { // 200 high: 33, 53, 81 and 100 degrees open
            for (const int way : {half, -half}) {
                QCOMPARE(Drawing().go(way, 200).go(way, -200).r.vee(), std::string("DU"));
                QCOMPARE(Drawing().go(way, -200).go(way, 200).r.vee(), std::string("UD"));
            }
        }
        QCOMPARE(Drawing().go(8, -24).go(170, 200).go(170, -200).go(-20, 20).r.vee(), std::string("DU")); // a hook at either end
        // None: corners, one stroke, a flat one, the same way back, a tick, a flat bottom, a W, a bowl.
        constexpr std::tuple<int, int, int, int> kNone[] = {{0, 200, 200, 0}, {200, 0, 0, -200}, {40, 200, 200, -40}, {200, 200, 0, 0},
            {200, 0, 0, 0}, {200, 90, 200, -90}, {100, 200, -100, -200}, {60, 80, 150, -250}};
        for (const auto& [dx, dy, dx2, dy2] : kNone)
            QCOMPARE(Drawing().go(dx, dy).go(dx2, dy2).r.vee(), std::string());
        QCOMPARE(Drawing().go(0, 200).go(80, 0).go(0, -200).r.vee(), std::string());
        QCOMPARE(Drawing().go(80, 200).go(80, -200).go(80, 200).go(80, -200).r.vee(), std::string());
        {
            Drawing bowl;
            for (int degrees = 5; degrees <= 180; degrees += 5) {
                const double angle = degrees * 3.14159265358979 / 180;
                bowl.r.add(static_cast<int>(650 - 150 * std::cos(angle)), static_cast<int>(500 + 150 * std::sin(angle)));
            }
            QCOMPARE(bowl.r.vee(), std::string());
        }
        QCOMPARE(Drawing().go(170, 200).go(170, -200).r.shape(), std::string("DU"));
        QCOMPARE(Drawing().go(200, 200).r.shape(), std::string("3"));

        const Context context;
        const auto taken = [&](const std::vector<Rule>& rules, const Recognizer& r) {
            return settled(rules, r.gesture(), r.loose(), context, r.shape());
        };
        std::vector<Rule> rules = defaultRules(); // ↑↓ is set, ↓↑ is not
        const Recognizer wide = Drawing().go(170, 200).go(170, -200).r;
        QCOMPARE(taken(rules, wide), wide.gesture());
        QCOMPARE(taken(rules, Drawing().go(170, -200).go(170, 200).r), std::string("UD"));
        rules.push_back(doing("DU", Builtin::Refresh));
        QCOMPARE(taken(rules, wide), std::string("DU"));

        Hand hand(20261216);
        int drawn = 0;
        int right = 0;
        int another = 0;
        for (const auto& [meant, down] : {std::pair {"DU", 1}, std::pair {"UD", -1}}) {
            for (int open = 30; open <= 90; open += 10) {
                for (int n = 0; n < 400; ++n) {
                    const double size = hand.between(90, 320);
                    const double tilt = hand.between(-8, 8);
                    hand.press();
                    hand.stroke(down * (90 - open / 2.0) + tilt + hand.between(-5, 5), size * hand.between(0.85, 1.15));
                    hand.stroke(down * (open / 2.0 - 90) + tilt + hand.between(-5, 5), size * hand.between(0.85, 1.15));
                    hand.flick(size);
                    const std::string as = taken(rules, hand.r);
                    ++drawn;
                    right += as == meant;
                    another += as != meant && match(rules, as, context) != nullptr;
                }
            }
        }
        qInfo("V drawn %d: taken as meant %d (%.1f%%), as another gesture %d", drawn, right, 100.0 * right / drawn, another);
        QVERIFY2(right >= drawn * 98 / 100, qPrintable(QString::number(right)));
        QVERIFY2(another <= drawn * 2 / 100, qPrintable(QString::number(another)));

        // And no other gesture is taken for one, with every one of these set.
        constexpr const char* kOthers[] = {"L", "R", "U", "D", "LR", "RL", "LU", "LD", "RU", "RD", "UL", "UR", "DL", "DR", "DRU", "URD", "DLU", "ULD"};
        for (const char* other : kOthers)
            rules.push_back(doing(other, Builtin::Refresh));
        for (const char* other : kOthers) {
            int lost = 0;
            for (int n = 0; n < 400; ++n) {
                hand.draw(other);
                lost += settled(rules, hand.r.gesture(), hand.r.loose(), context) == other && taken(rules, hand.r) != other;
            }
            QVERIFY2(lost <= 1, qPrintable(QStringLiteral("%1: %2").arg(QLatin1StringView(other)).arg(lost)));
        }

        // Nor is a circle, wherever it starts, or a slant.
        for (int n = 0; n < 800; ++n) {
            const double radius = hand.between(50, 160);
            const double from = hand.between(0, 360);
            hand.press();
            for (int turned = 0; turned <= 350; turned += 6) {
                const double angle = (from + (n % 2 ? turned : -turned)) * 3.14159265358979 / 180;
                hand.r.add(static_cast<int>(1000 + radius * (std::cos(angle) - std::cos(from * 3.14159265358979 / 180)) + hand.between(-2, 2)),
                    static_cast<int>(1000 + radius * (std::sin(angle) - std::sin(from * 3.14159265358979 / 180)) + hand.between(-2, 2)));
            }
            QCOMPARE(hand.r.vee(), std::string());
            const double size = hand.between(90, 320);
            hand.press();
            hand.stroke(45 + 90 * (n % 4) + hand.between(-15, 15), size);
            hand.flick(size);
            QCOMPARE(hand.r.vee(), std::string());
        }

        // With a second button clicked at its end: the V too.
        Settings settings;
        settings.rules = {doing("DU+l", Builtin::Refresh), doing("DR", Builtin::Close)};
        GestureSession session;
        QVERIFY(session.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, context).swallow);
        for (int i = 1; i <= 50; ++i)
            session.onMove(100 + i * 34 / 10, 100 + i * 4);
        for (int i = 1; i <= 50; ++i)
            session.onMove(270 + i * 34 / 10, 300 - i * 4);
        QCOMPARE(session.onButtonDown(MouseButton::Left, 440, 100, 6, 24, false, settings, context).gesture, std::string("DU+l"));
    }

    void tooLong()
    {
        Recognizer r;
        r.reset(0, 0, 10);
        int x = 0;
        for (int i = 0; i < 7; ++i) {
            x += i % 2 == 0 ? 30 : -30;
            r.add(x, 0);
        }
        QCOMPARE(r.directions(), std::string("RLRLRLR"));
        QVERIFY(r.tooLong());
    }

    void arrowsAndBack()
    {
        QCOMPARE(arrows("DR"), std::string("\xE2\x86\x93\xE2\x86\x92"));
        QCOMPARE(parseDirections(L"↓→"), std::string("DR"));
        QCOMPARE(parseDirections(L"ul"), std::string("UL"));
        QCOMPARE(parseDirections(L"下 右"), std::string("DR"));
        QCOMPARE(parseDirections(L"U-D"), std::string("UD"));
        QCOMPARE(parseDirections(L"DD"), std::string()); // twice the same: a typo
        QCOMPARE(parseDirections(L"X"), std::string());
        QCOMPARE(parseDirections(L"LRLRLRL"), std::string()); // too long
    }

    void actionsAsWritten()
    {
        Action a = parseAction(L"  后退 ");
        QCOMPARE(a.kind, Action::Kind::Builtin);
        QCOMPARE(a.builtin, Builtin::Back);
        QCOMPARE(parseAction(L"Search").builtin, Builtin::Search);
        QCOMPARE(parseAction(L"Win顺").builtin, Builtin::Search);
        QCOMPARE(parseAction(L"关闭标签页").builtin, Builtin::CloseTab);
        QCOMPARE(parseAction(L"").kind, Action::Kind::Nothing);

        a = parseAction(L"ctrl + shift + t");
        QCOMPARE(a.kind, Action::Kind::Keys);
        QCOMPARE(a.keys, (std::vector<std::uint16_t> {VK_CONTROL, VK_SHIFT, 'T'}));
        QCOMPARE(parseAction(L"F5").keys, (std::vector<std::uint16_t> {VK_F5}));
        QCOMPARE(parseAction(L"Alt+Left").keys, (std::vector<std::uint16_t> {VK_MENU, VK_LEFT}));
        QCOMPARE(parseAction(L"Win+D").keys, (std::vector<std::uint16_t> {VK_LWIN, 'D'}));
        QCOMPARE(parseAction(L"Ctrl+/").keys, (std::vector<std::uint16_t> {VK_CONTROL, VK_OEM_2}));
        QCOMPARE(parseAction(L"Ctrl+Ctrl+W").kind, Action::Kind::Invalid);
        QCOMPARE(parseAction(L"W+Ctrl").kind, Action::Kind::Invalid);

        a = parseAction(L"notepad.exe");
        QCOMPARE(a.kind, Action::Kind::Open);
        QCOMPARE(a.target, std::wstring(L"notepad.exe"));
        a = parseAction(L"\"C:\\Program Files\\App\\app.exe\"");
        QCOMPARE(a.kind, Action::Kind::Open);
        QCOMPARE(a.target, std::wstring(L"C:\\Program Files\\App\\app.exe"));
        QCOMPARE(parseAction(L"https://lcstp.com").kind, Action::Kind::Open);
        QCOMPARE(parseAction(L"%USERPROFILE%\\Downloads").kind, Action::Kind::Open);

        QCOMPARE(parseAction(L"随便写的").kind, Action::Kind::Invalid);
    }

    // GitHub #472: Ctrl+Up set for a gesture in WPS moved one cell. Sent in
    // one go, Ctrl was up again before WPS read the key (it asks
    // GetAsyncKeyState); now a shortcut's keys stay down over a pause, all
    // down first and let go in reverse after it. A lone key goes in one go.
    void shortcutKeysHeldOverAPause()
    {
        const KeyPresses ctrlUp = pressesOf(parseAction(L"Ctrl+Up").keys);
        QVERIFY(ctrlUp.held);
        QCOMPARE(ctrlUp.first, (std::vector<KeyStroke> {{VK_CONTROL, false}, {VK_UP, false}}));
        QCOMPARE(ctrlUp.then, (std::vector<KeyStroke> {{VK_UP, true}, {VK_CONTROL, true}}));

        const KeyPresses reopen = pressesOf(parseAction(L"Ctrl+Shift+T").keys);
        QVERIFY(reopen.held);
        QCOMPARE(reopen.first, (std::vector<KeyStroke> {{VK_CONTROL, false}, {VK_SHIFT, false}, {'T', false}}));
        QCOMPARE(reopen.then, (std::vector<KeyStroke> {{'T', true}, {VK_SHIFT, true}, {VK_CONTROL, true}}));

        const KeyPresses refresh = pressesOf(parseAction(L"F5").keys);
        QVERIFY(!refresh.held);
        QCOMPARE(refresh.first, (std::vector<KeyStroke> {{VK_F5, false}, {VK_F5, true}}));
        QVERIFY(refresh.then.empty());
    }

    // GitHub #472, again: Ctrl + a stroke set to Ctrl+Up did nothing until
    // Ctrl was let go. The keys held that the shortcut has itself are left to
    // the hand, the rest pressed at once; a key held that it has not still
    // makes it wait (it would be another shortcut).
    void shortcutUnderItsOwnHeldKeys()
    {
        const std::vector<std::uint16_t> ctrlUp = parseAction(L"Ctrl+Up").keys;
        QCOMPARE(keysUnderHeld(ctrlUp, kModCtrl), std::optional(std::vector<std::uint16_t> {VK_UP}));
        QVERIFY(!pressesOf(*keysUnderHeld(ctrlUp, kModCtrl)).held); // Up alone: in one go
        QCOMPARE(keysUnderHeld(ctrlUp, 0), std::optional(ctrlUp));
        QVERIFY(!keysUnderHeld(ctrlUp, kModShift)); // Ctrl+Shift+Up selects
        QVERIFY(!keysUnderHeld(ctrlUp, kModCtrl | kModShift));

        const std::vector<std::uint16_t> reopen = parseAction(L"Ctrl+Shift+T").keys;
        QCOMPARE(keysUnderHeld(reopen, kModShift), std::optional(std::vector<std::uint16_t> {VK_CONTROL, 'T'}));
        QCOMPARE(keysUnderHeld(reopen, kModCtrl | kModShift), std::optional(std::vector<std::uint16_t> {'T'}));
        QVERIFY(!keysUnderHeld(reopen, kModAlt));

        QVERIFY(!keysUnderHeld(parseAction(L"F5").keys, kModCtrl)); // Ctrl+F5 is another key
        QVERIFY(!keysUnderHeld({VK_CONTROL}, kModCtrl)); // nothing left to press
    }

    void titles()
    {
        QCOMPARE(actionTitle(parseAction(L"close"), true), std::wstring(L"关闭窗口"));
        QCOMPARE(actionTitle(parseAction(L"关闭窗口"), false), std::wstring(L"Close the window"));
        QCOMPARE(actionTitle(parseAction(L"Ctrl+W"), true), std::wstring(L"Ctrl+W"));
        QCOMPARE(actionTitle(parseAction(L"C:\\Tools\\x.exe"), true), std::wstring(L"打开 x.exe"));
        QCOMPARE(actionTitle(parseAction(L"https://a.b/c"), false), std::wstring(L"Open https://a.b/c"));
        QCOMPARE(actionTitle(parseAction(L""), true), std::wstring());
    }

    // GitHub #472: a rule's own words for the hint, in place of its action's.
    // 运行命令: kept with its switches, read back as written; a rule without a
    // line does nothing.
    void commandsRun()
    {
        // Written as moc can read it (no raw string with quotes in it).
        const auto read = parseRules("{\"version\": 2, \"rules\": ["
                                     "{\"on\": \"9\", \"run\": \" ipconfig /all \"},"
                                     "{\"on\": \"3\", \"run\": \"backup.bat \\\"D:\\\\my files\\\"\", \"hidden\": true, \"admin\": true},"
                                     "{\"on\": \"1\", \"run\": \"   \"},"
                                     "{\"on\": \"7\", \"do\": \"qrcode\"}]}");
        QVERIFY(read);
        QCOMPARE(read->size(), 4u);
        QCOMPARE((*read)[0].action, runAction(L"ipconfig /all"));
        QCOMPARE((*read)[1].action, runAction(L"backup.bat \"D:\\my files\"", true, true));
        QCOMPARE((*read)[2].action.kind, Action::Kind::Nothing);
        QCOMPARE((*read)[3].action, builtinAction(Builtin::QrCode));
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);
        // A switch off is not written.
        const std::string json = rulesJson({(*read)[0]});
        QVERIFY2(json.find("hidden") == std::string::npos && json.find("admin") == std::string::npos, json.c_str());

        QCOMPARE(actionTitle((*read)[0].action, true), std::wstring(L"运行 ipconfig /all"));
        // A long command is cut for the hint.
        QCOMPARE(actionTitle(runAction(L"powershell -NoProfile -Command Get-Process"), false),
            std::wstring(L"Run powershell -NoProfile -C…"));
        QCOMPARE(actionTitle((*read)[3].action, true), std::wstring(L"生成二维码"));
    }

    // 截图, 贴图, 识别文字: kept by name, and each the screenshot plugin's own
    // item (its `cap` list's ids, which Win顺's screenshot tool takes).
    void screenshotActions()
    {
        const auto read = parseRules("{\"version\": 2, \"rules\": [{\"on\": \"DRUL\", \"do\": \"screenshot\"},"
                                     "{\"on\": \"9\", \"do\": \"pin\"}, {\"on\": \"corner:tl\", \"do\": \"ocr\"}]}");
        QVERIFY(read);
        QCOMPARE(read->size(), 3u);
        QCOMPARE((*read)[0].action, builtinAction(Builtin::Screenshot));
        QCOMPARE((*read)[1].action, builtinAction(Builtin::PinPicture));
        QCOMPARE((*read)[2].action, builtinAction(Builtin::ReadText));
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);

        QCOMPARE(std::string(screenshotItem(Builtin::Screenshot)), std::string("start"));
        QCOMPARE(std::string(screenshotItem(Builtin::PinPicture)), std::string("last"));
        QCOMPARE(std::string(screenshotItem(Builtin::ReadText)), std::string("ocr"));
        int pictures = 0;
        for (const BuiltinInfo& b : builtins()) {
            if (screenshotItem(b.builtin)) {
                ++pictures;
                QCOMPARE(b.category, Category::WinShun);
                // Nothing selected is needed, and nothing is asked first.
                QVERIFY(!takesSelection(b.builtin) && !asksFirst(b.builtin));
            }
        }
        QCOMPARE(pictures, 3);
        QCOMPARE(actionTitle(builtinAction(Builtin::ReadText), true), std::wstring(L"识别文字"));
        // As someone may have written it in 1.0's "more".
        QCOMPARE(parseAction(L"截图"), builtinAction(Builtin::Screenshot));
    }

    // GitHub #721: the mouse's buttons and wheel as actions, kept by name.
    void mouseActions()
    {
        const auto read = parseRules("{\"version\": 2, \"rules\": [{\"on\": \"D\", \"do\": \"leftclick\"},"
                                     "{\"on\": \"U\", \"do\": \"scrollup\"}, {\"on\": \"R\", \"do\": \"mouseback\"}]}");
        QVERIFY(read && read->size() == 3);
        QCOMPARE((*read)[0].action, builtinAction(Builtin::LeftClick));
        QCOMPARE((*read)[1].action, builtinAction(Builtin::ScrollUp));
        QCOMPARE((*read)[2].action, builtinAction(Builtin::MouseBack));
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);
        QCOMPARE(actionTitle(builtinAction(Builtin::MiddleClick), true), std::wstring(L"中键单击"));
        QCOMPARE(wheelNotches(Builtin::WheelUp), 1);
        QCOMPARE(wheelNotches(Builtin::ScrollDown), -5);
        QCOMPARE(wheelNotches(Builtin::LeftClick), 0);
        // 后退 stays the pages' back, not the mouse's button.
        QCOMPARE(parseAction(L"后退"), builtinAction(Builtin::Back));
    }

    // The places offered by name, and a folder by its path.
    void placesAndFolders()
    {
        QCOMPARE(actionTitle(openAction(L"shell:Downloads"), true), std::wstring(L"打开下载文件夹"));
        QCOMPARE(actionTitle(openAction(L"SHELL:downloads"), false), std::wstring(L"Open Downloads"));
        QCOMPARE(actionTitle(openAction(L"shell:RecycleBinFolder"), true), std::wstring(L"打开回收站"));
        QVERIFY(placeFor(L"shell:startup") == nullptr);
        for (const Place& place : places()) {
            QCOMPARE(placeFor(place.target), &place);
            const Action a = openAction(place.target);
            QCOMPARE(a.kind, Action::Kind::Open);
        }
        // A folder's path ending in a backslash still has a name; a drive is itself.
        QCOMPARE(actionTitle(openAction(L"D:\\Work\\Reports\\"), true), std::wstring(L"打开 Reports"));
        QCOMPARE(actionTitle(openAction(L"D:\\"), true), std::wstring(L"打开 D:\\"));
    }

    // {query}: where the words selected go, in an address or a command.
    void wordsInAnAddressOrACommand()
    {
        QVERIFY(needsWords(builtinAction(Builtin::QrCode)));
        QVERIFY(needsWords(builtinAction(Builtin::Translate)));
        QVERIFY(needsWords(openAction(L"https://example.com/?q={query}")));
        QVERIFY(needsWords(runAction(L"ping {query}")));
        QVERIFY(!needsWords(builtinAction(Builtin::Copy))); // presses Ctrl+C: reads nothing
        QVERIFY(!needsWords(openAction(L"https://example.com/")));
        QVERIFY(!needsWords(runAction(L"ipconfig")));
        QVERIFY(!needsWords(typeAction(L"{query}"))); // typed as it is
        QVERIFY(!needsWords(keysAction(L"Ctrl+C")));

        QCOMPARE(addressWithWords(L"https://a.b/s?q={query}&again={query}", L"  C++ 手势\r\n  & 50% "),
            std::wstring(L"https://a.b/s?q=C%2B%2B%20%E6%89%8B%E5%8A%BF%20%26%2050%25"
                         L"&again=C%2B%2B%20%E6%89%8B%E5%8A%BF%20%26%2050%25"));
        QCOMPARE(addressWithWords(L"https://a.b/", L"unused"), std::wstring(L"https://a.b/"));
        // Words that spell {query} themselves stay words.
        QCOMPARE(pathWithWords(L"D:\\notes\\{query}.txt", L"{query}"), std::wstring(L"D:\\notes\\{query}.txt"));

        QVERIFY(isWebAddress(L"HTTPS://a.b"));
        QVERIFY(!isWebAddress(L"shell:Downloads"));
        QCOMPARE(actionTitle(openAction(L"https://search.bilibili.com/all?keyword={query}"), true),
            std::wstring(L"在 search.bilibili.com 搜索"));
    }

    // {process_path} and {process_dir}: target window's executable path and folder.
    void processPathInAnAction()
    {
        QVERIFY(needsProcessPath(openAction(L"{process_dir}")));
        QVERIFY(needsProcessPath(openAction(L"https://example.com/?p={process_path}")));
        QVERIFY(needsProcessPath(runAction(L"explorer /select,\"{process_path}\"")));
        QVERIFY(needsProcessPath(runAction(L"cmd /k cd /d \"{process_dir}\"")));
        QVERIFY(!needsProcessPath(openAction(L"C:\\Windows\\notepad.exe")));
        QVERIFY(!needsProcessPath(runAction(L"ping {query}")));
        QVERIFY(!needsProcessPath(typeAction(L"{process_path}"))); // typed literally
        QVERIFY(!needsProcessPath(keysAction(L"Ctrl+C")));
        QVERIFY(!needsProcessPath(builtinAction(Builtin::Copy)));

        QCOMPARE(processDirOf(L"C:\\Program Files\\My App\\app.exe"), std::wstring(L"C:\\Program Files\\My App"));
        QCOMPARE(processDirOf(L"C:\\tool.exe"), std::wstring(L"C:\\"));
        QCOMPARE(processDirOf(L"C:/Program Files/App//app.exe"), std::wstring(L"C:/Program Files/App"));
        QCOMPARE(processDirOf(L"\\\\server\\share\\bin\\tool.exe"), std::wstring(L"\\\\server\\share\\bin"));
        QCOMPARE(processDirOf(L"\\\\server\\share\\tool.exe"), std::wstring(L"\\\\server\\share"));
        QCOMPARE(processDirOf(L"\\\\server"), std::wstring());
        QCOMPARE(processDirOf(L"notepad.exe"), std::wstring());
        QCOMPARE(processDirOf(L""), std::wstring());

        const std::wstring exe = L"C:\\Program Files\\My App\\app.exe";
        QCOMPARE(commandWithProcess(L"explorer /select,\"{process_path}\"", exe),
            std::wstring(L"explorer /select,\"C:\\Program Files\\My App\\app.exe\""));
        QCOMPARE(commandWithProcess(L"wt -d \"{process_dir}\" -- {query}", exe),
            std::wstring(L"wt -d \"C:\\Program Files\\My App\" -- {query}"));
        // Single-pass: a folder literally named {process_dir} or {query} is not re-expanded.
        const std::wstring tricky = L"D:\\{process_dir}\\{query}\\tool.exe";
        QCOMPARE(commandWithProcess(L"explorer /select,\"{process_path}\"", tricky),
            std::wstring(L"explorer /select,\"D:\\{process_dir}\\{query}\\tool.exe\""));
        QCOMPARE(pathWithVars(L"{process_dir}\\{query}.log", L"{process_path}", tricky),
            std::wstring(L"D:\\{process_dir}\\{query}\\{process_path}.log"));
        QCOMPARE(addressWithVars(L"https://a.b/?q={query}&p={process_path}&d={process_dir}", L"hi", L"D:\\工具\\app.exe"),
            std::wstring(L"https://a.b/?q=hi&p=D%3A%5C%E5%B7%A5%E5%85%B7%5Capp.exe&d=D%3A%5C%E5%B7%A5%E5%85%B7"));
    }

    // GitHub #731: a word or a phrase is also asked of the dictionary, a sentence is not.
    void wordsWorthLookingUp()
    {
        QVERIFY(worthLookingUp(L"hello"));
        QVERIFY(worthLookingUp(L"你好"));
        QVERIFY(worthLookingUp(L"  give up \t")); // a phrase, with what the selection carried
        QVERIFY(worthLookingUp(std::wstring(40, L'a')));
        QVERIFY(!worthLookingUp(std::wstring(41, L'a')));
        QVERIFY(!worthLookingUp(L"two\nlines"));
        QVERIFY(!worthLookingUp(L"a\r\nb"));
        QVERIFY(!worthLookingUp(L""));
        QVERIFY(!worthLookingUp(L" \t "));
    }

    void rulesNamedForTheHint()
    {
        QCOMPARE(cleanName(L"  上移段落 \t"), std::wstring(L"上移段落"));
        QCOMPARE(cleanName(L"上移\r\n段落"), std::wstring(L"上移 段落")); // on one line
        const std::wstring hidden = std::wstring(L"上") + wchar_t(0x200B) + wchar_t(0x202E) + wchar_t(0x07) + L"移";
        QCOMPARE(cleanName(hidden), std::wstring(L"上移"));
        QCOMPARE(cleanName(std::wstring(40, L'字')).size(), kMaxNameLength);
        // Not half of a pair at the cut: 31 characters, then one written as two.
        const std::wstring pair = std::wstring(31, L'a') + wchar_t(0xD83D) + wchar_t(0xDE00);
        QCOMPARE(cleanName(pair), std::wstring(31, L'a'));
        QCOMPARE(cleanName(L"   "), std::wstring());

        Rule rule;
        rule.on = "ctrl:U";
        rule.action = keysAction(L"Ctrl+Up");
        QCOMPARE(ruleTitle(rule, true), std::wstring(L"Ctrl+Up")); // no name: the action's
        rule.name = L"上移段落";
        QCOMPARE(ruleTitle(rule, true), std::wstring(L"上移段落"));
        QCOMPARE(ruleTitle(rule, false), std::wstring(L"上移段落"));
        Rule unknown = rule; // not understood: the hint says so, not the name
        unknown.action = {.kind = Action::Kind::Invalid, .text = L"fly"};
        QCOMPARE(ruleTitle(unknown, true), actionTitle(unknown.action, true));
        Rule nothing = rule; // does nothing: no words
        nothing.action = {};
        QVERIFY(ruleTitle(nothing, true).empty());

        // Kept with the rule, cleaned as it is read; none written when there is none.
        const std::vector<Rule> rules {rule};
        const std::string json = rulesJson(rules);
        QVERIFY(json.find("\"name\"") != std::string::npos);
        QVERIFY(parseRules(json).value() == rules);
        QVERIFY(rulesJson(defaultRules()).find("\"name\"") == std::string::npos);
        const auto read = parseRules(R"({"version":2,"rules":[{"on":"U","keys":"Ctrl+Up","name":"  上移\n段落 "},
            {"on":"D","do":"copy","name":7}]})");
        QVERIFY(read.has_value());
        QCOMPARE((*read)[0].name, std::wstring(L"上移 段落"));
        QVERIFY((*read)[1].name.empty());
    }

    void moreGestures()
    {
        const auto more = parseMore(L"↑← = Ctrl+Shift+T; RL=notepad.exe；bad = x; UD=; =F5\nDLR = 刷新");
        QCOMPARE(more.size(), std::size_t(3));
        QCOMPARE(more[0].first, std::string("UL"));
        QCOMPARE(more[0].second, std::wstring(L"Ctrl+Shift+T"));
        QCOMPARE(more[1].first, std::string("RL"));
        QCOMPARE(more[2].first, std::string("DLR"));
        QCOMPARE(more[2].second, std::wstring(L"刷新"));
    }

    void programsLeftAlone()
    {
        const auto list = programList(L"Photoshop.exe; mstsc , \"C:\\Games\\Game.EXE\"；");
        QCOMPARE(list, (std::vector<std::wstring> {L"photoshop.exe", L"mstsc.exe", L"game.exe"}));
        QVERIFY(listed(list, L"C:\\Program Files\\Adobe\\PHOTOSHOP.EXE"));
        QVERIFY(listed(list, L"mstsc.exe"));
        QVERIFY(!listed(list, L"notepad.exe"));
        QVERIFY(!listed(list, L""));
    }

    // GitHub #651: 这个程序里不用手势 adds the program in front to the list as
    // the setting keeps it.
    void programAddedToTheLeftAlone()
    {
        const std::vector<std::wstring> list {L"mstsc.exe"};
        QCOMPARE(programText(list), std::wstring(L"mstsc.exe"));
        QCOMPARE(programText({}), std::wstring());
        QCOMPARE(programTextWith(list, L"Photoshop.exe"), std::wstring(L"mstsc.exe;photoshop.exe"));
        QCOMPARE(programTextWith({}, L"C:\\Adobe\\PHOTOSHOP.EXE"), std::wstring(L"photoshop.exe"));
        QCOMPARE(programList(programTextWith(list, L"vmware")), (std::vector<std::wstring> {L"mstsc.exe", L"vmware.exe"}));
        QVERIFY(programTextWith(list, L"MSTSC.EXE").empty()); // there already: nothing to keep
        QVERIFY(programTextWith(list, L"").empty()); // no program (a window of a higher right's)
        QVERIFY(programTextWith(list, L"a.exe;b.exe").empty()); // not one program

        // The action is one a rule can have, drawn, in a corner or by a key.
        QVERIFY(builtinById("excludeprogram").has_value());
        QCOMPARE(*builtinById("excludeprogram"), Builtin::ExcludeProgram);
        const auto read = parseRules(R"({"version": 2, "rules": [{"on": "corner:tr", "do": "excludeprogram"}]})");
        QVERIFY(read && read->size() == 1u);
        QCOMPARE((*read)[0].action, builtinAction(Builtin::ExcludeProgram));
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);
        QVERIFY(!takesSelection(Builtin::ExcludeProgram) && !asksFirst(Builtin::ExcludeProgram));
        QVERIFY(!actionTitle(builtinAction(Builtin::ExcludeProgram), true).empty());
        QVERIFY(!actionTitle(builtinAction(Builtin::ExcludeProgram), false).empty());
    }

    void circles()
    {
        // Round from the top, clockwise on the screen (y down), and the
        // other way: a circle, whatever directions it went through.
        const auto draw = [](bool clockwise, double turns, double flat = 1.0) {
            Recognizer r;
            const double pi = 3.14159265358979;
            const auto at = [&](double a) {
                return std::pair {static_cast<int>(std::lround(300 + 80 * std::sin(a))), static_cast<int>(std::lround(300 - 80 * flat * std::cos(a)))};
            };
            const auto [x0, y0] = at(0);
            r.reset(x0, y0, 24);
            const int steps = static_cast<int>(48 * turns);
            for (int i = 1; i <= steps; ++i) {
                const auto [x, y] = at((clockwise ? 1 : -1) * 2 * pi * i / 48);
                r.add(x, y);
            }
            return r;
        };
        QCOMPARE(draw(true, 1).gesture(), std::string(kClockwise));
        QCOMPARE(draw(false, 1).gesture(), std::string(kCounterClockwise));
        QCOMPARE(draw(true, 2).gesture(), std::string(kClockwise)); // twice round
        QVERIFY(!draw(true, 2).tooLong());
        QCOMPARE(draw(true, 0.5).gesture(), draw(true, 0.5).directions()); // half: just directions
        QVERIFY(draw(true, 1, 0.2).gesture() != std::string(kClockwise)); // too flat

        // A square, corner by corner: turns a quarter three times, no circle.
        Recognizer square;
        square.reset(0, 0, 24);
        for (int x = 10; x <= 200; x += 10)
            square.add(x, 0);
        for (int y = 10; y <= 200; y += 10)
            square.add(200, y);
        for (int x = 190; x >= 0; x -= 10)
            square.add(x, 200);
        for (int y = 190; y >= 0; y -= 10)
            square.add(0, y);
        QCOMPARE(square.gesture(), std::string("RDLU"));

        // A zigzag turns back sharply: no part of a circle.
        Recognizer zigzag;
        zigzag.reset(0, 0, 24);
        for (int i = 1; i <= 6; ++i)
            zigzag.add(i % 2 ? 100 : 0, i * 10);
        QVERIFY(zigzag.gesture() != std::string(kClockwise) && zigzag.gesture() != std::string(kCounterClockwise));

        QCOMPARE(arrows(kClockwise), std::string("\xE2\x86\xBB"));
        QCOMPARE(arrows(kCounterClockwise), std::string("\xE2\x86\xBA"));
        QCOMPARE(parseDirections(L"↻"), std::string(kClockwise));
        QCOMPARE(parseDirections(L" 逆时针 "), std::string(kCounterClockwise));
        QCOMPARE(parseDirections(L"CW"), std::string(kClockwise));
    }

    void rulesKeptAsJson()
    {
        const std::vector<Rule> defaults = defaultRules();
        const auto again = parseRules(rulesJson(defaults));
        QVERIFY(again.has_value());
        QVERIFY(*again == defaults);

        std::vector<Rule> rules;
        Rule r;
        r.on = "cw";
        r.where = Zone::BottomRight;
        r.action = builtinAction(Builtin::Shutdown);
        rules.push_back(r);
        r = {};
        r.on = "L";
        r.apps = {L"photoshop.exe"};
        r.action = keysAction(L"Ctrl+Z");
        rules.push_back(r);
        r = {};
        r.on = "corner:tl";
        r.action = openAction(L"\"C:\\Tools\\x.exe\"");
        rules.push_back(r);
        r = {};
        r.on = "edge:right";
        r.action = typeAction(L"你好\nworld");
        rules.push_back(r);
        r = {};
        r.on = "DU";
        r.selection = true; // does nothing: keeps the plain one off while words are selected
        rules.push_back(r);
        r = {};
        r.on = "wheel:up";
        r.apps = {L"code.exe"};
        r.action = keysAction(L"Ctrl+PageUp");
        rules.push_back(r);
        const auto read = parseRules(rulesJson(rules));
        QVERIFY(read.has_value());
        QVERIFY(*read == rules);
        QCOMPARE((*read)[2].action.target, std::wstring(L"C:\\Tools\\x.exe"));

        // What does not read is left out; the same case twice: the later
        // one; a name not known is kept, as not understood; conditions only
        // where they mean something.
        const auto messy = parseRules(R"({"version":2,"rules":[{"on":"X","do":"copy"},{"on":"DD","do":"copy"},
            {"on":"L","do":"back"},{"on":"L","do":"forward"},{"on":"R","do":"fly"},
            {"on":"corner:tl","where":"br","selection":true,"apps":["a"],"do":"lock"},
            {"on":"U","apps":["A","a.exe","C:/x/B.EXE"],"do":"top"},7]})");
        QVERIFY(messy.has_value());
        QCOMPARE(messy->size(), std::size_t(4));
        QCOMPARE((*messy)[0].action.builtin, Builtin::Forward);
        QCOMPARE((*messy)[1].action.kind, Action::Kind::Invalid);
        QCOMPARE((*messy)[1].action.text, std::wstring(L"fly"));
        QCOMPARE((*messy)[2].where, Zone::Anywhere);
        QVERIFY(!(*messy)[2].selection && (*messy)[2].apps.empty());
        QCOMPARE((*messy)[3].apps, (std::vector<std::wstring> {L"a.exe", L"b.exe"}));
        QVERIFY(parseRules(rulesJson(*messy)).value() == *messy);

        QVERIFY(!parseRules("").has_value());
        QVERIFY(!parseRules("[1,2]").has_value());
        QVERIFY(!parseRules(R"({"rules":3})").has_value());
        QVERIFY(parseRules(R"({"rules":[]})").value().empty());
    }

    void whichRuleHolds()
    {
        std::vector<Rule> rules = defaultRules();
        Rule corner;
        corner.on = "cw";
        corner.where = Zone::BottomRight;
        corner.action = builtinAction(Builtin::Shutdown);
        rules.push_back(corner);
        Rule anywhere;
        anywhere.on = "cw";
        anywhere.action = builtinAction(Builtin::Refresh);
        rules.push_back(anywhere);
        Rule photoshop;
        photoshop.on = "D";
        photoshop.apps = {L"photoshop.exe"};
        photoshop.action = keysAction(L"Ctrl+Z");
        rules.push_back(photoshop);
        Rule off;
        off.on = "L";
        off.apps = {L"game.exe"};
        rules.push_back(off);

        const Context plain;
        QCOMPARE(match(rules, "D", plain)->action.builtin, Builtin::Bottom);
        Context selected;
        selected.selection = true;
        QCOMPARE(match(rules, "D", selected)->action.builtin, Builtin::Copy);
        QCOMPARE(match(rules, "U", selected)->action.builtin, Builtin::WebSearch);
        QCOMPARE(match(rules, "L", selected)->action.builtin, Builtin::Back); // none of its own: as ever
        selected.program = L"photoshop.exe";
        QCOMPARE(match(rules, "D", selected)->action.kind, Action::Kind::Keys); // the program's over the selection's

        Context inCorner;
        inCorner.zone = Zone::BottomRight;
        QCOMPARE(match(rules, "cw", inCorner)->action.builtin, Builtin::Shutdown);
        inCorner.zone = Zone::TopRight;
        QCOMPARE(match(rules, "cw", inCorner)->action.builtin, Builtin::Refresh);
        QCOMPARE(match(rules, "cw", plain)->action.builtin, Builtin::Refresh);

        Context game;
        game.program = L"game.exe";
        QCOMPARE(match(rules, "L", game)->action.kind, Action::Kind::Nothing); // kept off there
        QVERIFY(match(rules, "LR", plain) == nullptr);
        QCOMPARE(match(rules, "wheel:down", plain)->action.builtin, Builtin::NextTab);

        QVERIFY(selectionMatters(rules, "", L"notepad.exe"));
        QVERIFY(selectionMatters(rules, "D", L"notepad.exe"));
        QVERIFY(!selectionMatters(rules, "L", L"notepad.exe"));
        QVERIFY(!selectionMatters(rules, "DR", L"notepad.exe"));
        QVERIFY(anyFor(rules, TriggerKind::Wheel));
        QVERIFY(!anyFor(rules, TriggerKind::Corner));
        QVERIFY(!anyFor(rules, TriggerKind::Edge));

        QCOMPARE(triggerKind("corner:br"), TriggerKind::Corner);
        QCOMPARE(triggerKind("edge:left"), TriggerKind::Edge);
        QCOMPARE(triggerKind("wheel:up"), TriggerKind::Wheel);
        QCOMPARE(triggerKind("ccw"), TriggerKind::Gesture);
        QCOMPARE(triggerKind("LRLRLRL"), TriggerKind::Unknown);
        QCOMPARE(triggerTitle("corner:br", true), std::wstring(L"右下角"));
        QCOMPARE(triggerTitle("edge:top", false), std::wstring(L"Top edge"));
        QCOMPARE(triggerTitle("DR", true), std::wstring(L"↓→"));
    }

    void shortcuts()
    {
        // As the recorder writes them, as written by hand, and those that would get in the way of typing.
        QCOMPARE(keyTrigger(L"Ctrl+Alt+T"), std::string("key:Ctrl+Alt+T"));
        QCOMPARE(keyTrigger(L" alt + ctrl+t"), std::string("key:Ctrl+Alt+T"));
        QCOMPARE(keyTrigger(L"Shift+Win+space"), std::string("key:Win+Shift+Space"));
        QCOMPARE(keyTrigger(L"F8"), std::string("key:F8"));
        QCOMPARE(keyTrigger(L"Ctrl+/"), std::string("key:Ctrl+/"));
        QCOMPARE(keyTrigger(L"Ctrl+PgDown"), keyTrigger(L"Ctrl+PgDn"));
        QVERIFY(keyTrigger(L"T").empty());
        QVERIFY(keyTrigger(L"Shift+T").empty());
        QVERIFY(keyTrigger(L"Ctrl+Alt").empty());
        QVERIFY(keyTrigger(L"Ctrl+Nope").empty());
        QVERIFY(keyTrigger(L"").empty());

        QCOMPARE(triggerKind("key:Ctrl+Alt+T"), TriggerKind::Key);
        QCOMPARE(triggerKind("key:ctrl+alt+t"), TriggerKind::Unknown); // only as kept
        QCOMPARE(triggerKind("key:T"), TriggerKind::Unknown);
        QCOMPARE(triggerTitle("key:Ctrl+Alt+T", true), std::wstring(L"Ctrl+Alt+T"));
        unsigned modifiers = 0;
        unsigned vk = 0;
        QVERIFY(hotkeyOf("key:Win+Shift+Space", &modifiers, &vk));
        QCOMPARE(modifiers, unsigned(MOD_WIN | MOD_SHIFT));
        QCOMPARE(vk, unsigned(VK_SPACE));
        QVERIFY(hotkeyOf("key:F8", &modifiers, &vk));
        QCOMPARE(modifiers, 0u);
        QCOMPARE(vk, unsigned(VK_F8));
        QVERIFY(hotkeyOf(keyTrigger(L"Ctrl+PgDown"), &modifiers, &vk));
        QCOMPARE(modifiers, unsigned(MOD_CONTROL));
        QCOMPARE(vk, unsigned(VK_NEXT));
        QVERIFY(!hotkeyOf("DR", &modifiers, &vk));

        // Kept as JSON, the hand-written spelling read as kept; for words selected or not, per program.
        const auto read = parseRules(R"({"version":2,"rules":[{"on":"key:alt+ctrl+t","selection":true,"where":"br","do":"translate"},
            {"on":"key:Ctrl+Alt+T","do":"websearch"},{"on":"key:F9","apps":["code"],"keys":"Ctrl+S"},{"on":"key:Q","do":"copy"}]})");
        QVERIFY(read.has_value());
        QCOMPARE(read->size(), std::size_t(3));
        QCOMPARE((*read)[0].on, std::string("key:Ctrl+Alt+T"));
        QVERIFY((*read)[0].selection);
        QCOMPARE((*read)[0].where, Zone::Anywhere);
        QVERIFY(!(*read)[1].selection);
        QCOMPARE((*read)[2].apps, std::vector<std::wstring> {L"code.exe"});
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);

        // Words selected: the rule for them; none: the plain one; a gesture is never asked about words for a shortcut's rule.
        std::vector<Rule> rules = *read;
        Context selected;
        selected.selection = true;
        QCOMPARE(match(rules, "key:Ctrl+Alt+T", selected)->action.builtin, Builtin::Translate);
        QCOMPARE(match(rules, "key:Ctrl+Alt+T", Context {})->action.builtin, Builtin::WebSearch);
        Context code;
        code.program = L"code.exe";
        QCOMPARE(match(rules, "key:F9", code)->action.kind, Action::Kind::Keys);
        QVERIFY(match(rules, "key:F9", Context {}) == nullptr);
        QVERIFY(!selectionMatters({rules[0]}, "", L"notepad.exe"));
        QVERIFY(anyFor(rules, TriggerKind::Key));
        QVERIFY(!anyFor(defaultRules(), TriggerKind::Key));
    }

    void oldSettingsRead()
    {
        std::vector<std::pair<std::string, std::wstring>> written;
        for (const Slot& s : legacySlots())
            written.emplace_back(s.key, s.fallback);
        QVERIFY(!migrate(written, L"").has_value()); // as they came: nothing to keep
        QVERIFY(!migrate({}, L"").has_value());

        written[0].second = L"Ctrl+Z"; // left
        written[5].second = L""; // downLeft: off
        const auto rules = migrate(written, L"↑← = Ctrl+Shift+T; DR = 刷新");
        QVERIFY(rules.has_value());
        QCOMPARE(match(*rules, "L", {})->action.keys, (std::vector<std::uint16_t> {VK_CONTROL, 'Z'}));
        QVERIFY(match(*rules, "DL", {}) == nullptr);
        QCOMPARE(match(*rules, "UL", {})->action.kind, Action::Kind::Keys);
        QCOMPARE(match(*rules, "DR", {})->action.builtin, Builtin::Refresh);
        Context selected;
        selected.selection = true;
        QCOMPARE(match(*rules, "D", selected)->action.builtin, Builtin::Copy); // the new ones come too
    }

    void cornersPushedInto()
    {
        Screen screen;
        screen.bounds = {0, 0, 1920, 1080};
        screen.hardLeft = screen.hardTop = screen.hardRight = screen.hardBottom = true;
        CornerWatch w;
        QVERIFY(w.move(0, 0, screen, 0));
        QVERIFY(w.due(100).empty());
        QCOMPARE(w.due(160), std::string_view("corner:tl"));
        QVERIFY(w.due(400).empty()); // once
        QVERIFY(!w.move(1, 1, screen, 500)); // still there: done already
        QVERIFY(!w.move(30, 30, screen, 600)); // not far enough away yet
        QVERIFY(w.due(800).empty());
        QVERIFY(!w.move(0, 0, screen, 900));
        QVERIFY(!w.move(100, 100, screen, 1000)); // away: again next time
        QVERIFY(w.move(0, 1, screen, 1100));
        QCOMPARE(w.due(1300), std::string_view("corner:tl"));

        // Gone before its time: nothing.
        QVERIFY(w.move(1919, 1079, screen, 2000));
        QVERIFY(!w.move(1800, 1000, screen, 2050));
        QVERIFY(w.due(2300).empty());
        QVERIFY(w.move(1918, 1078, screen, 2400));
        QCOMPARE(w.due(2600), std::string_view("corner:br"));

        // A side that goes on to another screen has no corner.
        CornerWatch other;
        screen.hardRight = false;
        QVERIFY(!other.move(1919, 0, screen, 0));
        QVERIFY(other.due(500).empty());
        QVERIFY(other.move(0, 1079, screen, 600));
        QCOMPARE(other.due(800), std::string_view("corner:bl"));

        QCOMPARE(zoneAt(10, 10, {0, 0, 1920, 1080}), Zone::TopLeft);
        QCOMPARE(zoneAt(1900, 1070, {0, 0, 1920, 1080}), Zone::BottomRight);
        QCOMPARE(zoneAt(1900, 500, {0, 0, 1920, 1080}), Zone::Anywhere);
        QCOMPARE(zoneAt(3500, 100, {1920, 0, 3840, 1080}), Zone::TopRight);
    }

    // GitHub #651: how long the pointer must stay is the setting's.
    void cornerWaitsForItsDelay()
    {
        Screen screen;
        screen.bounds = {0, 0, 1920, 1080};
        screen.hardLeft = screen.hardTop = screen.hardRight = screen.hardBottom = true;
        CornerWatch w;
        QVERIFY(w.move(1919, 0, screen, 1000));
        QVERIFY(w.due(1400, 500).empty()); // 400 ms in: not yet
        QVERIFY(w.due(1499, 500).empty());
        QCOMPARE(w.due(1500, 500), std::string_view("corner:tr"));
        QVERIFY(w.due(1600, 500).empty()); // once

        // Slipped through and out again before the time: nothing, and the clock starts anew.
        QVERIFY(w.move(1900, 500, screen, 2000) == false); // away from where it was: ready again
        QVERIFY(w.move(1919, 0, screen, 3000));
        QVERIFY(!w.move(1800, 100, screen, 3300));
        QVERIFY(w.due(3600, 500).empty());
        QVERIFY(w.move(1919, 1, screen, 4000));
        QVERIFY(w.due(4300, 500).empty());
        QCOMPARE(w.due(4500, 500), std::string_view("corner:tr"));

        // The default is the one it had.
        QCOMPARE(CornerWatch::kDwellMs, 150);
        CornerWatch fast;
        QVERIFY(fast.move(0, 0, screen, 0));
        QCOMPARE(fast.due(150), std::string_view("corner:tl"));

        QCOMPARE(clampCornerDwell(0), kMinCornerDwellMs);
        QCOMPARE(clampCornerDwell(-5), kMinCornerDwellMs);
        QCOMPARE(clampCornerDwell(300), 300);
        QCOMPARE(clampCornerDwell(100000), kMaxCornerDwellMs);
        QCOMPARE(Settings {}.cornerDwellMs, kDefaultCornerDwellMs);
        QVERIFY(!Settings {}.cornersInExcluded); // as it was: the programs left alone have no corners either
    }

    void edgesRubbed()
    {
        Screen screen;
        screen.bounds = {0, 0, 1920, 1080};
        screen.hardLeft = screen.hardTop = screen.hardRight = screen.hardBottom = true;
        const auto rub = [&](RubWatch& w, bool alongTop, int at, std::initializer_list<int> path, std::int64_t start, int stepMs) {
            std::string_view got;
            std::int64_t t = start;
            for (const int p : path) {
                const std::string_view e = alongTop ? w.move(p, at, screen, t) : w.move(at, p, screen, t);
                if (!e.empty())
                    got = e;
                t += stepMs;
            }
            return got;
        };
        const std::initializer_list<int> upAndDown {400, 440, 480, 440, 400, 440, 480, 440, 400};
        RubWatch w;
        QCOMPARE(rub(w, false, 0, upAndDown, 0, 60), std::string_view("edge:left")); // three turns
        QVERIFY(rub(w, false, 0, upAndDown, 600, 60).empty()); // right after: quiet
        QVERIFY(rub(w, false, 1, upAndDown, 5000, 400).empty()); // slowly: the turns too far apart

        RubWatch shortLegs;
        QVERIFY(rub(shortLegs, false, 0, {400, 410, 420, 410, 400, 410, 420, 410, 400}, 0, 50).empty());

        RubWatch off; // off the edge between: starts over
        QVERIFY(rub(off, false, 0, {400, 440, 480, 440, 400}, 0, 60).empty());
        QVERIFY(off.move(40, 400, screen, 400).empty());
        QVERIFY(rub(off, false, 0, {440, 480, 440}, 460, 60).empty());

        RubWatch top;
        QCOMPARE(rub(top, true, 1, {900, 940, 980, 940, 900, 940, 980, 940, 900}, 0, 50), std::string_view("edge:top"));

        screen.hardLeft = false; // goes on to another screen: no edge
        RubWatch soft;
        QVERIFY(rub(soft, false, 0, upAndDown, 0, 60).empty());
    }

    // GitHub #570: the wheel turned with the pointer pushed against a side of the screen.
    void wheelAtAnEdge()
    {
        // The triggers: kEdges' order, up then down; told from the edge rubbed and the wheel with a button held.
        QCOMPARE(edgeWheelTrigger(0, true), std::string_view("edgewheel:top:up"));
        QCOMPARE(edgeWheelTrigger(2, false), std::string_view("edgewheel:left:down"));
        QCOMPARE(edgeWheelTrigger(3, true), std::string_view("edgewheel:right:up"));
        for (int edge = 0; edge < 4; ++edge) {
            for (const bool up : {true, false}) {
                const std::string_view on = edgeWheelTrigger(edge, up);
                QCOMPARE(triggerKind(on), TriggerKind::EdgeWheel);
                QVERIFY(parseEdgeWheelTrigger(on) == (ParsedEdgeWheel {edge, up}));
                QVERIFY(!parseWheelTrigger(on).has_value());
                QVERIFY(!parseGestureTrigger(on).has_value());
            }
        }
        QVERIFY(!parseEdgeWheelTrigger("edge:left").has_value());
        QVERIFY(!parseEdgeWheelTrigger("wheel:up").has_value());
        QCOMPARE(triggerKind("edgewheel:left"), TriggerKind::Unknown);
        QCOMPARE(triggerKind("edgewheel:middle:up"), TriggerKind::Unknown);
        QCOMPARE(triggerTitle("edgewheel:left:up", true), std::wstring(L"贴着左边向上滚"));
        QCOMPARE(triggerTitle("edgewheel:bottom:down", false), std::wstring(L"Bottom edge + wheel down"));

        // Kept as JSON; one rule a trigger, whatever the program (apps, where and selection are not theirs).
        const auto read = parseRules(R"({"version":2,"rules":[{"on":"edgewheel:left:up","do":"volumeup"},
            {"on":"edgewheel:left:down","do":"volumedown","apps":["code"],"selection":true,"where":"br"},
            {"on":"edgewheel:right:up","do":"brightnessup"},{"on":"edgewheel:right:down","do":"brightnessdown"},
            {"on":"edgewheel:top:up","do":"prevtab","name":"上一个"},{"on":"edgewheel:nowhere:up","do":"copy"}]})");
        QVERIFY(read.has_value());
        QCOMPARE(read->size(), std::size_t(5));
        QVERIFY((*read)[1].apps.empty() && !(*read)[1].selection && (*read)[1].where == Zone::Anywhere);
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);
        QCOMPARE(match(*read, "edgewheel:left:up", Context {})->action.builtin, Builtin::VolumeUp);
        Context game;
        game.program = L"game.exe";
        QCOMPARE(match(*read, "edgewheel:left:down", game)->action.builtin, Builtin::VolumeDown);
        QCOMPARE(match(*read, "edgewheel:right:up", Context {})->action.builtin, Builtin::BrightnessUp);
        QCOMPARE(match(*read, "edgewheel:right:down", Context {})->action.builtin, Builtin::BrightnessDown);
        QCOMPARE(ruleTitle(*match(*read, "edgewheel:top:up", Context {}), true), std::wstring(L"上一个"));
        QVERIFY(match(*read, "edgewheel:top:down", Context {}) == nullptr);
        QVERIFY(match(*read, "edge:left", Context {}) == nullptr);
        QVERIFY(match(*read, "wheel:up", Context {}) == nullptr);
        QVERIFY(anyFor(*read, TriggerKind::EdgeWheel));
        QVERIFY(!anyFor(*read, TriggerKind::Edge) && !anyFor(*read, TriggerKind::Wheel));
        QVERIFY(!anyFor(defaultRules(), TriggerKind::EdgeWheel)); // none set as it comes
        QCOMPARE(actionTitle(builtinAction(Builtin::BrightnessUp), true), std::wstring(L"亮度加"));
        QCOMPARE(parseAction(L"brightnessdown").builtin, Builtin::BrightnessDown);

        // Against a side: on its last two pixels, where a pointer pushed there stops.
        Screen screen;
        screen.bounds = {0, 0, 1920, 1080};
        screen.hardLeft = screen.hardTop = screen.hardRight = screen.hardBottom = true;
        QCOMPARE(edgeTouched(960, 0, screen), 0);
        QCOMPARE(edgeTouched(960, 1, screen), 0);
        QCOMPARE(edgeTouched(960, 2, screen), -1);
        QCOMPARE(edgeTouched(960, 1079, screen), 1);
        QCOMPARE(edgeTouched(0, 500, screen), 2);
        QCOMPARE(edgeTouched(1, 500, screen), 2);
        QCOMPARE(edgeTouched(2, 500, screen), -1); // a scroll bar's, a window frame's
        QCOMPARE(edgeTouched(1919, 500, screen), 3);
        QCOMPARE(edgeTouched(1917, 500, screen), -1);
        QCOMPARE(edgeTouched(960, 540, screen), -1);
        QCOMPARE(edgeTouched(0, 0, screen), -1); // a corner is the corner's
        QCOMPARE(edgeTouched(1919, 1079, screen), -1);
        screen.hardRight = false; // goes on to another screen: no edge there
        QCOMPARE(edgeTouched(1919, 500, screen), -1);
        QCOMPARE(edgeTouched(1919, 0, screen), 0); // and the top's own is no corner then
        const Screen second {.bounds = {1920, -200, 4480, 1240}, .hardTop = true, .hardRight = true, .hardBottom = true};
        QCOMPARE(edgeTouched(4479, 300, second), 3);
        QCOMPARE(edgeTouched(3000, -200, second), 0);
        QCOMPARE(edgeTouched(1920, 300, second), -1);

        // The mark on the side touched: a bar on its last pixels, centred on the pointer along it, kept within the screen.
        Screen full;
        full.bounds = {0, 0, 1920, 1080};
        const auto same = [](const Rect& a, const Rect& b) {
            return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
        };
        QVERIFY(same(edgeMarkRect(0, 960, 0, full), Rect {912, 0, 1008, 3}));
        QVERIFY(same(edgeMarkRect(1, 960, 1079, full), Rect {912, 1077, 1008, 1080}));
        QVERIFY(same(edgeMarkRect(2, 0, 500, full), Rect {0, 452, 3, 548}));
        QVERIFY(same(edgeMarkRect(3, 1919, 500, full), Rect {1917, 452, 1920, 548}));
        QVERIFY(same(edgeMarkRect(2, 0, 10, full), Rect {0, 0, 3, 96})); // near a corner: not past the screen's end
        QVERIFY(same(edgeMarkRect(2, 0, 1075, full), Rect {0, 984, 3, 1080}));
        Screen scaled; // a second screen to the right, at 150%: its own pixels
        scaled.bounds = {1920, -200, 4480, 1400};
        scaled.scale = 1.5;
        QVERIFY(same(edgeMarkRect(3, 4479, 600, scaled), Rect {4475, 528, 4480, 672}));
        QVERIFY(same(edgeMarkRect(0, 3000, -200, scaled), Rect {2928, -200, 3072, -195}));
        Screen small; // shorter than the bar is long: all of the side
        small.bounds = {0, 0, 80, 60};
        QVERIFY(same(edgeMarkRect(2, 0, 30, small), Rect {0, 0, 3, 60}));

        // Notches: a mouse's whole ones, a touchpad's parts added up; the other way or another side starts again.
        WheelNotches n;
        QCOMPARE(n.add(120, 2), 1);
        QCOMPARE(n.add(-120, 2), -1);
        QCOMPARE(n.add(360, 2), 3);
        QCOMPARE(n.add(40, 2), 0);
        QCOMPARE(n.add(40, 2), 0);
        QCOMPARE(n.add(40, 2), 1);
        QCOMPARE(n.add(100, 2), 0);
        QCOMPARE(n.add(-100, 2), 0); // turned back: the 100 up are forgotten
        QCOMPARE(n.add(-30, 2), -1);
        QCOMPARE(n.add(-110, 2), -1); // 10 + 110
        QCOMPARE(n.add(100, 3), 0);
        QCOMPARE(n.add(100, 2), 0); // another side: again from nothing
        n.reset();
        QCOMPARE(n.add(60, 2), 0);
        QCOMPARE(n.add(60, 2), 1);
    }

    void defaultsRead()
    {
        for (const Slot& entry : legacySlots()) {
            const Action a = parseAction(entry.fallback);
            QCOMPARE(a.kind, Action::Kind::Builtin);
            QCOMPARE(parseDirections(std::wstring(entry.directions, entry.directions + std::strlen(entry.directions))), std::string(entry.directions));
        }
    }

    void shortcutMaskPolicy()
    {
        const auto check = [](std::string_view trigger, bool expected) {
            unsigned mods = 0;
            unsigned vk = 0;
            QVERIFY2(hotkeyOf(trigger, &mods, &vk), trigger.data());
            QCOMPARE(shortcutNeedsMask(mods), expected);
        };
        // Alt, Win and Shift chords need a mask key so releasing the modifier does not
        // focus Chrome/Edge's menu button, activate a menu bar, open Start, or toggle IME.
        check("key:Alt+D", true);
        check("key:Ctrl+Alt+T", true);
        check("key:Win+T", true);
        check("key:Ctrl+Shift+T", true);
        // Plain Ctrl chords and standalone function keys do not trigger menu/Start/IME on release.
        check("key:Ctrl+T", false);
        check("key:F8", false);
    }

    void triggerButtonsParsedAndFormatted()
    {
        QCOMPARE(parseTriggerButtons(""), (std::vector<MouseButton> {MouseButton::Right}));
        QCOMPARE(parseTriggerButtons("left, bogus"), (std::vector<MouseButton> {MouseButton::Right}));
        QCOMPARE(parseTriggerButtons("x2, right; middle x1, right"),
            (std::vector<MouseButton> {MouseButton::Right, MouseButton::Middle, MouseButton::X1, MouseButton::X2}));
        QCOMPARE(parseTriggerButtons("X1"), (std::vector<MouseButton> {MouseButton::X1}));
        QCOMPARE(formatTriggerButtons({MouseButton::X2, MouseButton::Middle}), std::string("middle,x2"));
        QCOMPARE(formatTriggerButtons({}), std::string("right"));
        QVERIFY(hasTriggerButton({MouseButton::Right, MouseButton::X1}, MouseButton::X1));
        QVERIFY(!hasTriggerButton({MouseButton::Right, MouseButton::X1}, MouseButton::Middle));
        QVERIFY(!hasTriggerButton({MouseButton::Right, MouseButton::X1}, MouseButton::Left));
    }

    void multiButtonGrammarAndBadges()
    {
        auto p = parseGestureTrigger("DR");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::Any, "DR", MouseButton::Any}));

        p = parseGestureTrigger("m:DR");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::Middle, "DR", MouseButton::Any}));

        p = parseGestureTrigger("x1:cw");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::X1, "cw", MouseButton::Any}));

        p = parseGestureTrigger("D+l");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::Any, "D", MouseButton::Left}));

        p = parseGestureTrigger("r:D+l");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::Right, "D", MouseButton::Left}));

        p = parseGestureTrigger("+l");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::Any, "", MouseButton::Left}));

        p = parseGestureTrigger("r:+l");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::Right, "", MouseButton::Left}));

        p = parseGestureTrigger("x1:+r");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::X1, "", MouseButton::Right}));

        p = parseGestureTrigger("x2:UDLRLR+m");
        QVERIFY(p.has_value());
        QCOMPARE(*p, (ParsedGesture {MouseButton::X2, "UDLRLR", MouseButton::Middle}));

        // Invalid triggers rejected cleanly.
        QVERIFY(!parseGestureTrigger("").has_value());
        QVERIFY(!parseGestureTrigger("r:").has_value());
        QVERIFY(!parseGestureTrigger("l:D").has_value()); // left is never a hold-back trigger
        QVERIFY(!parseGestureTrigger("r:+r").has_value()); // self-chord
        QVERIFY(!parseGestureTrigger("m:D+m").has_value()); // self-chord
        QVERIFY(!parseGestureTrigger("r:D+l+m").has_value());
        QVERIFY(!parseGestureTrigger("r:m:D").has_value());
        QVERIFY(!parseGestureTrigger("r:UDLRLRL+l").has_value()); // > 6 directions
        QVERIFY(!parseGestureTrigger("corner:tl").has_value());
        QVERIFY(!parseGestureTrigger("wheel:up").has_value());
        QVERIFY(!parseGestureTrigger("r:wheel:up").has_value());

        QCOMPARE(formatGestureTrigger(MouseButton::Right, "D", MouseButton::Left), std::string("r:D+l"));
        QCOMPARE(formatGestureTrigger(MouseButton::Any, "", MouseButton::Left), std::string("+l"));
        QCOMPARE(formatGestureTrigger(MouseButton::Right, "", MouseButton::Right), std::string());
        QCOMPARE(formatGestureTrigger(MouseButton::Left, "D", MouseButton::Any), std::string());

        // Wheel triggers (universal + button-specific).
        QCOMPARE(parseWheelTrigger("wheel:up"), std::optional<ParsedWheel>(ParsedWheel {MouseButton::Any, true}));
        QCOMPARE(parseWheelTrigger("m:wheel:down"), std::optional<ParsedWheel>(ParsedWheel {MouseButton::Middle, false}));
        QCOMPARE(parseWheelTrigger("x1:wheel:up"), std::optional<ParsedWheel>(ParsedWheel {MouseButton::X1, true}));
        QVERIFY(!parseWheelTrigger("l:wheel:up").has_value());
        QCOMPARE(triggerKind("m:wheel:down"), TriggerKind::Wheel);
        QCOMPARE(triggerKind("r:D+l"), TriggerKind::Gesture);
        QCOMPARE(triggerKind("r:+l"), TriggerKind::Gesture);
        QCOMPARE(triggerKind("r:+r"), TriggerKind::Unknown);

        // Badges & titles.
        QCOMPARE(gestureBadge("DR", true), std::wstring(L"↓→"));
        QCOMPARE(gestureBadge("D+l", true), std::wstring(L"↓+左"));
        QCOMPARE(gestureBadge("D+l", false), std::wstring(L"↓+L"));
        QCOMPARE(gestureBadge("r:+l", true), std::wstring(L"右+左"));
        QCOMPARE(gestureBadge("r:+l", false), std::wstring(L"R+L"));
        QCOMPARE(gestureBadge("x1:U", true), std::wstring(L"侧1 ↑"));
        QCOMPARE(gestureBadge("x1:U", false), std::wstring(L"X1 ↑"));
        QCOMPARE(gestureBadge("r:D+l", true), std::wstring(L"右 ↓+左"));
        QCOMPARE(triggerTitle("m:wheel:down", true), std::wstring(L"按住中键向下滚"));
        QCOMPARE(triggerTitle("m:wheel:down", false), std::wstring(L"Middle button + wheel down"));

        // JSON persistence round-trip & invalid filtering.
        const auto parsed = parseRules(R"({"version":2,"rules":[
            {"on":"D+l","do":"reopentab"},
            {"on":"r:+l","do":"closetab"},
            {"on":"x1:U","do":"newtab"},
            {"on":"x1:+r","do":"back"},
            {"on":"m:wheel:up","do":"volumeup"},
            {"on":"r:+r","do":"copy"},
            {"on":"l:D","do":"copy"}]})");
        QVERIFY(parsed.has_value());
        QCOMPARE(parsed->size(), std::size_t(5));
        QVERIFY(parseRules(rulesJson(*parsed)).value() == *parsed);
    }

    void multiButtonSpecificityAndChordMatches()
    {
        std::vector<Rule> rules = defaultRules();
        Rule x1Down;
        x1Down.on = "x1:D";
        x1Down.action = builtinAction(Builtin::NewTab);
        rules.push_back(x1Down);

        Rule psDown;
        psDown.on = "D";
        psDown.apps = {L"photoshop.exe"};
        psDown.action = keysAction(L"Ctrl+Z");
        rules.push_back(psDown);

        Rule psX1Down;
        psX1Down.on = "x1:D";
        psX1Down.apps = {L"photoshop.exe"};
        psX1Down.action = keysAction(L"Ctrl+Shift+Z");
        rules.push_back(psX1Down);

        Rule rightRocker;
        rightRocker.on = "r:+l";
        rightRocker.action = builtinAction(Builtin::CloseTab);
        rules.push_back(rightRocker);

        Rule gameNoRocker;
        gameNoRocker.on = "r:+l";
        gameNoRocker.apps = {L"game.exe"};
        rules.push_back(gameNoRocker); // Nothing override

        Rule selChord;
        selChord.on = "r:+m";
        selChord.selection = true;
        selChord.action = builtinAction(Builtin::Translate);
        rules.push_back(selChord);

        Rule anyRightChord;
        anyRightChord.on = "+r";
        anyRightChord.action = builtinAction(Builtin::Forward);
        rules.push_back(anyRightChord);

        Rule brRocker;
        brRocker.on = "x1:+l";
        brRocker.where = Zone::BottomRight;
        brRocker.action = builtinAction(Builtin::Shutdown);
        rules.push_back(brRocker);

        // Specificity: apps+button (12) > apps (8) > button (4) > selection (2) > zone (1) > plain (0).
        Context ctx;
        ctx.button = MouseButton::Right;
        QCOMPARE(match(rules, "D", ctx)->action.builtin, Builtin::Bottom);
        ctx.button = MouseButton::X1;
        QCOMPARE(match(rules, "D", ctx)->action.builtin, Builtin::NewTab);
        ctx.selection = true;
        QCOMPARE(match(rules, "D", ctx)->action.builtin, Builtin::NewTab); // x1:D (4) beats global selection D (2)
        ctx.program = L"photoshop.exe";
        QCOMPARE(match(rules, "D", ctx)->action.text, std::wstring(L"Ctrl+Shift+Z")); // apps+button (12)
        ctx.button = MouseButton::Middle;
        QCOMPARE(match(rules, "D", ctx)->action.text, std::wstring(L"Ctrl+Z")); // apps (8)

        // Self-chord safety: "+r" must NOT match when active trigger is Right, MUST match for Middle/X1.
        Context rightCtx;
        rightCtx.button = MouseButton::Right;
        QVERIFY(match(rules, "+r", rightCtx) == nullptr);
        Context midCtx;
        midCtx.button = MouseButton::Middle;
        QCOMPARE(match(rules, "+r", midCtx)->action.builtin, Builtin::Forward);

        // chordMatches checks plain + selection candidates, respects Nothing app overrides and zones.
        QVERIFY(chordMatches(rules, "", MouseButton::Left, rightCtx));
        Context x1Ctx;
        x1Ctx.button = MouseButton::X1;
        QVERIFY(!chordMatches(rules, "", MouseButton::Left, x1Ctx)); // brRocker requires BottomRight
        x1Ctx.zone = Zone::BottomRight;
        QVERIFY(chordMatches(rules, "", MouseButton::Left, x1Ctx));

        // Selection-only chord still matches on hook thread (before selection is fetched).
        QVERIFY(chordMatches(rules, "", MouseButton::Middle, rightCtx));

        // App-level Nothing override disables chord matching in that app.
        Context gameRight = rightCtx;
        gameRight.program = L"game.exe";
        QVERIFY(!chordMatches(rules, "", MouseButton::Left, gameRight));

        // selectionMatters honors button scoping.
        QVERIFY(selectionMatters({selChord}, "", L"notepad.exe", MouseButton::Right));
        QVERIFY(!selectionMatters({selChord}, "", L"notepad.exe", MouseButton::X1));
    }

    // #472: Ctrl, Alt, Shift held with the button make gestures of their own.
    void keysHeldMakeGesturesOfTheirOwn()
    {
        // The keys as kept, read and titled.
        QCOMPARE(modifiersId(kModShift), std::string("shift"));
        QCOMPARE(modifiersId(kModShift | kModCtrl | kModAlt), std::string("ctrl+alt+shift"));
        QCOMPARE(modifiersId(0), std::string());
        QCOMPARE(parseModifiers("Shift+CTRL"), std::optional<Modifiers>(Modifiers(kModCtrl | kModShift)));
        QVERIFY(!parseModifiers("shift+shift").has_value());
        QVERIFY(!parseModifiers("win").has_value());
        QVERIFY(!parseModifiers("ctrl+").has_value());
        QVERIFY(!parseModifiers("").has_value());
        QCOMPARE(modifiersTitle(kModCtrl | kModShift), std::wstring(L"Ctrl+Shift"));

        // The grammar: keys first, then the button, then the stroke and the chord.
        QCOMPARE(parseGestureTrigger("shift:DR"), std::optional<ParsedGesture>(ParsedGesture {MouseButton::Any, "DR", MouseButton::Any, kModShift}));
        QCOMPARE(parseGestureTrigger("ctrl+alt:x1:U"), std::optional<ParsedGesture>(ParsedGesture {MouseButton::X1, "U", MouseButton::Any, Modifiers(kModCtrl | kModAlt)}));
        QCOMPARE(parseGestureTrigger("shift:r:+l"), std::optional<ParsedGesture>(ParsedGesture {MouseButton::Right, "", MouseButton::Left, kModShift}));
        QCOMPARE(parseGestureTrigger("alt:D+l"), std::optional<ParsedGesture>(ParsedGesture {MouseButton::Any, "D", MouseButton::Left, kModAlt}));
        QCOMPARE(parseGestureTrigger("Shift:cw")->modifiers, kModShift); // by hand, any case
        QVERIFY(!parseGestureTrigger("r:shift:DR").has_value()); // the keys come first
        QVERIFY(!parseGestureTrigger("win:DR").has_value());
        QVERIFY(!parseGestureTrigger("shift:").has_value());
        QVERIFY(!parseGestureTrigger("shift:l:D").has_value());
        QVERIFY(!parseGestureTrigger("shift:r:m:D").has_value());
        QVERIFY(!parseGestureTrigger("shift:wheel:up").has_value());
        // Modifier + wheel triggers (GitHub #769): single and combined Ctrl/Shift/Alt.
        QCOMPARE(parseWheelTrigger("shift:wheel:up"),
            std::optional<ParsedWheel>(ParsedWheel {MouseButton::Any, true, kModShift}));
        QCOMPARE(parseWheelTrigger("ctrl+shift:wheel:down"),
            std::optional<ParsedWheel>(ParsedWheel {MouseButton::Any, false, kModCtrl | kModShift}));
        QCOMPARE(parseWheelTrigger("Shift+Ctrl:r:wheel:up"),
            std::optional<ParsedWheel>(ParsedWheel {MouseButton::Right, true, kModCtrl | kModShift}));
        QVERIFY(!parseWheelTrigger("r:ctrl:wheel:up").has_value()); // modifiers come before button
        QVERIFY(!parseWheelTrigger("win:wheel:up").has_value());
        QCOMPARE(formatWheelTrigger(MouseButton::Any, true, kModCtrl | kModShift), std::string("ctrl+shift:wheel:up"));
        QCOMPARE(formatWheelTrigger(MouseButton::Right, false, kModAlt), std::string("alt:r:wheel:down"));
        QCOMPARE(triggerKind("shift:wheel:up"), TriggerKind::Wheel);
        QCOMPARE(triggerTitle("ctrl+shift:wheel:up", true), std::wstring(L"按住 Ctrl+Shift 和手势键向上滚"));
        QCOMPARE(triggerTitle("ctrl:r:wheel:down", false), std::wstring(L"Ctrl + Right button + wheel down"));
        QCOMPARE(triggerKind("ctrl+shift:r:DR"), TriggerKind::Gesture);
        QCOMPARE(formatGestureTrigger(MouseButton::Right, "DR", MouseButton::Any, Modifiers(kModShift | kModCtrl)), std::string("ctrl+shift:r:DR"));
        QCOMPARE(formatGestureTrigger(MouseButton::Any, "", MouseButton::Left, kModAlt), std::string("alt:+l"));
        QCOMPARE(formatGestureTrigger(MouseButton::Any, "D", MouseButton::Any, 8), std::string()); // no such key

        // How it shows: the keys first, a space apart.
        QCOMPARE(gestureBadge("shift:DR", true), std::wstring(L"Shift ↓→"));
        QCOMPARE(gestureBadge("ctrl+shift:x1:U", true), std::wstring(L"Ctrl+Shift 侧1 ↑"));
        QCOMPARE(gestureBadge("shift:r:+l", false), std::wstring(L"Shift R+L"));
        QCOMPARE(gestureBadge("shift:+l", true), std::wstring(L"Shift +左"));
        QCOMPARE(triggerTitle("alt:cw", true), std::wstring(L"Alt ↻"));

        // Kept as JSON: written by hand in any case and order, kept as written by the settings.
        const auto read = parseRules(R"({"version":2,"rules":[
            {"on":"Shift+Ctrl:DR","do":"close"},
            {"on":"shift:R","do":"nexttab"},
            {"on":"shift:R","selection":true,"do":"translate"},
            {"on":"win:R","do":"copy"},
            {"on":"Shift+Ctrl:wheel:up","do":"volumeup"}]})");
        QVERIFY(read.has_value());
        QCOMPARE(read->size(), std::size_t(4));
        QCOMPARE((*read)[0].on, std::string("ctrl+shift:DR"));
        QCOMPARE((*read)[0].modifiers(), Modifiers(kModCtrl | kModShift));
        QCOMPARE((*read)[3].on, std::string("ctrl+shift:wheel:up"));
        QCOMPARE((*read)[3].modifiers(), Modifiers(kModCtrl | kModShift));
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);
        Rule plainR;
        plainR.on = "R";
        QVERIFY(!plainR.sameCase((*read)[1])); // "R" and "shift:R" are two gestures

        // Which holds: exactly the keys held, none for none.
        std::vector<Rule> rules = defaultRules(); // R -> forward, wheel -> tabs
        rules.insert(rules.end(), read->begin(), read->end());
        Context plain;
        plain.button = MouseButton::Right;
        QCOMPARE(match(rules, "R", plain)->action.builtin, Builtin::Forward);
        Context shift = plain;
        shift.modifiers = kModShift;
        QCOMPARE(match(rules, "R", shift)->action.builtin, Builtin::NextTab);
        QCOMPARE(match(rules, "shift:R", plain)->action.builtin, Builtin::NextTab); // the keys written in the trigger
        QVERIFY(match(rules, "L", shift) == nullptr); // Shift + left: none set, not the plain back
        Context ctrlShift = plain;
        ctrlShift.modifiers = kModCtrl | kModShift;
        QVERIFY(match(rules, "R", ctrlShift) == nullptr); // Ctrl+Shift is not Shift
        QCOMPARE(match(rules, "DR", ctrlShift)->action.builtin, Builtin::Close);
        QVERIFY(match(rules, "DR", shift) == nullptr);
        QCOMPARE(match(rules, "DR", plain)->action.builtin, Builtin::Close); // the default ↓→
        Context shiftWords = shift;
        shiftWords.selection = true;
        QCOMPARE(match(rules, "R", shiftWords)->action.builtin, Builtin::Translate);
        // Plain wheel rules stay untouched when unconfigured modifiers are held,
        // while explicit modifier wheel rules match their exact modifier set (#769).
        QCOMPARE(match(rules, "wheel:up", plain)->action.builtin, Builtin::PrevTab);
        QVERIFY(match(rules, "wheel:up", shift) == nullptr);
        QCOMPARE(match(rules, "wheel:up", ctrlShift)->action.builtin, Builtin::VolumeUp);
        QVERIFY(match(rules, "wheel:down", ctrlShift) == nullptr);

        // A press with keys held is taken only where a gesture or wheel rule with them does something.
        QVERIFY(modifiersMatter(rules, kModShift, MouseButton::Right, L"chrome.exe"));
        QVERIFY(modifiersMatter(rules, kModCtrl | kModShift, MouseButton::Middle, L"chrome.exe"));
        QVERIFY(!modifiersMatter(rules, kModCtrl, MouseButton::Right, L"explorer.exe")); // Ctrl + right drag copies files
        QVERIFY(!modifiersMatter(rules, kModAlt, MouseButton::Right, L"explorer.exe"));
        Rule altWheel;
        altWheel.on = "alt:wheel:up";
        altWheel.action = builtinAction(Builtin::VolumeUp);
        QVERIFY(modifiersMatter(std::vector<Rule> {altWheel}, kModAlt, MouseButton::Right, L"chrome.exe"));
        Rule photoshopAlt;
        photoshopAlt.on = "alt:x1:U";
        photoshopAlt.apps = {L"photoshop.exe"};
        photoshopAlt.action = keysAction(L"Ctrl+Z");
        Rule offAlt;
        offAlt.on = "alt:U"; // does nothing: never takes a press
        const std::vector<Rule> altRules {photoshopAlt, offAlt};
        QVERIFY(modifiersMatter(altRules, kModAlt, MouseButton::X1, L"photoshop.exe"));
        QVERIFY(!modifiersMatter(altRules, kModAlt, MouseButton::Right, L"photoshop.exe")); // only with side 1
        QVERIFY(!modifiersMatter(altRules, kModAlt, MouseButton::X1, L"notepad.exe")); // only in Photoshop

        // Chords and the words selected heed the keys too.
        Rule shiftRocker;
        shiftRocker.on = "shift:r:+l";
        shiftRocker.action = builtinAction(Builtin::CloseTab);
        const std::vector<Rule> rockers {shiftRocker};
        QVERIFY(chordMatches(rockers, "", MouseButton::Left, shift));
        QVERIFY(!chordMatches(rockers, "", MouseButton::Left, plain));
        QVERIFY(selectionMatters(rules, "", L"notepad.exe", MouseButton::Right, kModShift)); // shift:R with words
        QVERIFY(!selectionMatters(*read, "", L"notepad.exe", MouseButton::Right, kModAlt));

        // The session: the press with Shift held, drawn right, the chord with Shift held.
        Settings settings;
        settings.rules = rules;
        settings.rules.push_back(shiftRocker);
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, shift).swallow);
            s.onMove(140, 100);
            const auto up = s.onButtonUp(MouseButton::Right, 140, 100);
            QCOMPARE(up.event, SessionResult::Event::End);
            QCOMPARE(match(settings.rules, up.gesture, shift)->action.builtin, Builtin::NextTab);
        }
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, shift).swallow);
            const auto left = s.onButtonDown(MouseButton::Left, 100, 100, 6, 24, false, settings, shift);
            QVERIFY(left.swallow);
            QCOMPARE(left.gesture, std::string("+l"));
            const auto leftUp = s.onButtonUp(MouseButton::Left, 100, 100);
            QCOMPARE(leftUp.event, SessionResult::Event::End);
            QCOMPARE(match(settings.rules, leftUp.gesture, shift)->action.builtin, Builtin::CloseTab);
            QVERIFY(s.onButtonUp(MouseButton::Right, 100, 100).swallow);
        }
        {
            // Without Shift the left click cancels as before (no plain rocker is set).
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, plain).swallow);
            QCOMPARE(s.onButtonDown(MouseButton::Left, 100, 100, 6, 24, false, settings, plain).event, SessionResult::Event::Cancel);
        }
        {
            // Shift held: the wheel is not taken (no wheel rule for keys), the press still replays as a click.
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, shift).swallow);
            QVERIFY(!s.onWheel(WHEEL_DELTA, true, settings, shift).swallow);
            QCOMPARE(s.onButtonUp(MouseButton::Right, 100, 100).event, SessionResult::Event::Click);
        }
    }

    void sessionStateMachineIssue436()
    {
        Settings settings;
        settings.buttons = {MouseButton::Right, MouseButton::Middle, MouseButton::X1};
        settings.rules = defaultRules();

        Rule strokeChord; // Example 1: Right + Down + Left
        strokeChord.on = "D+l";
        strokeChord.action = builtinAction(Builtin::ReopenTab);
        settings.rules.push_back(strokeChord);

        Rule pureRocker; // Example 2: Right + Left
        pureRocker.on = "r:+l";
        pureRocker.action = builtinAction(Builtin::CloseTab);
        settings.rules.push_back(pureRocker);

        Rule x1RightChord; // Cross-trigger chord: X1 + Right
        x1RightChord.on = "x1:+r";
        x1RightChord.action = builtinAction(Builtin::Back);
        settings.rules.push_back(x1RightChord);

        Rule midWheel;
        midWheel.on = "m:wheel:up";
        midWheel.action = builtinAction(Builtin::VolumeUp);
        settings.rules.push_back(midWheel);

        const Context ctx;

        // 1. Plain click replay for Right, Middle, X1; X2 (disabled) passes straight through.
        {
            GestureSession s;
            for (const MouseButton btn : {MouseButton::Right, MouseButton::Middle, MouseButton::X1}) {
                auto d = s.onButtonDown(btn, 100, 100, 6, 24, true, settings, ctx);
                QVERIFY(d.swallow && d.startHoldTimer);
                auto u = s.onButtonUp(btn, 100, 100);
                QVERIFY(u.swallow && u.stopHoldTimer);
                QCOMPARE(u.event, SessionResult::Event::Click);
                QCOMPARE(u.button, btn);
                QCOMPARE(s.state(), GestureSession::State::Idle);
            }
            auto x2 = s.onButtonDown(MouseButton::X2, 100, 100, 6, 24, true, settings, ctx);
            QVERIFY(!x2.swallow);
            QCOMPARE(s.state(), GestureSession::State::Idle);
        }

        // 2. Hold-still pass-through for a button with no chord set (Middle: autoscroll, push-to-talk),
        //    after the longer wait as the wheel is set for it (wheelAfterAPauseIsStillTheGestures).
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Middle, 100, 100, 6, 24, true, settings, ctx).swallow);
            QVERIFY(s.onHoldTimer().longHold);
            auto hold = s.onHoldTimer();
            QCOMPARE(hold.event, SessionResult::Event::PressThrough);
            QCOMPARE(hold.button, MouseButton::Middle);
            QCOMPARE(s.state(), GestureSession::State::Through);
            auto up = s.onButtonUp(MouseButton::Middle, 100, 100);
            QVERIFY(!up.swallow); // let the app receive the matching UP
            QCOMPARE(s.state(), GestureSession::State::Idle);
        }

        // 2b. A chord set for the button (x1:+r): held still past the hold time it waits (GitHub #436:
        //     X1 went through and the browser went back) - the second button still makes the chord,
        //     a move then goes through as a drag (that move held back), a plain release is the click.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::X1, 100, 100, 6, 24, true, settings, ctx).swallow);
            auto hold = s.onHoldTimer();
            QCOMPARE(hold.event, SessionResult::Event::None);
            QCOMPARE(s.state(), GestureSession::State::Held);
            auto rDown = s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, false, settings, ctx);
            QVERIFY(rDown.swallow && rDown.startBeforeMove);
            QCOMPARE(rDown.gesture, std::string("+r"));
            auto rUp = s.onButtonUp(MouseButton::Right, 100, 100);
            QCOMPARE(rUp.event, SessionResult::Event::End);
            QCOMPARE(rUp.gesture, std::string("+r"));
            QVERIFY(s.onButtonUp(MouseButton::X1, 100, 100).swallow);
            QCOMPARE(s.state(), GestureSession::State::Idle);

            QVERIFY(s.onButtonDown(MouseButton::X1, 100, 100, 6, 24, true, settings, ctx).swallow);
            s.onHoldTimer();
            QVERIFY(!s.onMove(103, 102).swallow); // jitter: still waiting
            QCOMPARE(s.state(), GestureSession::State::Held);
            auto drag = s.onMove(110, 100);
            QVERIFY(drag.swallow);
            QCOMPARE(drag.event, SessionResult::Event::PressThrough);
            QCOMPARE(drag.button, MouseButton::X1);
            QCOMPARE(s.state(), GestureSession::State::Through);
            QVERIFY(!s.onMove(120, 100).swallow);
            QVERIFY(!s.onButtonUp(MouseButton::X1, 120, 100).swallow);

            QVERIFY(s.onButtonDown(MouseButton::X1, 100, 100, 6, 24, true, settings, ctx).swallow);
            s.onHoldTimer();
            auto click = s.onButtonUp(MouseButton::X1, 100, 100);
            QVERIFY(click.swallow);
            QCOMPARE(click.event, SessionResult::Event::Click);
            QCOMPARE(click.button, MouseButton::X1);

            // Not in a program where that chord does nothing: X1 goes through as before.
            Settings quiet = settings;
            Rule none;
            none.on = "x1:+r";
            none.apps = {L"game.exe"};
            quiet.rules.push_back(none);
            Context game;
            game.program = L"game.exe";
            QVERIFY(s.onButtonDown(MouseButton::X1, 100, 100, 6, 24, true, quiet, game).swallow);
            QVERIFY(s.onHoldTimer().longHold); // ... once the wheel has had its time
            QCOMPARE(s.onHoldTimer().event, SessionResult::Event::PressThrough);
            QVERIFY(!s.onButtonUp(MouseButton::X1, 100, 100).swallow);
        }

        // 3. Example 1 (Hold Right -> drag Down -> press Left -> release Left then Right),
        //    verifying stroke freezes on chord press despite hand jitter.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, ctx).swallow);
            auto m1 = s.onMove(100, 140);
            QVERIFY(m1.startBeforeMove);
            QCOMPARE(m1.event, SessionResult::Event::Move);
            QCOMPARE(m1.gesture, std::string("D"));

            auto lDown = s.onButtonDown(MouseButton::Left, 100, 140, 6, 24, false, settings, ctx);
            QVERIFY(lDown.swallow);
            QVERIFY(!lDown.startBeforeMove); // already in Gesturing
            QCOMPARE(lDown.event, SessionResult::Event::Move);
            QCOMPARE(lDown.gesture, std::string("D+l"));

            // Jitter right by 50px while holding chord: stroke MUST stay frozen at "D"!
            auto jitter = s.onMove(150, 140);
            QCOMPARE(jitter.event, SessionResult::Event::None);

            // Release Left first -> fires D+l immediately, enters Rocked.
            auto lUp = s.onButtonUp(MouseButton::Left, 150, 140);
            QVERIFY(lUp.swallow);
            QCOMPARE(lUp.event, SessionResult::Event::End);
            QCOMPARE(lUp.button, MouseButton::Right);
            QCOMPARE(lUp.gesture, std::string("D+l"));
            QCOMPARE(s.state(), GestureSession::State::Rocked);

            // Release Right -> swallowed cleanly, no double fire, no leaked click!
            auto rUp = s.onButtonUp(MouseButton::Right, 150, 140);
            QVERIFY(rUp.swallow);
            QCOMPARE(rUp.event, SessionResult::Event::None);
            QCOMPARE(s.state(), GestureSession::State::Idle);
        }

        // 4. Example 1 reverse simultaneous release (release Right FIRST, then Left 5ms later).
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, ctx).swallow);
            s.onMove(100, 140);
            QVERIFY(s.onButtonDown(MouseButton::Left, 100, 140, 6, 24, false, settings, ctx).swallow);

            auto rUp = s.onButtonUp(MouseButton::Right, 100, 140);
            QVERIFY(rUp.swallow);
            QCOMPARE(rUp.event, SessionResult::Event::End);
            QCOMPARE(rUp.gesture, std::string("D+l"));
            QCOMPARE(s.state(), GestureSession::State::Idle);

            // Trailing Left UP MUST still be swallowed without firing again!
            auto lUp = s.onButtonUp(MouseButton::Left, 100, 140);
            QVERIFY(lUp.swallow);
            QCOMPARE(lUp.event, SessionResult::Event::None);
        }

        // 5. Example 2 (Pure rocker: Hold Right -> press Left -> release in either order, plus repeat tap).
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 200, 200, 6, 24, true, settings, ctx).swallow);
            auto lDown1 = s.onButtonDown(MouseButton::Left, 200, 200, 6, 24, false, settings, ctx);
            QVERIFY(lDown1.swallow && lDown1.startBeforeMove);
            QCOMPARE(lDown1.event, SessionResult::Event::Move);
            QCOMPARE(lDown1.gesture, std::string("+l"));

            auto lUp1 = s.onButtonUp(MouseButton::Left, 200, 200);
            QVERIFY(lUp1.swallow);
            QCOMPARE(lUp1.event, SessionResult::Event::End);
            QCOMPARE(lUp1.gesture, std::string("+l"));
            QCOMPARE(s.state(), GestureSession::State::Rocked);

            // Second Left tap while still holding Right -> repeat rocker!
            auto lDown2 = s.onButtonDown(MouseButton::Left, 200, 200, 6, 24, false, settings, ctx);
            QVERIFY(lDown2.swallow && lDown2.startBeforeMove);
            QCOMPARE(lDown2.gesture, std::string("+l"));
            // Release Right first this time -> fires second time, trailing Left UP swallowed!
            auto rUp = s.onButtonUp(MouseButton::Right, 200, 200);
            QVERIFY(rUp.swallow);
            QCOMPARE(rUp.event, SessionResult::Event::End);
            QCOMPARE(rUp.gesture, std::string("+l"));
            auto lUp2 = s.onButtonUp(MouseButton::Left, 200, 200);
            QVERIFY(lUp2.swallow);
            QCOMPARE(lUp2.event, SessionResult::Event::None);
        }

        // 6. Pure rocker tolerance when hand twitches 8px before pressing Left.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 200, 200, 6, 24, true, settings, ctx).swallow);
            auto twitch = s.onMove(208, 200); // > 6px startDist, < 24px stroke -> Gesturing with ""
            QVERIFY(twitch.startBeforeMove);
            QCOMPARE(twitch.gesture, std::string());
            auto lDown = s.onButtonDown(MouseButton::Left, 208, 200, 6, 24, false, settings, ctx);
            QVERIFY(lDown.swallow);
            QCOMPARE(lDown.gesture, std::string("+l"));
        }

        // 7. Unmatched Left click preserves cancel-on-left-click behavior.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 200, 200, 6, 24, true, settings, ctx).swallow);
            s.onMove(200, 150); // "U" — no U+l rule
            auto lDown = s.onButtonDown(MouseButton::Left, 200, 150, 6, 24, false, settings, ctx);
            QVERIFY(!lDown.swallow);
            QCOMPARE(lDown.event, SessionResult::Event::Cancel);
            QCOMPARE(s.state(), GestureSession::State::Canceled);
            auto rUp = s.onButtonUp(MouseButton::Right, 200, 150);
            QVERIFY(rUp.swallow);
            QCOMPARE(rUp.event, SessionResult::Event::None);
        }

        // 8. Esc abort while chord button is held: neither fires, swallowed chord UP stays swallowed.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 200, 200, 6, 24, true, settings, ctx).swallow);
            QVERIFY(s.onButtonDown(MouseButton::Left, 200, 200, 6, 24, false, settings, ctx).swallow);
            auto aborted = s.onAbort();
            QCOMPARE(aborted.event, SessionResult::Event::Cancel);
            QCOMPARE(s.state(), GestureSession::State::Canceled);
            auto lUp = s.onButtonUp(MouseButton::Left, 200, 200);
            QVERIFY(lUp.swallow);
            QCOMPARE(lUp.event, SessionResult::Event::None);
            auto rUp = s.onButtonUp(MouseButton::Right, 200, 200);
            QVERIFY(rUp.swallow);
            QCOMPARE(rUp.event, SessionResult::Event::None);
        }

        // 9. Cross-trigger chord (X1 held -> Right clicked) does NOT hijack as a new Right trigger.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::X1, 100, 100, 6, 24, true, settings, ctx).swallow);
            QVERIFY(!s.wantsTriggerCheck(MouseButton::Right, settings.buttons, true));
            auto rDown = s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, false, settings, ctx);
            QVERIFY(rDown.swallow && rDown.startBeforeMove);
            QCOMPARE(rDown.button, MouseButton::X1);
            QCOMPARE(rDown.gesture, std::string("+r"));
            auto rUp = s.onButtonUp(MouseButton::Right, 100, 100);
            QVERIFY(rUp.swallow);
            QCOMPARE(rUp.event, SessionResult::Event::End);
            QCOMPARE(rUp.button, MouseButton::X1);
            QCOMPARE(rUp.gesture, std::string("+r"));
            QVERIFY(s.onButtonUp(MouseButton::X1, 100, 100).swallow);
        }

        // 10. Middle button + wheel triggers button-specific wheel rule cleanly.
        {
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Middle, 100, 100, 6, 24, true, settings, ctx).swallow);
            auto w = s.onWheel(WHEEL_DELTA, true, settings, ctx);
            QVERIFY(w.swallow);
            QCOMPARE(w.event, SessionResult::Event::Wheel);
            QCOMPARE(w.button, MouseButton::Middle);
            QVERIFY(w.wheelUp);
            QCOMPARE(w.wheelNotches, 1);
            auto mUp = s.onButtonUp(MouseButton::Middle, 100, 100);
            QVERIFY(mUp.swallow);
            QCOMPARE(mUp.event, SessionResult::Event::None);
        }
    }

    // GitHub #769: the button pressed, a moment's pause, then the wheel. The
    // press had gone through to the program by then, and the wheel with it,
    // unless the pointer had moved a little first.
    void wheelAfterAPauseIsStillTheGestures()
    {
        Settings settings;
        settings.buttons = {MouseButton::Right};
        settings.rules = defaultRules(); // the wheel: the tab before, the next one
        const Context ctx {.zone = Zone::Anywhere, .selection = false, .program = L"wps.exe", .button = MouseButton::Right};
        const auto held = [&](GestureSession& s) {
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, ctx).swallow);
            const auto still = s.onHoldTimer();
            QCOMPARE(still.event, SessionResult::Event::None); // not to the program yet
            QVERIFY(still.stopHoldTimer && still.startHoldTimer && still.longHold); // a while longer
            QCOMPARE(s.state(), GestureSession::State::Held);
        };
        {
            GestureSession s;
            held(s);
            const auto wheel = s.onWheel(-WHEEL_DELTA, true, settings, ctx);
            QVERIFY(wheel.swallow && wheel.stopHoldTimer);
            QCOMPARE(wheel.event, SessionResult::Event::Wheel);
            QVERIFY(!s.onHoldTimer().startHoldTimer); // one already on its way: nothing
            const auto up = s.onButtonUp(MouseButton::Right, 100, 100);
            QVERIFY(up.swallow);
            QCOMPARE(up.event, SessionResult::Event::None); // no menu
        }
        {
            // Moved instead: the drag it always was after a pause.
            GestureSession s;
            held(s);
            const auto move = s.onMove(120, 100);
            QCOMPARE(move.event, SessionResult::Event::PressThrough);
            QVERIFY(move.stopHoldTimer);
            QCOMPARE(s.state(), GestureSession::State::Through);
        }
        {
            // Neither: the program gets its press, for what it does with one held.
            GestureSession s;
            held(s);
            const auto through = s.onHoldTimer();
            QCOMPARE(through.event, SessionResult::Event::PressThrough);
            QVERIFY(through.stopHoldTimer && !through.startHoldTimer);
            QCOMPARE(s.state(), GestureSession::State::Through);
        }
        {
            // No wheel set in this program: at the first timer, as ever.
            for (Rule& r : settings.rules) {
                if (triggerKind(r.on) == TriggerKind::Wheel)
                    r.apps = {L"chrome.exe"};
            }
            GestureSession s;
            QVERIFY(s.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, ctx).swallow);
            QCOMPARE(s.onHoldTimer().event, SessionResult::Event::PressThrough);
        }
        {
            // Only with Ctrl: it may be pressed after the button, so this waits too.
            settings.rules.back().on = "ctrl:wheel:down";
            settings.rules.back().apps = {L"wps.exe"};
            GestureSession s;
            held(s);
        }
    }

    void brightnessStepClampDiscreteAndDdc()
    {
        QCOMPARE(kDefaultBrightnessStep, 5);
        QCOMPARE(clampBrightnessStep(0), 1);
        QCOMPARE(clampBrightnessStep(-5), 1);
        QCOMPARE(clampBrightnessStep(5), 5);
        QCOMPARE(clampBrightnessStep(25), 25);
        QCOMPARE(clampBrightnessStep(99), 25);

        // WMI panel with discrete 10% levels must not stall when custom step is 5% or 2%.
        const std::array<int, 11> coarse {0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
        QCOMPARE(nextDiscreteBrightness(50, 5, coarse), 60);
        QCOMPARE(nextDiscreteBrightness(50, -5, coarse), 40);
        QCOMPARE(nextDiscreteBrightness(50, 2, coarse), 60);
        QCOMPARE(nextDiscreteBrightness(100, 5, coarse), 100);
        QCOMPARE(nextDiscreteBrightness(0, -5, coarse), 0);

        // Fine 0..100 panel follows custom step exactly.
        std::vector<int> fine(101);
        for (int i = 0; i <= 100; ++i)
            fine[static_cast<std::size_t>(i)] = i;
        QCOMPARE(nextDiscreteBrightness(50, 5, fine), 55);
        QCOMPARE(nextDiscreteBrightness(50, -3, fine), 47);

        // DDC/CI monitor with narrow range (0..50) must not stall on a 1% step.
        QCOMPARE(nextMonitorValue(25, 0, 50, 1), DWORD(26));
        QCOMPARE(nextMonitorValue(25, 0, 50, -1), DWORD(24));
        QCOMPARE(nextMonitorValue(50, 0, 50, 1), DWORD(50));
        QCOMPARE(nextMonitorValue(0, 0, 50, -1), DWORD(0));

        // EditorWire passes brightnessStep through savedValues.
        winshun::Json msg = winshun::Json::Object {{"type", "save"}, {"brightnessStep", 5}, {"ignored", 123}};
        const winshun::Json out = savedValues(msg);
        QVERIFY(out["brightnessStep"].isNumber());
        QCOMPARE(out["brightnessStep"].toInt(), 5LL);
        QVERIFY(out["ignored"].isNull());
    }

    // GitHub #635: where the taskbar hides itself, or on a second screen
    // without one, a maximized window covers the whole screen; it is no
    // full-screen program, and gestures go on in it.
    void maximizedIsNotFullScreen()
    {
        const Rect screen {0, 0, 2560, 1440};
        const Rect maximized {-8, -8, 2568, 1448}; // its sizing border past the edges
        QVERIFY(!coversAsFullScreen(maximized, screen, true));
        // A game, a video, a slide show: the screen's size, no frame left.
        QVERIFY(coversAsFullScreen(screen, screen, false));
        // Not covering it: the taskbar below, or any ordinary window.
        QVERIFY(!coversAsFullScreen({-8, -8, 2568, 1400}, screen, true));
        QVERIFY(!coversAsFullScreen({100, 100, 900, 700}, screen, false));
        // A second screen to the left of the first.
        QVERIFY(coversAsFullScreen({-1920, 0, 0, 1080}, {-1920, 0, 0, 1080}, false));
        QVERIFY(!coversAsFullScreen({-1928, -8, 8, 1088}, {-1920, 0, 0, 1080}, true));
    }

    // The selection bar comes up after a drag, a double click or a Shift+click
    // with the pointer for text, and after nothing else.
    void selectingIsToldByDragOrDoubleClickOverText()
    {
        const SelectWatch::Limits limits;
        SelectWatch watch;
        const auto press = [&](int x, int y, std::int64_t ms, bool text, bool shift = false) { watch.down(x, y, ms, text, shift, limits); };

        press(100, 100, 1000, true);
        const auto drag = watch.up(180, 102, true, limits);
        QVERIFY(drag.has_value());
        QCOMPARE(drag->fromX, 100);
        QCOMPARE(drag->toX, 180);

        // A plain click, and a hand that trembles.
        press(100, 100, 5000, true);
        QVERIFY(!watch.up(100, 100, true, limits));
        press(300, 100, 9000, true);
        QVERIFY(!watch.up(303, 101, true, limits));

        // A window dragged by its title, a rubber band on the desktop: the arrow.
        press(100, 100, 13000, false);
        QVERIFY(!watch.up(300, 200, false, limits));
        // Begun in a margin (the arrow), ended on words.
        press(10, 100, 15000, false);
        QVERIFY(watch.up(200, 100, true, limits).has_value());

        // A double click: the second release.
        press(50, 50, 20000, true);
        QVERIFY(!watch.up(50, 50, true, limits));
        press(51, 50, 20200, true);
        QVERIFY(watch.up(51, 50, true, limits).has_value());
        // Too late, or too far away, to be one.
        press(50, 50, 30000, true);
        QVERIFY(!watch.up(50, 50, true, limits));
        press(50, 50, 30900, true);
        QVERIFY(!watch.up(50, 50, true, limits));
        press(90, 50, 31000, true);
        QVERIFY(!watch.up(90, 50, true, limits));
        // A click right after a drag is no double click.
        press(200, 200, 40000, true);
        QVERIFY(watch.up(260, 200, true, limits).has_value());
        press(200, 200, 40100, true);
        QVERIFY(!watch.up(200, 200, true, limits));

        // Shift+click carries the selection on.
        press(400, 100, 50000, true, true);
        QVERIFY(watch.up(400, 100, true, limits).has_value());
        // A release whose press was not seen.
        watch.reset();
        QVERIFY(!watch.up(500, 100, true, limits));
    }

    void onlyTheSelectionBarKeepsOtherTriggersOut()
    {
        Settings saved;
        saved.bar = true;
        saved.rules = defaultRules();
        for (auto& rule : defaultBarRules())
            saved.rules.push_back(std::move(rule));
        saved.buttons = {MouseButton::Right, MouseButton::Middle, MouseButton::X1};
        saved.excluded = {L"editor.exe"};
        const auto all = rulesJson(saved.rules);
        QVERIFY(!saved.barOnly);
        saved.barOnly = true;
        const auto live = activeSettings(saved);
        QVERIFY(live.buttons.empty());
        QVERIFY(live.bar);
        QCOMPARE(live.excluded, saved.excluded);
        QCOMPARE(rulesJson(live.rules), rulesJson(barButtons(saved.rules)));
        GestureSession session;
        for (auto button : saved.buttons)
            QVERIFY(!session.wantsTriggerCheck(button, live.buttons, false));
        saved.barOnly = false;
        QCOMPARE(rulesJson(activeSettings(saved).rules), all);
        QCOMPARE(activeSettings(saved).buttons, saved.buttons);
    }

    void barButtonsAreRulesInTheirOrder()
    {
        QCOMPARE(triggerKind("bar:1"), TriggerKind::Bar);
        QCOMPARE(triggerKind("bar:8"), TriggerKind::Bar);
        for (const char* no : {"bar:0", "bar:9", "bar:", "bar:x", "bar:01"})
            QCOMPARE(triggerKind(no), TriggerKind::Unknown);

        const std::vector<Rule> usual = defaultBarRules();
        QCOMPARE(usual.size(), 4u);
        QCOMPARE(usual[3].on, std::string("bar:4"));
        QVERIFY(usual[3].action == builtinAction(Builtin::QrCode));

        // Kept with the other rules and read back; shown by their numbers, those that do nothing left out.
        // (Not a raw string: moc takes the // of an address in one for a comment.)
        const auto read = parseRules("{\"version\": 2, \"rules\": ["
            "{\"on\": \"bar:3\", \"open\": \"https://example.com/?q={query}\", \"name\": \"查一下\"},"
            "{\"on\": \"D\", \"do\": \"bottom\"}, {\"on\": \"bar:1\", \"do\": \"qrcode\"}, {\"on\": \"bar:2\"}]}");
        QVERIFY(read.has_value());
        QVERIFY(parseRules(rulesJson(*read)).value() == *read);
        const std::vector<Rule> shown = barButtons(*read);
        QCOMPARE(shown.size(), 2u);
        QCOMPARE(shown[0].on, std::string("bar:1"));
        QCOMPARE(shown[1].name, std::wstring(L"查一下"));
        QVERIFY(needsWords(shown[1].action));

        // A button is no gesture: nothing that is drawn means it.
        QVERIFY(!match(*read, "D", Context {.selection = true})->on.starts_with("bar:"));
        // Not there for who never turned it on.
        QVERIFY(barButtons(defaultRules()).empty());
        QVERIFY(!Settings {}.bar);
    }

    // Alt + the middle button on a window (setting "altDrag", GitHub #717).
    void aWindowDraggedByTheMiddleButton()
    {
        using Step = WindowDrag::Step;
        QVERIFY(!Settings {}.altDrag); // off until turned on: 3D programs use Alt + middle drag
        WindowDrag drag;
        drag.press(100, 100, 6);
        QCOMPARE(drag.state(), WindowDrag::State::Pressed);
        QCOMPARE(drag.move(104, 97), Step::None); // a hand not quite still
        QCOMPARE(drag.move(106, 100), Step::Begin);
        QCOMPARE(drag.move(101, 100), Step::Move); // back near where it began: still a drag
        QCOMPARE(drag.release(), Step::End);
        QCOMPARE(drag.state(), WindowDrag::State::Idle);
        QCOMPARE(drag.move(300, 300), Step::None);

        drag.press(100, 100, 6);
        QCOMPARE(drag.release(), Step::Click); // let go without moving: the program's click
        QCOMPARE(drag.release(), Step::None);

        drag.press(100, 100, 6);
        drag.drop();
        QCOMPARE(drag.release(), Step::None);

        // Esc cancels an active drag: further moves do nothing and releasing swallows the up.
        drag.press(100, 100, 6);
        QCOMPARE(drag.move(120, 100), Step::Begin);
        drag.cancel();
        QCOMPARE(drag.state(), WindowDrag::State::Canceled);
        QCOMPARE(drag.move(200, 200), Step::None);
        QCOMPARE(drag.release(), Step::Cancel);
        QCOMPARE(drag.state(), WindowDrag::State::Idle);
    }

    // GitHub #829: constrained modifier + mouse button combos for move & resize.
    void dragCombosAreConstrainedAndNormalized()
    {
        QVERIFY(!Settings {}.altResize);
        QCOMPARE(Settings {}.dragCombo, kDefaultMoveCombo);
        QCOMPARE(Settings {}.resizeCombo, kDefaultResizeCombo);
        QVERIFY(Settings {}.dragCombo != Settings {}.resizeCombo);

        const auto left = parseDragCombo("Alt + Left");
        QVERIFY(left.has_value());
        QCOMPARE(left->modifiers, kModAlt);
        QCOMPARE(left->button, MouseButton::Left);
        QCOMPARE(formatDragCombo(*left), std::string("alt+left"));

        const auto ctrlAltX1 = parseDragCombo("ALT+CTRL+X1");
        QVERIFY(ctrlAltX1.has_value());
        QCOMPARE(formatDragCombo(*ctrlAltX1), std::string("ctrl+alt+x1"));

        const auto ctrlShift = parseDragCombo("shift+ctrl+right");
        QVERIFY(ctrlShift.has_value());
        QCOMPARE(formatDragCombo(*ctrlShift), std::string("ctrl+shift+right"));

        const auto altShift = parseDragCombo("alt+shift+x2");
        QVERIFY(altShift.has_value());
        QCOMPARE(formatDragCombo(*altShift), std::string("alt+shift+x2"));

        // Bare buttons, Ctrl-only, Shift-only, Win, triple modifiers and unknowns are rejected.
        for (const std::string_view bad : {"", "left", "middle", "ctrl+left", "shift+right", "win+left",
                 "ctrl+alt+shift+left", "alt+any", "alt+wheel", "alt+", "+left"}) {
            QVERIFY2(!parseDragCombo(bad).has_value(), std::string(bad).c_str());
        }
        QCOMPARE(parseDragComboOr("ctrl+left", kDefaultMoveCombo), kDefaultMoveCombo);

        // Conflict avoidance keeps modifiers and picks a free button.
        const DragCombo resolved = nonConflictingDragCombo({kModAlt, MouseButton::Left}, {kModAlt, MouseButton::Left});
        QCOMPARE(resolved.modifiers, kModAlt);
        QVERIFY(resolved.button != MouseButton::Left);
        QCOMPARE(nonConflictingDragCombo({kModAlt, MouseButton::Left}, {kModAlt, MouseButton::Right}),
            (DragCombo {kModAlt, MouseButton::Left}));
    }

    // GitHub #829: 3x3 proportional hit-testing and anchored resize math.
    void windowResizeUsesThreeByThreeZonesAndKeepsAnchorEdges()
    {
        const Rect win {100, 200, 700, 500}; // 600 x 300 -> thirds are 200 x 100
        QCOMPARE(resizeEdgesAt(150, 220, win), static_cast<ResizeEdges>(kResizeLeft | kResizeTop));
        QCOMPARE(resizeEdgesAt(400, 220, win), kResizeTop);
        QCOMPARE(resizeEdgesAt(650, 220, win), static_cast<ResizeEdges>(kResizeRight | kResizeTop));
        QCOMPARE(resizeEdgesAt(150, 350, win), kResizeLeft);
        QCOMPARE(resizeEdgesAt(400, 350, win), static_cast<ResizeEdges>(kResizeRight | kResizeBottom)); // center -> BR
        QCOMPARE(resizeEdgesAt(650, 350, win), kResizeRight);
        QCOMPARE(resizeEdgesAt(150, 480, win), static_cast<ResizeEdges>(kResizeLeft | kResizeBottom));
        QCOMPARE(resizeEdgesAt(400, 480, win), kResizeBottom);
        QCOMPARE(resizeEdgesAt(650, 480, win), static_cast<ResizeEdges>(kResizeRight | kResizeBottom));

        // Small window (300 x 180): thirds scale cleanly with zero overlap.
        const Rect small {0, 0, 300, 180};
        QCOMPARE(resizeEdgesAt(150, 30, small), kResizeTop);
        QCOMPARE(resizeEdgesAt(30, 90, small), kResizeLeft);

        const ResizeLimits limits {.minWidth = 200, .minHeight = 150, .maxWidth = 800, .maxHeight = 500};
        // Top-left drag inward past min size clamps without sliding right/bottom anchors.
        const ResizeGrab tl {.origin = win, .downX = 120, .downY = 220, .edges = kResizeLeft | kResizeTop};
        const Rect shrunk = resizedTo(tl, 700, 700, limits);
        QCOMPARE(shrunk.right, win.right);
        QCOMPARE(shrunk.bottom, win.bottom);
        QCOMPARE(shrunk.right - shrunk.left, 200);
        QCOMPARE(shrunk.bottom - shrunk.top, 150);

        // Top-left drag outward past max size clamps without sliding anchors.
        const Rect grown = resizedTo(tl, -500, -500, limits);
        QCOMPARE(grown.right, win.right);
        QCOMPARE(grown.bottom, win.bottom);
        QCOMPARE(grown.right - grown.left, 800);
        QCOMPARE(grown.bottom - grown.top, 500);

        // Right-edge-only drag never changes top or bottom.
        const ResizeGrab rightOnly {.origin = win, .downX = 650, .downY = 350, .edges = kResizeRight};
        const Rect widened = resizedTo(rightOnly, 750, 490, limits);
        QCOMPARE(widened.left, win.left);
        QCOMPARE(widened.right, win.right + 100);
        QCOMPARE(widened.top, win.top);
        QCOMPARE(widened.bottom, win.bottom);

        // Negative multi-monitor coordinates work identically.
        const Rect leftScreen {-1600, -100, -1000, 300};
        const ResizeGrab br {.origin = leftScreen, .downX = -1050, .downY = 250, .edges = kResizeRight | kResizeBottom};
        const Rect moved = resizedTo(br, -950, 350, limits);
        QCOMPARE(moved.left, -1600);
        QCOMPARE(moved.top, -100);
        QCOMPARE(moved.right, -900);
        QCOMPARE(moved.bottom, 400);
    }

    void theSameShareOfTheWindowStaysUnderThePointer()
    {
        const Rect window {100, 200, 900, 800};
        const Grab grab = grabAt(400, 240, window, 800, 600);
        QCOMPARE(grab.x, 300);
        QCOMPARE(grab.y, 40);
        Rect to = draggedTo(grab, 500, 300, 800, 600);
        QCOMPARE(to.left, 200);
        QCOMPARE(to.top, 260);
        // On a screen left of the main one.
        to = draggedTo(grab, -1500, -20, 800, 600);
        QCOMPARE(to.left, -1800);
        QCOMPARE(to.top, -60);
        // Crossed to a screen of another DPI and grown by half.
        to = draggedTo(grab, 2000, 500, 1200, 900);
        QCOMPARE(to.left, 2000 - 450);
        QCOMPARE(to.top, 500 - 60);
        // Maximized on a 2560 x 1400 screen, restored to 800 x 600.
        const Grab restored = grabAt(1280, 70, {-8, -8, 2568, 1408}, 800, 600);
        QCOMPARE(restored.x, 400);
        QCOMPARE(restored.y, 33);
        // Never outside the window it is taken on.
        QCOMPARE(grabAt(0, 0, window, 800, 600).x, 0);
        QCOMPARE(grabAt(5000, 5000, window, 800, 600).x, 800);
    }

    void chineseAmountBuiltin()
    {
        QCOMPARE(builtinById("chineseamount"), std::optional<Builtin>(Builtin::ChineseAmount));
        QCOMPARE(info(Builtin::ChineseAmount).category, Category::Text);
        QVERIFY(takesSelection(Builtin::ChineseAmount));
        QVERIFY(needsWords(builtinAction(Builtin::ChineseAmount)));
        const Action parsed = parseAction(L"chineseamount");
        QCOMPARE(parsed, builtinAction(Builtin::ChineseAmount));
        QCOMPARE(actionTitle(parsed, true), std::wstring(L"大写金额"));
        // Round-trips through JSON rules storage.
        const auto loaded = parseRules("{\"version\": 2, \"rules\": [{\"on\": \"bar:1\", \"do\": \"chineseamount\"}]}");
        QVERIFY(loaded && loaded->size() == 1);
        QCOMPARE((*loaded)[0].action, parsed);
        QVERIFY(parseRules(rulesJson(*loaded)).value() == *loaded);
        // Opt-in on the selection bar: not pushed into the default bar buttons.
        for (const Rule& r : defaultBarRules())
            QVERIFY(r.action != parsed);
    }

    // GitHub #826: named program groups share gestures across programs, while
    // single-program rules override group rules regardless of rule order.
    void programGroupsMatchAndOverrideCleanly()
    {
        std::vector<AppGroup> groups {
            {.id = "browsers", .name = L"浏览器", .apps = {L"chrome.exe", L"msedge.exe", L"centbrowser.exe"}},
            {.id = "chromium", .name = L"Chromium", .apps = {L"centbrowser.exe", L"vivaldi.exe"}},
            {.id = "empty", .name = L"空分组", .apps = {}},
        };
        std::vector<Rule> rules;
        auto add = [&](const char* on, Action action, std::string group = {}, std::vector<std::wstring> apps = {},
                       bool selection = false, Zone where = Zone::Anywhere) {
            Rule r;
            r.on = on;
            r.action = std::move(action);
            r.group = std::move(group);
            r.apps = std::move(apps);
            r.selection = selection;
            r.where = where;
            rules.push_back(std::move(r));
        };
        // Global UD = Search, group "browsers" UD = Refresh, single app centbrowser.exe UD = Ctrl+Shift+R.
        // Put the single-app rule AFTER the group rule to verify specificity wins regardless of list order.
        add("UD", builtinAction(Builtin::Search));
        add("UD", builtinAction(Builtin::Refresh), "browsers");
        add("UD", keysAction(L"Ctrl+Shift+R"), "", {L"centbrowser.exe"});
        // Group rule vs single-app Nothing (disable group gesture in msedge.exe).
        add("LR", builtinAction(Builtin::CloseTab), "browsers");
        add("LR", Action {}, "", {L"msedge.exe"});
        // Overlapping groups: "chromium" comes after "browsers" in `groups`, so it overrides "browsers"
        // even when its rule appears earlier in `rules`.
        add("DU", keysAction(L"Ctrl+T"), "chromium");
        add("DU", builtinAction(Builtin::Top), "browsers");
        // Legacy multi-app rule vs single-app rule: single-app wins even when placed later.
        add("RL", builtinAction(Builtin::Back), "", {L"chrome.exe", L"msedge.exe"});
        add("RL", builtinAction(Builtin::Forward), "", {L"chrome.exe"});
        // Group wheel, modifier-wheel, chord, and selection rules.
        add("wheel:up", builtinAction(Builtin::PrevTab), "browsers");
        add("shift:R", builtinAction(Builtin::NextTab), "browsers");
        add("D+l", builtinAction(Builtin::ReopenTab), "browsers");
        add("U", builtinAction(Builtin::WebSearch), "browsers", {}, true);

        // Round-trip through JSON, preserving empty groups and dropping dangling group rules.
        const std::string json = rulesJson(rules, groups);
        const auto parsed = parseRulesData(json);
        QVERIFY(parsed.has_value());
        QVERIFY(parsed->groups == groups);
        QVERIFY(parsed->rules == rules);
        QVERIFY(rulesJson(defaultRules()).find("\"groups\"") == std::string::npos);

        const auto dangling = parseRulesData(R"({"version":2,"groups":[{"id":"g1","name":"Browsers","apps":["Chrome","msedge.exe"]}],)"
                                             R"("rules":[{"on":"UD","group":"g1","do":"refresh"},{"on":"LR","group":"missing","do":"close"}]})");
        QVERIFY(dangling.has_value());
        QCOMPARE(dangling->groups.size(), 1u);
        QCOMPARE(dangling->groups[0].apps, (std::vector<std::wstring> {L"chrome.exe", L"msedge.exe"}));
        // Unknown group rule must be dropped, never turned into a global rule.
        QCOMPARE(dangling->rules.size(), 1u);
        QCOMPARE(dangling->rules[0].group, std::string("g1"));

        const Context notepad {.program = L"notepad.exe", .button = MouseButton::Right};
        const Context chrome {.program = L"chrome.exe", .button = MouseButton::Right};
        const Context edge {.program = L"msedge.exe", .button = MouseButton::Right};
        const Context cent {.program = L"centbrowser.exe", .button = MouseButton::Right};

        // Global < Group < Single app.
        QCOMPARE(match(rules, "UD", notepad, groups)->action.builtin, Builtin::Search);
        QCOMPARE(match(rules, "UD", chrome, groups)->action.builtin, Builtin::Refresh);
        QCOMPARE(match(rules, "UD", edge, groups)->action.builtin, Builtin::Refresh);
        QCOMPARE(match(rules, "UD", cent, groups)->action.text, std::wstring(L"Ctrl+Shift+R"));

        // Single-app Nothing disables group rule.
        QCOMPARE(match(rules, "LR", chrome, groups)->action.builtin, Builtin::CloseTab);
        QCOMPARE(match(rules, "LR", edge, groups)->action.kind, Action::Kind::Nothing);
        QVERIFY(match(rules, "LR", notepad, groups) == nullptr);

        // Overlapping groups: later group in `groups` wins.
        QCOMPARE(match(rules, "DU", chrome, groups)->action.builtin, Builtin::Top);
        QCOMPARE(match(rules, "DU", cent, groups)->action.text, std::wstring(L"Ctrl+T"));

        // Single-app beats legacy multi-app regardless of order.
        QCOMPARE(match(rules, "RL", chrome, groups)->action.builtin, Builtin::Forward);
        QCOMPARE(match(rules, "RL", edge, groups)->action.builtin, Builtin::Back);

        // Helpers: selectionMatters, modifiersMatter, chordMatches, settled, GestureSession wheel/chord.
        QVERIFY(selectionMatters(rules, "U", L"chrome.exe", MouseButton::Right, 0, groups));
        QVERIFY(!selectionMatters(rules, "U", L"notepad.exe", MouseButton::Right, 0, groups));
        QVERIFY(modifiersMatter(rules, kModShift, MouseButton::Right, L"chrome.exe", groups));
        QVERIFY(!modifiersMatter(rules, kModShift, MouseButton::Right, L"notepad.exe", groups));
        QVERIFY(chordMatches(rules, "D", MouseButton::Left, chrome, groups));
        QVERIFY(!chordMatches(rules, "D", MouseButton::Left, notepad, groups));
        QCOMPARE(settled(rules, "UDU", "UD", chrome, "", groups), std::string("UD"));

        Settings settings;
        settings.rules = rules;
        settings.groups = groups;
        GestureSession session;
        auto down = session.onButtonDown(MouseButton::Right, 100, 100, 6, 20, true, settings, chrome);
        QVERIFY(down.swallow);
        auto wheel = session.onWheel(WHEEL_DELTA, true, settings, chrome);
        QCOMPARE(wheel.event, SessionResult::Event::Wheel);
        QVERIFY(wheel.wheelUp);
        session.reset();
        down = session.onButtonDown(MouseButton::Right, 100, 100, 6, 20, true, settings, notepad);
        QVERIFY(down.swallow);
        wheel = session.onWheel(WHEEL_DELTA, true, settings, notepad);
        QCOMPARE(wheel.event, SessionResult::Event::None);
    }

    // Hold trigger button + press keyboard key ("r:+k:Q", "+k:Space", "D+k:1"):
    // parsing, formatting, badge, matching, JSON round-trip, and session state machine.
    void keyChordsParseFormatAndMatch()
    {
        QCOMPARE(parseChordKey("q"), std::string("Q"));
        QCOMPARE(parseChordKey("Space"), std::string("Space"));
        QCOMPARE(parseChordKey("pgdown"), std::string("PgDn"));
        QCOMPARE(parseChordKey("f12"), std::string("F12"));
        QCOMPARE(parseChordKey("/"), std::string("/"));
        QCOMPARE(chordKeyName('Q'), std::string("Q"));
        QCOMPARE(chordKeyName(VK_SPACE), std::string("Space"));
        QCOMPARE(chordKeyName(VK_F5), std::string("F5"));
        QVERIFY(parseChordKey("Esc").empty());
        QVERIFY(parseChordKey("Ctrl").empty());
        QVERIFY(parseChordKey("Shift").empty());
        QVERIFY(parseChordKey("Win").empty());
        QVERIFY(parseChordKey("VolumeUp").empty());
        QVERIFY(chordKeyName(VK_ESCAPE).empty());
        QVERIFY(chordKeyName(VK_CONTROL).empty());
        QVERIFY(chordKeyName(VK_VOLUME_MUTE).empty());

        const auto p1 = parseGestureTrigger("+k:Q");
        QVERIFY(p1.has_value());
        QCOMPARE(p1->trigger, MouseButton::Any);
        QCOMPARE(p1->stroke, std::string());
        QCOMPARE(p1->chord, MouseButton::Any);
        QCOMPARE(p1->modifiers, Modifiers(0));
        QCOMPARE(p1->chordKey, std::string("Q"));

        const auto p2 = parseGestureTrigger("r:+k:space");
        QVERIFY(p2.has_value());
        QCOMPARE(p2->trigger, MouseButton::Right);
        QCOMPARE(p2->chordKey, std::string("Space"));

        const auto p3 = parseGestureTrigger("shift:m:D+k:1");
        QVERIFY(p3.has_value());
        QCOMPARE(p3->trigger, MouseButton::Middle);
        QCOMPARE(p3->stroke, std::string("D"));
        QCOMPARE(p3->modifiers, kModShift);
        QCOMPARE(p3->chordKey, std::string("1"));

        QVERIFY(!parseGestureTrigger("+k:").has_value());
        QVERIFY(!parseGestureTrigger("+k:Esc").has_value());
        QVERIFY(!parseGestureTrigger("+k:Ctrl").has_value());
        QVERIFY(!parseGestureTrigger("r:+l+k:Q").has_value());
        QVERIFY(!parseGestureTrigger("bad:+k:Q").has_value());
        QVERIFY(!parseGestureTrigger("l:+k:Q").has_value());

        QCOMPARE(formatGestureTrigger(MouseButton::Any, "", MouseButton::Any, 0, "q"), std::string("+k:Q"));
        QCOMPARE(formatGestureTrigger(MouseButton::Right, "", MouseButton::Any, 0, "Space"), std::string("r:+k:Space"));
        QCOMPARE(formatGestureTrigger(MouseButton::Middle, "D", MouseButton::Any, kModCtrl, "F2"), std::string("ctrl:m:D+k:F2"));
        QVERIFY(formatGestureTrigger(MouseButton::Right, "", MouseButton::Left, 0, "Q").empty());
        QVERIFY(formatGestureTrigger(MouseButton::Right, "", MouseButton::Any, 0, "Esc").empty());

        QCOMPARE(gestureBadge("+k:Q", true), std::wstring(L"+Q"));
        QCOMPARE(gestureBadge("r:+k:Q", true), std::wstring(L"右+Q"));
        QCOMPARE(gestureBadge("r:+k:Q", false), std::wstring(L"R+Q"));
        QCOMPARE(gestureBadge("m:+k:Space", true), std::wstring(L"中+Space"));
        QCOMPARE(gestureBadge("D+k:Q", true), std::wstring(L"\x2193+Q"));
        QCOMPARE(gestureBadge("shift:r:+k:Q", true), std::wstring(L"Shift 右+Q"));

        std::vector<Rule> rules {
            doing("+k:Q", Builtin::CloseTab),
            doing("r:+k:Q", Builtin::Close),
            doing("D+k:W", Builtin::ReopenTab),
            doing("shift:+k:E", Builtin::Refresh),
        };
        QVERIFY(anyKeyChord(rules));
        QVERIFY(!anyKeyChord(defaultRules()));

        const Context rightPlain {.program = L"chrome.exe", .button = MouseButton::Right};
        const Context middlePlain {.program = L"chrome.exe", .button = MouseButton::Middle};
        QCOMPARE(match(rules, "+k:Q", rightPlain)->action.builtin, Builtin::Close); // button-specific wins
        QCOMPARE(match(rules, "+k:Q", middlePlain)->action.builtin, Builtin::CloseTab);
        QVERIFY(chordKeyMatches(rules, "", "Q", rightPlain));
        QVERIFY(chordKeyMatches(rules, "D", "W", rightPlain));
        QVERIFY(!chordKeyMatches(rules, "", "X", rightPlain));
        QVERIFY(modifiersMatter(rules, kModShift, MouseButton::Right, L"chrome.exe"));

        const auto roundTrip = parseRules(rulesJson(rules));
        QVERIFY(roundTrip.has_value());
        QVERIFY(*roundTrip == rules);
        const auto canonicalized = parseRules(R"({"version":2,"rules":[{"on":"r:+k:space","do":"search"}]})");
        QVERIFY(canonicalized && canonicalized->size() == 1 && (*canonicalized)[0].on == "r:+k:Space");
    }

    void keyChordsSessionAndDrain()
    {
        Settings settings;
        settings.buttons = {MouseButton::Right, MouseButton::Middle};
        settings.rules = {
            doing("r:+k:Q", Builtin::CloseTab),
            doing("r:D+k:W", Builtin::ReopenTab),
            doing("DR", Builtin::Close),
        };
        const Context rightCtx {.program = L"chrome.exe", .button = MouseButton::Right};
        const Context middleCtx {.program = L"chrome.exe", .button = MouseButton::Middle};

        // No key-chord rules for Middle -> wantsKeyHook() stays false (zero keyboard hook overhead).
        GestureSession session;
        auto down = session.onButtonDown(MouseButton::Middle, 100, 100, 6, 24, true, settings, middleCtx);
        QVERIFY(down.swallow);
        QVERIFY(!session.wantsKeyHook());
        QVERIFY(!session.hasSwallowedKeys());
        session.reset();

        // Right has key-chord rules: wantsKeyHook() is true, hold timer enters Held instead of Through.
        down = session.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, rightCtx);
        QVERIFY(down.swallow);
        QVERIFY(session.wantsKeyHook());
        auto hold = session.onHoldTimer();
        QCOMPARE(hold.event, SessionResult::Event::None);
        QCOMPARE(session.state(), GestureSession::State::Held);

        // Unbound key passes through untouched; pre-held key (wasDown=true) also passes through.
        auto unbound = session.onKeyDown('X', false, settings, rightCtx);
        QVERIFY(!unbound.swallow);
        QVERIFY(!session.hasSwallowedKeys());
        auto preHeld = session.onKeyDown('Q', true, settings, rightCtx);
        QVERIFY(!preHeld.swallow);

        // Press Q -> swallows, shows HUD move; auto-repeat swallowed without re-emitting; release Q -> fires End and enters Rocked.
        auto qDown = session.onKeyDown('Q', false, settings, rightCtx);
        QVERIFY(qDown.swallow);
        QVERIFY(qDown.startBeforeMove);
        QCOMPARE(qDown.event, SessionResult::Event::Move);
        QCOMPARE(qDown.gesture, std::string("+k:Q"));
        QVERIFY(session.hasSwallowedKeys());

        auto qRepeat = session.onKeyDown('Q', true, settings, rightCtx);
        QVERIFY(qRepeat.swallow);
        QCOMPARE(qRepeat.event, SessionResult::Event::None);

        auto qUp = session.onKeyUp('Q');
        QVERIFY(qUp.swallow);
        QCOMPARE(qUp.event, SessionResult::Event::End);
        QCOMPARE(qUp.gesture, std::string("+k:Q"));
        QCOMPARE(session.state(), GestureSession::State::Rocked);
        QVERIFY(!session.hasSwallowedKeys());

        // Tap Q a second time while still holding Right -> fires again cleanly!
        auto qDown2 = session.onKeyDown('Q', false, settings, rightCtx);
        QVERIFY(qDown2.swallow && qDown2.startBeforeMove && qDown2.event == SessionResult::Event::Move);
        auto qUp2 = session.onKeyUp('Q');
        QVERIFY(qUp2.swallow && qUp2.event == SessionResult::Event::End && qUp2.gesture == "+k:Q");

        // Release Right -> swallowed (no context menu), back to Idle, no hook needed.
        auto rUp = session.onButtonUp(MouseButton::Right, 100, 100);
        QVERIFY(rUp.swallow);
        QCOMPARE(rUp.event, SessionResult::Event::None);
        QCOMPARE(session.state(), GestureSession::State::Idle);
        QVERIFY(!session.wantsKeyHook());
        QVERIFY(!session.hasSwallowedKeys());

        // Reverse release order: hold Right, press Q, release Right BEFORE Q -> fires on Right up,
        // keeps Q swallowed in drain state until Q up arrives, does not swallow unrelated keys while draining.
        QVERIFY(session.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, rightCtx).swallow);
        QVERIFY(session.onKeyDown('Q', false, settings, rightCtx).swallow);
        auto rUpEarly = session.onButtonUp(MouseButton::Right, 100, 100);
        QVERIFY(rUpEarly.swallow);
        QCOMPARE(rUpEarly.event, SessionResult::Event::End);
        QCOMPARE(rUpEarly.gesture, std::string("+k:Q"));
        QVERIFY(!session.wantsKeyHook());
        QVERIFY(session.hasSwallowedKeys());
        QVERIFY(!session.onKeyDown('A', false, settings, rightCtx).swallow); // new key during drain passes through
        QVERIFY(session.onKeyDown('Q', true, settings, rightCtx).swallow); // repeat of drained key still swallowed
        auto qUpDrain = session.onKeyUp('Q');
        QVERIFY(qUpDrain.swallow);
        QCOMPARE(qUpDrain.event, SessionResult::Event::None); // already fired on Right up
        QVERIFY(!session.hasSwallowedKeys());

        // Stroke + key chord (D+k:W).
        QVERIFY(session.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, rightCtx).swallow);
        for (int y = 110; y <= 200; y += 10)
            session.onMove(100, y);
        auto wDown = session.onKeyDown('W', false, settings, rightCtx);
        QVERIFY(wDown.swallow);
        QCOMPARE(wDown.event, SessionResult::Event::Move);
        QCOMPARE(wDown.gesture, std::string("D+k:W"));
        auto wUp = session.onKeyUp('W');
        QVERIFY(wUp.swallow && wUp.event == SessionResult::Event::End && wUp.gesture == "D+k:W");
        QVERIFY(session.onButtonUp(MouseButton::Right, 100, 200).swallow);

        // Esc cancels an active session and swallows both Esc down and Esc up.
        QVERIFY(session.onButtonDown(MouseButton::Right, 100, 100, 6, 24, true, settings, rightCtx).swallow);
        auto escDown = session.onKeyDown(VK_ESCAPE, false, settings, rightCtx);
        QVERIFY(escDown.swallow);
        QCOMPARE(escDown.event, SessionResult::Event::Cancel);
        QCOMPARE(session.state(), GestureSession::State::Canceled);
        QVERIFY(session.hasSwallowedKeys());
        QVERIFY(session.onKeyUp(VK_ESCAPE).swallow);
        QVERIFY(!session.hasSwallowedKeys());
        QVERIFY(session.onButtonUp(MouseButton::Right, 100, 100).swallow);
    }
};

QTEST_GUILESS_MAIN(GesturesTest)
#include "tst_gestures.moc"
