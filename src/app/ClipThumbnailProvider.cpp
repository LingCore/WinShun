#include "ClipThumbnailProvider.h"

#include "PictureFile.h"
#include "PooledImageResponse.h"

#include <QCache>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QImageReader>
#include <QList>
#include <QMutex>
#include <QPainter>
#include <QRunnable>
#include <QThread>
#include <QThreadPool>
#include <QUrl>

#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

struct InFlight {
    QList<PooledImageResponse::Handle> waiters;
};

// What is kept between requests. Never destroyed: at exit a thread may still
// be decoding, and nothing should wait for it.
struct Store {
    QMutex mutex;
    // 32 MB: about 480 pictures at 150 % (162 x 102 px, 66 KB each), 130
    // large ones (312 x 195). Rows scrolled back to come from here.
    QCache<QString, QImage> images {32 * 1024 * 1024};
    QHash<QString, std::shared_ptr<InFlight>> inFlight; // deduplicates concurrent decodes of the same key
    QThreadPool pool;
    std::atomic<int> order {0}; // the newest request runs first
};

// Normalize to a D3D11-native BGRA format on the worker thread so Qt's render
// thread uploads the texture directly without copying/premultiplying.
QImage toGpuFriendly(QImage image)
{
    if (image.isNull())
        return image;
    const QImage::Format fmt = image.format();
    if (fmt != QImage::Format_ARGB32_Premultiplied && fmt != QImage::Format_RGB32)
        image.convertTo(QImage::Format_ARGB32_Premultiplied);
    return image;
}

Store& store()
{
    static Store* s = [] {
        auto* made = new Store;
        // A screenful at once; below normal, so decoding never makes the
        // window stutter (as ThumbnailProvider).
        made->pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 2, 4));
        made->pool.setThreadPriority(QThread::LowPriority);
        made->pool.setExpiryTimeout(15'000);
        return made;
    }();
    return *s;
}

// The size Qt reads a file at for a sourceSize (QQuickImageProviderWithOptions::
// loadSize, without a fill mode): shrunk to fit within it, the aspect kept,
// never enlarged.
QSize fitted(QSize original, QSize requested)
{
    if (original.isEmpty() || (requested.width() <= 0 && requested.height() <= 0))
        return {};
    qreal ratio = 0;
    if (requested.width() > 0 && requested.width() < original.width())
        ratio = qreal(requested.width()) / original.width();
    if (requested.height() > 0 && requested.height() < original.height()) {
        const qreal height = qreal(requested.height()) / original.height();
        ratio = ratio == 0 ? height : std::min(ratio, height);
    }
    if (ratio <= 0)
        return {};
    return {qRound(original.width() * ratio), qRound(original.height() * ratio)};
}

// COM for Windows Imaging Component, once on each pool thread.
struct ComApartment {
    ComApartment()
        : hr(::CoInitializeEx(nullptr, COINIT_MULTITHREADED))
    {
    }
    ~ComApartment()
    {
        if (SUCCEEDED(hr))
            ::CoUninitialize();
    }
    HRESULT hr;
};

// On a pool thread. Qt's decoders first; what they cannot read (Win顺 ships
// only Qt's GIF and JPEG ones: WebP, TIFF, HEIC, AVIF, an icon ...) by
// Windows' own, as the preview beside the list shows it (GitHub #373).
QImage decode(const QString& path, QSize requested, QString* error)
{
    QImageReader reader(path);
    reader.setAutoTransform(true); // as the row's Image (autoTransform)
    if (const QSize size = fitted(reader.size(), requested); size.isValid())
        reader.setScaledSize(size);
    QImage image;
    if (reader.read(&image))
        return image;
    thread_local const ComApartment com;
    image = decodePictureFile(path, requested);
    if (image.isNull())
        *error = u"Error decoding: %1: %2"_s.arg(QUrl::fromLocalFile(path).toString(), reader.errorString());
    return image;
}

// A formula's look, black on white as a document has it, as letters of
// `ink` on nothing: how dark each pixel is, how much ink it takes. So the
// formula reads as the row's own words do, in either theme and on any
// highlight. What is see-through counts as the white under it.
QImage inked(const QImage& look, const QColor& ink)
{
    QImage paper = look;
    if (look.hasAlphaChannel()) {
        paper = QImage(look.size(), QImage::Format_RGB32);
        paper.fill(Qt::white);
        QPainter painter(&paper);
        painter.drawImage(0, 0, look);
    }
    const QImage gray = paper.convertToFormat(QImage::Format_Grayscale8);
    QImage out(look.size(), QImage::Format_ARGB32_Premultiplied);
    const QRgb color = ink.rgba();
    for (int y = 0; y < out.height(); ++y) {
        const uchar* in = gray.constScanLine(y);
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const int alpha = (qAlpha(color) * (255 - in[x]) + 127) / 255;
            line[x] = qPremultiply(qRgba(qRed(color), qGreen(color), qBlue(color), alpha));
        }
    }
    return out;
}

// "?ink=<#argb without the #>" after the address: the ink; invalid for none.
QColor inkOf(QStringView query)
{
    constexpr QStringView kInk = u"ink=";
    if (!query.startsWith(kInk))
        return {};
    return QColor::fromString(u'#' + query.mid(kInk.size()).toString());
}

} // namespace

ClipThumbnailProvider::ClipThumbnailProvider()
    : QQuickAsyncImageProvider()
{
}

qint64 ClipThumbnailProvider::cachedBytes()
{
    Store& s = store();
    QMutexLocker lock(&s.mutex);
    return s.images.totalCost();
}

QString ClipThumbnailProvider::url(const QString& path, qint64 stamp)
{
    // One address for a file however its path is written (C:\a or C:/a).
    const QByteArray bytes = QDir::fromNativeSeparators(path).toUtf8().toBase64(
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return u"image://clipthumb/"_s + QString::number(stamp) + u'/' + QString::fromLatin1(bytes);
}

// "<stamp>/<path>[?ink=<argb>]"
QQuickImageResponse* ClipThumbnailProvider::requestImageResponse(const QString& id, const QSize& requestedSize)
{
    auto* response = new PooledImageResponse;
    const qsizetype query = id.indexOf(u'?');
    const QStringView address = query < 0 ? QStringView(id) : QStringView(id).first(query);
    const QColor ink = query < 0 ? QColor() : inkOf(QStringView(id).sliced(query + 1));
    const qsizetype slash = address.indexOf(u'/');
    const QString path = slash > 0
        ? QString::fromUtf8(QByteArray::fromBase64(address.sliced(slash + 1).toLatin1(), QByteArray::Base64UrlEncoding))
        : QString();
    if (path.isEmpty()) {
        response->finish({}, u"No picture"_s);
        return response;
    }
    const QString key = id + u'@' + QString::number(requestedSize.width()) + u'x' + QString::number(requestedSize.height());
    Store& s = store();
    std::shared_ptr<InFlight> flight;
    {
        QMutexLocker lock(&s.mutex);
        if (const QImage* kept = s.images.object(key)) {
            response->finish(*kept); // Qt picks this up although it came before it listened
            return response;
        }
        if (const auto it = s.inFlight.find(key); it != s.inFlight.end()) {
            it.value()->waiters.append(response->handle());
            return response;
        }
        flight = std::make_shared<InFlight>();
        flight->waiters.append(response->handle());
        s.inFlight.insert(key, flight);
    }
    s.pool.start(QRunnable::create([flight, path, requestedSize, key, ink] {
                     Store& s = store();
                     {
                         QMutexLocker lock(&s.mutex);
                         const bool allCancelled = std::ranges::all_of(flight->waiters,
                             [](const PooledImageResponse::Handle& h) { return h.cancelled(); });
                         if (allCancelled) {
                             s.inFlight.remove(key);
                             auto waiters = std::move(flight->waiters);
                             lock.unlock();
                             for (auto& h : waiters)
                                 h.finish({});
                             return;
                         }
                     }
                     QString error;
                     QImage image = decode(path, requestedSize, &error);
                     if (!image.isNull() && ink.isValid())
                         image = inked(image, ink);
                     image = toGpuFriendly(std::move(image));
                     QList<PooledImageResponse::Handle> waiters;
                     {
                         QMutexLocker lock(&s.mutex);
                         if (!image.isNull())
                             s.images.insert(key, new QImage(image), std::max<qsizetype>(1, image.sizeInBytes()));
                         s.inFlight.remove(key);
                         waiters = std::move(flight->waiters);
                     }
                     for (auto& h : waiters)
                         h.finish(image, error);
                 }),
        s.order.fetch_add(1, std::memory_order_relaxed));
    return response;
}

void ClipThumbnailProvider::trimCache(qint64 maxBytes)
{
    Store& s = store();
    QMutexLocker lock(&s.mutex);
    const qsizetype limit = s.images.maxCost();
    const qsizetype keep = static_cast<qsizetype>(std::clamp<qint64>(maxBytes, 0, limit));
    if (s.images.totalCost() > keep) {
        s.images.setMaxCost(keep);
        s.images.setMaxCost(limit);
    }
}

} // namespace ws
