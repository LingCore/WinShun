#include "NameSearch.h"
#include "NameFold.h"
#include "Query.h"
#include "AppCatalog.h"
#include "IndexService.h"
#include "SearchEngine.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>

using namespace ws;
using namespace Qt::StringLiterals;

class QuerySyntaxTest : public QObject {
    Q_OBJECT

private slots:
    void matching_data()
    {
        QTest::addColumn<QString>("query");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("expected");
        QTest::newRow("and-before-or") << u"report | summary 2024"_s << u"summary 2023.pdf"_s << false;
        QTest::newRow("or-first") << u"report | summary 2024"_s << u"report 2023.pdf"_s << true;
        QTest::newRow("or-second") << u"report | summary 2024"_s << u"summary 2024.pdf"_s << true;
        QTest::newRow("quoted-pipe") << u"\"a | b\""_s << u"a | b.txt"_s << true;
        QTest::newRow("extension-pipe") << u"ext:png|mp4"_s << u"clip.mp4"_s << true;
        QTest::newRow("prefix") << u"^IMG"_s << u"IMG_123.png"_s << true;
        QTest::newRow("prefix-no") << u"^IMG"_s << u"MY_IMG.png"_s << false;
        QTest::newRow("suffix") << u".pdf$"_s << u"report.pdf.bak"_s << false;
        QTest::newRow("whole-name") << u"^readme.md$"_s << u"README.md"_s << true;
        QTest::newRow("prefix-accented") << u"^über"_s << u"Überblick.pdf"_s << true;
        QTest::newRow("plain-accented") << u"über"_s << u"Überblick.pdf"_s << true;
        QTest::newRow("plain-latin") << u"lodz manana"_s << u"Łódź MAÑANA.txt"_s << true;
        QTest::newRow("plain-width") << u"ａB３"_s << u"AＢ3.txt"_s << true;
        QTest::newRow("plain-combining") << u"resume"_s << u"Re\u0301sume\u0301.pdf"_s << true;
        QTest::newRow("plain-ligatures") << u"strasse coeur"_s << u"STRAẞE Cœur.pdf"_s << true;
        QTest::newRow("plain-print-ligatures") << u"office"_s << u"Oﬃce.pdf"_s << true;
        QTest::newRow("plain-accents") << u"noel senor"_s << u"Noël Señor.pdf"_s << true;
        QTest::newRow("plain-parent") << u"cafe\\plan"_s << u"Café\\plan.txt"_s << true;
        QTest::newRow("plain-parent-word") << u"cafe plan"_s << u"Café\\plan.txt"_s << true;
        QTest::newRow("quoted-accent") << u"\"cafe\""_s << u"Café.pdf"_s << false;
        QTest::newRow("anchor-accent") << u"^cafe"_s << u"Café.pdf"_s << false;
        QTest::newRow("negative-accent") << u"pdf !cafe"_s << u"Café.pdf"_s << true;
        QTest::newRow("glob-accent") << u"cafe*"_s << u"Café.pdf"_s << false;
        QTest::newRow("superscript") << u"x2"_s << u"x².txt"_s << true;
        QTest::newRow("superscript-reverse") << u"m²"_s << u"面积m2.txt"_s << true;
        QTest::newRow("superscript-quoted") << u"\"m2\""_s << u"面积m².txt"_s << false;
        QTest::newRow("superscript-letter") << u"xn"_s << u"xⁿ.txt"_s << false;
        QTest::newRow("script-positions") << u"x²"_s << u"x₂.txt"_s << false;
        QTest::newRow("script-circle") << u"x②"_s << u"x².txt"_s << false;
        QTest::newRow("superscript-sign") << u"10-3"_s << u"10⁻³.txt"_s << false;
        QTest::newRow("circled-one") << u"步骤1"_s << u"步骤①.pdf"_s << true;
        QTest::newRow("circled-reverse") << u"第㉑章"_s << u"第２１章.pdf"_s << true;
        QTest::newRow("circled-mixed") << u"cafe10"_s << u"Café⑩.txt"_s << true;
        QTest::newRow("circled-parent") << u"步骤10\\图纸"_s << u"步骤⑩\\图纸.txt"_s << true;
        QTest::newRow("circled-quoted") << u"\"步骤1\""_s << u"步骤①.txt"_s << false;
        QTest::newRow("circled-not-tens") << u"第1"_s << u"第⑩章.pdf"_s << false;
        QTest::newRow("circled-not-units") << u"1章"_s << u"㉑章.pdf"_s << false;
        QTest::newRow("circled-not-year") << u"①"_s << u"2021.pdf"_s << false;
        QTest::newRow("circled-neighbors") << u"❷"_s << u"步骤①②③.pdf"_s << true;
        QTest::newRow("ordinary-still-substring") << u"1"_s << u"2021.pdf"_s << true;
        QTest::newRow("no-circled-letters") << u"abc"_s << u"ⓐbc.txt"_s << false;
        QTest::newRow("subscript") << u"h2o"_s << u"H₂O.txt"_s << true;
        QTest::newRow("subscript-reverse") << u"H₂O"_s << u"Ｈ２Ｏ.txt"_s << true;
        QTest::newRow("no-width-syntax") << u"！test"_s << u"test.txt"_s << false;
        QTest::newRow("no-mark-stripping-in-kana") << u"かき"_s << u"か\u3099き.pdf"_s << false;
        QTest::newRow("kana-hiragana") << u"さくら"_s << u"サクラ写真.jpg"_s << true;
        QTest::newRow("kana-katakana") << u"サクラ"_s << u"さくら写真.jpg"_s << true;
        QTest::newRow("kana-mixed") << u"東京ノート"_s << u"東京のーと.pdf"_s << true;
        QTest::newRow("kana-halfwidth") << u"がっこう"_s << u"ｶﾞｯｺｳ.pdf"_s << true;
        QTest::newRow("kana-halfwidth-reverse") << u"ﾊﾟｰﾃｨｰ"_s << u"ぱーてぃー.txt"_s << true;
        QTest::newRow("kana-composed") << u"ガイド"_s << u"か\u3099いと\u3099.txt"_s << true;
        QTest::newRow("kana-decomposed") << u"う\u3099ぁ"_s << u"ヴァイオリン.txt"_s << true;
        QTest::newRow("kana-small") << u"つ"_s << u"ッ.txt"_s << false;
        QTest::newRow("kana-voiced") << u"か"_s << u"ガ.txt"_s << false;
        QTest::newRow("kana-retain-mark") << u"か"_s << u"か\u3099.txt"_s << false;
        QTest::newRow("kana-retain-half-mark") << u"ｶ"_s << u"ｶﾞ.txt"_s << false;
        QTest::newRow("kana-semi-voiced") << u"ば"_s << u"ﾊﾟ.txt"_s << false;
        QTest::newRow("kana-long-vowel") << u"こひ"_s << u"コーヒー.txt"_s << false;
        QTest::newRow("kana-quoted") << u"\"かたかな\""_s << u"カタカナ.txt"_s << false;
        QTest::newRow("kana-exclusion") << u"txt !さくら"_s << u"サクラ.txt"_s << true;
        QTest::newRow("kana-parent") << u"がぞう\\春"_s << u"ｶﾞｿﾞｳ\\春.jpg"_s << true;
        QTest::newRow("kana-no-romaji") << u"sakura"_s << u"サクラ.txt"_s << false;
        QTest::newRow("kana-no-kanji") << u"さくら"_s << u"桜.jpg"_s << false;
        QTest::newRow("no-script-swap") << u"abc"_s << u"аbc.txt"_s << false; // Cyrillic а
        QTest::newRow("suffix-negated-cyrillic") << u"!отчёт$"_s << u"ИТОГОВЫЙ ОТЧЁТ"_s << false;
        QTest::newRow("no-pinyin-anchor") << u"^baogao"_s << u"报告.md"_s << false;
        QTest::newRow("regex") << u"regex:^IMG_\\d+\\.(jpg|png)$"_s << u"img_012.PNG"_s << true;
        QTest::newRow("re-alias") << u"re:^IMG_\\d+\\.(jpg|png)$"_s << u"img_012.PNG"_s << true;
        QTest::newRow("re-uppercase") << u"RE:^IMG_\\d+\\.(jpg|png)$"_s << u"IMG_a.png"_s << false;
        QTest::newRow("re-negative") << u"*.png !re:^temp"_s << u"temp123.png"_s << false;
        QTest::newRow("re-space") << u"re:\"^annual report\\.pdf$\""_s << u"Annual Report.pdf"_s << true;
        QTest::newRow("quoted-re-is-literal") << u"\"re:[\""_s << u"re:[.txt"_s << true;
        QTest::newRow("regex-not-number") << u"regex:^IMG_\\d+\\.(jpg|png)$"_s << u"IMG_a.png"_s << false;
        QTest::newRow("regex-case-escape") << u"regex:^\\D+$"_s << u"abc.png"_s << true;
        QTest::newRow("regex-roman-numeral") << u"re:ⅳ类"_s << u"Ⅳ类.txt"_s << true;
        QTest::newRow("regex-negative") << u"*.png !regex:^temp"_s << u"temp123.png"_s << false;
        QTest::newRow("regex-space") << u"regex:\"^annual report\\.pdf$\""_s << u"Annual Report.pdf"_s << true;
        QTest::newRow("quoted-regex-is-literal") << u"\"regex:[\""_s << u"regex:[.txt"_s << true;
        QTest::newRow("empty-quote-before-regex") << u"\"\" regex:^\\D+$"_s << u"abc.png"_s << true;
        QTest::newRow("empty-anchored") << u"^$"_s << u"file.txt"_s << false;
        QTest::newRow("old-pinyin") << u"bg !draft"_s << u"报告.txt"_s << true;
        QTest::newRow("program-initials") << u"hsm"_s << u"HiBit Startup Manager.exe"_s << true;
        QTest::newRow("shortcut-initials") << u"hsm"_s << u"HiBit Startup Manager.lnk"_s << true;
        QTest::newRow("camel-initials") << u"vsc"_s << u"VisualStudioCode.exe"_s << true;
        QTest::newRow("initials-in-order") << u"hms"_s << u"HiBit Startup Manager.exe"_s << false;
        QTest::newRow("initials-not-subsequence") << u"hsm"_s << u"Highstream.exe"_s << false;
        QTest::newRow("initials-not-document") << u"hsm"_s << u"HiBit Startup Manager.txt"_s << false;
        QTest::newRow("initials-filter") << u"hsm ext:exe"_s << u"HiBit Startup Manager.exe"_s << true;
        QTest::newRow("initials-regex-literal") << u"re:^hsm"_s << u"HiBit Startup Manager.exe"_s << false;
        QTest::newRow("empty-regex-match") << u"regex:.*"_s << u"anything.txt"_s << true;
    }

    void matching()
    {
        QFETCH(QString, query);
        QFETCH(QString, name);
        QFETCH(bool, expected);
        const auto parsed = parseQuery(query);
        QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
        QCOMPARE(NameMatcher(parsed).matchPath(u"D:\\work\\"_s + name, false) >= 0, expected);
    }

    // The search box's regex mode (Ctrl+R): every term a regex.
    void regexMode_data()
    {
        QTest::addColumn<QString>("query");
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("expected");
        QTest::newRow("whole") << u"^IMG_\\d{4}\\.(jpg|png)$"_s << u"img_2024.PNG"_s << true;
        QTest::newRow("whole-no") << u"^IMG_\\d{4}\\.(jpg|png)$"_s << u"IMG_24.png"_s << false;
        QTest::newRow("two-terms") << u"^IMG \\d{3}"_s << u"IMG_123.png"_s << true;
        QTest::newRow("two-terms-no") << u"^IMG \\d{3}"_s << u"IMG_12.png"_s << false;
        QTest::newRow("case") << u"(?-i)^IMG"_s << u"img_1.png"_s << false;
        QTest::newRow("case-yes") << u"(?-i)^IMG"_s << u"IMG_1.png"_s << true;
        QTest::newRow("ext") << u"^a\\d ext:txt"_s << u"a1.txt"_s << true;
        QTest::newRow("ext-no") << u"^a\\d ext:txt"_s << u"a1.md"_s << false;
        QTest::newRow("negated") << u"\\.png$ !^temp"_s << u"temp1.png"_s << false;
        QTest::newRow("or") << u"^a\\d$ | ^b"_s << u"b.txt"_s << true;
        QTest::newRow("quoted-space") << u"\"^annual report\""_s << u"Annual Report.pdf"_s << true;
        QTest::newRow("no-pinyin") << u"bg"_s << u"报告.txt"_s << false;
        QTest::newRow("backslash-not-path") << u"\\d+\\.log$"_s << u"run12.log"_s << true;
    }

    void regexMode()
    {
        QFETCH(QString, query);
        QFETCH(QString, name);
        QFETCH(bool, expected);
        const auto parsed = parseQuery(query, true);
        QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
        QCOMPARE(NameMatcher(parsed).matchPath(u"D:\\work\\"_s + name, false) >= 0, expected);
        QVERIFY(parseQuery(u"a["_s, true).error.size() > 0);
    }

    // GitHub #411: what every match must contain, looked for before the
    // expression runs; nothing when that is not sure.
    void regexLiteral_data()
    {
        QTest::addColumn<QString>("pattern");
        QTest::addColumn<QString>("literal");
        QTest::newRow("tail") << u"drive.*"_s << u"drive"_s;
        QTest::newRow("anchored") << u"^IMG_\\d+"_s << u"img_"_s;
        QTest::newRow("escaped-dot") << u"\\.pdf$"_s << u".pdf"_s;
        QTest::newRow("escaped-run") << u"file\\.txt"_s << u"file.txt"_s;
        QTest::newRow("optional-char") << u"colou?r"_s << u"colo"_s;
        QTest::newRow("optional-star") << u"abc*d"_s << u"ab"_s;
        QTest::newRow("counted") << u"x{2}yz"_s << u"yz"_s;
        QTest::newRow("counted-none") << u"ab{0,2}"_s << u"a"_s;
        QTest::newRow("class") << u"[abc]+def"_s << u"def"_s;
        QTest::newRow("class-bracket") << u"[]x]+def"_s << u"def"_s;
        QTest::newRow("group-alternatives") << u"img(jpg|png)$"_s << u"img"_s;
        QTest::newRow("han") << u"报告\\d+"_s << u"报告"_s;
        QTest::newRow("top-alternative") << u"abc|def"_s << QString();
        QTest::newRow("inline-option") << u"(?-i)^IMG"_s << QString();
        QTest::newRow("hex") << u"\\x41bc"_s << QString();
        QTest::newRow("backreference") << u"(a)\\1bc"_s << QString();
        QTest::newRow("cased-not-ascii") << u"Ä\\w"_s << QString();
        QTest::newRow("only-classes") << u"\\d{4}"_s << QString();
    }

    void regexLiteral()
    {
        QFETCH(QString, pattern);
        QFETCH(QString, literal);
        const auto parsed = parseQuery(pattern, true);
        QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
        QCOMPARE(parsed.terms.size(), std::size_t(1));
        QCOMPARE(QString::fromStdString(parsed.terms.front().literal), literal);
    }

    void regexModeInIndex()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        for (int i = 2; i <= 128; ++i)
            index.add(root, "img_" + std::to_string(i) + ".png", 0);
        const auto upper = index.add(root, "IMG_1.png", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto output = searchNames(index, NameMatcher(parseQuery(u"(?-i)^IMG_\\d"_s, true)), {.limit = 20}, pool, {});
        QCOMPARE(output.totalMatches, std::size_t(1));
        QCOMPARE(output.hits.front().id, upper);
    }

    void regexCaseEquivalents()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        index.add(root, "Disk.txt", 0);
        index.add(root, "Diſk.txt", 0);
        index.add(root, "DisK.txt", 0);
        index.add(root, "Skip.txt", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        for (const auto& text : {u"^disk"_s, u"re:disk.*"_s, u"re:(disk|drive)"_s}) {
            const auto out = searchNames(index, NameMatcher(parseQuery(text)), {}, pool, {});
            QCOMPARE(out.totalMatches, std::size_t {3});
        }
    }

    void pinyinInsideLongNames()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        const auto bank = index.add(root, "年度银行账单明细.xlsx", 0);
        const auto user = index.add(root, "年度用户账单明细.xlsx", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        // 行 usually reads xing. The penalty for hang can lower a match's
        // rank, but must not drop it when it covers little of the name.
        const NameMatcher initials(parseQuery(u"yh"_s));
        const auto found = searchNames(index, initials, {}, pool, {});
        QCOMPARE(found.hits.size(), std::size_t {2});
        QCOMPARE(found.hits.at(0).id, user);
        QCOMPARE(found.hits.at(1).id, bank);
        const NameMatcher full(parseQuery(u"yinhang"_s));
        QVERIFY(full.matchPath(index.path(bank), false) >= 0);
        QVERIFY(full.matchName(index.name(bank)) >= 0);
        QCOMPARE(searchNames(index, full, {}, pool, {}).totalMatches, std::size_t {1});
    }

    void programInitialsInIndexAndApps()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        const auto program = index.add(root, "HiBit Startup Manager.exe", 0);
        index.add(root, "HiBit Startup Manager.txt", 0);
        index.add(root, "Highstream.exe", 0);
        WorkerPool pool(2);
        const auto query = parseQuery(u"hsm"_s);
        {
            const auto lock = index.readLock();
            const auto output = searchNames(index, NameMatcher(query), {.limit = 20}, pool, {});
            QCOMPARE(output.totalMatches, std::size_t(1));
            QCOMPARE(output.hits.front().id, program);
        }
        AppInfo app;
        app.name = u"HiBit Startup Manager"_s;
        app.id = u"test.hibit"_s;
        app.target = u"T:\\HiBit Startup Manager.exe"_s;
        app.prepare();
        const auto found = searchApps({app}, query, NameMatcher(query), {});
        QCOMPARE(found.size(), std::size_t(1));
    }

    void latinInIndexAndApps()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        index.add(root, "Straße.pdf", 0);
        const auto literal = index.add(root, "Strasse.pdf", 0);
        index.add(root, "ＳＴＲＡＳＳＥ.pdf", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto search = [&](const QString& text, bool fuzzy = false) {
            return searchNames(index, NameMatcher(parseQuery(text), fuzzy), {.limit = 20}, pool, {});
        };
        QCOMPARE(search(u"\"strass\""_s).totalMatches, 1u);
        const auto found = search(u"strasse"_s);
        QCOMPARE(found.totalMatches, 3u);
        QCOMPARE(found.hits.front().id, literal);
        QCOMPARE(search(u"\"strasse\""_s).totalMatches, 1u);
        QCOMPARE(search(u"straße"_s).totalMatches, 3u);
        QCOMPARE(search(u"strasse pdf"_s).totalMatches, 3u);
        QCOMPARE(search(u"strasse"_s, true).totalMatches, 3u);
        auto filtered = parseQuery(u"pdf"_s);
        filtered.conditions = parseConditions({u"strasse"_s});
        QCOMPARE(searchNames(index, NameMatcher(filtered), {}, pool, {}).totalMatches, 1u);
        QCOMPARE(search(u"strasse !straße"_s).totalMatches, 2u);
        QCOMPARE(search(u"strasse ext:pdf"_s).totalMatches, 3u);

        AppInfo app;
        app.name = u"Straße"_s;
        app.id = u"test.street"_s;
        app.target = u"T:\\street.exe"_s;
        app.prepare();
        const auto query = parseQuery(u"strasse"_s);
        QCOMPARE(searchApps({app}, query, NameMatcher(query), {}).size(), 1u);
    }

    void circledNumbers()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        const auto plain = index.add(root, "步骤10.pdf", 0);
        const auto circled = index.add(root, "步骤⑩.pdf", 0);
        index.add(root, "步骤①.pdf", 0);
        index.add(root, "步骤㉑.pdf", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto search = [&](const QString& text) {
            return searchNames(index, NameMatcher(parseQuery(text)), {.limit = 20}, pool, {});
        };
        // Typing a second digit can introduce a new hit absent from the prefix cache.
        QCOMPARE(search(u"步骤1"_s).totalMatches, 2u);
        const auto ten = search(u"步骤10"_s);
        QCOMPARE(ten.totalMatches, 2u);
        QCOMPARE(ten.hits.front().id, plain);
        const auto reverse = search(u"步骤⑩"_s);
        QCOMPARE(reverse.totalMatches, 2u);
        QCOMPARE(reverse.hits.front().id, circled);
        QCOMPARE(search(u"步骤①"_s).totalMatches, 1u);
        QCOMPARE(search(u"1"_s).totalMatches, 2u);
        QCOMPARE(search(u"10"_s).totalMatches, 2u);
        QCOMPARE(search(u"\"步骤10\""_s).totalMatches, 1u);
        QCOMPARE(search(u"步骤10 !⑩"_s).totalMatches, 1u);
        QCOMPARE(search(u"步骤１"_s).totalMatches, 2u);
        QCOMPARE(search(u"步骤１０"_s).totalMatches, 2u);

        AppInfo app;
        app.name = u"绘图助手⑩"_s;
        app.id = u"test.drawing"_s;
        app.target = u"T:\\drawing.exe"_s;
        app.prepare();
        const auto query = parseQuery(u"绘图助手10"_s);
        QCOMPARE(searchApps({app}, query, NameMatcher(query), {}).size(), 1u);
    }

    void circledNumberSpellings()
    {
        const QString symbols = u"⓪①②③④⑤⑥⑦⑧⑨⑩⑪⑫⑬⑭⑮⑯⑰⑱⑲⑳㉑㉒㉓㉔㉕㉖㉗㉘㉙㉚㉛㉜㉝㉞㉟㊱㊲㊳㊴㊵㊶㊷㊸㊹㊺㊻㊼㊽㊾㊿"_s;
        const auto check = [](QChar c, int number) {
            const QString plain = u"第%1章"_s.arg(number);
            const QString circled = u"第%1章"_s.arg(c);
            QVERIFY2(NameMatcher(parseQuery(plain)).matchName(circled.toStdString()) >= 0, qPrintable(circled));
            QVERIFY2(NameMatcher(parseQuery(circled)).matchName(plain.toStdString()) >= 0, qPrintable(plain));
            const auto span = namefold::span(circled, QString::number(number));
            QVERIFY(span && span->first == 1 && span->second == 1);
        };
        QCOMPARE(symbols.size(), 51);
        for (int i = 0; i < symbols.size(); ++i)
            check(symbols[i], i);
        check(u'⓿', 0);
        for (int i = 0; i < 10; ++i) {
            for (char16_t first : {u'❶', u'➀', u'➊', u'⓵'})
                check(QChar(static_cast<char16_t>(first + i)), i + 1);
            check(QChar(static_cast<char16_t>(u'⓫' + i)), i + 11);
        }
    }

    void scriptDigits()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        index.add(root, "x⁰¹²³⁴⁵⁶⁷⁸⁹.pdf", 0);
        index.add(root, "x₀₁₂₃₄₅₆₇₈₉.pdf", 0);
        const auto plain = index.add(root, "x0123456789.pdf", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto hits = searchNames(index, NameMatcher(parseQuery(u"x0123456789"_s)), {}, pool, {});
        QCOMPARE(hits.totalMatches, 3u);
        QCOMPARE(hits.hits.front().id, plain);
        QCOMPARE(namefold::span(u"水 H₂O", u"h2o"), (std::pair<qsizetype, qsizetype> {2, 3}));
    }

    void chineseSpellings()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        const auto original = index.add(root, "项目报告.pdf", 0);
        const auto traditional = index.add(root, "項目報告.pdf", 0);
        index.add(root, "項目报告.pdf", 0);
        index.add(root, "項目Café².txt", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        using Mode = NameMatcher::Spelling;
        const auto search = [&](const QString& text, Mode mode = NameMatcher::Spelling::Chinese) {
            return searchNames(index, NameMatcher(parseQuery(text), false, mode), {.limit = 20}, pool, {});
        };
        QCOMPARE(search(u"项目报告"_s, Mode::Flexible).totalMatches, 1u);
        const auto simplified = search(u"项目报告"_s);
        QCOMPARE(simplified.totalMatches, 3u);
        QCOMPARE(simplified.hits.front().id, original);
        const auto reverse = search(u"項目報告"_s);
        QCOMPARE(reverse.totalMatches, 3u);
        QCOMPARE(reverse.hits.front().id, traditional);
        QCOMPARE(search(u"项目報告"_s).totalMatches, 3u);
        QCOMPARE(search(u"\"项目报告\""_s).totalMatches, 1u);
        QCOMPARE(search(u"项目 报告 !項目"_s).totalMatches, 1u);
        QCOMPARE(search(u"项目c"_s, Mode::Flexible).totalMatches, 0u);
        QCOMPARE(search(u"项目cafe2"_s).totalMatches, 1u);
        QCOMPARE(search(u"项目cafe2"_s, Mode::Flexible).totalMatches, 0u);
        QCOMPARE(search(u"项目报告"_s, Mode::Flexible).totalMatches, 1u);
        QCOMPARE(search(u"项目报告 ext:pdf"_s).totalMatches, 3u);
        QCOMPARE(search(u"项目报告 | 未知"_s).totalMatches, 3u);
        const NameMatcher path(parseQuery(u"档案\\后台"_s), false, Mode::Chinese);
        QVERIFY(path.matchPath(u"T:\\檔案\\後臺.txt"_s, false) >= 0);
        QCOMPARE(namefold::span(u"📁項目Café²", u"项目cafe2", true), (std::pair<qsizetype, qsizetype> {2, 7}));
        AppInfo app;
        app.name = u"圖書館"_s;
        app.id = u"test.library"_s;
        app.target = u"T:\\library.exe"_s;
        app.prepare();
        const auto query = parseQuery(u"图书馆"_s);
        QVERIFY(searchApps({app}, query, NameMatcher(query), {}).empty());
        QCOMPARE(searchApps({app}, query, NameMatcher(query, false, Mode::Chinese), {}).size(), 1u);
    }

    void chineseSearchRequest()
    {
        QVERIFY(homophoneQueries(parseQuery(u"\"图书馆\""_s)).empty());
        const auto guesses = homophoneQueries(parseQuery(u"\"图书馆\" 年度报高"_s));
        QVERIFY(!guesses.empty());
        QCOMPARE(guesses.front().terms.front().text, std::string("图书馆"));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.filePath(u"index"_s), options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            const auto root = index->addRoot("T:");
            index->add(root, "图书馆.pdf", 0);
            index->add(root, "圖書館.pdf", 0);
        }
        SearchEngine engine(&service);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        for (const bool enabled : {false, true, false}) {
            SearchEngine::Request request;
            request.scope = Scope::Files;
            request.text = u"图书馆"_s;
            request.matchChineseVariants = enabled;
            spy.clear();
            engine.submit(std::move(request));
            QVERIFY(!spy.isEmpty() || spy.wait(5000));
            const auto rows = spy.first().at(1).value<SearchResults>();
            QCOMPARE(rows.size(), enabled ? 2u : 1u);
            QCOMPARE(rows.front().name, u"图书馆.pdf"_s);
        }
    }

    void distinctVariants()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        for (const auto name : {"发", "發", "髮", "x2", "x²", "x₂", "x②"})
            index.add(root, name, 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto count = [&](const QString& text) {
            const NameMatcher matcher(parseQuery(text), false, NameMatcher::Spelling::Chinese);
            return searchNames(index, matcher, {}, pool, {}).totalMatches;
        };
        QCOMPARE(count(u"发"_s), 3u);
        QCOMPARE(count(u"髮"_s), 2u);
        QCOMPARE(count(u"發"_s), 2u);
        QCOMPARE(count(u"x2"_s), 4u);
        QCOMPARE(count(u"x²"_s), 2u);
        QCOMPARE(count(u"x₂"_s), 2u);
        QCOMPARE(count(u"x②"_s), 2u);
        QCOMPARE(namefold::span(u"發发", u"髮", true), (std::pair<qsizetype, qsizetype> {1, 1}));
        QCOMPARE(namefold::span(u"x₂x2", u"x²"), (std::pair<qsizetype, qsizetype> {2, 2}));
    }

    void kanaInIndexAndApps()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        const auto original = index.add(root, "がいど.pdf", 0);
        index.add(root, "ガイド.pdf", 0);
        index.add(root, "ｶﾞｲﾄﾞ.pdf", 0);
        index.add(root, "か\u3099いと\u3099.pdf", 0);
        index.add(root, "かいど.pdf", 0);
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto search = [&](const QString& text) {
            return searchNames(index, NameMatcher(parseQuery(text)), {.limit = 20}, pool, {});
        };
        QCOMPARE(search(u"か"_s).totalMatches, 1u);
        QCOMPARE(search(u"か\u3099"_s).totalMatches, 4u);
        QCOMPARE(search(u"ｶ"_s).totalMatches, 1u);
        QCOMPARE(search(u"ｶﾞ"_s).totalMatches, 4u);
        const auto hits = search(u"がいど"_s);
        QCOMPARE(hits.totalMatches, 4u);
        QCOMPARE(hits.hits.front().id, original);
        QCOMPARE(search(u"\"がいど\""_s).totalMatches, 1u);
        QCOMPARE(search(u"ガイド ext:pdf"_s).totalMatches, 4u);
        QCOMPARE(search(u"がいど !ガイド"_s).totalMatches, 3u);

        AppInfo app;
        app.name = u"ｶﾞｲﾄﾞ"_s;
        app.id = u"test.guide"_s;
        app.target = u"T:\\guide.exe"_s;
        app.prepare();
        const auto query = parseQuery(u"がいど"_s);
        QCOMPARE(searchApps({app}, query, NameMatcher(query), {}).size(), 1u);
    }

    void kanaVoicing()
    {
        // Cross-check the half-width spelling table and its legal sound marks
        // against Qt on individual syllables, never normalize a whole path.
        for (char16_t base = u'ｦ'; base <= u'ﾝ'; ++base) {
            for (char16_t sound : {char16_t {}, u'ﾞ', u'ﾟ'}) {
                QString half {QChar(base)};
                if (sound)
                    half += QChar(sound);
                const auto full = half.normalized(QString::NormalizationForm_KC);
                if (full.size() != 1)
                    continue;
                QCOMPARE(namefold::queryKey(half.toStdString()), full.toStdString());
                const auto span = namefold::span(half, full);
                QVERIFY(span && span->first == 0 && span->second == half.size());
            }
        }
        // The automatic fallback must not undo the syllable boundary check.
        const NameMatcher autoMatch(parseQuery(u"ｶｲﾄ"_s), true);
        QVERIFY(autoMatch.matchName("ｶﾞｲﾄﾞ") < 0);
        QVERIFY(autoMatch.matchName("ｶｲﾄﾞ") < 0);
        QVERIFY(autoMatch.matchName("ｶｲﾄ") >= 0);
        QVERIFY(NameMatcher(parseQuery(u"かいと"_s), true).matchName("かいと\u3099") < 0);
        QVERIFY(NameMatcher(parseQuery(u"fz:ｶｲﾄ"_s)).matchName("ｶﾞｲﾄﾞ") >= 0);
    }

    void spellingHighlightOffsets()
    {
        const auto check = [](QStringView name, QStringView term, QStringView marked) {
            const auto span = namefold::span(name, term);
            QVERIFY(span.has_value());
            QCOMPARE(name.sliced(span->first, span->second), marked);
        };
        check(u"🗺 Straße.pdf", u"strasse", u"Straße");
        check(u"Straße.pdf", u"ss", u"ß");
        check(u"Łódź Re\u0301sume\u0301.pdf", u"resume", u"Re\u0301sume\u0301");
        check(u"東京 ＡＢＣ３", u"abc3", u"ＡＢＣ３");
        check(u"Œuvre.txt", u"oe", u"Œ");
        check(u"Oﬃce.txt", u"ffi", u"ﬃ");
        check(u"Strasse.pdf", u"straße", u"Strasse");
        check(u"🗂 第㉑章.pdf", u"21", u"㉑");
        check(u"第２１章.pdf", u"㉑", u"２１");
        check(u"⑩、①", u"1", u"①");
        check(u"2021 - 1", u"①", u"1");
        check(u"①②③", u"❷", u"②");
        check(u"🗾 ｶﾞｲﾄﾞ.pdf", u"がいど", u"ｶﾞｲﾄﾞ");
        check(u"東京 は\u309aん", u"パン", u"は\u309aん");
        check(u"ｶﾞとカ", u"か", u"カ");
        check(u"ガイド", u"ｶﾞｲﾄﾞ", u"ガイド");
    }

    void invalidQueries()
    {
        for (const auto& text : {u"regex:["_s, u"regex:"_s, u"re:["_s, u"re:"_s, u"report |"_s, u"| report"_s, u"a | | b"_s, u"\"\" regex:["_s}) {
            const auto query = parseQuery(text);
            QVERIFY2(!query.error.isEmpty(), qPrintable(text));
            QVERIFY(!query.isEmpty());
            QVERIFY(NameMatcher(query).matchPath(u"D:\\report.txt"_s, false) < 0);
        }
    }

    void branchMetadataAndFolderCaches()
    {
        FileIndex index;
        const auto root = index.addRoot("T:");
        const auto docs = index.add(root, "docs", EntryFlag::Directory);
        const auto images = index.add(root, "images", EntryFlag::Directory);
        const auto large = index.add(docs, "report.pdf", 0);
        const auto small = index.add(docs, "tiny.pdf", 0);
        const auto photo = index.add(images, "report.png", 0);
        index.setSize(large, packSize(2 * 1024 * 1024));
        index.setSize(small, packSize(1024));
        const auto query = parseQuery(u"ext:pdf size:>1mb | images report"_s);
        QVERIFY(query.hasFilters());
        WorkerPool pool(2);
        const auto lock = index.readLock();
        const auto output = searchNames(index, NameMatcher(query), {.limit = 20}, pool, {});
        QCOMPARE(output.totalMatches, std::size_t(2));
        QVERIFY(std::ranges::any_of(output.hits, [&](const auto& hit) { return hit.id == large; }));
        QVERIFY(std::ranges::any_of(output.hits, [&](const auto& hit) { return hit.id == photo; }));
        QVERIFY(std::ranges::none_of(output.hits, [&](const auto& hit) { return hit.id == small; }));
    }

    void typeKeywordPosition_data()
    {
        QTest::addColumn<QString>("query");
        QTest::addColumn<QString>("words");
        QTest::addColumn<int>("type");
        QTest::newRow("leading") << u":folder 报告"_s << u"报告"_s << -2;
        QTest::newRow("suffix") << u"down :folder"_s << u"down"_s << -2;
        QTest::newRow("trailing-colon") << u"folder: 报告"_s << u"报告"_s << -2;
        QTest::newRow("trailing-both") << u"down folder:"_s << u"down"_s << -2;
        QTest::newRow("middle") << u"annual :pic report"_s << u"annual report"_s << 0;
        QTest::newRow("case") << u"report PIC:"_s << u"report"_s << 0;
        QTest::newRow("quoted") << u"\":folder\""_s << u"\":folder\""_s << -1;
        QTest::newRow("unclosed-quote") << u"\"report :folder"_s << u"\"report :folder"_s << -1;
        QTest::newRow("quoted-words") << u"\"annual report\" :folder"_s << u"\"annual report\""_s << -2;
        QTest::newRow("unknown") << u"report :unknown"_s << u"report :unknown"_s << -1;
        QTest::newRow("drive") << u"C:"_s << u"C:"_s << -1;
        QTest::newRow("path") << u"C:\\work\\folder:"_s << u"C:\\work\\folder:"_s << -1;
        QTest::newRow("empty") << QString() << QString() << -1;
        // The colon a Chinese input method types (GitHub #599).
        QTest::newRow("wide-leading") << u"：folder 报告"_s << u"报告"_s << -2;
        QTest::newRow("wide-trailing") << u"报告 pic："_s << u"报告"_s << 0;
        QTest::newRow("wide-alone") << u"PIC："_s << QString() << 0;
        QTest::newRow("wide-quoted") << u"\"：folder\""_s << u"\"：folder\""_s << -1;
        QTest::newRow("wide-unknown") << u"报告："_s << u"报告："_s << -1;
        QTest::newRow("wide-in-a-name") << u"报告：pic"_s << u"报告：pic"_s << -1;
        QTest::newRow("colon-alone") << u"："_s << u"："_s << -1;
    }

    void typeKeywordPosition()
    {
        QFETCH(QString, query);
        QFETCH(QString, words);
        QFETCH(int, type);
        const FileTypes types {{u"图片"_s, {u"png"_s}, u"pictures"_s, u"pic"_s},
            {u"视频"_s, {u"mp4"_s}, u"videos"_s, u"video"_s}};
        const auto result = splitFileTypeQuery(query, types, u"folder");
        QCOMPARE(result.words, words);
        QCOMPARE(result.type.value_or(-1), type);
    }

    // 名称 in the panel's filters (GitHub #457): the boxes as one condition.
    void nameConditionFromItsBoxes()
    {
        QCOMPARE(nameCondition({}, u"  "_s, u"\"\""_s), QString());
        const auto finds = [](const QString& condition, const char* name) {
            const ParsedQuery q = parseQuery(condition);
            if (!q.error.isEmpty() || q.terms.empty())
                return false;
            const QString text = QString::fromUtf8(name);
            return std::ranges::all_of(q.terms, [&](const QueryTerm& term) {
                return term.regex && term.expression.match(text).hasMatch() != term.negated;
            });
        };
        const QString starts = nameCondition(u"IMG_2026"_s, {}, {});
        QVERIFY(finds(starts, "img_20260101.jpg")); // any case
        QVERIFY(!finds(starts, "my IMG_2026.jpg"));
        // Spaces and what a regular expression would read otherwise are the name's own.
        const QString spaced = nameCondition(u" 年度 报告 (终"_s, {}, {});
        QVERIFY(finds(spaced, "年度 报告 (终稿).docx"));
        QVERIFY(!finds(spaced, "年度报告 (终稿).docx"));
        // The end: before the extension, or with it.
        const QString ends = nameCondition({}, u"终稿"_s, {});
        QVERIFY(finds(ends, "报告终稿.docx"));
        QVERIFY(finds(ends, "报告终稿"));
        QVERIFY(!finds(ends, "终稿报告.docx"));
        QVERIFY(!finds(ends, "报告终稿.tar.gz"));
        QVERIFY(finds(nameCondition({}, u".tar.gz"_s, {}), "报告终稿.tar.gz"));
        QVERIFY(finds(nameCondition({}, u".DOCX"_s, {}), "报告.docx"));
        QVERIFY(!finds(nameCondition({}, u".doc"_s, {}), "报告.docx"));
        // Not these words, none of them; "!" typed out of habit means the same.
        const QString lacks = nameCondition({}, {}, u"草稿  !副本 a.b"_s);
        QCOMPARE(parseQuery(lacks).terms.size(), 3u);
        QVERIFY(finds(lacks, "报告.docx"));
        QVERIFY(!finds(lacks, "报告草稿.docx"));
        QVERIFY(!finds(lacks, "报告 - 副本.docx"));
        QVERIFY(!finds(lacks, "A.B.txt"));
        QVERIFY(finds(lacks, "axb.txt")); // the dot is a dot
        // Every included word is literal, in any order, never in a parent folder.
        const QString contains = nameCondition({}, {}, {}, u"  V2  a.b  ! "_s);
        const NameMatcher matcher(parseQuery(contains));
        QVERIFY(matcher.matchPath(u"D:\\work\\!报告A.B-v2终稿.txt"_s, false) >= 0);
        QVERIFY(matcher.matchPath(u"D:\\work\\!报告AxB-v2终稿.txt"_s, false) < 0);
        QVERIFY(matcher.matchPath(u"D:\\v2\\!报告A.B终稿.txt"_s, false) < 0);
        QVERIFY(!finds(contains, "报告A.B-v2终稿.txt"));
        QCOMPARE(nameCondition({}, {}, {}, u" \"\" "_s), QString());
        // All four at once, quotes dropped.
        const QString all = nameCondition(u"\"报告\""_s, u"v2"_s, u"草稿"_s, u"财务"_s);
        QCOMPARE(parseQuery(all).terms.size(), 4u);
        QVERIFY(finds(all, "报告_财务_v2.pdf"));
        QVERIFY(!finds(all, "报告_v2.pdf"));
        QVERIFY(!finds(all, "报告财务草稿_v2.pdf"));
        QVERIFY(!finds(all, "报告财务_v3.pdf"));
    }

    // Quick filters named by keyword among what is typed (splitQuickFilterQuery).
    void quickFilterKeywords()
    {
        const QuickFilters filters {{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s}, {u"大 PDF"_s, u"ext:pdf size:>10mb"_s, u"bigpdf"_s},
            {u"没有前缀"_s, u"ext:txt"_s, {}}};
        const auto split = [&](const QString& text) { return splitQuickFilterQuery(text, filters); };
        QCOMPARE(split(u":nobin 报告"_s).words, u"报告"_s);
        QCOMPARE(split(u":nobin 报告"_s).filters, (QList<int> {0}));
        QCOMPARE(split(u"报告 NoBin:"_s).words, u"报告"_s); // after, any case
        QCOMPARE(split(u"报告 NoBin:"_s).filters, (QList<int> {0}));
        // Several, anywhere, each once; the words between as typed.
        const auto both = split(u":bigpdf 年度  报告 :nobin :bigpdf"_s);
        QCOMPARE(both.filters, (QList<int> {1, 0}));
        QCOMPARE(both.words, u"年度  报告"_s);
        // Alone: nothing left to find by.
        QCOMPARE(split(u":nobin"_s).words, QString());
        QCOMPARE(split(u":nobin"_s).filters, (QList<int> {0}));
        // The rest of the syntax stays for the query: a kind of file's keyword, ext:, a drive, a path.
        QCOMPARE(split(u":nobin :pic 报告 ext:pdf"_s).words, u":pic 报告 ext:pdf"_s);
        QCOMPARE(split(u"D:\\My Files\\ 报告 :nobin"_s).words, u"D:\\My Files\\ 报告"_s);
        for (const QString& plain : {u"报告"_s, u"\":nobin\" 报告"_s, u":unknown 报告"_s, u"nobin 报告"_s, u"C: 报告"_s, u"a:nobin"_s, u":"_s, QString()}) {
            QCOMPARE(split(plain).words, plain);
            QVERIFY(split(plain).filters.isEmpty());
        }
        // The colon a Chinese input method types (GitHub #599), before or after.
        QCOMPARE(split(u"：nobin 报告 bigpdf："_s).filters, (QList<int> {0, 1}));
        QCOMPARE(split(u"：nobin 报告 bigpdf："_s).words, u"报告"_s);
        QVERIFY(split(u"报告：nobin"_s).filters.isEmpty());
        // No filter has a keyword: nothing is one.
        QVERIFY(splitQuickFilterQuery(u":nobin 报告"_s, {{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, {}}}).filters.isEmpty());
        // With the kinds of file: both read, in either order.
        const FileTypes types {{u"图片"_s, {u"png"_s}, u"pictures"_s, u"pic"_s}};
        const auto kind = splitFileTypeQuery(split(u":pic :nobin 报告"_s).words, types, u"folder");
        QCOMPARE(kind.type.value_or(-1), 0);
        QCOMPARE(kind.words, u"报告"_s);
    }

    // GitHub #599: a space typed right after a keyword puts its colon in.
    void keywordThenSpace()
    {
        const FileTypes types {{u"图片"_s, {u"png"_s}, u"pictures"_s, u"pic"_s}, {u"没有前缀"_s, {u"txt"_s}, {}, {}}};
        const QuickFilters filters {{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s}, {u"没有前缀"_s, u"ext:txt"_s, {}}};
        const auto completed = [&](const QString& text) { return keywordCompleted(text, types, u"folder", filters); };
        QCOMPARE(completed(u"pic"_s), u"pic: "_s);
        QCOMPARE(completed(u"PIC"_s), u"PIC: "_s); // as typed
        QCOMPARE(completed(u"folder"_s), u"folder: "_s);
        QCOMPARE(completed(u"nobin"_s), u"nobin: "_s);
        // What it becomes is read as that kind, nothing left to find by.
        QCOMPARE(splitFileTypeQuery(completed(u"pic"_s), types, u"folder").type.value_or(-1), 0);
        QCOMPARE(splitFileTypeQuery(completed(u"pic"_s), types, u"folder").words, QString());
        QCOMPARE(splitQuickFilterQuery(completed(u"nobin"_s), filters).filters, (QList<int> {0}));
        // Anything else: the space is a space.
        for (const QString& plain : {QString(), u"pi"_s, u"pics"_s, u"pic "_s, u" pic"_s, u"my pic"_s, u"pic:"_s, u":pic"_s, u"报告"_s,
                 u"\"pic\""_s, QString(40, u'a'), uR"(D:\work\pic)"_s, uR"(D:\work\ my pic)"_s, uR"(D:\work\ pic )"_s, uR"(D:\work\ )"_s})
            QVERIFY2(completed(plain).isEmpty(), qPrintable(plain));
        // After an explicit folder path prefix (website feedback 557c2fe5):
        // typing a search prefix followed by space completes it there too.
        QCOMPARE(completed(uR"(D:\work\ pic)"_s), uR"(D:\work\ pic: )"_s);
        QCOMPARE(completed(uR"(D:\work\ folder)"_s), uR"(D:\work\ folder: )"_s);
        QCOMPARE(completed(uR"(D:\work\ nobin)"_s), uR"(D:\work\ nobin: )"_s);
        QCOMPARE(completed(uR"(\\nas\share\ pic)"_s), uR"(\\nas\share\ pic: )"_s);
        QCOMPARE(completed(u"C:/ pic"_s), u"C:/ pic: "_s);
        QVERIFY(keywordCompleted(u"folder", types, {}, filters).isEmpty()); // the folders' keyword switched off
    }

    void multipleTypePrefixes()
    {
        const FileTypes types {{u"图片"_s, {u"png"_s}, u"pictures"_s, u"pic"_s},
            {u"视频"_s, {u"mp4"_s}, u"videos"_s, u"video"_s}};
        const auto query = splitFileTypeQuery(u":pic,video 测试"_s, types, u"folder");
        QCOMPARE(query.words, u"测试"_s);
        QCOMPARE(query.types, (QList<int>{0, 1}));
        const auto suffix = splitFileTypeQuery(u"测试 pic,video:"_s, types, u"folder");
        QCOMPARE(suffix.words, u"测试"_s);
        QCOMPARE(suffix.types, (QList<int>{0, 1}));
        QVERIFY(!splitFileTypeQuery(u":pic,unknown 测试"_s, types, u"folder").type);
    }

    // #786 #22 & #23: quoted literals bypass filter/negation/wildcard/path syntax,
    // and anchored tokens after "D:\ " split cleanly instead of joining to the folder.
    void quotedLiteralsAndDriveSyntaxSplit()
    {
        const auto extLit = parseQuery(u"\"ext:pdf\""_s);
        QVERIFY(extLit.extensions.empty());
        QCOMPARE(extLit.terms.size(), std::size_t(1));
        QCOMPARE(extLit.terms[0].text, std::string("ext:pdf"));

        const auto negLit = parseQuery(u"\"!draft\""_s);
        QCOMPARE(negLit.terms.size(), std::size_t(1));
        QVERIFY(!negLit.terms[0].negated);
        QCOMPARE(negLit.terms[0].text, std::string("!draft"));

        const auto wildLit = parseQuery(u"\"a*b\""_s);
        QCOMPARE(wildLit.terms.size(), std::size_t(1));
        QVERIFY(!wildLit.terms[0].wildcard);
        QCOMPARE(wildLit.terms[0].text, std::string("a*b"));

        const auto sizeLit = parseQuery(u"\"size:>10mb\""_s);
        QVERIFY(!sizeLit.filter.bySize());
        QCOMPARE(sizeLit.terms.size(), std::size_t(1));
        QCOMPARE(sizeLit.terms[0].text, std::string("size:>10mb"));

        const auto dmLit = parseQuery(u"\"dm:today\""_s);
        QVERIFY(!dmLit.filter.byTime());
        QCOMPARE(dmLit.terms.size(), std::size_t(1));
        QCOMPARE(dmLit.terms[0].text, std::string("dm:today"));

        // Drive prefix followed by filter or anchor token.
        const auto driveExt = parseQuery(u"D:\\ ext:pdf"_s);
        QCOMPARE(driveExt.extensions, std::vector<std::string> {"pdf"});
        QCOMPARE(driveExt.terms.size(), std::size_t(1));
        QCOMPARE(driveExt.terms[0].ancestors, std::vector<std::string> {"d:"});

        const auto drivePrefix = parseQuery(u"D:\\ ^foo"_s);
        QCOMPARE(drivePrefix.terms.size(), std::size_t(2));
        QVERIFY(NameMatcher(drivePrefix).matchPath(u"D:\\sub\\foobar.txt"_s, false) >= 0);
        QVERIFY(NameMatcher(drivePrefix).matchPath(u"D:\\sub\\barfoo.txt"_s, false) < 0);

        const auto driveSuffix = parseQuery(u"D:\\ .md$"_s);
        QCOMPARE(driveSuffix.terms.size(), std::size_t(2));
        QVERIFY(NameMatcher(driveSuffix).matchPath(u"D:\\sub\\readme.md"_s, false) >= 0);
        QVERIFY(NameMatcher(driveSuffix).matchPath(u"D:\\sub\\readme.md.bak"_s, false) < 0);
    }

    // #786 #26: empty-query recent list must not filter out folders whose names
    // match file-only excludedTypes (e.g. "project.bak") or excludedFileNames ("~$*").
    void recentFoldersBypassFileExclusions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folderBak = QDir::toNativeSeparators(dir.filePath(u"project.bak"_s));
        const QString folderTilde = QDir::toNativeSeparators(dir.filePath(u"~$backup"_s));
        const QString fileBak = QDir::toNativeSeparators(dir.filePath(u"notes.bak"_s));
        const QString fileTilde = QDir::toNativeSeparators(dir.filePath(u"~$doc.docx"_s));
        const QString fileKeep = QDir::toNativeSeparators(dir.filePath(u"keep.txt"_s));
        QVERIFY(QDir().mkpath(folderBak));
        QVERIFY(QDir().mkpath(folderTilde));
        for (const QString& file : {fileBak, fileTilde, fileKeep}) {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
        }

        IndexService index(dir.filePath(u"index"_s), IndexService::Options {});
        SearchEngine engine(&index);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request req;
        req.scope = Scope::All;
        req.startList = StartList::Opened;
        req.apps = false;
        req.places = false;
        req.favoritesOnStart = false;
        req.recentItems = 10;
        req.excludedTypes = {u"bak"_s};
        req.excludedFileNames = {u"~$*"_s};
        req.history = {folderBak, folderTilde, fileBak, fileTilde, fileKeep};
        engine.submit(req);
        QVERIFY(spy.wait(5000));

        const auto results = spy.first().at(1).value<SearchResults>();
        QStringList returned;
        for (const SearchResult& r : results)
            returned.push_back(QDir::toNativeSeparators(r.path));
        QVERIFY2(returned.contains(folderBak, Qt::CaseInsensitive), qPrintable(returned.join(u", "_s)));
        QVERIFY2(returned.contains(folderTilde, Qt::CaseInsensitive), qPrintable(returned.join(u", "_s)));
        QVERIFY2(returned.contains(fileKeep, Qt::CaseInsensitive), qPrintable(returned.join(u", "_s)));
        QVERIFY2(!returned.contains(fileBak, Qt::CaseInsensitive), qPrintable(returned.join(u", "_s)));
        QVERIFY2(!returned.contains(fileTilde, Qt::CaseInsensitive), qPrintable(returned.join(u", "_s)));
    }
};

QTEST_GUILESS_MAIN(QuerySyntaxTest)
#include "tst_querysyntax.moc"
