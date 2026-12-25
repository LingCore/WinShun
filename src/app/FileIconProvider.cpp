#include "FileIconProvider.h"

#include "AppLogo.h"
#include "Favorites.h"
#include "Items.h"
#include "KeyChord.h"
#include "Manifest.h"
#include "Phosphor.h"
#include "PooledImageResponse.h"
#include "ShellPixels.h"
#include "SiteIconImage.h"
#include "SystemTheme.h"
#include "SystemCatalog.h"
#include "ThumbnailHost.h"
#include "ThumbnailProvider.h"
#include "WebShortcut.h"
#include "Win32Util.h"
#include "platform/Shell.h"
#include "platform/SiteIcons.h"

#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <windows.h>
// commctrl.h must precede commoncontrols.h (IImageList types).
#include <commctrl.h>
#include <commoncontrols.h>
#include <propkey.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>

using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace ws {

namespace {

// Types whose icon depends on the file itself, not just the extension.
bool hasOwnIcon(const QString& suffix)
{
    static const QStringList kTypes {
        u"exe"_s, u"lnk"_s, u"ico"_s, u"url"_s, u"msc"_s, u"cpl"_s, u"scr"_s, u"appref-ms"_s, u"cur"_s, u"ani"_s};
    return kTypes.contains(suffix, Qt::CaseInsensitive);
}

QString encode(const QString& s)
{
    return QString::fromLatin1(s.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString decode(QStringView s)
{
    return QString::fromUtf8(QByteArray::fromBase64(s.toLatin1(), QByteArray::Base64UrlEncoding));
}

struct ComApartment {
    ComApartment()
        : hr(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))
    {
    }
    ~ComApartment()
    {
        if (SUCCEEDED(hr))
            ::CoUninitialize();
    }
    HRESULT hr;
};

QImage fitTo(QImage image, int size)
{
    if (!image.isNull() && (image.width() != size || image.height() != size))
        image = image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

// Whether a picture has anything to see. One from Windows may have none: an
// icon file whose pictures are empty, an entry of its icon cache gone bad.
// Shown, the row has a hole where its icon is; so it counts as no picture,
// and what comes next is tried (make).
bool hasInk(const QImage& image)
{
    if (image.isNull())
        return false;
    if (!image.hasAlphaChannel())
        return true;
    const bool argb = image.format() == QImage::Format_ARGB32 || image.format() == QImage::Format_ARGB32_Premultiplied;
    const QImage pixels = argb ? image : image.convertToFormat(QImage::Format_ARGB32);
    constexpr int kFaintest = 16; // of 255: fainter than any icon's edge
    for (int y = 0; y < pixels.height(); ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
        if (std::any_of(line, line + pixels.width(), [](QRgb p) { return qAlpha(p) > kFaintest; }))
            return true;
    }
    return false;
}

// What Windows did not give while an icon was made, for the log when the
// icon ends up its type's (make): "apps folder: 0x80070002", "file: empty".
thread_local QStringList t_missed;

constexpr qsizetype kMostMissed = 8; // an icon has a few sources; callers outside make() never read them

void missed(const char* where, HRESULT hr)
{
    if (t_missed.size() >= kMostMissed)
        t_missed.clear();
    t_missed.append(QString::asprintf("%s: 0x%08lX", where, static_cast<unsigned long>(hr)));
}

void missedEmpty(const char* where)
{
    if (t_missed.size() >= kMostMissed)
        t_missed.clear();
    t_missed.append(QLatin1StringView(where) + u": empty"_s);
}

int imageListSize(int which)
{
    ComPtr<IImageList> list;
    int width = 0;
    int height = 0;
    if (const HRESULT hr = ::SHGetImageList(which, IID_PPV_ARGS(&list)); FAILED(hr)) {
        missed("icon lists", hr);
        return 0;
    }
    if (const HRESULT hr = list->GetIconSize(&width, &height); FAILED(hr)) {
        missed("icon list size", hr);
        return 0;
    }
    return width;
}

QImage imageListIcon(int which, int index)
{
    ComPtr<IImageList> list;
    HICON icon = nullptr;
    if (const HRESULT hr = ::SHGetImageList(which, IID_PPV_ARGS(&list)); FAILED(hr)) {
        missed("icon lists", hr);
        return {};
    }
    if (const HRESULT hr = list->GetIcon(index, ILD_TRANSPARENT, &icon); FAILED(hr) || !icon) {
        missed("icon list", FAILED(hr) ? hr : E_POINTER);
        return {};
    }
    QImage image = QImage::fromHICON(icon);
    ::DestroyIcon(icon);
    if (!hasInk(image)) {
        missedEmpty("icon list");
        return {};
    }
    return image;
}

// A file type without a 256 px picture comes out of the jumbo list as its
// 32 or 48 px one, unscaled, in the corner of an empty 256 px square.
bool onlyInCorner(const QImage& image, int corner)
{
    const QImage argb = image.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < argb.height(); ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(argb.constScanLine(y));
        for (int x = y < corner ? corner : 0; x < argb.width(); ++x) {
            if (qAlpha(line[x]) != 0)
                return false;
        }
    }
    return true;
}

// The first icon this process asks Windows for is asked for alone. A new list
// asks for its icons together, on a few threads; while Windows sets up its
// icon cache for the first of them it answers the others "not yet" or, worse,
// "here" with the blank page every file without an icon gets (on Windows 10,
// with nothing in it), and that was kept as the program's icon for the rest
// of the run: started again, the same search lost the same icon (a 0.69.0
// report: 网易云音乐's row; tst_commandicons, theFirstIconsAskedTogetherAreTheirOwn).
// The others wait for the first one, a second at most: it may be the lookup
// that never comes back. A shell item's icon and a type's from the icon
// lists alike (shellItemIcon, shellIcon).
std::atomic<bool> g_firstIconAsked {false}; // one for both kinds: not in the template, which is made once for each caller
std::timed_mutex* const g_firstIcon = new std::timed_mutex; // never destroyed: a lookup may outlast the exit

template <typename Ask> QImage firstAlone(Ask&& ask)
{
    std::atomic<bool>& ready = g_firstIconAsked;
    std::timed_mutex* const first = g_firstIcon;
    if (ready.load(std::memory_order_acquire))
        return ask();
    const bool mine = first->try_lock_for(std::chrono::seconds(1));
    if (!mine) // the first one is not coming back: no one else waits for it
        ready.store(true, std::memory_order_release);
    QImage image = ask();
    if (mine) {
        ready.store(true, std::memory_order_release);
        first->unlock();
    }
    return image;
}

// An icon from the system image lists, which hold one size each: the
// smallest list at least `size` big, so the picture is only ever scaled down.
// (Their sizes follow the system DPI: SHIL_SMALL is 16 px at 100 %, 24 at 150 %.)
QImage shellIconNow(const std::wstring& target, DWORD attributes, bool byAttributes, int size)
{
    SHFILEINFOW info {};
    UINT flags = SHGFI_SYSICONINDEX;
    if (byAttributes)
        flags |= SHGFI_USEFILEATTRIBUTES;
    if (!::SHGetFileInfoW(target.c_str(), attributes, &info, sizeof info, flags)) {
        missedEmpty("icon index");
        return {};
    }
    for (const int which : {SHIL_SMALL, SHIL_LARGE, SHIL_EXTRALARGE, SHIL_JUMBO}) {
        if (which != SHIL_JUMBO && imageListSize(which) < size)
            continue;
        QImage image = imageListIcon(which, info.iIcon);
        if (which == SHIL_JUMBO && (image.isNull() || onlyInCorner(image, 64)))
            image = imageListIcon(SHIL_EXTRALARGE, info.iIcon);
        return fitTo(image, size);
    }
    return {};
}

QImage shellIcon(const std::wstring& target, DWORD attributes, bool byAttributes, int size)
{
    return firstAlone([&] {
        QImage image = shellIconNow(target, attributes, byAttributes, size);
        // A kind of file always has an icon (`byAttributes`: no file is
        // looked at). None is Windows still setting its icon lists up for
        // another thread, as for the first icons after a start: asked again,
        // briefly. Taken as "none", 文档's .pdf showed as any file for the
        // rest of the run, about every other start on one PC (and said so:
        // "no picture for ext pdf at 32 px", with no reason given).
        constexpr DWORD kLongestMs = 400;
        for (DWORD pause = 2, waited = 0; byAttributes && image.isNull() && waited < kLongestMs;
             waited += pause, pause = std::min<DWORD>(pause * 2, 64)) {
            ::Sleep(pause);
            image = shellIconNow(target, attributes, byAttributes, size);
        }
        return image;
    });
}

// A 32-bit DIB from IShellItemImageFactory (fromShellPixels). `icon`: asked
// for as an icon, which comes with its transparency; one without any is an
// icon with nothing in it (every pixel masked out, scaled or not), not the
// opaque picture a thumbnail without alpha is. Null then.
QImage fromShellBitmap(HBITMAP bitmap, bool icon = false)
{
    BITMAP bm {};
    if (!::GetObjectW(bitmap, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0)
        return {};
    QImage image(bm.bmWidth, bm.bmHeight, QImage::Format_ARGB32);
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = bm.bmWidth;
    info.bmiHeader.biHeight = -bm.bmHeight; // top-down, like QImage
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    const HDC dc = ::GetDC(nullptr);
    const int lines = ::GetDIBits(dc, bitmap, 0, static_cast<UINT>(bm.bmHeight), image.bits(), &info, DIB_RGB_COLORS);
    ::ReleaseDC(nullptr, dc);
    if (lines != bm.bmHeight)
        return {};
    // Not one bit set: nothing was drawn into it. (No alpha but colours is a
    // thumbnail without transparency: fromShellPixels.)
    const auto* pixels = reinterpret_cast<const QRgb*>(image.constBits());
    if (std::all_of(pixels, pixels + static_cast<qsizetype>(bm.bmWidth) * bm.bmHeight,
            [icon](QRgb p) { return icon ? qAlpha(p) == 0 : p == 0; }))
        return {};
    return fromShellPixels(std::move(image));
}

// A shell item's icon at exactly `size` pixels, which Windows draws from the
// icon's nearest size (an .exe usually has 16 to 256 px pictures). No
// overlays such as the shortcut arrow.
QImage shellItemIconNow(const std::wstring& parsingName, int size, const char* where);

// Alone when it is the first icon asked for (firstAlone).
QImage shellItemIcon(const std::wstring& parsingName, int size, const char* where = "item")
{
    return firstAlone([&] { return shellItemIconNow(parsingName, size, where); });
}

QImage shellItemIconNow(const std::wstring& parsingName, int size, const char* where)
{
    // "Not yet" (E_PENDING) is no answer: Windows gives it while it sets up
    // its icon cache for another thread, as for the first icons after a start
    // that a new list asks for together, and whenever it is still reading
    // the icon. Taken as "none", a program showed as any program (on Windows
    // 10 with no icon at all) for the rest of the run. Asked again until it
    // has one, within what a person would wait for a row's icon.
    const auto asked = [](auto&& ask) {
        constexpr DWORD kLongestMs = 3000;
        HRESULT hr = ask();
        for (DWORD pause = 2, waited = 0; hr == E_PENDING && waited < kLongestMs; waited += pause, pause = std::min<DWORD>(pause * 2, 64)) {
            ::Sleep(pause);
            hr = ask();
        }
        return hr;
    };
    ComPtr<IShellItemImageFactory> factory;
    if (const HRESULT hr = asked([&] { return ::SHCreateItemFromParsingName(parsingName.c_str(), nullptr, IID_PPV_ARGS(&factory)); });
        FAILED(hr)) {
        missed(where, hr);
        return {};
    }
    HBITMAP bitmap = nullptr;
    if (const HRESULT hr = asked([&] { return factory->GetImage({size, size}, SIIGBF_ICONONLY, &bitmap); }); FAILED(hr) || !bitmap) {
        missed(where, FAILED(hr) ? hr : E_POINTER);
        return {};
    }
    QImage image = fromShellBitmap(bitmap, true);
    ::DeleteObject(bitmap);
    if (!hasInk(image)) {
        missedEmpty(where);
        return {};
    }
    return fitTo(image, size);
}

// A shortcut whose icon file is gone (a browser's web app whose profile
// moved, a program's taken away by hand): Windows draws it as the blank page
// of a file of no known type, in the Start menu too, and its row says nothing
// of what it starts (GitHub #597: "GitHub" over firefox.exe's path, taken
// for an open window). The icon of what it points to then; null for a
// shortcut drawn as anything else, and for one that points nowhere to be read.
QImage linkTargetIcon(const std::wstring& parsingName, int size)
{
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(::SHParseDisplayName(parsingName.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl)
        return {};
    const auto freed = qScopeGuard([pidl] { ::CoTaskMemFree(pidl); });
    SHFILEINFOW drawn {};
    SHSTOCKICONINFO blank {sizeof blank};
    if (!::SHGetFileInfoW(reinterpret_cast<LPCWSTR>(pidl), 0, &drawn, sizeof drawn, SHGFI_PIDL | SHGFI_SYSICONINDEX)
        || FAILED(::SHGetStockIconInfo(SIID_DOCNOASSOC, SHGSI_SYSICONINDEX, &blank)) || drawn.iIcon != blank.iSysImageIndex)
        return {};
    ComPtr<IShellItem2> item;
    wchar_t* text = nullptr;
    if (FAILED(::SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&item))) || FAILED(item->GetString(PKEY_Link_TargetParsingPath, &text)))
        return {};
    const QString target = QString::fromWCharArray(text);
    ::CoTaskMemFree(text);
    // A file on this PC: one on a server that went away is not waited for (iconUrl).
    if (!QDir::isAbsolutePath(target) || target.startsWith(u"\\\\") || target.toStdWString() == parsingName)
        return {};
    return shellItemIcon(target.toStdWString(), size, "shortcut's target");
}

// A file's thumbnail as Explorer shows it, at most `size` pixels on its
// longer side (never enlarged); null if the file has none. Windows' thumbnail
// cache first: no handler runs, nothing is read. Not there (or smaller), its
// type's handler makes it, unless `cachedOnly`: never in this process (GitHub
// #551) but in the thumbnail host, and only for a type that has one or that
// Windows makes thumbnails of (ThumbnailProvider::hasThumbnailType), or a
// folder (its thumbnail is made of its files').
QImage shellThumbnail(const std::wstring& path, int size, bool cachedOnly = false)
{
    QImage image;
    ComPtr<IShellItemImageFactory> factory;
    HBITMAP bitmap = nullptr;
    if (SUCCEEDED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory)))
        && SUCCEEDED(factory->GetImage({size, size}, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK | SIIGBF_INCACHEONLY, &bitmap))
        && bitmap) {
        image = fromShellBitmap(bitmap);
        ::DeleteObject(bitmap);
        if (image.width() > size || image.height() > size)
            image = image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    const QString file = QString::fromStdWString(path);
    // A folder's that came out black where it is clear is none (blackCorners).
    const auto usable = [&file](const QImage& picture) {
        return blackCorners(picture) && QFileInfo(file).isDir() ? QImage() : picture;
    };
    if (cachedOnly || (!image.isNull() && std::max(image.width(), image.height()) >= size))
        return usable(image);
    if (!ThumbnailProvider::hasThumbnailType(file) && !thumbnailhost::typeHasHandler(file) && !QFileInfo(file).isDir())
        return image;
    const QImage made = thumbnailhost::make(file, size).image;
    return usable(made.isNull() ? image : made);
}

// A place's icon (see placeIconUrl): "<module>,<index>", where a negative
// index is a resource id, else a file or shell path ("shell:startup").
QImage placeIcon(const QString& icon, int size)
{
    static const QRegularExpression inModule(u"^(.+),\\s*(-?\\d+)$"_s);
    const QRegularExpressionMatch m = inModule.match(icon);
    if (m.hasMatch()) {
        const std::wstring module
            = win32::expandEnvironment(QDir::toNativeSeparators(m.captured(1).trimmed()).toStdWString());
        HICON handle = nullptr;
        if (::SHDefExtractIconW(module.c_str(), m.captured(2).toInt(), 0, &handle, nullptr, static_cast<UINT>(size)) == S_OK
            && handle) {
            QImage image = QImage::fromHICON(handle);
            ::DestroyIcon(handle);
            if (hasInk(image))
                return fitTo(image, size);
        }
        missedEmpty("module");
        return {};
    }
    return shellItemIcon(win32::expandEnvironment(QDir::toNativeSeparators(icon).toStdWString()), size);
}

// The program that opens links of a scheme ("https": the default browser,
// as the user chose it), else an Internet shortcut's icon.
QImage schemeIcon(const QString& scheme, int size)
{
    wchar_t program[MAX_PATH] {};
    DWORD length = MAX_PATH;
    if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, reinterpret_cast<const wchar_t*>(scheme.utf16()),
            L"open", program, &length)
        == S_OK) {
        // A packaged browser's program may be unreadable: then the shortcut's.
        if (QImage image = shellItemIcon(program, size); !image.isNull())
            return image;
    }
    return shellIcon(L"file.url", FILE_ATTRIBUTE_NORMAL, true, size);
}

// A packaged app's logo file for this size and theme (see AppLogo.h). Logos
// made to sit on a plate get it: a rounded square in the app's colour.
QImage packagedAppLogo(const QString& appId, int size, bool dark)
{
    const std::optional<AppLogo> logo = findAppLogo(appId, size, dark);
    if (!logo)
        return {};
    QImage image(logo->path);
    if (!hasInk(image)) {
        missedEmpty("logo");
        return {};
    }
    image = fitTo(image.convertToFormat(QImage::Format_ARGB32_Premultiplied), size);
    const QColor plate = QColor::fromString(logo->background);
    if (!logo->plated || !plate.isValid() || plate.alpha() == 0)
        return image;
    QImage plated(size, size, QImage::Format_ARGB32_Premultiplied);
    plated.fill(Qt::transparent);
    QPainter painter(&plated);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(plate);
    painter.drawRoundedRect(QRectF(0, 0, size, size), size / 8.0, size / 8.0);
    painter.drawImage((size - image.width()) / 2, (size - image.height()) / 2, image);
    painter.end();
    return plated;
}

// ---- plugin icons (the plugin design, §4.5) ------------------------------------

QMutex g_pluginMutex;
QHash<QString, QString> g_pluginFolders; // plugin id -> its folder (native)
QHash<QString, QByteArray> g_pluginData; // sha1 -> the bytes of a data: icon
constexpr qsizetype kPluginDataKept = 64;

std::atomic<FileIconProvider::LoadHook> g_loadHook {nullptr};

// "U+E8E5" (or "E8E5"), a Segoe Fluent / MDL2 code point, drawn with Phosphor
// where mapped (phosphor::resolve), else with the system icon font; in the
// subtext colour of the theme, about three quarters of the box, as Glyph.qml
// shows them.
QImage glyphIcon(const QString& code, int px, bool dark)
{
    bool ok = false;
    const QString hex = code.startsWith(u"U+", Qt::CaseInsensitive) ? code.mid(2) : code;
    const uint point = hex.toUInt(&ok, 16);
    if (!ok || point == 0 || point > 0x10FFFF)
        return {};
    const QString text = QString::fromUcs4(reinterpret_cast<const char32_t*>(&point), 1);
    const std::optional<phosphor::Icon> icon = phosphor::resolve(text);
    QFont font(icon ? icon->family : SystemTheme::iconFontName());
    font.setPixelSize(std::max(8, int(px * 3 / 4 * (icon ? phosphor::kScale : 1.0))));
    // Never a character from another font: where an older icon font lacks
    // one, nothing, and the caller's fallback icon instead.
    font.setStyleStrategy(QFont::NoFontMerging);
    if (!icon && !QFontMetrics(font).inFontUcs4(point))
        return {};
    QImage image(px, px, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setFont(font);
    painter.setPen(dark ? QColor(0xA7, 0xA7, 0xA7) : QColor(0x66, 0x66, 0x66));
    painter.drawText(QRect(0, 0, px, px), Qt::AlignCenter, icon ? icon->text : text);
    painter.end();
    return image;
}

// "ph:name" / "ph-fill:name": any icon in the bundled Phosphor fonts, the
// same on every Windows. An unknown name draws the puzzle, never the spec as
// text: Phosphor and Segoe share the private use area.
QImage phosphorImage(const QString& spec, int px, bool dark)
{
    const std::optional<phosphor::Icon> icon = phosphor::resolve(spec);
    if (!icon)
        return glyphIcon(u"U+EA86"_s, px, dark); // Puzzle
    QFont font(icon->family);
    font.setPixelSize(std::max(8, int(px * 3 / 4 * phosphor::kScale)));
    font.setStyleStrategy(QFont::NoFontMerging);
    QImage image(px, px, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setFont(font);
    painter.setPen(dark ? QColor(0xA7, 0xA7, 0xA7) : QColor(0x66, 0x66, 0x66));
    painter.drawText(QRect(0, 0, px, px), Qt::AlignCenter, icon->text);
    painter.end();
    return image;
}

// "#ff8800" (or any name QColor reads) as a rounded square with the
// neutral 1 px edge every box has (Theme.windowEdge), a little inset so it
// weighs like an app's icon.
QImage colorIcon(const QString& text, int px, bool dark)
{
    const QColor color = QColor::fromString(text);
    if (!color.isValid())
        return {};
    QImage image(px, px, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal border = std::max(1, px / 32); // one logical pixel
    const qreal inset = px / 8.0;
    const QRectF box(inset + border / 2, inset + border / 2, px - 2 * inset - border, px - 2 * inset - border);
    painter.setPen(QPen(dark ? QColor(0x6A, 0x6A, 0x6A) : QColor(0xB4, 0xB4, 0xB4), border));
    painter.setBrush(color);
    painter.drawRoundedRect(box, px / 6.0, px / 6.0);
    painter.end();
    return image;
}

bool localIconPath(const QString& path)
{
    const QString native = QDir::toNativeSeparators(path);
    if (native.startsWith(u"\\\\"))
        return false;
    if (native.size() >= 2 && native[1] == u':') {
        const wchar_t root[] {static_cast<wchar_t>(native[0].unicode()), L':', L'\\', L'\0'};
        const UINT type = ::GetDriveTypeW(root);
        return type != DRIVE_REMOTE && type != DRIVE_NO_ROOT_DIR;
    }
    return true;
}

// A folder's custom icon from desktop.ini (GitHub #780): canonical
// "<localPath>,<index>", where index >= 0 is a 0-based icon index and
// index < 0 is a negative resource id (-184 -> MAKEINTRESOURCEW(184)).
// Uses SHDefExtractIconW (maps PE modules strictly as data / image resource
// and closes the file before returning, never executing DllMain or locking
// user-built DLLs), and rejects remote or cloud placeholder files.
QImage folderIcon(const QString& spec, int size)
{
    const qsizetype comma = spec.lastIndexOf(u',');
    if (comma <= 0 || comma + 1 >= spec.size())
        return {};
    bool ok = false;
    const int index = spec.mid(comma + 1).trimmed().toInt(&ok);
    if (!ok)
        return {};
    const QString rawPath = spec.left(comma).trimmed();
    if (rawPath.isEmpty() || !localIconPath(rawPath))
        return {};
    const std::wstring module = QDir::toNativeSeparators(rawPath).toStdWString();
    constexpr DWORD kCloudPlaceholderAttrs
        = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN;
    const DWORD attrs = ::GetFileAttributesW(module.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & kCloudPlaceholderAttrs))
        return {};
    HICON handle = nullptr;
    const HRESULT hr = ::SHDefExtractIconW(module.c_str(), index, 0, &handle, nullptr, static_cast<UINT>(size));
    if (hr == S_OK && handle) {
        QImage image = QImage::fromHICON(handle);
        ::DestroyIcon(handle);
        if (hasInk(image))
            return fitTo(image, size);
    } else if (handle) {
        ::DestroyIcon(handle);
    }
    missedEmpty("folder icon");
    return {};
}

// Resolve names the shell can launch without doing any work on the GUI
// thread. Network locations keep the command glyph instead of holding up
// every other icon when their server is asleep.
QString commandProgram(const QString& program, const QString& directory)
{
    if (!localIconPath(program))
        return {};
    if (QDir::isAbsolutePath(program))
        return program;
    const QString base = directory.isEmpty() ? QDir::currentPath()
        : QString::fromStdWString(win32::expandEnvironment(directory.toStdWString()));
    if (program.contains(u'\\') || program.contains(u'/'))
        return localIconPath(base) ? QDir(base).absoluteFilePath(program) : QString();

    QStringList paths {base, QCoreApplication::applicationDirPath(),
        QString::fromStdWString(win32::expandEnvironment(L"%SystemRoot%\\System32")),
        QString::fromStdWString(win32::expandEnvironment(L"%SystemRoot%"))};
    paths.append(qEnvironmentVariable("PATH").split(u';', Qt::SkipEmptyParts));
    paths.removeIf([](const QString& path) { return !localIconPath(path); });
    if (const QString found = QStandardPaths::findExecutable(program, paths); !found.isEmpty())
        return found;

    const QString name = program.endsWith(u".exe", Qt::CaseInsensitive) ? program : program + u".exe"_s;
    const std::wstring key = (u"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\"_s + name).toStdWString();
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t registered[32768] {};
        DWORD bytes = sizeof registered;
        if (::RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr,
                registered, &bytes) == ERROR_SUCCESS) {
            const QString path = QString::fromWCharArray(registered).trimmed();
            const QString unquoted = path.startsWith(u'"') && path.endsWith(u'"') ? path.mid(1, path.size() - 2) : path;
            if (localIconPath(unquoted))
                return unquoted;
        }
    }
    return {};
}

QImage commandImage(const QStringList& parts, int px)
{
    const bool dark = parts.value(3) == u"dark";
    const QByteArray png = favoriteIconPng(decode(parts.value(2)));
    if (!png.isEmpty()) {
        if (const QImage custom = siteicon::decode(png); !custom.isNull())
            return siteicon::drawn(custom, px, dark);
    }
    const QString command = decode(parts.value(0));
    if (keychord::isCommand(command)) // a shortcut to press (Favorite::pressesKeys): the keyboard
        return glyphIcon(u"U+E765"_s, px, dark);
    const QString line = QString::fromStdWString(win32::expandEnvironment(command.toStdWString())).trimmed();
    if (!localIconPath(line.startsWith(u'"') ? line.mid(1) : line))
        return glyphIcon(u"U+E756"_s, px, dark);
    const auto [program, arguments] = splitCommand(line);
    if (!program.isEmpty()) {
        const QString scheme = QUrl(program).scheme();
        if (scheme.size() > 1) {
            if (scheme == u"shell") {
                if (QImage image = shellItemIcon(program.toStdWString(), px); !image.isNull())
                    return image;
            } else if (QImage image = schemeIcon(scheme, px); !image.isNull()) {
                return image;
            }
        } else if (const QString path = commandProgram(program, decode(parts.value(1))); !path.isEmpty()) {
            if (QImage image = FileIconProvider::fileIcon(path, px); !image.isNull())
                return image;
        }
    }
    return glyphIcon(u"U+E756"_s, px, dark);
}

} // namespace

std::mutex FileIconProvider::g_cachesMutex;
std::vector<std::weak_ptr<FileIconProvider::Cache>> FileIconProvider::g_caches;

QString FileIconProvider::pluginIconUrl(const QString& pluginId, const QString& icon, bool dark)
{
    const QString theme = dark ? u"/dark"_s : u"/light"_s;
    const plugin::IconSpec spec = plugin::parseIcon(icon);
    switch (spec.kind) {
    case plugin::IconSpec::Kind::File:
        return iconUrl(spec.value, false);
    case plugin::IconSpec::Kind::Ext:
        return u"image://fileicon/ext/"_s + encode(spec.value.toLower());
    case plugin::IconSpec::Kind::App:
        return appIconUrl(spec.value, true, dark); // a packaged logo if it has one, else the program's icon
    case plugin::IconSpec::Kind::Glyph:
        return u"image://fileicon/glyph/"_s + encode(spec.value) + theme;
    case plugin::IconSpec::Kind::Phosphor:
        return u"image://fileicon/ph/"_s + encode(spec.value) + theme;
    case plugin::IconSpec::Kind::Color:
        return u"image://fileicon/color/"_s + encode(spec.value) + theme;
    case plugin::IconSpec::Kind::Data: {
        // "data:image/png;base64,…": decoded once, kept by its hash (a URL
        // holding the bytes themselves would be as long as the picture).
        const qsizetype comma = spec.value.indexOf(u',');
        if (comma < 0 || !spec.value.left(comma).endsWith(u";base64"_s, Qt::CaseInsensitive))
            break;
        const QByteArray bytes = QByteArray::fromBase64(spec.value.mid(comma + 1).toLatin1());
        if (bytes.isEmpty() || bytes.size() > 64 * 1024)
            break;
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
        QMutexLocker lock(&g_pluginMutex);
        if (g_pluginData.size() >= kPluginDataKept)
            g_pluginData.clear();
        g_pluginData.insert(hash, bytes);
        return u"image://fileicon/pdata/"_s + hash + theme;
    }
    case plugin::IconSpec::Kind::Site:
        return webIconUrl(spec.value, dark); // the browser's until the site's is here
    case plugin::IconSpec::Kind::PluginFile:
        return u"image://fileicon/plugin/"_s + encode(pluginId) + u'/' + encode(spec.value) + theme;
    case plugin::IconSpec::Kind::None:
        break;
    }
    return u"image://fileicon/glyph/"_s + encode(u"U+EA86"_s) + theme; // Puzzle
}

void FileIconProvider::setPluginFolders(QHash<QString, QString> folders)
{
    QMutexLocker lock(&g_pluginMutex);
    g_pluginFolders = std::move(folders);
}

void FileIconProvider::setLoadHook(LoadHook hook)
{
    g_loadHook.store(hook, std::memory_order_release);
}

// "plugin/<id>/<file>/<dark|light>", "glyph/<code>/<theme>", "ph/<spec>/<theme>",
// "color/<text>/<theme>", "pdata/<hash>".
QImage FileIconProvider::pluginImage(const QString& id, int px)
{
    const QStringList parts = id.split(u'/');
    const bool dark = parts.last() == u"dark";
    if (parts.value(0) == u"glyph" && parts.size() == 3)
        return glyphIcon(decode(parts[1]), px, dark);
    if (parts.value(0) == u"ph" && parts.size() == 3)
        return phosphorImage(decode(parts[1]), px, dark);
    if (parts.value(0) == u"color" && parts.size() == 3)
        return colorIcon(decode(parts[1]), px, dark);
    if (parts.value(0) == u"pdata" && (parts.size() == 2 || parts.size() == 3)) {
        QByteArray bytes;
        {
            QMutexLocker lock(&g_pluginMutex);
            bytes = g_pluginData.value(parts[1]);
        }
        const QImage image = QImage::fromData(bytes).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (image.isNull())
            return {};
        if (siteicon::fadesInto(image, dark))
            return siteicon::drawn(image, px, dark);
        return fitTo(image, px);
    }
    if (parts.value(0) != u"plugin" || parts.size() != 4)
        return {};
    QString folder;
    {
        QMutexLocker lock(&g_pluginMutex);
        folder = g_pluginFolders.value(decode(parts[1]));
    }
    const QString file = decode(parts[2]);
    if (folder.isEmpty() || !plugin::insideFolder(file))
        return {};
    const QString path = QDir(folder).filePath(QDir::fromNativeSeparators(file));
    QString chosen = path;
    bool hasVariant = false;
    if (dark) { // "icon.dark.png" beside "icon.png", when there is one
        const QFileInfo info(path);
        const QString variant = info.path() + u'/' + info.completeBaseName() + u".dark."_s + info.suffix();
        if (QFileInfo::exists(variant)) {
            chosen = variant;
            hasVariant = true;
        }
    }
    QImage image(chosen);
    if (image.isNull())
        return {};
    const QImage premul = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (!hasVariant && siteicon::fadesInto(premul, dark))
        return siteicon::drawn(premul, px, dark);
    return fitTo(premul, px);
}

FileIconProvider::FileIconProvider()
{
    std::lock_guard lock(g_cachesMutex);
    std::erase_if(g_caches, [](const auto& cache) { return cache.expired(); });
    g_caches.push_back(m_cache);
}

void FileIconProvider::trimCache(qint64 maxBytes)
{
    std::vector<std::shared_ptr<Cache>> live;
    {
        std::lock_guard lock(g_cachesMutex);
        std::erase_if(g_caches, [](const auto& cache) { return cache.expired(); });
        live.reserve(g_caches.size());
        for (const auto& weak : g_caches) {
            if (auto cache = weak.lock())
                live.push_back(std::move(cache));
        }
    }
    for (const auto& cache : live) {
        QMutexLocker lock(&cache->mutex);
        const qsizetype limit = cache->images.maxCost();
        const qsizetype keep = static_cast<qsizetype>(std::clamp<qint64>(maxBytes, 0, limit));
        if (cache->images.totalCost() > keep) {
            cache->images.setMaxCost(keep);
            cache->images.setMaxCost(limit);
        }
    }
}

QString FileIconProvider::iconUrl(const QString& path, bool isDir)
{
    if (isDir)
        return u"image://fileicon/folder"_s;
    const QString native = QDir::toNativeSeparators(path);
    const QString suffix = QFileInfo(native).suffix().toLower();
    // Not a network file's own icon: reading it from a server that went
    // away would take half a minute. Its type's then, as for every file.
    if (hasOwnIcon(suffix) && !native.startsWith(u"\\\\"))
        return u"image://fileicon/file/"_s + encode(native);
    return u"image://fileicon/ext/"_s + encode(suffix);
}

QString FileIconProvider::folderIconUrl(const QString& iconSpec)
{
    return iconSpec.isEmpty() ? u"image://fileicon/folder"_s : u"image://fileicon/folder/"_s + encode(iconSpec);
}

QString FileIconProvider::commandIconUrl(const QString& command, const QString& directory, const QString& icon, bool dark)
{
    if (icon.isEmpty() && isWebAddress(command)) // a web favorite: its site's own icon
        return webIconUrl(command, dark);
    return u"image://fileicon/command/"_s + encode(command) + u'/' + encode(directory) + u'/' + encode(icon)
        + (dark ? u"/dark"_s : u"/light"_s);
}

QImage FileIconProvider::fileIcon(const QString& path, int px)
{
    thread_local ComApartment com;
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    QImage image = shellItemIcon(native, px);
    return image.isNull() ? shellIcon(native, 0, false, px) : image;
}

QImage FileIconProvider::thumbnail(const QString& path, int px, bool cachedOnly)
{
    thread_local ComApartment com;
    return shellThumbnail(QDir::toNativeSeparators(path).toStdWString(), px, cachedOnly);
}

QImage FileIconProvider::largeImage(const QString& path, int px, bool cachedOnly)
{
    thread_local ComApartment com;
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    // Its thumbnail (its handler run in the thumbnail host), else its icon drawn that large.
    if (QImage thumbnail = shellThumbnail(native, px, cachedOnly); !thumbnail.isNull())
        return thumbnail;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(::SHCreateItemFromParsingName(native.c_str(), nullptr, IID_PPV_ARGS(&factory))))
        return {};
    HBITMAP bitmap = nullptr;
    if (FAILED(factory->GetImage({px, px}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bitmap)) || !bitmap)
        return {};
    QImage image = fromShellBitmap(bitmap);
    ::DeleteObject(bitmap);
    if (image.width() > px || image.height() > px)
        image = image.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

QString FileIconProvider::thumbnailUrl(const QString& path)
{
    return u"image://fileicon/thumb/"_s + encode(QDir::toNativeSeparators(path));
}

QString FileIconProvider::appIconUrl(const QString& appId, bool packaged, bool dark)
{
    const QString url = u"image://fileicon/app/"_s + encode(appId);
    if (!packaged)
        return url;
    return url + (dark ? u"/dark"_s : u"/light"_s); // its logo has a variant per theme
}

QString FileIconProvider::placeIconUrl(const QString& icon, bool dark)
{
    if (icon.startsWith(u"ph:") || icon.startsWith(u"ph-fill:"))
        return u"image://fileicon/ph/"_s + encode(icon) + (dark ? u"/dark"_s : u"/light"_s);
    return u"image://fileicon/place/"_s + encode(QDir::toNativeSeparators(icon));
}

QString FileIconProvider::webIconUrl(const QString& homeUrl, bool dark)
{
    // A picture its user chose (WebShortcut::iconRef), named after its content:
    // another picture is another address, never an old one cached.
    if (homeUrl.startsWith(u"custom:"))
        return u"image://fileicon/custom/"_s + encode(homeUrl.mid(7)) + (dark ? u"/dark"_s : u"/light"_s);
    if (const QString site = siteIconKey(homeUrl); !site.isEmpty()) {
        if (siteicons::has(site))
            return u"image://fileicon/site/"_s + encode(site) + (dark ? u"/dark"_s : u"/light"_s);
        siteicons::fetch({homeUrl}); // its rows get the new address once it is here
    }
    // One icon per scheme: every https page shows the browser's.
    QString scheme = QUrl(homeUrl, QUrl::TolerantMode).scheme();
    if (scheme.isEmpty())
        scheme = u"https"_s;
    return u"image://fileicon/web/"_s + encode(scheme);
}

namespace {

constexpr int kIconThreads = 3;
constexpr int kMostIconThreads = 12; // with those in place of lookups that do not come back
constexpr qint64 kStuckMs = 1000; // an icon takes milliseconds; a program's own, its file read, tens
constexpr int kLookAfterMs = 1500; // after a lookup began: is it back?
constexpr int kMostTold = 40; // lookups named in the log in one run

// Where icons are made. Never destroyed: at exit one may still be inside a
// shell call that does not come back, and nothing should wait for it.
QThreadPool& iconThreads()
{
    static QThreadPool* const pool = [] {
        auto* made = new QThreadPool;
        // A new list asks for its icons together. Most are by type and take
        // a millisecond; a program's own reads its file.
        made->setMaxThreadCount(kIconThreads);
        made->setExpiryTimeout(15'000);
        return made;
    }();
    return *pool;
}

// An icon's address as a person reads it: `app "Microsoft.WindowsCalculator…"`,
// `file "C:\…\x.exe"`, "color #ff8800" (its parts are Base64 in the address).
QString described(const QString& id)
{
    const QStringList parts = id.split(u'/');
    const QString kind = parts.value(0);
    if (parts.size() < 2 || kind == u"pdata")
        return id;
    if (kind == u"color" || kind == u"glyph" || kind == u"ph")
        return kind + u' ' + decode(parts[1]);
    return kind + u" \""_s + decode(parts[1]) + u'"';
}

// The lookups under way and when each began. One that has not come back for
// kStuckMs is in a shell call that may never (Windows' thumbnail cache behind
// a hung Explorer window, another program's icon handler, a share that is
// gone): its row has no icon until it does. Three of those took all the
// threads: no icon came any more, the rows of every list blank until Win顺
// was started again (GitHub #552's comment on 0.64.0). For each one stuck
// another thread makes icons, kMostIconThreads at most; they are given back
// as the stuck ones return. Each is named in the log, when it is found stuck
// and when it comes back: a missing icon is then no riddle. Never destroyed,
// as the threads are not.
struct IconsUnderWay {
    struct Lookup {
        qint64 began = 0; // clock's ms
        QString id;
        bool stuck = false; // found so by a look
        bool told = false; // and named in the log
    };
    QMutex mutex;
    QElapsedTimer clock;
    QHash<quint64, Lookup> lookups; // by a running number
    quint64 last = 0;
    bool watched = false; // a look at them is on its way (relieveIconThreads)
    int told = 0;
};

IconsUnderWay& iconsUnderWay()
{
    static IconsUnderWay* const kept = [] {
        auto* made = new IconsUnderWay;
        made->clock.start();
        return made;
    }();
    return *kept;
}

void relieveIconThreads();

// A look at the lookups under way in kLookAfterMs, on the application's thread
// (the one sure to have an event loop); one at a time. Any thread.
void watchIconThreads()
{
    IconsUnderWay& icons = iconsUnderWay();
    QCoreApplication* const app = QCoreApplication::instance();
    {
        const QMutexLocker lock(&icons.mutex);
        if (icons.watched || !app)
            return;
        icons.watched = true;
    }
    QMetaObject::invokeMethod(app, [app] { QTimer::singleShot(kLookAfterMs, app, &relieveIconThreads); }, Qt::QueuedConnection);
}

void relieveIconThreads()
{
    IconsUnderWay& icons = iconsUnderWay();
    QThreadPool& pool = iconThreads();
    int stuck = 0;
    int young = 0;
    QStringList found; // stuck since the last look
    {
        const QMutexLocker lock(&icons.mutex);
        icons.watched = false;
        const qint64 now = icons.clock.elapsed();
        for (IconsUnderWay::Lookup& lookup : icons.lookups) {
            if (now - lookup.began < kStuckMs) {
                ++young;
                continue;
            }
            ++stuck;
            // Not a large preview (thumb/): its type's handler may well take that long.
            if (!lookup.stuck && icons.told < kMostTold && !lookup.id.startsWith(u"thumb/")) {
                ++icons.told;
                lookup.told = true;
                found.append(u"%1 ms: %2"_s.arg(now - lookup.began).arg(described(lookup.id)));
            }
            lookup.stuck = true;
        }
    }
    pool.setMaxThreadCount(kIconThreads + std::min(stuck, kMostIconThreads - kIconThreads));
    for (const QString& one : std::as_const(found))
        qWarning("Icons: not back after %s (%d not back, %d thread(s) make the icons now)", qUtf8Printable(one), stuck,
            pool.maxThreadCount());
    // Those too young to count are looked at again. The stuck ones are not
    // waited for: one that returns asks for a look itself (startIconLookup).
    if (young > 0)
        watchIconThreads();
}

// Runs `make` on the icon threads, counted among the lookups under way as the one for `id`.
template <typename Make> void startIconLookup(const QString& id, Make&& make)
{
    iconThreads().start([id, make = std::forward<Make>(make)]() mutable {
        IconsUnderWay& icons = iconsUnderWay();
        quint64 number = 0;
        {
            const QMutexLocker lock(&icons.mutex);
            number = ++icons.last;
            icons.lookups.insert(number, {icons.clock.elapsed(), id});
        }
        make();
        IconsUnderWay::Lookup lookup;
        qint64 took = 0;
        {
            const QMutexLocker lock(&icons.mutex);
            lookup = icons.lookups.take(number);
            took = icons.clock.elapsed() - lookup.began;
        }
        if (lookup.told)
            qWarning("Icons: back after %lld ms: %s", took, qUtf8Printable(described(id)));
        if (lookup.stuck)
            watchIconThreads(); // its thread is given back
    });
    watchIconThreads();
}

} // namespace

QQuickImageResponse* FileIconProvider::requestImageResponse(const QString& id, const QSize& requestedSize)
{
    auto* response = new PooledImageResponse;
    if (QImage kept = load(*m_cache, id, requestedSize, true); !kept.isNull()) {
        response->finish(std::move(kept)); // Qt picks this up although it came before it listened
        return response;
    }
    startIconLookup(id, [response = response->handle(), cache = m_cache, id, requestedSize] {
        // One Qt no longer wants (its row scrolled away or reused) is not made.
        response.finish(response.cancelled() ? QImage() : load(*cache, id, requestedSize, false));
    });
    return response;
}

QImage FileIconProvider::image(const QString& id, const QSize& requestedSize)
{
    return load(*m_cache, id, requestedSize, false);
}

QImage FileIconProvider::load(Cache& cache, const QString& id, const QSize& requestedSize, bool keptOnly)
{
    const bool thumbnail = id.startsWith(u"thumb/"); // large and seen one at a time: not kept (Windows keeps them)
    const int asked = requestedSize.width();
    const int px = asked > 0 ? std::clamp(asked, 16, thumbnail ? 1024 : 256) : (thumbnail ? 256 : 32);
    const QString key = thumbnail ? QString() : id + u'@' + QString::number(px);
    if (!thumbnail) {
        QMutexLocker lock(&cache.mutex);
        if (const QImage* kept = cache.images.object(key))
            return *kept;
    }
    if (keptOnly)
        return {};

    if (const LoadHook hook = g_loadHook.load(std::memory_order_acquire))
        hook(id);
    thread_local ComApartment com; // SHGetFileInfo requires COM on the calling thread
    if (thumbnail)
        return shellThumbnail(QDir::toNativeSeparators(decode(QStringView(id).mid(6))).toStdWString(), px);
    QImage image = make(id, px);
    shell::prepareMenuHooks(); // the shell has loaded its icon handlers into the process by now
    if (image.isNull()) // not even its type's: asked again the next time, not kept as nothing
        return image;
    QMutexLocker lock(&cache.mutex);
    cache.images.insert(key, new QImage(image), std::max<qsizetype>(1, image.sizeInBytes()));
    return image;
}

QImage FileIconProvider::make(const QString& id, int px)
{
    t_missed.clear();
    bool typeShown = false; // not its own: what any file of its kind gets
    bool listShown = false; // its own, but as the system's icon list has it: another size scaled, drawn a little differently
    QImage image;
    if (id.startsWith(u"command/")) {
        image = commandImage(id.mid(8).split(u'/'), px);
    } else if (id == u"folder") {
        image = shellIcon(L"folder", FILE_ATTRIBUTE_DIRECTORY, true, px);
    } else if (id.startsWith(u"folder/")) {
        image = folderIcon(decode(QStringView(id).mid(7)), px);
        if (image.isNull()) {
            typeShown = true;
            image = shellIcon(L"folder", FILE_ATTRIBUTE_DIRECTORY, true, px);
        }
    } else if (id.startsWith(u"ext/")) {
        const QString suffix = decode(QStringView(id).mid(4));
        image = shellIcon((u"file."_s + suffix).toStdWString(), FILE_ATTRIBUTE_NORMAL, true, px);
    } else if (id.startsWith(u"file/")) {
        const std::wstring path = QDir::toNativeSeparators(decode(QStringView(id).mid(5))).toStdWString();
        image = shellItemIcon(path, px, "file");
        if (image.isNull()) {
            image = shellIcon(path, 0, false, px);
            listShown = !image.isNull();
        } else if (path.ends_with(L".lnk") || path.ends_with(L".LNK")) {
            if (const QImage program = linkTargetIcon(path, px); !program.isNull())
                image = program; // its own icon is gone
        }
        if (image.isNull()) { // file vanished or unreadable: fall back to the type icon
            typeShown = true;
            const QString suffix = QFileInfo(QString::fromStdWString(path)).suffix();
            image = shellIcon((u"file."_s + (suffix.isEmpty() ? u"exe"_s : suffix)).toStdWString(), FILE_ATTRIBUTE_NORMAL, true, px);
        }
    } else if (id.startsWith(u"app/")) {
        // "app/<id>" for a desktop program, "app/<id>/dark" or ".../light" for a package.
        const QStringList parts = id.mid(4).split(u'/');
        const QString appId = decode(parts.value(0));
        if (parts.size() > 1)
            image = packagedAppLogo(appId, px, parts.value(1) == u"dark");
        if (image.isNull()) { // a desktop program, or a package whose files cannot be read
            std::wstring item = (u"shell:AppsFolder\\"_s + appId).toStdWString();
            image = shellItemIcon(item, px, "apps folder");
            if (image.isNull() && QDir::isAbsolutePath(appId)) { // a portable program (#505): no AppsFolder item, its file
                item = QDir::toNativeSeparators(appId).toStdWString();
                image = shellItemIcon(item, px, "file");
            }
            if (!image.isNull()) {
                if (const QImage program = linkTargetIcon(item, px); !program.isNull())
                    image = program; // a shortcut whose own icon is gone
            }
        }
        if (image.isNull()) { // uninstalled meanwhile
            typeShown = true;
            image = shellIcon(L"file.exe", FILE_ATTRIBUTE_NORMAL, true, px);
        }
    } else if (id.startsWith(u"place/")) {
        image = placeIcon(decode(QStringView(id).mid(6)), px);
        if (image.isNull()) // Control Panel's own
            image = shellItemIcon(L"shell:::{26EE0668-A00A-44D7-9371-BEB064C98683}", px);
    } else if (id.startsWith(u"web/")) {
        image = schemeIcon(decode(QStringView(id).mid(4)), px);
    } else if (id.startsWith(u"site/")) {
        // "site/<key>/<dark|light>"
        const QStringList parts = id.mid(5).split(u'/');
        const QImage kept = siteicons::load(decode(parts.value(0)));
        image = kept.isNull() ? schemeIcon(u"https"_s, px) : siteicon::drawn(kept, px, parts.value(1) == u"dark");
    } else if (id.startsWith(u"custom/")) {
        // "custom/<name>/<dark|light>"
        const QStringList parts = id.mid(7).split(u'/');
        const QImage kept = siteicons::loadCustom(decode(parts.value(0)));
        image = kept.isNull() ? schemeIcon(u"https"_s, px) : siteicon::drawn(kept, px, parts.value(1) == u"dark");
    } else if (id.startsWith(u"plugin/") || id.startsWith(u"glyph/") || id.startsWith(u"ph/") || id.startsWith(u"color/")
        || id.startsWith(u"pdata/")) {
        image = pluginImage(id, px);
        if (image.isNull()) // a picture that is not there, a colour that is none
            image = glyphIcon(u"U+EA86"_s, px, id.endsWith(u"/dark"));
    }
    if (image.isNull()) {
        typeShown = true;
        image = shellIcon(L"file", FILE_ATTRIBUTE_NORMAL, true, px);
    }
    // Why a program shows as any program: once per icon, a run's first few.
    if (typeShown || listShown || image.isNull()) {
        static QBasicAtomicInt told = Q_BASIC_ATOMIC_INITIALIZER(0);
        if (told.fetchAndAddRelaxed(1) < kMostTold)
            qWarning("Icons: Windows has no picture for %s at %d px (%s); %s", qUtf8Printable(described(id)), px,
                qUtf8Printable(t_missed.join(u"; "_s)),
                image.isNull() ? "none shown" : listShown ? "the icon list's shown" : "its type's shown");
    }
    t_missed.clear();
    return image;
}

} // namespace ws
