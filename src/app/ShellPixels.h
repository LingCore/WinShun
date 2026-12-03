#pragma once

#include <QImage>
#include <QtGlobal>

#include <algorithm>

namespace ws {

// The pixels of a 32-bit bitmap from IShellItemImageFactory, as GetDIBits
// gives them (top row first) in a QImage::Format_ARGB32 of its size, made
// what is drawn. Icons come with straight alpha (thumbnails may be
// premultiplied): a colour channel above its pixel's alpha can only be
// straight, so that decides. Taken as premultiplied, straight colours
// overflow in blending and fringe the icon's edges with dark pixels.
inline QImage fromShellPixels(QImage image)
{
    if (image.isNull())
        return image;
    auto* pixels = reinterpret_cast<QRgb*>(image.bits());
    const qsizetype count = static_cast<qsizetype>(image.width()) * image.height();
    if (std::none_of(pixels, pixels + count, [](QRgb p) { return qAlpha(p) != 0; })) {
        // No alpha at all means an opaque image, not an invisible one.
        std::for_each(pixels, pixels + count, [](QRgb& p) { p |= 0xFF000000u; });
        return image;
    }
    const bool straight = std::any_of(pixels, pixels + count, [](QRgb p) {
        return std::max({qRed(p), qGreen(p), qBlue(p)}) > qAlpha(p);
    });
    if (straight)
        return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    image.reinterpretAsFormat(QImage::Format_ARGB32_Premultiplied);
    return image;
}

} // namespace ws
