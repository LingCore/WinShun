// The computing pieces of the tools plugin (src/tools-plugin): the
// calculator, the unit conversions, colours and the codecs, at their edges.

#include "Calc.h"
#include "CalcHistory.h"
#include "CalcSelection.h"
#include "ChineseAmount.h"
#include "FileHold.h"
#include "Codec.h"
#include "Color.h"
#include "Units.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <string>

using namespace tools;
using namespace Qt::StringLiterals;

namespace {

double value(const std::string& expression)
{
    const calc::Result r = calc::evaluate(expression);
    if (!r.ok())
        return std::nan("");
    return r.value;
}

calc::Error errorOf(const std::string& expression)
{
    return calc::evaluate(expression).error;
}

QString qs(const std::string& s)
{
    return QString::fromStdString(s);
}

} // namespace

class TestTools : public QObject {
    Q_OBJECT

private slots:
    // 算出选中的算式: the results written into what was selected, and nothing
    // written over that is not a sum.
    void selectedSums_data()
    {
        QTest::addColumn<QString>("selected");
        QTest::addColumn<QString>("answered"); // empty: left as it is
        QTest::newRow("typed with =") << u"128 * 7+35="_s << u"128 * 7+35=931"_s;
        QTest::newRow("without") << u"(1200-380)/4"_s << u"(1200-380)/4=205"_s;
        QTest::newRow("an old result") << u"128*8+35 = 931"_s << u"128*8+35 = 1059"_s;
        QTest::newRow("full-width") << u"3×4＝"_s << u"3×4＝12"_s;
        QTest::newRow("no separators") << u"1000*1000"_s << u"1000*1000=1000000"_s;
        QTest::newRow("a double click's blank") << u"1+2 "_s << u"1+2=3 "_s;
        QTest::newRow("a page's blank") << u"1\u00A0+ 2="_s << u"1 + 2=3"_s;
        QTest::newRow("lines") << u"1+2=\n\n3*4\r"_s << u"1+2=3\r\n\r\n3*4=12\r\n"_s;
        QTest::newRow("words too") << u"1+2=\n合计"_s << QString();
        QTest::newRow("a number") << u"1,234.50"_s << QString();
        QTest::newRow("a word") << u"pi"_s << QString();
        QTest::newRow("a formula") << u"y=2x+1"_s << QString();
        QTest::newRow("an assignment") << u"2+3=x"_s << QString();
        QTest::newRow("by zero") << u"1/0="_s << QString();
        QTest::newRow("nothing") << u" \n"_s << QString();
    }
    void selectedSums()
    {
        QFETCH(QString, selected);
        QFETCH(QString, answered);
        const auto got = calc::answer(selected.toStdString());
        QCOMPARE(got ? qs(got->text) : QString(), answered);
        if (got)
            QVERIFY(!got->sums.empty() && !got->sums.front().plain.empty());
    }

    void calcArithmetic()
    {
        QCOMPARE(value("1+2*3"), 7.0);
        QCOMPARE(value("(1+2)*3"), 9.0);
        QCOMPARE(value("2^10"), 1024.0);
        QCOMPARE(value("2^3^2"), 512.0); // right-associative
        QCOMPARE(value("-2^2"), -4.0); // unary minus binds looser than the power
        QCOMPARE(value("(-2)^2"), 4.0);
        QCOMPARE(value("10/4"), 2.5);
        QCOMPARE(value("10 % 3"), 1.0); // the remainder
        QCOMPARE(value("200*15%"), 30.0); // a hundredth
        QCOMPARE(value("15%"), 0.15);
        QCOMPARE(value("5!"), 120.0);
        QCOMPARE(value("2(3+4)"), 14.0); // implied multiplication
        QCOMPARE(value("(1+2)(3+4)"), 21.0);
        QCOMPARE(value("1,000 + 1"), 1001.0); // thousands separators
        QCOMPARE(value("1e3"), 1000.0);
        QCOMPARE(value("0xff"), 255.0);
        QCOMPARE(value("0b101"), 5.0);
        QCOMPARE(value("--3"), 3.0);
        QCOMPARE(value("3 × 4 ÷ 2"), 6.0); // typographic operators
        QCOMPARE(value("（1＋2）＊3"), 9.0); // full-width ones
        QVERIFY(std::fabs(value("sqrt(2)") - 1.41421356) < 1e-6);
        QVERIFY(std::fabs(value("sin(rad(30))") - 0.5) < 1e-9);
        QVERIFY(std::fabs(value("2pi") - 6.2831853) < 1e-6);
        QVERIFY(std::fabs(value("log(1000)") - 3) < 1e-9);
        QVERIFY(std::fabs(value("ln(e)") - 1) < 1e-9);
        QCOMPARE(value("max(1, 5, 3)"), 5.0);
        QCOMPARE(value("min(4,2)"), 2.0);
        QCOMPARE(value("pow(2, 8)"), 256.0);
        QCOMPARE(value("abs(-3)"), 3.0);
        QCOMPARE(value("round(2.5)"), 3.0);
        QCOMPARE(value("mod(10, 4)"), 2.0);
        QCOMPARE(value("SQRT(16)"), 4.0); // names are not case-sensitive
    }

    void calcErrors()
    {
        QCOMPARE(errorOf(""), calc::Error::Empty);
        QCOMPARE(errorOf("   "), calc::Error::Empty);
        QCOMPARE(errorOf("1/0"), calc::Error::DivisionByZero);
        QCOMPARE(errorOf("5 % 0"), calc::Error::DivisionByZero);
        QCOMPARE(errorOf("mod(1, 0)"), calc::Error::DivisionByZero);
        QCOMPARE(errorOf("0^-1"), calc::Error::DivisionByZero);
        QCOMPARE(errorOf("1e308*10"), calc::Error::OutOfRange); // overflow
        QCOMPARE(errorOf("10^400"), calc::Error::OutOfRange);
        QCOMPARE(errorOf("171!"), calc::Error::OutOfRange);
        QCOMPARE(errorOf("(-1)!"), calc::Error::OutOfRange);
        QCOMPARE(errorOf("2.5!"), calc::Error::OutOfRange);
        QCOMPARE(errorOf("sqrt(-1)"), calc::Error::OutOfRange); // no real result
        QCOMPARE(errorOf("ln(0)"), calc::Error::OutOfRange);
        QCOMPARE(errorOf("1+"), calc::Error::Syntax);
        QCOMPARE(errorOf("(1+2"), calc::Error::Syntax);
        QCOMPARE(errorOf("1+2)"), calc::Error::Syntax);
        QCOMPARE(errorOf("*3"), calc::Error::Syntax);
        QCOMPARE(errorOf("1 2"), calc::Error::Syntax);
        QCOMPARE(errorOf("abc"), calc::Error::UnknownName);
        QCOMPARE(calc::evaluate("foo(1)").detail, std::string("foo"));
        QCOMPARE(errorOf("sqrt(1, 2)"), calc::Error::WrongArguments);
        QCOMPARE(errorOf("pow(2)"), calc::Error::WrongArguments);
        QCOMPARE(errorOf("max()"), calc::Error::WrongArguments);
        QCOMPARE(errorOf("0x"), calc::Error::Syntax);
        QCOMPARE(errorOf("0xZZ"), calc::Error::Syntax);
        QCOMPARE(errorOf("报告"), calc::Error::Syntax); // not a name, not a number
    }

    // The manifest's regex triggers decide which typed text reaches the
    // calculator without "=": a subtraction alone (#123) must, a date must not.
    void calcTriggerCoversSubtraction()
    {
        QFile file(QStringLiteral(WINSHUN_TOOLS_MANIFEST));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray commands = QJsonDocument::fromJson(file.readAll()).object().value(u"commands"_s).toArray();
        QVERIFY(!commands.isEmpty());
        QList<QRegularExpression> triggers;
        for (const QJsonValue t : commands.first().toObject().value(u"triggers"_s).toArray())
            triggers.append(QRegularExpression(t.toObject().value(u"regex"_s).toString()));
        QVERIFY(triggers.size() >= 3);
        // A trigger lets the text through, and the plugin does not take it
        // for a span of years (Tools.cpp, calc): the one thing it turns down
        // that computes.
        const auto fires = [&](const QString& text) {
            if (text.size() < 3 || text.size() > 64 || calc::looksLikeYearRange(text.toStdString()))
                return false;
            for (const QRegularExpression& re : triggers) {
                if (re.match(text).hasMatch())
                    return true;
            }
            return false;
        };
        for (const QString& yes : {u"99-9"_s, u"10 - 4"_s, u"10 -4"_s, u"5-3*2"_s, u"-5+3"_s, u"1+2"_s, u"3.5-1.5"_s, u"100 - 20 - 5"_s, u"2026 - 10"_s, u"1999-5000"_s, u"2024 - 2023"_s,
                 u"500-498-1"_s, u"1/2/2"_s, u"10/2/5"_s, u"-5-3-2"_s, u"1+2*3/4-5"_s,
                 u"5!!"_s, u"(5!)"_s, u"50%"_s, u"0xff"_s, u"0b101"_s, u"0o17"_s, u"5!+1"_s, u"100*50%"_s,
                 u"2024-1987"_s, u"2026-1999"_s, u"2000-2000"_s, u"2023 - 2024"_s, u"2024-1987-3"_s, u"1850-1900"_s}) // an age: the earlier year second (#281)
            QVERIFY2(fires(yes), qPrintable(yes));
        QVERIFY(calc::looksLikeYearRange("1998-2003"));
        QVERIFY(calc::looksLikeYearRange("1999-2000"));
        QVERIFY(!calc::looksLikeYearRange("2024-1987"));
        QVERIFY(!calc::looksLikeYearRange("2024-2024"));
        QVERIFY(!calc::looksLikeYearRange("2024-2100")); // no year of these two centuries
        QVERIFY(!calc::looksLikeYearRange("-199-2003"));
        QVERIFY(!calc::looksLikeYearRange("19a8-2003"));
        QVERIFY(!calc::looksLikeYearRange("1998-2003-1"));
        QVERIFY(!calc::looksLikeYearRange(""));
        QCOMPARE(value("2024-1987"), 37.0);
        // "=" after the sum, as on a calculator: asked for, a span of years too.
        const auto firesAsked = [&](const QString& text) {
            return std::ranges::any_of(triggers, [&](const QRegularExpression& re) { return re.match(text).hasMatch(); });
        };
        for (const QString& yes : {u"2024-1985="_s, u"1985-2024="_s, u"1+2 ="_s, u"3*(4+5)="_s, u"10/4＝"_s, u"2026-10="_s, u"-5+3="_s})
            QVERIFY2(firesAsked(yes), qPrintable(yes));
        for (const QString& no : {u"report="_s, u"a=1"_s, u"2024="_s, u"x-1="_s, u"=="_s, u"1+2=="_s})
            QVERIFY2(!firesAsked(no), qPrintable(no));
        std::string typed = "1985-2024 =";
        QVERIFY(calc::takeTrailingEquals(typed));
        QCOMPARE(typed, std::string("1985-2024"));
        typed = "10/4\xEF\xBC\x9D";
        QVERIFY(calc::takeTrailingEquals(typed));
        QCOMPARE(typed, std::string("10/4"));
        typed = "1+2";
        QVERIFY(!calc::takeTrailingEquals(typed));
        QCOMPARE(typed, std::string("1+2"));
        typed = "=";
        QVERIFY(calc::takeTrailingEquals(typed));
        QVERIFY(typed.empty());
        for (const QString& no : {u"2026-10"_s, u"2026-1"_s, u"2024-01-02"_s, u"1999-12"_s, u"2023-2024"_s, u"1998-2003"_s, u"400-800-1234"_s, u"2024-01-02 15:04"_s,
                 u"2024/01/02"_s, u"10/29/2026"_s, u"report-2"_s, u"99"_s, u"-5"_s, u"abc-9"_s})
            QVERIFY2(!fires(no), qPrintable(no));
        // What the plugin then computes.
        QCOMPARE(value("2023-2024"), -1.0); // "= 2023-2024" still computes
        QCOMPARE(value("99-9"), 90.0);
        QCOMPARE(value("10 - 4"), 6.0);
        QCOMPARE(value("100 - 20 - 5"), 75.0);
        QCOMPARE(value("500-498-1"), 1.0);
        QCOMPARE(value("1/2/2"), 0.25);
        QCOMPARE(value("1+2*3/4-5"), -2.5);
    }

    // The sums kept (CalcHistory): newest first, across a restart, the same
    // one twice in a row once, the old and the too many dropped.
    void calcHistory()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        // In a folder that is not there yet, with Chinese in its path.
        const std::string file = QDir::toNativeSeparators(folder.filePath(u"数据/calc-history.txt"_s)).toStdString();
        const long long now = 1'800'000'000;
        calc::History history;
        history.open(file, now);
        QVERIFY(history.records().empty());
        history.add({now - 120, "3633+1414+1698", "6,745", "6745"});
        history.add({now - 60, "1050 + 1490\t×\n2", "4,030", "4030"}); // on one line, whatever was typed
        history.add({now - 30, "1050 + 1490 × 2", "4,030", "4030"}); // again: once, at the later time
        history.add({now, "", "1", "1"}); // nothing to keep
        QCOMPARE(history.records().size(), 2u);
        QCOMPARE(history.records()[0], (calc::Record {now - 30, "1050 + 1490 × 2", "4,030", "4030"}));
        QCOMPARE(history.records()[1].expression, std::string("3633+1414+1698"));

        calc::History again; // another run
        again.open(file, now);
        QCOMPARE(again.records(), history.records());
        QVERIFY(!again.remove(now - 30, "something else"));
        QVERIFY(again.remove(now - 30, "1050 + 1490 × 2"));
        QCOMPARE(again.records().size(), 1u);
        // Held by another program as it is read: what was kept is not written over.
        {
            FileHold hold(QString::fromStdString(file));
            QVERIFY(hold.held());
            calc::History unread;
            unread.open(file, now);
            hold.let();
            unread.add({now, "2+2", "4", "4"});
            again.open(file, now);
            QCOMPARE(again.records().size(), 1u);
            QCOMPARE(again.records()[0].expression, std::string("3633+1414+1698"));
        }
        // A month on, the old one is gone; what is added then stays.
        calc::History later;
        later.open(file, now + calc::History::kKeepSeconds + 1);
        QVERIFY(later.records().empty());
        later.open(file, now);
        for (int i = 0; i < 205; ++i)
            later.add({now + i, std::to_string(i) + "+1", std::to_string(i + 1), std::to_string(i + 1)});
        QCOMPARE(later.records().size(), calc::History::kMost);
        QCOMPARE(later.records().front().expression, std::string("204+1"));
        QCOMPARE(later.records().back().expression, std::string("5+1"));
        later.clear();
        again.open(file, now);
        QVERIFY(again.records().empty());
        // A file that is no list of sums, and no file at all (kept in memory).
        QFile junk(QString::fromStdString(file));
        QVERIFY(junk.open(QIODevice::WriteOnly));
        junk.write("hello\n\t\t\t\n12\tx\n0\t1\t1\t1+0\nabc\t1\t1\t1+0\n1800000000\t3\t3\t1+2\r\n");
        junk.close();
        again.open(file, now);
        QCOMPARE(again.records().size(), 1u);
        QCOMPARE(again.records()[0], (calc::Record {1'800'000'000, "1+2", "3", "3"}));
        calc::History inMemory;
        inMemory.open({}, now);
        inMemory.add({now, "1+1", "2", "2"});
        QCOMPARE(inMemory.records().size(), 1u);

        // When, beside a sum: the time today, the day before that.
        const QDateTime noon(QDate(2026, 11, 15), QTime(12, 0));
        const auto when = [&](const QDateTime& t, bool chinese) {
            return qs(calc::whenText(t.toSecsSinceEpoch(), noon.toSecsSinceEpoch(), chinese));
        };
        QCOMPARE(when(QDateTime(QDate(2026, 11, 15), QTime(10, 36)), true), u"10:36"_s);
        QCOMPARE(when(QDateTime(QDate(2026, 11, 15), QTime(0, 5)), true), u"00:05"_s);
        QCOMPARE(when(QDateTime(QDate(2026, 11, 14), QTime(23, 59)), true), u"昨天 23:59"_s);
        QCOMPARE(when(QDateTime(QDate(2026, 11, 14), QTime(9, 0)), false), u"yesterday 09:00"_s);
        QCOMPARE(when(QDateTime(QDate(2026, 11, 3), QTime(18, 20)), true), u"11-03 18:20"_s);
    }

    void calcFormat()
    {
        QCOMPARE(qs(calc::format(7)), u"7"_s);
        QCOMPARE(qs(calc::format(1234567)), u"1,234,567"_s);
        QCOMPARE(qs(calc::format(1234567, true)), u"1234567"_s);
        QCOMPARE(qs(calc::format(-1234.5)), u"-1,234.5"_s);
        QCOMPARE(qs(calc::format(0.1 + 0.2)), u"0.3"_s); // 12 significant digits hide the binary dust
        QCOMPARE(qs(calc::format(2.5)), u"2.5"_s);
        QCOMPARE(qs(calc::format(1e20)), u"1e+20"_s);
        QCOMPARE(qs(calc::format(1.5e-12)), u"1.5e-12"_s);
        QCOMPARE(qs(calc::format(0)), u"0"_s);
        QCOMPARE(qs(calc::hex(255)), u"0xFF"_s);
        QCOMPARE(qs(calc::binary(5)), u"0b101"_s);
        QCOMPARE(qs(calc::octal(8)), u"0o10"_s);
        QCOMPARE(qs(calc::hex(-16)), u"-0x10"_s);
        QVERIFY(calc::hex(2.5).empty());
        QVERIFY(calc::hex(1e19).empty());
    }

    // The manifest the tests are compiled against (the one this source
    // ships with) has to stay a well-formed plugin manifest: the fields
    // the host validates are the ones here.
    void manifestIsValid()
    {
        QFile file(QStringLiteral(WINSHUN_TOOLS_MANIFEST));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        QVERIFY2(!document.isNull(), "the manifest is not JSON");
        const QJsonObject manifest = document.object();
        QCOMPARE(manifest.value(u"manifest"_s).toInt(), 1);
        QCOMPARE(manifest.value(u"id"_s).toString(), u"winshun.tools"_s);
        const QRegularExpression version(u"\\d+\\.\\d+\\.\\d+"_s);
        QVERIFY(version.match(manifest.value(u"version"_s).toString()).hasMatch());
        QVERIFY(manifest.value(u"runtime"_s).toObject().value(u"mode"_s).toString() == u"resident"_s);
        QStringList keywords;
        const QJsonArray commands = manifest.value(u"commands"_s).toArray();
        QVERIFY(!commands.isEmpty());
        QStringList fileCommands;
        for (const QJsonValue v : commands) {
            const QJsonObject command = v.toObject();
            QVERIFY2(!command.value(u"id"_s).toString().isEmpty(), "a command has no id");
            QVERIFY(!command.value(u"title"_s).isUndefined());
            // Keywords are unique and carry no spaces (docs/plugins.md); a
            // command of the file menu alone has none.
            const QJsonValue keyword = command.value(u"keyword"_s);
            if (!keyword.isUndefined()) {
                for (const QJsonValue k : keyword.isArray() ? keyword.toArray() : QJsonArray {keyword}) {
                    const QString word = k.toString();
                    QVERIFY2(!word.isEmpty() && !word.contains(u' '), qPrintable(word));
                    QVERIFY2(!keywords.contains(word), qPrintable(u"duplicate keyword "_s + word));
                    keywords.append(word);
                }
            }
            for (const QJsonValue t : command.value(u"triggers"_s).toArray()) {
                const QJsonObject trigger = t.toObject();
                if (trigger.contains(u"files"_s)) {
                    // A `files` trigger: a right-click menu item for the chosen
                    // files. One item per digest, a command each, one file,
                    // each gated on its own card switch.
                    const QJsonObject files = trigger.value(u"files"_s).toObject();
                    const QString id = command.value(u"id"_s).toString();
                    fileCommands.append(id);
                    QCOMPARE(files.value(u"kind"_s).toString(), u"file"_s);
                    QCOMPARE(files.value(u"max"_s).toInt(), 1);
                    QVERIFY(!files.value(u"title"_s).isUndefined());
                    const QString expectedIf = id == u"hash-md5"_s ? u"menuMd5"_s
                        : id == u"hash-sha1"_s ? u"menuSha1"_s : u"menuSha256"_s;
                    QCOMPARE(files.value(u"if"_s).toString(), expectedIf);
                    continue;
                }
                const QRegularExpression re(trigger.value(u"regex"_s).toString());
                QVERIFY2(re.isValid(), qPrintable(re.errorString()));
            }
        }
        fileCommands.sort();
        const QStringList expectedFileCommands {u"hash-md5"_s, u"hash-sha1"_s, u"hash-sha256"_s};
        QCOMPARE(fileCommands, expectedFileCommands);
        // The switches the menu items follow: three bools, on by default.
        QJsonObject settings;
        for (const QJsonValue s : manifest.value(u"settings"_s).toArray()) {
            const QJsonObject setting = s.toObject();
            settings.insert(setting.value(u"key"_s).toString(), setting);
        }
        QCOMPARE(settings.count(), 3);
        for (const QString key : {u"menuMd5"_s, u"menuSha1"_s, u"menuSha256"_s}) {
            QVERIFY2(settings.contains(key), qPrintable(key));
            QCOMPARE(settings.value(key).toObject().value(u"type"_s).toString(), u"bool"_s);
            // Only SHA-256 is on to begin with: three more rows on every file's menu is clutter.
            QCOMPARE(settings.value(key).toObject().value(u"default"_s).toBool(), key == u"menuSha256"_s);
        }
        // Every icon named for the commands is a Phosphor name (AGENTS.md).
        for (const QJsonValue v : commands) {
            const QString icon = v.toObject().value(u"icon"_s).toString();
            QVERIFY2(icon.startsWith(u"ph:"_s), qPrintable(icon));
        }
    }

    void unitsParse()
    {
        auto r = units::parse("12 inch to cm");
        QVERIFY(r);
        QCOMPARE(r->value, 12.0);
        QCOMPARE(qs(r->from->id), u"inch"_s);
        QCOMPARE(qs(r->to->id), u"cm"_s);
        r = units::parse("1.5 GB in MB");
        QVERIFY(r && r->to);
        QCOMPARE(qs(r->from->id), u"GB"_s);
        r = units::parse("12 in to cm"); // "in" the unit, "to" the separator
        QVERIFY(r && r->to);
        QCOMPARE(qs(r->from->id), u"inch"_s);
        r = units::parse("100 °F → °C");
        QVERIFY(r && r->to);
        QCOMPARE(qs(r->to->id), u"°C"_s);
        r = units::parse("3 斤 换成 kg");
        QVERIFY(r && r->to);
        QCOMPARE(qs(r->from->id), u"斤"_s);
        r = units::parse("12inch cm"); // no separator: a space
        QVERIFY(r && r->to);
        r = units::parse("12 inch"); // no target: the whole category
        QVERIFY(r && !r->to);
        r = units::parse("1,000 m to km");
        QVERIFY(r);
        QCOMPARE(r->value, 1000.0);
        QVERIFY(!units::parse("12 inch to kg")); // categories differ
        QVERIFY(!units::parse("12 furlong to m")); // unknown unit
        QVERIFY(!units::parse("inch to cm")); // no number
        QVERIFY(!units::parse("report"));
        QVERIFY(!units::parse(""));
        QVERIFY(units::find("GB") != units::find("gib")); // GB is Windows's 1024, GiB strictly so
        QVERIFY(units::find("GiB")->factor == units::find("GB")->factor);
        QVERIFY(units::find("g")->category == units::Category::Mass); // the gram, not GB
    }

    void unitsConvert()
    {
        const auto rowsOf = [](const char* text) { return units::convert(*units::parse(text)); };
        auto rows = rowsOf("12 inch to cm");
        QCOMPARE(rows.size(), std::size_t(1));
        QCOMPARE(qs(rows[0].value), u"30.48"_s);
        rows = rowsOf("100 f to c");
        QCOMPARE(qs(rows[0].value), u"37.77777778"_s);
        rows = rowsOf("0 c to f");
        QCOMPARE(qs(rows[0].value), u"32"_s);
        rows = rowsOf("-40 c to f");
        QCOMPARE(qs(rows[0].value), u"-40"_s);
        rows = rowsOf("0 k to c");
        QCOMPARE(qs(rows[0].value), u"-273.15"_s);
        rows = rowsOf("1.5 GB in MB");
        QCOMPARE(rows.size(), std::size_t(2)); // 1024 and 1000
        QCOMPARE(qs(rows[0].value), u"1536"_s);
        QCOMPARE(qs(rows[1].value), u"1500"_s);
        QVERIFY(rows[1].alternate);
        QCOMPARE(qs(rows[0].note), u"1 KB = 1024 B"_s); // the English note
        const auto zhRows = units::convert(*units::parse("1.5 GB in MB"), true);
        QCOMPARE(qs(zhRows[0].note), u"按 1024 算"_s);
        QCOMPARE(qs(zhRows[1].note), u"按 1000 算"_s);
        rows = rowsOf("1 GB to GiB");
        QCOMPARE(rows.size(), std::size_t(1)); // both 1024-based: one row, no alternate
        QCOMPARE(qs(rows[0].value), u"1"_s);
        QVERIFY(qs(rows[0].note).isEmpty());
        rows = rowsOf("1 GiB to MB");
        QCOMPARE(rows.size(), std::size_t(1)); // from is strictly 1024-based: no alternate
        QCOMPARE(qs(rows[0].value), u"1024"_s);
        QVERIFY(qs(rows[0].note).isEmpty());
        rows = rowsOf("1 GiB to gb");
        QCOMPARE(rows.size(), std::size_t(1)); // GiB is unambiguous: the 1024 reading only
        QCOMPARE(qs(rows[0].value), u"1"_s);
        QVERIFY(qs(rows[0].note).isEmpty());
        rows = rowsOf("1 斤 to g");
        QCOMPARE(qs(rows[0].value), u"500"_s);
        rows = rowsOf("2 h to min");
        QCOMPARE(qs(rows[0].value), u"120"_s);
        rows = rowsOf("1 mile to km");
        QCOMPARE(qs(rows[0].value), u"1.609344"_s);
        rows = rowsOf("1 亩 to m2");
        QCOMPARE(qs(rows[0].value), u"666.6666667"_s);
        rows = rowsOf("12 inch");
        QVERIFY(rows.size() > 8); // every other length unit
        QCOMPARE(qs(units::formatValue(1e30)), u"1e+30"_s);
        QCOMPARE(qs(units::formatValue(0)), u"0"_s);
    }

    void colorParse()
    {
        auto c = color::parse("#ff8800");
        QVERIFY(c);
        QCOMPARE(c->r, 255);
        QCOMPARE(c->g, 136);
        QCOMPARE(c->b, 0);
        QCOMPARE(c->a, 1.0);
        c = color::parse("#f80");
        QVERIFY(c && c->r == 255 && c->g == 136 && c->b == 0);
        c = color::parse("#ff880080");
        QVERIFY(c && std::fabs(c->a - 128.0 / 255) < 1e-9);
        c = color::parse("rgb(255, 136, 0)");
        QVERIFY(c && c->r == 255 && c->g == 136 && c->b == 0);
        c = color::parse("rgba(255 136 0 / 50%)");
        QVERIFY(c && std::fabs(c->a - 0.5) < 1e-9);
        c = color::parse("rgb(100%, 53%, 0%)");
        QVERIFY(c && c->r == 255 && c->g == 135);
        c = color::parse("hsl(32, 100%, 50%)");
        QVERIFY(c && c->r == 255 && c->g == 136 && c->b == 0);
        c = color::parse("HSLA(32deg 100% 50% / 0.5);");
        QVERIFY(c && c->r == 255 && std::fabs(c->a - 0.5) < 1e-9);
        c = color::parse("hsv(32, 100%, 100%)");
        QVERIFY(c && c->r == 255 && c->g == 136);
        QVERIFY(color::parse("#ff88")); // #rgba
        QVERIFY(!color::parse("#ff888"));
        QVERIFY(!color::parse("#gg0000"));
        QVERIFY(!color::parse("rgb(300, 0, 0)"));
        QVERIFY(!color::parse("rgb(1, 2)"));
        QVERIFY(!color::parse("hsl(0, 150%, 50%)"));
        QVERIFY(!color::parse("report"));
        QVERIFY(!color::parse(""));
    }

    void colorNotations()
    {
        const auto list = color::notations(*color::parse("#ff8800"));
        QCOMPARE(list.size(), std::size_t(4));
        QCOMPARE(qs(list[0].value), u"#FF8800"_s);
        QCOMPARE(qs(list[1].value), u"rgb(255, 136, 0)"_s);
        QCOMPARE(qs(list[2].value), u"hsl(32, 100%, 50%)"_s);
        QCOMPARE(qs(list[3].value), u"hsv(32, 100%, 100%)"_s);
        const auto translucent = color::notations(*color::parse("rgba(255, 136, 0, 0.5)"));
        QCOMPARE(qs(translucent[0].value), u"#FF880080"_s);
        QCOMPARE(qs(translucent[1].label), u"ARGB"_s);
        QCOMPARE(qs(translucent[1].value), u"#80FF8800"_s);
        QCOMPARE(qs(translucent[2].value), u"rgba(255, 136, 0, 0.5)"_s);
        // Round trips through HSL keep the channels.
        double h, s, l;
        color::toHsl(color::Color {30, 60, 90, 1}, h, s, l);
        const color::Color back = color::fromHsl(h, s, l);
        QVERIFY(std::abs(back.r - 30) <= 1 && std::abs(back.g - 60) <= 1 && std::abs(back.b - 90) <= 1);
    }

    void base64()
    {
        QCOMPARE(qs(codec::base64Encode("")), u""_s);
        QCOMPARE(qs(codec::base64Encode("f")), u"Zg=="_s);
        QCOMPARE(qs(codec::base64Encode("fo")), u"Zm8="_s);
        QCOMPARE(qs(codec::base64Encode("foo")), u"Zm9v"_s);
        QCOMPARE(qs(codec::base64Encode("你好")), u"5L2g5aW9"_s);
        QCOMPARE(qs(*codec::base64Decode("5L2g5aW9")), u"你好"_s);
        QCOMPARE(qs(*codec::base64Decode("Zm9v")), u"foo"_s);
        QCOMPARE(qs(*codec::base64Decode("Zg")), u"f"_s); // padding optional
        QCOMPARE(qs(*codec::base64Decode("Zm 9v\n")), u"foo"_s); // whitespace ignored
        QVERIFY(!codec::base64Decode("Zg!"));
        QVERIFY(!codec::base64Decode("Z")); // one leftover sextet
        QVERIFY(!codec::base64Decode(""));
        QVERIFY(codec::validUtf8("你好 hello"));
        QVERIFY(!codec::validUtf8(std::string("\xff\xfe", 2)));
        QVERIFY(!codec::validUtf8(std::string("\x01", 1)));
    }

    void hashes()
    {
        QCOMPARE(qs(codec::hashHex("md5", "")), u"d41d8cd98f00b204e9800998ecf8427e"_s);
        QCOMPARE(qs(codec::hashHex("md5", "abc")), u"900150983cd24fb0d6963f7d28e17f72"_s);
        QCOMPARE(qs(codec::hashHex("sha1", "abc")), u"a9993e364706816aba3e25717850c26c9cd0d89d"_s);
        QCOMPARE(qs(codec::hashHex("sha256", "abc")), u"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"_s);
        QCOMPARE(qs(codec::hashHex("sha256", "你好")), u"670d9743542cae3ea7ebe36af56bd53648b0a1126162e78d81a32934a711302e"_s);
        QVERIFY(codec::hashHex("crc32", "abc").empty()); // unknown
        const QString path = QDir::tempPath() + u"/wstools-hash.txt"_s;
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("abc");
        file.close();
        bool tooLarge = false;
        QCOMPARE(qs(codec::hashFileHex("sha256", path.toStdWString(), 1 << 20, &tooLarge)), u"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"_s);
        QVERIFY(!tooLarge);
        QVERIFY(codec::hashFileHex("sha256", path.toStdWString(), 2, &tooLarge).empty());
        QVERIFY(tooLarge);
        QVERIFY(codec::hashFileHex("sha256", L"C:\\no\\such\\file.bin", 1 << 20, &tooLarge).empty());
        QFile::remove(path);
    }

    void uuid()
    {
        const std::string a = codec::uuid4();
        const std::string b = codec::uuid4();
        QCOMPARE(a.size(), std::size_t(36));
        QVERIFY(a != b);
        QCOMPARE(a[14], '4'); // the version
        QVERIFY(a[19] == '8' || a[19] == '9' || a[19] == 'a' || a[19] == 'b'); // the variant
        QCOMPARE(a[8], '-');
    }

    void times()
    {
        auto m = codec::parseTimestamp("1700000000");
        QVERIFY(m);
        QCOMPARE(m->seconds, std::int64_t(1700000000));
        QCOMPARE(m->milliseconds, 0);
        QCOMPARE(qs(codec::formatUtc(*m)), u"2023-11-14 22:13:20"_s);
        QCOMPARE(qs(codec::formatIsoUtc(*m)), u"2023-11-14T22:13:20Z"_s);
        m = codec::parseTimestamp("1700000000123"); // milliseconds
        QVERIFY(m);
        QCOMPARE(m->seconds, std::int64_t(1700000000));
        QCOMPARE(m->milliseconds, 123);
        m = codec::parseTimestamp("1700000000.5");
        QVERIFY(m && m->milliseconds == 500);
        m = codec::parseTimestamp("1700000000123456"); // microseconds
        QVERIFY(m);
        QCOMPARE(m->seconds, std::int64_t(1700000000));
        QCOMPARE(m->milliseconds, 123);
        m = codec::parseTimestamp("1700000000123456789"); // nanoseconds
        QVERIFY(m);
        QCOMPARE(m->seconds, std::int64_t(1700000000));
        QCOMPARE(m->milliseconds, 123);
        m = codec::parseTimestamp("1 700 000 000");
        QVERIFY(m && m->seconds == 1700000000);
        QVERIFY(!codec::parseTimestamp("abc"));
        QVERIFY(!codec::parseTimestamp(""));
        QVERIFY(!codec::parseTimestamp("99999999999999999999")); // over 19 digits
        m = codec::parseTimestamp("999999999999999999"); // 18 nines: nanoseconds, year 2001
        QVERIFY(m && m->seconds == 999999999 && m->milliseconds == 999);
        m = codec::parseDate("2023-11-14T22:13:20Z");
        QVERIFY(m);
        QCOMPARE(m->seconds, std::int64_t(1700000000));
        m = codec::parseDate("2023-11-15 06:13:20+08:00");
        QVERIFY(m);
        QCOMPARE(m->seconds, std::int64_t(1700000000));
        m = codec::parseDate("2023/11/14 22:13:20 UTC");
        QVERIFY(m && m->seconds == 1700000000);
        m = codec::parseDate("2023-11-14T22:13:20.250Z");
        QVERIFY(m && m->milliseconds == 250);
        // Local time comes back as it went in.
        m = codec::parseDate("2024-01-02 15:04:05");
        QVERIFY(m);
        QCOMPARE(qs(codec::formatLocal(*m)), u"2024-01-02 15:04:05"_s);
        m = codec::parseDate("2024-01-02");
        QVERIFY(m);
        QCOMPARE(qs(codec::formatLocal(*m)), u"2024-01-02 00:00:00"_s);
        QVERIFY(!codec::parseDate("2024-13-02"));
        QVERIFY(!codec::parseDate("2024-01-02 25:00"));
        QVERIFY(!codec::parseDate("report"));
        QVERIFY(!codec::parseDate("2024-01-02 junk"));
        const QString iso = qs(codec::formatIsoLocal(*codec::parseTimestamp("1700000000")));
        QVERIFY(iso.startsWith(u"2023-11-1"));
        QVERIFY(iso.contains(u'T'));
        QVERIFY(iso.endsWith(u":00") || iso.endsWith(u":30") || iso.endsWith(u":45"));
    }

    void chineseAmount()
    {
        const auto ok = [&](std::string_view input, const QString& expected) {
            const winshun::ChineseAmountResult r = winshun::toChineseAmount(input);
            QVERIFY2(r.ok(), std::string(input).c_str());
            QCOMPARE(qs(r.text), expected);
        };
        const auto fail = [&](std::string_view input, winshun::ChineseAmountError expected) {
            const winshun::ChineseAmountResult r = winshun::toChineseAmount(input);
            QVERIFY2(!r.ok(), std::string(input).c_str());
            QCOMPARE(r.error, expected);
        };

        ok("123.02", u"壹佰贰拾叁元零贰分"_s);
        ok("0", u"零元整"_s);
        ok("0.00", u"零元整"_s);
        ok("-0.00", u"零元整"_s);
        ok("10", u"壹拾元整"_s);
        ok("15", u"壹拾伍元整"_s);
        ok("100", u"壹佰元整"_s);
        ok("100.5", u"壹佰元伍角整"_s);
        ok("100.50", u"壹佰元伍角整"_s);
        ok("100.05", u"壹佰元零伍分"_s);
        ok("100.45", u"壹佰元肆角伍分"_s);
        ok("0.5", u"伍角整"_s);
        ok("0.50", u"伍角整"_s);
        ok("0.05", u"伍分"_s);
        ok("0.52", u"伍角贰分"_s);
        ok(".5", u"伍角整"_s);
        ok("105", u"壹佰零伍元整"_s);
        ok("110", u"壹佰壹拾元整"_s);
        ok("1005", u"壹仟零伍元整"_s);
        ok("1010", u"壹仟零壹拾元整"_s);
        ok("10000", u"壹万元整"_s);
        ok("10005", u"壹万零伍元整"_s);
        ok("100000", u"壹拾万元整"_s);
        ok("100500", u"壹拾万零伍佰元整"_s);
        ok("107000.53", u"壹拾万柒仟元伍角叁分"_s);
        ok("10050000", u"壹仟零伍万元整"_s);
        ok("10000500", u"壹仟万零伍佰元整"_s);
        ok("100000000", u"壹亿元整"_s);
        ok("100000005", u"壹亿零伍元整"_s);
        ok("100050000", u"壹亿零伍万元整"_s);
        ok("1000000000000", u"壹万亿元整"_s);
        ok("1000200000000", u"壹万零贰亿元整"_s);
        ok("1000000000005", u"壹万亿零伍元整"_s);
        ok("9999999999999999.99", u"玖仟玖佰玖拾玖万玖仟玖佰玖拾玖亿玖仟玖佰玖拾玖万玖仟玖佰玖拾玖元玖角玖分"_s);

        // Currency symbols, thousands separators, sign, unit suffix, fullwidth digits, trailing zero decimals.
        ok("  ¥1,234.50  ", u"壹仟贰佰叁拾肆元伍角整"_s);
        ok("￥12,345,678.90", u"壹仟贰佰叁拾肆万伍仟陆佰柒拾捌元玖角整"_s);
        ok("RMB 123.02元", u"壹佰贰拾叁元零贰分"_s);
        ok("cny 88.00圆", u"捌拾捌元整"_s);
        ok("人民币 500", u"伍佰元整"_s);
        ok("-123.02", u"负壹佰贰拾叁元零贰分"_s);
        ok("-¥123.02", u"负壹佰贰拾叁元零贰分"_s);
        ok("¥-123.02", u"负壹佰贰拾叁元零贰分"_s);
        ok("１２３．０２", u"壹佰贰拾叁元零贰分"_s);
        ok("123.0200", u"壹佰贰拾叁元零贰分"_s);
        ok("100.000", u"壹佰元整"_s);

        // Reject invalid inputs, sub-fen decimals (never silently round), and overflow.
        fail("", winshun::ChineseAmountError::Invalid);
        fail("   ", winshun::ChineseAmountError::Invalid);
        fail(".", winshun::ChineseAmountError::Invalid);
        fail("¥", winshun::ChineseAmountError::Invalid);
        fail("abc", winshun::ChineseAmountError::Invalid);
        fail("123abc", winshun::ChineseAmountError::Invalid);
        fail("1.2.3", winshun::ChineseAmountError::Invalid);
        fail("1,23", winshun::ChineseAmountError::Invalid);
        fail(",123", winshun::ChineseAmountError::Invalid);
        fail("1000,000", winshun::ChineseAmountError::Invalid);
        fail("123.4,5", winshun::ChineseAmountError::Invalid);
        fail("123.456", winshun::ChineseAmountError::TooManyDecimals);
        fail("0.001", winshun::ChineseAmountError::TooManyDecimals);
        fail("10000000000000000", winshun::ChineseAmountError::TooLarge);
    }
};

QTEST_GUILESS_MAIN(TestTools)
#include "tst_tools.moc"
