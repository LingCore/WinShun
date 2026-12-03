#pragma once

#include <QColor>
#include <QImage>

namespace ws::traybadge {

// Vivid red with >= 3.7:1 contrast against both dark (#202020) and light
// (#F3F3F3) Windows taskbars, separated from the icon by a transparent cutout.
inline constexpr QColor kDotColor {0xE6, 0x32, 0x32};

// Returns a copy of `base` (premultiplied ARGB) with an update badge dot in
// its bottom-right corner and a transparent cutout ring so the dot stays
// legible over both the coloured logo and the monochrome taskbar icon.
QImage apply(const QImage& base);

} // namespace ws::traybadge
