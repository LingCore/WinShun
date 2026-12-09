#include "Clothesline.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws::capture;

namespace {

constexpr qint64 kNoon = 1796558400000; // 2026-12-06 12:00:00 UTC

// A picture's files as the plugin writes them: the picture, its thumbnail, its project.
line::Item hang(line::Store& store, QSize size, qint64 ms, bool project = false)
{
    line::Item item = store.reserve(size, project, ms);
    QImage picture(size, QImage::Format_ARGB32_Premultiplied);
    picture.fill(Qt::darkCyan);
    if (!picture.save(item.file, "PNG") || !line::thumbnail(picture).save(item.thumb, "PNG"))
        return {};
    if (project) {
        QFile out(item.project);
        if (!out.open(QIODevice::WriteOnly) || out.write("project") != 7)
            return {};
    }
    store.add(item);
    return item;
}

QList<quint64> ids(const QList<line::Item>& items)
{
    QList<quint64> result;
    for (const line::Item& item : items)
        result.append(item.id);
    return result;
}

} // namespace

class ClotheslineTest : public QObject {
    Q_OBJECT

private slots:
    // ---- the geometry ----

    // The rope hangs from both edges, lowest in the middle, and no lower on
    // a very wide screen than on a wide one.
    void ropeHangsFromTheEdges()
    {
        QCOMPARE(line::ropeY(0, 1920), double(line::kRopeTop));
        QCOMPARE(line::ropeY(1920, 1920), double(line::kRopeTop));
        QCOMPARE(line::ropeY(960, 1920), line::kRopeTop + line::sag(1920));
        QVERIFY(line::ropeY(480, 1920) < line::ropeY(960, 1920));
        QCOMPARE(line::ropeY(480, 1920), line::ropeY(1440, 1920));
        QCOMPARE(line::sag(5120), line::sag(3840));
        QVERIFY(line::sag(1280) < line::sag(1920));
        QCOMPARE(line::ropeY(100, 0), double(line::kRopeTop)); // no screen yet: no division by nothing
    }

    // Room for all: kPitch apart about the middle. Not enough: closer, the
    // outermost cards whole on the screen.
    void cardsStayOnTheScreen()
    {
        QVERIFY(line::centres(0, 1920).isEmpty());
        QCOMPARE(line::centres(1, 1920), QList<double> {960});
        const QList<double> three = line::centres(3, 1920);
        QCOMPARE(three, (QList<double> {960 - line::kPitch, 960, 960 + line::kPitch}));

        const double card = line::kThumbWidth + 2 * line::kInset;
        for (const double width : {1280.0, 1366.0, 1707.0, 1920.0}) {
            for (const int count : {12, 20, 32}) {
                const QList<double> xs = line::centres(count, width);
                QCOMPARE(xs.size(), count);
                QVERIFY2(xs.first() - card / 2 >= line::kSideMargin - 0.001, qPrintable(u"%1 at %2"_s.arg(count).arg(width)));
                QVERIFY(xs.last() + card / 2 <= width - line::kSideMargin + 0.001);
                QVERIFY(std::ranges::is_sorted(xs));
                QCOMPARE(xs.first() + xs.last(), width); // about the middle
            }
        }
        // A screen narrower than one card: all in the middle, none off it by more than the card.
        QCOMPARE(line::centres(4, 120), (QList<double> {60, 60, 60, 60}));
    }

    // A card taken down while the line is down: the next one comes to where
    // it hung, under the pointer (the one before it when it was the last),
    // and the others keep to the places there were instead of all moving
    // to the middle again.
    void theNextCardComesUnderThePointer()
    {
        const QList<double> four = line::centres(4, 1920);
        QCOMPARE(line::centresWithout(four, 0), four.first(3));
        QCOMPARE(line::centresWithout(four, 1), four.first(3)); // the 3rd where the 2nd hung
        QCOMPARE(line::centresWithout(four, 3), four.last(3)); // the 3rd where the 4th hung
        QCOMPARE(line::centresWithout({960}, 0), QList<double> {});
        QCOMPARE(line::centresWithout(four, 7), four); // no such card: as they are
        QCOMPARE(line::centresWithout(four, -1), four);
    }

    // The pointer on the last card's 取下: with that card gone the cards
    // left are somewhere else, and the pointer that has not moved is not
    // "away". The line stays until the pointer leaves where it was, or
    // comes to the cards that are left.
    void staysWhereACardWasTakenDown()
    {
        const QRect monitor(0, 0, 1920, 1080);
        const auto cardsAt = [](const QList<double>& xs, int width) {
            std::vector<QRect> cards;
            for (const double x : xs)
                cards.push_back(QRect(int(x) - width / 2, 20, width, 120));
            return cards;
        };
        const std::vector<QRect> three = cardsAt(line::centres(3, 1920), 160);
        const QPoint onClose(three[2].right() - 10, three[2].top() + 30);
        const QRect before = line::reachZone(three, monitor, 1.0);
        QVERIFY(before.contains(onClose));
        QCOMPARE(before.top(), 0); // up to the top of the screen
        QVERIFY(before.contains(three[0].topLeft() - QPoint(line::kReach - 1, 0)));
        QVERIFY(!before.contains(three[0].topLeft() - QPoint(line::kReach + 1, 0)));

        // The two left, small ones, even where the taken one hung: the pointer is past their reach.
        const std::vector<QRect> two = cardsAt(line::centresWithout(line::centres(3, 1920), 2), 60);
        const QRect after = line::reachZone(two, monitor, 1.0);
        QVERIFY(!after.contains(onClose));

        line::TakenWatch watch;
        QVERIFY(!watch.at(onClose, after)); // nothing was taken: away
        watch.taken(before);
        QVERIFY(watch.at(onClose, after));
        QVERIFY(watch.at(onClose + QPoint(3, 2), after)); // still there
        QVERIFY(watch.at(two[1].center(), after)); // came to a card that is left
        QVERIFY(!watch.at(onClose, after)); // and went back to the empty place: away now
        watch.taken(before);
        QVERIFY(!watch.at(QPoint(960, 600), after)); // left the line altogether
        QVERIFY(!watch.at(onClose, after));
        watch.taken(before);
        watch.reset();
        QVERIFY(!watch.at(onClose, after));

        // Nothing hangs: where the hint is, in the middle under the top edge.
        const QRect empty = line::reachZone({}, monitor, 1.0);
        QVERIFY(empty.contains(QPoint(960, 40)));
        QVERIFY(!empty.contains(QPoint(100, 40)));
    }

    // One picture hangs, at the middle; the pointer rests at the top edge
    // well to its left, still in the band that brings the line down. From
    // there the line is not "left": it went back up after a moment and the
    // pointer, still resting, brought it down again, over and over (GitHub
    // #620). Where it was called from and the way to the cards are at the line.
    void staysWhereTheEdgeBroughtItDown()
    {
        const QRect monitor(0, 0, 1920, 1080);
        const QRect band = line::restBand(monitor, 1.0, false);
        const std::vector<QRect> one {QRect(960 - 80, 20, 160, 120)};
        const QRect zone = line::reachZone(one, monitor, 1.0);
        for (const QPoint at : {QPoint(band.left() + 4, 0), QPoint(band.right() - 4, 0)}) {
            QVERIFY(band.contains(at));
            QVERIFY(!zone.contains(at)); // what went wrong
            const QRect way = line::approachZone(at, zone, 1.0);
            QVERIFY(way.contains(zone));
            QCOMPARE(way.top(), zone.top());
            QCOMPARE(way.bottom(), zone.bottom());
            for (int i = 0; i <= 20; ++i) // straight to the card
                QVERIFY(way.contains(at + (one[0].center() - at) * i / 20));
            const int aside = at.x() < 960 ? -1 : 1;
            QVERIFY(way.contains(at + QPoint(aside * (line::kReach - 1), 0))); // a hand that trembles
            QVERIFY(!way.contains(at + QPoint(aside * (line::kReach + 2), 0)));
            QVERIFY(!way.contains(QPoint(at.x(), zone.bottom() + 1))); // down into the program under it

            line::EdgeWatch edge;
            line::TakenWatch here;
            line::AwayWatch away;
            QVERIFY(!edge.feed({at, false, 0, band}));
            QVERIFY(edge.feed({at, false, line::EdgeWatch::kRestMs, band})); // down
            here.taken(way);
            for (qint64 ms = 300; ms < 3300; ms += 33)
                QVERIFY2(!away.feed(here.at(at, zone), false, ms), "went back up under a pointer that rests");
            QVERIFY(here.at(one[0].center(), zone)); // came to the card
            QVERIFY(!here.at(at, zone)); // and back to the edge, aside: away as ever
            QVERIFY(!away.feed(false, false, 4000));
            QVERIFY(away.feed(false, false, 4000 + line::AwayWatch::kAwayMs));

            here.taken(way);
            QVERIFY(!here.at(QPoint(at.x(), 600), zone)); // left downwards: away at once
            QVERIFY(!here.at(at, zone));
        }
        // Called from over the cards: nothing to add. On a larger scale the reach is larger.
        QCOMPARE(line::approachZone(QPoint(960, 0), zone, 1.0), zone);
        QCOMPARE(line::approachZone(QPoint(100, 0), zone, 2.0).left(), 100 - 2 * line::kReach);
        QVERIFY(line::approachZone(QPoint(100, 0), QRect(), 1.0).isNull());
    }

    // The window holds the lowest card whatever the screen's width.
    void panelHoldsTheLowestCard()
    {
        for (const double width : {800.0, 1920.0, 5120.0}) {
            const double lowest = line::ropeY(width / 2, width) + 8 + line::kThumbHeight + 2 * line::kInset;
            QVERIFY(line::panelHeight(width) >= lowest + line::kBelowCards);
        }
    }

    // The window is a whole number of logical px each way at every scale
    // Windows offers, never wider than the monitor.
    void windowIsWholeLogicalPixels()
    {
        QCOMPARE(line::windowPixels(QSize(1920, 1080), 1.0), QSize(1920, line::panelHeight(1920)));
        QCOMPARE(line::windowPixels(QSize(2560, 1440), 1.5).width(), 2559); // 1706 logical: 1707 would be 2560.5
        for (const double scale : {1.0, 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0, 3.5}) {
            for (const QSize monitor : {QSize(1366, 768), QSize(1920, 1080), QSize(2560, 1440), QSize(3840, 2160), QSize(1080, 1920)}) {
                const QSize pixels = line::windowPixels(monitor, scale);
                const double width = pixels.width() / scale;
                const double height = pixels.height() / scale;
                const QByteArray what = u"%1 at %2"_s.arg(monitor.width()).arg(scale).toUtf8();
                QVERIFY2(std::abs(width - std::round(width)) < 1e-9 && std::abs(height - std::round(height)) < 1e-9, what);
                QVERIFY2(pixels.width() <= monitor.width() && pixels.width() > monitor.width() - 4 * scale, what);
                QVERIFY2(height >= line::panelHeight(width) && height < line::panelHeight(width) + 4, what);
            }
        }
        QVERIFY(line::windowPixels(QSize(), 1.5).isEmpty());
    }

    void thumbnailsFitTheBox_data()
    {
        QTest::addColumn<QSize>("picture");
        QTest::addColumn<double>("dpr");
        QTest::addColumn<QSize>("expected");
        QTest::newRow("smaller: as it is") << QSize(120, 80) << 1.0 << QSize(120, 80);
        QTest::newRow("wide") << QSize(1520, 400) << 1.0 << QSize(152, 40);
        QTest::newRow("tall") << QSize(400, 2080) << 1.0 << QSize(20, 104);
        QTest::newRow("screen at 150%") << QSize(2560, 1440) << 1.5 << QSize(228, 128);
        QTest::newRow("exactly the box at 150%") << QSize(228, 156) << 1.5 << QSize(228, 156);
        QTest::newRow("a long screenshot keeps a pixel") << QSize(800, 400000) << 1.0 << QSize(1, 104);
        QTest::newRow("nothing") << QSize(0, 10) << 1.0 << QSize();
    }
    void thumbnailsFitTheBox()
    {
        QFETCH(QSize, picture);
        QFETCH(double, dpr);
        QFETCH(QSize, expected);
        QCOMPARE(line::thumbPixels(picture, dpr), expected);
    }

    // GitHub #596: a picture rested on, at its own size under its card.
    void largerPictureGoesUnderItsCard()
    {
        const QRect monitor(0, 0, 2560, 1600);
        const double scale = 1.5;
        const int margin = int(std::lround(line::kZoomMargin * scale));
        const int below = int(std::lround(line::kZoomBelowCard * scale));
        const QRect card(1200, 60, 160, 240);
        // One that fits: its own pixels, its middle under the card's.
        QRect at = line::zoomRect(QSize(800, 600), card, monitor, scale);
        QCOMPARE(at.size(), QSize(800, 600));
        QCOMPARE(at.top(), card.bottom() + 1 + below);
        QCOMPARE(at.center().x(), card.center().x());
        // A whole screen's: fitted into the room under the card, its shape kept.
        at = line::zoomRect(QSize(2560, 1600), card, monitor, scale);
        QCOMPARE(at.bottom(), monitor.bottom() - margin);
        QVERIFY(qAbs(at.width() * 1600 - at.height() * 2560) <= 2560);
        QVERIFY(at.width() < 2560 && at.left() >= margin && at.right() <= monitor.right() - margin);
        // By a card at the screen's side: kept on the monitor.
        at = line::zoomRect(QSize(800, 600), QRect(80, 60, 160, 240), monitor, scale);
        QCOMPARE(at.left(), margin);
        at = line::zoomRect(QSize(800, 600), QRect(2300, 60, 160, 240), monitor, scale);
        QCOMPARE(at.right(), monitor.right() - margin);
        // On a monitor that is not the first: in its own place.
        at = line::zoomRect(QSize(800, 600), card.translated(-2560, 300), monitor.translated(-2560, 300), scale);
        QCOMPARE(at, line::zoomRect(QSize(800, 600), card, monitor, scale).translated(-2560, 300));
        // What the card shows whole already, or nearly: nothing larger to show.
        QVERIFY(line::zoomRect(QSize(40, 30), card, monitor, scale).isNull());
        QVERIFY(line::zoomRect(line::thumbPixels(QSize(240, 160), scale), card, monitor, scale).isNull());
        // No room under the card (a monitor hardly taller than the line), and nothing to show.
        QVERIFY(line::zoomRect(QSize(800, 600), card, QRect(0, 0, 2560, 360), scale).isNull());
        QVERIFY(line::zoomRect(QSize(), card, monitor, scale).isNull());
    }

    void keptThumbnailIsSharpAtThreeTimes()
    {
        QImage screen(3840, 2160, QImage::Format_ARGB32_Premultiplied);
        screen.fill(Qt::white);
        const QImage thumb = line::thumbnail(screen);
        QCOMPARE(thumb.size(), QSize(line::kThumbWidth * 3, 257)); // 456 wide, 16:9
        QImage small(60, 40, QImage::Format_ARGB32_Premultiplied);
        small.fill(Qt::white);
        QCOMPARE(line::thumbnail(small).size(), QSize(60, 40)); // never enlarged
        QVERIFY(line::thumbnail(QImage()).isNull());
    }

    // The card is the picture and its frame, on whole device pixels; a tiny
    // picture's card is still large enough to take hold of. It hangs from the rope.
    void cardsHangFromTheRope()
    {
        QCOMPARE(line::cardSize(QSize(2560, 1440), 1.0), QSizeF(152 + 8, 86 + 8));
        const QSizeF at150 = line::cardSize(QSize(2560, 1440), 1.5);
        QCOMPARE(at150, QSizeF(228 / 1.5 + 8, 128 / 1.5 + 8)); // the frame: 6 px each side
        QCOMPARE(at150.width() * 1.5, 240.0);
        QCOMPARE(line::cardSize(QSize(8, 8), 1.0), QSizeF(line::kThumbFloorWidth + 8, line::kThumbFloorHeight + 8));
        QVERIFY(line::cardSize(QSize(), 1.0).isEmpty());
        for (const double scale : {1.0, 1.25, 1.5, 1.75, 2.0, 2.5}) {
            const QSizeF card = line::cardSize(QSize(1000, 700), scale);
            QVERIFY2(qFuzzyCompare(card.width() * scale, std::round(card.width() * scale)), qPrintable(QString::number(scale)));
            QVERIFY(qFuzzyCompare(card.height() * scale, std::round(card.height() * scale)));
        }
        const QRectF rect = line::cardRect(960, 1920, QSizeF(160, 112));
        QCOMPARE(rect, QRectF(880, line::ropeY(960, 1920) + line::kCardBelowRope, 160, 112));

        // 玻璃丝: the picture bare, nearer the thread. Neither style's card is
        // larger or lower than the window and the cards' spacing allow for.
        QCOMPARE(line::cardSize(QSize(2560, 1440), 1.0, line::Style::Glass), QSizeF(152, 86));
        QCOMPARE(line::cardSize(QSize(8, 8), 1.5, line::Style::Glass), QSizeF(line::kThumbFloorWidth, line::kThumbFloorHeight));
        QCOMPARE(line::cardRect(960, 1920, QSizeF(152, 86), line::Style::Glass).top(), line::ropeY(960, 1920) + 3);
        for (const line::Style style : {line::Style::Glass, line::Style::Twine}) {
            const line::Fit fit = line::fit(style);
            QVERIFY(fit.inset <= line::kInset && fit.below <= line::kCardBelowRope);
            QVERIFY(fit.clipAbove < line::kRopeTop); // the clip of a card at the screen's edge is on the screen
            QVERIFY(fit.clipHeight > fit.clipAbove + fit.below); // and reaches the card
        }
        QVERIFY(rect.bottom() + line::kBelowCards <= line::panelHeight(1920));
    }

    // ---- a card held and moved ----

    // Along the rope it changes places; down off the rope its file goes
    // with the pointer. A hand's tremble is neither.
    void aCardPulledAlongOrOut()
    {
        const QPoint pressed(1000, 120);
        using line::Pull;
        QCOMPARE(line::pull(pressed, pressed + QPoint(3, 2), 1.0, 5, false), Pull::None);
        QCOMPARE(line::pull(pressed, pressed + QPoint(6, 3), 1.5, 5, false), Pull::None); // 9 px at 150%: not yet
        QCOMPARE(line::pull(pressed, pressed + QPoint(8, 1), 1.0, 5, false), Pull::Along);
        QCOMPARE(line::pull(pressed, pressed + QPoint(-8, -3), 1.0, 5, false), Pull::Along);
        // Down from the first: out at once, as towards a chat below.
        QCOMPARE(line::pull(pressed, pressed + QPoint(2, 6), 1.0, 5, false), Pull::Out);
        QCOMPARE(line::pull(pressed, pressed + QPoint(-3, 7), 1.0, 5, false), Pull::Out);
        QCOMPARE(line::pull(pressed, pressed + QPoint(5, 6), 1.0, 5, false), Pull::Along); // aslant: along, until it is well under
        // Along already: a drift down is still along, until it is well under where it took hold.
        QCOMPARE(line::pull(pressed, pressed + QPoint(1, 30), 1.0, 5, true), Pull::Along);
        QCOMPARE(line::pull(pressed, pressed + QPoint(300, line::kPullOut), 1.0, 5, true), Pull::Along);
        QCOMPARE(line::pull(pressed, pressed + QPoint(300, line::kPullOut + 1), 1.0, 5, true), Pull::Out);
        QCOMPARE(line::pull(pressed, pressed + QPoint(300, 100), 2.0, 5, true), Pull::Out);
        QCOMPARE(line::pull(pressed, pressed + QPoint(300, 96), 2.0, 5, true), Pull::Along);
        QCOMPARE(line::pull(pressed, pressed + QPoint(300, -400), 1.0, 5, true), Pull::Along); // up: nowhere to drop it
        QCOMPARE(line::pull(pressed, pressed, 1.0, 5, true), Pull::Along); // back where it took hold: still held
        // One alone has no other place: its file, whichever way.
        QCOMPARE(line::pull(pressed, pressed + QPoint(9, 0), 1.0, 1, false), Pull::Out);
        QCOMPARE(line::pull(pressed, pressed + QPoint(2, 1), 1.0, 1, false), Pull::None);
    }

    void aHeldCardTakesTheNearestPlace()
    {
        const QList<double> centres = line::centres(4, 1920);
        QCOMPARE(line::slotAt(centres, centres[0] - 500), 0);
        QCOMPARE(line::slotAt(centres, centres[2] + 10), 2);
        QCOMPARE(line::slotAt(centres, (centres[1] + centres[2]) / 2 - 1), 1);
        QCOMPARE(line::slotAt(centres, (centres[1] + centres[2]) / 2 + 1), 2);
        QCOMPARE(line::slotAt(centres, 5000), 3);
        QCOMPARE(line::slotAt({}, 100), -1);
    }

    // Moved by hand, the row is kept as it is: over a restart, with a new
    // picture at the right, and whatever is kept. What gives way to a new
    // picture is still the oldest, wherever it was moved to.
    void movedCardsStayWhereTheyWerePut()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"line"_s);
        QVERIFY(QDir().mkpath(folder));
        quint64 a = 0, b = 0, c = 0;
        {
            line::Store store(folder);
            store.load();
            store.setLimit(3);
            a = hang(store, QSize(100, 100), kNoon).id;
            b = hang(store, QSize(100, 100), kNoon + 1000).id;
            c = hang(store, QSize(100, 100), kNoon + 2000).id;
            QCOMPARE(ids(store.items()), (QList<quint64> {a, b, c}));
            QVERIFY(store.move(a, 2));
            QCOMPARE(ids(store.items()), (QList<quint64> {b, c, a}));
            QVERIFY(!store.move(a, 2)); // there already
            QVERIFY(!store.move(a, 9)); // past the end is the end
            QVERIFY(!store.move(999, 0));
            QVERIFY(store.move(c, -4)); // before the first is the first
            QCOMPARE(ids(store.items()), (QList<quint64> {c, b, a}));
        }
        line::Store again(folder);
        again.load();
        again.setLimit(3);
        QCOMPARE(ids(again.items()), (QList<quint64> {c, b, a}));
        // Kept: after the others that are kept, at the left; and movable from there like any.
        QVERIFY(again.setKept(a, true));
        QCOMPARE(ids(again.items()), (QList<quint64> {a, c, b}));
        QVERIFY(again.setKept(b, true));
        QCOMPARE(ids(again.items()), (QList<quint64> {a, b, c}));
        QVERIFY(again.move(a, 2));
        QVERIFY(again.setKept(b, false)); // let go of: it stays where it hangs
        QCOMPARE(ids(again.items()), (QList<quint64> {b, c, a}));
        // Two new ones, three loose at most: b is the oldest loose one and goes, though c hangs further left now.
        QVERIFY(again.move(c, 0));
        const quint64 d = hang(again, QSize(100, 100), kNoon + 3000).id;
        QCOMPARE(ids(again.items()), (QList<quint64> {c, b, a, d}));
        const quint64 e = hang(again, QSize(100, 100), kNoon + 4000).id;
        QCOMPARE(ids(again.items()), (QList<quint64> {c, a, d, e}));
        QVERIFY(!QFileInfo::exists(QDir(folder).filePath(u"thumb-%1.png"_s.arg(b))));
    }

    // An index from before the cards could be moved lists them by age, the
    // kept ones anywhere: the row is what it showed then, the kept first.
    void anIndexFromBeforeKeepsItsRow()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"line"_s);
        QVERIFY(QDir().mkpath(folder));
        quint64 a = 0, b = 0, c = 0;
        {
            line::Store store(folder);
            store.load();
            a = hang(store, QSize(100, 100), kNoon).id;
            b = hang(store, QSize(100, 100), kNoon + 1000).id;
            c = hang(store, QSize(100, 100), kNoon + 2000).id;
            QVERIFY(store.move(c, 0)); // not what an old index could say: put back by age below
        }
        const QString index = QDir(folder).filePath(u"index.json"_s);
        QFile file(index);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        QCOMPARE(root.value(u"version"_s).toInt(), 2);
        root.insert(u"version"_s, 1);
        QJsonArray items = root.value(u"items"_s).toArray();
        for (qsizetype i = 0; i < items.size(); ++i) {
            QJsonObject item = items[i].toObject();
            if (quint64(item.value(u"id"_s).toInteger()) == b)
                item.insert(u"kept"_s, true);
            items[i] = item;
        }
        root.insert(u"items"_s, items);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QJsonDocument(root).toJson());
        file.close();

        line::Store store(folder);
        store.load();
        QCOMPARE(ids(store.items()), (QList<quint64> {b, a, c}));
        line::Store again(folder); // written back as the row: the same the next time
        again.load();
        QCOMPARE(ids(again.items()), (QList<quint64> {b, a, c}));
    }

    // ---- when it comes down ----

    void restingAtTheEdgeBringsItDown()
    {
        const QRect monitor(0, 0, 2560, 1440);
        const QRect band = line::restBand(monitor, 1.5, false);
        QCOMPARE(band, QRect(853, 0, 853, 3));
        line::EdgeWatch watch;
        const QPoint at(1280, 0);
        QVERIFY(!watch.feed({at, false, 1000, band}));
        QVERIFY(watch.resting());
        QVERIFY(!watch.feed({at, false, 1000 + line::EdgeWatch::kRestMs - 1, band}));
        QVERIFY(watch.feed({at, false, 1000 + line::EdgeWatch::kRestMs, band}));
        QVERIFY(!watch.resting()); // said once
    }

    // Along the edge towards a tab: the rest starts again each time it has
    // gone further than a hand trembles.
    void passingAlongTheEdgeDoesNot()
    {
        const QRect band = line::restBand(QRect(0, 0, 1920, 1080), 1.0, false);
        line::EdgeWatch watch;
        for (int i = 0; i < 40; ++i)
            QVERIFY(!watch.feed({QPoint(700 + i * 10, 0), false, 1000 + i * 33, band}));
        // It stops (the last step was at 1000 + 39 * 33): 300 ms from there.
        const qint64 stopped = 1000 + 39 * 33;
        QVERIFY(!watch.feed({QPoint(1090, 0), false, stopped + 100, band}));
        QVERIFY(!watch.feed({QPoint(1093, 1), false, stopped + 200, band})); // a tremble
        QVERIFY(!watch.feed({QPoint(1092, 0), false, stopped + line::EdgeWatch::kRestMs - 1, band}));
        QVERIFY(watch.feed({QPoint(1092, 0), false, stopped + line::EdgeWatch::kRestMs, band}));
    }

    // A click at the edge (a tab chosen, a window dragged by its title bar):
    // nothing until the pointer has left the edge and come back.
    void aClickAtTheEdgeIsNotAResting()
    {
        const QRect band = line::restBand(QRect(0, 0, 1920, 1080), 1.0, false);
        line::EdgeWatch watch;
        const QPoint at(960, 0);
        QVERIFY(!watch.feed({at, false, 0, band}));
        QVERIFY(!watch.feed({at, true, 100, band}));
        QVERIFY(!watch.feed({at, false, 200, band}));
        QVERIFY(!watch.feed({at, false, 2000, band}));
        QVERIFY(!watch.feed({QPoint(960, 300), false, 2100, band})); // away
        QVERIFY(!watch.feed({at, false, 2200, band}));
        QVERIFY(watch.feed({at, false, 2200 + line::EdgeWatch::kRestMs, band}));
    }

    // With a key to hold ([Capture] LineKey): the pointer alone at the edge
    // brings nothing down however long it rests; the rest is counted while
    // both are there, whichever came first, and starts again when the key
    // is let go of.
    void withAKeyToHoldTheEdgeAloneDoesNot()
    {
        const QRect band = line::restBand(QRect(0, 0, 1920, 1080), 1.0, false);
        const qint64 rest = line::EdgeWatch::kRestMs;
        const QPoint at(960, 0);
        const auto sample = [&](QPoint pos, qint64 ms, bool key, bool button = false) {
            return line::EdgeWatch::Sample {pos, button, ms, band, 6, key};
        };
        line::EdgeWatch watch;
        // The pointer first: nothing while the key is up.
        QVERIFY(!watch.feed(sample(at, 0, false)));
        QVERIFY(!watch.feed(sample(at, 5000, false)));
        QVERIFY(!watch.resting());
        // The key comes down: from then.
        QVERIFY(!watch.feed(sample(at, 5100, true)));
        QVERIFY(watch.resting());
        QVERIFY(!watch.feed(sample(at, 5100 + rest - 1, true)));
        QVERIFY(watch.feed(sample(at, 5100 + rest, true)));

        // The key first, then the pointer.
        watch.reset();
        QVERIFY(!watch.feed(sample(QPoint(960, 400), 10000, true)));
        QVERIFY(!watch.feed(sample(at, 10100, true)));
        QVERIFY(watch.feed(sample(at, 10100 + rest, true)));

        // Let go of before the rest is over (a Ctrl+C with the pointer left there): nothing, and from the start next time.
        watch.reset();
        QVERIFY(!watch.feed(sample(at, 20000, true)));
        QVERIFY(!watch.feed(sample(at, 20000 + rest - 50, false)));
        QVERIFY(!watch.feed(sample(at, 20000 + rest, true)));
        QVERIFY(!watch.feed(sample(at, 20000 + rest + 100, true)));
        QVERIFY(watch.feed(sample(at, 20000 + 2 * rest, true)));

        // A click at the edge with the key held (Ctrl+click on a tab) is no
        // resting, and letting go of the key and pressing it again there does not make it one.
        watch.reset();
        QVERIFY(!watch.feed(sample(at, 30000, true)));
        QVERIFY(!watch.feed(sample(at, 30100, true, true)));
        QVERIFY(!watch.feed(sample(at, 30200, false)));
        QVERIFY(!watch.feed(sample(at, 30300, true)));
        QVERIFY(!watch.feed(sample(at, 32000, true)));
        QVERIFY(!watch.feed(sample(QPoint(960, 300), 32100, true))); // away
        QVERIFY(!watch.feed(sample(at, 32200, true)));
        QVERIFY(watch.feed(sample(at, 32200 + rest, true)));
    }

    void outsideTheMiddleThirdNothingHappens()
    {
        const QRect monitor(0, 0, 1920, 1080);
        const QRect band = line::restBand(monitor, 1.0, false);
        line::EdgeWatch watch;
        for (const QPoint at : {QPoint(100, 0), QPoint(1800, 0), QPoint(960, 5)}) {
            QVERIFY(!watch.feed({at, false, 0, band}));
            QVERIFY(!watch.feed({at, false, 5000, band}));
            QVERIFY(!watch.resting());
        }
        // No band (a game in full screen, a capture under way): nothing.
        QVERIFY(!watch.feed({QPoint(960, 0), false, 6000, QRect()}));
        QVERIFY(!watch.feed({QPoint(960, 0), false, 9000, QRect()}));
    }

    // A monitor above: the pointer does not stop at the edge, so a few
    // pixels below it count too. A second monitor's own coordinates.
    void bandsOfOtherMonitors()
    {
        QCOMPARE(line::restBand(QRect(0, 0, 1920, 1080), 1.0, true), QRect(640, 0, 640, 6));
        QCOMPARE(line::restBand(QRect(-1920, -200, 1920, 1080), 1.0, false), QRect(-1280, -200, 640, 2));
        QCOMPARE(line::restBand(QRect(0, 0, 3840, 2160), 2.5, false).height(), 5);
        QVERIFY(line::restBand(QRect(), 1.0, false).isNull());
    }

    void goesBackWhenThePointerHasLeft()
    {
        line::AwayWatch watch;
        QVERIFY(!watch.feed(true, false, 0));
        QVERIFY(!watch.feed(false, false, 100)); // just left
        QVERIFY(!watch.feed(false, false, 100 + line::AwayWatch::kAwayMs - 1));
        QVERIFY(watch.feed(false, false, 100 + line::AwayWatch::kAwayMs));
        // Back in time: it stays, and the wait starts over.
        QVERIFY(!watch.feed(false, false, 1000));
        QVERIFY(!watch.feed(true, false, 1300));
        QVERIFY(!watch.feed(false, false, 1400));
        QVERIFY(!watch.feed(false, false, 1400 + line::AwayWatch::kAwayMs - 1));
        QVERIFY(watch.feed(false, false, 1400 + line::AwayWatch::kAwayMs));
    }

    // A menu open, a drag under way, a new picture being shown: it stays.
    void staysWhileHeld()
    {
        line::AwayWatch watch;
        for (qint64 ms = 0; ms < 5000; ms += 100)
            QVERIFY(!watch.feed(false, true, ms));
        QVERIFY(!watch.feed(false, false, 5000));
        QVERIFY(watch.feed(false, false, 5000 + line::AwayWatch::kAwayMs));

        watch.holdUntil(10000);
        QVERIFY(!watch.feed(false, false, 9000));
        QVERIFY(!watch.feed(false, false, 9999));
        QVERIFY(!watch.feed(false, false, 10000));
        QVERIFY(watch.feed(false, false, 10000 + line::AwayWatch::kAwayMs));
    }

    // ---- what hangs ----

    void hangsAndComesBackAfterARestart()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"line"_s);
        QVERIFY(QDir().mkpath(folder));
        quint64 first = 0;
        quint64 second = 0;
        {
            line::Store store(folder);
            store.load();
            QCOMPARE(store.count(), 0);
            const line::Item a = hang(store, QSize(800, 600), kNoon, true);
            const line::Item b = hang(store, QSize(300, 200), kNoon + 5000);
            QVERIFY(a.id != 0 && b.id != 0 && a.id != b.id);
            first = a.id;
            second = b.id;
            QCOMPARE(QFileInfo(a.file).fileName().left(8), u"WinShun_"_s);
            QVERIFY(a.file.endsWith(u".png"_s));
            QVERIFY(!a.project.isEmpty() && b.project.isEmpty());
            QVERIFY(store.setKept(second, true));
        }
        line::Store again(folder);
        again.load();
        QCOMPARE(ids(again.items()), (QList<quint64> {second, first})); // the kept one first
        const line::Item* a = again.find(first);
        QVERIFY(a);
        QCOMPARE(a->size, QSize(800, 600));
        QCOMPARE(a->createdMs, kNoon);
        QVERIFY(QFileInfo(a->file).isFile() && QFileInfo(a->thumb).isFile() && QFileInfo(a->project).isFile());
        QVERIFY(again.find(second)->kept);
        // A new one after the restart gets a number of its own.
        const line::Item c = hang(again, QSize(10, 10), kNoon + 9000);
        QVERIFY(c.id > second);
    }

    // Two pictures within one second: two files, the second not over the first.
    void twoInOneSecondKeepBothFiles()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        const line::Item a = store.reserve(QSize(10, 10), false, kNoon);
        const line::Item b = store.reserve(QSize(10, 10), false, kNoon + 300); // the first is not written yet
        QVERIFY(a.file != b.file);
        QVERIFY(b.file.endsWith(u"_1.png"_s));
        store.discard(a);
        store.discard(b);
        // Given up: the name is free again.
        QCOMPARE(store.reserve(QSize(10, 10), false, kNoon).file, a.file);
    }

    // More than the limit: the oldest that is not kept goes, with its files.
    void theOldestMakesRoom()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        QVERIFY(store.setLimit(3).isEmpty());
        QList<line::Item> hung;
        for (int i = 0; i < 3; ++i)
            hung.append(hang(store, QSize(40, 30), kNoon + i * 2000, i == 0));
        QVERIFY(store.setKept(hung[0].id, true));
        QCOMPARE(store.count(), 3);

        // The fourth and fifth fit beside the kept one: the limit counts the rest.
        hung.append(hang(store, QSize(40, 30), kNoon + 6000));
        QCOMPARE(store.count(), 4);
        hung.append(hang(store, QSize(40, 30), kNoon + 8000));
        QCOMPARE(ids(store.items()), (QList<quint64> {hung[0].id, hung[2].id, hung[3].id, hung[4].id}));
        QVERIFY(!QFileInfo::exists(hung[1].file));
        QVERIFY(!QFileInfo::exists(hung[1].thumb));
        QVERIFY(QFileInfo::exists(hung[0].file) && QFileInfo::exists(hung[0].project));

        // Fewer allowed: what no longer fits is handed back and gone.
        const QList<line::Item> gone = store.setLimit(1);
        QCOMPARE(ids(gone), (QList<quint64> {hung[2].id, hung[3].id}));
        QCOMPARE(ids(store.items()), (QList<quint64> {hung[0].id, hung[4].id}));
        QVERIFY(!QFileInfo::exists(hung[3].file));
    }

    // Let go of, a kept picture stays until a new one needs its place.
    void lettingGoDoesNotDropIt()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        store.setLimit(1);
        const line::Item a = hang(store, QSize(40, 30), kNoon);
        QVERIFY(store.setKept(a.id, true));
        const line::Item b = hang(store, QSize(40, 30), kNoon + 2000);
        QCOMPARE(store.count(), 2);
        QVERIFY(store.setKept(a.id, false));
        QCOMPARE(store.count(), 2); // still there
        QVERIFY(QFileInfo::exists(a.file));
        const line::Item c = hang(store, QSize(40, 30), kNoon + 4000);
        QCOMPARE(ids(store.items()), (QList<quint64> {c.id}));
        QVERIFY(!QFileInfo::exists(a.file) && !QFileInfo::exists(b.file));
        QVERIFY(!store.setKept(999, true)); // not on the line
    }

    void noMoreKeptThanFit()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        store.setLimit(50);
        QList<line::Item> hung;
        for (int i = 0; i <= line::Store::kMaxKept; ++i)
            hung.append(hang(store, QSize(8, 8), kNoon + i * 1000));
        for (int i = 0; i < line::Store::kMaxKept; ++i)
            QVERIFY(store.setKept(hung[i].id, true));
        QVERIFY(!store.setKept(hung.last().id, true));
        QVERIFY(!store.find(hung.last().id)->kept);
    }

    void takingDownRemovesTheFiles()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        const line::Item a = hang(store, QSize(40, 30), kNoon, true);
        const line::Item b = hang(store, QSize(40, 30), kNoon + 2000);
        const line::Item c = hang(store, QSize(40, 30), kNoon + 4000);
        QVERIFY(store.setKept(b.id, true));
        QVERIFY(store.remove(a.id));
        QVERIFY(!store.remove(a.id));
        QVERIFY(!QFileInfo::exists(a.file) && !QFileInfo::exists(a.thumb) && !QFileInfo::exists(a.project));
        store.clear(false);
        QCOMPARE(ids(store.items()), (QList<quint64> {b.id}));
        QVERIFY(!QFileInfo::exists(c.file) && QFileInfo::exists(b.file));
        store.clear(true);
        QCOMPARE(store.count(), 0);
        QVERIFY(!QFileInfo::exists(b.file));
        // Only the index is left in the folder.
        QCOMPARE(QDir(temp.path()).entryList(QDir::Files), QStringList {u"index.json"_s});
    }

    // An index that names a file elsewhere (damaged, or written by someone
    // else): that file is neither shown nor ever deleted.
    void aFileElsewhereIsNeverTouched()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"line"_s);
        const QString elsewhere = temp.filePath(u"elsewhere"_s);
        QVERIFY(QDir().mkpath(folder) && QDir().mkpath(elsewhere));
        const QString precious = QDir(elsewhere).filePath(u"precious.png"_s);
        QImage picture(20, 20, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::red);
        QVERIFY(picture.save(precious, "PNG"));
        QVERIFY(picture.save(QDir(folder).filePath(u"thumb-1.png"_s), "PNG"));
        QVERIFY(picture.save(QDir(folder).filePath(u"stray.png"_s), "PNG")); // not named by the index

        const auto entry = [](int id, const QString& file, const QString& thumb) {
            return QJsonObject {{u"id"_s, id}, {u"file"_s, file}, {u"thumb"_s, thumb}, {u"w"_s, 20}, {u"h"_s, 20}, {u"created"_s, kNoon}};
        };
        const QJsonArray items {entry(1, u"../elsewhere/precious.png"_s, u"thumb-1.png"_s),
            entry(2, QDir::toNativeSeparators(precious), u"thumb-1.png"_s), entry(3, u"gone.png"_s, u"thumb-1.png"_s)};
        QFile index(QDir(folder).filePath(u"index.json"_s));
        QVERIFY(index.open(QIODevice::WriteOnly));
        index.write(QJsonDocument(QJsonObject {{u"version"_s, 1}, {u"items"_s, items}}).toJson());
        index.close();

        line::Store store(folder);
        store.load();
        QCOMPARE(store.count(), 0);
        store.clear(true);
        QVERIFY(QFileInfo::exists(precious));
        QVERIFY(QFileInfo::exists(QDir(folder).filePath(u"stray.png"_s)));
        // discard() of an item that points outside leaves it alone too.
        line::Item outside;
        outside.id = 77;
        outside.file = precious;
        outside.thumb = QDir(elsewhere).filePath(u"precious.png"_s);
        store.discard(outside);
        QVERIFY(QFileInfo::exists(precious));
    }

    // A folder where a file was expected is not removed.
    void aFolderIsNeverRemoved()
    {
        QTemporaryDir temp;
        line::Store store(temp.path());
        line::Item item = store.reserve(QSize(10, 10), false, kNoon);
        QVERIFY(QDir().mkpath(item.file)); // a folder under the picture's name
        QFile inside(QDir(item.file).filePath(u"kept.txt"_s));
        QVERIFY(inside.open(QIODevice::WriteOnly));
        inside.close();
        store.discard(item);
        QVERIFY(QFileInfo(item.file).isDir());
        QVERIFY(QFileInfo::exists(inside.fileName()));
    }

    void anUnreadableIndexIsAnEmptyLine()
    {
        QTemporaryDir temp;
        QFile index(temp.filePath(u"index.json"_s));
        QVERIFY(index.open(QIODevice::WriteOnly));
        index.write("{ not json");
        index.close();
        line::Store store(temp.path());
        store.load();
        QCOMPARE(store.count(), 0);
        const line::Item a = hang(store, QSize(40, 30), kNoon);
        QVERIFY(a.id != 0);
        line::Store again(temp.path());
        again.load();
        QCOMPARE(again.count(), 1);
    }
};

QTEST_GUILESS_MAIN(ClotheslineTest)
#include "tst_clothesline.moc"
