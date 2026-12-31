// The editing window's controller (src/capture/CaptureEditor):
// the zoom and where the picture lies, the mouse
// as image pixels, the ways out (a new entry, the original again, a pin
// replaced), Esc, the crop, and the window going away empty. No native
// window: the owner's window hooks are stood in for, and the window is an
// offscreen QQuickWindow. The pin's PinWindow::setPicture is checked with a
// real (briefly shown) pin.
#include "CaptureEditor.h"
#include "CaptureSession.h"

#include "Annotation.h"
#include "AnnotationFormat.h"
#include "AnnotationModel.h"
#include "AnnotationRender.h"
#include "AnnotationStyles.h"
#include "EditView.h"
#include "Geometry.h"
#include "CaptureKeys.h"
#include "PinWindow.h"

#include <QGuiApplication>
#include <QQuickWindow>
#include <QScreen>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QTest>

#include <cmath>
#include <memory>
#include <optional>

using namespace ws::capture;
using namespace ws::capture::annot;
using namespace Qt::StringLiterals;

namespace {

QImage noise(QSize size, quint64 seed)
{
    quint64 state = seed;
    QImage image(size, QImage::Format_RGB32);
    for (int y = 0; y < size.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            quint64 z = (state += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            line[x] = 0xff000000u | QRgb((z ^ (z >> 31)) & 0xffffffu);
        }
    }
    return image;
}

int differing(const QImage& a, const QImage& b)
{
    if (a.size() != b.size() || a.format() != b.format())
        return -1;
    int count = 0;
    for (int y = 0; y < a.height(); ++y) {
        const auto* x = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const auto* w = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int i = 0; i < a.width(); ++i)
            count += x[i] != w[i];
    }
    return count;
}

// A project of `base` with one red arrow.
QByteArray arrowProject(const QImage& base, QRect crop = {})
{
    Document doc;
    doc.canvas = base.size();
    doc.crop = crop.isNull() ? QRect(QPoint(0, 0), base.size()) : crop;
    doc.dpr = 1.5;
    Item arrow;
    arrow.id = 1;
    arrow.seq = 1;
    arrow.kind = Kind::Arrow;
    arrow.points = {QPointF(30.5, 30.5), QPointF(160.5, 90.5)};
    arrow.style.width = 6;
    doc.items.append(arrow);
    doc.nextId = 2;
    doc.nextSeq = 2;
    return writeProject(doc, base);
}

struct Calls {
    QList<QImage> copied;
    QList<QByteArray> copiedProjects;
    QList<qint64> touched;
    QList<QImage> recorded;
    QList<QByteArray> recordedProjects;
    QList<QImage> hung;
    QList<QByteArray> hungProjects;
    QList<QImage> saved;
    QList<QString> savedPaths;
    int savePickers = 0;
    QList<QImage> pinned;
    QList<QPoint> pinnedAt;
    QList<QString> styles;
    QList<QStringList> lastTools;
    int closed = 0;
    QList<bool> cloaks;
    int shows = 0;
};

// An editor with its hooks recording, over a history of one entry.
struct Rig {
    explicit Rig(QSize picture = QSize(400, 300), bool project = true, bool exists = true)
        : base(noise(picture, 5))
    {
        original = project ? arrowProject(base) : QByteArray();
        CaptureEditor::Hooks hooks;
        hooks.project = [this](qint64) { return original; };
        hooks.picture = [this](qint64) { return base; };
        hooks.exists = [exists](qint64) { return exists; };
        hooks.copy = [this](const QImage& image, const QByteArray& p) {
            calls.copied.append(image);
            calls.copiedProjects.append(p);
        };
        hooks.copyOriginal = [this](qint64 id) { calls.touched.append(id); };
        hooks.record = [this](const QImage& image, const QByteArray& p) {
            calls.recorded.append(image);
            calls.recordedProjects.append(p);
        };
        hooks.hang = [this](const QImage& image, const QByteArray& p) {
            calls.hung.append(image);
            calls.hungProjects.append(p);
        };
        hooks.save = [this](const QImage& image, const PictureTarget& target) {
            const auto& path = target.path;
            calls.saved.append(image);
            calls.savedPaths.append(path);
        };
        hooks.chooseSavePath = [this](QQuickWindow*, const QImage&) { ++calls.savePickers; return PictureTarget {savePath}; };
        hooks.pin = [this](const QImage& image, const QByteArray&, QPoint at) {
            calls.pinned.append(image);
            calls.pinnedAt.append(at);
        };
        hooks.styles = [] { return QString(); };
        hooks.stylesChanged = [this](const QString& json) { calls.styles.append(json); };
        hooks.lastTools = [this] { return lastTools; };
        hooks.lastToolsChanged = [this](const QStringList& names) {
            lastTools = names;
            calls.lastTools.append(names);
        };
        hooks.closed = [this] { ++calls.closed; };
        editor.setHooks(std::move(hooks));
        // A window of 1000 x 700 at 150 %: Qt's real buffer scale is exactly 1.5 there.
        editor.setMetrics(QSize(1000, 700), 1.5);
    }

    QString savePath = u"C:/chosen/capture.png"_s; // intercepted by the save hook; no file is written
    QStringList lastTools;

    // The window position (logical) of a device pixel inside an image pixel: Qt's
    // logical positions are whole device pixels over the scale (1.5 here).
    QPointF at(QPoint pixel) const
    {
        const double zoom = editor.zoom();
        const int half = int(zoom / 2);
        const QPoint device = editor.viewportDevice().topLeft() + editor.originDevice()
            + QPoint(int(std::lround(pixel.x() * zoom)) + half, int(std::lround(pixel.y() * zoom)) + half);
        return QPointF(device.x() / 1.5, device.y() / 1.5);
    }
    void click(QPoint pixel, int modifiers = 0)
    {
        const QPointF p = at(pixel);
        editor.mousePressed(p.x(), p.y(), Qt::LeftButton, modifiers);
        editor.mouseReleased(p.x(), p.y(), Qt::LeftButton);
    }
    void drag(QPoint from, QPoint to, int modifiers = 0)
    {
        const QPointF a = at(from);
        editor.mousePressed(a.x(), a.y(), Qt::LeftButton, modifiers);
        for (int i = 1; i <= 6; ++i) {
            const QPointF p = at(from + (to - from) * i / 6);
            editor.mouseMoved(p.x(), p.y(), modifiers);
        }
        const QPointF b = at(to);
        editor.mouseReleased(b.x(), b.y(), Qt::LeftButton);
    }
    int toolIndex(Kind kind) const
    {
        const QList<ToolInfo>& list = tools();
        for (qsizetype i = 0; i < list.size(); ++i) {
            if (list[i].kind == kind)
                return int(i);
        }
        return -1;
    }

    QImage base;
    QByteArray original;
    Calls calls;
    CaptureEditor editor;
};

} // namespace

// A pin on a hidden window that is sent keys the way Windows does.
struct PinRig {
    std::unique_ptr<PinWindow> pin;
    int copies = 0, saves = 0, closes = 0;
    PinRig()
    {
        PinWindow::Host host;
        host.closed = [this](PinWindow*) { ++closes; };
        host.menu = [](PinWindow*, POINT) {};
        host.copy = [this](PinWindow*) { ++copies; };
        host.save = [this](PinWindow*) { ++saves; };
        host.dark = [] { return false; };
        pin = std::make_unique<PinWindow>(noise(QSize(200, 100), 3), QPoint(300, 300), host);
        if (pin->hwnd())
            pin->setShown(false); // sent messages reach it all the same
    }
    ~PinRig()
    {
        if (pin->hwnd())
            pin->close();
    }
    LRESULT key(WPARAM vk, UINT message = WM_KEYDOWN) { return ::SendMessageW(pin->hwnd(), message, vk, 0); }
    // The thread's keyboard table is what GetKeyState reads while a message is sent from it.
    bool setModifiers(bool ctrl, bool shift, bool alt)
    {
        BYTE state[256] {};
        ::GetKeyboardState(state);
        state[VK_CONTROL] = ctrl ? 0x80 : 0;
        state[VK_SHIFT] = shift ? 0x80 : 0;
        state[VK_MENU] = alt ? 0x80 : 0;
        ::SetKeyboardState(state);
        return (::GetKeyState(VK_CONTROL) < 0) == ctrl && (::GetKeyState(VK_SHIFT) < 0) == shift
            && (::GetKeyState(VK_MENU) < 0) == alt;
    }
};

class TestEditor : public QObject {
    Q_OBJECT

private slots:
    void exitRules()
    {
        using namespace editview;
        // A history entry: changed, a new entry; unchanged, the original again.
        QCOMPARE(planDone(Origin::History, true, true).exit, Exit::NewEntry);
        QCOMPARE(planDone(Origin::History, false, true).exit, Exit::TouchOriginal);
        QCOMPARE(planDone(Origin::History, false, false).exit, Exit::NewEntry); // it was deleted meanwhile
        QVERIFY(!planDone(Origin::History, true, true).record);
        // A pin: 完成 hands over a changed picture, and the history gets it too.
        const ExitPlan changed = planDone(Origin::Pin, true, true);
        QCOMPARE(changed.exit, Exit::ReplacePin);
        QVERIFY(changed.record);
        QCOMPARE(planDone(Origin::Pin, false, true).exit, Exit::Close);
        QCOMPARE(planDone(Origin::Pin, true, false).exit, Exit::NewEntry); // closed meanwhile
        QCOMPARE(planDone(Origin::Fresh, false, false).exit, Exit::NewEntry);
        // Lent by another plugin (picture_edit): 完成 always hands it back, changed or not, and the history gets nothing.
        QCOMPARE(planDone(Origin::Owner, true, true).exit, Exit::HandBack);
        QCOMPARE(planDone(Origin::Owner, false, true).exit, Exit::HandBack);
        QVERIFY(!planDone(Origin::Owner, true, true).record);
        // Clothesline: Enter copies (new entry when modified, original when unchanged) without altering the card on the line.
        QCOMPARE(planDone(Origin::Line, true, true).exit, Exit::NewEntry);
        QCOMPARE(planDone(Origin::Line, false, true).exit, Exit::TouchOriginal);
        QCOMPARE(planDone(Origin::Line, false, false).exit, Exit::NewEntry);
        QVERIFY(!planDone(Origin::Line, true, true).record);
    }

    // A picture opened from the clothesline (openLine): F4 / Hang replaces that
    // card in place with all annotations preserved, HangNew hangs a separate
    // copy, and Enter copies to the clipboard without mutating the card on the line.
    void linePictureUpdatesInPlaceOrCopiesCleanly()
    {
        Rig rig;
        rig.editor.setLineAvailable(true);
        bool cardAlive = true;
        int copiedOriginal = 0;
        QList<QImage> replaced;
        QList<QByteArray> replacedProjects;
        QList<bool> replacedChanged;
        auto target = [&] {
            CaptureEditor::LineTarget line;
            line.image = rig.base;
            line.project = rig.original;
            line.alive = [&] { return cardAlive; };
            line.copyOriginal = [&] { ++copiedOriginal; };
            line.replace = [&](const QImage& image, const QByteArray& project, bool changed) {
                replaced.append(image);
                replacedProjects.append(project);
                replacedChanged.append(changed);
            };
            return line;
        };

        // 1) Draw a rectangle and text box on top of the existing arrow, then press Hang (F4):
        // updates in place with all annotations kept, does not hang a duplicate, does not touch clipboard.
        QVERIFY(rig.editor.openLine(target()));
        QVERIFY(rig.editor.isOpen());
        QVERIFY(rig.editor.fromLine());
        QVERIFY(!rig.editor.fromPin());
        QVERIFY(rig.editor.hangable());
        QCOMPARE(rig.editor.copyText(), u"复制"_s);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(1));

        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(200, 80), QPoint(320, 180));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Text));
        rig.click(QPoint(220, 210));
        rig.editor.model()->commitText(u"待办备注"_s);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(3));

        rig.editor.act(int(CaptureSession::Action::Hang));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(replaced.size(), qsizetype(1));
        QVERIFY(replacedChanged[0]);
        QVERIFY(rig.calls.hung.isEmpty());
        QVERIFY(rig.calls.copied.isEmpty());
        QString error;
        const std::optional<Project> saved = readProject(replacedProjects[0], &error);
        QVERIFY2(saved.has_value(), qPrintable(error));
        QCOMPARE(saved->doc.items.size(), qsizetype(3));

        // 2) Unchanged Hang reports changed=false so the host can just peek the card without rewriting files.
        QVERIFY(rig.editor.openLine(target()));
        rig.editor.act(int(CaptureSession::Action::Hang));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(replaced.size(), qsizetype(2));
        QVERIFY(!replacedChanged[1]);

        // 3) HangNew (right-clicking the hanger button) hangs a brand-new card instead of replacing.
        QVERIFY(rig.editor.openLine(target()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(40, 150), QPoint(140, 220));
        rig.editor.act(int(CaptureSession::Action::HangNew));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(replaced.size(), qsizetype(2));
        QCOMPARE(rig.calls.hung.size(), qsizetype(1));

        // 4) Enter with modifications copies to the clipboard without mutating the card on the line.
        QVERIFY(rig.editor.openLine(target()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(40, 150), QPoint(140, 220));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(replaced.size(), qsizetype(2));
        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        QCOMPARE(copiedOriginal, 0);

        // 5) Unchanged Enter while the card is still on the line copies the original via LineTarget::copyOriginal.
        QVERIFY(rig.editor.openLine(target()));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QCOMPARE(copiedOriginal, 1);
        QCOMPARE(rig.calls.copied.size(), qsizetype(1));

        // 6) Unchanged Enter when the card was removed meanwhile falls back to copying the composed image.
        cardAlive = false;
        QVERIFY(rig.editor.openLine(target()));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QCOMPARE(copiedOriginal, 1);
        QCOMPARE(rig.calls.copied.size(), qsizetype(2));
        cardAlive = true;

        // 7) Deleting all annotations and pressing Hang produces an empty project so old .wsedit is cleared.
        QVERIFY(rig.editor.openLine(target()));
        rig.click(QPoint(95, 60)); // select the arrow
        QVERIFY(rig.editor.keyPressed(Qt::Key_Delete, 0));
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(0));
        rig.editor.act(int(CaptureSession::Action::Hang));
        QCOMPARE(replaced.size(), qsizetype(3));
        QVERIFY(replacedChanged[2]);
        QVERIFY(replacedProjects[2].isEmpty());

        // 8) Opening a history entry resets fromLine so Hang hangs a new card as before.
        QVERIFY(rig.editor.openHistory(7));
        QVERIFY(!rig.editor.fromLine());
        rig.editor.act(int(CaptureSession::Action::Hang));
        QCOMPARE(rig.calls.hung.size(), qsizetype(2));
    }

    // A picture another plugin lent (the host's picture_edit): Enter, the
    // button and Ctrl+S all hand the picture and its project back to it;
    // nothing goes to the clipboard, the history or a file. Closing any other
    // way tells the owner so, once.
    void lentPictureGoesBackToItsOwner()
    {
        Rig rig;
        QList<QImage> back;
        QList<QByteArray> backProjects;
        int gaveUp = 0;
        auto owner = [&] {
            CaptureEditor::OwnerTarget target;
            target.finished = [&](const QImage& image, const QByteArray& project) {
                back.append(image);
                backProjects.append(project);
            };
            target.closed = [&] { ++gaveUp; };
            return target;
        };
        // With a project: it opens on the project's base and annotations.
        QVERIFY(rig.editor.openOwned(QImage(), rig.original, owner()));
        QVERIFY(rig.editor.isOpen());
        QVERIFY(!rig.editor.fromPin());
        QCOMPARE(rig.editor.copyText(), u"完成"_s);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(1));
        // Unchanged Enter still hands it back: the owner may have no drawn picture yet.
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(back.size(), qsizetype(1));
        QCOMPARE(back[0].size(), rig.base.size());
        QCOMPARE(gaveUp, 0);
        QString error;
        std::optional<Project> project = readProject(backProjects[0], &error);
        QVERIFY2(project.has_value(), qPrintable(error));
        QCOMPARE(project->doc.items.size(), qsizetype(1));
        QCOMPARE(differing(project->base, rig.base), 0);
        QVERIFY(rig.calls.copied.isEmpty() && rig.calls.touched.isEmpty() && rig.calls.recorded.isEmpty());

        // Ctrl+S is 完成 too: no file dialog, no file, no history entry.
        QVERIFY(rig.editor.openOwned(QImage(), rig.original, owner()));
        rig.click(QPoint(95, 60));
        rig.editor.model()->setPanel({{u"color"_s, u"#1E88E5"_s}});
        rig.editor.act(int(ws::capture::CaptureSession::Action::Save));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(back.size(), qsizetype(2));
        QVERIFY(differing(back[1], back[0]) > 0);
        QCOMPARE(rig.calls.savePickers, 0);
        QVERIFY(rig.calls.saved.isEmpty() && rig.calls.recorded.isEmpty() && rig.calls.copied.isEmpty());
        QCOMPARE(gaveUp, 0);

        // A plain picture, nothing drawn: the project comes back all the same (an empty document over it).
        QVERIFY(rig.editor.openOwned(rig.base, {}, owner()));
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(0));
        rig.editor.act(0);
        QCOMPARE(back.size(), qsizetype(3));
        QCOMPARE(differing(back[2], rig.base), 0);
        project = readProject(backProjects[2], &error);
        QVERIFY2(project.has_value(), qPrintable(error));
        QCOMPARE(project->doc.items.size(), qsizetype(0));
        QCOMPARE(differing(project->base, rig.base), 0);

        // Esc: nothing handed over, the owner told once.
        QVERIFY(rig.editor.openOwned(rig.base, {}, owner()));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(back.size(), qsizetype(3));
        QCOMPARE(gaveUp, 1);

        // Another picture opened over it: the first owner is told, the second is not.
        QVERIFY(rig.editor.openOwned(rig.base, {}, owner()));
        QVERIFY(rig.editor.openHistory(7));
        QCOMPARE(gaveUp, 2);
        QCOMPARE(rig.editor.copyText(), u"复制"_s);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QCOMPARE(gaveUp, 2);
        QCOMPARE(back.size(), qsizetype(3));

        // Neither a picture nor a project that can be read: not opened, the owner not called.
        QVERIFY(!rig.editor.openOwned(QImage(), QByteArray("not a project"), owner()));
        QCOMPARE(gaveUp, 2);
    }

    void windowForAPin()
    {
        using namespace editview;
        const QRect work(0, 0, 2560, 1400);
        // With room: the canvas lands exactly where the picture was.
        WindowPlace place = placeForPin(QRect(800, 600, 400, 300), QPoint(300, 200), QSize(1000, 700), work);
        QCOMPARE(place.topLeft, QPoint(500, 400));
        QVERIFY(place.exact);
        // Too near the top left: moved in, and told it is no longer exact.
        place = placeForPin(QRect(100, 80, 400, 300), QPoint(300, 200), QSize(1000, 700), work);
        QCOMPARE(place.topLeft, QPoint(0, 0));
        QVERIFY(!place.exact);
        // Too near the bottom right.
        place = placeForPin(QRect(2400, 1300, 400, 300), QPoint(300, 200), QSize(1000, 700), work);
        QCOMPARE(place.topLeft, QPoint(1560, 700));
        QVERIFY(!place.exact);
        // A window larger than the work area: its top left stays at the area's.
        place = placeForPin(QRect(10, 10, 100, 100), QPoint(0, 0), QSize(3000, 2000), work);
        QCOMPARE(place.topLeft, QPoint(0, 0));
    }

    // Pin editing: the canvas window adapts strictly to the picture (+ inset),
    // and the toolbar/style panel floats in its own window above, below, or inside.
    void pinWindowLayout()
    {
        using namespace editview;
        const QRect work(0, 0, 2560, 1400); // physical, at 150 %
        const QRect room = work.adjusted(-2, -2, 2, 2); // the insets may lie past it
        QCOMPARE(pinInset(1.0), 1);
        QCOMPARE(pinInset(1.25), 1);
        QCOMPARE(pinInset(1.5), 2);
        // A narrow pin with room: canvas window fits the picture ONLY (not stretched by chrome);
        // the floating bar sits above it with an 8 logical px (12 device px) gap.
        const QRect pin(1000, 600, 300, 200);
        PinLayout layout = pinLayout(pin, 1.5, 84, 660, 8, work);
        QCOMPARE(layout.window, QSize(204, 136)); // ceil(304/1.5)=203->204, ceil(204/1.5)=136 (whole device px)
        QCOMPARE(layout.barWindow, QSize(660, 84));
        QVERIFY(!layout.below);
        QVERIFY(!layout.inside);
        QRect view = pinViewport(QSize(306, 204), pin.size(), 2);
        QCOMPARE(view, QRect(3, 2, 300, 200));
        WindowPlace place = placeForPin(pin, view.topLeft(), QSize(306, 204), room);
        QCOMPARE(place.topLeft, QPoint(997, 598));
        QVERIFY(place.exact);
        QCOMPARE(layout.barTopLeft, QPoint(655, 598 - 12 - 126)); // centred over canvas, 12 px above
        // No room above: the bar flips below the canvas, canvas stays exact on the pin.
        const QRect high(1000, 50, 300, 200);
        layout = pinLayout(high, 1.5, 84, 660, 8, work);
        QVERIFY(layout.below);
        QVERIFY(!layout.inside);
        QCOMPARE(layout.window, QSize(204, 136));
        place = placeForPin(high, view.topLeft(), QSize(306, 204), room);
        QCOMPARE(place.topLeft, QPoint(997, 48));
        QVERIFY(place.exact);
        QCOMPARE(layout.barTopLeft, QPoint(655, 48 + 204 + 12));
        // At the bottom of the work area: bar above, canvas exact.
        const QRect low(1000, 1250, 300, 150);
        layout = pinLayout(low, 1.5, 84, 660, 8, work);
        QVERIFY(!layout.below);
        QVERIFY(!layout.inside);
        // Near the right edge, bar wider than pin: canvas stays on the pin, bar clamps inside work.
        const QRect right(2400, 600, 150, 100);
        layout = pinLayout(right, 1.5, 84, 660, 8, work);
        QCOMPARE(layout.window, QSize(104, 70));
        QCOMPARE(layout.barTopLeft.x() + 990, work.right() + 1);
        view = pinViewport(QSize(156, 105), right.size(), 2);
        place = placeForPin(right, view.topLeft(), QSize(156, 105), room);
        QVERIFY(place.exact);
        // Near the left edge likewise: bar clamps to work.left().
        layout = pinLayout(QRect(10, 600, 150, 100), 1.5, 84, 660, 8, work);
        QCOMPARE(layout.barTopLeft.x(), work.left());
        // A pin wider than the bar: canvas window fits the picture; bar stays compact and centred.
        layout = pinLayout(QRect(100, 600, 1200, 300), 1.5, 84, 660, 8, work);
        QCOMPARE(layout.window, QSize(804, 204));
        QCOMPARE(layout.barWindow, QSize(660, 84));
        // As tall as the work area: canvas clamped to work area height and scrolls; bar floats inside top.
        const QRect tall(1000, 0, 300, 1400);
        layout = pinLayout(tall, 1.5, 84, 660, 8, work);
        QCOMPARE(layout.window, QSize(204, 932));
        QVERIFY(layout.below);
        QVERIFY(layout.inside);
        QCOMPARE(layout.barTopLeft.y(), work.top() + 12);
        view = pinViewport(QSize(306, 1398), tall.size(), 2);
        QVERIFY(view.height() < 1400);
        QVERIFY(view.y() >= 2 && view.y() + view.height() <= 1398 - 2);
        // Tiny pin at 100 % and whole device px at 100 % and 125 % too.
        QCOMPARE(pinLayout(QRect(500, 400, 40, 30), 1.0, 84, 660, 8, QRect(0, 0, 1920, 1040)).window, QSize(42, 32));
        QCOMPARE(pinLayout(pin, 1.0, 84, 660, 8, QRect(0, 0, 1920, 1040)).window, QSize(302, 202));
        QCOMPARE(pinLayout(pin, 1.25, 84, 660, 8, QRect(0, 0, 2400, 1300)).window, QSize(244, 164));
    }

    void pinKeysInPlace()
    {
        const QImage picture = noise(QSize(300, 200), 9);
        bool shown = true;
        int replaced = 0;
        Rig rig; // 1000 x 700 at 150 %
        auto makeTarget = [&] {
            CaptureEditor::PinTarget target;
            target.image = picture;
            target.picture = QRect(500, 400, 300, 200);
            target.zoom = 1.0;
            target.alive = [] { return true; };
            target.setShown = [&shown](bool on) { shown = on; };
            target.replace = [&replaced](const QImage&, const QByteArray&) { ++replaced; };
            return target;
        };
        QVERIFY(!rig.editor.pinMode());
        QSignalSpy layouts(&rig.editor, &CaptureEditor::layoutChanged);
        QVERIFY(rig.editor.openPin(makeTarget()));
        QVERIFY(rig.editor.pinMode());
        QVERIFY(layouts.count() >= 1);
        // No title bar or band in the canvas window: picture only (+ inset).
        QCOMPARE(rig.editor.topHeight(), 0);
        QCOMPARE(rig.editor.bottomHeight(), 0);
        QCOMPARE(rig.editor.viewportDevice().size(), QSize(300, 200));
        QCOMPARE(rig.editor.originDevice(), QPoint(0, 0));
        // E switches to ellipse; Esc exits the active tool first (#415), next Esc leaves the pin as it was.
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(30, 30), QPoint(120, 90));
        QVERIFY(rig.editor.model()->modified());
        QVERIFY(rig.editor.keyPressed(Qt::Key_E, 0));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Ellipse));
        QVERIFY(rig.editor.isOpen());
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QCOMPARE(rig.editor.model()->tool(), -1);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());
        QVERIFY(shown);
        QCOMPARE(replaced, 0);
        // The pin's 编辑 key, when the editor has no use for it, is 完成.
        CaptureKeys keys;
        keys.set(KeyAction::PinEdit, QKeyCombination(Qt::Key_F2));
        rig.editor.setKeys(keys);
        QVERIFY(rig.editor.openPin(makeTarget()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(30, 30), QPoint(120, 90));
        QVERIFY(rig.editor.keyPressed(Qt::Key_F2, 0));
        QCOMPARE(replaced, 1);
        QVERIFY(!rig.editor.isOpen());
        // What the key list says of it: the editor's own keys never finish, the others do.
        QCOMPARE(rig.editor.pinEditKeyText(), u"F2"_s);
        QVERIFY(rig.editor.pinEditFinishes());
        for (const QKeyCombination taken : {QKeyCombination(Qt::Key_E), QKeyCombination(Qt::Key_I), QKeyCombination(Qt::Key_3),
                 QKeyCombination(Qt::ShiftModifier, Qt::Key_B), QKeyCombination(Qt::ControlModifier, Qt::Key_D),
                 QKeyCombination(Qt::Key_Space), QKeyCombination(Qt::Key_Z), QKeyCombination(Qt::ControlModifier, Qt::Key_S)})
            QVERIFY2(rig.editor.editorTakes(taken), qPrintable(QKeySequence(taken).toString()));
        for (const QKeyCombination free : {QKeyCombination(Qt::Key_F2), QKeyCombination(Qt::Key_Q), QKeyCombination(Qt::Key_O),
                 QKeyCombination(Qt::ControlModifier, Qt::Key_K), QKeyCombination(Qt::AltModifier, Qt::Key_E)})
            QVERIFY2(!rig.editor.editorTakes(free), qPrintable(QKeySequence(free).toString()));
        QSignalSpy keysTold(&rig.editor, &CaptureEditor::keysChanged);
        keys.set(KeyAction::PinEdit, QKeyCombination(Qt::Key_E)); // the default: the ellipse here
        rig.editor.setKeys(keys);
        QCOMPARE(keysTold.count(), 1);
        QVERIFY(!rig.editor.pinEditFinishes());
        keys.set(KeyAction::PinEdit, QKeyCombination(Qt::Key_Q));
        rig.editor.setKeys(keys);
        QVERIFY(rig.editor.openPin(makeTarget()));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Q, 0)); // nothing changed: just closed
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(replaced, 1);
        keys.set(KeyAction::PinEdit, QKeyCombination(Qt::Key_F2));
        rig.editor.setKeys(keys);
        // Not a key of an ordinary editing window.
        QVERIFY(rig.editor.openHistory(1));
        QVERIFY(!rig.editor.pinMode());
        QCOMPARE(rig.editor.topHeight(), CaptureEditor::kTitleHeight + CaptureEditor::kToolbarRow);
        QVERIFY(!rig.editor.keyPressed(Qt::Key_F2, 0));
        QVERIFY(rig.editor.isOpen());
    }

    // 编辑 set to Space, which in the editor is held to drag the picture: a
    // tap of it is the key again (完成), a drag or a long hold is not.
    void theSpaceBarAsThePinsEditKey()
    {
        const QImage picture = noise(QSize(300, 200), 9);
        Rig rig;
        const auto makeTarget = [&] {
            CaptureEditor::PinTarget target;
            target.image = picture;
            target.picture = QRect(500, 400, 300, 200);
            target.zoom = 1.0;
            target.alive = [] { return true; };
            target.setShown = [](bool) {};
            target.replace = [](const QImage&, const QByteArray&) {};
            return target;
        };
        CaptureKeys keys;
        keys.set(KeyAction::PinEdit, QKeyCombination(Qt::Key_Space));
        rig.editor.setKeys(keys);
        QVERIFY(rig.editor.openPin(makeTarget()));
        QVERIFY(rig.editor.pinEditFinishes());
        rig.editor.spaceReleased(); // the press that opened it was the pin's
        QVERIFY(rig.editor.isOpen());
        rig.editor.spaceHeld(true);
        rig.editor.mousePressed(500, 400, Qt::LeftButton, 0);
        rig.editor.mouseReleased(500, 400, Qt::LeftButton);
        rig.editor.spaceReleased();
        QVERIFY(rig.editor.isOpen());
        rig.editor.spaceHeld(true);
        QTest::qWait(700);
        rig.editor.spaceReleased();
        QVERIFY(rig.editor.isOpen());
        rig.editor.spaceHeld(true, Qt::ControlModifier); // not the key set
        rig.editor.spaceReleased();
        QVERIFY(rig.editor.isOpen());
        rig.editor.spaceHeld(true);
        rig.editor.spaceHeld(false); // the window lost the keyboard: no tap
        QVERIFY(rig.editor.isOpen());
        rig.editor.spaceHeld(true);
        rig.editor.spaceReleased();
        QVERIFY(!rig.editor.isOpen());

        // Where Space is not the 编辑 key, a tap of it does nothing.
        rig.editor.setKeys(CaptureKeys());
        QVERIFY(rig.editor.openPin(makeTarget()));
        rig.editor.spaceHeld(true);
        rig.editor.spaceReleased();
        QVERIFY(rig.editor.isOpen());
    }

    void aPinsWindowSitsOnThePin()
    {
        QQuickWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.resize(1000, 700);
        QQuickWindow barWindow;
        barWindow.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
        barWindow.resize(500, 84);
        Rig rig(QSize(200, 120), false);
        const QImage picture = noise(QSize(300, 200), 9);
        const QScreen* screen = QGuiApplication::primaryScreen();
        const qreal dpr = screen->devicePixelRatio();
        const QRect avail = screen->availableGeometry();
        const QRect work(avail.topLeft(), QSize(qRound(avail.width() * dpr), qRound(avail.height() * dpr)));
        if (work.width() < 700 || work.height() < 500)
            QSKIP("the screen is too small for the layout tested here");
        CaptureEditor::Hooks hooks;
        hooks.picture = [&rig](qint64) { return rig.base; };
        QList<bool> modes;
        QList<bool> cloaks;
        hooks.window.show = [](QQuickWindow* w) { w->show(); };
        hooks.window.showNoActivate = [](QQuickWindow* w) { w->show(); };
        hooks.window.cloak = [&cloaks, &window](QQuickWindow* w, bool on) {
            if (w == &window)
                cloaks.append(on);
        };
        hooks.window.pinMode = [&modes](QQuickWindow*, bool on) { modes.append(on); };
        // The window's place on the screen as Qt keeps it (the offscreen platform has no native frame).
        hooks.window.nativeRect = [](QQuickWindow* w) {
            const qreal d = w->devicePixelRatio();
            return QRect(QPoint(qRound(w->x() * d), qRound(w->y() * d)), QSize(qRound(w->width() * d), qRound(w->height() * d)));
        };
        hooks.window.moveTo = [](QQuickWindow* w, QPoint at) {
            const qreal d = w->devicePixelRatio();
            w->setPosition(qRound(at.x() / d), qRound(at.y() / d));
        };
        QPoint cursor;
        hooks.window.cursor = [&cursor] { return cursor; };
        rig.editor.setHooks(hooks);
        rig.editor.attach(&window);
        rig.editor.attachPinBar(&barWindow);
        rig.editor.setChromeWidth(500); // what QML's rows would ask for
        QPoint pinAt;
        int moveCount = 0;
        bool shown = true;
        auto open = [&](QPoint at, const QImage& img = QImage(), double zoom = 1.0) {
            const QImage use = img.isNull() ? picture : img;
            CaptureEditor::PinTarget target;
            target.image = use;
            target.picture = QRect(work.topLeft() + at, editview::shownSize(use.size(), zoom));
            target.zoom = zoom;
            target.alive = [] { return true; };
            target.setShown = [&shown](bool on) { shown = on; };
            target.replace = [](const QImage&, const QByteArray&) {};
            pinAt = target.picture.topLeft();
            target.moveTo = [&pinAt, &moveCount](QPoint to) {
                pinAt = to;
                ++moveCount;
            };
            return rig.editor.openPin(target);
        };

        // Room above: canvas window fits the picture ONLY (not stretched to chromeWidth),
        // floating bar sits above it at chromeWidth, canvas on the pin.
        QVERIFY(open(QPoint(200, 300)));
        QCOMPARE(modes, QList<bool> {true});
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const editview::PinLayout expected = editview::pinLayout(QRect(work.topLeft() + QPoint(200, 300), picture.size()), dpr,
            CaptureEditor::kPinToolbarRow + CaptureEditor::kPinStripHeight, 500, CaptureEditor::kPinBarGap, work);
        QCOMPARE(window.size(), expected.window);
        QVERIFY(window.width() < barWindow.width()); // canvas is NOT stretched by the toolbar
        QCOMPARE(barWindow.size(), expected.barWindow);
        QVERIFY(barWindow.isVisible());
        QVERIFY(!rig.editor.toolbarBelow());
        QCOMPARE(rig.editor.viewportDevice().size(), picture.size());
        QCOMPARE(hooks.window.nativeRect(&window).topLeft() + rig.editor.imageInWindow(), work.topLeft() + QPoint(200, 300));
        QVERIFY(hooks.window.nativeRect(&barWindow).bottom() < hooks.window.nativeRect(&window).top());
        // Shown (uncloaked) once laid out, and only then the pin hidden.
        QTRY_VERIFY_WITH_TIMEOUT(!shown, 3000);
        QVERIFY(!cloaks.isEmpty());
        QCOMPARE(cloaks.first(), true);
        QCOMPARE(cloaks.last(), false);
        // Widening chromeWidth (e.g. selecting a wider tool panel) widens ONLY the bar, never the canvas.
        const QSize canvasBeforeWiden = window.size();
        rig.editor.setChromeWidth(620);
        QTRY_COMPARE_WITH_TIMEOUT(barWindow.width(), 620, 1000);
        QCOMPARE(window.size(), canvasBeforeWiden);
        rig.editor.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);
        QVERIFY(!barWindow.isVisible());
        QVERIFY(shown);

        // No room above: the floating bar flips below, canvas stays exact on the pin.
        rig.editor.setChromeWidth(500);
        QVERIFY(open(QPoint(200, 20)));
        QVERIFY(rig.editor.toolbarBelow());
        QCOMPARE(rig.editor.topHeight(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!shown, 3000);
        QCOMPARE(hooks.window.nativeRect(&window).topLeft() + rig.editor.imageInWindow(), work.topLeft() + QPoint(200, 20));
        QVERIFY(hooks.window.nativeRect(&barWindow).top() > hooks.window.nativeRect(&window).bottom());
        rig.editor.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);

        // Zooming in pin mode adapts the canvas window size to the zoomed picture (and repositions the bar)
        // without moving the underlying pin when not dragged.
        moveCount = 0;
        QVERIFY(open(QPoint(200, 300)));
        QTRY_VERIFY_WITH_TIMEOUT(!shown, 3000);
        const QSize at100 = window.size();
        rig.editor.zoomTo(2.0);
        QCOMPARE(rig.editor.zoom(), 2.0);
        QVERIFY(window.width() > at100.width());
        QVERIFY(window.height() > at100.height());
        QCOMPARE(rig.editor.viewportDevice().size(), QSize(600, 400));
        QVERIFY(!hooks.window.nativeRect(&barWindow).intersects(hooks.window.nativeRect(&window)));
        rig.editor.zoomTo(0.5);
        QCOMPARE(rig.editor.zoom(), 0.5);
        QVERIFY(window.width() < at100.width());
        QVERIFY(window.height() < at100.height());
        QCOMPARE(rig.editor.viewportDevice().size(), QSize(150, 100));
        // Z on a zoomed small pin returns to 100% and restores the 100% window size.
        rig.editor.toggleFit();
        QCOMPARE(rig.editor.zoom(), 1.0);
        QCOMPARE(window.size(), at100);
        rig.editor.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);
        QCOMPARE(moveCount, 0);

        // A large pin opened shrunk (e.g. 30 %): pressing Z expands the canvas window to 100 % / fit-to-screen.
        const QImage big = noise(QSize(1200, 800), 13);
        QVERIFY(open(QPoint(200, 300), big, 0.3));
        QTRY_VERIFY_WITH_TIMEOUT(!shown, 3000);
        const QSize shrunkSize = window.size();
        rig.editor.toggleFit();
        QVERIFY(rig.editor.zoom() > 0.5);
        QVERIFY(window.width() > shrunkSize.width());
        QVERIFY(window.height() > shrunkSize.height());
        rig.editor.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);

        // The band dragged: both windows go along to the pixel; let go of, the
        // pin is where the canvas is, also when there was no room for all of
        // it there. A click moves nothing.
        const auto canvasAt = [&] { return hooks.window.nativeRect(&window).topLeft() + rig.editor.imageInWindow(); };
        QVERIFY(open(QPoint(200, 300)));
        QTRY_VERIFY_WITH_TIMEOUT(!shown, 3000);
        const QPoint start = canvasAt();
        const QPoint barStart = hooks.window.nativeRect(&barWindow).topLeft();
        cursor = QPoint(5000, 70);
        rig.editor.bandPressed();
        rig.editor.bandReleased();
        QCOMPARE(pinAt, start);
        rig.editor.bandPressed();
        cursor += QPoint(-60, -30);
        rig.editor.bandDragged();
        QCOMPARE(canvasAt(), start + QPoint(-60, -30));
        QCOMPARE(hooks.window.nativeRect(&barWindow).topLeft(), barStart + QPoint(-60, -30));
        QCOMPARE(pinAt, start); // told once, at the end
        rig.editor.bandReleased();
        QCOMPARE(pinAt, start + QPoint(-60, -30));
        cursor += QPoint(500, 500);
        rig.editor.bandDragged(); // let go of already
        QCOMPARE(canvasAt(), pinAt);
        rig.editor.bandPressed();
        cursor += QPoint(4000, 0);
        rig.editor.bandDragged();
        rig.editor.bandReleased();
        QCOMPARE(pinAt, canvasAt());
        QVERIFY(work.contains(QRect(pinAt, picture.size())));
        rig.editor.close(); // given up: it stays where it was put
        QCOMPARE(pinAt, canvasAt());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);

        // An ordinary picture: an ordinary window again, pin bar stays hidden.
        QVERIFY(rig.editor.openHistory(1));
        QCOMPARE(modes, (QList<bool> {true, false}));
        QVERIFY(!rig.editor.pinMode());
        QVERIFY(!barWindow.isVisible());
        rig.editor.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);
    }

    void viewIsOnDevicePixels()
    {
        Rig rig(QSize(3000, 2000), false);
        QVERIFY(rig.editor.openImage(rig.base));
        // Too large for the window: fitted, the whole picture shown.
        QVERIFY(rig.editor.fitted());
        QVERIFY(rig.editor.zoom() < 1.0);
        QVERIFY(rig.editor.linear());
        QCOMPARE(rig.editor.imageSize(), QSize(3000, 2000));
        const QRectF seen = rig.editor.visible();
        QVERIFY(seen.contains(QPointF(1, 1)));
        QVERIFY(seen.right() >= 2999 && seen.bottom() >= 1999);
        // Z: 100 %, one image pixel one device pixel, nearest sampling; back to the whole.
        QVERIFY(rig.editor.keyPressed(Qt::Key_Z, 0));
        QCOMPARE(rig.editor.zoom(), 1.0);
        QVERIFY(!rig.editor.linear());
        QVERIFY(!rig.editor.fitted());
        QCOMPARE(rig.editor.zoomText(), u"100%"_s);
        // The picture's top left, in the window, is on a device pixel; a pixel is 1/1.5 logical px.
        const QPointF origin = rig.editor.contentOrigin();
        QCOMPARE(std::fmod(origin.x() * 1.5, 1.0), 0.0);
        QCOMPARE(std::fmod(origin.y() * 1.5, 1.0), 0.0);
        QCOMPARE(rig.editor.scaleX(), 1.0 / 1.5);
        QCOMPARE(rig.editor.unitX(), 1.0 / 1.5);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Z, 0));
        QVERIFY(rig.editor.fitted());
        QVERIFY(rig.editor.zoom() < 1.0);
    }

    void pixelsUnderTheMouse()
    {
        Rig rig(QSize(1200, 800), false);
        QVERIFY(rig.editor.openImage(rig.base));
        rig.editor.zoomTo(1.0);
        QCOMPARE(rig.editor.zoom(), 1.0);
        // A rectangle dragged from pixel to pixel is those pixels, at 100 %.
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(100, 120), QPoint(220, 260));
        const Item& rect = rig.editor.model()->document().items.last();
        QCOMPARE(itemBox(rect), QRect(QPoint(100, 120), QPoint(220, 260)));
        // Scrolled by the wheel and zoomed in 200 %: the same mapping.
        rig.editor.zoomTo(2.0);
        QCOMPARE(rig.editor.zoom(), 2.0);
        rig.drag(QPoint(500, 400), QPoint(560, 460));
        const Item& second = rig.editor.model()->document().items.last();
        QCOMPARE(itemBox(second), QRect(QPoint(500, 400), QPoint(560, 460)));
        // Zoomed about the pointer: the pixel under it stays under it.
        const QPointF before = rig.at(QPoint(600, 500));
        rig.editor.zoomTo(4.0, QPoint(int(std::lround(before.x() * 1.5)), int(std::lround(before.y() * 1.5))) - rig.editor.viewportDevice().topLeft());
        const QPointF after = rig.at(QPoint(600, 500));
        QVERIFY(std::abs(after.x() - before.x()) <= 3.0 / 1.5);
        QVERIFY(std::abs(after.y() - before.y()) <= 3.0 / 1.5);
        // Hit tolerances are screen sizes: the model hears of the zoom.
        rig.editor.model()->setTool(-1);
    }

    void keysAndWheelZoom()
    {
        Rig rig(QSize(1200, 800), false);
        QVERIFY(rig.editor.openImage(rig.base));
        QCOMPARE(rig.editor.zoom(), 1.0);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Plus, Qt::ControlModifier));
        QVERIFY(rig.editor.zoom() > 1.0);
        const double up = rig.editor.zoom();
        QVERIFY(rig.editor.keyPressed(Qt::Key_Minus, Qt::ControlModifier));
        QCOMPARE(rig.editor.zoom(), 1.0);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Equal, Qt::ControlModifier | Qt::KeypadModifier)); // + on a US keyboard
        QCOMPARE(rig.editor.zoom(), up);
        QVERIFY(rig.editor.keyPressed(Qt::Key_0, Qt::ControlModifier));
        QVERIFY(rig.editor.fitted());
        // Ctrl+wheel: a notch is a step, a touchpad's pieces add up.
        const QPointF p = rig.at(QPoint(300, 300));
        rig.editor.wheeled(p.x(), p.y(), 120, 0, Qt::ControlModifier);
        QVERIFY(rig.editor.zoom() > 1.0);
        const double one = rig.editor.zoom();
        rig.editor.wheeled(p.x(), p.y(), 40, 0, Qt::ControlModifier);
        rig.editor.wheeled(p.x(), p.y(), 40, 0, Qt::ControlModifier);
        QCOMPARE(rig.editor.zoom(), one);
        rig.editor.wheeled(p.x(), p.y(), 40, 0, Qt::ControlModifier);
        QVERIFY(rig.editor.zoom() > one);
        // The plain wheel scrolls (a long picture); the model's size is Alt+wheel.
        rig.editor.zoomTo(2.0);
        const QPointF before = rig.editor.contentOrigin();
        rig.editor.wheeled(p.x(), p.y(), -120, 0, 0);
        QVERIFY(rig.editor.contentOrigin().y() < before.y());
        rig.editor.wheeled(p.x(), p.y(), -120, 0, Qt::ShiftModifier);
        QVERIFY(rig.editor.contentOrigin().x() < before.x());
        // Never past the picture's edge.
        rig.editor.scrollBy(QPoint(100000, 100000));
        QCOMPARE(rig.editor.contentOrigin(), QPointF(0, rig.editor.topHeight()));
        rig.editor.scrollBy(QPoint(-100000, -100000));
        QVERIFY(rig.editor.visible().right() >= 1199.5 && rig.editor.visible().bottom() >= 799.5);
        // Space and drag moves the picture, and nothing is drawn.
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.editor.spaceHeld(true);
        QCOMPARE(rig.editor.cursorShape(), int(Qt::OpenHandCursor));
        const QPointF origin = rig.editor.contentOrigin();
        rig.editor.mousePressed(500, 400, Qt::LeftButton, 0);
        rig.editor.mouseMoved(540, 430, 0);
        rig.editor.mouseReleased(540, 430, Qt::LeftButton);
        rig.editor.spaceHeld(false);
        QVERIFY(rig.editor.contentOrigin() != origin);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(0));
    }

    void unchangedEnterCopiesTheOriginalAgain()
    {
        Rig rig;
        const QByteArray original = rig.original;
        QVERIFY(rig.editor.openHistory(7));
        QVERIFY(rig.editor.isOpen());
        QVERIFY(!rig.editor.fromPin());
        QCOMPARE(rig.editor.copyText(), u"复制"_s);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(1));
        QVERIFY(!rig.editor.model()->modified());
        // 100 % shows the entry's own picture: the compositor's, pixel for pixel.
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QCOMPARE(rig.calls.touched, (QList<qint64>{7}));
        QVERIFY(rig.calls.copied.isEmpty());
        QVERIFY(rig.calls.recorded.isEmpty());
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(rig.calls.closed, 1);
        QCOMPARE(rig.original, original); // nothing was written
    }

    void changedEnterIsANewEntry()
    {
        Rig rig;
        QVERIFY(rig.editor.openHistory(7));
        // The arrow made blue.
        rig.click(QPoint(95, 60)); // on the arrow's middle
        QCOMPARE(rig.editor.model()->selectedCount(), 1);
        rig.editor.model()->setPanel({{u"color"_s, u"#1E88E5"_s}});
        QVERIFY(rig.editor.model()->modified());
        rig.editor.act(0); // 复制
        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        QVERIFY(rig.calls.touched.isEmpty());
        QCOMPARE(rig.calls.copied[0].size(), rig.base.size());
        // The new entry's project opens with the arrow blue and the base as it was; the original is untouched.
        QString error;
        const std::optional<Project> project = readProject(rig.calls.copiedProjects[0], &error);
        QVERIFY2(project.has_value(), qPrintable(error));
        QCOMPARE(project->doc.items.size(), qsizetype(1));
        QCOMPARE(project->doc.items[0].style.color, qRgb(0x1E, 0x88, 0xE5));
        QCOMPARE(differing(project->base, rig.base), 0);
        QVERIFY(rig.calls.copiedProjects[0] != rig.original);
        const std::optional<Project> before = readProject(rig.original, &error);
        QCOMPARE(before->doc.items[0].style.color, Style().color);
        // The picture sent is the composition.
        Compositor compositor;
        QCOMPARE(differing(rig.calls.copied[0], compositor.exportImage(project->doc, project->base, QRect(QPoint(0, 0), project->base.size()))), 0);
        QVERIFY(!rig.editor.isOpen());
    }

    void aPictureWithoutAProject()
    {
        Rig rig(QSize(400, 300), false);
        QVERIFY(rig.editor.openHistory(3));
        // The picture is the base of an empty document.
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(0));
        QCOMPARE(rig.editor.model()->document().canvas, rig.base.size());
        QCOMPARE(rig.editor.model()->document().crop, QRect(QPoint(0, 0), rig.base.size()));
        QVERIFY(!rig.editor.model()->modified());
        QCOMPARE(differing(rig.editor.model()->composed(), rig.base), 0);
        // Unchanged: the original again, as for any entry.
        rig.editor.done();
        QCOMPARE(rig.calls.touched, (QList<qint64>{3}));
        // Changed: a new entry that can be edited again.
        QVERIFY(rig.editor.openHistory(3));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(40, 50), QPoint(140, 120));
        rig.editor.done();
        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        const std::optional<Project> project = readProject(rig.calls.copiedProjects[0], nullptr);
        QVERIFY(project.has_value());
        QCOMPARE(project->doc.items.size(), qsizetype(1));
        QCOMPARE(differing(project->base, rig.base), 0);
        QVERIFY(differing(rig.calls.copied[0], rig.base) > 0);
        // A transparent picture is put on white, not black.
        QImage clear(40, 30, QImage::Format_ARGB32);
        clear.fill(Qt::transparent);
        Rig other(QSize(40, 30), false);
        other.base = clear;
        QVERIFY(other.editor.openHistory(1));
        QCOMPARE(other.editor.model()->base().pixel(5, 5), qRgb(255, 255, 255));
    }

    void escapeLadder()
    {
        Rig rig;
        QVERIFY(rig.editor.openHistory(7));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(200, 100), QPoint(260, 160));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Ellipse));
        rig.drag(QPoint(210, 170), QPoint(300, 250));
        rig.editor.model()->setTool(-1);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(3));
        // Esc deselects the drawn ellipse first (#415), then gives up the changes in one step.
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QCOMPARE(rig.editor.model()->selectedCount(), 0);
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(3));
        QSignalSpy notice(&rig.editor, &CaptureEditor::noticeChanged);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(1));
        QVERIFY(!rig.editor.model()->modified());
        QCOMPARE(rig.editor.notice(), u"已放弃修改 · Ctrl+Z 恢复"_s);
        QVERIFY(notice.count() >= 1);
        // ocrAvailable notifies QML when OCR becomes available after the editor window was created.
        QSignalSpy ocrSpy(&rig.editor, &CaptureEditor::ocrAvailableChanged);
        QVERIFY(!rig.editor.ocrAvailable());
        rig.editor.setOcrAvailable(true);
        QVERIFY(rig.editor.ocrAvailable());
        QCOMPARE(ocrSpy.count(), 1);
        rig.editor.setOcrAvailable(true);
        QCOMPARE(ocrSpy.count(), 1);
        // Ctrl+Z gives them back.
        QVERIFY(rig.editor.keyPressed(Qt::Key_Z, Qt::ControlModifier));
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(3));
        QVERIFY(rig.editor.model()->modified());
        // Esc again gives up again; Esc once more finds nothing to give up and closes.
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(rig.calls.closed, 1);
        QVERIFY(rig.calls.copied.isEmpty() && rig.calls.touched.isEmpty()); // closing hands nothing over
        // A step of the model's comes first: Esc in the middle of a stroke drops the stroke only.
        QVERIFY(rig.editor.openHistory(7));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Pen));
        const QPointF a = rig.at(QPoint(50, 200));
        rig.editor.mousePressed(a.x(), a.y(), Qt::LeftButton, 0);
        const QPointF b = rig.at(QPoint(90, 230));
        rig.editor.mouseMoved(b.x(), b.y(), 0);
        QVERIFY(rig.editor.model()->gestureActive());
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QVERIFY(!rig.editor.model()->gestureActive());
        QCOMPARE(rig.editor.model()->document().items.size(), qsizetype(1));
    }

    void cropAndBringItBack()
    {
        Rig rig(QSize(400, 300), false);
        QVERIFY(rig.editor.openHistory(5));
        rig.editor.zoomTo(1.0);
        // The bottom right corner dragged in, with no tool on.
        rig.drag(QPoint(399, 299), QPoint(300, 200));
        const QRect crop = rig.editor.model()->cropRect();
        QVERIFY(crop != QRect(0, 0, 400, 300));
        QCOMPARE(rig.editor.sizeText(), u"%1 × %2"_s.arg(crop.width()).arg(crop.height()));
        rig.editor.done();
        // The exported size is the crop; the project keeps all the picture and the crop.
        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        QCOMPARE(rig.calls.copied[0].size(), crop.size());
        QCOMPARE(differing(rig.calls.copied[0], rig.base.copy(crop)), 0);
        const std::optional<Project> project = readProject(rig.calls.copiedProjects[0], nullptr);
        QVERIFY(project.has_value());
        QCOMPARE(project->doc.crop, crop);
        QCOMPARE(project->base.size(), rig.base.size());
        QCOMPARE(differing(project->base, rig.base), 0);
        // Opened again, the cropped parts are still there, and dragging the edge out brings them back.
        rig.original = rig.calls.copiedProjects[0];
        QVERIFY(rig.editor.openHistory(5));
        rig.editor.zoomTo(1.0);
        QCOMPARE(rig.editor.model()->cropRect(), crop);
        QVERIFY(!rig.editor.model()->modified());
        rig.drag(QPoint(crop.right(), crop.bottom()), QPoint(450, 350));
        QCOMPARE(rig.editor.model()->cropRect(), QRect(0, 0, 400, 300));
        rig.editor.act(0);
        QCOMPARE(rig.calls.copied.size(), qsizetype(2));
        QCOMPARE(differing(rig.calls.copied[1], rig.base), 0);
        // Nothing drawn and nothing cropped: no project to keep.
        QVERIFY(rig.calls.copiedProjects[1].isEmpty());
        // Ctrl+Z takes a crop back.
        rig.original = rig.calls.copiedProjects[1];
        QVERIFY(rig.editor.openHistory(5));
        rig.drag(QPoint(399, 299), QPoint(250, 150));
        QVERIFY(rig.editor.model()->cropRect() != QRect(0, 0, 400, 300));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Z, Qt::ControlModifier));
        QCOMPARE(rig.editor.model()->cropRect(), QRect(0, 0, 400, 300));
    }

    void saveAndPin()
    {
        Rig rig;
        QVERIFY(rig.editor.openHistory(7));
        rig.editor.act(1); // 保存
        QCOMPARE(rig.calls.saved.size(), qsizetype(1));
        QCOMPARE(rig.calls.savePickers, 1);
        QCOMPARE(rig.calls.savedPaths[0], rig.savePath);
        QCOMPARE(rig.calls.recorded.size(), qsizetype(1)); // the history gets it too
        QCOMPARE(rig.calls.recordedProjects[0].isEmpty(), false);
        QVERIFY(!rig.editor.isOpen());
        QVERIFY(rig.editor.openHistory(7));
        rig.editor.act(3); // 贴图
        QCOMPARE(rig.calls.pinned.size(), qsizetype(1));
        QCOMPARE(rig.calls.recorded.size(), qsizetype(2));
        QVERIFY(!rig.editor.isOpen());
        // OCR does not close the window.
        QVERIFY(rig.editor.openHistory(7));
        QImage got;
        CaptureEditor::Hooks hooks;
        hooks.ocr = [&got](const QImage& image, double, const QRect&) { got = image; };
        rig.editor.setHooks(hooks);
        rig.editor.act(4);
        QVERIFY(!got.isNull());
        QVERIFY(rig.editor.isOpen());
        rig.editor.close();
    }

    void cancellingSaveKeepsTheEditorAndOldPathSkipsThePicker()
    {
        Rig rig;
        QVERIFY(rig.editor.openHistory(7));
        rig.savePath.clear();
        rig.editor.act(1); // Cancel Save As.
        QCOMPARE(rig.calls.savePickers, 1);
        QVERIFY(rig.editor.isOpen());
        QVERIFY(rig.calls.saved.isEmpty());
        QVERIFY(rig.calls.recorded.isEmpty());
        QCOMPARE(rig.calls.closed, 0);
        QVERIFY(rig.editor.model()->hasItems());
        // Try again, still cancelling: nothing is recorded or closed.
        rig.editor.act(1);
        QCOMPARE(rig.calls.savePickers, 2);
        QVERIFY(rig.editor.isOpen());
        QVERIFY(rig.calls.saved.isEmpty());
        // The menu's action deliberately keeps the old automatic save contract.
        rig.editor.act(static_cast<int>(ws::capture::CaptureSession::Action::SavePrevious));
        QCOMPARE(rig.calls.savePickers, 2);
        QCOMPARE(rig.calls.saved.size(), qsizetype(1));
        QVERIFY(rig.calls.savedPaths[0].isEmpty());
        QCOMPARE(rig.calls.recorded.size(), qsizetype(1));
        QVERIFY(!rig.editor.isOpen());
    }

    // #194: a save folder chosen: Save goes straight into it, 另存为… asks.
    void aChosenSaveFolderSkipsThePicker()
    {
        Rig rig;
        rig.editor.setSaveDirect(true);
        QVERIFY(rig.editor.model()->saveDirect());
        QVERIFY(rig.editor.openHistory(7));
        rig.savePath.clear();
        rig.editor.act(static_cast<int>(ws::capture::CaptureSession::Action::SaveAs)); // cancelled
        QCOMPARE(rig.calls.savePickers, 1);
        QVERIFY(rig.editor.isOpen());
        rig.editor.act(static_cast<int>(ws::capture::CaptureSession::Action::Save));
        QCOMPARE(rig.calls.savePickers, 1);
        QCOMPARE(rig.calls.saved.size(), qsizetype(1));
        QVERIFY(rig.calls.savedPaths[0].isEmpty()); // the folder's automatic name
        QVERIFY(!rig.editor.isOpen());
    }

    void cropPinAndReopen()
    {
        Rig rig;
        PinWindow pin(rig.base, {120, 120}, {});
        QVERIFY(pin.hwnd());
        const auto edit = [&] {
            CaptureEditor::PinTarget target;
            target.picture = pin.pictureRect();
            target.zoom = pin.zoom();
            target.alive = [&] { return pin.hwnd() != nullptr; };
            target.replace = [&](const QImage& image, const QByteArray& project) { pin.setPicture(image, project); };
            return rig.editor.openPin(std::move(target), pin.editingProject());
        };
        QVERIFY(edit());
        rig.drag(rig.base.rect().bottomRight(), QPoint(300, 200));
        const QRect crop = rig.editor.model()->cropRect();
        QVERIFY(crop.size() != rig.base.size());
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QCOMPARE(differing(pin.image(), rig.base.copy(crop)), 0);

        QVERIFY(edit());
        QCOMPARE(rig.editor.model()->cropRect(), crop);
        rig.drag(crop.bottomRight(), QPoint(450, 350));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Return, 0));
        QCOMPARE(differing(pin.image(), rig.base), 0);
        QVERIFY(rig.calls.copied.isEmpty());
    }

    void pinDone()
    {
        const QImage picture = noise(QSize(300, 200), 9);
        bool shown = true;
        bool alive = true;
        QImage replacedWith;
        QByteArray replacedProject;
        int replaced = 0;
        Rig rig;
        auto makeTarget = [&] {
            CaptureEditor::PinTarget target;
            target.image = picture;
            target.picture = QRect(500, 400, 300, 200);
            target.zoom = 1.0;
            target.alive = [&alive] { return alive; };
            target.setShown = [&shown](bool on) { shown = on; };
            target.replace = [&](const QImage& image, const QByteArray& project) {
                replacedWith = image;
                replacedProject = project;
                ++replaced;
            };
            return target;
        };
        // Unchanged: 完成 hands nothing over, the pin comes back as it was.
        QVERIFY(rig.editor.openPin(makeTarget()));
        QVERIFY(rig.editor.fromPin());
        QCOMPARE(rig.editor.copyText(), u"完成"_s);
        QCOMPARE(rig.editor.model()->document().canvas, QSize(300, 200));
        QVERIFY(!rig.editor.model()->modified());
        QCOMPARE(rig.editor.zoom(), 1.0); // the pin's zoom, not a fit
        rig.editor.done();
        QCOMPARE(replaced, 0);
        QVERIFY(rig.calls.copied.isEmpty());
        QVERIFY(shown);
        // Changed: the pin shows the new picture, and the history gets it.
        QVERIFY(rig.editor.openPin(makeTarget()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(30, 30), QPoint(120, 90));
        rig.editor.keyPressed(Qt::Key_Return, 0);
        QCOMPARE(replaced, 1);
        QCOMPARE(replacedWith.size(), picture.size());
        QVERIFY(differing(replacedWith, picture) > 0);
        QVERIFY(!replacedProject.isEmpty());
        QVERIFY(readProject(replacedProject, nullptr).has_value());
        QCOMPARE(rig.calls.recorded.size(), qsizetype(1));
        QVERIFY(rig.calls.copied.isEmpty()); // the system clipboard is left alone
        QVERIFY(shown);
        QVERIFY(!rig.editor.isOpen());
        // F3 on a pin is 完成 too, not a second pin.
        QVERIFY(rig.editor.openPin(makeTarget()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(30, 30), QPoint(120, 90));
        QVERIFY(rig.editor.keyPressed(Qt::Key_F3, 0));
        QCOMPARE(replaced, 2);
        QVERIFY(rig.calls.pinned.isEmpty());
        // Esc leaves the pin as it was (and shows it).
        QVERIFY(rig.editor.openPin(makeTarget()));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());
        QVERIFY(shown);
        QCOMPARE(replaced, 2);
        // A pin closed meanwhile: a changed picture is copied instead.
        QVERIFY(rig.editor.openPin(makeTarget()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        rig.drag(QPoint(30, 30), QPoint(120, 90));
        alive = false;
        rig.editor.done();
        QCOMPARE(replaced, 2);
        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        // And one that is gone cannot be opened.
        QVERIFY(!rig.editor.openPin(makeTarget()));
    }

    void hollowArrowStyle()
    {
        Rig rig(QSize(400, 300), false);
        QVERIFY(rig.editor.openHistory(7));
        AnnotationModel* model = rig.editor.model();
        model->setTool(rig.toolIndex(Kind::Arrow));
        QVERIFY(model->panel().contains(u"hollowArrow"_s));
        QVERIFY(!model->panel().value(u"hollowArrow"_s).toBool());
        model->setPanel({{u"hollowArrow"_s, true}, {u"width"_s, 24}});
        QVERIFY(model->panel().value(u"hollowArrow"_s).toBool());
        rig.drag(QPoint(30, 140), QPoint(350, 140));
        QCOMPARE(model->document().items.size(), qsizetype(1));
        const auto& doc = model->document();
        const QRectF shaft = arrowShape(doc.items.first(), doc.dpr).shaft.boundingRect();
        const QPoint rim(100, qCeil(shaft.top()));
        model->setTool(-1);
        rig.click(rim);
        QVERIFY(model->panel().value(u"selected"_s).toBool());
        model->setPanel({{u"hollowArrow"_s, false}});
        QVERIFY(!doc.items.first().style.hollowArrow);
        model->undo();
        QVERIFY(doc.items.first().style.hollowArrow);
        model->redo();
        QVERIFY(!doc.items.first().style.hollowArrow);
        model->setPanel({{u"hollowArrow"_s, true}});
        QVERIFY(doc.items.first().style.hollowArrow);
        rig.editor.done();

        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        const QImage& painted = rig.calls.copied.first();
        QCOMPARE(painted.pixel(100, 140), rig.base.pixel(100, 140)); // shaft interior
        QCOMPARE(painted.pixel(295, 140), rig.base.pixel(295, 140)); // head interior
        QVERIFY(painted.pixel(rim) != rig.base.pixel(rim));
        const auto project = readProject(rig.calls.copiedProjects.first(), nullptr);
        QVERIFY(project.has_value());
        QVERIFY(project->doc.items.first().style.hollowArrow);
        Compositor compositor;
        QCOMPARE(differing(compositor.exportImage(project->doc, project->base, project->doc.crop), painted), 0);
        QVERIFY(!rig.calls.styles.isEmpty());
        QVERIFY(StyleMemory::fromJson(rig.calls.styles.last()).forTool(Kind::Arrow, 1).hollowArrow);
    }

    void taperedArrowStyle()
    {
        Rig rig(QSize(400, 300), false);
        QVERIFY(rig.editor.openHistory(7));
        AnnotationModel* model = rig.editor.model();
        model->setTool(rig.toolIndex(Kind::Arrow));
        QVERIFY(model->panel().contains(u"taperedArrow"_s));
        QVERIFY(!model->panel().value(u"taperedArrow"_s).toBool());
        QVERIFY(model->panel().contains(u"lineStyle"_s));
        model->setPanel({{u"taperedArrow"_s, true}, {u"width"_s, 10}});
        QVERIFY(model->panel().value(u"taperedArrow"_s).toBool());
        QVERIFY(!model->panel().contains(u"lineStyle"_s)); // dashed/dotted hidden while tapered
        rig.drag(QPoint(30, 140), QPoint(350, 140));
        QCOMPARE(model->document().items.size(), qsizetype(1));
        const auto& doc = model->document();
        QVERIFY(doc.items.first().style.taperedArrow);

        // Selecting the arrow allows toggling taperedArrow with full undo/redo.
        model->setTool(-1);
        rig.click(QPoint(260, 140));
        QVERIFY(model->panel().value(u"selected"_s).toBool());
        model->setPanel({{u"taperedArrow"_s, false}});
        QVERIFY(!doc.items.first().style.taperedArrow);
        QVERIFY(model->panel().contains(u"lineStyle"_s));
        model->undo();
        QVERIFY(doc.items.first().style.taperedArrow);
        model->redo();
        QVERIFY(!doc.items.first().style.taperedArrow);
        model->setPanel({{u"taperedArrow"_s, true}, {u"hollowArrow"_s, true}});
        QVERIFY(doc.items.first().style.taperedArrow);
        QVERIFY(doc.items.first().style.hollowArrow);
        rig.editor.done();

        QCOMPARE(rig.calls.copied.size(), qsizetype(1));
        const QImage& painted = rig.calls.copied.first();
        QCOMPARE(painted.pixel(315, 140), rig.base.pixel(315, 140)); // hollow tapered head interior open
        const auto project = readProject(rig.calls.copiedProjects.first(), nullptr);
        QVERIFY(project.has_value());
        QVERIFY(project->doc.items.first().style.taperedArrow);
        QVERIFY(project->doc.items.first().style.hollowArrow);
        Compositor compositor;
        QCOMPARE(differing(compositor.exportImage(project->doc, project->base, project->doc.crop), painted), 0);
        QVERIFY(!rig.calls.styles.isEmpty());
        QVERIFY(StyleMemory::fromJson(rig.calls.styles.last()).forTool(Kind::Arrow, 1).taperedArrow);
    }

    // Double arrows (#811): on the style panel beside 空心 and 渐宽, which it
    // and 渐宽 turn off; for the next arrow and for one drawn already.
    void doubleArrowStyle()
    {
        Rig rig(QSize(400, 300), false);
        QVERIFY(rig.editor.openHistory(7));
        AnnotationModel* model = rig.editor.model();
        model->setTool(rig.toolIndex(Kind::Line));
        QVERIFY(!model->panel().contains(u"doubleArrow"_s));
        model->setTool(rig.toolIndex(Kind::Arrow));
        QCOMPARE(model->panel().value(u"doubleArrow"_s), QVariant(false));
        model->setPanel({{u"taperedArrow"_s, true}});
        model->setPanel({{u"doubleArrow"_s, true}, {u"width"_s, 10}});
        QVERIFY(model->panel().value(u"doubleArrow"_s).toBool() && !model->panel().value(u"taperedArrow"_s).toBool());
        QVERIFY(model->panel().contains(u"lineStyle"_s)); // dashes go with it
        rig.drag(QPoint(30, 140), QPoint(350, 140));
        const auto& doc = model->document();
        QCOMPARE(doc.items.size(), qsizetype(1));
        QVERIFY(doc.items.first().style.doubleArrow);

        model->setTool(-1);
        rig.click(QPoint(200, 140));
        QVERIFY(model->panel().value(u"selected"_s).toBool());
        model->setPanel({{u"taperedArrow"_s, true}});
        QVERIFY(doc.items.first().style.taperedArrow && !doc.items.first().style.doubleArrow);
        model->undo(); // both in one step
        QVERIFY(!doc.items.first().style.taperedArrow && doc.items.first().style.doubleArrow);
        rig.editor.done();

        const auto project = readProject(rig.calls.copiedProjects.first(), nullptr);
        QVERIFY(project && project->doc.items.first().style.doubleArrow);
        const QImage& painted = rig.calls.copied.first();
        QVERIFY(painted.pixel(50, 144) != rig.base.pixel(50, 144)); // the head at the start
        QCOMPARE(painted.pixel(50, 144), painted.pixel(330, 144)); // as the one at the end
        // Next time the arrow tool starts as it was left: tapered, the last one chosen.
        const Style next = StyleMemory::fromJson(rig.calls.styles.last()).forTool(Kind::Arrow, 1);
        QVERIFY(next.taperedArrow != next.doubleArrow);
    }

    // Curve mode (#785): clicking on empty space builds a live multi-node S-curve
    // spline until double-click/Enter, while dragging still draws a 4-point Bezier
    // and clicking an existing shape still selects it.
    void clickBuildsLiveSplineWhileDragKeepsBezier()
    {
        Rig rig(QSize(500, 360), false);
        QVERIFY(rig.editor.openHistory(7));
        AnnotationModel* model = rig.editor.model();
        model->setTool(rig.toolIndex(Kind::Arrow));
        model->setPanel({{u"lineMode"_s, u"bezier"_s}, {u"width"_s, 6}});
        QVERIFY(!model->pathActive());

        // Click-click-click-double-click builds a 4-node S-curve spline live.
        rig.click(QPoint(50, 60));
        QVERIFY(model->pathActive());
        model->move(QPoint(120, 180), Qt::NoModifier);
        QCOMPARE(model->document().items.size(), qsizetype(1));
        QCOMPARE(model->document().items.first().style.lineMode, LineMode::Spline);
        QCOMPARE(model->document().items.first().points.size(), qsizetype(2));

        rig.click(QPoint(120, 180));
        model->move(QPoint(260, 120), Qt::NoModifier);
        QCOMPARE(model->document().items.first().points.size(), qsizetype(3));

        rig.click(QPoint(260, 120));
        model->move(QPoint(340, 260), Qt::NoModifier);
        QCOMPARE(model->document().items.first().points.size(), qsizetype(4));

        // Double-click (with 1 px jitter on second press) finishes without adding a stub.
        rig.click(QPoint(340, 260));
        rig.click(QPoint(341, 260));
        QVERIFY(model->doubleClick(QPoint(341, 260)));
        QVERIFY(!model->pathActive());
        QCOMPARE(model->document().items.size(), qsizetype(1));
        QCOMPARE(model->document().items.first().style.lineMode, LineMode::Spline);
        QCOMPARE(model->document().items.first().points.size(), qsizetype(4));
        // Style panel keeps 曲线 ("bezier") highlighted and remembers Bezier (not Spline).
        QCOMPARE(model->panel().value(u"lineMode"_s).toString(), u"bezier"_s);
        // Interior bend points expose circular control handles; endpoints are square.
        const QVariantList handles = model->selection().first().toMap().value(u"handles"_s).toList();
        QCOMPARE(handles.size(), 4);
        QVERIFY(!handles[0].toMap().value(u"control"_s).toBool());
        QVERIFY(handles[1].toMap().value(u"control"_s).toBool());
        QVERIFY(handles[2].toMap().value(u"control"_s).toBool());
        QVERIFY(!handles[3].toMap().value(u"control"_s).toBool());

        // Dragging with the same 曲线 tool still draws a classic 4-point Bezier.
        rig.drag(QPoint(60, 310), QPoint(360, 310));
        QVERIFY(!model->pathActive());
        QCOMPARE(model->document().items.size(), qsizetype(2));
        QCOMPARE(model->document().items.last().style.lineMode, LineMode::Bezier);
        QCOMPARE(model->document().items.last().points.size(), qsizetype(4));

        // Clicking on the earlier spline while 曲线 is active selects it instead of starting a path.
        rig.click(QPoint(120, 180));
        QVERIFY(!model->pathActive());
        QCOMPARE(model->selection().size(), 1);
        QCOMPARE(model->selection().first().toMap().value(u"id"_s).toUInt(), model->document().items.first().id);

        // Single undo removes the whole finished spline cleanly; redo restores it.
        rig.editor.done();
        const auto project = readProject(rig.calls.copiedProjects.first(), nullptr);
        QVERIFY(project.has_value());
        QCOMPARE(project->doc.items.first().style.lineMode, LineMode::Spline);
        QCOMPARE(project->doc.items.last().style.lineMode, LineMode::Bezier);
        QCOMPARE(StyleMemory::fromJson(rig.calls.styles.last()).forTool(Kind::Arrow, 1).lineMode, LineMode::Bezier);
    }

    void stylesAreRememberedWhenClosing()
    {
        Rig rig;
        QVERIFY(rig.editor.openHistory(7));
        rig.editor.close();
        QVERIFY(rig.calls.styles.isEmpty()); // nothing changed
        QVERIFY(rig.editor.openHistory(7));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Arrow));
        rig.editor.model()->setPanel({{u"color"_s, u"#1E88E5"_s}, {u"width"_s, 7}});
        rig.editor.close();
        QCOMPARE(rig.calls.styles.size(), qsizetype(1));
        QVERIFY(rig.calls.styles[0].contains(u"#1E88E5"_s, Qt::CaseInsensitive));
        // And everything is let go of.
        QVERIFY(!rig.editor.model()->active());
        QVERIFY(rig.editor.model()->base().isNull());
        QVERIFY(!rig.editor.isOpen());
    }

    void systemCloseKeepsWindowForNextPicture()
    {
        QQuickWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.resize(1000, 700);
        Rig rig(QSize(200, 120), false);
        CaptureEditor::Hooks hooks;
        hooks.picture = [&rig](qint64) { return rig.base; };
        int closed = 0;
        hooks.closed = [&closed] { ++closed; };
        hooks.window.show = [](QQuickWindow* w) { w->show(); };
        rig.editor.setHooks(std::move(hooks));
        rig.editor.attach(&window);
        QVERIFY(rig.editor.openHistory(1));
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const WId before = window.winId();

        window.close(); // Alt+F4 / the system menu, outside the QML title bar
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);
        QVERIFY(!rig.editor.isOpen());
        QVERIFY(rig.editor.model()->base().isNull());
        QCOMPARE(closed, 1);
        QCOMPARE(window.winId(), before); // WindowFrame's native binding must survive

        QVERIFY(rig.editor.openHistory(2));
        QVERIFY(window.isVisible());
        QCOMPARE(window.winId(), before);
        rig.editor.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 3000);
        QCOMPARE(closed, 2);
    }

    void aLongPictureAndTheWindow()
    {
        // The window: an offscreen QQuickWindow, shown and cloaked by stand-ins.
        QQuickWindow window;
        window.setTitle(u"edit"_s);
        window.resize(1000, 700);
        Rig rig(QSize(1080, 30000), false);
        CaptureEditor::Hooks hooks;
        hooks.picture = [&rig](qint64) { return rig.base; };
        QList<bool> cloaks;
        int closed = 0;
        hooks.closed = [&closed] { ++closed; };
        hooks.window.show = [](QQuickWindow* w) { w->show(); };
        hooks.window.cloak = [&cloaks](QQuickWindow*, bool on) { cloaks.append(on); };
        rig.editor.setHooks(hooks);
        rig.editor.attach(&window);
        QVERIFY(rig.editor.openHistory(1));
        QVERIFY(window.isVisible());
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        // Opened to the width of the picture, not as a sliver of the whole.
        QVERIFY(rig.editor.zoom() >= editview::kLeastFit);
        QVERIFY(rig.editor.visible().height() < 30000);
        QVERIFY(window.width() <= int(QGuiApplication::primaryScreen()->availableGeometry().width() * CaptureEditor::kWorkShare) + 1);
        QVERIFY(window.height() <= int(QGuiApplication::primaryScreen()->availableGeometry().height() * CaptureEditor::kWorkShare) + 1);
        // Closed: cloaked, drawn empty, then hidden and uncloaked, and the owner is told.
        rig.editor.close();
        QVERIFY(!rig.editor.isOpen());
        QVERIFY(cloaks.contains(true));
        QTRY_VERIFY_WITH_TIMEOUT(closed == 1, 3000);
        QVERIFY(!window.isVisible());
        QCOMPARE(cloaks.last(), false);
    }

    void aPinGetsANewPicture()
    {
        PinWindow::Host host;
        host.closed = [](PinWindow*) {};
        host.menu = [](PinWindow*, POINT) {};
        host.copy = [](PinWindow*) {};
        host.save = [](PinWindow*) {};
        host.dark = [] { return false; };
        PinWindow pin(noise(QSize(200, 100), 1), QPoint(300, 300), host);
        if (!pin.hwnd())
            QSKIP("no window station to make a pin on");
        const QPoint at = pin.pictureRect().topLeft();
        const double zoom = pin.zoom();
        pin.setPicture(noise(QSize(260, 150), 2), QByteArray("project"));
        // The place and the zoom stay; the picture and its project are the new ones.
        QCOMPARE(pin.pictureRect().topLeft(), at);
        QCOMPARE(pin.zoom(), zoom);
        QCOMPARE(pin.pictureRect().size(), QSize(260, 150));
        QCOMPARE(pin.image().size(), QSize(260, 150));
        QCOMPARE(pin.project(), QByteArray("project"));
        pin.setPicture(QImage(), QByteArray("nothing")); // a null picture changes nothing
        QCOMPARE(pin.image().size(), QSize(260, 150));
        QCOMPARE(pin.project(), QByteArray("project"));
        // Out of sight while edited, and back.
        pin.setShown(false);
        QVERIFY(!::IsWindowVisible(pin.hwnd()));
        pin.setShown(true);
        QVERIFY(::IsWindowVisible(pin.hwnd()));
        pin.close();
    }

    // ---- the keys inside a pin (#187) ----
    void pinKeysDefault()
    {
        PinRig rig;
        if (!rig.pin->hwnd())
            QSKIP("no window station to make a pin on");
        // R turns it (200x100 becomes 100x200), H and V keep the size, T needs the text reader.
        QCOMPARE(rig.pin->pictureRect().size(), QSize(200, 100));
        rig.key('R');
        QCOMPARE(rig.pin->pictureRect().size(), QSize(100, 200));
        rig.key('H');
        rig.key('V');
        QCOMPARE(rig.pin->pictureRect().size(), QSize(100, 200));
        // Ctrl+C, Ctrl+S.
        if (!rig.setModifiers(true, false, false))
            QSKIP("the keyboard state cannot be set on this thread");
        rig.key('C');
        rig.key('S');
        rig.setModifiers(false, false, false);
        QCOMPARE(rig.copies, 1);
        QCOMPARE(rig.saves, 1);
        // Shift+R turns it back.
        rig.setModifiers(false, true, false);
        rig.key('R');
        rig.setModifiers(false, false, false);
        QCOMPARE(rig.pin->pictureRect().size(), QSize(200, 100));
        // Alt chords come as WM_SYSKEYDOWN: none is ours, so Alt+F4 stays Windows'.
        rig.setModifiers(false, false, true);
        QCOMPARE(rig.key(VK_F4, WM_SYSKEYDOWN), LRESULT(0)); // DefWindowProc answers 0 here too
        rig.setModifiers(false, false, false);
        QCOMPARE(rig.closes, 0);
        // Esc closes.
        rig.key(VK_ESCAPE);
        QCOMPARE(rig.closes, 1);
    }

    void textBoxHandsOverTheFinishKeys()
    {
        AnnotationModel model;
        // Today's keys until the owner sets others: Save, Pin, Hang (F4), Collage (Alt+D).
        QVERIFY(model.isFinishKey(Qt::Key_S, Qt::ControlModifier));
        QVERIFY(model.isFinishKey(Qt::Key_F3, 0));
        QVERIFY(model.isFinishKey(Qt::Key_F4, 0));
        QVERIFY(model.isFinishKey(Qt::Key_D, Qt::AltModifier));
        QVERIFY(!model.isFinishKey(Qt::Key_S, 0));
        QVERIFY(!model.isFinishKey(Qt::Key_D, 0));
        CaptureKeys keys;
        keys.set(KeyAction::Pin, QKeyCombination(Qt::AltModifier, Qt::Key_P));
        keys.set(KeyAction::Hang, QKeyCombination(Qt::Key_F6));
        keys.set(KeyAction::Collage, QKeyCombination(Qt::ControlModifier, Qt::Key_G));
        model.setKeys(keys);
        QVERIFY(model.isFinishKey(Qt::Key_P, Qt::AltModifier));
        QVERIFY(model.isFinishKey(Qt::Key_F6, 0));
        QVERIFY(model.isFinishKey(Qt::Key_G, Qt::ControlModifier));
        QVERIFY(!model.isFinishKey(Qt::Key_F3, 0));
        QVERIFY(!model.isFinishKey(Qt::Key_F4, 0));
        QVERIFY(!model.isFinishKey(Qt::Key_D, Qt::AltModifier));
        // A plain letter bound to a finish action stays typed into the text box.
        keys.set(KeyAction::Hang, QKeyCombination(Qt::Key_L));
        model.setKeys(keys);
        QVERIFY(!model.isFinishKey(Qt::Key_L, 0));
    }

    void pinKeysRemapped()
    {
        PinRig rig;
        if (!rig.pin->hwnd())
            QSKIP("no window station to make a pin on");
        CaptureKeys keys;
        keys.set(KeyAction::PinClose, QKeyCombination(Qt::Key_Q));
        keys.set(KeyAction::PinCopy, QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_C));
        keys.set(KeyAction::PinTextPick, QKeyCombination());
        keys.set(KeyAction::PinRotateRight, QKeyCombination(Qt::Key_F6));
        rig.pin->setKeys(keys);
        // The old keys are free now.
        rig.key('R');
        QCOMPARE(rig.pin->pictureRect().size(), QSize(200, 100));
        rig.key(VK_ESCAPE);
        QCOMPARE(rig.closes, 0);
        // The new ones work.
        rig.key(VK_F6);
        QCOMPARE(rig.pin->pictureRect().size(), QSize(100, 200));
        if (rig.setModifiers(true, true, false)) {
            rig.key('C');
            QCOMPARE(rig.copies, 1);
            rig.setModifiers(true, false, false);
            rig.key('C'); // plain Ctrl+C is not the copy key any more
            QCOMPARE(rig.copies, 1);
            rig.setModifiers(false, false, false);
        }
        rig.key('T'); // cleared: nothing starts
        QVERIFY(!rig.pin->textMode());
        rig.key('Q');
        QCOMPARE(rig.closes, 1);
    }

    void textToolLiveBorderAndCursorRefresh()
    {
        Rig rig(QSize(400, 300), false); // 1000 x 700 at 150 %, empty document
        QVERIFY(rig.editor.openHistory(1));
        AnnotationModel* m = rig.editor.model();
        const int textTool = rig.toolIndex(Kind::Text);
        m->setTool(textTool);
        const auto hover = [&](QPoint pixel) {
            const QPointF p = rig.at(pixel);
            rig.editor.mouseMoved(p.x(), p.y(), 0);
        };

        // Click to open a new text box and type.
        const QPoint start(120, 100);
        rig.click(start);
        QVERIFY(m->editingText());
        m->setEditingText(u"编辑窗口文字"_s);

        // Hover the live edit border -> SizeAllCursor immediately, drag moves without committing.
        const QPoint border(start.x() - 6, start.y() + 8);
        hover(border);
        QCOMPARE(rig.editor.cursorShape(), int(Qt::SizeAllCursor));
        QVERIFY(m->editing().value(u"borderHot"_s).toBool());
        rig.drag(border, border + QPoint(45, 25));
        QVERIFY(m->editingText());
        QCOMPARE(m->editing().value(u"x"_s).toInt(), start.x() + 45);
        QCOMPARE(m->editing().value(u"y"_s).toInt(), start.y() + 25);

        // Esc commits while pointer sits inside the text -> cursorShape refreshes immediately to SizeAllCursor.
        const QPoint inside(start.x() + 55, start.y() + 33);
        hover(inside);
        QCOMPARE(rig.editor.cursorShape(), int(Qt::IBeamCursor));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!m->editingText());
        QCOMPARE(m->itemCount(), 1);
        QCOMPARE(rig.editor.cursorShape(), int(Qt::SizeAllCursor));

        // Add a second text so the first becomes unselected; hovering & dragging the unselected
        // first text while Text tool is active shows SizeAllCursor and moves it cleanly.
        rig.click(QPoint(120, 220));
        m->setEditingText(u"第二行"_s);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QCOMPARE(m->itemCount(), 2);
        hover(inside);
        QCOMPARE(rig.editor.cursorShape(), int(Qt::SizeAllCursor));
        rig.drag(inside, inside + QPoint(-20, 15));
        QCOMPARE(m->document().items[0].points[0], QPointF(start.x() + 25, start.y() + 40));
        QCOMPARE(m->tool(), textTool);
    }

    // Save-back to source image file (#427): Save writes back directly without opening
    // Save As, updates backing pin when editing a pin, while SaveAs and SavePrevious
    // still offer Save As and the Screenshots folder.
    void saveBackToSourceFile()
    {
        QImage pic(80, 60, QImage::Format_RGB32);
        pic.fill(Qt::white);

        // 1) openImage with sourcePath
        {
            CaptureEditor editor;
            QString savedSourcePath;
            QString savedOtherPath;
            int saveSourceCalls = 0;
            int saveOtherCalls = 0;
            int pickerCalls = 0;
            QSize pickerSize;
            CaptureEditor::Hooks hooks;
            hooks.save = [&](const QImage&, const PictureTarget& target) {
                const auto& path = target.path;
                ++saveOtherCalls;
                savedOtherPath = path;
            };
            hooks.saveSource = [&](const QImage&, const QString& path) {
                ++saveSourceCalls;
                savedSourcePath = path;
            };
            hooks.chooseSavePath = [&](QQuickWindow*, const QImage& image) {
                ++pickerCalls;
                pickerSize = image.size();
                return PictureTarget {u"C:\\chosen\\copy.png"_s};
            };
            editor.setHooks(std::move(hooks));
            editor.setMetrics({1000, 700}, 1.0);
            editor.setSaveDirect(false);

            QVERIFY(editor.openImage(pic, u"C:\\work\\diagram.jpg"_s));
            QCOMPARE(editor.sourcePath(), u"C:\\work\\diagram.jpg"_s);
            QCOMPARE(editor.sourceFileName(), u"diagram.jpg"_s);

            // Ctrl+S / Save goes straight back to sourcePath without picker.
            editor.act(int(CaptureSession::Action::Save));
            QCOMPARE(saveSourceCalls, 1);
            QCOMPARE(savedSourcePath, u"C:\\work\\diagram.jpg"_s);
            QCOMPARE(pickerCalls, 0);
            QCOMPARE(saveOtherCalls, 0);
            QVERIFY(!editor.isOpen());
            QVERIFY(editor.sourceFileName().isEmpty());

            // SaveAs still opens the picker.
            QVERIFY(editor.openImage(pic, u"C:\\work\\diagram.jpg"_s));
            editor.act(int(CaptureSession::Action::SaveAs));
            QCOMPARE(pickerCalls, 1);
            QCOMPARE(pickerSize, pic.size()); // {w}x{h} in its name, and what kinds of file hold it
            QCOMPARE(saveOtherCalls, 1);
            QCOMPARE(savedOtherPath, u"C:\\chosen\\copy.png"_s);
            QCOMPARE(saveSourceCalls, 1);

            // SavePrevious saves into the Screenshots folder (empty path).
            QVERIFY(editor.openImage(pic, u"C:\\work\\diagram.jpg"_s));
            editor.act(int(CaptureSession::Action::SavePrevious));
            QCOMPARE(saveOtherCalls, 2);
            QVERIFY(savedOtherPath.isEmpty());

            // SavePdf opens the PDF picker with the source file's stem; Cancel keeps editing open.
            int pdfPickerCalls = 0;
            QString pdfBaseArg;
            QString pdfReturn;
            CaptureEditor pdfEditor;
            CaptureEditor::Hooks pdfHooks;
            pdfHooks.chooseSavePdfPath = [&](QQuickWindow*, const QString& base, const QImage&) {
                ++pdfPickerCalls;
                pdfBaseArg = base;
                return PictureTarget {pdfReturn};
            };
            pdfHooks.save = [&](const QImage&, const PictureTarget& target) {
                const auto& path = target.path;
                ++saveOtherCalls;
                savedOtherPath = path;
            };
            pdfEditor.setHooks(std::move(pdfHooks));
            pdfEditor.setMetrics({1000, 700}, 1.0);
            pdfEditor.setSaveDirect(true);
            QVERIFY(pdfEditor.openImage(pic, u"C:\\work\\diagram.jpg"_s));
            pdfEditor.act(int(CaptureSession::Action::SavePdf)); // cancelled (empty return)
            QCOMPARE(pdfPickerCalls, 1);
            QCOMPARE(pdfBaseArg, u"diagram"_s);
            QVERIFY(pdfEditor.isOpen());
            QCOMPARE(saveOtherCalls, 2);

            pdfReturn = u"C:\\chosen\\diagram.pdf"_s;
            pdfEditor.act(int(CaptureSession::Action::SavePdf));
            QCOMPARE(pdfPickerCalls, 2);
            QCOMPARE(saveOtherCalls, 3);
            QCOMPARE(savedOtherPath, u"C:\\chosen\\diagram.pdf"_s);
            QVERIFY(!pdfEditor.isOpen());
        }

        // 2) openPin with sourcePath: Save updates the backing pin AND writes to sourcePath.
        {
            CaptureEditor editor;
            int replacedCalls = 0;
            int pinSaveSourceCalls = 0;
            QString pinSavedPath;
            CaptureEditor::Hooks hooks;
            editor.setHooks(std::move(hooks));
            editor.setMetrics({1000, 700}, 1.0);

            CaptureEditor::PinTarget target;
            target.image = pic;
            target.picture = QRect(100, 100, 80, 60);
            target.sourcePath = u"C:\\work\\pin.png"_s;
            target.alive = [] { return true; };
            target.replace = [&](const QImage& out, const QByteArray&) {
                if (!out.isNull())
                    ++replacedCalls;
            };
            target.saveSource = [&](const QImage&, const QString& path) {
                ++pinSaveSourceCalls;
                pinSavedPath = path;
            };

            QVERIFY(editor.openPin(std::move(target)));
            QCOMPARE(editor.sourceFileName(), u"pin.png"_s);
            editor.act(int(CaptureSession::Action::Save));
            QCOMPARE(replacedCalls, 1);
            QCOMPARE(pinSaveSourceCalls, 1);
            QCOMPARE(pinSavedPath, u"C:\\work\\pin.png"_s);
            QVERIFY(!editor.isOpen());
        }
    }

    // Space pressed AFTER left button down carries the annotation being drawn
    // instead of switching to hand-pan or triggering a PinEdit Space tap.
    void spaceCarriesDrawnAnnotationWithoutPanning()
    {
        Rig rig(QSize(1200, 800), false);
        QVERIFY(rig.editor.openImage(rig.base));
        rig.editor.zoomTo(2.0); // zoomed in so canvas can pan
        const QPointF origin = rig.editor.contentOrigin();
        const int beforeCount = rig.editor.model()->itemCount();

        // Start drawing a Rect in image coordinates, then hold Space to carry it.
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        const QPointF p0 = rig.at(QPoint(400, 250));
        const QPointF p1 = rig.at(QPoint(460, 295));
        const QPointF p2 = rig.at(QPoint(480, 305)); // +20, +10 image px
        const QPointF p3 = rig.at(QPoint(490, 315)); // +10, +10 image px more
        rig.editor.mousePressed(p0.x(), p0.y(), Qt::LeftButton, 0);
        rig.editor.mouseMoved(p1.x(), p1.y(), 0);
        const QRect beforeCarry = annot::itemBox(rig.editor.model()->document().items.last());
        rig.editor.spaceHeld(true);
        QCOMPARE(rig.editor.cursorShape(), int(Qt::SizeAllCursor));
        rig.editor.mouseMoved(p2.x(), p2.y(), 0);
        QCOMPARE(rig.editor.contentOrigin(), origin); // canvas did NOT pan
        QCOMPARE(annot::itemBox(rig.editor.model()->document().items.last()), beforeCarry.translated(20, 10));
        rig.editor.spaceReleased();
        QCOMPARE(rig.editor.cursorShape(), int(Qt::CrossCursor));
        rig.editor.mouseMoved(p3.x(), p3.y(), 0); // resumes stretching by +10, +10 image px
        rig.editor.mouseReleased(p3.x(), p3.y(), Qt::LeftButton);
        QCOMPARE(rig.editor.model()->itemCount(), beforeCount + 1);
        QCOMPARE(annot::itemBox(rig.editor.model()->document().items.last()),
            QRect(beforeCarry.topLeft() + QPoint(20, 10), beforeCarry.size() + QSize(10, 10)));

        // Pen stroke: Space pressed mid-stroke does not switch cursor to OpenHandCursor.
        rig.editor.model()->setTool(rig.toolIndex(Kind::Pen));
        rig.editor.mousePressed(200, 150, Qt::LeftButton, 0);
        rig.editor.mouseMoved(240, 170, 0);
        rig.editor.spaceHeld(true);
        QVERIFY(rig.editor.cursorShape() != int(Qt::OpenHandCursor));
        rig.editor.spaceReleased();
        rig.editor.mouseReleased(240, 170, Qt::LeftButton);

        // Pin editor with PinEdit = Space: carrying a Rect with Space never closes the pin.
        CaptureKeys keys;
        keys.set(KeyAction::PinEdit, QKeyCombination(Qt::Key_Space));
        rig.editor.setKeys(keys);
        CaptureEditor::PinTarget target;
        target.image = noise(QSize(300, 200), 11);
        target.picture = QRect(400, 300, 300, 200);
        target.zoom = 1.0;
        target.alive = [] { return true; };
        target.setShown = [](bool) {};
        target.replace = [](const QImage&, const QByteArray&) {};
        QVERIFY(rig.editor.openPin(std::move(target)));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        const QPointF q0 = rig.at(QPoint(40, 40));
        const QPointF q1 = rig.at(QPoint(100, 90));
        const QPointF q2 = rig.at(QPoint(120, 105));
        rig.editor.mousePressed(q0.x(), q0.y(), Qt::LeftButton, 0);
        rig.editor.mouseMoved(q1.x(), q1.y(), 0);
        rig.editor.spaceHeld(true);
        rig.editor.mouseMoved(q2.x(), q2.y(), 0);
        rig.editor.spaceReleased();
        rig.editor.mouseReleased(q2.x(), q2.y(), Qt::LeftButton);
        QVERIFY(rig.editor.isOpen()); // not dismissed as a PinEdit tap
        QCOMPARE(annot::itemBox(rig.editor.model()->document().items.last()), QRect(60, 55, 61, 51));
    }

    // Tool memory in CaptureEditor (#850): shares [Capture] KeepTool and LastTool with captures.
    void lastToolRememberedAndRestored()
    {
        Rig rig(QSize(300, 200), false);
        auto pin = [&] {
            CaptureEditor::PinTarget target;
            target.image = rig.base;
            target.picture = QRect(400, 300, 300, 200);
            target.zoom = 1.0;
            target.alive = [] { return true; };
            target.setShown = [](bool) {};
            target.replace = [](const QImage&, const QByteArray&) {};
            return target;
        };

        // Default (keepTool off): opens in select mode, still records tools picked for next time.
        QVERIFY(rig.editor.openPin(pin()));
        QCOMPARE(rig.editor.model()->tool(), -1);
        rig.editor.model()->setTool(rig.toolIndex(Kind::Pen));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Arrow));
        rig.editor.model()->setErasing(true); // eraser never replaces the remembered drawing tool
        rig.editor.close();
        QCOMPARE(rig.calls.lastTools.size(), qsizetype(1));
        QCOMPARE(rig.lastTools, (QStringList {u"arrow"_s, u"pen"_s}));

        // keepTool on: pin and ordinary editor both open with the last tool already in hand.
        rig.editor.setKeepTool(true);
        QVERIFY(rig.editor.openPin(pin()));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Arrow));
        // Closing untouched does not write lastTools again.
        rig.editor.close();
        QCOMPARE(rig.calls.lastTools.size(), qsizetype(1));

        // Unknown and duplicate entries are skipped; the first known tool is armed.
        rig.lastTools = {u"not-a-tool"_s, u"rect"_s, u"rect"_s, u"text"_s};
        QVERIFY(rig.editor.openImage(rig.base));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Rect));
        // Switching tools and opening another picture flushes the change and arms the new tool there.
        rig.editor.model()->setTool(rig.toolIndex(Kind::Number));
        QVERIFY(rig.editor.openPin(pin()));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Number));
        QCOMPARE(rig.lastTools.value(0), u"number"_s);
        rig.editor.close();
    }

    // An auto-armed tool untouched does not cost an extra Esc (#850, matching CaptureSession).
    void keepToolEscapeAndRightClick()
    {
        Rig rig(QSize(400, 300), true);
        rig.lastTools = {u"pen"_s};
        rig.editor.setKeepTool(true);
        auto pin = [&] {
            CaptureEditor::PinTarget target;
            target.image = rig.base;
            target.picture = QRect(400, 300, 400, 300);
            target.zoom = 1.0;
            target.alive = [] { return true; };
            target.setShown = [](bool) {};
            target.replace = [](const QImage&, const QByteArray&) {};
            return target;
        };

        // Pin mode, untouched: one Esc closes directly.
        QVERIFY(rig.editor.openPin(pin()));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Pen));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());

        // Normal window, untouched: one Esc closes directly too.
        QVERIFY(rig.editor.openHistory(1));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Pen));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());

        // Once drawn with the armed tool, Esc steps back: puts the tool down first, then closes.
        QVERIFY(rig.editor.openPin(pin()));
        rig.drag(QPoint(50, 50), QPoint(120, 90));
        QVERIFY(rig.editor.model()->modified());
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QCOMPARE(rig.editor.model()->tool(), -1);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());

        // Manually switching to another tool disarms the shortcut: Esc puts that tool down first.
        QVERIFY(rig.editor.openPin(pin()));
        rig.editor.model()->setTool(rig.toolIndex(Kind::Rect));
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QCOMPARE(rig.editor.model()->tool(), -1);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());
        QCOMPARE(rig.lastTools.value(0), u"rect"_s);

        // Right-click puts an auto-armed tool down without closing, keeping the remembered tool.
        QVERIFY(rig.editor.openPin(pin()));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Rect));
        const QPointF p = rig.at(QPoint(200, 150));
        rig.editor.mousePressed(p.x(), p.y(), Qt::RightButton, 0);
        rig.editor.mouseReleased(p.x(), p.y(), Qt::RightButton);
        QVERIFY(rig.editor.isOpen());
        QCOMPARE(rig.editor.model()->tool(), -1);
        rig.editor.close();
        QCOMPARE(rig.lastTools.value(0), u"rect"_s);

        // Selecting an existing annotation while a tool is armed: first Esc deselects, second closes.
        QVERIFY(rig.editor.openHistory(1));
        QCOMPARE(rig.editor.model()->tool(), rig.toolIndex(Kind::Rect));
        rig.click(QPoint(95, 60)); // middle of the arrow in arrowProject(base)
        QCOMPARE(rig.editor.model()->selectedCount(), 1);
        QVERIFY(!rig.editor.model()->modified());
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(rig.editor.isOpen());
        QCOMPARE(rig.editor.model()->selectedCount(), 0);
        QVERIFY(rig.editor.keyPressed(Qt::Key_Escape, 0));
        QVERIFY(!rig.editor.isOpen());
    }
};

int main(int argc, char** argv)
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    if (!qEnvironmentVariableIsSet("QT_QPA_FONTDIR"))
        qputenv("QT_QPA_FONTDIR", (qEnvironmentVariable("WINDIR", u"C:\\Windows"_s) + u"\\Fonts"_s).toLocal8Bit());
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    QGuiApplication app(argc, argv);
    TestEditor test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_editor.moc"
