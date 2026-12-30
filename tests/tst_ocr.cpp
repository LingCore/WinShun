// The words in pictures (PaddleOcr): the models and onnxruntime.dll the
// build put next to this test, on text drawn as a screenshot shows it.

#include "CfHtml.h"
#include "Geometry.h"
#include "OcrTable.h"
#include "PaddleOcr.h"
#include "SmartRedact.h"
#include "CaptureOcr.h"
#include "PinTranslateChrome.h"
#include "TranslateOverlay.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFont>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QMutex>
#include <QPainter>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <QTranslator>

#include <cmath>
#include <stdexcept>

using namespace Qt::StringLiterals;

class TestOcr : public QObject {
    Q_OBJECT

    static QImage drawn(const QStringList& lines, int px, QColor ink, QColor paper)
    {
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(px);
        QImage image(px * 24, px * 2 * static_cast<int>(lines.size()) + px, QImage::Format_RGB32);
        image.fill(paper);
        QPainter painter(&image);
        painter.setFont(font);
        painter.setPen(ink);
        for (qsizetype i = 0; i < lines.size(); ++i)
            painter.drawText(px, static_cast<int>(px * 2 * (i + 1)), lines[i]);
        return image;
    }

    static QString read(const QImage& image)
    {
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        if (!ocr) {
            qWarning().noquote() << error;
            return {};
        }
        QStringList lines;
        if (!ocr->read(image, &lines, &error))
            qWarning().noquote() << error;
        return lines.join(u'\n');
    }

private slots:
    void installed() { QVERIFY(ws::PaddleOcr::installed(QCoreApplication::applicationDirPath())); }

    void backgroundScanCropsAndReturnsGray()
    {
        using namespace ws::capture;
        const QImage words = drawn({u"13812345678"_s}, 24, Qt::black, Qt::white);
        QImage frozen(words.width() + 160, words.height() + 100, QImage::Format_RGB32);
        frozen.fill(Qt::red);
        const QRect region(QPoint(70, 40), words.size());
        { QPainter painter(&frozen); painter.drawImage(region.topLeft(), words); }
        CaptureOcr reader;
        bool done = false;
        RedactScan result;
        reader.scan(frozen, region, 1.5, [&](RedactScan scan) {
            QCOMPARE(QThread::currentThread(), reader.thread());
            result = std::move(scan);
            done = true;
        });
        frozen.fill(Qt::blue); // the queued job owns a snapshot, even if its caller edits the image
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        QCOMPARE(result.gray, words.convertToFormat(QImage::Format_Grayscale8));
        QVERIFY(!result.lines.isEmpty());
        QVERIFY(result.lines.first().text.contains(u"13812345678"_s));
        for (const RedactLine& line : result.lines) {
            QVERIFY(words.rect().contains(line.quad.boundingRect().toAlignedRect()));
        }
        done = false;
        reader.scan(words, 1.5, [&](QList<RedactLine> lines) {
            QVERIFY(!lines.isEmpty());
            QCOMPARE(lines.first().text, result.lines.first().text); // the pin menu's existing entry still works
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        done = false;
        reader.scan(words, words.rect(), 1.5, [&](RedactScan) { done = true; });
        reader.cancelScan();
        QTest::qWait(500);
        QVERIFY(!done);

        // Multiple pin line-scans are queued independently (none dropped), cancelled ones are
        // skipped, and smart-redaction cancelScan() does not cancel queued pin scans.
        const QImage firstImg = drawn({u"PinOne111"_s}, 24, Qt::black, Qt::white);
        const QImage skippedImg = drawn({u"Skipped222"_s}, 24, Qt::black, Qt::white);
        const QImage secondImg = drawn({u"PinTwo333"_s}, 24, Qt::black, Qt::white);
        QString firstText;
        QString secondText;
        bool skippedCalled = false;
        auto cancelMid = std::make_shared<std::atomic<bool>>(false);
        reader.scan(firstImg, 1.5, [&](QList<RedactLine> lines) {
            firstText = lines.isEmpty() ? u"<empty>"_s : lines.first().text;
        });
        reader.scan(skippedImg, 1.5, [&](QList<RedactLine>) { skippedCalled = true; }, cancelMid);
        cancelMid->store(true, std::memory_order_release);
        reader.scan(secondImg, 1.5, [&](QList<RedactLine> lines) {
            secondText = lines.isEmpty() ? u"<empty>"_s : lines.first().text;
        });
        reader.cancelScan(); // only cancels smart redaction, not queued pin scans
        QTRY_VERIFY_WITH_TIMEOUT(!firstText.isEmpty() && !secondText.isEmpty(), 15000);
        QVERIFY(firstText.contains(u"PinOne111"_s));
        QVERIFY(secondText.contains(u"PinTwo333"_s));
        QVERIFY(!skippedCalled);
    }

    void readTextSkipsWindowStateAndSupersedesPending()
    {
        using namespace ws::capture;
        const QImage first = drawn({u"Alpha111"_s}, 24, Qt::black, Qt::white);
        const QImage second = drawn({u"Beta222"_s}, 24, Qt::black, Qt::white);
        CaptureOcr reader;
        bool firstCalled = false;
        QString gotText;
        QString gotError;
        bool secondDone = false;
        reader.readText(first, 1.5, [&](QString, QString) { firstCalled = true; });
        reader.readText(second, 1.5, [&](QString text, QString error) {
            QCOMPARE(QThread::currentThread(), reader.thread());
            gotText = std::move(text);
            gotError = std::move(error);
            secondDone = true;
        });
        QVERIFY(!reader.busy());
        QVERIFY(reader.text().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(secondDone, 15000);
        QVERIFY(!firstCalled);
        QVERIFY(gotError.isEmpty());
        QVERIFY(gotText.contains(u"Beta222"_s));
        QVERIFY(!reader.busy());
        QVERIFY(reader.text().isEmpty());
    }

    // 翻译 (GitHub #191): asked with a ticket, answered once; an answer for
    // words no longer shown, or to an older request, is dropped.
    void translationOfTheWords()
    {
        using namespace ws::capture;
        CaptureOcr reader;
        QSignalSpy asked(&reader, &CaptureOcr::translateRequested);
        QSignalSpy changed(&reader, &CaptureOcr::translationChanged);
        QSignalSpy words(&reader, &CaptureOcr::changed);
        reader.showText(u"The quick brown fox jumps over the lazy\ndog."_s);
        QVERIFY(!reader.translationShown());
        reader.translate(u" \n "_s);
        QCOMPARE(asked.count(), 0); // nothing to translate: not asked

        reader.translate(reader.text());
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.last().at(0).toString(), u"The quick brown fox jumps over the lazy dog."_s); // as paragraphs
        QVERIFY(reader.translating() && reader.translationShown());
        const int first = asked.last().at(1).toInt();
        reader.translate(u"again"_s);
        const int second = asked.last().at(1).toInt();
        QVERIFY(second != first);
        reader.setTranslation(first, CaptureOcr::Translated::Done, u"old"_s);
        QVERIFY(reader.translating()); // the older request's answer
        reader.setTranslation(second, CaptureOcr::Translated::Done, u" 再来 \n"_s);
        QVERIFY(!reader.translating());
        QCOMPARE(reader.translation(), u"再来"_s);
        QVERIFY(reader.translationNote().isEmpty() && reader.translationNeeds().isEmpty());
        reader.setTranslation(second, CaptureOcr::Translated::Failed, u"twice"_s);
        QCOMPARE(reader.translation(), u"再来"_s); // answered already
        const qsizetype wordsChanged = words.count();
        QCOMPARE(wordsChanged, 1); // the words' own signal stayed quiet: what the user edited is not put back

        const auto answer = [&](CaptureOcr::Translated outcome, const QString& text) {
            reader.translate(u"x"_s);
            reader.setTranslation(asked.last().at(1).toInt(), outcome, text);
        };
        answer(CaptureOcr::Translated::Failed, u"HTTP 401"_s);
        QVERIFY(reader.translation().isEmpty() && reader.translationNote().contains(u"HTTP 401"_s) && reader.translationNeeds().isEmpty());
        answer(CaptureOcr::Translated::Failed, {});
        QVERIFY(!reader.translationNote().isEmpty());
        answer(CaptureOcr::Translated::NoService, {});
        QCOMPARE(reader.translationNeeds(), u"service"_s);
        QVERIFY(reader.translationShown() && !reader.translationNote().isEmpty());
        // The translate plugin said what to set (a key the service refused: #444).
        answer(CaptureOcr::Translated::NoService, u"翻译服务的密钥不对或没有权限（接口返回 401）"_s);
        QCOMPARE(reader.translationNeeds(), u"service"_s);
        QVERIFY2(reader.translationNote().startsWith(u"翻译服务的密钥不对或没有权限（接口返回 401）"_s), qPrintable(reader.translationNote()));
        answer(CaptureOcr::Translated::NoPlugin, {});
        QCOMPARE(reader.translationNeeds(), u"plugin"_s);
        answer(CaptureOcr::Translated::PluginOff, {}); // installed but off (#340): turn it on, not install it again
        QCOMPARE(reader.translationNeeds(), u"on"_s);
        QVERIFY(reader.translationNote().contains(u"关着"_s));
        answer(CaptureOcr::Translated::Done, {}); // nothing to show (an older Win顺 took the words to its search box)
        QVERIFY(!reader.translationShown());

        // Other words: the translation goes, and the answer still on its way with it.
        reader.translate(u"x"_s);
        const int late = asked.last().at(1).toInt();
        changed.clear();
        reader.showText(u"other"_s);
        QVERIFY(!reader.translationShown() && changed.count() == 1);
        reader.setTranslation(late, CaptureOcr::Translated::Done, u"late"_s);
        QVERIFY(!reader.translationShown());

        QSignalSpy setup(&reader, &CaptureOcr::translationSetupRequested);
        reader.setupTranslation();
        QCOMPARE(setup.count(), 1);
    }

    // 截图翻译 in place, the whole way but the service: a page drawn as a
    // screenshot shows it, read, its blocks' "translations" drawn over the
    // words, and the result read again: the new words are there, the old gone,
    // what was not text untouched.
    void translatedInPlace()
    {
        using namespace ws::capture;
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(22);
        QImage page(820, 330, QImage::Format_RGB32);
        page.fill(QColor(250, 250, 252));
        {
            QPainter painter(&page);
            painter.setFont(font);
            painter.setPen(QColor(30, 30, 36));
            painter.drawText(30, 50, u"Screenshots are read on this computer. Nothing leaves it"_s);
            painter.drawText(30, 82, u"until you ask for a translation, and then only the words"_s);
            painter.drawText(30, 114, u"go to the service you chose."_s);
            painter.drawText(30, 190, u"Settings"_s);
            painter.fillRect(QRect(600, 160, 180, 120), QColor(200, 60, 60)); // not text
            painter.fillRect(QRect(0, 290, 820, 40), QColor(32, 34, 40)); // a dark bar with light words
            painter.setPen(QColor(235, 235, 240));
            painter.drawText(30, 318, u"Ready"_s);
        }
        CaptureOcr reader;
        QList<RedactLine> lines;
        bool done = false;
        reader.scan(page, 1.5, [&](QList<RedactLine> read) { lines = std::move(read); done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        const QList<TextBlock> blocks = ocrBlocks(lines);
        QStringList found;
        for (const TextBlock& b : blocks)
            found.append(b.text);
        QVERIFY2(blocks.size() == 3, qPrintable(found.join(u" | "_s)));
        QCOMPARE(blocks[0].lines, 3);
        QVERIFY2(blocks[0].text.startsWith(u"Screenshots are read"_s) && blocks[0].text.endsWith(u"you chose."_s), qPrintable(blocks[0].text));
        QCOMPARE(blocks[1].text, u"Settings"_s);
        QCOMPARE(blocks[2].text, u"Ready"_s);

        QCOMPARE(translatedPicture(page, blocks, {u"one"_s}, font), QImage()); // not a translation a block
        const QStringList translations {u"截图在这台电脑上识别，在你要求翻译之前什么都不会离开；翻译时也只有文字会发给你选的服务。"_s, u"设置"_s, u"就绪"_s};
        const QImage translated = translatedPicture(page, blocks, translations, font);
        QCOMPARE(translated.size(), page.size());
        QCOMPARE(translated.copy(600, 160, 180, 120), page.copy(600, 160, 180, 120).convertToFormat(QImage::Format_RGB32)); // the red box
        QCOMPARE(translated.pixelColor(810, 20), QColor(250, 250, 252));
        QCOMPARE(translated.pixelColor(400, 325), QColor(32, 34, 40)); // the bar is still the bar
        const QString again = read(translated);
        QVERIFY2(again.contains(u"截图在这台电脑上识别"_s) && again.contains(u"你选的服务"_s), qPrintable(again));
        QVERIFY2(again.contains(u"设置"_s) && again.contains(u"就绪"_s), qPrintable(again));
        QVERIFY2(!again.contains(u"Screenshots"_s) && !again.contains(u"Settings"_s) && !again.contains(u"Ready"_s), qPrintable(again));

        // The other way: longer words than the label's box holds run on over the empty ground beside it.
        const QImage longer = translatedPicture(page, blocks, {QString(), u"Settings and preferences"_s, QString()}, font);
        const QString wide = read(longer);
        QVERIFY2(wide.contains(u"Settings and preferences"_s), qPrintable(wide));
        QVERIFY2(wide.contains(u"Screenshots are read"_s) && wide.contains(u"Ready"_s), qPrintable(wide)); // no translation: as they were
        // The same words as there were: nothing drawn.
        QCOMPARE(translatedPicture(page, blocks, found, font), page.convertToFormat(QImage::Format_RGB32));
    }

    // Bold words stay bold, and words in the middle of a button stay there.
    void weightAndCentring()
    {
        using namespace ws::capture;
        const auto measured = [](const QString& family, int px, bool bold, const QString& text, QColor ink, QColor paper) {
            QFont font(family);
            font.setPixelSize(px);
            font.setBold(bold);
            QImage image(px * 26, px * 3, QImage::Format_RGB32);
            image.fill(paper);
            QPainter painter(&image);
            painter.setFont(font);
            painter.setPen(ink);
            painter.drawText(px, px * 2, text);
            painter.end();
            const QRect box(px - 3, static_cast<int>(px * 0.85), QFontMetrics(font).horizontalAdvance(text) + 6, static_cast<int>(px * 1.3));
            return strokeWeight(image, box, blockColors(image, box), px * 1.3);
        };
        for (const QString& family : {u"Segoe UI"_s, u"Microsoft YaHei UI"_s}) {
            for (const int px : {14, 18, 24, 34, 48}) {
                for (const QString& text : {u"Translation in place today"_s, u"就地翻译这一段文字"_s}) {
                    const double regular = measured(family, px, false, text, Qt::black, Qt::white);
                    const double bold = measured(family, px, true, text, Qt::black, Qt::white);
                    const double light = measured(family, px, true, text, QColor(235, 235, 240), QColor(32, 34, 40));
                    const double thin = measured(family, px, false, text, QColor(235, 235, 240), QColor(32, 34, 40));
                    const double onBlue = measured(family, px, false, text, Qt::white, QColor(15, 108, 189));
                    QVERIFY2(thin < kBoldStrokeLight - 0.02 && onBlue < kBoldStrokeLight - 0.02, qPrintable(u"%1 %2"_s.arg(thin).arg(onBlue)));
                    const QByteArray what = u"%1 %2px '%3': regular %4, bold %5, bold light on dark %6"_s.arg(family).arg(px).arg(text)
                                                .arg(regular, 0, 'f', 3).arg(bold, 0, 'f', 3).arg(light, 0, 'f', 3).toUtf8();
                    qInfo("%s", what.constData());
                    QVERIFY2(regular < kBoldStroke - 0.015, what.constData());
                    QVERIFY2(bold > regular * 1.25 && light > regular * 1.25, what.constData());
                    // CJK in Segoe UI comes from a fallback font whose bold is thinner at large sizes: allowed to stay regular.
                    if (family == u"Microsoft YaHei UI" || text.front().unicode() < 0x80 || px < 24)
                        QVERIFY2(bold >= kBoldStroke + 0.01, what.constData());
                }
            }
        }

        // A button with its words in the middle, a label at the left of a wide row.
        QImage page(600, 200, QImage::Format_RGB32);
        page.fill(Qt::white);
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(20);
        const QRect button(40, 40, 220, 44);
        {
            QPainter painter(&page);
            painter.fillRect(button, QColor(15, 108, 189));
            painter.setFont(font);
            painter.setPen(Qt::white);
            painter.drawText(button, Qt::AlignCenter, u"Save changes"_s);
            painter.setPen(Qt::black);
            painter.drawText(40, 150, u"Name"_s);
        }
        const int wide = QFontMetrics(font).horizontalAdvance(u"Save changes"_s);
        const QRect words(button.center().x() - wide / 2 - 2, 48, wide + 4, 28);
        const Margins inButton = blockMargins(page, words, QColor(15, 108, 189));
        QVERIFY2(inButton.centred(), qPrintable(u"%1 %2"_s.arg(inButton.left).arg(inButton.right)));
        const Margins label = blockMargins(page, QRect(38, 130, 60, 28), Qt::white);
        QVERIFY(!label.centred());
        QCOMPARE(label.right, -1); // the ground runs to the edge
        // Drawn: the shorter words are in the middle of the button, as far from one edge as from the other.
        TextBlock block;
        block.box = words;
        block.text = u"Save changes"_s;
        block.lineHeight = 28;
        block.lines = 1;
        const QImage out = translatedPicture(page, {block}, {u"保存"_s}, font);
        int first = -1, last = -1;
        for (int x = button.left(); x <= button.right(); ++x) {
            bool ink = false;
            for (int y = button.top(); y <= button.bottom() && !ink; ++y)
                ink = qGray(out.pixel(x, y)) > 200;
            if (ink) {
                if (first < 0)
                    first = x;
                last = x;
            }
        }
        QVERIFY(first > 0);
        QVERIFY2(std::abs((first - button.left()) - (button.right() - last)) <= 3, qPrintable(u"%1..%2"_s.arg(first).arg(last)));
        // Longer words than the box: on both ways, still inside the button.
        const QImage longer = translatedPicture(page, {block}, {u"Save all the changes"_s}, font);
        QCOMPARE(longer.pixelColor(button.left() + 1, button.center().y()), QColor(15, 108, 189));
        QCOMPARE(longer.pixelColor(button.right() - 1, button.center().y()), QColor(15, 108, 189));
        QVERIFY2(read(longer).contains(u"Save all the changes"_s), qPrintable(read(longer)));
    }

    // 翻译 on the toolbar: read, then asked for at once.
    void readThenTranslate()
    {
        using namespace ws::capture;
        CaptureOcr reader;
        QSignalSpy asked(&reader, &CaptureOcr::translateRequested);
        reader.read(drawn({u"Press Ctrl twice"_s}, 28, Qt::black, Qt::white), 1.5, true);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QTRY_COMPARE(asked.count(), 1);
        QVERIFY2(asked.first().at(0).toString().contains(u"Ctrl"_s), qPrintable(asked.first().at(0).toString()));
        QVERIFY(reader.translating());
        // Nothing read: nothing asked.
        QImage blank(300, 80, QImage::Format_RGB32);
        blank.fill(Qt::white);
        reader.read(blank, 1.5, true);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QTest::qWait(50);
        QCOMPARE(asked.count(), 1);
        QVERIFY(!reader.translationShown());
    }

    // 识别文字后自动复制 (off by default): copies once on plain recognition
    // (respecting mergeLinesByDefault), never on empty/QR/translation/bubble-edit.
    void readAutoCopy()
    {
        using namespace ws::capture;
        CaptureOcr reader;
        QSignalSpy copied(&reader, &CaptureOcr::copyRequested);
        QVERIFY(!reader.autoCopy());
        QVERIFY(!reader.autoCopied());

        const QImage sample = drawn({u"第一行测试内容"_s, u"第二行继续写。"_s}, 20, Qt::black, Qt::white);
        reader.read(sample, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QVERIFY(!reader.text().isEmpty());
        QCOMPARE(copied.count(), 0);
        QVERIFY(!reader.autoCopied());

        reader.setAutoCopy(true);
        QVERIFY(reader.autoCopy());
        reader.read(sample, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(copied.count(), 1);
        QCOMPARE(copied.last().at(0).toString(), reader.text());
        QVERIFY(reader.autoCopied());

        // With mergeLinesByDefault enabled, auto-copy puts the merged text on the clipboard.
        reader.setMergeLinesByDefault(true);
        reader.read(sample, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(copied.count(), 2);
        QCOMPARE(copied.last().at(0).toString(), CaptureOcr::mergeLines(reader.text()));
        QVERIFY(reader.autoCopied());
        reader.setMergeLinesByDefault(false);

        // Blank image: nothing read, nothing copied.
        QImage blank(300, 80, QImage::Format_RGB32);
        blank.fill(Qt::white);
        reader.read(blank, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(copied.count(), 2);
        QVERIFY(!reader.autoCopied());

        // Translation flows do not clobber the clipboard with source text.
        reader.read(sample, 1.5, true);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(copied.count(), 2);
        QVERIFY(!reader.autoCopied());

        reader.read(sample, 1.5, false, u"已知译文"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(copied.count(), 2);
        QVERIFY(!reader.autoCopied());

        // Re-opening from OcrBubble Edit (allowAutoCopy = false) skips duplicate auto-copy.
        reader.read(sample, 1.5, false, {}, false);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(copied.count(), 2);
        QVERIFY(!reader.autoCopied());

        // QR codes and pre-read text never auto-copy.
        reader.showTexts({u"https://example.com"_s}, u"二维码"_s, u"没找到"_s);
        QCOMPARE(copied.count(), 2);
        QVERIFY(!reader.autoCopied());

        reader.showText(u"已读文字"_s);
        QCOMPARE(copied.count(), 2);
        QVERIFY(!reader.autoCopied());
    }

    // Small UI text, Chinese with English and decimals, one line each.
    void screenshotText()
    {
        const QString words = read(drawn({u"机器人暂停中"_s, u"起压 12.35 终止 18.402"_s, u"Press Ctrl twice"_s}, 14, Qt::black, Qt::white));
        const QStringList lines = words.split(u'\n');
        QCOMPARE(lines.size(), 3);
        QCOMPARE(lines[0], u"机器人暂停中"_s);
        QVERIFY2(lines[1].contains(u"12.35"_s) && lines[1].contains(u"18.402"_s), qPrintable(lines[1]));
        QVERIFY2(lines[2].contains(u"Ctrl"_s), qPrintable(lines[2]));
    }

    // Light text on dark, as in a dark theme.
    void darkTheme()
    {
        QCOMPARE(read(drawn({u"剪贴板历史"_s}, 16, QColor(230, 230, 230), QColor(32, 32, 32))), u"剪贴板历史"_s);
    }

    // Small single-line and narrow captures (especially 31..47 px high or wide,
    // which used to skip padding and round down to 32 px in DBNet detection,
    // dropping boxes below kBoxThreshold).
    void smallSingleLineCaptures()
    {
        const auto card = [](int w, int h, QColor paper, QColor ink, const QString& text, const QString& family, int px,
                              Qt::Alignment align = Qt::AlignCenter, QColor border = {}) {
            QImage image(w, h, QImage::Format_RGB32);
            image.fill(paper);
            QPainter painter(&image);
            if (border.isValid()) {
                painter.setPen(border);
                painter.drawRect(0, 0, w - 1, h - 1);
            }
            if (!text.isEmpty()) {
                QFont font(family);
                font.setPixelSize(px);
                painter.setFont(font);
                painter.setPen(ink);
                painter.drawText(image.rect().adjusted(6, 2, -6, -2), align, text);
            }
            return image;
        };

        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));

        const auto checkRead = [&](const char* label, const QImage& image, const QString& expected) {
            QList<ws::OcrPiece> pieces;
            QVERIFY2(ocr->readPieces(image, &pieces, &error), qPrintable(error));
            const QString got = ws::ocrLines(pieces).join(u'\n');
            QStringList boxes;
            for (const ws::OcrPiece& p : pieces) {
                const QRectF r = p.quad.boundingRect();
                boxes.append(u"[%1,%2 %3x%4]"_s.arg(r.x(), 0, 'f', 1).arg(r.y(), 0, 'f', 1).arg(r.width(), 0, 'f', 1).arg(r.height(), 0, 'f', 1));
            }
            QVERIFY2(got == expected, qPrintable(u"%1: got '%2', expected '%3', boxes=%4"_s.arg(QLatin1StringView(label), got, expected, boxes.join(u' '))));
            for (const ws::OcrPiece& p : pieces)
                QVERIFY2(image.rect().contains(p.quad.boundingRect().toAlignedRect()), label);
        };

        checkRead("dark Lemon 112x47",
            card(112, 47, QColor(34, 34, 34), QColor(128, 128, 128), u"Lemon"_s, u"Segoe UI"_s, 22, Qt::AlignLeft | Qt::AlignBottom),
            u"Lemon"_s);
        checkRead("light Lemon 112x47",
            card(112, 47, Qt::white, QColor(30, 30, 30), u"Lemon"_s, u"Segoe UI"_s, 22),
            u"Lemon"_s);
        checkRead("light OK 46x46",
            card(46, 46, Qt::white, QColor(30, 30, 30), u"OK"_s, u"Segoe UI"_s, 22),
            u"OK"_s);
        checkRead("light CJK 64x36",
            card(64, 36, Qt::white, QColor(30, 30, 30), u"确认"_s, u"Microsoft YaHei UI"_s, 22),
            u"确认"_s);
        checkRead("wide strip 300x40",
            card(300, 40, Qt::white, QColor(30, 30, 30), u"Settings and Preferences"_s, u"Segoe UI"_s, 18),
            u"Settings and Preferences"_s);

        const QImage vertical = card(160, 40, Qt::white, QColor(30, 30, 30), u"Vertical"_s, u"Segoe UI"_s, 22)
                                    .transformed(QTransform().rotate(90));
        checkRead("narrow vertical 40x160", vertical, u"Vertical"_s);

        // Padding small non-text regions must not produce false detections.
        checkRead("blank dark 112x47", card(112, 47, QColor(34, 34, 34), Qt::white, {}, u"Segoe UI"_s, 22), {});
        checkRead("blank bordered 96x38", card(96, 38, Qt::white, Qt::black, {}, u"Segoe UI"_s, 22, Qt::AlignCenter, QColor(90, 90, 90)), {});
    }

    // A long screenshot, looked at in strips: every line once.
    void tallPicture()
    {
        QStringList lines;
        for (int i = 0; i < 120; ++i)
            lines.append(u"第%1行 文字识别"_s.arg(i));
        const QString words = read(drawn(lines, 14, Qt::black, Qt::white));
        for (int i : {0, 59, 60, 61, 119})
            QVERIFY2(words.count(u"第%1行"_s.arg(i)) == 1, qPrintable(u"line %1"_s.arg(i)));
    }

    // A screenshot's lines are looked for in strips of 512 rows, not in the
    // whole of it at once (GitHub #467: ~80 bytes a pixel looked at, 184 MB
    // for 1920 x 1080 each time one was copied); every line read once.
    void screenshotLookedAtInStrips()
    {
        QStringList lines;
        for (int i = 0; i < 38; ++i)
            lines.append(u"第%1行 文字识别"_s.arg(i));
        const QImage screen = drawn(lines, 14, Qt::black, Qt::white);
        QVERIFY(screen.height() > 1000 && screen.height() < 2000);
        static QStringList steps;
        steps.clear();
        ws::PaddleOcr::setTrace([](const QString& step) { steps.append(step); });
        const QString words = read(screen);
        ws::PaddleOcr::setTrace(nullptr);
        static const QRegularExpression detect(u"^detect (\\d+) x (\\d+)$"_s);
        int detections = 0;
        for (const QString& step : std::as_const(steps)) {
            if (const QRegularExpressionMatch m = detect.match(step); m.hasMatch()) {
                ++detections;
                QVERIFY2(m.captured(2).toInt() <= 512, qPrintable(step));
            }
            QVERIFY2(!step.contains(u"looked at again"_s), qPrintable(step));
        }
        QVERIFY(detections >= 3);
        for (int i = 0; i < 38; ++i)
            QVERIFY2(words.count(u"第%1行"_s.arg(i)) == 1, qPrintable(u"line %1 in: %2"_s.arg(i).arg(words)));
    }

    // A title higher than the strips' overlap is whole in none of them: cut
    // by a strip's edge, its picture is looked at again in strips as high as
    // before, and it is read whole, once.
    void tallTitleAcrossAStrip()
    {
        QImage poster(1400, 900, QImage::Format_RGB32);
        poster.fill(Qt::white);
        {
            QPainter painter(&poster);
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(260);
            font.setBold(true);
            painter.setFont(font);
            painter.setPen(Qt::black);
            painter.drawText(QRect(0, 300, 1400, 320), Qt::AlignCenter, u"WinShun"_s); // rows ~330 to ~590: across row 512
            font.setPixelSize(20);
            font.setBold(false);
            painter.setFont(font);
            painter.drawText(60, 80, u"上面的小字照常读"_s);
        }
        static QStringList steps;
        steps.clear();
        ws::PaddleOcr::setTrace([](const QString& step) { steps.append(step); });
        const QString words = read(poster);
        ws::PaddleOcr::setTrace(nullptr);
        QVERIFY2(std::ranges::any_of(steps, [](const QString& step) { return step.contains(u"looked at again"_s); }),
            qPrintable(steps.join(u" | "_s)));
        QCOMPARE(words.count(u"WinShun"_s, Qt::CaseInsensitive), 1);
        QVERIFY2(words.contains(u"上面的小字照常读"_s), qPrintable(words));
    }

    // A strip of text 35 px high and 33 000 wide, as a user copied one: it
    // was looked at as 28 062 x 7014 (the width kept for the text's height,
    // then padded to a quarter of it), several GB, and Win顺 ended. Now the
    // reading takes no more than a 2000 x 512 strip's: looked at in
    // tiles across, read in parts, every piece of it once.
    void veryWideStrip()
    {
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(20);
        const QFontMetrics metrics(font);
        QString text;
        int marks = 0;
        while (metrics.horizontalAdvance(text) < 32700)
            text += u"第%1段 WinShun 读图 "_s.arg(marks++);
        QImage strip(metrics.horizontalAdvance(text) + 40, 35, QImage::Format_RGB32);
        strip.fill(Qt::white);
        {
            QPainter painter(&strip);
            painter.setFont(font);
            painter.setPen(Qt::black);
            painter.drawText(20, 25, text);
        }
        static QStringList steps;
        steps.clear();
        ws::PaddleOcr::setTrace([](const QString& step) { steps.append(step); });
        const QString words = read(strip);
        ws::PaddleOcr::setTrace(nullptr);
        static const QRegularExpression detect(u"^detect (\\d+) x (\\d+)$"_s);
        static const QRegularExpression recognize(u"^recognize (\\d+) lines, 48 x (\\d+)"_s);
        int detections = 0;
        for (const QString& step : std::as_const(steps)) {
            if (const QRegularExpressionMatch m = detect.match(step); m.hasMatch()) {
                ++detections;
                QVERIFY2(m.captured(1).toInt() <= 2016 && m.captured(2).toInt() <= 2016, qPrintable(step));
            }
            if (const QRegularExpressionMatch m = recognize.match(step); m.hasMatch()) {
                QVERIFY2(m.captured(2).toInt() <= 12000, qPrintable(step));
                QVERIFY2(m.captured(1).toInt() * m.captured(2).toInt() <= 36000, qPrintable(step));
            }
        }
        QVERIFY(detections > 1);
        for (int i = 0; i < marks; ++i)
            QVERIFY2(words.count(u"第%1段"_s.arg(i)) == 1, qPrintable(u"第%1段 in: %2"_s.arg(i).arg(words)));
    }

    // OCR search's watchdog hears from a long read after each strip looked
    // at and each batch of lines read; the reading itself is the same, and a
    // progress callback that throws abandons the read with its message.
    void progressDuringOneRead()
    {
        QStringList lines;
        for (int i = 0; i < 120; ++i)
            lines.append(u"第%1行 文字识别"_s.arg(i));
        const QImage tall = drawn(lines, 14, Qt::black, Qt::white);
        QCOMPARE(tall.width(), 336); // not made smaller: strips of 512 rows overlapping by 160
        QVERIFY(tall.height() > 2000 && tall.height() <= 2000 + 1840);
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        QList<ws::OcrPiece> plain, watched;
        QVERIFY2(ocr->readPieces(tall, &plain, &error), qPrintable(error));
        int calls = 0;
        ws::OcrOptions options;
        options.progress = [&] { ++calls; };
        QVERIFY2(ocr->readPieces(tall, &watched, &error, options), qPrintable(error));
        QCOMPARE(watched.size(), plain.size());
        for (qsizetype i = 0; i < plain.size(); ++i)
            QCOMPARE(watched[i].text, plain[i].text);
        // Two strips at the least, then one call or more per 6 lines read (some
        // boxes read too poorly are dropped after reading, so not fewer calls).
        QVERIFY2(calls >= 2 + (plain.size() + 5) / 6, qPrintable(u"%1 calls"_s.arg(calls)));
        int left = 3;
        options.progress = [&] {
            if (--left == 0)
                throw std::runtime_error("stopped by the watchdog");
        };
        QList<ws::OcrPiece> abandoned;
        QVERIFY(!ocr->readPieces(tall, &abandoned, &error, options));
        QCOMPARE(error, u"stopped by the watchdog"_s);
    }

    // GitHub #808: a reading nobody waits for any more (the capture copied or
    // given up, its selection changed, the pin closed, another picture asked
    // for) stops at its next step. It used to run to its end, its memory and
    // its processor time spent on words that were then dropped.
    void unwantedReadingStops()
    {
        using namespace ws::capture;
        QStringList lines;
        for (int i = 0; i < 120; ++i)
            lines.append(u"第%1行 文字识别"_s.arg(i));
        const QImage tall = drawn(lines, 14, Qt::black, Qt::white); // looked at in several strips
        const QImage wanted = drawn({u"Wanted777"_s}, 24, Qt::black, Qt::white);

        // Held at its first strip until it has been given up.
        static QSemaphore reached, go;
        static std::atomic_bool hold;
        static QMutex mutex;
        static QStringList steps;
        ws::PaddleOcr::setTrace([](const QString& step) {
            {
                QMutexLocker lock(&mutex);
                steps.append(step);
            }
            if (step.startsWith(u"detect ") && hold.exchange(false)) {
                reached.release();
                go.acquire();
            }
        });
        const auto untraced = qScopeGuard([] { ws::PaddleOcr::setTrace(nullptr); });

        CaptureOcr reader;
        const auto pinClosed = std::make_shared<std::atomic<bool>>(false);
        const auto noText = [](const QString&, const QString&) {};
        struct Case {
            const char* what;
            std::function<void()> ask;
            std::function<void()> giveUp;
        };
        const Case cases[] {
            {"the capture is over", [&] { reader.scan(tall, tall.rect(), 1.5, [](const RedactScan&) {}); },
                [&] { reader.cancelScan(); }},
            {"another selection", [&] { reader.scan(tall, tall.rect(), 1.5, [](const RedactScan&) {}); },
                [&] { reader.scan(wanted, wanted.rect(), 1.5, [](const RedactScan&) {}); }},
            {"the pin is closed", [&] { reader.scan(tall, 1.5, [](const QList<RedactLine>&) {}, pinClosed); },
                [&] { pinClosed->store(true); }},
            {"another picture's text", [&] { reader.readText(tall, 1.5, noText); }, [&] { reader.readText(wanted, 1.5, noText); }},
            {"the window is closed", [&] { reader.read(tall, 1.5); }, [&] { reader.releasePicture(); }},
            {"another picture in the window", [&] { reader.read(tall, 1.5); }, [&] { reader.read(wanted, 1.5); }},
        };
        for (const Case& c : cases) {
            {
                QMutexLocker lock(&mutex);
                steps.clear();
            }
            hold = true;
            c.ask();
            QVERIFY2(reached.tryAcquire(1, 15000), c.what);
            c.giveUp();
            go.release();
            QString text;
            reader.scan(wanted, 1.5, [&](const QList<RedactLine>& found) { text = found.isEmpty() ? u"<empty>"_s : found.first().text; });
            QTRY_VERIFY2_WITH_TIMEOUT(!text.isEmpty(), c.what, 15000);
            QVERIFY2(text.contains(u"Wanted777"_s), c.what); // the reader goes on as before
            QMutexLocker lock(&mutex);
            for (const QString& step : std::as_const(steps)) // "cut 120 lines": all of its strips were looked at
                QVERIFY2(!step.startsWith(u"cut ") || step.section(u' ', 1, 1).toInt() < 5, qPrintable(QLatin1StringView(c.what) + u": "_s + step));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QVERIFY(reader.message().isEmpty()); // given up is no failure to tell of
        QVERIFY(reader.text().contains(u"Wanted777"_s));
    }

    // A 24-bit picture (how OCR search hands over its pictures, to hold a big
    // one once) reads exactly as the same picture in 32 bits, made smaller
    // to look for lines (wider than 2000) or not.
    void twentyFourBitPictureReadsTheSame()
    {
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr
            = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        QStringList lines;
        for (int i = 0; i < 12; ++i)
            lines.append(u"第%1行 文字识别 invoice 731905"_s.arg(i));
        for (const int px : {14, 120}) {
            const QImage image = drawn(lines, px, Qt::black, Qt::white);
            QList<ws::OcrPiece> rgb32, rgb888;
            QVERIFY2(ocr->readPieces(image, &rgb32, &error), qPrintable(error));
            QVERIFY2(ocr->readPieces(image.convertToFormat(QImage::Format_RGB888), &rgb888, &error), qPrintable(error));
            QVERIFY(rgb32.size() >= 12);
            QCOMPARE(rgb888.size(), rgb32.size());
            for (qsizetype i = 0; i < rgb32.size(); ++i) {
                QCOMPARE(rgb888[i].text, rgb32[i].text);
                QCOMPARE(rgb888[i].score, rgb32[i].score);
                QCOMPARE(rgb888[i].quad, rgb32[i].quad);
            }
        }
    }

    // OCR search reads a page that came in upside down (a scan fed the wrong
    // way round); an upright page reads the same with or without the retry.
    void upsideDownPageIsReadAgainTurned()
    {
        QStringList lines;
        for (int i = 0; i < 12; ++i)
            lines.append(u"报销单第%1行 金额 %2 元"_s.arg(i).arg(1200 + i * 37));
        const QImage upright = drawn(lines, 22, Qt::black, Qt::white);
        const QImage turned = upright.flipped(Qt::Horizontal | Qt::Vertical);
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr
            = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        const auto words = [&](const QImage& image, bool retry) {
            ws::OcrOptions options;
            options.retryUpsideDown = retry;
            QList<ws::OcrPiece> pieces;
            if (!ocr->readPieces(image, &pieces, &error, options))
                return QString();
            QStringList texts;
            for (const ws::OcrPiece& piece : std::as_const(pieces))
                texts.append(piece.text);
            texts.sort();
            return texts.join(u'\n');
        };
        const QString plain = words(upright, false);
        int found = 0;
        for (int i = 0; i < 12; ++i)
            found += plain.contains(u"第%1行"_s.arg(i)) ? 1 : 0;
        QCOMPARE(found, 12);
        QCOMPARE(words(upright, true), plain);
        const QString without = words(turned, false), with = words(turned, true);
        int before = 0, after = 0;
        for (int i = 0; i < 12; ++i) {
            before += without.contains(u"第%1行"_s.arg(i)) ? 1 : 0;
            after += with.contains(u"第%1行"_s.arg(i)) ? 1 : 0;
        }
        QVERIFY2(before <= 2, qPrintable(without));
        QVERIFY2(after >= 11, qPrintable(with));
    }

    // ---- smart redaction: where the characters are ----

    // The columns with any ink in `image`: first and last.
    static QPair<int, int> inkColumns(const QImage& image, QColor paper)
    {
        int first = -1, last = -1;
        for (int x = 0; x < image.width(); ++x) {
            bool ink = false;
            for (int y = 0; y < image.height() && !ink; ++y)
                ink = QColor(image.pixel(x, y)) != paper;
            if (ink) {
                if (first < 0)
                    first = x;
                last = x;
            }
        }
        return {first, last};
    }

    static QImage drawnAt(const QString& text, const QString& family, int logicalPx, double dpr, QPoint origin, QSize size)
    {
        QFont font(family);
        font.setPixelSize(int(std::lround(logicalPx * dpr)));
        QImage image(size, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(origin, text);
        return image;
    }

    void boxesFollowTheDigits_data()
    {
        QTest::addColumn<QString>("family");
        QTest::addColumn<int>("px");
        QTest::addColumn<double>("dpr");
        for (const QString family : {u"Microsoft YaHei"_s, u"Consolas"_s}) {
            for (int px : {12, 16, 20, 24}) {
                for (double dpr : {1.0, 1.5})
                    QTest::addRow("%s %d px %d%%", qPrintable(family), px, int(dpr * 100)) << family << px << dpr;
            }
        }
    }

    // "电话 13812345678 转 8": the box of the number covers its digits within
    // 2 px at each end and does not reach 电话.
    void boxesFollowTheDigits()
    {
        QFETCH(QString, family);
        QFETCH(int, px);
        QFETCH(double, dpr);
        const QString text = u"电话 13812345678 转 8"_s;
        const int pad = int(std::lround(px * dpr));
        const QPoint origin(pad * 2, pad * 2);
        const QSize size(pad * 2 * 2 + pad * 14, pad * 4);
        const QImage image = drawnAt(text, family, px, dpr, origin, size);
        // The truth: the ink of the digits drawn alone at the same place,
        // and of the two characters before them.
        QFont font(family);
        font.setPixelSize(int(std::lround(px * dpr)));
        const QFontMetricsF fm(font);
        const QString before = u"电话 "_s;
        const QPoint digitsAt(origin.x() + int(std::lround(fm.horizontalAdvance(before))), origin.y());
        const QPair<int, int> digits = inkColumns(drawnAt(u"13812345678"_s, family, px, dpr, digitsAt, size), Qt::white);
        const QPair<int, int> word = inkColumns(drawnAt(u"电话"_s, family, px, dpr, origin, size), Qt::white);
        QVERIFY(digits.first > word.second);

        // As CaptureOcr reads: larger first below 150 %, positions divided back.
        const double scale = ws::capture::ocrUpscale(image.size(), dpr);
        QImage look = image;
        if (scale > 1.0)
            look = image.scaled(int(std::lround(image.width() * scale)), int(std::lround(image.height() * scale)), Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation);
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        QList<ws::OcrPiece> pieces;
        QVERIFY2(ocr->readPieces(look, &pieces, &error), qPrintable(error));
        // The line with the number (the reader may cut "转 8" off as a line of its own).
        const ws::OcrPiece* piece = nullptr;
        for (const ws::OcrPiece& p : std::as_const(pieces)) {
            if (p.text.contains(u"13812345678"_s))
                piece = &p;
        }
        QVERIFY(piece);
        ws::capture::RedactLine line;
        line.text = piece->text;
        for (const QPointF& p : piece->quad)
            line.quad.append(p / scale);
        line.chars = piece->chars;
        QCOMPARE(line.chars.size(), line.text.size());
        const int from = int(line.text.indexOf(u"13812345678"_s));
        const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
        const QRect rough = ws::capture::matchBox(line, from, from + 11);
        const QRect box = ws::capture::matchBox(line, from, from + 11, gray);
        QString runs; // the ink round the number's right end, for a failure to be understood
        {
            bool inRun = false;
            for (int x = digits.second - 10; x < std::min(image.width(), digits.second + 4 * px); ++x) {
                bool ink = false;
                for (int y = 0; y < gray.height() && !ink; ++y)
                    ink = qGray(gray.pixel(x, y)) < 128;
                if (ink != inRun) {
                    runs += (ink ? u" ["_s : u"-"_s) + QString::number(ink ? x : x - 1) + (ink ? u""_s : u"]"_s);
                    inRun = ink;
                }
            }
        }
        const QString report = u"box %1..%2 (reader alone %6..%7), digits %3..%4, word ends %5, ink%8, chars %9 after the number %10, quad %11..%12"_s
                                   .arg(box.left()).arg(box.right()).arg(digits.first).arg(digits.second).arg(word.second)
                                   .arg(rough.left()).arg(rough.right()).arg(runs)
                                   .arg(line.chars.size()).arg(line.text.mid(from + 11))
                                   .arg(line.quad[0].x()).arg(line.quad[1].x());
        QVERIFY2(std::abs(box.left() - digits.first) <= 2, qPrintable(report));
        QVERIFY2(std::abs(box.right() - digits.second) <= 2, qPrintable(report));
        QVERIFY2(box.left() > word.second, qPrintable(report));
        // And findSensitive finds that one number and nothing else.
        const QList<ws::capture::RedactHit> hits = ws::capture::findSensitive({line}, ws::capture::RedactRules(), {}, gray);
        QCOMPARE(hits.size(), 1);
        QVERIFY2(hits[0].box.left() <= digits.first && hits[0].box.right() >= digits.second, qPrintable(report));
        QVERIFY2(hits[0].box.left() > word.second, qPrintable(report));
    }

    void nothing() { QCOMPARE(read(drawn({}, 14, Qt::black, Qt::white)), QString()); }

    static ws::OcrPiece piece(double left, double top, double right, const QString& text, double height = 16)
    {
        ws::OcrPiece p;
        p.quad = QPolygonF(QRectF(left, top, right - left, height));
        p.text = text;
        return p;
    }

    // Columns where the lines with pieces side by side leave a gap all the
    // way down; a title across them goes in the first; two pieces close
    // together are one cell.
    void tableFromPieces()
    {
        const QList<ws::OcrPiece> pieces {
            piece(100, 0, 400, u"2026 年销售表"_s),
            piece(0, 30, 60, u"名称"_s), piece(200, 30, 260, u"数量"_s), piece(400, 30, 460, u"单价"_s),
            piece(0, 60, 40, u"Apple"_s), piece(46, 60, 120, u"Pie"_s), piece(200, 60, 230, u"12"_s), piece(400, 60, 470, u"3.50"_s),
            piece(0, 90, 80, u"香蕉"_s), piece(400, 91, 450, u"2.00"_s), // no quantity
        };
        const QList<QStringList> table = ws::ocrTable(pieces);
        QCOMPARE(table.size(), 4);
        QCOMPARE(table[0], (QStringList {u"2026 年销售表"_s, {}, {}}));
        QCOMPARE(table[1], (QStringList {u"名称"_s, u"数量"_s, u"单价"_s}));
        QCOMPARE(table[2], (QStringList {u"Apple Pie"_s, u"12"_s, u"3.50"_s}));
        QCOMPARE(table[3], (QStringList {u"香蕉"_s, {}, u"2.00"_s}));
    }

    // Not a table: lines one piece each, or gaps that do not line up.
    void noTableFromPieces()
    {
        QVERIFY(ws::ocrTable({piece(0, 0, 300, u"第一行"_s), piece(0, 30, 280, u"第二行"_s), piece(0, 60, 200, u"第三行"_s)}).isEmpty());
        QVERIFY(ws::ocrTable({piece(0, 0, 50, u"a"_s), piece(60, 0, 200, u"b"_s), piece(0, 30, 120, u"c"_s), piece(130, 30, 200, u"d"_s)}).isEmpty());
        QVERIFY(ws::ocrTable({piece(0, 0, 50, u"a"_s), piece(200, 0, 260, u"b"_s)}).isEmpty()); // one line
    }

    // The table model's words as cells: placed as HTML places them, a cell
    // from above pushing those under it to the right.
    void tableStructureFromWords()
    {
        const QStringList words {u"<thead>"_s, u"<tr>"_s, u"<td"_s, u" rowspan=\"2\""_s, u">"_s, u"</td>"_s, u"<td"_s, u" colspan=\"2\""_s, u">"_s, u"</td>"_s,
            u"</tr>"_s, u"<tr>"_s, u"<td></td>"_s, u"<td></td>"_s, u"</tr>"_s, u"</thead>"_s, u"<tbody>"_s, u"<tr>"_s, u"<td></td>"_s, u"<td></td>"_s,
            u"<td></td>"_s, u"</tr>"_s, u"</tbody>"_s};
        std::vector<QRectF> boxes;
        for (int i = 0; i < 7; ++i)
            boxes.emplace_back(10.0 * i, 0, 8, 8);
        const ws::table::Structure s = ws::table::structureOf(words, boxes);
        QCOMPARE(s.rows, 3);
        QCOMPARE(s.columns, 3);
        QCOMPARE(s.cells.size(), std::size_t(7));
        const auto at = [&](std::size_t i) { return QList<int> {s.cells[i].row, s.cells[i].column, s.cells[i].rows, s.cells[i].columns}; };
        QCOMPARE(at(0), (QList<int> {0, 0, 2, 1}));
        QCOMPARE(at(1), (QList<int> {0, 1, 1, 2}));
        QCOMPARE(at(2), (QList<int> {1, 1, 1, 1})); // beside the cell from above
        QCOMPARE(at(3), (QList<int> {1, 2, 1, 1}));
        QCOMPARE(at(6), (QList<int> {2, 2, 1, 1}));
        QCOMPARE(s.cells[3].box, QRectF(30, 0, 8, 8)); // the boxes in the cells' order

        // A cell said to reach below the last row ends there; nothing is no table.
        const ws::table::Structure deep = ws::table::structureOf({u"<tr>"_s, u"<td"_s, u" rowspan=\"9\""_s, u">"_s, u"</td>"_s, u"<td></td>"_s, u"</tr>"_s}, {});
        QCOMPARE(deep.rows, 1);
        QCOMPARE(deep.cells[0].rows, 1);
        QCOMPARE(ws::table::structureOf({}, {}).rows, 0);
    }

    // Lines put into the model's cells: by the cell they cover, two lines of
    // one cell together, a line read across two cells cut between them, and
    // a line beside the cells in the nearest.
    void tableFilledFromPieces()
    {
        ws::table::Structure s;
        s.rows = 3;
        s.columns = 3;
        const auto cell = [&](int row, int column, QRectF box, int rows = 1, int columns = 1) { s.cells.push_back({row, column, rows, columns, box}); };
        cell(0, 0, {0, 0, 100, 60}, 2, 1); // 部门, down two rows
        cell(0, 1, {110, 0, 200, 25}, 1, 2); // 上半年, across two columns
        cell(1, 1, {110, 32, 90, 25});
        cell(1, 2, {215, 32, 90, 25});
        cell(2, 0, {0, 68, 100, 50});
        cell(2, 1, {110, 68, 90, 50});
        cell(2, 2, {215, 68, 90, 50});
        ws::OcrPiece both = piece(120, 36, 300, u"一季度二季度"_s); // read as one line
        for (int i = 0; i < 6; ++i)
            both.chars.append({i, i < 3 ? 0.08f + 0.1f * static_cast<float>(i) : 0.62f + 0.1f * static_cast<float>(i - 3)});
        const QList<ws::OcrPiece> pieces {
            piece(20, 20, 70, u"部门"_s), piece(180, 4, 240, u"上半年"_s), both,
            piece(10, 72, 90, u"研发"_s), piece(10, 94, 90, u"一部"_s), // two lines in a cell
            piece(120, 72, 190, u"Quarterly"_s), piece(120, 94, 180, u"report"_s),
            piece(310, 80, 360, u"8192"_s), // just outside the last cell
        };
        const ws::OcrTable table = ws::table::filled(s, pieces);
        QCOMPARE(table.rows.size(), 3);
        QCOMPARE(table.rows[0], (QStringList {u"部门"_s, u"上半年"_s, {}}));
        QCOMPARE(table.rows[1], (QStringList {{}, u"一季度"_s, u"二季度"_s}));
        QCOMPARE(table.rows[2], (QStringList {u"研发一部"_s, u"Quarterly report"_s, u"8192"_s}));
        QCOMPARE(table.spans, (QList<ws::OcrTable::Span> {{0, 0, 2, 1}, {0, 1, 1, 2}}));
        QVERIFY(table.standsAsTable());
        QCOMPARE(table.tabbed(), u"部门\t上半年\t\n\t一季度\t二季度\n研发一部\tQuarterly report\t8192"_s);
        QCOMPARE(table.html(), u"<table><tr><td rowspan=\"2\">部门</td><td colspan=\"2\">上半年</td></tr><tr><td>一季度</td><td>二季度</td></tr>"
                               "<tr><td>研发一部</td><td>Quarterly report</td><td>8192</td></tr></table>"_s);

        // No line of writing is torn here; a title above and a note below the
        // cells get rows of their own, the merged cells moving down with theirs.
        int torn = -1;
        QList<ws::OcrPiece> more = pieces;
        more.append(piece(60, -40, 260, u"上半年业绩"_s));
        more.append(piece(0, 130, 160, u"注：单位万元"_s));
        const ws::OcrTable titled = ws::table::filled(s, more, &torn);
        QCOMPARE(torn, 0);
        QCOMPARE(titled.rows.size(), 5);
        QCOMPARE(titled.rows.first(), (QStringList {u"上半年业绩"_s, {}, {}}));
        QCOMPARE(titled.rows.last(), (QStringList {u"注：单位万元"_s, {}, {}}));
        QCOMPARE(titled.spans, (QList<ws::OcrTable::Span> {{1, 0, 2, 1}, {1, 1, 1, 2}}));

        // A row too many, as the model now and then sees one: 一季度 and 二季度,
        // side by side on the screen, would be in two rows.
        ws::table::Structure wrong = s;
        wrong.rows = 4;
        wrong.cells[3] = {3, 2, 1, 1, QRectF(215, 32, 90, 25)};
        ws::OcrPiece first = piece(120, 36, 190, u"一季度"_s), second = piece(225, 36, 300, u"二季度"_s);
        ws::table::filled(wrong, {first, second, piece(20, 20, 70, u"部门"_s), piece(10, 80, 90, u"研发"_s)}, &torn);
        QCOMPARE(torn, 1);
    }

    // A ruled table's cells from the lines drawn in the picture: the squares
    // between them, two with no line between them one cell. Selected inside
    // its outer border it is the same table; ruled across only it has no
    // cells to be told from its lines.
    void tableFromRuledLines()
    {
        const int x[] = {20, 160, 300, 440};
        const int y[] = {20, 60, 100, 140, 180};
        const auto drawn = [&](bool down, const QColor& paper, const QColor& ink) {
            QImage image(460, 200, QImage::Format_RGB32);
            image.fill(paper);
            QPainter painter(&image);
            painter.setPen(ink);
            painter.drawRect(x[0], y[0], x[3] - x[0], y[4] - y[0]);
            for (int r = 1; r < 4; ++r)
                painter.drawLine(r == 3 ? x[1] : x[0], y[r], x[3], y[r]); // the first column's last cell is two rows high
            if (down) {
                painter.drawLine(x[1], y[0], x[1], y[4]);
                painter.drawLine(x[2], y[1], x[2], y[4]); // the heading's second cell is two columns wide
            }
            // Writing in a cell, with strokes as tall as writing is: none of it a line of the table.
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(16);
            font.setUnderline(true);
            painter.setFont(font);
            painter.setPen(ink);
            painter.drawText(QRect(x[1], y[2], x[2] - x[1], y[3] - y[2]), Qt::AlignCenter, u"Illustrated|11"_s);
            return image;
        };
        const auto check = [&](const ws::table::Structure& s, const char* what) {
            QVERIFY2(s.rows == 4 && s.columns == 3 && s.cells.size() == 10,
                qPrintable(u"%1: %2 x %3, %4 cells"_s.arg(QLatin1StringView(what)).arg(s.rows).arg(s.columns).arg(s.cells.size())));
            const auto at = [&](std::size_t i) { return QList<int> {s.cells[i].row, s.cells[i].column, s.cells[i].rows, s.cells[i].columns}; };
            QCOMPARE(at(0), (QList<int> {0, 0, 1, 1}));
            QCOMPARE(at(1), (QList<int> {0, 1, 1, 2}));
            QCOMPARE(at(5), (QList<int> {2, 0, 2, 1}));
            QCOMPARE(at(9), (QList<int> {3, 2, 1, 1}));
        };
        const ws::table::Structure s = ws::table::ruledStructure(drawn(true, Qt::white, QColor(0x90, 0x90, 0x90)), 20);
        check(s, "light");
        QVERIFY(std::abs(s.cells[1].box.left() - x[1]) <= 1.5 && std::abs(s.cells[1].box.right() - x[3]) <= 1.5);
        QVERIFY(std::abs(s.cells[5].box.top() - y[2]) <= 1.5 && std::abs(s.cells[5].box.bottom() - y[4]) <= 1.5);
        check(ws::table::ruledStructure(drawn(true, QColor(0x1f, 0x1f, 0x1f), QColor(0x60, 0x60, 0x60)), 20), "dark");
        // Without its outer border (what was selected ends 3 pixels inside it).
        check(ws::table::ruledStructure(drawn(true, Qt::white, QColor(0x90, 0x90, 0x90)).copy(x[0] + 3, y[0] + 3, x[3] - x[0] - 6, y[4] - y[0] - 6), 20), "inside");
        QCOMPARE(ws::table::ruledStructure(drawn(false, Qt::white, QColor(0x90, 0x90, 0x90)), 20).rows, 0);
        QCOMPARE(ws::table::ruledStructure(QImage(), 20).rows, 0);
    }

    // What a spreadsheet would change is marked as text; the rest is escaped
    // and left for it to read as it likes. One column of words is no table.
    void tableAsHtml()
    {
        ws::OcrTable table;
        table.rows = {{u"编号"_s, u"A<B & C"_s}, {u"007"_s, u"123456789012345678"_s}, {u"3-4"_s, u"1E5"_s}, {u"12.50"_s, u"2026-11-26"_s}};
        const QString text = u" style='mso-number-format:\"\\@\"'"_s;
        QCOMPARE(table.html(), u"<table><tr><td>编号</td><td>A&lt;B &amp; C</td></tr><tr><td%1>007</td><td%1>123456789012345678</td></tr>"
                               "<tr><td%1>3-4</td><td%1>1E5</td></tr><tr><td>12.50</td><td>2026-11-26</td></tr></table>"_s.arg(text));
        QVERIFY(table.standsAsTable());
        ws::OcrTable lines;
        lines.rows = {{u"第一行"_s, {}}, {u"第二行"_s, {}}, {u"第三行"_s, u"旁边"_s}};
        QVERIFY(!lines.standsAsTable());
        QVERIFY(!ws::OcrTable().standsAsTable());
    }

    // How it goes on the clipboard: a whole page as browsers put theirs, with
    // every offset true. Given a bare <table>, WPS pasted the header too.
    void tableOnTheClipboard()
    {
        ws::OcrTable table;
        table.rows = {{u"姓名"_s, u"工号"_s}, {u"张三"_s, u"007"_s}};
        const QByteArray part = table.html().toUtf8();
        const QByteArray bytes = ws::cfhtml::make(part);
        const auto offset = [&bytes](QByteArrayView key) {
            const qsizetype at = bytes.indexOf(key);
            return at < 0 ? -1 : bytes.mid(at + key.size(), 10).toInt();
        };
        QVERIFY(bytes.startsWith("Version:0.9\r\nStartHTML:"));
        const int start = offset("StartHTML:");
        const int from = offset("StartFragment:");
        const int to = offset("EndFragment:");
        QCOMPARE(offset("EndHTML:"), int(bytes.size()));
        QVERIFY(bytes.mid(start).startsWith("<html><body>"));
        QCOMPARE(bytes.mid(from, to - from), part);
        QVERIFY(bytes.left(from).endsWith("<!--StartFragment-->"));
        QVERIFY(bytes.mid(to).startsWith("<!--EndFragment-->"));
        QVERIFY(bytes.endsWith("</body></html>"));
    }

    // A table drawn and read for real: its cells come back in place.
    void tableRead()
    {
        const QList<QStringList> cells {{u"姓名"_s, u"部门"_s, u"工号"_s}, {u"张三"_s, u"研发部"_s, u"1024"_s},
            {u"李四"_s, u"市场部"_s, u"2048"_s}, {u"Alice"_s, u"Sales"_s, u"4096"_s}};
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(16);
        QImage image(520, 40 * static_cast<int>(cells.size()) + 20, QImage::Format_RGB32);
        image.fill(Qt::white);
        {
            QPainter painter(&image);
            painter.setFont(font);
            painter.setPen(Qt::black);
            for (qsizetype r = 0; r < cells.size(); ++r) {
                for (qsizetype c = 0; c < cells[r].size(); ++c)
                    painter.drawText(20 + 170 * static_cast<int>(c), 40 * static_cast<int>(r + 1), cells[r][c]);
            }
        }
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        QStringList lines;
        QList<QStringList> table;
        QVERIFY2(ocr->read(image, &lines, &error, &table), qPrintable(error));
        QCOMPARE(lines.size(), cells.size());
        QCOMPARE(table, cells);
        // readTable without the table model: the same rows, nothing merged.
        ws::PaddleOcr::setTableModel({});
        ws::OcrTable plain;
        QVERIFY2(ocr->readTable(image, 1.0, &lines, &plain, &error), qPrintable(error));
        QCOMPARE(plain.rows, cells);
        QVERIFY(plain.spans.isEmpty());
    }

    // With the table model (what the screenshot plugin has in table\): a ruled
    // table with a heading across two columns and a cell down two rows comes
    // back with both merged; sentences are no table to it either.
    void tableReadWithModel()
    {
        ws::PaddleOcr::setTableModel(QString::fromUtf8(WINSHUN_TABLE_MODEL));
        QVERIFY(ws::PaddleOcr::hasTableModel());
        const auto restore = qScopeGuard([] { ws::PaddleOcr::setTableModel({}); });
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(16);
        QImage image(460, 190, QImage::Format_RGB32);
        image.fill(Qt::white);
        {
            QPainter painter(&image);
            painter.setFont(font);
            painter.setPen(QColor(0x90, 0x90, 0x90));
            const int x[] = {20, 160, 300, 440};
            const int y[] = {20, 60, 100, 140, 180};
            painter.drawRect(x[0], y[0], x[3] - x[0], y[4] - y[0]);
            for (int r = 1; r < 4; ++r)
                painter.drawLine(r == 3 ? x[1] : x[0], y[r], x[3], y[r]);
            painter.drawLine(x[1], y[0], x[1], y[4]);
            painter.drawLine(x[2], y[1], x[2], y[4]);
            painter.setPen(Qt::black);
            const auto cell = [&](int column, int row, int columns, int rows, const QString& text) {
                painter.drawText(QRect(x[column], y[row], x[column + columns] - x[column], y[row + rows] - y[row]), Qt::AlignCenter, text);
            };
            cell(0, 0, 1, 1, u"部门"_s);
            cell(1, 0, 2, 1, u"上半年"_s);
            cell(0, 1, 1, 1, u"名称"_s);
            cell(1, 1, 1, 1, u"一季度"_s);
            cell(2, 1, 1, 1, u"二季度"_s);
            cell(0, 2, 1, 2, u"研发部"_s);
            cell(1, 2, 1, 1, u"1024"_s);
            cell(2, 2, 1, 1, u"2048"_s);
            cell(1, 3, 1, 1, u"4096"_s);
            cell(2, 3, 1, 1, u"8192"_s);
        }
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        QStringList lines;
        ws::OcrTable table;
        QVERIFY2(ocr->readTable(image, 1.0, &lines, &table, &error), qPrintable(error));
        const QList<QStringList> cells {{u"部门"_s, u"上半年"_s, {}}, {u"名称"_s, u"一季度"_s, u"二季度"_s}, {u"研发部"_s, u"1024"_s, u"2048"_s},
            {{}, u"4096"_s, u"8192"_s}};
        QVERIFY2(table.rows == cells, qPrintable(table.html()));
        QCOMPARE(table.spans, (QList<ws::OcrTable::Span> {{0, 1, 1, 2}, {2, 0, 2, 1}}));

        QImage words(520, 150, QImage::Format_RGB32);
        words.fill(Qt::white);
        {
            QPainter painter(&words);
            painter.setFont(font);
            painter.setPen(Qt::black);
            const QStringList sentences {u"截图是日常办公里最常用的功能之一，很多时候截下来的是一段文字。"_s,
                u"文字识别把图片里的字变回可以选中、复制和搜索的文本。"_s, u"识别完成后可以直接复制全部，也可以只选中其中一部分。"_s,
                u"如果是外文，还能顺手翻译成中文，译文显示在原文下方。"_s};
            for (qsizetype i = 0; i < sentences.size(); ++i)
                painter.drawText(16, 34 + 30 * static_cast<int>(i), sentences[i]);
        }
        QVERIFY2(ocr->readTable(words, 1.0, &lines, &table, &error), qPrintable(error));
        QCOMPARE(lines.size(), 4);
        QVERIFY2(table.isEmpty(), qPrintable(table.tabbed()));
    }

    // GitHub #765: narrow digits right-aligned in one cell and left-aligned in
    // the next (Excel default gridlines) can be detected as a single OCR piece
    // ("12") spanning the cell border. `table::filled()` must split it along
    // the cell boundary even when each cell holds less than `box.height()` px.
    void tableSplitsNarrowAdjacentCells()
    {
        ws::table::Structure s;
        s.rows = 3;
        s.columns = 3;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c)
                s.cells.push_back({r, c, 1, 1, QRectF(c * 72.0, r * 20.0, 72.0, 20.0)});
        }
        const auto merged = [](double y, const QString& text) {
            ws::OcrPiece p;
            p.quad = {QPointF(63, y), QPointF(83, y), QPointF(83, y + 18), QPointF(63, y + 18)};
            p.text = text;
            p.chars = {{0, 0.25f}, {1, 0.75f}};
            return p;
        };
        const auto single = [](double x, double y, const QString& text) {
            ws::OcrPiece p;
            p.quad = {QPointF(x, y), QPointF(x + 10, y), QPointF(x + 10, y + 18), QPointF(x, y + 18)};
            p.text = text;
            p.chars = {{0, 0.5f}};
            return p;
        };
        const QList<ws::OcrPiece> pieces {
            merged(1, u"12"_s), single(146, 1, u"3"_s),
            merged(21, u"45"_s), single(146, 21, u"6"_s),
            merged(41, u"78"_s), single(146, 41, u"9"_s),
        };
        const ws::OcrTable filled = ws::table::filled(s, pieces);
        const QList<QStringList> expected {{u"1"_s, u"2"_s, u"3"_s}, {u"4"_s, u"5"_s, u"6"_s}, {u"7"_s, u"8"_s, u"9"_s}};
        QCOMPARE(filled.rows, expected);

        // Also check a single cell whose text slightly grazes the neighboring
        // cell border (no character center inside the neighbor): must NOT split.
        ws::OcrPiece grazing;
        grazing.quad = {QPointF(62, 1), QPointF(76, 1), QPointF(76, 19), QPointF(62, 19)};
        grazing.text = u"10"_s;
        grazing.chars = {{0, 0.25f}, {1, 0.60f}}; // both centers at x=65.5 and x=70.4 (< 72)
        const ws::OcrTable kept = ws::table::filled(s, {grazing, single(146, 1, u"3"_s), single(10, 21, u"a"_s), single(146, 21, u"b"_s)});
        QCOMPARE(kept.rows[0][0], u"10"_s);
        QVERIFY(kept.rows[0][1].isEmpty());

        // Also test ruledStructure when horizontal gridlines extend slightly
        // past the outermost vertical line (cropped spreadsheet margin, #765).
        QImage grid(232, 92, QImage::Format_RGB32);
        grid.fill(Qt::white);
        {
            QPainter painter(&grid);
            painter.setPen(QColor(0xE6, 0xE6, 0xE6));
            for (int y = 18; y <= 74; y += 18)
                painter.drawLine(0, y, grid.width() - 1, y);
            for (int x : {0, 72, 144, 216}) // 16 px overhang on the right (< 0.8 * textHeight)
                painter.drawLine(x, 0, x, grid.height() - 1);
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(13);
            painter.setFont(font);
            painter.setPen(Qt::black);
            const char16_t rows[3][3] = {{u'1', u'2', u'3'}, {u'4', u'5', u'6'}, {u'7', u'8', u'9'}};
            for (int r = 0; r < 3; ++r) {
                const int top = 18 + r * 18;
                painter.drawText(QRect(0, top, 70, 18), Qt::AlignRight | Qt::AlignVCenter, QString(rows[r][0]));
                painter.drawText(QRect(74, top, 70, 18), Qt::AlignLeft | Qt::AlignVCenter, QString(rows[r][1]));
                painter.drawText(QRect(146, top, 70, 18), Qt::AlignLeft | Qt::AlignVCenter, QString(rows[r][2]));
            }
        }
        const ws::table::Structure cropped = ws::table::ruledStructure(grid, 22);
        QVERIFY2(cropped.rows >= 3 && cropped.columns >= 3,
            qPrintable(u"cropped grid lost its lines: %1 x %2"_s.arg(cropped.rows).arg(cropped.columns)));

        ws::PaddleOcr::setTableModel(QString::fromUtf8(WINSHUN_TABLE_MODEL));
        const auto restore = qScopeGuard([] { ws::PaddleOcr::setTableModel({}); });
        QString error;
        const std::unique_ptr<ws::PaddleOcr> ocr = ws::PaddleOcr::load(QCoreApplication::applicationDirPath(), 2, &error);
        QVERIFY2(ocr, qPrintable(error));
        QStringList lines;
        ws::OcrTable table;
        QVERIFY2(ocr->readTable(grid, 1.0, &lines, &table, &error), qPrintable(error));
        QVERIFY2(table.rows == expected, qPrintable(table.tabbed()));
    }

    // 合并换行: joins soft-wrapped lines inside paragraphs while preserving
    // blank-line paragraph breaks, sentence boundaries, and list items.
    void mergeLines()
    {
        using ws::capture::CaptureOcr;
        QCOMPARE(CaptureOcr::mergeLines(u"这是一段中文\n被截断了。\n第二段还没\n说完。"_s),
            u"这是一段中文被截断了。\n第二段还没说完。"_s);
        QCOMPARE(CaptureOcr::mergeLines(u"The quick brown fox\njumps over the lazy dog.\n\nNext para\ncontinues."_s),
            u"The quick brown fox jumps over the lazy dog.\n\nNext para continues."_s);
        QCOMPARE(CaptureOcr::mergeLines(u"The trans-\nlation works."_s), u"The translation works."_s);
        QCOMPARE(CaptureOcr::mergeLines(u"先用 Win\nShun 处理"_s), u"先用 Win Shun 处理"_s);
        QCOMPARE(CaptureOcr::mergeLines(u"清单：\n- 第一项\n1. 第二项\n2、第三项"_s),
            u"清单：\n- 第一项\n1. 第二项\n2、第三项"_s);
        QVERIFY(CaptureOcr::mergeLines(u" \n\t "_s).isEmpty());
    }

    void translationRetryIsBounded()
    {
        using namespace ws::capture;
        QList<TextBlock> blocks;
        for (int i = 0; i < 36; ++i)
            blocks.append(TextBlock {{}, QString::number(i)});
        const auto batches = translationBatches(blocks);
        QCOMPARE(batches.size(), 1);
        const auto retry = batches.first().retry(blocks);
        QCOMPARE(retry.size(), 4);
        QStringList parts;
        qsizetype next = 0;
        for (const auto& group : retry) {
            QCOMPARE(group.first, next);
            next += group.count;
            parts.append(group.text);
            QVERIFY(group.retry(blocks).isEmpty());
        }
        QCOMPARE(next, blocks.size());
        QCOMPARE(parts.join(u'\n'), batches.first().text);
        blocks[0].text = QString(2400, u'a');
        const auto split = translationBatches(blocks);
        QCOMPARE(split.size(), 2);
        QVERIFY(split.first().retry(blocks).isEmpty());
        QCOMPARE(split.last().retry(blocks).last().first, 28);
    }

    // Modern in-place translation: improved paragraph/inline grouping, adaptive
    // frosted backdrop on complex/photo grounds, vector layout zoom sharpness,
    // zero-reOCR selectableLines(), and floating bar / hover tip chrome.
    void modernTranslationLayoutAndChrome()
    {
        using namespace ws::capture;
        const auto line = [](double x, double y, double w, double h, const QString& text) {
            RedactLine l;
            l.quad = QPolygonF({QPointF(x, y), QPointF(x + w, y), QPointF(x + w, y + h), QPointF(x, y + h)});
            l.text = text;
            return l;
        };

        // 1. Inline same-row split fragments merge cleanly; columns stay separate.
        const QList<TextBlock> inlineMerged = ocrBlocks({
            line(20, 20, 80, 22, u"Click"_s),
            line(108, 20, 60, 22, u"Save"_s),
            line(176, 20, 110, 22, u"to apply"_s),
            line(420, 20, 90, 22, u"Cancel"_s),
        });
        QCOMPARE(inlineMerged.size(), 2);
        QCOMPARE(inlineMerged[0].text, u"Click Save to apply"_s);
        QCOMPARE(inlineMerged[1].text, u"Cancel"_s);

        // 2. Narrow card paragraph (5*h wide), first-line indent, and centred dialog lines merge.
        const QList<TextBlock> narrowCard = ocrBlocks({
            line(20, 20, 120, 24, u"Your session will"_s),
            line(20, 48, 88, 24, u"expire soon."_s),
        });
        QCOMPARE(narrowCard.size(), 1);
        QCOMPARE(narrowCard[0].text, u"Your session will expire soon."_s);

        const QList<TextBlock> indented = ocrBlocks({
            line(60, 20, 200, 24, u"First line indented right"_s),
            line(20, 48, 240, 24, u"and wraps back to the margin."_s),
        });
        QCOMPARE(indented.size(), 1);

        const QList<TextBlock> centred = ocrBlocks({
            line(100, 20, 200, 24, u"Are you sure you want"_s),
            line(140, 48, 120, 24, u"to delete this?"_s),
        });
        QCOMPARE(centred.size(), 1);

        // 3. Adaptive backdrop: flat UI -> solid cover; photo/gradient -> frosted card.
        QImage flatUi(480, 180, QImage::Format_RGB32);
        flatUi.fill(QColor(248, 249, 251));
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(20);
        {
            QPainter p(&flatUi);
            p.setFont(font);
            p.setPen(QColor(24, 26, 32));
            p.drawText(24, 52, u"Enable hardware acceleration"_s);
        }
        const BackdropInfo flatInfo = analyzeBackdrop(flatUi, QRect(20, 28, 300, 32));
        QVERIFY(!flatInfo.complex);
        QVERIFY(!flatInfo.dark);

        QImage gradientPhoto(640, 340, QImage::Format_RGB32);
        {
            QPainter p(&gradientPhoto);
            QLinearGradient g(0, 0, 640, 340);
            g.setColorAt(0.0, QColor(18, 32, 68));
            g.setColorAt(0.5, QColor(94, 42, 118));
            g.setColorAt(1.0, QColor(20, 116, 134));
            p.fillRect(gradientPhoto.rect(), g);
            // Textured stripes simulating photo/comic detail behind text.
            for (int x = 0; x < 640; x += 14)
                p.fillRect(x, 0, 6, 340, QColor(255, 255, 255, 36));
            p.setFont(font);
            p.setPen(Qt::white);
            p.drawText(36, 70, u"Press Start to continue your adventure"_s);
            p.drawText(36, 150, u"HP 100 / MP 80"_s);
            p.drawText(36, 230, u"Configure display and audio preferences"_s);
        }
        const BackdropInfo photoInfo = analyzeBackdrop(gradientPhoto, QRect(32, 46, 390, 32));
        QVERIFY(photoInfo.complex);
        QVERIFY(photoInfo.dark);

        // 4. Structured TranslatedLayout: pending skeleton, frosted cards, full selectableLines(),
        //    zero-reOCR even on truncated blocks, and crisp 2x vector zoom rendering.
        QList<TextBlock> photoBlocks {
            {QRect(32, 46, 390, 32), u"Press Start to continue your adventure"_s, 30.0, 1, true},
            {QRect(32, 126, 150, 32), u"HP 100 / MP 80"_s, 30.0, 1, true},
            {QRect(32, 206, 180, 32), u"Configure display"_s, 30.0, 1, true},
        };
        const TranslatedLayout pending = buildPendingLayout(gradientPhoto, photoBlocks, font);
        QVERIFY(pending.hasPending());
        QCOMPARE(pending.blocks.size(), 3);
        const TranslatedLayout preview = buildTranslatedLayout(gradientPhoto, photoBlocks,
            {u"按下开始"_s, {}, {}}, font, {true, true, true});
        QVERIFY(preview.hasPending());
        QCOMPARE(preview.blocks[0].display, u"按下开始"_s);
        QVERIFY(preview.blocks[1].display.isEmpty());
        QVERIFY(preview.selectableLines().isEmpty());
        QVERIFY(preview.allTranslatedText().isEmpty());
        QVERIFY(renderTranslatedLayout(gradientPhoto, preview) != renderTranslatedLayout(gradientPhoto, pending));

        const QStringList photoTranslations {
            u"按下开始键继续你的精彩冒险旅程"_s,
            u"生命 100 / 魔力 80"_s,
            u"配置显示器分辨率、刷新率与音频输出偏好设置"_s,
        };
        QElapsedTimer timer;
        timer.start();
        const TranslatedLayout layout = buildTranslatedLayout(gradientPhoto, photoBlocks, photoTranslations, font);
        const qint64 buildMs = timer.elapsed();
        QVERIFY(!layout.hasPending());
        QCOMPARE(layout.blocks.size(), 3);
        QVERIFY(layout.blocks[0].frosted);
        QVERIFY(!layout.blocks[0].blurred.isNull());
        QVERIFY(layout.blocks[0].blurred.sizeInBytes() < 2048); // tiny pre-blurred patch (~1 KB)
        QCOMPARE(layout.blockAt(QPointF(60, 60)), 0);
        QCOMPARE(layout.blockAt(QPointF(620, 320)), -1);

        // selectableLines() provides complete translated text immediately (zero re-OCR).
        const QList<RedactLine> selectable = layout.selectableLines();
        QVERIFY(selectable.size() >= 3);
        QString joined;
        for (const RedactLine& rl : selectable) {
            QVERIFY(!rl.chars.isEmpty());
            joined += rl.text + u' ';
        }
        QVERIFY2(joined.contains(u"按下开始键"_s), qPrintable(joined));
        QVERIFY2(joined.contains(u"音频输出偏好设置"_s), qPrintable(joined));

        // Measure 2x vector paint latency.
        QImage zoomed(gradientPhoto.size() * 2, QImage::Format_ARGB32_Premultiplied);
        timer.restart();
        {
            QPainter p(&zoomed);
            p.drawImage(zoomed.rect(), gradientPhoto);
            paintTranslatedLayout(p, gradientPhoto, layout, 2.0, QPointF(0, 0), QRectF(zoomed.rect()), 0);
        }
        const qint64 paint2xMs = timer.elapsed();
        qInfo("TranslateOverlay: build=%lld ms, 2x vector paint=%lld ms, blocks=%lld",
            static_cast<long long>(buildMs), static_cast<long long>(paint2xMs),
            static_cast<long long>(layout.blocks.size()));

        // 5. Floating bar & hover tooltip chrome across modes, themes, and DPI.
        const TranslateChromeLook lightLook {false, QColor(0x0F, 0x6C, 0xBD), QColor(), 6.0};
        const TranslateChromeLook darkLook {true, QColor(0x4C, 0xC2, 0xFF), QColor(), 6.0};
        const TranslateBarState readyState {TranslateBarState::Mode::Ready, true, true, u"zh"_s, {}, {}, false};
        const TranslateBarState busyState {TranslateBarState::Mode::Busy, true, true, {}, u"正在翻译 3/8…"_s, {}, false};
        const TranslateBarState errState {TranslateBarState::Mode::Error, false, false, {}, u"请先设置翻译服务"_s, u"设置翻译服务…"_s, true};
        const QStringList otherLangErrors {
            u"未找到文字（当前为其他语言识别）"_s,
            u"未找到文字（目前為其他語言辨識）"_s,
            u"No text (other OCR language)"_s,
            u"Нет текста (другой язык OCR)"_s,
        };
        for (const double scale : {1.0, 1.5}) {
            QFont barFont = QGuiApplication::font();
            barFont.setPixelSize(std::max(1, static_cast<int>(std::lround(12.5 * scale))));
            const QFontMetrics barFm(barFont);
            const int maxMsgW = static_cast<int>(std::lround(220.0 * scale));
            for (const QString& msg : otherLangErrors) {
                QVERIFY2(barFm.horizontalAdvance(msg) <= maxMsgW, qUtf8Printable(msg));
                const TranslateBarState withSource {TranslateBarState::Mode::Error, false, false, {}, msg, u"重试"_s, false, true};
                const TranslateBarState noSource {TranslateBarState::Mode::Error, false, false, {}, msg, u"重试"_s, false, false};
                QVERIFY(PinTranslateBar::barSize(noSource, scale).width() < PinTranslateBar::barSize(withSource, scale).width());
                QVERIFY(!PinTranslateBar::picture(noSource, scale, scale > 1.2 ? darkLook : lightLook, -1).isNull());
            }
            for (const TranslateBarState& st : {readyState, busyState, errState}) {
                const QSize sz = PinTranslateBar::barSize(st, scale);
                QVERIFY(!sz.isEmpty());
                const QImage pic = PinTranslateBar::picture(st, scale, scale > 1.2 ? darkLook : lightLook, 1);
                QVERIFY(!pic.isNull());
            }
            const QImage tip = PinTranslateTip::picture(
                u"Configure display and audio preferences"_s,
                u"配置显示器分辨率、刷新率与音频输出偏好设置"_s, scale, darkLook);
            QVERIFY(!tip.isNull());
        }

        // Optional visual inspection export when WINSHUN_VISUAL_OUT is set.
        const QString visualOut = qEnvironmentVariable("WINSHUN_VISUAL_OUT");
        if (!visualOut.isEmpty()) {
            QDir().mkpath(visualOut);
            // (a) Flat light UI + solid replacement + light floating bar + hover tip.
            QImage uiPage(640, 320, QImage::Format_RGB32);
            uiPage.fill(QColor(250, 250, 252));
            {
                QPainter p(&uiPage);
                p.setFont(font);
                p.setPen(QColor(28, 30, 36));
                p.drawText(30, 56, u"Screenshots are read locally on this computer."_s);
                p.drawText(30, 88, u"Nothing leaves until you ask for a translation."_s);
                p.fillRect(QRect(30, 130, 190, 42), QColor(15, 108, 189));
                p.setPen(Qt::white);
                p.drawText(QRect(30, 130, 190, 42), Qt::AlignCenter, u"Save changes"_s);
                p.fillRect(QRect(0, 240, 640, 80), QColor(30, 32, 38));
                p.setPen(QColor(236, 238, 244));
                p.drawText(30, 286, u"Ready · Press Tab to compare original"_s);
            }
            const QList<TextBlock> uiBlocks {
                {QRect(26, 32, 520, 64), u"Screenshots are read locally on this computer. Nothing leaves until you ask for a translation."_s, 30.0, 2, true},
                {QRect(60, 137, 130, 28), u"Save changes"_s, 28.0, 1, true},
                {QRect(26, 262, 420, 30), u"Ready · Press Tab to compare original"_s, 30.0, 1, true},
            };
            const TranslatedLayout uiLayout = buildTranslatedLayout(uiPage, uiBlocks, {
                u"截图完全在这台电脑本地识别，在你主动翻译前不会上传任何内容。"_s,
                u"保存更改"_s,
                u"就绪 · 按 Tab 快速对比原文"_s,
            }, font);
            const QImage uiRendered = renderTranslatedLayout(uiPage, uiLayout);
            const QImage lightBar = PinTranslateBar::picture(readyState, 1.5, lightLook, 1);
            const QImage lightTip = PinTranslateTip::picture(uiBlocks[0].text,
                u"截图完全在这台电脑本地识别，在你主动翻译前不会上传任何内容。"_s, 1.5, lightLook);
            QImage sheetLight(760, 680, QImage::Format_RGB32);
            sheetLight.fill(QColor(232, 236, 242));
            {
                QPainter p(&sheetLight);
                p.drawImage(60, 24, uiRendered);
                p.drawImage(60, 352, lightBar);
                p.drawImage(60, 424, lightTip);
            }
            sheetLight.save(QDir(visualOut).filePath(u"translate-light-ui.png"_s));

            // (b) Complex dark gradient/photo + frosted glass cards + dark bar + dark tip + pending shimmer.
            renderTranslatedLayout(gradientPhoto, preview).save(QDir(visualOut).filePath(u"translate-preview.png"_s));
            const QImage photoRendered = renderTranslatedLayout(gradientPhoto, layout);
            QImage photoPending = gradientPhoto.copy();
            {
                QPainter p(&photoPending);
                paintTranslatedLayout(p, gradientPhoto, pending, 1.0, QPointF(0, 0), QRectF(photoPending.rect()), -1, darkLook.accent, 0.45);
            }
            const QImage darkBar = PinTranslateBar::picture(readyState, 1.5, darkLook, 1);
            const QImage darkBusy = PinTranslateBar::picture(busyState, 1.5, darkLook, -1);
            const QImage darkErr = PinTranslateBar::picture(errState, 1.5, darkLook, 0);
            const TranslateBarState noTextState {TranslateBarState::Mode::Error, false, false, {}, u"图片里没有找到文字"_s, u"重试"_s, false, false};
            const QImage darkNoText = PinTranslateBar::picture(noTextState, 1.5, darkLook, -1);
            const QImage lightNoText = PinTranslateBar::picture(noTextState, 1.5, lightLook, -1);
            const QImage darkTip = PinTranslateTip::picture(photoBlocks[2].text, photoTranslations[2], 1.5, darkLook);
            QImage sheetDark(1360, 660, QImage::Format_RGB32);
            sheetDark.fill(QColor(20, 22, 26));
            {
                QPainter p(&sheetDark);
                p.drawImage(24, 24, photoRendered);
                p.drawImage(688, 24, photoPending);
                p.drawImage(24, 380, darkBar);
                p.drawImage(24, 446, darkBusy);
                p.drawImage(24, 512, darkErr);
                p.drawImage(24, 578, darkNoText);
                p.fillRect(420, 570, lightNoText.width() + 24, lightNoText.height() + 16, QColor(232, 236, 242));
                p.drawImage(432, 578, lightNoText);
                p.drawImage(688, 380, darkTip);
            }
            sheetDark.save(QDir(visualOut).filePath(u"translate-dark-frosted.png"_s));

            // (c) 2x crisp vector zoom comparison.
            zoomed.save(QDir(visualOut).filePath(u"translate-2x-vector.png"_s));

            // (d) EN & RU localization visual check (Ready / Busy / Error bars + tooltip at 150% DPI).
            constexpr int columnWidth = 760;
            QImage sheetI18n(2 * columnWidth, 640, QImage::Format_RGB32);
            sheetI18n.fill(QColor(232, 236, 242));
            {
                QPainter p(&sheetI18n);
                p.fillRect(columnWidth, 0, columnWidth, sheetI18n.height(), QColor(20, 22, 26));
                const QDir appDir(QCoreApplication::applicationDirPath());
                const auto drawLocale = [&](const QString& qmName, int xOff, const TranslateChromeLook& lk,
                                            const QString& noTextMsg, const QString& retryLabel) {
                    QTranslator tr;
                    const bool loaded = tr.load(appDir.filePath(qmName)) || tr.load(appDir.filePath(u"tests/"_s + qmName))
                        || tr.load(appDir.filePath(u"src/capture-plugin/"_s + qmName));
                    QVERIFY2(loaded, qPrintable(qmName));
                    QVERIFY(!tr.translate("ws::capture::PinTranslateBar", "译文").isEmpty());
                    QCoreApplication::installTranslator(&tr);
                    const auto removeGuard = qScopeGuard([&] {
                        QCoreApplication::removeTranslator(&tr);
                    });
                    const TranslateBarState rdy {TranslateBarState::Mode::Ready, true, true, u"en"_s, {}, {}, false};
                    const TranslateBarState bsy {TranslateBarState::Mode::Busy, true, true, {}, {}, {}, false};
                    const TranslateBarState err {TranslateBarState::Mode::Error, false, false, {}, {}, {}, true};
                    const TranslateBarState noTxt {TranslateBarState::Mode::Error, false, false, {}, noTextMsg, retryLabel, false, false};
                    p.drawImage(xOff, 24, PinTranslateBar::picture(rdy, 1.5, lk, 1));
                    p.drawImage(xOff, 92, PinTranslateBar::picture(bsy, 1.5, lk, -1));
                    p.drawImage(xOff, 160, PinTranslateBar::picture(err, 1.5, lk, 0));
                    p.drawImage(xOff, 228, PinTranslateBar::picture(noTxt, 1.5, lk, -1));
                    p.drawImage(xOff, 304, PinTranslateTip::picture(
                        u"Configure display and audio preferences"_s,
                        u"Adjust monitor resolution, refresh rate and sound output."_s, 1.5, lk));
                };
                drawLocale(u"capture_en.qm"_s, 20, lightLook, u"No text found in image"_s, u"Retry"_s);
                drawLocale(u"capture_ru.qm"_s, columnWidth + 20, darkLook, u"Текст на изображении не найден"_s, u"Повторить"_s);
            }
            sheetI18n.save(QDir(visualOut).filePath(u"translate-i18n-en-ru.png"_s));
        }
    }

    void webAddressDetection()
    {
        using ws::capture::CaptureOcr;
        CaptureOcr reader;
        QSignalSpy requested(&reader, &CaptureOcr::webSearchRequested);
        const QString address = u"https://example.com/download?token="_s + QString(1200, u'a') + u"&file=2"_s;
        reader.webSearch(address);
        QCOMPARE(requested.size(), 1);
        const auto link = CaptureOcr::webQuery(requested.takeFirst().at(0).toString());
        QCOMPARE(link.text, address);
        QVERIFY(!link.truncated);
        const auto words = CaptureOcr::webQuery(address + u" notes"_s);
        QCOMPARE(words.text, address.left(256));
        QVERIFY(words.truncated);

        QCOMPARE(CaptureOcr::webAddress(u"BG4JTS.github.io/ohmy-tab"_s), u"https://BG4JTS.github.io/ohmy-tab"_s);
        QCOMPARE(CaptureOcr::webAddress(u"  https://example.com/a?b=1 \n"_s), u"https://example.com/a?b=1"_s);
        QCOMPARE(CaptureOcr::webAddress(u"localhost:8080/api"_s), u"http://localhost:8080/api"_s);
        QCOMPARE(CaptureOcr::webAddress(u"ordinary words"_s), QString());
        QCOMPARE(CaptureOcr::webAddress(u"BG4JTS.github.io/ohmy-tab\nsecond line"_s), QString());
        QCOMPARE(CaptureOcr::webAddress(u"main.py"_s), QString());
    }
};

QTEST_MAIN(TestOcr)
#include "tst_ocr.moc"
