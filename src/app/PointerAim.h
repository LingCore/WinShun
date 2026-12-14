#pragma once

#include <QList>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QtQmlIntegration/qqmlintegration.h>

namespace ws {

// "Menu aim": a pointer on its way to what is beside the rows (a preview, a
// sub-menu) passes rows it is not going for. It is on its way there while it
// stays inside the triangle from where it was a few pixels ago to the corners
// of the near side of that area; what it passes then is left alone until it
// stops on it (the folder menu, GitHub #348; the previews, #713).
namespace pointeraim {

// How far past the area's corners the triangle reaches, logical pixels.
inline constexpr double kSlop = 6;

// Whether `at` is on the way from `from` into `target`; false over it already.
bool towards(QPointF from, QPointF at, const QRectF& target) noexcept;

} // namespace pointeraim

class PointerAim : public QObject {
    Q_OBJECT
    QML_ELEMENT

public:
    using QObject::QObject;

    // The pointer got to `at` (global, logical pixels): whether it is heading
    // into `target`. With `within` given, only while it came from there (a
    // menu: from the column it is leaving). An empty target: never.
    Q_INVOKABLE bool heading(QPointF at, const QRectF& target, const QRectF& within = {});
    Q_INVOKABLE void forget(); // what it came by
    // Whether the pointer is in `area` now (got there before a timer did).
    Q_INVOKABLE bool over(const QRectF& area) const;

private:
    QList<QPointF> m_trace; // the last few places, oldest first
};

} // namespace ws
