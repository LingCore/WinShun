#include "BrowserIds.h"
#include "Manifest.h"
#include "PluginUiSpec.h"
#include "Win32Util.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTimer>
#include <QProcess>
#include <dpapi.h>
#include <shellapi.h>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUuid>

using namespace Qt::StringLiterals;
using Object = QJsonObject;
using Array = QJsonArray;
namespace ui = ws::plugin::ui;

namespace {

const QString package = QStringLiteral(WINSHUN_DOWNLOAD_DIR);

QByteArray read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

class DownloadPluginTest : public QObject {
    Q_OBJECT

    QTcpServer server;
    ws::win32::UniqueHandle process, input, output;
    QTimer poll;
    QByteArray buffer;
    QString work;
    QByteArray payload, version;
    QString link;
    int nextId = 1;
    QHash<int, Object> replies;
    QList<QByteArray> requests;
    QList<Object> notifications;
    std::optional<ui::WindowSpec> window, history, proxy;
    QString proxyNotice;
    QString uiError, revealed;
    bool hold = false;
    int ranged = 0;

    QString path(const QString& file) const { return QDir(work).filePath(file); }

    void send(const Object& message)
    {
        const auto line = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
        DWORD sent = 0;
        QVERIFY(WriteFile(input.get(), line.data(), DWORD(line.size()), &sent, nullptr) && sent == line.size());
    }

    void receive()
    {
        DWORD count = 0;
        while (PeekNamedPipe(output.get(), nullptr, 0, nullptr, &count, nullptr) && count) {
            QByteArray part(count, Qt::Uninitialized);
            QVERIFY(ReadFile(output.get(), part.data(), count, &count, nullptr));
            buffer.append(part.constData(), count);
        }
        while (buffer.contains('\n')) {
            const auto n = buffer.indexOf('\n');
            const auto message = QJsonDocument::fromJson(buffer.left(n)).object();
            buffer.remove(0, n + 1);
            const auto method = message.value(u"method"_s).toString();
            const auto params = message.value(u"params"_s).toObject();
            const auto id = message.value(u"id"_s);
            if (method == u"winshun/tool") {
                const auto name = params.value(u"name"_s).toString();
                const auto args = params.value(u"arguments"_s).toObject();
                const ui::Context ctx {package, work};
                if (name == u"show_in_folder")
                    revealed = args.value(u"path"_s).toString();
                const auto windowId = args.value(u"id"_s).toString();
                auto& target = windowId == u"history" ? history : windowId == u"proxy" ? proxy : window;
                if (windowId == u"proxy" && args.contains(u"notice"_s))
                    proxyNotice = args.value(u"notice"_s).toObject().value(u"text"_s).toString();
                if (name == u"ui_open")
                    target = ui::parseOpen(args, ctx, &uiError);
                if (name == u"ui_update" && target) {
                    const auto update = ui::parseUpdate(args, ctx, &uiError);
                    QVERIFY2(update && ui::applyUpdate(*target, *update, ctx, nullptr, &uiError), qPrintable(uiError));
                }
                send({{u"id"_s, id}, {u"result"_s, Object {}}});
            } else if (method == u"winshun/notify") {
                notifications.append(params);
            } else if (id.isDouble()) {
                replies.insert(id.toInt(), message.value(u"result"_s).toObject());
            }
        }
    }

    Object call(const QString& method, const Object& params = {})
    {
        const int id = nextId++;
        send({{u"id"_s, id}, {u"method"_s, method}, {u"params"_s, params}});
        QElapsedTimer elapsed;
        elapsed.start();
        while (!replies.contains(id) && elapsed.elapsed() < 3000 && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT)
            QTest::qWait(5);
        receive();
        if (!replies.contains(id))
            QTest::qFail(qPrintable(u"No reply to "_s + method), __FILE__, __LINE__);
        return replies.take(id);
    }

    void start()
    {
        // As in the runner, only ordinary anonymous stdin/stdout pipes.
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE read = nullptr, write = nullptr;
        QVERIFY(CreatePipe(&read, &write, &sa, 65536));
        ws::win32::UniqueHandle childIn(read);
        input.reset(write);
        QVERIFY(CreatePipe(&read, &write, &sa, 65536));
        output.reset(read);
        ws::win32::UniqueHandle childOut(write);
        QVERIFY(SetHandleInformation(input.get(), HANDLE_FLAG_INHERIT, 0));
        QVERIFY(SetHandleInformation(output.get(), HANDLE_FLAG_INHERIT, 0));
        STARTUPINFOW si {};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn.get();
        si.hStdOutput = childOut.get();
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION pi {};
        const auto exe = QDir::toNativeSeparators(package + u"/WinShunDownload.exe"_s);
        QVERIFY(CreateProcessW(qUtf16Printable(exe), nullptr, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
        CloseHandle(pi.hThread);
        process.reset(pi.hProcess);
        childIn.reset();
        childOut.reset();
        poll.start(5);
        if (work.isEmpty()) {
            // Inherit the parent ACL so the independently launched process
            // also has access under a restricted token.
            const auto dir = QDir::temp().filePath(u"tst_downloadplugin-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces));
            QVERIFY(QDir().mkdir(dir));
            work = dir;
        }
        const QByteArrayView test(QTest::currentTestFunction());
        const bool hostUi = test == "queryAndWindow" || test == "historyAndReveal" || test.startsWith("progress") || test.startsWith("proxy");
        const auto initialized = call(u"initialize"_s, {{u"locale"_s, u"en"_s}, {u"dataDir"_s, work},
            {u"capabilities"_s, Object {{u"hostUi"_s, hostUi}}},
            {u"settings"_s, Object {{u"folder"_s, work}, {u"connections"_s, u"4"_s}, {u"parallel"_s, u"1"_s}}}});
        QCOMPARE(initialized.value(u"protocolVersion"_s).toString(), u"1"_s);
    }

    void stop()
    {
        if (!process.valid())
            return;
        if (WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT) {
            call(u"shutdown"_s);
            QVERIFY(WaitForSingleObject(process.get(), 3000) == WAIT_OBJECT_0);
        }
        poll.stop();
        DWORD code = 0;
        QVERIFY(GetExitCodeProcess(process.get(), &code));
        process.reset();
        input.reset();
        output.reset();
        QCOMPARE(code, 0ul);
    }

    Array query(const QString& text = {}, const QString& source = {})
    {
        return call(u"query"_s, {{u"text"_s, text}, {u"source"_s, source}}).value(u"items"_s).toArray();
    }

    Object action(const QString& id, const QString& text = {}, const QString& act = u"default"_s)
    {
        return call(u"action"_s, {{u"command"_s, u"download"_s}, {u"action"_s, act},
            {u"item"_s, Object {{u"id"_s, id}}}, {u"text"_s, text}});
    }

    void event(const QString& type, const QString& id, const QString& item = {}, const QString& action = {}, const Object& values = {})
    {
        send({{u"method"_s, u"ui/event"_s}, {u"params"_s, Object {{u"windowId"_s, u"main"_s}, {u"type"_s, type},
            {u"id"_s, id}, {u"item"_s, Object {{u"id"_s, item}}}, {u"action"_s, action}, {u"values"_s, values}}}});
    }

    void respond(QTcpSocket* socket, const QByteArray& message)
    {
        requests.append(message);
        const auto url = message.split(' ').value(1);
        QByteArray body = payload;
        QByteArray status = "200 OK";
        QByteArray fields;
        const auto match = QRegularExpression(u"(?i)range: bytes=([0-9]+)-([0-9]+)"_s).match(QString::fromLatin1(message));
        if (url.startsWith("/retry") && requests.size() == 1) {
            status = "503 Service Unavailable";
            body = "try again";
        } else if (url.startsWith("/busy") && requests.size() == 2 && message.toLower().contains("if-range:")) {
            status = "429 Too Many Requests";
            body.clear();
        } else if (url.startsWith("http://auth.assets.test/") && !message.toLower().contains(QByteArray("proxy-authorization: basic dGVzdDpwYXNz").toLower())) {
            status = "407 Proxy Authentication Required";
            fields = "Proxy-Authenticate: Basic realm=\"test\"\r\n";
            body.clear();
        } else if (url.startsWith("/jump")) {
            status = "302 Found";
            fields = "Location: http://static.assets.test/cross.zip\r\n";
            body.clear();
        } else if (url.startsWith("http://back.assets.test/")) {
            status = "302 Found";
            fields = "Location: " + link.toLatin1() + "plain\r\n";
            body.clear();
        } else if (url.startsWith("/redirect")) {
            status = "302 Found";
            fields = "Location: /plain\r\n";
            body.clear();
        } else if (url.startsWith("/login")) {
            fields = "Content-Type: text/html; charset=utf-8\r\n";
            body = "login";
        } else if (url.startsWith("/missing")) {
            status = "404 Not Found";
            body = "missing";
        } else if (url.startsWith("/stream")) {
            socket->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n"
                          "Content-Disposition: attachment; filename*=UTF-8''..%2F%E6%B5%8B%E8%AF%95.txt\r\n\r\n"
                          "5\r\nhello\r\n0\r\n\r\n");
            socket->disconnectFromHost();
            return;
        } else if (url.startsWith("/empty")) {
            status = match.hasMatch() ? "416 Range Not Satisfiable" : "200 OK";
            body.clear();
        } else if (url.startsWith("/plain")) {
            fields = "Content-Disposition: attachment; filename=\"..\\CON.txt\"\r\n";
            body = "plain";
        } else if (url.startsWith("/fallback") && message.toLower().contains("if-range:")) {
            body.fill('X'); // If-Range failed, so this response must never be appended
        } else if (match.hasMatch()) {
            const auto a = match.captured(1).toInt();
            const auto b = match.captured(2).toInt();
            status = "206 Partial Content";
            body = payload.mid(a, b - a + 1);
            if (b > 0)
                ++ranged;
            const bool broken = url.startsWith("/broken") && b > 0;
            fields = "Content-Range: bytes " + QByteArray::number(a + int(broken)) + '-' + QByteArray::number(b) + '/'
                + QByteArray::number(payload.size()) + "\r\n";
            if (!url.startsWith("/noversion"))
                fields += "ETag: \"" + version + "\"\r\n";
        }
        if (url.startsWith("/movie"))
            fields += "Content-Type: video/mp4\r\n";
        socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\n" + fields
            + "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n");
        if (hold && url.startsWith("/paced") && body.size() > 32768) {
            auto* timer = new QTimer(socket);
            connect(timer, &QTimer::timeout, socket, [socket, timer, body, pos = 0]() mutable {
                if (socket->state() != QAbstractSocket::ConnectedState)
                    return timer->stop();
                const auto bytes = body.mid(pos, 16384);
                socket->write(bytes);
                pos += int(bytes.size());
                if (pos == body.size()) {
                    timer->stop();
                    socket->disconnectFromHost();
                }
            });
            timer->start(45);
            return;
        }
        if (url.startsWith("/stalled") && match.captured(1) == u"0" && body.size() > 32768) {
            socket->write(body.left(32768));
            return;
        }
        if (hold && match.hasMatch() && body.size() > 32768) {
            socket->write(body.left(32768)); // leave each range in flight until paused
            return;
        }
        socket->write(body);
        socket->disconnectFromHost();
    }

    void proxyClick(const QString& id, Object values)
    {
        send({{u"method"_s, u"ui/event"_s}, {u"params"_s, Object {{u"windowId"_s, u"proxy"_s},
            {u"type"_s, u"click"_s}, {u"id"_s, id}, {u"values"_s, values}}}});
    }

private slots:
    void initTestCase()
    {
        QString reason;
        const auto manifest = ws::plugin::Manifest::load(package + u"/plugin.json"_s, &reason);
        QVERIFY2(manifest, qPrintable(reason));
        QVERIFY(manifest->resident());
        QVERIFY(manifest->command(u"download"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        link = u"http://127.0.0.1:%1/"_s.arg(server.serverPort());
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (auto* client = server.nextPendingConnection()) {
                connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
                connect(client, &QTcpSocket::readyRead, this, [this, client] {
                    if (client->peek(16384).contains("\r\n\r\n"))
                        respond(client, client->readAll());
                });
            }
        });
        connect(&poll, &QTimer::timeout, this, &DownloadPluginTest::receive);
    }

    void init()
    {
        hold = false;
        ranged = 0;
        version = "one";
        payload.resize(1024 * 1024 + 27);
        for (int i = 0; i < payload.size(); ++i)
            payload[i] = char((i * 43 + i / 997) % 251);
        requests.clear();
        notifications.clear();
        window.reset();
        history.reset();
        proxy.reset();
        proxyNotice.clear();
        uiError.clear();
        revealed.clear();
        start();
    }

    void cleanup()
    {
        stop();
        // This fresh directory contains only regular files made by this test.
        // Refuse recursion or following links even on a failed assertion.
        if (work.isEmpty())
            return;
        QDir dir(work);
        QVERIFY(dir.isAbsolute() && dir.dirName().startsWith(u"tst_downloadplugin-") && !QFileInfo(work).isSymLink());
        QCOMPARE(QFileInfo(work).absolutePath(), QDir::tempPath());
        for (const auto& file : dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
            QVERIFY(file.isFile() && !file.isSymLink());
            QVERIFY(QFile::remove(file.absoluteFilePath()));
        }
        QVERIFY(QDir().rmdir(dir.absolutePath()));
        work.clear();
    }

    void proxyRules()
    {
        action(u"manage"_s);
        event(u"click"_s, u"proxy"_s);
        QTRY_VERIFY2(proxy.has_value(), qPrintable(uiError));
        auto values = proxy->values;
        QCOMPARE(values.value(u"mode"_s).toString(), u"system"_s);
        values.insert(u"host"_s, u"127.0.0.1"_s);
        values.insert(u"port"_s, QString::number(server.serverPort()));
        values.insert(u"mode"_s, u"direct"_s);
        values.insert(u"via"_s, u"*.ASSETS.TEST, 127.0.0.1"_s);
        values.insert(u"bypass"_s, u"127.0.0.1"_s);
        proxyClick(u"save"_s, values);
        QTRY_VERIFY(proxyNotice.contains(u"Conflicting"));
        QVERIFY(!QFile::exists(path(u"proxy.dat"_s)));
        values.insert(u"via"_s, u"*.ASSETS.TEST, *.other.test"_s);
        values.insert(u"user"_s, u"demo"_s);
        values.insert(u"password"_s, u"secret-demo"_s);
        values.insert(u"testUrl"_s, u"http://static.assets.test/check"_s);
        proxyClick(u"test"_s, values);
        QTRY_VERIFY2(proxyNotice.contains(u"Connected"), qPrintable(proxyNotice));
        QVERIFY(requests.first().startsWith("GET http://static.assets.test/check "));
        QVERIFY(!QFile::exists(path(u"proxy.dat"_s)));
        proxyClick(u"save"_s, values);
        QTRY_VERIFY(QFile::exists(path(u"proxy.dat"_s)));
        QVERIFY(!read(path(u"proxy.dat"_s)).contains("secret-demo"));
        stop();
        proxy.reset();
        start();
        action(u"manage"_s);
        event(u"click"_s, u"proxy"_s);
        QTRY_VERIFY(proxy.has_value());
        QVERIFY(proxy->values.value(u"password"_s).toString().isEmpty());
        QCOMPARE(proxy->values.value(u"via"_s), values.value(u"via"_s));
        requests.clear();
        action(u"add"_s, link + u"jump.zip"_s);
        QTRY_VERIFY(ranged > 0);
        QTRY_VERIFY(read(path(u"jump.zip"_s)) == payload);
        QVERIFY(requests.first().startsWith("GET /jump.zip "));
        QVERIFY(requests.at(1).startsWith("GET http://static.assets.test/cross.zip "));
        requests.clear();
        action(u"add"_s, u"http://back.assets.test/return.zip"_s);
        QTRY_COMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
        QVERIFY(requests.last().startsWith("GET /plain "));
        QVERIFY(!requests.last().toLower().contains("proxy-authorization"));
    }

    void proxyAuth()
    {
        action(u"manage"_s);
        event(u"click"_s, u"proxy"_s);
        QTRY_VERIFY(proxy.has_value());
        auto values = proxy->values;
        values.insert(u"mode"_s, u"direct"_s);
        values.insert(u"via"_s, u"auth.assets.test"_s);
        values.insert(u"bypass"_s, u"*.assets.test"_s);
        values.insert(u"host"_s, u"127.0.0.1"_s);
        values.insert(u"port"_s, QString::number(server.serverPort()));
        values.insert(u"user"_s, u"test"_s);
        values.insert(u"password"_s, u"pass"_s);
        values.insert(u"testUrl"_s, u"http://auth.assets.test/test"_s);
        proxyClick(u"test"_s, values);
        QTRY_VERIFY2(proxyNotice.contains(u"Connected"), qPrintable(proxyNotice));
        QVERIFY(requests.last().contains("Basic dGVzdDpwYXNz"));
    }

    void proxyLoopback()
    {
        action(u"manage"_s);
        event(u"click"_s, u"proxy"_s);
        QTRY_VERIFY2(proxy.has_value(), qPrintable(uiError));
        auto values = proxy->values;
        values.insert(u"mode"_s, u"proxy"_s);
        values.insert(u"host"_s, u"127.0.0.1"_s);
        values.insert(u"port"_s, QString::number(server.serverPort()));
        values.insert(u"testUrl"_s, link + u"check"_s);
        proxyClick(u"test"_s, values);
        QTRY_VERIFY2(proxyNotice.contains(u"Connected"), qPrintable(proxyNotice));
        QVERIFY2(requests.first().startsWith("GET http://127.0.0.1:"), requests.first().constData());
        requests.clear();
        values.insert(u"port"_s, u"1"_s);
        proxyClick(u"test"_s, values);
        QTRY_VERIFY2(proxyNotice.contains(u"Failed"), qPrintable(proxyNotice));
        QVERIFY(requests.isEmpty());
    }

    void queryAndWindow()
    {
        QCOMPARE(query().size(), 1);
        for (const auto* bad : {u"file:///C:/notes.txt", u"ftp://example.org/a", u"http://a:b@example.org/test", u"https://", u"no link"})
            QVERIFY(!query(QString(bad)).first().toObject().value(u"valid"_s).toBool());
        const auto result = query(link + u"pkg.zip?token=secret"_s);
        QCOMPARE(result.at(0).toObject().value(u"title"_s).toString(), u"Download pkg.zip"_s);
        QVERIFY(!QJsonDocument(result).toJson().contains("secret"));
        action(u"manage"_s);
        QVERIFY2(window.has_value(), qPrintable(uiError));
        QCOMPARE(window->focus, u"url"_s);
        QVERIFY(requests.isEmpty());
        QVERIFY(!QFileInfo::exists(path(u"downloads.dat"_s)));
        event(u"submit"_s, u"url"_s, {}, {}, {{u"url"_s, link + u"plain"_s}, {u"folder"_s, work}});
        QTRY_COMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
        QCOMPARE(query({}, u"command"_s).size(), 1);
        QCOMPARE(query().size(), 2);
        event(u"click"_s, u"clear"_s);
        QCOMPARE(query().size(), 1);
        QCOMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
    }

    void historyAndReveal()
    {
        action(u"add"_s, link + u"plain"_s);
        QTRY_COMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
        stop();
        start();
        action(u"manage"_s);
        QVERIFY2(window, qPrintable(uiError));
        event(u"click"_s, u"history"_s);
        query();
        QVERIFY2(history, qPrintable(uiError));
        const auto entries = [&] { return history->body.first().toObject().value(u"items"_s).toArray(); };
        QVERIFY(history->body.first().toObject().value(u"searchable"_s).toBool());
        QCOMPARE(entries().size(), 1);
        action(u"add"_s, link + u"missing.bin"_s);
        action(u"add"_s, link + u"plain"_s);
        QTRY_COMPARE(entries().size(), 2);
        const auto latest = entries().first().toObject();
        QCOMPARE(latest.value(u"title"_s).toString(), u"_CON (1).txt"_s);
        send({{u"method"_s, u"ui/event"_s}, {u"params"_s, Object {
            {u"windowId"_s, u"history"_s}, {u"type"_s, u"itemAction"_s}, {u"id"_s, u"completed"_s},
            {u"item"_s, latest}, {u"action"_s, u"reveal"_s}}}});
        QTRY_COMPARE(QFileInfo(revealed), QFileInfo(path(u"_CON (1).txt"_s)));
        event(u"click"_s, u"clear"_s);
        QTRY_VERIFY(entries().isEmpty());
        QCOMPARE(read(revealed), QByteArray("plain"));
    }

private:
    // Only the child started by this test may own the popup we inspect.
    HWND childWindow(const wchar_t* name, bool visible = true) const
    {
        HWND hwnd = nullptr;
        while ((hwnd = FindWindowExW(nullptr, hwnd, name, nullptr))) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == GetProcessId(process.get()) && (!visible || IsWindowVisible(hwnd)))
                return hwnd;
        }
        return nullptr;
    }

    HWND popup() const { return childWindow(L"WinShunDownloadProgress"); }
    HWND tray() const { return childWindow(L"WinShunDownloadTray", false); }

    QString trayTip() const
    {
        wchar_t text[128] {};
        if (const auto owner = tray())
            GetWindowTextW(owner, text, 128);
        return QString::fromWCharArray(text);
    }

    void trayEvent(UINT event)
    {
        QVERIFY(tray());
        QVERIFY(PostMessageW(tray(), WM_APP + 1, MAKELPARAM(200, 300), MAKELPARAM(event, 1)));
    }

    void selectTrayItem(int index)
    {
        trayEvent(WM_CONTEXTMENU);
        QTRY_VERIFY_WITH_TIMEOUT(childWindow(L"#32768"), 1500);
        const auto menu = childWindow(L"#32768");
        QTest::qWait(300);
        QVERIFY(IsWindowVisible(menu));
        for (int i = 0; i <= index; ++i) {
            QVERIFY(PostMessageW(tray(), WM_KEYDOWN, VK_DOWN, 1));
            QTest::qWait(60);
        }
        QVERIFY(PostMessageW(tray(), WM_KEYDOWN, VK_RETURN, 1));
        QTRY_VERIFY_WITH_TIMEOUT(!childWindow(L"#32768"), 1500);
    }

    void pressPopup(const QString& label)
    {
        const auto hwnd = popup();
        QVERIFY(hwnd);
        const auto button = FindWindowExW(hwnd, nullptr, L"Button", qUtf16Printable(label));
        QVERIFY2(button && IsWindowVisible(button), qPrintable(label));
        QVERIFY(PostMessageW(button, BM_CLICK, 0, 0));
    }

    QString caption() const
    {
        wchar_t text[2048] {};
        if (const auto handle = popup())
            GetWindowTextW(handle, text, 2048);
        return QString::fromWCharArray(text);
    }

private slots:
    void progressTrayMenu()
    {
        hold = true;
        action(u"add"_s, link + u"hidden.bin"_s);
        QTRY_VERIFY(trayTip().contains(u"12.5%"));
        pressPopup(u"Hide"_s);
        QTRY_VERIFY(!popup());
        selectTrayItem(0);
        QTRY_VERIFY_WITH_TIMEOUT(window.has_value(), 1000);
        selectTrayItem(1);
        QTRY_VERIFY(history.has_value());
        selectTrayItem(2);
        QTRY_VERIFY(trayTip().contains(u"1 paused"));
        QVERIFY(!popup());
        hold = false;
        selectTrayItem(2);
        QTRY_COMPARE(read(path(u"hidden.bin"_s)), payload);
        QTRY_VERIFY(trayTip().isEmpty());
        QVERIFY(!popup());
    }

    void progressTray()
    {
        QVERIFY(!tray());
        hold = true;
        action(u"add"_s, link + u"tray.bin"_s);
        QTRY_VERIFY(caption().contains(u"128 KiB"));
        QTRY_VERIFY_WITH_TIMEOUT(tray(), 2000);
        QTRY_VERIFY(trayTip().contains(u"12.5%"));
        QVERIFY(trayTip().contains(u"/s"));
        trayEvent(NIN_SELECT);
        QTRY_VERIFY(!popup());
        QVERIFY(!trayTip().isEmpty());
        trayEvent(NIN_KEYSELECT);
        QTRY_VERIFY(caption().contains(u"tray.bin"));
        QCOMPARE(ranged, 4);
        action(u"add"_s, link + u"next.bin"_s);
        QTRY_VERIFY(trayTip().contains(u"1 queued"));
        pressPopup(u"Pause all"_s);
        QTRY_VERIFY(trayTip().contains(u"2 paused"));
        hold = false;
        pressPopup(u"Resume all"_s);
        QTRY_COMPARE(read(path(u"next.bin"_s)), payload);
        QTRY_VERIFY(trayTip().isEmpty());
        QCOMPARE(read(path(u"tray.bin"_s)), payload);
    }

    void progressRestore()
    {
        hold = true;
        action(u"add"_s, link + u"restore.bin"_s);
        action(u"add"_s, link + u"waiting.bin"_s);
        QTRY_VERIFY(caption().contains(u"128 KiB"));
        pressPopup(u"Hide"_s);
        QTRY_VERIFY(!popup());
        action(u"manage"_s);
        QTRY_VERIFY(window.has_value());
        const auto restoreButton = [&]() -> Object {
            for (const auto& row : window->body)
                for (const auto& child : row.toObject().value(u"children"_s).toArray())
                    if (child.toObject().value(u"id"_s) == u"showPopup"_s)
                        return child.toObject();
            return {};
        };
        QCOMPARE(restoreButton().value(u"text"_s).toString(), u"Show popup"_s);
        QTRY_VERIFY(!restoreButton().value(u"disabled"_s).toBool());
        QVERIFY(!popup());
        const auto before = requests.size();
        event(u"click"_s, u"showPopup"_s);
        QTRY_VERIFY(caption().contains(u"128 KiB"));
        QVERIFY(caption().contains(u"waiting.bin · Queued"));
        QTRY_VERIFY(restoreButton().value(u"disabled"_s).toBool());
        event(u"click"_s, u"showPopup"_s);
        QTest::qWait(1100);
        QCOMPARE(requests.size(), before);
        pressPopup(u"Pause all"_s);
        QTRY_COMPARE(caption().count(u"· Paused"), 2);
        pressPopup(u"Hide"_s);
        QTRY_VERIFY(!popup());
        QTRY_VERIFY(!restoreButton().value(u"disabled"_s).toBool());
        event(u"click"_s, u"showPopup"_s);
        QTRY_COMPARE(caption().count(u"· Paused"), 2);
        QCOMPARE(requests.size(), before);
        hold = false;
        pressPopup(u"Resume all"_s);
        pressPopup(u"Hide"_s);
        QTRY_VERIFY(!popup());
        QTRY_COMPARE(read(path(u"waiting.bin"_s)), payload);
        QTRY_VERIFY(restoreButton().value(u"disabled"_s).toBool());
        event(u"click"_s, u"showPopup"_s);
        query();
        QVERIFY(!popup());
    }

    void progressMulti()
    {
        hold = true;
        for (int i = 1; i <= 4; ++i)
            action(u"add"_s, link + u"file%1.bin"_s.arg(i));
        QTRY_VERIFY(caption().contains(u"file3.bin"));
        QVERIFY(caption().contains(u"file1.bin"));
        QVERIFY(!caption().contains(u"file4.bin"));
        RECT before {}, after {};
        QVERIFY(GetWindowRect(popup(), &before));
        QVERIFY(PostMessageW(popup(), WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0));
        QTRY_VERIFY(caption().contains(u"file4.bin"));
        QVERIFY(!caption().contains(u"file1.bin"));
        QVERIFY(GetWindowRect(popup(), &after));
        QVERIFY(EqualRect(&before, &after));
        const int width = before.right - before.left, height = before.bottom - before.top;
        const int grip = width * 983 / 1000;
        QVERIFY(PostMessageW(popup(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(grip, height / 2)));
        QVERIFY(PostMessageW(popup(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(grip, height / 4)));
        QVERIFY(PostMessageW(popup(), WM_LBUTTONUP, 0, MAKELPARAM(grip, height / 4)));
        QTRY_VERIFY(caption().contains(u"file1.bin"));
        QVERIFY(PostMessageW(popup(), WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0));
        QTRY_VERIFY(caption().contains(u"file4.bin"));
        const auto last = GetDlgItem(popup(), 5);
        QVERIFY(last && IsWindowVisible(last));
        QVERIFY(PostMessageW(last, BM_CLICK, 0, 0));
        QTRY_VERIFY(caption().contains(u"file4.bin · Paused"));
        QVERIFY(caption().contains(u"file2.bin · Queued"));
        pressPopup(u"Resume"_s);
        QTRY_VERIFY(caption().contains(u"file4.bin · Queued"));
        QVERIFY(PostMessageW(GetDlgItem(popup(), 6), BM_CLICK, 0, 0));
        QTest::qWait(int(GetDoubleClickTime()) + 100);
        pressPopup(u"Confirm"_s);
        QTRY_COMPARE(query().size(), 4);
        QVERIFY(!QJsonDocument(query()).toJson().contains("file4.bin"));
        QTRY_VERIFY(caption().contains(u"file1.bin"));
        pressPopup(u"Pause"_s);
        QTRY_VERIFY(caption().contains(u"file1.bin · Paused"));
        QTRY_VERIFY(caption().contains(u"file2.bin · 12.5%"));
        pressPopup(u"Pause all"_s);
        QTRY_COMPARE(caption().count(u"· Paused"), 3);
        hold = false;
        pressPopup(u"Resume all"_s);
        QTRY_COMPARE(caption().count(u"· Complete"), 3);
        QTRY_VERIFY(!popup());
        for (int i = 1; i <= 3; ++i)
            QCOMPARE(read(path(u"file%1.bin"_s.arg(i))), payload);
    }

    void progressBulkScope()
    {
        hold = true;
        action(u"add"_s, link + u"older.bin"_s);
        QTRY_VERIFY(caption().contains(u"128 KiB"));
        pressPopup(u"Pause"_s);
        QTRY_VERIFY(caption().contains(u"Paused"));
        pressPopup(u"Hide"_s);
        QTRY_VERIFY(!popup());
        action(u"add"_s, link + u"new1.bin"_s);
        action(u"add"_s, link + u"new2.bin"_s);
        QTRY_VERIFY(caption().contains(u"new2.bin"));
        QVERIFY(!caption().contains(u"older.bin"));
        pressPopup(u"Pause all"_s);
        QTRY_COMPARE(caption().count(u"· Paused"), 2);
        hold = false;
        pressPopup(u"Resume all"_s);
        QTRY_COMPARE(caption().count(u"· Complete"), 2);
        QVERIFY(!QFileInfo::exists(path(u"older.bin"_s)));
        QVERIFY(QJsonDocument(query()).toJson().contains("Paused"));
    }

    void progressLifecycle()
    {
        send({{u"method"_s, u"appearance"_s}, {u"params"_s, Object {
            {u"locale"_s, u"en"_s}, {u"nativeLook"_s, Object {{u"rounded"_s, true}}}}}});
        hold = true;
        action(u"add"_s, link + u"progress.bin"_s);
        QTRY_VERIFY(caption().contains(u"progress.bin"));
        const auto style = GetWindowLongPtrW(popup(), GWL_EXSTYLE);
        QVERIFY((style & WS_EX_NOACTIVATE) && (style & WS_EX_TOPMOST));
        MONITORINFO info {sizeof info};
        QVERIFY(GetMonitorInfoW(MonitorFromWindow(popup(), MONITOR_DEFAULTTONEAREST), &info));
        RECT box {};
        QVERIFY(GetWindowRect(popup(), &box));
        QVERIFY(box.right <= info.rcWork.right && box.bottom <= info.rcWork.bottom);
        QVERIFY(info.rcWork.right - box.right < 64 && info.rcWork.bottom - box.bottom < 64);
        QTRY_VERIFY(caption().contains(u"128 KiB"));
        pressPopup(u"Pause"_s);
        QTRY_VERIFY(caption().contains(u"Paused"));
        hold = false;
        pressPopup(u"Resume"_s);
        QTRY_VERIFY(caption().contains(u"Complete"));
        QCOMPARE(read(path(u"progress.bin"_s)), payload);
        pressPopup(u"Show in folder"_s);
        QTRY_COMPARE(QFileInfo(revealed), QFileInfo(path(u"progress.bin"_s)));
        hold = true;
        action(u"add"_s, link + u"second.bin"_s);
        QTest::qWait(3250);
        QVERIFY(caption().contains(u"second.bin"));
        QVERIFY(!caption().contains(u"progress.bin"));
        event(u"click"_s, u"pauseAll"_s);
        hold = false;
        event(u"click"_s, u"resumeAll"_s);
        QTRY_VERIFY(caption().contains(u"Complete"));
        QTRY_VERIFY(!popup());
        QCOMPARE(read(path(u"second.bin"_s)), payload);
    }

    void progressControls()
    {
        hold = true;
        action(u"add"_s, link + u"held.bin"_s);
        QTRY_COMPARE(ranged, 4);
        pressPopup(u"History"_s);
        QTRY_VERIFY(history.has_value());
        pressPopup(u"Hide"_s);
        QTRY_VERIFY(!popup());
        QVERIFY(QJsonDocument(query()).toJson().contains("128 KiB"));
        event(u"click"_s, u"pauseAll"_s);
        event(u"click"_s, u"resumeAll"_s);
        QTRY_VERIFY(popup());
        pressPopup(u"Cancel"_s);
        QTest::qWait(int(GetDoubleClickTime()) + 100);
        QCOMPARE(query().size(), 2);
        pressPopup(u"Confirm"_s);
        QTRY_COMPARE(query().size(), 1);
        QTRY_VERIFY(!popup());
        QVERIFY(QDir(work).entryList({u"*.part"_s}, QDir::Files | QDir::Hidden).isEmpty());
    }

    void nativeMessaging()
    {
        using namespace downloads::native;
        // No live browser, HKCU registration or user credentials. Never read
        // or change another instance's mapping, even when the host is running.
        const auto program = package + u"/WinShunBrowser.exe"_s;
        QVERIFY(QFileInfo::exists(program));
        const auto origin = u"chrome-extension://"_s +
            QString::fromLatin1(development ? developmentId : (*chromeId ? chromeId : edgeId)) + u"/"_s;
        const QByteArray key(32, 'a');
        auto sealed = key;
        QVERIFY(CryptProtectMemory(sealed.data(), DWORD(sealed.size()), CRYPTPROTECTMEMORY_SAME_LOGON));
        ws::win32::UniqueHandle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
            PAGE_READWRITE, 0, 32, mappingName));
        const auto error = GetLastError();
        QVERIFY(mapping.valid());
        if (error == ERROR_ALREADY_EXISTS)
            QSKIP("A browser session is already active");
        auto* view = MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, 32);
        QVERIFY(view);
        CopyMemory(view, sealed.constData(), 32);
        UnmapViewOfFile(view);

        auto invoke = [&](const QString& caller, const QByteArray& payload, int expected) {
            QProcess child;
            child.start(program, {caller});
            QVERIFY(child.waitForStarted(3000));
            const DWORD length = DWORD(payload.size());
            QCOMPARE(child.write(reinterpret_cast<const char*>(&length), sizeof length), qint64(sizeof length));
            QCOMPARE(child.write(payload), payload.size());
            child.closeWriteChannel();
            QVERIFY(child.waitForFinished(3000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), expected);
            const auto result = child.readAllStandardOutput();
            if (expected) {
                QVERIFY(result.isEmpty());
                return;
            }
            QVERIFY(result.size() >= 4);
            DWORD size = 0;
            CopyMemory(&size, result.constData(), sizeof size);
            QCOMPARE(size, DWORD(result.size() - 4));
            QCOMPARE(QJsonDocument::fromJson(result.mid(4)).object().value(u"key"_s).toString(),
                QString::fromLatin1(key.toHex()));
        };
        invoke(origin, R"({"op":"connect"})", 0);
        invoke(origin, R"({"op":"unknown"})", 2);
        invoke(origin + u"other"_s, R"({"op":"connect"})", 1);
    }

    void browser()
    {
        call(u"action"_s, {{u"trigger"_s, u"status"_s}, {u"action"_s, u"extension"_s}});
        QCOMPARE(QFileInfo(revealed), QFileInfo(package + u"/browser/manifest.json"_s));
        QVERIFY(QFileInfo::exists(revealed));
        QTcpServer available;
        if (!available.listen(QHostAddress::LocalHost, 41687))
            QSKIP("Local port 41687 in use. Leave an existing browser bridge alone.");
        available.close();
        const auto node = QStandardPaths::findExecutable(u"node.exe"_s);
        if (node.isEmpty())
            QSKIP("Install Node 22+ to test the browser extension");
        const auto script = QFINDTESTDATA("download-browser.mjs");
        QVERIFY(!script.isEmpty());
        const auto code = (QUuid::createUuid().toRfc4122() + QUuid::createUuid().toRfc4122()).toBase64();
        auto configure = [&](const QString& key) {
            Object settings {{u"folder"_s, work}, {u"browserKey"_s, key}};
            send({{u"method"_s, u"settingsChanged"_s}, {u"params"_s, Object {{u"settings"_s, settings}}}});
            QCOMPARE(query({}, u"command"_s).size(), 1); // settings processed
        };
        configure(u"incomplete"_s);
        QVERIFY(available.listen(QHostAddress::LocalHost, 41687));
        available.close();
        configure(QString::fromLatin1(code));
        auto args = u"\"%1\" \"%2\" \"%3/browser\" %4 %5"_s.arg(node, script, package, link, QString::fromLatin1(code));
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE reader = nullptr, writer = nullptr;
        QVERIFY(CreatePipe(&reader, &writer, &sa, 65536));
        ws::win32::UniqueHandle logIn(reader), logOut(writer);
        QVERIFY(SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0));
        STARTUPINFOW si {};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdError = si.hStdOutput = writer;
        PROCESS_INFORMATION pi {};
        QVERIFY(CreateProcessW(qUtf16Printable(node), reinterpret_cast<LPWSTR>(args.data()), nullptr, nullptr,
            TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
        CloseHandle(pi.hThread);
        logOut.reset();
        ws::win32::UniqueHandle worker(pi.hProcess);
        QTRY_VERIFY_WITH_TIMEOUT(WaitForSingleObject(worker.get(), 0) == WAIT_OBJECT_0, 18000);
        DWORD codeOut = 0;
        QVERIFY(GetExitCodeProcess(worker.get(), &codeOut));
        if (codeOut) {
            char diagnostic[8192] {};
            DWORD count = 0;
            ReadFile(reader, diagnostic, sizeof(diagnostic)-1, &count, nullptr);
            QFAIL(diagnostic);
        }
        QTRY_COMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
        QTRY_COMPARE(read(path(u"movie.mp4"_s)), payload);
        QCOMPARE(query().size(), 3);
        configure({});
        QVERIFY(available.listen(QHostAddress::LocalHost, 41687));
    }

    void progressAdaptive_data()
    {
        QTest::addColumn<int>("cap");
        QTest::newRow("16") << 16;
        QTest::newRow("32") << 32;
    }

    void progressAdaptive()
    {
        QFETCH(int, cap);
        payload = payload.repeated(48);
        hold = true;
        send({{u"method"_s, u"settingsChanged"_s}, {u"params"_s, Object {
            {u"settings"_s, Object {{u"folder"_s, work}, {u"connections"_s, QString::number(cap)}}}}}});
        action(u"add"_s, link + u"paced.bin"_s);
        QTRY_COMPARE(ranged, 4);
        QTRY_VERIFY_WITH_TIMEOUT(caption().contains(u"%1 connections"_s.arg(cap)), 5500);
        QCOMPARE(ranged, cap);
        pressPopup(u"Pause"_s);
        QTRY_VERIFY(caption().contains(u"Paused"));
        stop();
        requests.clear();
        hold = false;
        start();
        event(u"click"_s, u"resumeAll"_s);
        QTRY_VERIFY(QFileInfo::exists(path(u"paced.bin"_s)));
        QCOMPARE(read(path(u"paced.bin"_s)), payload);
        QVERIFY(requests.size() > cap);
        for (const auto& request : requests)
            QVERIFY(!request.toLower().contains("if-range:") || !request.contains("bytes=0-"));
    }

    void rebalanceStalled()
    {
        payload = payload.repeated(16);
        action(u"add"_s, link + u"stalled.bin"_s);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path(u"stalled.bin"_s)), 6500);
        QCOMPARE(read(path(u"stalled.bin"_s)), payload);
        QVERIFY(ranged > 5); // four initial ranges, idle workers and one reconnect
        int probes = 0, recovered = 0;
        for (const auto& request : requests) {
            probes += request.contains("bytes=0-0\r\n");
            recovered += request.contains("bytes=32768-");
        }
        QCOMPARE(probes, 1);
        QCOMPARE(recovered, 1);
    }

    void progressBusyServer()
    {
        hold = true;
        action(u"add"_s, link + u"busy.bin"_s);
        QTRY_VERIFY_WITH_TIMEOUT(caption().contains(u"2 connections"), 4000);
        QTRY_VERIFY(caption().contains(u"64.0 KiB"));
        pressPopup(u"Pause"_s);
        QTRY_VERIFY(caption().contains(u"Paused"));
        hold = false;
        pressPopup(u"Resume"_s);
        QTRY_VERIFY(QFileInfo::exists(path(u"busy.bin"_s)));
        QCOMPARE(read(path(u"busy.bin"_s)), payload);
    }

    void parallelAndNoOverwrite()
    {
        QFile old(path(u"file.bin"_s));
        QVERIFY(old.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        old.write("keep");
        old.close();
        action(u"add"_s, link + u"file.bin?x=1&y=2#fragment"_s);
        QTRY_COMPARE(notifications.size(), 1);
        QCOMPARE(ranged, 4);
        QCOMPARE(read(old.fileName()), QByteArray("keep"));
        QCOMPARE(read(path(u"file (1).bin"_s)), payload);
        for (const auto& request : requests) {
            QVERIFY(request.startsWith("GET /file.bin?x=1&y=2 HTTP/"));
            if (!request.contains("bytes=0-0"))
                QVERIFY(request.toLower().contains("if-range: \"one\""));
        }
    }

    void streamingAndErrors()
    {
        action(u"add"_s, link + u"stream"_s);
        action(u"add"_s, link + u"empty"_s);
        action(u"add"_s, link + u"missing.bin"_s);
        action(u"add"_s, link + u"broken.bin"_s);
        action(u"add"_s, link + u"noversion.bin"_s);
        QTRY_COMPARE(notifications.size(), 5);
        QCOMPARE(read(path(u"测试.txt"_s)), QByteArray("hello"));
        QVERIFY(QFileInfo::exists(path(u"empty"_s)));
        QCOMPARE(QFileInfo(path(u"empty"_s)).size(), 0);
        QVERIFY(!QFileInfo::exists(path(u"missing.bin"_s)));
        QVERIFY(!QFileInfo::exists(path(u"broken.bin"_s)));
        QCOMPARE(read(path(u"noversion.bin"_s)), payload);
        QVERIFY(QJsonDocument(query()).toJson().contains("HTTP 404"));
    }

    void retryRedirectAndLostRanges()
    {
        action(u"add"_s, link + u"retry.bin"_s);
        action(u"add"_s, link + u"redirect"_s);
        action(u"add"_s, link + u"fallback.bin"_s);
        event(u"close"_s, {});
        QTRY_COMPARE(notifications.size(), 3);
        QCOMPARE(read(path(u"retry.bin"_s)), payload);
        QCOMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
        QCOMPARE(read(path(u"fallback.bin"_s)), payload);
        QVERIFY(requests.at(1).startsWith("GET /retry.bin "));
    }

    void shutdownDuringTransfer()
    {
        hold = true;
        action(u"add"_s, link + u"shutdown.bin"_s);
        QTRY_VERIFY(QJsonDocument(query()).toJson().contains("128 KiB"));
        stop();
        hold = false;
        requests.clear();
        start();
        const auto items = query();
        QCOMPARE(items.size(), 2);
        QVERIFY(requests.isEmpty());
        QVERIFY(QJsonDocument(items).toJson().contains("Paused"));
        send({{u"method"_s, u"settingsChanged"_s}, {u"params"_s, Object {
            {u"settings"_s, Object {{u"folder"_s, work}, {u"connections"_s, u"1"_s}}}}}});
        event(u"click"_s, u"resumeAll"_s);
        QTRY_COMPARE(notifications.size(), 1);
        QCOMPARE(read(path(u"shutdown.bin"_s)), payload);
        QCOMPARE(requests.size(), 5); // probe plus the four saved ranges
    }

    void restart_data()
    {
        QTest::addColumn<bool>("replace");
        QTest::newRow("resume") << false;
        QTest::newRow("same-length-new-version") << true;
    }

    void restart()
    {
        QFETCH(bool, replace);
        hold = true;
        action(u"add"_s, link + u"data.bin?auth=secret"_s);
        QTRY_COMPARE(ranged, 4);
        QTRY_VERIFY(QJsonDocument(query()).toJson().contains("128 KiB"));
        const QString id = query().at(1).toObject().value(u"id"_s).toString();
        event(u"itemAction"_s, u"jobs"_s, id, u"pause"_s);
        QVERIFY(QJsonDocument(query()).toJson().contains("Paused"));
        stop();
        QVERIFY(!read(path(u"downloads.dat"_s)).contains("secret"));
        requests.clear();
        hold = false;
        if (replace) {
            version = "two";
            payload.fill('Z');
        }
        start();
        QVERIFY(QJsonDocument(query()).toJson().contains("Paused"));
        QVERIFY(requests.isEmpty());
        action(id, {}, u"resume"_s);
        QTRY_COMPARE(notifications.size(), 1);
        QCOMPARE(read(path(u"data.bin"_s)), payload);
        bool resumed = false;
        for (const auto& request : requests)
            resumed |= request.contains("bytes=32768-");
        QCOMPARE(resumed, !replace);
    }

    void queueAndDiscard()
    {
        hold = true;
        action(u"add"_s, link + u"data.bin"_s);
        action(u"add"_s, link + u"data.bin"_s);
        action(u"add"_s, link + u"plain"_s);
        QTRY_COMPARE(ranged, 4);
        const auto items = query();
        QCOMPARE(items.size(), 3);
        QVERIFY(QJsonDocument(items).toJson().contains("Queued"));
        QVERIFY(!QFileInfo::exists(path(u"_CON.txt"_s)));
        const QString id = items.at(1).toObject().value(u"id"_s).toString();
        event(u"itemAction"_s, u"jobs"_s, id, u"pause"_s);
        QTRY_COMPARE(read(path(u"_CON.txt"_s)), QByteArray("plain"));
        event(u"itemAction"_s, u"jobs"_s, id, u"remove"_s);
        QCOMPARE(query().size(), 3);
        event(u"itemAction"_s, u"jobs"_s, id, u"confirm"_s);
        QCOMPARE(query().size(), 2);
        QVERIFY(QDir(work).entryList({u"*.part"_s}, QDir::Files | QDir::Hidden).isEmpty());
    }
};

} // namespace

QTEST_GUILESS_MAIN(DownloadPluginTest)
#include "tst_downloadplugin.moc"
