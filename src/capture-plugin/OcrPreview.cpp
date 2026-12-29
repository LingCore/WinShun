// --preview-ocr <dir> [--pictures|--bubble|--translation|--selection] [--english|--russian|--traditional]:
// OcrPanel and OcrBubble off the screen across their states, shapes and languages.
#include "CapturePreview.h"

#include "CaptureOcr.h"
#include "platform/OcrFiles.h"
#include "WindowFrame.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTranslator>

#include <tuple>

namespace ws::captureplugin::preview {

using namespace Qt::StringLiterals;

namespace {

constexpr auto kOcrFlag = u"--preview-ocr";

QString valueAfter(const QStringList& args, QStringView flag, const QString& fallback = {})
{
    const qsizetype at = args.indexOf(flag);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : fallback;
}

// The words of pictures of several shapes, read for real and shown with their
// picture: over them when it is wide, at their left when not (GitHub #779).
// ocr-picture-<shape>.png, and the wide one with words selected and translated.
bool previewOcrPictures(QQuickWindow* window, capture::CaptureOcr& reader, const QDir& out)
{
    const auto drawn = [window](QSize size, int fontPx, const QString& text) {
        const double dpr = window->devicePixelRatio();
        QImage image(size * dpr, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        QFont font = QGuiApplication::font();
        font.setPixelSize(qRound(fontPx * dpr));
        painter.setFont(font);
        painter.setPen(QColor(30, 30, 30));
        const int margin = qRound(16 * dpr);
        painter.drawText(image.rect().adjusted(margin, margin, -margin, -margin), Qt::TextWordWrap, text);
        return image;
    };
    const QString notice = u"会议改到周四下午三点，地点不变，还是三楼的大会议室。请各组提前把本月的进度表发给李老师，"
                           u"表里写清楚已经完成的部分、正在做的部分，以及需要别人配合的地方。\n"
                           u"没有时间参加的同事，请在周三下班前说一声，会后会把记录发到群里。\n"
                           u"The projector in that room takes HDMI and USB-C. Please bring your own adapter if you need another one."_s;
    const struct {
        QString name;
        QSize size;
        int fontPx;
        QString text;
        bool over;
    } shapes[] {
        {u"wide"_s, {908, 190}, 16, notice, true},
        {u"line"_s, {900, 52}, 16, u"订单已发出，预计周五送达；如有问题，请在订单页面联系店家，我们会尽快回复你。"_s, true},
        {u"small"_s, {420, 110}, 16, u"取件码 4-2-3087，请在今天 21:00 前到东门快递柜领取。"_s, false},
        {u"tall"_s, {420, 620}, 18, notice + u"\n\n"_s + notice, false},
        {u"screen"_s, {1900, 1000}, 22, notice + u"\n\n"_s + notice, false},
        {u"japanese"_s, {420, 110}, 18, u"「恋するフォーチュンクッキー」\n「ありがとうの歌」"_s, false}, // another language: said so
    };
    auto* words = window->findChild<QObject*>(u"ocrWords"_s);
    auto* view = window->findChild<QQuickItem*>(u"ocrPictureView"_s);
    auto* translate = window->findChild<QObject*>(u"translateWords"_s);
    if (!words || !view || !translate) {
        note(u"FAIL: parts of the window are missing"_s);
        return false;
    }
    bool all = true;
    for (const auto& shape : shapes) {
        reader.read(drawn(shape.size, shape.fontPx, shape.text), window->devicePixelRatio());
        QElapsedTimer reading;
        for (reading.start(); reader.busy() && reading.elapsed() < 20'000;)
            pump(30);
        settle(window);
        const QPointF corner = window->property("pictureCorner").toPointF();
        const double scale = view->property("scale").toDouble();
        const bool over = window->property("stacked").toBool();
        const bool right = !reader.busy() && !reader.text().isEmpty() && over == shape.over && (corner.x() >= 0) == (over && scale > 0.9999)
            && reader.unsure() == (shape.name == u"japanese");
        note(u"%1 %2x%3: %4, shown at %5 %, window %6x%7, corner %8,%9, %10 characters -> %11"_s.arg(shape.name).arg(shape.size.width())
                 .arg(shape.size.height()).arg(over ? u"over the words"_s : u"beside the words"_s).arg(scale * 100, 0, 'f', 0)
                 .arg(window->width()).arg(window->height()).arg(corner.x()).arg(corner.y()).arg(reader.text().size())
                 .arg(right ? u"ok"_s : u"FAIL"_s));
        all = saveGrab(window, out.filePath(u"ocr-picture-%1.png"_s.arg(shape.name))) && right && all;
        if (shape.name != u"wide")
            continue;
        // Select across lines on the original picture, through the same mouse area as a user.
        auto* pick = window->findChild<QQuickItem*>(u"ocrPicturePick"_s);
        const auto boxes = reader.selectionBoxes(0, int(reader.text().size()));
        if (!pick || boxes.size() < 2) {
            note(u"FAIL: no picture or lines for Shift+click"_s);
            return false;
        }
        const auto click = [&](QPointF pixel, Qt::KeyboardModifiers mods, int time) {
            const QPointF at = pick->mapToScene(pixel * view->property("perPixel").toReal());
            qt_handleMouseEvent(window, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, QEvent::MouseButtonPress, mods, time);
            qt_handleMouseEvent(window, at, window->mapToGlobal(at), Qt::NoButton, Qt::LeftButton, QEvent::MouseButtonRelease, mods, time + 16);
            return reader.positionAt(pixel);
        };
        const int from = click(boxes.first().toRectF().center(), Qt::NoModifier, 100);
        const int to = click(boxes.last().toRectF().center(), Qt::ShiftModifier, 1100);
        settle(window);
        const bool selected = from >= 0 && to > from && words->property("selectionStart").toInt() == from
            && words->property("selectionEnd").toInt() == to;
        note(u"picture Shift+click %1 to %2: %3"_s.arg(from).arg(to).arg(selected ? u"ok"_s : u"FAIL"_s));
        all = saveGrab(window, out.filePath(u"ocr-picture-wide-selected.png"_s)) && selected && all;
        QMetaObject::invokeMethod(words, "deselect");
        int ticket = 0;
        const auto asked = QObject::connect(&reader, &capture::CaptureOcr::translateRequested, &reader, [&](const QString&, int t) { ticket = t; });
        QMetaObject::invokeMethod(translate, "clicked");
        reader.setTranslation(ticket, capture::CaptureOcr::Translated::Done,
            u"The meeting has moved to Thursday at 3 pm, in the same large room on the third floor.\nIf you cannot come, please say so before the end of Wednesday."_s);
        QObject::disconnect(asked);
        settle(window);
        all = saveGrab(window, out.filePath(u"ocr-picture-wide-translated.png"_s)) && reader.translationShown() && all;
        reader.closeTranslation();
    }
    // Auto-copy on recognition completion: copies once, shows ✓ Copied without shifting button or window width,
    // and reverts as soon as the user edits the text.
    {
        QString autoCopiedText;
        int copyCount = 0;
        const auto onCopy = QObject::connect(&reader, &capture::CaptureOcr::copyRequested, &reader, [&](const QString& text) {
            autoCopiedText = text;
            ++copyCount;
        });
        reader.setAutoCopy(true);
        reader.read(drawn({420, 110}, 16, u"取件码 4-2-3087，请在今天 21:00 前到东门快递柜领取。"_s), window->devicePixelRatio());
        QElapsedTimer reading;
        for (reading.start(); reader.busy() && reading.elapsed() < 20'000;)
            pump(30);
        settle(window);
        QObject::disconnect(onCopy);
        const auto* copyBtn = window->findChild<QQuickItem*>(u"copyAllWords"_s);
        const bool shown = window->property("autoCopiedShown").toBool();
        const int widthWhileCopied = window->width();
        const qreal btnWidthWhileCopied = copyBtn ? copyBtn->width() : 0;
        all = saveGrab(window, out.filePath(u"ocr-picture-auto-copied.png"_s)) && all;
        words->setProperty("text", words->property("text").toString() + u" "_s);
        settle(window);
        const bool clearedOnEdit = !window->property("autoCopiedShown").toBool();
        const bool steadyWidth = window->width() == widthWhileCopied && copyBtn && qFuzzyCompare(copyBtn->width(), btnWidthWhileCopied);
        const bool autoOk = copyCount == 1 && !autoCopiedText.isEmpty() && autoCopiedText == reader.text()
            && reader.autoCopied() && shown && clearedOnEdit && steadyWidth;
        note(u"autoCopy: %1 (copies=%2, shown=%3, cleared=%4, steady=%5, width=%6)"_s
                 .arg(autoOk ? u"ok"_s : u"FAIL"_s).arg(copyCount).arg(shown).arg(clearedOnEdit).arg(steadyWidth).arg(widthWhileCopied));
        all = autoOk && all;
        reader.setAutoCopy(false);
    }
    // Non-Chinese language pack active (#861): lit globe button + banner with one-click switch back.
    if (const QString tiny = QCoreApplication::applicationDirPath() + u"/ocr/PP-OCRv6_rec_tiny.onnx"_s; QFileInfo::exists(tiny)) {
        const QString ownDir = ocr::ownFolder();
        QDir().mkpath(ownDir); QFile::remove(ownDir + u"/model.onnx"_s); QFile::copy(tiny, ownDir + u"/model.onnx"_s);
        if (QFile r(ownDir + u"/.ready"_s); r.open(QIODevice::WriteOnly | QIODevice::Truncate)) r.write("latin_PP-OCRv5_rec_mobile.onnx");
        const auto waitDone = [&](auto cond) { QElapsedTimer t; for (t.start(); cond() && t.elapsed() < 20'000;) pump(30); };
        reader.read(drawn({420, 110}, 16, u"取件码 4-2-3087，请在今天 21:00 前到东门快递柜领取。"_s), window->devicePixelRatio());
        waitDone([&] { return reader.busy(); }); settle(window);
        all = saveGrab(window, out.filePath(u"ocr-picture-other-language.png"_s)) && reader.activeLanguage() == u"latin"_s && all;
        if (QObject* btn = window->findChild<QObject*>(u"ocrUnsureLanguage"_s)) {
            const int before = reader.round(); QMetaObject::invokeMethod(btn, "clicked");
            waitDone([&] { return reader.busy() || reader.round() == before; });
            all = reader.activeLanguage().isEmpty() && all;
        }
        ocr::clearOwnModel();
    }
    return all;
}

} // namespace

int runOcr(const QStringList& args)
{
    const QDir out(valueAfter(args, kOcrFlag));
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
        QCoreApplication::installTranslator(&translator);
    ocr::setComponentsRoot(out.filePath(u"components"_s));
    // --pictures reads with what is in this build's own folder; the others have no reader.
    const bool pictures = args.contains(u"--pictures"_s);
    capture::CaptureOcr::setProgramFolder(pictures ? QCoreApplication::applicationDirPath() : out.filePath(u"no-bundled-copy"_s));
    capture::CaptureOcr reader;
    WindowFrame frame(false);
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    // --bubble: 识别屏幕文字's card (#198) in its three states, ocr-bubble-<state>.png.
    if (args.contains(u"--bubble"_s)) {
        QQmlComponent card(&engine, u"WinShun"_s, u"OcrBubble"_s);
        auto* window = qobject_cast<QQuickWindow*>(card.createWithInitialProperties({
            {u"frame"_s, QVariant::fromValue(&frame)}, {u"host"_s, QVariant::fromValue<QObject*>(&reader)}}));
        if (!window) { note(card.errorString()); return 3; }
        frame.setWindow(window);
        showOffScreen(window);
        bool all = true;
        const std::tuple<QString, QString, QString> states[] {
            {u"reading"_s, QString(), QString()},
            {u"copied"_s, u"识别屏幕文字（#198）：按下快捷键直接框选，松开鼠标就识别并复制。\n第二行：Win顺 WinShun 0.20.0\n第三行，比较长的一行文字，用来看看三行之后是否会被省略号截断。\n第四行不该显示"_s, QString()},
            {u"unsure"_s, u"「态寸百7才一于工>夕少丰一」"_s, QString()},
            {u"otherLanguage"_s, u"→→ CPU \"(1.2.7CPU)\"\nWindows 11 26H2"_s, QString()},
            {u"copiedTable"_s, u"项目\t数量\t金额\n苹果\t3\t15.00\n香蕉\t5\t12.50"_s, u"已复制为表格（3 行 × 3 列）"_s},
            {u"copiedFallback"_s, u"第一行普通文字\n第二行普通文字"_s, u"未检测到表格，已复制纯文字"_s},
            {u"none"_s, QString(), QString()},
        };
        for (const auto& [state, words, detail] : states) {
            window->setProperty("unsure", state == u"unsure");
            window->setProperty("activeLanguageName", state == u"otherLanguage" ? capture::CaptureOcr::languageLabel(u"latin"_s) : QString());
            QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, (state == u"unsure" || state == u"otherLanguage") ? u"copied"_s : state), Q_ARG(QVariant, words), Q_ARG(QVariant, detail));
            settle(window);
            if (state == u"copied"_s) {
                const auto* headline = window->findChild<QQuickItem*>(u"ocrBubbleHeadline"_s);
                const auto* pin = window->findChild<QQuickItem*>(u"ocrBubblePin"_s);
                const auto* edit = window->findChild<QQuickItem*>(u"ocrBubbleEdit"_s);
                const auto* closeBtn = window->findChild<QQuickItem*>(u"ocrBubbleClose"_s);
                const auto* edge = window->findChild<QQuickItem*>(u"ocrBubbleEdge"_s);
                const int headlinePx = headline ? headline->property("font").value<QFont>().pixelSize() : 0;
                const int editPx = edit ? edit->property("fontSize").toInt() : 0;
                const bool truncated = headline ? headline->property("truncated").toBool() : true;
                const QColor edgeFill = edge ? edge->property("fill").value<QColor>() : QColor();
                const bool dismissWatch = window->property("dismissOnOutside").toBool();
                const bool ok = headline && pin && edit && closeBtn && edge && headlinePx > editPx && !truncated
                    && edgeFill.alpha() > 0 && dismissWatch;
                note(u"bubble checks: headline=%1px edit=%2px truncated=%3 edgeAlpha=%4 watch=%5 -> %6"_s
                         .arg(headlinePx).arg(editPx).arg(truncated ? u"yes"_s : u"no"_s).arg(edgeFill.alpha())
                         .arg(dismissWatch ? u"yes"_s : u"no"_s).arg(ok ? u"ok"_s : u"FAIL"_s));
                all = all && ok;
            }
            note(u"bubble %1: %2 x %3"_s.arg(state).arg(window->width()).arg(window->height()));
            all = saveGrab(window, out.filePath(u"ocr-bubble-%1.png"_s.arg(state))) && all;
            if (state == u"copied"_s) {
                window->setProperty("pinned", true);
                settle(window);
                const bool pinStoppedWatch = window->property("pinned").toBool() && !window->property("dismissOnOutside").toBool();
                note(u"bubble pinned check: %1"_s.arg(pinStoppedWatch ? u"ok"_s : u"FAIL"_s));
                all = all && pinStoppedWatch;
                all = saveGrab(window, out.filePath(u"ocr-bubble-pinned.png"_s)) && all;
                window->setProperty("pinned", false);
                settle(window);
            }
        }
        return finish(window, all);
    }
    QQmlComponent component(&engine, u"WinShun"_s, u"OcrPanel"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"ocr"_s, QVariant::fromValue(&reader)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) { note(component.errorString()); return 3; }
    frame.setWindow(window);
    if (pictures) {
        showOffScreen(window);
        settle(window);
        return finish(window, previewOcrPictures(window, reader, out));
    }
    if (args.contains(u"--selection"_s)) {
        int ticket = 0;
        QObject::connect(&reader, &capture::CaptureOcr::translateRequested, &reader, [&](const QString&, int t) { ticket = t; });
        reader.showText(u"参会提醒\n周四下午三点在三楼会议室开会。\n请带上本月的项目进度表。\n周四见。"_s);
        reader.translate(reader.text());
        reader.setTranslation(ticket, capture::CaptureOcr::Translated::Done,
            u"Meeting reminder\nThursday, 3 pm\nThird floor conference room\nPlease bring this month's progress report.\nThank you.\nSee you there."_s);
        showOffScreen(window);
        settle(window);
        const auto clearOfText = [&](const QString& field, const QString& button, bool backwards) {
            auto* edit = window->findChild<QQuickItem*>(field);
            auto* chip = window->findChild<QQuickItem*>(button);
            if (!edit || !chip)
                return false;
            const int length = edit->property("length").toInt();
            QMetaObject::invokeMethod(edit, "select", Q_ARG(int, backwards ? length : 0), Q_ARG(int, backwards ? 0 : length));
            settle(window);
            const auto box = chip->mapRectToItem(edit, chip->boundingRect());
            const int end = backwards ? int(edit->property("text").toString().indexOf(u'\n')) : length;
            QRectF lineEnd;
            if (!QMetaObject::invokeMethod(edit, "positionToRectangle", Q_RETURN_ARG(QRectF, lineEnd), Q_ARG(int, end)))
                return false;
            const bool outside = backwards ? box.bottom() <= lineEnd.top() : box.top() >= lineEnd.bottom();
            const bool clear = chip->isVisible() && box.right() <= edit->width() + 1
                && (outside || (box.left() >= lineEnd.right() && box.bottom() > lineEnd.top() && box.top() < lineEnd.bottom()));
            note(u"%1 backwards=%2 at %3,%4: %5"_s.arg(button).arg(backwards).arg(box.x()).arg(box.y()).arg(clear ? u"ok"_s : u"FAIL"_s));
            return clear;
        };
        bool ok = true;
        for (bool backwards : {false, true}) {
            ok &= clearOfText(u"ocrWords"_s, u"copySelectedWords"_s, backwards);
            ok &= clearOfText(u"ocrTranslationText"_s, u"copySelectedTranslation"_s, backwards);
            ok &= saveGrab(window, out.filePath(backwards ? u"first-line.png"_s : u"last-line.png"_s));
        }
        return finish(window, ok);
    }
    // --translation: 翻译's part under the words (#191) in its states, ocr-translation-<state>.png.
    if (args.contains(u"--translation"_s)) {
        using Translated = capture::CaptureOcr::Translated;
        int ticket = 0;
        QObject::connect(&reader, &capture::CaptureOcr::translateRequested, &reader, [&](const QString&, int t) { ticket = t; });
        bool setup = false;
        QObject::connect(&reader, &capture::CaptureOcr::translationSetupRequested, &reader, [&] { setup = true; });
        reader.showText(u"Screenshots are read on this computer. Nothing leaves it until you ask for a\ntranslation, and then only the words go to the service you chose.\n\nFile\nEdit\nView"_s);
        showOffScreen(window);
        settle(window);
        const int plain = window->height();
        QObject* translate = window->findChild<QObject*>(u"translateWords"_s);
        bool all = translate != nullptr;
        const std::tuple<QString, Translated, QString> states[] {
            {u"done"_s, Translated::Done, u"截图在这台电脑上识别。在你要求翻译之前，什么都不会离开这台电脑；翻译时也只有文字会发给你选的服务。\n文件\n编辑\n视图"_s},
            {u"failed"_s, Translated::Failed, u"接口返回 401: Incorrect API key provided"_s},
            {u"service"_s, Translated::NoService, QString()},
            {u"key"_s, Translated::NoService, u"翻译服务的密钥不对或没有权限（接口返回 401）"_s}, // GitHub #444
            {u"plugin"_s, Translated::NoPlugin, QString()},
            {u"off"_s, Translated::PluginOff, QString()},
        };
        for (const auto& [state, outcome, text] : states) {
            if (!translate)
                break;
            QMetaObject::invokeMethod(translate, "clicked");
            settle(window);
            if (state == u"done")
                all = saveGrab(window, out.filePath(u"ocr-translation-working.png"_s)) && all;
            reader.setTranslation(ticket, outcome, text);
            settle(window);
            QObject* shown = window->findChild<QObject*>(u"ocrTranslationText"_s);
            QObject* noteText = window->findChild<QObject*>(u"ocrTranslationNote"_s);
            QObject* button = window->findChild<QObject*>(u"setupTranslation"_s);
            note(u"translation %1: %2 x %3 (plain %4), text %5, note '%6', button %7 '%8'"_s.arg(state).arg(window->width()).arg(window->height())
                     .arg(plain).arg(shown ? shown->property("text").toString().size() : -1)
                     .arg(noteText ? noteText->property("text").toString() : QString())
                     .arg(button && button->property("visible").toBool()).arg(button ? button->property("text").toString() : QString()));
            all = window->height() > plain && all;
            if (button && button->property("visible").toBool())
                QMetaObject::invokeMethod(button, "clicked");
            all = saveGrab(window, out.filePath(u"ocr-translation-%1.png"_s.arg(state))) && all;
        }
        // Its ✕: the part goes, the window the words' alone again; 翻译 brings it back.
        QObject* closePart = window->findChild<QObject*>(u"closeTranslation"_s);
        if (closePart)
            QMetaObject::invokeMethod(closePart, "clicked");
        settle(window);
        const bool partClosed = closePart && window->height() == plain && !reader.translationShown();
        note(u"translation part closed by its button: %1 (%2, plain %3)"_s.arg(partClosed ? u"ok"_s : u"FAIL"_s).arg(window->height()).arg(plain));
        all = partClosed && saveGrab(window, out.filePath(u"ocr-translation-closed.png"_s)) && all;
        if (translate) {
            QMetaObject::invokeMethod(translate, "clicked");
            reader.setTranslation(ticket, Translated::Done, u"译文"_s);
            settle(window);
            all = window->height() > plain && all;
        }
        // Ctrl+C and copy buttons (GitHub #852): 复制全部 and 复制为表格 copy and
        // close the window, matching Ctrl+C with nothing selected; copying a
        // selection or the translation keeps the window open.
        QString copied;
        QString copiedTableText;
        QString copiedTableHtml;
        int closes = 0;
        QObject::connect(&reader, &capture::CaptureOcr::copyRequested, &reader, [&](const QString& text) { copied = text; });
        QObject::connect(&reader, &capture::CaptureOcr::copyTableRequested, &reader, [&](const QString& text, const QString& html) {
            copiedTableText = text;
            copiedTableHtml = html;
        });
        QObject::connect(&reader, &capture::CaptureOcr::closeRequested, &reader, [&] { ++closes; });
        QObject* words = window->findChild<QObject*>(u"ocrWords"_s);
        const QVariantMap ctrlC {{u"key"_s, int(Qt::Key_C)}, {u"modifiers"_s, int(Qt::ControlModifier)}};
        QVariant taken;
        bool keys = words != nullptr;
        if (words) {
            QMetaObject::invokeMethod(words, "select", Q_ARG(int, 0), Q_ARG(int, 11));
            QMetaObject::invokeMethod(window, "copyKey", Q_RETURN_ARG(QVariant, taken), Q_ARG(QVariant, ctrlC));
            keys = !taken.toBool() && copied.isEmpty() && closes == 0; // the selection: left to the field
            QObject* copySelected = window->findChild<QObject*>(u"copySelectedWords"_s);
            if (copySelected) {
                QMetaObject::invokeMethod(copySelected, "clicked");
                settle(window);
            }
            const bool selectedStays = copySelected && copied == u"Screenshots"_s && closes == 0;
            note(u"copySelectedWords: %1 (copied '%2', closes %3)"_s.arg(selectedStays ? u"ok"_s : u"FAIL"_s, copied).arg(closes));
            all = selectedStays && all;
            copied.clear();

            QObject* copyTranslation = window->findChild<QObject*>(u"copyTranslation"_s);
            if (copyTranslation) {
                QMetaObject::invokeMethod(copyTranslation, "clicked");
                settle(window);
            }
            const bool translationStays = copyTranslation && copied == u"译文"_s && closes == 0;
            note(u"copyTranslation: %1 (copied '%2', closes %3)"_s.arg(translationStays ? u"ok"_s : u"FAIL"_s, copied).arg(closes));
            all = translationStays && all;
            copied.clear();

            QObject* copyAll = window->findChild<QObject*>(u"copyAllWords"_s);
            if (copyAll) {
                QMetaObject::invokeMethod(copyAll, "clicked");
                settle(window);
            }
            const bool copyAllCloses = copyAll && copied == reader.text() && closes == 1;
            note(u"copyAllWords: %1 (copied %2 of %3, closes %4)"_s
                     .arg(copyAllCloses ? u"ok"_s : u"FAIL"_s).arg(copied.size()).arg(reader.text().size()).arg(closes));
            all = copyAllCloses && all;
            copied.clear();
            closes = 0;

            QMetaObject::invokeMethod(words, "deselect");
            QMetaObject::invokeMethod(window, "copyKey", Q_RETURN_ARG(QVariant, taken),
                Q_ARG(QVariant, (QVariantMap {{u"key"_s, int(Qt::Key_C)}, {u"modifiers"_s, int(Qt::ControlModifier | Qt::ShiftModifier)}})));
            keys = keys && !taken.toBool() && closes == 0; // Ctrl+Shift+C is not it
            QKeyEvent press(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, u"\u0003"_s);
            QCoreApplication::sendEvent(window, &press);
            settle(window);
            keys = keys && copied == reader.text() && closes == 1;
        }
        note(u"Ctrl+C: %1 (copied %2 of %3 characters, closes %4)"_s.arg(keys ? u"ok"_s : u"FAIL"_s).arg(copied.size()).arg(reader.text().size()).arg(closes));
        all = keys && all;

        // With a table: 复制为表格 shows in the bar, copies TSV + HTML, and closes.
        closes = 0;
        reader.showText(u"Item\tQty\tPrice\nApple\t3\t15.00"_s, u"Item\tQty\tPrice\nApple\t3\t15.00"_s,
            u"<table><tr><td>Item</td><td>Qty</td><td>Price</td></tr></table>"_s);
        settle(window);
        all = saveGrab(window, out.filePath(u"ocr-translation-table.png"_s)) && all;
        QObject* copyTable = window->findChild<QObject*>(u"copyTable"_s);
        if (copyTable) {
            QMetaObject::invokeMethod(copyTable, "clicked");
            settle(window);
        }
        const bool copyTableCloses = copyTable && copyTable->property("visible").toBool()
            && !copiedTableText.isEmpty() && !copiedTableHtml.isEmpty() && closes == 1;
        note(u"copyTable: %1 (text %2, html %3, closes %4)"_s
                 .arg(copyTableCloses ? u"ok"_s : u"FAIL"_s).arg(copiedTableText.size()).arg(copiedTableHtml.size()).arg(closes));
        all = copyTableCloses && all;

        // With a recognized bare web address (e.g. BG4JTS.github.io/ohmy-tab): the web button
        // automatically labels itself 打开网址 / Open URL instead of 网页搜索.
        reader.showText(u"BG4JTS.github.io/ohmy-tab"_s);
        settle(window);
        QObject* webAction = window->findChild<QObject*>(u"ocrWebAction"_s);
        const QString urlLabel = webAction ? webAction->property("text").toString() : QString();
        const QString activeUrl = window->property("activeUrl").toString();
        const bool urlModeOk = webAction && activeUrl == u"https://BG4JTS.github.io/ohmy-tab"_s && !urlLabel.isEmpty();
        note(u"ocr url mode: %1 (label '%2', url '%3')"_s.arg(urlModeOk ? u"ok"_s : u"FAIL"_s, urlLabel, activeUrl));
        all = urlModeOk && saveGrab(window, out.filePath(u"ocr-url.png"_s)) && all;

        reader.showText(u"other words"_s); // the part closes with the words it was for
        settle(window);
        const QString plainLabel = webAction ? webAction->property("text").toString() : QString();
        const bool plainModeOk = window->property("activeUrl").toString().isEmpty() && plainLabel != urlLabel;
        note(u"ocr plain mode: %1 (label '%2')"_s.arg(plainModeOk ? u"ok"_s : u"FAIL"_s, plainLabel));
        all = plainModeOk && all;
        note(u"translation closed: %1 (plain %2), setup asked %3"_s.arg(window->height()).arg(plain).arg(setup));
        // As high as the new words alone (the window follows its words): no part under them.
        return finish(window, all && setup && !reader.translationShown() && window->height() == window->property("plainHeight").toInt());
    }
    QImage image(600, 80, QImage::Format_RGB32);
    image.fill(Qt::white);
    reader.read(image, 1.0);
    showOffScreen(window);
    settle(window);
    QObject* button = window->findChild<QObject*>(u"setupEnhancedOcr"_s);
    bool requested = false;
    QObject::connect(&reader, &capture::CaptureOcr::setupRequested, &reader, [&] { requested = true; });
    if (button)
        QMetaObject::invokeMethod(button, "clicked");
    const bool saved = reader.needsPackage() && !reader.busy() && requested
        && saveGrab(window, out.filePath(u"ocr-missing.png"_s));
    return finish(window, saved);
}

} // namespace ws::captureplugin::preview
