#include "ModelViewItem.h"

#include "ModelTool.h"

#include <QCursor>
#include <QMouseEvent>
#include <QSGSimpleTextureNode>
#include <QTimer>
#include <QWheelEvent>

using namespace ws::models;

namespace ws::modelview {

namespace {

// The picture's node: its own texture, replaced as the picture changes.
class ModelNode final : public QSGSimpleTextureNode {
public:
    ~ModelNode() override { delete texture(); }
};

} // namespace

ModelView::ModelView(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(QQuickItem::ItemHasContents);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setAcceptHoverEvents(true);
}

void ModelView::setTool(ModelTool* tool)
{
    if (m_tool == tool)
        return;
    if (m_tool)
        m_tool->disconnect(this);
    m_tool = tool;
    if (m_tool) {
        connect(m_tool, &ModelTool::sceneChanged, this, [this] {
            frameScene();
            scheduleRender();
        });
    }
    frameScene();
    emit toolChanged();
    scheduleRender();
}

void ModelView::setBackground(const QColor& color)
{
    if (m_options.background == color)
        return;
    m_options.background = color;
    emit appearanceChanged();
    scheduleRender();
}

void ModelView::setWireframe(bool on)
{
    if (m_options.wireframe == on)
        return;
    m_options.wireframe = on;
    emit appearanceChanged();
    scheduleRender();
}

void ModelView::setGrid(bool on)
{
    if (m_options.grid == on)
        return;
    m_options.grid = on;
    emit appearanceChanged();
    scheduleRender();
}

void ModelView::setAxes(bool on)
{
    if (m_options.axes == on)
        return;
    m_options.axes = on;
    emit appearanceChanged();
    scheduleRender();
}

void ModelView::setTextures(bool on)
{
    if (m_options.textures == on)
        return;
    m_options.textures = on;
    emit appearanceChanged();
    scheduleRender();
}

void ModelView::frameScene()
{
    const ScenePtr scene = m_tool ? m_tool->scene() : ScenePtr();
    if (scene && !scene->empty())
        m_camera.frame(*scene);
}

void ModelView::resetView()
{
    const ScenePtr scene = m_tool ? m_tool->scene() : ScenePtr();
    if (scene && !scene->empty())
        m_camera.frame(*scene);
    scheduleRender();
}

QSize ModelView::pixelSize() const
{
    const qreal ratio = window() ? window()->devicePixelRatio() : 1.0;
    const QSize pixels(qRound(width() * ratio), qRound(height() * ratio));
    return pixels.expandedTo(QSize(1, 1)).boundedTo(QSize(4096, 4096));
}

void ModelView::scheduleRender()
{
    if (m_pending)
        return;
    m_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_pending = false;
        renderNow();
    });
}

void ModelView::renderNow()
{
    const ScenePtr scene = m_tool ? m_tool->scene() : ScenePtr();
    if (!scene || scene->empty()) {
        if (!m_image.isNull()) {
            m_image = QImage();
            m_imageNew = true;
            update();
        }
        return;
    }
    if (width() <= 0 || height() <= 0)
        return;
    const QImage image = m_renderer.render(scene, m_camera, pixelSize(), m_options);
    if (image.isNull())
        return; // the last picture stays; lastError would only be seen in a log
    m_image = image;
    m_imageNew = true;
    m_dirty = false;
    update();
}

void ModelView::render()
{
    scheduleRender();
}

QSGNode* ModelView::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    auto* node = static_cast<ModelNode*>(old);
    if (m_image.isNull()) {
        delete node;
        return nullptr;
    }
    if (!node) {
        node = new ModelNode;
        node->setFiltering(QSGTexture::Linear);
        m_imageNew = true;
    }
    if (m_imageNew) {
        QSGTexture* before = node->texture();
        node->setTexture(window()->createTextureFromImage(m_image));
        delete before;
        m_imageNew = false;
    }
    node->setRect(0, 0, width(), height());
    return node;
}

void ModelView::mousePressEvent(QMouseEvent* event)
{
    m_lastPos = event->position();
    m_drag = event->button() == Qt::LeftButton ? 1 : 2;
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void ModelView::mouseMoveEvent(QMouseEvent* event)
{
    if (m_drag == 0) {
        event->ignore();
        return;
    }
    const QPointF delta = event->position() - m_lastPos;
    m_lastPos = event->position();
    if (m_drag == 1)
        m_camera.orbit(float(delta.x()), float(delta.y()));
    else
        m_camera.pan(float(delta.x()), float(delta.y()), int(width()), int(height()));
    scheduleRender();
    event->accept();
}

void ModelView::mouseReleaseEvent(QMouseEvent* event)
{
    if (m_drag != 0) {
        m_drag = 0;
        unsetCursor();
        event->accept();
        return;
    }
    event->ignore();
}

void ModelView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        resetView();
        event->accept();
        return;
    }
    event->ignore();
}

void ModelView::wheelEvent(QWheelEvent* event)
{
    const QPoint angle = event->angleDelta();
    if (angle.y() == 0) {
        event->ignore();
        return;
    }
    m_camera.zoom(float(angle.y()) / 120.0f);
    scheduleRender();
    event->accept();
}

void ModelView::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size())
        scheduleRender();
}

} // namespace ws::modelview
