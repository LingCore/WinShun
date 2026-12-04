#include "platform/SelectionMarkPicture.h"

#include <QtTest>

using namespace ws;

// The frame over the file selected in File Explorer (win::SelectionMark).
class SelectionMarkTest : public QObject {
    Q_OBJECT

private slots:
    void lineAlone_data()
    {
        QTest::addColumn<unsigned>("dpi");
        QTest::addColumn<bool>("rounded");
        for (const unsigned dpi : {96u, 120u, 144u, 168u, 192u}) {
            for (const bool rounded : {true, false})
                QTest::addRow("%u%% %s", dpi * 100 / 96, rounded ? "rounded" : "square") << dpi << rounded;
        }
    }

    // GitHub #556: nothing of ours over the file's name and icon. A tint of
    // the accent there made a light Explorer's row darker, the name harder
    // to read.
    void lineAlone()
    {
        QFETCH(unsigned, dpi);
        QFETCH(bool, rounded);
        const QColor accent(0, 95, 184);
        const int line = std::max(1, qRound(dpi / 96.0));
        const QSize size(qRound(260 * dpi / 96.0), qRound(32 * dpi / 96.0));
        const QImage picture = win::selectionMarkPicture(size, dpi, accent, rounded);
        QCOMPARE(picture.size(), size);

        const int midX = size.width() / 2;
        const int midY = size.height() / 2;
        // The line: the accent itself, whole pixels wide, on all four sides.
        for (int at = 0; at < line; ++at) {
            QCOMPARE(picture.pixelColor(midX, at), accent);
            QCOMPARE(picture.pixelColor(midX, size.height() - 1 - at), accent);
            QCOMPARE(picture.pixelColor(at, midY), accent);
            QCOMPARE(picture.pixelColor(size.width() - 1 - at, midY), accent);
        }
        // Inside it nothing at all, right up to the line.
        QCOMPARE(picture.pixelColor(midX, line).alpha(), 0);
        QCOMPARE(picture.pixelColor(midX, size.height() - 1 - line).alpha(), 0);
        QCOMPARE(picture.pixelColor(line, midY).alpha(), 0);
        QCOMPARE(picture.pixelColor(size.width() - 1 - line, midY).alpha(), 0);
        const int inset = qRound(6 * dpi / 96.0); // clear of the rounded corners
        for (int y = inset; y < size.height() - inset; ++y) {
            for (int x = inset; x < size.width() - inset; ++x) {
                if (picture.pixelColor(x, y).alpha() != 0)
                    QFAIL(qPrintable(QStringLiteral("drawn inside the frame at %1,%2").arg(x).arg(y)));
            }
        }
        // Rounded, the corner pixel is outside it; square, it is the line.
        QCOMPARE(picture.pixelColor(0, 0).alpha(), rounded ? 0 : 255);
    }
};

QTEST_GUILESS_MAIN(SelectionMarkTest)
#include "tst_selectionmark.moc"
