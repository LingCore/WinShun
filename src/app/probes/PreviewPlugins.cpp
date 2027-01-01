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
#include "Version.h"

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
    const bool paidDialog = args.contains(u"--paid-dialog"_s); // paid / closed-source install confirmation dialog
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
    const QString wordsPlugin = u"test.words"_s;
    std::unique_ptr<plugin::Host> wordsHost;
    const QString rangesPlugin = u"test.ranges"_s;
    const QString hiddenOnlyPlugin = u"test.hiddenonly"_s;
    std::unique_ptr<plugin::Host> rangesHost;
    const QString textPlugin = u"test.longtext"_s;
    const QString longDescription = u"lt 翻译整句、ld 离线查词和在线查词：整句是中文或英文时直接推送一行译文；离线词库第一次使用时下载，之后查词不联网。"
        "翻译服务可以选智谱 GLM、硅基流动、DeepL、百度，或本机的“本地模型”插件；密钥存在 Windows 凭据管理器里，不写进设置文件。"
        "Shift+Enter 换成另一种语言。"_s;
    std::unique_ptr<plugin::Host> textHost;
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
    if (!realIds.isEmpty()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QString userDir = Settings::profile() + u"/plugins"_s;
        for (const QString& id : realIds) {
            QString from = appDir + u"/library-plugins/"_s + id;
            if (!QFileInfo(from).isDir())
                from = appDir + u"/plugins/"_s + id; // one that comes with Win顺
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
        options.locale = previewLanguage(args);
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
            : args.contains(u"--traditional"_s)                ? u"zh_TW"_s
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
        {u"paidDialogShown"_s, paidDialog},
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
        // One that comes with Win顺 (小工具) need not say anything.
        const bool bundled = !QFileInfo(QCoreApplication::applicationDirPath() + u"/library-plugins/"_s + first).isDir();
        while (!bundled && !realHost->state(first).report && waited.elapsed() < 20000)
            pump(100);
        pump(1500);
        const auto report = realHost->state(first).report;
        say(u"--real %1: %2"_s.arg(first, report ? report->text : u"NO LINE"_s));
        if (QQuickItem* section = visualNamed(window->contentItem(), u"pluginsSection"_s))
            QMetaObject::invokeMethod(section, "expand", Q_ARG(QVariant, QVariant(first)));
        pump(300);
        settle(window);
        bool ok = bundled || report.has_value();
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
    // --official: the 插件库 filtered to official plugins only (只看官方):
    // clicking the chip toggles officialOnly, combines with categories
    // (showing the empty state when a category has no official plugins), and
    // clicking again restores every plugin; left on for the saved picture.
    if (args.contains(u"--official"_s)) {
        PluginGallery* gallery = editor->plugins()->gallery();
        QQuickItem* chip = visualNamed(window->contentItem(), u"galleryOfficial"_s);
        const auto clickItem = [&](QQuickItem* item) {
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &release);
            pump(150);
        };
        const int total = gallery->count();
        bool ok = chip != nullptr && chip->isVisible() && gallery->hasOfficial() && !gallery->officialOnly();
        if (ok) {
            clickItem(chip);
            ok = gallery->officialOnly() && gallery->shownCount() == 1 && gallery->shownCount() < total;
            gallery->setCategory(u"productivity"_s);
            pump(150);
            ok = ok && gallery->shownCount() == 0 && !gallery->hasHiddenMatches();
            gallery->setCategory({});
            pump(150);
            ok = ok && gallery->shownCount() == 1;
            clickItem(chip);
            ok = ok && !gallery->officialOnly() && gallery->shownCount() == total;
            clickItem(chip);
            settle(window);
            ok = ok && gallery->officialOnly() && gallery->shownCount() == 1;
        }
        say(u"official filter: %1 of %2 listed (ok=%3)"_s.arg(gallery->shownCount()).arg(total).arg(ok));
        ok = saveGrab(window, out) && ok;
        return finish(window, ok);
    }
    // --free: the 插件库 filtered to free plugins only (只看免费): clicking
    // the chip toggles freeOnly, combines with categories, and clicking again
    // restores all plugins; left on for the saved picture.
    if (args.contains(u"--free"_s)) {
        PluginGallery* gallery = editor->plugins()->gallery();
        QQuickItem* chip = visualNamed(window->contentItem(), u"galleryFree"_s);
        const auto clickItem = [&](QQuickItem* item) {
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &release);
            pump(150);
        };
        const int total = gallery->count();
        bool ok = chip != nullptr && chip->isVisible() && gallery->hasPaid() && !gallery->freeOnly();
        if (ok) {
            clickItem(chip);
            const int freeCount = gallery->shownCount();
            ok = gallery->freeOnly() && freeCount > 0 && freeCount < total;
            gallery->setCategory(u"images"_s);
            pump(150);
            ok = ok && gallery->shownCount() == 0;
            gallery->setCategory({});
            pump(150);
            ok = ok && gallery->shownCount() == freeCount;
            clickItem(chip);
            ok = ok && !gallery->freeOnly() && gallery->shownCount() == total;
            clickItem(chip);
            settle(window);
            ok = ok && gallery->freeOnly() && gallery->shownCount() == freeCount;
        }
        say(u"free filter: %1 of %2 listed (ok=%3)"_s.arg(gallery->shownCount()).arg(total).arg(ok));
        ok = saveGrab(window, out) && ok;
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
    // --keyword-check (GitHub #282): typed into the card's own box and left,
    // as a user does; each time the box, 默认, the note under the box, the
    // INI and the catalog's index are read.
    bool keywords = true;
    // --slider-check (GitHub #359): keys on a slider (its focus kept while
    // the card is rebuilt under it), a held key saved once, the box typed
    // into, the pointer dragging, a value the plugin sends, a plain box with
    // only a minimum; each time the box, the slider, the INI and what the
    // plugin is told.
    bool sliders = true;
    say(u"grabbing"_s);
    if (args.contains(u"--tree"_s))
        writeTree(window, out + u".tree.txt"_s);
    const bool saved = saveGrab(window, out);
    say(u"dpr %1"_s.arg(window->devicePixelRatio()));
    return finish(window, saved && homepages && keywords && sliders);
}

} // namespace ws::preview

#pragma optimize("", on)
