// The logic of the translate plugin (src/translate-plugin/Translate): which
// language to translate into, what is sent to DeepL and to an OpenAI-
// compatible endpoint, how the answers and the services' errors are read,
// and the rows in both languages. HTTP runs only against a local test server.

#include "Translate.h"
#include "Http.h"
#include "Dictionary.h"
#include "LocalModels.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTimer>

#include <winhttp.h>
#include <miniz.h>

#include <chrono>
#include <future>
#include <memory>
#include <mutex>

using namespace Qt::StringLiterals;
using winshun::Json;

namespace {

Json parse(const std::string& text)
{
    const auto json = Json::parse(text);
    return json ? *json : Json();
}

tr::Settings openai()
{
    tr::Settings s;
    s.provider = "openai";
    s.key = "sk-test";
    return s;
}

tr::Settings deepl(const char* key)
{
    tr::Settings s;
    s.provider = "deepl";
    s.key = key;
    return s;
}

bool validUtf8(const std::string& s)
{
    // Json::quote writes U+FFFD for any byte that does not fit; so a clean
    // string survives a round trip unchanged.
    const auto back = Json::parse(Json::quote(s));
    return back && back->toString() == s;
}

tr::Settings local()
{
    return tr::settingsFrom(Json::Object {{"provider", "local"}});
}

QString text(const std::string& s) { return QString::fromStdString(s); }

// One server-sent event of a chat completion, as llama.cpp sends it.
QByteArray sse(const char* content)
{
    const Json data(Json::Object {{"choices", Json::Array {Json::Object {{"delta", Json::Object {{"content", content}}}}}}});
    return "data: " + QByteArray::fromStdString(data.dump()) + "\n\n";
}

QByteArray chunk(const QByteArray& data) { return QByteArray::number(data.size(), 16) + "\r\n" + data + "\r\n"; }

// Where no local models are: nothing listens on the discard port. A test
// that is not about them says so, whatever this PC runs on 39281.
constexpr const char* kNoLocalModels = "http://127.0.0.1:9/v1";

// The local models plugin's relay, as far as the translation asks it: its
// models (GET /v1/models, "kind" chat) and a chat completion, or its own
// 503 ("winshun_local_model") when it has no model to run.
class LocalModelsStandIn {
public:
    LocalModelsStandIn()
    {
        listening = server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, input] {
                    input->append(socket->readAll());
                    const bool get = input->startsWith("GET ");
                    if (!input->contains("\r\n\r\n") || (!get && !input->endsWith('}')))
                        return;
                    QByteArray status = "200 OK";
                    QByteArray body;
                    if (get) {
                        body = R"({"object":"list","data":[)" + (chat.isEmpty() ? QByteArray() : R"({"id":")" + chat + R"(","kind":"chat"})")
                            + "]}";
                    } else {
                        requests.append(*input);
                        if (refuseStream && input->contains(R"("stream":true)")) {
                            status = "400 Bad Request";
                            body = R"({"error":{"message":"stream unsupported"}})";
                        } else if (chat.isEmpty()) {
                            status = "503 Service Unavailable";
                            body = R"({"error":{"code":503,"type":"winshun_local_model","message":"no model yet"}})";
                        } else {
                            body = R"({"choices":[{"message":{"content":"你好"}}]})";
                        }
                    }
                    input->clear();
                    socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    std::string endpoint() const { return "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"; }

    QTcpServer server;
    bool listening = false;
    QByteArray chat = "qwen3.5-2b"; // the chat model it runs; empty: none yet
    bool refuseStream = false;
    QByteArrayList requests; // the POSTs
};

// WinShunTranslate.exe spoken to as Win顺 speaks to it: the answers by id,
// and how many times it asked to be asked again (winshun/refresh).
class Runner {
public:
    Runner()
    {
        QObject::connect(&process, &QProcess::readyReadStandardOutput, &process, [this] {
            output += process.readAllStandardOutput();
            while (output.contains('\n')) {
                const auto end = output.indexOf('\n');
                const auto message = Json::parse(output.first(end).toStdString());
                output.remove(0, end + 1);
                if (message && (*message)["id"].isNumber())
                    replies[(*message)["id"].toInt()] = *message;
                else if (message && (*message)["method"].toString() == "query/partial")
                    partials.push_back((*message)["params"]);
                else if (message && (*message)["method"].toString() == "winshun/refresh")
                    ++refreshes;
                else if (message && (*message)["method"].toString() == "winshun/status")
                    statuses.push_back((*message)["params"]);
                else if (message && (*message)["method"].toString() == "winshun/settings/update")
                    updates.push_back((*message)["params"]["settings"]);
            }
        });
        process.start(QCoreApplication::applicationDirPath() + QStringLiteral("/WinShunTranslate.exe"));
    }
    ~Runner()
    {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
    }

    void send(const char* method, Json params, int id = 0)
    {
        Json message(Json::Object {{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}});
        if (id)
            message.set("id", id);
        process.write(QByteArray::fromStdString(message.dump()) + '\n');
    }
    bool answered(long long id, int ms = 5000)
    {
        return QTest::qWaitFor([&] { return replies.contains(id); }, ms);
    }
    Json item(long long id, int index = 0) { return replies[id]["result"]["items"].toArray()[index]; }

    QProcess process;
    QByteArray output;
    std::map<long long, Json> replies;
    std::vector<Json> partials;
    int refreshes = 0;
    std::vector<Json> statuses; // winshun/status: the card's line, as it changed
    std::vector<Json> updates; // winshun/settings/update: what it set itself
};

} // namespace

class TestTranslate : public QObject {
    Q_OBJECT

private slots:
    void protocolKeepsReadingWhileTranslationIsPending()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        bool oldReceived = false;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input, sent = false]() mutable {
                    input->append(socket->readAll());
                    if (sent || !input->contains("\r\n\r\n") || !input->endsWith('}'))
                        return;
                    sent = true;
                    const bool old = input->contains("old query");
                    oldReceived |= old;
                    const auto respond = [socket] {
                        const QByteArray body = R"({"choices":[{"message":{"content":"new answer"}}]})";
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    };
                    if (old)
                        QTimer::singleShot(2500, socket, respond);
                    else
                        respond();
                });
            }
        });
        QTemporaryDir data;
        QVERIFY(data.isValid());
        QProcess process;
        QByteArray output;
        std::map<long long, Json> replies;
        QObject::connect(&process, &QProcess::readyReadStandardOutput, &process, [&] {
            output += process.readAllStandardOutput();
            while (output.contains('\n')) {
                const auto end = output.indexOf('\n');
                const auto message = Json::parse(output.first(end).toStdString());
                output.remove(0, end + 1);
                if (message && (*message)["id"].isNumber())
                    replies[(*message)["id"].toInt()] = *message;
            }
        });
        process.start(QCoreApplication::applicationDirPath() + QStringLiteral("/WinShunTranslate.exe"));
        QVERIFY(process.waitForStarted());
        const auto send = [&](const char* method, Json params, int id = 0) {
            Json message(Json::Object {{"jsonrpc", "2.0"}, {"method", method}, {"params", std::move(params)}});
            if (id)
                message.set("id", id);
            process.write(QByteArray::fromStdString(message.dump()) + '\n');
        };
        send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "openai"}, {"apiKey", "fixture"},
                {"endpoint", "http://127.0.0.1:" + std::to_string(server.serverPort())}}}}, 1);
        QVERIFY(QTest::qWaitFor([&] { return replies.contains(1); }));
        send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "old query"}}, 2);
        QVERIFY(QTest::qWaitFor([&] { return oldReceived; }));
        QElapsedTimer elapsed;
        elapsed.start();
        send("cancel", Json::Object {{"queryId", 1}});
        send("query", Json::Object {{"queryId", 2}, {"command", "tr"}, {"text", "new query"}}, 3);
        QVERIFY(QTest::qWaitFor([&] { return replies.contains(3); }, 1500));
        QVERIFY(elapsed.elapsed() < 1200);
        QCOMPARE(replies[3]["result"]["items"].toArray()[0]["title"].toString(), std::string("new answer"));
        QCOMPARE(replies[3]["result"]["cache"].toInt(), 300LL);
        send("shutdown", Json::Object {}, 4);
        QVERIFY(QTest::qWaitFor([&] { return process.state() == QProcess::NotRunning; }));
        QCOMPARE(process.exitCode(), 0);
    }

    // GitHub #495: 测试连接 on the card (winshun/status's button) sends one
    // word to the service chosen and the line says how it went; no line
    // while there is nothing to test.
    void testConnectionOnTheCard()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, input] {
                    input->append(socket->readAll());
                    if (!input->contains("\r\n\r\n") || !input->endsWith('}'))
                        return;
                    const bool good = input->contains("Bearer good");
                    input->clear(); // the connection is kept: the next request comes on it
                    const QByteArray body = good ? QByteArray(R"({"choices":[{"message":{"content":"你好"}}]})")
                                                 : QByteArray(R"({"error":{"message":"Incorrect API key provided"}})");
                    socket->write((good ? QByteArray("HTTP/1.1 200 OK") : QByteArray("HTTP/1.1 401 Unauthorized"))
                        + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                });
            }
        });
        const std::string endpoint = "http://127.0.0.1:" + std::to_string(server.serverPort());
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        const auto toneCame = [&plugin](const std::string& tone, std::size_t from) {
            return QTest::qWaitFor([&] {
                return std::any_of(plugin.statuses.begin() + static_cast<std::ptrdiff_t>(std::min(from, plugin.statuses.size())),
                    plugin.statuses.end(), [&](const Json& s) { return s["tone"].toString() == tone; });
            }, 10000);
        };
        // No service chosen: what there is to choose, nothing to test, no page.
        plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
            {"capabilities", Json::Object {{"statusLinks", true}}}, {"settings", Json::Object {{"provider", "none"}, {"localEndpoint", kNoLocalModels}}}}, 1);
        QVERIFY(plugin.answered(1));
        QVERIFY(toneCame("idle", 0));
        QVERIFY2(plugin.statuses.back()["text"].toString().find("免费的有智谱 GLM") != std::string::npos, plugin.statuses.back().dump().c_str());
        QVERIFY(plugin.statuses.back()["actions"].toArray().empty());

        // Nothing set (the free default), no key yet: the line says so, and its
        // button opens the page where the key is got (Win顺 0.54.0: statusLinks).
        std::size_t seen = plugin.statuses.size();
        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {{"localEndpoint", kNoLocalModels}}}});
        QVERIFY(toneCame("idle", seen));
        QVERIFY2(plugin.statuses.back()["text"].toString().find("还差智谱 GLM 的密钥") != std::string::npos, plugin.statuses.back().dump().c_str());
        QCOMPARE(plugin.statuses.back()["actions"].toArray()[0]["id"].toString(), std::string("key"));
        QCOMPARE(plugin.statuses.back()["actions"].toArray()[0]["title"].toString(), std::string("获取密钥"));
        plugin.send("action", Json::Object {{"command", ""}, {"action", "key"}, {"trigger", "status"}}, 5);
        QVERIFY(plugin.answered(5));
        const Json opened = plugin.replies[5]["result"]["effects"].toArray()[0];
        QCOMPARE(opened["type"].toString(), std::string("open"));
        QCOMPARE(opened["url"].toString(), std::string("https://open.bigmodel.cn/usercenter/proj-mgmt/apikeys"));

        // A key entered: tested at once, no button to find first; the line
        // says what the service said, and the button tries again.
        seen = plugin.statuses.size();
        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {{"provider", "openai"}, {"apiKey", "bad"}, {"endpoint", endpoint}}}});
        QVERIFY(toneCame("busy", seen));
        QVERIFY(toneCame("error", seen));
        QCOMPARE(plugin.statuses.back()["actions"].toArray()[0]["id"].toString(), std::string("test"));
        seen = plugin.statuses.size();
        plugin.send("action", Json::Object {{"command", ""}, {"action", "test"}, {"trigger", "status"}}, 2);
        QVERIFY(plugin.answered(2));
        QVERIFY(toneCame("busy", seen));
        QVERIFY(toneCame("error", seen));
        QCOMPARE(plugin.statuses.back()["actions"].toArray().size(), std::size_t(1)); // to try again

        // Only the language to translate into changed: the line stands, nothing is sent.
        seen = plugin.statuses.size();
        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {{"provider", "openai"}, {"apiKey", "bad"}, {"endpoint", endpoint},
            {"target", "ja"}}}});
        QTest::qWait(300);
        QCOMPARE(plugin.statuses.size(), seen);

        // The right key: reached, at once.
        seen = plugin.statuses.size();
        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {{"provider", "openai"}, {"apiKey", "good"}, {"endpoint", endpoint}}}});
        QVERIFY2(toneCame("ok", seen), plugin.statuses.back().dump().c_str());
        QVERIFY2(plugin.statuses.back()["text"].toString().find("连接正常") != std::string::npos, plugin.statuses.back()["text"].toString().c_str());
        QVERIFY2(plugin.statuses.back()["text"].toString().find("可以翻译了") != std::string::npos, plugin.statuses.back()["text"].toString().c_str());
        seen = plugin.statuses.size();
        plugin.send("action", Json::Object {{"command", ""}, {"action", "test"}, {"trigger", "status"}}, 3);
        QVERIFY(plugin.answered(3));
        QVERIFY2(toneCame("ok", seen), plugin.statuses.back().dump().c_str());
        plugin.send("shutdown", Json::Object {}, 4);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    // Typed with nothing set up: no request goes out, and the rows say what
    // is missing and where the key is got. The dictionary of a model that
    // only translates (Hunyuan-MT) says to take a general one.
    // Enter on 下载词库 keeps the box open: the row says how far it is, then
    // the word's rows are there; a download that fails says why, in the row,
    // which still downloads.
    void protocolDownloadsWithTheBoxLeftOpen()
    {
        // A file of CC-CEDICT's size, so that the check on it passes.
        std::string text = "銀行 银行 [yin2 hang2] /bank/\n";
        for (int i = 0; text.size() < 5'200'000; ++i)
            text += "詞 词" + std::to_string(i) + " [ci2] /a made-up entry to make up the size of the file/\n";
        mz_zip_archive writer {};
        void* buffer = nullptr;
        size_t size = 0;
        QVERIFY(mz_zip_writer_init_heap(&writer, 0, 0));
        QVERIFY(mz_zip_writer_add_mem(&writer, "cedict_ts.u8", text.data(), text.size(), MZ_BEST_SPEED));
        QVERIFY(mz_zip_writer_finalize_heap_archive(&writer, &buffer, &size));
        const QByteArray zip(static_cast<const char*>(buffer), static_cast<qsizetype>(size));
        mz_free(buffer);
        mz_zip_writer_end(&writer);

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QPointer<QTcpSocket> waiting;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                    if (socket->readAll().contains("\r\n\r\n"))
                        waiting = socket; // answered when the test says
                });
            }
        });
        const auto answer = [&](const QByteArray& status, const QByteArray& body) {
            waiting->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            waiting->disconnectFromHost();
            waiting = nullptr;
        };
        qputenv("WINSHUN_TEST_CEDICT_URL", "http://127.0.0.1:" + QByteArray::number(server.serverPort()) + "/cedict.zip");
        const auto unset = qScopeGuard([] { qunsetenv("WINSHUN_TEST_CEDICT_URL"); });

        for (const bool fails : {false, true}) {
            QTemporaryDir data;
            QVERIFY(data.isValid());
            Runner plugin;
            QVERIFY(plugin.process.waitForStarted());
            plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
                {"settings", Json::Object {{"provider", "none"}}}}, 1);
            QVERIFY(plugin.answered(1));
            int id = 1;
            const auto first = [&] {
                ++id;
                plugin.send("query", Json::Object {{"queryId", id}, {"command", "dict"}, {"text", "银行"}}, id);
                return plugin.answered(id) ? plugin.item(id) : Json();
            };
            const Json offered = first();
            QCOMPARE(offered["id"].toString(), std::string("download"));
            // Asked again while it stands: Win顺 takes a refresh() only for an
            // answer that asked for one.
            QCOMPARE(plugin.replies[id]["result"]["rerun"].toInt(), 1LL);
            plugin.send("action", Json::Object {{"command", "dict"}, {"action", "download"}, {"item", offered}}, 500);
            QVERIFY(plugin.answered(500));
            QCOMPARE(plugin.replies[500]["result"]["effects"].toArray().size(), std::size_t(1));
            QCOMPARE(plugin.replies[500]["result"]["effects"].toArray()[0]["type"].toString(), std::string("keep"));
            QVERIFY(QTest::qWaitFor([&] { return !waiting.isNull(); }, 10000));
            const Json busy = first();
            QCOMPARE(busy["id"].toString(), std::string("downloading"));
            QCOMPARE(plugin.replies[id]["result"]["rerun"].toInt(), 1LL);
            QVERIFY(busy["title"].toString().find("CC-CEDICT") != std::string::npos);
            const int refreshes = plugin.refreshes;
            if (fails) {
                answer("404 Not Found", {});
            } else {
                // Half of it, a wait, then a little more: the row says how much
                // has come, not the title over again nor "0" for a small file.
                waiting->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(zip.size()) + "\r\n\r\n");
                waiting->write(zip.first(zip.size() / 2));
                QTest::qWait(1200);
                waiting->write(zip.mid(zip.size() / 2, 1000));
                QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes > refreshes; }, 10000));
                const std::string line = first()["subtitle"].toString();
                QVERIFY2(line.starts_with("已下载 ") && line.ends_with(" MB") && line != "已下载 0.0 MB", line.c_str());
                waiting->write(zip.mid(zip.size() / 2 + 1000));
                waiting->disconnectFromHost();
                waiting = nullptr;
            }
            // The box is asked to query again when it is over, either way.
            QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes > refreshes && first()["id"].toString() != "downloading"; }, 30000));
            const Json after = first();
            if (fails) {
                QCOMPARE(after["id"].toString(), std::string("download"));
                QVERIFY2(after["subtitle"].toString().find("mdbg.net") != std::string::npos, after["subtitle"].toString().c_str());
                QCOMPARE(after["actions"].toArray()[0]["id"].toString(), std::string("download"));
            } else {
                QCOMPARE(after["title"].toString(), std::string("银行  yín háng"));
                QVERIFY(!plugin.replies[id]["result"]["rerun"].isNumber()); // nothing left to wait for
            }
            plugin.send("shutdown", Json::Object {}, 999);
            QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
        }
    }

    // A single word translated: under it a row that looks it up in the
    // dictionary, with what the dictionary says of it (GitHub #731).
    void protocolOffersTheDictionaryForOneWord()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        QFile u8(data.filePath(u"cedict_ts.u8"_s));
        QVERIFY(u8.open(QIODevice::WriteOnly));
        u8.write("銀行 银行 [yin2 hang2] /bank/\n");
        u8.close();
        std::string error;
        std::atomic_bool canceled = false;
        QVERIFY2(wsplugin::dict::importFile(wsplugin::dict::Book::Chinese, std::filesystem::path(u8.fileName().toStdWString()),
                     data.path().toStdString(), canceled, error), error.c_str());
        LocalModelsStandIn service;
        QVERIFY(service.listening);
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "openai"}, {"apiKey", "fixture"}, {"endpoint", service.endpoint()}}}}, 1);
        QVERIFY(plugin.answered(1));
        int id = 1;
        const auto rows = [&](const char* text) {
            ++id;
            plugin.send("query", Json::Object {{"queryId", id}, {"command", "tr"}, {"text", text}}, id);
            return plugin.answered(id) ? plugin.replies[id]["result"]["items"].toArray().size() : std::size_t(0);
        };
        QCOMPARE(rows("银行"), std::size_t(3));
        QCOMPARE(plugin.item(id, 2)["title"].toString(), std::string("查词典：银行"));
        QCOMPARE(plugin.item(id, 2)["subtitle"].toString(), std::string("yín háng · bank"));
        QCOMPARE(plugin.item(id, 2)["actions"].toArray()[0]["id"].toString(), std::string("dictionary"));
        const int asked = id;
        plugin.send("action", Json::Object {{"command", "tr"}, {"action", "dictionary"}, {"item", plugin.item(asked, 2)}}, 90);
        QVERIFY(plugin.answered(90));
        QCOMPARE(plugin.replies[90]["result"]["effects"].toArray()[0]["type"].toString(), std::string("setQuery"));
        QCOMPARE(plugin.replies[90]["result"]["effects"].toArray()[0]["text"].toString(), std::string("dict 银行"));
        QCOMPARE(rows("我喜欢苹果。"), std::size_t(2)); // a sentence
        QCOMPARE(rows("苹果"), std::size_t(2)); // a word the dictionary has not
        QCOMPARE(rows("two words"), std::size_t(2));
        QCOMPARE(rows("apple."), std::size_t(3)); // its dictionary not there yet: offered
        QCOMPARE(plugin.item(id, 2)["title"].toString(), std::string("查词典：apple"));
        QVERIFY(plugin.item(id, 2)["subtitle"].toString().find("下载") != std::string::npos);
        // Asked by an AI or the ws command line: the translation alone.
        plugin.send("query", Json::Object {{"queryId", 50}, {"command", "tr"}, {"text", "银行"}, {"source", "command"}}, 50);
        QVERIFY(plugin.answered(50));
        QCOMPARE(plugin.replies[50]["result"]["items"].toArray().size(), std::size_t(2));
        plugin.send("shutdown", Json::Object {}, 99);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    void protocolSaysWhatIsMissing()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"localEndpoint", kNoLocalModels}}}}, 1);
        QVERIFY(plugin.answered(1));
        QElapsedTimer elapsed;
        elapsed.start();
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "hello"}}, 2);
        QVERIFY(plugin.answered(2));
        QVERIFY2(elapsed.elapsed() < 1000, qPrintable(QString::number(elapsed.elapsed()))); // no local models: known at once
        QCOMPARE(plugin.item(2)["id"].toString(), std::string("setup"));
        QCOMPARE(plugin.item(2)["title"].toString(), std::string("还差智谱 GLM 的密钥（免费）"));
        QCOMPARE(plugin.item(2, 1)["open"]["url"].toString(), std::string("https://open.bigmodel.cn/usercenter/proj-mgmt/apikeys"));

        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {{"provider", "siliconflow"}, {"siliconflowKey", "k"}}}});
        plugin.send("query", Json::Object {{"queryId", 2}, {"command", "aidict"}, {"text", "hello"}}, 3);
        QVERIFY(plugin.answered(3));
        QCOMPARE(plugin.item(3)["id"].toString(), std::string("setup"));
        QVERIFY2(plugin.item(3)["title"].toString().find("只会翻译") != std::string::npos, plugin.item(3).dump().c_str());
        plugin.send("shutdown", Json::Object {}, 4);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    void offlineDictionaryRouteNeedsNoAiService()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "none"}, {"endpoint", "https://invalid.example"}}}}, 1);
        QVERIFY(plugin.answered(1));
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "dict"}, {"text", "hello"}}, 2);
        QVERIFY(plugin.answered(2, 1000));
        QCOMPARE(plugin.item(2)["id"].toString(), std::string("download"));
        QCOMPARE(plugin.item(2)["actions"].toArray()[0]["id"].toString(), std::string("download"));
        QCOMPARE(plugin.item(2)["data"]["book"].toString(), std::string("en"));
        QCOMPARE(plugin.item(2)["actions"].toArray()[1]["id"].toString(), std::string("online"));
        plugin.send("action", Json::Object {{"command", "dict"}, {"action", "online"}, {"item", plugin.item(2)}}, 5);
        QVERIFY(plugin.answered(5));
        QCOMPARE(plugin.replies[5]["result"]["effects"].toArray()[0]["type"].toString(), std::string("setQuery"));
        QCOMPARE(plugin.replies[5]["result"]["effects"].toArray()[0]["text"].toString(), std::string("dictol hello"));
        plugin.send("query", Json::Object {{"queryId", 2}, {"command", "dict"}, {"text", "ねこ"}}, 3);
        QVERIFY(plugin.answered(3, 1000));
        QCOMPARE(plugin.item(3)["data"]["book"].toString(), std::string("ja"));
        plugin.send("shutdown", Json::Object {}, 4);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    void onlineAndAiDictionaryCommandsRemainIndependent()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "none"}, {"showChinese", false}, {"showEnglish", true}, {"autoOnline", false}, {"dictionaryRows", 2}}}}, 1);
        QVERIFY(plugin.answered(1));
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "dictol"}, {"text", ""}}, 2);
        QVERIFY(plugin.answered(2, 1000));
        QCOMPARE(plugin.item(2)["id"].toString(), std::string("online-hint"));
        plugin.send("query", Json::Object {{"queryId", 2}, {"command", "aidict"}, {"text", "hello"}}, 3);
        QVERIFY(plugin.answered(3, 1000));
        QCOMPARE(plugin.item(3)["id"].toString(), std::string("setup"));
        plugin.send("shutdown", Json::Object {}, 4);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    // Nothing typed after tr: besides the hint, 截图翻译 (the screenshot
    // plugin's) is offered where translation is looked for, as a link Win顺
    // carries out; a Win顺 that does not know such links is not sent one. Not for dict.
    void protocolOffersScreenTranslationBeforeAnythingIsTyped()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        for (const bool links : {true, false}) {
            Runner plugin;
            QVERIFY(plugin.process.waitForStarted());
            plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
                {"capabilities", Json::Object {{"commandLinks", links}}},
                {"settings", Json::Object {{"localEndpoint", kNoLocalModels}}}}, 1);
            QVERIFY(plugin.answered(1));
            plugin.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "  "}}, 2);
            QVERIFY(plugin.answered(2));
            const auto rows = plugin.replies[2]["result"]["items"].toArray();
            QCOMPARE(rows.size(), std::size_t(links ? 2 : 1));
            QCOMPARE(plugin.item(2)["id"].toString(), std::string("hint"));
            if (links) {
                QCOMPARE(plugin.item(2, 1)["title"].toString(), std::string("截图翻译"));
                QCOMPARE(plugin.item(2, 1)["open"]["url"].toString(), std::string("winshun:plugin/winshun.capture/capture/translate"));
            }
            plugin.send("query", Json::Object {{"queryId", 2}, {"command", "aidict"}, {"text", ""}}, 3);
            QVERIFY(plugin.answered(3));
            QCOMPARE(plugin.replies[3]["result"]["items"].toArray().size(), std::size_t(1));
            plugin.send("shutdown", Json::Object {}, 4);
            QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
        }
    }

    void screenshotLearnsWhenStreamingIsUnavailable()
    {
        LocalModelsStandIn service;
        QVERIFY(service.listening);
        service.refuseStream = true;
        Runner plugin;
        plugin.send("initialize", Json::Object {{"locale", "en"},
            {"settings", Json::Object {{"provider", "openai"}, {"apiKey", "fixture"}, {"endpoint", service.endpoint()}}}}, 1);
        QVERIFY(plugin.answered(1));
        for (int id : {2, 3}) {
            plugin.send("query", Json::Object {{"queryId", id}, {"command", "tr"}, {"source", "command"},
                {"acceptPartial", true}, {"text", id == 2 ? "Hello" : "Good morning"}}, id);
            QVERIFY(plugin.answered(id));
            QCOMPARE(plugin.item(id)["copy"].toString(), std::string("你好"));
            QCOMPARE(service.requests.size(), id);
        }
        QVERIFY(plugin.partials.empty());
    }

    void screenshotServiceBacksOffTogether()
    {
        // A generic OpenAI-compatible endpoint refuses its first two
        // overlapping requests. Retrying them together would hit 429 again.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        int active = 0;
        int peakAfterLimit = 0;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray()]() mutable {
                    input += socket->readAll();
                    if (!input.endsWith('}'))
                        return;
                    const bool busy = ++requests <= 2;
                    if (!busy)
                        peakAfterLimit = std::max(peakAfterLimit, ++active);
                    QTimer::singleShot(busy ? 0 : 250, socket, [&, socket, busy] {
                        if (!busy)
                            --active;
                        const QByteArray body = busy ? R"({"error":{"code":"rate_limit_exceeded"}})"
                                                     : R"({"choices":[{"message":{"content":"ok"}}]})";
                        socket->write((busy ? QByteArray("HTTP/1.1 429 Busy") : QByteArray("HTTP/1.1 200 OK"))
                            + "\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    });
                });
            }
        });
        Runner plugin;
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"settings", Json::Object {{"provider", "openai"},
            {"apiKey", "fixture"}, {"endpoint", "http://127.0.0.1:" + std::to_string(server.serverPort())}}}}, 1);
        QVERIFY(plugin.answered(1));
        for (int id : {2, 3})
            plugin.send("query", Json::Object {{"queryId", id}, {"command", "tr"}, {"source", "command"},
                {"acceptPartial", true}, {"text", id == 2 ? "alpha" : "beta"}}, id);
        for (int id : {2, 3}) {
            QVERIFY(plugin.answered(id));
            QCOMPARE(plugin.item(id)["copy"].toString(), std::string("ok"));
        }
        QCOMPARE(requests, 4);
        QCOMPARE(peakAfterLimit, 1);
    }

    void screenshotReceivesBlocksBeforeCompletion_data()
    {
        QTest::addColumn<bool>("numbered");
        QTest::newRow("chat") << false;
        QTest::newRow("local") << true;
    }

    // Hold back the second block until the screenshot gets the first. A
    // split escape or the opening of the next string must never be painted.
    void screenshotReceivesBlocksBeforeCompletion()
    {
        QFETCH(bool, numbered);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QPointer<QTcpSocket> active;
        QByteArray request;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                request += socket->readAll();
                if (active || !request.endsWith('}'))
                    return;
                active = socket;
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
                socket->write(chunk(numbered ? sse("1. 一\"二\n2. 三") : sse("[\"一\\") + sse("\"二\",\"三")));
            });
        });
        Runner plugin;
        const auto endpoint = "http://127.0.0.1:" + std::to_string(server.serverPort());
        const Json settings = numbered ? Json::Object {{"provider", "local"}, {"localEndpoint", endpoint}}
                                       : Json::Object {{"provider", "openai"}, {"apiKey", "fixture"}, {"endpoint", endpoint}};
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"settings", settings}}, 1);
        QVERIFY(plugin.answered(1));
        plugin.send("query", Json::Object {{"queryId", 42}, {"command", "tr"}, {"source", "command"},
            {"acceptPartial", true}, {"text", "one two\nthree four"}}, 2);
        QTRY_VERIFY(active);
        QVERIFY(request.contains(R"("stream":true)"));
        QTRY_VERIFY(!plugin.partials.empty());
        QVERIFY(!plugin.replies.contains(2));
        const auto& first = plugin.partials.front();
        QCOMPARE(first["queryId"].toInt(), 42LL);
        QCOMPARE(first["items"].toArray().at(0)["copy"].toString(), std::string("一\"二"));
        active->write(chunk(sse(numbered ? "四" : "四\"]") + "data: [DONE]\n\n") + "0\r\n\r\n");
        QVERIFY(plugin.answered(2));
        QCOMPARE(plugin.item(2)["copy"].toString(), std::string("一\"二\n三四"));
    }

    // A chat service typed to in the launcher: the reply as it comes, asked
    // again (rerun, refresh) until it is all there; the local models' own
    // "not yet" as a row that opens their settings card.
    void protocolStreamsAnAnswerThatTakesLong()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QByteArray request;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input, sent = false]() mutable {
                    input->append(socket->readAll());
                    if (sent || !input->contains("\r\n\r\n") || !input->endsWith('}'))
                        return;
                    sent = true;
                    request = *input;
                    // One request a connection (Connection: close), so that
                    // WinHTTP does not send the next on this one.
                    if (input->contains("Fehler")) {
                        const QByteArray body = R"({"error":{"code":503,"type":"winshun_local_model","message":"no model yet"}})";
                        socket->write("HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    if (!input->contains(R"("stream":true)")) {
                        const QByteArray body = R"({"choices":[{"message":{"content":"你好"}}]})";
                        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
                    socket->write(chunk(sse("你")));
                    QTimer::singleShot(2200, socket, [socket] {
                        socket->write(chunk(sse("好") + "data: [DONE]\n\n"));
                        socket->write("0\r\n\r\n");
                        socket->disconnectFromHost();
                    });
                });
            }
        });
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"capabilities", Json::Object {{"settingsLinks", true}}},
            {"settings", Json::Object {{"provider", "local"}, {"localEndpoint", "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"}}}}, 1);
        QVERIFY(plugin.answered(1));

        QElapsedTimer elapsed;
        elapsed.start();
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "Hallo"}}, 2);
        QVERIFY(plugin.answered(2));
        QVERIFY2(elapsed.elapsed() < 2000, qPrintable(QString::number(elapsed.elapsed())));
        QVERIFY(request.contains("POST /v1/chat/completions HTTP/1.1"));
        QVERIFY(request.contains(R"("stream":true)"));
        QVERIFY(!request.contains("Authorization"));
        QCOMPARE(text(plugin.item(2)["id"].toString()), u"working"_s);
        QCOMPARE(text(plugin.item(2)["title"].toString()), u"你"_s);
        QCOMPARE(plugin.replies[2]["result"]["rerun"].toInt(), 2LL);
        QCOMPARE(plugin.replies[2]["result"]["cache"].toInt(), 0LL);

        QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes >= 2; }, 5000)); // the rest came, then the end
        QVERIFY(elapsed.elapsed() > 2200);
        plugin.send("query", Json::Object {{"queryId", 2}, {"command", "tr"}, {"text", "Hallo"}}, 3);
        QVERIFY(plugin.answered(3, 1000));
        QCOMPARE(text(plugin.item(3)["title"].toString()), u"你好"_s);
        QCOMPARE(plugin.replies[3]["result"]["cache"].toInt(), 300LL);
        QVERIFY(!plugin.replies[3]["result"].has("rerun"));

        plugin.send("query", Json::Object {{"queryId", 3}, {"command", "tr"}, {"text", "Fehler"}}, 4);
        QVERIFY(plugin.answered(4, 2000));
        QCOMPARE(text(plugin.item(4)["id"].toString()), u"setup"_s);
        QCOMPARE(text(plugin.item(4)["title"].toString()), u"The local model cannot translate yet: no model yet"_s);
        QCOMPARE(text(plugin.item(4)["open"]["url"].toString()), u"winshun:settings/plugin/winshun.localmodel"_s);

        // A command call (translate_text, the AI) is answered in one go.
        plugin.send("query", Json::Object {{"queryId", 4}, {"command", "tr"}, {"text", "Hallo Welt"}, {"source", "command"}}, 5);
        QVERIFY(plugin.answered(5, 5000));
        QCOMPARE(text(plugin.item(5)["title"].toString()), u"你好"_s);

        plugin.send("shutdown", Json::Object {}, 6);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
        QCOMPARE(plugin.process.exitCode(), 0);
    }

    // GitHub #611, against a server that refuses a field it does not know
    // (400, as OpenAI's own does) and whose model reasons before it answers:
    // the request refused is sent again without what turns thinking off, and
    // this address and model are asked without it from then on; while the
    // model reasons, the row says so.
    void protocolAsksAgainWithoutWhatIsRefusedAndSaysTheModelThinks()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QByteArrayList requests;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input, sent = false]() mutable {
                    input->append(socket->readAll());
                    if (sent || !input->contains("\r\n\r\n") || !input->endsWith('}'))
                        return;
                    sent = true;
                    requests.append(*input);
                    if (input->contains("thinking")) { // "thinking", "enable_thinking", "chat_template_kwargs"
                        const QByteArray body = R"({"error":{"message":"Unrecognized request argument supplied: thinking","type":"invalid_request_error"}})";
                        socket->write("HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    if (input->contains("kaputt")) { // refused whatever is sent: a model it does not have, say
                        const QByteArray body = R"({"error":{"message":"model not found"}})";
                        socket->write("HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size())
                            + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    if (!input->contains(R"("stream":true)")) {
                        const QByteArray body = R"({"choices":[{"message":{"content":"你好"}}]})";
                        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
                    socket->write(chunk(R"(data: {"choices":[{"delta":{"reasoning_content":"The user wants a translation.","content":""}}]})" "\n\n"));
                    QTimer::singleShot(2200, socket, [socket] {
                        socket->write(chunk(sse("你好") + "data: [DONE]\n\n"));
                        socket->write("0\r\n\r\n");
                        socket->disconnectFromHost();
                    });
                });
            }
        });
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "openai"}, {"endpoint", "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"},
                             {"model", "reasoner"}, {"localEndpoint", kNoLocalModels}}}}, 1);
        QVERIFY(plugin.answered(1));

        // Refused with the fields, answered without: the translation, after two requests.
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "Hallo"}, {"source", "command"}}, 2);
        QVERIFY(plugin.answered(2));
        QCOMPARE(text(plugin.item(2)["title"].toString()), u"你好"_s);
        QCOMPARE(requests.size(), 2);
        QVERIFY(requests[0].contains(R"("thinking":{"type":"disabled"})") && requests[0].contains(R"("enable_thinking":false)"));
        QVERIFY(!requests[1].contains("thinking"));
        QVERIFY(requests[1].contains(R"("model":"reasoner")") && requests[1].contains("Hallo"));

        // From then on without them: one request.
        plugin.send("query", Json::Object {{"queryId", 2}, {"command", "tr"}, {"text", "Welt"}, {"source", "command"}}, 3);
        QVERIFY(plugin.answered(3));
        QCOMPARE(text(plugin.item(3)["title"].toString()), u"你好"_s);
        QCOMPARE(requests.size(), 3);
        QVERIFY(!requests[2].contains("thinking"));

        // Typed in the launcher: the model reasons for two seconds, and the row says what it waits for.
        plugin.send("query", Json::Object {{"queryId", 3}, {"command", "tr"}, {"text", "Guten Tag"}}, 4);
        QVERIFY(plugin.answered(4));
        QCOMPARE(text(plugin.item(4)["id"].toString()), u"working"_s);
        QCOMPARE(text(plugin.item(4)["title"].toString()), u"Translating…"_s);
        QCOMPARE(text(plugin.item(4)["subtitle"].toString()), u"The model is thinking first: the translation follows…"_s);
        QCOMPARE(plugin.replies[4]["result"]["rerun"].toInt(), 2LL);
        QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes >= 1; }, 5000));
        QTest::qWait(300);
        plugin.send("query", Json::Object {{"queryId", 4}, {"command", "tr"}, {"text", "Guten Tag"}}, 5);
        QVERIFY(plugin.answered(5, 3000));
        if (text(plugin.item(5)["id"].toString()) == u"working") { // the end not there yet: once more
            QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes >= 2; }, 5000));
            plugin.send("query", Json::Object {{"queryId", 5}, {"command", "tr"}, {"text", "Guten Tag"}}, 6);
            QVERIFY(plugin.answered(6, 3000));
            QCOMPARE(text(plugin.item(6)["title"].toString()), u"你好"_s);
        } else {
            QCOMPARE(text(plugin.item(5)["title"].toString()), u"你好"_s);
        }
        QCOMPARE(requests.size(), 4);

        plugin.send("shutdown", Json::Object {}, 9);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
        QCOMPARE(plugin.process.exitCode(), 0);

        // A request refused either way (another model, here): what the service
        // said, after the two requests, and nothing is remembered from it.
        requests.clear();
        Runner other;
        QVERIFY(other.process.waitForStarted());
        other.send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "openai"}, {"endpoint", "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"},
                             {"model", "kaputt"}, {"localEndpoint", kNoLocalModels}}}}, 1);
        QVERIFY(other.answered(1));
        other.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "Hallo"}, {"source", "command"}}, 2);
        QVERIFY(other.answered(2));
        QVERIFY2(text(other.item(2)["title"].toString()).contains(u"400"_s) || text(other.item(2)["subtitle"].toString()).contains(u"model not found"_s),
            qPrintable(text(other.item(2)["title"].toString()) + u" | "_s + text(other.item(2)["subtitle"].toString())));
        QCOMPARE(requests.size(), 2);
        other.send("query", Json::Object {{"queryId", 2}, {"command", "tr"}, {"text", "Welt"}, {"source", "command"}}, 3);
        QVERIFY(other.answered(3));
        QCOMPARE(requests.size(), 4); // with the fields first again
        QVERIFY(requests[2].contains("thinking"));
        other.send("shutdown", Json::Object {}, 9);
        QVERIFY(QTest::qWaitFor([&] { return other.process.state() == QProcess::NotRunning; }));
    }

    // A free plan takes one request at a time (Zhipu's GLM-4.7-Flash: 429
    // with its code 1302), and a request dropped for newer words still counts
    // there until the model is done with it. Typed in the launcher, the
    // sentence at the end is translated all the same: nothing goes out until
    // the typing pauses, and a "busy" 429 is asked again until the service is
    // free, the row saying so meanwhile.
    void protocolTypingWaitsForAOneAtATimeService()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QElapsedTimer clock;
        clock.start();
        qint64 busyUntil = 0; // the model works on the last request let in until then, wanted or not
        int generationMs = 400;
        QList<QByteArray> asked; // the requests let in
        int refused = 0;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input, sent = false]() mutable {
                    input->append(socket->readAll());
                    if (sent || !input->contains("\r\n\r\n") || !input->endsWith('}'))
                        return;
                    sent = true;
                    if (clock.elapsed() < busyUntil) {
                        ++refused;
                        const QByteArray body = R"({"error":{"code":"1302","message":"Rate limit reached for requests"}})";
                        socket->write("HTTP/1.1 429 Too Many Requests\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                            + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    busyUntil = clock.elapsed() + generationMs;
                    asked.push_back(input->mid(input->indexOf("\r\n\r\n") + 4));
                    QTimer::singleShot(generationMs, socket, [socket] {
                        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
                        socket->write(chunk(sse("translated") + "data: [DONE]\n\n"));
                        socket->write("0\r\n\r\n");
                        socket->disconnectFromHost();
                    });
                });
            }
        });
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "en"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "openai"}, {"openaiKey", "k"},
                {"endpoint", "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1"}}}}, 1);
        QVERIFY(plugin.answered(1));

        int id = 1;
        long long queryId = 0;
        // A key typed: the query before it is dropped, as Win顺 drops it.
        const auto type = [&](const char* words) {
            if (queryId)
                plugin.send("cancel", Json::Object {{"queryId", queryId}});
            plugin.send("query", Json::Object {{"queryId", ++queryId}, {"command", "tr"}, {"text", words}}, ++id);
        };
        // The rows for the words typed last, asked again at each refresh (as
        // Win顺 does) until they are no longer "working".
        const auto lastRows = [&](const char* words) {
            QElapsedTimer waited;
            waited.start();
            while (plugin.answered(id, 12000) && plugin.item(id)["id"].toString() == "working" && waited.elapsed() < 20000) {
                const int seen = plugin.refreshes;
                if (!QTest::qWaitFor([&] { return plugin.refreshes > seen; }, 12000))
                    break;
                type(words);
            }
            return plugin.item(id);
        };

        // Typed quickly: one request, for the words at the end.
        type("I");
        QTest::qWait(150);
        type("I am");
        QTest::qWait(150);
        type("I am the");
        QTest::qWait(150);
        type("I am the one");
        Json last = lastRows("I am the one");
        QCOMPARE(text(last["title"].toString()), u"translated"_s);
        QCOMPARE(refused, 0);
        QCOMPARE(asked.size(), 1);
        QVERIFY2(asked[0].contains("I am the one"), asked[0].constData());

        // Words that came in two goes (an input method's), the first already
        // sent and dropped, the model still at it: asked again until it is free.
        QTest::qWait(500);
        generationMs = 2500;
        asked.clear();
        const int firstOfThese = id + 1;
        type("Am I");
        QTest::qWait(1000);
        type("Am I the one you love most");
        last = lastRows("Am I the one you love most");
        QVERIFY2(last["title"].toString() == "translated", last.dump().c_str());
        QVERIFY(refused > 0); // the model was busy
        QVERIFY2(asked.last().contains("Am I the one you love most"), asked.last().constData());
        bool saidBusy = false;
        for (int i = firstOfThese; i <= id; ++i)
            saidBusy |= plugin.item(i)["subtitle"].toString().find("busy") != std::string::npos;
        QVERIFY(saidBusy);

        plugin.send("shutdown", Json::Object {}, ++id);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    // Nothing listening at the local models' address: what to start.
    // A model downloaded in the local models, and the service chosen (the
    // free default) still without its key: the local model translates
    // meanwhile, the rows say so, and the card says how to have either for
    // good: 获取密钥, or 就用本地模型 (which sets the service). A translation
    // model there is no dictionary: the key is still asked for, and with
    // the local models chosen the row says to choose another model.
    void protocolLocalModelsStandInUntilAKey()
    {
        LocalModelsStandIn local;
        QVERIFY(local.listening);
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
            {"capabilities", Json::Object {{"statusLinks", true}, {"statusCards", true}, {"settingsLinks", true}}},
            {"settings", Json::Object {{"localEndpoint", local.endpoint()}}}}, 1);
        QVERIFY(plugin.answered(1));
        QVERIFY(QTest::qWaitFor([&] { return !plugin.statuses.empty(); }, 5000));
        Json line = plugin.statuses.back();
        QVERIFY2(line["text"].toString().find("现在用本机的本地模型翻译") != std::string::npos, line.dump().c_str());
        QVERIFY2(line["text"].toString().find("要用智谱 GLM（免费）：点“获取密钥”") != std::string::npos, line.dump().c_str());
        QCOMPARE(line["tone"].toString(), std::string("ok"));
        QCOMPARE(line["actions"].toArray().size(), std::size_t(2));
        QCOMPARE(line["actions"].toArray()[0]["id"].toString(), std::string("key"));
        QCOMPARE(line["actions"].toArray()[1]["id"].toString(), std::string("uselocal"));
        QCOMPARE(line["actions"].toArray()[1]["title"].toString(), std::string("就用本地模型"));

        // A command call (the screenshot's translate_text) and a typed one.
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "Hallo"}, {"source", "command"}}, 2);
        QVERIFY(plugin.answered(2, 5000));
        QCOMPARE(text(plugin.item(2)["title"].toString()), u"你好"_s);
        QVERIFY2(plugin.item(2)["subtitle"].toString().find("本地模型（智谱 GLM 还差密钥）") != std::string::npos, plugin.item(2).dump().c_str());
        QCOMPARE(local.requests.size(), 1);
        QVERIFY(local.requests.front().contains("POST /v1/chat/completions"));
        QVERIFY(!local.requests.front().contains("Authorization")); // nobody's key goes to it
        plugin.send("query", Json::Object {{"queryId", 2}, {"command", "tr"}, {"text", "Hallo Welt"}}, 3);
        QVERIFY(plugin.answered(3, 5000));
        long long last = 3;
        if (plugin.item(3)["id"].toString() == "working") { // streamed: asked again
            QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes > 0; }, 5000));
            plugin.send("query", Json::Object {{"queryId", 3}, {"command", "tr"}, {"text", "Hallo Welt"}}, 4);
            QVERIFY(plugin.answered(4, 5000));
            last = 4;
        }
        QCOMPARE(text(plugin.item(last)["title"].toString()), u"你好"_s);

        // 就用本地模型: the service is set to it, as the card's choice would.
        plugin.send("action", Json::Object {{"command", ""}, {"action", "uselocal"}, {"trigger", "status"}}, 5);
        QVERIFY(plugin.answered(5));
        QVERIFY(QTest::qWaitFor([&] { return !plugin.updates.empty(); }, 2000));
        QCOMPARE(plugin.updates.back()["provider"].toString(), std::string("local"));

        // A translation model (HY-MT): no dictionary in the key's place…
        local.chat = "hy-mt1.5-1.8b";
        QTest::qWait(5200); // what the local models offer is asked again after five seconds
        plugin.send("query", Json::Object {{"queryId", 4}, {"command", "aidict"}, {"text", "hello"}, {"source", "command"}}, 6);
        QVERIFY(plugin.answered(6, 5000));
        QCOMPARE(plugin.item(6)["id"].toString(), std::string("setup"));
        QCOMPARE(plugin.item(6)["title"].toString(), std::string("还差智谱 GLM 的密钥（免费）"));
        // … and, chosen, it says to choose another model, on its card.
        std::size_t seen = plugin.statuses.size();
        const auto toneSince = [&plugin](const char* tone, std::size_t from) {
            return QTest::qWaitFor([&] {
                return std::any_of(plugin.statuses.begin() + static_cast<std::ptrdiff_t>(std::min(from, plugin.statuses.size())),
                    plugin.statuses.end(), [&](const Json& s) { return s["tone"].toString() == tone; });
            }, 10000);
        };
        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {{"provider", "local"}, {"localEndpoint", local.endpoint()}}}});
        plugin.send("query", Json::Object {{"queryId", 5}, {"command", "aidict"}, {"text", "hello"}, {"source", "command"}}, 7);
        QVERIFY(plugin.answered(7, 5000));
        QCOMPARE(plugin.item(7)["id"].toString(), std::string("setup"));
        QVERIFY2(plugin.item(7)["title"].toString().find("只会翻译") != std::string::npos, plugin.item(7).dump().c_str());
        QCOMPARE(plugin.item(7)["open"]["url"].toString(), std::string(wsplugin::kLocalModelsCard));
        QVERIFY(toneSince("ok", seen)); // the test a change starts: it translates

        // No model there: the card's test says so, with their card a click away.
        local.chat.clear();
        seen = plugin.statuses.size();
        plugin.send("action", Json::Object {{"command", ""}, {"action", "test"}, {"trigger", "status"}}, 8);
        QVERIFY(plugin.answered(8));
        QVERIFY(toneSince("error", seen));
        line = plugin.statuses.back();
        QVERIFY2(line["text"].toString().find("no model yet") != std::string::npos, line.dump().c_str());
        QVERIFY2(line["text"].toString().find("Enter") == std::string::npos, line.dump().c_str()); // a row's words, not a button's
        QCOMPARE(line["actions"].toArray().size(), std::size_t(2));
        QCOMPARE(line["actions"].toArray()[1]["id"].toString(), std::string("localmodel"));
        plugin.send("action", Json::Object {{"command", ""}, {"action", "localmodel"}, {"trigger", "status"}}, 9);
        QVERIFY(plugin.answered(9));
        QCOMPARE(plugin.replies[9]["result"]["effects"].toArray()[0]["url"].toString(), std::string(wsplugin::kLocalModelsCard));

        plugin.send("shutdown", Json::Object {}, 10);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    // What the local models offer, asked of their relay without loading a
    // model; nothing listening is known at once (Windows takes two seconds
    // to refuse a connection here).
    void localModelsProbe()
    {
        QElapsedTimer elapsed;
        elapsed.start();
        const wsplugin::LocalModels none = wsplugin::probeLocalModels(kNoLocalModels);
        QVERIFY2(elapsed.elapsed() < 500, qPrintable(QString::number(elapsed.elapsed())));
        QVERIFY(!none.running);
        QVERIFY(!wsplugin::probeLocalModels("https://example.com/v1").running); // not this computer's: not asked

        LocalModelsStandIn local;
        QVERIFY(local.listening);
        std::future<wsplugin::LocalModels> asked = std::async(std::launch::async, [&] { return wsplugin::probeLocalModels(local.endpoint()); });
        QVERIFY(QTest::qWaitFor([&] { return asked.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 5000));
        const wsplugin::LocalModels there = asked.get();
        QVERIFY(there.running);
        QCOMPARE(there.chat, std::string("qwen3.5-2b"));
        QVERIFY(there.embedding.empty());

        local.chat.clear();
        asked = std::async(std::launch::async, [&] { return wsplugin::probeLocalModels(local.endpoint() + "/"); });
        QVERIFY(QTest::qWaitFor([&] { return asked.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 5000));
        const wsplugin::LocalModels empty = asked.get();
        QVERIFY(empty.running); // there, with no model yet
        QVERIFY(empty.chat.empty());

        QVERIFY(wsplugin::translationOnlyModel("HY-MT1.5-1.8B-Q4_K_M"));
        QVERIFY(wsplugin::translationOnlyModel("tencent/Hunyuan-MT-7B"));
        QVERIFY(!wsplugin::translationOnlyModel("qwen3.5-2b"));
    }

    // In the place of a service awaiting its key: asked as the local service
    // is, with nobody's key; the rows and the card say whose place it takes.
    void standInForAServiceAwaitingItsKey()
    {
        tr::Settings zhipu = tr::settingsFrom(Json::Object {{"localEndpoint", "http://127.0.0.1:5/v1"}, {"target", "ja"}});
        QVERIFY(tr::awaitingKey(zhipu));
        QCOMPARE(zhipu.localModels, std::string("http://127.0.0.1:5/v1"));
        QVERIFY(!tr::awaitingKey(tr::settingsFrom(Json::Object {{"provider", "none"}}))); // no translating at all
        QVERIFY(!tr::awaitingKey(tr::settingsFrom(Json::Object {{"zhipuKey", "k"}})));
        QVERIFY(!tr::awaitingKey(local()));
        QVERIFY(!tr::awaitingKey(tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://127.0.0.1:11434/v1"}}))); // Ollama: no key

        const tr::Settings s = tr::standIn(zhipu);
        QCOMPARE(s.provider, std::string("local"));
        QCOMPARE(s.endpoint, std::string("http://127.0.0.1:5/v1"));
        QVERIFY(s.key.empty());
        QCOMPARE(s.target, std::string("ja"));
        QCOMPARE(s.standingFor, std::string("zhipu"));
        QCOMPARE(text(tr::standInNote(s, true)), u"本地模型（智谱 GLM 还差密钥）"_s);
        QCOMPARE(text(tr::standInNote(tr::standIn(tr::settingsFrom(Json::Object {{"provider", "siliconflow"}})), true)), u"本地模型（硅基流动还差密钥）"_s);
        QCOMPARE(text(tr::standInNote(tr::standIn(tr::settingsFrom(Json::Object {{"provider", "deepl"}})), true)), u"本地模型（DeepL 还差密钥）"_s);
        QCOMPARE(text(tr::standInNote(s, false)), u"the local model (Zhipu GLM needs its key)"_s);
        QVERIFY(tr::standInNote(local(), true).empty());
        const tr::Request request = tr::buildRequest(s, "Hallo", "zh");
        QCOMPARE(request.url, std::string("http://127.0.0.1:5/v1/chat/completions"));
        QVERIFY(request.authorization.empty());

        const winshun::Items rows = tr::resultRows("Hallo", "你好", "zh", {}, true, tr::standInNote(s, true));
        QCOMPARE(text(rows[0].subtitle), u"→ 中文 · 本地模型（智谱 GLM 还差密钥） · Enter 复制"_s);
        QCOMPARE(text(tr::resultRows("Hallo", "你好", "zh", {}, true)[0].subtitle), u"→ 中文 · Enter 复制"_s);

        QCOMPARE(text(tr::localReadyStatus(zhipu, true, true)),
            u"现在用本机的本地模型翻译（离线）。要用智谱 GLM（免费）：点“获取密钥”，粘贴到下面的密钥框"_s);
        QCOMPARE(text(tr::localReadyStatus(tr::settingsFrom(Json::Object {{"provider", "deepl"}}), true, false)),
            u"现在用本机的本地模型翻译（离线）。要用 DeepL：把密钥粘贴到下面的密钥框"_s);
        QVERIFY(tr::localReadyStatus(tr::settingsFrom(Json::Object {{"provider", "none"}}), true, true).find("用本地模型") != std::string::npos);
        QVERIFY(tr::localReadyStatus(zhipu, false, true).find("Get a key") != std::string::npos);

        const winshun::Item dictionary = tr::localDictionaryRow("hy-mt1.5-1.8b", true, true);
        QCOMPARE(dictionary.id, std::string("setup"));
        QCOMPARE(text(dictionary.title), u"本地模型 hy-mt1.5-1.8b 只会翻译，AI 词典要用通用模型"_s);
        QCOMPARE(text(tr::localDictionaryRow("hy-mt1.5-1.8b", true, false).subtitle), u"在 设置 → 插件 → 本地模型 里把模型选成 Qwen3.5 2B"_s);
    }

    void protocolSaysWhatToStart()
    {
        quint16 port = 0;
        {
            QTcpServer probe;
            QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
            port = probe.serverPort(); // free again when it closes
        }
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted());
        plugin.send("initialize", Json::Object {{"locale", "zh"}, {"dataDir", data.path().toStdString()},
            {"settings", Json::Object {{"provider", "local"}, {"localEndpoint", "http://127.0.0.1:" + std::to_string(port) + "/v1"}}}}, 1);
        QVERIFY(plugin.answered(1));
        plugin.send("query", Json::Object {{"queryId", 1}, {"command", "tr"}, {"text", "hello"}}, 2);
        QVERIFY(plugin.answered(2));
        long long last = 2;
        if (plugin.item(2)["id"].toString() == "working") {
            // Windows tries a refused connection on this computer again for
            // about two seconds: the answer comes after a refresh.
            QVERIFY(QTest::qWaitFor([&] { return plugin.refreshes > 0; }, 8000));
            plugin.send("query", Json::Object {{"queryId", 2}, {"command", "tr"}, {"text", "hello"}}, 3);
            QVERIFY(plugin.answered(3));
            last = 3;
        }
        QCOMPARE(text(plugin.item(last)["id"].toString()), u"setup"_s);
        QCOMPARE(text(plugin.item(last)["title"].toString()), u"本地模型没有在运行"_s);
        // An older Win顺 cannot open another plugin's card: its own settings.
        QCOMPARE(text(plugin.item(last)["open"]["url"].toString()), u"winshun:settings"_s);
        plugin.send("shutdown", Json::Object {}, 4);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    void localService()
    {
        const tr::Settings s = local();
        QCOMPARE(s.endpoint, std::string(tr::kLocalEndpoint));
        QCOMPARE(s.model, std::string("local"));
        QVERIFY(!tr::needsKey(s));
        QVERIFY(tr::chatService(s));
        QVERIFY(tr::loopback("http://127.0.0.1:39281/v1"));
        QVERIFY(tr::loopback("http://LOCALHOST:11434/v1"));
        QVERIFY(tr::loopback("http://[::1]:1234/v1"));
        QVERIFY(tr::loopback("http://user@127.0.0.1/v1"));
        QVERIFY(!tr::loopback("https://127.0.0.1.example.com/v1"));
        QVERIFY(!tr::loopback("https://api.openai.com/v1?host=127.0.0.1"));
        QVERIFY(!tr::loopback("127.0.0.1:11434"));

        // Ollama or LM Studio as "OpenAI-compatible": no key needed, none sent.
        auto ollama = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://localhost:11434/v1"}});
        QVERIFY(!tr::needsKey(ollama));
        QVERIFY(tr::buildRequest(ollama, "hi", "zh").authorization.empty());
        QVERIFY(tr::needsKey(tr::settingsFrom(Json::Object {{"provider", "openai"}})));
        QVERIFY(tr::needsKey(tr::settingsFrom(Json::Object {{"provider", "deepl"}})));
        QVERIFY(!tr::chatService(tr::settingsFrom(Json::Object {{"provider", "microsoft"}})));
    }

    // A service reads only the fields its card shows (showWhen). The endpoint
    // and the model are shared by several services: one left from 火山方舟
    // sent the local model's requests there, keyless, back with 401.
    void servicesReadTheirOwnFields()
    {
        const auto with = [](const char* provider) {
            return tr::settingsFrom(Json::Object {{"provider", provider}, {"endpoint", "https://ark.cn-beijing.volces.com/api/v3"},
                {"model", "doubao-seed-fixture"}, {"region", "eastasia"}, {"openaiKey", "sk-openai"}, {"apiKey", "sk-old"}});
        };
        tr::Settings s = with("local");
        QCOMPARE(s.endpoint, std::string(tr::kLocalEndpoint));
        QCOMPARE(s.model, std::string("local"));
        QVERIFY(s.key.empty()); // nor any key: nothing to send to this computer
        QVERIFY(tr::buildRequest(s, "hi", "zh").authorization.empty());
        // The presets at their own addresses; the model is theirs to choose.
        s = with("deepseek");
        QCOMPARE(s.endpoint, std::string("https://api.deepseek.com"));
        QCOMPARE(s.model, std::string("doubao-seed-fixture"));
        QCOMPARE(s.key, std::string("sk-old")); // no key of its own: the shared one of 2.1.1
        QCOMPARE(with("hunyuan").endpoint, std::string("https://api.hunyuan.cloud.tencent.com/v1"));
        // Microsoft: its global address, its region; DeepL: no region.
        s = with("microsoft");
        QVERIFY(s.endpoint.empty() && s.model.empty());
        QCOMPARE(tr::buildRequest(s, "hi", "zh").url.rfind("https://api.cognitive.microsofttranslator.com/", 0), std::size_t(0));
        QCOMPARE(s.region, std::string("eastasia"));
        QVERIFY(with("deepl").region.empty());
        // OpenAI-compatible: the endpoint is its own, and so is its key.
        s = with("openai");
        QCOMPARE(s.endpoint, std::string("https://ark.cn-beijing.volces.com/api/v3"));
        QCOMPARE(s.key, std::string("sk-openai"));
        QCOMPARE(with("none").key, std::string());
    }

    void localRequest()
    {
        const auto content = [](const tr::Request& r) { return text(parse(r.body)["messages"].toArray()[0]["content"].toString()); };
        tr::Request r = tr::buildRequest(local(), "你好", "en");
        QCOMPARE(r.url, std::string("http://127.0.0.1:39281/v1/chat/completions"));
        QVERIFY(r.authorization.empty());
        Json body = parse(r.body);
        QCOMPARE(body["messages"].toArray().size(), std::size_t(1)); // no system prompt: HY-MT has none
        QCOMPARE(content(r), u"将以下文本翻译为英语，注意只需要输出翻译后的结果，不要额外解释：\n\n你好"_s);
        QCOMPARE(body["chat_template_kwargs"]["enable_thinking"].toBool(), false);
        QCOMPARE(body["max_tokens"].toInt(), 256LL);
        QVERIFY(!body.has("stream"));
        QVERIFY(parse(tr::buildRequest(local(), "你好", "en", false, true).body)["stream"].toBool());

        QCOMPARE(content(tr::buildRequest(local(), "hello", "zh")), u"将以下文本翻译为中文，注意只需要输出翻译后的结果，不要额外解释：\n\nhello"_s);
        QCOMPARE(content(tr::buildRequest(local(), "hello", "ja")),
            u"Translate the following segment into Japanese, without additional explanation.\n\nhello"_s);
        QVERIFY(content(tr::buildRequest(local(), "one\n\ntwo", "zh")).endsWith(u"\n\n1. one\n2. two\n"_s));
        QVERIFY(content(tr::buildRequest(local(), "one\ntwo", "zh")).contains(u"以下 2 行文本"_s));

        // A long text may take as long an answer; a short one not much.
        QCOMPARE(parse(tr::buildRequest(local(), std::string(1000, 'a'), "zh").body)["max_tokens"].toInt(), 3064LL);
        QCOMPARE(parse(tr::buildRequest(local(), std::string(9000, 'a'), "zh").body)["max_tokens"].toInt(), 8192LL);

        body = parse(tr::buildRequest(local(), "serendipity", "zh", true, false).body);
        QCOMPARE(body["response_format"]["type"].toString(), std::string("json_object"));
        QVERIFY(text(body["messages"].toArray()[0]["content"].toString()).contains(u"\"serendipity\""_s));
    }

    void localNumberedAnswers()
    {
        QCOMPARE(text(tr::answerFromText(local(), "1. 甲\n2) 乙\n3、丙", 3).text), u"甲\n乙\n丙"_s);
        // One missing, or not numbered: kept as it came.
        QCOMPARE(text(tr::answerFromText(local(), "1. 甲\n2. 乙", 3).text), u"1. 甲\n2. 乙"_s);
        QCOMPARE(text(tr::answerFromText(local(), "甲\n乙", 2).text), u"甲\n乙"_s);
        QCOMPARE(text(tr::answerFromText(local(), "1. 甲\n3. 乙", 2).text), u"1. 甲\n3. 乙"_s);
        // One line sent: a number that is part of the text stays.
        QCOMPARE(text(tr::answerFromText(local(), "1. 甲", 1).text), u"1. 甲"_s);
        // The array other models are asked for is read too.
        QCOMPARE(text(tr::answerFromText(local(), R"(["甲","乙"])", 2).text), u"甲\n乙"_s);
        QCOMPARE(text(tr::answerFromText(openai(), "1. 甲\n2. 乙", 2).text), u"1. 甲\n2. 乙"_s);

        const std::string reply = R"({"choices":[{"message":{"content":"1. 甲\n2. 乙"}}]})";
        QCOMPARE(text(tr::parseAnswer(local(), reply, true, 2).text), u"甲\n乙"_s);
    }

    void streamReader()
    {
        tr::StreamReader reader;
        const QByteArray stream = ": comment\r\nevent: message\r\n" + sse("Hel") + sse("lo") + "data: [DONE]\n\n";
        for (qsizetype i = 0; i < stream.size(); i += 7) // in pieces that cut lines anywhere
            reader.feed(std::string_view(stream.constData() + i, std::min<qsizetype>(7, stream.size() - i)));
        QVERIFY(reader.events());
        QVERIFY(reader.done());
        QVERIFY(reader.error().empty());
        QCOMPARE(reader.text(), std::string("Hello"));

        tr::StreamReader partial;
        partial.feed(sse("你").toStdString() + "data: {\"choi");
        QCOMPARE(text(partial.text()), u"你"_s);
        QVERIFY(!partial.done());
        QVERIFY(!partial.complete());
        QCOMPARE(text(partial.preview(1)), u"你"_s);
        QVERIFY(partial.preview(2).empty());

        tr::StreamReader blocks;
        blocks.feed(sse("[\"a, b\", \"x\\").toStdString());
        QCOMPARE(blocks.preview(3), std::string("a, b"));
        blocks.feed(sse("n\\u4e00\", \"last").toStdString());
        QCOMPARE(blocks.preview(3), std::string("a, b\nx 一"));
        blocks.feed("data: {\"choices\":[{\"finish_reason\":\"stop\"}]}\n\n");
        QVERIFY(blocks.complete());
        tr::StreamReader truncated;
        truncated.feed("data: {\"choices\":[{\"finish_reason\":\"length\"}]}\n\ndata: [DONE]\n\n");
        QVERIFY(!truncated.complete());
        tr::StreamReader numbered;
        numbered.feed(sse("1、甲\n2) 乙\n3. 未完").toStdString());
        QCOMPARE(numbered.preview(3, true), std::string("甲\n乙"));
        tr::StreamReader misaligned;
        misaligned.feed(sse("1. 甲\n3. 丙\n").toStdString());
        QVERIFY(misaligned.preview(3, true).empty());

        tr::StreamReader failed;
        failed.feed("data: {\"error\":{\"message\":\"context full\"}}\n\n");
        QCOMPARE(failed.error(), std::string("context full"));

        tr::StreamReader plain; // a server that does not stream
        plain.feed(R"({"choices":[{"message":{"content":"x"}}]})");
        QVERIFY(!plain.events());
        QVERIFY(plain.text().empty());
    }

    void localRows()
    {
        QCOMPARE(tr::localModelMessage(R"({"error":{"type":"winshun_local_model","message":"loading"}})"), std::string("loading"));
        QVERIFY(tr::localModelMessage(R"({"error":{"type":"server_error","message":"x"}})").empty());
        QVERIFY(tr::localModelMessage("not json").empty());

        winshun::Item row = tr::localModelRow("还没有模型", true, true);
        QCOMPARE(text(row.title), u"本地模型还不能用：还没有模型"_s);
        QCOMPARE(text(row.open["url"].toString()), u"winshun:settings/plugin/winshun.localmodel"_s);
        QVERIFY(row.valid);
        QCOMPARE(text(tr::localModelRow("x", false, false).open["url"].toString()), u"winshun:settings"_s);

        row = tr::notRunningRow(local(), "127.0.0.1:39281", true, true);
        QCOMPARE(text(row.open["url"].toString()), u"winshun:settings/plugin/winshun.localmodel"_s);
        const auto ollama = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://127.0.0.1:11434/v1"}});
        row = tr::notRunningRow(ollama, "127.0.0.1:11434", false, true);
        QCOMPARE(text(row.title), u"No model server is running here (127.0.0.1:11434)"_s);
        QCOMPARE(text(row.open["url"].toString()), u"winshun:settings"_s);

        row = tr::streamingRow("hello", "", "zh", tr::Waiting::Nothing, true);
        QCOMPARE(text(row.title), u"翻译中…"_s);
        QCOMPARE(text(row.subtitle), u"hello"_s);
        QVERIFY(!row.valid);
        row = tr::streamingRow("hello", "", "zh", tr::Waiting::LocalModel, true);
        QCOMPARE(text(row.subtitle), u"本地模型加载中，第一次要几秒…"_s);
        row = tr::streamingRow("hello", " 你好", "zh", tr::Waiting::Nothing, false);
        QCOMPARE(text(row.title), u"你好"_s);
        QCOMPARE(text(row.subtitle), u"→ Chinese · translating…"_s);
        // A free plan busy with another request: waits, and says so.
        row = tr::streamingRow("hello", "", "zh", tr::Waiting::Busy, true);
        QCOMPARE(text(row.title), u"翻译中…"_s);
        QCOMPARE(text(row.subtitle), u"翻译服务正忙，马上自动再试…"_s);
        QVERIFY(!row.valid);
        row = tr::streamingRow("hello", "你好", "zh", tr::Waiting::Busy, true); // words came after all
        QCOMPARE(text(row.title), u"你好"_s);
        // A model that reasons first (#611): what the wait is for, in place of the text alone.
        row = tr::streamingRow("hello", "", "zh", tr::Waiting::Thinking, true);
        QCOMPARE(text(row.title), u"翻译中…"_s);
        QCOMPARE(text(row.subtitle), u"模型在先思考，译文稍后出来…"_s);
        QVERIFY(!row.valid);
        QCOMPARE(text(tr::streamingRow("hello", "", "zh", tr::Waiting::Thinking, false).subtitle),
            u"The model is thinking first: the translation follows…"_s);
        row = tr::streamingRow("hello", "你", "zh", tr::Waiting::Thinking, true); // the answer began
        QCOMPARE(text(row.title), u"你"_s);
        QCOMPARE(text(row.subtitle), u"→ 中文 · 翻译中…"_s);
    }

    // GitHub #611: a model that reasons takes seconds before the first word
    // of a translation. Each service is asked not to in its own words, and
    // the request is there without them too, for one that refuses it.
    void noThinkingFirst()
    {
        const auto quiet = [](const Json::Object& settings) { return Json(tr::quietThinking(tr::settingsFrom(settings))).dump(); };
        const std::string thinkingOff = R"({"thinking":{"type":"disabled"}})";
        const std::string enableOff = R"({"enable_thinking":false})";
        const auto at = [&](const char* endpoint) { return quiet({{"provider", "openai"}, {"openaiKey", "k"}, {"endpoint", endpoint}}); };
        // The presets.
        QCOMPARE(quiet({{"provider", "zhipu"}, {"zhipuKey", "k"}}), thinkingOff);
        QCOMPARE(quiet({{"provider", "doubao"}, {"doubaoKey", "k"}, {"model", "ep-1"}}), thinkingOff);
        QCOMPARE(quiet({{"provider", "deepseek"}, {"deepseekKey", "k"}}), thinkingOff);
        QCOMPARE(quiet({{"provider", "siliconflow"}, {"siliconflowKey", "k"}, {"model", "Qwen/Qwen3-8B"}}), enableOff);
        // Nothing for a translation model, the services that are no chat, the
        // local models (their own request says it) and Hunyuan's own address.
        for (const Json::Object& none : {Json::Object {{"provider", "siliconflow"}, {"siliconflowKey", "k"}},
                 Json::Object {{"provider", "deepl"}, {"deeplKey", "k"}}, Json::Object {{"provider", "microsoft"}, {"microsoftKey", "k"}},
                 Json::Object {{"provider", "local"}}, Json::Object {{"provider", "hunyuan"}, {"hunyuanKey", "k"}},
                 Json::Object {{"provider", "none"}}})
            QCOMPARE(quiet(none), std::string("{}"));
        // OpenAI-compatible: by the address. OpenAI's own refuses what it does not know.
        QCOMPARE(at(""), std::string("{}"));
        QCOMPARE(at("https://api.openai.com/v1"), std::string("{}"));
        QCOMPARE(at("https://open.bigmodel.cn/api/paas/v4"), thinkingOff);
        QCOMPARE(at("https://ark.cn-beijing.volces.com/api/v3"), thinkingOff);
        QCOMPARE(at("https://API.DeepSeek.com"), thinkingOff);
        QCOMPARE(at("https://api.siliconflow.cn/v1"), enableOff);
        QCOMPARE(at("https://dashscope.aliyuncs.com/compatible-mode/v1"), enableOff);
        QCOMPARE(at("https://openrouter.ai/api/v1"), std::string(R"({"reasoning":{"effort":"none"}})"));
        QCOMPARE(at("https://notopenai.com/v1") == std::string("{}"), false); // a name that only ends alike
        // Anywhere else (a model server of the user's own, a relay): every form in use.
        const std::string all = R"({"chat_template_kwargs":{"enable_thinking":false},"enable_thinking":false,"thinking":{"type":"disabled"}})";
        QCOMPARE(at("http://127.0.0.1:11434/v1"), all);
        QCOMPARE(at("https://llm.example.com:8443/v1"), all);

        // In the request, and the same request without them beside it.
        tr::Settings s = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://192.168.1.5:8000/v1"}, {"model", "qwen3"}});
        tr::Request request = tr::buildRequest(s, "hello", "zh", false, true);
        Json body = parse(request.body);
        QCOMPARE(body["thinking"]["type"].toString(), std::string("disabled"));
        QCOMPARE(body["enable_thinking"].isBool() && !body["enable_thinking"].toBool(), true);
        QCOMPARE(body["chat_template_kwargs"]["enable_thinking"].isBool(), true);
        const Json plain = parse(request.plainBody);
        QVERIFY(plain.isObject());
        for (const char* field : {"thinking", "enable_thinking", "chat_template_kwargs"})
            QVERIFY2(!plain.toObject().contains(field), field);
        QCOMPARE(plain["model"].toString(), std::string("qwen3"));
        QVERIFY(plain["stream"].toBool());
        QCOMPARE(plain["messages"].dump(), body["messages"].dump());
        QVERIFY(!plain.toObject().contains("max_tokens")); // a limit would cut a model that thinks all the same short of its answer
        // The dictionary is asked the same way.
        QVERIFY(parse(tr::buildRequest(s, "hello", "zh", true).body).toObject().contains("thinking"));
        // Nothing added: no second body.
        QVERIFY(tr::buildRequest(openai(), "hello", "zh").plainBody.empty());
        QVERIFY(tr::buildRequest(local(), "hello", "zh").plainBody.empty());
        QVERIFY(tr::buildRequest(deepl("k"), "hello", "zh").plainBody.empty());

        // 额外请求参数: the user's own fields, in both bodies, over what is there.
        s = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://192.168.1.5:8000/v1"},
            {"extraBody", R"({"max_tokens":2000,"temperature":0.3,"messages":[],"stream":false})"}});
        request = tr::buildRequest(s, "hello", "zh", false, true);
        body = parse(request.body);
        QCOMPARE(body["max_tokens"].toInt(), 2000LL);
        QCOMPARE(body["temperature"].toNumber(-1), 0.3);
        QCOMPARE(body["messages"].toArray().size(), std::size_t(2)); // what is asked stays the plugin's
        QVERIFY(body["stream"].toBool()); // and how the answer is read
        QVERIFY(body.toObject().contains("thinking"));
        QCOMPARE(parse(request.plainBody)["max_tokens"].toInt(), 2000LL);
        // Theirs decide about thinking: none of the plugin's own, no second body.
        for (const char* own : {R"({"thinking":{"type":"enabled"}})", R"({"enable_thinking":true})", R"({"reasoning_effort":"low"})",
                 R"({"reasoning":{"effort":"high"}})", R"({"chat_template_kwargs":{"enable_thinking":true}})", R"({"think":true})"}) {
            s = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://192.168.1.5:8000/v1"}, {"extraBody", own}});
            request = tr::buildRequest(s, "hello", "zh");
            QVERIFY2(request.plainBody.empty(), own);
            body = parse(request.body);
            const Json given = parse(own);
            QCOMPARE(body.toObject().size(), std::size_t(3) + given.toObject().size()); // model, temperature, messages, and theirs
            for (const auto& [name, value] : given.toObject())
                QCOMPARE(body[name].dump(), value.dump());
        }
        // Text that is no JSON object adds nothing and breaks nothing.
        for (const char* broken : {"max_tokens=2000", "[1,2]", "\"x\"", "{"}) {
            s = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "http://192.168.1.5:8000/v1"}, {"extraBody", broken}});
            body = parse(tr::buildRequest(s, "hello", "zh").body);
            QVERIFY2(body.isObject() && body.toObject().contains("thinking") && !body.toObject().contains("max_tokens"), broken);
        }
        // Only OpenAI-compatible reads the box (showWhen in plugin.json): left from it, it is not another service's.
        QVERIFY(tr::settingsFrom(Json::Object {{"provider", "zhipu"}, {"zhipuKey", "k"}, {"extraBody", R"({"x":1})"}}).extra.empty());

        // 翻译风格 (plugin library #76): the user's requirements join the plugin's own instruction, in the system message;
        // the format asked for stays (several lines: still a JSON array), the dictionary and the text itself are left alone.
        {
            const std::string style = "口语化，专业术语保持原文";
            for (const char* provider : {"zhipu", "openai", "deepseek", "doubao", "hunyuan"}) {
                const tr::Settings styled = tr::settingsFrom(Json::Object {{"provider", provider}, {"zhipuKey", "k"}, {"model", "m"}, {"style", style}});
                QCOMPARE(styled.style, style);
                const Json one = parse(tr::buildRequest(styled, "hello", "zh").body);
                const std::string system = one["messages"].toArray()[0]["content"].toString();
                QVERIFY2(system.find("Translate the following text into") != std::string::npos, provider);
                QVERIFY2(system.ends_with(style), provider);
                QCOMPARE(one["messages"].toArray()[1]["content"].toString(), std::string("hello")); // the text is not touched
                const Json several = parse(tr::buildRequest(styled, "one\ntwo", "zh").body);
                const std::string multi = several["messages"].toArray()[0]["content"].toString();
                QVERIFY2(multi.find("JSON array of 2 strings") != std::string::npos && multi.ends_with(style), provider);
                // The dictionary is not a translation.
                QVERIFY2(parse(tr::buildRequest(styled, "hello", "zh", true).body)["messages"].toArray()[0]["content"].toString().find(style) == std::string::npos, provider);
            }
            // Without one the request is what it was.
            const tr::Settings none = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"model", "m"}});
            QVERIFY(none.style.empty());
            QVERIFY(parse(tr::buildRequest(none, "hello", "zh").body)["messages"].toArray()[0]["content"].toString().ends_with("no explanations."));
            // The cards that have no such box do not read it: a service left from another one is not this one's.
            QVERIFY(tr::settingsFrom(Json::Object {{"provider", "siliconflow"}, {"siliconflowKey", "k"}, {"style", style}}).style.empty());
            QVERIFY(tr::settingsFrom(Json::Object {{"provider", "deepl"}, {"deeplKey", "k"}, {"style", style}}).style.empty());
            QVERIFY(tr::settingsFrom(Json::Object {{"provider", "local"}, {"style", style}}).style.empty());
            // A translation model asked in its own words: its request does not carry it.
            const tr::Settings hy = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"model", "tencent/Hunyuan-MT-7B"}, {"style", style}});
            QVERIFY(tr::translationModel(hy));
            QVERIFY(tr::buildRequest(hy, "hello", "zh").body.find(style) == std::string::npos);
            // A note, not a document: cut at the limit, never in the middle of a character.
            std::string long_;
            while (long_.size() < tr::kStyleLimit + 10)
                long_ += "译";
            const tr::Settings cut = tr::settingsFrom(Json::Object {{"provider", "openai"}, {"style", long_}});
            QVERIFY(cut.style.size() <= tr::kStyleLimit && cut.style.size() > tr::kStyleLimit - 3);
            QCOMPARE(cut.style.size() % 3, std::size_t(0)); // whole 译 only
        }

        QVERIFY(tr::refusedRequest(400) && tr::refusedRequest(422));
        QVERIFY(!tr::refusedRequest(401) && !tr::refusedRequest(404) && !tr::refusedRequest(429) && !tr::refusedRequest(500));

        // What a model reasons is not the answer; that it does is known until the answer begins.
        tr::StreamReader reader;
        reader.feed(R"(data: {"choices":[{"delta":{"role":"assistant","content":""}}]})" "\n\n");
        QVERIFY(!reader.thinking());
        reader.feed(R"(data: {"choices":[{"delta":{"reasoning_content":"The user wants","content":""}}]})" "\n\n");
        QVERIFY(reader.thinking());
        QVERIFY(reader.text().empty());
        reader.feed(R"(data: {"choices":[{"delta":{"reasoning_content":null,"content":"你好"}}]})" "\n\n");
        QVERIFY(!reader.thinking());
        QCOMPARE(text(reader.text()), u"你好"_s);
        tr::StreamReader other; // OpenRouter, Ollama, vLLM: "reasoning"
        other.feed(R"(data: {"choices":[{"delta":{"reasoning":"hmm"}}]})" "\n\n");
        QVERIFY(other.thinking());
    }

    // A streamed answer: each piece as it comes, and the whole in the body.
    void httpStreamsAndSaysWhatIsNotRunning()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, sent = false]() mutable {
                socket->readAll();
                if (std::exchange(sent, true))
                    return;
                socket->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + chunk(sse("a")));
                QTimer::singleShot(300, socket, [socket] { socket->write(chunk(sse("b")) + "0\r\n\r\n"); });
            });
        });
        const std::string url = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1/chat/completions";
        std::vector<std::string> pieces;
        std::mutex mutex;
        auto result = std::async(std::launch::async, [&] {
            return tr::post(url, "{}", {}, 3000, nullptr, {}, [&](std::string_view piece) {
                const std::lock_guard lock(mutex);
                pieces.emplace_back(piece);
            });
        });
        QVERIFY(QTest::qWaitFor([&] { return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 3000));
        const tr::Response response = result.get();
        QCOMPARE(response.error, DWORD(0));
        QCOMPARE(response.host, "127.0.0.1:" + std::to_string(server.serverPort()));
        QVERIFY(pieces.size() >= 2);
        std::string joined;
        for (const std::string& piece : pieces)
            joined += piece;
        QCOMPARE(joined, response.body);
        tr::StreamReader reader;
        reader.feed(response.body);
        QCOMPARE(reader.text(), std::string("ab"));

        quint16 closed = 0; // a port nothing listens at (WinHTTP keeps the one above open)
        {
            QTcpServer probe;
            QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
            closed = probe.serverPort();
        }
        const tr::Response refused = tr::post("http://127.0.0.1:" + std::to_string(closed) + "/v1/chat/completions", "{}", {}, 8000);
        QVERIFY2(tr::notConnected(refused), qPrintable(QString::number(refused.error)));
        QCOMPARE(text(tr::networkError(refused, true)), text("本机的 " + refused.host + " 没有程序在回答"));
    }

    void providerPresetsAndMicrosoftRequest()
    {
        auto s = tr::settingsFrom(Json::Object {{"provider", "deepseek"}, {"apiKey", "fixture"}});
        QCOMPARE(s.endpoint, std::string("https://api.deepseek.com"));
        QCOMPARE(s.model, std::string("deepseek-flash"));
        s = tr::settingsFrom(Json::Object {{"provider", "doubao"}, {"model", "ep-fixture"}});
        QCOMPARE(s.endpoint, std::string("https://ark.cn-beijing.volces.com/api/v3"));
        QCOMPARE(s.model, std::string("ep-fixture"));
        s = tr::settingsFrom(Json::Object {{"provider", "hunyuan"}});
        QCOMPARE(s.endpoint, std::string("https://api.hunyuan.cloud.tencent.com/v1"));
        QCOMPARE(s.model, std::string("hunyuan-turbos-latest"));

        s = tr::settingsFrom(Json::Object {{"provider", "microsoft"}, {"apiKey", "fixture"}, {"region", "eastasia"}});
        const auto request = tr::buildRequest(s, "hello", "zh");
        QCOMPARE(request.url, std::string("https://api.cognitive.microsofttranslator.com/translate?api-version=3.0&to=zh-Hans"));
        QCOMPARE(request.headers.at("Ocp-Apim-Subscription-Key"), std::string("fixture"));
        QCOMPARE(request.headers.at("Ocp-Apim-Subscription-Region"), std::string("eastasia"));
        QCOMPARE(parse(request.body).toArray()[0]["Text"].toString(), std::string("hello"));
        const auto answer = tr::parseAnswer(s, R"([{"detectedLanguage":{"language":"en"},"translations":[{"text":"你好","to":"zh-Hans"}]}])", true);
        QVERIFY(answer.ok);
        QCOMPARE(answer.text, std::string("你好"));
        QVERIFY(!tr::parseAnswer(s, "[]", true).ok);
    }

    void dictionaryRequestAndRows()
    {
        const auto request = tr::buildRequest(openai(), "hello", "zh", true);
        QVERIFY(parse(request.body)["messages"].toArray()[0]["content"].toString().find("bilingual dictionary") != std::string::npos);
        const std::string body = R"({"term":"hello","phonetic":"/həˈləʊ/","definitions":[{"partOfSpeech":"interjection","meaning":"你好"}],"examples":[{"text":"Hello, world!","translation":"你好，世界！"}]})";
        const auto rows = tr::dictionaryRows("hello", "```json\n" + body + "\n```", true);
        QVERIFY2(rows.size() == 3, rows.front().title.c_str());
        QCOMPARE(rows[0].id, std::string("word"));
        QCOMPARE(rows[0].copy, std::string("hello"));
        QCOMPARE(rows[1].title, std::string("你好"));
        QCOMPARE(rows[2].copy, std::string("Hello, world!"));
        QVERIFY(!tr::dictionaryRows("unknown", "{\"definitions\":[]}", false)[0].valid);
        QVERIFY(!tr::dictionaryRows("unknown", "not json", false)[0].valid);
        QVERIFY(!tr::dictionaryRows("unknown", "{\"definitions\":[{}]}", false)[0].valid);
    }

    void offlineDictionariesImportAndLookup()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        const auto write = [](const QString& path, const QByteArray& contents) {
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return false;
            return file.write(contents) == contents.size();
        };
        const auto csv = data.filePath(u"fixture.csv"_s);
        QVERIFY(write(csv, R"csv(word,phonetic,definition,translation,pos
hello,/həˈləʊ/,a greeting,"n. 话\nv. 说话\nn. 消息\ninterj. 怎么，多么",interjection
who,hu:,person,"pron. 谁",pronoun
WHO,/whoʊ/,organization,"n. 世界卫生组织",noun
bank,[bæŋk],"n. a financial institution\nn. land beside a river","n. 银行\n[计] 数据库\n[地理] 河岸",n:100
)csv"));
        std::string error;
        std::atomic_bool canceled = false;
        QVERIFY2(wsplugin::dict::importFile(wsplugin::dict::Book::English, std::filesystem::path(csv.toStdWString()), data.path().toStdString(), canceled, error), error.c_str());
        QVERIFY(wsplugin::dict::ready(data.path().toStdString(), wsplugin::dict::Book::English));
        winshun::Query query;
        query.text = "hello";
        auto rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QCOMPARE(rows.size(), std::size_t(7));
        QCOMPARE(rows[0].title, std::string("hello  /həˈləʊ/"));
        QCOMPARE(rows[0].subtitle, std::string());
        QCOMPARE(rows[1].title, std::string("ECDICT · 英汉 · MIT"));
        QVERIFY(rows[2].title.find("【n.】 话；消息") != std::string::npos);
        QVERIFY(rows[2].partOfSpeech.empty());
        QCOMPARE(rows[3].title, std::string("【v.】 说话"));
        QVERIFY(rows[3].partOfSpeech.empty());
        QCOMPARE(rows[4].title, std::string("【int.】 怎么，多么"));
        QVERIFY(rows[4].partOfSpeech.empty());
        QCOMPARE(rows[5].title, std::string("ECDICT · 英英 · MIT"));
        QCOMPARE(rows[6].title, std::string("[int.] a greeting"));
        QVERIFY(rows[6].partOfSpeech.empty());

        query.text = "who";
        rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QCOMPARE(rows.size(), std::size_t(5));
        QCOMPARE(rows[0].title, std::string("who  /hu:/"));
        QCOMPARE(rows[2].title, std::string("【pron.】 谁"));
        QVERIFY(rows[2].partOfSpeech.empty());

        query.text = "WHO";
        rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QCOMPARE(rows[0].title, std::string("WHO  /whoʊ/"));
        QCOMPARE(rows[0].presentation, std::string("word")); // what the gestures' bubble takes (GitHub #731)
        QCOMPARE(rows[2].presentation, std::string("definition"));
        QCOMPARE(rows[2].title, std::string("【n.】 世界卫生组织"));

        query.text = "Who";
        rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QCOMPARE(rows.size(), std::size_t(5));
        QCOMPARE(rows[0].title, std::string("who  /hu:/"));
        QCOMPARE(rows[2].title, std::string("【pron.】 谁"));

        query.text = "bank";
        rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QCOMPARE(rows[0].title, std::string("bank  [bæŋk]"));
        QVERIFY(rows[2].title.starts_with("【n.】 "));
        QVERIFY(rows[2].partOfSpeech.empty());
        QCOMPARE(rows[2].subtitle, std::string("[计] · [地理]"));
        QCOMPARE(rows.back().title, std::string("[n.] land beside a river"));
        QCOMPARE(rows.back().presentation, std::string("definition"));

        const auto json = data.filePath(u"fixture.json"_s);
        const QByteArray jmdict = R"json({"version":"test","languages":["eng"],"dictDate":"test","commonOnly":false,"dictRevisions":[],"tags":{"n":"noun (common)","v1":"Ichidan verb"},"words":[{"id":"1","kanji":[{"common":true,"text":"猫","tags":[]}],"kana":[{"common":true,"text":"ねこ","tags":[],"appliesToKanji":["*"]}],"sense":[{"partOfSpeech":["n"],"appliesToKanji":["*"],"appliesToKana":["*"],"related":[],"antonym":[],"field":[],"dialect":[],"misc":[],"info":[],"languageSource":[],"gloss":[{"lang":"eng","gender":null,"type":null,"text":"cat"}]}]}]})json";
        QVERIFY(write(json, jmdict));
        error.clear();
        QVERIFY2(wsplugin::dict::importFile(wsplugin::dict::Book::Japanese, std::filesystem::path(json.toStdWString()), data.path().toStdString(), canceled, error), error.c_str());
        QVERIFY(wsplugin::dict::ready(data.path().toStdString(), wsplugin::dict::Book::Japanese));
        query.text = "猫";
        rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QCOMPARE(rows.size(), std::size_t(3)); // and the Chinese dictionary offered under it
        QCOMPARE(rows[2].id, std::string("download"));
        QCOMPARE(rows[0].subtitle, std::string("JMdict · EDRDG"));
        QVERIFY(rows[1].title.find("cat") != std::string::npos);
        QVERIFY(rows[1].subtitle.find("ねこ") != std::string::npos);
        QCOMPARE(rows[1].partOfSpeech, std::string("n."));
        QVERIFY(wsplugin::dict::japaneseQuery("ねこ"));
        QVERIFY(!wsplugin::dict::japaneseQuery("猫"));
        QVERIFY(!wsplugin::dict::japaneseQuery("hello"));

        const auto broken = data.filePath(u"broken.csv"_s);
        QVERIFY(write(broken, "word,translation\nhello,broken\n"));
        error.clear();
        QVERIFY(!wsplugin::dict::importFile(wsplugin::dict::Book::English, std::filesystem::path(broken.toStdWString()), data.path().toStdString(), canceled, error));
        QVERIFY(!error.empty());
        QVERIFY(wsplugin::dict::ready(data.path().toStdString(), wsplugin::dict::Book::English));
        query.text = "hello";
        rows = wsplugin::dict::lookup(query, data.path().toStdString(), true);
        QVERIFY(rows[2].title.find("话；消息") != std::string::npos);
    }

    // CC-CEDICT writes tones as numbers and ü as "u:".
    void pinyinGetsToneMarks_data()
    {
        QTest::addColumn<QString>("numbered");
        QTest::addColumn<QString>("marked");
        const std::pair<const char*, const char*> rows[] {{"yin2 hang2", "yín háng"}, {"Ping2 guo3", "Píng guǒ"},
            {"lu:4", "lǜ"}, {"nu:3 er2", "nǚ ér"}, {"liu2 gui4", "liú guì"}, {"xue2 xi2", "xué xí"}, {"dou1", "dōu"},
            {"zher4 r5", "zhèr r"}, {"ma5", "ma"}, {"T xu4", "T xù"}, {"Ou1 zhou1", "Ōu zhōu"}};
        for (const auto& [numbered, marked] : rows)
            QTest::newRow(numbered) << QString::fromUtf8(numbered) << QString::fromUtf8(marked);
    }

    void pinyinGetsToneMarks()
    {
        QFETCH(QString, numbered);
        QFETCH(QString, marked);
        QCOMPARE(QString::fromStdString(wsplugin::dict::pinyin(numbered.toStdString())), marked);
    }

    void chineseDictionaryImportsAndLooksUp()
    {
        using wsplugin::dict::Book;
        QTemporaryDir data;
        QVERIFY(data.isValid());
        const auto write = [](const QString& path, const QByteArray& contents) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
        };
        const std::string root = data.path().toStdString();
        winshun::Query query;
        query.text = "银行";
        auto rows = wsplugin::dict::lookup(query, root, true);
        QCOMPARE(rows.size(), std::size_t(1)); // not installed: offered
        QCOMPARE(rows[0].id, std::string("download"));
        QCOMPARE(rows[0].data["book"].toString(), std::string("zh"));

        const auto u8 = data.filePath(u"cedict_ts.u8"_s);
        QVERIFY(write(u8, "# CC-CEDICT\r\n#! entries=8\r\n"
                          "銀行 银行 [yin2 hang2] /bank/CL:家[jia1],個|个[ge4]/\r\n"
                          "行 行 [hang2] /row/line/\r\n"
                          "行 行 [xing2] /to walk/to go/capable; see 行走[xing2 zou3]/\r\n"
                          "行 行 [Xing2] /surname Xing/\r\n"
                          "蘋果 苹果 [Ping2 guo3] /Apple (American tech company)/\r\n"
                          "蘋果 苹果 [ping2 guo3] /apple/CL:個|个[ge4]/\r\n"
                          "傘 伞 [san3] /umbrella; e.g. 打傘|打伞[da3 san3] \"to hold an umbrella\"/\r\n"
                          "貓 猫 [mao1] /cat/\r\n"
                          "了解 了解 [liao3 jie3] /to understand/\r\n"
                          "瞭解 了解 [liao3 jie3] /variant of 了解|了解[liao3 jie3]/\r\n"
                          "裏 里 [li3] /variant of 裡|里[li3]/\r\n"));
        std::string error;
        std::atomic_bool canceled = false;
        QVERIFY2(wsplugin::dict::importFile(Book::Chinese, std::filesystem::path(u8.toStdWString()), root, canceled, error), error.c_str());
        QVERIFY(wsplugin::dict::ready(root, Book::Chinese));

        const auto titles = [&](const char* word, bool chinese = true) {
            query.text = word;
            rows = wsplugin::dict::lookup(query, root, chinese);
            QStringList all;
            for (const auto& row : rows)
                all.append((row.partOfSpeech.empty() ? QString() : u'[' + QString::fromStdString(row.partOfSpeech) + u"] "_s)
                    + QString::fromStdString(row.title));
            return all;
        };
        QCOMPARE(titles("银行"), (QStringList {u"银行  yín háng"_s, u"bank"_s, u"[量词] 家 jiā、个 gè"_s}));
        QCOMPARE(rows[0].subtitle, std::string("CC-CEDICT · CC BY-SA 4.0 · 繁 銀行"));
        QCOMPARE(rows[0].copy, std::string("银行"));
        QCOMPARE(titles("銀行", false), (QStringList {u"銀行  yín háng"_s, u"bank"_s, u"[CL] 家 jiā, 个 gè"_s}));
        QCOMPARE(rows[0].subtitle, std::string("CC-CEDICT · CC BY-SA 4.0 · Simplified 银行"));
        // Read two ways, a section each: the reading with more to it first (the
        // file's order puts rare ones ahead), a surname's after the words.
        QCOMPARE(titles("行"), (QStringList {u"行"_s, u"xíng"_s, u"to walk; to go; capable; see 行走 (xíng zǒu)"_s,
            u"háng"_s, u"row; line"_s, u"Xíng"_s, u"surname Xing"_s}));
        QCOMPARE(rows[1].presentation, std::string("heading"));
        // What the gestures' bubble takes from these rows (GitHub #731, ws::plugin::dictionaryLines): a word first,
        // a reading's heading told by its id, the meanings as definitions.
        QCOMPARE(rows[0].presentation, std::string("word"));
        QVERIFY(rows[1].id.starts_with("reading"));
        QCOMPARE(rows[2].presentation, std::string("definition"));
        QCOMPARE(titles("苹果"), (QStringList {u"苹果"_s, u"píng guǒ"_s, u"apple"_s, u"[量词] 个 gè"_s,
            u"Píng guǒ"_s, u"Apple (American tech company)"_s}));
        QCOMPARE(titles("伞").value(1), u"umbrella; e.g. 打伞 (dǎ sǎn) \"to hold an umbrella\""_s);
        // A traditional form's "variant of" itself says nothing beside the
        // word's own senses; alone, it is all there is.
        QCOMPARE(titles("了解"), (QStringList {u"了解  liǎo jiě"_s, u"to understand"_s}));
        QCOMPARE(titles("里"), (QStringList {u"里  lǐ"_s, u"variant of 里 (lǐ)"_s}));
        QCOMPARE(titles("没有这个词"), (QStringList {u"词库中没有这个词"_s}));

        // A Japanese word too: the Chinese first, the Japanese under it.
        const auto json = data.filePath(u"fixture.json"_s);
        QVERIFY(write(json, R"json({"tags":{"n":"noun (common)"},"words":[{"id":"1","kanji":[{"text":"猫"}],"kana":[{"text":"ねこ","appliesToKanji":["*"]}],"sense":[{"partOfSpeech":["n"],"appliesToKanji":["*"],"appliesToKana":["*"],"field":[],"dialect":[],"misc":[],"info":[],"gloss":[{"lang":"eng","text":"cat (ja)"}]}]}]})json"));
        QVERIFY2(wsplugin::dict::importFile(Book::Japanese, std::filesystem::path(json.toStdWString()), root, canceled, error), error.c_str());
        QCOMPARE(titles("猫"), (QStringList {u"猫  māo"_s, u"cat"_s, u"JMdict · 日语 · EDRDG"_s, u"[n.] cat (ja)"_s}));
    }

    // Before the Chinese dictionary is installed, a word Japanese has too is
    // shown, and the Chinese one is offered under it.
    void aJapaneseWordStillShowsWithoutTheChineseDictionary()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        const std::string root = data.path().toStdString();
        QFile json(data.filePath(u"fixture.json"_s));
        QVERIFY(json.open(QIODevice::WriteOnly));
        json.write(R"json({"tags":{},"words":[{"id":"1","kanji":[{"text":"猫"}],"kana":[{"text":"ねこ","appliesToKanji":["*"]}],"sense":[{"partOfSpeech":["n"],"appliesToKanji":["*"],"appliesToKana":["*"],"field":[],"dialect":[],"misc":[],"info":[],"gloss":[{"lang":"eng","text":"cat"}]}]}]})json");
        json.close();
        std::string error;
        std::atomic_bool canceled = false;
        QVERIFY2(wsplugin::dict::importFile(wsplugin::dict::Book::Japanese, std::filesystem::path(json.fileName().toStdWString()), root, canceled, error), error.c_str());
        winshun::Query query;
        query.text = "猫";
        const auto rows = wsplugin::dict::lookup(query, root, true);
        QCOMPARE(rows.size(), std::size_t(3));
        QCOMPARE(rows[0].subtitle, std::string("JMdict · EDRDG"));
        QCOMPARE(rows[2].id, std::string("download"));
        QCOMPARE(rows[2].data["book"].toString(), std::string("zh"));
    }

    void onlineDictionaryParsesDefinitionsAndProvenance()
    {
        winshun::Query query;
        query.text = "hello world";
        QCOMPARE(wsplugin::dict::onlineTerm(query), std::string("hello world"));

        const std::string body = R"json([{"word":"hello","phonetics":[{"text":"/hello/"}],"origin":"From Middle English.","license":{"name":"CC BY-SA 3.0","url":"https://creativecommons.org/licenses/by-sa/3.0"},"sourceUrls":["https://en.wiktionary.org/wiki/hello"],"meanings":[{"partOfSpeech":"noun","definitions":[{"definition":"A greeting.","example":"Hello, world!"}]}]}])json";
        const auto rows = wsplugin::dict::parseOnlineResponse(body, "hello", true);
        QCOMPARE(rows.size(), std::size_t(5));
        QCOMPARE(rows[0].title, std::string("hello  /hello/"));
        QCOMPARE(rows[0].subtitle, std::string());
        QVERIFY(rows[1].title.find("CC BY-SA 3.0") != std::string::npos);
        QVERIFY(rows[1].subtitle.find("CC BY-SA 3.0") != std::string::npos);
        QCOMPARE(rows[1].preview, std::string("https://en.wiktionary.org/wiki/hello"));
        QCOMPARE(rows[1].open["url"].toString(), std::string("https://en.wiktionary.org/wiki/hello"));
        QCOMPARE(rows[2].title, std::string("词源：From Middle English."));
        QCOMPARE(rows[3].title, std::string("[n.] A greeting."));
        QVERIFY(rows[3].partOfSpeech.empty());
        QCOMPARE(rows[4].title, std::string("Hello, world!"));
        QCOMPARE(rows[4].partOfSpeech, std::string("例句"));
        const auto combined = wsplugin::dict::withOnline({winshun::Item("local", "Local definition")}, rows, 2);
        QCOMPARE(combined.size(), std::size_t(4));
        QCOMPARE(combined[1].title, std::string("Free Dictionary API · Wiktionary · CC BY-SA 3.0"));
        const auto englishRows = wsplugin::dict::parseOnlineResponse(body, "hello", false);
        QCOMPARE(englishRows[2].title, std::string("Origin: From Middle English."));
        QCOMPARE(englishRows[3].title, std::string("[n.] A greeting."));
        QVERIFY(!wsplugin::dict::parseOnlineResponse("not json", "hello", false)[0].valid);
    }

    void httpCancellationDoesNotWaitForOldRequests()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        std::atomic_bool canceled = false;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                socket->readAll();
                canceled = true;
            });
        });
        const std::string url = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/translate";
        QElapsedTimer elapsed;
        elapsed.start();
        auto result = std::async(std::launch::async, [&] { return tr::post(url, "{}", {}, 9000, &canceled); });
        QVERIFY(QTest::qWaitFor([&] { return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 1500));
        QCOMPARE(result.get().error, DWORD(ERROR_CANCELLED));
        QVERIFY(elapsed.elapsed() < 1000);
    }

    void httpTimeoutAndRecovery()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        int mode = 0;
        QByteArray received;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input, sent = false]() mutable {
                    input->append(socket->readAll());
                    const qsizetype end = input->indexOf("\r\n\r\n");
                    if (sent || end < 0 || input->size() < end + 6)
                        return;
                    sent = true;
                    received = *input;
                    if (mode == 0) {
                        // No response headers: cancellation must not wait for the server.
                        QTimer::singleShot(900, socket, [socket] { socket->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}"); });
                    } else if (mode == 1) {
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\nabc");
                        QTimer::singleShot(900, socket, [socket] { socket->write("defgh"); });
                    } else
                        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}");
                });
            }
        });
        const std::string url = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/translate?key=kept";
        for (int pass = 0; pass < 9; ++pass) {
            mode = pass % 3;
            QElapsedTimer elapsed;
            elapsed.start();
            auto result = std::async(std::launch::async, [&] { return tr::post(url, "{}", {}, mode == 2 ? 2000 : 120,
                nullptr, {{"X-Test-Region", "eastasia"}}); });
            QVERIFY(QTest::qWaitFor([&] { return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 3000));
            const tr::Response response = result.get();
            QCOMPARE(response.error, mode == 2 ? DWORD(0) : DWORD(ERROR_WINHTTP_TIMEOUT));
            QVERIFY2(elapsed.elapsed() < 1200, qPrintable(QString::number(elapsed.elapsed())));
            if (mode == 2) {
                QCOMPARE(response.status, DWORD(200));
                QCOMPARE(response.body, std::string("{}"));
            }
            QVERIFY(received.startsWith("POST /translate?key=kept HTTP/1.1\r\n"));
            QVERIFY(received.contains("X-Test-Region: eastasia\r\n"));
        }
    }

    // Which 429 passes with time (too many at once, too often, overloaded)
    // and which says the quota or the balance is gone.
    void busyAnswers()
    {
        const auto answer = [](DWORD status, const char* body) {
            tr::Response r;
            r.status = status;
            r.body = body;
            return r;
        };
        QVERIFY(tr::busyAnswer(answer(429, R"({"error":{"code":"1302","message":"Rate limit reached for requests"}})")));
        QVERIFY(tr::busyAnswer(answer(429, R"({"error":{"code":"1305","message":"overloaded"}})")));
        QVERIFY(tr::busyAnswer(answer(429, R"({"error":{"code":"rate_limit_exceeded","type":"requests"}})")));
        QVERIFY(tr::busyAnswer(answer(429, "Too Many Requests")));
        QVERIFY(!tr::busyAnswer(answer(429, R"({"error":{"code":"1113","message":"no balance"}})")));
        QVERIFY(!tr::busyAnswer(answer(429, R"({"error":{"code":1304,"message":"calls used up for today"}})")));
        QVERIFY(!tr::busyAnswer(answer(429, R"({"error":{"code":"1308","message":"limit reached until a reset"}})")));
        QVERIFY(!tr::busyAnswer(answer(429, R"({"error":{"message":"You exceeded your current quota","type":"insufficient_quota","code":"insufficient_quota"}})")));
        QVERIFY(!tr::busyAnswer(answer(200, "{}")));
        QVERIFY(!tr::busyAnswer(answer(503, "{}")));
        tr::Response failed = answer(429, "");
        failed.error = ERROR_WINHTTP_TIMEOUT;
        QVERIFY(!tr::busyAnswer(failed));
    }

    // A free plan takes one request at a time (Zhipu's 1302): the one just
    // dropped for newer words still counts until its model is done, so a busy
    // 429 is asked again after a pause until it is free, a few times while the
    // budget leaves room; a 429 that says the quota is gone is the answer at
    // once, and a pause is cut short when the words change again.
    void httpAsksAgainAfter429()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        int requests = 0;
        int busy = 1; // how many requests get 429 first
        QByteArray refusal = R"({"error":{"code":"1302","message":"too many at once"}})";
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input]() {
                    input->append(socket->readAll());
                    if (!input->contains("\r\n\r\n") || !input->endsWith('}'))
                        return;
                    input->clear();
                    const bool refused = ++requests <= busy;
                    const QByteArray body = refused ? refusal : QByteArray(R"({"ok":1})");
                    socket->write((refused ? QByteArray("HTTP/1.1 429 Too Many Requests") : QByteArray("HTTP/1.1 200 OK"))
                        + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                });
            }
        });
        const std::string url = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1/chat/completions";
        int retries = 0; // onRetry: before each pause
        const auto ask = [&](int budgetMs, const std::atomic_bool* canceled = nullptr) {
            auto result = std::async(std::launch::async, [&, budgetMs, canceled] {
                return tr::postRetrying(url, "{}", {}, budgetMs, canceled, {}, {}, 300, [&] { ++retries; });
            });
            if (!QTest::qWaitFor([&] { return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 8000))
                return tr::Response {};
            return result.get();
        };
        tr::Response r = ask(5000);
        QCOMPARE(r.status, DWORD(200)); // asked again, and answered
        QCOMPARE(requests, 2);
        QCOMPARE(retries, 1);

        requests = 0;
        busy = 5;
        r = ask(5000);
        QCOMPARE(r.status, DWORD(200)); // asked until free
        QCOMPARE(requests, 6);

        requests = 0;
        busy = 1000;
        r = ask(8000);
        QCOMPARE(r.status, DWORD(429)); // a few times, then the answer it is
        QCOMPARE(requests, 1 + tr::kBusyRetries);

        requests = 0;
        r = ask(1500); // no time for an answer after the pause: not asked again
        QCOMPARE(r.status, DWORD(429));
        QCOMPARE(requests, 1);

        requests = 0;
        std::atomic_bool canceled = false;
        QTimer::singleShot(100, &server, [&] { canceled = true; }); // during the pause
        r = ask(5000, &canceled);
        QCOMPARE(r.status, DWORD(429));
        QCOMPARE(requests, 1);

        requests = 0;
        refusal = R"({"error":{"code":"1113","message":"no balance"}})"; // waiting mends nothing
        r = ask(5000);
        QCOMPARE(r.status, DWORD(429));
        QCOMPARE(requests, 1);
    }

    void httpBodyLimit()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, sent = false]() mutable {
                socket->readAll();
                if (std::exchange(sent, true))
                    return;
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: 9437184\r\n\r\n");
                socket->write(QByteArray(9 << 20, 'x'));
            });
        });
        const std::string url = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/translate";
        auto result = std::async(std::launch::async, [&] { return tr::post(url, "{}", {}, 3000); });
        QVERIFY(QTest::qWaitFor([&] { return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 5000));
        const tr::Response response = result.get();
        QCOMPARE(response.error, DWORD(ERROR_FILE_TOO_LARGE));
        QVERIFY(response.body.size() <= (8u << 20));
    }

    void japaneseArchiveIsReadWhateverTheFileIsCalled()
    {
        // The real release holds jmdict-eng-3.6.2.json although its URL carries
        // 3.6.2+20261208010459: the file is taken by its type, not its name.
        QTemporaryDir data;
        QVERIFY(data.isValid());
        const std::string payload = R"({"words":[]})";
        const auto zipOf = [](const char* name, const std::string& body) {
            mz_zip_archive writer {};
            QByteArray bytes;
            if (!mz_zip_writer_init_heap(&writer, 0, 0))
                return bytes;
            void* buffer = nullptr;
            size_t size = 0;
            if (mz_zip_writer_add_mem(&writer, name, body.data(), body.size(), MZ_BEST_SPEED)
                && mz_zip_writer_finalize_heap_archive(&writer, &buffer, &size))
                bytes = QByteArray(static_cast<const char*>(buffer), static_cast<qsizetype>(size));
            mz_free(buffer);
            mz_zip_writer_end(&writer);
            return bytes;
        };
        const auto place = [&](const QByteArray& bytes) {
            QFile file(data.filePath(u"jmdict.zip"_s));
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
        };
        const auto archive = std::filesystem::path(data.filePath(u"jmdict.zip"_s).toStdWString());
        const auto json = std::filesystem::path(data.filePath(u"jmdict.json"_s).toStdWString());
        std::atomic_bool canceled = false;
        for (const char* name : {"jmdict-eng-3.6.2.json", "jmdict-eng-3.6.2+20261208010459.json", "nested/data.json"}) {
            QVERIFY2(place(zipOf(name, payload)), name);
            std::string error;
            QVERIFY2(wsplugin::dict::extractFile(archive, ".json", json, canceled, error), name);
            QFile extracted(data.filePath(u"jmdict.json"_s));
            QVERIFY(extracted.open(QIODevice::ReadOnly));
            QCOMPARE(extracted.readAll().toStdString(), payload);
        }
        QVERIFY(place(zipOf("notes.txt", "x")));
        std::string error;
        QVERIFY(!wsplugin::dict::extractFile(archive, ".json", json, canceled, error));
        QVERIFY(!error.empty());
    }

    void httpDownloadStreamsBeyondResponseBodyLimit()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        constexpr int bodySize = 9 << 20;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, sent = false]() mutable {
                    socket->readAll();
                    if (std::exchange(sent, true))
                        return;
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(bodySize) + "\r\nConnection: close\r\n\r\n");
                    const QByteArray block(64 << 10, 'x');
                    for (int written = 0; written < bodySize; written += block.size())
                        socket->write(block);
                    socket->disconnectFromHost();
                });
            }
        });
        std::size_t received = 0;
        auto result = std::async(std::launch::async, [&] {
            return tr::get("http://127.0.0.1:" + std::to_string(server.serverPort()) + "/dictionary", 10000, nullptr,
                [&](std::string_view chunk) {
                    received += chunk.size();
                    return true;
                });
        });
        QVERIFY(QTest::qWaitFor([&] { return result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 12000));
        const tr::Response response = result.get();
        QCOMPARE(response.status, DWORD(200));
        QCOMPARE(response.error, DWORD(0));
        QCOMPARE(received, static_cast<std::size_t>(bodySize));
        QVERIFY(response.body.empty());
    }

    void targetFollowsText_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QByteArray>("setting");
        QTest::addColumn<QByteArray>("target");
        const auto row = [](const char* name, const char* text, const char* setting, const char* target) {
            QTest::newRow(name) << QByteArray(text) << QByteArray(setting) << QByteArray(target);
        };
        row("latin", "hello world", "auto", "zh");
        row("chinese", "你好", "auto", "en");
        row("mixed chinese dominant", "buy 苹果 now", "auto", "en");
        row("english with stray chinese", "Click Settings to configure your account 登录", "auto", "zh");
        row("kana", "こんにちは", "auto", "zh");
        row("katakana", "コーヒー", "auto", "zh");
        row("japanese mixed", "設定を開く", "auto", "zh");
        row("hangul", "안녕하세요", "auto", "zh");
        row("extension A", "\xE3\x90\x80", "auto", "en");
        row("accents are latin", "café déjà vu", "auto", "zh");
        row("symbols", "→ 1 + 1 = 2 …", "auto", "zh");
        row("empty setting", "hello", "", "zh");
        row("fixed en", "你好", "en", "en");
        row("fixed ja upper", "hello", "JA", "ja");
        row("fixed zh", "你好", "zh", "zh");
        row("prefix en overrides setting", ":en 你好", "zh", "en");
        row("prefix zh overrides setting", ":zh hello", "en", "zh");
        row("prefix ja", ":ja hello", "auto", "ja");
        row("prefix ko uppercase", ":KO hello", "auto", "ko");
        row("prefix fr", ":fr hello", "auto", "fr");
        row("prefix de", ":de hello", "auto", "de");
        row("prefix es", ":es hello", "auto", "es");
        row("prefix ru", ":ru hello", "auto", "ru");
    }
    void targetFollowsText()
    {
        QFETCH(QByteArray, text);
        QFETCH(QByteArray, setting);
        QFETCH(QByteArray, target);
        QCOMPARE(QByteArray::fromStdString(tr::targetOf(text.toStdString(), setting.toStdString())), target);
    }

    void translationPrefixIsRemoved()
    {
        const tr::TranslationInput input = tr::translationInput("  :fr  Bonjour le monde  ", "zh");
        QCOMPARE(input.text, std::string("Bonjour le monde"));
        QCOMPARE(input.target, std::string("fr"));

        const tr::TranslationInput ordinary = tr::translationInput(":unknown hello", "auto");
        QCOMPARE(ordinary.text, std::string(":unknown hello"));
        QCOMPARE(ordinary.target, std::string("auto"));
    }

    void settingsAreRead()
    {
        const tr::Settings s = tr::settingsFrom(
            parse("{\"provider\":\" DeepL \",\"apiKey\":\"  abc:fx \",\"endpoint\":\" https://x/v1/ \",\"model\":\"\",\"target\":\"EN\"}"));
        QCOMPARE(QString::fromStdString(s.provider), QString::fromUtf8("deepl"));
        QCOMPARE(QString::fromStdString(s.key), QString::fromUtf8("abc:fx"));
        QVERIFY(s.endpoint.empty()); // DeepL's address follows from its key
        QVERIFY(s.model.empty());
        QCOMPARE(QString::fromStdString(s.target), QString::fromUtf8("en"));
        const tr::Settings openai = tr::settingsFrom(parse("{\"provider\":\"openai\",\"endpoint\":\" https://x/v1/ \",\"model\":\" m \"}"));
        QCOMPARE(QString::fromStdString(openai.endpoint), QString::fromUtf8("https://x/v1/"));
        QCOMPARE(QString::fromStdString(openai.model), QString::fromUtf8("m"));

        // Nothing chosen: the free default, which needs its (free) key before anything is sent.
        const tr::Settings fresh = tr::settingsFrom(parse("{}"));
        QCOMPARE(QString::fromStdString(fresh.provider), QString::fromUtf8("zhipu"));
        QCOMPARE(QString::fromStdString(fresh.target), QString::fromUtf8("auto"));
        QVERIFY(fresh.key.empty());
        QVERIFY(tr::needsKey(fresh));
        const tr::Settings none = tr::settingsFrom(parse("{\"provider\":\"none\"}"));
        QCOMPARE(QString::fromStdString(none.provider), QString::fromUtf8("none"));
    }

    // The free services (feedback 2026-11-28 "最好把免费的都配置好"): their
    // official addresses and free models, filled in; only the key is the user's.
    void freeServices()
    {
        tr::Settings zhipu = tr::settingsFrom(Json::Object {{"provider", "zhipu"}, {"zhipuKey", "zk"}});
        QCOMPARE(zhipu.endpoint, std::string("https://open.bigmodel.cn/api/paas/v4"));
        QCOMPARE(zhipu.model, std::string("glm-4.7-flash"));
        QVERIFY(tr::chatService(zhipu) && !tr::translationModel(zhipu));
        auto request = tr::buildRequest(zhipu, "hello", "zh", false, true);
        QCOMPARE(request.url, std::string("https://open.bigmodel.cn/api/paas/v4/chat/completions"));
        QCOMPARE(request.authorization, std::string("Bearer zk"));
        Json body = parse(request.body);
        QCOMPARE(body["thinking"]["type"].toString(), std::string("disabled")); // no seconds of thinking first
        QCOMPARE(body["model"].toString(), std::string("glm-4.7-flash"));
        QVERIFY(body["stream"].toBool());
        QCOMPARE(body["messages"].toArray()[0]["role"].toString(), std::string("system"));
        QVERIFY(parse(tr::buildRequest(zhipu, "hello", "zh", true).body)["messages"].toArray()[0]["content"].toString().find("bilingual dictionary")
            != std::string::npos); // a general model: the dictionary too

        tr::Settings sf = tr::settingsFrom(Json::Object {{"provider", "siliconflow"}, {"siliconflowKey", "sk"}});
        QCOMPARE(sf.endpoint, std::string("https://api.siliconflow.cn/v1"));
        QCOMPARE(sf.model, std::string("tencent/Hunyuan-MT-7B"));
        QVERIFY(tr::translationModel(sf));
        request = tr::buildRequest(sf, "hello", "zh");
        QCOMPARE(request.url, std::string("https://api.siliconflow.cn/v1/chat/completions"));
        QCOMPARE(request.authorization, std::string("Bearer sk"));
        body = parse(request.body);
        // One user message in the words Hunyuan-MT was trained on, no system prompt.
        QCOMPARE(body["messages"].toArray().size(), std::size_t(1));
        QCOMPARE(body["messages"].toArray()[0]["role"].toString(), std::string("user"));
        QVERIFY(body["messages"].toArray()[0]["content"].toString().find("翻译为中文") != std::string::npos);
        QVERIFY(!body.toObject().contains("thinking"));
        // Several lines numbered, and the numbers taken off the answer.
        body = parse(tr::buildRequest(sf, "Hello\nGood night", "zh").body);
        QVERIFY(body["messages"].toArray()[0]["content"].toString().find("1. Hello\n2. Good night") != std::string::npos);
        const auto answer = tr::answerFromText(sf, "1. 你好\n2. 晚安", 2);
        QCOMPARE(answer.text, std::string("你好\n晚安"));
        // Another model of the user's there: an ordinary chat model.
        QVERIFY(!tr::translationModel(tr::settingsFrom(Json::Object {{"provider", "siliconflow"}, {"model", "Qwen/Qwen3-8B"}})));

        // The shared key of 2.1.1 was another service's: never sent to these.
        QVERIFY(tr::settingsFrom(Json::Object {{"provider", "zhipu"}, {"apiKey", "old"}}).key.empty());
        QVERIFY(tr::settingsFrom(Json::Object {{"provider", "siliconflow"}, {"apiKey", "old"}}).key.empty());
        QVERIFY(tr::freeService("zhipu") && tr::freeService("siliconflow") && !tr::freeService("deepseek"));
    }

    // Where each key is got: the service's own console page.
    void keyPages()
    {
        const auto page = [](Json::Object settings) { return tr::keyPage(tr::settingsFrom(Json(std::move(settings)))); };
        QCOMPARE(page({{"provider", "zhipu"}}), std::string("https://open.bigmodel.cn/usercenter/proj-mgmt/apikeys"));
        QCOMPARE(page({{"provider", "siliconflow"}}), std::string("https://cloud.siliconflow.cn/account/ak"));
        QCOMPARE(page({{"provider", "deepseek"}}), std::string("https://platform.deepseek.com/api_keys"));
        QCOMPARE(page({{"provider", "openai"}}), std::string("https://platform.openai.com/api-keys"));
        QVERIFY(page({{"provider", "openai"}, {"endpoint", "https://example.com/v1"}}).empty()); // someone else's: no one page
        QVERIFY(page({{"provider", "local"}}).empty());
        QVERIFY(page({{"provider", "none"}}).empty());
        for (const char* p : {"zhipu", "siliconflow", "deepl", "microsoft", "deepseek", "doubao", "hunyuan"})
            QVERIFY2(page({{"provider", p}}).starts_with("https://"), p);
    }

    // Nothing can be sent yet: the rows say what is missing, and where to get it.
    void setupRowsSayWhatIsMissing()
    {
        tr::Settings s = tr::settingsFrom(Json::Object {});
        winshun::Items rows = tr::setupRows(s, true);
        QCOMPARE(rows.size(), std::size_t(2));
        QCOMPARE(rows[0].id, std::string("setup")); // translate_text: tries the next translate plugin (#444)
        QCOMPARE(rows[0].title, std::string("还差智谱 GLM 的密钥（免费）"));
        QCOMPARE(rows[0].open["url"].toString(), std::string("winshun:settings"));
        QCOMPARE(rows[1].id, std::string("key"));
        QCOMPARE(rows[1].title, std::string("去智谱 GLM 免费注册，拿一个密钥"));
        QCOMPARE(rows[1].open["url"].toString(), std::string("https://open.bigmodel.cn/usercenter/proj-mgmt/apikeys"));
        QVERIFY(rows[0].valid && rows[1].valid);
        rows = tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "deepl"}}), true);
        QCOMPARE(rows[0].title, std::string("还差 DeepL 的密钥")); // a space between the Latin and the Chinese
        QCOMPARE(rows[1].title, std::string("去 DeepL 拿密钥"));
        QCOMPARE(tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "doubao"}}), true)[0].title, std::string("还差豆包 / 火山方舟的密钥"));
        rows = tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "deepl"}}), false);
        QCOMPARE(rows[0].title, std::string("DeepL needs its key"));
        QCOMPARE(rows[1].title, std::string("Get a DeepL key"));
        rows = tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "none"}}), true);
        QCOMPARE(rows.size(), std::size_t(1));
        QCOMPARE(rows[0].title, std::string("还没有选翻译服务"));
        QVERIFY(rows[0].subtitle.find("智谱 GLM") != std::string::npos);
        rows = tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "https://example.com/v1"}}), true);
        QCOMPARE(rows.size(), std::size_t(1)); // no one page to send the user to

        // Enter leads to the card; with its 获取密钥 button (Win顺 0.54.0) the
        // row says what to do there, an older one the way to the card.
        QCOMPARE(tr::setupRows(s, true, true)[0].subtitle, std::string("Enter 打开翻译设置：点“获取密钥”免费拿一个，粘贴回来就能用；没填之前不联网"));
        QCOMPARE(tr::setupRows(s, true, false)[0].subtitle, std::string("Enter 打开设置 → 插件 → 翻译，把密钥粘贴进去；没填之前不联网"));
        QCOMPARE(tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "deepl"}}), false, true)[0].subtitle,
            std::string("Enter opens the Translate settings: Get a key there, paste it back and it works; nothing is sent until then"));
        QCOMPARE(tr::setupRows(tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "https://example.com/v1"}}), true, true)[0].subtitle,
            std::string("Enter 打开设置 → 插件 → 翻译，把密钥粘贴进去；没填之前不联网")); // no button for it

        // The card's line: the two steps in order, with the button or the
        // address in words for an older Win顺; a test follows the paste.
        QCOMPARE(tr::setupStatus(s, true, true),
            std::string("还差智谱 GLM 的密钥（免费）：① 点“获取密钥”，登录后新建或复制一个 API 密钥；② 粘贴到下面的密钥框，按 Enter，会自动测试"));
        QCOMPARE(tr::setupStatus(s, true, false),
            std::string("还差智谱 GLM 的密钥（免费）：① 打开 open.bigmodel.cn，登录后新建或复制一个 API 密钥；② 粘贴到下面的密钥框，按 Enter，会自动测试"));
        QCOMPARE(tr::setupStatus(tr::settingsFrom(Json::Object {{"provider", "deepseek"}}), false, false),
            std::string("DeepSeek needs its key: 1. Open platform.deepseek.com, sign in, create or copy an API key; "
                        "2. paste it into the key box below and press Enter: it is tested at once"));
        QCOMPARE(tr::setupStatus(tr::settingsFrom(Json::Object {{"provider", "openai"}, {"endpoint", "https://example.com/v1"}}), true, true),
            std::string("还差 OpenAI 兼容服务的密钥：粘贴到下面的密钥框，按 Enter，会自动测试"));
    }

    // #10: each service its own key; switching back and forth keeps them apart,
    // and the shared apiKey of 2.1.1 stays in use where a service has none.
    void eachServiceHasItsOwnKey()
    {
        const std::string keys = "\"deeplKey\":\"d:fx\",\"openaiKey\":\" o \",\"apiKey\":\"shared\"";
        const auto keyFor = [&](const char* provider) -> QString {
            return QString::fromStdString(
                tr::settingsFrom(parse("{\"provider\":\"" + std::string(provider) + "\"," + keys + "}")).key);
        };
        QCOMPARE(keyFor("deepl"), QString::fromUtf8("d:fx"));
        QCOMPARE(keyFor("openai"), QString::fromUtf8("o"));
        QCOMPARE(keyFor("deepl"), QString::fromUtf8("d:fx"));
        QCOMPARE(keyFor("deepseek"), QString::fromUtf8("shared")); // none of its own yet
        QCOMPARE(keyFor("baidu"), QString()); // newer service: never falls back to legacy shared apiKey
        QCOMPARE(keyFor("something-else"), QString::fromUtf8("o")); // spoken to as OpenAI

        for (const char* p : {"zhipu", "siliconflow", "baidu", "deepl", "microsoft", "openai", "deepseek", "doubao", "hunyuan"})
            QCOMPARE(QString::fromStdString(tr::keyField(p)),
                QString::fromUtf8(std::string(p) == "openai" ? "openaiKey" : (std::string(p) + "Key").c_str()));

        // The manifest declares every one of them, or the host never hands it over.
        QFile file(QStringLiteral(WINSHUN_TRANSLATE_MANIFEST));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QStringList declared;
        QStringList declaredText;
        for (const QJsonValue& v : QJsonDocument::fromJson(file.readAll()).object().value(u"settings").toArray()) {
            const QJsonObject obj = v.toObject();
            if (obj.value(u"type").toString() == u"password")
                declared << obj.value(u"key").toString();
            else if (obj.value(u"type").toString() == u"text")
                declaredText << obj.value(u"key").toString();
        }
        for (const char* p : {"zhipu", "siliconflow", "baidu", "deepl", "microsoft", "openai", "deepseek", "doubao", "hunyuan"})
            QVERIFY2(declared.contains(QString::fromStdString(tr::keyField(p))), p);
        QVERIFY(declared.contains(QStringLiteral("apiKey")));
        QVERIFY(declaredText.contains(QStringLiteral("baiduAppId")));
    }

    void deeplHostFollowsTheKey()
    {
        QCOMPARE(QString::fromStdString(tr::buildRequest(deepl("abc:fx"), "hi", "zh").url),
            QString::fromUtf8("https://api-free.deepl.com/v2/translate"));
        QCOMPARE(QString::fromStdString(tr::buildRequest(deepl("abc-def"), "hi", "zh").url),
            QString::fromUtf8("https://api.deepl.com/v2/translate"));
        QCOMPARE(QString::fromStdString(tr::buildRequest(deepl("fx"), "hi", "zh").url), QString::fromUtf8("https://api.deepl.com/v2/translate"));
        QCOMPARE(QString::fromStdString(tr::buildRequest(deepl("abc:fx"), "hi", "zh").authorization), QString::fromUtf8("DeepL-Auth-Key abc:fx"));
    }

    void deeplBody()
    {
        const Json body = parse(tr::buildRequest(deepl("k"), "say \"hi\"\nnow 你好", "ja").body);
        QCOMPARE(body["text"].toArray().size(), std::size_t(2)); // a line a text: translated each on its own
        QCOMPARE(QString::fromStdString(body["text"].toArray()[0].toString()), QString::fromUtf8("say \"hi\""));
        QCOMPARE(QString::fromStdString(body["text"].toArray()[1].toString()), QString::fromUtf8("now 你好"));
        QCOMPARE(parse(tr::buildRequest(deepl("k"), " one line \n\n", "ja").body)["text"].toArray().size(), std::size_t(1));
        QCOMPARE(QString::fromStdString(body["target_lang"].toString()), QString::fromUtf8("JA"));
        QCOMPARE(QString::fromStdString(parse(tr::buildRequest(deepl("k"), "x", "zh").body)["target_lang"].toString()), QString::fromUtf8("ZH"));
        QCOMPARE(QString::fromStdString(parse(tr::buildRequest(deepl("k"), "x", "en").body)["target_lang"].toString()), QString::fromUtf8("EN"));
        QCOMPARE(QString::fromStdString(parse(tr::buildRequest(deepl("k"), "x", "pt-br").body)["target_lang"].toString()),
            QString::fromUtf8("PT-BR"));
    }

    void openaiEndpoint()
    {
        tr::Settings s = openai();
        QCOMPARE(QString::fromStdString(tr::buildRequest(s, "x", "en").url), QString::fromUtf8("https://api.openai.com/v1/chat/completions"));
        s.endpoint = "https://api.siliconflow.cn/v1";
        QCOMPARE(QString::fromStdString(tr::buildRequest(s, "x", "en").url), QString::fromUtf8("https://api.siliconflow.cn/v1/chat/completions"));
        s.endpoint = "http://127.0.0.1:8080/v1///";
        QCOMPARE(QString::fromStdString(tr::buildRequest(s, "x", "en").url), QString::fromUtf8("http://127.0.0.1:8080/v1/chat/completions"));
        QCOMPARE(QString::fromStdString(tr::buildRequest(s, "x", "en").authorization), QString::fromUtf8("Bearer sk-test"));
    }

    void openaiBody()
    {
        tr::Settings s = openai();
        Json body = parse(tr::buildRequest(s, "He said \"go\"\\n\tok 你好 😀", "en").body);
        QCOMPARE(QString::fromStdString(body["model"].toString()), QString::fromUtf8("gpt-4o-mini"));
        QCOMPARE(body["temperature"].toNumber(-1), 0.0);
        const Json::Array& messages = body["messages"].toArray();
        QCOMPARE(messages.size(), std::size_t(2));
        QCOMPARE(QString::fromStdString(messages[0]["role"].toString()), QString::fromUtf8("system"));
        QCOMPARE(QString::fromStdString(messages[0]["content"].toString()),
            QString::fromUtf8("Translate the following text into English. Reply with the translation only, no explanations."));
        QCOMPARE(QString::fromStdString(messages[1]["role"].toString()), QString::fromUtf8("user"));
        QCOMPARE(QString::fromStdString(messages[1]["content"].toString()), QString::fromUtf8("He said \"go\"\\n\tok 你好 😀"));

        s.model = "deepseek-chat";
        body = parse(tr::buildRequest(s, "x", "zh").body);
        QCOMPARE(QString::fromStdString(body["model"].toString()), QString::fromUtf8("deepseek-chat"));
        QVERIFY(QString::fromStdString(body["messages"].toArray()[0]["content"].toString()).contains(QString::fromUtf8("into Chinese.")));
        body = parse(tr::buildRequest(s, "x", "ja").body);
        QVERIFY(QString::fromStdString(body["messages"].toArray()[0]["content"].toString()).contains(QString::fromUtf8("into Japanese.")));
        body = parse(tr::buildRequest(s, "x", "fr").body);
        QVERIFY(QString::fromStdString(body["messages"].toArray()[0]["content"].toString()).contains(QString::fromUtf8("into French.")));
    }

    void answersAreRead()
    {
        const tr::Answer d = tr::parseAnswer(deepl("k"),
            "{\"translations\":[{\"detected_source_language\":\"EN\",\"text\":\"你好\"}]}", true);
        QVERIFY(d.ok);
        QCOMPARE(QString::fromStdString(d.text), QString::fromUtf8("你好"));
        QCOMPARE(QString::fromStdString(d.detected), QString::fromUtf8("EN"));

        const tr::Answer o = tr::parseAnswer(openai(),
            "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"  Hello\\n\"}}]}", true);
        QVERIFY(o.ok);
        QCOMPARE(QString::fromStdString(o.text), QString::fromUtf8("Hello"));
        QVERIFY(o.detected.empty());
    }

    // Several lines (a screenshot's blocks): each translated on its own, the answer a line each.
    void severalLinesEachOnItsOwn()
    {
        QCOMPARE(tr::linesOf("  a \n\n\tb\r\n \n").size(), std::size_t(2));
        QCOMPARE(QString::fromStdString(tr::linesOf("  a \n\n\tb\r\n")[1]), QString::fromUtf8("b"));
        QVERIFY(tr::linesOf(" \n ").empty());

        // A chat model: a JSON array out, one of the same length asked for.
        const Json body = parse(tr::buildRequest(openai(), "Save \"all\"\nCancel\n\n就绪", "zh").body);
        const QString system = QString::fromStdString(body["messages"].toArray()[0]["content"].toString());
        QVERIFY2(system.contains(QString::fromUtf8("JSON array of 3 strings")) && system.contains(QString::fromUtf8("into Chinese"))
                && system.contains(QString::fromUtf8("exactly 3 strings")), qPrintable(system));
        const Json sent = parse(body["messages"].toArray()[1]["content"].toString());
        QCOMPARE(sent.toArray().size(), std::size_t(3));
        QCOMPARE(QString::fromStdString(sent.toArray()[0].toString()), QString::fromUtf8("Save \"all\""));
        QCOMPARE(QString::fromStdString(sent.toArray()[2].toString()), QString::fromUtf8("就绪"));
        const auto chat = [](const std::string& content) {
            return Json(Json::Object {{"choices", Json::Array {Json::Object {{"message", Json::Object {{"content", content}}}}}}}).dump();
        };
        tr::Answer a = tr::parseAnswer(openai(), chat("[\"保存“全部”\", \"取消\", \"Ready\"]"), true);
        QVERIFY(a.ok);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("保存“全部”\n取消\nReady"));
        // In a code fence; a line break inside one translation does not make two.
        a = tr::parseAnswer(openai(), chat("```json\n[\"第一\\n行\", \"第二\"]\n```"), true);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("第一 行\n第二"));
        // Not such an array: the text as it came (the caller counts the lines).
        a = tr::parseAnswer(openai(), chat("[1] 保存\n[2] 取消"), true);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("[1] 保存\n[2] 取消"));
        a = tr::parseAnswer(openai(), chat("[\"a\", 2]"), true);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("[\"a\", 2]"));
        // Leading/middle empty strings keep their line slots so multi-block translation stays aligned.
        a = tr::parseAnswer(openai(), chat("[\"\", \"保存\", \"\", \"取消\"]"), true);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("\n保存\n\n取消"));

        // Microsoft and DeepL: a text each, a translation each.
        tr::Settings microsoft = openai();
        microsoft.provider = "microsoft";
        const Json ms = parse(tr::buildRequest(microsoft, "Save\nCancel", "zh").body);
        QCOMPARE(ms.toArray().size(), std::size_t(2));
        QCOMPARE(QString::fromStdString(ms.toArray()[1]["Text"].toString()), QString::fromUtf8("Cancel"));
        a = tr::parseAnswer(microsoft,
            R"([{"detectedLanguage":{"language":"en"},"translations":[{"text":"保存"}]},{"translations":[{"text":"取\n消"}]}])", true);
        QVERIFY(a.ok);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("保存\n取 消"));
        QCOMPARE(QString::fromStdString(a.detected), QString::fromUtf8("en"));
        a = tr::parseAnswer(deepl("k"), R"({"translations":[{"detected_source_language":"EN","text":"保存"},{"text":"取消"}]})", true);
        QVERIFY(a.ok);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("保存\n取消"));
        // One text keeps its own line breaks, as before.
        a = tr::parseAnswer(deepl("k"), R"({"translations":[{"text":"第一行\n第二行"}]})", true);
        QCOMPARE(QString::fromStdString(a.text), QString::fromUtf8("第一行\n第二行"));
    }

    void answersWithMissingParts()
    {
        // No translations / choices at all.
        QVERIFY(!tr::parseAnswer(deepl("k"), "{\"translations\":[]}", true).ok);
        QVERIFY(!tr::parseAnswer(deepl("k"), "{}", false).ok);
        QVERIFY(!tr::parseAnswer(openai(), "{\"choices\":[]}", true).ok);
        QVERIFY(!tr::parseAnswer(openai(), "{\"data\":1}", false).error.empty());
        // A row without text is an answer, an empty one.
        tr::Answer a = tr::parseAnswer(openai(), "{\"choices\":[{\"message\":{\"content\":null}}]}", true);
        QVERIFY(a.ok);
        QVERIFY(a.text.empty());
        a = tr::parseAnswer(openai(), "{\"choices\":[{}]}", true);
        QVERIFY(a.ok && a.text.empty());
        a = tr::parseAnswer(deepl("k"), "{\"translations\":[{\"detected_source_language\":\"DE\"}]}", true);
        QVERIFY(a.ok && a.text.empty());
        QCOMPARE(QString::fromStdString(a.detected), QString::fromUtf8("DE"));
    }

    void badJson()
    {
        for (const char* body : {"", "<html>502 Bad Gateway</html>", "{\"choices\":", "[1,2]", "null"}) {
            const tr::Answer a = tr::parseAnswer(openai(), body, false);
            QVERIFY2(!a.ok, body);
            QVERIFY2(!a.error.empty(), body);
        }
        QVERIFY(tr::parseAnswer(openai(), "oops", true).error != tr::parseAnswer(openai(), "oops", false).error);
    }

    void serviceMessages()
    {
        QCOMPARE(QString::fromStdString(tr::serviceMessage("{\"error\":\"bad key\"}")), QString::fromUtf8("bad key"));
        QCOMPARE(QString::fromStdString(tr::serviceMessage("{\"error\":{\"message\":\"Incorrect API key\",\"type\":\"x\"}}")),
            QString::fromUtf8("Incorrect API key"));
        QCOMPARE(QString::fromStdString(tr::serviceMessage("{\"message\":\"Wrong auth\"}")), QString::fromUtf8("Wrong auth"));
        // JSON without any of them, and no JSON at all: the body itself.
        QCOMPARE(QString::fromStdString(tr::serviceMessage("{\"code\":5}")), QString::fromUtf8("{\"code\":5}"));
        QCOMPARE(QString::fromStdString(tr::serviceMessage("Forbidden")), QString::fromUtf8("Forbidden"));
        // "error" an object without a message: fall through to the top-level message.
        QCOMPARE(QString::fromStdString(tr::serviceMessage("{\"error\":{\"code\":1},\"message\":\"m\"}")), QString::fromUtf8("m"));
    }

    void cutsOnCharacters()
    {
        QCOMPARE(QString::fromStdString(tr::cut("abcdef", 3)), QString::fromUtf8("abc"));
        QCOMPARE(QString::fromStdString(tr::cut("abc", 3)), QString::fromUtf8("abc"));
        QCOMPARE(QString::fromStdString(tr::cut("", 3)), QString());
        // 3-byte and 4-byte characters are not split.
        const std::string han = "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96"; // 你好世
        QCOMPARE(QString::fromStdString(tr::cut(han, 2)), QString::fromUtf8("你好"));
        const std::string emoji = "a\xF0\x9F\x98\x80" "b\xF0\x9F\x98\x80" "c"; // a😀b😀c
        QCOMPARE(QString::fromStdString(tr::cut(emoji, 3)), QString::fromUtf8("a😀b"));
        QCOMPARE(QString::fromStdString(tr::cut(emoji, 2)), QString::fromUtf8("a😀"));

        // The default is 200 code points; a byte cut at 200 would split a character.
        std::string long200;
        for (int i = 0; i < 300; ++i)
            long200 += "\xE4\xBD\xA0";
        const std::string cutText = tr::cut(long200);
        QCOMPARE(cutText.size(), std::size_t(600));
        QVERIFY(validUtf8(cutText));
        std::string odd = "x";
        for (int i = 0; i < 300; ++i)
            odd += "\xE4\xBD\xA0";
        const std::string oddCut = tr::cut(odd);
        QCOMPARE(oddCut.size(), std::size_t(1 + 199 * 3));
        QVERIFY(validUtf8(oddCut));
    }

    void statusRowCutsTheServicesWords()
    {
        std::string said(500, 'x');
        const winshun::Item a = tr::statusRow(404, "{\"error\":{\"message\":\"" + said + "\"}}", false);
        QCOMPARE(QString::fromStdString(a.title), QString::fromUtf8("The service answered 404"));
        QCOMPARE(a.subtitle.size(), std::size_t(200));
        QVERIFY(!a.valid);
        std::string han;
        for (int i = 0; i < 250; ++i)
            han += "\xE6\xB5\x8B";
        const winshun::Item b = tr::statusRow(500, han, true);
        QCOMPARE(QString::fromStdString(b.title), QString::fromUtf8("翻译服务暂时出错（接口返回 500），稍后再试"));
        QVERIFY(validUtf8(b.subtitle));
        QCOMPARE(b.subtitle.size(), std::size_t(600));
        // The body of a failing answer that is not JSON.
        QCOMPARE(QString::fromStdString(tr::statusRow(502, "Bad Gateway", true).subtitle), QString::fromUtf8("Bad Gateway"));
    }

    // GitHub #444: a key the service refused is a setting to fix, not a
    // failure: a "setup" row (translate_text tries the next translate plugin
    // and the screenshot's Translate offers the settings), Enter opens them.
    void statusRowSaysWhatToDo()
    {
        const std::string body = "{\"error\":{\"message\":\"Incorrect API key provided: sk-u***. You can find your API key at https://console.cloud.tencent.com/hunyuan/start.\"}}";
        for (const long status : {401L, 403L}) {
            const winshun::Item key = tr::statusRow(status, body, true);
            QCOMPARE(QString::fromStdString(key.id), QString::fromUtf8("setup"));
            QCOMPARE(QString::fromStdString(key.title), QString::fromUtf8("翻译服务的密钥不对或没有权限（接口返回 %1）").arg(status));
            QVERIFY(QString::fromStdString(key.subtitle).startsWith(QString::fromUtf8("Enter 打开设置 → 插件 → 翻译，重新填密钥 · Incorrect API key provided")));
            QCOMPARE(key.open["url"].toString(), std::string("winshun:settings"));
            QVERIFY(key.valid);
        }
        const winshun::Item english = tr::statusRow(401, "", false);
        QCOMPARE(QString::fromStdString(english.title), QString::fromUtf8("The translation service refused the key (401)"));
        QCOMPARE(QString::fromStdString(english.subtitle), QString::fromUtf8("Enter opens Settings → Plugins → Translate to enter the key again"));

        QCOMPARE(QString::fromStdString(tr::statusRow(402, "", true).title), QString::fromUtf8("翻译服务的余额不足（接口返回 402）"));
        QCOMPARE(QString::fromStdString(tr::statusRow(429, "", true).title), QString::fromUtf8("请求太多或额度用完了（接口返回 429），稍后再试"));
        QCOMPARE(QString::fromStdString(tr::statusRow(503, "", false).title), QString::fromUtf8("The translation service failed (503): try again later"));
        for (const long status : {402L, 429L, 503L}) {
            QCOMPARE(QString::fromStdString(tr::statusRow(status, "", true).id), QString::fromUtf8("error"));
            QVERIFY(!tr::statusRow(status, "", true).valid);
        }
    }

    void subtitlesByLocale()
    {
        winshun::Items zh = tr::resultRows("hello", "你好", "zh", "EN", true);
        QCOMPARE(zh.size(), std::size_t(2));
        QCOMPARE(QString::fromStdString(zh[0].id), QString::fromUtf8("t"));
        QCOMPARE(QString::fromStdString(zh[0].title), QString::fromUtf8("你好"));
        QCOMPARE(QString::fromStdString(zh[0].subtitle), QString::fromUtf8("→ 中文 · EN · Enter 复制"));
        QCOMPARE(zh[0].score, 90);
        QCOMPARE(QString::fromStdString(zh[0].copy), QString::fromUtf8("你好"));
        QCOMPARE(QString::fromStdString(zh[1].id), QString::fromUtf8("source"));
        QCOMPARE(QString::fromStdString(zh[1].title), QString::fromUtf8("hello"));
        QCOMPARE(QString::fromStdString(zh[1].subtitle), QString::fromUtf8("原文"));
        QCOMPARE(QString::fromStdString(zh[1].copy), QString::fromUtf8("hello"));

        winshun::Items en = tr::resultRows("你好", "Hello", "en", "", false);
        QCOMPARE(QString::fromStdString(en[0].subtitle), QString::fromUtf8("→ English · Enter copies"));
        QCOMPARE(QString::fromStdString(en[1].subtitle), QString::fromUtf8("source"));
        QCOMPARE(QString::fromStdString(tr::resultRows("a", "b", "ja", "", true)[0].subtitle), QString::fromUtf8("→ 日文 · Enter 复制"));
        QCOMPARE(QString::fromStdString(tr::resultRows("a", "b", "ja", "", false)[0].subtitle), QString::fromUtf8("→ Japanese · Enter copies"));
        QCOMPARE(QString::fromStdString(tr::resultRows("a", "b", "en", "ZH", true)[0].subtitle), QString::fromUtf8("→ 英文 · ZH · Enter 复制"));
        QCOMPARE(QString::fromStdString(tr::resultRows("a", "b", "fr", "", false)[0].subtitle), QString::fromUtf8("→ French · Enter copies"));
    }

    void otherRows()
    {
        QCOMPARE(QString::fromStdString(tr::hintRow(true).title), QString::fromUtf8("输入要翻译的句子"));
        QCOMPARE(QString::fromStdString(tr::hintRow(false).title), QString::fromUtf8("Type a sentence to translate"));
        QVERIFY(QString::fromStdString(tr::hintRow(true).subtitle).contains(u":fr"_s));
        QVERIFY(QString::fromStdString(tr::hintRow(false).subtitle).contains(u":fr"_s));
        QVERIFY(!tr::hintRow(true).valid);
        for (const char* code : {"zh", "en", "ja", "ko", "fr", "de", "es", "ru"}) {
            const tr::Settings s = tr::settingsFrom(Json::Object {{"target", code}});
            QCOMPARE(s.target, std::string(code));
            QCOMPARE(tr::targetOf("hello", s.target), std::string(code));
            QVERIFY(tr::languageName(code, true) != std::string(code));
            QVERIFY(tr::languageName(code, false) != std::string(code));
        }
        QCOMPARE(QString::fromStdString(tr::workingRow("hi", true).title), QString::fromUtf8("翻译中…"));
        QCOMPARE(QString::fromStdString(tr::workingRow("hi", false).title), QString::fromUtf8("Translating…"));
        QCOMPARE(QString::fromStdString(tr::workingRow("hi", false).subtitle), QString::fromUtf8("hi"));
        QVERIFY(!tr::workingRow("hi", true).valid);
        QCOMPARE(QString::fromStdString(tr::failedRow("why", true).title), QString::fromUtf8("翻译失败"));
        QCOMPARE(QString::fromStdString(tr::failedRow("why", false).title), QString::fromUtf8("Translation failed"));
        QCOMPARE(QString::fromStdString(tr::emptyRow("hi", true).title), QString::fromUtf8("没有译文"));
        QCOMPARE(QString::fromStdString(tr::emptyRow("hi", false).title), QString::fromUtf8("No translation came back"));
    }

    void httpRejectsCrlfInAuthorizationAndSafeRedirects()
    {
        const tr::Response crlf = tr::post("http://127.0.0.1:1/v1", "{}", "Bearer ok\r\nX-Evil: 1", 2000);
        QCOMPARE(crlf.error, DWORD(ERROR_INVALID_PARAMETER));

        QTcpServer trap;
        QVERIFY(trap.listen(QHostAddress::LocalHost));
        QByteArray trapReq;
        QObject::connect(&trap, &QTcpServer::newConnection, &trap, [&] {
            while (QTcpSocket* s = trap.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, &trapReq] {
                    trapReq += s->readAll();
                    if (trapReq.contains("\r\n\r\n")) {
                        s->write("HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nFILE");
                        s->disconnectFromHost();
                    }
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        QTcpServer redirector;
        QVERIFY(redirector.listen(QHostAddress::LocalHost));
        QByteArray sameReq;
        QObject::connect(&redirector, &QTcpServer::newConnection, &redirector, [&] {
            while (QTcpSocket* s = redirector.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [s, buf, &trap, &sameReq] {
                    *buf += s->readAll();
                    if (!buf->contains("\r\n\r\n"))
                        return;
                    if (buf->startsWith("POST /v1-cross")) {
                        const QByteArray loc = "http://127.0.0.1:" + QByteArray::number(trap.serverPort()) + "/steal";
                        s->write("HTTP/1.1 307 Temporary Redirect\r\nLocation: " + loc + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    } else if (buf->startsWith("POST /v1-same")) {
                        s->write("HTTP/1.1 307 Temporary Redirect\r\nLocation: /v1-final\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    } else if (buf->startsWith("POST /v1-final")) {
                        sameReq = *buf;
                        s->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
                    } else if (buf->startsWith("GET /model")) {
                        const QByteArray loc = "http://127.0.0.1:" + QByteArray::number(trap.serverPort()) + "/cdn";
                        s->write("HTTP/1.1 302 Found\r\nLocation: " + loc + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    }
                    s->disconnectFromHost();
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
        // 1) Cross-origin POST 307: blocked, API key never sent to trap.
        auto fut1 = std::async(std::launch::async, [&] {
            return tr::post("http://LOCALHOST:" + std::to_string(redirector.serverPort()) + "/v1-cross", "{}", "Bearer key", 5000);
        });
        QVERIFY(QTest::qWaitFor([&] { return fut1.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 6000));
        const tr::Response r1 = fut1.get();
        QCOMPARE(r1.error, DWORD(0));
        QCOMPARE(r1.status, DWORD(307));
        QVERIFY(trapReq.isEmpty());

        // 2) Same-origin POST 307: follows and keeps Authorization.
        auto fut2 = std::async(std::launch::async, [&] {
            return tr::post("http://LOCALHOST:" + std::to_string(redirector.serverPort()) + "/v1-same", "{}", "Bearer key", 5000);
        });
        QVERIFY(QTest::qWaitFor([&] { return fut2.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 6000));
        const tr::Response r2 = fut2.get();
        QCOMPARE(r2.error, DWORD(0));
        QCOMPARE(r2.status, DWORD(200));
        QVERIFY(sameReq.contains("Authorization: Bearer key"));

        // 3) Cross-origin GET 302 (model download): follows cleanly.
        std::string downloaded;
        auto fut3 = std::async(std::launch::async, [&] {
            return tr::get("http://127.0.0.1:" + std::to_string(redirector.serverPort()) + "/model", 5000, nullptr,
                [&](std::string_view chunk) {
                    downloaded.append(chunk);
                    return true;
                });
        });
        QVERIFY(QTest::qWaitFor([&] { return fut3.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; }, 6000));
        const tr::Response r3 = fut3.get();
        QCOMPARE(r3.error, DWORD(0));
        QCOMPARE(r3.status, DWORD(200));
        QCOMPARE(downloaded, std::string("FILE"));
        QVERIFY(!trapReq.contains("Authorization"));
    }

    void baiduSettingsRequestAndErrors()
    {
        // Only reads its own fields; never inherits legacy apiKey, endpoint, model, region or style.
        tr::Settings empty = tr::settingsFrom(Json::Object {
            {"provider", "baidu"}, {"apiKey", "legacy"}, {"endpoint", "https://example.com/v1"},
            {"model", "gpt-4o-mini"}, {"region", "eastasia"}, {"style", "casual"},
            {"baiduEndpoint", "https://evil.example.com/steal"},
        });
        QCOMPARE(empty.provider, std::string("baidu"));
        QVERIFY(empty.appId.empty());
        QVERIFY(empty.key.empty());
        QVERIFY(empty.endpoint.empty()); // non-loopback baiduEndpoint is ignored
        QVERIFY(empty.model.empty());
        QVERIFY(empty.region.empty());
        QVERIFY(empty.style.empty());
        QVERIFY(tr::needsKey(empty));
        QVERIFY(!tr::chatService(empty));
        QVERIFY(!tr::freeService("baidu"));
        QVERIFY(tr::awaitingKey(empty));
        QCOMPARE(tr::serviceName("baidu", true), std::string("百度翻译"));
        QCOMPARE(tr::serviceName("baidu", false), std::string("Baidu Translate"));
        QCOMPARE(tr::keyPage(empty), std::string("https://fanyi-api.baidu.com/manage/developer"));

        // Missing either APP ID or key counts as awaiting credentials, with specific guidance.
        tr::Settings onlyKey = tr::settingsFrom(Json::Object {{"provider", "baidu"}, {"baiduKey", " secret "}});
        QVERIFY(tr::awaitingKey(onlyKey));
        QCOMPARE(tr::setupRows(empty, true, true)[0].title, std::string("还差百度翻译的 APP ID 和密钥"));
        QCOMPARE(tr::setupRows(onlyKey, true, true)[0].title, std::string("还差百度翻译的 APP ID"));
        QCOMPARE(tr::setupRows(onlyKey, false, true)[0].title, std::string("Baidu Translate needs its APP ID"));
        QVERIFY(tr::setupStatus(empty, true, true).find("APP ID") != std::string::npos);
        QVERIFY(tr::setupStatus(onlyKey, true, true).find("APP ID") != std::string::npos);

        tr::Settings onlyAppId = tr::settingsFrom(Json::Object {{"provider", "baidu"}, {"baiduAppId", " 2015063000000001 "}});
        QVERIFY(tr::awaitingKey(onlyAppId));
        QCOMPARE(tr::setupRows(onlyAppId, true, true)[0].title, std::string("还差百度翻译的密钥"));

        tr::Settings ready = tr::settingsFrom(Json::Object {
            {"provider", "baidu"}, {"baiduAppId", " 2015063000000001 "}, {"baiduKey", " 12345678 "},
            {"baiduEndpoint", "http://127.0.0.1:18080/translate"},
        });
        QVERIFY(!tr::awaitingKey(ready));
        QCOMPARE(ready.appId, std::string("2015063000000001"));
        QCOMPARE(ready.key, std::string("12345678"));
        QCOMPARE(ready.endpoint, std::string("http://127.0.0.1:18080/translate"));

        // Official Baidu MD5 signature test vector.
        QCOMPARE(tr::md5Hex("2015063000000001apple143566028812345678"), std::string("f89f9594663708c1605f3d736d01d2d4"));

        // Request shape, form encoding, language code mapping, and raw-UTF-8 MD5 signing.
        tr::Settings official = ready;
        official.endpoint.clear();
        const auto parseForm = [](const std::string& body) {
            std::map<std::string, std::string> fields;
            std::size_t pos = 0;
            while (pos <= body.size()) {
                const std::size_t amp = std::min(body.find('&', pos), body.size());
                const std::string pair = body.substr(pos, amp - pos);
                const std::size_t eq = pair.find('=');
                if (eq != std::string::npos)
                    fields[pair.substr(0, eq)] = pair.substr(eq + 1);
                pos = amp + 1;
            }
            return fields;
        };
        const tr::Request single = tr::buildRequest(official, "你好 世界", "ja");
        QCOMPARE(single.url, std::string("https://fanyi-api.baidu.com/api/trans/vip/translate"));
        QVERIFY(single.authorization.empty());
        QCOMPARE(single.headers.at("Content-Type"), std::string("application/x-www-form-urlencoded"));
        const auto f1 = parseForm(single.body);
        QCOMPARE(f1.at("q"), std::string("%E4%BD%A0%E5%A5%BD%20%E4%B8%96%E7%95%8C"));
        QCOMPARE(f1.at("from"), std::string("auto"));
        QCOMPARE(f1.at("to"), std::string("jp"));
        QCOMPARE(f1.at("appid"), std::string("2015063000000001"));
        QVERIFY(!f1.at("salt").empty());
        // Sign must hash raw UTF-8 text BEFORE URL-encoding.
        QCOMPARE(f1.at("sign"), tr::md5Hex("2015063000000001你好 世界" + f1.at("salt") + "12345678"));

        // Language mappings for Baidu's non-ISO codes.
        for (const auto& [iso, baiduCode] : std::vector<std::pair<std::string, std::string>> {
                 {"zh", "zh"}, {"en", "en"}, {"ja", "jp"}, {"ko", "kor"}, {"fr", "fra"}, {"es", "spa"},
                 {"ar", "ara"}, {"bg", "bul"}, {"da", "dan"}, {"et", "est"}, {"fi", "fin"}, {"ro", "rom"},
                 {"sl", "slo"}, {"sv", "swe"}, {"vi", "vie"}, {"de", "de"}, {"ru", "ru"},
             }) {
            const auto fields = parseForm(tr::buildRequest(official, "hi", iso).body);
            QCOMPARE(fields.at("to"), baiduCode);
        }

        // Multi-line text (screenshot translation): trimmed lines joined with \n and signed raw.
        const tr::Request multi = tr::buildRequest(official, "  File \n\n  Edit  ", "zh");
        const auto fm = parseForm(multi.body);
        QCOMPARE(fm.at("q"), std::string("File%0AEdit"));
        QCOMPARE(fm.at("sign"), tr::md5Hex("2015063000000001File\nEdit" + fm.at("salt") + "12345678"));

        // Answer parsing: single, multi-line, and error codes.
        const tr::Answer a1 = tr::parseAnswer(official, R"({"from":"en","to":"zh","trans_result":[{"src":"apple","dst":"苹果"}]})", true, 1);
        QVERIFY(a1.ok);
        QCOMPARE(a1.text, std::string("苹果"));
        QCOMPARE(a1.detected, std::string("en"));

        const tr::Answer a2 = tr::parseAnswer(official,
            R"({"from":"en","to":"zh","trans_result":[{"src":"File","dst":"文件"},{"src":"Edit","dst":"编辑\n菜单"}]})", true, 2);
        QVERIFY(a2.ok);
        QCOMPARE(a2.text, std::string("文件\n编辑 菜单"));

        const tr::Answer badSign = tr::parseAnswer(official, R"({"error_code":"54001","error_msg":"Invalid Sign"})", true, 1);
        QVERIFY(!badSign.ok);
        QVERIFY(badSign.setup);
        QVERIFY(badSign.error.find("54001") != std::string::npos);

        const tr::Answer unauth = tr::parseAnswer(official, R"({"error_code":"52003","error_msg":"UNAUTHORIZED USER"})", false, 1);
        QVERIFY(!unauth.ok);
        QVERIFY(unauth.setup);
        QVERIFY(unauth.error.find("52003") != std::string::npos);

        const tr::Answer balance = tr::parseAnswer(official, R"({"error_code":"54004","error_msg":"Account balance is insufficient"})", true, 1);
        QVERIFY(!balance.ok);
        QVERIFY(!balance.setup);
        QVERIFY(balance.error.find("54004") != std::string::npos);

        const tr::Answer ipBan = tr::parseAnswer(official, R"({"error_code":"58000","error_msg":"INVALID_CLIENT_IP"})", true, 1);
        QVERIFY(!ipBan.ok);
        QVERIFY(!ipBan.setup);
        QVERIFY(ipBan.error.find("58000") != std::string::npos);

        // Busy detection for Baidu's HTTP 200 error_code 54003.
        tr::Response rBusy;
        rBusy.status = 200;
        rBusy.body = R"({"error_code":"54003","error_msg":"Access Limit Exceeded"})";
        QVERIFY(tr::busyAnswer(rBusy));
        tr::Response rQuota;
        rQuota.status = 200;
        rQuota.body = R"({"error_code":"54004","error_msg":"Account balance is insufficient"})";
        QVERIFY(!tr::busyAnswer(rQuota));
    }

    void protocolBaiduTranslatesRetriesAndReportsAuthError()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        int requests = 0;
        QByteArray lastHeaders;
        QByteArray lastBody;
        QString mode = u"retry"_s; // "retry" -> 54003 once then ok; "auth" -> 54001
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto input = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input] {
                    input->append(socket->readAll());
                    const int sep = input->indexOf("\r\n\r\n");
                    if (sep < 0)
                        return;
                    const QByteArray hdr = input->left(sep);
                    int contentLen = 0;
                    for (const QByteArray& line : hdr.split('\n')) {
                        if (line.toLower().startsWith("content-length:"))
                            contentLen = line.mid(15).trimmed().toInt();
                    }
                    if (input->size() < sep + 4 + contentLen)
                        return;
                    lastHeaders = hdr;
                    lastBody = input->mid(sep + 4, contentLen);
                    input->clear();
                    ++requests;
                    QByteArray body;
                    if (mode == u"auth"_s)
                        body = R"({"error_code":"54001","error_msg":"Invalid Sign"})";
                    else if (mode == u"retry"_s && requests == 1)
                        body = R"({"error_code":"54003","error_msg":"Access Limit Exceeded"})";
                    else
                        body = R"({"from":"en","to":"zh","trans_result":[{"src":"hello","dst":"你好"}]})";
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                });
            }
        });
        const std::string endpoint = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/translate";
        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted(3000));
        const auto toneCame = [&](const char* tone, std::size_t after) {
            return QTest::qWaitFor([&] {
                for (std::size_t i = after; i < plugin.statuses.size(); ++i)
                    if (plugin.statuses[i]["tone"].toString() == tone)
                        return true;
                return false;
            }, 8000);
        };

        // 1) Only baiduKey set (APP ID missing): does not send a doomed test request.
        plugin.send("initialize", Json::Object {
            {"dataDir", data.path().toStdString()},
            {"locale", "zh"},
            {"capabilities", Json::Object {{"statusLinks", true}}},
            {"settings", Json::Object {
                {"provider", "baidu"}, {"baiduKey", "secret"}, {"baiduEndpoint", endpoint},
                {"localEndpoint", kNoLocalModels},
            }},
        }, 1);
        QVERIFY(plugin.answered(1));
        QCOMPARE(requests, 0);

        // 2) APP ID filled too: auto-test runs, retries 54003 once, then reaches "ok".
        std::size_t seen = plugin.statuses.size();
        plugin.send("settingsChanged", Json::Object {{"settings", Json::Object {
            {"provider", "baidu"}, {"baiduAppId", "20250001"}, {"baiduKey", "secret"}, {"baiduEndpoint", endpoint},
            {"localEndpoint", kNoLocalModels},
        }}});
        QVERIFY(toneCame("ok", seen));
        QCOMPARE(requests, 2);
        QVERIFY(lastHeaders.toLower().contains("content-type: application/x-www-form-urlencoded"));
        QVERIFY(!lastHeaders.toLower().contains("application/json"));
        QVERIFY(lastBody.contains("appid=20250001"));
        QVERIFY(lastBody.contains("q=hello"));

        // 3) Auth error (54001) during query returns a "setup" row opening settings.
        mode = u"auth"_s;
        plugin.send("query", Json::Object {{"queryId", 10}, {"command", "tr"}, {"source", "command"}, {"acceptPartial", true}, {"text", "world"}}, 2);
        QVERIFY(plugin.answered(2));
        const Json first = plugin.item(2, 0);
        QCOMPARE(first["id"].toString(), std::string("setup"));
        QCOMPARE(first["open"]["url"].toString(), std::string("winshun:settings"));

        plugin.send("shutdown", Json::Object {}, 99);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }

    // Concurrent command queries (e.g. screenshot translation batches / per-block fallback)
    // must not cancel each other, and repeated identical command queries hit the LRU cache.
    void concurrentCommandQueriesAndCache()
    {
        int requests = 0;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, buf, &requests] {
                    buf->append(socket->readAll());
                    const int sep = buf->indexOf("\r\n\r\n");
                    if (sep < 0)
                        return;
                    const QByteArray raw = *buf;
                    const int clPos = raw.toLower().indexOf("content-length:");
                    int need = 0;
                    if (clPos >= 0 && clPos < sep) {
                        const int end = raw.indexOf("\r\n", clPos);
                        need = raw.mid(clPos + 15, end - clPos - 15).trimmed().toInt();
                    }
                    if (raw.size() - (sep + 4) < need)
                        return;
                    const QByteArray reqBody = raw.mid(sep + 4, need);
                    ++requests;
                    const QByteArray answer = reqBody.contains("alpha") ? QByteArray("阿尔法") : QByteArray("贝塔");
                    const QByteArray body = "{\"choices\":[{\"message\":{\"content\":\"" + answer + "\"}}]}";
                    // Delay replies slightly so two concurrent command requests genuinely overlap in flight.
                    QTimer::singleShot(120, socket, [socket, body] {
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                            + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    });
                });
            }
        });

        QTemporaryDir data;
        QVERIFY(data.isValid());
        Runner plugin;
        QVERIFY(plugin.process.waitForStarted(3000));
        const std::string endpoint = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1";
        plugin.send("initialize", Json::Object {
            {"dataDir", data.path().toStdString()},
            {"locale", "zh"},
            {"settings", Json::Object {{"provider", "openai"}, {"endpoint", endpoint}, {"model", "mock"}, {"localEndpoint", kNoLocalModels}}},
        }, 1);
        QVERIFY(plugin.answered(1));

        // Fire two command queries back-to-back without waiting for the first to finish.
        plugin.send("query", Json::Object {{"queryId", 20}, {"command", "tr"}, {"source", "command"}, {"text", "alpha"}}, 2);
        plugin.send("query", Json::Object {{"queryId", 21}, {"command", "tr"}, {"source", "command"}, {"text", "beta"}}, 3);
        QVERIFY(plugin.answered(2, 5000));
        QVERIFY(plugin.answered(3, 5000));
        QCOMPARE(QString::fromStdString(plugin.item(2, 0)["copy"].toString()), u"阿尔法"_s);
        QCOMPARE(QString::fromStdString(plugin.item(3, 0)["copy"].toString()), u"贝塔"_s);
        QCOMPARE(requests, 2);

        // Repeat the exact same query: served immediately from the command LRU cache (0 extra HTTP calls).
        plugin.send("query", Json::Object {{"queryId", 22}, {"command", "tr"}, {"source", "command"}, {"text", "alpha"}}, 4);
        QVERIFY(plugin.answered(4, 3000));
        QCOMPARE(QString::fromStdString(plugin.item(4, 0)["copy"].toString()), u"阿尔法"_s);
        QCOMPARE(requests, 2);

        plugin.send("shutdown", Json::Object {}, 99);
        QVERIFY(QTest::qWaitFor([&] { return plugin.process.state() == QProcess::NotRunning; }));
    }
};

QTEST_GUILESS_MAIN(TestTranslate)
#include "tst_translate.moc"
