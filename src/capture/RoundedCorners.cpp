#include "RoundedCorners.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ws::capture {

int nextCornerRadius(int radius)
{
    for (const int step : kCornerRadii) {
        if (radius < step)
            return step;
    }
    return 0;
}

QImage roundedCorners(QImage image, int radius)
{
    const int r = std::min({radius, kMaxCornerRadius, image.width() / 2, image.height() / 2});
    if (r <= 0)
        return image;
    // Straight alpha: the colour under a transparent pixel stays as it was.
    QImage out = std::move(image).convertToFormat(QImage::Format_ARGB32);
    if (out.isNull())
        return {};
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

int roundedCornerRadius(const QImage& image)
{
    if (image.isNull() || !image.hasAlphaChannel() || image.width() < 2 || image.height() < 2)
        return 0;
    const QImage pixels = (image.format() == QImage::Format_ARGB32 || image.format() == QImage::Format_ARGB32_Premultiplied)
        ? image
        : image.convertToFormat(QImage::Format_ARGB32);
    if (pixels.isNull())
        return 0;

    const int width = pixels.width();
    const int height = pixels.height();
    const auto alphaAt = [&](int x, int y) {
        return qAlpha(reinterpret_cast<const QRgb*>(pixels.constScanLine(y))[x]);
    };

    // Fast reject: all four corners must be non-opaque, and all four edge midpoints
    // must be substantially opaque (a rounded card touches every side).
    if (alphaAt(0, 0) == 255 || alphaAt(width - 1, 0) == 255
        || alphaAt(0, height - 1) == 255 || alphaAt(width - 1, height - 1) == 255)
        return 0;
    if (alphaAt(width / 2, 0) < 180 || alphaAt(width / 2, height - 1) < 180
        || alphaAt(0, height / 2) < 180 || alphaAt(width - 1, height / 2) < 180)
        return 0;

    const int maxR = std::min(width / 2, height / 2);

    // Estimate the corner radius from the top-left diagonal (d, d).
    constexpr double kSqrt2 = 1.4142135623730950488;
    int approx = 0;
    for (int d = 0; d < maxR; ++d) {
        const int a = alphaAt(d, d);
        if (a > 0 && a < 255) {
            const double outside = 0.5 - a / 255.0;
            approx = static_cast<int>(std::lround((kSqrt2 * (d + 0.5) + outside) / (kSqrt2 - 1.0)));
            break;
        }
        if (a == 255) {
            approx = static_cast<int>(std::lround(d / (1.0 - 1.0 / kSqrt2)));
            break;
        }
    }
    if (approx < 1)
        return 0;
    approx = std::clamp(approx, 1, maxR);

    const auto cornerError = [&](int r) {
        int worst = 0;
        for (int y = 0; y < r; ++y) {
            const auto* topRow = reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
            const auto* botRow = reinterpret_cast<const QRgb*>(pixels.constScanLine(height - 1 - y));
            for (int x = 0; x < r; ++x) {
                const double outside = std::hypot(r - (x + 0.5), r - (y + 0.5)) - r;
                const double coverage = std::clamp(0.5 - outside, 0.0, 1.0);
                const int expected = static_cast<int>(std::lround(255.0 * coverage));
                const int a0 = qAlpha(topRow[x]);
                const int a1 = qAlpha(topRow[width - 1 - x]);
                const int a2 = qAlpha(botRow[x]);
                const int a3 = qAlpha(botRow[width - 1 - x]);
                worst = std::max({worst, std::abs(a0 - expected), std::abs(a1 - expected),
                    std::abs(a2 - expected), std::abs(a3 - expected)});
                if (worst > 32)
                    return worst;
            }
        }
        return worst;
    };

    int bestR = 0;
    int bestErr = 33;
    for (int r = std::max(1, approx - 2); r <= std::min(maxR, approx + 2); ++r) {
        const int err = cornerError(r);
        if (err < bestErr) {
            bestErr = err;
            bestR = r;
        }
    }
    if (bestR <= 0)
        return 0;

    // Every pixel outside the four bestR x bestR corner squares must be opaque:
    // a picture with transparent margins or holes is see-through, not a rounded card.
    for (int y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
        const bool inCornerRow = y < bestR || y >= height - bestR;
        const int from = inCornerRow ? bestR : 0;
        const int to = inCornerRow ? width - bestR : width;
        for (int x = from; x < to; ++x) {
            if ((row[x] & 0xFF000000u) != 0xFF000000u)
                return 0;
        }
    }
    return bestR;
}

} // namespace ws::capture
