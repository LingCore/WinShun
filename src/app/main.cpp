#include "PluginStorage.h"
#include "UiLanguage.h"
#include <QScopeGuard>
#include "UiFont.h"
#include "App.h"
#include "ClipboardDisplay.h"
#include "ContextMenuGuard.h"
#include "DiagnosticLog.h"
#include "Diagnostics.h"
#include "FileIconProvider.h"
#include "DisplayDiagnostics.h"
#include "DisplayProfile.h"
#include "DropPieHelper.h"
#include "Backup.h"
#include "ClipBackupFiles.h"
#include "Migration.h"
#include "Phosphor.h"
#include "probes/Preview.h"
#include "QmlRuntime.h"
#include "RepeatFilter.h"
#include "ScoopInstall.h"
#include "Settings.h"
#include "StartupAccess.h"
#include "platform/ClipboardTextMime.h"
#include "platform/CrashRecord.h"
#include "platform/ExitWatch.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "UninstallCleanup.h"
#include "UpdatePackage.h"
#include "WindowFrame.h"
#include "SettingsCommand.h"
#include "SystemCatalog.h"
#include "platform/MessageWindow.h"
#include "platform/PreviewHelper.h"
#include "platform/ReadAhead.h"
#include "platform/Shell.h"
#include "platform/ThreadQos.h"
#include "platform/WinV.h"
#include "Version.h"

#include <QClipboard>
#include <QCommandLineParser>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <mutex>
#include <string_view>

using namespace Qt::StringLiterals;

namespace {

QtMessageHandler g_defaultHandler = nullptr;
// After App (including the runners and backup worker) has stopped, still
// holding the single-instance mutex. The shell owns the progress window's
// message loop since the Qt event loop has already returned.
void movePlugins(const QString& target, const QString& language)
{
    using ws::pluginstorage::Result;
    QTranslator translator;
    ws::uiLanguage::apply(translator, u"winshun"_s, language);
    const bool initialized = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    const auto release = qScopeGuard([&] { if (initialized) ::CoUninitialize(); });
    IProgressDialog* dialog = nullptr;
    const QString title = QCoreApplication::translate("PluginStorage", "正在迁移并校验插件和数据…");
    if (SUCCEEDED(::CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        dialog->SetTitle(L"Win顺");
        dialog->SetLine(1, qUtf16Printable(title), FALSE, nullptr);
        dialog->StartProgressDialog(nullptr, nullptr, PROGDLG_NOCANCEL | PROGDLG_NOTIME, nullptr);
    }
    const auto result = ws::pluginstorage::move(ws::Settings::dataDir(), target, [&](int progress) {
        if (dialog)
            dialog->SetProgress(progress, 100);
    });
    if (dialog) {
        dialog->StopProgressDialog();
        dialog->Release();
    }
    ws::diagnostics::record(u"plugin-storage-move"_s, {{u"result"_s, int(result)}});
    if (result == Result::Ok)
        return;
    qWarning("Plugin storage move: stage %d", int(result));
    QString reason;
    switch (result) {
    case Result::Conflict:
        reason = QCoreApplication::translate("PluginStorage", "目标位置冲突。请选择其他文件夹。");
        break;
    case Result::Space:
        reason = QCoreApplication::translate("PluginStorage", "目标磁盘空间不足。");
        break;
    case Result::Cleanup:
        reason = QCoreApplication::translate("PluginStorage", "已迁移，但原目录有文件未能清理。请检查文件占用和权限。");
        break;
    default:
        reason = QCoreApplication::translate("PluginStorage", "无法复制或校验。请检查文件占用、目录链接和写入权限。");
        break;
    }
    if (result != Result::Cleanup)
        reason += u'\n' + QCoreApplication::translate("PluginStorage", "已保留原位置，重启后继续使用。");
    reason += u'\n' + QCoreApplication::translate("PluginStorage", "如需帮助，请导出 WinShun-diagnostics.zip（阶段 %1）。").arg(int(result));
    ::MessageBoxW(nullptr, qUtf16Printable(reason), L"Win顺", MB_OK | MB_ICONWARNING);
}

std::mutex g_logMutex; // messages come from every thread
// A message that comes again and again: its first copies and a count
// (GitHub #96, see RepeatFilter). Under g_logMutex.
ws::diagnostics::RepeatFilter g_repeats;
// This thread is inside the handler: a Qt message from there (g_logMutex is
// held and not recursive) only goes to the debugger.
thread_local bool g_writing = false;

const char* levelName(int type)
{
    return type == QtInfoMsg ? "info" : type == QtWarningMsg ? "warning" : type == QtCriticalMsg ? "error" : "fatal";
}

// One line of WinShun.log; the caller holds g_logMutex.
void appendToLogFile(const char* level, const QString& message)
{
    const QString path = ws::Settings::dataDir() + u"\\WinShun.log"_s;
    const QByteArray text = message.left(4096).toUtf8();
    bool canAppend = true;
    if (QFile::exists(path) && QFile(path).size() + text.size() + 64 > (1 << 20)) {
        const QString old = ws::Settings::dataDir() + u"\\WinShun.old.log"_s;
        QFile::remove(old);
        canAppend = QFile::rename(path, old);
    }
    QFile file(path);
    if (canAppend && file.open(QIODevice::Append | QIODevice::Text))
        file.write(QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8() + ' ' + level + ": " + text + '\n');
}

// How often a message came that was not written; the caller holds g_logMutex.
void writeRepeats(const std::vector<ws::diagnostics::RepeatFilter::Repeat>& repeats)
{
    for (const auto& repeat : repeats) {
        const qint64 ms = std::chrono::duration_cast<std::chrono::milliseconds>(repeat.span).count();
        ws::diagnostics::record(u"app-message-repeated"_s,
            {{u"level"_s, QString::fromLatin1(levelName(repeat.kind))}, {u"message"_s, repeat.message},
                {u"times"_s, repeat.times}, {u"milliseconds"_s, ms}});
        appendToLogFile(levelName(repeat.kind),
            repeat.message + u" [%1 more times in %2 s, not written]"_s.arg(repeat.times).arg(ms / 1000.0, 0, 'f', 1));
    }
}

// Warnings and errors also go to %LOCALAPPDATA%\WinShun\WinShun.log and the
// diagnostics journal: a tray app has no console, and the user's machine is
// where things go wrong. Over 1 MB, the log becomes WinShun.old.log and a new
// one starts. With WINSHUN_LOG_INFO set (a test, a user asked to), the info
// lines too (what the folder menu did, the dialogs followed…). A message that
// comes in a loop is written a few times, then counted (RepeatFilter).
void logToFile(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    static const bool info = qEnvironmentVariableIsSet("WINSHUN_LOG_INFO");
    if (type != QtDebugMsg && (type != QtInfoMsg || info) && !g_writing) {
        const std::lock_guard lock(g_logMutex);
        g_writing = true;
        const auto verdict = g_repeats.check(message, type, std::chrono::steady_clock::now());
        writeRepeats(verdict.repeats);
        if (verdict.write) {
            ws::diagnostics::record(u"app-message"_s,
                {{u"level"_s, QString::fromLatin1(levelName(type))}, {u"message"_s, message}});
            appendToLogFile(levelName(type), message);
        }
        g_writing = false;
        if (!verdict.write)
            return; // one more copy: not to the debugger either
    }
    if (g_defaultHandler)
        g_defaultHandler(type, context, message); // the debugger's output, as before
}

// At exit: the counts of messages still coming when it ended.
void writeOpenRepeats()
{
    const std::lock_guard lock(g_logMutex);
    g_writing = true; // as in logToFile
    writeRepeats(g_repeats.takeAll());
    g_writing = false;
}

// Declared before the QGuiApplication in main(), so it runs after the
// application object is gone: warnings from its destructor are still logged,
// and the counts still open are written (the data folder does not depend on
// the application object).
struct LogShutdown {
    ~LogShutdown()
    {
        if (!armed)
            return;
        writeOpenRepeats();
        qInstallMessageHandler(g_defaultHandler); // not into g_repeats while statics are destroyed
    }
    bool armed = false;
};

// Qt's FreeType engine (the font engine of the GPU renderers, see main) reads
// each font face through a C runtime stream (fopen) that stays open while the
// face is in use, and font fallback for a character the UI font lacks opens a
// face of one installed family after another, up to 255 per font. The C
// runtime allows 512 streams by default: on a PC with many fonts they ran out
// after a while, every new face failed from then on, the settings window came
// up all boxes and Qt's warning for each family it tried instead held the GUI
// thread for minutes (GitHub #96). 8192 is the C runtime's maximum (64 KB of
// table); Qt's DLLs share this C runtime (ucrtbase.dll) with the program.
bool raiseStreamLimit()
{
#if !defined(_DLL)
#error "raiseStreamLimit needs the shared C runtime (/MD): Qt's DLLs share its stream table"
#endif
    return _setmaxstdio(8192) == 8192;
}

// The program's icon in the title bars (TitleBar.qml), from the file's own.
// Native separators: the shell does not parse "F:/..." and the generic
// program icon would come back.
void setWindowIcon()
{
    ws::WindowFrame::setIcon(ws::FileIconProvider::iconUrl(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()), false));
}

// The arguments as one command line (CreateProcess, ShellExecute): quoted
// with the same Windows quoting used for custom commands and file paths.
std::wstring commandLine(const QStringList& arguments)
{
    return ws::startupaccess::commandLine(arguments).toStdWString();
}

// "--restart-explorer" alone on the command line: the uninstaller, once it
// has given Win+V or Win+S back to Windows (GitHub #270).
bool explorerRestartAsked()
{
    int count = 0;
    LPWSTR* args = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    if (!args)
        return false;
    const bool asked = count == 2 && std::wstring_view(args[1]) == L"--restart-explorer";
    ::LocalFree(args);
    return asked;
}

// Starts the new copy once this one has let go (see main): as this one ran,
// as administrator (UAC asks; declined, as this one ran, so that Win顺 is
// back at all), or with the user's normal rights (through the desktop
// shell's token while this one is elevated; without a shell, as this one
// ran, and the log says so).
bool startAgain(const QStringList& arguments, ws::App::Elevation elevation)
{
    const QString exe = QCoreApplication::applicationFilePath();
    const std::wstring program = QDir::toNativeSeparators(exe).toStdWString();
    const std::wstring folder = QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdWString();
    if (elevation == ws::App::Elevation::Elevated && ws::shell::startElevated(program, commandLine(arguments), folder))
        return true;
    if (elevation == ws::App::Elevation::Unelevated) {
        if (ws::shell::startUnelevated(program, commandLine(arguments), folder).valid())
            return true;
        qWarning() << "Restart: no shell to start Win顺 with normal rights; started as before";
    }
    const auto fallback = elevation == ws::App::Elevation::Elevated ? ws::startupaccess::fallbackArguments(arguments) : arguments;
    if (!QProcess::startDetached(exe, fallback)) {
        qWarning() << "Restart: could not start" << exe;
        return false;
    }
    return true;
}

constexpr wchar_t kInstanceMutex[] = L"Local\\WinShun.Instance";

// The copy that will run, not one that hands its command to it, nor its
// helpers: theirs is all in memory already.
void readAhead()
{
    if (const HANDLE running = ::OpenMutexW(SYNCHRONIZE, FALSE, kInstanceMutex)) {
        ::CloseHandle(running);
        return;
    }
    std::wstring program(1024, L'\0');
    program.resize(::GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size())));
    if (const std::size_t end = program.find_last_of(L'\\'); end != std::wstring::npos)
        ws::readahead::start(program.substr(0, end));
}

// For the journal: how long this start took until the program answers, from
// the process being made ("ms"), how long Windows had been up, and what was
// read ahead (left out while that is still under way).
QJsonObject startFacts()
{
    FILETIME created {};
    FILETIME now {};
    FILETIME other {};
    const auto ticks = [](const FILETIME& t) { return static_cast<qint64>((quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    ::GetProcessTimes(::GetCurrentProcess(), &created, &other, &other, &other);
    ::GetSystemTimeAsFileTime(&now);
    QJsonObject facts {{u"ms"_s, (ticks(now) - ticks(created)) / 10'000}, {u"windows_up_s"_s, static_cast<qint64>(::GetTickCount64() / 1000)}};
    if (const auto read = ws::readahead::done()) {
        facts.insert(u"read_ahead"_s,
            QJsonObject {{u"ms"_s, read->ms}, {u"files"_s, read->files}, {u"mb"_s, static_cast<qint64>(read->bytes >> 20)}});
    }
    return facts;
}

} // namespace

int main(int argc, char* argv[])
{
    ws::shell::dropInvokerLayer(); // before anything is started from here
    // "--run-hidden <command line>": the elevated half of a silent custom
    // command (GitHub #112), before anything else is set up.
    if (const int hidden = ws::shell::hiddenHelper(); hidden >= 0)
        return hidden;
    // Explorer reads DisabledHotkeys only when it starts: restarted the way
    // the switch in the settings does it (back with the user's own rights,
    // also from an elevated uninstaller). Nothing else is set up or read.
    if (explorerRestartAsked())
        return ws::winv::canRestartExplorer() && ws::winv::restartExplorer() ? 0 : 1;
    readAhead(); // as early as can be: the first second reads the most
    const bool manyStreams = raiseStreamLimit(); // before any font is read (see there)
    // Never show "insert a disk" dialogs while probing drives.
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    // --profile <folder> (see Settings::useProfile), before anything reads
    // the settings, so before Qt has the arguments: wide, as argv is ANSI.
    // --preview-plugins (Preview.h) wants its environment set here too.
    int wideCount = 0;
    QStringList wideArgs;
    if (LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &wideCount)) {
        for (int i = 1; i < wideCount; ++i)
            wideArgs.push_back(QString::fromWCharArray(wide[i]));
        for (int i = 1; i + 1 < wideCount; ++i) {
            if (std::wstring_view(wide[i]) == L"--profile")
                ws::Settings::useProfile(QString::fromWCharArray(wide[i + 1]));
        }
        ::LocalFree(wide);
    }
    // Documents' previews for a copy run as administrator, with the user's own
    // rights: no settings, no window system, nothing of what follows.
    if (wideArgs.contains(u"--preview-helper"_s)) {
        QCoreApplication helper(argc, argv);
        return ws::runPreviewHelper(wideArgs);
    }
    const bool clipboardDisplay = ws::clipboardDisplayRequested(wideArgs);
    std::unique_ptr<ws::DisplayProfile> displayProfile;
    if (clipboardDisplay) {
        displayProfile = std::make_unique<ws::DisplayProfile>();
        if (!displayProfile->isValid()) return 4;
        ws::Settings::useProfile(displayProfile->path());
    }
    // A portable copy: everything in the "data" folder beside the program. A
    // start again (restart, elevated start) names that folder with --profile
    // (below): the same copy, so it is told apart by the folder, not by the
    // lack of the argument (GitHub #655: 清理并退出 went missing after one).
    const QString portableData = ws::Settings::portableFolder();
    if (ws::Settings::profile().isEmpty() && !portableData.isEmpty())
        ws::Settings::useProfile(portableData);
    const bool portable = ws::Settings::isPortableProfile(ws::Settings::profile(), portableData);
    if (portable) {
        // Scoop's has a data folder too, but its uninstall cleans up.
        ws::Settings::setRemovedByDeleting(
            !ws::scoop::detect(QFileInfo(QDir::fromNativeSeparators(portableData)).absolutePath()));
    }
    const bool preview = ws::preview::wanted(wideArgs);
    const bool pieHelper = wideArgs.contains(u"--drop-pie-helper"_s);
    if (preview)
        ws::preview::prepare(wideArgs);
    if (ws::Settings::profile().isEmpty())
        ws::migrateFromQuickFind(); // before anything reads the settings

    // Deployed copies ship their own Qt platform plugin beside WinShun.exe:
    // clear inherited QT_PLUGIN_PATH / QT_QPA_PLATFORM_PLUGIN_PATH and pin
    // library paths so a third-party Qt 5 installation (emulators, Python,
    // CAD tools) cannot hijack qwindows.dll at logon or manual start.
    {
        std::wstring module(MAX_PATH * 4, L'\0');
        const DWORD len = ::GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
        if (len > 0 && len < module.size()) {
            const QString exeDir = QFileInfo(QString::fromWCharArray(module.data(), static_cast<qsizetype>(len))).absolutePath();
            if (QFileInfo::exists(exeDir + u"/platforms/qwindows.dll"_s)) {
                qunsetenv("QT_PLUGIN_PATH");
                qunsetenv("QT_QPA_PLATFORM_PLUGIN_PATH");
                QCoreApplication::setLibraryPaths({exeDir});
            }
        }
    }

    // Font engine. The UI font (Alibaba PuHuiTi, below) has no hinting, so GDI
    // and DirectWrite smear its horizontal strokes across two pixel rows;
    // FreeType with vertical hinting snaps them to the grid. But the software
    // renderer clips each text run to the glyphs' estimated bounds, which
    // FreeType's output overshoots (the dot of 毫 goes missing), so it gets
    // GDI. Both avoid the ~35 MB the DirectWrite database (Qt's default since
    // 6.8) needs once font fallback kicks in, e.g. for an emoji.
    const bool setPlatform = !qEnvironmentVariableIsSet("QT_QPA_PLATFORM");
    if (setPlatform)
        qputenv("QT_QPA_PLATFORM", ws::Settings::resolveRenderer(ws::Settings::storedRenderer()) == u"software"
                                       ? "windows:fontengine=gdi" : "windows:fontengine=freetype");
    // Qt's D3D11 swap chain waits, at the start of every frame, for DWM to
    // take one of the last two, for up to a second. DWM takes them as it
    // composes the screen, and the frames of a cloaked window (the launcher
    // shows cloaked until its rows are drawn, prewarmed windows stay
    // cloaked) or of one off every screen give it nothing to compose: with
    // nothing else changing on the screen a frame waited the full second,
    // the GUI thread with the render thread, and new rows came that late.
    // Without the waitable object the same runs had no wait at all.
    if (!qEnvironmentVariableIsSet("QT_D3D_MAX_FRAME_LATENCY"))
        qputenv("QT_D3D_MAX_FRAME_LATENCY", "0");
    ws::qmlruntime::prepare();
    if (preview || pieHelper || clipboardDisplay) {
        // A picture of a settings page, and nothing else: before the single
        // instance below, which would hand the arguments to the running copy.
        ws::preview::note(u"making the application"_s);
        QCoreApplication::setOrganizationName(u"WinShun"_s);
        QCoreApplication::setApplicationName(u"WinShun"_s);
        QCoreApplication::setApplicationVersion(QStringLiteral(WINSHUN_VERSION)); // the version the window shows
        QGuiApplication previewApp(argc, argv);
        ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
        QGuiApplication::clipboard()->blockSignals(true); // no text field reads what the user copies meanwhile (below)
        QGuiApplication::setApplicationDisplayName(u"Win顺"_s);
        ws::preview::note(u"loading the font"_s);
        ws::uifont::initialize(!qEnvironmentVariable("QT_QPA_PLATFORM").contains(u"gdi"));
        ws::phosphor::loadFonts();
        setWindowIcon();
        if (clipboardDisplay) return ws::runClipboardDisplay(wideArgs);
        if (pieHelper) return ws::runDropPieHelper(wideArgs);
        return ws::preview::run(wideArgs);
    }

    // Qt keeps a thread waiting for every vertical blank of the screen (240
    // times a second at 240 Hz) as long as a D3D11 window exists, hidden or
    // not, only to time QWindow::requestUpdate(). Without it a short timer
    // does that, and only when an update is asked for; Qt Quick's render
    // threads keep their pace by presenting.
    qputenv("QT_D3D_NO_VBLANK_THREAD", "1");

    QCoreApplication::setOrganizationName(u"WinShun"_s);
    QCoreApplication::setApplicationName(u"WinShun"_s);
    QCoreApplication::setApplicationVersion(QStringLiteral(WINSHUN_VERSION));
    LogShutdown logShutdown; // before app: runs after it
    QGuiApplication app(argc, argv);
    ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
    const QString platform = qEnvironmentVariable("QT_QPA_PLATFORM"); // the font engine, for the record
    if (setPlatform)
        qunsetenv("QT_QPA_PLATFORM"); // programs we launch must not inherit it
    // Started from inside VS Code (its terminal, or a tool run by one of its
    // extensions), Win顺 inherits ELECTRON_RUN_AS_NODE=1, and every Electron
    // app it then opens (VS Code itself, Cherry Studio...) runs as a bare
    // Node.js and quits at once, without a window.
    qunsetenv("ELECTRON_RUN_AS_NODE");
    QGuiApplication::setApplicationDisplayName(u"Win顺"_s); // in English "WinShun" (App::applyAppearance)
    QGuiApplication::setQuitOnLastWindowClosed(false);
    // On every clipboard change each Qt Quick text field reads the clipboard's
    // whole text, only to update its canPaste (unused here): on the GUI
    // thread, with 50 ms sleeps while another program holds the clipboard
    // ("Retrying to obtain clipboard."). Pasting reads it when it happens, and
    // the clipboard history has its own listener (ClipboardWatcher).
    QGuiApplication::clipboard()->blockSignals(true);
    // A right-click on the top-left pixel of a menu (any window of ours that
    // never takes the focus) crashed Qt Quick (QTBUG-146671, ContextMenuGuard.h).
    ws::ContextMenuGuard contextMenuGuard;
    app.installEventFilter(&contextMenuGuard);

    QCommandLineParser parser;
    parser.setApplicationDescription(u"Win顺 · WinShun — 文件、文件夹与文本内容搜索"_s);
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption background(u"background"_s, u"Start in the tray without showing the window."_s);
    const QCommandLineOption toggle(u"toggle"_s, u"Show or hide the window of the running instance."_s);
    const QCommandLineOption query(u"query"_s, u"Open the window with this search text."_s, u"text"_s);
    const QCommandLineOption quit(u"quit"_s, u"Exit the running instance (saves its index)."_s);
    const QCommandLineOption settings(u"settings"_s, u"Open the settings window."_s);
    const QCommandLineOption takeAutostart(u"take-autostart"_s,
        u"If WinShun starts at login, start this copy instead; then exit, unless --background is given too "
        u"(as the installer does)."_s);
    const QCommandLineOption uninstallCleanup(u"uninstall-cleanup"_s,
        u"Remove what this copy registered with Windows (autostart, Explorer menus, PATH, Opus, Win+V/S, index service), "
        u"then exit; run by Scoop before it deletes the files. Settings and data stay."_s);
    // With --take-autostart: the installer removed this copy's task (it may
    // have been another user's: the administrator who answered UAC for a
    // standard user's install), so one is written whether or not one is left.
    QCommandLineOption hadAutostart(u"had-autostart"_s, u"With --take-autostart: there was an autostart task."_s);
    hadAutostart.setFlags(QCommandLineOption::HiddenFromHelp);
    // With --settings, after a restart from them: where they were (App::restart).
    QCommandLineOption settingsAt(u"settings-at"_s, u"With --settings: open them there."_s, u"place"_s);
    settingsAt.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption profile(u"profile"_s, u"Keep the settings and data in this folder."_s, u"folder"_s);
    profile.setFlags(QCommandLineOption::HiddenFromHelp); // read above
    QCommandLineOption unelevatedOnce(u"startup-unelevated"_s, u"Continue this launch after elevation was declined."_s);
    unelevatedOnce.setFlags(QCommandLineOption::HiddenFromHelp);
    // For tests: the running copy writes what its launcher shows into this file (App::dumpLauncher).
    QCommandLineOption dump(u"dump"_s, u"Write the launcher's rows and state to this file."_s, u"file"_s);
    dump.setFlags(QCommandLineOption::HiddenFromHelp);
    // With --background, from Setup while its last page is up (installer [Run]):
    // a welcome guide still to come waits for Finish (App::showOnboarding).
    QCommandLineOption setupPage(u"setup-page"_s, u"With --background: started by Setup before its last page closes."_s);
    setupPage.setFlags(QCommandLineOption::HiddenFromHelp);
    // With --uninstall-cleanup, from the settings' 清理并退出: how it went, in a box.
    QCommandLineOption showResult(u"show-result"_s, u"With --uninstall-cleanup: say how it went in a message box."_s);
    showResult.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOptions({background, toggle, query, quit, settings, settingsAt, takeAutostart, hadAutostart, uninstallCleanup, profile,
        dump, unelevatedOnce, setupPage, showResult});
    parser.process(app);

    // Before the instance check: it ends this copy itself and must not hand
    // anything to another copy that runs (the mutex is the same for all).
    if (parser.isSet(uninstallCleanup))
        return ws::uninstall::cleanup(parser.isSet(showResult));

    // The installer, once it has installed this copy: an autostart set up by
    // a portable copy (or the version before) now starts it. Done on the way
    // of the start it asks for as well (--background), as Setup waits for no
    // Win顺 (GitHub #699). Through the Task Scheduler API like the switch in
    // the app; schtasks /Change would ask for the user's password. Run as the
    // user who started Setup, with normal rights (GitHub #21): the task is
    // theirs and runs Win顺 so (a process without administrator rights may
    // not register a task that has them: writeTask). The 管理员直读 mode's
    // elevated task is written again by the copy that runs as administrator,
    // when it next starts. One that starts this copy elevated already, as the
    // mode wants, is left as it is (GitHub #400): written here it would come
    // down to normal rights, and a login before the elevated copy's next
    // start would ask UAC.
    if (parser.isSet(takeAutostart)) {
        if (ws::autostart::isSetUp() || parser.isSet(hadAutostart)) {
            ws::Settings stored;
            stored.load();
            const bool elevated = stored.indexAccess == u"direct" && ws::userIsAdministrator();
            if (!elevated || ws::autostart::taskElevated() != true) {
                ws::autostart::setElevated(elevated);
                ws::autostart::setEnabled(true);
            }
        }
        if (!parser.isSet(background))
            return 0;
    }

    // Single instance: hand the request to the copy that is already running.
    // An elevated copy's opens to one that is not (measured 2026-10-14); should
    // it ever be closed to it, access denied means one runs as well. The
    // command gets through to an elevated copy too (MessageWindow lets
    // WM_COPYDATA in).
    const HANDLE instanceMutex = ::CreateMutexW(nullptr, FALSE, kInstanceMutex);
    const DWORD mutexError = ::GetLastError();
    if ((instanceMutex && mutexError == ERROR_ALREADY_EXISTS) || (!instanceMutex && mutexError == ERROR_ACCESS_DENIED)) {
        QString command = u"show"_s;
        if (parser.isSet(quit))
            command = u"quit"_s;
        else if (parser.isSet(settings))
            command = ws::settingscommand::make(parser.value(settingsAt)); // --settings-at too: a running copy opens them there
        else if (parser.isSet(query))
            command = u"query:"_s + parser.value(query);
        else if (parser.isSet(toggle))
            command = u"toggle"_s;
        else if (parser.isSet(dump))
            command = u"dump:"_s + parser.value(dump);
        else if (parser.isSet(background))
            return 0;
        ws::MessageWindow::sendToRunningInstance(command);
        if (instanceMutex)
            ::CloseHandle(instanceMutex);
        return 0;
    }
    if (parser.isSet(quit))
        return 0; // nothing running
    if (portable)
        ws::copyIntoPortable(); // its first start: what the usual places hold
    ws::Backup::applyRestored(); // a backup chosen to restore, before the settings are read
    ws::clipbackup::applyStaged(ws::Settings::dataDir()); // and one of the clipboard history, before it is opened
    const bool wantsElevation = ws::startupaccess::needsElevation(ws::startupaccess::storedMode(ws::Settings::filePath()),
        ws::userIsAdministrator(), ws::integrity::processElevated(), parser.isSet(unelevatedOnce));
    // Started by an in-app update's helper (WinShunUpdate.exe, each version's
    // own): it waits for this very process to come up and puts the old
    // version back when it ends at once, as one handing over to an elevated
    // copy does (GitHub #274). So this one comes up as it was started, and
    // App restarts it as administrator once the helper is done.
    // So too when the copy that started the update was raised by hand, with
    // 索引方式 left as it was (GitHub #363).
    const bool raisedBeforeUpdate = ws::update::elevatedBeforeUpdate(ws::Settings::dataDir()) && ws::userIsAdministrator()
        && !ws::integrity::processElevated() && !parser.isSet(unelevatedOnce);
    const bool elevateAfterUpdate = (wantsElevation || raisedBeforeUpdate) && ws::update::helperRunning();
    if (wantsElevation && !elevateAfterUpdate) {
        // Honor the saved mode for manual starts too, before creating an
        // index or a window. The new copy must acquire the instance mutex.
        QStringList arguments = QCoreApplication::arguments().mid(1);
        if (!ws::Settings::profile().isEmpty())
            arguments << u"--profile"_s << ws::Settings::profile(); // absolute, even when the caller passed a relative folder
        if (instanceMutex)
            ::CloseHandle(instanceMutex);
        return startAgain(arguments, ws::App::Elevation::Elevated) ? 0 : 1;
    }
    ws::diagnostics::initialize(ws::Settings::dataDir());
    ws::diagnostics::record(u"app-start"_s, ws::diagnostics::environment());
    // An INI file's lock in the way of the settings writer (platform/IniStore):
    // who has it, as the user's diagnostics package will tell.
    ws::ini::setLockReporter([](const ws::ini::LockWait& wait) {
        QJsonArray holders;
        QStringList names;
        for (const auto& [pid, name] : wait.holders) {
            holders.append(QJsonObject {{u"pid"_s, qint64(pid)}, {u"program"_s, name}});
            names << u"%1 (%2)"_s.arg(name).arg(pid);
        }
        ws::diagnostics::record(u"settings-lock-wait"_s,
            {{u"file"_s, wait.file}, {u"waited_ms"_s, wait.waitedMs}, {u"leftover"_s, wait.leftover},
                {u"lock_pid"_s, wait.lockPid}, {u"lock_program"_s, wait.lockProgram}, {u"holders"_s, holders}});
        qWarning().noquote() << (wait.leftover ? "Settings: a lock left behind, removed:" : "Settings: lock held:") << wait.file
                             << wait.waitedMs << "ms; the lock says" << wait.lockProgram << wait.lockPid << "; open in"
                             << (names.isEmpty() ? u"-"_s : names.join(u", "));
    });
    g_defaultHandler = qInstallMessageHandler(logToFile); // the running copy only
    // Where the last run was, should it have ended at once; then this run's record.
    if (const auto journal = ws::diagnostics::current()) {
        const QString crashFile = journal->folder() + u"/crash.txt"_s;
        if (const QJsonObject left = ws::crashrecord::takeLeft(crashFile); !left.isEmpty()) {
            ws::diagnostics::record(u"app-crash"_s, left);
            // What and where too: "exception" alone said nothing (GitHub #490).
            qWarning().noquote() << "The last run ended at once:" << left.value(u"reason"_s).toString()
                                 << left.value(u"exception"_s).toString() << left.value(u"activity"_s).toString();
        }
        ws::crashrecord::install(crashFile);
    }
    logShutdown.armed = true;
    if (!manyStreams)
        qWarning("Fonts: only %d C runtime streams; with many fonts installed, text may turn into boxes", _getmaxstdio());

    QJsonObject uiFont = ws::uifont::initialize(!platform.contains(u"gdi")); // bundled fallback and font-loading diagnostics
    ws::phosphor::loadFonts(); // the icons
    setWindowIcon();
    uiFont[u"platform"_s] = platform;
    ws::diagnostics::setUiFont(uiFont);
    ws::diagnostics::watchDisplay();

    int code = 1;
    QString pluginTarget, language;
    std::optional<QStringList> restart;
    ws::App::Elevation elevation = ws::App::Elevation::Same;
    ws::qos::keepCurrentThreadResponsive(); // resident tray GUI thread: stay off EcoQoS after long idle
    ws::ExitWatch exitWatch; // before the App: done once it is gone
    {
        ws::App application;
        ws::App::StartOptions options;
        options.background = parser.isSet(background);
        options.setupPage = parser.isSet(setupPage);
        options.query = parser.value(query);
        options.settings = parser.isSet(settings);
        options.settingsAt = parser.value(settingsAt);
        options.elevateAfterUpdate = elevateAfterUpdate;
        if (application.start(options)) {
            ws::diagnostics::record(u"app-ready"_s, startFacts());
            code = QGuiApplication::exec();
        }
        restart = application.restartArguments();
        pluginTarget = application.pluginMoveTarget();
        language = application.runningLanguage();
        elevation = application.restartElevation();
        if (restart && !ws::Settings::profile().isEmpty())
            *restart << u"--profile"_s << ws::Settings::profile();
        // What still holds the way out up after this long is not waited for
        // (ExitWatch.h): the index is saved by then, in seconds on a slow
        // disk. What follows the App below is done first, the log line last
        // (a teardown stuck inside it would keep it).
        exitWatch.arm(std::chrono::seconds(30), [&] {
            ws::ini::flush(std::chrono::seconds(5));
            ws::diagnostics::flush();
            if (instanceMutex)
                ::CloseHandle(instanceMutex);
            if (restart) {
                ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // ShellExecuteEx, for a start as administrator
                code = startAgain(*restart, elevation) ? 0 : 1;
            }
            qWarning("Exit: still closing after 30 s; ended here (settings written, the instance mutex let go%s)",
                restart ? ", started again" : "");
            ::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(code));
        });
    } // the index is saved here, while we still own the instance mutex
    if (!exitWatch.done())
        return code; // not reached: the watch has done what follows and ended the process
    // The settings and state files are written on their own thread
    // (ini::write): on disk before a new copy may start. Not for ever: a lock
    // someone else keeps would hold Setup up, which waits for this to end.
    if (!ws::ini::flush(std::chrono::seconds(10)))
        qWarning("Settings: not all written at the end (an INI file's lock still held)");
    if (restart && !pluginTarget.isEmpty())
        movePlugins(pluginTarget, language);
    ws::diagnostics::flush(); // the journal too, before a new copy writes to it
    if (instanceMutex)
        ::CloseHandle(instanceMutex);
    // Only now, or the new copy would find the mutex taken and just hand us a
    // command. It runs with whatever rights this one had (no UAC prompt),
    // unless the 索引方式 setting asked for others (App::Elevation).
    if (restart)
        code = startAgain(*restart, elevation) ? 0 : 1;
    return code; // logShutdown: the open counts and the handler, after the application object
}
