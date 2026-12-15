#pragma once

#include <QColor>
#include <QTextTableFormat>

namespace ws {

// `color` as it looks painted once over `page`.
inline QColor solidOver(const QColor& color, const QColor& page)
{
    const qreal a = color.alphaF();
    const auto mix = [a](qreal over, qreal under) { return over * a + under * (1 - a); };
    return QColor::fromRgbF(static_cast<float>(mix(color.redF(), page.redF())), static_cast<float>(mix(color.greenF(), page.greenF())),
        static_cast<float>(mix(color.blueF(), page.blueF())));
}

// A table's lines for Qt Quick's TextEdit (GitHub #732). It draws them cell
// by cell, four to a cell: the line two cells share is drawn twice, and more
// often where lines cross, so a see-through `rule` came out darker there. It
// is given as it looks once over `page`. `width` is a line's in logical
// pixels, a whole number of device pixels (Theme.edge): 1 at 150 % is one
// pixel on one line and two on the next.
inline void ruleTable(QTextTableFormat& format, const QColor& rule, const QColor& page, qreal width)
{
    format.setBorder(width);
    format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
    if (rule.isValid())
        format.setBorderBrush(page.isValid() ? solidOver(rule, page) : rule);
    format.setBorderCollapse(true);
    format.setCellSpacing(0);
}

} // namespace ws
