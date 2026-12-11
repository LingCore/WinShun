#pragma once

#include "ModelScene.h"

#include <QObject>
#include <QUrl>
#include <QtQmlIntegration/qqmlintegration.h>

#include <thread>
#include <vector>

namespace ws::models {
struct LoadResult;
}

namespace ws::modelview {

// The window's state: the models open in its tabs, the one shown, and what
// reading it took or why it failed. Files are read on a worker, one at a
// time; the scene graph gets the picture from ModelView.
class ModelTool : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Made by the plugin")
    Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged)
    Q_PROPERTY(bool hasModel READ hasModel NOTIFY sceneChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString error READ error NOTIFY sceneChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY sceneChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY currentIndexChanged)

public:
    explicit ModelTool(QObject* parent = nullptr);
    ~ModelTool() override;

    ws::models::ScenePtr scene() const;
    QVariantList tabs() const;
    int currentIndex() const { return m_current; }
    void setCurrentIndex(int index);
    bool hasModel() const;
    bool loading() const;
    QString error() const;
    QString summary() const;
    QString fileName() const;

    void openPath(const QString& path);
    Q_INVOKABLE bool openFile(const QUrl& file);
    Q_INVOKABLE void openDialog();
    Q_INVOKABLE void closeTab(int index);
    Q_INVOKABLE void nextTab(int direction);

signals:
    void tabsChanged();
    void currentIndexChanged();
    void sceneChanged();
    void loadingChanged();

private:
    struct Tab {
        QString path;
        QString title;
        ws::models::ScenePtr scene;
        QString error;
        qint64 milliseconds = 0;
        bool loading = false;
        quint64 id = 0;
    };

    void startLoad(quint64 id);
    void finishLoad(quint64 id, const std::shared_ptr<ws::models::LoadResult>& result);
    Tab* tabOf(quint64 id);
    Tab* activeTab();
    const Tab* activeTab() const;

    std::vector<Tab> m_tabs;
    std::vector<quint64> m_queue;
    quint64 m_nextId = 1;
    int m_current = -1;
    bool m_busy = false;
    std::thread m_worker;
};

} // namespace ws::modelview
