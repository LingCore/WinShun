// winshun.models: FBX preview. Resident in Win顺 (搜索框输入“模型”), and a
// program of its own for double-clicking a .fbx in Explorer: the file's
// handler is registered under HKCU the first time the plugin runs, and a
// second launch hands its files to the window already open.
#include "ModelTool.h"

#include "../capture/IdleGraphics.h"
#include "../capture-plugin/Protocol.h"
#include "FontFile.h"
#include "Phosphor.h"
#include "QmlRuntime.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/IdleTrim.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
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

#include <algorithm>
#include <memory>
#include <optional>

#include <shellapi.h>
#include <shlobj.h>
#include <windows.h>

using namespace Qt::StringLiterals;
using namespace ws::modelview;

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(ModelView)
};

constexpr auto kServerName = "winshun.models.v1";
constexpr auto kProgId = L"WinShun.FbxModel";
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

bool setValue(HKEY root, const QString& subkey, const wchar_t* name, const std::wstring& value)
{
    HKEY key = nullptr;
    if (::RegCreateKeyExW(root, reinterpret_cast<LPCWSTR>(subkey.utf16()), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return false;
    const LSTATUS status = ::RegSetValueExW(key, name, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)));
    ::RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool setEmpty(HKEY root, const QString& subkey, const wchar_t* name)
{
    HKEY key = nullptr;
    if (::RegCreateKeyExW(root, reinterpret_cast<LPCWSTR>(subkey.utf16()), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return false;
    const LSTATUS status = ::RegSetValueExW(key, name, 0, REG_NONE, nullptr, 0);
    ::RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

QString quoted(const QString& path)
{
    return u"\""_s + path + u"\""_s;
}

// .fbx -> WinShun.FbxModel and an Applications entry, both per-user. Windows
// still asks which app opens .fbx the first time (Windows 10/11 keep the
// default choice the user's to make); after that double-clicking a model
// opens this window.
void registerFbxAssociation(const QString& appDir, const QString& dataDir)
{
    const QString exe = modulePath();
    if (exe.isEmpty() || appDir.isEmpty())
        return;
    QString command = quoted(exe) + u" --app-dir "_s + quoted(appDir);
    if (!dataDir.isEmpty())
        command += u" --data-dir "_s + quoted(dataDir);
    command += u" \"%1\""_s;
    const std::wstring wide = command.toStdWString();
    const std::wstring exeWide = exe.toStdWString();
    const QString classes = u"Software\\Classes\\"_s;

    setValue(HKEY_CURRENT_USER, classes + u"WinShun.FbxModel", nullptr, u"Win顺 模型预览"_s.toStdWString());
    setValue(HKEY_CURRENT_USER, classes + u"WinShun.FbxModel\\DefaultIcon", nullptr, (quoted(exe) + u",0"_s).toStdWString());
    setValue(HKEY_CURRENT_USER, classes + u"WinShun.FbxModel\\shell\\open\\command", nullptr, wide);
    setEmpty(HKEY_CURRENT_USER, classes + u".fbx\\OpenWithProgids", kProgId);

    const QString app = classes + u"Applications\\WinShunModels.exe"_s;
    setValue(HKEY_CURRENT_USER, app, L"FriendlyAppName", u"Win顺 模型预览"_s.toStdWString());
    setValue(HKEY_CURRENT_USER, app + u"\\DefaultIcon"_s, nullptr, (quoted(exe) + u",0"_s).toStdWString());
    setValue(HKEY_CURRENT_USER, app + u"\\shell\\open\\command"_s, nullptr, wide);
    setEmpty(HKEY_CURRENT_USER, app + u"\\SupportedTypes"_s, L".fbx");
}

QStringList filesFromArguments(const QStringList& arguments)
{
    QStringList files;
    for (int i = 0; i < arguments.size(); ++i) {
        const QString argument = arguments[i];
        if (argument == u"--app-dir"_s || argument == u"--data-dir"_s || argument == u"--theme"_s
            || argument == u"--locale"_s || argument == u"--style"_s || argument == u"--input"_s
            || argument == u"--output"_s || argument == u"--width"_s || argument == u"--height"_s) {
            ++i;
            continue;
        }
        if (argument.startsWith(u'-'))
            continue;
        const QFileInfo info(argument);
        if (info.isFile())
            files << QDir::cleanPath(info.absoluteFilePath());
    }
    return files;
}

bool forwardToRunning(const QStringList& files)
{
    QLocalSocket socket;
    socket.connectToServer(QString::fromLatin1(kServerName));
    if (!socket.waitForConnected(300))
        return false;
    for (const QString& file : files)
        socket.write(file.toUtf8() + '\n');
    if (files.isEmpty())
        socket.write("\n");
    socket.flush();
    socket.waitForBytesWritten(2000);
    socket.disconnectFromServer();
    return true;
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
    if (appDir.isEmpty())
        appDir = QDir::cleanPath(QDir(QFileInfo(modulePath()).absolutePath()).filePath(u"../.."_s));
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
        const int index = arguments.indexOf(name);
        return index >= 0 && index + 1 < arguments.size() ? arguments[index + 1] : QString();
    };

    QByteArray pending;
    std::optional<QJsonObject> first;
    if (!preview) {
        first = ws::captureplugin::Protocol::readFirst(&pending);
        if (first && first->value(u"method"_s).toString() != u"initialize"_s)
            return 2;
    }
    const bool hostMode = first && !preview;
    const QJsonObject params = first ? first->value(u"params"_s).toObject() : QJsonObject {};
    QJsonObject appearance = params.value(u"appearance"_s).toObject();
    if (preview)
        appearance = {{u"themeSetting"_s, option(u"--theme"_s)}, {u"locale"_s, option(u"--locale"_s)},
            {u"uiStyle"_s, option(u"--style"_s)}};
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
    QQuickWindow::setGraphicsApi(software ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    QImageReader::setAllocationLimit(64);
    ws::SystemTheme::setBackdropAvailable(false);
    ws::phosphor::loadFonts();
    const auto families = QFontDatabase::applicationFontFamilies(
        ws::addFontFromFile(QDir(appDir).filePath(u"fonts/AlibabaPuHuiTi-3-55-Regular.ttf"_s)));
    if (!families.isEmpty()) {
        QFont f(families.first());
        f.setHintingPreference(QFont::PreferVerticalHinting);
        QGuiApplication::setFont(f);
    }

    const QString dataDir = preview ? option(u"--data-dir"_s)
        : hostMode ? params.value(u"dataDir"_s).toString(qEnvironmentVariable("WS_DATA_DIR"))
                   : option(u"--data-dir"_s);
    QTranslator translator;
    ModelTool tool;

    QQmlApplicationEngine engine;
    engine.addImportPath(appDir + u"/qml"_s);
    const QString exePath = modulePath();
    engine.addImageProvider(u"modelappicon"_s, new AppIcon(exePath));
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
        QCoreApplication::removeTranslator(&translator);
        if (look.value(u"locale"_s).toString() == u"en" && translator.load(u":/i18n/models_en.qm"_s))
            QCoreApplication::installTranslator(&translator);
        engine.retranslate();
        if (window)
            ws::win::setDarkFrame(window, QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    };
    applyAppearance(appearance);

    ws::WindowFrame frame(true);
    const QString geometryFile = dataDir.isEmpty() ? QString() : QDir(dataDir).filePath(u"window.ini"_s);
    std::unique_ptr<ws::IdleTrim> idleTrim;
    if (!preview) {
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
            if (!preview) {
                ws::capture::releaseIdleGraphics(window, std::chrono::seconds(20), [&engine, &idleTrim] {
                    engine.collectGarbage();
                    if (idleTrim)
                        idleTrim->freed();
                });
            }
            window->create();
            frame.setWindow(window);
            ws::win::styleFramelessWindow(window, false);
            ws::win::setDarkFrame(window, QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
            QObject::connect(window, &QQuickWindow::visibleChanged, &app, [&] {
                if (window->isVisible())
                    return;
                if (preview || !hostMode) {
                    app.quit();
                    return;
                }
                saveGeometry();
                if (idleTrim)
                    idleTrim->poke();
            });
        }
        if (!window->isVisible())
            place();
        window->show();
        window->raise();
        window->requestActivate();
        return true;
    };

    // Double-clicks while this process runs come here: each path opens a tab
    // in the window, and a bare line brings it forward.
    std::unique_ptr<QLocalServer> server;
    const auto serve = [&](QLocalServer* listening) {
        while (QLocalSocket* socket = listening->nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, &tool, &showWindow] {
                const QList<QByteArray> lines = socket->readAll().split('\n');
                for (const QByteArray& line : lines) {
                    if (!line.isEmpty())
                        tool.openPath(QString::fromUtf8(line));
                }
                showWindow();
            });
            if (socket->bytesAvailable() > 0) {
                const QList<QByteArray> lines = socket->readAll().split('\n');
                for (const QByteArray& line : lines) {
                    if (!line.isEmpty())
                        tool.openPath(QString::fromUtf8(line));
                }
                showWindow();
            }
        }
    };
    const auto startServer = [&] {
        auto listening = std::make_unique<QLocalServer>();
        QObject::connect(listening.get(), &QLocalServer::newConnection, &app, [&, srv = listening.get()] {
            serve(srv);
        });
        if (!listening->listen(QString::fromLatin1(kServerName))) {
            if (listening->serverError() != QAbstractSocket::AddressInUseError)
                return;
            QLocalServer::removeServer(QString::fromLatin1(kServerName));
            listening = std::make_unique<QLocalServer>();
            QObject::connect(listening.get(), &QLocalServer::newConnection, &app, [&, srv = listening.get()] {
                serve(srv);
            });
            if (!listening->listen(QString::fromLatin1(kServerName)))
                return;
        }
        server = std::move(listening);
    };

    const QStringList launchFiles = filesFromArguments(arguments);
    if (!preview) {
        if (!hostMode && !launchFiles.isEmpty() && forwardToRunning(launchFiles))
            return 0;
        registerFbxAssociation(appDir, dataDir);
        startServer();
    }

    std::unique_ptr<ws::captureplugin::Protocol> protocol;
    if (hostMode) {
        protocol = std::make_unique<ws::captureplugin::Protocol>(pending);
        QObject::connect(protocol.get(), &ws::captureplugin::Protocol::closed, &app, &QCoreApplication::quit);
        QObject::connect(protocol.get(), &ws::captureplugin::Protocol::notified, &app,
            [&](const QString& method, const QJsonObject& p) {
                if (method == u"appearance"_s)
                    applyAppearance(p);
            });
        QObject::connect(protocol.get(), &ws::captureplugin::Protocol::requested, &app,
            [&](const QJsonValue& id, const QString& method, const QJsonObject& p) {
                if (method == u"query"_s) {
                    QJsonArray items;
                    const QString typed = p.value(u"text"_s).toString().trimmed();
                    items.append(QJsonObject {{u"id"_s, u"open"_s}, {u"title"_s, Text::tr("打开 FBX 模型…")},
                        {u"subtitle"_s, Text::tr("选择一个 .fbx 文件，旋转、移动、缩放着看")}, {u"icon"_s, u"ph:cube"_s}});
                    if (!typed.isEmpty() && QFileInfo(typed).isFile()) {
                        items.append(QJsonObject {{u"id"_s, u"path"_s}, {u"title"_s, QFileInfo(typed).fileName()},
                            {u"subtitle"_s, QDir::toNativeSeparators(typed)}, {u"icon"_s, u"ph:cube"_s},
                            {u"data"_s, QJsonObject {{u"path"_s, QDir::cleanPath(QFileInfo(typed).absoluteFilePath())}}}});
                    }
                    protocol->respond(id, QJsonObject {{u"items"_s, items}});
                } else if (method == u"action"_s) {
                    const QJsonObject item = p.value(u"item"_s).toObject();
                    const QString trigger = p.value(u"trigger"_s).toString();
                    if (trigger == u"files"_s) {
                        const QJsonArray files = p.value(u"files"_s).toArray();
                        for (const QJsonValue& file : files)
                            tool.openPath(file.toString());
                        if (showWindow()) {
                            protocol->respond(id, QJsonObject {{u"effects"_s, QJsonArray {
                                QJsonObject {{u"type"_s, u"hide"_s}}}}});
                        } else
                            protocol->respondError(id, -32002, u"Cannot open the plugin window"_s);
                        return;
                    }
                    const QString path = item.value(u"data"_s).toObject().value(u"path"_s).toString();
                    if (!path.isEmpty()) {
                        tool.openPath(path);
                    } else {
                        const int before = int(tool.tabs().size());
                        tool.openDialog();
                        if (int(tool.tabs().size()) == before) {
                            protocol->respond(id, QJsonObject {{u"effects"_s, QJsonArray {
                                QJsonObject {{u"type"_s, u"hide"_s}}}}});
                            return;
                        }
                    }
                    if (!showWindow()) {
                        protocol->respondError(id, -32002, u"Cannot open the plugin window"_s);
                        return;
                    }
                    protocol->respond(id, QJsonObject {{u"effects"_s, QJsonArray {
                        QJsonObject {{u"type"_s, u"hide"_s}}}}});
                } else if (method == u"showSettings"_s) {
                    if (showWindow())
                        protocol->respond(id, QJsonObject {});
                    else
                        protocol->respondError(id, -32002, u"Cannot open the plugin window"_s);
                } else if (method == u"shutdown"_s) {
                    saveGeometry();
                    protocol->respond(id, QJsonObject {});
                    app.quit();
                } else
                    protocol->respondError(id, -32601, u"Unknown method"_s);
            });
        protocol->respond(first->value(u"id"_s),
            QJsonObject {{u"protocolVersion"_s, u"1"_s}, {u"name"_s, u"winshun.models"_s}});
    } else {
        // --preview-models: --input <fbx>, --output <folder>, --width/--height,
        // --wireframe/--no-grid/--no-axes/--no-textures: window.png and
        // report.json there; a launch from Explorer brings its files.
        if (preview) {
            if (!option(u"--input"_s).isEmpty())
                tool.openPath(option(u"--input"_s));
            if (!showWindow())
                return 4;
            if (option(u"--width"_s).toInt() > 0 || option(u"--height"_s).toInt() > 0) {
                window->setWindowStates(Qt::WindowNoState);
                window->resize(qMax(window->minimumWidth(), option(u"--width"_s).toInt() > 0 ? option(u"--width"_s).toInt() : window->width()),
                    qMax(window->minimumHeight(), option(u"--height"_s).toInt() > 0 ? option(u"--height"_s).toInt() : window->height()));
            }
            if (arguments.contains(u"--wireframe"_s))
                window->setProperty("wireframe", true);
            if (arguments.contains(u"--no-grid"_s))
                window->setProperty("grid", false);
            if (arguments.contains(u"--no-axes"_s))
                window->setProperty("axes", false);
            if (arguments.contains(u"--no-textures"_s))
                window->setProperty("textures", false);
            const QString output = option(u"--output"_s);
            if (!output.isEmpty()) {
                QDir().mkpath(output);
                bool taken = false;
                const auto shot = [&, output] {
                    if (taken)
                        return;
                    taken = true;
                    const bool saved = window->grabWindow().save(QDir(output).filePath(u"window.png"_s));
                    QJsonObject controls;
                    for (const auto& name : {u"modelToolbar"_s, u"modelTabs"_s, u"modelView"_s, u"modelFooter"_s,
                             u"modelEmpty"_s, u"modelError"_s}) {
                        if (auto* item = window->findChild<QQuickItem*>(name)) {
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
                                                       {u"tabs"_s, tabs}, {u"controls"_s, controls}})
                                         .toJson());
                    if (!arguments.contains(u"--keep-open"_s))
                        app.exit(saved ? 0 : 5);
                };
                // The file is read on a worker: the picture is taken when it
                // is there, not before.
                auto* poll = new QTimer(&app);
                poll->setInterval(100);
                QObject::connect(poll, &QTimer::timeout, &app, [&, poll, shot] {
                    if (taken)
                        return;
                    if (!tool.loading()) {
                        poll->stop();
                        QTimer::singleShot(250, &app, shot);
                    }
                });
                poll->start();
                QTimer::singleShot(20000, &app, shot);
            }
        } else {
            for (const QString& file : launchFiles)
                tool.openPath(file);
            if (!showWindow())
                return 4;
        }
    }
    const int result = app.exec();
    delete window;
    return result;
}
