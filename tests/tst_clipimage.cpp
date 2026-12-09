#include "ClipFiles.h"
#include "ClipImage.h"
#include "ClipThumbnailProvider.h"
#include "ColorSwatch.h"
#include "PhosphorGlyph.h"
#include "StyleHook.h"
#include "SystemTheme.h"
#include "TextLineSpacing.h"
#include "WindowPlacer.h"
#include "platform/ClipboardWatcher.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImageReader>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickTextureFactory>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <windows.h>
#include <shlobj.h> // DROPFILES
#include <wincodec.h>
#include <wrl/client.h>
#undef small // rpcndr.h's, for MIDL: a name below

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>

using namespace ws;
using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace {

// A JPEG XR file of `image`, by Windows Imaging Component: a picture Windows
// reads and no Qt image plugin does (as WebP is on a user's PC, where Win顺
// ships none for it).
bool writeJpegXr(const QImage& image, const QString& path)
{
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto uninitialize = qScopeGuard([com] {
        if (SUCCEEDED(com))
            ::CoUninitialize();
    });
    const QImage pixels = image.convertToFormat(QImage::Format_ARGB32); // BGRA in memory
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    return SUCCEEDED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))
        && SUCCEEDED(wic->CreateStream(&stream))
        && SUCCEEDED(stream->InitializeFromFilename(path.toStdWString().c_str(), GENERIC_WRITE))
        && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatWmp, nullptr, &encoder))
        && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))
        && SUCCEEDED(encoder->CreateNewFrame(&frame, &options)) && SUCCEEDED(frame->Initialize(options.Get()))
        && SUCCEEDED(frame->SetSize(static_cast<UINT>(pixels.width()), static_cast<UINT>(pixels.height())))
        && SUCCEEDED(frame->SetPixelFormat(&format)) && format == GUID_WICPixelFormat32bppBGRA
        && SUCCEEDED(frame->WritePixels(static_cast<UINT>(pixels.height()), static_cast<UINT>(pixels.bytesPerLine()),
            static_cast<UINT>(pixels.sizeInBytes()), const_cast<BYTE*>(pixels.constBits())))
        && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

QByteArray fixture(const QString& name)
{
    QFile file(QStringLiteral(WINSHUN_TEST_DATA "/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray still(const char* format)
{
    QImage image(16, 10, QImage::Format_ARGB32);
    image.fill(qRgba(35, 120, 210, 255));
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    return image.save(&buffer, format) ? bytes : QByteArray();
}

bool putGlobal(UINT format, const void* bytes, std::size_t size)
{
    HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, size);
    void* data = handle ? ::GlobalLock(handle) : nullptr;
    if (!data) {
        if (handle)
            ::GlobalFree(handle);
        return false;
    }
    std::memcpy(data, bytes, size);
    ::GlobalUnlock(handle);
    if (::SetClipboardData(format, handle))
        return true;
    ::GlobalFree(handle);
    return false;
}

// Files copied by `owner`, as a file manager copies them: CF_HDROP, no text.
bool copyFiles(HWND owner, const QStringList& paths)
{
    QByteArray drop(sizeof(DROPFILES), '\0');
    auto* header = reinterpret_cast<DROPFILES*>(drop.data());
    header->pFiles = sizeof(DROPFILES);
    header->fWide = TRUE;
    for (const QString& path : paths) {
        const QString native = QDir::toNativeSeparators(path);
        drop.append(reinterpret_cast<const char*>(native.utf16()), (native.size() + 1) * 2);
    }
    drop.append(2, '\0');
    if (!::OpenClipboard(owner))
        return false;
    ::EmptyClipboard();
    const bool ok = putGlobal(CF_HDROP, drop.constData(), static_cast<std::size_t>(drop.size()));
    ::CloseClipboard();
    return ok;
}

// Another program putting back what it borrowed the clipboard from, as
// 有道词典's 划词 does: its own window owns the write, and it stays running.
int putBack(const QString& text)
{
    const HWND owner = ::CreateWindowExW(
        0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    bool opened = false;
    for (int attempt = 0; owner && attempt < 50 && !opened; ++attempt) {
        opened = ::OpenClipboard(owner);
        if (!opened)
            ::Sleep(20);
    }
    if (!opened)
        return 2;
    ::EmptyClipboard();
    const bool ok = putGlobal(CF_UNICODETEXT, text.utf16(), static_cast<std::size_t>(text.size() + 1) * 2);
    ::CloseClipboard();
    ::Sleep(2000); // the owner stays while the watcher looks at it
    ::DestroyWindow(owner);
    return ok ? 0 : 3;
}

QByteArray clipboardBytes(const wchar_t* name)
{
    if (!::OpenClipboard(nullptr))
        return {};
    const auto close = qScopeGuard([] { ::CloseClipboard(); });
    const HANDLE handle = ::GetClipboardData(::RegisterClipboardFormatW(name));
    const void* data = handle ? ::GlobalLock(handle) : nullptr;
    if (!data)
        return {};
    const QByteArray bytes(static_cast<const char*>(data), static_cast<qsizetype>(::GlobalSize(handle)));
    ::GlobalUnlock(handle);
    return bytes;
}

} // namespace

QQuickItem* itemNamed(QQuickItem* root, const QString& name)
{
    if (!root)
        return nullptr;
    if (root->objectName() == name)
        return root;
    for (QQuickItem* child : root->childItems())
        if (QQuickItem* found = itemNamed(child, name))
            return found;
    return nullptr;
}

// What an Image with sourceSize 162 x 102 (a row's thumbnail slot) asks its
// provider for at this scaling: Qt multiplies by the device pixel ratio.
QSize askedPixels(qreal dpr)
{
    return QSize(static_cast<int>(162 * dpr), static_cast<int>(102 * dpr));
}

// A picture larger than what was asked for, as Qt shrinks it to fit (the
// aspect kept, each side rounded): QQuickPixmap's own rule for a sourceSize.
QSize fittedPixels(QSize original, QSize asked)
{
    const qreal ratio = std::min(qreal(asked.width()) / original.width(), qreal(asked.height()) / original.height());
    return ratio < 1 ? QSize(qRound(original.width() * ratio), qRound(original.height() * ratio)) : original;
}

class ClipImageTest : public QObject {
    Q_OBJECT

public:
    explicit ClipImageTest(bool isolated)
        : m_isolated(isolated)
    {
    }

private slots:
    void initTestCase()
    {
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        qmlRegisterSingletonType<SystemTheme>(
            "WinShun", 1, 0, "SystemTheme", [](QQmlEngine*, QJSEngine*) -> QObject* { return new SystemTheme; });
        qmlRegisterSingletonType(folder.resolved(QUrl(u"Theme.qml"_s)), "WinShun", 1, 0, "Theme");
        qmlRegisterType<ColorSwatch>("WinShun", 1, 0, "ColorSwatch");
        qmlRegisterType<PhosphorGlyph>("WinShun", 1, 0, "PhosphorGlyph");
        qmlRegisterType<StyleHook>("WinShun", 1, 0, "StyleHook");
        qmlRegisterType<TextLineSpacing>("WinShun", 1, 0, "TextLineSpacing"); // ClipPreview's selectable text
        qmlRegisterType<WindowPlacer>("WinShun", 1, 0, "WindowPlacer"); // ClipPictureViewer's place and size
    }

    void codecsAndOriginals_data()
    {
        QTest::addColumn<QByteArray>("encoded");
        QTest::addColumn<ClipImageFormat>("format");
        QTest::addColumn<bool>("animated");
        QTest::newRow("png") << still("PNG") << ClipImageFormat::Png << false;
        QTest::newRow("jpeg") << still("JPEG") << ClipImageFormat::Jpeg << false;
        QTest::newRow("bmp") << still("BMP") << ClipImageFormat::Png << false;
        QTest::newRow("gif") << fixture(u"clipboard-animated.gif"_s) << ClipImageFormat::Gif << true;
    }

    void codecsAndOriginals()
    {
        QFETCH(QByteArray, encoded);
        QFETCH(ClipImageFormat, format);
        QFETCH(bool, animated);
        QVERIFY(!encoded.isEmpty());
        const auto decoded = decodeClipImage(encoded);
        QVERIFY(!decoded.firstFrame.isNull());
        QCOMPARE(decoded.format, format);
        QCOMPARE(decoded.animated, animated);
        QVERIFY(!decoded.hash.isEmpty());
        if (!encoded.startsWith("BM"))
            QCOMPARE(decoded.data, encoded);
        else
            QVERIFY(decoded.data.startsWith("\x89PNG"));

        QTemporaryDir dir;
        ClipStore store(dir.filePath(u"history"_s));
        QVERIFY(store.open(1'790'000'000'000));
        ClipCapture capture;
        capture.kind = ClipKind::Image;
        capture.imageData = decoded.data;
        capture.imageFormat = decoded.format;
        capture.animated = decoded.animated;
        capture.hash = decoded.hash;
        capture.width = decoded.firstFrame.width();
        capture.height = decoded.firstFrame.height();
        const qint64 id = store.add(capture, 1'790'000'000'000);
        QVERIFY(id > 0);
        const QString path = store.payload(id).imagePath;
        QVERIFY(path.endsWith(u'.' + clipImageExtension(format)));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), decoded.data);
        file.close();
        auto records = store.remove(std::span(&id, 1));
        QVERIFY(!store.clip(id));
        QVERIFY(QFile::exists(path));
        store.restore(std::move(records));
        QCOMPARE(store.clip(id)->imageFormat, format);
        QCOMPARE(store.clip(id)->animated, animated);
        store.close();
        QVERIFY(store.open(1'790'000'000'000));
        QCOMPARE(store.clip(id)->imageFormat, format);
        QCOMPARE(store.clip(id)->animated, animated);
        QCOMPARE(store.payload(id).imagePath, path);
        const auto exported = clipfiles::images(store, {store.clip(id)}, dir.filePath(u"export"_s), u"图片"_s);
        QCOMPARE(exported.error, clipfiles::Error::None);
        QCOMPARE(exported.paths.size(), 1);
        QFile copy(exported.paths.front());
        QVERIFY(copy.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), decoded.data);
        copy.close();
        QCOMPARE(store.clearHistory(), 1);
        store.close(); // wait for the asynchronous file removal
        QVERIFY(!QFile::exists(path));
    }

    void animationIdentityUsesEveryFrame()
    {
        const auto first = decodeClipImage(fixture(u"clipboard-animated.gif"_s));
        const auto other = decodeClipImage(fixture(u"clipboard-other-animation.gif"_s));
        QVERIFY(first.animated && other.animated);
        QCOMPARE(first.firstFrame, other.firstFrame);
        QVERIFY(first.hash != other.hash);
        QCOMPARE(first.hash, decodeClipImage(first.data).hash);
        QVERIFY(first.hash != imagePixelHash(first.firstFrame));
        QCOMPARE(decodeClipImage(still("PNG")).hash, decodeClipImage(still("BMP")).hash);
    }

    void rotatedPhotosAndBadInputs()
    {
        const QByteArray jpeg = fixture(u"clipboard-oriented.jpg"_s);
        const auto rotated = decodeClipImage(jpeg);
        QCOMPARE(rotated.firstFrame.size(), QSize(10, 16));
        QCOMPARE(rotated.data, jpeg);
        for (const QByteArray& bytes : {QByteArray(), QByteArray("GIF89a"), QByteArray("not an image"),
                 QByteArray("<svg xmlns='http://www.w3.org/2000/svg' width='1' height='1'/>")})
            QVERIFY(decodeClipImage(bytes).firstFrame.isNull());
        const auto rejected = decodeClipImage(fixture(u"clipboard-oversized.png"_s));
        QVERIFY(rejected.tooBig);
        QVERIFY(rejected.firstFrame.isNull());
    }

    void nativeCaptureAndCopy_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("gif") << u"GIF"_s << fixture(u"clipboard-animated.gif"_s);
        QTest::newRow("gif-mime") << u"image/gif"_s << fixture(u"clipboard-animated.gif"_s);
        QTest::newRow("jpeg") << u"JFIF"_s << still("JPEG");
        QTest::newRow("jpeg-mime") << u"image/jpeg"_s << still("JPEG");
        QTest::newRow("png") << u"PNG"_s << still("PNG");
        QTest::newRow("bmp-mime") << u"image/bmp"_s << still("BMP");
        QTest::newRow("damaged-gif-falls-back") << u"GIF"_s << QByteArray("broken GIF");
    }

    void nativeCaptureAndCopy()
    {
        if (!m_isolated) {
            const QString reason
                = u"Private clipboard unavailable (Windows error %1); the user's clipboard is never used"_s.arg(
                    qEnvironmentVariable("WINSHUN_TEST_CLIP_IMAGE_ERROR"));
            QSKIP(qPrintable(reason));
        }
        QFETCH(QString, name);
        QFETCH(QByteArray, bytes);
        const HWND owner = ::CreateWindowExW(
            0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(owner);
        const auto destroy = qScopeGuard([owner] { ::DestroyWindow(owner); });
        const auto put = [](UINT format, const QByteArray& value) {
            HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(value.size()));
            if (!handle)
                return false;
            void* data = ::GlobalLock(handle);
            if (!data) {
                ::GlobalFree(handle);
                return false;
            }
            std::memcpy(data, value.constData(), static_cast<std::size_t>(value.size()));
            ::GlobalUnlock(handle);
            if (::SetClipboardData(format, handle))
                return true;
            ::GlobalFree(handle);
            return false;
        };
        QVERIFY(::OpenClipboard(owner));
        ::EmptyClipboard();
        ::CloseClipboard();
        QList<ClipCapture> captures;
        ClipboardWatcher watcher({.record = true}, {.captured = [this, &captures](ClipCapture capture) {
            QMetaObject::invokeMethod(
                this, [&captures, capture = std::move(capture)] { captures.append(capture); }, Qt::QueuedConnection);
        }});
        QVERIFY(watcher.listening());
        QVERIFY(::OpenClipboard(owner));
        ::EmptyClipboard();
        const bool offered = put(::RegisterClipboardFormatW(qUtf16Printable(name)), bytes);
        // Simulate programs offering a flattened preview alongside the original.
        const QByteArray png = still("PNG");
        const bool fallback = name == u"PNG" || name == u"image/bmp" || put(::RegisterClipboardFormatW(L"PNG"), png);
        ::CloseClipboard();
        QVERIFY(offered && fallback);
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 1, 3000);
        const auto& capture = captures.front();
        const auto decoded = decodeClipImage(bytes.startsWith("broken") ? png : bytes);
        QCOMPARE(capture.imageData, decoded.data);
        QCOMPARE(capture.imageFormat, decoded.format);
        QCOMPARE(capture.animated, decoded.animated);
        QCOMPARE(capture.hash, decoded.hash);
        watcher.setOptions({});

        std::atomic<int> copied = -1;
        watcher.write({.imageData = capture.imageData}, [&](auto sequence) { copied = sequence ? 1 : 0; });
        QTRY_COMPARE_WITH_TIMEOUT(copied.load(), 1, 3000);
        const wchar_t* native = decoded.format == ClipImageFormat::Gif ? L"GIF"
            : decoded.format == ClipImageFormat::Jpeg                  ? L"JFIF"
                                                                       : L"PNG";
        QCOMPARE(clipboardBytes(native), decoded.data);
        QVERIFY(!decodeClipImage(clipboardBytes(L"image/png")).firstFrame.isNull());
    }

    // CF_DIB's and CF_DIBV5's pixels are written from the picture's own rows
    // (GitHub #467: no copies of a full screen in between), whichever of the
    // three 32-bit formats it is in; read back, they are the picture.
    void dibRowsFromEach32BitFormat_data()
    {
        QTest::addColumn<QImage::Format>("format");
        QTest::newRow("RGB32") << QImage::Format_RGB32;
        QTest::newRow("ARGB32") << QImage::Format_ARGB32;
        QTest::newRow("ARGB32_Premultiplied") << QImage::Format_ARGB32_Premultiplied;
    }

    void dibRowsFromEach32BitFormat()
    {
        QFETCH(QImage::Format, format);
        QImage straight(7, 5, QImage::Format_ARGB32); // each pixel its own colour: a row or a channel out of place shows
        for (int y = 0; y < straight.height(); ++y) {
            for (int x = 0; x < straight.width(); ++x)
                straight.setPixel(x, y, qRgba(30 * x + 5, 40 * y + 9, 200 - 10 * x, format == QImage::Format_RGB32 || (x + y) % 3 ? 255 : 128));
        }
        const QImage picture = straight.convertToFormat(format);
        QVERIFY(dibRowsReady(picture));
        QVERIFY(!dibRowsReady(picture.convertToFormat(QImage::Format_RGB888)));
        QCOMPARE(dibRowsSize(picture), std::size_t {7 * 5 * 4});
        BITMAPV5HEADER header {sizeof(BITMAPV5HEADER)};
        header.bV5Width = picture.width();
        header.bV5Height = picture.height();
        header.bV5Planes = 1;
        header.bV5BitCount = 32;
        header.bV5Compression = BI_BITFIELDS;
        header.bV5RedMask = 0x00FF0000;
        header.bV5GreenMask = 0x0000FF00;
        header.bV5BlueMask = 0x000000FF;
        header.bV5AlphaMask = 0xFF000000;
        QByteArray dib(reinterpret_cast<const char*>(&header), sizeof header);
        dib.resize(dib.size() + static_cast<qsizetype>(dibRowsSize(picture)));
        writeDibRows(picture, reinterpret_cast<uchar*>(dib.data()) + sizeof header);
        const QImage back = imageFromDib(dib).convertToFormat(QImage::Format_ARGB32);
        QCOMPARE(back.size(), straight.size());
        for (int y = 0; y < straight.height(); ++y) {
            for (int x = 0; x < straight.width(); ++x) {
                // Premultiplied and back loses a little of a translucent pixel's colour.
                const QRgb want = straight.pixel(x, y), got = back.pixel(x, y);
                const int slack = format == QImage::Format_ARGB32_Premultiplied && qAlpha(want) < 255 ? 2 : 0;
                QCOMPARE(qAlpha(got), qAlpha(want));
                QVERIFY2(std::abs(qRed(got) - qRed(want)) <= slack && std::abs(qGreen(got) - qGreen(want)) <= slack
                        && std::abs(qBlue(got) - qBlue(want)) <= slack,
                    qPrintable(u"%1, %2"_s.arg(x).arg(y)));
            }
        }
    }

    // CF_DIB's rows: 24 bits, each row padded to 4 bytes (7 pixels: 21 bytes
    // and 3 of padding), a translucent pixel as it looks on white.
    void dib24RowsFromEach32BitFormat_data()
    {
        dibRowsFromEach32BitFormat_data();
    }

    void dib24RowsFromEach32BitFormat()
    {
        QFETCH(QImage::Format, format);
        const bool opaque = format == QImage::Format_RGB32;
        QImage straight(7, 5, QImage::Format_ARGB32);
        for (int y = 0; y < straight.height(); ++y) {
            for (int x = 0; x < straight.width(); ++x) {
                const int alpha = opaque || (x + y) % 3 ? 255 : (x + y) % 2 ? 128 : 0;
                straight.setPixel(x, y, qRgba(30 * x + 5, 40 * y + 9, 200 - 10 * x, alpha));
            }
        }
        QImage picture = straight.convertToFormat(format);
        if (opaque) { // a screen grab's fourth byte is 0, which means nothing in RGB32
            for (int y = 0; y < picture.height(); ++y) {
                auto* row = reinterpret_cast<quint32*>(picture.scanLine(y));
                for (int x = 0; x < picture.width(); ++x)
                    row[x] &= 0x00FFFFFFu;
            }
        }
        constexpr int kStride = 24;
        QCOMPARE(dib24RowsSize(picture), std::size_t {kStride * 5});
        BITMAPINFOHEADER header {sizeof(BITMAPINFOHEADER)};
        header.biWidth = picture.width();
        header.biHeight = picture.height();
        header.biPlanes = 1;
        header.biBitCount = 24;
        header.biCompression = BI_RGB;
        QByteArray dib(reinterpret_cast<const char*>(&header), sizeof header);
        dib.resize(dib.size() + static_cast<qsizetype>(dib24RowsSize(picture)), '\x7f');
        auto* rows = reinterpret_cast<uchar*>(dib.data()) + sizeof header;
        writeDib24Rows(picture, rows);
        for (int y = 0; y < 5; ++y) {
            for (int i = 21; i < kStride; ++i)
                QCOMPARE(rows[y * kStride + i], uchar {0});
        }
        const QImage back = imageFromDib(dib);
        QCOMPARE(back.size(), straight.size());
        QVERIFY(!back.hasAlphaChannel());
        for (int y = 0; y < straight.height(); ++y) {
            for (int x = 0; x < straight.width(); ++x) {
                const QRgb pixel = straight.pixel(x, y);
                const int alpha = qAlpha(pixel);
                const auto onWhite = [alpha](int channel) { return (channel * alpha + 255 * (255 - alpha) + 127) / 255; };
                const QRgb got = back.pixel(x, y);
                const int slack = alpha == 255 ? 0 : 1;
                QVERIFY2(std::abs(qRed(got) - onWhite(qRed(pixel))) <= slack && std::abs(qGreen(got) - onWhite(qGreen(pixel))) <= slack
                        && std::abs(qBlue(got) - onWhite(qBlue(pixel))) <= slack,
                    qPrintable(u"%1, %2: %3 for %4"_s.arg(x).arg(y).arg(got, 8, 16).arg(pixel, 8, 16)));
            }
        }
    }

    // A screen grab's pixels come from GDI, which leaves each one's fourth
    // byte 0; as Format_RGB32 that byte means nothing. CF_DIBV5 gets them
    // opaque, or a program that reads its alpha sees an empty picture.
    void rgb32UnusedByteIsWrittenOpaque()
    {
        QByteArray grabbed(6 * 4 * 4, '\0');
        auto* pixels = reinterpret_cast<quint32*>(grabbed.data());
        for (int i = 0; i < 6 * 4; ++i)
            pixels[i] = 0x00204060u + static_cast<quint32>(i); // no 0xFF on top
        const QImage picture(reinterpret_cast<const uchar*>(grabbed.constData()), 6, 4, 6 * 4, QImage::Format_RGB32);
        QVERIFY(dibRowsReady(picture));
        QByteArray rows(static_cast<qsizetype>(dibRowsSize(picture)), '\0');
        writeDibRows(picture, reinterpret_cast<uchar*>(rows.data()));
        const auto* written = reinterpret_cast<const quint32*>(rows.constData());
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 6; ++x) // bottom-up
                QCOMPARE(written[(3 - y) * 6 + x], 0xFF204060u + static_cast<quint32>(y * 6 + x));
        }
        // The same picture on its way from the screenshot plugin.
        const QImage handed = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(handed.pixel(2, 1), 0xFF204060u + 8u);
    }

    // A screenshot comes with its pixels (ClipWrite::image): the clipboard
    // gets those, its PNG as it was handed over.
    void pixelsInHandAreWrittenAsTheyAre()
    {
        if (!m_isolated)
            QSKIP("Private clipboard unavailable; the user's clipboard is never used");
        QImage picture(12, 9, QImage::Format_ARGB32_Premultiplied);
        picture.fill(qRgba(35, 120, 210, 255));
        picture.setPixel(3, 2, qRgba(250, 10, 20, 255));
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && picture.save(&buffer, "PNG"));
        ClipboardWatcher watcher({}, {});
        for (const bool inHand : {true, false}) {
            std::atomic<int> copied = -1;
            watcher.write({.imageData = png, .image = inHand ? picture : QImage()}, [&](auto sequence) { copied = sequence ? 1 : 0; });
            QTRY_COMPARE_WITH_TIMEOUT(copied.load(), 1, 3000);
            QCOMPARE(clipboardBytes(L"PNG"), png);
            for (const UINT format : {UINT {CF_DIB}, UINT {CF_DIBV5}}) {
                QVERIFY(::OpenClipboard(nullptr));
                const HANDLE handle = ::GetClipboardData(format);
                const void* data = handle ? ::GlobalLock(handle) : nullptr;
                const QByteArray dib = data ? QByteArray(static_cast<const char*>(data), static_cast<qsizetype>(::GlobalSize(handle))) : QByteArray();
                if (data)
                    ::GlobalUnlock(handle);
                ::CloseClipboard();
                const QImage back = imageFromDib(dib);
                QCOMPARE(back.size(), picture.size());
                QCOMPARE(back.pixelColor(3, 2), QColor(250, 10, 20));
                QCOMPARE(back.pixelColor(11, 8), QColor(35, 120, 210));
            }
        }
    }

    // What other programs make of a screenshot copied (GitHub #497: pasted
    // by Directory Opus, a .bmp FastStone showed black): the bitmap Windows
    // gives one that asks for CF_BITMAP, and CF_DIB's bytes as one that
    // writes them into a .bmp file takes them. 13 pixels wide: rows padded.
    void screenshotReadAsOtherProgramsReadIt()
    {
        if (!m_isolated)
            QSKIP("Private clipboard unavailable; the user's clipboard is never used");
        QImage picture(13, 9, QImage::Format_ARGB32_Premultiplied);
        picture.fill(qRgba(35, 120, 210, 255));
        picture.setPixel(3, 2, qRgba(250, 10, 20, 255));
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && picture.save(&buffer, "PNG"));
        ClipboardWatcher watcher({}, {});
        std::atomic<int> copied = -1;
        watcher.write({.imageData = png, .image = picture}, [&](auto sequence) { copied = sequence ? 1 : 0; });
        QTRY_COMPARE_WITH_TIMEOUT(copied.load(), 1, 3000);

        QVERIFY(::OpenClipboard(nullptr));
        const auto close = qScopeGuard([] { ::CloseClipboard(); });
        // CF_BITMAP, made by Windows from CF_DIBV5: read at 32 bits, its
        // fourth byte opaque too.
        const auto bitmap = static_cast<HBITMAP>(::GetClipboardData(CF_BITMAP));
        QVERIFY2(bitmap, qPrintable(u"no CF_BITMAP: error %1"_s.arg(::GetLastError())));
        BITMAPINFO info {};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = picture.width();
        info.bmiHeader.biHeight = -picture.height(); // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        QImage seen(picture.size(), QImage::Format_ARGB32); // the fourth byte kept as it came
        const HDC screen = ::GetDC(nullptr);
        const int rows = ::GetDIBits(screen, bitmap, 0, static_cast<UINT>(picture.height()), seen.bits(), &info, DIB_RGB_COLORS);
        ::ReleaseDC(nullptr, screen);
        QCOMPARE(rows, picture.height());
        QCOMPARE(seen.pixelColor(3, 2), QColor(250, 10, 20));
        QCOMPARE(seen.pixelColor(11, 8), QColor(35, 120, 210));
        QCOMPARE(qAlpha(seen.pixel(0, 0)), 255);

        // CF_DIB: a plain 24-bit bitmap, written into a .bmp as it is; no
        // fourth byte a viewer could take for transparency.
        const HANDLE handle = ::GetClipboardData(CF_DIB);
        QVERIFY(handle);
        const auto* dib = static_cast<const uchar*>(::GlobalLock(handle));
        QVERIFY(dib);
        const auto unlock = qScopeGuard([handle] { ::GlobalUnlock(handle); });
        BITMAPINFOHEADER header {};
        std::memcpy(&header, dib, sizeof header);
        QCOMPARE(header.biSize, DWORD {sizeof header});
        QCOMPARE(header.biCompression, DWORD {BI_RGB});
        QCOMPARE(header.biBitCount, WORD {24});
        constexpr std::size_t kStride = 40; // 13 × 3 bytes, padded to 4
        QCOMPARE(header.biSizeImage, DWORD {kStride * 9});
        QVERIFY(::GlobalSize(handle) >= sizeof header + kStride * 9);
        const auto pixelAt = [&](int x, int y) { // rows bottom-up, B, G, R
            const uchar* p = dib + sizeof header + (8 - y) * kStride + x * 3;
            return QColor(p[2], p[1], p[0]);
        };
        QCOMPARE(pixelAt(3, 2), QColor(250, 10, 20));
        QCOMPARE(pixelAt(12, 8), QColor(35, 120, 210));
    }

    // 有道词典's 划词 presses Ctrl+C in the program in front; files copied
    // there (no text) are the clipboard's for about a second, then 有道 puts
    // back what was there before, as its own write. Only that is recorded.
    void copyPutBackByAnotherProgramIsDropped()
    {
        if (!m_isolated)
            QSKIP("Private clipboard unavailable; the user's clipboard is never used");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(u"borrowed.md"_s);
        QVERIFY(QFile(file).open(QIODevice::WriteOnly));
        const HWND owner = ::CreateWindowExW(
            0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(owner);
        const auto destroy = qScopeGuard([owner] { ::DestroyWindow(owner); });
        QVERIFY(::OpenClipboard(owner));
        ::EmptyClipboard();
        ::CloseClipboard();
        QList<ClipCapture> captures;
        ClipboardWatcher watcher({.record = true}, {.captured = [this, &captures](ClipCapture capture) {
            QMetaObject::invokeMethod(
                this, [&captures, capture = std::move(capture)] { captures.append(capture); }, Qt::QueuedConnection);
        }});
        QVERIFY(watcher.listening());
        QTest::qWait(200); // started: what it finds there already is not held (ClipCapture::initial)

        QVERIFY(copyFiles(owner, {file}));
        QTest::qWait(400); // read by now (40 ms), and held
        QCOMPARE(captures.size(), 0);
        QProcess other;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"WINSHUN_TEST_CLIP_PUT_BACK"_s, u"what was there before"_s);
        other.setProcessEnvironment(environment);
        other.start(QCoreApplication::applicationFilePath(), {});
        QVERIFY(other.waitForStarted(5000));
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 1, 3000);
        QCOMPARE(captures.front().kind, ClipKind::Text);
        QCOMPARE(captures.front().text, u"what was there before"_s);
        QTest::qWait(1800); // past the hold: the files never come
        QCOMPARE(captures.size(), 1);
        QVERIFY(other.waitForFinished(5000));
        QCOMPARE(other.exitCode(), 0);
    }

    // Files or a picture copied by the user: held a moment, then kept; at
    // once when the program copies again, or the history is looked at.
    void heldCopyIsKept()
    {
        if (!m_isolated)
            QSKIP("Private clipboard unavailable; the user's clipboard is never used");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QStringList files;
        for (const QString& name : {u"a.png"_s, u"b.pdf"_s, u"c.md"_s}) {
            files.append(dir.filePath(name));
            QVERIFY(QFile(files.back()).open(QIODevice::WriteOnly));
        }
        const HWND owner = ::CreateWindowExW(
            0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(owner);
        const auto destroy = qScopeGuard([owner] { ::DestroyWindow(owner); });
        QVERIFY(::OpenClipboard(owner));
        ::EmptyClipboard();
        ::CloseClipboard();
        QList<ClipCapture> captures;
        ClipboardWatcher watcher({.record = true}, {.captured = [this, &captures](ClipCapture capture) {
            QMetaObject::invokeMethod(
                this, [&captures, capture = std::move(capture)] { captures.append(capture); }, Qt::QueuedConnection);
        }});
        QVERIFY(watcher.listening());
        QTest::qWait(200); // started: what it finds there already is not held (ClipCapture::initial)

        // Nobody puts it back: kept after the hold.
        QVERIFY(copyFiles(owner, {files[0]}));
        QTest::qWait(700);
        QCOMPARE(captures.size(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 1, 3000);
        QCOMPARE(captures[0].kind, ClipKind::Files);
        QCOMPARE(captures[0].text, QDir::toNativeSeparators(files[0]));

        // Copied again by the same program before the hold is over: the
        // first is kept at once, the second held in its turn.
        QVERIFY(copyFiles(owner, {files[1]}));
        QTest::qWait(200);
        QVERIFY(copyFiles(owner, {files[2]}));
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 2, 600);
        QCOMPARE(captures[1].text, QDir::toNativeSeparators(files[1]));
        // The history looked at: the held one goes in now.
        watcher.recordHeldNow();
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 3, 600);
        QCOMPARE(captures[2].text, QDir::toNativeSeparators(files[2]));
        // Win顺 writing the clipboard (a paste from the history, never read
        // back): the held one goes in first.
        QVERIFY(copyFiles(owner, {files[0]}));
        QTest::qWait(200);
        std::atomic<int> written = -1;
        watcher.write({.text = u"pasted from the history"_s}, [&](auto sequence) { written = sequence ? 1 : 0; });
        QTRY_COMPARE_WITH_TIMEOUT(written.load(), 1, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 4, 600);
        QCOMPARE(captures[3].text, QDir::toNativeSeparators(files[0]));
        QTest::qWait(300);
        QCOMPARE(captures.size(), 4); // its own write is not recorded as a copy

        // Text is never held.
        QVERIFY(::OpenClipboard(owner));
        ::EmptyClipboard();
        const QString text = u"copied words"_s;
        QVERIFY(putGlobal(CF_UNICODETEXT, text.utf16(), static_cast<std::size_t>(text.size() + 1) * 2));
        ::CloseClipboard();
        QTRY_COMPARE_WITH_TIMEOUT(captures.size(), 5, 600);
        QCOMPARE(captures[4].text, text);
    }

    // The rows' thumbnails: the size and pixels Qt itself makes of a file
    // for a sourceSize, kept for the next request, errors as Qt reports them.
    void clipThumbnailsMatchQtAndAreKept()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"截图 #1 100%.png"_s);
        QImage picture(1380, 1080, QImage::Format_RGB32);
        for (int y = 0; y < picture.height(); ++y) {
            for (int x = 0; x < picture.width(); ++x)
                picture.setPixel(x, y, qRgb(x % 256, y % 256, (x * y) % 256));
        }
        QVERIFY(picture.save(path, "PNG"));
        QImage small(40, 30, QImage::Format_RGB32);
        small.fill(Qt::red);
        const QString smallPath = dir.filePath(u"small.png"_s);
        QVERIFY(small.save(smallPath));
        const QString broken = dir.filePath(u"broken.png"_s);
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not an image");
        file.close();

        QQmlEngine engine;
        engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider);
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nImage { asynchronous: true; sourceSize.width: 162; sourceSize.height: 102 }", QUrl());
        const auto shown = [&](const QString& source) {
            auto* image = qobject_cast<QQuickItem*>(component.create());
            image->setProperty("source", source);
            return std::unique_ptr<QQuickItem>(image);
        };
        // As QQuickPixmap reads the file itself for that sourceSize: asked in
        // the screen's pixels (162 x 102 at 100%), fitted with the aspect
        // kept (102 high, 130 wide there), shown at that many pixels.
        const qreal dpr = qGuiApp->devicePixelRatio();
        const QSize asked = askedPixels(dpr);
        const QSize fitted = fittedPixels(picture.size(), asked);
        if (dpr == 1.0)
            QCOMPARE(fitted, QSize(130, 102));
        QImageReader reader(path);
        reader.setAutoTransform(true);
        reader.setScaledSize(fitted);
        const QImage expected = reader.read();
        const QString url = ClipThumbnailProvider::url(path, 7);
        auto first = shown(url);
        QTRY_COMPARE(first->property("status").toInt(), 1); // Image.Ready
        QCOMPARE(QSizeF(first->implicitWidth(), first->implicitHeight()), QSizeF(fitted) / dpr);
        // Kept: asked again (a row scrolled back to), it is there at once,
        // before the request returns, the pixels Qt would have made.
        ClipThumbnailProvider provider;
        std::unique_ptr<QQuickImageResponse> again(
            provider.requestImageResponse(url.mid(QStringLiteral("image://clipthumb/").size()), asked));
        std::unique_ptr<QQuickTextureFactory> factory(again->textureFactory());
        QVERIFY(factory);
        QCOMPARE(factory->image().convertToFormat(QImage::Format_RGB32), expected.convertToFormat(QImage::Format_RGB32));
        // Smaller than the slot: as it is, never enlarged.
        auto smallImage = shown(ClipThumbnailProvider::url(smallPath));
        QTRY_COMPARE(smallImage->property("status").toInt(), 1);
        QCOMPARE(QSizeF(smallImage->implicitWidth(), smallImage->implicitHeight()), QSizeF(40, 30) / dpr);
        // Not a picture: an error naming the file, as Qt's own.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u".*Error decoding: .*broken\\.png.*"_s));
        auto none = shown(ClipThumbnailProvider::url(broken));
        QTRY_COMPARE(none->property("status").toInt(), 3); // Image.Error
        // The address: any path, and a file written again gets another one.
        QVERIFY(ClipThumbnailProvider::url(path, 1) != ClipThumbnailProvider::url(path, 2));
        QVERIFY(!url.contains(u'#') && !url.contains(u'%'));
    }

    // A picture copied as a file that no Qt decoder Win顺 ships reads (WebP,
    // HEIC ... on a user's PC: GitHub #373): its thumbnail by Windows' own
    // decoder, fitted to the slot as Qt's would be, not the file's icon.
    void clipThumbnailsOfPicturesQtCannotRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"照片 1.jxr"_s);
        QImage picture(400, 300, QImage::Format_ARGB32);
        picture.fill(qRgb(30, 144, 255));
        QVERIFY(writeJpegXr(picture, path));
        QVERIFY(!QImageReader(path).canRead()); // what makes it a test of Windows' decoder

        QQmlEngine engine;
        engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider);
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nImage { asynchronous: true; sourceSize.width: 162; sourceSize.height: 102 }", QUrl());
        std::unique_ptr<QQuickItem> image(qobject_cast<QQuickItem*>(component.create()));
        QVERIFY(image);
        image->setProperty("source", ClipThumbnailProvider::url(path, 3));
        QTRY_COMPARE(image->property("status").toInt(), 1); // Image.Ready
        const qreal dpr = qGuiApp->devicePixelRatio();
        const QSize asked = askedPixels(dpr); // as the Image asked: in the screen's pixels
        const QSize fitted = fittedPixels(picture.size(), asked); // fits 102 high: 136 x 102 at 100%
        QCOMPARE(QSizeF(image->implicitWidth(), image->implicitHeight()), QSizeF(fitted) / dpr);

        ClipThumbnailProvider provider; // the pixels, kept from that request
        std::unique_ptr<QQuickImageResponse> again(provider.requestImageResponse(
            ClipThumbnailProvider::url(path, 3).mid(QStringLiteral("image://clipthumb/").size()), asked));
        std::unique_ptr<QQuickTextureFactory> factory(again->textureFactory());
        QVERIFY(factory);
        const QColor middle = factory->image().pixelColor(fitted.width() / 2, fitted.height() / 2);
        QVERIFY2(qAbs(middle.red() - 30) <= 8 && qAbs(middle.green() - 144) <= 8 && qAbs(middle.blue() - 255) <= 8,
            qPrintable(middle.name()));
    }

    // Qt may delete a response before its job is done: the engine that asked
    // is gone (a window's, each of these tests'), or it no longer wants the
    // picture. The job then has no one to give it to and touches nothing of
    // what was deleted (it wrote into it: a crash on a pool thread); it keeps
    // the picture for the next time.
    void clipThumbnailOutlivesItsResponse()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"大图.png"_s);
        QImage picture(3000, 2000, QImage::Format_RGB32);
        picture.fill(qRgb(200, 80, 40));
        QVERIFY(picture.save(path, "PNG"));
        ClipThumbnailProvider provider;
        const auto id = [&](int stamp) {
            return ClipThumbnailProvider::url(path, stamp).mid(QStringLiteral("image://clipthumb/").size());
        };
        constexpr int kFirst = 100, kAsked = 12;
        for (int stamp = kFirst; stamp < kFirst + kAsked; ++stamp)
            delete provider.requestImageResponse(id(stamp), QSize(162, 102)); // gone before its picture is read
        const auto allKept = [&] {
            for (int stamp = kFirst; stamp < kFirst + kAsked; ++stamp) {
                std::unique_ptr<QQuickImageResponse> again(provider.requestImageResponse(id(stamp), QSize(162, 102)));
                if (!std::unique_ptr<QQuickTextureFactory>(again->textureFactory()))
                    return false;
            }
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(allKept(), 20000);
    }

    void imageFileRowLoadsAtBothSizesAndReusesItsDelegate()
    {
        QTest::failOnWarning(QRegularExpression(u"TypeError|ReferenceError|Cannot assign|Binding loop"_s));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"手机截图 #+ 100%.JPG"_s);
        QImage phone(900, 1600, QImage::Format_RGB32);
        phone.fill(QColor(35, 120, 210));
        QVERIFY(phone.save(path, "JPEG"));
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        QQmlEngine engine;
        engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider);
        QQmlComponent component(&engine, folder.resolved(QUrl(u"ClipRow.qml"_s)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"index"_s, 0}, {u"clipId"_s, 1}, {u"kind"_s, 3},
            {u"title"_s, u"手机截图 #+ 100%.JPG"_s}, {u"detail"_s, u"Weixin · 刚刚"_s},
            {u"icon"_s, QUrl::fromLocalFile(path).toString()},
            {u"image"_s, ClipThumbnailProvider::url(path)}, {u"swatch"_s, QString()},
            {u"order"_s, 0}, {u"groupName"_s, QString()}, {u"pinned"_s, false},
            {u"missing"_s, false}, {u"movable"_s, false}, {u"afterPinned"_s, false}, {u"screenshot"_s, false}, {u"pasted"_s, false}, {u"hotkey"_s, QString()}, {u"fileCount"_s, 1},
            {u"formulaWidth"_s, 0.0}, {u"formulaHeight"_s, 0.0}, {u"spoken"_s, QString()},
        }));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* row = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(row);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        window.setProperty("_q_showWithoutActivating", true);
        const int themeType = qmlTypeId("WinShun", 1, 0, "Theme");
        window.setColor(engine.singletonInstance<QObject*>(themeType)->property("background").value<QColor>());
        window.resize(760, 142);
        row->setParentItem(window.contentItem());
        row->setSize(QSizeF(760, 142));
        window.show();
        auto* thumbnail = row->findChild<QQuickItem*>(u"clipboardThumbnail"_s);
        auto* icon = row->findChild<QQuickItem*>(u"clipboardFileIcon"_s);
        QVERIFY(thumbnail);
        QVERIFY(icon);
        QVERIFY(row->property("picture").toBool());
        for (bool large : {false, true}) {
            row->setProperty("pictureSize", large ? u"large"_s : u"standard"_s);
            QTRY_COMPARE(thumbnail->property("status").toInt(), 1); // Image.Ready
            QVERIFY(thumbnail->isVisible());
            QVERIFY(!icon->isVisible());
            const qreal height = large ? 130 : 68;
            QVERIFY(qAbs(thumbnail->height() - height) <= 1);
            QVERIFY(qAbs(thumbnail->width() / thumbnail->height() - 900.0 / 1600) < 0.02);
        }
        const QImage rendered = window.grabWindow();
        QVERIFY(!rendered.isNull());
        const QPointF center = thumbnail->mapToScene(QPointF(thumbnail->width() / 2, thumbnail->height() / 2));
        const QColor pixel = rendered.pixelColor(qRound(center.x() * window.devicePixelRatio()),
            qRound(center.y() * window.devicePixelRatio()));
        QVERIFY(qAbs(pixel.red() - 35) <= 2 && qAbs(pixel.green() - 120) <= 2 && qAbs(pixel.blue() - 210) <= 2);
        const QString screenshot = qEnvironmentVariable("WINSHUN_CLIP_ROW_SCREENSHOT");
        if (!screenshot.isEmpty())
            QVERIFY(rendered.save(screenshot));
        // "small": in an icon's place, the row no higher than a text's (GitHub #328).
        row->setProperty("pictureSize", u"small"_s);
        QTRY_VERIFY(thumbnail->property("status").toInt() == 1 && thumbnail->height() <= 32 && thumbnail->width() <= 32);
        QVERIFY(thumbnail->isVisible());
        QVERIFY(qAbs(thumbnail->width() / thumbnail->height() - 900.0 / 1600) < 0.08);
        if (!screenshot.isEmpty())
            QVERIFY(window.grabWindow().save(screenshot + u".small.png"_s));
        // Several pictures copied as files: how many, on the thumbnail; not on the small one.
        auto* count = row->findChild<QQuickItem*>(u"clipboardPictureCount"_s);
        QVERIFY(count);
        row->setProperty("fileCount", 3);
        QVERIFY(!count->isVisible());
        row->setProperty("pictureSize", u"standard"_s);
        QTRY_VERIFY(count->isVisible());
        const QRectF badge = count->mapRectToItem(thumbnail, QRectF(QPointF(), count->size()));
        QVERIFY(QRectF(QPointF(), thumbnail->size()).contains(badge));
        if (!screenshot.isEmpty())
            QVERIFY(window.grabWindow().save(screenshot + u".count.png"_s));
        row->setProperty("fileCount", 1);
        QVERIFY(!count->isVisible());
        // A broken image keeps its file icon; changing the reused row clears the old picture.
        const QString broken = dir.filePath(u"broken.jpg"_s);
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not an image");
        file.close();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u".*Error decoding:.*"_s));
        row->setProperty("image", ClipThumbnailProvider::url(broken));
        QTRY_COMPARE(thumbnail->property("status").toInt(), 3); // Image.Error
        QTRY_COMPARE(icon->property("status").toInt(), 1);
        QVERIFY(icon->isVisible());
        QVERIFY(!thumbnail->isVisible());
        QCOMPARE(icon->size(), QSizeF(32, 32));
        row->setProperty("image", QString());
        QVERIFY(!row->property("picture").toBool());
        QCOMPARE(thumbnail->property("status").toInt(), 0); // Image.Null
        QVERIFY(icon->isVisible());
        row->setProperty("kind", 0);
        QVERIFY(!icon->isVisible());
        row->setProperty("kind", 4);
        QVERIFY(row->property("picture").toBool()); // an owned image being written still reserves its row
    }

    // Text with a formula (GitHub #367): its look in the picture's place on
    // a picture's taller row, the text's sign not showing around it; plain
    // text keeps its sign.
    void textLookRow()
    {
        QTest::failOnWarning(QRegularExpression(u"TypeError|ReferenceError|Cannot assign|Binding loop"_s));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"7.png"_s);
        QImage look(330, 96, QImage::Format_RGB32); // three times a formula of 110 x 32
        look.fill(Qt::white);
        for (int y = 30; y < 66; ++y)
            std::fill_n(reinterpret_cast<QRgb*>(look.scanLine(y)) + 40, 250, qRgb(0, 0, 0));
        QVERIFY(look.save(path, "PNG"));
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        QQmlEngine engine;
        engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider);
        QQmlComponent component(&engine, folder.resolved(QUrl(u"ClipRow.qml"_s)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"index"_s, 0}, {u"clipId"_s, 7}, {u"kind"_s, 0},
            {u"title"_s, u"E=mc2"_s}, {u"detail"_s, u"WPS Office · 刚刚 · 5 字"_s},
            {u"icon"_s, QString()}, {u"image"_s, ClipThumbnailProvider::url(path, 1)}, {u"swatch"_s, QString()},
            {u"order"_s, 0}, {u"groupName"_s, QString()}, {u"pinned"_s, false},
            {u"missing"_s, false}, {u"movable"_s, false}, {u"afterPinned"_s, false}, {u"screenshot"_s, false}, {u"pasted"_s, false}, {u"hotkey"_s, QString()}, {u"fileCount"_s, 0},
            {u"formulaWidth"_s, 0.0}, {u"formulaHeight"_s, 0.0}, {u"spoken"_s, QString()},
        }));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* row = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(row);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        window.setProperty("_q_showWithoutActivating", true);
        const int themeType = qmlTypeId("WinShun", 1, 0, "Theme");
        const QColor background = engine.singletonInstance<QObject*>(themeType)->property("background").value<QColor>();
        window.setColor(background);
        window.resize(760, 80);
        row->setParentItem(window.contentItem());
        row->setSize(QSizeF(760, 80));
        window.show();
        auto* thumbnail = row->findChild<QQuickItem*>(u"clipboardThumbnail"_s);
        auto* tile = row->findChild<QQuickItem*>(u"clipboardTextTile"_s);
        auto* slot = row->findChild<QQuickItem*>(u"clipboardIconSlot"_s);
        QVERIFY(thumbnail && tile && slot);
        QVERIFY(row->property("picture").toBool());
        QTRY_COMPARE(thumbnail->property("status").toInt(), 1); // Image.Ready
        QVERIFY(thumbnail->isVisible());
        QVERIFY(!tile->isVisible());
        QCOMPARE(slot->width(), 108.0); // a picture's slot ...
        QVERIFY(thumbnail->width() <= 108 && thumbnail->height() < slot->height()); // ... the formula whole in it
        // Above the formula, inside the slot: the row as it is beside the slot
        // (its highlight, if any), no tile's tint.
        const QImage rendered = window.grabWindow();
        const qreal dpr = window.devicePixelRatio();
        const QString screenshot = qEnvironmentVariable("WINSHUN_CLIP_ROW_SCREENSHOT");
        if (!screenshot.isEmpty())
            QVERIFY(rendered.save(screenshot + u".look.png"_s));
        const auto at = [&](QPointF point) {
            const QPointF scene = slot->mapToScene(point);
            return rendered.pixelColor(qRound(scene.x() * dpr), qRound(scene.y() * dpr));
        };
        const QColor pixel = at(QPointF(slot->width() / 2, 2));
        const QColor beside = at(QPointF(slot->width() + 8, 2));
        QVERIFY2(qAbs(pixel.red() - beside.red()) <= 2 && qAbs(pixel.green() - beside.green()) <= 2
                && qAbs(pixel.blue() - beside.blue()) <= 2,
            qPrintable(pixel.name() + u" beside "_s + beside.name()));
        // Plain text: the sign, in an icon's place.
        row->setProperty("image", QString());
        QVERIFY(!row->property("picture").toBool());
        QVERIFY(tile->isVisible());
        QCOMPARE(slot->width(), 32.0);
    }

    // A formula 公式识别 copied (GitHub #514): drawn where words show their
    // first line, its letters as large as the title's and in the title's
    // colour on nothing (not black on a white box), with 公式识别's sign;
    // never its code. Too wide, it fits the room words have; under the
    // buttons it is cut short with an ellipsis, not drawn again smaller.
    void formulaRow()
    {
        QTest::failOnWarning(QRegularExpression(u"TypeError|ReferenceError|Cannot assign|Binding loop"_s));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // As 公式识别 draws a look: 3 times the document's size, black on white.
        const auto lookFile = [&](const QString& name, QSize size) {
            QImage look(size, QImage::Format_RGB32);
            look.fill(Qt::white);
            QPainter(&look).fillRect(QRect(size.width() / 10, size.height() / 4, size.width() * 8 / 10, size.height() / 2), Qt::black);
            const QString path = dir.filePath(name);
            return look.save(path, "PNG") ? path : QString();
        };
        const QString narrow = lookFile(u"narrow.png"_s, QSize(330, 96)); // 110 x 32 in the document
        QVERIFY(!narrow.isEmpty());
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        QQmlEngine engine;
        engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider);
        QQmlComponent component(&engine, folder.resolved(QUrl(u"ClipRow.qml"_s)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"index"_s, 0}, {u"clipId"_s, 8}, {u"kind"_s, 0},
            {u"title"_s, QString()}, {u"detail"_s, u"Win顺 · 刚刚 · LaTeX 公式"_s},
            {u"icon"_s, QString()}, {u"image"_s, ClipThumbnailProvider::url(narrow, 1)}, {u"swatch"_s, QString()},
            {u"order"_s, 0}, {u"groupName"_s, QString()}, {u"pinned"_s, false},
            {u"missing"_s, false}, {u"movable"_s, false}, {u"afterPinned"_s, false}, {u"screenshot"_s, false}, {u"pasted"_s, false}, {u"hotkey"_s, QString()}, {u"fileCount"_s, 0},
            {u"formulaWidth"_s, 110.0}, {u"formulaHeight"_s, 32.0}, {u"spoken"_s, QString()},
        }));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* row = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(row);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        window.setProperty("_q_showWithoutActivating", true);
        const auto* theme = engine.singletonInstance<QObject*>(qmlTypeId("WinShun", 1, 0, "Theme"));
        QVERIFY(theme);
        const QColor background = theme->property("background").value<QColor>();
        const QColor ink = theme->property("text").value<QColor>();
        window.setColor(background);
        window.resize(760, 120);
        row->setParentItem(window.contentItem());
        row->setSize(QSizeF(760, 80));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::mouseMove(&window, QPoint(380, 40)); // over the row, then below it: no buttons
        QTest::mouseMove(&window, QPoint(380, 110));
        QTRY_VERIFY(!row->property("showActions").toBool());
        const auto part = [&](const QString& name) {
            auto* item = row->findChild<QQuickItem*>(name);
            if (!item)
                qWarning().noquote() << "no" << name;
            return item;
        };
        auto* formula = part(u"clipboardFormula"_s);
        auto* line = part(u"clipboardRowFormula"_s);
        auto* ellipsis = part(u"clipboardFormulaEllipsis"_s);
        auto* title = part(u"clipboardRowTitle"_s);
        auto* tile = part(u"clipboardTextTile"_s);
        auto* sign = part(u"clipboardTextSign"_s);
        auto* thumbnail = part(u"clipboardThumbnail"_s);
        QVERIFY(formula && line && ellipsis && title && tile && sign && thumbnail);
        QVERIFY(row->property("formula").toBool());
        QVERIFY(!row->property("picture").toBool());
        QTRY_COMPARE(formula->property("status").toInt(), 1); // Image.Ready
        QVERIFY(formula->isVisible());
        QVERIFY(!title->isVisible()); // no code
        QVERIFY(tile->isVisible());
        QCOMPARE(sign->property("iconName").toString(), u"function"_s);
        QCOMPARE(thumbnail->property("status").toInt(), 0); // Image.Null: the look is read once, for the formula
        // Its letters as large as the title's: 公式识别 draws them 11 pt.
        const qreal scale = row->property("titleSize").toReal() / (11.0 * 96 / 72);
        QVERIFY2(qAbs(formula->width() - 110 * scale) <= 1 && qAbs(formula->height() - 32 * scale) <= 1,
            qPrintable(u"%1 x %2 at %3"_s.arg(formula->width()).arg(formula->height()).arg(scale)));
        QCOMPARE(row->property("formulaNeeded").toReal(),
            std::ceil(32 * scale) + 12 + row->property("detailRoom").toReal());
        // In the title's colour where the formula is black, the row's own background where it is white.
        const QImage rendered = window.grabWindow();
        const qreal dpr = window.devicePixelRatio();
        const auto at = [&](QQuickItem* item, QPointF point) {
            const QPointF scene = item->mapToScene(point);
            return rendered.pixelColor(qRound(scene.x() * dpr), qRound(scene.y() * dpr));
        };
        const auto alike = [](const QColor& a, const QColor& b) {
            return qAbs(a.red() - b.red()) <= 3 && qAbs(a.green() - b.green()) <= 3 && qAbs(a.blue() - b.blue()) <= 3;
        };
        const QColor onBackground = QColor::fromRgbF(ink.redF() * ink.alphaF() + background.redF() * (1 - ink.alphaF()),
            ink.greenF() * ink.alphaF() + background.greenF() * (1 - ink.alphaF()),
            ink.blueF() * ink.alphaF() + background.blueF() * (1 - ink.alphaF()));
        const QColor letters = at(formula, QPointF(formula->width() / 2, formula->height() / 2));
        const QColor paper = at(formula, QPointF(2, 2));
        const QColor beside = at(formula, QPointF(-4, 2)); // the row there (its highlight, if any)
        const QString screenshot = qEnvironmentVariable("WINSHUN_CLIP_ROW_SCREENSHOT");
        if (!screenshot.isEmpty())
            QVERIFY(rendered.save(screenshot + u".formula.png"_s));
        QVERIFY2(alike(letters, onBackground) || alike(letters, ink), qPrintable(letters.name() + u" for "_s + ink.name()));
        QVERIFY2(alike(paper, beside), qPrintable(paper.name() + u" beside "_s + beside.name()));

        // Wider than the row: as wide as the room words have where no buttons
        // show, its letters between the title's size and the detail line's.
        const qreal room = row->property("textRoom").toReal();
        const qreal titleSize = row->property("titleSize").toReal();
        const auto* metrics = row->property("metrics").value<QObject*>();
        QVERIFY(metrics);
        const qreal captionSize = metrics->property("uiCaption").toReal();
        const qreal lookLetters = 11.0 * 96 / 72;
        const auto showWide = [&](const QString& name, qreal width) {
            const QString path = lookFile(name, QSize(qRound(width * 3), 90));
            row->setProperty("image", ClipThumbnailProvider::url(path, 1));
            row->setProperty("formulaWidth", qRound(width * 3) / 3.0);
            row->setProperty("formulaHeight", 30.0);
            return !path.isEmpty();
        };
        const qreal fitting = lookLetters * room / ((titleSize + captionSize) / 2); // letters between the two sizes
        QVERIFY(showWide(u"wide.png"_s, fitting));
        QTRY_VERIFY(formula->property("status").toInt() == 1 && formula->width() <= room && formula->width() >= room - 2);
        QVERIFY(!line->property("cut").toBool());
        QVERIFY(!ellipsis->isVisible());
        const QSizeF fitted = formula->size();
        // Under the buttons: cut short, the same size.
        row->setProperty("handleHeld", true);
        QVERIFY(line->property("cut").toBool());
        QVERIFY(ellipsis->isVisible());
        QCOMPARE(formula->size(), fitted);
        QCOMPARE(formula->property("status").toInt(), 1);
        row->setProperty("handleHeld", false);
        QVERIFY(!ellipsis->isVisible());
        // Longer still: no smaller than the detail line's letters, cut short there.
        QVERIFY(showWide(u"longer.png"_s, fitting * 3));
        const qreal longWidth = row->property("formulaWidth").toReal() * captionSize / lookLetters;
        QTRY_VERIFY2(formula->property("status").toInt() == 1 && qAbs(formula->width() - longWidth) <= 1,
            qPrintable(u"%1 for %2"_s.arg(formula->width()).arg(longWidth)));
        QVERIFY(line->property("cut").toBool());
        QVERIFY(ellipsis->isVisible());
        const QRectF dots = ellipsis->mapRectToItem(row, QRectF(QPointF(), ellipsis->size()));
        QVERIFY2(dots.right() <= line->mapToItem(row, QPointF(line->width(), 0)).x() + 0.5, "the ellipsis inside the room");
        QVERIFY(showWide(u"wide.png"_s, fitting));
        QTRY_VERIFY(formula->property("status").toInt() == 1 && !line->property("cut").toBool());

        // Its note before it, the formula after the note.
        row->setProperty("title", u"<b>碳排放</b>"_s);
        auto* note = row->findChild<QQuickItem*>(u"clipboardFormulaNote"_s);
        QVERIFY(note && note->isVisible());
        QTRY_VERIFY(formula->property("status").toInt() == 1
            && formula->width() <= room - row->property("noteRoom").toReal() - row->property("noteGap").toReal() + 0.5);
        QVERIFY(formula->mapToItem(row, QPointF()).x() >= note->mapToItem(row, QPointF(note->width(), 0)).x());
        QVERIFY(!line->property("cut").toBool());
        row->setProperty("title", QString());

        // Its look unreadable: its note and form, as words have, no blank.
        const QString broken = dir.filePath(u"broken.png"_s);
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not an image");
        file.close();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u".*Error decoding:.*"_s));
        row->setProperty("image", ClipThumbnailProvider::url(broken, 1));
        QTRY_COMPARE(formula->property("status").toInt(), 3); // Image.Error
        QVERIFY(!line->isVisible());
        QVERIFY(title->isVisible());
    }

    void animatedPreviewCanPauseAndReleasesHiddenImages()
    {
        QTest::failOnWarning(QRegularExpression(u"TypeError|ReferenceError|Cannot assign|Binding loop"_s));
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        QQmlEngine engine;
        QQmlComponent component(&engine, folder.resolved(QUrl(u"ClipPreview.qml"_s)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* preview = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(preview);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        window.setProperty("_q_showWithoutActivating", true);
        const int themeType = qmlTypeId("WinShun", 1, 0, "Theme");
        const auto* theme = engine.singletonInstance<QObject*>(themeType);
        QVERIFY(theme);
        window.setColor(theme->property("background").value<QColor>());
        window.resize(360, 300);
        preview->setParentItem(window.contentItem());
        preview->setSize(QSizeF(360, 300));
        QVariantMap info {{u"id"_s, u"1"_s}, {u"kind"_s, 4}, {u"width"_s, 160}, {u"height"_s, 100},
            {u"animated"_s, true},
            {u"image"_s, QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_DATA "/clipboard-animated.gif")).toString()}};
        preview->setProperty("info", info);
        window.show();
        window.lower();
        QTRY_VERIFY(preview->findChild<QObject*>(u"clipboardAnimation"_s));
        auto* animation = preview->findChild<QObject*>(u"clipboardAnimation"_s);
        QTRY_COMPARE(animation->property("status").toInt(), 1); // Image.Ready
        QCOMPARE(animation->property("frameCount").toInt(), 2);
        auto* toggle = preview->findChild<QObject*>(u"clipboardAnimationToggle"_s);
        QVERIFY(toggle);
        if (animation->property("paused").toBool())
            QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTRY_VERIFY(!animation->property("paused").toBool());
        const int frame = animation->property("currentFrame").toInt();
        QTRY_VERIFY_WITH_TIMEOUT(animation->property("currentFrame").toInt() != frame, 2000);
        QVERIFY(QMetaObject::invokeMethod(toggle, "clicked"));
        QTRY_VERIFY(animation->property("paused").toBool());
        const int pausedFrame = animation->property("currentFrame").toInt();
        QTest::qWait(350);
        QCOMPARE(animation->property("currentFrame").toInt(), pausedFrame);
        const QString screenshot = qEnvironmentVariable("WINSHUN_CLIP_IMAGE_SCREENSHOT");
        if (!screenshot.isEmpty())
            QVERIFY(window.grabWindow().save(screenshot));
        window.hide();
        QTRY_VERIFY(!preview->findChild<QObject*>(u"clipboardAnimation"_s));
    }

    // GitHub #414: a picture's words are folded under their heading unless
    // asked for, and a click on the picture asks for it large.
    void pictureWordsFoldAndPictureClick()
    {
        QTest::failOnWarning(QRegularExpression(u"TypeError|ReferenceError|Cannot assign|Binding loop"_s));
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        QQmlEngine engine;
        QQmlComponent component(&engine, folder.resolved(QUrl(u"ClipPreview.qml"_s)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"wordsShown"_s, false}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* preview = qobject_cast<QQuickItem*>(object.get());
        QVERIFY(preview);
        QQuickWindow window;
        window.setFlags(Qt::Tool | Qt::WindowDoesNotAcceptFocus);
        window.setProperty("_q_showWithoutActivating", true);
        window.resize(360, 420);
        preview->setParentItem(window.contentItem());
        preview->setSize(QSizeF(360, 420));
        const QString path = QStringLiteral(WINSHUN_TEST_DATA "/clipboard-oriented.jpg");
        const QSize size = QImageReader(path).size();
        preview->setProperty("info", QVariantMap {{u"id"_s, u"1"_s}, {u"kind"_s, 4}, {u"width"_s, size.width()},
            {u"height"_s, size.height()}, {u"image"_s, QUrl::fromLocalFile(path).toString()},
            {u"words"_s, u"图里的一行字"_s}});
        window.show();
        window.lower();

        auto* words = preview->findChild<QQuickItem*>(u"clipboardPictureWords"_s);
        auto* heading = preview->findChild<QQuickItem*>(u"clipboardPictureWordsToggle"_s);
        QVERIFY(words && heading);
        QVERIFY(heading->isVisible());
        QVERIFY(!words->isVisible()); // folded: the heading and 复制文字 only
        QSignalSpy toggled(preview, SIGNAL(wordsToggled()));
        QVERIFY(QMetaObject::invokeMethod(object.get(), "wordsToggled"));
        QCOMPARE(toggled.count(), 1);
        preview->setProperty("wordsShown", true);
        QVERIFY(words->isVisible());
        QCOMPARE(words->property("text").toString(), u"图里的一行字"_s);

        auto* zoom = preview->findChild<QQuickItem*>(u"clipboardPictureZoom"_s);
        QVERIFY(zoom);
        QVERIFY(!zoom->property("enabled").toBool()); // not in the hover's preview
        preview->setProperty("pictureZoomable", true);
        QTRY_VERIFY(zoom->property("enabled").toBool()); // once the picture is there
        QSignalSpy clicked(preview, SIGNAL(pictureClicked()));
        const QPoint middle = zoom->mapToScene(QPointF(zoom->width() / 2, zoom->height() / 2)).toPoint();
        QTest::mouseClick(&window, Qt::LeftButton, {}, middle);
        QTRY_COMPARE(clicked.count(), 1);
        window.hide();
    }

    // GitHub #414: the picture large beside the clipboard window, fitted in
    // the room there; else past its list; the wheel's zoom and back to fitted
    // with a new picture, once it is read.
    void pictureViewerBesideTheWindow()
    {
        QTest::failOnWarning(QRegularExpression(u"TypeError|ReferenceError|Cannot assign|Binding loop"_s));
        const QUrl folder = QUrl::fromLocalFile(QStringLiteral(WINSHUN_QML_DIR "/"));
        QQmlEngine engine;
        QQmlComponent hostComponent(&engine);
        hostComponent.setData("import QtQuick; Window { x: 100; y: 100; width: 600; height: 500; visible: true; flags: Qt.Tool }",
            QUrl(u"host.qml"_s));
        std::unique_ptr<QObject> host(hostComponent.create());
        QVERIFY2(host, qPrintable(hostComponent.errorString()));
        const QString path = QStringLiteral(WINSHUN_TEST_DATA "/clipboard-oriented.jpg");
        QQmlComponent component(&engine, folder.resolved(QUrl(u"ClipPictureViewer.qml"_s)));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        // A picture larger than the room on the right: fitted into it.
        const QSize shown(2880, 1704);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({
            {u"host"_s, QVariant::fromValue(host.get())}, {u"hostRect"_s, QRectF(100, 100, 600, 500)},
            {u"availableArea"_s, QRectF(0, 0, 1920, 1040)}, {u"source"_s, QUrl::fromLocalFile(path).toString()},
            {u"pixels"_s, QSizeF(shown)}, {u"caption"_s, u"PNG"_s}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* viewer = qobject_cast<QQuickWindow*>(object.get());
        QVERIFY(viewer);
        QTRY_VERIFY(viewer->isVisible());
        const qreal dpr = viewer->devicePixelRatio();
        const qreal natural = shown.width() / dpr;
        const qreal fit = std::min({1.0, (1920 - 700 - 16 - 24) / natural, (1040 - 16 - 24 - 36) / (shown.height() / dpr)});
        QCOMPARE(viewer->x(), 708); // right of it, 8 apart
        QVERIFY(viewer->x() + viewer->width() <= 1920 - 8);
        QVERIFY(viewer->y() >= 8 && viewer->y() + viewer->height() <= 1040 - 8);
        QCOMPARE(viewer->width(), int(std::ceil(std::min(1920.0 - 700 - 16, natural * fit + 24))));
        const auto named = [viewer](const QString& name) { return itemNamed(viewer->contentItem(), name); };
        auto* view = named(u"clipboardPictureViewerView"_s);
        QVERIFY(view);
        QVERIFY(std::abs(view->property("scale").toReal() - view->property("fitScale").toReal()) < 1e-6);
        QQuickItem* image = nullptr;
        QTRY_VERIFY((image = named(u"clipboardPictureViewerImage"_s)));
        QVERIFY(image);
        QTRY_COMPARE(image->property("status").toInt(), 1); // Image.Ready

        const qreal fitted = view->property("scale").toReal();
        QVERIFY(QMetaObject::invokeMethod(view, "zoomAt", Q_ARG(QVariant, 2.0), Q_ARG(QVariant, 50.0), Q_ARG(QVariant, 50.0)));
        QVERIFY(std::abs(view->property("scale").toReal() - fitted * 2) < 1e-6);
        auto* caption = named(u"clipboardPictureViewerCaption"_s);
        auto* zoomed = named(u"clipboardPictureViewerScale"_s);
        QVERIFY(caption && zoomed);
        QCOMPARE(caption->property("text").toString(), u"PNG"_s);
        QCOMPARE(zoomed->property("text").toString(), u" · %1%"_s.arg(qRound(fitted * 2 * 100)));
        object->setProperty("source", QUrl::fromLocalFile(QStringLiteral(WINSHUN_TEST_DATA "/clipboard-animated.gif")).toString());
        QCOMPARE(view->property("zoom").toReal(), fitted * 2); // the one before, until the next is read
        QTRY_COMPARE(view->property("zoom").toReal(), 0.0); // then the next: fitted again

        // No room beside it: past its list, over its preview (the list kept clear)...
        object->setProperty("listWidth", 480);
        object->setProperty("hostRect", QRectF(300, 100, 1320, 500));
        QCOMPARE(viewer->x(), 300 + 480 + 8);
        QVERIFY(viewer->x() + viewer->width() <= 1920 - 8);
        // ...and with no room there either: over the middle of the screen.
        object->setProperty("listWidth", 1320);
        QCOMPARE(viewer->x(), int(std::round((1920 - viewer->width()) / 2.0)));
        viewer->close();

        // Styled through popupHost.prepareMenuWindow before its first show (DWM border/shadow/corners).
        QQmlComponent popupHostComponent(&engine);
        popupHostComponent.setData(
            "import QtQuick; QtObject { property var prepared: null; property bool wasVisible: true; "
            "function prepareMenuWindow(w) { prepared = w; wasVisible = w.visible } }",
            QUrl(u"popupHost.qml"_s));
        std::unique_ptr<QObject> popupHost(popupHostComponent.create());
        QVERIFY2(popupHost, qPrintable(popupHostComponent.errorString()));
        std::unique_ptr<QObject> styledViewer(component.createWithInitialProperties({
            {u"host"_s, QVariant::fromValue(host.get())}, {u"popupHost"_s, QVariant::fromValue(popupHost.get())},
            {u"hostRect"_s, QRectF(100, 100, 600, 500)}, {u"availableArea"_s, QRectF(0, 0, 1920, 1040)},
            {u"source"_s, QUrl::fromLocalFile(path).toString()}, {u"pixels"_s, QSizeF(shown)}, {u"caption"_s, u"PNG"_s}}));
        QVERIFY2(styledViewer, qPrintable(component.errorString()));
        auto* styledWindow = qobject_cast<QQuickWindow*>(styledViewer.get());
        QVERIFY(styledWindow);
        QCOMPARE(popupHost->property("prepared").value<QObject*>(), styledWindow);
        QCOMPARE(popupHost->property("wasVisible").toBool(), false);
        QTRY_VERIFY(styledWindow->isVisible());
        styledWindow->close();

        QQmlComponent hoverComponent(&engine, folder.resolved(QUrl(u"ClipHoverPreview.qml"_s)));
        QVERIFY2(hoverComponent.isReady(), qPrintable(hoverComponent.errorString()));
        QQmlComponent metricsComponent(&engine, folder.resolved(QUrl(u"UiScale.qml"_s)));
        std::unique_ptr<QObject> metrics(metricsComponent.create());
        QVERIFY2(metrics, qPrintable(metricsComponent.errorString()));
        popupHost->setProperty("prepared", QVariant());
        popupHost->setProperty("wasVisible", true);
        std::unique_ptr<QObject> hoverObj(hoverComponent.createWithInitialProperties({
            {u"host"_s, QVariant::fromValue(host.get())}, {u"popupHost"_s, QVariant::fromValue(popupHost.get())},
            {u"anchorRect"_s, QRectF(100, 100, 400, 52)}, {u"availableArea"_s, QRectF(0, 0, 1920, 1040)},
            {u"metrics"_s, QVariant::fromValue(metrics.get())}, {u"info"_s, QVariantMap {{u"kind"_s, 0}, {u"text"_s, u"hello"_s}}}}));
        QVERIFY2(hoverObj, qPrintable(hoverComponent.errorString()));
        auto* hoverWindow = qobject_cast<QQuickWindow*>(hoverObj.get());
        QVERIFY(hoverWindow);
        QCOMPARE(popupHost->property("prepared").value<QObject*>(), hoverWindow);
        QCOMPARE(popupHost->property("wasVisible").toBool(), false);
        QTRY_VERIFY(hoverWindow->isVisible());
        hoverWindow->close();
    }

private:
    bool m_isolated;
};

int main(int argc, char** argv)
{
    // copyPutBackByAnotherProgramIsDropped's other program, on the test's
    // private desktop (inherited).
    if (const QString text = qEnvironmentVariable("WINSHUN_TEST_CLIP_PUT_BACK"); !text.isEmpty())
        return putBack(text);
    const QString requestedStation = qEnvironmentVariable("WINSHUN_TEST_CLIP_IMAGE_STATION");
    if (requestedStation.isEmpty()) {
        // The child starts on a private desktop before any DLL can create a
        // window. Switching the current Qt thread's desktop is too late.
        QCoreApplication runner(argc, argv);
        const HWINSTA original = ::GetProcessWindowStation();
        QString name = u"WinShun-ClipboardImageTest-%1"_s.arg(::GetCurrentProcessId());
        HWINSTA station = ::CreateWindowStationW(qUtf16Printable(name), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS, nullptr);
        if (!station) {
            // Non-administrators may create an unnamed station only. Refuse
            // an existing one so parallel tests never share a clipboard.
            station = ::CreateWindowStationW(nullptr, CWF_CREATE_ONLY, WINSTA_ALL_ACCESS, nullptr);
            wchar_t generatedName[256] {};
            DWORD length = 0;
            if (station && ::GetUserObjectInformationW(station, UOI_NAME, generatedName, sizeof generatedName, &length))
                name = QString::fromWCharArray(generatedName);
        }
        HDESK desktop = nullptr;
        if (station && ::SetProcessWindowStation(station))
            desktop = ::CreateDesktopW(L"Default", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        const DWORD isolationError = desktop ? 0 : ::GetLastError();
        ::SetProcessWindowStation(original);
        const auto close = qScopeGuard([&] {
            if (desktop)
                ::CloseDesktop(desktop);
            if (station)
                ::CloseWindowStation(station);
        });
        if (!desktop)
            qWarning() << "Private clipboard unavailable; native tests will be skipped. Windows error:"
                       << isolationError;
        QProcess child;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"WINSHUN_TEST_CLIP_IMAGE_STATION"_s, desktop ? name : u"unavailable"_s);
        environment.insert(u"WINSHUN_TEST_CLIP_IMAGE_ERROR"_s, QString::number(isolationError));
        child.setProcessEnvironment(environment);
        child.setProcessChannelMode(QProcess::ForwardedChannels);
        const std::wstring desktopName = (name + u"\\Default"_s).toStdWString();
        if (desktop) {
            child.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments* arguments) {
                arguments->startupInfo->lpDesktop = const_cast<wchar_t*>(desktopName.c_str());
            });
        }
        child.start(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
        if (!child.waitForStarted(5000) || !child.waitForFinished(60000)) {
            qCritical() << child.errorString();
            return 1;
        }
        if (child.exitStatus() != QProcess::NormalExit) {
            qCritical("The test process on the private desktop ended abnormally (code %#x)",
                static_cast<unsigned>(child.exitCode()));
            return 1;
        }
        return child.exitCode();
    }

    wchar_t actualStation[256] {};
    DWORD length = 0;
    USEROBJECTFLAGS stationFlags {};
    const bool isolated = ::GetUserObjectInformationW(
                              ::GetProcessWindowStation(), UOI_NAME, actualStation, sizeof actualStation, &length)
        && requestedStation.compare(QString::fromWCharArray(actualStation), Qt::CaseInsensitive) == 0
        && requestedStation.compare(u"WinSta0"_s, Qt::CaseInsensitive) != 0
        && ::GetUserObjectInformationW(
            ::GetProcessWindowStation(), UOI_FLAGS, &stationFlags, sizeof stationFlags, &length)
        && !(stationFlags.dwFlags & WSF_VISIBLE);
    QGuiApplication app(argc, argv);
    // Match the application's Unicode-path font loading, not the offscreen
    // platform's default Latin-only font database.
    QFile font(QStringLiteral(WINSHUN_QML_DIR "/../../../resources/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"));
    if (font.open(QIODevice::ReadOnly)) {
        const int id = QFontDatabase::addApplicationFontFromData(font.readAll());
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        if (!families.isEmpty())
            QGuiApplication::setFont(QFont(families.front()));
    }
    QGuiApplication::styleHints()->setColorScheme(
        qEnvironmentVariable("WINSHUN_CLIP_IMAGE_THEME") == u"dark" ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    const QString pluginRoot = qEnvironmentVariable("WINSHUN_CLIP_IMAGE_PLUGIN_ROOT");
    if (!pluginRoot.isEmpty())
        QCoreApplication::setLibraryPaths({pluginRoot});
    ClipImageTest test(isolated);
    return QTest::qExec(&test, argc, argv);
}

#include "tst_clipimage.moc"
