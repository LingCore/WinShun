#include "ThumbnailProvider.h"

#include "FileIconProvider.h"
#include "PooledImageResponse.h"
#include "ThumbnailHost.h"

#include <QCache>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QRunnable>
#include <QThread>
#include <QThreadPool>

#include <windows.h>
#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

struct InFlight {
    QList<PooledImageResponse::Handle> waiters;
};

// What is kept between requests. Never destroyed: at exit a thread may still
// be inside a shell handler, and nothing should wait for it.
struct Store {
    QMutex mutex;
    // 48 MB: about 5000 thumbnails at 150 % (48 px, 9 KB each), 3000 at 200 %.
    QCache<QString, QImage> images {48 * 1024 * 1024};
    QCache<QString, bool> misses {20000}; // no thumbnail (or not to be made)
    QHash<QString, std::shared_ptr<InFlight>> inFlight; // deduplicates concurrent thumbnail builds
    QThreadPool pool;
    std::atomic<int> order {0}; // the newest request runs first
};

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
        // Few: the cache answers at once; making one reads the file and
        // decodes it. Below normal, so a screenful being made never makes
        // the window stutter.
        made->pool.setMaxThreadCount(4);
        made->pool.setThreadPriority(QThread::LowPriority);
        made->pool.setExpiryTimeout(15'000);
        return made;
    }();
    return *s;
}

QString encode(const QString& s)
{
    return QString::fromLatin1(s.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString decode(QStringView s)
{
    return QString::fromUtf8(QByteArray::fromBase64(s.toLatin1(), QByteArray::Base64UrlEncoding));
}

constexpr std::array<std::u16string_view, 14> kVideoTypes {{
    u"3gp", u"avi", u"flv", u"m2ts", u"m4v", u"mkv", u"mov", u"mp4",
    u"mpeg", u"mpg", u"mts", u"ts", u"webm", u"wmv",
}};

constexpr std::array<std::u16string_view, 26> kBuiltInThumbTypes {{
    u"arw", u"avif", u"bmp", u"cr2", u"cr3", u"dib", u"dng", u"gif",
    u"heic", u"heif", u"jfif", u"jpe", u"jpeg", u"jpg", u"jxl", u"jxr",
    u"nef", u"orf", u"pdf", u"png", u"psd", u"raf", u"rw2", u"tif",
    u"tiff", u"wdp",
}};
// Note: webp checked alongside kBuiltInThumbTypes below.

bool isBuiltInImageOrDoc(std::u16string_view lower)
{
    return lower == u"webp" || std::binary_search(kBuiltInThumbTypes.begin(), kBuiltInThumbTypes.end(), lower);
}

bool isVideo(std::u16string_view lower)
{
    return std::binary_search(kVideoTypes.begin(), kVideoTypes.end(), lower);
}

// Pictures larger than this are only taken from the cache: making a
// thumbnail of a 2 GB TIFF reads all of it. Videos are read in part.
constexpr qint64 kLargestMade = 512LL * 1024 * 1024;

// On a pool thread.
QImage makeThumbnail(const QString& path, int px, const std::function<bool()>& cancelled, bool* known)
{
    *known = true; // what is found out here holds until the file is written again
    // A network drive, before anything touches the file: as slow as a server
    // that went away (UNC paths have no address at all).
    if (path.size() >= 2 && path[1] == u':') {
        const wchar_t root[] = {static_cast<wchar_t>(path[0].unicode()), L':', L'\\', 0};
        if (::GetDriveTypeW(root) == DRIVE_REMOTE)
            return {};
    }
    const std::wstring native = path.toStdWString();
    WIN32_FILE_ATTRIBUTE_DATA data {};
    if (!::GetFileAttributesExW(native.c_str(), GetFileExInfoStandard, &data))
        return {};
    // A cloud file not on this PC (OneDrive's "online only"): a thumbnail
    // would download it.
    constexpr DWORD kNotHere = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if (data.dwFileAttributes & (kNotHere | FILE_ATTRIBUTE_DIRECTORY))
        return {};
    QImage image = FileIconProvider::thumbnail(path, px, true);
    // The compact list may have cached a 32px preview. It is not a usable
    // large preview: ask the handler for the new size instead of enlarging it.
    if (!image.isNull() && std::max(image.width(), image.height()) >= px)
        return toGpuFriendly(std::move(image));
    if (cancelled()) { // scrolled away meanwhile: not known yet
        *known = false;
        return {};
    }
    const qint64 bytes = (static_cast<qint64>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    if (bytes > kLargestMade) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (!isVideo(std::u16string_view(reinterpret_cast<const char16_t*>(suffix.constData()), suffix.size())))
            return toGpuFriendly(std::move(image));
    }
    // Made by its type's handler, in the thumbnail host: one that crashes
    // takes that process down, not this one (GitHub #551).
    thumbnailhost::Result made = thumbnailhost::make(path, px, cancelled);
    if (made.outcome == thumbnailhost::Outcome::Failed)
        *known = false; // asked again when shown again
    return toGpuFriendly(made.image.isNull() ? std::move(image) : std::move(made.image));
}

} // namespace

ThumbnailProvider::ThumbnailProvider() = default;

namespace {

// A type outside the list below, shown by its thumbnail when a program here
// makes one (thumbnailhost::typeHasHandler: CorelDRAW's for .cdr, a slicer's
// for .stl and .3mf, a CAD program's, PowerToys' for .svg). Not the kinds
// whose icon says more in a row than a small white page does (Word, Excel and
// PowerPoint files have handlers too: text, documents), nor music (a cover is
// no file's picture), nor what stands for something else (a shortcut's
// handler gives its target's, a library's its folders'). Asked once per
// extension: a program installed since is seen after a restart.
bool handlerType(const QString& suffix)
{
    static const QStringList kNever {u"lnk"_s, u"url"_s, u"theme"_s, u"themepack"_s, u"library-ms"_s, u"search-ms"_s};
    if (kNever.contains(suffix))
        return false;
    static QMutex mutex;
    static QHash<QString, bool> known;
    {
        QMutexLocker lock(&mutex);
        if (const auto it = known.constFind(suffix); it != known.cend())
            return *it;
    }
    const std::wstring extension = L'.' + suffix.toStdWString();
    PERCEIVED kind = PERCEIVED_TYPE_UNSPECIFIED;
    PERCEIVEDFLAG flags = PERCEIVEDFLAG_UNDEFINED;
    if (FAILED(::AssocGetPerceivedType(extension.c_str(), &kind, &flags, nullptr)))
        kind = PERCEIVED_TYPE_UNSPECIFIED;
    const bool pictured = kind == PERCEIVED_TYPE_IMAGE || kind == PERCEIVED_TYPE_VIDEO || kind == PERCEIVED_TYPE_UNSPECIFIED
        || kind == PERCEIVED_TYPE_CUSTOM || kind == PERCEIVED_TYPE_UNKNOWN;
    const bool has = pictured && thumbnailhost::typeHasHandler(u"x."_s + suffix);
    QMutexLocker lock(&mutex);
    known.insert(suffix, has);
    return has;
}

} // namespace

bool ThumbnailProvider::hasThumbnailType(const QString& path)
{
    constexpr qsizetype kLongestSuffix = 12; // "afdesign", "sldprt": a longer last part is no type with thumbnails
    const qsizetype dot = path.lastIndexOf(u'.');
    const qsizetype len = path.size() - dot - 1;
    if (dot < 0 || len <= 0 || len > kLongestSuffix || path.indexOf(u'\\', dot) >= 0)
        return false;
    // Zero-allocation ASCII lowercase check for the common built-in image/video/PDF extensions.
    char16_t buf[kLongestSuffix];
    bool ascii = true;
    const QChar* raw = path.constData() + dot + 1;
    for (qsizetype i = 0; i < len; ++i) {
        const char16_t ch = raw[i].unicode();
        if (ch >= u'A' && ch <= u'Z') {
            buf[i] = static_cast<char16_t>(ch + (u'a' - u'A'));
        } else if ((ch >= u'a' && ch <= u'z') || (ch >= u'0' && ch <= u'9') || ch == u'-' || ch == u'_') {
            buf[i] = ch;
        } else {
            ascii = false;
            break;
        }
    }
    if (ascii) {
        const std::u16string_view lower(buf, static_cast<std::size_t>(len));
        if (isBuiltInImageOrDoc(lower) || isVideo(lower))
            return true;
        return handlerType(QString(reinterpret_cast<const QChar*>(buf), len));
    }
    const QString suffix = path.mid(dot + 1).toLower();
    // A name's last part with a space or the like is no extension ("v1.2 final").
    if (!std::ranges::all_of(suffix, [](QChar c) { return c.isLetterOrNumber() || c == u'-' || c == u'_'; }))
        return false;
    return handlerType(suffix);
}

qint64 ThumbnailProvider::cachedBytes()
{
    Store& s = store();
    QMutexLocker lock(&s.mutex);
    return s.images.totalCost();
}

QString ThumbnailProvider::url(const QString& path, std::uint32_t modified)
{
    if (path.startsWith(u"\\\\") || !hasThumbnailType(path))
        return {};
    return u"image://thumbnail/"_s + QString::number(modified) + u'/' + encode(path);
}

// "<modified>/<path>"
QQuickImageResponse* ThumbnailProvider::requestImageResponse(const QString& id, const QSize& requestedSize)
{
    auto* response = new PooledImageResponse;
    const qsizetype slash = id.indexOf(u'/');
    const QString path = slash > 0 ? decode(QStringView(id).mid(slash + 1)) : QString();
    if (path.isEmpty()) {
        response->finish({});
        return response;
    }
    const int asked = std::max(requestedSize.width(), requestedSize.height());
    const int px = asked > 0 ? std::clamp(asked, 16, 1024) : 64;
    const QString key = id + u'@' + QString::number(px);

    Store& s = store();
    std::shared_ptr<InFlight> flight;
    {
        QMutexLocker lock(&s.mutex);
        if (const QImage* kept = s.images.object(key)) {
            response->finish(*kept); // Qt picks this up although it came before it listened
            return response;
        }
        if (s.misses.contains(key)) {
            response->finish({});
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
    s.pool.start(QRunnable::create([flight, path, px, key] {
                     Store& s = store();
                     const auto allCancelledLocked = [&flight] {
                         return std::ranges::all_of(flight->waiters,
                             [](const PooledImageResponse::Handle& h) { return h.cancelled(); });
                     };
                     bool bailedOnCancel = false;
                     const auto allCancelled = [&s, &allCancelledLocked, &bailedOnCancel] {
                         QMutexLocker lock(&s.mutex);
                         const bool done = allCancelledLocked();
                         if (done)
                             bailedOnCancel = true;
                         return done;
                     };
                     {
                         QMutexLocker lock(&s.mutex);
                         if (allCancelledLocked()) {
                             s.inFlight.remove(key);
                             auto waiters = std::move(flight->waiters);
                             lock.unlock();
                             for (auto& h : waiters)
                                 h.finish({});
                             return;
                         }
                     }
                     bool known = false;
                     QImage image;
                     QList<PooledImageResponse::Handle> waiters;
                     for (int attempt = 0; attempt < 2; ++attempt) {
                         known = false;
                         bailedOnCancel = false;
                         image = makeThumbnail(path, px, allCancelled, &known);
                         QMutexLocker lock(&s.mutex);
                         // A new waiter could arrive just as makeThumbnail bailed out on cancellation;
                         // retry once for the live waiter rather than delivering an empty image.
                         if (!known && image.isNull() && bailedOnCancel && attempt == 0 && !allCancelledLocked())
                             continue;
                         if (known) {
                             if (image.isNull())
                                 s.misses.insert(key, new bool(true));
                             else
                                 s.images.insert(key, new QImage(image), std::max<qsizetype>(1, image.sizeInBytes()));
                         }
                         s.inFlight.remove(key);
                         waiters = std::move(flight->waiters);
                         break;
                     }
                     for (auto& h : waiters)
                         h.finish(image);
                 }),
        s.order.fetch_add(1, std::memory_order_relaxed));
    return response;
}

void ThumbnailProvider::trimCache(qint64 maxBytes)
{
    Store& s = store();
    QMutexLocker lock(&s.mutex);
    const qsizetype limit = s.images.maxCost();
    const qsizetype keep = static_cast<qsizetype>(std::clamp<qint64>(maxBytes, 0, limit));
    if (s.images.totalCost() > keep) {
        s.images.setMaxCost(keep);
        s.images.setMaxCost(limit);
    }
    if (maxBytes <= 0)
        s.misses.clear();
}

} // namespace ws
