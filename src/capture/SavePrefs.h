#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>
#include <QStringView>

#include <algorithm>
#include <future>

namespace ws::capture {

// The kinds of file a picture is saved as, in the order of the Save As dialog's list.
enum class SaveFormat { Png, Pdf, Jpeg, Webp, Bmp, Tiff };

// One Save As. The writer can use the same bytes even if the user clicks
// Save before the size is ready. Only the background writer waits for them.
struct PictureTarget {
    QString path;
    int quality = 0; // automatic
    std::shared_future<QByteArray> preview;
};

// How the user has pictures saved: where 保存 puts them, what they are called, and as what.
struct SavePrefs {
    QString folder; // empty: the system's Screenshots
    QString nameFormat; // a template (#778); empty: the usual name
    SaveFormat format = SaveFormat::Png;
};

inline constexpr int kLongestJpeg = 65535;
inline constexpr int kLongestWebp = 16383;

// What a picture of `size` is saved as when `wanted` was chosen once for all of
// them: a long screenshot runs past what a JPEG or a WebP can hold, a PNG takes it.
constexpr SaveFormat fittingFormat(SaveFormat wanted, QSize size)
{
    const int side = std::max(size.width(), size.height());
    return (wanted == SaveFormat::Jpeg && side > kLongestJpeg) || (wanted == SaveFormat::Webp && side > kLongestWebp)
        ? SaveFormat::Png : wanted;
}

constexpr QStringView fileExtension(SaveFormat format)
{
    switch (format) {
    case SaveFormat::Png: break;
    case SaveFormat::Pdf: return u".pdf";
    case SaveFormat::Jpeg: return u".jpg";
    case SaveFormat::Webp: return u".webp";
    case SaveFormat::Bmp: return u".bmp";
    case SaveFormat::Tiff: return u".tiff";
    }
    return u".png";
}

} // namespace ws::capture
