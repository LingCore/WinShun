#include "ModelTool.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace ws::models;

namespace ws::modelview {

ModelTool::ModelTool(QObject* parent)
    : QObject(parent)
{
}

ScenePtr ModelTool::scene() const
{
    const Tab* tab = activeTab();
    return tab ? tab->scene : ScenePtr();
}

Camera* ModelTool::camera()
{
    return scene() ? &m_tabs[size_t(m_current)].camera : nullptr;
}

QVariantList ModelTool::tabs() const
{
    QVariantList list;
    for (const Tab& tab : m_tabs) {
        list.append(QVariantMap {
            {u"title"_s, tab.title},
            {u"path"_s, QDir::toNativeSeparators(tab.path)},
            {u"loading"_s, tab.loading},
            {u"failed"_s, !tab.error.isEmpty()},
        });
    }
    return list;
}

void ModelTool::setCurrentIndex(int index)
{
    index = m_tabs.empty() ? -1 : std::clamp(index, 0, int(m_tabs.size()) - 1);
    if (index == m_current)
        return;
    m_current = index;
    emit currentIndexChanged();
    emit sceneChanged();
}

bool ModelTool::loading() const
{
    const Tab* tab = activeTab();
    return tab && tab->loading;
}

QString ModelTool::error() const
{
    const Tab* tab = activeTab();
    return tab ? tab->error : QString();
}

QString ModelTool::summary() const
{
    const ScenePtr shown = scene();
    if (!shown)
        return {};
    const SceneStats& stats = shown->stats;
    const QLocale locale;
    QStringList parts {
        QCoreApplication::translate("ModelTool", "%1 个顶点").arg(locale.toString(stats.vertices)),
        QCoreApplication::translate("ModelTool", "%1 个三角面").arg(locale.toString(stats.triangles)),
        QCoreApplication::translate("ModelTool", "%1 个网格").arg(locale.toString(stats.meshes)),
        QCoreApplication::translate("ModelTool", "%1 个材质").arg(locale.toString(stats.materials)),
    };
    if (stats.textures > 0)
        parts << QCoreApplication::translate("ModelTool", "%1 张贴图").arg(locale.toString(stats.textures));
    return parts.join(u" · "_s);
}

QString ModelTool::warning() const
{
    const ScenePtr shown = scene();
    if (!shown || shown->stats.missingTextures == 0)
        return {};
    return QCoreApplication::translate("ModelTool", "%1 张贴图没找到：把贴图和模型放在同一个文件夹里")
        .arg(shown->stats.missingTextures);
}

QString ModelTool::fileName() const
{
    const Tab* tab = activeTab();
    return tab ? tab->title : QString();
}

void ModelTool::showOpensFbx(bool on)
{
    if (m_opensFbx == on)
        return;
    m_opensFbx = on;
    emit opensFbxChanged();
}

void ModelTool::openPath(const QString& path)
{
    if (path.isEmpty())
        return;
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (int i = 0; i < int(m_tabs.size()); ++i) {
        const Tab& tab = m_tabs[size_t(i)];
        if (QString::compare(tab.path, absolute, Qt::CaseInsensitive) != 0)
            continue;
        const bool stale
            = !tab.loading && (!tab.error.isEmpty() || tab.saved != QFileInfo(absolute).lastModified());
        const quint64 id = tab.id;
        setCurrentIndex(i);
        if (stale)
            read(id);
        return;
    }
    Tab tab;
    tab.id = m_nextId++;
    tab.path = absolute;
    tab.title = QFileInfo(absolute).fileName();
    const quint64 id = tab.id;
    m_tabs.push_back(std::move(tab));
    m_current = int(m_tabs.size()) - 1;
    emit tabsChanged();
    emit currentIndexChanged();
    read(id);
}

bool ModelTool::openFile(const QUrl& file)
{
    if (!file.isLocalFile())
        return false;
    openPath(file.toLocalFile());
    return true;
}

void ModelTool::closeTab(int index)
{
    if (index < 0 || index >= int(m_tabs.size()))
        return;
    const quint64 id = m_tabs[size_t(index)].id;
    m_tabs.erase(m_tabs.begin() + index);
    std::erase(m_queue, id);
    if (index < m_current || m_current >= int(m_tabs.size()))
        --m_current;
    emit tabsChanged();
    emit currentIndexChanged();
    emit sceneChanged();
}

void ModelTool::closeAll()
{
    if (m_tabs.empty())
        return;
    m_tabs.clear();
    m_tabs.shrink_to_fit();
    m_queue.clear();
    m_current = -1;
    emit tabsChanged();
    emit currentIndexChanged();
    emit sceneChanged();
}

void ModelTool::nextTab(int direction)
{
    const int count = int(m_tabs.size());
    if (count > 1)
        setCurrentIndex(((m_current + direction) % count + count) % count);
}

void ModelTool::read(quint64 id)
{
    if (Tab* tab = tabOf(id)) {
        tab->loading = true;
        tab->error.clear();
    }
    m_queue.push_back(id);
    emit tabsChanged();
    emit sceneChanged();
    readNext();
}

void ModelTool::readNext()
{
    while (!m_busy && !m_queue.empty()) {
        const quint64 id = m_queue.front();
        m_queue.erase(m_queue.begin());
        Tab* tab = tabOf(id);
        if (!tab)
            continue;
        m_busy = true;
        tab->saved = QFileInfo(tab->path).lastModified();
        m_worker = std::jthread([this, id, path = tab->path] {
            LoadResult result = loadModel(path);
            // Dropped by Qt if this object goes before it is delivered.
            QMetaObject::invokeMethod(
                this, [this, id, result = std::move(result)] { finished(id, result); }, Qt::QueuedConnection);
        });
    }
}

void ModelTool::finished(quint64 id, const LoadResult& result)
{
    m_busy = false;
    if (Tab* tab = tabOf(id)) {
        tab->loading = false;
        // The first time the whole model is shown; read again, it stays seen
        // from where the user left it.
        if (result.scene && !tab->scene)
            tab->camera.frame(*result.scene);
        tab->scene = result.scene;
        tab->error = result.error;
        emit tabsChanged();
        emit sceneChanged();
    }
    readNext();
}

ModelTool::Tab* ModelTool::tabOf(quint64 id)
{
    const auto found = std::ranges::find(m_tabs, id, &Tab::id);
    return found == m_tabs.end() ? nullptr : &*found;
}

const ModelTool::Tab* ModelTool::activeTab() const
{
    return m_current >= 0 && m_current < int(m_tabs.size()) ? &m_tabs[size_t(m_current)] : nullptr;
}

} // namespace ws::modelview

#include "moc_ModelTool.cpp"
