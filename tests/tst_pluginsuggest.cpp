// Lightweight content-matched plugin command suggestions (commands[].suggest):
// manifest validation, Catalog::suggestions() without waking plugin processes,
// Merge placement relative to local results, web fallback and live regex rows,
// and real-world patterns in the official plugin manifests.

#include "Catalog.h"
#include "Host.h"
#include "Manifest.h"
#include "Merge.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace ws;
using namespace ws::plugin;
using namespace Qt::StringLiterals;

namespace {

bool writeText(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}

struct ListSink final : RowSink {
    SearchResults rows;
    int current = 0;

    int count() const override { return static_cast<int>(rows.size()); }
    const SearchResult& row(int index) const override { return rows[index]; }
    int currentRow() const override { return current; }
    void assign(SearchResults r) override { rows = std::move(r); }
    void append(const SearchResults& r) override
    {
        for (const SearchResult& one : r)
            rows.append(one);
    }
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

SearchResult fileRow(const QString& name, bool recent = false)
{
    SearchResult r;
    r.name = name;
    r.path = u"C:\\Work\\"_s + name;
    r.recent = recent;
    r.score = 10;
    return r;
}

SearchResult appRow(const QString& name, int score, bool exact = false)
{
    SearchResult r;
    r.name = name;
    r.path = u"app:"_s + name;
    r.app = AppKind::Desktop;
    r.score = score;
    r.exact = exact;
    return r;
}

SearchResult webFallback(const QString& words)
{
    SearchResult r;
    r.name = u"百度"_s;
    r.path = u"winshun-web:baidu:"_s + words;
    r.app = AppKind::Web;
    r.keyword = u"baidu"_s;
    r.words = words;
    r.score = 0;
    return r;
}

Item makeItem(const QString& id, const QString& title, int score = 50)
{
    Item i;
    i.id = id;
    i.title = title;
    i.score = score;
    i.hasScore = true;
    return i;
}

QByteArray jsonBytes(const QJsonObject& o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QString repoFile(const QString& relative)
{
    QDir dir(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 8; ++i) {
        if (QFileInfo::exists(dir.filePath(u"CMakeLists.txt"_s)) && QFileInfo::exists(dir.filePath(relative)))
            return dir.filePath(relative);
        if (!dir.cdUp())
            break;
    }
    return {};
}

} // namespace

class TestPluginSuggest : public QObject {
    Q_OBJECT

private slots:
    void manifestParsesAndValidatesSuggest()
    {
        QString error;
        const QJsonObject good {
            {u"manifest"_s, 1},
            {u"id"_s, u"me.tr"_s},
            {u"name"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}},
            {u"version"_s, u"1.0.0"_s},
            {u"commands"_s, QJsonArray {
                QJsonObject {
                    {u"id"_s, u"tr"_s},
                    {u"keyword"_s, QJsonArray {u"tr"_s, u"fy"_s}},
                    {u"title"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}},
                    {u"run"_s, QJsonObject {{u"url"_s, u"https://example.com/?q=%s"_s}}},
                    {u"suggest"_s, QJsonArray {
                        QJsonObject {
                            {u"regex"_s, u"[A-Za-z]{2,}\\s+[A-Za-z]{2,}"_s},
                            {u"minLength"_s, 5},
                            {u"maxLength"_s, 2000},
                            {u"title"_s, QJsonObject {{u"zh"_s, u"翻译这段文字"_s}, {u"en"_s, u"Translate this text"_s}}},
                            {u"subtitle"_s, QJsonObject {{u"zh"_s, u"回车立即翻译"_s}, {u"en"_s, u"Enter to translate"_s}}},
                        },
                        QJsonObject {
                            {u"regex"_s, u"^otpauth://"_s},
                            {u"whenEmpty"_s, false},
                        },
                    }},
                },
            }},
        };
        const std::optional<Manifest> parsed = Manifest::parse(jsonBytes(good), &error);
        QVERIFY2(parsed.has_value(), qPrintable(error));
        QCOMPARE(parsed->commands.size(), 1);
        QCOMPARE(parsed->commands[0].suggest.size(), 2);
        const Suggest& first = parsed->commands[0].suggest[0];
        QCOMPARE(first.minLength, 5);
        QCOMPARE(first.maxLength, 2000);
        QVERIFY(first.whenEmpty);
        QCOMPARE(first.title.pick(u"zh"_s), u"翻译这段文字"_s);
        QCOMPARE(first.subtitle.pick(u"en"_s), u"Enter to translate"_s);
        const Suggest& second = parsed->commands[0].suggest[1];
        QCOMPARE(second.minLength, 1);
        QCOMPARE(second.maxLength, 4096);
        QVERIFY(!second.whenEmpty);

        // Invalid regex rejected.
        auto badRegex = good;
        QJsonArray cmds = badRegex.value(u"commands"_s).toArray();
        QJsonObject cmd = cmds[0].toObject();
        cmd.insert(u"suggest"_s, QJsonArray {QJsonObject {{u"regex"_s, u"[unclosed"_s}}});
        cmds[0] = cmd;
        badRegex.insert(u"commands"_s, cmds);
        QVERIFY(!Manifest::parse(jsonBytes(badRegex), &error).has_value());
        QVERIFY2(error.contains(u"regex"_s), qPrintable(error));

        // maxLength < minLength rejected.
        auto badRange = good;
        cmd.insert(u"suggest"_s, QJsonArray {QJsonObject {{u"regex"_s, u"abc"_s}, {u"minLength"_s, 20}, {u"maxLength"_s, 10}}});
        cmds[0] = cmd;
        badRange.insert(u"commands"_s, cmds);
        QVERIFY(!Manifest::parse(jsonBytes(badRange), &error).has_value());
        QVERIFY2(error.contains(u"maxLength"_s), qPrintable(error));

        // suggest without keyword rejected.
        auto noKeyword = good;
        cmd = good.value(u"commands"_s).toArray()[0].toObject();
        cmd.remove(u"keyword"_s);
        cmds[0] = cmd;
        noKeyword.insert(u"commands"_s, cmds);
        QVERIFY(!Manifest::parse(jsonBytes(noKeyword), &error).has_value());
        QVERIFY2(error.contains(u"keyword"_s), qPrintable(error));
    }

    void catalogMatchesSuggestionsWithoutRunningProcess()
    {
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/plugins"_s;
        const QJsonObject manifest {
            {u"manifest"_s, 1},
            {u"id"_s, u"me.tr"_s},
            {u"name"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}},
            {u"version"_s, u"1.0.0"_s},
            {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"missing.exe"_s}}},
            {u"commands"_s, QJsonArray {
                QJsonObject {
                    {u"id"_s, u"tr"_s},
                    {u"keyword"_s, QJsonArray {u"tr"_s, u"fy"_s}},
                    {u"title"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}},
                    {u"suggest"_s, QJsonArray {
                        QJsonObject {
                            {u"regex"_s, u"(?=.*[A-Za-z]{2,}\\s+.*[A-Za-z]{2,})"_s},
                            {u"minLength"_s, 4},
                            {u"maxLength"_s, 4000},
                            {u"title"_s, QJsonObject {{u"zh"_s, u"翻译这段文字"_s}, {u"en"_s, u"Translate this text"_s}}},
                        },
                        QJsonObject {
                            {u"regex"_s, u"^[A-Za-z ]+$"_s},
                            {u"minLength"_s, 4},
                        },
                    }},
                },
            }},
        };
        QVERIFY(writeText(userDir + u"/me.tr/plugin.json"_s, jsonBytes(manifest)));

        Host::Options opts;
        opts.userPluginDir = userDir;
        opts.dataRoot = dir.path() + u"/data"_s;
        Host host(opts);
        host.catalog().scan();
        host.catalog().setEnabled(QSet<QString> {u"me.tr"_s});

        const Catalog& catalog = host.catalog();
        // Matching input produces one deduplicated suggestion and never invokes Host::query().
        const QString sample = u"Unified stat ...... log guard"_s;
        QVERIFY(!host.query(sample, Scope::All, 1));
        const std::vector<Suggestion> found = catalog.suggestions(sample);
        QCOMPARE(found.size(), 1u);
        QCOMPARE(found[0].entry->id, u"me.tr"_s);
        QCOMPARE(found[0].command->id, u"tr"_s);
        QCOMPARE(found[0].keyword, u"tr"_s);
        QCOMPARE(found[0].text, sample);
        QVERIFY(found[0].whenEmpty);

        // Already in keyword mode or typing the lone keyword: no suggestion.
        QVERIFY(catalog.suggestions(u"tr Unified stat log guard"_s).empty());
        QVERIFY(catalog.suggestions(u"tr"_s).empty());

        // Keyword override is reflected in the suggestion's keyword; clearing keywords hides it.
        host.catalog().setKeywordOverrides({{u"me.tr/tr"_s, {u"fanyi"_s}}});
        const std::vector<Suggestion> renamed = catalog.suggestions(sample);
        QCOMPARE(renamed.size(), 1u);
        QCOMPARE(renamed[0].keyword, u"fanyi"_s);

        host.catalog().setKeywordOverrides({{u"me.tr/tr"_s, {}}});
        QVERIFY(catalog.suggestions(sample).empty());

        // Disabled plugin produces no suggestions.
        host.catalog().setKeywordOverrides({});
        host.catalog().setEnabled(QSet<QString> {});
        QVERIFY(catalog.suggestions(sample).empty());
    }

    void mergePlacesSuggestionsByEmptyStateAndScore()
    {
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/plugins"_s;
        const QJsonObject trManifest {
            {u"manifest"_s, 1},
            {u"id"_s, u"me.tr"_s},
            {u"name"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}},
            {u"version"_s, u"1.0.0"_s},
            {u"commands"_s, QJsonArray {
                QJsonObject {
                    {u"id"_s, u"tr"_s},
                    {u"keyword"_s, u"tr"_s},
                    {u"title"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}},
                    {u"run"_s, QJsonObject {{u"url"_s, u"https://example.com/?q=%s"_s}}},
                    {u"suggest"_s, QJsonArray {
                        QJsonObject {
                            {u"regex"_s, u"[A-Za-z]{2,}\\s+[A-Za-z]{2,}"_s},
                            {u"whenEmpty"_s, true},
                            {u"title"_s, QJsonObject {{u"zh"_s, u"翻译这段文字"_s}, {u"en"_s, u"Translate this text"_s}}},
                        },
                    }},
                },
            }},
        };
        const QJsonObject otpManifest {
            {u"manifest"_s, 1},
            {u"id"_s, u"me.otp"_s},
            {u"name"_s, u"OTP"_s},
            {u"version"_s, u"1.0.0"_s},
            {u"commands"_s, QJsonArray {
                QJsonObject {
                    {u"id"_s, u"otp"_s},
                    {u"keyword"_s, u"otp"_s},
                    {u"title"_s, u"Add OTP"_s},
                    {u"run"_s, QJsonObject {{u"url"_s, u"https://example.com/?otp=%s"_s}}},
                    {u"suggest"_s, QJsonArray {
                        QJsonObject {
                            {u"regex"_s, u"^otpauth://"_s},
                            {u"whenEmpty"_s, false},
                        },
                    }},
                },
            }},
        };
        const QJsonObject liveManifest {
            {u"manifest"_s, 1},
            {u"id"_s, u"me.live"_s},
            {u"name"_s, u"Live"_s},
            {u"version"_s, u"1.0.0"_s},
            {u"commands"_s, QJsonArray {
                QJsonObject {
                    {u"id"_s, u"calc"_s},
                    {u"keyword"_s, u"="_s},
                    {u"title"_s, u"Calc"_s},
                    {u"run"_s, QJsonObject {{u"url"_s, u"https://example.com/?c=%s"_s}}},
                },
            }},
        };
        QVERIFY(writeText(userDir + u"/me.tr/plugin.json"_s, jsonBytes(trManifest)));
        QVERIFY(writeText(userDir + u"/me.otp/plugin.json"_s, jsonBytes(otpManifest)));
        QVERIFY(writeText(userDir + u"/me.live/plugin.json"_s, jsonBytes(liveManifest)));

        Catalog catalog(userDir, {});
        catalog.scan();
        catalog.setEnabled({u"me.tr"_s, u"me.otp"_s, u"me.live"_s});

        // 1. No local results (only web fallback): whenEmpty suggestion takes row 0 above web fallback.
        {
            ListSink sink;
            Merge merge(sink, catalog);
            merge.setSuggestText(u"Enter 执行 · 关键词 %1"_s);
            const QString query = u"Unified stat log guard"_s;
            merge.begin(1, query);
            sink.assign({webFallback(query)});
            merge.namesShown(true);
            QCOMPARE(sink.names(), (QStringList {u"翻译这段文字"_s, u"百度"_s}));
            QVERIFY(isSuggestRow(sink.rows[0]));
            QVERIFY(!isHintRow(sink.rows[0]));
            QVERIFY(!sink.rows[0].plugin->favorite);
            QCOMPARE(sink.rows[0].plugin->setQuery, u"tr "_s + query);
            QCOMPARE(sink.rows[0].plugin->autocomplete, u"tr "_s + query);
            QCOMPARE(sink.rows[0].plugin->subtitle, u"Enter 执行 · 关键词 tr"_s);
            QVERIFY(merge.takeBetterFirstRow());

            // A live plugin result (score 50) still ranks above the suggestion row (score 35).
            merge.results(1, u"me.live"_s, u"calc"_s, {makeItem(u"r1"_s, u"30.48 cm"_s, 50)}, false, true);
            QCOMPARE(sink.names(), (QStringList {u"30.48 cm"_s, u"翻译这段文字"_s, u"百度"_s}));
        }

        // 2. Local file exists: whenEmpty suggestion stays completely out of the way.
        {
            ListSink sink;
            Merge merge(sink, catalog);
            merge.begin(2, u"Unified stat log guard"_s);
            sink.assign({fileRow(u"unified_stat_log_guard.txt"_s)});
            merge.namesShown(false);
            QCOMPARE(sink.names(), (QStringList {u"unified_stat_log_guard.txt"_s}));
        }

        // 3. whenEmpty: false appears even with local files, after exact/high-score apps and before files.
        {
            ListSink sink;
            Merge merge(sink, catalog);
            const QString uri = u"otpauth://totp/Example:me?secret=ABC"_s;
            merge.begin(3, uri);
            sink.assign({appRow(u"Authenticator"_s, 80), fileRow(u"otpauth.txt"_s)});
            merge.namesShown(false);
            QCOMPARE(sink.names(), (QStringList {u"Authenticator"_s, u"Add OTP"_s, u"otpauth.txt"_s}));
            QVERIFY(isSuggestRow(sink.rows[1]));
            QCOMPARE(sink.rows[1].plugin->setQuery, u"otp "_s + uri);
        }
    }

    void officialPluginManifestsSuggestExpectedInputs()
    {
        QTemporaryDir dir;
        const QString userDir = dir.path() + u"/plugins"_s;
        const QList<std::pair<QString, QString>> official {
            {u"winshun.translate"_s, u"src/translate-plugin/package/plugin.json"_s},
            {u"winshun.tools"_s, u"plugins/winshun.tools/plugin.json"_s},
            {u"winshun.otp"_s, u"src/otp-plugin/package/plugin.json"_s},
        };
        QSet<QString> ids;
        for (const auto& [id, rel] : official) {
            const QString src = repoFile(rel);
            QVERIFY2(!src.isEmpty(), qPrintable(rel));
            QFile f(src);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QVERIFY(writeText(userDir + u'/' + id + u"/plugin.json"_s, f.readAll()));
            ids.insert(id);
        }

        Catalog catalog(userDir, {});
        catalog.scan();
        for (const ws::plugin::Entry& e : catalog.entries())
            QVERIFY2(e.usable(), qPrintable(e.id + u": "_s + e.error));
        catalog.setEnabled(ids);

        const auto suggested = [&](const QString& input) {
            QStringList out;
            for (const Suggestion& s : catalog.suggestions(input))
                out.append(s.entry->id + u'/' + s.command->id);
            return out;
        };

        // English phrases / sentences -> translate
        QVERIFY(suggested(u"Unified stat ...... log guard"_s).contains(u"winshun.translate/tr"_s));
        QVERIFY(suggested(u"Failed to connect to the remote server."_s).contains(u"winshun.translate/tr"_s));
        // Foreign scripts -> translate
        QVERIFY(suggested(u"おはようございます"_s).contains(u"winshun.translate/tr"_s));
        QVERIFY(suggested(u"안녕하세요"_s).contains(u"winshun.translate/tr"_s));
        QVERIFY(suggested(u"Ошибка подключения"_s).contains(u"winshun.translate/tr"_s));
        // Single English word -> dictionary (offline lookup), not online tr
        QCOMPARE(suggested(u"ephemeral"_s), (QStringList {u"winshun.translate/dict"_s}));
        // Base64 -> b64
        QVERIFY(suggested(u"SGVsbG8gV29ybGQ="_s).contains(u"winshun.tools/b64"_s));
        // OTP link -> otp (whenEmpty: false)
        const auto otpHits = catalog.suggestions(u"otpauth://totp/GitHub:me?secret=JBSWY3DPEHPK3PXP"_s);
        QCOMPARE(otpHits.size(), 1u);
        QCOMPARE(otpHits[0].entry->id, u"winshun.otp"_s);
        QVERIFY(!otpHits[0].whenEmpty);

        // False-positive guards: paths, URLs, JSON, short/search filters must not suggest translate.
        for (const QString& noise : {
                 u"C:\\Program Files\\My App\\log guard.txt"_s,
                 u"\\\\server\\share\\my file.txt"_s,
                 u"https://github.com/LingCore/WinShun"_s,
                 u"{\"hello\": \"world\"}"_s,
                 u"ext:pdf annual report"_s,
                 u"年度工作报告"_s,
                 u"a b"_s,
             }) {
            QVERIFY2(!suggested(noise).contains(u"winshun.translate/tr"_s), qPrintable(noise));
        }
    }
};

QTEST_GUILESS_MAIN(TestPluginSuggest)
#include "tst_pluginsuggest.moc"
