#include "ClipboardWatcher.h"
#include "ClipboardBorrow.h"
#include "ImageOrigin.h"

#include "ClipImage.h"
#include "ClipMisread.h"
#include "Favorites.h"
#include "Mojibake.h"
#include "OleClipboard.h"

#include <QBuffer>
#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QScopeGuard>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextTable>

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <latch>
#include <memory>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr wchar_t kClassName[] = L"WinShun.ClipboardWatcher";
constexpr UINT kWriteMessage = WM_APP + 1; // lParam: a WriteJob
constexpr UINT kOptionsMessage = WM_APP + 2;
constexpr UINT kRecordHeldMessage = WM_APP + 3;
constexpr UINT kReadPlainTextMessage = WM_APP + 4; // lParam: a ReadPlainTextJob
constexpr UINT_PTR kReadTimer = 1;
constexpr UINT_PTR kIdleTimer = 2;
constexpr UINT_PTR kHoldTimer = 3;
constexpr UINT kIdleMs = 1000; // an off module needs a worker only while a copy is being written
constexpr UINT kSettleMs = 40; // programs often put their formats up one after another
// A copy offered but not given when asked (delayed rendering) is asked for
// again after these, unless saying no took this long: an owner that hangs
// keeps the clipboard from every program while it is waited for.
constexpr std::array<UINT, 4> kAskAgainMs {150, 400, 1000, 2000};
constexpr std::chrono::seconds kSlowRefusal {2};
// A copy with no text, before it goes into the history: 有道词典 puts the old
// clipboard back about 1.1 s after its Ctrl+C (measured with 11.3).
constexpr UINT kHoldMs = 1500;
// A picture asked of a program through OLE (GitHub #538): one that has not
// answered by then is not waited for any longer, and its copy not recorded.
constexpr std::chrono::seconds kOleReadTimeout {10};
constexpr qsizetype kMaxText = 2 * 1024 * 1024; // characters: 4 MB, Windows' own limit for its history
// Word may build a whole second representation on its UI thread when asked
// for HTML, RTF or an OLE descriptor. The byte limit only applies afterwards.
constexpr qsizetype kFormattedUpTo = 64 * 1024; // UTF-16 units; longer copies keep just their text
// Word's formats cost more than the text: measured with Word 16, a table of
// 2640 cells took 0.43 s to save as "Native" and 0.14 s as RTF, beside 0.19 s
// for its text. Only a small selection
// keeps them; a larger one keeps its text, as every Word copy did before.
constexpr qsizetype kWordFormattedUpTo = 8 * 1024; // UTF-16 units
constexpr SIZE_T kMaxWordNativeBytes = 1024 * 1024;
constexpr SIZE_T kMaxWordsFromHtml = 4 * 1024 * 1024; // of HTML read for its words (no text copied)
constexpr SIZE_T kMaxFormatBytes = 16 * 1024 * 1024;
constexpr qsizetype kMaxObjectBytes = 32 * 1024 * 1024; // an equation's or an object's formats all together
// Text with a formula or a picture among its words keeps a picture of how it
// looked (Clip::look) up to this many characters: a page or two. Longer, the
// program would take a while drawing it, and the picture would be too small
// to read anyway.
constexpr qsizetype kLookUpTo = 4000;
constexpr SIZE_T kMaxLookBytes = 8 * 1024 * 1024; // its metafile
constexpr SIZE_T kMaxImageBytes = 256 * 1024 * 1024;
constexpr qsizetype kMaxReadRecords = 16;
// Remote-control tools (e.g. Sunlogin / 向日葵, RDP) can hold the clipboard open
// for several hundred milliseconds while syncing a large screenshot (#768).
constexpr int kWriteOpenWaitMs = 1200;

constexpr qsizetype kMaxMisreadChars = 64 * 1024; // longer text is not kept to compare with
constexpr std::chrono::seconds kMisreadWindow {5};
constexpr qsizetype kMaxDiagnosticFormats = 64;

// "WinShun.ClipboardEntry.<this computer>": Remote Desktop brings another
// computer's formats along, and the mark of its Win顺 is not a write of this
// one's (the copy went unrecorded, and another entry of the history moved up).
std::wstring ownMarkName()
{
    wchar_t id[128] {};
    DWORD bytes = sizeof id;
    if (::RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid", RRF_RT_REG_SZ, nullptr, id,
            &bytes)
        != ERROR_SUCCESS) {
        DWORD length = static_cast<DWORD>(std::size(id));
        ::GetComputerNameW(id, &length);
    }
    // Hashed: every program can read a format's name; the id stays here.
    std::uint64_t hash = 14695981039346656037ull; // FNV-1a
    for (const wchar_t* c = id; *c; ++c)
        hash = (hash ^ static_cast<std::uint16_t>(*c)) * 1099511628211ull;
    wchar_t name[64] {};
    ::swprintf_s(name, L"WinShun.ClipboardEntry.%016llx", static_cast<unsigned long long>(hash));
    return name;
}

struct Formats {
    UINT html = ::RegisterClipboardFormatW(L"HTML Format");
    UINT rtf = ::RegisterClipboardFormatW(L"Rich Text Format");
    UINT png = ::RegisterClipboardFormatW(L"PNG");
    UINT pngMime = ::RegisterClipboardFormatW(L"image/png");
    UINT dropEffect = ::RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    UINT shellItems = ::RegisterClipboardFormatW(CFSTR_SHELLIDLIST); // a file manager's copy of files
    // An equation or an embedded object (GitHub #58).
    UINT mathMl = ::RegisterClipboardFormatW(L"MathML");
    UINT objectDescriptor = ::RegisterClipboardFormatW(L"Object Descriptor");
    UINT embeddedObject = ::RegisterClipboardFormatW(L"Embedded Object");
    UINT embedSource = ::RegisterClipboardFormatW(L"Embed Source");
    // Word's selection saved as a document (a compound file round a .docx):
    // read only to see whether the selection holds a picture (GitHub #729).
    UINT native = ::RegisterClipboardFormatW(L"Native");
    // WPS's own copy of what was copied (GitHub #367).
    UINT wpsDocument = ::RegisterClipboardFormatW(L"Kingsoft WPS 9.0 Format");
    // PowerPoint's copy of table cells or a table (GitHub #711, #729).
    UINT officeTable = ::RegisterClipboardFormatW(L"Art::Table ClipFormat");
    // What a web page puts beside the text in formats of its own (GitHub #698):
    // Chrome, Edge and every program built on Chromium, and Firefox.
    UINT chromiumData = ::RegisterClipboardFormatW(L"Chromium Web Custom MIME Data Format");
    UINT firefoxData = ::RegisterClipboardFormatW(L"application/x-moz-custom-clipdata");
    // Which page a copy in a Chromium browser was made on.
    UINT chromiumPage = ::RegisterClipboardFormatW(L"Chromium internal source URL");
    UINT chromiumFrame = ::RegisterClipboardFormatW(L"Chromium internal source RFH token");
    // Not for clipboard history (Windows' own documented formats).
    UINT excludeMonitoring = ::RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    UINT canIncludeInHistory = ::RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    UINT viewerIgnore = ::RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    UINT ours = ::RegisterClipboardFormatW(ownMarkName().c_str()); // see ClipWrite::id
    UINT testCopy = ::RegisterClipboardFormatW(L"WinShun.Test.Copy"); // see ClipboardWatcher::read
};

const Formats& formats()
{
    static const Formats f;
    return f;
}

DWORD windowProcess(HWND window)
{
    DWORD pid = 0;
    if (window)
        ::GetWindowThreadProcessId(window, &pid);
    return pid;
}

QString executableName(const std::wstring& path)
{
    return QFileInfo(QString::fromStdWString(path)).fileName().left(260);
}

// Enumerating formats does not request delayed rendering. Arbitrary registered
// names can carry private data, so only names from this fixed list are exported.
QJsonArray diagnosticFormats(const Formats& f, bool& truncated, DWORD& error)
{
    const std::pair<UINT, const char*> known[] {
        {CF_TEXT, "CF_TEXT"}, {CF_OEMTEXT, "CF_OEMTEXT"}, {CF_UNICODETEXT, "CF_UNICODETEXT"},
        {CF_LOCALE, "CF_LOCALE"}, {CF_HDROP, "CF_HDROP"}, {CF_BITMAP, "CF_BITMAP"},
        {CF_DIB, "CF_DIB"}, {CF_DIBV5, "CF_DIBV5"}, {CF_ENHMETAFILE, "CF_ENHMETAFILE"},
        {f.html, "HTML Format"}, {f.rtf, "Rich Text Format"}, {f.png, "PNG"}, {f.pngMime, "image/png"},
        {f.dropEffect, "Preferred DropEffect"}, {f.mathMl, "MathML"}, {f.objectDescriptor, "Object Descriptor"},
        {f.embeddedObject, "Embedded Object"}, {f.embedSource, "Embed Source"},
        {f.wpsDocument, "Kingsoft WPS 9.0 Format"}, {f.officeTable, "Art::Table ClipFormat"},
        {f.chromiumData, "Chromium Web Custom MIME Data Format"},
        {f.firefoxData, "application/x-moz-custom-clipdata"}, {f.chromiumPage, "Chromium internal source URL"},
        {f.chromiumFrame, "Chromium internal source RFH token"}, {f.excludeMonitoring, "ExcludeClipboardContentFromMonitorProcessing"},
        {f.canIncludeInHistory, "CanIncludeInClipboardHistory"}, {f.viewerIgnore, "Clipboard Viewer Ignore"},
        {f.ours, "WinShun.ClipboardEntry"},
    };
    QJsonArray result;
    UINT format = 0;
    for (;;) {
        ::SetLastError(ERROR_SUCCESS);
        format = ::EnumClipboardFormats(format);
        if (!format) {
            error = ::GetLastError();
            break;
        }
        if (result.size() == kMaxDiagnosticFormats) {
            truncated = true;
            break;
        }
        QJsonObject item {{u"id"_s, static_cast<int>(format)}};
        const auto name = std::ranges::find(known, format, &std::pair<UINT, const char*>::first);
        if (name != std::end(known))
            item[u"name"_s] = QString::fromLatin1(name->second);
        result.append(item);
    }
    return result;
}

class ClipboardLock {
public:
    explicit ClipboardLock(bool open)
        : m_open(open)
    {
    }
    ~ClipboardLock() { close(); }
    bool isOpen() const { return m_open; }
    bool reopenIfCurrent(HWND window, DWORD sequence, HWND owner)
    {
        Q_ASSERT(!m_open);
        if (!sequence || !::OpenClipboard(window))
            return false;
        m_open = true;
        if (::GetClipboardSequenceNumber() == sequence && ::GetClipboardOwner() == owner)
            return true;
        close();
        return false;
    }
    void close()
    {
        if (std::exchange(m_open, false))
            ::CloseClipboard();
    }

private:
    bool m_open;
};

// A clipboard format's bytes; empty (and *tooBig set) beyond `maxBytes`, or
// (and *refused set) when its owner gives none.
QByteArray readBytes(UINT format, SIZE_T maxBytes, bool* tooBig = nullptr, bool* refused = nullptr)
{
    const HANDLE handle = ::GetClipboardData(format);
    if (!handle) {
        if (refused)
            *refused = true;
        return {};
    }
    const SIZE_T size = ::GlobalSize(handle);
    if (size > maxBytes) {
        if (tooBig)
            *tooBig = true;
        return {};
    }
    const void* data = ::GlobalLock(handle);
    if (!data)
        return {};
    QByteArray bytes(static_cast<const char*>(data), static_cast<qsizetype>(size));
    ::GlobalUnlock(handle);
    return bytes;
}

QByteArray withoutTrailingNuls(QByteArray bytes)
{
    while (bytes.endsWith('\0'))
        bytes.chop(1);
    return bytes;
}

QString readText(qint64* tooBig, QJsonObject& metadata, bool* refused)
{
    ::SetLastError(ERROR_SUCCESS);
    const HANDLE handle = ::GetClipboardData(CF_UNICODETEXT);
    if (!handle) {
        metadata[u"data_error"_s] = static_cast<qint64>(::GetLastError());
        *refused = true;
        return {};
    }
    ::SetLastError(ERROR_SUCCESS);
    const SIZE_T size = ::GlobalSize(handle);
    metadata[u"bytes"_s] = static_cast<qint64>(size);
    if (!size)
        metadata[u"size_error"_s] = static_cast<qint64>(::GetLastError());
    ::SetLastError(ERROR_SUCCESS);
    const auto* data = static_cast<const wchar_t*>(::GlobalLock(handle));
    if (!data) {
        metadata[u"lock_error"_s] = static_cast<qint64>(::GetLastError());
        return {};
    }
    const std::size_t length = ::wcsnlen(data, size / sizeof(wchar_t));
    metadata[u"utf16_units"_s] = static_cast<qint64>(length);
    metadata[u"terminated"_s] = length < size / sizeof(wchar_t);
    metadata[u"odd_bytes"_s] = size % sizeof(wchar_t) != 0;
    QString text;
    if (static_cast<qsizetype>(length) > kMaxText)
        *tooBig = static_cast<qint64>(length * sizeof(wchar_t));
    else
        text = QString::fromWCharArray(data, static_cast<qsizetype>(length));
    ::GlobalUnlock(handle);
    return text;
}

QStringList readFiles(bool* refused)
{
    const auto drop = static_cast<HDROP>(::GetClipboardData(CF_HDROP));
    if (!drop) {
        *refused = true;
        return {};
    }
    QStringList files;
    const UINT count = ::DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = ::DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(length + 1, L'\0');
        if (::DragQueryFileW(drop, i, path.data(), length + 1) == length)
            files.append(QString::fromWCharArray(path.c_str(), length));
    }
    return files;
}

// CF_ENHMETAFILE's bits (it is a handle, not memory); empty (and *tooBig
// set) beyond `maxBytes`.
QByteArray metafileBits(SIZE_T maxBytes, bool* tooBig)
{
    const auto emf = static_cast<HENHMETAFILE>(::GetClipboardData(CF_ENHMETAFILE));
    const UINT size = emf ? ::GetEnhMetaFileBits(emf, 0, nullptr) : 0;
    if (size > maxBytes)
        *tooBig = true;
    if (size == 0 || size > maxBytes)
        return {};
    QByteArray bits(static_cast<qsizetype>(size), Qt::Uninitialized);
    if (::GetEnhMetaFileBits(emf, size, reinterpret_cast<BYTE*>(bits.data())) != size)
        return {};
    return bits;
}

// Whether an Object Descriptor names a class of an equation editor's
// (Equation 3.0, MathType, WPS's 公式编辑器: "Equation.3", "Equation.DSMT4",
// "Equation.KSEE3"), by its ProgID.
bool equationClass(const QByteArray& descriptor)
{
    OBJECTDESCRIPTOR object {};
    if (descriptor.size() < static_cast<qsizetype>(sizeof object))
        return false;
    std::memcpy(&object, descriptor.constData(), sizeof object);
    wchar_t clsid[40];
    if (::StringFromGUID2(object.clsid, clsid, 40) == 0)
        return false;
    const std::wstring key = L"CLSID\\" + std::wstring(clsid) + L"\\ProgID";
    wchar_t progId[128];
    DWORD size = sizeof progId;
    return ::RegGetValueW(HKEY_CLASSES_ROOT, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, progId, &size) == ERROR_SUCCESS
        && ::_wcsnicmp(progId, L"Equation.", 9) == 0;
}

// Whether what is on the (open) clipboard is an equation or an embedded
// object, which pastes back as one only from its own formats (GitHub #58).
// A container offers "Embedded Object" for an object it holds; an equation
// editor may offer "Embed Source" of a class of its own. Not "Embed Source"
// by itself: Word, Excel and PowerPoint offer it with whatever they copy,
// and reading it has them write a whole document. Word's equation copied
// alone (MathML) comes with its text and RTF, which paste it back as one
// (docs/pitfalls.md): text, with a picture of how it looked (GitHub #367),
// as WPS's; an object only from a program that gives no RTF with it.
bool isObject(const Formats& f)
{
    if (::IsClipboardFormatAvailable(f.mathMl) && ::IsClipboardFormatAvailable(CF_ENHMETAFILE)
        && !(::IsClipboardFormatAvailable(CF_UNICODETEXT) && ::IsClipboardFormatAvailable(f.rtf)))
        return true;
    if (!::IsClipboardFormatAvailable(f.objectDescriptor))
        return false;
    return ::IsClipboardFormatAvailable(f.embeddedObject)
        || (::IsClipboardFormatAvailable(f.embedSource) && equationClass(readBytes(f.objectDescriptor, 64 * 1024)));
}

// A picture in Word's text is one space where it stands, so a line or a table
// cell of nothing else is a picture of its own, a large one more often than
// not: no reason to ask Word anything about it (GitHub #729).
bool hasPicturePlaceholder(QStringView text)
{
    for (QStringView line : text.tokenize(u'\n')) {
        if (line.endsWith(u'\r'))
            line.chop(1);
        for (const QStringView cell : line.tokenize(u'\t')) {
            if (!cell.isEmpty() && std::ranges::all_of(cell, [](QChar c) { return c == u' '; }))
                return true;
        }
    }
    return false;
}

// Whether Word's copy (on the open clipboard) holds nothing that makes its RTF
// large. RTF writes every picture again as a bitmap (a 1280 x 720 photo: 6 MiB
// of it), so a few pictures keep the clipboard for seconds and freeze Word's
// window. "Native" is the selection saved
// as a document, small even then, and the names of its parts are plain bytes:
// a picture, an embedded object, a chart or a diagram each has one. Not
// recognised, or too big to look at, counts as a picture.
bool wordHoldsNoPicture(const Formats& f)
{
    if (!::IsClipboardFormatAvailable(f.native))
        return false;
    const QByteArray saved = readBytes(f.native, kMaxWordNativeBytes);
    if (!saved.contains("word/document.xml"))
        return false;
    constexpr std::array<QByteArrayView, 7> parts {"word/media/", "word/embeddings/", "word/charts/", "word/diagrams/",
        "word/drawings/", "word/activeX/", "word/ink/"};
    return std::ranges::none_of(parts, [&saved](QByteArrayView part) { return saved.contains(part); });
}

// The picture formats read, in order: an original (an animated GIF, a
// JPEG's own bytes, a PNG), then the bitmaps.
const QList<UINT>& imageFormats()
{
    static const QList<UINT> ids = [] {
        QList<UINT> list;
        for (const ClipImageOffer& offer : clipImageOffers())
            list.append(::RegisterClipboardFormatW(qUtf16Printable(offer.name.toString())));
        return list << CF_DIBV5 << CF_DIB;
    }();
    return ids;
}

DecodedClipImage decodedImage(UINT format, QByteArray bytes)
{
    return format == CF_DIBV5 || format == CF_DIB ? encodeClipImage(imageFromDib(bytes)) : decodeClipImage(std::move(bytes));
}

// In the temporary folder, or in one a program keeps within its own (WeChat's
// "FileStorage\Temp", "temp\RWTemp"). Not "D:\temp": that is someone's own.
bool isTemporaryFile(const QString& path)
{
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (clean.startsWith("//"_L1)) // a network's: not read while copies wait
        return false;
    if (clean.startsWith(QDir::cleanPath(QDir::tempPath()) + u'/', Qt::CaseInsensitive))
        return true;
    const QList<QStringView> folders = QStringView(clean).split(u'/'); // the drive first, the file last
    return folders.size() > 3 && std::any_of(folders.cbegin() + 2, folders.cend() - 1, [](QStringView folder) {
        return folder.compare("temp"_L1, Qt::CaseInsensitive) == 0 || folder.compare("tmp"_L1, Qt::CaseInsensitive) == 0;
    });
}

// The picture in a file; null for any other file, or one gone.
DecodedClipImage pictureInFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kClipMaxImageBytes)
        return {};
    const QByteArray bytes = file.readAll();
    DecodedClipImage picture = decodeClipImage(bytes);
    if (picture.firstFrame.isNull() && !picture.tooBig) // a format the history does not keep (WebP): as PNG
        picture = encodeClipImage(QImage::fromData(bytes));
    return picture;
}

// A picture copied alone by a program that copied through OLE, asked of
// it through OLE, the clipboard closed (GitHub #538; OleClipboard.h).
// Asked in this order, of what it has: a GIF, kept if it moves; then the
// bitmaps, which it draws in a moment (Qt: 0.05 s for 3200 × 2400 pixels,
// where its PNG takes 1 s, and a paste right after waits for whatever it
// draws for us first); an original only after them. Qt offers a JPEG, a
// PNG, a BMP of every picture, each made when asked: a JPEG read first
// would keep a screenshot blurred.
struct OlePicture {
    DecodedClipImage image;
    bool tooBig = false;
    bool timedOut = false;
    bool replaced = false; // another copy took its place before it was read
};

OlePicture readOlePicture(DWORD sequence, QJsonObject& diagnostic)
{
    const auto offered = [](UINT format) { return ::IsClipboardFormatAvailable(format) != FALSE; };
    QList<UINT> gifs;
    QList<UINT> order;
    for (const UINT format : {UINT(CF_DIBV5), UINT(CF_DIB)}) {
        if (offered(format))
            order.append(format);
    }
    const std::span<const ClipImageOffer> offers = clipImageOffers();
    for (qsizetype i = 0; i < qsizetype(offers.size()); ++i) {
        const UINT format = imageFormats().at(i);
        if (offered(format))
            (offers[std::size_t(i)].format == ClipImageFormat::Gif ? gifs : order).append(format);
    }
    OlePicture result;
    struct Read {
        UINT format = 0;
        QByteArray bytes;
        bool tooBig = false;
    };
    // The first of `formats` there is, on a thread of its own. Its bytes are
    // this copy's if no other has taken its place by the time they are here:
    // decoded at leisure, a copy made meanwhile does not lose them.
    const auto first = [&](const QList<UINT>& formats) {
        Read read = oleclipboard::withCopy([formats](IDataObject* data) {
            Read bytes;
            for (const UINT format : formats) {
                bytes.bytes = oleclipboard::read<QByteArray>(data, format, kMaxImageBytes, &bytes.tooBig);
                if (!bytes.bytes.isEmpty()) {
                    bytes.format = format;
                    break;
                }
            }
            return bytes;
        }, kOleReadTimeout, &result.timedOut).value_or(Read {});
        if (::GetClipboardSequenceNumber() != sequence) {
            result.replaced = true;
            return Read {};
        }
        result.tooBig = result.tooBig || read.tooBig;
        if (read.format)
            diagnostic[u"ole_picture_format"_s] = static_cast<qint64>(read.format);
        return read;
    };
    DecodedClipImage gif;
    if (!gifs.isEmpty()) {
        if (Read read = first(gifs); !read.bytes.isEmpty())
            gif = decodeClipImage(std::move(read.bytes));
        result.tooBig = result.tooBig || gif.tooBig;
        if (gif.animated) {
            result.image = std::move(gif);
            return result;
        }
    }
    for (qsizetype next = 0;
         next < order.size() && result.image.firstFrame.isNull() && !result.timedOut && !result.replaced;) {
        Read read = first(order.mid(next));
        if (read.bytes.isEmpty())
            break;
        next = order.indexOf(read.format) + 1;
        result.image = decodedImage(read.format, std::move(read.bytes));
        result.tooBig = result.tooBig || result.image.tooBig;
    }
    if (result.image.firstFrame.isNull() && !gif.firstFrame.isNull())
        result.image = std::move(gif);
    return result;
}

// A registered format's name; empty for a standard one.
QString registeredName(UINT format)
{
    wchar_t name[64];
    const int length = format >= 0xC000 ? ::GetClipboardFormatNameW(format, name, 64) : 0;
    return QString::fromWCharArray(name, std::max(length, 0));
}

// The name an equation's or an object's format is kept under
// (ClipFormat::name); empty for the rest. Not kept: what links to the
// document it came from (Link Source, ObjectLink ...), OLE's own (DataObject,
// Ole Private Data, OLE 1's Native and OwnerLink), what Windows makes from
// the others (CF_TEXT, CF_METAFILEPICT ...), and the pictures, which are
// written from the entry's PNG.
QString objectFormatName(UINT format)
{
    if (format == CF_UNICODETEXT)
        return u"CF_UNICODETEXT"_s;
    if (format == CF_ENHMETAFILE)
        return u"CF_ENHMETAFILE"_s;
    static const QStringList kept {u"Object Descriptor"_s, u"Embedded Object"_s, u"Embed Source"_s,
        u"Rich Text Format"_s, u"HTML Format"_s, u"MathML"_s, u"MathML Presentation"_s};
    QString name = registeredName(format);
    return kept.contains(name) ? name : QString();
}

// The name a program's own copy of copied text is kept under; empty for the
// rest. WPS's RTF and HTML hold a formula only as a picture, its document
// package the formula itself, which pastes back into WPS as one (GitHub #367);
// its descriptor goes with it. Word's equation: its MathML, for programs that
// read an equation from that. A web editor's chips (a #topic, a mention) are
// only in the page's own formats, the text and HTML having spaces where they
// were (GitHub #698). A table from PowerPoint: what pastes back into it as one
// (GitHub #711). The text, RTF and HTML are kept as ever, for everything else.
QString documentFormatName(UINT format)
{
    static const QStringList kept {u"Kingsoft Data Descriptor"_s, u"Kingsoft WPS 9.0 Format"_s, u"MathML"_s,
        u"MathML Presentation"_s, u"Chromium Web Custom MIME Data Format"_s, u"application/x-moz-custom-clipdata"_s,
        u"Art::Table ClipFormat"_s};
    QString name = registeredName(format);
    return kept.contains(name) ? name : QString();
}

// The pictures a program that copies its words as a picture too (OneNote)
// puts with them: a bitmap, for the targets that take pictures (a pin, a chat),
// and a metafile. Windows makes the other bitmap formats from the bitmap.
QString pictureFormatName(UINT format)
{
    if (format == CF_DIB)
        return u"CF_DIB"_s;
    return format == CF_ENHMETAFILE ? u"CF_ENHMETAFILE"_s : QString();
}

// A block's words as one line each: a <br> ends a line, a picture is nothing.
QString blockWords(const QTextBlock& block)
{
    QString words = block.text();
    words.replace(QChar::LineSeparator, u'\n');
    words.replace(QChar::Nbsp, u' ');
    words.remove(QChar::ObjectReplacementCharacter);
    return words;
}

// The words of `frame`, a line a paragraph; a table's rows a line each, its
// cells tab-separated, as Excel copies them.
void appendWords(const QTextFrame* frame, QStringList& lines, bool& table)
{
    for (auto it = frame->begin(); !it.atEnd(); ++it) {
        const QTextFrame* child = it.currentFrame();
        if (!child) {
            lines.append(blockWords(it.currentBlock()));
        } else if (const auto* grid = qobject_cast<const QTextTable*>(child)) {
            table = true;
            for (int row = 0; row < grid->rows(); ++row) {
                QStringList cells;
                for (int column = 0; column < grid->columns(); ++column) {
                    // A merged cell's words once, where it starts.
                    const QTextTableCell cell = grid->cellAt(row, column);
                    QStringList paragraphs;
                    if (cell.row() == row && cell.column() == column) {
                        for (auto inside = cell.begin(); !inside.atEnd(); ++inside) {
                            const QString words = blockWords(inside.currentBlock()).simplified();
                            if (!words.isEmpty())
                                paragraphs.append(words);
                        }
                    }
                    cells.append(paragraphs.join(u' '));
                }
                lines.append(cells.join(u'\t'));
            }
        } else {
            appendWords(child, lines, table);
        }
    }
}

// The words of an "HTML Format" copy that came with none of its own
// (PowerPoint's table cells, GitHub #711); `table`: there is one in it.
QString htmlWords(const QByteArray& copied, bool& table)
{
    // The part copied, by the header's byte offsets; else from the first tag.
    const auto offset = [&](const char* name) {
        qsizetype at = copied.indexOf(name);
        if (at < 0)
            return qsizetype(-1);
        at += qsizetype(std::strlen(name));
        qsizetype value = 0;
        for (; at < copied.size() && copied[at] >= '0' && copied[at] <= '9' && value <= copied.size(); ++at)
            value = value * 10 + (copied[at] - '0');
        return value;
    };
    qsizetype from = offset("StartFragment:");
    qsizetype to = offset("EndFragment:");
    if (from < 0 || to <= from || to > copied.size()) {
        from = copied.indexOf('<');
        to = copied.size();
    }
    if (from < 0)
        return {};
    QString html = QString::fromUtf8(copied.sliced(from, to - from)).trimmed();
    // Rows or cells copied out of a table come without it.
    for (const QStringView part : {u"<tr", u"<td", u"<th", u"<col", u"<tbody", u"<thead"}) {
        if (html.startsWith(part, Qt::CaseInsensitive)) {
            html = u"<table>"_s + html + u"</table>"_s;
            break;
        }
    }
    // Only words are wanted: nothing the page points to is fetched.
    struct Words : QTextDocument {
        QVariant loadResource(int, const QUrl&) override { return {}; }
    } document;
    document.setHtml(html);
    QStringList lines;
    appendWords(document.rootFrame(), lines, table);
    // Blank lines at either end are not the words. With nothing but blanks, an
    // empty table's rows (their cells' tabs) are kept.
    const bool anyWords = std::ranges::any_of(lines, [](const QString& line) { return !line.trimmed().isEmpty(); });
    const auto edge = [anyWords](const QString& line) { return anyWords ? line.trimmed().isEmpty() : line.isEmpty(); };
    while (!lines.isEmpty() && edge(lines.constFirst()))
        lines.removeFirst();
    while (!lines.isEmpty() && edge(lines.constLast()))
        lines.removeLast();
    return lines.join(u'\n');
}

QStringView appName(QStringView exe)
{
    exe = exe.trimmed();
    return exe.endsWith(u".exe", Qt::CaseInsensitive) ? exe.chopped(4) : exe;
}

// Windows' own Remote Desktop: its windows on this side (Hyper-V's too), and
// the program that puts copies on the clipboard inside a session. Both write
// CanIncludeInClipboardHistory = 0 beside every copy they bring across, and
// leave out what the program over there had put there (seen in rdpclip.exe and
// mstscax.dll 10.0.26100): from them it says nothing about the copy. The marks
// password managers add for clipboard monitors are not among those left out.
bool isRemoteDesktop(QStringView exe)
{
    constexpr std::array names {"mstsc"_L1, "msrdc"_L1, "rdpclip"_L1, "vmconnect"_L1, "RDCMan"_L1};
    return std::ranges::any_of(
        names, [name = appName(exe)](QLatin1StringView each) { return name.compare(each, Qt::CaseInsensitive) == 0; });
}

// What a copy marked as not for the history is, when a browser made it: words
// of a page in a private window, or that window's address bar's, not a password
// out of the browser's own password manager. Chrome and Edge put the same marks
// on all of them (GitHub #789; seen in both, and in Chromium's source): a
// page's copy says which page it is from, and a password is bare words, as an
// address is, which no password looks like. The clipboard is open.
bool isFromPrivateWindow(const Formats& f)
{
    if (::IsClipboardFormatAvailable(f.chromiumPage) || ::IsClipboardFormatAvailable(f.chromiumFrame))
        return true;
    QJsonObject unused;
    qint64 tooBig = 0;
    bool refused = false;
    return ::IsClipboardFormatAvailable(CF_UNICODETEXT) && isWebAddress(readText(&tooBig, unused, &refused));
}

// The formats `nameOf` keeps, in the order the program put them (the
// clipboard is open); none if one is too big, or all of them more than
// kMaxObjectBytes: some of them might paste as something else.
QList<ClipFormat> readKeptFormats(QString (*nameOf)(UINT))
{
    QList<ClipFormat> formats;
    qsizetype total = 0;
    for (UINT format = ::EnumClipboardFormats(0); format != 0; format = ::EnumClipboardFormats(format)) {
        QString name = nameOf(format);
        if (name.isEmpty())
            continue;
        bool tooBig = false;
        QByteArray data = format == CF_ENHMETAFILE ? metafileBits(kMaxFormatBytes, &tooBig)
                                                   : readBytes(format, kMaxFormatBytes, &tooBig);
        if (tooBig)
            return {};
        if (data.isEmpty())
            continue; // not given after all: Word draws no HTML of an equation
        total += data.size();
        if (total > kMaxObjectBytes)
            return {};
        formats.append({std::move(name), std::move(data)});
    }
    return formats;
}

std::wstring processPath(DWORD pid)
{
    if (pid == 0)
        return {};
    const HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    std::wstring path(MAX_PATH * 4, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!::QueryFullProcessImageNameW(process, 0, path.data(), &size))
        size = 0;
    ::CloseHandle(process);
    path.resize(size);
    return path;
}

// A kept format's number here (ClipFormat::name; CF_ENHMETAFILE aside).
UINT formatId(const QString& name)
{
    if (name == u"CF_UNICODETEXT"_s)
        return CF_UNICODETEXT;
    if (name == u"CF_DIB"_s)
        return CF_DIB;
    return ::RegisterClipboardFormatW(qUtf16Printable(name));
}

HGLOBAL globalCopy(const void* data, std::size_t size)
{
    const HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, size);
    if (!handle)
        return nullptr;
    void* target = ::GlobalLock(handle);
    if (!target) {
        ::GlobalFree(handle);
        return nullptr;
    }
    std::memcpy(target, data, size);
    ::GlobalUnlock(handle);
    return handle;
}

// A DIB for the clipboard (CF_DIB behind a BITMAPINFOHEADER, CF_DIBV5 behind
// a BITMAPV5HEADER, which begins as one): the header, then the picture's rows
// in its bit count (writeDib24Rows, writeDibRows), straight into the memory
// the clipboard takes. Through byte arrays, a full screen was in memory five
// times over while it was copied (GitHub #467).
HGLOBAL globalDib(const BITMAPINFOHEADER* header, std::size_t headerSize, const QImage& image)
{
    const bool bits24 = header->biBitCount == 24;
    const std::size_t rowsSize = bits24 ? dib24RowsSize(image) : dibRowsSize(image);
    const HGLOBAL handle = ::GlobalAlloc(GMEM_MOVEABLE, headerSize + rowsSize);
    if (!handle)
        return nullptr;
    auto* target = static_cast<uchar*>(::GlobalLock(handle));
    if (!target) {
        ::GlobalFree(handle);
        return nullptr;
    }
    std::memcpy(target, header, headerSize);
    if (bits24)
        writeDib24Rows(image, target + headerSize);
    else
        writeDibRows(image, target + headerSize);
    ::GlobalUnlock(handle);
    return handle;
}

} // namespace

struct ClipboardWatcher::WriteJob {
    ClipWrite data;
    std::function<void(std::optional<DWORD>)> done;
};

struct ClipboardWatcher::ReadPlainTextJob {
    std::function<void(std::optional<QString>)> done;
};

namespace {
ClipboardWatcher::Options normalizedOptions(ClipboardWatcher::Options options)
{
    for (QStringList* apps : {&options.excludedApps, &options.copiesAsPicture}) {
        for (QString& app : *apps)
            app = appName(app).toString();
        apps->removeAll(QString());
    }
    return options;
}
}

ClipboardWatcher::ClipboardWatcher(Options options, Callbacks callbacks)
    : m_callbacks(std::move(callbacks))
    , m_options(normalizedOptions(std::move(options)))
{
    if (m_options.record) {
        std::lock_guard lock(m_lifecycleMutex);
        startWorker(true);
    }
}

void ClipboardWatcher::startWorker(bool captureInitial)
{
    if (m_window.load())
        return;
    if (m_thread.joinable())
        m_thread.join();
    std::latch ready(1);
    m_running = true;
    m_thread = std::thread([this, &ready, captureInitial] {
        const auto ended = qScopeGuard([this] { m_running = false; });
        m_lastSequence = 0;
        m_startSequence = 0;
        m_readRetries = 0;
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW wc {sizeof(WNDCLASSEXW)};
        wc.lpfnWndProc = &ClipboardWatcher::wndProc;
        wc.hInstance = instance;
        wc.lpszClassName = kClassName;
        ::RegisterClassExW(&wc);
        const HWND hwnd = ::CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
        m_window = hwnd;
        if (hwnd)
            configureWatching(hwnd);
        ready.count_down();
        if (!hwnd)
            return;
        // What is on the clipboard already (copied before Win顺 started).
        if (captureInitial && m_listening) {
            m_lastSequence = 0;
            m_startSequence = ::GetClipboardSequenceNumber();
            ::PostMessageW(hwnd, WM_CLIPBOARDUPDATE, 0, 0);
        }
        MSG msg;
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
            ::DispatchMessageW(&msg);
        if (::IsWindow(hwnd))
            ::SendMessageW(hwnd, WM_CLOSE, 0, 0);
        m_programNames = decltype(m_programNames){};
        m_held.reset();
        m_delayedPng.reset();
    });
    ready.wait();
}

ClipboardWatcher::~ClipboardWatcher()
{
    std::lock_guard lock(m_lifecycleMutex);
    if (const HWND hwnd = m_window.load())
        ::PostMessageW(hwnd, WM_CLOSE, 0, 0); // the window ends the thread's message loop
    if (m_thread.joinable())
        m_thread.join();
}

void ClipboardWatcher::setOptions(Options options)
{
    const bool record = options.record;
    {
        const std::lock_guard lock(m_mutex);
        m_options = normalizedOptions(std::move(options));
    }
    std::lock_guard lock(m_lifecycleMutex);
    if (record)
        startWorker(false);
    if (const HWND window = m_window.load())
        ::PostMessageW(window, kOptionsMessage, 0, 0);
}

bool ClipboardWatcher::recordingEnabled()
{
    std::lock_guard lock(m_mutex);
    return m_options.record;
}

void ClipboardWatcher::configureWatching(HWND window)
{
    if (recordingEnabled()) {
        ::KillTimer(window, kIdleTimer);
        if (!m_listening) {
            m_lastSequence = ::GetClipboardSequenceNumber(); // do not backfill copies made while disabled
            m_listening = ::AddClipboardFormatListener(window) != FALSE;
            if (!m_listening)
                qWarning() << "Clipboard history: AddClipboardFormatListener failed:" << ::GetLastError();
        }
    } else {
        if (m_listening.exchange(false))
            ::RemoveClipboardFormatListener(window);
        releaseHeld(false); // copied before recording stopped, but not kept yet
        ::KillTimer(window, kReadTimer);
        ::SetTimer(window, kIdleTimer, kIdleMs, nullptr);
    }
}

void ClipboardWatcher::write(ClipWrite data, std::function<void(std::optional<DWORD>)> done)
{
    auto job = std::make_unique<WriteJob>(WriteJob{std::move(data), std::move(done)});
    {
        std::lock_guard lock(m_lifecycleMutex);
        startWorker(false);
        ++m_pendingWrites;
        if (const HWND hwnd = m_window.load(); hwnd && ::PostMessageW(hwnd, kWriteMessage, 0, reinterpret_cast<LPARAM>(job.get()))) {
            job.release();
            return;
        }
        --m_pendingWrites;
    }
    if (job->done)
        job->done(std::nullopt);
}

void ClipboardWatcher::readPlainText(std::function<void(std::optional<QString>)> done)
{
    auto job = std::make_unique<ReadPlainTextJob>(ReadPlainTextJob{std::move(done)});
    {
        std::lock_guard lock(m_lifecycleMutex);
        startWorker(false);
        ++m_pendingWrites;
        if (const HWND hwnd = m_window.load(); hwnd && ::PostMessageW(hwnd, kReadPlainTextMessage, 0, reinterpret_cast<LPARAM>(job.get()))) {
            job.release();
            return;
        }
        --m_pendingWrites;
    }
    if (job->done)
        job->done(std::nullopt);
}

std::optional<QString> ClipboardWatcher::readPlainTextNow()
{
    if (!openClipboard(nullptr, nullptr, 300))
        return std::nullopt;
    ClipboardLock lock(true);
    if (!::IsClipboardFormatAvailable(CF_UNICODETEXT))
        return QString();
    qint64 tooBig = 0;
    QJsonObject metadata;
    bool refused = false;
    return readText(&tooBig, metadata, &refused);
}

void ClipboardWatcher::recordHeldNow()
{
    if (const HWND hwnd = m_window.load())
        ::PostMessageW(hwnd, kRecordHeldMessage, 0, 0);
}

void ClipboardWatcher::releaseHeld(bool record)
{
    if (const HWND hwnd = m_window.load())
        ::KillTimer(hwnd, kHoldTimer);
    if (!m_held)
        return;
    ClipCapture capture = std::move(m_held->capture);
    m_held.reset();
    if (record && m_callbacks.captured)
        m_callbacks.captured(std::move(capture));
}

LRESULT CALLBACK ClipboardWatcher::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<ClipboardWatcher*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case kOptionsMessage:
        if (self)
            self->configureWatching(hwnd);
        return 0;
    case kRecordHeldMessage:
        if (self)
            self->releaseHeld(true);
        return 0;
    case WM_CLIPBOARDUPDATE:
        if (self && self->m_listening) {
            self->m_asked = 0; // a new copy
            self->m_readRetries = 0;
            ::SetTimer(hwnd, kReadTimer, kSettleMs, nullptr); // read once they are done
        }
        return 0;
    case WM_TIMER:
        if (wParam == kReadTimer) {
            ::KillTimer(hwnd, kReadTimer);
            if (self && self->m_listening)
                self->read();
        } else if (wParam == kHoldTimer && self) {
            self->releaseHeld(true); // nobody put the clipboard back: the copy is the user's
        } else if (wParam == kIdleTimer && self) {
            std::unique_lock lock(self->m_lifecycleMutex, std::try_to_lock);
            if (lock.owns_lock() && !self->recordingEnabled() && self->m_pendingWrites == 0) {
                if (self->m_delayedPng && self->m_delayedPng->source && !self->m_delayedPng->source->isReady())
                    return 0; // wait another tick so WM_RENDERALLFORMATS never blocks under m_lifecycleMutex
                ::KillTimer(hwnd, kIdleTimer);
                ::SendMessageW(hwnd, WM_CLOSE, 0, 0);
            }
        }
        return 0;
    case kWriteMessage: {
        auto* job = reinterpret_cast<WriteJob*>(lParam);
        const auto sequence = self ? self->writeNow(job->data) : std::nullopt;
        if (job->done)
            job->done(sequence);
        delete job;
        if (self) {
            --self->m_pendingWrites;
            if (!self->recordingEnabled())
                ::SetTimer(hwnd, kIdleTimer, kIdleMs, nullptr);
        }
        return 0;
    }
    case kReadPlainTextMessage: {
        auto* job = reinterpret_cast<ReadPlainTextJob*>(lParam);
        const auto text = self ? self->readPlainTextNow() : std::nullopt;
        if (job->done)
            job->done(text);
        delete job;
        if (self) {
            --self->m_pendingWrites;
            if (!self->recordingEnabled())
                ::SetTimer(hwnd, kIdleTimer, kIdleMs, nullptr);
        }
        return 0;
    }
    case WM_RENDERFORMAT:
        if (self)
            self->renderDelayedFormat(static_cast<UINT>(wParam));
        return 0;
    case WM_RENDERALLFORMATS:
        if (self)
            self->renderAllDelayedFormats(hwnd);
        return 0;
    case WM_DESTROYCLIPBOARD:
        if (self)
            self->m_delayedPng.reset();
        return 0;
    case WM_CLOSE:
        if (self && self->m_listening.exchange(false))
            ::RemoveClipboardFormatListener(hwnd);
        if (self)
            self->m_window = nullptr;
        ::DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

QJsonObject ClipboardWatcher::diagnosticStatus() const
{
    const std::lock_guard lock(m_diagnosticsMutex);
    return {{u"running"_s, running()}, {u"listening"_s, listening()},
        {u"read_attempts"_s, m_readAttempts}, {u"max_read_records"_s, kMaxReadRecords},
        {u"max_formats_per_read"_s, kMaxDiagnosticFormats}, {u"recent_reads"_s, m_recentReads},
        {u"recent_writes"_s, m_recentWrites}};
}

bool ClipboardWatcher::openClipboard(DWORD* lastError, int* attempts, int maxWaitMs, HWND owner)
{
    // Another program may hold it for a moment (it is writing it, reading it
    // like us, or a remote-control client is syncing a screenshot; #768).
    const HWND target = owner ? owner : m_window.load();
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::milliseconds(std::max(0, maxWaitMs));
    int count = 0;
    for (;;) {
        ++count;
        if (attempts)
            *attempts = count;
        if (::OpenClipboard(target))
            return true;
        if (lastError)
            *lastError = ::GetLastError();
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
            return false;
        const int step = count <= 3 ? 10 : count <= 10 ? 30 : 50;
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        ::Sleep(static_cast<DWORD>(std::min<long long>(step, std::max<long long>(1, remaining))));
    }
}

QString ClipboardWatcher::programName(const std::wstring& path)
{
    if (path.empty())
        return {};
    if (const auto it = m_programNames.find(path); it != m_programNames.end())
        return it->second;
    QString name;
    DWORD ignored = 0;
    if (const DWORD size = ::GetFileVersionInfoSizeW(path.c_str(), &ignored); size > 0) {
        std::vector<char> info(size);
        struct Translation {
            WORD language;
            WORD codePage;
        };
        Translation* translations = nullptr;
        UINT length = 0;
        if (::GetFileVersionInfoW(path.c_str(), 0, size, info.data())
            && ::VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &length)
            && length >= sizeof(Translation)) {
            wchar_t key[64];
            ::swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", translations[0].language,
                translations[0].codePage);
            wchar_t* description = nullptr;
            if (::VerQueryValueW(info.data(), key, reinterpret_cast<void**>(&description), &length) && length > 1)
                name = programLabel(QString::fromWCharArray(description).trimmed(), [&] {
                    return m_callbacks.startMenuName ? m_callbacks.startMenuName(QString::fromStdWString(path)) : QString();
                });
        }
    }
    if (name.isEmpty())
        name = QFileInfo(QString::fromStdWString(path)).completeBaseName();
    m_programNames.emplace(path, name);
    return name;
}

void ClipboardWatcher::askAgain(std::chrono::steady_clock::duration took, QJsonObject& diagnostic)
{
    const bool again = m_asked < static_cast<int>(kAskAgainMs.size()) && took < kSlowRefusal;
    diagnostic[u"outcome"_s] = again ? u"not-given-asking-again"_s : u"not-given"_s;
    diagnostic[u"asked_again"_s] = m_asked;
    if (!again)
        return;
    m_lastSequence = 0; // still to be read
    ::SetTimer(m_window.load(), kReadTimer, kAskAgainMs[static_cast<std::size_t>(m_asked++)], nullptr);
}

void ClipboardWatcher::read()
{
    const DWORD sequence = ::GetClipboardSequenceNumber();
    if (sequence == m_lastSequence)
        return;
    QJsonObject diagnostic {{u"at"_s, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {u"sequence_before"_s, static_cast<qint64>(sequence)}, {u"retry"_s, m_readRetries},
        {u"outcome"_s, u"empty-or-unreadable"_s}};
    using Clock = std::chrono::steady_clock;
    using Microseconds = std::chrono::microseconds;
    QJsonArray slowReads;
    const auto timedRead = [&](QStringView stage, auto operation, UINT format = 0) {
        const auto started = Clock::now();
        auto value = operation();
        const auto elapsed = std::chrono::duration_cast<Microseconds>(Clock::now() - started);
        if (elapsed >= std::chrono::milliseconds(25)) {
            QJsonObject timing {{u"stage"_s, stage.toString()}, {u"elapsed_us"_s, qint64(elapsed.count())}};
            if (format)
                timing[u"format"_s] = static_cast<int>(format);
            slowReads.append(timing);
        }
        return value;
    };
    // Publish even on an early return. Snapshots take only this small mutex;
    // exporting never waits for clipboard rendering or image decoding.
    const auto publish = qScopeGuard([&] {
        if (!diagnostic.contains(u"sequence_after"_s))
            diagnostic[u"sequence_after"_s] = static_cast<qint64>(::GetClipboardSequenceNumber());
        if (!slowReads.isEmpty())
            diagnostic[u"slow_reads"_s] = slowReads;
        const std::lock_guard lock(m_diagnosticsMutex);
        ++m_readAttempts;
        // Repeated waits for the same copy do not push other reads out of the ring.
        const auto outcome = diagnostic.value(u"outcome"_s);
        if (!m_recentReads.isEmpty() && (outcome == u"open-failed"_s || outcome == u"borrow-pending"_s)) {
            const QJsonObject last = m_recentReads.last().toObject();
            if (last.value(u"outcome"_s) == outcome
                && last.value(u"sequence_before"_s) == diagnostic.value(u"sequence_before"_s)) {
                diagnostic[u"read_tries"_s] = last.value(u"read_tries"_s).toInt(1) + 1;
                m_recentReads.removeLast();
            }
        }
        if (m_recentReads.size() == kMaxReadRecords)
            m_recentReads.removeFirst();
        m_recentReads.append(std::move(diagnostic));
    });
    // A real copy can replace the borrowed data before selected_text finishes.
    // Revisit the current sequence once the borrow releases it.
    if (clipboard_borrow::active()) {
        diagnostic[u"outcome"_s] = u"borrow-pending"_s;
        ::SetTimer(m_window.load(), kReadTimer, 200, nullptr);
        return;
    }
    if (clipboard_borrow::borrowed(sequence)) {
        m_lastSequence = sequence;
        diagnostic[u"outcome"_s] = u"borrowed"_s;
        return;
    }
    Options options;
    {
        const std::lock_guard lock(m_mutex);
        options = m_options;
    }
    const Formats& f = formats();
    // Our own write, put back by another program (one that restores the
    // clipboard after using it). Our writes themselves are not read back.
    bool ours = ::IsClipboardFormatAvailable(f.ours);
    // The copy held back goes now, one way or the other: this is the next
    // change. Made by a program in the background, neither the one that made
    // that copy nor this one, it is a program putting back what it borrowed
    // the clipboard from (有道词典's 划词, which owns its write): that copy was
    // its, never the user's. Before the checks below: what it puts back may
    // be marked or excluded, or Win顺's own (a paste from the history).
    if (m_held) {
        const DWORD writer = windowProcess(::GetClipboardOwner());
        const bool putBack = writer != 0 && writer != m_held->writer && writer != ::GetCurrentProcessId()
            && writer != windowProcess(::GetForegroundWindow());
        diagnostic[u"held_copy"_s] = putBack ? u"dropped"_s : u"recorded"_s;
        releaseHeld(!putBack);
    }
    // Not for the history: passwords and the like. Known without opening
    // the clipboard, which would get in their way.
    // A live test's own copy (WINSHUN_TEST_NO_CLIP_HISTORY, --duplicates-check):
    // marked to stay out of Windows' history and of the Win顺 that runs, and
    // recorded here all the same, as the copy of a program that it stands for.
    bool testCopy = ::IsClipboardFormatAvailable(f.testCopy) && qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY");
    if (!ours
        && (!options.record
            || (!testCopy && (::IsClipboardFormatAvailable(f.excludeMonitoring) || ::IsClipboardFormatAvailable(f.viewerIgnore))))) {
        m_lastSequence = sequence;
        diagnostic[u"outcome"_s] = options.record ? u"monitoring-excluded"_s : u"disabled"_s;
        return;
    }
    diagnostic[u"owner_pid_before"_s] = static_cast<qint64>(windowProcess(::GetClipboardOwner()));
    // Where it came from: the clipboard's owner, else the program in front.
    // Known before opening the clipboard: a program on the "not recorded"
    // list has its clipboard left untouched, not opened, not even listed
    // (some programs paste their own data only while nobody else read it).
    DWORD pid = 0;
    if (const HWND owner = ::GetClipboardOwner())
        ::GetWindowThreadProcessId(owner, &pid);
    bool fromOwner = pid != 0;
    if (pid == 0) {
        if (const HWND foreground = ::GetForegroundWindow())
            ::GetWindowThreadProcessId(foreground, &pid);
    }
    std::wstring path = processPath(pid);
    QString sourceExe = executableName(path);
    if (!ours && options.excludedApps.contains(appName(sourceExe), Qt::CaseInsensitive)) {
        m_lastSequence = sequence;
        diagnostic.remove(u"owner_pid_before"_s);
        diagnostic[u"outcome"_s] = u"app-excluded"_s;
        return;
    }
    DWORD openError = ERROR_SUCCESS;
    int openAttempts = 0;
    const auto openStarted = Clock::now();
    const bool opened = openClipboard(&openError, &openAttempts);
    auto lockedAt = Clock::now();
    diagnostic[u"open_elapsed_us"_s] = qint64(std::chrono::duration_cast<Microseconds>(lockedAt - openStarted).count());
    diagnostic[u"open_attempts"_s] = openAttempts;
    diagnostic[u"last_open_error"_s] = static_cast<qint64>(openError);
    if (!opened) { // held by another program for long: try again in a moment
        diagnostic[u"outcome"_s] = u"open-failed"_s;
        const DWORD blocker = windowProcess(::GetOpenClipboardWindow());
        diagnostic[u"blocker_pid"_s] = static_cast<qint64>(blocker);
        diagnostic[u"blocker_exe"_s] = executableName(processPath(blocker));
        if (++m_readRetries <= 10)
            ::SetTimer(m_window.load(), kReadTimer, 200, nullptr);
        return;
    }
    m_readRetries = 0;
    const DWORD sequenceOpened = ::GetClipboardSequenceNumber();
    m_lastSequence = sequenceOpened;
    const bool initial = sequence == m_startSequence && sequenceOpened == m_startSequence;
    ClipboardLock lock(true);
    Clock::duration lockedFor {};
    diagnostic[u"sequence_opened"_s] = static_cast<qint64>(sequenceOpened);
    diagnostic[u"initial"_s] = initial;
    // Take the end sample before closing: later image conversion and callbacks
    // must not be mistaken for changes *during* a clipboard read. A changed
    // sequence can also be legitimate delayed rendering; do not discard it.
    const auto finishReading = [&] {
        const DWORD sequenceAfter = ::GetClipboardSequenceNumber();
        const HWND ownerAfter = ::GetClipboardOwner();
        diagnostic[u"sequence_after"_s] = static_cast<qint64>(sequenceAfter);
        diagnostic[u"owner_pid_after"_s] = static_cast<qint64>(windowProcess(ownerAfter));
        lockedFor += Clock::now() - lockedAt;
        diagnostic[u"lock_elapsed_us"_s] = qint64(std::chrono::duration_cast<Microseconds>(lockedFor).count());
        return std::pair{sequenceAfter, ownerAfter};
    };
    const auto finished = qScopeGuard([&] {
        if (lock.isOpen())
            finishReading();
    });
    // The clipboard may have changed during OpenClipboard retries (e.g. user switched to a
    // password manager): re-verify privacy flags and excluded apps under the lock before reading.
    if (sequenceOpened != sequence) {
        if (clipboard_borrow::active()) {
            m_lastSequence = 0;
            diagnostic[u"outcome"_s] = u"borrow-pending"_s;
            ::SetTimer(m_window.load(), kReadTimer, 200, nullptr);
            return;
        }
        if (clipboard_borrow::borrowed(sequenceOpened)) {
            diagnostic[u"outcome"_s] = u"borrowed"_s;
            return;
        }
        ours = ::IsClipboardFormatAvailable(f.ours);
        testCopy = ::IsClipboardFormatAvailable(f.testCopy) && qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY");
        if (!ours
            && (!options.record
                || (!testCopy && (::IsClipboardFormatAvailable(f.excludeMonitoring) || ::IsClipboardFormatAvailable(f.viewerIgnore))))) {
            diagnostic[u"outcome"_s] = options.record ? u"monitoring-excluded"_s : u"disabled"_s;
            return;
        }
        DWORD currentPid = 0;
        if (const HWND owner = ::GetClipboardOwner())
            ::GetWindowThreadProcessId(owner, &currentPid);
        fromOwner = currentPid != 0;
        if (currentPid == 0) {
            if (const HWND foreground = ::GetForegroundWindow())
                ::GetWindowThreadProcessId(foreground, &currentPid);
        }
        pid = currentPid;
        path = processPath(pid);
        sourceExe = executableName(path);
        if (!ours && options.excludedApps.contains(appName(sourceExe), Qt::CaseInsensitive)) {
            diagnostic.remove(u"owner_pid_before"_s);
            diagnostic[u"outcome"_s] = u"app-excluded"_s;
            return;
        }
    }
    if (ours) {
        const QByteArray id = readBytes(f.ours, 64);
        diagnostic[u"outcome"_s] = u"own-write"_s;
        finishReading();
        lock.close();
        qint64 value = 0;
        if (id.size() >= static_cast<qsizetype>(sizeof value))
            std::memcpy(&value, id.constData(), sizeof value);
        if (value > 0 && !initial && m_callbacks.reused)
            m_callbacks.reused(value);
        return;
    }
    if (::IsClipboardFormatAvailable(f.canIncludeInHistory)) {
        const QByteArray flag = readBytes(f.canIncludeInHistory, 64);
        DWORD value = 1;
        if (flag.size() >= static_cast<qsizetype>(sizeof value))
            std::memcpy(&value, flag.constData(), sizeof value);
        const bool remoteDesktop = value == 0 && fromOwner && isRemoteDesktop(sourceExe);
        if (remoteDesktop)
            diagnostic[u"remote_desktop"_s] = true;
        // Only a browser's: from another program the flag may well mark a password.
        const bool known = fromOwner && m_callbacks.isBrowser; // whose copy it is, and whether that is a browser
        const bool browser = known && m_callbacks.isBrowser(sourceExe);
        const bool privateWindow = value == 0 && options.privateWindows && browser && isFromPrivateWindow(f);
        if (privateWindow)
            diagnostic[u"private_window"_s] = true;
        // A page shown in a program built on Chromium (uTools' plugins, 官网
        // ebdf7a67): Chromium marks every copy made in a session it keeps in
        // memory only, as in a private window, though nobody asked for it. Its
        // page's formats tell it from a password a program marked itself, which
        // is bare words; a browser's private window stays the setting's.
        const bool appPage = value == 0 && known && !browser
            && (::IsClipboardFormatAvailable(f.chromiumPage) || ::IsClipboardFormatAvailable(f.chromiumFrame));
        if (appPage)
            diagnostic[u"app_page"_s] = true;
        if (value == 0 && !testCopy && !remoteDesktop && !privateWindow && !appPage) {
            diagnostic[u"outcome"_s] = u"history-excluded"_s;
            // This flag alone (a password manager's copy has the monitoring
            // one too and left above): who wrote the copy and with which
            // formats stays in the diagnostics, never the text. Without it a
            // report of copies missing from the history cannot say whose
            // marks they are (官网 ebdf7a67: uTools).
            bool formatsTruncated = false;
            DWORD formatsError = ERROR_SUCCESS;
            diagnostic[u"formats"_s] = diagnosticFormats(f, formatsTruncated, formatsError);
            diagnostic[u"formats_truncated"_s] = formatsTruncated;
            diagnostic[u"formats_error"_s] = static_cast<qint64>(formatsError);
            diagnostic[u"source_pid"_s] = static_cast<qint64>(pid);
            diagnostic[u"source_exe"_s] = sourceExe;
            return;
        }
    }

    bool formatsTruncated = false;
    DWORD formatsError = ERROR_SUCCESS;
    diagnostic[u"formats"_s] = diagnosticFormats(f, formatsTruncated, formatsError);
    diagnostic[u"formats_truncated"_s] = formatsTruncated;
    diagnostic[u"formats_error"_s] = static_cast<qint64>(formatsError);

    diagnostic[u"owner_pid_read"_s] = static_cast<qint64>(fromOwner ? pid : 0);
    diagnostic[u"foreground_fallback"_s] = !fromOwner;
    diagnostic[u"source_pid"_s] = static_cast<qint64>(pid);
    diagnostic[u"source_exe"_s] = sourceExe;

    ClipCapture capture;
    QList<ClipFormat> keptFormats;
    qint64 tooBig = 0;
    bool refused = false; // something offered was not given (delayed rendering)
    const bool hasText = ::IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE; // or ANSI text, which becomes it
    // A Word document selection can generate hundreds of MiB of RTF for only
    // a few words. Its advertised formats and text length do not reveal that,
    // so its RTF is read only once a look at the selection has found no
    // picture in it (wordHoldsNoPicture); otherwise it is kept as text.
    // Check the owner under the lock: it may have changed during OpenClipboard retries.
    const DWORD openedOwner = windowProcess(::GetClipboardOwner());
    const QString openedOwnerExe = openedOwner == pid ? sourceExe : executableName(processPath(openedOwner));
    QString syncDevice;
    if (openedOwnerExe.compare(u"WinShunSync.exe", Qt::CaseInsensitive) == 0) {
        const UINT format = ::RegisterClipboardFormatW(L"ShunSync.DeviceName");
        if (format && ::IsClipboardFormatAvailable(format)) {
            const QByteArray bytes = readBytes(format, 512);
            syncDevice = QString::fromUtf8(bytes.constData()).simplified().left(64);
        }
    }
    const bool wordDocument = hasText && openedOwnerExe.compare(u"WINWORD.EXE", Qt::CaseInsensitive) == 0
        && !::IsClipboardFormatAvailable(f.mathMl);
    if (wordDocument)
        diagnostic[u"word_plain_text"_s] = true;
    bool readRichFormats = !wordDocument;
    QString temporaryFile; // the one file copied, when it may be gone soon
    if (::IsClipboardFormatAvailable(CF_HDROP)) {
        const QStringList files = timedRead(u"file_list", [&] { return readFiles(&refused); }, CF_HDROP);
        if (options.images && files.size() == 1 && !::IsClipboardFormatAvailable(f.shellItems) && isTemporaryFile(files.front()))
            temporaryFile = files.front();
        if (!files.isEmpty()) {
            capture.kind = ClipKind::Files;
            capture.text = files.join(u'\n');
        }
    }
    if (capture.text.isEmpty() && hasText) {
        QJsonObject metadata;
        QString text = timedRead(u"unicode_text", [&] { return readText(&tooBig, metadata, &refused); }, CF_UNICODETEXT);
        diagnostic[u"unicode_text"_s] = metadata;
        readRichFormats = readRichFormats && text.size() <= kFormattedUpTo;
        // Word's RTF of a small selection without a picture (GitHub #729): a
        // table pastes back as a table, words as they looked. A table's HTML
        // too, where Word gives it: PowerPoint makes a table of that alone, a
        // text box of the RTF, in whatever order they come (measured,
        // 2026-12-17). Not every Word does: one 16.0 refused it every time,
        // in some 8 ms. The pictures and objects of Word's other formats stay
        // unread (readRichFormats).
        QByteArray wordRtf;
        QByteArray wordHtml;
        if (wordDocument && text.size() <= kWordFormattedUpTo && !hasPicturePlaceholder(text)
            && ::IsClipboardFormatAvailable(f.rtf)
            && timedRead(u"word_pictures", [&] { return wordHoldsNoPicture(f); }, f.native)) {
            wordRtf = withoutTrailingNuls(timedRead(u"rtf", [&] { return readBytes(f.rtf, kMaxFormatBytes); }, f.rtf));
            diagnostic[u"word_plain_text"_s] = wordRtf.isEmpty();
            if (wordRtf.contains("\\trowd") && ::IsClipboardFormatAvailable(f.html))
                wordHtml = withoutTrailingNuls(timedRead(u"html", [&] { return readBytes(f.html, kMaxFormatBytes); }, f.html));
        }
        // A table with every cell empty has only tabs and line ends for its
        // text: kept, when Word's RTF says it is a table.
        const bool blankTable = text.trimmed().isEmpty() && wordRtf.contains("\\trowd");
        if (!text.trimmed().isEmpty() || blankTable) {
            capture.kind = kindOfText(text);
            capture.text = std::move(text);
            capture.rtf = std::move(wordRtf);
            capture.html = std::move(wordHtml);
            if (readRichFormats) {
                if (::IsClipboardFormatAvailable(f.html))
                    capture.html = withoutTrailingNuls(timedRead(u"html", [&] { return readBytes(f.html, kMaxFormatBytes); }, f.html));
                if (::IsClipboardFormatAvailable(f.rtf))
                    capture.rtf = withoutTrailingNuls(timedRead(u"rtf", [&] { return readBytes(f.rtf, kMaxFormatBytes); }, f.rtf));
                if (::IsClipboardFormatAvailable(f.wpsDocument) || ::IsClipboardFormatAvailable(f.mathMl)
                    || ::IsClipboardFormatAvailable(f.chromiumData) || ::IsClipboardFormatAvailable(f.firefoxData))
                    keptFormats = timedRead(u"document_formats", [] { return readKeptFormats(documentFormatName); });
                else if (options.images && capture.text.size() <= kLookUpTo
                    && options.copiesAsPicture.contains(appName(openedOwnerExe), Qt::CaseInsensitive))
                    keptFormats = timedRead(u"picture_formats", [] { return readKeptFormats(pictureFormatName); });
            }
        }
    }
    // No text at all, only HTML: PowerPoint's table cells, or a whole table of
    // its (GitHub #711). Recorded by its words, as a table copy from Excel is;
    // PowerPoint's table with every cell empty too (GitHub #729), its text the
    // cells' tabs. HTML round a picture (a browser's "copy image") stays the
    // picture.
    if (capture.text.isEmpty() && !hasText && ::IsClipboardFormatAvailable(f.html)) {
        QByteArray html = withoutTrailingNuls(
            timedRead(u"html", [&] { return readBytes(f.html, kMaxWordsFromHtml, nullptr, &refused); }, f.html));
        bool table = false;
        QString words = timedRead(u"html_words", [&] { return htmlWords(html, table); });
        const bool pictured = ::IsClipboardFormatAvailable(CF_ENHMETAFILE)
            || std::ranges::any_of(imageFormats(), [](UINT format) { return ::IsClipboardFormatAvailable(format) != FALSE; });
        const bool officeTable = table && ::IsClipboardFormatAvailable(f.officeTable);
        if (officeTable || (!words.trimmed().isEmpty() && (table || !pictured))) {
            if (words.isEmpty())
                words = u" "_s; // one empty cell: still an entry
            diagnostic[u"words_from_html"_s] = true;
            capture.kind = kindOfText(words);
            capture.text = std::move(words);
            if (capture.text.size() <= kFormattedUpTo) {
                capture.html = std::move(html);
                keptFormats = timedRead(u"document_formats", [] { return readKeptFormats(documentFormatName); });
            }
        }
    }
    // An equation or an embedded object: its own formats too, to paste it
    // back from (pictures are what the history lists it by).
    QList<ClipFormat> object;
    if (capture.kind != ClipKind::Files && readRichFormats && tooBig == 0 && options.images && isObject(f))
        object = timedRead(u"object_formats", [] { return readKeptFormats(objectFormatName); });
    // Text with a formula or a picture in it (GitHub #367): what the program
    // draws of it (WPS and Word give a metafile of what was copied, which
    // they draw only when asked), for a picture of how it looked. Its words
    // read "a+bc" for a fraction, and a formula WPS gives only as a picture.
    QByteArray lookBits;
    if (readRichFormats && object.isEmpty() && capture.kind != ClipKind::Files && !capture.text.isEmpty() && tooBig == 0 && options.images
        && capture.text.size() <= kLookUpTo && formattedHasPictures(capture.rtf, capture.html)
        && ::IsClipboardFormatAvailable(CF_ENHMETAFILE)) {
        const auto emf = std::ranges::find(keptFormats, u"CF_ENHMETAFILE"_s, &ClipFormat::name);
        if (emf == keptFormats.cend()) {
            bool lookTooBig = false;
            lookBits = timedRead(u"metafile", [&] { return metafileBits(kMaxLookBytes, &lookTooBig); }, CF_ENHMETAFILE);
        } else if (emf->data.size() <= qsizetype(kMaxLookBytes)) {
            lookBits = emf->data;
        }
        diagnostic[u"look_bytes"_s] = static_cast<qint64>(lookBits.size());
    }
    // A picture only when there is no text (or it is an equation): Excel and
    // Word offer a picture of what was copied as well, which they draw only
    // when asked for it.
    DecodedClipImage picture;
    bool imageTooBig = false;
    const bool wantPicture = (capture.text.isEmpty() || !object.isEmpty()) && readRichFormats && tooBig == 0 && options.images;
    if (wantPicture && object.isEmpty() && oleclipboard::owned()) {
        // A picture copied alone through OLE: asked of the program, the
        // clipboard closed (GitHub #538, readOlePicture). Replaced before it
        // was read, it is not this copy's; the copy that replaced it is read
        // next.
        finishReading();
        lock.close();
        OlePicture read = timedRead(u"ole_image", [&] { return readOlePicture(sequence, diagnostic); });
        if (read.timedOut)
            diagnostic[u"ole_timed_out"_s] = true;
        if (read.replaced) {
            diagnostic[u"outcome"_s] = u"replaced-while-read"_s;
            return;
        }
        picture = std::move(read.image);
        imageTooBig = read.tooBig;
    } else if (wantPicture) {
        const QList<UINT>& candidates = imageFormats();
        SIZE_T remaining = kMaxImageBytes;
        for (auto candidate = candidates.cbegin(); candidate != candidates.cend(); ++candidate) {
            const UINT format = *candidate;
            if (!::IsClipboardFormatAvailable(format))
                continue;
            QByteArray bytes = timedRead(u"image", [&] { return readBytes(format, remaining, &imageTooBig, &refused); }, format);
            if (bytes.isEmpty())
                continue;
            remaining -= static_cast<SIZE_T>(bytes.size());
            // Decode our copy outside the lock. Most copies have several image
            // formats, and asking for a fallback may make the owner draw it.
            const auto [imageSequence, imageOwner] = finishReading();
            lock.close();
            picture = decodedImage(format, std::move(bytes));
            imageTooBig = imageTooBig || picture.tooBig;
            if (!picture.firstFrame.isNull() || remaining == 0 || candidate + 1 == candidates.cend()
                || !lock.reopenIfCurrent(m_window.load(), imageSequence, imageOwner))
                break;
            lockedAt = Clock::now();
        }
    }
    if (lock.isOpen()) {
        finishReading();
        lock.close();
    }
    if (!temporaryFile.isEmpty()) {
        // A program's picture handed over as a temporary file (WeChat's from an
        // article, 官网 b5f94529): kept itself, for the file goes with the
        // program and the entry would only say it is missing.
        picture = pictureInFile(temporaryFile);
        diagnostic[u"temporary_file"_s] = picture.firstFrame.isNull() ? u"kept-as-file"_s : u"kept-as-picture"_s;
        if (picture.firstFrame.isNull())
            picture = {};
        else
            capture.text.clear();
    }
    if (!object.isEmpty()) {
        // Listed by the picture it came with, else by its metafile drawn
        // (Word gives an equation no other); pasted from its formats. With
        // no picture to show, it is kept as it would be without them.
        if (picture.firstFrame.isNull()) {
            const auto metafile = std::ranges::find(object, u"CF_ENHMETAFILE"_s, &ClipFormat::name);
            if (metafile != object.cend())
                picture = encodeClipImage(imageFromEmf(metafile->data));
        }
        if (!picture.firstFrame.isNull()) {
            imageTooBig = false;
            // Its text stays (Word's linear form of an equation): the search
            // finds it by that, Shift+Enter pastes it. HTML and RTF are
            // among its formats.
            capture.html.clear();
            capture.rtf.clear();
            keptFormats = std::move(object);
        } else {
            imageTooBig = imageTooBig && capture.text.isEmpty(); // else its text, as before
        }
    }
    // Packing the bitmap can copy many MiB. The clipboard is closed by now.
    capture.formats = packClipFormats(keptFormats);
    if (!lookBits.isEmpty()) {
        // Drawn whole or not at all: a picture shrunk to fit would be too
        // small to read. PNG, as the history keeps pictures.
        if (const QImage look = imageFromEmf(lookBits, kClipLookScale, true); !look.isNull()) {
            QBuffer buffer(&capture.look);
            if (buffer.open(QIODevice::WriteOnly) && look.save(&buffer, "PNG")) {
                capture.width = look.width();
                capture.height = look.height();
            } else {
                capture.look.clear();
            }
        }
        diagnostic[u"look"_s] = !capture.look.isEmpty();
    }
    if (tooBig > 0 || (picture.firstFrame.isNull() && (imageTooBig || picture.tooBig))) {
        diagnostic[u"outcome"_s] = u"too-big"_s;
        if (m_callbacks.skippedTooBig)
            m_callbacks.skippedTooBig(tooBig);
        return;
    }
    if (!picture.firstFrame.isNull()) {
        capture.kind = ClipKind::Image;
        capture.width = picture.firstFrame.width();
        capture.height = picture.firstFrame.height();
        capture.hash = std::move(picture.hash);
        capture.imageFormat = picture.format;
        capture.animated = picture.animated;
        capture.imageData = std::move(picture.data);
    }
    if (capture.text.isEmpty() && capture.imageData.isEmpty()) {
        // Offered and not given: a copy from another computer whose data has
        // not come over yet (Remote Desktop fetches it when asked), or asked
        // while another program asks (GitHub #694).
        if (refused)
            askAgain(Clock::now() - openStarted, diagnostic);
        return;
    }
    const bool plainText = capture.imageData.isEmpty() && capture.kind != ClipKind::Image && capture.kind != ClipKind::Files;
    // A remote-desktop clipboard sync (NetEase UU Remote, GitHub #181) puts
    // the text back a moment after a copy, garbled: the ANSI bytes read as
    // UTF-16. The clipboard is left as it is (rewriting it would fight the
    // sync); the garbled copy is just not recorded.
    if (plainText && !m_lastText.isEmpty() && std::chrono::steady_clock::now() - m_lastTextAt <= kMisreadWindow
        && isAnsiMisread(capture.text, m_lastText)) {
        diagnostic[u"outcome"_s] = u"ansi-misread-skipped"_s;
        return;
    }
    if (plainText) {
        m_lastText = capture.text.size() <= kMaxMisreadChars ? capture.text : QString();
        m_lastTextAt = std::chrono::steady_clock::now();
    }
    if (capture.hash.isEmpty()) // here, not on the GUI thread: megabytes of text take a while
        capture.hash = clipHash(capture.kind, capture.text);
    capture.sourcePath = QString::fromStdWString(path);
    capture.source = syncDevice.isEmpty() ? programName(path) : u"Win顺 · "_s + syncDevice;
    capture.initial = initial;
    if (!hasText && !initial) { // perhaps 有道词典's (see the class)
        diagnostic[u"outcome"_s] = u"held"_s;
        m_held = Held {std::move(capture), pid};
        ::SetTimer(m_window.load(), kHoldTimer, kHoldMs, nullptr);
        return;
    }
    diagnostic[u"outcome"_s] = u"captured"_s;
    if (m_callbacks.captured)
        m_callbacks.captured(std::move(capture));
}

void ClipboardWatcher::renderDelayedFormat(UINT format)
{
    if (!m_delayedPng)
        return;
    const Formats& f = formats();
    bool* pending = format == f.png ? &m_delayedPng->pngPending
        : format == f.pngMime       ? &m_delayedPng->pngMimePending
                                    : nullptr;
    if (!pending)
        return;
    const QByteArray png = m_delayedPng->source ? m_delayedPng->source->wait() : QByteArray();
    *pending = false;
    if (!png.isEmpty()) {
        if (const HGLOBAL handle = globalCopy(png.constData(), static_cast<std::size_t>(png.size()))) {
            if (!::SetClipboardData(format, handle))
                ::GlobalFree(handle);
        }
    }
    if (!m_delayedPng->pngPending && !m_delayedPng->pngMimePending)
        m_delayedPng.reset();
}

void ClipboardWatcher::renderAllDelayedFormats(HWND hwnd)
{
    if (!m_delayedPng)
        return;
    const DelayedPngOffer offer = std::move(*m_delayedPng);
    m_delayedPng.reset();
    if (!offer.pngPending && !offer.pngMimePending)
        return;
    const QByteArray png = offer.source ? offer.source->wait() : QByteArray();
    if (png.isEmpty())
        return;
    if (!openClipboard(nullptr, nullptr, kWriteOpenWaitMs, hwnd))
        return;
    const auto close = qScopeGuard([] { ::CloseClipboard(); });
    if (::GetClipboardOwner() != hwnd)
        return;
    const Formats& f = formats();
    for (const auto& [format, pending] : std::array {std::pair {f.png, offer.pngPending}, std::pair {f.pngMime, offer.pngMimePending}}) {
        if (!pending)
            continue;
        if (const HGLOBAL handle = globalCopy(png.constData(), static_cast<std::size_t>(png.size()))) {
            if (!::SetClipboardData(format, handle))
                ::GlobalFree(handle);
        }
    }
}

std::optional<DWORD> ClipboardWatcher::writeNow(const ClipWrite& data)
{
    if (data.empty())
        return std::nullopt; // an empty request must never erase the user's clipboard
    // A copy held back was the user's (it is the user pasting now), and goes
    // in first: what is pasted is the newer, and moves above it. This write is
    // never read back to release it.
    releaseHeld(true);
    const Formats& f = formats();
    std::vector<std::pair<UINT, HANDLE>> items; // memory, a metafile for CF_ENHMETAFILE, or nullptr for delayed rendering
    const auto add = [&](UINT format, const void* bytes, std::size_t size) {
        if (const HGLOBAL handle = globalCopy(bytes, size))
            items.emplace_back(format, handle);
    };
    const auto release = [](UINT format, HANDLE handle) {
        if (!handle)
            return;
        if (format == CF_ENHMETAFILE)
            ::DeleteEnhMetaFile(static_cast<HENHMETAFILE>(handle));
        else
            ::GlobalFree(handle);
    };
    const auto fail = [&]() -> std::optional<DWORD> {
        for (const auto& [format, handle] : items)
            release(format, handle);
        return std::nullopt;
    };
    // An equation's or an embedded object's own formats first, as the
    // program that copied it put them: Word and WPS paste it from them, the
    // picture after them is for the rest. So too WPS's own copy of text,
    // before the text, RTF and HTML everything else pastes.
    for (const ClipFormat& format : unpackClipFormats(data.formats)) {
        if (format.name == u"CF_ENHMETAFILE"_s) {
            if (const HENHMETAFILE emf = ::SetEnhMetaFileBits(static_cast<UINT>(format.data.size()),
                    reinterpret_cast<const BYTE*>(format.data.constData())))
                items.emplace_back(CF_ENHMETAFILE, emf);
        } else if (const UINT id = formatId(format.name)) {
            add(id, format.data.constData(), static_cast<std::size_t>(format.data.size()));
        }
    }
    if (!data.text.isEmpty())
        add(CF_UNICODETEXT, data.text.utf16(), (static_cast<std::size_t>(data.text.size()) + 1) * sizeof(char16_t));
    if (!data.html.isEmpty()) {
        const QByteArray html = data.html + '\0';
        add(f.html, html.constData(), static_cast<std::size_t>(html.size()));
    }
    if (!data.rtf.isEmpty()) {
        const QByteArray rtf = data.rtf + '\0';
        add(f.rtf, rtf.constData(), static_cast<std::size_t>(rtf.size()));
    }
    if (!data.files.isEmpty()) {
        std::wstring list;
        for (const QString& file : data.files) {
            list += file.toStdWString();
            list += L'\0';
        }
        list += L'\0';
        QByteArray drop(sizeof(DROPFILES), '\0');
        auto* header = reinterpret_cast<DROPFILES*>(drop.data());
        header->pFiles = sizeof(DROPFILES);
        header->fWide = TRUE;
        drop.append(reinterpret_cast<const char*>(list.data()), static_cast<qsizetype>(list.size() * sizeof(wchar_t)));
        add(CF_HDROP, drop.constData(), static_cast<std::size_t>(drop.size()));
        const DWORD effect = DROPEFFECT_COPY; // pasting from the history never moves files
        add(f.dropEffect, &effect, sizeof effect);
    }
    std::optional<DelayedPngOffer> pendingDelayedPng;
    const bool delayedImage = data.delayedPng && !data.image.isNull() && data.imageData.isEmpty() && data.imagePath.isEmpty();
    if (delayedImage || !data.imagePath.isEmpty() || !data.imageData.isEmpty()) {
        QImage firstFrame;
        if (delayedImage) {
            firstFrame = data.image;
            // Advertise PNG / image/png via Win32 delayed rendering while CF_DIB and
            // CF_DIBV5 land immediately below, so pastes never wait for PNG compression.
            items.emplace_back(f.png, nullptr);
            items.emplace_back(f.pngMime, nullptr);
            pendingDelayedPng = DelayedPngOffer {data.delayedPng, true, true};
        } else {
            DecodedClipImage picture;
            if (!data.image.isNull() && !data.imageData.isEmpty()) { // a PNG and its pixels, both in hand
                picture.data = data.imageData;
                picture.firstFrame = data.image;
            } else {
                QByteArray encoded = data.imageData;
                if (encoded.isEmpty()) {
                    QFile file(data.imagePath);
                    if (!file.open(QIODevice::ReadOnly) || file.size() > kClipMaxImageBytes)
                        return fail();
                    encoded = file.readAll();
                }
                picture = decodeClipImage(std::move(encoded), false);
            }
            if (picture.firstFrame.isNull())
                return fail();
            // Original formats precede the still fallback so capable targets
            // receive all frames. Simpler editors can still paste the first frame.
            if (picture.format != ClipImageFormat::Png) {
                for (const ClipImageOffer& offer : clipImageOffers()) {
                    if (offer.format != picture.format)
                        continue;
                    const QString name = offer.name.toString();
                    add(::RegisterClipboardFormatW(qUtf16Printable(name)), picture.data.constData(),
                        static_cast<std::size_t>(picture.data.size()));
                }
            }
            const QByteArray png = picture.format == ClipImageFormat::Png ? picture.data : encodeClipImage(picture.firstFrame).data;
            if (png.isEmpty())
                return fail();
            add(f.png, png.constData(), static_cast<std::size_t>(png.size()));
            add(f.pngMime, png.constData(), static_cast<std::size_t>(png.size()));
            firstFrame = std::move(picture.firstFrame);
        }
        // Not copied where its rows can be written as they are.
        const QImage image = dibRowsReady(firstFrame) ? firstFrame : firstFrame.convertToFormat(QImage::Format_ARGB32);
        const auto addDib = [&](UINT format, const void* header, std::size_t headerSize) {
            if (const HGLOBAL handle = globalDib(static_cast<const BITMAPINFOHEADER*>(header), headerSize, image))
                items.emplace_back(format, handle);
        };
        // CF_DIB, 24 bits a pixel: no fourth byte for a program to save into a
        // .bmp that a viewer takes for transparency (GitHub #497) ...
        BITMAPINFOHEADER info {sizeof(BITMAPINFOHEADER)};
        info.biWidth = image.width();
        info.biHeight = image.height(); // bottom-up
        info.biPlanes = 1;
        info.biBitCount = 24;
        info.biCompression = BI_RGB;
        info.biSizeImage = static_cast<DWORD>(dib24RowsSize(image));
        addDib(CF_DIB, &info, sizeof info);
        // ... and CF_DIBV5 with its alpha, for those that read transparency.
        // Windows makes CF_BITMAP from this one when both are there, so a
        // program reading that at 32 bits gets opaque pixels too.
        BITMAPV5HEADER v5 {sizeof(BITMAPV5HEADER)};
        v5.bV5Width = image.width();
        v5.bV5Height = image.height();
        v5.bV5Planes = 1;
        v5.bV5BitCount = 32;
        v5.bV5Compression = BI_BITFIELDS;
        v5.bV5SizeImage = static_cast<DWORD>(dibRowsSize(image));
        v5.bV5RedMask = 0x00FF0000;
        v5.bV5GreenMask = 0x0000FF00;
        v5.bV5BlueMask = 0x000000FF;
        v5.bV5AlphaMask = 0xFF000000;
        v5.bV5CSType = LCS_sRGB;
        v5.bV5Intent = LCS_GM_IMAGES;
        addDib(CF_DIBV5, &v5, sizeof v5);
    }
    // WINSHUN_TEST_NO_CLIP_HISTORY (live tests): Windows' own history (25 items,
    // the oldest pushed out by every copy) and our watcher leave this copy alone.
    if (qEnvironmentVariableIsSet("WINSHUN_TEST_NO_CLIP_HISTORY")) {
        const DWORD zero = 0;
        add(::RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing"), &zero, sizeof zero);
        add(::RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"), &zero, sizeof zero);
    }
    // Ours: its entry moves up instead of being added again (none for a
    // joined paste, which is not recorded).
    const qint64 id = data.id;
    add(f.ours, &id, sizeof id);
    if (!data.imageOrigin.isEmpty()) {
        const QByteArray origin = data.imageOrigin.toUtf8() + '\0';
        add(::RegisterClipboardFormatW(kImageOriginFormat), origin.constData(), static_cast<std::size_t>(origin.size()));
    }

    if (items.size() <= 1)
        return fail();

    using Clock = std::chrono::steady_clock;
    DWORD openError = ERROR_SUCCESS;
    int openAttempts = 0;
    const auto openStarted = Clock::now();
    const bool opened = openClipboard(&openError, &openAttempts, kWriteOpenWaitMs);
    const qint64 openElapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - openStarted).count();
    const auto recordWriteDiagnostic = [&](QStringView outcome, DWORD blockerPid, const QString& blockerExe, DWORD errorCode) {
        QJsonObject entry {
            {u"at"_s, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {u"outcome"_s, outcome.toString()},
            {u"open_attempts"_s, openAttempts},
            {u"open_elapsed_us"_s, openElapsedUs},
            {u"last_open_error"_s, static_cast<qint64>(errorCode)},
        };
        if (blockerPid)
            entry[u"blocker_pid"_s] = static_cast<qint64>(blockerPid);
        if (!blockerExe.isEmpty())
            entry[u"blocker_exe"_s] = blockerExe;
        const std::lock_guard lock(m_diagnosticsMutex);
        if (m_recentWrites.size() == kMaxReadRecords)
            m_recentWrites.removeFirst();
        m_recentWrites.append(std::move(entry));
    };
    if (!opened) {
        const DWORD blocker = windowProcess(::GetOpenClipboardWindow());
        const QString blockerExe = executableName(processPath(blocker));
        recordWriteDiagnostic(u"open-failed", blocker, blockerExe, openError);
        qWarning().noquote() << u"Clipboard write: OpenClipboard failed after %1 attempts (%2 ms, error %3, held by %4 pid %5)"_s
                                    .arg(openAttempts)
                                    .arg(openElapsedUs / 1000)
                                    .arg(openError)
                                    .arg(blockerExe.isEmpty() ? u"unknown"_s : blockerExe)
                                    .arg(blocker);
        return fail();
    }
    if (openAttempts > 1)
        recordWriteDiagnostic(u"opened-after-retry", 0, {}, openError);
    if (!::EmptyClipboard()) {
        const DWORD emptyError = ::GetLastError();
        ::CloseClipboard();
        recordWriteDiagnostic(u"empty-failed", 0, {}, emptyError);
        qWarning().noquote() << u"Clipboard write: EmptyClipboard failed (error %1)"_s.arg(emptyError);
        return fail();
    }
    bool ok = true;
    for (const auto& [format, handle] : items) {
        if (!handle) {
            // SetClipboardData(format, nullptr) returns nullptr on success too;
            // Win32 reports failure via GetLastError() != ERROR_SUCCESS.
            ::SetLastError(ERROR_SUCCESS);
            if (!::SetClipboardData(format, nullptr) && ::GetLastError() != ERROR_SUCCESS)
                ok = false;
            continue;
        }
        if (!::SetClipboardData(format, handle)) { // the clipboard owns it once this works
            release(format, handle);
            ok = false;
        }
    }
    if (ok && pendingDelayedPng)
        m_delayedPng = std::move(pendingDelayedPng);
    const DWORD lockedSequence = ::GetClipboardSequenceNumber();
    ::CloseClipboard();
    // Windows can advance the sequence when CloseClipboard adds synthesized
    // formats. Accept its final number only while this writer is still the
    // owner; replacing the clipboard after the close has a different owner.
    const DWORD closedSequence = ::GetClipboardSequenceNumber();
    const DWORD written = ::GetClipboardOwner() == m_window.load() ? closedSequence : lockedSequence;
    m_lastSequence = written;
    if (ok && !data.text.isEmpty() && data.files.isEmpty() && data.imagePath.isEmpty() && data.imageData.isEmpty()) {
        // A sync garbles a paste from the history too (GitHub #181).
        m_lastText = data.text.size() <= kMaxMisreadChars ? data.text : QString();
        m_lastTextAt = std::chrono::steady_clock::now();
    }
    if (ok && id > 0 && m_callbacks.reused)
        m_callbacks.reused(id);
    return ok ? std::optional{written} : std::nullopt;
}

} // namespace ws
