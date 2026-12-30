// App for AI programs: the MCP server and settings changed through it.
#include "App.h"
#include "AppParts.h"
#include "UiLanguage.h"
#include "UiFont.h"
#include "UiSize.h"
#include "AdminDialogHint.h"
#include "AdminTapHint.h"
#include "platform/OcrFiles.h"
#include "AiBridge.h"
#include "AppCatalog.h"
#include "BackupFiles.h"
#include "Grabber.h" // take_screenshot (MCP)
#include "ClipBackupFiles.h"
#include "ClipStore.h"
#include "Favorites.h"
#include "FilePreview.h"
#include "QuickLook.h"
#include "platform/ExplorerSelection.h"
#include "HostedExplorer.h"
#include "History.h"
#include "Host.h"
#include "TranslateText.h"
#include "IndexFolder.h"
#include "IndexService.h"
#include "KeyChord.h"
#include "Launcher.h"
#include "McpServer.h"
#include "McpTools.h"
#include "MovedPlugins.h"
#include "Pipe.h"
#include "PluginCommands.h"
#include "PluginSettings.h"
#include "PluginUpdates.h"
#include "SearchEngine.h"
#include "Secrets.h"
#include "SettingsEditor.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "TextField.h"
#include "Tools.h"
#include "Unc.h"
#include "UpdatePackage.h"
#include "WebDav.h"
#include "WindowFrame.h"
#include "WinShunUri.h"
#include "platform/Credentials.h"
#include "platform/ExternalPreview.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Http.h"
#include "platform/IdleTrim.h"
#include "platform/IniStore.h"
#include "platform/Integrity.h"
#include "platform/MessageWindow.h"
#include "platform/Power.h"
#include "platform/SelectedText.h"
#include "CaptureSurfaceProtocol.h"
#include "platform/Shell.h"
#include "platform/ShellMenu.h"
#include "SwitchPlugin.h"
#include "platform/SelectionMark.h"
#include "platform/TaskbarSearch.h"
#include "platform/TextCaret.h"
#include "platform/WinV.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"
#include "PrintScreen.h" // restorePrintScreen
#include "Version.h"

#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QOperatingSystemVersion>
#include <QScopeGuard>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickWindow>
#include <QScreen>

#include <windows.h>
#include <dwmapi.h>

#include <cmath>
#include <thread>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace appparts;

// ---- AI 助手: the MCP server --------------------------------------------------

namespace {

// Each call the AI clients make, in %LOCALAPPDATA%\WinShun\mcp.log (over
// 1 MB it becomes mcp.old.log and a new one starts).
void logMcpCall(const QString& line)
{
    const QString path = Settings::dataDir() + u"\\mcp.log"_s;
    if (QFile::exists(path) && QFile(path).size() > (1 << 20)) {
        const QString old = Settings::dataDir() + u"\\mcp.old.log"_s;
        QFile::remove(old);
        QFile::rename(path, old);
    }
    QFile file(path);
    if (file.open(QIODevice::Append | QIODevice::Text))
        file.write(line.toUtf8() + '\n');
}

QString clipKindName(ClipKind kind)
{
    switch (kind) {
    case ClipKind::Link:
        return u"link"_s;
    case ClipKind::Path:
        return u"path"_s;
    case ClipKind::Files:
        return u"files"_s;
    case ClipKind::Image:
        return u"image"_s;
    case ClipKind::Text:
        break;
    }
    return u"text"_s;
}

} // namespace

mcp::Policy App::mcpPolicy() const
{
    mcp::Policy policy;
    policy.allowOpen = m_settings.mcpAllowOpen;
    policy.allowClipboard = m_settings.mcpClipboard;
    policy.clipboardHistory = m_settings.clipboard; // without a history there is nothing to read
    policy.allowScreenshot = m_settings.mcpScreenshot;
    policy.settingsMode = m_settings.mcpSettings == u"auto" ? mcp::SettingsMode::Auto
        : m_settings.mcpSettings == u"off"                  ? mcp::SettingsMode::Off
                                                            : mcp::SettingsMode::Ask;
    policy.captureEnabled = screenshotPluginOn();
    policy.excludedPaths = m_settings.mcpExcludedPaths;
    policy.content = m_settings.contentSearch;
    policy.contentExtensions = m_settings.contentExtensions;
    policy.contentSizeLimits = m_settings.contentSizeLimits();
    policy.contentDocuments = m_settings.contentDocuments;
    policy.contentInLowPriority = m_settings.contentInLowPriority;
    policy.excludedTypes = m_settings.excludedTypes;
    policy.excludedFileNames = m_settings.excludedFileNames;
    policy.kindOrder = m_settings.resultKindOrder();
    return policy;
}

// What the tool hosts need from the app: the AI's (applyMcp) and the
// plugins' (pluginTools) alike, each on an engine of its own.
mcp::Services App::toolServices() const
{
    mcp::Services services;
    services.index = m_index.get();
    services.version = QStringLiteral(WINSHUN_VERSION);
    services.history = [this] { return m_history->items(); };
    services.open = [](const QString& path, std::function<void(bool)> done) { shell::open(path, false, std::move(done)); };
    services.reveal = [](const QString& path, std::function<void(bool)> done) {
        shell::reveal(path);
        done(true);
    };
    services.clipboard = [this](const mcp::ClipQuery& query) {
        std::vector<mcp::ClipSummary> out;
        ClipFilter filter;
        filter.query = query.query;
        for (const int row : m_clipStore->find(filter)) {
            const Clip& c = m_clipStore->clips()[static_cast<std::size_t>(row)];
            const QString kind = clipKindName(c.kind);
            if (query.kind != u"all" && kind != query.kind)
                continue;
            if (std::ssize(out) >= query.limit)
                break;
            mcp::ClipSummary summary;
            summary.id = c.id;
            summary.kind = kind;
            summary.text = c.text.left(query.maxChars);
            summary.chars = c.textLength;
            summary.created = c.created;
            summary.used = c.used;
            summary.source = c.source;
            if (const ClipGroup* group = c.group != 0 ? m_clipStore->group(c.group) : nullptr)
                summary.group = group->name;
            summary.pinned = c.group == ClipStore::kPinned;
            summary.width = c.width;
            summary.height = c.height;
            out.push_back(std::move(summary));
        }
        return out;
    };
    services.clipboardText = [this](qint64 id) -> std::optional<QString> {
        if (!m_clipStore->clip(id))
            return std::nullopt;
        return m_clipStore->payload(id).text;
    };
    services.screenshots = [this](const QString& query, int limit) {
        std::vector<mcp::ScreenshotSummary> out;
        if (!m_clipStore || !m_clipStore->isOpen())
            return out;
        ClipFilter filter;
        filter.screenshots = true;
        filter.query = query;
        for (const int row : m_clipStore->find(filter)) {
            if (std::ssize(out) >= limit)
                break;
            const Clip& c = m_clipStore->clips()[static_cast<std::size_t>(row)];
            out.push_back({c.id, c.created, c.width, c.height, c.ocr,
                m_clipStore->imagePending(c.id) ? QString() : m_clipStore->imagePath(c.id)});
        }
        return out;
    };
    services.log = [](const QString& line) { logMcpCall(line); };
    return services;
}

void App::confirmScreenshot(const mcp::ScreenshotRequest& request, std::function<void(mcp::ScreenshotTaken)> done)
{
    if (m_screenshotAsk) {
        done({u"Another screenshot request is waiting for the user's answer; try again later."_s});
        return;
    }
    // 1 is the primary monitor (Qt lists it first), then the others.
    const QList<QScreen*> screens = QGuiApplication::screens();
    QScreen* screen = nullptr;
    if (request.monitor == 0)
        screen = QGuiApplication::screenAt(QCursor::pos());
    else if (request.monitor <= screens.size())
        screen = screens[request.monitor - 1];
    if (!screen && request.monitor == 0)
        screen = QGuiApplication::primaryScreen();
    const auto* native = screen ? screen->nativeInterface<QNativeInterface::QWindowsScreen>() : nullptr;
    if (!screen || !native) {
        done({u"There is no monitor %1: this PC has %2."_s.arg(request.monitor).arg(screens.size())});
        return;
    }
    const int number = static_cast<int>(screens.indexOf(screen)) + 1;
    // Its pixels as Windows has them: logical size × scale rounds (1707 × 1.5 = 2561).
    MONITORINFO info {.cbSize = sizeof(MONITORINFO)};
    ::GetMonitorInfoW(static_cast<HMONITOR>(native->handle()), &info);
    const QSize pixels(info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top);
    const bool primary = screen == QGuiApplication::primaryScreen();
    auto ask = std::make_unique<ScreenshotAsk>();
    ask->done = std::move(done);
    ask->monitor = native->handle();
    ask->label = u"monitor %1 (%2x%3%4)"_s.arg(number).arg(pixels.width()).arg(pixels.height()).arg(primary ? u", primary"_s : QString());
    const QString words = tr("显示器 %1（%2 × %3%4）").arg(number).arg(pixels.width()).arg(pixels.height())
        .arg(primary ? tr("，主显示器") : QString());

    ask->frame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"ScreenshotConfirm"_s);
    QObject* object = component.createWithInitialProperties({
        {u"frame"_s, QVariant::fromValue(ask->frame.get())},
        {u"client"_s, request.client.trimmed().isEmpty() ? tr("一个 AI 客户端") : request.client.trimmed()},
        {u"monitor"_s, words},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << "take_screenshot: no confirmation window:" << component.errorString();
        delete object;
        ask->done({u"Win顺 could not ask the user, so no screenshot was taken."_s});
        return;
    }
    win::keepAlpha(window);
    window->create();
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    ask->frame->setWindow(window);
    const int signal = object->metaObject()->indexOfSignal("answered(int)");
    const int slot = metaObject()->indexOfMethod("screenshotAnswered(int)");
    if (signal >= 0 && slot >= 0)
        QObject::connect(object, object->metaObject()->method(signal), this, metaObject()->method(slot));
    win::moveToMonitorOf(window, screen->geometry().center());
    // In the middle of the work area, again when its wrapped text settles
    // its height (after the first layout, the window grew downwards).
    const auto centre = [window, screen = QPointer<QScreen>(screen)] {
        if (!screen)
            return;
        const QRect area = screen->availableGeometry();
        window->setPosition(area.center() - QPoint(window->width() / 2, window->height() / 2));
    };
    centre();
    connect(window, &QWindow::heightChanged, window, centre);
    ask->window = window;
    m_screenshotAsk = std::move(ask);
    window->show();
    window->raise();
    win::bringToFront(window);
    window->requestActivate();
    qInfo().noquote() << "take_screenshot: asking the user for" << m_screenshotAsk->label << "for" << request.client;
}

void App::screenshotAnswered(int how)
{
    std::unique_ptr<ScreenshotAsk> ask = std::move(m_screenshotAsk);
    if (!ask)
        return;
    // Gone after the signal that told it returned; its frame after it.
    if (ask->window) {
        // No fade-out: the grab below must not catch the dialog on its way out.
        win::disableTransitions(ask->window);
        ask->window->hide();
        ask->window->deleteLater();
    }
    ask->frame.release()->deleteLater();
    qInfo().noquote() << "take_screenshot:" << (how == 1 ? "allowed" : how == 0 ? "refused" : "no answer in time");
    if (how != 1) {
        ask->done({how == 0 ? u"The user refused the screenshot."_s
                            : u"The user did not answer within 30 seconds, so no screenshot was taken."_s});
        return;
    }
    const QString folder = QDir::tempPath() + u"/WinShun/mcp"_s;
    std::thread([monitor = ask->monitor, label = ask->label, done = std::move(ask->done), folder] {
        // The hidden dialog is off the screen once the desktop has composed twice.
        ::DwmFlush();
        ::DwmFlush();
        capture::Grabber grabber;
        QString report;
        const std::vector<capture::Grabber::Shot> shots = grabber.grab(&report);
        const auto shot = std::ranges::find_if(shots, [&](const capture::Grabber::Shot& s) { return s.monitor == monitor; });
        if (shot == shots.end() || shot->image.isNull()) {
            done({u"The monitor could not be captured (it may have been unplugged)."_s});
            return;
        }
        QDir().mkpath(folder);
        const QString path = folder + u"/screenshot-"_s
            + QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss-zzz"_s) + u".png"_s;
        if (!shot->image.save(path, "PNG")) {
            done({u"The screenshot could not be written to the temporary folder."_s});
            return;
        }
        done({{}, path, shot->image.width(), shot->image.height(), label});
    }).detach();
}

void App::applyMcp()
{
    if (!m_settings.mcp) {
        closeSettingsConfirm(); // a card for a call that goes with the host
        m_aiBridge.reset();
        m_mcpServer.reset();
        m_mcpHost.reset();
        m_mcpEngine.reset();
        m_mcpContentEngine.reset();
        refreshMcpStatus();
        return;
    }
    if (!m_mcpServer) {
        // Its own engine: an engine runs only its newest request, so one
        // shared with the launcher would drop the launcher's searches. And
        // one more for content searches (seconds), which a name search
        // (milliseconds) would otherwise wait behind: an AI agent runs
        // several ws commands at once. Made now: an idle engine is a dozen or
        // so sleeping threads (its worker and pool), no work for the CPU.
        m_mcpEngine = std::make_unique<SearchEngine>(m_index.get(), m_apps.get(), m_places.get());
        m_mcpContentEngine = std::make_unique<SearchEngine>(m_index.get());
        mcp::Services services = toolServices();
        services.engine = m_mcpEngine.get();
        services.contentEngine = m_mcpContentEngine.get();
        // The AI's alone: plugins never take pictures of the screen.
        services.takeScreenshot = [this](const mcp::ScreenshotRequest& request, std::function<void(mcp::ScreenshotTaken)> done) {
            confirmScreenshot(request, std::move(done));
        };
        // Likewise the AI's alone: the settings tools.
        services.getSettings = [this](const mcp::SettingsQuery& query) { return describeAiSettings(query); };
        services.planSettings = [this](const QJsonArray& changes) { return planAiSettings(changes); };
        services.confirmSettings = [this](const mcp::SettingsAsk& ask, std::function<void(mcp::SettingsAnswer, bool)> done) {
            confirmSettingsChange(ask, std::move(done));
        };
        services.cancelSettings = [this] { closeSettingsConfirm(); };
        services.applySettings = [this](const mcp::SettingsApply& apply, std::function<void(mcp::ToolResult)> done) {
            applyAiSettings(apply, std::move(done));
        };
        services.openSettings = [this](const QString& key, const QString& section) { return openAiSettings(key, section); };
        // ws plugin, the command line's alone.
        services.plugins = [this](const QString& tool, const QJsonObject& arguments, std::function<void(mcp::ToolResult)> done) {
            if (m_pluginCommands)
                m_pluginCommands->run(tool, arguments, std::move(done));
            else
                done({{}, true, u"Win顺's plugins are not available."_s});
        };
        m_mcpHost = std::make_unique<mcp::ToolHost>(std::move(services));
        m_mcpHost->setPolicy(mcpPolicy());
        m_mcpServer = std::make_unique<mcp::McpServer>(m_mcpHost.get(), QStringLiteral(WINSHUN_VERSION));
        connect(m_mcpServer.get(), &mcp::McpServer::sessionsChanged, this, &App::refreshMcpStatus);
        // ws calls: not one status line per call (an agent runs several a second),
        // and none at all while no settings window is there to show it.
        connect(m_mcpServer.get(), &mcp::McpServer::cliCalled, this, [this] {
            if (settingsShown() && !m_cliTallyTimer.isActive()) // hidden: read as it opens (refreshMcpStatus)
                m_cliTallyTimer.start();
        });
        connect(m_mcpHost.get(), &mcp::ToolHost::toolsChanged, this, &App::writeMcpToolsCache);
        DWORD error = 0;
        if (!m_mcpServer->listen(m_mcpPipe.isEmpty() ? pipe::defaultName() : m_mcpPipe.toStdWString(), &error))
            qWarning("MCP: cannot serve on the pipe (error %lu)", error);
        writeMcpToolsCache();
    } else {
        m_mcpHost->setPolicy(mcpPolicy());
    }
    applyAiBridge();
    refreshMcpStatus();
}

void App::applyAiBridge()
{
    if (!m_mcpHost || !m_pluginHost)
        return;
    if (!m_aiBridge)
        m_aiBridge = std::make_unique<plugin::AiBridge>(m_pluginHost.get(), m_mcpHost.get());
    plugin::AiBridge::Options options;
    options.enabled = m_settings.mcpPlugins;
    options.actions = m_settings.mcpPluginActions;
    for (const PluginConfig& c : m_settings.plugins) {
        if (!c.ai)
            options.excluded.insert(c.id);
    }
    m_aiBridge->setOptions(options);
}

void App::refreshMcpStatus()
{
    if (!m_settingsEditor)
        return;
    QString status;
    if (m_mcpServer && m_mcpServer->listening()) {
        QStringList names;
        for (const mcp::McpServer::SessionInfo& s : m_mcpServer->sessions()) {
            if (s.client.isEmpty())
                continue;
            const QString name = s.calls > 0 ? tr("%1（%2 次调用）").arg(s.client).arg(s.calls) : s.client;
            if (!names.contains(name))
                names.push_back(name);
        }
        status = names.isEmpty() ? tr("还没有 AI 客户端连接；连上以后显示在这里") : tr("已连接：%1").arg(names.join(u"、"_s));
    } else if (m_settings.mcp) {
        status = tr("没能建立连接通道，详见 WinShun.log");
    }
    m_settingsEditor->setMcpStatus(status);
    refreshCliTally();
}

void App::refreshCliTally()
{
    if (!m_settingsEditor)
        return;
    // The command line ws: its runs last a few milliseconds each and are not
    // listed as sessions; counted, with the last one's time (a clock time: it
    // does not go stale on the screen as "3 分钟前" would) and tool. Shown in
    // the 命令行 section, a row of its own: as a second line of the switch's
    // row it pushed that section down with the first run, from under the mouse.
    QString text;
    if (m_mcpServer && m_mcpServer->listening()) {
        const mcp::McpServer::CliTally& tally = m_mcpServer->cliTally();
        if (tally.calls > 0) {
            const QLocale locale;
            const QString when = tally.lastCall.date() == QDate::currentDate() ? locale.toString(tally.lastCall.time(), QLocale::ShortFormat)
                                                                              : locale.toString(tally.lastCall, QLocale::ShortFormat);
            text = tr("%1 次调用，最近 %2（%3）").arg(tally.calls).arg(when, tally.lastTool);
        }
    }
    m_settingsEditor->setCliTally(text);
}

void App::writeMcpToolsCache()
{
    if (!m_mcpHost)
        return;
    QFile file(Settings::dataDir() + u"\\mcp-tools.json"_s);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        file.write(QJsonDocument(m_mcpHost->tools()).toJson(QJsonDocument::Compact));
}

// ---- AI 助手: the settings tools (AiSettings) -----------------------------------------

aisettings::State App::aiState() const
{
    return {m_settings, autostart::isEnabled()};
}

// What only the app can tell the catalog.
aisettings::Env App::aiEnv() const
{
    aisettings::Env env;
    env.hotkeyValid = [](const QString& hotkey) {
        UINT modifiers = 0;
        UINT vk = 0;
        return MessageWindow::parseHotkey(hotkey, &modifiers, &vk);
    };
    env.isAdministrator = [] { return userIsAdministrator(); };
    env.isElevated = [] { return integrity::processElevated(); };
    env.fileManagerAvailable = [](const QString& manager) {
        for (const auto& [kind, name] : filemanager::kSettingNames) {
            if (manager == QLatin1StringView(name))
                return filemanager::installed(kind);
        }
        return false;
    };
    env.keywordOwner = [this](const QString& keyword) -> QString {
        if (!m_favorites)
            return {};
        const qsizetype i = typedFavoriteKeyword(m_favorites->items(), keyword);
        return i < 0 ? QString() : m_favorites->items()[i].name;
    };
    env.screenshotHistory = [this] { return screenshotPluginOn(); };
    return env;
}

// Only what is known already (no probing): cheap enough for the GUI thread.
QJsonObject App::aiFacts() const
{
    QJsonObject facts {{u"windows"_s, QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11 ? u"11"_s : u"10"_s},
        {u"ui_language"_s, m_language}, {u"windows_clipboard_history_on"_s, Settings::windowsClipboardHistory()},
        {u"running_as_administrator"_s, integrity::processElevated()}, {u"account_is_administrator"_s, userIsAdministrator()},
        {u"low_memory"_s, Settings::lowMemory()}, {u"monitors"_s, static_cast<int>(QGuiApplication::screens().size())},
        {u"taskbar_search_box_supported"_s, taskbar::SearchBox::supported()}};
    MEMORYSTATUSEX memory {sizeof memory};
    if (::GlobalMemoryStatusEx(&memory))
        facts.insert(u"memory_gb"_s, static_cast<int>(std::llround(static_cast<double>(memory.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0))));
    if (const QScreen* screen = QGuiApplication::primaryScreen())
        facts.insert(u"primary_monitor_scale_percent"_s, static_cast<int>(std::lround(screen->devicePixelRatio() * 100)));
    QJsonArray managers;
    for (const auto& [kind, name] : filemanager::kSettingNames) {
        if (kind == filemanager::Kind::Custom ? !m_settings.fileManagerOpenCommand.isEmpty() : filemanager::installed(kind))
            managers.push_back(QString::fromLatin1(name));
    }
    facts.insert(u"file_managers"_s, managers);
    if (const auto previewer = extpreview::running())
        facts.insert(u"previewer_running"_s, *previewer == extpreview::Engine::QuickLook ? u"QuickLook"_s : u"Seer"_s);
    return facts;
}

mcp::ToolResult App::describeAiSettings(const mcp::SettingsQuery& query) const
{
    aisettings::Query q;
    q.sections = query.sections;
    q.keys = query.keys;
    q.words = query.words;
    q.changedOnly = query.changedOnly;
    QJsonObject out = aisettings::describe(aiState(), q);
    if (query.facts)
        out.insert(u"facts"_s, aiFacts());
    return {out};
}

mcp::SettingsPlan App::planAiSettings(const QJsonArray& changes) const
{
    const aisettings::Plan plan = aisettings::makePlan(aiState(), changes, aiEnv());
    mcp::SettingsPlan out;
    out.problems = plan.problems;
    for (const aisettings::Item& item : plan.items)
        out.items.push_back({item.entry->key, item.changed, item.askAlways, item.newValue, aisettings::itemJson(item)});
    return out;
}

void App::noteApplyProblem(const QString& key, const QString& problem)
{
    if (problem.isEmpty())
        m_applyProblems.remove(key);
    else
        m_applyProblems.insert(key, problem);
}

App::AiApplyReport App::applyAiState(const aisettings::State& wanted,
    const std::vector<std::pair<const aisettings::Entry*, QJsonValue>>& rollback, bool alwaysAllow)
{
    AiApplyReport report;
    m_applyProblems.clear();
    m_aiApplying = true; // what goes wrong is told in the answer, not in a balloon
    const auto finished = qScopeGuard([this] { m_aiApplying = false; });

    // The recipe of every change App makes to the settings itself: save, take
    // it as the editor would have (settingsEdited), show it in the window.
    const bool autostartBefore = autostart::isEnabled();
    Settings next = wanted.settings;
    if (alwaysAllow)
        next.mcpSettings = u"auto"_s; // the user ticked "from now on" on the card
    next.save();
    settingsEdited(next);
    if (m_settingsEditor)
        m_settingsEditor->setSettings(m_settings);
    if (wanted.autostart != autostartBefore) {
        autostart::setEnabled(wanted.autostart); // no UAC for an assistant's change: told below if it did not take
        showAutostart();
    }

    // What did not take is put back: a shortcut another program holds, a
    // Windows setting that could not be written.
    aisettings::State fixed {m_settings, wanted.autostart};
    bool putBack = false;
    for (const auto& [entry, before] : rollback) {
        const QString& key = entry->key;
        AiFailure failure;
        if (entry->type == aisettings::Type::Hotkey && !m_applyProblems.value(key).isEmpty()) {
            failure.why = u"Another program or Windows already uses that shortcut, so the setting stays %1."_s.arg(
                before.toString().isEmpty() ? u"empty"_s : u'"' + before.toString() + u'"');
            failure.shown = tr("被其他程序占用，未修改");
        } else if (key == u"Clipboard/WinV" && m_winVRegistryFailed) { // either way: taking it, or giving it back
            failure.why = m_settings.clipboardWinV
                ? u"Windows would not let Win顺 have Win+V (its registry setting could not be written)."_s
                : u"WinShun could not give Win+V back to Windows (its registry setting could not be written), so the setting stays on."_s;
            failure.shown = m_settings.clipboardWinV ? tr("Windows 不让 Win顺 用 Win+V，未修改") : tr("没能把 Win+V 还给 Windows，未修改");
        } else if (key == u"Taskbar/WinS" && m_winSRegistryFailed) {
            failure.why = m_settings.taskbarWinS
                ? u"Windows would not let Win顺 have Win+S (its registry setting could not be written)."_s
                : u"WinShun could not give Win+S back to Windows (its registry setting could not be written), so the setting stays on."_s;
            failure.shown = m_settings.taskbarWinS ? tr("Windows 不让 Win顺 用 Win+S，未修改") : tr("没能把 Win+S 还给 Windows，未修改");
        } else if (key == u"Launcher/Autostart" && autostart::isEnabled() != wanted.autostart) {
            failure.why = u"Windows did not take the change (the task in the Task Scheduler could not be %1), so autostart stays as it was."_s.arg(
                wanted.autostart ? u"made"_s : u"removed"_s);
            failure.shown = tr("Windows 没有接受，未修改");
            fixed.autostart = autostart::isEnabled(); // what it really is
        }
        if (!failure.why.isEmpty()) {
            report.failed.insert(key, failure);
            if (key != u"Launcher/Autostart") { // that one is no line of the settings file: `fixed` has it already
                aisettings::restore(*entry, fixed, before);
                putBack = true;
            }
            continue;
        }
        if (entry->effect == aisettings::Effect::ExplorerRestart) {
            const QString& state = key == u"Clipboard/WinV" ? m_winVState : m_winSState;
            if (state == u"waiting" || state == u"releasing") {
                report.explorerRestart = true;
                report.notes.insert(key, u"Takes effect once File Explorer restarts: Win顺 offers a button for it, or the user can sign out and in."_s);
            } else if (state == u"blocked") {
                report.notes.insert(key, u"The switch is off, but a registry setting Win顺 did not make (DisabledHotkeys) keeps Windows from using that shortcut. Win顺 leaves it alone; the settings page has a button that gives it back to Windows."_s);
            }
        } else if (entry->effect == aisettings::Effect::AppRestart) {
            report.notes.insert(key, u"Takes effect after Win顺 restarts."_s);
        } else if (entry->type == aisettings::Type::Hotkey && recordingHotkey()) {
            report.notes.insert(key, u"A shortcut is being recorded just now: this one is registered when that ends."_s);
        }
        if (key == u"Clipboard/QuickPaste" && !m_applyProblems.value(key).isEmpty())
            report.notes.insert(key, m_applyProblems.value(key)); // partial registration: name the unavailable digits
    }
    if (putBack) {
        fixed.settings.save();
        settingsEdited(fixed.settings);
        if (m_settingsEditor)
            m_settingsEditor->setSettings(m_settings);
        // The old shortcut is registered again just now: it may not come back
        // either (the other program took it in between).
        for (auto it = report.failed.begin(); it != report.failed.end(); ++it) {
            if (!m_applyProblems.value(it.key()).isEmpty())
                it->why += u" The earlier value could not be registered again either, so nothing holds that shortcut until Win顺 restarts or it is set again."_s;
        }
    }
    return report;
}

// Plans again against the settings as they are now: the card may have waited
// a minute, and the user may have used the settings window meanwhile. Only
// what the user was shown (apply.approved) is made: a change that comes to
// something else now, or to more, is refused whole.
void App::applyAiSettings(const mcp::SettingsApply& apply, std::function<void(mcp::ToolResult)> done)
{
    const QString mode = m_settings.mcpSettings;
    if (mode == u"off") { // switched off while the card waited
        done({{}, true, u"The user no longer allows AI to change settings. Nothing was changed."_s});
        return;
    }
    const aisettings::Plan plan = aisettings::makePlan(aiState(), apply.changes, aiEnv());
    if (!plan.problems.isEmpty()) {
        done({{}, true, u"Nothing was changed: the settings changed in the meantime and these no longer fit:\n- "_s + plan.problems.join(u"\n- "_s)});
        return;
    }
    std::vector<std::pair<const aisettings::Entry*, QJsonValue>> rollback;
    std::vector<const aisettings::Item*> made;
    for (const aisettings::Item& item : plan.items) {
        if (!item.changed)
            continue;
        rollback.emplace_back(item.entry, item.oldValue);
        made.push_back(&item);
    }
    const bool asApproved = made.size() == apply.approved.size()
        && std::ranges::all_of(made, [&](const aisettings::Item* item) {
               return std::ranges::any_of(apply.approved, [&](const mcp::ApprovedChange& a) {
                   return a.key.compare(item->entry->key, Qt::CaseInsensitive) == 0 && a.value == item->newValue;
               });
           });
    if (!asApproved) {
        done({{}, true, u"The settings changed while this was waiting, so it would no longer do what the user was shown. Nothing was changed; ask again."_s});
        return;
    }
    // Nothing was asked: the mode must still be auto, and nothing may ask always now.
    if (!apply.asked && (mode != u"auto" || plan.askAlways())) {
        done({{}, true, u"This change needs the user's approval now (the settings changed meanwhile). Nothing was changed; ask again."_s});
        return;
    }
    // "From now on" counts for a batch with nothing that asks always (the host checked as well).
    const bool always = apply.alwaysAllow && !plan.askAlways() && mode == u"ask";
    const AiApplyReport report = applyAiState(plan.result, rollback, always);

    QJsonArray results;
    QJsonArray batchItems;
    QJsonArray batchFailed;
    QStringList failures;
    QStringList failureNotes;
    for (const aisettings::Item* item : made) {
        const QString& key = item->entry->key;
        const bool failed = report.failed.contains(key);
        const QString note = failed ? report.failed.value(key).why : report.notes.value(key);
        QJsonObject result {{u"key"_s, key}, {u"title"_s, item->entry->titleText()}, {u"old"_s, item->oldValue},
            {u"new"_s, failed ? item->oldValue : item->newValue}, {u"effect"_s, QString::fromLatin1(aisettings::effectName(item->entry->effect))},
            {u"applied"_s, !failed}};
        if (!note.isEmpty())
            result.insert(u"note"_s, note);
        results.push_back(result);
        if (failed) {
            failures.push_back(u"%1: %2"_s.arg(key, note));
            const QString shown = report.failed.value(key).shown;
            failureNotes.push_back(u"%1：%2"_s.arg(item->entry->titleText(), shown));
            batchFailed.push_back(QJsonObject {{u"key"_s, key}, {u"title"_s, item->entry->titleText()}, {u"reason"_s, shown}});
            continue;
        }
        QJsonObject shown = aisettings::itemJson(*item);
        if (!note.isEmpty())
            shown.insert(u"note"_s, note);
        batchItems.push_back(shown);
    }
    qInfo().noquote() << "change_settings:" << apply.client << "changed" << batchItems.size() << "setting(s)"
                      << (failures.isEmpty() ? QString() : u"; not applied: "_s + failures.join(u"; "_s));
    if (batchItems.isEmpty()) {
        m_messages->showNotification(tr("AI 请求的修改没有生效"), failureNotes.join(u'\n'));
        done({{}, true, u"None of the changes took effect:\n- "_s + failures.join(u"\n- "_s)});
        return;
    }
    SettingsBatch batch;
    batch.id = ++m_settingsBatchIds;
    batch.client = apply.client;
    batch.reason = apply.reason;
    batch.items = batchItems;
    batch.failed = batchFailed;
    batch.explorerRestart = report.explorerRestart;
    m_settingsBatch = std::move(batch);
    showSettingsChangedNotice(*m_settingsBatch);

    QJsonObject out {{u"changed"_s, static_cast<int>(batchItems.size())}, {u"not_applied"_s, static_cast<int>(batchFailed.size())},
        {u"settings"_s, results}, {u"explorer_restart_needed"_s, report.explorerRestart},
        {u"undo_hint"_s, u"To undo, call change_settings again with each setting's old value. The user was told and can also press 撤销 on the notice for a few seconds."_s}};
    if (!failures.isEmpty())
        out.insert(u"warning"_s, u"Some changes did not take and stay as they were (see each setting's applied and note)."_s);
    if (always)
        out.insert(u"note"_s, u"From now on Win顺 changes settings for AI without asking each time; the user is told after each change and can undo it."_s);
    done({out});
}

QVariantMap App::SettingsBatch::toVariant() const
{
    return {{u"id"_s, id}, {u"client"_s, client}, {u"reason"_s, reason}, {u"count"_s, static_cast<int>(items.size())},
        {u"explorerRestart"_s, explorerRestart}, {u"items"_s, items.toVariantList()}, {u"failed"_s, failed.toVariantList()}};
}

// Puts back what the batch changed, where it still is what AI set (what the
// user changed since stays), through the same path as the change.
QVariantMap App::undoSettingsBatch(quint64 batchId)
{
    if (!m_settingsBatch || m_settingsBatch->id != batchId || m_settingsBatch->undone)
        return {{u"ok"_s, false}, {u"text"_s, tr("这次修改已经不能撤销了")}};
    aisettings::State state = aiState();
    std::vector<std::pair<const aisettings::Entry*, QJsonValue>> rollback;
    int kept = 0;
    for (const QJsonValue& value : m_settingsBatch->items) {
        const QJsonObject item = value.toObject();
        const aisettings::Entry* entry = aisettings::find(item.value(u"key"_s).toString());
        if (!entry)
            continue;
        const QJsonValue current = aisettings::valueOf(*entry, state);
        if (current != item.value(u"new"_s)) {
            ++kept; // changed again since: not ours to undo
            continue;
        }
        aisettings::restore(*entry, state, item.value(u"old"_s));
        rollback.emplace_back(entry, current);
    }
    if (rollback.empty())
        return {{u"ok"_s, false}, {u"text"_s, tr("这些设置之后又被改过，没有撤销")}};
    const AiApplyReport report = applyAiState(state, rollback, false);
    m_settingsBatch->undone = true;
    qInfo().noquote() << "change_settings: undone," << rollback.size() - report.failed.size() << "setting(s) back," << kept << "left as they are";
    QString text = tr("已撤销");
    if (kept > 0)
        text += tr("；有 %1 项之后又被改过，保持现状").arg(kept);
    if (!report.failed.isEmpty())
        text += tr("；有 %1 项没能改回去").arg(report.failed.size());
    return {{u"ok"_s, true}, {u"text"_s, text}, {u"explorerRestart"_s, report.explorerRestart}};
}

// open_settings, and the notice's 打开设置: the window at the setting's page and
// tab, its row found by its title (SettingsWindow.qml's showSetting).
mcp::ToolResult App::openAiSettings(const QString& key, const QString& section)
{
    QString page; // its id; none: the window as it is
    int tab = -1;
    QString rowTitle;
    QString where;
    if (!key.isEmpty()) {
        const aisettings::Entry* entry = aisettings::find(key);
        if (!entry || !aisettings::visible(*entry))
            return {{}, true, u"Unknown setting '%1'; keys come from get_settings."_s.arg(key)};
        const aisettings::Section* of = aisettings::sectionOf(entry->section);
        where = of ? u"%1 › %2"_s.arg(of->titleText(), entry->titleText()) : entry->titleText();
        if (entry->section == u"web") { // the web plugin's card on the 插件 page, not a row the search finds
            showWebSettings();
            if (!m_settingsWindow)
                return {{}, true, u"The settings window could not be opened."_s};
            return {{{u"opened"_s, true}, {u"where"_s, where}}};
        }
        page = of ? of->page : QString();
        tab = entry->tab;
        rowTitle = entry->rowTitleText();
    } else {
        const aisettings::Section* of = aisettings::sectionOf(section);
        if (!of) {
            QStringList ids;
            for (const aisettings::Section& s : aisettings::sections())
                ids.push_back(s.id);
            return {{}, true, u"Unknown section '%1'; one of: %2."_s.arg(section, ids.join(u", "_s))};
        }
        page = of->page;
        where = of->titleText();
        // A section that is one tab of its page (系统整合 › 任务栏, 搜索范围 › 文件内容)
        // opens on that tab; one spread over several, on the tab the page was left on.
        std::optional<int> shared;
        for (const aisettings::Entry& entry : aisettings::catalog()) {
            if (entry.section.compare(of->id, Qt::CaseInsensitive) != 0)
                continue;
            if (!shared) {
                shared = entry.tab;
            } else if (*shared != entry.tab) {
                shared = -1;
                break;
            }
        }
        tab = shared.value_or(-1);
    }
    showSettings([page, tab, rowTitle](QQuickWindow* window) {
        QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, page), Q_ARG(QVariant, tab), Q_ARG(QVariant, rowTitle));
    });
    if (!m_settingsWindow && !m_pendingSettings)
        return {{}, true, u"The settings window could not be opened."_s};
    return {{{u"opened"_s, true}, {u"where"_s, where}}};
}

void App::showSettingsFor(const QString& key)
{
    openAiSettings(key, {});
}

// ---- the screens: the confirmation card and the notice ---------------------------------

// The screen with the mouse, or the main one.
static QScreen* screenWithMouse()
{
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    return screen ? screen : QGuiApplication::primaryScreen();
}

// SettingsConfirm.qml, made as ScreenshotConfirm is (frame, backdrop, style),
// in the middle of the work area of the screen with the mouse. One at a time:
// a second request is told so at once.
void App::confirmSettingsChange(const mcp::SettingsAsk& ask, std::function<void(mcp::SettingsAnswer answer, bool always)> done)
{
    if (m_settingsAsk) {
        done(mcp::SettingsAnswer::Busy, false);
        return;
    }
    auto slot = std::make_unique<SettingsAskSlot>();
    slot->done = std::move(done);
    slot->frame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(m_qml.get(), u"WinShun"_s, u"SettingsConfirm"_s);
    QObject* object = component.createWithInitialProperties({
        {u"frame"_s, QVariant::fromValue(slot->frame.get())},
        {u"client"_s, ask.client.trimmed().isEmpty() ? tr("一个 AI 客户端") : ask.client.trimmed()},
        {u"reason"_s, ask.reason.trimmed()},
        {u"items"_s, ask.items.toVariantList()},
        {u"askAlways"_s, ask.askAlways},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << "change_settings: no confirmation window:" << component.errorString();
        delete object;
        slot->done(mcp::SettingsAnswer::Unavailable, false);
        return;
    }
    win::keepAlpha(window);
    window->create();
    styleWindow(window, SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    slot->frame->setWindow(window);
    const int signal = object->metaObject()->indexOfSignal("answered(int,bool)");
    const int answered = metaObject()->indexOfMethod("settingsAnswered(int,bool)");
    if (signal >= 0 && answered >= 0)
        QObject::connect(object, object->metaObject()->method(signal), this, metaObject()->method(answered));
    QScreen* screen = screenWithMouse();
    win::moveToMonitorOf(window, screen->geometry().center());
    // In the middle of the work area; again when the wrapped text settles its height.
    const auto centre = [window, screen = QPointer<QScreen>(screen)] {
        if (!screen)
            return;
        const QRect area = screen->availableGeometry();
        window->setPosition(area.center() - QPoint(window->width() / 2, window->height() / 2));
    };
    centre();
    connect(window, &QWindow::heightChanged, window, centre);
    slot->window = window;
    m_settingsAsk = std::move(slot);
    window->show();
    window->raise();
    win::bringToFront(window);
    window->requestActivate();
    qInfo().noquote() << "change_settings: asking the user for" << ask.items.size() << "change(s) for" << ask.client;
}

void App::closeSettingsConfirm()
{
    std::unique_ptr<SettingsAskSlot> ask = std::move(m_settingsAsk);
    if (!ask)
        return;
    if (ask->window) {
        ask->window->hide();
        ask->window->deleteLater();
    }
    if (ask->frame)
        ask->frame.release()->deleteLater();
}

void App::settingsAnswered(int answer, bool always)
{
    std::unique_ptr<SettingsAskSlot> ask = std::move(m_settingsAsk);
    if (!ask)
        return;
    // Gone after the signal that told it returned; its frame after it.
    if (ask->window) {
        ask->window->hide();
        ask->window->deleteLater();
    }
    if (ask->frame)
        ask->frame.release()->deleteLater();
    // The card's own numbers (SettingsConfirm.qml): 1 allowed, 0 refused, anything else no answer in time.
    const mcp::SettingsAnswer how = answer == 1 ? mcp::SettingsAnswer::Allowed
        : answer == 0                           ? mcp::SettingsAnswer::Refused
                                                : mcp::SettingsAnswer::Timeout;
    qInfo().noquote() << "change_settings:"
                      << (how == mcp::SettingsAnswer::Allowed ? "allowed" : how == mcp::SettingsAnswer::Refused ? "refused" : "no answer in time");
    if (ask->done)
        ask->done(how, always);
}

void App::showPointerNote(const QString& words)
{
    if (!m_pointerNote) {
        QQmlComponent component(m_qml.get(), u"WinShun"_s, u"PointerNote"_s);
        QObject* object = component.create();
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << component.errorString();
            delete object;
            return;
        }
        window->create();
        styleWindow(window);
        m_pointerNote = window;
    }
    QQuickWindow* window = m_pointerNote;
    win::setDarkFrame(window, isDarkMode());
    QMetaObject::invokeMethod(window, "present", Q_ARG(QString, words));
    // Below and right of the pointer, on the other side of it at a screen's edge.
    QScreen* screen = screenWithMouse();
    const QRect area = screen->availableGeometry();
    const QPoint at = QCursor::pos();
    constexpr int kAway = 16;
    const int x = at.x() + kAway + window->width() <= area.right() ? at.x() + kAway : at.x() - kAway - window->width();
    const int y = at.y() + kAway + window->height() <= area.bottom() ? at.y() + kAway : at.y() - kAway - window->height();
    window->setGeometry(QRect(QPoint(x, y), window->size()));
    window->setProperty("_q_showWithoutActivating", true);
    window->show();
    window->setProperty("_q_showWithoutActivating", QVariant());
    ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void placeNotice(QWindow* window)
{
    if (!window->screen())
        return;
    constexpr int margin = 16;
    const QRect area = window->screen()->availableGeometry();
    window->setPosition(area.x() + area.width() - window->width() - margin, area.y() + area.height() - window->height() - margin);
}

// SettingsNotice.qml: the batch said in the corner of the work area (of the
// screen with the mouse), with 撤销. Made the first time and kept; a newer
// batch replaces what it shows. It never takes the focus from the AI client
// that is in front: the window does not accept it (Qt::WindowDoesNotAcceptFocus),
// no click activates it (WS_EX_NOACTIVATE, WM_MOUSEACTIVATE in WindowFrame),
// and it is shown without activating (Qt's _q_showWithoutActivating, then a
// SWP_NOACTIVATE move to the top, as the clipboard window is).
void App::showSettingsChangedNotice(const SettingsBatch& batch)
{
    if (!m_noticeWindow) {
        m_noticeFrame = std::make_unique<WindowFrame>(false);
        QQmlComponent component(m_qml.get(), u"WinShun"_s, u"SettingsNotice"_s);
        QObject* object = component.createWithInitialProperties({
            {u"frame"_s, QVariant::fromValue(m_noticeFrame.get())},
            {u"host"_s, QVariant::fromValue<QObject*>(this)},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "change_settings: no notice window:" << component.errorString();
            delete object;
            m_noticeFrame.reset();
            m_messages->showNotification(tr("设置已被 AI 修改"), tr("可以在设置里改回来。"));
            return;
        }
        win::keepAlpha(window);
        window->create();
        styleWindow(window, SystemTheme::backdropAvailable());
        win::setDarkFrame(window, isDarkMode());
        m_noticeFrame->setWindow(window);
        m_noticeFrame->setNoActivate(true);
        m_noticeWindow = window;
        win::attachIdleGraphics(window, 3s, 60s, [this] {
            if (m_qml)
                m_qml->collectGarbage();
            if (m_idleTrim)
                m_idleTrim->poke();
        });
        // Its corner, kept as it grows (the list, the answer after 撤销).
        const auto place = [window] { placeNotice(window); };
        connect(window, &QWindow::heightChanged, window, place);
        connect(window, &QWindow::widthChanged, window, place);
    }
    QQuickWindow* window = m_noticeWindow;
    QScreen* screen = screenWithMouse();
    if (window->isVisible() && window->screen() != screen)
        window->hide();
    win::moveToMonitorOf(window, screen->geometry().center());
    QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, batch.toVariant()));
    placeNotice(window); // Equal-sized batches need no resize, even on a different monitor.
    window->setProperty("_q_showWithoutActivating", true);
    window->show();
    window->setProperty("_q_showWithoutActivating", QVariant());
    ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

} // namespace ws
