// --preview-plugins: the 插件 page over made-up plugins.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "DiagnosticLog.h"
#include "Launcher.h"
#include "FileIconProvider.h"
#include "PluginSettings.h"
#include "Settings.h"
#include "SettingsEditor.h"
#include "SettingsSyncFiles.h"
#include "Host.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/Shell.h"
#include "platform/OcrFiles.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QTimer>
#include <QTranslator>

#include <windows.h>
#include <dbt.h>
#include <winioctl.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

// Every value given after `flag`, for a flag that may come more than once.
QStringList valuesAfter(const QStringList& args, QStringView flag)
{
    QStringList values;
    for (qsizetype at = 0; at + 1 < args.size(); ++at) {
        if (args[at] == flag)
            values << args[at + 1];
    }
    return values;
}

} // namespace

bool checkPluginTexts(QQuickWindow* window, const QString& pluginId, const QString& description, const QString& out)
{
    bool ok = true;
    const auto check = [&](bool good, const QString& what) {
        say((good ? u"ok: "_s : u"FAILED: "_s) + what);
        ok = ok && good;
    };
    // The plugin's tile, or its card: the one of the two that folds (`expanded`).
    const std::function<QQuickItem*(QQuickItem*, bool)> itemOf = [&](QQuickItem* item, bool card) -> QQuickItem* {
        if (item->property("pluginId").toString() == pluginId && item->property("report").isValid()
            && item->property("expanded").isValid() == card)
            return item;
        for (QQuickItem* child : item->childItems()) {
            if (QQuickItem* found = itemOf(child, card))
                return found;
        }
        return nullptr;
    };
    // As long as a running plugin's line can be: to set up a service, step by step.
    QString report = u"还差硅基流动的密钥（免费）：① 点“获取密钥”，登录后新建或复制一个 API 密钥；② 粘贴到下面的密钥框，按 Enter，会自动测试。"_s;
    while (report.size() < plugin::Host::kReportText)
        report += u"没填之前不联网，离线的可以先装本地模型。"_s;
    report.truncate(plugin::Host::kReportText);
    const auto speak = [&](QQuickItem* owner) {
        owner->setProperty("report", report);
        owner->setProperty("reportTone", u"warn"_s);
        owner->setProperty("reportActions", QVariantList {QVariantMap {{u"id"_s, u"key"_s}, {u"title"_s, u"获取密钥"_s}},
            QVariantMap {{u"id"_s, u"local"_s}, {u"title"_s, u"打开本地模型"_s}}});
        pump(300);
        settle(window);
    };
    const auto cut = [](const QQuickItem* text) { return !text || text->property("truncated").toBool(); };
    const auto lines = [](const QQuickItem* text) { return text ? text->property("lineCount").toInt() : 0; };

    QQuickItem* tile = itemOf(window->contentItem(), false);
    check(tile, u"the plugin's tile"_s);
    if (!tile)
        return false;
    speak(tile);
    QQuickItem* tileWords = visualNamed(tile, u"pluginDescription"_s);
    QQuickItem* tileReport = visualNamed(tile, u"pluginReportText"_s);
    check(tileWords && cut(tileWords) && tile->property("infoText").toString().contains(description),
        u"a tile cuts a long description short, and its tip says all of it"_s);
    check(tileReport && cut(tileReport) && lines(tileReport) == 2, u"a tile shows two lines of what the plugin says"_s);
    const QString base = out.endsWith(u".png"_s, Qt::CaseInsensitive) ? out.chopped(4) : out;
    check(saveGrab(window, base + u"-tile.png"_s), u"grab the tile"_s);

    // 详情, clicked: the plugin's page.
    QQuickItem* details = visualNamed(window->contentItem(), u"pluginDetails-"_s + pluginId);
    check(details, u"the tile's 详情"_s);
    if (!details)
        return false;
    const QPointF at = details->mapToScene(QPointF(details->width() / 2, details->height() / 2));
    QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
    QCoreApplication::sendEvent(window, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
    QCoreApplication::sendEvent(window, &release);
    pump(200);
    QQuickItem* card = itemOf(window->contentItem(), true);
    check(card && card->property("expanded").toBool(), u"详情 opens the plugin's page"_s);
    if (!card)
        return false;
    card->setProperty("animated", false); // no frames are drawn here to run it
    speak(card);
    QQuickItem* words = visualNamed(card, u"pluginDescription"_s);
    QQuickItem* said = visualNamed(card, u"pluginReportText"_s);
    QQuickItem* command = visualNamed(card, u"pluginKeywordLabel-"_s + pluginId + u"/dict"_s);
    QQuickItem* setting = visualNamed(card, u"pluginSettingTitle-"_s + pluginId + u"/style"_s);
    check(!cut(words) && lines(words) > 1, u"the page says all of what the plugin does (%1 lines)"_s.arg(lines(words)));
    check(!cut(said) && lines(said) > 2, u"... all of what the running plugin says (%1 lines)"_s.arg(lines(said)));
    check(!cut(command), u"... a command's whole name"_s);
    check(!cut(setting), u"... a setting's whole title"_s);
    check(saveGrab(window, out), u"grab %1"_s.arg(out));

    // Its buttons: under a long line, beside a short one.
    QQuickItem* button = visualNamed(card, u"pluginReportAction_key"_s);
    const auto under = [&] { return button && said && button->mapToScene({}).y() >= said->mapToScene(QPointF(0, said->height())).y(); };
    check(under(), u"a long line takes the width, its buttons under it"_s);
    card->setProperty("report", u"正在建立索引：312 / 926 个文件"_s);
    pump(200);
    settle(window);
    check(button && !under(), u"a short one keeps them beside it"_s);

    // As narrow as the settings window gets: the page beside its sidebar.
    window->setWidth(600);
    card->setProperty("report", report);
    pump(300);
    settle(window);
    check(!cut(words) && !cut(said) && !cut(command) && !cut(setting) && under(),
        u"narrow: nothing cut, the buttons under the line (card %1 wide)"_s.arg(card->width()));
    // Names on two lines stay in their rows: clear of the hint under one, and
    // of the boxes above and below the other.
    const QQuickItem* hint = visualNamed(card, u"pluginSettingHint-"_s + pluginId + u"/style"_s);
    const qreal titleEnd = setting ? setting->mapToScene(QPointF(0, setting->height())).y() : 0;
    check(lines(setting) == 2 && hint && titleEnd <= hint->mapToScene({}).y(),
        u"narrow: the setting's title ends above its hint (%1, %2)"_s.arg(titleEnd).arg(hint ? hint->mapToScene({}).y() : -1));
    const QQuickItem* above = visualNamed(card, u"pluginCommandHotkey-"_s + pluginId + u"/main"_s);
    const QQuickItem* below = visualNamed(card, u"pluginCommandHotkey-"_s + pluginId + u"/dict"_s);
    check(lines(command) == 2 && above && below && command->mapToScene({}).y() >= above->mapToScene(QPointF(0, above->height())).y()
            && command->mapToScene(QPointF(0, command->height())).y() <= below->mapToScene({}).y(),
        u"narrow: a command's two lines stay in its row"_s);
    check(saveGrab(window, base + u"-narrow.png"_s), u"grab narrow"_s);

    // Folded again (as the settings search lists it): cut short there, all of it in the tip.
    card->setProperty("expanded", false);
    pump(200);
    settle(window);
    check(cut(words) && card->property("infoText").toString().contains(description),
        u"folded, a cut description is all in the tip"_s);
    return ok;
}

int runPlugins(const QStringList& args)
{
    QTranslator translator;
    applyPreviewLanguage(translator, args);
    const QString out = valueAfter(args, kPluginsFlag);
    const bool dark = args.contains(u"--dark"_s);
    const bool dialog = args.contains(u"--dialog"_s);
    const bool aiPage = valueAfter(args, u"--page") == u"ai"; // the AI 助手 page instead (its plugin switches)
    const bool allow = args.contains(u"--dialog-allow"_s); // the 更新并允许 question instead
    const bool aside = args.contains(u"--dialog-aside"_s); // the question over a folder that is no plugin (GitHub #253)
    const bool manyLogs = args.contains(u"--log-many"_s); // the developer log with lines from more plugins than fit a row of tabs (GitHub #256)
    const bool updatesOnly = args.contains(u"--updates"_s); // the 插件库 tab as the badge leads to it

    say(u"starting (dark %1, dialog %2)"_s.arg(dark).arg(dialog));
    QQmlApplicationEngine engine;
    engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
    Settings settings = Settings::defaults();
    if (aiPage) { // every row on show: the switches above the plugins' ones on
        settings.mcp = true;
        settings.mcpPlugins = true;
    }
    // --keyword-check (GitHub #282): a real catalog over one plugin that
    // starts nothing (its command opens an address), in the preview's own
    // profile, so that what is typed in a card's keyword box is followed to
    // the INI and to the index; told of the settings as App::applyPlugins does.
    const bool keywordCheck = args.contains(u"--keyword-check"_s);
    const QString wordsPlugin = u"test.words"_s;
    std::unique_ptr<plugin::Host> wordsHost;
    if (keywordCheck) {
        const QString folder = Settings::profile() + u"/plugins/"_s + wordsPlugin;
        QDir().mkpath(folder);
        QFile manifest(folder + u"/plugin.json"_s);
        const QJsonObject command {{u"id"_s, u"main"_s}, {u"title"_s, u"翻译"_s}, {u"keyword"_s, QJsonArray {u"tr"_s, u"fy"_s}},
            {u"run"_s, QJsonObject {{u"url"_s, u"https://example.com/?q=%s"_s}}}};
        const QJsonObject plugin {{u"manifest"_s, 1}, {u"id"_s, wordsPlugin}, {u"version"_s, u"1.0.0"_s},
            {u"name"_s, QJsonObject {{u"zh"_s, u"翻译"_s}, {u"en"_s, u"Translate"_s}}}, {u"commands"_s, QJsonArray {command}},
            // A shortcut the plugin holds itself (register_hotkeys, as 窗口置顶's).
            {u"settings"_s, QJsonArray {QJsonObject {{u"key"_s, u"pin"_s}, {u"type"_s, u"hotkey"_s}, {u"title"_s, u"置顶快捷键"_s},
                {u"hint"_s, u"按下后置顶当前窗口"_s}, {u"default"_s, u"Win+Ctrl+Z"_s}}}}};
        if (!manifest.open(QIODevice::WriteOnly) || manifest.write(QJsonDocument(plugin).toJson()) < 0) {
            say(u"#282 keywords: the plugin could not be written"_s);
            return 3;
        }
        manifest.close();
        settings.pluginConfig(wordsPlugin).enabled = true;
        plugin::Host::Options options;
        options.userPluginDir = Settings::profile() + u"/plugins"_s;
        options.version = QStringLiteral(WINSHUN_VERSION);
        wordsHost = std::make_unique<plugin::Host>(options);
        wordsHost->catalog().scan();
        wordsHost->setEnabled(wordsPlugin, true);
    }
    // --slider-check (GitHub #359): the same over one plugin whose numbers
    // have ranges; its card's sliders moved by keys and by the pointer, its
    // boxes typed into, a value sent by the plugin; the INI, what the plugin
    // is told and the card read each time.
    const bool sliderCheck = args.contains(u"--slider-check"_s) && !keywordCheck;
    const QString rangesPlugin = u"test.ranges"_s;
    const QString hiddenOnlyPlugin = u"test.hiddenonly"_s;
    std::unique_ptr<plugin::Host> rangesHost;
    if (sliderCheck) {
        const QString folder = Settings::profile() + u"/plugins/"_s + rangesPlugin;
        QDir().mkpath(folder);
        QFile manifest(folder + u"/plugin.json"_s);
        const QByteArray json = R"({"manifest":1,"id":"test.ranges","name":{"zh":"范围","en":"Ranges"},"version":"1.0.0",
            "commands":[{"id":"main","title":"范围","keyword":"rg","run":{"folder":"C:\\"}}],
            "settings":[
                {"key":"pause","type":"number","title":"停顿多久再翻译","default":400,"min":100,"max":2000,"step":50,"unit":"ms"},
                {"key":"match","type":"number","title":"术语匹配的相似度","default":0.75,"min":0,"max":1,"step":0.05},
                {"key":"edge","type":"number","title":"最后一步短一些","min":5,"max":99,"step":10,"unit":{"zh":"个","en":"items"}},
                {"key":"limit","type":"number","title":"最多列出几项","min":1,"unit":{"zh":"项","en":"items"}},
                {"key":"lines","type":"text","multiline":true,"title":"缩写","hint":"每行一条：缩写 = 换成的文字","default":"cmd = command"},
                {"key":"layout","type":"text","hidden":true,"title":"手势布局","default":"{}"},
                {"key":"service","type":"choice","title":"翻译服务","default":"local",
                    "options":[{"value":"local","title":"本地模型"},{"value":"openai","title":"OpenAI 兼容"}]},
                {"key":"endpoint","type":"text","title":"接口地址","showWhen":{"service":["openai"]}}]})";
        if (!manifest.open(QIODevice::WriteOnly) || manifest.write(json) < 0) {
            say(u"#359 sliders: the plugin could not be written"_s);
            return 3;
        }
        manifest.close();
        // A plugin whose only setting is hidden (0.41.0): its card is one without settings.
        const QString hiddenOnlyFolder = Settings::profile() + u"/plugins/"_s + hiddenOnlyPlugin;
        QDir().mkpath(hiddenOnlyFolder);
        QFile hiddenOnly(hiddenOnlyFolder + u"/plugin.json"_s);
        const QByteArray hiddenJson = R"({"manifest":1,"id":"test.hiddenonly","name":{"zh":"只有隐藏项","en":"Hidden only"},"version":"1.0.0",
            "commands":[{"id":"main","title":"隐藏","keyword":"hd","run":{"folder":"C:\\"}}],
            "settings":[{"key":"layout","type":"text","hidden":true,"title":"手势布局","default":"{}"}]})";
        if (!hiddenOnly.open(QIODevice::WriteOnly) || hiddenOnly.write(hiddenJson) < 0) {
            say(u"hidden setting: the plugin could not be written"_s);
            return 3;
        }
        hiddenOnly.close();
        settings.pluginConfig(rangesPlugin).enabled = true;
        settings.pluginConfig(hiddenOnlyPlugin).enabled = true;
        plugin::Host::Options options;
        options.userPluginDir = Settings::profile() + u"/plugins"_s;
        options.version = QStringLiteral(WINSHUN_VERSION);
        rangesHost = std::make_unique<plugin::Host>(options);
        rangesHost->catalog().scan();
        rangesHost->setEnabled(rangesPlugin, true);
        rangesHost->setEnabled(hiddenOnlyPlugin, true);
    }
    // --text-check: one plugin that starts nothing, with more to say than one
    // line holds in every place a plugin's words go (checkPluginTexts).
    const bool textCheck = args.contains(u"--text-check"_s) && !keywordCheck && !sliderCheck;
    const QString textPlugin = u"test.longtext"_s;
    const QString longDescription = u"lt 翻译整句、ld 离线查词和在线查词：整句是中文或英文时直接推送一行译文；离线词库第一次使用时下载，之后查词不联网。"
        "翻译服务可以选智谱 GLM、硅基流动、DeepL、百度，或本机的“本地模型”插件；密钥存在 Windows 凭据管理器里，不写进设置文件。"
        "Shift+Enter 换成另一种语言。"_s;
    std::unique_ptr<plugin::Host> textHost;
    if (textCheck) {
        const QString folder = Settings::profile() + u"/plugins/"_s + textPlugin;
        QDir().mkpath(folder);
        QFile manifest(folder + u"/plugin.json"_s);
        const auto command = [](const QString& id, const QString& title, const QString& keyword) {
            return QJsonObject {{u"id"_s, id}, {u"title"_s, title}, {u"keyword"_s, keyword}, {u"run"_s, QJsonObject {{u"folder"_s, u"C:\\"_s}}}};
        };
        const auto option = [](const QString& value, const QString& title) { return QJsonObject {{u"value"_s, value}, {u"title"_s, title}}; };
        const QJsonObject plugin {{u"manifest"_s, 1}, {u"id"_s, textPlugin}, {u"version"_s, u"1.0.0"_s}, {u"name"_s, u"长文字"_s},
            {u"description"_s, longDescription},
            {u"commands"_s, QJsonArray {command(u"main"_s, u"翻译"_s, u"lt"_s), command(u"dict"_s, u"English and Japanese dictionary"_s, u"ld"_s)}},
            {u"settings"_s, QJsonArray {QJsonObject {{u"key"_s, u"style"_s}, {u"type"_s, u"choice"_s}, {u"default"_s, u"a"_s},
                {u"title"_s, u"Also look the word up online when the offline dictionaries have nothing"_s},
                {u"hint"_s, u"查不到时才联网"_s},
                {u"options"_s, QJsonArray {option(u"a"_s, u"直译（逐句对照）"_s), option(u"b"_s, u"意译（读起来像母语写的）"_s)}}}}}};
        if (!manifest.open(QIODevice::WriteOnly) || manifest.write(QJsonDocument(plugin).toJson()) < 0) {
            say(u"text check: the plugin could not be written"_s);
            return 3;
        }
        manifest.close();
        settings.pluginConfig(textPlugin).enabled = true;
        plugin::Host::Options options;
        options.userPluginDir = Settings::profile() + u"/plugins"_s;
        options.version = QStringLiteral(WINSHUN_VERSION);
        textHost = std::make_unique<plugin::Host>(options);
        textHost->catalog().scan();
        textHost->setEnabled(textPlugin, true);
    }
    // --real <id>[,<id>…]: Win顺's own plugins as built beside this program
    // (library-plugins\<id>), copied into the preview's profile and run by a
    // real host: their cards with what the plugins themselves say
    // (winshun/status), the first one opened. A plugin that starts lazily
    // shows no line (nothing starts it here). Before they start:
    // --plugin-setting <id>/<key>=<value> sets one of their settings (a
    // port of its own, say, beside a Win顺 that runs); --plugin-file
    // <id>/<path>=<bytes> puts a file of that size into its data folder,
    // sparse (a model that counts as downloaded and is never loaded), or
    // whole with a "!" after the size (what counts the room it takes).
    // --open-choice <key>: that choice's menu open on the first one's card.
    const QStringList realIds = valueAfter(args, u"--real").split(u',', Qt::SkipEmptyParts);
    std::unique_ptr<plugin::Host> realHost;
    if (!realIds.isEmpty() && !keywordCheck && !sliderCheck && !textCheck) {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QString userDir = Settings::profile() + u"/plugins"_s;
        for (const QString& id : realIds) {
            const QString from = appDir + u"/library-plugins/"_s + id;
            if (!QFileInfo(from).isDir()) {
                say(u"--real: no %1"_s.arg(QDir::toNativeSeparators(from)));
                return 3;
            }
            QDirIterator files(from, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const QString file = files.next();
                const QString to = userDir + u'/' + id + u'/' + QDir(from).relativeFilePath(file);
                QDir().mkpath(QFileInfo(to).absolutePath());
                if (!QFile::copy(file, to)) {
                    say(u"--real: %1 could not be copied"_s.arg(QDir::toNativeSeparators(file)));
                    return 3;
                }
            }
            settings.pluginConfig(id).enabled = true;
        }
        for (const QString& set : valuesAfter(args, u"--plugin-setting"_s)) {
            const qsizetype slash = set.indexOf(u'/');
            const qsizetype equals = set.indexOf(u'=', slash);
            if (slash > 0 && equals > slash)
                settings.pluginConfig(set.left(slash)).settings.push_back({set.mid(slash + 1, equals - slash - 1), set.mid(equals + 1)});
        }
        plugin::Host::Options options;
        options.userPluginDir = userDir;
        options.runnerExe = QDir::toNativeSeparators(appDir + u"/WinShunPluginHost.exe"_s);
        options.appDir = QDir::toNativeSeparators(appDir);
        options.logPath = Settings::profile() + u"/plugins.log"_s;
        options.version = QStringLiteral(WINSHUN_VERSION);
        realHost = std::make_unique<plugin::Host>(options);
        for (const QString& put : valuesAfter(args, u"--plugin-file"_s)) {
            const qsizetype slash = put.indexOf(u'/');
            const qsizetype equals = put.lastIndexOf(u'=');
            if (slash <= 0 || equals <= slash)
                continue;
            const QString file = QDir(realHost->dataDir(put.left(slash))).filePath(put.mid(slash + 1, equals - slash - 1));
            QString size = put.mid(equals + 1);
            const bool whole = size.endsWith(u'!');
            if (whole)
                size.chop(1);
            QDir().mkpath(QFileInfo(file).absolutePath());
            const HANDLE handle = ::CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(file).utf16()),
                GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE) {
                say(u"--plugin-file: %1 could not be made"_s.arg(QDir::toNativeSeparators(file)));
                return 3;
            }
            DWORD returned = 0;
            if (!whole)
                ::DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
            LARGE_INTEGER end {};
            end.QuadPart = size.toLongLong();
            ::SetFilePointerEx(handle, end, nullptr, FILE_BEGIN);
            ::SetEndOfFile(handle);
            if (whole) { // its clusters written, as a download leaves them
                const std::vector<char> zeros(1 << 20);
                LARGE_INTEGER start {};
                ::SetFilePointerEx(handle, start, nullptr, FILE_BEGIN);
                for (long long left = end.QuadPart; left > 0; left -= static_cast<long long>(zeros.size())) {
                    DWORD wrote = 0;
                    ::WriteFile(handle, zeros.data(), static_cast<DWORD>(std::min<long long>(left, zeros.size())), &wrote, nullptr);
                }
            }
            ::CloseHandle(handle);
        }
        realHost->catalog().scan();
        for (const plugin::Entry& e : realHost->catalog().entries())
            realHost->setEnabled(e.id, realIds.contains(e.id));
    }
    auto* editor = new SettingsEditor(settings, u"software"_s, &engine);
    // The plugins' own texts in the asked language too (--real's manifests).
    editor->plugins()->setLocale(args.contains(u"--english"_s) ? u"en"_s
            : args.contains(u"--russian"_s)                    ? u"ru"_s
                                                                : u"zh"_s);
    if (realHost) {
        // The settings as App::applyPlugins tells the host: the INI's.
        const auto tell = [&realHost](const Settings& now) {
            for (const plugin::Entry& e : realHost->catalog().entries()) {
                const PluginConfig* c = now.plugin(e.id);
                if (e.manifest && c)
                    realHost->setPluginSettings(e.id, plugin::secrets::settingsOf(e.id, *e.manifest, c->settings));
            }
        };
        tell(settings);
        editor->plugins()->setHost(realHost.get());
        editor->plugins()->setActive(true); // the page on show: the cards follow the plugins' lines
        QObject::connect(editor, &SettingsEditor::edited, realHost.get(), tell);
    } else if (keywordCheck) {
        editor->plugins()->setHost(wordsHost.get());
        QObject::connect(editor, &SettingsEditor::edited, wordsHost.get(), [&wordsHost](const Settings& now) {
            wordsHost->setKeywordOverrides(PluginSettings::keywordOverrides(now.plugins));
        });
    } else if (sliderCheck) {
        // The settings as App::applyPlugins tells the host: the INI's, fitted.
        const auto tell = [&rangesHost, rangesPlugin](const Settings& now) {
            const plugin::Entry* e = rangesHost->catalog().find(rangesPlugin);
            const PluginConfig* c = now.plugin(rangesPlugin);
            if (e && e->manifest)
                rangesHost->setPluginSettings(rangesPlugin,
                    plugin::secrets::settingsOf(rangesPlugin, *e->manifest, c ? c->settings : QList<std::pair<QString, QString>>()));
        };
        tell(settings);
        editor->plugins()->setHost(rangesHost.get());
        QObject::connect(editor, &SettingsEditor::edited, rangesHost.get(), tell);
    } else if (textCheck) {
        editor->plugins()->setHost(textHost.get());
    } else {
        editor->plugins()->loadPreview(args.contains(u"--elevated"_s), manyLogs ? 8 : 2, args.contains(u"--host-normal"_s)); // the `elevated` shield and the restart note
    }
    if (updatesOnly)
        editor->plugins()->gallery()->setUpdatesOnly(true);
    if (aiPage)
        editor->setMcpStatus(u"已连接：Claude Desktop（12 次调用）"_s);
    say(u"loading the page"_s);

    QQmlComponent component(&engine, u"WinShun"_s, u"PluginsPreview"_s);
    QObject* object = component.createWithInitialProperties({
        {u"plugins"_s, QVariant::fromValue(editor->plugins())},
        {u"editor"_s, QVariant::fromValue(editor)},
        {u"dialogShown"_s, dialog},
        {u"allowShown"_s, allow},
        {u"asideShown"_s, aside},
        {u"aiPage"_s, aiPage},
        {u"opened"_s, args.contains(u"--open"_s)},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        say(component.errorString());
        delete object;
        return 3;
    }
    QTimer watchdog;
    armWatchdog(watchdog, 60);
    showOffScreen(window);
    if (const int width = valueAfter(args, u"--width").toInt(); width > 0 && width >= window->minimumWidth())
        window->resize(width, window->height()); // narrower than usual, down to the window's least
    settle(window);
    say(u"showing %1x%2"_s.arg(window->width()).arg(window->height()));
    pump(500); // the bindings settle (sizes, the asynchronous icons)
    if (realHost) {
        // What the first one says of itself, once it has settled.
        const QString first = realIds.front();
        QElapsedTimer waited;
        waited.start();
        while (!realHost->state(first).report && waited.elapsed() < 20000)
            pump(100);
        pump(1500);
        const auto report = realHost->state(first).report;
        say(u"--real %1: %2"_s.arg(first, report ? report->text : u"NO LINE"_s));
        if (QQuickItem* section = visualNamed(window->contentItem(), u"pluginsSection"_s))
            QMetaObject::invokeMethod(section, "expand", Q_ARG(QVariant, QVariant(first)));
        pump(300);
        settle(window);
        bool ok = report.has_value();
        if (const QString key = valueAfter(args, u"--open-choice"); !key.isEmpty()) {
            QQuickItem* button = visualNamed(window->contentItem(), u"pluginChoice-%1/%2"_s.arg(first, key));
            if (button) {
                const QPointF at = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
                QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
                QCoreApplication::sendEvent(window, &press);
                QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
                QCoreApplication::sendEvent(window, &release);
                pump(300);
                // The menu may run past the page: the window grows to hold it.
                qreal bottom = window->height();
                for (QQuickItem* o : window->contentItem()->childItems()) {
                    if (QString::fromLatin1(o->metaObject()->className()).startsWith(u"DropMenu") && o->property("open").toBool())
                        bottom = std::max(bottom, o->mapToScene(QPointF(0, o->height())).y() + 24);
                }
                window->setHeight(static_cast<int>(std::ceil(bottom)));
                pump(200);
                settle(window);
            }
            say(u"--open-choice %1: %2"_s.arg(key, button ? u"opened"_s : u"NO BUTTON"_s));
            ok = ok && button;
        }
        ok = saveGrab(window, out) && ok;
        realHost->shutdown(false);
        return finish(window, ok);
    }
    if (textCheck)
        return finish(window, checkPluginTexts(window, textPlugin, longDescription, out));
    // --filter <words>: the 插件库 filtered by them, as a link to one plugin
    // leaves it (a chat report, 2026-11-27: "44 个插件" over one tile, and
    // nothing to say why). The row says how many are listed, the box has an
    // x, and a click on it lists them all again.
    if (const QString words = valueAfter(args, u"--filter"); !words.isEmpty()) {
        PluginGallery* gallery = editor->plugins()->gallery();
        gallery->setFilter(words);
        pump(300);
        settle(window);
        const std::function<QQuickItem*(QQuickItem*)> shownClear = [&](QQuickItem* item) -> QQuickItem* {
            if (item->objectName() == u"inputClear" && item->isVisible())
                return item;
            for (QQuickItem* child : item->childItems()) {
                if (QQuickItem* found = shownClear(child))
                    return found;
            }
            return nullptr;
        };
        QQuickItem* clear = shownClear(window->contentItem());
        bool ok = clear != nullptr && gallery->shownCount() < gallery->count();
        say(u"filter \"%1\": %2 of %3 listed, the x %4"_s.arg(words).arg(gallery->shownCount()).arg(gallery->count())
                .arg(clear ? u"shown"_s : u"NOT shown"_s));
        ok = saveGrab(window, out) && ok;
        if (clear) {
            const QPointF at = clear->mapToScene(QPointF(clear->width() / 2, clear->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &release);
            pump(200);
            const bool emptied = gallery->filter().isEmpty() && gallery->shownCount() == gallery->count() && !shownClear(window->contentItem());
            say(u"the x clicked: %1"_s.arg(emptied ? u"all listed again"_s : u"NOT emptied"_s));
            ok = ok && emptied;
        }
        return finish(window, ok);
    }
    // A menu open (DropMenu): 添加插件's ("add"), or the "…" of the first card
    // ("card"), whose entries run over the cards below it. Each lives on the
    // window's content item (the cards' are not QObject children of the
    // window: a Repeater's delegates have no QObject parent).
    if (const QString menu = valueAfter(args, u"--menu"); !menu.isEmpty()) {
        if (menu == u"card") { // the first plugin opened: its card, with the "…", in place of the tiles
            if (QQuickItem* section = visualNamed(window->contentItem(), u"pluginsSection"_s))
                QMetaObject::invokeMethod(section, "expandAt", Q_ARG(QVariant, QVariant(0)));
            pump(300);
            settle(window);
        }
        QObject* chosen = nullptr;
        for (QQuickItem* o : window->contentItem()->childItems()) {
            if (!QString::fromLatin1(o->metaObject()->className()).startsWith(u"DropMenu"))
                continue;
            // 添加插件's drops from a button with that text; a card's from a "…".
            const auto* anchor = o->property("anchor").value<QObject*>();
            const bool add = anchor && !anchor->property("text").toString().isEmpty();
            if (!chosen && (menu == u"add" ? add : !add))
                chosen = o;
        }
        if (!chosen) {
            say(u"no menu %1"_s.arg(menu));
            return finish(window, false);
        }
        // Opened by clicks on its button, as a user does: open, closed again
        // (what a button opened, a second click closes), open for the picture.
        auto* anchor = qobject_cast<QQuickItem*>(chosen->property("anchor").value<QObject*>());
        const QPointF at = anchor->mapToScene(QPointF(anchor->width() / 2, anchor->height() / 2));
        const auto click = [&] {
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &release);
            pump(100);
            return chosen->property("open").toBool();
        };
        const bool first = click();
        const bool second = click();
        const bool third = click();
        say(u"clicks on the button: %1, %2, %3"_s.arg(first ? u"open"_s : u"closed"_s,
                                                       second ? u"open"_s : u"closed"_s,
                                                       third ? u"open"_s : u"closed"_s));
        if (!first || second || !third)
            return finish(window, false);
    }
    // --pointer-at <x>,<y>: the pointer put there (the page's own units) before
    // the picture is taken, never pressed: what the page looks like under it.
    if (const QStringList at = valueAfter(args, u"--pointer-at").split(u','); at.size() == 2) {
        const QPointF where(at[0].toDouble(), at[1].toDouble());
        QMouseEvent move(QEvent::MouseMove, where, window->mapToGlobal(where), Qt::NoButton, {}, {});
        QCoreApplication::sendEvent(window, &move);
        pump(400); // what follows a pointer (a tip's delay) has come
        say(u"pointer at %1,%2"_s.arg(where.x()).arg(where.y()));
    }
    // --homepage-check (GitHub #248): the library's entries offer 主页 where
    // the list gives an address of the web, and not where it gives none; its
    // tip would name where it leads; it is faint until the pointer is on it.
    // Found by name: the tree (--tree) stops a level above it. The pointer is
    // put over one and never pressed: pressed, it opens the browser.
    bool homepages = true;
    if (args.contains(u"--homepage-check"_s)) {
        const QStringList ids {u"lingcore.translate"_s, u"lingcore.kill"_s, u"lingcore.todo"_s, u"lingcore.clock"_s,
            u"winshun.bookmarks"_s, u"lingcore.clips"_s, u"lingcore.weather"_s, u"lingcore.timer"_s, u"lingcore.notes"_s};
        // PluginGallery::loadPreview gives the first none, the second one that is not an address of the web.
        const QStringList without {u"lingcore.clips"_s, u"lingcore.timer"_s};
        QStringList wrong;
        for (const QString& id : ids) {
            QQuickItem* button = visualNamed(window->contentItem(), u"pluginHomepage-"_s + id);
            if (!button)
                wrong.append(id + u": no button"_s);
            else if (button->isVisible() != !without.contains(id))
                wrong.append(id + (button->isVisible() ? u": shown without an address"_s : u": not shown"_s));
        }
        QQuickItem* button = visualNamed(window->contentItem(), u"pluginHomepage-winshun.bookmarks"_s);
        QString host;
        qreal faint = -1;
        qreal lit = -1;
        QString surfaceHovered = u"not found"_s;
        if (button) {
            for (QQuickItem* item = button; item && host.isEmpty(); item = item->parentItem())
                host = item->property("homepageHost").toString();
            faint = button->opacity();
            const QPointF at = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
            QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, {}, {});
            QCoreApplication::sendEvent(window, &move);
            pump(100);
            lit = button->opacity();
            // Told, not judged: whether the button's own surface took the
            // pointer too (its fill under the pointer is the style's to draw).
            for (QQuickItem* child : button->childItems()) {
                if (QString::fromLatin1(child->metaObject()->className()).startsWith(u"Hook"))
                    surfaceHovered = child->property("hovered").toBool() ? u"yes"_s : u"no"_s;
            }
        }
        homepages = wrong.isEmpty() && host == u"github.com" && qAbs(faint - 0.55) < 0.01 && qAbs(lit - 1) < 0.01;
        say(u"#248 主页: %1 of %2 entries as they should be%3; the tip's host '%4'; opacity %5, with the pointer on it %6: %7"_s
                .arg(ids.size() - wrong.size()).arg(ids.size())
                .arg(wrong.isEmpty() ? QString() : u" ("_s + wrong.join(u"; "_s) + u')')
                .arg(host).arg(faint).arg(lit).arg(homepages ? u"passed"_s : u"FAILED"_s));
        say(u"#248 主页: the button's own surface hovered under that pointer: %1"_s.arg(surfaceHovered));
        if (!homepages)
            qWarning("plugin homepage check failed");
    }
    // --keyword-check (GitHub #282): typed into the card's own box and left,
    // as a user does; each time the box, 默认, the note under the box, the
    // INI and the catalog's index are read.
    bool keywords = true;
    if (keywordCheck) {
        const QString key = wordsPlugin + u"/main"_s;
        // A real catalog makes its card fold as on the screen, and offscreen
        // no frames run that: its height lagged what the checks add to it
        // (the picture cut off under the shortcut's row).
        for (QQuickItem* i = visualNamed(window->contentItem(), u"pluginVersion"_s); i; i = i->parentItem()) {
            if (i->property("pluginId").toString() == wordsPlugin) {
                i->setProperty("animated", false);
                break;
            }
        }
        if (QQuickItem* section = visualNamed(window->contentItem(), u"pluginsSection"_s))
            QMetaObject::invokeMethod(section, "expand", Q_ARG(QVariant, wordsPlugin));
        pump(600); // the card opens
        struct Seen {
            QString box;
            bool marked = false; // the box's error mark
            bool reset = false; // 默认 on show
            QString note; // why it was not taken, under the box
            QVariant kept; // the INI's Keyword.main; invalid: none
            QStringList inUse; // the catalog's
        };
        const auto look = [&]() -> std::optional<Seen> {
            QQuickItem* box = visualNamed(window->contentItem(), u"pluginKeyword-"_s + key);
            QQuickItem* reset = visualNamed(window->contentItem(), u"pluginKeywordReset-"_s + key);
            QQuickItem* note = visualNamed(window->contentItem(), u"pluginKeywordRejected-"_s + key);
            if (!box || !reset || !note)
                return std::nullopt;
            const QSettings ini(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s);
            return Seen {box->property("text").toString(), box->property("error").toBool(), reset->isVisible(),
                note->isVisible() ? note->property("text").toString() : QString(),
                ini.value(u"Plugin."_s + wordsPlugin + u"/Keyword.main"_s), wordsHost->catalog().keywordsOf(wordsPlugin, u"main")};
        };
        const auto type = [&](const QString& text) {
            if (QQuickItem* box = visualNamed(window->contentItem(), u"pluginKeyword-"_s + key)) {
                box->setProperty("text", text);
                QMetaObject::invokeMethod(box, "editingFinished"); // the focus left it
            }
            pump(200);
            return look();
        };
        const auto expect = [&](const char* what, const std::optional<Seen>& seen, const QString& box, bool marked, bool reset,
                                bool noted, const QVariant& kept, const QStringList& inUse) {
            const bool ok = seen && seen->box == box && seen->marked == marked && seen->reset == reset && seen->note.isEmpty() != noted
                && seen->kept == kept && seen->kept.isValid() == kept.isValid() && seen->inUse == inUse;
            say(u"#282 keywords, %1: box [%2] marked %3, reset %4, note [%5], INI %6, in use [%7]: %8"_s
                    .arg(QString::fromUtf8(what), seen ? seen->box : u"?"_s)
                    .arg(seen && seen->marked)
                    .arg(seen && seen->reset)
                    .arg(seen ? seen->note : QString(), seen && seen->kept.isValid() ? u'[' + seen->kept.toString() + u']' : u"none"_s,
                        seen ? seen->inUse.join(u", "_s) : QString(), ok ? u"passed"_s : u"FAILED"_s));
            keywords = keywords && ok;
        };
        const QStringList own {u"tr"_s, u"fy"_s};
        const QString quoted = u"tr \"x\""_s;
        expect("as installed", look(), u"tr fy"_s, false, false, false, {}, own);
        expect("two words", type(u" try\u3000FY "_s), u"try FY"_s, false, true, false, u"try FY"_s, {u"try"_s, u"FY"_s});
        expect("a quote", type(quoted), quoted, true, true, true, u"try FY"_s, {u"try"_s, u"FY"_s});
        expect("the plugin's own again", type(u"TR  fy"_s), u"tr fy"_s, false, false, false, {}, own);
        expect("none", type(QString()), QString(), false, true, false, QString(), {});
        if (QQuickItem* reset = visualNamed(window->contentItem(), u"pluginKeywordReset-"_s + key))
            QMetaObject::invokeMethod(reset, "clicked");
        pump(200);
        expect("reset", look(), u"tr fy"_s, false, false, false, {}, own);
        // The command's own shortcut (GitHub #466), recorded on the card:
        // the INI's Hotkey.main, the recorder (made again with the rows),
        // where it stands by the keyword's box, and why it does not work
        // (App's to say: setCommandHotkeyErrors) under the row.
        {
            const auto recorder = [&] { return visualNamed(window->contentItem(), u"pluginCommandHotkey-"_s + key); };
            const auto kept = [&] {
                const QSettings ini(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s);
                return ini.value(u"Plugin."_s + wordsPlugin + u"/Hotkey.main"_s);
            };
            const auto record = [&](const QString& keys) {
                if (QQuickItem* r = recorder())
                    QMetaObject::invokeMethod(r, "recorded", Q_ARG(QString, keys));
                pump(200);
            };
            const auto check = [&](const char* what, const QString& keys, const QString& why) {
                QQuickItem* r = recorder();
                QQuickItem* box = visualNamed(window->contentItem(), u"pluginKeyword-"_s + key);
                QQuickItem* note = visualNamed(window->contentItem(), u"pluginCommandHotkeyError-"_s + key);
                const QRectF at = r ? r->mapRectToScene(QRectF(0, 0, r->width(), r->height())) : QRectF();
                const QRectF by = box ? box->mapRectToScene(QRectF(0, 0, box->width(), box->height())) : QRectF();
                // Beside the box on its line, clear of it, or under it from the box's left edge.
                const bool beside = at.top() == by.top() && at.height() == by.height() && at.left() >= by.right() + 12;
                const bool under = at.top() >= by.bottom() + 6 && at.left() == by.left();
                const QVariant ini = kept();
                const QString said = note && note->isVisible() ? note->property("text").toString() : QString();
                const bool ok = r && box && note && r->property("hotkey").toString() == keys && ini.isValid() != keys.isEmpty()
                    && ini.toString() == keys && (beside || under) && by.width() >= 120 && said == why;
                say(u"#466 command shortcut, %1: recorder [%2] %3 (%4x%5 at %6,%7; box to %8), INI %9, note [%10]: %11"_s
                        .arg(QString::fromUtf8(what), r ? r->property("hotkey").toString() : u"?"_s, beside ? u"beside"_s : under ? u"under"_s : u"astray"_s)
                        .arg(at.width()).arg(at.height()).arg(at.left()).arg(at.top()).arg(by.right())
                        .arg(ini.isValid() ? u'[' + ini.toString() + u']' : u"none"_s, said, ok ? u"passed"_s : u"FAILED"_s));
                keywords = keywords && ok;
            };
            const QString taken = u"“Ctrl+Alt+B” 已被其他程序或系统占用，请换一个。"_s;
            check("as installed", QString(), QString());
            record(u"Ctrl+Alt+B"_s);
            check("recorded", u"Ctrl+Alt+B"_s, QString());
            editor->plugins()->setCommandHotkeyErrors({{key, taken}});
            pump(200);
            check("refused by Windows", u"Ctrl+Alt+B"_s, taken);
            record(QString()); // Backspace while recording
            check("cleared", QString(), QString());
            editor->plugins()->setCommandHotkeyErrors({});
            record(u"Ctrl+Alt+Shift+F12"_s); // the longest a chord gets, for the picture
            check("the longest chord", u"Ctrl+Alt+Shift+F12"_s, QString());
        }
        // A command whose shortcut the plugin keeps itself (the screenshot's,
        // setOwnShortcuts): that one is shown and takes no recording; the keys
        // recorded on the card above stay, on a line of their own that clears
        // them.
        {
            editor->plugins()->setOwnShortcuts({{wordsPlugin, {{u"main"_s, u"Ctrl+1"_s}}}});
            pump(200);
            const auto part = [&](const QString& name) { return visualNamed(window->contentItem(), name + key); };
            const auto check = [&](const char* what, bool other) {
                QQuickItem* r = part(u"pluginCommandHotkey-"_s);
                QQuickItem* old = part(u"pluginCommandOtherHotkey-"_s);
                if (r)
                    r->forceActiveFocus();
                const bool ok = r && old && r->property("hotkey").toString() == u"Ctrl+1" && r->property("opensElsewhere").toBool()
                    && !r->property("recording").toBool() && !editor->plugins()->recordingHotkey() && old->isVisible() == other;
                say(u"the plugin's own shortcut, %1: box [%2], recording %3, the other keys' line %4: %5"_s
                        .arg(QString::fromUtf8(what), r ? r->property("hotkey").toString() : u"?"_s,
                            r && r->property("recording").toBool() ? u"yes"_s : u"no"_s,
                            old && old->isVisible() ? u"shown"_s : u"gone"_s, ok ? u"passed"_s : u"FAILED"_s));
                keywords = keywords && ok;
            };
            check("with other keys recorded before", true);
            keywords = saveGrab(window, out + u"-own.png"_s) && keywords;
            if (QQuickItem* clear = part(u"pluginCommandOtherHotkeyClear-"_s))
                QMetaObject::invokeMethod(clear, "clicked");
            pump(200);
            check("those cleared", false);
            editor->plugins()->setOwnShortcuts({});
            pump(200);
        }
        // A shortcut of its own setting Windows would not give the plugin
        // (GitHub #518; App's to say: setSettingHotkeyErrors): why, in red
        // under the recorder, the hint under that, all inside the row.
        {
            const QString taken = u"“Win+Ctrl+Z” 已被其他程序或系统占用，请换一个。"_s;
            const auto check = [&](const char* what, const QString& why) {
                QQuickItem* r = visualNamed(window->contentItem(), u"pluginSettingHotkey-"_s + wordsPlugin + u"/pin"_s);
                QQuickItem* note = visualNamed(window->contentItem(), u"pluginSettingError-"_s + wordsPlugin + u"/pin"_s);
                QQuickItem* row = note ? note->parentItem() : nullptr;
                const auto scene = [](QQuickItem* i) { return i ? i->mapRectToScene(QRectF(0, 0, i->width(), i->height())) : QRectF(); };
                const QRectF at = scene(r), said = scene(note), in = scene(row);
                const QString text = note && note->isVisible() ? note->property("text").toString() : QString();
                const bool placed = why.isEmpty() || (said.top() >= at.bottom() + 3.5 && said.bottom() <= in.bottom() - 4
                                                         && said.left() == in.left() && said.width() == in.width());
                const bool ok = r && note && r->property("hotkey").toString() == u"Win+Ctrl+Z" && text == why && placed;
                say(u"#518 setting shortcut, %1: recorder [%2], note [%3] (%4 to %5 under the recorder's %6, row to %7): %8"_s
                        .arg(QString::fromUtf8(what), r ? r->property("hotkey").toString() : u"?"_s, text)
                        .arg(said.top()).arg(said.bottom()).arg(at.bottom()).arg(in.bottom()).arg(ok ? u"passed"_s : u"FAILED"_s));
                keywords = keywords && ok;
            };
            check("as installed", QString());
            editor->plugins()->setSettingHotkeyErrors({{wordsPlugin + u"/win+ctrl+z"_s, taken}});
            pump(200);
            check("refused by Windows", taken);
            editor->plugins()->setSettingHotkeyErrors({{wordsPlugin + u"/win+ctrl+x"_s, taken}});
            pump(200);
            check("another key refused", QString());
            editor->plugins()->setSettingHotkeyErrors({{wordsPlugin + u"/win+ctrl+z"_s, taken}}); // in the picture
            pump(200);
        }
        expect("for the picture", type(quoted), quoted, true, false, true, {}, own);
        if (!keywords)
            qWarning("plugin keyword check failed");
    }
    // --slider-check (GitHub #359): keys on a slider (its focus kept while
    // the card is rebuilt under it), a held key saved once, the box typed
    // into, the pointer dragging, a value the plugin sends, a plain box with
    // only a minimum; each time the box, the slider, the INI and what the
    // plugin is told.
    bool sliders = true;
    if (sliderCheck) {
        if (QQuickItem* section = visualNamed(window->contentItem(), u"pluginsSection"_s))
            QMetaObject::invokeMethod(section, "expand", Q_ARG(QVariant, rangesPlugin));
        pump(600); // the card opens
        int edits = 0;
        QObject::connect(editor, &SettingsEditor::edited, editor, [&edits] { ++edits; });
        const auto control = [&](const QString& key) { return visualNamed(window->contentItem(), u"pluginSlider-"_s + rangesPlugin + u'/' + key); };
        const auto part = [&](const QString& key, const QString& name) -> QQuickItem* {
            QQuickItem* c = control(key);
            return c ? visualNamed(c, name) : nullptr;
        };
        const auto ini = [&](const QString& key) {
            const QSettings file(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s);
            return file.value(u"Plugin."_s + rangesPlugin + u"/Setting."_s + key);
        };
        const auto check = [&](const char* what, const QString& key, const QString& box, double slider, const QVariant& kept, double told,
                               bool focused) {
            QQuickItem* b = part(key, u"settingSliderValue"_s);
            QQuickItem* s = part(key, u"settingSlider"_s);
            const QVariant k = ini(key);
            const QJsonValue t = rangesHost->pluginSettings(rangesPlugin).value(key);
            const bool ok = b && s && b->property("text").toString() == box && qFuzzyCompare(s->property("value").toDouble(), slider)
                && k.isValid() == kept.isValid() && (!kept.isValid() || k.toString() == kept.toString()) && t.isDouble()
                && qFuzzyCompare(t.toDouble(), told) && s->hasActiveFocus() == focused;
            say(u"#359 sliders, %1 (%2): box [%3] slider %4, INI %5, told %6, focus %7: %8"_s
                    .arg(QString::fromUtf8(what), key, b ? b->property("text").toString() : u"?"_s)
                    .arg(s ? s->property("value").toDouble() : -1)
                    .arg(k.isValid() ? u'[' + k.toString() + u']' : u"none"_s)
                    .arg(t.toDouble())
                    .arg(s && s->hasActiveFocus())
                    .arg(ok ? u"passed"_s : u"FAILED"_s));
            sliders = sliders && ok;
        };
        const auto key = [&](int code, int repeats = 0) {
            // Held: Qt's repeats, each after a release that says it is one.
            QKeyEvent press(QEvent::KeyPress, code, {});
            QCoreApplication::sendEvent(window, &press);
            for (int i = 0; i < repeats; ++i) {
                QKeyEvent up(QEvent::KeyRelease, code, {}, QString(), true);
                QKeyEvent down(QEvent::KeyPress, code, {}, QString(), true);
                QCoreApplication::sendEvent(window, &up);
                QCoreApplication::sendEvent(window, &down);
            }
            QKeyEvent release(QEvent::KeyRelease, code, {});
            QCoreApplication::sendEvent(window, &release);
            pump(120);
        };
        const auto focus = [&](const QString& key) {
            if (QQuickItem* s = part(key, u"settingSlider"_s))
                s->forceActiveFocus(Qt::TabFocusReason);
            pump(60);
        };
        const auto unfocus = [&] { // the root has the focus already: the focused one gives it up
            if (QQuickItem* focused = window->activeFocusItem(); focused && focused != window->contentItem())
                focused->setFocus(false);
            pump(60);
        };
        const auto type = [&](const QString& name, const QString& text) {
            if (QQuickItem* b = name.contains(u'/') ? visualNamed(window->contentItem(), name) : part(name, u"settingSliderValue"_s)) {
                b->setProperty("text", text);
                QMetaObject::invokeMethod(b, "editingFinished"); // Enter, or the focus left it
            }
            pump(150);
        };
        QQuickItem* pause = control(u"pause"_s);
        check("as installed", u"pause"_s, u"400"_s, 400, {}, 400, false);
        const bool unitShown = pause && pause->property("unit").toString() == u"ms" && pause->property("hasUnit").toBool();
        say(u"#359 sliders: the unit after the box: %1"_s.arg(unitShown ? u"passed"_s : u"FAILED"_s));
        sliders = sliders && unitShown;
        // Down the card the tracks start and end together, and the boxes
        // (the plain number's too) end together, whatever their units.
        settle(window); // laid out only with a frame
        {
            const auto left = [](QQuickItem* i) { return i ? i->mapToScene({0, 0}).x() : -1.0; };
            const auto right = [](QQuickItem* i) { return i ? i->mapToScene({i->width(), 0}).x() : -1.0; };
            QQuickItem* tracks[] = {part(u"pause"_s, u"settingSlider"_s), part(u"match"_s, u"settingSlider"_s), part(u"edge"_s, u"settingSlider"_s)};
            QQuickItem* boxes[] = {part(u"pause"_s, u"settingSliderValue"_s), part(u"match"_s, u"settingSliderValue"_s),
                                   part(u"edge"_s, u"settingSliderValue"_s), visualNamed(window->contentItem(), u"pluginSetting-"_s + rangesPlugin + u"/limit"_s)};
            bool lined = true;
            for (QQuickItem* t : tracks)
                lined = lined && t && qFuzzyCompare(left(t), left(tracks[0])) && qFuzzyCompare(right(t), right(tracks[0]));
            for (QQuickItem* b : boxes)
                lined = lined && b && qFuzzyCompare(right(b), right(boxes[0]));
            say(u"#359 sliders: tracks from %1 to %2, boxes to %3 and %4: %5"_s.arg(left(tracks[0])).arg(right(tracks[0]))
                    .arg(right(boxes[0])).arg(right(boxes[3])).arg(lined ? u"lined up, passed"_s : u"FAILED"_s));
            sliders = sliders && lined;
        }
        focus(u"pause"_s);
        key(Qt::Key_Right);
        check("→", u"pause"_s, u"450"_s, 450, u"450"_s, 450, true);
        key(Qt::Key_Right);
        check("→ again, the focus kept", u"pause"_s, u"500"_s, 500, u"500"_s, 500, true);
        key(Qt::Key_PageUp);
        check("PageUp: a tenth, in steps", u"pause"_s, u"700"_s, 700, u"700"_s, 700, true);
        key(Qt::Key_End);
        check("End", u"pause"_s, u"2000"_s, 2000, u"2000"_s, 2000, true);
        key(Qt::Key_Home);
        check("Home", u"pause"_s, u"100"_s, 100, u"100"_s, 100, true);
        key(Qt::Key_Up);
        check("↑", u"pause"_s, u"150"_s, 150, u"150"_s, 150, true);
        key(Qt::Key_Down);
        check("↓", u"pause"_s, u"100"_s, 100, u"100"_s, 100, true);
        const int before = edits;
        key(Qt::Key_Right, 3);
        check("→ held, four steps", u"pause"_s, u"300"_s, 300, u"300"_s, 300, true);
        say(u"#359 sliders: a held key saved %1 time(s): %2"_s.arg(edits - before).arg(edits - before == 1 ? u"passed"_s : u"FAILED"_s));
        sliders = sliders && edits - before == 1;
        unfocus();
        type(u"pause"_s, u"1234"_s);
        check("typed 1234: on a step", u"pause"_s, u"1250"_s, 1250, u"1250"_s, 1250, false);
        type(u"pause"_s, u"99999"_s);
        check("typed past the end", u"pause"_s, u"2000"_s, 2000, u"2000"_s, 2000, false);
        type(u"pause"_s, u"99999"_s);
        check("past the end again: the box shows what is kept", u"pause"_s, u"2000"_s, 2000, u"2000"_s, 2000, false);
        type(u"pause"_s, u"-5"_s);
        check("typed under the start", u"pause"_s, u"100"_s, 100, u"100"_s, 100, false);
        type(u"pause"_s, QString());
        check("emptied: nothing saved", u"pause"_s, u"100"_s, 100, u"100"_s, 100, false);
        // The pointer: pressed on the thumb, moved to the track's middle,
        // let go; nothing saved until then.
        if (QQuickItem* s = part(u"pause"_s, u"settingSlider"_s)) {
            settle(window); // laid out (the opened card's rows where they are drawn) only with a frame
            auto* handle = s->property("handle").value<QQuickItem*>();
            const QPointF start = handle ? handle->mapToScene({handle->width() / 2, handle->height() / 2}) : QPointF();
            const QPointF middle = s->mapToScene({s->width() / 2, s->height() / 2});
            const auto mouse = [&](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons buttons) {
                QMouseEvent event(type, at, window->mapToGlobal(at), button, buttons, {});
                QCoreApplication::sendEvent(window, &event);
                settle(window);
            };
            const int dragEdits = edits;
            mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            mouse(QEvent::MouseMove, (start + middle) / 2, Qt::NoButton, Qt::LeftButton);
            mouse(QEvent::MouseMove, middle, Qt::NoButton, Qt::LeftButton);
            const double during = s->property("value").toDouble();
            const QString shown = part(u"pause"_s, u"settingSliderValue"_s)->property("text").toString();
            const bool onStep = std::fmod(during - 100, 50) == 0 && during > 100 && during < 2000;
            const bool unsaved = edits == dragEdits && ini(u"pause"_s).toString() == u"100";
            mouse(QEvent::MouseButtonRelease, middle, Qt::LeftButton, {});
            const bool saved = ini(u"pause"_s).toString() == QString::number(during) && edits == dragEdits + 1;
            say(u"#359 sliders, dragged: %1 shown [%2] on a step %3, unsaved while held %4, saved once let go %5: %6"_s
                    .arg(during).arg(shown).arg(onStep).arg(unsaved).arg(saved)
                    .arg(onStep && unsaved && saved && shown == QString::number(during) ? u"passed"_s : u"FAILED"_s));
            sliders = sliders && onStep && unsaved && saved && shown == QString::number(during);
        } else
            sliders = false;
        unfocus(); // a click gave the slider the focus
        // The plugin sends a value (winshun/settings/update): kept to the range.
        emit rangesHost->settingsUpdateRequested(rangesPlugin, QJsonObject {{u"pause"_s, 3333}});
        pump(150);
        check("sent 3333 by the plugin", u"pause"_s, u"2000"_s, 2000, u"2000"_s, 2000, false);
        // Typed by keys, as a user does: through the box's validator, which
        // lets Enter (and leaving) say so only for a number. Left empty, the
        // box shows the value again, nothing saved.
        const auto press = [&](int code, Qt::KeyboardModifiers modifiers = {}, const QString& text = {}) {
            QKeyEvent down(QEvent::KeyPress, code, modifiers, text);
            QKeyEvent up(QEvent::KeyRelease, code, modifiers, text);
            QCoreApplication::sendEvent(window, &down);
            QCoreApplication::sendEvent(window, &up);
        };
        const auto keys = [&](QQuickItem* box, const QString& text, bool enter) {
            if (box && !box->property("inputFocused").toBool())
                QMetaObject::invokeMethod(box, "takeFocus");
            press(Qt::Key_A, Qt::ControlModifier); // all of it, typed over
            press(Qt::Key_Backspace);
            for (const QChar c : text)
                press(c == u'-' ? int(Qt::Key_Minus) : c == u'.' ? int(Qt::Key_Period) : Qt::Key_0 + c.digitValue(), {}, QString(c));
            if (enter)
                press(Qt::Key_Return);
            pump(150);
        };
        QQuickItem* pauseBox = part(u"pause"_s, u"settingSliderValue"_s);
        keys(pauseBox, u"1234"_s, true);
        check("keys 1234, Enter", u"pause"_s, u"1250"_s, 1250, u"1250"_s, 1250, false);
        keys(pauseBox, QString(), false);
        const bool pauseEmptied = pauseBox && pauseBox->property("text").toString().isEmpty();
        unfocus(); // the focus leaves it empty
        check(pauseEmptied ? "keys: emptied, then left" : "keys: emptied, then left (it was not emptied)", u"pause"_s, u"1250"_s, 1250,
            u"1250"_s, 1250, false);
        sliders = sliders && pauseEmptied;
        // Steps after the point: shown with as many digits, kept without noise.
        type(u"match"_s, u"0.33"_s);
        check("typed 0.33", u"match"_s, u"0.35"_s, 0.35, u"0.35"_s, 0.35, false);
        focus(u"match"_s);
        key(Qt::Key_Right);
        check("→ from 0.35", u"match"_s, u"0.40"_s, 0.4, u"0.4"_s, 0.4, true);
        unfocus();
        // A last step shorter than the others: max is a value too, both ways.
        check("no default: min", u"edge"_s, u"5"_s, 5, {}, 5, false);
        focus(u"edge"_s);
        key(Qt::Key_End);
        check("End: max off the steps", u"edge"_s, u"99"_s, 99, u"99"_s, 99, true);
        key(Qt::Key_Left);
        check("← from max: the last step", u"edge"_s, u"95"_s, 95, u"95"_s, 95, true);
        key(Qt::Key_Right);
        check("→ to max again", u"edge"_s, u"99"_s, 99, u"99"_s, 99, true);
        unfocus();
        // Only a minimum: the plain box, kept to it (by keys); left empty, it
        // shows the value again, nothing saved.
        QQuickItem* limit = visualNamed(window->contentItem(), u"pluginSetting-"_s + rangesPlugin + u"/limit"_s);
        keys(limit, u"-3"_s, true);
        const bool limited = limit && limit->property("text").toString() == u"1" && ini(u"limit"_s).toString() == u"1"
            && rangesHost->pluginSettings(rangesPlugin).value(u"limit"_s).toDouble() == 1;
        keys(limit, QString(), false);
        const bool limitEmptied = limit && limit->property("text").toString().isEmpty();
        unfocus();
        const bool limitKept = limit && limit->property("text").toString() == u"1" && ini(u"limit"_s).toString() == u"1";
        say(u"#359 sliders, a minimum only: keys -3, Enter: kept as 1 %1; emptied %2, then left: 1 again %3: %4"_s
                .arg(limited).arg(limitEmptied).arg(limitKept).arg(limited && limitEmptied && limitKept ? u"passed"_s : u"FAILED"_s));
        sliders = sliders && limited && limitEmptied && limitKept;
        // A text of several lines (0.41.0, GitHub #403): the row's width
        // under its title; typed into by keys, kept a second after the typing
        // stops with the focus still there, Esc puts back what is kept,
        // leaving keeps it at once, Tab goes on; as tall as its lines between
        // 4 and 12. Each time the box, the INI and what the plugin is told.
        {
            QQuickItem* area = visualNamed(window->contentItem(), u"pluginSetting-"_s + rangesPlugin + u"/lines"_s);
            QQuickItem* field = area ? visualNamed(area, u"settingTextArea"_s) : nullptr;
            QQuickItem* row = area && area->parentItem() && area->parentItem()->parentItem() ? area->parentItem()->parentItem()->parentItem() : nullptr;
            const bool wide = row && qFuzzyCompare(area->width(), row->width()) && area->mapToItem(row, QPointF(0, 0)).y() > 10;
            say(u"multiline text: %1 wide of a row %2 wide, %3 down it: %4"_s.arg(area ? area->width() : -1).arg(row ? row->width() : -1)
                    .arg(area && row ? area->mapToItem(row, QPointF(0, 0)).y() : -1).arg(wide ? u"under the title, passed"_s : u"FAILED"_s));
            sliders = sliders && wide;
            const auto typeKeys = [&](const QString& text) {
                for (const QChar c : text) {
                    const int code = c == u'\n' ? int(Qt::Key_Return) : int(c.toUpper().unicode()); // Qt's key codes are ASCII's
                    const QString typed = c == u'\n' ? u"\r"_s : QString(c);
                    QKeyEvent press(QEvent::KeyPress, code, {}, typed);
                    QCoreApplication::sendEvent(window, &press);
                    QKeyEvent release(QEvent::KeyRelease, code, {}, typed);
                    QCoreApplication::sendEvent(window, &release);
                }
                pump(60);
            };
            const auto lines = [&](const char* what, const QString& shown, const QVariant& kept, const QString& told, bool focused) {
                const QVariant k = ini(u"lines"_s);
                const QString t = rangesHost->pluginSettings(rangesPlugin).value(u"lines"_s).toString();
                const QString s = field ? field->property("text").toString() : u"?"_s;
                const bool ok = field && s == shown && k.isValid() == kept.isValid() && (!kept.isValid() || k.toString() == kept.toString())
                    && t == told && field->hasActiveFocus() == focused;
                const auto oneLine = [](QString v) { return v.replace(u'\n', u'|'); };
                say(u"multiline text, %1: box [%2], INI %3, told [%4], focus %5: %6"_s
                        .arg(QString::fromUtf8(what), oneLine(s), k.isValid() ? u'[' + oneLine(k.toString()) + u']' : u"none"_s, oneLine(t))
                        .arg(field && field->hasActiveFocus())
                        .arg(ok ? u"passed"_s : u"FAILED"_s));
                sliders = sliders && ok;
            };
            const QString first = u"cmd = command"_s;
            const QString two = first + u"\nbtw = by the way"_s;
            const QString three = two + u"\nok = okay"_s;
            lines("as installed", first, {}, first, false);
            const qreal shortHeight = area ? area->height() : -1;
            if (field) {
                field->forceActiveFocus(Qt::TabFocusReason);
                field->setProperty("cursorPosition", first.size());
            }
            typeKeys(u"\nbtw = by the way"_s);
            lines("typed, not kept yet", two, {}, first, true);
            pump(1300);
            lines("a second later, in the box still", two, two, two, true);
            typeKeys(u"xyz"_s);
            key(Qt::Key_Escape);
            pump(1300);
            lines("typed, then Esc: what is kept, and only that", two, two, two, true);
            typeKeys(u"\nok = okay"_s);
            unfocus();
            lines("left: kept at once", three, three, three, false);
            if (field)
                field->forceActiveFocus(Qt::TabFocusReason);
            key(Qt::Key_Tab);
            lines("Tab: on to the next control, no tab typed", three, three, three, false);
            // Its lines: 3 make the 4 at least, 30 the 12 at most, scrolled.
            if (field) {
                field->forceActiveFocus(Qt::TabFocusReason);
                QStringList many;
                for (int i = 1; i <= 30; ++i)
                    many.append(u"a%1 = %1"_s.arg(i));
                field->setProperty("text", many.join(u'\n'));
            }
            pump(100);
            const qreal tallHeight = area ? area->height() : -1;
            const qreal line = area ? (tallHeight - shortHeight) / 8 : 0; // 12 lines less 4
            const bool grows = area && shortHeight > 0 && tallHeight > shortHeight && line > 10 && line < 40
                && field && field->property("implicitHeight").toReal() > tallHeight;
            say(u"multiline text: %1 high with 3 lines, %2 with 30 (a line %3, the text %4): %5"_s.arg(shortHeight).arg(tallHeight).arg(line)
                    .arg(field ? field->property("implicitHeight").toReal() : -1).arg(grows ? u"4 to 12 lines, passed"_s : u"FAILED"_s));
            sliders = sliders && grows;
            key(Qt::Key_Escape);
            unfocus();
            lines("Esc again, for the picture", three, three, three, false);
        }
        // A hidden setting (0.41.0): no row on the card and not found by the
        // settings search, and a card with nothing else is one without
        // settings; kept, told to the plugin and changed by it as any other.
        {
            PluginListModel* list = editor->plugins()->list();
            const auto hasKey = [](const PluginListModel::Card* card, const QString& key) {
                return card && std::ranges::any_of(card->settings, [&](const QVariant& s) { return s.toMap().value(u"key"_s).toString() == key; });
            };
            const PluginListModel::Card* card = list->card(rangesPlugin);
            const PluginListModel::Card* only = list->card(hiddenOnlyPlugin);
            bool searchable = false;
            for (int row = 0; row < list->rowCount(); ++row) {
                const QString id = list->data(list->index(row, 0), PluginListModel::IdRole).toString();
                if ((id == rangesPlugin || id == hiddenOnlyPlugin) && editor->plugins()->searchTerms(row).contains(u"手势布局"_s))
                    searchable = true;
            }
            const bool noRow = hasKey(card, u"lines"_s) && !hasKey(card, u"layout"_s)
                && !visualNamed(window->contentItem(), u"pluginSetting-"_s + rangesPlugin + u"/layout"_s) && only && only->settings.isEmpty();
            const QString first = rangesHost->pluginSettings(rangesPlugin).value(u"layout"_s).toString();
            const QString sent = uR"({"gestures":[{"path":"RDL","action":"power"}],"note":"你好"})"_s;
            emit rangesHost->settingsUpdateRequested(rangesPlugin, QJsonObject {{u"layout"_s, sent}});
            pump(150);
            const bool kept = ini(u"layout"_s).toString() == sent && rangesHost->pluginSettings(rangesPlugin).value(u"layout"_s).toString() == sent
                && !hasKey(list->card(rangesPlugin), u"layout"_s);
            say(u"hidden setting: no row on the card, and a card of hidden settings alone has none %1; found by the settings search %2; "
                u"told %3 before, kept and told %4 after the plugin sent it: %5"_s
                    .arg(noRow).arg(searchable).arg(first).arg(kept)
                    .arg(noRow && !searchable && first == u"{}" && kept ? u"passed"_s : u"FAILED"_s));
            sliders = sliders && noRow && !searchable && first == u"{}" && kept;
        }
        // A row for one choice (showWhen, 0.53.0): 接口地址 only with OpenAI
        // 兼容 chosen, its row coming and going with the choice; the card
        // found by its title all the while.
        {
            PluginListModel* list = editor->plugins()->list();
            const auto shown = [&] {
                const PluginListModel::Card* card = list->card(rangesPlugin);
                return card && std::ranges::any_of(card->settings, [](const QVariant& s) { return s.toMap().value(u"key"_s).toString() == u"endpoint"; })
                    && visualNamed(window->contentItem(), u"pluginSetting-"_s + rangesPlugin + u"/endpoint"_s) != nullptr;
            };
            const auto found = [&] {
                for (int row = 0; row < list->rowCount(); ++row)
                    if (list->data(list->index(row, 0), PluginListModel::IdRole).toString() == rangesPlugin)
                        return editor->plugins()->searchTerms(row).contains(u"接口地址"_s);
                return false;
            };
            const bool before = !shown() && found();
            editor->plugins()->setSettingValue(rangesPlugin, u"service"_s, u"openai"_s);
            pump(150);
            const bool with = shown() && found();
            editor->plugins()->setSettingValue(rangesPlugin, u"service"_s, u"local"_s);
            pump(150);
            const bool after = !shown() && found();
            say(u"showWhen: no 接口地址 row with 本地模型 %1, one with OpenAI 兼容 %2, none again %3 (found by the search each time): %4"_s
                    .arg(before).arg(with).arg(after).arg(before && with && after ? u"passed"_s : u"FAILED"_s));
            sliders = sliders && before && with && after;
        }
        // For the picture: the values a user would leave, nothing focused.
        type(u"pause"_s, u"400"_s);
        type(u"match"_s, u"0.75"_s);
        unfocus();
        if (!sliders)
            qWarning("plugin slider check failed");
    }
    say(u"grabbing"_s);
    if (args.contains(u"--tree"_s))
        writeTree(window, out + u".tree.txt"_s);
    const bool saved = saveGrab(window, out);
    say(u"dpr %1"_s.arg(window->devicePixelRatio()));
    return finish(window, saved && homepages && keywords && sliders);
}

} // namespace ws::preview

#pragma optimize("", on)
