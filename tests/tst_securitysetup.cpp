// What may refuse to start Win顺's programs, for an export's summary
// (SecuritySetup.h): the antivirus products Security Center knows, and
// Windows' own guards' events about Win顺's files only. Read from this PC.

#include "SecuritySetup.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTest>

using namespace Qt::StringLiterals;

class SecuritySetupTest : public QObject {
    Q_OBJECT

private slots:
    void productsHaveANameAndAReadableState()
    {
        QElapsedTimer timer;
        timer.start();
        const QJsonArray products = ws::diagnostics::securityProducts();
        QVERIFY2(timer.elapsed() < 10000, qPrintable(QString::number(timer.elapsed())));
        static const QRegularExpression state(u"^0x[0-9a-f]{6,8}$"_s);
        for (const QJsonValue& v : products) {
            const QJsonObject p = v.toObject();
            QVERIFY2(!p.value(u"name"_s).toString().isEmpty(), QJsonDocument(p).toJson().constData());
            if (p.contains(u"state"_s)) {
                QVERIFY2(state.match(p.value(u"state"_s).toString()).hasMatch(), QJsonDocument(p).toJson().constData());
                QVERIFY(p.value(u"on"_s).isBool());
                QVERIFY(p.value(u"up_to_date"_s).isBool());
            }
        }
        qInfo().noquote() << QJsonDocument(products).toJson(QJsonDocument::Compact);
    }

    void extractWinShunFilesMatchesOwnAndPluginBinariesOnly()
    {
        const QString ownXml = uR"(<Event><EventData><Data Name="Path">C:\Users\Administrator\AppData\Local\WinShun\plugins\winshun.capture\WinShunCapture.exe</Data></EventData></Event>)"_s;
        QCOMPARE(ws::diagnostics::extractWinShunFiles(ownXml), QStringList {u"WinShunCapture.exe"_s});

        const QString thirdPartyXml = uR"(<Event><EventData><Data Name="Path">C:\Users\Administrator\AppData\Local\WinShun\plugins\iuuuuuuuu.screenshot-translate\ScreenshotTranslate.exe</Data></EventData></Event>)"_s;
        const QStringList thirdParty = ws::diagnostics::extractWinShunFiles(thirdPartyXml);
        QCOMPARE(thirdParty, QStringList {u"winshun-plugin:iuuuuuuuu.screenshot-translate:ScreenshotTranslate.exe"_s});
        QVERIFY(!thirdParty[0].contains(u"Administrator"_s, Qt::CaseInsensitive));
        QVERIFY(!thirdParty[0].contains(u'\\') && !thirdParty[0].contains(u'/'));

        const QString elevatedXml = uR"(<Event><EventData><Data Name="Path">C:\Program Files\WinShun Elevated Plugins\S-1-5-21-4205725192-581462942-383467588-500\iuuuuuuuu.screenshot-translate-e305aedc\423ba5ae00827805\ScreenshotTranslate.exe</Data></EventData></Event>)"_s;
        const QStringList elevated = ws::diagnostics::extractWinShunFiles(elevatedXml);
        QCOMPARE(elevated, QStringList {u"winshun-plugin:iuuuuuuuu.screenshot-translate:ScreenshotTranslate.exe"_s});
        QVERIFY(!elevated[0].contains(u"S-1-5-21"_s));

        const QString unrelatedXml = uR"(<Event><EventData><Data Name="Path">C:\Users\Administrator\Downloads\OtherApp.exe</Data></EventData></Event>)"_s;
        QVERIFY(ws::diagnostics::extractWinShunFiles(unrelatedXml).isEmpty());
    }

    // Nothing about other programs is ever written out.
    void blocksNameOnlyWinShunFiles()
    {
        QElapsedTimer timer;
        timer.start();
        const QJsonArray blocks = ws::diagnostics::programBlocks(30, 20);
        QVERIFY2(timer.elapsed() < 10000, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(blocks.size() <= 20);
        const QStringList logs {u"Defender"_s, u"CodeIntegrity"_s, u"AppLocker"_s};
        for (const QJsonValue& v : blocks) {
            const QJsonObject b = v.toObject();
            QVERIFY2(logs.contains(b.value(u"log"_s).toString()), QJsonDocument(b).toJson().constData());
            QVERIFY(b.value(u"id"_s).toInt() > 0);
            const QJsonArray files = b.value(u"files"_s).toArray();
            QVERIFY(!files.isEmpty());
            for (const QJsonValue& f : files) {
                QVERIFY2(f.toString().contains(u"winshun"_s, Qt::CaseInsensitive), qPrintable(f.toString()));
                QVERIFY2(!f.toString().contains(u'\\') && !f.toString().contains(u'/'), qPrintable(f.toString()));
            }
        }
    }
};

QTEST_GUILESS_MAIN(SecuritySetupTest)
#include "tst_securitysetup.moc"
