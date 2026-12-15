// The mouse gestures' settings window: its drawing pad (PadReader) takes a
// press only where the pad is what is pressed. Scrolled under the page's
// tabs it is still laid out there, but the scrolling list clips it, and the
// tabs are what is clicked (a user's report: the tabs did not answer while
// the pad was under them). An open panel over it takes the press too.
// And what the window saves (GestureEditor) is what the plugin keeps
// (EditorWire.h).
#include "EditorWire.h"
#include "GestureEditor.h"
#include "PadReader.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaProperty>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace {

using ws::gestureseditor::PadReader;

// Sent straight to the window, as Windows delivers them; `pos` in the
// window's own logical pixels.
void send(QQuickWindow& window, QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent event(type, pos, pos, window.mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &event);
}

void press(QQuickWindow& window, QPointF pos, Qt::MouseButton button = Qt::RightButton)
{
    send(window, QEvent::MouseButtonPress, pos, button, button);
}

void release(QQuickWindow& window, QPointF pos, Qt::MouseButton button = Qt::RightButton)
{
    send(window, QEvent::MouseButtonRelease, pos, button, Qt::NoButton);
}

// The settings window as GesturesWindow.qml lays it out: the tabs at the top
// (they take the left button), under them the cards in a list that clips,
// scrolled so that the pad's top 40 pixels are under the tabs.
struct Page {
    QQuickWindow window;
    std::unique_ptr<QQuickItem> tabs = std::make_unique<QQuickItem>(window.contentItem());
    std::unique_ptr<QQuickItem> list = std::make_unique<QQuickItem>(window.contentItem());
    std::unique_ptr<QQuickItem> content = std::make_unique<QQuickItem>(list.get());
    std::unique_ptr<QQuickItem> pad = std::make_unique<QQuickItem>(content.get());
    PadReader reader;

    Page()
    {
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        window.setGeometry(100, 100, 400, 300);
        window.contentItem()->setSize(QSizeF(400, 300));
        tabs->setSize(QSizeF(400, 60));
        tabs->setAcceptedMouseButtons(Qt::LeftButton);
        list->setPosition(QPointF(0, 60));
        list->setSize(QSizeF(400, 240));
        list->setClip(true);
        content->setPosition(QPointF(0, -80)); // scrolled down 80
        content->setSize(QSizeF(400, 600));
        pad->setPosition(QPointF(24, 60)); // in the window: 20 to 160, its top 40 under the tabs
        pad->setSize(QSizeF(352, 140));
        reader.setTarget(pad.get());
    }
};

} // namespace

class GesturePadTest : public QObject {
    Q_OBJECT

private slots:
    // Where the pad shows, a press draws on it, as before.
    void pressOnTheShownPadDraws()
    {
        Page page;
        QSignalSpy finished(&page.reader, &PadReader::finished);
        press(page.window, QPointF(200, 120));
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 120));
        QVERIFY(!page.reader.drawing());
        QCOMPARE(finished.count(), 1);
    }

    // Under the tabs it is hidden: a click there is the tabs', with either button.
    void pressOnTheTabsOverThePadIsTheTabs()
    {
        Page page;
        QSignalSpy finished(&page.reader, &PadReader::finished);
        for (const Qt::MouseButton button : {Qt::LeftButton, Qt::RightButton, Qt::MiddleButton}) {
            press(page.window, QPointF(200, 40), button);
            QVERIFY2(!page.reader.drawing(), qPrintable(QString::number(button)));
            release(page.window, QPointF(200, 40), button);
        }
        QCOMPARE(finished.count(), 0);
    }

    // The list's own edge clips it even where nothing takes the press above it.
    void pressPastTheListsEdgeIsNotThePad()
    {
        Page page;
        page.tabs->setVisible(false);
        press(page.window, QPointF(200, 40));
        QVERIFY(!page.reader.drawing());
    }

    // An open panel laid over the window (PickerPanel, DropMenu) takes the press.
    void panelOverThePadTakesThePress()
    {
        Page page;
        QQuickItem panel(page.window.contentItem());
        panel.setSize(QSizeF(400, 300));
        panel.setZ(1000);
        panel.setAcceptedMouseButtons(Qt::AllButtons);
        press(page.window, QPointF(200, 120));
        QVERIFY(!page.reader.drawing());
        release(page.window, QPointF(200, 120));

        panel.setVisible(false); // closed: the pad again
        press(page.window, QPointF(200, 120));
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 120));
    }

    // Items drawn inside the pad that take no buttons (its words, its trail) do not stop it.
    void wordsOnThePadDoNotStopIt()
    {
        Page page;
        QQuickItem words(page.content.get());
        words.setPosition(QPointF(24, 60));
        words.setSize(QSizeF(352, 140));
        words.setZ(1);
        press(page.window, QPointF(200, 120));
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 120));
    }

    // Once it draws, the press's other buttons and the drag are its own wherever they go (a chord).
    void aStartedGestureKeepsTheMouse()
    {
        Page page;
        QSignalSpy finished(&page.reader, &PadReader::finished);
        press(page.window, QPointF(200, 120));
        send(page.window, QEvent::MouseMove, QPointF(200, 40), Qt::NoButton, Qt::RightButton); // up, over the tabs
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 40));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.constFirst().constFirst().toString(), QStringLiteral("U"));
    }

    // GitHub #604: every setting the window saves gets to Win顺. The trigger
    // buttons were left out of what the plugin read from the window's
    // lines: chosen there, they neither took effect nor were there the next
    // time the window opened. Each line as the window writes it (EditorMain),
    // read as the plugin reads it (EditorHost, savedValues).
    void whatTheWindowSavesThePluginKeeps()
    {
        using ws::gestureseditor::GestureEditor;
        GestureEditor editor;
        editor.applyState({{u"rules"_s, QString()}, {u"buttons"_s, u"right"_s}, {u"exclude"_s, QString()},
                              {u"trail"_s, true}, {u"fullScreen"_s, false}},
            true);
        winshun::Json kept = winshun::Json::Object {};
        int lost = 0;
        connect(&editor, &GestureEditor::saveRequested, this, [&](const QJsonObject& values) {
            QJsonObject line = values;
            line.insert(u"type"_s, u"save"_s);
            const std::optional<winshun::Json> message
                = winshun::Json::parse(QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString());
            QVERIFY(message);
            const winshun::Json read = gestures::savedValues(*message);
            for (const QString& key : values.keys()) {
                if (read.has(key.toUtf8().constData()))
                    kept.set(key.toStdString(), read[key.toStdString()]);
                else
                    ++lost;
            }
        });

        editor.toggleButton(u"middle"_s);
        QCOMPARE(editor.buttons(), (QStringList {u"right"_s, u"middle"_s}));
        QCOMPARE(QString::fromStdString(kept["buttons"].toString()), u"right,middle"_s);
        editor.toggleButton(u"right"_s);
        QCOMPARE(QString::fromStdString(kept["buttons"].toString()), u"middle"_s);
        editor.toggleButton(u"middle"_s); // the last one stays: nothing to save
        QCOMPARE(editor.buttons(), QStringList {u"middle"_s});

        editor.setTrail(false);
        QVERIFY(kept["trail"].isBool() && !kept["trail"].toBool());
        editor.setFullScreen(true);
        QVERIFY(kept["fullScreen"].toBool());
        editor.addExcluded(u"mstsc.exe"_s);
        QCOMPARE(QString::fromStdString(kept["exclude"].toString()), u"mstsc.exe"_s);
        // The selection bar: turned on, it saves its usual buttons too.
        editor.setBarOnly(true);
        QVERIFY(kept["barOnly"].toBool() && editor.barOnly());
        QVERIFY(kept["bar"].isBool() && kept["bar"].toBool());
        QVERIFY(kept["rules"].toString().find("bar:4") != std::string::npos);
        const auto allRules = kept["rules"].toString();
        editor.applyState({{u"barOnly"_s, true}, {u"bar"_s, true}}, true);
        editor.setBarOnly(false);
        QVERIFY(!kept["barOnly"].toBool() && editor.bar());
        QCOMPARE(kept["rules"].toString(), allRules);
        editor.restoreDefaults();
        QTRY_VERIFY(kept["rules"].isString()); // the rules are saved once the edit is done
        QCOMPARE(lost, 0);

        // What is no setting of the window's is not passed on.
        const winshun::Json other = gestures::savedValues(
            *winshun::Json::parse(R"({"type":"save","buttons":7,"trail":"yes","more":"x","paused":true})"));
        QVERIFY(other.toObject().empty());
    }

    // GitHub #670: "corners and edges still work in left-alone programs" (and the
    // corner delay beside it) was shown and switched in the window but never
    // kept: the window gained two settings and the list EditorWire.h reads from
    // its lines did not. The test above names the settings it knows; this one
    // takes every writable property of the editor, so a setting added later and
    // left out of the list fails here without anyone remembering to add it.
    // GitHub #721: a gesture dragged elsewhere in the list is kept there.
    void aMovedGestureIsKeptInItsPlace()
    {
        using ws::gestureseditor::GestureEditor;
        GestureEditor editor;
        editor.useSample();
        const std::vector<gestures::Rule> before = editor.rules()->saved();
        QVERIFY(before.size() >= 3);
        QJsonObject saved;
        connect(&editor, &GestureEditor::saveRequested, this, [&](const QJsonObject& values) { saved = values; });
        editor.moveRule(0, 2);
        QTRY_VERIFY(!saved.isEmpty()); // saved a moment later
        const auto kept = gestures::parseRules(saved.value(u"rules"_s).toString().toStdString());
        QVERIFY(kept);
        QCOMPARE(kept->size(), before.size());
        QVERIFY((*kept)[0] == before[1] && (*kept)[1] == before[2] && (*kept)[2] == before[0]);
        editor.moveRule(2, 0);
        QVERIFY(editor.rules()->saved() == before);
    }

    // A user's report (官网, c9848640): after deleting a gesture from the list,
    // deleting the last one did nothing and the next click deleted another. The
    // rows after a removed one went on carrying the row number they had
    // (`sourceRow`, what a row's delete button hands to GestureEditor::remove),
    // one too high, because only a move told the list those numbers changed.
    void rowsAfterADeletedGestureCarryTheirNewRowNumber()
    {
        using ws::gestureseditor::GestureEditor;
        using ws::gestureseditor::RulesFilter;
        GestureEditor editor;
        editor.useSample();
        RulesFilter filter; // the page of gestures drawn anywhere, as GestureList.qml makes it
        filter.setSourceModel(editor.rules());
        filter.setMode(0);

        QQmlEngine engine;
        engine.rootContext()->setContextProperty(u"rows"_s, &filter);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            ListView {
                width: 300; height: 20000; cacheBuffer: 20000
                model: rows
                delegate: Item {
                    required property int sourceRow
                    width: 300; height: 20
                }
            })",
            QUrl());
        QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));
        QQuickWindow window;
        std::unique_ptr<QQuickItem> view(qobject_cast<QQuickItem*>(component.create()));
        QVERIFY(view);
        view->setParentItem(window.contentItem());

        // The row number a row's delete button would pass, as the list shows it now.
        const auto delegateRow = [&](int proxyRow) {
            QMetaObject::invokeMethod(view.get(), "forceLayout");
            QQuickItem* item = nullptr;
            QMetaObject::invokeMethod(view.get(), "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, proxyRow));
            return item ? item->property("sourceRow").toInt() : -1;
        };
        const auto allRowsAreRight = [&] {
            for (int i = 0; i < filter.rowCount(); ++i) {
                if (delegateRow(i) != filter.mapToSource(filter.index(i, 0)).row())
                    return false;
            }
            return true;
        };
        const auto onOf = [&](int proxyRow) {
            return filter.index(proxyRow, 0).data(filter.roleNames().key("on")).toString().toStdString();
        };
        QVERIFY(filter.rowCount() >= 4);
        QVERIFY(allRowsAreRight());

        editor.remove(delegateRow(0), QString()); // the first gesture goes
        QVERIFY2(allRowsAreRight(), "a row after the deleted one kept its old row number");

        // The last one now: its own button deletes it, and nothing else.
        const int total = static_cast<int>(editor.rules()->rules().size());
        const std::string last = onOf(filter.rowCount() - 1);
        const auto same = [&](const gestures::Rule& rule) { return rule.on == last && rule.apps.empty() && !rule.selection; };
        QVERIFY(std::ranges::count_if(editor.rules()->rules(), same) == 1);
        editor.remove(delegateRow(filter.rowCount() - 1), QString());
        QCOMPARE(static_cast<int>(editor.rules()->rules().size()), total - 1);
        QCOMPARE(std::ranges::count_if(editor.rules()->rules(), same), 0);
        QVERIFY(allRowsAreRight());
    }

    void everyWritableSettingOfTheWindowIsKept()
    {
        using ws::gestureseditor::GestureEditor;
        GestureEditor editor;
        editor.applyState({{u"rules"_s, QString()}, {u"buttons"_s, u"right"_s}, {u"exclude"_s, QString()}}, true);

        const QMetaObject* meta = editor.metaObject();
        QStringList tried;
        for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i) { // its own, not QObject's objectName
            const QMetaProperty property = meta->property(i);
            if (!property.isWritable() || !property.hasNotifySignal())
                continue;
            const QString name = QString::fromLatin1(property.name());
            QVariant changed = property.read(&editor);
            if (changed.typeId() == QMetaType::Bool)
                changed = !changed.toBool();
            else if (changed.typeId() == QMetaType::Int)
                changed = changed.toInt() + 50; // a clamped one still moves: 5 -> 25, 150 -> 200
            else
                QFAIL(qPrintable(u"a writable property of an unknown kind: "_s + name));

            QSignalSpy saved(&editor, &GestureEditor::saveRequested);
            QSignalSpy paused(&editor, &GestureEditor::pauseRequested);
            QVERIFY2(property.write(&editor, changed), qPrintable(name));
            tried << name;
            if (name == u"paused"_s) { // the one that is not a setting: the plugin pauses the engine (hooks.pause)
                QCOMPARE(paused.count(), 1);
                continue;
            }
            QVERIFY2(saved.count() >= 1, qPrintable(name + u" saved nothing"_s));
            for (const QList<QVariant>& arguments : saved) {
                const QJsonObject values = arguments.constFirst().toJsonObject();
                QJsonObject line = values;
                line.insert(u"type"_s, u"save"_s);
                const std::optional<winshun::Json> message
                    = winshun::Json::parse(QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString());
                QVERIFY(message);
                const winshun::Json read = gestures::savedValues(*message);
                for (const QString& key : values.keys())
                    QVERIFY2(read.has(key.toUtf8().constData()), qPrintable(name + u" saves \""_s + key + u"\", which the plugin drops"_s));
            }
        }
        // The third gate: Win顺 keeps only what the plugin's manifest declares, each as its own type
        // (plugin::secrets::acceptedUpdate), so every key the list passes on is declared there.
        QFile manifestFile(QString::fromUtf8(GESTURES_MANIFEST));
        QVERIFY2(manifestFile.open(QIODevice::ReadOnly), GESTURES_MANIFEST);
        QHash<QString, QString> declared;
        for (const QJsonValue& setting : QJsonDocument::fromJson(manifestFile.readAll()).object().value(u"settings"_s).toArray())
            declared.insert(setting.toObject().value(u"key"_s).toString(), setting.toObject().value(u"type"_s).toString());
        const auto declaredAs = [&](const char* key, const QString& type) {
            return declared.value(QString::fromLatin1(key)) == type;
        };
        for (const char* key : gestures::kSavedTexts)
            QVERIFY2(declaredAs(key, u"text"_s), key);
        for (const char* key : gestures::kSavedFlags)
            QVERIFY2(declaredAs(key, u"bool"_s), key);
        for (const char* key : gestures::kSavedNumbers)
            QVERIFY2(declaredAs(key, u"number"_s), key);

        // The properties this walks are the settings (a guard against walking nothing).
        QVERIFY2(tried.contains(u"cornersInExcluded"_s) && tried.contains(u"cornerDelay"_s) && tried.contains(u"trail"_s)
                && tried.contains(u"brightnessStep"_s),
            qPrintable(tried.join(u',')));
    }
};

QTEST_MAIN(GesturePadTest)
#include "tst_gesturepad.moc"
