// App's notification area menu, starting again, starting with Windows and administrator rights.
#include "App.h"
#include "AppParts.h"
#include "UiLanguage.h"
#include "UiFont.h"
#include "UiSize.h"
#include "WebSearchProvider.h"
#include "AiBridge.h"
#include "AppCatalog.h"
#include "BackupFiles.h"
#include "ClipBackupFiles.h"
#include "Diagnostics.h"
#include "DisplayDiagnostics.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "HostedExplorer.h"
#include "Host.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "MovedPlugins.h"
#include "PluginCommands.h"
#include "PluginSettings.h"
#include "PluginUpdates.h"
#include "ProxyAddress.h"
#include "Secrets.h"
#include "ServiceVolumeAccess.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "Switches.h"
#include "SystemCatalog.h"
#include "Tools.h"
#include "TrayMenu.h"
#include "Unc.h"
#include "Updater.h"
#include "UpdatePackage.h"
#include "WebDav.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/DisplaySetup.h"
#include "platform/SecuritySetup.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "BackgroundStatus.h"
#include "ActivityText.h"
#include "platform/Integrity.h"
#include "platform/MessageWindow.h"
#include "platform/Shell.h"
#include "platform/ShellMenu.h"
#include "SwitchPlugin.h"
#include "platform/HotkeyText.h"

#include <QClipboard>
#include <QDebug>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>

#include <windows.h>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

namespace {

constexpr DWORD kSlowMenuMs = 100; // a tray menu slower than this to appear is logged

enum TrayCommand {
    ShowCommand = 1,
    IndexInfo,
    AccessInfo, // the index service wanted and not reached: walking meanwhile
    ContentInfo,
    RebuildCommand,
    AutostartCommand,
    SettingsCommand,
    UpdateCommand,
    CheckUpdateCommand,
    RestartCommand,
    QuitCommand,
    ClipboardCommand,
    PauseClipboardCommand,
    KeepAwakeCommand, // 保持唤醒（到 16:42）: only while it is on; ends it
    PluginUpdatesCommand, // N plugins have a newer version
    PauseContentIndexCommand, // 暂停建立内容索引: while it is built, or paused
    GuideCommand, // 功能一览…
    PluginMenuCommand = 1000 // and up: the entries of the plugins' submenus (trayMenu)
};

} // namespace

void App::showTrayMenu()
{
    // The click that asked for the menu was the last input (tick count, ms).
    LASTINPUTINFO input {sizeof input};
    ::GetLastInputInfo(&input);
    const DWORD asked = ::GetTickCount();
    const bool ready = m_index->state() == IndexService::State::Ready;
    // What is going on, in the words the settings' 运行状况 card uses (loading
    // is not building: the snapshot is read, nothing is built).
    const QStringList doing = m_background->lines(2);
    const QString info = !doing.isEmpty() ? doing.first()
        : ready ? tr("已索引 %Ln 项", nullptr, static_cast<int>(m_index->itemCount()))
                : tr("正在加载索引…");
    const QString show = tr("打开 Win顺");
    std::vector<shell::MenuItem> items {
        {ShowCommand, m_settings.doubleCtrl && m_settings.doubleTapAction == u"launcher" ? show + u'\t' + doubleCtrlName() : show, false, true, true},
        {ClipboardCommand, m_clipboardShortcut.isEmpty() ? tr("剪贴板历史") : tr("剪贴板历史") + u'\t' + m_clipboardShortcut},
        {PauseClipboardCommand, tr("暂停记录剪贴板"), m_clipboardPaused, m_settings.clipboard},
        shell::MenuItem::separator(),
        {IndexInfo, info, false, false},
        {RebuildCommand, tr("重建索引")},
        shell::MenuItem::separator(),
        {AutostartCommand, tr("开机自动启动"), autostart::isEnabled()},
        {GuideCommand, tr("功能一览…")},
        {SettingsCommand, tr("设置…")},
        {CheckUpdateCommand, tr("检查更新…") + u'\t' + QCoreApplication::applicationVersion()},
        shell::MenuItem::separator(),
        {RestartCommand, tr("重新启动")},
        {QuitCommand, tr("退出")},
    };
    // A second job (content being read while the snapshot is saved, say).
    if (doing.size() > 1) {
        const auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == IndexInfo; });
        items.insert(at + 1, {ContentInfo, doing.at(1), false, false});
    }
    // The index service not reached (GitHub #21): said here, the reason in the settings.
    if (m_serviceWanted && m_index->volumeAccessKind() == ntfs::VolumeAccess::Kind::None) {
        const auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == IndexInfo; });
        QString text = tr("索引服务未连接，正在遍历文件夹");
        if (m_serviceState == ntfs::ServiceState::NotInstalled)
            text = m_foldersInEffect ? tr("没有索引服务，只索引选中的文件夹") : tr("没有索引服务，正在遍历文件夹");
        else if (m_serviceState == ntfs::ServiceState::Disabled)
            text = m_foldersInEffect ? tr("索引服务已停用，只索引选中的文件夹") : tr("索引服务已停用，正在遍历文件夹");
        else if (m_serviceState == ntfs::ServiceState::Starting)
            text = tr("正在等索引服务启动…");
        else if (m_foldersInEffect)
            text = tr("索引服务未连接，只索引选中的文件夹");
        items.insert(at + 1, {AccessInfo, text, false, false});
    }
    // The content index being built (a big round, not the few files written
    // lately), or paused: 暂停 / 继续 from here too, for a laptop running hot.
    if (m_settings.contentSearch && m_settings.contentIndex) {
        const ContentIndexer::Status content = m_index->contentIndexer()->status();
        if (m_settings.contentIndexPaused || (content.reading && content.total >= activity::kBigRound)) {
            const auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == RebuildCommand; });
            items.insert(at, {PauseContentIndexCommand, tr("暂停建立内容索引"), m_settings.contentIndexPaused});
        }
    }
    // The plugins' submenus (trayMenu: the screenshot's), under the
    // clipboard's: what each said as the icon was pressed (prefetchTrayMenus).
    std::vector<std::pair<QString, QString>> pluginChoices; // PluginMenuCommand + i: the plugin, its entry
    if (m_pluginHost) {
        auto at = std::ranges::find_if(items, [](const shell::MenuItem& i) { return i.id == PauseClipboardCommand; });
        for (const auto& [id, entries] : m_trayMenus) {
            const plugin::Entry* entry = m_pluginHost->catalog().find(id);
            if (!entry || !m_pluginHost->catalog().enabled(id) || entries.isEmpty())
                continue;
            // {id, title, checked, enabled, children} or {} for a line; two levels at most.
            const auto convert = [&](const QJsonArray& array, auto& self, int depth) -> std::vector<shell::MenuItem> {
                std::vector<shell::MenuItem> out;
                for (const QJsonValue& v : array) {
                    const QJsonObject o = v.toObject();
                    const QString title = o.value(u"title"_s).toString();
                    if (title.isEmpty()) {
                        // Not first, and not two together. By its words: a submenu's entry has no id either.
                        if (!out.empty() && !out.back().text.isEmpty())
                            out.push_back(shell::MenuItem::separator());
                        continue;
                    }
                    shell::MenuItem item {0, title, o.value(u"checked"_s).toBool(), o.value(u"enabled"_s).toBool(true)};
                    if (o.value(u"children"_s).isArray() && depth < 2) {
                        item.children = self(o.value(u"children"_s).toArray(), self, depth + 1);
                    } else {
                        item.id = PluginMenuCommand + static_cast<int>(pluginChoices.size());
                        pluginChoices.emplace_back(id, o.value(u"id"_s).toString());
                    }
                    out.push_back(std::move(item));
                }
                return out;
            };
            shell::MenuItem menu {0, entry->manifest->trayMenu.pick(m_language)};
            menu.children = convert(entries, convert, 1);
            if (menu.text.isEmpty() || menu.children.empty())
                continue;
            at = items.insert(at + 1, std::move(menu));
        }
    }
    // Win顺 keeps the computer awake: said at the top, and a click ends it. Not there when it is off.
    if (const SwitchState awake = m_switches ? m_switches->state(u"keep-awake") : SwitchState {};
        awake.on == SwitchState::Value::On) {
        items.insert(items.begin(),
            {{KeepAwakeCommand,
                 awake.until.isValid() ? tr("保持唤醒（到 %1）").arg(awake.until.time().toString(u"HH:mm"_s)) : tr("保持唤醒"),
                 true},
                shell::MenuItem::separator()});
    }
    if (m_pluginUpdates && m_pluginUpdates->count() > 0) // under the line for Win顺's own update, if there is one
        items.insert(items.begin(), {{PluginUpdatesCommand, tr("%n 个插件有新版本…", "", m_pluginUpdates->count())}, shell::MenuItem::separator()});
    if (m_updater->badge()) // at the top, where it is seen
        items.insert(items.begin(),
            {{UpdateCommand, tr("Win顺 %1 可以更新了…").arg(m_updater->availableVersion())}, shell::MenuItem::separator()});
    POINT pos {};
    ::GetCursorPos(&pos);
    const DWORD built = ::GetTickCount();
    // A slow menu leaves a line in the log: which part it waited on.
    for (auto& item : items) {
        char16_t glyph = 0;
        switch (item.id) {
        case ShowCommand: glyph = 0xE721; break;
        case ClipboardCommand: glyph = 0xE77F; break;
        case PauseClipboardCommand: case PauseContentIndexCommand: glyph = 0xE769; break;
        case IndexInfo: glyph = 0xE968; break;
        case ContentInfo: glyph = 0xE8A5; break;
        case AccessInfo: glyph = 0xE7BA; break;
        case RebuildCommand: glyph = 0xE895; break;
        case AutostartCommand: glyph = 0xE7E8; break;
        case GuideCommand: glyph = 0xEA80; break;
        case SettingsCommand: glyph = 0xE713; break;
        case CheckUpdateCommand: case UpdateCommand: case PluginUpdatesCommand: glyph = 0xE896; break;
        case KeepAwakeCommand: glyph = 0xE823; break;
        case RestartCommand: glyph = 0xE72C; break;
        case QuitCommand: glyph = 0xE8BB; break;
        default: if (!item.children.empty()) glyph = 0xEA86; break;
        }
        if (glyph)
            item.glyph = QString(QChar(glyph));
        item.secondary = item.id == IndexInfo || item.id == ContentInfo || item.id == AccessInfo;
    }
    QObject* theme = m_qml->singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
    const int chosen = traymenu::popup(m_messages->hwnd(), items, pos, theme, [&](HWND, HMENU) {
        const DWORD shown = ::GetTickCount();
        if (shown - input.dwTime >= kSlowMenuMs)
            qWarning().nospace() << "Tray menu shown " << shown - input.dwTime << " ms after the click: "
                                 << asked - input.dwTime << " ms until it was asked for, " << built - asked
                                 << " ms to build, " << shown - built << " ms for Windows to show it";
    });
    if (chosen != QuitCommand && chosen != RestartCommand)
        readAutostart(); // changed outside WinShun? Ready for the next time
    if (chosen >= PluginMenuCommand && chosen - PluginMenuCommand < static_cast<int>(pluginChoices.size())) {
        const auto& [plugin, entry] = pluginChoices[chosen - PluginMenuCommand];
        m_pluginHost->notify(plugin, u"menu"_s, {{u"id"_s, entry}}, true);
    }
    prefetchTrayMenus(); // what changed meanwhile, for a menu opened by the keyboard
    switch (chosen) {
    case ShowCommand:
        showLauncher();
        break;
    case ClipboardCommand:
        showClipboard();
        break;
    case PauseClipboardCommand:
        setClipboardPaused(!m_clipboardPaused);
        break;
    case PauseContentIndexCommand:
        setContentIndexPaused(!m_settings.contentIndexPaused);
        break;
    case RebuildCommand:
        m_index->rebuild();
        m_background->rebuildRequested();
        m_apps->refresh(true); // the apps too: what people mean by it (#207)
        m_messages->showNotification(tr("正在重建索引"), tr("可以照常搜索，完成后结果会自动更新。"));
        break;
    case AutostartCommand:
        setAutostart(!autostart::isEnabled());
        break;
    case GuideCommand:
        showSettingsAt(winshunuri::parse(u"winshun:settings/guide"_s));
        break;
    case SettingsCommand:
        showSettings();
        break;
    case KeepAwakeCommand:
        if (m_switches)
            (void)m_switches->apply(u"keep-awake", SwitchIntent {SwitchIntent::Kind::Off, 0});
        break;
    case UpdateCommand:
        showUpdate();
        break;
    case PluginUpdatesCommand:
        showPluginUpdates();
        break;
    case CheckUpdateCommand:
        // A version already known is shown at once; otherwise the dialog says "checking".
        if (!m_updater->available())
            m_updater->check(true);
        showUpdate();
        break;
    case RestartCommand:
        restart({u"--background"_s});
        break;
    case QuitCommand:
        QCoreApplication::exit(0);
        break;
    default:
        break;
    }
}

void App::restart(const QStringList& arguments, Elevation elevation)
{
    m_restartArguments = arguments;
    m_restartElevation = elevation;
    // From the settings: they open again where they were.
    if (arguments.contains(u"--settings"_s) && !arguments.contains(u"--settings-at"_s) && m_settingsWindow
        && m_settingsWindow->isVisible()) {
        QVariant place;
        if (QMetaObject::invokeMethod(m_settingsWindow, "place", Q_RETURN_ARG(QVariant, place)) && place.isValid())
            *m_restartArguments << u"--settings-at"_s << place.toString();
    }
    QCoreApplication::exit(0);
}

// Started by an in-app update's helper while 管理员直读 is set (main.cpp,
// GitHub #274), or after an update started by a copy run as administrator
// (#363: raised by hand for plugins that need it): restarted as
// administrator, as a manual start would have been, once the helper is done
// (it has seen this copy come up and cleared the old files away) and nothing
// of ours is open under the user's hands; someone still at work in Win顺 a
// minute later is asked instead (#400: they had waited unaware, and raised
// it by hand). UAC asks; declined, Win顺 comes back with normal rights
// (startAgain). Once: the mark is cleared.
void App::elevateOnceUpdated()
{
    auto* timer = new QTimer(this);
    timer->setInterval(1s);
    auto wait = std::make_shared<update::ElevationWait>();
    wait->started = update::ElevationWait::Clock::now();
    connect(timer, &QTimer::timeout, this, [this, timer, wait] {
        const bool helper = update::helperRunning();
        // Still wanted: the mode may have been changed meanwhile.
        const bool direct = m_settings.indexAccess == u"direct";
        const bool raised = update::elevatedBeforeUpdate(Settings::dataDir());
        const bool wanted = (direct || raised) && userIsAdministrator() && !integrity::processElevated();
        QStringList open;
        if (launcherShown())
            open << u"launcher"_s;
        if (m_settingsWindow && m_settingsWindow->isVisible())
            open << u"settings"_s;
        if (m_clipWindow && m_clipWindow->isVisible())
            open << u"clipboard"_s;
        const bool waitedBefore = wait->windowSeen.has_value();
        const auto now = update::ElevationWait::Clock::now();
        const update::ElevationStep step = wait->next(now, helper, wanted, !open.isEmpty());
        if (!waitedBefore && wait->windowSeen) {
            diagnostics::record(u"elevation-after-update-waiting"_s, {{u"windows"_s, open.join(u',')}});
            qWarning().noquote() << "Update: back as administrator once these are put away:" << open.join(u", ");
        }
        if (step == update::ElevationStep::Wait)
            return;
        timer->deleteLater();
        update::rememberElevation(Settings::dataDir(), false);
        const auto waited = wait->helperEnded ? std::chrono::duration_cast<std::chrono::seconds>(now - *wait->helperEnded)
                                              : std::chrono::seconds(0);
        diagnostics::record(u"elevation-after-update"_s,
            {{u"restart"_s, step == update::ElevationStep::Restart}, {u"asked"_s, step == update::ElevationStep::Ask},
                {u"waited_s"_s, static_cast<qint64>(waited.count())}, {u"helper_still_running"_s, helper},
                {u"direct_read"_s, direct}, {u"elevated_before_update"_s, raised}});
        qWarning() << "Update: back as administrator after the update:" << static_cast<int>(step) << "(direct read"
                   << direct << ", elevated before" << raised << ", waited" << waited.count() << "s )";
        if (step == update::ElevationStep::Restart)
            restart({u"--background"_s}, Elevation::Elevated);
        else if (step == update::ElevationStep::Ask)
            askToElevateAfterUpdate();
    });
    timer->start();
}

// The windows were still in use a minute after the update: one click from
// the notification, which also says why the plugins' cards show normal rights.
void App::askToElevateAfterUpdate()
{
    if (!m_messages)
        return;
    m_messages->showNotification(tr("Win顺 已更新"),
        tr("更新前它以管理员身份运行，现在是普通权限。点这里以管理员身份重新启动，Windows 会请你确认一次。"), [this] {
            const bool settingsOpen = m_settingsWindow && m_settingsWindow->isVisible();
            // The settings open again where they were (restart).
            restart({settingsOpen ? u"--settings"_s : u"--background"_s}, Elevation::Elevated);
        });
}

// ---- 索引方式: how the volumes are read (GitHub #21) --------------------------

void App::applyAutostartLevel()
{
    const std::optional<bool> task = autostart::taskElevated();
    // A portable copy upgraded in place: its task from before 0.8.0 runs it
    // elevated at login, while a double click runs it with normal rights now
    // (the manifest's asInvoker), with another way to the volumes and other
    // folders seen. The old way is kept, as the mode, said so in the
    // settings; another mode chosen rewrites the task. An installed copy's
    // task is rewritten by the installer (--take-autostart).
    if (task == true && m_settings.indexAccess == u"auto" && !Settings::portableFolder().isEmpty()) {
        m_settings.indexAccess = u"direct"_s;
        m_settings.save();
        m_accessTakenFromTask = true; // worded in refreshIndexAccess, once the language is applied
    }
    autostart::setElevated(m_settings.indexAccess == u"direct" && userIsAdministrator());
    reconcileAutostart(task);
}

void App::reconcileAutostart(const std::optional<bool>& task)
{
    const bool want = autostart::elevated();
    if (!task || *task == want)
        return;
    // Only an elevated process may: a task that runs elevated is refused to
    // one with normal rights even to make it run with those (or to delete
    // it; measured 2026-10-14, pitfalls), and one may not raise a task
    // either. The elevated copy does it as it starts: at login, by the very
    // task, or restarted as administrator from the settings.
    if (!integrity::processElevated())
        return;
    qWarning("WinShun: the autostart task now starts Win顺 %s", want ? "as administrator" : "with normal rights");
    autostart::setEnabled(true);
}

void App::setAutostart(bool on)
{
    autostart::setEnabled(on);
    // Windows refuses a process with normal rights to remove a task that
    // starts Win顺 elevated (管理员直读; GitHub #67: the switch would not
    // move): removed as administrator then, UAC asks.
    if (!on && autostart::isEnabled() && !integrity::processElevated()) {
        autostart::removeAsAdministrator([this](bool ran) {
            QMetaObject::invokeMethod(
                this,
                [this, ran] {
                    showAutostart();
                    if (autostart::isEnabled()) {
                        m_messages->showNotification(tr("开机自启没有关闭"),
                            ran ? tr("Windows 没有让 Win顺 删除它。")
                                : tr("它是以管理员身份设置的，关闭时要在 Windows 的提示里点“是”。"));
                    }
                },
                Qt::QueuedConnection);
        });
    }
    if (on && !autostart::isEnabled()) {
        m_messages->showNotification(tr("开机自启没有开启"),
            tr("Windows 或安全软件拦下了启动项设置。请检查安全软件的启动项防护；如仍无法开启，可在 设置 › 常规 › 诊断日志 导出 WinShun-diagnostics.zip 发给开发者。"));
    }
    showAutostart(); // what it is now, written or not
}

void App::readAutostart()
{
    autostart::refresh([this] { QMetaObject::invokeMethod(this, [this] { showAutostart(); }, Qt::QueuedConnection); });
}

void App::showAutostart()
{
    if (m_settingsEditor)
        m_settingsEditor->refreshAutostart();
}

} // namespace ws
