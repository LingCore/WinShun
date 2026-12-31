// The previews' start and what they all use; each mode is in a file of its own: PreviewPlugins.cpp, PreviewSettings.cpp,
// PreviewResults.cpp (with PreviewSearch.cpp, PreviewPanel.cpp, PreviewClipboard.cpp, PreviewDropPie.cpp) and PreviewRuntime.cpp.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "PluginUiPreview.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "UiFont.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "CommandLine.h"
#include "Settings.h"
#include "SettingsSyncFiles.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "Secrets.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QLinearGradient>
#include <QSurfaceFormat>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QEventLoop>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QStyleHints>
#include <QTimer>
#include <QTranslator>
#include <QUuid>

#include <windows.h>
#include <dwmapi.h>
#include <dbt.h>
#include <winioctl.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>
#include <functional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

QtMessageHandler g_previous = nullptr;

} // namespace

void say(const QString& line)
{
    std::fprintf(stderr, "%s\n", qUtf8Printable(line));
    if (g_logPath.isEmpty())
        return;
    QFile file(g_logPath);
    if (file.open(QIODevice::Append | QIODevice::Text))
        file.write((line + u'\n').toUtf8());
}

namespace {

bool madeUpProgramIcon(const QString& message)
{
    return message.startsWith(u"Icons: Windows has no picture for ")
        && std::ranges::any_of(g_madeUpPrograms, [&](const QString& path) { return message.contains(path); });
}

void countWarnings(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    const bool offscreenSizeHint = QGuiApplication::platformName() == u"offscreen"
        && message == u"This plugin does not support propagateSizeHints()";
    const bool slow = message.startsWith(u"WinShun: new rows "); // how long a list took: the tests run side by side
    if (!offscreenSizeHint && !slow && !madeUpProgramIcon(message)
        && (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg))
        ++g_warnings;
    if (g_previous)
        g_previous(type, context, message);
    say((type == QtDebugMsg || type == QtInfoMsg ? u""_s : u"WARNING: "_s) + message);
}

} // namespace

QString valueAfter(const QStringList& args, QStringView flag, const QString& fallback)
{
    const qsizetype at = args.indexOf(flag);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : fallback;
}

void systemMouse(QWindow* window, QEvent::Type type, QPointF at)
{
    static int timestamp = 0;
    timestamp += type == QEvent::MouseButtonRelease ? 1000 : 16; // a press after a release is no double click
    const Qt::MouseButtons buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    qt_handleMouseEvent(window, at, window->mapToGlobal(at), buttons, type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
        type, Qt::NoModifier, timestamp);
}

void settle(QQuickWindow* window, int passes)
{
    QPointer<QQuickWindow> liveWindow(window);
    if (!liveWindow)
        return;
    keepRendering(window);
    for (int pass = 0; pass < passes; ++pass) {
        window->contentItem()->setSize(QSizeF(window->width(), window->height()));
        pump(200);
        if (!liveWindow)
            return; // a queued close must not leave the probe grabbing a deleted window
        (void)window->grabWindow();
        if (window->contentItem()->height() == window->height() && pass > 0)
            break;
    }
}

void writeTree(QQuickWindow* window, const QString& path)
{
    QFile tree(path);
    if (!tree.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return;
    std::function<void(QQuickItem*, int)> walk = [&](QQuickItem* item, int depth) {
        if (depth > 14)
            return;
        const QString name = QString::fromLatin1(item->metaObject()->className()).section(u'_', 0, 0);
        tree.write(u"%1%2 x=%3 y=%4 w=%5 h=%6 iw=%7 ih=%8%9\n"_s.arg(QString(depth * 2, u' '), name).arg(item->x()).arg(item->y())
                       .arg(item->width()).arg(item->height()).arg(item->implicitWidth()).arg(item->implicitHeight())
                       .arg(item->isVisible() ? QString() : u" (hidden)"_s)
                       .toUtf8());
        for (QQuickItem* child : item->childItems())
            walk(child, depth + 1);
    };
    walk(window->contentItem(), 0);
}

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

QRect cropPixels(QQuickWindow* window, const QRectF& crop)
{
    const qreal dpr = window->devicePixelRatio();
    return QRectF(crop.topLeft() * dpr, crop.size() * dpr).toAlignedRect();
}

bool saveGrab(QQuickWindow* window, const QString& path, const QRectF& crop)
{
    QImage image = window->grabWindow();
    if (!crop.isEmpty() && !image.isNull())
        image = image.copy(cropPixels(window, crop).intersected(image.rect()));
    if (g_edges)
        writeEdges(window, path + u".edges.txt"_s);
    const bool saved = !image.isNull() && image.save(path, "PNG");
    say(u"%1 %2 %3x%4"_s.arg(saved ? u"saved"_s : u"NOT saved"_s, path).arg(image.width()).arg(image.height()));
    return saved;
}

bool showInPreview(FilePreview& preview, const FilePreview::Item& item)
{
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 10'000) {
        if (!preview.isShowing(item.path))
            preview.show(item);
        pump(10);
        if (!preview.isShowing(item.path) || preview.reading() || !preview.window() || !preview.window()->isVisible())
            continue;
        pump(250);
        if (preview.isShowing(item.path) && !preview.reading())
            return true;
    }
    return false;
}

void armWatchdog(QTimer& watchdog, int seconds)
{
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, [seconds] {
        say(u"timeout: gave up after %1 s"_s.arg(seconds));
        std::_Exit(5);
    });
    watchdog.start(seconds * 1000);
}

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
    keepRendering(window);
}

void keepWindowsUnseen()
{
    static constexpr auto cloak = [](HWND window) {
        const BOOL on = TRUE;
        ::DwmSetWindowAttribute(window, DWMWA_CLOAK, &on, sizeof on);
    };
    struct Filter final : QAbstractNativeEventFilter {
        bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override
        {
            const MSG* msg = static_cast<MSG*>(message);
            if (msg->message == WM_WINDOWPOSCHANGING && !(::GetWindowLongPtrW(msg->hwnd, GWL_STYLE) & WS_CHILD))
                cloak(msg->hwnd);
            return false;
        }
    };
    static Filter filter;
    QCoreApplication::instance()->installNativeEventFilter(&filter);
    // One that uncloaks itself with its first frame (WindowPlacer) is cloaked again.
    ::SetWinEventHook(EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr,
        [](HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
            if (object == OBJID_WINDOW)
                cloak(window);
        },
        ::GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
}

int finish(QQuickWindow* window, bool saved, QObject* controller)
{
    window->hide();
    delete window;
    delete controller; // stop profile watchers before removing their directories
    say(u"%1 warning(s)"_s.arg(g_warnings));
    return saved ? std::min(g_warnings, 100) : 4;
}

QObject* named(QQuickWindow* window, const char* id)
{
    QQmlContext* context = qmlContext(window);
    QObject* object = context ? context->objectForName(QString::fromLatin1(id)) : nullptr;
    if (!object)
        qWarning("preview: no item '%s' in SettingsWindow.qml", id);
    return object;
}

QQuickItem* visualNamed(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name)
        return root;
    for (QQuickItem* child : root->childItems()) {
        if (QQuickItem* found = visualNamed(child, name))
            return found;
    }
    return nullptr;
}

qint64 longestBlock(int ms, const std::function<bool()>& until, qint64* took)
{
    QElapsedTimer clock;
    clock.start();
    qint64 last = 0;
    qint64 longest = 0;
    QEventLoop loop; // let deleteLater run between pages, as in the application
    QTimer tick;
    tick.setTimerType(Qt::PreciseTimer);
    tick.setInterval(1);
    QObject::connect(&tick, &QTimer::timeout, [&] {
        const qint64 now = clock.elapsed();
        longest = std::max(longest, now - last);
        last = now;
        if (now >= ms || until())
            loop.quit();
    });
    if (!until()) {
        tick.start();
        loop.exec();
    }
    if (took)
        *took = clock.elapsed();
    return longest;
}

QString previewLanguage(const QStringList& args)
{
    if (args.contains(u"--russian"_s))
        return u"ru"_s;
    if (args.contains(u"--traditional"_s))
        return u"zh_TW"_s;
    return args.contains(u"--english"_s) ? u"en"_s : u"zh"_s;
}

void applyPreviewLanguage(QTranslator& translator, const QStringList& args)
{
    const QString language = previewLanguage(args);
    if (language == u"zh")
        return;
    uiLanguage::apply(translator, u"winshun"_s, language);
    QGuiApplication::setApplicationDisplayName(App::tr("Win顺"));
}

QQuickItem* shownNamed(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name && root->isVisible())
        return root;
    for (QQuickItem* child : root->childItems()) {
        if (QQuickItem* found = shownNamed(child, name))
            return found;
    }
    return nullptr;
}

namespace {

// ---- --preview-ai-cards -----------------------------------------------------------------

} // namespace

int runAiCards(const QStringList& args)
{
    const QDir out(valueAfter(args, kAiCardsFlag));
    QQmlApplicationEngine engine;
    const auto change = [](const QString& title, const QString& oldText, const QString& newText, bool askAlways = false,
                            const QString& diff = {}, const QString& effect = u"now"_s) {
        return QVariantMap{{u"key"_s, u"Preview/"_s + title}, {u"title"_s, title}, {u"old_text"_s, oldText}, {u"new_text"_s, newText},
            {u"diff_text"_s, diff}, {u"is_list"_s, !diff.isEmpty()}, {u"ask_always"_s, askAlways}, {u"changed"_s, true}, {u"effect"_s, effect}};
    };
    const QVariantList few {
        change(u"启动器热键"_s, u"双击 Ctrl"_s, u"Alt+Space"_s),
        change(u"搜索结果排序"_s, u"最匹配"_s, u"最近修改"_s),
        change(u"不索引的文件夹"_s, {}, {}, false, u"+ node_modules, .git / − Downloads"_s),
    };
    QVariantList many = few;
    many << change(u"开机自启"_s, u"关"_s, u"开"_s, true)
         << change(u"用 Win+V 打开剪贴板历史"_s, u"关"_s, u"开"_s, false, {}, u"explorer_restart"_s)
         << change(u"剪贴板保留条数"_s, u"1000"_s, u"5000"_s)
         << change(u"网站搜索"_s, {}, {}, true, u"+ gh（GitHub 搜索）"_s);

    bool saved = true;
    const auto card = [&](const QString& name, const QString& reason, const QVariantList& items, bool askAlways) {
        auto* frame = new WindowFrame(false, &engine);
        QQmlComponent component(&engine, u"WinShun"_s, u"SettingsConfirm"_s);
        QObject* object = component.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(frame)}, {u"client"_s, u"Claude Desktop"_s},
            {u"reason"_s, reason}, {u"items"_s, items}, {u"askAlways"_s, askAlways}});
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            say(component.errorString());
            delete object;
            saved = false;
            return;
        }
        showOffScreen(window);
        settle(window);
        pump(300);
        saved = saveGrab(window, out.filePath(name)) && saved;
        window->hide();
        delete window;
    };
    card(u"confirm.png"_s, u"你说想换一个顺手的热键，并且别让下载文件夹出现在搜索里。"_s, few, false);
    card(u"confirm-always.png"_s,
        u"用户说这台电脑常处理代码，希望开机就能用，剪贴板也想用 Win+V；顺便把常用的几项都调好：排序、热键、不索引的文件夹，以及网站搜索里加 GitHub。这一句故意写得很长，看看超过三行时会不会被截断，而不是把窗口撑得很高。"_s,
        many, true);

    const auto notice = [&](const QString& name, bool undone) {
        auto* frame = new WindowFrame(false, &engine);
        auto* host = new QObject(&engine);
        QQmlComponent component(&engine, u"WinShun"_s, u"SettingsNotice"_s);
        QObject* object = component.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(frame)}, {u"host"_s, QVariant::fromValue(host)}});
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            say(component.errorString());
            delete object;
            saved = false;
            return;
        }
        showOffScreen(window);
        const QVariantMap batch {{u"id"_s, 1}, {u"client"_s, u"Claude Desktop"_s}, {u"count"_s, 6},
            {u"explorerRestart"_s, true}, {u"items"_s, many.mid(0, 6)}};
        QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, batch));
        if (undone) {
            window->setProperty("outcome", u"已撤销"_s);
            window->setProperty("outcomeOk", true);
        }
        settle(window);
        pump(300);
        saved = saveGrab(window, out.filePath(name)) && saved;
        window->hide();
        delete window;
    };
    notice(u"notice.png"_s, false);
    notice(u"notice-undone.png"_s, true);
    say(u"%1 warning(s)"_s.arg(g_warnings));
    return saved ? std::min(g_warnings, 100) : 4;
}

QVariant evaluateIn(QQuickWindow* window, const QString& expression)
{
    QQmlExpression e(qmlContext(window), window, expression);
    QVariant value = e.evaluate();
    if (e.hasError()) {
        qWarning().noquote() << u"settings reopen: %1: %2"_s.arg(expression, e.error().toString());
        return {};
    }
    if (value.metaType() == QMetaType::fromType<QJSValue>())
        value = value.value<QJSValue>().toVariant();
    return value;
}

void note(const QString& line)
{
    say(line);
}

void prepare(const QStringList& args)
{
    if (args.contains(u"--composited-frame"_s))
        win::useCompositedFramesForPreview();
    if (args.contains(kRuntimeFlag))
        qputenv("QT_D3D_NO_VBLANK_THREAD", "1"); // the production startup's renderer setting
    const bool resultsMode = args.contains(kResultsFlag);
    const QString folder = valueAfter(args,
        args.contains(kRuntimeFlag) ? kRuntimeFlag
            : resultsMode ? kResultsFlag
            : args.contains(kAiCardsFlag) ? kAiCardsFlag
            : args.contains(kPluginUiFlag) ? kPluginUiFlag
            : kSettingsFlag);
    if (!folder.isEmpty()) {
        QDir().mkpath(folder);
        g_logPath = QDir(folder).filePath(u"preview.log"_s);
    } else {
        g_logPath = valueAfter(args, kPluginsFlag) + u".log"_s;
    }
    QFile::remove(g_logPath);
    say(u"preparing"_s);
    // The scale asked for, exactly: not on top of the screen's own. A live
    // runtime probe without --scale keeps the screen's, as the app does.
    if (!(args.contains(kRuntimeFlag) && args.contains(u"--live"_s) && !args.contains(u"--scale"_s))) {
        qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
        qputenv("QT_SCALE_FACTOR", valueAfter(args, u"--scale", u"1"_s).toLatin1());
    }
    const bool webForm = args.contains(u"--web-form"_s);
    // The window as the desktop shows it, unless --renderer software.
    const bool nativeWeb = (webForm || args.contains(kPluginsFlag) || args.contains(QString(kSettingsFlag)) || args.contains(kAiCardsFlag)
        || args.contains(kPluginUiFlag) || args.contains(kRuntimeFlag))
        && valueAfter(args, u"--renderer") != u"software";
    if (nativeWeb)
        qputenv("QSG_RHI_BACKEND", "d3d11");
    if (resultsMode || nativeWeb)
        qunsetenv("QT_QUICK_BACKEND"); // the same native text path as the launcher
    else
        qputenv("QT_QUICK_BACKEND", "software"); // renders without a window on screen
    qputenv("QT_QPA_PLATFORM", resultsMode || nativeWeb ? "windows:fontengine=freetype" : "windows:fontengine=gdi");
    if (args.contains(u"--preview-interactions"_s) || (args.contains(u"--archive-preview"_s) && !args.contains(u"--file"_s))
        || ((args.contains(u"--audio-preview"_s) || args.contains(u"--pdf-preview"_s)) && valueAfter(args, u"--renderer") != u"d3d11")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_QUICK_BACKEND", "software");
        qputenv("QT_QPA_FONTDIR", qgetenv("WINDIR") + "/Fonts");
    }
    if (args.contains(u"--pdf-preview"_s) && valueAfter(args, u"--renderer") != u"d3d11") { // windows of the size they have on a real screen: its own is 800 x 800
        QDir::setCurrent(QDir::tempPath()); // the platform takes no colon in its file's name
        QFile screen(u"WinShun-preview-screen.json"_s);
        if (screen.open(QIODevice::WriteOnly)) {
            screen.write(R"({"screens": [{"name": "screen", "x": 0, "y": 0, "width": 2560, "height": 1440, "logicalDpi": 96, "dpr": 1}]})");
            qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + screen.fileName().toUtf8());
        }
    }
    // Nothing of the user's is read or written: a profile folder of its own.
    Settings::useProfile(QDir::temp().filePath(u"WinShun-preview-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8)));
}

// --glass: a picture does not hold what DWM blurs behind a see-through window,
// so lay each over a made-up blurred desktop: whatever hides it is solid.
static void layOnStandInDesktop(const QString& folder)
{
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    for (const QFileInfo& file : QDir(folder).entryInfoList({u"*.png"_s}, QDir::Files)) {
        const QImage grabbed(file.filePath());
        if (grabbed.isNull() || !grabbed.hasAlphaChannel())
            continue;
        QImage desktop(grabbed.size(), QImage::Format_RGB32);
        QLinearGradient colours(0, 0, grabbed.width(), grabbed.height());
        colours.setColorAt(0, dark ? QColor(u"#1E4A5C"_s) : QColor(u"#8FD6EA"_s));
        colours.setColorAt(0.55, dark ? QColor(u"#232B52"_s) : QColor(u"#B9D7F2"_s));
        colours.setColorAt(1, dark ? QColor(u"#5A2A3C"_s) : QColor(u"#F2A99C"_s));
        QPainter painter(&desktop);
        painter.fillRect(desktop.rect(), colours);
        painter.drawImage(0, 0, grabbed);
        painter.end();
        desktop.save(file.filePath(), "PNG");
    }
}

int run(const QStringList& args)
{
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    const bool settingsMode = args.contains(kSettingsFlag);
    const bool resultsMode = args.contains(kResultsFlag);
    const bool cardsMode = args.contains(kAiCardsFlag);
    const bool pluginUiMode = args.contains(kPluginUiFlag);
    const bool runtimeMode = args.contains(kRuntimeFlag);
    // --style fluent|brand|tactile|liquid: every preview in that 界面风格.
    SystemTheme::setUiStyle(valueAfter(args, u"--style", u"fluent"_s));
    // --seasonal auto|off|christmas|spring: seasonal search-bar decorations in previews (off by default for deterministic tests).
    SystemTheme::setSeasonalMode(valueAfter(args, u"--seasonal", u"off"_s));
    SystemTheme::setSeasonalFullTheme(args.contains(u"--seasonal-full"_s));
    // QML singletons may still watch components/ after the window and its
    // controller are gone. Clean up only after the preview's engine unwinds.
    const QString profile = Settings::profile();
    const auto cleanup = qScopeGuard([profile, runtimeMode] {
        const QFileInfo folder(profile);
        if (!runtimeMode && folder.fileName().startsWith(u"WinShun-preview-")
            && QDir::cleanPath(folder.absolutePath()).compare(QDir::cleanPath(QDir::tempPath()), Qt::CaseInsensitive) == 0)
            QDir(profile).removeRecursively();
    });
    if (valueAfter(args, runtimeMode ? kRuntimeFlag : resultsMode ? kResultsFlag : cardsMode ? kAiCardsFlag : pluginUiMode ? kPluginUiFlag : settingsMode ? kSettingsFlag : kPluginsFlag).isEmpty()) {
        std::fprintf(stderr, "usage: WinShun --preview-plugins <file.png> [--dark] [--scale 1.5] [--dialog | --dialog-allow | --dialog-aside] [--updates] [--log-many] [--page ai] [--elevated] [--open]\n"
                             "       WinShun --preview-settings <folder> [--english | --russian | --traditional] [--dark] [--scale 1.5] [--tree] [--edges] [--renderer d3d11] [--builtins] [--open]\n");
        return 2;
    }
    g_previous = qInstallMessageHandler(countWarnings);
    // A script can read the foreground during the normal 120 ms fade-out.
    if (!runtimeMode || !args.contains(u"--live"_s) || !args.contains(u"--normal-animations"_s))
        hurryAnimations();
    QGuiApplication::styleHints()->setCursorFlashTime(0); // a caret that blinks makes two pictures of one state
    g_edges = args.contains(u"--edges"_s) || args.contains(u"--tree"_s);
    QGuiApplication::styleHints()->setColorScheme(args.contains(u"--dark"_s) ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    if (QGuiApplication::platformName() == u"offscreen") // which keeps no colour scheme of its own
        SystemTheme::setDarkForPreview(args.contains(u"--dark"_s));
    // --glass [--glass-levels 透明程度,卡片清晰度]: the windows see-through as a
    // user has them, and every picture of the run over a stand-in desktop.
    const bool glass = args.contains(u"--glass"_s);
    QTimer seeThrough; // a preview's window never has the focus: as when just opened
    if (glass) {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setAlphaBufferSize(8);
        QSurfaceFormat::setDefaultFormat(format);
        const QStringList levels = valueAfter(args, u"--glass-levels", u"50,50"_s).split(u',');
        SystemTheme::setGlassAppearance(levels.value(0).toInt(), levels.value(1).toInt());
        QObject::connect(&seeThrough, &QTimer::timeout, [] {
            for (QWindow* window : QGuiApplication::allWindows()) {
                if (window->property("arriving").isValid())
                    window->setProperty("arriving", true);
            }
        });
        seeThrough.start(50);
    }
    SystemTheme::setBackdropAvailable(glass); // else plain colours, as a window without Mica
    const int code = runtimeMode ? runRuntime(args) : resultsMode ? runResults(args) : cardsMode ? runAiCards(args) : pluginUiMode ? runPluginUi(args) : settingsMode ? runSettings(args) : runPlugins(args);
    if (glass && (resultsMode || settingsMode || cardsMode || pluginUiMode))
        layOnStandInDesktop(valueAfter(args, resultsMode ? kResultsFlag : cardsMode ? kAiCardsFlag : pluginUiMode ? kPluginUiFlag : settingsMode ? kSettingsFlag : kPluginsFlag));
    return code;
}

} // namespace ws::preview

#pragma optimize("", on)
