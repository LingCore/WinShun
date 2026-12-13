#pragma once

#include "Camera.h"
#include "FbxLoader.h"

#include <QDateTime>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <QtQmlIntegration/qqmlintegration.h>

#include <thread>
#include <vector>

namespace ws::modelview {

// The window's state: the models open in its tabs, each seen from where the
// user left it, and what reading one said. Files are read on a worker, one at
// a time.
class ModelTool : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Made by the plugin")
    Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged)
    Q_PROPERTY(bool hasModel READ hasModel NOTIFY sceneChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY sceneChanged)
    Q_PROPERTY(QString error READ error NOTIFY sceneChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY sceneChanged)
    Q_PROPERTY(QString warning READ warning NOTIFY sceneChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY sceneChanged)
    // A double-click on a .fbx or .obj opens this viewer (the user's own choice).
    Q_PROPERTY(bool opensFbx READ opensFbx NOTIFY opensFbxChanged)

public:
    explicit ModelTool(QObject* parent = nullptr);

    ws::models::ScenePtr scene() const;
    ws::models::Camera* camera(); // the shown model's; null without one
    QVariantList tabs() const;
    int currentIndex() const { return m_current; }
    void setCurrentIndex(int index);
    bool hasModel() const { return scene() != nullptr; }
    bool loading() const;
    QString error() const;
    QString summary() const;
    QString warning() const;
    QString fileName() const;
    bool opensFbx() const { return m_opensFbx; }
    void showOpensFbx(bool on);

    // A new tab, or the file's own tab when it is open already: read again if
    // it was saved since, or could not be read.
    void openPath(const QString& path);
    void closeAll();

    Q_INVOKABLE bool openFile(const QUrl& file);
    Q_INVOKABLE void openDialog() { emit openRequested(); }
    Q_INVOKABLE void closeTab(int index);
    Q_INVOKABLE void nextTab(int direction);
    Q_INVOKABLE void setOpensFbx(bool on) { emit opensFbxRequested(on); }

signals:
    void tabsChanged();
    void currentIndexChanged();
    void sceneChanged(); // another model is shown, or what there is to say of it
    void openRequested();
    void opensFbxChanged();
    void opensFbxRequested(bool on);

private:
    struct Tab {
        quint64 id = 0;
        QString path;
        QString title;
        QDateTime saved; // the file's time when it was read
        ws::models::ScenePtr scene;
        ws::models::Camera camera;
        QString error;
        bool loading = false;
    };

    void read(quint64 id);
    void readNext();
    void finished(quint64 id, const ws::models::LoadResult& result);
    Tab* tabOf(quint64 id);
    const Tab* activeTab() const;

    std::vector<Tab> m_tabs;
    std::vector<quint64> m_queue;
    quint64 m_nextId = 1;
    int m_current = -1;
    bool m_busy = false;
    bool m_opensFbx = false;
    std::jthread m_worker; // last, so that it is joined before the rest goes
};

} // namespace ws::modelview
