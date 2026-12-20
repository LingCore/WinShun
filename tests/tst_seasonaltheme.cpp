#include "SeasonalTheme.h"

#include <QtTest>

using namespace Qt::StringLiterals;

class SeasonalThemeTest : public QObject {
    Q_OBJECT

private slots:
    void modeNormalization()
    {
        QCOMPARE(ws::seasonal::normalizeMode(u"auto"_s), u"auto"_s);
        QCOMPARE(ws::seasonal::normalizeMode(u" OFF "_s), u"off"_s);
        QCOMPARE(ws::seasonal::normalizeMode(u"Christmas"_s), u"christmas"_s);
        QCOMPARE(ws::seasonal::normalizeMode(u"SPRING"_s), u"spring"_s);
        QCOMPARE(ws::seasonal::normalizeMode(u""_s), u"auto"_s);
        QCOMPARE(ws::seasonal::normalizeMode(u"halloween"_s), u"auto"_s);
    }

    void christmasWindow()
    {
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2026, 12, 19)), QString());
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2026, 12, 20)), u"christmas"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2026, 12, 25)), u"christmas"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2026, 12, 26)), u"christmas"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2026, 12, 27)), QString());
    }

    void springFestivalWindow()
    {
        // 2027 Chinese New Year (丁未羊年) is Feb 6, 2027.
        // Active window: 7 days before (Jan 30) through 14 days after (Feb 20, 元宵节).
        QCOMPARE(ws::seasonal::springFestivalDay(2027), QDate(2027, 2, 6));
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2027, 1, 29)), QString());
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2027, 1, 30)), u"spring"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2027, 2, 6)), u"spring"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2027, 2, 20)), u"spring"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2027, 2, 21)), QString());

        // 2028 Chinese New Year is Jan 26, 2028 (window Jan 19 .. Feb 9).
        QCOMPARE(ws::seasonal::springFestivalDay(2028), QDate(2028, 1, 26));
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2028, 1, 18)), QString());
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2028, 1, 19)), u"spring"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2028, 2, 9)), u"spring"_s);
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2028, 2, 10)), QString());

        // Ordinary mid-year date and out-of-table year stay empty.
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2027, 7, 15)), QString());
        QVERIFY(!ws::seasonal::springFestivalDay(2060).isValid());
        QCOMPARE(ws::seasonal::holidayForDate(QDate(2060, 2, 1)), QString());
    }

    void modeOverrides()
    {
        const QDate ordinary(2027, 6, 1);
        const QDate xmas(2026, 12, 24);
        QCOMPARE(ws::seasonal::activeHoliday(u"auto"_s, ordinary), QString());
        QCOMPARE(ws::seasonal::activeHoliday(u"auto"_s, xmas), u"christmas"_s);
        QCOMPARE(ws::seasonal::activeHoliday(u"off"_s, xmas), QString());
        QCOMPARE(ws::seasonal::activeHoliday(u"christmas"_s, ordinary), u"christmas"_s);
        QCOMPARE(ws::seasonal::activeHoliday(u"spring"_s, ordinary), u"spring"_s);
    }

    void holidayKeys()
    {
        QCOMPARE(ws::seasonal::holidayKey(u"christmas"_s, QDate(2026, 12, 20)), u"christmas-2026"_s);
        QCOMPARE(ws::seasonal::holidayKey(u"christmas"_s, QDate(2026, 12, 25)), u"christmas-2026"_s);
        QCOMPARE(ws::seasonal::holidayKey(u"spring"_s, QDate(2027, 1, 30)), u"spring-2027"_s);
        QCOMPARE(ws::seasonal::holidayKey(u"spring"_s, QDate(2027, 2, 20)), u"spring-2027"_s);
        QCOMPARE(ws::seasonal::holidayKey(QString(), QDate(2026, 12, 25)), QString());
    }
};

QTEST_MAIN(SeasonalThemeTest)
#include "tst_seasonaltheme.moc"
