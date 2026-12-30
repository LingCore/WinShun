#include "Host.h"
#include "Phosphor.h"
#include "PluginUiManager.h"
#include "PluginUiSpec.h"
#include "SavedWindowSize.h"
#include "SystemTheme.h"
#include "TestJunction.h"
#include "WindowFrame.h"
#include "platform/WindowEffects.h"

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
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QWheelEvent>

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

class FakeTipHost : public QObject {
    Q_OBJECT
public:
    QRectF area {0, 0, 1920, 1080};
    int prepared = 0;
    Q_INVOKABLE QRectF screenArea(QPointF) const { return area; }
    Q_INVOKABLE void prepareMenuWindow(QWindow* w)
    {
        if (w)
            w->setProperty("_q_showWithoutActivating", true);
        ++prepared;
    }
};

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

    // Its new controls take the focus as they are made: whose it is has to be
    // known by then, or the box asked for last time took it (GitHub #812).
    void focusIsKnownBeforeTheNewControls()
    {
        const auto box = [](const QString& id) { return QJsonArray {QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, id}}}; };
        const auto spec = parseOpen({{u"title"_s, u"Note"_s}, {u"focus"_s, u"name"_s}, {u"body"_s, box(u"name"_s)}}, {}, nullptr);
        const auto update = parseUpdate({{u"focus"_s, u"key"_s}, {u"body"_s, box(u"key"_s)}}, {}, nullptr);
        QVERIFY(spec && update);
        PluginUiController ctrl(u"me.test"_s, u"Test"_s, false, {}, *spec, {});
        QCOMPARE(ctrl.focusTarget(), u"name"_s);
        QString told;
        connect(&ctrl, &PluginUiController::treeChanged, this, [&] { told = ctrl.focusTarget(); });
        QVERIFY(ctrl.applyUpdate(*update, {}, nullptr));
        QCOMPARE(told, u"key"_s);
        ctrl.replaceSpec(*spec);
        QCOMPARE(told, u"name"_s);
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
                QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"date"_s}, {u"text"_s, u"日期"_s},
                    {u"insertInto"_s, u"src"_s}, {u"insertText"_s, u"{日期}"_s}},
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

        auto* input = findVisual(win->contentItem(), u"pluginUiInput_src"_s);
        auto* date = findVisual(win->contentItem(), u"pluginUiButton_date"_s);
        QVERIFY(input && date);
        QVERIFY(QMetaObject::invokeMethod(input, "select", Q_ARG(int, 1), Q_ARG(int, 4)));
        QVERIFY(QMetaObject::invokeMethod(date, "clicked"));
        QCOMPARE(ctrl->valueOf(u"src"_s).toString(), u"h{日期}o"_s);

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

    // Drawn by the processor (a PC with less than 8 GB, or the setting) and
    // maximized, a window with an alpha channel keeps its old picture on the
    // screen, in its corner, as large as it was (win::keepAlpha).
    void maximizedIsDrawnByTheProcessorToo()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        opts.pluginDisplayName = [](const QString&) { return u"最大化"_s; };
        PluginUiManager manager(std::move(opts));
        QString err;
        QVERIFY2(!manager.openWindow(u"me.max"_s, {}, {
            {u"title"_s, u"最大化"_s},
            {u"body"_s, QJsonArray {QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, u"ok"_s}}}},
        }, &err).isEmpty(), qUtf8Printable(err));
        QQuickWindow* window = manager.windowFor(u"me.max"_s, u"main"_s);
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Software);
        const QSize before = window->size();
        QSignalSpy drawn(window, &QQuickWindow::frameSwapped);
        const HWND hwnd = reinterpret_cast<HWND>(window->winId());
        ::ShowWindow(hwnd, SW_MAXIMIZE);
        QTRY_VERIFY(window->width() > before.width() && window->windowStates().testFlag(Qt::WindowMaximized));
        drawn.clear();
        window->update();
        QTRY_VERIFY(!drawn.isEmpty());
        QVERIFY(!(::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED));
        manager.closeAll();
    }
    // The settings window's ✕ only hides it: maximized then, it opens again
    // maximized, and goes back to the size it had, not one a frame larger.
    void hiddenWhileMaximizedKeepsItsSize()
    {
        QTemporaryDir dir;
        QQuickWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.resize(700, 500);
        window.create();
        WindowFrame frame(true);
        frame.setWindow(&window);
        win::styleFramelessWindow(&window, false);
        SavedWindowSize size(dir.filePath(u"state.ini"_s), u"Settings"_s);
        size.setWindow(&window);
        size.placeOn();
        win::showInItsState(&window);
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QRect normal = window.geometry();
        const auto maximized = [&] { return window.windowStates().testFlag(Qt::WindowMaximized) && window.width() > normal.width(); };
        window.showMaximized();
        QTRY_VERIFY(maximized());
        for (int i = 0; i < 2; ++i) {
            window.hide();
            QTRY_VERIFY(!window.isExposed());
            size.placeOn();
            win::showInItsState(&window);
            QTRY_VERIFY(window.isExposed() && maximized());
        }
        window.showNormal();
        QTRY_COMPARE(window.windowStates(), Qt::WindowNoState);
        QTRY_COMPARE(window.geometry().size(), normal.size());
        RECT rect {};
        QVERIFY(::GetWindowRect(reinterpret_cast<HWND>(window.winId()), &rect));
        QCOMPARE(QSize(rect.right - rect.left, rect.bottom - rect.top), (QSizeF(normal.size()) * window.devicePixelRatio()).toSize());
    }

    // A fixed-size frameless window with no minimum (such as a small pin's
    // editing canvas) must be able to shrink below SM_CXMINTRACK (~136 px).
    void fixedSizeWindowAllowsTinyWidth()
    {
        QQuickWindow window;
        window.setFlags(Qt::Window | Qt::FramelessWindowHint);
        window.setMinimumSize(QSize(0, 0));
        window.resize(42, 32);
        window.create();
        WindowFrame frame(true);
        frame.setFixedSize(true);
        frame.setWindow(&window);
        win::styleFramelessWindow(&window, false);
        window.setPosition(-10000, -10000);
        window.show();
        QTest::qWait(80);
        RECT rect {};
        QVERIFY(::GetWindowRect(reinterpret_cast<HWND>(window.winId()), &rect));
        const qreal dpr = window.devicePixelRatio();
        QCOMPARE(rect.right - rect.left, qRound(42 * dpr));
        QCOMPARE(rect.bottom - rect.top, qRound(32 * dpr));
        window.hide();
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

    // HoverTip.floor (#833): when a native overlay covers the window below
    // `floor` (e.g. PreviewHost under PreviewWindow's header), a header tip
    // detaches into its own top-most window right below the button rather than
    // dropping behind the native overlay or jumping past the window's bottom.
    void hoverTipFloorDetachesBelowAnchor()
    {
        FakeTipHost tipHost;
        QQmlApplicationEngine engine;
        engine.addImportPath(QCoreApplication::applicationDirPath() + u"/tst_pluginui_qml"_s);
        QQmlComponent comp(&engine);
        comp.setData(R"QML(
            import QtQuick
            import WinShun
            Window {
                id: win
                width: 600
                height: 500
                x: 100
                y: 100
                flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus
                property QtObject tipHost: null
                property real tipFloor: 0
                property bool hovered: false
                Item {
                    id: btn
                    x: 420
                    y: 8
                    width: 32
                    height: 32
                    HoverTip {
                        id: tip
                        objectName: "testTip"
                        target: win.hovered ? btn : null
                        text: "固定在旁边，切到别的窗口也不关"
                        delay: 0
                        dpr: 1
                        host: win.tipHost
                        floor: win.tipFloor
                    }
                }
            }
        )QML", QUrl(u"qrc:/test_hovertip_floor.qml"_s));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> root(comp.createWithInitialProperties({
            {u"tipHost"_s, QVariant::fromValue<QObject*>(&tipHost)},
        }));
        auto* win = qobject_cast<QQuickWindow*>(root.get());
        QVERIFY(win);
        win->setProperty("_q_showWithoutActivating", true);
        win->show();
        QTRY_VERIFY(win->contentItem()->height() >= 400);
        win->setProperty("hovered", true);
        auto* tip = win->findChild<QObject*>(u"testTip"_s);
        QVERIFY(tip);
        QTRY_VERIFY(tip->property("shown").toBool());
        // Without a floor, the tip stays inside the tall window below the button.
        QCOMPARE(tip->property("detached").toBool(), false);
        QVERIFY(tip->property("bubbleY").toReal() >= 40.0);

        // With floor = header height (48), the tip detaches right below the button,
        // NOT pushed below the 500 px window edge (y = 604).
        win->setProperty("tipFloor", 48.0);
        QTRY_VERIFY(tip->property("detached").toBool());
        QVERIFY(tipHost.prepared >= 1);
        auto* popup = tip->property("detachedPopup").value<QWindow*>();
        QVERIFY(popup);
        const int btnBottom = static_cast<int>(win->y()) + 40;
        QTRY_VERIFY(popup->y() >= btnBottom && popup->y() < btnBottom + 40);

        // Clearing floor puts the tip back inside the window.
        win->setProperty("tipFloor", 0.0);
        QTRY_COMPARE(tip->property("detached").toBool(), false);
        win->close();
    }

    // DropMenu disabled entries (#832): shown as non-interactive explanation
    // (e.g. bundled plugins cannot be uninstalled) and ignore clicks.
    void dropMenuDisabledEntryIgnoresClick()
    {
        QQmlApplicationEngine engine;
        engine.addImportPath(QCoreApplication::applicationDirPath() + u"/tst_pluginui_qml"_s);
        QQmlComponent comp(&engine);
        comp.setData(R"QML(
            import QtQuick
            import WinShun
            Window {
                id: win
                width: 400
                height: 300
                flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus
                property int lastActivated: -1
                Item {
                    id: anchor
                    x: 200
                    y: 20
                    width: 32
                    height: 32
                    DropMenu {
                        id: menu
                        objectName: "testDropMenu"
                        anchor: anchor
                        entries: [
                            { text: "查看日志", glyph: "\uE9D5", danger: false, enabled: true },
                            { text: "随包提供，暂不支持单独卸载", glyph: "\uE74D", danger: false, enabled: false }
                        ]
                        onActivated: (index) => win.lastActivated = index
                    }
                }
            }
        )QML", QUrl(u"qrc:/test_dropmenu_disabled.qml"_s));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> root(comp.create());
        auto* win = qobject_cast<QQuickWindow*>(root.get());
        QVERIFY(win);
        win->setProperty("_q_showWithoutActivating", true);
        win->show();
        QTRY_VERIFY(win->contentItem()->height() >= 200);
        auto* menu = win->findChild<QQuickItem*>(u"testDropMenu"_s);
        QVERIFY(menu);
        menu->setProperty("open", true);
        auto* enabledEntry = findVisual(win->contentItem(), u"dropMenuEntry-0"_s);
        auto* disabledEntry = findVisual(win->contentItem(), u"dropMenuEntry-1"_s);
        QVERIFY(enabledEntry && disabledEntry);
        QCOMPARE(enabledEntry->property("entryEnabled").toBool(), true);
        QCOMPARE(disabledEntry->property("entryEnabled").toBool(), false);
        const auto areaOf = [](QQuickItem* item) -> QQuickItem* {
            for (QQuickItem* c : item->childItems())
                if (c->metaObject()->className() == QByteArrayLiteral("QQuickMouseArea"))
                    return c;
            return nullptr;
        };
        QQuickItem* enabledArea = areaOf(enabledEntry);
        QQuickItem* disabledArea = areaOf(disabledEntry);
        QVERIFY(enabledArea && disabledArea);
        QCOMPARE(enabledArea->property("enabled").toBool(), true);
        QCOMPARE(disabledArea->property("enabled").toBool(), false);

        // Clicking the disabled row neither closes the menu nor fires activated().
        const QPoint disabledPt = disabledEntry->mapToScene(QPointF(disabledEntry->width() / 2, disabledEntry->height() / 2)).toPoint();
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, disabledPt);
        QCOMPARE(win->property("lastActivated").toInt(), -1);
        QCOMPARE(menu->property("open").toBool(), true);

        // Clicking the enabled row closes the menu and fires activated(0).
        const QPoint enabledPt = enabledEntry->mapToScene(QPointF(enabledEntry->width() / 2, enabledEntry->height() / 2)).toPoint();
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, enabledPt);
        QCOMPARE(win->property("lastActivated").toInt(), 0);
        QCOMPARE(menu->property("open").toBool(), false);
        win->close();
    }

    // Regression: ui_update must honour `scrollable` so a window opened with
    // scrollable=false (e.g. DeskBox manager) becomes scrollable when a tall
    // form panel opens; the scrollbar must clear scrollContent, non-overflowing
    // nested lists must let wheel events scroll the page, and a fill=true list
    // in a scrollable window must still fill tall viewports without dead space.
    void scrollableUpdateWheelAndFillHeight()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        opts.offscreen = true;
        opts.pluginDisplayName = [](const QString&) { return u"桌面盒子"_s; };
        PluginUiManager manager(std::move(opts));

        const auto makeRules = [] {
            return QJsonArray {
                QJsonObject {{u"id"_s, u"r1"_s}, {u"title"_s, u"文档"_s}, {u"subtitle"_s, u"桌面 → 文档"_s}},
                QJsonObject {{u"id"_s, u"r2"_s}, {u"title"_s, u"图片"_s}, {u"subtitle"_s, u"桌面 → 图片"_s}},
                QJsonObject {{u"id"_s, u"r3"_s}, {u"title"_s, u"压缩包"_s}, {u"subtitle"_s, u"桌面 → 压缩包"_s}},
            };
        };
        const auto makeShortTabBody = [&] {
            return QJsonArray {
                QJsonObject {{u"type"_s, u"row"_s}, {u"spacing"_s, 8}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"open_add_rule"_s}, {u"text"_s, u"新增规则"_s}},
                }}},
                QJsonObject {{u"type"_s, u"list"_s}, {u"id"_s, u"rules_list"_s}, {u"fill"_s, true}, {u"items"_s, makeRules()}},
            };
        };
        const auto makeTallRuleTabBody = [&] {
            return QJsonArray {
                QJsonObject {{u"type"_s, u"row"_s}, {u"spacing"_s, 8}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"open_add_rule"_s}, {u"text"_s, u"新增规则"_s}},
                }}},
                QJsonObject {{u"type"_s, u"card"_s}, {u"id"_s, u"add_rule_card"_s}, {u"title"_s, u"新增自动归类规则"_s}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"rule_name"_s}, {u"label"_s, u"规则名称"_s}},
                    QJsonObject {{u"type"_s, u"folder"_s}, {u"id"_s, u"rule_source"_s}, {u"label"_s, u"源文件夹"_s}},
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"rule_target"_s}, {u"label"_s, u"目标文件夹"_s}},
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"rule_exts"_s}, {u"label"_s, u"扩展名"_s}},
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"rule_pattern"_s}, {u"label"_s, u"文件名通配符"_s}},
                    QJsonObject {{u"type"_s, u"row"_s}, {u"spacing"_s, 8}, {u"children"_s, QJsonArray {
                        QJsonObject {{u"type"_s, u"spacer"_s}, {u"fill"_s, true}},
                        QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"cancel_panel"_s}, {u"text"_s, u"取消"_s}},
                        QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"save_rule"_s}, {u"text"_s, u"保存规则"_s}, {u"variant"_s, u"primary"_s}},
                    }}},
                }}},
                QJsonObject {{u"type"_s, u"list"_s}, {u"id"_s, u"rules_list"_s}, {u"fill"_s, true}, {u"items"_s, makeRules()}},
            };
        };
        const auto wrapTabs = [](const QJsonArray& tabBody) {
            return QJsonArray {
                QJsonObject {{u"type"_s, u"tabs"_s}, {u"id"_s, u"main_tabs"_s}, {u"fill"_s, true}, {u"current"_s, u"organize"_s}, {u"tabs"_s, QJsonArray {
                    QJsonObject {{u"id"_s, u"organize"_s}, {u"title"_s, u"自动整理"_s}, {u"body"_s, tabBody}},
                }}},
            };
        };

        QString err;
        QVERIFY2(!manager.openWindow(u"winshun.deskbox"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"title"_s, u"桌面盒子"_s},
            {u"width"_s, 500},
            {u"height"_s, 460},
            {u"minWidth"_s, 500},
            {u"minHeight"_s, 460},
            {u"scrollable"_s, false},
            {u"body"_s, wrapTabs(makeShortTabBody())},
            {u"footer"_s, QJsonObject {{u"text"_s, u"3 个盒子"_s}}},
        }, &err).isEmpty(), qUtf8Printable(err));

        QQuickWindow* win = manager.windowFor(u"winshun.deskbox"_s, u"main"_s);
        PluginUiController* ctrl = manager.controllerFor(u"winshun.deskbox"_s, u"main"_s);
        QVERIFY(win && ctrl);
        QCOMPARE(ctrl->scrollable(), false);

        win->setProperty("_q_showWithoutActivating", true);
        win->show();
        QVERIFY(QTest::qWaitForWindowExposed(win));
        QTRY_VERIFY(win->contentItem()->height() >= 450);

        // Update into tall add_rule panel with scrollable=true.
        QVERIFY2(!manager.updateWindow(u"winshun.deskbox"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, true},
            {u"body"_s, wrapTabs(makeTallRuleTabBody())},
        }, &err).isEmpty(), qUtf8Printable(err));
        QCOMPARE(ctrl->scrollable(), true);

        QQuickItem* flick = findVisual(win->contentItem(), u"pluginUiBodyFlick"_s);
        QQuickItem* scrollBar = findVisual(win->contentItem(), u"pluginUiBodyScrollBar"_s);
        QQuickItem* scrollContent = findVisual(win->contentItem(), u"pluginUiScrollContent"_s);
        QVERIFY2(flick && scrollBar && scrollContent, "PluginUiWindow must expose scrollable body items");
        QTRY_VERIFY(flick->isVisible());
        auto* tabsItem = findVisual(scrollContent, u"pluginUiNode_main_tabs"_s);
        auto* saveBtn = findVisual(scrollContent, u"pluginUiButton_save_rule"_s);
        QTRY_VERIFY2(flick->property("contentHeight").toReal() > flick->height() + 100.0,
            qPrintable(u"flick h=%1 contentH=%2 scrollContent impH=%3 h=%4 children=%5 tabs=%6 tabsImpH=%7 tabsVis=%8 saveBtn=%9"_s
                .arg(flick->height())
                .arg(flick->property("contentHeight").toReal())
                .arg(scrollContent->implicitHeight())
                .arg(scrollContent->height())
                .arg(scrollContent->childItems().size())
                .arg(tabsItem != nullptr)
                .arg(tabsItem ? tabsItem->implicitHeight() : -1)
                .arg(tabsItem ? tabsItem->isVisible() : false)
                .arg(saveBtn != nullptr)));
        QTRY_VERIFY(flick->property("interactive").toBool());
        QTRY_VERIFY(scrollBar->isVisible());

        // Scrollbar must sit to the right of scrollContent with no overlap.
        const QPointF contentRight = scrollContent->mapToScene(QPointF(scrollContent->width(), 0));
        const QPointF barLeft = scrollBar->mapToScene(QPointF(0, 0));
        QVERIFY2(contentRight.x() <= barLeft.x() + 0.5,
            qPrintable(u"scrollContent right %1 overlaps scrollBar left %2"_s.arg(contentRight.x()).arg(barLeft.x())));

        const auto sendWheel = [&](QPoint local, int notches) {
            QWheelEvent ev(QPointF(local), QPointF(win->mapToGlobal(local)), QPoint(), QPoint(0, 120 * notches),
                Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QTest::lastMouseTimestamp += 300;
            ev.setTimestamp(QTest::lastMouseTimestamp);
            QCoreApplication::sendEvent(win, &ev);
        };

        // Wheel over the form card scrolls the window body downward.
        const QPoint cardMid = flick->mapToScene(QPointF(flick->width() * 0.4, flick->height() * 0.5)).toPoint();
        sendWheel(cardMid, -2);
        QTRY_VERIFY2(flick->property("contentY").toReal() > 30.0,
            qPrintable(u"wheel over form did not scroll, contentY=%1"_s.arg(flick->property("contentY").toReal())));

        // Scroll further so the non-overflowing nested rules_list enters view, then wheel directly over it.
        const qreal maxY = flick->property("contentHeight").toReal() - flick->height();
        flick->setProperty("contentY", std::max(0.0, maxY - 120.0));
        QQuickItem* listView = findVisual(win->contentItem(), u"pluginUiList_rules_list"_s);
        QVERIFY(listView);
        QTRY_COMPARE(listView->property("interactive").toBool(), false);
        const qreal beforeListWheel = flick->property("contentY").toReal();
        const QPoint listMid = listView->mapToScene(QPointF(listView->width() * 0.5, 40.0)).toPoint();
        sendWheel(listMid, -2);
        QTRY_VERIFY2(flick->property("contentY").toReal() > beforeListWheel + 10.0,
            qPrintable(u"wheel over non-overflowing nested list was swallowed: %1 -> %2"_s
                .arg(beforeListWheel).arg(flick->property("contentY").toReal())));

        // Switching back to the short tab clamps contentY to 0 and expands the fill=true list on a tall window.
        win->resize(660, 580);
        QTRY_VERIFY(win->contentItem()->height() >= 570);
        QVERIFY2(!manager.updateWindow(u"winshun.deskbox"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, true},
            {u"body"_s, wrapTabs(makeShortTabBody())},
        }, &err).isEmpty(), qUtf8Printable(err));
        QTRY_COMPARE(flick->property("contentY").toReal(), 0.0);
        QTRY_COMPARE(scrollBar->isVisible(), false);
        QQuickItem* expandedList = findVisual(win->contentItem(), u"pluginUiList_rules_list"_s);
        QVERIFY(expandedList);
        QTRY_VERIFY2(expandedList->height() > 300.0,
            qPrintable(u"fill=true list did not expand to fill tall scrollable window: height=%1"_s.arg(expandedList->height())));

        // Switching scrollable back to false via ui_update also takes effect.
        QVERIFY2(!manager.updateWindow(u"winshun.deskbox"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, false},
        }, &err).isEmpty(), qUtf8Printable(err));
        QCOMPARE(ctrl->scrollable(), false);
        QTRY_COMPARE(flick->isVisible(), false);

        manager.closeAll();
    }

    // Regression: in tall plugin windows, fill=true on fixed-height controls
    // (input/choice/text/button) must only expand horizontally, never stretch
    // their vertical layout (which tore labels apart from fields in yiyan);
    // fixedContent, tabs and columns with no visible vertical filler must stay
    // packed at the top instead of spreading children across the viewport.
    void tallWindowKeepsFixedHeightControlsCompact()
    {
        QQmlApplicationEngine engine;
        PluginUiManager::Options opts;
        opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
        opts.offscreen = true;
        opts.pluginDisplayName = [](const QString&) { return u"一言"_s; };
        PluginUiManager manager(std::move(opts));

        const auto sceneRect = [](QQuickItem* item) {
            const QPointF tl = item->mapToScene(QPointF(0, 0));
            return QRectF(tl.x(), tl.y(), item->width(), item->height());
        };

        // 1. Scrollable tall window matching yiyan's layout: fill=true on an
        // input in body and choice in column must NOT stretch them vertically.
        QString err;
        QVERIFY2(!manager.openWindow(u"winshun.yiyan"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"title"_s, u"搜索框设置"_s},
            {u"width"_s, 560},
            {u"height"_s, 820},
            {u"minWidth"_s, 480},
            {u"minHeight"_s, 440},
            {u"scrollable"_s, true},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"card"_s}, {u"id"_s, u"preview_card"_s}, {u"padding"_s, 10}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"text"_s}, {u"id"_s, u"preview"_s}, {u"variant"_s, u"title"_s}, {u"text"_s, u"一次做好一件事"_s}},
                }}},
                QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"format"_s}, {u"label"_s, u"搜索框文字"_s}, {u"value"_s, u"{一言}"_s}, {u"fill"_s, true}},
                QJsonObject {{u"type"_s, u"row"_s}, {u"id"_s, u"tokens"_s}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"tok_quote"_s}, {u"text"_s, u"一言"_s}},
                }}},
                QJsonObject {{u"type"_s, u"column"_s}, {u"id"_s, u"rules"_s}, {u"spacing"_s, 10}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"choice"_s}, {u"id"_s, u"order"_s}, {u"label"_s, u"展示顺序"_s}, {u"fill"_s, true}, {u"value"_s, u"shuffle"_s}, {u"options"_s, QJsonArray {
                        QJsonObject {{u"value"_s, u"shuffle"_s}, {u"title"_s, u"随机，每轮不重复"_s}},
                    }}},
                }}},
            }},
            {u"footer"_s, QJsonObject {{u"actions"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"button"_s}, {u"id"_s, u"save"_s}, {u"text"_s, u"保存"_s}, {u"variant"_s, u"primary"_s}},
            }}}},
        }, &err).isEmpty(), qUtf8Printable(err));

        QQuickWindow* win = manager.windowFor(u"winshun.yiyan"_s, u"main"_s);
        QVERIFY(win);
        win->setProperty("_q_showWithoutActivating", true);
        win->show();
        QVERIFY(QTest::qWaitForWindowExposed(win));
        QTRY_VERIFY(win->contentItem()->height() >= 800);

        QQuickItem* previewCard = findVisual(win->contentItem(), u"pluginUiNode_preview_card"_s);
        QQuickItem* formatNode = findVisual(win->contentItem(), u"pluginUiNode_format"_s);
        QQuickItem* formatInput = findVisual(win->contentItem(), u"pluginUiInput_format"_s);
        QQuickItem* tokensNode = findVisual(win->contentItem(), u"pluginUiNode_tokens"_s);
        QQuickItem* orderNode = findVisual(win->contentItem(), u"pluginUiNode_order"_s);
        QVERIFY(previewCard && formatNode && formatInput && tokensNode && orderNode);
        QTRY_VERIFY(formatNode->width() > 400.0 && formatInput->height() > 24.0);

        // Input node must stay near its natural height (label + 4px + box <= ~90 px),
        // not swallow hundreds of pixels of extra viewport height.
        QVERIFY2(formatNode->height() < 100.0,
            qPrintable(u"fill=true input stretched vertically to height=%1"_s.arg(formatNode->height())));
        const QRectF previewR = sceneRect(previewCard);
        const QRectF formatR = sceneRect(formatNode);
        const QRectF tokensR = sceneRect(tokensNode);
        QVERIFY2(formatR.top() - previewR.bottom() <= 20.0,
            qPrintable(u"unexpected vertical gap above input: %1"_s.arg(formatR.top() - previewR.bottom())));
        QVERIFY2(tokensR.top() - formatR.bottom() <= 20.0,
            qPrintable(u"unexpected vertical gap below input: %1"_s.arg(tokensR.top() - formatR.bottom())));
        QVERIFY2(orderNode->height() < 100.0,
            qPrintable(u"fill=true choice stretched vertically to height=%1"_s.arg(orderNode->height())));

        // 2. Non-scrollable tall window with NO vertical filler must keep
        // controls packed at the top instead of spreading them across the body.
        QVERIFY2(!manager.updateWindow(u"winshun.yiyan"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, false},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"banner"_s}, {u"id"_s, u"b1"_s}, {u"text"_s, u"提示信息"_s}},
                QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"i1"_s}, {u"label"_s, u"名称"_s}, {u"fill"_s, true}},
                QJsonObject {{u"type"_s, u"choice"_s}, {u"id"_s, u"c1"_s}, {u"label"_s, u"模式"_s}, {u"fill"_s, true}, {u"value"_s, u"a"_s}, {u"options"_s, QJsonArray {
                    QJsonObject {{u"value"_s, u"a"_s}, {u"title"_s, u"A"_s}},
                }}},
            }},
        }, &err).isEmpty(), qUtf8Printable(err));

        QQuickItem* b1 = nullptr;
        QQuickItem* i1 = nullptr;
        QQuickItem* c1 = nullptr;
        QTRY_VERIFY((b1 = findVisual(win->contentItem(), u"pluginUiNode_b1"_s)) != nullptr
            && (i1 = findVisual(win->contentItem(), u"pluginUiNode_i1"_s)) != nullptr
            && (c1 = findVisual(win->contentItem(), u"pluginUiNode_c1"_s)) != nullptr
            && i1->width() > 400.0);
        const QRectF b1R = sceneRect(b1);
        const QRectF i1R = sceneRect(i1);
        const QRectF c1R = sceneRect(c1);
        QVERIFY2(i1R.height() < 100.0, qPrintable(u"fixedContent input stretched: h=%1"_s.arg(i1R.height())));
        QVERIFY2(i1R.top() - b1R.bottom() <= 20.0,
            qPrintable(u"fixedContent spread banner and input apart: gap=%1"_s.arg(i1R.top() - b1R.bottom())));
        QVERIFY2(c1R.top() - i1R.bottom() <= 20.0,
            qPrintable(u"fixedContent spread input and choice apart: gap=%1"_s.arg(c1R.top() - i1R.bottom())));

        // 3. Tabs with fill=true whose active tab has NO vertical filler must
        // keep both PageTabs and its controls packed at the top.
        QVERIFY2(!manager.updateWindow(u"winshun.yiyan"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, true},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"tabs"_s}, {u"id"_s, u"t1"_s}, {u"fill"_s, true}, {u"current"_s, u"form"_s}, {u"tabs"_s, QJsonArray {
                    QJsonObject {{u"id"_s, u"form"_s}, {u"title"_s, u"表单"_s}, {u"body"_s, QJsonArray {
                        QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"ti1"_s}, {u"label"_s, u"第一项"_s}},
                        QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"ti2"_s}, {u"label"_s, u"第二项"_s}},
                    }}},
                }}},
            }},
        }, &err).isEmpty(), qUtf8Printable(err));

        QQuickItem* ti1 = nullptr;
        QQuickItem* ti2 = nullptr;
        QTRY_VERIFY((ti1 = findVisual(win->contentItem(), u"pluginUiNode_ti1"_s)) != nullptr
            && (ti2 = findVisual(win->contentItem(), u"pluginUiNode_ti2"_s)) != nullptr
            && ti1->width() > 400.0);
        const QRectF ti1R = sceneRect(ti1);
        const QRectF ti2R = sceneRect(ti2);
        QVERIFY2(ti2R.top() - ti1R.bottom() <= 20.0,
            qPrintable(u"fill=true tabs spread tab items apart: gap=%1"_s.arg(ti2R.top() - ti1R.bottom())));

        // 4. Column with fill=true holding a fill=true textarea: expands when
        // textarea is visible, and packs remaining items at top when patched hidden.
        QVERIFY2(!manager.updateWindow(u"winshun.yiyan"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, true},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"column"_s}, {u"id"_s, u"col_fill"_s}, {u"fill"_s, true}, {u"spacing"_s, 10}, {u"children"_s, QJsonArray {
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"ci1"_s}, {u"label"_s, u"标题"_s}, {u"fill"_s, true}},
                    QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"ci2"_s}, {u"label"_s, u"副标题"_s}},
                    QJsonObject {{u"type"_s, u"textarea"_s}, {u"id"_s, u"ta1"_s}, {u"label"_s, u"正文"_s}, {u"fill"_s, true}, {u"minLines"_s, 4}, {u"maxLines"_s, 4}},
                }}},
            }},
        }, &err).isEmpty(), qUtf8Printable(err));

        QQuickItem* ci1 = nullptr;
        QQuickItem* ci2 = nullptr;
        QQuickItem* ta1 = nullptr;
        QTRY_VERIFY((ci1 = findVisual(win->contentItem(), u"pluginUiNode_ci1"_s)) != nullptr
            && (ci2 = findVisual(win->contentItem(), u"pluginUiNode_ci2"_s)) != nullptr
            && (ta1 = findVisual(win->contentItem(), u"pluginUiNode_ta1"_s)) != nullptr
            && ta1->width() > 400.0);
        // Textarea expands to absorb remaining height while fill=true input stays compact.
        QTRY_VERIFY2(ta1->height() > 350.0,
            qPrintable(u"fill=true textarea did not expand inside fill=true column: h=%1"_s.arg(ta1->height())));
        QVERIFY2(ci1->height() < 100.0,
            qPrintable(u"fill=true input stole height from textarea: h=%1"_s.arg(ci1->height())));

        // Patch textarea hidden: remaining two inputs must stay tightly packed at top.
        QVERIFY2(!manager.updateWindow(u"winshun.yiyan"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"patch"_s, QJsonObject {{u"ta1"_s, QJsonObject {{u"visible"_s, false}}}}},
        }, &err).isEmpty(), qUtf8Printable(err));
        QTRY_COMPARE(ta1->isVisible(), false);
        QTRY_VERIFY2(sceneRect(ci2).top() - sceneRect(ci1).bottom() <= 20.0,
            qPrintable(u"hiding fill=true textarea spread remaining inputs apart: gap=%1"_s
                .arg(sceneRect(ci2).top() - sceneRect(ci1).bottom())));

        // 5. Split pane with fill=true input must not stretch the input vertically.
        QVERIFY2(!manager.updateWindow(u"winshun.yiyan"_s, {}, QJsonObject {
            {u"id"_s, u"main"_s},
            {u"scrollable"_s, false},
            {u"body"_s, QJsonArray {
                QJsonObject {{u"type"_s, u"split"_s}, {u"ratio"_s, 0.5},
                    {u"first"_s, QJsonObject {{u"type"_s, u"input"_s}, {u"id"_s, u"sp_in"_s}, {u"label"_s, u"左侧输入"_s}, {u"fill"_s, true}}},
                    {u"second"_s, QJsonObject {{u"type"_s, u"code"_s}, {u"id"_s, u"sp_code"_s}, {u"fill"_s, true}, {u"text"_s, u"hello"_s}}}},
            }},
        }, &err).isEmpty(), qUtf8Printable(err));

        QQuickItem* spIn = nullptr;
        QQuickItem* spCode = nullptr;
        QTRY_VERIFY((spIn = findVisual(win->contentItem(), u"pluginUiNode_sp_in"_s)) != nullptr
            && (spCode = findVisual(win->contentItem(), u"pluginUiNode_sp_code"_s)) != nullptr
            && spIn->width() > 150.0);
        QVERIFY2(spIn->height() < 100.0,
            qPrintable(u"split pane stretched fill=true input vertically: h=%1"_s.arg(spIn->height())));
        QTRY_VERIFY2(spCode->height() > 500.0,
            qPrintable(u"split pane did not expand fill=true code viewer: h=%1"_s.arg(spCode->height())));

        manager.closeAll();
    }

    // QQuickTextInput::setCursorDelegate() deletes the old cursorItem synchronously.
    // Toggling cursorDelegate inside a textChanged / cursorPositionChanged / activeFocusChanged
    // reaction (e.g. SettingsSearchBox flipping `warm` when clearing a search on 拾穗计划)
    // must not trigger Qt's fatal "Object destroyed while one of its QML signal handlers is in progress".
    void caretSurvivesDelegateToggleDuringInputSignals()
    {
        QQmlEngine engine;
        QQmlComponent comp(&engine);
        comp.setData(QByteArrayLiteral(R"(
import QtQuick
import WinShun

Window {
    id: win
    width: 320
    height: 100
    visible: true
    property bool warm: true
    property bool dropOnMove: false
    property bool dropOnFocus: false
    readonly property alias field: input
    readonly property string query: input.text
    onQueryChanged: warm = (query.length === 0)

    TextInput {
        id: input
        anchors.fill: parent
        cursorVisible: true
        cursorDelegate: !win.warm ? caretPart : null
        Component {
            id: caretPart
            Caret {
                objectName: "testCaret"
                color: Theme.text
                dpr: 1.5
            }
        }
        onCursorPositionChanged: if (win.dropOnMove) win.warm = true
        onActiveFocusChanged: if (win.dropOnFocus) win.warm = true
    }
}
)"), QUrl(u"qrc:/test/CaretToggle.qml"_s));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> root(comp.create());
        QVERIFY2(root, qPrintable(comp.errorString()));
        auto* win = qobject_cast<QQuickWindow*>(root.get());
        QVERIFY(win);
        auto* input = win->property("field").value<QQuickItem*>();
        QVERIFY(input);

        // 1. Type then clear: warm flips true -> false (Caret created) -> true (Caret deleted during textChanged).
        input->setProperty("text", u"s"_s);
        QCOMPARE(win->property("warm").toBool(), false);
        QQuickItem* caret = findVisual(input, u"testCaret"_s);
        QVERIFY(caret);

        // Verify Caret still wakes (sets lit=true) on text edit and cursor move while alive.
        caret->setProperty("lit", false);
        input->setProperty("text", u"se"_s);
        QCOMPARE(caret->property("lit").toBool(), true);
        caret->setProperty("lit", false);
        input->setProperty("cursorPosition", 1);
        QCOMPARE(caret->property("lit").toBool(), true);

        // Clearing text synchronously switches cursorDelegate back to null during textChanged.
        input->setProperty("text", QString());
        QCOMPARE(win->property("warm").toBool(), true);
        QVERIFY(!findVisual(input, u"testCaret"_s));

        // 2. Flip cursorDelegate back to null during cursorPositionChanged.
        input->setProperty("text", u"ab"_s);
        QVERIFY(findVisual(input, u"testCaret"_s));
        win->setProperty("dropOnMove", true);
        input->setProperty("cursorPosition", 1);
        QCOMPARE(win->property("warm").toBool(), true);
        QVERIFY(!findVisual(input, u"testCaret"_s));

        // 3. Flip cursorDelegate back to null during activeFocusChanged.
        win->setProperty("dropOnMove", false);
        input->setProperty("text", u"abc"_s);
        QVERIFY(findVisual(input, u"testCaret"_s));
        win->setProperty("dropOnFocus", true);
        input->forceActiveFocus();
        QCoreApplication::processEvents();
        QCOMPARE(win->property("warm").toBool(), true);
    }
};

QTEST_MAIN(TestPluginUi)
#include "tst_pluginui.moc"
