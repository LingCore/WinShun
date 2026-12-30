#include "Calendar.h"
#include "ClockLink.h"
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

    void flexibleDateAndTimeInput()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Planner p(dir.path());
        QVERIFY(p.save(-1,
            {{u"title"_s, u"短格式日期"_s}, {u"date"_s, u"2027-1-5"_s}, {u"kind"_s, Countdown}, {u"moon"_s, false},
                {u"lead"_s, 0}, {u"time"_s, u"9:5"_s}}));
        QCOMPARE(p.agenda().first().toMap().value(u"date"_s).toString(), u"2027-01-05"_s);
        QCOMPARE(p.agenda().first().toMap().value(u"time"_s).toString(), u"09:05"_s);
        QVERIFY(p.save(0,
            {{u"title"_s, u"斜杠日期"_s}, {u"date"_s, u"2027/2/6"_s}, {u"kind"_s, Countdown}, {u"moon"_s, false},
                {u"lead"_s, 0}, {u"time"_s, u"8:30"_s}}));
        QCOMPARE(p.agenda().first().toMap().value(u"date"_s).toString(), u"2027-02-06"_s);
        QCOMPARE(p.agenda().first().toMap().value(u"time"_s).toString(), u"08:30"_s);
    }

    void coOccurringFestivalsInDescription()
    {
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
        Planner p(QString {});
        // 2031-10-01 is both Mid-Autumn Festival (lunar 8/15) and National Day (Oct 1).
        const QString desc = p.describe(u"2031-10-01"_s);
        QVERIFY2(desc.contains(u"中秋"_s) && desc.contains(u"国庆"_s), qPrintable(desc));
    }

    void clockTextQuotesAndValidation()
    {
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
        const QDateTime now(QDate(2027, 2, 6), QTime(13, 14, 15));
        QCOMPARE(Planner::clockText(now, u"HH:mm '{lunar}'"_s), u"13:14 正月初一"_s);
        QCOMPARE(Planner::clockText(now, u"'{lunar}' HH:mm"_s), u"正月初一 13:14"_s);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Nested missing data directory must be created automatically on store.
        const QString nested = dir.filePath(u"nested/sub"_s);
        Planner p(nested);
        QVERIFY(p.configure({{u"enabled"_s, false}, {u"top"_s, u""_s}, {u"bottom"_s, u""_s}, {u"font"_s, 0}, {u"tone"_s, 0}}));
        QVERIFY(QFile::exists(nested + u"/calendar.json"_s));
    }

    void boundaryYear1901Marks()
    {
        Planner p(QString {});
        p.select(u"1901-01-15"_s);
        const auto m = p.month();
        QCOMPARE(m.value(u"selected"_s).toString(), u"1901-01-15"_s);
        QVERIFY(!m.value(u"days"_s).toList().isEmpty());
        // Lunar event on 1901-01-15 must not break when grid start falls in 1900-12-31.
        Event e {u"边界"_s, {1901, 1, 15}, Birthday, true};
        QCOMPARE(e.next({1900, 12, 31}), QDate(1901, 1, 15));
        Event early {u"早年"_s, {1901, 2, 19}, Birthday, true};
        QCOMPARE(early.next({1900, 12, 31}), QDate(1901, 2, 19));
        // Visible spill-over cell 2101-01-01 in December 2100 grid must still describe cleanly.
        QVERIFY(!p.describe(u"2101-01-01"_s).isEmpty());
    }

    void watchdogAndDismissGuard()
    {
        link::Watchdog wd;
        wd.sent(1000);
        QVERIFY(!wd.timedOut(5000));
        wd.acked();
        // After a long sleep jump (1 hour), no reply was pending so no false timeout.
        QVERIFY(!wd.timedOut(3'605'000));
        // A genuinely unanswered send trips after 10 seconds.
        wd.sent(3'605'000);
        QVERIFY(!wd.timedOut(3'614'999));
        QVERIFY(wd.timedOut(3'615'001));
        wd.reset();
        QVERIFY(!wd.timedOut(3'620'000));

        link::DismissGuard guard;
        QVERIFY(!guard.shouldSuppressOpen(5000));
        guard.noteFocusHide(5000);
        QVERIFY(guard.shouldSuppressOpen(5150));
        QVERIFY(!guard.shouldSuppressOpen(5400));
        guard.clear();
        QVERIFY(!guard.shouldSuppressOpen(5150));
    }
};

QTEST_GUILESS_MAIN(CalendarTest)
#include "tst_calendar.moc"
