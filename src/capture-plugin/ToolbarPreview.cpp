#include "CapturePreview.h"

#include "AnnotationModel.h"
#include "CaptureSession.h"

#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QTranslator>
#include <QWheelEvent>

#include <algorithm>
#include <vector>

namespace ws::captureplugin::preview {

using namespace Qt::StringLiterals;

// --preview-capture-tools <dir> --families (GitHub #790): the real overlay with
// 同类按钮合在一起 on, under real mouse input. The pointer resting on a button of
// several brings its list, out of the toolbar's other row and on the window; a
// click in it picks, and the button then shows that tool and takes it up with
// one click; the list goes when the pointer does and with Esc. With the
// toolbar below the selection and above it. --corners checks the same
// layouts with separate buttons and the corner radius slider.
int runToolbarPopups(const QStringList& args, const QDir& out)
{
    using namespace capture;
    QDir().mkpath(out.path());
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
        QCoreApplication::installTranslator(&translator);
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const bool frame = args.contains(u"--frame"_s);
    const bool quickTools = args.contains(u"--quick-tools"_s);
    const QSize logical = frame || quickTools ? QSize(760, 560) : QSize(1120, 800);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    QImage image(pixels, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        QLinearGradient sky(0, 0, 0, pixels.height());
        sky.setColorAt(0, QColor(118, 166, 205));
        sky.setColorAt(1, QColor(226, 232, 228));
        painter.fillRect(image.rect(), sky);
    }
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    screen.setImage(image);
    CaptureSession session;
    session.setLineAvailable(true);
    const bool corners = args.contains(u"--corners"_s);
    session.setButtonFamilies(!corners);
    const QRect desktop(QPoint(), pixels);
    const int inset = qRound(80 * dpr);
    session.begin({&screen}, {{frame ? desktop.marginsRemoved(QMargins(inset, inset, inset, inset)) : desktop},
        [](std::size_t) { return std::vector<QRect>(); }});
    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { note(component.errorString()); return 3; }
    window->resize(logical);
    window->setFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    showOffScreen(window);
    settle(window);
    bool ok = true;
    const auto check = [&](bool condition, const QString& what) {
        note((condition ? u"ok: "_s : u"FAIL: "_s) + what);
        ok = ok && condition;
    };
    int timestamp = 0;
    const auto mouse = [&](QEvent::Type type, QPointF at, Qt::MouseButtons held, Qt::MouseButton button = Qt::LeftButton) {
        timestamp += type == QEvent::MouseButtonRelease ? 1000 : 16;
        qt_handleMouseEvent(window, at, window->mapToGlobal(at), held, type == QEvent::MouseMove ? Qt::NoButton : button,
            type, Qt::NoModifier, timestamp);
        QCoreApplication::processEvents();
    };
    const auto click = [&](QPointF at) {
        mouse(QEvent::MouseMove, at, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, at, Qt::NoButton);
        settle(window);
    };
    const auto drag = [&](QPointF from, QPointF to) {
        mouse(QEvent::MouseMove, from, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton);
        for (int i = 1; i <= 8; ++i)
            mouse(QEvent::MouseMove, from + (to - from) * (i / 8.0), Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::NoButton);
        settle(window);
    };
    const auto middle = [](QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); };
    const auto boxOf = [](QQuickItem* item) { return item->mapRectToScene(QRectF(0, 0, item->width(), item->height())); };
    const auto part = [&](const QString& name) { return visualItem(window->contentItem(), name); };
    const auto menu = [&]() -> QQuickItem* {
        QQuickItem* item = part(u"captureFamilyMenu"_s);
        return item && item->isVisible() ? item : nullptr;
    };
    const auto face = [&](const QString& family) {
        QQuickItem* button = part(u"captureFamily_"_s + family);
        return button ? button->property("face").toString() : QString();
    };
    const auto grab = [&](const QString& name) { ok = saveGrab(window, out.filePath(name + u".png"_s)) && ok; };
    const auto rest = [&](int ms) { pump(ms); settle(window); };
    const auto tool = [&] {
        const int at = session.annotation()->tool();
        return at < 0 ? QString() : annot::kindName(annot::tools()[at].kind);
    };
    // --quick-tools (#912). Check the action sent by the real toolbar
    // without starting a reader or touching the desktop clipboard.
    if (quickTools) {
        using Action = CaptureSession::Action;
        QList<Action> actions;
        QObject::connect(&session, &CaptureSession::finished, &session, [&](Action action) { actions.append(action); });
        session.setKeyHints(false);
        session.setOcrAvailable(true);
        drag({100, 60}, {660, 260});
        const QRectF bounds{QPointF(), QSizeF(logical)};
        for (const bool grouped : {false, true}) {
            session.setButtonFamilies(grouped);
            settle(window);
            auto* button = part(u"captureFamily_ocr"_s);
            if (!button) {
                check(false, u"reading button offers a menu"_s);
                continue;
            }
            const QPointF at = middle(button);
            mouse(QEvent::MouseMove, at, Qt::NoButton);
            rest(320);
            auto* copy = part(u"captureFamilyMenu_ocrcopy"_s);
            check(menu() && bounds.contains(boxOf(menu())) && copy && copy->isVisible(), u"copy text on the reading menu"_s);
            grab(grouped ? u"read-grouped"_s : u"read"_s);
            if (copy)
                click(middle(copy));
            check(actions == QList<Action>{Action::OcrCopy} && !menu(), u"one direct copy from the menu"_s);
            actions.clear();
            if (!grouped)
                click(at);
            mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
            mouse(QEvent::MouseButtonRelease, at, Qt::NoButton, Qt::RightButton);
            if (!grouped) {
                check(actions == QList<Action>{Action::Ocr, Action::OcrTable}, u"left still opens, right still reads a table"_s);
                actions.clear();
            } else {
                check(menu() && actions.isEmpty(), u"right click on a group still opens its menu"_s);
            }
            mouse(QEvent::MouseMove, {20, 20}, Qt::NoButton);
        }
        session.setButtonFamilies(false);
        session.setOcrAvailable(false);
        settle(window);
        check(part(u"captureToolbarOcr"_s) && !part(u"captureFamily_ocr"_s), u"without OCR keep the install prompt"_s);
        auto* model = session.annotation();
        for (const auto kind : {annot::Kind::Text, annot::Kind::Number}) {
            if (kind == annot::Kind::Number) {
                model->setTool(-1);
                session.pointerPress(0, screen.selection().center(), Qt::RightButton);
                drag({100, 275}, {660, 520});
            }
            const QRect selected = screen.selection();
            model->setTool(int(kind));
            rest(200);
            if (kind == annot::Kind::Text) {
                click({220, 145});
                QKeyEvent type(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, u"A"_s);
                QCoreApplication::sendEvent(window, &type);
            }
            auto* more = part(u"captureFontSizes"_s);
            if (!more) {
                check(false, u"font size picker is reachable"_s);
                continue;
            }
            const auto size = [&] { return model->panel().value(u"size"_s).toInt(); };
            const QRectF before = boxOf(more);
            const QPointF at = middle(more);
            mouse(QEvent::MouseMove, at, Qt::NoButton);
            QElapsedTimer elapsed;
            elapsed.start();
            mouse(QEvent::MouseButtonPress, at, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, at, Qt::NoButton);
            note(u"size picker input ms: %1"_s.arg(elapsed.nsecsElapsed() / 1e6));
            settle(window);
            auto* choice = part(u"captureFontSize28"_s);
            auto* hint = part(u"annotateToolHint"_s);
            auto* grid = part(u"captureSizeChoices"_s);
            auto* toolbar = part(u"captureToolbar"_s);
            check(choice && choice->isVisible() && grid && toolbar && bounds.contains(boxOf(grid))
                    && !boxOf(grid).intersects(boxOf(toolbar)) && (!hint || !hint->isVisible()),
                u"28 is on the size picker, clear of the toolbar and first tool hint"_s);
            grab(annot::kindName(kind) + u"-sizes"_s);
            if (choice)
                click(middle(choice));
            check(size() == 28 && boxOf(more) == before, u"picked 28 without shifting the panel"_s);
            click(middle(more));
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &escape);
            settle(window);
            choice = part(u"captureFontSize28"_s);
            check((!choice || !choice->isVisible()) && size() == 28 && tool() == annot::kindName(kind)
                    && screen.selection() == selected && actions.isEmpty(), u"Esc dismisses only the size picker"_s);
            if (kind == annot::Kind::Text) {
                QKeyEvent type(QEvent::KeyPress, Qt::Key_B, Qt::NoModifier, u"B"_s);
                QCoreApplication::sendEvent(window, &type);
                check(model->editingText() && model->editing().value(u"text"_s) == u"AB"_s,
                    u"typing continues at the same caret after picking a size"_s);
            } else {
                click(at);
                click(at);
                check(!part(u"captureSizeChoices"_s) && size() == 28 && actions.isEmpty(),
                    u"clicking the same arrow closes the menu without applying another size"_s);
            }
            grab(annot::kindName(kind) + u"-chosen"_s);
        }
        return finish(window, ok);
    }
    if (frame) {
        // Compare to the backdrop on the same scanline. The frame should curve
        // before and after the press, even when the picture is square.
        session.setKeyHints(false);
        session.setHoverAnimation(HoverSpeed::Off);
        mouse(QEvent::MouseMove, {240, 200}, Qt::NoButton);
        settle(window);
        grab(u"hover"_s);
        const auto hover = screen.hover();
        const auto hovered = window->grabWindow();
        check(hover.x() == inset && !hovered.isNull()
                && hovered.pixel(hover.topRight()) == hovered.pixel(hover.right() + 16, hover.top())
                && hovered.pixel(hover.topRight()) != hovered.pixel(hover.right() - 32, hover.top()),
            u"window outline and shade follow the same curve"_s);
        mouse(QEvent::MouseButtonPress, {240, 200}, Qt::LeftButton);
        mouse(QEvent::MouseMove, {560, 360}, Qt::LeftButton);
        settle(window);
        grab(u"drag"_s);
        const QRect selection = screen.selection();
        const int half = selectionHandle(dpr) / 2;
        const auto curved = [&](const QImage& image) {
            // Just past the grip, the outside pixel has already left the straight edge.
            const int x = selection.left() - selectionLine(dpr);
            return !image.isNull() && !selection.isEmpty()
                && image.pixel(x, selection.bottom() - half) != image.pixel(x, selection.bottom() - 32);
        };
        check(curved(window->grabWindow()), u"rounded outline while dragging"_s);
        mouse(QEvent::MouseButtonRelease, {560, 360}, Qt::NoButton);
        settle(window);
        grab(u"selected"_s);
        const auto hintFits = [&] {
            auto* hint = part(u"captureLoupeHint"_s);
            return hint && hint->isVisible() && !hint->property("truncated").toBool();
        };
        check(hintFits(), u"the loupe shows both colour shortcuts"_s);
        const QImage shot = window->grabWindow();
        check(curved(shot), u"rounded outline after release"_s);
        const int x = selection.left() - half;
        const int y = selection.bottom() + 1 + half;
        check(!selection.isEmpty() && !shot.isNull() && shot.pixel(x, y) != shot.pixel(x - 16, y)
                && shot.pixel(selection.left(), selection.bottom() + 1) != shot.pixel(x - 16, selection.bottom() + 1),
            u"the outer resize handle is square"_s);
        check(session.cornerRadius() == 0 && screen.selection() == selection, u"picture stays square and the same size"_s);
        const auto grip = [&](int i) { return part(u"captureCornerGrip"_s + QString::number(i)); };
        const auto visible = [](QQuickItem* item) { return item && item->isVisible(); };
        mouse(QEvent::MouseMove, {400, 280}, Qt::NoButton);
        settle(window);
        check(!visible(grip(0)), u"no radius handles over the middle"_s);
        mouse(QEvent::MouseMove, {252, 212}, Qt::NoButton);
        settle(window);
        check(visible(grip(0)) && visible(grip(1)) && visible(grip(2)) && visible(grip(3)),
            u"approaching a corner reveals four inner handles"_s);
        if (!visible(grip(0)))
            return finish(window, false);
        grab(u"radius-handles"_s);
        for (int i = 0; i < 4; ++i) {
            const QPointF inward(i & 1 ? -1 : 1, i & 2 ? -1 : 1);
            const QPointF start = middle(grip(i));
            mouse(QEvent::MouseMove, start, Qt::NoButton);
            check(visible(grip(i)), u"the inner circle stays visible under the cursor"_s);
            mouse(QEvent::MouseButtonPress, start, Qt::LeftButton);
            mouse(QEvent::MouseMove, start + inward * 12, Qt::LeftButton);
            settle(window);
            check(session.cornerRadius() > 0 && session.cornerRadius() < kMaxCornerRadius
                    && screen.selection() == selection && visible(part(u"captureCornerValue"_s)) && !screen.magnifierShown(),
                u"dragging inward previews the image radius without moving the selection"_s);
            if (!i) {
                grab(u"radius-drag"_s);
                const QImage output = roundedCorners(image.copy(selection), session.cornerRadius());
                check(output.size() == selection.size() && !qAlpha(output.pixel(0, 0))
                        && output.pixel(output.width() / 2, 0) == image.pixel(selection.center().x(), selection.top()),
                    u"the chosen image radius clears corners and keeps the top edge"_s);
            }
            mouse(QEvent::MouseMove, start + inward * 90, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, start + inward * 90, Qt::NoButton);
            settle(window);
            check(session.cornerRadius() == kMaxCornerRadius && screen.selection() == selection,
                u"radius stops at the toolbar limit"_s);
            mouse(QEvent::MouseMove, start, Qt::NoButton);
            settle(window);
            const QPointF from = middle(grip(i));
            drag(from, start - inward * 8);
            check(session.cornerRadius() == 0 && screen.selection() == selection, u"outward restores square output"_s);
        }
        session.setCornerRadius(20);
        mouse(QEvent::MouseMove, {254, 214}, Qt::NoButton);
        settle(window);
        const QPointF initial = middle(grip(0));
        mouse(QEvent::MouseMove, initial, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, initial, Qt::LeftButton);
        const QPointF moved = initial + QPointF(12, 12);
        mouse(QEvent::MouseMove, moved, Qt::LeftButton);
        const bool adjusted = session.cornerRadius() > 20;
        QKeyEvent cancel(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &cancel);
        mouse(QEvent::MouseButtonRelease, moved, Qt::NoButton);
        check(adjusted && session.cornerRadius() == 20 && screen.selection() == selection,
            u"Esc restores the previous radius without dismissing the selection"_s);
        session.setCornerRadius(0);
        drag({240, 200}, {200, 160});
        check(screen.selection().bottomRight() == selection.bottomRight() && screen.selection().contains(selection)
                && screen.selection() != selection, u"the corner still resizes the selection"_s);
        session.annotation()->setTool(0);
        mouse(QEvent::MouseMove, {216, 176}, Qt::NoButton);
        settle(window);
        check(!visible(grip(0)), u"annotation tools own the corners while drawing"_s);
        session.annotation()->pickColor();
        mouse(QEvent::MouseMove, {410, 320}, Qt::NoButton);
        settle(window);
        check(session.annotation()->picking() && hintFits(), u"the eyedropper shows how to pick and cancel"_s);
        grab(u"eyedropper"_s);
        auto* model = session.annotation();
        model->pickColor(false);
        model->setPanel({{u"cornerRadius"_s, 31}});
        mouse(QEvent::MouseMove, {410, 320}, Qt::NoButton);
        settle(window);
        grab(u"rectangle"_s);
        auto* reset = part(u"captureStyleReset"_s);
        const bool reachable = reset && reset->isVisible() && QRectF(QPointF(), QSizeF(logical)).contains(boxOf(reset));
        const auto radius = [&] { return model->panel().value(u"cornerRadius"_s).toInt(); };
        const bool changed = radius() == 31;
        if (reachable)
            click(middle(reset));
        check(reachable && changed && radius() != 31, u"last style button fits and resets the radius"_s);
        model->setTool(-1);
        drag({200, 160}, {530, 330});
        mouse(QEvent::MouseMove, {546, 346}, Qt::NoButton);
        settle(window);
        check(screen.selection().width() < 40 * dpr && !visible(grip(0)), u"a small selection keeps room to move"_s);
        return finish(window, ok);
    }
    // The list's place: on the window, off its own button and off the other row.
    const auto placed = [&](const QString& family, const QString& otherRow) {
        QQuickItem* list = menu();
        QQuickItem* button = part(u"captureFamily_"_s + family);
        QQuickItem* other = part(otherRow);
        if (!list || !button || !other)
            return false;
        const QRectF box = boxOf(list);
        return QRectF(QPointF(), QSizeF(logical)).contains(box) && !box.intersects(boxOf(button)) && !box.intersects(boxOf(other));
    };

    for (const bool below : {true, false}) {
        const QString side = below ? u"below"_s : u"above"_s;
        if (below)
            drag({160, 160}, {960, 480});
        else
            drag({160, 360}, {960, 790});
        if (corners) {
            auto* button = part(u"captureToolbarRound"_s);
            if (!button)
                return finish(window, false);
            const QRect selection = screen.selection();
            const QPointF at = middle(button);
            mouse(QEvent::MouseMove, at, Qt::NoButton);
            rest(350);
            auto* panel = part(u"captureCornerPopup"_s);
            auto* slider = panel ? visualItem(panel, u"settingSlider"_s) : nullptr;
            check(slider && slider->isVisible(), side + u": hover shows radius slider"_s);
            if (!slider)
                return finish(window, false);
            check(QRectF(QPointF(), QSizeF(logical)).contains(boxOf(panel)) && !boxOf(panel).intersects(boxOf(button))
                && !boxOf(panel).intersects(boxOf(part(u"captureToolbarRow2"_s))), side + u": slider clear of both rows"_s);
            click(at);
            check(session.cornerRadius() == 6, u"click still steps"_s);
            const auto wheel = [&](QPointF pos, int delta) {
                QWheelEvent event(pos, window->mapToGlobal(pos), {}, {0, delta}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(window, &event);
                settle(window);
            };
            wheel(at, 60);
            wheel(at, 60);
            check(session.cornerRadius() == 7, u"two half-notches move the radius by one pixel"_s);
            const int before = session.cornerRadius();
            wheel(at, 240);
            check(session.cornerRadius() == before + 2, u"two notches in one event move it by two"_s);
            const auto center = middle(slider);
            const auto outside = center + QPointF(slider->width(), 0);
            mouse(QEvent::MouseMove, center, Qt::NoButton);
            mouse(QEvent::MouseButtonPress, center, Qt::LeftButton);
            mouse(QEvent::MouseMove, outside, Qt::LeftButton);
            rest(300);
            check(panel->isVisible() && session.cornerRadius() == 64, u"drag beyond track stays open and previews 64"_s);
            QList<double> moves;
            for (int i = 1; i <= 128; ++i) {
                QElapsedTimer elapsed;
                elapsed.start();
                mouse(QEvent::MouseMove, outside - QPointF((outside.x() - center.x()) * i / 64, 0), Qt::LeftButton);
                moves.append(elapsed.nsecsElapsed() / 1e6);
            }
            std::sort(moves.begin(), moves.end());
            note(u"radius drag input p95 (128 moves, ms): %1"_s.arg(quantileOf(moves, 0.95)));
            check(session.cornerRadius() == 0, u"the other end previews square corners"_s);
            mouse(QEvent::MouseMove, center, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, center, Qt::NoButton);
            wheel(center, -120);
            check(session.cornerRadius() == 31 && screen.selection() == selection, u"slider drag and wheel leave the selection alone"_s);
            // Compare the lower left to the same row of the backdrop, away from the size box at the top.
            const QImage shot = window->grabWindow();
            const auto edge = [&](int offset) {
                const int y = selection.bottom() - offset;
                return shot.pixel(selection.x() - 1, y) != shot.pixel(selection.x() - 16, y);
            };
            check(!shot.isNull() && !edge(9) && edge(90), u"selection outline follows the rounded preview"_s);
            grab(u"corners-"_s + side);
            mouse(QEvent::MouseMove, at, Qt::NoButton);
            mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
            mouse(QEvent::MouseButtonRelease, at, Qt::NoButton, Qt::RightButton);
            check(session.cornerRadius() == 0 && screen.selection() == selection, u"right click restores square corners"_s);
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &escape);
            settle(window);
            panel = part(u"captureCornerPopup"_s);
            check((!panel || !panel->isVisible()) && session.hasSelection(), u"Esc closes only the slider"_s);
            session.pointerPress(0, selection.center(), Qt::RightButton);
            settle(window);
            continue;
        }
        QQuickItem* rect = part(u"captureFamily_rect"_s);
        QQuickItem* ocr = part(u"captureFamily_ocr"_s);
        check(rect && ocr && part(u"captureFamily_arrow"_s) && part(u"captureFamily_pen"_s), side + u": four buttons of several"_s);
        if (!rect || !ocr)
            break;
        const auto* caret = part(u"captureSizeCaret"_s);
        check(caret && caret->isVisible() && qFuzzyCompare(caret->opacity(), 1.0),
            side + u": the size menu arrow uses full ink before hover"_s);
        grab(u"families-%1-1"_s.arg(side));
        mouse(QEvent::MouseMove, middle(rect), Qt::NoButton);
        pump(80);
        check(!menu(), side + u": no list while the pointer only crosses"_s);
        rest(300);
        check(placed(u"rect"_s, u"captureToolbarRow2"_s), side + u": resting there brings the list, clear of both rows"_s);
        grab(u"families-%1-2-shapes"_s.arg(side));
        // Over into the list, as a hand does it, and the second of them.
        const QString other = face(u"rect"_s) == u"rect" ? u"ellipse"_s : u"rect"_s;
        if (QQuickItem* line = part(u"captureFamilyMenu_"_s + other)) {
            const QPointF from = middle(rect), beside = middle(part(u"captureFamily_arrow"_s)), to = middle(line);
            for (int i = 1; i <= 4; ++i) // over the next button of several on the way
                mouse(QEvent::MouseMove, from + (beside - from) * (i / 4.0), Qt::NoButton);
            for (int i = 1; i <= 4; ++i)
                mouse(QEvent::MouseMove, beside + (to - beside) * (i / 4.0), Qt::NoButton);
            rest(400);
            check(menu() != nullptr, side + u": it stays while the pointer is in it, and over the next button on the way"_s);
            click(to);
        }
        check(tool() == other && face(u"rect"_s) == other && !menu(), side + u": one click there takes up "_s + other);
        grab(u"families-%1-3-picked"_s.arg(side));
        click(middle(rect));
        rest(400);
        check(tool().isEmpty() && face(u"rect"_s) == other && !menu(), side + u": a click on the button puts it away, and brings no list"_s);
        click(middle(rect));
        check(tool() == other, side + u": the next takes it up again"_s);
        session.annotation()->setTool(-1);
        mouse(QEvent::MouseMove, middle(ocr), Qt::NoButton);
        rest(300);
        check(placed(u"ocr"_s, u"captureToolbarRow1"_s), side + u": the reading ones' list, clear of both rows"_s);
        grab(u"families-%1-4-reading"_s.arg(side));
        mouse(QEvent::MouseMove, middle(part(u"captureFamily_pen"_s)), Qt::NoButton);
        rest(300);
        check(menu() && part(u"captureFamilyMenu_marker"_s), side + u": resting on another such button: its list instead"_s);
        // As a hand goes there: the list it leaves closes just after it has arrived.
        mouse(QEvent::MouseMove, (middle(ocr) + middle(part(u"captureFamily_pen"_s))) / 2, Qt::NoButton);
        pump(130);
        mouse(QEvent::MouseMove, middle(ocr), Qt::NoButton);
        rest(500);
        check(menu() && part(u"captureFamilyMenu_table"_s), side + u": and so when it took its time on the way"_s);
        mouse(QEvent::MouseMove, QPointF(1080, 20), Qt::NoButton);
        rest(400);
        check(!menu(), side + u": it goes when the pointer has gone"_s);
        mouse(QEvent::MouseMove, middle(ocr), Qt::NoButton);
        rest(300);
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        const bool listed = menu() != nullptr;
        QCoreApplication::sendEvent(window, &escape);
        settle(window);
        check(listed && !menu() && session.hasSelection(), side + u": Esc closes the list alone"_s);
        session.pointerPress(0, QPoint(qRound(300 * dpr), qRound(600 * dpr)), Qt::RightButton); // back to choosing
        settle(window);
    }
    if (corners)
        return finish(window, ok);
    // No room on that side (the toolbar near the screen's bottom): on the window all the same, over the other row.
    drag({160, 160}, {960, 660});
    mouse(QEvent::MouseMove, middle(part(u"captureFamily_ocr"_s)), Qt::NoButton);
    rest(300);
    check(menu() && QRectF(QPointF(), QSizeF(logical)).contains(boxOf(menu()))
            && !boxOf(menu()).intersects(boxOf(part(u"captureFamily_ocr"_s))), u"no room there: on the other side, on the window"_s);
    grab(u"families-cramped"_s);
    int asked = -1;
    QObject::connect(&session, &CaptureSession::finished, &session, [&](CaptureSession::Action action) { asked = int(action); });
    mouse(QEvent::MouseMove, QPointF(1080, 20), Qt::NoButton);
    mouse(QEvent::MouseMove, middle(part(u"captureFamily_ocr"_s)), Qt::NoButton);
    rest(300);
    if (QQuickItem* line = part(u"captureFamilyMenu_table"_s))
        click(middle(line));
    check(asked == int(CaptureSession::Action::OcrTable), u"识别表格 out of the list reads a table"_s);
    return finish(window, ok);
}

} // namespace ws::captureplugin::preview
