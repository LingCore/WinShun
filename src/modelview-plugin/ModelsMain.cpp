// winshun.models: FBX and OBJ preview. Resident in Win顺 (搜索框输入“模型”, a
// model file's 预览模型), and a program of its own when a double-clicked
// model file starts it: each start registers the file types and the menu
// items, and the window's switch takes them back (Association.h). A second
// launch hands its files to the window already open.
#include "../app/UiLanguage.h"
#include "Association.h"
#include "ModelTool.h"

#include "../capture/IdleGraphics.h"
#include "../capture-plugin/Protocol.h"
#include "FontFile.h"
#include "Phosphor.h"
#include "QmlRuntime.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/IdleTrim.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QSettings>
#include <QStyleHints>
#include <QTimer>
#include <QTranslator>
#include <QWinEventNotifier>

#include <algorithm>
#include <memory>
#include <optional>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

using namespace Qt::StringLiterals;
using namespace ws::modelview;

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(ModelsMain)
};

const QString kServerName = u"winshun.models.v1"_s;
constexpr auto kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
                               L"{C582F95C-EAF2-4AF2-961D-E35C4506652A}_is1"; // installer/WinShun.iss

class AppIcon : public QQuickImageProvider {
public:
    explicit AppIcon(QString path)
        : QQuickImageProvider(Image)
        , m_path(std::move(path))
    {
    }
    QImage requestImage(const QString&, QSize* size, const QSize& requested) override
    {
        const int side = requested.isValid() ? std::max(requested.width(), requested.height()) : 32;
        HICON icon = nullptr;
        ::SHDefExtractIconW(reinterpret_cast<LPCWSTR>(m_path.utf16()), 0, 0, &icon, nullptr, MAKELONG(side, 0));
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
    QString m_path;
};

// Qt's own stderr logging writes the ANSI code page; the host reads UTF-8.
void logToStderrAsUtf8(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    const HANDLE err = ::GetStdHandle(STD_ERROR_HANDLE);
    if (!err || err == INVALID_HANDLE_VALUE)
        return;
    const QByteArray line = qFormatLogMessage(type, context, text).toUtf8() + '\n';
    DWORD put = 0;
    ::WriteFile(err, line.constData(), static_cast<DWORD>(line.size()), &put, nullptr);
}

QString modulePath()
{
    std::wstring path(32768, L'\0');
    const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!length || length >= path.size())
        return {};
    path.resize(length);
    return QString::fromWCharArray(path.c_str());
}

// The installed app folder, for a launch that did not come with one: the
// uninstall key Setup wrote.
QString installLocation()
{
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t value[32768] = {};
        DWORD bytes = sizeof(value);
        if (::RegGetValueW(root, kUninstallKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, value, &bytes) == ERROR_SUCCESS) {
            const QString dir = QString::fromWCharArray(value);
            if (QFileInfo::exists(QDir(dir).filePath(u"WinShun.exe"_s)))
                return QDir::cleanPath(dir);
        }
    }
    return {};
}

QString quoted(const QString& path)
{
    return u'"' + QDir::toNativeSeparators(path) + u'"';
}

// The files a launch names: every argument that is a file and not an
// option's value.
QStringList filesFromArguments(const QStringList& arguments)
{
    static const QStringList withValue {u"--app-dir"_s, u"--data-dir"_s, u"--theme"_s, u"--locale"_s, u"--style"_s,
        u"--input"_s, u"--output"_s, u"--width"_s, u"--height"_s};
    QStringList files;
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        if (withValue.contains(arguments[i])) {
            ++i;
            continue;
        }
        const QFileInfo info(arguments[i]);
        if (!arguments[i].startsWith(u'-') && info.isFile())
            files << QDir::cleanPath(info.absoluteFilePath());
    }
    return files;
}

// One line a file, then an empty one: "show yourself".
bool forwardToRunning(const QStringList& files)
{
    QLocalSocket socket;
    socket.connectToServer(kServerName);
    if (!socket.waitForConnected(300))
        return false;
    // This launch is the user's click: its right to come to the front goes to
    // the window that is open.
    ::AllowSetForegroundWindow(ASFW_ANY);
    for (const QString& file : files)
        socket.write(file.toUtf8() + '\n');
    socket.write("\n");
    socket.waitForBytesWritten(2000);
    socket.disconnectFromServer();
    return true;
}

// Win顺's look as it last told it, for the launches that do not come from it.
QString appearanceFile(const QString& dataDir)
{
    return QDir(dataDir).filePath(u"appearance.json"_s);
}

void rememberAppearance(const QString& dataDir, const QJsonObject& look)
{
    if (dataDir.isEmpty() || look.isEmpty())
        return;
    QDir().mkpath(dataDir);
    QFile file(appearanceFile(dataDir));
    if (file.open(QIODevice::WriteOnly))
        file.write(QJsonDocument(look).toJson(QJsonDocument::Compact));
}

QJsonObject rememberedAppearance(const QString& dataDir)
{
    QFile file(appearanceFile(dataDir));
    if (!dataDir.isEmpty() && file.open(QIODevice::ReadOnly)) {
        const QJsonObject look = QJsonDocument::fromJson(file.readAll()).object();
        if (!look.isEmpty())
            return look;
    }
    return {{u"locale"_s, ws::uiLanguage::code(QLocale::system().language())}};
}

// A viewer started on its own runs on Win顺's Qt libraries, and an update
// cannot replace them while it does: it leaves when Win顺 leaves.
void quitWith(const QString& appDir, QObject* context)
{
    const QString wanted = QDir::toNativeSeparators(QDir(appDir).filePath(u"WinShun.exe"_s));
    const HANDLE processes = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (processes == INVALID_HANDLE_VALUE)
        return;
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = ::Process32FirstW(processes, &entry); more; more = ::Process32NextW(processes, &entry)) {
        if (::_wcsicmp(entry.szExeFile, L"WinShun.exe") != 0)
            continue;
        const HANDLE process
            = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process)
            continue;
        wchar_t path[32768];
        DWORD length = ARRAYSIZE(path);
        if (::QueryFullProcessImageNameW(process, 0, path, &length)
            && QString::fromWCharArray(path, int(length)).compare(wanted, Qt::CaseInsensitive) == 0) {
            auto* ended = new QWinEventNotifier(process, context); // the handle lasts as long as the process does
            QObject::connect(ended, &QWinEventNotifier::activated, qApp, &QCoreApplication::quit);
            break;
        }
        ::CloseHandle(process);
    }
    ::CloseHandle(processes);
}

QJsonObject hideSearch()
{
    return {{u"effects"_s, QJsonArray {QJsonObject {{u"type"_s, u"hide"_s}}}}};
}

} // namespace

extern "C" __declspec(dllexport) int winshunModelsMain(const wchar_t* host, int mode)
{
    const bool preview = mode == 1;
    QString appDir = QString::fromWCharArray(host);
    if (appDir.isEmpty())
        appDir = qEnvironmentVariable("WS_APP_DIR");
    if (appDir.isEmpty())
        appDir = installLocation();
    qInstallMessageHandler(logToStderrAsUtf8);
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    QStringList arguments;
    int count = 0;
    if (LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i)
            arguments.append(QString::fromWCharArray(wide[i]));
        ::LocalFree(wide);
    }
    const auto option = [&](const QString& name) {
        const qsizetype index = arguments.indexOf(name);
        return index >= 0 && index + 1 < arguments.size() ? arguments[index + 1] : QString();
    };
    const QStringList launchFiles = filesFromArguments(arguments);

    // Win顺 starts it bare and speaks JSON-RPC over stdin; a double-click
    // starts it with the file, and nobody on the other end.
    QByteArray pending;
    std::optional<QJsonObject> first;
    if (!preview && launchFiles.isEmpty()) {
        first = ws::captureplugin::Protocol::readFirst(&pending);
        if (first && first->value(u"method"_s).toString() != u"initialize"_s)
            return 2;
    }
    const bool hosted = first.has_value();
    const bool alone = !preview && !hosted;
    const QJsonObject params = first ? first->value(u"params"_s).toObject() : QJsonObject {};
    const QString dataDir = hosted ? params.value(u"dataDir"_s).toString(qEnvironmentVariable("WS_DATA_DIR"))
                                   : option(u"--data-dir"_s);
    QJsonObject appearance = params.value(u"appearance"_s).toObject();
    if (preview)
        appearance = {{u"themeSetting"_s, option(u"--theme"_s)}, {u"locale"_s, option(u"--locale"_s)},
            {u"uiStyle"_s, option(u"--style"_s)}};
    else if (alone)
        appearance = rememberedAppearance(dataDir);
    else
        rememberAppearance(dataDir, appearance);

    const bool software
        = appearance.value(u"renderer"_s).toString() == u"software" || arguments.contains(u"--software"_s);
    qputenv("QT_QPA_PLATFORM", software ? "windows:fontengine=gdi" : "windows:fontengine=freetype");
    ws::qmlruntime::prepare();
    QCoreApplication::setLibraryPaths({appDir});
    QCoreApplication::setApplicationName(u"WinShunModels"_s);
    int argc = 1;
    char name[] = "WinShunModels";
    char* argv[] = {name, nullptr};
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationDisplayName(u"Win顺"_s);
    QGuiApplication::setQuitOnLastWindowClosed(false);
    if (alone && forwardToRunning(launchFiles))
        return 0;
    QQuickWindow::setGraphicsApi(software ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    QImageReader::setAllocationLimit(256); // an 8192 × 8192 texture
    ws::SystemTheme::setBackdropAvailable(false);
    ws::phosphor::loadFonts();
    const auto families = QFontDatabase::applicationFontFamilies(
        ws::addFontFromFile(QDir(appDir).filePath(u"fonts/AlibabaPuHuiTi-3-55-Regular.ttf"_s)));
    if (!families.isEmpty()) {
        QFont f(families.first());
        f.setHintingPreference(QFont::PreferVerticalHinting);
        QGuiApplication::setFont(f);
    }

    QTranslator translator;
    ModelTool tool;
    const QString exe = modulePath();

    QQmlApplicationEngine engine;
    engine.addImportPath(appDir + u"/qml"_s);
    engine.addImageProvider(u"modelappicon"_s, new AppIcon(exe));
    ws::WindowFrame::setIcon(u"image://modelappicon/app"_s);
    QQuickWindow* window = nullptr;
    const auto applyAppearance = [&](const QJsonObject& look) {
        qputenv("WS_LOCALE", look.value(u"locale"_s).toString(u"zh"_s).toUtf8());
        const QString theme = look.value(u"themeSetting"_s).toString();
        QGuiApplication::styleHints()->setColorScheme(theme == u"dark" ? Qt::ColorScheme::Dark
                : theme == u"light"                                    ? Qt::ColorScheme::Light
                                                                       : Qt::ColorScheme::Unknown);
        ws::SystemTheme::setRoundedCorners(look.value(u"corners"_s).toString(u"round"_s) == u"round");
        ws::SystemTheme::setUiSize(look.value(u"uiSize"_s).toString(u"standard"_s));
        ws::SystemTheme::setUiStyle(look.value(u"uiStyle"_s).toString());
        ws::SystemTheme::setGlassAppearance(look.value(u"glassTransparency"_s).toInt(50), look.value(u"glassClarity"_s).toInt(50));
        ws::SystemTheme::setHoverTips(look.value(u"hoverTips"_s).toBool(true));
        ws::uiLanguage::apply(translator, u"models"_s, look.value(u"locale"_s).toString());
        engine.retranslate();
        if (window)
            ws::win::setDarkFrame(window, QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    };
    applyAppearance(appearance);

    ws::WindowFrame frame(true);
    const QString geometryFile = dataDir.isEmpty() ? QString() : QDir(dataDir).filePath(u"window.ini"_s);
    std::unique_ptr<ws::IdleTrim> idleTrim;
    if (hosted) {
        idleTrim = std::make_unique<ws::IdleTrim>([]() -> const char* { return nullptr; },
            [&window] { return window && window->isVisible(); });
        idleTrim->setTrimAbove(std::size_t {4} << 20);
    }

    const auto saveGeometry = [&] {
        if (!window || geometryFile.isEmpty())
            return;
        QSettings kept(geometryFile, QSettings::IniFormat);
        const bool maximized = window->windowStates().testFlag(Qt::WindowMaximized);
        kept.setValue(u"maximized"_s, maximized);
        if (!maximized)
            kept.setValue(u"size"_s, window->size());
    };
    // On the screen with the pointer, in its middle, at the size it had.
    const auto place = [&] {
        QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        QSize size = window->size();
        bool maximized = false;
        if (!geometryFile.isEmpty()) {
            QSettings kept(geometryFile, QSettings::IniFormat);
            size = kept.value(u"size"_s, size).toSize();
            maximized = kept.value(u"maximized"_s, false).toBool();
        }
        const QRect area = screen->availableGeometry();
        size = size.boundedTo(area.size() - QSize(32, 32)).expandedTo(window->minimumSize());
        window->setScreen(screen);
        window->setGeometry(QRect(area.center() - QPoint(size.width() / 2, size.height() / 2), size));
        if (maximized)
            window->setWindowStates(Qt::WindowMaximized);
    };
    const auto showWindow = [&] {
        if (idleTrim)
            idleTrim->used();
        if (!window) {
            QVariantMap initial {{u"tool"_s, QVariant::fromValue(&tool)}, {u"frame"_s, QVariant::fromValue(&frame)}};
            QQmlComponent component(&engine, QUrl(u"qrc:/qt/qml/WinShun/ModelWindow.qml"_s));
            QObject* object = component.createWithInitialProperties(initial);
            window = qobject_cast<QQuickWindow*>(object);
            if (!window) {
                qWarning().noquote() << component.errorString();
                delete object;
                return false;
            }
            if (hosted) {
                ws::capture::releaseIdleGraphics(window, std::chrono::seconds(20), [&engine, &idleTrim] {
                    engine.collectGarbage();
                    idleTrim->freed();
                });
            }
            if (preview) {
                // Drawn for the picture only: nothing on the user's screen.
                window->setOpacity(0);
                window->setFlag(Qt::WindowDoesNotAcceptFocus);
            }
            window->create();
            frame.setWindow(window);
            ws::win::styleFramelessWindow(window, false);
            ws::win::setDarkFrame(window, QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
            QObject::connect(window, &QQuickWindow::visibleChanged, &app, [&] {
                if (window->isVisible())
                    return;
                if (preview) {
                    app.quit();
                    return;
                }
                saveGeometry();
                if (alone) {
                    app.quit();
                    return;
                }
                tool.closeAll(); // a closed window keeps no model in memory
                idleTrim->poke();
            });
        }
        if (!window->isVisible())
            place();
        window->show(); // Qt's word that it is open: what hangs on closing it works only then
        if (!preview)
            ws::win::bringToFront(window);
        return true;
    };

    // Asked for from the window or the search box. Queued: Win顺 has had its
    // answer before the dialog waits for the user, however long they take.
    bool picking = false;
    QObject::connect(&tool, &ModelTool::openRequested, &app, [&] {
        if (picking || !showWindow())
            return;
        picking = true;
        const QString file = ws::shell::pickFile(reinterpret_cast<HWND>(window->winId()), Text::tr("打开模型文件"),
            {{Text::tr("模型文件（FBX、OBJ）"), u"*.fbx *.obj"_s}, {Text::tr("所有文件"), u"*.*"_s}});
        picking = false;
        tool.openPath(file);
    }, Qt::QueuedConnection);

    // Double-clicks while this process runs come here: each path opens a tab,
    // and the empty line brings the window forward.
    QLocalServer server;
    if (!preview) {
        server.setSocketOptions(QLocalServer::UserAccessOption);
        QObject::connect(&server, &QLocalServer::newConnection, &app, [&] {
            while (QLocalSocket* socket = server.nextPendingConnection()) {
                const auto take = [socket, &tool, &showWindow] {
                    while (socket->canReadLine()) {
                        const QByteArray line = socket->readLine().chopped(1);
                        if (line.isEmpty())
                            showWindow();
                        else
                            tool.openPath(QString::fromUtf8(line));
                    }
                };
                QObject::connect(socket, &QLocalSocket::readyRead, socket, take);
                QObject::connect(socket, &QLocalSocket::disconnected, socket, [socket, take] {
                    take();
                    socket->deleteLater();
                });
                take();
            }
        });
        if (!server.listen(kServerName))
            qWarning().noquote() << "Cannot listen for further files:" << server.errorString();
    }

    // "Double-click a model file to open it here": on from the start, and the
    // window's switch turns it off and on again (its state kept in window.ini).
    const auto opensFbxWanted = [&] {
        if (geometryFile.isEmpty())
            return true;
        QSettings kept(geometryFile, QSettings::IniFormat);
        return kept.value(u"opensFbx"_s, true).toBool();
    };
    const auto rememberOpensFbx = [&](bool on) {
        if (geometryFile.isEmpty())
            return;
        QSettings kept(geometryFile, QSettings::IniFormat);
        kept.setValue(u"opensFbx"_s, on);
    };
    const Association association(exe);
    const QString linkArguments = u"--app-dir "_s + quoted(appDir)
        + (dataDir.isEmpty() ? QString() : u" --data-dir "_s + quoted(dataDir));
    if (!preview) {
        if (opensFbxWanted())
            association.ensure(linkArguments);
        else
            association.clear();
        tool.showOpensFbx(association.isSet());
        QObject::connect(&tool, &ModelTool::opensFbxRequested, &app, [&](bool on) {
            if (on)
                association.set(linkArguments);
            else
                association.clear();
            rememberOpensFbx(on);
            tool.showOpensFbx(association.isSet());
            if (!window)
                return;
            const QString said = !on ? Text::tr("已取消：双击模型文件不再用这里打开")
                : association.isSet()
                ? Text::tr("好了。双击模型文件时如果出现的是别的程序：右键 →「打开方式」→ 选「Win顺 模型预览」→ 始终")
                : Text::tr("没能登记到 Windows");
            QMetaObject::invokeMethod(window, "say", Q_ARG(QVariant, said));
        });
    }

    std::unique_ptr<ws::captureplugin::Protocol> protocol;
    if (hosted) {
        protocol = std::make_unique<ws::captureplugin::Protocol>(pending);
        QObject::connect(protocol.get(), &ws::captureplugin::Protocol::closed, &app, &QCoreApplication::quit);
        QObject::connect(protocol.get(), &ws::captureplugin::Protocol::notified, &app,
            [&](const QString& method, const QJsonObject& p) {
                if (method == u"appearance"_s) {
                    applyAppearance(p);
                    rememberAppearance(dataDir, p);
                }
            });
        QObject::connect(protocol.get(), &ws::captureplugin::Protocol::requested, &app,
            [&](const QJsonValue& id, const QString& method, const QJsonObject& p) {
                const auto opened = [&](const QJsonObject& result) {
                    if (showWindow())
                        protocol->respond(id, result);
                    else
                        protocol->respondError(id, -32002, u"Cannot open the plugin window"_s);
                    return window != nullptr;
                };
                if (method == u"query"_s) {
                    QString typed = p.value(u"text"_s).toString().trimmed();
                    if (typed.size() > 1 && typed.startsWith(u'"') && typed.endsWith(u'"')) // 复制为路径
                        typed = typed.mid(1, typed.size() - 2);
                    QJsonArray items;
                    const QFileInfo file(typed);
                    const QString suffix = file.suffix();
                    const bool model = suffix.compare(u"fbx"_s, Qt::CaseInsensitive) == 0
                        || suffix.compare(u"obj"_s, Qt::CaseInsensitive) == 0;
                    if (file.isAbsolute() && file.isFile() && model) {
                        items.append(QJsonObject {{u"id"_s, u"path"_s}, {u"title"_s, file.fileName()},
                            {u"subtitle"_s, QDir::toNativeSeparators(file.absoluteFilePath())}, {u"icon"_s, u"ph:cube"_s},
                            {u"data"_s, QJsonObject {{u"path"_s, file.absoluteFilePath()}}}});
                    }
                    items.append(QJsonObject {{u"id"_s, u"open"_s}, {u"title"_s, Text::tr("打开模型文件…")},
                        {u"subtitle"_s, Text::tr("选择一个 .fbx 或 .obj 文件，旋转、移动、缩放着看")},
                        {u"icon"_s, u"ph:cube"_s}});
                    protocol->respond(id, QJsonObject {{u"items"_s, items}});
                } else if (method == u"action"_s) {
                    QStringList files;
                    if (p.value(u"trigger"_s).toString() == u"files"_s) {
                        for (const QJsonValue file : p.value(u"files"_s).toArray())
                            files << file.toString();
                    } else {
                        const QString path = p.value(u"item"_s).toObject().value(u"data"_s).toObject().value(u"path"_s).toString();
                        if (!path.isEmpty())
                            files << path;
                    }
                    if (!opened(hideSearch()))
                        return;
                    for (const QString& file : std::as_const(files))
                        tool.openPath(file);
                    if (files.isEmpty())
                        tool.openDialog();
                } else if (method == u"showSettings"_s) {
                    opened({});
                } else if (method == u"shutdown"_s) {
                    saveGeometry();
                    protocol->respond(id, QJsonObject {});
                    app.quit();
                } else
                    protocol->respondError(id, -32601, u"Unknown method"_s);
            });
        protocol->respond(first->value(u"id"_s),
            QJsonObject {{u"protocolVersion"_s, u"1"_s}, {u"name"_s, u"winshun.models"_s}});
    } else if (alone) {
        quitWith(appDir, &app);
        if (!showWindow())
            return 4;
        for (const QString& file : launchFiles)
            tool.openPath(file);
    } else {
        // --preview-models: --input <model> (more than once for tabs),
        // --output <folder>, --width/--height, --wireframe/--no-grid/
        // --no-axes/--no-textures/--linked: window.png and report.json there.
        for (qsizetype i = 0; i + 1 < arguments.size(); ++i) {
            if (arguments[i] == u"--input"_s)
                tool.openPath(arguments[i + 1]);
        }
        tool.showOpensFbx(arguments.contains(u"--linked"_s));
        if (!showWindow())
            return 4;
        if (option(u"--width"_s).toInt() > 0 || option(u"--height"_s).toInt() > 0) {
            window->setWindowStates(Qt::WindowNoState);
            window->resize(qMax(window->minimumWidth(), option(u"--width"_s).toInt() > 0 ? option(u"--width"_s).toInt() : window->width()),
                qMax(window->minimumHeight(), option(u"--height"_s).toInt() > 0 ? option(u"--height"_s).toInt() : window->height()));
        }
        for (const char* off : {"grid", "axes", "textures"}) {
            if (arguments.contains(u"--no-"_s + QLatin1String(off)))
                window->setProperty(off, false);
        }
        if (arguments.contains(u"--wireframe"_s))
            window->setProperty("wireframe", true);
        const QString output = option(u"--output"_s);
        if (!output.isEmpty()) {
            QDir().mkpath(output);
            const auto shot = [&, output] {
                const bool saved = window->grabWindow().save(QDir(output).filePath(u"window.png"_s));
                const QObject* view = window->findChild<QObject*>(u"modelRender"_s);
                QJsonObject controls;
                for (const auto& name : {u"modelToolbar"_s, u"modelTabs"_s, u"modelView"_s, u"modelFooter"_s,
                         u"modelEmpty"_s, u"modelError"_s}) {
                    if (auto* item = window->findChild<QQuickItem*>(name); item && item->isVisible()) {
                        const QRectF bounds = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                        controls.insert(name, QJsonObject {{u"x"_s, bounds.x()}, {u"y"_s, bounds.y()},
                                                  {u"width"_s, bounds.width()}, {u"height"_s, bounds.height()}});
                    }
                }
                QJsonArray tabs;
                for (const QVariant& tab : tool.tabs())
                    tabs.append(QJsonObject::fromVariantMap(tab.toMap()));
                QFile report(QDir(output).filePath(u"report.json"_s));
                if (report.open(QIODevice::WriteOnly))
                    report.write(QJsonDocument(QJsonObject {{u"screenshot"_s, saved},
                                                   {u"devicePixelRatio"_s, window->devicePixelRatio()},
                                                   {u"width"_s, window->width()}, {u"height"_s, window->height()},
                                                   {u"hasModel"_s, tool.hasModel()}, {u"loading"_s, tool.loading()},
                                                   {u"error"_s, tool.error()}, {u"summary"_s, tool.summary()},
                                                   {u"warning"_s, tool.warning()},
                                                   {u"renderFailure"_s, view ? view->property("failure").toString() : u"no view"_s},
                                                   {u"tabs"_s, tabs}, {u"controls"_s, controls}})
                                     .toJson());
                if (!arguments.contains(u"--keep-open"_s))
                    app.exit(saved ? 0 : 5);
            };
            // The file is read on a worker: the picture is taken when it is
            // there, not before.
            auto* poll = new QTimer(&app);
            poll->setInterval(100);
            QObject::connect(poll, &QTimer::timeout, &app, [&, poll, shot] {
                if (tool.loading())
                    return;
                poll->stop();
                QTimer::singleShot(500, &app, shot);
            });
            poll->start();
            QTimer::singleShot(60000, &app, [&] { app.exit(9); });
        }
    }
    const int result = app.exec();
    delete window;
    return result;
}
