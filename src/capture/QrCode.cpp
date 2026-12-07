#include "QrCode.h"

#include <QUrl>

#include <ReadBarcode.h>

#include <algorithm>
#include <exception>

namespace ws::capture {

namespace {

// The longest side the reader takes (ZXing::ImageView throws past it).
constexpr int kMaxSide = 65535;

// `factor`: how many times larger than the picture `grey` was drawn.
QList<QrCode> readOnce(const QImage& grey, const ZXing::ReaderOptions& options, int factor = 1)
{
    QList<QrCode> found;
    if (grey.isNull() || std::max(grey.width(), grey.height()) > kMaxSide)
        return found;
    // A code is an extra to the words read: whatever else the reader throws
    // (it keeps its own errors) is no code, never the end of the reading.
    try {
        // Grayscale8 rows are padded to 4 bytes.
        const ZXing::ImageView view(grey.constBits(), grey.width(), grey.height(), ZXing::ImageFormat::Lum,
            static_cast<int>(grey.bytesPerLine()));
        for (const ZXing::Barcode& code : ZXing::ReadBarcodes(view, options)) {
            if (!code.isValid())
                continue;
            const std::string utf8 = code.text();
            const QString text = QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
            if (text.isEmpty() || std::ranges::any_of(found, [&](const QrCode& f) { return f.text == text; }))
                continue;
            const ZXing::Position at = code.position();
            const auto [left, right] = std::minmax({at[0].x, at[1].x, at[2].x, at[3].x});
            const auto [top, bottom] = std::minmax({at[0].y, at[1].y, at[2].y, at[3].y});
            found.append({text, QRect(QPoint(left / factor, top / factor), QPoint(right / factor, bottom / factor))});
        }
    } catch (const std::exception&) {
        found.clear();
    }
    return found;
}

} // namespace

QList<QrCode> findQrCodes(const QImage& image, bool thorough)
{
    if (image.isNull())
        return {};
    // Grey is all the reader looks at.
    const QImage grey = image.convertToFormat(QImage::Format_Grayscale8);
    ZXing::ReaderOptions options;
    options.setFormats(ZXing::BarcodeFormat::QRCode | ZXing::BarcodeFormat::MicroQRCode);
    options.setTryHarder(true);
    options.setTryRotate(thorough);
    options.setTryInvert(true);
    options.setMaxNumberOfSymbols(8);
    QList<QrCode> found = readOnce(grey, options);
    // A small code (QQ's round, dotted ones above all: GitHub #305) is often
    // read once it is drawn larger: of 142 real ones at a quarter of their
    // size, 111 were read as they were and 121 with this. Only for a picture
    // with nothing found, and never one that would grow past 12 megapixels
    // or have a side longer than the reader takes (a long strip a user
    // copied, 32 739 x 35, was drawn 98 217 wide, and the reader threw).
    for (int factor = 2; thorough && found.isEmpty() && factor <= 3; ++factor) {
        const QSize size = grey.size() * factor;
        if (qint64(size.width()) * size.height() > 12'000'000 || std::max(size.width(), size.height()) > kMaxSide)
            break;
        found = readOnce(grey.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), options, factor);
    }
    return found;
}

QStringList readQrCodes(const QImage& image)
{
    QStringList texts;
    for (const QrCode& code : findQrCodes(image))
        texts.append(code.text);
    return texts;
}

QString withQrCodes(QString words, const QImage& image)
{
    for (const QString& found : readQrCodes(image)) {
        const QString code = found.trimmed();
        if (code.isEmpty() || words.contains(code))
            continue;
        if (!words.isEmpty())
            words += u'\n';
        words += code;
    }
    return words;
}

QString qrLink(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > 2048)
        return {};
    for (const QChar c : trimmed) {
        if (c.isSpace() || c.unicode() < 0x20)
            return {};
    }
    const QUrl url(trimmed, QUrl::StrictMode);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != u"http" && scheme != u"https") || url.host().isEmpty())
        return {};
    return trimmed;
}

} // namespace ws::capture
