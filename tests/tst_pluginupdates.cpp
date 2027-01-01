// The plugin updates' background service (src/app/PluginUpdates): a signed
// list (made with a key generated here and handed over through Options::keys),
// the installed plugins, a package beside the list, the clock and "running"
// injected.

#include "PluginUpdates.h"

#include "Install.h"
#include "Manifest.h"
#include "Settings.h"
#include "platform/IniStore.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <windows.h>
#include <bcrypt.h>
#include <miniz.h>

#include <atomic>
#include <memory>
#include <set>

using namespace Qt::StringLiterals;
using namespace ws;

namespace {

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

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

QByteArray manifestOf(const QString& id, const QString& version, const QString& extra = {})
{
    return (u"{\"manifest\":1,\"id\":\"%1\",\"name\":\"Zero\",\"version\":\"%2\",%3\"commands\":[{\"id\":\"go\",\"keyword\":\"go\",\"run\":{\"folder\":\"C:\\\\\"}}]}"_s
        .arg(id, version, extra))
        .toUtf8();
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// A key made here with CNG; signs like the plugin repository does (r||s).
struct TestKey {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    QByteArray xy;
    TestKey()
    {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0
            || BCryptGenerateKeyPair(alg, &key, 256, 0) != 0 || BCryptFinalizeKeyPair(key, 0) != 0) {
            key = nullptr;
            return;
        }
        ULONG size = 0;
        BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, nullptr, 0, &size, 0);
        QByteArray blob(static_cast<qsizetype>(size), 0);
        if (BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, reinterpret_cast<PUCHAR>(blob.data()), size, &size, 0) == 0)
            xy = blob.mid(sizeof(BCRYPT_ECCKEY_BLOB), 64);
    }
    ~TestKey()
    {
        if (key)
            BCryptDestroyKey(key);
        if (alg)
            BCryptCloseAlgorithmProvider(alg, 0);
    }
    TestKey(const TestKey&) = delete;
    TestKey& operator=(const TestKey&) = delete;
    bool ok() const { return key && xy.size() == 64; }
    QByteArray signFile(const QByteArray& data) const
    {
        QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        QByteArray rs(64, 0);
        ULONG written = 0;
        if (BCryptSignHash(key, nullptr, reinterpret_cast<PUCHAR>(hash.data()), 32, reinterpret_cast<PUCHAR>(rs.data()), 64, &written, 0) != 0)
            return {};
        const QJsonArray signatures {QJsonObject {{u"key"_s, u"test"_s}, {u"algorithm"_s, u"ecdsa-p256-sha256"_s},
            {u"signature"_s, QString::fromLatin1(rs.toBase64())}}};
        return QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"file"_s, u"index.json"_s}, {u"signatures"_s, signatures}}).toJson();
    }
};

struct Offer {
    QString id, version, extra; // extra: what the package's manifest has besides (e.g. permissions)
    QStringList listed; // the permissions the list names
    bool badHash = false;
    bool bundled = false;
    QString minWinShun;
    QJsonObject pricing; // optional pricing object in the list
};

class Tst : public QObject {
    Q_OBJECT

    TestKey m_key;
    TestKey m_other;

    struct Fixture {
        QTemporaryDir dir;
        QString data, user, list;
        QDateTime now = QDateTime(QDate(2026, 11, 2), QTime(12, 0));
        std::set<QString> running;
        std::set<QString> quiet; // running ones that do nothing (Host::quiet, no window)
        qint64 idle = 0; // since the user's last input
        QString appVersion = u"0.12.0"_s;
        std::unique_ptr<PluginUpdates> svc;
        QList<PluginConfig> configs;
        std::function<std::optional<QString>(const QString&)> listTag; // Options::listTag; none: the daily check alone
        Fixture()
        {
            data = dir.path() + u"/data"_s;
            user = data + u"/plugins"_s;
            list = dir.path() + u"/list"_s;
            QDir().mkpath(user);
            QDir().mkpath(list);
        }
        ~Fixture()
        {
            svc.reset();
            ini::flush(std::chrono::seconds(10)); // update.ini is written on its own thread: done before the folder goes
        }
        QString source() const { return list + u"/index.json"_s; }
        void install(const QString& id, const QString& version, bool enabled = false, const QStringList& confirmed = {})
        {
            QVERIFY(writeFile(user + u'/' + id + u"/plugin.json"_s, manifestOf(id, version)));
            QVERIFY(writeFile(user + u'/' + id + u"/old.txt"_s, "o"));
            PluginConfig c;
            c.id = id;
            c.enabled = enabled;
            c.confirmed = confirmed;
            configs.push_back(c);
        }
        // The list (and its signature by `signer`, or none) with these offers; the packages beside it.
        void publish(const QList<Offer>& offers, const TestKey* signer, bool unsigned_ = false)
        {
            QJsonArray plugins;
            for (const Offer& o : offers) {
                const QString file = u"%1-%2.wsplugin"_s.arg(o.id, o.version);
                QVERIFY(writeZip(list + u'/' + file, {{u"plugin.json"_s, manifestOf(o.id, o.version, o.extra)}, {u"new.txt"_s, "n"}}));
                const QByteArray bytes = readFile(list + u'/' + file);
                QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
                if (o.badHash)
                    sha = QString(64, u'0');
                QJsonObject entry {{u"id"_s, o.id}, {u"name"_s, o.id}, {u"version"_s, o.version},
                    {u"permissions"_s, QJsonArray::fromStringList(o.listed)}, {u"minWinShun"_s, o.minWinShun}, {u"bundled"_s, o.bundled},
                    {u"url"_s, file}, {u"sha256"_s, sha}, {u"size"_s, static_cast<double>(bytes.size())}};
                if (!o.pricing.isEmpty())
                    entry.insert(u"pricing"_s, o.pricing);
                plugins.push_back(entry);
            }
            const QByteArray json = QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"generated"_s, u"2026-11-01T00:00:00Z"_s}, {u"plugins"_s, plugins}}).toJson();
            QVERIFY(writeFile(source(), json));
            QFile::remove(source() + u".sig"_s);
            if (!unsigned_ && signer)
                QVERIFY(writeFile(source() + u".sig"_s, signer->signFile(json)));
        }
        void startSigned(const TestKey& key, const QString& sourceOverride = {}, plugin::gallery::Fetcher web = {})
        {
            PluginUpdates::Options o;
            o.dataDir = data;
            o.userDir = user;
            o.source = sourceOverride.isEmpty() ? source() : sourceOverride;
            o.web = web;
            o.keys = {{u"test"_s, key.xy}};
            o.appVersion = appVersion;
            o.now = [this] { return now; };
            o.idleMs = [this] { return idle; };
            o.listTag = listTag;
            svc = std::make_unique<PluginUpdates>(nullptr, o);
            svc->setRunning([this](const QString& id) { return running.count(id) > 0; });
            svc->setQuiet([this](const QString& id) { return quiet.count(id) > 0; });
            svc->setPolicy(false, configs);
            svc->setAutomatic(true);
        }
        QString versionOf(const QString& id) const
        {
            QString error;
            const auto m = plugin::Manifest::load(user + u'/' + id + u"/plugin.json"_s, &error);
            return m ? m->version : QString();
        }
        // On disk (ini::Store writes it on its own thread).
        QVariant stateValue(const QString& key) const
        {
            ini::flush(std::chrono::seconds(10));
            return QSettings(data + u"/update.ini"_s, QSettings::IniFormat).value(key);
        }
        bool settle() { return QTest::qWaitFor([this] { return svc->idle(); }, 10000); }
    };

    struct CaptureLike {
        Fixture f;
        PluginConfig config;
        const QString id = u"test.cap"_s;
        const QString before = u"\"permissions\":[\"clipboard:write\",\"ui\"],"_s;
        const QString after = u"\"permissions\":[\"clipboard:write\",\"ui\",\"processes\"],"_s;
        bool setUp(const TestKey& key)
        {
            if (!writeFile(f.user + u"/test.cap/plugin.json"_s, manifestOf(id, u"1.0.0"_s, before)) || !writeFile(f.user + u"/test.cap/old.txt"_s, "o"))
                return false;
            config.id = id;
            config.enabled = true;
            config.confirmed = {u"clipboard:write"_s, u"ui"_s};
            f.configs.push_back(config);
            f.publish({{id, u"1.0.1"_s, after, {u"clipboard:write"_s, u"ui"_s, u"processes"_s}}}, &key);
            f.startSigned(key);
            return true;
        }
    };

private slots:
    void initTestCase() { QVERIFY(m_key.ok() && m_other.ok()); }

    void installsWhenNotRunningAndSigned()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        QVERIFY(QFileInfo::exists(f.user + u"/test.a/new.txt"_s));
        QVERIFY(!QFileInfo::exists(f.user + u"/test.a/old.txt"_s));
        QCOMPARE(f.svc->count(), 0);
        QCOMPARE(f.stateValue(u"PluginUpdates/Updated/test.a"_s).toString(), u"1.1.0"_s);
        QCOMPARE(f.stateValue(u"PluginUpdates/UpdatedFrom/test.a"_s).toString(), u"1.0.0"_s);
    }

    void stagedWhileRunningThenAppliedAtStart()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s, true);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.running.insert(u"test.a"_s);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s); // not touched
        QCOMPARE(f.svc->stagedVersion(u"test.a"_s), u"1.1.0"_s);
        QCOMPARE(f.svc->count(), 0); // it will take effect by itself
        f.svc.reset();
        const auto applied = PluginUpdates::prepare(f.data, f.user, u"0.12.0", [](const QString&) { return std::pair<bool, QStringList>(true, {}); });
        QCOMPARE(applied.size(), 1);
        QVERIFY2(!applied[0].dropped && applied[0].error.isEmpty(), qPrintable(applied[0].error));
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
    }

    void stagedAppliedAtTheHourOnceItStopped()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s, true);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.running.insert(u"test.a"_s);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.svc->stagedVersion(u"test.a"_s), u"1.1.0"_s);
        f.svc->tick(); // still running: left alone
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        f.running.clear();
        f.svc->tick();
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        QVERIFY(f.svc->stagedVersion(u"test.a"_s).isEmpty());
    }

    void badSignatureDoesNotInstall()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_other); // signed by another key
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QCOMPARE(f.svc->count(), 1); // told, not installed
    }

    void unsignedLocalListIsTrusted()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, nullptr);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s); // the local-file exception (WINSHUN_PLUGIN_INDEX)
    }

    void failedPackageWaitsADay()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        Offer o {u"test.a"_s, u"1.1.0"_s, {}, {}};
        o.badHash = true;
        f.publish({o}, &m_key);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QCOMPARE(f.stateValue(u"PluginUpdates/Failed/test.a"_s).toString(), u"1.1.0"_s);
        QCOMPARE(f.svc->count(), 1);
        QVERIFY(!f.svc->problem(u"test.a"_s).isEmpty());
        const QVariant first = f.stateValue(u"PluginUpdates/FailedAt/test.a"_s);
        f.now = f.now.addSecs(3600); // within the day: no new try
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.stateValue(u"PluginUpdates/FailedAt/test.a"_s), first);
        f.now = f.now.addSecs(25 * 3600); // a day on: again
        f.svc->checkNow();
        QVERIFY(f.settle());
        QVERIFY(f.stateValue(u"PluginUpdates/FailedAt/test.a"_s) != first);
        // The fixed package comes: installed.
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.now = f.now.addSecs(25 * 3600);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        QCOMPARE(f.svc->count(), 0);
    }

    void widenedPackageIsNotInstalled()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        // The list says nothing new; the package asks for a program.
        f.publish({{u"test.a"_s, u"1.1.0"_s, u"\"permissions\":[\"processes\"],"_s, {}}}, &m_key);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QCOMPARE(f.stateValue(u"PluginUpdates/Widened/test.a"_s).toString(), u"1.1.0"_s);
        QCOMPARE(f.svc->count(), 1);
        QVERIFY(!QFileInfo::exists(f.data + u"/plugin-updates/test.a"_s) || QDir(f.data + u"/plugin-updates/test.a"_s).isEmpty());
        f.svc->checkNow(); // again: asked of the user, not downloaded again
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QCOMPARE(f.svc->count(), 1);
    }

    void bothSwitchesOffMeansNoFetch()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        int fetches = 0;
        const QString source = u"https://example.test/list/index.json"_s;
        const plugin::gallery::Fetcher web = [&](const QString& url, qint64, const plugin::gallery::Progress&) {
            ++fetches;
            Q_UNUSED(url);
            return plugin::gallery::Fetched {404, {}, 0};
        };
        f.startSigned(m_key, source, web);
        f.svc->setAutomatic(false);
        f.svc->tick();
        QVERIFY(f.settle());
        QCOMPARE(fetches, 0);
        // 自动检查更新 alone asks too: the user is told of what 自动更新插件 off leaves waiting.
        f.svc->setChecks(true);
        f.svc->tick();
        QVERIFY(f.settle());
        QVERIFY(fetches > 0); // asked now
        const int once = fetches;
        f.svc->tick(); // a failed fetch is tried again at the next beat
        QVERIFY(f.settle());
        QVERIFY(fetches > once);
    }

    void dailyAfterASuccessfulCheck()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.0.0"_s, {}, {}}}, &m_key);
        int fetches = 0;
        const QString source = u"https://example.test/list/index.json"_s;
        const plugin::gallery::Fetcher web = [&](const QString& url, qint64, const plugin::gallery::Progress&) {
            ++fetches;
            const QString name = url.mid(url.lastIndexOf(u'/') + 1);
            const QByteArray bytes = readFile(f.list + u'/' + name);
            return bytes.isEmpty() ? plugin::gallery::Fetched {404, {}, 0} : plugin::gallery::Fetched {200, bytes, 0};
        };
        f.startSigned(m_key, source, web);
        f.svc->setAutomatic(true);
        f.svc->tick();
        QVERIFY(f.settle());
        const int once = fetches;
        QVERIFY(once >= 2); // the list and its signature
        f.now = f.now.addSecs(3600);
        f.svc->tick();
        QVERIFY(f.settle());
        QCOMPARE(fetches, once);
        f.now = f.now.addSecs(24 * 3600);
        f.svc->tick();
        QVERIFY(f.settle());
        QVERIFY(fetches > once);
    }

    // A version published after the last check comes at the next hourly beat,
    // not the next day: each beat asks for the list's tag, and fetches the
    // list only when it moved. When the tag cannot be had, the daily check.
    void publishedListAskedByItsTagEveryBeat()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.0.0"_s, {}, {}}}, &m_key);
        int fetches = 0;
        const plugin::gallery::Fetcher web = [&](const QString& url, qint64, const plugin::gallery::Progress&) {
            ++fetches;
            const QByteArray bytes = readFile(f.list + u'/' + url.mid(url.lastIndexOf(u'/') + 1));
            return bytes.isEmpty() ? plugin::gallery::Fetched {404, {}, 0} : plugin::gallery::Fetched {200, bytes, 0};
        };
        std::optional<QString> published = u"\"1\""_s;
        QStringList asked; // the tag each beat asked with
        f.listTag = [&](const QString& known) {
            asked.push_back(known);
            return published;
        };
        f.startSigned(m_key, u"https://example.test/list/index.json"_s, web);
        f.svc->tick(); // never checked: the list
        QVERIFY(f.settle());
        const int once = fetches;
        QVERIFY(once >= 2);
        f.now = f.now.addSecs(3600);
        f.svc->tick(); // unchanged: no list
        QVERIFY(f.settle());
        QCOMPARE(fetches, once);
        QCOMPARE(asked.last(), u"\"1\""_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        published = u"\"2\""_s;
        f.now = f.now.addSecs(3600);
        f.svc->tick(); // moved: the list, and what it allows
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        f.publish({{u"test.a"_s, u"1.2.0"_s, {}, {}}}, &m_key);
        published.reset(); // GitHub out of reach
        const int before = fetches;
        f.now = f.now.addSecs(3600);
        f.svc->tick();
        QVERIFY(f.settle());
        QCOMPARE(fetches, before);
        f.now = f.now.addSecs(24 * 3600); // a day on: the list all the same
        f.svc->tick();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.2.0"_s);
    }

    // The 插件库 tab fetched a list newer than the one checked: a check at once,
    // so that the version goes in by itself instead of showing as waiting.
    void libraryListNewerThanCheckedStartsACheck()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        f.svc->setList(readFile(f.source())); // before any check
        QCOMPARE(f.svc->count(), 0); // it waits for that check, not for the user: no badge meanwhile
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        f.publish({{u"test.a"_s, u"1.2.0"_s, {}, {}}}, &m_key); // published since that check
        f.svc->setList(readFile(f.source()));
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.2.0"_s);
        QCOMPARE(f.svc->count(), 0);
    }

    void noUserPluginsNoNetwork()
    {
        Fixture f;
        int fetches = 0;
        const plugin::gallery::Fetcher web = [&](const QString&, qint64, const plugin::gallery::Progress&) {
            ++fetches;
            return plugin::gallery::Fetched {404, {}, 0};
        };
        f.startSigned(m_key, u"https://example.test/list/index.json"_s, web);
        f.svc->setAutomatic(true);
        f.svc->tick();
        QVERIFY(f.settle());
        QCOMPARE(fetches, 0);
    }

    void countsLeaveOutBundledNewerAppAndDismissed()
    {
        Fixture f;
        f.install(u"test.bundled"_s, u"1.0.0"_s);
        f.install(u"test.needsapp"_s, u"1.0.0"_s);
        f.install(u"test.asks"_s, u"1.0.0"_s);
        Offer bundled {u"test.bundled"_s, u"1.1.0"_s, {}, {}};
        bundled.bundled = true;
        Offer needs {u"test.needsapp"_s, u"1.1.0"_s, {}, {}};
        needs.minWinShun = u"99.0"_s;
        Offer asks {u"test.asks"_s, u"1.1.0"_s, u"\"permissions\":[\"processes\"],"_s, {u"processes"_s}};
        f.publish({bundled, needs, asks}, &m_key);
        f.startSigned(m_key);
        f.svc->setAutomatic(true);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.svc->count(), 1); // only the one asking for more
        QVERIFY(f.svc->waiting(u"test.asks"_s) && !f.svc->waiting(u"test.needsapp"_s) && !f.svc->waiting(u"test.bundled"_s));
        QCOMPARE(f.svc->more(u"test.asks"_s), QStringList {u"processes"_s});
        QCOMPARE(f.versionOf(u"test.asks"_s), u"1.0.0"_s);
        f.svc->dismiss(u"test.asks"_s, u"1.1.0"_s);
        QCOMPARE(f.svc->count(), 0);
        QVERIFY(!f.svc->waiting(u"test.asks"_s));
        f.svc->forget(u"test.asks"_s);
        QCOMPARE(f.svc->count(), 1);
    }

    void countsDevelopmentCopiesNotAndAutomaticOffYes()
    {
        Fixture f;
        f.install(u"test.dev"_s, u"1.0.0"_s);
        f.install(u"test.plain"_s, u"1.0.0"_s);
        QVERIFY(writeFile(f.user + u"/test.dev/.git/HEAD"_s, "ref"));
        f.publish({{u"test.dev"_s, u"1.1.0"_s, {}, {}}, {u"test.plain"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        f.svc->setAutomatic(false);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.svc->count(), 1); // the plain one waits for the user; the copy in development does not count
        QVERIFY(f.svc->waiting(u"test.plain"_s) && !f.svc->waiting(u"test.dev"_s)); // the ids 只看可更新 shows are the counted ones (disabled plugins too)
        QCOMPARE(f.versionOf(u"test.plain"_s), u"1.0.0"_s);
        f.svc->setAutomatic(true); // now the plain one is put in place by itself
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.plain"_s), u"1.1.0"_s);
        QCOMPARE(f.versionOf(u"test.dev"_s), u"1.0.0"_s);
        QCOMPARE(f.svc->count(), 0);
        QVERIFY(!f.svc->waiting(u"test.plain"_s));
    }

    void automaticSwitchIsReadAndAnnounced()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        QVERIFY(f.svc->automatic());
        QSignalSpy spy(f.svc.get(), &PluginUpdates::automaticChanged);
        f.svc->setAutomatic(true); // no change: no signal
        QCOMPARE(spy.count(), 0);
        f.svc->setAutomatic(false);
        QVERIFY(!f.svc->automatic());
        QCOMPARE(spy.count(), 1);
    }

    void consentIsToldOncePerVersion()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s, true, {}); // on
        f.publish({{u"test.a"_s, u"1.1.0"_s, u"\"permissions\":[\"processes\"],"_s, {u"processes"_s}}}, &m_key);
        f.startSigned(m_key);
        f.svc->setAutomatic(true);
        QSignalSpy spy(f.svc.get(), &PluginUpdates::consentNeeded);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(0).toStringList(), QStringList {u"test.a"_s});
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s); // never put in place without the yes
        f.svc->checkNow(); // same version again
        QVERIFY(f.settle());
        f.svc->setPolicy(false, f.configs);
        QCOMPARE(spy.size(), 1);
        // A newer one: told again.
        f.publish({{u"test.a"_s, u"1.2.0"_s, u"\"permissions\":[\"processes\"],"_s, {u"processes"_s}}}, &m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(spy.size(), 2);
    }

    void consentNotToldForAnUnsignedListOrAnOffPlugin()
    {
        Fixture f;
        f.install(u"test.on"_s, u"1.0.0"_s, true, {});
        f.install(u"test.off"_s, u"1.0.0"_s, false, {});
        const QString extra = u"\"permissions\":[\"processes\"],"_s;
        f.publish({{u"test.on"_s, u"1.1.0"_s, extra, {u"processes"_s}}, {u"test.off"_s, u"1.1.0"_s, extra, {u"processes"_s}}}, &m_other);
        f.startSigned(m_key); // the list is signed by a key not known
        f.svc->setAutomatic(true);
        QSignalSpy spy(f.svc.get(), &PluginUpdates::consentNeeded);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(spy.size(), 0);
        QCOMPARE(f.svc->count(), 2);
        // Signed: only the one that is on.
        f.publish({{u"test.on"_s, u"1.1.0"_s, extra, {u"processes"_s}}, {u"test.off"_s, u"1.1.0"_s, extra, {u"processes"_s}}}, &m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(0).toStringList(), QStringList {u"test.on"_s});
    }

    void claimKeepsTheServiceOff()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        f.svc->setAutomatic(true);
        QVERIFY(f.svc->claim(u"test.a"_s));
        QVERIFY(!f.svc->claim(u"test.a"_s));
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        f.svc->release(u"test.a"_s);
        QVERIFY(!f.svc->claimed(u"test.a"_s));
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
    }

    // The reason the feature exists: a plugin that is on (capture), a newer version that names one permission more
    // (processes). It is never put in place by itself; the user is told once; the one question (更新并允许) is
    // answered through the same steps PluginSettings takes (installFrom -> permissionsToAllow, finishInstall -> replace,
    // scan, confirmEnable -> confirmedFor).
    void captureUpdateAddingProcessesIsAllowedInOneQuestion()
    {
        CaptureLike c;
        QVERIFY(c.setUp(m_key));
        PluginUpdates& svc = *c.f.svc;
        QSignalSpy told(&svc, &PluginUpdates::consentNeeded);
        svc.checkNow();
        QVERIFY(c.f.settle());
        QCOMPARE(c.f.versionOf(c.id), u"1.0.0"_s); // not installed by itself
        QCOMPARE(svc.count(), 1);
        QCOMPARE(svc.more(c.id), QStringList {u"processes"_s});
        QCOMPARE(told.size(), 1);
        svc.checkNow(); // a second check says nothing
        QVERIFY(c.f.settle());
        QCOMPARE(told.size(), 1);

        // The 插件库 gives the package to the page's install: the question is the combined one.
        std::optional<plugin::install::Candidate> candidate = plugin::install::inspect(c.f.list + u"/test.cap-1.0.1.wsplugin"_s);
        QVERIFY(candidate && candidate->manifest);
        QCOMPARE(plugin::updates::permissionsToAllow(*candidate->manifest, c.config.enabled, c.config.confirmed), QStringList {u"processes"_s});
        // ... a plugin that is off, or a never-confirmed one, is not asked here (turning it on asks)
        QVERIFY(plugin::updates::permissionsToAllow(*candidate->manifest, false, c.config.confirmed).isEmpty());
        QVERIFY(plugin::updates::permissionsToAllow(*candidate->manifest, true, {}).isEmpty());

        // The yes: claim, replace, forget, scan; then confirm what the new manifest names, still on.
        QVERIFY(svc.claim(c.id));
        QString error;
        QVERIFY(!plugin::install::place(*candidate, c.f.user, &error).isEmpty());
        plugin::install::discard(*candidate);
        PluginConfig confirmed = c.config;
        confirmed.confirmed = plugin::updates::confirmedFor(*candidate->manifest);
        c.f.configs = {confirmed};
        svc.rescan(); // as finishInstall: the scan first, then what was kept for the old version goes
        svc.forget(c.id);
        svc.release(c.id);
        svc.setPolicy(false, c.f.configs);
        QCOMPARE(c.f.versionOf(c.id), u"1.0.1"_s);
        QVERIFY(QFileInfo::exists(c.f.user + u"/test.cap/new.txt"_s));
        QVERIFY(c.f.configs.at(0).enabled);
        QVERIFY(c.f.configs.at(0).confirmed.contains(u"processes"_s));
        QCOMPARE(svc.count(), 0);
        QCOMPARE(told.size(), 1);
    }

    void captureUpdateDeclinedKeepsTheOldVersionAndIsNotCountedAgain()
    {
        CaptureLike c;
        QVERIFY(c.setUp(m_key));
        PluginUpdates& svc = *c.f.svc;
        QSignalSpy told(&svc, &PluginUpdates::consentNeeded);
        svc.checkNow();
        QVERIFY(c.f.settle());
        QCOMPARE(svc.count(), 1);
        QCOMPARE(told.size(), 1);

        std::optional<plugin::install::Candidate> candidate = plugin::install::inspect(c.f.list + u"/test.cap-1.0.1.wsplugin"_s);
        QVERIFY(candidate && candidate->manifest);
        QVERIFY(!plugin::updates::permissionsToAllow(*candidate->manifest, c.config.enabled, c.config.confirmed).isEmpty());
        // The no (PluginSettings::declineInstall): this version stops being counted; nothing was touched.
        svc.dismiss(c.id, candidate->manifest->version);
        plugin::install::discard(*candidate);
        QCOMPARE(c.f.versionOf(c.id), u"1.0.0"_s);
        QVERIFY(QFileInfo::exists(c.f.user + u"/test.cap/old.txt"_s));
        QVERIFY(!QFileInfo::exists(c.f.user + u"/test.cap/new.txt"_s));
        QVERIFY(c.f.configs.at(0).enabled);
        QCOMPARE(c.f.configs.at(0).confirmed, (QStringList {u"clipboard:write"_s, u"ui"_s}));
        QCOMPARE(svc.count(), 0);
        svc.checkNow(); // checked again: still counted out, still not told
        QVERIFY(c.f.settle());
        QCOMPARE(svc.count(), 0);
        QCOMPARE(told.size(), 1);
        QCOMPARE(c.f.versionOf(c.id), u"1.0.0"_s);
        // A newer version is a new question.
        c.f.publish({{c.id, u"1.0.2"_s, c.after, {u"clipboard:write"_s, u"ui"_s, u"processes"_s}}}, &m_key);
        svc.checkNow();
        QVERIFY(c.f.settle());
        QCOMPARE(svc.count(), 1);
        QCOMPARE(told.size(), 2);
    }

    // Win顺 updating itself takes the plugins along: judged for the version
    // coming (one that needs it included), kept aside rather than put in place
    // (not even a plugin that is not running), and put in place by that
    // version's first start.
    void followKeepsUpdatesForTheVersionComing()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.install(u"test.b"_s, u"1.0.0"_s, true);
        Offer needsNewer {u"test.a"_s, u"1.1.0"_s, u"\"minWinShun\":\"0.13.0\","_s, {}};
        needsNewer.minWinShun = u"0.13.0"_s;
        f.publish({needsNewer, {u"test.b"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.running.insert(u"test.b"_s);
        f.startSigned(m_key);
        QSignalSpy followed(f.svc.get(), &PluginUpdates::followed);
        QVERIFY(f.svc->follow(u"0.13.0"_s));
        QVERIFY(f.svc->following());
        QVERIFY(followed.wait(10000));
        QVERIFY(!f.svc->following());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QCOMPARE(f.versionOf(u"test.b"_s), u"1.0.0"_s);
        QCOMPARE(f.svc->stagedVersion(u"test.a"_s), u"1.1.0"_s);
        QCOMPARE(f.svc->stagedVersion(u"test.b"_s), u"1.1.0"_s);
        QCOMPARE(f.svc->count(), 0);
        f.running.clear();
        f.idle = PluginUpdates::kAwayMs;
        f.svc->tick(); // for the version coming: not put in place under this one
        f.svc->applyWhenQuiet();
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QCOMPARE(f.versionOf(u"test.b"_s), u"1.0.0"_s);
        QCOMPARE(f.stateValue(u"PluginUpdates/CheckedBy"_s).toString(), u"0.13.0"_s); // its first start does not check again
        f.svc.reset();
        const auto applied = PluginUpdates::prepare(f.data, f.user, u"0.13.0", [](const QString&) { return std::pair<bool, QStringList>(true, {}); });
        QCOMPARE(applied.size(), 2);
        for (const auto& a : applied)
            QVERIFY2(!a.dropped && a.error.isEmpty(), qPrintable(a.id + u": "_s + a.error));
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        QCOMPARE(f.versionOf(u"test.b"_s), u"1.1.0"_s);
    }

    // The update did not come about (cancelled, refused, failed): what this
    // version cannot run goes, the rest is put in place as any update is.
    void unfollowKeepsOnlyWhatThisVersionRuns()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.install(u"test.b"_s, u"1.0.0"_s);
        Offer needsNewer {u"test.a"_s, u"1.1.0"_s, u"\"minWinShun\":\"0.13.0\","_s, {}};
        needsNewer.minWinShun = u"0.13.0"_s;
        f.publish({needsNewer, {u"test.b"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        QSignalSpy followed(f.svc.get(), &PluginUpdates::followed);
        QVERIFY(f.svc->follow(u"0.13.0"_s));
        QVERIFY(followed.wait(10000));
        f.svc->unfollow();
        QVERIFY(f.svc->stagedVersion(u"test.a"_s).isEmpty());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        QVERIFY(!QFileInfo::exists(f.data + u"/plugin-updates/test.a"_s) || QDir(f.data + u"/plugin-updates/test.a"_s).isEmpty());
        QCOMPARE(f.versionOf(u"test.b"_s), u"1.1.0"_s);
        QVERIFY(f.svc->stagedVersion(u"test.b"_s).isEmpty());
        QCOMPARE(f.svc->count(), 0); // test.a needs a newer Win顺: not counted
    }

    // Cancelled while a package that needs the new Win顺 was on its way: it is
    // let go of, not held against it as a failure, so the next try takes it.
    void cancelledMidwayLeavesNoFailureBehind()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        Offer needsNewer {u"test.a"_s, u"1.1.0"_s, u"\"minWinShun\":\"0.13.0\","_s, {}};
        needsNewer.minWinShun = u"0.13.0"_s;
        f.publish({needsNewer}, &m_key);
        std::atomic_bool asked = false;
        std::atomic_bool go = false;
        const plugin::gallery::Fetcher web = [&](const QString& url, qint64, const plugin::gallery::Progress&) {
            if (url.endsWith(u".wsplugin"_s)) {
                asked = true;
                QDeadlineTimer deadline(10000);
                while (!go && !deadline.hasExpired())
                    QThread::msleep(10);
            }
            const QByteArray bytes = readFile(f.list + u'/' + url.mid(url.lastIndexOf(u'/') + 1));
            return bytes.isEmpty() ? plugin::gallery::Fetched {404, {}, 0} : plugin::gallery::Fetched {200, bytes, 0};
        };
        f.startSigned(m_key, u"https://example.test/list/index.json"_s, web);
        QVERIFY(f.svc->follow(u"0.13.0"_s));
        QVERIFY(QTest::qWaitFor([&] { return asked.load(); }, 10000));
        f.svc->unfollow(); // the user cancelled the download of Win顺
        go = true;
        QVERIFY(f.settle());
        QVERIFY(f.svc->stagedVersion(u"test.a"_s).isEmpty());
        QVERIFY(f.stateValue(u"PluginUpdates/Failed/test.a"_s).toString().isEmpty());
        QVERIFY(f.svc->problem(u"test.a"_s).isEmpty());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        // Tried again: taken along this time.
        QSignalSpy followed(f.svc.get(), &PluginUpdates::followed);
        QVERIFY(f.svc->follow(u"0.13.0"_s));
        QVERIFY(followed.wait(10000));
        QCOMPARE(f.svc->stagedVersion(u"test.a"_s), u"1.1.0"_s);
    }

    void followOnlyWhenThereIsSomethingToDo()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.startSigned(m_key);
        QVERIFY(!f.svc->follow(u"0.12.0"_s)); // not another version
        QVERIFY(!f.svc->follow(u"0.11.0"_s));
        QVERIFY(!f.svc->follow({}));
        f.svc->setAutomatic(false); // the user updates plugins by hand
        QVERIFY(!f.svc->follow(u"0.13.0"_s));
        f.svc->setAutomatic(true);
        f.svc->setPolicy(true, f.configs); // developer mode
        QVERIFY(!f.svc->follow(u"0.13.0"_s));
        QVERIFY(!f.svc->following());

        Fixture none; // no plugins of the user's
        none.startSigned(m_key);
        QVERIFY(!none.svc->follow(u"0.13.0"_s));
    }

    // A list that cannot be had still lets the update go on.
    void followSettlesWhenTheListFails()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        const plugin::gallery::Fetcher web = [](const QString&, qint64, const plugin::gallery::Progress&) {
            return plugin::gallery::Fetched {0, {}, 12029}; // cannot connect
        };
        f.startSigned(m_key, u"https://example.test/list/index.json"_s, web);
        QSignalSpy followed(f.svc.get(), &PluginUpdates::followed);
        QVERIFY(f.svc->follow(u"0.13.0"_s));
        QVERIFY(followed.wait(10000));
        QVERIFY(!f.svc->following());
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
    }

    // follow() reports which plugin (index / total) and how many bytes are on
    // their way, then clears the progress once done.
    void followReportsProgressAcrossPlugins()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.install(u"test.b"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}, {u"test.b"_s, u"1.1.0"_s, {}, {}}}, &m_key);

        std::atomic_bool gateA {false};
        std::atomic_bool seenA {false};
        std::atomic_bool gateB {false};
        std::atomic_bool seenB {false};
        const plugin::gallery::Fetcher web = [&](const QString& url, qint64, const plugin::gallery::Progress& progress) {
            const QString file = url.mid(url.lastIndexOf(u'/') + 1);
            const QByteArray bytes = readFile(f.list + u'/' + file);
            if (bytes.isEmpty())
                return plugin::gallery::Fetched {404, {}, 0};
            if (file.contains(u"test.a"_s)) {
                if (progress)
                    progress(bytes.size() / 2);
                seenA = true;
                while (!gateA)
                    QThread::msleep(10);
            } else if (file.contains(u"test.b"_s)) {
                if (progress)
                    progress(bytes.size() / 3);
                seenB = true;
                while (!gateB)
                    QThread::msleep(10);
            }
            return plugin::gallery::Fetched {200, bytes, 0};
        };
        f.startSigned(m_key, u"https://example.test/list/index.json"_s, web);
        QSignalSpy followed(f.svc.get(), &PluginUpdates::followed);
        QVERIFY(f.svc->follow(u"0.13.0"_s));

        QVERIFY(QTest::qWaitFor([&] { return seenA.load(); }, 10000));
        const PluginUpdates::FollowProgress p1 = f.svc->followProgress();
        QVERIFY(!p1.checking);
        QCOMPARE(p1.current, 1);
        QCOMPARE(p1.total, 2);
        QVERIFY(p1.itemSize > 0);
        QCOMPARE(p1.received, p1.itemSize / 2);

        gateA = true;
        QVERIFY(QTest::qWaitFor([&] { return seenB.load(); }, 10000));
        const PluginUpdates::FollowProgress p2 = f.svc->followProgress();
        QCOMPARE(p2.current, 2);
        QCOMPARE(p2.total, 2);
        QVERIFY(p2.itemSize > 0);
        QCOMPARE(p2.received, p2.itemSize / 3);

        gateB = true;
        QVERIFY(followed.wait(10000));
        const PluginUpdates::FollowProgress done = f.svc->followProgress();
        QVERIFY(!done.checking);
        QCOMPARE(done.current, 0);
        QCOMPARE(done.total, 0);
        QCOMPARE(done.received, 0);
        QCOMPARE(done.itemSize, 0);
    }

    // Win顺 another version than the one that checked: checked again at
    // once, not a day later (a newer one may let newer plugins in).
    void checksAgainOnceWinShunChanged()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.publish({{u"test.a"_s, u"1.0.0"_s, {}, {}}}, &m_key);
        int fetches = 0;
        const QString source = u"https://example.test/list/index.json"_s;
        const plugin::gallery::Fetcher web = [&](const QString& url, qint64, const plugin::gallery::Progress&) {
            ++fetches;
            const QByteArray bytes = readFile(f.list + u'/' + url.mid(url.lastIndexOf(u'/') + 1));
            return bytes.isEmpty() ? plugin::gallery::Fetched {404, {}, 0} : plugin::gallery::Fetched {200, bytes, 0};
        };
        f.startSigned(m_key, source, web);
        f.svc->tick();
        QVERIFY(f.settle());
        const int once = fetches;
        QVERIFY(once >= 2);
        QCOMPARE(f.stateValue(u"PluginUpdates/CheckedBy"_s).toString(), u"0.12.0"_s);
        f.now = f.now.addSecs(3600);
        f.svc->tick(); // the same version, within the day
        QVERIFY(f.settle());
        QCOMPARE(fetches, once);
        f.svc.reset();
        f.appVersion = u"0.13.0"_s; // updated by hand (Setup downloaded, Scoop)
        f.startSigned(m_key, source, web);
        f.svc->tick();
        QVERIFY(f.settle());
        QVERIFY(fetches > once);
        QCOMPARE(f.stateValue(u"PluginUpdates/CheckedBy"_s).toString(), u"0.13.0"_s);
    }

    // A running plugin's new version does not wait for the next start of
    // Win顺 (which may be weeks away): the user away, the plugin doing
    // nothing, it is put in place (stopped, swapped, started again).
    void runningPluginUpdatedWhileTheUserIsAway()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s, true);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}}, &m_key);
        f.running.insert(u"test.a"_s);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.svc->stagedVersion(u"test.a"_s), u"1.1.0"_s);
        f.idle = PluginUpdates::kAwayMs - 1000; // the user is here
        f.quiet.insert(u"test.a"_s);
        f.svc->applyWhenQuiet();
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        f.idle = PluginUpdates::kAwayMs;
        f.quiet.clear(); // away, but the plugin shows a window or works
        f.svc->applyWhenQuiet();
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        f.svc->setPolicy(true, f.configs); // developer mode: the author's to move
        f.quiet.insert(u"test.a"_s);
        f.svc->applyWhenQuiet();
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.0.0"_s);
        f.svc->setPolicy(false, f.configs);
        f.svc->applyWhenQuiet();
        QCOMPARE(f.versionOf(u"test.a"_s), u"1.1.0"_s);
        QVERIFY(f.svc->stagedVersion(u"test.a"_s).isEmpty());
        QCOMPARE(f.stateValue(u"PluginUpdates/Updated/test.a"_s).toString(), u"1.1.0"_s);
    }

    // What keeps a running plugin from being swapped while the user is away:
    // a window of its own shown (here this process's, far off the screen so
    // that nothing pops up), minimized included; a hidden or empty one not.
    void aShownWindowIsSomethingOpen()
    {
        const quint32 self = ::GetCurrentProcessId();
        QVERIFY(!PluginUpdates::showsWindow(self));
        HWND window = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"pinned picture", WS_POPUP, -20000, -20000,
            200, 100, nullptr, nullptr, nullptr, nullptr);
        QVERIFY(window);
        const auto destroy = qScopeGuard([window] { ::DestroyWindow(window); });
        QVERIFY(!PluginUpdates::showsWindow(self)); // made, not shown
        ::ShowWindow(window, SW_SHOWNOACTIVATE);
        QVERIFY(PluginUpdates::showsWindow(self));
        ::ShowWindow(window, SW_SHOWMINNOACTIVE);
        QVERIFY(PluginUpdates::showsWindow(self)); // minimized: still open
        ::ShowWindow(window, SW_HIDE);
        QVERIFY(!PluginUpdates::showsWindow(self));
        HWND empty = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"helper", WS_POPUP, -20000, -20000, 0, 0, nullptr,
            nullptr, nullptr, nullptr);
        QVERIFY(empty);
        const auto destroyEmpty = qScopeGuard([empty] { ::DestroyWindow(empty); });
        ::ShowWindow(empty, SW_SHOWNOACTIVATE);
        QVERIFY(::IsWindowVisible(empty));
        QVERIFY(!PluginUpdates::showsWindow(self)); // nothing to see: a helper's
        QVERIFY(!PluginUpdates::showsWindow(4)); // the System process
    }

    // What a diagnostics export says of the updates: enough to tell why a
    // plugin is behind, ids and versions only.
    void factsTellWhyAPluginIsBehind()
    {
        Fixture f;
        f.install(u"test.a"_s, u"1.0.0"_s);
        f.install(u"test.b"_s, u"1.0.0"_s, true);
        f.publish({{u"test.a"_s, u"1.1.0"_s, {}, {}}, {u"test.b"_s, u"1.1.0"_s, u"\"permissions\":[\"processes\"],"_s, {u"processes"_s}}},
            &m_key);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        const QJsonObject facts = f.svc->facts();
        QCOMPARE(facts.value(u"automatic"_s).toBool(), true);
        QCOMPARE(facts.value(u"list"_s).toString(), u"signed"_s);
        QCOMPARE(facts.value(u"checked_by"_s).toString(), u"0.12.0"_s);
        QVERIFY(!facts.value(u"checked"_s).toString().isEmpty());
        QHash<QString, QJsonObject> byId;
        for (const QJsonValue& v : facts.value(u"plugins"_s).toArray())
            byId.insert(v[u"id"_s].toString(), v.toObject());
        QCOMPARE(byId.size(), 2);
        QCOMPARE(byId[u"test.a"_s].value(u"installed"_s).toString(), u"1.1.0"_s);
        QCOMPARE(byId[u"test.a"_s].value(u"updated_from"_s).toString(), u"1.0.0"_s);
        QCOMPARE(byId[u"test.b"_s].value(u"installed"_s).toString(), u"1.0.0"_s);
        QCOMPARE(byId[u"test.b"_s].value(u"listed"_s).toString(), u"1.1.0"_s);
        QCOMPARE(byId[u"test.b"_s].value(u"verdict"_s).toString(), u"ask"_s);
        QVERIFY(byId[u"test.b"_s].value(u"why"_s).toString().contains(u"processes"_s));
    }

    // 只看官方: all plugins when off, only Win顺's own (winshun.*) when on.
    void galleryOfficialFilter()
    {
        QVERIFY(plugin::gallery::matchesOfficial(u"winshun.capture", false));
        QVERIFY(plugin::gallery::matchesOfficial(u"other.tool", false));
        QVERIFY(plugin::gallery::matchesOfficial(u"winshun.capture", true));
        QVERIFY(plugin::gallery::matchesOfficial(u"WinShun.Translate", true));
        QVERIFY(!plugin::gallery::matchesOfficial(u"other.tool", true));
        QVERIFY(!plugin::gallery::matchesOfficial(u"winshun", true));
    }

    // A previously free plugin turning freemium/paid must never silently auto-update.
    // Once the user accepts it (recordPricing(id, true)), subsequent bugfix updates resume automatically.
    void freeToPaidUpdateIsNeverSilent()
    {
        Fixture f;
        f.install(u"test.free2paid"_s, u"1.0.0"_s, true);
        Offer paidOffer;
        paidOffer.id = u"test.free2paid"_s;
        paidOffer.version = u"1.1.0"_s;
        paidOffer.pricing = QJsonObject {{u"model"_s, u"freemium"_s}, {u"billing"_s, u"one-time"_s}, {u"price"_s, u"¥19"_s},
            {u"url"_s, u"https://afdian.com/item/free2paid"_s}};
        f.publish({paidOffer}, &m_key);
        f.startSigned(m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        // Stopped at 1.0.0 and counted as waiting for the user.
        QCOMPARE(f.versionOf(u"test.free2paid"_s), u"1.0.0"_s);
        QCOMPARE(f.svc->count(), 1);
        QVERIFY(f.svc->waiting(u"test.free2paid"_s));
        QVERIFY(!f.svc->knownPaid(u"test.free2paid"_s));

        // User reviews and accepts the paid version -> recordPricing(true).
        f.svc->recordPricing(u"test.free2paid"_s, true);
        QVERIFY(f.svc->knownPaid(u"test.free2paid"_s));
        paidOffer.version = u"1.1.1"_s;
        f.publish({paidOffer}, &m_key);
        f.svc->checkNow();
        QVERIFY(f.settle());
        QCOMPARE(f.versionOf(u"test.free2paid"_s), u"1.1.1"_s);
        QCOMPARE(f.svc->count(), 0);

        // forget(id, true) keeps knownPaid (bulk update); forget(id) clears it (uninstall).
        f.svc->forget(u"test.free2paid"_s, true);
        QVERIFY(f.svc->knownPaid(u"test.free2paid"_s));
        f.svc->forget(u"test.free2paid"_s);
        QVERIFY(!f.svc->knownPaid(u"test.free2paid"_s));
    }

    // Parsing pricing & closedSource metadata, strict https link validation,
    // 只看免费 filter predicate, and updates::decide() pricingChanged guard.
    void galleryPricingParsingAndDecision()
    {
        namespace gallery = ws::plugin::gallery;
        namespace up = ws::plugin::updates;
        const auto base = [](const QString& id) {
            return QJsonObject {{u"id"_s, id}, {u"version"_s, u"1.0.0"_s}, {u"url"_s, u"https://example.com/a.wsplugin"_s},
                {u"sha256"_s, QString(64, u'a')}, {u"size"_s, 5}};
        };
        QJsonObject sponsored = base(u"dev.free"_s);
        sponsored.insert(u"pricing"_s, QJsonObject {{u"model"_s, u"free"_s}, {u"sponsor"_s, u"https://afdian.com/a/dev"_s}});

        QJsonObject freemium = base(u"dev.freemium"_s);
        freemium.insert(u"pricing"_s, QJsonObject {
            {u"model"_s, u"freemium"_s},
            {u"billing"_s, u"one-time"_s},
            {u"price"_s, QJsonObject {{u"zh"_s, u"  ¥19\n买断  "_s}, {u"en"_s, u"$2.99"_s}}},
            {u"trial"_s, u"基础免费\n高级功能需授权"_s},
            {u"url"_s, u"https://afdian.com/item/123"_s},
            {u"sponsor"_s, u"http://insecure.example/tip"_s},
        });
        freemium.insert(u"closedSource"_s, true); // not unreviewed-native: ignored

        QJsonObject paidClosed = base(u"dev.pro"_s);
        paidClosed.insert(u"review"_s, u"unreviewed-native"_s);
        paidClosed.insert(u"closedSource"_s, true);
        paidClosed.insert(u"pricing"_s, QJsonObject {
            {u"model"_s, u"paid"_s},
            {u"billing"_s, u"both"_s},
            {u"price"_s, QString(60, u'9')}, // capped at 40 chars
            {u"trial"_s, u"7 天免费试用"_s},
            {u"url"_s, u"https://store.example.com/pro"_s},
            {u"sponsor"_s, u"https://github.com/sponsors/dev"_s},
        });

        QJsonObject badModel = base(u"dev.badmodel"_s);
        badModel.insert(u"pricing"_s, QJsonObject {{u"model"_s, u"subscription-v9"_s}, {u"url"_s, u"https://example.com/buy"_s}});
        QJsonObject noUrl = base(u"dev.nourl"_s);
        noUrl.insert(u"pricing"_s, QJsonObject {{u"model"_s, u"paid"_s}});
        QJsonObject httpUrl = base(u"dev.httpurl"_s);
        httpUrl.insert(u"pricing"_s, QJsonObject {{u"model"_s, u"paid"_s}, {u"url"_s, u"http://example.com/buy"_s}});
        QJsonObject userInfoUrl = base(u"dev.userinfo"_s);
        userInfoUrl.insert(u"pricing"_s, QJsonObject {{u"model"_s, u"freemium"_s}, {u"url"_s, u"https://user:pass@example.com/buy"_s}});
        QJsonObject officialPaid = base(u"winshun.fake"_s);
        officialPaid.insert(u"pricing"_s, QJsonObject {{u"model"_s, u"paid"_s}, {u"url"_s, u"https://example.com/buy"_s}});
        QJsonObject badType = base(u"dev.badtype"_s);
        badType.insert(u"pricing"_s, u"paid"_s);

        const QByteArray json = QJsonDocument(QJsonObject {{u"schema"_s, 1},
            {u"plugins"_s, QJsonArray {sponsored, freemium, paidClosed, badModel, noUrl, httpUrl, userInfoUrl, officialPaid, badType}}}).toJson();
        QString error;
        const std::optional<gallery::Index> index = gallery::parse(json, u"https://example.com/index.json"_s, &error);
        QVERIFY2(index.has_value(), qPrintable(error));
        QCOMPARE(index->items.size(), 3u);
        QCOMPARE(index->skipped, 6);

        const gallery::Item* a = index->find(u"dev.free"_s);
        QVERIFY(a && a->pricing.model == gallery::PricingModel::Free && !a->pricing.isPaid());
        QCOMPARE(a->pricing.sponsor, u"https://afdian.com/a/dev"_s);
        QVERIFY(a->pricing.url.isEmpty() && !a->closedSource);

        const gallery::Item* b = index->find(u"dev.freemium"_s);
        QVERIFY(b && b->pricing.model == gallery::PricingModel::Freemium && b->pricing.billing == gallery::Billing::OneTime);
        QCOMPARE(b->pricing.price.pick(u"zh"_s), u"¥19 买断"_s);
        QCOMPARE(b->pricing.price.pick(u"en"_s), u"$2.99"_s);
        QCOMPARE(b->pricing.trial.pick(u"zh"_s), u"基础免费 高级功能需授权"_s);
        QCOMPARE(b->pricing.url, u"https://afdian.com/item/123"_s);
        QVERIFY(b->pricing.sponsor.isEmpty() && !b->closedSource);

        const gallery::Item* c = index->find(u"dev.pro"_s);
        QVERIFY(c && c->pricing.model == gallery::PricingModel::Paid && c->pricing.billing == gallery::Billing::Both);
        QCOMPARE(c->pricing.price.pick(u"zh"_s).size(), 40);
        QCOMPARE(c->pricing.url, u"https://store.example.com/pro"_s);
        QCOMPARE(c->pricing.sponsor, u"https://github.com/sponsors/dev"_s);
        QVERIFY(c->closedSource);

        QVERIFY(gallery::matchesFree(false, false));
        QVERIFY(gallery::matchesFree(true, false));
        QVERIFY(gallery::matchesFree(false, true));
        QVERIFY(!gallery::matchesFree(true, true));
        QVERIFY(gallery::isSafeHttpsUrl(u"https://afdian.com/item/1"_s));
        QVERIFY(!gallery::isSafeHttpsUrl(u"http://afdian.com/item/1"_s));
        QVERIFY(!gallery::isSafeHttpsUrl(u"file:///C:/calc.exe"_s));
        QVERIFY(!gallery::isSafeHttpsUrl(u"https://afdian.com/item/1\n"_s));

        // Direct unit check on updates::decide() for free -> paid transition.
        const std::optional<plugin::Manifest> installed = plugin::Manifest::parse(manifestOf(u"dev.freemium"_s, u"0.9.0"_s), &error);
        QVERIFY2(installed.has_value(), qPrintable(error));
        up::Installed have;
        have.local.userCopy = true;
        have.local.userVersion = u"0.9.0"_s;
        have.manifest = &*installed;
        have.enabled = true;
        have.paid = false;
        up::Policy policy {true, false, true, u"0.99.41"_s};
        const up::Decision first = up::decide(*b, have, policy, {}, QDateTime(QDate(2026, 11, 2), QTime(12, 0)));
        QVERIFY(first.action == up::Action::Ask && first.pricingChanged && !first.needsConsent);
        have.paid = true;
        const up::Decision second = up::decide(*b, have, policy, {}, QDateTime(QDate(2026, 11, 2), QTime(12, 0)));
        QVERIFY(second.action == up::Action::Install && !second.pricingChanged);
    }
};

} // namespace

QTEST_MAIN(Tst)
#include "tst_pluginupdates.moc"
