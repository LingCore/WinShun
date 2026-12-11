#include "Tga.h"

#include <QColor>

#include <algorithm>

namespace ws::models {

QImage readTga(const QByteArray& bytes)
{
    constexpr qsizetype kHeader = 18;
    constexpr int kLargestSide = 16384;
    if (bytes.size() < kHeader)
        return {};
    const auto* data = reinterpret_cast<const uchar*>(bytes.constData());
    const int idLength = data[0];
    const int colorMapType = data[1];
    const int type = data[2]; // 2 colour, 3 grey; +8 run-length packed
    const int width = data[12] | data[13] << 8;
    const int height = data[14] | data[15] << 8;
    const int depth = data[16];
    const bool topDown = data[17] & 0x20;
    const bool packed = type == 10 || type == 11;
    const bool grey = type == 3 || type == 11;
    if (colorMapType != 0 || (type != 2 && type != 3 && !packed) || width <= 0 || height <= 0 || width > kLargestSide
        || height > kLargestSide)
        return {};
    if (grey ? depth != 8 : depth != 24 && depth != 32)
        return {};
    const int pixelBytes = depth / 8;
    const qint64 total = qint64(width) * height;
    qsizetype at = kHeader + idLength;
    // Enough bytes for that many pixels, before memory is taken for them: a
    // packet holds at most 128.
    const qint64 least = packed ? (total + 127) / 128 * (pixelBytes + 1) : total * pixelBytes;
    if (bytes.size() - at < least)
        return {};
    QImage image(width, height, depth == 32 ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    if (image.isNull())
        return {};

    qint64 pixel = 0;
    const auto colorAt = [&](qsizetype where) {
        const uchar* p = data + where;
        return grey ? qRgb(p[0], p[0], p[0]) : qRgba(p[2], p[1], p[0], depth == 32 ? p[3] : 255);
    };
    const auto put = [&](QRgb color) {
        const int row = int(pixel / width);
        reinterpret_cast<QRgb*>(image.scanLine(topDown ? row : height - 1 - row))[pixel % width] = color;
        ++pixel;
    };
    while (pixel < total) {
        qint64 run = total - pixel;
        bool repeated = false;
        if (packed) {
            if (at >= bytes.size())
                return {};
            const uchar head = data[at++];
            run = std::min<qint64>((head & 0x7f) + 1, run);
            repeated = head & 0x80;
        }
        if (bytes.size() - at < (repeated ? 1 : run) * pixelBytes)
            return {};
        if (repeated) {
            const QRgb color = colorAt(at);
            at += pixelBytes;
            while (run-- > 0)
                put(color);
        } else {
            for (; run > 0; --run, at += pixelBytes)
                put(colorAt(at));
        }
    }
    return image;
}

} // namespace ws::models
