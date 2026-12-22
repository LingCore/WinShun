// --preview-long-capture (CapturePreview.h). Its window takes Enter and Esc
// while it runs; the exit code counts the checks that failed. Its auto
// target is a separate generated fixture.

#include "CapturePreview.h"

#include "Capture.h"
#include "CaptureSession.h"
#include "LongCapture.h"
#include "ScrollStitcher.h"
#include "PanelShadow.h" // kShadowReach, win::nativeBorder
#include "SystemTheme.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QPixmap>
#include <QMouseEvent>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QThread>
#include <QTranslator>

#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::captureplugin::preview {

// Real Capture -> selection -> LongCapture -> WGC -> pixels. The fixture
// contains only generated images; it starts no App, clipboard or user profile.
int runLongCapture(const QStringList& args)
{
    using namespace capture;
    const int flag = args.indexOf(u"--preview-long-capture"_s);
    const QDir out(args.value(flag + 1));
    QDir().mkpath(out.path());
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(5);
        } while (clock.elapsed() < ms);
    };
    const auto saveDiagnostics = [&out](const LongCapture& capture) {
        const QString text = capture.diagnostics();
        QFile file(out.filePath(u"diagnostics.txt"_s));
        if (!text.isEmpty() && file.open(QIODevice::WriteOnly)) file.write(text.toUtf8());
    };
    int failed = 0;
    const auto check = [&](bool good, const char* message) {
        if (!good) {
            ++failed;
            qWarning("long capture: %s", message);
        }
    };
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    // --black-in-frames: our windows left out of pictures come out black
    // instead, as on a reporter's Windows (GitHub #519); the page must come
    // out whole all the same. --bitblt: frames by BitBlt, the way out where
    // WGC cannot.
    if (args.contains(u"--black-in-frames"_s)) qputenv("WINSHUN_TEST_LEFT_OUT_BLACK", "1");
    if (args.contains(u"--bitblt"_s)) qputenv("WINSHUN_TEST_BITBLT_FRAMES", "1");
    // --square: the 直角 setting, where the panel and the preview have no
    // shadow, as on Windows 10: beside the region they are left in the
    // pictures others take (GitHub #581), and the page comes out whole.
    if (args.contains(u"--square"_s)) SystemTheme::setRoundedCorners(false);
    // What a window of ours beside the region is told (CaptureExclusion.h: panelShadowReach), logical px.
    const int shadowReach = win::nativeBorder(win::WindowShadow::Light) ? kShadowReach : 0;
    // --region x,y,w,h (physical px): the real capture over whatever lies
    // there, another program's window (GitHub #519: EmEditor), scrolled by
    // hand or with --auto; result.png and diagnostics.txt, nothing compared.
    if (const int at = args.indexOf(u"--region"_s); at >= 0) {
        const QStringList parts = args.value(at + 1).split(u',');
        const QRect region = parts.size() == 4
            ? QRect(parts[0].toInt(), parts[1].toInt(), parts[2].toInt(), parts[3].toInt()) : QRect();
        if (region.isEmpty()) { qWarning("long capture: --region x,y,w,h"); return 3; }
        QQmlApplicationEngine engine;
        engine.addImportPath(QDir(qEnvironmentVariable("WS_APP_DIR")).filePath(u"qml"_s));
        QImage result;
        Capture::Callbacks callbacks;
        callbacks.longCapture = [&](const QImage& picture) { result = picture; };
        PinManager pins({});
        callbacks.pins = [&] { return &pins; };
        Capture capture(&engine, std::move(callbacks));
        capture.trigger();
        pump(300);
        CaptureSession* session = nullptr;
        CaptureScreen* screen = nullptr;
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* candidate = window->property("screenModel").value<CaptureScreen*>();
            if (candidate && candidate->rect().contains(region)) {
                screen = candidate;
                session = window->property("session").value<CaptureSession*>();
                break;
            }
        }
        if (!session || !screen) { qWarning("long capture: no capture overlay over the region"); return 3; }
        session->pointerPress(screen->index(), region.topLeft() - screen->origin(), Qt::LeftButton);
        session->pointerMove(screen->index(), region.bottomRight() - screen->origin());
        session->pointerRelease(screen->index(), region.bottomRight() - screen->origin(), Qt::LeftButton);
        session->act(static_cast<int>(CaptureSession::Action::Long));
        LongCapture* controller = nullptr;
        QQuickWindow* panel = nullptr;
        for (int i = 0; i < 300 && !controller; ++i) {
            pump(10);
            for (QWindow* window : QGuiApplication::topLevelWindows())
                if ((controller = window->property("capture").value<LongCapture*>())) { panel = qobject_cast<QQuickWindow*>(window); break; }
        }
        if (!controller || !panel) { qWarning("long capture: no long capture panel"); return 3; }
        if (args.contains(u"--auto"_s)) controller->setAutoScroll(true);
        QElapsedTimer clock;
        clock.start();
        const qint64 limit = args.contains(u"--auto"_s) ? 30'000 : 60'000; // by hand: Enter or Esc
        while (controller->running() && clock.elapsed() < limit) {
            pump(10);
            if (clock.elapsed() % 1000 < 12) saveDiagnostics(*controller);
        }
        saveDiagnostics(*controller);
        if (controller->running()) controller->finish();
        for (int i = 0; i < 500 && controller->running(); ++i) pump(10);
        for (int i = 0; i < 100 && result.isNull(); ++i) pump(10);
        check(!result.isNull(), "capture must export a picture");
        result.save(out.filePath(u"result.png"_s));
        qInfo("long capture: region %d,%d %dx%d, result %d x %d, %d failures", region.x(), region.y(), region.width(),
            region.height(), result.width(), result.height(), failed);
        return failed;
    }
    const double dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    constexpr int width = 600, header = 40, footer = 40, bodyHeight = 2880;
    // --fill (GitHub #519): the fixture as tall as its screen's work area, so
    // the selection leaves the panel no room above or below it and the panel
    // stands inside, over the page, as over a maximized editor.
    const bool fill = args.contains(u"--fill"_s) && !args.contains(u"--sideways"_s);
    const QRect work = QGuiApplication::primaryScreen()->availableGeometry();
    const int viewport = fill ? std::min(work.height() - 48 - 8 - header - footer, bodyHeight - 1560) : 360;
    const int pixels = qRound(width * dpr);
    const auto image = [&](int logicalHeight, QColor background) {
        QImage result(pixels, qRound(logicalHeight * dpr), QImage::Format_RGB32);
        result.fill(background);
        return result;
    };
    QImage head = image(header, QColor("#e7edf5"));
    QImage body = image(bodyHeight, Qt::white);
    QImage foot = image(footer, QColor("#dae2ec"));
    // --page <picture> (the posters): a real page as wide as the region at
    // this scale; its first rows, as tall as the header, the bar that stays,
    // the rest scrolling under it, its last row's colour below its end.
    QImage page;
    if (const int at = args.indexOf(u"--page"_s); at >= 0) {
        page = QImage(args.value(at + 1)).convertToFormat(QImage::Format_RGB32);
        if (page.width() != pixels || page.height() <= head.height()) {
            qWarning("long capture: --page needs a picture %d px wide", pixels);
            return 3;
        }
        head = page.copy(0, 0, pixels, head.height());
        body.fill(page.pixel(0, page.height() - 1));
        QPainter(&body).drawImage(0, 0, page.copy(0, head.height(), pixels, std::min(body.height(), page.height() - head.height())));
    } else {
        QPainter painter(&head);
        painter.setFont(QFont(u"Segoe UI"_s, -1, QFont::DemiBold));
        QFont font = painter.font();
        font.setPixelSize(qRound(16 * dpr));
        painter.setFont(font);
        painter.drawText(QPointF(16 * dpr, 26 * dpr), u"WinShun · scrolling capture verification"_s);
    }
    if (page.isNull()) {
        QPainter painter(&body);
        QFont font(u"Segoe UI"_s);
        font.setPixelSize(qRound(16 * dpr));
        painter.setFont(font);
        for (int row = 0; row < 80; ++row) {
            const int y = qRound(row * 36 * dpr);
            painter.fillRect(0, y, pixels, qRound(36 * dpr), row % 2 ? QColor("#f4f7fb") : Qt::white);
            painter.setPen(QColor("#1c293a"));
            painter.drawText(QPointF(16 * dpr, (row * 36 + 24) * dpr),
                u"%1  中文滚动验证 · item %2 · %3"_s.arg(row + 1, 3, 10, QChar(u'0')).arg(row * 37 + 11).arg(row * row + 17));
            painter.fillRect(qRound((450 + row % 7 * 13) * dpr), y + qRound(9 * dpr),
                qRound(24 * dpr), qRound(18 * dpr), QColor::fromHsv(row * 31 % 360, 130, 170));
        }
    }
    {
        QPainter painter(&foot);
        painter.fillRect(qRound(16 * dpr), qRound(14 * dpr), qRound(200 * dpr), qRound(4 * dpr), QColor("#8392a5"));
    }
    // --sideways: the same page turned a quarter (transposed), scrolled
    // left and right; the bars stand at the left and the right.
    const bool sideways = args.contains(u"--sideways"_s);
    const auto shown = [&](const QImage& picture) { return sideways ? capture::transposed(picture) : picture; };
    check(shown(head).save(out.filePath(u"header.png"_s)), "save header");
    check(shown(body).save(out.filePath(u"body.png"_s)), "save body");
    check(shown(foot).save(out.filePath(u"footer.png"_s)), "save footer");
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(qEnvironmentVariable("WS_APP_DIR")).filePath(u"qml"_s));
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        Window {
            id: fixture
            width: 1060; height: 720; x: 80; y: 60
            required property int viewport // the page's rows shown (up and down)
            readonly property int farthest: 2880 - (fixture.sideways ? 360 : fixture.viewport)
            // On whole device pixels, as editors and browsers scroll; a page left
            // between them is drawn blurred, and each step's fraction is lost.
            function scrollTo(y) {
                fixture.scrollY = Math.round(Math.max(0, Math.min(fixture.farthest, y)) * Screen.devicePixelRatio) / Screen.devicePixelRatio
            }
            title: "WinShun long capture test"
            flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
            color: "#f8f9fb"
            required property url headerSource
            required property url bodySource
            required property url footerSource
            required property bool sideways
            required property bool wheelTurns // sideways, the up-and-down wheel scrolls it too
            property real scrollY: 0 // along the page: down, or (sideways) right
            Text { x: 20; y: 16; text: "长截图验证 · 在下方区域滚动，Enter 完成"; color: "#1c293a" }
            Item {
                objectName: "longCaptureRegion"
                // Multiples of four keep the fixture's texture origin on
                // device pixels at 100/125/150/175/200 percent scaling.
                x: 20; y: 48; width: fixture.sideways ? 440 : 600; height: fixture.sideways ? 600 : fixture.viewport + 80
                Image {
                    width: fixture.sideways ? 40 : 600; height: fixture.sideways ? 600 : 40
                    source: fixture.headerSource; sourceSize.width: width * Screen.devicePixelRatio
                }
                Flickable {
                    id: view
                    x: fixture.sideways ? 40 : 0; y: fixture.sideways ? 0 : 40
                    width: fixture.sideways ? 360 : 600; height: fixture.sideways ? 600 : fixture.viewport
                    contentWidth: fixture.sideways ? 2880 : 600; contentHeight: fixture.sideways ? 600 : 2880
                    contentX: fixture.sideways ? fixture.scrollY : 0; contentY: fixture.sideways ? 0 : fixture.scrollY
                    interactive: false; clip: true
                    Image {
                        width: fixture.sideways ? 2880 : 600; height: fixture.sideways ? 600 : 2880
                        source: fixture.bodySource; sourceSize.width: width * Screen.devicePixelRatio
                    }
                    // Sideways: the horizontal wheel, and with wheelTurns the other one too.
                    WheelHandler {
                        enabled: !fixture.sideways || fixture.wheelTurns
                        onWheel: (event) => {
                            fixture.scrollTo(fixture.scrollY - event.angleDelta.y / 120 * 72)
                            event.accepted = true
                        }
                    }
                    WheelHandler {
                        orientation: Qt.Horizontal
                        enabled: fixture.sideways
                        onWheel: (event) => {
                            fixture.scrollTo(fixture.scrollY - event.angleDelta.x / 120 * 72)
                            event.accepted = true
                        }
                    }
                }
                Image {
                    x: fixture.sideways ? 400 : 0; y: fixture.sideways ? 0 : fixture.viewport + 40
                    width: fixture.sideways ? 40 : 600; height: fixture.sideways ? 600 : 40
                    source: fixture.footerSource; sourceSize.width: width * Screen.devicePixelRatio
                }
            }
        }
    )", QUrl(u"qrc:/long-capture-fixture.qml"_s));
    std::unique_ptr<QQuickWindow> fixture(qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"headerSource"_s, QUrl::fromLocalFile(out.filePath(u"header.png"_s))},
        {u"bodySource"_s, QUrl::fromLocalFile(out.filePath(u"body.png"_s))},
        {u"footerSource"_s, QUrl::fromLocalFile(out.filePath(u"footer.png"_s))},
        {u"sideways"_s, sideways},
        {u"viewport"_s, viewport},
        {u"wheelTurns"_s, args.contains(u"--wheel-turns"_s)}})));
    if (!fixture) { qWarning().noquote() << component.errorString(); return 3; }
    const bool up = args.contains(u"--up"_s);
    const bool both = args.contains(u"--both"_s);
    const bool interactive = args.contains(u"--interactive"_s);
    const int start = up ? bodyHeight - viewport : both ? 720 : 0;
    fixture->setProperty("scrollY", start);
    if (args.contains(u"--edge"_s)) fixture->setPosition(-20, -48);
    if (fill) fixture->setGeometry(work.x() + 80, work.y(), 1060, work.height());
    fixture->show();
    fixture->requestActivate();
    pump(400);
    if (args.contains(u"--fixture-only"_s)) // --fixture-only: this program again, as the other program whose page is captured
        return QGuiApplication::exec();
    QProcess externalFixture;
    const bool automatic = args.contains(u"--auto"_s);
    if (automatic) {
        // ScrollInput deliberately ignores our own process. Its target must
        // be a second, generated fixture process for a real auto-scroll test.
        fixture->hide();
        QStringList childArgs = args; // Preview receives wideArgs without argv[0].
        childArgs.removeAll(u"--auto"_s);
        childArgs[childArgs.indexOf(u"--preview-long-capture"_s) + 1] = out.filePath(u"auto-fixture"_s);
        childArgs << u"--fixture-only"_s;
        externalFixture.start(QCoreApplication::applicationFilePath(), childArgs);
        if (!externalFixture.waitForStarted(3000)) return 3;
    }
    auto* item = fixture->findChild<QQuickItem*>(u"longCaptureRegion"_s);
    POINT origin {0, 0};
    ::ClientToScreen(reinterpret_cast<HWND>(fixture->winId()), &origin);
    const QRect region(origin.x + qRound(item->x() * dpr), origin.y + qRound(item->y() * dpr),
        qRound(item->width() * dpr), qRound(item->height() * dpr));
    const auto isExternalFixture = [&] {
        DWORD pid = 0;
        const POINT point {region.center().x(), region.center().y()};
        ::GetWindowThreadProcessId(::WindowFromPoint(point), &pid);
        return externalFixture.state() == QProcess::Running && pid == externalFixture.processId();
    };
    const auto stopFixture = [&] { // closed, or ended when it does not close
        externalFixture.terminate();
        if (!externalFixture.waitForFinished(3000)) {
            externalFixture.kill();
            externalFixture.waitForFinished(3000);
        }
    };
    // Up when its window is under the region's middle (it loads in about a second).
    for (int i = 0; automatic && i < 1000 && !isExternalFixture() && externalFixture.state() == QProcess::Running; ++i)
        pump(10);
    if (automatic) pump(200); // its first frame drawn
    if (automatic && !isExternalFixture()) {
        qWarning("long capture: generated target window is not under the selection; no scrolling sent");
        stopFixture();
        return 3;
    }
    QImage result;
    bool ended = false;
    bool copied = false;
    bool edited = false;
    bool precedingCapture = false;
    QString precedingOrigin;
    Capture::Callbacks callbacks;
    callbacks.longCapture = [&](const QImage& picture) { result = picture; ended = true; edited = true; };
    callbacks.copy = [&](const QImage& picture, const QByteArray&, const QString& origin, const Capture::Callbacks::Read&) {
        if (precedingCapture) {
            check(!origin.isEmpty(), "regular capture must supply its own clipboard identity");
            precedingOrigin = origin;
            return;
        }
        check(origin.isEmpty(), "long capture must not inherit the preceding screenshot's identity");
        result = picture;
        ended = true;
        copied = true;
    };
    callbacks.record = [&](const QImage& picture, const QByteArray&, const Capture::Callbacks::Read&) { result = picture; ended = true; };
    callbacks.savePrefs = [&] { return SavePrefs {.folder = out.absolutePath()}; };
    bool fileSaved = false;
    callbacks.saved = [&](const QString&, const QString& error) { check(error.isEmpty(), "save exported image"); fileSaved = true; };
    PinManager pins({});
    callbacks.pins = [&] { return &pins; };
    int givenBack = 0; // a capture's end trims the graphics, then (--idle) lets go of them
    callbacks.graphicsReleased = [&] { ++givenBack; };
    Capture capture(&engine, std::move(callbacks));
    capture.setSaveDirect(args.contains(u"--save"_s)); // a save folder chosen (savePrefs above), as for 保存
    // --idle, --again (GitHub #791): what a capture keeps for the next one,
    // given back after 2 minutes of none, goes after 0.2 s here: while this
    // long capture runs, and (--again) between one before it and this one.
    const bool again = args.contains(u"--again"_s);
    const bool idle = again || args.contains(u"--idle"_s);
    if (idle)
        capture.setGraphicsKeptFor(std::chrono::milliseconds(200));
    capture.trigger();
    pump(300);
    CaptureSession* session = nullptr;
    CaptureScreen* screen = nullptr;
    for (QWindow* window : QGuiApplication::topLevelWindows()) {
        auto* candidate = window->property("screenModel").value<CaptureScreen*>();
        if (candidate && candidate->rect().contains(region)) {
            screen = candidate;
            session = window->property("session").value<CaptureSession*>();
            break;
        }
    }
    if (!session || !screen) { qWarning("long capture: no capture overlay"); return 3; }
    const auto dragOver = [&](QPoint from, QPoint to) {
        session->pointerPress(screen->index(), from - screen->origin(), Qt::LeftButton);
        session->pointerMove(screen->index(), to - screen->origin());
        session->pointerRelease(screen->index(), to - screen->origin(), Qt::LeftButton);
    };
    const auto select = [&] { // overlays are reused; their screen/session objects stay alive
        dragOver(region.topLeft(), region.bottomRight());
    };
    const auto givenBackBy = [&](int count) { // trimmed 1.5 s after the overlays went, gone 0.2 s later
        for (int i = 0; i < 500 && givenBack < count; ++i) pump(10);
        return givenBack >= count;
    };
    const auto stripHint = [](const QQuickWindow* strip) -> const QQuickItem* {
        return strip->findChild<QQuickItem*>(u"longCaptureHint"_s);
    };
    // --reselect (GitHub #794): begun over an area too narrow and scrolled on,
    // then 改选区: the capture is back with that area selected and nothing of
    // the long screenshot's in its picture; its right edge dragged to where it
    // should be, it starts again, and the whole page comes out.
    if (args.contains(u"--reselect"_s)) {
        const QRect narrow = region.adjusted(0, 0, -qRound(120 * dpr), 0);
        dragOver(narrow.topLeft(), narrow.bottomRight());
        session->act(static_cast<int>(CaptureSession::Action::Long));
        LongCapture* first = nullptr;
        QQuickWindow* strip = nullptr;
        for (int i = 0; i < 300 && !(strip && strip->isVisible()); ++i) {
            pump(10);
            for (QWindow* window : QGuiApplication::topLevelWindows()) {
                if (auto* found = window->property("capture").value<LongCapture*>()) {
                    first = found;
                    strip = qobject_cast<QQuickWindow*>(window);
                }
            }
        }
        if (!first || !strip || !strip->isVisible()) { qWarning("long capture: the narrow one did not start"); return 3; }
        for (int y = 120; y <= 480; y += 120) {
            fixture->setProperty("scrollY", y);
            pump(150);
        }
        RECT r {};
        ::GetWindowRect(reinterpret_cast<HWND>(strip->winId()), &r);
        const QRect stood(r.left, r.top, r.right - r.left, r.bottom - r.top);
        auto* button = strip->findChild<QQuickItem*>(u"longCaptureReselect"_s);
        if (!button) { qWarning("long capture: no 改选区 button"); return 3; }
        // A real click (SendInput), the pointer put back once the capture is there.
        const QPointF middle = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)) * strip->devicePixelRatio();
        POINT at {LONG(middle.x()), LONG(middle.y())};
        ::ClientToScreen(reinterpret_cast<HWND>(strip->winId()), &at);
        POINT was {};
        ::GetCursorPos(&was);
        ::SetCursorPos(at.x, at.y);
        pump(200);
        const auto* words = stripHint(strip);
        check(words && words->property("text") == strip->property("reselectHint"), "what 改选区 does must be said while the pointer is on it");
        strip->grabWindow().save(out.filePath(u"reselect-strip.png"_s));
        INPUT clicks[2] {};
        clicks[0].type = clicks[1].type = INPUT_MOUSE;
        clicks[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        clicks[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        ::SendInput(2, clicks, sizeof(INPUT));
        for (int i = 0; i < 300 && !session->hasSelection(); ++i) pump(10);
        pump(300);
        ::SetCursorPos(was.x, was.y);
        pump(100);
        check(!first->running() && !strip->isVisible(), "choosing the area again must end the long capture");
        check(result.isNull() && !ended, "choosing the area again must export nothing");
        check(session->hasSelection() && session->selectionRect().translated(screen->origin()) == narrow, "the area must be selected again as it was");
        check(!screen->notice().isEmpty(), "what to do next must be said");
        qInfo().noquote() << "long capture: said" << screen->notice();
        const QImage frozen = screen->image();
        const QRgb background = QColor(u"#f8f9fb"_s).rgb();
        int marks = 0;
        const QRect below = stood.translated(-screen->origin()).intersected(QRect(region.topLeft() - screen->origin(),
            QSize(region.width(), qRound(fixture->height() * dpr) - (region.y() - origin.y))));
        for (int y = std::max(below.top(), region.bottom() - screen->origin().y() + qRound(4 * dpr)); y <= below.bottom(); ++y)
            for (int x = below.left(); x <= below.right(); ++x)
                marks += (frozen.pixel(x, y) & 0xffffffu) != (background & 0xffffffu);
        qInfo("long capture: %d px of the strip in the picture frozen after it (%d rows read)", marks, below.height());
        check(below.height() > 20 && marks == 0, "nothing of the strip may be in the new picture");
        // The fixture's part of the screen only: the rest is the user's.
        const QRect own(origin.x, origin.y, qRound(fixture->width() * dpr), qRound(fixture->height() * dpr));
        check(fixture->screen()->grabWindow(0).toImage().copy(own).save(out.filePath(u"reselect.png"_s)), "save the capture with the area back");
        dragOver(QPoint(narrow.right(), narrow.center().y()), QPoint(region.right(), narrow.center().y()));
        check(session->selectionRect().translated(screen->origin()) == region, "its edge must follow the mouse");
        fixture->setProperty("scrollY", start);
        pump(200);
    } else {
        select();
    }
    if (again) {
        session->act(static_cast<int>(CaptureSession::Action::Long));
        for (int i = 0; i < 300 && !capture.busy(); ++i) pump(10);
        pump(500);
        LongCapture* before = nullptr;
        for (QWindow* window : QGuiApplication::topLevelWindows())
            if (!before) before = window->property("capture").value<LongCapture*>();
        if (!before || !before->running()) { qWarning("long capture: the one before did not start"); return 3; }
        before->cancel();
        for (int i = 0; i < 500 && before->running(); ++i) pump(10);
        check(!before->running(), "the long capture before must end");
        check(givenBackBy(2), "what an idle capture keeps must be given back");
        givenBack = 0;
        capture.trigger();
        pump(300);
        select();
    }
    if (args.contains(u"--preceding-capture"_s)) {
        precedingCapture = true;
        session->act(static_cast<int>(CaptureSession::Action::Copy));
        check(!precedingOrigin.isEmpty() && capture.lastClipboardId() == precedingOrigin,
            "remember the regular capture before starting a long capture");
        precedingCapture = false;
        pump(400);
        capture.trigger();
        pump(300);
        select();
    }
    session->act(static_cast<int>(CaptureSession::Action::Long));
    LongCapture* controller = nullptr;
    QQuickWindow* panel = nullptr;
    for (int i = 0; i < 300 && !controller; ++i) {
        pump(10);
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            controller = window->property("capture").value<LongCapture*>();
            if (controller) { panel = qobject_cast<QQuickWindow*>(window); break; }
        }
    }
    if (!controller || !panel) { qWarning("long capture: no long capture panel"); return 3; }
    check(!controller->autoScroll(), "manual scrolling must be the default");
    // Shown once the first frame is in (GitHub #519).
    for (int i = 0; i < 100 && !panel->isVisible(); ++i) pump(10);
    check(panel->isVisible(), "the panel must show once the first frame is in");
    if (args.contains(u"--reselect"_s)) // hidden under the pointer, the button must not still think it is there
        check(stripHint(panel) && stripHint(panel)->property("text") == panel->property("hintText"),
            "the strip must say how to go on again, not what 改选区 does");
    // Left out of the frames only where it, or the shadow it has, lies on the
    // region; one that merely stands by it without a shadow shows to every
    // program that takes the screen (GitHub #581).
    const auto leftOutAsItStands = [&](QQuickWindow* window, const char* message) {
        const HWND hwnd = reinterpret_cast<HWND>(window->winId());
        RECT r {};
        DWORD affinity = WDA_NONE;
        if (!window->isVisible() || !::GetWindowRect(hwnd, &r) || !::GetWindowDisplayAffinity(hwnd, &affinity))
            return;
        const int reach = ::MulDiv(shadowReach, int(::GetDpiForWindow(hwnd)), 96);
        const bool onRegion = QRect(r.left, r.top, r.right - r.left, r.bottom - r.top).adjusted(-reach, -reach, reach, reach).intersects(region);
        qInfo("long capture: %ls at %ld,%ld, shadow %d px, on the region %d, left out %d", qUtf16Printable(window->title()), r.left,
            r.top, reach, int(onRegion), int(affinity != WDA_NONE));
        check((affinity != WDA_NONE) == onRegion, message);
        if (args.contains(u"--square"_s) && !fill && !args.contains(u"--preview-over"_s))
            check(!onRegion && affinity == WDA_NONE, "square, a window beside the region must stay in the pictures others take");
    };
    pump(200); // the preview shows with the panel
    leftOutAsItStands(panel, "the panel must be left out of the frames only on the region");
    if (auto* beside = panel->findChild<QQuickWindow*>(u"longCapturePreview"_s))
        leftOutAsItStands(beside, "the preview must be left out of the frames only on the region");
    if (fill) {
        // No room above or below: inside, at the region's top.
        RECT r {};
        ::GetWindowRect(reinterpret_cast<HWND>(panel->winId()), &r);
        const QRect at(r.left, r.top, r.right - r.left, r.bottom - r.top);
        qInfo("long capture: panel at %d,%d %dx%d; region %d,%d %dx%d", at.x(), at.y(), at.width(), at.height(), region.x(),
            region.y(), region.width(), region.height());
        check(region.contains(at.topLeft()) && at.bottom() < region.top() + region.height() / 4,
            "a panel inside the region must stand at its top");
    }
    check(!controller->horizontal(), "up and down must be the default");
    // --turn: 横向 chosen on the panel; without it, sideways is for the engine to see.
    const QSize controlSize = panel->size();
    for (const auto* name : {"longCaptureDirection", "longCaptureSpeed", "longCaptureReselect", "longCapturePin", "longCaptureSave", "longCaptureSaveAs", "longCaptureDone", "longCaptureCancel", "longCaptureCopy"}) {
        auto* button = panel->findChild<QQuickItem*>(QString::fromLatin1(name));
        check(button && button->isVisible() && button->isEnabled(), "output and mode buttons must remain visible during capture");
    }
    // Cycling auto-scroll speed must keep the action strip's geometry fixed.
    if (!args.contains(u"--interactive"_s)) {
        const auto initialSpeed = controller->autoScrollSpeed();
        controller->cycleAutoScrollSpeed();
        pump(30);
        check(controller->autoScrollSpeed() != initialSpeed, "speed button must cycle speed modes");
        check(panel->size() == controlSize, "speed changes must not resize the action strip");
        controller->setAutoScrollSpeed(initialSpeed);
        pump(30);
    }
    auto* preview = panel->findChild<QQuickWindow*>(u"longCapturePreview"_s);
    check(preview, "preview must have its own window");
    // --preview-over (GitHub #378): the preview opened by hand over the region,
    // as when the selection fills the screen. Left out of the frames all the
    // same (the picture is held against the page at the end); dragged off it
    // later (dragPreviewOff).
    const bool previewOver = preview && args.contains(u"--preview-over"_s);
    const auto previewRect = [&] {
        RECT r {};
        ::GetWindowRect(reinterpret_cast<HWND>(preview->winId()), &r);
        return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
    };
    const auto previewLeftOut = [&] {
        DWORD affinity = WDA_NONE;
        return ::GetWindowDisplayAffinity(reinterpret_cast<HWND>(preview->winId()), &affinity) && affinity == WDA_EXCLUDEFROMCAPTURE;
    };
    if (previewOver) {
        panel->setProperty("previewVisible", false);
        pump(100);
        // Its top left a little inside the region (logical px on its screen, as LongCapture::placePanel).
        QScreen* on = fixture->screen();
        MONITORINFO monitor {sizeof monitor};
        ::GetMonitorInfoW(::MonitorFromPoint({region.center().x(), region.center().y()}, MONITOR_DEFAULTTONEAREST), &monitor);
        const QPoint inside = region.topLeft() + QPoint(qRound(40 * dpr), qRound(60 * dpr));
        preview->setPosition(on->geometry().topLeft() + (inside - QPoint(monitor.rcMonitor.left, monitor.rcMonitor.top)) / dpr);
        // Left out as it is told to show (LongCapture's handler ran just before
        // this one), before Windows has it up: nothing else may come to set it
        // right later, as a move after showing did here and not on the
        // reporter's screen.
        bool leftOutAsShown = false;
        const auto watching = QObject::connect(preview, &QWindow::visibleChanged, preview, [&](bool visible) {
            if (visible)
                leftOutAsShown = previewLeftOut();
        });
        panel->setProperty("previewVisible", true); // as the 预览 button does
        QObject::disconnect(watching);
        pump(300);
        check(preview->isVisible() && previewRect().intersects(region), "the preview must be shown over the region for this check");
        check(leftOutAsShown, "a preview opened over the region must be left out of the frames as it shows");
        check(previewLeftOut(), "a preview shown over the region must stay left out of the frames");
    }
    // A real drag (SendInput, from another thread: the window's move loop
    // holds this one until the button is let go) by the preview's heading,
    // off the region; the pointer put back after.
    const auto dragPreviewOff = [&] {
        const HWND hwnd = reinterpret_cast<HWND>(preview->winId());
        const QRect before = previewRect();
        const POINT from {before.left() + qRound(24 * dpr), before.top() + qRound(14 * dpr)};
        if (::GetAncestor(::WindowFromPoint(from), GA_ROOT) != hwnd) {
            check(false, "the preview's heading must be on top where it is dragged by");
            return;
        }
        MONITORINFO monitor {sizeof monitor};
        ::GetMonitorInfoW(::MonitorFromPoint(from, MONITOR_DEFAULTTONEAREST), &monitor);
        // Past the drag threshold slowly; the window moves from where the pointer is then.
        const int start = qRound(32 * dpr);
        // Right of the region and its shadow's reach (CaptureExclusion's, by the window's DPI), as far as the monitor allows.
        const int reach = ::MulDiv(shadowReach, int(::GetDpiForWindow(hwnd)), 96);
        const int wanted = region.right() + reach + start + 16 - before.left();
        const int dx = std::min(wanted, int(monitor.rcWork.right) - before.right() - 1);
        POINT was {};
        ::GetCursorPos(&was);
        std::thread hand([from, dx, start] {
            const auto at = [](int x, int y) { ::SetCursorPos(x, y); ::Sleep(15); };
            at(from.x, from.y);
            INPUT press {};
            press.type = INPUT_MOUSE;
            press.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            ::SendInput(1, &press, sizeof press);
            ::Sleep(60);
            for (int step = 1; step <= 16; ++step)
                at(from.x + start * step / 16, from.y);
            ::Sleep(150);
            for (int step = 1; step <= 20; ++step)
                at(from.x + start + (dx - start) * step / 20, from.y);
            ::Sleep(120);
            INPUT release {};
            release.type = INPUT_MOUSE;
            release.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            ::SendInput(1, &release, sizeof release);
        });
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 1500)
            pump(10);
        hand.join();
        pump(200);
        ::SetCursorPos(was.x, was.y);
        const QRect after = previewRect();
        qInfo("long capture: preview dragged by %d px (wanted %d), from %d,%d to %d,%d; region %d,%d %dx%d; left out %d",
            after.left() - before.left(), dx, before.left(), before.top(), after.left(), after.top(), region.x(), region.y(),
            region.width(), region.height(), int(previewLeftOut()));
        // It trails the pointer by at most the slow start.
        const int moved = after.left() - before.left();
        check(moved >= dx - start - 2 && moved <= dx + 2 && std::abs(after.top() - before.top()) <= 2,
            "the preview must follow a drag by its heading");
        check(previewLeftOut() == after.adjusted(-reach, -reach, reach, reach).intersects(region),
            "the preview must be left out of the frames only while over the region");
    };
    const auto clickAction = [&](const char* name) {
        auto* button = panel->findChild<QQuickItem*>(QString::fromLatin1(name));
        if (!button) { check(false, "missing action button"); return; }
        const QPointF point = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
        const QPointF global = panel->mapToGlobal(point.toPoint());
        QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(panel, &press);
        QCoreApplication::sendEvent(panel, &release);
    };
    // --save-as [--dialog-cancelled]: 另存为… under the real pointer, with the
    // keys at another program's window (the taskbar), as when the page is
    // another program's. The picker must come up in front; it is answered
    // from a thread of its own, the GUI thread waiting in the picker's loop:
    // a file name typed in and Save, or Cancel (the picture kept for editing).
    // --by-key: the save key (Ctrl+S) pressed instead of a button: with
    // --save-as no save folder is chosen and it must ask as 另存为… does; with
    // --save one is, and it must save straight into it (#194, as the capture).
    const bool saveAs = args.contains(u"--save-as"_s);
    const bool byKey = args.contains(u"--by-key"_s);
    const bool dialogCancelled = saveAs && args.contains(u"--dialog-cancelled"_s);
    const QString savedAs = QDir::toNativeSeparators(out.filePath(u"saved-as.png"_s));
    struct Answer { std::atomic_bool asked {false}; std::atomic_bool inFront {false}; } answer;
    std::jthread answering;
    const auto pressSaveKey = [] {
        INPUT keys[4] {};
        for (INPUT& key : keys)
            key.type = INPUT_KEYBOARD;
        keys[0].ki.wVk = keys[3].ki.wVk = VK_CONTROL;
        keys[1].ki.wVk = keys[2].ki.wVk = 'S';
        keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
        ::SendInput(4, keys, sizeof(INPUT));
    };
    const auto saveAsForReal = [&] {
        auto* button = panel->findChild<QQuickItem*>(u"longCaptureSaveAs"_s);
        if (!button) { check(false, "missing 另存为… button"); return; }
        QFile::remove(savedAs);
        const HWND taskbar = ::FindWindowW(L"Shell_TrayWnd", nullptr);
        if (taskbar)
            ::SetForegroundWindow(taskbar);
        pump(100);
        check(taskbar && ::GetForegroundWindow() == taskbar, "the taskbar must have the keys before 另存为… is asked for");
        POINT at {}, was {};
        if (!byKey) {
            const QPointF middle = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)) * panel->devicePixelRatio();
            at = {LONG(middle.x()), LONG(middle.y())};
            ::ClientToScreen(reinterpret_cast<HWND>(panel->winId()), &at);
            ::GetCursorPos(&was);
            ::SetCursorPos(at.x, at.y);
            pump(150);
            if (::WindowFromPoint(at) != reinterpret_cast<HWND>(panel->winId())) {
                ::SetCursorPos(was.x, was.y);
                check(false, "the pointer must be on the strip to click 另存为…");
                return;
            }
        }
        answering = std::jthread([&answer, savedAs, dialogCancelled](std::stop_token stop) {
            for (int i = 0; i < 1500 && !stop.stop_requested(); ++i, ::Sleep(10)) {
                HWND dialog = nullptr;
                ::EnumWindows([](HWND window, LPARAM found) -> BOOL {
                    DWORD pid = 0;
                    wchar_t name[16] {};
                    ::GetWindowThreadProcessId(window, &pid);
                    if (pid != ::GetCurrentProcessId() || !::IsWindowVisible(window) || !::GetClassNameW(window, name, 16)
                        || std::wstring_view(name) != L"#32770")
                        return TRUE;
                    *reinterpret_cast<HWND*>(found) = window;
                    return FALSE;
                }, reinterpret_cast<LPARAM>(&dialog));
                if (!dialog)
                    continue;
                // Ready once its file name box has the keys.
                HWND box = nullptr;
                for (int j = 0; j < 300 && !box && !stop.stop_requested(); ++j, ::Sleep(10)) {
                    GUITHREADINFO info {sizeof info};
                    wchar_t name[16] {};
                    if (::GetGUIThreadInfo(::GetWindowThreadProcessId(dialog, nullptr), &info) && info.hwndFocus
                        && ::GetClassNameW(info.hwndFocus, name, 16) && std::wstring_view(name) == L"Edit")
                        box = info.hwndFocus;
                }
                answer.inFront = ::GetForegroundWindow() == dialog;
                answer.asked = true;
                if (dialogCancelled || !box) {
                    ::PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
                    return;
                }
                ::SendMessageW(box, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(savedAs.utf16()));
                ::PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                return;
            }
        });
        if (byKey) {
            pressSaveKey();
            return;
        }
        INPUT clicks[2] {};
        clicks[0].type = clicks[1].type = INPUT_MOUSE;
        clicks[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        clicks[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        ::SendInput(2, clicks, sizeof(INPUT));
        ::Sleep(100); // taken by the panel's window before the pointer goes back
        ::SetCursorPos(was.x, was.y);
    };
    const auto interfacePicture = [&](const QString& name) {
        // A developer-only photograph of this generated fixture and its real
        // chrome. The border strips lie outside the recorded region and the
        // panel is left out of the frames while it covers the region; clear
        // that for the picture, so the stitched pixels stay unchanged.
        struct Chrome { HWND window; DWORD affinity; };
        struct Search { HWND fixture; std::vector<Chrome> found; } search {reinterpret_cast<HWND>(fixture->winId()), {}};
        ::EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto* search = reinterpret_cast<Search*>(data);
            DWORD pid = 0, affinity = WDA_NONE;
            wchar_t name[64] {};
            ::GetWindowThreadProcessId(window, &pid);
            if (pid != ::GetCurrentProcessId() || window == search->fixture || !::IsWindowVisible(window)
                || !::GetClassNameW(window, name, 64))
                return TRUE;
            const std::wstring_view type(name);
            if (type == L"WinShunLongCaptureEdge" || type.find(L"QWindow") != std::wstring_view::npos) {
                ::GetWindowDisplayAffinity(window, &affinity);
                search->found.push_back({window, affinity});
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));
        const std::vector<Chrome>& chrome = search.found;
        check(chrome.size() >= 5, "selection border and controls must be visible native windows");
        for (const auto& entry : chrome)
            if (entry.affinity != WDA_NONE) ::SetWindowDisplayAffinity(entry.window, WDA_NONE);
        ::DwmFlush();
        const QImage desktop = fixture->screen()->grabWindow(0).toImage();
        for (const auto& entry : chrome)
            if (entry.affinity != WDA_NONE) ::SetWindowDisplayAffinity(entry.window, entry.affinity);
        const QRect picture(origin.x, origin.y, qRound(fixture->width() * dpr), qRound(fixture->height() * dpr));
        check(desktop.copy(picture).save(out.filePath(name)), "save actual selection and controls");
    };
    if (sideways && args.contains(u"--turn"_s)) {
        // A real click (SendInput): in the heading's row, where the panel is
        // dragged by, a made-up mouse event reaches no button.
        pump(400);
        auto* button = panel->findChild<QQuickItem*>(u"longCaptureDirection"_s);
        check(button && button->isVisible(), "the direction button must be shown");
        if (button) {
            const QPointF at = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)) * panel->devicePixelRatio();
            POINT screenAt {LONG(at.x()), LONG(at.y())};
            ::ClientToScreen(reinterpret_cast<HWND>(panel->winId()), &screenAt);
            POINT was {};
            ::GetCursorPos(&was);
            ::SetCursorPos(screenAt.x, screenAt.y);
            pump(100);
            INPUT clicks[2] {};
            clicks[0].type = clicks[1].type = INPUT_MOUSE;
            clicks[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            clicks[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
            ::SendInput(2, clicks, sizeof(INPUT));
            pump(300);
            ::SetCursorPos(was.x, was.y);
        }
        check(controller->horizontal(), "the direction button must turn it sideways");
    }
    int nearest = start, farthest = start;
    const auto move = [&](int position, int wait = 150) {
        fixture->setProperty("scrollY", position);
        nearest = std::min(nearest, position);
        farthest = std::max(farthest, position);
        pump(wait);
    };
    if (automatic) {
        if (!isExternalFixture()) {
            controller->cancel();
            stopFixture();
            return 3;
        }
        // --mouse-in: the pointer over the region, so SendInput's wheel is
        // tried too (it is put back afterwards).
        POINT was {};
        const bool mouseIn = args.contains(u"--mouse-in"_s);
        if (mouseIn) {
            ::GetCursorPos(&was);
            ::SetCursorPos(region.center().x(), region.center().y());
        }
        controller->setAutoScroll(true);
        QElapsedTimer clock;
        clock.start();
        qint64 told = 0;
        while (controller->running() && clock.elapsed() < 20'000) {
            pump(10);
            if (clock.elapsed() - told >= 500) { // what it did, for when it does not end
                saveDiagnostics(*controller);
                told = clock.elapsed();
            }
        }
        if (mouseIn)
            ::SetCursorPos(was.x, was.y);
        check(!controller->running(), "auto-scroll must stop at the end");
        if (controller->running()) controller->finish();
        farthest = bodyHeight - viewport;
        stopFixture();
    } else if (interactive) {
        QElapsedTimer clock;
        clock.start();
        while (controller->running() && clock.elapsed() < 120'000) {
            const int position = qRound(fixture->property("scrollY").toReal());
            nearest = std::min(nearest, position);
            farthest = std::max(farthest, position);
            pump(10);
        }
        if (controller->running()) controller->cancel();
    } else {
        // Move during the old initial settling period, then finish on a
        // frame that has only just been presented to the compositor.
        pump(100);
        if (idle)
            check(givenBackBy(2), "what an idle capture keeps must be given back during a long capture too");
        if (up) {
            for (int y = start - 120; y >= 0; y -= 120) move(y);
        } else if (both) {
            for (int y : {600, 480, 600, 720, 840, 960, 1080, 960, 840, 720, 600, 480, 360, 240, 120, 0}) move(y);
        } else {
            for (int y = 120; y <= 1440; y += 120) move(y);
        }
        // --cut: scrolled too far and back, 截到这里 under a real pointer: it
        // says what it does and the preview shades that, then the picture
        // ends (with --up: starts) with what the region shows.
        const bool cutting = args.contains(u"--cut"_s) && !both;
        if (cutting) {
            const int back = up ? 360 : 960;
            const int past = qRound((up ? back - nearest : farthest - back) * dpr);
            for (int y = up ? nearest + 120 : farthest - 120; up ? y <= back : y >= back; y += up ? 120 : -120) {
                fixture->setProperty("scrollY", y);
                pump(150);
            }
            for (int i = 0; i < 200 && controller->pastView() == 0; ++i) pump(10);
            qInfo("long capture: %d px past the view, %d expected", controller->pastView(), past);
            check(controller->pastView() == past, "截到这里 must be offered with what lies past the view");
            auto* button = panel->findChild<QQuickItem*>(u"longCaptureCut"_s);
            if (!button || !button->isVisible()) { qWarning("long capture: no 截到这里 button"); return 3; }
            panel->grabWindow().save(out.filePath(u"cut-strip.png"_s));
            const QPointF middle = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)) * panel->devicePixelRatio();
            POINT at {LONG(middle.x()), LONG(middle.y())};
            ::ClientToScreen(reinterpret_cast<HWND>(panel->winId()), &at);
            POINT was {};
            ::GetCursorPos(&was);
            ::SetCursorPos(at.x, at.y);
            pump(200);
            const auto* words = stripHint(panel);
            check(words && words->property("text") == panel->property("cutHint"), "what 截到这里 does must be said while the pointer is on it");
            // What goes, not the bar at that end: it stays (the footer, or --up the header).
            const auto* shade = preview ? preview->findChild<QQuickItem*>(u"longCaptureCutShade"_s) : nullptr;
            const auto* picture = preview ? preview->findChild<QQuickItem*>(u"longCapturePreviewImage"_s) : nullptr;
            const QSize shown = controller->previewSize();
            const double scale = sideways ? double(shown.height()) / region.height() : double(shown.width()) / region.width();
            const int length = sideways ? shown.width() : shown.height();
            const int from = qRound(qRound((up ? header : footer) * dpr) * scale);
            const int to = std::min(length, qRound((qRound((up ? header : footer) * dpr) + past) * scale));
            const double wantedFrom = (up ? from : length - to) / dpr, wantedLength = (to - from) / dpr;
            const double shadedFrom = shade && picture ? (sideways ? shade->x() - picture->x() : shade->y() - picture->y()) : -1;
            const double shaded = shade ? (sideways ? shade->width() : shade->height()) : 0;
            qInfo("long capture: %.1f px shaded in the preview from %.1f, %.1f from %.1f expected", shaded, shadedFrom, wantedLength, wantedFrom);
            check(shade && picture && shade->isVisible() && std::abs(shaded - wantedLength) < 0.01 && std::abs(shadedFrom - wantedFrom) < 0.01,
                "the preview must shade what 截到这里 takes off, the bar at that end left as it is");
            panel->grabWindow().save(out.filePath(u"cut-hover-strip.png"_s));
            if (preview) preview->grabWindow().save(out.filePath(u"cut-hover-preview.png"_s));
            interfacePicture(u"cut-interface.png"_s);
            INPUT clicks[2] {};
            clicks[0].type = clicks[1].type = INPUT_MOUSE;
            clicks[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            clicks[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
            const int before = controller->pictureHeight();
            ::SendInput(2, clicks, sizeof(INPUT));
            for (int i = 0; i < 200 && controller->pictureHeight() != before - past; ++i) pump(10);
            pump(150);
            ::SetCursorPos(was.x, was.y);
            pump(100);
            qInfo("long capture: cut from %d to %d px", before, controller->pictureHeight());
            check(controller->pictureHeight() == before - past && controller->pastView() == 0 && !button->isVisible(),
                "截到这里 must take off what lay past the view, and go");
            (up ? nearest : farthest) = back;
            if (preview) preview->grabWindow().save(out.filePath(u"cut-preview.png"_s));
        }
        panel->grabWindow().save(out.filePath(u"panel.png"_s));
        if (preview && preview->isVisible()) preview->grabWindow().save(out.filePath(u"preview.png"_s));
        interfacePicture(u"interface.png"_s);
        if (previewOver)
            dragPreviewOff();
        check(panel->size() == controlSize, "status changes must not move or resize the action strip");
        saveDiagnostics(*controller);
        if (args.contains(u"--cancel"_s)) clickAction("longCaptureCancel");
        else {
            if (!up && !both && !cutting) move(1560, 20);
            if (args.contains(u"--copy"_s)) clickAction("longCaptureCopy");
            else if (args.contains(u"--save"_s)) {
                if (byKey) pressSaveKey();
                else clickAction("longCaptureSave");
            }
            else if (args.contains(u"--pin"_s)) clickAction("longCapturePin");
            else if (saveAs) saveAsForReal();
            else clickAction("longCaptureDone");
        }
    }
    for (int i = 0; i < 500 && controller->running(); ++i) pump(10);
    check(!controller->running(), "capture must finish and release its stream");
    check(!panel->isVisible() && !controller->hasPreview(), "panel and preview must be released");
    check(!preview || !preview->isVisible(), "preview window must close with the controls");
    // Hidden, the preview leaves nothing on the screen. With the capture
    // setting cleared on both hidden windows (the panel owns the preview),
    // DWM kept the preview's edge and shadow there (2026-11-19). Read where
    // it was, over the fixture's plain background (--auto's is closed by now).
    if (preview && !automatic) {
        pump(300);
        const int margin = qRound(4 * dpr);
        const QRect where = previewRect().adjusted(-margin, -margin, margin, margin);
        const QRect plain(origin.x, origin.y, qRound(fixture->width() * dpr), qRound(fixture->height() * dpr));
        if (plain.contains(where) && !where.intersects(region.adjusted(-margin, -margin, margin, margin))) {
            const QImage desktop = fixture->screen()->grabWindow(0).toImage().convertToFormat(QImage::Format_RGB32);
            const QRgb background = QColor(u"#f8f9fb"_s).rgb();
            int marks = 0;
            for (int y = where.top(); y <= where.bottom(); ++y)
                for (int x = where.left(); x <= where.right(); ++x) {
                    const QRgb seen = desktop.pixel(x, y);
                    if (std::abs(qRed(seen) - qRed(background)) + std::abs(qGreen(seen) - qGreen(background))
                            + std::abs(qBlue(seen) - qBlue(background)) > 6)
                        ++marks;
                }
            qInfo("long capture: %d px marked where the hidden preview was (%d,%d %dx%d)", marks, where.x(), where.y(),
                where.width(), where.height());
            check(marks == 0, "the hidden preview must leave no edge or shadow on the screen");
        } else {
            qInfo("long capture: the preview ended off the fixture's plain background; its place not read");
        }
    }
    check(copied == args.contains(u"--copy"_s), "copy button must use the copy callback");
    if (saveAs) {
        for (int i = 0; i < 500 && !answer.asked; ++i) pump(10);
        if (answering.joinable()) answering.join();
        check(answer.asked, "另存为… must ask where");
        check(answer.inFront, "the picker must come up in front of the program that had the keys");
        if (!dialogCancelled) {
            for (int i = 0; i < 300 && !fileSaved; ++i) pump(10);
            const QImage saved(savedAs);
            qInfo("long capture: saved as %ls, %d x %d", qUtf16Printable(savedAs), saved.width(), saved.height());
            check(fileSaved && saved.size() == result.size(), "另存为… must write the long picture where it was told");
        } else {
            check(!QFileInfo::exists(savedAs), "a cancelled 另存为… must write nothing");
        }
    }
    check(edited == (!args.contains(u"--copy"_s) && !args.contains(u"--save"_s) && !args.contains(u"--pin"_s)
        && !args.contains(u"--cancel"_s) && (!saveAs || dialogCancelled)), "only Edit, or 另存为… cancelled, opens the editor");
    if (args.contains(u"--save"_s)) {
        for (int i = 0; i < 300 && !fileSaved; ++i) pump(10);
        check(fileSaved, "save must complete before the test ends");
    }
    if (args.contains(u"--pin"_s)) {
        check(pins.count() == 1, "pin action must create one pin");
        pins.closeAll();
    }
    if (args.contains(u"--cancel"_s)) {
        check(!ended && result.isNull(), "cancel must not export a picture");
        qInfo("long capture: cancelled, %d failures", failed);
    }
    else {
        check(ended && !result.isNull(), "capture must export a picture");
        const int from = qRound(nearest * dpr);
        const int rows = qRound((farthest - nearest + viewport) * dpr);
        QImage expected(pixels, head.height() + rows + foot.height(), QImage::Format_RGB32);
        QPainter painter(&expected);
        painter.drawImage(0, 0, head);
        painter.drawImage(0, head.height(), body.copy(0, from, pixels, rows));
        painter.drawImage(0, head.height() + rows, foot);
        painter.end();
        if (sideways) {
            expected = capture::transposed(expected);
            check(controller->horizontal(), "the capture must have gone sideways (the button, or seen)");
        }
        expected.save(out.filePath(u"expected.png"_s));
        result.save(out.filePath(u"result.png"_s));
        // Image texture sampling can round a channel by one even at 1:1
        // (also present in the unstitched WGC frame). No position tolerance.
        int difference = result.size() == expected.size() ? 0 : 255;
        if (!difference) {
            for (int y = 0; y < result.height(); ++y) {
                const auto* actual = reinterpret_cast<const QRgb*>(result.constScanLine(y));
                const auto* wanted = reinterpret_cast<const QRgb*>(expected.constScanLine(y));
                for (int x = 0; x < result.width(); ++x)
                    difference = std::max({difference, std::abs(qRed(actual[x]) - qRed(wanted[x])),
                        std::abs(qGreen(actual[x]) - qGreen(wanted[x])), std::abs(qBlue(actual[x]) - qBlue(wanted[x]))});
            }
        }
        check(difference <= 1, "WGC output must match the page geometry and both fixed bars within one colour level");
        qInfo("long capture: maximum channel difference %d", difference);
        qInfo("long capture: %d x %d, expected %d x %d, %d failures", result.width(), result.height(), expected.width(), expected.height(), failed);
    }
    return failed;
}

} // namespace ws::captureplugin::preview
