#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTest>

using namespace Qt::StringLiterals;

class TestYiyan : public QObject {
    Q_OBJECT

private slots:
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
        call(u"shutdown"_s, {});
        QVERIFY(plugin.waitForFinished() || plugin.state() == QProcess::NotRunning);
    }
};

QTEST_GUILESS_MAIN(TestYiyan)
#include "tst_yiyan.moc"
