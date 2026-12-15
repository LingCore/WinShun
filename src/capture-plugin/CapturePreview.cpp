// The screen capture's previews (CapturePreview.h): what WinShun.exe's
// Preview.cpp had of the capture before it became a plugin (GitHub #138).

#include "CapturePreview.h"
#include "ToolbarLayout.h"
#include "CaptureSettings.h"

#include "AnnotationModel.h"
#include "Capture.h"
#include "CaptureSession.h"
#include "CaptureFormula.h"
#include "CaptureOcr.h"
#include "FormulaPicture.h"
#include "CapturePointer.h"
#include "AnnotationStyles.h"
#include "CaptureEditor.h"
#include "PinKeyCard.h"
#include "PinKeyLook.h"
#include "WindowFrame.h"
#include "platform/OcrFiles.h"
#include "RawClicks.h"
#include "Presenter.h"
#include "Recorder.h"
#include "RecordingPointer.h"
#include "SystemTheme.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJSValue>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLocale>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QStyleHints>
#include <QSurfaceFormat>
#include <QTimer>
#include <QTemporaryDir>
#include <QTranslator>

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <numbers>
#include <tuple>

using namespace Qt::StringLiterals;

QT_BEGIN_NAMESPACE
// QtGui's own, exported for QTest (qtestmouse.h): mouse input through
// QGuiApplication, as the system's comes, with a press position and its
// grabs. A DragHandler inside a MouseArea needs it: a QMouseEvent sent to
// the window has no press position, and the handler loses the drag to the area.
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local, const QPointF& global, Qt::MouseButtons state,
    Qt::MouseButton button, QEvent::Type type, Qt::KeyboardModifiers mods, int timestamp);
QT_END_NAMESPACE

namespace ws::captureplugin::preview {

namespace {

constexpr auto kCaptureToolsFlag = u"--preview-capture-tools";
constexpr auto kSettingsFlag = u"--preview-capture-settings";
constexpr auto kRecordingFlag = u"--preview-recording";
constexpr auto kLongCaptureFlag = u"--preview-long-capture";
constexpr auto kOcrFlag = u"--preview-ocr";
constexpr auto kPresenterFlag = u"--preview-presenter";
constexpr auto kFormulaFlag = u"--preview-formula";

int g_warnings = 0;
bool g_edges = false; // --edges (or --tree): every grab also writes <png>.edges.txt
QtMessageHandler g_previous = nullptr;
QString g_logPath; // the run is elevated, its console cannot be read

void say(const QString& line)
{
    std::fprintf(stderr, "%s\n", qUtf8Printable(line));
    if (g_logPath.isEmpty())
        return;
    QFile file(g_logPath);
    if (file.open(QIODevice::Append | QIODevice::Text))
        file.write((line + u'\n').toUtf8());
}

void countWarnings(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg)
        ++g_warnings;
    if (g_previous)
        g_previous(type, context, message);
    say((type == QtDebugMsg || type == QtInfoMsg ? u""_s : u"WARNING: "_s) + message);
}

QString valueAfter(const QStringList& args, QStringView flag, const QString& fallback = {})
{
    const qsizetype at = args.indexOf(flag);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : fallback;
}

void pump(int ms)
{
    QElapsedTimer timer;
    timer.start();
    do
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    while (timer.elapsed() < ms);
}

// A window off the screen gets no resize or expose from Windows, so its
// content item would stay 0x0 (and every `parent.width` with it): sized
// here, more than once, as the height follows the width through the
// wrapping. Items are laid out (polished) only for a frame, and a frame
// comes only with a grab here: a grab per pass, thrown away, until the
// height the page asks for is the window's.
void settle(QQuickWindow* window, int passes = 4)
{
    for (int pass = 0; pass < passes; ++pass) {
        window->contentItem()->setSize(QSizeF(window->width(), window->height()));
        pump(200);
        (void)window->grabWindow();
        if (window->contentItem()->height() == window->height() && pass > 0)
            break;
    }
}

// Every visible Rectangle with an edge that is not on a whole device pixel
// (what a 1 px line, a border or a child inset by a border looks like at 150 %),
// in device pixels: "<png>.edges.txt". Thin ones (a separator) and ones with a
// border or a radius are the ones that show.
void writeEdges(QQuickWindow* window, const QString& path)
{
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return;
    const qreal dpr = window->effectiveDevicePixelRatio();
    const auto fraction = [](qreal v) { return std::abs(v - std::round(v)); };
    std::function<void(QQuickItem*, int, const QString&)> walk = [&](QQuickItem* item, int depth, const QString& trail) {
        if (!item->isVisible() || item->opacity() <= 0 || depth > 40)
            return;
        const QString name = QString::fromLatin1(item->metaObject()->className()).section(u'_', 0, 0);
        const QString here = trail + u"/"_s + (item->objectName().isEmpty() ? name : item->objectName());
        if (name == u"QQuickRectangle" && item->width() > 0 && item->height() > 0) {
            const QRectF r = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
            const qreal l = r.left() * dpr, t = r.top() * dpr, rt = r.right() * dpr, b = r.bottom() * dpr;
            qreal bw = 0;
            if (QObject* pen = item->property("border").value<QObject*>())
                bw = pen->property("width").toReal();
            const qreal alpha = item->property("color").value<QColor>().alphaF();
            const bool edge = fraction(l) > 0.02 || fraction(t) > 0.02 || fraction(rt) > 0.02 || fraction(b) > 0.02;
            if (edge && (alpha > 0.02 || bw > 0)) {
                out.write(u"l=%1 t=%2 r=%3 b=%4 | %5x%6 dev | border %7 radius %8 alpha %9 | %10 (qml y=%11 h=%12)"_s
                              .arg(l, 0, 'f', 2).arg(t, 0, 'f', 2).arg(rt, 0, 'f', 2).arg(b, 0, 'f', 2)
                              .arg(rt - l, 0, 'f', 2).arg(b - t, 0, 'f', 2).arg(bw, 0, 'f', 2)
                              .arg(item->property("radius").toReal()).arg(alpha, 0, 'f', 2).arg(here)
                              .arg(item->y(), 0, 'f', 3).arg(item->height(), 0, 'f', 3)
                              .toUtf8() + '\n');
            }
        }
        for (QQuickItem* child : item->childItems())
            walk(child, depth + 1, here);
    };
    walk(window->contentItem(), 0, QString());
}

bool saveGrab(QQuickWindow* window, const QString& path)
{
    const QImage image = window->grabWindow();
    if (g_edges)
        writeEdges(window, path + u".edges.txt"_s);
    const bool saved = !image.isNull() && image.save(path, "PNG");
    say(u"%1 %2 %3x%4"_s.arg(saved ? u"saved"_s : u"NOT saved"_s, path).arg(image.width()).arg(image.height()));
    return saved;
}

// Off the screen, never activated: the software renderer draws what is
// shown, and the grab takes the frame.
void showOffScreen(QQuickWindow* window)
{
    window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    window->setProperty("_q_showWithoutActivating", true);
    window->setMaximumHeight(32000); // taller than the screen, for a whole page at a time
    // Win32 window coordinates are limited to 32767 physical pixels. Keep
    // the offscreen position below that even at 200% and larger scales.
    const int offscreen = static_cast<int>(std::floor(24000 / window->devicePixelRatio()));
    window->setPosition(offscreen, offscreen);
    window->show();
}

int finish(QQuickWindow* window, bool saved)
{
    window->hide();
    delete window;
    say(u"%1 warning(s)"_s.arg(g_warnings));
    return saved ? std::min(g_warnings, 100) : 4;
}

// Repeater delegates belong to the visual tree, not necessarily to the
// window's QObject tree.
QQuickItem* visualItem(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name)
        return root;
    for (QQuickItem* child : root->childItems()) {
        if (auto* found = visualItem(child, name))
            return found;
    }
    return nullptr;
}

int runSettings(const QStringList& args)
{
    const QDir out(valueAfter(args, kSettingsFlag));
    QTemporaryDir temporary;
    if (!temporary.isValid())
        return 4;
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s)))
        QCoreApplication::installTranslator(&translator);
    CaptureSettings editor(temporary.filePath(u"capture.ini"_s));
    WindowFrame frame(false);
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureSettingsWindow"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(&editor)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) { say(component.errorString()); return 3; }
    frame.setWindow(window);
    editor.setWindow(window);
    window->resize(560, 640);
    showOffScreen(window);
    settle(window);
    // 游戏和全屏程序里按截图快捷键: each choice reaches the editor and the isolated file, ending on 直接截图.
    QObject* toggle = window->findChild<QObject*>(u"captureGuardedKeysTabs"_s);
    bool ok = toggle != nullptr;
    if (toggle) {
        for (const int mode : {1, 2, 0}) {
            QMetaObject::invokeMethod(toggle, "activated", Q_ARG(int, mode));
            settle(window);
            ok = ok && editor.captureGuardedKeys() == mode
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).guardedKeys == mode
                && toggle->property("current").toInt() == mode;
        }
    }
    if (!ok)
        qWarning("capture settings: the guarded keys' choice did not update the editor and isolated file");
    // 截图时显示快捷键提示: on by default, off and on again through the switch.
    if (QObject* hints = window->findChild<QObject*>(u"captureKeyHintsSwitch"_s)) {
        bool switched = editor.captureKeyHints() && hints->property("checked").toBool();
        for (const bool enabled : {false, true}) {
            QMetaObject::invokeMethod(hints, "toggled", Q_ARG(bool, enabled));
            settle(window);
            switched = switched && editor.captureKeyHints() == enabled
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).keyHints == enabled
                && hints->property("checked").toBool() == enabled;
        }
        say(u"captureKeyHintsSwitch: %1"_s.arg(switched ? u"ok"_s : u"WRONG"_s));
        ok = ok && switched;
    } else {
        say(u"captureKeyHintsSwitch: not found"_s);
        ok = false;
    }
    // 框选时只检测窗口 (#360): off by default, on and off again through the switch.
    if (QObject* windows = window->findChild<QObject*>(u"captureWindowsOnlySwitch"_s)) {
        bool switched = !editor.captureWindowsOnly() && !windows->property("checked").toBool();
        for (const bool enabled : {true, false}) {
            QMetaObject::invokeMethod(windows, "toggled", Q_ARG(bool, enabled));
            settle(window);
            switched = switched && editor.captureWindowsOnly() == enabled
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).windowsOnly == enabled
                && windows->property("checked").toBool() == enabled;
        }
        say(u"captureWindowsOnlySwitch: %1"_s.arg(switched ? u"ok"_s : u"WRONG"_s));
        ok = ok && switched;
    } else {
        say(u"captureWindowsOnlySwitch: not found"_s);
        ok = false;
    }
    // 识别出的文字自动合并换行: off by default, on and off again through its switch, saved at once.
    {
        QObject* row = window->findChild<QObject*>(u"captureOcrMergeLinesSwitch"_s);
        QObject* mergeSwitch = row ? row->findChild<QObject*>(u"toggleRowSwitch"_s) : nullptr;
        bool switched = mergeSwitch && !editor.captureOcrMergeLines() && !mergeSwitch->property("checked").toBool();
        for (const bool enabled : {true, false}) {
            if (!switched)
                break;
            QMetaObject::invokeMethod(mergeSwitch, "toggled", Q_ARG(bool, enabled));
            settle(window);
            switched = editor.captureOcrMergeLines() == enabled && mergeSwitch->property("checked").toBool() == enabled
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).ocrMergeLines == enabled;
        }
        say(u"captureOcrMergeLinesSwitch: %1"_s.arg(switched ? u"ok"_s : mergeSwitch ? u"WRONG"_s : u"not found"_s));
        ok = ok && switched;
    }
    // 识别后显示结果卡片: on by default, off and on again through the switch.
    if (QObject* bubble = window->findChild<QObject*>(u"captureOcrBubbleSwitch"_s)) {
        bool switched = editor.captureOcrBubble() && bubble->property("checked").toBool();
        for (const bool enabled : {false, true}) {
            QMetaObject::invokeMethod(bubble, "toggled", Q_ARG(bool, enabled));
            settle(window);
            switched = switched && editor.captureOcrBubble() == enabled
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).ocrBubble == enabled
                && bubble->property("checked").toBool() == enabled;
        }
        say(u"captureOcrBubbleSwitch: %1"_s.arg(switched ? u"ok"_s : u"WRONG"_s));
        ok = ok && switched;
    } else {
        say(u"captureOcrBubbleSwitch: not found"_s);
        ok = false;
    }
    if (QObject* secs = window->findChild<QObject*>(u"captureOcrBubbleSecondsTabs"_s)) {
        bool switched = editor.captureOcrBubbleSeconds() == 2 && secs->property("current").toInt() == 0;
        for (const auto [index, value] : std::array {std::pair {1, 4}, std::pair {2, 0}, std::pair {0, 2}}) {
            QMetaObject::invokeMethod(secs, "activated", Q_ARG(int, index));
            settle(window);
            switched = switched && editor.captureOcrBubbleSeconds() == value
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).ocrBubbleSeconds == value
                && secs->property("current").toInt() == index;
        }
        say(u"captureOcrBubbleSecondsTabs: %1"_s.arg(switched ? u"ok"_s : u"WRONG"_s));
        ok = ok && switched;
    } else {
        say(u"captureOcrBubbleSecondsTabs: not found"_s);
        ok = false;
    }
    // The choices drawn as segmented tabs (ScopeTabs): each one reaches the
    // editor and the isolated file, and the tabs show it as current; each
    // ends on its default again, for the pictures.
    const auto choose = [&](const char* name, int index, const char* property, const QVariant& expected,
                            const std::function<QVariant(const CaptureOptions&)>& stored) {
        QObject* tabs = window->findChild<QObject*>(QString::fromLatin1(name));
        if (!tabs)
            return false;
        QMetaObject::invokeMethod(tabs, "activated", Q_ARG(int, index));
        settle(window);
        const bool chosen = editor.property(property) == expected
            && stored(CaptureOptions::load(temporary.filePath(u"capture.ini"_s))) == expected
            && tabs->property("current").toInt() == index;
        say(u"%1 -> %2: %3"_s.arg(QString::fromLatin1(name)).arg(index).arg(chosen ? u"ok"_s : u"WRONG"_s));
        return chosen;
    };
    bool choices = choose("captureDelayTabs", 0, "captureDelay", 3, [](const CaptureOptions& o) { return QVariant(o.delay); })
        && choose("captureDelayTabs", 1, "captureDelay", 5, [](const CaptureOptions& o) { return QVariant(o.delay); })
        && choose("captureHistoryTabs", 2, "captureHistoryCount", 30, [](const CaptureOptions& o) { return QVariant(o.historyCount); })
        && choose("captureHistoryTabs", 1, "captureHistoryCount", 10, [](const CaptureOptions& o) { return QVariant(o.historyCount); })
        && choose("capturePinClickTabs", 2, "capturePinDoubleClick", u"collapse"_s, [](const CaptureOptions& o) { return QVariant(o.pinDoubleClick); })
        && choose("capturePinClickTabs", 0, "capturePinDoubleClick", u"reset"_s, [](const CaptureOptions& o) { return QVariant(o.pinDoubleClick); });
    // 录屏保存文件夹: the default one named until a folder is chosen; a chosen
    // one reaches the isolated file (the recording panel reads it there) and the row.
    if (QObject* row = window->findChild<QObject*>(u"captureRecordingFolderRow"_s)) {
        const QString chosen = QDir::toNativeSeparators(temporary.filePath(u"录屏"_s));
        bool folder = editor.captureRecordingFolder().isEmpty() && !capture::Recorder::defaultFolder().isEmpty()
            && row->property("description").toString() == capture::Recorder::defaultFolder();
        editor.setCaptureRecordingFolder(chosen);
        settle(window);
        folder = folder && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).recordingFolder == chosen
            && row->property("description").toString() == chosen;
        editor.setCaptureRecordingFolder({});
        settle(window);
        folder = folder && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).recordingFolder.isEmpty()
            && row->property("description").toString() == capture::Recorder::defaultFolder();
        say(u"captureRecordingFolderRow: %1"_s.arg(folder ? u"ok"_s : u"WRONG"_s));
        choices = choices && folder;
    } else {
        say(u"captureRecordingFolderRow: not found"_s);
        choices = false;
    }
    // The 工具条 tab (#57, #579): the toolbar's two rows, its buttons to be
    // switched by a click and put elsewhere by a drag. Real presses on the
    // window: 重做 clicked off and on, 复制 dragged to the front of its row,
    // 长截图 dragged up into the first row, the rows pictured so, then
    // 恢复默认. Each step is read back from the isolated file.
    if (auto* toolbarEditor = visualItem(window->contentItem(), u"captureToolbarEditor"_s)) {
        QObject* options = window->findChild<QObject*>(u"captureOptions"_s);
        const int previousGroup = options ? options->property("currentGroup").toInt() : 0;
        if (options)
            options->setProperty("currentGroup", 6);
        settle(window);
        const auto stored = [&] { return CaptureOptions::load(temporary.filePath(u"capture.ini"_s)); };
        const auto keyOf = [&](const QString& id) { return visualItem(toolbarEditor, u"captureToolbarEditorKey_"_s + id); };
        const auto middle = [&](QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint(); };
        const auto rowsNow = [&] { return editor.captureToolbarOrder().split(u'|'); };
        int timestamp = 0;
        const auto mouse = [&](QEvent::Type type, QPoint at, Qt::MouseButtons held) {
            timestamp += type == QEvent::MouseButtonRelease ? 1000 : 16; // a press after a release is no double click
            qt_handleMouseEvent(window, at, window->mapToGlobal(at), held, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                type, Qt::NoModifier, timestamp);
            QCoreApplication::processEvents();
        };
        const auto click = [&](QQuickItem* item) {
            const QPoint at = middle(item);
            mouse(QEvent::MouseMove, at, Qt::NoButton);
            mouse(QEvent::MouseButtonPress, at, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, at, Qt::NoButton);
        };
        bool toolbar = keyOf(u"redo"_s) && keyOf(u"copy"_s) && keyOf(u"long"_s) && keyOf(u"rect"_s);
        if (toolbar) {
            const QString ownOrder = editor.captureToolbarOrder();
            toolbar = toolbar && !editor.captureToolbarChanged() && stored().toolbarOrder.isEmpty();
            // A click: off the toolbar, and on again.
            click(keyOf(u"redo"_s));
            settle(window);
            const bool off = editor.captureToolbarHidden() == u"redo"_s && stored().toolbarHidden == u"redo"_s
                && keyOf(u"redo"_s)->property("off").toBool() && editor.captureToolbarOrder() == ownOrder;
            click(keyOf(u"redo"_s));
            settle(window);
            const bool on = editor.captureToolbarHidden().isEmpty() && !keyOf(u"redo"_s)->property("off").toBool();
            // A tool too (they were always shown before #579).
            click(keyOf(u"rect"_s));
            settle(window);
            const bool toolOff = stored().toolbarHidden == u"rect"_s;
            say(u"captureToolbarEditor click: redo off %1, on %2, rect off %3"_s.arg(off).arg(on).arg(toolOff));
            // A drag, in steps as a hand makes it: 复制 to the first place of its row.
            const auto drag = [&](const QString& id, QPoint to) {
                const QPoint from = middle(keyOf(id));
                mouse(QEvent::MouseMove, from, Qt::NoButton);
                mouse(QEvent::MouseButtonPress, from, Qt::LeftButton);
                for (int step = 1; step <= 8; ++step) {
                    mouse(QEvent::MouseMove, from + (to - from) * step / 8, Qt::LeftButton);
                    pump(15);
                }
                mouse(QEvent::MouseButtonRelease, to, Qt::NoButton);
                settle(window);
                pump(250); // the keys glide to their places
            };
            const QPoint firstPlace = middle(keyOf(rowsNow().value(0).split(u',').value(0)));
            drag(u"copy"_s, firstPlace - QPoint(4, 0));
            const bool front = rowsNow().value(0).startsWith(u"copy,"_s) && stored().toolbarOrder == editor.captureToolbarOrder()
                && editor.captureToolbarHidden() == u"rect"_s; // a drag is no click: nothing switched
            // 长截图 from the second row up into the first, onto its last place.
            const QPoint lastPlace = middle(keyOf(rowsNow().value(0).split(u',').last()));
            drag(u"long"_s, lastPlace + QPoint(20, 0));
            const bool lifted = rowsNow().value(0).endsWith(u",long"_s) && !rowsNow().value(1).contains(u"long"_s)
                && stored().toolbarOrder == editor.captureToolbarOrder();
            // Where it is drawn is where the settings have it: the first key of the first row at its left end.
            const QPointF copyAt = keyOf(u"copy"_s)->mapToItem(toolbarEditor, QPointF(0, 0));
            const bool drawn = qAbs(copyAt.x() - 4) < 0.5 && qAbs(copyAt.y() - 4) < 0.5;
            say(u"captureToolbarEditor drag: copy to the front %1, long up a row %2, drawn there %3 (%4,%5); order %6"_s
                    .arg(front).arg(lifted).arg(drawn).arg(copyAt.x()).arg(copyAt.y()).arg(editor.captureToolbarOrder()));
            // The hand moves off the toolbar before the picture, so 长截图's hover tip is not over its row.
            mouse(QEvent::MouseMove, toolbarEditor->mapToScene(QPointF(toolbarEditor->width() / 2, toolbarEditor->height() + 60)).toPoint(),
                Qt::NoButton);
            settle(window);
            pump(400);
            const bool saved = saveGrab(window, out.filePath(u"capture-toolbar-order.png"_s));
            // 恢复默认: shows while something is changed, and puts all of it back.
            auto* reset = visualItem(window->contentItem(), u"captureToolbarReset"_s);
            const bool offered = reset && reset->isVisible() && editor.captureToolbarChanged();
            if (reset)
                click(reset);
            settle(window);
            pump(250);
            const bool back = editor.captureToolbarOrder() == ownOrder && editor.captureToolbarHidden().isEmpty()
                && stored().toolbarOrder.isEmpty() && stored().toolbarHidden.isEmpty() && reset && !reset->isVisible();
            say(u"captureToolbarEditor reset: offered %1, back %2"_s.arg(offered).arg(back));
            toolbar = toolbar && off && on && toolOff && front && lifted && drawn && saved && offered && back;
        }
        say(u"captureToolbarEditor: %1"_s.arg(toolbar ? u"ok"_s : u"WRONG"_s));
        choices = choices && toolbar;
        if (options)
            options->setProperty("currentGroup", previousGroup);
    } else {
        say(u"captureToolbarEditor: not found"_s);
        choices = false;
    }
    if (!choices)
        qWarning("capture settings: a segmented choice did not update the editor and isolated file");
    ok = ok && choices;
    // 按键 (#187): keys pressed in the key boxes. A letter the capture needs
    // (S, the pointer) is refused for 保存, with why under the row, and
    // nothing stored; Ctrl+Shift+S is taken and stored; a letter alone, L, is
    // taken for 长截图 (#455); an arrow for 关闭贴图 is refused. Pictured so
    // (the 恢复默认 and the words), then put back.
    {
        using capture::KeyAction;
        QObject* options = window->findChild<QObject*>(u"captureOptions"_s);
        QQuickItem* save = visualItem(window->contentItem(), u"captureKeySave"_s);
        QQuickItem* close = visualItem(window->contentItem(), u"captureKeyPinClose"_s);
        const auto rowOf = [](QQuickItem* item) {
            while (item && item->metaObject()->indexOfProperty("keyId") < 0)
                item = item->parentItem();
            return item;
        };
        const auto press = [&](QQuickItem* box, int key, Qt::KeyboardModifiers mods) {
            QMetaObject::invokeMethod(box, "keyPressed", Q_ARG(int, key), Q_ARG(int, int(mods)), Q_ARG(int, 0));
            settle(window);
            return rowOf(box)->property("error").toString();
        };
        const auto stored = [&](KeyAction action) {
            return CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).keys.key(action);
        };
        bool keys = options && save && close && rowOf(save) && rowOf(close);
        if (keys) {
            const int previousGroup = options->property("currentGroup").toInt();
            options->setProperty("currentGroup", 1);
            settle(window);
            const QString refused = press(save, Qt::Key_S, Qt::NoModifier);
            keys = !refused.isEmpty() && stored(KeyAction::Save) == QKeyCombination(Qt::ControlModifier, Qt::Key_S);
            const QString taken = press(save, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
            keys = keys && taken.isEmpty() && stored(KeyAction::Save) == QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier, Qt::Key_S)
                && editor.options().keys.text(KeyAction::Save) == u"Ctrl+Shift+S"_s;
            QQuickItem* longKey = visualItem(window->contentItem(), u"captureKeyLong"_s);
            const QString letter = longKey && rowOf(longKey) ? press(longKey, Qt::Key_L, Qt::NoModifier) : u"no 长截图 row"_s;
            keys = keys && letter.isEmpty() && stored(KeyAction::Long) == QKeyCombination(Qt::Key_L)
                && editor.options().keys.text(KeyAction::Long) == u"L"_s;
            const QString arrow = press(close, Qt::Key_Left, Qt::NoModifier);
            keys = keys && !arrow.isEmpty() && stored(KeyAction::PinClose) == QKeyCombination(Qt::Key_Escape);
            say(u"key boxes: refused \"%1\", \"%2\"; taken: %3"_s.arg(refused, arrow).arg(keys ? u"ok"_s : u"WRONG"_s));
            const int width = (std::max)(560, window->minimumWidth());
            auto* flick = window->findChild<QQuickItem*>(u"captureSettingsFlick"_s);
            window->resize(width, 640);
            settle(window);
            if (flick)
                window->resize(width, static_cast<int>(std::ceil(window->height() - flick->height() + flick->property("contentHeight").toReal())));
            settle(window);
            keys = saveGrab(window, out.filePath(u"capture-keys-states.png"_s)) && keys;
            editor.resetCaptureKey(u"Save"_s);
            editor.resetCaptureKey(u"Long"_s);
            press(close, Qt::Key_Escape, Qt::NoModifier);
            settle(window);
            keys = keys && stored(KeyAction::Save) == QKeyCombination(Qt::ControlModifier, Qt::Key_S)
                && stored(KeyAction::Long) == QKeyCombination(Qt::ControlModifier, Qt::Key_L)
                && rowOf(close)->property("error").toString().isEmpty();
            options->setProperty("currentGroup", previousGroup);
            window->resize(560, 640);
            settle(window);
        }
        if (!keys)
            qWarning("capture settings: the key boxes did not take, refuse or store keys as they should");
        ok = ok && keys;
    }
    // 截图并直接复制 (#612): the key its row records is the editor's and the
    // file's; what went wrong registering it shows under that row and not
    // under 截图并直接贴图's; 清除 (the row records none) takes both away.
    {
        QQuickItem* row = window->findChild<QQuickItem*>(u"captureCopyCaptureHotkey"_s);
        QQuickItem* pinRow = window->findChild<QQuickItem*>(u"capturePinCaptureHotkey"_s);
        bool copyKey = row && pinRow;
        if (copyKey) {
            const auto stored = [&] { return CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).copyCaptureHotkey; };
            QMetaObject::invokeMethod(row, "recorded", Q_ARG(QString, u"F2"_s));
            settle(window);
            copyKey = editor.captureCopyCaptureHotkey() == u"F2" && stored() == u"F2" && row->property("hotkey").toString() == u"F2";
            CaptureSettings::Problems said = editor.problems();
            said.copyCaptureHotkey = u"F2 is another program's"_s;
            editor.setProblems(said);
            settle(window);
            copyKey = copyKey && row->property("bodyShown").toBool() && !pinRow->property("bodyShown").toBool();
            said.copyCaptureHotkey.clear();
            editor.setProblems(said);
            QMetaObject::invokeMethod(row, "recorded", Q_ARG(QString, QString()));
            settle(window);
            copyKey = copyKey && editor.captureCopyCaptureHotkey().isEmpty() && stored().isEmpty() && !row->property("bodyShown").toBool();
        }
        say(u"captureCopyCaptureHotkey row: %1"_s.arg(copyKey ? u"ok"_s : row ? u"WRONG"_s : u"not found"_s));
        // 选好就复制 on (#589): the 工具条 tab says first that no toolbar
        // comes now, with the switch a click away; off, nothing is said.
        QObject* options = window->findChild<QObject*>(u"captureOptions"_s);
        bool noted = options != nullptr;
        if (options) {
            const int previousGroup = options->property("currentGroup").toInt();
            options->setProperty("currentGroup", 6);
            settle(window);
            QQuickItem* note = window->findChild<QQuickItem*>(u"captureToolbarNeverShown"_s);
            QObject* off = window->findChild<QObject*>(u"captureToolbarCopyOnSelectOff"_s);
            noted = note && off && !note->isVisible();
            editor.setCaptureCopyOnSelect(true);
            settle(window);
            noted = noted && note->isVisible() && note->height() > 0;
            if (noted) {
                const int width = (std::max)(560, window->minimumWidth());
                window->resize(width, 520);
                settle(window);
                noted = saveGrab(window, out.filePath(u"capture-toolbar-copy-on-select.png"_s));
                QMetaObject::invokeMethod(off, "clicked");
                settle(window);
                noted = noted && !editor.captureCopyOnSelect() && !note->isVisible()
                    && !CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).copyOnSelect;
                window->resize(560, 640);
            }
            editor.setCaptureCopyOnSelect(false);
            options->setProperty("currentGroup", previousGroup);
            settle(window);
        }
        say(u"captureToolbarNeverShown note: %1"_s.arg(noted ? u"ok"_s : u"WRONG"_s));
        // 晾衣绳: nothing hangs by itself unless asked for. The row is there
        // with the line on and off as a new user finds it, what it is turned
        // to is kept in the file, and the look after a screenshot that hangs
        // by itself comes and goes with it.
        bool hangs = options != nullptr;
        if (options) {
            const int previousGroup = options->property("currentGroup").toInt();
            options->setProperty("currentGroup", 2);
            const int width = (std::max)(560, window->minimumWidth());
            window->resize(width, 2400);
            settle(window);
            QQuickItem* autoRow = window->findChild<QQuickItem*>(u"captureLineAutoRow"_s);
            QQuickItem* peekRow = window->findChild<QQuickItem*>(u"captureLinePeekRow"_s);
            const auto stored = [&] { return CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).lineAuto; };
            hangs = autoRow && peekRow && autoRow->isVisible() && !peekRow->isVisible() && !editor.captureLineAuto();
            hangs = hangs && saveGrab(window, out.filePath(u"capture-line.png"_s));
            if (hangs) {
                QObject* toggle = autoRow->findChild<QObject*>(u"toggleRowSwitch"_s);
                hangs = toggle && QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, true));
                settle(window);
                hangs = hangs && editor.captureLineAuto() && stored() && autoRow->isVisible() && peekRow->isVisible();
                hangs = saveGrab(window, out.filePath(u"capture-line-auto.png"_s)) && hangs;
                editor.setCaptureLine(false);
                settle(window);
                hangs = hangs && !autoRow->isVisible();
                editor.setCaptureLine(true);
                editor.setCaptureLineAuto(false);
            }
            window->resize(560, 640);
            options->setProperty("currentGroup", previousGroup);
            settle(window);
        }
        say(u"captureLineAuto row: %1"_s.arg(hangs ? u"ok"_s : u"WRONG"_s));
        if (!hangs)
            qWarning("capture settings: the 晾衣绳's automatic-hang row is missing, not stored, or does not take its sub-row with it");
        ok = ok && hangs;
        if (!noted)
            qWarning("capture settings: the toolbar tab did not say that 选好就复制 leaves no toolbar, or its button did not turn it off");
        ok = ok && noted;
        if (!copyKey)
            qWarning("capture settings: the capture-and-copy hotkey row did not record, report or clear its key");
        ok = ok && copyKey;
    }
    if (args.contains(u"--pin-image"_s)) {
        if (QObject* options = window->findChild<QObject*>(u"captureOptions"_s))
            options->setProperty("currentGroup", 4);
        settle(window);
        auto* row = window->findChild<QQuickItem*>(u"capturePinImageHotkey"_s);
        ok = ok && row;
        if (row) {
            for (QQuickItem* item = row->parentItem(); item; item = item->parentItem()) {
                if (item->metaObject()->indexOfProperty("contentY") < 0)
                    continue;
                const qreal y = row->mapToItem(item, QPointF()).y() + item->property("contentY").toReal() - 24;
                const qreal limit = (std::max)(qreal(0), item->property("contentHeight").toReal() - item->height());
                item->setProperty("contentY", std::clamp(y, qreal(0), limit));
                break;
            }
            settle(window);
            const QRectF rect = row->mapRectToItem(window->contentItem(), row->boundingRect());
            ok = ok && row->isVisible() && QRectF(QPointF(), window->contentItem()->size()).contains(rect);
            say(u"pin image shortcut: %1; %2; visible=%3"_s.arg(row->property("title").toString(),
                row->property("description").toString()).arg(ok));
        }
    }
    // --groups: every tab, each in a window tall enough for all of it, as
    // capture-settings-<n>.png, in a window as wide as it opens (720) or
    // --width (560 is its narrowest).
    if (args.contains(u"--groups"_s)) {
        const int asked = valueAfter(args, u"--width", u"720"_s).toInt();
        QObject* options = window->findChild<QObject*>(u"captureOptions"_s);
        auto* flick = window->findChild<QQuickItem*>(u"captureSettingsFlick"_s);
        bool all = options && flick;
        const int count = options ? options->property("groups").toList().size() : 0;
        for (int group = 0; all && group < count; ++group) {
            options->setProperty("currentGroup", group);
            const int width = (std::max)(asked, window->minimumWidth()); // as the desktop keeps it
            window->resize(width, 640);
            settle(window);
            const qreal chrome = window->height() - flick->height();
            window->resize(width, static_cast<int>(std::ceil(chrome + flick->property("contentHeight").toReal())));
            settle(window);
            all = saveGrab(window, out.filePath(u"capture-settings-%1.png"_s.arg(group))) && all;
        }
        return finish(window, ok && all);
    }
    const bool saved = saveGrab(window, out.filePath(u"capture-settings.png"_s));
    return finish(window, ok && saved);
}

// --preview-formula <folder> [--components <dir>] [--ocr-dir <dir>] [--english] [--dark] [--scale 1.5]:
// 公式识别's window (FormulaPanel.qml) in its states, formula-<state>.png. Win顺's
// formula_model tool is played here: the model missing, being downloaded, its
// download failed. With --components holding the model (formula-mfr-1.5) and
// --app-dir ONNX Runtime, a formula drawn here is read for real, copied in each
// format (the copies are caught: nothing reaches the clipboard), and edited into
// one that cannot be drawn; a picture with no formula says so.
int runFormula(const QStringList& args)
{
    const QDir out(valueAfter(args, kFormulaFlag));
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    // No model at first (an empty folder): the states before it is there.
    ocr::setComponentsRoot(out.filePath(u"components"_s));
    // ONNX Runtime: in --ocr-dir (a build folder has it with the words' reader), else Win顺's.
    capture::CaptureFormula formula(valueAfter(args, u"--ocr-dir", valueAfter(args, u"--app-dir", qEnvironmentVariable("WS_APP_DIR"))));
    QJsonObject state {{u"installed"_s, false}, {u"busy"_s, false}, {u"progress"_s, 0.0}, {u"status"_s, QString()},
        {u"size"_s, u"115 MB"_s}};
    formula.setModelCall([&state](const QString&, const std::function<void(const QJsonObject&, const QString&)>& answer) {
        answer(state, {});
    });
    QString copied;
    QString copiedAs;
    QImage copiedLook;
    QObject::connect(&formula, &capture::CaptureFormula::copyFormulaRequested, &formula,
        [&](const QString& text, const QString& format, const QByteArray& look) {
            copied = text;
            copiedAs = format;
            copiedLook = QImage::fromData(look, "PNG");
        });
    WindowFrame frame(false);
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    QQmlComponent component(&engine, u"WinShun"_s, u"FormulaPanel"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"formula"_s, QVariant::fromValue(&formula)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) {
        say(component.errorString());
        return 3;
    }
    frame.setWindow(window);
    showOffScreen(window);
    const auto shot = [&](const QString& name) {
        settle(window);
        return saveGrab(window, out.filePath(u"formula-%1.png"_s.arg(name)));
    };
    const auto item = [&](const char* name) { return window->findChild<QQuickItem*>(QString::fromLatin1(name)); };

    // As a capture of a formula on the screen at 100%: black on white.
    const QString quadratic = u"x=\\frac{-b\\pm\\sqrt{b^{2}-4ac}}{2a}"_s;
    const QImage picture = capture::FormulaPicture(quadratic, 22, Qt::black).image(1, 10, Qt::white);
    bool all = !picture.isNull();

    const auto check = [&](const QString& what, bool right) {
        say(u"%1: %2"_s.arg(what, right ? u"ok"_s : u"FAIL"_s));
        all = right && all;
    };
    formula.read(picture);
    check(u"missing"_s, formula.model() == u"missing" && formula.modelSize() == u"115 MB" && !formula.busy());
    all = shot(u"missing"_s) && all;
    state[u"busy"_s] = true;
    state[u"progress"_s] = 0.42;
    formula.downloadModel();
    check(u"downloading"_s, formula.model() == u"downloading" && qFuzzyCompare(formula.progress(), 0.42));
    all = shot(u"downloading"_s) && all;
    state[u"busy"_s] = false;
    state[u"status"_s] = u"下载没有完成，请检查网络后重试，或从本地安装模型文件。"_s;
    formula.cancelDownload();
    check(u"failed"_s, formula.model() == u"missing" && formula.modelStatus() == state[u"status"_s].toString());
    all = shot(u"failed"_s) && all;

    // The model comes: the picture waiting for it is read.
    const QString components = valueAfter(args, u"--components");
    if (!components.isEmpty())
        ocr::setComponentsRoot(components);
    if (!formula.modelReady()) {
        say(u"no model under --components with ONNX Runtime in --ocr-dir: the reading is not checked"_s);
        // Copied all the same (GitHub #514): in each form, with the formula
        // drawn for the history, black on white, 11 pt drawn 3 times over.
        const std::pair<QString, QString> forms[] {{u"latex"_s, quadratic}, {u"markdown"_s, u"$$\n"_s},
            {u"typst"_s, u"$ "_s}, {u"word"_s, u"<math"_s}};
        for (const auto& [name, start] : forms) {
            formula.setFormat(name);
            copied.clear();
            copiedLook = {};
            formula.copy(quadratic);
            const bool drawn = copiedLook.width() > copiedLook.height() && copiedLook.height() >= 3 * 15
                && copiedLook.pixelColor(0, 0) == Qt::white;
            check(u"copy %1, drawn %2x%3"_s.arg(name).arg(copiedLook.width()).arg(copiedLook.height()),
                copiedAs == name && copied.startsWith(start) && drawn);
            if (name == u"latex")
                all = copiedLook.save(out.filePath(u"formula-look.png"_s)) && all;
        }
        formula.setFormat(u"latex"_s);
        copied.clear();
        copiedLook = {};
        formula.copy(u"\\frac{a}{b}}"_s); // cannot be drawn: the text alone
        check(u"copy what cannot be drawn: no picture"_s, copied == u"\\frac{a}{b}}"_s && copiedLook.isNull());
        return finish(window, all);
    }
    state[u"installed"_s] = true;
    state[u"status"_s] = QString();
    const auto waitRead = [&] {
        QElapsedTimer clock;
        clock.start();
        while (formula.busy() && clock.elapsed() < 30000)
            pump(50);
        settle(window);
    };
    formula.refresh();
    check(u"reading starts"_s, formula.busy() && formula.model() == u"ready");
    all = shot(u"reading"_s) && all;
    waitRead();
    auto* source = item("formulaSource");
    auto* drawing = item("formulaDrawing");
    auto* copy = item("formulaCopy");
    const QString read = formula.latex();
    const bool readRight = formula.model() == u"ready" && !formula.busy() && formula.message().isEmpty() && source
        && source->property("text").toString() == read && drawing && drawing->property("error").toString().isEmpty()
        && read.contains(u"\\frac") && read.contains(u"\\sqrt");
    say(u"read: %1 (unsure %2) -> %3"_s.arg(read, formula.unsure() ? u"yes"_s : u"no"_s, readRight ? u"ok"_s : u"FAIL"_s));
    all = readRight && shot(u"ready"_s) && all;

    // Each format, by the 复制 button as a click has it.
    const std::pair<QString, QString> formats[] {{u"markdown"_s, u"$$\n"_s}, {u"typst"_s, u"$ "_s}, {u"latex"_s, QString()},
        {u"word"_s, u"<math"_s}};
    for (const auto& [name, start] : formats) {
        formula.setFormat(name);
        copied.clear();
        copiedLook = {};
        if (copy)
            QMetaObject::invokeMethod(copy, "clicked");
        // With the formula drawn for the history (GitHub #514): black on
        // white, wider than high, 11 pt drawn 3 times over.
        const bool drawn = copiedLook.width() > copiedLook.height() && copiedLook.height() >= 3 * 15
            && copiedLook.pixelColor(0, 0) == Qt::white;
        const bool right = !copied.isEmpty() && (start.isEmpty() ? copied == read : copied.startsWith(start)) && copiedAs == name
            && drawn;
        say(u"copy %1: %2, drawn %3x%4 -> %5"_s.arg(name, copied.left(80).replace(u'\n', u' ')).arg(copiedLook.width())
                .arg(copiedLook.height()).arg(right ? u"ok"_s : u"FAIL"_s));
        all = right && all;
        if (name == u"latex")
            all = copiedLook.save(out.filePath(u"formula-look.png"_s)) && all;
    }
    all = shot(u"word"_s) && all; // 已复制 in the header, Word 公式 chosen

    // Edited into one that cannot be drawn: said so, nothing to export.
    if (source)
        source->setProperty("text", u"\\frac{a}{b}}"_s);
    settle(window);
    auto* exportButton = item("formulaExport");
    const bool broken = drawing && !drawing->property("error").toString().isEmpty() && exportButton
        && !exportButton->property("enabled").toBool();
    say(u"broken: %1 -> %2"_s.arg(drawing ? drawing->property("error").toString() : u"no drawing"_s, broken ? u"ok"_s : u"FAIL"_s));
    all = broken && shot(u"broken"_s) && all;

    // A picture with no formula in it.
    QImage blank(240, 60, QImage::Format_RGB32);
    blank.fill(Qt::white);
    formula.read(blank);
    waitRead();
    const bool none = !formula.message().isEmpty() && !(copy && copy->property("enabled").toBool());
    say(u"none: %1 -> %2"_s.arg(formula.message(), none ? u"ok"_s : u"FAIL"_s));
    all = none && shot(u"none"_s) && all;
    formula.setFormat(u"latex"_s);
    return finish(window, all);
}

int runOcr(const QStringList& args)
{
    const QDir out(valueAfter(args, kOcrFlag));
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    ocr::setComponentsRoot(out.filePath(u"components"_s));
    // --table and --picture read for real: the reader's files in --ocr-dir, else --app-dir
    // (its thread takes the folder when it starts, with the reader).
    capture::CaptureOcr::setProgramFolder(args.contains(u"--table"_s) || args.contains(u"--picture"_s)
            ? valueAfter(args, u"--ocr-dir", valueAfter(args, u"--app-dir"))
            : out.filePath(u"no-bundled-copy"_s));
    capture::CaptureOcr reader;
    WindowFrame frame(false);
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    // --key-again: "再按一次 … 截图" over a game (KeyAgainHint.qml), key-again.png: as wide as its words.
    if (args.contains(u"--key-again"_s)) {
        QQmlComponent hint(&engine, u"WinShun"_s, u"KeyAgainHint"_s);
        auto* window = qobject_cast<QQuickWindow*>(hint.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(&frame)}}));
        if (!window) { say(hint.errorString()); return 3; }
        frame.setWindow(window);
        window->setProperty("key", u"Ctrl+Alt+A"_s);
        window->setProperty("what", QCoreApplication::translate("ws::captureplugin::CaptureApp", "截图"));
        showOffScreen(window);
        settle(window);
        const auto* words = window->findChild<QQuickItem*>(u"keyAgainWords"_s);
        const bool fits = words && words->width() > 0 && window->width() >= words->width() + 24;
        say(u"key again: %1 x %2, words %3 -> %4"_s.arg(window->width()).arg(window->height())
                .arg(words ? words->width() : 0).arg(fits ? u"ok"_s : u"FAIL"_s));
        return finish(window, saveGrab(window, out.filePath(u"key-again.png"_s)) && fits);
    }
    // --bubble: 识别屏幕文字's card (#198) in its three states, ocr-bubble-<state>.png.
    if (args.contains(u"--bubble"_s)) {
        QQmlComponent card(&engine, u"WinShun"_s, u"OcrBubble"_s);
        auto* window = qobject_cast<QQuickWindow*>(card.createWithInitialProperties({
            {u"frame"_s, QVariant::fromValue(&frame)}, {u"host"_s, QVariant::fromValue<QObject*>(&reader)}}));
        if (!window) { say(card.errorString()); return 3; }
        frame.setWindow(window);
        showOffScreen(window);
        bool all = true;
        const std::tuple<QString, QString, QString> states[] {
            {u"reading"_s, QString(), QString()},
            {u"copied"_s, u"识别屏幕文字（#198）：按下快捷键直接框选，松开鼠标就识别并复制。\n第二行：Win顺 WinShun 0.20.0\n第三行，比较长的一行文字，用来看看三行之后是否会被省略号截断。\n第四行不该显示"_s, QString()},
            {u"copiedTable"_s, u"项目\t数量\t金额\n苹果\t3\t15.00\n香蕉\t5\t12.50"_s, u"已复制为表格（3 行 × 3 列）"_s},
            {u"copiedFallback"_s, u"第一行普通文字\n第二行普通文字"_s, u"未检测到表格，已复制纯文字"_s},
            {u"none"_s, QString(), QString()},
        };
        for (const auto& [state, words, detail] : states) {
            QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, state), Q_ARG(QVariant, words), Q_ARG(QVariant, detail));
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
                say(u"bubble checks: headline=%1px edit=%2px truncated=%3 edgeAlpha=%4 watch=%5 -> %6"_s
                        .arg(headlinePx).arg(editPx).arg(truncated ? u"yes"_s : u"no"_s).arg(edgeFill.alpha())
                        .arg(dismissWatch ? u"yes"_s : u"no"_s).arg(ok ? u"ok"_s : u"FAIL"_s));
                all = all && ok;
            }
            say(u"bubble %1: %2 x %3"_s.arg(state).arg(window->width()).arg(window->height()));
            all = saveGrab(window, out.filePath(u"ocr-bubble-%1.png"_s.arg(state))) && all;
            if (state == u"copied"_s) {
                window->setProperty("pinned", true);
                settle(window);
                const bool pinStoppedWatch = window->property("pinned").toBool() && !window->property("dismissOnOutside").toBool();
                say(u"bubble pinned check: %1"_s.arg(pinStoppedWatch ? u"ok"_s : u"FAIL"_s));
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
    if (!window) { say(component.errorString()); return 3; }
    frame.setWindow(window);
    // --table: a table drawn and read for real; 复制为表格 shown and copying
    // its cells with tabs, ocr-table.png. Then plain lines: no such button,
    // ocr-lines.png.
    if (args.contains(u"--table"_s)) {
        // --table-model FILE: with the table model, as the plugin has it in
        // its table\ folder; a second table with merged cells is then read
        // too (ocr-table-merged.png), and its HTML checked for them.
        const QString model = valueAfter(args, u"--table-model");
        PaddleOcr::setTableModel(model);
        QString copied;
        QString copiedHtml;
        QObject::connect(&reader, &capture::CaptureOcr::copyTableRequested, &reader, [&](const QString& text, const QString& html) {
            copied = text;
            copiedHtml = html;
        });
        const QList<QStringList> cells {{u"姓名"_s, u"部门"_s, u"工号"_s}, {u"张三"_s, u"研发部"_s, u"1024"_s},
            {u"李四"_s, u"市场部"_s, u"2048"_s}, {u"Alice"_s, u"Sales"_s, u"4096"_s}};
        const auto drawn = [](const QList<QStringList>& rows) {
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(16);
            QImage image(520, 40 * static_cast<int>(rows.size()) + 20, QImage::Format_RGB32);
            image.fill(Qt::white);
            QPainter painter(&image);
            painter.setFont(font);
            painter.setPen(Qt::black);
            for (qsizetype r = 0; r < rows.size(); ++r) {
                for (qsizetype c = 0; c < rows[r].size(); ++c)
                    painter.drawText(20 + 170 * static_cast<int>(c), 40 * static_cast<int>(r + 1), rows[r][c]);
            }
            return image;
        };
        const auto readIt = [&](const QImage& image) {
            reader.read(image, 2.0); // as at 200%: not made larger first
            QElapsedTimer clock;
            clock.start();
            while (reader.busy() && clock.elapsed() < 20000)
                pump(50);
            settle(window);
        };
        showOffScreen(window);
        readIt(drawn(cells));
        QObject* button = window->findChild<QObject*>(u"copyTable"_s);
        const bool shown = button && button->property("visible").toBool();
        if (button)
            QMetaObject::invokeMethod(button, "clicked");
        QStringList expected;
        for (const QStringList& row : cells)
            expected.append(row.join(u'\t'));
        const bool right = copied == expected.join(u'\n')
            && copiedHtml.startsWith(u"<table><tr><td>姓名</td><td>部门</td><td>工号</td></tr>") && copiedHtml.endsWith(u"</table>");
        if (!reader.message().isEmpty())
            say(u"table: message %1"_s.arg(reader.message()));
        say(u"table: button %1, copied %2"_s.arg(shown ? u"shown"_s : u"missing"_s, right ? u"right"_s : u"WRONG: "_s + copied + u" / "_s + copiedHtml));
        bool all = shown && right && saveGrab(window, out.filePath(u"ocr-table.png"_s));
        if (!model.isEmpty()) {
            // Ruled, with a heading across two columns and a cell down two
            // rows: the words alone would not say so.
            QImage merged(460, 190, QImage::Format_RGB32);
            merged.fill(Qt::white);
            {
                QPainter painter(&merged);
                QFont font(u"Microsoft YaHei UI"_s);
                font.setPixelSize(16);
                painter.setFont(font);
                painter.setPen(QColor(0x90, 0x90, 0x90));
                const int x[] = {20, 160, 300, 440};
                const int y[] = {20, 60, 100, 140, 180};
                painter.drawRect(x[0], y[0], x[3] - x[0], y[4] - y[0]);
                for (int r = 1; r < 4; ++r)
                    painter.drawLine(r == 3 ? x[1] : x[0], y[r], x[3], y[r]); // 研发部 reaches down two rows
                painter.drawLine(x[1], y[0], x[1], y[4]);
                painter.drawLine(x[2], y[1], x[2], y[4]); // 上半年 reaches across two columns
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
            copied.clear();
            copiedHtml.clear();
            readIt(merged);
            if (button)
                QMetaObject::invokeMethod(button, "clicked");
            const bool across = copiedHtml.contains(u"<td colspan=\"2\">上半年</td>");
            const bool down = copiedHtml.contains(u"<td rowspan=\"2\">研发部</td>");
            const bool cells4 = copied == u"部门\t上半年\t\n名称\t一季度\t二季度\n研发部\t1024\t2048\n\t4096\t8192";
            say(u"merged table: across %1, down %2, cells %3"_s.arg(across ? u"right"_s : u"WRONG"_s, down ? u"right"_s : u"WRONG"_s,
                cells4 ? u"right"_s : u"WRONG: "_s + copied + u" / "_s + copiedHtml));
            all = across && down && cells4 && saveGrab(window, out.filePath(u"ocr-table-merged.png"_s)) && all;
        }
        readIt(drawn({{u"第一行文字，不是表格"_s}, {u"第二行也是一整句话"_s}}));
        const bool hidden = button && !button->property("visible").toBool() && reader.table().isEmpty();
        say(u"lines: button %1, text %2"_s.arg(hidden ? u"hidden"_s : u"SHOWN"_s, reader.text()));
        all = hidden && saveGrab(window, out.filePath(u"ocr-lines.png"_s)) && all;
        return finish(window, all);
    }
    // --merge-default: 识别出的文字自动合并换行. The words arrive joined, 合并换行
    // lit, a click on it the lines as read; words in one piece are left
    // alone, the button unlit. ocr-merge-default.png.
    if (args.contains(u"--merge-default"_s)) {
        const QString read = u"这一段话在屏幕上\n被拆成了两行。\n\n第二段只有一行"_s;
        const QString joined = u"这一段话在屏幕上被拆成了两行。\n\n第二段只有一行"_s;
        reader.setMergeLinesByDefault(true);
        showOffScreen(window);
        reader.showText(read);
        settle(window);
        QObject* words = window->findChild<QObject*>(u"ocrWords"_s);
        QObject* button = window->findChild<QObject*>(u"ocrMergeLines"_s);
        bool all = words && button;
        if (all) {
            const bool arrived = words->property("text").toString() == joined && window->property("linesMerged").toBool()
                && button->property("visible").toBool() && !button->property("flat").toBool();
            all = saveGrab(window, out.filePath(u"ocr-merge-default.png"_s));
            QMetaObject::invokeMethod(button, "clicked");
            settle(window);
            const bool restored = words->property("text").toString() == read && !window->property("linesMerged").toBool();
            reader.showText(u"只有一行"_s);
            settle(window);
            const bool plain = words->property("text").toString() == u"只有一行" && !window->property("linesMerged").toBool();
            reader.setMergeLinesByDefault(false);
            reader.showText(read);
            settle(window);
            const bool off = words->property("text").toString() == read && !window->property("linesMerged").toBool();
            say(u"merge by default: arrived %1, restored %2, one line %3, off %4"_s.arg(arrived ? u"ok"_s : u"WRONG"_s,
                restored ? u"ok"_s : u"WRONG"_s, plain ? u"ok"_s : u"WRONG"_s, off ? u"ok"_s : u"WRONG"_s));
            all = all && arrived && restored && plain && off;
        }
        return finish(window, all);
    }
    // --selection-copy: 复制 beside what is selected in the words. None with
    // nothing selected or while the selection still moves; under the cursor's
    // line after a selection made forwards, over it after one made backwards,
    // under it again where there is no line above; inside the words; a click
    // copies what is selected and says so. ocr-selection-copy[-done].png.
    if (args.contains(u"--selection-copy"_s)) {
        bool all = true;
        const auto check = [&](bool passed, const QString& what) {
            say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
            all = passed && all;
        };
        QString copied;
        QObject::connect(&reader, &capture::CaptureOcr::copyRequested, &reader, [&](const QString& text) { copied = text; });
        showOffScreen(window);
        reader.showText(u"第一行：识别出的文字可以选中一部分\nSecond line: select a part of it and copy\n第三行在最下面，用来看按钮放在哪里"_s);
        settle(window);
        auto* words = window->findChild<QQuickItem*>(u"ocrWords"_s);
        auto* chip = window->findChild<QQuickItem*>(u"copySelectedWords"_s);
        if (!words || !chip) {
            say(u"FAIL: the window's parts are missing"_s);
            return finish(window, false);
        }
        const auto select = [&](const QString& part, bool backwards) {
            const int from = static_cast<int>(words->property("text").toString().indexOf(part));
            const int to = from + static_cast<int>(part.size());
            QMetaObject::invokeMethod(words, "select", Q_ARG(int, backwards ? to : from), Q_ARG(int, backwards ? from : to));
        };
        const auto cursor = [&] { return words->property("cursorRectangle").toRectF(); };
        // The button in the words' own coordinates (it stands beside their view, not in it).
        const auto place = [&] { return QRectF(words->mapFromItem(chip, QPointF(0, 0)), chip->size()); };
        // Beside the words, never wider than they are, and all of it in the window.
        const auto inside = [&] {
            const QRectF inWindow(chip->mapToScene(QPointF(0, 0)), chip->size());
            return place().left() >= -0.01 && place().right() <= words->width() + 0.01
                && QRectF(0, 0, window->width(), window->height()).contains(inWindow);
        };
        // What is selected, in the words: the button must leave all of it in sight.
        const auto clearOfSelection = [&] {
            const int from = words->property("selectionStart").toInt();
            const int to = words->property("selectionEnd").toInt();
            QRectF first, last;
            QMetaObject::invokeMethod(words, "positionToRectangle", Q_RETURN_ARG(QRectF, first), Q_ARG(int, from));
            QMetaObject::invokeMethod(words, "positionToRectangle", Q_RETURN_ARG(QRectF, last), Q_ARG(int, to));
            return !place().intersects(first.united(last));
        };
        const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, window->mapToGlobal(at), button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &event);
            pump(20);
        };
        check(!chip->isVisible(), u"nothing selected: no button"_s);
        select(u"select a part"_s, false);
        pump(60);
        check(!chip->isVisible(), u"the selection just made: not yet"_s);
        settle(window);
        check(chip->isVisible() && place().top() >= cursor().bottom() && inside() && clearOfSelection(),
            u"selected forwards: under the cursor's line (button %1,%2 %3x%4, cursor bottom %5)"_s.arg(place().x()).arg(place().y())
                .arg(chip->width()).arg(chip->height()).arg(cursor().bottom()));
        all = saveGrab(window, out.filePath(u"ocr-selection-copy.png"_s)) && all;
        const QPointF at = chip->mapToScene(QPointF(chip->width() / 2, chip->height() / 2));
        send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
        settle(window, 1);
        check(copied == u"select a part" && chip->property("text").toString() == QCoreApplication::translate("OcrPanel", "已复制")
                && chip->isVisible() && words->property("selectedText").toString() == u"select a part" && inside(),
            u"a click copies what is selected, says so, and the selection stays (copied \"%1\")"_s.arg(copied));
        all = saveGrab(window, out.filePath(u"ocr-selection-copy-done.png"_s)) && all;
        select(u"select a part"_s, true);
        settle(window);
        check(chip->isVisible() && place().bottom() <= cursor().top() && inside() && clearOfSelection()
                && chip->property("text").toString() == QCoreApplication::translate("OcrPanel", "复制"),
            u"selected backwards: over the cursor's line, 复制 again"_s);
        select(u"识别出的文字"_s, true);
        settle(window);
        check(chip->isVisible() && place().top() >= cursor().bottom() && inside() && clearOfSelection(), u"backwards in the first line: no room over it, under"_s);
        QMetaObject::invokeMethod(words, "deselect");
        pump(60);
        check(!chip->isVisible(), u"the selection gone: the button too"_s);
        return finish(window, all);
    }
    // --picture: the picture beside its words, read for real. What is
    // selected in the words is marked where it stands in the picture; a drag,
    // a double click and Shift+click on the picture select the words there;
    // edited or their lines merged, the words keep their places; the header's
    // button puts the picture away; a large picture is fitted, shown at its
    // own size by its percentage, and what is selected is brought into sight.
    // ocr-picture-<state>.png.
    if (args.contains(u"--picture"_s)) {
        bool all = true;
        const auto check = [&](bool passed, const QString& what) {
            say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
            all = passed && all;
        };
        const QStringList rows {u"截图里的文字可以直接选中"_s, u"Select words on the picture"_s, u"左边选中哪里右边就是哪里"_s};
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(24);
        const QFontMetricsF metrics(font);
        const int pitch = 48;
        const auto drawn = [&](QSize size, QPoint origin) {
            QImage image(size, QImage::Format_RGB32);
            image.fill(Qt::white);
            QPainter painter(&image);
            painter.setFont(font);
            painter.setPen(QColor(0x20, 0x20, 0x20));
            for (qsizetype r = 0; r < rows.size(); ++r)
                painter.drawText(QPointF(origin.x(), origin.y() + pitch * r + metrics.ascent()), rows[r]);
            return image;
        };
        // Where `part` of a row was drawn, the picture's pixels.
        QPoint origin(30, 24);
        const auto drawnBox = [&](int row, const QString& part) {
            const qsizetype at = rows[row].indexOf(part);
            return QRectF(origin.x() + metrics.horizontalAdvance(rows[row].left(at)), origin.y() + pitch * row,
                metrics.horizontalAdvance(part), metrics.height());
        };
        const auto readIt = [&](const QImage& image) {
            reader.read(image, 2.0); // as at 200%: not made larger first
            QElapsedTimer clock;
            clock.start();
            while (reader.busy() && clock.elapsed() < 20000)
                pump(50);
            settle(window);
        };
        showOffScreen(window);
        readIt(drawn(QSize(420, 190), origin));
        auto* words = window->findChild<QQuickItem*>(u"ocrWords"_s);
        auto* part = window->findChild<QQuickItem*>(u"ocrPicturePart"_s);
        auto* view = window->findChild<QQuickItem*>(u"ocrPictureView"_s);
        auto* picture = window->findChild<QQuickItem*>(u"ocrPicture"_s);
        auto* toggle = window->findChild<QQuickItem*>(u"ocrPictureToggle"_s);
        auto* scaleButton = window->findChild<QQuickItem*>(u"ocrPictureScale"_s);
        if (!words || !part || !view || !picture || !toggle || !scaleButton) {
            say(u"FAIL: the window's parts are missing"_s);
            return finish(window, false);
        }
        const auto text = [&] { return words->property("text").toString(); };
        const auto selected = [&] { return words->property("selectedText").toString().replace(QChar::ParagraphSeparator, u'\n'); };
        const auto perPixel = [&] { return picture->width() / reader.pictureSize().width(); };
        // What is marked on the picture, its pixels.
        const auto marks = [&] {
            QList<QRectF> boxes;
            for (const QQuickItem* child : picture->childItems()) {
                if (child->objectName() == u"ocrPictureMark" && child->isVisible())
                    boxes.append(QRectF(child->x() / perPixel(), child->y() / perPixel(), child->width() / perPixel(), child->height() / perPixel()));
            }
            return boxes;
        };
        const auto select = [&](const QString& part) {
            const int at = static_cast<int>(text().indexOf(part));
            QMetaObject::invokeMethod(words, "select", Q_ARG(int, at), Q_ARG(int, at + static_cast<int>(part.size())));
            settle(window);
            return at >= 0;
        };
        // A mark where the words were drawn: its ends within half a character, on their line.
        const auto marksThem = [&](int row, const QString& part) {
            const QList<QRectF> boxes = marks();
            const QRectF wanted = drawnBox(row, part);
            const double slack = 0.5 * font.pixelSize();
            const bool right = boxes.size() == 1 && std::abs(boxes[0].left() - wanted.left()) <= slack
                && std::abs(boxes[0].right() - wanted.right()) <= slack && boxes[0].top() < wanted.center().y()
                && boxes[0].bottom() > wanted.center().y() && boxes[0].height() < 2 * wanted.height();
            if (!right)
                say(u"  marks %1, first %2..%3 x %4..%5; wanted %6..%7 x %8..%9"_s.arg(boxes.size())
                        .arg(boxes.isEmpty() ? 0 : boxes[0].left()).arg(boxes.isEmpty() ? 0 : boxes[0].right())
                        .arg(boxes.isEmpty() ? 0 : boxes[0].top()).arg(boxes.isEmpty() ? 0 : boxes[0].bottom())
                        .arg(wanted.left()).arg(wanted.right()).arg(wanted.top()).arg(wanted.bottom()));
            return right;
        };
        const auto send = [&](QEvent::Type type, QPointF pixel, Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            const QPointF at = picture->mapToScene(pixel * perPixel());
            QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, modifiers);
            QCoreApplication::sendEvent(window, &event);
            QCoreApplication::processEvents();
        };
        const auto drag = [&](QPointF from, QPointF to) {
            send(QEvent::MouseButtonPress, from, Qt::LeftButton);
            for (int step = 1; step <= 8; ++step)
                send(QEvent::MouseMove, from + (to - from) * step / 8.0, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, to, Qt::NoButton);
            settle(window);
        };
        const auto inside = [](const QRectF& box, double fromLeft, double fromRight) {
            return std::pair {QPointF(box.left() + fromLeft, box.center().y()), QPointF(box.right() - fromRight, box.center().y())};
        };

        say(u"read: %1"_s.arg(reader.text().replace(u'\n', u" / "_s)));
        check(reader.text() == rows.join(u'\n') && reader.placed(), u"the three lines are read, with their places"_s);
        const int plainWidth = window->property("wordsWidth").toInt();
        check(part->isVisible() && window->width() == plainWidth + window->property("pictureWidth").toInt() && window->width() > plainWidth
                && std::abs(view->property("scale").toReal() - 1.0) < 1e-6 && !scaleButton->isVisible(),
            u"the picture stands beside its words at its own size (window %1 x %2)"_s.arg(window->width()).arg(window->height()));
        check(picture->x() >= 0 && picture->x() + picture->width() <= view->width() + 0.01 && picture->height() <= view->height() + 0.01,
            u"the picture is whole in its part"_s);
        check(marks().isEmpty(), u"nothing selected: nothing marked"_s);

        // The words to the picture.
        check(select(u"可以直接"_s) && marksThem(0, u"可以直接"_s), u"words selected at the right are marked where they stand in the picture"_s);
        all = saveGrab(window, out.filePath(u"ocr-picture-selected.png"_s)) && all;
        check(select(u"选中\nSelect words"_s) && marks().size() == 2, u"a selection over two lines is marked on both"_s);

        // The picture to the words.
        QMetaObject::invokeMethod(words, "deselect");
        auto [from, to] = inside(drawnBox(1, u"words on"_s), 2, 2);
        drag(from, to);
        check(selected() == u"words on" && marksThem(1, u"words on"_s), u"a drag over words in the picture selects them: '%1'"_s.arg(selected()));
        drag(to, from);
        check(selected() == u"words on", u"and from right to left: '%1'"_s.arg(selected()));
        drag(inside(drawnBox(0, u"直接选中"_s), 2, 2).first, inside(drawnBox(1, u"Select"_s), 2, 2).second);
        check(selected() == u"直接选中\nSelect", u"a drag from one line to the next takes both parts: '%1'"_s.arg(selected().replace(u'\n', u" / "_s)));
        all = saveGrab(window, out.filePath(u"ocr-picture-dragged.png"_s)) && all;
        const QPointF onWord = drawnBox(1, u"picture"_s).center();
        send(QEvent::MouseButtonPress, onWord, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, onWord, Qt::NoButton);
        send(QEvent::MouseButtonPress, onWord, Qt::LeftButton); // as Windows sends a double click: a press, then the double click
        send(QEvent::MouseButtonDblClick, onWord, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, onWord, Qt::NoButton);
        settle(window);
        check(selected() == u"picture", u"a double click takes the word: '%1'"_s.arg(selected()));
        const QPointF blank(reader.pictureSize().width() - 4.0, reader.pictureSize().height() - 4.0);
        send(QEvent::MouseButtonPress, inside(drawnBox(2, u"左边"_s), 2, 2).first, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, inside(drawnBox(2, u"左边"_s), 2, 2).first, Qt::NoButton);
        settle(window);
        check(selected().isEmpty() && marks().isEmpty(), u"a click selects nothing"_s);
        const QPointF upTo = inside(drawnBox(2, u"左边选中"_s), 2, 2).second;
        send(QEvent::MouseButtonPress, upTo, Qt::LeftButton, Qt::ShiftModifier);
        send(QEvent::MouseButtonRelease, upTo, Qt::NoButton, Qt::ShiftModifier);
        settle(window);
        check(selected() == u"左边选中", u"Shift+click selects up to there: '%1'"_s.arg(selected()));
        drag(blank, inside(drawnBox(2, u"哪里"_s), 2, 2).first);
        check(selected().endsWith(u"哪里") && !selected().contains(u'\n'), u"a drag from the empty corner starts at the last line's end: '%1'"_s.arg(selected()));

        // Edited: the words keep their places.
        QMetaObject::invokeMethod(words, "insert", Q_ARG(int, 0), Q_ARG(QString, u"前言："_s));
        settle(window);
        check(select(u"可以直接"_s) && marksThem(0, u"可以直接"_s), u"words typed in front leave the rest where it stands"_s);
        const int cut = static_cast<int>(text().indexOf(u"words "));
        QMetaObject::invokeMethod(words, "remove", Q_ARG(int, cut), Q_ARG(int, cut + 6));
        settle(window);
        check(select(u"picture"_s) && marksThem(1, u"picture"_s), u"and so do words taken out"_s);
        auto* merge = window->findChild<QQuickItem*>(u"ocrMergeLines"_s);
        check(merge && merge->isVisible(), u"合并换行 is offered"_s);
        if (merge)
            QMetaObject::invokeMethod(merge, "clicked");
        settle(window);
        check(!text().contains(u'\n') && select(u"picture"_s) && marksThem(1, u"picture"_s) && select(u"右边就是"_s) && marksThem(2, u"右边就是"_s),
            u"the lines merged, every word is still marked where it stands"_s);
        all = saveGrab(window, out.filePath(u"ocr-picture-merged.png"_s)) && all;

        // The header's button: the words alone, and back.
        QMetaObject::invokeMethod(toggle, "clicked");
        settle(window);
        check(!part->isVisible() && window->width() == plainWidth && marks().isEmpty() && !window->property("pictureWanted").toBool(),
            u"the button puts the picture away: the window is the words' alone (%1 wide)"_s.arg(window->width()));
        all = saveGrab(window, out.filePath(u"ocr-picture-away.png"_s)) && all;
        QMetaObject::invokeMethod(toggle, "clicked");
        settle(window);
        check(part->isVisible() && window->width() > plainWidth && marksThem(2, u"右边就是"_s), u"and brings it back, the selection marked"_s);

        // A large picture: fitted; its percentage shows it at its own size; what is selected comes into sight.
        origin = QPoint(1500, 900);
        readIt(drawn(QSize(2000, 1200), origin));
        const double fitted = view->property("scale").toReal();
        check(reader.text() == rows.join(u'\n') && fitted < 0.6 && scaleButton->isVisible() // 52% at 200%
                && scaleButton->property("text").toString() == u"%1%"_s.arg(qRound(fitted * 100))
                && picture->width() <= view->width() + 0.01 && picture->height() <= view->height() + 0.01,
            u"a large picture is fitted in its part (%1, window %2 x %3)"_s.arg(scaleButton->property("text").toString()).arg(window->width()).arg(window->height()));
        check(select(u"words on"_s) && marksThem(1, u"words on"_s), u"and marked as well"_s);
        all = saveGrab(window, out.filePath(u"ocr-picture-fitted.png"_s)) && all;
        QMetaObject::invokeMethod(scaleButton, "clicked");
        settle(window);
        check(std::abs(view->property("scale").toReal() - 1.0) < 1e-6,
            u"a click on the percentage shows it at its own size (%1)"_s.arg(scaleButton->property("text").toString()));
        const auto inSight = [&] {
            const QList<QRectF> boxes = marks();
            if (boxes.isEmpty())
                return false;
            const QRectF seen(view->property("contentX").toReal(), view->property("contentY").toReal(), view->width(), view->height());
            const QRectF mark(picture->x() + boxes[0].x() * perPixel(), picture->y() + boxes[0].y() * perPixel(),
                boxes[0].width() * perPixel(), boxes[0].height() * perPixel());
            return seen.adjusted(-0.5, -0.5, 0.5, 0.5).contains(mark);
        };
        check(select(u"左边选中"_s) && inSight(), u"what is selected in the words is brought into sight in the picture"_s);
        std::tie(from, to) = inside(drawnBox(2, u"哪里右边"_s), 2, 2);
        drag(from, to);
        check(selected() == u"哪里右边", u"a drag selects at this size too: '%1'"_s.arg(selected()));
        all = saveGrab(window, out.filePath(u"ocr-picture-own-size.png"_s)) && all;
        // Beside the words, a drag moves the picture and leaves the selection.
        const QPointF before(view->property("contentX").toReal(), view->property("contentY").toReal());
        const QPointF beside = drawnBox(0, rows[0]).topLeft() - QPointF(0, 60);
        drag(beside, beside + QPointF(40, 30));
        const QPointF after(view->property("contentX").toReal(), view->property("contentY").toReal());
        check(selected() == u"哪里右边" && after.x() < before.x() - 1 && after.y() < before.y() - 1,
            u"a drag beside the words moves the picture (%1, %2 to %3, %4)"_s.arg(before.x()).arg(before.y()).arg(after.x()).arg(after.y()));
        QMetaObject::invokeMethod(scaleButton, "clicked");
        settle(window);
        check(std::abs(view->property("scale").toReal() - fitted) < 1e-6, u"and a second click fits it again"_s);

        // Words from no picture, and the window closed: no picture, no button.
        reader.showText(u"words read before"_s);
        settle(window);
        check(!part->isVisible() && !toggle->isVisible() && window->width() == window->property("wordsWidth").toInt(), u"words from no picture stand alone"_s); // narrower: the bar without the picture's button
        readIt(drawn(QSize(420, 190), QPoint(30, 24)));
        reader.releasePicture();
        settle(window);
        check(!part->isVisible() && reader.picture().isNull(), u"the picture goes with the window"_s);
        return finish(window, all);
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
            QObject* note = window->findChild<QObject*>(u"ocrTranslationNote"_s);
            QObject* button = window->findChild<QObject*>(u"setupTranslation"_s);
            say(u"translation %1: %2 x %3 (plain %4), text %5, note '%6', button %7 '%8'"_s.arg(state).arg(window->width()).arg(window->height())
                    .arg(plain).arg(shown ? shown->property("text").toString().size() : -1)
                    .arg(note ? note->property("text").toString() : QString())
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
        say(u"translation part closed by its button: %1 (%2, plain %3)"_s.arg(partClosed ? u"ok"_s : u"FAIL"_s).arg(window->height()).arg(plain));
        all = partClosed && saveGrab(window, out.filePath(u"ocr-translation-closed.png"_s)) && all;
        if (translate) {
            QMetaObject::invokeMethod(translate, "clicked");
            reader.setTranslation(ticket, Translated::Done, u"译文"_s);
            settle(window);
            all = window->height() > plain && all;
        }
        // Ctrl+C. With words selected it is the field's own (never pressed
        // here: that copy would go to this computer's clipboard), so the
        // window's part is asked alone; with nothing selected, the key itself:
        // all the words, and the window is asked to close.
        QString copied;
        int closes = 0;
        QObject::connect(&reader, &capture::CaptureOcr::copyRequested, &reader, [&](const QString& text) { copied = text; });
        QObject::connect(&reader, &capture::CaptureOcr::closeRequested, &reader, [&] { ++closes; });
        QObject* words = window->findChild<QObject*>(u"ocrWords"_s);
        const QVariantMap ctrlC {{u"key"_s, int(Qt::Key_C)}, {u"modifiers"_s, int(Qt::ControlModifier)}};
        QVariant taken;
        bool keys = words != nullptr;
        if (words) {
            QMetaObject::invokeMethod(words, "select", Q_ARG(int, 0), Q_ARG(int, 11));
            QMetaObject::invokeMethod(window, "copyKey", Q_RETURN_ARG(QVariant, taken), Q_ARG(QVariant, ctrlC));
            keys = !taken.toBool() && copied.isEmpty() && closes == 0; // the selection: left to the field
            QMetaObject::invokeMethod(words, "deselect");
            QMetaObject::invokeMethod(window, "copyKey", Q_RETURN_ARG(QVariant, taken),
                Q_ARG(QVariant, (QVariantMap {{u"key"_s, int(Qt::Key_C)}, {u"modifiers"_s, int(Qt::ControlModifier | Qt::ShiftModifier)}})));
            keys = keys && !taken.toBool() && closes == 0; // Ctrl+Shift+C is not it
            QKeyEvent press(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier, u"\u0003"_s);
            QCoreApplication::sendEvent(window, &press);
            settle(window);
            keys = keys && copied == reader.text() && closes == 1;
        }
        say(u"Ctrl+C: %1 (copied %2 of %3 characters, closes %4)"_s.arg(keys ? u"ok"_s : u"FAIL"_s).arg(copied.size()).arg(reader.text().size()).arg(closes));
        all = keys && all;
        reader.showText(u"other words"_s); // the part closes with the words it was for
        settle(window);
        say(u"translation closed: %1 (plain %2), setup asked %3"_s.arg(window->height()).arg(plain).arg(setup));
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

// Paced input in a visible production overlay. Unlike the snapshot preview,
// this lets the normal event loop and D3D11 presentation run between samples.
// The event loop run for `ms`.
void restFor(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// This process's CPU time so far and its memory.
struct Usage {
    double cpuMs = 0;
    qint64 privateBytes = 0;
    qint64 workingBytes = 0;
    bool valid = false;
};

Usage processUsage()
{
    Usage u;
    FILETIME created {}, exited {}, kernel {}, user {};
    PROCESS_MEMORY_COUNTERS_EX memory {};
    memory.cb = sizeof(memory);
    u.valid = ::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user)
        && ::K32GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    const auto ticks = [](FILETIME value) { return (quint64(value.dwHighDateTime) << 32) | value.dwLowDateTime; };
    u.cpuMs = (ticks(kernel) + ticks(user)) / 10000.0;
    u.privateBytes = qint64(memory.PrivateUsage);
    u.workingBytes = qint64(memory.WorkingSetSize);
    return u;
}

// p in [0, 1] of sorted values; 0 for none.
double quantileOf(const QList<double>& sorted, double p)
{
    return sorted.isEmpty() ? 0.0 : sorted[qsizetype(p * double(sorted.size() - 1))];
}

// Curved arrows on the real overlay (#arrows): sixteen of them, every other one
// hollow, then the mouse over them (each move hit-tests them all) and one more
// large hollow curved arrow dragged out. CPU, frame times and how long each
// move took, to performance.json.
int runArrowPerformance(QQuickWindow* window, capture::CaptureSession& session, const QDir& out,
    const std::function<void(QEvent::Type, QPointF, Qt::MouseButton, Qt::MouseButtons)>& send)
{
    using namespace capture;
    auto* model = session.annotation();
    int arrowTool = -1;
    for (qsizetype i = 0; i < annot::tools().size(); ++i) {
        if (annot::tools()[i].kind == annot::Kind::Arrow)
            arrowTool = int(i);
    }
    if (arrowTool < 0) {
        say(u"FAIL: no arrow tool"_s);
        return finish(window, false);
    }
    // Choose the tool afresh before a style: the last drawn arrow is not changed.
    const auto styleTool = [&](bool hollow) {
        model->setTool(-1);
        model->setTool(arrowTool);
        model->setPanel({{u"lineMode"_s, u"bezier"_s}, {u"width"_s, 6}, {u"hollowArrow"_s, hollow}});
    };
    const auto drag = [&](QPointF from, QPointF to) {
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 20; ++i)
            send(QEvent::MouseMove, from + (to - from) * (i / 20.0), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    for (int i = 0; i < 16; ++i) {
        styleTool(i % 2 == 1);
        drag(QPointF(180 + (i % 4) * 12, 150 + i * 20), QPointF(890 - (i % 3) * 25, 480 - i * 19));
    }
    int drawn = 0;
    int hollow = 0;
    for (const annot::Item& item : model->document().items) {
        if (item.kind == annot::Kind::Arrow && item.style.lineMode == annot::LineMode::Bezier) {
            ++drawn;
            hollow += item.style.hollowArrow;
        }
    }
    styleTool(true);
    settle(window);
    restFor(700);
    std::mutex frameMutex;
    QList<qint64> frames;
    bool recording = false;
    QElapsedTimer clock;
    clock.start();
    const auto connection = QObject::connect(window, &QQuickWindow::frameSwapped, window, [&] {
        const qint64 now = clock.nsecsElapsed();
        const std::lock_guard guard(frameMutex);
        if (recording)
            frames.append(now);
    }, Qt::DirectConnection);
    // A phase: the pointer along `path` (seconds -> position) at up to 500 Hz for `seconds`.
    struct Phase {
        double cpuPercent = 0;
        int moves = 0;
        QList<double> moveMs; // sorted
        QList<double> frameMs; // sorted
    };
    const auto run = [&](double seconds, Qt::MouseButtons buttons, const std::function<QPointF(double)>& path) {
        Phase phase;
        {
            const std::lock_guard guard(frameMutex);
            frames.clear();
            recording = true;
        }
        const Usage before = processUsage();
        QElapsedTimer phaseClock;
        phaseClock.start();
        QEventLoop loop;
        QTimer input;
        input.setTimerType(Qt::PreciseTimer);
        input.setInterval(2);
        QObject::connect(&input, &QTimer::timeout, &loop, [&] {
            const double t = phaseClock.nsecsElapsed() / 1e9;
            if (t >= seconds) {
                loop.quit();
                return;
            }
            QElapsedTimer one;
            one.start();
            send(QEvent::MouseMove, path(t), Qt::NoButton, buttons);
            phase.moveMs.append(one.nsecsElapsed() / 1e6);
            ++phase.moves;
        });
        input.start();
        loop.exec();
        input.stop();
        const double elapsed = phaseClock.nsecsElapsed() / 1e6;
        phase.cpuPercent = (processUsage().cpuMs - before.cpuMs) / elapsed * 100;
        {
            const std::lock_guard guard(frameMutex);
            recording = false;
            for (qsizetype i = 1; i < frames.size(); ++i)
                phase.frameMs.append((frames[i] - frames[i - 1]) / 1e6);
        }
        std::sort(phase.moveMs.begin(), phase.moveMs.end());
        std::sort(phase.frameMs.begin(), phase.frameMs.end());
        return phase;
    };
    const Phase hover = run(4.0, Qt::NoButton, [](double t) {
        return QPointF(540 + 330 * std::sin(t * std::numbers::pi / 2), 315 + 150 * std::sin(t * std::numbers::pi * 0.7));
    });
    const QPointF from(200, 470);
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    const Phase dragged = run(8.0, Qt::LeftButton, [](double t) {
        return QPointF(560 + 320 * std::sin(t * std::numbers::pi / 4), 300 + 150 * std::sin(t * std::numbers::pi / 2));
    });
    send(QEvent::MouseButtonRelease, QPointF(560, 300), Qt::LeftButton, Qt::NoButton);
    QObject::disconnect(connection);
    const Usage after = processUsage();
    const auto stats = [](const Phase& p) {
        return QJsonObject {{u"cpuOneCorePercent"_s, p.cpuPercent}, {u"moves"_s, p.moves},
            {u"moveP50Ms"_s, quantileOf(p.moveMs, 0.5)}, {u"moveP95Ms"_s, quantileOf(p.moveMs, 0.95)},
            {u"moveMaxMs"_s, quantileOf(p.moveMs, 1)}, {u"frames"_s, p.frameMs.size() + 1},
            {u"frameP50Ms"_s, quantileOf(p.frameMs, 0.5)}, {u"frameP95Ms"_s, quantileOf(p.frameMs, 0.95)},
            {u"frameMaxMs"_s, quantileOf(p.frameMs, 1)}};
    };
    const QJsonObject result {{u"curvedArrows"_s, drawn}, {u"hollow"_s, hollow}, {u"dpr"_s, window->devicePixelRatio()},
        {u"refreshHz"_s, window->screen()->refreshRate()}, {u"hover"_s, stats(hover)}, {u"drag"_s, stats(dragged)},
        {u"privateMiB"_s, after.privateBytes / 1048576.0}, {u"compositorCacheMiB"_s, model->compositor().cacheBytes() / 1048576.0}};
    say(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)));
    QFile metrics(out.filePath(u"arrow-performance.json"_s));
    const bool saved = metrics.open(QIODevice::WriteOnly) && metrics.write(QJsonDocument(result).toJson()) > 0;
    // Slow code gets fewer moves through: enough to measure, not a speed bar.
    const bool measured = drawn >= 16 && hollow >= 8 && hover.moves >= 200 && dragged.moves >= 100;
    if (!measured)
        say(u"FAIL: %1 curved arrows (%2 hollow), %3 + %4 moves"_s.arg(drawn).arg(hollow).arg(hover.moves).arg(dragged.moves));
    model->setTool(0);
    settle(window);
    const bool picture = saveGrab(window, out.filePath(u"arrow-performance.png"_s));
    return finish(window, measured && saved && picture);
}

int runBrushPerformance(QQuickWindow* window, capture::CaptureSession& session, const QDir& out,
    const std::function<void(QEvent::Type, QPointF, Qt::MouseButton, Qt::MouseButtons)>& send, bool busy)
{
    using namespace capture;
    auto* model = session.annotation();
    const qreal dpr = window->devicePixelRatio();
    const auto tool = [&](annot::Kind kind) {
        for (qsizetype i = 0; i < annot::tools().size(); ++i) {
            if (annot::tools()[i].kind == kind) model->setTool(int(i));
        }
    };
    if (busy) {
        const auto box = [&](QPoint from, QPoint to) {
            from = QPoint(qRound(from.x() * dpr), qRound(from.y() * dpr));
            to = QPoint(qRound(to.x() * dpr), qRound(to.y() * dpr));
            if (!model->pressFirst(from, {})) model->pressSecond(from, {});
            model->move(to, {});
            model->release(to);
        };
        tool(annot::Kind::Rect);
        for (int i = 0; i < 50; ++i) {
            const QPoint at(180 + (i % 10) * 70, 150 + (i / 10) * 65);
            box(at, at + QPoint(42, 28));
        }
        tool(annot::Kind::Redact);
        for (int i = 0; i < 5; ++i)
            box(QPoint(200 + i * 130, 425), QPoint(290 + i * 130, 470));
        tool(annot::Kind::Pen);
    }
    settle(window);
    const auto rest = restFor;
    const auto usage = processUsage;
    rest(700); // settle toolbar feedback before measuring idle CPU
    const Usage idleStart = usage();
    QElapsedTimer idleClock;
    idleClock.start();
    rest(1500);
    const Usage before = usage();
    const double idleCpu = (before.cpuMs - idleStart.cpuMs) / idleClock.elapsed() * 100;
    Usage peak = before;
    QTimer memoryTimer;
    memoryTimer.setInterval(100);
    QObject::connect(&memoryTimer, &QTimer::timeout, &memoryTimer, [&] {
        const Usage u = usage();
        peak.privateBytes = std::max(peak.privateBytes, u.privateBytes);
        peak.workingBytes = std::max(peak.workingBytes, u.workingBytes);
    });
    QElapsedTimer clock;
    clock.start();
    std::mutex frameMutex;
    QList<qint64> frames;
    bool recordingFrames = true;
    frames.reserve(5000);
    const auto connection = QObject::connect(window, &QQuickWindow::frameSwapped, window, [&] {
        const qint64 now = clock.nsecsElapsed();
        const std::lock_guard guard(frameMutex);
        if (recordingFrames) frames.append(now);
    }, Qt::DirectConnection);
    QEventLoop loop;
    QTimer input;
    input.setTimerType(Qt::PreciseTimer);
    input.setInterval(2); // up to 500 Hz; actual delivered samples are recorded
    int samples = 0;
    QPointF last(520, 310);
    send(QEvent::MouseButtonPress, last, Qt::LeftButton, Qt::LeftButton);
    QObject::connect(&input, &QTimer::timeout, &loop, [&] {
        const double t = clock.nsecsElapsed() / 1e9;
        if (t >= 12.0) { loop.quit(); return; }
        last = QPointF(520 + 300 * std::sin(t * std::numbers::pi / 4),
            310 + 105 * std::sin(t * std::numbers::pi / 2) + 1.5 * std::sin(t * 150 * std::numbers::pi));
        send(QEvent::MouseMove, last, Qt::NoButton, Qt::LeftButton);
        ++samples;
    });
    memoryTimer.start();
    input.start();
    loop.exec();
    input.stop();
    memoryTimer.stop();
    {
        const std::lock_guard guard(frameMutex);
        recordingFrames = false; // an in-flight render callback can no longer append
    }
    QObject::disconnect(connection);
    const double elapsed = clock.nsecsElapsed() / 1e6;
    const Usage after = usage();
    send(QEvent::MouseButtonRelease, last, Qt::LeftButton, Qt::NoButton);
    QList<double> intervals;
    {
        const std::lock_guard guard(frameMutex);
        for (qsizetype i = 1; i < frames.size(); ++i)
            intervals.append((frames[i] - frames[i - 1]) / 1e6);
    }
    std::sort(intervals.begin(), intervals.end());
    const auto quantile = [&](qreal q) { return intervals.isEmpty() ? 0.0 : intervals[qsizetype(q * (intervals.size() - 1))]; };
    const int points = model->document().items.isEmpty() ? 0 : int(model->document().items.last().points.size());
    QJsonObject result {{u"durationMs"_s, elapsed}, {u"samples"_s, samples}, {u"storedPoints"_s, points},
        {u"busy"_s, busy}, {u"dpr"_s, dpr}, {u"refreshHz"_s, window->screen()->refreshRate()},
        {u"frames"_s, frames.size()}, {u"frameP50Ms"_s, quantile(0.5)}, {u"frameP95Ms"_s, quantile(0.95)},
        {u"frameP99Ms"_s, quantile(0.99)}, {u"frameMaxMs"_s, quantile(1)},
        {u"framesOver33Ms"_s, std::count_if(intervals.cbegin(), intervals.cend(), [](double v) { return v > 33.34; })},
        {u"cpuOneCorePercent"_s, (after.cpuMs - before.cpuMs) / elapsed * 100},
        {u"idleCpuOneCorePercent"_s, idleCpu}, {u"privateBeforeMiB"_s, before.privateBytes / 1048576.0},
        {u"privatePeakMiB"_s, std::max(peak.privateBytes, after.privateBytes) / 1048576.0},
        {u"workingPeakMiB"_s, std::max(peak.workingBytes, after.workingBytes) / 1048576.0},
        {u"compositorCacheMiB"_s, model->compositor().cacheBytes() / 1048576.0}};
    rest(700);
    const Usage idleAfterStart = usage();
    idleClock.restart();
    rest(1500);
    result[u"idleAfterCpuOneCorePercent"_s] = (usage().cpuMs - idleAfterStart.cpuMs) / idleClock.elapsed() * 100;
    QFile metrics(out.filePath(u"performance.json"_s));
    const bool measured = before.valid && after.valid && intervals.size() >= 120 && samples >= 1000;
    const bool saved = metrics.open(QIODevice::WriteOnly) && metrics.write(QJsonDocument(result).toJson()) > 0;
    say(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)));
    model->setTool(0);
    send(QEvent::MouseMove, QPointF(30, 30), Qt::NoButton, Qt::NoButton);
    settle(window);
    const bool picture = saveGrab(window, out.filePath(u"performance-overlay.png"_s));
    return finish(window, measured && saved && picture);
}

int runToolbarDrag(const QStringList& args)
{
    using namespace capture;
    const bool arrows = args.contains(u"--arrow-performance"_s);
    const bool performance = args.contains(u"--brush-performance"_s) || arrows;
    const bool brush = args.contains(u"--brush"_s) || args.contains(u"--brush-performance"_s);
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1120, 620);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    QImage image(pixels, QImage::Format_RGB32);
    image.fill(QColor(248, 249, 251));
    {
        QPainter painter(&image);
        painter.scale(dpr, dpr);
        painter.setPen(QColor(35, 40, 45));
        painter.setFont(QFont(QGuiApplication::font().family(), 14));
        painter.drawText(40, 55, brush ? u"截图画笔 · 实时防抖 / Stabilized freehand"_s
                                     : u"截图工具条 · 按住左侧三个圆点拖动 / Drag the three dots"_s);
        if (!brush)
            painter.drawText(180, 190, u"移动工具条不会移动选区，也不会在图片上留下标注。"_s);
    }
    screen.setImage(image);
    CaptureSession session;
    session.setLineAvailable(true); // the 晾衣绳 is on unless turned off: 挂到晾衣绳 has its button
    // Dragged from its top left corner down to the right; `leftward`: from its top right one down to the left.
    const auto select = [&](QRect logicalRect, bool leftward = false) {
        session.begin({&screen}, {});
        const int left = qRound(logicalRect.x() * dpr);
        const int right = qRound((logicalRect.x() + logicalRect.width()) * dpr) - 1;
        const QPoint from(leftward ? right : left, qRound(logicalRect.y() * dpr));
        const QPoint to(leftward ? left : right, qRound((logicalRect.y() + logicalRect.height()) * dpr) - 1);
        session.pointerPress(0, from, Qt::LeftButton);
        session.pointerMove(0, to);
        session.pointerRelease(0, to, Qt::LeftButton);
    };
    select(QRect(160, 130, 760, brush || arrows ? 370 : 230));
    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    window->setTitle(brush ? u"WinShun brush test"_s : u"WinShun toolbar drag test"_s);
    window->setFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    if (args.contains(u"--interactive"_s) || performance) {
        window->setPosition(40, 40);
        window->show();
    } else {
        showOffScreen(window);
    }
    settle(window);
    auto* toolbar = window->findChild<QQuickItem*>(u"captureToolbar"_s);
    auto* bar = window->findChild<QQuickItem*>(u"captureToolbarBar"_s);
    auto* grip = window->findChild<QQuickItem*>(u"captureToolbarGrip"_s);
    if (!toolbar || !bar || !grip) return finish(window, false);
    bool ok = true;
    const auto check = [&](bool condition, const char* message) {
        if (!condition) { say(u"FAIL: "_s + QString::fromLatin1(message)); ok = false; }
    };
    const auto grab = [&](QStringView name) {
        settle(window);
        ok = saveGrab(window, out.filePath(name.toString() + u".png"_s)) && ok;
    };
    if (brush) {
        for (qsizetype i = 0; i < annot::tools().size(); ++i) {
            if (annot::tools()[i].kind == annot::Kind::Pen)
                session.annotation()->setTool(int(i));
        }
        session.annotation()->setPanel({{u"color"_s, u"#8E24AA"_s}, {u"width"_s, 4}});
    }
    if (performance) {
        // Measuring only: the toolbar's checks are the other modes' (over the taller selection its rows sit elsewhere).
        const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &event);
        };
        return arrows ? runArrowPerformance(window, session, out, send)
                      : runBrushPerformance(window, session, out, send, args.contains(u"--busy"_s));
    }
    grab(u"toolbar-before");
    // Two cards: the common row next to the selection (on top while the toolbar lies below), the other
    // beyond it; the box is both and the gap; left edges together; the second no wider than the first.
    auto* row1 = window->findChild<QQuickItem*>(u"captureToolbarRow1"_s);
    auto* row2 = window->findChild<QQuickItem*>(u"captureToolbarRow2"_s);
    // The buttons are made by the rows' Repeaters (the settings' order, #579):
    // found through the items, and made anew when the rows change.
    // 挂到晾衣绳: beside 贴图 while the line is on, gone with its room when it is off.
    if (row1) {
        const auto hangButton = [&] { return visualItem(row1, u"captureToolbarHang"_s); };
        const qreal withHang = row1->width();
        check(hangButton() && hangButton()->isVisible(), "the 挂到晾衣绳 button is missing with the line on");
        session.setLineAvailable(false);
        settle(window);
        check(!hangButton() && row1->width() < withHang - 20, "the 挂到晾衣绳 button or its room stayed with the line off");
        session.setLineAvailable(true);
        settle(window);
        check(hangButton() && std::abs(row1->width() - withHang) < 1 / dpr, "the 挂到晾衣绳 button did not come back with the line");
    }
    const auto helpButton = [&] { return row2 ? visualItem(row2, u"captureToolbarHelp"_s) : nullptr; };
    check(helpButton() && helpButton()->isVisible(), "the screenshot toolbar help button is missing");
    if (helpButton()) {
        const qreal before = row2->width();
        bar->setProperty("keysOpen", true);
        settle(window);
        check(bar->property("keysOpen").toBool(), "the full key list did not open");
        grab(u"toolbar-keys"); // the rows the settings' 按键 tab lists too (CaptureKeyList)
        session.setHiddenButtons({u"help"_s});
        settle(window);
        check(!helpButton() && !bar->property("keysOpen").toBool(), "hiding help left its button or list visible");
        check(row2->width() < before - 30, "hiding help kept its separator or space");
        grab(u"toolbar-help-hidden");
        session.setHiddenButtons({});
        settle(window);
        check(helpButton() && std::abs(row2->width() - before) < 1 / dpr, "restoring help did not restore the toolbar width");
        // The settings' order (#579): 复制 first and 帮助 after it in the first
        // row, tools left off; then every button in the first row, the second
        // gone with nothing left in it; then as it was.
        const qreal ownWidth = row1->width();
        session.setToolbarOrder(u"copy,help,long,undo"_s);
        session.setHiddenButtons({u"rect"_s, u"ellipse"_s, u"arrow"_s, u"spotlight"_s});
        settle(window);
        QQuickItem* movedHelp = visualItem(row1, u"captureToolbarHelp"_s);
        check(movedHelp && !helpButton() && row2->isVisible(), "a button moved to the first row is not there");
        check(row2->width() < before - 100, "buttons moved away or left off still take their room in the second row");
        grab(u"toolbar-ordered");
        const capture::toolbar::Rows own = capture::toolbar::defaultRows();
        session.setToolbarOrder((own[0] + own[1]).join(u',') + capture::toolbar::kRowSeparator);
        session.setHiddenButtons({});
        settle(window);
        check(!row2->isVisible() && bar->height() == row1->height(), "an empty second row still shows");
        grab(u"toolbar-one-row");
        session.setToolbarOrder({});
        session.setHiddenButtons({});
        settle(window);
        check(row2->isVisible() && std::abs(row1->width() - ownWidth) < 1 / dpr, "the toolbar's own order did not come back");
    }
    // `atEnd`: the selection was dragged to the right, so the shorter card is at the first one's right end (#586).
    const auto checkRows = [&](bool above, bool atEnd = true) {
        if (!row1 || !row2 || !row2->isVisible()) { check(false, "the overlay toolbar is not two rows"); return; }
        check(row2->width() < row1->width(), "rows: the second card is not the shorter one");
        check(atEnd ? std::abs(row1->x() + row1->width() - row2->x() - row2->width()) < 1 / dpr && row2->x() > 100
                    : row1->x() == 0 && row2->x() == 0,
            atEnd ? "rows: right edges not together after a drag to the right" : "rows: left edges not together after a drag to the left");
        check(row2->mapToScene(QPointF()).x() == std::round(row2->mapToScene(QPointF()).x() * dpr) / dpr, "rows: second card not on a device pixel");
        check(bar->height() == row1->height() + 4 + row2->height() && bar->width() == row1->width(), "rows: box is not both cards");
        check(above ? row2->y() + row2->height() + 4 == row1->y() : row1->y() + row1->height() + 4 == row2->y(),
            above ? "rows: the common row is not next to the selection (above)" : "rows: the common row is not next to the selection (below)");
        check(row1->mapToScene(QPointF()).y() * 1 == std::round(row1->mapToScene(QPointF()).y() * dpr) / dpr, "rows: first card not on a device pixel");
    };
    checkRows(false);
    if (args.contains(u"--interactive"_s)) {
        struct PointerTrace : QObject {
            std::function<void(QMouseEvent*)> report;
            bool eventFilter(QObject*, QEvent* event) override {
                if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease
                    || (event->type() == QEvent::MouseMove && static_cast<QMouseEvent*>(event)->buttons() != Qt::NoButton))
                    report(static_cast<QMouseEvent*>(event));
                return false;
            }
        } trace;
        trace.report = [&](QMouseEvent* event) {
            const QPointF at = grip->mapToScene(QPointF());
            say(u"native mouse %1: %2,%3; grip %4,%5 %6x%7; toolbar %8,%9"_s.arg(int(event->type()))
                .arg(event->position().x()).arg(event->position().y()).arg(at.x()).arg(at.y())
                .arg(grip->width()).arg(grip->height()).arg(toolbar->x()).arg(toolbar->y()));
        };
        window->installEventFilter(&trace);
        QEventLoop loop;
        QObject::connect(&session, &CaptureSession::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(brush ? 45000 : 180000, &loop, &QEventLoop::quit);
        loop.exec();
        if (brush) {
            check(session.annotation()->itemCount() >= 2, "native mouse input did not create two strokes");
            ok = session.annotation()->composed().save(out.filePath(u"brush-native-export.png"_s)) && ok;
            say(u"native mouse brush objects: %1"_s.arg(session.annotation()->itemCount()));
        }
        grab(brush ? u"brush-native" : u"toolbar-after");
        return finish(window, ok);
    }
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF global = window->mapToGlobal(at.toPoint());
        QMouseEvent event(type, at, global, button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    if (brush) {
        // Real Qt mouse events -> production CaptureOverlay MouseArea ->
        // CaptureSession -> AnnotationModel -> canvas, using a synthetic base.
        auto* model = session.annotation();
        QList<QList<QPointF>> rawStrokes;
        QList<qint64> eventTimes;
        for (int row = 0; row < 3; ++row) {
            const QPointF from(210, 200 + row * 105);
            QList<QPointF> raw {annot::pixelCentre(from * dpr)};
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 620; ++i) {
                const qreal curve = row == 0 ? i * 0.06 : row == 1 ? 26 * std::sin(i / 95.0) : 0;
                const QPointF at = from + QPointF(i, curve + ((i / 2) % 2 ? 2 : -2));
                raw.append(annot::pixelCentre(at * dpr));
                QElapsedTimer timer;
                timer.start();
                send(QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton);
                eventTimes.append(timer.nsecsElapsed());
            }
            const QPointF end = from + QPointF(621, row == 0 ? 621 * 0.06 : row == 1 ? 26 * std::sin(621 / 95.0) : 0);
            raw.append(annot::pixelCentre(end * dpr));
            rawStrokes.append(raw);
            send(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
            const auto draft = model->document().items;
            send(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
            check(model->document().items == draft, "releasing changed the live stroke");
        }
        check(model->itemCount() == 3, "QML pointer routing did not create three strokes");
        const int penTool = model->tool();
        model->setTool(0); // let go of the pen's selection outline
        send(QEvent::MouseMove, QPointF(30, 30), Qt::NoButton, Qt::NoButton);
        grab(u"brush-overlay");
        const QImage exported = model->composed();
        ok = exported.save(out.filePath(u"brush-export.png"_s)) && ok;
        // Same events through the previous brush's release simplification,
        // with both images drawn by the production compositor.
        annot::Document previous = model->document();
        for (qsizetype i = 0; i < previous.items.size() && i < rawStrokes.size(); ++i)
            previous.items[i].points = annot::simplifyStroke(rawStrokes[i]);
        annot::Compositor oldCompositor;
        const QImage oldImage = oldCompositor.exportImage(previous, model->base(), model->sampleBounds());
        const int caption = qRound(50 * dpr);
        QImage comparison(QSize(exported.width() * 2, exported.height() + caption), QImage::Format_RGB32);
        comparison.fill(Qt::white);
        {
            QPainter painter(&comparison);
            QFont font = QGuiApplication::font();
            font.setPixelSize(qRound(20 * dpr));
            painter.setFont(font);
            painter.setPen(QColor(35, 40, 45));
            painter.drawText(qRound(20 * dpr), qRound(32 * dpr), u"改进前 · 同一段输入"_s);
            painter.drawText(exported.width() + qRound(20 * dpr), qRound(32 * dpr), u"改进后 · 实时防抖"_s);
            painter.drawImage(0, caption, oldImage);
            painter.drawImage(exported.width(), caption, exported);
        }
        ok = comparison.save(out.filePath(u"brush-comparison.png"_s)) && ok;
        std::sort(eventTimes.begin(), eventTimes.end());
        say(u"QML move event handling p95: %1 ms (%2 events; not a display frame-rate measurement)"_s
            .arg(eventTimes[eventTimes.size() * 95 / 100] / 1e6, 0, 'f', 3).arg(eventTimes.size()));
        const QImage visible = window->grabWindow();
        const QRect area(qRound(190 * dpr), qRound(170 * dpr), qRound(660 * dpr), qRound(300 * dpr));
        QImage expected;
        annot::Compositor fresh;
        fresh.render(model->document(), model->base(), model->sampleBounds(), area, &expected);
        const QImage got = visible.copy(area).convertToFormat(QImage::Format_RGB32);
        check(got == expected, "visible brush pixels differ from the export compositor");
        // GitHub #461: over the picture the pointer is the pen's tip, as wide as its
        // stroke, and a click (no drag) leaves a dot there.
        model->setTool(penTool);
        const QPointF dotAt(500, 262); // between the first two strokes
        send(QEvent::MouseMove, dotAt, Qt::NoButton, Qt::NoButton);
        const auto pointers = window->findChildren<capture::CapturePointer*>();
        check(pointers.size() == 1, "the overlay's pointer item was not found");
        if (pointers.size() == 1) {
            const capture::CapturePointer* pointer = pointers.first();
            const int tip = annot::toImagePx(model->styles().tool(annot::Kind::Pen).width, model->dpr());
            check(qFuzzyCompare(pointer->brushSize(), qreal(tip)), "the pointer does not show the pen's width");
            check(pointer->brushColor().rgb() == QColor::fromRgb(model->styles().tool(annot::Kind::Pen).color).rgb(),
                "the pointer does not show the pen's colour");
            check(pointer->cursor().shape() == Qt::BitmapCursor, "the pen's tip is not the cursor");
        }
        send(QEvent::MouseButtonPress, dotAt, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, dotAt, Qt::LeftButton, Qt::NoButton);
        const annot::Item dot = model->itemCount() == 4 ? model->document().items.last() : annot::Item {};
        check(dot.kind == annot::Kind::Pen && dot.points.size() == 1
                && (dot.points.first() - dotAt * dpr).manhattanLength() <= 2, // the pixel under the pointer
            "a click with the pen did not leave a dot");
        model->setTool(0);
        send(QEvent::MouseMove, QPointF(30, 30), Qt::NoButton, Qt::NoButton);
        if (pointers.size() == 1)
            check(pointers.first()->brushSize() == 0, "the tip stayed with another tool");
        grab(u"brush-dot");
        say(u"brush QML input, release stability and visible/export pixel checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
        return finish(window, ok);
    }
    const auto drag = [&](QPointF delta, int steps = 12) {
        const QPointF from = grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2));
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= steps; ++i)
            send(QEvent::MouseMove, from + delta * (double(i) / steps), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, from + delta, Qt::LeftButton, Qt::NoButton);
        settle(window);
    };
    const QRect selection = screen.selection();
    const QPointF original = toolbar->position();
    const QString side = toolbar->property("side").toString();
    drag(QPointF(90, -90));
    check(toolbar->property("manuallyPlaced").toBool(), "grip drag did not move the toolbar");
    check(toolbar->x() > original.x() + 30 && toolbar->y() < original.y() - 30, "toolbar did not follow both drag axes");
    check(screen.selection() == selection && !session.annotation()->hasItems(), "drag reached the selection or annotation canvas");
    check(toolbar->property("side").toString() == side, "drag flipped the toolbar rows");
    const QPointF beforeFast = toolbar->position();
    drag(QPointF(-40, 20), 1);
    check(toolbar->x() < beforeFast.x() - 30 && toolbar->y() > beforeFast.y() + 10,
        "a drag delivered as one move did not reposition the toolbar");
    grab(u"toolbar-moved");
    const QPointF moved = toolbar->position();
    // The select button comes first (on while no tool is), then the tools.
    auto* selectButton = window->findChild<QQuickItem*>(u"captureToolbarSelect"_s);
    check(selectButton && selectButton->property("current").toBool(), "the select button is not on while no tool is");
    if (!selectButton)
        return finish(window, false);
    const auto clickAt = [&](QPointF at) {
        send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
        settle(window);
    };
    const QPointF selectAt = selectButton->mapToScene(QPointF(selectButton->width() / 2, selectButton->height() / 2));
    const QPointF firstTool = selectButton->mapToScene(QPointF(selectButton->width() + 4 + 16, selectButton->height() / 2));
    clickAt(firstTool);
    check(session.annotation()->tool() == 0 && session.annotation()->panelVisible(), "annotation button stopped working after a drag");
    check(!selectButton->property("current").toBool(), "the select button stayed on with a tool chosen");
    check(toolbar->position() == moved, "opening the style panel moved the toolbar");
    clickAt(selectAt); // out of the tool: what was drawn can be picked again
    check(session.annotation()->tool() == -1 && selectButton->property("current").toBool(), "the select button did not leave the tool");
    check(toolbar->position() == moved, "leaving the tool moved the toolbar");
    grab(u"toolbar-select");
    clickAt(firstTool);
    check(session.annotation()->tool() == 0 && session.annotation()->panelVisible(), "the tool did not come back after select");
    grab(u"toolbar-with-style");
    {
        // The style panel at the same end as the second card (#586).
        auto* panel = window->findChild<QQuickItem*>(u"captureStylePanel"_s);
        check(panel && panel->isVisible() && panel->width() < toolbar->width()
                && std::abs(panel->x() + panel->width() - toolbar->width()) < 1 / dpr,
            "the style panel is not at the toolbar's right end after a drag to the right");
    }
    grip->forceActiveFocus(Qt::TabFocusReason);
    const QPointF beforeKey = toolbar->position();
    QKeyEvent moveKey(QEvent::KeyPress, Qt::Key_Up, Qt::ShiftModifier);
    QCoreApplication::sendEvent(window, &moveKey);
    check(std::abs(toolbar->y() - beforeKey.y() + 10) <= 1 / dpr && screen.selection() == selection,
        "focused grip arrow keys moved the selection instead of the toolbar");
    QKeyEvent hideKey(QEvent::KeyPress, Qt::Key_H, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &hideKey);
    check(session.toolbarHidden(), "focused grip swallowed the toolbar shortcut");
    QKeyEvent showKey(QEvent::KeyPress, Qt::Key_H, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &showKey);
    check(!session.toolbarHidden(), "hiding the focused grip lost keyboard focus");
    drag(QPointF(-2000, -2000));
    check(toolbar->x() == 0 && toolbar->y() == 0, "top-left screen bounds failed");
    drag(QPointF(3000, 2000));
    check(toolbar->x() >= 0 && toolbar->y() >= 0 && toolbar->x() + toolbar->width() <= logical.width() + 1 / dpr
        && toolbar->y() + toolbar->height() <= logical.height() + 1 / dpr, "toolbar or style row left the screen");
    check(screen.selection() == selection && !session.annotation()->hasItems(), "edge drag changed the screenshot");
    grab(u"toolbar-edge");
    session.annotation()->setTool(-1);
    const QPointF kept = toolbar->position();
    session.keyPressed(Qt::Key_Left, Qt::NoModifier);
    settle(window);
    check(toolbar->position() == kept, "adjusting the selection lost manual placement");
    session.keyPressed(Qt::Key_H, Qt::NoModifier);
    session.keyPressed(Qt::Key_H, Qt::NoModifier);
    check(toolbar->position() == kept, "hiding the toolbar lost manual placement");
    select(QRect(160, 450, 760, 150));
    settle(window);
    check(!toolbar->property("manuallyPlaced").toBool(), "new selection did not reset automatic placement");
    check(toolbar->property("side").toString() == u"above", "bottom selection did not place the toolbar above");
    drag(QPointF(40, -70));
    check(toolbar->property("manuallyPlaced").toBool() && toolbar->property("side").toString() == u"above", "dragging above the selection failed");
    checkRows(true);
    grab(u"toolbar-above");
    {
        // Dragged to the left, the pointer ends at the selection's left: the shorter rows there (#586);
        // hiding and showing the toolbar with the pointer elsewhere leaves them.
        select(QRect(40, 130, 420, 230), true);
        settle(window);
        checkRows(false, false);
        session.annotation()->setTool(0);
        settle(window);
        auto* panel = window->findChild<QQuickItem*>(u"captureStylePanel"_s);
        // 4 px: the toolbar is at the screen's edge here, which the panel keeps off.
        check(panel && panel->isVisible() && panel->x() <= 4, "the style panel is not at the toolbar's left end after a drag to the left");
        grab(u"toolbar-leftward");
        session.annotation()->setTool(-1);
        session.pointerMove(0, QPoint(qRound(1000 * dpr), qRound(500 * dpr)));
        session.keyPressed(Qt::Key_H, Qt::NoModifier);
        session.keyPressed(Qt::Key_H, Qt::NoModifier);
        settle(window);
        checkRows(false, false);
    }
    {
        // The editing window's toolbar: the same item without a session, one card with everything.
        QQmlComponent barComponent(&engine, u"WinShun"_s, u"AnnotateToolbar"_s);
        QQuickWindow editorWindow;
        editorWindow.resize(QSize(1000, 80));
        editorWindow.setColor(QColor(args.contains(u"--dark"_s) ? QColor(32, 32, 32) : QColor(243, 243, 243)));
        auto* editorBar = qobject_cast<QQuickItem*>(barComponent.createWithInitialProperties({
            {u"annot"_s, QVariant::fromValue(session.annotation())}, {u"editor"_s, true}, {u"dpr"_s, dpr}}));
        if (!editorBar) { say(barComponent.errorString()); return finish(window, false); }
        editorBar->setParentItem(editorWindow.contentItem());
        editorBar->setPosition(QPointF(12, 12));
        showOffScreen(&editorWindow);
        settle(&editorWindow);
        auto* editorRow2 = editorBar->findChild<QQuickItem*>(u"captureToolbarRow2"_s);
        check(editorRow2 && !editorRow2->isVisible(), "the editor toolbar has a second row");
        check(editorBar->height() == 44, "the editor toolbar is not one 44 px card");
        ok = saveGrab(&editorWindow, out.filePath(u"toolbar-editor.png"_s)) && ok;
        delete editorBar;
    }
    say(u"toolbar drag checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

int runSelectionKeys(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlApplicationEngine engine;
    QQmlComponent fixtureComponent(&engine);
    fixtureComponent.setData(R"(
        import QtQuick
        Window {
            property int generation: 0
            color: generation % 2 ? "#e6ecff" : "#f4f6f8"
            flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
            Text {
                x: 80; y: 48
                text: "截图精调验证 / Capture keyboard verification · " + generation
                color: "#253047"; font.pixelSize: 24
            }
        }
    )", QUrl(u"qrc:/selection-keys-fixture.qml"_s));
    std::unique_ptr<QQuickWindow> fixture(qobject_cast<QQuickWindow*>(fixtureComponent.create()));
    if (!fixture) { say(fixtureComponent.errorString()); return 3; }
    fixture->showFullScreen();
    settle(fixture.get());
    QImage copied;
    int copies = 0;
    Capture::Callbacks callbacks;
    callbacks.copy = [&](const QImage& image, const QByteArray&, const QString&, const Capture::Callbacks::Read&) { copied = image; ++copies; };
    QImage formulaPicture;
    QRect formulaWhere;
    int formulas = 0;
    callbacks.formula = [&](const QImage& image, const QRect& where) {
        formulaPicture = image;
        formulaWhere = where;
        ++formulas;
    };
    Capture capture(&engine, std::move(callbacks));
    QQuickWindow* overlay = nullptr;
    CaptureSession* session = nullptr;
    CaptureScreen* screen = nullptr;
    bool ok = true;
    const auto check = [&](bool passed, const char* what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, QString::fromUtf8(what)));
        ok = passed && ok;
    };
    const auto waitFor = [&](const std::function<bool()>& ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 8000)
            pump(20);
        return ready();
    };
    const auto begin = [&] {
        capture.trigger();
        return waitFor([&] {
            for (QWindow* window : QGuiApplication::topLevelWindows()) {
                auto* model = window->property("screenModel").value<CaptureScreen*>();
                auto* state = window->property("session").value<CaptureSession*>();
                if (model && state && model->hasImage() && state->active() && window->isVisible()
                    && window->isActive() && window->screen() == fixture->screen()) {
                    overlay = qobject_cast<QQuickWindow*>(window);
                    session = state;
                    screen = model;
                    return overlay && overlay->activeFocusItem();
                }
            }
            return false;
        });
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QKeyEvent press(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(overlay, &press);
        QKeyEvent release(QEvent::KeyRelease, code, modifiers);
        QCoreApplication::sendEvent(overlay, &release);
        pump(20);
    };
    const auto mouse = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF logical(at.x() / screen->dpr(), at.y() / screen->dpr());
        QMouseEvent event(type, logical, overlay->mapToGlobal(logical.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(overlay, &event);
        pump(20);
    };
    // The production Capture controller freezes the real fixture with Grabber.
    // Copy is intercepted here, so these runs never write the user's clipboard.
    for (int i = 0; i < 12; ++i) {
        fixture->setProperty("generation", i);
        settle(fixture.get());
        if (!begin()) { check(false, "real capture overlay appeared"); return 4; }
        if (i == 0) {
            key(Qt::Key_R);
            check(!session->hasSelection() && !screen->notice().isEmpty(), "R with no history gives feedback");
        }
        const QRect area(180 + i * 4, 200, 320, 160);
        mouse(QEvent::MouseButtonPress, area.topLeft(), Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, area.bottomRight(), Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, area.bottomRight(), Qt::LeftButton, Qt::NoButton);
        check(session->selectionRect() == area, "real QML mouse routing selected exact physical pixels");
        const QImage expected = screen->image().copy(area);
        key(Qt::Key_Return);
        check(waitFor([&] { return !capture.busy(); }) && copies == i + 1 && copied == expected,
            "Enter exported the frozen pixels through Capture");
    }
    const QRgb previousColor = copied.pixel(0, 0);
    fixture->setProperty("generation", 12);
    settle(fixture.get());
    if (!begin()) { check(false, "capture reopened for region recall"); return 4; }
    check(session->selectionHistoryCount() == 10, "only ten unique completed regions retained");
    for (int i = 0; i < 10; ++i) {
        key(Qt::Key_R);
        check(session->selectionRect() == QRect(180 + (11 - i) * 4, 200, 320, 160), "R cycles regions newest first");
    }
    key(Qt::Key_R);
    check(session->recalledSelection() == 0, "R wraps to the newest region");
    key(Qt::Key_R, Qt::ShiftModifier);
    check(session->recalledSelection() == 9, "Shift+R cycles in reverse");
    key(Qt::Key_R);
    const QRect recalled = session->selectionRect();
    QList<QPoint> pointerRequests;
    const QMetaObject::Connection pointerWatch = QObject::connect(session, &CaptureSession::cursorMoveRequested, session,
        [&](const QPoint& global) { pointerRequests.append(global); });
    key(Qt::Key_D);
    key(Qt::Key_S, Qt::ShiftModifier);
    QObject::disconnect(pointerWatch);
    check(pointerRequests.size() == 2 && session->selectionRect() == recalled && session->annotation()->tool() < 0,
        "WASD requested pointer moves and left the area alone (distances are covered by tst_capture)");
    key(Qt::Key_Left);
    key(Qt::Key_Up);
    check(session->selectionRect() == recalled.translated(-1, -1), "arrow keys moved the area by one physical pixel");
    key(Qt::Key_Right, Qt::ShiftModifier);
    key(Qt::Key_Down, Qt::ShiftModifier);
    const QRect adjusted(recalled.topLeft() - QPoint(1, 1), recalled.size() + QSize(1, 1));
    check(session->selectionRect() == adjusted && session->annotation()->tool() < 0,
        "Shift+arrows resized by one pixel without selecting a tool or starting a countdown");
    const QImage expected = screen->image().copy(adjusted);
    check(expected.pixel(0, 0) != previousColor, "R uses the newly frozen picture");
    settle(overlay);
    check(saveGrab(overlay, out.filePath(u"selection-keyboard.png"_s)), "saved actual overlay for visual inspection");
    key(Qt::Key_Return);
    check(waitFor([&] { return !capture.busy(); }) && copies == 13 && copied == expected,
        "recalled and adjusted region exports exact current pixels");
    check(copied.save(out.filePath(u"selection-export.png"_s)), "saved exported pixels");
    // Shift+F hands the area to 公式识别 (F alone is the size panel, --selection-size).
    if (!begin()) { check(false, "capture reopened for formula"); return 4; }
    key(Qt::Key_R);
    const QRect formulaArea = session->selectionRect();
    const QImage formulaExpected = screen->image().copy(formulaArea);
    key(Qt::Key_F, Qt::ShiftModifier);
    check(waitFor([&] { return !capture.busy(); }) && formulas == 1 && copies == 13 && formulaPicture == formulaExpected
              && formulaWhere == QRect(screen->rect().topLeft() + formulaArea.topLeft(), formulaArea.size()),
        "Shift+F handed the exact area and its place on the screen to formula recognition");
    if (!begin()) { check(false, "capture reopened for text input"); return 4; }
    key(Qt::Key_R);
    const QRect beforeText = session->selectionRect();
    key(Qt::Key_1);
    check(session->annotation()->tool() == 0, "1 still selects the rectangle tool");
    key(Qt::Key_1);
    key(Qt::Key_3);
    check(session->annotation()->tool() == 2, "3 still selects the arrow tool");
    key(Qt::Key_3);
    key(Qt::Key_T);
    mouse(QEvent::MouseButtonPress, beforeText.center(), Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, beforeText.center(), Qt::LeftButton, Qt::NoButton);
    check(session->annotation()->editingText(), "text annotation accepts keyboard focus");
    for (const QChar letter : u"wasdr"_s) {
        QKeyEvent press(QEvent::KeyPress, letter.toUpper().unicode(), Qt::NoModifier, QString(letter));
        QCoreApplication::sendEvent(overlay, &press);
        QKeyEvent release(QEvent::KeyRelease, letter.toUpper().unicode(), Qt::NoModifier);
        QCoreApplication::sendEvent(overlay, &release);
        pump(20);
    }
    check(session->annotation()->editing().value(u"text"_s).toString() == u"wasdr"
        && session->selectionRect() == beforeText, "typing WASDR edits text without moving or restoring the area");
    key(Qt::Key_Return, Qt::ControlModifier);
    check(copies == 13 && session->hasAnnotations(), "Ctrl+Enter commits text without copying the screenshot");
    key(Qt::Key_R);
    check(session->hasAnnotations() && session->selectionRect() == beforeText, "R protects existing annotations");
    capture.trigger();
    check(waitFor([&] { return !capture.busy(); }), "cancel closes only the isolated capture");
    fixture->hide();
    say(u"selection keyboard checks: %1; %2 warning(s)"_s.arg(ok ? u"passed"_s : u"failed"_s).arg(g_warnings));
    return ok && g_warnings == 0 ? 0 : 4;
}

// --whole: 截当前屏幕 and 截当前窗口 through a real Capture (the screen frozen,
// the overlays made and shown) over a window of our own: the monitor the
// pointer is on copied whole at once; the window in front copied at its own
// size; and with no action the capture left open on that window, to be
// adjusted. The copies go to this process only, not the clipboard.
int runWhole(const QStringList& args)
{
    using namespace capture;
    QQmlApplicationEngine engine;
    QQmlComponent fixtureComponent(&engine);
    fixtureComponent.setData(R"(
        import QtQuick
        Window {
            x: 160; y: 120; width: 640; height: 400
            color: "#2e7d32"
            flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
            Text { anchors.centerIn: parent; text: "截当前窗口 / Capture current window"; color: "white"; font.pixelSize: 22 }
        }
    )", QUrl(u"qrc:/whole-fixture.qml"_s));
    std::unique_ptr<QQuickWindow> fixture(qobject_cast<QQuickWindow*>(fixtureComponent.create()));
    if (!fixture) { say(fixtureComponent.errorString()); return 3; }
    fixture->show();
    fixture->requestActivate();
    settle(fixture.get());
    pump(300);
    QImage copied;
    int copies = 0;
    Capture::Callbacks callbacks;
    callbacks.copy = [&](const QImage& image, const QByteArray&, const QString&, const Capture::Callbacks::Read&) { copied = image; ++copies; };
    Capture capture(&engine, std::move(callbacks));
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto waitFor = [&](const std::function<bool()>& ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 8000)
            pump(20);
        return ready();
    };
    const auto size = [](const QImage& image) { return u"%1x%2"_s.arg(image.width()).arg(image.height()); };
    const HWND own = reinterpret_cast<HWND>(fixture->winId());
    const bool front = ::GetForegroundWindow() == own;
    RECT frame {};
    ::GetWindowRect(own, &frame); // no frame of the system's: its bounds are what DWM shows
    const QSize windowSize(frame.right - frame.left, frame.bottom - frame.top);
    MONITORINFO monitor {sizeof monitor};
    POINT cursor {};
    ::GetCursorPos(&cursor);
    ::GetMonitorInfoW(::MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
    const QSize screenSize(monitor.rcMonitor.right - monitor.rcMonitor.left, monitor.rcMonitor.bottom - monitor.rcMonitor.top);

    capture.triggerWhole(Capture::Whole::Screen, u"copy"_s);
    check(waitFor([&] { return copies == 1 && !capture.busy(); }), u"current screen: copied at once, the capture closed"_s);
    check(copied.size() == screenSize, u"current screen: the whole monitor under the pointer, %1 of %2x%3"_s.arg(size(copied))
            .arg(screenSize.width()).arg(screenSize.height()));
    pump(400);
    if (front && ::GetForegroundWindow() == own) {
        capture.triggerWhole(Capture::Whole::Window, u"copy"_s);
        check(waitFor([&] { return copies == 2 && !capture.busy(); }), u"current window: copied at once, the capture closed"_s);
        check(copied.size() == windowSize, u"current window: the window in front, %1 of %2x%3"_s.arg(size(copied))
                .arg(windowSize.width()).arg(windowSize.height()));
        const QColor middle = copied.pixelColor(copied.width() / 2, copied.height() / 4);
        check(middle == QColor(0x2e, 0x7d, 0x32), u"current window: its own picture (%1)"_s.arg(middle.name()));
        pump(400);
    } else {
        say(u"SKIP: current window (our window is not in front: someone is using the PC)"_s);
    }
    // No action: the capture stays, the selection made; then one Copy as from the toolbar.
    capture.triggerWhole(Capture::Whole::Screen, u"none"_s);
    CaptureSession* session = nullptr;
    const bool stays = waitFor([&] {
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* state = window->property("session").value<CaptureSession*>();
            if (state && state->active() && window->isVisible())
                session = state;
        }
        return session && session->hasSelection();
    });
    pump(300);
    check(stays && capture.busy() && copies == (front ? 2 : 1), u"stay to annotate: the capture is open with its selection, nothing copied"_s);
    if (session) {
        check(session->selectionRect().size() == screenSize, u"stay to annotate: the monitor is selected"_s);
        capture.triggerWhole(Capture::Whole::Window, u"copy"_s); // a capture is up: nothing
        pump(200);
        check(capture.busy() && session->selectionRect().size() == screenSize, u"again while a capture is up: nothing"_s);
        session->act(static_cast<int>(CaptureSession::Action::Cancel));
    }
    check(waitFor([&] { return !capture.busy(); }), u"closed"_s);
    say(u"whole captures: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 1;
}

// --selection-size: the size panel (CaptureSizeBox.qml, GitHub #308) in the
// real overlay over a made-up desktop, through the overlay's own mouse and
// key routing: F before a selection and a preset picked, the label clicked,
// numbers typed, the lock, the arrows, the list added to and taken from, and
// the picture copied at the size asked for; size-*.png.
int runSelectionSize(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlApplicationEngine engine;
    QQmlComponent fixtureComponent(&engine);
    fixtureComponent.setData(R"(
        import QtQuick
        Window {
            color: "#f4f6f8"
            flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
            Text {
                x: 80; y: 48
                text: "截图尺寸验证 / Capture size verification"
                color: "#253047"; font.pixelSize: 24
            }
        }
    )", QUrl(u"qrc:/selection-size-fixture.qml"_s));
    std::unique_ptr<QQuickWindow> fixture(qobject_cast<QQuickWindow*>(fixtureComponent.create()));
    if (!fixture) { say(fixtureComponent.errorString()); return 3; }
    fixture->showFullScreen();
    settle(fixture.get());
    QImage copied;
    int copies = 0;
    QStringList kept;
    Capture::Callbacks callbacks;
    callbacks.copy = [&](const QImage& image, const QByteArray&, const QString&, const Capture::Callbacks::Read&) { copied = image; ++copies; };
    callbacks.sizePresetsChanged = [&](const QString& text) { kept.append(text); };
    Capture capture(&engine, std::move(callbacks));
    capture.setSizePresets(u"640x480,16:9"_s);
    QQuickWindow* overlay = nullptr;
    CaptureSession* session = nullptr;
    CaptureScreen* screen = nullptr;
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto waitFor = [&](const std::function<bool()>& ready) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < 8000)
            pump(20);
        return ready();
    };
    capture.trigger();
    const bool begun = waitFor([&] {
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* model = window->property("screenModel").value<CaptureScreen*>();
            auto* state = window->property("session").value<CaptureSession*>();
            if (model && state && model->hasImage() && state->active() && window->isVisible()
                && window->isActive() && window->screen() == fixture->screen()) {
                overlay = qobject_cast<QQuickWindow*>(window);
                session = state;
                screen = model;
                return overlay && overlay->activeFocusItem();
            }
        }
        return false;
    });
    if (!begun) { check(false, u"real capture overlay appeared"_s); return 4; }
    // By the items on the screen: a Repeater's rows are not QObject children of the window.
    const auto item = [&](const char* name) { return visualItem(overlay->contentItem(), QString::fromLatin1(name)); };
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, at, overlay->mapToGlobal(at), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(overlay, &event);
        pump(20);
    };
    const auto middle = [](QQuickItem* target) { return target->mapToScene(QPointF(target->width() / 2, target->height() / 2)); };
    const auto click = [&](QQuickItem* target) {
        if (!target || !target->isVisible())
            return false;
        const QPointF at = middle(target);
        send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
        return true;
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier, const QString& text = {}) {
        QKeyEvent press(QEvent::KeyPress, code, modifiers, text);
        QCoreApplication::sendEvent(overlay, &press);
        QKeyEvent release(QEvent::KeyRelease, code, modifiers);
        QCoreApplication::sendEvent(overlay, &release);
        pump(20);
    };
    const auto type = [&](const QString& digits) {
        for (const QChar digit : digits)
            key(Qt::Key_0 + digit.digitValue(), Qt::NoModifier, QString(digit));
    };
    const auto shownAs = [&](const char* name) { QQuickItem* i = item(name); return i && i->isVisible(); };
    const auto fieldText = [&](const char* name) {
        QQuickItem* field = item(name);
        QObject* input = field ? field->property("input").value<QObject*>() : nullptr;
        return input ? input->property("text").toString() : QString();
    };
    const auto typing = [&] { // a number field has the keys
        const QQuickItem* focus = overlay->activeFocusItem();
        return focus && focus->inherits("QQuickTextInput");
    };
    const auto grab = [&](QStringView name) {
        settle(overlay);
        check(saveGrab(overlay, out.filePath(name.toString())), u"saved %1"_s.arg(name));
    };
    const qreal dpr = screen->dpr();
    const QSize pixels = screen->pixels();
    const QPointF centre(pixels.width() / dpr / 2, pixels.height() / dpr / 2);

    // Before a selection: F opens it by the pointer, the list out; a size makes a selection there.
    send(QEvent::MouseMove, centre, Qt::NoButton, Qt::NoButton);
    check(shownAs("captureSizeLabel") && !shownAs("captureSizePanel"), u"at rest it is the label"_s);
    key(Qt::Key_F, Qt::NoModifier, u"f"_s);
    check(waitFor([&] { return session->sizeEditing() && shownAs("captureSizePanel") && shownAs("captureSizeList") && typing(); }),
        u"F with no selection opens the panel with its list, the width has the keys"_s);
    check(!screen->magnifierShown() && session->keyHints().isEmpty(), u"the magnifier and the key hints give way"_s);
    grab(u"size-before-selection.png");
    check(click(item("captureSizePreset0")), u"the first preset can be clicked"_s);
    const QPoint at = screen->cursor();
    check(session->hasSelection() && session->selectionRect().size() == QSize(640, 480)
            && session->selectionRect().contains(at),
        u"a size preset makes a 640 × 480 selection about the pointer: %1x%2"_s.arg(session->selectionRect().width()).arg(session->selectionRect().height()));
    check(!session->sizeEditing() && !shownAs("captureSizePanel") && !typing(), u"the panel closed and the capture has the keys again"_s);

    // The label clicked: numbers typed, Tab to the height, Enter.
    const QPoint corner = session->selectionRect().topLeft();
    check(click(item("captureSizeLabel")), u"the label can be clicked"_s);
    check(waitFor([&] { return shownAs("captureSizePanel") && typing(); }) && !shownAs("captureSizeList")
            && fieldText("captureSizeWidth") == u"640" && fieldText("captureSizeHeight") == u"480",
        u"a click on the label opens the panel with the size now, the list closed"_s);
    type(u"800"_s);
    key(Qt::Key_Tab);
    check(session->selectionRect() == QRect(corner, QSize(800, 480)), u"Tab gives the width typed to the selection"_s);
    type(u"600"_s);
    key(Qt::Key_Return);
    check(session->selectionRect() == QRect(corner, QSize(800, 600)) && !session->sizeEditing() && !typing(),
        u"Enter gives 800 × 600 with the top left where it was, and closes the panel"_s);
    key(Qt::Key_Right, Qt::ShiftModifier);
    check(session->selectionRect().size() == QSize(801, 600), u"the capture's own keys work again (Shift+Right)"_s);
    key(Qt::Key_Left, Qt::ShiftModifier);

    // The lock: the other number follows the one typed; the arrows step.
    key(Qt::Key_F, Qt::NoModifier, u"f"_s);
    check(waitFor([&] { return shownAs("captureSizePanel") && typing(); }), u"F with a selection opens the panel"_s);
    check(click(item("captureSizeLock")) && session->ratioLocked() && session->ratio() == QSize(800, 600) && typing(),
        u"the lock holds 800 : 600 and the field keeps the keys"_s);
    type(u"400"_s);
    check(fieldText("captureSizeHeight") == u"300", u"with the lock the height follows the width typed: "_s + fieldText("captureSizeHeight"));
    key(Qt::Key_Return);
    check(session->selectionRect() == QRect(corner, QSize(400, 300)), u"Enter gives 400 × 300"_s);
    key(Qt::Key_F, Qt::NoModifier, u"f"_s);
    waitFor([&] { return typing(); });
    key(Qt::Key_Up);
    check(session->selectionRect().size() == QSize(401, 301) && fieldText("captureSizeWidth") == u"401"
            && fieldText("captureSizeHeight") == u"301" && session->sizeEditing(),
        u"Up steps a pixel, the shape kept, the panel stays"_s);
    key(Qt::Key_Down);
    key(Qt::Key_Down, Qt::ShiftModifier);
    check(session->selectionRect().size() == QSize(390, 293), u"Shift+Down steps ten: %1x%2"_s.arg(session->selectionRect().width()).arg(session->selectionRect().height()));
    key(Qt::Key_F, Qt::NoModifier, u"f"_s); // a letter in the field: not the capture's
    key(Qt::Key_C, Qt::NoModifier, u"c"_s);
    check(session->active() && session->sizeEditing() && fieldText("captureSizeWidth") == u"390", u"letters typed into the panel do nothing"_s);

    // The list: a shape, the size now added, a preset taken out.
    check(click(item("captureSizePresets")) && shownAs("captureSizeList"), u"the arrow opens the list"_s);
    grab(u"size-panel.png");
    check(click(item("captureSizeAdd")) && kept.value(0) == u"640x480,16:9,390x293" && shownAs("captureSizeList"),
        u"the size now is kept as a preset: "_s + kept.join(u" | "));
    check(click(item("captureSizeAdd")) && kept.size() == 1, u"not twice"_s);
    QQuickItem* first = item("captureSizePreset0");
    send(QEvent::MouseMove, first ? middle(first) : centre, Qt::NoButton, Qt::NoButton);
    check(click(item("captureSizePreset0Remove")) && kept.value(1) == u"16:9,390x293" && session->selectionRect().size() == QSize(390, 293),
        u"a preset is taken out without being applied: "_s + kept.join(u" | "));
    key(Qt::Key_Down);
    key(Qt::Key_Return);
    check(session->ratio() == QSize(16, 9) && session->selectionRect().size() == QSize(390, 219) && !session->sizeEditing(),
        u"the arrows and Enter pick 16 : 9 from the list: %1x%2"_s.arg(session->selectionRect().width()).arg(session->selectionRect().height()));
    grab(u"size-locked-label.png");

    // Esc closes the panel only; a press on the picture closes it too.
    key(Qt::Key_F, Qt::NoModifier, u"f"_s);
    waitFor([&] { return typing(); });
    key(Qt::Key_Escape);
    check(session->active() && session->hasSelection() && !session->sizeEditing() && !typing(), u"Esc closes the panel, not the selection"_s);
    key(Qt::Key_F, Qt::NoModifier, u"f"_s);
    waitFor([&] { return typing(); });
    const QRect before = session->selectionRect();
    const QPointF inside((before.center().x()) / dpr, (before.center().y()) / dpr);
    send(QEvent::MouseButtonPress, inside, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, inside, Qt::LeftButton, Qt::NoButton);
    check(!session->sizeEditing() && !typing() && session->selectionRect() == before, u"a press on the picture closes the panel"_s);

    const QImage expected = screen->image().copy(before);
    key(Qt::Key_Return);
    check(waitFor([&] { return !capture.busy(); }) && copies == 1 && copied == expected && copied.size() == QSize(390, 219),
        u"Enter copies the picture at the size asked for"_s);
    fixture->hide();
    say(u"selection size checks: %1; %2 warning(s)"_s.arg(ok ? u"passed"_s : u"failed"_s).arg(g_warnings));
    return ok && g_warnings == 0 ? 0 : 4;
}

// --size-label: where the size label goes (capture::placeSizeLabel, GitHub
// #540) in the real overlay over a made-up desktop, by selections dragged
// with the overlay's own mouse routing: in the open, at the screen's top (a
// title bar), small in its top left corner, along its bottom, from top to
// bottom, and the whole screen. Outside the selection and clear of the
// toolbar wherever there is room; sizelabel-*.png.
int runSizeLabel(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1280, 800);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    QImage image(pixels, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        painter.scale(dpr, dpr);
        painter.fillRect(QRect(QPoint(), logical), QColor(244, 246, 248));
        painter.fillRect(QRect(0, 0, logical.width(), 40), QColor(226, 232, 240)); // a maximized window's title bar
        painter.setPen(QColor(37, 48, 71));
        QFont font(QGuiApplication::font().family());
        font.setPixelSize(15);
        painter.setFont(font);
        painter.drawText(16, 26, u"季度报告 - 文档"_s);
        for (int line = 0; line < 12; ++line)
            painter.drawText(48, 96 + line * 40, u"第 %1 行：截图尺寸显示在选区外面，不挡住要标注的地方。"_s.arg(line + 1));
    }
    screen.setImage(image);
    CaptureSession session;
    session.begin({&screen}, {});

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    showOffScreen(window);
    settle(window);
    auto* label = window->findChild<QQuickItem*>(u"captureSizeBox"_s);
    auto* toolbar = window->findChild<QQuickItem*>(u"captureToolbar"_s);
    if (!label || !toolbar) { say(u"FAIL: the size label or the toolbar not found"_s); return finish(window, false); }
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    const auto rectOf = [](const QQuickItem* item) { return QRectF(item->mapToScene(QPointF()), item->size()); };
    struct Case {
        const char* name;
        QPointF from;
        QPointF to;
        bool outside; // there is room outside the selection
    };
    const Case cases[] {{"open", {300, 200}, {900, 500}, true},
        {"title-bar", {0, 0}, {1279, 39}, true},
        {"top-left-small", {0, 0}, {120, 60}, true},
        {"bottom", {200, 700}, {1000, 799}, true},
        {"top-to-bottom", {500, 0}, {800, 799}, true},
        {"whole-screen", {0, 0}, {1279, 799}, false}};
    for (const Case& c : cases) {
        session.begin({&screen}, {}); // afresh
        send(QEvent::MouseMove, c.from, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, c.from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 6; ++i)
            send(QEvent::MouseMove, c.from + (c.to - c.from) * (i / 6.0), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, c.to, Qt::LeftButton, Qt::NoButton);
        settle(window);
        const QRect picked = session.selectionRect();
        const QRectF selection(picked.x() / dpr, picked.y() / dpr, picked.width() / dpr, picked.height() / dpr);
        const QRectF at = rectOf(label);
        const QRectF bar = rectOf(toolbar);
        const QString where = u"%1: label %2,%3 %4x%5, selection %6,%7 %8x%9"_s.arg(QLatin1StringView(c.name))
            .arg(at.x()).arg(at.y()).arg(at.width()).arg(at.height())
            .arg(selection.x()).arg(selection.y()).arg(selection.width()).arg(selection.height());
        check(session.hasSelection() && label->isVisible() && toolbar->isVisible(), u"%1: selected, the label and the toolbar shown"_s.arg(QLatin1StringView(c.name)));
        check(QRectF(QPointF(), QSizeF(logical)).contains(at), u"on the screen: "_s + where);
        check(at.intersects(selection) != c.outside, (c.outside ? u"outside the selection: "_s : u"inside, no room outside: "_s) + where);
        check(!at.intersects(bar), u"%1: clear of the toolbar at %2,%3 %4x%5"_s.arg(QLatin1StringView(c.name))
            .arg(bar.x()).arg(bar.y()).arg(bar.width()).arg(bar.height()));
        ok = saveGrab(window, out.filePath(u"sizelabel-%1.png"_s.arg(QLatin1StringView(c.name)))) && ok;
    }
    say(u"size label checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --rounded-corners: the toolbar's 圆角 button (AnnotateToolbar.qml, CaptureSession::
// cornerRadius) in the real overlay over a made-up desktop, through the overlay's
// own mouse routing: a selection dragged; the button clicked through 6, 12 and 20
// pixels and back to square; the right click that squares it at once. The
// selection's corner is dimmed where it is cut (CaptureOverlay.qml's ring) and
// bright where it is not; roundedcorners-*.png.
int runRoundedCorners(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1280, 800);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    QImage image(pixels, QImage::Format_RGB32);
    image.fill(QColor(244, 246, 248));
    screen.setImage(image);
    CaptureSession session;
    session.begin({&screen}, {});

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    showOffScreen(window);
    settle(window);
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    // Drag a selection; the corner of it that is tested is its top left.
    const QPointF from(300, 200);
    const QPointF to(900, 500);
    send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    for (int i = 1; i <= 6; ++i)
        send(QEvent::MouseMove, from + (to - from) * (i / 6.0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    settle(window);
    check(session.hasSelection(), u"a selection was dragged"_s);
    auto* button = visualItem(window->contentItem(), u"captureToolbarRound"_s);
    auto* ring = visualItem(window->contentItem(), u"captureCornerRing"_s);
    check(button && button->isVisible() && ring, u"the 圆角 button and overlay are present"_s);
    if (!ok)
        return finish(window, false);
    const auto click = [&](QQuickItem* item, Qt::MouseButton key = Qt::LeftButton) {
        const QPointF at = item->mapToScene(item->boundingRect().center());
        send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, at, key, key);
        send(QEvent::MouseButtonRelease, at, key, Qt::NoButton);
    };
    // The grey of the picture a pixel in from the selection's top left, as the window shows it now.
    const auto grey = [&](QPointF logicalPoint) {
        settle(window);
        const QImage shot = window->grabWindow().convertToFormat(QImage::Format_RGB32);
        return qGray(shot.pixel(qRound(logicalPoint.x() * dpr), qRound(logicalPoint.y() * dpr)));
    };
    // The selection's corner handles cover three and a half pixels in, so the picture is read 4 in
    // along the diagonal: cut away by an arc of 20 pixels (its depth there is 5.9), not by one of 12 or less.
    const QPointF inDiagonal = from + QPointF(4.0, 4.0);
    const int bright = grey(from + QPointF(120, 80)); // well inside: as the picture is
    const int dimmed = qRound(bright * 0.55); // black at 45 % over it
    check(session.cornerRadius() == 0 && !ring->isVisible(), u"square at first: no ring"_s);
    if (dpr < 1.1)
        check(std::abs(grey(inDiagonal) - bright) <= 2, u"square: the pixel in along the diagonal is the picture's"_s);
    const struct { int radius; const char* name; } steps[] {{6, "6"}, {12, "12"}, {20, "20"}};
    for (const auto& step : steps) {
        click(button);
        check(session.cornerRadius() == step.radius && ring->isVisible(), u"click: %1 pixels, the ring shown"_s.arg(step.radius));
        // The ring's inner edge is the selection's rounded corner: its radius less its width.
        const double inner = ring->property("radius").toDouble() - QQmlProperty::read(ring, u"border.width"_s).toDouble();
        check(std::abs(inner - step.radius / dpr) < 0.01, u"%1 px: the ring's inner radius is %2 (logical %3)"_s
            .arg(step.radius).arg(inner).arg(step.radius / dpr));
        // Scaled up, the handles (7 logical px) cover the whole of a 20 pixel arc's depth: the pixels
        // are read at 100 % only; the ring's radius above holds at any scale.
        if (dpr < 1.1) {
            const int diagonal = grey(inDiagonal);
            if (step.radius == 20)
                check(std::abs(diagonal - dimmed) <= 6, u"20 px: the pixel in along the diagonal is cut (%1, as %2)"_s.arg(diagonal).arg(dimmed));
            else
                check(std::abs(diagonal - bright) <= 2, u"%1 px: the pixel in along the diagonal is still the picture's"_s.arg(step.radius));
        }
        const int along = grey(from + QPointF(step.radius / dpr + 8, 1)); // the edge, past the arc
        check(std::abs(along - bright) <= 2, u"%1 px: the edge past the arc is the picture's (%2, as %3)"_s.arg(step.radius).arg(along).arg(bright));
        ok = saveGrab(window, out.filePath(u"roundedcorners-%1.png"_s.arg(QLatin1StringView(step.name)))) && ok;
    }
    // One more click goes back to square; the right click squares it from any step.
    click(button);
    check(session.cornerRadius() == 0 && !ring->isVisible(), u"a fourth click: square again, no ring"_s);
    click(button);
    check(session.cornerRadius() == 6, u"and round again"_s);
    click(button, Qt::RightButton);
    check(session.cornerRadius() == 0 && !ring->isVisible(), u"right click: square at once"_s);
    if (dpr < 1.1)
        check(std::abs(grey(inDiagonal) - bright) <= 2, u"square again: the pixel in along the diagonal is the picture's"_s);
    // Rounding must not intercept either way to read a table.
    click(button);
    QList<CaptureSession::Action> actions;
    QObject::connect(&session, &CaptureSession::finished, &session, [&](CaptureSession::Action action) { actions.append(action); });
    auto* table = visualItem(window->contentItem(), u"captureToolbarTable"_s);
    auto* ocr = visualItem(window->contentItem(), u"captureToolbarOcr"_s);
    if (table && ocr) {
        click(table);
        click(ocr, Qt::RightButton);
    }
    check(actions == QList {CaptureSession::Action::OcrTable, CaptureSession::Action::OcrTable},
        u"table button and OCR right click both request table recognition"_s);
    session.end();
    check(session.cornerRadius() == 0, u"the next capture is square"_s);
    say(u"rounded corner checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --key-hints: the shortcut hints (CaptureKeyHints.qml) in the real overlay
// over a made-up desktop, through the overlay's own mouse routing, on the
// real clock (KeyHintPolicy): none at first, then by themselves; a press
// takes them away; with the pointer near, on its button (不再显示, 一直显示
// and ?), after a selection and a pause, with a tool, a recalled region, a
// selection over the left corner and one over both; a delayed capture;
// keyhints-*.png.
// --preview-capture-tools <dir> --code-marks: the QR codes of a selection
// marked without being asked (CodeMarks, CaptureCodeMarks.qml) in the real
// overlay over a made-up screen with one code on it: the button comes by the
// code once the selection holds still and clear of it, goes while a tool is
// on, and a click ends the capture as 二维码 with that code's text; a
// selection with no code has none. codemarks-*.png.
int runCodeMarks(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1280, 800);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    // "https://winshun.example/q" (version 2, as tests/tst_stage7.cpp's writer makes it), one row a string.
    static constexpr const char* kCode[] {
        "1111111000101000101111111", "1000001010100110001000001", "1011101000001000001011101", "1011101011101011001011101",
        "1011101001000010101011101", "1000001011011110001000001", "1111111010101010101111111", "0000000001110110100000000",
        "1111101111011001110101010", "1110110010101001110110001", "0101101110101111111010100", "0010110000001000110000000",
        "0011001111100001011111011", "1111110001001011010110011", "1001011100100110011010100", "1001110111110100100000011",
        "1001101011100011111111001", "0000000011110010100010001", "1111111010111110101010111", "1000001001011011100011000",
        "1011101010100001111111000", "1011101011000000100010011", "1011101011001110011010101", "1000001011110101111111010",
        "1111111010001010100000111"};
    const QString held = u"https://winshun.example/q"_s;
    const int module = 6; // logical px
    const QRect code(700, 250, 25 * module, 25 * module); // logical px, its modules alone
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    QImage image(pixels, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        painter.scale(dpr, dpr);
        painter.fillRect(QRect(QPoint(), logical), QColor(244, 246, 248));
        painter.setPen(QColor(37, 48, 71));
        QFont font(QGuiApplication::font().family());
        font.setPixelSize(15);
        painter.setFont(font);
        for (int line = 0; line < 8; ++line)
            painter.drawText(48, 96 + line * 40, u"第 %1 行：扫一扫右边的二维码查看详情。"_s.arg(line + 1));
        painter.fillRect(code.adjusted(-4 * module, -4 * module, 4 * module, 4 * module), Qt::white);
        for (int y = 0; y < 25; ++y) {
            for (int x = 0; x < 25; ++x) {
                if (kCode[y][x] == '1')
                    painter.fillRect(code.x() + x * module, code.y() + y * module, module, module, Qt::black);
            }
        }
    }
    screen.setImage(image);
    CaptureSession session;
    session.begin({&screen}, {});
    int finishedAs = -1;
    QString picked;
    QObject::connect(&session, &CaptureSession::finished, &session, [&](CaptureSession::Action action) {
        finishedAs = int(action);
        picked = session.takePickedCode();
    });

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    showOffScreen(window);
    settle(window);
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    const auto select = [&](QPointF from, QPointF to) {
        session.begin({&screen}, {}); // afresh
        send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 6; ++i)
            send(QEvent::MouseMove, from + (to - from) * (i / 6.0), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        settle(window);
    };
    // The buttons are a Repeater's: found through the items, not the objects' tree.
    const std::function<void(QQuickItem*, QList<QQuickItem*>&)> collect = [&](QQuickItem* item, QList<QQuickItem*>& into) {
        if (item->objectName() == u"captureCodeMark" && item->isVisible())
            into.append(item);
        for (QQuickItem* child : item->childItems())
            collect(child, into);
    };
    // The marks in view now, after the reading has had `ms` to come back.
    const auto marks = [&](int wanted, int ms) {
        QElapsedTimer waited;
        waited.start();
        QList<QQuickItem*> shown;
        do {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            shown.clear();
            collect(window->contentItem(), shown);
        } while (shown.size() != wanted && waited.elapsed() < ms);
        settle(window);
        return shown;
    };
    const auto rectOf = [](const QQuickItem* item) { return QRectF(item->mapToScene(QPointF()), item->size()); };

    select({560, 180}, {1000, 520});
    QList<QQuickItem*> found = marks(1, CodeMarks::kSettleMs + 3000);
    check(found.size() == 1 && session.codeMarks().size() == 1, u"one code marked once the selection held still (%1 buttons, %2 codes)"_s
        .arg(found.size()).arg(session.codeMarks().size()));
    if (found.size() != 1)
        return finish(window, false);
    const QRectF button = rectOf(found[0]);
    const QVariantMap mark = session.codeMarks()[0].toMap();
    check(mark.value(u"text"_s).toString() == held && mark.value(u"link"_s).toBool(), u"it holds the link"_s);
    check(QRectF(QPointF(), QSizeF(logical)).contains(button) && !button.intersects(QRectF(code))
            && button.left() >= code.right() && button.left() - code.right() <= 12 && qAbs(button.top() - code.top()) <= 6,
        u"the button is by the code's top right corner, clear of it: %1,%2 %3x%4 by %5,%6 %7x%8"_s.arg(button.x()).arg(button.y())
            .arg(button.width()).arg(button.height()).arg(code.x()).arg(code.y()).arg(code.width()).arg(code.height()));
    check(qFuzzyCompare(button.x() * dpr, std::round(button.x() * dpr)) && qFuzzyCompare(button.y() * dpr, std::round(button.y() * dpr)),
        u"on whole screen pixels"_s);
    ok = saveGrab(window, out.filePath(u"codemarks-found.png"_s)) && ok;

    session.annotation()->setTool(0);
    check(marks(0, 500).isEmpty(), u"a tool chosen: the button is out of the way"_s);
    session.annotation()->setTool(-1);
    found = marks(1, 500);
    check(found.size() == 1, u"the tool put down: it is back"_s);
    if (found.size() == 1) {
        const QPointF at = rectOf(found[0]).center();
        send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
        settle(window);
        ok = saveGrab(window, out.filePath(u"codemarks-hover.png"_s)) && ok;
        send(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
        check(finishedAs == int(CaptureSession::Action::Qr) && picked == held,
            u"a click ends the capture as 二维码 with that code (action %1)"_s.arg(finishedAs));
    }

    select({60, 420}, {560, 760});
    check(marks(1, CodeMarks::kSettleMs + 600).isEmpty() && session.codeMarks().isEmpty(), u"a selection with no code has no button"_s);
    ok = saveGrab(window, out.filePath(u"codemarks-none.png"_s)) && ok;
    say(u"code marks checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

int runKeyHints(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    if (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        QCoreApplication::installTranslator(&translator);
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1280, 800);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    const auto phys = [dpr](qreal x, qreal y) { return QPoint(qRound(x * dpr), qRound(y * dpr)); };
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    QImage image(pixels, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        painter.scale(dpr, dpr);
        QLinearGradient wallpaper(0, 0, logical.width(), logical.height());
        wallpaper.setColorAt(0, QColor(58, 96, 150));
        wallpaper.setColorAt(1, QColor(150, 186, 214));
        painter.fillRect(QRect(QPoint(), logical), wallpaper);
        const QRect window(330, 120, 640, 420);
        painter.fillRect(window, QColor(249, 249, 249));
        painter.fillRect(QRect(window.topLeft(), QSize(window.width(), 36)), QColor(238, 238, 238));
        painter.setPen(QColor(30, 30, 30));
        QFont font(QGuiApplication::font().family());
        font.setPixelSize(14);
        painter.setFont(font);
        painter.drawText(window.x() + 14, window.y() + 23, u"文档 - 记事本"_s);
        font.setPixelSize(16);
        painter.setFont(font);
        for (int line = 0; line < 9; ++line)
            painter.drawText(window.x() + 24, window.y() + 76 + line * 34,
                             u"第 %1 行：截图时屏幕左下角列出此刻能用的快捷键。"_s.arg(line + 1));
        painter.fillRect(QRect(0, logical.height() - 48, logical.width(), 48), QColor(32, 32, 32));
        for (int icon = 0; icon < 6; ++icon)
            painter.fillRect(QRect(470 + icon * 56, logical.height() - 36, 24, 24), QColor(90 + icon * 20, 140, 210));
    }
    screen.setImage(image);
    CaptureSession session;
    session.setOcrAvailable(true);
    CaptureSession::Windows windows;
    windows.tops = {QRect(phys(330, 120), phys(970, 540) - QPoint(1, 1))};
    session.begin({&screen}, windows);
    session.setHistoryAvailable(true);
    for (int i = 0; i < 3; ++i)
        session.rememberSelection(QRect(phys(400 + i * 20, 200), phys(800 + i * 20, 460) - QPoint(1, 1)));
    QList<bool> kept;
    QObject::connect(&session, &CaptureSession::keyHintsKept, &session, [&](bool on) { kept.append(on); });

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    showOffScreen(window);
    settle(window);
    auto* hints = window->findChild<QQuickItem*>(u"captureKeyHints"_s);
    auto* card = window->findChild<QQuickItem*>(u"captureKeyHintsCard"_s);
    auto* keep = window->findChild<QQuickItem*>(u"captureKeyHintsKeep"_s);
    auto* recall = window->findChild<QQuickItem*>(u"captureRecallIndex"_s);
    if (!hints || !card || !keep || !recall) { say(u"FAIL: key hint items not found"_s); return finish(window, false); }
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    const auto move = [&](QPointF at) { send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton); };
    const auto drag = [&](QPointF from, QPointF to) {
        move(from);
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 6; ++i)
            send(QEvent::MouseMove, from + (to - from) * (i / 6.0), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QKeyEvent press(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &press);
        QKeyEvent release(QEvent::KeyRelease, code, modifiers);
        QCoreApplication::sendEvent(window, &release);
        QCoreApplication::processEvents();
    };
    const auto opacity = [&] { return card->opacity(); };
    const auto rows = [&] { return session.keyHints().join(u','); };
    const auto grab = [&](QStringView name) {
        settle(window);
        ok = saveGrab(window, out.filePath(u"keyhints-"_s + name.toString() + u".png"_s)) && ok;
    };
    const auto click = [&](QQuickItem* item, Qt::MouseButton button = Qt::LeftButton) {
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        move(at);
        send(QEvent::MouseButtonPress, at, button, button);
        send(QEvent::MouseButtonRelease, at, button, Qt::NoButton);
    };

    constexpr int startMs = static_cast<int>(KeyHintPolicy::kStartMs);
    constexpr int idleMs = static_cast<int>(KeyHintPolicy::kIdleMs);

    // Rule 1: a capture begins with none; moving about leaves the wait be.
    session.begin({&screen}, windows); // afresh, now that the overlay is up
    move(QPointF(640, 330));
    check(!session.keyHintsShown() && opacity() == 0, u"none as the capture begins"_s);
    for (int i = 0; i < 4; ++i) {
        pump(startMs / 4 + 20);
        move(QPointF(640 + i * 30, 330 + i * 10));
    }
    check(session.keyHintsShown(), u"shown by themselves after %1 ms with no button pressed"_s.arg(startMs));
    move(QPointF(640, 330));
    grab(u"choosing");
    check(rows() == u"wheel,tab,wasd,size,recall,history,ocr,quit", u"choosing rows: "_s + rows());
    check(opacity() == 1 && hints->property("corner").toInt() == 0, u"shown in the bottom-left corner"_s);
    const QRectF cardRect = card->mapRectToScene(QRectF(0, 0, card->width(), card->height()));
    say(u"card %1,%2 %3x%4 logical"_s.arg(cardRect.x()).arg(cardRect.y()).arg(cardRect.width()).arg(cardRect.height()));
    { // the type of a menu at this 界面大小, as the pin's card (PinKeyLook)
        const QObject* theme = engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
        const int menuText = theme ? theme->property("menuTextSize").toInt() : 0;
        QList<QQuickItem*> words; // the Repeater's rows are the grid's items, not its QObject children
        const std::function<void(QQuickItem*)> collect = [&](QQuickItem* item) {
            if (item->objectName() == u"captureKeyHintsText")
                words.append(item);
            for (QQuickItem* child : item->childItems())
                collect(child);
        };
        collect(card);
        bool typed = theme && !words.isEmpty() && hints->property("capFont").toInt() == theme->property("menuCaptionSize").toInt()
            && hints->property("capHeight").toInt() == theme->property("keycapHeight").toInt();
        for (const QQuickItem* word : words)
            typed = typed && word->property("font").value<QFont>().pixelSize() == menuText;
        check(typed, u"the words at the menus' %1 px, the keycaps at their caption's (%2 words)"_s.arg(menuText).arg(words.size()));
    }
    key(Qt::Key_W);
    check(session.keyHintsShown(), u"a key while choosing (W) leaves them up"_s);

    move(QPointF(cardRect.right() + 20, cardRect.top() + 30));
    grab(u"pointer-near");
    check(std::abs(opacity() - 0.15) < 0.01, u"the pointer near: see-through (%1)"_s.arg(opacity()));
    move(keep->mapToScene(QPointF(keep->width() / 2, keep->height() / 2)));
    grab(u"button-hover");
    check(opacity() == 1, u"on its button: in full again"_s);

    // 不再显示: the setting off, the capture as it was; ? shows it again, 一直显示 turns it on.
    click(keep, Qt::RightButton);
    check(session.active() && !session.hasSelection() && kept.isEmpty() && session.keyHintsShown(),
          u"a right click on the button is not Esc, nor a press that hides them"_s);
    click(keep);
    check(kept == QList<bool>{false} && !session.keyHintsShown() && !session.hasSelection()
              && session.phaseName() == u"hover" && session.active(),
          u"不再显示 turned the setting off without selecting or ending the capture"_s);
    check(!screen.notice().isEmpty(), u"it says how to have them back: "_s + screen.notice());
    settle(window);
    check(opacity() == 0, u"gone after 不再显示"_s);
    move(QPointF(640, 330));
    key(Qt::Key_Question, Qt::ShiftModifier);
    check(session.keyHintsShown(), u"? (after the click: the overlay still has the keys) shows them for this capture"_s);
    grab(u"temporary");
    check(opacity() == 1, u"shown by ? with the setting off"_s);
    click(keep);
    check(kept == (QList<bool>{false, true}) && session.keyHintsEnabled() && session.keyHintsShown(),
          u"一直显示 turned the setting on and they stay"_s);
    key(Qt::Key_Slash);
    check(!session.keyHintsShown(), u"/ hides them"_s);
    key(Qt::Key_F1);
    check(session.keyHintsShown(), u"F1 shows them"_s);
    settle(window);

    // Rule 2: the left button down on the picture takes even a shown-by-hand panel away, quickly.
    // The selection it begins ends right of the middle: the toolbar under it (two rows, wider
    // than the selection) then stays clear of the left corner at every 界面大小.
    const QPointF selectFrom(560, 180), selectTo(1080, 470);
    move(selectFrom);
    send(QEvent::MouseButtonPress, selectFrom, Qt::LeftButton, Qt::LeftButton);
    check(!session.keyHintsShown(), u"a left press hides them at once"_s);
    pump(60);
    const qreal at60 = opacity();
    pump(80);
    say(u"fade out: %1 after ~60 ms, %2 after ~140 ms"_s.arg(at60).arg(opacity()));
    check(opacity() == 0, u"gone within ~140 ms of the press"_s);
    for (int i = 1; i <= 6; ++i)
        send(QEvent::MouseMove, selectFrom + (selectTo - selectFrom) * (i / 6.0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, selectTo, Qt::LeftButton, Qt::NoButton);
    move(QPointF(640, 330));
    check(session.hasSelection() && !session.keyHintsShown(), u"a selection made: none come back at once"_s);

    // Rule 3: a pause on the selection brings its rows, once; any input takes them away.
    pump(idleMs + 300);
    check(session.keyHintsShown(), u"after %1 ms without input: the selection's rows"_s.arg(idleMs));
    grab(u"selected");
    check(rows() == u"copy,save,pin,arrows,size,ocr,long", u"selected rows: "_s + rows());
    check(opacity() == 1 && hints->property("corner").toInt() == 0, u"still bottom-left with a selection in the middle"_s);
    move(QPointF(650, 335));
    check(!session.keyHintsShown(), u"a move after the pause hides them"_s);
    pump(idleMs + 300);
    check(!session.keyHintsShown(), u"and they do not come back in this capture"_s);

    // Rows of a tool (shown by F1, which a tool chosen leaves up).
    key(Qt::Key_F1);
    session.annotation()->setTool(0); // 矩形
    check(session.keyHintsShown(), u"F1's show stays as a tool is chosen"_s);
    grab(u"tool");
    check(rows() == u"shift,width,undo,delete,toolOff,hide", u"tool rows: "_s + rows());
    session.annotation()->setTool(6); // 文字 (T): no Shift
    check(rows() == u"width,undo,delete,toolOff,hide", u"text tool rows: "_s + rows());
    // A text being typed: none, and / is a character there.
    send(QEvent::MouseButtonPress, QPointF(620, 300), Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, QPointF(620, 300), Qt::LeftButton, Qt::NoButton);
    settle(window);
    check(session.annotation()->editingText() && rows().isEmpty() && opacity() == 0, u"none while a text is typed"_s);
    const bool shownBefore = session.keyHintsShown();
    check(!session.key(Qt::Key_Slash, Qt::NoModifier) && session.keyHintsShown() == shownBefore,
          u"/ while typing is not the hints' key"_s);
    key(Qt::Key_Escape); // the empty text closes
    session.annotation()->setTool(-1);

    key(Qt::Key_Escape);
    key(Qt::Key_R);
    check(!session.keyHintsShown() && recall->isVisible(), u"R: no hints by themselves, the index below"_s);
    key(Qt::Key_F1);
    grab(u"recalled");
    check(rows().endsWith(u",recalled"_s) && !recall->isVisible(), u"recalled region told in the panel, no bar below"_s);

    // Over the left corner: to the right one; over both: gone.
    key(Qt::Key_Escape);
    drag(QPointF(4, 300), QPointF(560, 790));
    key(Qt::Key_F1);
    move(QPointF(300, 500));
    grab(u"moved");
    check(hints->property("corner").toInt() == 1 && opacity() == 1, u"selection over the left corner: moved right"_s);
    key(Qt::Key_Escape);
    drag(QPointF(2, 2), QPointF(1276, 796));
    key(Qt::Key_F1);
    move(QPointF(640, 330));
    grab(u"blocked");
    check(opacity() == 0, u"selection over both corners: out of the way"_s);
    key(Qt::Key_Escape);

    // While dragging: none.
    move(QPointF(300, 250));
    send(QEvent::MouseButtonPress, QPointF(300, 250), Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, QPointF(500, 400), Qt::NoButton, Qt::LeftButton);
    settle(window);
    check(rows().isEmpty() && opacity() == 0, u"none while dragging"_s);
    send(QEvent::MouseButtonRelease, QPointF(500, 400), Qt::LeftButton, Qt::NoButton);

    // Rule 7: a capture begun by the delay's countdown shows none by itself.
    key(Qt::Key_Escape);
    session.begin({&screen}, windows);
    session.quietKeyHints();
    move(QPointF(640, 330));
    pump(startMs + 300);
    check(!session.keyHintsShown() && opacity() == 0, u"a delayed capture: none by themselves"_s);

    // Off in the settings, in a new capture: none by themselves; a recalled region still says which.
    key(Qt::Key_Escape);
    session.begin({&screen}, windows);
    session.setKeyHints(false);
    key(Qt::Key_R);
    move(QPointF(640, 330));
    pump(idleMs + 300);
    grab(u"off-recalled");
    check(opacity() == 0 && recall->isVisible(), u"off: only the recalled region's index, at the bottom"_s);

    // 选区显示三分线: four lines over the selection, gone with a tool in hand.
    const auto thirds = [&] {
        int count = 0;
        const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
            count += item->objectName() == u"captureGridLine" && item->isVisible();
            for (QQuickItem* child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        return count;
    };
    check(thirds() == 0, u"thirds: none while the option is off"_s);
    session.setGridLines(true);
    settle(window);
    grab(u"thirds");
    check(thirds() == 4, u"thirds: four lines over the selection (%1)"_s.arg(thirds()));
    key(Qt::Key_1);
    settle(window);
    check(thirds() == 0, u"thirds: hidden with a tool in hand"_s);
    key(Qt::Key_1);
    say(u"key hint checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --pick-windows: 只检测窗口 (GitHub #360) in the real overlay over a made-up
// desktop (a window with a bar of buttons and a list, a taskbar with icons),
// through the overlay's own key and mouse routing: Tab and Shift+Tab switch
// the outline between the control under the still pointer and its whole
// window, and say which (the notice, the size label's mark, the hints' row);
// held, Tab switches once; the taskbar is a window too; with a selection Tab
// is the focus chain's, to the toolbar, and after Esc the switch's again;
// 识别屏幕文字 picks the same way; pick-*.png.
int runPickWindows(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1280, 800);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    const auto phys = [dpr](const QRectF& r) {
        return QRect(QPoint(qRound(r.left() * dpr), qRound(r.top() * dpr)),
                     QPoint(qRound(r.right() * dpr) - 1, qRound(r.bottom() * dpr) - 1));
    };
    // Logical px: the window, its bar of four buttons, its list; the taskbar and its icons.
    const QRectF app(300, 110, 680, 440);
    const QRectF strip(312, 154, 656, 40);
    QList<QRectF> buttons;
    for (int i = 0; i < 4; ++i)
        buttons.append(QRectF(318 + i * 92, 159, 84, 30));
    const QRectF list(312, 206, 656, 332);
    const QRectF taskbar(0, logical.height() - 48, logical.width(), 48);
    QList<QRectF> icons;
    for (int i = 0; i < 6; ++i)
        icons.append(QRectF(462 + i * 56, logical.height() - 44, 40, 40));
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    QImage image(pixels, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(dpr, dpr);
        QLinearGradient wallpaper(0, 0, logical.width(), logical.height());
        wallpaper.setColorAt(0, QColor(58, 96, 150));
        wallpaper.setColorAt(1, QColor(150, 186, 214));
        painter.fillRect(QRect(QPoint(), logical), wallpaper);
        painter.fillRect(app, QColor(249, 249, 249));
        painter.fillRect(QRectF(app.topLeft(), QSizeF(app.width(), 36)), QColor(238, 238, 238));
        QFont font(QGuiApplication::font().family());
        font.setPixelSize(14);
        painter.setFont(font);
        painter.setPen(QColor(30, 30, 30));
        painter.drawText(QPointF(app.x() + 14, app.y() + 23), u"示例 - 文件管理"_s);
        painter.fillRect(strip, QColor(242, 242, 242));
        const QStringList names {u"新建"_s, u"复制"_s, u"粘贴"_s, u"删除"_s};
        for (int i = 0; i < buttons.size(); ++i) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(224, 224, 224));
            painter.drawRoundedRect(buttons[i], 4, 4);
            painter.setPen(QColor(30, 30, 30));
            painter.drawText(buttons[i], Qt::AlignCenter, names[i]);
        }
        font.setPixelSize(15);
        painter.setFont(font);
        for (int row = 0; row < 8; ++row)
            painter.drawText(QPointF(list.x() + 16, list.y() + 30 + row * 38),
                             u"第 %1 项：Tab 只框整个窗口，再按一次框里面的按钮和列表。"_s.arg(row + 1));
        painter.fillRect(taskbar, QColor(32, 32, 32));
        painter.setPen(Qt::NoPen);
        for (int i = 0; i < icons.size(); ++i) {
            painter.setBrush(QColor(90 + i * 20, 140, 210));
            painter.drawRoundedRect(icons[i].adjusted(8, 8, -8, -8), 4, 4);
        }
    }
    screen.setImage(image);
    CaptureSession session;
    session.setOcrAvailable(true);
    std::vector<std::vector<QRect>> children(2);
    children[0].push_back(phys(strip));
    for (const QRectF& button : buttons)
        children[0].push_back(phys(button));
    children[0].push_back(phys(list));
    for (const QRectF& icon : icons)
        children[1].push_back(phys(icon));
    CaptureSession::Windows windows;
    windows.tops = {phys(app), phys(taskbar)};
    windows.children = [children](std::size_t i) { return i < children.size() ? children[i] : std::vector<QRect> {}; };
    session.begin({&screen}, windows);
    QList<bool> told;
    QObject::connect(&session, &CaptureSession::windowsOnlyChanged, &session, [&](bool on) { told.append(on); });

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    showOffScreen(window);
    settle(window);
    // Off the screen it is never activated: the focus its activation gives it
    // (the keys item, as in a capture), for the keys sent below.
    QFocusEvent focusIn(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
    QCoreApplication::sendEvent(window, &focusIn);
    QQuickItem* const keyItem = window->activeFocusItem();
    QQuickItem* chip = visualItem(window->contentItem(), u"captureSizeLabel"_s);
    QQuickItem* mark = visualItem(window->contentItem(), u"captureSizeWindowsOnly"_s);
    QQuickItem* card = visualItem(window->contentItem(), u"captureKeyHintsCard"_s);
    QQuickItem* toolbar = visualItem(window->contentItem(), u"captureToolbar"_s);
    if (!keyItem || !chip || !mark || !card || !toolbar) {
        say(u"FAIL: the keys' item, the size label, its mark, the key hints or the toolbar not found"_s);
        return finish(window, false);
    }
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, held, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    const auto move = [&](QPointF at) { send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton); };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool repeat = false) {
        QKeyEvent press(QEvent::KeyPress, code, modifiers, QString(), repeat);
        QCoreApplication::sendEvent(window, &press);
        QKeyEvent release(QEvent::KeyRelease, code, modifiers, QString(), repeat);
        QCoreApplication::sendEvent(window, &release);
        QCoreApplication::processEvents();
    };
    const auto grab = [&](QStringView name) {
        settle(window);
        ok = saveGrab(window, out.filePath(u"pick-"_s + name.toString() + u".png"_s)) && ok;
    };
    const auto inToolbar = [&] {
        for (QQuickItem* item = window->activeFocusItem(); item; item = item->parentItem()) {
            if (item == toolbar)
                return true;
        }
        return false;
    };
    // The hints panel shows these words (a row's text).
    const std::function<bool(QQuickItem*, const QString&)> shows = [&](QQuickItem* item, const QString& words) {
        if (item->isVisible() && item->property("text").toString() == words)
            return true;
        for (QQuickItem* child : item->childItems()) {
            if (shows(child, words))
                return true;
        }
        return false;
    };
    const QString on = QCoreApplication::translate("CaptureKeyHints", "只检测窗口：开");
    const QString off = QCoreApplication::translate("CaptureKeyHints", "只检测窗口：关");
    const QPointF onButton = buttons[1].center();

    session.begin({&screen}, windows); // afresh, now that the overlay is up
    move(onButton);
    check(!session.windowsOnly() && screen.hover() == phys(buttons[1]), u"interface elements: the button under the pointer"_s);
    key(Qt::Key_F1);
    settle(window);
    const qreal chipHeight = chip->height();
    check(chip->isVisible() && !mark->isVisible(), u"the size label, no window mark"_s);
    check(session.keyHints().join(u',').startsWith(u"wheel,tab,"_s) && shows(card, off), u"the hints say: Tab "_s + off);
    grab(u"elements");

    key(Qt::Key_Tab);
    check(session.windowsOnly() && told == QList<bool> {true}, u"Tab: windows only, told once"_s);
    check(screen.hover() == phys(app), u"the whole window outlined at once, the pointer still"_s);
    check(!screen.notice().isEmpty(), u"said at the top: "_s + screen.notice());
    settle(window);
    check(mark->isVisible() && chip->height() == chipHeight,
          u"the size label marks it, as high as before (%1, %2)"_s.arg(chip->height()).arg(chipHeight));
    check(shows(card, on), u"the hints say: "_s + on);
    grab(u"windows");
    move(list.center());
    check(screen.hover() == phys(app), u"over the list in it: still the window"_s);
    key(Qt::Key_Tab, Qt::NoModifier, true);
    check(session.windowsOnly() && told.size() == 1, u"Tab held down: no more switching"_s);
    key(Qt::Key_Backtab, Qt::ShiftModifier);
    check(!session.windowsOnly() && told == (QList<bool> {true, false}) && screen.hover() == phys(list),
          u"Shift+Tab: interface elements again, the list under the pointer"_s);
    settle(window);
    check(!mark->isVisible() && shows(card, off), u"no mark; the hints say: "_s + off);

    // The taskbar is a window too.
    move(icons[2].center());
    check(screen.hover() == phys(icons[2]), u"an icon in the taskbar"_s);
    key(Qt::Key_Tab);
    check(screen.hover() == phys(taskbar), u"windows only: the whole taskbar"_s);

    // With a selection Tab is the focus chain's, to the toolbar; after Esc the switch's again.
    const QPointF from(420, 260), to(760, 480);
    move(from);
    send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    for (int i = 1; i <= 6; ++i)
        send(QEvent::MouseMove, from + (to - from) * (i / 6.0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    settle(window);
    check(session.hasSelection() && toolbar->isVisible() && window->activeFocusItem() == keyItem && !mark->isVisible()
              && screen.notice().isEmpty(),
          u"a selection: the toolbar up, the keys still the overlay's, no window mark, Tab's notice gone"_s);
    key(Qt::Key_Tab);
    const QQuickItem* focused = window->activeFocusItem();
    check(inToolbar() && session.windowsOnly() && told.size() == 3,
          u"Tab with a selection: to the toolbar (%1), nothing switched"_s.arg(focused ? focused->objectName() : QString()));
    grab(u"toolbar-focus");
    // The right button steps back (Esc would end the capture here, nothing drawn: GitHub #580).
    send(QEvent::MouseButtonPress, to, Qt::RightButton, Qt::RightButton);
    send(QEvent::MouseButtonRelease, to, Qt::RightButton, Qt::NoButton);
    settle(window);
    check(session.active() && !session.hasSelection() && window->activeFocusItem() == keyItem,
        u"the right button: the selection gone, the keys the overlay's again"_s);
    key(Qt::Key_Tab);
    check(!session.windowsOnly() && told.size() == 4, u"then Tab switches again"_s);

    // 识别屏幕文字 picks the same way; no size label there, the hints say it.
    key(Qt::Key_Escape); // the capture ends
    session.setOcrOnly(true);
    session.begin({&screen}, windows);
    move(onButton);
    check(screen.hover() == phys(buttons[1]), u"识别屏幕文字: the button"_s);
    key(Qt::Key_Tab);
    check(session.windowsOnly() && screen.hover() == phys(app) && !screen.notice().isEmpty(), u"识别屏幕文字: Tab, the whole window"_s);
    key(Qt::Key_F1);
    settle(window);
    check(!chip->isVisible() && session.keyHints().join(u',') == u"wheel,tab,wasd,quit" && shows(card, on),
          u"识别屏幕文字: no size label; the hints say: "_s + on);
    grab(u"ocr");
    session.setOcrOnly(false);
    say(u"pick windows checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --preview-capture-tools <dir> --edit-window: the editing window (EditWindow,
// 编辑 on a pin or a picture) over a plain picture, off the screen, in the
// 界面风格 asked for: its title bar, toolbar and canvas (edit-window.png).
int runEditWindow(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    const bool english = args.contains(u"--english"_s);
    if (english && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlApplicationEngine engine;
    CaptureEditor editor;
    CaptureEditor::Hooks hooks;
    hooks.window.show = [](QQuickWindow* window) { showOffScreen(window); };
    hooks.window.nativeRect = [](QQuickWindow* window) {
        const qreal dpr = window->devicePixelRatio();
        return QRect(QPoint(qRound(window->x() * dpr), qRound(window->y() * dpr)),
            QSize(qRound(window->width() * dpr), qRound(window->height() * dpr)));
    };
    editor.setHooks(std::move(hooks));
    WindowFrame frame(true); // its own title bar, as CaptureApp makes it
    QQmlComponent component(&engine, u"WinShun"_s, u"EditWindow"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(&editor)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) { say(component.errorString()); return 3; }
    frame.setWindow(window);
    editor.attach(window);
    const bool eraser = args.contains(u"--eraser"_s);
    QImage picture(720, 420, QImage::Format_RGB32);
    picture.fill(QColor(248, 249, 251));
    {
        QPainter painter(&picture);
        painter.setPen(QColor(35, 40, 45));
        QFont font = QGuiApplication::font();
        font.setPixelSize(22);
        painter.setFont(font);
        if (eraser) { // a short list to mark up
            painter.drawText(40, 58, u"周五发版清单"_s);
            int y = 128;
            for (const QString& row : {u"核对版本号和发布说明"_s, u"补拍新功能截图"_s, u"安装包和便携包各装一遍"_s,
                     u"更新插件库"_s}) {
                painter.drawRect(QRect(40, y - 17, 18, 18));
                painter.drawText(76, y, row);
                y += 64;
            }
        } else {
            painter.drawText(32, 52, u"贴图编辑 · 界面风格预览"_s);
            painter.fillRect(QRect(32, 90, 300, 180), QColor(79, 157, 255));
            painter.fillRect(QRect(360, 90, 300, 180), QColor(63, 191, 127));
        }
    }
    bool ok = editor.openImage(picture);
    if (!ok)
        say(u"edit window: the picture did not open"_s);
    if (!window->isVisible())
        showOffScreen(window);
    settle(window);
    pump(400);
    settle(window, 2);
    if (ok && args.contains(u"--hollow-arrow"_s)) {
        auto* model = editor.model();
        const auto& tools = annot::tools();
        for (qsizetype i = 0; i < tools.size(); ++i) {
            if (tools[i].kind == annot::Kind::Arrow) {
                model->setTool(int(i));
                break;
            }
        }
        settle(window, 2);
        auto* toggle = window->findChild<QQuickItem*>(u"hollowArrowButton"_s);
        ok = toggle && toggle->isVisible() && !toggle->property("checked").toBool()
            && toggle->property("words").toString() == (english ? u"Outline"_s : u"空心"_s);
        if (ok) {
            const QPointF at = toggle->mapToScene({toggle->width() / 2, toggle->height() / 2});
            ok = QRectF(0, 0, window->width(), window->height()).contains(toggle->mapRectToScene(toggle->boundingRect()));
            QMouseEvent down(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent up(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &down);
            QCoreApplication::sendEvent(window, &up);
            ok = toggle->property("checked").toBool() && ok;
            model->setPanel({{u"width"_s, 22}});
            model->pressSecond(QPoint(110, 180), {});
            model->move(QPoint(620, 180), {});
            model->release(QPoint(620, 180));
            ok = model->document().items.size() == 1 && model->document().items.first().style.hollowArrow && ok;
            settle(window, 2);
        }
        say(u"edit window hollow arrow: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    }
    // --eraser: a few marks, then the eraser in hand: its button lit on the
    // toolbar and 清除全部 in the panel (edit-window.png).
    if (ok && eraser) {
        auto* model = editor.model();
        const auto mark = [model](annot::Kind kind, QPoint from, QPoint to) {
            const auto& tools = annot::tools();
            for (qsizetype i = 0; i < tools.size(); ++i) {
                if (tools[i].kind == kind)
                    model->setTool(int(i));
            }
            model->pressSecond(from, {});
            model->move(to, {});
            model->release(to);
        };
        mark(annot::Kind::Rect, {66, 168}, {320, 214});
        mark(annot::Kind::Arrow, {540, 130}, {340, 184});
        mark(annot::Kind::Number, {430, 250}, {430, 250});
        model->setErasing(true);
        settle(window, 2);
        pump(300);
        settle(window, 2);
        auto* key = visualItem(window->contentItem(), u"captureToolbarEraser"_s); // delegates: the visual tree
        auto* all = visualItem(window->contentItem(), u"eraserClearAll"_s);
        ok = model->itemCount() == 3 && key && key->property("checked").toBool() && all && all->isVisible();
        say(u"edit window eraser: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    }
    ok = saveGrab(window, out.filePath(u"edit-window.png"_s)) && ok;
    say(u"edit window: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    editor.close();
    return finish(window, ok);
}

// --preview-capture-tools <dir> --edit-window --pin: editing a pin where it
// is (GitHub #343), off the screen: the pin grown a toolbar, the band above
// the picture (edit-pin.png), below it for a pin at the top of the screen
// (edit-pin-below.png), a pin narrower than the toolbar (edit-pin-narrow.png)
// and one at the work area's left edge (edit-pin-edge.png). Each checks
// where the editor puts the window: the canvas over the pin to the device
// pixel, the window inside the work area; and the 全部按键 list in its pin
// form (CaptureKeyList: Enter is 完成, a row for the pin's 编辑 key).
int runEditPin(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QQmlApplicationEngine engine;
    CaptureEditor editor;
    WindowFrame frame(true);
    CaptureEditor::Hooks hooks;
    hooks.window.show = [](QQuickWindow* window) { showOffScreen(window); };
    hooks.window.pinMode = [&frame](QQuickWindow*, bool pin) { frame.setFixedSize(pin); };
    hooks.window.prepareMenu = [](QWindow* menu) { menu->setProperty("_q_showWithoutActivating", true); };
    // Where the editor puts the window (physical), the window itself staying off the screen.
    QPoint placedAt(-100000, -100000);
    hooks.window.nativeRect = [&placedAt](QQuickWindow* window) {
        const qreal ratio = window->devicePixelRatio();
        return QRect(placedAt, QSize(qRound(window->width() * ratio), qRound(window->height() * ratio)));
    };
    hooks.window.moveTo = [&placedAt](QQuickWindow*, QPoint topLeft) { placedAt = topLeft; };
    editor.setHooks(std::move(hooks));
    QQmlComponent component(&engine, u"WinShun"_s, u"EditWindow"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(&editor)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) { say(component.errorString()); return 3; }
    frame.setWindow(window);
    editor.attach(window);
    const QScreen* screen = QGuiApplication::primaryScreen();
    const qreal dpr = screen->devicePixelRatio();
    const QRect avail = screen->availableGeometry();
    const QRect work(qRound(avail.x() * dpr), qRound(avail.y() * dpr), qRound(avail.width() * dpr), qRound(avail.height() * dpr));
    const auto picture = [](QSize size) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setPen(QColor(120, 128, 138)); // one image pixel round it: where the pin's picture is, exactly
        painter.drawRect(QRect(QPoint(0, 0), size - QSize(1, 1)));
        painter.setPen(QColor(35, 40, 45));
        QFont font = QGuiApplication::font();
        font.setPixelSize(20);
        painter.setFont(font);
        painter.drawText(20, 36, u"贴图上直接编辑"_s);
        const int half = size.width() / 2;
        painter.fillRect(QRect(20, 56, half - 30, size.height() - 76), QColor(79, 157, 255));
        painter.fillRect(QRect(half + 10, 56, half - 30, size.height() - 76), QColor(63, 191, 127));
        return image;
    };
    int rect = -1;
    for (qsizetype i = 0; i < annot::tools().size(); ++i) {
        if (annot::tools()[i].kind == annot::Kind::Rect)
            rect = static_cast<int>(i);
    }
    // The toolbar (AnnotateToolbar): the item with the key list's rows.
    const std::function<QQuickItem*(QQuickItem*)> toolbarIn = [&](QQuickItem* item) -> QQuickItem* {
        if (item->metaObject()->indexOfProperty("keyRows") >= 0)
            return item;
        for (QQuickItem* child : item->childItems()) {
            if (QQuickItem* found = toolbarIn(child))
                return found;
        }
        return nullptr;
    };
    bool ok = true;
    const auto shot = [&](const QString& name, const QRect& where, bool below) {
        CaptureEditor::PinTarget target;
        target.image = picture(where.size());
        target.picture = where;
        target.alive = [] { return true; };
        target.setShown = [](bool) {};
        target.replace = [](const QImage&, const QByteArray&) {};
        if (!editor.openPin(std::move(target))) {
            say(u"edit pin %1: did not open"_s.arg(name));
            ok = false;
            return;
        }
        editor.model()->setTool(rect); // the panel's row with a tool's styles
        if (!window->isVisible())
            showOffScreen(window);
        settle(window);
        pump(400);
        settle(window, 2);
        const QRectF view = editor.viewRect();
        const qreal ratio = window->devicePixelRatio();
        const bool exact = qAbs(view.width() * ratio - where.width()) < 0.5 && qAbs(view.height() * ratio - where.height()) < 0.5;
        // Over the pin to the device pixel, inside the work area (its insets may lie past it).
        const int inset = editview::pinInset(ratio);
        const QRect native(placedAt, QSize(qRound(window->width() * ratio), qRound(window->height() * ratio)));
        const bool onPin = placedAt + QPoint(qRound(view.x() * ratio), qRound(view.y() * ratio)) == where.topLeft();
        const bool inWork = work.adjusted(-inset, -inset, inset, inset).contains(native);
        const bool placed = editor.pinMode() && editor.toolbarBelow() == below && exact && onPin && inWork;
        say(u"edit pin %1: window %2x%3 logical at %10,%11 (work %12,%13 %14x%15), picture %4,%5 %6x%7, band %8%9"_s.arg(name)
                .arg(window->width()).arg(window->height()).arg(view.x()).arg(view.y()).arg(view.width()).arg(view.height())
                .arg(editor.toolbarBelow() ? u"below"_s : u"above"_s, placed ? QString() : u" (not as expected)"_s)
                .arg(native.x()).arg(native.y()).arg(work.x()).arg(work.y()).arg(work.width()).arg(work.height()));
        const QQuickItem* toolbar = toolbarIn(window->contentItem());
        QVariant rowsValue = toolbar ? toolbar->property("keyRows") : QVariant();
        if (rowsValue.metaType() == QMetaType::fromType<QJSValue>())
            rowsValue = rowsValue.value<QJSValue>().toVariant();
        const QStringList keyRows = rowsValue.toStringList();
        const bool pinKeys = keyRows.contains(u"完成：贴图换成改好的图"_s) && keyRows.contains(editor.pinEditKeyText())
            && keyRows.contains(editor.pinEditFinishes() ? u"贴图的编辑键：再按一次也是完成"_s
                                                         : u"贴图的编辑键：在这里和截图时一样选工具，完成按 Enter"_s);
        say(u"edit pin %1: key list %2 (%3 strings, the pin's 编辑 key %4)"_s.arg(name, pinKeys ? u"in its pin form"_s : u"NOT in its pin form"_s)
                .arg(keyRows.size()).arg(editor.pinEditKeyText()));
        ok = saveGrab(window, out.filePath(name + u".png"_s)) && placed && pinKeys && ok;
        editor.close();
    };
    shot(u"edit-pin"_s, QRect(work.left() + work.width() / 4, work.top() + work.height() / 3, 1200, 560), false);
    shot(u"edit-pin-below"_s, QRect(work.left() + work.width() / 4, work.top() + 8, 900, 420), true);
    shot(u"edit-pin-narrow"_s, QRect(work.left() + work.width() / 4, work.top() + work.height() / 3, 300, 200), false);
    shot(u"edit-pin-edge"_s, QRect(work.left() + 8, work.top() + work.height() / 3, 300, 200), false);
    say(u"edit pin: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --preview-capture-tools <dir> --pin-keys: a pin's key card (GitHub #343,
// PinKeyCard) in the 界面风格 asked for, with the default keys and text
// recognition there, over a plain desktop (pin-keys.png): the very pixels
// its layered window shows, shadow and all.
int runPinKeys(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlEngine engine;
    const QObject* theme = engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
    if (!theme) { say(u"pin keys: no Theme"_s); return 3; }
    const bool dark = args.contains(u"--dark"_s);
    const PinKeyCard::Look look = pinKeyCardLook(theme, dark, true);
    const double dpr = valueAfter(args, u"--scale", u"1"_s).toDouble();
    const std::vector<PinKeyRow> rows = pinKeyRows(CaptureKeys(), true, false, false);
    const QImage card = PinKeyCard::picture(rows, dpr, look);
    const int margin = qRound(16 * dpr) - PinKeyCard::shadowMargin(dpr);
    QImage desktop(card.width() + 2 * margin + qRound(80 * dpr), card.height() + 2 * margin + qRound(40 * dpr), QImage::Format_RGB32);
    desktop.fill(dark ? QColor(0x1F, 0x23, 0x2A) : QColor(0xDD, 0xE5, 0xEE));
    {
        QPainter painter(&desktop);
        painter.drawImage(margin, desktop.height() - margin - card.height(), card);
    }
    const QSize size = PinKeyCard::cardSize(rows, dpr, look);
    say(u"pin keys: %1 rows, card %2x%3 device px at %4, words %5 px, keycaps %6 px in %7 px"_s.arg(rows.size())
            .arg(size.width()).arg(size.height()).arg(dpr).arg(look.textSize).arg(look.captionSize).arg(look.keyHeight));
    // The capture's card's type at this 界面大小 (CaptureKeyHints.qml reads the same).
    const bool typed = look.textSize == theme->property("menuTextSize").toInt()
        && look.captionSize == theme->property("menuCaptionSize").toInt() && look.keyHeight == theme->property("keycapHeight").toInt();
    if (!typed)
        say(u"FAIL: pin keys: the card's type is not the menus' at this 界面大小"_s);
    const bool ok = desktop.save(out.filePath(u"pin-keys.png"_s)) && typed;
    say(u"pin keys: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return ok ? 0 : 1;
}

// GitHub #409, with the real mouse (SetCursorPos, SendInput) over the real
// overlays at the monitors' own scales: a selection drawn from one monitor
// onto another is over both and is taken from their pictures together, black
// where neither is; a rectangle drawn over the seam is on both halves; the
// wheel past the screen picks every monitor. A full-screen picture of known
// colours on each monitor first, so that none of the user's windows is in
// what is frozen; the copies go to this process only, not the clipboard. The
// mouse pointer is put back where it was.
int runSpan(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.size() < 2) {
        say(u"FAIL: two monitors are needed"_s);
        return 5;
    }
    std::ranges::sort(screens, [](QScreen* a, QScreen* b) { return a->geometry().x() < b->geometry().x(); });
    QQmlApplicationEngine engine;
    QQmlComponent fixtureComponent(&engine);
    fixtureComponent.setData(R"(
        import QtQuick
        Window {
            property string words
            flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
            Text { x: 60; y: 60; text: parent.Window.window ? words : ""; color: "#253047"; font.pixelSize: 28 }
        }
    )", QUrl(u"qrc:/span-fixture.qml"_s));
    const QColor fills[] {QColor(0xD8, 0xE4, 0xF8), QColor(0xF8, 0xE8, 0xD0), QColor(0xD8, 0xF0, 0xD8)};
    std::vector<std::unique_ptr<QQuickWindow>> fixtures;
    for (qsizetype i = 0; i < screens.size(); ++i) {
        auto* window = qobject_cast<QQuickWindow*>(fixtureComponent.create());
        if (!window) {
            say(fixtureComponent.errorString());
            return 3;
        }
        window->setColor(fills[i % 3]);
        window->setProperty("words", u"跨屏截图验证 / GitHub #409 · %1"_s.arg(screens[i]->name()));
        window->setScreen(screens[i]);
        window->setGeometry(screens[i]->geometry());
        window->showFullScreen();
        fixtures.emplace_back(window);
    }
    pump(600);
    QImage copied;
    int copies = 0;
    Capture::Callbacks callbacks;
    callbacks.copy = [&](const QImage& image, const QByteArray&, const QString&, const Capture::Callbacks::Read&) {
        copied = image;
        ++copies;
    };
    Capture capture(&engine, std::move(callbacks));
    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    const auto waitFor = [&](const std::function<bool()>& ready, int ms = 8000) {
        QElapsedTimer clock;
        clock.start();
        while (!ready() && clock.elapsed() < ms)
            pump(20);
        return ready();
    };
    struct Shown {
        QQuickWindow* window = nullptr;
        CaptureScreen* model = nullptr;
    };
    const auto shownOverlays = [] {
        std::vector<Shown> list;
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* model = window->property("screenModel").value<CaptureScreen*>();
            if (model && model->hasImage() && window->isVisible())
                list.push_back({qobject_cast<QQuickWindow*>(window), model});
        }
        std::ranges::sort(list, [](const Shown& a, const Shown& b) { return a.model->rect().x() < b.model->rect().x(); });
        return list;
    };
    CaptureSession* session = nullptr;
    std::vector<Shown> overlays;
    const auto begin = [&] {
        capture.trigger();
        const bool up = waitFor([&] {
            overlays = shownOverlays();
            session = overlays.empty() ? nullptr : overlays.front().window->property("session").value<CaptureSession*>();
            return overlays.size() == std::size_t(screens.size()) && session && session->active();
        });
        pump(400); // uncloaked once drawn
        return up;
    };
    POINT before {};
    ::GetCursorPos(&before);
    const auto moveTo = [](QPoint physical) {
        ::SetCursorPos(physical.x(), physical.y());
        pump(25);
    };
    const auto send = [](DWORD flags, int data = 0) {
        INPUT input {};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = flags;
        input.mi.mouseData = static_cast<DWORD>(data);
        ::SendInput(1, &input, sizeof input);
        pump(80);
    };
    // Keys to the overlay, not the system: were it not in front, they would
    // reach the user's own window.
    const auto key = [&](int code) {
        QQuickWindow* target = overlays.front().window;
        for (const Shown& o : overlays)
            if (o.window->isActive())
                target = o.window;
        QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier);
        QCoreApplication::sendEvent(target, &press);
        QKeyEvent release(QEvent::KeyRelease, code, Qt::NoModifier);
        QCoreApplication::sendEvent(target, &release);
        pump(120);
    };
    const auto drag = [&](QPoint from, QPoint to) {
        moveTo(from);
        send(MOUSEEVENTF_LEFTDOWN);
        for (int i = 1; i <= 16; ++i)
            moveTo(from + (to - from) * i / 16);
        send(MOUSEEVENTF_LEFTUP);
    };
    const auto closeTo = [](QRgb a, QColor b, int tolerance = 4) {
        return std::abs(qRed(a) - b.red()) <= tolerance && std::abs(qGreen(a) - b.green()) <= tolerance
            && std::abs(qBlue(a) - b.blue()) <= tolerance;
    };
    const auto rgb = [](QRgb c) { return u"#%1"_s.arg(c & 0xFFFFFF, 6, 16, QLatin1Char('0')); };

    // 1. Drawn from the left monitor onto the right one, low enough to reach
    // below the shorter of the two.
    if (!begin()) {
        check(false, u"the overlays came up on every monitor"_s);
        return 4;
    }
    const QRect left = overlays.front().model->rect();
    const QRect right = overlays[1].model->rect();
    say(u"monitors (physical): %1,%2 %3x%4 at %5 · %6,%7 %8x%9 at %10"_s.arg(left.x()).arg(left.y()).arg(left.width())
            .arg(left.height()).arg(overlays.front().model->dpr()).arg(right.x()).arg(right.y()).arg(right.width())
            .arg(right.height()).arg(overlays[1].model->dpr()));
    // The end on the taller monitor below the shorter one's bottom.
    const bool leftTaller = left.bottom() >= right.bottom();
    const QRect shorter = leftTaller ? right : left;
    const bool gapBelow = left.bottom() != right.bottom();
    const int midY = shorter.bottom() - 380;
    const int lowY = gapBelow ? shorter.bottom() + (std::max(left.bottom(), right.bottom()) - shorter.bottom()) / 2 : midY + 300;
    const QPoint from(left.right() - 299, leftTaller ? lowY : midY);
    const QPoint to(right.left() + 300, leftTaller ? midY : lowY);
    drag(from, to);
    const QRect expected = QRect(QPoint(std::min(from.x(), to.x()), std::min(from.y(), to.y())),
        QPoint(std::max(from.x(), to.x()), std::max(from.y(), to.y())));
    const QRect selected = session->virtualRect(session->selectionScreen(), session->selectionRect());
    check(session->selectionScreen() == CaptureSession::kDesktop && selected == expected,
        u"a real drag over the seam selects both monitors' pixels: %1,%2 %3x%4 (expected %5,%6 %7x%8)"_s.arg(selected.x())
            .arg(selected.y()).arg(selected.width()).arg(selected.height()).arg(expected.x()).arg(expected.y())
            .arg(expected.width()).arg(expected.height()));
    int homes = 0;
    int toolbars = 0;
    for (const Shown& o : overlays) {
        homes += o.model->home() ? 1 : 0;
        const auto* bar = o.window->findChild<QQuickItem*>(u"captureToolbar"_s);
        toolbars += bar && bar->isVisible() ? 1 : 0;
        check(!o.model->selection().isEmpty(), u"the selection shows on %1"_s.arg(o.window->screen()->name()));
    }
    check(homes == 1 && toolbars == 1, u"one toolbar, on one monitor (%1, %2)"_s.arg(homes).arg(toolbars));
    for (const Shown& o : overlays) {
        const auto* bar = o.window->findChild<QQuickItem*>(u"captureToolbarBar"_s);
        const auto* size = o.window->findChild<QQuickItem*>(u"captureSizeBox"_s);
        if (!o.model->home() || !bar || !size)
            continue;
        const QRectF b = bar->mapRectToScene(QRectF(0, 0, bar->width(), bar->height()));
        const QRectF s = size->mapRectToScene(QRectF(0, 0, size->width(), size->height()));
        check(size->isVisible() && !b.intersects(s), u"the size (%1,%2) is clear of the toolbar (%3,%4 %5x%6)"_s.arg(s.x())
            .arg(s.y()).arg(b.x()).arg(b.y()).arg(b.width()).arg(b.height()));
    }
    for (std::size_t i = 0; i < overlays.size(); ++i)
        saveGrab(overlays[i].window, out.filePath(u"span-%1.png"_s.arg(i)));
    key(Qt::Key_Return);
    check(waitFor([&] { return !capture.busy() && copies == 1; }), u"Enter took the picture"_s);
    if (copies == 1) {
        copied.save(out.filePath(u"span-copied.png"_s));
        const QPoint l = QPoint(left.right() - 4, midY + 4) - expected.topLeft();
        const QPoint r = QPoint(right.left() + 4, midY + 4) - expected.topLeft();
        check(copied.size() == expected.size() && closeTo(copied.pixel(l), fills[0]) && closeTo(copied.pixel(r), fills[1]),
            u"the picture is both monitors' pixels either side of the seam (%1 | %2)"_s.arg(rgb(copied.pixel(l)), rgb(copied.pixel(r))));
        if (gapBelow) {
            const QPoint g = QPoint(shorter == right ? right.left() + 4 : left.right() - 4, shorter.bottom() + 8) - expected.topLeft();
            check(closeTo(copied.pixel(g), Qt::black, 0), u"black below the shorter monitor (%1)"_s.arg(rgb(copied.pixel(g))));
        }
    }

    // 2. A rectangle drawn over the seam: on both halves of the picture.
    if (!begin()) {
        check(false, u"the overlays came up again"_s);
        return 4;
    }
    const int top = std::max(left.top(), right.top()) + 200;
    drag(QPoint(left.right() - 400, top), QPoint(right.left() + 400, top + 400));
    check(session->selectionScreen() == CaptureSession::kDesktop, u"the second selection is over both"_s);
    key(Qt::Key_1); // the rectangle tool
    const QPoint boxFrom(left.right() - 200, top + 100);
    const QPoint boxTo(right.left() + 200, top + 300);
    drag(boxFrom, boxTo);
    key(Qt::Key_1);
    check(session->hasAnnotations() && session->annotationScreen() == CaptureSession::kDesktop,
        u"the rectangle is on the picture of both monitors"_s);
    for (std::size_t i = 0; i < overlays.size(); ++i)
        saveGrab(overlays[i].window, out.filePath(u"span-annotated-%1.png"_s.arg(i)));
    key(Qt::Key_Return);
    check(waitFor([&] { return !capture.busy() && copies == 2; }), u"Enter took the annotated picture"_s);
    if (copies == 2) {
        copied.save(out.filePath(u"span-annotated-copied.png"_s));
        const QPoint origin(left.right() - 400, top);
        const auto inked = [&](int x) {
            for (int dy = -3; dy <= 3; ++dy) {
                const QPoint at = QPoint(x, boxFrom.y() + dy) - origin;
                const QColor fill = x <= left.right() ? fills[0] : fills[1];
                if (QRect(QPoint(), copied.size()).contains(at) && !closeTo(copied.pixel(at), fill, 40))
                    return true;
            }
            return false;
        };
        check(inked(left.right() - 60) && inked(right.left() + 60), u"its top edge is in the picture on both monitors"_s);
    }

    // 3. The wheel past the whole screen: every monitor, as one picture.
    if (!begin()) {
        check(false, u"the overlays came up a third time"_s);
        return 4;
    }
    moveTo(right.center());
    moveTo(right.center() + QPoint(3, 3));
    for (int i = 0; i < 4; ++i)
        send(MOUSEEVENTF_WHEEL, WHEEL_DELTA);
    const QRect all = left.united(right);
    check(overlays.front().model->hover().size() == all.size() && overlays[1].model->hover().size() == all.size(),
        u"the wheel out past the screen outlines every monitor"_s);
    saveGrab(overlays[1].window, out.filePath(u"span-all.png"_s));
    send(MOUSEEVENTF_LEFTDOWN);
    send(MOUSEEVENTF_LEFTUP);
    check(session->selectionScreen() == CaptureSession::kDesktop && session->selectionRect() == QRect(QPoint(), all.size()),
        u"a click picks them all"_s);
    key(Qt::Key_Return);
    check(waitFor([&] { return !capture.busy() && copies == 3; }) && copied.size() == all.size(),
        u"Enter took all of them: %1x%2"_s.arg(copied.width()).arg(copied.height()));

    ::SetCursorPos(before.x, before.y);
    for (auto& fixture : fixtures)
        fixture->hide();
    pump(200);
    say(u"%1 · %2 warning(s)"_s.arg(ok ? u"all passed"_s : u"FAILED"_s).arg(g_warnings));
    return ok ? std::min(g_warnings, 100) : 1;
}

// --elements "x,y;x,y…": one real capture of the screens as they are, the
// pointer taken to each point (physical pixels of the virtual desktop) and
// what is framed there printed, the innermost first and then each level the
// wheel gives, with a picture of the overlay (elements-<n>.png). Nothing is
// copied or saved. For looking at what is found in a real program's window.
int runElements(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    Capture capture(&engine, {});
    capture.trigger();
    pump(1500);
    const QStringList points = valueAfter(args, u"--elements").split(u';', Qt::SkipEmptyParts);
    CaptureSession* session = nullptr;
    int found = 0;
    for (qsizetype n = 0; n < points.size(); ++n) {
        const QPoint point(points[n].section(u',', 0, 0).toInt(), points[n].section(u',', 1, 1).toInt());
        QQuickWindow* overlay = nullptr;
        CaptureScreen* screen = nullptr;
        for (QWindow* window : QGuiApplication::topLevelWindows()) {
            auto* model = window->property("screenModel").value<CaptureScreen*>();
            if (model && model->rect().contains(point)) {
                overlay = qobject_cast<QQuickWindow*>(window);
                screen = model;
                session = window->property("session").value<CaptureSession*>();
            }
        }
        if (!overlay || !session || !session->active()) {
            say(u"no capture overlay at %1"_s.arg(points[n]));
            return 3;
        }
        const QPoint at = point - screen->origin();
        session->pointerMove(screen->index(), at);
        pump(600); // UI Automation answers, the picture is read
        session->pointerMove(screen->index(), at);
        pump(100);
        saveGrab(overlay, out.filePath(u"elements-%1.png"_s.arg(n + 1)));
        QStringList levels;
        for (QRect last; session->hoverRect() != last; session->wheel(screen->index(), at, 1)) {
            last = session->hoverRect();
            const QRect r = last.translated(screen->origin());
            levels.append(u"[%1,%2 %3x%4]"_s.arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()));
        }
        say(u"at %1: %2"_s.arg(points[n], levels.join(u' ')));
        session->wheel(screen->index(), at, -static_cast<int>(levels.size())); // the wheel's level would stay
        found += levels.size() > 1; // something inside the screen
    }
    if (session)
        session->keyPressed(Qt::Key_Escape, Qt::NoModifier);
    pump(500);
    return found == points.size() && found > 0 ? 0 : 1;
}

int runCaptureTools(const QStringList& args)
{
    if (args.contains(u"--elements"_s))
        return runElements(args);
    if (args.contains(u"--span"_s))
        return runSpan(args);
    if (args.contains(u"--edit-window"_s) && args.contains(u"--pin"_s))
        return runEditPin(args);
    if (args.contains(u"--pin-keys"_s))
        return runPinKeys(args);
    if (args.contains(u"--edit-window"_s))
        return runEditWindow(args);
    if (args.contains(u"--key-hints"_s))
        return runKeyHints(args);
    if (args.contains(u"--whole"_s))
        return runWhole(args);
    if (args.contains(u"--code-marks"_s))
        return runCodeMarks(args);
    if (args.contains(u"--pick-windows"_s))
        return runPickWindows(args);
    if (args.contains(u"--save-options"_s))
        return runCaptureSave(args) + g_warnings;
    if (args.contains(u"--overlay-pixels"_s))
        return runOverlayPixels(args) + g_warnings;
    if (args.contains(u"--overlay-memory"_s))
        return runOverlayMemory(args) + g_warnings;
    if (args.contains(u"--line"_s))
        return runLine(args) + g_warnings;
    if (args.contains(u"--task-view"_s))
        return runTaskView(args) + g_warnings;
    if (args.contains(u"--start-search"_s))
        return runStartSearch(args) + g_warnings;
    if (args.contains(u"--selection-keys"_s))
        return runSelectionKeys(args);
    if (args.contains(u"--selection-size"_s))
        return runSelectionSize(args);
    if (args.contains(u"--size-label"_s))
        return runSizeLabel(args);
    if (args.contains(u"--rounded-corners"_s))
        return runRoundedCorners(args);
    if (args.contains(u"--toolbar-drag"_s) || args.contains(u"--brush"_s) || args.contains(u"--brush-performance"_s)
        || args.contains(u"--arrow-performance"_s))
        return runToolbarDrag(args);
    using namespace capture;
    using namespace capture::annot;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QImage base(900, 400, QImage::Format_RGB32);
    base.fill(Qt::white);
    const bool redactionPanel = args.contains(u"--redaction-panel"_s);
    if (redactionPanel) {
        // Neighbours from #667: a white label on the left and a green button
        // immediately below. Neither should propagate into the redaction.
        const bool dark = args.contains(u"--dark"_s);
        base.fill(dark ? qRgb(20, 25, 32) : qRgb(250, 250, 250));
        QPainter painter(&base);
        painter.setRenderHint(QPainter::Antialiasing);
        QFont font = QGuiApplication::font();
        font.setPixelSize(22);
        painter.setFont(font);
        painter.setPen(dark ? Qt::white : Qt::black);
        painter.drawText(48, 54, u"收件信息"_s);
        font.setPixelSize(18);
        painter.setFont(font);
        painter.drawText(48, 124, u"姓名"_s);
        painter.drawText(48, 186, u"联系方式"_s);
        painter.drawText(48, 248, u"备注"_s);
        painter.drawText(150, 124, u"王小明"_s);
        painter.drawText(150, 186, u"138 0000 1234"_s);
        painter.drawText(150, 248, u"周四下午送到前台"_s);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(34, 128, 66));
        const QRect send(630, 295, 160, 46);
        painter.drawRoundedRect(send, 7, 7);
        painter.setPen(Qt::white);
        painter.drawText(send, Qt::AlignCenter, u"发送"_s);
    } else {
        QPainter painter(&base);
        painter.setPen(QColor(35, 40, 45));
        QFont font = QGuiApplication::font();
        font.setPixelSize(24);
        painter.setFont(font);
        painter.drawText(40, 48, u"截图标注 · 连续折线、贝塞尔曲线与荧光笔"_s);
        font.setPixelSize(18);
        painter.setFont(font);
        painter.drawText(40, 98, u"矩形荧光笔覆盖一行文字，黑色正文仍然清晰可读。"_s);
    }
    AnnotationModel model;
    model.begin(base, 1, StyleMemory{});
    model.setSelection(base.rect());
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(u"previewAnnotation"_s, &model);
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import WinShun
        Window {
            id: window
            width: 940; height: 530
            color: Theme.background
            Item {
                x: 20; y: 20; width: 900; height: 400
                AnnotationCanvas { anchors.fill: parent; model: previewAnnotation; sparse: false }
                AnnotateObjects { anchors.fill: parent; annot: previewAnnotation; keyTarget: parent }
            }
            AnnotateStylePanel { x: 20; y: 450; annot: previewAnnotation; dpr: window.screen.devicePixelRatio }
        }
    )", QUrl(u"qrc:/capture-tools-preview.qml"_s));
    auto* window = qobject_cast<QQuickWindow*>(component.create());
    if (!window) {
        say(component.errorString());
        return 3;
    }
    showOffScreen(window);
    const auto tool = [&](Kind kind) {
        for (qsizetype i = 0; i < tools().size(); ++i) {
            if (tools()[i].kind == kind)
                model.setTool(int(i));
        }
    };
    const auto press = [&](QPoint point) {
        if (!model.pressFirst(point, {}))
            model.pressSecond(point, {});
    };
    const auto drag = [&](QPoint from, QPoint to) {
        press(from);
        model.move(to, {});
        model.release(to);
    };
    bool saved = true;
    const auto grab = [&](QStringView name) {
        settle(window);
        pump(150);
        saved = saveGrab(window, out.filePath(name.toString() + u".png"_s)) && saved;
    };
    if (redactionPanel) {
        tool(Kind::Redact);
        model.setPanel({{u"shape"_s, u"brush"_s}});
        grab(u"redact-brush");
        model.setPanel({{u"shape"_s, u"box"_s}});
        drag({120, 78}, {790, 295});
        grab(u"redact-mosaic");
        auto* slider = window->findChild<QQuickItem*>(u"redactionStrength"_s);
        if (!slider || !slider->isVisible())
            return finish(window, false);
        const auto send = [&](QEvent::Type type, double fraction) {
            const QPointF at = slider->mapToScene({fraction * slider->width(), slider->height() / 2});
            QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &event);
        };
        send(QEvent::MouseButtonPress, 0.2);
        send(QEvent::MouseMove, 0.75);
        send(QEvent::MouseButtonRelease, 0.75);
        const auto value = [&] { return model.panel().value(u"cell"_s).toInt(); };
        const int dragged = value();
        const QPointF at = slider->mapToScene(slider->boundingRect().center());
        QWheelEvent wheel(at, window->mapToGlobal(at.toPoint()), {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        const int stepped = value();
        model.setPanel({{u"mode"_s, u"blur"_s}});
        grab(u"redact-blur");
        const bool independent = value() == 12 && slider->property("value").toInt() == 12;
        model.setPanel({{u"mode"_s, u"solid"_s}});
        const bool hidden = !slider->isVisible();
        model.setPanel({{u"mode"_s, u"mosaic"_s}});
        const bool ok = dragged > 40 && stepped == dragged + 1 && independent && hidden && value() == stepped;
        say(u"redaction slider: %1 (drag %2, wheel %3, restored %4)"_s.arg(ok ? u"ok"_s : u"FAIL"_s).arg(dragged).arg(stepped).arg(value()));
        return finish(window, saved && ok);
    }
    // A rectangle just drawn is selected: its outline and handles are over
    // it, the picture inside still to be seen (GitHub #498: a black block).
    tool(Kind::Rect);
    drag({520, 30}, {700, 110});
    grab(u"rect-selected");
    {
        const QImage shot = window->grabWindow();
        const qreal dpr = shot.devicePixelRatio();
        const QColor inside = shot.pixelColor(qRound((20 + 610) * dpr), qRound((20 + 70) * dpr));
        const bool clear = inside.red() > 240 && inside.green() > 240 && inside.blue() > 240;
        say(u"selected rectangle: the picture inside it is %1 (%2), selection %3"_s.arg(clear ? u"shown"_s : u"COVERED"_s,
            inside.name()).arg(model.selection().size()));
        saved = saved && clear && !model.selection().isEmpty();
    }
    tool(Kind::Arrow);
    model.setPanel({{u"lineMode"_s, u"bezier"_s}});
    drag({410, 180}, {760, 180});
    grab(u"bezier");
    tool(Kind::Line);
    model.setPanel({{u"lineMode"_s, u"polyline"_s}});
    for (QPoint p : {QPoint(60, 200), QPoint(200, 200), QPoint(200, 300), QPoint(300, 300)}) {
        press(p);
        model.release(p);
    }
    model.finishPath();
    grab(u"polyline");
    // The arrow's 折线: round a corner, the head on the last point; filled and hollow.
    tool(Kind::Arrow);
    for (const bool hollow : {false, true}) {
        model.escape(false); // nothing selected: the panel sets the next arrow, not the last one
        model.setPanel({{u"lineMode"_s, u"polyline"_s}, {u"hollowArrow"_s, hollow}});
        const QPoint by(0, hollow ? 40 : 0);
        for (QPoint p : {QPoint(420, 250), QPoint(560, 250), QPoint(560, 300), QPoint(740, 300)}) {
            press(p + by);
            model.release(p + by);
        }
        model.finishPath();
    }
    grab(u"arrow-polyline");
    {
        const annot::Item& bent = model.document().items.last();
        const annot::Item& filled = model.document().items[model.document().items.size() - 2];
        const bool ok = bent.kind == Kind::Arrow && annot::isPolylineArrow(bent) && bent.points.size() == 4 && bent.style.hollowArrow
            && annot::isPolylineArrow(filled) && !filled.style.hollowArrow;
        say(u"polyline arrow: %1 (%2 points)"_s.arg(ok ? u"ok"_s : u"FAIL"_s).arg(bent.points.size()));
        saved = saved && ok;
    }
    model.setPanel({{u"lineMode"_s, u"straight"_s}, {u"hollowArrow"_s, false}});
    // The line's 尺寸线: a bar across each end, level, upright and slanted.
    model.escape(false);
    tool(Kind::Line);
    model.setPanel({{u"lineMode"_s, u"straight"_s}, {u"endBars"_s, true}});
    drag({40, 370}, {300, 370});
    drag({350, 200}, {350, 380});
    drag({800, 150}, {870, 330});
    grab(u"dimension-line");
    {
        const annot::Item& measure = model.document().items.last();
        const bool ok = measure.kind == Kind::Line && annot::endBars(measure, model.document().dpr).size() == 2;
        say(u"dimension line: %1"_s.arg(ok ? u"ok"_s : u"FAIL"_s));
        saved = saved && ok;
    }
    model.escape(false);
    model.setPanel({{u"endBars"_s, false}});
    tool(Kind::Marker);
    model.setPanel({{u"markerMode"_s, u"rectangle"_s}, {u"color"_s, u"#FFFF00"_s}});
    drag({36, 75}, {755, 108});
    grab(u"marker-rectangle");
    model.escape(false); // nothing selected: the panel sets the next rectangle
    model.setPanel({{u"cornerRadius"_s, 12}});
    drag({36, 130}, {420, 180});
    grab(u"marker-rounded");
    model.escape(false);
    model.setPanel({{u"cornerRadius"_s, 0}});
    model.setPanel({{u"markerMode"_s, u"line"_s}});
    drag({410, 330}, {760, 330});
    grab(u"marker-line");
    tool(Kind::Spotlight);
    model.setPanel({{u"spotlightShape"_s, u"rect"_s}, {u"spotlightOpacity"_s, 60}});
    drag({40, 120}, {320, 340});
    drag({400, 150}, {770, 355});
    model.setPanel({{u"spotlightShape"_s, u"ellipse"_s}});
    grab(u"spotlight");
    // 任意: an outline drawn by hand lights what it goes round; and a number that points at something (Shift).
    model.setPanel({{u"spotlightShape"_s, u"freehand"_s}});
    press({430, 30});
    for (QPoint p : {QPoint(520, 18), QPoint(640, 40), QPoint(700, 90), QPoint(650, 130), QPoint(560, 110), QPoint(470, 125), QPoint(420, 80)})
        model.move(p, {});
    model.release({420, 80});
    {
        const annot::Item& lasso = model.document().items[annot::spotlightEnd(model.document()) - 1];
        const bool ok = annot::isLasso(lasso) && annot::lassoPath(lasso).contains(QPointF(560, 70));
        say(u"freehand spotlight: %1 (%2 points)"_s.arg(ok ? u"ok"_s : u"FAIL"_s).arg(lasso.points.size()));
        saved = saved && ok;
    }
    tool(Kind::Number);
    press({120, 60});
    model.move({160, 80}, Qt::ShiftModifier);
    model.move({230, 150}, Qt::ShiftModifier);
    model.release({230, 150});
    model.commitPending();
    {
        const annot::Item& number = model.document().items.last();
        const bool ok = number.kind == Kind::Number && number.points.size() == 2;
        say(u"pointing number: %1"_s.arg(ok ? u"ok"_s : u"FAIL"_s));
        saved = saved && ok;
    }
    grab(u"spotlight-freehand");
    return finish(window, saved);
}

// A real Capture -> selection -> Recorder -> WGC -> MP4 run, without an
// App, global hotkeys, index service, clipboard or the user's settings.
int runRecording(const QStringList& args)
{
    using namespace capture;
    QLocale::setDefault(args.contains(u"--english"_s) ? QLocale(QLocale::English, QLocale::UnitedStates)
                                                   : QLocale(QLocale::Chinese, QLocale::China));
    const QDir out(valueAfter(args, kRecordingFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlApplicationEngine engine;
    QQmlComponent fixtureComponent(&engine);
    fixtureComponent.setData(R"(
        import QtQuick
        import WinShun
        Window {
            width: 800; height: 460; x: 80; y: 80
            title: "WinShun recording test"
            flags: Qt.Window | Qt.WindowStaysOnTopHint
            color: "#f8f9fb"
            Column {
                x: 24; y: 20; spacing: 14
                Repeater {
                    model: 12
                    Text {
                        required property int index
                        text: "区域录屏测试 · 中文小字 ABC 0123456789 · C++20 / MP4"
                        color: "#1c212a"; font.pixelSize: 15
                    }
                }
            }
            Rectangle {
                width: 64; height: 28; y: 220; color: "#286ec8"
                SequentialAnimation on x {
                    loops: Animation.Infinite
                    NumberAnimation { from: 20; to: 710; duration: 2500 }
                    NumberAnimation { from: 710; to: 20; duration: 2500 }
                }
            }
        }
    )", QUrl(u"qrc:/recording-fixture.qml"_s));
    std::unique_ptr<QQuickWindow> fixture(qobject_cast<QQuickWindow*>(fixtureComponent.create()));
    if (!fixture) { say(fixtureComponent.errorString()); return 3; }
    const int screenIndex = valueAfter(args, u"--screen-index", u"0"_s).toInt();
    const auto screens = QGuiApplication::screens();
    if (screenIndex < 0 || screenIndex >= screens.size()) { say(u"recording test screen is unavailable"_s); return 3; }
    fixture->setScreen(screens[screenIndex]);
    fixture->setPosition(screens[screenIndex]->geometry().topLeft() + QPoint(80, 80));
    const bool fullScreenRecording = args.contains(u"--full-screen"_s);
    // A full-screen recording must contain only this test's generated content.
    if (fullScreenRecording) {
        fixture->setFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        fixture->showFullScreen();
    } else fixture->show();
    settle(fixture.get());
    const HWND hwnd = reinterpret_cast<HWND>(fixture->winId());
    RECT client {};
    ::GetClientRect(hwnd, &client);
    POINT at {0, 0};
    ::ClientToScreen(hwnd, &at);
    const QRect fixtureRegion(at.x, at.y, client.right, client.bottom);
    const QRect region = fullScreenRecording
        ? QRect(fixtureRegion.topLeft() + QPoint(40, 40), QSize(std::min(800, int(client.right) - 80), std::min(460, int(client.bottom) - 80)))
        : fixtureRegion;
    const auto quality = args.contains(u"--small-file"_s) ? Recorder::SmallFile
        : args.contains(u"--high-quality"_s) ? Recorder::HighQuality
        : args.contains(u"--ultra-quality"_s) ? Recorder::UltraQuality : Recorder::Standard;
    Recorder::Preferences preferences {out.absolutePath(), args.contains(u"--system-audio"_s), false, quality,
        !args.contains(u"--no-cursor"_s), !args.contains(u"--no-countdown"_s), args.contains(u"--clicks"_s)};
    preferences.frameRate = valueAfter(args, u"--fps", u"30"_s).toInt();
    preferences.cursorTrail = args.contains(u"--trail"_s);
    std::unique_ptr<RawClicks> clicks;
    Capture::Callbacks callbacks;
    callbacks.recording.preferences = [&] { return preferences; };
    callbacks.recording.remember = [&](const Recorder::Preferences& value) { preferences = value; };
    callbacks.recording.clicks = [&](std::shared_ptr<recording::ClickStream> input) {
        clicks.reset();
        if (!input) return true;
        clicks = std::make_unique<RawClicks>(std::move(input));
        return clicks->active();
    };
    callbacks.accent = [] { return SystemTheme::accentColor(); };
    Capture capture(&engine, std::move(callbacks));
    capture.trigger();
    pump(500);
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
    if (!session || !screen) { say(u"no capture overlay for recording region"_s); return 3; }
    const QPoint first = region.topLeft() - screen->origin();
    const QPoint last = region.bottomRight() - screen->origin();
    session->pointerPress(screen->index(), first, Qt::LeftButton);
    session->pointerMove(screen->index(), last);
    session->pointerRelease(screen->index(), last, Qt::LeftButton);
    session->act(static_cast<int>(CaptureSession::Action::Record));
    pump(500);
    auto* recorder = capture.findChild<Recorder*>();
    QQuickWindow* panel = nullptr;
    for (QWindow* window : QGuiApplication::topLevelWindows())
        if (window->property("recorder").value<Recorder*>() == recorder)
            panel = qobject_cast<QQuickWindow*>(window);
    if (!recorder || !panel) { say(u"no recording panel"_s); return 3; }
    settle(panel);
    const int compactWidth = valueAfter(args, u"--compact-width").toInt();
    if (compactWidth > 0) {
        panel->setWidth(compactWidth);
        settle(panel);
    }
    bool saved = saveGrab(panel, out.filePath(u"ready.png"_s)) && saveGrab(fixture.get(), out.filePath(u"source.png"_s));
    if (!args.contains(u"--auto"_s)) {
        QTimer::singleShot(10 * 60 * 1000, qApp, &QCoreApplication::quit);
        return QCoreApplication::exec();
    }
    RECT panelBounds {};
    if (::GetWindowRect(reinterpret_cast<HWND>(panel->winId()), &panelBounds)) {
        const QRect bounds(panelBounds.left, panelBounds.top, panelBounds.right - panelBounds.left, panelBounds.bottom - panelBounds.top);
        recording::ClickStream ignored(bounds.adjusted(-20, -20, 20, 20), quintptr(panel->winId()));
        ignored.push(bounds.center(), false, 1);
        saved = ignored.take().count == 0 && saved;
        ignored.push(bounds.topLeft() - QPoint(10, 10), false, 2);
        saved = ignored.take().count == 1 && saved;
    } else {
        saved = false;
    }
    // Resolve the current QML item each time: this exercises its hit area and
    // binding, including the pause button's change to Resume, not just slots.
    // By the items on the screen too: a Repeater's are not QObject children of the window.
    const auto named = [&](const char* name) {
        auto* item = panel->findChild<QQuickItem*>(QString::fromLatin1(name));
        return item ? item : visualItem(panel->contentItem(), QString::fromLatin1(name));
    };
    const auto click = [&](const char* name) {
        auto* item = named(name);
        if (!item || !item->isVisible() || !item->isEnabled()) {
            say(u"recording button unavailable: %1"_s.arg(QString::fromLatin1(name)));
            saved = false;
            return;
        }
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        const QPointF global = panel->mapToGlobal(at.toPoint());
        QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(panel, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(panel, &release);
        pump(20);
    };
    saved = panel->height() <= 60 && !panel->property("optionsShown").toBool() && saved;
    say(u"compact ready: %1 x %2"_s.arg(panel->width()).arg(panel->height()));
    {
        // The panel is moved by its grip and by any empty place, never by a
        // control: pressed there and dragged, does the panel's drag begin?
        // Dragged downwards and released below the controls: a button
        // let go of outside itself is not clicked.
        QObject* drag = panel->findChild<QObject*>(u"recordingPanelDrag"_s);
        const auto dragBegins = [&](const QPointF& at) {
            bool began = false;
            const auto send = [&](QEvent::Type type, const QPointF& where, Qt::MouseButtons held) {
                QMouseEvent event(type, where, panel->mapToGlobal(where), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                    held, Qt::NoModifier);
                QCoreApplication::sendEvent(panel, &event);
            };
            send(QEvent::MouseButtonPress, at, Qt::LeftButton);
            for (int step = 1; step <= 4; ++step) {
                send(QEvent::MouseMove, at + QPointF(0, 15 * step), Qt::LeftButton);
                began = began || (drag && drag->property("active").toBool());
            }
            send(QEvent::MouseButtonRelease, at + QPointF(0, 60), Qt::NoButton);
            pump(20);
            return began;
        };
        const auto middle = [&](const char* name) {
            auto* item = panel->findChild<QQuickItem*>(QString::fromLatin1(name));
            return item ? item->mapToScene(QPointF(item->width() / 2, item->height() / 2)) : QPointF(-1, -1);
        };
        auto* options = panel->findChild<QQuickItem*>(u"recordingOptions"_s);
        const bool byGrip = dragBegins(middle("recordingDragHandle"));
        const bool byMargin = dragBegins(QPointF(panel->width() / 2.0, 4));
        // The room between two buttons (the toolbar's spacing).
        const bool byGap = options && dragBegins(options->mapToScene(QPointF(-3, options->height() / 2)));
        const bool byButton = dragBegins(middle("recordingOptions")) || dragBegins(middle("recordingStart"))
            || dragBegins(middle("recordingGif"));
        const bool moved = drag && byGrip && byMargin && byGap && !byButton && !panel->property("optionsShown").toBool()
            && recorder->stage() == Recorder::Ready;
        say(u"panel drags by grip %1, margin %2, gap %3, not by a button %4: %5"_s
            .arg(byGrip).arg(byMargin).arg(byGap).arg(!byButton).arg(moved));
        saved = moved && saved;
    }
    const auto panelInsideWorkArea = [&] {
        MONITORINFO monitor {sizeof monitor};
        RECT bounds {};
        const auto handle = reinterpret_cast<HWND>(panel->winId());
        if (!::GetMonitorInfoW(::MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor)
            || !::GetWindowRect(handle, &bounds)) return false;
        const auto& work = monitor.rcWork;
        return bounds.left >= work.left && bounds.top >= work.top && bounds.right <= work.right && bounds.bottom <= work.bottom;
    };
    {
        MONITORINFO monitor {sizeof monitor};
        RECT bounds {};
        const auto handle = reinterpret_cast<HWND>(panel->winId());
        if (::GetMonitorInfoW(::MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor) && ::GetWindowRect(handle, &bounds))
            ::SetWindowPos(handle, nullptr, monitor.rcWork.right - (bounds.right - bounds.left) - 4,
                monitor.rcWork.bottom - (bounds.bottom - bounds.top) - 4, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    const auto key = [&](int code) {
        QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier);
        QCoreApplication::sendEvent(panel, &press);
        QKeyEvent release(QEvent::KeyRelease, code, Qt::NoModifier);
        QCoreApplication::sendEvent(panel, &release);
        pump(20);
    };
    if (compactWidth > 0) {
        qreal right = 0;
        bool usable = true;
        for (const auto* name : {"recordingArea", "recordingFullScreen", "recordingMp4", "recordingGif",
                 "recordingSystemAudio", "recordingMicrophone", "recordingOptions", "recordingStart", "recordingClose"}) {
            auto* item = panel->findChild<QQuickItem*>(QString::fromLatin1(name));
            if (!item) { usable = false; break; }
            const auto box = item->mapRectToScene(item->boundingRect());
            usable = usable && box.left() >= right && box.right() <= panel->width() - 10 && box.width() >= 24;
            right = box.right();
        }
        say(u"recording controls fit compact width %1 without overlap: %2"_s.arg(panel->width()).arg(usable));
        saved = usable && saved;
    }
    MONITORINFO recordingMonitor {sizeof recordingMonitor};
    const auto monitor = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!::GetMonitorInfoW(monitor, &recordingMonitor)) return 3;
    const QRect wholeScreen(recordingMonitor.rcMonitor.left, recordingMonitor.rcMonitor.top,
        recordingMonitor.rcMonitor.right - recordingMonitor.rcMonitor.left, recordingMonitor.rcMonitor.bottom - recordingMonitor.rcMonitor.top);
    const auto recordingChoicesMatch = [&](bool fullScreen) {
        auto* area = panel->findChild<QQuickItem*>(u"recordingArea"_s);
        auto* full = panel->findChild<QQuickItem*>(u"recordingFullScreen"_s);
        return area && full && area->property("checked").toBool() == !fullScreen && full->property("checked").toBool() == fullScreen;
    };
    const auto initialFormat = recorder->format();
    const auto initialQuality = recorder->quality();
    const bool initialSystemAudio = recorder->systemAudio(), initialMicrophone = recorder->microphone();
    click("recordingFullScreen");
    click("recordingFullScreen"); // clicking the active choice keeps it selected
    settle(panel);
    bool areaPassed = recorder->fullScreen() && recorder->region() == wholeScreen && recordingChoicesMatch(true);
    say(u"full-screen uses source monitor (physical %1,%2 %3x%4): %5"_s
        .arg(wholeScreen.x()).arg(wholeScreen.y()).arg(wholeScreen.width()).arg(wholeScreen.height()).arg(areaPassed));
    saved = areaPassed && saveGrab(panel, out.filePath(u"ready-full-screen.png"_s)) && saved;
    click("recordingArea");
    areaPassed = !recorder->fullScreen() && recorder->region() == region && recordingChoicesMatch(false);
    say(u"area choice restores original selection: %1"_s.arg(areaPassed));
    saved = areaPassed && saved;
    auto* fullScreenButton = panel->findChild<QQuickItem*>(u"recordingFullScreen"_s);
    if (!fullScreenButton) return 3;
    fullScreenButton->forceActiveFocus(Qt::TabFocusReason);
    key(Qt::Key_Space);
    areaPassed = recorder->fullScreen() && recorder->region() == wholeScreen && recordingChoicesMatch(true);
    saved = areaPassed && saved;
    click("recordingArea");
    areaPassed = areaPassed && recorder->region() == region && recorder->format() == initialFormat
        && recorder->quality() == initialQuality && recorder->systemAudio() == initialSystemAudio && recorder->microphone() == initialMicrophone;
    say(u"keyboard selects full-screen; switching preserves recording preferences: %1"_s.arg(areaPassed));
    saved = areaPassed && saved;
    auto* optionsButton = panel->findChild<QQuickItem*>(u"recordingOptions"_s);
    if (optionsButton) {
        optionsButton->forceActiveFocus(Qt::TabFocusReason);
        key(Qt::Key_Space);
        settle(panel);
        saved = panel->property("optionsShown").toBool() && saved;
        const bool inside = panelInsideWorkArea();
        say(u"options expanded beside screen edge stay in work area: %1"_s.arg(inside));
        saved = inside && saved;
        saved = saveGrab(panel, out.filePath(u"keyboard-options.png"_s)) && saved;
        auto* divider = panel->findChild<QQuickItem*>(u"recordingOptionsDivider"_s);
        auto* options = panel->findChild<QQuickItem*>(u"recordingOptionsContent"_s);
        if (divider && options) {
            const qreal toolbarBottom = optionsButton->mapToScene(QPointF(0, optionsButton->height())).y();
            const qreal dividerTop = divider->mapToScene(QPointF()).y();
            const qreal optionsTop = options->mapToScene(QPointF()).y();
            const qreal dpr = panel->devicePixelRatio();
            const int gapBefore = qRound((dividerTop - toolbarBottom) * dpr);
            const int gapAfter = qRound((optionsTop - dividerTop - divider->height()) * dpr);
            const bool compact = panel->height() <= 240 && gapBefore >= qRound(8 * dpr) && gapAfter >= qRound(8 * dpr);
            say(u"compact options with spacing on both sides of divider: %1 (%2 x %3; native gaps %4/%5 px)"_s
                .arg(compact).arg(panel->width()).arg(panel->height()).arg(gapBefore).arg(gapAfter));
            saved = compact && saved;
        } else saved = false;
        auto* loader = panel->findChild<QQuickItem*>(u"recordingOptionsLoader"_s);
        auto* viewport = panel->findChild<QQuickItem*>(u"recordingOptionsViewport"_s);
        auto* folderButton = panel->findChild<QQuickItem*>(u"recordingChooseFolder"_s);
        if (loader && viewport && folderButton) {
            const QVariant originalLimit = panel->property("maximumOptionsHeight");
            panel->setProperty("maximumOptionsHeight", 96); // constrain the real viewport, preserving the loader's height binding
            settle(panel);
            folderButton->forceActiveFocus(Qt::TabFocusReason);
            pump(20);
            const auto box = folderButton->mapRectToItem(viewport, folderButton->boundingRect());
            const bool visibleFocus = box.top() >= 0 && box.bottom() <= viewport->height() + 1 && viewport->property("contentY").toReal() > 0;
            say(u"keyboard focus scrolls the final option into a short viewport: %1"_s.arg(visibleFocus));
            saved = visibleFocus && saveGrab(panel, out.filePath(u"options-short-height.png"_s)) && saved;
            panel->setProperty("maximumOptionsHeight", originalLimit);
        } else saved = false;
        key(Qt::Key_Escape);
        settle(panel);
        const bool escaped = !panel->property("optionsShown").toBool() && panel->isVisible();
        say(u"keyboard Space opens options, Escape closes only options: %1"_s.arg(escaped));
        saved = escaped && panel->activeFocusItem() == optionsButton && saved;
    } else saved = false;
    const bool originalAudio = recorder->systemAudio();
    click("recordingSystemAudio");
    saved = recorder->systemAudio() != originalAudio && saved;
    click("recordingSystemAudio");
    saved = recorder->systemAudio() == originalAudio && saved;
    click("recordingGif");
    saved = recorder->format() == Recorder::Gif && saved;
    click("recordingGif"); // the selected radio must remain selected
    saved = panel->findChild<QQuickItem*>(u"recordingGif"_s)->property("checked").toBool() && saved;
    saved = !panel->findChild<QQuickItem*>(u"recordingSystemAudio"_s)->isEnabled() && saved;
    settle(panel);
    saved = saveGrab(panel, out.filePath(u"ready-gif.png"_s)) && saved;
    if (!args.contains(u"--gif"_s)) click("recordingMp4");
    saved = (recorder->format() == (args.contains(u"--gif"_s) ? Recorder::Gif : Recorder::Mp4)) && saved;
    click("recordingOptions");
    settle(panel);
    saved = panel->property("optionsShown").toBool() && saved;
    saved = saveGrab(panel, out.filePath(u"options.png"_s)) && saved;
    click("recordingOptions");
    settle(panel);
    saved = !panel->property("optionsShown").toBool() && panel->height() <= 60 && saved;
    click("recordingOptions");
    settle(panel);
    const bool originalCursor = recorder->cursor(), originalCountdown = recorder->countdown(), originalClicks = recorder->clickHighlights();
    click("recordingCursor");
    saved = recorder->cursor() != originalCursor && saved;
    click("recordingCursor");
    click("recordingCountdown");
    saved = recorder->countdown() != originalCountdown && saved;
    click("recordingCountdown");
    click("recordingClicks");
    const bool originalTrail = recorder->cursorTrail();
    click("recordingTrail");
    saved = recorder->cursorTrail() != originalTrail && saved;
    click("recordingTrail");
    saved = recorder->cursorTrail() == originalTrail && saved;
    // With the pointer off the trail shows off, and turning it on records the pointer too.
    const auto* trailToggle = panel->findChild<QQuickItem*>(u"recordingTrail"_s);
    if (recorder->cursor())
        click("recordingCursor");
    const bool trailOffWithoutPointer = trailToggle && !trailToggle->property("checked").toBool();
    click("recordingTrail");
    const bool trailBringsPointer = trailToggle && recorder->cursor() && recorder->cursorTrail() && trailToggle->property("checked").toBool();
    say(u"trail off without the pointer: %1, turning it on records the pointer: %2"_s.arg(trailOffWithoutPointer).arg(trailBringsPointer));
    saved = trailOffWithoutPointer && trailBringsPointer && saved;
    if (!originalTrail)
        click("recordingTrail");
    if (!originalCursor)
        click("recordingCursor");
    saved = recorder->cursorTrail() == originalTrail && recorder->cursor() == originalCursor && saved;
    const bool originalMouse = recorder->mouseButtons();
    click("recordingMouseButtons");
    saved = recorder->mouseButtons() != originalMouse && saved;
    click("recordingMouseButtons");
    click("recordingKeysAll");
    saved = recorder->keys() == Recorder::KeysAll && saved;
    settle(panel);
    saved = saveGrab(panel, out.filePath(u"options-all-keys.png"_s)) && saved;
    click("recordingKeysShortcuts");
    saved = recorder->keys() == Recorder::KeysShortcuts && saved;
    {
        // Where the keys show (GitHub #628): the small frame is there while
        // keys or buttons are shown, each of its six places can be chosen and
        // is remembered, and showing or hiding it moves no column.
        const auto* picker = panel->findChild<QQuickItem*>(u"recordingKeysPlace"_s);
        const auto* content = panel->findChild<QQuickItem*>(u"recordingOptionsContent"_s);
        bool places = picker && content && picker->isVisible();
        const bool wide = content && content->property("wide").toBool();
        const Recorder::KeyPlace original = recorder->keysPlace();
        const std::pair<const char*, Recorder::KeyPlace> cells[] {
            {"recordingKeysPlaceBottomLeft", Recorder::KeysBottomLeft}, {"recordingKeysPlaceBottomCenter", Recorder::KeysBottomCenter},
            {"recordingKeysPlaceBottomRight", Recorder::KeysBottomRight}, {"recordingKeysPlaceTopRight", Recorder::KeysTopRight},
            {"recordingKeysPlaceTopCenter", Recorder::KeysTopCenter}, {"recordingKeysPlaceTopLeft", Recorder::KeysTopLeft}};
        for (const auto& [name, place] : cells) {
            click(name);
            const auto* cell = named(name);
            places = places && recorder->keysPlace() == place && preferences.keysPlace == place && cell
                && cell->property("checked").toBool();
        }
        settle(panel);
        places = saveGrab(panel, out.filePath(u"options-keys-place.png"_s)) && places;
        click(cells[original == Recorder::KeysBottomLeft ? 0 : original == Recorder::KeysBottomCenter ? 1
            : original == Recorder::KeysBottomRight ? 2 : original == Recorder::KeysTopRight ? 3
            : original == Recorder::KeysTopCenter ? 4 : 5].first);
        places = places && recorder->keysPlace() == original;
        click("recordingKeysOff");
        settle(panel);
        places = places && picker && !picker->isVisible() && content->property("wide").toBool() == wide;
        click("recordingMouseButtons"); // buttons alone show there too
        settle(panel);
        places = places && picker && picker->isVisible();
        click("recordingMouseButtons");
        say(u"keys' place: chosen, remembered, hidden with nothing to show: %1"_s.arg(places));
        saved = places && saved;
    }
    click("recordingKeysOff");
    saved = recorder->clickHighlights() != originalClicks && saved;
    click("recordingClicks");
    click("recordingSmallFile");
    saved = recorder->quality() == Recorder::SmallFile && saved;
    click("recordingHighQuality");
    saved = recorder->quality() == Recorder::HighQuality && saved;
    click("recordingHighQuality");
    saved = panel->findChild<QQuickItem*>(u"recordingHighQuality"_s)->property("checked").toBool() && saved;
    click("recordingUltraQuality");
    saved = recorder->quality() == Recorder::UltraQuality && saved;
    settle(panel);
    saved = saveGrab(panel, out.filePath(u"options-ultra.png"_s)) && saved;
    if (recorder->format() == Recorder::Mp4) {
        // 超清 saves a region this small at twice its size, and the panel says so.
        const QSize doubled = recorder->region().size() * recording::sharpScale(recorder->region().size(), recorder->frameRate());
        const bool sized = recorder->dimensions().startsWith(u"%1 × %2 "_s.arg(doubled.width()).arg(doubled.height()));
        say(u"ultra quality shows the saved size (%1): %2"_s.arg(recorder->dimensions()).arg(sized));
        saved = sized && saved;
        const int originalRate = recorder->frameRate();
        click("recordingFps60");
        saved = recorder->frameRate() == 60 && recorder->dimensions().contains(u" 60 "_s) && saved;
        click("recordingFps15");
        saved = recorder->frameRate() == 15 && recorder->dimensions().contains(u" 15 "_s) && saved;
        click(originalRate == 60 ? "recordingFps60" : originalRate == 15 ? "recordingFps15" : "recordingFps30");
        saved = recorder->frameRate() == originalRate && saved;
    } else {
        const auto* rate = panel->findChild<QQuickItem*>(u"recordingFps60"_s);
        saved = rate && !rate->isVisible() && saved; // a GIF's rate goes with its quality
    }
    click(quality == Recorder::SmallFile ? "recordingSmallFile" : quality == Recorder::HighQuality ? "recordingHighQuality"
        : quality == Recorder::UltraQuality ? "recordingUltraQuality" : "recordingStandard");
    saved = recorder->quality() == quality && recorder->cursor() == originalCursor && recorder->countdown() == originalCountdown
        && recorder->clickHighlights() == originalClicks && saved;
    click("recordingOptions");
    settle(panel);
    saved = !panel->property("optionsShown").toBool() && panel->height() <= 60 && saved;
    if (args.contains(u"--ui-only"_s)) {
        recorder->close();
        return saved ? 0 : 4;
    }
    if (args.contains(u"--failure-ui"_s)) {
        const QString blockedPath = out.filePath(u"not-a-folder"_s);
        QFile blocked(blockedPath);
        saved = blocked.open(QIODevice::WriteOnly) && saved;
        blocked.close();
        preferences.folder = blockedPath;
        preferences.countdown = false;
        recorder->close();
        recorder->prepare(region, ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), fixture->devicePixelRatio());
        click("recordingStart");
        settle(panel);
        saved = recorder->stage() == Recorder::Ready && !recorder->error().isEmpty()
            && panel->property("optionsShown").toBool() && saveGrab(panel, out.filePath(u"validation-error.png"_s)) && saved;
        preferences.folder = out.absolutePath();
        recorder->close();
        recorder->prepare(QRect(region.topLeft(), QSize(8, 8)), ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), fixture->devicePixelRatio());
        click("recordingStart");
        QElapsedTimer failureWait;
        failureWait.start();
        while (recorder->stage() != Recorder::Failed && failureWait.elapsed() < 10000) pump(50);
        settle(panel);
        saved = recorder->stage() == Recorder::Failed && saveGrab(panel, out.filePath(u"failed.png"_s)) && saved;
        for (const auto* name : {"recordingPlay", "recordingCopy", "recordingReveal"}) {
            auto* action = panel->findChild<QQuickItem*>(QString::fromLatin1(name));
            saved = action && !action->isEnabled() && saved;
        }
        click("recordingAgain");
        settle(panel);
        saved = recorder->stage() == Recorder::Ready && panel->property("optionsShown").toBool()
            && saveGrab(panel, out.filePath(u"retry.png"_s)) && saved;
        recorder->close();
        return saved ? 0 : 4;
    }
    if (fullScreenRecording) click("recordingFullScreen");
    if (originalCountdown) {
        click("recordingStart");
        saved = recorder->stage() == Recorder::Counting && saved;
        const QRect frozen = recorder->region();
        recorder->setFullScreen(!recorder->fullScreen());
        saved = recorder->region() == frozen && recorder->fullScreen() == fullScreenRecording && saved;
        settle(panel);
        saved = saveGrab(panel, out.filePath(u"counting.png"_s)) && saved;
        click("recordingClose");
        saved = !recorder->active() && !panel->isVisible() && saved;
        recorder->prepare(region, ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), fixture->devicePixelRatio());
        if (fullScreenRecording) click("recordingFullScreen");
        settle(panel);
    }
    QEventLoop loop;
    const bool startByKey = args.contains(u"--start-by-key"_s);
    bool started = false;
    bool passed = false;
    int completed = 0;
    QString previousClip;
    qint64 previousBytes = 0;
    QObject::connect(recorder, &Recorder::changed, &loop, [&] {
        if (recorder->stage() == Recorder::Recording && !started) {
            started = true;
            if (startByKey) {
                // Recording, Enter is nobody's: it neither stops it nor starts another.
                auto* body = panel->findChild<QQuickItem*>(u"recordingBody"_s);
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                if (body)
                    QCoreApplication::sendEvent(body, &press);
                saved = body && !press.isAccepted() && recorder->stage() == Recorder::Recording && saved;
            }
            const QRect expectedRegion = fullScreenRecording ? wholeScreen : region;
            const bool expectedMode = recorder->fullScreen();
            recorder->setFullScreen(!expectedMode);
            const bool frozen = recorder->region() == expectedRegion && recorder->fullScreen() == expectedMode;
            say(u"recording range is locked after start: %1"_s.arg(frozen));
            saved = frozen && saved;
            if (completed) {
                QTimer::singleShot(700, &loop, [&] { click("recordingStart"); });
                return;
            }
            QTimer::singleShot(300, &loop, [&] { saved = saveGrab(panel, out.filePath(u"recording.png"_s)) && saved; });
            QTimer::singleShot(1500, &loop, [&] {
                click("recordingPause");
                saved = recorder->stage() == Recorder::Paused && saved;
            });
            QTimer::singleShot(1800, &loop, [&] { saved = saveGrab(panel, out.filePath(u"paused.png"_s)) && saved; });
            QTimer::singleShot(2600, &loop, [&] {
                click("recordingPause");
                saved = recorder->stage() == Recorder::Recording && saved;
            });
            QTimer::singleShot(4200, &loop, [&] { click("recordingStart"); });
        }
        if (recorder->stage() == Recorder::Done || recorder->stage() == Recorder::Failed) {
            QTimer::singleShot(200, &loop, [&] {
                saved = saveGrab(panel, out.filePath(completed ? u"completed-second.png"_s : u"completed.png"_s)) && saved;
                say(u"recording: %1; %2; %3; %4; %5"_s.arg(recorder->status(), recorder->timeText(), recorder->sizeText(), recorder->error(),
                    recorder->advice()));
                passed = recorder->stage() == Recorder::Done;
                if (passed && !completed) {
                    previousClip = out.filePath(recorder->fileName());
                    previousBytes = QFileInfo(previousClip).size();
                    ++completed;
                    started = false;
                    click("recordingAgain");
                    saved = recorder->stage() == Recorder::Ready && recorder->quality() == quality
                        && recorder->cursor() == originalCursor && recorder->countdown() == originalCountdown
                        && recorder->clickHighlights() == originalClicks && saved;
                    const bool sameArea = recorder->fullScreen() == fullScreenRecording
                        && recorder->region() == (fullScreenRecording ? wholeScreen : region) && recordingChoicesMatch(fullScreenRecording);
                    say(u"another take keeps recording mode and range: %1"_s.arg(sameArea));
                    saved = sameArea && saved;
                    settle(panel);
                    saved = saveGrab(panel, out.filePath(u"again.png"_s)) && saved;
                    if (recorder->countdown()) {
                        click("recordingOptions");
                        settle(panel);
                        click("recordingCountdown");
                        click("recordingOptions");
                    }
                    click("recordingStart"); // a second real recording, with immediate start
                    saved = (recorder->stage() == Recorder::Starting || recorder->stage() == Recorder::Recording) && saved;
                    return;
                }
                saved = passed && QFileInfo(previousClip).size() == previousBytes && previousBytes > 0
                    && previousClip != out.filePath(recorder->fileName()) && saved;
                loop.quit();
            });
        }
    });
    QTimer::singleShot(25000, &loop, &QEventLoop::quit);
    // --start-by-key (GitHub #563): Enter in place of the click, where the
    // panel's keys arrive; held down from before, it starts nothing.
    const auto enter = [&](bool repeated) {
        auto* body = panel->findChild<QQuickItem*>(u"recordingBody"_s);
        if (!body)
            return false;
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QString(), repeated);
        QCoreApplication::sendEvent(body, &press);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(body, &release);
        return press.isAccepted();
    };
    const auto start = [&] {
        if (!startByKey) {
            click("recordingStart");
            return;
        }
        const Recorder::Stage before = recorder->stage();
        saved = enter(true) && recorder->stage() == before && saved;
        saved = enter(false) && recorder->stage() != before && saved;
    };
    start();
    if (args.contains(u"--skip-countdown"_s) && recorder->stage() == Recorder::Counting) {
        settle(panel);
        start();
    }
    loop.exec();
    passed = passed && completed == 1 && recorder->stage() == Recorder::Done;
    recorder->close();
    return saved && passed ? 0 : 4;
}

// --preview-presenter [--laser]: the presenter's white board (GitHub #189)
// for the README, with no desktop in it: the production Presenter, ink window
// (PresenterOverlay.qml) and toolbar (PresenterToolbar.qml) off the screen,
// with made-up hooks in place of PresenterHost's (one monitor 1000 x 625
// logical px, no foreground, nothing remembered on disk). The ink comes through
// the ink window's own mouse routing; the toolbar is drawn over the board
// where PresenterHost first puts it; presenter-board.png. --laser: the
// laser pointer held at the end, its trail drawn.
int runPresenter(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kPresenterFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if (args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1000, 625);
    constexpr int toolbarTop = 12; // PresenterHost's kToolbarTop
    QVariantMap store {{QString::fromLatin1(Presenter::kRecordHintKey), true}, {QString::fromLatin1(Presenter::kThroughHintKey), true}};
    Presenter presenter;
    Presenter::Hooks hooks;
    hooks.monitors = [&] { return QList<Presenter::Monitor> {{QSize(qRound(logical.width() * dpr), qRound(logical.height() * dpr)), dpr}}; };
    hooks.screenAtPointer = [] { return 0; };
    hooks.foreground = [] { return quintptr(0); };
    hooks.setForeground = [](quintptr) { return false; };
    hooks.beneathPointer = [] { return quintptr(0); };
    hooks.load = [&](const QString& key) { return store.value(key); };
    hooks.save = [&](const QString& key, const QVariant& value) { store.insert(key, value); };
    presenter.setHooks(std::move(hooks));
    presenter.open();
    presenter.toggleBoard(int(presenter::Board::White));
    PresenterScreen* screen = presenter.screen(0);
    if (!screen) { say(u"FAIL: no presenter screen"_s); return 4; }

    QQmlApplicationEngine engine;
    const auto make = [&](const char* type, const QVariantMap& properties) {
        QQmlComponent component(&engine, u"WinShun"_s, QString::fromLatin1(type));
        auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties(properties));
        if (!window) {
            say(component.errorString());
            return window;
        }
        QSurfaceFormat format = window->format();
        format.setAlphaBufferSize(8); // as PresenterHost: drawn on nothing
        window->setFormat(format);
        return window;
    };
    QQuickWindow* ink = make("PresenterOverlay", {{u"presenter"_s, QVariant::fromValue(&presenter)}, {u"screenModel"_s, QVariant::fromValue(screen)}});
    QQuickWindow* toolbar = make("PresenterToolbar", {{u"presenter"_s, QVariant::fromValue(&presenter)}});
    if (!ink || !toolbar) return 3;
    ink->resize(logical);
    showOffScreen(ink);
    showOffScreen(toolbar);
    settle(ink);

    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, at, ink->mapToGlobal(at.toPoint()), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(ink, &event);
        QCoreApplication::processEvents();
    };
    // `stepMs` between the moves: the laser's trail fades with time (kLifeMs).
    const auto stroke = [&](const QList<QPointF>& points, bool release = true, int stepMs = 0) {
        send(QEvent::MouseButtonPress, points.first(), Qt::LeftButton, Qt::LeftButton);
        for (qsizetype i = 1; i < points.size(); ++i) {
            const QPointF from = points[i - 1], to = points[i];
            for (int step = 1; step <= 6; ++step) {
                send(QEvent::MouseMove, from + (to - from) * (step / 6.0), Qt::NoButton, Qt::LeftButton);
                if (stepMs)
                    pump(stepMs);
            }
        }
        if (release)
            send(QEvent::MouseButtonRelease, points.last(), Qt::LeftButton, Qt::NoButton);
    };
    const auto tool = [&](annot::Kind kind, const QVariantMap& panel) {
        presenter.setTool(int(kind));
        presenter.model()->setPanel(panel);
    };
    // The text and number boxes ask for the keys (requestActivate): a
    // warning each, as the windows here never take the focus.
    const auto text = [&](QPointF at, const QString& words) {
        stroke({at});
        presenter.model()->commitText(words);
    };
    const auto number = [&](QPointF at) {
        stroke({at});
        if (presenter.model()->editingText())
            presenter.model()->commitText({});
        if (presenter.model()->editingNumber())
            presenter.model()->closeNumberEdit();
    };

    // A plan on the board: a title, three boxes with arrows and numbers,
    // the last one ringed and ticked, a highlighted line.
    tool(annot::Kind::Text, {{u"color"_s, u"#212121"_s}, {u"size"_s, 32}, {u"bold"_s, true}});
    text({80, 96}, u"新版上线计划"_s);
    tool(annot::Kind::Rect, {{u"color"_s, u"#1E88E5"_s}, {u"width"_s, 4}});
    const QList<qreal> lefts {90, 395, 700};
    for (const qreal x : lefts)
        stroke({{x, 220}, {x + 210, 340}});
    tool(annot::Kind::Text, {{u"color"_s, u"#212121"_s}, {u"size"_s, 24}, {u"bold"_s, false}});
    const QStringList words {u"整理需求"_s, u"开发测试"_s, u"发布上线"_s};
    for (qsizetype i = 0; i < lefts.size(); ++i)
        text({lefts[i] + 57, 262}, words[i]);
    tool(annot::Kind::Arrow, {{u"color"_s, u"#FB8C00"_s}, {u"width"_s, 4}});
    stroke({{308, 280}, {387, 280}});
    stroke({{613, 280}, {692, 280}});
    tool(annot::Kind::Number, {{u"color"_s, u"#E53935"_s}, {u"size"_s, 18}});
    for (const qreal x : lefts)
        number({x, 220});
    tool(annot::Kind::Ellipse, {{u"color"_s, u"#E53935"_s}, {u"width"_s, 4}});
    stroke({{672, 196}, {938, 366}});
    tool(annot::Kind::Marker, {{u"color"_s, u"#FDD835"_s}, {u"width"_s, 20}});
    stroke({{100, 452}, {404, 452}});
    tool(annot::Kind::Text, {{u"color"_s, u"#212121"_s}, {u"size"_s, 24}, {u"bold"_s, false}});
    text({96, 436}, u"周五前完成测试，下周一发布"_s);
    tool(annot::Kind::Pen, {{u"color"_s, u"#43A047"_s}, {u"width"_s, 6}});
    stroke({{820, 410}, {846, 440}, {900, 384}});
    const bool laser = args.contains(u"--laser"_s); // the laser held, its trail after it
    presenter.setLaser(laser);
    settle(ink);
    settle(toolbar);
    if (laser)
        stroke({{600, 560}, {680, 520}, {760, 545}, {840, 505}}, false, 12); // held: the trail shows

    bool ok = true;
    const auto check = [&](bool passed, const QString& what) {
        say(u"%1: %2"_s.arg(passed ? u"PASS"_s : u"FAIL"_s, what));
        ok = passed && ok;
    };
    check(presenter.board() == int(presenter::Board::White) && screen->boardModel(), u"the white board is open"_s);
    check(screen->boardModel() && screen->boardModel()->itemCount() >= 14 && screen->desk()->itemCount() == 0,
          u"the ink is on the board, not the desktop: %1 item(s)"_s.arg(screen->boardModel() ? screen->boardModel()->itemCount() : 0));
    const QImage board = ink->grabWindow();
    QImage bar = toolbar->grabWindow();
    check(!board.isNull() && !bar.isNull(), u"both windows drawn"_s);
    say(u"toolbar %1x%2 logical"_s.arg(toolbar->width()).arg(toolbar->height()));
    QImage picture = board.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    {
        QPainter painter(&picture);
        bar = bar.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        // Both grabs are at the windows' scale: logical px here.
        painter.drawImage(QPoint((logical.width() - toolbar->width()) / 2, toolbarTop), bar);
    }
    const QString file = out.filePath(u"presenter-board.png"_s);
    const bool saved = picture.save(file, "PNG");
    say(u"%1 %2 %3x%4"_s.arg(saved ? u"saved"_s : u"NOT saved"_s, file).arg(picture.width()).arg(picture.height()));
    if (laser)
        send(QEvent::MouseButtonRelease, {840, 505}, Qt::LeftButton, Qt::NoButton);
    // Each board in its own colour however it is reached (GitHub #485: the
    // black one opened from the desktop came up white): a corner of the ink
    // window, where nothing is drawn, once the fade is over.
    const auto boardColour = [&](presenter::Board wanted) {
        presenter.toggleBoard(int(wanted));
        pump(300);
        settle(ink);
        return ink->grabWindow().pixelColor(2, 2).rgba();
    };
    const auto named = [](QRgb colour) { return QColor::fromRgba(colour).name(QColor::HexArgb); };
    presenter.toggleBoard(int(presenter::Board::White)); // closed: the desktop
    pump(300);
    const QRgb fromDesktop = boardColour(presenter::Board::Black);
    check(fromDesktop == presenter::kBlackBoard, u"the black board from the desktop is black: %1"_s.arg(named(fromDesktop)));
    const QRgb whiteAfter = boardColour(presenter::Board::White);
    check(whiteAfter == presenter::kWhiteBoard, u"the white board after the black one is white: %1"_s.arg(named(whiteAfter)));
    const QRgb blackAfter = boardColour(presenter::Board::Black);
    check(blackAfter == presenter::kBlackBoard, u"the black board after the white one is black: %1"_s.arg(named(blackAfter)));
    presenter.close();
    toolbar->hide();
    delete toolbar;
    say(u"presenter checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(ink, ok && saved);
}

} // namespace

bool wanted(const QStringList& args)
{
    return args.contains(kCaptureToolsFlag) || args.contains(kRecordingFlag) || args.contains(kLongCaptureFlag) || args.contains(kOcrFlag) || args.contains(kSettingsFlag)
        || args.contains(kPresenterFlag) || args.contains(kFormulaFlag);
}

void note(const QString& line)
{
    say(line);
}

void prepare(const QStringList& args)
{
    const QString folder = valueAfter(args, args.contains(kFormulaFlag) ? kFormulaFlag : args.contains(kPresenterFlag) ? kPresenterFlag : args.contains(kSettingsFlag) ? kSettingsFlag : args.contains(kOcrFlag) ? kOcrFlag : args.contains(kLongCaptureFlag) ? kLongCaptureFlag
                                           : args.contains(kRecordingFlag) ? kRecordingFlag : kCaptureToolsFlag);
    if (!folder.isEmpty()) {
        QDir().mkpath(folder);
        g_logPath = QDir(folder).filePath(u"preview.log"_s);
        QFile::remove(g_logPath);
    }
    say(u"preparing"_s);
    // The scale asked for, exactly: not on top of the screen's own. --span
    // keeps each monitor's own, as the capture runs (GitHub #409), and so
    // does --overlay-pixels unless a scale is asked for (GitHub #510).
    const bool ownScale = args.contains(u"--span"_s) || args.contains(u"--overlay-memory"_s) || args.contains(u"--line"_s) || args.contains(u"--task-view"_s) || args.contains(u"--start-search"_s)
        || (args.contains(u"--overlay-pixels"_s) && !args.contains(u"--scale"_s));
    if (!ownScale) {
        qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
        qputenv("QT_SCALE_FACTOR", valueAfter(args, u"--scale", u"1"_s).toLatin1());
    }
    // --renderer d3d11: the windows as the desktop shows them (for counting edge pixels), not the software renderer's.
    if (valueAfter(args, u"--renderer") == u"d3d11") {
        qputenv("QSG_RHI_BACKEND", "d3d11");
        qunsetenv("QT_QUICK_BACKEND");
    } else {
        qputenv("QT_QUICK_BACKEND", "software"); // renders without a window on screen
    }
    qputenv("QT_QPA_PLATFORM", "windows:fontengine=freetype");
}

int run(const QStringList& args)
{
    const bool recordingMode = args.contains(kRecordingFlag);
    const bool longCaptureMode = args.contains(kLongCaptureFlag);
    const bool ocrMode = args.contains(kOcrFlag);
    const bool settingsMode = args.contains(kSettingsFlag);
    const bool presenterMode = args.contains(kPresenterFlag);
    const bool formulaMode = args.contains(kFormulaFlag);
    if (valueAfter(args, formulaMode ? kFormulaFlag : presenterMode ? kPresenterFlag : settingsMode ? kSettingsFlag : ocrMode ? kOcrFlag : longCaptureMode ? kLongCaptureFlag : recordingMode ? kRecordingFlag : kCaptureToolsFlag).isEmpty()) {
        std::fprintf(stderr, "usage: WinShunCapture --preview-capture-tools <folder> [--toolbar-drag] [--scale 1.5] [--dark] [--renderer d3d11]\n"
                             "       WinShunCapture --preview-recording <folder> --renderer d3d11 --auto [--gif] [--clicks] [--start-by-key]\n"
                             "       WinShunCapture --preview-long-capture <folder> --renderer d3d11 [--auto | --preview-over]\n"
                             "       WinShunCapture --preview-presenter <folder> [--laser] [--scale 2] [--renderer d3d11]\n"
                             "       WinShunCapture --preview-formula <folder> [--components <dir>] [--english] [--dark] [--scale 1.5]\n"
                             "       (with --app-dir <Win顺's folder>, or WS_APP_DIR)\n");
        return 2;
    }
    g_previous = qInstallMessageHandler(countWarnings);
    g_edges = args.contains(u"--edges"_s);
    QGuiApplication::styleHints()->setColorScheme(args.contains(u"--dark"_s) ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    SystemTheme::setBackdropAvailable(false); // plain colours, as a window without Mica
    SystemTheme::setUiStyle(valueAfter(args, u"--style", u"fluent"_s)); // --style fluent|brand|tactile
    SystemTheme::setUiSize(valueAfter(args, u"--size", u"standard"_s)); // --size dense|compact|standard|roomy
    if (formulaMode)
        return runFormula(args);
    if (presenterMode)
        return runPresenter(args);
    if (settingsMode)
        return runSettings(args);
    if (ocrMode)
        return runOcr(args);
    if (longCaptureMode)
        return runLongCapture(args) + g_warnings;
    return recordingMode ? runRecording(args) : runCaptureTools(args);
}

} // namespace ws::captureplugin::preview
