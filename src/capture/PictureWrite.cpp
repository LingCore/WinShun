#include "PictureWrite.h"

#include "SavePrefs.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QRect>
#include <QScopeGuard>
#include <QUuid>

#include <miniz.h>
#include <webp/encode.h>

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <future>
#include <vector>

using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace ws::capture {

namespace {

enum class Format { Png, Jpeg, Bmp, Tiff, Webp };

// Standard 96 DPI screen pixels to PDF user-space points (72 pt = 1 inch).
constexpr double kPdfPointsPerPixel = 72.0 / 96.0;
// PDF 1.4-1.7 viewers cap page boxes at 14,400 pt (200 in). Slicing at 16,000 px
// (12,000 pt) keeps ordinary and typical long screenshots on one page while
// splitting extreme stitched captures cleanly across multiple pages.
constexpr int kMaxPdfPagePixels = 16000;

constexpr std::array<std::pair<QStringView, Format>, 10> kWritableFormats {{
    {u"png", Format::Png},
    {u"jpg", Format::Jpeg},
    {u"jpeg", Format::Jpeg},
    {u"jpe", Format::Jpeg},
    {u"jfif", Format::Jpeg},
    {u"bmp", Format::Bmp},
    {u"dib", Format::Bmp},
    {u"tif", Format::Tiff},
    {u"tiff", Format::Tiff},
    {u"webp", Format::Webp},
}};

QStringView extensionOf(QStringView path)
{
    const qsizetype slash = std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/'));
    const qsizetype dot = path.lastIndexOf(u'.');
    if (dot <= slash || dot + 1 >= path.size())
        return {};
    return path.sliced(dot + 1);
}

std::optional<Format> formatForPath(QStringView path)
{
    const QStringView ext = extensionOf(path);
    if (ext.isEmpty())
        return std::nullopt;
    for (const auto& [name, fmt] : kWritableFormats) {
        if (ext.compare(name, Qt::CaseInsensitive) == 0)
            return fmt;
    }
    return std::nullopt;
}

QByteArray formatPdfNumber(double value)
{
    QByteArray text = QByteArray::number(value, 'f', 2);
    if (text.contains('.')) {
        while (text.endsWith('0'))
            text.chop(1);
        if (text.endsWith('.'))
            text.chop(1);
    }
    return text;
}

QByteArray formatPdfCreationDate(const QDateTime& when)
{
    const QString base = when.toString(u"yyyyMMddHHmmss"_s);
    const int offsetSec = when.offsetFromUtc();
    if (offsetSec == 0)
        return "D:" + base.toLatin1() + "Z";
    const char sign = offsetSec >= 0 ? '+' : '-';
    const int absSec = std::abs(offsetSec);
    const int hours = absSec / 3600;
    const int minutes = (absSec % 3600) / 60;
    return QByteArray("D:") + base.toLatin1() + sign
        + QByteArray::number(hours).rightJustified(2, '0') + '\''
        + QByteArray::number(minutes).rightJustified(2, '0') + '\'';
}

bool writeAll(QIODevice& file, QByteArrayView bytes)
{
    return file.write(bytes.data(), bytes.size()) == bytes.size();
}

void extractRgbRow(const QImage& image, int sliceX, int y, int sliceW, std::vector<std::uint8_t>& out)
{
    const QImage::Format fmt = image.format();
    if (fmt == QImage::Format_RGB32) {
        const QRgb* src = reinterpret_cast<const QRgb*>(image.constScanLine(y)) + sliceX;
        for (int x = 0; x < sliceW; ++x) {
            const QRgb px = src[x];
            out[static_cast<std::size_t>(x) * 3 + 0] = static_cast<std::uint8_t>(qRed(px));
            out[static_cast<std::size_t>(x) * 3 + 1] = static_cast<std::uint8_t>(qGreen(px));
            out[static_cast<std::size_t>(x) * 3 + 2] = static_cast<std::uint8_t>(qBlue(px));
        }
        return;
    }
    if (fmt == QImage::Format_ARGB32_Premultiplied) {
        const QRgb* src = reinterpret_cast<const QRgb*>(image.constScanLine(y)) + sliceX;
        for (int x = 0; x < sliceW; ++x) {
            const QRgb px = src[x];
            const int inv = 255 - qAlpha(px);
            out[static_cast<std::size_t>(x) * 3 + 0] = static_cast<std::uint8_t>(std::min(255, qRed(px) + inv));
            out[static_cast<std::size_t>(x) * 3 + 1] = static_cast<std::uint8_t>(std::min(255, qGreen(px) + inv));
            out[static_cast<std::size_t>(x) * 3 + 2] = static_cast<std::uint8_t>(std::min(255, qBlue(px) + inv));
        }
        return;
    }
    if (fmt == QImage::Format_ARGB32) {
        const QRgb* src = reinterpret_cast<const QRgb*>(image.constScanLine(y)) + sliceX;
        for (int x = 0; x < sliceW; ++x) {
            const QRgb px = src[x];
            const int a = qAlpha(px);
            const int inv = 255 - a;
            out[static_cast<std::size_t>(x) * 3 + 0] = static_cast<std::uint8_t>((qRed(px) * a + 255 * inv + 127) / 255);
            out[static_cast<std::size_t>(x) * 3 + 1] = static_cast<std::uint8_t>((qGreen(px) * a + 255 * inv + 127) / 255);
            out[static_cast<std::size_t>(x) * 3 + 2] = static_cast<std::uint8_t>((qBlue(px) * a + 255 * inv + 127) / 255);
        }
        return;
    }
    // Any other format (indexed, grayscale, RGB888, 16-bit, etc.): convert just this one row.
    const QImage row = image.copy(sliceX, y, sliceW, 1).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (row.isNull()) {
        std::fill(out.begin(), out.end(), std::uint8_t(255));
        return;
    }
    const QRgb* src = reinterpret_cast<const QRgb*>(row.constScanLine(0));
    for (int x = 0; x < sliceW; ++x) {
        const QRgb px = src[x];
        const int inv = 255 - qAlpha(px);
        out[static_cast<std::size_t>(x) * 3 + 0] = static_cast<std::uint8_t>(std::min(255, qRed(px) + inv));
        out[static_cast<std::size_t>(x) * 3 + 1] = static_cast<std::uint8_t>(std::min(255, qGreen(px) + inv));
        out[static_cast<std::size_t>(x) * 3 + 2] = static_cast<std::uint8_t>(std::min(255, qBlue(px) + inv));
    }
}

DWORD fileErrorCode(const QFile& file, DWORD winErr) noexcept
{
    if (winErr != 0)
        return winErr;
    switch (file.error()) {
    case QFileDevice::PermissionsError:
        return ERROR_ACCESS_DENIED;
    case QFileDevice::ResourceError:
        return ERROR_DISK_FULL;
    default:
        return 0;
    }
}

DWORD hresultWinError(HRESULT hr) noexcept
{
    if (hr == E_ACCESSDENIED)
        return ERROR_ACCESS_DENIED;
    if (hr == STG_E_MEDIUMFULL)
        return ERROR_DISK_FULL;
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32)
        return HRESULT_CODE(hr);
    return 0;
}

bool encodePdf(const QImage& image, QIODevice& out)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return false;

    std::vector<QRect> slices;
    for (int y = 0; y < image.height(); y += kMaxPdfPagePixels) {
        const int h = std::min(kMaxPdfPagePixels, image.height() - y);
        for (int x = 0; x < image.width(); x += kMaxPdfPagePixels) {
            const int w = std::min(kMaxPdfPagePixels, image.width() - x);
            slices.emplace_back(x, y, w, h);
        }
    }

    const int pageCount = static_cast<int>(slices.size());
    const int totalObjects = 1 + 3 + pageCount * 4; // 0 (free) + Catalog, Pages, Info + 4 objects per page
    std::vector<qint64> offsets(static_cast<std::size_t>(totalObjects), 0);

    // Header + binary comment (PDF 1.4 recommendation for binary streams).
    if (!writeAll(out, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n"))
        return false;

    // 1: Catalog
    offsets[1] = out.pos();
    if (!writeAll(out, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"))
        return false;

    // 2: Pages
    offsets[2] = out.pos();
    QByteArray kids;
    kids.reserve(pageCount * 10);
    for (int p = 0; p < pageCount; ++p) {
        const int pageObj = 4 + p * 4 + 3;
        if (p > 0)
            kids.append(' ');
        kids.append(QByteArray::number(pageObj)).append(" 0 R");
    }
    if (!writeAll(out, "2 0 obj\n<< /Type /Pages /Kids [" + kids + "] /Count " + QByteArray::number(pageCount) + " >>\nendobj\n"))
        return false;

    // 3: Document Info
    offsets[3] = out.pos();
    const QByteArray created = formatPdfCreationDate(QDateTime::currentDateTime());
    if (!writeAll(out, "3 0 obj\n<< /Creator (WinShun) /Producer (WinShun) /CreationDate (" + created + ") >>\nendobj\n"))
        return false;

    std::array<std::uint8_t, 65536> deflateBuf {};
    for (int p = 0; p < pageCount; ++p) {
        const QRect& slice = slices[static_cast<std::size_t>(p)];
        const int imgObj = 4 + p * 4;
        const int lenObj = imgObj + 1;
        const int contentObj = imgObj + 2;
        const int pageObj = imgObj + 3;

        // Image XObject using PNG Up predictor (Predictor 12) + FlateDecode,
        // streamed directly to disk with an indirect /Length object.
        offsets[static_cast<std::size_t>(imgObj)] = out.pos();
        const QByteArray imgHeader = QByteArray::number(imgObj)
            + " 0 obj\n<< /Type /XObject /Subtype /Image /Width " + QByteArray::number(slice.width())
            + " /Height " + QByteArray::number(slice.height())
            + " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /FlateDecode"
              " /DecodeParms << /Predictor 12 /Colors 3 /BitsPerComponent 8 /Columns "
            + QByteArray::number(slice.width())
            + " >> /Length " + QByteArray::number(lenObj) + " 0 R >>\nstream\n";
        if (!writeAll(out, imgHeader))
            return false;

        mz_stream zs {};
        if (mz_deflateInit(&zs, 6) != MZ_OK)
            return false;
        const auto endDeflate = qScopeGuard([&] { mz_deflateEnd(&zs); });

        const std::size_t rowBytes = static_cast<std::size_t>(slice.width()) * 3;
        std::vector<std::uint8_t> prevRow(rowBytes, 0);
        std::vector<std::uint8_t> curRow(rowBytes, 0);
        std::vector<std::uint8_t> filteredRow(1 + rowBytes, 0);
        qint64 compressedBytes = 0;

        auto flushChunk = [&](int flushMode) -> bool {
            for (;;) {
                zs.next_out = deflateBuf.data();
                zs.avail_out = static_cast<unsigned int>(deflateBuf.size());
                const int status = mz_deflate(&zs, flushMode);
                if (status != MZ_OK && status != MZ_STREAM_END && status != MZ_BUF_ERROR)
                    return false;
                const std::size_t produced = deflateBuf.size() - zs.avail_out;
                if (produced > 0) {
                    if (out.write(reinterpret_cast<const char*>(deflateBuf.data()), static_cast<qint64>(produced))
                        != static_cast<qint64>(produced))
                        return false;
                    compressedBytes += static_cast<qint64>(produced);
                }
                if (flushMode == MZ_FINISH) {
                    if (status == MZ_STREAM_END)
                        return true;
                } else {
                    if (zs.avail_in == 0 && zs.avail_out > 0)
                        return true;
                }
            }
        };

        for (int row = 0; row < slice.height(); ++row) {
            extractRgbRow(image, slice.x(), slice.y() + row, slice.width(), curRow);
            filteredRow[0] = 2; // PNG Up filter (matches /Predictor 12)
            for (std::size_t i = 0; i < rowBytes; ++i)
                filteredRow[1 + i] = static_cast<std::uint8_t>(curRow[i] - prevRow[i]);
            std::swap(prevRow, curRow);

            const std::uint8_t* ptr = filteredRow.data();
            std::size_t remaining = filteredRow.size();
            while (remaining > 0) {
                const unsigned int chunk = static_cast<unsigned int>(std::min<std::size_t>(remaining, UINT_MAX));
                zs.next_in = ptr;
                zs.avail_in = chunk;
                if (!flushChunk(MZ_NO_FLUSH))
                    return false;
                ptr += chunk;
                remaining -= chunk;
            }
        }
        zs.next_in = nullptr;
        zs.avail_in = 0;
        if (!flushChunk(MZ_FINISH))
            return false;

        if (!writeAll(out, "\nendstream\nendobj\n"))
            return false;

        // Indirect stream length
        offsets[static_cast<std::size_t>(lenObj)] = out.pos();
        if (!writeAll(out, QByteArray::number(lenObj) + " 0 obj\n" + QByteArray::number(compressedBytes) + "\nendobj\n"))
            return false;

        // Page content stream: draw the image filling the entire MediaBox
        const QByteArray pageW = formatPdfNumber(slice.width() * kPdfPointsPerPixel);
        const QByteArray pageH = formatPdfNumber(slice.height() * kPdfPointsPerPixel);
        const QByteArray content = "q\n" + pageW + " 0 0 " + pageH + " 0 0 cm\n/Im0 Do\nQ";
        offsets[static_cast<std::size_t>(contentObj)] = out.pos();
        if (!writeAll(out, QByteArray::number(contentObj) + " 0 obj\n<< /Length "
                + QByteArray::number(content.size()) + " >>\nstream\n" + content + "\nendstream\nendobj\n"))
            return false;

        // Page dictionary
        offsets[static_cast<std::size_t>(pageObj)] = out.pos();
        const QByteArray pageDict = QByteArray::number(pageObj)
            + " 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + pageW + ' ' + pageH
            + "] /Resources << /ProcSet [/PDF /ImageC] /XObject << /Im0 " + QByteArray::number(imgObj)
            + " 0 R >> >> /Contents " + QByteArray::number(contentObj) + " 0 R >>\nendobj\n";
        if (!writeAll(out, pageDict))
            return false;
    }

    // Cross-reference table (strict 20-byte entries per PDF 1.4 spec)
    const qint64 xrefOffset = out.pos();
    if (!writeAll(out, "xref\n0 " + QByteArray::number(totalObjects) + "\n0000000000 65535 f \n"))
        return false;
    for (int id = 1; id < totalObjects; ++id) {
        const QByteArray entry = QByteArray::number(offsets[static_cast<std::size_t>(id)]).rightJustified(10, '0')
            + " 00000 n \n";
        if (!writeAll(out, entry))
            return false;
    }

    // Trailer
    const QByteArray trailer = "trailer\n<< /Size " + QByteArray::number(totalObjects)
        + " /Root 1 0 R /Info 3 0 R >>\nstartxref\n" + QByteArray::number(xrefOffset) + "\n%%EOF\n";
    return writeAll(out, trailer);
}

QImage flattenOpaque(const QImage& image)
{
    if (!image.hasAlphaChannel())
        return image.format() == QImage::Format_RGB32 ? image : image.convertToFormat(QImage::Format_RGB32);
    QImage flat(image.size(), QImage::Format_RGB32);
    flat.fill(Qt::white);
    QPainter painter(&flat);
    painter.drawImage(0, 0, image);
    painter.end();
    return flat;
}

// `image` as a WebP file's bytes; empty: it could not be made.
QByteArray webpBytes(const QImage& image, bool lossless, int quality = 90)
{
    WebPConfig config;
    WebPPicture picture;
    if (!WebPConfigInit(&config) || !WebPPictureInit(&picture))
        return {};
    config.thread_level = 1;
    if (lossless) {
        config.lossless = 1;
        config.quality = 20; // the effort: more takes twice as long for a tenth less
        config.method = 2;
    } else {
        config.quality = static_cast<float>(quality);
        config.use_sharp_yuv = 1; // coloured words keep their edges
    }
    picture.use_argb = 1;
    picture.width = image.width();
    picture.height = image.height();
    QByteArray bytes;
    picture.custom_ptr = &bytes;
    picture.writer = [](const uint8_t* data, size_t size, const WebPPicture* to) {
        static_cast<QByteArray*>(to->custom_ptr)->append(reinterpret_cast<const char*>(data), static_cast<qsizetype>(size));
        return 1;
    };
    const auto release = qScopeGuard([&] { WebPPictureFree(&picture); });
    const int stride = static_cast<int>(image.bytesPerLine());
    const bool taken = image.hasAlphaChannel() ? WebPPictureImportBGRA(&picture, image.constBits(), stride)
                                               : WebPPictureImportBGRX(&picture, image.constBits(), stride);
    return taken && WebPEncode(&config, &picture) ? bytes : QByteArray();
}

// Windows, words and drawings are smallest kept exactly as they are; a photo,
// a film or a game that way is ten times the size of one that looks the same.
QByteArray encodeWebp(const QImage& image, int quality, bool preview = false)
{
    static_assert(kLongestWebp == WEBP_MAX_DIMENSION);
    constexpr qsizetype kExactAtMost = 4; // times the size of the other
    const QImage pixels = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    if (pixels.isNull())
        return {};
    if (quality > 0)
        return webpBytes(pixels, false, quality);
    // For preview, keep just one encoder's scratch space live while the capture is still open.
    const auto launch = preview ? std::launch::deferred : std::launch::async;
    auto other = std::async(launch, [&pixels] { return webpBytes(pixels, false); });
    QByteArray bytes = webpBytes(pixels, true);
    if (const QByteArray close = other.get(); !close.isEmpty() && (bytes.isEmpty() || bytes.size() / kExactAtMost > close.size()))
        bytes = close;
    return bytes;
}

bool encodeWithWic(const QImage& image, const QString& filePath, Format format, DWORD* winError,
    int quality, IStream* memory = nullptr)
{
    const auto failHr = [&](HRESULT hr) {
        if (winError)
            *winError = hresultWinError(hr);
        return false;
    };
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    const auto uninit = qScopeGuard([com] {
        if (SUCCEEDED(com))
            ::CoUninitialize();
    });
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return failHr(com);

    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr))
        return failHr(hr);

    const std::wstring native = QDir::toNativeSeparators(filePath).toStdWString();
    ComPtr<IWICStream> stream;
    if (!memory && (FAILED(hr = wic->CreateStream(&stream))
        || FAILED(hr = stream->InitializeFromFilename(native.c_str(), GENERIC_WRITE))))
        return failHr(hr);

    const GUID container = format == Format::Jpeg ? GUID_ContainerFormatJpeg
        : format == Format::Bmp                   ? GUID_ContainerFormatBmp
        : format == Format::Tiff                  ? GUID_ContainerFormatTiff
                                                  : GUID_ContainerFormatPng;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(hr = wic->CreateEncoder(container, nullptr, &encoder))
        || FAILED(hr = encoder->Initialize(memory ? memory : stream.Get(), WICBitmapEncoderNoCache)))
        return failHr(hr);

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(hr = encoder->CreateNewFrame(&frame, &props)))
        return failHr(hr);

    if (format == Format::Jpeg && props) {
        PROPBAG2 option {};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value;
        ::VariantInit(&value);
        value.vt = VT_R4;
        value.fltVal = quality > 0 ? quality / 100.0f : 0.92f;
        props->Write(1, &option, &value);
        ::VariantClear(&value);
    }

    if (FAILED(hr = frame->Initialize(props.Get())))
        return failHr(hr);

    const bool keepAlpha = (format == Format::Png || format == Format::Tiff) && image.hasAlphaChannel();
    QImage pixels;
    WICPixelFormatGUID sourceFormat {};
    if (keepAlpha) {
        pixels = image.convertToFormat(QImage::Format_ARGB32);
        sourceFormat = GUID_WICPixelFormat32bppBGRA;
    } else {
        // WIC JPEG/BMP encoders expect 24-bit BGR; convert from flattened RGB32 to BGR888.
        pixels = flattenOpaque(image).convertToFormat(QImage::Format_BGR888);
        sourceFormat = GUID_WICPixelFormat24bppBGR;
    }
    if (pixels.isNull())
        return false;

    const UINT w = static_cast<UINT>(pixels.width());
    const UINT h = static_cast<UINT>(pixels.height());
    if (FAILED(hr = frame->SetSize(w, h)))
        return failHr(hr);

    WICPixelFormatGUID targetFormat = sourceFormat;
    if (FAILED(hr = frame->SetPixelFormat(&targetFormat)))
        return failHr(hr);

    if (targetFormat == sourceFormat) {
        if (FAILED(hr = frame->WritePixels(h, static_cast<UINT>(pixels.bytesPerLine()),
                static_cast<UINT>(pixels.sizeInBytes()), const_cast<BYTE*>(pixels.constBits()))))
            return failHr(hr);
    } else {
        ComPtr<IWICBitmap> bitmap;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(hr = wic->CreateBitmapFromMemory(w, h, sourceFormat, static_cast<UINT>(pixels.bytesPerLine()),
                static_cast<UINT>(pixels.sizeInBytes()), const_cast<BYTE*>(pixels.constBits()), &bitmap))
            || FAILED(hr = wic->CreateFormatConverter(&converter))
            || FAILED(hr = converter->Initialize(bitmap.Get(), targetFormat, WICBitmapDitherTypeNone, nullptr, 0,
                WICBitmapPaletteTypeMedianCut))
            || FAILED(hr = frame->WriteSource(converter.Get(), nullptr)))
            return failHr(hr);
    }

    if (FAILED(hr = frame->Commit()) || FAILED(hr = encoder->Commit()))
        return failHr(hr);
    return true;
}

bool isInsideDirectory(const QString& path, const QString& dir)
{
    if (dir.isEmpty())
        return false;
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    QString cleanDir = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
    if (!cleanDir.endsWith(u'/'))
        cleanDir += u'/';
    return cleanPath.startsWith(cleanDir, Qt::CaseInsensitive);
}

QString winErrorMessage(const QString& targetPath, DWORD code)
{
    if (code == ERROR_ACCESS_DENIED || code == ERROR_WRITE_PROTECT)
        return QCoreApplication::translate("ws::capture::PictureWrite", "无法保存到 %1（文件只读或没有写入权限）").arg(targetPath);
    if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION)
        return QCoreApplication::translate("ws::capture::PictureWrite", "无法保存到 %1（文件正被其他程序占用）").arg(targetPath);
    if (code == ERROR_DISK_FULL || code == ERROR_HANDLE_DISK_FULL)
        return QCoreApplication::translate("ws::capture::PictureWrite", "无法保存到 %1（磁盘空间不足）").arg(targetPath);
    return QCoreApplication::translate("ws::capture::PictureWrite", "无法保存到 %1").arg(targetPath);
}

} // namespace

// A picture for Win顺 to take into the clipboard history: its pixels as they
// are, behind a small header (no PNG to encode here and decode there). Marked
// temporary, so Windows keeps it in memory: Win顺 reads and deletes it at once.
bool writeClipboardImageFile(const QString& path, const QImage& image)
{
    if (image.isNull() || image.width() > INT_MAX / 4)
        return false;
    const HANDLE file = ::CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), GENERIC_WRITE, 0,
        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    constexpr auto format = QImage::Format_ARGB32_Premultiplied;
    const int stride = image.width() * 4;
    const qint32 header[6] {0x474D4957 /* "WIMG" */, 1, image.width(), image.height(), stride, format};
    DWORD written = 0;
    bool ok = ::WriteFile(file, header, sizeof header, &written, nullptr) && written == sizeof header;
    // A long capture can be file-backed. Convert bounded strips for the host
    // so copying it does not allocate a second full bitmap in the plugin.
    const int stripRows = std::max(1, (4 << 20) / stride);
    for (int y = 0; ok && y < image.height(); y += stripRows) {
        const int rows = std::min(stripRows, image.height() - y);
        const uchar* bits = image.constScanLine(y);
        QImage converted;
        if (image.format() != format || image.bytesPerLine() != stride) {
            QImage strip = rows == image.height() && image.bytesPerLine() == stride ? image : image.copy(0, y, image.width(), rows);
            converted = std::move(strip).convertToFormat(format);
            if (converted.isNull()) {
                ok = false;
                break;
            }
            bits = converted.constBits();
        }
        const DWORD bytes = DWORD(rows) * stride;
        ok = ::WriteFile(file, bits, bytes, &written, nullptr) && written == bytes;
    }
    ::CloseHandle(file);
    if (!ok)
        QFile::remove(path);
    return ok;
}

bool isWritableImageExtension(QStringView path)
{
    const auto format = formatForPath(path);
    return format && *format != Format::Webp;
}

bool isPdfExtension(QStringView path)
{
    return extensionOf(path).compare(u"pdf"_s, Qt::CaseInsensitive) == 0;
}

bool isWritableSourceFile(const QString& path, const QString& internalDataDir)
{
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || !isWritableImageExtension(trimmed))
        return false;
    const QFileInfo info(trimmed);
    if (info.fileName().isEmpty() || info.isDir())
        return false;
    if (!internalDataDir.isEmpty()) {
        if (isInsideDirectory(trimmed, internalDataDir))
            return false;
        // Also exclude the host WinShun profile directory (two levels above plugins/<id>.data)
        // so clipboard cache images inside %APPDATA%\WinShun\images are never treated as user files.
        const QDir dataDir(internalDataDir);
        if (QFileInfo(internalDataDir).fileName().compare(u"winshun.capture.data"_s, Qt::CaseInsensitive) == 0) {
            const QString components = qEnvironmentVariable("WS_COMPONENTS_DIR");
            const QString hostProfile = components.isEmpty() ? QDir::cleanPath(dataDir.absoluteFilePath(u"../.."_s))
                                                             : QFileInfo(components).absolutePath();
            if (isInsideDirectory(trimmed, hostProfile))
                return false;
        }
    }
    return true;
}

QByteArray picturePreview(const QImage& image, SaveFormat format, int quality)
{
    if (image.isNull() || fittingFormat(format, image.size()) != format)
        return {};
    if (format == SaveFormat::Webp)
        return encodeWebp(image, quality, true);
    if (format == SaveFormat::Png || format == SaveFormat::Pdf) {
        QBuffer buffer;
        if (!buffer.open(QIODevice::WriteOnly))
            return {};
        const bool ok = format == SaveFormat::Pdf ? encodePdf(image, buffer) : QImageWriter(&buffer, "png").write(image);
        return ok ? buffer.data() : QByteArray();
    }

    ComPtr<IStream> stream;
    const Format kind = format == SaveFormat::Jpeg ? Format::Jpeg : format == SaveFormat::Bmp ? Format::Bmp : Format::Tiff;
    HGLOBAL data = nullptr;
    STATSTG stat {};
    if (FAILED(::CreateStreamOnHGlobal(nullptr, TRUE, &stream))
        || !encodeWithWic(image, {}, kind, nullptr, quality, stream.Get())
        || FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || FAILED(::GetHGlobalFromStream(stream.Get(), &data)))
        return {};
    const auto* bytes = static_cast<const char*>(::GlobalLock(data));
    if (!bytes)
        return {};
    const auto unlock = qScopeGuard([data] { ::GlobalUnlock(data); });
    return QByteArray(bytes, static_cast<qsizetype>(stat.cbSize.QuadPart));
}

QString writeImageFile(const QImage& image, const QString& targetPath, int quality, QByteArrayView prepared)
{
    const QString nativeTarget = QDir::toNativeSeparators(targetPath.trimmed());
    if (image.isNull() || nativeTarget.isEmpty())
        return QCoreApplication::translate("ws::capture::PictureWrite", "无法保存到 %1").arg(nativeTarget);

    const QFileInfo info(nativeTarget);
    const QDir dir = info.dir();
    if (!dir.exists())
        return QCoreApplication::translate("ws::capture::PictureWrite", "无法保存到 %1（目录不存在）").arg(nativeTarget);

    const bool pdf = isPdfExtension(nativeTarget);
    const Format format = formatForPath(nativeTarget).value_or(Format::Png);
    // JPEG's sides are 16 bits: a long screenshot runs past them.
    if (!pdf && format == Format::Jpeg && std::max(image.width(), image.height()) > kLongestJpeg)
        return QCoreApplication::translate("ws::capture::PictureWrite",
            "无法保存为 JPEG：JPEG 图片最长 65535 像素，这张有 %1 像素。请存成 PNG 或 PDF")
            .arg(std::max(image.width(), image.height()));
    if (!pdf && format == Format::Webp && std::max(image.width(), image.height()) > kLongestWebp)
        return QCoreApplication::translate("ws::capture::PictureWrite",
            "无法保存为 WebP：WebP 图片最长 16383 像素，这张有 %1 像素。请存成 PNG 或 PDF")
            .arg(std::max(image.width(), image.height()));
    const QString ext = info.suffix().isEmpty() ? u"png"_s : info.suffix();
    const QString tempPath = QDir::toNativeSeparators(
        dir.filePath(u".winshun-save-%1.%2"_s.arg(QUuid::createUuid().toString(QUuid::WithoutBraces), ext)));

    auto removeTemp = qScopeGuard([&] { QFile::remove(tempPath); });

    bool encoded = false;
    DWORD encodeErr = 0;
    if (prepared.isEmpty() && !pdf && format != Format::Png && format != Format::Webp) {
        encoded = encodeWithWic(image, tempPath, format, &encodeErr, quality);
    } else {
        QFile out(tempPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (!prepared.isEmpty())
                encoded = writeAll(out, prepared);
            else if (pdf)
                encoded = encodePdf(image, out);
            else if (format == Format::Png)
                encoded = QImageWriter(&out, "png").write(image);
            else {
                const QByteArray bytes = encodeWebp(image, quality);
                encoded = !bytes.isEmpty() && writeAll(out, bytes);
                if (bytes.isEmpty())
                    encodeErr = ERROR_NOT_ENOUGH_MEMORY;
            }
            encoded = encoded && out.flush() && out.error() == QFileDevice::NoError;
        }
        if (!encoded && !encodeErr)
            encodeErr = fileErrorCode(out, ::GetLastError());
    }

    if (!encoded)
        return winErrorMessage(nativeTarget, encodeErr ? encodeErr : ::GetLastError());

    const std::wstring wTemp = tempPath.toStdWString();
    const std::wstring wTarget = nativeTarget.toStdWString();
    bool replaced = false;
    DWORD lastError = 0;
    if (::GetFileAttributesW(wTarget.c_str()) != INVALID_FILE_ATTRIBUTES) {
        replaced = ::ReplaceFileW(wTarget.c_str(), wTemp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr) != FALSE;
        if (!replaced)
            lastError = ::GetLastError();
    }
    if (!replaced) {
        replaced = ::MoveFileExW(wTemp.c_str(), wTarget.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (!replaced)
            lastError = ::GetLastError();
    }
    if (!replaced)
        return winErrorMessage(nativeTarget, lastError);

    removeTemp.dismiss();
    return {};
}

QString shortFileName(const QString& path, qsizetype maxChars)
{
    const QString name = QFileInfo(path).fileName();
    if (name.size() <= maxChars || maxChars < 8)
        return name;
    const qsizetype dot = name.lastIndexOf(u'.');
    const QString ext = (dot > 0 && name.size() - dot <= 8) ? name.mid(dot) : QString();
    const QString stem = ext.isEmpty() ? name : name.left(dot);
    const qsizetype budget = maxChars - ext.size() - 1;
    if (budget <= 4)
        return name.left(maxChars - 1) + u'…';
    const qsizetype head = (budget + 1) / 2;
    const qsizetype tail = budget - head;
    return stem.left(head) + u'…' + stem.right(tail) + ext;
}

} // namespace ws::capture
