// App's plugins: the host, the pictures and tools they are lent, the plugins that come with it.
#include "PluginStorage.h"
#include "App.h"
#include "AppParts.h"
#include "DoubleTapAction.h"
#include "TrayAction.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"
#include "AiBridge.h"
#include "AiSettings.h"
#include "AppCatalog.h"
#include "Backup.h"
#include "BackupFiles.h"
#include "SettingsSync.h"
#include "ClipBackupFiles.h"
#include "ClipStore.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "Diagnostics.h"
#include "Favorites.h"
#include "FileIconProvider.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "HostedExplorer.h"
#include "Host.h"
#include "Install.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "McpServer.h"
#include "McpTools.h"
#include "Onboarding.h"
#include "MovedPlugins.h"
#include "PluginCommands.h"
#include "PluginGallery.h"
#include "PluginSettings.h"
#include "PluginUiManager.h"
#include "PluginUpdates.h"
#include "SavedFile.h"
#include "Secrets.h"
#include "SettingsEditor.h"
#include "Switches.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "Tools.h"
#include "TriggerJournal.h"
#include "Unc.h"
#include "Updater.h"
#include "UpdatePackage.h"
#include "VoiceMatch.h"
#include "WebDav.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Http.h"
#include "platform/MessageWindow.h"
#include "platform/PluginHotkeys.h"
#include "platform/Paster.h"
#include "platform/Power.h"
#include "platform/SelectedText.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/ServiceCaptureSurface.h"
#include "platform/Shell.h"
#include "platform/ShellMenu.h"
#include "platform/SiteIcons.h"
#include "SwitchPlugin.h"
#include "PrintScreen.h" // restorePrintScreen
#include "platform/HotkeyText.h"
#include "Version.h"

#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QUrl>

#include <windows.h>

#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

// ---- 截图历史 (jt): screenshots in the clipboard history, while the screenshot plugin is on ----

QString App::screenshotKeyword() const
{
    const QString word = m_settings.captureKeyword.trimmed();
    if (!screenshotPluginOn() || word.isEmpty() || !isValidWebKeyword(word))
        return {};
    // They keep theirs (the settings refuse the word; WinShun.ini may be
    // edited by hand).
    for (const WebShortcut& w : activeWebShortcuts()) {
        if (w.keyword.compare(word, Qt::CaseInsensitive) == 0)
            return {};
    }
    if (m_favorites) {
        for (const Favorite& f : m_favorites->items()) {
            if (f.keyword.compare(word, Qt::CaseInsensitive) == 0)
                return {};
        }
    }
    return word;
}

// The screenshot history (jt) is the clipboard history's pictures the
// capture took (Clip::screenshot), listed by the launcher in a keyword mode
// of its own; a plugin's keyword alike gives way to it.
void App::applyScreenshots()
{
    const QString keyword = screenshotKeyword();
    if (m_pluginHost) {
        QList<std::pair<QString, QString>> builtin;
        if (!keyword.isEmpty())
            builtin.append({keyword, tr("截图历史")});
        m_pluginHost->setBuiltinKeywords(builtin);
    }
    if (!m_launcher)
        return;
    Launcher::ScreenshotHooks hooks;
    if (!keyword.isEmpty()) {
        hooks.list = [this](const QString& words) {
            std::vector<Launcher::Screenshot> shots;
            if (!m_clipStore || !m_clipStore->isOpen())
                return shots;
            ClipFilter filter;
            filter.screenshots = true;
            filter.query = words;
            const std::vector<Clip>& clips = m_clipStore->clips();
            for (const int i : m_clipStore->find(filter)) {
                const Clip& c = clips[static_cast<std::size_t>(i)];
                shots.push_back({c.id, m_clipStore->imagePath(c.id), c.ocr, c.width, c.height, c.created});
            }
            return shots;
        };
        // As 粘贴 in the clipboard window: into what was in front when the
        // launcher opened (on the clipboard only, if nothing can take it).
        hooks.paste = [this](qint64 id) {
            if (m_clipStore->imagePending(id)) { // taken a moment ago: said where the user looks
                m_launcher->flash(tr("图片还在保存，请稍后再试"));
                return;
            }
            const HWND target = m_launcherTarget;
            if (!m_launcher->pinned()) // pinned: it stays where it is, for the next one (nothing was opened)
                hideLauncher();
            m_clipboard->pasteEntry(id, target);
        };
        hooks.copy = [this](qint64 id) { m_clipboard->pasteEntry(id, nullptr); };
        hooks.edit = [this](qint64 id) { pictureAction(u"edit"_s, id, {}, true); };
        hooks.remove = [this](qint64 id) { m_clipboard->removeEntries({id}); };
        hooks.undo = [this] {
            if (!m_clipboard->canUndo())
                return false;
            m_clipboard->undo();
            return true;
        };
        hooks.emptyReason = [this]() -> QString {
            if (!m_settings.clipboard || !m_clipStore || !m_clipStore->isOpen())
                return u"clipboardOff"_s;
            if (m_clipboardPaused)
                return u"paused"_s;
            if (m_settings.clipboardScreenshots == u"off")
                return u"screenshotsOff"_s;
            return {};
        };
    }
    m_launcher->setScreenshots(keyword, std::move(hooks));
}

// ---- plugins with windows of their own: the screenshot (GitHub #138) ---------------

namespace {

constexpr QStringView kScreenshotPlugin = u"winshun.capture";
constexpr QStringView kCloudBackupPlugin = u"winshun.cloudbackup";

// A picture the screenshot plugin hands over (clipboard_add_image): its
// pixels behind a small header (writeClipboardImageFile), so neither side
// encodes a PNG for the other. Null if it is not one.
QImage readHandedPicture(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    qint32 header[6] {};
    if (file.read(reinterpret_cast<char*>(header), sizeof header) != qint64(sizeof header))
        return {};
    const auto [magic, version, width, height, stride, format] = header;
    // At most 2 GB of pixels: a long screenshot is tall, not that tall.
    if (magic != 0x474D4957 || version != 1 || format != QImage::Format_ARGB32_Premultiplied || width <= 0 || height <= 0
        || width > 65535 || stride < width * 4 || qint64(stride) * height > (qint64(1) << 31)
        || file.size() != qint64(sizeof header) + qint64(stride) * height)
        return {};
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return {};
    const qint64 row = qint64(width) * 4;
    for (int y = 0; y < height; ++y) {
        if (file.read(reinterpret_cast<char*>(image.scanLine(y)), row) != row || (stride > row && !file.skip(stride - row)))
            return {};
    }
    return image;
}

// `path` is a file inside `folder` (a plugin's data folder), with no symlink/junction escape.
bool insideFolder(const QString& path, const QString& folder)
{
    return backupfiles::insideFolder(path, folder);
}

mcp::ToolResult toolError(const QString& text)
{
    return {{}, true, text};
}

} // namespace

bool App::screenshotPluginOn() const
{
    return m_pluginHost && m_pluginHost->catalog().enabled(kScreenshotPlugin);
}

constexpr QStringView kCommandPrefix = u"winshun-command:"; // a command favorite's path, then its id

// Explorer's Win顺 命令 ›: the commands that ask to be there, in the favorites' order.
void App::applyMenuCommands()
{
    QList<shellmenu::MenuCommand> commands;
    for (const Favorite& f : m_favorites->items()) {
        if (f.kind == Favorite::Kind::Command && f.fileMenu && f.path.startsWith(kCommandPrefix))
            commands.append({f.path.mid(kCommandPrefix.size()), f.name});
    }
    shellmenu::applyCommands(commands);
}

// One of them chosen on a file or a folder: run as its keyword would run it
// with that path typed, in that item's folder unless the command names its own.
void App::runMenuCommand(const QString& id, const QString& path)
{
    const auto& items = m_favorites->items();
    const auto found = std::ranges::find_if(items, [&](const Favorite& f) {
        return f.kind == Favorite::Kind::Command && f.fileMenu && f.path.startsWith(kCommandPrefix) && f.path.mid(kCommandPrefix.size()) == id;
    });
    if (found == items.end())
        return; // taken out of the menu since Explorer listed it
    const QString name = found->name;
    const QString directory = !found->workingDirectory.isEmpty() ? found->workingDirectory
        : QFileInfo(path).isDir()                                 ? path
                                                                  : QFileInfo(path).absolutePath();
    shell::runCustom(found->command, QDir::toNativeSeparators(directory), path,
        [guard = QPointer(this), name](bool ok) {
            if (ok)
                return;
            QMetaObject::invokeMethod(qApp, [guard, name] {
                if (guard && guard->m_messages)
                    guard->m_messages->showNotification(tr("没有打开“%1”").arg(name), tr("请检查命令和工作文件夹。"));
            }, Qt::QueuedConnection);
        },
        {found->silent, found->runAsAdmin});
}

QString App::picturePlugin(const QString& verb) const
{
    if (!m_pluginHost)
        return {};
    for (const plugin::Entry& e : m_pluginHost->catalog().entries()) {
        if (e.manifest && e.manifest->pictures.contains(verb) && m_pluginHost->catalog().enabled(e.id))
            return e.id;
    }
    return {};
}

QString App::translatorKeyword() const
{
    if (!m_pluginHost)
        return {};
    const plugin::Catalog& catalog = m_pluginHost->catalog();
    for (const plugin::Catalog::Translator& t : catalog.translators()) {
        if (!catalog.enabled(t.pluginId))
            continue;
        if (const QString keyword = catalog.keywordsOf(t.pluginId, t.commandId).value(0); !keyword.isEmpty())
            return keyword;
    }
    return {};
}

void App::pluginPicturesChanged()
{
    const bool pin = !picturePlugin(u"pin"_s).isEmpty();
    const bool edit = !picturePlugin(u"edit"_s).isEmpty();
    if (m_launcher)
        m_launcher->setPictureVerbs(pin, edit);
    if (m_clipboard) {
        m_clipboard->setPictureVerbs(pin, edit);
        m_clipboard->setTranslateAvailable(!translatorKeyword().isEmpty());
    }
    shellmenu::applyPinPicture(pin && m_settings.explorerPinPicture); // Explorer's 贴到屏幕 on a picture, while enabled and something pins
    shellmenu::applyHangPicture(pin && m_settings.explorerHangPicture); // 挂到晾衣绳 under it: the same plugin's
    updateScreenshotPlugin();
    updateCloudBackupPlugin();
}

// What the settings say of the screenshot plugin: the history's keyword (剪贴板
// page) and the hotkey row (常规 page).
void App::updateScreenshotPlugin()
{
    if (!m_settingsEditor || !m_pluginHost)
        return;
    const auto keys = m_pluginHotkeys.find(kScreenshotPlugin.toString());
    QStringList shortcuts = keys == m_pluginHotkeys.end() ? QStringList() : keys->second;
    // And one recorded on its card beside a command, which captures too (#647).
    for (const Settings::CommandHotkey& h : std::as_const(m_commandHotkeys)) {
        if (h.plugin == kScreenshotPlugin && !shortcutRuns(m_pluginHost->catalog(), h.plugin, h.command).isEmpty())
            shortcuts.append(h.keys);
    }
    m_settingsEditor->setScreenshotPlugin(m_pluginHost->catalog().find(kScreenshotPlugin) != nullptr,
                                          screenshotPluginOn(), shortcuts);
}

void App::updateCloudBackupPlugin()
{
    if (!m_backup || !m_pluginHost)
        return;
    const bool installed = m_pluginHost->catalog().find(kCloudBackupPlugin) != nullptr;
    const bool enabled = installed && m_pluginHost->catalog().enabled(kCloudBackupPlugin);
    const PluginConfig* cloud = m_settings.plugin(kCloudBackupPlugin);
    const bool ready = enabled && cloud && std::ranges::any_of(cloud->settings, [](const auto& setting) {
        return (setting.first == u"webdavUrl" || setting.first == u"githubRepo") && !setting.second.trimmed().isEmpty();
    });
    m_backup->setCloud({{u"installed"_s, installed}, {u"enabled"_s, enabled}, {u"ready"_s, ready}});
}

// 贴到屏幕 and 编辑 go to the plugin that does them (`picture`), with the
// picture's file, and its project when the entry has one; the plugin reads
// both from where they are. A picture file (no entry): only its path.
// `slot`: the place among several pinned at once (the plugin sets each a
// little off the one before; one before 1.1.33 puts them all at the pointer).
void App::pictureAction(const QString& verb, qint64 clipId, const QString& path, bool screenshot, int slot)
{
    const QString plugin = picturePlugin(verb);
    if (plugin.isEmpty())
        return;
    QJsonObject params {{u"action"_s, verb}, {u"screenshot"_s, screenshot}};
    if (slot > 0)
        params.insert(u"slot"_s, slot);
    if (clipId > 0) {
        if (!m_clipStore || !m_clipStore->isOpen())
            return;
        if (m_clipStore->imagePending(clipId)) { // taken a moment ago: said where the user looks
            m_messages->showNotification(verb == u"edit" ? tr("编辑") : tr("贴到屏幕"), tr("图片还在保存，请稍后再试"));
            return;
        }
        const QString file = m_clipStore->imagePath(clipId);
        if (file.isEmpty() || !QFileInfo::exists(file)) {
            m_messages->showNotification(tr("没能打开这张图片"), tr("它已不在历史里，或读不出来。"));
            return;
        }
        params.insert(u"clipId"_s, clipId);
        params.insert(u"file"_s, QDir::toNativeSeparators(file));
        if (const QString project = m_clipStore->projectPath(clipId); !project.isEmpty() && QFileInfo::exists(project))
            params.insert(u"project"_s, QDir::toNativeSeparators(project));
        if (const Clip* clip = m_clipStore->clip(clipId))
            params.insert(u"screenshot"_s, clip->screenshot);
    } else {
        params.insert(u"file"_s, QDir::toNativeSeparators(path));
    }
    if (!m_pluginHost->request(plugin, u"picture"_s, params, {}, true))
        m_messages->showNotification(tr("截图插件还没准备好"), tr("请稍后再试。"));
}

void App::pictureEdited(const QString& session, const pictureedit::Session& edit, QJsonObject result)
{
    result.insert(u"session"_s, session);
    if (m_pluginHost)
        m_pluginHost->notify(edit.owner, u"pictureEdited"_s, result);
}

// Copied words as a card on the screen (GitHub #388), by the plugin that
// pins pictures. One from before 0.38.0 does not know words: it answers
// without "pinned", and is to be updated.
void App::pinText(const QString& text)
{
    const QString plugin = picturePlugin(u"pin"_s);
    if (plugin.isEmpty() || text.trimmed().isEmpty())
        return;
    const QJsonObject params {{u"action"_s, u"pinText"_s}, {u"text"_s, text}};
    const auto answered = [this](bool ok, const QJsonValue& result) {
        if (ok && !result.toObject().value(u"pinned"_s).toBool())
            m_messages->showNotification(tr("贴到屏幕"), tr("请把截图插件更新到最新版本，就能把文字贴到屏幕。"));
    };
    if (!m_pluginHost->request(plugin, u"picture"_s, params, answered, true))
        m_messages->showNotification(tr("截图插件还没准备好"), tr("请稍后再试。"));
}

// Explorer's 挂到晾衣绳（Win顺）on a picture file: onto the 晾衣绳 of the
// plugin that pins pictures. One from before 1.1.65 does not know it: it
// answers without "hung", and is to be updated (no new word in its
// plugin.json's `pictures`: an older Win顺 would refuse the plugin for it).
void App::hangPicture(const QString& file)
{
    const QString plugin = picturePlugin(u"pin"_s);
    if (plugin.isEmpty())
        return;
    const QJsonObject params {{u"action"_s, u"hang"_s}, {u"file"_s, QDir::toNativeSeparators(file)}};
    const auto answered = [this](bool ok, const QJsonValue& result) {
        if (ok && !result.toObject().value(u"hung"_s).toBool())
            m_messages->showNotification(tr("挂到晾衣绳"), tr("请把截图插件更新到最新版本，就能把图片挂到晾衣绳。"));
    };
    if (!m_pluginHost->request(plugin, u"picture"_s, params, answered, true))
        m_messages->showNotification(tr("截图插件还没准备好"), tr("请稍后再试。"));
}

void App::prefetchTrayMenu(const QString& id)
{
    if (!m_pluginHost)
        return;
    const plugin::Entry* e = m_pluginHost->catalog().find(id);
    if (!e || !e->manifest || e->manifest->trayMenu.isEmpty())
        return;
    if (!m_pluginHost->catalog().enabled(id)) {
        m_trayMenus.erase(id);
        return;
    }
    m_pluginHost->request(id, u"trayMenu"_s, {}, [this, id](bool ok, const QJsonValue& result) {
        if (ok)
            m_trayMenus[id] = result.toObject().value(u"items"_s).toArray();
    });
}

// The tray icon is pressed: each plugin's submenu is asked for, and is here
// (a millisecond or two) before the button comes up and the menu is shown.
void App::prefetchTrayMenus()
{
    if (!m_pluginHost)
        return;
    for (const plugin::Entry& e : m_pluginHost->catalog().entries()) {
        if (!e.manifest || e.manifest->trayMenu.isEmpty())
            continue;
        prefetchTrayMenu(e.id);
    }
}

QJsonObject App::pluginLook() const
{
    QJsonObject look {{u"locale"_s, m_language}, {u"themeSetting"_s, m_settings.theme}, {u"corners"_s, m_settings.corners},
        {u"uiStyle"_s, m_settings.uiStyle}, {u"uiSize"_s, m_settings.uiSize},
        {u"uiFont"_s, m_settings.uiFont}, {u"resolvedUiFont"_s, QGuiApplication::font().family()},
        {u"transparency"_s, m_settings.transparency}, {u"renderer"_s, m_settings.renderer},
        {u"glassTransparency"_s, m_settings.glassTransparency}, {u"glassClarity"_s, m_settings.glassClarity},
        {u"hoverTips"_s, m_settings.hoverTips && m_settings.hoverTipsInterface}, {u"rememberWindowSize"_s, m_settings.rememberWindowSize}};
    // The style's colours and radii, for plugins that draw without QML (see
    // docs/plugins.md, "外观"); none until the launcher's Theme is made.
    if (const QJsonObject native = SystemTheme::nativeLookJson(); !native.isEmpty())
        look.insert(u"nativeLook"_s, native);
    return look;
}

void App::setUpAppTools()
{
    std::vector<plugin::Host::AppTool> tools;
    tools.push_back({u"register_hotkeys"_s, plugin::Permission::Ui,
        [this](const QString& owner, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QJsonValue value = arguments.value(u"keys"_s);
            QStringList keys;
            if (value.isArray()) {
                for (const QJsonValue& key : value.toArray()) {
                    if (!key.isString()) {
                        done(toolError(u"keys must contain shortcut strings"_s));
                        return;
                    }
                    keys.append(key.toString());
                }
            }
            if (!value.isArray() || !PluginHotkeys::valid(keys)) {
                done(toolError(u"keys must contain at most 32 global shortcuts"_s));
                return;
            }
            // A key not allowed is reported in errors; the others still register.
            const QJsonObject errors = m_pluginKeyRelay->replace(owner, keys);
            setPluginHotkeyErrors(owner, errors);
            // For a plugin that shows its own errors: who, when it is Win顺.
            QJsonObject reasons;
            for (auto it = errors.constBegin(); it != errors.constEnd(); ++it) {
                if (it->toInt() == int(ERROR_HOTKEY_ALREADY_REGISTERED) && !hotkeyHolder(it.key()).isEmpty())
                    reasons.insert(it.key(), hotkeyTakenMessage(it.key()));
            }
            // Only plugins using the host's hotkey notification contract can
            // be double-tap targets. A legacy plugin's informational list
            // alone does not mean that it understands the `hotkey` message.
            keys.removeIf([](const QString& key) { return !PluginHotkeys::allowed(key); });
            keys.removeDuplicates();
            if (keys.isEmpty())
                m_pluginTapActions.erase(owner);
            else
                m_pluginTapActions[owner] = keys;
            updateDoubleTapActions();
            done({{{u"errors"_s, errors}, {u"reasons"_s, reasons}}});
        }});
    // A picture into the clipboard history: the plugin's file in its own
    // data folder (and the annotations beside it), read off the GUI thread
    // and deleted. `copy`: onto the clipboard too (else recorded only, as
    // Ctrl+S and F3 do); `screenshot`: for 截图历史, gated by
    // Clipboard/Screenshots ("all", "copied", "off") independently of
    // Clipboard/Images. Nothing kept while the history is off or paused.
    tools.push_back({u"clipboard_add_image"_s, plugin::Permission::ClipboardWrite,
        [this](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString file = arguments.value(u"file"_s).toString();
            const QString project = arguments.value(u"project"_s).toString();
            if (!insideFolder(file, dataDir) || (!project.isEmpty() && !insideFolder(project, dataDir))) {
                done(toolError(u"file and project must be files in the plugin's data folder"_s));
                return;
            }
            const bool copy = arguments.value(u"copy"_s).toBool(true);
            const bool screenshot = arguments.value(u"screenshot"_s).toBool();
            const bool quiet = arguments.value(u"quiet"_s).toBool(); // the plugin sounded its copy itself
            const QString imageOrigin = arguments.value(u"origin"_s).toString();
            if (imageOrigin.toUtf8().size() > 96 || imageOrigin.contains(QChar::Null)) {
                done(toolError(u"origin must be at most 96 UTF-8 bytes without NUL"_s));
                return;
            }
            // `words`: the text in the picture, when the plugin has read it
            // already (the screenshot's pre-scan); empty: read, none found.
            std::optional<QString> words;
            if (const QJsonValue given = arguments.value(u"words"_s); given.isString()) {
                if (given.toString().size() > 1'000'000) {
                    done(toolError(u"words must be at most 1,000,000 characters"_s));
                    return;
                }
                words = given.toString();
            }
            QPointer<App> self(this);
            // Record-only handoff that settings will not keep: remove temp files without decoding pixels.
            if (!copy && !m_settings.shouldRecordClipboardImage(false, screenshot, m_clipboardPaused)) {
                std::thread([self, file, project, done = std::move(done)]() mutable {
                    QFile::remove(file);
                    if (!project.isEmpty())
                        QFile::remove(project);
                    QMetaObject::invokeMethod(qApp, [self, done = std::move(done)]() mutable {
                        if (!self)
                            return;
                        done({{{u"kept"_s, false}}});
                    }, Qt::QueuedConnection);
                }).detach();
                return;
            }
            std::thread([self, file, project, copy, screenshot, quiet, imageOrigin, words = std::move(words), done = std::move(done)]() mutable {
                QImage image = readHandedPicture(file);
                QByteArray bytes;
                if (!project.isEmpty()) {
                    QFile in(project);
                    if (in.open(QIODevice::ReadOnly))
                        bytes = in.readAll();
                }
                QFile::remove(file);
                if (!project.isEmpty())
                    QFile::remove(project);
                QMetaObject::invokeMethod(qApp, [self, image = std::move(image), bytes = std::move(bytes), copy, screenshot, quiet, imageOrigin,
                                                    words = std::move(words), done = std::move(done)]() mutable {
                    if (!self)
                        return;
                    if (image.isNull()) {
                        done(toolError(u"Not a picture Win顺 can read"_s));
                        return;
                    }
                    const bool remember = self->m_settings.shouldRecordClipboardImage(copy, screenshot, self->m_clipboardPaused);
                    if (copy)
                        self->m_clipboard->copyImage(image, remember, screenshot, std::move(bytes), imageOrigin, std::move(words), quiet);
                    else if (remember)
                        self->m_clipboard->recordImage(image, std::move(bytes), screenshot, std::move(words));
                    done({{{u"kept"_s, remember}}});
                }, Qt::QueuedConnection);
            }).detach();
        }});
    // A picture of the plugin's own data folder (and its annotations) into
    // the annotation editor, with no clipboard and no history between: the
    // plugin that edits pictures gets `picture` with action "editFor" and
    // answers {"editing": true} (one from before 1.1.66 answers without it);
    // what the user finishes comes back through picture_edit_done below.
    tools.push_back({u"picture_edit"_s, plugin::Permission::Ui,
        [this](const QString& owner, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            QString error;
            const std::optional<pictureedit::Request> asked = pictureedit::plan(arguments, dataDir, &error);
            if (!asked) {
                done(toolError(error));
                return;
            }
            const QString editor = picturePlugin(u"edit"_s);
            if (editor.isEmpty() || editor == owner) {
                done(toolError(u"No plugin that edits pictures is on (the screenshot plugin, winshun.capture)"_s));
                return;
            }
            const QString session = m_pictureEdits.begin({owner, editor, asked->result, asked->resultProject});
            QJsonObject params {{u"action"_s, u"editFor"_s}, {u"file"_s, QDir::toNativeSeparators(asked->file)}, {u"session"_s, session}};
            if (!asked->project.isEmpty())
                params.insert(u"project"_s, QDir::toNativeSeparators(asked->project));
            const auto answer = std::make_shared<std::function<void(mcp::ToolResult)>>(std::move(done));
            // Answered at once, failed, when the plugin is not running.
            m_pluginHost->request(editor, u"picture"_s, params, [this, session, editor, answer](bool ok, const QJsonValue& result) {
                if (ok && result.toObject().value(u"editing"_s).toBool()) {
                    (*answer)({{{u"session"_s, session}}});
                    return;
                }
                m_pictureEdits.take(session, editor);
                (*answer)(toolError(ok ? u"The screenshot plugin is too old to edit a plugin's picture: it needs updating"_s
                                       : u"The screenshot plugin is not ready; try again in a moment"_s));
            }, true);
        }});
    // The editing plugin's half: the edit `session` is over. With `file`
    // (the finished picture as clipboard_add_image takes one, and `project`,
    // both in its own data folder, read and deleted) the result is written
    // where the lender asked; without, the editor was closed and nothing is.
    tools.push_back({u"picture_edit_done"_s, plugin::Permission::Ui,
        [this](const QString& editor, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString file = arguments.value(u"file"_s).toString();
            const QString project = arguments.value(u"project"_s).toString();
            if ((!file.isEmpty() && !insideFolder(file, dataDir)) || (!project.isEmpty() && !insideFolder(project, dataDir))) {
                done(toolError(u"file and project must be files in the plugin's data folder"_s));
                return;
            }
            const std::optional<pictureedit::Session> edit = m_pictureEdits.take(arguments.value(u"session"_s).toString(), editor);
            const QString session = arguments.value(u"session"_s).toString();
            if (!edit || file.isEmpty()) {
                if (!file.isEmpty())
                    QFile::remove(file);
                if (!project.isEmpty())
                    QFile::remove(project);
                if (!edit) {
                    done(toolError(u"No such edit (it is over, or was given to another plugin)"_s));
                    return;
                }
                pictureEdited(session, *edit, {{u"saved"_s, false}});
                done({{{u"saved"_s, false}}});
                return;
            }
            QPointer<App> self(this);
            std::thread([self, session, edit = *edit, file, project, done = std::move(done)]() mutable {
                const QImage image = readHandedPicture(file);
                QByteArray bytes;
                if (!project.isEmpty()) {
                    QFile in(project);
                    if (in.open(QIODevice::ReadOnly))
                        bytes = in.readAll();
                }
                QFile::remove(file);
                if (!project.isEmpty())
                    QFile::remove(project);
                QJsonObject result;
                QString error;
                bool saved = false;
                if (image.isNull())
                    error = u"the editor handed over no picture"_s;
                else
                    saved = pictureedit::savePicture(image, edit.result, &error);
                result.insert(u"saved"_s, saved);
                if (saved) {
                    result.insert(u"file"_s, QDir::toNativeSeparators(edit.result));
                    result.insert(u"width"_s, image.width());
                    result.insert(u"height"_s, image.height());
                    if (!edit.resultProject.isEmpty() && !bytes.isEmpty() && pictureedit::saveBytes(bytes, edit.resultProject, &error))
                        result.insert(u"project"_s, QDir::toNativeSeparators(edit.resultProject));
                }
                if (!error.isEmpty())
                    result.insert(u"error"_s, error);
                QMetaObject::invokeMethod(qApp, [self, session, edit = std::move(edit), result = std::move(result), saved, done = std::move(done)]() mutable {
                    if (!self)
                        return;
                    self->pictureEdited(session, edit, std::move(result));
                    done({{{u"saved"_s, saved}}});
                }, Qt::QueuedConnection);
            }).detach();
        }});
    // Text onto the clipboard (a colour, the words read in a picture), into
    // the history as the clipboard's own copies.
    tools.push_back({u"clipboard_copy"_s, plugin::Permission::ClipboardWrite,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"text"_s).toString();
            if (text.isEmpty() || text.size() > 1'000'000) {
                done(toolError(u"text must be 1 to 1,000,000 characters"_s));
                return;
            }
            // A formula (GitHub #514): the form its text is in ("word":
            // MathML, put in the formats Word takes as an equation too), and
            // `look`, a PNG of it drawn 3 times its size (base64), what the
            // history shows. Said back as `formula`: an older Win顺 says
            // nothing, and copies the text alone.
            const QString form = arguments.value(u"formula"_s).toString();
            static const QHash<QString, ClipFormula> forms {{u"latex"_s, ClipFormula::Latex},
                {u"markdown"_s, ClipFormula::Markdown}, {u"word"_s, ClipFormula::MathMl}, {u"typst"_s, ClipFormula::Typst}};
            if (form.isEmpty()) {
                m_clipboard->copyText(text, m_settings.clipboard && !m_clipboardPaused);
                done({});
                return;
            }
            if (!forms.contains(form)) {
                done(toolError(u"formula must be latex, markdown, word or typst"_s));
                return;
            }
            QByteArray look = QByteArray::fromBase64(arguments.value(u"look"_s).toString().toLatin1());
            QSize lookSize;
            if (!look.isEmpty() && m_settings.clipboardImages) {
                QBuffer buffer(&look);
                QImageReader reader(&buffer, "png");
                lookSize = reader.size(); // its header alone; at most 4096 pixels a side, as a text's look
                if (look.size() > 8 * 1024 * 1024 || !lookSize.isValid() || lookSize.width() > 4096 || lookSize.height() > 4096)
                    lookSize = {};
            }
            if (lookSize.isEmpty())
                look.clear();
            m_clipboard->copyFormula(text, forms.value(form), look, lookSize, m_settings.clipboard && !m_clipboardPaused);
            done({{{u"formula"_s, true}}});
        }});
    // An entry of the history onto the clipboard again (编辑's copy of a
    // picture left as it was), which moves it to the top.
    tools.push_back({u"clipboard_copy_entry"_s, plugin::Permission::ClipboardWrite,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_clipboard->pasteEntry(arguments.value(u"id"_s).toInteger(), nullptr))
                done(toolError(u"No such entry"_s));
            else
                done({});
        }});
    // Visual screenshot history panel (GitHub #921, #940): lets the capture plugin merge
    // clipboard-stored screenshots and their recognized OCR text into its overview, plus
    // OCR text of recent non-screenshot clipboard images so pinned clipboard images stay searchable.
    tools.push_back({u"screenshot_history"_s, plugin::Permission::ClipboardRead,
        [this](const QString& caller, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (caller != kScreenshotPlugin) {
                done(toolError(u"Not allowed for this plugin"_s));
                return;
            }
            QJsonArray items;
            QJsonArray imageOcr;
            const int limit = std::clamp(arguments.value(u"limit"_s).toInt(200), 1, 500);
            if (m_clipStore && m_clipStore->isOpen()) {
                ClipFilter filter;
                filter.screenshots = true;
                const std::vector<Clip>& clips = m_clipStore->clips();
                for (const int i : m_clipStore->find(filter)) {
                    if (items.size() >= limit)
                        break;
                    const Clip& c = clips[static_cast<std::size_t>(i)];
                    const QString file = m_clipStore->imagePath(c.id);
                    if (file.isEmpty())
                        continue;
                    items.append(QJsonObject {
                        {u"id"_s, c.id},
                        {u"file"_s, QDir::toNativeSeparators(file)},
                        {u"ocr"_s, c.ocr},
                        {u"width"_s, c.width},
                        {u"height"_s, c.height},
                        {u"created"_s, c.created},
                        {u"used"_s, c.used},
                        {u"read"_s, c.read},
                    });
                }
                ClipFilter imageFilter;
                imageFilter.category = ClipFilter::Category::Images;
                for (const int i : m_clipStore->find(imageFilter)) {
                    if (imageOcr.size() >= 100)
                        break;
                    const Clip& c = clips[static_cast<std::size_t>(i)];
                    if (c.kind != ClipKind::Image || c.screenshot || !c.read || c.ocr.isEmpty())
                        continue;
                    imageOcr.append(QJsonObject {
                        {u"width"_s, c.width},
                        {u"height"_s, c.height},
                        {u"created"_s, c.created},
                        {u"used"_s, c.used},
                        {u"ocr"_s, c.ocr},
                    });
                }
            }
            done({{{u"items"_s, items}, {u"imageOcr"_s, imageOcr}}});
        }});
    tools.push_back({u"screenshot_history_remove"_s, plugin::Permission::ClipboardWrite,
        [this](const QString& caller, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (caller != kScreenshotPlugin) {
                done(toolError(u"Not allowed for this plugin"_s));
                return;
            }
            const qint64 id = arguments.value(u"id"_s).toInteger();
            if (id <= 0) {
                done(toolError(u"id must be positive"_s));
                return;
            }
            m_clipboard->removeEntries({id});
            done({{{u"removed"_s, true}}});
        }});
    // 识别文字并搜索: the launcher with the words. `toggle` (0.74.0, the
    // gestures' 搜索框, GitHub #605): shown or hidden as the tray icon does
    // it, where the shortcut shows it; the text is not used then. It went by
    // the taskbar button's event before, which puts the launcher over the
    // taskbar with the row of apps opened most, not where its user has it.
    tools.push_back({u"show_launcher"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (arguments.value(u"screenshots"_s).toBool()) {
                const QString keyword = screenshotKeyword();
                if (keyword.isEmpty()) {
                    m_messages->showNotification(tr("截图历史暂不可用"),
                        tr("请启用截图插件，并在“剪贴板”中确认截图历史关键词。"));
                } else {
                    m_launcher->setScope(Launcher::All);
                    showLauncher(keyword + u' ');
                }
            } else if (arguments.value(u"toggle"_s).toBool()) {
                beginTrigger(TriggerSource::Command, ::GetTickCount64());
                toggleLauncher();
            } else {
                if (arguments.value(u"scope"_s).toString() == u"content"_s)
                    m_launcher->setScope(Launcher::Content);
                showLauncher(arguments.value(u"text"_s).toString().left(1000));
            }
            done({});
        }});
    tools.push_back({u"show_clipboard"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject&, std::function<void(mcp::ToolResult)> done) {
            showClipboard();
            done({});
        }});
    // 识别文字并翻译 (GitHub #191): a translate plugin's answer to the
    // text, handed back to the plugin that asked, which shows it itself (the
    // capture's OCR window). The text keeps its line breaks: paragraphs.
    // "state": ok with "text"; service (no service or key set up yet);
    // plugin (none installed, or "off": true, installed but off); failed
    // with "message". Nothing is shown here. Any plugin that says it
    // translates will do (GitHub #340), the official one first: one not set
    // up, or failing, hands over to the next; the first one's answer stands
    // when none could. `setup`: the settings instead, at the card of the
    // one asked first (where it is set up, or switched on), or at the
    // official one's entry in the library when there is none.
    tools.push_back({u"translate_text"_s, plugin::Permission::Ui,
        [this](const QString& caller, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            std::vector<plugin::Catalog::Translator> installed;
            if (m_pluginHost)
                installed = m_pluginHost->catalog().translators();
            const auto on = std::ranges::find_if(installed, [&](const plugin::Catalog::Translator& t) {
                return m_pluginHost->catalog().enabled(t.pluginId);
            });
            if (arguments.value(u"setup"_s).toBool()) {
                if (on != installed.end())
                    showPluginSettings(on->pluginId);
                else if (!installed.empty())
                    showPluginSettings(installed.front().pluginId);
                else
                    showSettings([](QQuickWindow* window) {
                        QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(u"winshun.translate"_s)));
                    });
                done({});
                return;
            }
            const QString text = arguments.value(u"text"_s).toString().trimmed().left(4000);
            if (text.isEmpty()) {
                done(toolError(u"text is empty"_s));
                return;
            }
            if (!m_pluginHost) {
                done({QJsonObject {{u"state"_s, u"plugin"_s}}});
                return;
            }
            // `dictionary`: what the translator's dictionary says of the text too, for a
            // bubble that shows it under the translation (the gestures' 划词翻译, #731).
            // `target`: optional 2-letter language code ("zh", "en", "ja", ...) to override auto.
            const QString target = arguments.value(u"target"_s).toString().trimmed().toLower();
            const QString token = arguments.value(u"previewToken"_s).toString();
            std::function<void(const QString&)> preview;
            if (!token.isEmpty() && token.size() <= 64) {
                preview = [send = m_pluginHost->notifier(caller, u"translationPreview"_s), token](const QString& prefix) {
                    send({{u"token"_s, token}, {u"text"_s, prefix}});
                };
            }
            plugin::translateText(
                *m_pluginHost, text, [done](const QJsonObject& answer) { done({answer}); },
                arguments.value(u"dictionary"_s).toBool(), target == u"auto"_s ? QString() : target, std::move(preview));
        }});
    // 识别文字并网页搜索 / 语音指定站点搜索: Win顺's default or named web search.
    tools.push_back({u"web_search"_s, plugin::Permission::WinshunOpen,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"text"_s).toString().simplified();
            const QString site = arguments.value(u"site"_s).toString().simplified().left(100);
            if (text.isEmpty()) {
                done(toolError(u"text is empty"_s));
                return;
            }
            const bool truncated = arguments.value(u"truncated"_s).toBool();
            const voicematch::WebSearchResolution res = voicematch::resolveWebSearch(activeWebShortcuts(), site, text, truncated);
            if (res.status == voicematch::WebSearchResolution::Status::Ok) {
                openBrowserUrl(res.url);
                done({QJsonObject {{u"ok"_s, true}, {u"siteName"_s, res.siteName}, {u"url"_s, res.url}}});
                return;
            }
            if (res.status == voicematch::WebSearchResolution::Status::UnknownSite) {
                if (m_messages)
                    m_messages->showNotification(tr("网页搜索中未找到“%1”").arg(site),
                        tr("点击打开网页搜索设置，添加这个网站后就能直接语音搜索。"), [this] { showWebSettings(); });
                done({QJsonObject {{u"ok"_s, false}, {u"state"_s, u"unknown_site"_s}, {u"site"_s, site}}});
                return;
            }
            if (m_messages)
                m_messages->showNotification(tr("网页搜索插件未启用"),
                    tr("请在设置 → 插件中安装并启用网页搜索，并添加要搜索的网站。"), [this] { showWebSettings(); });
            done(toolError(tr("网页搜索插件未启用或没有可用的网站，请在设置 → 插件中安装并启用网页搜索")));
        }});
    // Open a trusted user app (Start Menu, Store/MSIX, desktop shortcut, portable
    // software folder, user alias), favorite (folder/file/app/web link), or
    // configured website home page for official plugins (e.g. voice commands).
    tools.push_back({u"open_target"_s, plugin::Permission::WinshunOpen,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!plugin::officialPluginId(pluginId)) {
                done(toolError(u"open_target is restricted to official WinShun plugins"_s));
                return;
            }
            const QString query = arguments.value(u"query"_s).toString().simplified().left(200);
            if (query.isEmpty()) {
                done(toolError(u"query is empty"_s));
                return;
            }
            const std::shared_ptr<const AppList> appsPtr = m_apps ? m_apps->apps() : nullptr;
            const AppList emptyApps;
            const FavoriteList emptyFavs;
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const QStringList history = m_history ? m_history->ranked(query, now) : QStringList {};
            const History::Affinities affinities = m_history ? m_history->affinities(query, now) : History::Affinities {};
            const voicematch::LaunchTarget match = voicematch::resolveLaunchTarget(
                query, appsPtr ? *appsPtr : emptyApps, m_favorites ? m_favorites->items() : emptyFavs,
                activeWebShortcuts(), history, affinities);

            if (match.status == voicematch::LaunchTarget::Status::Ambiguous) {
                done({QJsonObject {{u"ok"_s, false}, {u"state"_s, u"ambiguous"_s}}});
                return;
            }
            if (match.status != voicematch::LaunchTarget::Status::Matched
                || (match.kind != voicematch::LaunchTarget::Kind::DefaultBrowser && match.target.isEmpty())) {
                done({QJsonObject {{u"ok"_s, false}, {u"state"_s, u"not_found"_s}}});
                return;
            }

            QString kindStr = u"app"_s;
            QString displayName = match.displayName;
            switch (match.kind) {
            case voicematch::LaunchTarget::Kind::App:
            case voicematch::LaunchTarget::Kind::FavoriteApp:
                kindStr = u"app"_s;
                shell::launchApp(match.target, false);
                break;
            case voicematch::LaunchTarget::Kind::FavoriteFolder:
            case voicematch::LaunchTarget::Kind::FavoriteFile:
                kindStr = match.kind == voicematch::LaunchTarget::Kind::FavoriteFolder ? u"folder"_s : u"file"_s;
                shell::open(match.target, false);
                break;
            case voicematch::LaunchTarget::Kind::WebPage:
                kindStr = u"web"_s;
                openBrowserUrl(match.target);
                break;
            case voicematch::LaunchTarget::Kind::DefaultBrowser: {
                QString browser = m_settings.webBrowser;
                if (browser.isEmpty() || !QFileInfo::exists(browser))
                    browser = shell::defaultBrowserProgram();
                if (browser.isEmpty()) {
                    done({QJsonObject {{u"ok"_s, false}, {u"state"_s, u"not_found"_s}}});
                    return;
                }
                kindStr = u"browser"_s;
                displayName = shell::browserDisplayName(browser);
                if (displayName.isEmpty())
                    displayName = QCoreApplication::translate("ws::SettingsEditor", "默认浏览器");
                shell::launchApp(browser, false);
                break;
            }
            case voicematch::LaunchTarget::Kind::None:
                done({QJsonObject {{u"ok"_s, false}, {u"state"_s, u"not_found"_s}}});
                return;
            }
            if (match.recordHistory && m_settings.recordHistory && m_history)
                m_history->record(match.target, query, now);
            done({QJsonObject {{u"ok"_s, true}, {u"state"_s, u"opened"_s}, {u"kind"_s, kindStr},
                {u"name"_s, displayName}}});
        }});
    // Shut down, restart, sleep or hibernate the computer (system:power, 0.41.0;
    // the gestures plugin): `action` is shutdown, restart, sleep or hibernate.
    // A plugin's token has no shutdown privilege, so Win顺 does it, and forces
    // nothing: a program with unsaved work can still hold a shutdown up.
    tools.push_back({u"power"_s, plugin::Permission::SystemPower,
        [](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            power::run(pluginId, arguments, std::move(done));
        }});
    // The words selected in the window in front (selection:read, 0.41.0; the
    // gestures plugin): read by Win顺, as a plugin's job keeps it from other
    // programs' windows; never asked of Chromium or Firefox.
    tools.push_back({u"selected_text"_s, plugin::Permission::SelectionRead,
        [](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            selection::run(arguments, std::move(done));
        }});
    // ... and written over (selection:write, 0.99.18; the tools plugin's sums).
    tools.push_back({u"replace_selection"_s, plugin::Permission::SelectionWrite,
        [](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"text"_s).toString();
            if (text.isEmpty() || text.size() > 2 * selection::kMostCharacters) {
                done(toolError(u"text must be 1 to 8000 characters"_s));
                return;
            }
            selection::replace(text, arguments.value(u"was"_s).toString(), std::move(done));
        }});
    // A command set on a mouse gesture (processes; the gestures plugin 2.8):
    // `line` as the Run box runs it, with the user's normal rights, or as
    // administrator (`admin`, UAC asks); `hidden` with no window; `query`, the
    // text selected, where the line has {query}. `state`: ok, failed, or words
    // (cmd.exe would read some of them as its own, so nothing was run).
    tools.push_back({u"run_line"_s, plugin::Permission::Processes,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString line = arguments.value(u"line"_s).toString().trimmed();
            if (line.isEmpty() || line.size() > 8000) {
                done(toolError(u"line must be 1 to 8000 characters"_s));
                return;
            }
            shell::runCommandLine(line, arguments.value(u"query"_s).toString().left(4000), arguments.value(u"hidden"_s).toBool(),
                arguments.value(u"admin"_s).toBool(), [this, done = std::move(done)](shell::LineResult result) {
                    const QString state = result == shell::LineResult::Started ? u"ok"_s
                        : result == shell::LineResult::WordsRefused         ? u"words"_s
                                                                            : u"failed"_s;
                    QMetaObject::invokeMethod(this, [done, state] { done({QJsonObject {{u"state"_s, state}}}); }, Qt::QueuedConnection);
                });
        }});
    // A function of the screenshot plugin for a mouse gesture (winshun:open;
    // the gestures plugin 2.8): `item` as its `cap` list names it ("start"
    // 开始截图, "last" 贴图, "ocr" 识别屏幕文字), done as Enter on its row.
    // `state`: ok, or missing / off with the settings opened where that is put
    // right.
    tools.push_back({u"screenshot"_s, plugin::Permission::WinshunOpen,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString item = arguments.value(u"item"_s).toString();
            static const QRegularExpression name(u"^[A-Za-z]{1,32}$"_s);
            if (!name.match(item).hasMatch()) {
                done(toolError(u"item must name a screenshot function, like start, last or ocr"_s));
                return;
            }
            const QString id = kScreenshotPlugin.toString();
            if (!m_pluginHost || !m_pluginHost->catalog().find(id)) {
                showSettings([id](QQuickWindow* window) {
                    QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(id)));
                });
                done({QJsonObject {{u"state"_s, u"missing"_s}}});
            } else if (!m_pluginHost->catalog().enabled(id)) {
                showPluginSettings(id);
                done({QJsonObject {{u"state"_s, u"off"_s}}});
            } else {
                m_launcher->performPluginLink(u"winshun:plugin/%1/capture/%2"_s.arg(id, item));
                done({QJsonObject {{u"state"_s, u"ok"_s}}});
            }
        }});
    // GitHub #225: open_item opens files and folders only, so a link the
    // screenshot plugin read (a QR code) did nothing. Web and mail links,
    // as a plugin row's open allows them, with the user's normal rights.
    tools.push_back({u"open_url"_s, plugin::Permission::WinshunOpen,
        [](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString text = arguments.value(u"url"_s).toString().trimmed();
            const QUrl url(text, QUrl::StrictMode);
            const QString scheme = url.scheme().toLower();
            if (text.size() > 8192 || !url.isValid() || (scheme != u"http" && scheme != u"https" && scheme != u"mailto")
                || (scheme != u"mailto" && url.host().isEmpty())) {
                done(toolError(u"url must be an http, https or mailto link"_s));
                return;
            }
            shell::openUrl(text);
            done({});
        }});
    // 公式识别's model for the screenshot plugin, which may not go on the
    // network: `action` status, install (the OCR package first when it is
    // not there) or cancel; the answer is the model's state then
    // (FormulaModel::state), asked again while it is busy.
    tools.push_back({u"formula_model"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"formula_model is only for winshun.capture"_s));
                return;
            }
            FormulaModel* model = m_ocrPackage->formulaModel();
            const QString action = arguments.value(u"action"_s).toString(u"status"_s);
            if (action == u"install")
                model->download();
            else if (action == u"cancel")
                model->cancel();
            else if (action != u"status") {
                done(toolError(u"action must be status, install or cancel"_s));
                return;
            }
            done({model->state()});
        }});
    // Win+Shift+S for the screenshot (GitHub #820): `action` status, take or
    // give_back; the answer is who has it then (winShiftSState), asked again while "busy".
    tools.push_back({u"win_shift_s"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"win_shift_s is only for winshun.capture"_s));
                return;
            }
            const QString action = arguments.value(u"action"_s).toString(u"status"_s);
            QString state;
            if (action == u"take") {
                state = takeWinShiftS();
            } else if (action == u"give_back") {
                giveBackWinShiftS();
                state = winShiftSState();
            } else if (action == u"status") {
                state = winShiftSState();
            } else {
                done(toolError(u"action must be status, take or give_back"_s));
                return;
            }
            done({QJsonObject {{u"state"_s, state}}});
        }});
    tools.push_back({u"show_ocr_setup"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            // {"row": "language"}: the row where another language is picked.
            const bool language = arguments.value(u"row"_s).toString() == u"language";
            showSettings([language](QQuickWindow* window) {
                QMetaObject::invokeMethod(window, "showSetting",
                    Q_ARG(QVariant, window->property("clipboardPage")), Q_ARG(QVariant, QVariant(0)),
                    Q_ARG(QVariant, QVariant(language ? QCoreApplication::translate("OcrLanguageRow", "识别其他语言")
                                                      : QCoreApplication::translate("OcrPackageRow", "增强文字识别"))));
            });
            done({});
        }});
    // The cloud backup plugin (GitHub #276; winshun:backup): a backup of the
    // settings as 导出备份 makes it, into the plugin's data folder ({hash,
    // when, written}; nothing written when it is what the plugin has, `unless`);
    // and the backup in a file there checked and shown on the settings page,
    // as 从备份恢复 shows one, for the user to choose what of it to restore
    // (GitHub #502; Backup::restoreOffered).
    const auto backupTool = [](std::function<void(mcp::ToolResult)> done) {
        return [done = std::move(done)](const QJsonObject& result, const QString& error) {
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        };
    };
    tools.push_back({u"backup_export"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            m_backup->exportTool(dataDir, arguments, backupTool(std::move(done)));
        }});
    tools.push_back({u"backup_restore"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString& pluginId, const QString& dataDir, const QJsonObject& arguments,
            std::function<void(mcp::ToolResult)> done) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(pluginId) : nullptr;
            const QString from = e && e->manifest ? e->manifest->name.pick(m_language) : pluginId;
            m_backup->restoreTool(dataDir, arguments, from, backupTool(std::move(done)));
        }});
    // 多台电脑同步 through the cloud (the cloud backup plugin 1.3.0): this
    // computer's file for it to upload, and the others' it downloaded
    // (SettingsSync.h).
    tools.push_back({u"sync_export"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (m_sync)
                m_sync->exportTool(dataDir, arguments, backupTool(std::move(done)));
            else
                done(toolError(u"Win顺 is still starting"_s));
        }});
    tools.push_back({u"sync_merge"_s, plugin::Permission::WinshunBackup,
        [this, backupTool](const QString&, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (m_sync)
                m_sync->mergeTool(dataDir, arguments, backupTool(std::move(done)));
            else
                done(toolError(u"Win顺 is still starting"_s));
        }});
    // UIAccess Band-2 DWM mirror surface for winshun.capture over full-screen
    // Band-8 Store apps (e.g. Media Player): the plugin stays ordinary
    // Medium-IL, while protected WinShunService.exe hosts the Band-2 mirror.
    tools.push_back({u"capture_surface_open"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"capture_surface_open is only for winshun.capture"_s));
                return;
            }
            const DWORD pluginPid = m_pluginHost ? m_pluginHost->state(pluginId).pid : 0;
            bool hwndOk = false;
            const quint64 rawHwnd = arguments.value(u"window"_s).toString().toULongLong(&hwndOk, 10);
            const std::wstring pipe = arguments.value(u"pipe"_s).toString().toStdWString();
            if (!pluginPid || !hwndOk || !rawHwnd || !capsurface::isValidPipeName(pipe, pluginPid)) {
                done(toolError(u"invalid capture surface parameters"_s));
                return;
            }
            if (!m_captureSurface)
                m_captureSurface = std::make_unique<ServiceCaptureSurface>();
            QPointer<App> self(this);
            m_captureSurface->open(pluginPid, reinterpret_cast<HWND>(static_cast<std::uintptr_t>(rawHwnd)), pipe,
                [self, done = std::move(done)](ServiceCaptureSurface::Result result) mutable {
                    QMetaObject::invokeMethod(qApp, [self, done = std::move(done), result = std::move(result)]() mutable {
                        if (!self)
                            return;
                        if (result.ok) {
                            done({QJsonObject {{u"ok"_s, true}, {u"pid"_s, static_cast<qint64>(result.childPid)}}});
                        } else {
                            done({QJsonObject {{u"ok"_s, false}, {u"reason"_s, result.reason},
                                {u"error"_s, static_cast<qint64>(result.error)}}});
                        }
                    }, Qt::QueuedConnection);
                });
        }});
    tools.push_back({u"capture_surface_close"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject&, std::function<void(mcp::ToolResult)> done) {
            if (pluginId != kScreenshotPlugin) {
                done(toolError(u"capture_surface_close is only for winshun.capture"_s));
                return;
            }
            if (m_captureSurface)
                m_captureSurface->close();
            done({QJsonObject {{u"ok"_s, true}}});
        }});
    // Host-rendered native UI windows (`ui_open`, `ui_update`, `ui_close`):
    // plugins in any language get WinShun's real QML controls and all 4 themes
    // with zero GUI SDK dependencies while staying out-of-process.
    tools.push_back({u"ui_open"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_pluginUi) {
                done(toolError(u"Host UI is not available"_s));
                return;
            }
            QString error;
            const QJsonObject result = m_pluginUi->openWindow(pluginId, dataDir, arguments, &error);
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        }});
    tools.push_back({u"ui_update"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_pluginUi) {
                done(toolError(u"Host UI is not available"_s));
                return;
            }
            QString error;
            const QJsonObject result = m_pluginUi->updateWindow(pluginId, dataDir, arguments, &error);
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        }});
    tools.push_back({u"ui_close"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_pluginUi) {
                done(toolError(u"Host UI is not available"_s));
                return;
            }
            QString error;
            const QJsonObject result = m_pluginUi->closeWindow(pluginId, arguments, &error);
            done(error.isEmpty() ? mcp::ToolResult {result} : toolError(error));
        }});
    // Export WinShun-diagnostics.zip and reveal it in Explorer (ui permission,
    // used by voice commands when a user reports a bug or asks for diagnostic logs).
    tools.push_back({u"export_diagnostics"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject&, std::function<void(mcp::ToolResult)> done) {
            exportDiagnostics([done = std::move(done)](const QString& error) mutable {
                done(error.isEmpty() ? mcp::ToolResult {QJsonObject {{u"ok"_s, true}}} : toolError(error));
            });
        }});
    // Open WinShun's settings window, jumping to a named page, option row, or plugin card.
    tools.push_back({u"open_settings"_s, plugin::Permission::Ui,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            const QString page = arguments.value(u"page"_s).toString().trimmed();
            const QString row = arguments.value(u"row"_s).toString().trimmed();
            if (!row.isEmpty()) {
                const QString targetPage = (page.isEmpty() || page.startsWith(u"option/"_s) || page.startsWith(u"plugin/"_s))
                    ? u"general"_s
                    : page;
                showSettings([targetPage, row](QQuickWindow* window) {
                    QMetaObject::invokeMethod(window, "showSetting",
                        Q_ARG(QVariant, targetPage), Q_ARG(QVariant, -1), Q_ARG(QVariant, row));
                });
            } else if (page.isEmpty()) {
                showSettings();
            } else {
                showSettingsAt(winshunuri::parse(u"winshun://settings/"_s + page));
            }
            done({QJsonObject {{u"ok"_s, true}}});
        }});
    // Trigger one of WinShun's built-in system switches (bluetooth, wlan,
    // keep-awake, theme, hidden-files, file-extensions, volume).
    tools.push_back({u"system_switch"_s, plugin::Permission::SystemSettings,
        [this](const QString&, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!m_switches) {
                done(toolError(u"System switches are not available"_s));
                return;
            }
            const QString id = arguments.value(u"id"_s).toString();
            const QString action = arguments.value(u"action"_s).toString(u"toggle"_s);
            const int value = arguments.value(u"value"_s).toInt();
            SwitchIntent intent;
            if (action == u"on")
                intent.kind = SwitchIntent::Kind::On;
            else if (action == u"off")
                intent.kind = SwitchIntent::Kind::Off;
            else if (action == u"set") {
                intent.kind = SwitchIntent::Kind::SetLevel;
                intent.value = value;
            } else if (action == u"step") {
                intent.kind = SwitchIntent::Kind::StepLevel;
                intent.value = value;
            } else if (action == u"toggle") {
                intent.kind = SwitchIntent::Kind::Toggle;
            } else {
                done(toolError(u"action must be on, off, toggle, set or step"_s));
                return;
            }
            const Switches::Outcome outcome = m_switches->apply(id, intent);
            const bool ok = outcome == Switches::Outcome::Started || outcome == Switches::Outcome::Already
                || outcome == Switches::Outcome::Waiting;
            done({QJsonObject {{u"ok"_s, ok}, {u"outcome"_s, static_cast<int>(outcome)}}});
        }});
    // Toggle a safe WinShun feature setting (official plugins only, validated
    // through AiSettings; privacy-widening or AlwaysAsk options open Settings
    // for explicit user confirmation instead of flipping silently).
    tools.push_back({u"set_setting"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!plugin::officialPluginId(pluginId)) {
                done(toolError(u"set_setting is restricted to official WinShun plugins"_s));
                return;
            }
            const QString key = arguments.value(u"key"_s).toString().trimmed();
            const QJsonValue value = arguments.value(u"value"_s);
            const aisettings::Entry* entry = aisettings::find(key);
            if (!entry || !entry->writable()) {
                done(toolError(u"Unknown or read-only setting: "_s + key));
                return;
            }
            const QJsonArray changes {QJsonObject {{u"key"_s, entry->key}, {u"value"_s, value}}};
            const aisettings::Plan plan = aisettings::makePlan(aiState(), changes, aiEnv());
            if (!plan.problems.isEmpty()) {
                done(toolError(plan.problems.join(u"; "_s)));
                return;
            }
            if (plan.askAlways()) {
                showSettingsAt(winshunuri::parse(u"winshun://settings/option/"_s + entry->key));
                done({QJsonObject {{u"ok"_s, false}, {u"needsConfirm"_s, true}, {u"title"_s, entry->titleText()}}});
                return;
            }
            std::vector<std::pair<const aisettings::Entry*, QJsonValue>> rollback;
            for (const aisettings::Item& item : plan.items) {
                if (item.changed)
                    rollback.emplace_back(item.entry, item.oldValue);
            }
            if (rollback.empty()) {
                done({QJsonObject {{u"ok"_s, true}, {u"changed"_s, false}, {u"title"_s, entry->titleText()}}});
                return;
            }
            const AiApplyReport report = applyAiState(plan.result, rollback, false);
            if (!report.failed.isEmpty()) {
                done({QJsonObject {{u"ok"_s, false}, {u"title"_s, entry->titleText()},
                    {u"error"_s, report.failed.begin()->shown}}});
                return;
            }
            done({QJsonObject {{u"ok"_s, true}, {u"changed"_s, true}, {u"title"_s, entry->titleText()},
                {u"explorerRestart"_s, report.explorerRestart}}});
        }});
    // Enable or disable an installed WinShun plugin (official plugins only;
    // refuses to disable the calling plugin silently or bypass third-party
    // permission confirmation).
    tools.push_back({u"toggle_plugin"_s, plugin::Permission::Ui,
        [this](const QString& pluginId, const QString&, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (!plugin::officialPluginId(pluginId)) {
                done(toolError(u"toggle_plugin is restricted to official WinShun plugins"_s));
                return;
            }
            const QString id = arguments.value(u"id"_s).toString().trimmed();
            const bool enabled = arguments.value(u"enabled"_s).toBool();
            if (!m_pluginHost) {
                done(toolError(u"Plugin host is not available"_s));
                return;
            }
            const plugin::Entry* e = m_pluginHost->catalog().find(id);
            if (!e || !e->manifest) {
                showSettings([id](QQuickWindow* window) {
                    QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(id)));
                });
                done({QJsonObject {{u"ok"_s, false}, {u"missing"_s, true}}});
                return;
            }
            const QString name = e->manifest->name.pick(m_language);
            if (id == pluginId && !enabled) {
                showPluginSettings(id);
                done({QJsonObject {{u"ok"_s, false}, {u"needsConfirm"_s, true}, {u"name"_s, name}}});
                return;
            }
            if (enabled && !plugin::officialPluginId(id)) {
                const PluginConfig* cfg = m_settings.plugin(id);
                const QStringList confirmed = cfg ? cfg->confirmed : QStringList();
                if (confirmed.isEmpty() || !plugin::install::unconfirmed(*e->manifest, confirmed).isEmpty()) {
                    showPluginSettings(id);
                    done({QJsonObject {{u"ok"_s, false}, {u"needsConfirm"_s, true}, {u"name"_s, name}}});
                    return;
                }
            }
            Settings next = m_settings;
            next.pluginConfig(id).enabled = enabled;
            next.save();
            settingsEdited(next);
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
            done({QJsonObject {{u"ok"_s, true}, {u"id"_s, id}, {u"name"_s, name}, {u"enabled"_s, enabled}}});
        }});
    m_pluginHost->setAppTools(std::move(tools));
}

// The plugins' tools: not the AI's host (its switch is the AI's, and its
// engine would make the two cancel each other), one of their own, made
// when a plugin first asks (plugin::Tools, the plugin design §6.3).
plugin::Tools& App::pluginTools()
{
    if (!m_pluginTools) {
        m_pluginTools = std::make_unique<plugin::Tools>(toolServices(), m_apps.get(), m_places.get());
        m_pluginTools->setPolicy(mcpPolicy());
    }
    return *m_pluginTools;
}

// ---- 插件: the plugin host ------------------------------------------------------

void App::createPluginHost()
{
    const QString dataDir = Settings::dataDir();
    const QString appDir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    plugin::Host::Options options;
    options.userPluginDir = QDir::toNativeSeparators(pluginstorage::folder(dataDir));
    if (options.userPluginDir.isEmpty()) {
        qWarning("Plugin storage unavailable: catalog disabled");
        diagnostics::record(u"plugin-storage-unavailable"_s, {});
        setPluginRecoveryState(tr("插件存储位置不可用。请检查磁盘连接和文件夹权限，然后重启 Win顺。"), false);
        return;
    }
    options.profileDir = dataDir;
    if (QFileInfo::exists(appDir + u"\\plugins"_s))
        options.bundledPluginDir = appDir + u"\\plugins"_s;
    options.maxResident = m_settings.pluginMaxResident; // the user's cap on resident plugins, 0 for none (GitHub #252)
    options.logPath = dataDir + u"\\plugins.log"_s;
    options.runnerExe = appDir + u"\\WinShunPluginHost.exe"_s;
    options.appDir = appDir;
    options.locale = m_language;
    options.theme = isDarkMode() ? u"dark"_s : u"light"_s;
    options.version = QStringLiteral(WINSHUN_VERSION);
    options.appearance = pluginLook();
    // A launcher sliding out still appears in a screenshot (launcherShown
    // already says false). A shortcut with no launcher needs no such wait.
    options.launcherVisible = [this] { return m_window && m_window->isVisible() && !m_prewarming.load(); };
    // What an earlier run kept aside for a plugin that was running, and what an
    // interrupted swap left: before the host can start anything.
    const QList<plugin::updates::Applied> applied
        = PluginUpdates::prepare(dataDir, options.userPluginDir, QStringLiteral(WINSHUN_VERSION), [this](const QString& id) {
              const PluginConfig* c = m_settings.plugin(id);
              return std::pair<bool, QStringList>(c && c->enabled, c ? c->confirmed : QStringList());
          });
    m_pluginsUpdatedAtStart = static_cast<int>(
        std::ranges::count_if(applied, [](const plugin::updates::Applied& a) { return !a.dropped && a.error.isEmpty(); }));
    m_pluginHost = std::make_unique<plugin::Host>(options);
    FilePreview::setDesignCatalog(&m_pluginHost->catalog());
    m_pluginKeyRelay = std::make_unique<PluginHotkeys>([this](const QString& owner, const QString& key, quint64 pressedAt) {
        if (owner == kCommandKeysOwner)
            commandHotkey(key);
        else if (owner == kFavoriteKeysOwner)
            favoriteHotkey(key);
        else
            notifyPluginHotkey(owner, key, pressedAt);
    });
    {
        PluginUpdates::Options updateOptions;
        updateOptions.dataDir = dataDir;
        updateOptions.userDir = options.userPluginDir;
        updateOptions.bundledDir = options.bundledPluginDir;
        updateOptions.source = PluginUpdates::defaultSource();
        m_pluginUpdates = std::make_unique<PluginUpdates>(m_pluginHost.get(), updateOptions);
        m_pluginUpdates->setBusy([this] { return m_pluginRecoveryBusy || (m_updater && !m_updater->installStage().isEmpty()); });
        m_pluginUpdates->setPolicy(m_settings.pluginDeveloperMode, m_settings.plugins);
        m_pluginUpdates->setChecks(m_settings.autoUpdate);
        m_pluginUpdates->setAutomatic(m_settings.pluginAutoUpdate);
        connect(m_pluginUpdates.get(), &PluginUpdates::changed, this, &App::applyOwnPlaces);
        // A newer version that asks for permissions the user has not agreed to,
        // of a plugin that is on: told once per version, not over the settings
        // window (it shows them there).
        connect(m_pluginUpdates.get(), &PluginUpdates::consentNeeded, this, [this](const QStringList& ids) {
            if (m_settingsWindow && m_settingsWindow->isVisible())
                return;
            QString title = tr("%n 个插件的新版本要你同意新权限", "", static_cast<int>(ids.size()));
            if (ids.size() == 1) {
                const plugin::Entry* e = m_pluginHost->catalog().find(ids.front());
                title = tr("“%1” 的新版本要你同意新权限").arg(e && e->manifest ? e->manifest->name.pick(m_language) : ids.front());
            }
            m_messages->showNotification(title, tr("点这里查看并更新"), [self = QPointer(this)] {
                if (self)
                    self->showPluginUpdates();
            });
        });
    }
    {
        PluginCommands::Environment environment;
        environment.host = m_pluginHost.get();
        environment.updates = m_pluginUpdates.get();
        environment.locale = [this] { return m_language; };
        environment.configs = [this] { return m_settings.plugins; };
        environment.setSwitch = [this](const QString& id, bool on) { setPluginSwitch(id, on); };
        environment.askEnable = [this](const QString& id) {
            PluginSettings* page = pluginPage(id);
            if (page)
                page->setEnabled(id, true);
            return page != nullptr;
        };
        environment.askRemove = [this](const QString& id) {
            PluginSettings* page = pluginPage(id);
            if (page)
                page->uninstall(id);
            return page != nullptr;
        };
        environment.installFromLibrary = [this](const QString& id, std::function<void(PluginInstalled)> done) {
            // The library's tab at this plugin: its download and its questions show there.
            auto reply = std::make_shared<std::function<void(PluginInstalled)>>(std::move(done));
            showSettings([this, id, reply](QQuickWindow* window) {
                QMetaObject::invokeMethod(window, "showPluginLibrary", Q_ARG(QVariant, QVariant(id)));
                if (auto callback = std::exchange(*reply, {})) {
                    if (m_settingsEditor)
                        m_settingsEditor->plugins()->gallery()->installFor(id, std::move(callback));
                    else
                        callback({PluginInstalled::Step::Failed, id, {}, tr("打不开 Win顺 的设置窗口")});
                }
            });
            if (!m_pendingSettings && !m_settingsEditor) {
                if (auto callback = std::exchange(*reply, {}))
                    callback({PluginInstalled::Step::Failed, id, {}, tr("打不开 Win顺 的设置窗口")});
            }
        };
        environment.librarySource = PluginUpdates::defaultSource();
        environment.web = m_pluginUpdates->web();
        environment.keptList = dataDir + u"\\plugin-index.json"_s;
        m_pluginCommands = std::make_unique<PluginCommands>(std::move(environment));
    }
    connect(&m_pluginHost->catalog(), &plugin::Catalog::changed, this, &App::pluginsChanged);
    {
        PluginUiManager::Options uiOpts;
        // Taken when a window opens: createWindow makes the engine, after this.
        uiOpts.engine = [this] { return m_qml.get(); };
        uiOpts.stateFile = statePath();
        uiOpts.sendEvent = [this](const QString& id, const QJsonObject& event) {
            if (m_pluginHost)
                m_pluginHost->notify(id, u"ui/event"_s, event);
        };
        uiOpts.onUserInteraction = [this](const QString& id) {
            if (m_pluginHost)
                m_pluginHost->noteUserTrigger(id);
        };
        uiOpts.mayActivateForeground = [this](const QString& id) {
            if (!m_pluginHost)
                return false;
            return m_pluginHost->userRecentlyTriggered(id);
        };
        uiOpts.pluginDisplayName = [this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return e && e->manifest ? e->manifest->name.pick(m_language) : id;
        };
        uiOpts.pluginDefaultIcon = [this](const QString& id) -> QString {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            if (!e || !e->manifest || e->manifest->icon.isEmpty())
                return {};
            const plugin::ui::Context ctx {e->dir, {}};
            if (isDarkMode()) {
                const QFileInfo fi(e->manifest->icon);
                const QString darkRel = (fi.path() == u"." ? QString() : fi.path() + u'/')
                    + fi.completeBaseName() + u".dark."_s + fi.suffix();
                if (const QString darkUrl = plugin::ui::resolveSafeImage(darkRel, ctx); !darkUrl.isEmpty())
                    return darkUrl;
            }
            return plugin::ui::resolveSafeImage(e->manifest->icon, ctx);
        };
        uiOpts.pluginIsOfficial = [this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return (e && e->source == plugin::Entry::Source::Bundled) || id.startsWith(u"winshun."_s);
        };
        uiOpts.pluginDir = [this](const QString& id) {
            const plugin::Entry* e = m_pluginHost ? m_pluginHost->catalog().find(id) : nullptr;
            return e ? e->dir : QString();
        };
        uiOpts.isDarkMode = [this] { return isDarkMode(); };
        uiOpts.openUrl = [](const QString& url) { shell::openUrl(url); };
        uiOpts.copyText = [](const QString& text) { shell::copyText(text); };
        m_pluginUi = std::make_unique<PluginUiManager>(std::move(uiOpts), this);
        m_pluginHost->setHasHostWindow([this](const QString& id) {
            return m_pluginUi && m_pluginUi->hasVisibleWindow(id);
        });
    }
    const auto syncStatus = [this](const QString& id) {
        if (id != u"winshun.sync" || !m_clipboard)
            return;
        const auto report = m_pluginHost->state(id).report;
        const bool enabled = m_pluginHost->catalog().enabled(id);
        m_clipboard->setSyncStatus(!enabled ? QString() : report ? report->text : tr("打开剪贴板同步"),
            enabled && report && report->tone == u"ok", enabled && report ? report->badge : 0);
    };
    connect(m_pluginHost.get(), &plugin::Host::reportChanged, this, syncStatus);
    connect(m_pluginHost.get(), &plugin::Host::stateChanged, this, syncStatus);
    connect(m_pluginHost.get(), &plugin::Host::stateChanged, this, [this](const QString& id) {
        if (!m_pluginHost->catalog().enabled(id)) {
            m_pluginKeyRelay->remove(id);
            setPluginHotkeyErrors(id, {});
            m_trayMenus.erase(id);
            if (m_pluginUi)
                m_pluginUi->closePluginWindows(id);
        } else if (m_pluginHost->state(id).status == plugin::Host::State::Status::Running) {
            // Warm the plugin's tray submenu as soon as it is ready so the
            // very first right-click on the tray icon already includes it.
            prefetchTrayMenu(id);
        }
        // A deferred install completed later from the regular plugin page.
        if (!m_onboarding && id == u"winshun.capture" && m_settings.onboardingCapturePending
            && m_pluginHost->catalog().enabled(id)
            && m_pluginHost->state(id).status == plugin::Host::State::Status::Running) {
            m_settings.onboardingCapturePending = false;
            m_settings.save();
            if (m_settingsEditor)
                m_settingsEditor->setSettings(m_settings);
        }
    });
    setUpAppTools();
    // The shortcuts a plugin registers itself (the screenshot's): Win+Shift+S
    // and the global digits are left to it (applyTaskbarHotkeys, applyQuickPasteHotkeys).
    connect(m_pluginHost.get(), &plugin::Host::hotkeysChanged, this, [this](const QString& id, const QStringList& keys,
                const QHash<QString, QString>& commands) {
        // Before the plugin's register_hotkeys, next in its messages: a card's
        // copy of its own keys is let go of first.
        setPluginCommandKeys(id, commands);
        const auto had = m_pluginHotkeys.find(id);
        if (had == m_pluginHotkeys.end() ? keys.isEmpty() : had->second == keys)
            return;
        if (keys.isEmpty())
            m_pluginHotkeys.erase(id);
        else
            m_pluginHotkeys[id] = keys;
        updateDoubleTapActions();
        updateScreenshotPlugin();
        applyTaskbarHotkeys();
        applyQuickPasteHotkeys();
    });
    connect(m_pluginHost.get(), &plugin::Host::processExited, this, [this](const QString& id) {
        m_pluginKeyRelay->remove(id);
        setPluginHotkeyErrors(id, {});
        m_pluginTapActions.erase(id);
        if (m_pluginUi)
            m_pluginUi->closePluginWindows(id);
        if (id == kScreenshotPlugin && m_captureSurface)
            m_captureSurface->close();
        updateDoubleTapActions();
        m_trayMenus.erase(id);
        // The editor went with a lent picture open: its owner stops waiting.
        for (const auto& [session, edit] : m_pictureEdits.takeOf(id)) {
            if (edit.owner != id)
                pictureEdited(session, edit, {{u"saved"_s, false}});
        }
    });
    connect(m_pluginHost.get(), &plugin::Host::disabledAfterCrashes, this, [this](const QString& id) {
        const plugin::Entry* e = m_pluginHost->catalog().find(id);
        const QString name = e && e->manifest ? e->manifest->name.pick(m_language) : id;
        const plugin::Host::State state = m_pluginHost->state(id);
        m_messages->showNotification(tr("插件已停用"), state.startFailed
                ? tr("“%1” 启动不了，已停用：%2").arg(name, state.error)
                : tr("“%1” 连续崩溃，已停用。详见 plugins.log。").arg(name));
    });
    connect(m_pluginHost.get(), &plugin::Host::reloaded, this, [this](const QString& id) {
        const plugin::Entry* e = m_pluginHost->catalog().find(id);
        m_launcher->flash(tr("已重新加载 %1").arg(e && e->manifest ? e->manifest->name.pick(m_language) : id));
    });
    // A plugin's system notification (winshun/notify with "toast"; the host
    // held it to the "notifications" permission and to its pace, put its
    // name first and kept of its click only its own list, a local file or
    // folder and a copy it may make: ToastPolicy). A click does those as an
    // action's effects (Launcher::applyEffects: the open policy holds); its
    // own list shows the launcher with it, the keyboard on what came in on
    // top (openedFromToast). Nothing once the plugin is off. Win顺's own
    // notifications win over it (MessageWindow: it waits while one is up).
    connect(m_pluginHost.get(), &plugin::Host::toastRequested, this,
        [this](const QString& id, const QString& title, const QString& text, const plugin::Effects& click, bool silent) {
            std::function<void()> onClick;
            if (!click.isEmpty()) {
                onClick = [this, id, click] {
                    if (!m_pluginHost || !m_pluginHost->catalog().enabled(id))
                        return;
                    plugin::Effects effects;
                    QString query;
                    for (const plugin::Effect& e : click) {
                        if (e.kind == plugin::Effect::Kind::SetQuery)
                            query = e.text;
                        else if (e.kind != plugin::Effect::Kind::Hide && e.kind != plugin::Effect::Kind::Keep
                            && e.kind != plugin::Effect::Kind::Replace)
                            effects.push_back(e);
                    }
                    if (!query.isEmpty()) {
                        m_launcher->openedFromToast(id);
                        // Only a click on this transfer's notification may start
                        // receiving. Merely typing/pasting a query never does.
                        static const QRegularExpression receive(u"^\\S+ receive:([a-fA-F0-9-]{36})$"_s);
                        static const QRegularExpression calendarOpen(u"^cal open(?::(\\d{4}-\\d{2}-\\d{2}))?$"_s);
                        const auto match = receive.match(query);
                        const auto calMatch = calendarOpen.match(query);
                        if (id == u"winshun.sync" && match.hasMatch()) {
                            showLauncher();
                            m_launcher->runPluginCommand(id, u"sync"_s, u"receiveNotice"_s, match.captured(1), {});
                        } else if (id == u"winshun.calendar" && calMatch.hasMatch()) {
                            m_launcher->runPluginCommand(id, u"calendar"_s, u"open"_s, calMatch.captured(1), {});
                        } else {
                            showLauncher(query);
                        }
                    }
                    m_launcher->applyPluginEffects(id, effects);
                };
            }
            m_messages->showNotification(title, text, std::move(onClick), id, silent);
        });
    // A button on its card that shows its list (云备份's 查看备份): the
    // launcher with those words, over the settings window it was clicked in.
    connect(m_pluginHost.get(), &plugin::Host::statusQuery, this, [this](const QString& id, const QString& text) {
        if (m_pluginHost && m_pluginHost->catalog().enabled(id))
            showLauncher(text);
    });
    // 翻译's 打开本地模型: the other card, in the settings window it was
    // clicked in (the library's entry when that plugin is not installed).
    connect(m_pluginHost.get(), &plugin::Host::statusCard, this, [this](const QString&, const QString& card) { showPluginSettings(card); });
    // 本地模型's 复制接口地址: put on the clipboard as a row's Copy is.
    connect(m_pluginHost.get(), &plugin::Host::statusCopy, this, [](const QString&, const QString& text) { shell::copyText(text); });
    // Its winshun/tool calls: the plugins' own tools, made when first asked.
    plugin::ToolBridge bridge;
    bridge.call = [this](std::uint64_t callId, const QString& client, const QString& tool, const QJsonObject& arguments,
                      std::function<void(mcp::ToolResult)> done) { pluginTools().host().call(callId, client, tool, arguments, std::move(done)); };
    bridge.cancel = [this](std::uint64_t callId) {
        if (m_pluginTools)
            m_pluginTools->host().cancel(callId);
    };
    bridge.known = [this](const QString& tool) { return pluginTools().host().known(tool); };
    m_pluginHost->setToolBridge(std::move(bridge));
    pluginsChanged();
    m_pluginHost->catalog().setWatching(true); // a folder put into plugins\ is a plugin at once
    m_launcher->setPluginHost(m_pluginHost.get());
    // Host starts enabled eager plugins once their configuration has settled.
    // Restore moved features asynchronously too, without a ten-second gap.
    QTimer::singleShot(0, this, &App::installMovedPlugins);
    // On the way out: shutdown requests, two seconds, then the job ends them.
    // Not the two seconds when Windows ends the session (Qt says aboutToQuit
    // then too): they are the seconds the index needs to be saved.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_pluginUi)
            m_pluginUi->closeAll();
        if (m_pluginHost)
            m_pluginHost->shutdown(::GetSystemMetrics(SM_SHUTTINGDOWN) == 0);
    });
}

// The screenshot of a Win顺 before 0.17, on: the plugin winshun.capture,
// turned on with its settings (MovedPlugins.h), fetched with the others.
void App::moveCapture()
{
    if (!m_pluginHost || !m_settings.captureEnabled || m_settings.plugin(moved::kCapture))
        return;
    if (!moved::moveCaptureSettings(Settings::filePath(), m_pluginHost->options().dataRoot)) {
        qWarning() << "Screenshot: its settings not moved to the plugin; tried again at the next start";
        return;
    }
    PluginConfig config;
    config.id = moved::kCapture.toString();
    config.enabled = true;
    config.confirmed = moved::capturePermissions();
    m_settings.plugins.push_back(std::move(config));
    m_settings.captureEnabled = false; // gone from the file: not moved twice
    // Keep the host's recovery record until the plugin is available: an
    // offline upgrade must still give PrtScn back to Windows.
    m_settings.save();
    qInfo() << "Screenshot: its settings moved to the plugin" << moved::kCapture;
}

// 局域网传输, 按意思找 and the screenshot came with 0.16.0 and are in the
// plugin library now (GitHub #138, MovedPlugins.h): one the user had on is
// fetched from it, then started with their existing settings.
void App::setPluginRecoveryState(const QString& message, bool busy)
{
    m_pluginRecoveryMessage = message;
    m_pluginRecoveryBusy = busy;
    if (m_settingsEditor)
        m_settingsEditor->plugins()->setRecoveryState(message, busy);
}

void App::installMovedPlugins()
{
    if (!m_pluginHost || m_pluginRecoveryBusy)
        return;
    const plugin::Catalog& catalog = m_pluginHost->catalog();
    const QString dataDir = Settings::dataDir();
    const QStringList movedIds = moved::missing(catalog, m_settings.plugins);
    const QStringList pendingAll = backupfiles::pendingLibraryPlugins(dataDir);
    const QStringList restoredIds = moved::missingFrom(catalog, pendingAll);
    if (restoredIds != pendingAll)
        backupfiles::savePendingLibraryPlugins(dataDir, restoredIds);
    QStringList ids = movedIds;
    for (const QString& id : restoredIds) {
        if (!ids.contains(id))
            ids.push_back(id);
    }
    if (ids.isEmpty()) {
        setPluginRecoveryState({});
        return;
    }
    const bool fromBackupOnly = movedIds.isEmpty() && !restoredIds.isEmpty();
    QStringList names;
    for (const QString& id : ids)
        names.push_back(moved::name(id));
    setPluginRecoveryState(tr("正在从插件库恢复 %1。原来的设置和数据会保留。").arg(names.join(u"、"_s)), true);
    qInfo().noquote() << "Official plugins missing, installing from library:" << ids.join(u", "_s);
    QStringList claimed; // not changed from the background meanwhile
    if (m_pluginUpdates) {
        for (const QString& id : ids) {
            if (m_pluginUpdates->claim(id))
                claimed.push_back(id);
        }
    }
    moved::install(ids, m_pluginHost->options().userPluginDir, m_language,
        [self = QPointer(this), claimed, fromBackupOnly, dataDir](const QList<moved::Outcome>& outcomes) {
            if (!self)
                return;
            if (self->m_pluginUpdates) {
                for (const QString& id : claimed)
                    self->m_pluginUpdates->release(id);
            }
            if (!self->m_pluginHost)
                return;
            QStringList installed;
            QStringList failed;
            for (const moved::Outcome& o : outcomes) {
                if (o.error.isEmpty()) {
                    installed.push_back(o.name);
                    continue;
                }
                qWarning().noquote() << "Official plugin not installed from library:" << o.id << o.error;
                failed.push_back(tr("%1：%2").arg(o.name, o.offline ? tr("网络连接失败") : o.error));
            }
            if (!installed.isEmpty()) {
                self->m_pluginHost->catalog().scan();
                self->applyPlugins(); // its settings
                self->m_pluginHost->preload();
            }
            const QStringList pendingNow = backupfiles::pendingLibraryPlugins(dataDir);
            const QStringList stillPending = moved::missingFrom(self->m_pluginHost->catalog(), pendingNow);
            if (stillPending != pendingNow)
                backupfiles::savePendingLibraryPlugins(dataDir, stillPending);
            if (!installed.isEmpty() && failed.isEmpty()) {
                self->m_messages->showNotification(tr("插件已从插件库装好"),
                    fromBackupOnly
                        ? tr("%1 已从插件库为你装上，原来的设置已恢复。").arg(installed.join(u"、"_s))
                        : tr("%1 不再随 Win顺 自带，已经从插件库为你装上，设置照旧。").arg(installed.join(u"、"_s)));
            }
            self->setPluginRecoveryState(failed.isEmpty() ? QString()
                : tr("以下功能尚未恢复：%1。原来的设置和数据仍在，可以重试或从本地安装插件包。").arg(failed.join(u"；"_s)));
            if (!failed.isEmpty())
                self->m_messages->showNotification(tr("部分功能尚未恢复"), self->m_pluginRecoveryMessage, [self] {
                    if (!self)
                        return;
                    self->showSettings([](QQuickWindow* window) {
                        QMetaObject::invokeMethod(window, "showPage",
                            Q_ARG(QVariant, window->property("pluginsPage")), Q_ARG(QVariant, QVariant(0)));
                    });
                });
        });
}

void App::applySwitches()
{
    if (!m_pluginHost || !m_launcher)
        return;
    if (m_places) // 关机 and the like come with the plugin (GitHub #477)
        m_places->setPowerCommands(SwitchPlugin::powerCommands(*m_pluginHost));
    if (m_switches) // the plugin's 音量每次调整 (GitHub #593)
        m_switches->setLevelStep(SwitchPlugin::levelStep(*m_pluginHost));
    const QString provider = SwitchPlugin::provider(m_pluginHost->catalog());
    if ((m_switchPlugin && m_switchPlugin->id() == provider) || (!m_switchPlugin && provider.isEmpty()))
        return;
    m_launcher->setSwitches(nullptr, statePath());
    m_switches.reset();
    m_switchPlugin.reset();
    if (!provider.isEmpty()) {
        m_switchPlugin = std::make_unique<SwitchPlugin>(m_pluginHost.get(), provider);
        m_switches = std::make_unique<Switches>(m_switchPlugin->remote());
        m_switches->setLevelStep(SwitchPlugin::levelStep(*m_pluginHost));
        m_launcher->setSwitches(m_switches.get(), statePath());
        connect(m_switchPlugin.get(), &SwitchPlugin::changed, m_switches.get(), [this](const QString& id) {
            if (id.isEmpty())
                m_switches->refresh();
            else
                m_switches->refresh(id);
        });
        connect(m_switches.get(), &Switches::changed, this, [this](const QString& id) {
            if (id == u"keep-awake" && m_messages)
                m_messages->setTrayTooltip(trayTooltip());
        });
    }
    if (m_messages)
        m_messages->setTrayTooltip(trayTooltip());
}

// Win顺's own places (SystemCatalog::setOwnPlaces, GitHub #389, #390, #601): its
// settings, their pages and options, feature guides (for "帮助 <词>"), installed
// plugins, and uninstalled plugins from the cached/offline gallery list. Found
// in the search box, remembered and kept among the favorites as any place is;
// in Win顺's language, so again when that changes or plugins come and go.
void App::applyOwnPlaces()
{
    if (!m_places)
        return;
    const QString logo = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    PlaceList own {settingsPlace(tr("Win顺 设置"), logo)};
    // Its pages and options (GitHub #601), found as a plugin's settings are: with a word for settings,
    // or without one via an explicit help query ("帮助 <词>").
    std::ranges::move(aisettings::settingsPlaces(tr("Win顺 设置"), logo), std::back_inserter(own));
    std::ranges::move(aisettings::featurePlaces(logo), std::back_inserter(own));
    static const std::vector<plugin::Entry> kNone;
    QSet<QString> installedIds;
    for (const plugin::Entry& e : m_pluginHost ? m_pluginHost->catalog().entries() : kNone) {
        if (!e.usable())
            continue;
        installedIds.insert(e.id);
        const QString name = e.manifest->name.pick(m_language);
        PlaceInfo place;
        place.name = tr("%1 设置").arg(name.isEmpty() ? e.id : name);
        place.key = u"winshun/settings/plugin/"_s + e.id;
        place.command = kPluginSettingsCommand.toString() + e.id;
        place.kind = AppKind::Tool;
        place.icon = logo;
        // Found only with a word for settings or a help query (SearchEngine), so those may be keywords.
        // The id's last part only ("capture"): "winshun" begins every official one's, and would list them all.
        QStringList words {e.id.section(u'.', -1), e.manifest->name.zh, e.manifest->name.en, u"设置"_s, u"配置"_s,
            u"settings"_s, u"config"_s};
        for (const plugin::Command& cmd : e.manifest->commands) {
            words += cmd.keywords;
            words.append(cmd.title.zh);
            words.append(cmd.title.en);
        }
        words.removeAll(QString());
        words.removeDuplicates();
        place.ownKeywords = std::move(words);
        own.push_back(std::move(place));
    }
    // Uninstalled plugins from the local gallery cache or offline setup list (no network I/O):
    // clicking opens 插件 › 插件库 filtered to that plugin.
    if (const std::optional<plugin::gallery::Index> gallery
        = PluginGallery::loadLocalIndex(Settings::dataDir() + u"\\plugin-index.json"_s, QCoreApplication::applicationDirPath())) {
        for (const plugin::gallery::Item& item : gallery->items) {
            if (item.bundled || installedIds.contains(item.id) || item.pricing.model == plugin::gallery::PricingModel::Paid)
                continue;
            const QString name = item.name.pick(m_language);
            QString desc = item.description.pick(m_language).simplified();
            if (desc.size() > 64) {
                const qsizetype cut = desc.indexOf(u'。');
                desc = (cut > 0 && cut <= 64) ? desc.left(cut) : desc.left(63) + u'…';
            }
            PlaceInfo place;
            place.name = name.isEmpty() ? item.id : name;
            place.key = u"winshun/settings/plugin/"_s + item.id;
            place.command = kPluginSettingsCommand.toString() + item.id;
            place.kind = AppKind::Tool;
            place.icon = logo;
            const QString pricing = item.pricing.isPaid() ? PluginGallery::formatPricingTag(item.pricing, m_language) : QString();
            const QString lead = pricing.isEmpty() ? tr("插件库") : tr("插件库 · %1").arg(pricing);
            place.origin = desc.isEmpty() ? lead : lead + u" · "_s + desc;
            QStringList words {item.id.section(u'.', -1), item.name.zh, item.name.en, u"设置"_s, u"配置"_s,
                u"settings"_s, u"config"_s, u"插件"_s, u"plugin"_s};
            words += item.keywords;
            words += item.categories;
            words.removeAll(QString());
            words.removeDuplicates();
            place.ownKeywords = std::move(words);
            own.push_back(std::move(place));
        }
    }
    m_places->setOwnPlaces(std::move(own));
}

void App::pluginsChanged()
{
    if (m_applyingPlugins) {
        m_pluginsChangedDuringApply = true;
        return;
    }
    applyOwnPlaces();
    applySwitches();
    applyWebSearch();
    QHash<QString, QString> folders;
    for (const plugin::Entry& e : m_pluginHost->catalog().entries())
        folders.insert(e.id, e.dir);
    FileIconProvider::setPluginFolders(std::move(folders));
    pluginPicturesChanged(); // one installed or taken away
    applyCommandHotkeys(); // its commands' shortcuts with it
    applyFavoriteHotkeys(); // after them: a favorite's keys are not a command's
    const bool update = localSendNeedsUpdate(m_pluginHost->catalog());
    if (m_clipboard)
        m_clipboard->setLanSendAvailable(m_pluginHost->catalog().enabled(u"winshun.localsend"_s) && !update, update);
    shellmenu::applyLanSendAsync(m_pluginHost->catalog().enabled(u"winshun.localsend"_s) && !update);
    applyScreenshots();
    const QString dataDir = Settings::dataDir();
    const QStringList pendingAll = backupfiles::pendingLibraryPlugins(dataDir);
    const QStringList pendingMissing = moved::missingFrom(m_pluginHost->catalog(), pendingAll);
    if (pendingMissing != pendingAll)
        backupfiles::savePendingLibraryPlugins(dataDir, pendingMissing);
    if (!m_pluginRecoveryBusy && moved::missing(m_pluginHost->catalog(), m_settings.plugins).isEmpty() && pendingMissing.isEmpty())
        setPluginRecoveryState({});
}

void App::setPluginSwitch(const QString& id, bool on)
{
    PluginConfig& config = m_settings.pluginConfig(id);
    if (config.enabled == on)
        return;
    config.enabled = on;
    m_settings.save();
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings); // its copy, and the card's switch
    applyPlugins();
    m_backup->soon();
}

PluginSettings* App::pluginPage(const QString& id)
{
    showPluginSettings(id);
    return m_settingsEditor ? m_settingsEditor->plugins() : nullptr;
}

void App::applyPlugins()
{
    if (!m_pluginHost)
        return;
    m_pluginHost->setDeveloperMode(m_settings.pluginDeveloperMode);
    m_pluginHost->setMaxResident(m_settings.pluginMaxResident);
    if (m_pluginUpdates)
        m_pluginUpdates->setPolicy(m_settings.pluginDeveloperMode, m_settings.plugins);
    if (m_pluginTools)
        m_pluginTools->setPolicy(mcpPolicy());
    plugin::Catalog& catalog = m_pluginHost->catalog();
    QSet<QString> enabled;
    QHash<QString, QStringList> confirmed;
    for (const PluginConfig& c : m_settings.plugins) {
        if (c.enabled)
            enabled.insert(c.id);
        confirmed.insert(c.id, c.confirmed);
    }
    // What the user said yes to, before the switches: a plugin of theirs
    // whose newer version asks for more waits for their OK from the moment
    // it is on (Catalog::setConfirmed; the bundled ones are trusted).
    // Allowed ones that had been switched off after repeated crashes start
    // fresh, as when switched off and on (Host::setEnabled forgets them).
    // Suppress re-entrant pluginsChanged() during the batch so earlier
    // plugins in the loop never trigger applyLanSend(false) and delete the
    // SendTo shortcut right before winshun.localsend is enabled.
    const bool wasApplying = std::exchange(m_applyingPlugins, true);
    m_pluginsChangedDuringApply = false;
    {
        const auto finishBatch = qScopeGuard([this, wasApplying] { m_applyingPlugins = wasApplying; });
        for (const QString& id : catalog.setConfirmed(std::move(confirmed))) {
            if (enabled.contains(id))
                m_pluginHost->setEnabled(id, true);
        }
        // Through the host where the switch changes (it forgets a plugin's
        // crashes when it is turned on again), the catalog otherwise. The
        // switch, not enabled(): one waiting for the user's OK is still on.
        for (const plugin::Entry& e : catalog.entries()) {
            if (catalog.switchedOn(e.id) != enabled.contains(e.id))
                m_pluginHost->setEnabled(e.id, enabled.contains(e.id));
        }
        catalog.setEnabled(enabled); // the ones not installed yet count too
        m_pluginHost->setKeywordOverrides(PluginSettings::keywordOverrides(m_settings.plugins));
        applyWebSearch();
        m_pluginHost->setFavoriteKeywords(favoriteKeywords(*m_favorites)); // so do the favorites
        applyScreenshots(); // and the screenshot history's (Win顺's own)
        // Each plugin's settings: the INI's values by the manifest's types, the
        // passwords from the Credential Manager (never in the INI).
        for (const plugin::Entry& e : catalog.entries()) {
            if (!e.manifest || e.manifest->settings.isEmpty())
                continue;
            const PluginConfig* c = m_settings.plugin(e.id);
            m_pluginHost->setPluginSettings(e.id, plugin::secrets::settingsOf(e.id, *e.manifest, c ? c->settings : QList<std::pair<QString, QString>>()));
        }
    }
    if (std::exchange(m_pluginsChangedDuringApply, false)) {
        applyOwnPlaces();
        QHash<QString, QString> folders;
        for (const plugin::Entry& e : catalog.entries())
            folders.insert(e.id, e.dir);
        FileIconProvider::setPluginFolders(std::move(folders));
        const QString dataDir = Settings::dataDir();
        const QStringList pendingAll = backupfiles::pendingLibraryPlugins(dataDir);
        const QStringList pendingMissing = moved::missingFrom(catalog, pendingAll);
        if (pendingMissing != pendingAll)
            backupfiles::savePendingLibraryPlugins(dataDir, pendingMissing);
        if (!m_pluginRecoveryBusy && moved::missing(catalog, m_settings.plugins).isEmpty() && pendingMissing.isEmpty())
            setPluginRecoveryState({});
    }
    applyAiBridge(); // the cards' "给 AI 用" switches
    pluginPicturesChanged(); // 贴到屏幕 and 编辑 come and go with the screenshot plugin's switch
    applySwitches();
    const bool update = localSendNeedsUpdate(catalog);
    m_clipboard->setLanSendAvailable(catalog.enabled(u"winshun.localsend"_s) && !update, update);
    shellmenu::applyLanSendAsync(catalog.enabled(u"winshun.localsend"_s) && !update);
    applyScreenshots(); // and 截图历史
    restorePrintScreen();
    applyCommandHotkeys(); // the keywords in place: what the shortcuts type
    // The favorites' too: read at the start, before the rest of the app was there to register them and say why not.
    applyFavoriteHotkeys();
}

} // namespace ws
