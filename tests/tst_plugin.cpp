// The plugin system (src/plugin): manifests, items, zero-code commands, the
// catalog's keywords, installing (from the 插件库's list too), and plugin
// processes for real -- started through the runner WinShunPluginHost.exe,
// played by plugin_fake.exe -- with the protocol, cancelling, timeouts,
// crashes and restarts, encodings, and (run elevated) the token, job and
// permissions a plugin process gets.

#include "TestJunction.h"
#include "Catalog.h"
#include "Details.h"
#include "Favorites.h"
#include "Gallery.h"
#include "Host.h"
#include "IndexService.h"
#include "IndexSignature.h"
#include "Install.h"
#include "Items.h"
#include "Manifest.h"
#include "McpTools.h"
#include "Merge.h"
#include "Programs.h"
#include "Sandbox.h"
#include "SearchEngine.h"
#include "Secrets.h"
#include "Session.h"
#include "ToastPolicy.h"
#include "Tools.h"
#include "Updates.h"
#include "platform/Power.h"
#include "platform/ScintillaText.h"
#include "platform/SelectedText.h"
#include "WebShortcut.h"
#include "WebSearchProvider.h"
#include "TranslateText.h"
#include "ZeroCode.h"
#include "KnownFolderOverride.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QThread>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTest>
#include <QtEndian>

#include <functional>

#include <miniz.h>

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

using namespace ws;
using namespace ws::plugin;
using namespace Qt::StringLiterals;

namespace {

const QString kFake = QString::fromUtf8(WINSHUN_PLUGIN_FAKE);
const QString kRunner = QString::fromUtf8(WINSHUN_PLUGIN_HOST);

QJsonObject parseObject(const QByteArray& json)
{
    return QJsonDocument::fromJson(json).object();
}

QByteArray toJson(const QJsonObject& o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// A manifest for plugin_fake in one of its roles.
struct Spec {
    QString id = u"test.fake"_s;
    QString mode = u"resident"_s; // once | resident | "" (zero-code)
    QStringList args; // after the role
    QString role = u"--serve"_s;
    QStringList permissions;
    QStringList keywords = {u"fk"_s};
    QJsonObject runtimeExtra; // timeoutMs, debounceMs, idleExitSec, encoding, sandbox …
    QJsonObject commandExtra; // triggers, run, actions …
    QJsonArray commands; // instead of the one command
    QJsonArray settings; // the declared settings
    QJsonObject extra; // more of the manifest's own fields (translate …)
};

QByteArray manifestFor(const Spec& s)
{
    QJsonObject m {{u"manifest"_s, 1}, {u"id"_s, s.id}, {u"name"_s, QJsonObject {{u"zh"_s, u"假插件"_s}, {u"en"_s, u"Fake"_s}}},
        {u"version"_s, u"1.0.0"_s}};
    if (!s.mode.isEmpty()) {
        QJsonObject runtime {{u"mode"_s, s.mode}, {u"program"_s, u"fake.exe"_s}};
        QJsonArray args {s.role};
        for (const QString& a : s.args)
            args.push_back(a);
        runtime.insert(u"args"_s, args);
        for (auto it = s.runtimeExtra.begin(); it != s.runtimeExtra.end(); ++it)
            runtime.insert(it.key(), it.value());
        m.insert(u"runtime"_s, runtime);
    }
    if (!s.permissions.isEmpty())
        m.insert(u"permissions"_s, QJsonArray::fromStringList(s.permissions));
    if (!s.settings.isEmpty())
        m.insert(u"settings"_s, s.settings);
    for (auto it = s.extra.begin(); it != s.extra.end(); ++it)
        m.insert(it.key(), it.value());
    if (!s.commands.isEmpty())
        m.insert(u"commands"_s, s.commands);
    else {
        QJsonObject command {{u"id"_s, u"main"_s}, {u"title"_s, u"主命令"_s}, {u"keyword"_s, QJsonArray::fromStringList(s.keywords)}};
        for (auto it = s.commandExtra.begin(); it != s.commandExtra.end(); ++it)
            command.insert(it.key(), it.value());
        m.insert(u"commands"_s, QJsonArray {command});
    }
    return toJson(m);
}

struct Result {
    std::uint64_t queryId;
    QString plugin;
    QString command;
    Items items;
    bool partial;
    bool replace;
};

struct Fixture {
    QTemporaryDir dir;
    std::unique_ptr<Host> host;
    std::vector<Result> results;
    std::vector<std::pair<std::uint64_t, QString>> failures; // query id, why
    std::vector<std::uint64_t> finished;
    std::vector<quint32> startedPids;
    std::vector<quint32> exitCodes;
    std::vector<int> restarts;
    QStringList disabled;
    QStringList notices;
    QStringList progressTexts;
    struct Action {
        std::uint64_t requestId;
        Effects effects;
        bool ok;
        QString error;
    };
    std::vector<Action> actions;
    QStringList logs;

    // `tweak`: options of the test's own (an elevated Win顺 played, …).
    explicit Fixture(const std::function<void(Host::Options&)>& tweak = {})
    {
        Host::Options options;
        options.userPluginDir = dir.path() + u"/plugins"_s;
        options.dataRoot = dir.path() + u"/data"_s;
        options.logPath = dir.path() + u"/plugins.log"_s;
        options.runnerExe = kRunner;
        options.version = u"0.0-test"_s;
        if (tweak)
            tweak(options);
        host = std::make_unique<Host>(options);
        host->setBackoffScale(0.01); // 1, 5, 30 s -> 10, 50, 300 ms
        QObject::connect(host.get(), &Host::results,
            [this](std::uint64_t id, const QString& plugin, const QString& command, const Items& items, bool partial, bool replace) {
                results.push_back({id, plugin, command, items, partial, replace});
            });
        QObject::connect(host.get(), &Host::queryFailed, [this](std::uint64_t id, const QString&, const QString& why) {
            failures.emplace_back(id, why);
        });
        QObject::connect(host.get(), &Host::queryFinished, [this](std::uint64_t id, const QString&) { finished.push_back(id); });
        QObject::connect(host.get(), &Host::processStarted, [this](const QString&, quint32 pid) { startedPids.push_back(pid); });
        QObject::connect(host.get(), &Host::processExited, [this](const QString&, quint32 code) { exitCodes.push_back(code); });
        QObject::connect(host.get(), &Host::restartScheduled, [this](const QString&, int delay) { restarts.push_back(delay); });
        QObject::connect(host.get(), &Host::disabledAfterCrashes, [this](const QString& id) { disabled.push_back(id); });
        QObject::connect(host.get(), &Host::notice, [this](const QString&, const QString& text) { notices.push_back(text); });
        QObject::connect(host.get(), &Host::progress, [this](std::uint64_t, const QString&, const QString& text) { progressTexts.push_back(text); });
        QObject::connect(host.get(), &Host::actionDone, [this](std::uint64_t id, const QString&, const Effects& effects, bool ok, const QString& error) {
            actions.push_back({id, effects, ok, error});
        });
        QObject::connect(host.get(), &Host::logged, [this](const QString& line) { logs.push_back(line); });
    }

    // The host goes first, and heard by no one: ~Host's shutdown() waits for
    // the plugins in an event loop, where a plugin's exit is still logged and
    // told. Left to the members' order, the lists declared after host were
    // freed by then (logs.push_back on a freed list: the heap corruption),
    // and a test's own lambdas write to its locals after f, gone before f.
    ~Fixture()
    {
        if (host)
            QObject::disconnect(host.get(), nullptr, nullptr, nullptr);
        host.reset();
    }

    // A plugin folder with plugin_fake.exe as fake.exe; enabled.
    QString install(const Spec& spec)
    {
        const QString folder = dir.path() + u"/plugins/"_s + spec.id;
        QDir().mkpath(folder);
        QFile::remove(folder + u"/fake.exe"_s);
        if (!QFile::copy(kFake, folder + u"/fake.exe"_s))
            return {};
        QFile manifest(folder + u"/plugin.json"_s);
        if (!manifest.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return {};
        manifest.write(manifestFor(spec));
        manifest.close();
        host->catalog().scan();
        host->setEnabled(spec.id, true);
        return QDir::toNativeSeparators(folder);
    }

    const Result* finalFor(std::uint64_t queryId) const
    {
        for (const Result& r : results)
            if (r.queryId == queryId && !r.partial)
                return &r;
        return nullptr;
    }
    bool waitFinal(std::uint64_t queryId, int ms = 8000)
    {
        return QTest::qWaitFor([&] { return finalFor(queryId) != nullptr; }, ms);
    }
    bool waitFailure(std::uint64_t queryId, int ms = 8000)
    {
        return QTest::qWaitFor([&] {
            for (const auto& [id, why] : failures)
                if (id == queryId)
                    return true;
            return false;
        }, ms);
    }
    QString failureOf(std::uint64_t queryId) const
    {
        for (const auto& [id, why] : failures)
            if (id == queryId)
                return why;
        return {};
    }
};

// The launcher's list as plugin::Merge sees it (ResultModel in the app).
struct ListSink : RowSink {
    SearchResults rows;
    int current = -1;
    int count() const override { return static_cast<int>(rows.size()); }
    const SearchResult& row(int index) const override { return rows[index]; }
    int currentRow() const override { return current; }
    void assign(SearchResults r) override { rows = std::move(r); }
    void append(const SearchResults& r) override { rows.append(r); }
    void insert(int index, const SearchResult& r) override { rows.insert(index, r); }
    void update(int index, const SearchResult& r) override { rows[index] = r; }
    void remove(int index) override { rows.removeAt(index); }
    QStringList names() const
    {
        QStringList out;
        for (const SearchResult& r : rows)
            out.append(r.name);
        return out;
    }
};

SearchResult appRow(const QString& name, int score, bool recent = false, bool exact = false)
{
    SearchResult r;
    r.name = name;
    r.path = u"shell:AppsFolder\\"_s + name;
    r.app = AppKind::Desktop;
    r.score = score;
    r.recent = recent;
    r.exact = exact;
    return r;
}

SearchResult fileRow(const QString& name, bool recent = false, bool exact = false)
{
    SearchResult r;
    r.name = name;
    r.path = u"C:\\files\\"_s + name;
    r.recent = recent;
    r.exact = exact;
    return r;
}

Item scoredItem(const QString& id, const QString& title, int score, const QString& subtitle = {})
{
    Item item;
    item.id = id;
    item.title = title;
    item.subtitle = subtitle;
    item.score = score;
    item.hasScore = true;
    return item;
}

// Three zero-code plugins (a, b, c with keywords aa, bb, cc) for the merge.
void installThree(Fixture& f)
{
    for (const QString& letter : {u"a"_s, u"b"_s, u"c"_s}) {
        Spec spec;
        spec.id = u"test."_s + letter;
        spec.mode.clear();
        spec.keywords = {letter + letter};
        spec.commandExtra = {{u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"x"_s}}}}}}};
        QVERIFY(!f.install(spec).isEmpty());
    }
}

bool elevated()
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    const bool result = sandbox::tokenElevated(token);
    ::CloseHandle(token);
    return result;
}

// The logon session of the desktop shell, as the plugins should have it.
QString explorerAuthId()
{
    DWORD pid = 0;
    if (const HWND shell = ::GetShellWindow())
        ::GetWindowThreadProcessId(shell, &pid);
    if (!pid)
        return {};
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    HANDLE token = nullptr;
    QString result;
    if (::OpenProcessToken(process, TOKEN_QUERY, &token)) {
        result = QString::fromStdString(sandbox::authenticationId(token));
        ::CloseHandle(token);
    }
    ::CloseHandle(process);
    return result;
}

bool processGone(quint32 pid, int ms)
{
    const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process)
        return true; // already gone
    const bool gone = ::WaitForSingleObject(process, static_cast<DWORD>(ms)) == WAIT_OBJECT_0;
    ::CloseHandle(process);
    return gone;
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

// The file's last-write time moved `seconds` past now.
bool laterTime(const QString& path, int seconds)
{
    QFile file(path);
    return file.open(QIODevice::ReadWrite) && file.setFileTime(QDateTime::currentDateTime().addSecs(seconds), QFileDevice::FileModificationTime);
}

// A zip of the given entries (name -> bytes), written to `path`.
bool writeZip(const QString& path, const QList<std::pair<QString, QByteArray>>& entries)
{
    mz_zip_archive zip {};
    if (!mz_zip_writer_init_heap(&zip, 0, 64 * 1024))
        return false;
    bool ok = true;
    for (const auto& [name, bytes] : entries)
        ok = ok && mz_zip_writer_add_mem(&zip, name.toUtf8().constData(), bytes.constData(), static_cast<size_t>(bytes.size()), MZ_BEST_SPEED);
    void* buffer = nullptr;
    size_t size = 0;
    ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size);
    if (ok)
        ok = writeFile(path, QByteArray(static_cast<const char*>(buffer), static_cast<qsizetype>(size)));
    mz_free(buffer);
    mz_zip_writer_end(&zip);
    return ok;
}

QByteArray zeroManifest(const QString& id, const QString& version, const QString& extra = {})
{
    return (u"{\"manifest\":1,\"id\":\"%1\",\"name\":\"Zero\",\"version\":\"%2\",%3\"commands\":[{\"id\":\"go\",\"keyword\":\"go\",\"run\":{\"folder\":\"C:\\\\\"}}]}"_s
        .arg(id, version, extra))
        .toUtf8();
}

// Numbers with ranges, steps and units (GitHub #359), and two without.
std::optional<ws::plugin::Manifest> rangesManifest(QString* error)
{
    return ws::plugin::Manifest::parse(R"({"manifest":1,"id":"test.ranges","name":"R","version":"1",
        "settings":[{"key":"pause","type":"number","title":"P","default":400,"min":100,"max":2000,"step":50,"unit":"ms"},
            {"key":"ratio","type":"number","title":"R","min":0,"max":1,"step":0.1,"unit":{"zh":"倍","en":"x"}},
            {"key":"count","type":"number","title":"C","min":1,"max":10,"default":3.6},
            {"key":"floor","type":"number","title":"F","min":1},
            {"key":"grid","type":"number","title":"G","step":5},
            {"key":"edge","type":"number","title":"E","min":5,"max":99,"step":10,"default":97},
            {"key":"plain","type":"number","title":"N","default":"20"},
            {"key":"note","type":"text","title":"T","min":"x","max":1}],
        "commands":[{"id":"c","keyword":"rc","run":{"folder":"C:\\"}}]})", error);
}

const QByteArray kVectorKey = "40d7b4ad0b2b90650f8b2570cb6dd97d233320c047c7464706c2e96bb1c5e14f50daccce7d2cb6d225f429626de52301ddc72823df66a72ab24d0f76fa8d4914";
// Python (cryptography) signed {"schema":1,"plugins":[]} + LF with the key above: ECDSA P-256, SHA-256, DER turned into r||s.
const QByteArray kVectorSignature = "uK3sTYHTOpLyssRKFTm6NXqhRqIBNCe8VCvTrdEkJclWtiqp52E/ZBvtOUkFo+2cH5nr1v42kFLyUdyrb33Wow==";

// An index.json.sig with these (key id, Base64 signature) entries.
QByteArray sigFileOf(const QList<std::pair<QString, QByteArray>>& entries)
{
    QJsonArray signatures;
    for (const auto& [key, signature] : entries)
        signatures.push_back(QJsonObject {{u"key"_s, key}, {u"algorithm"_s, u"ecdsa-p256-sha256"_s}, {u"signature"_s, QString::fromLatin1(signature)}});
    return toJson(QJsonObject {{u"schema"_s, 1}, {u"file"_s, u"index.json"_s}, {u"signatures"_s, signatures}});
}


QString versionAt(const QString& pluginDir)
{
    QString error;
    const std::optional<Manifest> m = Manifest::load(pluginDir + u"/plugin.json"_s, &error);
    return m ? m->version : QString();
}

// Removes the secrets of a test plugin however the test ends.
struct SecretsCleanup {
    QString id;
    ~SecretsCleanup() { secrets::removeAll(id); }
};

// ---- finding Python: interpreters, uv's trampolines, venvs, the registry ----

// plugin_fake.exe copied to `path` (folders made): an interpreter, as far
// as finding Python goes.
bool copyFake(const QString& path)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile::remove(path);
    return QFile::copy(kFake, path);
}

// A trampoline as uv after 0.9.0 makes one: the kind (2: Python, 1: a
// script's) and the interpreter's path in RCDATA resources.
bool makeUvTrampoline(const QString& path, quint8 kind, const QString& target)
{
    if (!copyFake(path))
        return false;
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    const HANDLE update = ::BeginUpdateResourceW(file.c_str(), FALSE);
    if (!update)
        return false;
    QByteArray utf8 = target.toUtf8();
    const bool ok = ::UpdateResourceW(update, MAKEINTRESOURCEW(10), L"UV_TRAMPOLINE_KIND", 0, &kind, 1)
        && ::UpdateResourceW(update, MAKEINTRESOURCEW(10), L"UV_PYTHON_PATH", 0, utf8.data(), DWORD(utf8.size()));
    return ::EndUpdateResourceW(update, !ok) && ok;
}

// One as uv up to 0.9.0 made them: the path, its length (u32, little
// endian) and "UVPY" ("UVSC": a script's) after the exe.
bool makeOldUvTrampoline(const QString& path, const QByteArray& magic, const QString& target)
{
    if (!copyFake(path))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::Append))
        return false;
    QByteArray tail = target.toUtf8();
    const quint32 length = qToLittleEndian(quint32(tail.size()));
    tail.append(reinterpret_cast<const char*>(&length), sizeof length);
    tail.append(magic);
    return file.write(tail) == tail.size();
}

// The VERSIONINFO identifying Python's install manager and global aliases.
bool makePythonLauncher(const QString& path, const QString& description)
{
    if (!copyFake(path))
        return false;
    const auto block = [](const QString& key, const QByteArray& value, const QByteArray& children, bool text) {
        QByteArray bytes(6, '\0');
        bytes.append(reinterpret_cast<const char*>(key.utf16()), (key.size() + 1) * 2);
        while (bytes.size() % 4)
            bytes.append('\0');
        bytes.append(value);
        while (bytes.size() % 4)
            bytes.append('\0');
        bytes.append(children);
        qToLittleEndian<quint16>(quint16(bytes.size()), bytes.data());
        qToLittleEndian<quint16>(quint16(text ? value.size() / 2 : value.size()), bytes.data() + 2);
        qToLittleEndian<quint16>(text ? 1 : 0, bytes.data() + 4);
        return bytes;
    };
    const QByteArray value(reinterpret_cast<const char*>(description.utf16()), (description.size() + 1) * 2);
    const QByteArray strings = block(u"040904b0"_s, {}, block(u"FileDescription"_s, value, {}, true), true);
    const QByteArray variables = block(u"Translation"_s, QByteArray::fromHex("0904b004"), {}, false);
    const VS_FIXEDFILEINFO fixed {0xFEEF04BD, 0x10000};
    QByteArray resource = block(u"VS_VERSION_INFO"_s, QByteArray(reinterpret_cast<const char*>(&fixed), sizeof fixed),
        block(u"StringFileInfo"_s, {}, strings, true) + block(u"VarFileInfo"_s, {}, variables, true), false);
    const HANDLE update = ::BeginUpdateResourceW(reinterpret_cast<LPCWSTR>(path.utf16()), FALSE);
    if (!update)
        return false;
    const bool ok = ::UpdateResourceW(update, MAKEINTRESOURCEW(16), MAKEINTRESOURCEW(1), 0x409,
        resource.data(), DWORD(resource.size()));
    return ::EndUpdateResourceW(update, !ok) && ok;
}

// HKCU\Software\WinShunTest-<pid>: registrations made up for a test,
// removed however it ends.
struct ScratchKey {
    const QString path = u"Software\\WinShunTest-%1"_s.arg(::GetCurrentProcessId());
    ~ScratchKey() { ::RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(path.utf16())); }
    QString root() const { return u"HKEY_CURRENT_USER\\"_s + path; }
    bool set(const QString& key, const wchar_t* name, const QString& value) const
    {
        const QString full = path + u'\\' + key;
        return ::RegSetKeyValueW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(full.utf16()), name, REG_SZ, value.utf16(),
                   DWORD((value.size() + 1) * sizeof(char16_t)))
            == ERROR_SUCCESS;
    }
    bool exists(const QString& key) const
    {
        const QString full = path + u'\\' + key;
        HKEY handle = nullptr;
        if (::RegOpenKeyExW(HKEY_CURRENT_USER, reinterpret_cast<LPCWSTR>(full.utf16()), 0, KEY_READ, &handle) != ERROR_SUCCESS)
            return false;
        ::RegCloseKey(handle);
        return true;
    }
};

// The Python the plugins get goes back to the lookup however the test ends.
struct PythonOverride {
    ~PythonOverride() { programs::setOverride(Program::Python, {}); }
};

} // namespace

class TestPlugin : public QObject {
    Q_OBJECT

private slots:
    void optionalWebProvider()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"plugins/winshun.web"_s);
        QJsonObject manifest {{u"manifest"_s, 1}, {u"id"_s, u"winshun.web"_s}, {u"name"_s, u"Web"_s},
            {u"version"_s, u"2.0.0"_s}, {u"webSearch"_s, true}, {u"commands"_s, QJsonArray {}}};
        QVERIFY(writeFile(folder + u"/plugin.json"_s, toJson(manifest)));
        Catalog catalog(dir.filePath(u"plugins"_s), {});
        catalog.scan();
        QVERIFY(catalog.find(u"winshun.web"));
        QVERIFY(catalog.find(u"winshun.web")->manifest->webSearch);
        QVERIFY(!catalog.find(u"winshun.web")->manifest->runtime);
        QVERIFY(!webplugin::available(catalog));
        catalog.setEnabled(u"winshun.web"_s, true);
        QVERIFY(webplugin::available(catalog));
        QVERIFY(catalog.match(u"baidu weather"_s).empty()); // No competing static sample commands.
        catalog.setEnabled(u"winshun.web"_s, false);
        QVERIFY(!webplugin::available(catalog));
        catalog.setEnabled(u"winshun.web"_s, true);
        QVERIFY(QFile::remove(folder + u"/plugin.json"_s));
        catalog.scan();
        QVERIFY(!webplugin::available(catalog)); // Enabled configuration cannot resurrect an absent provider.
        manifest.insert(u"webSearch"_s, u"true"_s);
        QVERIFY(!Manifest::parse(toJson(manifest), nullptr));
        manifest.insert(u"webSearch"_s, true);
        manifest.insert(u"runtime"_s, QJsonObject {{u"mode"_s, u"resident"_s}, {u"program"_s, u"fake.exe"_s}});
        QVERIFY(!Manifest::parse(toJson(manifest), nullptr)); // Declarative capability starts no executable.
        manifest.remove(u"runtime"_s);
        manifest.remove(u"webSearch"_s);
        manifest.insert(u"version"_s, u"1.0.0"_s);
        manifest.insert(u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"gh"_s}, {u"keyword"_s, u"gh"_s},
            {u"run"_s, QJsonObject {{u"url"_s, u"https://example.test/?q=%s"_s}}}}});
        const auto legacy = Manifest::parse(toJson(manifest), nullptr);
        QVERIFY(legacy && legacy->webSearch && legacy->commands.isEmpty()); // A user-installed v1 file needs no destructive replacement.
    }

    void contentProvidersAreScopedAndNotPushLimited()
    {
        Fixture f;
        Spec provider;
        provider.id = u"test.ocr"_s;
        provider.commandExtra = {{u"contentSearch"_s, true}};
        Spec malformed = provider;
        malformed.commandExtra.insert(u"contentSearch"_s, u"true"_s);
        QVERIFY(!Manifest::parse(manifestFor(malformed), nullptr));
        malformed = provider;
        malformed.mode.clear();
        malformed.commandExtra.insert(u"run"_s, QJsonObject {{u"folder"_s, u"C:\\"_s}});
        QVERIFY(!Manifest::parse(manifestFor(malformed), nullptr));
        QVERIFY(!f.install(provider).isEmpty());
        auto& catalog = f.host->catalog();
        QCOMPARE(catalog.contentMatches(u"报销"_s).size(), 1u);
        QVERIFY(catalog.contentMatches(u"  "_s).empty());
        QVERIFY(!f.host->query(u"报销"_s, Scope::Files, 1));
        QVERIFY(!f.host->query(u"报销"_s, Scope::Folders, 1));
        QVERIFY(!f.host->query(u"报销"_s, Scope::All, 2));
        QVERIFY(f.host->query(u"报销"_s, Scope::Content, 3));
        QVERIFY(f.waitFinal(3));
        QVERIFY(f.results.back().items.first().subtitle.contains(u"/content"));
        QVERIFY(f.host->query(u"报销"_s, Scope::All, 4, {{u"contentEnabled"_s, true}}));
        QVERIFY(f.waitFinal(4));

        ListSink sink;
        Merge merge(sink, catalog);
        merge.begin(5, u"报销"_s, {}, {}, true);
        Items items;
        for (int i = 0; i < 12; ++i) {
            Item item;
            item.id = QString::number(i);
            item.title = u"file%1.png"_s.arg(i);
            item.open.kind = Open::Kind::Path;
            item.open.target = u"C:\\test\\file%1.png"_s.arg(i);
            items.append(item);
        }
        // Use the manifest's actual command id rather than a hard-coded convention.
        const QString command = catalog.find(provider.id)->manifest->commands.first().id;
        merge.results(5, provider.id, command, items, false, true);
        QCOMPARE(sink.count(), 0);
        merge.namesShown();
        QCOMPARE(sink.count(), 12);
        merge.results(4, provider.id, command, {}, false, true);
        QCOMPARE(sink.count(), 12);
        merge.results(5, provider.id, command, {items.first()}, false, true);
        QCOMPARE(sink.count(), 1);
        auto native = fileRow(u"file0.png"_s);
        native.path = items.first().open.target;
        sink.assign({native});
        merge.begin(6, u"报销"_s, {}, {}, true);
        merge.namesShown();
        merge.results(6, provider.id, command, items, false, true);
        QCOMPARE(sink.count(), 12);
        QVERIFY(!sink.row(0).isPlugin());
        catalog.setEnabled(provider.id, false);
        QVERIFY(catalog.contentMatches(u"报销"_s).empty());
    }

    // 内容 as the launcher drives it: a provider's rows show before the
    // native scan has any (Launcher::onPluginResults), its matches go in
    // above them (contentEnd), and asked again with the same text
    // (handleShown) the new answer rewrites them where they are.
    void contentProviderRowsBeforeAndBelowNative()
    {
        Fixture f;
        Spec provider;
        provider.id = u"test.ocr"_s;
        provider.commandExtra = {{u"contentSearch"_s, true}};
        QVERIFY(!f.install(provider).isEmpty());
        const Catalog& catalog = f.host->catalog();
        const QString command = catalog.find(provider.id)->manifest->commands.first().id;
        Items items;
        for (int i = 0; i < 3; ++i) {
            Item item;
            item.id = QString::number(i);
            item.title = u"shot%1.png"_s.arg(i);
            item.open.kind = Open::Kind::Path;
            item.open.target = u"C:\\pics\\shot%1.png"_s.arg(i);
            items.append(item);
        }
        const auto native = [](const QString& name) {
            SearchResult r = fileRow(name);
            r.line = 1;
            return r;
        };

        ListSink sink;
        sink.rows = {native(u"last-query.txt"_s)};
        Merge merge(sink, catalog);
        merge.begin(1, u"报销"_s, {}, {}, true);
        QVERIFY(merge.contentOnly() && !merge.namesReady());
        merge.results(1, provider.id, command, {items.first()}, true, true);
        QVERIFY(!merge.answerHeld()); // a partial batch waits for the rest
        merge.results(1, provider.id, command, items.mid(1), false, false);
        QVERIFY(merge.answerHeld());
        QCOMPARE(sink.count(), 1); // held: the last query's row is still the list
        sink.rows.clear(); // showRows({})
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"shot0.png"_s, u"shot1.png"_s, u"shot2.png"_s}));
        QVERIFY(sink.row(0).isPlugin() && merge.contentRow(sink.row(0)));
        QCOMPARE(merge.contentEnd(), 0);
        sink.insert(merge.contentEnd(), native(u"a.txt"_s));
        sink.insert(merge.contentEnd(), native(u"b.txt"_s));
        QCOMPARE(merge.contentEnd(), 2);
        QVERIFY(!merge.contentRow(sink.row(1)));
        QCOMPARE(sink.names(), (QStringList {u"a.txt"_s, u"b.txt"_s, u"shot0.png"_s, u"shot1.png"_s, u"shot2.png"_s}));

        // Asked again: the list is this query's, so the answer goes in at
        // once; shot1 is gone, shot0 renamed in place.
        merge.begin(2, u"报销"_s, {}, {}, true);
        merge.namesShown();
        Items again = {items[0], items[2]};
        again[0].title = u"shot0 (2).png"_s;
        merge.results(2, provider.id, command, again, false, true);
        QVERIFY(!merge.answerHeld());
        QCOMPARE(sink.names(), (QStringList {u"a.txt"_s, u"b.txt"_s, u"shot0 (2).png"_s, u"shot2.png"_s}));
        QCOMPARE(merge.contentEnd(), 2);

        // An answer with no file to open holds nothing to show the list for.
        merge.begin(3, u"报销x"_s, {}, {}, true);
        merge.results(3, provider.id, command, {}, false, true);
        QVERIFY(!merge.answerHeld());
        Item text;
        text.id = u"t"_s;
        text.title = u"no file"_s;
        merge.results(3, provider.id, command, {text}, false, true);
        QVERIFY(!merge.answerHeld());
    }

    // GitHub #447: 内容 narrowed to kinds of file keeps a provider's rows to
    // files of those kinds (any case), in the folders given when there are
    // any; a row with no file (a mail) goes then. Cleared, all come back.
    void contentProviderRowsNarrowedToKinds()
    {
        Fixture f;
        Spec provider;
        provider.id = u"test.kinds"_s;
        provider.commandExtra = {{u"contentSearch"_s, true}};
        QVERIFY(!f.install(provider).isEmpty());
        const Catalog& catalog = f.host->catalog();
        const QString command = catalog.find(provider.id)->manifest->commands.first().id;
        Items items;
        const auto file = [&](const QString& id, const QString& path) {
            Item item;
            item.id = id;
            item.title = path.section(u'\\', -1);
            item.open.kind = Open::Kind::Path;
            item.open.target = path;
            items.append(item);
        };
        file(u"1"_s, u"C:\\pics\\牛蛙.JPG"_s);
        file(u"2"_s, u"C:\\docs\\牛蛙.docx"_s);
        file(u"3"_s, u"D:\\elsewhere\\牛蛙.png"_s);
        file(u"4"_s, u"C:\\pics\\no-extension"_s);
        Item mail;
        mail.id = u"5"_s;
        mail.title = u"牛蛙 mail"_s;
        mail.details = true;
        items.append(mail);

        ListSink sink;
        Merge merge(sink, catalog);
        const auto answer = [&](std::uint64_t id) {
            sink.rows.clear();
            merge.begin(id, u"牛蛙"_s, {}, {}, true);
            merge.namesShown();
            merge.results(id, provider.id, command, items, false, true);
            return sink.names();
        };
        merge.setContentKinds({u".jpg"_s, u"png"_s}, {});
        QCOMPARE(answer(1), (QStringList {u"牛蛙.JPG"_s, u"牛蛙.png"_s}));
        merge.setContentKinds({u"jpg"_s, u"png"_s}, {u"C:/pics"_s});
        QCOMPARE(answer(2), (QStringList {u"牛蛙.JPG"_s}));
        merge.setContentKinds({}, {});
        QCOMPARE(answer(3).size(), 5);
        // The files named among the words ("牛蛙 *.png", "牛蛙 ext:docx"),
        // by themselves and with a kind.
        merge.setContentFiles({u"*.png"_s});
        QCOMPARE(answer(4), (QStringList {u"牛蛙.png"_s}));
        merge.setContentFiles({u"ext:docx;jpg"_s, u"!*.jpg"_s});
        QCOMPARE(answer(5), (QStringList {u"牛蛙.docx"_s}));
        merge.setContentKinds({u"jpg"_s, u"png"_s}, {});
        merge.setContentFiles({u"牛*.j*"_s});
        QCOMPARE(answer(6), (QStringList {u"牛蛙.JPG"_s}));
        merge.setContentKinds({}, {});
        merge.setContentFiles({});
        QCOMPARE(answer(7).size(), 5);
    }

    // GitHub #202: in 内容, a provider's row with no file stays when it says
    // "details" (a mail), and holds the answer as a file's row does; one
    // with neither still goes. A once plugin's "details" counts for nothing.
    void contentProviderKeepsDetailsRows()
    {
        Fixture f;
        Spec provider;
        provider.id = u"test.mail"_s;
        provider.commandExtra = {{u"contentSearch"_s, true}};
        QVERIFY(!f.install(provider).isEmpty());
        Spec once = provider;
        once.id = u"test.oncemail"_s;
        once.mode = u"once"_s;
        once.role = u"--once"_s;
        once.keywords = {u"om"_s};
        QVERIFY(!f.install(once).isEmpty());
        const Catalog& catalog = f.host->catalog();
        const QString command = catalog.find(provider.id)->manifest->commands.first().id;
        Item mail;
        mail.id = u"m1"_s;
        mail.title = u"Invoice 发票"_s;
        mail.details = true;
        Item hint;
        hint.id = u"h"_s;
        hint.title = u"setup hint"_s;
        Item file;
        file.id = u"f"_s;
        file.title = u"a.png"_s;
        file.open.kind = Open::Kind::Path;
        file.open.target = u"C:\\pics\\a.png"_s;

        ListSink sink;
        Merge merge(sink, catalog);
        merge.begin(1, u"invoice"_s, {}, {}, true);
        merge.results(1, provider.id, command, {mail, hint}, false, true);
        QVERIFY(merge.answerHeld()); // the mail is something to show
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"Invoice 发票"_s}));
        QVERIFY(asksDetails(*sink.row(0).plugin));
        QVERIFY(merge.contentRow(sink.row(0)));
        merge.begin(2, u"invoice"_s, {}, {}, true);
        merge.namesShown();
        merge.results(2, provider.id, command, {file, mail, hint}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"Invoice 发票"_s, u"a.png"_s})); // the mail stays where it was

        ListSink onceSink;
        Merge onceMerge(onceSink, catalog);
        onceMerge.begin(3, u"invoice"_s, {}, {}, true);
        onceMerge.results(3, once.id, catalog.find(once.id)->manifest->commands.first().id, {mail}, false, true);
        QVERIFY(!onceMerge.answerHeld());
        onceMerge.namesShown();
        QCOMPARE(onceSink.count(), 0);
    }

    // 全部: a provider's first three rows are on the first screen, after the
    // first five name rows; the others stay last, below the native content.
    void contentProviderFirstRowsOnFirstScreen()
    {
        Fixture f;
        Spec provider;
        provider.id = u"test.ocr"_s;
        provider.commandExtra = {{u"contentSearch"_s, true}};
        QVERIFY(!f.install(provider).isEmpty());
        const Catalog& catalog = f.host->catalog();
        const QString command = catalog.find(provider.id)->manifest->commands.first().id;
        Items items;
        for (int i = 0; i < 5; ++i) {
            Item item;
            item.id = QString::number(i);
            item.title = u"pic%1.png"_s.arg(i);
            item.open.kind = Open::Kind::Path;
            item.open.target = u"C:\\pics\\pic%1.png"_s.arg(i);
            items.append(item);
        }
        const auto names = [](int n) {
            SearchResults rows;
            for (int i = 0; i < n; ++i)
                rows.append(fileRow(u"name%1.txt"_s.arg(i)));
            return rows;
        };

        // 10 names: pictures 0-2 at 5-7, pictures 3-4 last.
        {
            ListSink sink;
            sink.rows = names(10);
            Merge merge(sink, catalog);
            merge.begin(1, u"报销"_s);
            merge.namesShown();
            merge.results(1, provider.id, command, items, false, true);
            QCOMPARE(sink.count(), 15);
            QCOMPARE(sink.row(4).name, u"name4.txt"_s);
            QCOMPARE(sink.row(5).name, u"pic0.png"_s);
            QCOMPARE(sink.row(6).name, u"pic1.png"_s);
            QCOMPARE(sink.row(7).name, u"pic2.png"_s);
            QCOMPARE(sink.row(8).name, u"name5.txt"_s);
            QCOMPARE(sink.row(13).name, u"pic3.png"_s);
            QCOMPARE(sink.row(14).name, u"pic4.png"_s);
            QCOMPARE(merge.contentEnd(), 13);

            // A native content match goes above the last two, after the names.
            SearchResult hit = fileRow(u"note.txt"_s);
            hit.line = 3;
            sink.insert(merge.contentEnd(), hit);
            QCOMPARE(sink.row(13).name, u"note.txt"_s);
            QCOMPARE(sink.row(14).name, u"pic3.png"_s);

            // Answered again with the names grown: nothing doubled or lost.
            merge.results(1, provider.id, command, items, false, true);
            QCOMPARE(sink.count(), 16);
            QCOMPARE(sink.row(5).name, u"pic0.png"_s);
            QCOMPARE(sink.row(7).name, u"pic2.png"_s);
            sink.insert(10, fileRow(u"later.txt"_s)); // a name row found later
            merge.results(1, provider.id, command, items, false, true);
            QCOMPARE(sink.count(), 17);
            QCOMPARE(std::ranges::count_if(sink.rows, [&](const SearchResult& r) { return merge.contentRow(r); }), 5);
        }

        // Fewer than five names: the rows follow them at once.
        {
            ListSink sink;
            sink.rows = names(2);
            Merge merge(sink, catalog);
            merge.begin(2, u"报销"_s);
            merge.namesShown();
            merge.results(2, provider.id, command, items, false, true);
            QCOMPARE(sink.names(), (QStringList {u"name0.txt"_s, u"name1.txt"_s, u"pic0.png"_s, u"pic1.png"_s, u"pic2.png"_s,
                                        u"pic3.png"_s, u"pic4.png"_s}));
        }

        // Past the recent rows and the first five names; and an answer that
        // came before the names waits for them.
        {
            ListSink sink;
            Merge merge(sink, catalog);
            merge.begin(3, u"报销"_s);
            merge.results(3, provider.id, command, items, false, true);
            QCOMPARE(sink.count(), 0);
            sink.rows = names(8);
            sink.rows[0].recent = true;
            sink.rows[1].recent = true;
            merge.namesShown();
            QCOMPARE(sink.row(6).name, u"name6.txt"_s); // names 2-6 are the five after the recent two
            QCOMPARE(sink.row(7).name, u"pic0.png"_s);
            QCOMPARE(sink.row(9).name, u"pic2.png"_s);
            QCOMPARE(sink.row(10).name, u"name7.txt"_s);
        }
    }
    // ---- manifest ------------------------------------------------------------
    void manifestComplete()
    {
        const QByteArray json = R"({
          "manifest": 1, "id": "winshun.kill", "name": {"zh": "结束进程", "en": "Kill process"}, "version": "1.0.0",
          "author": "LingCore", "homepage": "github.com/LingCore/WinShun", "license": "MIT", "icon": "icon.png",
          "minWinShun": "0.7.0",
          "runtime": {"mode": "resident", "program": "powershell", "script": "kill.ps1", "idleExitSec": 600, "memoryMB": 256},
          "permissions": ["processes", {"files:read": ["%LOCALAPPDATA%\\Google"]}],
          "commands": [{
            "id": "kill", "keyword": ["kill", "jc"], "title": {"zh": "结束进程", "en": "Kill process"},
            "hint": {"zh": "进程名或 PID", "en": "Process name or PID"},
            "actions": [{"id": "kill", "title": {"zh": "结束", "en": "Kill"}, "key": "Enter"},
                        {"id": "killTree", "title": "连同子进程", "key": "Ctrl+Enter"}],
            "triggers": [{"regex": "^\\d{2,6}$", "minLength": 2, "maxLength": 6}, {"push": {"minLength": 3, "maxItems": 2}}],
            "cache": {"seconds": 60},
            "ai": {"description": "List running processes"}
          }],
          "settings": [{"key": "showSystem", "type": "bool", "title": {"zh": "也列出系统进程", "en": "Include system"}, "default": false}],
          "ai": {"expose": true}
        })";
        QString error;
        const std::optional<Manifest> m = Manifest::parse(json, &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QCOMPARE(m->id, u"winshun.kill"_s);
        QCOMPARE(m->name.pick(u"zh"_s), u"结束进程"_s);
        QCOMPARE(m->name.pick(u"en"_s), u"Kill process"_s);
        QCOMPARE(m->version, u"1.0.0"_s);
        QCOMPARE(m->author, u"LingCore"_s);
        QCOMPARE(m->icon, u"icon.png"_s);
        QVERIFY(m->runtime.has_value());
        QCOMPARE(m->runtime->mode, RunMode::Resident);
        QCOMPARE(m->runtime->program, Program::PowerShell);
        QCOMPARE(m->runtime->script, u"kill.ps1"_s);
        QCOMPARE(m->runtime->memoryMB, 256);
        QCOMPARE(m->runtime->timeoutMs, 1500); // the resident default
        QCOMPARE(m->runtime->debounceMs, 0);
        QVERIFY(m->permissions.has(Permission::Processes));
        QVERIFY(m->permissions.has(Permission::FilesRead));
        QVERIFY(!m->permissions.has(Permission::ClipboardRead));
        QCOMPARE(m->permissions.readPaths, QStringList {u"%LOCALAPPDATA%\\Google"_s});
        QCOMPARE(m->commands.size(), 1);
        const Command& c = m->commands.first();
        QCOMPARE(c.keywords, (QStringList {u"kill"_s, u"jc"_s}));
        QCOMPARE(c.hint.pick(u"en"_s), u"Process name or PID"_s);
        QVERIFY(c.history); // not said: in the search history (GitHub #395)
        QCOMPARE(c.actions.size(), 2);
        QCOMPARE(c.actions[1].title.pick(u"en"_s), u"连同子进程"_s); // a plain string serves both
        QCOMPARE(c.triggers.size(), 2);
        QCOMPARE(c.triggers[0].kind, Trigger::Kind::Regex);
        QCOMPARE(c.triggers[1].kind, Trigger::Kind::Push);
        QCOMPARE(c.triggers[1].maxItems, 2);
        QCOMPARE(c.cacheSeconds, 60);
        QVERIFY(!c.zeroCode());
        QCOMPARE(m->settings.size(), 1);
        QCOMPARE(m->settings[0].type, u"bool"_s);
        QVERIFY(m->aiExpose);
    }

    void manifestMinimal()
    {
        QString error;
        // (No "//" inside raw strings in this file: moc takes it for a comment and skips the class.)
        const auto m = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","run":{"url":"x.com/?q=%s"}}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QVERIFY(!m->runtime);
        QCOMPARE(m->commands[0].run.kind, Run::Kind::Url);
        QCOMPARE(m->commands[0].run.url, u"https://x.com/?q=%s"_s); // normalized as [WebSearch] entries are
        QVERIFY(m->commands[0].zeroCode());
        // Once defaults.
        const auto once = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"once","program":"python"},"commands":[{"id":"c"}]})", &error);
        QVERIFY2(once.has_value(), qPrintable(error));
        QCOMPARE(once->runtime->timeoutMs, 3000);
        QCOMPARE(once->runtime->debounceMs, 120);
        QCOMPARE(once->runtime->script, u"main.py"_s);
    }

    void sharedQtManifest()
    {
        Spec spec;
        spec.runtimeExtra = {{u"qt"_s, u"host"_s}, {u"qtVersion"_s, u"6.12"_s}};
        QString error;
        const auto valid = Manifest::parse(manifestFor(spec), &error);
        QVERIFY2(valid, qPrintable(error));
        QCOMPARE(valid->runtime->hostQtVersion, u"6.12"_s);
        for (const QString& version : {u""_s, u"6"_s, u"6.12-beta"_s, u"6.12.0.1"_s, u"-6.12"_s}) {
            spec.runtimeExtra.insert(u"qtVersion"_s, version);
            QVERIFY(!Manifest::parse(manifestFor(spec), &error));
        }
        spec.runtimeExtra.insert(u"qtVersion"_s, u"6.12.0"_s);
        spec.permissions = {u"elevated"_s}; // as administrator too (GitHub #255)
        const auto elevated = Manifest::parse(manifestFor(spec), &error);
        QVERIFY2(elevated, qPrintable(error));
        QVERIFY(elevated->permissions.has(Permission::Elevated));
        QCOMPARE(elevated->runtime->hostQtVersion, u"6.12.0"_s);
        spec.permissions.clear();
        spec.runtimeExtra.insert(u"program"_s, u"python"_s);
        QVERIFY(!Manifest::parse(manifestFor(spec), &error));
        spec.runtimeExtra = {{u"qtVersion"_s, u"6.12"_s}};
        QVERIFY(!Manifest::parse(manifestFor(spec), &error));
    }

    void sharedQtStartsWithoutBundledRuntime()
    {
        const QString runtimeDir = QDir::toNativeSeparators(QString::fromUtf8(WINSHUN_SHARED_QT_DIR));
        Fixture f([&](Host::Options& o) { o.appDir = runtimeDir; });
        Spec spec;
        spec.mode = u"once"_s;
        spec.role.clear();
        spec.permissions = {u"ui"_s};
        spec.runtimeExtra = {{u"qt"_s, u"host"_s}, {u"qtVersion"_s, QString::fromLatin1(qVersion())},
            {u"timeoutMs"_s, 10000}, {u"env"_s, QJsonObject {{u"PATH"_s, u"C:\\missing-qt"_s},
                {u"QML_IMPORT_PATH"_s, u"C:\\missing-qml"_s}, {u"QT_PLUGIN_PATH"_s, u"C:\\missing-plugins"_s}}}};
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        QVERIFY(QFile::remove(folder + u"/fake.exe"_s));
        QVERIFY(QFile::copy(QString::fromUtf8(WINSHUN_PLUGIN_QT), folder + u"/fake.exe"_s));
        QVERIFY(!QFileInfo::exists(folder + u"/Qt6Core.dll"_s));
        QVERIFY(f.host->query(u"fk runtime"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1, 15000), qPrintable(f.logs.join(u'\n')));
        const auto& items = f.finalFor(1)->items;
        QCOMPARE(items.size(), 1);
        QCOMPARE(items[0].title, u"shared Qt ready"_s);
        const auto data = items[0].data.toObject();
        QCOMPARE(data.value(u"qt"_s).toString(), QString::fromLatin1(qVersion()));
        QCOMPARE(data.value(u"dir"_s).toString(), runtimeDir);
        QCOMPARE(data.value(u"qml"_s).toString(), runtimeDir + u"\\qml"_s);
        QCOMPARE(data.value(u"path"_s).toString(), runtimeDir + u";C:\\missing-qt"_s);
        for (const QString& module : {u"coreFile"_s, u"platformFile"_s, u"basicFile"_s, u"layoutsFile"_s})
            QVERIFY2(data.value(module).toString().startsWith(runtimeDir + u'\\', Qt::CaseInsensitive), qPrintable(module + u": "_s + data.value(module).toString()));
    }

    void sharedQtRejectsBeforeStarting()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.runtimeExtra = {{u"qt"_s, u"host"_s}, {u"qtVersion"_s, u"99.1"_s}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk version"_s, Scope::All, 1));
        QVERIFY(f.waitFailure(1));
        QVERIFY(f.failureOf(1).contains(u"Qt 99.1"_s));
        QVERIFY(f.startedPids.empty());
        spec.runtimeExtra.insert(u"qtVersion"_s, QString::fromLatin1(qVersion()));
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk missing"_s, Scope::All, 2));
        QVERIFY(f.waitFailure(2));
        QVERIFY(f.failureOf(2).contains(u"运行时不完整"_s));
        QVERIFY(f.startedPids.empty());
    }

    void manifestMissingRequired_data()
    {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("expect");
        QTest::newRow("manifest") << u"manifest"_s << u"manifest"_s;
        QTest::newRow("id") << u"id"_s << u"id"_s;
        QTest::newRow("name") << u"name"_s << u"name"_s;
        QTest::newRow("version") << u"version"_s << u"version"_s;
        QTest::newRow("commands") << u"commands"_s << u"commands"_s;
    }
    void manifestMissingRequired()
    {
        QFETCH(QString, field);
        QFETCH(QString, expect);
        QJsonObject o = parseObject(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","run":{"folder":"C:\\"}}]})");
        o.remove(field);
        QString error;
        QVERIFY(!Manifest::parse(toJson(o), &error));
        QVERIFY2(error.contains(expect), qPrintable(error));
    }

    void manifestErrors()
    {
        QString error;
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"a b","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"commands[0].keyword 含空格"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","history":"no","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"commands[0].history 要是布尔值"_s), qPrintable(error));
        const auto kept = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","history":false,"run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(kept && !kept->commands.first().history, qPrintable(error));
        QVERIFY(!Manifest::parse(R"({"manifest":2,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"升级"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"A B","name":"X","version":"1","commands":[{"id":"c","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"id"_s), qPrintable(error));
        // A command with nothing to run it.
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c"}]})", &error));
        QVERIFY2(error.contains(u"runtime"_s), qPrintable(error));
        // Unknown permissions are refused (a newer Win顺 may know them).
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","permissions":["magic"],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"magic"_s), qPrintable(error));
        // Not JSON.
        QVERIFY(!Manifest::parse("{", &error));
        QVERIFY2(error.contains(u"JSON"_s), qPrintable(error));
        // An SVG icon: the installed Qt cannot draw one, and the message says what to use.
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","icon":"icon.svg","commands":[{"id":"c","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"PNG"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","icon":"c.SVG","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"commands[0].icon"_s) && error.contains(u"PNG"_s), qPrintable(error));
    }

    void manifestUnknownFieldsIgnored()
    {
        QString error;
        const auto m = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","future":{"x":1},"commands":[{"id":"c","run":{"folder":"C:\\"},"newThing":true}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
    }

    // GitHub #340: any plugin may say which command translates; the
    // screenshot's 翻译 asks the official one first, then the others.
    void translators()
    {
        QString error;
        const QByteArray resident = R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"resident","program":"python","script":"m.py"},"translate":%1,"commands":[{"id":"tr","keyword":"x"},{"id":"go","run":{"folder":"C:\\"}}]})";
        const auto m = Manifest::parse(QString::fromLatin1(resident).arg(u"\"tr\""_s).toUtf8(), &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QCOMPARE(m->translate, u"tr"_s);
        QVERIFY(!Manifest::parse(QString::fromLatin1(resident).arg(u"\"nope\""_s).toUtf8(), &error));
        QVERIFY2(error.contains(u"translate"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(QString::fromLatin1(resident).arg(u"true"_s).toUtf8(), &error));
        QVERIFY(!Manifest::parse(QString::fromLatin1(resident).arg(u"\"go\""_s).toUtf8(), &error)); // zero-code: nothing to answer with
        QVERIFY2(error.contains(u"零代码"_s), qPrintable(error));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString user = dir.filePath(u"user"_s);
        const auto put = [&](const QString& id, const QString& extra, const QString& command = u"tr"_s) {
            const QString json = uR"({"manifest":1,"id":"%1","name":"X","version":"1","runtime":{"mode":"resident","program":"python","script":"m.py"}%2,"commands":[{"id":"%3","keyword":"%3"}]})"_s
                                     .arg(id, extra, command);
            return writeFile(user + u'/' + id + u"/plugin.json"_s, json.toUtf8());
        };
        QVERIFY(put(u"a.other"_s, u",\"translate\":\"ot\""_s, u"ot"_s));
        QVERIFY(put(u"a.plain"_s, {})); // a "tr" of its own, not saying it translates
        QVERIFY(put(u"winshun.translate"_s, {})); // 2.2.x: says nothing, "tr" is its translation
        Catalog catalog(user, {});
        catalog.scan();
        const std::vector<Catalog::Translator> found = catalog.translators();
        QCOMPARE(found.size(), 2u);
        QCOMPARE(found[0].pluginId, u"winshun.translate"_s);
        QCOMPARE(found[0].commandId, u"tr"_s);
        QCOMPARE(found[1].pluginId, u"a.other"_s);
        QCOMPARE(found[1].commandId, u"ot"_s);
    }

    void manifestProgramEscape()
    {
        QString error;
        for (const char* program : {"..\\evil.exe", "C:\\evil.exe", "/evil.exe", "sub\\..\\..\\evil.exe"}) {
            const QByteArray json = toJson({{u"manifest"_s, 1}, {u"id"_s, u"a.b"_s}, {u"name"_s, u"X"_s}, {u"version"_s, u"1"_s},
                {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, QString::fromLatin1(program)}}},
                {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"c"_s}}}}});
            QVERIFY2(!Manifest::parse(json, &error), program);
            QVERIFY2(error.contains(u"runtime.program"_s), qPrintable(error));
        }
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"once","program":"python","script":"..\\x.py"},"commands":[{"id":"c"}]})", &error));
        QVERIFY2(error.contains(u"runtime.script"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"once","program":"python","env":{"WS_QUERY":"x"}},"commands":[{"id":"c"}]})", &error));
        QVERIFY2(error.contains(u"WS_"_s), qPrintable(error));
        const auto ok = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"once","program":"bin\\tool.exe"},"commands":[{"id":"c"}]})", &error);
        QVERIFY2(ok.has_value(), qPrintable(error));
        QCOMPARE(ok->runtime->program, Program::Exe);
        QCOMPARE(ok->runtime->programPath, u"bin\\tool.exe"_s);
    }

    // winshun:backup (GitHub #276) and the plugin it is for, as shipped.
    void manifestBackupPermission()
    {
        QCOMPARE(permissionName(Permission::WinshunBackup), u"winshun:backup"_s);
        QCOMPARE(permissionFromName(u"winshun:backup"), std::optional(Permission::WinshunBackup));
        QFile file(QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath(u"../src/cloudbackup-plugin/package/plugin.json"_s));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString error;
        const auto shipped = Manifest::parse(file.readAll(), &error);
        QVERIFY2(shipped.has_value(), qPrintable(error));
        QCOMPARE(shipped->id, u"winshun.cloudbackup"_s);
        QVERIFY(shipped->permissions.has(Permission::WinshunBackup));
        QVERIFY(shipped->permissions.has(Permission::Network));
        QVERIFY(shipped->permissions.has(Permission::Notifications)); // a failed backup is told by a toast
        QVERIFY(shipped->runtime.has_value());
        QCOMPARE(shipped->runtime->start, StartWhen::Eager);
        QCOMPARE(shipped->runtime->idleExitSec, 0);
    }

    // system:power (0.41.0, the power tool): known by its name, asked for in a manifest.
    void manifestPowerPermission()
    {
        QCOMPARE(permissionName(Permission::SystemPower), u"system:power"_s);
        QCOMPARE(permissionFromName(u"system:power"), std::optional(Permission::SystemPower));
        QString error;
        const auto m = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","minWinShun":"0.41.0",
            "permissions":["ui","system:power"],"runtime":{"mode":"resident","program":"bin\\tool.exe"},"commands":[{"id":"c"}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QVERIFY(m->permissions.has(Permission::SystemPower));
        QVERIFY(!m->permissions.has(Permission::SystemSettings)); // a permission of its own
        QVERIFY(m->permissions.names().contains(u"system:power"_s));
        const auto without = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","permissions":["system:settings"],
            "runtime":{"mode":"resident","program":"bin\\tool.exe"},"commands":[{"id":"c"}]})", &error);
        QVERIFY2(without.has_value(), qPrintable(error));
        QVERIFY(!without->permissions.has(Permission::SystemPower));
    }

    // selection:read (0.41.0, the selected_text tool): known by its name, asked for in a manifest.
    void manifestSelectionPermission()
    {
        QCOMPARE(permissionName(Permission::SelectionRead), u"selection:read"_s);
        QCOMPARE(permissionFromName(u"selection:read"), std::optional(Permission::SelectionRead));
        QCOMPARE(permissionFromName(u"selection:write"), std::optional(Permission::SelectionWrite));
        QString error;
        const auto m = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","minWinShun":"0.41.0",
            "permissions":["ui","selection:read"],"runtime":{"mode":"resident","program":"bin\\tool.exe"},"commands":[{"id":"c"}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QVERIFY(m->permissions.has(Permission::SelectionRead));
        QVERIFY(!m->permissions.has(Permission::ClipboardRead)); // a permission of its own
        QVERIFY(m->permissions.names().contains(u"selection:read"_s));
    }

    // `elevated`: only a plugin's own exe, never with the strict sandbox,
    // never zero-code; known by its name.
    void manifestElevated()
    {
        QString error;
        const auto ok = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","permissions":["elevated","ui"],"runtime":{"mode":"resident","program":"bin\\tool.exe"},"commands":[{"id":"c"}]})", &error);
        QVERIFY2(ok.has_value(), qPrintable(error));
        QVERIFY(ok->permissions.has(Permission::Elevated));
        QCOMPARE(permissionName(Permission::Elevated), u"elevated"_s);
        QVERIFY(ok->permissions.names().contains(u"elevated"_s));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","permissions":["elevated"],"runtime":{"mode":"once","program":"tool.exe","sandbox":"strict"},"commands":[{"id":"c"}]})", &error));
        QVERIFY2(error.contains(u"strict"_s), qPrintable(error));
        for (const char* program : {"python", "pwsh", "powershell", "node"}) {
            const QByteArray json = toJson({{u"manifest"_s, 1}, {u"id"_s, u"a.b"_s}, {u"name"_s, u"X"_s}, {u"version"_s, u"1"_s},
                {u"permissions"_s, QJsonArray {u"elevated"_s}},
                {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, QString::fromLatin1(program)}, {u"script"_s, u"main.x"_s}}},
                {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"c"_s}}}}});
            QVERIFY2(!Manifest::parse(json, &error), program);
            QVERIFY2(error.contains(u"exe"_s), qPrintable(error));
        }
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","permissions":["elevated"],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})", &error));
        QVERIFY2(error.contains(u"elevated"_s), qPrintable(error));
    }

    // The whole path with a host that plays an elevated Win顺 (its token is
    // not: the second runner then has the user's token, but every step is
    // the real one): a plugin with `elevated` runs from its own folder on the
    // elevated runner (instance numbers past 2^48, there and back through the
    // JSON), with its manifest's env and the user's environment; a resident
    // one too, and stops through it.
    void elevatedPluginsFollowTheHost()
    {
        Fixture f([&](Host::Options& o) { o.elevatedHost = true; });
        QVERIFY(f.host->hostElevated());
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--echo-env"_s};
        spec.permissions = {u"elevated"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"env"_s, QJsonObject {{u"FAKE_EXTRA"_s, u"aaaa"_s}}}};
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        QVERIFY(f.host->runsElevated(spec.id));

        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        const QJsonObject data = f.finalFor(1)->items[0].data.toObject();
        QCOMPARE(data.value(u"WS_PLUGIN_DIR"_s).toString(), folder);
        QVERIFY(data.value(u"self"_s).toString().startsWith(folder));
        QVERIFY2(QTest::qWaitFor([&] { return f.logs.join(u'\n').contains(u"管理员 runner 就绪"_s); }, 5000), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(data.value(u"FAKE_EXTRA"_s).toString(), u"aaaa"_s);
        QVERIFY(!data.value(u"WS_COMPONENTS_DIR"_s).toString().isEmpty());

        // A resident one: on the elevated runner from its first start.
        Spec resident;
        resident.id = u"test.resident"_s;
        resident.keywords = {u"rs"_s};
        resident.permissions = {u"elevated"_s};
        f.install(resident);
        QVERIFY(f.host->query(u"rs x"_s, Scope::All, 4));
        QVERIFY2(f.waitFinal(4), qPrintable(f.logs.join(u'\n')));
        QVERIFY(f.host->state(resident.id).elevated);
        QCOMPARE(f.host->state(resident.id).status, Host::State::Status::Running);

        // The runner with the user's normal rights cannot speak for the
        // elevated runner's plugins: its lines and exits for their instance
        // numbers are dropped.
        // (The first made: the elevated one comes at the first elevated start.)
        const QList<Runner*> runners = f.host->findChildren<Runner*>(Qt::FindDirectChildrenOnly);
        QCOMPARE(runners.size(), 2);
        Runner* normal = runners.first();
        for (std::uint64_t i = Host::kElevatedInstances; i < Host::kElevatedInstances + 16; ++i) {
            emit normal->line(i, R"({"jsonrpc":"2.0","method":"winshun/notify","params":{"title":"forged","text":"forged"}})");
            emit normal->instanceExited(i, 0, {}, false);
        }
        QTest::qWait(200);
        QVERIFY(f.host->state(resident.id).elevated);
        QCOMPARE(f.host->state(resident.id).status, Host::State::Status::Running);
        QVERIFY(!f.notices.join(u'\n').contains(u"forged"_s));
        QVERIFY(f.logs.join(u'\n').contains(u"不属于它的实例"_s));

        // Stopped through the elevated runner (the instance number routes it).
        f.host->setEnabled(resident.id, false);
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(resident.id).status == Host::State::Status::Off; }, 8000));
    }

    // Win顺 not elevated: a plugin with `elevated` runs as every plugin does.
    void elevatedPluginWithoutElevatedHost()
    {
        Fixture f([&](Host::Options& o) { o.elevatedHost = false; });
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--echo-env"_s};
        spec.permissions = {u"elevated"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        const QString folder = f.install(spec);
        QVERIFY(!f.host->runsElevated(spec.id));
        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(1)->items[0].data.toObject().value(u"WS_PLUGIN_DIR"_s).toString(), folder);
        QVERIFY(!f.logs.join(u'\n').contains(u"管理员 runner"_s));
    }

    // One that came with Win顺 (winshun.kill, GitHub #517), in Win顺's own
    // folder: elevated from there as any other.
    void bundledElevatedPluginRunsFromItsFolder()
    {
        Fixture f([&](Host::Options& o) {
            o.bundledPluginDir = o.dataRoot + u"/../bundled"_s;
            o.elevatedHost = true;
        });
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--echo-env"_s};
        spec.permissions = {u"elevated"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        const QString folder = QDir::toNativeSeparators(f.dir.path() + u"/bundled/"_s + spec.id);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(QFile::copy(kFake, folder + u"\\fake.exe"_s));
        QVERIFY(writeFile(folder + u"\\plugin.json"_s, manifestFor(spec)));
        f.host->catalog().scan();
        f.host->setEnabled(spec.id, true);

        QVERIFY(f.host->runsElevated(spec.id));
        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        const QJsonObject data = f.finalFor(1)->items[0].data.toObject();
        QCOMPARE(data.value(u"WS_PLUGIN_DIR"_s).toString(), folder);
        QVERIFY2(QTest::qWaitFor([&] { return f.logs.join(u'\n').contains(u"管理员 runner 就绪"_s); }, 5000), qPrintable(f.logs.join(u'\n')));
    }

    void textPick()
    {
        const Text both {u"中"_s, u"en"_s};
        QCOMPARE(both.pick(u"zh"_s), u"中"_s);
        QCOMPARE(both.pick(u"zh_TW"_s), u"中"_s);
        QCOMPARE(both.pick(u"en"_s), u"en"_s);
        QCOMPARE(both.pick(u"en-US"_s), u"en"_s);
        QCOMPARE((Text {u"中"_s, {}}).pick(u"en"_s), u"中"_s);
        QCOMPARE((Text {{}, u"en"_s}).pick(u"zh"_s), u"en"_s);
        const Text all = Text::fromObject({{u"zh"_s, u"简体"_s}, {u"zh_TW"_s, u"繁體"_s}, {u"en"_s, u"en"_s}, {u"ru"_s, u"ru"_s}});
        QCOMPARE(all.pick(u"zh_TW"_s), u"繁體"_s);
        QCOMPARE(all.pick(u"zh-Hant"_s), u"繁體"_s);
        QCOMPARE(all.pick(u"zh"_s), u"简体"_s);
        QCOMPARE(Text::fromObject({{u"zh-Hant"_s, u"正體"_s}}).pick(u"zh_TW"_s), u"正體"_s);
    }

    void versionCompare()
    {
        QVERIFY(compareVersions(u"1.2.0", u"1.10") < 0);
        QVERIFY(compareVersions(u"1.10", u"1.2.0") > 0);
        QCOMPARE(compareVersions(u"1.2", u"1.2.0"), 0);
        QVERIFY(compareVersions(u"1.0.0-beta", u"1.0.0") < 0);
        QVERIFY(compareVersions(u"2", u"1.9.9") > 0);
    }

    // ---- finding Python ------------------------------------------------------
    // python.exe itself, never a launcher that starts it as a child: the
    // job of a plugin without the processes permission forbids the child.
    void pythonVenvHome()
    {
        using programs::venvHome;
        QCOMPARE(venvHome("home = C:\\Python312\ninclude-system-site-packages = false\nversion = 3.12.4\n"), u"C:\\Python312"_s);
        QCOMPARE(venvHome("version = 3.12.14\r\nhome = D:\\uv\\python\\cpython-3.12-windows-x86_64-none\r\n"),
            u"D:\\uv\\python\\cpython-3.12-windows-x86_64-none"_s);
        QCOMPARE(venvHome("\xEF\xBB\xBFhome=E:\\x\n"), u"E:\\x"_s);
        QCOMPARE(venvHome("  HOME  =   C:\\Program Files\\Python 3.12  \n"), u"C:\\Program Files\\Python 3.12"_s);
        QCOMPARE(venvHome("homeless = C:\\no\nhome = C:\\yes"), u"C:\\yes"_s);
        QCOMPARE(venvHome("home = C:\\用户\\张三\\py\n"), u"C:\\用户\\张三\\py"_s);
        QCOMPARE(venvHome("= C:\\no\nversion = 3.12\n"), QString());
        QCOMPARE(venvHome(""), QString());
    }

    void pythonUvTrampolineTail()
    {
        const auto tail = [](const QByteArray& path, const QByteArray& magic, qsizetype claimed = -1) {
            const quint32 length = qToLittleEndian(quint32(claimed < 0 ? path.size() : claimed));
            return QByteArray("MZ the trampoline's code ") + path + QByteArray(reinterpret_cast<const char*>(&length), sizeof length) + magic;
        };
        const QString target = u"C:\\Users\\张三\\AppData\\Roaming\\uv\\python\\cpython-3.12-windows-x86_64-none\\python.exe"_s;
        std::optional<programs::UvTrampoline> t = programs::uvTrampolineTail(tail(target.toUtf8(), "UVPY"));
        QVERIFY(t);
        QVERIFY(t->kind == programs::UvTrampoline::Kind::Python);
        QCOMPARE(t->target, target);
        t = programs::uvTrampolineTail(tail("C:\\tools\\python.exe", "UVSC"));
        QVERIFY(t);
        QVERIFY(t->kind == programs::UvTrampoline::Kind::Script);
        QCOMPARE(t->target, u"C:\\tools\\python.exe"_s);
        QVERIFY(!programs::uvTrampolineTail(tail("C:\\x.exe", "UVXX")));
        QVERIFY(!programs::uvTrampolineTail(tail("C:\\x.exe", "UVPY", 0)));
        QVERIFY(!programs::uvTrampolineTail(tail("C:\\x.exe", "UVPY", 4096))); // longer than what is there
        QVERIFY(!programs::uvTrampolineTail("UVPY"));
        QVERIFY(!programs::uvTrampolineTail(QByteArrayView()));
    }

    // uv's bin folder (`uv python install --default` puts it on PATH): a
    // python.exe that starts the managed interpreter as a child.
    void pythonUvTrampolines()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = QDir::toNativeSeparators(temp.path());
        const QString real = root + u"\\python\\cpython-3.12.14-windows-x86_64-none\\python.exe"_s;
        QVERIFY(copyFake(real));
        QVERIFY(!programs::uvTrampoline(real));
        QString why;
        std::optional<programs::Python> python = programs::resolvePython(real, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, real);
        QVERIFY(python->venvLauncher.isEmpty());

        // An absolute target, and one from the trampoline's folder.
        const QString bin = root + u"\\bin\\python.exe"_s;
        QVERIFY(makeUvTrampoline(bin, 2, real));
        std::optional<programs::UvTrampoline> t = programs::uvTrampoline(bin);
        QVERIFY(t);
        QVERIFY(t->kind == programs::UvTrampoline::Kind::Python);
        QCOMPARE(t->target, real);
        python = programs::resolvePython(bin, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, real);
        QVERIFY(python->venvLauncher.isEmpty());
        const QString relative = root + u"\\bin\\python3.exe"_s;
        QVERIFY(makeUvTrampoline(relative, 2, u"..\\python\\cpython-3.12.14-windows-x86_64-none\\python.exe"_s));
        python = programs::resolvePython(relative, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, real);

        // The older kind, the path after the exe.
        const QString old = root + u"\\old\\python.exe"_s;
        QVERIFY(makeOldUvTrampoline(old, "UVPY", real));
        t = programs::uvTrampoline(old);
        QVERIFY(t);
        QVERIFY(t->kind == programs::UvTrampoline::Kind::Python);
        QCOMPARE(t->target, real);
        python = programs::resolvePython(old, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, real);

        // Leading nowhere, and saying why: a script's launcher, an
        // interpreter uninstalled since, a loop.
        const QString script = root + u"\\bin\\black.exe"_s;
        QVERIFY(makeUvTrampoline(script, 1, real));
        QVERIFY(!programs::resolvePython(script, &why));
        QVERIFY2(why.contains(script) && why.contains(u"脚本"_s), qPrintable(why));
        const QString gone = root + u"\\python\\cpython-3.11.9-windows-x86_64-none\\python.exe"_s;
        const QString stale = root + u"\\bin\\python3.11.exe"_s;
        QVERIFY(makeUvTrampoline(stale, 2, gone));
        QVERIFY(!programs::resolvePython(stale, &why));
        QVERIFY2(why.contains(gone) && why.contains(u"uv python install"_s), qPrintable(why));
        const QString loop = root + u"\\loop\\python.exe"_s;
        QVERIFY(makeUvTrampoline(loop, 2, u"python.exe"_s));
        QVERIFY(!programs::resolvePython(loop, &why));
        QVERIFY2(why.contains(u"太多"_s), qPrintable(why));
        // A kind a newer uv may bring.
        const QString newer = root + u"\\newer\\python.exe"_s;
        QVERIFY(makeUvTrampoline(newer, 3, real));
        t = programs::uvTrampoline(newer);
        QVERIFY(t);
        QVERIFY(t->kind == programs::UvTrampoline::Kind::Unknown);
        QVERIFY(!programs::resolvePython(newer, &why));
        QVERIFY2(why.contains(u"不认得"_s), qPrintable(why));
    }

    // A venv's python.exe -- CPython's venv launcher, or uv's trampoline --
    // starts home\python.exe as a child: that one is started instead, told
    // the venv the way the launcher tells it.
    void pythonVenvs()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = QDir::toNativeSeparators(temp.path());
        const QString base = root + u"\\base\\python.exe"_s;
        QVERIFY(copyFake(base));
        QString why;

        const QString venv = root + u"\\venv\\Scripts\\python.exe"_s;
        QVERIFY(copyFake(venv));
        QVERIFY(writeFile(root + u"\\venv\\pyvenv.cfg"_s,
            (u"home = "_s + root + u"\\base\r\ninclude-system-site-packages = false\r\nversion = 3.12.14\r\n"_s).toUtf8()));
        std::optional<programs::Python> python = programs::resolvePython(venv, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, base);
        QCOMPARE(python->venvLauncher, venv);

        const QString uvVenv = root + u"\\.venv\\Scripts\\python.exe"_s;
        QVERIFY(makeUvTrampoline(uvVenv, 2, base));
        QVERIFY(writeFile(root + u"\\.venv\\pyvenv.cfg"_s,
            (u"home = "_s + root + u"\\base\nimplementation = CPython\nuv = 0.9.5\nversion_info = 3.12.14\ninclude-system-site-packages = false\n"_s)
                .toUtf8()));
        python = programs::resolvePython(uvVenv, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, base);
        QCOMPARE(python->venvLauncher, uvVenv);

        // pyvenv.cfg beside python.exe counts too (getpath looks there next).
        const QString flat = root + u"\\flat\\python.exe"_s;
        QVERIFY(copyFake(flat));
        QVERIFY(writeFile(root + u"\\flat\\pyvenv.cfg"_s, (u"home = "_s + root + u"\\base\n"_s).toUtf8()));
        python = programs::resolvePython(flat, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, base);
        QCOMPARE(python->venvLauncher, flat);

        const QString broken = root + u"\\broken\\Scripts\\python.exe"_s;
        QVERIFY(copyFake(broken));
        QVERIFY(writeFile(root + u"\\broken\\pyvenv.cfg"_s, (u"home = "_s + root + u"\\nothing\n"_s).toUtf8()));
        QVERIFY(!programs::resolvePython(broken, &why));
        QVERIFY2(why.contains(broken) && why.contains(u"home 里没有 python.exe"_s), qPrintable(why));
        QVERIFY(writeFile(root + u"\\broken\\pyvenv.cfg"_s, "version = 3.12.14\n"));
        QVERIFY(!programs::resolvePython(broken, &why));
        QVERIFY2(why.contains(u"没写 home"_s), qPrintable(why));
        // One that cannot be read (another program holds it) says so.
        QVERIFY(writeFile(root + u"\\broken\\pyvenv.cfg"_s, (u"home = "_s + root + u"\\base\n"_s).toUtf8()));
        const std::wstring cfg = (root + u"\\broken\\pyvenv.cfg"_s).toStdWString();
        const HANDLE held = ::CreateFileW(cfg.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(held != INVALID_HANDLE_VALUE);
        const bool resolved = programs::resolvePython(broken, &why).has_value();
        ::CloseHandle(held);
        QVERIFY(!resolved);
        QVERIFY2(why.contains(u"读不了"_s), qPrintable(why));
    }

    void pythonInstallManager()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = QDir::toNativeSeparators(temp.path());
        const QString manager = root + u"\\PyManager\\python.exe"_s;
        QVERIFY(makePythonLauncher(manager, u"Python Install Manager"_s));
        QString why;
        QVERIFY(!programs::resolvePython(manager, &why));
        QVERIFY2(why.contains(u"Python 安装管理器"_s) && why.contains(u"py install"_s), qPrintable(why));

        const QString real = root + u"\\解释器\\python.exe"_s;
        QVERIFY(copyFake(real));
        const QString oldPath = qEnvironmentVariable("PATH");
        const QByteArray oldCompanies = qgetenv("WINSHUN_TEST_PYTHON_COMPANIES");
        const auto restore = qScopeGuard([&] {
            ::_wputenv_s(L"PATH", reinterpret_cast<const wchar_t*>(oldPath.utf16()));
            if (oldCompanies.isNull())
                qunsetenv("WINSHUN_TEST_PYTHON_COMPANIES");
            else
                qputenv("WINSHUN_TEST_PYTHON_COMPANIES", oldCompanies);
        });
        const PythonOverride reset;
        qputenv("WINSHUN_TEST_PYTHON_COMPANIES", "none");
        const QString searchPath = QFileInfo(manager).path() + u';' + QFileInfo(real).path();
        ::_wputenv_s(L"PATH", reinterpret_cast<const wchar_t*>(searchPath.utf16()));
        programs::setOverride(Program::Python, {});
        QCOMPARE(programs::find(Program::Python, &why), real);

        // With only the manager available, explain what to install instead of
        // starting an installer inside a plugin's one-process job.
        ::_wputenv_s(L"PATH", reinterpret_cast<const wchar_t*>(QFileInfo(manager).path().utf16()));
        programs::setOverride(Program::Python, {});
        QVERIFY(programs::find(Program::Python, &why).isEmpty());
        QVERIFY2(why.contains(u"py install"_s), qPrintable(why));

        const QString alias = root + u"\\bin\\python.exe"_s;
        QVERIFY(makePythonLauncher(alias, u"Python launcher"_s));
        const QString targetFile = alias + u".__target__"_s;
        QVERIFY(writeFile(targetFile, real.toUtf8()));
        const auto python = programs::resolvePython(alias, &why);
        QVERIFY2(python, qPrintable(why));
        QCOMPARE(python->exe, real);
        QVERIFY(python->venvLauncher.isEmpty());
        QVERIFY(QFile::remove(targetFile));
        QVERIFY(!programs::resolvePython(alias, &why));
        QVERIFY2(why.contains(u"启动器"_s), qPrintable(why));
        QVERIFY(writeFile(targetFile, (root + u"\\gone\\python.exe"_s).toUtf8()));
        QVERIFY(!programs::resolvePython(alias, &why));
        QVERIFY2(why.contains(u"不存在"_s), qPrintable(why));
        QVERIFY(writeFile(targetFile, "relative\\python.exe"));
        QVERIFY(!programs::resolvePython(alias, &why));
        QVERIFY2(why.contains(u"绝对路径"_s), qPrintable(why));
        QVERIFY(writeFile(targetFile, QByteArray(32 * 1024 + 1, 'x')));
        QVERIFY(!programs::resolvePython(alias, &why));
        QVERIFY2(why.contains(u"绝对路径"_s), qPrintable(why));
        QVERIFY(writeFile(targetFile, alias.toUtf8()));
        QVERIFY(!programs::resolvePython(alias, &why));
        QVERIFY2(why.contains(u"太多"_s), qPrintable(why));
        QVERIFY(writeFile(targetFile, real.toUtf8()));
        QVERIFY(writeFile(alias + u".__script__.py"_s, "print('tool')\n"));
        QVERIFY(!programs::resolvePython(alias, &why));
        QVERIFY2(why.contains(u"脚本"_s), qPrintable(why));
    }

    void pythonRefusals()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = QDir::toNativeSeparators(temp.path());
        QString why;
        QVERIFY(!programs::resolvePython(root + u"\\none\\python.exe"_s, &why));
        QVERIFY2(why.contains(u"不存在"_s), qPrintable(why));
        QVERIFY(QDir().mkpath(root + u"\\folder\\python.exe"_s));
        QVERIFY(!programs::resolvePython(root + u"\\folder\\python.exe"_s, &why));
        QVERIFY2(why.contains(u"文件夹"_s), qPrintable(why));
        QVERIFY(writeFile(root + u"\\shims\\python.bat"_s, "@python3.12.exe %*\r\n"));
        QVERIFY(!programs::resolvePython(root + u"\\shims\\python.bat"_s, &why));
        QVERIFY2(why.contains(u"不是 exe"_s), qPrintable(why));
        QVERIFY(copyFake(root + u"\\Microsoft\\WindowsApps\\python.exe"_s));
        QVERIFY(!programs::resolvePython(root + u"\\Microsoft\\WindowsApps\\python.exe"_s, &why));
        QVERIFY2(why.contains(u"Microsoft Store"_s), qPrintable(why));
        QVERIFY(copyFake(root + u"\\launcher\\py.exe"_s));
        QVERIFY(!programs::resolvePython(root + u"\\launcher\\py.exe"_s, &why));
        QVERIFY2(why.contains(u"启动器"_s), qPrintable(why));
    }

    // PEP 514: python.org's (PythonCore), uv's (Astral), Anaconda's …
    void pythonRegistry()
    {
        const ScratchKey scratch;
        const QString root = u"C:\\py"_s;
        const QString py = u"Python\\"_s;
        // python.org's older installers wrote only the folder.
        QVERIFY(scratch.set(py + u"PythonCore\\3.10\\InstallPath"_s, nullptr, root + u"\\Python310\\"_s));
        QVERIFY(scratch.set(py + u"PythonCore\\3.10"_s, L"SysVersion", u"3.10"_s));
        QVERIFY(scratch.set(py + u"PythonCore\\3.10"_s, L"Version", u"3.10.11"_s));
        QVERIFY(scratch.set(py + u"PythonCore\\3.13\\InstallPath"_s, L"ExecutablePath", root + u"\\Python313\\python.exe"_s));
        QVERIFY(scratch.set(py + u"PythonCore\\2.7\\InstallPath"_s, nullptr, root + u"\\Python27"_s));
        // What uv writes (without --no-registry).
        const QString uv = root + u"\\uv\\cpython-3.12.14-windows-x86_64-none"_s;
        QVERIFY(scratch.set(py + u"Astral\\CPython3.12.14\\InstallPath"_s, nullptr, uv));
        QVERIFY(scratch.set(py + u"Astral\\CPython3.12.14\\InstallPath"_s, L"ExecutablePath", uv + u"\\python.exe"_s));
        QVERIFY(scratch.set(py + u"Astral\\CPython3.12.14"_s, L"SysVersion", u"3.12"_s));
        QVERIFY(scratch.set(py + u"Astral\\CPython3.12.14"_s, L"Version", u"3.12.14"_s));
        // Anaconda's Version is its own.
        QVERIFY(scratch.set(py + u"ContinuumAnalytics\\Anaconda39-64\\InstallPath"_s, L"ExecutablePath", root + u"\\anaconda3\\python.exe"_s));
        QVERIFY(scratch.set(py + u"ContinuumAnalytics\\Anaconda39-64"_s, L"SysVersion", u"3.9"_s));
        QVERIFY(scratch.set(py + u"ContinuumAnalytics\\Anaconda39-64"_s, L"Version", u"2022.10"_s));
        // py.exe's own; entries that run nothing (no ExecutablePath: only
        // PythonCore's folder counts).
        QVERIFY(scratch.set(py + u"PyLauncher\\3\\InstallPath"_s, L"ExecutablePath", root + u"\\py.exe"_s));
        QVERIFY(scratch.set(py + u"Astral\\CPython3.11.9"_s, L"SysVersion", u"3.11"_s));
        QVERIFY(scratch.set(py + u"Astral\\CPython3.11.8\\InstallPath"_s, nullptr, root + u"\\uv\\old"_s));

        const QList<programs::RegisteredPython> all = programs::registeredPythons(scratch.root() + u"\\Python"_s);
        QStringList seen;
        for (const programs::RegisteredPython& r : all)
            seen.push_back(r.company + u'/' + r.tag + u'=' + r.version.toString() + u' ' + r.exe);
        seen.sort();
        QCOMPARE(seen, (QStringList {
            u"Astral/CPython3.12.14=3.12.14 "_s + uv + u"\\python.exe"_s,
            u"ContinuumAnalytics/Anaconda39-64=3.9 "_s + root + u"\\anaconda3\\python.exe"_s,
            u"PythonCore/2.7=2.7 "_s + root + u"\\Python27\\python.exe"_s,
            u"PythonCore/3.10=3.10.11 "_s + root + u"\\Python310\\python.exe"_s,
            u"PythonCore/3.13=3.13 "_s + root + u"\\Python313\\python.exe"_s,
        }));
        // python.org's first, as py.exe has it, then the others; the newest first in each.
        QStringList order;
        for (const programs::RegisteredPython& r : programs::ranked(all))
            order.push_back(r.company + u'/' + r.tag);
        QCOMPARE(order, (QStringList {u"PythonCore/3.13"_s, u"PythonCore/3.10"_s, u"Astral/CPython3.12.14"_s, u"ContinuumAnalytics/Anaconda39-64"_s}));
        // Reading creates nothing.
        QVERIFY(!scratch.exists(py + u"Astral\\CPython3.11.9\\InstallPath"_s));
        QVERIFY(programs::registeredPythons(scratch.root() + u"\\Missing\\Python"_s).isEmpty());
        QVERIFY(!scratch.exists(u"Missing"_s));
    }

    void pythonLaunchFor()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = QDir::toNativeSeparators(temp.path());
        const QString base = root + u"\\base\\python.exe"_s;
        QVERIFY(copyFake(base));
        const QString venv = root + u"\\.venv\\Scripts\\python.exe"_s;
        QVERIFY(makeUvTrampoline(venv, 2, base));
        QVERIFY(writeFile(root + u"\\.venv\\pyvenv.cfg"_s, (u"home = "_s + root + u"\\base\n"_s).toUtf8()));
        const QString bin = root + u"\\bin\\python.exe"_s;
        QVERIFY(makeUvTrampoline(bin, 2, base));
        const QString plugin = root + u"\\plugin"_s;
        QVERIFY(writeFile(plugin + u"\\main.py"_s, "print('{}')\n"));
        Runtime runtime;
        runtime.program = Program::Python;
        runtime.script = u"main.py"_s;
        const PythonOverride reset;
        QString error;

        programs::setOverride(Program::Python, venv);
        std::optional<programs::Launch> launch = programs::launchFor(runtime, plugin, &error);
        QVERIFY2(launch, qPrintable(error));
        QCOMPARE(launch->exe, base);
        QCOMPARE(launch->args, (QStringList {u"-u"_s, u"-X"_s, u"utf8"_s, plugin + u"\\main.py"_s}));
        QVERIFY(launch->env.contains(std::pair {u"__PYVENV_LAUNCHER__"_s, venv}));
        QVERIFY(launch->env.contains(std::pair {u"PYTHONIOENCODING"_s, u"utf-8"_s}));
        QCOMPARE(programs::find(Program::Python), base);

        // The venv made again over another Python: looked up again.
        const QString base2 = root + u"\\base2\\python.exe"_s;
        QVERIFY(copyFake(base2));
        QVERIFY(writeFile(root + u"\\.venv\\pyvenv.cfg"_s, (u"home = "_s + root + u"\\base2\n"_s).toUtf8()));
        {
            QFile cfg(root + u"\\.venv\\pyvenv.cfg"_s);
            QVERIFY(cfg.open(QIODevice::ReadWrite));
            QVERIFY(cfg.setFileTime(QDateTime::currentDateTime().addSecs(60), QFileDevice::FileModificationTime));
        }
        launch = programs::launchFor(runtime, plugin, &error);
        QVERIFY2(launch, qPrintable(error));
        QCOMPARE(launch->exe, base2);

        programs::setOverride(Program::Python, bin);
        launch = programs::launchFor(runtime, plugin, &error);
        QVERIFY2(launch, qPrintable(error));
        QCOMPARE(launch->exe, base);
        QVERIFY(std::none_of(launch->env.cbegin(), launch->env.cend(), [](const auto& e) { return e.first == u"__PYVENV_LAUNCHER__"_s; }));

        // The card says why.
        const QString py = root + u"\\launcher\\py.exe"_s;
        QVERIFY(copyFake(py));
        programs::setOverride(Program::Python, py);
        QVERIFY(!programs::launchFor(runtime, plugin, &error));
        QVERIFY2(error.contains(py) && error.contains(u"启动器"_s), qPrintable(error));
        QString hint;
        QVERIFY(programs::find(Program::Python, &hint).isEmpty());
        QCOMPARE(hint, error);
        programs::setOverride(Program::Python, root + u"\\gone\\python.exe"_s);
        QVERIFY(!programs::launchFor(runtime, plugin, &error));
        QCOMPARE(error, u"找不到 %1"_s.arg(root + u"\\gone\\python.exe"_s));
    }

    // ---- items ---------------------------------------------------------------
    void itemsMapping()
    {
        const Item item = parseItem(parseObject(R"({"id":"pid-1","title":"notepad.exe","subtitle":"PID 1","subtitleAway":"Up, then Enter","icon":"file:C:\\Windows\\notepad.exe",
            "score":180,"match":"notepad 记事本","autocomplete":"kill notepad","open":{"path":"C:\\x.txt","args":"-a"},"copy":"1","preview":{"text":"p"},
            "actions":[{"id":"kill","title":{"zh":"结束","en":"Kill"},"key":"Enter"}],"valid":false,"data":{"pid":1}})"));
        QCOMPARE(item.id, u"pid-1"_s);
        QCOMPARE(item.title, u"notepad.exe"_s);
        QCOMPARE(item.subtitle, u"PID 1"_s);
        QCOMPARE(item.subtitleAway, u"Up, then Enter"_s);
        const Item dictionaryItem = parseItem(parseObject(R"({"title":"word","partOfSpeech":"n."})"));
        QCOMPARE(dictionaryItem.partOfSpeech, u"n."_s);
        QCOMPARE(itemToJson(dictionaryItem).value(u"partOfSpeech"_s).toString(), u"n."_s);
        const Item heading = parseItem(parseObject(R"({"title":"Dictionary","presentation":"heading"})"));
        QCOMPARE(itemToJson(heading).value(u"presentation"_s).toString(), u"heading"_s);
        QCOMPARE(item.icon.kind, IconSpec::Kind::File);
        QCOMPARE(item.icon.value, u"C:\\Windows\\notepad.exe"_s);
        QCOMPARE(item.score, 100); // clamped
        QVERIFY(item.hasScore);
        QCOMPARE(item.match, u"notepad 记事本"_s);
        QCOMPARE(item.autocomplete, u"kill notepad"_s);
        QCOMPARE(item.open.kind, Open::Kind::Path);
        QCOMPARE(item.open.target, u"C:\\x.txt"_s);
        QCOMPARE(item.open.args, u"-a"_s);
        QCOMPARE(item.copy, u"1"_s);
        QCOMPARE(item.previewText, u"p"_s);
        QCOMPARE(item.actions.size(), 1);
        QCOMPARE(item.actions[0].title.pick(u"zh"_s), u"结束"_s);
        QVERIFY(!item.valid);
        QCOMPARE(item.data.toObject().value(u"pid"_s).toInt(), 1);
        // Defaults.
        const Item plain = parseItem(parseObject(R"({"title":"t","open":{"url":"mailto:a@b.c"}})"));
        QCOMPARE(plain.score, 50);
        QVERIFY(!plain.hasScore);
        QVERIFY(plain.valid);
        QCOMPARE(plain.open.kind, Open::Kind::Url);
        QCOMPARE(parseItem(parseObject(R"({"title":"t","score":-5})")).score, 0);
        // Back to JSON for the action request.
        const QJsonObject back = itemToJson(item);
        QCOMPARE(back.value(u"id"_s).toString(), u"pid-1"_s);
        QCOMPARE(back.value(u"data"_s).toObject().value(u"pid"_s).toInt(), 1);
        QCOMPARE(back.value(u"open"_s).toObject().value(u"path"_s).toString(), u"C:\\x.txt"_s);
        QCOMPARE(back.value(u"subtitleAway"_s).toString(), u"Up, then Enter"_s);
        QVERIFY(!itemToJson(plain).contains(u"subtitleAway"_s));
        // A one-time code: copied without a trace in the clipboard histories (GitHub #812).
        const Item code = parseItem(parseObject(R"({"title":"481 207","copy":"481207","secret":true})"));
        QVERIFY(code.secret && !item.secret);
        QVERIFY(itemToJson(code).value(u"secret"_s).toBool());
        const Effects copied = parseEffects(parseObject(R"({"effects":[{"type":"copy","text":"481207","secret":true},{"type":"copy","text":"c"}]})"));
        QVERIFY(copied[0].secret && !copied[1].secret);
    }

    void itemMetadata()
    {
        const Item item = parseItem(parseObject(R"({"title":"report.xlsx","modified":"2026-01-15T08:00:00Z","created":1700000000,"size":0})"));
        QCOMPARE(item.modified, std::uint32_t(QDateTime::fromString(u"2026-01-15T08:00:00Z"_s, Qt::ISODate).toSecsSinceEpoch()));
        QCOMPARE(item.created, std::uint32_t(1700000000));
        QCOMPARE(item.size, qint64(0));
        QCOMPARE(parseItem(itemToJson(item)), item);
        const Item invalid = parseItem(parseObject(R"({"title":"bad","modified":"invalid","created":-1,"size":-1})"));
        QCOMPARE(invalid.modified, std::uint32_t(0));
        QCOMPARE(invalid.created, std::uint32_t(0));
        QCOMPARE(invalid.size, qint64(-1));
        for (const auto* json : {R"({"title":"fraction","size":1.5})", R"({"title":"string","size":"100"})", R"({"title":"huge","size":1e30})"})
            QCOMPARE(parseItem(parseObject(json)).size, qint64(-1));
    }

    void itemsIcons()
    {
        QCOMPARE(parseIcon(u"ext:pdf"_s).kind, IconSpec::Kind::Ext);
        QCOMPARE(parseIcon(u"ext:pdf"_s).value, u"pdf"_s);
        QCOMPARE(parseIcon(u"app:Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"_s).kind, IconSpec::Kind::App);
        QCOMPARE(parseIcon(u"glyph:U+E8E5"_s).kind, IconSpec::Kind::Glyph);
        // A named Phosphor icon, in either weight: the whole spec is kept.
        QCOMPARE(parseIcon(u"ph:heart"_s).kind, IconSpec::Kind::Phosphor);
        QCOMPARE(parseIcon(u"ph:heart"_s).value, u"ph:heart"_s);
        QCOMPARE(parseIcon(u"ph-fill:heart"_s).kind, IconSpec::Kind::Phosphor);
        QCOMPARE(parseIcon(u"ph-fill:heart"_s).value, u"ph-fill:heart"_s);
        QCOMPARE(parseIcon(u"ph:Heart"_s).kind, IconSpec::Kind::None); // names are lowercase
        QCOMPARE(parseIcon(u"PH-Fill:heart"_s).value, u"ph-fill:heart"_s); // the prefix in any case, kept in lower case
        QCOMPARE(parseIcon(u"ph:"_s + QString(65, u'a')).kind, IconSpec::Kind::None); // longer than any name
        QCOMPARE(parseIcon(u"ph:"_s).kind, IconSpec::Kind::None);
        QCOMPARE(parseIcon(u"color:#ff8800"_s).kind, IconSpec::Kind::Color);
        QCOMPARE(parseIcon(u"color:#ff8800"_s).value, u"#ff8800"_s);
        QCOMPARE(parseIcon(u"icon.png"_s).kind, IconSpec::Kind::PluginFile);
        QCOMPARE(parseIcon(u"icons/a.svg"_s).kind, IconSpec::Kind::None); // no SVG support in the installed Qt
        QCOMPARE(parseIcon(u"data:image/png;base64,iVBORw0KGgo="_s).kind, IconSpec::Kind::Data);
        QCOMPARE(parseIcon(u"data:text/plain,hi"_s).kind, IconSpec::Kind::None);
        // A site's icon: only its home page is kept, never the path.
        QCOMPARE(parseIcon(u"site:https://github.com/LingCore/WinShun?tab=1"_s),
            (IconSpec {IconSpec::Kind::Site, u"https://github.com/"_s}));
        QCOMPARE(parseIcon(u"site:http://192.168.1.2:5244/dav/a"_s).value, u"http://192.168.1.2:5244/"_s);
        QCOMPARE(parseIcon(u"site:file:///C:/a.html"_s).kind, IconSpec::Kind::None);
        QCOMPARE(parseIcon(u"site:github.com"_s).kind, IconSpec::Kind::None);
        QCOMPARE(parseIcon(u"..\\icon.png"_s).kind, IconSpec::Kind::None); // leaves the folder
        QCOMPARE(parseIcon(u"C:\\icon.png"_s).kind, IconSpec::Kind::None);
        QCOMPARE(parseIcon(u"readme.txt"_s).kind, IconSpec::Kind::None);
        QCOMPARE(parseIcon(QString()).kind, IconSpec::Kind::None);
    }

    void itemsOutputForms()
    {
        // JSON object, bare array, plain text.
        QCOMPARE(parseOutput(R"({"items":[{"title":"a"}],"rerun":2,"cache":60})").items.size(), 1);
        QCOMPARE(parseOutput(R"({"items":[{"title":"a"}],"rerun":2,"cache":60})").rerun, 2.0);
        QCOMPARE(parseOutput(R"({"items":[{"title":"a"}],"rerun":2,"cache":60})").cacheSeconds, 60);
        QCOMPARE(parseOutput(R"([{"title":"a"},{"title":"b"},{"nope":1}])").items.size(), 2);
        const QueryResult text = parseOutput("first\r\n\n第二行\n");
        QCOMPARE(text.items.size(), 2);
        QCOMPARE(text.items[0].title, u"first"_s);
        QCOMPARE(text.items[0].copy, u"first"_s);
        QCOMPARE(text.items[1].title, u"第二行"_s);
        // Broken JSON is text too.
        QCOMPARE(parseOutput("{not json").items.size(), 1);
        // More than 200: cut.
        QJsonArray many;
        for (int i = 0; i < 250; ++i)
            many.push_back(QJsonObject {{u"title"_s, QString::number(i)}});
        const QueryResult cut = parseResult(many);
        QCOMPARE(cut.items.size(), kMaxItems);
        QVERIFY(cut.truncated);
    }

    void effects()
    {
        const Effects e = parseEffects(parseObject(R"({"effects":[{"type":"notify","text":"done"},{"type":"open","url":"mailto:a@b.c"},{"type":"setQuery","text":"x"},{"type":"copy","text":"c"},{"type":"replace","items":[{"title":"r"}]},{"type":"keep"},{"type":"bogus"}]})"));
        QCOMPARE(e.size(), 6);
        QCOMPARE(e[0].kind, Effect::Kind::Notify);
        QCOMPARE(e[0].text, u"done"_s);
        QCOMPARE(e[1].kind, Effect::Kind::Open);
        QCOMPARE(e[1].open.kind, Open::Kind::Url);
        QCOMPARE(e[2].kind, Effect::Kind::SetQuery);
        QCOMPARE(e[3].kind, Effect::Kind::Copy);
        QCOMPARE(e[4].kind, Effect::Kind::Replace);
        QCOMPARE(e[4].items.size(), 1);
        QCOMPARE(e[5].kind, Effect::Kind::Keep);
        const Effects none = parseEffects(QJsonValue());
        QCOMPARE(none.size(), 1);
        QCOMPARE(none[0].kind, Effect::Kind::Hide);
    }

    // ---- zero-code -------------------------------------------------------------
    void zeroCodeUrlEncoding()
    {
        Run run;
        run.kind = Run::Kind::Url;
        run.url = u"https://github.com/search?q=%s"_s;
        WebShortcut web {u"gh"_s, u"GitHub"_s, run.url, {}};
        for (const QString& words : {u"Win顺 launcher"_s, u"a&b=c"_s, u"100%"_s})
            QCOMPARE(zeroCodeUrl(run, words), web.searchUrl(words));
        QCOMPARE(zeroCodeUrl(run, {}), web.homeUrl());
        QCOMPARE(zeroCodeUrl(run, {}), u"https://github.com/"_s);
        run.home = u"https://github.com/LingCore"_s;
        QCOMPARE(zeroCodeUrl(run, {}), run.home);
        QCOMPARE(zeroCodeUrl(run, u"x"_s), u"https://github.com/search?q=x"_s);
    }

    void zeroCodeRuns()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.zero"_s;
        spec.mode.clear();
        spec.commands = QJsonArray {
            QJsonObject {{u"id"_s, u"gh"_s}, {u"keyword"_s, u"gh"_s}, {u"title"_s, u"GitHub"_s}, {u"run"_s, QJsonObject {{u"url"_s, u"https://github.com/search?q=%s"_s}}}},
            QJsonObject {{u"id"_s, u"code"_s}, {u"keyword"_s, u"code"_s}, {u"title"_s, u"VS Code"_s},
                {u"run"_s, QJsonObject {{u"program"_s, u"%SystemRoot%\\notepad.exe"_s}, {u"args"_s, u"\"%s\""_s}}}},
            QJsonObject {{u"id"_s, u"dl"_s}, {u"keyword"_s, u"dl"_s}, {u"title"_s, u"下载"_s}, {u"run"_s, QJsonObject {{u"folder"_s, u"%USERPROFILE%\\Downloads"_s}}}},
            QJsonObject {{u"id"_s, u"pdf"_s}, {u"keyword"_s, u"pdf"_s}, {u"title"_s, u"PDF"_s},
                {u"run"_s, QJsonObject {{u"search"_s, QJsonObject {{u"query"_s, u"ext:pdf %s"_s}, {u"scope"_s, u"files"_s}}}}}},
            QJsonObject {{u"id"_s, u"ssh"_s}, {u"keyword"_s, u"ssh"_s}, {u"title"_s, u"SSH"_s},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"nas"_s}, {u"subtitle"_s, u"192.168.1.10"_s}, {u"copy"_s, u"ssh nas"_s}},
                                                          QJsonObject {{u"title"_s, u"服务器"_s}, {u"match"_s, u"server fuwuqi"_s}}}}}}},
        };
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"gh Win顺"_s, Scope::All, 1));
        const Result* r = f.finalFor(1);
        QVERIFY(r);
        QCOMPARE(r->command, u"gh"_s);
        QCOMPARE(r->items.size(), 1);
        QCOMPARE(r->items[0].open.kind, Open::Kind::Url);
        QCOMPARE(r->items[0].open.target, u"https://github.com/search?q=Win%E9%A1%BA"_s);
        QVERIFY(f.host->query(u"code a b"_s, Scope::All, 2));
        r = f.finalFor(2);
        QVERIFY(r);
        QCOMPARE(r->items[0].open.kind, Open::Kind::Path);
        QVERIFY(r->items[0].open.target.endsWith(u"\\notepad.exe"_s, Qt::CaseInsensitive));
        QVERIFY(!r->items[0].open.target.contains(u'%'));
        QCOMPARE(r->items[0].open.args, u"\"a b\""_s);
        QVERIFY(!f.host->query(u"dl"_s, Scope::All, 11)); // the keyword alone is a name to search for (the hint row offers the command)
        QVERIFY(f.host->query(u"dl "_s, Scope::All, 3));
        r = f.finalFor(3);
        QVERIFY(r);
        PWSTR downloads = nullptr;
        const HRESULT result = ::SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DONT_VERIFY, nullptr, &downloads);
        const auto freeDownloads = qScopeGuard([&] { ::CoTaskMemFree(downloads); });
        QVERIFY(SUCCEEDED(result));
        QCOMPARE(r->items[0].open.target, QString::fromWCharArray(downloads));
        QVERIFY(f.host->query(u"pdf 报告"_s, Scope::All, 4));
        r = f.finalFor(4);
        QVERIFY(r);
        QCOMPARE(r->items[0].searchQuery, u"ext:pdf 报告"_s);
        QCOMPARE(r->items[0].searchScope, u"files"_s);
        QVERIFY(f.host->query(u"ssh "_s, Scope::All, 5));
        QCOMPARE(f.finalFor(5)->items.size(), 2);
        QVERIFY(f.host->query(u"ssh fuwu"_s, Scope::All, 6));
        QCOMPARE(f.finalFor(6)->items.size(), 1);
        QCOMPARE(f.finalFor(6)->items[0].title, u"服务器"_s);
        QVERIFY(f.host->query(u"ssh 168  NAS"_s, Scope::All, 7));
        QCOMPARE(f.finalFor(7)->items.size(), 1);
        QCOMPARE(f.finalFor(7)->items[0].copy, u"ssh nas"_s);
        QVERIFY(f.host->query(u"ssh 服务器 fuwu"_s, Scope::All, 13));
        QVERIFY(f.finalFor(13)->items.isEmpty()); // explicit match replaces the displayed title
        // Not in 全部, and not a keyword.
        QVERIFY(!f.host->query(u"gh x"_s, Scope::Files, 8));
        QVERIFY(!f.host->query(u"ghx"_s, Scope::All, 9));
        QVERIFY(!f.host->query(u"xgh a"_s, Scope::All, 10));
        // Zero-code actions need no process.
        f.host->action(1, u"test.zero"_s, u"gh"_s, {}, f.finalFor(1)->items[0], u"Win顺"_s);
        QCOMPARE(f.actions.size(), 1);
        QVERIFY(f.actions[0].ok);
        QCOMPARE(f.actions[0].effects[0].kind, Effect::Kind::Hide);
    }

    void zeroCodeKnownFolders()
    {
        // Use the real Windows API and a stale profile variable to distinguish
        // shell locations from concatenating a path under %USERPROFILE%.
        const bool hadProfile = qEnvironmentVariableIsSet("USERPROFILE");
        const QByteArray profile = qgetenv("USERPROFILE");
        const auto restoreProfile = qScopeGuard([&] {
            if (hadProfile)
                qputenv("USERPROFILE", profile);
            else
                qunsetenv("USERPROFILE");
        });
        QVERIFY(qputenv("USERPROFILE", "D:\\WinShun-test-stale-profile"));
        struct Folder {
            QString name;
            const KNOWNFOLDERID* id;
        };
        const Folder folders[] {
            {u"Desktop"_s, &FOLDERID_Desktop},
            {u"Documents"_s, &FOLDERID_Documents},
            {u"Downloads"_s, &FOLDERID_Downloads},
            {u"Pictures"_s, &FOLDERID_Pictures},
            {u"Music"_s, &FOLDERID_Music},
            {u"Videos"_s, &FOLDERID_Videos},
        };
        QHash<QString, QString> targets;
        for (const Folder& folder : folders) {
            PWSTR location = nullptr;
            const HRESULT result = ::SHGetKnownFolderPath(*folder.id, KF_FLAG_DONT_VERIFY, nullptr, &location);
            const auto freeLocation = qScopeGuard([&] { ::CoTaskMemFree(location); });
            QVERIFY(SUCCEEDED(result));
            const QString target = QDir::toNativeSeparators(QDir::cleanPath(QString::fromWCharArray(location)));
            targets.insert(folder.name.toLower(), target);
            Command command;
            command.title.zh = u"文件夹"_s;
            command.run.kind = Run::Kind::Folder;
            for (const QString& prefix : {u"%USERPROFILE%\\"_s, u"%userprofile%/"_s}) {
                command.run.folder = prefix + folder.name;
                const Items items = runZeroCode(command, {}, u"zh"_s);
                QCOMPARE(items.size(), 1);
                QCOMPARE(items[0].open.target, target);
                QCOMPARE(items[0].subtitle, target);
                QCOMPARE(items[0].copy, target);
            }
            command.run.folder = u"%USERPROFILE%\\"_s + folder.name + u"\\子目录\\文件.txt"_s;
            QCOMPARE(runZeroCode(command, {}, u"zh"_s)[0].open.target, target + u"\\子目录\\文件.txt"_s);
            // Explicit addresses and similarly named ordinary folders keep
            // their usual environment-expansion behavior.
            command.run.folder = u"C:\\Users\\original\\"_s + folder.name;
            QCOMPARE(runZeroCode(command, {}, u"zh"_s)[0].open.target, command.run.folder);
            command.run.folder = u"%USERPROFILE%\\"_s + folder.name + u"-backup"_s;
            QCOMPARE(runZeroCode(command, {}, u"zh"_s)[0].open.target,
                u"D:\\WinShun-test-stale-profile\\"_s + folder.name + u"-backup"_s);
            command.run.kind = Run::Kind::Program;
            command.run.program = u"%USERPROFILE%\\"_s + folder.name + u"\\app.exe"_s;
            command.run.cwd = u"%USERPROFILE%\\"_s + folder.name;
            const Item program = runZeroCode(command, {}, u"zh"_s)[0];
            QCOMPARE(program.open.target, target + u"\\app.exe"_s);
            QCOMPARE(program.open.cwd, target);
        }

        Fixture f;
        const QString pluginDir = f.dir.path() + u"/plugins/winshun.go"_s;
        QVERIFY(QDir().mkpath(pluginDir));
        QVERIFY(QFile::copy(QString::fromUtf8(WINSHUN_SOURCE_PLUGINS) + u"/winshun.go/plugin.json"_s, pluginDir + u"/plugin.json"_s));
        f.host->catalog().scan();
        f.host->setEnabled(u"winshun.go"_s, true);
        const std::pair<QString, QString> queries[] {
            {u"desk "_s, targets.value(u"desktop"_s)},
            {u"dl "_s, targets.value(u"downloads"_s)},
            {u"go desktop"_s, targets.value(u"desktop"_s)},
            {u"go documents"_s, targets.value(u"documents"_s)},
            {u"go downloads"_s, targets.value(u"downloads"_s)},
            {u"go pictures"_s, targets.value(u"pictures"_s)},
        };
        std::uint64_t queryId = 1;
        for (const auto& [query, target] : queries) {
            QVERIFY(f.host->query(query, Scope::All, queryId));
            const Result* result = f.finalFor(queryId++);
            QVERIFY(result);
            QCOMPARE(result->items.size(), 1);
            QCOMPARE(result->items[0].open.kind, Open::Kind::Path);
            QCOMPARE(result->items[0].open.target, target);
            QCOMPARE(result->items[0].subtitle, target);
        }
        QVERIFY(f.startedPids.empty());
    }

    // GitHub #340: the screenshot's 翻译 through whichever translate plugin
    // can: one with no service hands over to the next.
    void translateTextInTurn()
    {
        const auto translate = [](Host& host, const QString& text) {
            std::optional<QJsonObject> answer;
            translateText(host, text, [&](const QJsonObject& a) { answer = a; });
            return QTest::qWaitFor([&] { return answer.has_value(); }, 10000) ? *answer : QJsonObject {};
        };
        Fixture f;
        QCOMPARE(translate(*f.host, u"hi"_s).value(u"state"_s), u"plugin"_s); // none installed
        QVERIFY(!translate(*f.host, u"hi"_s).contains(u"off"_s));

        Spec unset; // installed first, so first in the catalog: no service yet
        unset.id = u"a.unset"_s;
        unset.args = {u"--needs-setup"_s};
        unset.keywords = {u"us"_s};
        unset.extra = {{u"translate"_s, u"main"_s}};
        QVERIFY(!f.install(unset).isEmpty());
        const QJsonObject service = translate(*f.host, u"hi"_s);
        QCOMPARE(service.value(u"state"_s), u"service"_s);
        QCOMPARE(service.value(u"message"_s), u"set up a service"_s); // its words on what to set (a key refused: #444)

        Spec other;
        other.id = u"b.other"_s;
        other.args = {u"--translate"_s};
        other.keywords = {u"ot"_s};
        other.extra = {{u"translate"_s, u"main"_s}};
        QVERIFY(!f.install(other).isEmpty());
        QStringList events;
        translateText(*f.host, u"你好\n世界"_s, [&](QJsonObject a) { events.append(a.value(u"text"_s).toString()); },
            false, {}, [&](const QString& prefix) { events.append(prefix); });
        QTRY_COMPARE(events, (QStringList {u"preview:你好\n世界"_s, u"T:你好\n世界"_s}));

        // Both off: installed, but switched off; the settings can turn one on.
        f.host->setEnabled(unset.id, false);
        f.host->setEnabled(other.id, false);
        const QJsonObject off = translate(*f.host, u"hi"_s);
        QCOMPARE(off.value(u"state"_s), u"plugin"_s);
        QVERIFY(off.value(u"off"_s).toBool());
        QVERIFY(f.host->catalog().translators().size() == 2u);
    }

    // #522: the OCR window delegates to the installed translator. A translator
    // that follows an elevated host used to return the AI/CLI refusal here.
    void screenshotTranslationWithElevatedHost()
    {
        Fixture f([](Host::Options& options) { options.elevatedHost = true; });
        Spec translator;
        translator.id = u"test.translator"_s;
        translator.permissions = {u"elevated"_s};
        translator.args = {u"--translate"_s};
        translator.extra = {{u"translate"_s, u"main"_s}};
        QVERIFY(!f.install(translator).isEmpty());
        QVERIFY(f.host->runsElevated(translator.id));
        std::optional<QJsonObject> answer;
        translateText(*f.host, u"test sentence"_s, [&](QJsonObject result) { answer = std::move(result); });
        QTRY_VERIFY_WITH_TIMEOUT(answer.has_value(), 10000);
        QCOMPARE(answer->value(u"state"_s), u"ok"_s);
        QCOMPARE(answer->value(u"text"_s), u"T:test sentence"_s);
    }

    // GitHub #344: a program's words looked for as paths; the chosen one is %s.
    void zeroCodeSuggest()
    {
        QString error;
        const QString json = uR"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","run":{"program":"x.exe","args":%1,"suggest":%2}}]})"_s;
        const auto parsed = [&](const QString& args, const QString& suggest) { return Manifest::parse(json.arg(args, suggest).toUtf8(), &error); };
        for (const QString suggest : {u"files"_s, u"folders"_s, u"paths"_s}) {
            const auto m = parsed(u"\"-n %s\""_s, u'"' + suggest + u'"');
            QVERIFY2(m.has_value(), qPrintable(error));
            QCOMPARE(m->commands[0].run.suggest, suggest);
        }
        QVERIFY(!parsed(u"\"%s\""_s, u"\"apps\""_s));
        QVERIFY2(error.contains(u"suggest"_s), qPrintable(error));
        QVERIFY(!parsed(u"\"-n\""_s, u"\"files\""_s)); // nowhere to put the path
        QVERIFY2(error.contains(u"%s"_s), qPrintable(error));

        Run run;
        run.args = u"%s"_s;
        QCOMPARE(zeroCodePathArgument(run, u"D:/项目/a.txt"_s), u"D:\\项目\\a.txt"_s);
        QCOMPARE(zeroCodePathArgument(run, u"D:\\My Projects"_s), u"\"D:\\My Projects\""_s);
        run.args = u"--goto \"%s\""_s; // quoted already
        QCOMPARE(zeroCodePathArgument(run, u"D:\\My Projects"_s), u"D:\\My Projects"_s);
        Command command;
        command.run.kind = Run::Kind::Program;
        command.run.program = u"C:\\x.exe"_s;
        command.run.args = u"-n %s"_s;
        command.run.suggest = u"paths"_s;
        QCOMPARE(runZeroCode(command, zeroCodePathArgument(command.run, u"D:\\My Projects"_s), u"zh"_s)[0].open.args,
            u"-n \"D:\\My Projects\""_s);

        // The sample's code and np look for paths.
        const auto go = Manifest::load(QString::fromUtf8(WINSHUN_SOURCE_PLUGINS) + u"/winshun.go/plugin.json"_s, &error);
        QVERIFY2(go.has_value(), qPrintable(error));
        QCOMPARE(go->command(u"code")->run.suggest, u"paths"_s);
        QCOMPARE(go->command(u"np")->run.suggest, u"files"_s);
    }

    void zeroCodeRedirectedStartup()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString startup = QDir::toNativeSeparators(temporary.filePath(u"自定义启动目录"_s));
        KnownFolderOverride folders({{&FOLDERID_Startup, startup}});
        QVERIFY(folders.installed());
        Fixture f;
        const QString pluginDir = f.dir.path() + u"/plugins/winshun.go"_s;
        QVERIFY(QDir().mkpath(pluginDir));
        QVERIFY(QFile::copy(QString::fromUtf8(WINSHUN_SOURCE_PLUGINS) + u"/winshun.go/plugin.json"_s, pluginDir + u"/plugin.json"_s));
        f.host->catalog().scan();
        f.host->setEnabled(u"winshun.go"_s, true);
        QVERIFY(f.host->query(u"go startup"_s, Scope::All, 1));
        const Result* result = f.finalFor(1);
        QVERIFY(result);
        QCOMPARE(result->items.size(), 1);
        QCOMPARE(result->items[0].open.target, startup);
        QCOMPARE(result->items[0].subtitle, startup);
        QVERIFY(!QFileInfo::exists(startup)); // querying a location does not create it
    }

    // ---- keywords ------------------------------------------------------------
    void keywordConflicts()
    {
        Fixture f;
        Spec a;
        a.id = u"test.a"_s;
        a.mode.clear();
        a.commands = QJsonArray {QJsonObject {{u"id"_s, u"one"_s}, {u"keyword"_s, QJsonArray {u"gh"_s, u"aa"_s}}, {u"run"_s, QJsonObject {{u"url"_s, u"https://a.com/?q=%s"_s}}}}};
        Spec b;
        b.id = u"test.b"_s;
        b.mode.clear();
        b.commands = QJsonArray {QJsonObject {{u"id"_s, u"two"_s}, {u"keyword"_s, QJsonArray {u"AA"_s, u"bb"_s}}, {u"run"_s, QJsonObject {{u"url"_s, u"https://b.com/?q=%s"_s}}}}};
        QVERIFY(!f.install(a).isEmpty());
        QVERIFY(!f.install(b).isEmpty());
        Catalog& catalog = f.host->catalog();
        // Two defaults alike: neither works.
        QVERIFY(catalog.match(u"aa x"_s).empty());
        QCOMPARE(catalog.conflicts().size(), 2u);
        QCOMPARE(catalog.keywordsOf(u"test.a"_s, u"one"_s), QStringList {u"gh"_s});
        QCOMPARE(catalog.keywordsOf(u"test.b"_s, u"two"_s), QStringList {u"bb"_s});
        // [WebSearch] wins: gh is GitHub's.
        f.host->setWebKeywords({{u"GH"_s, u"GitHub"_s}});
        QVERIFY(catalog.match(u"gh x"_s).empty());
        bool webConflict = false;
        for (const KeywordConflict& c : catalog.conflicts())
            webConflict = webConflict || (c.keyword == u"gh" && c.takenBy == u"web:GitHub");
        QVERIFY(webConflict);
        // A favorite's keyword wins too (after the web's).
        f.host->setFavoriteKeywords({{u"BB"_s, u"工作文档"_s}, {u"gh"_s, u"GitHub 文件夹"_s}});
        QVERIFY(catalog.match(u"bb x"_s).empty());
        bool favoriteConflict = false;
        for (const KeywordConflict& c : catalog.conflicts()) {
            favoriteConflict = favoriteConflict || (c.keyword == u"bb" && c.takenBy == u"fav:工作文档");
            QVERIFY(c.takenBy != u"fav:GitHub 文件夹"); // gh is the web's
        }
        QVERIFY(favoriteConflict);
        f.host->setFavoriteKeywords({}); // the favorite gone: bb the plugin's again
        QCOMPARE(catalog.keywordsOf(u"test.b"_s, u"two"_s), QStringList {u"bb"_s});
        // The user's keyword wins over a default, and replaces the plugin's own.
        f.host->setKeywordOverrides({{u"test.b/two"_s, {u"aa"_s}}});
        std::vector<Match> matches = catalog.match(u"AA hello  world"_s);
        QCOMPARE(matches.size(), 1u);
        QCOMPARE(matches[0].entry->id, u"test.b"_s);
        QCOMPARE(matches[0].kind, Match::Kind::Keyword);
        QCOMPARE(matches[0].keyword, u"AA"_s);
        QCOMPARE(matches[0].text, u"hello  world"_s);
        QVERIFY(catalog.match(u"bb x"_s).empty()); // replaced by the override
        // The keyword with a space after it and nothing else, typed with any
        // case; alone it is a name to search for (hint() offers the command).
        matches = catalog.match(u"Aa "_s);
        QCOMPARE(matches.size(), 1u);
        QVERIFY(matches[0].text.isEmpty());
        QVERIFY(catalog.match(u"Aa"_s).empty());
        QVERIFY(catalog.hint(u"Aa"_s).has_value());
        QCOMPARE(catalog.hint(u"Aa"_s)->entry->id, u"test.b"_s);
        QVERIFY(catalog.match(u"aax"_s).empty());
        QVERIFY(!catalog.hint(u"aax"_s));
        // Disabled: gone from the index, and its keyword falls back to the other.
        f.host->setEnabled(u"test.b"_s, false);
        QCOMPARE(catalog.match(u"aa "_s).size(), 1u);
        QCOMPARE(catalog.match(u"aa "_s)[0].entry->id, u"test.a"_s);
        f.host->setEnabled(u"test.b"_s, true);
        QCOMPARE(catalog.match(u"aa "_s)[0].entry->id, u"test.b"_s);
        // An override round trip: the user's keyword, then none, then the manifest's again.
        f.host->setKeywordOverrides({{u"test.b/two"_s, {u"zz"_s}}});
        QCOMPARE(catalog.keywordsOf(u"test.b"_s, u"two"_s), QStringList {u"zz"_s});
        QCOMPARE(catalog.match(u"zz q"_s).size(), 1u);
        QVERIFY(catalog.match(u"bb q"_s).empty());
        f.host->setKeywordOverrides({{u"test.b/two"_s, QStringList()}}); // the user took the keyword away
        QVERIFY(catalog.keywordsOf(u"test.b"_s, u"two"_s).isEmpty());
        QVERIFY(catalog.match(u"zz q"_s).empty());
        // Several of the user's for one command (GitHub #282): each opens it,
        // in place of the manifest's; one a web search has stays the web's.
        f.host->setKeywordOverrides({{u"test.b/two"_s, typedKeywords(u"  try\tFY\u3000gh try "_s).words}});
        QCOMPARE(catalog.keywordsOf(u"test.b"_s, u"two"_s), (QStringList {u"try"_s, u"FY"_s}));
        QCOMPARE(catalog.match(u"TRY q"_s).size(), 1u);
        QCOMPARE(catalog.match(u"fy q"_s).size(), 1u);
        QCOMPARE(catalog.match(u"fy q"_s)[0].entry->id, u"test.b"_s);
        QVERIFY(catalog.match(u"bb q"_s).empty());
        QVERIFY(std::ranges::any_of(catalog.conflicts(), [](const KeywordConflict& c) {
            return c.pluginId == u"test.b" && c.keyword == u"gh" && c.takenBy.startsWith(u"web:");
        }));
        f.host->setKeywordOverrides({});
        QCOMPARE(catalog.keywordsOf(u"test.b"_s, u"two"_s), QStringList {u"bb"_s}); // AA: a's default too, both set aside again
        QCOMPARE(catalog.match(u"bb q"_s).size(), 1u);
    }

    // What the settings take as a command's keywords (GitHub #282).
    void typedKeywordsAreWords()
    {
        QCOMPARE(typedKeywords(u"try fy"_s).words, (QStringList {u"try"_s, u"fy"_s}));
        QCOMPARE(typedKeywords(u" 翻译\u3000 fy\t"_s).words, (QStringList {u"翻译"_s, u"fy"_s})); // an input method's wide space, a tab
        QCOMPARE(typedKeywords(u"Fy fy FY tr"_s).words, (QStringList {u"Fy"_s, u"tr"_s})); // once, as typed first
        QVERIFY(typedKeywords(u"   "_s).words.isEmpty()); // none: the command has no keyword
        QVERIFY(typedKeywords(u""_s).rejected.isEmpty());
        const TypedKeywords quoted = typedKeywords(u"tr \"fy\" x"_s); // nothing of it is taken, and the word is named
        QVERIFY(quoted.words.isEmpty());
        QCOMPARE(quoted.rejected, u"\"fy\""_s);
    }

    // An instant command's keyword typed alone (GitHub #242: "pl" listed the
    // plugin's one row and nothing else): the list stays the search's, and
    // the command's rows lead it.
    void instantKeywordAlone()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.kw"_s;
        spec.mode.clear();
        spec.commands = QJsonArray {
            QJsonObject {{u"id"_s, u"empty"_s}, {u"keyword"_s, u"empty"_s}, {u"title"_s, u"清空"_s}, {u"mode"_s, u"instant"_s},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"y"_s}}}}}}},
        };
        QVERIFY(!f.install(spec).isEmpty());
        const Catalog& catalog = f.host->catalog();
        std::vector<Match> matches = catalog.match(u"Empty"_s);
        QCOMPARE(matches.size(), 1u);
        QVERIFY(matches[0].alone);
        QVERIFY(matches[0].text.isEmpty());
        QVERIFY(!catalog.match(u"empty "_s)[0].alone); // the space: its own list
        QVERIFY(!catalog.match(u"empty x"_s)[0].alone);
        QVERIFY(f.host->query(u"empty"_s, Scope::All, 1)); // asked all the same

        const auto item = [](const QString& id, const QString& title) {
            Item i;
            i.id = id;
            i.title = title;
            return i;
        };
        ListSink sink;
        sink.current = 0;
        Merge merge(sink, catalog);
        merge.setHintText(u"按空格进入"_s);
        // The names come first, the plugin has not answered: a row offering
        // the command holds the first place (Enter must not open a file).
        merge.begin(2, u"empty"_s);
        QVERIFY(!merge.keywordMode());
        sink.assign({fileRow(u"empty.txt"_s, true), appRow(u"Empty"_s, 90, false, true)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"empty — 清空"_s, u"empty.txt"_s, u"Empty"_s}));
        QVERIFY(isHintRow(sink.rows[0]));
        QCOMPARE(sink.rows[0].plugin->setQuery, u"empty "_s); // Enter: into its own list
        QVERIFY(merge.takeBetterFirstRow());
        merge.namesShown(); // shown again: still one
        QCOMPARE(sink.count(), 3);
        // Its answer takes that place: every row (no quota), the plugin's
        // order, above the recent rows and the app of that very name.
        merge.results(2, u"test.kw"_s, u"empty"_s,
            {item(u"1"_s, u"r1"_s), item(u"2"_s, u"r2"_s), item(u"3"_s, u"r3"_s), item(u"4"_s, u"r4"_s)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"r1"_s, u"r2"_s, u"r3"_s, u"r4"_s, u"empty.txt"_s, u"Empty"_s}));
        QVERIFY(merge.takeBetterFirstRow());
        QVERIFY(merge.keywordAlone(sink.rows[0])); // its actions get no words, as in its own list
        QVERIFY(!merge.keywordAlone(sink.rows[4]));
        // Answering again: rewritten where they are, the ones gone removed, new ones after them.
        merge.results(2, u"test.kw"_s, u"empty"_s, {item(u"1"_s, u"r1b"_s), item(u"3"_s, u"r3"_s), item(u"5"_s, u"r5"_s)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"r1b"_s, u"r3"_s, u"r5"_s, u"empty.txt"_s, u"Empty"_s}));
        // Answered before the names are shown: no row standing in.
        merge.begin(3, u"empty"_s);
        merge.results(3, u"test.kw"_s, u"empty"_s, {item(u"1"_s, u"r1"_s)}, false, true);
        sink.assign({fileRow(u"empty.txt"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"r1"_s, u"empty.txt"_s}));
        // The keyboard moved down meanwhile: the rows go below it.
        merge.begin(4, u"empty"_s);
        sink.assign({fileRow(u"f1"_s), fileRow(u"f2"_s), fileRow(u"f3"_s)});
        sink.current = -1;
        merge.namesShown();
        QVERIFY(isHintRow(sink.rows[0]));
        sink.current = 2; // f2
        merge.results(4, u"test.kw"_s, u"empty"_s, {item(u"1"_s, u"r1"_s), item(u"2"_s, u"r2"_s)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"f1"_s, u"f2"_s, u"r1"_s, u"r2"_s, u"f3"_s}));
        QVERIFY(!merge.takeBetterFirstRow());
        // An empty answer: the row standing in goes, the names are the list.
        merge.begin(5, u"empty"_s);
        sink.assign({fileRow(u"f1"_s)});
        sink.current = 0;
        merge.namesShown();
        merge.results(5, u"test.kw"_s, u"empty"_s, {}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"f1"_s}));
        // 文件 and 文件夹 (no keywords there), and the command's own list: as before.
        merge.begin(6, u"empty"_s, {}, {}, false, false);
        sink.assign({fileRow(u"f1"_s)});
        merge.namesShown();
        QCOMPARE(sink.count(), 1);
        merge.begin(7, u"empty "_s, u"test.kw"_s, u"empty"_s);
        QVERIFY(merge.keywordMode());
        merge.results(7, u"test.kw"_s, u"empty"_s, {item(u"1"_s, u"r1"_s)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"r1"_s}));
    }

    // The space after a list command's keyword opens it; the keyword alone
    // searches names, with the command offered as a row (Merge::placeHint).
    // An instant command's keyword works alone.
    void keywordNeedsSpace()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.kw"_s;
        spec.mode.clear();
        spec.commands = QJsonArray {
            QJsonObject {{u"id"_s, u"kill"_s}, {u"keyword"_s, u"kill"_s}, {u"title"_s, QJsonObject {{u"zh"_s, u"结束进程"_s}, {u"en"_s, u"Kill"_s}}},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"x"_s}}}}}}},
            QJsonObject {{u"id"_s, u"empty"_s}, {u"keyword"_s, u"empty"_s}, {u"title"_s, u"清空"_s}, {u"mode"_s, u"instant"_s},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"y"_s}}}}}}},
        };
        QVERIFY(!f.install(spec).isEmpty());
        const Catalog& catalog = f.host->catalog();
        QVERIFY(catalog.match(u"kill"_s).empty());
        QVERIFY(catalog.match(u"  kill"_s).empty());
        QCOMPARE(catalog.match(u"kill "_s).size(), 1u);
        QCOMPARE(catalog.match(u"  kill note"_s).size(), 1u);
        QCOMPARE(catalog.match(u"kill note"_s)[0].text, u"note"_s);
        QCOMPARE(catalog.match(u"empty"_s).size(), 1u); // instant: alone is enough
        QCOMPARE(catalog.match(u"EMPTY "_s).size(), 1u);
        QVERIFY(catalog.hint(u"kill"_s).has_value());
        QVERIFY(!catalog.hint(u"kill "_s)); // in the command already
        QVERIFY(!catalog.hint(u"empty"_s)); // instant: no hint, the command itself
        QVERIFY(!catalog.hint(u"kil"_s));
        // loneKeyword(): either mode, typed alone (Shift+Tab's, GitHub #479).
        const ws::plugin::Entry* lone = nullptr;
        QCOMPARE(catalog.loneKeyword(u" kill"_s, &lone)->id, u"kill"_s);
        QCOMPARE(lone->id, u"test.kw"_s);
        QCOMPARE(catalog.loneKeyword(u"EMPTY"_s)->id, u"empty"_s);
        QVERIFY(!catalog.loneKeyword(u"kill "_s)); // in the command already
        QVERIFY(!catalog.loneKeyword(u"kill note"_s));
        QVERIFY(!catalog.loneKeyword(u"kil"_s, &lone) && !lone);
        QVERIFY(!f.host->query(u"kill"_s, Scope::All, 1)); // nobody answers the bare keyword
        // hints(): the exact keyword, then the keywords a word of two or
        // more characters begins (an instant command's too), not a letter's.
        std::vector<Match> hints = catalog.hints(u"kill"_s);
        QCOMPARE(hints.size(), 1u);
        QVERIFY(!hints[0].partial);
        hints = catalog.hints(u"kil"_s);
        QCOMPARE(hints.size(), 1u);
        QVERIFY(hints[0].partial);
        QCOMPARE(hints[0].keyword, u"kill"_s);
        hints = catalog.hints(u"EM"_s);
        QCOMPARE(hints.size(), 1u);
        QCOMPARE(hints[0].command->id, u"empty"_s);
        QVERIFY(catalog.hints(u"k"_s).empty());
        QVERIFY(catalog.hints(u"kil "_s).empty()); // a space: a name with a word to come
        QVERIFY(catalog.hints(u"x"_s).empty());
        // The command's whole name typed, which is what someone who has not
        // read about it types: the same command, either language. Part of a
        // name is a search for files.
        for (const QString& typed : {u"结束进程"_s, u" 清空"_s}) {
            hints = catalog.hints(typed);
            QVERIFY2(hints.size() == 1 && hints[0].byName && !hints[0].partial, qPrintable(typed));
        }
        QCOMPARE(catalog.hints(u"结束进程"_s)[0].keyword, u"kill"_s);
        QCOMPARE(catalog.hints(u"清空"_s)[0].command->id, u"empty"_s);
        QVERIFY(catalog.hints(u"结束"_s).empty());
        QVERIFY(catalog.hints(u"结束进程 "_s).empty());
        QVERIFY(!catalog.hints(u"kill"_s)[0].byName); // "Kill" is its name too: the keyword's row, once

        // The hint row of the keyword typed alone: first, even before the
        // rows opened lately (its words promise Enter and Tab), and the
        // keyboard brought back to it (betterFirstRow).
        ListSink sink;
        sink.current = 0;
        Merge merge(sink, catalog);
        merge.setHintText(u"按空格进入"_s);
        merge.setPrefixHintText(u"按 Tab 补全"_s);
        merge.begin(2, u"kill"_s);
        QVERIFY(!merge.keywordMode());
        sink.assign({fileRow(u"kill.txt"_s, true), appRow(u"Killer"_s, 60), fileRow(u"kill.log"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"kill — 结束进程"_s, u"kill.txt"_s, u"Killer"_s, u"kill.log"_s}));
        QVERIFY(isHintRow(sink.rows[0]));
        QVERIFY(merge.takeBetterFirstRow());
        QCOMPARE(sink.rows[0].plugin->setQuery, u"kill "_s); // Enter
        QCOMPARE(sink.rows[0].plugin->autocomplete, u"kill "_s); // Tab
        QCOMPARE(sink.rows[0].plugin->subtitle, u"按空格进入"_s);
        merge.namesShown(); // the names shown again: still one hint row
        QCOMPARE(sink.count(), 4);
        QVERIFY(!merge.takeBetterFirstRow());
        // With none at all it is the list.
        sink.assign({});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"kill — 结束进程"_s}));
        // A word the keyword begins with: a row after the recent rows and
        // the apps, before the files, scoring low (not first, not current).
        merge.begin(3, u"kil"_s);
        sink.assign({fileRow(u"kil.txt"_s, true), appRow(u"Killer"_s, 60), fileRow(u"kil.log"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"kil.txt"_s, u"Killer"_s, u"kill — 结束进程"_s, u"kil.log"_s}));
        QVERIFY(isHintRow(sink.rows[2]));
        QCOMPARE(sink.rows[2].plugin->autocomplete, u"kill "_s);
        QCOMPARE(sink.rows[2].plugin->subtitle, u"按 Tab 补全"_s);
        QVERIFY(!merge.takeBetterFirstRow());
        merge.begin(3, u"kil"_s); // files only: the row leads, but the keyboard stays on the first file
        sink.assign({fileRow(u"kil.log"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"kill — 结束进程"_s, u"kil.log"_s}));
        QVERIFY(!merge.takeBetterFirstRow());
        // 文件 and 文件夹 list files and folders only (GitHub #193): no keyword row, exact or partial.
        for (const QString& typed : {u"kill"_s, u"kil"_s, u"em"_s}) {
            merge.begin(3, typed, {}, {}, false, false);
            sink.assign({fileRow(typed + u".log"_s)});
            merge.namesShown();
            QCOMPARE(sink.names(), (QStringList {typed + u".log"_s}));
            QVERIFY(!merge.takeBetterFirstRow());
        }
        merge.begin(3, u"em"_s); // an instant command's keyword works alone: no space
        sink.assign({});
        merge.namesShown();
        QCOMPARE(sink.rows[0].plugin->autocomplete, u"empty"_s);
        // By name: after what was opened lately and before the rest, the
        // keyboard on it when it leads; Enter and Tab put the keyword in.
        merge.begin(3, u"结束进程"_s);
        sink.current = 0;
        sink.assign({fileRow(u"结束进程.txt"_s, true), appRow(u"进程管理"_s, 60), fileRow(u"结束进程.log"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"结束进程.txt"_s, u"kill — 结束进程"_s, u"进程管理"_s, u"结束进程.log"_s}));
        QCOMPARE(sink.rows[1].plugin->setQuery, u"kill "_s);
        QCOMPARE(sink.rows[1].plugin->subtitle, u"按 Tab 补全"_s);
        QVERIFY(!merge.takeBetterFirstRow());
        merge.begin(3, u"结束进程"_s);
        sink.current = 0;
        sink.assign({fileRow(u"结束进程.log"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"kill — 结束进程"_s, u"结束进程.log"_s}));
        QVERIFY(merge.takeBetterFirstRow());
        // Not for other words, nor in keyword mode.
        merge.begin(3, u"kix"_s);
        sink.assign({appRow(u"Killer"_s, 60)});
        merge.namesShown();
        QCOMPARE(sink.count(), 1);
        merge.begin(4, u"kill "_s, u"test.kw"_s, u"kill"_s);
        QVERIFY(merge.keywordMode());
        sink.assign({});
        merge.namesShown();
        QCOMPARE(sink.count(), 0);
        // A pushed answer does not count the hint row against its quota, nor remove it.
        Spec pusher;
        pusher.id = u"test.push"_s;
        pusher.mode.clear();
        pusher.commands = QJsonArray {QJsonObject {{u"id"_s, u"p"_s}, {u"title"_s, u"推送"_s},
            {u"triggers"_s, QJsonArray {QJsonObject {{u"push"_s, QJsonObject {{u"minLength"_s, 2}}}}}},
            {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"pushed"_s}}}}}}}};
        QVERIFY(!f.install(pusher).isEmpty());
        merge.begin(5, u"kill"_s);
        sink.assign({appRow(u"Killer"_s, 60)});
        merge.namesShown();
        merge.results(5, u"test.push"_s, u"p"_s, {scoredItem(u"1"_s, u"p1"_s, 70), scoredItem(u"2"_s, u"p2"_s, 70), scoredItem(u"3"_s, u"p3"_s, 70)}, false, true);
        QCOMPARE(sink.count(), 5); // the hint, three pushed (the plugin's quota), the app
        QVERIFY(isHintRow(sink.rows[0]));
    }

    void triggersRegexAndPush()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.trig"_s;
        spec.mode.clear();
        spec.commands = QJsonArray {
            QJsonObject {{u"id"_s, u"color"_s}, {u"title"_s, u"颜色"_s}, {u"triggers"_s, QJsonArray {QJsonObject {{u"regex"_s, u"^#([0-9a-fA-F]{6})$"_s}, {u"minLength"_s, 7}, {u"maxLength"_s, 7}}}},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"swatch"_s}}}}}}},
            QJsonObject {{u"id"_s, u"calc"_s}, {u"title"_s, u"计算"_s}, {u"keyword"_s, u"="_s}, {u"triggers"_s, QJsonArray {QJsonObject {{u"push"_s, QJsonObject {{u"minLength"_s, 3}, {u"maxItems"_s, 2}}}}}},
                {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"pushed"_s}}}}}}},
        };
        QVERIFY(!f.install(spec).isEmpty());
        std::vector<Match> matches = f.host->catalog().match(u"#ff8800"_s);
        QCOMPARE(matches.size(), 2u); // the regex, and the push (7 >= 3)
        QCOMPARE(matches[0].kind, Match::Kind::Regex);
        QCOMPARE(matches[0].captures, QStringList {u"ff8800"_s});
        QCOMPARE(matches[1].kind, Match::Kind::Push);
        QCOMPARE(matches[1].maxItems, 2);
        QVERIFY(f.host->catalog().match(u"#ff88"_s).empty() == false); // push only (5 chars)
        QCOMPARE(f.host->catalog().match(u"#ff88"_s)[0].kind, Match::Kind::Push);
        QVERIFY(f.host->catalog().match(u"ab"_s).empty()); // too short for the push
        // In keyword mode nothing is pushed.
        matches = f.host->catalog().match(u"= 1+2"_s);
        QCOMPARE(matches.size(), 1u);
        QCOMPARE(matches[0].kind, Match::Kind::Keyword);
    }

    // ---- merging into the launcher's list (Merge.h) ---------------------------
    void mergeToRow()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.row"_s;
        spec.mode.clear();
        spec.commandExtra = {{u"icon"_s, u"glyph:U+E711"_s}, {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"x"_s}}}}}},
            {u"actions"_s, QJsonArray {QJsonObject {{u"id"_s, u"kill"_s}, {u"title"_s, QJsonObject {{u"zh"_s, u"结束"_s}, {u"en"_s, u"Kill"_s}}}, {u"key"_s, u"Enter"_s}},
                                 QJsonObject {{u"id"_s, u"tree"_s}, {u"title"_s, u"连同子进程"_s}}}}};
        QVERIFY(!f.install(spec).isEmpty());
        const plugin::Entry* entry = f.host->catalog().find(u"test.row"_s);
        QVERIFY(entry && entry->manifest);
        const Command& command = entry->manifest->commands.first();
        Item item = parseItem(parseObject(R"({"title": "notepad", "subtitle": "PID 12", "partOfSpeech":"n.", "presentation":"definition", "subtitleAway": "Up, then Enter", "copy": "12", "autocomplete": "fk note",
            "open": {"path": "C:\\a.exe", "args": "-x"}, "valid": false, "data": {"pid": 12}})"));
        SearchResult row = toRow(*entry, command, item, 4, u"en"_s);
        QVERIFY(row.isPlugin());
        QVERIFY(row.isApp());
        QVERIFY(!row.isPlace());
        QCOMPARE(row.name, u"notepad"_s);
        QCOMPARE(row.score, 50);
        QCOMPARE(row.path, u"winshun-plugin:test.row/main/#4"_s); // no id: its place in the answer
        QVERIFY(isPluginPath(row.path));
        QCOMPARE(row.plugin->itemId, u"#4"_s);
        QCOMPARE(row.plugin->source, u"Fake"_s); // the plugin's name in the interface's language
        QCOMPARE(row.plugin->subtitle, u"PID 12"_s);
        QCOMPARE(row.plugin->partOfSpeech, u"n."_s);
        QCOMPARE(row.plugin->presentation, u"definition"_s);
        QCOMPARE(row.plugin->subtitleAway, u"Up, then Enter"_s); // the line while the keyboard is elsewhere
        QCOMPARE(row.plugin->icon, u"glyph:U+E711"_s); // the command's, the item having none
        QCOMPARE(row.plugin->copy, u"12"_s);
        QCOMPARE(row.plugin->autocomplete, u"fk note"_s);
        QCOMPARE(row.plugin->openKind, PluginRow::OpenKind::Path);
        QCOMPARE(row.plugin->openTarget, u"C:\\a.exe"_s);
        QCOMPARE(row.plugin->openArgs, u"-x"_s);
        QVERIFY(!row.plugin->valid);
        QCOMPARE(row.plugin->actions.size(), 2); // the command's
        QCOMPARE(row.plugin->actions[0].title, u"Kill"_s);
        QCOMPARE(row.plugin->actions[1].title, u"连同子进程"_s);
        QCOMPARE(row.plugin->item.value(u"data"_s).toObject().value(u"pid"_s).toInt(), 12);
        // Its own icon, id and actions win; the plugin's icon when the command has none.
        item.id = u"p1"_s;
        item.icon = parseIcon(u"color:#ff8800"_s);
        item.actions = {Action {u"own"_s, Text {u"自己的"_s, {}}, {}}};
        row = toRow(*entry, command, item, 0, u"zh"_s);
        QCOMPARE(row.path, u"winshun-plugin:test.row/main/p1"_s);
        QCOMPARE(row.plugin->icon, u"color:#ff8800"_s);
        QCOMPARE(row.plugin->actions.size(), 1);
        QCOMPARE(row.plugin->actions[0].title, u"自己的"_s);
        QCOMPARE(row.plugin->source, u"假插件"_s);
        // Equal by what they say, not by which object says it.
        SearchResult again = toRow(*entry, command, item, 0, u"zh"_s);
        QVERIFY(row == again);
        again.plugin.row = std::make_shared<PluginRow>(*again.plugin.row);
        QVERIFY(row == again);
    }

    // A plugin's row kept in the favorites (截图翻译 a click away): only an
    // item that says so; made again as its plugin would show it now, its
    // Enter as when kept; a command kept puts its keyword of now in the box;
    // its plugin off or gone: missing. In the list its plugin's answer never
    // takes its row over, drops it or lists it twice.
    void mergeFavoriteRows()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.row"_s;
        spec.mode.clear();
        spec.commandExtra = {{u"icon"_s, u"glyph:U+E711"_s}, {u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"x"_s}}}}}},
            {u"actions"_s, QJsonArray {QJsonObject {{u"id"_s, u"kill"_s}, {u"title"_s, u"结束"_s}, {u"key"_s, u"Enter"_s}},
                                 QJsonObject {{u"id"_s, u"tree"_s}, {u"title"_s, u"连同子进程"_s}}}}};
        QVERIFY(!f.install(spec).isEmpty());
        const Catalog& catalog = f.host->catalog();
        const plugin::Entry* entry = catalog.find(u"test.row"_s);
        QVERIFY(entry && entry->manifest);
        const Command& command = entry->manifest->commands.first();

        const Item item = parseItem(parseObject(R"({"id": "ocr", "title": "识别", "subtitle": "快捷键 X", "favorite": true, "data": {"n": 1}})"));
        QVERIFY(item.favorite);
        const SearchResult row = toRow(*entry, command, item, 0, u"zh"_s);
        QVERIFY(row.plugin->favorite);
        for (const auto& unkept : {std::function<void(Item&)>([](Item& i) { i.id.clear(); }), std::function<void(Item&)>([](Item& i) { i.valid = false; }),
                 std::function<void(Item&)>([](Item& i) { i.favorite = false; })}) {
            Item other = item;
            unkept(other);
            QVERIFY(!toRow(*entry, command, other, 0, u"zh"_s).plugin->favorite);
        }

        std::optional<Favorite> kept = favoriteOf(row);
        QVERIFY(kept);
        QCOMPARE(kept->pluginAction, u"kill"_s);
        kept->name = u"我的识别"_s;
        const auto made = [&](const Favorite& favorite) {
            SearchResult r = pluginFavoriteRow(favorite);
            r.favorite = true; // as SearchEngine marks it
            fillFavoriteRow(r, catalog, u"zh"_s);
            return r;
        };
        const SearchResult again = made(*kept);
        QCOMPARE(again.name, u"我的识别"_s);
        QVERIFY(!again.missing);
        QCOMPARE(again.plugin->source, u"假插件"_s);
        QCOMPARE(again.plugin->subtitle, u"假插件"_s); // not the hotkey's words it had
        QCOMPARE(again.plugin->icon, u"glyph:U+E711"_s);
        QCOMPARE(again.plugin->actions.size(), 2);
        QCOMPARE(again.plugin->actions[0].id, u"kill"_s);
        QCOMPARE(again.plugin->item, kept->pluginItem); // sent back as kept
        QVERIFY(favoriteOf(again)); // its menu: kept
        Favorite second = *kept;
        second.pluginAction = u"tree"_s;
        SearchResult r = made(second);
        QCOMPARE(r.plugin->actions[0].id, u"tree"_s);
        QCOMPARE(r.plugin->actions[1].id, u"kill"_s);
        second.pluginAction = u"old"_s; // one the command no longer names
        r = made(second);
        QCOMPARE(r.plugin->actions.size(), 3);
        QCOMPARE(r.plugin->actions[0].id, u"old"_s);
        QCOMPARE(r.plugin->actions[0].title, u"打开"_s);

        f.host->setEnabled(u"test.row"_s, false);
        QVERIFY(made(*kept).missing);
        f.host->setEnabled(u"test.row"_s, true);
        QVERIFY(!made(*kept).missing);
        Favorite gone = *kept;
        gone.path = u"winshun-plugin:test.none/main/ocr"_s;
        r = made(gone);
        QVERIFY(r.missing);
        QCOMPARE(r.plugin->source, u"test.none"_s);
        QCOMPARE(r.name, u"我的识别"_s);

        Match hint;
        hint.entry = entry;
        hint.command = &command;
        hint.keyword = u"fk"_s;
        const SearchResult hintRow = plugin::hintRow(hint, u"按空格进入"_s, u"zh"_s);
        QVERIFY(hintRow.plugin->favorite);
        const std::optional<Favorite> commandKept = favoriteOf(hintRow);
        QVERIFY(commandKept);
        QCOMPARE(commandKept->name, u"主命令"_s);
        SearchResult commandRow = pluginFavoriteRow(*commandKept);
        commandRow.favorite = true;
        fillFavoriteRow(commandRow, catalog, u"zh"_s, {u"打开"_s, u"%1 · 关键词 %2"_s});
        QVERIFY(!commandRow.missing);
        QCOMPARE(commandRow.name, u"主命令"_s);
        QCOMPARE(commandRow.plugin->setQuery, u"fk "_s);
        QCOMPARE(commandRow.plugin->subtitle, u"假插件 · 关键词 fk"_s);

        ListSink sink;
        Merge merge(sink, catalog);
        merge.begin(1, u"识别"_s);
        sink.assign({again, appRow(u"app"_s, 60)});
        merge.namesShown();
        const auto listed = [&](const QString& path) {
            return std::ranges::count_if(sink.rows, [&](const SearchResult& s) { return s.path == path; });
        };
        merge.results(1, u"test.row"_s, u"main"_s, {item, scoredItem(u"x2"_s, u"识别二"_s, 90)}, false, true);
        QCOMPARE(listed(again.path), 1);
        QVERIFY(sink.rows[0].favorite);
        QCOMPARE(sink.rows[0].name, u"我的识别"_s);
        QCOMPARE(listed(u"winshun-plugin:test.row/main/x2"_s), 1);
        merge.begin(2, u"识别"_s); // answered again without it
        sink.assign({again, appRow(u"app"_s, 60)});
        merge.namesShown();
        merge.results(2, u"test.row"_s, u"main"_s, {scoredItem(u"x2"_s, u"识别二"_s, 90)}, false, true);
        merge.results(2, u"test.row"_s, u"main"_s, {}, false, true);
        QCOMPARE(sink.count(), 2);
        QVERIFY(sink.rows[0].favorite && sink.rows[0].path == again.path);
    }

    void mergePushQuotaAndOrder()
    {
        Fixture f;
        installThree(f);
        ListSink sink;
        Merge merge(sink, f.host->catalog());
        merge.begin(1, u"ab"_s);
        QVERIFY(!merge.keywordMode());
        // Nothing goes in before the names are shown.
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a90"_s, 90)}, false, true);
        QCOMPARE(sink.count(), 0);
        sink.assign({appRow(u"app60"_s, 60, false, true), appRow(u"app40"_s, 40), fileRow(u"f1"_s), fileRow(u"f2"_s)});
        merge.namesShown();
        QCOMPARE(sink.names(), (QStringList {u"app60"_s, u"a90"_s, u"app40"_s, u"f1"_s, u"f2"_s}));
        // Answering again: by score among the apps, after the exact name
        // (never above it), before the files; three rows at most, and the
        // rest are to be seen by the keyword.
        merge.results(1, u"test.a"_s, u"main"_s,
            {scoredItem(u"1"_s, u"a90"_s, 90), scoredItem(u"2"_s, u"a30"_s, 30), scoredItem(u"3"_s, u"a70"_s, 70),
                scoredItem(u"4"_s, u"a10"_s, 10), scoredItem(u"5"_s, u"a5"_s, 5)},
            false, true);
        QCOMPARE(sink.names(), (QStringList {u"app60"_s, u"a90"_s, u"a70"_s, u"app40"_s, u"a30"_s, u"f1"_s, u"f2"_s}));
        QCOMPARE(sink.rows[1].plugin->subtitle, u"（aa 查看全部）"_s);
        QCOMPARE(merge.pluginRows(), 3);
        // Another plugin: three more; the third gets nothing (six in all).
        merge.results(1, u"test.b"_s, u"main"_s,
            {scoredItem(u"1"_s, u"b80"_s, 80), scoredItem(u"2"_s, u"b20"_s, 20), scoredItem(u"3"_s, u"b50"_s, 50), scoredItem(u"4"_s, u"b1"_s, 1)},
            false, true);
        QCOMPARE(sink.names(),
            (QStringList {u"app60"_s, u"a90"_s, u"b80"_s, u"a70"_s, u"b50"_s, u"app40"_s, u"a30"_s, u"b20"_s, u"f1"_s, u"f2"_s}));
        merge.results(1, u"test.c"_s, u"main"_s, {scoredItem(u"1"_s, u"c99"_s, 99)}, false, true);
        QCOMPARE(merge.pluginRows(), 6);
        QVERIFY(!sink.names().contains(u"c99"_s));
        QVERIFY(!merge.takeBetterFirstRow());
    }

    void mergeBelowCurrentRow()
    {
        Fixture f;
        installThree(f);
        ListSink sink;
        Merge merge(sink, f.host->catalog());
        // The keyboard on the third row: nothing goes in above it (or in it).
        merge.begin(1, u"ab"_s);
        sink.assign({appRow(u"app1"_s, 10), appRow(u"app2"_s, 10), appRow(u"app3"_s, 10), fileRow(u"f1"_s)});
        sink.current = 2;
        merge.namesShown();
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a99"_s, 99)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"app1"_s, u"app2"_s, u"app3"_s, u"a99"_s, u"f1"_s}));
        QVERIFY(!merge.takeBetterFirstRow());
        // On the first row, a better one takes its place, and the launcher is told.
        merge.begin(2, u"ab"_s);
        sink.assign({appRow(u"app1"_s, 10), fileRow(u"f1"_s)});
        sink.current = 0;
        merge.namesShown();
        merge.results(2, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a99"_s, 99)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"a99"_s, u"app1"_s, u"f1"_s}));
        QVERIFY(merge.takeBetterFirstRow());
        QVERIFY(!merge.takeBetterFirstRow());
        // Recent rows keep their place too, wherever they are.
        merge.begin(3, u"ab"_s);
        sink.assign({appRow(u"app1"_s, 10), fileRow(u"recent"_s, true), fileRow(u"f1"_s)});
        sink.current = 0;
        merge.namesShown();
        merge.results(3, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a99"_s, 99)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"app1"_s, u"recent"_s, u"a99"_s, u"f1"_s}));
        QVERIFY(!merge.takeBetterFirstRow());
        // And favorites.
        merge.begin(5, u"ab"_s);
        SearchResult favorite = fileRow(u"kept"_s);
        favorite.favorite = true;
        sink.assign({favorite, fileRow(u"f1"_s)});
        sink.current = 0;
        merge.namesShown();
        merge.results(5, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a99"_s, 99)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"kept"_s, u"a99"_s, u"f1"_s}));
        QVERIFY(!merge.takeBetterFirstRow());
        // Files named just what was typed do not (there may be dozens): the
        // row goes before them, past the apps that match better.
        merge.begin(4, u"ab"_s);
        sink.assign({appRow(u"app1"_s, 10), fileRow(u"ab.txt"_s, false, true), fileRow(u"ab.md"_s, false, true)});
        sink.current = -1;
        merge.namesShown();
        merge.results(4, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a5"_s, 5)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"app1"_s, u"a5"_s, u"ab.txt"_s, u"ab.md"_s}));
    }

    void mergeUpdatesInPlace()
    {
        Fixture f;
        installThree(f);
        ListSink sink;
        Merge merge(sink, f.host->catalog());
        merge.begin(1, u"ab"_s);
        sink.assign({appRow(u"app1"_s, 10), fileRow(u"f1"_s)});
        merge.namesShown();
        merge.results(1, u"test.a"_s, u"main"_s,
            {scoredItem(u"x"_s, u"ax"_s, 90, u"one"_s), scoredItem(u"y"_s, u"ay"_s, 80), scoredItem(u"z"_s, u"az"_s, 70)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"ax"_s, u"ay"_s, u"az"_s, u"app1"_s, u"f1"_s}));
        // The same ids again (a rerun): rewritten where they are, whatever
        // their new scores; the one gone goes; the new one goes in by score
        // against the rows as they are then (above the one now scoring 5).
        merge.results(1, u"test.a"_s, u"main"_s,
            {scoredItem(u"z"_s, u"az2"_s, 95), scoredItem(u"x"_s, u"ax2"_s, 5, u"two"_s), scoredItem(u"n"_s, u"an"_s, 50)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"an"_s, u"ax2"_s, u"az2"_s, u"app1"_s, u"f1"_s}));
        QCOMPARE(sink.rows[1].plugin->subtitle, u"two"_s);
        QCOMPARE(sink.rows[1].path, u"winshun-plugin:test.a/main/x"_s);
        QCOMPARE(merge.pluginRows(), 3);
    }

    void mergePartialAndOldQuery()
    {
        Fixture f;
        installThree(f);
        ListSink sink;
        Merge merge(sink, f.host->catalog());
        merge.begin(1, u"ab"_s);
        sink.assign({appRow(u"app1"_s, 10)});
        merge.namesShown();
        // Push mode: partial batches add up and go in with the final answer.
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"a1"_s, 60)}, true, false);
        QCOMPARE(sink.count(), 1);
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"2"_s, u"a2"_s, 70)}, true, false);
        QCOMPARE(sink.count(), 1);
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"3"_s, u"a3"_s, 65)}, false, false);
        QCOMPARE(sink.names(), (QStringList {u"a2"_s, u"a3"_s, u"a1"_s, u"app1"_s}));
        // An answer to an earlier query is dropped; one with the final batch
        // replacing the partial ones counts the final batch alone.
        merge.begin(2, u"abc"_s);
        sink.assign({appRow(u"app1"_s, 10)});
        merge.namesShown();
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"9"_s, u"old"_s, 99)}, false, true);
        QCOMPARE(sink.count(), 1);
        merge.results(2, u"test.b"_s, u"main"_s, {scoredItem(u"1"_s, u"b1"_s, 60)}, true, false);
        merge.results(2, u"test.b"_s, u"main"_s, {scoredItem(u"2"_s, u"b2"_s, 70)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"b2"_s, u"app1"_s}));
    }

    void mergeKeywordMode()
    {
        Fixture f;
        installThree(f);
        ListSink sink;
        sink.assign({appRow(u"old"_s, 10), fileRow(u"older"_s)});
        Merge merge(sink, f.host->catalog());
        merge.begin(1, u"aa x"_s, u"test.a"_s, u"main"_s);
        QVERIFY(merge.keywordMode());
        QVERIFY(merge.namesReady()); // no name search to wait for
        // The first batch replaces the rows whatever it says; later partial
        // batches are appended; the final answer replaces the lot. Another
        // plugin's answer (a regex trigger) is not the list's.
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"1"_s, u"p1"_s, 50)}, true, false);
        QCOMPARE(sink.names(), QStringList {u"p1"_s});
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem(u"2"_s, u"p2"_s, 50)}, true, false);
        QCOMPARE(sink.names(), (QStringList {u"p1"_s, u"p2"_s}));
        merge.results(1, u"test.b"_s, u"main"_s, {scoredItem(u"1"_s, u"b1"_s, 99)}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"p1"_s, u"p2"_s}));
        Items final;
        for (int i = 0; i < 10; ++i)
            final.push_back(scoredItem(QString::number(i), u"f%1"_s.arg(i), 50)); // no quota in keyword mode
        merge.results(1, u"test.a"_s, u"main"_s, final, false, true);
        QCOMPARE(sink.count(), 10);
        QCOMPARE(sink.rows[0].name, u"f0"_s); // in the plugin's order (every score alike)
        QVERIFY(sink.rows[0].plugin->subtitle.isEmpty()); // no "查看全部" here
        // The order given, unless some item has a score.
        Items some {scoredItem(u"a"_s, u"low"_s, 10), scoredItem(u"b"_s, u"high"_s, 90)};
        some[0].hasScore = false;
        some[0].score = 50;
        merge.results(1, u"test.a"_s, u"main"_s, some, false, true);
        QCOMPARE(sink.names(), (QStringList {u"high"_s, u"low"_s}));
        // An empty answer empties the list.
        merge.results(1, u"test.a"_s, u"main"_s, {}, false, true);
        QCOMPARE(sink.count(), 0);
        // A replace effect: the items as the list.
        merge.replace(u"test.a"_s, u"main"_s, {scoredItem(u"r"_s, u"second level"_s, 50)});
        QCOMPARE(sink.names(), QStringList {u"second level"_s});
    }

    void mergeKeywordPartialIdentities()
    {
        Fixture f;
        installThree(f);
        ListSink sink;
        Merge merge(sink, f.host->catalog());
        merge.begin(1, u"aa x"_s, u"test.a"_s, u"main"_s);
        merge.results(1, u"test.a"_s, u"main"_s,
            {scoredItem({}, u"A"_s, 50), scoredItem(u"named"_s, u"named"_s, 50)}, true, false);
        const QString first = sink.rows[0].path;
        merge.results(1, u"test.a"_s, u"main"_s,
            {scoredItem({}, u"B"_s, 50), scoredItem(u"named"_s, u"duplicate"_s, 50)}, true, false);
        QCOMPARE(sink.names(), (QStringList {u"A"_s, u"named"_s, u"B"_s}));
        QVERIFY(sink.rows[2].path != first);
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem({}, u"replacement"_s, 50)}, false, true);
        QCOMPARE(sink.count(), 1);
        QCOMPARE(sink.rows[0].path, first);
        Items many;
        for (int i = 0; i < kMaxItems; ++i)
            many.append(scoredItem(QString::number(i), u"row"_s, 50));
        merge.results(1, u"test.a"_s, u"main"_s, many, true, false);
        QCOMPARE(sink.count(), kMaxItems);
        merge.results(1, u"test.a"_s, u"main"_s, {scoredItem({}, u"overflow"_s, 50)}, true, false);
        QCOMPARE(sink.count(), kMaxItems);
    }

    // #786 #28: content-search deduplication normalizes '/' vs '\\' in open.target.
    void mergeContentDedupNormalizesSeparators()
    {
        Fixture f;
        Spec provider;
        provider.id = u"test.ocr"_s;
        provider.commandExtra = {{u"contentSearch"_s, true}};
        QVERIFY(!f.install(provider).isEmpty());
        const Catalog& catalog = f.host->catalog();
        const QString command = catalog.find(provider.id)->manifest->commands.first().id;

        SearchResult nativeRow = fileRow(u"report.pdf"_s);
        nativeRow.path = u"C:\\Docs\\report.pdf"_s;
        nativeRow.line = 1;

        ListSink sink;
        Merge merge(sink, catalog);
        merge.begin(1, u"quarterly"_s, {}, {}, true);
        sink.assign({nativeRow});
        merge.namesShown();

        Item dup;
        dup.id = u"dup"_s;
        dup.title = u"dup-report.pdf"_s;
        dup.open.kind = Open::Kind::Path;
        dup.open.target = u"C:/Docs/report.pdf"_s; // forward slashes vs native backslash

        Item fresh;
        fresh.id = u"fresh"_s;
        fresh.title = u"other.pdf"_s;
        fresh.open.kind = Open::Kind::Path;
        fresh.open.target = u"C:/Docs/other.pdf"_s;

        merge.results(1, provider.id, command, {dup, fresh}, false, true);
        QCOMPARE(sink.names(), (QStringList {u"report.pdf"_s, u"other.pdf"_s}));
    }

    void installPreservesNeighborAndDataFolders()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        const QString source = f.dir.path() + u"/source"_s;
        QVERIFY(writeFile(source + u"/plugin.json"_s, zeroManifest(u"test.inst"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(userDir + u"/test.inst.old/plugin.json"_s, zeroManifest(u"test.inst.old"_s, u"1.0.0"_s)));
        const auto candidate = install::inspect(source);
        QVERIFY(candidate && candidate->manifest);
        QString error;
        for (int i = 0; i < 2; ++i) {
            QVERIFY2(!install::place(*candidate, userDir, &error).isEmpty(), qPrintable(error));
            QVERIFY(QFileInfo::exists(userDir + u"/test.inst.old/plugin.json"_s));
        }
        // A previous version could use a data-folder name as a plugin id.
        // Removing another plugin must leave that program alone.
        QVERIFY(writeFile(userDir + u"/test.inst.data/plugin.json"_s, "old plugin"));
        QVERIFY(!install::remove(userDir, {}, u"test.inst"_s, true).isEmpty());
        QVERIFY(QFileInfo::exists(userDir + u"/test.inst.data/plugin.json"_s));
        QVERIFY(!Manifest::parse(zeroManifest(u"test.inst.data"_s, u"1.0.0"_s), &error));
        // An unrelated folder is never an installed version to replace.
        QVERIFY(writeFile(userDir + u"/test.other/valuable.txt"_s, "kept"));
        QVERIFY(writeFile(source + u"/plugin.json"_s, zeroManifest(u"test.other"_s, u"1.0.0"_s)));
        const auto other = install::inspect(source);
        QVERIFY(other && other->manifest);
        QVERIFY(install::place(*other, userDir, &error).isEmpty());
        QVERIFY(QFileInfo::exists(userDir + u"/test.other/valuable.txt"_s));
    }

    // GitHub #253: a folder of the id's name that is no installed plugin is
    // refused unasked, as before; told the name to put it aside under, the
    // install renames it beside and deletes nothing.
    void installOverForeignFolderRenamesItAside()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        const QString source = f.dir.path() + u"/source"_s;
        QVERIFY(writeFile(source + u"/plugin.json"_s, zeroManifest(u"test.foreign"_s, u"1.0.0"_s)));
        // What an uninstall its program's files survived looks like: no plugin.json, the rest there.
        QVERIFY(writeFile(userDir + u"/test.foreign/leftover.exe"_s, "held"));
        QVERIFY(writeFile(userDir + u"/test.foreign/notes/data.txt"_s, "mine"));
        QCOMPARE(install::obstacle(userDir, u"test.foreign"_s), install::Obstacle::Foreign);
        QCOMPARE(install::obstacle(userDir, u"test.none"_s), install::Obstacle::None);
        const auto candidate = install::inspect(source);
        QVERIFY(candidate && candidate->manifest);
        QString error;
        QVERIFY(install::place(*candidate, userDir, &error).isEmpty());
        QVERIFY2(error.contains(u"不是已安装的插件文件夹"_s), qPrintable(error));
        QVERIFY(QFileInfo::exists(userDir + u"/test.foreign/leftover.exe"_s));
        // A path for the name is no name: nothing moves out of the plugins folder.
        QVERIFY(install::place(*candidate, userDir, &error, u"../elsewhere"_s).isEmpty());
        QVERIFY(install::place(*candidate, userDir, &error, u"sub\\dir"_s).isEmpty());
        QVERIFY(QFileInfo::exists(userDir + u"/test.foreign/leftover.exe"_s));
        QVERIFY(!QFileInfo::exists(f.dir.path() + u"/elsewhere"_s));
        // The name offered: beside the plugin, not taken; another when that one is.
        const QString aside = install::asideName(userDir, u"test.foreign"_s);
        QVERIFY2(aside.startsWith(u"test.foreign.old-"_s) && !aside.contains(u'/') && !aside.contains(u'\\'), qPrintable(aside));
        QVERIFY(!QFileInfo::exists(userDir + u'/' + aside));
        QVERIFY(QDir().mkpath(userDir + u'/' + aside + u"/taken"_s));
        const QString another = install::asideName(userDir, u"test.foreign"_s);
        QVERIFY2(another != aside && !QFileInfo::exists(userDir + u'/' + another), qPrintable(another));
        QVERIFY(QDir(userDir + u'/' + aside).removeRecursively());
        // A name already there is not written into either.
        QVERIFY(QDir().mkpath(userDir + u'/' + another));
        QVERIFY(install::place(*candidate, userDir, &error, another).isEmpty());
        QVERIFY2(error.contains(u"已经存在"_s), qPrintable(error));
        QVERIFY(QDir(userDir + u'/' + another).removeRecursively());
        // Asked and answered yes: renamed beside with everything in it, the plugin in its place.
        const QString placed = install::place(*candidate, userDir, &error, aside);
        QVERIFY2(!placed.isEmpty(), qPrintable(error));
        QVERIFY(QFileInfo::exists(userDir + u"/test.foreign/plugin.json"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.foreign/leftover.exe"_s));
        QVERIFY(QFileInfo::exists(userDir + u'/' + aside + u"/leftover.exe"_s));
        QVERIFY(QFileInfo::exists(userDir + u'/' + aside + u"/notes/data.txt"_s));
        QCOMPARE(install::obstacle(userDir, u"test.foreign"_s), install::Obstacle::None);
        f.host->catalog().scan();
        QVERIFY(f.host->catalog().find(u"test.foreign"_s));
        QVERIFY(!f.host->catalog().find(aside)); // what was put aside is no plugin to the catalog
        // A link in the way is its own obstacle, not a foreign folder.
        QVERIFY(QDir().mkpath(f.dir.path() + u"/elsewhere/code"_s));
        QVERIFY2(makeJunction(userDir + u"/test.linked"_s, f.dir.path() + u"/elsewhere/code"_s), "mklink /J");
        QCOMPARE(install::obstacle(userDir, u"test.linked"_s), install::Obstacle::Link);
        QVERIFY(QDir().rmdir(userDir + u"/test.linked"_s));
    }

    // GitHub #253: removing a plugin whose program still holds a file deletes
    // nothing (before, plugin.json went and the rest stayed: a folder that
    // was no plugin and could not be installed over). What could not be
    // deleted after moving out of the way is swept at the next start.
    void removeIsAllOrNothing()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        const QString folder = userDir + u"/test.held"_s;
        QVERIFY(writeFile(folder + u"/plugin.json"_s, zeroManifest(u"test.held"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(folder + u"/bin/held.exe"_s, "held"));
        // Its program running: a file in the folder held open, as a loaded image is.
        const std::wstring heldPath = QDir::toNativeSeparators(folder + u"/bin/held.exe"_s).toStdWString();
        HANDLE held = ::CreateFileW(heldPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(held != INVALID_HANDLE_VALUE);
        const QString why = install::remove(userDir, {}, u"test.held"_s, false);
        QVERIFY2(why.contains(u"删不掉"_s), qPrintable(why));
        QVERIFY(QFileInfo::exists(folder + u"/plugin.json"_s)); // whole: still a plugin, to be removed again later
        QVERIFY(QFileInfo::exists(folder + u"/bin/held.exe"_s));
        QCOMPARE(install::obstacle(userDir, u"test.held"_s), install::Obstacle::None);
        QVERIFY(QDir(userDir).entryList({u".winshun-remove-*"_s}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
        ::CloseHandle(held);
        QVERIFY2(install::remove(userDir, {}, u"test.held"_s, false).isEmpty(), "remove after the file was let go");
        QVERIFY(!QFileInfo::exists(folder));
        QVERIFY(QDir(userDir).entryList({u".winshun-remove-*"_s}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
        // A holder a removal left (deleting after the move failed): gone at the next start, the plugins beside it untouched.
        QVERIFY(writeFile(userDir + u"/.winshun-remove-abc123/plugin/plugin.json"_s, zeroManifest(u"test.gone"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(userDir + u"/.winshun-remove-abc123/plugin/bin/x.exe"_s, "x"));
        QVERIFY(writeFile(userDir + u"/test.stays/plugin.json"_s, zeroManifest(u"test.stays"_s, u"1.0.0"_s)));
        QSettings state(f.dir.path() + u"/state.ini"_s, QSettings::IniFormat);
        updates::prepare(f.dir.path() + u"/plugin-updates"_s, userDir, state, u"0.0-test"_s, [](const QString&) { return std::pair<bool, QStringList>(); });
        QVERIFY(!QFileInfo::exists(userDir + u"/.winshun-remove-abc123"_s));
        QVERIFY(QFileInfo::exists(userDir + u"/test.stays/plugin.json"_s));
        f.host->catalog().scan();
        QVERIFY(!f.host->catalog().find(u"test.gone"_s));
    }

    void keywordWinsOverOtherTriggers_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("resident") << u"resident"_s;
        QTest::newRow("once") << u"once"_s;
    }

    void keywordWinsOverOtherTriggers()
    {
        QFETCH(QString, mode);
        Fixture f;
        Spec spec;
        spec.mode = mode;
        spec.role = mode == u"once" ? u"--once"_s : u"--serve"_s;
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        spec.commands = {
            QJsonObject {{u"id"_s, u"main"_s}, {u"keyword"_s, u"fk"_s}},
            QJsonObject {{u"id"_s, u"secondary"_s}, {u"triggers"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"regex"_s}, {u"regex"_s, u"^fk.*$"_s}}}}}};
        QVERIFY(!f.install(spec).isEmpty());
        for (std::uint64_t id : {1u, 2u}) {
            QVERIFY(f.host->query(u"fk text"_s, Scope::All, id));
            QVERIFY2(f.waitFinal(id), qPrintable(f.logs.join(u'\n')));
            QCOMPARE(f.finalFor(id)->command, u"main"_s);
        }
    }

    void disabledOnceCannotFinish_data()
    {
        QTest::addColumn<bool>("action");
        QTest::addColumn<int>("cause");
        for (const bool action : {false, true}) {
            for (int cause = 0; cause < 3; ++cause)
                QTest::newRow(qPrintable(QString::number(action) + u'-' + QString::number(cause))) << action << cause;
        }
    }

    void disabledOnceCannotFinish()
    {
        QFETCH(bool, action);
        QFETCH(int, cause);
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--slow"_s, u"2000"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"timeoutMs"_s, 5000}};
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        if (action)
            f.host->action(77, spec.id, u"main"_s, u"default"_s, QJsonObject {}, {});
        else
            QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return !f.startedPids.empty(); }, 5000));
        if (cause == 0)
            f.host->setEnabled(spec.id, false);
        else if (cause == 1) {
            QVERIFY(QFile::remove(folder + u"/plugin.json"_s));
            f.host->catalog().scan();
        } else {
            f.host->catalog().setConfirmed({{spec.id, {}}});
            spec.permissions = {u"network"_s};
            QVERIFY(writeFile(folder + u"/plugin.json"_s, manifestFor(spec)));
            f.host->catalog().scan();
        }
        QVERIFY2(processGone(f.startedPids[0], 700), "an unavailable plugin must stop promptly");
        QVERIFY(QTest::qWaitFor([&] { return action ? !f.actions.empty() : !f.failures.empty(); }, 1000));
        QCOMPARE(f.results.size(), 0u);
        if (action) {
            QCOMPARE(f.actions.size(), 1u);
            QVERIFY(!f.actions[0].ok);
        } else
            QCOMPARE(f.failures.size(), 1u);
    }

    void disabledDebounceEndsQuery()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.runtimeExtra = {{u"debounceMs"_s, 300}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        f.host->setEnabled(spec.id, false);
        QVERIFY(f.waitFailure(1, 500));
        QVERIFY(f.startedPids.empty());
        QVERIFY(f.results.empty());
        QCOMPARE(f.failures.size(), 1u);
    }

    void onceRerunCancelledFromResult()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--rerun"_s, u"0.2"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        QObject::connect(f.host.get(), &Host::results, f.host.get(), [&] { f.host->cancelAll(); });
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QTest::qWait(1300);
        QCOMPARE(f.startedPids.size(), 1u);
        QCOMPARE(f.results.size(), 1u);
    }

    void onceTotalOutputIsBounded()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--many-lines"_s, u"5000"_s}; // 20 MiB in small lines
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"timeoutMs"_s, 5000}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFailure(1), qPrintable(f.logs.join(u'\n')));
        QVERIFY(f.failureOf(1).contains(u"16 MB"_s));
        QCOMPARE(f.failures.size(), 1u);
        QVERIFY(f.results.empty());
        spec.args.clear();
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk normal"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
    }

    void queryCache_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("manifestCache");
        QTest::newRow("resident-result") << u"resident"_s << false;
        QTest::newRow("resident-manifest") << u"resident"_s << true;
        QTest::newRow("once-result") << u"once"_s << false;
        QTest::newRow("once-manifest") << u"once"_s << true;
    }

    void queryCacheEvictsLargeAnswers()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--cache"_s, u"60"_s, u"--payload"_s, u"800000"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        for (std::uint64_t id = 1; id <= 3; ++id) {
            QVERIFY(f.host->query(u"fk "_s + QString::number(id), Scope::All, id));
            QVERIFY(f.waitFinal(id));
        }
        QCOMPARE(f.startedPids.size(), 3u);
        QVERIFY(f.host->query(u"fk 3"_s, Scope::All, 4));
        QVERIFY(f.waitFinal(4));
        QCOMPARE(f.startedPids.size(), 3u); // newest is still cached
        QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 5));
        QVERIFY(f.waitFinal(5));
        QCOMPARE(f.startedPids.size(), 4u); // oldest evicted by the memory budget
    }

    void queryCache()
    {
        QFETCH(QString, mode);
        QFETCH(bool, manifestCache);
        Fixture f;
        Spec spec;
        spec.mode = mode;
        spec.role = mode == u"once" ? u"--once"_s : u"--serve"_s;
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        if (manifestCache)
            spec.commandExtra = {{u"cache"_s, 1}};
        else
            spec.args = {u"--cache"_s, u"1"_s};
        QVERIFY(!f.install(spec).isEmpty());
        int sent = 0;
        f.host->setDeveloperMode(true);
        QObject::connect(f.host.get(), &Host::traced, f.host.get(), [&](const QString&, const QString& direction,
            const QString&, const QString& detail, int) {
            if (direction == u"→" && detail.contains(u"\"method\":\"query\""_s))
                ++sent;
        });
        const auto asks = [&] { return mode == u"once" ? int(f.startedPids.size()) : sent; };
        QVERIFY(f.host->query(u"fk repeat"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QCOMPARE(asks(), 1);
        QVERIFY(f.host->query(u"fk repeat"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QCOMPARE(asks(), 1); // no process start, pipe round trip or network request
        const QJsonObject filters {{u"type"_s, u"image"_s}};
        QVERIFY(f.host->query(u"fk repeat"_s, Scope::All, 3, filters));
        QVERIFY(f.waitFinal(3));
        QCOMPARE(asks(), 2);
        f.host->setPluginSettings(spec.id, {{u"changed"_s, true}});
        QVERIFY(f.host->query(u"fk repeat"_s, Scope::All, 4, filters));
        QVERIFY(f.waitFinal(4));
        QCOMPARE(asks(), 3);
        QTest::qWait(1100);
        QVERIFY(f.host->query(u"fk repeat"_s, Scope::All, 5, filters));
        QVERIFY(f.waitFinal(5));
        QCOMPARE(asks(), 4);
        f.host->shutdown(false); // all callbacks finish while the counters live
    }

    void residentActionTimeoutCanIdleExit()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--hang-action"_s};
        spec.runtimeExtra = {{u"timeoutMs"_s, 100}, {u"idleExitSec"_s, 1}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        f.host->action(77, spec.id, u"main"_s, u"default"_s, QJsonObject {}, {});
        QVERIFY(QTest::qWaitFor([&] { return !f.actions.empty(); }, 1000));
        QCOMPARE(f.actions.size(), 1u);
        QVERIFY(!f.actions[0].ok);
        QVERIFY(QTest::qWaitFor([&] { return !f.exitCodes.empty(); }, 3000));
        QCOMPARE(f.actions.size(), 1u);
    }

    // winshun.tools as it comes with Win顺 runs on a thread of the runner, not
    // as a process: answers, stops when disabled (the runner stays) and
    // starts there again.
    void builtInToolsRunInsideTheRunner()
    {
        Fixture f([](Host::Options& o) { o.bundledPluginDir = o.dataRoot + u"/../bundled"_s; });
        const QString folder = f.dir.path() + u"/bundled/winshun.tools"_s;
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(QFile::copy(QString::fromUtf8(WINSHUN_SOURCE_PLUGINS) + u"/winshun.tools/plugin.json"_s, folder + u"/plugin.json"_s));
        QVERIFY(QFile::copy(kFake, folder + u"/WinShunTools.exe"_s)); // would answer nothing like a calculator
        f.host->catalog().scan();
        f.host->setEnabled(u"winshun.tools"_s, true);
        const auto sum = [&](std::uint64_t id) -> QString {
            if (!f.host->query(u"= 1+2*3"_s, Scope::All, id) || !f.waitFinal(id))
                return u"no answer: "_s + f.logs.join(u'\n');
            const Result* r = f.finalFor(id);
            return r->items.empty() ? u"no rows"_s : r->items.front().title;
        };
        QCOMPARE(sum(1), u"7"_s);
        const quint32 runner = static_cast<quint32>(f.host->runnerFacts().value(u"pid"_s).toDouble());
        QVERIFY(runner);
        QCOMPARE(f.startedPids, std::vector<quint32> {runner});
        QCOMPARE(f.host->state(u"winshun.tools"_s).pid, 0u); // the runner's memory is not the plugin's

        f.host->setEnabled(u"winshun.tools"_s, false);
        QVERIFY2(QTest::qWaitFor([&] { return f.exitCodes.size() == 1; }, 5000), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.exitCodes.front(), 0u);
        f.host->setEnabled(u"winshun.tools"_s, true);
        QCOMPARE(sum(2), u"7"_s);
        QCOMPARE(static_cast<quint32>(f.host->runnerFacts().value(u"pid"_s).toDouble()), runner);
        QCOMPARE(f.startedPids.size(), 2u);
        QCOMPARE(f.startedPids.back(), runner);
    }

    // winshun/status (GitHub #458): what a resident plugin says of its long
    // work is its card's, a button's click goes back as an action, and the
    // report leaves with the process.
    void statusReportReachesTheCardAndItsButtonActs()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--status"_s};
        spec.settings = QJsonArray {parseObject(R"({"key":"model","type":"choice","title":"Model","default":"chat","options":[{"value":"chat","title":"Chat"},{"value":"translate","title":"Translate"}]})")};
        QVERIFY(!f.install(spec).isEmpty());
        int changes = 0;
        QStringList notices;
        QObject::connect(f.host.get(), &Host::reportChanged, f.host.get(), [&](const QString& id) { if (id == spec.id) ++changes; });
        QObject::connect(f.host.get(), &Host::notice, f.host.get(), [&](const QString&, const QString& text) { notices.append(text); });
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return f.host->state(spec.id).report.has_value(); }, 5000), qPrintable(f.logs.join(u'\n')));
        Host::Report report = *f.host->state(spec.id).report;
        QCOMPARE(report.text, u"indexing 3 / 12"_s);
        QCOMPARE(report.tone, u"busy"_s); // a bar and no tone: at work
        QCOMPARE(report.progress, 0.25);
        QCOMPARE(report.actions, (QList<Host::Report::Action> {{u"pause"_s, u"Pause"_s}}));
        QCOMPARE(changes, 1);
        // Saying it is at work keeps it from being swapped while the user is
        // away (PluginUpdates::applyWhenQuiet), its query answered or not.
        QTest::qWait(300);
        QVERIFY(!f.host->quiet(spec.id));

        f.host->statusAction(spec.id, u"resume"_s); // not a button on show: not sent
        f.host->statusAction(spec.id, u"pause"_s);
        QVERIFY(QTest::qWaitFor([&] { return changes == 2 && notices.contains(u"status pause"_s); }, 5000));
        report = *f.host->state(spec.id).report;
        QCOMPARE(report.text, u"paused 3 / 12"_s);
        QCOMPARE(report.tone, u"idle"_s);
        QCOMPARE(report.progress, 1.0);
        QVERIFY(!notices.contains(u"status resume"_s));
        QVERIFY2(QTest::qWaitFor([&] { return f.host->quiet(spec.id); }, 5000), qPrintable(f.logs.join(u'\n'))); // paused: it does nothing
        QVERIFY(!f.host->quiet(u"no.such.plugin"_s));

        // A button's link (a key's page, 0.54.0): an http(s) page is opened; a
        // file or Win顺's own address is not a card button's to open. Its
        // setQuery (查看备份, GitHub #502) shows the launcher; one of blanks, not.
        // Another plugin's card is opened (0.57.0, statusCards: 打开本地模型),
        // not its own or one that is no plugin's; a copy is copied (statusCopy).
        QStringList links;
        QStringList queries;
        QStringList cards;
        QStringList copies;
        QObject::connect(f.host.get(), &Host::statusLink, f.host.get(), [&](const QString&, const QString& url) { links.append(url); });
        QObject::connect(f.host.get(), &Host::statusQuery, f.host.get(), [&](const QString& id, const QString& text) {
            queries.append(id + u'|' + text);
        });
        QObject::connect(f.host.get(), &Host::statusCard, f.host.get(), [&](const QString& id, const QString& card) {
            cards.append(id + u'|' + card);
        });
        QObject::connect(f.host.get(), &Host::statusCopy, f.host.get(), [&](const QString& id, const QString& text) {
            copies.append(id + u'|' + text);
        });
        f.host->statusAction(spec.id, u"page"_s);
        QVERIFY(QTest::qWaitFor([&] { return notices.contains(u"status page"_s); }, 5000));
        QCOMPARE(links, QStringList {u"https://example.invalid/key"_s});
        QCOMPARE(queries, QStringList {spec.id + u"|fake "_s});
        QCOMPARE(cards, QStringList {spec.id + u"|winshun.localmodel"_s});
        QCOMPARE(copies, QStringList {spec.id + u"|http://127.0.0.1:39281/v1"_s});
        QCOMPARE(changes, 2); // the same report still

        QVERIFY(report.choiceAction);
        QCOMPARE(report.choiceAction->button.title, u"Start chat"_s);
        f.host->setPluginSettings(spec.id, {{u"model"_s, u"translate"_s}});
        f.host->statusAction(spec.id, u"inline"_s); // report still belongs to the previous selection
        f.host->setPluginSettings(spec.id, {{u"model"_s, u"chat"_s}});
        f.host->statusAction(spec.id, u"inline"_s);
        f.host->statusAction(spec.id, u"page"_s); // all prior replies have arrived when this one does
        QVERIFY(QTest::qWaitFor([&] { return notices.count(u"status page"_s) == 2; }, 5000));
        QCOMPARE(notices.count(u"status inline"_s), 1);

        f.host->statusAction(spec.id, u"clear"_s); // an empty text: nothing to show
        QVERIFY(QTest::qWaitFor([&] { return changes == 3; }, 5000));
        QVERIFY(!f.host->state(spec.id).report);

        // Said again, and gone with the process.
        f.host->reload(spec.id);
        QVERIFY(QTest::qWaitFor([&] { return changes == 4 && f.host->state(spec.id).report.has_value(); }, 5000));
        f.host->stop(spec.id);
        QVERIFY(QTest::qWaitFor([&] { return changes == 5; }, 5000));
        QVERIFY(!f.host->state(spec.id).report);
        QVERIFY(!f.host->quiet(spec.id)); // not running
    }

    void statusReportIsHeldToWhatTheCardShows()
    {
        QVERIFY(!Host::reportFrom({}));
        QVERIFY(!Host::reportFrom({{u"text"_s, u"  \n "_s}, {u"progress"_s, 0.5}}));
        const Host::Report plain = *Host::reportFrom({{u"text"_s, u"ready:\n 926 files"_s}});
        QCOMPARE(plain.text, u"ready: 926 files"_s);
        QCOMPARE(plain.tone, u"ok"_s);
        QVERIFY(plain.progress < 0);
        QVERIFY(plain.actions.isEmpty());
        QJsonArray actions;
        for (const char* id : {"a", "", "a", "b", "c"})
            actions.append(QJsonObject {{u"id"_s, QString::fromLatin1(id)}, {u"title"_s, u"a title that is far too long for a button"_s}});
        actions.prepend(QJsonObject {{u"id"_s, u"untitled"_s}});
        const Host::Report full = *Host::reportFrom({{u"text"_s, QString(500, u'x')}, {u"tone"_s, u"purple"_s}, {u"progress"_s, -3},
            {u"actions"_s, actions}});
        QCOMPARE(full.text.size(), Host::kReportText);
        QCOMPARE(full.tone, u"busy"_s);
        QCOMPARE(full.progress, 0.0);
        QCOMPARE(full.actions.size(), Host::kReportActions);
        QCOMPARE(full.actions[0].id, u"a"_s);
        QCOMPARE(full.actions[0].title.size(), 16);
        QCOMPARE(full.actions[1].id, u"b"_s);
        QCOMPARE(Host::reportFrom({{u"text"_s, u"x"_s}, {u"tone"_s, u"warn"_s}, {u"progress"_s, u"half"_s}})->progress, -1.0);
    }

    void runnerCrashReleasesHotkeysAndWork()
    {
        Fixture f;
        f.host->setBackoffScale(1);
        Spec spec;
        spec.args = {u"--hotkeys"_s, u"--tool"_s, u"index_status"_s};
        spec.runtimeExtra = {{u"timeoutMs"_s, 5000}};
        QVERIFY(!f.install(spec).isEmpty());
        QStringList hotkeys;
        QHash<QString, QString> kept; // the commands whose shortcut the plugin keeps itself
        QObject::connect(f.host.get(), &Host::hotkeysChanged, f.host.get(),
            [&](const QString&, const QStringList& keys, const QHash<QString, QString>& commands) {
                hotkeys = keys;
                kept = commands;
            });
        std::uint64_t call = 0;
        int cancelled = 0;
        ToolBridge bridge;
        bridge.known = [](const QString&) { return mcp::ToolHost::Known::Yes; };
        bridge.call = [&](std::uint64_t id, const QString&, const QString&, const QJsonObject&, auto) { call = id; };
        bridge.cancel = [&](std::uint64_t id) { if (id == call) ++cancelled; };
        f.host->setToolBridge(std::move(bridge));
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return call && !hotkeys.isEmpty(); }, 5000));
        QCOMPARE(kept, (QHash<QString, QString> {{u"run"_s, u"Ctrl+Shift+9"_s}}));
        int replies = 0;
        bool success = true;
        QVERIFY(f.host->request(spec.id, u"unanswered"_s, {}, [&](bool ok, const QJsonValue&) { ++replies; success = ok; }));
        const DWORD pid = static_cast<DWORD>(f.host->runnerFacts().value(u"pid"_s).toDouble());
        const HANDLE runner = ::OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        QVERIFY(runner);
        const bool ended = ::TerminateProcess(runner, 9);
        ::CloseHandle(runner);
        QVERIFY(ended);
        QVERIFY2(QTest::qWaitFor([&] { return replies == 1 && hotkeys.isEmpty() && kept.isEmpty() && cancelled == 1 && f.exitCodes.size() == 1; }, 1000),
            qPrintable(f.logs.join(u'\n')));
        QVERIFY(!success);
        QCOMPARE(f.failures.size(), 1u);
    }

    // ---- installing, removing, secrets (Install.h, Secrets.h) ------------------
    void installFromFolder()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        const QString source = f.dir.path() + u"/src/anything"_s;
        QVERIFY(writeFile(source + u"/plugin.json"_s, zeroManifest(u"test.inst"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(source + u"/README.md"_s, "# hi"));
        QVERIFY(writeFile(source + u"/sub/data.txt"_s, "x"));
        std::optional<install::Candidate> c = install::inspect(source);
        QVERIFY(c.has_value());
        QVERIFY2(c->manifest.has_value(), qPrintable(c->error));
        QVERIFY(!c->archive);
        QCOMPARE(c->manifest->id, u"test.inst"_s);
        QString error;
        const QString placed = install::place(*c, userDir, &error);
        QVERIFY2(!placed.isEmpty(), qPrintable(error));
        QVERIFY(placed.endsWith(u"\\test.inst"_s));
        QVERIFY(QFileInfo::exists(userDir + u"/test.inst/plugin.json"_s));
        QVERIFY(QFileInfo::exists(userDir + u"/test.inst/sub/data.txt"_s));
        QVERIFY(QFileInfo::exists(source + u"/plugin.json"_s)); // copied, not moved
        f.host->catalog().scan();
        QVERIFY(f.host->catalog().find(u"test.inst"_s));
        // Not a plugin: the manifest's own words come back.
        QVERIFY(writeFile(f.dir.path() + u"/bad/plugin.json"_s, R"({"manifest":1,"id":"test.bad","name":"B","version":"1","commands":[{"id":"c","keyword":"a b","run":{"folder":"C:\\"}}]})"));
        c = install::inspect(f.dir.path() + u"/bad"_s);
        QVERIFY(c.has_value() && !c->manifest);
        QVERIFY2(c->error.contains(u"keyword 含空格"_s), qPrintable(c->error));
        QVERIFY(install::place(*c, userDir, &error).isEmpty());
        QVERIFY(writeFile(f.dir.path() + u"/empty/readme.txt"_s, "nothing"));
        c = install::inspect(f.dir.path() + u"/empty"_s);
        QVERIFY(c.has_value() && !c->manifest);
        QVERIFY2(c->error.contains(u"plugin.json"_s), qPrintable(c->error));
        QVERIFY(!install::inspect(f.dir.path() + u"/missing"_s).has_value());
        c = install::inspect(f.dir.path() + u"/empty/readme.txt"_s);
        QVERIFY(c.has_value() && !c->manifest); // a file that is no archive
    }

    void installFromZip()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        // The manifest at the root.
        const QString flat = f.dir.path() + u"/flat.wsplugin"_s;
        QVERIFY(writeZip(flat, {{u"plugin.json"_s, zeroManifest(u"test.zip"_s, u"1.0.0"_s)}, {u"icon.png"_s, "png"}, {u"lib/a.txt"_s, "a"}}));
        std::optional<install::Candidate> c = install::inspect(flat);
        QVERIFY(c.has_value());
        QVERIFY2(c->manifest.has_value(), qPrintable(c->error));
        QVERIFY(c->archive);
        QString error;
        QString placed = install::place(*c, userDir, &error);
        QVERIFY2(!placed.isEmpty(), qPrintable(error));
        install::discard(*c);
        QVERIFY(QFileInfo::exists(userDir + u"/test.zip/lib/a.txt"_s));
        QVERIFY(!QFileInfo::exists(c->dir)); // the temporary folder went
        // In one folder, as a zipped folder has it; a newer version replaces the old.
        const QString nested = f.dir.path() + u"/nested.zip"_s;
        QVERIFY(writeZip(nested, {{u"test.zip-2/plugin.json"_s, zeroManifest(u"test.zip"_s, u"1.1.0"_s)}, {u"test.zip-2/new.txt"_s, "n"}}));
        c = install::inspect(nested);
        QVERIFY(c.has_value());
        QVERIFY2(c->manifest.has_value(), qPrintable(c->error));
        QCOMPARE(compareVersions(c->manifest->version, u"1.0.0"_s) > 0, true);
        placed = install::place(*c, userDir, &error);
        QVERIFY2(!placed.isEmpty(), qPrintable(error));
        install::discard(*c);
        QVERIFY(QFileInfo::exists(userDir + u"/test.zip/new.txt"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.zip/lib/a.txt"_s)); // the old files went with the old version
        QVERIFY(!QFileInfo::exists(userDir + u"/test.zip.old"_s));
        f.host->catalog().scan();
        QCOMPARE(f.host->catalog().find(u"test.zip"_s)->manifest->version, u"1.1.0"_s);
        // Refused: a path leaving the folder, no manifest, not a zip.
        const QString slip = f.dir.path() + u"/slip.zip"_s;
        QVERIFY(writeZip(slip, {{u"plugin.json"_s, zeroManifest(u"test.slip"_s, u"1"_s)}, {u"../evil.txt"_s, "e"}}));
        c = install::inspect(slip);
        QVERIFY(c.has_value() && !c->manifest);
        QVERIFY2(c->error.contains(u"越出"_s), qPrintable(c->error));
        const QString none = f.dir.path() + u"/none.zip"_s;
        QVERIFY(writeZip(none, {{u"a/readme.txt"_s, "r"}}));
        c = install::inspect(none);
        QVERIFY(c.has_value() && !c->manifest);
        QVERIFY2(c->error.contains(u"plugin.json"_s), qPrintable(c->error));
        QVERIFY(writeFile(f.dir.path() + u"/junk.zip"_s, "not a zip"));
        c = install::inspect(f.dir.path() + u"/junk.zip"_s);
        QVERIFY(c.has_value() && !c->manifest);
        QVERIFY2(c->error.contains(u"zip"_s), qPrintable(c->error));
    }

    // #786 #32: reject zips whose declared uncompressed sizes exceed or overflow kMaxArchiveBytes.
    void installRejectsOversizedZip()
    {
        Fixture f;
        const auto patchCentralUncompSize = [](QByteArray& zip, const QByteArray& name, quint32 fakeSize) {
            int pos = 0;
            int patched = 0;
            while ((pos = zip.indexOf("PK\x01\x02", pos)) >= 0) {
                if (pos + 46 > zip.size())
                    break;
                const quint16 nameLen = static_cast<quint16>(static_cast<unsigned char>(zip[pos + 28])
                    | (static_cast<unsigned char>(zip[pos + 29]) << 8));
                if (pos + 46 + nameLen <= zip.size() && zip.mid(pos + 46, nameLen) == name) {
                    zip[pos + 24] = static_cast<char>(fakeSize & 0xFF);
                    zip[pos + 25] = static_cast<char>((fakeSize >> 8) & 0xFF);
                    zip[pos + 26] = static_cast<char>((fakeSize >> 16) & 0xFF);
                    zip[pos + 27] = static_cast<char>((fakeSize >> 24) & 0xFF);
                    ++patched;
                }
                pos += 4;
            }
            return patched == 1;
        };

        const QByteArray compressible(256, 'A');
        const QString singlePath = f.dir.path() + u"/single-big.zip"_s;
        QVERIFY(writeZip(singlePath, {{u"plugin.json"_s, zeroManifest(u"test.big"_s, u"1.0.0"_s)}, {u"big.bin"_s, compressible}}));
        QFile singleFile(singlePath);
        QVERIFY(singleFile.open(QIODevice::ReadOnly));
        QByteArray singleBytes = singleFile.readAll();
        singleFile.close();
        QVERIFY(patchCentralUncompSize(singleBytes, "big.bin", static_cast<quint32>(install::kMaxArchiveBytes + 1)));
        const QString singleErr = install::unpackArchive(singleBytes, f.dir.path() + u"/out-single"_s);
        QVERIFY2(singleErr.contains(u"超过"_s), qPrintable(singleErr));
        QVERIFY(!QFileInfo::exists(f.dir.path() + u"/out-single/big.bin"_s));

        const QString sumPath = f.dir.path() + u"/sum-big.zip"_s;
        QVERIFY(writeZip(sumPath,
            {{u"plugin.json"_s, zeroManifest(u"test.sum"_s, u"1.0.0"_s)}, {u"a.bin"_s, compressible}, {u"b.bin"_s, compressible}}));
        QFile sumFile(sumPath);
        QVERIFY(sumFile.open(QIODevice::ReadOnly));
        QByteArray sumBytes = sumFile.readAll();
        sumFile.close();
        QVERIFY(patchCentralUncompSize(sumBytes, "a.bin", 160u << 20));
        QVERIFY(patchCentralUncompSize(sumBytes, "b.bin", 160u << 20));
        const QString sumErr = install::unpackArchive(sumBytes, f.dir.path() + u"/out-sum"_s);
        QVERIFY2(sumErr.contains(u"超过"_s), qPrintable(sumErr));
    }

    // ---- the plugin library (Gallery.h) ------------------------------------------
    void galleryIssuesGoToTheAuthor()
    {
        namespace gallery = ws::plugin::gallery;
        const QString gh = u"https:"_s + u"//github.com/"_s;
        // The lists' filter (the library's, the installed ones': GitHub #275):
        // every word typed, anywhere in the plugin's words, case aside.
        const QString words = u"winshun.translate\n翻译\ntranslate text between languages\nfy"_s;
        QVERIFY(gallery::fitsFilter(words, {}));
        QVERIFY(gallery::fitsFilter(words, u"   "_s));
        QVERIFY(gallery::fitsFilter(words, u"翻译"_s));
        QVERIFY(gallery::fitsFilter(words, u"FY"_s));
        QVERIFY(gallery::fitsFilter(words, u" Text  translate "_s)); // each word, in any order
        QVERIFY(!gallery::fitsFilter(words, u"translate 截图"_s)); // one of them nowhere
        QVERIFY(!gallery::fitsFilter(words, u"ocr"_s));
        // 不感兴趣 (GitHub #442): away from the list as it opens, found by typing, alone in its own view.
        QVERIFY(gallery::listsHidden(false, false, false));
        QVERIFY(!gallery::listsHidden(true, false, false));
        QVERIFY(gallery::listsHidden(true, false, true));
        QVERIFY(gallery::listsHidden(true, true, false));
        QVERIFY(!gallery::listsHidden(false, true, false));
        QVERIFY(!gallery::listsHidden(false, true, true));
        // A plugin of someone else's repository: there, even with no homepage.
        QCOMPARE(gallery::issuesAddress(u"harafuhub/winshun-outlook"_s, {}), gh + u"harafuhub/winshun-outlook/issues"_s);
        QCOMPARE(gallery::issuesAddress(u"iuuuuuuuu/winshun-screenshot-translate"_s, gh + u"iuuuuuuuu/winshun-screenshot-translate"_s),
            gh + u"iuuuuuuuu/winshun-screenshot-translate/issues"_s);
        // Win顺's own, published by the library: Win顺's issues (their homepage).
        QCOMPARE(gallery::issuesAddress(u"LingCore/WinShun-plugins"_s, gh + u"LingCore/WinShun"_s), gh + u"LingCore/WinShun/issues"_s);
        // An older plugin kept in the library: the repository its homepage is in, else the library's.
        QCOMPARE(gallery::issuesAddress(u"LingCore/WinShun-plugins"_s, gh + u"crazy-zxx/WinShun-plugins/tree/main/plugins/x"_s),
            gh + u"crazy-zxx/WinShun-plugins/issues"_s);
        QCOMPARE(gallery::issuesAddress(u"LingCore/WinShun-plugins"_s, {}), gh + u"LingCore/WinShun-plugins/issues"_s);
        // Not from the library: the homepage says where.
        QCOMPARE(gallery::issuesAddress({}, gh + u"someone/tool.git"_s), gh + u"someone/tool/issues"_s);
        QCOMPARE(gallery::issuesAddress({}, u"https:"_s + u"//example.com/tool"_s), u"https:"_s + u"//example.com/tool"_s);
        QCOMPARE(gallery::issuesAddress({}, gh + u"someone"_s), gh + u"someone"_s); // no repository in it: the page itself
        // Nothing that could be opened as a program or a file.
        QVERIFY(gallery::issuesAddress({}, {}).isEmpty());
        QVERIFY(gallery::issuesAddress({}, u"C:/tools/run.exe"_s).isEmpty());
        QVERIFY(gallery::issuesAddress({}, u"file:"_s + u"///C:/x"_s).isEmpty());
        QVERIFY(gallery::issuesAddress(u"https:"_s + u"//evil.example/a"_s, {}).isEmpty());
        QVERIFY(gallery::issuesAddress(u"a/b/c"_s, {}).isEmpty());
        QVERIFY(gallery::issuesAddress(u"owner/.."_s, {}).isEmpty());
        // 主页 when the plugin gives none: its repository, not the library's.
        QCOMPARE(gallery::repositoryAddress(u"harafuhub/winshun-outlook"_s), gh + u"harafuhub/winshun-outlook"_s);
        QVERIFY(gallery::repositoryAddress(u"lingcore/winshun-plugins"_s).isEmpty());
        QVERIFY(gallery::repositoryAddress(u"/x/y"_s).isEmpty());
        QVERIFY(gallery::repositoryAddress({}).isEmpty());
        // The library's entry carries it.
        const QByteArray json = R"({"schema":1,"plugins":[{"id":"a.b","version":"1.0.0","url":"a.b-1.0.0.wsplugin",
            "sha256":"0000000000000000000000000000000000000000000000000000000000000000","size":1,"repo":"someone/a-b"}]})";
        QString error;
        const std::optional<gallery::Index> index = gallery::parse(json, u"https:"_s + u"//example.com/index.json"_s, &error);
        QVERIFY2(index && index->find(u"a.b"_s), qPrintable(error));
        QCOMPARE(index->find(u"a.b"_s)->repo, u"someone/a-b"_s);
    }

    void galleryListStatesAndPackage()
    {
        namespace gallery = ws::plugin::gallery;
        QTemporaryDir dir;
        const QString root = dir.path();
        // A package, and a list beside it naming it by a relative address.
        const QString package = root + u"/list/test.lib-1.2.0.wsplugin"_s;
        QVERIFY(QDir().mkpath(root + u"/list"_s));
        QVERIFY(writeZip(package, {{u"plugin.json"_s, zeroManifest(u"test.lib"_s, u"1.2.0"_s)}}));
        QFile file(package);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        file.close();
        const QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        const auto entry = [&](const QString& id, const QString& url, const QString& hash, qint64 size, const QString& minWinShun = {}) {
            return QJsonObject {{u"id"_s, id}, {u"name"_s, QJsonObject {{u"zh"_s, u"库"_s}, {u"en"_s, u"Lib"_s}}}, {u"version"_s, u"1.2.0"_s},
                {u"minWinShun"_s, minWinShun}, {u"keywords"_s, QJsonArray {u"lib"_s}},
                {u"permissions"_s, QJsonArray {u"network"_s, QJsonObject {{u"files:read"_s, QJsonArray {u"x"_s}}}}},
                {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"python"_s}}}, {u"url"_s, url}, {u"sha256"_s, hash},
                {u"size"_s, static_cast<double>(size)}};
        };
        QJsonObject withNotes = entry(u"test.lib"_s, u"test.lib-1.2.0.wsplugin"_s, sha.toUpper(), bytes.size());
        withNotes.insert(u"notes"_s, QJsonObject {{u"zh"_s, u"修好了 **一个** 问题。"_s}, {u"en"_s, u"Fixed **one** problem."_s}}); // GitHub #337
        const QJsonArray entries {
            withNotes,
            entry(u"test.new"_s, package, sha, bytes.size(), u"9.0"_s),
            entry(u"Bad Id"_s, package, sha, bytes.size()), // left out: the id
            entry(u"test.nohash"_s, package, QString(), bytes.size()), // left out: no SHA-256
            entry(u"test.lib"_s, package, sha, bytes.size()), // left out: the same id again
        };
        const QByteArray json = QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"generated"_s, u"2026-10-23T00:00:00Z"_s}, {u"plugins"_s, entries}}).toJson();
        const QString listPath = root + u"/list/index.json"_s;
        QString error;
        const std::optional<gallery::Index> index = gallery::parse(json, listPath, &error);
        QVERIFY2(index.has_value(), qPrintable(error));
        QCOMPARE(index->items.size(), 2u);
        QCOMPARE(index->skipped, 3);
        const gallery::Item* lib = index->find(u"test.lib"_s);
        QVERIFY(lib);
        QCOMPARE(lib->name.pick(u"en"_s), u"Lib"_s);
        QCOMPARE(lib->sha256, sha); // lower-cased
        QCOMPARE(lib->url, QDir::toNativeSeparators(package)); // beside the list
        QCOMPARE(lib->permissions, (QStringList {u"network"_s, u"files:read"_s}));
        QCOMPARE(lib->notes.pick(u"zh_CN"_s), u"修好了 **一个** 问题。"_s);
        QCOMPARE(lib->notes.pick(u"en"_s), u"Fixed **one** problem."_s);
        QVERIFY(index->find(u"test.new"_s)->notes.isEmpty()); // none in the list: no 更新内容
        QVERIFY(lib->program == Program::Python);
        QVERIFY(!gallery::parse("[]", listPath, &error));
        QVERIFY(!gallery::parse(R"({"schema":2,"plugins":[]})", listPath, &error));
        // From the web: a relative address is taken from the list's; anything but https is left out.
        const QJsonArray webEntries {
            entry(u"test.web"_s, u"test.web-1.wsplugin"_s, sha, 1),
            entry(u"test.http"_s, u"http:"_s + u"//example.com/a.wsplugin"_s, sha, 1),
            entry(u"test.file"_s, package, sha, 1),
        };
        const std::optional<gallery::Index> web = gallery::parse(QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, webEntries}}).toJson(),
            u"https:"_s + u"//example.com/dl/index.json"_s, &error);
        QVERIFY2(web.has_value(), qPrintable(error));
        QCOMPARE(web->items.size(), 1u);
        QCOMPARE(web->items[0].url, u"https:"_s + u"//example.com/dl/test.web-1.wsplugin"_s);
        QCOMPARE(web->skipped, 2);

        // The README beside the list (GitHub #304): taken with an https address and a hash; without either, none.
        const auto withReadme = [&](const QString& id, const QString& address, const QString& hash) {
            QJsonObject o = entry(id, id + u"-1.wsplugin"_s, sha, 1);
            o.insert(u"readme"_s, address);
            o.insert(u"readmeSha256"_s, hash);
            return o;
        };
        const QString readmeAt = u"https:"_s + u"//example.com/dl/readme-test.a-1.md"_s;
        const QJsonArray readmeEntries {
            withReadme(u"test.a"_s, readmeAt, sha.toUpper()),
            withReadme(u"test.b"_s, u"http:"_s + u"//example.com/readme.md"_s, sha),
            withReadme(u"test.c"_s, readmeAt, u"abc"_s),
            entry(u"test.d"_s, u"test.d-1.wsplugin"_s, sha, 1),
        };
        const std::optional<gallery::Index> readmes = gallery::parse(
            QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, readmeEntries}}).toJson(), u"https:"_s + u"//example.com/dl/index.json"_s, &error);
        QVERIFY2(readmes.has_value(), qPrintable(error));
        QCOMPARE(readmes->items.size(), 4u); // a README that is not taken does not cost the plugin its place
        QCOMPARE(readmes->items[0].readme, readmeAt);
        QCOMPARE(readmes->items[0].readmeSha256, sha);
        for (std::size_t i = 1; i < 4; ++i) {
            QVERIFY(readmes->items[i].readme.isEmpty());
            QVERIFY(readmes->items[i].readmeSha256.isEmpty());
        }

        // What each is here.
        const QString userDir = root + u"/user"_s;
        const QString bundledDir = root + u"/bundled"_s;
        Catalog catalog(userDir, bundledDir);
        const QString app = u"0.12.0"_s;
        const auto stateNow = [&](const gallery::Item& item) {
            catalog.scan();
            return gallery::stateOf(item, gallery::localOf(catalog, bundledDir, item.id), app);
        };
        gallery::Item asks = *lib; // the same, asking for a newer Win顺
        asks.minWinShun = u"9.0"_s;
        QVERIFY(stateNow(*lib) == gallery::State::Install);
        QVERIFY(stateNow(asks) == gallery::State::NeedsNewerApp);
        QVERIFY(writeFile(bundledDir + u"/test.lib/plugin.json"_s, zeroManifest(u"test.lib"_s, u"1.0.0"_s)));
        QVERIFY(stateNow(*lib) == gallery::State::Bundled);
        QVERIFY(stateNow(asks) == gallery::State::Bundled); // updated with Win顺
        QVERIFY(writeFile(userDir + u"/test.lib/plugin.json"_s, zeroManifest(u"test.lib"_s, u"1.0.0"_s)));
        QVERIFY(stateNow(*lib) == gallery::State::Update);
        QVERIFY(stateNow(asks) == gallery::State::NeedsNewerApp);
        QVERIFY(writeFile(userDir + u"/test.lib/plugin.json"_s, zeroManifest(u"test.lib"_s, u"1.2.0"_s)));
        QVERIFY(stateNow(*lib) == gallery::State::Installed);
        QVERIFY(writeFile(userDir + u"/test.lib/plugin.json"_s, zeroManifest(u"test.lib"_s, u"1.3.0"_s)));
        QVERIFY(stateNow(asks) == gallery::State::Installed); // newer than the list's: nothing to do

        // The package: fetched from its file in pieces, checked, saved, looked at by the install.
        int reports = 0;
        gallery::Fetched f = gallery::fetch(lib->url, lib->size + 1, {}, [&](qint64) { return ++reports > 0; });
        QCOMPARE(f.status, 200);
        QCOMPARE(f.body, bytes);
        QVERIFY(reports >= 1);
        QVERIFY(gallery::check(*lib, f.body) == gallery::Problem::None);
        QByteArray changed = f.body;
        changed[changed.size() / 2] = static_cast<char>(changed[changed.size() / 2] ^ 1);
        QVERIFY(gallery::check(*lib, changed) == gallery::Problem::HashMismatch);
        QVERIFY(gallery::check(*lib, f.body + "x") == gallery::Problem::SizeMismatch);
        gallery::Item huge = *lib;
        huge.size = gallery::kMaxPackageBytes + 1;
        QVERIFY(gallery::check(huge, f.body) == gallery::Problem::TooBig);
        QCOMPARE(gallery::fetch(lib->url, 10, {}).body.size(), 10); // cut at maxBytes
        const gallery::Fetched stopped = gallery::fetch(lib->url, 0, {}, [](qint64) { return false; });
        QCOMPARE(stopped.status, 0);
        QCOMPARE(stopped.error, static_cast<unsigned long>(ERROR_CANCELLED));
        QCOMPARE(gallery::fetch(root + u"/missing.wsplugin"_s, 0, {}).error, static_cast<unsigned long>(ERROR_FILE_NOT_FOUND));
        QCOMPARE(gallery::fetch(web->items[0].url, 0, {}).status, 0); // a web address and no fetcher
        const QString saved = gallery::saveTemporary(*lib, f.body, &error);
        QVERIFY2(!saved.isEmpty(), qPrintable(error));
        QVERIFY(saved.endsWith(u".wsplugin"_s));
        std::optional<install::Candidate> candidate = install::inspect(saved);
        QVERIFY(candidate.has_value());
        QVERIFY2(candidate->manifest.has_value(), qPrintable(candidate->error));
        QCOMPARE(candidate->manifest->id, u"test.lib"_s);
        install::discard(*candidate);
        QVERIFY(QFile::remove(saved));
    }

    // The offline setup's library (官网 反馈: a PC in an intranet reaches no GitHub):
    // library-plugins\offline\index.json beside the packages it lists
    // (tools/make_offline_library.py). Its entries are the published list's kind;
    // only those whose package is a file there are kept, and each package is
    // checked against its entry as any is.
    void galleryOfflineList()
    {
        namespace gallery = ws::plugin::gallery;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString offline = dir.path() + u"/library-plugins/offline"_s;
        QVERIFY(QDir().mkpath(offline));
        const QString present = offline + u"/test.one-1.0.0.wsplugin"_s;
        QVERIFY(writeZip(present, {{u"plugin.json"_s, zeroManifest(u"test.one"_s, u"1.0.0"_s)}}));
        QFile file(present);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        file.close();
        const QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        const auto entry = [&](const QString& id, const QString& url, const QString& hash, qint64 size) {
            return QJsonObject {{u"id"_s, id}, {u"name"_s, QJsonObject {{u"zh"_s, u"库"_s}, {u"en"_s, u"Lib"_s}}}, {u"version"_s, u"1.0.0"_s},
                {u"review"_s, u"official"_s}, {u"url"_s, url}, {u"sha256"_s, hash}, {u"size"_s, static_cast<double>(size)}};
        };
        const auto writeList = [&](const QJsonArray& entries) {
            QFile list(offline + u"/index.json"_s);
            return list.open(QIODevice::WriteOnly | QIODevice::Truncate)
                && list.write(QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, entries}}).toJson()) > 0;
        };
        const QString indexPath = gallery::offlineIndexPath(dir.path());
        QCOMPARE(QDir::fromNativeSeparators(indexPath), QDir::fromNativeSeparators(offline + u"/index.json"_s));

        // None there, then one that is no list.
        QString error;
        QVERIFY(!gallery::readOffline(indexPath, &error) && !error.isEmpty());
        QFile bad(indexPath);
        QVERIFY(bad.open(QIODevice::WriteOnly) && bad.write("[]") > 0);
        bad.close();
        QVERIFY(!gallery::readOffline(indexPath, &error));

        // One package there; one named but not there; one on the web (an offline list has none of those).
        QVERIFY(writeList({entry(u"test.one"_s, u"test.one-1.0.0.wsplugin"_s, sha, bytes.size()),
            entry(u"test.gone"_s, u"test.gone-1.0.0.wsplugin"_s, sha, bytes.size()),
            entry(u"test.web"_s, u"https:"_s + u"//example.com/test.web-1.0.0.wsplugin"_s, sha, bytes.size())}));
        const std::optional<gallery::Index> index = gallery::readOffline(indexPath, &error);
        QVERIFY2(index.has_value(), qPrintable(error));
        QCOMPARE(index->items.size(), 1u);
        QCOMPARE(index->skipped, 2);
        const gallery::Item& one = index->items[0];
        QCOMPARE(one.id, u"test.one"_s);
        QCOMPARE(one.url, QDir::toNativeSeparators(present)); // beside the list
        QVERIFY(one.review == gallery::Review::Official && !one.needsReviewConsent());

        // The package: read from its file, checked, installable. A changed one is turned down.
        const gallery::Fetched fetched = gallery::fetchPackage(one, {});
        QCOMPARE(fetched.status, 200);
        QCOMPARE(fetched.body, bytes);
        QVERIFY(gallery::check(one, fetched.body) == gallery::Problem::None);
        const QString saved = gallery::saveTemporary(one, fetched.body, &error);
        QVERIFY2(!saved.isEmpty(), qPrintable(error));
        std::optional<install::Candidate> candidate = install::inspect(saved);
        QVERIFY(candidate && candidate->manifest.has_value());
        QCOMPARE(candidate->manifest->id, u"test.one"_s);
        install::discard(*candidate);
        QVERIFY(QFile::remove(saved));
        QVERIFY(writeList({entry(u"test.one"_s, u"test.one-1.0.0.wsplugin"_s, QString(64, u'0'), bytes.size())}));
        const std::optional<gallery::Index> changed = gallery::readOffline(indexPath, &error);
        QVERIFY(changed.has_value());
        const gallery::Fetched notIt = gallery::fetchPackage(changed->items[0], {}); // a file is read as it is: the install checks it
        QVERIFY(gallery::check(changed->items[0], notIt.body) == gallery::Problem::HashMismatch);

        // Nothing of the list there: no list at all.
        QVERIFY(writeList({entry(u"test.gone"_s, u"test.gone-1.0.0.wsplugin"_s, sha, bytes.size())}));
        QVERIFY(!gallery::readOffline(indexPath, &error));

        // A folder given stands for the program's (WINSHUN_PLUGIN_OFFLINE, for tests and previews).
        qputenv("WINSHUN_PLUGIN_OFFLINE", QFile::encodeName(QDir::toNativeSeparators(dir.path())));
        const auto restore = qScopeGuard([] { qunsetenv("WINSHUN_PLUGIN_OFFLINE"); });
        QCOMPARE(QDir::fromNativeSeparators(gallery::offlineIndexPath(u"C:/elsewhere"_s)),
            QDir::fromNativeSeparators(dir.path() + u"/index.json"_s));
    }

    // ---- the plugin list's signature, updates (IndexSignature.h, Updates.h) -------
    void indexSignatureInterop()
    {
        // Signed in Python (cryptography: ECDSA P-256 / SHA-256, DER turned into r||s).
        const QByteArray message = "{\"schema\":1,\"plugins\":[]}\n";
        const QByteArray key = QByteArray::fromHex(kVectorKey);
        const QByteArray sig = QByteArray::fromBase64(kVectorSignature);
        QCOMPARE(sig.size(), 64);
        QVERIFY(signing::verifyP256(message, sig, key));
        QByteArray changed = message;
        changed[3] = static_cast<char>(changed[3] ^ 1);
        QVERIFY(!signing::verifyP256(changed, sig, key));
        QByteArray badSig = sig;
        badSig[40] = static_cast<char>(badSig[40] ^ 0x80);
        QVERIFY(!signing::verifyP256(message, badSig, key));
        QVERIFY(!signing::verifyP256(message, sig, signing::indexKeys().first().xy)); // another key
        QVERIFY(!signing::verifyP256(message, sig.left(63), key));
        QVERIFY(!signing::verifyP256(message, sig + "x", key));
        QVERIFY(!signing::verifyP256(message, QByteArray(64, '\0'), key));
        QVERIFY(!signing::verifyP256(message, sig, key.left(63)));
        QVERIFY(!signing::verifyP256({}, sig, key));
        // The whole file, as the repository writes it.
        const QList<signing::PublicKey> keys {{u"test-key"_s, key}};
        QVERIFY(signing::verify(message, sigFileOf({{u"test-key"_s, kVectorSignature}}), keys).ok);
        QCOMPARE(signing::verify(message, sigFileOf({{u"test-key"_s, kVectorSignature}}), keys).key, u"test-key"_s);
        QVERIFY(!signing::verify(changed, sigFileOf({{u"test-key"_s, kVectorSignature}}), keys).ok);
        QVERIFY(!signing::verify(message, sigFileOf({{u"test-key"_s, kVectorSignature}}), signing::indexKeys()).ok);
    }

    void indexSignatureFile()
    {
        const QByteArray good = kVectorSignature;
        QString error;
        std::optional<QList<signing::Signature>> list = signing::parseFile(sigFileOf({{u"k-1"_s, good}}), &error);
        QVERIFY2(list.has_value(), qPrintable(error));
        QCOMPARE(list->size(), 1);
        QCOMPARE(list->first().key, u"k-1"_s);
        QCOMPARE(list->first().rs.size(), 64);
        // Another algorithm is passed over, unknown fields are ignored.
        const QByteArray mixed = QByteArray("{\"schema\":1,\"file\":\"index.json\",\"extra\":true,\"signatures\":["
                                             "{\"key\":\"k-0\",\"algorithm\":\"ed25519\",\"signature\":\"AAAA\"},"
                                             "{\"key\":\"k-1\",\"algorithm\":\"ecdsa-p256-sha256\",\"signature\":\"SIG\",\"more\":1}]}");
        list = signing::parseFile(QByteArray(mixed).replace("SIG", good), &error);
        QVERIFY2(list.has_value(), qPrintable(error));
        QCOMPARE(list->size(), 1);
        QCOMPARE(list->first().key, u"k-1"_s);
        // Nothing usable left: no file.
        QVERIFY(!signing::parseFile("{\"schema\":1,\"signatures\":[{\"key\":\"k\",\"algorithm\":\"ed25519\",\"signature\":\"AAAA\"}]}", &error));
        QVERIFY(!signing::parseFile(sigFileOf({{u"k-1"_s, "!!!!not base64!!!!"}}), &error)); // bad Base64
        QVERIFY(!signing::parseFile(sigFileOf({{u"k-1"_s, QByteArray(32, 'A').toBase64()}}), &error)); // 32 bytes
        QVERIFY(!signing::parseFile(sigFileOf({{u"k-1"_s, QByteArray(65, 'A').toBase64()}}), &error)); // 65 bytes
        QVERIFY(!signing::parseFile(sigFileOf({{u"Bad Key"_s, good}}), &error)); // key id
        // One bad entry beside a good one: the good one counts.
        list = signing::parseFile(sigFileOf({{u"k-1"_s, "!!!!"}, {u"k-2"_s, good}}), &error);
        QVERIFY2(list.has_value(), qPrintable(error));
        QCOMPARE(list->size(), 1);
        QCOMPARE(list->first().key, u"k-2"_s);
        // The file itself.
        QVERIFY(!signing::parseFile("not json", &error));
        QVERIFY(!signing::parseFile("[]", &error));
        QVERIFY(!signing::parseFile("{\"schema\":2,\"signatures\":[]}", &error));
        QVERIFY(!signing::parseFile("{\"schema\":1,\"signatures\":[]}", &error));
        QVERIFY(signing::parseFile(sigFileOf({{u"k"_s, good}, {u"k"_s, good}, {u"k"_s, good}, {u"k"_s, good}}), &error)); // four
        QVERIFY(!signing::parseFile(sigFileOf({{u"k"_s, good}, {u"k"_s, good}, {u"k"_s, good}, {u"k"_s, good}, {u"k"_s, good}}), &error)); // more than four
        QVERIFY(!signing::parseFile(sigFileOf({{u"k-1"_s, good}}) + QByteArray(signing::kMaxSignatureBytes, ' '), &error)); // too big
        // Several signatures, one of them by a key we have and that checks.
        const QByteArray message = "{\"schema\":1,\"plugins\":[]}\n";
        const QList<signing::PublicKey> keys {{u"k-2"_s, QByteArray::fromHex(kVectorKey)}};
        const QByteArray other = QByteArray(64, 'Z').toBase64();
        QVERIFY(signing::verify(message, sigFileOf({{u"k-1"_s, other}, {u"k-2"_s, good}}), keys).ok);
        QVERIFY(!signing::verify(message, sigFileOf({{u"k-1"_s, good}}), keys).ok); // a key we do not know
        QVERIFY(!signing::verify(message, sigFileOf({{u"k-2"_s, other}}), keys).ok); // ours, and wrong
        QVERIFY(!signing::verify(message, "garbage", keys).ok);
    }

    void embeddedIndexKeysAreValid()
    {
        const QList<signing::PublicKey>& keys = signing::indexKeys();
        QVERIFY(!keys.isEmpty());
        for (const signing::PublicKey& k : keys) {
            QVERIFY2(!k.id.isEmpty(), "key id");
            QCOMPARE(k.xy.size(), 64);
            QVERIFY2(signing::importable(k.xy), qPrintable(k.id));
        }
        QVERIFY(signing::importable(QByteArray::fromHex(kVectorKey)));
        QVERIFY(!signing::importable(QByteArray(64, '\x01'))); // not a point on the curve
        QVERIFY(!signing::importable(QByteArray(63, '\x01')));
    }

    void galleryReviewClassification()
    {
        QJsonObject entry {{u"id"_s, u"test.native"_s}, {u"version"_s, u"1.0.0"_s}, {u"size"_s, 1},
            {u"url"_s, u"https://example.test/test.wsplugin"_s}, {u"sha256"_s, QString(64, u'a')},
            {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"tool.exe"_s}}}};
        const auto parse = [&] { return gallery::parse(toJson({{u"schema"_s, 1}, {u"plugins"_s, QJsonArray {entry}}}),
            u"https://example.test/index.json"_s, nullptr); };
        QVERIFY(parse()->items.front().needsReviewConsent()); // legacy native entries do not imply a review
        for (const QString& value : {u"official"_s, u"reviewed"_s, u"unreviewed-native"_s}) {
            entry.insert(u"review"_s, value);
            const auto parsed = parse();
            QCOMPARE(parsed->items.size(), 1u);
            QCOMPARE(parsed->items.front().needsReviewConsent(), value == u"unreviewed-native");
        }
        for (const QJsonValue& value : {QJsonValue(u"trusted"_s), QJsonValue(true), QJsonValue(QJsonValue::Null)}) {
            entry.insert(u"review"_s, value);
            QCOMPARE(parse()->items.size(), 0u);
            QCOMPARE(parse()->skipped, 1);
        }
    }

    // The 插件库's kinds, install counts and 排序: what the list gives is read
    // as far as it makes sense, and never costs a plugin its place.
    void galleryKindsCountsAndOrder()
    {
        const auto entry = [](const QString& id, const QJsonObject& more) {
            QJsonObject o {{u"id"_s, id}, {u"version"_s, u"1.0.0"_s}, {u"url"_s, u"https://example.com/a.wsplugin"_s},
                {u"sha256"_s, QString(64, u'a')}, {u"size"_s, 5}};
            for (auto it = more.begin(); it != more.end(); ++it)
                o.insert(it.key(), it.value());
            return o;
        };
        const QByteArray json = toJson(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, QJsonArray {
            entry(u"test.full"_s, {{u"categories"_s, QJsonArray {u"system"_s, u"developer"_s}}, {u"installs"_s, 1021},
                {u"dateAdded"_s, u"2026-10-23T09:12:34Z"_s}, {u"releaseDate"_s, u"2026-11-30T09:29:45Z"_s}}),
            // Unknown and repeated kinds left out; counts that are no count of installs, and dates that are none, too.
            entry(u"test.odd"_s, {{u"categories"_s, QJsonArray {u"games"_s, u"ai"_s, u"ai"_s, 3}}, {u"installs"_s, -4},
                {u"dateAdded"_s, u"yesterday"_s}}),
            entry(u"test.fraction"_s, {{u"categories"_s, u"ai"_s}, {u"installs"_s, 2.5}}),
            entry(u"test.text"_s, {{u"categories"_s, QJsonArray {u"games"_s}}, {u"installs"_s, u"12"_s}}),
            entry(u"test.zero"_s, {{u"installs"_s, 0}}),
        }}});
        QString error;
        const std::optional<gallery::Index> index = gallery::parse(json, u"https://example.com/index.json"_s, &error);
        QVERIFY2(index.has_value(), qPrintable(error));
        QCOMPARE(index->items.size(), 5u);
        QCOMPARE(index->skipped, 0);
        const gallery::Item* full = index->find(u"test.full"_s);
        QCOMPARE(full->categories, QStringList({u"system"_s, u"developer"_s}));
        QCOMPARE(full->installs, 1021);
        QCOMPARE(full->added, QDateTime(QDate(2026, 10, 23), QTime(9, 12, 34), QTimeZone::UTC));
        QCOMPARE(full->released, QDateTime(QDate(2026, 11, 30), QTime(9, 29, 45), QTimeZone::UTC));
        const gallery::Item* odd = index->find(u"test.odd"_s);
        QCOMPARE(odd->categories, QStringList({u"ai"_s}));
        QCOMPARE(odd->installs, -1);
        QVERIFY(!odd->added.isValid());
        QVERIFY(!odd->released.isValid());
        QVERIFY(index->find(u"test.fraction"_s)->categories.isEmpty());
        QCOMPARE(index->find(u"test.fraction"_s)->installs, -1);
        QVERIFY(index->find(u"test.text"_s)->categories.isEmpty());
        QCOMPARE(index->find(u"test.text"_s)->installs, -1);
        QCOMPARE(index->find(u"test.zero"_s)->installs, 0);

        // A kind chosen: those of it; 其他: those of none known; none chosen: all.
        QVERIFY(gallery::inCategory(full->categories, {}));
        QVERIFY(gallery::inCategory(full->categories, u"developer"));
        QVERIFY(!gallery::inCategory(full->categories, u"ai"));
        QVERIFY(!gallery::inCategory(full->categories, gallery::kOtherCategory));
        QVERIFY(gallery::inCategory({}, gallery::kOtherCategory));
        QVERIFY(gallery::inCategory({}, {}));
        QVERIFY(!gallery::inCategory({}, u"ai"));

        for (const gallery::Order order : {gallery::Order::Installs, gallery::Order::Newest, gallery::Order::Updated})
            QCOMPARE(gallery::orderNamed(gallery::nameOf(order)), order);
        QVERIFY(!gallery::orderNamed(u"name"));
        QVERIFY(!gallery::orderNamed({}));

        const QDateTime early(QDate(2026, 10, 1), QTime(0, 0), QTimeZone::UTC);
        const QDateTime late = early.addDays(30);
        const gallery::Rank many {900, early, late};
        const gallery::Rank few {12, late, early};
        const gallery::Rank none {-1, {}, {}};
        const gallery::Rank zero {0, {}, {}};
        using gallery::Order;
        QVERIFY(gallery::before(many, few, Order::Installs));
        QVERIFY(!gallery::before(few, many, Order::Installs));
        QVERIFY(gallery::before(zero, none, Order::Installs)); // counted, even 0, before no count
        QVERIFY(!gallery::before(many, many, Order::Installs)); // alike: neither
        QVERIFY(gallery::before(few, many, Order::Newest));
        QVERIFY(gallery::before(many, few, Order::Updated));
        QVERIFY(gallery::before(few, none, Order::Newest)); // a date before none
        QVERIFY(!gallery::before(none, few, Order::Newest));
        QVERIFY(!gallery::before(none, zero, Order::Updated)); // neither has one
        QVERIFY(!gallery::before(zero, none, Order::Updated));
        // A stable sort by it keeps those alike in the order they had.
        std::vector<std::pair<QString, gallery::Rank>> listed {{u"a"_s, few}, {u"b"_s, none}, {u"c"_s, many}, {u"d"_s, zero}, {u"e"_s, few}};
        std::ranges::stable_sort(listed, [](const auto& x, const auto& y) { return gallery::before(x.second, y.second, Order::Installs); });
        QStringList ids;
        for (const auto& [id, rank] : listed)
            ids.push_back(id);
        QCOMPARE(ids, QStringList({u"c"_s, u"a"_s, u"e"_s, u"d"_s, u"b"_s}));
    }

    void galleryReadsBundled()
    {
        const auto entry = [](const QString& id, const QJsonValue& bundled) {
            QJsonObject o {{u"id"_s, id}, {u"version"_s, u"1.0"_s}, {u"url"_s, u"https://example.com/a.wsplugin"_s},
                {u"sha256"_s, QString(64, u'a')}, {u"size"_s, 5}};
            if (!bundled.isUndefined())
                o.insert(u"bundled"_s, bundled);
            return o;
        };
        const QByteArray json = toJson(QJsonObject {{u"schema"_s, 1},
            {u"plugins"_s, QJsonArray {entry(u"test.t"_s, true), entry(u"test.f"_s, false), entry(u"test.n"_s, QJsonValue(QJsonValue::Undefined))}}});
        QString error;
        const std::optional<gallery::Index> index = gallery::parse(json, u"https://example.com/index.json"_s, &error);
        QVERIFY2(index.has_value(), qPrintable(error));
        QCOMPARE(index->items.size(), 3u);
        QVERIFY(index->find(u"test.t"_s)->bundled);
        QVERIFY(!index->find(u"test.f"_s)->bundled);
        QVERIFY(!index->find(u"test.n"_s)->bundled);
    }

    void updateDecisions()
    {
        namespace up = ws::plugin::updates;
        const QDateTime now(QDate(2026, 11, 2), QTime(12, 0), QTimeZone::UTC);
        // Capture's real case: 1.0.0 -> 1.0.1 adds `processes`.
        const auto manifestOf = [](const QString& version, const QString& permissions) {
            QString error;
            const std::optional<Manifest> m = Manifest::parse(zeroManifest(u"test.up"_s, version, u"\"permissions\":%1,"_s.arg(permissions)), &error);
            return m ? *m : Manifest();
        };
        const Manifest installed = manifestOf(u"1.0.0"_s, u"[\"ui\",\"clipboard:write\"]"_s);
        QCOMPARE(installed.id, u"test.up"_s);
        QCOMPARE(installed.permissions.names(), (QStringList {u"clipboard:write"_s, u"ui"_s}));
        gallery::Item item;
        item.id = u"test.up"_s;
        item.version = u"1.0.1"_s;
        item.permissions = {u"ui"_s, u"clipboard:write"_s};
        up::Installed have;
        have.local.userCopy = true;
        have.local.userVersion = u"1.0.0"_s;
        have.manifest = &installed;
        have.enabled = true;
        have.confirmed = {u"ui"_s, u"clipboard:write"_s};
        up::Policy policy;
        policy.automatic = true;
        policy.trusted = true;
        policy.appVersion = u"0.12.0"_s;
        up::History history;
        const auto action = [&] { return up::decide(item, have, policy, history, now).action; };

        QVERIFY(action() == up::Action::Install); // 11
        // An unreviewed native one was confirmed when it was installed: its
        // updates come as any other's (classified or not).
        item.review = gallery::Review::UnreviewedNative;
        QVERIFY(action() == up::Action::Install);
        item.review = gallery::Review::Unspecified;
        item.program = Program::Exe;
        QVERIFY(action() == up::Action::Install);
        item.program.reset();
        QVERIFY(action() == up::Action::Install);
        have.local.userCopy = false; // 1
        QVERIFY(action() == up::Action::None);
        have.local.userCopy = true;
        item.bundled = true; // 2
        QVERIFY(action() == up::Action::None);
        item.bundled = false;
        have.local.bundled = true;
        QVERIFY(action() == up::Action::None);
        have.local.bundled = false;
        have.manifest = nullptr; // 3
        QVERIFY(action() == up::Action::Ask);
        have.manifest = &installed;
        item.version = u"1.0.0"_s; // 4
        QVERIFY(action() == up::Action::None);
        item.version = u"0.9"_s; // never down
        QVERIFY(action() == up::Action::None);
        item.version = u"1.0.1"_s;
        item.minWinShun = u"9.0"_s; // 5
        QVERIFY(action() == up::Action::NeedsNewerApp);
        item.minWinShun.clear();

        // 6: the real one.
        item.permissions.push_back(u"processes"_s);
        up::Decision d = up::decide(item, have, policy, history, now);
        QVERIFY(d.action == up::Action::Ask);
        QCOMPARE(d.more, (QStringList {u"processes"_s}));
        QVERIFY(d.needsConsent);
        have.enabled = false;
        d = up::decide(item, have, policy, history, now);
        QVERIFY(d.action == up::Action::Ask && !d.needsConsent); // off: only the count
        have.enabled = true;
        have.confirmed.push_back(u"processes"_s); // said yes already (an older version had it)
        d = up::decide(item, have, policy, history, now);
        QVERIFY(d.action == up::Action::Ask && !d.needsConsent);
        have.confirmed = {u"ui"_s, u"clipboard:write"_s};
        item.id = u"winshun.up"_s; // Win顺's own: in, more or not
        d = up::decide(item, have, policy, history, now);
        QVERIFY(d.action == up::Action::Install && !d.needsConsent);
        item.id = u"test.up"_s;
        item.permissions = {u"ui"_s}; // fewer: fine
        QVERIFY(action() == up::Action::Install);
        item.permissions = {u"UI"_s, u"Clipboard:Write"_s}; // the case does not matter
        QVERIFY(action() == up::Action::Install);

        policy.automatic = false; // 7
        QVERIFY(action() == up::Action::Ask);
        policy.automatic = true;
        policy.developerMode = true;
        QVERIFY(action() == up::Action::Ask);
        policy.developerMode = false;
        have.developerCopy = true;
        QVERIFY(action() == up::Action::Ask);
        have.developerCopy = false;
        policy.trusted = false; // 9
        QVERIFY(action() == up::Action::Ask);
        policy.trusted = true;

        history.widened = u"1.0.1"_s; // 10
        QVERIFY(action() == up::Action::Ask);
        history.widened = u"1.0.0"_s; // an older one: no matter
        QVERIFY(action() == up::Action::Install);
        history = {};
        history.failedVersion = u"1.0.1"_s;
        history.failedAt = now.addSecs(-3600);
        QVERIFY(action() == up::Action::Ask);
        history.failedAt = now.addSecs(-25 * 3600); // a day on: once more
        QVERIFY(action() == up::Action::Install);
        history.failedAt = now.addSecs(-3600);
        history.failedVersion = u"1.0.0"_s; // another version failed: no matter
        QVERIFY(action() == up::Action::Install);
    }

    void updateWidening()
    {
        namespace up = ws::plugin::updates;
        const auto manifestOf = [](const QString& permissions, const QString& sandbox = {}, bool runtime = true) {
            QString error;
            QJsonObject m {{u"manifest"_s, 1}, {u"id"_s, u"test.up"_s}, {u"name"_s, u"U"_s}, {u"version"_s, u"1.0.0"_s},
                {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"c"_s}, {u"keyword"_s, u"up"_s}, {u"title"_s, u"U"_s}}}}};
            m.insert(u"permissions"_s, QJsonDocument::fromJson(permissions.toUtf8()).array());
            if (runtime) {
                QJsonObject r {{u"mode"_s, u"once"_s}, {u"program"_s, u"fake.exe"_s}};
                if (!sandbox.isEmpty())
                    r.insert(u"sandbox"_s, sandbox);
                m.insert(u"runtime"_s, r);
            }
            const std::optional<Manifest> parsed = Manifest::parse(toJson(m), &error);
            if (!parsed)
                qWarning() << error;
            return parsed ? *parsed : Manifest();
        };
        const Manifest base = manifestOf(u"[\"ui\",{\"files:read\":[\"C:\\\\a\"]},\"network:listen\"]"_s);
        QCOMPARE(base.id, u"test.up"_s);
        const QStringList said = {u"ui"_s, u"files:read"_s, u"network:listen"_s};
        QVERIFY(up::widening(base, base, said, true).isEmpty());
        QVERIFY(up::widening(base, manifestOf(u"[\"ui\"]"_s), said, true).isEmpty()); // less
        QVERIFY(!up::widening(base, manifestOf(u"[\"ui\",{\"files:read\":[\"C:\\\\a\"]},\"network:listen\",\"processes\"]"_s), said, true).isEmpty()); // a flag more
        QVERIFY(!up::widening(base, manifestOf(u"[\"ui\",{\"files:read\":[\"C:\\\\a\"]},\"network:listen\",\"processes\"]"_s), said, false).isEmpty()); // off or on
        QVERIFY(up::widening(base, manifestOf(u"[\"ui\",{\"files:read\":[\"c:\\\\A\"]},\"network:listen\"]"_s), said, true).isEmpty()); // case of a path
        QVERIFY(!up::widening(base, manifestOf(u"[\"ui\",{\"files:read\":[\"C:\\\\a\",\"D:\\\\b\"]},\"network:listen\"]"_s), said, true).isEmpty()); // a path more
        QVERIFY(!up::widening(base, manifestOf(u"[\"ui\",{\"files:read\":[\"D:\\\\b\"]},\"network:listen\"]"_s), said, true).isEmpty()); // another path
        // Ports: the declaration is a list of strings.
        QString error;
        const std::optional<Manifest> ports1 = Manifest::parse(
            R"({"manifest":1,"id":"test.up","name":"U","version":"1.0.0","runtime":{"mode":"once","program":"fake.exe"},"permissions":[{"network:listen":["TCP 1-2"]}],"commands":[{"id":"c","keyword":"up","title":"U"}]})", &error);
        const std::optional<Manifest> ports2 = Manifest::parse(
            R"({"manifest":1,"id":"test.up","name":"U","version":"1.1.0","runtime":{"mode":"once","program":"fake.exe"},"permissions":[{"network:listen":["TCP 1-2","UDP 3"]}],"commands":[{"id":"c","keyword":"up","title":"U"}]})", &error);
        QVERIFY2(ports1 && ports2, qPrintable(error));
        QVERIFY(up::widening(*ports1, *ports1, {u"network:listen"_s}, true).isEmpty());
        QVERIFY(!up::widening(*ports1, *ports2, {u"network:listen"_s}, true).isEmpty());
        // The sandbox: strict -> normal is loosening, the other way is fine; a program where there was none is more.
        const Manifest strict = manifestOf(u"[]"_s, u"strict"_s);
        const Manifest normal = manifestOf(u"[]"_s, u"normal"_s);
        QVERIFY(!up::widening(strict, normal, {}, true).isEmpty());
        QVERIFY(up::widening(normal, strict, {}, true).isEmpty());
        QVERIFY(up::widening(strict, strict, {}, true).isEmpty());
        QVERIFY(!up::widening(manifestOf(u"[]"_s, {}, false), normal, {}, true).isEmpty());
        QVERIFY(up::widening(normal, manifestOf(u"[]"_s, {}, false), {}, true).isEmpty());
        // review(): the package is what the list named.
        const Manifest next = [&] {
            Manifest m = base;
            m.version = u"1.1.0"_s;
            return m;
        }();
        QVERIFY(up::review(base, next, u"test.up"_s, u"1.1.0"_s, u"0.12.0"_s, said, true).isEmpty());
        QVERIFY(!up::review(base, next, u"test.other"_s, u"1.1.0"_s, u"0.12.0"_s, said, true).isEmpty()); // another plugin
        QVERIFY(!up::review(base, next, u"test.up"_s, u"1.2.0"_s, u"0.12.0"_s, said, true).isEmpty()); // another version
        QVERIFY(!up::review(next, base, u"test.up"_s, u"1.0.0"_s, u"0.12.0"_s, said, true).isEmpty()); // down
        QVERIFY(!up::review(base, base, u"test.up"_s, u"1.0.0"_s, u"0.12.0"_s, said, true).isEmpty()); // the same
        Manifest needsNewer = next;
        needsNewer.minWinShun = u"9.0"_s;
        QVERIFY(!up::review(base, needsNewer, u"test.up"_s, u"1.1.0"_s, u"0.12.0"_s, said, true).isEmpty());
        // On, and the installed version asked for less than the user said yes to, while the new asks for what they did not.
        Manifest wider = next;
        wider.permissions.flags |= static_cast<std::uint32_t>(Permission::Processes);
        QVERIFY(!up::review(base, wider, u"test.up"_s, u"1.1.0"_s, u"0.12.0"_s, said, true).isEmpty());
        // Win顺's own: whatever it asks for (the rest of the check stays).
        Manifest ownBase = base;
        ownBase.id = u"winshun.up"_s;
        Manifest ownWider = wider;
        ownWider.id = u"winshun.up"_s;
        QVERIFY(up::review(ownBase, ownWider, u"winshun.up"_s, u"1.1.0"_s, u"0.12.0"_s, said, true).isEmpty());
        QVERIFY(!up::review(ownBase, ownWider, u"winshun.up"_s, u"1.2.0"_s, u"0.12.0"_s, said, true).isEmpty());
    }

    void developerCopyDetected()
    {
        namespace up = ws::plugin::updates;
        QTemporaryDir dir;
        const QString plain = dir.path() + u"/plain"_s;
        QVERIFY(writeFile(plain + u"/plugin.json"_s, zeroManifest(u"test.dev"_s, u"1.0.0"_s)));
        QVERIFY(!up::developerCopy(plain));
        QVERIFY(writeFile(dir.path() + u"/repo/plugin.json"_s, zeroManifest(u"test.dev"_s, u"1.0.0"_s)));
        QVERIFY(QDir().mkpath(dir.path() + u"/repo/.git"_s));
        QVERIFY(up::developerCopy(dir.path() + u"/repo"_s));
        QVERIFY(writeFile(dir.path() + u"/worktree/.git"_s, "gitdir: elsewhere")); // a worktree: .git is a file
        QVERIFY(up::developerCopy(dir.path() + u"/worktree"_s));
        const QString link = dir.path() + u"/linked"_s;
        QVERIFY2(makeJunction(link, plain), "mklink /J");
        QVERIFY(up::developerCopy(link));
    }

    void placeRefusesLinks()
    {
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/plugins"_s;
        const QString source = dir.path() + u"/devsrc"_s; // the plugin under development
        QVERIFY(writeFile(source + u"/plugin.json"_s, zeroManifest(u"test.link"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(source + u"/code.py"_s, "print(1)"));
        QVERIFY(QDir().mkpath(userDir));
        QVERIFY2(makeJunction(userDir + u"/test.link"_s, source), "mklink /J");
        const QString update = dir.path() + u"/update.wsplugin"_s;
        QVERIFY(writeZip(update, {{u"plugin.json"_s, zeroManifest(u"test.link"_s, u"1.1.0"_s)}}));
        std::optional<install::Candidate> c = install::inspect(update);
        QVERIFY(c.has_value() && c->manifest.has_value());
        QString error;
        QVERIFY(install::place(*c, userDir, &error).isEmpty());
        QVERIFY2(error.contains(u"链接"_s), qPrintable(error));
        install::discard(*c);
        // The link and what it points to are as they were.
        QVERIFY(QFileInfo(userDir + u"/test.link"_s).isJunction());
        QVERIFY(QFileInfo::exists(source + u"/code.py"_s));
        QCOMPARE(versionAt(source), u"1.0.0"_s);
        QVERIFY(QDir(userDir).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).size() == 1); // no half-made folders
    }

    void inspectUnpacksUnder()
    {
        QTemporaryDir dir;
        const QString zip = dir.path() + u"/p.wsplugin"_s;
        QVERIFY(writeZip(zip, {{u"plugin.json"_s, zeroManifest(u"test.under"_s, u"1.0.0"_s)}, {u"a.txt"_s, "a"}}));
        const QString parent = dir.path() + u"/staging/test.under"_s;
        std::optional<install::Candidate> c = install::inspect(zip, parent);
        QVERIFY(c.has_value() && c->manifest.has_value());
        QVERIFY(c->archive);
        QVERIFY(QDir::cleanPath(c->dir).startsWith(QDir::cleanPath(parent) + u'/'));
        QVERIFY(QFileInfo::exists(c->dir + u"/a.txt"_s));
        // A folder unpacked earlier is taken up again.
        const QString kept = c->dir;
        c->archive = false; // keep it past discard
        std::optional<install::Candidate> again = install::adopt(kept);
        QVERIFY(again.has_value() && again->manifest.has_value());
        QVERIFY(again->archive);
        QCOMPARE(again->manifest->version, u"1.0.0"_s);
        install::discard(*again);
        QVERIFY(!QFileInfo::exists(kept));
        QVERIFY(!install::adopt(kept).has_value());
        // One with no manifest: its reason, and it goes.
        QVERIFY(writeFile(parent + u"/junk/readme.txt"_s, "x"));
        again = install::adopt(parent + u"/junk"_s);
        QVERIFY(again.has_value() && !again->manifest.has_value());
        QVERIFY(!QFileInfo::exists(parent + u"/junk"_s));
    }

    void replaceSwapsFolder()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        QVERIFY(writeFile(userDir + u"/test.rep/plugin.json"_s, zeroManifest(u"test.rep"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(userDir + u"/test.rep/old.txt"_s, "o"));
        f.host->catalog().scan();
        const QString zip = f.dir.path() + u"/new.wsplugin"_s;
        QVERIFY(writeZip(zip, {{u"plugin.json"_s, zeroManifest(u"test.rep"_s, u"1.1.0"_s)}, {u"new.txt"_s, "n"}}));
        std::optional<install::Candidate> c = install::inspect(zip);
        QVERIFY(c.has_value() && c->manifest.has_value());
        const QString error = updates::replace(*f.host, *c, userDir);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(QFileInfo::exists(userDir + u"/test.rep/new.txt"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.rep/old.txt"_s));
        QVERIFY(c->dir.isEmpty()); // discarded
        // Nothing to put: its reason.
        install::Candidate none;
        none.error = u"坏的"_s;
        QCOMPARE(updates::replace(*f.host, none, userDir), u"坏的"_s);
    }

    void replaceClearsCrashDisabledAndRestarts()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        Spec bad;
        bad.args = {u"--crash"_s, u"1"_s};
        QVERIFY(!f.install(bad).isEmpty());
        QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return f.restarts.size() == 1; }, 5000));
        QVERIFY(f.host->query(u"fk 2"_s, Scope::All, 2));
        QVERIFY(QTest::qWaitFor([&] { return f.restarts.size() == 2; }, 5000));
        QVERIFY(f.host->query(u"fk 3"_s, Scope::All, 3));
        QVERIFY(QTest::qWaitFor([&] { return !f.disabled.empty(); }, 5000));
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Crashed);

        // Replacing with a fixed version clears crash-disabled state and lets the plugin run again.
        QFile fakeExe(kFake);
        QVERIFY(fakeExe.open(QIODevice::ReadOnly));
        const QByteArray exeBytes = fakeExe.readAll();
        Spec fixed;
        QByteArray fixedManifest = manifestFor(fixed);
        fixedManifest.replace("\"1.0.0\"", "\"1.1.0\"");
        const QString zip = f.dir.path() + u"/fixed.wsplugin"_s;
        QVERIFY(writeZip(zip, {{u"plugin.json"_s, fixedManifest}, {u"fake.exe"_s, exeBytes}}));
        std::optional<install::Candidate> c = install::inspect(zip);
        QVERIFY(c.has_value() && c->manifest.has_value());
        const QString error = updates::replace(*f.host, *c, userDir);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(f.host->state(u"test.fake"_s).status != Host::State::Status::Crashed);
        QCOMPARE(f.host->state(u"test.fake"_s).crashes, 0);
        QVERIFY(f.host->query(u"fk hi"_s, Scope::All, 10));
        QVERIFY(f.waitFinal(10));
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Running);
    }

    void prepareStaged()
    {
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/plugins"_s;
        const QString staging = dir.path() + u"/plugin-updates"_s;
        QSettings state(dir.path() + u"/update.ini"_s, QSettings::IniFormat);
        const QString app = u"0.12.0"_s;
        const auto switches = [](bool on, QStringList said) {
            return [on, said](const QString&) { return std::pair<bool, QStringList>(on, said); };
        };
        const auto installOld = [&](const QString& id, const QString& version) {
            return writeFile(userDir + u'/' + id + u"/plugin.json"_s, zeroManifest(id, version))
                && writeFile(userDir + u'/' + id + u"/old.txt"_s, "o");
        };
        const auto stageNew = [&](const QString& id, const QString& version, const QString& from, const QString& extra = {}) {
            const QString zip = dir.path() + u'/' + id + u'-' + version + u".wsplugin"_s;
            if (!writeZip(zip, {{u"plugin.json"_s, zeroManifest(id, version, extra)}, {u"new.txt"_s, "n"}}))
                return false;
            std::optional<install::Candidate> c = install::inspect(zip, staging + u'/' + id);
            if (!c || !c->manifest)
                return false;
            return updates::stage(*c, from, state).isEmpty() && c->dir.isEmpty();
        };

        // Applied.
        QVERIFY(installOld(u"test.a"_s, u"1.0.0"_s));
        QVERIFY(stageNew(u"test.a"_s, u"1.1.0"_s, u"1.0.0"_s));
        QCOMPARE(state.value(u"PluginUpdates/Staged/test.a"_s).toString(), u"1.1.0"_s);
        QCOMPARE(state.value(u"PluginUpdates/StagedFrom/test.a"_s).toString(), u"1.0.0"_s);
        QVERIFY(QFileInfo::exists(state.value(u"PluginUpdates/StagedDir/test.a"_s).toString() + u"/new.txt"_s));
        // A second stage of the same plugin takes the first one's place.
        const QString firstDir = state.value(u"PluginUpdates/StagedDir/test.a"_s).toString();
        QVERIFY(stageNew(u"test.a"_s, u"1.2.0"_s, u"1.0.0"_s));
        QVERIFY(!QFileInfo::exists(firstDir));
        // Not applied: the installed version is not the one it was made for.
        QVERIFY(installOld(u"test.b"_s, u"1.5.0"_s));
        QVERIFY(stageNew(u"test.b"_s, u"1.6.0"_s, u"1.4.0"_s));
        // Not applied: it asks for more than the installed one (not on, so nothing said yes).
        QVERIFY(installOld(u"test.c"_s, u"1.0.0"_s));
        QVERIFY(stageNew(u"test.c"_s, u"1.1.0"_s, u"1.0.0"_s, u"\"permissions\":[\"processes\"],"_s));
        // Not applied: it was uninstalled; and needs a newer Win顺.
        QVERIFY(stageNew(u"test.gone"_s, u"1.1.0"_s, u"1.0.0"_s));
        QVERIFY(installOld(u"test.d"_s, u"1.0.0"_s));
        QVERIFY(stageNew(u"test.d"_s, u"1.1.0"_s, u"1.0.0"_s, u"\"minWinShun\":\"9.0\","_s));
        // Something nothing records.
        QVERIFY(writeFile(staging + u"/test.stray/WinShun-plugin-deadbeef/plugin.json"_s, "{}"));
        QVERIFY(writeFile(staging + u"/test.a/loose.txt"_s, "x"));

        const QList<updates::Applied> applied = updates::prepare(staging, userDir, state, app, switches(false, {}));
        QCOMPARE(applied.size(), 5);
        QHash<QString, updates::Applied> byId;
        for (const updates::Applied& a : applied)
            byId.insert(a.id, a);
        QVERIFY2(!byId[u"test.a"_s].dropped && byId[u"test.a"_s].error.isEmpty(), qPrintable(byId[u"test.a"_s].error));
        QCOMPARE(byId[u"test.a"_s].version, u"1.2.0"_s);
        QVERIFY(QFileInfo::exists(userDir + u"/test.a/new.txt"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.a/old.txt"_s));
        QCOMPARE(versionAt(userDir + u"/test.a"_s), u"1.2.0"_s);
        QCOMPARE(state.value(u"PluginUpdates/Updated/test.a"_s).toString(), u"1.2.0"_s);
        QCOMPARE(state.value(u"PluginUpdates/UpdatedFrom/test.a"_s).toString(), u"1.0.0"_s);
        QVERIFY(!state.contains(u"PluginUpdates/Staged/test.a"_s));
        for (const QString id : {u"test.b"_s, u"test.c"_s, u"test.gone"_s, u"test.d"_s}) {
            QVERIFY2(byId[id].dropped, qPrintable(id));
            QVERIFY(!state.contains(u"PluginUpdates/Staged/"_s + id));
        }
        QVERIFY(QFileInfo::exists(userDir + u"/test.b/old.txt"_s)); // untouched
        QVERIFY(QFileInfo::exists(userDir + u"/test.c/old.txt"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.gone"_s));
        // Nothing is left in the staging folder.
        QVERIFY(QDir(staging).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());

        // On: a plain update is applied, one that asks for more is dropped.
        QVERIFY(stageNew(u"test.c"_s, u"1.1.0"_s, u"1.0.0"_s, u"\"permissions\":[\"processes\"],"_s));
        QCOMPARE(updates::prepare(staging, userDir, state, app, switches(true, {})).first().dropped, true);
        QVERIFY(installOld(u"test.e"_s, u"1.0.0"_s));
        QVERIFY(stageNew(u"test.e"_s, u"1.1.0"_s, u"1.0.0"_s));
        QCOMPARE(updates::prepare(staging, userDir, state, app, switches(true, {})).first().dropped, false);
        QCOMPARE(versionAt(userDir + u"/test.e"_s), u"1.1.0"_s);

        // Locked: kept once, dropped the second time.
        QVERIFY(installOld(u"test.lock"_s, u"1.0.0"_s));
        QVERIFY(stageNew(u"test.lock"_s, u"1.1.0"_s, u"1.0.0"_s));
        const HANDLE held = ::CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(userDir + u"/test.lock/old.txt"_s).utf16()),
            GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(held != INVALID_HANDLE_VALUE);
        QList<updates::Applied> locked = updates::prepare(staging, userDir, state, app, switches(false, {}));
        QCOMPARE(locked.size(), 1);
        QVERIFY(!locked[0].dropped && !locked[0].error.isEmpty());
        QCOMPARE(state.value(u"PluginUpdates/Staged/test.lock"_s).toString(), u"1.1.0"_s);
        QCOMPARE(versionAt(userDir + u"/test.lock"_s), u"1.0.0"_s); // as it was
        QVERIFY(QDir(userDir).entryList({u".winshun-update-*"_s}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
        locked = updates::prepare(staging, userDir, state, app, switches(false, {}));
        QVERIFY(locked[0].dropped);
        QVERIFY(!state.contains(u"PluginUpdates/Staged/test.lock"_s));
        QVERIFY(QDir(staging).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        // Once released, a new stage goes in.
        ::CloseHandle(held);
        QVERIFY(stageNew(u"test.lock"_s, u"1.1.0"_s, u"1.0.0"_s));
        QVERIFY(!updates::prepare(staging, userDir, state, app, switches(false, {})).first().dropped);
        QCOMPARE(versionAt(userDir + u"/test.lock"_s), u"1.1.0"_s);
    }

    void prepareRepairsInterruptedSwap()
    {
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/plugins"_s;
        QSettings state(dir.path() + u"/update.ini"_s, QSettings::IniFormat);
        const auto prepare = [&] { updates::prepare(dir.path() + u"/plugin-updates"_s, userDir, state, u"0.12.0"_s, [](const QString&) { return std::pair<bool, QStringList>(); }); };
        // The old version was put aside and the new one never came: it goes back.
        QVERIFY(writeFile(userDir + u"/.winshun-update-AbCdEf/plugin/plugin.json"_s, zeroManifest(u"test.cut"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(userDir + u"/.winshun-update-AbCdEf/plugin/old.txt"_s, "o"));
        prepare();
        QVERIFY(QFileInfo::exists(userDir + u"/test.cut/old.txt"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/.winshun-update-AbCdEf"_s));
        // Half of the new one is there: it goes, the old one comes back.
        QVERIFY(writeFile(userDir + u"/.winshun-update-GhIjKl/plugin/plugin.json"_s, zeroManifest(u"test.half"_s, u"1.0.0"_s)));
        QVERIFY(writeFile(userDir + u"/test.half/partial.txt"_s, "p"));
        prepare();
        QVERIFY(QFileInfo::exists(userDir + u"/test.half/plugin.json"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.half/partial.txt"_s));
        // The new one is whole: the aside copy is only a leftover.
        QVERIFY(writeFile(userDir + u"/test.done/plugin.json"_s, zeroManifest(u"test.done"_s, u"1.1.0"_s)));
        QVERIFY(writeFile(userDir + u"/.winshun-update-MnOpQr/plugin/plugin.json"_s, zeroManifest(u"test.done"_s, u"1.0.0"_s)));
        prepare();
        QCOMPARE(versionAt(userDir + u"/test.done"_s), u"1.1.0"_s);
        QVERIFY(!QFileInfo::exists(userDir + u"/.winshun-update-MnOpQr"_s));
        // A link aside is not touched.
        const QString src = dir.path() + u"/devsrc"_s;
        QVERIFY(writeFile(src + u"/plugin.json"_s, zeroManifest(u"test.dev"_s, u"1.0.0"_s)));
        QVERIFY(QDir().mkpath(userDir + u"/.winshun-update-StUvWx"_s));
        QVERIFY2(makeJunction(userDir + u"/.winshun-update-StUvWx/plugin"_s, src), "mklink /J");
        prepare();
        QVERIFY(QFileInfo::exists(src + u"/plugin.json"_s));
        QVERIFY(!QFileInfo::exists(userDir + u"/test.dev"_s));
    }

    void fetchSignedFallsBackToOrigin()
    {
        namespace up = ws::plugin::updates;
        const QString source = u"https://github.com/LingCore/WinShun-plugins/releases/download/index/index.json"_s;
        const QByteArray good = "{\"schema\":1,\"plugins\":[]}\n";
        const QByteArray other = "{\"schema\":1,\"plugins\":[],\"generated\":\"2026-01-01T00:00:00Z\"}\n";
        const QByteArray sigFile = sigFileOf({{u"test-key"_s, kVectorSignature}});
        const QList<signing::PublicKey> keys {{u"test-key"_s, QByteArray::fromHex(kVectorKey)}};

        struct Web {
            QByteArray mirrorList, mirrorSig, originList, originSig;
            int mirrorCalls = 0, originCalls = 0;
            gallery::Fetcher fetcher()
            {
                return [this](const QString& url, qint64, const gallery::Progress&) {
                    const bool origin = url.startsWith(u"https://github.com/"_s);
                    (origin ? originCalls : mirrorCalls)++;
                    const bool sig = url.endsWith(u".sig"_s);
                    const QByteArray& body = origin ? (sig ? originSig : originList) : (sig ? mirrorSig : mirrorList);
                    return body.isEmpty() ? gallery::Fetched {404, {}, 0} : gallery::Fetched {200, body, 0};
                };
            }
        };
        // Mirrors agree with the signature: the origin is not asked.
        Web web {good, sigFile, {}, {}};
        up::SignedList got = up::fetchSigned(source, web.fetcher(), keys);
        QVERIFY2(got.trusted, qPrintable(got.why));
        QCOMPARE(got.key, u"test-key"_s);
        QCOMPARE(got.list.body, good);
        QCOMPARE(web.originCalls, 0);
        // A mirror's list is not the one that was signed; the origin has the pair.
        web = Web {other, sigFile, good, sigFile};
        got = up::fetchSigned(source, web.fetcher(), keys);
        QVERIFY2(got.trusted, qPrintable(got.why));
        QCOMPARE(got.list.body, good); // the origin's
        QVERIFY(web.originCalls >= 2);
        // The origin has just answered (PluginUpdates asked it for the list's tag): it first, no relay asked.
        web = Web {other, sigFile, good, sigFile};
        got = up::fetchSigned(source, web.fetcher(), keys, true);
        QVERIFY2(got.trusted, qPrintable(got.why));
        QCOMPARE(got.list.body, good);
        QCOMPARE(web.mirrorCalls, 0);
        // Nothing checks anywhere: not trusted, the list still comes (for the hints).
        web = Web {other, sigFile, other, sigFile};
        got = up::fetchSigned(source, web.fetcher(), keys);
        QVERIFY(!got.trusted);
        QVERIFY(!got.why.isEmpty());
        QCOMPARE(got.list.body, other);
        // No signature file at all.
        web = Web {good, {}, good, {}};
        got = up::fetchSigned(source, web.fetcher(), keys);
        QVERIFY(!got.trusted);
        QCOMPARE(got.list.body, good);
        // The list itself is not to be had.
        web = Web {};
        got = up::fetchSigned(source, web.fetcher(), keys);
        QVERIFY(!got.trusted);
        QVERIFY(got.list.body.isEmpty());
        // A signature by a key we do not have.
        web = Web {good, sigFile, good, sigFile};
        got = up::fetchSigned(source, web.fetcher(), {});
        QVERIFY(!got.trusted);

        // A local file: with no .sig it is trusted (development); with one, it must check.
        QTemporaryDir dir;
        const QString path = dir.path() + u"/index.json"_s;
        QVERIFY(writeFile(path, good));
        got = up::fetchSigned(path, {}, keys);
        QVERIFY(got.trusted);
        QCOMPARE(got.key, u"local"_s);
        QCOMPARE(got.list.body, good);
        QVERIFY(writeFile(path + u".sig"_s, sigFile));
        got = up::fetchSigned(path, {}, keys);
        QVERIFY2(got.trusted, qPrintable(got.why));
        QCOMPARE(got.key, u"test-key"_s);
        QVERIFY(writeFile(path, other)); // not what was signed
        got = up::fetchSigned(path, {}, keys);
        QVERIFY(!got.trusted);
        QVERIFY(writeFile(path + u".sig"_s, "not a signature file"));
        got = up::fetchSigned(path, {}, keys);
        QVERIFY(!got.trusted);
        QVERIFY(!got.list.body.isEmpty());
        got = up::fetchSigned(dir.path() + u"/missing.json"_s, {}, keys);
        QVERIFY(!got.trusted && got.list.body.isEmpty());
    }

    // A mirror returned a mismatched pair and GitHub is unreachable: the
    // coherent copy on CNB still verifies without a second wasted timeout on
    // the origin's .sig.
    void fetchSignedFallsBackToCnbPair()
    {
        namespace up = ws::plugin::updates;
        const QString source(gallery::kIndexUrl);
        const QByteArray good = "{\"schema\":1,\"plugins\":[]}\n";
        const QByteArray other = "{\"schema\":1,\"plugins\":[],\"generated\":\"2026-01-01T00:00:00Z\"}\n";
        const QByteArray sigFile = sigFileOf({{u"test-key"_s, kVectorSignature}});
        const QList<signing::PublicKey> keys {{u"test-key"_s, QByteArray::fromHex(kVectorKey)}};

        int originCalls = 0;
        int cnbCalls = 0;
        const gallery::Fetcher web = [&](const QString& url, qint64, const gallery::Progress&) {
            const bool sig = url.endsWith(u".sig"_s);
            if (url.startsWith(u"https://github.com/"_s)) {
                ++originCalls;
                return gallery::Fetched {0, {}, 12002}; // timeout
            }
            if (url.startsWith(u"https://cnb.cool/"_s)) {
                ++cnbCalls;
                return gallery::Fetched {200, sig ? sigFile : good, 0};
            }
            return gallery::Fetched {200, sig ? sigFile : other, 0}; // stale mirror cache
        };
        const up::SignedList got = up::fetchSigned(source, web, keys);
        QVERIFY2(got.trusted, qPrintable(got.why));
        QCOMPARE(got.key, u"test-key"_s);
        QCOMPARE(got.list.body, good);
        QCOMPARE(originCalls, 1); // list failed on origin: .sig not asked there too
        QCOMPARE(cnbCalls, 2); // matched list + .sig from CNB
    }

    // When mirrors and GitHub all time out, each unreachable host is only
    // queried once (for index.json) and never a second time for index.json.sig
    // before falling through to CNB.
    void fetchSignedSkipsDeadHostsForSignature()
    {
        namespace up = ws::plugin::updates;
        const QString source(gallery::kIndexUrl);
        const QByteArray good = "{\"schema\":1,\"plugins\":[]}\n";
        const QByteArray sigFile = sigFileOf({{u"test-key"_s, kVectorSignature}});
        const QList<signing::PublicKey> keys {{u"test-key"_s, QByteArray::fromHex(kVectorKey)}};

        QHash<QString, int> callsByHost;
        int sigCallsOnDeadHosts = 0;
        const gallery::Fetcher web = [&](const QString& url, qint64, const gallery::Progress&) {
            const QString host = QUrl(url).host();
            callsByHost[host]++;
            if (url.startsWith(u"https://cnb.cool/"_s))
                return gallery::Fetched {200, url.endsWith(u".sig"_s) ? sigFile : good, 0};
            if (url.endsWith(u".sig"_s))
                ++sigCallsOnDeadHosts;
            return gallery::Fetched {0, {}, 12002};
        };
        const up::SignedList got = up::fetchSigned(source, web, keys);
        QVERIFY2(got.trusted, qPrintable(got.why));
        QCOMPARE(got.list.body, good);
        QCOMPARE(sigCallsOnDeadHosts, 0);
        QCOMPARE(callsByHost.value(u"github.com"_s), 1);
        QCOMPARE(callsByHost.value(u"cnb.cool"_s), 2);
    }

    void uninstallRemovesEverything()
    {
        Fixture f;
        const QString userDir = f.dir.path() + u"/plugins"_s;
        const QString dataRoot = f.dir.path() + u"/data"_s;
        const SecretsCleanup cleanup {u"test.gone"_s};
        QVERIFY(writeFile(userDir + u"/test.gone/plugin.json"_s, zeroManifest(u"test.gone"_s, u"1"_s)));
        QVERIFY(writeFile(dataRoot + u"/test.gone.data/cache.bin"_s, "c"));
        QVERIFY(secrets::write(u"test.gone"_s, u"token"_s, u"s3cret"_s));
        QCOMPARE(secrets::keysOf(u"test.gone"_s), QStringList {u"token"_s});
        // The plugin alone: its data stays.
        QVERIFY2(install::remove(userDir, dataRoot, u"test.gone"_s, false).isEmpty(), "remove");
        QVERIFY(!QFileInfo::exists(userDir + u"/test.gone"_s));
        QVERIFY(QFileInfo::exists(dataRoot + u"/test.gone.data/cache.bin"_s));
        // With its data, and the secrets as the settings page removes them.
        QVERIFY(install::remove(userDir, dataRoot, u"test.gone"_s, true).isEmpty());
        QVERIFY(!QFileInfo::exists(dataRoot + u"/test.gone.data"_s));
        QCOMPARE(secrets::removeAll(u"test.gone"_s), 1);
        QVERIFY(secrets::keysOf(u"test.gone"_s).isEmpty());
        QVERIFY(!secrets::read(u"test.gone"_s, u"token"_s).has_value());
        QVERIFY(!install::remove(userDir, dataRoot, u"../x"_s, true).isEmpty()); // never outside the folder
    }

    // winshun/settings/update (GitHub #332): what a plugin may set of its own settings.
    void settingsAPluginMaySetItself()
    {
        QString error;
        const std::optional<Manifest> m = Manifest::parse(R"({"manifest":1,"id":"test.sets","name":"S","version":"1",
            "settings":[{"key":"apiKey","type":"password","title":"Key"},{"key":"wrap","type":"bool","title":"W","default":false},
                {"key":"speed","type":"number","title":"N"},{"key":"note","type":"text","title":"T"},
                {"key":"mode","type":"choice","title":"M","options":[{"value":"fast","title":"Fast"},"slow"]},
                {"key":"dir","type":"folder","title":"D"},{"key":"key","type":"hotkey","title":"H"}],
            "commands":[{"id":"c","keyword":"sc","run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        using Pairs = QList<std::pair<QString, QString>>;
        // Each of its kind, in the manifest's order; 0 and false are values like any other.
        QCOMPARE(secrets::acceptedUpdate(*m, {{u"speed"_s, 3000}, {u"wrap"_s, true}, {u"note"_s, u"你好"_s}, {u"mode"_s, u"slow"_s}}),
            (Pairs {{u"wrap"_s, u"true"_s}, {u"speed"_s, u"3000"_s}, {u"note"_s, u"你好"_s}, {u"mode"_s, u"slow"_s}}));
        QCOMPARE(secrets::acceptedUpdate(*m, {{u"speed"_s, 0}, {u"wrap"_s, false}, {u"mode"_s, u"fast"_s}, {u"note"_s, QString()}}),
            (Pairs {{u"wrap"_s, u"false"_s}, {u"speed"_s, u"0"_s}, {u"note"_s, QString()}, {u"mode"_s, u"fast"_s}}));
        QCOMPARE(secrets::acceptedUpdate(*m, {{u"speed"_s, 0.25}}), (Pairs {{u"speed"_s, u"0.25"_s}}));
        // Not this way: a password, a folder, a hotkey, a setting it never declared.
        QVERIFY(secrets::acceptedUpdate(*m, {{u"apiKey"_s, u"sk"_s}, {u"dir"_s, u"C:/"_s}, {u"key"_s, u"Ctrl+1"_s}, {u"other"_s, 1}}).isEmpty());
        // Not of the setting's kind, not one of the options, too long.
        QVERIFY(secrets::acceptedUpdate(*m, {{u"speed"_s, u"3000"_s}, {u"wrap"_s, 1}, {u"note"_s, 5}, {u"mode"_s, u"faster"_s}, {u"mode"_s, 2}}).isEmpty());
        QVERIFY(secrets::acceptedUpdate(*m, {{u"note"_s, QString(secrets::kSettingTextMost + 1, u'x')}}).isEmpty());
        QCOMPARE(secrets::acceptedUpdate(*m, {{u"note"_s, QString(secrets::kSettingTextMost, u'x')}}).size(), 1);
        QVERIFY(secrets::acceptedUpdate(*m, {}).isEmpty());
    }

    // GitHub #359: a number's range, step and unit; both ends make a slider.
    void numberRanges()
    {
        QString error;
        const std::optional<Manifest> m = rangesManifest(&error);
        QVERIFY2(m.has_value(), qPrintable(error));
        const auto setting = [&](const QString& key) { return *std::ranges::find(m->settings, key, &Setting::key); };
        const Setting pause = setting(u"pause"_s);
        QVERIFY(pause.slider() && pause.bounded());
        QCOMPARE(*pause.min, 100.0);
        QCOMPARE(*pause.max, 2000.0);
        QCOMPARE(*pause.step, 50.0);
        QCOMPARE(pause.unit.pick(u"zh"_s), u"ms"_s);
        QCOMPARE(pause.decimals(), 0);
        QCOMPARE(pause.defaultValue.toDouble(), 400.0);
        // Both ends without a default or a step: min, and steps of 1.
        const Setting ratio = setting(u"ratio"_s);
        QVERIFY(ratio.slider());
        QCOMPARE(ratio.decimals(), 1);
        QCOMPARE(ratio.defaultValue.toDouble(), 0.0);
        QCOMPARE(ratio.unit.pick(u"en"_s), u"x"_s);
        const Setting count = setting(u"count"_s);
        QCOMPARE(*count.step, 1.0);
        QCOMPARE(count.defaultValue.toDouble(), 4.0); // a default is fitted as any value is
        // One end, or a step alone: no slider, still kept to them; no default made up.
        const Setting floor = setting(u"floor"_s);
        QVERIFY(!floor.slider() && floor.bounded() && !floor.step);
        QVERIFY(floor.defaultValue.isUndefined());
        QVERIFY(!setting(u"grid"_s).slider() && setting(u"grid"_s).bounded());
        QCOMPARE(setting(u"edge"_s).defaultValue.toDouble(), 95.0); // as near to 95 as to 99: the step
        // Without them, as before: the default as written, nothing fitted.
        const Setting plain = setting(u"plain"_s);
        QVERIFY(!plain.bounded() && !plain.slider());
        QCOMPARE(plain.defaultValue.toString(), u"20"_s);
        QVERIFY(!setting(u"note"_s).bounded()); // only a number has them

        // Into the range, onto a step from min, rounded to the step's digits.
        QCOMPARE(pause.fit(1234), 1250.0);
        QCOMPARE(pause.fit(99999), 2000.0);
        QCOMPARE(pause.fit(-5), 100.0);
        QCOMPARE(pause.fit(124.9), 100.0);
        QCOMPARE(pause.fit(125), 150.0);
        QCOMPARE(ratio.numberText(0.33), u"0.3"_s);
        QCOMPARE(ratio.numberText(0.7), u"0.7"_s); // not 0.7000000000000001
        QCOMPARE(ratio.numberText(0.30000000000000004), u"0.3"_s);
        QCOMPARE(count.numberText(3.6), u"4"_s);
        QCOMPARE(floor.fit(-3), 1.0);
        QCOMPARE(floor.numberText(2.5), u"2.5"_s); // no step: not rounded
        QCOMPARE(floor.numberText(1e6), u"1000000"_s);
        const Setting grid = setting(u"grid"_s);
        QCOMPARE(grid.fit(12), 10.0); // from 0 without a min
        QCOMPARE(grid.fit(13), 15.0);
        QCOMPARE(grid.fit(-12), -10.0);
        QCOMPARE(grid.numberText(-0.4), u"0"_s); // never "-0"
        // max is a value too, though the last step to it is shorter.
        const Setting edge = setting(u"edge"_s);
        QCOMPARE(edge.fit(99), 99.0);
        QCOMPARE(edge.fit(98), 99.0);
        QCOMPARE(edge.fit(96), 95.0);
        QCOMPARE(edge.fit(1000), 99.0);
        QCOMPARE(edge.fit(5), 5.0);
    }

    void numberRangeErrors_data()
    {
        QTest::addColumn<QString>("fields");
        QTest::addColumn<QString>("expect");
        QTest::newRow("min not a number") << uR"("min":"1")"_s << u"settings[0].min 要是数字"_s;
        QTest::newRow("max not a number") << uR"("max":true)"_s << u"settings[0].max 要是数字"_s;
        QTest::newRow("min = max") << uR"("min":10,"max":10)"_s << u"settings[0].min 要小于 max"_s;
        QTest::newRow("min > max") << uR"("min":10,"max":5)"_s << u"settings[0].min 要小于 max"_s;
        QTest::newRow("step 0") << uR"("step":0)"_s << u"settings[0].step 要大于 0"_s;
        QTest::newRow("step < 0") << uR"("min":0,"max":10,"step":-1)"_s << u"settings[0].step 要大于 0"_s;
        QTest::newRow("step past the range") << uR"("min":0,"max":10,"step":20)"_s << u"settings[0].step 不能大于 max − min"_s;
        QTest::newRow("a range under 1, no step") << uR"("min":0,"max":0.5)"_s << u"不写 step 时是 1"_s;
        QTest::newRow("default not a number") << uR"("min":0,"max":10,"default":"5")"_s << u"settings[0].default 要是数字"_s;
        QTest::newRow("unit not text") << uR"("unit":5)"_s << u"settings[0].unit"_s;
    }
    void numberRangeErrors()
    {
        QFETCH(QString, fields);
        QFETCH(QString, expect);
        const QString json = uR"({"manifest":1,"id":"a.b","name":"X","version":"1","settings":[{"key":"n","type":"number","title":"N",%1}],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})"_s
                                 .arg(fields);
        QString error;
        QVERIFY(!Manifest::parse(json.toUtf8(), &error));
        QVERIFY2(error.contains(expect), qPrintable(error));
    }

    // A text of several lines (0.41.0): a text's alone, true or false.
    void multilineText_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("fields");
        QTest::addColumn<bool>("multiline");
        QTest::addColumn<QString>("error");
        QTest::newRow("text") << u"text"_s << uR"("multiline":true)"_s << true << QString();
        QTest::newRow("text, false") << u"text"_s << uR"("multiline":false)"_s << false << QString();
        QTest::newRow("not written") << u"text"_s << QString() << false << QString();
        QTest::newRow("false on a number") << u"number"_s << uR"("multiline":false)"_s << false << QString();
        QTest::newRow("not a bool") << u"text"_s << uR"("multiline":1)"_s << false << u"settings[0].multiline 要是 true 或 false"_s;
        QTest::newRow("on a password") << u"password"_s << uR"("multiline":true)"_s << false << u"settings[0].multiline 只用于 text"_s;
    }
    void multilineText()
    {
        QFETCH(QString, type);
        QFETCH(QString, fields);
        QFETCH(bool, multiline);
        QFETCH(QString, error);
        const QString json = uR"({"manifest":1,"id":"a.b","name":"X","version":"1","settings":[{"key":"t","type":"%1","title":"T"%2}],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})"_s
                                 .arg(type, fields.isEmpty() ? QString() : u","_s + fields);
        QString failed;
        const std::optional<Manifest> m = Manifest::parse(json.toUtf8(), &failed);
        if (!error.isEmpty()) {
            QVERIFY(!m);
            QVERIFY2(failed.contains(error), qPrintable(failed));
            return;
        }
        QVERIFY2(m, qPrintable(failed));
        QCOMPARE(m->settings.front().multiline, multiline);
    }

    // A file's kinds for the picker (0.49.0): lower case, without the dot.
    void fileExtensions_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("fields");
        QTest::addColumn<QStringList>("extensions");
        QTest::addColumn<QString>("error");
        QTest::newRow("gguf") << u"file"_s << uR"("extensions":["gguf"])"_s << QStringList {u"gguf"_s} << QString();
        QTest::newRow("dots and case") << u"file"_s << uR"("extensions":[".GGUF","onnx"])"_s << QStringList {u"gguf"_s, u"onnx"_s} << QString();
        QTest::newRow("not written") << u"file"_s << QString() << QStringList() << QString();
        QTest::newRow("on a folder") << u"folder"_s << uR"("extensions":["gguf"])"_s << QStringList() << u"settings[0].extensions 只用于 file"_s;
        QTest::newRow("a pattern") << u"file"_s << uR"("extensions":["*.gguf"])"_s << QStringList()
                                   << u"settings[0].extensions 里要是扩展名"_s;
        QTest::newRow("empty") << u"file"_s << uR"("extensions":["."])"_s << QStringList() << u"settings[0].extensions 里要是扩展名"_s;
    }
    void fileExtensions()
    {
        QFETCH(QString, type);
        QFETCH(QString, fields);
        QFETCH(QStringList, extensions);
        QFETCH(QString, error);
        const QString json = uR"({"manifest":1,"id":"a.b","name":"X","version":"1","settings":[{"key":"t","type":"%1","title":"T"%2}],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})"_s
                                 .arg(type, fields.isEmpty() ? QString() : u","_s + fields);
        QString failed;
        const std::optional<Manifest> m = Manifest::parse(json.toUtf8(), &failed);
        if (!error.isEmpty()) {
            QVERIFY(!m);
            QVERIFY2(failed.contains(error), qPrintable(failed));
            return;
        }
        QVERIFY2(m, qPrintable(failed));
        QCOMPARE(m->settings.front().extensions, extensions);
    }

    // A setting only the plugin's own window edits (0.41.0): "hidden", for the
    // four types whose value the plugin may send; false is always fine.
    void hiddenSetting_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("fields");
        QTest::addColumn<bool>("hidden");
        QTest::addColumn<QString>("error");
        const QString options = uR"(,"options":["a","b"])"_s;
        QTest::newRow("text") << u"text"_s << uR"("hidden":true)"_s << true << QString();
        QTest::newRow("number") << u"number"_s << uR"("hidden":true)"_s << true << QString();
        QTest::newRow("bool") << u"bool"_s << uR"("hidden":true)"_s << true << QString();
        QTest::newRow("choice") << u"choice"_s << uR"("hidden":true)"_s + options << true << QString();
        QTest::newRow("text, false") << u"text"_s << uR"("hidden":false)"_s << false << QString();
        QTest::newRow("not written") << u"text"_s << QString() << false << QString();
        QTest::newRow("false on a password") << u"password"_s << uR"("hidden":false)"_s << false << QString();
        QTest::newRow("not a bool") << u"text"_s << uR"("hidden":1)"_s << false << u"settings[0].hidden 要是 true 或 false"_s;
        QTest::newRow("a string") << u"text"_s << uR"("hidden":"true")"_s << false << u"settings[0].hidden 要是 true 或 false"_s;
        QTest::newRow("on a password") << u"password"_s << uR"("hidden":true)"_s << false << u"settings[0].hidden 只用于 text、number、bool、choice"_s;
        QTest::newRow("on a folder") << u"folder"_s << uR"("hidden":true)"_s << false << u"settings[0].hidden 只用于 text、number、bool、choice"_s;
        QTest::newRow("on a file") << u"file"_s << uR"("hidden":true)"_s << false << u"settings[0].hidden 只用于 text、number、bool、choice"_s;
        QTest::newRow("on a hotkey") << u"hotkey"_s << uR"("hidden":true)"_s << false << u"settings[0].hidden 只用于 text、number、bool、choice"_s;
    }
    void hiddenSetting()
    {
        QFETCH(QString, type);
        QFETCH(QString, fields);
        QFETCH(bool, hidden);
        QFETCH(QString, error);
        const QString json = uR"({"manifest":1,"id":"a.b","name":"X","version":"1","settings":[{"key":"t","type":"%1","title":"T"%2}],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})"_s
                                 .arg(type, fields.isEmpty() ? QString() : u","_s + fields);
        QString failed;
        const std::optional<Manifest> m = Manifest::parse(json.toUtf8(), &failed);
        if (!error.isEmpty()) {
            QVERIFY(!m);
            QVERIFY2(failed.contains(error), qPrintable(failed));
            return;
        }
        QVERIFY2(m, qPrintable(failed));
        QCOMPARE(m->settings.front().hidden, hidden);
    }

    // A row for some values of a choice (showWhen, 0.53.0): it names another
    // setting, a choice, and values among its options.
    void showWhenSetting_data()
    {
        QTest::addColumn<QString>("when");
        QTest::addColumn<QString>("error");
        QTest::newRow("one value") << uR"({"provider":["deepl"]})"_s << QString();
        QTest::newRow("two values") << uR"({"provider":["deepl","microsoft"]})"_s << QString();
        QTest::newRow("a string") << uR"({"provider":"deepl"})"_s << QString();
        QTest::newRow("not an object") << uR"(["deepl"])"_s << u"settings[1].showWhen 要是对象"_s;
        QTest::newRow("two settings") << uR"({"provider":["deepl"],"other":["x"]})"_s << u"settings[1].showWhen 要是对象"_s;
        QTest::newRow("no values") << uR"({"provider":[]})"_s << u"settings[1].showWhen.provider 至少写一个值"_s;
        QTest::newRow("no such setting") << uR"({"service":["deepl"]})"_s << u"settings[1].showWhen.service 要指向另一个 choice 设置项"_s;
        QTest::newRow("not a choice") << uR"({"note":["deepl"]})"_s << u"settings[1].showWhen.note 要指向另一个 choice 设置项"_s;
        QTest::newRow("itself") << uR"({"key":["deepl"]})"_s << u"settings[1].showWhen.key 要指向另一个 choice 设置项"_s;
        QTest::newRow("no such option") << uR"({"provider":["deepl","google"]})"_s << u"settings[1].showWhen.provider 里的 google 不是它的选项"_s;
    }
    void showWhenSetting()
    {
        QFETCH(QString, when);
        QFETCH(QString, error);
        const QString json = uR"({"manifest":1,"id":"a.b","name":"X","version":"1","settings":[
            {"key":"provider","type":"choice","title":"S","default":"none","options":["none",{"value":"deepl","title":"DeepL"},"microsoft"]},
            {"key":"key","type":"choice","title":"K","options":["deepl"],"showWhen":%1},
            {"key":"note","type":"text","title":"N"}],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})"_s.arg(when);
        QString failed;
        const std::optional<Manifest> m = Manifest::parse(json.toUtf8(), &failed);
        if (!error.isEmpty()) {
            QVERIFY(!m);
            QVERIFY2(failed.contains(error), qPrintable(failed));
            return;
        }
        QVERIFY2(m, qPrintable(failed));
        const Setting& key = m->settings[1];
        QCOMPARE(key.showWhenKey, u"provider"_s);
        QVERIFY(key.shownWith(QJsonObject {{u"provider"_s, u"deepl"_s}}));
        QVERIFY(!key.shownWith(QJsonObject {{u"provider"_s, u"none"_s}}));
        QVERIFY(!key.shownWith(QJsonObject {})); // nothing chosen: not one of its values
        QVERIFY(m->settings[2].shownWith(QJsonObject {})); // no showWhen: always
    }

    // Hidden is about the card alone: the value is kept, told to the plugin
    // and changed by the plugin (winshun/settings/update) as any other.
    void hiddenSettingIsKeptToldAndUpdated()
    {
        const SecretsCleanup cleanup {u"test.hidden"_s};
        QString error;
        const std::optional<Manifest> m = Manifest::parse(R"({"manifest":1,"id":"test.hidden","name":"H","version":"1",
            "settings":[{"key":"layout","type":"text","hidden":true,"title":"L","default":"{}"},
                {"key":"note","type":"text","title":"N"}, {"key":"on","type":"bool","hidden":true,"title":"O","default":false}],
            "commands":[{"id":"c","keyword":"hd","run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QVERIFY(m->settings[0].hidden && !m->settings[1].hidden && m->settings[2].hidden);
        using Pairs = QList<std::pair<QString, QString>>;
        const QString layout = uR"({"gestures":[{"path":"RDL","action":"power"}],"note":"你好"})"_s;
        // The plugin sends it: taken by the same rules as a shown one (a text, a bool).
        QCOMPARE(secrets::acceptedUpdate(*m, {{u"layout"_s, layout}, {u"on"_s, true}}), (Pairs {{u"layout"_s, layout}, {u"on"_s, u"true"_s}}));
        QVERIFY(secrets::acceptedUpdate(*m, {{u"layout"_s, 5}, {u"on"_s, u"yes"_s}}).isEmpty()); // not of its kind
        // A hidden text holds a plugin's own data, longer than one typed on the card.
        QCOMPARE(secrets::acceptedUpdate(*m, {{u"layout"_s, QString(secrets::kHiddenTextMost, u'x')}}).size(), 1);
        QVERIFY(secrets::acceptedUpdate(*m, {{u"layout"_s, QString(secrets::kHiddenTextMost + 1, u'x')}}).isEmpty());
        QVERIFY(secrets::acceptedUpdate(*m, {{u"note"_s, QString(secrets::kSettingTextMost + 1, u'x')}}).isEmpty());
        // Kept in the INI's lines, and read back as the plugin is told it.
        Pairs ini;
        QVERIFY(secrets::store(u"test.hidden"_s, *m, u"layout"_s, layout, ini));
        QVERIFY(!secrets::store(u"test.hidden"_s, *m, u"layout"_s, layout, ini)); // the same: nothing changed
        QVERIFY(secrets::store(u"test.hidden"_s, *m, u"on"_s, u"true"_s, ini));
        QCOMPARE(ini, (Pairs {{u"layout"_s, layout}, {u"on"_s, u"true"_s}}));
        const QJsonObject told = secrets::settingsOf(u"test.hidden"_s, *m, ini);
        QCOMPARE(told.value(u"layout"_s).toString(), layout);
        QCOMPARE(told.value(u"on"_s).toBool(), true);
        // And the plugin's process gets it, with the declared default before it is set.
        Fixture f;
        Spec spec;
        spec.id = u"test.hidden"_s;
        spec.keywords = {u"hd"_s};
        spec.settings = QJsonArray {QJsonObject {{u"key"_s, u"layout"_s}, {u"type"_s, u"text"_s}, {u"hidden"_s, true}, {u"title"_s, u"L"_s}, {u"default"_s, u"{}"_s}}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"hd x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(1)->items[0].data.toObject().value(u"settings"_s).toObject().value(u"layout"_s).toString(), u"{}"_s);
        f.host->setPluginSettings(u"test.hidden"_s, told);
        QVERIFY(f.host->query(u"hd y"_s, Scope::All, 2));
        QVERIFY2(f.waitFinal(2), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(2)->items[0].data.toObject().value(u"settings"_s).toObject().value(u"layout"_s).toString(), layout);
        f.host->shutdown();
    }

    // Kept to the range whoever sets it: the card, the plugin, the file.
    void rangedSettingsAreKeptInRange()
    {
        QString error;
        const std::optional<Manifest> m = rangesManifest(&error);
        QVERIFY2(m.has_value(), qPrintable(error));
        using Pairs = QList<std::pair<QString, QString>>;
        const QString id = u"test.ranges"_s;
        Pairs ini;
        QVERIFY(secrets::store(id, *m, u"pause"_s, u"1234"_s, ini));
        QCOMPARE(ini, (Pairs {{u"pause"_s, u"1250"_s}}));
        QVERIFY(!secrets::store(id, *m, u"pause"_s, u"1260"_s, ini)); // the same step: nothing changed
        QVERIFY(secrets::store(id, *m, u"pause"_s, u" 99999 "_s, ini));
        QVERIFY(secrets::store(id, *m, u"ratio"_s, u"0.30000000000000004"_s, ini));
        QVERIFY(secrets::store(id, *m, u"floor"_s, u"-7"_s, ini));
        QCOMPARE(ini, (Pairs {{u"pause"_s, u"2000"_s}, {u"ratio"_s, u"0.3"_s}, {u"floor"_s, u"1"_s}}));
        // No number: the line goes, its default stands.
        QVERIFY(secrets::store(id, *m, u"pause"_s, u"abc"_s, ini));
        QVERIFY(!secrets::store(id, *m, u"pause"_s, QString(), ini));
        QCOMPARE(ini, (Pairs {{u"ratio"_s, u"0.3"_s}, {u"floor"_s, u"1"_s}}));
        // A number without them: as typed, as before.
        QVERIFY(secrets::store(id, *m, u"plain"_s, u"abc"_s, ini));
        QCOMPARE(ini.last(), (std::pair {u"plain"_s, u"abc"_s}));
        // What the plugin sends (winshun/settings/update): taken, then fitted.
        const Pairs sent = secrets::acceptedUpdate(*m, {{u"pause"_s, 3333}, {u"ratio"_s, 0.27}, {u"count"_s, u"7"_s}});
        QCOMPARE(sent.size(), 2); // a number as text is no number
        for (const auto& [key, text] : sent)
            secrets::store(id, *m, key, text, ini);
        QCOMPARE(ini, (Pairs {{u"ratio"_s, u"0.3"_s}, {u"floor"_s, u"1"_s}, {u"plain"_s, u"abc"_s}, {u"pause"_s, u"2000"_s}}));
        // Read back, whatever the file says: kept before the range came, or typed into it.
        const QJsonObject told = secrets::settingsOf(id, *m,
            {{u"pause"_s, u"99999"_s}, {u"ratio"_s, u"0.34"_s}, {u"count"_s, u"abc"_s}, {u"floor"_s, u"0"_s}, {u"plain"_s, u"12.5"_s},
                {u"grid"_s, u"12"_s}});
        QCOMPARE(told.value(u"pause"_s).toDouble(), 2000.0);
        QCOMPARE(told.value(u"ratio"_s).toDouble(), 0.3);
        QVERIFY(!told.contains(u"count"_s)); // no number: the default (3.6 fitted to 4) is the host's to add
        QCOMPARE(told.value(u"floor"_s).toDouble(), 1.0);
        QCOMPARE(told.value(u"plain"_s).toDouble(), 12.5);
        QCOMPARE(told.value(u"grid"_s).toDouble(), 10.0);
    }

    void secretsStayOutOfTheIni()
    {
        const SecretsCleanup cleanup {u"test.secret"_s};
        QString error;
        const std::optional<Manifest> m = Manifest::parse(R"({"manifest":1,"id":"test.secret","name":"S","version":"1",
            "settings":[{"key":"apiKey","type":"password","title":"Key"},{"key":"showAll","type":"bool","title":"All","default":false},{"key":"limit","type":"number","title":"N"}],
            "commands":[{"id":"c","keyword":"sc","run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QList<std::pair<QString, QString>> ini {{u"apiKey"_s, u"leaked"_s}}; // a line a hand put there before: dropped
        // A password: into the Credential Manager, never into the INI lines.
        QVERIFY(secrets::store(u"test.secret"_s, *m, u"apiKey"_s, u"sk-123 密钥"_s, ini));
        QVERIFY(ini.isEmpty());
        QCOMPARE(secrets::read(u"test.secret"_s, u"apiKey"_s).value_or(QString()), u"sk-123 密钥"_s);
        QCOMPARE(secrets::keysOf(u"test.secret"_s), QStringList {u"apiKey"_s});
        // The others: INI text, typed by the manifest when the plugin reads them.
        QVERIFY(secrets::store(u"test.secret"_s, *m, u"showAll"_s, u"true"_s, ini));
        QVERIFY(secrets::store(u"test.secret"_s, *m, u"limit"_s, u"20"_s, ini));
        QVERIFY(!secrets::store(u"test.secret"_s, *m, u"limit"_s, u"20"_s, ini)); // unchanged
        QCOMPARE(ini.size(), 2);
        const QJsonObject settings = secrets::settingsOf(u"test.secret"_s, *m, ini);
        QCOMPARE(settings.value(u"apiKey"_s).toString(), u"sk-123 密钥"_s);
        QCOMPARE(settings.value(u"showAll"_s).toBool(), true);
        QCOMPARE(settings.value(u"limit"_s).toDouble(), 20.0);
        // The host tells the plugin, but never the log or the trace.
        Fixture f;
        Spec spec;
        spec.id = u"test.secret"_s;
        spec.keywords = {u"sc"_s};
        spec.args = {u"--chatty"_s};
        spec.settings = QJsonArray {QJsonObject {{u"key"_s, u"apiKey"_s}, {u"type"_s, u"password"_s}, {u"title"_s, u"Key"_s}}};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->setDeveloperMode(true);
        QStringList traces;
        QObject::connect(f.host.get(), &Host::traced, [&](const QString&, const QString&, const QString& summary, const QString& detail, int) {
            traces.push_back(summary + u'\n' + detail);
        });
        f.host->setPluginSettings(u"test.secret"_s, settings);
        QVERIFY(f.host->query(u"sc x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QVERIFY(!traces.isEmpty());
        for (const QString& t : traces)
            QVERIFY2(!t.contains(u"sk-123"_s), qPrintable(t));
        QVERIFY(std::any_of(traces.cbegin(), traces.cend(), [](const QString& t) { return t.contains(u"initialize"_s) && t.contains(u"••••"_s); }));
        for (const QString& line : f.logs)
            QVERIFY2(!line.contains(u"sk-123"_s), qPrintable(line));
        // Removing an empty value removes the secret.
        QVERIFY(!secrets::store(u"test.secret"_s, *m, u"apiKey"_s, QString(), ini));
        QVERIFY(!secrets::read(u"test.secret"_s, u"apiKey"_s).has_value());
        QVERIFY(install::unconfirmed(*m, {}).isEmpty()); // asks for no permission
        f.host->shutdown();
    }

    void unconfirmedPermissions()
    {
        QString error;
        const std::optional<Manifest> m = Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","permissions":["processes","network"],"commands":[{"id":"c","run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QCOMPARE(install::unconfirmed(*m, {}), (QStringList {u"processes"_s, u"network"_s}));
        QCOMPARE(install::unconfirmed(*m, {u"processes"_s}), QStringList {u"network"_s});
        QVERIFY(install::unconfirmed(*m, {u"network"_s, u"PROCESSES"_s}).isEmpty());
    }

    // A newer version asking for more permissions than the user said yes to
    // (Catalog::setConfirmed): still switched on, but not enabled() -- out of
    // the keywords, the result menu and the host -- until they say yes to the
    // new ones too. The bundled ones are trusted; the same or fewer change
    // nothing.
    void consentForNewPermissions()
    {
        using Confirmed = QHash<QString, QStringList>;
        const QString none = u"none"_s; // Confirmed= of a version asking for nothing (kConfirmedNone)
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/user"_s;
        const QString bundledDir = dir.path() + u"/bundled"_s;
        // A zero-code command "c" with a keyword and a `files` trigger.
        const auto manifestOf = [](const QString& id, const QString& version, const QString& keyword, const QStringList& permissions) {
            const QJsonObject command {{u"id"_s, u"c"_s}, {u"keyword"_s, keyword}, {u"run"_s, QJsonObject {{u"folder"_s, u"C:\\"_s}}},
                {u"triggers"_s, QJsonArray {QJsonObject {{u"files"_s, QJsonObject {{u"kind"_s, u"any"_s}}}}}}};
            QJsonObject m {{u"manifest"_s, 1}, {u"id"_s, id}, {u"name"_s, u"Ask"_s}, {u"version"_s, version}, {u"commands"_s, QJsonArray {command}}};
            if (!permissions.isEmpty())
                m.insert(u"permissions"_s, QJsonArray::fromStringList(permissions));
            return toJson(m);
        };
        QVERIFY(writeFile(userDir + u"/test.ask/plugin.json"_s, manifestOf(u"test.ask"_s, u"1.0.0"_s, u"ak"_s, {})));
        QVERIFY(writeFile(bundledDir + u"/test.came/plugin.json"_s, manifestOf(u"test.came"_s, u"1.0.0"_s, u"cm"_s, {u"processes"_s})));
        QVERIFY(writeFile(userDir + u"/test.free/plugin.json"_s, manifestOf(u"test.free"_s, u"1.0.0"_s, u"fr"_s, {u"network"_s})));
        Catalog catalog(userDir, bundledDir);
        catalog.scan();
        QCOMPARE(catalog.entries().size(), 3u);
        for (const plugin::Entry& e : catalog.entries())
            QVERIFY2(e.usable(), qPrintable(e.error));
        catalog.setEnabled(QSet<QString> {u"test.ask"_s, u"test.came"_s, u"test.free"_s});
        const auto fileIds = [&] {
            QStringList out;
            for (const Catalog::FileCommand& c : catalog.fileCommands({u"C:\\x.txt"_s}, {false}))
                out.push_back(c.entry->id);
            return out;
        };
        // Before the settings say anything (tests, wsbench, the preview): nothing waits.
        QVERIFY(catalog.enabled(u"test.free"_s));
        QCOMPARE(catalog.match(u"fr x"_s).size(), 1u);
        int changes = 0;
        QObject::connect(&catalog, &Catalog::changed, [&] { ++changes; });
        catalog.setConfirmed(Confirmed {{u"test.ask"_s, QStringList {none}}, {u"test.came"_s, QStringList {none}}});
        QCOMPARE(changes, 1);
        // Said yes to what it asks for: on as before, by its keyword and on the menu.
        QVERIFY(catalog.enabled(u"test.ask"_s));
        QVERIFY(catalog.awaitingConsent(u"test.ask"_s).isEmpty());
        QCOMPARE(catalog.match(u"ak x"_s).size(), 1u);
        // Bundled: it comes with Win顺 and is trusted as it comes.
        QVERIFY(catalog.enabled(u"test.came"_s));
        QVERIFY(catalog.awaitingConsent(u"test.came"_s).isEmpty());
        // Turned on by a hand, never said yes to: it waits.
        QVERIFY(catalog.switchedOn(u"test.free"_s));
        QVERIFY(!catalog.enabled(u"test.free"_s));
        QCOMPARE(catalog.awaitingConsent(u"test.free"_s), QStringList {u"network"_s});
        QVERIFY(catalog.match(u"fr x"_s).empty());
        QCOMPARE(fileIds(), (QStringList {u"test.ask"_s, u"test.came"_s}));
        // The same again: nothing changes.
        catalog.setConfirmed(Confirmed {{u"test.ask"_s, QStringList {none}}, {u"test.came"_s, QStringList {none}}});
        QCOMPARE(changes, 1);

        // A newer version asking for more: it waits, out of the index and the menu.
        QVERIFY(writeFile(userDir + u"/test.ask/plugin.json"_s, manifestOf(u"test.ask"_s, u"2.0.0"_s, u"ak"_s, {u"processes"_s, u"network"_s})));
        catalog.scan();
        QVERIFY(catalog.switchedOn(u"test.ask"_s));
        QVERIFY(!catalog.enabled(u"test.ask"_s));
        QCOMPARE(catalog.awaitingConsent(u"test.ask"_s), (QStringList {u"processes"_s, u"network"_s}));
        QVERIFY(catalog.match(u"ak x"_s).empty());
        QVERIFY(catalog.hints(u"ak"_s).empty());
        QVERIFY(catalog.keywordsOf(u"test.ask"_s, u"c"_s).isEmpty());
        QCOMPARE(fileIds(), QStringList {u"test.came"_s});
        QVERIFY(catalog.enabled(u"test.came"_s)); // the others go on
        // Yes to one of them: it waits for the other.
        QVERIFY(catalog.setConfirmed(Confirmed {{u"test.ask"_s, QStringList {u"processes"_s}}, {u"test.came"_s, QStringList {none}}}).isEmpty());
        QCOMPARE(catalog.awaitingConsent(u"test.ask"_s), QStringList {u"network"_s});
        QVERIFY(!catalog.enabled(u"test.ask"_s));
        // Yes to both (as a hand may write them): on again.
        const int before = changes;
        // It says who stopped waiting: the app clears such a plugin's crash state.
        QCOMPARE(catalog.setConfirmed(Confirmed {{u"test.ask"_s, QStringList {u"network"_s, u"PROCESSES"_s}}, {u"test.came"_s, QStringList {none}}}),
            QStringList {u"test.ask"_s});
        QCOMPARE(changes, before + 1);
        QVERIFY(catalog.enabled(u"test.ask"_s));
        QCOMPARE(catalog.match(u"ak x"_s).size(), 1u);
        QCOMPARE(fileIds(), (QStringList {u"test.ask"_s, u"test.came"_s}));
        // Fewer: nothing to ask.
        QVERIFY(writeFile(userDir + u"/test.ask/plugin.json"_s, manifestOf(u"test.ask"_s, u"3.0.0"_s, u"ak"_s, {u"network"_s})));
        catalog.scan();
        QVERIFY(catalog.enabled(u"test.ask"_s));
        QCOMPARE(catalog.match(u"ak x"_s).size(), 1u);
        // Off: nothing waits (turning it on asks first, on the settings page).
        catalog.setEnabled(u"test.free"_s, false);
        QVERIFY(catalog.awaitingConsent(u"test.free"_s).isEmpty());
        QVERIFY(!catalog.enabled(u"test.free"_s));
        // The user's own copy over a bundled one is theirs: it asks like any other.
        QVERIFY(writeFile(userDir + u"/test.came/plugin.json"_s, manifestOf(u"test.came"_s, u"1.0.1"_s, u"cm"_s, {u"processes"_s})));
        catalog.scan();
        QVERIFY(catalog.find(u"test.came"_s)->source == plugin::Entry::Source::User);
        QCOMPARE(catalog.awaitingConsent(u"test.came"_s), QStringList {u"processes"_s});
        QVERIFY(!catalog.enabled(u"test.came"_s));

        // Through the host: the resident process ends, and the plugin answers
        // no query, runs no action, no AI call, until the user says yes; then
        // it starts again.
        bool called = false; // before the host: a reply it kept would outlive them otherwise
        bool calledOk = true;
        QString calledError;
        Fixture f;
        Spec spec; // test.fake, fk, asking for nothing
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        Catalog& hosted = f.host->catalog();
        hosted.setConfirmed(Confirmed {{spec.id, QStringList {none}}});
        QVERIFY(f.host->query(u"fk one"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.startedPids.size(), 1u);
        Spec newer = spec;
        newer.permissions = {u"notifications"_s};
        QVERIFY(writeFile(folder + u"/plugin.json"_s, manifestFor(newer)));
        hosted.scan();
        QCOMPARE(hosted.awaitingConsent(spec.id), QStringList {u"notifications"_s});
        QVERIFY(processGone(f.startedPids[0], 5000));
        QCOMPARE(f.host->state(spec.id).status, Host::State::Status::Off);
        QVERIFY(!f.host->query(u"fk two"_s, Scope::All, 2));
        f.host->callCommand(spec.id, u"main"_s, u"x"_s, 5, [&](bool ok, const Items&, const QString& error) {
            called = true;
            calledOk = ok;
            calledError = error;
        });
        QVERIFY(called); // at once
        QVERIFY(!calledOk);
        QVERIFY2(calledError.contains(u"权限"_s), qPrintable(calledError));
        f.host->action(7, spec.id, u"main"_s, QString(), QJsonObject {}, u"x"_s);
        QVERIFY(QTest::qWaitFor([&] { return !f.actions.empty(); }, 3000));
        QVERIFY(!f.actions[0].ok);
        QVERIFY2(f.actions[0].error.contains(u"权限"_s), qPrintable(f.actions[0].error));
        QCOMPARE(f.startedPids.size(), 1u); // nothing started it again
        QCOMPARE(hosted.setConfirmed(Confirmed {{spec.id, QStringList {u"notifications"_s}}}), QStringList {spec.id});
        QVERIFY(hosted.enabled(spec.id));
        QVERIFY(f.host->query(u"fk three"_s, Scope::All, 3));
        QVERIFY2(f.waitFinal(3), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(3)->items[0].title, u"serve: three"_s);
        QCOMPARE(f.startedPids.size(), 2u);
        f.host->shutdown();
    }

    // The plugins' tools stand on their own (plugin::Tools): with the AI
    // switch off -- no McpServer, no AI policy -- search_files answers.
    void toolsWithoutMcp()
    {
        Fixture f;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(f.dir.path() + u"/index"_s, options);
        mcp::Services services;
        services.index = &service;
        services.version = u"0.0-test"_s;
        Tools tools(std::move(services), nullptr, nullptr);
        mcp::Policy aiPolicy; // what the AI page would say: everything off
        aiPolicy.allowOpen = false;
        aiPolicy.allowClipboard = false;
        aiPolicy.excludedPaths = {u"C:\\hidden"_s};
        tools.setPolicy(aiPolicy);
        QCOMPARE(tools.host().known(u"search_files"_s), mcp::ToolHost::Known::Yes);
        QCOMPARE(tools.host().known(u"open_item"_s), mcp::ToolHost::Known::Off); // no shell here (wsbench's case), not the AI's switch; the app gives it one
        QVERIFY(tools.host().policy().excludedPaths.isEmpty()); // the plugins run as the user: nothing hidden
        f.host->setToolBridge(tools.bridge());
        Spec allowed;
        allowed.id = u"test.tools"_s;
        allowed.keywords = {u"tl"_s};
        allowed.args = {u"--tool"_s, u"search_files"_s};
        allowed.permissions = {u"winshun:search"_s};
        QVERIFY(!f.install(allowed).isEmpty());
        QVERIFY(f.host->query(u"tl x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(f.finalFor(1)->items[0].subtitle.startsWith(u"tool ok "_s), qPrintable(f.finalFor(1)->items[0].subtitle));
        // Still by the manifest's permissions.
        Spec denied;
        denied.id = u"test.toolsno"_s;
        denied.keywords = {u"tn"_s};
        denied.args = {u"--tool"_s, u"search_files"_s};
        QVERIFY(!f.install(denied).isEmpty());
        QVERIFY(f.host->query(u"tn x"_s, Scope::All, 2));
        QVERIFY2(f.waitFinal(2), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(2)->items[0].subtitle, u"tool error %1"_s.arg(kPermissionDenied));
        f.host->shutdown();
    }

    void developerModeReload()
    {
        Fixture f;
        Spec spec;
        spec.id = u"test.dev"_s;
        spec.keywords = {u"dv"_s};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->catalog().setWatching(true);
        f.host->setDeveloperMode(true);
        QStringList reloaded;
        QObject::connect(f.host.get(), &Host::reloaded, [&](const QString& id) { reloaded.push_back(id); });
        QVERIFY(f.host->query(u"dv x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        const quint32 pid = f.host->state(u"test.dev"_s).pid;
        QVERIFY(pid != 0);
        // A script changes: the process is restarted, and the host says so.
        QVERIFY(writeFile(f.dir.path() + u"/plugins/test.dev/main.ps1"_s, "# edited"));
        QVERIFY(QTest::qWaitFor([&] { return !reloaded.isEmpty(); }, 5000));
        QCOMPARE(reloaded, QStringList {u"test.dev"_s});
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.dev"_s).pid != 0 && f.host->state(u"test.dev"_s).pid != pid; }, 8000));
        QVERIFY(processGone(pid, 2000));
        QVERIFY(f.host->query(u"dv y"_s, Scope::All, 2));
        QVERIFY2(f.waitFinal(2), qPrintable(f.logs.join(u'\n')));
        // Off: a change is nobody's business.
        f.host->setDeveloperMode(false);
        QVERIFY(writeFile(f.dir.path() + u"/plugins/test.dev/main.ps1"_s, "# edited again"));
        QTest::qWait(800);
        QCOMPARE(reloaded.size(), 1);
        // reload(): the process comes back with the same id, the catalog reads again.
        const quint32 before = f.host->state(u"test.dev"_s).pid;
        f.host->reload(u"test.dev"_s);
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.dev"_s).pid != 0 && f.host->state(u"test.dev"_s).pid != before; }, 8000));
        // stop(): gone until asked for.
        f.host->stop(u"test.dev"_s);
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.dev"_s).status == Host::State::Status::Ready; }, 5000));
        QCOMPARE(f.host->state(u"test.dev"_s).pid, 0u);
        f.host->shutdown();
    }

    // ---- the protocol, through the runner ------------------------------------
    void protocolQuery()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--chatty"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk 你好 world"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        const Result* r = f.finalFor(1);
        QCOMPARE(r->plugin, u"test.fake"_s);
        QCOMPARE(r->command, u"main"_s);
        QCOMPARE(r->items.size(), 1);
        QCOMPARE(r->items[0].title, u"serve: 你好 world"_s);
        QCOMPARE(r->items[0].subtitle, u"main/keyword"_s);
        QCOMPARE(r->items[0].score, 80);
        QVERIFY(r->replace);
        QCOMPARE(f.finished, std::vector<std::uint64_t> {1});
        QCOMPARE(f.notices, QStringList {u"hello from fake 你好"_s});
        QCOMPARE(f.progressTexts, QStringList {u"working 正在查"_s});
        QVERIFY(f.logs.join(u'\n').contains(u"[info] query 你好 world"_s));
        QCOMPARE(f.startedPids.size(), 1u);
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Running);
        QCOMPARE(f.host->state(u"test.fake"_s).pid, f.startedPids[0]);
        QVERIFY(f.host->runnerReady());
        QCOMPARE(f.host->tokenSource(), elevated() ? Runner::TokenSource::Explorer : Runner::TokenSource::Plain);
        // A second query reuses the process.
        QVERIFY(f.host->query(u"fk again"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QCOMPARE(f.finalFor(2)->items[0].title, u"serve: again"_s);
        QCOMPARE(f.startedPids.size(), 1u);
        // Settings reach it.
        f.host->setPluginSettings(u"test.fake"_s, {{u"showSystem"_s, true}});
        QVERIFY(f.host->query(u"fk s"_s, Scope::All, 3));
        QVERIFY(f.waitFinal(3));
        QCOMPARE(f.finalFor(3)->items[0].data.toObject().value(u"settings"_s).toObject().value(u"showSystem"_s).toBool(), true);
        // An action.
        f.host->action(7, u"test.fake"_s, u"main"_s, u"kill"_s, f.finalFor(3)->items[0], u"s"_s);
        QVERIFY(QTest::qWaitFor([&] { return !f.actions.empty(); }, 5000));
        QVERIFY(f.actions[0].ok);
        QCOMPARE(f.actions[0].effects.size(), 2);
        QCOMPARE(f.actions[0].effects[0].kind, Effect::Kind::Notify);
        QCOMPARE(f.actions[0].effects[0].text, u"did kill on serve: s"_s);
        QCOMPARE(f.actions[0].effects[1].kind, Effect::Kind::Hide);
        // Shutdown: the process and the runner go.
        const quint32 pid = f.startedPids[0];
        const quint32 runnerPid = static_cast<quint32>(f.host->runnerFacts().value(u"pid"_s).toDouble());
        QVERIFY(runnerPid != 0);
        f.host->shutdown();
        QVERIFY(processGone(pid, 3000));
        QVERIFY(processGone(runnerPid, 3000));
    }

    void protocolPartial()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--partial"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk p"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QCOMPARE(f.results.size(), 3u);
        QVERIFY(f.results[0].partial);
        QVERIFY(!f.results[0].replace);
        QCOMPARE(f.results[0].items[0].title, u"partial 0: p"_s);
        QVERIFY(f.results[1].partial);
        QCOMPARE(f.results[1].items[0].title, u"partial 1: p"_s);
        QVERIFY(!f.results[2].partial);
        QCOMPARE(f.results[2].items[0].title, u"serve: p"_s);
    }

    void protocolError()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--error"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk e"_s, Scope::All, 1));
        QVERIFY(f.waitFailure(1));
        QCOMPARE(f.failureOf(1), u"cannot do that 做不到"_s);
        QVERIFY(f.results.empty());
    }

    void protocolToolCall()
    {
        // Win顺's tools behind the bridge: a real ToolHost on an empty index.
        Fixture f;
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(f.dir.path() + u"/index"_s, options);
        SearchEngine engine(&service);
        mcp::Services services;
        services.index = &service;
        services.engine = &engine;
        services.version = u"0.0-test"_s;
        mcp::ToolHost toolHost(std::move(services));
        toolHost.setPolicy({});
        f.host->setToolBridge(toolBridge(&toolHost));

        // No permission: refused with kPermissionDenied.
        Spec denied;
        denied.id = u"test.denied"_s;
        denied.keywords = {u"dn"_s};
        denied.args = {u"--tool"_s, u"search_files"_s};
        QVERIFY(!f.install(denied).isEmpty());
        QVERIFY(f.host->query(u"dn x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(1)->items[0].subtitle, u"tool error %1"_s.arg(kPermissionDenied));
        // With it: the tool answers.
        Spec allowed;
        allowed.id = u"test.allowed"_s;
        allowed.keywords = {u"al"_s};
        allowed.args = {u"--tool"_s, u"search_files"_s};
        allowed.permissions = {u"winshun:search"_s};
        QVERIFY(!f.install(allowed).isEmpty());
        QVERIFY(f.host->query(u"al x"_s, Scope::All, 2));
        QVERIFY2(f.waitFinal(2), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(f.finalFor(2)->items[0].subtitle.startsWith(u"tool ok "_s), qPrintable(f.finalFor(2)->items[0].subtitle));
        QVERIFY(f.finalFor(2)->items[0].subtitle.contains(u"\"items\":[]"_s));
        // index_status needs no permission; a tool its switch keeps off is refused.
        Spec status;
        status.id = u"test.status"_s;
        status.keywords = {u"st"_s};
        status.args = {u"--tool"_s, u"index_status"_s};
        QVERIFY(!f.install(status).isEmpty());
        QVERIFY(f.host->query(u"st x"_s, Scope::All, 3));
        QVERIFY(f.waitFinal(3));
        QVERIFY2(f.finalFor(3)->items[0].subtitle.startsWith(u"tool ok "_s), qPrintable(f.finalFor(3)->items[0].subtitle));
        Spec off;
        off.id = u"test.off"_s;
        off.keywords = {u"of"_s};
        off.args = {u"--tool"_s, u"open_item"_s};
        off.permissions = {u"winshun:open"_s};
        QVERIFY(!f.install(off).isEmpty());
        QVERIFY(f.host->query(u"of x"_s, Scope::All, 4));
        QVERIFY(f.waitFinal(4));
        QCOMPARE(f.finalFor(4)->items[0].subtitle, u"tool error %1"_s.arg(jsonrpc::kUnavailable));
        // Without a bridge at all.
        f.host->setToolBridge({});
        QVERIFY(f.host->query(u"st y"_s, Scope::All, 5));
        QVERIFY(f.waitFinal(5));
        QCOMPARE(f.finalFor(5)->items[0].subtitle, u"tool error %1"_s.arg(jsonrpc::kUnavailable));
        f.host->shutdown();
    }

    void hostHotkeyToolRequiresUiPermission()
    {
        Fixture f;
        int calls = 0;
        f.host->setAppTools({{u"register_hotkeys"_s, Permission::Ui,
            [&](const QString&, const QString&, const QJsonObject&, std::function<void(mcp::ToolResult)> done) {
                ++calls;
                done({{{u"errors"_s, QJsonObject()}}});
            }}});
        Spec denied;
        denied.id = u"test.hotkey-denied"_s;
        denied.keywords = {u"hkd"_s};
        denied.args = {u"--tool"_s, u"register_hotkeys"_s};
        QVERIFY(!f.install(denied).isEmpty());
        QVERIFY(f.host->query(u"hkd x"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QCOMPARE(calls, 0);
        QCOMPARE(f.finalFor(1)->items[0].subtitle, u"tool error %1"_s.arg(kPermissionDenied));
        Spec allowed = denied;
        allowed.id = u"test.hotkey-allowed"_s;
        allowed.keywords = {u"hka"_s};
        allowed.permissions = {u"ui"_s};
        QVERIFY(!f.install(allowed).isEmpty());
        QVERIFY(f.host->query(u"hka x"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QCOMPARE(calls, 1);
        QVERIFY(f.finalFor(2)->items[0].subtitle.startsWith(u"tool ok"));
    }

    // The `power` tool (0.41.0): held to system:power, its action checked, each
    // action handed to the performer that stands in for the computer here: the
    // real one would shut this machine down.
    void powerActionNames()
    {
        QCOMPARE(power::parseAction(u"shutdown"_s), std::optional(power::Action::Shutdown));
        QCOMPARE(power::parseAction(u"restart"_s), std::optional(power::Action::Restart));
        QCOMPARE(power::parseAction(u"sleep"_s), std::optional(power::Action::Sleep));
        QCOMPARE(power::parseAction(u"hibernate"_s), std::optional(power::Action::Hibernate));
        QCOMPARE(power::parseAction(u"lock"_s), std::optional(power::Action::Lock));
        QCOMPARE(power::parseAction(u"signout"_s), std::optional(power::Action::SignOut));
        for (const QString& other : {QString(), u"Shutdown"_s, u"reboot"_s, u"suspend"_s, u"shutdown "_s, u"off"_s})
            QVERIFY2(!power::parseAction(other), qPrintable(other));
        for (const power::Action a : {power::Action::Shutdown, power::Action::Restart, power::Action::Sleep,
                 power::Action::Hibernate, power::Action::Lock, power::Action::SignOut})
            QCOMPARE(power::parseAction(power::actionName(a)), std::optional(a));
    }

    // A laptop hibernated stays so till its user comes back (GitHub #760).
    void hibernatedLaptopIsNotWoken()
    {
        using power::Action;
        for (const unsigned char battery : {0, 1, 2, 4, 8, 9}) // between, high, low, critical, charging
            QVERIFY(power::wakesOff(Action::Hibernate, battery));
        QVERIFY(!power::wakesOff(Action::Hibernate, 128)); // no battery: a desktop PC
        QVERIFY(!power::wakesOff(Action::Hibernate, 255)); // not known
        QVERIFY(!power::wakesOff(Action::Sleep, 8)); // asleep it may wake, as by Windows' own 睡眠
    }

    // Launcher-initiated power/session commands (GitHub #428): all six actions
    // run through power::execute while plugin tool `power` stays on its four
    // documented actions.
    void powerExecuteLauncher()
    {
        std::vector<power::Action> seen;
        power::setPerformerForTest([&](power::Action action) -> QString {
            seen.push_back(action);
            return action == power::Action::Hibernate ? u"休眠未开启"_s : QString();
        });
        const auto reset = qScopeGuard([] { power::setPerformerForTest({}); });

        for (const power::Action a : {power::Action::Shutdown, power::Action::Restart, power::Action::Lock,
                 power::Action::SignOut}) {
            QString err = u"unset"_s;
            power::execute(a, [&](QString error) { err = std::move(error); });
            QCOMPARE(err, QString());
        }
        // Async failure on Hibernate surfaces immediately to the callback.
        QString hibError = u"unset"_s;
        power::execute(power::Action::Hibernate, [&](QString error) { hibError = std::move(error); });
        QTRY_COMPARE_WITH_TIMEOUT(hibError, u"休眠未开启"_s, 2000);

        // Plugin tool `power` still rejects lock/signout cleanly.
        bool rejected = false;
        power::run(u"test.plugin"_s, QJsonObject {{u"action"_s, u"lock"_s}},
            [&](mcp::ToolResult result) { rejected = result.isError; });
        QVERIFY(rejected);
        QCOMPARE(seen, (std::vector<power::Action> {power::Action::Shutdown, power::Action::Restart,
                            power::Action::Lock, power::Action::SignOut, power::Action::Hibernate}));
    }

    // The `selected_text` tool (0.41.0): held to selection:read. A window
    // that is not the one in front has nothing selected: answered without
    // asking any program (the test does not read what is on this screen).
    void selectedTextRequiresSelectionRead()
    {
        Fixture f;
        f.host->setAppTools({{u"selected_text"_s, Permission::SelectionRead,
            [](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
                selection::run(arguments, std::move(done));
            }}});
        Spec denied;
        denied.id = u"test.selection-denied"_s;
        denied.keywords = {u"sd"_s};
        denied.args = {u"--tool"_s, u"selected_text"_s, u"--tool-key"_s, u"window"_s};
        denied.permissions = {u"ui"_s, u"clipboard:read"_s}; // other permissions do not do
        QVERIFY(!f.install(denied).isEmpty());
        std::uint64_t id = 0;
        const auto ask = [&](const QString& keyword, const QString& window) {
            ++id;
            if (!f.host->query(keyword + u' ' + window, Scope::All, id) || !f.waitFinal(id))
                return QString(u"no answer: "_s + f.logs.join(u'\n'));
            return f.finalFor(id)->items[0].subtitle;
        };
        QCOMPARE(ask(u"sd"_s, u"1"_s), u"tool error %1"_s.arg(kPermissionDenied));

        Spec allowed = denied;
        allowed.id = u"test.selection-allowed"_s;
        allowed.keywords = {u"sa"_s};
        allowed.permissions = {u"selection:read"_s};
        QVERIFY(!f.install(allowed).isEmpty());
        // Window 1 is never the one in front: nothing selected, and it could be told.
        const QString answer = ask(u"sa"_s, u"1"_s);
        QVERIFY2(answer.startsWith(u"tool ok "_s) && answer.contains(u"\"text\":\"\""_s) && answer.contains(u"\"readable\":true"_s),
            qPrintable(answer));
    }

    // GitHub #604: the gestures for selected words did nothing in Notepad4.
    // A Scintilla control tells UI Automation nothing of its text; it is
    // asked with its own messages. Here a window of that class answers them
    // as Scintilla does (SCI_GETSELTEXT: how long without a buffer, the text
    // and a closing zero into the buffer it is given).
    void scintillaSelectionIsRead()
    {
        struct Editor {
            QByteArray document;
            int start = 0;
            int end = 0;
            int codePage = 65001;
            bool countsTheZero = false; // a Scintilla before 5.1.5: the length it answers has the closing zero in it
            bool knowsEmpty = true; // SCI_GETSELECTIONEMPTY, which the oldest do not know
        };
        static Editor editor;
        static constexpr auto answer = [](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
            switch (message) {
            case 2137: // SCI_GETCODEPAGE
                return editor.codePage;
            case 2650: // SCI_GETSELECTIONEMPTY
                return editor.knowsEmpty && editor.end == editor.start;
            case 2161: { // SCI_GETSELTEXT
                const QByteArray text = editor.document.mid(editor.start, editor.end - editor.start);
                if (auto* buffer = reinterpret_cast<char*>(lParam))
                    std::memcpy(buffer, text.constData(), static_cast<std::size_t>(text.size()) + 1);
                return text.size() + (editor.countsTheZero ? 1 : 0);
            }
            default:
                return ::DefWindowProcW(hwnd, message, wParam, lParam);
            }
        };
        WNDCLASSW wc {};
        wc.lpfnWndProc = answer;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Scintilla";
        QVERIFY(::RegisterClassW(&wc));
        const HWND control = ::CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        QVERIFY(control);
        const auto cleanup = qScopeGuard([&] {
            ::DestroyWindow(control);
            ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
        });
        QVERIFY(scintilla::isControl(control));
        QVERIFY(!scintilla::isControl(::GetDesktopWindow()));
        QVERIFY(!scintilla::isControl(nullptr));

        // What is read; "<not asked>" when the control could not be asked.
        const auto read = [&] { return scintilla::selectedText(control, 4000, 400).value_or(u"<not asked>"_s); };
        const auto select = [](const QString& before, const QString& words, const QString& after) {
            editor.document = (before + words + after).toUtf8();
            editor.start = static_cast<int>(before.toUtf8().size());
            editor.end = editor.start + static_cast<int>(words.toUtf8().size());
            editor.codePage = 65001;
        };
        // The report's own: a word of a JSON file selected.
        select(u"  \"grid_spacing\": 30,\n  \""_s, u"model_lift"_s, u"\": 100,\n"_s);
        QCOMPARE(read(), u"model_lift"_s);
        // Positions are bytes: Chinese before the selection and in it.
        select(u"第一行是标题\n"_s, u"选中的这几个字"_s, u"，后面还有别的"_s);
        QCOMPARE(read(), u"选中的这几个字"_s);
        // Nothing selected: the caret alone.
        editor.end = editor.start;
        QCOMPARE(read(), QString());
        // An older Scintilla: the closing zero counted in the length, and no word of an empty selection.
        editor.countsTheZero = true;
        editor.knowsEmpty = false;
        QCOMPARE(read(), QString());
        select(u"第一行是标题\n"_s, u"字"_s, u"，后面还有别的"_s);
        QCOMPARE(read(), u"字"_s);
        editor.countsTheZero = false;
        QCOMPARE(read(), u"字"_s);
        editor.knowsEmpty = true;
        // More than is answered: its first characters.
        select(u"开头\n"_s, u"长"_s.repeated(10'000), u"\n结尾"_s);
        QCOMPARE(read(), u"长"_s.repeated(4000));
        // A document in a double-byte code page (GBK, as Notepad++ keeps an ANSI file on a Chinese PC).
        editor.document = QByteArray::fromHex("d1a1d6d0b5c4cec4d7d6"); // 选中的文字
        editor.start = 4;
        editor.end = 10;
        editor.codePage = 936;
        QCOMPARE(read(), u"的文字"_s);

        // The text as the document's encoding has it; a character cut off at the end is left out.
        const QByteArray utf8 = u"选中的文字"_s.toUtf8();
        QCOMPARE(scintilla::decoded(utf8, 65001), u"选中的文字"_s);
        QCOMPARE(scintilla::decoded(QByteArrayView(utf8).chopped(1), 65001), u"选中的文"_s);
        QCOMPARE(scintilla::decoded(QByteArray::fromHex("d1a1d6d0"), 936), u"选中"_s);
        QCOMPARE(scintilla::decoded(QByteArray::fromHex("d1a1d6"), 936), u"选"_s);
        QCOMPARE(scintilla::decoded("plain words", 0), u"plain words"_s);
        QVERIFY(scintilla::decoded({}, 65001).isEmpty());

        // A window that is gone cannot be asked: not "nothing selected".
        const HWND gone = ::CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        ::DestroyWindow(gone);
        QVERIFY(!scintilla::selectedText(gone, 4000, 400));
    }

    void selectedTextCopyFallbackPolicy()
    {
        using selection::CopyPlan;
        using selection::isTerminalClass;
        using selection::planCopyFallback;

        // Gesture (allowCopy = false) or UIA already read text: never touch clipboard.
        QCOMPARE(planCopyFallback(false, false, false, false, false, L"Chrome_WidgetWin_1"), (CopyPlan {false, false, false}));
        QCOMPARE(planCopyFallback(true, true, true, true, true, L"TXGuiFoundation"), (CopyPlan {false, false, true}));

        // Classic QQ chat bubble (TXGuiFoundation): UIA focused the input box and returned empty
        // (readable=true, known=true), yet shortcut `copy` must still fall back to Ctrl+C.
        QCOMPARE(planCopyFallback(true, false, true, true, true, L"TXGuiFoundation"), (CopyPlan {true, false, true}));
        // Same for browsers (Chrome/Edge/Firefox) where UIA is skipped (askable=false).
        QCOMPARE(planCopyFallback(true, false, false, true, false, L"Chrome_WidgetWin_1"), (CopyPlan {true, false, true}));
        QCOMPARE(planCopyFallback(true, false, false, true, false, L"MozillaWindowClass"), (CopyPlan {true, false, true}));
        // Elevated window (askable=true, readable=false, known=true): tries copy, keeps readableIfNothing=false.
        QCOMPARE(planCopyFallback(true, false, false, true, true, L"Notepad"), (CopyPlan {true, false, false}));

        // Terminals: never send Ctrl+C (SIGINT); mintty/PuTTY copy safely via Ctrl+Insert.
        for (const std::wstring_view cls : {std::wstring_view(L"ConsoleWindowClass"),
                 std::wstring_view(L"CASCADIA_HOSTING_WINDOW_CLASS"), std::wstring_view(L"Alacritty"),
                 std::wstring_view(L"org.wezfurlong.wezterm"), std::wstring_view(L"Ghostty")}) {
            QVERIFY(isTerminalClass(cls));
            QCOMPARE(planCopyFallback(true, false, true, true, true, cls), (CopyPlan {false, false, true}));
        }
        for (const std::wstring_view cls : {std::wstring_view(L"mintty"), std::wstring_view(L"PuTTY")}) {
            QVERIFY(isTerminalClass(cls));
            QCOMPARE(planCopyFallback(true, false, true, false, true, cls), (CopyPlan {true, true, true}));
        }
        QVERIFY(!isTerminalClass(L"TXGuiFoundation"));
        QVERIFY(!isTerminalClass(L"Chrome_WidgetWin_1"));

        // `copy: true` with a non-foreground window returns immediately without blocking on keys or clipboard.
        QEventLoop loop;
        mcp::ToolResult got;
        bool answered = false;
        selection::run(QJsonObject {{u"window"_s, 1}, {u"copy"_s, true}}, [&](mcp::ToolResult result) {
            got = std::move(result);
            answered = true;
            loop.quit();
        });
        QTimer::singleShot(1500, &loop, &QEventLoop::quit);
        loop.exec();
        QVERIFY(answered);
        QVERIFY(!got.isError);
        QCOMPARE(got.structured.value(u"text"_s).toString(), QString());
        QCOMPARE(got.structured.value(u"readable"_s).toBool(), true);
    }

    void powerToolRequiresSystemPower()
    {
        // The performer runs on a thread of its own for sleep and hibernate.
        struct Calls {
            std::mutex lock; // all but `finished`: the test and the performer's thread both use them
            std::vector<power::Action> actions;
            QString answer; // what it says: empty, done
            int blockMs = 0; // as a real sleep does, until the computer wakes
            std::atomic<bool> finished {false};
        };
        const auto calls = std::make_shared<Calls>();
        power::setPerformerForTest([calls](power::Action action) {
            QString answer;
            int blockMs = 0;
            {
                const std::lock_guard guard(calls->lock);
                calls->actions.push_back(action);
                answer = calls->answer;
                blockMs = calls->blockMs;
            }
            if (blockMs > 0)
                QThread::msleep(static_cast<unsigned long>(blockMs));
            calls->finished = true;
            return answer;
        });
        const auto reset = qScopeGuard([] { power::setPerformerForTest({}); });
        const auto reached = [&] {
            const std::lock_guard guard(calls->lock);
            return calls->actions;
        };
        const auto script = [&](const QString& answer, int blockMs) {
            const std::lock_guard guard(calls->lock);
            calls->answer = answer;
            calls->blockMs = blockMs;
        };

        Fixture f;
        f.host->setAppTools({{u"power"_s, Permission::SystemPower,
            [](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
                power::run(pluginId, arguments, std::move(done));
            }}});
        Spec denied;
        denied.id = u"test.power-denied"_s;
        denied.keywords = {u"pd"_s};
        denied.args = {u"--tool"_s, u"power"_s, u"--tool-key"_s, u"action"_s};
        denied.permissions = {u"ui"_s, u"system:settings"_s}; // other permissions do not do
        QVERIFY(!f.install(denied).isEmpty());
        std::uint64_t id = 0;
        const auto ask = [&](const QString& keyword, const QString& action) {
            ++id;
            if (!f.host->query(keyword + u' ' + action, Scope::All, id) || !f.waitFinal(id))
                return QString(u"no answer: "_s + f.logs.join(u'\n'));
            return f.finalFor(id)->items[0].subtitle;
        };
        QCOMPARE(ask(u"pd"_s, u"shutdown"_s), u"tool error %1"_s.arg(kPermissionDenied));
        QCOMPARE(ask(u"pd"_s, u"sleep"_s), u"tool error %1"_s.arg(kPermissionDenied));
        QVERIFY(reached().empty()); // nothing reached the performer

        Spec allowed = denied;
        allowed.id = u"test.power-allowed"_s;
        allowed.keywords = {u"pa"_s};
        allowed.permissions = {u"system:power"_s};
        QVERIFY(!f.install(allowed).isEmpty());
        // Each of the four, as it was asked for; the answer {ok: true}.
        std::vector<power::Action> expected;
        for (const power::Action a : {power::Action::Shutdown, power::Action::Restart, power::Action::Sleep, power::Action::Hibernate}) {
            const QString answer = ask(u"pa"_s, power::actionName(a));
            QVERIFY2(answer.startsWith(u"tool ok "_s) && answer.contains(u"\"ok\":true"_s), qPrintable(power::actionName(a) + u": "_s + answer));
            expected.push_back(a);
            QVERIFY(QTest::qWaitFor([&] { return reached().size() == expected.size(); }, 3000));
            QVERIFY(reached() == expected);
        }
        // Any other action is an error, and nothing is done.
        QCOMPARE(ask(u"pa"_s, u"reboot"_s), u"tool error %1"_s.arg(kToolFailed));
        QCOMPARE(ask(u"pa"_s, u"Shutdown"_s), u"tool error %1"_s.arg(kToolFailed));
        QCOMPARE(ask(u"pa"_s, u"x"_s), u"tool error %1"_s.arg(kToolFailed));
        QCOMPARE(reached().size(), expected.size());
        // What the performer says is not done is an error, for each of them.
        script(u"这台电脑没开休眠"_s, 0);
        QCOMPARE(ask(u"pa"_s, u"hibernate"_s), u"tool error %1"_s.arg(kToolFailed));
        QCOMPARE(ask(u"pa"_s, u"shutdown"_s), u"tool error %1"_s.arg(kToolFailed));
        QCOMPARE(reached().size(), expected.size() + 2);
        // A sleep that comes back only at the wake-up: the tool answers without it.
        script({}, 1500);
        calls->finished = false;
        QElapsedTimer timer;
        timer.start();
        const QString asleep = ask(u"pa"_s, u"sleep"_s);
        QVERIFY2(asleep.startsWith(u"tool ok "_s) && asleep.contains(u"\"ok\":true"_s), qPrintable(asleep));
        QVERIFY2(timer.elapsed() < 1300, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(!calls->finished); // the computer is still "asleep"
        QVERIFY(QTest::qWaitFor([&] { return calls->finished.load(); }, 5000)); // not left running past the test
        f.host->shutdown();
    }

    // ---- rerun, toasts, files (GitHub #113) ----------------------------------

    void manifestListenAndNotifications()
    {
        const QByteArray json = R"({"manifest": 1, "id": "a.listen", "name": "X", "version": "1.0.0",
          "runtime": {"mode": "resident", "program": "x.exe"},
          "permissions": ["network", {"network:listen": ["TCP 53317-53320", "UDP 53317"]}, "notifications"],
          "commands": [{"id": "send", "keyword": "x", "title": "X",
            "triggers": [{"files": {"kind": "any", "max": 1000, "title": {"zh": "用局域网发送…", "en": "Send over LAN…"}}}]}]})";
        QString error;
        const std::optional<Manifest> m = Manifest::parse(json, &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QVERIFY(m->permissions.has(Permission::NetworkListen));
        QVERIFY(m->permissions.has(Permission::Notifications));
        QVERIFY(m->permissions.has(Permission::Network));
        QCOMPARE(m->permissions.listens, (QStringList {u"TCP 53317-53320"_s, u"UDP 53317"_s}));
        QVERIFY(m->permissions.names().contains(u"network:listen"_s));
        QVERIFY(m->permissions.names().contains(u"notifications"_s));
        const Trigger& t = m->commands.first().triggers.first();
        QCOMPARE(t.kind, Trigger::Kind::Files);
        QCOMPARE(t.fileKind, u"any"_s);
        QCOMPARE(t.maxFiles, 1000);
        QCOMPARE(t.title.pick(u"zh"_s), u"用局域网发送…"_s);
        QCOMPARE(t.title.pick(u"en"_s), u"Send over LAN…"_s);
        // The one the plugin library has parses, as the user's Win顺 reads it. (__FILE__
        // is UTF-8 here; QFINDTESTDATA does not find this folder's Chinese name.)
        const QString shippedPath = QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath(u"../src/localsend-plugin/package/plugin.json"_s);
        QVERIFY2(QFileInfo::exists(shippedPath), qPrintable(shippedPath));
        QFile file(shippedPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const std::optional<Manifest> shipped = Manifest::parse(file.readAll(), &error);
        QVERIFY2(shipped.has_value(), qPrintable(error));
        QCOMPARE(shipped->id, u"winshun.localsend"_s);
        QVERIFY(shipped->resident());
        QVERIFY(shipped->permissions.has(Permission::NetworkListen) && shipped->permissions.has(Permission::Notifications));
        QCOMPARE(shipped->permissions.listens, (QStringList {u"TCP 53317-53320"_s, u"UDP 53317"_s}));
        QCOMPARE(shipped->commands.first().keywords, (QStringList {u"传"_s, u"ls"_s}));
        QCOMPARE(shipped->commands.first().triggers.first().title.pick(u"zh"_s), u"用局域网发送…"_s);
    }

    // Win顺's own plugins never claim a keyword alike: two defaults alike stop
    // each other and neither opens (局域网传输's `ls` and the browser
    // history's did, found with GitHub #435).
    void officialKeywordsDistinct()
    {
        const QDir sources(QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath(u"../src"_s));
        QHash<QString, QString> claimedBy; // lower-cased keyword -> "<id>/<command>"
        int manifests = 0;
        for (const QFileInfo& folder : sources.entryInfoList({u"*-plugin"_s}, QDir::Dirs)) {
            QFile file(folder.filePath() + u"/package/plugin.json"_s);
            if (!file.open(QIODevice::ReadOnly))
                continue;
            QString error;
            const std::optional<Manifest> m = Manifest::parse(file.readAll(), &error);
            QVERIFY2(m.has_value(), qPrintable(file.fileName() + u": "_s + error));
            ++manifests;
            for (const Command& command : m->commands) {
                for (const QString& keyword : command.keywords) {
                    const QString who = m->id + u'/' + command.id;
                    const QString other = claimedBy.value(keyword.toLower());
                    QVERIFY2(other.isEmpty(), qPrintable(u"`%1`: %2 and %3"_s.arg(keyword, other, who)));
                    claimedBy.insert(keyword.toLower(), who);
                }
            }
        }
        QVERIFY2(manifests >= 10, qPrintable(sources.absolutePath()));
        QCOMPARE(claimedBy.value(u"ls"_s), u"winshun.localsend/send"_s);
    }

    // A resident plugin's `rerun`: the same query sent again (no sooner
    // than kRerunMin); a new query takes over, a cancel ends it.
    void rerunResident()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--rerun"_s, u"0.1"_s}; // below the floor: 0.5 s
        QVERIFY(!f.install(spec).isEmpty());
        QElapsedTimer clock;
        clock.start();
        std::vector<std::pair<std::uint64_t, qint64>> answers; // query id, when
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (!partial)
                answers.emplace_back(id, clock.elapsed());
        });
        const auto answersFor = [&](std::uint64_t id) {
            return std::count_if(answers.begin(), answers.end(), [id](const auto& a) { return a.first == id; });
        };
        QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return answers.size() >= 3; }, 6000), qPrintable(f.logs.join(u'\n')));
        for (std::size_t i = 1; i < 3; ++i) {
            QCOMPARE(answers[i].first, std::uint64_t(1)); // the same query, asked again
            const qint64 gap = answers[i].second - answers[i - 1].second;
            QVERIFY2(gap >= 450, qPrintable(QString::number(gap)));
        }
        QVERIFY(f.results.back().items[0].data.toObject().value(u"n"_s).toInt() >= 3); // asked, not an old answer again
        QVERIFY(f.host->query(u"fk s"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        const auto before = answersFor(1);
        QVERIFY(QTest::qWaitFor([&] { return answersFor(2) >= 2; }, 4000));
        QCOMPARE(answersFor(1), before);
        f.host->cancel(2); // the launcher closed
        const std::size_t now = answers.size();
        QTest::qWait(1200);
        QCOMPARE(answers.size(), now);
    }

    // A resident plugin's debounceMs (翻译, online for every query): asked
    // only once typing pauses, the process started meanwhile; the keys
    // before reach it not at all, and a cancel in the pause stops it.
    void residentDebounce()
    {
        Fixture f;
        Spec spec;
        spec.runtimeExtra = {{u"debounceMs"_s, 300}};
        QVERIFY(!f.install(spec).isEmpty());
        std::vector<std::uint64_t> answered;
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (!partial)
                answered.push_back(id);
        });
        QElapsedTimer clock;
        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        // Starting the runner synchronously under coverage can outlast the timer.
        // Queue the next keystroke before yielding, then pause between the two warm queries.
        QVERIFY(f.host->query(u"fk ab"_s, Scope::All, 2));
        QTest::qWait(60);
        clock.start();
        QVERIFY(f.host->query(u"fk abc"_s, Scope::All, 3));
        QVERIFY2(f.waitFinal(3), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(clock.elapsed() >= 280, qPrintable(QString::number(clock.elapsed())));
        QCOMPARE(answered, std::vector<std::uint64_t> {3});
        QCOMPARE(f.finalFor(3)->items[0].title, u"serve: abc"_s);
        // Running now: still only after the pause.
        clock.restart();
        QVERIFY(f.host->query(u"fk abcd"_s, Scope::All, 4));
        QVERIFY(f.waitFinal(4));
        QVERIFY2(clock.elapsed() >= 280, qPrintable(QString::number(clock.elapsed())));
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 5));
        f.host->cancel(5); // the launcher closed in the pause
        QTest::qWait(600);
        QCOMPARE(answered, (std::vector<std::uint64_t> {3, 4}));
    }

    // The look as it changes, to a plugin with windows ("ui"): with the theme
    // in use, so Windows turning dark under "system" is heard too; nothing
    // when nothing changed.
    void appearanceNotices()
    {
        Fixture f;
        const QJsonObject look {{u"locale"_s, u"zh"_s}, {u"themeSetting"_s, u"system"_s}};
        f.host->setAppearance(u"zh"_s, u"light"_s, look);
        Spec spec;
        spec.permissions = {u"ui"_s};
        QVERIFY(!f.install(spec).isEmpty());
        std::uint64_t id = 0;
        const auto data = [&] {
            ++id;
            const bool asked = f.host->query(u"fk a"_s, Scope::All, id) && f.waitFinal(id);
            return asked ? f.finalFor(id)->items[0].data.toObject() : QJsonObject();
        };
        QCOMPARE(data().value(u"appearance"_s).toObject(), look); // initialize's
        f.host->setAppearance(u"zh"_s, u"dark"_s, look);
        QJsonObject got = data();
        QCOMPARE(got.value(u"looks"_s).toInt(), 1);
        QCOMPARE(got.value(u"appearance"_s).toObject().value(u"theme"_s).toString(), u"dark"_s);
        QCOMPARE(got.value(u"appearance"_s).toObject().value(u"themeSetting"_s).toString(), u"system"_s);
        f.host->setAppearance(u"zh"_s, u"dark"_s, look);
        QCOMPARE(data().value(u"looks"_s).toInt(), 1);
        QJsonObject english = look;
        english.insert(u"locale"_s, u"en"_s);
        f.host->setAppearance(u"en"_s, u"dark"_s, english);
        got = data();
        QCOMPARE(got.value(u"looks"_s).toInt(), 2);
        QCOMPARE(got.value(u"appearance"_s).toObject().value(u"locale"_s).toString(), u"en"_s);
    }

    // A rerun answered too late once: asked again as before, so a list that
    // changes by itself (传's progress) does not freeze until the next key.
    void rerunAfterATimeout()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--rerun"_s, u"0.5"_s, u"--late"_s, u"2"_s};
        spec.runtimeExtra = {{u"timeoutMs"_s, 300}};
        QVERIFY(!f.install(spec).isEmpty());
        int answers = 0;
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (!partial && id == 1)
                ++answers;
        });
        QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
        QVERIFY(f.waitFailure(1, 4000)); // the second asking timed out
        QVERIFY2(QTest::qWaitFor([&] { return answers >= 2; }, 4000), qPrintable(f.logs.join(u'\n')));
        f.host->cancel(1);
    }

    // A once plugin's `rerun`: run again for the query (a second at least).
    void rerunOnce()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--rerun"_s, u"0.2"_s}; // below a once plugin's floor: 1 s
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        QElapsedTimer clock;
        clock.start();
        std::vector<qint64> answers;
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (id == 1 && !partial)
                answers.push_back(clock.elapsed());
        });
        QVERIFY(f.host->query(u"fk o"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return answers.size() >= 2; }, 8000), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(answers[1] - answers[0] >= 950, qPrintable(QString::number(answers[1] - answers[0])));
        f.host->cancel(1);
        const std::size_t now = answers.size();
        QTest::qWait(1600);
        QCOMPARE(answers.size(), now);
    }

    // winshun/refresh (GitHub #113: a request came while 传 is open): the
    // query shown is asked again now, not when its `rerun` (30 s) is up;
    // then the rerun goes on as it asked.
    void refreshAsksAgainAtOnce()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--rerun"_s, u"30"_s, u"--refresh"_s, u"200"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QElapsedTimer clock;
        clock.start();
        std::vector<qint64> answers;
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (id == 1 && !partial)
                answers.push_back(clock.elapsed());
        });
        QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return answers.size() >= 2; }, 6000), qPrintable(f.logs.join(u'\n')));
        const qint64 gap = answers[1] - answers[0];
        QVERIFY2(gap >= 100 && gap < 3000, qPrintable(QString::number(gap))); // after the refresh (200 ms), long before 30 s
        QCOMPARE(f.results.back().items[0].data.toObject().value(u"n"_s).toInt(), 2); // asked, not an old answer again
        QTest::qWait(800);
        QCOMPARE(answers.size(), std::size_t(2)); // back to its own 30 s
        f.host->cancel(1);
    }

    // A refresh while the query is being answered (the answer may be from
    // before the change; the first query too): asked again right after it.
    void refreshWhileAnswering()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--rerun"_s, u"30"_s, u"--refresh"_s, u"0"_s, u"--refresh-first"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QElapsedTimer clock;
        clock.start();
        std::vector<qint64> answers;
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (id == 1 && !partial)
                answers.push_back(clock.elapsed());
        });
        QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return answers.size() >= 2; }, 6000), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(answers[1] - answers[0] < 3000, qPrintable(QString::number(answers[1] - answers[0])));
        QCOMPARE(f.results.back().items[0].data.toObject().value(u"n"_s).toInt(), 2);
        QTest::qWait(800);
        QCOMPARE(answers.size(), std::size_t(2));
        f.host->cancel(1);
    }

    // Many refreshes at once: one more query (two when they straddle it),
    // not one each.
    void refreshBurst()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--rerun"_s, u"30"_s, u"--refresh"_s, u"100"_s, u"--refresh-burst"_s, u"8"_s};
        QVERIFY(!f.install(spec).isEmpty());
        int answers = 0;
        QObject::connect(f.host.get(), &Host::results, [&](std::uint64_t id, const QString&, const QString&, const Items&, bool partial, bool) {
            if (id == 1 && !partial)
                ++answers;
        });
        QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return answers >= 2; }, 6000), qPrintable(f.logs.join(u'\n')));
        QTest::qWait(1000);
        QVERIFY2(answers <= 3, qPrintable(QString::number(answers)));
        // Queries the plugin got, not answers kept: a query sent per refresh
        // would drop the answers before it (n would be about 9).
        const int asked = f.results.back().items[0].data.toObject().value(u"n"_s).toInt();
        QVERIFY2(asked >= 2 && asked <= 3, qPrintable(QString::number(asked)));
        f.host->cancel(1);
    }

    // Otherwise a refresh does nothing: the answer asked for no `rerun`,
    // or the launcher closed (cancelled) before it came.
    void refreshIgnored()
    {
        const auto finals = [](const Fixture& f) {
            return static_cast<int>(std::count_if(f.results.begin(), f.results.end(), [](const Result& r) { return r.queryId == 1 && !r.partial; }));
        };
        {
            Fixture f;
            Spec spec;
            spec.args = {u"--refresh"_s, u"100"_s};
            QVERIFY(!f.install(spec).isEmpty());
            QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
            QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
            QTest::qWait(900);
            QCOMPARE(finals(f), 1);
        }
        {
            Fixture f;
            Spec spec;
            spec.args = {u"--rerun"_s, u"30"_s, u"--refresh"_s, u"300"_s};
            QVERIFY(!f.install(spec).isEmpty());
            QVERIFY(f.host->query(u"fk r"_s, Scope::All, 1));
            QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
            f.host->cancel(1); // before the refresh comes
            QTest::qWait(900);
            QCOMPARE(finals(f), 1);
        }
    }

    // A plugin writes the keyword it declares; the user has renamed it: theirs
    // goes in, so that "look this up" does not turn into a file search.
    void aPluginsQueryFollowsTheUsersKeyword()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--toast"_s};
        spec.permissions = {u"notifications"_s};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->setKeywordOverrides({{u"test.fake/main"_s, {u"ff"_s}}});
        const Catalog& catalog = f.host->catalog();
        const auto written = [&](const QString& query) { return catalog.inUsersKeywords(u"test.fake"_s, query); };
        QCOMPARE(written(u"fk apple"_s), u"ff apple"_s);
        QCOMPARE(written(u"FK apple"_s), u"ff apple"_s);
        QCOMPARE(written(u"fk"_s), u"ff"_s);
        QCOMPARE(written(u"ff apple"_s), u"ff apple"_s);
        QCOMPARE(written(u"fkx apple"_s), u"fkx apple"_s);
        QCOMPARE(catalog.inUsersKeywords(u"test.other"_s, u"fk apple"_s), u"fk apple"_s);
        std::vector<Effects> clicks;
        QObject::connect(f.host.get(), &Host::toastRequested,
            [&](const QString&, const QString&, const QString&, const Effects& click, bool) { clicks.push_back(click); });
        QVERIFY(f.host->query(u"ff a"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return clicks.size() == 1; }, 6000), qPrintable(f.logs.join(u'\n')));
        const auto set = std::ranges::find(clicks[0], Effect::Kind::SetQuery, &Effect::kind);
        QVERIFY(set != clicks[0].end()); // the plugin's own list still
        QCOMPARE(set->text, u"ff a"_s);
    }

    // Toasts (winshun/notify with "toast"): with the notifications
    // permission, at most one per kToastGapMs (the newest waiting wins),
    // the words capped, a click's effects parsed; nothing of them logged.
    void toasts()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--toast"_s};
        spec.permissions = {u"notifications"_s, u"clipboard:write"_s};
        QVERIFY(!f.install(spec).isEmpty());
        struct Toast {
            QString plugin, title, text;
            Effects click;
            bool silent;
            qint64 at;
        };
        std::vector<Toast> toasts;
        QElapsedTimer clock;
        clock.start();
        QObject::connect(f.host.get(), &Host::toastRequested,
            [&](const QString& plugin, const QString& title, const QString& text, const Effects& click, bool silent) {
                toasts.push_back({plugin, title, text, click, silent, clock.elapsed()});
            });
        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return toasts.size() == 1; }, 6000), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(toasts[0].plugin, u"test.fake"_s);
        QCOMPARE(toasts[0].title, u"插件「假插件」：t:a"_s); // its name first, marked as the user's (GitHub #113)
        QCOMPARE(toasts[0].text, u"body a"_s);
        // Of copy, two setQuery, a link, a folder and a notify: the copy (it
        // has clipboard:write), its own list and the folder.
        QCOMPARE(toasts[0].click.size(), 3);
        QCOMPARE(toasts[0].click[0].kind, Effect::Kind::Copy);
        QCOMPARE(toasts[0].click[0].text, u"a"_s);
        QCOMPARE(toasts[0].click[1].kind, Effect::Kind::SetQuery);
        QCOMPARE(toasts[0].click[1].text, u"fk a"_s);
        QCOMPARE(toasts[0].click[2].kind, Effect::Kind::Open);
        QCOMPARE(toasts[0].click[2].open.target, u"C:\\Windows"_s);
        QVERIFY(f.notices.isEmpty()); // shown as a toast, not in the launcher
        // Two more at once: the first waits out the gap, the second takes its place.
        QVERIFY(f.host->query(u"fk b"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QVERIFY(f.host->query(u"fk c"_s, Scope::All, 3));
        QVERIFY(f.waitFinal(3));
        QVERIFY(QTest::qWaitFor([&] { return toasts.size() == 2; }, 5000));
        QCOMPARE(toasts[1].title, u"插件「假插件」：t:c"_s);
        // Without Windows' sound only when asked (GitHub #727).
        QVERIFY(!toasts[0].silent);
        QVERIFY(toasts[1].silent);
        const qint64 gap = toasts[1].at - toasts[0].at;
        QVERIFY2(gap >= Host::kToastGapMs - 100, qPrintable(QString::number(gap)));
        QTest::qWait(600);
        QCOMPARE(toasts.size(), std::size_t(2)); // b never came
        // Long words are cut (63 with the name, and 200, with the "…"), never
        // inside a pair of surrogates.
        const QString emoji = QString::fromUtf8("\xF0\x9F\x98\x80");
        QVERIFY(f.host->query(u"fk "_s + QString(51, u'x') + emoji + QString(300, u'y'), Scope::All, 4));
        QVERIFY(QTest::qWaitFor([&] { return toasts.size() == 3; }, 5000));
        QCOMPARE(toasts[2].title, u"插件「假插件」：t:"_s + QString(51, u'x') + u'…'); // 62 kept would have cut the pair
        QCOMPARE(toasts[2].text.size(), 200);
        QVERIFY(toasts[2].text.endsWith(u'…'));
        QVERIFY(!f.logs.join(u'\n').contains(u"body"_s)); // the words stay out of the log
    }

    // Without clipboard:write a toast's click copies nothing; its own list
    // and the local folder stay.
    void toastClicksWithoutClipboard()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--toast"_s};
        spec.permissions = {u"notifications"_s};
        QVERIFY(!f.install(spec).isEmpty());
        Effects click;
        int toasts = 0;
        QObject::connect(f.host.get(), &Host::toastRequested, [&](const QString&, const QString&, const QString&, const Effects& c) {
            click = c;
            ++toasts;
        });
        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        QVERIFY2(QTest::qWaitFor([&] { return toasts == 1; }, 6000), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(click.size(), 2);
        QCOMPARE(click[0].kind, Effect::Kind::SetQuery);
        QCOMPARE(click[1].kind, Effect::Kind::Open);
        QCOMPARE(f.logs.filter(u"系统通知的点击只留下"_s).size(), 1);
    }

    // ToastPolicy: the name first and no direction tricks in the words; a
    // click keeps only its own list, a plain local path and a copy it may
    // make, one of each.
    void toastPolicy()
    {
        const auto ch = [](char32_t c) { return QString(QStringView(QChar::fromUcs4(c))); };
        constexpr ToastFrom bundled = ToastFrom::Bundled;
        constexpr ToastFrom user = ToastFrom::User;
        QCOMPARE(toastTitle(bundled, u"winshun.localsend"_s, u"局域网传输"_s, u"收到了 3 个文件"_s, u"zh"_s), u"局域网传输：收到了 3 个文件"_s);
        QCOMPARE(toastTitle(bundled, u"winshun.localsend"_s, u"LAN transfer"_s, u"Got 3 files"_s, u"en"_s), u"LAN transfer: Got 3 files"_s);
        QCOMPARE(toastTitle(bundled, u"winshun.localsend"_s, u"局域网传输"_s, u"  "_s, u"zh"_s), u"局域网传输"_s);
        // One the user put in is marked, whatever it calls itself.
        QCOMPARE(toastTitle(user, u"test.fake"_s, u"Win顺"_s, u"已在后台运行"_s, u"zh"_s), u"插件「Win顺」：已在后台运行"_s);
        QCOMPARE(toastTitle(user, u"test.fake"_s, u"Win"_s + ch(0x0456) + u"n顺"_s, u"t"_s, u"en"_s), u"Plugin “Win"_s + ch(0x0456) + u"n顺”: t"_s);
        // A right-to-left override would show "Win顺" backwards-looking words
        // as something else; control characters and line breaks go too.
        QCOMPARE(toastTitle(user, u"test.fake"_s, u"假"_s + ch(0x202E) + u"插件"_s, u"Win顺"_s + ch(0x2066) + u" 更新\n可用"_s + ch(0x200B), u"zh"_s),
            u"插件「假插件」：Win顺 更新 可用"_s);
        QCOMPARE(toastWords(u"一\n二"_s + ch(0x202E) + u"三"_s, false), u"一\n二三"_s);
        // The joiners of an emoji stay; tags, fillers, variation selectors and soft hyphens go.
        const QString family = ch(0x1F468) + ch(0x200D) + ch(0x1F469);
        QCOMPARE(toastWords(family), family);
        QCOMPARE(toastWords(u"假"_s + ch(0xE0041) + ch(0x3164) + ch(0xFE0F) + ch(0x00AD) + u"插件"_s), u"假插件"_s);
        // The name is cut first (24 with the mark), so the plugin's words still show.
        QCOMPARE(toastTitle(bundled, u"p.long"_s, QString(40, u'n'), u"t"_s, u"en"_s), QString(23, u'n') + u"…: t"_s);
        QCOMPARE(toastName(user, u"p.long"_s, QString(40, u'n'), u"en"_s), u"Plugin “"_s + QString(14, u'n') + u"…”"_s);
        QCOMPARE(toastName(user, u"p.long"_s, QString(40, u'n'), u"zh"_s), u"插件「"_s + QString(19, u'n') + u"…」"_s);
        // Cut to 63 (a tray title's room) with the "…", a pair of surrogates kept whole.
        const QString emoji = ch(0x1F600);
        QCOMPARE(toastTitle(bundled, u"test.fake"_s, u"假插件"_s, QString(57, u'x') + emoji + u"tail"_s, u"zh"_s),
            u"假插件："_s + QString(57, u'x') + u'…');
        QCOMPARE(toastTitle(user, u"test.fake"_s, u"假插件"_s, QString(100, u'x'), u"zh"_s).size(), kToastTitleMost);

        // A name that shows nothing: its id, marked.
        const QStringList blanks {QString(), u" "_s, ch(0x200B), ch(0x202E), QString(5, QChar(0x3164)), ch(0x115F) + ch(0x1160),
            ch(0x2800), ch(0x3000) + ch(0x3000), ch(0x0301) + ch(0x0301), ch(0xFE0F)};
        for (const QString& blank : blanks) {
            QCOMPARE(toastName(user, u"test.fake"_s, blank, u"zh"_s), u"插件「test.fake」"_s);
            QCOMPARE(toastName(bundled, u"test.fake"_s, blank, u"zh"_s), u"插件「test.fake」"_s);
            QCOMPARE(toastTitle(user, u"test.fake"_s, blank, u"t"_s, u"en"_s), u"Plugin “test.fake”: t"_s);
        }
        // Fillers before a real name go and the name shows; marks that draw
        // nothing fill the room kept, and what is kept shows nothing.
        QCOMPARE(toastName(user, u"test.fake"_s, QString(23, QChar(0x3164)) + u"假插件"_s, u"zh"_s), u"插件「假插件」"_s);
        QCOMPARE(toastName(user, u"test.fake"_s, QString(30, QChar(0x0301)) + u"假插件"_s, u"zh"_s), u"插件「test.fake」"_s);
        QCOMPARE(toastName(user, QString(40, u'p'), QString(), u"en"_s), u"Plugin “"_s + QString(14, u'p') + u"…”"_s); // the id cut too

        QVERIFY(plainLocalPath(u"C:\\Users\\a\\Downloads"));
        QVERIFY(plainLocalPath(u"d:/相册"));
        QVERIFY(!plainLocalPath(u"\\\\server\\share"));
        QVERIFY(!plainLocalPath(u"\\\\?\\C:\\x"));
        QVERIFY(!plainLocalPath(u"https://example.com/"));
        QVERIFY(!plainLocalPath(u"file:///C:/x"));
        QVERIFY(!plainLocalPath(u"shell:startup"));
        QVERIFY(!plainLocalPath(u"notepad.exe"));
        QVERIFY(!plainLocalPath(u"C:\\a.txt:payload.exe"));
        QVERIFY(!plainLocalPath(u"C:"));
        QVERIFY(!plainLocalPath(u"c:relative"));

        const auto effect = [](Effect::Kind kind, const QString& text = {}) {
            Effect e;
            e.kind = kind;
            e.text = text;
            return e;
        };
        const auto open = [](Open::Kind kind, const QString& target, const QString& args = {}) {
            Effect e;
            e.kind = Effect::Kind::Open;
            e.open.kind = kind;
            e.open.target = target;
            e.open.args = args;
            return e;
        };
        const Effects asked {effect(Effect::Kind::SetQuery, u"传 "_s), effect(Effect::Kind::SetQuery, u"别的 "_s),
            effect(Effect::Kind::SetQuery, u" "_s), effect(Effect::Kind::Copy, u"x"_s), effect(Effect::Kind::Notify, u"n"_s),
            effect(Effect::Kind::Hide), open(Open::Kind::Url, u"https://example.com/"_s), open(Open::Kind::Path, u"C:\\x\\y"_s),
            open(Open::Kind::Path, u"C:\\Windows\\notepad.exe"_s, u"/a"_s), open(Open::Kind::Path, u"\\\\nas\\d"_s),
            // Second ones of each: dropped, a click does one of each at most.
            effect(Effect::Kind::SetQuery, u"传 b"_s), open(Open::Kind::Path, u"D:\\z"_s), effect(Effect::Kind::Copy, u"y"_s)};
        const auto own = [](const QString& q) { return q.startsWith(u"传 "_s); };
        Effects kept = toastClick(asked, own, false);
        QCOMPARE(kept.size(), 2);
        QCOMPARE(kept[0].text, u"传 "_s);
        QCOMPARE(kept[1].open.target, u"C:\\x\\y"_s);
        kept = toastClick(asked, own, true);
        QCOMPARE(kept.size(), 3);
        QCOMPARE(kept[1].kind, Effect::Kind::Copy);
        QCOMPARE(kept[1].text, u"x"_s);
        QVERIFY(toastClick(asked, {}, false).size() == 1); // no keyword check: no setQuery
    }

    // #194: reveal selects a local file; with it first, the open after it (the
    // stand-in for older hosts) is dropped, a click going to one place.
    void toastClickReveals()
    {
        const Effects parsed = parseEffects(QJsonDocument::fromJson(
            R"([{"type":"reveal","path":"C:/shots/a.png"},{"type":"open","path":"C:/shots"},{"type":"reveal"}])").array());
        QCOMPARE(parsed.size(), 2);
        QCOMPARE(parsed[0].kind, Effect::Kind::Reveal);
        QCOMPARE(parsed[0].open.target, u"C:/shots/a.png"_s);
        Effects kept = toastClick(parsed, {}, false);
        QCOMPARE(kept.size(), 1);
        QCOMPARE(kept[0].kind, Effect::Kind::Reveal);
        Effect share;
        share.kind = Effect::Kind::Reveal;
        share.open.kind = Open::Kind::Path;
        share.open.target = u"\\\\nas\\d\\a.png"_s;
        kept = toastClick({share, parsed[1]}, {}, false);
        QCOMPARE(kept.size(), 1); // not a share: the open stays
        QCOMPARE(kept[0].kind, Effect::Kind::Open);
    }

    void toastsNeedThePermission()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--toast"_s};
        QVERIFY(!f.install(spec).isEmpty());
        int toasts = 0;
        QObject::connect(f.host.get(), &Host::toastRequested, [&] { ++toasts; });
        QVERIFY(f.host->query(u"fk a"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QVERIFY(f.host->query(u"fk b"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QVERIFY(QTest::qWaitFor([&] { return f.notices.size() == 2; }, 3000));
        QCOMPARE(f.notices, (QStringList {u"body a"_s, u"body b"_s})); // in the launcher instead
        QCOMPARE(toasts, 0);
        QCOMPARE(f.logs.filter(u"notifications"_s).size(), 1); // said once
    }

    // A `files` trigger: on the result menu for the files it takes
    // (Catalog::fileCommands), and the action gets them (resident: trigger
    // "files" and the list; once: WS_TRIGGER and WS_FILES).
    void filesTrigger()
    {
        Fixture f;
        Spec spec;
        spec.commandExtra = {{u"triggers"_s, QJsonArray {QJsonObject {{u"files"_s,
            QJsonObject {{u"kind"_s, u"any"_s}, {u"max"_s, 3}, {u"title"_s, QJsonObject {{u"zh"_s, u"用假插件发送…"_s}, {u"en"_s, u"Send with Fake…"_s}}}}}}}}};
        QVERIFY(!f.install(spec).isEmpty());
        Spec photos;
        photos.id = u"test.photos"_s;
        photos.keywords = {u"ph"_s};
        photos.commandExtra = {{u"triggers"_s, QJsonArray {QJsonObject {{u"files"_s,
            QJsonObject {{u"kind"_s, u"file"_s}, {u"extensions"_s, QJsonArray {u".JPG"_s, u"png"_s}}}}}}}};
        QVERIFY(!f.install(photos).isEmpty());
        const auto commands = [&](const QStringList& paths, const QList<bool>& folders) {
            QStringList out;
            for (const Catalog::FileCommand& c : f.host->catalog().fileCommands(paths, folders))
                out.push_back(c.entry->id + u'/' + c.command->id + u'/' + c.trigger->title.pick(u"zh"_s));
            return out;
        };
        const QString fake = u"test.fake/main/用假插件发送…"_s;
        const QString photo = u"test.photos/main/"_s; // no title: the menu uses the command's
        QCOMPARE(commands({u"C:\\a.jpg"_s}, {false}), (QStringList {fake, photo}));
        QCOMPARE(commands({u"C:\\a.jpg"_s, u"C:\\b.txt"_s}, {false, false}), QStringList {fake}); // a .txt is no photo
        QCOMPARE(commands({u"C:\\a.jpg"_s, u"C:\\相册"_s}, {false, true}), QStringList {fake}); // files only
        QCOMPARE(commands({u"C:\\1.png"_s, u"C:\\2.png"_s, u"C:\\3.png"_s, u"C:\\4.png"_s}, {false, false, false, false}),
            QStringList {photo}); // more than 3
        QVERIFY(commands({}, {}).isEmpty());
        QVERIFY(commands({u"C:\\a.jpg"_s}, {false, false}).isEmpty()); // sizes disagree
        f.host->setEnabled(u"test.photos"_s, false);
        QCOMPARE(commands({u"C:\\a.jpg"_s}, {false}), QStringList {fake});
        // A menu's choice is looked up at the click by who it was, never by
        // its place (GitHub #113): with fake off and photos on, the menu's
        // first entry (fake's) would have sent the files to photos.
        const auto now = f.host->catalog().fileCommands({u"C:\\a.jpg"_s}, {false});
        QVERIFY(Catalog::hasFileCommand(now, u"test.fake", u"main"));
        QVERIFY(!Catalog::hasFileCommand(now, u"test.photos", u"main"));
        QVERIFY(!Catalog::hasFileCommand(now, u"test.fake", u"other"));
        f.host->setEnabled(u"test.photos"_s, true);
        f.host->setEnabled(u"test.fake"_s, false);
        const auto swapped = f.host->catalog().fileCommands({u"C:\\a.jpg"_s}, {false});
        QCOMPARE(swapped.size(), std::size_t(1));
        QCOMPARE(swapped[0].entry->id, u"test.photos"_s);
        QVERIFY(!Catalog::hasFileCommand(swapped, u"test.fake", u"main"));
        f.host->setEnabled(u"test.fake"_s, true);
        f.host->setEnabled(u"test.photos"_s, false);
        QCOMPARE(commands({u"C:\\a.jpg"_s}, {false}), QStringList {fake});

        f.host->action(5, u"test.fake"_s, u"main"_s, u"files"_s, QJsonObject {}, QString(), {u"C:\\a.jpg"_s, u"D:\\相册 1"_s});
        QVERIFY(QTest::qWaitFor([&] { return !f.actions.empty(); }, 8000));
        QVERIFY2(f.actions[0].ok, qPrintable(f.actions[0].error));
        QCOMPARE(f.actions[0].requestId, std::uint64_t(5));
        QCOMPARE(f.actions[0].effects[0].text, u"files files: C:\\a.jpg D:\\相册 1"_s);
        // Off: nothing runs, the menu said so.
        f.host->action(6, u"test.photos"_s, u"main"_s, u"files"_s, QJsonObject {}, QString(), {u"C:\\a.jpg"_s});
        QVERIFY(QTest::qWaitFor([&] { return f.actions.size() == 2; }, 3000));
        QVERIFY(!f.actions[1].ok);
        f.host->shutdown();
    }

    // A `files` trigger's `if`: the menu entry comes and goes with a bool
    // setting of the plugin's, the manifest's default under the user's value.
    void filesTriggerSetting()
    {
        Fixture f;
        Spec spec;
        spec.settings = QJsonArray {QJsonObject {{u"key"_s, u"menu"_s}, {u"type"_s, u"bool"_s},
            {u"title"_s, u"菜单"_s}, {u"default"_s, true}}};
        spec.commandExtra = {{u"triggers"_s, QJsonArray {QJsonObject {{u"files"_s,
            QJsonObject {{u"kind"_s, u"any"_s}, {u"if"_s, u"menu"_s}, {u"title"_s, QJsonObject {{u"zh"_s, u"发送…"_s}, {u"en"_s, u"Send…"_s}}}}}}}}};
        QVERIFY(!f.install(spec).isEmpty());
        const auto commands = [&](const QStringList& paths, const QList<bool>& folders) {
            QStringList out;
            for (const Catalog::FileCommand& c : f.host->catalog().fileCommands(paths, folders))
                out.push_back(c.entry->id + u'/' + c.command->id);
            return out;
        };
        // The manifest's default (on) shows it.
        QCOMPARE(commands({u"C:\\a.txt"_s}, {false}), QStringList {u"test.fake/main"_s});
        // The user's switch: off hides it, on shows it again.
        f.host->setPluginSettings(u"test.fake"_s, QJsonObject {{u"menu"_s, false}});
        QVERIFY(commands({u"C:\\a.txt"_s}, {false}).isEmpty());
        f.host->setPluginSettings(u"test.fake"_s, QJsonObject {{u"menu"_s, true}});
        QCOMPARE(commands({u"C:\\a.txt"_s}, {false}), QStringList {u"test.fake/main"_s});
        f.host->shutdown();
    }

    // `if` has to name a bool setting of the same manifest.
    void filesTriggerSettingChecked()
    {
        QString error;
        QVERIFY(Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"resident","program":"fake.exe"},"commands":[{"id":"c","triggers":[{"files":{"kind":"any","if":"menu"}}]}],"settings":[{"key":"menu","type":"bool","title":"菜单","default":true}]})", &error));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"resident","program":"fake.exe"},"commands":[{"id":"c","triggers":[{"files":{"kind":"any","if":"menu"}}]}]})", &error));
        QVERIFY2(error.contains(u"files.if 要指向一个 bool 设置项"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"resident","program":"fake.exe"},"commands":[{"id":"c","triggers":[{"files":{"kind":"any","if":"alias"}}]}],"settings":[{"key":"alias","type":"text","title":"名字"}]})", &error));
        QVERIFY2(error.contains(u"files.if 要指向一个 bool 设置项"_s), qPrintable(error));
    }

    void filesTriggerOnce()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--action"_s};
        spec.commandExtra = {{u"triggers"_s, QJsonArray {QJsonObject {{u"files"_s, QJsonObject {{u"kind"_s, u"any"_s}}}}}}};
        QVERIFY(!f.install(spec).isEmpty());
        const QStringList files {u"C:\\a b.txt"_s, u"C:\\中文\\c.txt"_s};
        f.host->action(6, u"test.fake"_s, u"main"_s, u"files"_s, QJsonObject {}, QString(), files);
        QVERIFY2(QTest::qWaitFor([&] { return !f.actions.empty(); }, 8000), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(f.actions[0].ok, qPrintable(f.actions[0].error));
        const QString said = f.actions[0].effects[0].text;
        QVERIFY2(said.startsWith(u"files files: "_s), qPrintable(said));
        QCOMPARE(QJsonDocument::fromJson(said.mid(13).toUtf8()).array(), QJsonArray::fromStringList(files));
        // WS_FILES is one environment variable: too many files are refused up front.
        QStringList many;
        for (int i = 0; i < 400; ++i)
            many.push_back(u"C:\\"_s + QString(100, u'f') + QString::number(i));
        f.host->action(7, u"test.fake"_s, u"main"_s, u"files"_s, QJsonObject {}, QString(), many);
        QVERIFY(QTest::qWaitFor([&] { return f.actions.size() == 2; }, 3000));
        QVERIFY(!f.actions[1].ok);
        QCOMPARE(f.actions[1].error, u"选的文件太多了，少选一些再试"_s);
    }

    // ---- cancelling and timing out ---------------------------------------------
    void cancelDropsTheOldQuery()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--slow"_s, u"150"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk first"_s, Scope::All, 1));
        // Once initialized the first query is in flight (the plugin sleeps on it).
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.fake"_s).status == Host::State::Status::Running; }, 5000));
        QTest::qWait(10);
        QVERIFY(f.host->query(u"fk second"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QVERIFY(!f.finalFor(1));
        QCOMPARE(f.finalFor(2)->items[0].title, u"serve: second"_s);
        // The plugin heard the cancel (it counts them).
        QVERIFY(f.host->query(u"fk third"_s, Scope::All, 3));
        QVERIFY(f.waitFinal(3));
        QCOMPARE(f.finalFor(3)->items[0].data.toObject().value(u"cancelled"_s).toInt(), 1);
        QVERIFY(!f.finalFor(1));
        QCOMPARE(f.finished, (std::vector<std::uint64_t> {2, 3}));
    }

    void timeoutsRestartAHungPlugin()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--hang"_s};
        spec.runtimeExtra = {{u"timeoutMs"_s, 200}};
        QVERIFY(!f.install(spec).isEmpty());
        for (std::uint64_t id = 1; id <= 3; ++id) {
            QVERIFY(f.host->query(u"fk %1"_s.arg(id), Scope::All, id));
            QVERIFY(f.waitFailure(id, 3000));
            QCOMPARE(f.failureOf(id), u"没有响应"_s);
        }
        // The third timeout ends it; the next query brings it back (after
        // the backoff) in a new process.
        QVERIFY(QTest::qWaitFor([&] { return !f.exitCodes.empty(); }, 5000));
        QCOMPARE(f.startedPids.size(), 1u);
        QVERIFY(f.host->query(u"fk 4"_s, Scope::All, 4));
        QVERIFY(QTest::qWaitFor([&] { return f.startedPids.size() == 2; }, 5000));
        QVERIFY(f.startedPids[1] != f.startedPids[0]);
        QVERIFY(processGone(f.startedPids[0], 2000));
        QCOMPARE(f.restarts, std::vector<int> {1000});
    }

    void onceNewKeyKillsTheOldProcess()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--slow"_s, u"3000"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"timeoutMs"_s, 5000}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk one"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return f.startedPids.size() == 1; }, 5000));
        const quint32 first = f.startedPids[0];
        QVERIFY(f.host->query(u"fk two"_s, Scope::All, 2));
        QVERIFY2(processGone(first, 200), "the old process must be gone within 200 ms");
        QVERIFY(f.waitFinal(2, 10000));
        QVERIFY(!f.finalFor(1));
        QCOMPARE(f.finalFor(2)->items[0].title, u"once: two"_s);
        QCOMPARE(f.finalFor(2)->items[0].subtitle, u"main/keyword"_s);
        QCOMPARE(f.startedPids.size(), 2u);
    }

    void onceDebounce()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.runtimeExtra = {{u"debounceMs"_s, 100}};
        QVERIFY(!f.install(spec).isEmpty());
        for (std::uint64_t id = 1; id <= 3; ++id) {
            QVERIFY(f.host->query(u"fk k%1"_s.arg(id), Scope::All, id));
            QTest::qWait(20);
        }
        QVERIFY(f.waitFinal(3));
        QCOMPARE(f.startedPids.size(), 1u); // one process for three keys
        QCOMPARE(f.results.size(), 1u);
        QCOMPARE(f.finalFor(3)->items[0].title, u"once: k3"_s);
        QVERIFY(f.logs.join(u'\n').contains(u"stderr: once plugin answered 已回答"_s));
        // Many items are cut at 200; a failing exit is a failure with its stderr.
        Spec many = spec;
        many.id = u"test.many"_s;
        many.keywords = {u"mn"_s};
        many.args = {u"--n"_s, u"300"_s};
        QVERIFY(!f.install(many).isEmpty());
        QVERIFY(f.host->query(u"mn x"_s, Scope::All, 4));
        QVERIFY(f.waitFinal(4));
        QCOMPARE(f.finalFor(4)->items.size(), kMaxItems);
        Spec failing = spec;
        failing.id = u"test.failing"_s;
        failing.keywords = {u"fl"_s};
        failing.args = {u"--fail"_s};
        QVERIFY(!f.install(failing).isEmpty());
        QVERIFY(f.host->query(u"fl x"_s, Scope::All, 5));
        QVERIFY(f.waitFailure(5));
        QVERIFY2(f.failureOf(5).contains(u"退出码 3"_s) && f.failureOf(5).contains(u"出错了"_s), qPrintable(f.failureOf(5)));
        // Plain text output.
        Spec text = spec;
        text.id = u"test.text"_s;
        text.keywords = {u"tx"_s};
        text.args = {u"--text"_s};
        QVERIFY(!f.install(text).isEmpty());
        QVERIFY(f.host->query(u"tx 中"_s, Scope::All, 6));
        QVERIFY(f.waitFinal(6));
        QCOMPARE(f.finalFor(6)->items.size(), 2);
        QCOMPARE(f.finalFor(6)->items[1].title, u"第二行 中"_s);
        QCOMPARE(f.finalFor(6)->items[1].copy, u"第二行 中"_s);
        // An action of a once plugin starts a process too.
        Spec acting = spec;
        acting.id = u"test.acting"_s;
        acting.keywords = {u"ac"_s};
        acting.args = {u"--action"_s};
        QVERIFY(!f.install(acting).isEmpty());
        Item item;
        item.title = u"目标"_s;
        f.host->action(9, u"test.acting"_s, u"main"_s, u"open"_s, item, u"x"_s);
        QVERIFY(QTest::qWaitFor([&] { return !f.actions.empty(); }, 5000));
        QVERIFY2(f.actions[0].ok, qPrintable(f.actions[0].error));
        QCOMPARE(f.actions[0].effects[0].text, u"did open on 目标"_s);
    }

    void residentQueryFilters()
    {
        Fixture f;
        QVERIFY(!f.install(Spec {}).isEmpty());
        const QJsonObject filters {{u"modifiedFrom"_s, u"2026-01-01T00:00:00Z"_s}, {u"minSize"_s, 4096},
            {u"extensions"_s, QJsonArray {u"pdf"_s}}, {u"folder"_s, u"C:\\Docs"_s}};
        QVERIFY(f.host->query(u"fk invoice"_s, Scope::All, 1, filters));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(1)->items[0].data.toObject().value(u"filters"_s).toObject(), filters);
    }

    void onceArgvAndEnvironment()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--echo-env"_s, u"a b"_s, u"\"quoted\""_s, u"C:\\path\\"_s, u"back\\slash\\\"q"_s, u"中文参数"_s, u""_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"env"_s, QJsonObject {{u"FAKE_EXTRA"_s, u"额外"_s}}}};
        spec.commandExtra = {{u"triggers"_s, QJsonArray {QJsonObject {{u"regex"_s, u"^(\\d+)\\+(\\d+)$"_s}}}}};
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        ::SetEnvironmentVariableW(L"PLUGIN_TEST_PARENT_MARK", L"1");
        const QJsonObject filters {{u"minSize"_s, 0}, {u"maxSize"_s, 8192}};
        QVERIFY(f.host->query(u"fk 查询 words"_s, Scope::All, 1, filters));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QJsonObject data = f.finalFor(1)->items[0].data.toObject();
        const QJsonArray argv = data.value(u"argv"_s).toArray();
        QCOMPARE(argv.size(), 7);
        QCOMPARE(argv[0].toString(), u"--echo-env"_s);
        QCOMPARE(argv[1].toString(), u"a b"_s);
        QCOMPARE(argv[2].toString(), u"\"quoted\""_s);
        QCOMPARE(argv[3].toString(), u"C:\\path\\"_s);
        QCOMPARE(argv[4].toString(), u"back\\slash\\\"q"_s);
        QCOMPARE(argv[5].toString(), u"中文参数"_s);
        QCOMPARE(argv[6].toString(), u""_s);
        QCOMPARE(data.value(u"WS_QUERY"_s).toString(), u"查询 words"_s);
        QCOMPARE(data.value(u"WS_TEXT"_s).toString(), u"fk 查询 words"_s);
        QCOMPARE(data.value(u"WS_COMMAND"_s).toString(), u"main"_s);
        QCOMPARE(data.value(u"WS_TRIGGER"_s).toString(), u"keyword"_s);
        QCOMPARE(data.value(u"WS_KEYWORD"_s).toString(), u"fk"_s);
        QCOMPARE(data.value(u"WS_PLUGIN_DIR"_s).toString(), folder);
        QVERIFY(data.value(u"WS_DATA_DIR"_s).toString().endsWith(u"\\test.fake.data"_s));
        QVERIFY(QFileInfo::exists(data.value(u"WS_DATA_DIR"_s).toString()));
        QCOMPARE(data.value(u"WS_LOCALE"_s).toString(), u"zh"_s);
        QCOMPARE(data.value(u"WS_VERSION"_s).toString(), u"0.0-test"_s);
        QCOMPARE(data.value(u"WS_SETTINGS"_s).toString(), u"{}"_s);
        QCOMPARE(QJsonDocument::fromJson(data.value(u"WS_FILTERS"_s).toString().toUtf8()).object(), filters);
        QCOMPARE(data.value(u"FAKE_EXTRA"_s).toString(), u"额外"_s);
        // An exe, not python: nothing added to the user's own environment (which may set it).
        const auto registryValue = [](const QString& key) {
            return QSettings(key, QSettings::NativeFormat).value(u"PYTHONIOENCODING"_s).toString();
        };
        const QString userIo = registryValue(u"HKEY_CURRENT_USER\\Environment"_s);
        QCOMPARE(data.value(u"PYTHONIOENCODING"_s).toString(),
            userIo.isEmpty() ? registryValue(u"HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment"_s) : userIo);
        // The regex trigger: the whole text, and the groups.
        QVERIFY(f.host->query(u"12+34"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        data = f.finalFor(2)->items[0].data.toObject();
        QCOMPARE(data.value(u"WS_TRIGGER"_s).toString(), u"regex"_s);
        QCOMPARE(data.value(u"WS_QUERY"_s).toString(), u"12+34"_s);
        QCOMPARE(data.value(u"WS_MATCH"_s).toString(), u"[\"12\",\"34\"]"_s);
    }

    // A Python plugin with uv's venv python.exe chosen, started for real:
    // the venv's interpreter runs in the job's one process (plugin_fake
    // plays it), told which venv it is.
    void pythonVenvThroughTheRunner()
    {
        Fixture f;
        const QString root = QDir::toNativeSeparators(f.dir.path());
        const QString base = root + u"\\uv\\cpython-3.12-windows-x86_64-none\\python.exe"_s;
        QVERIFY(copyFake(base));
        const QString venv = root + u"\\.venv\\Scripts\\python.exe"_s;
        QVERIFY(makeUvTrampoline(venv, 2, base));
        QVERIFY(writeFile(root + u"\\.venv\\pyvenv.cfg"_s, (u"home = "_s + root + u"\\uv\\cpython-3.12-windows-x86_64-none\n"_s).toUtf8()));
        const PythonOverride reset;
        programs::setOverride(Program::Python, venv);
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--echo-env"_s};
        spec.runtimeExtra = {{u"program"_s, u"python"_s}, {u"script"_s, u"main.py"_s}, {u"debounceMs"_s, 0}};
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        QVERIFY(writeFile(folder + u"\\main.py"_s, "# plugin_fake plays python.exe\n"));
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.failureOf(1) + u'\n' + f.logs.join(u'\n')));
        const QJsonObject data = f.finalFor(1)->items[0].data.toObject();
        QCOMPARE(data.value(u"self"_s).toString().toLower(), base.toLower());
        QCOMPARE(data.value(u"__PYVENV_LAUNCHER__"_s).toString(), venv);
        QCOMPARE(data.value(u"PYTHONIOENCODING"_s).toString(), u"utf-8"_s);
        QCOMPARE(data.value(u"lead"_s).toArray(), (QJsonArray {u"-u"_s, u"-X"_s, u"utf8"_s, folder + u"\\main.py"_s}));
        QCOMPARE(data.value(u"argv"_s).toArray(), QJsonArray {u"--echo-env"_s});
        QCOMPARE(data.value(u"WS_QUERY"_s).toString(), u"x"_s);
    }

    void overlongLine()
    {
        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--long"_s, u"17000000"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"timeoutMs"_s, 10000}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(f.waitFailure(1, 20000));
        QVERIFY2(f.failureOf(1).contains(u"16 MB"_s), qPrintable(f.failureOf(1)));
    }

    // ---- crashes ---------------------------------------------------------------
    void crashBackoffThenDisabled()
    {
        Fixture f;
        Spec spec;
        spec.args = {u"--crash"_s, u"1"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return f.restarts.size() == 1; }, 5000));
        QCOMPARE(f.restarts[0], 1000);
        QCOMPARE(f.failureOf(1), u"插件进程退出了"_s);
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Backoff);
        // A query during the backoff waits for the restart; the restart crashes again.
        QVERIFY(f.host->query(u"fk 2"_s, Scope::All, 2));
        QVERIFY(QTest::qWaitFor([&] { return f.restarts.size() == 2; }, 5000));
        QCOMPARE(f.restarts[1], 5000);
        QVERIFY(f.host->query(u"fk 3"_s, Scope::All, 3));
        QVERIFY(QTest::qWaitFor([&] { return !f.disabled.empty(); }, 5000));
        QCOMPARE(f.disabled, QStringList {u"test.fake"_s});
        QCOMPARE(f.restarts.size(), 2u);
        QCOMPARE(f.exitCodes, (std::vector<quint32> {3, 3, 3}));
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Crashed);
        QCOMPARE(f.host->state(u"test.fake"_s).crashes, 3);
        QVERIFY(f.logs.join(u'\n').contains(u"故意崩溃"_s));
        // Off: a query does nothing; switching it on again clears the slate.
        QVERIFY(!f.host->query(u"fk 4"_s, Scope::All, 4));
        f.host->setEnabled(u"test.fake"_s, true);
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Ready);
        QCOMPARE(Host::backoffDelayMs(0), 1000);
        QCOMPARE(Host::backoffDelayMs(1), 5000);
        QCOMPARE(Host::backoffDelayMs(2), 30000);
        QCOMPARE(Host::backoffDelayMs(5), 30000);
    }

    // Crashes far apart (GitHub #791): each waits the shortest time. The waits
    // grew for as long as Win顺 ran, for a plugin no query goes to: the
    // screenshot's third crash of the day left its hotkey dead for 30 s.
    void crashesFarApartWaitTheShortestTime()
    {
        Fixture f;
        f.host->setCrashWindow(std::chrono::milliseconds(50));
        Spec spec;
        spec.args = {u"--crash"_s, u"1"_s};
        QVERIFY(!f.install(spec).isEmpty());
        for (std::size_t crash = 1; crash <= 4; ++crash) {
            QVERIFY(f.host->query(u"fk %1"_s.arg(crash), Scope::All, crash));
            QVERIFY(QTest::qWaitFor([&] { return f.restarts.size() == crash; }, 5000));
            QCOMPARE(f.restarts.back(), 1000);
            QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.fake"_s).status != Host::State::Status::Backoff; }, 5000));
            QTest::qWait(100); // out of the window
        }
        QVERIFY(f.disabled.empty());
    }

    // Windows ending the session (shutdown, restart, sign-out) ends the
    // plugins itself, and one started meanwhile dies in the loader
    // (0xC0000142). None of it is the plugin's crash (2026-12-21: a shutdown
    // called off left the screenshot plugin "连续崩溃，已停用"): while it
    // lasts nothing counts and nothing starts; once the session goes on, the
    // query that waited starts it, and a crash then is the first.
    void sessionEndingIsNoCrash()
    {
        bool ending = true; // before f: ~Host may still ask
        Fixture f;
        f.host->setSessionEnding([&] { return ending; });
        Spec spec;
        spec.args = {u"--crash"_s, u"1"_s};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 1; }, 5000));
        QVERIFY(f.host->query(u"fk 2"_s, Scope::All, 2)); // waits for the session
        QTest::qWait(500); // the three waits after crashes are 10, 50 and 300 ms here
        QCOMPARE(f.startedPids.size(), 1u);
        QVERIFY(f.restarts.empty());
        QVERIFY(f.disabled.empty());
        QCOMPARE(f.host->state(u"test.fake"_s).crashes, 0);
        QVERIFY(f.logs.join(u'\n').contains(u"Windows 正在关机或注销"_s));
        ending = false; // called off
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 2; }, 5000));
        QCOMPARE(f.startedPids.size(), 2u);
        QVERIFY(QTest::qWaitFor([&] { return f.restarts.size() == 1; }, 5000));
        QCOMPARE(f.restarts[0], 1000);
        QCOMPARE(f.host->state(u"test.fake"_s).crashes, 1);
    }

    // A start Windows refuses (error 5): the runner looks at who refused and
    // the card says it in words, not "连续崩溃" (2026-11-30: a reporter's
    // screenshot plugin refused at every start, a security program's doing,
    // and the package could not tell). A strict plugin's image-load rules
    // refuse a program labelled low (a normal plugin has none: it starts); a
    // DACL that denies the user execute is the file's permissions. The third
    // cause, "blocked", is whatever is left.
    void refusedStartSaysWhy()
    {
        const auto refusedFor = [](Fixture& f) {
            return QTest::qWaitFor([&] {
                const Host::State s = f.host->state(u"test.fake"_s);
                return s.startFailed && s.status == Host::State::Status::Crashed;
            }, 10000);
        };
        {
            Fixture f;
            const QString folder = f.install(Spec {});
            QVERIFY(!folder.isEmpty());
            QVERIFY(ws::plugin::labelLow(folder + u"/fake.exe"_s));
            QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
            QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        }
        {
            Fixture f;
            Spec strict;
            strict.runtimeExtra.insert(u"sandbox"_s, u"strict"_s);
            const QString folder = f.install(strict);
            QVERIFY(!folder.isEmpty());
            QVERIFY(ws::plugin::labelLow(folder + u"/fake.exe"_s));
            QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
            QVERIFY2(refusedFor(f), qPrintable(f.logs.join(u'\n')));
            const Host::State s = f.host->state(u"test.fake"_s);
            QVERIFY2(s.error.contains(u"低完整性"_s) && s.error.contains(u"fake.exe"_s), qPrintable(s.error + u'\n' + f.logs.join(u'\n')));
            QCOMPARE(f.disabled, QStringList {u"test.fake"_s});
            const QString logs = f.logs.join(u'\n');
            QVERIFY2(logs.contains(u"NT status 0xC0000022"_s) && logs.contains(u"on a fixed drive, label low"_s)
                    && logs.contains(u"its permissions let the plugin run it: yes"_s) && logs.contains(u"it opens: yes"_s)
                    && logs.contains(u"image section: yes"_s) && logs.contains(u"启动失败 3 次，已停用"_s),
                qPrintable(logs));
            // Switched on again: a clean slate, including clearing startFailed and the old error.
            f.host->setEnabled(u"test.fake"_s, true);
            const Host::State afterEnable = f.host->state(u"test.fake"_s);
            QCOMPARE(afterEnable.status, Host::State::Status::Ready);
            QVERIFY(!afterEnable.startFailed);
            QVERIFY(afterEnable.error.isEmpty());
        }
        {
            Fixture f;
            Spec denied;
            denied.permissions = {u"ui"_s};
            denied.extra = {{u"settingsWindow"_s, true}};
            const QString folder = f.install(denied);
            QVERIFY(!folder.isEmpty());
            std::wstring exe = QDir::toNativeSeparators(folder + u"/fake.exe"_s).toStdWString();
            HANDLE token = nullptr;
            QVERIFY(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token));
            DWORD size = 0;
            ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
            std::vector<BYTE> user(size);
            QVERIFY(::GetTokenInformation(token, TokenUser, user.data(), size, &size));
            ::CloseHandle(token);
            PACL dacl = nullptr;
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            QCOMPARE(::GetNamedSecurityInfoW(exe.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
                         &descriptor),
                DWORD(ERROR_SUCCESS));
            EXPLICIT_ACCESS_W deny {};
            deny.grfAccessPermissions = FILE_EXECUTE;
            deny.grfAccessMode = DENY_ACCESS;
            deny.Trustee.TrusteeForm = TRUSTEE_IS_SID;
            deny.Trustee.TrusteeType = TRUSTEE_IS_USER;
            deny.Trustee.ptstrName = static_cast<LPWSTR>(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid);
            PACL denying = nullptr;
            QCOMPARE(::SetEntriesInAclW(1, &deny, dacl, &denying), DWORD(ERROR_SUCCESS));
            const DWORD set = ::SetNamedSecurityInfoW(exe.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, denying, nullptr);
            ::LocalFree(denying);
            QCOMPARE(set, DWORD(ERROR_SUCCESS));
            QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
            QVERIFY2(refusedFor(f), qPrintable(f.logs.join(u'\n')));
            const Host::State s = f.host->state(u"test.fake"_s);
            QVERIFY2(s.error.contains(u"没有运行 fake.exe 的权限"_s), qPrintable(s.error + u'\n' + f.logs.join(u'\n')));
            const QString logs = f.logs.join(u'\n');
            QVERIFY2(logs.contains(u"label none"_s) && logs.contains(u"its permissions let the plugin run it: no"_s)
                    && logs.contains(u"启动失败 3 次，已停用"_s),
                qPrintable(logs));
            // Clicking 设置 or invoking commands on a refused-start plugin says 启动不了, not 连续崩溃.
            QString settingsError;
            QVERIFY(!f.host->requestSettings(u"test.fake"_s, [&](bool ok, const QString& err) {
                QVERIFY(!ok);
                settingsError = err;
            }));
            QVERIFY2(settingsError.contains(u"启动不了，已停用"_s) && !settingsError.contains(u"连续崩溃"_s), qPrintable(settingsError));
            QString commandError;
            f.host->callCommand(u"test.fake"_s, u"main"_s, u"x"_s, 5, [&](bool ok, const Items&, const QString& err) {
                QVERIFY(!ok);
                commandError = err;
            });
            QVERIFY2(commandError.contains(u"启动不了，已停用"_s) && !commandError.contains(u"连续崩溃"_s), qPrintable(commandError));
            QString actionError;
            const auto actionConn = QObject::connect(f.host.get(), &Host::actionDone, f.host.get(),
                [&](std::uint64_t, const QString&, const Effects&, bool ok, const QString& err) {
                    QVERIFY(!ok);
                    actionError = err;
                });
            f.host->action(99, u"test.fake"_s, u"main"_s, u"default"_s, QJsonObject {}, u"x"_s);
            QObject::disconnect(actionConn);
            QVERIFY2(actionError.contains(u"启动不了，已停用"_s) && !actionError.contains(u"连续崩溃"_s), qPrintable(actionError));
            // Restoring permissions and clicking 重试启动 (reload) starts the plugin right away.
            const DWORD restore = ::SetNamedSecurityInfoW(exe.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
            ::LocalFree(descriptor);
            QCOMPARE(restore, DWORD(ERROR_SUCCESS));
            f.host->reload(u"test.fake"_s);
            QVERIFY2(QTest::qWaitFor([&] { return f.host->state(u"test.fake"_s).status == Host::State::Status::Running; }, 5000),
                qPrintable(f.logs.join(u'\n')));
            QVERIFY(!f.host->state(u"test.fake"_s).startFailed);
        }
        QVERIFY(Host::refusedStartText(u"deleting"_s, u"x.exe"_s).contains(u"正在被删除"_s));
        QVERIFY(Host::refusedStartText(u"blocked"_s, u"x.exe"_s).contains(u"安全软件"_s));
        QVERIFY(Host::refusedStartText({}, u"x.exe"_s).isEmpty());
    }

    // Refused starts (error 5) are reported as 启动不了 everywhere (never 连续崩溃),
    // and reload() (the card's 重试启动) brings a disabled plugin right back once unblocked.
    void refusedStartMessagesAndReload()
    {
        const auto refusedFor = [](Fixture& f) {
            return QTest::qWaitFor([&] {
                const Host::State s = f.host->state(u"test.fake"_s);
                return s.startFailed && s.status == Host::State::Status::Crashed;
            }, 10000);
        };
        {
            Fixture f;
            Spec strict;
            strict.runtimeExtra.insert(u"sandbox"_s, u"strict"_s);
            const QString folder = f.install(strict);
            QVERIFY(!folder.isEmpty());
            QVERIFY(ws::plugin::labelLow(folder + u"/fake.exe"_s));
            QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
            QVERIFY2(refusedFor(f), qPrintable(f.logs.join(u'\n')));
            const QString logs = f.logs.join(u'\n');
            QVERIFY2(logs.contains(u"NT status 0xC0000022"_s) && logs.contains(u"image section: yes"_s)
                    && logs.contains(u"启动失败 3 次，已停用"_s),
                qPrintable(logs));
            f.host->setEnabled(u"test.fake"_s, true);
            const Host::State afterEnable = f.host->state(u"test.fake"_s);
            QCOMPARE(afterEnable.status, Host::State::Status::Ready);
            QVERIFY(!afterEnable.startFailed);
            QVERIFY(afterEnable.error.isEmpty());
        }
        {
            Fixture f;
            Spec denied;
            denied.permissions = {u"ui"_s};
            denied.extra = {{u"settingsWindow"_s, true}};
            const QString folder = f.install(denied);
            QVERIFY(!folder.isEmpty());
            std::wstring exe = QDir::toNativeSeparators(folder + u"/fake.exe"_s).toStdWString();
            HANDLE token = nullptr;
            QVERIFY(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token));
            DWORD size = 0;
            ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
            std::vector<BYTE> user(size);
            QVERIFY(::GetTokenInformation(token, TokenUser, user.data(), size, &size));
            ::CloseHandle(token);
            PACL dacl = nullptr;
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            QCOMPARE(::GetNamedSecurityInfoW(exe.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
                         &descriptor),
                DWORD(ERROR_SUCCESS));
            EXPLICIT_ACCESS_W deny {};
            deny.grfAccessPermissions = FILE_EXECUTE;
            deny.grfAccessMode = DENY_ACCESS;
            deny.Trustee.TrusteeForm = TRUSTEE_IS_SID;
            deny.Trustee.TrusteeType = TRUSTEE_IS_USER;
            deny.Trustee.ptstrName = static_cast<LPWSTR>(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid);
            PACL denying = nullptr;
            QCOMPARE(::SetEntriesInAclW(1, &deny, dacl, &denying), DWORD(ERROR_SUCCESS));
            const DWORD set = ::SetNamedSecurityInfoW(exe.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, denying, nullptr);
            ::LocalFree(denying);
            QCOMPARE(set, DWORD(ERROR_SUCCESS));
            QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
            QVERIFY2(refusedFor(f), qPrintable(f.logs.join(u'\n')));
            QString settingsError;
            QVERIFY(!f.host->requestSettings(u"test.fake"_s, [&](bool ok, const QString& err) {
                QVERIFY(!ok);
                settingsError = err;
            }));
            QVERIFY2(settingsError.contains(u"启动不了，已停用"_s) && !settingsError.contains(u"连续崩溃"_s), qPrintable(settingsError));
            QString commandError;
            f.host->callCommand(u"test.fake"_s, u"main"_s, u"x"_s, 5, [&](bool ok, const Items&, const QString& err) {
                QVERIFY(!ok);
                commandError = err;
            });
            QVERIFY2(commandError.contains(u"启动不了，已停用"_s) && !commandError.contains(u"连续崩溃"_s), qPrintable(commandError));
            QString actionError;
            const auto actionConn = QObject::connect(f.host.get(), &Host::actionDone, f.host.get(),
                [&](std::uint64_t, const QString&, const Effects&, bool ok, const QString& err) {
                    QVERIFY(!ok);
                    actionError = err;
                });
            f.host->action(99, u"test.fake"_s, u"main"_s, u"default"_s, QJsonObject {}, u"x"_s);
            QObject::disconnect(actionConn);
            QVERIFY2(actionError.contains(u"启动不了，已停用"_s) && !actionError.contains(u"连续崩溃"_s), qPrintable(actionError));
            const DWORD restore = ::SetNamedSecurityInfoW(exe.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
            ::LocalFree(descriptor);
            QCOMPARE(restore, DWORD(ERROR_SUCCESS));
            f.host->reload(u"test.fake"_s);
            QVERIFY2(QTest::qWaitFor([&] { return f.host->state(u"test.fake"_s).status == Host::State::Status::Running; }, 5000),
                qPrintable(f.logs.join(u'\n')));
            QVERIFY(!f.host->state(u"test.fake"_s).startFailed);
        }
    }

    void runnerCrashRecovers()
    {
        // The runner dies under a query: the plugin dies with it (its job),
        // the query fails, and after the backoff the next query brings a
        // new runner and a new plugin process, without another keystroke.
        // Slow enough that the query is still unanswered when the runner dies on a busy PC
        // (400 ms was not: the whole of these tests side by side).
        Fixture f;
        Spec spec;
        spec.args = {u"--slow"_s, u"2500"_s};
        spec.runtimeExtra = {{u"timeoutMs"_s, 8000}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk 1"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        const quint32 runnerPid = static_cast<quint32>(f.host->runnerFacts().value(u"pid"_s).toDouble());
        const quint32 pluginPid = f.startedPids[0];
        QVERIFY(runnerPid != 0 && pluginPid != 0);
        QVERIFY(f.host->query(u"fk 2"_s, Scope::All, 2));
        QTest::qWait(50);
        const HANDLE runner = ::OpenProcess(PROCESS_TERMINATE, FALSE, runnerPid);
        QVERIFY(runner != nullptr);
        QVERIFY(::TerminateProcess(runner, 9));
        ::CloseHandle(runner);
        QVERIFY2(processGone(pluginPid, 3000), "the plugin must die with the runner (its job)");
        QVERIFY2(f.waitFailure(2), f.finalFor(2) ? "answered before the runner died" : qPrintable(f.logs.join(u'\n')));
        QVERIFY(!f.finalFor(2));
        QVERIFY(QTest::qWaitFor([&] { return !f.restarts.empty(); }, 3000));
        QVERIFY(f.host->query(u"fk 3"_s, Scope::All, 3));
        QVERIFY2(f.waitFinal(3, 10000), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.finalFor(3)->items[0].title, u"serve: 3"_s);
        QCOMPARE(f.startedPids.size(), 2u);
        QVERIFY(static_cast<quint32>(f.host->runnerFacts().value(u"pid"_s).toDouble()) != runnerPid);
        QCOMPARE(f.host->tokenSource(), elevated() ? Runner::TokenSource::Explorer : Runner::TokenSource::Plain);
    }

    void eagerStartsWithoutQueryAndRestartsWhenEnabled()
    {
        Fixture f;
        Spec spec;
        spec.runtimeExtra = {{u"start"_s, u"eager"_s}, {u"idleExitSec"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(spec.id).status == Host::State::Status::Running; }, 5000));
        QCOMPARE(f.startedPids.size(), 1u);
        QVERIFY(f.results.empty());
        f.host->catalog().scan();
        f.host->preload();
        QCOMPARE(f.startedPids.size(), 1u); // idempotent while already running
        f.host->setEnabled(spec.id, false);
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 1; }, 5000));
        f.host->setEnabled(spec.id, true);
        QVERIFY(QTest::qWaitFor([&] { return f.startedPids.size() == 2; }, 5000));
        // Stopped eager plugin: reload() brings it right back so its hotkeys work again.
        f.host->stop(spec.id);
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 2 && f.host->state(spec.id).status == Host::State::Status::Ready; }, 5000));
        f.host->reload(spec.id);
        QVERIFY(QTest::qWaitFor([&] { return f.startedPids.size() == 3 && f.host->state(spec.id).status == Host::State::Status::Running; }, 5000));
    }

    void settingsRequestStartsResidentAndCoalescesDuringInitialize()
    {
        int sent = 0;
        int replies = 0;
        Fixture f;
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        spec.args = {u"--slow-initialize"_s, u"100"_s};
        spec.runtimeExtra = {{u"timeoutMs"_s, 1000}, {u"idleExitSec"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->setDeveloperMode(true);
        QObject::connect(f.host.get(), &Host::traced, f.host.get(), [&](const QString&, const QString& direction,
            const QString&, const QString& detail, int) {
            if (direction == u"→" && detail.contains(u"\"method\":\"showSettings\""_s))
                ++sent;
        });
        f.host->requestSettings(spec.id, [&](bool ok, const QString& error) { QVERIFY(ok); QVERIFY(error.isEmpty()); ++replies; });
        f.host->requestSettings(spec.id, [&](bool ok, const QString& error) { QVERIFY(ok); QVERIFY(error.isEmpty()); ++replies; });
        QVERIFY(QTest::qWaitFor([&] { return replies == 2; }, 5000));
        QCOMPARE(f.startedPids.size(), 1u);
        QCOMPARE(sent, 1);
        QVERIFY(f.host->state(spec.id).status == Host::State::Status::Running);
        f.host->requestSettings(spec.id, [&](bool ok, const QString&) { QVERIFY(ok); ++replies; });
        f.host->requestSettings(spec.id, [&](bool ok, const QString&) { QVERIFY(ok); ++replies; });
        QVERIFY(QTest::qWaitFor([&] { return replies == 4; }, 2000));
        QCOMPARE(sent, 3);
        f.host->shutdown(false);
    }

    void settingsRequestStartFailure_data()
    {
        QTest::addColumn<QString>("cause");
        QTest::newRow("disabled") << u"off"_s;
        QTest::newRow("unusable") << u"manifest"_s;
        QTest::newRow("launch-spec") << u"program"_s;
        QTest::newRow("runner-not-found") << u"runner"_s;
    }

    void settingsRequestStartFailure()
    {
        QFETCH(QString, cause);
        int replies = 0;
        QString error;
        Fixture f([&](Host::Options& options) {
            if (cause == u"runner")
                options.runnerExe = options.dataRoot + u"/missing-runner.exe"_s;
        });
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        const QString folder = f.install(spec);
        QVERIFY(!folder.isEmpty());
        if (cause == u"off") {
            f.host->setEnabled(spec.id, false);
        } else if (cause == u"manifest") {
            QVERIFY(writeFile(folder + u"/plugin.json"_s, "invalid manifest"));
            f.host->catalog().scan();
        } else if (cause == u"program") {
            QVERIFY(QFile::remove(folder + u"/fake.exe"_s));
        }
        f.host->requestSettings(spec.id, [&](bool ok, const QString& why) {
            QVERIFY(!ok);
            error = why;
            ++replies;
        });
        QVERIFY(QTest::qWaitFor([&] { return replies == 1; }, 1000));
        QVERIFY(!error.isEmpty());
        if (cause == u"off")
            QCOMPARE(error, u"插件已停用"_s);
        if (cause == u"manifest")
            QCOMPARE(error, f.host->state(spec.id).error);
        QVERIFY(f.startedPids.empty());
    }

    void settingsRequestInitializationFailure_data()
    {
        QTest::addColumn<QString>("option");
        QTest::addColumn<QString>("reason");
        QTest::newRow("rejected") << u"--error-initialize"_s << u"initialize 失败"_s;
        QTest::newRow("timeout") << u"--hang-initialize"_s << u"initialize 没有回应"_s;
        QTest::newRow("crashes") << u"--crash-initialize"_s << u"插件连续崩溃，已停用"_s;
    }

    void settingsRequestReportsRpcError()
    {
        QString error;
        Fixture f;
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        spec.args = {u"--error-settings"_s};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->requestSettings(spec.id, [&](bool ok, const QString& why) { QVERIFY(!ok); error = why; });
        QVERIFY(QTest::qWaitFor([&] { return !error.isEmpty(); }, 5000));
        QCOMPARE(error, u"settings rejected"_s);
        QCOMPARE(f.host->pendingRequestsForTests(spec.id), 0);
    }

    void settingsRequestInitializationFailure()
    {
        QFETCH(QString, option);
        QFETCH(QString, reason);
        int replies = 0;
        QString error;
        Fixture f;
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        // Only the hanging one is to run out of time: a busy PC can take
        // longer than 200 ms to start a process that fails at once.
        spec.runtimeExtra = {{u"timeoutMs"_s, option == u"--hang-initialize"_s ? 200 : 4000}};
        spec.args = {option};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->requestSettings(spec.id, [&](bool ok, const QString& why) { QVERIFY(!ok); error = why; ++replies; });
        QVERIFY2(QTest::qWaitFor([&] { return replies == 1; }, 5000), qPrintable(f.logs.join(u'\n')));
        QVERIFY2(error.contains(reason), qPrintable(error));
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(spec.id).pid == 0; }, 3000));
        const auto starts = f.startedPids.size();
        QTest::qWait(500);
        QCOMPARE(f.startedPids.size(), starts);
        QCOMPARE(replies, 1);
        QCOMPARE(f.host->pendingRequestsForTests(spec.id), 0);
        if (option == u"--crash-initialize") {
            QCOMPARE(starts, 3u);
            QVERIFY(!f.host->requestSettings(spec.id, [&](bool ok, const QString& why) {
                QVERIFY(!ok);
                QCOMPARE(why, u"插件连续崩溃，已停用"_s);
                ++replies;
            }));
            QCOMPARE(replies, 2);
        }
        f.host->shutdown(false);
    }

    void settingsRequestStopLifecycle_data()
    {
        QTest::addColumn<QString>("operation");
        QTest::addColumn<bool>("inflight");
        for (const QString& operation : {u"stop"_s, u"disable"_s, u"reload"_s, u"shutdown"_s}) {
            QTest::newRow(qPrintable(operation + u"-queued")) << operation << false;
            QTest::newRow(qPrintable(operation + u"-inflight")) << operation << true;
        }
    }

    void settingsRequestStopLifecycle()
    {
        QFETCH(QString, operation);
        QFETCH(bool, inflight);
        int replies = 0;
        Fixture f;
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        spec.runtimeExtra = {{u"timeoutMs"_s, 1000}};
        spec.args = {u"--hang-settings"_s, u"--slow-initialize"_s, u"100"_s};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->requestSettings(spec.id, [&](bool ok, const QString& error) {
            QVERIFY(!ok);
            QCOMPARE(error, operation == u"shutdown" ? u"Win顺 正在退出"_s : u"插件已停止"_s);
            ++replies;
        });
        if (inflight)
            QVERIFY(QTest::qWaitFor([&] { return f.host->state(spec.id).status == Host::State::Status::Running; }, 5000));
        if (operation == u"stop")
            f.host->stop(spec.id);
        else if (operation == u"disable")
            f.host->setEnabled(spec.id, false);
        else if (operation == u"reload")
            f.host->reload(spec.id);
        else
            f.host->shutdown(false);
        QCOMPARE(replies, 1);
        QTest::qWait(1100);
        QCOMPARE(replies, 1);
        f.host->shutdown(false);
    }

    void settingsRequestRecovers_data()
    {
        QTest::addColumn<QString>("transition");
        QTest::newRow("plugin-backoff") << u"plugin"_s;
        QTest::newRow("runner-backoff") << u"runner"_s;
        QTest::newRow("shutting-down") << u"shutdown"_s;
        QTest::newRow("idle-exited") << u"idle"_s;
    }

    void settingsRequestRecovers()
    {
        QFETCH(QString, transition);
        int replies = 0;
        Fixture f;
        f.host->setBackoffScale(0.2);
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        spec.runtimeExtra = {{u"timeoutMs"_s, 1000}, {u"idleExitSec"_s, transition == u"idle" ? 1 : 0}};
        if (transition == u"plugin")
            spec.args = {u"--crash"_s, u"1"_s};
        if (transition == u"shutdown")
            spec.args = {u"--slow-shutdown"_s, u"100"_s};
        QVERIFY(!f.install(spec).isEmpty());
        auto reply = [&](bool ok, const QString& error) { QVERIFY2(ok, qPrintable(error)); ++replies; };
        f.host->requestSettings(spec.id, reply);
        QVERIFY(QTest::qWaitFor([&] { return replies == 1; }, 5000));
        if (transition == u"plugin") {
            QVERIFY(f.host->query(u"fk crash"_s, Scope::All, 1));
            QVERIFY(QTest::qWaitFor([&] { return f.host->state(spec.id).status == Host::State::Status::Backoff; }, 5000));
        } else if (transition == u"runner") {
            Spec other = spec;
            other.id = u"test.other"_s;
            QVERIFY(!f.install(other).isEmpty());
            const DWORD pid = static_cast<DWORD>(f.host->runnerFacts().value(u"pid"_s).toDouble());
            const HANDLE runner = ::OpenProcess(PROCESS_TERMINATE, FALSE, pid);
            QVERIFY(runner);
            const bool ended = ::TerminateProcess(runner, 9);
            ::CloseHandle(runner);
            QVERIFY(ended);
            QVERIFY(QTest::qWaitFor([&] { return !f.exitCodes.empty(); }, 3000));
            spec.id = other.id;
        } else if (transition == u"shutdown") {
            f.host->stop(spec.id);
        } else {
            QVERIFY(QTest::qWaitFor([&] { return !f.exitCodes.empty(); }, 3000));
        }
        f.host->requestSettings(spec.id, reply);
        QVERIFY2(QTest::qWaitFor([&] { return replies == 2; }, 5000), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.startedPids.size(), 2u);
        f.host->shutdown(false);
    }

    void settingsRequestLateReplyAndEmptyCallback()
    {
        int replies = 0;
        int lateReplies = 0;
        Fixture f;
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        spec.runtimeExtra = {{u"timeoutMs"_s, 200}, {u"idleExitSec"_s, 0}};
        spec.args = {u"--slow-settings"_s, u"500"_s};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->setDeveloperMode(true);
        QObject::connect(f.host.get(), &Host::traced, f.host.get(), [&](const QString&, const QString& direction,
            const QString&, const QString& detail, int) {
            if (direction == u"←" && parseObject(detail.toUtf8()).value(u"result"_s) == QJsonObject {})
                ++lateReplies;
        });
        f.host->requestSettings(spec.id, [&](bool ok, const QString& error) {
            QVERIFY(!ok);
            QCOMPARE(error, u"设置请求超时"_s);
            ++replies;
        });
        QVERIFY(QTest::qWaitFor([&] { return replies == 1; }, 5000));
        QCOMPARE(f.host->pendingRequestsForTests(spec.id), 0);
        QVERIFY(QTest::qWaitFor([&] { return lateReplies == 1; }, 1500));
        QCOMPARE(replies, 1);
        QVERIFY(f.host->request(spec.id, u"showSettings"_s, {}, {}));
        QCOMPARE(f.host->pendingRequestsForTests(spec.id), 1);
        QVERIFY(QTest::qWaitFor([&] { return f.host->pendingRequestsForTests(spec.id) == 0; }, 1000));
        QVERIFY(QTest::qWaitFor([&] { return lateReplies == 2; }, 1500));
        QCOMPARE(replies, 1);
        f.host->shutdown(false);
    }

    void settingsRequestKeepsResidentUntilReply()
    {
        int replies = 0;
        Fixture f;
        Spec spec;
        spec.permissions = {u"ui"_s};
        spec.extra = {{u"settingsWindow"_s, true}};
        spec.runtimeExtra = {{u"timeoutMs"_s, 3000}, {u"idleExitSec"_s, 1}};
        spec.args = {u"--slow-settings"_s, u"1500"_s};
        QVERIFY(!f.install(spec).isEmpty());
        f.host->requestSettings(spec.id, [&](bool ok, const QString& error) { QVERIFY2(ok, qPrintable(error)); ++replies; });
        QVERIFY(QTest::qWaitFor([&] { return replies == 1; }, 5000));
        QVERIFY(f.exitCodes.empty());
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 1; }, 3000));
        QCOMPARE(f.startedPids.size(), 1u);
        f.host->shutdown(false);
    }

    void eagerReenabledWhileItsPreviousProcessIsExiting()
    {
        Fixture f;
        Spec spec;
        spec.runtimeExtra = {{u"start"_s, u"eager"_s}, {u"idleExitSec"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(spec.id).status == Host::State::Status::Running; }, 5000));
        f.host->setEnabled(spec.id, false);
        f.host->setEnabled(spec.id, true); // the shutdown response has not arrived yet
        QVERIFY2(QTest::qWaitFor([&] { return f.startedPids.size() == 2
            && f.host->state(spec.id).status == Host::State::Status::Running; }, 5000), qPrintable(f.logs.join(u'\n')));
    }

    void eagerWaitsForConsentAndShutdownCancelsQueuedStart()
    {
        Fixture f;
        Spec spec;
        spec.permissions = {u"notifications"_s};
        spec.runtimeExtra = {{u"start"_s, u"eager"_s}};
        QVERIFY(!f.install(spec).isEmpty());
        QCoreApplication::processEvents();
        QVERIFY(f.startedPids.empty());
        f.host->catalog().setConfirmed({{spec.id, spec.permissions}});
        QVERIFY(QTest::qWaitFor([&] { return !f.startedPids.empty(); }, 5000));

        Fixture stopped;
        spec.permissions.clear();
        QVERIFY(!stopped.install(spec).isEmpty());
        stopped.host->shutdown(false);
        QCoreApplication::processEvents();
        stopped.host->preload();
        QVERIFY(stopped.startedPids.empty());
    }

    void idleExit()
    {
        Fixture f;
        Spec spec;
        spec.runtimeExtra = {{u"idleExitSec"_s, 1}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 1; }, 5000));
        QCOMPARE(f.exitCodes[0], 0u); // it answered shutdown and left by itself
        QVERIFY(f.restarts.empty());
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Ready);
        // Needed again: back.
        QVERIFY(f.host->query(u"fk y"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QCOMPARE(f.startedPids.size(), 2u);
    }

    // A plugin with a window of its own on screen (the JSON window, the models
    // one: its own Qt, not the host's) is being used: idle seconds must not
    // close what is open, unsaved edits with it.
    void idleExitWaitsForItsOwnWindow()
    {
        Fixture f;
        Spec spec;
        spec.runtimeExtra = {{u"idleExitSec"_s, 1}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        bool shown = true;
        f.host->setOwnWindowQuery([&shown](quint32) { return shown; });
        QTest::qWait(2500); // more than two idle timeouts
        QVERIFY(f.exitCodes.empty());
        QCOMPARE(f.host->state(u"test.fake"_s).status, Host::State::Status::Running);
        shown = false; // the window closed: the next timeout lets it go
        QVERIFY(QTest::qWaitFor([&] { return f.exitCodes.size() == 1; }, 5000));
    }

    void residentCap()
    {
        Fixture f;
        // Two resident plugins, a cap of one: the older goes.
        Host::Options options = f.host->options();
        options.maxResident = 1;
        f.host = std::make_unique<Host>(options);
        f.host->setBackoffScale(0.01);
        std::vector<quint32> pids;
        QObject::connect(f.host.get(), &Host::processStarted, [&](const QString&, quint32 pid) { pids.push_back(pid); });
        int exits = 0;
        QObject::connect(f.host.get(), &Host::processExited, [&](const QString&, quint32) { ++exits; });
        Spec a;
        a.id = u"test.a"_s;
        a.keywords = {u"aa"_s};
        Spec b;
        b.id = u"test.b"_s;
        b.keywords = {u"bb"_s};
        QVERIFY(!f.install(a).isEmpty());
        QVERIFY(!f.install(b).isEmpty());
        QVERIFY(f.host->query(u"aa x"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.a"_s).status == Host::State::Status::Running && f.host->state(u"test.a"_s).pid != 0; }, 5000));
        QTest::qWait(50);
        QVERIFY(f.host->query(u"bb x"_s, Scope::All, 2));
        QVERIFY(QTest::qWaitFor([&] { return exits == 1 && pids.size() == 2; }, 5000));
        QVERIFY(processGone(pids[0], 3000));
        QCOMPARE(f.host->state(u"test.a"_s).status, Host::State::Status::Ready);
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.b"_s).status == Host::State::Status::Running; }, 5000));
    }

    // GitHub #252: the cap is the user's; 0 lifts it, and a change counts
    // from the next start on (setMaxResident), nothing running stopped for it.
    void residentCapLifted()
    {
        Fixture f;
        Host::Options options = f.host->options();
        options.maxResident = 1;
        f.host = std::make_unique<Host>(options);
        f.host->setBackoffScale(0.01);
        int exits = 0;
        QObject::connect(f.host.get(), &Host::processExited, [&](const QString&, quint32) { ++exits; });
        Spec a;
        a.id = u"test.a"_s;
        a.keywords = {u"aa"_s};
        Spec b;
        b.id = u"test.b"_s;
        b.keywords = {u"bb"_s};
        QVERIFY(!f.install(a).isEmpty());
        QVERIFY(!f.install(b).isEmpty());
        f.host->setMaxResident(0); // 不限, before anything started
        QVERIFY(f.host->query(u"aa x"_s, Scope::All, 1));
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.a"_s).status == Host::State::Status::Running; }, 5000));
        QTest::qWait(50);
        QVERIFY(f.host->query(u"bb x"_s, Scope::All, 2));
        QVERIFY(QTest::qWaitFor([&] { return f.host->state(u"test.b"_s).status == Host::State::Status::Running; }, 5000));
        QTest::qWait(300);
        QCOMPARE(exits, 0); // both stay
        QCOMPARE(f.host->state(u"test.a"_s).status, Host::State::Status::Running);
        // Capped again at one: the next start is what applies it (the two running are left alone until then).
        f.host->setMaxResident(1);
        QTest::qWait(200);
        QCOMPARE(exits, 0);
        QCOMPARE(f.host->state(u"test.a"_s).status, Host::State::Status::Running);
        QCOMPARE(f.host->state(u"test.b"_s).status, Host::State::Status::Running);
    }

    // ---- encodings -------------------------------------------------------------
    void encodingOem()
    {
        // The plugin writes "中文结果 Résumé <query>" in the OEM code page (as
        // Windows PowerShell 5.1 does when redirected). What survives depends
        // on that code page: all of it on a Chinese system (936), the Latin
        // part on an English one (437, where the Chinese becomes "?"); the
        // expectation is computed the same way.
        const QString written = u"中文结果 Résumé 查"_s;
        const std::wstring wide = written.toStdWString();
        const int bytes = ::WideCharToMultiByte(CP_OEMCP, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        std::string oem(static_cast<std::size_t>(bytes), '\0');
        ::WideCharToMultiByte(CP_OEMCP, 0, wide.data(), static_cast<int>(wide.size()), oem.data(), bytes, nullptr, nullptr);
        const int chars = ::MultiByteToWideChar(CP_OEMCP, 0, oem.data(), bytes, nullptr, 0);
        std::wstring back(static_cast<std::size_t>(chars), L'\0');
        ::MultiByteToWideChar(CP_OEMCP, 0, oem.data(), bytes, back.data(), chars);
        const QString expected = QString::fromStdWString(back);
        qInfo() << "OEM code page" << ::GetOEMCP() << "gives back" << expected;
        QVERIFY(expected.contains(u"Résumé"_s));

        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--gbk"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}, {u"encoding"_s, u"oem"_s}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk 查"_s, Scope::All, 1));
        QVERIFY(f.waitFinal(1));
        QCOMPARE(f.finalFor(1)->items[0].title, expected);
        // Without `oem`, the same bytes are taken as UTF-8 and come out wrong.
        Spec wrong = spec;
        wrong.id = u"test.wrong"_s;
        wrong.keywords = {u"wr"_s};
        wrong.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(wrong).isEmpty());
        QVERIFY(f.host->query(u"wr 查"_s, Scope::All, 2));
        QVERIFY(f.waitFinal(2));
        QVERIFY(f.finalFor(2)->items[0].title != expected);
        // UTF-8 is the default and round-trips Chinese.
        Spec utf = spec;
        utf.id = u"test.utf"_s;
        utf.keywords = {u"ut"_s};
        utf.args.clear();
        utf.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(utf).isEmpty());
        QVERIFY(f.host->query(u"ut 中文查询"_s, Scope::All, 3));
        QVERIFY(f.waitFinal(3));
        QCOMPARE(f.finalFor(3)->items[0].title, u"once: 中文查询"_s);
    }

    void stderrAnsi()
    {
        // A plugin whose stderr is in the ANSI code page (a batch file's echo, a
        // PowerShell parse error, Qt's default message handler) is not UTF-8.
        // The runner puts that stderr into a JSON control line, which the host
        // drops when it is not valid: the stderr line and the exit with it,
        // so the failure never came. It must come, with the text readable.
        const std::wstring wide = u"something went wrong: Résumé 出错了"_s.toStdWString();
        const int bytes = ::WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        std::string ansi(static_cast<std::size_t>(bytes), '\0');
        ::WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), ansi.data(), bytes, nullptr, nullptr);
        const int chars = ::MultiByteToWideChar(CP_ACP, 0, ansi.data(), bytes, nullptr, 0);
        std::wstring back(static_cast<std::size_t>(chars), L'\0');
        ::MultiByteToWideChar(CP_ACP, 0, ansi.data(), bytes, back.data(), chars);
        const QString expected = QString::fromStdWString(back);
        qInfo() << "ANSI code page" << ::GetACP() << "gives back" << expected;

        Fixture f;
        Spec spec;
        spec.mode = u"once"_s;
        spec.role = u"--once"_s;
        spec.args = {u"--fail-ansi"_s};
        spec.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(spec).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY(f.waitFailure(1));
        const QString failure = f.failureOf(1);
        QVERIFY2(failure.contains(u"退出码 3"_s), qPrintable(failure));
        QVERIFY2(failure.contains(expected), qPrintable(failure));
        QVERIFY2(!failure.contains(QChar(0xFFFD)) || expected.contains(QChar(0xFFFD)), qPrintable(failure));
    }

    // ---- the job and the permissions ---------------------------------------------
    // The facts a --probe plugin reports about its process. Run without
    // elevation, these are what the runner does itself; elevated, they
    // show the plugin never got Win顺's rights.
    void jobsAndPermissions()
    {
        if (!elevated())
            QSKIP("needs elevation: run tst_plugin as administrator for this group");
        Fixture f;
        ::SetEnvironmentVariableW(L"PLUGIN_TEST_PARENT_MARK", L"1");
        const QString explorerSession = explorerAuthId();
        QVERIFY(!explorerSession.isEmpty());

        // The runner itself: Explorer's token.
        Spec plain;
        plain.mode = u"once"_s;
        plain.role = u"--probe"_s;
        plain.runtimeExtra = {{u"debounceMs"_s, 0}, {u"memoryMB"_s, 256}};
        QVERIFY(!f.install(plain).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QCOMPARE(f.host->tokenSource(), Runner::TokenSource::Explorer);
        const QJsonObject runner = f.host->runnerFacts();
        qInfo() << "runner:" << QJsonDocument(runner).toJson(QJsonDocument::Compact).constData();
        QCOMPARE(runner.value(u"integrity"_s).toInt(), 8192);
        QCOMPARE(runner.value(u"elevated"_s).toBool(true), false);
        QCOMPARE(runner.value(u"admins"_s).toString(), u"deny-only"_s);
        QCOMPARE(runner.value(u"authId"_s).toString(), explorerSession);
        QVERIFY(!runner.value(u"noRemoteImages"_s).toBool()); // Win顺 on a network share still starts its in-process plugins
        QVERIFY(runner.value(u"inJob"_s).toBool());
        QCOMPARE(runner.value(u"jobActiveProcessLimit"_s).toInt(), 0); // the runner's job limits nothing but ends it

        // A plugin with no permissions: the user's normal rights, a job that
        // ends it with Win顺 and holds its memory, and nothing else (its
        // permissions say what it does; Windows does not hold it to them).
        QJsonObject facts = f.finalFor(1)->items[0].data.toObject();
        qInfo() << "plugin (normal, no permissions):" << QJsonDocument(facts).toJson(QJsonDocument::Compact).constData();
        QCOMPARE(facts.value(u"integrity"_s).toInt(), 8192);
        QCOMPARE(facts.value(u"elevated"_s).toBool(true), false);
        QCOMPARE(facts.value(u"admins"_s).toString(), u"deny-only"_s);
        QCOMPARE(facts.value(u"authId"_s).toString(), explorerSession);
        QVERIFY(facts.value(u"inJob"_s).toBool());
        QVERIFY(facts.value(u"jobKillOnClose"_s).toBool());
        QCOMPARE(facts.value(u"jobActiveProcessLimit"_s).toInt(), 0);
        QCOMPARE(facts.value(u"jobMemoryMB"_s).toInt(), 256);
        QCOMPARE(facts.value(u"jobUiRestrictions"_s).toInt(-1), 0);
        QVERIFY(!facts.value(u"extensionPointsDisabled"_s).toBool());
        QVERIFY(!facts.value(u"noRemoteImages"_s).toBool());
        QVERIFY(!facts.value(u"consoleWindow"_s).toBool());
        QVERIFY(!facts.value(u"parentEnvLeaked"_s).toBool());
        QVERIFY(facts.value(u"spawnOk"_s).toBool());
        QVERIFY(facts.value(u"spawnedInJob"_s).toBool()); // the child ends with it too
        QJsonArray writes = facts.value(u"writes"_s).toArray();
        QCOMPARE(writes.size(), 3);
        QVERIFY(writes[0].toObject().value(u"ok"_s).toBool()); // its data folder
        QVERIFY(writes[1].toObject().value(u"ok"_s).toBool()); // the user's profile: medium integrity may
        QVERIFY(writes[2].toObject().value(u"ok"_s).toBool()); // TEMP

        // Strict: low integrity, its data folder writable, the profile not;
        // held to its permissions (none: no child process, no clipboard).
        Spec strict = plain;
        strict.id = u"test.strict"_s;
        strict.keywords = {u"st"_s};
        strict.runtimeExtra.insert(u"sandbox"_s, u"strict"_s);
        QVERIFY(!f.install(strict).isEmpty());
        QVERIFY(f.host->query(u"st x"_s, Scope::All, 3));
        QVERIFY2(f.waitFinal(3), qPrintable(f.logs.join(u'\n')));
        facts = f.finalFor(3)->items[0].data.toObject();
        qInfo() << "plugin (strict):" << QJsonDocument(facts).toJson(QJsonDocument::Compact).constData();
        QCOMPARE(facts.value(u"integrity"_s).toInt(), 4096);
        QCOMPARE(facts.value(u"elevated"_s).toBool(true), false);
        QCOMPARE(facts.value(u"admins"_s).toString(), u"deny-only"_s);
        QCOMPARE(facts.value(u"authId"_s).toString(), explorerSession);
        QVERIFY(facts.value(u"extensionPointsDisabled"_s).toBool());
        QVERIFY(facts.value(u"noRemoteImages"_s).toBool());
        QVERIFY(facts.value(u"noLowLabelImages"_s).toBool());
        QVERIFY(!facts.value(u"dynamicCodeProhibited"_s).toBool()); // interpreters need it
        QCOMPARE(facts.value(u"jobActiveProcessLimit"_s).toInt(), 1);
        QCOMPARE(facts.value(u"spawnError"_s).toInt(), 1816); // ERROR_NOT_ENOUGH_QUOTA: ActiveProcessLimit
        const int ui = facts.value(u"jobUiRestrictions"_s).toInt();
        QVERIFY((ui & JOB_OBJECT_UILIMIT_READCLIPBOARD) && (ui & JOB_OBJECT_UILIMIT_WRITECLIPBOARD) && (ui & JOB_OBJECT_UILIMIT_DESKTOP));
        writes = facts.value(u"writes"_s).toArray();
        QCOMPARE(writes.size(), 3);
        QVERIFY2(writes[0].toObject().value(u"ok"_s).toBool(), "the low-labelled data folder");
        QCOMPARE(writes[1].toObject().value(u"ok"_s).toBool(true), false);
        QCOMPARE(writes[1].toObject().value(u"error"_s).toInt(), 5);
        // TEMP: the user's would refuse low integrity (the OCR index upgrade
        // failed with "unable to open database file"); its own in the data folder.
        QVERIFY2(writes[2].toObject().value(u"ok"_s).toBool(), qPrintable(writes[2].toObject().value(u"dir"_s).toString()));
        f.host->shutdown();
    }

    // The job's limits are the runner's doing and show without elevation too
    // (the token is then the test's own): a normal plugin's job ends it with
    // Win顺 and holds its memory, nothing else; a strict one's holds it to
    // its permissions, with the mitigations.
    void jobLimitsUnelevatedToo()
    {
        Fixture f;
        Spec plain;
        plain.mode = u"once"_s;
        plain.role = u"--probe"_s;
        plain.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(plain).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QJsonObject facts = f.finalFor(1)->items[0].data.toObject();
        QVERIFY(facts.value(u"inJob"_s).toBool());
        QVERIFY(facts.value(u"jobKillOnClose"_s).toBool());
        QCOMPARE(facts.value(u"jobActiveProcessLimit"_s).toInt(), 0);
        QCOMPARE(facts.value(u"jobMemoryMB"_s).toInt(), 512);
        QCOMPARE(facts.value(u"jobUiRestrictions"_s).toInt(-1), 0);
        QVERIFY(!facts.value(u"extensionPointsDisabled"_s).toBool());
        QVERIFY(!facts.value(u"noRemoteImages"_s).toBool());
        QVERIFY(facts.value(u"spawnOk"_s).toBool());
        QVERIFY(facts.value(u"spawnedInJob"_s).toBool());
        QVERIFY(!facts.value(u"consoleWindow"_s).toBool());
        QVERIFY(facts.value(u"wsEnv"_s).toArray().contains(u"WS_QUERY"_s));
        QCOMPARE(facts.value(u"elevated"_s).toBool(true), false); // never, whatever the test's own token
        const QJsonObject runner = f.host->runnerFacts();
        QVERIFY(!runner.value(u"noRemoteImages"_s).toBool());
        QVERIFY(runner.value(u"inJob"_s).toBool());

        Spec strict = plain;
        strict.id = u"test.strict"_s;
        strict.keywords = {u"st"_s};
        strict.runtimeExtra.insert(u"sandbox"_s, u"strict"_s);
        QVERIFY(!f.install(strict).isEmpty());
        QVERIFY(f.host->query(u"st x"_s, Scope::All, 2));
        QVERIFY2(f.waitFinal(2), qPrintable(f.logs.join(u'\n')));
        facts = f.finalFor(2)->items[0].data.toObject();
        QCOMPARE(facts.value(u"integrity"_s).toInt(), 4096);
        QCOMPARE(facts.value(u"jobActiveProcessLimit"_s).toInt(), 1);
        QCOMPARE(facts.value(u"spawnError"_s).toInt(), 1816);
        QCOMPARE(facts.value(u"clipRead"_s).toBool(true), false);
        QVERIFY(facts.value(u"jobUiRestrictions"_s).toInt() & JOB_OBJECT_UILIMIT_DESKTOP);
        QVERIFY(facts.value(u"extensionPointsDisabled"_s).toBool());
        QVERIFY(facts.value(u"noRemoteImages"_s).toBool());
        QVERIFY(!facts.value(u"dynamicCodeProhibited"_s).toBool());
    }

    // GitHub #584: with User Account Control off, or signed in as the
    // built-in Administrator, the desktop and every window run as
    // administrator and the user has no token below it. Plugins cut down to
    // medium there could not watch or type into any window (mouse gestures
    // let every press through), so the runner gets Win顺's own token. Only
    // then: an administrator's token with a limited twin (UAC's "run as
    // administrator") still means Explorer's, or ours cut down.
    void onlyTokenIsAdministrators()
    {
        QVERIFY(sandbox::onlyTokenIsAdministrators(true, TokenElevationTypeDefault));
        QVERIFY(!sandbox::onlyTokenIsAdministrators(true, TokenElevationTypeFull));
        QVERIFY(!sandbox::onlyTokenIsAdministrators(false, TokenElevationTypeLimited));
        QVERIFY(!sandbox::onlyTokenIsAdministrators(false, TokenElevationTypeDefault)); // a standard user

        // This process's token, and Explorer's kind of it: read as Windows tells them.
        HANDLE own = nullptr;
        QVERIFY(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &own));
        TOKEN_ELEVATION_TYPE type {};
        DWORD size = 0;
        QVERIFY(::GetTokenInformation(own, TokenElevationType, &type, sizeof type, &size));
        const bool only = sandbox::onlyTokenIsAdministrators(own);
        ::CloseHandle(own);
        QCOMPARE(only, elevated() && type == TokenElevationTypeDefault);
        if (only) {
            // Such a PC: the runner is started as we are, never cut down.
            Fixture f;
            Spec spec;
            QVERIFY(!f.install(spec).isEmpty());
            QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
            QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
            QCOMPARE(f.host->tokenSource(), Runner::TokenSource::Administrator);
            QCOMPARE(f.host->runnerFacts().value(u"elevated"_s).toBool(false), true);
        }
    }

    // GitHub #435: on Windows 10 any UI restriction of a job keeps a process
    // in it from every clipboard data another program put there, so a plugin
    // allowed to read the clipboard gets none there (measured: 19045 refuses,
    // 26200 only with UILIMIT_HANDLES); the rest stays.
    void uiRestrictionsLeaveTheClipboardReadable()
    {
        constexpr DWORD everyUiLimit = JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS
            | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS;
        constexpr unsigned win10 = 19045, win11 = 26200, before = sandbox::kUiLimitsKeepClipboardBuild - 1;
        constexpr DWORD all = everyUiLimit | JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_HANDLES;
        QCOMPARE(sandbox::uiRestrictions({}, win11), all);
        QCOMPARE(sandbox::uiRestrictions({}, win10), all); // no clipboard: as ever

        sandbox::JobLimits reader;
        reader.clipboardRead = true;
        QCOMPARE(sandbox::uiRestrictions(reader, win11), everyUiLimit | JOB_OBJECT_UILIMIT_WRITECLIPBOARD);
        QCOMPARE(sandbox::uiRestrictions(reader, sandbox::kUiLimitsKeepClipboardBuild), everyUiLimit | JOB_OBJECT_UILIMIT_WRITECLIPBOARD);
        QCOMPARE(sandbox::uiRestrictions(reader, before), DWORD(0));
        QCOMPARE(sandbox::uiRestrictions(reader, win10), DWORD(0));
        QCOMPARE(sandbox::uiRestrictions(reader, 17763), DWORD(0)); // 1809, the oldest Win顺 runs on
        QCOMPARE(sandbox::uiRestrictions(reader, 0), DWORD(0)); // build unknown: the clipboard works

        sandbox::JobLimits writer; // writing is ours to put there: not affected
        writer.clipboardWrite = true;
        QCOMPARE(sandbox::uiRestrictions(writer, win10), everyUiLimit | JOB_OBJECT_UILIMIT_READCLIPBOARD);

        sandbox::JobLimits ui = reader;
        ui.ui = true;
        QCOMPARE(sandbox::uiRestrictions(ui, win11), DWORD(JOB_OBJECT_UILIMIT_WRITECLIPBOARD));
        QCOMPARE(sandbox::uiRestrictions(ui, win10), DWORD(0));
        QVERIFY(sandbox::windowsBuild() >= 17763);
    }

    // GitHub #435 end to end: a plugin allowed to read the clipboard, run
    // through the real host and runner, reads files another program copied
    // and renders only when asked (as Explorer does). The files are this
    // test's, marked so no clipboard history or monitor keeps them; the
    // clipboard's text is put back after.
    void clipboardReaderReadsAnotherProgramsFiles()
    {
        static int rendered = 0;
        static std::wstring path;
        rendered = 0;
        path = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
        const WNDPROC proc = [](HWND window, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (message == WM_RENDERFORMAT && wParam == CF_HDROP) {
                ++rendered;
                const SIZE_T size = sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t);
                if (const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size)) {
                    auto* drop = static_cast<DROPFILES*>(::GlobalLock(memory));
                    drop->pFiles = sizeof(DROPFILES);
                    drop->fWide = TRUE;
                    std::memcpy(drop + 1, path.c_str(), path.size() * sizeof(wchar_t));
                    ::GlobalUnlock(memory);
                    if (!::SetClipboardData(CF_HDROP, memory))
                        ::GlobalFree(memory);
                }
                return 0;
            }
            if (message == WM_RENDERALLFORMATS)
                return 0; // nothing kept once the test is done
            return ::DefWindowProcW(window, message, wParam, lParam);
        };
        WNDCLASSW type {};
        type.lpfnWndProc = proc;
        type.hInstance = ::GetModuleHandleW(nullptr);
        type.lpszClassName = L"tst_plugin.ClipboardOwner";
        QVERIFY(::RegisterClassW(&type));
        const HWND owner = ::CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
        QVERIFY(owner);
        const auto open = [owner] {
            for (int i = 0; i < 50; ++i) {
                if (::OpenClipboard(owner))
                    return true;
                ::Sleep(20);
            }
            return false;
        };
        const auto putMarks = [] {
            for (const wchar_t* name : {L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard"}) {
                if (const HGLOBAL zero = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD)); zero && !::SetClipboardData(::RegisterClipboardFormatW(name), zero))
                    ::GlobalFree(zero);
            }
        };
        std::optional<std::wstring> savedText;
        QVERIFY(open());
        if (const HANDLE h = ::GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* text = static_cast<const wchar_t*>(::GlobalLock(h))) {
                savedText = std::wstring(text, ::wcsnlen(text, ::GlobalSize(h) / sizeof(wchar_t)));
                ::GlobalUnlock(h);
            }
        }
        ::EmptyClipboard();
        ::SetClipboardData(CF_HDROP, nullptr); // first, so the probe reads it: rendered when asked
        putMarks();
        ::CloseClipboard();
        const auto restore = qScopeGuard([&] {
            if (open()) {
                ::EmptyClipboard();
                putMarks();
                if (savedText) {
                    const SIZE_T size = (savedText->size() + 1) * sizeof(wchar_t);
                    if (const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, size)) {
                        std::memcpy(::GlobalLock(memory), savedText->c_str(), size);
                        ::GlobalUnlock(memory);
                        if (!::SetClipboardData(CF_UNICODETEXT, memory))
                            ::GlobalFree(memory);
                    }
                }
                ::CloseClipboard();
            }
            ::DestroyWindow(owner);
            ::UnregisterClassW(type.lpszClassName, type.hInstance);
        });

        Fixture f;
        Spec reader;
        reader.mode = u"once"_s;
        reader.role = u"--probe"_s;
        reader.permissions = {u"clipboard:read"_s};
        reader.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(reader).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        const QJsonObject facts = f.finalFor(1)->items[0].data.toObject();
        qInfo() << "plugin (clipboard:read) on build" << sandbox::windowsBuild() << ":"
                << QJsonDocument(facts).toJson(QJsonDocument::Compact).constData();
        QCOMPARE(facts.value(u"jobUiRestrictions"_s).toInt(-1), 0); // a normal plugin's job has none
        QVERIFY2(facts.value(u"clipRead"_s).toBool(), qPrintable(u"error %1"_s.arg(facts.value(u"clipError"_s).toInt())));
        QVERIFY2(facts.value(u"clipHash"_s).toString().startsWith(u"%1:"_s.arg(CF_HDROP)), qPrintable(facts.value(u"clipHash"_s).toString()));
        QCOMPARE(rendered, 1);
        f.host->shutdown();
    }

    // #164: run through the production host/runner, not preview-only QML.
    // A strict plugin with `ui` keeps them too (the rest of its mitigations stay).
    void uiPluginKeepsInputMethodExtensions()
    {
        Fixture f;
        Spec ui;
        ui.mode = u"once"_s;
        ui.role = u"--probe"_s;
        ui.permissions = {u"ui"_s};
        ui.runtimeExtra = {{u"debounceMs"_s, 0}};
        QVERIFY(!f.install(ui).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        QJsonObject facts = f.finalFor(1)->items[0].data.toObject();
        QVERIFY2(!facts.value(u"extensionPointsDisabled"_s).toBool(), "UI plugins must allow legacy input methods");

        Spec strict = ui;
        strict.id = u"test.strict"_s;
        strict.keywords = {u"st"_s};
        strict.runtimeExtra.insert(u"sandbox"_s, u"strict"_s);
        QVERIFY(!f.install(strict).isEmpty());
        QVERIFY(f.host->query(u"st x"_s, Scope::All, 2));
        QVERIFY2(f.waitFinal(2), qPrintable(f.logs.join(u'\n')));
        facts = f.finalFor(2)->items[0].data.toObject();
        QVERIFY2(!facts.value(u"extensionPointsDisabled"_s).toBool(), "UI plugins must allow legacy input methods");
        QVERIFY(facts.value(u"noRemoteImages"_s).toBool());
        QVERIFY(facts.value(u"noLowLabelImages"_s).toBool());
        QCOMPARE(facts.value(u"spawnError"_s).toInt(), 1816); // UI alone does not grant child processes
    }

    // GitHub #647: the shortcut recorded beside 截图 on the plugin's card
    // opened the search box with "cap " typed. A command may now say which of
    // its items that shortcut runs at once; the screenshot's starts a capture.
    void commandShortcutRunsAnItem()
    {
        QString error;
        const auto capture = Manifest::load(
            QDir(QString::fromUtf8(WINSHUN_TEST_PLUGINS)).filePath(u"../../src/capture-plugin/package/plugin.json"_s), &error);
        QVERIFY2(capture, qPrintable(error));
        QCOMPARE(capture->commands.first().id, u"capture"_s);
        QCOMPARE(capture->commands.first().shortcutRuns, u"start"_s);

        // Not said: the shortcut opens the search box, as before.
        const auto plain = Manifest::parse(
            R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(plain && plain->commands.first().shortcutRuns.isEmpty(), qPrintable(error));
        // Running an item takes a plugin process to run it.
        QVERIFY(!Manifest::parse(
            R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","shortcutRuns":"go","run":{"folder":"C:\\"}}]})",
            &error));
        QVERIFY2(error.contains(u"commands[0].shortcutRuns 需要插件进程"_s), qPrintable(error));
    }

    // GitHub #725: translate's shortcuts take the words selected in front
    // along; other commands' do not unless they say so.
    void commandShortcutTakesSelection()
    {
        QString error;
        const auto translate = Manifest::load(
            QDir(QString::fromUtf8(WINSHUN_TEST_PLUGINS)).filePath(u"../../src/translate-plugin/package/plugin.json"_s), &error);
        QVERIFY2(translate, qPrintable(error));
        for (const Command& command : translate->commands)
            QVERIFY2(command.shortcutTakesSelection, qPrintable(command.id));
        const auto plain = Manifest::parse(
            R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","run":{"folder":"C:\\"}}]})", &error);
        QVERIFY2(plain && !plain->commands.first().shortcutTakesSelection, qPrintable(error));
        QVERIFY(!Manifest::parse(
            R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","shortcutTakesSelection":1,"run":{"folder":"C:\\"}}]})",
            &error));
        QVERIFY2(error.contains(u"commands[0].shortcutTakesSelection 要是布尔值"_s), qPrintable(error));
    }

    // GitHub #731: the translate plugin's `dict` says it looks a word up, and
    // the catalog hands it over with the translator.
    void commandWordLookup()
    {
        QString error;
        const auto translate = Manifest::load(
            QDir(QString::fromUtf8(WINSHUN_TEST_PLUGINS)).filePath(u"../../src/translate-plugin/package/plugin.json"_s), &error);
        QVERIFY2(translate, qPrintable(error));
        for (const Command& command : translate->commands)
            QCOMPARE(command.wordLookup, command.id == u"dict"_s);
        QVERIFY(!Manifest::parse(
            R"({"manifest":1,"id":"a.b","name":"X","version":"1","runtime":{"mode":"resident","program":"python","script":"m.py"},"commands":[{"id":"c","keyword":"c","wordLookup":1}]})",
            &error));
        QVERIFY2(error.contains(u"commands[0].wordLookup 要是布尔值"_s), qPrintable(error));
        QVERIFY(!Manifest::parse(
            R"({"manifest":1,"id":"a.b","name":"X","version":"1","commands":[{"id":"c","keyword":"c","wordLookup":true,"run":{"folder":"C:\\"}}]})",
            &error));
        QVERIFY2(error.contains(u"commands[0].wordLookup 需要插件进程"_s), qPrintable(error));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString user = dir.filePath(u"user"_s);
        const QString json = uR"({"manifest":1,"id":"%1","name":"X","version":"1","runtime":{"mode":"resident","program":"python","script":"m.py"},"translate":"tr","commands":[{"id":"tr","keyword":"tr"},{"id":"dict","keyword":"dict"%2}]})"_s;
        QVERIFY(writeFile(user + u"/a.looks/plugin.json"_s, json.arg(u"a.looks"_s, u",\"wordLookup\":true"_s).toUtf8()));
        QVERIFY(writeFile(user + u"/a.plain/plugin.json"_s, json.arg(u"a.plain"_s, QString()).toUtf8()));
        Catalog catalog(user, {});
        catalog.scan();
        const std::vector<Catalog::Translator> found = catalog.translators();
        QCOMPARE(found.size(), 2u);
        for (const Catalog::Translator& t : found)
            QCOMPARE(t.lookupCommandId, t.pluginId == u"a.looks"_s ? u"dict"_s : QString());
    }

    // GitHub #731: what a dictionary's rows say, as lines for a bubble.
    void dictionaryLinesOfRows()
    {
        const auto row = [](const QString& id, const QString& title, const QString& presentation, const QString& partOfSpeech = {}) {
            Item item;
            item.id = id;
            item.title = title;
            item.presentation = presentation;
            item.partOfSpeech = partOfSpeech;
            return item;
        };
        const Items english {row(u"word"_s, u"hello  /həˈləʊ/"_s, u"word"_s), row(u"source-zh"_s, u"ECDICT · 英汉 · MIT"_s, u"heading"_s),
            row(u"definition2"_s, u"【int.】 喂；你好"_s, u"definition"_s), row(u"definition3"_s, u"【n.】 招呼"_s, u"definition"_s),
            row(u"example"_s, u"an example"_s, u"example"_s)};
        QCOMPARE(dictionaryLines(english), (QJsonArray {u"hello  /həˈləʊ/"_s, u"【int.】 喂；你好"_s, u"【n.】 招呼"_s})); // credits and examples are left out

        // A word read several ways: each reading heads its meanings.
        const Items chinese {row(u"word"_s, u"打"_s, u"word"_s), row(u"reading0"_s, u"dǎ"_s, u"heading"_s), row(u"definition2"_s, u"to hit"_s, u"definition"_s),
            row(u"reading1"_s, u"dá"_s, u"heading"_s), row(u"definition4"_s, u"a dozen"_s, u"definition"_s),
            row(u"definition5"_s, u"dozen"_s, u"definition"_s, u"量词"_s)};
        QCOMPARE(dictionaryLines(chinese),
            (QJsonArray {u"打"_s, u"dǎ"_s, u"to hit"_s, u"dá"_s, u"a dozen"_s, u"量词 dozen"_s}));
        // Cut short, a reading with none of its meanings is not left hanging.
        QCOMPARE(dictionaryLines(chinese, 4), (QJsonArray {u"打"_s, u"dǎ"_s, u"to hit"_s}));
        QCOMPARE(dictionaryLines(chinese, 5), (QJsonArray {u"打"_s, u"dǎ"_s, u"to hit"_s, u"dá"_s, u"a dozen"_s}));

        // Nothing to show: not found, not downloaded, only a word, or nothing at all.
        QVERIFY(dictionaryLines({}).isEmpty());
        QVERIFY(dictionaryLines({row(u"none"_s, u"Not in the dictionary"_s, {})}).isEmpty());
        QVERIFY(dictionaryLines({row(u"download"_s, u"Download the dictionary"_s, {})}).isEmpty());
        QVERIFY(dictionaryLines({row(u"word"_s, u"lonely"_s, u"word"_s)}).isEmpty());
        QVERIFY(dictionaryLines({row(u"word"_s, u"w"_s, u"word"_s), row(u"reading0"_s, u"x"_s, u"heading"_s)}).isEmpty());
        // A long meaning is cut.
        const QJsonArray cut = dictionaryLines({row(u"word"_s, u"w"_s, u"word"_s), row(u"d"_s, QString(300, u'x'), u"definition"_s)});
        QCOMPARE(cut.size(), 2);
        QCOMPARE(cut[1].toString().size(), 110);
        QVERIFY(cut[1].toString().endsWith(u'…'));
    }

    // GitHub #731: translate_text can bring the translator's dictionary along.
    void translateTextWithDictionary()
    {
        const auto translate = [](Host& host, const QString& text, bool dictionary) {
            std::optional<QJsonObject> answer;
            translateText(host, text, [&](const QJsonObject& a) { answer = a; }, dictionary);
            return QTest::qWaitFor([&] { return answer.has_value(); }, 10000) ? *answer : QJsonObject {};
        };
        Fixture f;
        Spec spec;
        spec.id = u"b.lookup"_s;
        spec.args = {u"--translate"_s, u"--lookup"_s};
        spec.commands = {QJsonObject {{u"id"_s, u"main"_s}, {u"title"_s, u"翻译"_s}, {u"keyword"_s, u"ot"_s}},
            QJsonObject {{u"id"_s, u"lookup"_s}, {u"title"_s, u"词典"_s}, {u"keyword"_s, u"lk"_s}, {u"wordLookup"_s, true}}};
        spec.extra = {{u"translate"_s, u"main"_s}};
        QVERIFY(!f.install(spec).isEmpty());

        // Not asked for: the translation only, as before.
        const QJsonObject plain = translate(*f.host, u"word"_s, false);
        QCOMPARE(plain.value(u"state"_s), u"ok"_s);
        QCOMPARE(plain.value(u"text"_s), u"T:word"_s);
        QVERIFY(!plain.contains(u"dictionary"_s));

        const QJsonObject asked = translate(*f.host, u"word"_s, true);
        QCOMPARE(asked.value(u"state"_s), u"ok"_s);
        QCOMPARE(asked.value(u"text"_s), u"T:word"_s);
        const QJsonArray lines = asked.value(u"dictionary"_s).toArray();
        QCOMPARE(lines.size(), 4); // the word, the credits and the example left out, three meanings
        QCOMPARE(lines[0].toString(), u"word  /wɜːd/"_s);
        QCOMPARE(lines[1].toString(), u"n. a unit of language"_s);
        QCOMPARE(lines[2].toString(), u"to put into words"_s);
        QVERIFY(lines[3].toString().startsWith(u"CL xxx"_s));
        QCOMPARE(lines[3].toString().size(), 110);

        // A text the dictionary does not have: still the translation.
        const QJsonObject unknown = translate(*f.host, u"unknown"_s, true);
        QCOMPARE(unknown.value(u"state"_s), u"ok"_s);
        QCOMPARE(unknown.value(u"text"_s), u"T:unknown"_s);
        QVERIFY(!unknown.contains(u"dictionary"_s));
    }

    void captureManifestAllowsRecordingWorker()
    {
        QFile file(QDir(QString::fromUtf8(WINSHUN_TEST_PLUGINS)).filePath(u"../../src/capture-plugin/package/plugin.json"_s));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject manifest = parseObject(file.readAll());
        QCOMPARE(manifest.value(u"id"_s).toString(), u"winshun.capture"_s);
        Fixture f;
        Spec capture;
        capture.mode = u"once"_s;
        capture.role = u"--probe"_s;
        for (const QJsonValue& permission : manifest.value(u"permissions"_s).toArray())
            capture.permissions.append(permission.toString());
        const auto runtime = manifest.value(u"runtime"_s).toObject();
        capture.runtimeExtra = {{u"debounceMs"_s, 0}, {u"memoryMB"_s, runtime.value(u"memoryMB"_s)},
            {u"sandbox"_s, runtime.value(u"sandbox"_s)}};
        QVERIFY(!f.install(capture).isEmpty());
        QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
        QVERIFY2(f.waitFinal(1), qPrintable(f.logs.join(u'\n')));
        const QJsonObject facts = f.finalFor(1)->items[0].data.toObject();
        QVERIFY2(facts.value(u"spawnOk"_s).toBool(), QJsonDocument(facts).toJson(QJsonDocument::Compact).constData());
        QVERIFY(facts.value(u"spawnedInJob"_s).toBool());
        QVERIFY(facts.value(u"jobKillOnClose"_s).toBool());
        QCOMPARE(facts.value(u"jobActiveProcessLimit"_s).toInt(), 0);
        QCOMPARE(facts.value(u"jobMemoryMB"_s).toInt(), runtime.value(u"memoryMB"_s).toInt());
    }

    // A strict plugin's data folder on a second disk: Windows' default root
    // ACL there gives Authenticated Users Modify, which lacks WRITE_OWNER, so
    // an unelevated copy (a portable one, a --profile) could not label the
    // folder it made, and the plugin could not write in it ("数据文件夹不能用").
    void labelLowWithoutWriteOwner()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = QDir::toNativeSeparators(temp.filePath(u"x.data"_s));
        QVERIFY(QDir().mkpath(folder));
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        QVERIFY(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;0x1301bf;;;AU)(A;OICI;0x1200a9;;;BU)", SDDL_REVISION_1,
            &descriptor, nullptr));
        PACL dacl = nullptr;
        BOOL present = FALSE, defaulted = FALSE;
        QVERIFY(::GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) && present);
        std::wstring native = folder.toStdWString();
        const DWORD set = ::SetNamedSecurityInfoW(native.data(), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
        ::LocalFree(descriptor);
        QCOMPARE(set, DWORD(ERROR_SUCCESS));

        QVERIFY(!ws::plugin::isLabelledLow(folder));
        QVERIFY(ws::plugin::labelLow(folder));
        QVERIFY(ws::plugin::isLabelledLow(folder));
    }

    // GitHub #202: which `open.path` the content pane and the preview take as
    // a plain file, by its text alone.
    void detailsPlainFilePath_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<bool>("plain");
        QTest::newRow("drive") << u"C:\\Docs\\a.txt"_s << true;
        QTest::newRow("slashes") << u"D:/Mail/x.msg"_s << true;
        QTest::newRow("share") << u"\\\\nas\\docs\\a.pdf"_s << true;
        QTest::newRow("chinese") << u"E:\\资料\\报告.docx"_s << true;
        QTest::newRow("relative") << u"docs\\a.txt"_s << false;
        QTest::newRow("drive relative") << u"C:a.txt"_s << false;
        QTest::newRow("rooted") << u"\\Docs\\a.txt"_s << false;
        QTest::newRow("folder slash") << u"C:\\Docs\\"_s << false;
        QTest::newRow("root") << u"C:\\"_s << false;
        QTest::newRow("dot dot") << u"C:\\Docs\\..\\Windows\\win.ini"_s << false;
        QTest::newRow("dot") << u"C:\\Docs\\.\\a.txt"_s << false;
        QTest::newRow("trailing dot") << u"C:\\Docs\\a.txt."_s << false;
        QTest::newRow("double backslash") << u"C:\\Docs\\\\a.txt"_s << false;
        QTest::newRow("stream") << u"C:\\Docs\\a.txt:secret"_s << false;
        QTest::newRow("long prefix") << u"\\\\?\\C:\\Docs\\a.txt"_s << false;
        QTest::newRow("device") << u"\\\\.\\PhysicalDrive0"_s << false;
        QTest::newRow("device under share") << u"\\\\.\\pipe\\x"_s << false;
        QTest::newRow("share only") << u"\\\\nas\\docs"_s << false;
        QTest::newRow("reserved") << u"C:\\Docs\\CON"_s << false;
        QTest::newRow("reserved ext") << u"C:\\Docs\\nul.txt"_s << false;
        QTest::newRow("reserved com") << u"C:\\Docs\\COM1.log"_s << false;
        QTest::newRow("not reserved") << u"C:\\Docs\\COM10.log"_s << true;
        QTest::newRow("wildcard") << u"C:\\Docs\\*.txt"_s << false;
        QTest::newRow("variable") << u"%USERPROFILE%\\a.txt"_s << false;
        QTest::newRow("url") << u"https://example.com/a.txt"_s << false;
        QTest::newRow("plugin path") << u"winshun-plugin:a.b/main/x"_s << false;
    }
    void detailsPlainFilePath()
    {
        QFETCH(QString, path);
        QFETCH(bool, plain);
        QCOMPARE(plainFilePath(path), plain);
    }

    // A row's file: only a plain open.path with no arguments or working folder.
    void detailsRowFile()
    {
        PluginRow row;
        QVERIFY(rowFile(row).isEmpty()); // opens nothing
        row.openKind = PluginRow::OpenKind::Path;
        row.openTarget = u"C:/Mail/a.msg"_s;
        QCOMPARE(rowFile(row), u"C:\\Mail\\a.msg"_s);
        row.openArgs = u"-x"_s;
        QVERIFY(rowFile(row).isEmpty()); // a program started with arguments
        row.openArgs.clear();
        row.openCwd = u"C:\\Mail"_s;
        QVERIFY(rowFile(row).isEmpty());
        row.openCwd.clear();
        row.openKind = PluginRow::OpenKind::Url;
        QVERIFY(rowFile(row).isEmpty());
    }

    // "details": true goes back with the item, and only a resident plugin's
    // row asks (a zero-code one has no process to ask).
    void detailsItemAndRow()
    {
        const Item item = parseItem(parseObject(R"({"id": "m1", "title": "Invoice", "details": true})"));
        QVERIFY(item.details);
        QCOMPARE(itemToJson(item).value(u"details"_s), QJsonValue(true));
        QVERIFY(!itemToJson(parseItem(parseObject(R"({"title": "x"})"))).contains(u"details"_s));
        Fixture f;
        Spec resident;
        QVERIFY(!f.install(resident).isEmpty());
        const plugin::Entry* entry = f.host->catalog().find(resident.id);
        QVERIFY(entry && entry->manifest);
        QVERIFY(asksDetails(*toRow(*entry, entry->manifest->commands.first(), item, 0, u"zh"_s).plugin));
        Spec zero;
        zero.id = u"test.zero"_s;
        zero.mode.clear();
        zero.keywords = {u"zz"_s};
        zero.commandExtra = {{u"run"_s, QJsonObject {{u"items"_s, QJsonArray {QJsonObject {{u"title"_s, u"x"_s}, {u"details"_s, true}}}}}}};
        QVERIFY(!f.install(zero).isEmpty());
        entry = f.host->catalog().find(zero.id);
        QVERIFY(entry && entry->manifest);
        QVERIFY(!asksDetails(*toRow(*entry, entry->manifest->commands.first(), item, 0, u"zh"_s).plugin));
    }

    // The request and its answers for real: text (initialize said the host
    // knows `details`), a file of the data folder, one outside it, none in time.
    void detailsRoundTrip()
    {
        const auto ask = [](Fixture& f, const QString& id, QJsonValue* result) {
            int replies = 0;
            bool ok = false;
            const QJsonObject params {{u"item"_s, QJsonObject {{u"id"_s, u"m1"_s}, {u"title"_s, u"Invoice 发票"_s}}}, {u"text"_s, u"invoice"_s}};
            if (!f.host->request(id, u"details"_s, params, [&](bool done, const QJsonValue& value) { ++replies; ok = done; *result = value; }))
                return false;
            return QTest::qWaitFor([&] { return replies == 1; }, 5000) && ok;
        };
        {
            Fixture f;
            Spec spec;
            QVERIFY(!f.install(spec).isEmpty());
            QJsonValue result;
            QVERIFY(!f.host->request(spec.id, u"details"_s, {}, {})); // not running: not asked
            QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
            QVERIFY(f.waitFinal(1));
            QVERIFY(ask(f, spec.id, &result));
            const DetailsAnswer answer = parseDetails(result, f.host->dataDir(spec.id));
            QCOMPARE(answer.kind, DetailsAnswer::Kind::Text);
            QCOMPARE(answer.text, u"From: fake\nSubject: Invoice 发票\n\ninvoice\nhost knows details"_s);
        }
        {
            Fixture f;
            Spec spec;
            spec.args = {u"--details-file"_s, u"mail.msg"_s};
            QVERIFY(!f.install(spec).isEmpty());
            QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
            QVERIFY(f.waitFinal(1));
            const QString dataDir = f.host->dataDir(spec.id);
            QJsonValue result;
            QVERIFY(ask(f, spec.id, &result));
            QCOMPARE(parseDetails(result, dataDir).kind, DetailsAnswer::Kind::None); // not there yet
            QVERIFY(QDir().mkpath(dataDir));
            QFile mail(dataDir + u"\\mail.msg"_s);
            QVERIFY(mail.open(QIODevice::WriteOnly));
            mail.write("Subject: x\n");
            mail.close();
            QVERIFY(ask(f, spec.id, &result));
            const DetailsAnswer answer = parseDetails(result, dataDir);
            QCOMPARE(answer.kind, DetailsAnswer::Kind::File);
            QCOMPARE(QFileInfo(answer.file).canonicalFilePath(), QFileInfo(mail).canonicalFilePath());
        }
        {
            Fixture f;
            Spec spec;
            const QString outside = QDir::toNativeSeparators(f.dir.filePath(u"secret.txt"_s));
            QFile secret(outside);
            QVERIFY(secret.open(QIODevice::WriteOnly));
            secret.close();
            spec.args = {u"--details-file"_s, outside, u"--details-outside"_s};
            QVERIFY(!f.install(spec).isEmpty());
            QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
            QVERIFY(f.waitFinal(1));
            QJsonValue result;
            QVERIFY(ask(f, spec.id, &result));
            QCOMPARE(result.toObject().value(u"file"_s).toString(), outside);
            QCOMPARE(parseDetails(result, f.host->dataDir(spec.id)).kind, DetailsAnswer::Kind::None);
        }
        {
            Fixture f;
            Spec spec;
            spec.args = {u"--hang-details"_s};
            spec.runtimeExtra = {{u"timeoutMs"_s, 200}};
            QVERIFY(!f.install(spec).isEmpty());
            QVERIFY(f.host->query(u"fk x"_s, Scope::All, 1));
            QVERIFY(f.waitFinal(1));
            QElapsedTimer timer;
            timer.start();
            QJsonValue result;
            QVERIFY(!ask(f, spec.id, &result)); // its timeoutMs, then failed
            QVERIFY(timer.elapsed() < 3000);
        }
    }

    // Where a details file may be: in the plugin's own data folder, for real,
    // not through a junction or a hard link to a file elsewhere.
    void detailsFileInFolder()
    {
        QTemporaryDir temp;
        const QString root = QDir::toNativeSeparators(temp.path());
        const QString data = root + u"\\p.data"_s;
        const QString elsewhere = root + u"\\elsewhere"_s;
        QVERIFY(QDir().mkpath(data + u"\\details"_s));
        QVERIFY(QDir().mkpath(elsewhere));
        const auto write = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
        };
        QVERIFY(write(data + u"\\details\\mail.msg"_s));
        QVERIFY(write(elsewhere + u"\\secret.txt"_s));
        const QString inside = fileInFolder(data + u"\\details\\mail.msg"_s, data);
        QVERIFY(!inside.isEmpty());
        QVERIFY(inside.endsWith(u"\\p.data\\details\\mail.msg"_s, Qt::CaseInsensitive));
        QVERIFY(!fileInFolder(data + u"/details/mail.msg"_s, data).isEmpty()); // "/" as "\\"
        QVERIFY(fileInFolder(elsewhere + u"\\secret.txt"_s, data).isEmpty());
        QVERIFY(fileInFolder(data + u"\\..\\elsewhere\\secret.txt"_s, data).isEmpty());
        QVERIFY(fileInFolder(data + u"\\details"_s, data).isEmpty()); // a folder
        QVERIFY(fileInFolder(data + u"\\details\\none.msg"_s, data).isEmpty());
        QVERIFY(fileInFolder(u"details\\mail.msg"_s, data).isEmpty()); // relative
        QVERIFY(fileInFolder(root + u"\\p.data-other\\x"_s, data).isEmpty()); // a name that begins as the folder's
        // A hard link in the folder to a file elsewhere.
        QVERIFY(::CreateHardLinkW(reinterpret_cast<LPCWSTR>((data + u"\\link.txt"_s).utf16()),
            reinterpret_cast<LPCWSTR>((elsewhere + u"\\secret.txt"_s).utf16()), nullptr));
        QVERIFY(fileInFolder(data + u"\\link.txt"_s, data).isEmpty());
        // A junction in the folder to a folder elsewhere (no administrator needed).
        QVERIFY(makeJunction(data + u"\\out"_s, elsewhere));
        QVERIFY(QFileInfo::exists(data + u"\\out\\secret.txt"_s));
        QVERIFY(fileInFolder(data + u"\\out\\secret.txt"_s, data).isEmpty());
        // The data folder itself reached through a junction: still its own.
        QVERIFY(makeJunction(root + u"\\moved"_s, data));
        QVERIFY(!fileInFolder(data + u"\\details\\mail.msg"_s, root + u"\\moved"_s).isEmpty());
        QVERIFY(::RemoveDirectoryW(reinterpret_cast<LPCWSTR>((data + u"\\out"_s).utf16())));
        QVERIFY(::RemoveDirectoryW(reinterpret_cast<LPCWSTR>((root + u"\\moved"_s).utf16())));
    }

    // Text: cut to kMaxDetailsText, never half a character; "file" first when good.
    void detailsAnswerText()
    {
        QString text(kMaxDetailsText - 1, u'a');
        text += QString::fromUcs4(U"\U0001F600"); // its high half the last that fits
        text += u"bc"_s;
        DetailsAnswer answer = parseDetails(QJsonObject {{u"text"_s, text}}, {});
        QCOMPARE(answer.kind, DetailsAnswer::Kind::Text);
        QVERIFY(answer.cut);
        QCOMPARE(answer.text.size(), kMaxDetailsText - 1);
        answer = parseDetails(QJsonObject {{u"text"_s, u"short"_s}}, {});
        QVERIFY(!answer.cut);
        QCOMPARE(answer.text, u"short"_s);
        // A file not to be had: its text instead; neither: nothing.
        answer = parseDetails(QJsonObject {{u"file"_s, u"C:\\Windows\\win.ini"_s}, {u"text"_s, u"t"_s}}, u"C:\\nowhere.data"_s);
        QCOMPARE(answer.kind, DetailsAnswer::Kind::Text);
        QCOMPARE(parseDetails(QJsonObject {{u"title"_s, u"x"_s}}, {}).kind, DetailsAnswer::Kind::None);
        QCOMPARE(parseDetails(QJsonValue(u"text"_s), {}).kind, DetailsAnswer::Kind::None);
    }
};

QTEST_GUILESS_MAIN(TestPlugin)
#include "tst_plugin.moc"
