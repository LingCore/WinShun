#pragma once

#include "Camera.h"
#include "Renderer.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QQuickItem>
#include <QtQmlIntegration/qqmlintegration.h>

class QSGNode;

namespace ws::modelview {

using ws::models::Camera;
using ws::models::RenderOptions;
using ws::models::Renderer;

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

public:
    explicit ModelView(QQuickItem* parent = nullptr);

    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;

    ModelTool* tool() const { return m_tool; }
    void setTool(ModelTool* tool);

    QColor background() const { return m_options.background; }
    void setBackground(const QColor& color);
    bool wireframe() const { return m_options.wireframe; }
    void setWireframe(bool on);
    bool grid() const { return m_options.grid; }
    void setGrid(bool on);
    bool axes() const { return m_options.axes; }
    void setAxes(bool on);
    bool textures() const { return m_options.textures; }
    void setTextures(bool on);

    Q_INVOKABLE void resetView(); // the opening angle again
    Q_INVOKABLE void render(); // new scene or appearance

signals:
    void toolChanged();
    void appearanceChanged();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;

private:
    void scheduleRender();
    void renderNow();
    void frameScene();
    QSize pixelSize() const;

    ModelTool* m_tool = nullptr;
    Camera m_camera;
    Renderer m_renderer;
    RenderOptions m_options;
    QImage m_image;
    bool m_imageNew = false;
    bool m_pending = false;
    bool m_dirty = true;
    QPointF m_lastPos;
    int m_drag = 0; // 0 none, 1 orbit, 2 pan
};

} // namespace ws::modelview
