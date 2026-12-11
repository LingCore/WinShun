#include "ModelTool.h"

#include "FbxLoader.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>

#include <algorithm>
#include <string>

#include <windows.h>
#include <commdlg.h>

using namespace Qt::StringLiterals;
using namespace ws::models;

namespace ws::modelview {

namespace {

QString dialogFilter()
{
    const QString fbx = QCoreApplication::translate("ModelTool", "FBX 模型 (*.fbx)");
    const QString all = QCoreApplication::translate("ModelTool", "所有文件 (*.*)");
    QString filter;
    filter += fbx;
    filter += QChar(u'\0');
    filter += QStringLiteral("*.fbx");
    filter += QChar(u'\0');
    filter += all;
    filter += QChar(u'\0');
    filter += QStringLiteral("*.*");
    filter += QChar(u'\0');
    filter += QChar(u'\0');
    return filter;
}

QString counted(int value, const char* phrase)
{
    return QCoreApplication::translate("ModelTool", phrase).arg(QLocale().toString(value));
}

} // namespace

ModelTool::ModelTool(QObject* parent)
    : QObject(parent)
{
}

ModelTool::~ModelTool()
{
    // The worker posts its result when it is done; joining here makes sure
    // nothing is posted after the object is gone.
    if (m_worker.joinable())
        m_worker.join();
}

ScenePtr ModelTool::scene() const
{
    const Tab* tab = activeTab();
    return tab ? tab->scene : ScenePtr();
}

QVariantList ModelTool::tabs() const
{
    QVariantList list;
    for (const Tab& tab : m_tabs) {
        list.append(QVariantMap {
            {u"title"_s, tab.title},
            {u"path"_s, tab.path},
            {u"loading"_s, tab.loading},
            {u"failed"_s, !tab.error.isEmpty()},
        });
    }
    return list;
}

void ModelTool::setCurrentIndex(int index)
{
    if (m_tabs.empty())
        index = -1;
    else
        index = std::clamp(index, 0, int(m_tabs.size()) - 1);
    if (index == m_current)
        return;
    m_current = index;
    emit currentIndexChanged();
    emit sceneChanged();
    emit loadingChanged();
}

bool ModelTool::hasModel() const
{
    const ScenePtr current = scene();
    return current && !current->empty();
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
    const Tab* tab = activeTab();
    if (!tab || !tab->scene || tab->scene->empty())
        return {};
    const SceneStats& stats = tab->scene->stats;
    QStringList parts {
        counted(stats.vertices, "%1 个顶点"),
        counted(stats.triangles, "%1 个三角面"),
        counted(stats.meshes, "%1 个网格"),
        counted(stats.materials, "%1 个材质"),
    };
    if (stats.textures > 0)
        parts << counted(stats.textures, "%1 张贴图");
    parts << QCoreApplication::translate("ModelTool", "载入 %1 ms").arg(QLocale().toString(int(tab->milliseconds)));
    return parts.join(u" · "_s);
}

QString ModelTool::fileName() const
{
    const Tab* tab = activeTab();
    return tab ? tab->title : QString();
}

void ModelTool::openPath(const QString& path)
{
    if (path.isEmpty())
        return;
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (int i = 0; i < int(m_tabs.size()); ++i) {
        if (QString::compare(m_tabs[size_t(i)].path, absolute, Qt::CaseInsensitive) == 0) {
            setCurrentIndex(i);
            return;
        }
    }
    Tab tab;
    tab.path = absolute;
    tab.title = QFileInfo(absolute).fileName();
    tab.loading = true;
    tab.id = m_nextId++;
    m_tabs.push_back(std::move(tab));
    m_current = int(m_tabs.size()) - 1;
    emit currentIndexChanged();
    emit sceneChanged();
    emit loadingChanged();
    emit tabsChanged();
    startLoad(m_tabs.back().id);
}

bool ModelTool::openFile(const QUrl& file)
{
    if (!file.isLocalFile())
        return false;
    openPath(file.toLocalFile());
    return true;
}

void ModelTool::openDialog()
{
    std::wstring file(32768, L'\0');
    const QString filter = dialogFilter();
    OPENFILENAMEW dialog {};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = ::GetActiveWindow();
    dialog.lpstrFilter = reinterpret_cast<LPCWSTR>(filter.utf16());
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = DWORD(file.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (::GetOpenFileNameW(&dialog))
        openPath(QString::fromWCharArray(file.c_str()));
}

void ModelTool::closeTab(int index)
{
    if (index < 0 || index >= int(m_tabs.size()))
        return;
    const bool wasActive = index == m_current;
    const int previous = m_current;
    const quint64 id = m_tabs[size_t(index)].id;
    m_tabs.erase(m_tabs.begin() + index);
    m_queue.erase(std::remove(m_queue.begin(), m_queue.end(), id), m_queue.end());
    if (m_tabs.empty())
        m_current = -1;
    else if (wasActive)
        m_current = std::min(index, int(m_tabs.size()) - 1);
    else if (index < m_current)
        --m_current;
    emit tabsChanged();
    if (wasActive || m_current != previous) {
        emit currentIndexChanged();
        emit sceneChanged();
        emit loadingChanged();
    }
}

void ModelTool::nextTab(int direction)
{
    if (m_tabs.size() < 2)
        return;
    const int count = int(m_tabs.size());
    m_current = ((m_current + direction) % count + count) % count;
    emit currentIndexChanged();
    emit sceneChanged();
    emit loadingChanged();
}

void ModelTool::startLoad(quint64 id)
{
    Tab* tab = tabOf(id);
    if (!tab)
        return;
    if (m_busy) {
        m_queue.push_back(id);
        return;
    }
    m_busy = true;
    tab->loading = true;
    emit loadingChanged();
    emit tabsChanged();
    const QString path = tab->path;
    m_worker = std::thread([this, id, path] {
        auto result = std::make_shared<LoadResult>(loadFbx(path));
        QMetaObject::invokeMethod(
            this, [this, id, result] { finishLoad(id, result); }, Qt::QueuedConnection);
    });
}

void ModelTool::finishLoad(quint64 id, const std::shared_ptr<LoadResult>& result)
{
    if (m_worker.joinable())
        m_worker.join();
    m_busy = false;
    Tab* tab = tabOf(id);
    const bool active = tab && tab == activeTab();
    if (tab) {
        tab->loading = false;
        tab->scene = result->scene;
        tab->error = result->error;
        tab->milliseconds = result->milliseconds;
    }
    emit loadingChanged();
    emit tabsChanged();
    if (active)
        emit sceneChanged();
    while (!m_queue.empty()) {
        const quint64 next = m_queue.front();
        m_queue.erase(m_queue.begin());
        if (tabOf(next)) {
            startLoad(next);
            break;
        }
    }
}

ModelTool::Tab* ModelTool::tabOf(quint64 id)
{
    for (Tab& tab : m_tabs) {
        if (tab.id == id)
            return &tab;
    }
    return nullptr;
}

ModelTool::Tab* ModelTool::activeTab()
{
    return m_current >= 0 && m_current < int(m_tabs.size()) ? &m_tabs[size_t(m_current)] : nullptr;
}

const ModelTool::Tab* ModelTool::activeTab() const
{
    return m_current >= 0 && m_current < int(m_tabs.size()) ? &m_tabs[size_t(m_current)] : nullptr;
}

} // namespace ws::modelview
