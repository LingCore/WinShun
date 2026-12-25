// The screen capture's previews (CapturePreview.h): what WinShun.exe's
// Preview.cpp had of the capture before it became a plugin (GitHub #138).

#include "CapturePreview.h"
#include "ToolbarLayout.h"
#include "CaptureSettings.h"

#include "AnnotationModel.h"
#include "Capture.h"
#include "CaptureSession.h"
#include "CaptureCollage.h"
#include "CaptureFormula.h"
#include "CaptureOcr.h"
#include "Collage.h"
#include "FormulaPicture.h"
#include "CapturePointer.h"
#include "AnnotationStyles.h"
#include "CaptureEditor.h"
#include "LongCapture.h"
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
#include <QMouseEvent>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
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
#include <array>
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

} // namespace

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
void settle(QQuickWindow* window, int passes)
{
    for (int pass = 0; pass < passes; ++pass) {
        window->contentItem()->setSize(QSizeF(window->width(), window->height()));
        pump(200);
        (void)window->grabWindow();
        if (window->contentItem()->height() == window->height() && pass > 0)
            break;
    }
}

namespace {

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

} // namespace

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

namespace {

int runSettings(const QStringList& args)
{
    const QDir out(valueAfter(args, kSettingsFlag));
    QTemporaryDir temporary;
    if (!temporary.isValid())
        return 4;
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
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
    {
        QObject* bubble = window->findChild<QObject*>(u"captureOcrBubbleSwitch"_s);
        bool switched = bubble && editor.captureOcrBubble() && bubble->property("checked").toBool();
        for (const bool enabled : {false, true}) {
            if (!switched)
                break;
            QMetaObject::invokeMethod(bubble, "toggled", Q_ARG(bool, enabled));
            settle(window);
            switched = editor.captureOcrBubble() == enabled && bubble->property("checked").toBool() == enabled
                && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).ocrBubble == enabled;
        }
        say(u"captureOcrBubbleSwitch: %1"_s.arg(switched ? u"ok"_s : bubble ? u"WRONG"_s : u"not found"_s));
        ok = ok && switched;
    }
    // The choices drawn as segmented tabs (ScopeTabs): each one reaches the
    // editor and the isolated file, and the tabs show it as current; each
    // ends on its default again, for the pictures.
    const auto choose = [&](const char* name, const char* property, std::initializer_list<std::pair<int, QVariant>> steps,
                            const std::function<QVariant(const CaptureOptions&)>& stored) {
        QObject* tabs = window->findChild<QObject*>(QString::fromLatin1(name));
        if (!tabs)
            return false;
        for (const auto& [index, expected] : steps) {
            QMetaObject::invokeMethod(tabs, "activated", Q_ARG(int, index));
            settle(window);
            const bool chosen = editor.property(property) == expected
                && stored(CaptureOptions::load(temporary.filePath(u"capture.ini"_s))) == expected
                && tabs->property("current").toInt() == index;
            say(u"%1 -> %2: %3"_s.arg(QString::fromLatin1(name)).arg(index).arg(chosen ? u"ok"_s : u"WRONG"_s));
            if (!chosen)
                return false;
        }
        return true;
    };
    ok = ok && editor.captureOcrBubbleSeconds() == 2
        && choose("captureOcrBubbleSecondsTabs", "captureOcrBubbleSeconds", {{1, 4}, {2, 0}, {0, 2}},
            [](const CaptureOptions& o) { return QVariant(o.ocrBubbleSeconds); });
    bool choices = checkWinShiftS(window, editor, [&] { settle(window); }, [&](const QString& name) { return saveGrab(window, out.filePath(name)); });
    const auto iniFile = temporary.filePath(u"capture.ini"_s);
    {
        // 选区边框粗细 (#823), 截图默认圆角 (#855), 自动保存截图 (#853) & 鼠标说明 (#858), still at the narrowest.
        if (QObject* options = window->findChild<QObject*>(u"captureOptions"_s), *page = window->findChild<QObject*>(u"captureSettingsFlick"_s);
            options && page) {
            const int group = options->property("currentGroup").toInt();
            options->setProperty("currentGroup", 2);
            settle(window);
            for (const auto [name, file] : std::array {std::pair {u"captureLineWeightTabs"_s, u"line-weight.png"_s},
                     std::pair {u"captureCornerRadiusTabs"_s, u"corner-radius.png"_s},
                     std::pair {u"captureAutoSaveRow"_s, u"auto-save.png"_s}}) {
                if (QQuickItem* item = visualItem(window->contentItem(), name)) {
                    page->setProperty("contentY", page->property("contentY").toReal() + item->mapToScene(QPointF()).y() - 320);
                    settle(window);
                    saveGrab(window, out.filePath(file));
                }
            }
            page->setProperty("contentY", 0);
            options->setProperty("currentGroup", 3);
            settle(window);
            saveGrab(window, out.filePath(u"mouse-options.png"_s));
            options->setProperty("currentGroup", group);
        }
        window->resize(560, 640);
        settle(window);
    }
    QObject* autoRow = window->findChild<QObject*>(u"captureAutoSaveRow"_s);
    QObject* autoSw = autoRow ? autoRow->findChild<QObject*>(u"toggleRowSwitch"_s) : nullptr;
    bool autoSaveOk = autoSw && !editor.captureAutoSave() && !autoSw->property("checked").toBool();
    for (const bool next : {true, false}) {
        if (autoSw) {
            QMetaObject::invokeMethod(autoSw, "toggled", Q_ARG(bool, next));
            settle(window);
            autoSaveOk = autoSaveOk && editor.captureAutoSave() == next && autoSw->property("checked").toBool() == next
                && CaptureOptions::load(iniFile).autoSave == next;
        }
    }
    say(u"captureAutoSaveRow: %1"_s.arg(autoSaveOk ? u"ok"_s : u"WRONG"_s));
    choices = choices && autoSaveOk
        && choose("captureLineWeightTabs", "captureLineWeight", {{2, u"thick"_s}, {0, u"thin"_s}}, [](const CaptureOptions& o) { return QVariant(o.lineWeight); })
        && choose("captureCornerRadiusTabs", "captureCornerRadius", {{2, 12}, {0, 0}}, [](const CaptureOptions& o) { return QVariant(o.cornerRadius); })
        && choose("captureDelayTabs", "captureDelay", {{0, 3}, {1, 5}}, [](const CaptureOptions& o) { return QVariant(o.delay); })
        && choose("captureHistoryTabs", "captureHistoryCount", {{2, 30}, {1, 10}}, [](const CaptureOptions& o) { return QVariant(o.historyCount); })
        && choose("captureSaveFormatTabs", "captureSaveFormat", {{1, u"jpg"_s}, {0, u"png"_s}}, [](const CaptureOptions& o) { return QVariant(o.saveFormat); })
        && choose("capturePinClickTabs", "capturePinDoubleClick", {{2, u"collapse"_s}, {0, u"reset"_s}}, [](const CaptureOptions& o) { return QVariant(o.pinDoubleClick); });
    // 录屏保存文件夹: default named until chosen; chosen reaches the isolated file and the row.
    QObject* recRow = window->findChild<QObject*>(u"captureRecordingFolderRow"_s);
    const QString recChosen = QDir::toNativeSeparators(temporary.filePath(u"录屏"_s));
    bool folder = recRow && editor.captureRecordingFolder().isEmpty() && !capture::Recorder::defaultFolder().isEmpty()
        && recRow->property("description").toString() == capture::Recorder::defaultFolder();
    for (const QString& target : {recChosen, QString()}) {
        editor.setCaptureRecordingFolder(target);
        settle(window);
        const QString shown = target.isEmpty() ? capture::Recorder::defaultFolder() : target;
        folder = folder && CaptureOptions::load(iniFile).recordingFolder == target && recRow && recRow->property("description").toString() == shown;
    }
    say(u"captureRecordingFolderRow: %1"_s.arg(folder ? u"ok"_s : u"WRONG"_s));
    choices = choices && folder;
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
            // 长截图 from the second row up into the first, onto its last place. The
            // page scrolls (it is longer than the window): the drag is the key's, not
            // the page's, which would scroll and leave the key half way.
            const QPoint lastPlace = middle(keyOf(rowsNow().value(0).split(u',').last()));
            QObject* page = window->findChild<QObject*>(u"captureSettingsFlick"_s);
            const qreal pageAt = page ? page->property("contentY").toReal() : 0;
            drag(u"long"_s, lastPlace + QPoint(20, 0));
            const qreal pageMoved = page ? page->property("contentY").toReal() - pageAt : 0;
            say(u"captureToolbarEditor drag up a row: the page moved %1 px"_s.arg(pageMoved));
            const bool lifted = rowsNow().value(0).endsWith(u",long"_s) && !rowsNow().value(1).contains(u"long"_s)
                && stored().toolbarOrder == editor.captureToolbarOrder() && qFuzzyIsNull(pageMoved);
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
        // 同类按钮合在一起 (#790): off by default, on and off again through the switch.
        QObject* families = window->findChild<QObject*>(u"captureToolbarFamiliesSwitch"_s);
        bool together = families && !stored().toolbarFamilies && !families->property("checked").toBool();
        for (const bool enabled : {true, false}) {
            if (!together)
                break;
            QMetaObject::invokeMethod(families, "toggled", Q_ARG(bool, enabled));
            settle(window);
            together = stored().toolbarFamilies == enabled && families->property("checked").toBool() == enabled;
        }
        say(u"captureToolbarFamiliesSwitch: %1"_s.arg(together ? u"ok"_s : u"WRONG"_s));
        choices = choices && together;
        // 默认收起第二行 (#796): off by default, on and off again through the switch.
        QObject* foldRow2 = window->findChild<QObject*>(u"captureToolbarFoldSecondRowSwitch"_s);
        bool folded = foldRow2 && !stored().toolbarFoldSecondRow && !foldRow2->property("checked").toBool();
        for (const bool enabled : {true, false}) {
            if (!folded)
                break;
            QMetaObject::invokeMethod(foldRow2, "toggled", Q_ARG(bool, enabled));
            settle(window);
            folded = stored().toolbarFoldSecondRow == enabled && foldRow2->property("checked").toBool() == enabled;
        }
        say(u"captureToolbarFoldSecondRowSwitch: %1"_s.arg(folded ? u"ok"_s : u"WRONG"_s));
        choices = choices && folded;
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
            // The whole page, the line's rows at its end however long the words before them run (Russian).
            if (auto* page = window->findChild<QQuickItem*>(u"captureSettingsFlick"_s)) {
                window->resize(width, static_cast<int>(std::ceil(window->height() - page->height() + page->property("contentHeight").toReal())));
                settle(window);
            }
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
        // 贴图快捷键内容 (#828, #835): all by default, switching to no_text / pins / all persists,
        // updates the pin shortcut description, and warns when pins-only is paired with history Off.
        if (options) {
            const int previousGroup = options->property("currentGroup").toInt();
            options->setProperty("currentGroup", 4);
            settle(window);
            QObject* tabs = window->findChild<QObject*>(u"capturePinSourceTabs"_s);
            QObject* hotkeyRow = window->findChild<QObject*>(u"capturePinImageHotkey"_s);
            QQuickItem* historyNote = window->findChild<QQuickItem*>(u"capturePinSourceHistoryNote"_s);
            bool sourceOk = tabs && hotkeyRow && historyNote && editor.capturePinSource() == u"all"_s
                && tabs->property("current").toInt() == 0 && !historyNote->isVisible();
            const QString allDesc = hotkeyRow ? hotkeyRow->property("description").toString() : QString();
            const std::array<std::pair<int, QString>, 3> choices {{
                {1, u"no_text"_s},
                {2, u"pins"_s},
                {0, u"all"_s},
            }};
            for (const auto& [index, expected] : choices) {
                if (!sourceOk)
                    break;
                QMetaObject::invokeMethod(tabs, "activated", Q_ARG(int, index));
                settle(window);
                const QString desc = hotkeyRow->property("description").toString();
                const bool descOk = index == 0 ? (desc == allDesc) : (desc != allDesc && !desc.isEmpty());
                sourceOk = editor.capturePinSource() == expected && tabs->property("current").toInt() == index
                    && CaptureOptions::load(temporary.filePath(u"capture.ini"_s)).pinSource == expected && descOk
                    && !historyNote->isVisible();
                if (sourceOk && index == 2) {
                    editor.setCapturePinHistoryCount(0);
                    settle(window);
                    sourceOk = historyNote->isVisible() && historyNote->height() > 0;
                    if (sourceOk) {
                        const int width = (std::max)(560, window->minimumWidth());
                        window->resize(width, 640);
                        settle(window);
                        if (auto* page = window->findChild<QQuickItem*>(u"captureSettingsFlick"_s)) {
                            window->resize(width, static_cast<int>(std::ceil(window->height() - page->height() + page->property("contentHeight").toReal())));
                            settle(window);
                        }
                        sourceOk = saveGrab(window, out.filePath(u"capture-pin-source-history-off.png"_s));
                        window->resize(560, 640);
                    }
                    editor.setCapturePinHistoryCount(20);
                    settle(window);
                    sourceOk = sourceOk && !historyNote->isVisible();
                }
            }
            say(u"capturePinSourceTabs: %1"_s.arg(sourceOk ? u"ok"_s : tabs ? u"WRONG"_s : u"not found"_s));
            ok = ok && sourceOk;
            options->setProperty("currentGroup", previousGroup);
            settle(window);
        }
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
    // --groups [--save-format webp]: every tab, each in a window tall enough for all of it, as
    // capture-settings-<n>.png, in a window as wide as it opens (720) or
    // --width (560 is its narrowest).
    if (args.contains(u"--save-format"_s)) // the row's words with another one chosen
        editor.setCaptureSaveFormat(valueAfter(args, u"--save-format"));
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

// --preview-formula <folder> [--components <dir>] [--ocr-dir <dir>] [--english|--russian] [--dark] [--scale 1.5]:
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
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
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
        // What is copied can be read before it is (GitHub #810): LaTeX in the
        // field, another format in its own box under the formats.
        const auto* shown = item("formulaCopied");
        const bool told = shown && shown->isVisible() == (name != u"latex") && (name == u"latex" || shown->property("text").toString() == copied);
        const bool right = !copied.isEmpty() && (start.isEmpty() ? copied == read : copied.startsWith(start)) && copiedAs == name
            && drawn && told;
        say(u"copy %1: %2, drawn %3x%4 -> %5"_s.arg(name, copied.left(80).replace(u'\n', u' ')).arg(copiedLook.width())
                .arg(copiedLook.height()).arg(right ? u"ok"_s : told ? u"FAIL"_s : u"FAIL (not what the window shows)"_s));
        all = right && shot(name) && all;
        if (name == u"latex")
            all = copiedLook.save(out.filePath(u"formula-look.png"_s)) && all;
    }
    // Edited: what would be copied follows each change.
    if (source)
        source->setProperty("text", u"\\begin{cases}\\alpha+\\beta & x>0\\\\\\sum_{i=1}^{n} i^{2} & x\\le 0\\end{cases}"_s);
    formula.setFormat(u"typst"_s);
    settle(window);
    const auto* edited = item("formulaCopied");
    check(u"what is copied follows an edit"_s, source && edited && edited->property("text").toString().contains(u"cases(")
        && edited->property("text").toString() == capture::CaptureFormula::converted(source->property("text").toString(), u"typst"_s));
    all = shot(u"edited"_s) && all;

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
        say(u"FAIL: parts of the window are missing"_s);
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
        say(u"%1 %2x%3: %4, shown at %5 %, window %6x%7, corner %8,%9, %10 characters -> %11"_s.arg(shape.name).arg(shape.size.width())
                .arg(shape.size.height()).arg(over ? u"over the words"_s : u"beside the words"_s).arg(scale * 100, 0, 'f', 0)
                .arg(window->width()).arg(window->height()).arg(corner.x()).arg(corner.y()).arg(reader.text().size())
                .arg(right ? u"ok"_s : u"FAIL"_s));
        all = saveGrab(window, out.filePath(u"ocr-picture-%1.png"_s.arg(shape.name))) && right && all;
        if (shape.name != u"wide")
            continue;
        QMetaObject::invokeMethod(words, "select", Q_ARG(int, 2), Q_ARG(int, 40));
        settle(window);
        all = saveGrab(window, out.filePath(u"ocr-picture-wide-selected.png"_s)) && all;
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
        if (!window) { say(card.errorString()); return 3; }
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
    if (pictures) {
        showOffScreen(window);
        settle(window);
        return finish(window, previewOcrPictures(window, reader, out));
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
            say(u"copySelectedWords: %1 (copied '%2', closes %3)"_s.arg(selectedStays ? u"ok"_s : u"FAIL"_s, copied).arg(closes));
            all = selectedStays && all;
            copied.clear();

            QObject* copyTranslation = window->findChild<QObject*>(u"copyTranslation"_s);
            if (copyTranslation) {
                QMetaObject::invokeMethod(copyTranslation, "clicked");
                settle(window);
            }
            const bool translationStays = copyTranslation && copied == u"译文"_s && closes == 0;
            say(u"copyTranslation: %1 (copied '%2', closes %3)"_s.arg(translationStays ? u"ok"_s : u"FAIL"_s, copied).arg(closes));
            all = translationStays && all;
            copied.clear();

            QObject* copyAll = window->findChild<QObject*>(u"copyAllWords"_s);
            if (copyAll) {
                QMetaObject::invokeMethod(copyAll, "clicked");
                settle(window);
            }
            const bool copyAllCloses = copyAll && copied == reader.text() && closes == 1;
            say(u"copyAllWords: %1 (copied %2 of %3, closes %4)"_s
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
        say(u"Ctrl+C: %1 (copied %2 of %3 characters, closes %4)"_s.arg(keys ? u"ok"_s : u"FAIL"_s).arg(copied.size()).arg(reader.text().size()).arg(closes));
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
        say(u"copyTable: %1 (text %2, html %3, closes %4)"_s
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
        say(u"ocr url mode: %1 (label '%2', url '%3')"_s.arg(urlModeOk ? u"ok"_s : u"FAIL"_s, urlLabel, activeUrl));
        all = urlModeOk && saveGrab(window, out.filePath(u"ocr-url.png"_s)) && all;

        reader.showText(u"other words"_s); // the part closes with the words it was for
        settle(window);
        const QString plainLabel = webAction ? webAction->property("text").toString() : QString();
        const bool plainModeOk = window->property("activeUrl").toString().isEmpty() && plainLabel != urlLabel;
        say(u"ocr plain mode: %1 (label '%2')"_s.arg(plainModeOk ? u"ok"_s : u"FAIL"_s, plainLabel));
        all = plainModeOk && all;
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
        drag(QPointF(180 + (i % 4) * 12, 145 + i * 13), QPointF(890 - (i % 3) * 25, 480 - i * 19));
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

// --preview-capture-tools <dir> --shift-aside (GitHub #776): the real overlay,
// off the screen, over a list whose next lines lie under the toolbar and the
// size box. Real mouse input with Shift held: the pointer comes onto each,
// which is gone from under it, the line there outlined and a click adding it;
// Shift let go brings both back. Without Shift, and with Shift but the mouse
// at rest, nothing moves.
int runShiftAside(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1120, 620);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    const auto line = [&](int i) { return QRectF(120, 60 + i * 44, 700, 40); }; // logical
    const auto physical = [&](const QRectF& r) {
        return QRect(QPoint(qRound(r.left() * dpr), qRound(r.top() * dpr)), QPoint(qRound(r.right() * dpr) - 1, qRound(r.bottom() * dpr) - 1));
    };
    QImage image(pixels, QImage::Format_RGB32);
    image.fill(QColor(248, 249, 251));
    std::vector<QRect> lines;
    {
        QPainter painter(&image);
        painter.scale(dpr, dpr);
        painter.setFont(QFont(QGuiApplication::font().family(), 13));
        for (int i = 0; i < 11; ++i) {
            painter.setPen(QColor(205, 210, 216));
            painter.setBrush(QColor(255, 255, 255));
            painter.drawRoundedRect(line(i), 6, 6);
            painter.setPen(QColor(35, 40, 45));
            painter.drawText(line(i).adjusted(14, 0, -14, 0), Qt::AlignVCenter, u"第 %1 行 · 列表里的一项 / item %1 of the list"_s.arg(i + 1));
            lines.push_back(physical(line(i)));
        }
    }
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    screen.setImage(image);
    CaptureSession session;
    session.begin({&screen}, {{QRect(QPoint(), pixels)}, [lines](std::size_t) { return lines; }});
    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    window->setFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    showOffScreen(window);
    settle(window);
    auto* toolbar = window->findChild<QQuickItem*>(u"captureToolbar"_s);
    auto* bar = window->findChild<QQuickItem*>(u"captureToolbarBar"_s);
    auto* sizeBox = window->findChild<QQuickItem*>(u"captureSizeBox"_s);
    if (!toolbar || !bar || !sizeBox) return finish(window, false);
    bool ok = true;
    const auto check = [&](bool condition, const QString& what) {
        say((condition ? u"ok: "_s : u"FAIL: "_s) + what);
        ok = ok && condition;
    };
    int timestamp = 0;
    const auto mouse = [&](QEvent::Type type, QPointF at, Qt::MouseButtons held, Qt::KeyboardModifiers modifiers) {
        timestamp += type == QEvent::MouseButtonRelease ? 1000 : 16;
        qt_handleMouseEvent(window, at, window->mapToGlobal(at), held, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type, modifiers, timestamp);
        QCoreApplication::processEvents();
    };
    const auto click = [&](QPointF at, Qt::KeyboardModifiers modifiers) {
        mouse(QEvent::MouseMove, at, Qt::NoButton, modifiers);
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, modifiers);
        mouse(QEvent::MouseButtonRelease, at, Qt::NoButton, modifiers);
        settle(window);
    };
    const auto shiftKey = [&](bool down) {
        QKeyEvent event(down ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_Shift, down ? Qt::ShiftModifier : Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        settle(window);
    };
    const auto middle = [](QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); };
    const auto gone = [&] { return toolbar->opacity() == 0 && !toolbar->isEnabled() && sizeBox->opacity() == 0 && !sizeBox->isEnabled(); };
    const auto there = [&] { return toolbar->opacity() == 1 && toolbar->isEnabled() && sizeBox->opacity() == 1 && sizeBox->isEnabled(); };
    const auto fade = [&] {
        QElapsedTimer clock;
        for (clock.start(); clock.elapsed() < 250;)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        settle(window);
    };
    const auto lineAt = [&](QPointF at) {
        const auto i = std::ranges::find_if(lines, [&](const QRect& r) { return r.contains((at * dpr).toPoint()); });
        return i == lines.end() ? QRect() : *i;
    };
    const auto grab = [&](QStringView name) { ok = saveGrab(window, out.filePath(name.toString() + u".png"_s)) && ok; };

    click(line(3).center(), Qt::NoModifier);
    check(session.selectionRect() == lines[3] && toolbar->isVisible(), u"one line picked, the toolbar by it"_s);
    // On a line of the list, not in the gap between two.
    QPointF overBar = middle(bar);
    while (lineAt(overBar).isEmpty())
        overBar.ry() += 1;
    grab(u"shift-1-picked");

    mouse(QEvent::MouseMove, overBar, Qt::NoButton, Qt::NoModifier);
    fade();
    check(there() && bar->contains(bar->mapFromScene(overBar)), u"the pointer on the toolbar without Shift: it stays"_s);
    shiftKey(true);
    mouse(QEvent::MouseMove, overBar + QPointF(1, 0), Qt::NoButton, Qt::ShiftModifier);
    fade();
    check(there(), u"Shift pressed with the mouse at rest there: it stays"_s);
    const QPointF onward = overBar + QPointF(24, 0);
    mouse(QEvent::MouseMove, onward, Qt::NoButton, Qt::ShiftModifier);
    fade();
    check(gone(), u"moved on with Shift held: the toolbar and the size box are gone"_s);
    check(screen.hoverAdds() && screen.hover() == lineAt(onward), u"the line under the toolbar is outlined"_s);
    grab(u"shift-2-aside");
    const QRect added = lines[3] | lineAt(onward);
    click(onward, Qt::ShiftModifier);
    fade();
    check(session.selectionRect() == added, u"a click there adds it"_s);
    check(gone(), u"they stay away while Shift is held"_s);
    grab(u"shift-3-added");
    shiftKey(false);
    fade();
    check(there(), u"Shift let go: both are back"_s);

    grab(u"shift-4-back");

    // The size box over the line above, a button of the toolbar with the keys.
    if (auto* button = visualItem(bar, u"captureToolbarHelp"_s))
        button->forceActiveFocus(Qt::TabFocusReason);
    mouse(QEvent::MouseMove, QPointF(1000, 300), Qt::NoButton, Qt::NoModifier);
    const QPointF overSize = middle(sizeBox);
    mouse(QEvent::MouseMove, QPointF(1000, 200), Qt::NoButton, Qt::ShiftModifier);
    mouse(QEvent::MouseMove, overSize, Qt::NoButton, Qt::ShiftModifier);
    fade();
    check(gone(), u"the pointer on the size box with Shift held: both are gone"_s);
    check(screen.hoverAdds() && screen.hover() == lineAt(overSize), u"the line under the size box is outlined"_s);
    grab(u"shift-5-size-box");
    shiftKey(false);
    fade();
    check(there(), u"back again, the keys having been on one of the toolbar's buttons"_s);
    check(!screen.magnifierShown(), u"the pointer is on the size box again: no magnifier over it"_s);
    return finish(window, ok);
}

// --preview-capture-tools <dir> --families (GitHub #790): the real overlay with
// 同类按钮合在一起 on, under real mouse input. The pointer resting on a button of
// several brings its list, out of the toolbar's other row and on the window; a
// click in it picks, and the button then shows that tool and takes it up with
// one click; the list goes when the pointer does and with Esc. With the
// toolbar below the selection and above it.
int runFamilies(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
        QCoreApplication::installTranslator(&translator);
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1120, 800);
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
    session.setButtonFamilies(true);
    session.begin({&screen}, {{QRect(QPoint(), pixels)}, [](std::size_t) { return std::vector<QRect>(); }});
    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    window->setFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    showOffScreen(window);
    settle(window);
    bool ok = true;
    const auto check = [&](bool condition, const QString& what) {
        say((condition ? u"ok: "_s : u"FAIL: "_s) + what);
        ok = ok && condition;
    };
    int timestamp = 0;
    const auto mouse = [&](QEvent::Type type, QPointF at, Qt::MouseButtons held) {
        timestamp += type == QEvent::MouseButtonRelease ? 1000 : 16;
        qt_handleMouseEvent(window, at, window->mapToGlobal(at), held, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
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
        QQuickItem* rect = part(u"captureFamily_rect"_s);
        QQuickItem* ocr = part(u"captureFamily_ocr"_s);
        check(rect && ocr && part(u"captureFamily_arrow"_s) && part(u"captureFamily_pen"_s), side + u": four buttons of several"_s);
        if (!rect || !ocr)
            break;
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

int runToolbarDrag(const QStringList& args)
{
    using namespace capture;
    const bool arrows = args.contains(u"--arrow-performance"_s);
    const bool performance = args.contains(u"--brush-performance"_s) || arrows;
    const bool brush = args.contains(u"--brush"_s) || args.contains(u"--brush-performance"_s);
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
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
        session.annotation()->setPanel({{u"color"_s, u"#8E24AA"_s}, {u"width"_s, 4},
            {u"opacity"_s, valueAfter(args, u"--opacity", u"100"_s).toInt()}});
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
        // 默认收起第二行 (#796): starts collapsed with a toggle at the end of row 1, expands on click,
        // closes row 2's key list when folded back, and hides the toggle when row 2 has no buttons.
        const auto expandVisible = [&] {
            QQuickItem* button = row1 ? visualItem(row1, u"captureToolbarExpandRow2"_s) : nullptr;
            return button && button->isVisible();
        };
        check(!expandVisible(), "the second-row toggle shows while folding is off");
        session.setToolbarFoldSecondRow(true);
        settle(window);
        check(!row2->isVisible() && bar->height() == row1->height() && expandVisible(),
            "folding did not hide the second row or show its toggle");
        grab(u"toolbar-row2-folded");
        session.setToolbarSecondRowExpanded(true);
        settle(window);
        check(row2->isVisible() && bar->height() == row1->height() + 4 + row2->height(),
            "expanding did not show the second row");
        grab(u"toolbar-row2-expanded");
        bar->setProperty("keysOpen", true);
        settle(window);
        session.setToolbarSecondRowExpanded(false);
        settle(window);
        check(!row2->isVisible() && !bar->property("keysOpen").toBool(),
            "folding back did not hide the second row or close its key list");
        session.setToolbarOrder((own[0] + own[1]).join(u',') + capture::toolbar::kRowSeparator);
        settle(window);
        check(!expandVisible(), "the second-row toggle still shows with an empty second row");
        session.setToolbarOrder({});
        session.setToolbarFoldSecondRow(false);
        settle(window);
        check(row2->isVisible() && !expandVisible() && std::abs(row1->width() - ownWidth) < 1 / dpr,
            "turning folding off did not restore both rows");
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
        // The style panel at the same end as the second card (#586), even when
        // wider than the toolbar (e.g. rectangle with fill opacity).
        auto* panel = window->findChild<QQuickItem*>(u"captureStylePanel"_s);
        check(panel && panel->isVisible() && panel->width() > 0
                && std::abs(panel->x() + panel->width() - toolbar->width()) < 1 / dpr,
            "the style panel is not at the toolbar's right end after a drag to the right");
        // Dragging empty margins/gaps of the toolbar cards and style panel also moves the toolbar.
        const auto dragFrom = [&](QPointF from, QPointF delta, int steps = 8) {
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= steps; ++i)
                send(QEvent::MouseMove, from + delta * (double(i) / steps), Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, from + delta, Qt::LeftButton, Qt::NoButton);
            settle(window);
        };
        if (row2 && row2->isVisible()) {
            const QPointF beforeRow2 = toolbar->position();
            const QPointF row2Margin = row2->mapToScene(QPointF(row2->width() / 2, 2));
            clickAt(row2Margin); // a plain click on card padding stays put and does not reach the picture
            check(toolbar->position() == beforeRow2 && !session.annotation()->hasItems(),
                "clicking row 2 margin moved the toolbar or drew on the picture");
            dragFrom(row2Margin, QPointF(-45, -35));
            check(toolbar->x() < beforeRow2.x() - 30 && toolbar->y() < beforeRow2.y() - 20,
                "dragging row 2 margin did not move the toolbar");
            check(screen.selection() == selection && !session.annotation()->hasItems(),
                "dragging row 2 margin reached the selection or annotation canvas");
        }
        if (panel && panel->isVisible()) {
            const QPointF beforePanel = toolbar->position();
            const QPointF panelMargin = panel->mapToScene(QPointF(panel->width() / 2, 2));
            dragFrom(panelMargin, QPointF(40, -25), 1); // fast single-move drag
            check(toolbar->x() > beforePanel.x() + 25 && toolbar->y() < beforePanel.y() - 15,
                "fast dragging style panel margin did not move the toolbar");
            check(screen.selection() == selection && !session.annotation()->hasItems(),
                "dragging style panel margin reached the selection or annotation canvas");
        }
        // Pressing H hides the toolbar and shows the floating hint; drawing over it fades it aside, clicking it restores the toolbar.
        session.keyPressed(Qt::Key_H, Qt::NoModifier);
        settle(window);
        auto* hiddenHint = window->findChild<QQuickItem*>(u"annotateToolbarHiddenHint"_s);
        check(session.toolbarHidden() && hiddenHint && hiddenHint->isVisible() && hiddenHint->opacity() > 0.5,
            "H did not show the floating restore-toolbar hint");
        grab(u"toolbar-hidden-hint");
        if (hiddenHint) {
            const QPointF hintCenter = hiddenHint->mapToScene(QPointF(hiddenHint->width() / 2, hiddenHint->height() / 2));
            // Start a rectangle outside the hint and drag across it: the hint steps aside while drawing.
            const QPointF drawStart(selection.x() / dpr + 20, selection.y() / dpr + 20);
            send(QEvent::MouseButtonPress, drawStart, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseMove, hintCenter, Qt::NoButton, Qt::LeftButton);
            settle(window);
            check(session.annotation()->gestureActive() && !hiddenHint->property("shown").toBool() && !hiddenHint->isEnabled(),
                "drawing over the hidden-toolbar hint did not step it aside");
            send(QEvent::MouseButtonRelease, hintCenter, Qt::LeftButton, Qt::NoButton);
            session.annotation()->undo();
            settle(window);
            check(hiddenHint->property("shown").toBool() && hiddenHint->isEnabled(),
                "the hidden-toolbar hint did not come back after drawing ended");
            // Right-clicking the hint does not restore the toolbar; left-clicking does.
            send(QEvent::MouseButtonPress, hintCenter, Qt::RightButton, Qt::RightButton);
            send(QEvent::MouseButtonRelease, hintCenter, Qt::RightButton, Qt::NoButton);
            settle(window);
            check(session.toolbarHidden(), "right-clicking the hidden-toolbar hint restored the toolbar");
            clickAt(hintCenter);
            check(!session.toolbarHidden() && toolbar->isVisible(),
                "clicking the hidden-toolbar hint did not restore the toolbar");
        }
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
    // than the selection) then stays clear of the left corner at every 界面大小, and with the
    // style panel under it, above the tool's rows.
    const QPointF selectFrom(560, 60), selectTo(1160, 335);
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
    check(rows() == u"copy,save,pin,arrows,expand,size,ocr,long", u"selected rows: "_s + rows());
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
    check(rows() == u"shift,width,undo,duplicate,delete,toolOff,hide", u"tool rows: "_s + rows());
    check(opacity() == 1, u"in view beside the tool's panel"_s);
    session.annotation()->setTool(6); // 文字 (T): no Shift
    check(rows() == u"width,undo,duplicate,delete,toolOff,hide", u"text tool rows: "_s + rows());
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
    session.setGridLines(false);
    for (const LineWeight weight : {LineWeight::Medium, LineWeight::Thick, LineWeight::Thin}) { // 选区边框粗细 (#823)
        session.setLineWeight(weight);
        settle(window);
        grab(u"frame-" + lineWeightName(weight));
    }
    say(u"key hint checks: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --preview-capture-tools <dir> --edit-window [--english|--russian] [--tool <kind>] [--line]:
// the editing window (EditWindow, 编辑 on a pin or a picture) over a plain
// picture, off the screen, in the 界面风格 asked for: its title bar, toolbar
// and canvas (edit-window.png). With --line, opened from 晾衣绳 so the hanger
// button tooltip and key list show 更新回晾衣绳 (edit-line-tip.png, edit-line-keys.png).
// With --tool <kind> (arrow, rect, pen …), that
// tool's style panel at the window's minimum width; with --opacity, strokes
// and light fills see-through over the words (edit-opacity.png, #793); with
// --watermark, words over the whole picture (edit-watermark.png, #805); with
// --blur, a box and a stroke of 模糊 and its button's tip (edit-blur*.png, #814). With
// --align, frames being dragged near one another (edit-align-*.png); with
// --crop, the pointer at the picture's edge and a part cut off (edit-crop-*.png).
int runEditWindow(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    const bool english = args.contains(u"--english"_s);
    const bool russian = args.contains(u"--russian"_s);
    if (english && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    else if (russian && translator.load(u":/i18n/capture_ru.qm"_s))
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
    QImage picture(720, 420, QImage::Format_RGB32);
    picture.fill(QColor(248, 249, 251));
    {
        QPainter painter(&picture);
        painter.setPen(QColor(35, 40, 45));
        QFont font = QGuiApplication::font();
        font.setPixelSize(22);
        painter.setFont(font);
        painter.drawText(32, 52, u"门店销售 · 本周"_s);
        painter.fillRect(QRect(32, 90, 300, 180), QColor(79, 157, 255));
        painter.fillRect(QRect(360, 90, 300, 180), QColor(63, 191, 127));
        // Two buttons, where --align draws its frames.
        painter.fillRect(QRect(70, 309, 140, 42), QColor(228, 232, 238));
        painter.fillRect(QRect(290, 309, 140, 42), QColor(228, 232, 238));
        painter.drawText(QRect(70, 309, 140, 42), Qt::AlignCenter, u"导出报表"_s);
        painter.drawText(QRect(290, 309, 140, 42), Qt::AlignCenter, u"打印清单"_s);
        painter.setPen(Qt::white);
        painter.drawText(QRect(32, 90, 300, 180), Qt::AlignCenter, u"线上 128 单"_s);
        painter.drawText(QRect(360, 90, 300, 180), Qt::AlignCenter, u"到店 96 单"_s);
    }
    const bool fromLine = args.contains(u"--line"_s);
    if (fromLine)
        editor.setLineAvailable(true);
    bool ok = false;
    if (fromLine) {
        CaptureEditor::LineTarget target;
        target.image = picture;
        ok = editor.openLine(std::move(target));
    } else {
        ok = editor.openImage(picture);
    }
    if (!ok)
        say(u"edit window: the picture did not open"_s);
    if (!window->isVisible())
        showOffScreen(window);
    const auto setTool = [&editor](annot::Kind kind) {
        for (qsizetype i = 0; i < annot::tools().size(); ++i) {
            if (annot::tools()[i].kind == kind)
                editor.model()->setTool(int(i));
        }
    };
    if (const auto kind = annot::kindFromName(valueAfter(args, u"--tool"))) {
        setTool(*kind);
        settle(window);
        if (const int minW = window->minimumWidth(); minW > 0)
            window->resize(minW, window->height());
    }
    settle(window);
    pump(400);
    settle(window, 2);
    ok = saveGrab(window, out.filePath(u"edit-window.png"_s)) && ok;
    AnnotationModel* model = editor.model();
    const auto grab = [&](const QString& name) {
        settle(window);
        ok = saveGrab(window, out.filePath(name + u".png"_s)) && ok;
    };
    const auto press = [&](QPoint p) {
        if (!model->pressFirst(p, {}))
            model->pressSecond(p, {});
    };
    if (args.contains(u"--opacity"_s)) {
        const auto draw = [&](annot::Kind kind, const QVariantMap& panel, const QList<QPoint>& points) {
            model->setTool(-1);
            setTool(kind);
            model->setPanel(panel);
            press(points.first());
            for (const QPoint& p : points.sliced(1))
                model->move(p, {});
            model->release(points.last());
        };
        draw(annot::Kind::Pen, {{u"width"_s, 12}, {u"opacity"_s, 50}},
            {QPoint(50, 180), QPoint(120, 130), QPoint(200, 120), QPoint(230, 180), QPoint(170, 230), QPoint(120, 180), QPoint(160, 110), QPoint(300, 100)});
        draw(annot::Kind::Arrow, {{u"width"_s, 10}, {u"opacity"_s, 40}, {u"color"_s, u"#212121"_s}}, {QPoint(380, 250), QPoint(500, 200), QPoint(620, 130)});
        draw(annot::Kind::Rect, {{u"fill"_s, u"soft"_s}, {u"fillOpacity"_s, 50}}, {QPoint(60, 295), QPoint(150, 330), QPoint(225, 365)});
        draw(annot::Kind::Ellipse, {{u"fill"_s, u"soft"_s}, {u"fillOpacity"_s, 20}}, {QPoint(280, 295), QPoint(350, 330), QPoint(445, 365)});
        grab(u"edit-opacity"_s);
    }
    if (args.contains(u"--watermark"_s)) {
        setTool(annot::Kind::Text);
        model->setPanel({{u"tiled"_s, true}}); // no words yet: typed first
        grab(u"edit-watermark-type"_s);
        model->commitText(english ? u"Internal use only"_s : russian ? u"Для служебного пользования"_s : u"仅供内部使用 😀"_s);
        grab(u"edit-watermark"_s);
        model->setPanel({{u"tileOpacity"_s, 80}, {u"tileAngle"_s, -90}, {u"tileGap"_s, 400}});
        grab(u"edit-watermark-widest"_s);
        model->setPanel({{u"tiled"_s, false}});
        model->setPanel({{u"stroke"_s, 2}});
        grab(u"edit-text-widest"_s); // the text tool's panel at its longest
    }
    if (args.contains(u"--blur"_s)) {
        const auto cover = [&](const QString& shape, const QList<QPoint>& points) {
            setTool(annot::Kind::Redact);
            model->setPanel({{u"mode"_s, u"blur"_s}, {u"shape"_s, shape}});
            press(points.first());
            for (const QPoint& p : points.sliced(1))
                model->move(p, {});
            model->release(points.last());
        };
        const qsizetype before = model->document().items.size();
        cover(u"box"_s, {QPoint(120, 130), QPoint(300, 200), QPoint(500, 230)});
        cover(u"brush"_s, {QPoint(60, 330), QPoint(140, 330), QPoint(240, 330), QPoint(330, 330), QPoint(440, 330)});
        ok = model->document().items.size() == before + 2 && ok;
        grab(u"edit-blur"_s);
        const QString words = QCoreApplication::translate("AnnotateStylePanel", "模糊");
        QQuickItem* button = nullptr;
        QList<QQuickItem*> left {window->contentItem()};
        while (!button && !left.isEmpty()) {
            QQuickItem* item = left.takeFirst();
            if (item->property("words").toString() == words && item->isVisible())
                button = item;
            left += item->childItems();
        }
        ok = button && ok;
        if (button) {
            const QPointF at = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
            for (const QPointF& p : {at + QPointF(0, 60), at + QPointF(3, 0), at}) {
                QMouseEvent event(QEvent::MouseMove, p, window->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &event);
                pump(60);
            }
            pump(1200);
            grab(u"edit-blur-tip"_s);
        }
    }
    if (args.contains(u"--align"_s)) {
        setTool(annot::Kind::Rect);
        const auto draw = [&](QPoint from, QPoint to, bool release) {
            press(from);
            model->move((from + to) / 2, {});
            model->move(to, {});
            if (release)
                model->release(to);
        };
        draw(QPoint(60, 300), QPoint(219, 359), true);
        draw(QPoint(280, 303), QPoint(436, 356), false); // a hand a few pixels off
        ok = model->guides().size() == 4 && ok; // its top, its bottom, and a mark at each for the width
        grab(u"edit-align-draw"_s);
        model->release(QPoint(436, 356));
        press(QPoint(280, 315));
        model->move(QPoint(500, 333), {});
        grab(u"edit-align-apart"_s);
        model->move(QPoint(500, 318), {});
        ok = model->guides().size() == 2 && ok;
        grab(u"edit-align-move"_s);
        model->cancelGesture();
    }
    if (args.contains(u"--crop"_s)) {
        model->setTool(-1);
        const auto hover = [&](QPointF image) {
            const QPointF at = editor.contentOrigin() + QPointF(image.x() * editor.scaleX(), image.y() * editor.scaleY());
            QMouseEvent event(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &event);
        };
        grab(u"edit-crop-rest"_s);
        hover(QPointF(400, 416));
        grab(u"edit-crop-near"_s);
        press(QPoint(719, 419));
        model->move(QPoint(560, 330), {});
        grab(u"edit-crop-drag"_s);
        model->release(QPoint(560, 330));
        hover(QPointF(200, 200));
        grab(u"edit-crop-cut"_s);
    }
    if (fromLine) {
        const auto findByName = [&](const QString& name) -> QQuickItem* {
            QList<QQuickItem*> left {window->contentItem()};
            while (!left.isEmpty()) {
                QQuickItem* item = left.takeFirst();
                if (item->objectName() == name && item->isVisible())
                    return item;
                left += item->childItems();
            }
            return nullptr;
        };
        QQuickItem* hangButton = findByName(u"captureToolbarHang"_s);
        QQuickItem* helpButton = findByName(u"captureToolbarHelp"_s);
        ok = hangButton && helpButton && ok;
        if (hangButton) {
            const QPointF at = hangButton->mapToScene(QPointF(hangButton->width() / 2, hangButton->height() / 2));
            for (const QPointF& p : {at + QPointF(0, 60), at + QPointF(3, 0), at}) {
                QMouseEvent event(QEvent::MouseMove, p, window->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &event);
                pump(60);
            }
            pump(1200);
            grab(u"edit-line-tip"_s);
        }
        if (helpButton) {
            if (window->height() < 760)
                window->resize(window->width(), 760);
            settle(window);
            const QPointF at = helpButton->mapToScene(QPointF(helpButton->width() / 2, helpButton->height() / 2));
            QMouseEvent pressEvent(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent releaseEvent(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &pressEvent);
            QCoreApplication::sendEvent(window, &releaseEvent);
            pump(250);
            grab(u"edit-line-keys"_s);
        }
    }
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
    QTranslator translator;
    const bool english = args.contains(u"--english"_s);
    const bool russian = args.contains(u"--russian"_s);
    if (english && translator.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translator);
    else if (russian && translator.load(u":/i18n/capture_ru.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlApplicationEngine engine;
    CaptureEditor editor;
    WindowFrame frame(true);
    CaptureEditor::Hooks hooks;
    hooks.window.show = [](QQuickWindow* window) { showOffScreen(window); };
    hooks.window.showNoActivate = [](QQuickWindow* bar) { showOffScreen(bar); };
    hooks.window.pinMode = [&frame](QQuickWindow*, bool pin) { frame.setFixedSize(pin); };
    hooks.window.prepareMenu = [](QWindow* menu) { menu->setProperty("_q_showWithoutActivating", true); };
    // Where the editor puts each window (physical), both staying off the screen.
    QPoint canvasPlacedAt(-100000, -100000);
    QPoint barPlacedAt(-100000, -100000);
    QQuickWindow* canvasWin = nullptr;
    QQuickWindow* barWin = nullptr;
    hooks.window.nativeRect = [&canvasPlacedAt, &barPlacedAt, &canvasWin](QQuickWindow* window) {
        const qreal ratio = window->devicePixelRatio();
        const QPoint at = window == canvasWin ? canvasPlacedAt : barPlacedAt;
        return QRect(at, QSize(qRound(window->width() * ratio), qRound(window->height() * ratio)));
    };
    hooks.window.moveTo = [&canvasPlacedAt, &barPlacedAt, &canvasWin](QQuickWindow* window, QPoint topLeft) {
        if (window == canvasWin)
            canvasPlacedAt = topLeft;
        else
            barPlacedAt = topLeft;
    };
    QPoint cursor;
    hooks.window.cursor = [&cursor] { return cursor; };
    editor.setHooks(std::move(hooks));
    QQmlComponent component(&engine, u"WinShun"_s, u"EditWindow"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(&editor)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) { say(component.errorString()); return 3; }
    canvasWin = window;
    frame.setWindow(window);
    editor.attach(window);
    QQmlComponent barComponent(&engine, u"WinShun"_s, u"EditPinBar"_s);
    barWin = qobject_cast<QQuickWindow*>(barComponent.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(&editor)}}));
    if (!barWin) { say(barComponent.errorString()); delete window; return 3; }
    editor.attachPinBar(barWin);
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
    const std::function<QQuickItem*(QQuickItem*)> toolbarIn = [&](QQuickItem* item) -> QQuickItem* {
        if (item->metaObject()->indexOfProperty("keyRows") >= 0)
            return item;
        for (QQuickItem* child : item->childItems()) {
            if (QQuickItem* found = toolbarIn(child))
                return found;
        }
        return nullptr;
    };
    // Offscreen grabWindow() tears down the scene graph on each unexposed grab,
    // so multi-frame tile throttling would re-upload only the first 8 tiles.
    const std::function<void(QQuickItem*)> unlimitCanvas = [&](QQuickItem* item) {
        if (item->metaObject()->indexOfProperty("limited") >= 0)
            item->setProperty("limited", false);
        for (QQuickItem* child : item->childItems())
            unlimitCanvas(child);
    };
    unlimitCanvas(window->contentItem());
    // Composite canvas + floating bar at their exact relative positions over a neutral backdrop.
    const auto saveComposite = [&](const QString& path) {
        QImage canvasImg = window->grabWindow();
        QImage barImg = barWin->grabWindow();
        canvasImg.setDevicePixelRatio(1.0);
        barImg.setDevicePixelRatio(1.0);
        const QRect cRect(canvasPlacedAt, canvasImg.size());
        const QRect bRect(barPlacedAt, barImg.size());
        const QRect united = cRect.united(bRect).adjusted(-16, -16, 16, 16);
        QImage composed(united.size(), QImage::Format_RGB32);
        composed.fill(args.contains(u"--dark"_s) ? QColor(24, 26, 30) : QColor(232, 236, 242));
        QPainter p(&composed);
        p.drawImage(cRect.topLeft() - united.topLeft(), canvasImg);
        p.drawImage(bRect.topLeft() - united.topLeft(), barImg);
        p.end();
        const bool saved = composed.save(path, "PNG");
        say(u"%1 %2 %3x%4 (canvas %5x%6, bar %7x%8)"_s.arg(saved ? u"saved"_s : u"NOT saved"_s, path)
                .arg(composed.width()).arg(composed.height())
                .arg(canvasImg.width()).arg(canvasImg.height())
                .arg(barImg.width()).arg(barImg.height()));
        return saved;
    };
    bool ok = true;
    const auto shot = [&](const QString& name, const QRect& where, bool below, bool withTool = true, double zoomAfter = 0.0) {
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
        if (withTool)
            editor.model()->setTool(rect); // the panel's row with a tool's styles
        if (!window->isVisible())
            showOffScreen(window);
        if (!barWin->isVisible())
            showOffScreen(barWin);
        settle(window);
        settle(barWin);
        pump(300);
        settle(window, 2);
        settle(barWin, 2);
        if (zoomAfter > 0.0) {
            editor.zoomTo(zoomAfter);
            settle(window);
            settle(barWin);
            pump(200);
        }
        const QRectF view = editor.viewRect();
        const qreal ratio = window->devicePixelRatio();
        const QSize expectedShown = zoomAfter > 0.0 ? editview::shownSize(where.size(), zoomAfter) : where.size();
        const bool exact = qAbs(view.width() * ratio - expectedShown.width()) < 0.5
            && qAbs(view.height() * ratio - expectedShown.height()) < 0.5;
        const int inset = editview::pinInset(ratio);
        const QRect canvasNative(canvasPlacedAt, QSize(qRound(window->width() * ratio), qRound(window->height() * ratio)));
        const QRect barNative(barPlacedAt, QSize(qRound(barWin->width() * ratio), qRound(barWin->height() * ratio)));
        const bool onPin = zoomAfter > 0.0 || (canvasPlacedAt + QPoint(qRound(view.x() * ratio), qRound(view.y() * ratio)) == where.topLeft());
        const bool inWork = work.adjusted(-inset, -inset, inset, inset).contains(canvasNative) && work.contains(barNative);
        const bool canvasFits = canvasNative.width() <= expectedShown.width() + 2 * inset + 4
            && canvasNative.height() <= expectedShown.height() + 2 * inset + 4;
        const bool barClear = !barNative.intersects(canvasNative);
        const bool placed = editor.pinMode() && editor.toolbarBelow() == below && exact && onPin && inWork && canvasFits && barClear;
        say(u"edit pin %1: canvas %2x%3 at %10,%11, bar %16x%17 at %18,%19 (work %12,%13 %14x%15), picture %4,%5 %6x%7, bar %8%9"_s.arg(name)
                .arg(window->width()).arg(window->height()).arg(view.x()).arg(view.y()).arg(view.width()).arg(view.height())
                .arg(editor.toolbarBelow() ? u"below"_s : u"above"_s, placed ? QString() : u" (not as expected)"_s)
                .arg(canvasNative.x()).arg(canvasNative.y()).arg(work.x()).arg(work.y()).arg(work.width()).arg(work.height())
                .arg(barWin->width()).arg(barWin->height()).arg(barNative.x()).arg(barNative.y()));
        const QQuickItem* toolbar = toolbarIn(barWin->contentItem());
        QVariant rowsValue = toolbar ? toolbar->property("keyRows") : QVariant();
        if (rowsValue.metaType() == QMetaType::fromType<QJSValue>())
            rowsValue = rowsValue.value<QJSValue>().toVariant();
        const QStringList keyRows = rowsValue.toStringList();
        const bool pinKeys = english || russian || (keyRows.contains(u"完成：贴图换成改好的图"_s) && keyRows.contains(editor.pinEditKeyText())
            && keyRows.contains(editor.pinEditFinishes() ? u"贴图的编辑键：再按一次也是完成"_s
                                                         : u"贴图的编辑键：在这里和截图时一样选工具，完成按 Enter"_s));
        say(u"edit pin %1: key list %2 (%3 strings, the pin's 编辑 key %4)"_s.arg(name, pinKeys ? u"in its pin form"_s : u"NOT in its pin form"_s)
                .arg(keyRows.size()).arg(editor.pinEditKeyText()));
        ok = saveComposite(out.filePath(name + u".png"_s)) && placed && pinKeys && ok;
        // Drag the grip / blank space on EditPinBar: both canvas and bar move together.
        const QQuickItem* band = visualItem(barWin->contentItem(), u"editPinBand"_s);
        const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, barWin->mapToGlobal(at), button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(barWin, &event);
        };
        int free = 0;
        const double rowY = band ? (editor.toolbarBelow() ? band->height() - 20 : 20) : 0; // the panel's row
        for (double x = 4; band && x < barWin->width() - 4; x += 8) {
            const QPoint beforeCanvas = canvasPlacedAt;
            const QPoint beforeBar = barPlacedAt;
            send(QEvent::MouseButtonPress, QPointF(x, rowY), Qt::LeftButton, Qt::LeftButton);
            cursor += QPoint(3, 0);
            send(QEvent::MouseMove, QPointF(x + 2, rowY), Qt::NoButton, Qt::LeftButton);
            const bool moved = canvasPlacedAt == beforeCanvas + QPoint(3, 0) && barPlacedAt == beforeBar + QPoint(3, 0);
            cursor -= QPoint(3, 0);
            send(QEvent::MouseMove, QPointF(x + 1, rowY), Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, QPointF(x + 1, rowY), Qt::LeftButton, Qt::NoButton);
            if (moved)
                free += 8;
        }
        // Also verify the left drag grip on the toolbar row moves both windows.
        const double gripY = editor.toolbarBelow() ? 22 : barWin->height() - 22;
        const QPoint gripBeforeC = canvasPlacedAt;
        const QPoint gripBeforeB = barPlacedAt;
        send(QEvent::MouseButtonPress, QPointF(10, gripY), Qt::LeftButton, Qt::LeftButton);
        cursor += QPoint(5, 4);
        send(QEvent::MouseMove, QPointF(15, gripY + 4), Qt::NoButton, Qt::LeftButton);
        const bool gripMoved = canvasPlacedAt == gripBeforeC + QPoint(5, 4) && barPlacedAt == gripBeforeB + QPoint(5, 4);
        cursor -= QPoint(5, 4);
        send(QEvent::MouseMove, QPointF(10, gripY), Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, QPointF(10, gripY), Qt::LeftButton, Qt::NoButton);
        say(u"%1: edit pin %2: %3 logical px of the panel's row + grip %4"_s
                .arg(free >= 40 && gripMoved ? u"PASS"_s : u"FAIL"_s, name).arg(free)
                .arg(gripMoved ? u"ok"_s : u"FAILED"_s));
        ok = free >= 40 && gripMoved && ok;
        editor.close();
    };
    shot(u"edit-pin"_s, QRect(work.left() + work.width() / 4, work.top() + work.height() / 3, 1200, 560), false);
    shot(u"edit-pin-below"_s, QRect(work.left() + work.width() / 4, work.top() + 8, 900, 420), true);
    shot(u"edit-pin-narrow"_s, QRect(work.left() + work.width() / 4, work.top() + work.height() / 3, 300, 200), false);
    shot(u"edit-pin-edge"_s, QRect(work.left() + 8, work.top() + work.height() / 3, 300, 200), false);
    shot(u"edit-pin-zoomed"_s, QRect(work.left() + work.width() / 4, work.top() + work.height() / 3, 300, 200), false, false, 2.0);
    say(u"edit pin: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    delete barWin;
    return finish(window, ok);
}

// --preview-capture-tools <dir> --pin-keys [--english|--russian] [--scrollable]: a pin's key card (GitHub #343,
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
    else if (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        QCoreApplication::installTranslator(&translator);
    QQmlEngine engine;
    const QObject* theme = engine.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
    if (!theme) { say(u"pin keys: no Theme"_s); return 3; }
    const bool dark = args.contains(u"--dark"_s);
    const PinKeyCard::Look look = pinKeyCardLook(theme, dark, true);
    const double dpr = valueAfter(args, u"--scale", u"1"_s).toDouble();
    const std::vector<PinKeyRow> rows = pinKeyRows(CaptureKeys(), true, false, false, false, args.contains(u"--scrollable"_s));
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

// --preview-capture-tools <dir> --long-panel [--english|--russian]: the long
// screenshot's action strip off the screen with nothing running, every hint
// it can say in turn (long-panel-*.png). Two lines are all a hint has, and
// the rest would go without a word: none may be cut.
int runLongPanel(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
        QCoreApplication::installTranslator(&translator);
    QQmlApplicationEngine engine;
    LongCapture capture(&engine, {});
    QQmlComponent component(&engine, u"WinShun"_s, u"LongCapturePanel"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties(
        {{u"capture"_s, QVariant::fromValue(&capture)}, {u"previewVisible"_s, false}}));
    if (!window) { say(component.errorString()); return 3; }
    showOffScreen(window);
    settle(window);
    QQuickItem* words = visualItem(window->contentItem(), u"longCaptureHint"_s);
    bool ok = words != nullptr;
    using Hint = LongCapture::Hint;
    const std::pair<QString, QString> hints[] {
        {u"manual"_s, LongCapture::hintText(Hint::Manual, false, false)},
        {u"sideways"_s, LongCapture::hintText(Hint::Manual, true, false)},
        {u"auto"_s, LongCapture::hintText(Hint::Auto, false, false)},
        {u"outside"_s, LongCapture::hintText(Hint::MouseOutside, false, false)},
        {u"administrator"_s, LongCapture::hintText(Hint::Elevated, false, false)},
        {u"administrator-both"_s, LongCapture::hintText(Hint::Elevated, false, true)},
        {u"nothing-works"_s, LongCapture::hintText(Hint::NothingWorks, false, false)},
        {u"reconnect"_s, LongCapture::hintText(Hint::Reconnect, false, false)},
        {u"no-frames"_s, LongCapture::hintText(Hint::NoFrames, false, false)},
        {u"limit"_s, LongCapture::hintText(Hint::AtLimit, false, false)},
        {u"reselect"_s, window->property("reselectHint").toString()}, // while the pointer is on 改选区
    };
    for (const auto& [name, text] : hints) {
        window->setProperty("hintText", text);
        settle(window, 2);
        const bool cut = !words || words->property("truncated").toBool();
        say(u"long panel %1: %2 logical px wide, %3 line(s)%4"_s.arg(name).arg(window->width())
                .arg(words ? words->property("lineCount").toInt() : 0).arg(cut ? u", CUT SHORT: "_s + text : QString()));
        ok = saveGrab(window, out.filePath(u"long-panel-%1.png"_s.arg(name))) && !cut && ok;
    }
    // 截到这里 beside the hint, scrolled too far and back: what it offers,
    // then what it says while the pointer is on it (put there by hand: no
    // pointer here). The strip keeps its size.
    const QSize strip = window->size();
    window->setProperty("cutOffered", true);
    settle(window, 2);
    const QQuickItem* button = visualItem(window->contentItem(), u"longCaptureCut"_s);
    const bool shown = button && button->isVisible() && words
        && words->x() + words->width() <= button->x() && button->x() + button->width() <= words->parentItem()->width();
    if (!shown)
        say(u"FAIL: long panel: 截到这里 is not shown beside the hint"_s);
    ok = shown && window->size() == strip && ok;
    for (const auto& [name, text] : {std::pair {u"cut"_s, window->property("cutOffer").toString()},
             std::pair {u"cut-hover"_s, window->property("cutHint").toString()}}) {
        if (words)
            words->setProperty("text", text);
        settle(window, 2);
        const bool cut = !words || words->property("truncated").toBool();
        say(u"long panel %1: %2 logical px wide, %3 line(s)%4"_s.arg(name).arg(window->width())
                .arg(words ? words->property("lineCount").toInt() : 0).arg(cut ? u", CUT SHORT: "_s + text : QString()));
        ok = saveGrab(window, out.filePath(u"long-panel-%1.png"_s.arg(name))) && !cut && ok;
    }
    say(u"long panel: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

// --preview-capture-tools <dir> --code-button <a QR code's picture>: 二维码 on
// the toolbar under real mouse input. A selection without a code has none of
// it, one with a code gets it and the button by the code, in the second row
// and in the reading ones' list; found while the pointer is on the toolbar it
// waits until that has left, no button there having moved.
int runCodeButton(const QStringList& args)
{
    using namespace capture;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    const QImage code(valueAfter(args, u"--code-button"));
    if (code.isNull()) {
        say(u"--code-button needs a picture of a QR code"_s);
        return 2;
    }
    const qreal dpr = QGuiApplication::primaryScreen()->devicePixelRatio();
    const QSize logical(1120, 720);
    const QSize pixels(qRound(logical.width() * dpr), qRound(logical.height() * dpr));
    QImage image(pixels, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        QLinearGradient sky(0, 0, 0, pixels.height());
        sky.setColorAt(0, QColor(118, 166, 205));
        sky.setColorAt(1, QColor(226, 232, 228));
        painter.fillRect(image.rect(), sky);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(dpr, dpr);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(252, 251, 248));
        painter.drawRoundedRect(QRectF(150, 90, 820, 360), 14, 14);
        const auto words = [&](const QRectF& at, int px, const QString& text, QColor ink) {
            QFont font(QGuiApplication::font().family());
            font.setPixelSize(px);
            painter.setFont(font);
            painter.setPen(ink);
            painter.drawText(at, Qt::AlignLeft | Qt::AlignVCenter, text);
        };
        words({200, 130, 380, 44}, 30, u"周末市集"_s, QColor(52, 46, 40));
        words({200, 190, 380, 30}, 18, u"12 月 26 日  10:00 – 18:00"_s, QColor(110, 98, 86));
        words({200, 226, 380, 30}, 18, u"河滨公园东门，凭码入场"_s, QColor(110, 98, 86));
        words({200, 380, 380, 30}, 16, u"扫右边的码看摊位地图"_s, QColor(150, 136, 122));
        painter.drawImage(QRectF(690, 140, 240, 240), code);
    }
    CaptureScreen screen(0);
    screen.setGeometry(QRect(QPoint(), pixels), dpr, logical);
    screen.setImage(image);
    CaptureSession session;
    session.begin({&screen}, {{QRect(QPoint(), pixels)}, [](std::size_t) { return std::vector<QRect>(); }});
    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, u"WinShun"_s, u"CaptureOverlay"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
        {u"session"_s, QVariant::fromValue(&session)}, {u"screenModel"_s, QVariant::fromValue(&screen)}}));
    if (!window) { say(component.errorString()); return 3; }
    window->resize(logical);
    window->setFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    showOffScreen(window);
    settle(window);
    bool ok = true;
    const auto check = [&](bool condition, const QString& what) {
        say((condition ? u"ok: "_s : u"FAIL: "_s) + what);
        ok = ok && condition;
    };
    int timestamp = 0;
    const auto mouse = [&](QEvent::Type type, QPointF at, Qt::MouseButtons held) {
        timestamp += type == QEvent::MouseButtonRelease ? 1000 : 16;
        qt_handleMouseEvent(window, at, window->mapToGlobal(at), held, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type, Qt::NoModifier, timestamp);
        QCoreApplication::processEvents();
    };
    const auto select = [&](QPointF from, QPointF to) {
        if (session.hasSelection())
            session.pointerPress(0, QPoint(qRound(20 * dpr), qRound(20 * dpr)), Qt::RightButton); // back to choosing
        mouse(QEvent::MouseMove, from, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton);
        for (int i = 1; i <= 8; ++i)
            mouse(QEvent::MouseMove, from + (to - from) * (i / 8.0), Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::NoButton); // not settled here: the code is found meanwhile
    };
    const auto part = [&](const QString& name) { return visualItem(window->contentItem(), name); };
    const auto middle = [](QQuickItem* item) { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); };
    const auto button = [&] { return part(u"captureToolbarQr"_s) != nullptr; };
    const auto mark = [&] { return part(u"captureCodeMark"_s) != nullptr; };
    const auto rest = [&](int ms) { pump(ms); settle(window); };
    const auto grab = [&](const QString& name) { ok = saveGrab(window, out.filePath(name + u".png"_s)) && ok; };
    const auto found = [&] { // the reading's answer, or long past one
        QElapsedTimer clock;
        clock.start();
        while (!mark() && clock.elapsed() < 3000)
            pump(20);
        return clock.elapsed();
    };

    select({170, 110}, {600, 430});
    rest(CodeMarks::kSettleMs + 600);
    check(!button() && !mark(), u"no code in the selection: no 二维码 on the toolbar"_s);
    grab(u"code-none"_s);

    select({170, 110}, {950, 430});
    check(!button(), u"nor before the selection has been read"_s);
    const qint64 took = found();
    settle(window);
    check(button() && mark(), u"a code in it: 二维码 on the toolbar and the button by the code, %1 ms on"_s.arg(took));
    grab(u"code-found"_s);
    if (QQuickItem* by = part(u"captureCodeMark"_s)) { // what it holds, for a picture without the magnifier and the notice of the step back
        mouse(QEvent::MouseMove, middle(by), Qt::NoButton);
        rest(3000);
        grab(u"code-tip"_s);
        mouse(QEvent::MouseMove, {560, 300}, Qt::NoButton);
        settle(window);
    }
    QQuickItem* tableButton = part(u"captureToolbarTable"_s); // one that stands elsewhere without 二维码
    if (!tableButton)
        return finish(window, false);
    const QPointF table = middle(tableButton);

    select({170, 110}, {600, 430});
    rest(CodeMarks::kSettleMs + 600);
    check(!button(), u"another selection without one: gone again"_s);

    select({170, 110}, {950, 430});
    mouse(QEvent::MouseMove, table, Qt::NoButton); // on the toolbar before the code is found
    const QPointer<QQuickItem> under = part(u"captureToolbarTable"_s);
    found();
    settle(window);
    check(mark() && !button() && under && middle(under) != table, u"the pointer on the toolbar: no button comes or goes under it"_s);
    mouse(QEvent::MouseMove, {560, 300}, Qt::NoButton);
    settle(window);
    check(button(), u"it has left: 二维码 is there"_s);

    session.setButtonFamilies(true);
    settle(window);
    check(session.toolbarRows().join(u',').contains(u"ocr+table+formula+qr"), u"同类按钮合在一起: in the reading ones' list"_s);
    return finish(window, ok);
}
int runCaptureTools(const QStringList& args)
{
    if (args.contains(u"--long-panel"_s))
        return runLongPanel(args);
    if (args.contains(u"--collage"_s))
        return runCollage(args);
    if (args.contains(u"--pin-history"_s))
        return runPinHistory(args);
    if (args.contains(u"--edit-window"_s) && args.contains(u"--pin"_s))
        return runEditPin(args);
    if (args.contains(u"--pin-keys"_s))
        return runPinKeys(args);
    if (args.contains(u"--edit-window"_s))
        return runEditWindow(args);
    if (args.contains(u"--key-hints"_s))
        return runKeyHints(args);
    if (args.contains(u"--overlay-pixels"_s))
        return runOverlayPixels(args) + g_warnings;
    if (args.contains(u"--overlay-latency"_s))
        return runOverlayLatency(args) + g_warnings;
    if (args.contains(u"--line"_s))
        return runLine(args) + g_warnings;
    if (args.contains(u"--task-view"_s))
        return runTaskView(args) + g_warnings;
    if (args.contains(u"--start-search"_s))
        return runStartSearch(args) + g_warnings;
    if (args.contains(u"--toolbar-drag"_s) || args.contains(u"--brush"_s) || args.contains(u"--brush-performance"_s)
        || args.contains(u"--arrow-performance"_s))
        return runToolbarDrag(args);
    if (args.contains(u"--shift-aside"_s))
        return runShiftAside(args);
    if (args.contains(u"--families"_s))
        return runFamilies(args);
    if (args.contains(u"--code-button"_s))
        return runCodeButton(args);
    using namespace capture;
    using namespace capture::annot;
    const QDir out(valueAfter(args, kCaptureToolsFlag));
    QDir().mkpath(out.path());
    QImage base(900, 400, QImage::Format_RGB32);
    base.fill(Qt::white);
    QPainter painter(&base);
    painter.setPen(QColor(35, 40, 45));
    QFont font = QGuiApplication::font();
    font.setPixelSize(24);
    painter.setFont(font);
    painter.drawText(40, 48, u"截图标注 · 连续折线、贝塞尔曲线与荧光笔"_s);
    font.setPixelSize(18);
    painter.setFont(font);
    painter.drawText(40, 98, u"矩形荧光笔覆盖一行文字，黑色正文仍然清晰可读。"_s);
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
    // Tapered arrows (#783): straight (solid & hollow), bezier curve, and polyline.
    {
        QImage taperedBase(900, 400, QImage::Format_RGB32);
        taperedBase.fill(Qt::white);
        QPainter tp(&taperedBase);
        tp.setPen(QColor(228, 232, 238));
        for (int gx = 0; gx < 900; gx += 40)
            tp.drawLine(gx, 0, gx, 400);
        for (int gy = 0; gy < 400; gy += 40)
            tp.drawLine(0, gy, 900, gy);
        AnnotationModel taperedModel;
        taperedModel.begin(taperedBase, 1, StyleMemory{});
        taperedModel.setSelection(taperedBase.rect());
        int arrowIndex = -1;
        for (qsizetype i = 0; i < tools().size(); ++i) {
            if (tools()[i].kind == Kind::Arrow) {
                arrowIndex = int(i);
                break;
            }
        }
        taperedModel.setTool(arrowIndex);
        taperedModel.setPanel({{u"lineMode"_s, u"straight"_s}, {u"taperedArrow"_s, true}, {u"width"_s, 6}, {u"color"_s, u"#E53935"_s}});
        const auto pressT = [&](QPoint point) {
            if (!taperedModel.pressFirst(point, {}))
                taperedModel.pressSecond(point, {});
        };
        const auto dragT = [&](QPoint a, QPoint b) {
            pressT(a);
            taperedModel.move(b, {});
            taperedModel.release(b);
        };
        dragT({60, 90}, {320, 60}); // diagonal medium (like PixPin sample)
        taperedModel.escape(false);
        taperedModel.setPanel({{u"width"_s, 4}, {u"color"_s, u"#1E88E5"_s}});
        dragT({60, 150}, {320, 150}); // horizontal thin
        taperedModel.escape(false);
        taperedModel.setPanel({{u"width"_s, 10}, {u"hollowArrow"_s, true}, {u"color"_s, u"#E53935"_s}});
        dragT({60, 230}, {340, 200}); // hollow tapered straight
        taperedModel.escape(false);
        taperedModel.setPanel({{u"lineMode"_s, u"bezier"_s}, {u"width"_s, 6}, {u"hollowArrow"_s, false}, {u"color"_s, u"#43A047"_s}});
        dragT({420, 120}, {820, 80}); // tapered bezier curve (then bend control handle)
        if (!taperedModel.document().items.isEmpty()) {
            const QPoint c1 = taperedModel.document().items.last().points[2].toPoint();
            dragT(c1, c1 + QPoint(0, -65));
        }
        taperedModel.escape(false);
        taperedModel.setPanel({{u"lineMode"_s, u"bezier"_s}, {u"width"_s, 8}, {u"hollowArrow"_s, true}, {u"color"_s, u"#FB8C00"_s}});
        dragT({420, 220}, {820, 180}); // hollow tapered bezier curve
        if (!taperedModel.document().items.isEmpty()) {
            const QPoint c1 = taperedModel.document().items.last().points[2].toPoint();
            dragT(c1, c1 + QPoint(0, -55));
        }
        taperedModel.escape(false);
        taperedModel.setPanel({{u"lineMode"_s, u"polyline"_s}, {u"width"_s, 6}, {u"hollowArrow"_s, false}, {u"color"_s, u"#8E24AA"_s}});
        for (QPoint p : {QPoint(420, 320), QPoint(580, 320), QPoint(620, 270), QPoint(820, 270)}) {
            pressT(p);
            taperedModel.release(p);
        }
        taperedModel.finishPath();
        taperedModel.escape(false);
        taperedModel.setPanel({{u"lineMode"_s, u"straight"_s}, {u"hollowArrow"_s, false}, {u"taperedArrow"_s, true}});
        engine.rootContext()->setContextProperty(u"previewAnnotation"_s, &taperedModel);
        grab(u"arrow-tapered");

        // Double arrows (#811): straight, slanted, dashed, hollow, a short one, bent and curved.
        AnnotationModel doubleModel;
        doubleModel.begin(taperedBase, 1, StyleMemory{});
        doubleModel.setSelection(taperedBase.rect());
        const auto pressD = [&](QPoint point) {
            if (!doubleModel.pressFirst(point, {}))
                doubleModel.pressSecond(point, {});
        };
        const auto drawD = [&](const QVariantMap& panel, const QList<QPoint>& points) {
            doubleModel.escape(false);
            doubleModel.setPanel(panel);
            pressD(points[0]);
            if (points.size() == 2)
                doubleModel.move(points[1], {});
            doubleModel.release(points.size() == 2 ? points[1] : points[0]);
            for (qsizetype i = 1; i < points.size() && points.size() > 2; ++i) {
                pressD(points[i]);
                doubleModel.release(points[i]);
            }
            if (points.size() > 2)
                doubleModel.finishPath();
        };
        doubleModel.setTool(arrowIndex);
        drawD({{u"doubleArrow"_s, true}, {u"width"_s, 4}, {u"color"_s, u"#E53935"_s}}, {{60, 50}, {320, 50}});
        drawD({{u"width"_s, 6}, {u"color"_s, u"#1E88E5"_s}}, {{60, 160}, {320, 100}});
        drawD({{u"lineStyle"_s, u"dashed"_s}, {u"color"_s, u"#8E24AA"_s}}, {{60, 220}, {320, 220}});
        drawD({{u"lineStyle"_s, u"solid"_s}, {u"hollowArrow"_s, true}, {u"width"_s, 16}, {u"color"_s, u"#E53935"_s}}, {{60, 310}, {320, 310}});
        drawD({{u"hollowArrow"_s, false}, {u"width"_s, 6}, {u"color"_s, u"#212121"_s}}, {{360, 50}, {390, 50}});
        drawD({{u"lineMode"_s, u"polyline"_s}, {u"color"_s, u"#43A047"_s}}, {{420, 60}, {580, 60}, {580, 150}, {820, 150}});
        drawD({{u"lineMode"_s, u"bezier"_s}, {u"color"_s, u"#FB8C00"_s}}, {{420, 220}, {560, 300}, {680, 200}, {820, 290}});
        drawD({{u"hollowArrow"_s, true}, {u"width"_s, 10}, {u"color"_s, u"#1E88E5"_s}}, {{420, 320}, {560, 370}, {680, 320}, {820, 370}});
        {
            const auto& items = doubleModel.document().items;
            const bool ok = items.size() == 8 && std::ranges::all_of(items, [](const annot::Item& item) { return item.style.doubleArrow; });
            say(u"double arrows: %1"_s.arg(ok ? u"ok"_s : u"FAIL"_s));
            saved = saved && ok;
        }
        doubleModel.escape(false);
        engine.rootContext()->setContextProperty(u"previewAnnotation"_s, &doubleModel);
        grab(u"arrow-double");

        // Multi-node smooth spline curves (#785): click-by-click S-curve and U-curve
        // arrows (dashed, tapered, hollow) plus a smooth closed spline loop.
        AnnotationModel splineModel;
        splineModel.begin(taperedBase, 1, StyleMemory{});
        splineModel.setSelection(taperedBase.rect());
        const auto clickS = [&](QPoint point) {
            if (!splineModel.pressFirst(point, {}))
                splineModel.pressSecond(point, {});
            splineModel.release(point);
        };
        splineModel.setTool(arrowIndex);
        splineModel.setPanel({{u"lineMode"_s, u"bezier"_s}, {u"lineStyle"_s, u"dashed"_s}, {u"width"_s, 6}, {u"color"_s, u"#E53935"_s}});
        for (QPoint p : {QPoint(60, 50), QPoint(95, 195), QPoint(245, 175), QPoint(325, 310)})
            clickS(p);
        splineModel.finishPath();
        splineModel.escape(false);
        splineModel.setPanel({{u"lineStyle"_s, u"dashed"_s}, {u"width"_s, 6}, {u"color"_s, u"#E53935"_s}});
        for (QPoint p : {QPoint(370, 95), QPoint(545, 110), QPoint(540, 265), QPoint(710, 320), QPoint(785, 220), QPoint(695, 125)})
            clickS(p);
        splineModel.finishPath();
        splineModel.escape(false);
        splineModel.setPanel({{u"taperedArrow"_s, true}, {u"width"_s, 8}, {u"color"_s, u"#1E88E5"_s}});
        for (QPoint p : {QPoint(80, 340), QPoint(180, 260), QPoint(280, 360), QPoint(420, 280)})
            clickS(p);
        splineModel.finishPath();
        splineModel.escape(false);
        splineModel.setPanel({{u"taperedArrow"_s, false}, {u"lineStyle"_s, u"solid"_s}, {u"hollowArrow"_s, true}, {u"width"_s, 8}, {u"color"_s, u"#43A047"_s}});
        for (QPoint p : {QPoint(600, 45), QPoint(700, 90), QPoint(780, 45), QPoint(860, 110)})
            clickS(p);
        splineModel.finishPath();
        engine.rootContext()->setContextProperty(u"previewAnnotation"_s, &splineModel);
        grab(u"arrow-spline");
        engine.rootContext()->setContextProperty(u"previewAnnotation"_s, &model);
    }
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
    bool started = false;
    bool passed = false;
    int completed = 0;
    QString previousClip;
    qint64 previousBytes = 0;
    QObject::connect(recorder, &Recorder::changed, &loop, [&] {
        if (recorder->stage() == Recorder::Recording && !started) {
            started = true;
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
        click("recordingStart");
        return;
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
    // The scale asked for, exactly: not on top of the screen's own. These keep
    // each monitor's own, as the capture runs (GitHub #409); --overlay-pixels
    // unless a scale is asked for (GitHub #510).
    const bool ownScale = args.contains(u"--line"_s) || args.contains(u"--overlay-latency"_s) || args.contains(u"--task-view"_s) || args.contains(u"--start-search"_s) || (args.contains(u"--overlay-pixels"_s) && !args.contains(u"--scale"_s));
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
                             "       WinShunCapture --preview-recording <folder> --renderer d3d11 --auto [--gif] [--clicks]\n"
                             "       WinShunCapture --preview-long-capture <folder> --renderer d3d11 [--auto]\n"
                             "       WinShunCapture --preview-presenter <folder> [--laser] [--scale 2] [--renderer d3d11]\n"
                             "       WinShunCapture --preview-formula <folder> [--components <dir>] [--english|--russian] [--dark] [--scale 1.5]\n"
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
