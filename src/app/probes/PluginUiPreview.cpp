#include "PluginUiPreview.h"

#include "PluginUiManager.h"
#include "PreviewParts.h"
#include "SystemTheme.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStyleHints>
#include <QThread>
#include <QTranslator>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

QString optionAfter(const QStringList& args, QStringView flag, const QString& fallback = {})
{
    const qsizetype i = args.indexOf(flag);
    return i >= 0 && i + 1 < args.size() ? args[i + 1] : fallback;
}

bool grabRendered(QQuickWindow* window, const QString& path)
{
    if (!window)
        return false;
    window->create();
    if (window->contentItem())
        window->contentItem()->setSize(window->size());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    if (window->contentItem())
        window->contentItem()->setSize(window->size());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    // Discard first grab so initial layout/bindings start, then let short UI transitions (150 ms) settle.
    (void)window->grabWindow();
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 260) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(15);
    }
    const QImage shot = window->grabWindow();
    return !shot.isNull() && shot.save(path);
}

QJsonObject parseSpec(const char* json, qsizetype size)
{
    return QJsonDocument::fromJson(QByteArray::fromRawData(json, size)).object();
}

QJsonObject sampleSettingsSpec()
{
    static constexpr char kSpec[] = R"json({
  "id": "settings",
  "title": "正则实验室",
  "subtitle": "插件设置",
  "icon": "ph:sliders-horizontal",
  "width": 720,
  "height": 700,
  "body": [
    {
      "type": "tabs",
      "id": "nav",
      "current": "general",
      "tabs": [
        {
          "id": "general",
          "title": "常规设置",
          "body": [
            {
              "type": "banner",
              "tone": "info",
              "title": "零依赖主程序界面",
              "text": "此窗口完全由 Win顺 主程序渲染，自动跟随当前主题、浅深色、圆角与缩放设置。"
            },
            {
              "type": "section",
              "title": "匹配行为",
              "note": "配置默认正则引擎选项与超时限制",
              "children": [
                {
                  "type": "settingRow",
                  "title": "忽略大小写",
                  "description": "新建测试会话时默认启用不区分大小写匹配",
                  "control": { "type": "toggle", "id": "ignoreCase", "value": true }
                },
                { "type": "divider" },
                {
                  "type": "settingRow",
                  "title": "正则方言",
                  "description": "按目标语言习惯解析分组和转义",
                  "control": {
                    "type": "choice",
                    "id": "flavor",
                    "value": "pcre2",
                    "options": [
                      { "value": "pcre2", "title": "PCRE2 / Python" },
                      { "value": "ecma", "title": "JavaScript (ECMA)" },
                      { "value": "re2", "title": "RE2 (线性时间)" }
                    ]
                  }
                },
                { "type": "divider" },
                {
                  "type": "settingRow",
                  "title": "单次匹配上限",
                  "description": "防止灾难性回溯占用过多时间",
                  "control": {
                    "type": "slider",
                    "id": "timeout",
                    "min": 100,
                    "max": 2000,
                    "step": 100,
                    "value": 500,
                    "unit": "ms"
                  }
                }
              ]
            },
            {
              "type": "section",
              "title": "预设目录",
              "children": [
                {
                  "type": "folder",
                  "id": "presetDir",
                  "label": "自定义规则文件夹",
                  "value": "C:\\Users\\Demo\\Documents\\RegexPresets"
                },
                {
                  "type": "checkbox",
                  "id": "autoReload",
                  "label": "规则文件改动后自动重新加载",
                  "value": true
                }
              ]
            }
          ]
        },
        {
          "id": "about",
          "title": "关于",
          "body": [
            { "type": "text", "text": "示例第二页签" }
          ]
        }
      ]
    }
  ],
  "footer": {
    "text": "已修改 2 项设置，保存后立即生效",
    "tone": "muted",
    "actions": [
      { "type": "button", "id": "reset", "text": "恢复默认", "variant": "subtle" },
      { "type": "button", "id": "cancel", "text": "取消", "close": true },
      { "type": "button", "id": "save", "text": "保存设置", "variant": "primary" }
    ]
  }
})json";
    return parseSpec(kSpec, static_cast<qsizetype>(sizeof(kSpec) - 1));
}

QJsonObject sampleToolSpec()
{
    static constexpr char kSpec[] = R"json({
  "id": "tool",
  "collapsible": true,
  "titleBarActions": [
    { "id": "fold", "icon": "ph:caret-up", "text": "折叠" },
    { "id": "save", "text": "保存" }
  ],
  "title": "代码片段与转换工具",
  "icon": "ph:code",
  "width": 920,
  "height": 600,
  "scrollable": false,
  "toolbar": [
    { "type": "input", "id": "pattern", "width": 260, "value": "([a-z]+)=([0-9]+)", "placeholder": "输入表达式…", "clearable": true },
    { "type": "button", "id": "run", "text": "执行", "icon": "ph:play", "variant": "primary" },
    { "type": "button", "id": "format", "text": "格式化", "icon": "ph:magic-wand" },
    { "type": "button", "id": "clear", "text": "清空", "icon": "ph:trash", "variant": "danger" },
    { "type": "badge", "id": "matchCount", "text": "3 处命中", "tone": "ok" }
  ],
  "body": [
    {
      "type": "split",
      "ratio": 0.42,
      "fill": true,
      "first": {
        "type": "list",
        "id": "snippets",
        "fill": true,
        "searchable": true,
        "searchPlaceholder": "筛选片段…",
        "selected": "s2",
        "items": [
          { "id": "s1", "title": "UUID v4 生成", "subtitle": "crypto · 随机标识符", "icon": "ph:fingerprint", "badge": "常用" },
          { "id": "s2", "title": "JWT Payload 解码", "subtitle": "base64url · 自动格式化 JSON", "icon": "ph:key", "badge": "安全", "badgeTone": "ok" },
          { "id": "s3", "title": "Cron 表达式解释", "subtitle": "schedule · 下次触发时间", "icon": "ph:clock", "badge": "计划", "badgeTone": "muted" },
          { "id": "s4", "title": "URL 查询参数拆解", "subtitle": "encode/decode · UTF-8", "icon": "ph:link" }
        ]
      },
      "second": {
        "type": "column",
        "spacing": 10,
        "children": [
          {
            "type": "card",
            "title": "解析详情",
            "subtitle": "HS256 · 已校验格式",
            "children": [
              {
                "type": "kv",
                "items": [
                  { "label": "签发方 (iss)", "value": "winshun.local", "mono": true, "copyable": true },
                  { "label": "过期状态", "value": "有效（剩余 23 小时）", "tone": "ok" },
                  { "label": "主题风格", "value": "自动跟随 Win顺 4 套主题" }
                ]
              }
            ]
          },
          {
            "type": "code",
            "id": "output",
            "language": "JSON",
            "text": "{\n  \"sub\": \"plugin-demo\",\n  \"ui\": \"host-rendered\",\n  \"sdkRequired\": false,\n  \"themes\": [\"fluent\", \"brand\", \"tactile\", \"liquid\"]\n}"
          },
          {
            "type": "progress",
            "id": "jobProgress",
            "text": "已解析 3 / 4 条规则",
            "tone": "busy",
            "value": 0.75
          }
        ]
      }
    }
  ],
  "footer": {
    "text": "就绪 · 3 条命中 · 耗时 0.4 ms",
    "tone": "ok",
    "actions": [
      { "type": "button", "text": "复制输出", "icon": "ph:copy", "copyFrom": "output" },
      { "type": "button", "text": "关闭", "close": true }
    ]
  }
})json";
    return parseSpec(kSpec, static_cast<qsizetype>(sizeof(kSpec) - 1));
}

} // namespace

int runPluginUi(const QStringList& args)
{
    QTranslator translator;
    applyPreviewLanguage(translator, args);
    const QString folder = optionAfter(args, u"--preview-plugin-ui");
    if (folder.isEmpty()) {
        std::fprintf(stderr, "usage: WinShun --preview-plugin-ui <folder> [--style fluent|brand|tactile|liquid] [--dark] [--scale 1.5] [--renderer d3d11] [--collapsed]\n"
                             "       ... --spec <file>: the window a plugin asks for (winshun/tool ui_open's arguments, JSON), as window.png\n");
        return 2;
    }
    QDir().mkpath(folder);
    const QString style = optionAfter(args, u"--style", u"fluent"_s);
    const bool dark = args.contains(u"--dark"_s);
    const QString corners = optionAfter(args, u"--corners", u"round"_s);
    SystemTheme::setUiStyle(style);
    SystemTheme::setRoundedCorners(corners != u"square");
    QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);

    QQmlApplicationEngine engine;
    // --spec: a window of an official plugin that is called what the window is.
    // --plugin-name: optional display name shown on the plugin badge beside the title.
    const QString given = optionAfter(args, u"--spec");
    const QString pluginName = optionAfter(args, u"--plugin-name");
    QFile file(given);
    const QJsonObject spec = !given.isEmpty() && file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    PluginUiManager::Options opts;
    opts.engine = [&engine] { return static_cast<QQmlEngine*>(&engine); };
    opts.offscreen = true;
    opts.pluginDisplayName = [&](const QString&) {
        if (!pluginName.isEmpty())
            return pluginName;
        return given.isEmpty() ? u"正则实验室"_s : spec.value(u"title"_s).toString();
    };
    opts.pluginIsOfficial = [&](const QString&) { return !given.isEmpty(); };
    opts.isDarkMode = [dark] { return dark; };

    PluginUiManager manager(std::move(opts));
    QString err;
    if (!given.isEmpty()) {
        const QString id = manager.openWindow(u"demo.spec"_s, {}, spec, &err).value(u"windowId"_s).toString();
        const bool ok = !id.isEmpty() && grabRendered(manager.windowFor(u"demo.spec"_s, id), QDir(folder).filePath(u"window.png"_s));
        if (!ok)
            std::fprintf(stderr, "--spec: %s\n", qUtf8Printable(err));
        manager.closeAll();
        return ok ? 0 : 3;
    }
    const QJsonObject r1 = manager.openWindow(u"demo.regex"_s, {}, sampleSettingsSpec(), &err);
    if (r1.isEmpty()) {
        std::fprintf(stderr, "openWindow settings failed: %s\n", qUtf8Printable(err));
        return 3;
    }
    const QJsonObject r2 = manager.openWindow(u"demo.regex"_s, {}, sampleToolSpec(), &err);
    if (r2.isEmpty()) {
        std::fprintf(stderr, "openWindow tool failed: %s\n", qUtf8Printable(err));
        return 3;
    }

    QQuickWindow* w1 = manager.windowFor(u"demo.regex"_s, u"settings"_s);
    QQuickWindow* w2 = manager.windowFor(u"demo.regex"_s, u"tool"_s);
    const bool ok1 = grabRendered(w1, QDir(folder).filePath(u"settings-form.png"_s));
    const bool ok2 = grabRendered(w2, QDir(folder).filePath(u"tool-split.png"_s));

    if (args.contains(u"--collapsed"_s)) {
        if (manager.updateWindow(u"demo.regex"_s, {}, {{u"id"_s, u"tool"_s}, {u"collapsed"_s, true}}, &err).isEmpty()
            || !grabRendered(w2, QDir(folder).filePath(u"collapsed.png"_s)))
            return 4;
    }

    QFile report(QDir(folder).filePath(u"report.json"_s));
    if (report.open(QIODevice::WriteOnly)) {
        report.write(QJsonDocument(QJsonObject {
            {u"style"_s, style},
            {u"dark"_s, dark},
            {u"settingsSaved"_s, ok1},
            {u"toolSaved"_s, ok2},
            {u"settingsDpr"_s, w1 ? w1->devicePixelRatio() : 0.0},
            {u"toolDpr"_s, w2 ? w2->devicePixelRatio() : 0.0},
        }).toJson());
    }
    manager.closeAll();
    return (ok1 && ok2) ? 0 : 4;
}

} // namespace ws::preview
