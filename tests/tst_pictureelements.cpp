// What PictureElements finds in pictures drawn here (buttons, cards, pictures,
// text, panes; nothing in noise), how it joins the window list, and reading in
// the background.

#include "PictureElements.h"

#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QTest>

using namespace ws::capture;

namespace {

QImage blank(QColor background = QColor(245, 245, 245), QSize size = QSize(1200, 800))
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(background);
    return image;
}

void box(QPainter& p, const QRect& r, QColor fill, int radius = 0, QColor border = {})
{
    p.setRenderHint(QPainter::Antialiasing, radius > 0);
    p.setBrush(fill);
    p.setPen(border.isValid() ? QPen(border, 1) : QPen(Qt::NoPen));
    const QRectF outline = border.isValid() ? QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5) : QRectF(r);
    if (radius > 0)
        p.drawRoundedRect(outline, radius, radius);
    else
        p.drawRect(outline);
}

// A row of letters without a font: an H each, 8 pixels wide, 11 apart.
QRect words(QPainter& p, QPoint at, int letters, int height = 14, QColor ink = QColor(20, 20, 20))
{
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int i = 0; i < letters; ++i) {
        const int x = at.x() + i * 11;
        p.fillRect(x, at.y(), 2, height, ink);
        p.fillRect(x + 6, at.y(), 2, height, ink);
        p.fillRect(x + 2, at.y() + height / 2 - 1, 4, 2, ink);
    }
    return QRect(at.x(), at.y(), letters * 11 - 3, height);
}

bool close(const QRect& found, const QRect& wanted, int slack = 2)
{
    return std::abs(found.left() - wanted.left()) <= slack && std::abs(found.top() - wanted.top()) <= slack
        && std::abs(found.right() - wanted.right()) <= slack && std::abs(found.bottom() - wanted.bottom()) <= slack;
}

QByteArray shown(const std::vector<QRect>& chain)
{
    QString s;
    for (const QRect& r : chain)
        s += QStringLiteral("[%1,%2 %3x%4] ").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
    return s.toUtf8();
}

#define VERIFY_RECT(chain, i, wanted)                                                                                  \
    QVERIFY2(chain.size() > i && close(chain[i], wanted), shown(chain).constData())

} // namespace

class TestPictureElements : public QObject {
    Q_OBJECT

private slots:
    void aButtonIsOnePickWithItsLabel()
    {
        QImage image = blank();
        const QRect button(100, 100, 120, 40);
        QPainter p(&image);
        box(p, button, QColor(31, 136, 61), 5);
        words(p, {133, 113}, 5, 14, Qt::white);
        p.end();
        const PictureElements found = PictureElements::read(image, image.rect(), 1.0);
        const auto onLabel = found.at({150, 120});
        VERIFY_RECT(onLabel, 0, button);
        const auto beside = found.at({105, 120});
        VERIFY_RECT(beside, 0, button);
    }

    void aCardHoldsItsPictureAndText()
    {
        QImage image = blank(Qt::white);
        const QRect card(100, 100, 420, 300);
        const QRect picture(120, 120, 160, 100);
        QPainter p(&image);
        box(p, card, Qt::white, 8, QColor(200, 205, 210));
        box(p, picture, QColor(9, 105, 218), 6);
        QRect paragraph;
        for (int row = 0; row < 3; ++row)
            paragraph |= words(p, {120, 260 + row * 22}, row == 2 ? 18 : 30);
        p.end();
        const PictureElements found = PictureElements::read(image, image.rect(), 1.0);
        const auto onPicture = found.at(picture.center());
        VERIFY_RECT(onPicture, 0, picture);
        VERIFY_RECT(onPicture, 1, card);
        // Rows close under each other are one block, not a line each.
        const auto onText = found.at({200, 289});
        VERIFY_RECT(onText, 0, paragraph);
        VERIFY_RECT(onText, 1, card);
        const auto beside = found.at({480, 150});
        VERIFY_RECT(beside, 0, card);
    }

    void aSideBarAndARuleSplitAWindow()
    {
        QImage image = blank();
        QPainter p(&image);
        box(p, {0, 0, 220, 800}, QColor(232, 231, 231));
        p.fillRect(220, 60, 980, 1, QColor(214, 214, 214));
        p.end();
        const PictureElements found = PictureElements::read(image, image.rect(), 1.0);
        const auto side = found.at({100, 400});
        VERIFY_RECT(side, 0, QRect(0, 0, 220, 800));
        const auto head = found.at({600, 30});
        VERIFY_RECT(head, 0, QRect(220, 0, 980, 60));
        const auto body = found.at({600, 400});
        VERIFY_RECT(body, 0, QRect(220, 61, 980, 739));
    }

    void aFaintBlockIsSeen()
    {
        QImage image = blank(Qt::white);
        const QRect code(100, 100, 500, 150); // GitHub's code block grey
        QPainter p(&image);
        box(p, code, QColor(246, 248, 250), 6);
        p.end();
        const auto found = PictureElements::read(image, image.rect(), 1.0).at(code.center());
        VERIFY_RECT(found, 0, code);
    }

    void aKeyCapDoesNotCutItsFieldInTwo()
    {
        QImage image = blank(Qt::black);
        const QRect field(100, 100, 300, 36);
        const QRect keyCap(362, 106, 28, 24);
        QPainter p(&image);
        box(p, field, Qt::black, 6, QColor(61, 68, 77));
        box(p, keyCap, Qt::black, 4, QColor(61, 68, 77));
        p.end();
        const auto found = PictureElements::read(image, image.rect(), 1.0).at({150, 118});
        VERIFY_RECT(found, 0, field);
    }

    void sizesGoByTheScale()
    {
        QImage image = blank();
        const QRect button(150, 150, 180, 60); // 120 x 40 at 150 %
        QPainter p(&image);
        box(p, button, QColor(0, 120, 212), 8);
        p.end();
        const auto found = PictureElements::read(image, image.rect(), 1.5).at(button.center());
        VERIFY_RECT(found, 0, button);
    }

    void noiseIsNothing()
    {
        QImage image(600, 400, QImage::Format_RGB32);
        QRandomGenerator random(7);
        for (int y = 0; y < image.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x)
                line[x] = random.generate() | 0xFF000000u;
        }
        const auto found = PictureElements::read(image, image.rect(), 1.0).at({300, 200});
        QVERIFY2(found.empty(), shown(found).constData());
    }

    // Only the window's part of the screen is read, and answers are in the
    // picture's own pixels; the area itself is not an element.
    void onlyTheAreaAskedFor()
    {
        QImage image = blank();
        const QRect button(600, 100, 120, 40);
        QPainter p(&image);
        box(p, button, QColor(31, 136, 61), 5);
        p.end();
        const QRect area(500, 0, 700, 800);
        const PictureElements found = PictureElements::read(image, area, 1.0);
        const auto there = found.at(button.center());
        VERIFY_RECT(there, 0, button);
        QVERIFY(found.at({900, 500}).empty());
        QVERIFY(found.at({100, 100}).empty()); // outside the area
        QVERIFY(PictureElements::read(image, QRect(2000, 0, 10, 10), 1.0).at({2001, 1}).empty());
        QVERIFY(PictureElements::read(QImage(), QRect(0, 0, 10, 10), 1.0).at({1, 1}).empty());
    }

    void elementsGoInsideTheSmallestOfTheChain()
    {
        const QRect screen(0, 0, 1920, 1080);
        const QRect window(100, 100, 1200, 800);
        const QRect page(100, 180, 1200, 720); // a browser's page, a child window
        const QRect card(200, 300, 400, 300);
        const QRect picture(220, 320, 200, 120);
        const std::vector<QRect> chain {page, window, screen};
        // In front, innermost first; what is as big as the page or sticks out of it is left out.
        QCOMPARE(withElements(chain, {picture, card, page.adjusted(1, 1, -1, -1), window}, 1.0),
            (std::vector<QRect> {picture, card, page, window, screen}));
        QCOMPARE(withElements(chain, {}, 1.0), chain);
        // A button or a field the window listed stays the pick.
        for (const QRect control : {QRect(200, 300, 200, 80), QRect(200, 300, 800, 40)}) {
            const std::vector<QRect> own {control, window, screen};
            QCOMPARE(withElements(own, {control.adjusted(20, 8, -20, -8)}, 1.0), own);
        }
    }

    void readInTheBackgroundOnce()
    {
        QImage image = blank();
        const QRect button(100, 100, 120, 40);
        QPainter p(&image);
        box(p, button, QColor(31, 136, 61), 5);
        p.end();
        int ready = 0;
        ElementReader reader(this, [&ready] { ++ready; });
        QVERIFY(reader.at(image, image.rect(), 1.0, button.center()).empty()); // being read
        QVERIFY(reader.at(image, image.rect(), 1.0, button.center()).empty()); // not twice
        QTRY_COMPARE(ready, 1);
        const auto found = reader.at(image, image.rect(), 1.0, button.center());
        VERIFY_RECT(found, 0, button);
        QTest::qWait(50);
        QCOMPARE(ready, 1);
        // After forget() it is read again, and an answer on its way is dropped.
        reader.forget();
        QVERIFY(reader.at(image, image.rect(), 1.0, button.center()).empty());
        reader.forget();
        QTest::qWait(300);
        QCOMPARE(ready, 1);
    }
};

QTEST_GUILESS_MAIN(TestPictureElements)

#include "tst_pictureelements.moc"
