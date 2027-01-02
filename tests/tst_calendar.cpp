#include "Calendar.h"
#include "Clock.h"
#include "ClockLink.h"
#include "DiagnosticLog.h"
#include "Planner.h"
#include "Manifest.h"

#include <QFile>
#include <QLocale>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <atomic>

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

    void savingReminderNotifiesEvenWhenSelectedDateUnchanged()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Planner planner(dir.path());
        const QString todayIso = QDate::currentDate().toString(Qt::ISODate);
        QCOMPARE(planner.month().value(u"selected"_s).toString(), todayIso);

        QSignalSpy changed(&planner, &Planner::changed);
        const QJsonObject first {{u"title"_s, u"提醒测试"_s}, {u"date"_s, todayIso}, {u"kind"_s, Countdown},
            {u"moon"_s, false}, {u"lead"_s, 0}, {u"time"_s, u"23:59"_s}};
        QVERIFY(planner.save(-1, first));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(planner.agenda().size(), 1);
        QVERIFY(planner.month().value(u"hasSelectedEvents"_s).toBool());

        auto edited = first;
        edited.insert(u"title"_s, u"已修改"_s);
        QVERIFY(planner.save(0, edited));
        QCOMPARE(changed.size(), 2);
        QCOMPARE(planner.agenda().first().toMap().value(u"title"_s).toString(), u"已修改"_s);

        const QString otherIso = QDate::currentDate().addDays(3).toString(Qt::ISODate);
        const QJsonObject other {{u"title"_s, u"三天后"_s}, {u"date"_s, otherIso}, {u"kind"_s, Countdown},
            {u"moon"_s, false}, {u"lead"_s, 0}, {u"time"_s, u"09:00"_s}};
        QVERIFY(planner.save(-1, other));
        QCOMPARE(changed.size(), 3);
        QCOMPARE(planner.month().value(u"selected"_s).toString(), otherIso);

        const QString pastIso = QDate::currentDate().addDays(-2).toString(Qt::ISODate);
        planner.select(pastIso);
        QCOMPARE(changed.size(), 4);
        const QJsonObject past {{u"title"_s, u"过去"_s}, {u"date"_s, pastIso}, {u"kind"_s, Countdown},
            {u"moon"_s, false}, {u"lead"_s, -1}, {u"time"_s, u"09:00"_s}};
        QVERIFY(planner.save(-1, past));
        QCOMPARE(changed.size(), 5);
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
            QVERIFY(notices.front().at(1).toString().contains(QString::number(i)));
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

    void directLunarConversionAndLeapMonths()
    {
        Planner p(QString {});
        // 2025 has a leap 6th month: 2025-07-25 is 闰六月初一.
        QCOMPARE(p.leapMonthOf(2025), 6);
        QCOMPARE(p.leapMonthOf(2026), 0);
        QCOMPARE(p.fromLunar(2025, 6, 1, true), u"2025-07-25"_s);
        const auto back = p.lunarOf(u"2025-07-25"_s);
        QCOMPARE(back.value(u"year"_s).toInt(), 2025);
        QCOMPARE(back.value(u"month"_s).toInt(), 6);
        QCOMPARE(back.value(u"day"_s).toInt(), 1);
        QCOMPARE(back.value(u"leap"_s).toBool(), true);
        // 2027-02-06 is 正月初一; lunarMonthDays returns 29 or 30.
        QCOMPARE(p.fromLunar(2027, 1, 1, false), u"2027-02-06"_s);
        const int days = p.lunarMonthDays(2027, 1, false);
        QVERIFY(days == 29 || days == 30);
        // Requesting day 30 in a 29-day month clamps cleanly to the month's last day.
        const int shortMonth = [&] {
            for (int m = 1; m <= 12; ++m)
                if (p.lunarMonthDays(2027, m, false) == 29)
                    return m;
            return 0;
        }();
        QVERIFY(shortMonth > 0);
        QCOMPARE(p.fromLunar(2027, shortMonth, 30, false), p.fromLunar(2027, shortMonth, 29, false));
    }

    void dualStageEarlyAndOnDayAlerts()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Planner p(dir.path());
        QSignalSpy notices(&p, &Planner::remind);
        QVERIFY(p.save(-1,
            {{u"title"_s, u"妈妈生日"_s}, {u"date"_s, u"1968-02-06"_s}, {u"kind"_s, Birthday}, {u"moon"_s, true},
                {u"lead"_s, 3}, {u"onDay"_s, true}, {u"time"_s, u"09:00"_s}}));
        // 1968-02-06 is lunar 1/8 -> 2027 occurrence is 2027-02-13.
        p.tick(QDateTime({2027, 2, 10}, {8, 59}));
        QCOMPARE(notices.size(), 0);
        p.tick(QDateTime({2027, 2, 10}, {9, 0}));
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.back().at(2).toString(), u"2027-02-13"_s);
        // Restarting before the event day must NOT repeat the early alert.
        Planner afterRestart(dir.path());
        QSignalSpy afterNotices(&afterRestart, &Planner::remind);
        afterRestart.tick(QDateTime({2027, 2, 11}, {10, 0}));
        QCOMPARE(afterNotices.size(), 0);
        // On the event day itself, the on-day reminder still fires at 09:00.
        afterRestart.tick(QDateTime({2027, 2, 13}, {8, 59}));
        QCOMPARE(afterNotices.size(), 0);
        afterRestart.tick(QDateTime({2027, 2, 13}, {9, 0}));
        QCOMPARE(afterNotices.size(), 1);
        QCOMPARE(afterNotices.back().at(2).toString(), u"2027-02-13"_s);
        // Must not fire again the same day.
        afterRestart.tick(QDateTime({2027, 2, 13}, {18, 0}));
        QCOMPARE(afterNotices.size(), 1);
    }

    void milestonesAndCustomHolidays()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Provide custom 2028 holiday schedule via holidays.json.
        QFile h(dir.filePath(u"holidays.json"_s));
        QVERIFY(h.open(QIODevice::WriteOnly));
        h.write(R"({"2028":{"off":["2028-01-01","2028-01-02"],"work":["2028-01-08"]}})");
        h.close();

        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
        Planner p(dir.path());
        QVERIFY(p.save(-1,
            {{u"title"_s, u"妈妈生日"_s}, {u"date"_s, u"1968-02-06"_s}, {u"kind"_s, Birthday}, {u"moon"_s, true},
                {u"lead"_s, 0}, {u"time"_s, u"09:00"_s}}));
        QVERIFY(p.save(-1,
            {{u"title"_s, u"结婚纪念日"_s}, {u"date"_s, u"2020-12-30"_s}, {u"kind"_s, Anniversary}, {u"moon"_s, false},
                {u"lead"_s, 0}, {u"time"_s, u"09:00"_s}}));
        p.select(u"2027-02-13"_s);
        const auto rows = p.agenda();
        QCOMPARE(rows.first().toMap().value(u"title"_s).toString(), u"妈妈生日"_s);
        QCOMPARE(rows.first().toMap().value(u"milestone"_s).toInt(), 59);
        QVERIFY(rows.first().toMap().value(u"lunarLabel"_s).toString().contains(u"正月初八"_s));

        // Verify 2028 holidays.json takes effect.
        p.jump(2028, 1);
        const auto m2028 = p.month();
        QCOMPARE(m2028.value(u"known"_s).toBool(), true);
        QVERIFY(p.describe(u"2028-01-01"_s).contains(u"放假"_s));
        QVERIFY(p.describe(u"2028-01-08"_s).contains(u"补班"_s));
    }

    void extraClockTokensAndJump()
    {
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
        QCOMPARE(Planner::clockText(QDateTime({2026, 4, 5}, {10, 0}), u"M/d {term}"_s), u"4/5 清明"_s);
        QCOMPARE(Planner::clockText(QDateTime({2026, 4, 6}, {10, 0}), u"M/d {term}"_s), u"4/6"_s);
        QCOMPARE(Planner::clockText(QDateTime({2027, 2, 6}, {10, 0}), u"{lunar_short}"_s), u"正月"_s);
        QCOMPARE(Planner::clockText(QDateTime({2027, 2, 7}, {10, 0}), u"{lunar_short}"_s), u"初二"_s);
        QVERIFY(Planner::clockText(QDateTime({2026, 12, 30}, {10, 0}), u"{week}"_s).contains(u"53"_s));

        Planner p(QString {});
        p.jump(2027, 2);
        QCOMPARE(p.month().value(u"year"_s).toInt(), 2027);
        QCOMPARE(p.month().value(u"monthNum"_s).toInt(), 2);
        QVERIFY(!p.month().value(u"selectedTitle"_s).toString().isEmpty());
        QVERIFY(!p.month().value(u"selectedSub"_s).toString().isEmpty());
    }

    void clockNewlineTokenAndFaceValidation()
    {
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
        const QDateTime now(QDate(2027, 2, 6), QTime(9, 47, 0));
        QCOMPARE(Planner::clockText(now, u"M/d{n}ddd"_s), u"2/6\n周六"_s);
        QCOMPARE(Planner::clockText(now, u"M/d {n} {lunar_short}"_s), u"2/6\n正月"_s);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Planner p(dir.path());
        QVERIFY(p.configure({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d{n}ddd"_s},
            {u"font"_s, 0}, {u"tone"_s, 0}}));
        // More than 2 explicit line breaks in one field is rejected.
        QVERIFY(!p.configure({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M{n}d{n}ddd{n}x"_s},
            {u"font"_s, 0}, {u"tone"_s, 0}}));

        link::Face validMulti {L"09:47", L"12/31\n\u5468\u56db", 0, 0};
        QVERIFY(validMulti.valid());
        link::Face invalidCtrl {L"09:47", L"12/31\r\u5468\u56db", 0, 0};
        QVERIFY(!invalidCtrl.valid());
    }

    void clockReusedReceiverFailureAndRecovery()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        ws::diagnostics::initialize(folder.path());
        const auto done = qScopeGuard([] { ws::diagnostics::initialize({}); });
        ULONGLONG now = 90'000;
        Clock::Hooks hooks;
        hooks.taskbarProcess = [] { return DWORD(41); };
        hooks.endpoint = [](DWORD) { return reinterpret_cast<HWND>(0x10101); };
        hooks.send = [](HWND, HWND, link::Face*) { return true; };
        hooks.now = [&] { return now; };
        Clock clock(std::move(hooks));
        QSignalSpy changes(&clock, &Clock::availability);
        clock.apply({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}});
        const auto status = [&](link::NativeResult result) {
            SendMessageW(clock.windowHandle(), link::status, result.packed(), result.code);
        };
        link::NativeResult subscription(E_UNEXPECTED, S_OK);
        // An already resident receiver used to skip the grace period altogether.
        status(subscription);
        QVERIFY(changes.isEmpty());
        now += 5100;
        status(subscription);
        QCOMPARE(changes.size(), 1);
        QVERIFY(changes.last().first().toString().contains(u"0x8000FFFF"));
        QVERIFY(changes.last().first().toString().contains(u"WinShun-diagnostics.zip"));
        status(subscription);
        QCOMPARE(changes.size(), 1);
        const auto first = changes.last().first().toString();
        link::NativeResult style(S_OK, S_OK);
        style.applied(false, E_UNEXPECTED);
        status(style);
        QCOMPARE(changes.size(), 2);
        QVERIFY(changes.last().first().toString() != first);
        QVERIFY(changes.last().first().toString().contains(u"0x8000FFFF"));
        status({S_OK, S_OK});
        QCOMPARE(changes.size(), 3);
        QVERIFY(!changes.last().first().toString().contains(u"0x00000000"));
        style.applied(true, S_OK); // a second monitor succeeded
        status(style);
        QCOMPARE(changes.size(), 4);
        QVERIFY(changes.last().first().toString().isEmpty());
        status(subscription);
        QCOMPARE(changes.size(), 4); // a new outage gets its own grace period
        clock.apply({{u"enabled"_s, false}});
        now += 6000;
        status(subscription);
        QCOMPARE(changes.size(), 4);
        const auto logs = ws::diagnostics::current()->snapshot();
        QCOMPARE(logs.size(), 1u);
        const auto& events = logs.front().bytes;
        QCOMPARE(events.count("\"stage\":\"native\""), 3);
        QVERIFY(events.contains("\"phase\":\"subscribe\""));
        QVERIFY(events.contains("\"phase\":\"apply\""));
        QVERIFY(events.contains("\"phase\":\"find\""));
        QVERIFY(events.contains("\"stage\":\"active\""));
        QVERIFY(!events.contains("HH:mm"));
    }

    void clockNativeStagesAndSubscriptionBackoff()
    {
        link::NativeResult result(S_OK, E_UNEXPECTED);
        QCOMPARE(result.stage, link::Stage::Find);
        QCOMPARE(result.code, E_UNEXPECTED);
        result.applied(false, S_OK);
        QCOMPARE(result.stage, link::Stage::Detached);
        result.applied(false, E_UNEXPECTED);
        result.applied(false, S_OK);
        QCOMPARE(result.stage, link::Stage::Apply);
        QCOMPARE(result.code, E_UNEXPECTED);
        QCOMPARE(LOWORD(result.packed()), 0);
        link::SubscriptionRetry retry;
        QVERIFY(!retry.due(E_UNEXPECTED, 100));
        QVERIFY(!retry.due(E_UNEXPECTED, 1099));
        QVERIFY(retry.due(E_UNEXPECTED, 1100));
        QVERIFY(!retry.due(E_PENDING, 3500));
        QVERIFY(!retry.due(S_OK, 4000));
        QVERIFY(!retry.due(E_ACCESSDENIED, 5000));
        QVERIFY(!retry.due(E_FAIL, 5100));
        QVERIFY(retry.due(E_FAIL, 7100));
        QVERIFY(!retry.due(E_UNEXPECTED, 8800));
        QVERIFY(!retry.due(E_UNEXPECTED, 18000));
    }

    void clockSenderReceivesBroadcastsAndRecoversAfterExplorerRestart()
    {
        std::atomic<DWORD> currentPid {101};
        std::atomic<bool> ready {false};
        std::atomic<int> connectCalls {0};
        std::atomic<int> faceSends {0};
        std::atomic<ULONGLONG> fakeNow {10'000};
        auto fakeEndpoint = [](DWORD pid) { return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x10000 + pid)); };

        Clock::Hooks hooks;
        hooks.taskbarProcess = [&] { return currentPid.load(); };
        hooks.endpoint = [&](DWORD pid) -> HWND { return ready.load() ? fakeEndpoint(pid) : nullptr; };
        hooks.connect = [&](DWORD pid) -> link::ConnectOutcome {
            const int call = ++connectCalls;
            if (pid == 101)
                return {HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), false, 0};
            // On the new Win11 Explorer (pid 202), simulate XAML island still booting on the first 2 attempts.
            if (call <= 3)
                return {call == 2 ? HRESULT_FROM_WIN32(ERROR_NOT_FOUND) : E_FAIL, true, 0};
            ready = true;
            return {S_OK, true, 2};
        };
        hooks.send = [&](HWND, HWND, link::Face* face) {
            if (face)
                ++faceSends;
            return true;
        };
        hooks.now = [&] { return fakeNow.load(); };
        hooks.taskbarSettleMs = 20;
        hooks.retryDelayMs = [](int) { return 20; };

        Clock clock(std::move(hooks));
        QSignalSpy avail(&clock, &Clock::availability);
        QSignalSpy timeChanged(&clock, &Clock::systemTimeChanged);
        clock.apply({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0},
            {u"tone"_s, 0}});

        // The sender window must be a hidden top-level window (NOT HWND_MESSAGE) so Windows delivers
        // TaskbarCreated, WM_TIMECHANGE and WM_POWERBROADCAST broadcasts.
        const HWND hwnd = clock.windowHandle();
        QVERIFY(hwnd != nullptr);
        QVERIFY(::IsWindow(hwnd));
        QVERIFY(!::IsWindowVisible(hwnd));
        bool inMessageOnly = false;
        for (HWND c = ::FindWindowExW(HWND_MESSAGE, nullptr, nullptr, nullptr); c;
             c = ::FindWindowExW(HWND_MESSAGE, c, nullptr, nullptr)) {
            if (c == hwnd) {
                inMessageOnly = true;
                break;
            }
        }
        QVERIFY2(!inMessageOnly, "Clock::sender must not be HWND_MESSAGE (misses TaskbarCreated/WM_TIMECHANGE/WM_POWERBROADCAST)");

        // Initial classic taskbar reports unsupported and stops retrying.
        QTRY_COMPARE_WITH_TIMEOUT(connectCalls.load(), 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(!avail.isEmpty() && !avail.back().at(0).toString().isEmpty(), 2000);

        // WM_TIMECHANGE is delivered to sender and emits systemTimeChanged.
        ::SendMessageW(hwnd, WM_TIMECHANGE, 0, 0);
        QTRY_COMPARE_WITH_TIMEOUT(timeChanged.size(), 1, 1000);

        // User switches ExplorerPatcher to Win11 and restarts Explorer (within 5s of startup!).
        // Classic taskbar never injected into pid 101, so this must NOT trip crash-loop protection.
        fakeNow = 15'000;
        currentPid = 202;
        const UINT taskbarCreated = ::RegisterWindowMessageW(L"TaskbarCreated");
        ::SendMessageW(hwnd, taskbarCreated, 0, 0);

        // Clock must wake up, retry past the 2 transient startup failures, connect on attempt 3, and send Face.
        QTRY_VERIFY_WITH_TIMEOUT(faceSends.load() >= 1, 3000);
        QCOMPARE(connectCalls.load(), 4);
        // Once NativeClock acks active=1, availability error clears.
        ::SendMessageW(hwnd, link::status, 1, S_OK);
        QTRY_VERIFY_WITH_TIMEOUT(avail.back().at(0).toString().isEmpty(), 1000);
    }

    void clockCrashLoopProtectionStaysBlockedAcrossTaskbarCreated()
    {
        std::atomic<DWORD> currentPid {301};
        std::atomic<bool> ready {false};
        std::atomic<int> connectCalls {0};
        std::atomic<ULONGLONG> fakeNow {100'000};
        auto fakeEndpoint = [](DWORD pid) { return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x20000 + pid)); };

        Clock::Hooks hooks;
        hooks.taskbarProcess = [&] { return currentPid.load(); };
        hooks.endpoint = [&](DWORD pid) -> HWND { return ready.load() ? fakeEndpoint(pid) : nullptr; };
        hooks.connect = [&](DWORD) -> link::ConnectOutcome {
            ++connectCalls;
            ready = true;
            return {S_OK, true, 1};
        };
        hooks.send = [](HWND, HWND, link::Face*) { return true; };
        hooks.now = [&] { return fakeNow.load(); };
        hooks.taskbarSettleMs = 20;
        hooks.retryDelayMs = [](int) { return 20; };

        Clock clock(std::move(hooks));
        QSignalSpy avail(&clock, &Clock::availability);
        clock.apply({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0},
            {u"tone"_s, 0}});
        QTRY_COMPARE_WITH_TIMEOUT(connectCalls.load(), 1, 2000);

        const UINT taskbarCreated = ::RegisterWindowMessageW(L"TaskbarCreated");
        const HWND hwnd = clock.windowHandle();

        // 1st quick restart after injection (within 60s): allowed to reconnect once.
        fakeNow = 110'000;
        ready = false;
        currentPid = 302;
        ::SendMessageW(hwnd, taskbarCreated, 0, 0);
        QTRY_COMPARE_WITH_TIMEOUT(connectCalls.load(), 2, 2000);

        // 2nd quick restart after injection (within 60s): must trip crash protection and stay blocked.
        fakeNow = 120'000;
        ready = false;
        currentPid = 303;
        ::SendMessageW(hwnd, taskbarCreated, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!avail.isEmpty() && !avail.back().at(0).toString().isEmpty(), 2000);
        QCOMPARE(connectCalls.load(), 2);

        // Further TaskbarCreated broadcasts must NOT bypass crash protection.
        fakeNow = 130'000;
        currentPid = 304;
        ::SendMessageW(hwnd, taskbarCreated, 0, 0);
        QTest::qWait(80);
        QCOMPARE(connectCalls.load(), 2);

        // Explicitly disabling and re-enabling clears crash protection.
        clock.apply({{u"enabled"_s, false}});
        clock.apply({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0},
            {u"tone"_s, 0}});
        QTRY_COMPARE_WITH_TIMEOUT(connectCalls.load(), 3, 2000);
    }

    void connectGuardPoliciesAndInFlightTaskbarCreated()
    {
        // Exhausting transient retries blocks cleanly, then TaskbarCreated resets retries.
        link::ConnectGuard guard;
        QCOMPARE(guard.onConnectFailed(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), true), 2000);
        QCOMPARE(guard.onConnectFailed(E_FAIL, true), 4000);
        QCOMPARE(guard.onConnectFailed(HRESULT_FROM_WIN32(ERROR_NOT_READY), true), 8000);
        QCOMPARE(guard.onConnectFailed(RPC_E_DISCONNECTED, true), 12000);
        QCOMPARE(guard.onConnectFailed(E_FAIL, true), 0);
        QVERIFY(guard.blocked);
        QVERIFY(!guard.crashBlocked);
        QVERIFY(guard.onTaskbarCreated());
        QVERIFY(!guard.blocked);
        QCOMPARE(guard.transientRetries, 0);

        // Non-transient conflict (Windhawk / ERROR_BUSY) stops immediately without retrying.
        QCOMPARE(guard.onConnectFailed(HRESULT_FROM_WIN32(ERROR_BUSY), false), 0);
        QVERIFY(guard.blocked);

        // Stable run (>60s) resets quickRestarts when shell later restarts.
        guard.onUserApplied(false);
        guard.startedAt = 10'000;
        guard.onConnected(true);
        QVERIFY(guard.onShellChanged(20'000));
        QCOMPARE(guard.quickRestarts, 1);
        guard.startedAt = 20'000;
        guard.onConnected(true);
        QVERIFY(guard.onShellChanged(90'000));
        QCOMPARE(guard.quickRestarts, 0);

        // TaskbarCreated arriving while an older connect attempt is still in flight triggers a rescan.
        std::atomic<DWORD> currentPid {401};
        std::atomic<bool> ready {false};
        std::atomic<int> connectCalls {0};
        std::atomic<bool> firstEntered {false};
        std::atomic<bool> releaseFirst {false};
        auto fakeEndpoint = [](DWORD pid) { return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x30000 + pid)); };

        Clock::Hooks hooks;
        hooks.taskbarProcess = [&] { return currentPid.load(); };
        hooks.endpoint = [&](DWORD pid) -> HWND { return ready.load() ? fakeEndpoint(pid) : nullptr; };
        hooks.connect = [&](DWORD pid) -> link::ConnectOutcome {
            const int call = ++connectCalls;
            if (call == 1) {
                firstEntered = true;
                while (!releaseFirst.load())
                    Sleep(5);
                return {E_ACCESSDENIED, true, 0}; // stale failure on old Explorer must be discarded by rescanPending
            }
            if (pid == 402) {
                ready = true;
                return {S_OK, true, 1};
            }
            return {E_FAIL, true, 0};
        };
        hooks.send = [](HWND, HWND, link::Face*) { return true; };
        hooks.taskbarSettleMs = 20;
        hooks.retryDelayMs = [](int) { return 20; };

        Clock clock(std::move(hooks));
        clock.apply({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0},
            {u"tone"_s, 0}});
        QTRY_VERIFY_WITH_TIMEOUT(firstEntered.load(), 2000);
        currentPid = 402;
        ::SendMessageW(clock.windowHandle(), ::RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
        QTest::qWait(30); // let queued handleTaskbarCreated set rescanPending while call 1 is in flight
        releaseFirst = true;
        QTRY_COMPARE_WITH_TIMEOUT(connectCalls.load(), 2, 2000);
        QVERIFY(ready.load());
    }

    void clockAlignmentValidationAndBackCompat()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Legacy calendar.json without "align" must load cleanly and default align to 0.
        {
            QFile file(dir.filePath(u"calendar.json"_s));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(R"({"version":1,"clock":{"enabled":true,"top":"HH:mm","bottom":"M/d ddd","font":0,"tone":0},"events":[]})");
            file.close();
        }
        Planner legacy(dir.path());
        QVERIFY(legacy.issue().isEmpty());
        QCOMPARE(legacy.clock().value(u"align"_s).toInt(), 0);

        // Configure center alignment (1) and persist.
        QVERIFY(legacy.configure({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s},
            {u"font"_s, 0}, {u"tone"_s, 0}, {u"align"_s, 1}}));
        QCOMPARE(Planner(dir.path()).clock().value(u"align"_s).toInt(), 1);

        // Invalid align values must be rejected.
        QVERIFY(!legacy.configure({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s},
            {u"font"_s, 0}, {u"tone"_s, 0}, {u"align"_s, -1}}));
        QVERIFY(!legacy.configure({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s},
            {u"font"_s, 0}, {u"tone"_s, 0}, {u"align"_s, 2}}));

        // link::Face validation accepts 0 and 1, rejects out-of-range values.
        link::Face okDefault {L"15:31", L"12/31", 0, 0, 0};
        link::Face okCenter {L"15:31", L"12/31", 0, 0, 1};
        link::Face badLow {L"15:31", L"12/31", 0, 0, -1};
        link::Face badHigh {L"15:31", L"12/31", 0, 0, 2};
        QVERIFY(okDefault.valid());
        QVERIFY(okCenter.valid());
        QVERIFY(!badLow.valid());
        QVERIFY(!badHigh.valid());

        // Clock forwards prefs["align"] into link::Face::align.
        int sentAlign = -1;
        Clock::Hooks hooks;
        hooks.taskbarProcess = []() -> DWORD { return 501; };
        hooks.endpoint = [](DWORD) -> HWND { return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x50501)); };
        hooks.send = [&](HWND, HWND, link::Face* face) {
            if (face)
                sentAlign = face->align;
            return true;
        };
        Clock clock(std::move(hooks));
        clock.apply({{u"enabled"_s, true}, {u"top"_s, u"HH:mm"_s}, {u"bottom"_s, u"M/d ddd"_s}, {u"font"_s, 0},
            {u"tone"_s, 0}, {u"align"_s, 1}});
        QCOMPARE(sentAlign, 1);
    }

    void persistentAlertsSnoozeDismissAndEditSync()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));

        Planner p(dir.path());
        QSignalSpy alertsChanged(&p, &Planner::alertsChanged);
        QVERIFY(p.save(-1,
            {{u"title"_s, u"交房租"_s}, {u"date"_s, u"2027-02-13"_s}, {u"kind"_s, Countdown}, {u"moon"_s, false},
                {u"lead"_s, 0}, {u"time"_s, u"09:30"_s}}));
        QVERIFY(p.save(-1,
            {{u"title"_s, u"妈妈生日"_s}, {u"date"_s, u"1968-02-06"_s}, {u"kind"_s, Birthday}, {u"moon"_s, true},
                {u"lead"_s, 0}, {u"time"_s, u"09:00"_s}}));

        // 1968-02-06 is lunar 1/8 -> 2027 occurrence is 2027-02-13; both fire by 09:30.
        const QDateTime fireAt({2027, 2, 13}, {9, 30});
        p.tick(fireAt);
        QVERIFY(alertsChanged.size() >= 1);
        const auto due1 = p.dueAlertsAt(fireAt);
        QCOMPARE(due1.size(), 2);
        QCOMPARE(due1.at(0).toMap().value(u"title"_s).toString(), u"妈妈生日"_s);
        QCOMPARE(due1.at(0).toMap().value(u"milestone"_s).toInt(), 59);
        QVERIFY(due1.at(0).toMap().value(u"whenLabel"_s).toString().contains(u"正月初八"_s));
        QCOMPARE(due1.at(1).toMap().value(u"title"_s).toString(), u"交房租"_s);
        QVERIFY(due1.at(1).toMap().value(u"whenLabel"_s).toString().contains(u"今天"_s));

        // Unacknowledged alerts survive a restart without re-triggering remind().
        {
            Planner restarted(dir.path());
            QSignalSpy repeated(&restarted, &Planner::remind);
            QCOMPARE(restarted.dueAlertsAt(fireAt).size(), 2);
            restarted.tick(fireAt);
            QCOMPARE(repeated.size(), 0);
            QCOMPARE(restarted.dueAlertsAt(fireAt).size(), 2);
        }

        // Snoozing 10 minutes hides due alerts, sets nextAlertWake, and survives restart.
        p.snoozeAlertsAt(10, fireAt);
        QCOMPARE(p.dueAlertsAt(fireAt).size(), 0);
        QCOMPARE(p.nextAlertWake(fireAt), fireAt.addSecs(600));
        {
            Planner restarted(dir.path());
            QCOMPARE(restarted.dueAlertsAt(fireAt.addSecs(599)).size(), 0);
            QCOMPARE(restarted.nextAlertWake(fireAt), fireAt.addSecs(600));
            restarted.tick(fireAt.addSecs(599));
            QCOMPARE(restarted.dueAlertsAt(fireAt.addSecs(599)).size(), 0);
            restarted.tick(fireAt.addSecs(600));
            QCOMPARE(restarted.dueAlertsAt(fireAt.addSecs(600)).size(), 2);
        }

        // Wake in original instance and dismiss one alert individually.
        p.tick(fireAt.addSecs(600));
        const auto afterWake = p.dueAlertsAt(fireAt.addSecs(600));
        QCOMPARE(afterWake.size(), 2);
        p.dismissAlert(afterWake.first().toMap().value(u"id"_s).toString());
        QCOMPARE(p.dueAlertsAt(fireAt.addSecs(600)).size(), 1);
        QCOMPARE(p.dueAlertsAt(fireAt.addSecs(600)).first().toMap().value(u"title"_s).toString(), u"交房租"_s);

        // Renaming the underlying event updates the active alert's title in place.
        QVERIFY(p.save(0,
            {{u"title"_s, u"交房租和水电"_s}, {u"date"_s, u"2027-02-13"_s}, {u"kind"_s, Countdown}, {u"moon"_s, false},
                {u"lead"_s, 0}, {u"time"_s, u"09:30"_s}}));
        QCOMPARE(p.dueAlertsAt(fireAt.addSecs(600)).size(), 1);
        QCOMPARE(p.dueAlertsAt(fireAt.addSecs(600)).first().toMap().value(u"title"_s).toString(), u"交房租和水电"_s);

        // Dismissing all clears alerts and omits "alerts" from calendar.json.
        p.dismissAlertsAt(fireAt.addSecs(600));
        QCOMPARE(p.dueAlertsAt(fireAt.addSecs(600)).size(), 0);
        QVERIFY(!p.hasPendingAlerts());
        {
            QFile f(dir.filePath(u"calendar.json"_s));
            QVERIFY(f.open(QIODevice::ReadOnly));
            QVERIFY(!f.readAll().contains("\"alerts\""));
        }

        // Deleting an event removes its active alert as well.
        QVERIFY(p.save(-1,
            {{u"title"_s, u"临时事项"_s}, {u"date"_s, u"2027-02-14"_s}, {u"kind"_s, Countdown}, {u"moon"_s, false},
                {u"lead"_s, 0}, {u"time"_s, u"08:00"_s}}));
        const QDateTime nextDay({2027, 2, 14}, {8, 0});
        p.tick(nextDay);
        QCOMPARE(p.dueAlertsAt(nextDay).size(), 1);
        QVERIFY(p.remove(2));
        QCOMPARE(p.dueAlertsAt(nextDay).size(), 0);
    }

    void clockRefreshIntervalIgnoresTokensAndQuotedLiterals()
    {
        Clock::Hooks hooks;
        hooks.taskbarProcess = []() -> DWORD { return 601; };
        hooks.endpoint = [](DWORD) -> HWND { return reinterpret_cast<HWND>(static_cast<uintptr_t>(0x60601)); };
        hooks.send = [](HWND, HWND, link::Face*) { return true; };

        Clock clock(std::move(hooks));
        const auto applyAndRead = [&](const QString& top, const QString& bottom) {
            clock.apply({{u"enabled"_s, true}, {u"top"_s, top}, {u"bottom"_s, bottom}, {u"font"_s, 0}, {u"tone"_s, 0}});
            return clock.refreshIntervalMs();
        };

        // Built-in preset M/d {lunar_short} contains 's' inside the token name, not as seconds format.
        QVERIFY(!Planner::clockShowsSeconds(u"M/d {lunar_short}"_s));
        QVERIFY(!Planner::clockShowsSeconds(u"HH:mm 'z'"_s));
        QVERIFY(Planner::clockShowsSeconds(u"HH:mm:ss"_s));
        QVERIFY(Planner::clockShowsSeconds(u"HH:mm z"_s));
        QCOMPARE(applyAndRead(u"HH:mm"_s, u"M/d {lunar_short}"_s), 30000);
        QCOMPARE(applyAndRead(u"HH:mm"_s, u"'{lunar_short}' M/d"_s), 30000);
        QCOMPARE(applyAndRead(u"HH:mm 'sec'"_s, u"M/d ddd"_s), 30000);
        QCOMPARE(applyAndRead(u"HH:mm 'it''s'"_s, u"M/d"_s), 30000);
        // Unquoted seconds / sub-seconds (including after escaped quotes or on the second line) tick every second.
        QCOMPARE(applyAndRead(u"HH:mm:ss"_s, u"M/d ddd"_s), 1000);
        QCOMPARE(applyAndRead(u"HH:mm"_s, u"H:m:s"_s), 1000);
        QCOMPARE(applyAndRead(u"HH:mm 'unclosed"_s, u"HH:mm:ss"_s), 1000);
        QCOMPARE(applyAndRead(u"HH:mm ''s''"_s, u"M/d"_s), 1000);
        QCOMPARE(applyAndRead(u"HH:mm:ss.zzz"_s, u"M/d"_s), 1000);
        // {festival} also contains 's' and must not trigger 1s ticking.
        QVERIFY(!Planner::clockShowsSeconds(u"HH:mm ddd {festival}"_s));
        QCOMPARE(applyAndRead(u"HH:mm ddd {festival}"_s, u"M月d日 {lunar}"_s), 30000);
    }

    void clockFestivalTokenPreviewNoteAndValidation()
    {
        const auto restore = qScopeGuard([locale = QLocale()] { QLocale::setDefault(locale); });
        QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));

        // 2026-02-17 is Spring Festival (Tuesday, lunar 1/1): matches the requested style verbatim.
        const QDateTime cny(QDate(2026, 2, 17), QTime(12, 25, 31));
        QCOMPARE(Planner::clockText(cny, u"HH:mm:ss ddd {festival}"_s), u"12:25:31 周二 春节"_s);
        QCOMPARE(Planner::clockText(cny, u"M月d日 {lunar}"_s), u"2月17日 正月初一"_s);

        // Solar term when there is no other festival (2026-04-05 is Qingming).
        QCOMPARE(Planner::clockText(QDateTime({2026, 4, 5}, {9, 0, 0}), u"HH:mm {festival}"_s), u"09:00 清明"_s);
        // Solar holiday (2027-05-01 Labor Day) and lunar eve (2027-02-05).
        QCOMPARE(Planner::clockText(QDateTime({2027, 5, 1}, {9, 0, 0}), u"HH:mm {festival}"_s), u"09:00 劳动节"_s);
        QCOMPARE(Planner::clockText(QDateTime({2027, 2, 5}, {9, 0, 0}), u"HH:mm {festival}"_s), u"09:00 除夕"_s);
        // Ordinary non-holiday date collapses trailing space cleanly.
        const QDateTime ordinary(QDate(2026, 7, 17), QTime(12, 25, 31));
        QCOMPARE(Planner::clockText(ordinary, u"HH:mm:ss ddd {festival}"_s), u"12:25:31 周五"_s);

        // Preview note appears on ordinary days when {festival}/{term} is used, and hides on the holiday itself.
        QVERIFY(Planner::clockPreviewNoteAt(ordinary, u"HH:mm"_s, u"M/d ddd"_s).isEmpty());
        QVERIFY(Planner::clockPreviewNoteAt(cny, u"HH:mm:ss ddd {festival}"_s, u"M月d日 {lunar}"_s).isEmpty());
        const QString festNote = Planner::clockPreviewNoteAt(ordinary, u"HH:mm:ss ddd {festival}"_s, u"M月d日 {lunar}"_s);
        QVERIFY2(festNote.startsWith(u"节日示例："_s) && festNote.contains(u"12:25:31"_s) && festNote.contains(u"七夕"_s),
            qPrintable(festNote));
        const QString termNote = Planner::clockPreviewNoteAt(ordinary, u"HH:mm"_s, u"M/d {term}"_s);
        QVERIFY2(termNote.startsWith(u"节气示例："_s) && termNote.contains(u"大暑"_s), qPrintable(termNote));
        QVERIFY(Planner::clockPreviewNoteAt(QDateTime({2026, 4, 5}, {9, 0}), u"HH:mm"_s, u"M/d {term}"_s).isEmpty());

        // Validation accepts the combined preset and rejects a top line that would become empty on ordinary days.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Planner p(dir.path());
        QVERIFY(p.clockLinesFit(u"HH:mm:ss ddd {festival}"_s, u"M月d日 {lunar}"_s));
        QVERIFY(!p.clockLinesFit(u"{festival}"_s, u"M/d"_s));
        QVERIFY(!p.clockLinesFit(u"{term}"_s, u"M/d"_s));
        QVERIFY(p.configure({{u"enabled"_s, true}, {u"top"_s, u"HH:mm:ss ddd {festival}"_s},
            {u"bottom"_s, u"M月d日 {lunar}"_s}, {u"font"_s, 0}, {u"tone"_s, 0}, {u"align"_s, 0}}));
        QVERIFY(!p.configure({{u"enabled"_s, true}, {u"top"_s, u"{festival}"_s},
            {u"bottom"_s, u"M/d"_s}, {u"font"_s, 0}, {u"tone"_s, 0}, {u"align"_s, 0}}));
    }
};

QTEST_GUILESS_MAIN(CalendarTest)
#include "tst_calendar.moc"
