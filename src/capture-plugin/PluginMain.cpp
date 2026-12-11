// winshun.capture's program (GitHub #138): the screen capture, started by Win顺
// as a plugin. WinShunCapture.exe (stub/main.cpp) puts Win顺's folder on the
// DLL path and calls winshunCaptureMain here: Qt, ONNX Runtime and the OCR
// models are Win顺's own, nothing of them comes with the plugin.

#include "CaptureApp.h"
#include "CapturePreview.h"
#include "DiagnosticLog.h"
#include "FontFile.h"
#include "Phosphor.h"
#include "QmlRuntime.h"
#include "PluginShell.h"
#include "Protocol.h"
#include "RecordingWorker.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/ClipboardTextMime.h"
#include "platform/IniStore.h"
#include "platform/WindowEffects.h"

#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonObject>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QClipboard>
#include <QStringList>
#include <QTranslator>
#include <QLocale>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace Qt::StringLiterals;

namespace {

// Win顺's UI font (main.cpp, applyUiFont): Alibaba PuHuiTi from its fonts\,
// read as data when the path is outside the ANSI code page (FreeType opens
// files through the C runtime).
void applyUiFont(const QString& appDir)
{
    const QString fontDir = appDir + u"/fonts/"_s;
    bool ascii = true;
    for (const QChar c : fontDir)
        ascii = ascii && c.unicode() < 128;
    QString family;
    for (const QString& file : {u"AlibabaPuHuiTi-3-55-Regular.ttf"_s}) {
        int id = -1;
        if (ascii) {
            id = QFontDatabase::addApplicationFont(fontDir + file);
        } else {
            id = ws::addFontFromFile(fontDir + file);
        }
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        if (family.isEmpty() && !families.isEmpty())
            family = families.first();
    }
    if (family.isEmpty()) {
        qWarning("UI font: nothing loaded from %s, using the system font", qUtf8Printable(QDir::toNativeSeparators(fontDir)));
        return;
    }
    QFont font(family);
    font.setHintingPreference(QFont::PreferVerticalHinting); // vertical only: full hinting moves glyphs sideways
    QGuiApplication::setFont(font);
}

// The program's icon in the title bars: Win顺's, read from WinShun.exe.
class AppIcon : public QQuickImageProvider {
public:
    explicit AppIcon(QString exe)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_exe(std::move(exe))
    {
    }
    QImage requestImage(const QString&, QSize* size, const QSize& requested) override
    {
        const int side = requested.isValid() ? std::max(requested.width(), requested.height()) : 32;
        HICON icon = nullptr;
        ::SHDefExtractIconW(reinterpret_cast<LPCWSTR>(m_exe.utf16()), 0, 0, &icon, nullptr, MAKELONG(side, 0));
        QImage image;
        if (icon) {
            image = QImage::fromHICON(icon);
            ::DestroyIcon(icon);
        }
        if (size)
            *size = image.size();
        return image;
    }

private:
    const QString m_exe;
};

// Qt's D3D11 swap chain waits up to a second at the start of every frame
// for DWM to take one of the last two (main.cpp), which it does as it
// composes the screen: a cloaked window's frames give it nothing to compose
// (the pin editor draws up to four cloaked before it shows, the presenter's
// ink one, an editor or overlay two as it closes), nor do those of one off
// every screen. The GUI thread waits with the render thread.
void dontWaitForDwm()
{
    if (!qEnvironmentVariableIsSet("QT_D3D_MAX_FRAME_LATENCY"))
        qputenv("QT_D3D_MAX_FRAME_LATENCY", "0");
}

// Qt's messages to stderr, in UTF-8: without a console Qt gives them to
// OutputDebugString, and none reached the log. Win顺 logs the plugin's
// stderr (plugins.log), the plugin its recording worker's (RecordingWorker).
// Debug messages stay out.
void logToStderrAsUtf8(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    if (type == QtDebugMsg)
        return;
    const HANDLE err = ::GetStdHandle(STD_ERROR_HANDLE);
    if (!err || err == INVALID_HANDLE_VALUE)
        return;
    const QByteArray line = qFormatLogMessage(type, context, text).toUtf8() + '\n';
    DWORD put = 0;
    ::WriteFile(err, line.constData(), static_cast<DWORD>(line.size()), &put, nullptr);
}

} // namespace

extern "C" __declspec(dllexport) int winshunCaptureWorker(const wchar_t* appDirName)
{
    const QString appDir = QString::fromWCharArray(appDirName);
    qInstallMessageHandler(logToStderrAsUtf8);
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    QCoreApplication::setLibraryPaths({appDir});
    int argc = 1;
    char name[] = "WinShunCaptureWorker";
    char* argv[] = {name, nullptr};
    QGuiApplication app(argc, argv);
    ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
    applyUiFont(appDir);
    const QLocale locale(qEnvironmentVariable("WINSHUN_RECORDING_LOCALE", u"zh_CN"_s));
    QLocale::setDefault(locale);
    QTranslator translation;
    if (locale.language() == QLocale::Russian && translation.load(u":/i18n/capture_ru.qm"_s))
        QCoreApplication::installTranslator(&translation);
    else if (locale.language() == QLocale::English && translation.load(u":/i18n/capture_en.qm"_s))
        QCoreApplication::installTranslator(&translation);
    return ws::capture::recording::recordingWorkerMain();
}

extern "C" __declspec(dllexport) int winshunCaptureMain(const wchar_t* appDirName)
{
    const QString appDir = QString::fromWCharArray(appDirName);
    qInstallMessageHandler(logToStderrAsUtf8);
    _setmaxstdio(8192); // FreeType's font faces, one C runtime stream each (main.cpp, raiseStreamLimit)
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    // High QoS, as TypeToSearch's hook thread: what the plugin does is asked
    // for there and then (a hotkey, the tray menu), but with no window of its
    // own in front Windows puts its threads at Low QoS. On a busy computer
    // the settings window's first opening (0.85 s of the GUI thread) then
    // waited 5 s ready to run, 4.7 s of it at Low QoS, showing 无响应
    // (traced 2026-11-04). With every core kept busy it showed after 9–11 s,
    // already 无响应; at High QoS after 1.2–2.8 s, answering. Idle, the
    // plugin uses no CPU to speak of.
    PROCESS_POWER_THROTTLING_STATE throttling {PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0};
    ::SetProcessInformation(::GetCurrentProcess(), ProcessPowerThrottling, &throttling, sizeof throttling);

    // The host's initialize first: how Win顺 draws (its renderer, its look).
    QByteArray rest;
    const std::optional<QJsonObject> first = ws::captureplugin::Protocol::readFirst(&rest);
    if (!first || first->value(u"method"_s).toString() != u"initialize") {
        std::fputs("winshun.capture: the first message was not initialize\n", stderr);
        return 2;
    }
    const QJsonObject params = first->value(u"params"_s).toObject();
    QJsonObject appearance = params.value(u"appearance"_s).toObject();
    if (!appearance.contains(u"locale"_s))
        appearance.insert(u"locale"_s, params.value(u"locale"_s).toString(u"zh"_s));
    const bool software = appearance.value(u"renderer"_s).toString() == u"software";

    QCoreApplication::setLibraryPaths({appDir}); // platforms\qwindows.dll and the rest, Win顺's
    // The font engine as Win顺 has it (main.cpp): FreeType, GDI for the software renderer.
    qputenv("QT_QPA_PLATFORM", software ? "windows:fontengine=gdi" : "windows:fontengine=freetype");
    qputenv("QT_D3D_NO_VBLANK_THREAD", "1");
    dontWaitForDwm();
    ws::qmlruntime::prepare();
    QCoreApplication::setOrganizationName(u"WinShun"_s);
    QCoreApplication::setApplicationName(u"WinShun"_s);
    int argc = 1;
    char name[] = "WinShunCapture";
    char* argv[] = {name, nullptr};
    QGuiApplication app(argc, argv);
    ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
    qunsetenv("QT_QPA_PLATFORM");
    QGuiApplication::setApplicationDisplayName(u"Win顺"_s);
    QGuiApplication::setQuitOnLastWindowClosed(false);
    QGuiApplication::clipboard()->blockSignals(true); // see main.cpp: no reading the clipboard on every change
    QQuickWindow::setGraphicsApi(software ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    ws::SystemTheme::setBackdropAvailable(!software && ws::win::backdropSupported());
    // UI and icon fonts (Alibaba PuHuiTi + Phosphor) are loaded lazily by
    // CaptureApp::ensureUiFonts() on first UI use so an unused background run
    // avoids mapping font files and building FreeType caches.
    ws::WindowFrame::setIcon(u"image://winshunicon/app"_s);

    const QString dataDir = params.value(u"dataDir"_s).toString(qEnvironmentVariable("WS_DATA_DIR"));
    ws::diagnostics::initialize(dataDir); // the capture's journal (capture-stall, long-capture), in its own folder

    ws::captureplugin::Protocol protocol(rest);
    ws::captureplugin::setShellProtocol(&protocol);
    ws::captureplugin::CaptureApp capture(protocol, appDir, dataDir);
    capture.engine().addImageProvider(u"winshunicon"_s, new AppIcon(QDir::toNativeSeparators(appDir + u"/WinShun.exe"_s)));
    protocol.respond(first->value(u"id"_s), QJsonObject {{u"protocolVersion"_s, u"1"_s}, {u"name"_s, u"winshun.capture"_s}});
    capture.start(appearance, params.value(u"capabilities"_s).toObject().value(u"hostHotkeys"_s).toBool());
    const int code = app.exec();
    ws::ini::flush(std::chrono::seconds(5)); // capture.ini, state.ini: written on their own thread
    return code;
}

// A preview (CapturePreview.h): WinShunCapture.exe --preview-… with
// --app-dir <Win顺's folder>, for checking the capture without Win顺.
extern "C" __declspec(dllexport) int winshunCapturePreview(const wchar_t* appDirName)
{
    const QString appDir = QString::fromWCharArray(appDirName);
    _setmaxstdio(8192);
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    QStringList args;
    int count = 0;
    if (LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i)
            args.push_back(QString::fromWCharArray(wide[i]));
        ::LocalFree(wide);
    }
    namespace preview = ws::captureplugin::preview;
    if (!preview::wanted(args))
        return 2;
    preview::prepare(args);
    // The preview's exe lives in the plugin folder, while all Qt imports
    // live with the host. Cover every preview engine, as CaptureApp does.
    if (::_wputenv_s(L"QML_IMPORT_PATH", (appDir + u"/qml"_s).toStdWString().c_str()) != 0)
        return 3;
    QCoreApplication::setLibraryPaths({appDir});
    dontWaitForDwm(); // as the capture runs
    QCoreApplication::setOrganizationName(u"WinShun"_s);
    QCoreApplication::setApplicationName(u"WinShun"_s);
    int argc = 1;
    char name[] = "WinShunCapture";
    char* argv[] = {name, nullptr};
    QGuiApplication app(argc, argv);
    ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
    QGuiApplication::setApplicationDisplayName(u"Win顺"_s);
    preview::note(u"loading the font"_s);
    applyUiFont(appDir);
    ws::phosphor::loadFonts();
    return preview::run(args);
}
