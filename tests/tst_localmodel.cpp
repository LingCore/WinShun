// The pieces of the local models plugin (src/localmodel-plugin, wslocalmodel)
// without a model: what a .gguf file says about itself, the recommended
// models against the manifest, how llama-server is started and what its
// log says, the relay on 127.0.0.1 (passed on, refused, answered itself),
// the engine's answer when no model can be used, and a download that breaks
// off and goes on. Every server here is a small one of the test's own.

#include "Catalog.h"
#include "Download.h"
#include "Engine.h"
#include "LlamaServer.h"
#include "Relay.h"

#include "winshun.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <winioctl.h>

#include <atomic>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>

using namespace Qt::StringLiterals;
using winshun::Json;

namespace {

// ---- a GGUF file of the test's own --------------------------------------------

class Gguf {
public:
    Gguf& string(const std::string& key, const std::string& value)
    {
        head(key, 8);
        text(value);
        ++m_keys;
        return *this;
    }
    Gguf& u32(const std::string& key, std::uint32_t value)
    {
        head(key, 4);
        raw(value);
        ++m_keys;
        return *this;
    }
    Gguf& f32(const std::string& key, float value)
    {
        head(key, 6);
        raw(value);
        ++m_keys;
        return *this;
    }
    Gguf& strings(const std::string& key, const std::vector<std::string>& values)
    {
        head(key, 9);
        raw(std::uint32_t(8));
        raw(std::uint64_t(values.size()));
        for (const std::string& v : values)
            text(v);
        ++m_keys;
        return *this;
    }
    std::string bytes() const
    {
        std::string out = "GGUF";
        const auto put = [&](auto v) { out.append(reinterpret_cast<const char*>(&v), sizeof v); };
        put(std::uint32_t(3));
        put(std::uint64_t(0)); // tensors
        put(std::uint64_t(m_keys));
        return out + m_body;
    }
    void write(const std::filesystem::path& file, std::size_t cut = 0) const
    {
        std::string b = bytes();
        if (cut)
            b.resize(b.size() - cut);
        std::ofstream(file, std::ios::binary).write(b.data(), static_cast<std::streamsize>(b.size()));
    }

private:
    template <class T>
    void raw(T v) { m_body.append(reinterpret_cast<const char*>(&v), sizeof v); }
    void text(const std::string& s)
    {
        raw(std::uint64_t(s.size()));
        m_body += s;
    }
    void head(const std::string& key, std::uint32_t type)
    {
        text(key);
        raw(type);
    }
    std::string m_body;
    std::uint64_t m_keys = 0;
};

// ---- sockets ----------------------------------------------------------------------

struct Sock {
    SOCKET s = INVALID_SOCKET;
    explicit Sock(SOCKET socket = INVALID_SOCKET) : s(socket) {}
    Sock(Sock&& o) noexcept : s(std::exchange(o.s, INVALID_SOCKET)) {}
    ~Sock()
    {
        if (s != INVALID_SOCKET)
            ::closesocket(s);
    }
};

int portOf(SOCKET s)
{
    sockaddr_in a {};
    int size = sizeof a;
    ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &size);
    return ntohs(a.sin_port);
}

Sock listener()
{
    Sock l(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(l.s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    ::listen(l.s, 8);
    return l;
}

bool sendText(SOCKET s, const std::string& text)
{
    return ::send(s, text.data(), static_cast<int>(text.size()), 0) == static_cast<int>(text.size());
}

// One request: its head, then as much body as Content-Length says.
std::string readRequest(SOCKET s)
{
    std::string in;
    char buffer[8192];
    std::size_t end = std::string::npos;
    while ((end = in.find("\r\n\r\n")) == std::string::npos) {
        const int n = ::recv(s, buffer, sizeof buffer, 0);
        if (n <= 0)
            return in;
        in.append(buffer, static_cast<std::size_t>(n));
    }
    std::size_t length = 0;
    std::string lower = in.substr(0, end);
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (const std::size_t at = lower.find("content-length:"); at != std::string::npos)
        length = std::stoul(lower.substr(at + 15));
    while (in.size() < end + 4 + length) {
        const int n = ::recv(s, buffer, sizeof buffer, 0);
        if (n <= 0)
            break;
        in.append(buffer, static_cast<std::size_t>(n));
    }
    return in;
}

std::string readAll(SOCKET s)
{
    std::string in;
    char buffer[8192];
    for (int n; (n = ::recv(s, buffer, sizeof buffer, 0)) > 0;)
        in.append(buffer, static_cast<std::size_t>(n));
    return in;
}

// Sends `request` to 127.0.0.1:port and reads until the other end closes.
std::string roundTrip(int port, const std::string& request)
{
    Sock c(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const DWORD timeout = 10000;
    ::setsockopt(c.s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    if (::connect(c.s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || !sendText(c.s, request))
        return {};
    return readAll(c.s);
}

// A server answering each connection with `handler` on a thread of its own.
class Server {
public:
    using Handler = std::function<void(SOCKET client, const std::string& request)>;
    explicit Server(Handler handler) : m_listener(listener()), m_handler(std::move(handler))
    {
        m_port = portOf(m_listener.s);
        m_thread = std::thread([this] {
            for (;;) {
                Sock client(::accept(m_listener.s, nullptr, nullptr));
                if (client.s == INVALID_SOCKET || m_stop)
                    return;
                const std::string request = readRequest(client.s);
                {
                    const std::lock_guard lock(m_mutex);
                    m_requests.push_back(request);
                }
                m_handler(client.s, request);
                ::shutdown(client.s, SD_SEND);
            }
        });
    }
    ~Server()
    {
        m_stop = true;
        ::closesocket(std::exchange(m_listener.s, INVALID_SOCKET));
        m_thread.join();
    }
    int port() const { return m_port; }
    std::vector<std::string> requests()
    {
        const std::lock_guard lock(m_mutex);
        return m_requests;
    }

private:
    Sock m_listener;
    Handler m_handler;
    int m_port = 0;
    std::atomic_bool m_stop = false;
    std::thread m_thread;
    std::mutex m_mutex;
    std::vector<std::string> m_requests;
};

int statusOf(const std::string& response)
{
    return response.size() > 12 ? std::atoi(response.c_str() + 9) : -1;
}

std::string bodyOf(const std::string& response)
{
    const std::size_t at = response.find("\r\n\r\n");
    return at == std::string::npos ? std::string() : response.substr(at + 4);
}

std::string sha256Hex(const std::string& data)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    ::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    unsigned char digest[32] {};
    ::BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()), digest, 32);
    ::BCryptCloseAlgorithmProvider(alg, 0);
    std::string hex;
    for (unsigned char b : digest) {
        static constexpr char kDigits[] = "0123456789abcdef";
        hex += kDigits[b >> 4];
        hex += kDigits[b & 15];
    }
    return hex;
}

std::filesystem::path pathOf(const QString& s) { return std::filesystem::path(s.toStdWString()); }

std::string readFile(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string pattern(std::size_t size)
{
    std::string data(size, '\0');
    for (std::size_t i = 0; i < size; ++i)
        data[i] = static_cast<char>((i * 2654435761u) >> 13);
    return data;
}

// A file served in ranges as ModelScope's CDN serves it (206 with
// Content-Range), with ways to misbehave.
struct Pieces {
    static constexpr std::uint64_t kPiece = 256 << 10;
    static constexpr int kCount = 6; // the file is five and a half pieces
    std::string data = pattern(kPiece * 5 + kPiece / 2);
    lm::DownloadTuning tuning {kPiece, 3};
    std::atomic_int served = 0;
    int breakRequest = 0; // that request (1-based) sends half its bytes and breaks off
    std::atomic_int stallAfter = 0; // the requests after this many wait 800 ms first
    bool ranges = true; // false: the whole file whatever is asked
    Server server {[this](SOCKET client, const std::string& request) { serve(client, request); }}; // last: the rest is ready first

    std::string url() const { return "http://127.0.0.1:" + std::to_string(server.port()) + "/m.gguf"; }

    void serve(SOCKET client, const std::string& request)
    {
        const int n = ++served;
        std::size_t from = 0;
        std::size_t to = data.size() - 1;
        const std::size_t at = request.find("Range: bytes=");
        const bool ranged = ranges && at != std::string::npos;
        if (ranged) {
            from = std::stoul(request.substr(at + 13));
            to = std::min(to, static_cast<std::size_t>(std::stoul(request.substr(request.find('-', at + 13) + 1))));
        }
        if (stallAfter && n > stallAfter)
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
        const std::string body = data.substr(from, to - from + 1);
        sendText(client, (ranged ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/"
                                     + std::to_string(data.size()) + "\r\n"
                                 : std::string("HTTP/1.1 200 OK\r\n"))
                + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n");
        if (n == breakRequest) {
            sendText(client, body.substr(0, body.size() / 2));
            ::shutdown(client, SD_BOTH);
            return;
        }
        sendText(client, body);
    }
};

// ---- a llama-server of the test's own ------------------------------------------

// The test program started by LlamaServer itself (its program is the test's
// own file). The model's file name says how it behaves:
//   stuck-on-gpu  never answers unless started with --device none
//   never         never answers
//   stuck-at-start  as stuck-on-gpu, but before it gets to the model
//   driver-hangs  as llama-server with a graphics driver that hangs: never gets
//                 to the model where it finds the Vulkan backend, beside itself
//                 or in its current folder, whatever --device says
//   crash-on-gpu  exits 0xC0000005 after an info line when the Vulkan backend
//                 is there, as a driver crash during common_params_fit_impl (#861)
//   crash-always  exits 0xC0000005 after an info line on GPU and CPU alike
//   bad-model     prints a corrupt-file error and exits 1
//   slow-start    503 to /health until it has been asked sixteen times
int fakeLlamaServer(const QStringList& args)
{
    const auto after = [&](const QString& name) { return args.value(args.indexOf(name) + 1); };
    const QString how = QFileInfo(after(u"--model"_s)).completeBaseName();
    const bool hasVulkan = QFile::exists(u"ggml-vulkan.dll"_s)
        || QFile::exists(QCoreApplication::applicationDirPath() + u"/ggml-vulkan.dll"_s);
    const bool gpu = (how == u"driver-hangs" || how == u"crash-on-gpu") ? hasVulkan : after(u"--device"_s) != u"none";
    if ((how == u"crash-on-gpu" && gpu) || how == u"crash-always") {
        std::fputs("0.00.254.863 I common_params_fit_impl: getting device memory data for initial parameters:\n", stderr);
        std::fflush(stderr);
        ::ExitProcess(0xC0000005ul);
    }
    if (how == u"bad-model") {
        std::fputs("llama_model_load: error loading model: invalid magic\n", stderr);
        std::fflush(stderr);
        return 1;
    }
    std::fputs((how == u"stuck-at-start" || how == u"driver-hangs") && gpu ? "llama_server: initializing ...\n" : "load_tensors: loading model tensors\n", stderr);
    std::fflush(stderr);
    if (how == u"never" || ((how.startsWith(u"stuck-") || how == u"driver-hangs") && gpu))
        ::Sleep(INFINITE);
    WSADATA wsa {};
    ::WSAStartup(MAKEWORD(2, 2), &wsa);
    Sock server(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(static_cast<u_short>(after(u"--port"_s).toUShort()));
    if (::bind(server.s, reinterpret_cast<sockaddr*>(&a), sizeof a) || ::listen(server.s, 8))
        return 1;
    for (int asked = 1;; ++asked) {
        Sock client(::accept(server.s, nullptr, nullptr));
        if (client.s == INVALID_SOCKET)
            return 1;
        readRequest(client.s);
        const bool ready = how != u"slow-start" || asked >= 16;
        sendText(client.s, std::string(ready ? "HTTP/1.1 200 OK" : "HTTP/1.1 503 Service Unavailable")
                + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        ::shutdown(client.s, SD_SEND);
    }
}

// Freezes a process for a while, as a computer gone to sleep would.
int freeze(DWORD pid, DWORD afterMs, DWORD forMs)
{
    using Call = LONG(NTAPI*)(HANDLE);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    const auto suspend = reinterpret_cast<Call>(::GetProcAddress(ntdll, "NtSuspendProcess"));
    const auto resume = reinterpret_cast<Call>(::GetProcAddress(ntdll, "NtResumeProcess"));
    const HANDLE process = ::OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, pid);
    if (!suspend || !resume || !process)
        return 1;
    ::Sleep(afterMs);
    const bool frozen = suspend(process) >= 0;
    ::Sleep(forMs);
    resume(process);
    ::CloseHandle(process);
    return frozen ? 0 : 1;
}

// A model that "loads" through the fake server above, in two seconds at most.
lm::EngineConfig fakeModel(const QTemporaryDir& dir, const char* how)
{
    lm::EngineConfig config;
    config.program = pathOf(QCoreApplication::applicationFilePath());
    config.log = pathOf(dir.filePath(u"server.log"_s));
    config.model = pathOf(dir.filePath(QString::fromLatin1(how) + u".gguf"_s));
    config.alias = how;
    config.loadTimeoutMs = 2000;
    return config;
}

} // namespace

class TestLocalModel : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        WSADATA wsa {};
        QCOMPARE(::WSAStartup(MAKEWORD(2, 2), &wsa), 0);
    }
    void cleanupTestCase() { ::WSACleanup(); }

    void chatBesideSelectedModel()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto file = dir.filePath(u"personal-chat.gguf"_s);
        Gguf().string("general.architecture", "qwen3").write(pathOf(file));
        const int port = portOf(listener().s);
        QProcess plugin;
        plugin.start(QStringLiteral(WINSHUN_LOCALMODEL_EXE), {});
        QVERIFY(plugin.waitForStarted());
        const auto send = [&](const Json& message) {
            plugin.write(QByteArray::fromStdString(message.dump()) + '\n');
        };
        const auto next = [&](const char* method, int id = -1) -> Json {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 5000) {
                if (!plugin.canReadLine() && !plugin.waitForReadyRead(100))
                    continue;
                if (plugin.canReadLine()) {
                    const auto msg = Json::parse(plugin.readLine().toStdString());
                    if (msg && (id >= 0 ? (*msg)["id"].toInt(-1) == id : (*msg)["method"].toString() == method))
                        return id >= 0 ? (*msg)["result"] : (*msg)["params"];
                }
            }
            return {};
        };
        Json::Object settings {{"port", port}};
        send(Json::Object {{"id", 1}, {"method", "initialize"}, {"params", Json::Object {{"locale", "zh"},
            {"dataDir", dir.path().toStdString()}, {"settings", settings},
            {"capabilities", Json::Object {{"statusChoiceAction", true}, {"statusLinks", true}}}}}});
        const Json missing = next("winshun/status");
        QCOMPARE(missing["choiceAction"]["title"].toString(), std::string("下载模型并开始对话"));
        QCOMPARE(missing["choiceAction"]["value"].toString(), std::string("qwen3.5-2b"));
        QCOMPARE(missing["actions"].toArray().size(), 1u);
        QCOMPARE(missing["actions"].toArray().front()["id"].toString(), std::string("download"));
        const auto choose = [&](const char* model) {
            settings["model"] = model;
            settings["modelFile"] = file.toStdString();
            send(Json::Object {{"method", "settingsChanged"}, {"params", Json::Object {{"settings", settings}}}});
            return next("winshun/status");
        };
        const Json translation = choose("hy-mt1.5-1.8b");
        QVERIFY(!translation.isNull());
        QVERIFY(!translation.has("choiceAction"));
        const auto click = [&](const Json& action, int id) {
            send(Json::Object {{"id", id}, {"method", "action"},
                {"params", Json::Object {{"trigger", "status"}, {"action", action["id"]}}}});
            return next("", id)["effects"];
        };
        const Json stale = click(missing["choiceAction"], 2);
        QVERIFY(stale.isArray() && stale.toArray().empty());
        const Json ready = choose("file")["choiceAction"];
        QCOMPARE(ready["key"].toString(), std::string("model"));
        QCOMPARE(ready["title"].toString(), std::string("开始对话"));
        const Json effects = click(ready, 3);
        QCOMPARE(effects.toArray().size(), 1u);
        QCOMPARE(effects.toArray().front()["url"].toString(), "http://127.0.0.1:" + std::to_string(port) + "/");

        // An unwritable download destination: exercise the real worker's delayed reply offline.
        QFile obstruction(dir.filePath(u"models"_s));
        QVERIFY(obstruction.open(QIODevice::WriteOnly));
        obstruction.close();
        const Json download = choose("qwen3.5-2b")["choiceAction"];
        QCOMPARE(download["id"].toString(), missing["choiceAction"]["id"].toString());
        const Json failed = click(download, 4);
        QVERIFY(failed.isArray() && failed.toArray().empty());
        send(Json::Object {{"id", 5}, {"method", "shutdown"}});
        QVERIFY(plugin.waitForFinished());
    }

    void chatModel()
    {
        QTemporaryDir dir;
        const auto file = pathOf(dir.filePath(u"Qwen3-4B-Instruct-Q4_K_M.gguf"_s));
        Gguf()
            .string("general.architecture", "qwen3")
            .string("general.name", "Qwen3 4B Instruct")
            .u32("general.file_type", 15)
            .u32("qwen3.context_length", 40960)
            .f32("qwen3.rope.freq_base", 1e6f)
            .strings("tokenizer.ggml.tokens", {"a", "b", "c"})
            .write(file);
        const lm::ModelInfo info = lm::readModel(file, true);
        QVERIFY2(info.error.empty(), info.error.c_str());
        QCOMPARE(info.architecture, std::string("qwen3"));
        QCOMPARE(info.name, std::string("Qwen3 4B Instruct"));
        QCOMPARE(info.quantization, std::string("Q4_K_M"));
        QCOMPARE(info.contextLength, std::uint64_t(40960));
        QVERIFY(!info.embedding);
        QVERIFY(lm::describe(info).starts_with("Qwen3 4B Instruct · Q4_K_M · "));
    }

    void nameFromTheFile()
    {
        // No general.name: the file's own name, in its Unicode (not the ANSI code page).
        QTemporaryDir dir;
        const auto file = pathOf(dir.filePath(u"翻译模型-Q8.gguf"_s));
        Gguf().string("general.architecture", "llama").u32("general.file_type", 7).write(file);
        const lm::ModelInfo info = lm::readModel(file, true);
        QVERIFY2(info.error.empty(), info.error.c_str());
        QCOMPARE(QString::fromStdString(info.name), u"翻译模型-Q8"_s);
        QCOMPARE(info.quantization, std::string("Q8_0"));
    }

    void notAChatModel()
    {
        QTemporaryDir dir;
        const auto embedding = pathOf(dir.filePath(u"e.gguf"_s));
        Gguf().string("general.architecture", "qwen3").u32("qwen3.pooling_type", 3).write(embedding);
        QVERIFY(lm::readModel(embedding, true).embedding);
        const auto bert = pathOf(dir.filePath(u"b.gguf"_s));
        Gguf().string("general.architecture", "bert").write(bert);
        QVERIFY(lm::readModel(bert, true).embedding);

        const auto mmproj = pathOf(dir.filePath(u"mmproj.gguf"_s));
        Gguf().string("general.architecture", "clip").string("general.type", "mmproj").write(mmproj);
        QVERIFY(lm::readModel(mmproj, true).error.find("mmproj") != std::string::npos);
        const auto lora = pathOf(dir.filePath(u"lora.gguf"_s));
        Gguf().string("general.architecture", "llama").string("general.type", "adapter").write(lora);
        QVERIFY(lm::readModel(lora, false).error.find("LoRA") != std::string::npos);
    }

    void brokenFiles()
    {
        QTemporaryDir dir;
        QVERIFY(lm::readModel(pathOf(dir.filePath(u"missing.gguf"_s)), true).error == "找不到模型文件");
        const auto text = pathOf(dir.filePath(u"a.gguf"_s));
        std::ofstream(text) << "not a model at all";
        QVERIFY(lm::readModel(text, true).error.starts_with("这不是 GGUF"));
        const auto cut = pathOf(dir.filePath(u"cut.gguf"_s));
        Gguf().string("general.architecture", "qwen3").string("general.name", "Cut short").write(cut, 4);
        QCOMPARE(lm::readModel(cut, false).error, std::string("The model file is incomplete"));
        const auto none = pathOf(dir.filePath(u"none.gguf"_s));
        Gguf().string("general.name", "No architecture").write(none);
        QVERIFY(lm::readModel(none, true).error.find("general.architecture") != std::string::npos);
    }

    void sizesAndQuantizations()
    {
        QCOMPARE(lm::sizeText(1280835840), std::string("1.2 GB"));
        QCOMPARE(lm::sizeText(512ull << 20), std::string("512 MB"));
        QCOMPARE(lm::quantizationName(1), std::string("F16"));
        QCOMPARE(lm::quantizationName(2), std::string("Q4_0"));
        QCOMPARE(lm::quantizationName(17), std::string("Q5_K_M"));
        QCOMPARE(lm::quantizationName(18), std::string("Q6_K"));
        QVERIFY(lm::quantizationName(9999).empty());
    }

    // The manifest's choices are the catalog's models and "file"; every
    // download is pinned (a revision, a size and a SHA-256) on ModelScope.
    void catalogAndManifest()
    {
        std::ifstream in(pathOf(QString::fromUtf8(WINSHUN_LOCALMODEL_MANIFEST))); // UTF-8: a path with Chinese in it
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto manifest = Json::parse(text);
        QVERIFY(manifest);
        // [0] the chat models ("model"), [1] the embedding models ("embedModel").
        std::vector<std::string> choices[2];
        std::string fallback[2];
        for (const Json& s : (*manifest)["settings"].toArray()) {
            const std::string key = s["key"].toString();
            if (key == "model" || key == "embedModel") {
                const int kind = key == "embedModel";
                fallback[kind] = s["default"].toString();
                for (const Json& o : s["options"].toArray())
                    choices[kind].push_back(o["value"].toString());
            }
            if (key == "port")
                QCOMPARE(s["default"].toInt(), static_cast<long long>(lm::kDefaultPort));
            // A file of one's own is asked for only when that is the choice.
            if (key == "modelFile" || key == "embedFile") {
                const Json::Array& when = s["showWhen"][key == "modelFile" ? "model" : "embedModel"].toArray();
                QCOMPARE(when.size(), std::size_t(1));
                QCOMPARE(when.front().toString(), std::string("file"));
            }
        }
        for (const int kind : {0, 1}) {
            const lm::Recommended* r = lm::findRecommended(fallback[kind]);
            QVERIFY(r);
            QCOMPARE(r->embedding, kind == 1);
        }
        std::vector<std::string> expected[2];
        for (const lm::Recommended& r : lm::recommended()) {
            expected[r.embedding].emplace_back(r.id);
            QVERIFY(!(r.embedding && r.translationOnly));
            QVERIFY(r.url.starts_with("https://www.modelscope.cn/models/"));
            QVERIFY2(r.url.find("/resolve/") != std::string_view::npos && r.url.find("/master/") == std::string_view::npos,
                "pinned to a revision, not master");
            QVERIFY(r.url.ends_with(r.file));
            QVERIFY(r.file.ends_with(".gguf"));
            QCOMPARE(r.sha256.size(), std::size_t(64));
            QVERIFY(r.size > (500ull << 20));
            // The translation plugin tells a translation model by its name.
            QCOMPARE(r.translationOnly, lm::translationOnlyName(r.id));
        }
        for (const int kind : {0, 1}) {
            expected[kind].emplace_back("file");
            QCOMPARE(choices[kind], expected[kind]);
        }
        QVERIFY(!lm::findRecommended("file"));
        // The translation models offer no chat page: the recommended one by
        // the catalog, one's own by its name.
        QVERIFY(lm::findRecommended("hy-mt1.5-1.8b")->translationOnly);
        QVERIFY(lm::findRecommended("hy-mt1.5-7b")->translationOnly);
        QVERIFY(!lm::findRecommended("qwen3.5-2b")->translationOnly);
        QVERIFY(!lm::findRecommended("qwen3.5-9b")->translationOnly);
        QVERIFY(lm::findRecommended("qwen3-embedding-4b")->embedding);
        QVERIFY(lm::translationOnlyName("HY-MT1.5-7B-Q4_K_M"));
        QVERIFY(lm::translationOnlyName("hunyuan-mt-7b"));
        QVERIFY(!lm::translationOnlyName("qwen3.5-2b-instruct"));
    }

    // 删除没在用的模型: the recommended models' files (whole or partly
    // downloaded) other than the ones in use, and nothing else; a sparse
    // .part counts what came, not its size.
    void leftoversAreTheModelsNotInUse()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path folder = pathOf(dir.path());
        const auto write = [&](const std::wstring& name, std::size_t bytes) {
            std::ofstream(folder / name, std::ios::binary) << std::string(bytes, 'x');
        };
        write(L"Qwen3.5-2B-Q4_K_M.gguf", 10); // in use
        write(L"Qwen3-Embedding-0.6B-Q8_0.gguf", 10); // in use
        write(L"Qwen3.5-4B-Q4_K_M.gguf", 4096);
        write(L"HY-MT1.5-7B-Q4_K_M.gguf.part.map", 100);
        write(L"mine.gguf", 10); // the user's own: never
        // A .part of 1 GB with nothing in it yet: sparse, as a download leaves it.
        const std::filesystem::path part = folder / L"HY-MT1.5-7B-Q4_K_M.gguf.part";
        {
            const HANDLE file = ::CreateFileW(part.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            QVERIFY(file != INVALID_HANDLE_VALUE);
            DWORD returned = 0;
            QVERIFY(::DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr));
            LARGE_INTEGER size {};
            size.QuadPart = 1ll << 30;
            QVERIFY(::SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && ::SetEndOfFile(file));
            ::CloseHandle(file);
        }
        const std::vector<std::string> inUse {"qwen3.5-2b", "qwen3-embedding-0.6b"};
        const std::vector<lm::Leftover> found = lm::leftovers(folder, inUse);
        QCOMPARE(found.size(), std::size_t(2));
        QCOMPARE(std::string(found[0].model->id), std::string("qwen3.5-4b"));
        QCOMPARE(found[0].files.size(), std::size_t(1));
        QCOMPARE(found[0].bytes, std::uint64_t(4096));
        QCOMPARE(std::string(found[1].model->id), std::string("hy-mt1.5-7b"));
        QCOMPARE(found[1].files.size(), std::size_t(2));
        QVERIFY2(found[1].bytes < (1ull << 20), std::to_string(found[1].bytes).c_str()); // the sparse .part: its clusters

        for (const lm::Leftover& l : found)
            QVERIFY(lm::removeLeftover(l));
        QVERIFY(lm::leftovers(folder, inUse).empty());
        for (const wchar_t* kept : {L"Qwen3.5-2B-Q4_K_M.gguf", L"Qwen3-Embedding-0.6B-Q8_0.gguf", L"mine.gguf"})
            QVERIFY(std::filesystem::exists(folder / kept));

        // A file held open (a model loaded) stays, and says so.
        write(L"Qwen3.5-9B-Q4_K_M.gguf", 10);
        const std::vector<lm::Leftover> held = lm::leftovers(folder, inUse);
        QCOMPARE(held.size(), std::size_t(1));
        const HANDLE open = ::CreateFileW((folder / L"Qwen3.5-9B-Q4_K_M.gguf").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(open != INVALID_HANDLE_VALUE);
        QVERIFY(!lm::removeLeftover(held[0]));
        ::CloseHandle(open);
        QVERIFY(lm::removeLeftover(held[0]));
    }

    void launchArguments()
    {
        lm::Launch launch {L"C:\\Program Files\\x\\llama-server.exe", L"D:\\模型 文件\\m.gguf", "qwen3.5-2b", true, 8192, 40123};
        const std::vector<std::wstring> args = lm::arguments(launch);
        const auto after = [&](const wchar_t* name) {
            const auto it = std::ranges::find(args, std::wstring(name));
            return it == args.end() || it + 1 == args.end() ? std::wstring() : *(it + 1);
        };
        QCOMPARE(after(L"--host"), std::wstring(L"127.0.0.1"));
        QCOMPARE(after(L"--port"), std::wstring(L"40123"));
        QCOMPARE(after(L"--model"), std::wstring(L"D:\\模型 文件\\m.gguf"));
        QCOMPARE(after(L"--alias"), std::wstring(L"qwen3.5-2b"));
        QCOMPARE(after(L"--ctx-size"), std::wstring(L"8192"));
        QVERIFY(std::ranges::find(args, std::wstring(L"--offline")) != args.end());
        QCOMPARE(after(L"--cache-ram"), std::wstring(L"0")); // no prompt cache of up to 8 GB
        QCOMPARE(after(L"--ctx-checkpoints"), std::wstring(L"2"));
        QCOMPARE(after(L"-lv"), std::wstring(L"4")); // the device and offload lines come at 4
        QVERIFY(std::ranges::find(args, std::wstring(L"--device")) == args.end());
        QVERIFY(std::ranges::find(args, std::wstring(L"--embedding")) == args.end());
        {
            // An embedding model: a text goes in one batch, a slot's context long.
            lm::Launch embedding = launch;
            embedding.embedding = true;
            const std::vector<std::wstring> with = lm::arguments(embedding);
            const auto value = [&](const wchar_t* name) { return *(std::ranges::find(with, std::wstring(name)) + 1); };
            QVERIFY(std::ranges::find(with, std::wstring(L"--embedding")) != with.end());
            QCOMPARE(value(L"--batch-size"), std::wstring(L"4096"));
            QCOMPARE(value(L"--ubatch-size"), std::wstring(L"4096"));
        }
        launch.gpu = false;
        QCOMPARE(after(L"--device"), std::wstring());
        QCOMPARE(lm::arguments(launch).back(), std::wstring(L"none"));
        const std::wstring line = lm::commandLine(launch);
        QVERIFY(line.starts_with(L"\"C:\\Program Files\\x\\llama-server.exe\" "));
        QVERIFY(line.find(L"\"D:\\模型 文件\\m.gguf\"") != std::wstring::npos);
    }

    void logLines()
    {
        lm::LogFacts facts;
        lm::readLogLine("llama_model_load_from_file_impl: using device Vulkan0 (NVIDIA GeForce RTX 4060 Laptop GPU) (0000:01:00.0) - 7069 MiB free", facts);
        lm::readLogLine("load_tensors: offloaded 25/25 layers to GPU", facts);
        QCOMPARE(facts.device, std::string("NVIDIA GeForce RTX 4060 Laptop GPU"));
        QCOMPARE(facts.offloaded, 25);
        QCOMPARE(facts.layers, 25);
        // As b12359 writes them at -lv 4: the time and the level first.
        lm::LogFacts timed;
        lm::readLogLine("0.00.548.074 I llama_prepare_model_devices: using device Vulkan0 (NVIDIA GeForce RTX 4060 Laptop GPU) (0000:01:00.0) - 7186 MiB free", timed);
        lm::readLogLine("0.01.293.893 I load_tensors: offloaded 25/25 layers to GPU", timed);
        QCOMPARE(timed.device, std::string("NVIDIA GeForce RTX 4060 Laptop GPU"));
        QCOMPARE(timed.offloaded, 25);

        const auto unknown = lm::failureText({"llama_model_load: error loading model: error loading model architecture: unknown model architecture: 'futurenet'"}, 1, true, true);
        QVERIFY2(unknown.find("futurenet") != std::string::npos && unknown.find("不认识") != std::string::npos, unknown.c_str());
        const auto memory = lm::failureText({"ggml_vulkan: Device memory allocation of size 2147483648 failed.", "ErrorOutOfDeviceMemory"}, 1, true, true);
        QVERIFY2(memory.find("显存") != std::string::npos, memory.c_str());
        const auto oomCode = lm::failureText({"0.00.254.863 I common_params_fit_impl: getting device memory data for initial parameters:"}, 0xC0000017ul, false, true);
        QVERIFY2(oomCode.find("内存不够") != std::string::npos, oomCode.c_str());
        const auto missingDll = lm::failureText({}, 0xC0000135ul, true, true);
        QVERIFY2(missingDll.find("0xC0000135") != std::string::npos && missingDll.find("重新安装") != std::string::npos, missingDll.c_str());
        const auto illegalInsn = lm::failureText({}, 0xC000001Dul, false, true);
        QVERIFY2(illegalInsn.find("0xC000001D") != std::string::npos && illegalInsn.find("WinShun-diagnostics.zip") != std::string::npos, illegalInsn.c_str());
        const auto crash = lm::failureText({"0.00.254.863 I common_params_fit_impl: getting device memory data for initial parameters:"}, 0xC0000005ul, false, true);
        QVERIFY2(crash.find("0xC0000005") != std::string::npos && crash.find("common_params_fit_impl") != std::string::npos
                && crash.find("WinShun-diagnostics.zip") != std::string::npos,
            crash.c_str());
        QCOMPARE(lm::failureText({"main: something else went wrong"}, 0, false, false),
            std::string("The model did not load (main: something else went wrong)"));
        QCOMPARE(lm::failureText({}, 0, false, true), std::string("模型没能加载"));
        // Long UTF-8 line is truncated on a character boundary, never splitting a multi-byte sequence.
        const std::string longZh(60, 'a');
        const auto trimmed = lm::failureText({longZh + "中文路径测试中文路径测试中文路径测试中文路径测试中文路径测试中文路径测试中文路径测试中文路径测试"}, 0, false, true);
        QVERIFY2(QString::fromUtf8(trimmed.data(), static_cast<qsizetype>(trimmed.size())).toUtf8().toStdString() == trimmed, "valid UTF-8");

        // Ended by itself after loading: the job's memory limit (STATUS_NO_MEMORY), a crash.
        const auto noMemory = lm::stoppedText({"0.05.008.092 I slot launch_slot_: id  0 | task 0 | processing task"}, 0xC0000017ul, true, true);
        QVERIFY2(noMemory.find("显存或内存不够") != std::string::npos, noMemory.c_str());
        QVERIFY2(lm::stoppedText({"std::bad_alloc"}, 0xE06D7363ul, false, false).find("not enough memory") != std::string::npos, "bad_alloc");
        QCOMPARE(lm::stoppedText({}, 0xC0000005ul, true, true), std::string("模型意外停了（0xC0000005），再用到时会重新加载"));
    }

    void whoMayAsk()
    {
        QVERIFY(lm::loopbackHost("127.0.0.1:39281", 39281));
        QVERIFY(lm::loopbackHost("LOCALHOST:39281", 39281));
        QVERIFY(lm::loopbackHost("localhost", 39281));
        QVERIFY(lm::loopbackHost("[::1]:39281", 39281));
        QVERIFY(!lm::loopbackHost("127.0.0.1:80", 39281));
        QVERIFY(!lm::loopbackHost("evil.example:39281", 39281)); // DNS rebinding
        QVERIFY(!lm::loopbackHost("127.0.0.1.evil.example:39281", 39281));
        QVERIFY(!lm::loopbackHost("", 39281));
        QVERIFY(lm::allowedOrigin("http://127.0.0.1:39281", 39281));
        QVERIFY(lm::allowedOrigin("http://localhost:39281", 39281));
        QVERIFY(!lm::allowedOrigin("https://evil.example", 39281));
        QVERIFY(!lm::allowedOrigin("http://127.0.0.1:8080", 39281));
        QVERIFY(!lm::allowedOrigin("null", 39281));
    }

    // A request goes to the server acquire names: the body whole, the
    // relay's Host, no Origin; the answer comes back as it is (streamed).
    void relayPassesOn()
    {
        Server upstream([](SOCKET client, const std::string&) {
            sendText(client, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n");
            sendText(client, "data: {\"n\":1}\n\n");
            sendText(client, "data: [DONE]\n\n");
        });
        std::atomic_int acquired = 0;
        std::atomic_int busy = 0;
        std::atomic_int busyMost = 0;
        lm::Relay relay(
            [&](const std::string&, const std::string&) {
                ++acquired;
                return lm::Target {upstream.port()};
            },
            [&](int delta, const std::string&) {
                busy += delta;
                busyMost = std::max(busyMost.load(), busy.load());
            },
            [](const std::string& method, const std::string& path) -> std::optional<std::pair<int, std::string>> {
                if (method == "GET" && path == "/health")
                    return std::pair {200, std::string(R"({"status":"ok"})")};
                return std::nullopt;
            });
        std::string error;
        QVERIFY2(relay.listen(0, error, true), error.c_str());
        const int port = relay.port();
        const std::string body = R"({"model":"x","messages":[{"role":"user","content":"你好"}],"stream":true})";
        const std::string response = roundTrip(port,
            "POST /v1/chat/completions HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port)
                + "\r\nOrigin: http://127.0.0.1:" + std::to_string(port) + "\r\nContent-Type: application/json\r\nContent-Length: "
                + std::to_string(body.size()) + "\r\n\r\n" + body);
        QCOMPARE(statusOf(response), 200);
        QCOMPARE(bodyOf(response), std::string("data: {\"n\":1}\n\ndata: [DONE]\n\n"));
        QCOMPARE(acquired.load(), 1);
        QCOMPARE(busyMost.load(), 1);
        QTRY_COMPARE(busy.load(), 0);
        const auto seen = upstream.requests();
        QCOMPARE(seen.size(), std::size_t(1));
        const std::string& request = seen.front();
        QVERIFY(request.starts_with("POST /v1/chat/completions HTTP/1.1\r\n"));
        QVERIFY(request.find("host: 127.0.0.1:" + std::to_string(upstream.port())) != std::string::npos
            || request.find("Host: 127.0.0.1:" + std::to_string(upstream.port())) != std::string::npos);
        QVERIFY(request.find("rigin:") == std::string::npos);
        QVERIFY(request.ends_with(body));

        // Answered by the relay itself: no server needed.
        const std::string health = roundTrip(port, "GET /health HTTP/1.1\r\nHost: localhost:" + std::to_string(port) + "\r\n\r\n");
        QCOMPARE(statusOf(health), 200);
        QCOMPARE(acquired.load(), 1);
        relay.close();
    }

    // The server ended before it answered (its memory, a crash): an answer
    // that says so, not a connection that just closes.
    void relaySaysTheServerStopped()
    {
        Server upstream([](SOCKET, const std::string&) {}); // reads the request, closes
        lm::Relay relay([&](const std::string&, const std::string&) { return lm::Target {upstream.port()}; }, [](int, const std::string&) {},
            [](const std::string&, const std::string&) { return std::optional<std::pair<int, std::string>>(); });
        std::string error;
        QVERIFY2(relay.listen(0, error, true), error.c_str());
        const std::string port = std::to_string(relay.port());
        const std::string response = roundTrip(relay.port(),
            "POST /v1/chat/completions HTTP/1.1\r\nHost: 127.0.0.1:" + port + "\r\nContent-Length: 2\r\n\r\n{}");
        QCOMPARE(statusOf(response), 502);
        const auto answer = Json::parse(bodyOf(response));
        QVERIFY(answer);
        QCOMPARE((*answer)["error"]["type"].toString(), std::string("winshun_local_model"));
        QCOMPARE((*answer)["error"]["code"].toString(), std::string("stopped"));
        QVERIFY((*answer)["error"]["message"].toString().find("卡片") != std::string::npos);
        relay.close();
    }

    void relayRefusesAndExplains()
    {
        lm::Relay relay([](const std::string&, const std::string&) { return lm::Target {0, 503, "no_model", "还没下载模型"}; },
            [](int, const std::string&) {}, [](const std::string&, const std::string&) { return std::optional<std::pair<int, std::string>>(); });
        std::string error;
        QVERIFY2(relay.listen(0, error, true), error.c_str());
        const std::string port = std::to_string(relay.port());

        const std::string none = roundTrip(relay.port(), "POST /v1/chat/completions HTTP/1.1\r\nHost: 127.0.0.1:" + port + "\r\nContent-Length: 2\r\n\r\n{}");
        QCOMPARE(statusOf(none), 503);
        const auto answer = Json::parse(bodyOf(none));
        QVERIFY(answer);
        QCOMPARE((*answer)["error"]["code"].toString(), std::string("no_model"));
        QCOMPARE((*answer)["error"]["message"].toString(), std::string("还没下载模型"));

        // Another name for this address (DNS rebinding), another site's page.
        QCOMPARE(statusOf(roundTrip(relay.port(), "GET /v1/models HTTP/1.1\r\nHost: evil.example:" + port + "\r\n\r\n")), 403);
        QCOMPARE(statusOf(roundTrip(relay.port(),
                     "POST /v1/chat/completions HTTP/1.1\r\nHost: 127.0.0.1:" + port + "\r\nOrigin: https://evil.example\r\nContent-Length: 2\r\n\r\n{}")),
            403);
        relay.close();
    }

    void portTaken()
    {
        // Held by "another program" (exclusively, as the relay holds its own).
        Sock other(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        const BOOL exclusive = TRUE;
        ::setsockopt(other.s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
        sockaddr_in a {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        QCOMPARE(::bind(other.s, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
        QCOMPARE(::listen(other.s, 1), 0);
        const int port = portOf(other.s);
        lm::Relay relay([](const std::string&, const std::string&) { return lm::Target {}; }, [](int, const std::string&) {},
            [](const std::string&, const std::string&) { return std::optional<std::pair<int, std::string>>(); });
        std::string error;
        QVERIFY(!relay.listen(port, error, true));
        QVERIFY2(error.find(std::to_string(port)) != std::string::npos && error.find("占") != std::string::npos, error.c_str());
        QCOMPARE(relay.port(), 0);
    }

    void engineWithoutModel()
    {
        int changed = 0;
        lm::Engine engine([&] { ++changed; });
        lm::EngineConfig config;
        config.unusable = "模型还在下载（42%），下好就能用";
        config.unusableCode = "downloading";
        engine.configure(config, true);
        QVERIFY(!engine.usable());
        QVERIFY(changed > 0);
        const lm::Target t = engine.acquire();
        QCOMPARE(t.port, 0);
        QCOMPARE(t.status, 503);
        QCOMPARE(t.code, std::string("downloading"));
        QCOMPARE(t.message, config.unusable);
        QCOMPARE(engine.state().phase, lm::Engine::Phase::Unloaded);
        // A program that is not there: a failed load that says why.
        config = {};
        config.program = L"C:\\nowhere\\llama-server.exe";
        config.model = L"C:\\nowhere\\m.gguf";
        config.alias = "m";
        engine.configure(config, false);
        QVERIFY(engine.usable());
        const lm::Target failed = engine.acquire();
        QCOMPARE(failed.code, std::string("load_failed"));
        QVERIFY(!failed.message.empty());
        QCOMPARE(engine.state().phase, lm::Engine::Phase::Failed);
    }

    // A graphics driver that hangs says nothing in the log: the load just
    // never ends. The CPU does the work then, and the GPU is not waited for
    // again until the choice is touched (GitHub #733).
    void stuckGpuFallsBackToCpu()
    {
        QTemporaryDir dir;
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        const lm::EngineConfig config = fakeModel(dir, "stuck-on-gpu");
        engine.configure(config, true);

        QElapsedTimer timer;
        timer.start();
        const lm::Target first = engine.acquire();
        QVERIFY2(first.port != 0, first.message.c_str());
        QVERIFY(timer.elapsed() >= 2000);
        QCOMPARE(engine.state().phase, lm::Engine::Phase::Loaded);
        QVERIFY(engine.state().cpuFallback);
        // Where it stopped, for the log that goes with a report.
        QCOMPARE(reports.size(), std::size_t(1));
        for (const char* fact : {"stuck-on-gpu (GPU): timed out after 2 s", "/health never answered", "CPU ", "working set ",
                 "load_tensors: loading model tensors"})
            QVERIFY2(reports[0].find(fact) != std::string::npos, reports[0].c_str());

        // Let go of and needed again: the CPU at once.
        QVERIFY(engine.unload());
        timer.restart();
        QVERIFY(engine.acquire().port != 0);
        QVERIFY2(timer.elapsed() < 2000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(engine.state().cpuFallback);

        // The choice touched (to the CPU and back): the GPU is tried again.
        lm::EngineConfig cpu = config;
        cpu.gpu = false;
        engine.configure(cpu, true);
        engine.configure(config, true);
        timer.restart();
        QVERIFY(engine.acquire().port != 0);
        QVERIFY(timer.elapsed() >= 2000);
    }

    // Hung before it got to the model: not waited for as long as a big model
    // from a slow disk is (GitHub #733).
    void stuckAtStartIsGivenUpEarly()
    {
        QTemporaryDir dir;
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        lm::EngineConfig config = fakeModel(dir, "stuck-at-start");
        config.loadTimeoutMs = 60000;
        config.beginTimeoutMs = 1000;
        engine.configure(config, true);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(engine.acquire().port != 0);
        QVERIFY2(timer.elapsed() < 30000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(engine.state().cpuFallback);
        QCOMPARE(reports.size(), std::size_t(1));
        QVERIFY2(reports[0].find("timed out before it got to the model") != std::string::npos, reports[0].c_str());
    }

    // The driver hangs as the Vulkan backend is loaded, which llama.cpp does
    // with --device none too: the fallback to the CPU, and "CPU only" chosen in
    // the settings, hung as the GPU had (GitHub #733, 1.2.6).
    void cpuStartsAwayFromTheGraphicsDriver()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath(u"llama/gpu"_s));
        const QString program = dir.filePath(u"llama/llama-server.exe"_s);
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), program));
        QFile backend(dir.filePath(u"llama/gpu/ggml-vulkan.dll"_s)); // where the package has it
        QVERIFY(backend.open(QIODevice::WriteOnly));
        backend.close();

        lm::EngineConfig config = fakeModel(dir, "driver-hangs");
        config.program = pathOf(program);
        config.loadTimeoutMs = 20000;
        config.beginTimeoutMs = 1500;
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        engine.configure(config, true);
        const lm::Target fallback = engine.acquire();
        QVERIFY2(fallback.port != 0, fallback.message.c_str());
        QVERIFY(engine.state().cpuFallback);
        QCOMPARE(reports.size(), std::size_t(1));
        QVERIFY2(reports[0].starts_with("driver-hangs (GPU): timed out before it got to the model"), reports[0].c_str());

        config.gpu = false; // chosen: no GPU to wait for
        engine.configure(config, true);
        QVERIFY(engine.acquire().port != 0);
        QCOMPARE(reports.size(), std::size_t(1));
    }

    // A graphics driver crash during startup (common_params_fit_impl) prints no
    // error line and exits at once (GitHub #861): fall back to the CPU away
    // from ggml-vulkan.dll, and keep using the CPU until the choice is touched.
    void crashedGpuFallsBackToCpu()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath(u"llama/gpu"_s));
        const QString program = dir.filePath(u"llama/llama-server.exe"_s);
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), program));
        QFile backend(dir.filePath(u"llama/gpu/ggml-vulkan.dll"_s));
        QVERIFY(backend.open(QIODevice::WriteOnly));
        backend.close();

        lm::EngineConfig config = fakeModel(dir, "crash-on-gpu");
        config.program = pathOf(program);
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        engine.configure(config, true);

        const lm::Target first = engine.acquire();
        QVERIFY2(first.port != 0, first.message.c_str());
        QCOMPARE(engine.state().phase, lm::Engine::Phase::Loaded);
        QVERIFY(engine.state().cpuFallback);
        QCOMPARE(reports.size(), std::size_t(1));
        QVERIFY2(reports[0].find("0xC0000005") != std::string::npos, reports[0].c_str());
        QVERIFY2(reports[0].find("common_params_fit_impl") != std::string::npos, reports[0].c_str());

        // Let go of and needed again: straight to the CPU, without crashing the GPU again.
        QVERIFY(engine.unload());
        QVERIFY(engine.acquire().port != 0);
        QVERIFY(engine.state().cpuFallback);
        QCOMPARE(reports.size(), std::size_t(1));

        // The choice touched: the GPU is tried again.
        lm::EngineConfig cpu = config;
        cpu.gpu = false;
        engine.configure(cpu, true);
        engine.configure(config, true);
        QVERIFY(engine.acquire().port != 0);
        QCOMPARE(reports.size(), std::size_t(2));
    }

    // Crashes on both GPU and CPU: both runs are logged, and the card tells the
    // exit code and where to export diagnostics (GitHub #861).
    void crashedEverywhereReportsCode()
    {
        QTemporaryDir dir;
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        engine.configure(fakeModel(dir, "crash-always"), true);
        const lm::Target failed = engine.acquire();
        QCOMPARE(failed.code, std::string("load_failed"));
        QCOMPARE(engine.state().phase, lm::Engine::Phase::Failed);
        QCOMPARE(reports.size(), std::size_t(2));
        QVERIFY2(reports[0].starts_with("crash-always (GPU): llama-server ended (0xC0000005)"), reports[0].c_str());
        QVERIFY2(reports[1].starts_with("crash-always (CPU): llama-server ended (0xC0000005)"), reports[1].c_str());
        QVERIFY2(failed.message.find("0xC0000005") != std::string::npos, failed.message.c_str());
        QVERIFY2(failed.message.find("WinShun-diagnostics.zip") != std::string::npos, failed.message.c_str());
    }

    // A corrupt or unsupported model file is not retried on the CPU.
    void badModelDoesNotRetryCpu()
    {
        QTemporaryDir dir;
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        engine.configure(fakeModel(dir, "bad-model"), true);
        const lm::Target failed = engine.acquire();
        QCOMPARE(failed.code, std::string("load_failed"));
        QCOMPARE(reports.size(), std::size_t(1));
        QVERIFY2(failed.message.find("文件可能不完整") != std::string::npos, failed.message.c_str());
    }

    // The CPU no better: said as what happened, without guessing at why.
    void loadThatNeverEnds()
    {
        QTemporaryDir dir;
        std::vector<std::string> reports;
        lm::Engine engine([] {}, [&](const std::string& report) { reports.push_back(report); });
        engine.configure(fakeModel(dir, "never"), true);
        const lm::Target failed = engine.acquire();
        QCOMPARE(failed.code, std::string("load_failed"));
        QCOMPARE(failed.message, std::string("模型过了 2 秒还没加载好，已停下"));
        QCOMPARE(engine.state().phase, lm::Engine::Phase::Failed);
        QCOMPARE(reports.size(), std::size_t(2));
        QVERIFY2(reports[1].starts_with("never (CPU): timed out"), reports[1].c_str());
    }

    // The computer asleep, or the process frozen, in the middle of a load is
    // not time the model had to load in.
    void sleepIsNotLoadingTime()
    {
        QTemporaryDir dir;
        const lm::EngineConfig config = fakeModel(dir, "slow-start");
        lm::Launch launch {config.program, config.model, config.alias};
        launch.port = lm::freePort();
        QProcess freezer;
        freezer.start(QCoreApplication::applicationFilePath(),
            {u"--freeze"_s, QString::number(::GetCurrentProcessId()), u"400"_s, u"7000"_s});
        QVERIFY(freezer.waitForStarted());

        lm::LlamaServer server;
        std::atomic_bool cancel = false;
        std::string error;
        QElapsedTimer timer;
        timer.start();
        const bool up = server.start(launch, config.log, cancel, 6000, 6000, error, true);
        const qint64 took = timer.elapsed();
        QVERIFY2(up, error.c_str());
        QVERIFY2(took >= 7000, qPrintable(u"the freeze did not come during the load: %1 ms"_s.arg(took)));
        QVERIFY(freezer.waitForFinished());
        QCOMPARE(freezer.exitCode(), 0);
    }

    // Pieces over three connections; the second request breaks off halfway
    // and that piece is asked for again. The file is whole, checked,
    // renamed, its .part and map gone.
    void downloadInPieces()
    {
        Pieces pieces;
        pieces.breakRequest = 2;
        QTemporaryDir dir;
        const auto target = pathOf(dir.filePath(u"模型.gguf"_s));
        std::atomic_bool cancel = false;
        std::uint64_t lastDone = 0;
        bool checked = false;
        const lm::DownloadResult ok = lm::download(pieces.url(), target, pieces.data.size(), sha256Hex(pieces.data), cancel,
            [&](std::uint64_t done, std::uint64_t, bool checking) {
                lastDone = done;
                checked = checked || checking;
            },
            true, pieces.tuning);
        QVERIFY2(ok.ok, ok.error.c_str());
        QVERIFY(checked);
        QCOMPARE(lastDone, std::uint64_t(pieces.data.size()));
        QVERIFY(readFile(target) == pieces.data);
        QVERIFY(!std::filesystem::exists(std::filesystem::path(target).concat(L".part")));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(target).concat(L".part.map")));
        QCOMPARE(pieces.served.load(), Pieces::kCount + 1); // each piece once, the broken one twice
    }

    // Stopped after some pieces: the next download asks only for the rest.
    void downloadGoesOnFromTheMap()
    {
        Pieces pieces;
        pieces.stallAfter = 2; // the third request on waits a little: the cancel comes first
        QTemporaryDir dir;
        const auto target = pathOf(dir.filePath(u"m.gguf"_s));
        std::atomic_bool cancel = false;
        const lm::DownloadResult stopped = lm::download(pieces.url(), target, pieces.data.size(), sha256Hex(pieces.data), cancel,
            [&](std::uint64_t done, std::uint64_t, bool) {
                if (done >= 2 * Pieces::kPiece)
                    cancel = true;
            },
            true, pieces.tuning);
        QVERIFY(stopped.canceled);
        QVERIFY(std::filesystem::exists(std::filesystem::path(target).concat(L".part.map")));
        const int first = pieces.served.load();
        QVERIFY(first >= 2);

        pieces.stallAfter = 0;
        cancel = false;
        const int before = pieces.served.load();
        const lm::DownloadResult ok = lm::download(pieces.url(), target, pieces.data.size(), sha256Hex(pieces.data), cancel, {}, true, pieces.tuning);
        QVERIFY2(ok.ok, ok.error.c_str());
        QVERIFY(readFile(target) == pieces.data);
        QVERIFY2(pieces.served.load() - before <= Pieces::kCount - 2, "the pieces that were in are not asked for again");
    }

    // A .part of one stream from the start (plugin 1.0's first builds): its
    // whole pieces are kept.
    void downloadKeepsAnOldPart()
    {
        Pieces pieces;
        QTemporaryDir dir;
        const auto target = pathOf(dir.filePath(u"m.gguf"_s));
        const std::string first = pieces.data.substr(0, 2 * Pieces::kPiece + 1000);
        std::ofstream(std::filesystem::path(target).concat(L".part"), std::ios::binary).write(first.data(), static_cast<std::streamsize>(first.size()));
        std::atomic_bool cancel = false;
        const lm::DownloadResult ok = lm::download(pieces.url(), target, pieces.data.size(), sha256Hex(pieces.data), cancel, {}, true, pieces.tuning);
        QVERIFY2(ok.ok, ok.error.c_str());
        QVERIFY(readFile(target) == pieces.data);
        QCOMPARE(pieces.served.load(), Pieces::kCount - 2);
    }

    // A server that sends the whole file for a Range: one stream instead.
    void downloadWithoutRanges()
    {
        Pieces pieces;
        pieces.ranges = false;
        QTemporaryDir dir;
        const auto target = pathOf(dir.filePath(u"m.gguf"_s));
        std::atomic_bool cancel = false;
        const lm::DownloadResult ok = lm::download(pieces.url(), target, pieces.data.size(), sha256Hex(pieces.data), cancel, {}, false, pieces.tuning);
        QVERIFY2(ok.ok, ok.error.c_str());
        QVERIFY(readFile(target) == pieces.data);
    }

    // Bytes that are not what the SHA-256 says: not kept.
    void downloadFailsTheCheck()
    {
        Pieces pieces;
        QTemporaryDir dir;
        const auto target = pathOf(dir.filePath(u"m.gguf"_s));
        std::atomic_bool cancel = false;
        const lm::DownloadResult bad = lm::download(pieces.url(), target, pieces.data.size(), std::string(64, '0'), cancel, {}, false, pieces.tuning);
        QVERIFY(!bad.ok && !bad.canceled);
        QVERIFY(!bad.error.empty());
        QVERIFY(!std::filesystem::exists(target));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(target).concat(L".part")));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(target).concat(L".part.map")));
    }

    // Issue #879: when a client times out and closes while acquire() is still
    // loading llama-server, Relay must not forward the abandoned request to
    // upstream (which would waste CPU and block subsequent retries), and must
    // record a diagnostic note without leaking the request body.
    void relayDropsAbandonedRequestAndLogsDisconnect()
    {
        std::atomic_bool clientClosed = false;
        std::atomic_bool inAcquire = false;
        Server upstream([](SOCKET client, const std::string&) {
            sendText(client, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}");
        });
        std::mutex logMutex;
        std::vector<std::string> logs;
        lm::Relay relay(
            [&](const std::string&, const std::string&) {
                inAcquire = true;
                for (int i = 0; i < 100 && !clientClosed.load(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                std::this_thread::sleep_for(std::chrono::milliseconds(30)); // let FIN arrive
                return lm::Target {upstream.port()};
            },
            [](int, const std::string&) {},
            [](const std::string&, const std::string&) { return std::optional<std::pair<int, std::string>>(); },
            [&](const std::string& note) {
                const std::lock_guard lock(logMutex);
                logs.push_back(note);
            });
        std::string error;
        QVERIFY2(relay.listen(0, error, true), error.c_str());

        {
            Sock client(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
            sockaddr_in a {};
            a.sin_family = AF_INET;
            a.sin_port = htons(static_cast<u_short>(relay.port()));
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            QCOMPARE(::connect(client.s, reinterpret_cast<const sockaddr*>(&a), sizeof a), 0);
            const std::string body = "{\"input\":[\"TOP_SECRET_EMBED_TEXT\"]}";
            const std::string req = "POST /v1/embeddings HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(relay.port())
                + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            QVERIFY(sendText(client.s, req));
            QVERIFY(QTest::qWaitFor([&] { return inAcquire.load(); }, 3000));
            // Client times out and disconnects before acquire() finishes.
        }
        clientClosed = true;
        QVERIFY(QTest::qWaitFor([&] {
            const std::lock_guard lock(logMutex);
            return !logs.empty();
        }, 3000));
        relay.close();

        QCOMPARE(upstream.requests().size(), std::size_t(0));
        QVERIFY2(logs.front().find("/v1/embeddings") != std::string::npos, logs.front().c_str());
        QVERIFY(logs.front().find("TOP_SECRET_EMBED_TEXT") == std::string::npos);

        // Also log when the client closes while waiting for a slow upstream response.
        std::atomic_bool upstreamGot = false;
        std::atomic_bool releaseUpstream = false;
        Server slowUpstream([&](SOCKET, const std::string&) {
            upstreamGot = true;
            for (int i = 0; i < 200 && !releaseUpstream.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        });
        logs.clear();
        lm::Relay relay2(
            [&](const std::string&, const std::string&) { return lm::Target {slowUpstream.port()}; },
            [](int, const std::string&) {},
            [](const std::string&, const std::string&) { return std::optional<std::pair<int, std::string>>(); },
            [&](const std::string& note) {
                const std::lock_guard lock(logMutex);
                logs.push_back(note);
            });
        QVERIFY2(relay2.listen(0, error, true), error.c_str());
        {
            Sock client(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
            sockaddr_in a {};
            a.sin_family = AF_INET;
            a.sin_port = htons(static_cast<u_short>(relay2.port()));
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            QCOMPARE(::connect(client.s, reinterpret_cast<const sockaddr*>(&a), sizeof a), 0);
            const std::string body = "{\"input\":[\"ANOTHER_SECRET_TEXT\"]}";
            const std::string req = "POST /v1/embeddings HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(relay2.port())
                + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            QVERIFY(sendText(client.s, req));
            QVERIFY(QTest::qWaitFor([&] { return upstreamGot.load(); }, 3000));
        }
        QVERIFY(QTest::qWaitFor([&] {
            const std::lock_guard lock(logMutex);
            return !logs.empty();
        }, 3000));
        releaseUpstream = true;
        relay2.close();
        QVERIFY2(logs.front().find("/v1/embeddings") != std::string::npos, logs.front().c_str());
        QVERIFY(logs.front().find("ANOTHER_SECRET_TEXT") == std::string::npos);
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.contains(u"--model"_s))
        return fakeLlamaServer(args);
    if (args.value(1) == u"--freeze"_s)
        return freeze(args.value(2).toUInt(), args.value(3).toUInt(), args.value(4).toUInt());
    TestLocalModel test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_localmodel.moc"
