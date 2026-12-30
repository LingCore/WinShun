#include "Extract.h"
#include "Hdr.h"
#include "PictureFile.h"
#include "PictureWrite.h"
#include "SavePrefs.h"

#include <fpdfview.h>
#include <webp/decode.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <windows.h>
#include <objbase.h>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace ws::capture;

namespace {

QImage decodeRoundTrip(const QString& path)
{
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    const auto uninit = qScopeGuard([com] {
        if (SUCCEEDED(com))
            ::CoUninitialize();
    });
    return ws::decodePictureFile(path, 0);
}

QImage testPattern()
{
    QImage img(32, 24, QImage::Format_ARGB32);
    img.fill(QColor(220, 40, 20, 255)); // bright red-orange on left
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 16; x < img.width(); ++x)
            img.setPixelColor(x, y, QColor(20, 80, 210, 255)); // distinct blue on right
    }
    return img;
}

QImage renderPdfPage(FPDF_DOCUMENT doc, int pageIndex, int width, int height)
{
    FPDF_PAGE page = FPDF_LoadPage(doc, pageIndex);
    if (!page)
        return {};
    const auto closePage = qScopeGuard([&] { FPDF_ClosePage(page); });
    QImage out(width, height, QImage::Format_ARGB32);
    out.fill(Qt::white);
    FPDF_BITMAP bmp = FPDFBitmap_CreateEx(width, height, FPDFBitmap_BGRA, out.bits(), static_cast<int>(out.bytesPerLine()));
    if (!bmp)
        return {};
    const auto closeBmp = qScopeGuard([&] { FPDFBitmap_Destroy(bmp); });
    FPDF_RenderPageBitmap(bmp, page, 0, 0, width, height, 0, 0);
    return out;
}

} // namespace

class PictureWriteTest : public QObject {
    Q_OBJECT

private slots:
    void savePreviewMatchesFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(320, 200, QImage::Format_RGB32);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                image.setPixel(x, y, qRgb(x * y % 256, x % 256, y));

        for (const auto format : {SaveFormat::Png, SaveFormat::Pdf, SaveFormat::Jpeg,
                 SaveFormat::Webp, SaveFormat::Bmp, SaveFormat::Tiff}) {
            const QString path = dir.filePath(u"shot"_s + fileExtension(format));
            const auto preview = picturePreview(image, format, 0);
            QVERIFY(!preview.isEmpty());
            QVERIFY(writeImageFile(image, path).isEmpty());
            QCOMPARE(QFileInfo(path).size(), preview.size());
            QVERIFY(writeImageFile(image, path, 0, preview).isEmpty());
            {
                QFile saved(path);
                QVERIFY(saved.open(QIODevice::ReadOnly));
                QCOMPARE(saved.readAll(), preview);
            }
            if (format == SaveFormat::Jpeg || format == SaveFormat::Webp) {
                const auto reduced = picturePreview(image, format, 40);
                QVERIFY(!reduced.isEmpty());
                QVERIFY(reduced.size() < preview.size());
                QVERIFY(writeImageFile(image, path, 40).isEmpty());
                QFile file(path);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QCOMPARE(file.readAll(), reduced);
            }
        }
    }

    void clipboardHandoffAcrossStrips()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const int width = 511;
        const int height = 2101; // more than one 4 MiB strip, with a short last strip
        for (auto format : {QImage::Format_RGB32, QImage::Format_ARGB32_Premultiplied}) {
            const int stride = width * 4 + 12;
            QByteArray storage(stride * height, '\xCC');
            QImage image(reinterpret_cast<uchar*>(storage.data()), width, height, stride, format);
            for (int y = 0; y < height; ++y) {
                const auto color = qPremultiply(qRgba(y & 255, 91, 217, format == QImage::Format_RGB32 ? 255 : 128));
                std::fill_n(reinterpret_cast<QRgb*>(image.scanLine(y)), width, color);
            }
            QFile file(dir.filePath(u"transfer.wimg"_s));
            QVERIFY(writeClipboardImageFile(file.fileName(), image));
            QVERIFY(file.open(QIODevice::ReadOnly));
            qint32 header[6] {};
            QCOMPARE(file.read(reinterpret_cast<char*>(header), sizeof header), qint64(sizeof header));
            QCOMPARE(header[0], 0x474D4957);
            QCOMPARE(header[1], 1);
            QCOMPARE(header[2], width);
            QCOMPARE(header[3], height);
            QCOMPARE(header[4], width * 4);
            QCOMPARE(header[5], int(QImage::Format_ARGB32_Premultiplied));
            const QImage expected = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < height; ++y)
                QCOMPARE(file.read(width * 4), QByteArrayView(reinterpret_cast<const char*>(expected.constScanLine(y)), width * 4));
            QVERIFY(file.atEnd());
        }
    }

    void writableExtensionsAndSourceFilter()
    {
        for (const QString& ok : {u"C:\\a.png"_s, u"C:\\a.PNG"_s, u"C:\\a.jpg"_s, u"C:\\a.JPEG"_s,
                 u"C:\\a.jpe"_s, u"C:\\a.jfif"_s, u"C:\\a.bmp"_s, u"C:\\a.dib"_s, u"C:\\a.tif"_s, u"C:\\a.tiff"_s})
            QVERIFY2(isWritableImageExtension(ok), qPrintable(ok));

        for (const QString& no : {u"C:\\a.gif"_s, u"C:\\a.ico"_s, u"C:\\a.webp"_s, u"C:\\a.heic"_s,
                 u"C:\\a.avif"_s, u"C:\\a.jxr"_s, u"C:\\a.pdf"_s, u"C:\\a.PDF"_s, u"C:\\a.txt"_s, u"C:\\noext"_s})
            QVERIFY2(!isWritableImageExtension(no), qPrintable(no));

        QVERIFY(isPdfExtension(u"C:\\shot.pdf"_s));
        QVERIFY(isPdfExtension(u"C:\\shot.PDF"_s));
        QVERIFY(!isPdfExtension(u"C:\\shot.png"_s));
        QVERIFY(!isPdfExtension(u"C:\\pdf"_s));
        QVERIFY(!isPdfExtension(u"C:\\a.pdf\\file.png"_s));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString userFile = dir.filePath(u"user/photo.jpg"_s);
        const QString profile = dir.filePath(u"profile"_s);
        const QString pluginData = profile + u"/plugins/winshun.capture.data"_s;
        QVERIFY(QDir().mkpath(dir.filePath(u"user"_s)));
        QVERIFY(QDir().mkpath(pluginData + u"/out"_s));
        QVERIFY(QDir().mkpath(profile + u"/images"_s));

        QVERIFY(isWritableSourceFile(userFile, pluginData));
        QVERIFY(!isWritableSourceFile(dir.filePath(u"user"_s), pluginData)); // directory rejected
        QVERIFY(!isWritableSourceFile(pluginData + u"/out/tmp.png"_s, pluginData)); // plugin data rejected
        QVERIFY(!isWritableSourceFile(profile + u"/images/clip.png"_s, pluginData)); // host clipboard cache rejected
        QVERIFY(!isWritableSourceFile(dir.filePath(u"user/anim.gif"_s), pluginData)); // animated format rejected
    }

    void shortFileNameTruncation()
    {
        QCOMPARE(shortFileName(u"C:\\dir\\a.png"_s, 24), u"a.png"_s);
        const QString shortened = shortFileName(u"C:\\dir\\a_very_very_very_long_screenshot_name_2026.png"_s, 24);
        QVERIFY(shortened.size() <= 24);
        QVERIFY(shortened.endsWith(u".png"_s));
        QVERIFY(shortened.contains(u'…'));
    }

    void encodesPngJpegBmpTiffAccurately()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QImage pattern = testPattern();

        // PNG preserves alpha too.
        QImage alphaImg(16, 16, QImage::Format_ARGB32);
        alphaImg.fill(QColor(10, 200, 30, 128));
        const QString pngPath = dir.filePath(u"out.png"_s);
        QCOMPARE(writeImageFile(alphaImg, pngPath), QString());
        const QImage pngRead(pngPath);
        QCOMPARE(pngRead.size(), alphaImg.size());
        QCOMPARE(pngRead.pixelColor(4, 4), QColor(10, 200, 30, 128));

        // JPEG: verify real JPEG header (FF D8) and non-swapped R/B channels.
        const QString jpgPath = dir.filePath(u"out.jpg"_s);
        QCOMPARE(writeImageFile(pattern, jpgPath), QString());
        {
            QFile f(jpgPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray head = f.read(2);
            QCOMPARE(head, QByteArray("\xFF\xD8", 2));
        }
        const QImage jpgRead = decodeRoundTrip(jpgPath);
        QCOMPARE(jpgRead.size(), pattern.size());
        const QColor leftJpg = jpgRead.pixelColor(4, 12);
        const QColor rightJpg = jpgRead.pixelColor(24, 12);
        QVERIFY2(leftJpg.red() > 190 && leftJpg.blue() < 50, qPrintable(leftJpg.name()));
        QVERIFY2(rightJpg.blue() > 180 && rightJpg.red() < 50, qPrintable(rightJpg.name()));

        // A long screenshot past JPEG's 65535 px: says so and what to pick instead.
        QImage tall(8, 65536, QImage::Format_RGB32);
        tall.fill(Qt::white);
        const QString tallPath = dir.filePath(u"tall.jpg"_s);
        const QString tallError = writeImageFile(tall, tallPath);
        QVERIFY2(tallError.contains(u"65535"_s) && tallError.contains(u"PNG"_s), qPrintable(tallError));
        QVERIFY(!QFileInfo::exists(tallPath));

        // BMP: exact pixel match (24-bit BGR) and real BM header.
        const QString bmpPath = dir.filePath(u"out.bmp"_s);
        QCOMPARE(writeImageFile(pattern, bmpPath), QString());
        {
            QFile f(bmpPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.read(2), QByteArray("BM", 2));
        }
        const QImage bmpRead = decodeRoundTrip(bmpPath);
        QCOMPARE(bmpRead.size(), pattern.size());
        QCOMPARE(bmpRead.pixelColor(4, 12), QColor(220, 40, 20));
        QCOMPARE(bmpRead.pixelColor(24, 12), QColor(20, 80, 210));

        // TIFF: exact pixel match.
        const QString tifPath = dir.filePath(u"out.tiff"_s);
        QCOMPARE(writeImageFile(pattern, tifPath), QString());
        const QImage tifRead = decodeRoundTrip(tifPath);
        QCOMPARE(tifRead.size(), pattern.size());
        QCOMPARE(tifRead.pixelColor(4, 12), QColor(220, 40, 20));
        QCOMPARE(tifRead.pixelColor(24, 12), QColor(20, 80, 210));
    }

    // Windows and words are kept exactly; what looks like a photo is not, for a
    // tenth of the size; what cannot be a WebP is told what to be instead.
    void webpByWhatIsInThePicture()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto saved = [&](const QImage& image, bool* lossy) {
            const QString path = dir.filePath(u"out.webp"_s);
            if (const QString error = writeImageFile(image, path); !error.isEmpty()) {
                qWarning().noquote() << error;
                return QImage();
            }
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return QImage();
            const QByteArray bytes = file.readAll();
            const auto* data = reinterpret_cast<const uint8_t*>(bytes.constData());
            WebPBitstreamFeatures features;
            if (WebPGetFeatures(data, static_cast<size_t>(bytes.size()), &features) != VP8_STATUS_OK)
                return QImage();
            *lossy = features.format == 1;
            QImage read(features.width, features.height, features.has_alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
            return WebPDecodeBGRAInto(data, static_cast<size_t>(bytes.size()), read.bits(),
                       static_cast<size_t>(read.sizeInBytes()), static_cast<int>(read.bytesPerLine()))
                ? read : QImage();
        };

        bool lossy = true;
        const QImage plain = testPattern();
        QCOMPARE(saved(plain, &lossy).convertToFormat(QImage::Format_ARGB32), plain);
        QVERIFY(!lossy);

        QImage alpha(16, 16, QImage::Format_ARGB32_Premultiplied);
        alpha.fill(QColor(10, 200, 30, 128));
        const QImage alphaRead = saved(alpha, &lossy);
        QCOMPARE(alphaRead.pixelColor(4, 4).alpha(), 128);
        QCOMPARE(alphaRead, alpha.convertToFormat(QImage::Format_ARGB32));

        QImage photo(320, 240, QImage::Format_RGB32); // soft shapes with a camera's grain
        quint32 grain = 1;
        for (int y = 0; y < photo.height(); ++y) {
            for (int x = 0; x < photo.width(); ++x) {
                grain = grain * 1664525u + 1013904223u;
                const int n = static_cast<int>(grain >> 29);
                photo.setPixel(x, y, qRgb(90 + x / 4 + n, 60 + y / 3 + n, 120 + (x + y) / 8 + n));
            }
        }
        const QImage photoRead = saved(photo, &lossy);
        QVERIFY(lossy);
        QCOMPARE(photoRead.size(), photo.size());
        for (const QPoint at : {QPoint(20, 20), QPoint(160, 120), QPoint(300, 220)})
            QVERIFY(std::abs(qGreen(photoRead.pixel(at)) - qGreen(photo.pixel(at))) < 12);

        QImage tall(8, 16384, QImage::Format_RGB32);
        tall.fill(Qt::white);
        const QString tallPath = dir.filePath(u"tall.webp"_s);
        const QString error = writeImageFile(tall, tallPath);
        QVERIFY2(error.contains(u"16383"_s) && error.contains(u"PNG"_s), qPrintable(error));
        QVERIFY(!QFileInfo::exists(tallPath));
    }

    void atomicOverwriteAndReadOnlyProtection()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString target = dir.filePath(u"photo.png"_s);

        QImage v1(20, 20, QImage::Format_RGB32);
        v1.fill(QColor(10, 20, 30));
        QCOMPARE(writeImageFile(v1, target), QString());

        // Overwrite with v2: updated atomically, no leftover temp files.
        QImage v2(24, 24, QImage::Format_RGB32);
        v2.fill(QColor(200, 150, 100));
        QCOMPARE(writeImageFile(v2, target), QString());
        const QImage after(target);
        QCOMPARE(after.size(), QSize(24, 24));
        QCOMPARE(after.pixelColor(0, 0), QColor(200, 150, 100));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden), QStringList {u"photo.png"_s});

        // Read-only target: write fails cleanly and original bytes remain untouched.
        QFile original(target);
        QVERIFY(original.open(QIODevice::ReadOnly));
        const QByteArray beforeBytes = original.readAll();
        original.close();
        const std::wstring wTarget = QDir::toNativeSeparators(target).toStdWString();
        QVERIFY(::SetFileAttributesW(wTarget.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
        const auto restoreWritable = qScopeGuard([&] { ::SetFileAttributesW(wTarget.c_str(), FILE_ATTRIBUTE_NORMAL); });

        QImage v3(12, 12, QImage::Format_RGB32);
        v3.fill(Qt::yellow);
        const QString err = writeImageFile(v3, target);
        QVERIFY(!err.isEmpty());
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), beforeBytes);
        original.close();
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden), QStringList {u"photo.png"_s});

        // Non-existent directory fails cleanly.
        const QString missingErr = writeImageFile(v3, dir.filePath(u"missing/a.png"_s));
        QVERIFY(!missingErr.isEmpty());
    }

    void encodesPdfAccuratelyAndPaginatesLongImages()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // 1) Standard opaque image -> single-page PDF 1.4.
        const QImage pattern = testPattern();
        const QString pdfPath = dir.filePath(u"截图.pdf"_s);
        QCOMPARE(writeImageFile(pattern, pdfPath), QString());

        QByteArray bytes;
        {
            QFile f(pdfPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            bytes = f.readAll();
        }
        QVERIFY(bytes.startsWith("%PDF-1.4\n"));
        QVERIFY(bytes.contains("\nxref\n"));
        QVERIFY(bytes.contains("/Predictor 12"));
        QVERIFY(bytes.endsWith("%%EOF\n"));

        const bool hasPdfium = ws::extract::loadPdfium();
        QVERIFY2(hasPdfium, "pdfium.dll should be available beside tst_picturewrite");

        {
            FPDF_DOCUMENT doc = FPDF_LoadMemDocument64(bytes.constData(), static_cast<size_t>(bytes.size()), nullptr);
            QVERIFY(doc != nullptr);
            const auto closeDoc = qScopeGuard([&] { FPDF_CloseDocument(doc); });
            QCOMPARE(FPDF_GetPageCount(doc), 1);

            FPDF_PAGE page = FPDF_LoadPage(doc, 0);
            QVERIFY(page != nullptr);
            QVERIFY(std::abs(FPDF_GetPageWidthF(page) - 24.0f) < 0.05f);  // 32 px * 0.75
            QVERIFY(std::abs(FPDF_GetPageHeightF(page) - 18.0f) < 0.05f); // 24 px * 0.75
            FPDF_ClosePage(page);

            const QImage rendered = renderPdfPage(doc, 0, pattern.width(), pattern.height());
            QCOMPARE(rendered.pixelColor(4, 12), QColor(220, 40, 20));
            QCOMPARE(rendered.pixelColor(24, 12), QColor(20, 80, 210));
        }

        // 2) Semi-transparent ARGB32 image flattens onto white (no black halo).
        QImage alphaImg(16, 16, QImage::Format_ARGB32);
        alphaImg.fill(QColor(10, 200, 30, 128));
        const QString alphaPdf = dir.filePath(u"alpha.pdf"_s);
        QCOMPARE(writeImageFile(alphaImg, alphaPdf), QString());
        {
            QFile f(alphaPdf);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray raw = f.readAll();
            FPDF_DOCUMENT doc = FPDF_LoadMemDocument64(raw.constData(), static_cast<size_t>(raw.size()), nullptr);
            QVERIFY(doc != nullptr);
            const auto closeDoc = qScopeGuard([&] { FPDF_CloseDocument(doc); });
            const QImage rendered = renderPdfPage(doc, 0, 16, 16);
            const QColor px = rendered.pixelColor(8, 8);
            // (10*128 + 255*127 + 127)/255 = 132, (200*128 + 255*127 + 127)/255 = 227, (30*128 + 255*127 + 127)/255 = 142
            QVERIFY2(std::abs(px.red() - 132) <= 2 && std::abs(px.green() - 227) <= 2 && std::abs(px.blue() - 142) <= 2,
                qPrintable(px.name()));
        }

        // 3) Grayscale format fallback path.
        QImage gray(16, 16, QImage::Format_Grayscale8);
        gray.fill(88);
        const QString grayPdf = dir.filePath(u"gray.pdf"_s);
        QCOMPARE(writeImageFile(gray, grayPdf), QString());
        {
            QFile f(grayPdf);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray raw = f.readAll();
            FPDF_DOCUMENT doc = FPDF_LoadMemDocument64(raw.constData(), static_cast<size_t>(raw.size()), nullptr);
            QVERIFY(doc != nullptr);
            const auto closeDoc = qScopeGuard([&] { FPDF_CloseDocument(doc); });
            const QImage rendered = renderPdfPage(doc, 0, 16, 16);
            QCOMPARE(rendered.pixelColor(8, 8), QColor(88, 88, 88));
        }

        // 4) Extreme stitched long screenshot (16 x 35,000 px) auto-paginates into 3 pages
        //    under the PDF 14,400 pt page limit: 16,000 + 16,000 + 3,000 px.
        QImage longShot(16, 35000, QImage::Format_RGB32);
        for (int y = 0; y < 16000; ++y)
            std::fill_n(reinterpret_cast<QRgb*>(longShot.scanLine(y)), 16, qRgb(210, 30, 40));
        for (int y = 16000; y < 32000; ++y)
            std::fill_n(reinterpret_cast<QRgb*>(longShot.scanLine(y)), 16, qRgb(30, 180, 70));
        for (int y = 32000; y < 35000; ++y)
            std::fill_n(reinterpret_cast<QRgb*>(longShot.scanLine(y)), 16, qRgb(40, 90, 220));
        const QString longPdf = dir.filePath(u"long.pdf"_s);
        QCOMPARE(writeImageFile(longShot, longPdf), QString());
        {
            QFile f(longPdf);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray raw = f.readAll();
            FPDF_DOCUMENT doc = FPDF_LoadMemDocument64(raw.constData(), static_cast<size_t>(raw.size()), nullptr);
            QVERIFY(doc != nullptr);
            const auto closeDoc = qScopeGuard([&] { FPDF_CloseDocument(doc); });
            QCOMPARE(FPDF_GetPageCount(doc), 3);

            const std::array<float, 3> expectedHeights {12000.0f, 12000.0f, 2250.0f};
            const std::array<QColor, 3> expectedColors {QColor(210, 30, 40), QColor(30, 180, 70), QColor(40, 90, 220)};
            for (int p = 0; p < 3; ++p) {
                FPDF_PAGE page = FPDF_LoadPage(doc, p);
                QVERIFY(page != nullptr);
                QVERIFY(std::abs(FPDF_GetPageWidthF(page) - 12.0f) < 0.05f);
                QVERIFY(std::abs(FPDF_GetPageHeightF(page) - expectedHeights[static_cast<std::size_t>(p)]) < 0.5f);
                FPDF_ClosePage(page);

                const QImage rendered = renderPdfPage(doc, p, 16, 16);
                QCOMPARE(rendered.pixelColor(8, 8), expectedColors[static_cast<std::size_t>(p)]);
            }
        }

        // 5) Read-only PDF target is never corrupted on failed overwrite and reports permission reason (#786 #2).
        const std::wstring wPdf = QDir::toNativeSeparators(pdfPath).toStdWString();
        QVERIFY(::SetFileAttributesW(wPdf.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
        const auto restoreWritable = qScopeGuard([&] { ::SetFileAttributesW(wPdf.c_str(), FILE_ATTRIBUTE_NORMAL); });
        const QString pdfErr = writeImageFile(gray, pdfPath);
        QVERIFY2(pdfErr.contains(u"只读或没有写入权限"_s), qPrintable(pdfErr));
        {
            QFile f(pdfPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), bytes);
        }
    }

    // #786 #2, #3, #4: PNG/JPEG write errors preserve real Win32 reason, HDR tone-mapping
    // handles Inf/NaN without black spots or brightness crush, and failed writeJxr keeps old file.
    void hdrInfNanAndAtomicJxrAndWriteErrors()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // #2: Read-only PNG and JPEG targets report permission error instead of generic failure.
        QImage sample(8, 8, QImage::Format_RGB32);
        sample.fill(QColor(40, 120, 200));
        for (const QString& name : {u"ro.png"_s, u"ro.jpg"_s}) {
            const QString p = dir.filePath(name);
            QCOMPARE(writeImageFile(sample, p), QString());
            const std::wstring wp = QDir::toNativeSeparators(p).toStdWString();
            QVERIFY(::SetFileAttributesW(wp.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
            const auto restore = qScopeGuard([&] { ::SetFileAttributesW(wp.c_str(), FILE_ATTRIBUTE_NORMAL); });
            const QString err = writeImageFile(sample, p);
            QVERIFY2(err.contains(u"只读或没有写入权限"_s), qPrintable(err));
        }

        // #3: FP16 +Inf (0x7C00), -Inf (0xFC00), NaN (0x7E00), and normal 0.5 (0x3800).
        constexpr std::uint16_t kPosInf = 0x7C00;
        constexpr std::uint16_t kNegInf = 0xFC00;
        constexpr std::uint16_t kNaN = 0x7E00;
        constexpr std::uint16_t kHalf = 0x3800; // 0.5 linear
        constexpr std::uint16_t kOne = 0x3C00;  // 1.0 alpha
        const std::uint16_t row[4 * 4] {
            kPosInf, kPosInf, kPosInf, kOne,
            kNaN,    kNaN,    kNaN,    kOne,
            kNegInf, kPosInf, kNaN,    kOne,
            kHalf,   kHalf,   kHalf,   kOne,
        };
        const QImage sdr = mapScRgbToSdr(row, 4, 1, sizeof(row), 80.0);
        QCOMPARE(sdr.size(), QSize(4, 1));
        QCOMPARE(sdr.pixelColor(0, 0), QColor(255, 255, 255)); // +Inf -> white
        QCOMPARE(sdr.pixelColor(1, 0), QColor(0, 0, 0));       // NaN -> black
        QCOMPARE(sdr.pixelColor(2, 0), QColor(0, 255, 0));     // (-Inf, +Inf, NaN) -> saturated green
        // Normal 0.5 linear at 80 nits -> sRGB ~188 (must not be crushed by +Inf pixel!).
        QVERIFY2(qRed(sdr.pixel(3, 0)) >= 180 && qRed(sdr.pixel(3, 0)) <= 195,
            qPrintable(QString::number(qRed(sdr.pixel(3, 0)))));

        // #4: writeJxr failure (read-only target) leaves pre-existing .jxr intact.
        const QString jxr = dir.filePath(u"existing.jxr"_s);
        {
            QFile f(jxr);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("PREVIOUS-HDR-DATA");
        }
        const std::wstring wJxr = QDir::toNativeSeparators(jxr).toStdWString();
        QVERIFY(::SetFileAttributesW(wJxr.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
        const auto restoreJxr = qScopeGuard([&] { ::SetFileAttributesW(wJxr.c_str(), FILE_ATTRIBUTE_NORMAL); });
        const HdrPixels hdr = HdrPixels::fromScRgb(row, 4, 1, sizeof(row), 80.0);
        QVERIFY(!writeJxr(jxr, hdr));
        {
            QFile f(jxr);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), QByteArray("PREVIOUS-HDR-DATA"));
        }
    }
};

QTEST_MAIN(PictureWriteTest)
#include "tst_picturewrite.moc"
