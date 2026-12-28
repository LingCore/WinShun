#include "UiLanguage.h"

#include <QFile>
#include <QRegularExpression>
#include <QTest>
#include <QXmlStreamReader>

using namespace Qt::StringLiterals;

namespace {

QStringList placeholders(const QString& text)
{
    static const QRegularExpression pattern(u"%L?(?:[0-9]+|n)"_s);
    QStringList result;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext())
        result.append(matches.next().captured());
    result.sort();
    return result;
}

} // namespace

class TestUiLanguage : public QObject {
    Q_OBJECT

private slots:
    void switchLanguagesAndPluralForms()
    {
        QTranslator translator;
        const auto deleted = [](int count) { return QCoreApplication::translate("ws::Launcher", "已删除 %Ln 项", nullptr, count); };
        const auto lines = [](int count) { return QCoreApplication::translate("ws::FilePreview", "%n 行", nullptr, count); };
        ws::uiLanguage::apply(translator, u"winshun"_s, u"ru_RU"_s);
        QCOMPARE(QLocale().language(), QLocale::Russian);
        QCOMPARE(deleted(1), u"Удалён 1 элемент"_s);
        QCOMPARE(deleted(2), u"Удалено 2 элемента"_s);
        QCOMPARE(deleted(5), u"Удалено 5 элементов"_s);
        QCOMPARE(deleted(11), u"Удалено 11 элементов"_s);
        QCOMPARE(deleted(21), u"Удалён 21 элемент"_s);
        QCOMPARE(lines(1), u"1 строка"_s);
        QCOMPARE(lines(2), u"2 строки"_s);
        QCOMPARE(lines(5), u"5 строк"_s);
        ws::uiLanguage::apply(translator, u"winshun"_s, u"en"_s);
        QCOMPARE(lines(1), u"1 line"_s);
        QCOMPARE(lines(2), u"2 lines"_s);
        QCOMPARE(QCoreApplication::translate("SettingsWindow", "语言"), u"Language"_s);
        ws::uiLanguage::apply(translator, u"winshun"_s, u"zh_TW"_s);
        QCOMPARE(QLocale().language(), QLocale::Chinese);
        QCOMPARE(ws::uiLanguage::code(QLocale()), u"zh_TW"_s);
        QCOMPARE(QCoreApplication::translate("SettingsWindow", "语言"), u"語言"_s);
        QCOMPARE(deleted(2), u"已刪除 2 項"_s);
        ws::uiLanguage::apply(translator, u"winshun"_s, u"zh-Hant"_s);
        QCOMPARE(ws::uiLanguage::code(QLocale()), u"zh_TW"_s);
        ws::uiLanguage::apply(translator, u"winshun"_s, u"zh"_s);
        QCOMPARE(deleted(2), u"已删除 2 项"_s);
        QCOMPARE(QLocale().language(), QLocale::Chinese);
        QCOMPARE(ws::uiLanguage::code(QLocale()), u"zh"_s);
    }

    void traditionalChineseCatalogs_data()
    {
        QTest::addColumn<QString>("catalog");
        for (const auto& path : {u"app/i18n/winshun"_s, u"capture-plugin/i18n/capture"_s, u"devtools-plugin/i18n/devtools"_s,
                 u"gestures-plugin/editor/i18n/gestures"_s, u"modelview-plugin/i18n/models"_s, u"ocr-search-plugin/i18n/ocr-search"_s})
            QTest::newRow(qUtf8Printable(path)) << path;
    }

    void traditionalChineseCatalogs()
    {
        QFETCH(QString, catalog);
        QFile file(QString::fromUtf8(WS_SOURCE_DIR) + u"/src/"_s + catalog + u"_en.ts"_s);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QXmlStreamReader xml(&file);
        QTranslator translator;
        QVERIFY(translator.load(u":/i18n/"_s + catalog.section(u'/', -1) + u"_zh_TW.qm"_s));
        QByteArray context;
        int checked = 0;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            if (xml.name() == u"name") {
                context = xml.readElementText().toUtf8();
                continue;
            }
            if (xml.name() != u"message")
                continue;
            const bool plural = xml.attributes().value(u"numerus") == u"yes";
            QString source;
            QByteArray comment;
            bool retired = false;
            while (xml.readNextStartElement()) {
                if (xml.name() == u"source")
                    source = xml.readElementText();
                else if (xml.name() == u"comment")
                    comment = xml.readElementText().toUtf8();
                else {
                    const auto type = xml.attributes().value(u"type");
                    retired |= type == u"obsolete" || type == u"vanished";
                    xml.skipCurrentElement();
                }
            }
            if (retired)
                continue;
            ++checked;
            const auto expected = placeholders(source);
            for (int n : {1, 2, 5}) {
                const QString text = translator.translate(context.constData(), qUtf8Printable(source), comment.constData(), plural ? n : -1);
                const QString detail = QString::fromUtf8(context) + u": "_s + source + u" -> "_s + text;
                QVERIFY2(!text.isEmpty() && !text.contains(QChar(0xfffd)), qUtf8Printable(detail));
                QVERIFY2(placeholders(text) == expected, qUtf8Printable(detail));
                if (!plural)
                    break;
            }
        }
        QVERIFY2(!xml.hasError(), qUtf8Printable(xml.errorString()));
        QVERIFY(checked > 0);
    }

    void russianCatalogs_data()
    {
        QTest::addColumn<QString>("catalog");
        for (const auto& path : {u"app/i18n/winshun"_s, u"capture-plugin/i18n/capture"_s, u"devtools-plugin/i18n/devtools"_s,
                 u"gestures-plugin/editor/i18n/gestures"_s, u"modelview-plugin/i18n/models"_s, u"ocr-search-plugin/i18n/ocr-search"_s})
            QTest::newRow(qUtf8Printable(path)) << path;
    }

    void russianCatalogs()
    {
        QFETCH(QString, catalog);
        // Use the reference keys, including disambiguation, and check actual lrelease output.
        QFile file(QString::fromUtf8(WS_SOURCE_DIR) + u"/src/"_s + catalog + u"_en.ts"_s);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QXmlStreamReader xml(&file);
        QTranslator translator;
        QVERIFY(translator.load(u":/i18n/"_s + catalog.section(u'/', -1) + u"_ru.qm"_s));
        static const QRegularExpression broken(u"\\x{fffd}|\\(2-4[,)]"_s);
        static const QRegularExpression han(u"[\\x{3400}-\\x{9fff}]"_s);
        QByteArray context;
        int checked = 0;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            if (xml.name() == u"name") {
                context = xml.readElementText().toUtf8();
                continue;
            }
            if (xml.name() != u"message")
                continue;
            const bool plural = xml.attributes().value(u"numerus") == u"yes";
            QString source;
            QByteArray comment;
            bool retired = false;
            while (xml.readNextStartElement()) {
                if (xml.name() == u"source")
                    source = xml.readElementText();
                else if (xml.name() == u"comment")
                    comment = xml.readElementText().toUtf8();
                else {
                    const auto type = xml.attributes().value(u"type");
                    retired |= type == u"obsolete" || type == u"vanished";
                    xml.skipCurrentElement();
                }
            }
            if (retired)
                continue;
            ++checked;
            const auto expected = placeholders(source);
            for (int n : {1, 2, 5}) {
                const QString text = translator.translate(context.constData(), qUtf8Printable(source), comment.constData(), plural ? n : -1);
                const QString detail = QString::fromUtf8(context) + u": "_s + source + u" -> "_s + text;
                QVERIFY2(!text.isEmpty() && !text.contains(broken), qUtf8Printable(detail));
                QVERIFY2(placeholders(text) == expected, qUtf8Printable(detail));
                if (!plural)
                    break;
                QVERIFY2(!text.contains(han), qUtf8Printable(detail));
            }
        }
        QVERIFY2(!xml.hasError(), qUtf8Printable(xml.errorString()));
        QVERIFY(checked > 0);
    }
};

QTEST_GUILESS_MAIN(TestUiLanguage)
#include "tst_uilanguage.moc"
