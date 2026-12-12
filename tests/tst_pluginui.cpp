#include "Host.h"
#include "Phosphor.h"
#include "PluginUiManager.h"
#include "PluginUiSpec.h"
#include "SystemTheme.h"
#include "TestJunction.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <memory>
#include <windows.h>

using namespace Qt::StringLiterals;
using namespace ws;
using namespace ws::plugin;
using namespace ws::plugin::ui;

namespace {

bool writeTinyPng(const QString& path)
{
    QImage img(4, 4, QImage::Format_ARGB32);
    img.fill(Qt::red);
    return img.save(path, "PNG");
}

QQuickItem* findVisual(QQuickItem* root, const QString& objectName)
{
    if (!root)
        return nullptr;
    if (root->objectName() == objectName)
        return root;
    for (QQuickItem* child : root->childItems()) {
        if (QQuickItem* hit = findVisual(child, objectName))
            return hit;
    }
    return nullptr;
}

} // namespace

class TestPluginUi : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        ws::phosphor::loadFonts();
    }

    void parseOpenValidatesAllCoreComponentsAndDefaults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pngPath = dir.filePath(u"sample.png"_s);
        QVERIFY(writeTinyPng(pngPath));
        const Context ctx {dir.path(), dir.path()};

        const QJsonObject args {
            {u"title"_s, u"  \u202E插件窗口\t演示  "_s},
            {u"subtitle"_s, u"副标题"_s},
            {u"icon"_s, u"ph:palette"_s},
            {u"width"_s, 700},
            {u"height"_s, 540},
            {u"toolbar"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"run"_s}, {u"text"_s, u"运行"_s}, {u"icon"_s, u"ph:play"_s}, {u"variant"_s, u"primary"_s}},
            }},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"banner"_s}, {u"id"_s, u"tip"_s}, {u"tone"_s, u"info"_s}, {u"title"_s, u"提示"_s}, {u"text"_s, u"正文"_s}},
                QJsonObject {{u"type"_s, u"section"_s}, {u"title"_s, u"表单"_s}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"name"_s}, {u"value"_s, u"Alice"_s}, {u"live"_s, true}},
                    QJsonObject {{u"type"_s, u"textarea"_s}, {u"id"_s, u"notes"_s}, {u"value"_s, u"line1\nline2"_s}, {u"mono"_s, true}},
                    QJsonObject {{u"type"_s, u"toggle"_s}, {u"id"_s, u"flag"_s}, {u"value"_s, true}},
                    QJsonObject {{u"type"_s, u"checkbox"_s}, {u"id"_s, u"agree"_s}, {u"value"_s, false}},
                    QJsonObject {{u"type"_s, u"choice"_s}, {u"id"_s, u"mode"_s}, {u"value"_s, u"b"_s},
                        {u"options"_s, QJsonArray {u"a"_s, QJsonObject {{u"value"_s, u"b"_s}, {u"title"_s, u"选项 B"_s}}}}},
                    QJsonObject {{u"type"_s, u"slider"_s}, {u"id"_s, u"vol"_s}, {u"min"_s, 0}, {u"max"_s, 10}, {u"step"_s, 0.5}, {u"value"_s, 25}},
                    QJsonObject {{u"type"_s, u"file"_s}, {u"id"_s, u"f"_s}, {u"extensions"_s, QJsonArray {u".json"_s, u"txt"_s}}},
                    QJsonObject {{u"type"_s, u"folder"_s}, {u"id"_s, u"d"_s}},
                    QJsonObject {{u"type"_s, u"settingRow"_s}, {u"title"_s, u"行"_s},
                        {u"control"_s, QJsonObject {{u"type"_s, u"toggle"_s}, {u"id"_s, u"rowToggle"_s}, {u"value"_s, true}}}},
                }}},
                QJsonObject {{u"type"_s, u"code"_s}, {u"id"_s, u"out"_s}, {u"language"_s, u"JSON"_s}, {u"text"_s, u"{}"_s}},
                QJsonObject {{u"type"_s, u"kv"_s}, {u"items"_s, QJsonArray {QJsonObject {{u"label"_s, u"K"_s}, {u"value"_s, u"V"_s}, {u"copyable"_s, true}}}}},
                QJsonObject {{u"type"_s, u"progress"_s}, {u"id"_s, u"prog"_s}, {u"text"_s, u"进度"_s}, {u"value"_s, 0.5}},
                QJsonObject {{u"type"_s, u"image"_s}, {u"source"_s, u"sample.png"_s}},
                QJsonObject {{u"type"_s, u"list"_s}, {u"id"_s, u"items"_s}, {u"selected"_s, u"i2"_s},
                    {u"items"_s, QJsonArray {
                        QJsonObject {{u"id"_s, u"i1"_s}, {u"title"_s, u"一"_s}},
                        QJsonObject {{u"id"_s, u"i2"_s}, {u"title"_s, u"二"_s}, {u"badge"_s, u"新"_s}},
                    }}},
            }},
            {u"footer"_s, QJsonObject {
                {u"text"_s, u"就绪"_s},
                {u"actions"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"button"_s}, {u"text"_s, u"文档"_s}, {u"openUrl"_s, u"https://example.com/docs"_s}},
                    QJsonObject {{u"type"_s, u"button"_s}, {u"text"_s, u"关闭"_s}, {u"close"_s, true}},
                }},
            }},
            {u"values"_s, QJsonObject {{u"name"_s, u"Bob"_s}}},
        };

        QString err;
        const auto spec = parseOpen(args, ctx, &err);
        QVERIFY2(spec.has_value(), qUtf8Printable(err));
        QCOMPARE(spec->id, u"main"_s);
        // BiDi override U+202E stripped and whitespace normalized.
        QCOMPARE(spec->title, u"插件窗口 演示"_s);
        QCOMPARE(spec->iconGlyph, u"ph:palette"_s);
        // Explicit `values` overrides inline node value; slider clamped to max.
        QCOMPARE(spec->values.value(u"name"_s).toString(), u"Bob"_s);
        QCOMPARE(spec->values.value(u"notes"_s).toString(), u"line1\nline2"_s);
        QCOMPARE(spec->values.value(u"flag"_s).toBool(), true);
        QCOMPARE(spec->values.value(u"agree"_s).toBool(), false);
        QCOMPARE(spec->values.value(u"mode"_s).toString(), u"b"_s);
        QCOMPARE(spec->values.value(u"vol"_s).toDouble(), 10.0);
        QCOMPARE(spec->values.value(u"rowToggle"_s).toBool(), true);
        QCOMPARE(spec->values.value(u"items"_s).toString(), u"i2"_s);
    }

    void rejectsUnsafeImagesUrlsAndResourceAbuse()
    {
        QTemporaryDir outside;
        QTemporaryDir pluginDir;
        QTemporaryDir dataDir;
        QVERIFY(outside.isValid() && pluginDir.isValid() && dataDir.isValid());
        MadeLinks links; // declared after QTemporaryDir so links are removed before recursive cleanup

        const QString outsidePng = outside.filePath(u"secret.png"_s);
        QVERIFY(writeTinyPng(outsidePng));
        const QString svgFile = pluginDir.filePath(u"evil.svg"_s);
        {
            QFile f(svgFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("<svg></svg>");
        }
        const QString junctionPath = pluginDir.filePath(u"escape"_s);
        links << junctionPath;
        QVERIFY(makeJunction(junctionPath, outside.path()));

        const Context ctx {pluginDir.path(), dataDir.path()};
        QString err;
        // Remote URL refused.
        QVERIFY(resolveSafeImage(u"https://example.com/a.png"_s, ctx, &err).isEmpty());
        // Path traversal refused.
        QVERIFY(resolveSafeImage(u"../secret.png"_s, ctx, &err).isEmpty());
        // Absolute path outside pluginDir/dataDir refused.
        QVERIFY(resolveSafeImage(outsidePng, ctx, &err).isEmpty());
        // Directory junction escaping pluginDir refused.
        QVERIFY(resolveSafeImage(u"escape/secret.png"_s, ctx, &err).isEmpty());
        // SVG refused.
        QVERIFY(resolveSafeImage(u"evil.svg"_s, ctx, &err).isEmpty());
        // Non-image data URI refused.
        QVERIFY(resolveSafeImage(u"data:image/svg+xml;base64,PHN2Zz4="_s, ctx, &err).isEmpty());
        // Valid base64 PNG accepted.
        QVERIFY(!resolveSafeImage(u"data:image/png;base64,iVBORw0KGgo="_s, ctx, &err).isEmpty());

        // Unsafe openUrl schemes refused.
        QVERIFY(!isSafeExternalUrl(u"file:///C:/Windows/notepad.exe"_s));
        QVERIFY(!isSafeExternalUrl(u"javascript:alert(1)"_s));
        QVERIFY(!isSafeExternalUrl(u"cmd:/c calc"_s));
        QVERIFY(isSafeExternalUrl(u"https://github.com/LingCore/WinShun"_s));
        QVERIFY(isSafeExternalUrl(u"mailto:test@example.com"_s));

        // Excess nesting depth rejected.
        QJsonObject deep {{u"type"_s, u"text"_s}, {u"text"_s, u"leaf"_s}};
        for (int i = 0; i < kMaxTreeDepth + 2; ++i)
            deep = QJsonObject {{u"type"_s, u"column"_s}, {u"children"_s, QJsonArray {deep}}};
        QVERIFY(!parseOpen({{u"title"_s, u"Deep"_s}, {u"body"_s, deep}}, ctx, &err).has_value());
        QVERIFY(err.contains(u"嵌套层级"_s));

        // Excess single-container item count rejected.
        QJsonArray many;
        for (int i = 0; i <= kMaxNodes; ++i)
            many.append(QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"x"_s}});
        QVERIFY(!parseOpen({{u"title"_s, u"Many"_s}, {u"body"_s, many}}, ctx, &err).has_value());
        QVERIFY(err.contains(u"最多"_s));

        // Excess total node count across nested containers rejected.
        QJsonArray nestedMany;
        for (int g = 0; g < 6; ++g) {
            QJsonArray kids;
            for (int i = 0; i < 100; ++i)
                kids.append(QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"x"_s}});
            nestedMany.append(QJsonObject {{u"type"_s, u"column"_s}, {u"children"_s, kids}});
        }
        QVERIFY(!parseOpen({{u"title"_s, u"NestedMany"_s}, {u"body"_s, nestedMany}}, ctx, &err).has_value());
        QVERIFY(err.contains(u"上限"_s));

        // Unknown widget type rejected clearly.
        QVERIFY(!parseOpen({{u"title"_s, u"Bad"_s}, {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"webview"_s}}}}}, ctx, &err).has_value());
        QVERIFY(err.contains(u"webview"_s));
    }

    void patchAndValuesUpdateInPlace()
    {
        const Context ctx;
        QString err;
        auto spec = parseOpen({
            {u"title"_s, u"Demo"_s},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"q"_s}, {u"value"_s, u"hello"_s}},
                QJsonObject {{u"type"_s, u"text"_s}, {u"id"_s, u"out"_s}, {u"text"_s, u"old"_s}},
                QJsonObject {{u"type"_s, u"progress"_s}, {u"id"_s, u"p"_s}, {u"text"_s, u"0%"_s}, {u"value"_s, 0.0}},
            }},
        }, ctx, &err);
        QVERIFY(spec.has_value());

        const auto upd = parseUpdate({
            {u"title"_s, u"Updated"_s},
            {u"patch"_s, QJsonObject {
                {u"out"_s, QJsonObject {{u"text"_s, u"new"_s}, {u"tone"_s, u"ok"_s}}},
                {u"p"_s, QJsonObject {{u"text"_s, u"80%"_s}, {u"value"_s, 0.8}}},
            }},
            {u"values"_s, QJsonObject {{u"q"_s, u"world"_s}}},
            {u"notice"_s, QJsonObject {{u"text"_s, u"完成"_s}, {u"tone"_s, u"ok"_s}}},
        }, ctx, &err);
        QVERIFY(upd.has_value());

        bool structureChanged = false;
        QVERIFY(applyUpdate(*spec, *upd, ctx, &structureChanged, &err));
        QVERIFY(structureChanged);
        QCOMPARE(spec->title, u"Updated"_s);
        QCOMPARE(spec->values.value(u"q"_s).toString(), u"world"_s);
        QCOMPARE(spec->body.at(1).toObject().value(u"text"_s).toString(), u"new"_s);
        QCOMPARE(spec->body.at(2).toObject().value(u"value"_s).toDouble(), 0.8);
    }

    void windowChromeOptionsAndCollapseTransitions()
    {
        const Context ctx;
        QString err;
        auto spec = parseOpen({
            {u"title"_s, u"Pinned note"_s},
            {u"collapsible"_s, true},
            {u"collapsed"_s, true},
            {u"collapsedHeight"_s, 52},
            {u"closeButton"_s, false},
            {u"closeOnCtrlD"_s, true},
            {u"toggleTopmostOnCtrlT"_s, true},
            {u"titleBarActions"_s, QJsonArray {QJsonObject {{u"id"_s, u"fold"_s}, {u"icon"_s, u"ph:arrows-in-line-vertical"_s}}}},
            {u"shortcuts"_s, QJsonArray {QJsonObject {{u"id"_s, u"save"_s}, {u"sequence"_s, u"Ctrl+S"_s}}}},
            {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"title"_s}, {u"value"_s, u"kept"_s}}}},
        }, ctx, &err);
        QVERIFY2(spec.has_value(), qUtf8Printable(err));
        QVERIFY(spec->collapsible);
        QVERIFY(spec->collapsed);
        QCOMPARE(spec->collapsedHeight, 52);
        QVERIFY(spec->closeOnCtrlD);
        QVERIFY(spec->toggleTopmostOnCtrlT);
        QCOMPARE(spec->titleBarActions.size(), 1);
        QCOMPARE(spec->shortcuts.size(), 1);

        QList<QJsonObject> delivered;
        PluginUiController::Hooks hooks;
        hooks.emitEvent = [&](const QJsonObject& event) { delivered.append(event); };
        PluginUiController controller(u"me.test"_s, u"Test"_s, false, {}, *spec, std::move(hooks));
        controller.shortcutEvent(u"unregistered"_s);
        QCOMPARE(delivered.size(), 0);
        controller.shortcutEvent(u"save"_s);
        QCOMPARE(delivered.size(), 1);
        QCOMPARE(delivered.constFirst().value(u"id"_s).toString(), u"save"_s);

        const auto ordinaryUpdate = parseUpdate({
            {u"title"_s, u"Renamed"_s},
            {u"values"_s, QJsonObject {{u"title"_s, u"edited"_s}}},
        }, ctx, &err);
        QVERIFY(ordinaryUpdate.has_value());
        QVERIFY(applyUpdate(*spec, *ordinaryUpdate, ctx, nullptr, &err));
        QVERIFY(spec->collapsed);

        const auto expand = parseUpdate({{u"collapsed"_s, false}}, ctx, &err);
        QVERIFY(expand.has_value());
        QVERIFY(applyUpdate(*spec, *expand, ctx, nullptr, &err));
        QVERIFY(!spec->collapsed);
        QCOMPARE(spec->values.value(u"title"_s).toString(), u"edited"_s);

        QVERIFY(!parseOpen({
            {u"title"_s, u"Bad shortcuts"_s},
            {u"shortcuts"_s, QJsonArray {
                QJsonObject {{u"id"_s, u"one"_s}, {u"sequence"_s, u"Ctrl+S"_s}},
                QJsonObject {{u"id"_s, u"two"_s}, {u"sequence"_s, u"Ctrl+S"_s}},
            }},
            {u"body"_s, QJsonArray {}},
        }, ctx, &err).has_value());
    }

    void localizedPluginLabels()
    {
        const ws::plugin::Text name {u"便签"_s, u"Notes"_s};
        QCOMPARE(name.pick(u"ru"_s), u"Notes"_s);
        QCOMPARE(name.pick(u"zh"_s), u"便签"_s);
        QCOMPARE(name.pick(u"en"_s), u"Notes"_s);
    }

    void editedTextNotifiesOnceOnCommit()
    {
        const auto spec = parseOpen({{u"title"_s, u"Note"_s}, {u"body"_s, QJsonArray {
            QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"name"_s}}}}}, {}, nullptr);
        QVERIFY(spec);
        QList<QJsonObject> events;
        PluginUiController::Hooks hooks;
        hooks.emitEvent = [&](const QJsonObject& event) { events.append(event); };
        PluginUiController ctrl(u"me.test"_s, u"Test"_s, false, {}, *spec, std::move(hooks));
        ctrl.setValue(u"name"_s, u"new"_s, false);
        QCOMPARE(ctrl.valueOf(u"name"_s).toString(), u"new"_s);
        QVERIFY(events.isEmpty());
        ctrl.setValue(u"name"_s, u"new"_s);
        ctrl.setValue(u"name"_s, u"new"_s);
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.first().value(u"type"_s).toString(), u"change"_s);
    }

    void rejectAmbiguousWindowCommands()
    {
        const QJsonObject action {{u"id"_s, u"fold"_s}, {u"text"_s, u"Fold"_s}};
        QJsonObject args {{u"title"_s, u"Test"_s}, {u"body"_s, QJsonArray {}}};
        QString err;
        args.insert(u"titleBarActions"_s, QJsonArray {action, action});
        QVERIFY(!parseOpen(args, {}, &err));
        args.remove(u"titleBarActions"_s);
        args.insert(u"closeOnCtrlD"_s, true);
        args.insert(u"toggleTopmostOnCtrlT"_s, true);
        for (const QString& seq : {u"ctrl+s"_s, u"Alt+F4"_s, u"Ctrl+D"_s, u"Ctrl+T"_s, u"Esc"_s,
                 u"Tab"_s, u"x"_s, u"Invalid Key"_s, u"Ctrl+K, Ctrl+S"_s}) {
            args.insert(u"shortcuts"_s, QJsonArray {
                QJsonObject {{u"id"_s, u"save"_s}, {u"sequence"_s, u"Ctrl+S"_s}},
                QJsonObject {{u"id"_s, u"other"_s}, {u"sequence"_s, seq}}});
            QVERIFY2(!parseOpen(args, {}, &err), qUtf8Printable(seq));
        }
    }

    void textareaTabMovesFocusWithoutEditingTab()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        opts.offscreen = true;
        QList<QJsonObject> events;
        opts.sendEvent = [&](const QString&, const QJsonObject& event) { events.append(event); };
        PluginUiManager manager(std::move(opts));
        QString error;
        QVERIFY2(!manager.openWindow(u"me.tabs"_s, {}, QJsonObject {
            {u"title"_s, u"Tab order"_s},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"before"_s}},
                QJsonObject {{u"type"_s, u"textarea"_s}, {u"id"_s, u"editor"_s}, {u"mono"_s, true}, {u"tabMovesFocus"_s, true}},
                QJsonObject {{u"type"_s, u"checkbox"_s}, {u"id"_s, u"skip"_s}, {u"tabFocus"_s, false}},
                QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"after"_s}, {u"text"_s, u"Next"_s}},
            }},
        }, &error).isEmpty(), qUtf8Printable(error));
        QQuickWindow* window = manager.windowFor(u"me.tabs"_s);
        QVERIFY(window);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QQuickItem* editor = findVisual(window->contentItem(), u"pluginUiTextarea_editor"_s);
        QQuickItem* next = findVisual(window->contentItem(), u"pluginUiButton_after"_s);
        QVERIFY(editor);
        QVERIFY(next);
        auto* before = findVisual(window->contentItem(), u"pluginUiInput_before"_s);
        QVERIFY(before);
        QVERIFY(QMetaObject::invokeMethod(before, "takeFocus"));
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(window->activeFocusItem(), editor);
        QTest::keyClick(window, Qt::Key_A);
        QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QVERIFY(QCoreApplication::sendEvent(window, &tab));
        QCOMPARE(window->activeFocusItem(), next);
        auto* ring = next->property("focusRing").value<QQuickItem*>();
        QVERIFY(ring && ring->isVisible());
        QVERIFY(next->boundingRect().contains(ring->mapRectToItem(next, ring->boundingRect())));
        editor->forceActiveFocus();
        QKeyEvent backtab(QEvent::KeyPress, Qt::Key_Backtab, Qt::ShiftModifier);
        QCoreApplication::sendEvent(window, &backtab);
        QVERIFY(before->property("inputFocused").toBool());
        QCOMPARE(editor->property("text").toString(), u"a"_s);
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.first().value(u"type"_s).toString(), u"change"_s);
        QCOMPARE(events.first().value(u"value"_s).toString(), u"a"_s);
        manager.closeAll();
    }

    void backgroundWindowCannotPinItself()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return &engine; };
        opts.offscreen = true;
        opts.mayActivateForeground = [](const QString&) { return false; };
        PluginUiManager manager(std::move(opts));
        const QString plugin = u"me.background"_s;
        QString error;
        QVERIFY(!manager.openWindow(plugin, {}, {{u"title"_s, u"Test"_s}, {u"alwaysOnTop"_s, true},
            {u"body"_s, QJsonArray {}}}, &error).isEmpty());
        QVERIFY(!manager.controllerFor(plugin)->alwaysOnTop());
        QVERIFY(!manager.updateWindow(plugin, {}, {{u"alwaysOnTop"_s, true}}, &error).isEmpty());
        QVERIFY(!manager.controllerFor(plugin)->alwaysOnTop());
    }

    void windowAlwaysIdentifiesPluginAndHasRoomForControls()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return &engine; };
        opts.offscreen = true;
        opts.pluginDisplayName = [](const QString&) { return QString(100, u'名'); };
        PluginUiManager manager(std::move(opts));
        const QString plugin = u"me.badge"_s;
        QJsonArray actions;
        for (int i = 0; i < kMaxTitleBarActions; ++i)
            actions.append(QJsonObject {{u"id"_s, u"a%1"_s.arg(i)}, {u"text"_s, QString(80, u'文')}});
        QJsonObject spec {
            {u"title"_s, QString(100, u'长')}, {u"width"_s, 320},
            {u"showSourceBadge"_s, false}, {u"closeButton"_s, false},
            {u"titleBarActions"_s, actions}, {u"collapsible"_s, true}, {u"body"_s, QJsonArray {}},
        };
        QString error;
        QVERIFY2(!manager.openWindow(plugin, {}, spec, &error).isEmpty(), qUtf8Printable(error));
        auto* window = manager.windowFor(plugin);
        QVERIFY(window);
        auto* badge = findVisual(window->contentItem(), u"pluginUiSourceTag"_s);
        auto* first = findVisual(window->contentItem(), u"pluginUiChromeAction_a0"_s);
        auto* last = findVisual(window->contentItem(), u"pluginUiChromeAction_a3"_s);
        QVERIFY(badge && first && last);
        for (bool collapsed : {false, true}) {
            QVERIFY(!manager.updateWindow(plugin, {}, {{u"collapsed"_s, collapsed}}, &error).isEmpty());
            QCoreApplication::processEvents();
            (void)window->grabWindow(); // polish the rows before comparing actual positions
            QVERIFY(badge->isVisible() && badge->width() > 40);
            const auto bounds = [](QQuickItem* it) { return it->mapRectToScene(it->boundingRect()); };
            QVERIFY(bounds(badge).left() > 48);
            QVERIFY(bounds(badge).right() <= bounds(first).left());
            QVERIFY(bounds(last).right() <= window->width() - (collapsed ? 92 : 138));
        }
        spec.remove(u"titleBarActions"_s);
        spec.insert(u"width"_s, 620);
        spec.insert(u"height"_s, 460);
        QVERIFY2(!manager.openWindow(plugin, {}, spec, &error).isEmpty(), qUtf8Printable(error));
        QCOMPARE(window->size(), QSize(620, 460));
    }

    void initiallyCollapsedWindowKeepsEditorAndChrome()
    {
        QQmlApplicationEngine engine;
        QList<QJsonObject> events;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return &engine; };
        opts.offscreen = true;
        opts.sendEvent = [&](const QString&, const QJsonObject& event) { events.append(event); };
        PluginUiManager manager(std::move(opts));
        const QString plugin = u"me.chrome"_s;
        const QJsonObject spec {
            {u"title"_s, u"Foldable"_s}, {u"width"_s, 400}, {u"height"_s, 340},
            {u"collapsible"_s, true}, {u"collapsed"_s, true}, {u"closeButton"_s, false},
            {u"closeOnCtrlD"_s, true}, {u"toggleTopmostOnCtrlT"_s, true},
            {u"titleBarDoubleClickAction"_s, u"fold"_s}, {u"closeOnTitleBarMiddleClick"_s, true},
            {u"shortcuts"_s, QJsonArray {QJsonObject {{u"id"_s, u"save"_s}, {u"sequence"_s, u"Ctrl+S"_s}}}},
            {u"titleBarActions"_s, QJsonArray {QJsonObject {{u"id"_s, u"fold"_s}, {u"text"_s, u"Fold"_s}}}},
            {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"editor"_s}, {u"value"_s, u"draft"_s}}}},
        };
        QString error;
        QVERIFY2(!manager.openWindow(plugin, {}, spec, &error).isEmpty(), qUtf8Printable(error));
        auto* window = manager.windowFor(plugin);
        auto* controller = manager.controllerFor(plugin);
        QVERIFY(window && controller);
        QCOMPARE(window->size(), QSize(400, 48));
        auto* bar = findVisual(window->contentItem(), u"pluginUiTitleBar"_s);
        auto* editor = findVisual(window->contentItem(), u"pluginUiInput_editor"_s);
        auto* fold = findVisual(window->contentItem(), u"pluginUiChromeAction_fold"_s);
        QVERIFY(bar && editor && fold);
        auto* close = findVisual(bar, u"titleBarClose"_s);
        QVERIFY(close && close->isVisible());
        QVERIFY(!editor->isVisible());
        QVERIFY(!editor->isEnabled()); // hidden editors must not receive keystrokes
        QVERIFY(QMetaObject::invokeMethod(fold, "clicked"));
        QCOMPARE(events.last().value(u"type"_s).toString(), u"chromeAction"_s);
        QCOMPARE(events.last().value(u"values"_s).toObject().value(u"editor"_s).toString(), u"draft"_s);
        QVERIFY(!manager.updateWindow(plugin, {}, {{u"collapsed"_s, false}}, &error).isEmpty());
        QCOMPARE(window->size(), QSize(400, 340));
        QCOMPARE(findVisual(window->contentItem(), u"pluginUiInput_editor"_s), editor);
        window->show();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QCOMPARE(events.last().value(u"type"_s).toString(), u"shortcut"_s);
        QCOMPARE(events.last().value(u"id"_s).toString(), u"save"_s);
        QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
        QVERIFY(controller->alwaysOnTop());
        const HWND active = reinterpret_cast<HWND>(window->winId());
        QVERIFY(::GetWindowLongPtrW(active, GWL_EXSTYLE) & WS_EX_TOPMOST);
        auto* unpin = findVisual(window->contentItem(), u"pluginUiUnpin"_s);
        QVERIFY(unpin && unpin->isVisible());
        QVERIFY(QMetaObject::invokeMethod(unpin, "clicked"));
        QVERIFY(!controller->alwaysOnTop());
        QVERIFY(!(::GetWindowLongPtrW(active, GWL_EXSTYLE) & WS_EX_TOPMOST));
        QVERIFY(!manager.updateWindow(plugin, {}, {{u"alwaysOnTop"_s, true}}, &error).isEmpty());
        QVERIFY(!manager.updateWindow(plugin, {}, {{u"alwaysOnTop"_s, false}}, &error).isEmpty());
        QVERIFY(!controller->alwaysOnTop());
        QTest::keyClick(window, Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(manager.openWindowCount(plugin), 0);
        QCOMPARE(events.last().value(u"type"_s).toString(), u"close"_s);

        QVERIFY(!manager.openWindow(plugin, {}, spec, &error).isEmpty());
        window = manager.windowFor(plugin);
        QVERIFY(window);
        window->show();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        const HWND hwnd = reinterpret_cast<HWND>(window->winId());
        POINT caption {30, 24};
        QVERIFY(::ClientToScreen(hwnd, &caption));
        const LPARAM point = MAKELPARAM(caption.x, caption.y);
        QCOMPARE(::SendMessageW(hwnd, WM_NCHITTEST, 0, point), LRESULT(HTCAPTION));
        ::SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTCAPTION, point);
        QTRY_COMPARE(events.last().value(u"type"_s).toString(), u"chromeAction"_s);
        QCOMPARE(events.last().value(u"id"_s).toString(), u"fold"_s);
        QVERIFY(!manager.updateWindow(plugin, {}, {{u"collapsed"_s, false}}, &error).isEmpty());
        const qsizetype eventCount = events.size();
        ::SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTCAPTION, point);
        QTRY_COMPARE(events.size(), eventCount + 1);
        QCOMPARE(events.last().value(u"id"_s).toString(), u"fold"_s);
        QVERIFY(!window->windowStates().testFlag(Qt::WindowMaximized));
        ::SendMessageW(hwnd, WM_NCMBUTTONDOWN, HTCAPTION, point);
        ::SendMessageW(hwnd, WM_NCMBUTTONUP, HTCAPTION, point);
        QTRY_COMPARE(manager.openWindowCount(plugin), 0);
        QCOMPARE(events.last().value(u"type"_s).toString(), u"close"_s);

        QVERIFY(!manager.openWindow(plugin, {}, spec, &error).isEmpty());
        window = manager.windowFor(plugin);
        QVERIFY(window);
        window->show();
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(manager.openWindowCount(plugin), 0);
    }

    void managerLifecycleInteractionsAndLimits()
    {
        QQmlApplicationEngine engine;
        QList<QJsonObject> events;
        QString copied;
        QString openedUrl;
        int interactions = 0;

        PluginUiManager::Options opts;
        opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        opts.offscreen = true;
        opts.sendEvent = [&](const QString&, const QJsonObject& ev) { events.append(ev); };
        opts.onUserInteraction = [&](const QString&) { ++interactions; };
        opts.pluginDisplayName = [](const QString&) { return u"测试插件"_s; };
        opts.copyText = [&](const QString& t) { copied = t; };
        opts.openUrl = [&](const QString& u) { openedUrl = u; };
        opts.pickFile = [](QQuickWindow*, const QString&, const QStringList&) { return u"C:\\Picked\\demo.txt"_s; };
        opts.pickFolder = [](QQuickWindow*, const QString&) { return u"C:\\Picked"_s; };

        PluginUiManager manager(std::move(opts));
        QString err;
        const QJsonObject res = manager.openWindow(u"me.test"_s, {}, QJsonObject {
            {u"title"_s, u"工具窗"_s},
            {u"collapsible"_s, true},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"src"_s}, {u"value"_s, u"abc"_s}},
                QJsonObject {{u"type"_s, u"code"_s}, {u"id"_s, u"out"_s}, {u"text"_s, u"ABC"_s}},
                QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"go"_s}, {u"text"_s, u"执行"_s}},
                QJsonObject {{u"type"_s, u"button"_s}, {u"text"_s, u"复制输出"_s}, {u"copyFrom"_s, u"out"_s}},
                QJsonObject {{u"type"_s, u"button"_s}, {u"text"_s, u"打开链接"_s}, {u"openUrl"_s, u"https://example.com"_s}},
                QJsonObject {{u"type"_s, u"file"_s}, {u"id"_s, u"f"_s}},
                QJsonObject {{u"type"_s, u"folder"_s}, {u"id"_s, u"d"_s}},
                QJsonObject {{u"type"_s, u"list"_s}, {u"id"_s, u"lst"_s}, {u"items"_s, QJsonArray {
                    QJsonObject {{u"id"_s, u"row1"_s}, {u"title"_s, u"第一行"_s}, {u"data"_s, QJsonObject {{u"n"_s, 1}}}},
                }}},
            }},
        }, &err);
        QVERIFY2(!res.isEmpty(), qUtf8Printable(err));
        QVERIFY(manager.hasVisibleWindow(u"me.test"_s));
        QCOMPARE(manager.openWindowCount(u"me.test"_s), 1);

        QQuickWindow* win = manager.windowFor(u"me.test"_s, u"main"_s);
        PluginUiController* ctrl = manager.controllerFor(u"me.test"_s, u"main"_s);
        QVERIFY(win && ctrl);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

        // Verify native QML components actually instantiated inside the window.
        QVERIFY(findVisual(win->contentItem(), u"pluginUiButton_go"_s) != nullptr);
        QVERIFY(findVisual(win->contentItem(), u"pluginUiInput_src"_s) != nullptr);
        QVERIFY(findVisual(win->contentItem(), u"pluginUiList_lst"_s) != nullptr);
        win->resize(740, 570);
        const QSize originalSize = win->size();

        // Value update and button click deliver complete values snapshot.
        ctrl->setValue(u"src"_s, u"hello"_s, true, u"change"_s);
        ctrl->clickButton(u"go"_s, {}, {}, {}, false);
        QCOMPARE(events.size(), 2);
        QCOMPARE(events[0].value(u"type"_s).toString(), u"change"_s);
        QCOMPARE(events[0].value(u"value"_s).toString(), u"hello"_s);
        QCOMPARE(events[1].value(u"type"_s).toString(), u"click"_s);
        QCOMPARE(events[1].value(u"id"_s).toString(), u"go"_s);
        QCOMPARE(events[1].value(u"values"_s).toObject().value(u"src"_s).toString(), u"hello"_s);
        QVERIFY(interactions >= 2);

        // Patch updates node property in place without rebuilding tree.
        QSignalSpy treeSpy(ctrl, &PluginUiController::treeChanged);
        QSignalSpy patchSpy(ctrl, &PluginUiController::patchChanged);
        QVERIFY(!manager.updateWindow(u"me.test"_s, {}, QJsonObject {
            {u"patch"_s, QJsonObject {{u"out"_s, QJsonObject {{u"text"_s, u"HELLO"_s}}}}},
            {u"notice"_s, QJsonObject {{u"text"_s, u"已转换"_s}, {u"tone"_s, u"ok"_s}}},
        }, &err).isEmpty());
        QCOMPARE(treeSpy.count(), 0);
        QCOMPARE(patchSpy.count(), 1);
        QCOMPARE(ctrl->noticeText(), u"已转换"_s);
        QCOMPARE(win->size(), originalSize); // Content patches must not reset window size.

        // Local copyFrom reads the patched text!
        ctrl->clickButton({}, {}, u"out"_s, {}, false);
        QCOMPARE(copied, u"HELLO"_s);

        // Local openUrl uses host opener.
        ctrl->clickButton({}, {}, {}, u"https://example.com"_s, false);
        QCOMPARE(openedUrl, u"https://example.com"_s);

        // Native file/folder pickers feed back into values & emit change events.
        ctrl->pickFile(u"f"_s, u"选文件"_s, {u"txt"_s});
        ctrl->pickFolder(u"d"_s, u"选文件夹"_s);
        QCOMPARE(ctrl->valueOf(u"f"_s).toString(), u"C:\\Picked\\demo.txt"_s);
        QCOMPARE(ctrl->valueOf(u"d"_s).toString(), u"C:\\Picked"_s);

        // List selection event carries item data.
        ctrl->listEvent(u"lst"_s, u"activate"_s, u"row1"_s, QVariantMap {{u"n"_s, 1}});
        QCOMPARE(events.last().value(u"type"_s).toString(), u"activate"_s);
        QCOMPARE(events.last().value(u"item"_s).toObject().value(u"data"_s).toObject().value(u"n"_s).toInt(), 1);

        QVERIFY(!manager.updateWindow(u"me.test"_s, {}, QJsonObject {{u"collapsed"_s, true}}, &err).isEmpty());
        QCOMPARE(win->height(), kMinCollapsedWindowHeight);
        QCOMPARE(win->maximumHeight(), kMinCollapsedWindowHeight);
        QVERIFY(!manager.updateWindow(u"me.test"_s, {}, QJsonObject {
            {u"collapsed"_s, false},
            {u"values"_s, QJsonObject {{u"src"_s, u"restored"_s}}},
        }, &err).isEmpty());
        QCOMPARE(win->size(), originalSize);
        QCOMPARE(ctrl->valueOf(u"src"_s).toString(), u"restored"_s);

        // Replacing a collapsed window with a non-collapsible spec restores its
        // prior expanded size, rather than leaving the new content clipped.
        QVERIFY(!manager.updateWindow(u"me.test"_s, {}, QJsonObject {{u"collapsed"_s, true}}, &err).isEmpty());
        QVERIFY(!manager.openWindow(u"me.test"_s, {}, QJsonObject {
            {u"title"_s, u"Replaced"_s},
            {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"Expanded"_s}}}},
        }, &err).isEmpty());
        QCOMPARE(win->size(), originalSize);

        // Enforce per-plugin window limit (kMaxWindowsPerPlugin = 4).
        for (int i = 2; i <= kMaxWindowsPerPlugin; ++i) {
            QVERIFY(!manager.openWindow(u"me.test"_s, {}, QJsonObject {
                {u"id"_s, u"w%1"_s.arg(i)},
                {u"title"_s, u"W%1"_s.arg(i)},
                {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"ok"_s}}}},
            }, &err).isEmpty());
        }
        QVERIFY(manager.openWindow(u"me.test"_s, {}, QJsonObject {
            {u"id"_s, u"w-over"_s},
            {u"title"_s, u"TooMany"_s},
            {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"no"_s}}}},
        }, &err).isEmpty());
        QVERIFY(err.contains(u"最多"_s));

        // Closing all windows for the plugin cleans everything up.
        manager.closePluginWindows(u"me.test"_s);
        QCOMPARE(manager.openWindowCount(u"me.test"_s), 0);
        QVERIFY(!manager.hasVisibleWindow(u"me.test"_s));
    }

    // App::startRuntime makes this manager before createWindow makes the QML
    // engine, so the engine has to be asked for at each open: taken once in the
    // constructor it was null for the whole run and every ui_open failed with
    // "Host UI engine is not available" (hostUi windows never opened, 0.64.0).
    void engineMayArriveAfterTheManagerIsMade()
    {
        std::unique_ptr<QQmlEngine> engine; // made later, as App does
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return engine.get(); };
        opts.offscreen = true;
        opts.pluginDisplayName = [](const QString&) { return u"晚开的窗"_s; };
        PluginUiManager manager(std::move(opts));

        const QJsonObject spec {
            {u"title"_s, u"晚开的窗"_s},
            {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"ok"_s}}}},
        };
        QString err;
        // No engine yet: refused, and it says why.
        QVERIFY(manager.openWindow(u"me.late"_s, {}, spec, &err).isEmpty());
        QCOMPARE(err, u"Host UI engine is not available"_s);

        engine = std::make_unique<QQmlApplicationEngine>();
        QVERIFY2(!manager.openWindow(u"me.late"_s, {}, spec, &err).isEmpty(), qUtf8Printable(err));
        QVERIFY(manager.hasVisibleWindow(u"me.late"_s));
        // The windows go while the engine they were made by is still there.
        manager.closeAll();
        QCOMPARE(manager.openWindowCount(), 0);
    }

    // GitHub #640: Tab goes from one control to the next in the order the
    // plugin wrote them, a textarea included; Shift+Tab goes back.
    void tabGoesThroughTheControlsInTheOrderWritten()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        opts.offscreen = true;
        opts.sendEvent = [](const QString&, const QJsonObject&) {};
        opts.pluginDisplayName = [](const QString&) { return u"表单"_s; };
        PluginUiManager manager(std::move(opts));

        const auto control = [](const QString& type, const QString& id) {
            return QJsonObject {{u"type"_s, type}, {u"id"_s, id}};
        };
        QJsonObject code = control(u"textarea"_s, u"code"_s);
        code.insert(u"mono"_s, true);
        QJsonObject kind = control(u"choice"_s, u"kind"_s);
        kind.insert(u"options"_s, QJsonArray {u"a"_s, u"b"_s});
        QString err;
        QVERIFY2(!manager.openWindow(u"me.tab"_s, {}, QJsonObject {
            {u"title"_s, u"表单"_s},
            {u"height"_s, 360}, // not all of it in view: what Tab reaches is scrolled to
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"card"_s}, {u"children"_s, QJsonArray {
                    control(u"input"_s, u"title"_s), control(u"textarea"_s, u"note"_s)}}},
                control(u"checkbox"_s, u"done"_s),
                control(u"file"_s, u"attach"_s),
                control(u"input"_s, u"owner"_s),
                code,
                control(u"input"_s, u"last"_s),
                kind,
                control(u"toggle"_s, u"on"_s),
            }},
            {u"focus"_s, u"title"_s},
        }, &err).isEmpty(), qUtf8Printable(err));
        QQuickWindow* win = manager.windowFor(u"me.tab"_s, u"main"_s);
        PluginUiController* ctrl = manager.controllerFor(u"me.tab"_s, u"main"_s);
        QVERIFY(win && ctrl);
        win->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(win));

        // The control with the keyboard: the nearest item the node named.
        const auto focused = [win] {
            for (QQuickItem* at = win->activeFocusItem(); at; at = at->parentItem())
                if (at->objectName().startsWith(u"pluginUi") && !at->objectName().startsWith(u"pluginUiNode_"))
                    return at->objectName();
            return QString();
        };
        const auto tab = [win] { QTest::keyClick(win, Qt::Key_Tab); };
        const auto back = [win] { QTest::keyClick(win, Qt::Key_Backtab, Qt::ShiftModifier); };
        const auto inView = [win](const QString& name) {
            QQuickItem* item = findVisual(win->contentItem(), name);
            if (!item)
                return false;
            const QRectF at = item->mapRectToScene(item->boundingRect());
            return at.top() >= 0 && at.bottom() <= win->height();
        };

        QTRY_COMPARE(focused(), u"pluginUiInput_title"_s);
        QVERIFY(!inView(u"pluginUiToggle_on"_s)); // so the checks below say something
        tab();
        QCOMPARE(focused(), u"pluginUiTextarea_note"_s);
        tab();
        QCOMPARE(focused(), u"pluginUiCheckbox_done"_s);
        QCOMPARE(ctrl->valueOf(u"note"_s).toString(), QString()); // no tab character typed
        tab();
        QCOMPARE(focused(), u"pluginUiFile_attach"_s);
        tab(); // its 选择… button
        tab();
        QCOMPARE(focused(), u"pluginUiInput_owner"_s);
        QTRY_VERIFY(inView(u"pluginUiInput_owner"_s));
        tab();
        QCOMPARE(focused(), u"pluginUiTextarea_code"_s);
        // A mono textarea is for code: Tab is typed there, Ctrl+Tab goes on.
        tab();
        QCOMPARE(focused(), u"pluginUiTextarea_code"_s);
        QCOMPARE(ctrl->valueOf(u"code"_s).toString(), u"\t"_s);
        QTest::keyClick(win, Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(focused(), u"pluginUiInput_last"_s);
        QTRY_VERIFY(inView(u"pluginUiInput_last"_s));
        tab();
        QCOMPARE(focused(), u"pluginUiChoice_kind"_s);
        tab();
        QCOMPARE(focused(), u"pluginUiToggle_on"_s);
        QTRY_VERIFY(inView(u"pluginUiToggle_on"_s));
        back();
        back();
        QCOMPARE(focused(), u"pluginUiInput_last"_s);

        back();
        QCOMPARE(focused(), u"pluginUiTextarea_code"_s);
        back();
        QCOMPARE(focused(), u"pluginUiInput_owner"_s);
        back(); // 选择…
        back();
        back();
        QCOMPARE(focused(), u"pluginUiCheckbox_done"_s);
        back();
        QCOMPARE(focused(), u"pluginUiTextarea_note"_s);
        back();
        QCOMPARE(focused(), u"pluginUiInput_title"_s);
        QTRY_VERIFY(inView(u"pluginUiInput_title"_s));
        manager.closeAll();
    }

    void endToEndPythonPluginDrivesHostUi()
    {
        const QString python = QStandardPaths::findExecutable(u"python"_s);
        if (python.isEmpty())
            QSKIP("python executable not found on PATH");

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString pluginsDir = root.filePath(u"plugins"_s);
        const QString pluginFolder = QDir(pluginsDir).filePath(u"me.hostuidemo"_s);
        QVERIFY(QDir().mkpath(pluginFolder));

        // Copy real winshun.py SDK next to main.py.
        QVERIFY(QFile::copy(QString::fromUtf8(WINSHUN_PY_SDK_FILE), QDir(pluginFolder).filePath(u"winshun.py"_s)));

        {
            QFile manifest(QDir(pluginFolder).filePath(u"plugin.json"_s));
            QVERIFY(manifest.open(QIODevice::WriteOnly));
            manifest.write(QJsonDocument(QJsonObject {
                {u"manifest"_s, 1},
                {u"id"_s, u"me.hostuidemo"_s},
                {u"name"_s, u"Host UI Demo"_s},
                {u"version"_s, u"1.0.0"_s},
                {u"runtime"_s, QJsonObject {{u"mode"_s, u"resident"_s}, {u"program"_s, u"python"_s}, {u"script"_s, u"main.py"_s}}},
                {u"permissions"_s, QJsonArray {u"ui"_s}},
                {u"settingsWindow"_s, true},
                {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"open"_s}, {u"keyword"_s, u"uidemo"_s}, {u"title"_s, u"Open UI"_s}}}},
            }).toJson());
        }
        {
            QFile script(QDir(pluginFolder).filePath(u"main.py"_s));
            QVERIFY(script.open(QIODevice::WriteOnly));
            script.write(
                "import winshun\n"
                "def open_win(plugin, text=''):\n"
                "    assert plugin.capabilities.get('hostUi') is True\n"
                "    plugin.open_ui('Host UI Demo', [\n"
                "        {'type': 'input', 'id': 'inp', 'value': text},\n"
                "        {'type': 'text', 'id': 'out', 'text': text.upper()},\n"
                "        {'type': 'button', 'id': 'btn', 'text': 'Transform'},\n"
                "    ], collapsible=True, titleBarActions=[{'id': 'fold', 'text': 'Fold'}])\n"
                "def on_query(q, plugin):\n"
                "    return [winshun.item('open', 'Open UI', data=q.text)]\n"
                "def on_action(a, plugin):\n"
                "    open_win(plugin, a.text)\n"
                "    return [winshun.hide()]\n"
                "def on_ui_event(ev, plugin):\n"
                "    if ev.get('type') == 'chromeAction' and ev.get('id') == 'fold':\n"
                "        plugin.update_ui(collapsed=True)\n"
                "    if ev.get('type') == 'click' and ev.get('id') == 'btn':\n"
                "        val = str((ev.get('values') or {}).get('inp', ''))\n"
                "        plugin.ui_patch({'out': {'text': 'DONE:' + val.upper()}})\n"
                "winshun.serve(on_query, on_action=on_action, on_show_settings=lambda p: open_win(p, 'from-settings'), on_ui_event=on_ui_event, name='me.hostuidemo')\n");
        }

        QQmlApplicationEngine engine;
        Host::Options hostOpts;
        hostOpts.userPluginDir = pluginsDir;
        hostOpts.dataRoot = pluginsDir;
        hostOpts.runnerExe = QString::fromUtf8(WINSHUN_PLUGIN_HOST);
        hostOpts.version = u"0.60.0"_s;

        Host host(hostOpts);
        PluginUiManager::Options uiOpts;
        uiOpts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        uiOpts.offscreen = true;
        uiOpts.sendEvent = [&](const QString& id, const QJsonObject& ev) { host.notify(id, u"ui/event"_s, ev); };
        uiOpts.onUserInteraction = [&](const QString& id) { host.noteUserTrigger(id); };
        uiOpts.pluginDisplayName = [](const QString&) { return u"Host UI Demo"_s; };
        PluginUiManager manager(std::move(uiOpts));

        host.setHasHostWindow([&](const QString& id) { return manager.hasVisibleWindow(id); });
        QObject::connect(&host, &Host::processExited, &manager, [&](const QString& id) { manager.closePluginWindows(id); });

        std::vector<Host::AppTool> tools;
        tools.push_back({u"ui_open"_s, Permission::Ui,
            [&](const QString& pluginId, const QString& dataDir, const QJsonObject& args, std::function<void(mcp::ToolResult)> done) {
                QString error;
                const QJsonObject out = manager.openWindow(pluginId, dataDir, args, &error);
                if (!error.isEmpty()) {
                    mcp::ToolResult r;
                    r.isError = true;
                    r.errorText = error;
                    done(r);
                } else {
                    done({out});
                }
            }});
        tools.push_back({u"ui_update"_s, Permission::Ui,
            [&](const QString& pluginId, const QString& dataDir, const QJsonObject& args, std::function<void(mcp::ToolResult)> done) {
                QString error;
                const QJsonObject out = manager.updateWindow(pluginId, dataDir, args, &error);
                if (!error.isEmpty()) {
                    mcp::ToolResult r;
                    r.isError = true;
                    r.errorText = error;
                    done(r);
                } else {
                    done({out});
                }
            }});
        tools.push_back({u"ui_close"_s, Permission::Ui,
            [&](const QString& pluginId, const QString&, const QJsonObject& args, std::function<void(mcp::ToolResult)> done) {
                QString error;
                const QJsonObject out = manager.closeWindow(pluginId, args, &error);
                done({out});
            }});
        host.setAppTools(std::move(tools));

        host.catalog().scan();
        host.catalog().setConfirmed({{u"me.hostuidemo"_s, {u"ui"_s}}});
        host.setEnabled(u"me.hostuidemo"_s, true);

        // Trigger settingsWindow -> Python plugin opens host UI window!
        bool settingsOk = false;
        host.requestSettings(u"me.hostuidemo"_s, [&](bool ok, const QString&) { settingsOk = ok; });
        QTRY_VERIFY_WITH_TIMEOUT(settingsOk, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(manager.hasVisibleWindow(u"me.hostuidemo"_s), 10000);

        // While the host UI window is open, the plugin is NOT quiet (protects from background update / idle exit).
        QVERIFY(!host.quiet(u"me.hostuidemo"_s));

        PluginUiController* ctrl = manager.controllerFor(u"me.hostuidemo"_s, u"main"_s);
        QVERIFY(ctrl != nullptr);
        QCOMPARE(ctrl->valueOf(u"inp"_s).toString(), u"from-settings"_s);

        // Simulate user editing input and clicking button -> Python patches `out`.
        ctrl->setValue(u"inp"_s, u"winshun"_s, false);
        ctrl->clickButton(u"btn"_s, {}, {}, {}, false);

        const auto outText = [&]() -> QString {
            for (const QVariant& item : ctrl->body()) {
                const QVariantMap map = item.toMap();
                if (map.value(u"id"_s).toString() == u"out"_s)
                    return ctrl->nodeProp(map, u"text"_s).toString();
            }
            return {};
        };
        QTRY_COMPARE_WITH_TIMEOUT(outText(), u"DONE:WINSHUN"_s, 10000);

        QQuickWindow* window = manager.windowFor(u"me.hostuidemo"_s);
        QVERIFY(window);
        auto* fold = findVisual(window->contentItem(), u"pluginUiChromeAction_fold"_s);
        QVERIFY(fold && QMetaObject::invokeMethod(fold, "clicked"));
        QTRY_COMPARE_WITH_TIMEOUT(window->height(), kMinCollapsedWindowHeight, 10000);
        QCOMPARE(ctrl->valueOf(u"inp"_s).toString(), u"winshun"_s);

        // Stopping the plugin automatically cleans up its host UI window.
        host.stop(u"me.hostuidemo"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!manager.hasVisibleWindow(u"me.hostuidemo"_s), 10000);
        host.shutdown(false);
    }
};

QTEST_MAIN(TestPluginUi)
#include "tst_pluginui.moc"
