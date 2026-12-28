// --preview-capture-tools <dir> --collage [--english|--russian|--traditional]: the 拼图
// window (#802) off the screen in its states.
#include "CapturePreview.h"

#include "CaptureCollage.h"
#include "WindowFrame.h"

#include <QCoreApplication>
#include <QDir>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTranslator>

#include <algorithm>
#include <array>
#include <vector>

namespace ws::captureplugin::preview {

using namespace Qt::StringLiterals;

namespace {

QString valueAfter(const QStringList& args, QStringView flag, const QString& fallback = {})
{
    const qsizetype at = args.indexOf(flag);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : fallback;
}

} // namespace

int runCollage(const QStringList& args)
{
    namespace collage = capture::collage;
    const QDir out(valueAfter(args, u"--preview-capture-tools"));
    QDir().mkpath(out.path());
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
        QCoreApplication::installTranslator(&translator);
    CaptureCollage model;
    model.setKeys(u"Alt+D"_s, false);
    WindowFrame frame(true); // its own title bar, as CaptureApp makes it
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    QQmlComponent component(&engine, u"WinShun"_s, u"CollagePanel"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties(
        {{u"collage"_s, QVariant::fromValue(&model)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) { note(component.errorString()); return 3; }
    frame.setWindow(window);
    showOffScreen(window);
    settle(window);

    bool ok = true;
    const auto check = [&](bool condition, const QString& what) {
        note((condition ? u"ok: "_s : u"FAIL: "_s) + what);
        ok = ok && condition;
    };
    const auto part = [&](const QString& name) { return visualItem(window->contentItem(), name); };
    // The footer's words whole, and every button inside the window and after them.
    const auto footerFits = [&](const QString& name) {
        const QQuickItem* status = part(u"collageSize"_s);
        const bool whole = !status || !status->isVisible() || !status->property("truncated").toBool();
        qreal left = window->width();
        qreal right = 0;
        for (const char* button : {"collageEdit", "collagePin", "collageSaveAs", "collageSave", "collageCopy"}) {
            if (const QQuickItem* item = part(QString::fromLatin1(button))) {
                const QRectF at = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                left = std::min(left, at.left());
                right = std::max(right, at.right());
            }
        }
        const qreal words = status && status->isVisible() ? status->mapRectToScene(QRectF(0, 0, status->width(), 0)).right() : 0;
        check(whole && words <= left && right <= window->width(),
            u"%1: %2 x %3 logical, the footer's words %4 (%5), buttons %6–%7"_s.arg(name).arg(window->width()).arg(window->height())
                .arg(whole ? u"whole"_s : u"CUT SHORT"_s, status ? status->property("text").toString() : QString())
                .arg(left).arg(right));
    };
    // What was just done, over the preview's foot: inside the card, in three lines at most.
    const auto noticeFits = [&](const QString& name) {
        const QQuickItem* notice = part(u"collageNotice"_s);
        if (!notice || !notice->isVisible())
            return;
        const QQuickItem* card = notice->parentItem();
        const QRectF at = notice->mapRectToItem(card, QRectF(0, 0, notice->width(), notice->height()));
        int lines = 0;
        for (const QQuickItem* child : notice->childItems())
            lines = std::max(lines, child->property("lineCount").toInt());
        check(QRectF(0, 0, card->width(), card->height()).contains(at) && lines <= 3,
            u"%1: the notice %2 x %3 in %4 line(s), in a card %5 x %6"_s.arg(name).arg(at.width()).arg(at.height())
                .arg(lines).arg(card->width()).arg(card->height()));
    };
    const auto shot = [&](const QString& name) {
        pump(50); // the preview is made on the next turn
        settle(window, 2);
        footerFits(name);
        noticeFits(name);
        ok = saveGrab(window, out.filePath(u"collage-%1.png"_s.arg(name))) && ok;
    };

    shot(u"empty"_s);

    // Three screenshots as they come: a notice, a chat, a table; of other sizes.
    const auto screenshot = [](QSize size, QColor paper, QColor ink, const QString& title, const QStringList& lines) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(paper);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        QFont font(QGuiApplication::font().family());
        font.setPixelSize(34);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(ink);
        painter.drawText(QRect(40, 30, size.width() - 80, 60), Qt::AlignLeft | Qt::AlignVCenter, title);
        font.setPixelSize(24);
        font.setBold(false);
        painter.setFont(font);
        for (qsizetype i = 0; i < lines.size(); ++i)
            painter.drawText(QRect(40, 110 + int(i) * 52, size.width() - 80, 44), Qt::AlignLeft | Qt::AlignVCenter, lines[i]);
        return image;
    };
    const std::array pictures {
        screenshot({900, 520}, QColor(252, 248, 240), QColor(70, 56, 40), u"周末市集"_s,
            {u"12 月 26 日 10:00 – 18:00"_s, u"河滨公园东门，凭码入场"_s, u"带上自己的购物袋"_s}),
        screenshot({620, 760}, QColor(237, 242, 247), QColor(36, 48, 64), u"小组讨论"_s,
            {u"周五下午三点开会可以吗？"_s, u"可以，我把资料带上"_s, u"会议室订好了：二楼东侧"_s, u"好的，到时见"_s}),
        screenshot({1200, 400}, QColor(255, 255, 255), QColor(30, 30, 30), u"本月支出"_s,
            {u"房租 2800 元，水电 236 元，交通 180 元"_s, u"餐饮 1240 元，日用 315 元，其他 96 元"_s}),
    };
    for (const QImage& picture : pictures)
        model.add(picture);
    std::vector<QSize> sizes;
    for (const QImage& picture : pictures)
        sizes.push_back(picture.size());
    const QSize down = collage::place(sizes, model.layout()).size;
    shot(u"down"_s);
    check(model.count() == 3 && !model.preview().isNull() && model.sizeText().contains(QString::number(down.height())),
        u"three pictures down: %1 (%2 x %3 expected), a preview of %4 x %5"_s.arg(model.sizeText()).arg(down.width())
            .arg(down.height()).arg(model.preview().width()).arg(model.preview().height()));

    model.setDirection(CaptureCollage::Across);
    model.setAlign(CaptureCollage::Middle);
    shot(u"across"_s);
    model.setBackground(CaptureCollage::Black);
    model.setGap(40);
    shot(u"black"_s);
    model.setBackground(CaptureCollage::Clear);
    shot(u"clear"_s);
    model.setBackground(CaptureCollage::Grey);
    model.say(QCoreApplication::translate("ws::captureplugin::CaptureCollage", "已复制"));
    shot(u"notice"_s);
    model.say(QCoreApplication::translate("ws::captureplugin::CaptureCollage", "内存不够，拼不出这么大的图，去掉几张再试"), true);
    shot(u"notice-failed"_s);
    model.say({});

    // At its narrowest, the longest words it has in the footer.
    window->resize(window->minimumWidth(), window->minimumHeight());
    settle(window);
    shot(u"narrowest"_s);
    for (int i = 0; i < 6; ++i)
        model.add(pictures.front());
    shot(u"scrollable"_s);
    const auto checkLabels = [&](auto&& self, QQuickItem* item) -> void {
        if (!item || !item->isVisible())
            return;
        if (item->property("truncated").toBool())
            check(false, u"truncated collage label: "_s + item->property("text").toString());
        for (auto* child : item->childItems())
            self(self, child);
    };
    checkLabels(checkLabels, part(u"collagePictures"_s));
    auto* list = part(u"collageList"_s);
    check(checkWheelScroll(list), u"wheel moves collage thumbnails down and back up"_s);
    const auto first = model.data(model.index(0), CaptureCollage::SizeRole);
    pressThumbnail(list, 70);
    check(first.isValid() && model.data(model.index(1), CaptureCollage::SizeRole) == first,
        u"dragged first thumbnail to the second row"_s);
    model.move(1, 0);
    while (model.count() > 3)
        model.remove(model.count() - 1);
    model.setDirection(CaptureCollage::Down);

    // Longer than a picture may be: said, and nothing to make.
    QImage strip(8, collage::kMaxSide, QImage::Format_RGB32);
    strip.fill(QColor(200, 210, 220));
    model.add(strip);
    shot(u"too-long"_s);
    const QQuickItem* why = part(u"collageTooLong"_s);
    check(model.tooLarge() && model.preview().isNull() && why && why->isVisible(), u"too long: nothing to make, and why"_s);
    check(model.composed().isNull(), u"too long: none made when asked"_s);
    shot(u"too-long-asked"_s); // composed() said so
    window->resize(940, 640);
    settle(window);
    shot(u"too-long-wide"_s);
    note(u"collage: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

} // namespace ws::captureplugin::preview
