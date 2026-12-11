#pragma once

#include "Renderer.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QQuickItem>
#include <QtQmlIntegration/qqmlintegration.h>

class QSGNode;

namespace ws::modelview {

class ModelTool;

// The viewport: draws the tool's current model with Direct3D 11 and hands the
// picture to the scene graph; the mouse turns it (drag), moves it (right or
// middle drag) and brings it closer (wheel).
class ModelView : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(ws::modelview::ModelTool* tool READ tool WRITE setTool NOTIFY toolChanged)
    Q_PROPERTY(QColor background READ background WRITE setBackground NOTIFY appearanceChanged)
    Q_PROPERTY(bool wireframe READ wireframe WRITE setWireframe NOTIFY appearanceChanged)
    Q_PROPERTY(bool grid READ grid WRITE setGrid NOTIFY appearanceChanged)
    Q_PROPERTY(bool axes READ axes WRITE setAxes NOTIFY appearanceChanged)
    Q_PROPERTY(bool textures READ textures WRITE setTextures NOTIFY appearanceChanged)
    // Why the model could not be drawn; empty when it was.
    Q_PROPERTY(QString failure READ failure NOTIFY failureChanged)

public:
    explicit ModelView(QQuickItem* parent = nullptr);

    ModelTool* tool() const { return m_tool; }
    void setTool(ModelTool* tool);

    QColor background() const { return m_options.background; }
    void setBackground(const QColor& color) { set(m_options.background, color); }
    bool wireframe() const { return m_options.wireframe; }
    void setWireframe(bool on) { set(m_options.wireframe, on); }
    bool grid() const { return m_options.grid; }
    void setGrid(bool on) { set(m_options.grid, on); }
    bool axes() const { return m_options.axes; }
    void setAxes(bool on) { set(m_options.axes, on); }
    bool textures() const { return m_options.textures; }
    void setTextures(bool on) { set(m_options.textures, on); }
    QString failure() const { return m_failure; }

    Q_INVOKABLE void resetView(); // the opening angle again

signals:
    void toolChanged();
    void appearanceChanged();
    void failureChanged();

protected:
    void updatePolish() override; // draws, at most once a frame
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseUngrabEvent() override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    template <typename T> void set(T& option, const T& value)
    {
        if (option == value)
            return;
        option = value;
        emit appearanceChanged();
        polish();
    }

    ModelTool* m_tool = nullptr;
    ws::models::Renderer m_renderer;
    ws::models::RenderOptions m_options;
    QImage m_image;
    bool m_imageNew = false;
    QString m_failure;
    QPointF m_lastPos;
    Qt::MouseButton m_drag = Qt::NoButton;
};

} // namespace ws::modelview
