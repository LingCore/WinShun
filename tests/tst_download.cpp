#include "DiagnosticLog.h"
#include "Download.h"
#include "Release.h"
#include "Gallery.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <windows.h>

using namespace Qt::StringLiterals;
using namespace ws;

class TestDownload : public QObject {
    Q_OBJECT

private slots:
    void publicFilesUseMirrors_data()
    {
        QTest::addColumn<QString>("url");
        QTest::newRow("app") << u"https://github.com/LingCore/WinShun/releases/download/v0.17.0/WinShun-setup.exe"_s;
        QTest::newRow("plugin-index") << u"https://github.com/LingCore/WinShun-plugins/releases/download/index/index.json"_s;
        QTest::newRow("plugin") << u"https://github.com/LingCore/WinShun-plugins/releases/download/v1/capture.wsplugin"_s;
        QTest::newRow("ocr") << u"https://github.com/LingCore/WinShun/releases/download/v1/ocr.zip"_s;
        QTest::newRow("third-party") << u"https://github.com/microsoft/onnxruntime/releases/download/v1.30.0/onnxruntime.zip"_s;
        QTest::newRow("raw") << u"https://raw.githubusercontent.com/LingCore/WinShun/main/LICENSE"_s;
    }

    void publicFilesUseMirrors()
    {
        QFETCH(QString, url);
        QCOMPARE(download::sources(url), (QStringList {u"https://gh-proxy.com/"_s + url, u"https://ghfast.top/"_s + url, url}));
        release::Asset asset;
        asset.url = url;
        QCOMPARE(release::downloadUrls(asset), download::sources(url));
    }

    void otherRequestsStayAtTheirSource_data()
    {
        QTest::addColumn<QString>("url");
        QTest::newRow("api") << u"https://api.github.com/repos/LingCore/WinShun/releases/latest"_s;
        QTest::newRow("github-page") << u"https://github.com/LingCore/WinShun"_s;
        QTest::newRow("query-token") << u"https://github.com/private/repo/releases/download/v1/a.zip?token=secret"_s;
        QTest::newRow("user-info") << u"https://user:secret@github.com/private/repo/releases/download/v1/a.zip"_s;
        QTest::newRow("raw-token") << u"https://raw.githubusercontent.com/private/repo/main/a?token=secret"_s;
        QTest::newRow("fragment") << u"https://github.com/a/b/releases/download/v1/a.zip#secret"_s;
        QTest::newRow("port") << u"https://github.com:8443/a/b/releases/download/v1/a.zip"_s;
        QTest::newRow("lookalike") << u"https://github.com.evil.example/a/b/releases/download/v1/a.zip"_s;
        QTest::newRow("already-mirrored") << u"https://gh-proxy.com/https://github.com/a/b/releases/download/v1/a.zip"_s;
        QTest::newRow("http") << u"http://github.com/a/b/releases/download/v1/a.zip"_s;
        QTest::newRow("local-test") << u"http://127.0.0.1:18500/ocr.zip"_s;
        QTest::newRow("domestic-model") << u"https://www.modelscope.cn/models/a/resolve/main/model.onnx"_s;
        QTest::newRow("ai") << u"https://api.siliconflow.cn/v1/embeddings"_s;
        QTest::newRow("file") << u"C:/local files/plugin.wsplugin"_s;
    }

    void otherRequestsStayAtTheirSource()
    {
        QFETCH(QString, url);
        QCOMPARE(download::sources(url), QStringList {url});
    }

    void serviceOrderIsPreservedAndDeduplicated()
    {
        const QString url = u"https://github.com/a/b/releases/download/v1/a.zip"_s;
        const QString first = u"https://service.example/a.zip"_s;
        const QString second = u"https://second.example/a.zip"_s;
        QCOMPARE(download::sources(url, {first, first, second, url}), (QStringList {first, second, url}));
        QCOMPARE(download::sources(url, {url, first, first, second}), (QStringList {first, second, url}));
    }

    void failedAndCorruptSourcesFallBack()
    {
        const QString url = u"https://github.com/a/b/releases/download/v1/a.zip"_s;
        QStringList tried;
        const auto fetched = download::fetch(url, 1024, [&](const QString& at, qint64, const download::Progress&) {
            tried.append(at);
            if (tried.size() == 1) return download::Fetched {503, {}, 0};
            return download::Fetched {200, tried.size() == 2 ? QByteArray("wrong package") : QByteArray("verified package"), 0};
        }, {}, [](const QByteArray& bytes) { return bytes == "verified package"; });
        QCOMPARE(tried, download::sources(url));
        QCOMPARE(fetched.error, 0ul);
        QCOMPARE(fetched.body, QByteArray("verified package"));
    }

    // A diagnostics package says where each file came from and how fast,
    // and what the sources before it answered (GitHub #603: the reporter's
    // package had nothing of his slow downloads). Nothing of a download the
    // user gave up, nor of a local file.
    void everyDownloadIsInTheDiagnostics()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        diagnostics::initialize(folder.path());
        const auto off = qScopeGuard([] { diagnostics::initialize({}); });
        const auto downloads = [] {
            QList<QJsonObject> found;
            for (const diagnostics::Log::File& file : diagnostics::current()->snapshot()) {
                for (const QByteArray& line : file.bytes.split('\n')) {
                    const QJsonObject entry = QJsonDocument::fromJson(line).object();
                    if (entry.value(u"event"_s).toString() == u"download")
                        found.append(entry.value(u"details"_s).toObject());
                }
            }
            return found;
        };
        const QString url = u"https://github.com/a/b/releases/download/v1/a.zip"_s;

        // The first source gives it: where from, how much, how long.
        download::fetch(url, 1024, [](const QString&, qint64, const download::Progress&) { return download::Fetched {200, "package", 0}; });
        QList<QJsonObject> seen = downloads();
        QCOMPARE(seen.size(), 1);
        QCOMPARE(seen[0].value(u"file"_s).toString(), u"a.zip"_s);
        QCOMPARE(seen[0].value(u"ok"_s).toBool(), true);
        QCOMPARE(seen[0].value(u"from"_s).toString(), u"gh-proxy.com"_s);
        QCOMPARE(seen[0].value(u"source"_s).toInt(), 1);
        QCOMPARE(seen[0].value(u"sources"_s).toInt(), 3);
        QCOMPARE(seen[0].value(u"bytes"_s).toInt(), 7);
        QVERIFY(seen[0].contains(u"ms"_s));
        QVERIFY(!seen[0].contains(u"failed"_s));

        // The third does, after two that did not.
        int asked = 0;
        download::fetch(url, 1024, [&](const QString&, qint64, const download::Progress&) {
            switch (++asked) {
            case 1: return download::Fetched {0, {}, 12002};
            case 2: return download::Fetched {404, {}, 0};
            default: return download::Fetched {200, "package", 0};
            }
        });
        seen = downloads();
        QCOMPARE(seen.size(), 2);
        QCOMPARE(seen[1].value(u"from"_s).toString(), u"github.com"_s);
        QCOMPARE(seen[1].value(u"source"_s).toInt(), 3);
        const QJsonArray failed = seen[1].value(u"failed"_s).toArray();
        QCOMPARE(failed.size(), 2);
        QCOMPARE(failed[0].toObject().value(u"from"_s).toString(), u"gh-proxy.com"_s);
        QCOMPARE(failed[0].toObject().value(u"why"_s).toString(), u"failed: status 0, error 12002"_s);
        QCOMPARE(failed[1].toObject().value(u"from"_s).toString(), u"ghfast.top"_s);
        QVERIFY(failed[1].toObject().contains(u"ms"_s));

        // None does.
        download::fetch(url, 1024, [](const QString&, qint64, const download::Progress&) { return download::Fetched {0, {}, 12029}; });
        seen = downloads();
        QCOMPARE(seen.size(), 3);
        QCOMPARE(seen[2].value(u"ok"_s).toBool(), false);
        QVERIFY(!seen[2].contains(u"from"_s));
        QCOMPARE(seen[2].value(u"failed"_s).toArray().size(), 3);

        // Given up, and a file of this computer: nothing.
        download::fetch(url, 1024, [](const QString&, qint64, const download::Progress& progress) {
            progress(1);
            return download::Fetched {0, {}, ERROR_CANCELLED};
        }, [](qint64 received) { return received == 0; });
        download::fetch(folder.filePath(u"none.zip"_s), 1024, {});
        QCOMPARE(downloads().size(), 3);
    }

    void invalidContentNeverBecomesAValidResult()
    {
        const auto result = download::fetch(u"https://github.com/a/b/releases/download/v1/a.zip"_s, 1024,
            [](const QString&, qint64, const download::Progress&) { return download::Fetched {200, "bad", 0}; }, {},
            [](const QByteArray&) { return false; });
        QCOMPARE(result.error, static_cast<unsigned long>(ERROR_CRC));
    }

    void pluginIndexesRejectInvalidMirrorContent()
    {
        namespace gallery = plugin::gallery;
        const QString source(gallery::kIndexUrl);
        QStringList tried;
        const QByteArray valid("{\"schema\":1,\"plugins\":[]}");
        const auto result = gallery::fetch(source, gallery::kMaxIndexBytes,
            [&](const QString& url, qint64, const gallery::Progress&) {
                tried.append(url);
                return gallery::Fetched {200, tried.size() < 3 ? QByteArray("<html>proxy error</html>") : valid, 0};
            }, {}, [&](const QByteArray& bytes) { return gallery::parse(bytes, source, nullptr).has_value(); });
        QCOMPARE(tried, download::sources(source));
        QCOMPARE(result.error, 0ul);
        QCOMPARE(result.body, valid);
    }

    // The plugin library's copy on CNB (GitHub #603): asked first where the
    // computer is set up for mainland China, last elsewhere; only for a
    // package that is a file of a GitHub release; and only what the list's
    // size and SHA-256 pass is taken from it, as from any source.
    void pluginPackagesHaveACopyOnCnb()
    {
        namespace gallery = plugin::gallery;
        const QByteArray good("expected package bytes");
        gallery::Item item;
        item.url = u"https://github.com/someone/their-plugin/releases/download/v1.2.0/someone.thing-1.2.0.wsplugin"_s;
        item.size = good.size();
        item.sha256 = QString::fromLatin1(QCryptographicHash::hash(good, QCryptographicHash::Sha256).toHex());
        const QString copy = u"https://cnb.cool/lcstp/WinShun/-/releases/download/plugin-library/someone.thing-1.2.0.wsplugin"_s;
        const QStringList usual = download::sources(item.url);
        QCOMPARE(usual.size(), 3);
        QCOMPARE(gallery::packageSources(item, true), QStringList {copy} + usual);
        QCOMPARE(gallery::packageSources(item, false), usual + QStringList {copy});

        gallery::Item elsewhere = item; // not GitHub's: no copy is kept of it
        elsewhere.url = u"https://example.org/files/someone.thing-1.2.0.wsplugin"_s;
        QCOMPARE(gallery::packageSources(elsewhere, true), QStringList {elsewhere.url});
        gallery::Item other = item; // nor of a file that is no package
        other.url = u"https://github.com/someone/their-plugin/releases/download/v1.2.0/readme.md"_s;
        QCOMPARE(gallery::packageSources(other, true), download::sources(other.url));

        // A copy that is not the package (an older upload, a page saying no): the next source.
        const QStringList order = gallery::packageSources(item, gallery::nearMirror());
        QStringList tried;
        const gallery::Fetched fetched = gallery::fetchPackage(item, [&](const QString& url, qint64, const gallery::Progress&) {
            tried.append(url);
            if (url == copy)
                return gallery::Fetched {200, "something else here...", 0};
            return gallery::Fetched {200, good, 0};
        });
        QCOMPARE(fetched.body, good);
        QCOMPARE(fetched.error, 0ul);
        QCOMPARE(tried, order.first() == copy ? order.first(2) : order.first(1));

        // A list that is a file names its packages as files: read there, the web not asked.
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QFile package(folder.filePath(u"someone.thing-1.2.0.wsplugin"_s));
        QVERIFY(package.open(QIODevice::WriteOnly) && package.write(good) == good.size());
        package.close();
        gallery::Item local = item;
        local.url = package.fileName();
        bool asked = false;
        const gallery::Fetched read = gallery::fetchPackage(local, [&](const QString&, qint64, const gallery::Progress&) {
            asked = true;
            return gallery::Fetched {};
        });
        QCOMPARE(read.body, good);
        QVERIFY(!asked);
    }

    // The library's list and its signature have a copy there too, asked
    // last: with GitHub and both relays out of reach the list still comes.
    // No other file has one.
    void pluginListHasACopyOnCnb()
    {
        namespace gallery = plugin::gallery;
        const QString list(gallery::kIndexUrl);
        const QString copies = u"https://cnb.cool/lcstp/WinShun/-/releases/download/plugin-library/"_s;
        QCOMPARE(gallery::listSources(list), download::sources(list) + QStringList {copies + u"index.json"_s});
        QCOMPARE(gallery::listSources(list + u".sig"_s), download::sources(list + u".sig"_s) + QStringList {copies + u"index.json.sig"_s});
        const QString other = u"https://github.com/LingCore/WinShun-plugins/releases/download/index/readme-a.b-1.0.0.md"_s;
        QCOMPARE(gallery::listSources(other), download::sources(other));
        QCOMPARE(gallery::listSources(u"C:/lists/index.json"_s), QStringList {u"C:/lists/index.json"_s});

        QStringList tried;
        const gallery::Fetched fetched = gallery::fetch(list, 1024, [&](const QString& url, qint64, const gallery::Progress&) {
            tried.append(url);
            return url.startsWith(copies) ? gallery::Fetched {200, "the list", 0} : gallery::Fetched {0, {}, 12002};
        });
        QCOMPARE(fetched.body, QByteArray("the list"));
        QCOMPARE(tried, gallery::listSources(list));
    }

    void pluginPackagesRejectWrongSizeAndHash()
    {
        namespace gallery = plugin::gallery;
        const QByteArray good("expected package bytes");
        gallery::Item item;
        item.url = u"https://github.com/a/b/releases/download/v1/plugin.wsplugin"_s;
        item.size = good.size();
        item.sha256 = QString::fromLatin1(QCryptographicHash::hash(good, QCryptographicHash::Sha256).toHex());
        QStringList tried;
        const auto result = gallery::fetch(item.url, item.size + 1,
            [&](const QString& url, qint64, const gallery::Progress&) {
                tried.append(url);
                QByteArray bytes = good;
                if (tried.size() == 1) bytes.chop(1);
                else if (tried.size() == 2) bytes[0] = '!';
                return gallery::Fetched {200, bytes, 0};
            }, {}, [&](const QByteArray& bytes) { return gallery::check(item, bytes) == gallery::Problem::None; });
        QCOMPARE(tried, download::sources(item.url));
        QCOMPARE(gallery::check(item, result.body), gallery::Problem::None);
    }

    void cancellationNeverStartsAnotherSource()
    {
        const QString url = u"https://github.com/a/b/releases/download/v1/a.zip"_s;
        int calls = 0;
        bool cancel = false;
        const auto web = [&](const QString&, qint64, const download::Progress& progress) {
            ++calls;
            cancel = true;
            progress(1);
            return download::Fetched {0, {}, ERROR_CANCELLED};
        };
        const auto result = download::fetch(url, 1024, web, [&](qint64) { return !cancel; });
        QCOMPARE(calls, 1);
        QCOMPARE(result.error, static_cast<unsigned long>(ERROR_CANCELLED));
        calls = 0;
        download::fetch(url, 1024, web, [](qint64) { return false; });
        QCOMPARE(calls, 0);
    }

    void localFileIsReadOnceAndStillValidated()
    {
        QTemporaryDir temporary;
        const QString path = temporary.filePath(u"本地 包.zip"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("local package"), 13);
        file.close();
        int calls = 0;
        const auto result = download::fetch(QUrl::fromLocalFile(path).toString(), 100,
            [&](const QString&, qint64, const download::Progress&) { ++calls; return download::Fetched {}; }, {},
            [](const QByteArray& bytes) { return bytes == "something else"; });
        QCOMPARE(calls, 0);
        QCOMPARE(result.body, QByteArray("local package"));
        QCOMPARE(result.error, static_cast<unsigned long>(ERROR_CRC));
    }

    void slowSourcesHaveAGracePeriod()
    {
        QVERIFY(!download::tooSlow(0, 30000));
        QVERIFY(download::tooSlow(0, 30001));
        QVERIFY(download::tooSlow(16383 * 31, 31000));
        QVERIFY(!download::tooSlow(16384 * 31, 31000));
        QVERIFY(!download::tooSlow(17000 * 31, 31000));
    }
};

QTEST_GUILESS_MAIN(TestDownload)
#include "tst_download.moc"
