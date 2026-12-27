#pragma once

#include "ClipboardDisplayProtocol.h"
#include "DisplayRows.h"

#include <QAbstractListModel>
#include <QHash>
#include <QImage>
#include <QJSValue>
#include <QLocalSocket>
#include <QQmlPropertyMap>
#include <QQuickImageProvider>
#include <QTimer>
#include <QTranslator>
#include <windows.h>

class QQmlEngine;
class QQuickWindow;

namespace ws {
class Placement;
class WindowFrame;

class DisplayImage : public QQuickImageResponse {
    Q_OBJECT
public:
    QQuickTextureFactory* textureFactory() const override;
    void finish(QImage image);
private:
    QImage m_image;
};

class DisplayReplica : public QQmlPropertyMap {
    Q_OBJECT
public:
    explicit DisplayReplica(QQmlEngine* engine);
    ~DisplayReplica() override;
    bool connectTo(const QString& pipe, DWORD parentPid);
    void setWindow(QQuickWindow* window, Placement* placement, WindowFrame* frame);
    void announce(bool uiAccess, DWORD band);
    Q_INVOKABLE QVariant invoke(const QString& name, const QVariantList& arguments);
    void requestImage(const QString& key, QSize size, DisplayImage* response);
    void send(const QJsonObject& object);
    // A probe's (--display-probe): what the list holds is written to stderr as
    // it changes, and the event probeShowRow brings a row into the view.
    void traceRows();

signals:
    void shown();
    void placed();
    void listChanged();
    void stepped(int row);
    void browseStepRequested();
    void queryChanged();
    void groupSearchRequested();
    void keysRoutedChanged();
    void contextMenuKeyPressed();
    void pinyinHintRequested();
    void groupNameRequested(int row, qint64 group);
    void noteRequested(qint64 id, const QString& note, int color);
    void textEditRequested(qint64 id, const QString& text);
    void pinnedChanged();
    void previewOpenChanged();
    void previewWidthChanged();
    void listWidthChanged();
    void windowHeightChanged();
    void pinnedFirstChanged();
    void categoriesChanged();
    void categoryChanged();
    void typeFilterChanged();
    void stateChanged();
    void statusChanged();
    void undoChanged();
    void holdChanged();
    void activeChanged();
    void numberKeysChanged();
    void rowOptionsChanged();
    void layoutOptionsChanged();
    void separatorChanged();
    void fieldChanged();

private:
    QVariant updateValue(const QString& key, const QVariant& input) override;
    void receive();
    void dispatch(const QJsonObject& object);
    void applyState(const QJsonObject& object);
    void deliverKey(const QJsonObject& object);
    void failed();

    QQmlEngine* m_engine;
    QLocalSocket m_socket;
    clipdisplay::Decoder m_decoder;
    DisplayRows m_rows;
    QPointer<QQuickWindow> m_window;
    Placement* m_placement = nullptr;
    WindowFrame* m_frame = nullptr;
    QHash<qint64, QVariant> m_replies;
    QHash<qint64, QPointer<DisplayImage>> m_images;
    QTimer m_watch;
    QTranslator m_translator;
    QString m_language;
    HANDLE m_parent = nullptr;
    DWORD m_parentPid = 0;
    qint64 m_serial = 0;
    bool m_applying = false;
    bool m_failed = false;
    bool m_fontReady = false;
    bool m_traced = false; // traceRows()
};

} // namespace ws
