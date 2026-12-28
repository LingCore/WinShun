#pragma once

#include "ClipStore.h"

#include <QByteArray>
#include <QImage>

#include <span>

namespace ws {

inline constexpr qint64 kClipMaxImageBytes = 256ll * 1024 * 1024;
inline constexpr qint64 kClipMaxPixels = 100'000'000;

struct ClipImageOffer {
    QStringView name;
    ClipImageFormat format;
};

// Richest representation first: preserve animation when a program also
// supplies a flattened PNG or DIB. Shared by capture, import and copying.
std::span<const ClipImageOffer> clipImageOffers();

struct DecodedClipImage {
    QImage firstFrame;
    QByteArray data;
    QByteArray hash;
    ClipImageFormat format = ClipImageFormat::Png;
    bool animated = false;
    bool tooBig = false;
};

// Validates dimensions before decoding. Stills deduplicate by pixels;
// animations by their whole encoded content, never just their first frame.
// `hashed` false: for its pixels alone (written to the clipboard), no hash made.
DecodedClipImage decodeClipImage(QByteArray data, bool hashed = true);
DecodedClipImage encodeClipImage(const QImage& image); // bitmap fallback as PNG

// Lossless fast PNG (zlib level 1, RGB when all pixels are opaque): ~4x faster
// than Qt's default compression on 2K/4K captures with identical pixels.
QByteArray encodeFastPng(const QImage& image);

// A picture's identity in the history (ClipCapture::hash): the same pixels
// copied again are the same entry, whatever format they came in.
QByteArray imagePixelHash(const QImage& image);

// Whether writeDibRows and writeDib24Rows take `image` as it is (RGB32,
// ARGB32, ARGB32_Premultiplied).
bool dibRowsReady(const QImage& image);

// A 32-bit DIB's pixels from a picture, for CF_DIBV5: its rows bottom-up,
// B, G, R, A in memory, the alpha not premultiplied.
std::size_t dibRowsSize(const QImage& image); // the bytes writeDibRows writes
void writeDibRows(const QImage& image, uchar* target);

// A 24-bit DIB's pixels, for CF_DIB: rows bottom-up, B, G, R, each row padded
// to 4 bytes; a translucent pixel as it looks on white. A 32-bit CF_DIB's
// fourth byte means nothing, yet a program can save it into a .bmp that a
// viewer reads as transparency: Directory Opus's pasted screenshot showed
// black in FastStone (GitHub #497). Transparency is CF_DIBV5's and PNG's.
std::size_t dib24RowsSize(const QImage& image); // the bytes writeDib24Rows writes
void writeDib24Rows(const QImage& image, uchar* target);

// A picture from a clipboard DIB (CF_DIB, CF_DIBV5); null if it is not one.
QImage imageFromDib(const QByteArray& dib);

// A picture of a metafile (CF_ENHMETAFILE's bits, as Word gives an
// equation): drawn `scale` times its size at 96 dpi on white, without the
// blank around it; null if it is not one or draws nothing. One too big for
// that (more than 4096 pixels a side) is drawn smaller, or with `whole` not
// at all.
QImage imageFromEmf(const QByteArray& bits, double scale = 2, bool whole = false);

// A text's look (Clip::look) is drawn kClipLookScale times its size at 96
// dpi and shown kClipLookShown times (in logical pixels): a formula a
// little larger than in the document, sharp up to 200 % scaling.
inline constexpr double kClipLookScale = 3;
inline constexpr double kClipLookShown = 1.5;

} // namespace ws
