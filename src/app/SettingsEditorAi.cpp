// SettingsEditor's AI 助手 (MCP) controls and Windows Settings search fallback.
#include "SettingsEditor.h"

#include "CliSetup.h"
#include "FileIconProvider.h"
#include "McpClients.h"
#include "Query.h"
#include "SystemCatalog.h"
#include "Win32Util.h"
#include "platform/Shell.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStyleHints>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

QString displayPath(const QString& path)
{
    return QString::fromStdWString(win32::expandEnvironment(QDir::toNativeSeparators(path.trimmed()).toStdWString()));
}

} // namespace

// ---- AI 助手 -----------------------------------------------------------------

void SettingsEditor::setMcp(bool on)
{
    if (m_settings.mcp == on)
        return;
    m_settings.mcp = on;
    commit();
}

void SettingsEditor::setMcpAllowOpen(bool on)
{
    if (m_settings.mcpAllowOpen == on)
        return;
    m_settings.mcpAllowOpen = on;
    commit();
}

void SettingsEditor::setMcpClipboard(bool on)
{
    if (m_settings.mcpClipboard == on)
        return;
    m_settings.mcpClipboard = on;
    commit();
}

void SettingsEditor::setMcpScreenshot(bool on)
{
    if (m_settings.mcpScreenshot == on)
        return;
    m_settings.mcpScreenshot = on;
    commit();
}

void SettingsEditor::setMcpPlugins(bool on)
{
    if (m_settings.mcpPlugins == on)
        return;
    m_settings.mcpPlugins = on;
    commit();
}

void SettingsEditor::setMcpSettings(const QString& mode)
{
    if (m_settings.mcpSettings == mode || (mode != u"ask" && mode != u"auto" && mode != u"off"))
        return;
    m_settings.mcpSettings = mode;
    commit();
}

void SettingsEditor::setMcpPluginActions(bool on)
{
    if (m_settings.mcpPluginActions == on)
        return;
    m_settings.mcpPluginActions = on;
    commit();
}

QStringList SettingsEditor::mcpExcludedPaths() const
{
    QStringList out;
    for (const QString& path : m_settings.mcpExcludedPaths)
        out.push_back(displayPath(path));
    return out;
}

void SettingsEditor::addMcpExcludedFolder()
{
    const HWND owner = m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr;
    const QString folder = shell::pickFolder(owner, tr("选择不让 AI 看到的文件夹"));
    if (folder.isEmpty() || mcpExcludedPaths().contains(displayPath(folder), Qt::CaseInsensitive))
        return;
    m_settings.mcpExcludedPaths.append(folder);
    commit();
}

void SettingsEditor::removeMcpExcludedPath(int index)
{
    if (index < 0 || index >= m_settings.mcpExcludedPaths.size())
        return;
    m_settings.mcpExcludedPaths.removeAt(index);
    commit();
}

void SettingsEditor::setMcpStatus(const QString& status)
{
    if (m_mcpStatus == status)
        return;
    m_mcpStatus = status;
    emit mcpStatusChanged();
}

void SettingsEditor::setCliTally(const QString& tally)
{
    if (m_cliTally == tally)
        return;
    m_cliTally = tally;
    emit cliTallyChanged();
}

void SettingsEditor::applyMcpClients(QVariantList clients, QString relayPath)
{
    if (clients == m_mcpClients && relayPath == m_mcpRelayPath)
        return; // as they were: the cards are not made again
    m_mcpClients = std::move(clients);
    m_mcpRelayPath = std::move(relayPath);
    emit mcpClientsChanged();
}

void SettingsEditor::refreshMcpClients()
{
    applyMcpClients(mcpclients::toVariant(mcpclients::detect()), mcpclients::relayPath());
}

void SettingsEditor::applySkillState(const QString& file, bool there)
{
    bool changed = false;
    for (QVariant& item : m_mcpClients) {
        QVariantMap client = item.toMap();
        if (client.value(u"id"_s).toString() != u"claude-code"
            || (client.value(u"skillInstalled"_s).toBool() == there && client.value(u"skillPath"_s).toString() == file))
            continue;
        client.insert(u"skillInstalled"_s, there);
        client.insert(u"skillPath"_s, file);
        item = client;
        changed = true;
    }
    if (changed)
        emit mcpClientsChanged();
}

void SettingsEditor::refreshSkillState()
{
    const QString file = mcpclients::skillPath();
    applySkillState(file, QFileInfo::exists(file));
}

void SettingsEditor::connectMcpClient(const QString& id)
{
    // Connecting a client is wanting the connection: the switch goes on with it.
    if (!m_settings.mcp) {
        m_settings.mcp = true;
        commit();
    }
    setMcpMessage(tr("正在连接…"));
    mcpclients::connect(id, this, [this](const mcpclients::Result& result) {
        setMcpMessage(result.message);
        refreshMcpClients();
    });
}

void SettingsEditor::copyMcpSnippet(const QString& id)
{
    shell::copyText(mcpclients::snippet(id));
    setMcpMessage(id == u"claude-code" ? tr("已复制命令，在终端里运行它就行") : tr("已复制，粘贴到那个客户端的 MCP 配置文件里"));
}

void SettingsEditor::installMcpSkill(const QString& id)
{
    if (id != u"claude-code" || m_mcpSkillBusy)
        return; // a second click while ws runs would start a second ws (the two meet over one file)
    m_mcpSkillBusy = true;
    setMcpMessage(tr("正在装 Skill…"));
    emit mcpMessageChanged(); // the busy flag too, whether or not the text changed
    mcpclients::installSkill(cli::wsExe(cli::binFolder()), this, [this](const mcpclients::Result& result) {
        m_mcpSkillBusy = false;
        setMcpMessage(result.message);
        refreshMcpClients();
        emit mcpMessageChanged();
    });
}

void SettingsEditor::setMcpMessage(const QString& message)
{
    if (m_mcpMessage == message)
        return;
    m_mcpMessage = message;
    emit mcpMessageChanged();
}

void SettingsEditor::openMcpLog()
{
    const QString log = Settings::dataDir() + u"\\mcp.log"_s;
    shell::open(QFileInfo::exists(log) ? log : Settings::dataDir());
}

QVariantList SettingsEditor::findWindowsSettings(const QString& query, int max) const
{
    QVariantList found;
    const auto places = m_places ? m_places->places() : nullptr;
    const ParsedQuery parsed = parseQuery(query);
    if (!places || parsed.isEmpty())
        return found;
    const NameMatcher matcher(parsed);
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    for (const PlaceHit& hit : searchPlaces(*places, parsed, matcher, {})) {
        if (found.size() >= max)
            break;
        const PlaceInfo& place = (*places)[hit.index];
        if (isOwnPlace(place)) // these very settings
            continue;
        // As the launcher shows them (ResultModel): the logo of Settings, or the place's own icon.
        const QString icon = place.icon.startsWith(u"app:") ? FileIconProvider::appIconUrl(place.icon.mid(4), true, dark)
                                                            : FileIconProvider::placeIconUrl(place.icon, dark);
        found.append(QVariantMap {{u"name"_s, place.name}, {u"icon"_s, icon}, {u"command"_s, place.command}});
    }
    return found;
}

void SettingsEditor::openWindowsSetting(const QString& command)
{
    shell::run(command);
}

} // namespace ws
