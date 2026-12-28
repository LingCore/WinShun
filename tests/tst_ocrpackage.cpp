#include "platform/FormulaModel.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"
#include "platform/PaddleOcr.h"
#include "platform/Http.h"
#include "CaptureOcr.h"
#include "Version.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QTemporaryDir>
#include <QtTest>

#include <miniz.h>

#include <cstdio>

#include "TestJunction.h"

using namespace Qt::StringLiterals;

namespace {
QByteArray archive(const QList<QPair<QString, QByteArray>>& files)
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0))
        return {};
    const auto close = qScopeGuard([&] { mz_zip_writer_end(&zip); });
    for (const auto& [name, data] : files) {
        if (!mz_zip_writer_add_mem(&zip, name.toUtf8().constData(), data.constData(), static_cast<size_t>(data.size()), MZ_BEST_COMPRESSION))
            return {};
    }
    void* buffer = nullptr;
    size_t size = 0;
    if (!mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size))
        return {};
    const QByteArray result(static_cast<const char*>(buffer), static_cast<qsizetype>(size));
    mz_free(buffer);
    return result;
}

QList<QPair<QString, QByteArray>> smallFiles()
{
    return {{u"onnxruntime.dll"_s, "runtime"}, {u"ocr/PP-OCRv6_det_tiny.onnx"_s, "detector"},
        {u"ocr/PP-OCRv6_rec_tiny.onnx"_s, "recognizer"}};
}

ws::ocr::Package smallPackage()
{
    ws::ocr::Package spec {QString(ws::ocr::kVersion), u"test.zip"_s, 300, {}};
    for (const auto& [path, bytes] : smallFiles())
        spec.files.append({path, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(), bytes.size()});
    return spec;
}

HANDLE holdDirectoryWithoutDeleteSharing(const QString& path)
{
    return ::CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

std::jthread releaseDirectoryShortly(HANDLE directory)
{
    return std::jthread([directory] {
        using namespace std::chrono_literals;
        std::this_thread::sleep_for(400ms);
        ::CloseHandle(directory);
    });
}

// The formula model's three files, small: each its name fifty times.
QByteArray formulaBytes(const QString& name)
{
    return name.toUtf8().repeated(50);
}

ws::formula::Spec smallFormulaSpec()
{
    ws::formula::Spec spec {QString(ws::ocr::kFormulaVersion), {u"https://a.example/m/"_s, u"https://b.example/m/"_s}, {}};
    for (const char16_t* name : ws::ocr::kFormulaFiles) {
        const QByteArray bytes = formulaBytes(QString(name));
        spec.files.append({QString(name), QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(), bytes.size()});
    }
    return spec;
}

// Serves the files as published, but for what `serve` changes: a status
// other than 200, or bytes other than the file's.
ws::formula::Fetcher formulaWeb(QStringList* asked, std::function<void(const QString& url, int* status, QByteArray* body)> serve = {})
{
    return [asked, serve](const QString& url, qint64 offset, qint64 maxBytes, const ws::http::Sink& sink) {
        if (asked)
            asked->append(url);
        ws::http::Response response {offset > 0 ? 206 : 200, {}, 0};
        QByteArray body = formulaBytes(url.section(u'/', -1));
        if (serve)
            serve(url, &response.status, &body);
        if (response.status != 200 && response.status != 206)
            return response;
        body = body.mid(offset);
        if (body.size() > maxBytes)
            response.error = ERROR_FILE_TOO_LARGE;
        else if (!sink(body.constData(), body.size()))
            response.error = ERROR_CANCELLED;
        return response;
    };
}

int readComponent(const QString& root)
{
    ws::ocr::setComponentsRoot(root);
    const QString noLegacy = root + u"/no-bundled-copy"_s;
    if (ws::ocr::folder(noLegacy) != QDir(root).filePath(QString(ws::ocr::kVersion)))
        return 2;
    QImage image(700, 100, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(u"Microsoft YaHei UI"_s);
        font.setPixelSize(28);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(12, 55, u"Invoice 123.45 测试成功"_s);
    }
    ws::ocr::setComponentsRoot(root + u"/not-installed"_s);
    ws::capture::CaptureOcr::setProgramFolder(noLegacy);
    ws::capture::CaptureOcr reader;
    reader.read(image, 1.0);
    if (!reader.needsPackage() || reader.busy() || !reader.text().isEmpty())
        return 3;
    QSignalSpy setup(&reader, &ws::capture::CaptureOcr::setupRequested);
    reader.setupRecognition();
    if (setup.count() != 1)
        return 4;
    QSignalSpy ocrChanged(&reader, &ws::capture::CaptureOcr::changed);
    reader.discardPending();
    if (ocrChanged.count() != 1)
        return 14;
    reader.discardPending();
    if (ocrChanged.count() != 1)
        return 15;
    reader.retry();
    if (reader.needsPackage() || reader.busy())
        return 5;
    reader.read(image, 1.0);
    ws::ocr::setComponentsRoot(root);
    reader.retry(); // uses the original picture, with no network access or second capture
    QElapsedTimer waiting;
    waiting.start();
    while (reader.busy() && waiting.elapsed() < 15000) {
        QCoreApplication::processEvents();
        QThread::msleep(10);
    }
    if (reader.busy() || reader.needsPackage())
        return 5;
    const QString text = reader.text();
    qInfo().noquote() << "Installed component recognition:" << text;
    return text.contains(u"123.45") && text.contains(u"测试成功") ? 0 : 6;
}

// A line of Japanese read by the installed component: 0 with the larger
// reading model and the kana read, 20 with the user's own model and the kana
// read, 10 with the tiny one and none read (it has no kana); anything else
// is wrong.
int readJapanese(const QString& root)
{
    ws::ocr::setComponentsRoot(root);
    QImage image(700, 100, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(u"Yu Gothic UI"_s);
        font.setPixelSize(28);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(12, 55, u"設定を保存しますか 2026年"_s);
    }
    QString error;
    const std::unique_ptr<ws::PaddleOcr> reader = ws::PaddleOcr::load(root + u"/no-bundled-copy"_s, 2, &error);
    QStringList lines;
    if (!reader || !reader->read(image, &lines, &error)) {
        qInfo().noquote() << "Japanese reading failed:" << error;
        return 2;
    }
    const QString text = lines.join(u' ');
    qInfo().noquote() << "Japanese read by the" << (reader->own() ? "user's own" : reader->precise() ? "larger" : "tiny") << "model:" << text;
    const bool kana = text.contains(u"を保存しますか");
    if (reader->own())
        return kana && text.contains(u"2026") ? 20 : 26;
    if (reader->precise())
        return kana && text.contains(u"2026") && !reader->unsure() ? 0 : 6;
    return kana || !reader->unsure() ? 7 : 10; // no kana: other characters, and it says so
}

// A line of another language's words drawn and read by what `root` has
// installed: 30 read by the user's own model (a language's is one) with
// `expected` in it, 36 by it without, 31 by another model, 2 no reading.
int readWords(const QString& root, const QString& fontFamily, const QString& words, const QString& expected)
{
    ws::ocr::setComponentsRoot(root);
    QImage image(900, 100, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        QFont font(fontFamily);
        font.setPixelSize(30);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(12, 60, words);
    }
    QString error;
    const std::unique_ptr<ws::PaddleOcr> reader = ws::PaddleOcr::load(root + u"/no-bundled-copy"_s, 2, &error);
    QStringList lines;
    if (!reader || !reader->read(image, &lines, &error)) {
        qInfo().noquote() << "reading failed:" << error;
        return 2;
    }
    const QString text = lines.join(u' ');
    std::fputs(text.toUtf8().constData(), stdout); // for the test's log, as UTF-8
    if (!reader->own())
        return 31;
    return QString(text).remove(u' ').contains(QString(expected).remove(u' ')) ? 30 : 36;
}
}

class TestOcrPackage : public QObject {
    Q_OBJECT
    static QList<QPair<QString, QByteArray>> realFiles()
    {
        QList<QPair<QString, QByteArray>> files;
        const QString build = QCoreApplication::applicationDirPath();
        for (const auto& item : ws::ocr::package().files) {
            QString source = QDir(build).filePath(item.path);
            if (item.path == u"licenses/onnxruntime/LICENSE.txt")
                source = build + u"/_deps/onnxruntime-win-x64-1.30.0/LICENSE"_s;
            else if (item.path == u"licenses/onnxruntime/ThirdPartyNotices.txt")
                source = build + u"/_deps/onnxruntime-win-x64-1.30.0/ThirdPartyNotices.txt"_s;
            else if (item.path == u"licenses/paddleocr.txt")
                source = u":/components/paddleocr-license.txt"_s;
            QFile file(source);
            if (!file.open(QIODevice::ReadOnly))
                return {};
            files.append({item.path, file.readAll()});
        }
        return files;
    }

private slots:
    void noPartialInstallation()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto spec = smallPackage();
        std::atomic_bool cancelled {false};
        auto files = smallFiles();
        files.removeLast();
        QVERIFY(!ws::ocr::install(archive(files), root.path(), spec, cancelled).isEmpty());
        QVERIFY(!QFileInfo::exists(root.filePath(spec.version)));
        files = smallFiles();
        files[0].second[0] = 'X';
        QVERIFY(!ws::ocr::install(archive(files), root.path(), spec, cancelled).isEmpty());
        QVERIFY(!QFileInfo::exists(root.filePath(spec.version)));
        cancelled = true;
        QVERIFY(!ws::ocr::install(archive(smallFiles()), root.path(), spec, cancelled).isEmpty());
        QVERIFY(!QFileInfo::exists(root.filePath(spec.version)));
        cancelled = false;
        QCOMPARE(ws::ocr::install(archive(smallFiles()), root.path(), spec, cancelled), QString());
        QVERIFY(QFileInfo::exists(root.filePath(spec.version + u"/.ready"_s)));
    }

    void unexpectedAndDuplicateEntriesAreRejected()
    {
        QTemporaryDir root;
        const auto spec = smallPackage();
        std::atomic_bool cancelled {false};
        for (const QString& name : {u"../outside.txt"_s, u"ocr/../../outside.txt"_s, u"extra.exe"_s, u"onnxruntime.dll"_s}) {
            auto files = smallFiles();
            files.append({name, "unexpected"});
            QVERIFY(!ws::ocr::install(archive(files), root.path(), spec, cancelled).isEmpty());
            QVERIFY(!QFileInfo::exists(root.filePath(spec.version)));
        }
    }

    void failedReplacementKeepsInstalledFiles()
    {
        QTemporaryDir root;
        const auto spec = smallPackage();
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::install(archive(smallFiles()), root.path(), spec, cancelled), QString());
        auto files = smallFiles();
        files[1].second[0] = 'X';
        QVERIFY(!ws::ocr::install(archive(files), root.path(), spec, cancelled).isEmpty());
        QFile kept(root.filePath(spec.version + u"/ocr/PP-OCRv6_det_tiny.onnx"_s));
        QVERIFY(kept.open(QIODevice::ReadOnly));
        QCOMPARE(kept.readAll(), QByteArray("detector"));
    }

    void runtimeInstallRetriesAfterDirectoryUse()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto spec = smallPackage();
        const QByteArray bytes = archive(smallFiles());
        const std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::install(bytes, root.path(), spec, cancelled), QString());
        const QString destination = root.filePath(spec.version);
        const HANDLE open = holdDirectoryWithoutDeleteSharing(destination);
        QVERIFY(open != INVALID_HANDLE_VALUE);
        const auto release = releaseDirectoryShortly(open);

        QCOMPARE(ws::ocr::install(bytes, root.path(), spec, cancelled), QString());
        QVERIFY(QFileInfo::exists(QDir(destination).filePath(u".ready"_s)));
        QVERIFY(QDir(root.path()).entryList({u"*.previous-*"_s}, QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
    }

    void sweepLeftoversCleansStaleAndObsoleteComponentFolders()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QDir dir(root.path());
        const auto touch = [&](const QString& relative) {
            const QString path = dir.filePath(relative);
            QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write("data"), 4);
        };

        // Current valid components and unrelated user folder must stay.
        touch(QString(ws::ocr::kVersion) + u"/.ready"_s);
        touch(QString(ws::ocr::kPreciseVersion) + u"/.ready"_s);
        touch(QString(ws::ocr::kOwnVersion) + u"/.ready"_s);
        touch(QString(ws::ocr::kFormulaVersion) + u"/.ready"_s);
        touch(u"custom-user-folder/notes.txt"_s);

        // Stale backups, interrupted staging dirs, and obsolete ppocr version should go.
        touch(QString(ws::ocr::kVersion) + u".previous-1111/onnxruntime.dll"_s);
        touch(u"ocr-install-abc123/onnxruntime.dll"_s);
        touch(u"ocr-model-def456/model.onnx"_s);
        touch(u"ocr-own-ghi789/model.onnx"_s);
        touch(u"formula-jkl012/encoder_model.onnx"_s);
        touch(u"ppocr-v5-ort1.20.0-x64/.ready"_s);

        // A lock held for an in-progress install protects its own staging folders.
        {
            QLockFile formulaLock(dir.filePath(u"formula-install.lock"_s));
            QVERIFY(formulaLock.tryLock(0));
            const int removed = ws::ocr::sweepLeftovers(root.path());
            QCOMPARE(removed, 5);
            QVERIFY(QFileInfo::exists(dir.filePath(u"formula-jkl012"_s)));
        }

        // Once unlocked, the interrupted formula staging dir is swept too.
        QCOMPARE(ws::ocr::sweepLeftovers(root.path()), 1);
        QVERIFY(!QFileInfo::exists(dir.filePath(u"formula-jkl012"_s)));

        // Valid components and unrelated folders remain intact.
        QVERIFY(QFileInfo::exists(dir.filePath(QString(ws::ocr::kVersion) + u"/.ready"_s)));
        QVERIFY(QFileInfo::exists(dir.filePath(QString(ws::ocr::kPreciseVersion) + u"/.ready"_s)));
        QVERIFY(QFileInfo::exists(dir.filePath(QString(ws::ocr::kOwnVersion) + u"/.ready"_s)));
        QVERIFY(QFileInfo::exists(dir.filePath(QString(ws::ocr::kFormulaVersion) + u"/.ready"_s)));
        QVERIFY(QFileInfo::exists(dir.filePath(u"custom-user-folder/notes.txt"_s)));

        // A junction named like a stale folder is never followed or deleted.
        QTemporaryDir outside;
        QVERIFY(outside.isValid());
        MadeLinks links;
        const QString precious = outside.filePath(u"keep.txt"_s);
        {
            QFile f(precious);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write("keep"), 4);
        }
        const QString link = dir.filePath(u"ppocr-v4-link"_s);
        links << link;
        QVERIFY(makeJunction(link, outside.path()));
        QCOMPARE(ws::ocr::sweepLeftovers(root.path()), 0);
        QVERIFY(QFileInfo::exists(precious));
    }

    void formulaInstallRetriesAfterDirectoryUse()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString before = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(before); });
        ws::ocr::setComponentsRoot(root.path());
        const auto spec = smallFormulaSpec();
        std::jthread release;
        bool heldStagingFolder = false;
        const auto fetch = formulaWeb(nullptr, [&](const QString& url, int*, QByteArray*) {
            if (!url.endsWith(spec.files.back().name))
                return;
            const auto directories = QDir(root.path()).entryList({u"formula-*"_s}, QDir::Dirs);
            if (directories.size() != 1)
                return;
            const HANDLE open = holdDirectoryWithoutDeleteSharing(root.filePath(directories.front()));
            if (open != INVALID_HANDLE_VALUE) {
                heldStagingFolder = true;
                release = releaseDirectoryShortly(open);
            }
        });
        const std::atomic_bool cancelled {false};
        const QString error = ws::formula::install(spec, spec.sources, fetch, {}, cancelled);
        QVERIFY(heldStagingFolder);
        QCOMPARE(error, QString());
        QCOMPARE(ws::ocr::formulaModel(), root.filePath(spec.version));
    }

    void legacyAndSharedCopiesAreLocatedWithoutMovingData()
    {
        QTemporaryDir temporary;
        const QString before = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(before); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"用户组件"_s));
        const QString legacy = temporary.filePath(u"旧版程序"_s);
        for (const auto& [name, bytes] : smallFiles()) {
            const QString target = QDir(legacy).filePath(name);
            QVERIFY(QDir().mkpath(QFileInfo(target).absolutePath()));
            QFile file(target);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
        }
        QCOMPARE(ws::ocr::folder(legacy), legacy);
        QCOMPARE(ws::ocr::folder(temporary.filePath(u"empty"_s)), QString());
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::install(archive(smallFiles()), ws::ocr::componentsRoot(), smallPackage(), cancelled), QString());
        QCOMPARE(ws::ocr::folder(legacy), QDir(ws::ocr::componentsRoot()).filePath(QString(ws::ocr::kVersion)));
        QVERIFY(QFileInfo::exists(QDir(legacy).filePath(u"onnxruntime.dll"_s)));
    }

    void realPinnedPackageInstallsAndReadsOffline()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto files = realFiles();
        const auto spec = ws::ocr::package();
        QCOMPARE(spec.files.size(), 6);
        QCOMPARE(files.size(), spec.files.size());
        std::atomic_bool cancelled {false};
        const QString root = temporary.filePath(u"用户 组件"_s);
        QCOMPARE(ws::ocr::install(archive(files), root, spec, cancelled), QString());
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {u"--read-component"_s, root});
        QVERIFY(child.waitForFinished(30000));
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QVERIFY2(child.exitCode() == 0, child.readAll().constData());
        // The child has exited, so its loaded DLL no longer holds the test folder.
    }

    void downloadCancellationAndRetryUseTheRealHttpPath()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const QByteArray beforeSource = qgetenv("WINSHUN_OCR_PACKAGE");
        const bool hadSource = qEnvironmentVariableIsSet("WINSHUN_OCR_PACKAGE");
        const auto restore = qScopeGuard([&] {
            ws::ocr::setComponentsRoot(beforeRoot);
            if (hadSource) qputenv("WINSHUN_OCR_PACKAGE", beforeSource);
            else qunsetenv("WINSHUN_OCR_PACKAGE");
        });
        ws::ocr::setComponentsRoot(temporary.filePath(u"组件"_s));
        ws::http::setProxy(ws::http::Proxy::None);
        const auto files = realFiles();
        QCOMPARE(files.size(), 6);
        const QByteArray payload = archive(files);
        QVERIFY(!payload.isEmpty());
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        bool slow = true;
        bool corrupt = false;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, sent = false, request = QByteArray()]() mutable {
                request += socket->readAll();
                if (!request.contains("\r\n\r\n")) return;
                if (sent) return;
                sent = true;
                if (request.startsWith("GET /mirror-unavailable ")) {
                    socket->write("HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                const QByteArray body = corrupt || request.startsWith("GET /mirror-corrupt ") ? QByteArray("not an OCR archive") : payload;
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n");
                if (!slow) {
                    socket->write(body);
                    socket->disconnectFromHost();
                    return;
                }
                auto* timer = new QTimer(socket);
                connect(timer, &QTimer::timeout, socket, [socket, timer, body, offset = qsizetype(0)]() mutable {
                    const QByteArray part = body.mid(offset, 128 * 1024);
                    offset += part.size();
                    socket->write(part);
                    if (offset == body.size()) {
                        timer->stop();
                        socket->disconnectFromHost();
                    }
                });
                timer->start(20);
            });
        });
        qputenv("WINSHUN_OCR_PACKAGE", (u"http://127.0.0.1:%1/ocr.zip"_s.arg(server.serverPort())).toUtf8());
        ws::OcrPackage model(nullptr, temporary.filePath(u"no-bundled-copy"_s));
        ws::OcrPackage observer(nullptr, temporary.filePath(u"another-no-bundled-copy"_s));
        QVERIFY(!model.available());
        model.download();
        QTRY_VERIFY_WITH_TIMEOUT(model.progress() > 0.03, 10000);
        model.cancel();
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 10000);
        QVERIFY(!model.available());
        QVERIFY(ws::ocr::installedFolder().isEmpty());
        slow = false;
        corrupt = true;
        model.download();
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 10000);
        QVERIFY(!model.available());
        QVERIFY(!model.status().isEmpty());
        corrupt = false;
        model.download();
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(), 15000);
        QVERIFY2(model.available(), qUtf8Printable(model.status()));
        QCOMPARE(model.progress(), 1.0);
        QTRY_VERIFY(observer.available());

        // Exercise the production mirror order and real WinHTTP path. Only the
        // transport destination is mapped to our server; validation and retry
        // selection still use the app's real GitHub/component URLs.
        qunsetenv("WINSHUN_OCR_PACKAGE");
        ws::ocr::setComponentsRoot(temporary.filePath(u"镜像组件"_s));
        QMutex triedMutex;
        QStringList tried;
        const ws::download::Fetcher mirroredWeb = [&](const QString& url, qint64 limit, const ws::download::Progress& progress) {
            {
                const QMutexLocker lock(&triedMutex);
                tried.append(url);
            }
            const QString route = url.startsWith(u"https://gh-proxy.com/") ? u"/mirror-unavailable"_s
                : url.startsWith(u"https://ghfast.top/") ? u"/mirror-corrupt"_s : u"/valid"_s;
            auto response = ws::http::get(u"http://127.0.0.1:%1"_s.arg(server.serverPort()) + route, {}, 5000, limit,
                ws::http::Session::Own, progress);
            return ws::download::Fetched {response.status, std::move(response.body), response.error};
        };
        ws::OcrPackage mirrored(nullptr, temporary.filePath(u"no-legacy"_s), mirroredWeb);
        mirrored.download();
        QTRY_VERIFY_WITH_TIMEOUT(!mirrored.busy(), 15000);
        QVERIFY2(mirrored.available(), qUtf8Printable(mirrored.status()));
        const QMutexLocker lock(&triedMutex);
        const QString origin = u"https://github.com/LingCore/WinShun/releases/download/v"_s
            + QString::fromLatin1(WINSHUN_VERSION) + u'/' + ws::ocr::package().name;
        QCOMPARE(tried, ws::download::sources(origin));
    }

    // The larger reading model: one file, taken only with its size and hash,
    // found by its receipt, and gone again when removed.
    void preciseModelIsInstalledWholeAndRemoved()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"用户 组件"_s));
        const QByteArray model("a reading model");
        const ws::ocr::Model spec {u"unused"_s, QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex(), model.size()};
        std::atomic_bool cancelled {false};
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        QVERIFY(!ws::ocr::installPrecise("a reading mode1", spec, cancelled).isEmpty()); // same size, another file
        QVERIFY(!ws::ocr::installPrecise(model + model, spec, cancelled).isEmpty());
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        QVERIFY(!QFileInfo::exists(ws::ocr::preciseFolder()));
        cancelled = true;
        QVERIFY(!ws::ocr::installPrecise(model, spec, cancelled).isEmpty());
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        cancelled = false;
        QCOMPARE(ws::ocr::installPrecise(model, spec, cancelled), QString());
        const QString installed = ws::ocr::preciseModel();
        QCOMPARE(QFileInfo(installed).fileName(), QString(ws::ocr::kPreciseModel));
        QFile file(installed);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), model);
        file.close();
        QCOMPARE(ws::ocr::installPrecise(model, spec, cancelled), QString()); // over itself
        QVERIFY(!ws::ocr::preciseModel().isEmpty());
        // Nothing staged is left beside it.
        QCOMPARE(QDir(ws::ocr::componentsRoot()).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList {QString(ws::ocr::kPreciseVersion)});
        // A model without its receipt (a copy cut short) is not used.
        QVERIFY(QFile::remove(ws::ocr::preciseFolder() + u"/.ready"_s));
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        QCOMPARE(ws::ocr::installPrecise(model, spec, cancelled), QString());
        QCOMPARE(ws::ocr::removePrecise(), QString());
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        QVERIFY(!QFileInfo::exists(ws::ocr::preciseFolder()));
        QCOMPARE(ws::ocr::removePrecise(), QString()); // nothing there: nothing to say
    }

    // The settings' row: a download that is not the model is refused and
    // said so, the model is installed, another object sees it, removal too.
    void preciseModelDownloadsAreCheckedAndCanBeRemoved()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"组件"_s));
        const QByteArray model(4096, 'm');
        const ws::ocr::Model spec {u"https://models.example/rec.onnx"_s, QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex(), model.size()};
        QByteArray served(4096, 'x');
        QStringList asked;
        QMutex mutex;
        const ws::download::Fetcher web = [&](const QString& url, qint64, const ws::download::Progress& progress) {
            const QMutexLocker lock(&mutex);
            asked.append(url);
            if (progress)
                progress(served.size());
            return ws::download::Fetched {200, served, 0};
        };
        ws::OcrModel row(nullptr, web, spec);
        ws::OcrModel other(nullptr, web, spec); // the settings window's, beside the program's
        QVERIFY(!row.installed());
        QVERIFY(row.status().isEmpty());
        row.download();
        QVERIFY(row.busy());
        QTRY_VERIFY_WITH_TIMEOUT(!row.busy(), 15000);
        QVERIFY(!row.installed());
        QVERIFY(!row.status().isEmpty());
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        {
            const QMutexLocker lock(&mutex);
            QCOMPARE(asked, QStringList {spec.url}); // a model's address has no mirrors
            served = model;
        }
        QSignalSpy seen(&other, &ws::OcrModel::changed);
        row.download();
        QTRY_VERIFY_WITH_TIMEOUT(!row.busy(), 15000);
        QVERIFY2(row.installed(), qUtf8Printable(row.status()));
        QVERIFY(row.status().isEmpty());
        QCOMPARE(row.progress(), 1.0);
        QTRY_VERIFY_WITH_TIMEOUT(other.installed(), 5000); // by the folder's change
        QVERIFY(seen.count() > 0);
        row.download(); // installed: nothing to do
        QVERIFY(!row.busy());
        row.remove();
        QVERIFY(!row.installed());
        QVERIFY2(row.status().isEmpty(), qUtf8Printable(row.status()));
        QVERIFY(ws::ocr::preciseModel().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!other.installed(), 5000);
        // A file picked by hand that is not the model.
        const QString wrong = temporary.filePath(u"别的.onnx"_s);
        QFile file(wrong);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(4096, 'x'));
        file.close();
        row.installFile(wrong);
        QTRY_VERIFY_WITH_TIMEOUT(!row.busy(), 15000);
        QVERIFY(!row.installed());
        QVERIFY(row.status().contains(QString(ws::ocr::kPreciseModel)));
    }

    // 公式识别's model: each file from the first source that has it as
    // published, the next where one is missing or wrong; found by its
    // receipt; nothing staged left behind; and from a folder of files
    // fetched by hand.
    void formulaModelIsFetchedWholeFromTheFirstGoodSource()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"用户 组件"_s));
        const ws::formula::Spec spec = smallFormulaSpec();
        const QString a = spec.sources[0];
        const QString b = spec.sources[1];
        const QString encoder = QString(ws::ocr::kFormulaFiles[0]);
        const QString decoder = QString(ws::ocr::kFormulaFiles[1]);
        const QString tokenizer = QString(ws::ocr::kFormulaFiles[2]);
        std::atomic_bool cancelled {false};
        QStringList asked;
        // The first source has no encoder and another decoder.
        const auto web = formulaWeb(&asked, [&](const QString& url, int* status, QByteArray* body) {
            if (url == a + encoder)
                *status = 404;
            else if (url == a + decoder)
                (*body)[0] = 'X';
        });
        qint64 received = 0;
        QCOMPARE(ws::formula::install(spec, spec.sources, web, [&](qint64 bytes) { received = bytes; }, cancelled), QString());
        QCOMPARE(received, spec.size());
        QCOMPARE(asked, (QStringList {a + encoder, b + encoder, a + decoder, b + decoder, a + tokenizer}));
        const QString installed = ws::ocr::formulaModel();
        QCOMPARE(installed, QDir(ws::ocr::formulaFolder()).absolutePath());
        for (const ws::formula::File& file : spec.files) {
            QFile in(QDir(installed).filePath(file.name));
            QVERIFY(in.open(QIODevice::ReadOnly));
            QCOMPARE(in.readAll(), formulaBytes(file.name));
        }
        QCOMPARE(QDir(ws::ocr::componentsRoot()).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList {spec.version});
        QCOMPARE(ws::formula::install(spec, spec.sources, web, {}, cancelled), QString()); // over itself
        QCOMPARE(ws::formula::remove(spec), QString());
        QVERIFY(ws::ocr::formulaModel().isEmpty());
        QVERIFY(!QFileInfo::exists(ws::ocr::formulaFolder()));
        QCOMPARE(ws::formula::remove(spec), QString()); // nothing there: nothing to say

        // Not as published anywhere, no network, cancelled: nothing installed, nothing left.
        const auto wrong = formulaWeb(nullptr, [](const QString&, int*, QByteArray* body) { (*body)[0] = 'X'; });
        QVERIFY(ws::formula::install(spec, spec.sources, wrong, {}, cancelled).contains(u"校验"));
        const ws::formula::Fetcher offline = [](const QString&, qint64, qint64, const ws::http::Sink&) {
            return ws::http::Response {0, {}, 12029}; // ERROR_WINHTTP_CANNOT_CONNECT
        };
        QVERIFY(ws::formula::install(spec, spec.sources, offline, {}, cancelled).contains(u"网络"));
        cancelled = true;
        QVERIFY(ws::formula::install(spec, spec.sources, web, {}, cancelled).contains(u"取消"));
        cancelled = false;
        QVERIFY(ws::ocr::formulaModel().isEmpty());
        QCOMPARE(QDir(ws::ocr::componentsRoot()).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList());

        // A folder with two of the three: which are needed is said.
        const QString byHand = temporary.filePath(u"下载的 模型"_s);
        QVERIFY(QDir().mkpath(byHand));
        const auto save = [&](const QString& name, const QByteArray& bytes) {
            QFile out(QDir(byHand).filePath(name));
            return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
        };
        QVERIFY(save(encoder, formulaBytes(encoder)) && save(decoder, formulaBytes(decoder)));
        QVERIFY(ws::formula::install(spec, {byHand + u'/'}, {}, {}, cancelled).contains(tokenizer));
        QVERIFY(save(tokenizer, formulaBytes(tokenizer)));
        QCOMPARE(ws::formula::install(spec, {byHand + u'/'}, {}, {}, cancelled), QString());
        QVERIFY(!ws::ocr::formulaModel().isEmpty());
    }

    // Removing the model takes its own files and nothing a link in its
    // folder leads to: the folder stays, out of use, and is said to.
    // GitHub #594: a download that breaks off on its way (a proxy cutting
    // the connection) goes on from where it stopped, from the same source;
    // one that brings nothing more, or a server that knows no ranges, leaves
    // it to the next source, which starts the file again.
    void formulaModelGoesOnFromWhereADownloadBroke()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"组件"_s));
        const ws::formula::Spec spec = smallFormulaSpec();
        const QString a = spec.sources[0];
        const QString b = spec.sources[1];
        const QString encoder = QString(ws::ocr::kFormulaFiles[0]);
        const QString decoder = QString(ws::ocr::kFormulaFiles[1]);
        const QString tokenizer = QString(ws::ocr::kFormulaFiles[2]);
        std::atomic_bool cancelled {false};
        struct Asked {
            QString url;
            qint64 offset;
            bool operator==(const Asked&) const = default;
        };
        QList<Asked> asked;
        // Source a: the encoder breaks off twice, a third of it each time;
        // the decoder breaks off once and is then sent whole again, the range
        // ignored; the tokenizer brings 10 bytes and then nothing more.
        const ws::formula::Fetcher web = [&](const QString& url, qint64 offset, qint64 maxBytes, const ws::http::Sink& sink) {
            asked.append({url, offset});
            const QByteArray body = formulaBytes(url.section(u'/', -1));
            ws::http::Response response {offset > 0 ? 206 : 200, {}, 0};
            qint64 give = body.size() - offset;
            if (url == a + encoder && offset < body.size() / 3 * 2)
                give = body.size() / 3;
            else if (url == a + decoder)
                give = offset == 0 ? 7 : 0;
            else if (url == a + tokenizer)
                give = offset == 0 ? 10 : 0;
            if (url == a + decoder && offset > 0)
                response.status = 200; // the whole file again: no body is taken (http::download's onlyStatus)
            else if (give > maxBytes)
                response.error = ERROR_FILE_TOO_LARGE;
            else if (give > 0 && !sink(body.constData() + offset, give))
                response.error = ERROR_CANCELLED;
            if (response.error == 0 && response.status != 200 && offset + give < body.size())
                response.error = 12030; // ERROR_WINHTTP_CONNECTION_ERROR
            else if (response.error == 0 && offset == 0 && give < body.size())
                response.error = 12030;
            return response;
        };
        QList<ws::formula::Attempt> attempts;
        qint64 received = 0;
        QCOMPARE(ws::formula::install(spec, spec.sources, web, [&](qint64 bytes) { received = bytes; }, cancelled,
                     [&](const ws::formula::Attempt& attempt) { attempts.append(attempt); }),
            QString());
        QCOMPARE(received, spec.size());
        const qint64 third = formulaBytes(encoder).size() / 3;
        QCOMPARE(asked, (QList<Asked> {{a + encoder, 0}, {a + encoder, third}, {a + encoder, third * 2},
                            {a + decoder, 0}, {a + decoder, 7}, {b + decoder, 0},
                            {a + tokenizer, 0}, {a + tokenizer, 10}, {b + tokenizer, 0}}));
        for (const ws::formula::File& file : spec.files) {
            QFile in(QDir(ws::ocr::formulaModel()).filePath(file.name));
            QVERIFY(in.open(QIODevice::ReadOnly));
            QCOMPARE(in.readAll(), formulaBytes(file.name));
        }
        // Each request as it ended, for the diagnostics.
        QCOMPARE(attempts.size(), asked.size());
        QCOMPARE(attempts[0].file, encoder);
        QCOMPARE(attempts[0].host, u"a.example"_s);
        QCOMPARE(attempts[0].received, third);
        QCOMPARE(attempts[0].error, 12030ul);
        QCOMPARE(attempts[1].offset, third);
        QCOMPARE(attempts[2].status, 206);
        QCOMPARE(attempts[2].error, 0ul);
        QCOMPARE(attempts[2].received, formulaBytes(encoder).size());
        QCOMPARE(attempts[5].host, u"b.example"_s);

        // One source that never gets further than a byte at a time: given up
        // after kResumes, not asked for ever.
        QCOMPARE(ws::formula::remove(spec), QString());
        int requests = 0;
        const ws::formula::Fetcher crawling = [&](const QString& url, qint64 offset, qint64, const ws::http::Sink& sink) {
            ++requests;
            const QByteArray body = formulaBytes(url.section(u'/', -1));
            sink(body.constData() + offset, 1);
            return ws::http::Response {offset > 0 ? 206 : 200, {}, 12030};
        };
        QVERIFY(!ws::formula::install(spec, {a}, crawling, {}, cancelled).isEmpty());
        QCOMPARE(requests, ws::formula::kResumes + 1);
        QVERIFY(ws::ocr::formulaModel().isEmpty());
        QVERIFY(QDir(ws::ocr::componentsRoot()).entryList({u"formula-*"_s}, QDir::Dirs).isEmpty());
    }

    // The same over WinHTTP itself: a server that cuts the connection halfway
    // through each file and answers a Range request with the rest; and one
    // that knows no ranges, whose second answer is not written after the
    // first half.
    void formulaModelResumesOverRealHttp()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"组件"_s));
        ws::http::setProxy(ws::http::Proxy::None);
        const ws::formula::Spec spec = smallFormulaSpec();
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QMutex mutex;
        QList<QByteArray> requests; // "GET /cut/encoder_model.onnx" and its Range, as asked
        connect(&server, &QTcpServer::newConnection, this, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, sent = false, request = QByteArray()]() mutable {
                request += socket->readAll();
                if (!request.contains("\r\n\r\n") || sent)
                    return;
                sent = true;
                const QByteArray path = request.mid(4, request.indexOf(' ', 4) - 4);
                const qsizetype at = request.indexOf("Range: bytes=");
                const qint64 offset = at < 0 ? 0 : request.mid(at + 13, request.indexOf('-', at + 13) - at - 13).toLongLong();
                {
                    const QMutexLocker lock(&mutex);
                    requests.append(path + ' ' + QByteArray::number(offset));
                }
                const QByteArray body = formulaBytes(QString::fromLatin1(path.mid(path.lastIndexOf('/') + 1)));
                const bool ranges = path.startsWith("/cut/");
                if (offset > 0 && ranges) {
                    socket->write("HTTP/1.1 206 Partial Content\r\nContent-Length: " + QByteArray::number(body.size() - offset)
                        + "\r\nContent-Range: bytes " + QByteArray::number(offset) + '-' + QByteArray::number(body.size() - 1) + '/'
                        + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body.mid(offset));
                    socket->disconnectFromHost();
                    return;
                }
                // The whole file promised, half of it sent, the connection cut.
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n"
                    + (path.startsWith("/whole/") ? body : body.left(body.size() / 2)));
                socket->disconnectFromHost();
            });
        });
        const QString base = u"http://127.0.0.1:%1"_s.arg(server.serverPort());
        std::atomic_bool cancelled {false};
        const auto install = [&](const QStringList& sources) {
            QString error = u"not run"_s;
            std::atomic_bool finished {false};
            std::jthread worker([&] {
                error = ws::formula::install(spec, sources, ws::formula::webFetcher(), {}, cancelled);
                finished.store(true);
            });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(finished.load(), 30000); }();
            return error;
        };
        QCOMPARE(install({base + u"/cut/"_s}), QString());
        for (const ws::formula::File& file : spec.files) {
            QFile in(QDir(ws::ocr::formulaModel()).filePath(file.name));
            QVERIFY(in.open(QIODevice::ReadOnly));
            QCOMPARE(in.readAll(), formulaBytes(file.name));
        }
        {
            const QMutexLocker lock(&mutex);
            QCOMPARE(requests.size(), 6); // each file asked twice: from its start, then from its half
            const QByteArray encoder = QString(ws::ocr::kFormulaFiles[0]).toLatin1();
            QCOMPARE(requests[0], "/cut/" + encoder + " 0");
            QCOMPARE(requests[1], "/cut/" + encoder + ' ' + QByteArray::number(formulaBytes(QString::fromLatin1(encoder)).size() / 2));
            requests.clear();
        }
        // No ranges at /norange/: its second answer (200, the half again) is
        // not taken, and the next source has the file whole.
        QCOMPARE(ws::formula::remove(spec), QString());
        QCOMPARE(install({base + u"/norange/"_s, base + u"/whole/"_s}), QString());
        for (const ws::formula::File& file : spec.files) {
            QFile in(QDir(ws::ocr::formulaModel()).filePath(file.name));
            QVERIFY(in.open(QIODevice::ReadOnly));
            QCOMPARE(in.readAll(), formulaBytes(file.name));
        }
        const QMutexLocker lock(&mutex);
        QCOMPARE(requests.size(), 9); // from its start, from its half (refused), then the other source
    }

    // The addresses 复制下载地址 gives (GitHub #595): what 从本地安装 then takes.
    void linksAreWhatIsInstalledFromAFile()
    {
        const ws::formula::Spec spec = ws::formula::spec();
        const QStringList lines = spec.links().split(u'\n');
        QCOMPARE(lines.size(), spec.files.size());
        for (qsizetype i = 0; i < lines.size(); ++i) {
            QVERIFY2(lines[i].startsWith(u"https://"), qUtf8Printable(lines[i]));
            QVERIFY2(lines[i].endsWith(u'/' + spec.files[i].name), qUtf8Printable(lines[i]));
        }
        const ws::OcrPackage package(nullptr, QDir::tempPath() + u"/no-bundled-copy"_s);
        QVERIFY(package.link().startsWith(u"https://github.com/LingCore/WinShun/releases/download/v"));
        QVERIFY(package.link().endsWith(ws::ocr::package().name));
        QCOMPARE(package.preciseModel()->link(), ws::ocr::preciseSpec().url);
        QVERIFY(package.preciseModel()->link().endsWith(QString(ws::ocr::kPreciseModel)));
        QCOMPARE(package.formulaModel()->links(), spec.links());
    }

    void formulaModelRemovalLeavesLinksAlone()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"组件"_s));
        const ws::formula::Spec spec = smallFormulaSpec();
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::formula::install(spec, spec.sources, formulaWeb(nullptr), {}, cancelled), QString());
        const QString elsewhere = temporary.filePath(u"别处"_s);
        QVERIFY(QDir().mkpath(elsewhere));
        QFile kept(elsewhere + u"/留着.txt"_s);
        QVERIFY(kept.open(QIODevice::WriteOnly) && kept.write("kept") == 4);
        kept.close();
        const QString link = QDir(ws::ocr::formulaFolder()).filePath(u"链接"_s);
        const auto unlink = qScopeGuard([&] { removeLinkOnly(link); }); // before the temporary folder goes
        QVERIFY(makeJunction(link, elsewhere));
        QVERIFY(!ws::formula::remove(spec).isEmpty());
        QVERIFY(ws::ocr::formulaModel().isEmpty()); // its receipt gone: not used
        QVERIFY(!ws::formula::install(spec, spec.sources, formulaWeb(nullptr), {}, cancelled).isEmpty()); // not over it either
        QVERIFY(QFileInfo::exists(elsewhere + u"/留着.txt"_s));
    }

    // The settings' row and the screenshot plugin's download: the OCR package
    // (ONNX Runtime) fetched first when it is not there, then the model.
    void formulaModelFetchesTheRuntimeFirst()
    {
        const auto files = realFiles();
        if (files.isEmpty())
            QSKIP("the OCR package's files are not in the build folder");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"组件"_s));
        const QByteArray bytes = archive(files);
        const ws::download::Fetcher packageWeb = [bytes](const QString&, qint64, const ws::download::Progress& progress) {
            if (progress)
                progress(bytes.size());
            return ws::download::Fetched {200, bytes, 0};
        };
        const auto package = std::make_unique<ws::OcrPackage>(nullptr, temporary.filePath(u"no-bundled-copy"_s), packageWeb);
        QVERIFY(!package->available());
        auto* row = new ws::FormulaModel(package.get(), formulaWeb(nullptr), smallFormulaSpec()); // the package's child
        QVERIFY(!row->installed());
        QCOMPARE(row->state().value(u"installed"_s).toBool(true), false);
        row->download();
        QVERIFY(row->busy());
        QVERIFY(package->busy());
        QTRY_VERIFY_WITH_TIMEOUT(!row->busy(), 30000);
        QVERIFY2(row->installed(), qUtf8Printable(row->status()));
        QVERIFY(package->available());
        QCOMPARE(row->progress(), 1.0);
        QVERIFY(row->state().value(u"installed"_s).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(package->formulaModel()->installed(), 5000); // the program's own row, by the folder's change
        row->remove();
        QVERIFY(!row->installed());
        QVERIFY2(row->status().isEmpty(), qUtf8Printable(row->status()));
    }

    // The real one: without it the tiny model reads no kana, with it Japanese
    // is read, and after its removal the tiny model reads again.
    void realPreciseModelReadsJapanese()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        const QString root = temporary.filePath(u"用户 组件"_s);
        ws::ocr::setComponentsRoot(root);
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::install(archive(realFiles()), root, ws::ocr::package(), cancelled), QString());
        const auto read = [&] {
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(), {u"--read-japanese"_s, root});
            if (!child.waitForFinished(30000) || child.exitStatus() != QProcess::NormalExit)
                return -1;
            qInfo().noquote() << child.readAllStandardError().trimmed();
            return child.exitCode();
        };
        QCOMPARE(read(), 10);
        QFile model(QCoreApplication::applicationDirPath() + u"/ocr-precise/"_s + QString(ws::ocr::kPreciseModel));
        QVERIFY2(model.open(QIODevice::ReadOnly), "the build folder has no ocr-precise model (tests/CMakeLists.txt)");
        QCOMPARE(ws::ocr::installPrecise(model.readAll(), ws::ocr::preciseSpec(), cancelled), QString());
        QCOMPARE(read(), 0);
        QCOMPARE(ws::ocr::removePrecise(), QString());
        QCOMPARE(read(), 10);
    }

    // A model of the user's own: a file that is no reading model is refused
    // with nothing installed; a real one is tried, copied in under its own
    // name, read with before the others, and gone again when removed.
    void ownModelIsTriedUsedAndRemoved()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        const QString root = temporary.filePath(u"用户 组件"_s);
        ws::ocr::setComponentsRoot(root);
        std::atomic_bool cancelled {false};
        // Tried in this process with the build folder's own copy of the
        // runtime: one loaded from the temporary folder would keep it there.
        const QString build = QCoreApplication::applicationDirPath();
        const QString program = build;
        // Not a model at all; and a model that finds lines, not one that reads them.
        const QString junk = temporary.filePath(u"不是模型.onnx"_s);
        QFile file(junk);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(4096, 'x'));
        file.close();
        QVERIFY(!ws::ocr::installOwn(junk, program, cancelled).isEmpty());
        QVERIFY(!ws::ocr::installOwn(build + u"/ocr/PP-OCRv6_det_tiny.onnx"_s, program, cancelled).isEmpty());
        QVERIFY(!ws::ocr::installOwn(temporary.filePath(u"没有.onnx"_s), program, cancelled).isEmpty());
        QVERIFY(ws::ocr::ownModel().file.isEmpty());
        QVERIFY(!QFileInfo::exists(ws::ocr::ownFolder()));
        // The larger model under a name of the user's, as their own.
        const QString mine = temporary.filePath(u"我下载的 模型.onnx"_s);
        QVERIFY(QFile::copy(build + u"/ocr-precise/"_s + QString(ws::ocr::kPreciseModel), mine));
        ws::OcrModel row(nullptr, {}, ws::ocr::preciseSpec(), program);
        QVERIFY(row.ownName().isEmpty());
        row.useOwnFile(mine);
        QVERIFY(row.busy());
        QTRY_VERIFY_WITH_TIMEOUT(!row.busy(), 30000);
        QVERIFY2(row.status().isEmpty(), qUtf8Printable(row.status()));
        QCOMPARE(row.ownName(), u"我下载的 模型.onnx"_s);
        const ws::ocr::OwnModel own = ws::ocr::ownModel();
        QVERIFY(QFileInfo(own.file).isFile());
        QVERIFY(own.dictionary.isEmpty()); // its characters are in it
        QVERIFY(own.id.contains(own.name));
        const auto read = [&] {
            QProcess child;
            child.start(QCoreApplication::applicationFilePath(), {u"--read-japanese"_s, root});
            if (!child.waitForFinished(30000) || child.exitStatus() != QProcess::NormalExit)
                return -1;
            qInfo().noquote() << child.readAllStandardError().trimmed();
            return child.exitCode();
        };
        QCOMPARE(ws::ocr::install(archive(realFiles()), root, ws::ocr::package(), cancelled), QString()); // for the child
        QCOMPARE(read(), 20);
        row.useOwnFile(junk); // a wrong pick leaves the one in use alone
        QTRY_VERIFY_WITH_TIMEOUT(!row.busy(), 30000);
        QVERIFY(!row.status().isEmpty());
        QCOMPARE(row.ownName(), u"我下载的 模型.onnx"_s);
        row.removeOwn();
        QVERIFY(row.ownName().isEmpty());
        QVERIFY(ws::ocr::ownModel().file.isEmpty());
        QCOMPARE(read(), 10);
    }

    // 识别其他语言: a download that is not the language's model is refused,
    // with its address to fetch by hand; the model is tried, in use under
    // its file's name and known by it (to another object, and when the user
    // picked that file themselves); 不用 goes back; the larger model's own
    // row is not busy with it.
    void aLanguageIsDownloadedUsedAndTakenAway()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        ws::ocr::setComponentsRoot(temporary.filePath(u"用户 组件"_s));
        const QString build = QCoreApplication::applicationDirPath();
        // A model that reads, standing for the language's: the larger one.
        QFile real(build + u"/ocr-precise/"_s + QString(ws::ocr::kPreciseModel));
        QVERIFY(real.open(QIODevice::ReadOnly));
        const QByteArray model = real.readAll();
        const ws::ocr::Language korean {u"korean"_s,
            {u"https://models.example/rec/korean_rec.onnx"_s, QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex(), model.size()}};
        QCOMPARE(ws::ocr::fileName(korean.model), u"korean_rec.onnx"_s);
        QByteArray served(4096, 'x');
        QStringList asked;
        QMutex mutex;
        const ws::download::Fetcher web = [&](const QString& url, qint64, const ws::download::Progress& progress) {
            const QMutexLocker lock(&mutex);
            asked.append(url);
            if (progress)
                progress(served.size());
            return ws::download::Fetched {200, served, 0};
        };
        ws::OcrModel row(nullptr, web, ws::ocr::preciseSpec(), build);
        ws::OcrModel other(nullptr, web, ws::ocr::preciseSpec(), build);
        row.setLanguages({korean});
        other.setLanguages({korean});
        const QVariantList offered = row.languages();
        QCOMPARE(offered.size(), 2);
        QCOMPARE(offered[0].toMap().value(u"value"_s).toString(), QString()); // 不用
        QCOMPARE(offered[1].toMap().value(u"value"_s).toString(), u"korean"_s);
        QVERIFY(!offered[1].toMap().value(u"text"_s).toString().isEmpty());
        QVERIFY(row.language().isEmpty());
        row.useLanguage(u"nothing-such"_s);
        QVERIFY(!row.working());

        row.useLanguage(u"korean"_s);
        QVERIFY(row.languageBusy());
        QVERIFY(row.working());
        QVERIFY(!row.busy()); // the larger model's row shows no progress of this
        QTRY_VERIFY_WITH_TIMEOUT(!row.working(), 30000);
        QVERIFY(row.language().isEmpty());
        QVERIFY(!row.languageStatus().isEmpty());
        QCOMPARE(row.languageLink(), korean.model.url);
        QVERIFY(row.status().isEmpty()); // said in its own row
        QVERIFY(ws::ocr::ownModel().file.isEmpty());
        {
            const QMutexLocker lock(&mutex);
            QCOMPARE(asked, QStringList {korean.model.url});
            served = model;
        }
        row.useLanguage(u"korean"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!row.working(), 60000);
        QVERIFY2(row.languageStatus().isEmpty(), qUtf8Printable(row.languageStatus()));
        QCOMPARE(row.language(), u"korean"_s);
        QVERIFY(row.languageLink().isEmpty());
        QCOMPARE(row.ownName(), u"korean_rec.onnx"_s);
        QCOMPARE(ws::ocr::ownModel().name, u"korean_rec.onnx"_s);
        QVERIFY(!row.installed()); // the larger model is another matter
        QTRY_COMPARE_WITH_TIMEOUT(other.language(), u"korean"_s, 5000); // by the folder's change
        row.useLanguage(u"korean"_s); // in use: nothing to do
        QVERIFY(!row.working());

        row.useLanguage({});
        QVERIFY(row.language().isEmpty());
        QVERIFY2(row.languageStatus().isEmpty(), qUtf8Printable(row.languageStatus()));
        QVERIFY(ws::ocr::ownModel().file.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(other.language().isEmpty(), 5000);

        // Reopen with no network. Switching back after "不用" must work offline.
        {
            const QMutexLocker lock(&mutex);
            served.clear();
            asked.clear();
        }
        ws::OcrModel reopened(nullptr, web, ws::ocr::preciseSpec(), build);
        reopened.setLanguages({korean});
        reopened.useLanguage(u"korean"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!reopened.working(), 60000);
        QCOMPARE(reopened.language(), u"korean"_s);
        QVERIFY(asked.isEmpty());
        reopened.useLanguage({});
        QTRY_VERIFY_WITH_TIMEOUT(row.language().isEmpty(), 5000); // the other window's watcher has caught up

        // A same-size but damaged cache entry must never become the active model.
        QFile cached(QDir(ws::ocr::componentsRoot()).filePath(u"ocr-languages/korean_rec.onnx"_s));
        QVERIFY(cached.open(QIODevice::ReadWrite));
        QCOMPARE(cached.write(QByteArray(1, char(model.front() ^ 1))), 1);
        cached.close();
        served = model;
        row.useLanguage(u"korean"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!row.working(), 60000);
        QCOMPARE(asked, QStringList {korean.model.url});
        QCOMPARE(row.language(), u"korean"_s);
        QVERIFY(cached.open(QIODevice::ReadOnly));
        QCOMPARE(cached.readAll(), model);
        cached.close();
        row.useLanguage({});

        // The same file fetched by hand and picked as a model of the user's own.
        const QString byHand = temporary.filePath(u"korean_rec.onnx"_s);
        QVERIFY(QFile::copy(real.fileName(), byHand));
        row.useOwnFile(byHand);
        QTRY_VERIFY_WITH_TIMEOUT(!row.working(), 60000);
        QVERIFY2(row.status().isEmpty(), qUtf8Printable(row.status()));
        QCOMPARE(row.language(), u"korean"_s);
        row.useLanguage({});
        QVERIFY(row.ownName().isEmpty());
    }

    // What is offered for real: each language once, a file of its own name
    // at the address the larger model comes from, with a size and a hash.
    void theLanguagesOfferedAreWhole()
    {
        const QList<ws::ocr::Language> languages = ws::ocr::languages();
        QVERIFY(languages.size() >= 7);
        QSet<QString> ids;
        QSet<QString> files;
        for (const ws::ocr::Language& language : languages) {
            QVERIFY2(!ids.contains(language.id), qUtf8Printable(language.id));
            ids.insert(language.id);
            const QString file = ws::ocr::fileName(language.model);
            QVERIFY2(file.startsWith(language.id + u'_') && file.endsWith(u".onnx"), qUtf8Printable(file));
            QVERIFY(!files.contains(file));
            files.insert(file);
            QVERIFY(language.model.url.startsWith(u"https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/"));
            QCOMPARE(language.model.sha256.size(), 64);
            QVERIFY(language.model.size > (4 << 20) && language.model.size < (32 << 20));
        }
        // Each has a name of its own in the row, in words.
        ws::OcrModel row;
        const QVariantList offered = row.languages();
        QCOMPARE(offered.size(), languages.size() + 1);
        for (qsizetype i = 1; i < offered.size(); ++i)
            QVERIFY2(offered[i].toMap().value(u"text"_s).toString() != languages[i - 1].id, qUtf8Printable(languages[i - 1].id));
    }

    // A line with Arabic in it is read as it stands, from the left; it is
    // given as it is said: letters from the right, Latin words and numbers
    // (Arabic digits too) in their own order, each character's place with it.
    void arabicIsGivenAsItIsSaid()
    {
        const auto standing = [](const QString& said) { // one Arabic stretch, as it stands
            QString turned;
            for (const QChar c : said)
                turned.prepend(c);
            return turned;
        };
        QString latin = u"Hello 2026 - 50%"_s;
        ws::ocrSayRightToLeft(&latin);
        QCOMPARE(latin, u"Hello 2026 - 50%"_s);
        QString chinese = u"设置 Win 顺"_s;
        ws::ocrSayRightToLeft(&chinese);
        QCOMPARE(chinese, u"设置 Win 顺"_s);

        const QString hello = u"مرحبا بالعالم"_s;
        QString line = u"Win 2026 "_s + standing(hello);
        ws::ocrSayRightToLeft(&line);
        QCOMPARE(line, hello + u" Win 2026"_s);

        const QString year = u"عام"_s;
        QString digits = u"٢٠٢٦ "_s + standing(year);
        ws::ocrSayRightToLeft(&digits);
        QCOMPARE(digits, year + u" ٢٠٢٦"_s);

        QString two = standing(u"أب"_s) + u" ok"_s;
        QList<QPair<int, float>> places {{0, 0.1f}, {1, 0.3f}, {3, 0.7f}, {4, 0.9f}};
        ws::ocrSayRightToLeft(&two, &places);
        QCOMPARE(two, u"ok أب"_s);
        const QList<QPair<int, float>> moved {{0, 0.7f}, {1, 0.9f}, {3, 0.3f}, {4, 0.1f}};
        QCOMPARE(places, moved);
    }

    // Each language offered reads its own writing, with English and digits,
    // once its model is in use: the real files, where the build folder has
    // them in ocr-languages\ (fetched by hand from ocr::languages()'s
    // addresses; 54 MB, not fetched by the build).
    void eachLanguageReadsItsOwnWriting_data()
    {
        QTest::addColumn<QString>("font");
        QTest::addColumn<QString>("words");
        QTest::addColumn<QString>("expected");
        QTest::newRow("korean") << u"Malgun Gothic"_s << u"설정을 저장하시겠습니까 Win 2026"_s << u"설정을 저장하시겠습니까"_s;
        QTest::newRow("eslav") << u"Segoe UI"_s << u"Сохранить настройки Win 2026"_s << u"Сохранить настройки"_s;
        QTest::newRow("latin") << u"Segoe UI"_s << u"Paramètres enregistrés über señor 2026"_s << u"Paramètres enregistrés über señor"_s;
        QTest::newRow("th") << u"Leelawadee UI"_s << u"บันทึกการตั้งค่า Win 2026"_s << u"บันทึกการตั้งค่า"_s;
        QTest::newRow("el") << u"Segoe UI"_s << u"Αποθήκευση ρυθμίσεων Win 2026"_s << u"Αποθήκευση ρυθμίσεων"_s;
        QTest::newRow("devanagari") << u"Nirmala UI"_s << u"सेटिंग सहेजें Win 2026"_s << u"सेटिंग सहेज"_s; // the last word's dot above is lost at this size
        // Arabic stands from the right; the words come out as they are said.
        QTest::newRow("arabic") << u"Segoe UI"_s << u"مرحبا بالعالم Win 2026"_s << u"مرحبا بالعالم Win 2026"_s;
    }
    void eachLanguageReadsItsOwnWriting()
    {
        QFETCH(QString, font);
        QFETCH(QString, words);
        QFETCH(QString, expected);
        const QString id = QString::fromLatin1(QTest::currentDataTag());
        const QList<ws::ocr::Language> languages = ws::ocr::languages();
        const auto language = std::ranges::find(languages, id, &ws::ocr::Language::id);
        QVERIFY(language != languages.end());
        const QString build = QCoreApplication::applicationDirPath();
        const QString model = build + u"/ocr-languages/"_s + ws::ocr::fileName(language->model);
        if (!QFileInfo::exists(model))
            QSKIP("this language's model is not in the build folder's ocr-languages");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        const QString root = temporary.filePath(u"组件"_s);
        ws::ocr::setComponentsRoot(root);
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::installOwn(model, build, cancelled), QString());
        QVERIFY(ws::ocr::ownModel().dictionary.isEmpty()); // its characters are in it
        QCOMPARE(ws::ocr::install(archive(realFiles()), root, ws::ocr::package(), cancelled), QString()); // for the child
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {u"--read-words"_s, root, font, words, expected});
        QVERIFY(child.waitForFinished(30000));
        const QString read = QString::fromUtf8(child.readAllStandardOutput());
        QVERIFY2(child.exitCode() == 30, qUtf8Printable(u"exit %1, drawn \"%2\", read \"%3\""_s.arg(child.exitCode()).arg(words, read)));
        QCOMPARE(ws::ocr::removeOwn(), QString());
    }

    // Switching the active OCR model on disk (e.g. installing or removing an
    // "other language" model) must take effect on the very next CaptureOcr read,
    // without waiting 30 s for the cached PaddleOcr reader to expire (#861).
    void captureOcrReloadsWhenModelChanges()
    {
        const QString build = QCoreApplication::applicationDirPath();
        const QString tiny = build + u"/ocr/PP-OCRv6_rec_tiny.onnx"_s;
        if (!QFileInfo::exists(tiny))
            QSKIP("bundled PP-OCRv6 tiny model is not next to the test binary");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const QString beforeProgram = ws::capture::CaptureOcr::programFolder();
        const auto restore = qScopeGuard([&] {
            ws::ocr::setComponentsRoot(beforeRoot);
            ws::capture::CaptureOcr::setProgramFolder(beforeProgram);
        });
        ws::ocr::setComponentsRoot(temporary.filePath(u"components"_s));
        ws::capture::CaptureOcr::setProgramFolder(build);

        // Japanese kana makes PP-OCRv6 tiny report unsure=true; when loaded as an
        // own model, reader->own() is true so CaptureOcr suppresses unsure.
        QImage japanese(420, 110, QImage::Format_RGB32);
        japanese.fill(Qt::white);
        {
            QPainter painter(&japanese);
            QFont font(u"Yu Gothic UI"_s);
            font.setPixelSize(22);
            painter.setFont(font);
            painter.setPen(Qt::black);
            painter.drawText(japanese.rect().adjusted(12, 12, -12, -12), Qt::AlignVCenter,
                u"「恋するフォーチュンクッキー」\n「ありがとうの歌」"_s);
        }

        ws::capture::CaptureOcr reader;
        reader.read(japanese, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QVERIFY2(reader.unsure(), "baseline read with tiny model should mark Japanese kana as unsure");

        // Install an own model immediately while the worker thread still holds the tiny reader.
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::installOwn(tiny, build, cancelled), QString());
        QVERIFY(!ws::ocr::ownModel().file.isEmpty());

        reader.read(japanese, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QVERIFY2(!reader.unsure(), "CaptureOcr kept the stale tiny reader instead of reloading the newly installed own model");

        // Remove the own model immediately while the worker thread still holds the own reader.
        QCOMPARE(ws::ocr::removeOwn(), QString());
        QVERIFY(ws::ocr::ownModel().file.isEmpty());

        reader.read(japanese, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QVERIFY2(reader.unsure(), "CaptureOcr kept the stale own reader instead of reloading the default tiny model");
    }

    // activeModelKey() changes whenever the active recognition model changes,
    // and diagnosticStatus() reports the active model / built-in language id
    // without leaking custom model filenames or paths (#861).
    void activeModelKeyAndDiagnosticStatus()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const auto restore = qScopeGuard([&] { ws::ocr::setComponentsRoot(beforeRoot); });
        const QString root = temporary.filePath(u"components"_s);
        ws::ocr::setComponentsRoot(root);
        const QString emptyApp = temporary.filePath(u"empty-app"_s);

        // No OCR runtime installed yet.
        const QJsonObject missing = ws::ocr::diagnosticStatus(emptyApp);
        QCOMPARE(missing.value(u"installed"_s).toBool(), false);
        QCOMPARE(missing.value(u"model"_s).toString(), u"none"_s);
        QVERIFY(!missing.contains(u"language"_s));

        // Base package installed -> tiny model.
        std::atomic_bool cancelled {false};
        QCOMPARE(ws::ocr::install(archive(smallFiles()), root, smallPackage(), cancelled), QString());
        QCOMPARE(ws::ocr::activeModelKey(), u"ppocr-v6-tiny"_s);
        const QJsonObject tinyDiag = ws::ocr::diagnosticStatus(emptyApp);
        QCOMPARE(tinyDiag.value(u"installed"_s).toBool(), true);
        QCOMPARE(tinyDiag.value(u"model"_s).toString(), u"tiny"_s);
        QVERIFY(!tinyDiag.contains(u"language"_s));

        // Precise model installed -> precise.
        QVERIFY(QDir().mkpath(ws::ocr::preciseFolder()));
        {
            QFile model(QDir(ws::ocr::preciseFolder()).filePath(QString(ws::ocr::kPreciseModel)));
            QVERIFY(model.open(QIODevice::WriteOnly));
            model.write("precise");
            QFile receipt(ws::ocr::preciseFolder() + u"/.ready"_s);
            QVERIFY(receipt.open(QIODevice::WriteOnly));
            receipt.write(QString(ws::ocr::kPreciseVersion).toUtf8());
        }
        QCOMPARE(ws::ocr::activeModelKey(), u"ppocr-v6-small"_s);
        const QJsonObject preciseDiag = ws::ocr::diagnosticStatus(emptyApp);
        QCOMPARE(preciseDiag.value(u"model"_s).toString(), u"precise"_s);
        QVERIFY(!preciseDiag.contains(u"language"_s));

        // Built-in language model (latin) -> reports model="language" and language="latin".
        QVERIFY(QDir().mkpath(ws::ocr::ownFolder()));
        {
            QFile model(ws::ocr::ownFolder() + u"/model.onnx"_s);
            QVERIFY(model.open(QIODevice::WriteOnly));
            model.write("latin-model");
            QFile receipt(ws::ocr::ownFolder() + u"/.ready"_s);
            QVERIFY(receipt.open(QIODevice::WriteOnly));
            receipt.write("latin_PP-OCRv5_rec_mobile.onnx");
        }
        const QString latinKey = ws::ocr::activeModelKey();
        QVERIFY(latinKey.startsWith(u"own-latin_PP-OCRv5_rec_mobile.onnx-"_s));
        const QJsonObject latinDiag = ws::ocr::diagnosticStatus(emptyApp);
        QCOMPARE(latinDiag.value(u"model"_s).toString(), u"language"_s);
        QCOMPARE(latinDiag.value(u"language"_s).toString(), u"latin"_s);

        // User's own custom model -> reports model="own" and NEVER leaks the filename.
        {
            QFile receipt(ws::ocr::ownFolder() + u"/.ready"_s);
            QVERIFY(receipt.open(QIODevice::WriteOnly | QIODevice::Truncate));
            receipt.write("SecretProjectModel.onnx");
        }
        const QString customKey = ws::ocr::activeModelKey();
        QVERIFY(customKey != latinKey);
        const QJsonObject ownDiag = ws::ocr::diagnosticStatus(emptyApp);
        QCOMPARE(ownDiag.value(u"model"_s).toString(), u"own"_s);
        QVERIFY(!ownDiag.contains(u"language"_s));
        QVERIFY(!QJsonDocument(ownDiag).toJson(QJsonDocument::Compact).contains("SecretProjectModel"));

        // Removing own model reverts key to precise.
        QCOMPARE(ws::ocr::removeOwn(), QString());
        QCOMPARE(ws::ocr::activeModelKey(), u"ppocr-v6-small"_s);
    }

    // Built-in non-Chinese language model sets activeLanguage(), and
    // restoreDefaultLanguage() clears it on the worker thread and immediately
    // re-reads the current picture with the default Chinese/English model (#861).
    void restoreDefaultLanguageRereadsImmediately()
    {
        const QString build = QCoreApplication::applicationDirPath();
        const QString tiny = build + u"/ocr/PP-OCRv6_rec_tiny.onnx"_s;
        if (!QFileInfo::exists(tiny))
            QSKIP("bundled PP-OCRv6 tiny model is not next to the test binary");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const QString beforeProgram = ws::capture::CaptureOcr::programFolder();
        const auto restore = qScopeGuard([&] {
            ws::ocr::setComponentsRoot(beforeRoot);
            ws::capture::CaptureOcr::setProgramFolder(beforeProgram);
        });
        ws::ocr::setComponentsRoot(temporary.filePath(u"components"_s));
        ws::capture::CaptureOcr::setProgramFolder(build);

        // Stage a built-in language receipt ("latin_PP-OCRv5_rec_mobile.onnx")
        // backed by the bundled tiny model so no external download is needed.
        QVERIFY(QDir().mkpath(ws::ocr::ownFolder()));
        QVERIFY(QFile::copy(tiny, ws::ocr::ownFolder() + u"/model.onnx"_s));
        {
            QFile receipt(ws::ocr::ownFolder() + u"/.ready"_s);
            QVERIFY(receipt.open(QIODevice::WriteOnly));
            receipt.write("latin_PP-OCRv5_rec_mobile.onnx");
        }
        QCOMPARE(ws::ocr::activeLanguageId(), u"latin"_s);

        QImage pic(320, 80, QImage::Format_RGB32);
        pic.fill(Qt::white);
        {
            QPainter painter(&pic);
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(22);
            painter.setFont(font);
            painter.setPen(Qt::black);
            painter.drawText(pic.rect().adjusted(10, 10, -10, -10), Qt::AlignVCenter, u"中文识别测试 2026"_s);
        }

        ws::capture::CaptureOcr reader;
        reader.read(pic, 1.5);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(reader.activeLanguage(), u"latin"_s);
        QVERIFY(!reader.activeLanguageName().isEmpty());

        const int roundBefore = reader.round();
        reader.restoreDefaultLanguage();
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy() && reader.round() > roundBefore, 15000);
        QVERIFY(ws::ocr::ownModel().file.isEmpty());
        QVERIFY(ws::ocr::activeLanguageId().isEmpty());
        QVERIFY(reader.activeLanguage().isEmpty());
        QVERIFY2(reader.text().contains(u"中文"_s), qUtf8Printable(reader.text()));
    }

    // Switching back from a non-Chinese language model while OcrPanel is in
    // translation mode (e.g. opened from screenshot translation's Compare
    // button) must re-read in Chinese/English and trigger re-translation (#861).
    void restoreDefaultLanguageRetranslatesWhenInTranslationMode()
    {
        const QString build = QCoreApplication::applicationDirPath();
        const QString tiny = build + u"/ocr/PP-OCRv6_rec_tiny.onnx"_s;
        if (!QFileInfo::exists(tiny))
            QSKIP("bundled PP-OCRv6 tiny model is not next to the test binary");
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString beforeRoot = ws::ocr::componentsRoot();
        const QString beforeProgram = ws::capture::CaptureOcr::programFolder();
        const auto restore = qScopeGuard([&] {
            ws::ocr::setComponentsRoot(beforeRoot);
            ws::capture::CaptureOcr::setProgramFolder(beforeProgram);
        });
        ws::ocr::setComponentsRoot(temporary.filePath(u"components"_s));
        ws::capture::CaptureOcr::setProgramFolder(build);

        QVERIFY(QDir().mkpath(ws::ocr::ownFolder()));
        QVERIFY(QFile::copy(tiny, ws::ocr::ownFolder() + u"/model.onnx"_s));
        {
            QFile receipt(ws::ocr::ownFolder() + u"/.ready"_s);
            QVERIFY(receipt.open(QIODevice::WriteOnly));
            receipt.write("latin_PP-OCRv5_rec_mobile.onnx");
        }

        QImage pic(320, 80, QImage::Format_RGB32);
        pic.fill(Qt::white);
        {
            QPainter painter(&pic);
            QFont font(u"Microsoft YaHei UI"_s);
            font.setPixelSize(22);
            painter.setFont(font);
            painter.setPen(Qt::black);
            painter.drawText(pic.rect().adjusted(10, 10, -10, -10), Qt::AlignVCenter, u"中文识别测试 2026"_s);
        }

        ws::capture::CaptureOcr reader;
        QSignalSpy translateSpy(&reader, &ws::capture::CaptureOcr::translateRequested);
        reader.read(pic, 1.5, false, u"stale translation"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy(), 15000);
        QCOMPARE(reader.activeLanguage(), u"latin"_s);
        QCOMPARE(reader.translation(), u"stale translation"_s);
        QCOMPARE(translateSpy.count(), 0);

        const int roundBefore = reader.round();
        reader.restoreDefaultLanguage();
        QTRY_VERIFY_WITH_TIMEOUT(!reader.busy() && reader.round() > roundBefore, 15000);
        QVERIFY(reader.activeLanguage().isEmpty());
        QVERIFY2(reader.text().contains(u"中文"_s), qUtf8Printable(reader.text()));
        QCOMPARE(translateSpy.count(), 1);
        QVERIFY2(translateSpy.first().first().toString().contains(u"中文"_s),
            qUtf8Printable(translateSpy.first().first().toString()));
    }

};

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (const int index = args.indexOf(u"--read-component"_s); index >= 0)
        return readComponent(args.value(index + 1));
    if (const int index = args.indexOf(u"--read-japanese"_s); index >= 0)
        return readJapanese(args.value(index + 1));
    if (const int index = args.indexOf(u"--read-words"_s); index >= 0)
        return readWords(args.value(index + 1), args.value(index + 2), args.value(index + 3), args.value(index + 4));
    TestOcrPackage test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_ocrpackage.moc"
