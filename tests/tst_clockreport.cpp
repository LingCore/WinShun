#include "Report.h"
#include <QtTest>

class ClockReportTest : public QObject {
    Q_OBJECT
private slots:
    void nativeFailureAndRecovery()
    {
        const auto events
            = clockreport::events(R"({"event":"calendar-clock","details":{"stage":"connected","slot":4}})"
                                  "\n"
                                  R"({"event":"calendar-clock","details":{"stage":"native","code":0,"fallback":true}})"
                                  "\n"
                                  R"({"event":"calendar-clock","details":{"stage":"native","phase":"subscribe","code":-2147024891}})"
                                  "\n"
                                  R"({"event":"calendar-clock","details":{"stage":"active","count":2}})"
                                  "\n");
        QVERIFY(events.find("connected slot=4") < events.find("native code=0x00000000"));
        QVERIFY(events.find("native code=0x80070005") < events.find("active count=2"));
        QVERIFY(events.find("phase=subscribe") != std::string::npos);
        QVERIFY(events.find("active count=2") != std::string::npos);
    }

    void onlyKnownMetadata()
    {
        const auto events = clockreport::events(
            "partial\n"
            R"({"event":"private","details":{"stage":"active","count":3}})"
            "\n"
            R"({"event":"calendar-clock","details":{"stage":"private"}})"
            "\n"
            R"({"event":"calendar-clock","time":"private","details":{"stage":"layout","phase":"private","surface_w":68,"message":"private","code":"private"}})"
            "\n"
            R"({"event":"calendar-clock","details":{"stage":"native","code":)");
        QVERIFY(events.find("layout surface_w=68") != std::string::npos);
        QVERIFY(events.find("private") == std::string::npos);
        QVERIFY(events.find("active") == std::string::npos);
        QVERIFY(events.find("native") == std::string::npos);
        QCOMPARE(clockreport::label(L"SystemTray.DateTimeIconContent"), std::string("DateTimeIconContent"));
        QCOMPARE(clockreport::label(L"private.ClockButton"), std::string("ClockButton"));
        QVERIFY(clockreport::label(L"private").empty());
    }
};
QTEST_APPLESS_MAIN(ClockReportTest)
#include "tst_clockreport.moc"
