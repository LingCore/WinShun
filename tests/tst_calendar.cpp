#include "Calendar.h"
#include "Planner.h"
#include "Manifest.h"

#include <QFile>
#include <QLocale>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace ws::calendar;
using namespace Qt::StringLiterals;

class CalendarTest : public QObject {
    Q_OBJECT
private slots:
    void reopeningTodayKeepsPreparedMonth()
    {
        Planner planner(QString {});
        QSignalSpy changed(&planner, &Planner::changed);
        planner.select({});
        QCOMPARE(changed.size(), 0);
        planner.move(0, 1);
        planner.select({});
        QCOMPARE(changed.size(), 2);
    }

    void clockFormat()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        Planner planner(folder.path());
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
        const QDateTime now(QDate(2027, 2, 6), QTime(13, 14, 15));
        QCOMPARE(Planner::clockText(now, u"HH:mm:ss {lunar}"_s), u"13:14:15 正月初一"_s);
        QLocale::setDefault(QLocale::c());
        QCOMPARE(Planner::clockText(now, u"HH:mm {lunar}"_s), u"13:14 1/1"_s);
        auto settings = QJsonObject::fromVariantMap(planner.clock());
        settings.insert(u"bottom"_s, u"{lunar}"_s);
        QVERIFY(planner.configure(settings));
        settings.insert(u"top"_s, u"HH:mm\nss"_s);
        QVERIFY(!planner.configure(settings));
        QCOMPARE(Planner(folder.path()).clock().value(u"bottom"_s).toString(), u"{lunar}"_s);
    }

    void simultaneousAlertsSurviveHostCoalescing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto date = QDate::currentDate().addDays(2);
        Planner p(dir.path());
        QSignalSpy notices(&p, &Planner::remind);
        for (int i = 1; i <= 3; ++i)
            QVERIFY(p.save(-1,
                {{u"title"_s, QString::number(i)}, {u"date"_s, date.toString(Qt::ISODate)}, {u"kind"_s, Countdown},
                    {u"lead"_s, 0}, {u"time"_s, u"09:00"_s}}));
        const QDateTime late(date, QTime(12, 0));
        p.tick(late);
        QCOMPARE(notices.size(), 1);
        for (int i = 1; i <= 3; ++i)
            QVERIFY(notices.front().last().toString().contains(QString::number(i)));
        Planner restarted(dir.path());
        QSignalSpy repeated(&restarted, &Planner::remind);
        restarted.tick(late);
        QCOMPARE(repeated.size(), 0);
    }

    void manifest()
    {
        QFile file(QString::fromUtf8(WINSHUN_CALENDAR_MANIFEST));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString error;
        const auto m = ws::plugin::Manifest::parse(file.readAll(), &error);
        QVERIFY2(m, qPrintable(error));
        QVERIFY(m->resident());
    }

    void savedReminders()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QJsonObject event {{u"title"_s, u"纪念日"_s}, {u"date"_s, u"2027-01-01"_s}, {u"kind"_s, Anniversary},
            {u"moon"_s, false}, {u"lead"_s, 1}, {u"time"_s, u"09:00"_s}};
        Planner first(dir.path());
        QVERIFY(first.save(-1, event));
        auto edited = event;
        edited.insert(u"title"_s, u"修改"_s);
        QVERIFY(first.save(0, edited));
        edited.insert(u"date"_s, u"2027-02-29"_s);
        QVERIFY(!first.save(0, edited));
        Planner second(dir.path());
        QCOMPARE(second.agenda().size(), 1);
        QCOMPARE(second.agenda().first().toMap().value(u"title"_s).toString(), u"修改"_s);
        QVERIFY(second.remove(0));
        QVERIFY(Planner(dir.path()).agenda().isEmpty());
        QFile data(dir.filePath(u"calendar.json"_s));
        QVERIFY(data.open(QIODevice::WriteOnly));
        data.write("{");
        data.close();
        Planner broken(dir.path());
        QVERIFY(!broken.issue().isEmpty());
        QVERIFY(!broken.clock().value(u"enabled"_s).toBool());
        QVERIFY(!broken.save(-1, event));
        QCOMPARE(data.size(), 1);
    }

    void roundTrip()
    {
        for (QDate d(1901, 1, 1); d <= QDate(2100, 12, 31); d = d.addDays(1)) {
            const auto m = lunar(d);
            QCOMPARE(occurrence(m, m.year), d);
        }
    }

    void calendarFacts()
    {
        QCOMPARE(lunar({2027, 2, 6}), (Moon {2027, 1, 1, false}));
        QCOMPARE(lunar({2025, 7, 25}), (Moon {2025, 6, 1, true}));
        QCOMPARE(lunar({2026, 9, 25}), (Moon {2026, 8, 15, false}));
        QCOMPARE(term({2026, 4, 5}), 6);
        QCOMPARE(shift({2027, 1, 31}), Work);
        QCOMPARE(shift({2027, 2, 5}), Off);
        QCOMPARE(shift({2026, 10, 10}), Work);
        QCOMPARE(shift({2028, 1, 1}), Unknown);
    }

    void yearly()
    {
        Event e {u"生日"_s, {2000, 2, 29}, Birthday};
        QCOMPARE(e.next({2027, 2, 1}), QDate(2027, 2, 28));
        QCOMPARE(e.next({2027, 3, 1}), QDate(2028, 2, 29));
        e.date = {2025, 7, 25};
        e.moon = true;
        QCOMPARE(e.next({2025, 1, 1}), e.date);
        QCOMPARE(lunar(e.next({2026, 1, 1})), (Moon {2026, 6, 1, false}));
        e.date = {2026, 2, 17};
        QCOMPARE(e.next({2026, 12, 31}), QDate(2027, 2, 6));
        e.kind = Countdown;
        QVERIFY(!e.next({2027, 1, 1}).isValid());
    }

    void catchUp()
    {
        Event e {u"新年"_s, {2027, 1, 1}, Anniversary, false, 1, {9, 30}};
        QVERIFY(!e.due({2026, 12, 31}, {9, 29}).isValid());
        QCOMPARE(e.due({2026, 12, 31}, {9, 30}), e.date);
        QCOMPARE(e.due({2027, 1, 1}, {8, 0}), e.date);
        e.sent = e.date;
        QVERIFY(!e.due({2027, 1, 1}, {12, 0}).isValid());
        QCOMPARE(e.due({2028, 1, 1}, {12, 0}), QDate(2028, 1, 1));
        e.lead = -1;
        QVERIFY(!e.due({2028, 1, 1}, {12, 0}).isValid());
    }
};

QTEST_GUILESS_MAIN(CalendarTest)
#include "tst_calendar.moc"
