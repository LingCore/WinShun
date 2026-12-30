#include <QTemporaryDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTest>

#include "../src/yiyan-plugin/QuoteBook.h"

using namespace Qt::StringLiterals;

class TestYiyan : public QObject {
    Q_OBJECT

private slots:
    void textFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"句库.txt"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("\xef\xbb\xbf 早安\r\n第二句\r\n  早安 \n");
        file.close();
        std::string merged;
        QCOMPARE(yiyan::importLines(path.toStdWString(), "原有\n早安", merged), ERROR_SUCCESS);
        QCOMPARE(QString::fromStdString(merged), u"原有\n早安\n第二句"_s);
        const auto output = dir.filePath(u"副本.txt"_s).toStdWString();
        QCOMPARE(yiyan::exportLines(output, merged), ERROR_SUCCESS);
        std::string again;
        QCOMPARE(yiyan::importLines(output, {}, again), ERROR_SUCCESS);
        QCOMPARE(again, merged);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("\xff\xfe");
        file.close();
        QVERIFY(yiyan::importLines(path.toStdWString(), merged, again) != ERROR_SUCCESS);
        QCOMPARE(again, merged);
    }

    void resumeRound()
    {
        yiyan::Deck first, restored;
        first.reset({"A", "B", "C"});
        restored.reset({"A", "B", "C"});
        yiyan::Schedule state{1000, 42}, recovered;
        const auto line = first.draw(true);
        std::stringstream saved;
        first.save(saved, state);
        QCOMPARE(restored.restore(saved, recovered, true), line);
        QCOMPARE(restored.draw(true), first.draw(true));
        QCOMPARE(recovered.start, 1000);
        QCOMPARE(recovered.period, 42);
    }

    void intervals()
    {
        yiyan::Schedule schedule;
        QVERIFY(schedule.advance("interval", 30, 1000, 1, true));
        QVERIFY(!schedule.advance("interval", 30, 2799, 2, true));
        QVERIFY(schedule.advance("interval", 30, 2800, 2, false));
        QVERIFY(!schedule.advance("interval", 30, 2801, 2, true));
        schedule = {};
        QVERIFY(schedule.advance("day", 0, 1000, 23, false));
        QVERIFY(!schedule.advance("day", 0, 1200, 23, true));
        QVERIFY(schedule.advance("day", 0, 1300, 24, true));
    }

    void editor()
    {
        QProcess plugin;
        plugin.start(QString::fromUtf8(YIYAN_EXE), QStringList{});
        QVERIFY(plugin.waitForStarted());
        const auto send = [&](QJsonObject message) {
            message.insert(u"jsonrpc"_s, u"2.0"_s);
            plugin.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        };
        const auto receive = [&](const QString& method) {
            while (plugin.canReadLine() || plugin.waitForReadyRead(2000)) {
                if (!plugin.canReadLine())
                    continue;
                const auto msg = QJsonDocument::fromJson(plugin.readLine()).object();
                if (msg.value(u"method"_s).toString() != method)
                    continue;
                if (msg.contains(u"id"_s))
                    send({{u"id"_s, msg.value(u"id"_s)}, {u"result"_s, QJsonObject{}}});
                return msg.value(u"params"_s).toObject();
            }
            return QJsonObject{};
        };
        QJsonObject draft{{u"format"_s, u"{quote}"_s}, {u"source"_s, u"mine"_s}, {u"lines"_s, u"早安"_s},
            {u"frequency"_s, u"interval"_s}, {u"interval"_s, 30}, {u"unit"_s, u"minutes"_s}};
        send({{u"id"_s, 1}, {u"method"_s, u"initialize"_s}, {u"params"_s, QJsonObject{
            {u"settings"_s, draft}, {u"locale"_s, u"zh"_s}, {u"capabilities"_s, QJsonObject{{u"hostUi"_s, true}}}}}});
        send({{u"id"_s, 2}, {u"method"_s, u"showSettings"_s}});
        const auto tool = u"winshun/tool"_s;
        const auto openCall = receive(tool);
        QCOMPARE(openCall.value(u"name"_s).toString(), u"ui_open"_s);
        // Non-row controls must not set fill=true so older WinShun hosts never stretch
        // them vertically on tall windows; row siblings keep fill=true to split width.
        const auto openArgs = openCall.value(u"arguments"_s).toObject();
        const auto findNode = [](const auto& self, const QJsonArray& arr, QStringView id) -> QJsonObject {
            for (const QJsonValue& v : arr) {
                const QJsonObject o = v.toObject();
                if (o.value(u"id"_s).toString() == id)
                    return o;
                if (o.value(u"children"_s).isArray()) {
                    if (const QJsonObject found = self(self, o.value(u"children"_s).toArray(), id); !found.isEmpty())
                        return found;
                }
            }
            return {};
        };
        const QJsonArray body = openArgs.value(u"body"_s).toArray();
        QCOMPARE(findNode(findNode, body, u"format").value(u"fill"_s).toBool(false), false);
        QCOMPARE(findNode(findNode, body, u"order").value(u"fill"_s).toBool(false), false);
        QCOMPARE(findNode(findNode, body, u"source").value(u"fill"_s).toBool(false), true);
        QCOMPARE(findNode(findNode, body, u"frequency").value(u"fill"_s).toBool(false), true);
        QCOMPARE(findNode(findNode, body, u"interval").value(u"fill"_s).toBool(false), true);
        QCOMPARE(findNode(findNode, body, u"unit").value(u"fill"_s).toBool(false), true);
        const auto event = [&](QString type, QString id) {
            send({{u"method"_s, u"ui/event"_s}, {u"params"_s, QJsonObject{{u"type"_s, type},
                {u"id"_s, id}, {u"values"_s, draft}}}});
        };
        draft.insert(u"lines"_s, u"你好\n你好\n世界"_s);
        draft.insert(u"interval"_s, u"0"_s);
        event(u"change"_s, u"interval"_s);
        const auto patch = receive(tool).value(u"arguments"_s).toObject().value(u"patch"_s).toObject();
        QCOMPARE(patch.value(u"preview"_s).toObject().value(u"text"_s).toString(), u"你好"_s);
        QVERIFY(patch.value(u"save"_s).toObject().value(u"disabled"_s).toBool());
        draft.insert(u"interval"_s, u"15"_s);
        event(u"click"_s, u"save"_s);
        const auto saved = receive(u"winshun/settings/update"_s).value(u"settings"_s).toObject();
        QCOMPARE(saved.value(u"interval"_s).toInt(), 15);
        QCOMPARE(saved.value(u"lines"_s).toString(), u"你好\n世界"_s);
        QCOMPARE(receive(tool).value(u"name"_s).toString(), u"ui_close"_s);
        send({{u"id"_s, 3}, {u"method"_s, u"shutdown"_s}});
        QVERIFY(plugin.waitForFinished());
    }

    void placeholder()
    {
        QProcess plugin;
        plugin.start(QString::fromUtf8(YIYAN_EXE), QStringList{});
        QVERIFY(plugin.waitForStarted());
        int id = 0;
        auto call = [&](QString method, QJsonObject params) {
            QJsonObject request{{u"jsonrpc"_s, u"2.0"_s}, {u"method"_s, method}, {u"params"_s, params}};
            if (method != u"settingsChanged")
                request.insert(u"id"_s, ++id);
            plugin.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
            if (method == u"settingsChanged")
                return QJsonObject{};
            while (plugin.canReadLine() || plugin.waitForReadyRead(2000)) {
                if (!plugin.canReadLine())
                    continue;
                const auto msg = QJsonDocument::fromJson(plugin.readLine()).object();
                if (msg.value(u"id"_s).toInt() == id)
                    return msg.value(u"result"_s).toObject();
            }
            return QJsonObject{};
        };
        QJsonObject settings{{u"format"_s, u"{日期} {星期} {时间} · {一言}"_s}, {u"lines"_s, u"  早安  \r\n\n 晚安 "_s}};
        call(u"initialize"_s, {{u"settings"_s, settings}, {u"locale"_s, u"zh"_s}});
        auto read = [&](bool opened) {
            return call(u"placeholder"_s, {{u"opened"_s, opened}, {u"locale"_s, u"zh"_s}}).value(u"text"_s).toString();
        };
        const auto first = read(true);
        QVERIFY2(first.contains(u"月") && first.contains(u"星期") && first.contains(u':'), qPrintable(first));
        const auto line = first.section(u'·', -1).trimmed();
        QVERIFY(line == u"早安" || line == u"晚安");
        QVERIFY(read(false).endsWith(line));
        QVERIFY(!read(true).endsWith(line));
        for (const auto& frequency : {u"hour"_s, u"day"_s}) {
            settings.insert(u"frequency"_s, frequency);
            settings.insert(u"format"_s, u"{quote}"_s);
            call(u"settingsChanged"_s, {{u"settings"_s, settings}});
            const auto stable = read(true);
            QVERIFY(!stable.isEmpty());
            QCOMPARE(read(true), stable);
        }
        settings.insert(u"lines"_s, u"{time} <b>Hello</b>"_s);
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        QCOMPARE(read(true), u"{time} <b>Hello</b>"_s);
        settings.insert(u"format"_s, u"  Hello  "_s);
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        QCOMPARE(read(true), u"Hello"_s);
        settings.insert(u"format"_s, u"{quote}"_s);
        settings.insert(u"source"_s, u"online"_s);
        settings.insert(u"i"_s, false);
        settings.insert(u"k"_s, false);
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        QCOMPARE(read(true), u"{time} <b>Hello</b>"_s); // no selected categories, stay local
        settings.insert(u"format"_s, QString{});
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        QVERIFY(read(true).isEmpty());
        settings = {{u"format"_s, u"{quote}"_s}, {u"source"_s, u"mine"_s},
            {u"lines"_s, u"甲\n乙\n甲\n 丙 "_s}, {u"order"_s, u"sequence"_s}};
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        for (const auto& expected : {u"甲"_s, u"乙"_s, u"丙"_s, u"甲"_s}) {
            QCOMPARE(read(true), expected);
            QCOMPARE(read(false), expected);
        }
        settings.insert(u"order"_s, u"shuffle"_s);
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        QString previous;
        for (int round = 0; round < 5; ++round) {
            QSet<QString> seen;
            for (int i = 0; i < 3; ++i) {
                const auto line = read(true);
                QVERIFY(line != previous);
                previous = line;
                seen.insert(line);
            }
            QCOMPARE(seen.size(), 3);
        }
        settings.insert(u"frequency"_s, u"interval"_s);
        settings.insert(u"interval"_s, 30);
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        const auto same = read(true);
        QCOMPARE(read(true), same);
        settings.insert(u"source"_s, u"builtin"_s);
        call(u"settingsChanged"_s, {{u"settings"_s, settings}});
        QVERIFY(read(true).size() > 1);
        call(u"shutdown"_s, {});
        QVERIFY(plugin.waitForFinished() || plugin.state() == QProcess::NotRunning);
    }
};

QTEST_GUILESS_MAIN(TestYiyan)
#include "tst_yiyan.moc"
