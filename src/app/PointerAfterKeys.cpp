#include "PointerAfterKeys.h"

#include <QCursor>
#include <QGuiApplication>
#include <QPointF>
#include <QStyleHints>

namespace ws {

namespace {
std::function<QPoint()>& source()
{
    static std::function<QPoint()> pointer;
    return pointer;
}

QPoint pointerNow()
{
    return source() ? source()() : QCursor::pos();
}
} // namespace

PointerAfterKeys::PointerAfterKeys(QObject* parent)
    : QObject(parent)
    , m_atKeys(pointerNow()) // made under a pointer: that one has not moved yet
{
}

void PointerAfterKeys::keysMoved()
{
    m_atKeys = pointerNow();
    emit keysTookOver();
}

QVariant PointerAfterKeys::moved() const
{
    const QPoint now = pointerNow();
    if ((now - m_atKeys).manhattanLength() < QGuiApplication::styleHints()->startDragDistance())
        return {};
    return QPointF(now);
}

void PointerAfterKeys::setSource(std::function<QPoint()> pointer)
{
    source() = std::move(pointer);
}

} // namespace ws

#include "moc_PointerAfterKeys.cpp"
