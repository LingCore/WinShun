// winshun.capture's program (GitHub #138): the screen capture, started by Win顺
// as a plugin. WinShunCapture.exe (stub/main.cpp) puts Win顺's folder on the
// DLL path and calls winshunCaptureMain here: Qt, ONNX Runtime and the OCR
// models are Win顺's own, nothing of them comes with the plugin.

#include "../app/UiLanguage.h"
#include "CaptureApp.h"
#include "CapturePreview.h"
#include "CrashNote.h"
#include "DiagnosticLog.h"
#include "Phosphor.h"
#include "QmlRuntime.h"
#include "PluginShell.h"
#include "PluginWindow.h"
#include "Protocol.h"
#include "RecordingWorker.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/ClipboardTextMime.h"
#include "platform/IniStore.h"
#include "platform/WindowEffects.h"

#include <QGuiApplication>
#include <QJsonObject>
#include <QQuickWindow>
#include <QClipboard>
#include <QStringList>
#include <QTranslator>
#include <QLocale>

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace Qt::StringLiterals;

namespace {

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

} // namespace

extern "C" __declspec(dllexport) int winshunCaptureWorker(const wchar_t* appDirName)
{
    const QString appDir = QString::fromWCharArray(appDirName);
    qInstallMessageHandler(ws::pluginwindow::logToStderrAsUtf8);
    wsplugin::crashnote::install();
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    QCoreApplication::setLibraryPaths({appDir});
    int argc = 1;
    char name[] = "WinShunCaptureWorker";
    char* argv[] = {name, nullptr};
    QGuiApplication app(argc, argv);
    ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
    ws::pluginwindow::useUiFont(ws::pluginwindow::uiFontFile(appDir));
    const QLocale locale(qEnvironmentVariable("WINSHUN_RECORDING_LOCALE", u"zh_CN"_s));
    QTranslator translation;
    ws::uiLanguage::apply(translation, u"capture"_s, locale.name());
    return ws::capture::recording::recordingWorkerMain();
}

extern "C" __declspec(dllexport) int winshunCaptureMain(const wchar_t* appDirName)
{
    const QString appDir = QString::fromWCharArray(appDirName);
    qInstallMessageHandler(ws::pluginwindow::logToStderrAsUtf8);
    wsplugin::crashnote::install(); // where it died, in plugins.log (GitHub #791: an exit code was all there was)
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
    capture.engine().addImageProvider(u"winshunicon"_s, new ws::pluginwindow::AppIcon(appDir + u"/WinShun.exe"_s));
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
    wsplugin::crashnote::install();
    _setmaxstdio(8192);
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    const QStringList args = ws::pluginwindow::arguments();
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
    ws::pluginwindow::useUiFont(ws::pluginwindow::uiFontFile(appDir));
    ws::phosphor::loadFonts();
    return preview::run(args);
}
