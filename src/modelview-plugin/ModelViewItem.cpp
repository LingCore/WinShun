#include "ModelViewItem.h"

#include "ModelTool.h"

#include <QMouseEvent>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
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
}

void ModelView::setTool(ModelTool* tool)
{
    if (m_tool == tool)
        return;
    if (m_tool)
        m_tool->disconnect(this);
    m_tool = tool;
    if (m_tool)
        connect(m_tool, &ModelTool::sceneChanged, this, &QQuickItem::polish);
    emit toolChanged();
    polish();
}

void ModelView::resetView()
{
    if (Camera* camera = m_tool ? m_tool->camera() : nullptr) {
        camera->reset();
        polish();
    }
}

void ModelView::updatePolish()
{
    Camera* camera = m_tool ? m_tool->camera() : nullptr;
    QString failure;
    if (!camera) {
        m_image = QImage();
        m_renderer.release(); // nothing to show: nothing held on the card
    } else {
        const qreal ratio = window() ? window()->effectiveDevicePixelRatio() : 1.0;
        const QSize pixels = QSize(qRound(width() * ratio), qRound(height() * ratio)).boundedTo(QSize(8192, 8192));
        if (pixels.isEmpty())
            return;
        m_image = m_renderer.render(m_tool->scene(), *camera, pixels, m_options);
        if (m_image.isNull())
            failure = m_renderer.lastError();
    }
    m_imageNew = true;
    if (m_failure != failure) {
        m_failure = failure;
        emit failureChanged();
    }
    update();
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

void ModelView::itemChange(ItemChange change, const ItemChangeData& data)
{
    if (change == ItemSceneChange && data.window) {
        connect(data.window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (visible) {
                polish();
            } else {
                m_renderer.release();
                m_image = QImage();
            }
        });
    } else if (change == ItemDevicePixelRatioHasChanged) {
        polish(); // moved to a screen with another scaling: sharp again
    }
    QQuickItem::itemChange(change, data);
}

void ModelView::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size())
        polish();
}

void ModelView::mousePressEvent(QMouseEvent* event)
{
    if (!m_tool || !m_tool->camera()) {
        event->ignore();
        return;
    }
    m_lastPos = event->position();
    m_drag = event->button();
    setCursor(Qt::ClosedHandCursor);
}

void ModelView::mouseMoveEvent(QMouseEvent* event)
{
    Camera* camera = m_tool ? m_tool->camera() : nullptr;
    if (m_drag == Qt::NoButton || !camera) {
        event->ignore();
        return;
    }
    const QPointF delta = event->position() - m_lastPos;
    m_lastPos = event->position();
    if (m_drag == Qt::LeftButton)
        camera->orbit(float(delta.x()), float(delta.y()));
    else
        camera->pan(float(delta.x()), float(delta.y()), float(height()));
    polish();
}

void ModelView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == m_drag)
        mouseUngrabEvent();
}

void ModelView::mouseUngrabEvent()
{
    m_drag = Qt::NoButton;
    unsetCursor();
}

void ModelView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
        resetView();
    else
        event->ignore();
}

void ModelView::wheelEvent(QWheelEvent* event)
{
    Camera* camera = m_tool ? m_tool->camera() : nullptr;
    const int angle = event->angleDelta().y();
    if (!camera || angle == 0) {
        event->ignore();
        return;
    }
    camera->zoom(float(angle) / 120.0f);
    polish();
}

} // namespace ws::modelview

#include "moc_ModelViewItem.cpp"
