#include "RoundedCorners.h"

#include <algorithm>
#include <cmath>

namespace ws::capture {

int nextCornerRadius(int radius)
{
    for (const int step : kCornerRadii) {
        if (radius < step)
            return step;
    }
    return 0;
}

QImage roundedCorners(const QImage& image, int radius)
{
    if (image.isNull() || radius <= 0)
        return image;
    const int r = std::min({radius, kMaxCornerRadius, image.width() / 2, image.height() / 2});
    if (r <= 0)
        return image;
    // Straight alpha: the colour under a transparent pixel stays as it was.
    QImage out = image.convertToFormat(QImage::Format_ARGB32);
    out.setDevicePixelRatio(image.devicePixelRatio());
    const int width = out.width();
    const int height = out.height();
    const auto fade = [&out](int x, int y, double coverage) {
        auto* pixel = reinterpret_cast<QRgb*>(out.scanLine(y)) + x;
        const int alpha = static_cast<int>(std::lround(qAlpha(*pixel) * coverage));
        *pixel = qRgba(qRed(*pixel), qGreen(*pixel), qBlue(*pixel), alpha);
    };
    for (int y = 0; y < r; ++y) {
        for (int x = 0; x < r; ++x) {
            // The pixel's centre against the arc whose centre is (r, r) from the corner.
            const double outside = std::hypot(r - (x + 0.5), r - (y + 0.5)) - r;
            const double coverage = std::clamp(0.5 - outside, 0.0, 1.0);
            if (coverage >= 1.0)
                continue;
            fade(x, y, coverage);
            fade(width - 1 - x, y, coverage);
            fade(x, height - 1 - y, coverage);
            fade(width - 1 - x, height - 1 - y, coverage);
        }
    }
    return out;
}

} // namespace ws::capture
