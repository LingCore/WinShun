// The QR codes in a capture's selection, found without being asked: the marks
// by them (src/capture/CodeMarks) and 二维码 on the toolbar (CaptureSession).
#include "CaptureSession.h"
#include "CodeMarks.h"

#include <QPainter>
#include <QSignalSpy>
#include <QTest>

#include <BitMatrix.h>
#include <qrcode/QRWriter.h>

using namespace ws::capture;
using namespace Qt::StringLiterals;

namespace {

// A QR code for `text`: modules of `scale` pixels, a quiet zone of 4.
QImage qrPicture(const QString& text, int scale)
{
    ZXing::QRCode::Writer writer;
    writer.setMargin(4);
    const ZXing::BitMatrix matrix = writer.encode(text.toStdString(), 0, 0);
    QImage image(matrix.width(), matrix.height(), QImage::Format_RGB32);
    for (int y = 0; y < matrix.height(); ++y) {
        for (int x = 0; x < matrix.width(); ++x)
            image.setPixel(x, y, matrix.get(x, y) ? qRgb(0, 0, 0) : qRgb(255, 255, 255));
    }
    return image.scaled(image.size() * scale);
}

} // namespace

class TestCaptureCodes : public QObject {
    Q_OBJECT

private slots:
    // The selection's codes marked without being asked: read once it has
    // held still, boxes in the whole picture's pixels; nothing for a
    // selection without one, too small for one, or let go of meanwhile.
    void aSelectionsCodesAreMarkedOnceItHoldsStill()
    {
        QImage page(1280, 800, QImage::Format_RGB32);
        page.fill(qRgb(0xF3, 0xF3, 0xF3));
        const QImage code = qrPicture(u"https://winshun.example/q"_s, 5);
        const QRect drawn(QPoint(700, 250), code.size());
        {
            QPainter painter(&page);
            painter.drawImage(drawn.topLeft(), code);
        }
        CodeMarks marks;
        QSignalSpy changed(&marks, &CodeMarks::changed);
        const QRect selection = drawn.adjusted(-60, -40, 80, 30);
        marks.watch(page, selection);
        QVERIFY(marks.codes().isEmpty()); // not before it has held still
        QVERIFY(changed.wait(CodeMarks::kSettleMs + 5000));
        QCOMPARE(marks.codes().size(), 1);
        QCOMPARE(marks.codes()[0].text, u"https://winshun.example/q"_s);
        QVERIFY(drawn.contains(marks.codes()[0].box));
        marks.watch(page, selection); // the same again: nothing read anew
        marks.watch(page, selection.translated(5, 5)); // moved a little, the code still whole in it: it stays marked
        QCOMPARE(marks.codes().size(), 1);
        QVERIFY(!changed.wait(CodeMarks::kSettleMs + 700)); // read again: the same
        QCOMPARE(changed.size(), 1);

        marks.watch(page, QRect(40, 100, 500, 400)); // no code there: the mark goes at once
        QCOMPARE(changed.size(), 2);
        QVERIFY(marks.codes().isEmpty());
        QVERIFY(!changed.wait(CodeMarks::kSettleMs + 700));

        marks.watch(page, selection);
        marks.clear(); // the selection let go of before the reading: its answer is for nothing
        QVERIFY(!changed.wait(CodeMarks::kSettleMs + 700));
        QVERIFY(marks.codes().isEmpty());

        marks.watch(page, QRect(drawn.topLeft(), QSize(CodeMarks::kSmallest - 1, 200)));
        QVERIFY(!changed.wait(CodeMarks::kSettleMs + 700));
    }

    void onlyCtrlClickOnTheChosenWebCodeOpensIt()
    {
        CaptureScreen screen(0);
        QImage page(840, 320, QImage::Format_RGB32);
        page.fill(Qt::white);
        const QString url = u"https://example.org/map"_s;
        const QString text = u"file:///C:/example.txt"_s;
        {
            QPainter painter(&page);
            painter.drawImage(80, 60, qrPicture(url, 5));
            painter.drawImage(470, 60, qrPicture(text, 5));
        }
        screen.setGeometry(page.rect(), 1.0, page.size());
        screen.setImage(page);
        CaptureSession session;
        session.begin({&screen}, {});
        QVERIFY(session.selectGlobal(page.rect()));
        QTRY_COMPARE_WITH_TIMEOUT(session.codeMarks().size(), 2, 5000);
        const int link = session.codeMarks().first().toMap().value(u"link"_s).toBool() ? 0 : 1;
        using Action = CaptureSession::Action;
        QSignalSpy finished(&session, &CaptureSession::finished);
        const auto pick = [&](int index, int modifiers, Action action, const QString& expected) {
            session.readCode(index, modifiers);
            QCOMPARE(finished.size(), 1);
            QCOMPARE(finished.takeFirst().first().value<Action>(), action);
            QCOMPARE(session.takePickedCode(), expected);
        };
        pick(link, Qt::NoModifier, Action::Qr, url);
        pick(1 - link, Qt::ControlModifier, Action::Qr, text);
        pick(link, Qt::ControlModifier, Action::OpenQrLink, url);
        session.act(int(Action::Qr));
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.takeFirst().first().value<Action>(), Action::Qr);
        QVERIFY(session.takePickedCode().isEmpty());
    }

    // The toolbar has 二维码 with a code in the selection only, a turned and a
    // small one too (what Q reads), and never moves its buttons while the
    // pointer is on them.
    void theCodeButtonIsThereWithACodeOnly()
    {
        CaptureScreen screen(0);
        screen.setGeometry(QRect(0, 0, 1280, 800), 1.0, QSize(1280, 800));
        QImage page(1280, 800, QImage::Format_RGB32);
        page.fill(qRgb(0xF3, 0xF3, 0xF3));
        {
            QPainter painter(&page);
            painter.drawImage(700, 100, qrPicture(u"turned"_s, 5).transformed(QTransform().rotate(90)));
        }
        screen.setImage(page);
        CaptureSession session;
        const auto there = [&] { return session.toolbarRows().join(u","_s).split(u","_s).contains(u"qr"_s); };
        const auto select = [&](QPoint from, QPoint to) {
            session.pointerPress(0, {600, 700}, Qt::RightButton); // back to choosing
            session.pointerMove(0, from);
            session.pointerPress(0, from, Qt::LeftButton);
            session.pointerMove(0, (from + to) / 2);
            session.pointerMove(0, to);
            session.pointerRelease(0, to, Qt::LeftButton);
        };
        QVERIFY(!there());
        session.begin({&screen}, {});
        select({40, 100}, {540, 500}); // nothing in it
        QTest::qWait(CodeMarks::kSettleMs + 500);
        QVERIFY(session.hasSelection() && !there());

        select({640, 60}, {1100, 500});
        QVERIFY(!there());
        QTRY_VERIFY_WITH_TIMEOUT(there(), 5000);
        session.setButtonFamilies(true);
        QVERIFY(session.toolbarRows()[1].contains(u"ocr+table+formula+qr"_s));
        session.setButtonFamilies(false);

        select({40, 100}, {540, 500}); // gone again
        QTRY_VERIFY_WITH_TIMEOUT(!there(), 5000);
        session.setButtonFamilies(true);
        QVERIFY(session.toolbarRows()[1].contains(u"ocr+table+formula"_s) && !there());
        session.setButtonFamilies(false);

        select({640, 60}, {1100, 500});
        session.mouseLeft(0); // onto the toolbar before the code is found
        QTRY_COMPARE_WITH_TIMEOUT(session.codeMarks().size(), 1, 5000);
        QVERIFY(!there());
        session.pointerMove(0, {650, 600}); // off it
        QVERIFY(there());

        session.end();
        QVERIFY(!there() && session.codeMarks().isEmpty()); // the next capture starts without
    }
};

QTEST_MAIN(TestCaptureCodes)
#include "tst_capturecodes.moc"
