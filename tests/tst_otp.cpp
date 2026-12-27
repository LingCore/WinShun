// The two-step codes plugin (src/otp-plugin, GitHub #812). Its parts built in
// again: the codes (RFC 6238's own table, Steam's letters), the ways a key is
// written down, the files other programs export (each fixture has the shape of
// a real export of that program), the file the accounts are kept in. Then
// WinShunOtp.exe itself over its pipe: a link typed, added, found by name and
// copied, and still there when it is started again.

#include "AccountOrder.h"
#include "Import.h"
#include "Store.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace otp;

namespace {

const std::string kRfcKey = "12345678901234567890";
const std::string kRfcText = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"; // the same in Base32
const std::string kOther = "JBSWY3DPEHPK3PXP"; // "Hello!" and DE AD BE EF

QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

std::filesystem::path pathOf(const QString& file)
{
    return std::filesystem::path(file.toStdWString());
}

} // namespace

class OtpTest : public QObject {
    Q_OBJECT

private slots:
    void accountOrdering()
    {
        const std::vector<Account> accounts {{.issuer = "Alpha", .name = "Work"}, {.issuer = "ALPHA", .name = "Home"},
            {.issuer = "Beta", .name = "Work", .used = 10}};
        const auto all = accountOrder(accounts, {}, false);
        QCOMPARE(all.size(), std::size_t(3));
        QCOMPARE(all[0].account, &accounts[0]);
        QCOMPARE(all[1].account, &accounts[1]);
        const auto found = accountOrder(accounts, "work  a", true);
        QCOMPARE(found.size(), std::size_t(2));
        QCOMPARE(found[0].account, &accounts[2]);
        QCOMPARE(found[1].account, &accounts[0]);
    }

    void codes_data()
    {
        QTest::addColumn<int>("algorithm");
        QTest::addColumn<QByteArray>("key");
        QTest::addColumn<qint64>("at");
        QTest::addColumn<QString>("code");
        const QByteArray sha1 = "12345678901234567890";
        const QByteArray sha256 = "12345678901234567890123456789012";
        const QByteArray sha512 = "1234567890123456789012345678901234567890123456789012345678901234";
        // RFC 6238, appendix B
        QTest::newRow("sha1 59") << 0 << sha1 << 59ll << u"94287082"_s;
        QTest::newRow("sha256 59") << 1 << sha256 << 59ll << u"46119246"_s;
        QTest::newRow("sha512 59") << 2 << sha512 << 59ll << u"90693936"_s;
        QTest::newRow("sha1 1111111109") << 0 << sha1 << 1111111109ll << u"07081804"_s;
        QTest::newRow("sha256 1234567890") << 1 << sha256 << 1234567890ll << u"91819424"_s;
        QTest::newRow("sha512 20000000000") << 2 << sha512 << 20000000000ll << u"47863826"_s;
    }
    void codes()
    {
        QFETCH(int, algorithm);
        QFETCH(QByteArray, key);
        QFETCH(qint64, at);
        Account a {.secret = key.toStdString(), .algorithm = static_cast<Algorithm>(algorithm), .digits = 8};
        QTEST(q(codeAt(a, at)), "code");
    }

    void codeShapes()
    {
        Account a {.secret = kRfcKey};
        QCOMPARE(q(codeAt(a, 59)), u"287082"_s); // the last six of 94287082
        QCOMPARE(secondsLeft(a, 59), 1);
        QCOMPARE(secondsLeft(a, 60), 30);
        a.period = 60;
        QCOMPARE(codeAt(a, 60), codeAt(a, 119));
        QCOMPARE(q(spaced("287082")), u"287 082"_s);
        QCOMPARE(q(spaced("94287082")), u"9428 7082"_s);
        a.period = 30;
        a.steam = true;
        const std::string steam = codeAt(a, 59);
        QCOMPARE(steam.size(), 5u);
        // The number behind 94287082 is 1094287082: its remainders by 26, in Steam's letters.
        QCOMPARE(q(steam), [] {
            const std::string letters = "23456789BCDFGHJKMNPQRTVWXY";
            QString out;
            for (unsigned value = 1094287082, i = 0; i < 5; ++i, value /= 26)
                out += QLatin1Char(letters[value % 26]);
            return out;
        }());
    }

    void base32()
    {
        QCOMPARE(base32Encode(kRfcKey), kRfcText);
        QCOMPARE(base32Decode("gezd gnbv-gy3t qojq GEZDGNBVGY3TQOJQ=="), std::optional(kRfcKey));
        for (std::size_t size = 1; size < 12; ++size) {
            const std::string bytes = std::string("\xff\x00\x81 any bytes", 13).substr(0, size);
            QCOMPARE(base32Decode(base32Encode(bytes)), std::optional(bytes));
        }
        QVERIFY(!base32Decode("GEZD1"));
        QVERIFY(!base32Decode(""));
        QVERIFY(looksLikeSecret("JBSW Y3DP EHPK 3PXP"));
        QVERIFY(looksLikeSecret("jbswy3dpehpk3pxp"));
        QVERIFY(!looksLikeSecret("internationalisation")); // a word
        QVERIFY(!looksLikeSecret("JBSWY3DP")); // short
        QVERIFY(!looksLikeSecret("https://example.com/abc234"));
    }

    void typed_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("name"); // "-": not a key
        QTest::newRow("name and key") << u"GitHub JBSWY3DPEHPK3PXP"_s << u"GitHub"_s;
        QTest::newRow("in groups") << u"Google Mail jbsw y3dp ehpk 3pxp jbsw y3dp"_s << u"Google Mail"_s;
        QTest::newRow("a name as long as a group") << u"Okta JBSW Y3DP EHPK 3PXP JBSW"_s << u"Okta"_s;
        QTest::newRow("no name") << u"JBSW Y3DP EHPK 3PXP"_s << u""_s;
        QTest::newRow("chinese") << u"阿里云 JBSWY3DPEHPK3PXP"_s << u"阿里云"_s;
        QTest::newRow("a search") << u"git hub alice"_s << u"-"_s;
        QTest::newRow("a long word") << u"internationalisation"_s << u"-"_s;
    }
    void typed()
    {
        QFETCH(QString, text);
        const std::optional<TypedKey> key = typedKey(text.toStdString());
        QTEST(key ? q(key->name) : u"-"_s, "name");
    }

    void links()
    {
        Parsed p = parseUri("otpauth://totp/ACME%20Co:john%40example.com?secret=" + kRfcText + "&issuer=ACME%20Co&algorithm=SHA256&digits=8&period=60");
        QCOMPARE(p.kind, Kind::Account);
        QCOMPARE(q(p.account.issuer), u"ACME Co"_s);
        QCOMPARE(q(p.account.name), u"john@example.com"_s);
        QCOMPARE(p.account.secret, kRfcKey);
        QCOMPARE(p.account.algorithm, Algorithm::Sha256);
        QCOMPARE(p.account.digits, 8);
        QCOMPARE(p.account.period, 60);
        // Written again and read again: the same.
        for (const Account& a : {p.account, Account {.issuer = "阿里云", .name = "a:b&c", .secret = kRfcKey}, Account {.issuer = "Steam", .secret = kRfcKey, .digits = 5, .steam = true}}) {
            const Parsed again = parseUri(toUri(a));
            QCOMPARE(again.kind, Kind::Account);
            QCOMPARE(q(again.account.issuer), q(a.issuer));
            QCOMPARE(q(again.account.name), q(a.name));
            QCOMPARE(again.account.secret, a.secret);
            QCOMPARE(again.account.algorithm, a.algorithm);
            QCOMPARE(again.account.digits, a.digits);
            QCOMPARE(again.account.period, a.period);
            QCOMPARE(again.account.steam, a.steam);
        }
        // An escaped colon, the issuer in the label only; a “+” for a space; no issuer at all.
        p = parseUri("OTPAUTH://TOTP/GitHub%3Aalice?secret=" + kOther);
        QCOMPARE(q(p.account.issuer), u"GitHub"_s);
        QCOMPARE(q(p.account.name), u"alice"_s);
        QCOMPARE(q(parseUri("otpauth://totp/x?issuer=Air+Canada&secret=" + kOther).account.issuer), u"Air Canada"_s);
        p = parseUri("otpauth://totp/alice?secret=" + kOther);
        QCOMPARE(q(p.account.issuer), u"alice"_s);
        QVERIFY(p.account.name.empty());
        p = parseUri("steam://" + kOther);
        QVERIFY(p.kind == Kind::Account && p.account.steam);

        QCOMPARE(parseUri("otpauth://hotp/a:b?counter=1&secret=" + kOther).kind, Kind::Counter);
        QCOMPARE(parseUri("otpauth://totp/a:b?secret=1").kind, Kind::Broken);
        QCOMPARE(parseUri("otpauth://totp/a:b").kind, Kind::Broken);
        QCOMPARE(parseUri("otpauth://").kind, Kind::Broken);
        QCOMPARE(parseUri("otpauth://totp/a?digits=99&secret=" + kOther).kind, Kind::Broken); // not guessed at
        QCOMPARE(parseUri("https://example.com").kind, Kind::Broken);
    }

    // Google Authenticator's transfer codes: its own encoding, checked by hand here.
    void migration()
    {
        const Import one = readAccounts("otpauth-migration://offline?data=CjEKCkhlbGxvId6tvu8SGEV4YW1wbGU6YWxpY2VAZ29vZ2xlLmNvbRoHRXhhbXBsZSABKAEwAhABGAEgACjr4JKK%2B%2F%2F%2F%2F%2F8B");
        QCOMPARE(one.accounts.size(), 1u);
        QCOMPARE(base32Encode(one.accounts[0].secret), kOther);
        QCOMPARE(q(one.accounts[0].issuer), u"Example"_s);
        QCOMPARE(q(one.accounts[0].name), u"alice@google.com"_s);
        QCOMPARE(one.parts, 1);

        const auto field = [](int number, const QByteArray& bytes) { return QByteArray(1, char(number << 3 | 2)) + char(bytes.size()) + bytes; };
        const auto count = [](int number, int value) { return QByteArray(1, char(number << 3)) + char(value); };
        const auto account = [&](const char* name, const char* issuer, const char* key, int algorithm, int digits, int type) {
            return field(1, field(1, key) + field(2, name) + field(3, issuer) + count(4, algorithm) + count(5, digits) + count(6, type));
        };
        const QByteArray data = account("bob", "SPDX", "aaaaaaaaaaaaaaaaaaaa", 2, 2, 2) + account("eve", "Issuu", "bbbbbbbbbbbbbbbbbbbb", 1, 1, 1)
            + count(2, 1) + count(3, 3) + count(4, 1);
        const Import second = readAccounts(("otpauth-migration://offline?data=" + data.toBase64().toPercentEncoding()).toStdString());
        QCOMPARE(second.accounts.size(), 1u);
        QCOMPARE(second.accounts[0].algorithm, Algorithm::Sha256);
        QCOMPARE(second.accounts[0].digits, 8);
        QCOMPARE(second.counters, 1);
        QCOMPARE(second.part, 1);
        QCOMPARE(second.parts, 3);
        QVERIFY(readAccounts("otpauth-migration://offline?data=%%%").accounts.empty());
        // Cut short anywhere: read as far as it goes, no further.
        for (qsizetype size = 0; size < data.size(); ++size)
            readAccounts(("otpauth-migration://offline?data=" + data.first(size).toBase64()).toStdString());
    }

    void files_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QString>("accounts"); // issuer/name/digits/period, "steam" for that kind
        QTest::addColumn<int>("counters");
        QTest::newRow("bitwarden json") << QByteArray(R"({"encrypted":false,"folders":[],"items":[
            {"id":"1","type":1,"name":"GitHub","login":{"uris":null,"username":"alice","password":"p","totp":"GEZD GNBV GY3T QOJQ GEZD GNBV GY3T QOJQ"},"collectionIds":null},
            {"id":"2","type":1,"name":"Shop","login":{"username":null,"totp":"otpauth:\/\/totp/SPDX:James?secret=JBSWY3DPEHPK3PXP&issuer=SPDX&algorithm=SHA256&digits=7&period=20"}},
            {"id":"3","type":1,"name":"Games","login":{"username":"bob","totp":"steam:\/\/KRSXG5CTMVRXEZLU"}},
            {"id":"4","type":1,"name":"No code","login":{"username":"x","password":"JBSWY3DPEHPK3PXQ","totp":null}},
            {"id":"5","type":2,"name":"A note","notes":"text","secureNote":{"type":0}}]})")
            << u"GitHub/alice/6/30, SPDX/James/7/20, Games/bob/5/30/steam"_s << 0;
        QTest::newRow("bitwarden csv") << QByteArray("folder,favorite,type,name,notes,fields,reprompt,login_uri,login_username,login_password,login_totp\r\n"
            ",,login,GitHub,\"two\nlines, \"\"quoted\"\"\",,0,,alice,p,GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ\r\n,,login,None,,,0,,bob,p,\r\n")
            << u"GitHub/alice/6/30"_s << 0;
        QTest::newRow("keepassxc csv") << QByteArray("\"Group\",\"Title\",\"Username\",\"Password\",\"URL\",\"Notes\",\"TOTP\",\"Icon\",\"Last Modified\",\"Created\"\n"
            "\"Root\",\"GitHub\",\"alice\",\"p\",\"\",\"\",\"otpauth://totp/GitHub:alice?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&period=30&digits=6&issuer=GitHub\",\"0\",\"\",\"\"\n")
            << u"GitHub/alice/6/30"_s << 0;
        QTest::newRow("1password csv") << QByteArray("Title,Url,Username,Password,OTPAuth,Favorite,Archived,Tags,Notes\n"
            "GitHub,https://github.com,alice,p,otpauth://totp/GitHub:alice?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&issuer=GitHub,false,false,,\n")
            << u"GitHub/alice/6/30"_s << 0;
        QTest::newRow("2fas") << QByteArray(R"({"services":[
            {"name":"Deno","secret":"GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ","otp":{"label":"Mason","account":"Mason","issuer":"Deno","digits":6,"period":30,"algorithm":"SHA1","tokenType":"TOTP","source":"Link"},"order":{"position":0}},
            {"name":"Issuu","secret":"JBSWY3DPEHPK3PXP","otp":{"account":"James","digits":6,"counter":1,"tokenType":"HOTP"}},
            {"name":"Boeing","secret":"KRSXG5CTMVRXEZLU","otp":{"account":"Sophia","digits":5,"period":30,"tokenType":"STEAM"}}],"groups":[],"schemaVersion":4})")
            << u"Deno/Mason/6/30, Boeing/Sophia/5/30/steam"_s << 1;
        QTest::newRow("aegis") << QByteArray(R"({"version":1,"header":{"slots":null,"params":null},"db":{"version":1,"entries":[
            {"type":"totp","uuid":"3ae6","name":"Mason","issuer":"Deno","icon":null,"info":{"secret":"GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ","algo":"SHA1","digits":6,"period":30}},
            {"type":"hotp","uuid":"84b5","name":"James","issuer":"Issuu","info":{"secret":"JBSWY3DPEHPK3PXP","algo":"SHA1","digits":6,"counter":1}},
            {"type":"steam","uuid":"99","name":"Sophia","issuer":"Boeing","info":{"secret":"KRSXG5CTMVRXEZLU","algo":"SHA1","digits":5,"period":30}}]}})")
            << u"Deno/Mason/6/30, Boeing/Sophia/5/30/steam"_s << 1;
        QTest::newRow("andotp") << QByteArray(R"([{"secret":"GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ","issuer":"Deno","label":"Mason","digits":7,"type":"TOTP","algorithm":"SHA256","period":20,"tags":[]}])")
            << u"Deno/Mason/7/20"_s << 0;
        QTest::newRow("stratum") << QByteArray(R"({"Authenticators":[{"Type":2,"Icon":null,"Issuer":"SPDX","Username":"James","Secret":"GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ","Pin":null,"Algorithm":1,"Digits":7,"Period":20,"Counter":0},
            {"Type":1,"Issuer":"Issuu","Username":"James","Secret":"JBSWY3DPEHPK3PXP","Algorithm":0,"Digits":6,"Period":30,"Counter":1},
            {"Type":4,"Issuer":"Boeing","Username":"Sophia","Secret":"KRSXG5CTMVRXEZLU","Algorithm":0,"Digits":5,"Period":30}],"Categories":[]})")
            << u"SPDX/James/7/20, Boeing/Sophia/5/30/steam"_s << 1;
        QTest::newRow("freeotp+") << QByteArray(R"({"tokenOrder":["Deno:Mason"],"tokens":[{"algo":"SHA1","counter":0,"digits":6,"issuerExt":"Deno","issuerInt":"Deno","label":"Mason","period":30,"secret":[-19,64,-59,-18,-5,-20,-50,34],"type":"TOTP"}]})")
            << u"Deno/Mason/6/30"_s << 0;
        QTest::newRow("proton") << QByteArray(R"({"version":1,"entries":[{"id":"1","content":{"uri":"otpauth:\/\/totp/Mason?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&issuer=Deno&algorithm=SHA1&digits=6&period=30","entry_type":"Totp","name":"Mason"},"note":null}]})")
            << u"Deno/Mason/6/30"_s << 0;
        QTest::newRow("ente, our own") << QByteArray("otpauth://totp/Deno:Mason?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&issuer=Deno&codeDisplay=%7B%22pinned%22%3Afalse%7D\r\n"
            "otpauth://hotp/Issuu:James?secret=JBSWY3DPEHPK3PXP&counter=1\r\notpauth://totp/Deno:again?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ\r\n")
            << u"Deno/Mason/6/30"_s << 1;
        QTest::newRow("nothing") << QByteArray("{\"name\": \"a\", \"items\": []}") << QString() << 0;
        QTest::newRow("a table of something else") << QByteArray("a,b\n1,2\n") << QString() << 0;
    }
    void files()
    {
        QFETCH(QByteArray, text);
        const auto told = [](const Import& from) {
            QStringList out;
            for (const Account& a : from.accounts)
                out << u"%1/%2/%3/%4%5"_s.arg(q(a.issuer), q(a.name)).arg(a.digits).arg(a.period).arg(a.steam ? u"/steam"_s : QString());
            return out.join(u", "_s);
        };
        const Import from = readAccounts(text.toStdString());
        QTEST(told(from), "accounts");
        QTEST(from.counters, "counters");
        QCOMPARE(from.broken, 0);
        QVERIFY(!from.encrypted);
        // As Notepad and Excel save it.
        QCOMPARE(told(readAccounts("\xEF\xBB\xBF" + text.toStdString())), told(from));
        const QString wide = QChar(0xFEFF) + QString::fromUtf8(text);
        QCOMPARE(told(readAccounts(std::string(reinterpret_cast<const char*>(wide.utf16()), static_cast<std::size_t>(wide.size()) * 2))), told(from));
    }

    void filesUnderAPassword()
    {
        for (const char* text : {R"({"encrypted":true,"passwordProtected":true,"salt":"a","data":"b"})", R"({"version":1,"header":{"slots":[{"type":1}]},"db":"AAAA"})",
                 R"({"services":[],"groups":[],"servicesEncrypted":"a:b:c","schemaVersion":4})", R"({"version":1,"salt":"a","content":"b"})"}) {
            const Import from = readAccounts(text);
            QVERIFY2(from.encrypted && from.accounts.empty(), text);
        }
    }

    void store()
    {
        QTemporaryDir folder;
        const std::filesystem::path file = pathOf(folder.filePath(u"new/accounts.dat"_s));
        Store first(file);
        QCOMPARE(first.load(), Store::State::Ready);
        QVERIFY(first.accounts().empty());
        QVERIFY(first.save({Account {.id = newId(), .issuer = "阿里云", .name = "a", .secret = kRfcKey, .algorithm = Algorithm::Sha512, .digits = 8, .period = 60, .used = 1800000000},
            Account {.id = newId(), .issuer = "Steam", .secret = std::string("\x00\xff\x01", 3), .digits = 5, .steam = true}}));

        Store second(file);
        QCOMPARE(second.load(), Store::State::Ready);
        QCOMPARE(second.accounts().size(), 2u);
        const Account& a = second.accounts()[0];
        QCOMPARE(a.id, first.accounts()[0].id);
        QCOMPARE(q(a.issuer), u"阿里云"_s);
        QCOMPARE(a.secret, kRfcKey);
        QCOMPARE(a.algorithm, Algorithm::Sha512);
        QCOMPARE(a.digits, 8);
        QCOMPARE(a.period, 60);
        QCOMPARE(a.used, 1800000000);
        QVERIFY(second.accounts()[1].steam);
        QCOMPARE(second.accounts()[1].secret, std::string("\x00\xff\x01", 3));

        // Nothing of it to be read in the file itself.
        QFile kept(folder.filePath(u"new/accounts.dat"_s));
        QVERIFY(kept.open(QIODevice::ReadOnly));
        const QByteArray bytes = kept.readAll();
        QVERIFY(!bytes.contains(kRfcText.c_str()) && !bytes.contains(kRfcKey.c_str()) && !bytes.contains("Steam"));
    }

    // From another Windows user or before a reinstall: said, and never written over.
    void storeOfSomebodyElse()
    {
        QTemporaryDir folder;
        const QString file = folder.filePath(u"accounts.dat"_s);
        const auto write = [&](const QByteArray& bytes) {
            QFile f(file);
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        QVERIFY(write("not for this user"));
        Store other(pathOf(file));
        QCOMPARE(other.load(), Store::State::Locked);
        QVERIFY(other.save({Account {.id = "1", .issuer = "x", .secret = kRfcKey}}));
        QCOMPARE(other.state(), Store::State::Ready);
        const QStringList kept = QDir(folder.path()).entryList({u"accounts.dat.*.locked"_s});
        QCOMPARE(kept.size(), 1);
        QFile old(folder.filePath(kept.first()));
        QVERIFY(old.open(QIODevice::ReadOnly));
        QCOMPARE(old.readAll(), "not for this user");
        QCOMPARE(Store(pathOf(file)).load(), Store::State::Ready);

        // In use by another program: what is in it is not known, so it is left as it is.
        const HANDLE held = ::CreateFileW(file.toStdWString().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(held != INVALID_HANDLE_VALUE);
        Store busy(pathOf(file));
        QCOMPARE(busy.load(), Store::State::Unreadable);
        QVERIFY(!busy.save({}));
        ::CloseHandle(held);
        QCOMPARE(busy.load(), Store::State::Ready);
        QCOMPARE(busy.accounts().size(), 1u);
    }

    void program()
    {
        QTemporaryDir data;
        const auto talk = [&](const QList<QJsonObject>& requests) {
            QProcess process;
            process.start(QStringLiteral(WINSHUN_OTP_EXE), QStringList());
            QList<QJsonObject> answers;
            if (!process.waitForStarted())
                return answers;
            const auto ask = [&](const QString& method, const QJsonObject& params, int id) {
                process.write(QJsonDocument(QJsonObject {{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, id}, {u"method"_s, method}, {u"params"_s, params}}).toJson(QJsonDocument::Compact) + '\n');
                QByteArray line;
                do {
                    if (!process.canReadLine() && !process.waitForReadyRead(10000))
                        return QJsonObject();
                    line = process.readLine();
                } while (QJsonDocument::fromJson(line).object().value(u"id"_s).toInt(-1) != id);
                return QJsonDocument::fromJson(line).object().value(u"result"_s).toObject();
            };
            ask(u"initialize"_s, {{u"dataDir"_s, data.path()}, {u"pluginDir"_s, data.path()}, {u"locale"_s, u"zh"_s}, {u"capabilities"_s, QJsonObject()}}, 1);
            int id = 1;
            for (const QJsonObject& r : requests)
                answers << ask(r.value(u"method"_s).toString(), r.value(u"params"_s).toObject(), ++id);
            ask(u"shutdown"_s, {}, ++id);
            process.waitForFinished(5000);
            return answers;
        };
        const auto query = [](const QString& text, const QString& source = u"launcher"_s) {
            return QJsonObject {{u"method"_s, u"query"_s}, {u"params"_s, QJsonObject {{u"queryId"_s, 1}, {u"command"_s, u"otp"_s}, {u"text"_s, text}, {u"source"_s, source}}}};
        };
        const auto act = [](const QJsonObject& item, const QString& text) {
            return QJsonObject {{u"method"_s, u"action"_s}, {u"params"_s, QJsonObject {{u"command"_s, u"otp"_s}, {u"action"_s, u"copy"_s}, {u"item"_s, item}, {u"text"_s, text}}}};
        };
        const auto row = [](const QJsonObject& answer, const QString& start) {
            for (const QJsonValue& item : answer.value(u"items"_s).toArray()) {
                if (item.toObject().value(u"id"_s).toString().startsWith(start))
                    return item.toObject();
            }
            return QJsonObject();
        };
        const QString link = u"otpauth://totp/GitHub:alice?secret=%1&issuer=GitHub"_s.arg(q(kRfcText));
        const QList<QJsonObject> added = talk({query(link), act({{u"id"_s, u"add-typed"_s}}, link), query(link), query(u"阿里云 JBSW Y3DP EHPK 3PXP"_s),
            act({{u"id"_s, u"add-typed"_s}}, u"阿里云 JBSW Y3DP EHPK 3PXP"_s), query(u"git"_s, u"command"_s)});
        QCOMPARE(added.size(), 6);
        QCOMPARE(row(added[0], u"add-typed"_s).value(u"title"_s).toString(), u"添加：GitHub（alice）"_s);
        QVERIFY(!QJsonDocument(added[0]).toJson().contains(kRfcText.c_str())); // the key goes back to nobody
        QCOMPARE(row(added[2], u"add-typed"_s).value(u"title"_s).toString(), u"已经有了：GitHub（alice）"_s);
        QCOMPARE(row(added[3], u"add-typed"_s).value(u"title"_s).toString(), u"添加：阿里云"_s);
        QVERIFY(row(added[5], u"account"_s).isEmpty()); // AI and ws.exe: no codes
        QVERIFY(!row(added[5], u"private"_s).isEmpty());

        const QList<QJsonObject> found = talk({query(u"ALI git"_s), query(u"阿里"_s), query(u"nothing"_s)});
        const std::int64_t at = QDateTime::currentSecsSinceEpoch();
        const Account github {.secret = kRfcKey};
        const QJsonObject git = row(found[0], u"account"_s);
        QVERIFY2(git.value(u"copy"_s).toString() == q(codeAt(github, at)) || git.value(u"copy"_s).toString() == q(codeAt(github, at - 5)), qPrintable(git.value(u"copy"_s).toString()));
        QVERIFY(git.value(u"secret"_s).toBool());
        QVERIFY(row(found[1], u"account"_s).value(u"title"_s).toString().endsWith(u"阿里云"_s));
        QVERIFY(row(found[2], u"account"_s).isEmpty());
        QVERIFY(!row(found[2], u"manage"_s).isEmpty());

        const QJsonArray copied = talk({act(git, u"git"_s)}).value(0).value(u"effects"_s).toArray();
        QCOMPARE(copied.at(0).toObject().value(u"type"_s).toString(), u"copy"_s);
        QVERIFY(copied.at(0).toObject().value(u"secret"_s).toBool());
        QCOMPARE(copied.at(0).toObject().value(u"text"_s).toString().size(), 6);
    }
};

QTEST_GUILESS_MAIN(OtpTest)
#include "tst_otp.moc"
