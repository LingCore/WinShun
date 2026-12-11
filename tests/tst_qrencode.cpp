// 生成二维码 of the mouse gestures plugin (src/gestures-plugin/QrEncode.h):
// every code it makes is read back by zxing, the reader the screen capture
// uses, which shares nothing with it.

#include "QrCode.h" // the reader (src/capture)
#include "QrEncode.h"

#include <QImage>
#include <QSet>
#include <QtTest>

using namespace Qt::StringLiterals;

class TestQrEncode : public QObject {
    Q_OBJECT

    // What a reader finds in the picture of it the plugin copies.
    static QStringList read(const gestures::QrCode& code)
    {
        const gestures::QrPicture picture = gestures::qrPicture(code, 3);
        const QImage image(reinterpret_cast<const uchar*>(picture.pixels.data()), picture.side, picture.side, QImage::Format_RGB32);
        return ws::capture::readQrCodes(image);
    }

private slots:
    void readsBack_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("one letter") << u"a"_s;
        QTest::newRow("an address") << u"https://github.com/LingCore/WinShun/issues?q=is%3Aopen+label%3Abug"_s;
        QTest::newRow("Chinese") << u"手势操作的时候，不支持斜上斜下，而且没办法内置一些自己想要的功能，比如打开下载文件夹，执行某个cmd程序，选中文字生成二维码"_s;
        QTest::newRow("lines and signs") << u"第一行\r\n第二行 \"quoted\" & <tag> %PATH% 😀"_s;
        QTest::newRow("a page of it") << u"鼠标手势 mouse gestures 0123456789 "_s.repeated(30);
    }

    void readsBack()
    {
        QFETCH(QString, text);
        const std::optional<gestures::QrCode> code = gestures::qrCode(text.toStdString());
        QVERIFY(code);
        QCOMPARE(code->size, 17 + 4 * code->version);
        QCOMPARE(read(*code), QStringList {text});
    }

    // Every version, at both levels of correction: bytes from a few to the
    // most a code holds.
    void everyVersion()
    {
        QSet<int> versions;
        const auto check = [&](qsizetype length) {
            QByteArray bytes;
            bytes.reserve(length);
            for (qsizetype i = 0; i < length; ++i)
                bytes.append(static_cast<char>(' ' + (i * 31 + length) % 95));
            const std::optional<gestures::QrCode> code = gestures::qrCode(bytes.toStdString());
            QVERIFY2(code, qPrintable(u"no code for %1 bytes"_s.arg(length)));
            versions.insert(code->version);
            QVERIFY2(read(*code) == QStringList {QString::fromLatin1(bytes)},
                qPrintable(u"%1 bytes (version %2) did not read back"_s.arg(length).arg(code->version)));
        };
        // Version 1 holds 14 bytes at M, 40 holds 2331; past that L, to 2953.
        for (qsizetype length = 1; length < 2331; length += length < 300 ? 5 : 23) {
            check(length);
            if (QTest::currentTestFailed())
                return;
        }
        for (const qsizetype length : {14, 15, 2331, 2332, 2600, 2953}) {
            check(length);
            if (QTest::currentTestFailed())
                return;
        }
        QCOMPARE(versions.size(), 40);
    }

    void nothingAndTooMuch()
    {
        QVERIFY(!gestures::qrCode(""));
        QVERIFY(!gestures::qrCode(std::string(gestures::kQrMostBytes + 1, 'a')));
    }
};

QTEST_GUILESS_MAIN(TestQrEncode)
#include "tst_qrencode.moc"
