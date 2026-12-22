// SettingsEditor's folders of 结果列表: 优先显示的文件夹 and those 最近修改 is
// listed from.
#include "SettingsEditor.h"

#include "PathText.h"

using namespace Qt::StringLiterals;

namespace ws {

namespace {

QStringList fullPaths(const QStringList& folders)
{
    QStringList paths;
    for (const QString& folder : folders)
        paths.append(pathtext::pathFromText(folder));
    return paths;
}

// Adds a folder unless the list has it; why it was not, if so.
QString addTo(QStringList& folders, const QString& folder)
{
    for (const QString& existing : std::as_const(folders)) {
        const QString known = pathtext::pathFromText(existing);
        if (pathtext::samePath(known, pathtext::pathFromText(folder)))
            return SettingsEditor::tr("已经添加过了");
        if (pathtext::inChosenFolders({known}, folder))
            return SettingsEditor::tr("它在已经添加的 %1 里面，不用再加").arg(existing);
    }
    folders.append(folder);
    return {};
}

} // namespace

QString SettingsEditor::addPreferredFolder()
{
    const QString folder = Settings::cleanFolderPath(pickFolder(tr("选择优先显示的文件夹")));
    const QString problem = folder.isEmpty() ? QString() : addTo(m_settings.preferredFolders, folder);
    if (!folder.isEmpty() && problem.isEmpty())
        commit();
    return problem;
}

void SettingsEditor::removePreferredFolder(int index)
{
    if (index < 0 || index >= m_settings.preferredFolders.size())
        return;
    m_settings.preferredFolders.removeAt(index);
    commit();
}

QString SettingsEditor::addNewestFolder()
{
    const QString folder = Settings::cleanFolderPath(pickFolder(tr("选择文件夹，“最近修改”只列里面的文件")));
    const QString problem = folder.isEmpty() ? QString() : addTo(m_settings.newestFolders, folder);
    if (!folder.isEmpty() && problem.isEmpty())
        commit();
    return problem;
}

void SettingsEditor::addNewestFolders(const QStringList& folders)
{
    const QStringList before = m_settings.newestFolders;
    for (const QString& folder : folders)
        addTo(m_settings.newestFolders, folder);
    if (m_settings.newestFolders != before)
        commit();
}

void SettingsEditor::removeNewestFolder(int index)
{
    if (index < 0 || index >= m_settings.newestFolders.size())
        return;
    m_settings.newestFolders.removeAt(index);
    commit();
}

QVariantList SettingsEditor::newestFolderOffers() const
{
    const QStringList chosen = fullPaths(m_settings.newestFolders);
    QVariantList offers;
    const auto offer = [&](const QString& name, const QStringList& paths) {
        if (!std::ranges::all_of(paths, [&](const QString& path) { return pathtext::inChosenFolders(chosen, path); }))
            offers.append(QVariantMap {{u"name"_s, name}, {u"paths"_s, paths}});
    };
    for (const auto id : {Settings::KnownFolder::Downloads, Settings::KnownFolder::Desktop}) {
        const auto known = std::ranges::find(m_knownFolders, id, &Settings::KnownFolder::id);
        if (known != m_knownFolders.end() && !known->network)
            offer(known->name, {known->path});
    }
    for (const receivedfolders::Found& found : m_receivedFolders)
        offer(found.name, found.paths);
    return offers;
}

void SettingsEditor::setReceivedFolders(std::vector<receivedfolders::Found> folders)
{
    const QVariantList before = newestFolderOffers();
    m_receivedFolders = std::move(folders);
    if (newestFolderOffers() != before)
        emit changed();
}

void SettingsEditor::setIdleFolders(const QStringList& preferred, const QStringList& newest)
{
    if (preferred == m_idlePreferredFolders && newest == m_idleNewestFolders)
        return;
    m_idlePreferredFolders = preferred;
    m_idleNewestFolders = newest;
    emit idleFoldersChanged();
}

} // namespace ws
