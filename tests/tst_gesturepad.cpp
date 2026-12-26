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

    // A V opened wide is recorded as what it is taken as when it is drawn: ↓↑.
    void aWideVIsRecordedAsDownAndUp()
    {
        PadReader reader;
        QSignalSpy dprChanged(&reader, &PadReader::dprChanged);
        reader.begin(0, 0, 1.5);
        QCOMPARE(reader.dpr(), 1.5);
        QCOMPARE(dprChanged.count(), 1);
        reader.begin(0, 0, 1.0);
        QCOMPARE(reader.dpr(), 1.0);
        QCOMPARE(dprChanged.count(), 2);
        reader.begin(0, 0, 1.0);
        QCOMPARE(dprChanged.count(), 2);
        reader.begin(100, 100, 1);
        for (int i = 1; i <= 100; ++i)
            reader.add(100 + 3.4 * i, 100 + 4 * std::min(i, 100 - i));
        QCOMPARE(reader.gesture(), u"DU"_s);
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
                              {u"trail"_s, true}, {u"hints"_s, true}, {u"fullScreen"_s, false}},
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
        // GitHub #747: the words are their own switch, apart from the trail.
        QVERIFY(!kept.has("hints"));
        editor.setHints(false);
        QVERIFY(kept["hints"].isBool() && !kept["hints"].toBool() && !editor.hints());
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
            else if (changed.typeId() == QMetaType::QString && name == u"dragCombo"_s)
                changed = u"ctrl+alt+left"_s;
            else if (changed.typeId() == QMetaType::QString && name == u"resizeCombo"_s)
                changed = u"ctrl+shift+right"_s;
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
                && tried.contains(u"hints"_s) && tried.contains(u"brightnessStep"_s) && tried.contains(u"altDrag"_s)
                && tried.contains(u"dragCombo"_s) && tried.contains(u"altResize"_s) && tried.contains(u"resizeCombo"_s),
            qPrintable(tried.join(u',')));
    }

    // GitHub #829: drag/resize combos normalize, reject unsafe strings, avoid colliding when both enabled.
    void dragAndResizeCombosAvoidCollisionsAndValidate()
    {
        using ws::gestureseditor::GestureEditor;
        GestureEditor editor;
        editor.applyState({{u"rules"_s, QString()}, {u"buttons"_s, u"right"_s}, {u"exclude"_s, QString()},
                              {u"altDrag"_s, false}, {u"dragCombo"_s, u"alt+middle"_s},
                              {u"altResize"_s, false}, {u"resizeCombo"_s, u"alt+right"_s}},
            true);
        QCOMPARE(editor.dragCombo(), u"alt+middle"_s);
        QCOMPARE(editor.resizeCombo(), u"alt+right"_s);

        // Unsafe combos are ignored.
        editor.setDragCombo(u"left"_s);
        editor.setDragCombo(u"ctrl+left"_s);
        editor.setDragCombo(u"win+left"_s);
        QCOMPARE(editor.dragCombo(), u"alt+middle"_s);

        // While altResize is off, altDrag can freely switch to alt+right; turning altResize on then auto-resolves.
        editor.setAltDrag(true);
        editor.setDragCombo(u"ALT + Right"_s);
        QCOMPARE(editor.dragCombo(), u"alt+right"_s);
        QJsonObject lastSaved;
        connect(&editor, &GestureEditor::saveRequested, this, [&](const QJsonObject& values) { lastSaved = values; });
        editor.setAltResize(true);
        QVERIFY(editor.altResize());
        QVERIFY(editor.resizeCombo() != editor.dragCombo());
        QCOMPARE(lastSaved.value(u"altResize"_s).toBool(), true);
        QCOMPARE(lastSaved.value(u"resizeCombo"_s).toString(), editor.resizeCombo());

        // While both are on, attempting to set resizeCombo == dragCombo is rejected.
        const QString before = editor.resizeCombo();
        editor.setResizeCombo(editor.dragCombo());
        QCOMPARE(editor.resizeCombo(), before);
    }

    void modifierWheelSlotsEditAndClear()
    {
        using ws::gestureseditor::GestureEditor;
        GestureEditor editor;
        editor.applyState({{u"rules"_s, QString()}, {u"buttons"_s, u"right"_s}, {u"exclude"_s, QString()}}, true);
        QVERIFY(editor.modifierWheelSlots(QString()).isEmpty());

        const QString trig = editor.wheelTrigger(true, true, false, true);
        QCOMPARE(trig, u"ctrl+shift:wheel:up"_s);
        editor.setSlot(trig, QString(), u"keys"_s, u"Ctrl+="_s);
        const QVariantList global = editor.modifierWheelSlots(QString());
        QCOMPARE(global.size(), 1);
        QCOMPARE(global.first().toMap().value(u"trigger"_s).toString(), trig);
        QCOMPARE(editor.slot(trig, QString()).value(u"kind"_s).toString(), u"keys"_s);

        // Setting a global modifier wheel rule to "nothing" removes it instead of leaving an empty slot.
        editor.setSlot(trig, QString(), u"nothing"_s, QString());
        QVERIFY(editor.modifierWheelSlots(QString()).isEmpty());

        // Per-app modifier wheel rules stay isolated from global rules and can be cleared.
        const QString appTrig = editor.wheelTrigger(false, false, true, false);
        QCOMPARE(appTrig, u"alt:wheel:down"_s);
        editor.setSlot(appTrig, u"chrome.exe"_s, u"builtin"_s, u"volumedown"_s);
        QVERIFY(editor.modifierWheelSlots(QString()).isEmpty());
        QCOMPARE(editor.modifierWheelSlots(u"chrome.exe"_s).size(), 1);
        QCOMPARE(editor.slot(appTrig, u"chrome.exe"_s).value(u"kind"_s).toString(), u"builtin"_s);
        QCOMPARE(editor.slot(appTrig, u"chrome.exe"_s).value(u"id"_s).toString(), u"volumedown"_s);
        editor.clearSlot(appTrig, u"chrome.exe"_s);
        QVERIFY(editor.modifierWheelSlots(u"chrome.exe"_s).isEmpty());
    }

    // GitHub #826: creating/editing/removing program groups, filtering group
    // rules separately from global/single-program rules, and round-tripping
    // through saveRequested + applyState.
    void programGroupsEditFilterAndPersist()
    {
        using ws::gestureseditor::GestureEditor;
        using ws::gestureseditor::RulesFilter;
        GestureEditor editor;
        editor.applyState({{u"rules"_s, QString()}, {u"buttons"_s, u"right"_s}, {u"exclude"_s, QString()}}, true);
        QJsonObject saved;
        connect(&editor, &GestureEditor::saveRequested, this, [&](const QJsonObject& values) { saved = values; });

        const QString scope = editor.addGroup(u"  浏览器  "_s);
        QCOMPARE(scope, u"group:g1"_s);
        QCOMPARE(editor.groups().size(), 1);
        QCOMPARE(editor.groups().first().toMap().value(u"name"_s).toString(), u"浏览器"_s);

        editor.addAppToGroup(u"g1"_s, u"Chrome; C:\\Apps\\CentBrowser.EXE"_s);
        QCOMPARE(editor.groups().first().toMap().value(u"apps"_s).toStringList(),
            (QStringList {u"chrome.exe"_s, u"centbrowser.exe"_s}));

        // Add a group gesture and wheel rule.
        const int groupRow = editor.addOrFind(u"UD"_s, 0, false, scope);
        editor.setAction(groupRow, u"builtin"_s, u"refresh"_s, scope);
        editor.setSlot(u"wheel:up"_s, scope, u"builtin"_s, u"prevtab"_s);
        QCOMPARE(editor.groups().first().toMap().value(u"count"_s).toInt(), 2);

        // Add a single-program override for centbrowser.exe and check groupRefs.
        const QString cent = editor.addProgram(u"centbrowser.exe"_s);
        QCOMPARE(cent, u"centbrowser.exe"_s);
        const int appRow = editor.addOrFind(u"UD"_s, 0, false, cent);
        editor.setAction(appRow, u"keys"_s, u"Ctrl+Shift+R"_s, cent);
        QCOMPARE(editor.programs().size(), 1);
        const QVariantList refs = editor.programs().first().toMap().value(u"groupRefs"_s).toList();
        QCOMPARE(refs.size(), 1);
        QCOMPARE(refs.first().toMap().value(u"scope"_s).toString(), scope);

        // RulesFilter keeps global, group, and single-program views cleanly separated.
        RulesFilter globalFilter;
        globalFilter.setSourceModel(editor.rules());
        globalFilter.setMode(0);
        for (int i = 0; i < globalFilter.rowCount(); ++i)
            QVERIFY(globalFilter.index(i, 0).data(globalFilter.roleNames().key("group")).toString().isEmpty());

        RulesFilter groupFilter;
        groupFilter.setSourceModel(editor.rules());
        groupFilter.setMode(2);
        groupFilter.setApp(scope);
        QCOMPARE(groupFilter.rowCount(), 1);
        QCOMPARE(groupFilter.index(0, 0).data(groupFilter.roleNames().key("on")).toString(), u"UD"_s);

        RulesFilter appFilter;
        appFilter.setSourceModel(editor.rules());
        appFilter.setMode(2);
        appFilter.setApp(cent);
        QCOMPARE(appFilter.rowCount(), 1);
        QCOMPARE(appFilter.index(0, 0).data(appFilter.roleNames().key("actionId")).toString(), u"Ctrl+Shift+R"_s);

        // Rename, persist, and reload into a fresh GestureEditor.
        QVERIFY(editor.renameGroup(u"g1"_s, u"常用浏览器"_s));
        QTRY_VERIFY(saved.contains(u"rules"_s));

        GestureEditor reloaded;
        reloaded.applyState({{u"rules"_s, saved.value(u"rules"_s)}}, true);
        QCOMPARE(reloaded.groups().size(), 1);
        QCOMPARE(reloaded.groups().first().toMap().value(u"name"_s).toString(), u"常用浏览器"_s);
        QCOMPARE(reloaded.groups().first().toMap().value(u"count"_s).toInt(), 2);
        QCOMPARE(reloaded.slot(u"wheel:up"_s, scope).value(u"id"_s).toString(), u"prevtab"_s);

        // Removing the group drops its rules without touching centbrowser.exe's own rule.
        reloaded.removeGroup(u"g1"_s);
        QVERIFY(reloaded.groups().isEmpty());
        QCOMPARE(reloaded.programs().size(), 1);
        QCOMPARE(reloaded.programs().first().toMap().value(u"count"_s).toInt(), 1);
        QVERIFY(reloaded.programs().first().toMap().value(u"groupRefs"_s).toList().isEmpty());

        // Restoring defaults clears groups as well.
        editor.restoreDefaults();
        QVERIFY(editor.groups().isEmpty());
    }

    void actionNoteShowsRunFlagsAndHidesMouseNoteOnCorners()
    {
        using ws::gestureseditor::RulesModel;
        RulesModel model;
        const auto addRule = [&](const char* on, gestures::Action action) {
            gestures::Rule r;
            r.on = on;
            r.action = std::move(action);
            return model.add(std::move(r), false);
        };
        const int hiddenRow = addRule("L", gestures::runAction(L"backup.bat", true, false));
        const int adminRow = addRule("R", gestures::runAction(L"backup.bat", false, true));
        const int bothRow = addRule("U", gestures::runAction(L"backup.bat", true, true));
        const int gestureMouseRow = addRule("D", gestures::builtinAction(gestures::Builtin::LeftClick));
        const int cornerMouseRow = addRule("corner:tl", gestures::builtinAction(gestures::Builtin::LeftClick));

        const auto noteOf = [&](int row) {
            return model.data(model.index(row), RulesModel::ActionNoteRole).toString();
        };
        QCOMPARE(noteOf(hiddenRow), u"不显示窗口"_s);
        QCOMPARE(noteOf(adminRow), u"管理员身份"_s);
        QCOMPARE(noteOf(bothRow), u"不显示窗口，管理员身份"_s);
        QCOMPARE(noteOf(gestureMouseRow), u"在起笔的地方"_s);
        QCOMPARE(noteOf(cornerMouseRow), QString());
    }

    void padRecordsKeyChordAndGuardsDisabledTriggerButton()
    {
        Page page;
        // Put pad completely visible (unclipped by tabs/list) for recording tests.
        page.content->setPosition(QPointF(0, 0));
        page.pad->setPosition(QPointF(24, 20));
        page.reader.setEnabledButtons({u"right"_s});
        page.reader.setPinTrigger(false);

        QSignalSpy finished(&page.reader, &PadReader::finished);
        const QPointF start = page.pad->mapToScene(QPointF(80, 40));
        const QPointF down = page.pad->mapToScene(QPointF(80, 110));
        const auto mouse = [&](QEvent::Type type, const QPointF& at, Qt::MouseButton btn, Qt::MouseButtons btns) {
            QMouseEvent ev(type, at, page.window.mapToGlobal(at), btn, btns, Qt::NoModifier);
            QCoreApplication::sendEvent(&page.window, &ev);
        };
        const auto key = [&](QEvent::Type type, int qtKey, Qt::KeyboardModifiers mods = Qt::NoModifier) {
            QKeyEvent ev(type, qtKey, mods);
            QCoreApplication::sendEvent(&page.window, &ev);
        };

        // 1. Drawing with a disabled trigger button (Middle when only Right is enabled) reports disabledButton="middle".
        mouse(QEvent::MouseButtonPress, start, Qt::MiddleButton, Qt::MiddleButton);
        mouse(QEvent::MouseMove, down, Qt::NoButton, Qt::MiddleButton);
        mouse(QEvent::MouseButtonRelease, down, Qt::MiddleButton, Qt::NoButton);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.last().at(0).toString(), QString());
        QCOMPARE(finished.last().at(4).toString(), u"middle"_s);

        // 2. Drawing with Left button alone still works as a convenience stroke.
        mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, down, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, down, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished.last().at(0).toString(), u"D"_s);
        QCOMPARE(finished.last().at(4).toString(), QString());

        // 3. Hold Right + press Q -> records "+k:Q" (and "r:+k:Q" when pinned).
        mouse(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
        key(QEvent::KeyPress, Qt::Key_Q);
        QVERIFY(page.reader.hasChord());
        QCOMPARE(page.reader.gesture(), u"+k:Q"_s);
        key(QEvent::KeyRelease, Qt::Key_Q);
        mouse(QEvent::MouseButtonRelease, start, Qt::RightButton, Qt::NoButton);
        QCOMPARE(finished.count(), 3);
        QCOMPARE(finished.last().at(0).toString(), u"+k:Q"_s);
        QCOMPARE(finished.last().at(4).toString(), QString());

        // 4. Hold Right + draw Down + press Space -> records "D+k:Space".
        mouse(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
        mouse(QEvent::MouseMove, down, Qt::NoButton, Qt::RightButton);
        key(QEvent::KeyPress, Qt::Key_Space);
        QCOMPARE(page.reader.gesture(), u"D+k:Space"_s);
        key(QEvent::KeyRelease, Qt::Key_Space);
        mouse(QEvent::MouseButtonRelease, down, Qt::RightButton, Qt::NoButton);
        QCOMPARE(finished.count(), 4);
        QCOMPARE(finished.last().at(0).toString(), u"D+k:Space"_s);

        // 5. Hold Left + press Q -> rejected as leftPrimaryChord.
        mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        key(QEvent::KeyPress, Qt::Key_Q);
        key(QEvent::KeyRelease, Qt::Key_Q);
        mouse(QEvent::MouseButtonRelease, start, Qt::LeftButton, Qt::NoButton);
        QCOMPARE(finished.count(), 5);
        QCOMPARE(finished.last().at(2).toBool(), true);

        // 6. Esc while drawing cancels recording cleanly without emitting finished.
        mouse(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
        QVERIFY(page.reader.drawing());
        key(QEvent::KeyPress, Qt::Key_Escape);
        QVERIFY(!page.reader.drawing());
        mouse(QEvent::MouseButtonRelease, start, Qt::RightButton, Qt::NoButton);
        QCOMPARE(finished.count(), 5);

        // 7. Once Middle is enabled and pinTrigger=true, Middle + Q records "m:+k:Q".
        page.reader.setEnabledButtons({u"right"_s, u"middle"_s});
        page.reader.setPinTrigger(true);
        mouse(QEvent::MouseButtonPress, start, Qt::MiddleButton, Qt::MiddleButton);
        key(QEvent::KeyPress, Qt::Key_Q);
        key(QEvent::KeyRelease, Qt::Key_Q);
        mouse(QEvent::MouseButtonRelease, start, Qt::MiddleButton, Qt::NoButton);
        QCOMPARE(finished.count(), 6);
        QCOMPARE(finished.last().at(0).toString(), u"m:+k:Q"_s);
        QCOMPARE(finished.last().at(4).toString(), QString());

        // 8. RulesModel displays key chords cleanly and switching trigger button preserves chordKey.
        using ws::gestureseditor::GestureEditor;
        GestureEditor editor;
        editor.applyState({{u"rules"_s, QString()}, {u"buttons"_s, u"right"_s}, {u"exclude"_s, QString()}}, true);
        const int row = editor.addOrFind(u"+k:Q"_s, 0, false, QString());
        editor.setAction(row, u"builtin"_s, u"closetab"_s, QString());
        const QModelIndex idx = editor.rules()->index(row);
        QCOMPARE(editor.rules()->data(idx, ws::gestureseditor::RulesModel::ArrowsRole).toString(), u"右+Q"_s);
        QCOMPARE(editor.rules()->data(idx, ws::gestureseditor::RulesModel::DescriptionRole).toString(), u"按住右键，再按 Q"_s);
        editor.setTriggerButton(row, u"middle"_s, QString());
        QCOMPARE(editor.rules()->data(idx, ws::gestureseditor::RulesModel::OnRole).toString(), u"m:+k:Q"_s);
        QCOMPARE(editor.rules()->data(idx, ws::gestureseditor::RulesModel::ArrowsRole).toString(), u"中+Q"_s);
        QCOMPARE(editor.rules()->data(idx, ws::gestureseditor::RulesModel::TriggerButtonDisabledRole).toBool(), true);
    }
};

QTEST_MAIN(GesturePadTest)
#include "tst_gesturepad.moc"
