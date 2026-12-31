#include "FilePreview.h"

#include "ArchiveTree.h"
#include "Catalog.h"
#include "DiagnosticLog.h"
#include "DocExtractor.h"
#include "Documents.h"
#include "SyntaxSpans.h"
#include "MarkdownPreview.h"
#include "SystemTheme.h"
#include "UiSize.h"

#include "FileIconProvider.h"
#include "ThumbnailProvider.h"
#include "PictureFile.h"
#include "Query.h"
#include "FileText.h"
#include "ShellDisplayName.h"
#include "platform/ComWorker.h"
#include "platform/ExternalPreview.h"
#include "platform/FileTypeName.h"
#include "platform/Integrity.h"
#include "platform/JumpTargets.h"
#include "platform/PreviewHost.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"
#include "VideoView.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QClipboard>
#include <QGuiApplication>
#include <QLocale>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QScreen>
#include <QStyleHints>
#include <QTransform>
#include <QtMath>

#include <windows.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>
#include <utility>

using Microsoft::WRL::ComPtr;
using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr std::size_t kTextBytes = 1u << 20; // the start of a text file shown: 1 MB
constexpr qsizetype kPieceChars = 2000; // a longer line goes in pieces (one row of the list each)
constexpr int kLargestPicture = 4096; // pixels on the longer side; larger ones are scaled down as decoded
constexpr qint64 kArchivePicturePixels = 250'000'000; // a picture inside an archive larger than this is not decoded (a bomb)
constexpr int kThumbnailPx = 512;
constexpr int kFolderItemsCounted = 10000;
// How long a followed row (the pointer on it, the arrow keys on it) stays
// before a preview handler starts on its file: with the launcher's own 200 ms
// for the pointer (Main.qml), Windows' hover time. The window shows the
// file's thumbnail meanwhile (apply).
constexpr std::chrono::milliseconds kFollowedHandlerWait {200};
// Reading a file (GitHub #307). Still Loading after kSlow: the window says
// so; after kStalled: it says the file's place may not be answering, and the
// log tells where the reading stands. A thread kept by one file for kKept is
// left to it, and the next file is read on another, kLanes at the most.
constexpr std::chrono::milliseconds kSlow {250};
constexpr std::chrono::milliseconds kStalled {5000};
constexpr std::chrono::milliseconds kKept {2000};
constexpr std::chrono::milliseconds kRevealWait {300}; // fallback if no frameSwapped arrives (GitHub #844)
constexpr std::size_t kLanes = 4;

qint64 steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::mutex g_readProbeMutex;
std::function<void(const QString&)> g_readProbe; // FilePreview::setReadProbe

constexpr std::size_t kMaxRecordedFailures = 16;
std::mutex g_failuresMutex;
std::deque<QJsonObject> g_recentFailures;
qint64 g_failureCount = 0;
std::deque<QJsonObject> g_recentFallbacks;
qint64 g_fallbackCount = 0;

void recordPreviewFailure(const PreviewHost::Failure& failure, const PreviewHost::HandlerInfo& info, bool elevated,
    std::optional<bool> tableFallback)
{
    QJsonObject event = PreviewHost::failureJson(failure, info, elevated);
    if (tableFallback)
        event[u"table_fallback"_s] = *tableFallback;
    diagnostics::record(u"preview-handler-failed"_s, event);
    event[u"at"_s] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    std::lock_guard lock(g_failuresMutex);
    ++g_failureCount;
    if (g_recentFailures.size() >= kMaxRecordedFailures)
        g_recentFailures.pop_front();
    g_recentFailures.push_back(std::move(event));
}

void recordPreviewFallback(const QString& path, const QUuid& primary, const QUuid& alternate, bool elevated)
{
    const PreviewHost::HandlerInfo altInfo = PreviewHost::inspect(path, alternate, false);
    const QString ext = altInfo.extension.isEmpty() ? u"?"_s : altInfo.extension;
    const QString serverLabel = altInfo.server.isEmpty() ? u"unknown"_s : altInfo.server;
    qInfo("Preview: switched %s preview handler from %s to %s (%s)", qUtf8Printable(ext),
        qUtf8Printable(primary.toString(QUuid::WithBraces)), qUtf8Printable(alternate.toString(QUuid::WithBraces)),
        qUtf8Printable(serverLabel));
    QJsonObject event {
        {u"ext"_s, altInfo.extension},
        {u"from_clsid"_s, primary.toString(QUuid::WithBraces)},
        {u"to_clsid"_s, alternate.toString(QUuid::WithBraces)},
        {u"elevated"_s, elevated},
    };
    if (!altInfo.name.isEmpty())
        event[u"to_name"_s] = altInfo.name;
    if (!altInfo.server.isEmpty())
        event[u"to_server"_s] = altInfo.server;
    diagnostics::record(u"preview-handler-fallback"_s, event);
    event[u"at"_s] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    std::lock_guard lock(g_failuresMutex);
    ++g_fallbackCount;
    if (g_recentFallbacks.size() >= kMaxRecordedFailures)
        g_recentFallbacks.pop_front();
    g_recentFallbacks.push_back(std::move(event));
}

// Kinds Windows Imaging Component reads, with the codecs it comes with or a
// common add-on (HEIF, WebP, AVIF, RAW image extensions from the Store).
bool isPicture(const QString& suffix)
{
    static const QStringList kTypes {u"jpg"_s, u"jpeg"_s, u"jpe"_s, u"jfif"_s, u"png"_s, u"gif"_s, u"bmp"_s, u"dib"_s,
        u"tif"_s, u"tiff"_s, u"ico"_s, u"webp"_s, u"heic"_s, u"heif"_s, u"avif"_s, u"jxl"_s, u"jxr"_s, u"wdp"_s, u"hdp"_s,
        u"dds"_s, u"dng"_s, u"cr2"_s, u"cr3"_s, u"nef"_s, u"arw"_s, u"orf"_s, u"rw2"_s, u"raf"_s};
    return kTypes.contains(suffix);
}

QPointer<plugin::Catalog> designCatalog; // GUI thread only, never held by a preview worker

// Drawings and layered pictures no codec of Windows reads (GitHub #297):
// drawn in the document reader's process (DocExtractor::renderFile), an
// Illustrator file by its PDF part, a Photoshop one by its flattened picture.
bool isDrawn(const QString& suffix)
{
    return suffix == u"ai" || suffix == u"psd" || suffix == u"psb";
}

// What is inside an archive is listed (GitHub #739) in the document reader's
// process (DocExtractor::listArchive), by the kinds libarchive reads there; a
// file of any of these that is not one (a text called .zip) is told by its bytes.
bool isArchive(const QString& suffix)
{
    static const QStringList kTypes {u"zip"_s, u"7z"_s, u"rar"_s, u"tar"_s, u"tgz"_s, u"gz"_s, u"xz"_s, u"txz"_s, u"lzma"_s,
        u"cab"_s, u"iso"_s, u"lzh"_s, u"lha"_s, u"cpio"_s,
        // zip files by another name
        u"jar"_s, u"war"_s, u"apk"_s, u"aab"_s, u"xpi"_s, u"vsix"_s, u"nupkg"_s, u"whl"_s};
    return kTypes.contains(suffix);
}

bool isPresentationSuffix(const QString& suffix)
{
    static const QStringList kTypes {u"ppt"_s, u"pptx"_s, u"pptm"_s, u"pps"_s, u"ppsx"_s, u"ppsm"_s, u"pot"_s,
        u"potx"_s, u"potm"_s, u"dps"_s, u"dpt"_s};
    return kTypes.contains(suffix);
}

// A compressed single file is not an archive (a .gz of a log): when it holds
// no tar, there is nothing to list and nothing to say about it.
bool isSingleFileKind(const QString& suffix)
{
    return suffix == u"gz" || suffix == u"xz" || suffix == u"lzma";
}

constexpr std::chrono::milliseconds kArchiveTime {3000}; // an archive is read for its list this long at the most
constexpr std::size_t kArchiveRows = 5000; // rows of its tree that are made; the totals count all
constexpr std::size_t kArchiveOpenRows = 200; // rows shown at first: folders open as deep as that lets
constexpr int kFolderPictureHeight = 96; // maximum sample height above the directory tree
constexpr int kArchiveHead = 56; // what is said above the rows (PreviewBody.qml), about, for the window's height

// The document reader for the preview (one process at a time, started
// when first asked): drawings (isDrawn) and documents' text. As m_lanes:
// never deleted.
DocExtractor& previewReader()
{
    static auto* const reader = new DocExtractor(1, DocExtractor::Priority::Normal);
    return *reader;
}

constexpr std::int64_t kDocumentBytes = 64ll << 20; // a larger document is not read for its text
// The words searched for are looked for this long before a PDF is shown, so
// that it opens at them; found later, it goes there (PdfPageRenderer).
constexpr std::chrono::milliseconds kFindFirst {120};
constexpr int kPagesWidth = 900; // the window for a PDF's pages beside the launcher (logical)
constexpr int kPagesWidthAlone = 1040; // ... 空格预览's
constexpr int kPdfThumbsRailWidth = 120; // left thumbnail sidebar width in PdfPreview.qml (logical)
constexpr int kPdfThumbsMinWidth = 560; // minimum view width to show the thumbnail sidebar (logical)

// The line over a page's text (documentLines).
QString pageHeading(int page)
{
    return u"—— "_s + QCoreApplication::translate("ws::FilePreview", "第 %1 页").arg(page) + u" ——"_s;
}

// A document's text as the preview shows it, when nothing on this PC shows
// the document itself (no Office, only WPS): its lines, a heading where a
// page, a slide or a sheet begins, and the number beside each line (a
// sheet's own row, else the count of the text's lines; 0 for a heading).
struct DocumentLines {
    QString text;
    QVector<int> numbers;
};

DocumentLines documentLines(const doctext::DocText& doc, qsizetype maxChars)
{
    using doctext::PlaceKind;
    DocumentLines out;
    const auto heading = [&](const QString& title) {
        out.text += u"—— "_s + title + u" ——\n"_s;
        out.numbers.append(0);
    };
    std::string_view rest = doc.text;
    std::size_t next = 0; // the next place
    const doctext::Place* at = nullptr; // the place of this line
    std::uint32_t line = 1;
    int count = 0; // lines of text so far
    while (!rest.empty() && out.text.size() < maxChars) {
        const std::size_t end = rest.find('\n');
        const std::string_view text = rest.substr(0, end);
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        for (; next < doc.places.size() && doc.places[next].line <= line; ++next) {
            const doctext::Place& p = doc.places[next];
            const bool same = at && at->kind == p.kind
                && (p.kind == PlaceKind::Row ? at->sheet == p.sheet : at->number == p.number);
            if (!same && p.kind == PlaceKind::Page) {
                out.text += pageHeading(static_cast<int>(p.number)) + u'\n';
                out.numbers.append(0);
            } else if (!same && p.kind == PlaceKind::Slide)
                heading(QCoreApplication::translate("ws::FilePreview", "第 %1 张幻灯片").arg(p.number));
            else if (!same && p.kind == PlaceKind::Row)
                heading(p.sheet < doc.sheets.size() ? QString::fromStdString(doc.sheets[p.sheet])
                                                    : QCoreApplication::translate("ws::FilePreview", "工作表"));
            at = &p;
        }
        ++count;
        out.text += QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
        out.text += u'\n';
        out.numbers.append(at && at->kind == PlaceKind::Row ? static_cast<int>(at->number + (line - at->line)) : count);
        ++line;
    }
    return out;
}

// Videos Media Foundation opens with what Windows has (MP4, MOV, MKV, AVI,
// WMV, MPEG transport streams; WebM with the VP9 extension): played in the
// preview (VideoView). One whose codec this PC lacks says so there.
bool isVideo(const QString& suffix)
{
    static const QStringList kTypes {u"mp4"_s, u"m4v"_s, u"mov"_s, u"mkv"_s, u"webm"_s, u"avi"_s, u"wmv"_s, u"asf"_s,
        u"3gp"_s, u"3g2"_s, u"ts"_s, u"mts"_s, u"m2ts"_s, u"mxf"_s, u"flv"_s};
    return kTypes.contains(suffix);
}

// A video's frame size and length (100 ns units) as the shell's property
// system knows them (its own handlers read the file's header); none: 0.
struct VideoProps {
    QSize size;
    qint64 duration = 0;
};
VideoProps videoProps(const std::wstring& path)
{
    VideoProps props;
    Microsoft::WRL::ComPtr<IShellItem2> item;
    if (FAILED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))))
        return props;
    ULONG width = 0;
    ULONG height = 0;
    if (SUCCEEDED(item->GetUInt32(PKEY_Video_FrameWidth, &width)) && SUCCEEDED(item->GetUInt32(PKEY_Video_FrameHeight, &height)))
        props.size = QSize(static_cast<int>(width), static_cast<int>(height));
    ULONGLONG duration = 0;
    if (SUCCEEDED(item->GetUInt64(PKEY_Media_Duration, &duration)))
        props.duration = static_cast<qint64>(duration);
    return props;
}

// Sounds the same media engine plays with what Windows has (MP3, AAC, WAV,
// WMA, FLAC, ALAC; Ogg and Opus with the Web Media Extensions): played in the
// preview as a video is. One this PC cannot play says so there.
bool isAudio(const QString& suffix)
{
    static const QStringList kTypes {u"mp3"_s, u"wav"_s, u"flac"_s, u"m4a"_s, u"aac"_s, u"wma"_s, u"ogg"_s, u"oga"_s,
        u"opus"_s, u"amr"_s, u"3ga"_s, u"adts"_s};
    return kTypes.contains(suffix);
}

// A sound's title, artist, album and length (100 ns units) as the shell's
// property system reads them from its tags.
struct AudioProps {
    QString title;
    QString artist;
    QString album;
    qint64 duration = 0;
};
AudioProps audioProps(const std::wstring& path)
{
    AudioProps props;
    Microsoft::WRL::ComPtr<IShellItem2> item;
    if (FAILED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))))
        return props;
    // Artists are a list ("A; B" as Explorer shows them).
    const auto text = [&](REFPROPERTYKEY key) {
        QString read;
        PROPVARIANT value;
        ::PropVariantInit(&value);
        if (SUCCEEDED(item->GetProperty(key, &value)) && value.vt != VT_EMPTY) {
            PWSTR words = nullptr;
            if (SUCCEEDED(::PropVariantToStringAlloc(value, &words)) && words)
                read = QString::fromWCharArray(words).simplified();
            ::CoTaskMemFree(words);
        }
        ::PropVariantClear(&value);
        return read;
    };
    props.title = text(PKEY_Title);
    props.artist = text(PKEY_Music_Artist);
    if (props.artist.isEmpty())
        props.artist = text(PKEY_Music_AlbumArtist);
    props.album = text(PKEY_Music_AlbumTitle);
    ULONGLONG duration = 0;
    if (SUCCEEDED(item->GetUInt64(PKEY_Media_Duration, &duration)))
        props.duration = static_cast<qint64>(duration);
    return props;
}

QString durationText(qint64 hundredNs)
{
    const qint64 seconds = (hundredNs + 5'000'000) / 10'000'000;
    return seconds >= 3600 ? u"%1:%2:%3"_s.arg(seconds / 3600).arg(seconds / 60 % 60, 2, 10, QChar(u'0')).arg(seconds % 60, 2, 10, QChar(u'0'))
                           : u"%1:%2"_s.arg(seconds / 60).arg(seconds % 60, 2, 10, QChar(u'0'));
}

// Text whatever handler a program may have put on it (an editor's, a web
// view's): read here at once. The content search's kinds join these.
bool isText(const QString& suffix, const QStringList& more)
{
    static const QStringList kTypes {u"txt"_s, u"text"_s, u"md"_s, u"markdown"_s, u"log"_s, u"ini"_s, u"cfg"_s,
        u"conf"_s, u"config"_s, u"json"_s, u"jsonc"_s, u"json5"_s, u"xml"_s, u"yaml"_s, u"yml"_s, u"toml"_s, u"csv"_s,
        u"tsv"_s, u"c"_s, u"h"_s, u"cc"_s, u"cpp"_s, u"cxx"_s, u"hpp"_s, u"hh"_s, u"hxx"_s, u"inl"_s, u"cs"_s, u"java"_s,
        u"kt"_s, u"kts"_s, u"py"_s, u"pyw"_s, u"js"_s, u"mjs"_s, u"cjs"_s, u"ts"_s, u"tsx"_s, u"jsx"_s, u"go"_s,
        u"rs"_s, u"rb"_s, u"php"_s, u"lua"_s, u"pl"_s, u"swift"_s, u"dart"_s, u"sh"_s, u"bash"_s, u"zsh"_s, u"ps1"_s,
        u"psm1"_s, u"psd1"_s, u"bat"_s, u"cmd"_s, u"sql"_s, u"html"_s, u"htm"_s, u"css"_s, u"scss"_s, u"less"_s,
        u"vue"_s, u"svelte"_s, u"qml"_s, u"cmake"_s, u"gradle"_s, u"properties"_s, u"reg"_s, u"srt"_s, u"ass"_s,
        u"vtt"_s, u"lrc"_s, u"tex"_s, u"bib"_s, u"rst"_s, u"adoc"_s, u"diff"_s, u"patch"_s, u"gitignore"_s,
        u"gitattributes"_s, u"editorconfig"_s, u"env"_s, u"nfo"_s, u"inf"_s, u"manifest"_s, u"sln"_s, u"vcxproj"_s,
        u"csproj"_s, u"props"_s, u"targets"_s, u"svg"_s,
        // Assembly, embedded, hardware description, build and extra code types (#896)
        u"asm"_s, u"s"_s, u"inc"_s, u"ld"_s, u"lds"_s, u"map"_s, u"hex"_s, u"ihex"_s, u"srec"_s, u"s19"_s, u"def"_s,
        u"rc"_s, u"rc2"_s, u"idl"_s, u"mak"_s, u"v"_s, u"sv"_s, u"vhd"_s, u"vhdl"_s, u"zig"_s, u"nim"_s, u"vb"_s,
        u"vbs"_s, u"fs"_s, u"fsx"_s, u"jl"_s, u"ex"_s, u"exs"_s, u"erl"_s, u"hs"_s, u"ml"_s, u"clj"_s, u"wgsl"_s,
        u"nix"_s, u"tf"_s, u"hcl"_s, u"graphql"_s, u"prisma"_s, u"dtd"_s, u"wsdl"_s, u"dic"_s, u"scp"_s};
    if (kTypes.contains(suffix) || more.contains(suffix))
        return true;
    return !suffix.isEmpty() && syntax::languageFor(u"x."_s + suffix) != syntax::Language::None;
}

qint64 modifiedMs(const FILETIME& time)
{
    ULARGE_INTEGER t;
    t.LowPart = time.dwLowDateTime;
    t.HighPart = time.dwHighDateTime;
    return (static_cast<qint64>(t.QuadPart) - 116444736000000000LL) / 10000;
}

QString timeText(const FILETIME& time)
{
    if (time.dwHighDateTime == 0 && time.dwLowDateTime == 0)
        return {};
    const qint64 ms = modifiedMs(time);
    return QDateTime::fromMSecsSinceEpoch(ms).toLocalTime().toString(u"yyyy-MM-dd HH:mm"_s);
}

// The file's Zone.Identifier stream says it came from the internet (or an
// untrusted site): ZoneId 3 or 4.
bool fromTheInternet(const std::wstring& path)
{
    const HANDLE file = ::CreateFileW((path + L":Zone.Identifier").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    char buffer[1024] {};
    DWORD read = 0;
    const BOOL ok = ::ReadFile(file, buffer, sizeof buffer - 1, &read, nullptr);
    ::CloseHandle(file);
    if (!ok)
        return false;
    const std::string_view text(buffer, read);
    const std::size_t at = text.find("ZoneId=");
    if (at == std::string_view::npos || at + 7 >= text.size())
        return false;
    const char zone = text[at + 7];
    return zone == '3' || zone == '4';
}

// What a folder holds directly: its folders and its files, counted up to a
// limit (a folder of a million files would take long).
std::pair<int, int> countFolder(const QString& path, bool* more, QStringList* pictures, const std::function<bool()>& stale)
{
    int folders = 0;
    int files = 0;
    *more = false;
    const std::wstring pattern = (QString(path).replace(u'/', u'\\') + (path.endsWith(u'\\') ? u"*"_s : u"\\*"_s)).toStdWString();
    WIN32_FIND_DATAW data;
    const HANDLE find = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
        FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
        return {0, 0};
    do {
        const std::wstring_view name(data.cFileName);
        if (name == L"." || name == L"..")
            continue;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ++folders;
        else {
            ++files;
            // Reuse this enumeration. Never open files here or sample subfolders.
            constexpr DWORD skip = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT
                | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
            if (pictures && pictures->size() < 6 && !(data.dwFileAttributes & skip)) {
                const auto dot = name.rfind(L'.');
                if (dot != name.npos && isPicture(QString::fromWCharArray(data.cFileName + dot + 1).toLower())) {
                    const QString file = QDir::toNativeSeparators(QDir(path).filePath(QString::fromWCharArray(data.cFileName)));
                    const auto stamp = static_cast<std::uint32_t>(modifiedMs(data.ftLastWriteTime) / 1000);
                    const QString url = ThumbnailProvider::url(file, stamp);
                    if (!url.isEmpty())
                        pictures->append(url);
                }
            }
        }
        if (folders + files >= kFolderItemsCounted) {
            *more = true;
            break;
        }
    } while (!stale() && ::FindNextFileW(find, &data));
    ::FindClose(find);
    return {folders, files};
}

} // namespace

// What the worker found out about a file.
// Only the two binary preview modes share snapshots. No PDF reader,
// archive or document model is retained while looking at the other side.
struct FilePreview::HexSide {
    WIN32_FILE_ATTRIBUTE_DATA attributes {};
    Kind kind = Message;
    bool spreadsheet = false;
    bool hexAvailable = false;
    bool hexMode = false;
    QByteArray hexBytes;
    qint64 hexTotalBytes = 0;
    QImage image; // Picture; Facts: the thumbnail or icon
    QSize imageSize; // Picture: as decoded
    QString summary;
    QString textSummary;
    QStringList facts;
    QString message;
    Plain plain = Formatted;
    QString plainNote;
    QString source; // what was read (FilePreview::source)
    QString folderIcon; // desktop.ini folder icon spec (GitHub #780)
    bool isDir = false;
};

struct FilePreview::Loaded : HexSide {
    bool tableMode = false;
    std::shared_ptr<const tableproto::Workbook> workbook;
    QStringList lines;
    QVector<int> numbers;
    QVector<QList<int>> spans; // by row: start, length, kind …
    QVector<QList<int>> marks; // by row: start, length …
    int firstMark = -1;
    int lineCount = 0;
    int rows = 0; // Text: lines as shown, long ones wrapped (about)
    markdownpreview::Document markdownDoc; // virtualized Markdown blocks prepared off the GUI thread
    QUrl markdownBase;
    QUuid handler; // Handler: the preview handler's CLSID
    QList<ArchiveRows::Row> archive; // Archive: the tree
    int archiveOpen = 0; // ... its folders open above this depth
    QStringList folderThumbnails;
    QString archiveSummary;
    QString archiveNote;
    QList<ArchiveEntry> archiveDocuments;
    QList<ArchiveEntry> archivePictures; // ... the pictures in it a click shows
    std::wstring archivePath; // ... as it was read
    PdfPageRenderer::Document pdf; // Pages: opened, its first page (the one it opens at) in `image`
    int page = 0; // ... that page
    double down = 0; // ... how far down it the words searched for are
    bool pagesAsText = false; // a PDF's text (togglePages)
    int startRow = -1;
};

// Plain-language, actionable reason when WinShunExtract.exe failed to start
// (GitHub #866): distinguishes missing/quarantined exe, AV/policy block,
// missing runtime DLL (STATUS_DLL_NOT_FOUND), and generic startup errors.
QString extractorStartMessage(const DocExtractor::StartFailure& failure)
{
    const auto tr = [](const char* text) { return QCoreApplication::translate("ws::FilePreview", text); };
    if (failure.missing)
        return tr("找不到后台读取程序 WinShunExtract.exe（可能被安全软件误删或隔离，或安装包文件不完整）。请先在安全软件隔离区恢复并加入白名单，或重新安装 / 覆盖解压 Win顺");
    if (failure.error == ERROR_ACCESS_DENIED || failure.error == ERROR_VIRUS_INFECTED
        || failure.error == ERROR_VIRUS_DELETED || failure.error == ERROR_ACCESS_DISABLED_BY_POLICY)
        return tr("后台读取程序 WinShunExtract.exe 被系统或安全软件拦截（错误 %1）。请将其加入安全软件白名单后重试").arg(failure.error);
    if (failure.step && std::string_view(failure.step) == "Ready" && failure.error == 0xC0000135u)
        return tr("后台读取程序 WinShunExtract.exe 缺少运行组件未能启动（错误 0xC0000135）。请重新安装或覆盖解压 Win顺");
    if (failure.step && failure.error)
        return tr("后台读取程序 WinShunExtract.exe 未能启动（%1，错误 %2）。请稍后再试；若仍失败，请到「设置 › 常规 › 诊断日志」导出 WinShun-diagnostics.zip 发给开发者")
            .arg(QString::fromLatin1(failure.step))
            .arg(failure.error);
    return tr("后台读取程序 WinShunExtract.exe 未能启动。请稍后再试；若仍失败，请到「设置 › 常规 › 诊断日志」导出 WinShun-diagnostics.zip 发给开发者");
}

static QString tableReadError(const DocExtractor::TableResult& result)
{
    using extractproto::Status;
    const auto failure = result.retry ? previewReader().lastStartFailure() : DocExtractor::StartFailure {};
    qWarning("WinShun: spreadsheet preview could not read cells (status %d, large %d, retry %d)",
        int(result.status), int(result.large), int(result.retry));
    diagnostics::record(u"preview-table-read"_s, {{u"status"_s, int(result.status)}, {u"large"_s, result.large},
        {u"retry"_s, result.retry}, {u"start_error"_s, static_cast<qint64>(failure.error)}});
    if (result.large)
        return FilePreview::tr("文件超过 64 MB，请用 Excel 或 WPS 打开后复制");
    if (result.retry)
        return extractorStartMessage(failure);
    if (result.status == Status::Encrypted)
        return FilePreview::tr("表格已加密，请用 Excel 或 WPS 打开并输入密码");
    if (result.status == Status::NoText || result.status == Status::Ok)
        return FilePreview::tr("没有可复制的单元格");
    if (result.status == Status::Failed)
        return FilePreview::tr("读取单元格时出错，文件可能被占用。请稍后重试，仍有问题请从设置导出 WinShun-diagnostics.zip");
    return FilePreview::tr("表格格式不支持或文件已损坏，请用 Excel 或 WPS 打开后另存为 .xlsx");
}

static QString hexReadError(unsigned long error)
{
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
        return FilePreview::tr("文件正被其他程序占用，暂时读不到字节内容。请关闭占用程序后重试");
    if (error == ERROR_ACCESS_DENIED)
        return FilePreview::tr("没有读取这个文件的权限");
    return FilePreview::tr("读取二进制内容失败（错误 %1）。请稍后再试；若仍失败，请到「设置 › 常规 › 诊断日志」导出 WinShun-diagnostics.zip 发给开发者")
        .arg(error);
}

// Opens a PDF for its pages and draws the one it opens at: `at`, or the first
// with a word searched for. Returns why it cannot be shown; empty: it can.
QString FilePreview::openPages(Loaded& loaded, const std::wstring& path, const QStringList& words, int at, qreal width, qreal dpr,
    bool widthIsWindow, bool showThumbs, const std::function<bool()>& stale, const std::string& member, std::uint32_t index)
{
    std::vector<std::u16string> marked;
    for (const QString& word : words)
        marked.push_back(word.toStdU16String());
    DocExtractor::Opened opened = previewReader().openPages(path, marked, stale, member, index);
    if (!opened.reader) {
        using extractproto::Status;
        if (stale())
            return u"-"_s; // nobody sees it
        if (!member.empty() && opened.status == Status::Unsupported)
            return QCoreApplication::translate("ws::FilePreview", "文件超过 64 MB，请解压后再查看");
        const DocExtractor::StartFailure startFailure = opened.retry ? previewReader().lastStartFailure() : DocExtractor::StartFailure {};
        if (opened.status != Status::Encrypted && opened.status != Status::Broken) { // those two are the file's own doing
            qWarning("WinShun: a PDF could not be opened for its pages (status %d%s)", static_cast<int>(opened.status),
                opened.retry ? ", the document reader did not start" : "");
            QJsonObject details {{u"status"_s, static_cast<int>(opened.status)}, {u"retry"_s, opened.retry}};
            if (startFailure.step) {
                details[u"start_step"_s] = QString::fromLatin1(startFailure.step);
                details[u"start_error"_s] = static_cast<qint64>(startFailure.error);
                details[u"program_missing"_s] = startFailure.missing;
            }
            diagnostics::record(u"pdf-pages-failed"_s, std::move(details));
        }
        return opened.retry ? extractorStartMessage(startFailure)
            : opened.status == Status::Encrypted
            ? QCoreApplication::translate("ws::FilePreview", "加了密码，要用 PDF 阅读器打开并输入密码才能看")
            : opened.status == Status::Failed
            ? QCoreApplication::translate("ws::FilePreview", "没能读出来：文件可能正被别的程序占用，或者内容太复杂")
            : QCoreApplication::translate("ws::FilePreview", "读不出来：文件已损坏，或者不是真正的 PDF");
    }
    const std::vector<extractproto::PageSize>& sizes = opened.reader->sizes();
    loaded.page = std::clamp(at, 0, static_cast<int>(sizes.size()) - 1);
    if (!marked.empty() && at == 0) {
        if (const auto match = opened.reader->find(0, kFindFirst, stale)) {
            if (match->found && match->page < sizes.size()) {
                loaded.page = static_cast<int>(match->page);
                loaded.down = match->y;
            } else if (match->page < sizes.size()) {
                loaded.pdf.findFrom = match->page;
            }
        }
    }
    const qreal pageViewWidth = widthIsWindow && showThumbs && sizes.size() > 1 && width >= kPdfThumbsMinWidth
        ? width - kPdfThumbsRailWidth
        : width;
    const QSize size = PdfPageModel::pictureSize(PdfPageModel::pageSize(sizes[static_cast<std::size_t>(loaded.page)], pageViewWidth, dpr));
    PdfPageRenderer::Part first;
    first.page = static_cast<std::uint32_t>(loaded.page);
    first.width = first.partWidth = static_cast<std::uint32_t>(size.width());
    first.height = first.partHeight = static_cast<std::uint32_t>(size.height());
    loaded.image = PdfPageRenderer::picture(opened.reader->draw(first, stale), first);
    loaded.pdf.reader = std::move(opened.reader);
    loaded.pdf.reopen = [path, marked, member, index](const std::function<bool()>& cancelled) {
        return previewReader().openPages(path, marked, cancelled, member, index);
    };
    return {};
}

// A file is read on its thread, one after another. `since` and `step` say
// what the thread is at, for the GUI thread to see without waiting for it.
struct FilePreview::Lane {
    ComWorker worker;
    std::atomic<qint64> since {0}; // steadyMs() when the file it is at began; 0: at none
    std::atomic<const char*> step {""}; // what of that file is being asked for

    bool kept() const
    {
        const qint64 began = since.load();
        return began != 0 && steadyMs() - began >= kKept.count();
    }
};

// The pictures QML shows ("image://preview/<n>"): only the latest one is
// kept, and the one before it while QML is told of the new one (apply): the
// picture on the screen may be asked for once more as its Image's other
// properties change, before its source does.
class FilePreview::Images : public QQuickImageProvider {
public:
    Images()
        : QQuickImageProvider(QQuickImageProvider::Image)
    {
    }
    QImage requestImage(const QString& id, QSize* size, const QSize&) override
    {
        QMutexLocker lock(&m_mutex);
        const QImage image = id == m_id ? m_image : id == m_beforeId ? m_before : id == m_memberId ? m_member : QImage();
        if (size)
            *size = image.size();
        return image;
    }
    void set(const QString& id, QImage image)
    {
        QMutexLocker lock(&m_mutex);
        m_beforeId = std::exchange(m_id, id);
        m_before = std::exchange(m_image, std::move(image));
    }
    // A picture in the archive shown (openArchivePicture): its own, beside the archive's.
    void setMember(const QString& id, QImage image)
    {
        QMutexLocker lock(&m_mutex);
        m_memberId = id;
        m_member = std::move(image);
    }
    void dropBefore()
    {
        QMutexLocker lock(&m_mutex);
        m_beforeId.clear();
        m_before = {};
    }

private:
    QMutex m_mutex;
    QString m_id;
    QImage m_image;
    QString m_beforeId;
    QImage m_before;
    QString m_memberId;
    QImage m_member;
};

namespace {

// The documents' previewers in a process with the user's own rights, when
// Win顺 has more than the desktop: nowhere else would it help. (With the
// desktop an administrator's too, the built-in Administrator's or with UAC
// off, Windows does find the user's classes.)
win32::UniqueHandle startPreviewHelper(const QString& arguments)
{
    if (!integrity::processElevated() || !integrity::lowerThanOurs(::GetShellWindow()))
        return {};
    shell::StartFailure why;
    win32::UniqueHandle process = shell::startUnelevated(
        QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString(), arguments.toStdWString(), {}, &why);
    if (!process.valid())
        qWarning("Preview: its own process did not start (%s, error %lu)", why.step ? why.step : "", why.error);
    return process;
}

} // namespace

FilePreview::FilePreview(QObject* parent)
    : FilePreview(u"preview"_s, false, parent)
{
}

FilePreview::FilePreview(QString imageScheme, bool embedded, QObject* parent)
    : QObject(parent)
    , m_imageScheme(std::move(imageScheme))
    , m_embedded(embedded)
    , m_builtInOnly(embedded)
    , m_host(std::make_unique<PreviewHost>(&startPreviewHelper))
    , m_images(std::make_shared<Images>())
    , m_pageRenderer(std::make_shared<PdfPageRenderer>([self = QPointer(this)](quint64 serial, int page, double down) {
        // By way of the GUI thread, where this may be gone by then.
        QMetaObject::invokeMethod(qApp, [self, serial, page, down] {
            if (self)
                self->m_pages.found(serial, page, down);
        }, Qt::QueuedConnection);
    }))
    , m_pages(m_pageRenderer)
{
    s_instances.push_back(this);
    connect(m_host.get(), &PreviewHost::failed, this, &FilePreview::handlerFailed);
    connect(m_host.get(), &PreviewHost::fallbackUsed, this, [](const QString& path, const QUuid& primary, const QUuid& alternate) {
        recordPreviewFallback(path, primary, alternate, integrity::processElevated());
    });
    connect(&m_hex, &HexRows::layoutChanged, this, [this] {
        if (m_kind == Hex)
            setSelection(0, 0, 0, 0);
    });
    m_slowTimer.setSingleShot(true);
    connect(&m_slowTimer, &QTimer::timeout, this, [this] {
        if (m_slow) {
            // Seconds, and nothing: said in the window, and where the reading
            // stands in the log (the kind of file, never its name).
            setWaiting(true, true);
            qWarning("WinShun: the preview has waited %lld s for a .%s file; the reading thread is at: %s",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(kStalled).count()),
                qUtf8Printable(QFileInfo(m_item.path).suffix().toLower()), m_lane ? m_lane->step.load() : "");
            return;
        }
        setWaiting(true);
        if (m_kind != Loading)
            showReading(); // the file before it has stayed long enough (load)
        m_slowTimer.start(kStalled - kSlow);
        // Taking a while: the window now, saying so, rather than nothing at all.
        if (m_open && !m_external && m_kind == Loading && !m_embedded && (!m_window || !m_window->isVisible()))
            showWindow({});
    });
    // Seer 2.8 has the window Win顺 talks to, takes the file and shows
    // nothing: ours then, and that Seer is not asked again. Told to hide
    // all the same: one that was only slow must not stay on the screen.
    m_externalCheck.setSingleShot(true);
    m_externalCheck.setInterval(1500);
    connect(&m_externalCheck, &QTimer::timeout, this, [this] {
        if (!m_open || m_external != extpreview::Engine::Seer || extpreview::answered(*m_external))
            return;
        qWarning("WinShun: Seer (no version told) showed nothing; previewing with Win顺's own while it runs");
        extpreview::close(*m_external);
        extpreview::passOver(*m_external);
        m_external.reset();
        load(m_item);
    });
}

FilePreview::~FilePreview()
{
    std::erase(s_instances, this);
    uncloakWindow();
    // m_lanes are left running: a thumbnail or a picture codec may still be
    // busy in one at exit, and nothing should wait for that.
}

void FilePreview::setReadProbe(std::function<void(const QString& path)> probe)
{
    std::lock_guard lock(g_readProbeMutex);
    g_readProbe = std::move(probe);
}

// The thread the next file is read on: the one in use, unless a file has
// kept it for kKept (its place does not answer: a share gone, a disk asleep,
// a shell extension waiting). Every file after that one would wait behind it
// for good (GitHub #307); the thread is left to it, and one that is free, or
// a new one, takes over. With kLanes of them kept, the next waits its turn.
FilePreview::Lane* FilePreview::laneForNext()
{
    if (m_lane && !m_lane->kept())
        return m_lane;
    const auto free = std::ranges::find_if(m_lanes, [](const Lane* lane) { return lane->since.load() == 0; });
    if (free != m_lanes.end())
        return m_lane = *free;
    if (m_lanes.size() < kLanes) {
        if (m_lane)
            qWarning("WinShun: a file has kept the preview's reading thread at: %s; the next one is read on another", m_lane->step.load());
        m_lanes.push_back(new Lane); // made when first wanted: a page that never shows a preview has no thread for it
        return m_lane = m_lanes.back();
    }
    return m_lane;
}

void FilePreview::addImageProviders(QQmlEngine* engine)
{
    // The engine takes ownership of what it is given: a forwarder, so that
    // the pictures stay ours.
    class Forward : public QQuickImageProvider {
    public:
        explicit Forward(std::shared_ptr<Images> images)
            : QQuickImageProvider(QQuickImageProvider::Image)
            , m_images(std::move(images))
        {
        }
        QImage requestImage(const QString& id, QSize* size, const QSize& requested) override
        {
            return m_images->requestImage(id, size, requested);
        }

    private:
        std::shared_ptr<Images> m_images;
    };
    if (!engine->imageProvider(u"thumbnail"_s))
        engine->addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
    const QString pages = m_imageScheme + u"-pages"_s;
    engine->removeImageProvider(m_imageScheme); // another preview's, before this one was made
    engine->removeImageProvider(pages);
    engine->addImageProvider(m_imageScheme, new Forward(m_images));
    engine->addImageProvider(pages, PdfPageRenderer::imageProvider(m_pageRenderer));
}

void FilePreview::setLauncherWindow(QWindow* launcher)
{
    m_launcher = launcher;
    // It grows into the search panel and back, gets rows as one types, is
    // dragged: the preview goes along (once a frame at most).
    m_relayout.setSingleShot(true);
    m_relayout.setInterval(0);
    connect(&m_relayout, &QTimer::timeout, this, [this] {
        if (m_kind != Loading)
            placeAgain();
    });
    for (auto signal : {&QWindow::xChanged, &QWindow::yChanged, &QWindow::widthChanged, &QWindow::heightChanged})
        connect(launcher, signal, &m_relayout, qOverload<>(&QTimer::start));
}

void FilePreview::setDark(bool dark)
{
    m_dark = dark;
}

void FilePreview::setTextExtensions(QStringList extensions)
{
    for (QString& e : extensions)
        e = e.toLower();
    m_textExtensions = std::move(extensions);
}

QString FilePreview::iconUrl() const
{
    if (m_shown.path.isEmpty() || m_shown.inPlace())
        return {};
    return m_shown.isDir && !m_folderIcon.isEmpty() ? FileIconProvider::folderIconUrl(m_folderIcon)
                                                    : FileIconProvider::iconUrl(m_source, m_shown.isDir);
}

QString FilePreview::unreadable(unsigned long error, unsigned driveType, bool elevated, const QString& path)
{
    // A letter Explorer has and this process does not: one connected with the
    // user's normal rights and not kept by Windows (no share to read it by).
    if (elevated && driveType == DRIVE_NO_ROOT_DIR && path.size() > 1 && path[1] == u':')
        return QCoreApplication::translate("ws::FilePreview", "看不到 %1 盘：Win顺 正以管理员身份运行\n改用普通权限运行就能预览")
            .arg(path[0].toUpper());
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        return QCoreApplication::translate("ws::FilePreview", "找不到这个文件，可能已被移动或删除");
    return QCoreApplication::translate("ws::FilePreview", "读不到这个文件（错误 %1）").arg(error);
}

bool FilePreview::showsElsewhere() const
{
    return !m_builtInOnly && extpreview::running().has_value();
}

bool FilePreview::isShowing(const QString& path) const
{
    return m_open && m_item.path.compare(path, Qt::CaseInsensitive) == 0;
}

void FilePreview::setDesignCatalog(plugin::Catalog* catalog)
{
    designCatalog = catalog;
}

void FilePreview::show(const Item& item)
{
    if (!m_builtInOnly && !item.inPlace() && item.archiveMember.isEmpty()) { // QuickLook and Seer show files only
        if (const std::optional<extpreview::Engine> engine = extpreview::running()) {
            if (m_open && !m_external)
                close(); // ours, opened while none ran
            const bool known = extpreview::knownToShow(*engine); // first: busy with the file, Seer may not answer
            if (extpreview::show(*engine, item.path)) {
                m_open = true;
                m_external = engine;
                m_externalSince.start();
                m_item = item;
                if (!known)
                    m_externalCheck.start();
                return;
            }
        }
    }
    if (m_external)
        close();
    m_open = true;
    load(item);
}

void FilePreview::setSelection(int fromRow, int fromPos, int toRow, int toPos)
{
    const bool had = hasSelection();
    const bool hadAll = allSelected();
    m_picked.clear();
    m_allPicked = false;
    m_selFromRow = fromRow;
    m_selFromPos = fromPos;
    m_selToRow = toRow;
    m_selToPos = toPos;
    if (hasSelection() != had || allSelected() != hadAll)
        emit selectionChanged();
}

void FilePreview::copySelection() const
{
    if (const QString text = selectedText(); !text.isEmpty())
        QGuiApplication::clipboard()->setText(text);
}

bool FilePreview::copyAllText() const
{
    const QString text = allText();
    if (text.isEmpty())
        return false;
    QGuiApplication::clipboard()->setText(text);
    return true;
}

bool FilePreview::allSelected() const
{
    if (!hasText() || !hasSelection())
        return false;
    if (!m_picked.isEmpty())
        return m_allPicked;
    const bool forward = m_selFromRow < m_selToRow || (m_selFromRow == m_selToRow && m_selFromPos <= m_selToPos);
    const int firstRow = forward ? m_selFromRow : m_selToRow;
    const int firstPos = forward ? m_selFromPos : m_selToPos;
    const int lastRow = forward ? m_selToRow : m_selFromRow;
    const int lastPos = forward ? m_selToPos : m_selFromPos;
    if (m_kind == Hex) {
        const int rows = m_hex.rowCount();
        if (rows == 0)
            return false;
        const int endRow = rows - 1;
        return firstRow == 0 && firstPos == 0 && lastRow == endRow && lastPos >= static_cast<int>(m_hex.rowText(endRow).size());
    }
    const QStringList rows = m_lines.stringList();
    if (rows.isEmpty())
        return false;
    const int endRow = static_cast<int>(rows.size()) - 1;
    return firstRow == 0 && firstPos == 0 && lastRow == endRow && lastPos >= static_cast<int>(rows[endRow].size());
}

bool FilePreview::selectAll()
{
    if (!hasText())
        return false;
    m_textInteracted = true;
    m_selectingAll = true;
    if (m_kind == Hex) {
        const int last = m_hex.rowCount() - 1;
        setSelection(0, 0, last, static_cast<int>(m_hex.rowText(last).size()));
    } else if (!markdownRendered()) {
        const QStringList rows = m_lines.stringList();
        const int last = static_cast<int>(rows.size()) - 1;
        setSelection(0, 0, last, static_cast<int>(rows[last].size()));
    } else {
        QStringList parts;
        parts.reserve(static_cast<qsizetype>(m_markdownDoc.blocks.size()));
        for (const markdownpreview::Block& b : m_markdownDoc.blocks) {
            if (!b.plain.isEmpty())
                parts.append(b.plain);
        }
        const QString joined = parts.join(u'\n');
        setPickedText(joined.isEmpty() ? allText() : joined);
    }
    emit selectAllRequested();
    m_selectingAll = false;
    return hasSelection();
}

bool FilePreview::scroll(ScrollAction action)
{
    if (!canScroll())
        return false;
    if (m_kind == Archive && m_archivePicture >= 0) { // a picture of the archive shown: the one before or after
        const bool back = action == LineLeft || action == LineUp || action == PageUp;
        if (back || action == LineRight || action == LineDown || action == PageDown)
            stepArchivePicture(back ? -1 : 1);
        return true;
    }
    if (m_kind == Handler)
        return m_host && m_host->scroll(static_cast<PreviewHost::Scroll>(action));
    emit scrollRequested(static_cast<int>(action));
    return true;
}

void FilePreview::openArchiveDocument(int document)
{
    if (m_kind != Archive || m_archivePicture >= 0 || m_reading || document < 0 || document >= m_archiveDocuments.size())
        return;
    const ArchiveEntry& entry = m_archiveDocuments[document];
    Item item = m_item;
    item.name = entry.name;
    item.archiveMember = QString::fromStdString(entry.member);
    item.archiveIndex = static_cast<int>(entry.index);
    m_archiveDocument = entry.name;
    m_archiveOuterSummary = m_summary;
    m_archiveOuterShortSummary = m_textSummary;
    load(item, LoadMode::ArchiveDocument);
}

void FilePreview::closeArchiveDocument()
{
    if (m_archiveDocument.isEmpty())
        return;
    ++m_generation;
    m_slowTimer.stop();
    setWaiting(false);
    m_reading = false;
    m_keepPlace = false;
    closePages();
    setSelection(0, 0, 0, 0);
    m_lines.setStringList({});
    m_lineNumbers.clear();
    m_spans.clear();
    m_marks.clear();
    m_lineCount = m_textRows = 0;
    m_message.clear();
    m_imageUrl.clear();
    m_images->set({}, {});
    m_images->dropBefore();
    m_kind = Archive;
    m_archiveDocument.clear();
    m_summary = std::exchange(m_archiveOuterSummary, {});
    m_textSummary = std::exchange(m_archiveOuterShortSummary, {});
    ++m_revision;
    emit contentChanged();
}

QString FilePreview::archivePictureName() const
{
    return m_archivePicture >= 0 && m_archivePicture < m_archivePictures.size() ? m_archivePictures[m_archivePicture].name : QString();
}

void FilePreview::openArchivePicture(int picture)
{
    if (m_kind != Archive || picture < 0 || picture >= m_archivePictures.size())
        return;
    const quint64 generation = ++m_pictureGeneration;
    m_archivePicture = picture;
    m_archivePictureUrl.clear();
    m_archivePictureNote.clear();
    m_images->setMember({}, {});
    emit archivePictureChanged();

    // Taken out where the archive was listed (the archive is anyone's); the
    // picture decoded here as a picture file is.
    const ArchiveEntry wanted = m_archivePictures[picture];
    const std::wstring archive = m_archivePath;
    QPointer<FilePreview> self(this);
    const auto stale = [self, generation] { return !self || self->m_pictureGeneration.load() != generation; };
    Lane* const lane = laneForNext();
    lane->worker.post([self, lane, generation, wanted, archive, stale] {
        if (stale())
            return;
        lane->since = steadyMs(); // busy: the next file is read on another if this takes long
        lane->step = "a picture inside an archive (the document reader)";
        const auto tr = [](const char* text) { return QCoreApplication::translate("ws::FilePreview", text); };
        const DocExtractor::Member read = previewReader().readArchiveMember(archive, wanted.member, wanted.index, stale);
        QImage image;
        QString note;
        switch (read.status) {
        case extractproto::Status::Ok:
            lane->step = "decoding a picture inside an archive";
            image = decodePictureData(QByteArray::fromRawData(read.bytes.data(), static_cast<qsizetype>(read.bytes.size())),
                kLargestPicture, nullptr, 0, nullptr, kArchivePicturePixels);
            if (image.isNull())
                note = tr("这张图片显示不了：这台电脑读不了它的格式，或者它已经损坏");
            break;
        case extractproto::Status::Encrypted:
            note = tr("这张图片加了密码，解压时输入密码才能看");
            break;
        case extractproto::Status::Unsupported:
            note = tr("这张图片太大（超过 64 MB），解压出来再看");
            break;
        default:
            note = read.retry ? extractorStartMessage(previewReader().lastStartFailure())
                              : tr("没能从压缩包里取出这张图片：压缩包可能改动过或已损坏");
            break;
        }
        lane->since = 0;
        lane->step = "";
        if (stale())
            return;
        if (read.retry)
            qWarning("WinShun: the document reader did not start for a picture inside an archive");
        QMetaObject::invokeMethod(self, [self, generation, image = std::move(image), note]() mutable {
            if (!self || self->m_pictureGeneration.load() != generation)
                return;
            if (!image.isNull()) {
                const QString id = u"member-%1"_s.arg(generation);
                self->m_images->setMember(id, std::move(image));
                self->m_archivePictureUrl = u"image://%1/%2"_s.arg(self->m_imageScheme, id);
            }
            self->m_archivePictureNote = note;
            emit self->archivePictureChanged();
        }, Qt::QueuedConnection);
    });
}

void FilePreview::closeArchivePicture()
{
    if (m_archivePicture < 0)
        return;
    ++m_pictureGeneration;
    m_archivePicture = -1;
    m_archivePictureUrl.clear();
    m_archivePictureNote.clear();
    m_images->setMember({}, {});
    emit archivePictureChanged();
}

void FilePreview::stepArchivePicture(int delta)
{
    if (m_archivePicture < 0)
        return;
    const int next = std::clamp(m_archivePicture + delta, 0, static_cast<int>(m_archivePictures.size()) - 1);
    if (next != m_archivePicture)
        openArchivePicture(next);
}

bool FilePreview::zoom(ZoomAction action)
{
    if (!canZoom())
        return false;
    emit zoomRequested(static_cast<int>(action));
    return true;
}

void FilePreview::setPickedText(const QString& text)
{
    const bool had = hasSelection();
    const bool hadAll = allSelected();
    m_picked = text;
    m_picked.replace(QChar::ParagraphSeparator, u'\n').replace(QChar::LineSeparator, u'\n').remove(QChar::ObjectReplacementCharacter);
    m_allPicked = m_selectingAll && !m_picked.isEmpty();
    if (hasSelection() != had || allSelected() != hadAll)
        emit selectionChanged();
}

void FilePreview::setMarkdownSelection(int fromBlock, int fromPos, int toBlock, int toPos,
    const QString& firstText, const QString& lastText)
{
    const int count = static_cast<int>(m_markdownDoc.blocks.size());
    if (count == 0 || (fromBlock == toBlock && fromPos == toPos)) {
        setPickedText({});
        return;
    }
    const bool forward = fromBlock < toBlock || (fromBlock == toBlock && fromPos <= toPos);
    const int first = std::clamp(forward ? fromBlock : toBlock, 0, count - 1);
    const int last = std::clamp(forward ? toBlock : fromBlock, 0, count - 1);
    const int startPos = std::max(0, forward ? fromPos : toPos);
    const int endPos = std::max(0, forward ? toPos : fromPos);
    if (first == last) {
        if (!firstText.isEmpty()) {
            setPickedText(firstText);
            return;
        }
        const QString& plain = m_markdownDoc.blocks[static_cast<std::size_t>(first)].plain;
        const int a = std::clamp(startPos, 0, static_cast<int>(plain.size()));
        const int b = std::clamp(endPos, a, static_cast<int>(plain.size()));
        setPickedText(plain.mid(a, b - a));
        return;
    }
    QStringList parts;
    parts.reserve(last - first + 1);
    for (int i = first; i <= last; ++i) {
        const QString& plain = m_markdownDoc.blocks[static_cast<std::size_t>(i)].plain;
        QString piece;
        if (i == first)
            piece = !firstText.isNull() ? firstText : plain.mid(std::clamp(startPos, 0, static_cast<int>(plain.size())));
        else if (i == last)
            piece = !lastText.isNull() ? lastText : plain.left(std::clamp(endPos, 0, static_cast<int>(plain.size())));
        else
            piece = plain;
        if (!piece.isEmpty())
            parts.append(piece);
    }
    setPickedText(parts.join(u'\n'));
}

int FilePreview::markdownBlockKind(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? static_cast<int>(m_markdownDoc.blocks[static_cast<std::size_t>(index)].kind)
        : 0;
}

QString FilePreview::markdownBlockText(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? m_markdownDoc.blocks[static_cast<std::size_t>(index)].text
        : QString();
}

QList<int> FilePreview::markdownBlockSpans(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? m_markdownDoc.blocks[static_cast<std::size_t>(index)].codeSpans
        : QList<int>();
}

QUrl FilePreview::markdownBlockImageUrl(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? m_markdownDoc.blocks[static_cast<std::size_t>(index)].imageUrl
        : QUrl();
}

QSize FilePreview::markdownBlockImageSize(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? m_markdownDoc.blocks[static_cast<std::size_t>(index)].imageSize
        : QSize();
}

qreal FilePreview::markdownBlockTopGap(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? m_markdownDoc.blocks[static_cast<std::size_t>(index)].topGap
        : 0.0;
}

qreal FilePreview::markdownBlockBottomGap(int index) const
{
    return index >= 0 && index < static_cast<int>(m_markdownDoc.blocks.size())
        ? m_markdownDoc.blocks[static_cast<std::size_t>(index)].bottomGap
        : 0.0;
}

void FilePreview::toggleMarkdownSource()
{
    s_markdownSource = !s_markdownSource;
    if (s_keepMarkdownSource)
        s_keepMarkdownSource(s_markdownSource);
    const QList<QPointer<FilePreview>> live(s_instances.cbegin(), s_instances.cend());
    for (const QPointer<FilePreview>& inst : live) {
        if (inst && (inst == this || inst->markdown())) {
            inst->setSelection(0, 0, 0, 0);
            emit inst->contentChanged();
        }
    }
}

void FilePreview::setMarkdownSource(bool source, std::function<void(bool)> keep)
{
    const bool changed = s_markdownSource != source;
    s_markdownSource = source;
    s_keepMarkdownSource = std::move(keep);
    if (changed) {
        const QList<QPointer<FilePreview>> live(s_instances.cbegin(), s_instances.cend());
        for (const QPointer<FilePreview>& inst : live) {
            if (inst && inst->markdown()) {
                inst->setSelection(0, 0, 0, 0);
                emit inst->contentChanged();
            }
        }
    }
}

QVariantList FilePreview::markdownHeadings() const
{
    if (!markdownRendered() || m_markdownDoc.headings.empty())
        return {};
    int minLevel = 6;
    for (const markdownpreview::Heading& h : m_markdownDoc.headings)
        minLevel = std::min(minLevel, h.level);
    QVariantList list;
    list.reserve(static_cast<qsizetype>(m_markdownDoc.headings.size()));
    for (const markdownpreview::Heading& h : m_markdownDoc.headings) {
        list.append(QVariantMap {
            {u"level"_s, h.level},
            {u"indent"_s, std::clamp(h.level - minLevel, 0, 4)},
            {u"title"_s, h.title},
            {u"block"_s, h.blockIndex},
        });
    }
    return list;
}

void FilePreview::toggleMarkdownOutline()
{
    s_markdownOutline = !s_markdownOutline;
    if (s_keepMarkdownOutline)
        s_keepMarkdownOutline(s_markdownOutline);
    const QList<QPointer<FilePreview>> live(s_instances.cbegin(), s_instances.cend());
    for (const QPointer<FilePreview>& inst : live) {
        if (inst)
            emit inst->markdownOutlineChanged();
    }
}

void FilePreview::setMarkdownOutline(bool on, std::function<void(bool)> keep)
{
    const bool changed = s_markdownOutline != on;
    s_markdownOutline = on;
    s_keepMarkdownOutline = std::move(keep);
    if (changed) {
        const QList<QPointer<FilePreview>> live(s_instances.cbegin(), s_instances.cend());
        for (const QPointer<FilePreview>& inst : live) {
            if (inst)
                emit inst->markdownOutlineChanged();
        }
    }
}

void FilePreview::togglePdfThumbnails()
{
    s_pdfThumbnails = !s_pdfThumbnails;
    if (s_keepPdfThumbnails)
        s_keepPdfThumbnails(s_pdfThumbnails);
    const QList<QPointer<FilePreview>> live(s_instances.cbegin(), s_instances.cend());
    for (const QPointer<FilePreview>& inst : live) {
        if (inst)
            emit inst->pdfThumbnailsChanged();
    }
}

void FilePreview::setPdfThumbnails(bool on, std::function<void(bool)> keep)
{
    const bool changed = s_pdfThumbnails != on;
    s_pdfThumbnails = on;
    s_keepPdfThumbnails = std::move(keep);
    if (changed) {
        const QList<QPointer<FilePreview>> live(s_instances.cbegin(), s_instances.cend());
        for (const QPointer<FilePreview>& inst : live) {
            if (inst)
                emit inst->pdfThumbnailsChanged();
        }
    }
}

bool FilePreview::styleMarkdownBlock(QQuickTextDocument* document, qreal width, const QColor& link, const QColor& code,
    const QColor& rule, const QColor& page, qreal line) const
{
    if (document && document->textDocument() && width > 0)
        return markdownpreview::styleBlock(*document->textDocument(), m_markdownBase, width, m_markdownDoc.imageSizes,
            link, code, rule, page, line);
    return false;
}

void FilePreview::resizeMarkdownBlockImages(QQuickTextDocument* document, qreal width) const
{
    if (document && document->textDocument() && width > 0)
        markdownpreview::resizeBlockImages(*document->textDocument(), m_markdownBase, width, m_markdownDoc.imageSizes);
}

void FilePreview::styleMarkdown(QQuickTextDocument* document, qreal width, const QColor& link, const QColor& code,
    const QColor& rule, const QColor& page, qreal line) const
{
    if (document && document->textDocument() && width > 0)
        markdownpreview::style(*document->textDocument(), m_markdownBase, width, link, code, rule, page, line);
}

void FilePreview::openLink(const QString& link) const
{
    const QString scheme = QUrl(link).scheme().toLower();
    if (scheme == u"http" || scheme == u"https" || scheme == u"mailto")
        shell::openUrl(link);
}

QString FilePreview::textRange(int firstRow, int firstPos, int lastRow, int lastPos) const
{
    if (m_kind == Hex)
        return m_hex.textRange(firstRow, firstPos, lastRow, lastPos);
    const QStringList rows = m_lines.stringList();
    if (rows.isEmpty())
        return {};
    firstRow = std::clamp(firstRow, 0, static_cast<int>(rows.size()) - 1);
    lastRow = std::clamp(lastRow, 0, static_cast<int>(rows.size()) - 1);
    QString text;
    for (int row = firstRow; row <= lastRow; ++row) {
        if (row > firstRow && lineNumberAt(row) > 0)
            text += u'\n';
        const int from = row == firstRow ? std::clamp(firstPos, 0, static_cast<int>(rows[row].size())) : 0;
        const int to = row == lastRow ? std::clamp(lastPos, from, static_cast<int>(rows[row].size()))
                                      : static_cast<int>(rows[row].size());
        text += rows[row].mid(from, to - from);
    }
    return text;
}

QString FilePreview::allText() const
{
    if (!hasText())
        return {};
    if (m_kind == Hex)
        return m_hex.allText();
    const QStringList rows = m_lines.stringList();
    const int last = static_cast<int>(rows.size()) - 1;
    return textRange(0, 0, last, static_cast<int>(rows[last].size()));
}

QString FilePreview::selectedText() const
{
    if (!m_picked.isEmpty())
        return m_picked;
    if (m_selFromRow == m_selToRow && m_selFromPos == m_selToPos)
        return {};
    const bool forward = m_selFromRow < m_selToRow || (m_selFromRow == m_selToRow && m_selFromPos <= m_selToPos);
    const int firstRow = forward ? m_selFromRow : m_selToRow;
    const int firstPos = forward ? m_selFromPos : m_selToPos;
    const int lastRow = forward ? m_selToRow : m_selFromRow;
    const int lastPos = forward ? m_selToPos : m_selFromPos;
    return textRange(firstRow, firstPos, lastRow, lastPos);
}

void FilePreview::follow(const std::optional<Item>& item)
{
    if (!m_open)
        return;
    if (m_external && item && !item->archiveMember.isEmpty()) {
        show(*item);
        return;
    }
    if (m_external) {
        // As QuickLook does on Explorer's selection: the next file, while it is up.
        if (item && !item->inPlace() && m_item.path.compare(item->path, Qt::CaseInsensitive) != 0
            && extpreview::switchTo(*m_external, item->path))
            m_item = *item;
        return;
    }
    if (!item) {
        m_archiveDocument.clear();
        ++m_generation;
        m_host->hide();
        m_item = {};
        m_shown = {};
        m_source.clear();
        m_folderIcon.clear();
        m_noHandlerFor.clear();
        m_failedHandler.reset();
        clearDiagnosticsNotice();
        m_reading = false;
        m_kind = Message;
        clearTable();
        m_hexAvailable = false;
        m_hexMode = false;
        m_hex.clear();
        setSelection(0, 0, 0, 0);
        closePages();
        m_plain = Formatted;
        m_plainNote.clear();
        m_message = tr("这一行没有可预览的文件");
        m_summary.clear();
        m_textSummary.clear();
        m_slowTimer.stop();
        setWaiting(false);
        emit contentChanged();
        return;
    }
    if (!m_item.same(*item))
        load(*item, LoadMode::Follow);
}

void FilePreview::postponeHandler()
{
    // The pointer went on to another row before the one followed started its
    // handler: it did not stay; the row it rests on next is followed instead.
    if (!m_handlerNotBefore.hasExpired())
        m_handlerNotBefore = QDeadlineTimer(kFollowedHandlerWait);
}

void FilePreview::close()
{
    if (!m_open)
        return;
    noteMoved(); // moved, and closed with nothing placed again in between
    m_open = false;
    m_side = PreviewSide::None;
    m_keptAt.reset();
    m_placed = {};
    m_pane.reset();
    ++m_generation;
    m_slowTimer.stop();
    m_externalCheck.stop();
    if (m_external) {
        extpreview::close(*m_external);
        m_external.reset();
    }
    if (m_host)
        m_host->hide();
    if (m_window) {
        if (!m_cloaked && m_window->isVisible()) {
            win::setCloaked(m_window, true);
            m_cloaked = true;
        }
        m_window->hide();
        uncloakWindow();
    }
    m_item = {};
    m_shown = {};
    m_source.clear();
    m_folderIcon.clear();
    m_noHandlerFor.clear();
    m_failedHandler.reset();
    clearDiagnosticsNotice();
    m_reading = false;
    m_kind = Loading;
    clearTable();
    m_hexAvailable = false;
    m_hexMode = false;
    m_hex.clear();
    m_hexFacts.reset();
    m_hexView.reset();
    closePages();
    m_pagesTextFor.clear();
    m_plain = Formatted;
    m_plainNote.clear();
    m_summary.clear();
    m_textSummary.clear();
    m_facts.clear();
    m_message.clear();
    m_lines.setStringList({});
    m_archive.clear();
    m_folderThumbnails.clear();
    m_archiveSummary.clear();
    m_archiveNote.clear();
    closeArchivePicture();
    m_archiveDocuments.clear();
    m_archiveDocument.clear();
    m_archiveOuterSummary.clear();
    m_archiveOuterShortSummary.clear();
    m_archivePictures.clear();
    m_archivePath.clear();
    m_lineNumbers.clear();
    m_spans.clear();
    m_marks.clear();
    m_firstMarkRow = -1;
    m_markdownDoc = {};
    m_textInteracted = false;
    m_pointerInText = false;
    setSelection(0, 0, 0, 0);
    m_images->set({}, {});
    m_imageUrl.clear();
    setWaiting(false);
    emit contentChanged();
    m_images->dropBefore();
}

void FilePreview::closePages()
{
    m_pagesAsText = false;
    m_startRow = -1;
    m_pages.close();
    m_pageRenderer->close(); // and lets go of the file
}

void FilePreview::clearTable()
{
    m_spreadsheet = false;
    m_tableMode = false;
    m_workbook.reset();
    if (m_table)
        m_table.release()->deleteLater(); // the Loader drops its view on contentChanged
}

void FilePreview::toggleTable()
{
    if (!m_open || m_external || m_reading || !m_spreadsheet)
        return;
    load(m_item, m_tableMode ? LoadMode::LeaveTable : LoadMode::Table);
    m_keepPlace = true;
}

void FilePreview::toggleHex()
{
    if (!m_open || m_external || m_reading || !m_hexAvailable)
        return;
    load(m_item, m_hexMode ? LoadMode::LeaveHex : LoadMode::Hex);
    m_keepPlace = true;
}

QStringList FilePreview::sheetNames() const
{
    QStringList names;
    if (m_workbook) {
        for (const auto& sheet : m_workbook->sheets)
            names.append(QString::fromUtf8(sheet.name));
    }
    return names;
}

void FilePreview::showSheet(int sheet)
{
    if (m_workbook && sheet >= 0 && sheet < std::ssize(m_workbook->sheets))
        m_table->previewSheet(m_workbook, sheet);
}

void FilePreview::copyTableRow(int row, bool withHeader) const
{
    if (m_table && row >= 0) {
        if (const auto text = m_table->formatTsv(withHeader, row); !text.isEmpty())
            QGuiApplication::clipboard()->setText(text);
    }
}

void FilePreview::copyTableColumn(int column) const
{
    if (m_table) {
        if (const auto text = m_table->formatColumnValues(column); !text.isEmpty())
            QGuiApplication::clipboard()->setText(text);
    }
}

void FilePreview::togglePages()
{
    if (!m_open || m_external || m_reading || !paged())
        return;
    if (m_kind == Pages) {
        m_pagesTextFor = m_item.path;
        m_pagesAt = m_pages.currentPage() - 1;
    } else {
        m_pagesTextFor.clear(); // m_pagesAt: where they were left
    }
    load(m_item);
    m_keepPlace = true;
}

void FilePreview::closeByUser()
{
    close();
    emit closedByUser();
}

void FilePreview::forgetClosedExternal()
{
    if (!m_open || !m_external || m_externalSince.elapsed() < 1500 || extpreview::visible(*m_external))
        return;
    m_open = false;
    m_external.reset();
    m_item = {};
}

bool FilePreview::foregroundIsOurs() const
{
    const HWND front = ::GetForegroundWindow();
    return m_open && !m_external && front
        && ((m_window && front == reinterpret_cast<HWND>(m_window->winId())) || m_host->owns(front));
}

bool FilePreview::ownsForeground() const
{
    return owns(::GetForegroundWindow());
}

bool FilePreview::owns(HWND window) const
{
    if (!m_open || !window)
        return false;
    if (m_external)
        return extpreview::owns(*m_external, window);
    return (m_window && window == reinterpret_cast<HWND>(m_window->winId())) || (m_host && m_host->owns(window));
}

void FilePreview::setEnlarged(bool on)
{
    if (m_enlarged == on)
        return;
    m_enlarged = on;
    m_side = PreviewSide::None; // back at its own size, its side is chosen afresh
    emit enlargedChanged();
    placeAgain();
}

void FilePreview::setUserSize(QSize size)
{
    if (size.isEmpty())
        size = {};
    if (m_userSize == size)
        return;
    m_userSize = size;
    // Dragged out of the enlarged window: that size is the window's now.
    if (!size.isEmpty() && std::exchange(m_enlarged, false))
        emit enlargedChanged();
    placeAgain(); // beside the launcher again, on the side it was (an edge dragged leaves it anywhere)
}

void FilePreview::placeAgain()
{
    if (m_open && !m_external && !m_embedded && m_window && m_window->isVisible())
        showWindow(m_kind == Picture || m_kind == Video ? m_imageSize : QSize());
}

void FilePreview::openFile() // the file in the header, which is the one drawn
{
    // A copy: who opens it closes the preview first (QuickLook), which empties
    // m_shown. By reference, the path was gone before it was used, and 打开 in
    // 空格预览 closed the window and opened nothing.
    if (const QString file = path(); !file.isEmpty())
        emit openRequested(file);
}

void FilePreview::setWaiting(bool slow, bool stalled)
{
    if (m_slow == slow && m_stalled == stalled)
        return;
    m_slow = slow;
    m_stalled = stalled;
    emit slowChanged();
}

void FilePreview::load(const Item& item, LoadMode mode)
{
    const quint64 generation = ++m_generation;
    const bool asTable = mode == LoadMode::Table;
    m_handlerNotBefore = mode == LoadMode::Follow ? QDeadlineTimer(kFollowedHandlerWait) : QDeadlineTimer();
    // A list entry shares the outer selection. Watching Explorer (or the
    // launcher) must not undo a click on every selection poll.
    const bool inside = mode == LoadMode::ArchiveDocument;
    if (!inside) {
        if (!m_archiveDocument.isEmpty()) {
            m_archiveDocument.clear();
            m_kind = Loading;
        }
        m_item = item;
    }
    m_reading = true;
    m_keepPlace = inside;
    setWaiting(false);
    m_slowTimer.start(kSlow);
    if (m_host)
        m_host->hide();
    // Text, a picture, a file's facts stay on the screen until this file's
    // are ready, or kSlow has passed: most are read within a frame or two,
    // and an empty window between two files is what made going through
    // the rows look slow (GitHub #186). A document's own window is gone
    // already and a video must stop: those give way at once.
    if (inside || asTable || m_tableMode
        || (m_kind != Text && m_kind != Hex && m_kind != Picture && m_kind != Facts && m_kind != Message && m_kind != Archive && m_kind != Pages))
        showReading();

    const QStringList textTypes = m_textExtensions;
    // Its handler failed: what is known instead, for as long as it is the
    // file shown. Left for another, or closed, it is asked again: what was in
    // the way (the file held by another program, say) may be over.
    if (m_noHandlerFor.compare(item.path, Qt::CaseInsensitive) != 0) {
        m_noHandlerFor.clear();
        m_failedHandler.reset();
    }
    clearDiagnosticsNotice();
    if (!m_shown.same(item)) { // another file: its pages, from the start
        m_pagesTextFor.clear();
        m_pagesAt = 0;
    }
    // A PDF: its text instead of its pages, or the page to open at, and how
    // wide the view will be, so that this page is drawn once.
    struct {
        bool asText;
        int at;
        qreal width;
        qreal dpr;
        bool widthIsWindow;
        bool showThumbs;
    } pdf {!m_pagesTextFor.isEmpty(), m_pagesAt, m_pages.viewWidth(), m_pages.viewScale(), false, s_pdfThumbnails};
    if (pdf.width <= 0) { // the first
        const QScreen* screen = m_standalone && m_screen ? m_screen.data() : m_launcher ? m_launcher->screen() : nullptr;
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        pdf.width = !m_userSize.isEmpty() ? m_userSize.width() : m_standalone ? kPagesWidthAlone : kPagesWidth;
        pdf.dpr = screen ? screen->devicePixelRatio() : 1;
        pdf.widthIsWindow = true;
    }
    const bool noHandler = !m_noHandlerFor.isEmpty();
    const std::optional<PendingFailure> failed = m_failedHandler;
    if (m_failedHandler)
        m_failedHandler->recorded = true;
    QPointer<FilePreview> self(this);
    const auto stale = [self, generation] { return !self || self->m_generation.load() != generation; };
    // Text as rows: a line a row, long ones in pieces (never splitting a
    // surrogate pair).
    // Each row's colours by the kind of file it is, and where the words
    // searched for are in it (GitHub #291).
    const syntax::Language language = syntax::languageFor(item.name.isEmpty() ? item.path : item.name);
    const QStringList words = item.words;
    const auto split = [language, words](const QString& text, Loaded& loaded) {
        const QStringList lines = text.split(u'\n');
        int count = static_cast<int>(lines.size());
        if (count > 1 && lines.last().isEmpty())
            --count; // the end of the last line, not a line
        loaded.lineCount = count;
        syntax::State state;
        for (int i = 0; i < count; ++i) {
            const QString& line = lines[i];
            qsizetype at = 0;
            do {
                qsizetype n = std::min(kPieceChars, line.size() - at);
                if (at + n < line.size() && line[at + n - 1].isHighSurrogate())
                    --n;
                const QStringView piece = QStringView(line).mid(at, n);
                QList<int> spans;
                for (const syntax::Span& span : syntax::highlight(language, piece, state))
                    spans << span.start << span.length << static_cast<int>(span.kind);
                QList<int> marks;
                for (const syntax::Found& found : syntax::findWords(piece, words))
                    marks << found.start << found.length;
                if (!marks.isEmpty() && loaded.firstMark < 0)
                    loaded.firstMark = static_cast<int>(loaded.lines.size());
                loaded.spans.append(std::move(spans));
                loaded.marks.append(std::move(marks));
                loaded.lines.append(line.mid(at, n));
                loaded.numbers.append(at == 0 ? i + 1 : 0);
                loaded.rows += std::max<int>(1, static_cast<int>((n + 99) / 100));
                at += n;
            } while (at < line.size());
        }
        return count;
    };
    if (mode != LoadMode::Hex && mode != LoadMode::LeaveHex) {
        m_hexFacts.reset();
        m_hexView.reset();
    }
    const auto cached = mode == LoadMode::Hex ? m_hexView : m_hexFacts;
    // Snapshot only the declarative rules. Disabling or removing the plugin
    // takes effect on the next load, also in Space and embedded previews.
    QJsonObject embeddedPng;
    if (designCatalog && designCatalog->enabled(u"winshun.design")) {
        const auto* entry = designCatalog->find(u"winshun.design");
        if (entry && entry->manifest)
            embeddedPng = entry->manifest->embeddedPng;
    }
    Lane* const lane = laneForNext();
    lane->worker.post([self, lane, item, cached, textTypes, noHandler, failed, generation, stale, split, language, pdf, mode,
                          embeddedPng, drives = m_drives] {
        if (stale())
            return;
        // What the thread is at, until this file is done with (however it ends).
        struct At {
            Lane* lane;
            ~At()
            {
                lane->since = 0;
                lane->step = "";
            }
        } const at {lane};
        const auto step = [lane](const char* what) { lane->step = what; };
        step("starting");
        lane->since = steadyMs();
        if (!item.inPlace()) {
            std::unique_lock lock(g_readProbeMutex);
            if (const auto probe = g_readProbe) {
                lock.unlock();
                probe(item.path);
            }
        }
        auto loaded = std::make_shared<Loaded>();
        // What is read: the file asked for, or, on a drive letter this process
        // does not have (run as administrator, without the user's network
        // drives), the share behind it (GitHub #702).
        step("its drive");
        const std::wstring asked = QString(item.path).replace(u'/', u'\\').toStdWString();
        const std::wstring native = item.inPlace() ? asked : jumptargets::destination(asked, false, drives);
        const QString path = native == asked ? item.path : QString::fromStdWString(native);
        const auto deliver = [self, generation, loaded] {
            QMetaObject::invokeMethod(self, [self, generation, loaded] {
                if (self)
                    self->apply(generation, loaded);
            }, Qt::QueuedConnection);
        };
        loaded->source = path;
        loaded->isDir = item.isDir;
        WIN32_FILE_ATTRIBUTE_DATA data {};
        step("the file's attributes");
        if (!item.message.isEmpty()) {
            loaded->message = item.message;
        } else if (item.text) {
            // A plugin's own text (GitHub #202): its start, as a text file's.
            QString text = item.text->left(static_cast<qsizetype>(kTextBytes / 2));
            text.replace(u"\r\n"_s, u"\n"_s);
            text.replace(u'\r', u'\n');
            if (text.isEmpty()) {
                loaded->message = QCoreApplication::translate("ws::FilePreview", "插件没有提供内容");
            } else {
                loaded->kind = Text;
                const int count = split(text, *loaded);
                loaded->summary = text.size() < item.text->size()
                    ? QCoreApplication::translate("ws::FilePreview", "插件提供的文字 · 前 %n 行", nullptr, count)
                    : QCoreApplication::translate("ws::FilePreview", "插件提供的文字 · %n 行", nullptr, count);
            }
        } else if (!item.archiveMember.isEmpty()) {
            // Virtual entries never reach a shell handler, the external preview
            // engines, or a disk path constructed from an untrusted entry name.
            step("a file inside an archive (the document reader)");
            const auto tr = [](const char* text, int n = -1) {
                return QCoreApplication::translate("ws::FilePreview", text, nullptr, n);
            };
            const QString ext = QFileInfo(item.name).suffix().toLower();
            std::string member = item.archiveMember.toStdString();
            int index = item.archiveIndex;
            const auto readEntry = [&]() -> QString {
                using extractproto::Status;
                const auto error = [&](Status status, bool retry) {
                    if (retry)
                        return extractorStartMessage(previewReader().lastStartFailure());
                    if (status == Status::Encrypted)
                        return tr("文件已加密，请解压后再查看");
                    if (status == Status::Unsupported)
                        return tr("文件超过 64 MB，请解压后再查看");
                    return tr("无法读取此文件，压缩包可能已更改或损坏");
                };
                if ((!isPicture(ext) && !isText(ext, textTypes) && ext != u"pdf") || !isArchive(QFileInfo(path).suffix().toLower()))
                    return tr("暂不支持在压缩包内预览此类文件");
                if (index < 0) {
                    // Explorer gives the parsing path, not the entry index. A
                    // duplicate or incomplete listing cannot identify it safely.
                    auto listing = previewReader().listArchive(native, kArchiveTime, stale);
                    if (listing.status != Status::Ok)
                        return error(listing.status == Status::Unsupported ? Status::Broken : listing.status, listing.retry);
                    if (listing.list.cut != archiveproto::Cut::None)
                        return tr("无法唯一确定压缩包内的文件，请在压缩包清单中选择");
                    for (std::size_t i = 0; i < listing.list.members.size(); ++i) {
                        const auto& entry = listing.list.members[i];
                        if (entry.folder || QString::fromStdString(entry.path).replace(u'/', u'\\') != item.archiveMember)
                            continue;
                        if (index >= 0)
                            return tr("无法唯一确定压缩包内的文件，请在压缩包清单中选择");
                        index = static_cast<int>(i);
                        member = entry.path;
                        if (entry.locked)
                            return error(Status::Encrypted, false);
                    }
                    if (index < 0)
                        return error(Status::Broken, false);
                }
                if (stale())
                    return {};
                const auto ordinal = static_cast<std::uint32_t>(index);
                if (ext == u"pdf") {
                    auto why = openPages(*loaded, native, item.words, 0, pdf.width, pdf.dpr, pdf.widthIsWindow,
                        pdf.showThumbs, stale, member, ordinal);
                    if (why.isEmpty()) {
                        loaded->kind = Pages;
                        loaded->summary = tr("%n 页", static_cast<int>(loaded->pdf.reader->sizes().size()));
                    }
                    return why;
                }
                const auto read = previewReader().readArchiveMember(native, member, ordinal, stale);
                if (read.status != Status::Ok)
                    return error(read.status, read.retry);
                if (isPicture(ext)) {
                    loaded->image = decodePictureData(QByteArray::fromRawData(read.bytes.data(), static_cast<qsizetype>(read.bytes.size())),
                        kLargestPicture, &loaded->imageSize, 0, nullptr, kArchivePicturePixels);
                    if (loaded->image.isNull())
                        return tr("这张图片显示不了：这台电脑读不了它的格式，或者它已经损坏");
                    loaded->kind = Picture;
                    loaded->summary = sizeText(read.bytes.size());
                    return {};
                }
                // Markdown and HTML are displayed as plain source. In particular
                // do not resolve relative resources against the archive's folder.
                const auto head = filetext::decodeHead(std::string_view(read.bytes).substr(0, kTextBytes), read.bytes.size());
                if (head.status != filetext::Status::Ok)
                    return tr("暂不支持在压缩包内预览此类文件");
                if (head.text.isEmpty())
                    return tr("空文件");
                loaded->kind = Text;
                const int count = split(head.text, *loaded);
                loaded->summary = head.cut ? tr("前 %n 行", count) : tr("%n 行", count);
                return {};
            };
            loaded->message = readEntry();
        } else if (!::GetFileAttributesExW(native.c_str(), GetFileExInfoStandard, &data)) {
            const DWORD error = ::GetLastError();
            const bool lettered = asked.size() > 1 && asked[1] == L':';
            const UINT type = lettered ? drives.driveType(std::wstring {asked[0], L':', L'\\'}) : DRIVE_UNKNOWN;
            const bool elevated = integrity::processElevated();
            // Why, in the log for whoever reports it: never the file's name. Not
            // for a file that is simply no longer on a disk of this PC.
            if (type != DRIVE_FIXED || (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND))
                qWarning("WinShun: the preview cannot read a file: error %lu, drive type %u%s%s", error, type,
                    path != item.path ? ", by its share" : "", elevated ? ", run as administrator" : "");
            loaded->message = unreadable(error, path != item.path ? DRIVE_REMOTE : type, elevated, item.path);
        } else {
            // Even a metadata query may block on a network share. Use the
            // reader's original stamp, never a later stat on the UI thread.
            loaded->attributes = data;
            if (cached && cached->source == path && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                const auto& old = cached->attributes;
                if (old.dwFileAttributes == data.dwFileAttributes && old.nFileSizeHigh == data.nFileSizeHigh
                    && old.nFileSizeLow == data.nFileSizeLow && !::CompareFileTime(&old.ftLastWriteTime, &data.ftLastWriteTime)
                    && !::CompareFileTime(&old.ftCreationTime, &data.ftCreationTime)) {
                    static_cast<HexSide&>(*loaded) = *cached;
                    deliver();
                    return;
                }
            }
            const bool isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            loaded->isDir = isDir;
            const qint64 bytes = (static_cast<qint64>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            const QString suffix = isDir ? QString() : QFileInfo(item.path).suffix().toLower();
            step("the name of its type (the shell)");
            const QString type = fileTypeName(path, isDir);
            const QString modified = timeText(data.ftLastWriteTime);
            QStringList summary {type};
            if (!isDir)
                summary.append(sizeText(static_cast<std::uint64_t>(bytes)));
            summary.append(modified);
            const auto mediaSummary = [&](qint64 duration, QSize dimensions = {}) {
                // In a narrow header keep the length and dimensions (or file
                // size), leaving out the shell type and modification date.
                if (!dimensions.isEmpty())
                    summary.insert(1, u"%1 × %2"_s.arg(dimensions.width()).arg(dimensions.height()));
                if (duration > 0)
                    summary.insert(1, durationText(duration));
                loaded->textSummary = summary.mid(1, duration > 0 ? 2 : 1).join(u" · "_s);
            };
            const auto fact = [&](const QString& label, const QString& value) {
                if (!value.isEmpty())
                    loaded->facts << label << value;
            };
            constexpr DWORD kNotHere = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
            const bool cloudOnly = (data.dwFileAttributes & kNotHere) != 0;
            loaded->spreadsheet = !cloudOnly && contenttable::isSpreadsheetSuffix(suffix);
            if (isDir && !cloudOnly && (data.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)))
                loaded->folderIcon = shellname::folderIcon(path);
            bool done = false;
            QString archiveWhy; // an archive that could not be listed: why, among its facts
            const bool isPdf = suffix == u"pdf";
            QString pdfWhy; // a PDF whose pages could not be shown: why, among its facts
            QString docWhy; // a document whose text could not be read: why, among its facts
            QString hexWhy; // a binary file whose head bytes could not be read: why, among its facts
            const auto readDesignPreview = [&] {
                const QString member = embeddedPng.value(suffix).toString();
                if (member.isEmpty() || stale())
                    return false;
                step("reading the embedded design preview (the document reader)");
                const auto read = previewReader().readArchiveMember(native, member.toStdString(), std::nullopt, stale);
                if (read.status != extractproto::Status::Ok || stale() || !read.bytes.starts_with("\x89PNG\r\n\x1a\n"))
                    return false;
                constexpr qint64 maxPixels = 4 * 1024 * 1024;
                QImage image = decodePictureData(QByteArray::fromRawData(read.bytes.data(), static_cast<qsizetype>(read.bytes.size())),
                    kLargestPicture, nullptr, 0, nullptr, maxPixels);
                if (image.isNull())
                    return false;
                loaded->kind = Picture;
                loaded->imageSize = image.size();
                loaded->image = std::move(image);
                return true; // its pixel size is not the drawing's dimensions
            };
            const auto readHex = [&] {
                step("reading binary bytes");
                if (bytes == 0) {
                    loaded->kind = Message;
                    loaded->message = FilePreview::tr("空文件");
                    return true;
                }
                const HexReadResult hex = readHexHead(native, kHexPreviewBytes);
                if (stale())
                    return false;
                if (!hex.ok()) {
                    qWarning("WinShun: hex preview failed for .%s (error %lu)", qUtf8Printable(suffix), hex.error);
                    diagnostics::record(u"preview-hex-read"_s,
                        {{u"ext"_s, suffix}, {u"error"_s, static_cast<qint64>(hex.error)}});
                    if (mode == LoadMode::Hex) {
                        loaded->hexAvailable = true;
                        loaded->hexMode = true; // allow switching back to Facts
                        loaded->kind = Message;
                        loaded->message = hexReadError(hex.error);
                        return true;
                    }
                    hexWhy = hexReadError(hex.error);
                    return false;
                }
                if (hex.bytes.isEmpty()) {
                    loaded->kind = Message;
                    loaded->message = FilePreview::tr("空文件");
                    return true;
                }
                loaded->kind = Hex;
                loaded->hexAvailable = true;
                loaded->hexMode = true;
                loaded->hexBytes = hex.bytes;
                loaded->hexTotalBytes = hex.totalBytes;
                const QString part = hex.truncated()
                    ? FilePreview::tr("前 %1").arg(sizeText(static_cast<std::uint64_t>(hex.bytes.size())))
                    : FilePreview::tr("十六进制");
                summary.insert(1, part);
                loaded->textSummary = hex.truncated()
                    ? FilePreview::tr("十六进制 · 前 %1").arg(sizeText(static_cast<std::uint64_t>(hex.bytes.size())))
                    : FilePreview::tr("十六进制 · %1").arg(sizeText(static_cast<std::uint64_t>(hex.totalBytes)));
                return true;
            };
            const auto readTable = [&] {
                step("reading spreadsheet cells (the document reader)");
                auto result = previewReader().extractTableFile(native, kDocumentBytes, stale);
                if (stale())
                    return false;
                if (result.status != extractproto::Status::Ok || result.workbook.sheets.empty()) {
                    if (mode == LoadMode::Table) {
                        loaded->tableMode = true; // the user can switch back from the error
                        loaded->message = tableReadError(result);
                    }
                    return false;
                }
                loaded->tableMode = true;
                loaded->kind = Table;
                if (result.workbook.truncated)
                    summary.prepend(FilePreview::tr("仅显示部分单元格"));
                loaded->workbook = std::make_shared<const tableproto::Workbook>(std::move(result.workbook));
                return true;
            };
            if (mode == LoadMode::Table && loaded->spreadsheet) {
                readTable();
                if (stale())
                    return;
                done = true;
            } else if (mode == LoadMode::Hex && !isDir && !cloudOnly) {
                readHex();
                if (stale())
                    return;
                done = true;
            } else if (isDir) {
                step("counting what the folder holds");
                bool more = false;
                const bool remote = native.starts_with(L"\\\\")
                    || (native.size() >= 3 && native[1] == L':' && ::GetDriveTypeW(native.substr(0, 3).c_str()) == DRIVE_REMOTE);
                const bool sample = !remote && !cloudOnly && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
                const auto [folders, files] = countFolder(path, &more, sample ? &loaded->folderThumbnails : nullptr, stale);
                const QString holds = folders + files == 0 ? QCoreApplication::translate("ws::FilePreview", "空文件夹")
                    : more ? QCoreApplication::translate("ws::FilePreview", "%1 项以上").arg(kFolderItemsCounted)
                    : folders == 0 ? QCoreApplication::translate("ws::FilePreview", "%n 个文件", nullptr, files)
                    : files == 0 ? QCoreApplication::translate("ws::FilePreview", "%n 个文件夹", nullptr, folders)
                                 : QCoreApplication::translate("ws::FilePreview", "%1 个文件夹，%2 个文件").arg(folders).arg(files);
                summary.insert(1, holds);
                fact(QCoreApplication::translate("ws::FilePreview", "包含"), holds);
                // Directory tree preview for non-empty, locally accessible folders (#843).
                if (!cloudOnly && folders + files > 0 && !stale()) {
                    step("listing the folder tree");
                    archivetree::FolderScanOptions scanOptions;
                    if (remote) {
                        scanOptions.maxEntries = 500;
                        scanOptions.maxDepth = 2;
                        scanOptions.timeLimit = std::chrono::milliseconds(500);
                    }
                    const archivetree::FolderScan scanned = archivetree::listFolder(native, scanOptions, stale);
                    if (!scanned.members.empty() && !stale()) {
                        const auto tr = [](const char* text, int n = -1) {
                            return QCoreApplication::translate("ws::FilePreview", text, nullptr, n);
                        };
                        const archivetree::Tree tree = archivetree::build(scanned.members, kArchiveRows);
                        loaded->kind = Archive;
                        loaded->archive.reserve(static_cast<qsizetype>(tree.rows.size()));
                        for (const archivetree::Row& row : tree.rows) {
                            ArchiveRows::Row made;
                            made.name = QString::fromUtf8(row.name.data(), static_cast<qsizetype>(row.name.size()));
                            made.depth = static_cast<int>(row.depth);
                            made.folder = row.folder;
                            made.end = static_cast<int>(row.end);
                            if (row.more > 0) {
                                made.more = true;
                                made.name = tr("还有 %n 项没有显示", static_cast<int>(row.more));
                                loaded->archive.append(std::move(made));
                                continue;
                            }
                            if (!row.folder || row.size > 0)
                                made.size = sizeText(row.size);
                            if (row.folder)
                                made.items = tr("%n 项", static_cast<int>(row.items));
                            loaded->archive.append(std::move(made));
                        }
                        loaded->archiveOpen = static_cast<int>(archivetree::openDepth(tree, kArchiveOpenRows));
                        const int treeFiles = static_cast<int>(tree.files);
                        const int treeFolders = static_cast<int>(tree.folders);
                        QString treeHolds = treeFolders == 0 ? tr("%n 个文件", treeFiles)
                            : treeFiles == 0 ? tr("%n 个文件夹", treeFolders)
                                             : tr("%1，%2").arg(tr("%n 个文件夹", treeFolders)).arg(tr("%n 个文件", treeFiles));
                        if (tree.bytes > 0)
                            treeHolds += u"  ·  "_s + sizeText(tree.bytes);
                        loaded->archiveSummary = treeHolds;
                        QStringList notes;
                        if (scanned.cutByTime)
                            notes << tr("文件夹较大，一时读不完，下面只是已经读到的部分");
                        else if (scanned.cutByCount)
                            notes << tr("里面的文件太多，下面只是读到的部分");
                        if (scanned.cutByDepth)
                            notes << tr("子目录层级较深，下面只展开到前 %1 层").arg(scanOptions.maxDepth);
                        if (tree.hidden > 0)
                            notes << tr("还有 %n 项没有显示", static_cast<int>(tree.hidden));
                        loaded->archiveNote = notes.join(u"  ·  "_s);
                        done = true;
                    }
                }
            } else if (!cloudOnly && isVideo(suffix) && VideoView::available()) {
                // Played in the window (VideoView, from the path); here its
                // size for the window's, its length, and a first picture
                // (the shell's thumbnail) until the video's own is up.
                step("its size and length (the shell)");
                const VideoProps props = videoProps(native);
                loaded->kind = Video;
                loaded->imageSize = props.size;
                mediaSummary(props.duration, props.size);
                if (!stale()) {
                    step("its thumbnail (the shell)");
                    loaded->image = FileIconProvider::largeImage(path, kThumbnailPx);
                }
                done = true;
            } else if (!cloudOnly && isAudio(suffix) && VideoView::available()) {
                // Played as a video is; its cover (only a real one: none, and
                // the window draws a note) and its tags where the picture is.
                step("its tags and length (the shell)");
                const AudioProps props = audioProps(native);
                loaded->kind = Audio;
                mediaSummary(props.duration);
                fact(QCoreApplication::translate("ws::FilePreview", "标题"), props.title);
                fact(QCoreApplication::translate("ws::FilePreview", "艺术家"), props.artist);
                fact(QCoreApplication::translate("ws::FilePreview", "专辑"), props.album);
                if (!stale()) {
                    step("its cover (the shell)");
                    loaded->image = FileIconProvider::thumbnail(path, kThumbnailPx, false);
                }
                done = true;
            } else if (!cloudOnly && isPicture(suffix)) {
                step("decoding the picture");
                QSize original;
                QImage image = decodePictureFile(QString::fromStdWString(native), kLargestPicture, &original);
                if (!image.isNull()) {
                    loaded->kind = Picture;
                    loaded->imageSize = image.size();
                    summary.insert(1, u"%1 × %2"_s.arg(original.width()).arg(original.height()));
                    loaded->image = std::move(image);
                    done = true;
                }
            } else if (!cloudOnly && isDrawn(suffix)) {
                // One that cannot be drawn (an old .ai without a PDF part, a
                // 32-bit .psd) goes on to whatever handler it has.
                step("drawing it (the document reader)");
                DocExtractor::Rendered drawn = previewReader().renderFile(native, static_cast<std::uint32_t>(kLargestPicture), stale);
                if (drawn.status == extractproto::Status::Ok) {
                    // The picture keeps the bytes it came in (64 MB at the most: no second copy).
                    auto* pixels = new std::string(std::move(drawn.bgra));
                    QImage image(reinterpret_cast<const uchar*>(pixels->data()), static_cast<int>(drawn.size.width),
                        static_cast<int>(drawn.size.height), static_cast<qsizetype>(drawn.size.width) * 4, QImage::Format_RGB32,
                        [](void* bytes) { delete static_cast<std::string*>(bytes); }, pixels);
                    loaded->kind = Picture;
                    loaded->imageSize = image.size();
                    if (suffix != u"ai") // a picture's pixels; a drawing has no size in them
                        summary.insert(1, u"%1 × %2"_s.arg(drawn.size.fullWidth).arg(drawn.size.fullHeight));
                    loaded->image = std::move(image);
                    done = true;
                }
            } else if (!cloudOnly && isArchive(suffix)) {
                // What is inside it (GitHub #739): listed in the document
                // reader's process, for the archive is anyone's. One that
                // cannot be listed goes on to its facts, with the reason.
                step("listing what is inside it (the document reader)");
                const DocExtractor::Listed listed = previewReader().listArchive(native, kArchiveTime, stale);
                const auto tr = [](const char* text, int n = -1) { return QCoreApplication::translate("ws::FilePreview", text, nullptr, n); };
                switch (listed.status) {
                case extractproto::Status::Ok: {
                    if (stale())
                        break;
                    step("the tree of what is inside it");
                    const archivetree::Tree tree = archivetree::build(listed.list.members, kArchiveRows);
                    if (tree.files + tree.folders == 0 && listed.list.cut == archiveproto::Cut::None) {
                        loaded->kind = Message;
                        loaded->message = tr("压缩包里没有文件");
                        done = true;
                        break;
                    }
                    loaded->kind = Archive;
                    loaded->archive.reserve(static_cast<qsizetype>(tree.rows.size()));
                    for (const archivetree::Row& row : tree.rows) {
                        ArchiveRows::Row made;
                        made.name = QString::fromUtf8(row.name.data(), static_cast<qsizetype>(row.name.size()));
                        made.depth = static_cast<int>(row.depth);
                        made.folder = row.folder;
                        made.locked = row.locked;
                        made.end = static_cast<int>(row.end);
                        if (row.more > 0) {
                            made.more = true;
                            made.name = tr("还有 %n 项没有显示", static_cast<int>(row.more));
                            loaded->archive.append(std::move(made));
                            continue;
                        }
                        if (!row.folder || row.size > 0)
                            made.size = sizeText(row.size);
                        if (row.folder)
                            made.items = tr("%n 项", static_cast<int>(row.items));
                        if (!row.folder && !row.locked && row.member < listed.list.members.size()) {
                            const auto ext = QFileInfo(made.name).suffix().toLower();
                            if (isPicture(ext)) {
                                made.picture = static_cast<int>(loaded->archivePictures.size());
                                loaded->archivePictures.append({listed.list.members[row.member].path, row.member, made.name});
                            } else if (ext == u"pdf" || isText(ext, textTypes)) {
                                made.document = static_cast<int>(loaded->archiveDocuments.size());
                                loaded->archiveDocuments.append({listed.list.members[row.member].path, row.member, made.name});
                            }
                        }
                        loaded->archive.append(std::move(made));
                    }
                    loaded->archivePath = native;
                    loaded->archiveOpen = static_cast<int>(archivetree::openDepth(tree, kArchiveOpenRows));
                    const int files = static_cast<int>(tree.files);
                    const int folders = static_cast<int>(tree.folders);
                    QString holds = folders == 0 ? tr("%n 个文件", files)
                        : files == 0 ? tr("%n 个文件夹", folders)
                                     : tr("%1，%2").arg(tr("%n 个文件夹", folders)).arg(tr("%n 个文件", files));
                    if (tree.bytes > 0)
                        holds += u"  ·  "_s + tr("解压后 %1").arg(sizeText(tree.bytes));
                    loaded->archiveSummary = holds;
                    QStringList notes;
                    switch (listed.list.cut) {
                    case archiveproto::Cut::Time: notes << tr("压缩包很大，一时读不完，下面只是已经读到的部分"); break;
                    case archiveproto::Cut::Count: notes << tr("里面的文件太多，下面只是读到的部分"); break;
                    case archiveproto::Cut::Damaged: notes << tr("压缩包不完整或已损坏，下面只是读到的部分"); break;
                    case archiveproto::Cut::None: break;
                    }
                    if (tree.hidden > 0)
                        notes << tr("还有 %n 项没有显示", static_cast<int>(tree.hidden));
                    if (tree.anyLocked)
                        notes << tr("文件内容加了密码，解压时要输入");
                    loaded->archiveNote = notes.join(u"  ·  "_s);
                    done = true;
                    break;
                }
                case extractproto::Status::Encrypted:
                    archiveWhy = tr("文件名也加了密码，要输入密码才看得到");
                    break;
                case extractproto::Status::Unsupported:
                case extractproto::Status::Broken:
                    if (!isSingleFileKind(suffix))
                        archiveWhy = tr("读不出来：文件已损坏，或是不支持的格式");
                    break;
                default:
                    archiveWhy = listed.retry ? extractorStartMessage(previewReader().lastStartFailure())
                                              : tr("没能读出来");
                    break;
                }
            } else if (!cloudOnly && !embeddedPng.isEmpty() && readDesignPreview()) {
                done = true;
            } else if (!cloudOnly && mode != LoadMode::LeaveHex && isHexBinarySuffix(suffix) && !textTypes.contains(suffix)) {
                done = readHex();
            } else if (!cloudOnly && !isPdf && mode != LoadMode::LeaveHex
                // A spreadsheet export can be HTML. Let the document reader try
                // its cells and then its text, before treating markup as plain text.
                && !(noHandler && loaded->spreadsheet && bytes <= kDocumentBytes)
                && (isText(suffix, textTypes) || suffix.isEmpty() || noHandler || !PreviewHost::handlerFor(path))) {
                // A text kind; or no extension, or nothing else would show
                // it: text if it reads as text.
                step("reading its text");
                const filetext::Head head = filetext::readHead(native, kTextBytes);
                if (head.status == filetext::Status::Ok && head.text.isEmpty()) {
                    loaded->kind = Message;
                    loaded->message = QCoreApplication::translate("ws::FilePreview", "空文件");
                    done = true;
                } else if (head.status == filetext::Status::Ok) {
                    loaded->kind = Text;
                    step("its lines and their colours");
                    const int count = split(head.text, *loaded);
                    if (language == syntax::Language::Markdown && head.text.size() <= markdownpreview::kMostChars) {
                        loaded->markdownBase = QUrl::fromLocalFile(QFileInfo(path).absolutePath() + u'/');
                        loaded->markdownDoc = markdownpreview::prepare(head.text, loaded->markdownBase);
                    }
                    QString encoding;
                    switch (head.encoding) {
                    case filetext::HeadEncoding::Utf8: encoding = u"UTF-8"_s; break;
                    case filetext::HeadEncoding::Utf8Bom: encoding = u"UTF-8 BOM"_s; break;
                    case filetext::HeadEncoding::Utf16LE: encoding = u"UTF-16 LE"_s; break;
                    case filetext::HeadEncoding::Utf16BE: encoding = u"UTF-16 BE"_s; break;
                    case filetext::HeadEncoding::Ansi:
                        encoding = head.codePage == 936 ? u"GBK"_s : head.codePage == 950 ? u"Big5"_s : u"ANSI %1"_s.arg(head.codePage);
                        break;
                    }
                    const QString lines = head.cut ? QCoreApplication::translate("ws::FilePreview", "前 %n 行", nullptr, count)
                                                   : QCoreApplication::translate("ws::FilePreview", "%n 行", nullptr, count);
                    summary.insert(1, encoding);
                    summary.insert(2, lines);
                    loaded->textSummary = encoding + u" · " + lines;
                    done = true;
                }
            }
            // Downloaded from the internet (the mark of the web): Explorer's
            // preview pane does not hand such a file to its handler (a
            // document can make it fetch from a server, and so give away the
            // user's sign-in, KB5070960); nor does Win顺.
            step("where it came from, and its preview handler");
            const bool fromInternet = !done && !isDir && !cloudOnly && fromTheInternet(native);
            const bool pdfAsText = isPdf && pdf.asText;
            if (!done && !isDir && !cloudOnly && !isPdf && !noHandler && !fromInternet) {
                if (const std::optional<QUuid> handler = PreviewHost::handlerFor(path)) {
                    loaded->kind = Handler;
                    loaded->handler = *handler;
                    // Under the handler's window until that has drawn (Word
                    // and Edge take their time): the thumbnail Windows has
                    // of it already, else its icon. Never one made now.
                    step("its thumbnail, if Windows has one (the shell)");
                    loaded->image = FileIconProvider::largeImage(path, kThumbnailPx, true);
                    done = true;
                }
            }
            // PDFs are always drawn page by page in Win顺's own restricted,
            // offline document reader (GitHub #813) so every PDF gets instant
            // opening, sidebar thumbnails, a scrollbar, keyword highlights and
            // text-mode switching regardless of installed COM handlers.
            if (!done && isPdf && !cloudOnly && !pdfAsText) {
                step("its pages (the document reader)");
                pdfWhy = openPages(*loaded, native, item.words, pdf.at, pdf.width, pdf.dpr, pdf.widthIsWindow, pdf.showThumbs, stale);
                done = pdfWhy.isEmpty();
                if (done) {
                    loaded->kind = Pages;
                    summary.insert(1, QCoreApplication::translate("ws::FilePreview", "%n 页", nullptr,
                        static_cast<int>(loaded->pdf.reader->sizes().size())));
                }
            }
            // Not drawn by a handler, though it has one or is a document that
            // should: why, said under it.
            if (!done && !isDir && !cloudOnly && !isPdf) {
                if (noHandler || PreviewHost::gaveUpOn(path)) {
                    const bool skippedEarlier = !noHandler;
                    PreviewHost::Failure why;
                    QUuid clsid;
                    if (failed) {
                        why.step = static_cast<PreviewHost::Failure::Step>(failed->step);
                        why.error = failed->error;
                        why.detail = failed->detail;
                        why.viaHelper = failed->viaHelper;
                        clsid = failed->handler;
                    } else {
                        why.step = PreviewHost::Failure::NoAnswer;
                    }
                    const PreviewHost::HandlerInfo info = PreviewHost::inspect(path, clsid, true);
                    // The host has already tried registered alternatives. Leaving the grid
                    // explicitly must reveal the repair instructions and Retry, not reopen it.
                    std::optional<bool> tableFallback;
                    if (loaded->spreadsheet && mode != LoadMode::LeaveTable && !fromInternet && bytes <= kDocumentBytes
                        && PreviewHost::missingRegistration(why) && info.isWps() && !stale()) {
                        done = readTable();
                        if (stale())
                            return;
                        tableFallback = done;
                        if (done) {
                            if (!loaded->workbook->truncated)
                                summary.prepend(FilePreview::tr("内置表格"));
                            loaded->textSummary = summary.first();
                        }
                    }
                    if (!done) {
                        loaded->plain = HandlerFailed;
                        loaded->plainNote = PreviewHost::failureMessage(why, info, skippedEarlier);
                    }
                    if (failed && !failed->recorded)
                        recordPreviewFailure(why, info, integrity::processElevated(), tableFallback);
                } else if (const bool has = PreviewHost::handlerFor(path).has_value(); has && fromInternet) {
                    loaded->plain = FromInternet;
                } else if (!has && isDocumentPath(native) && !path.endsWith(u".epub", Qt::CaseInsensitive)
                    && !path.endsWith(u".rtf", Qt::CaseInsensitive) && !path.endsWith(u".ofd", Qt::CaseInsensitive)) {
                    loaded->plain = NoHandler; // (an e-book, RTF or OFD has no Office handler to wish for: its text is shown)
                    loaded->plainNote = PreviewHost::noHandlerMessage(PreviewHost::inspect(path, {}, false));
                }
            }
            // A document nothing here shows (no Office, only WPS; its handler
            // failed; or it came from the internet): its text, read in the
            // document reader's locked-down process.
            if (!done && !isDir && !cloudOnly && !stale() && isDocumentPath(native)) {
                step("reading its text (the document reader)");
                const DocExtractor::Result read = previewReader().extractFile(native, kDocumentBytes, stale);
                if (read.status == extractproto::Status::Ok) {
                    const DocumentLines lines = documentLines(read.text, static_cast<qsizetype>(kTextBytes / 2));
                    if (!lines.text.trimmed().isEmpty() && !stale()) {
                        step("its lines and their colours");
                        loaded->kind = Text;
                        split(lines.text, *loaded);
                        for (int& number : loaded->numbers) {
                            if (number > 0)
                                number = lines.numbers.value(number - 1);
                        }
                        summary.insert(1, QCoreApplication::translate("ws::FilePreview", "只显示文字"));
                        // Where its pages were being looked at; one with no text has no heading.
                        for (int page = pdfAsText ? pdf.at + 1 : 0; page > 1 && loaded->startRow < 0; --page)
                            loaded->startRow = static_cast<int>(loaded->lines.indexOf(pageHeading(page)));
                        done = true;
                    }
                }
                loaded->pagesAsText = pdfAsText;
                if (done && !pdfWhy.isEmpty()) { // its text only, for its pages could not be drawn: said under it
                    loaded->plain = HandlerFailed;
                    loaded->plainNote = pdfWhy;
                }
                if (!done && pdfAsText) {
                    loaded->kind = Message;
                    loaded->message = read.large
                        ? QCoreApplication::translate("ws::FilePreview", "这份 PDF 太大（超过 64 MB），没有读取里面的文字")
                        : read.retry
                        ? extractorStartMessage(previewReader().lastStartFailure())
                        : read.status == extractproto::Status::NoText || read.status == extractproto::Status::Ok
                        ? QCoreApplication::translate("ws::FilePreview", "这份 PDF 里没有可以复制的文字，多半是扫描的图片")
                        : QCoreApplication::translate("ws::FilePreview", "没能读出这份 PDF 里的文字");
                    done = true;
                } else if (!done && !pdfAsText) {
                    docWhy = read.large
                        ? QCoreApplication::translate("ws::FilePreview", "超过 64 MB，没有读取里面的文字，请直接打开查看")
                        : read.retry
                        ? extractorStartMessage(previewReader().lastStartFailure())
                        : read.status == extractproto::Status::Encrypted
                        ? QCoreApplication::translate("ws::FilePreview", "文档已加密，请打开并输入密码查看")
                        : read.status == extractproto::Status::NoText || read.status == extractproto::Status::Ok
                        ? (isPresentationSuffix(suffix)
                                  ? QCoreApplication::translate("ws::FilePreview",
                                      "没有可提取的文字（可能主要是图片），暂不支持内置幻灯片排版预览，请直接打开查看")
                                  : QCoreApplication::translate("ws::FilePreview", "没有可提取的文字，请直接打开查看"))
                        : QCoreApplication::translate("ws::FilePreview", "没能读出里面的文字（格式不支持、文件被占用或已损坏），请直接打开查看");
                }
            }
            if (!done) {
                loaded->kind = Facts;
                if (!isDir && !cloudOnly && bytes > 0 && loaded->plain == Formatted
                    && archiveWhy.isEmpty() && pdfWhy.isEmpty() && docWhy.isEmpty())
                    loaded->hexAvailable = true;
                fact(QCoreApplication::translate("ws::FilePreview", "类型"), type);
                fact(QCoreApplication::translate("ws::FilePreview", "里面的文件"), archiveWhy);
                fact(QCoreApplication::translate("ws::FilePreview", "预览"), !pdfWhy.isEmpty() ? pdfWhy : !docWhy.isEmpty() ? docWhy : hexWhy);
                if (!isDir)
                    fact(QCoreApplication::translate("ws::FilePreview", "大小"), sizeText(static_cast<std::uint64_t>(bytes)) + (bytes >= 1024 ? u" (%1 B)"_s.arg(QLocale().toString(bytes)) : QString()));
                fact(QCoreApplication::translate("ws::FilePreview", "修改时间"), modified);
                fact(QCoreApplication::translate("ws::FilePreview", "创建时间"), timeText(data.ftCreationTime));
                fact(QCoreApplication::translate("ws::FilePreview", "位置"), QFileInfo(item.path).absolutePath().replace(u'/', u'\\'));
                if (cloudOnly)
                    fact(QCoreApplication::translate("ws::FilePreview", "状态"), QCoreApplication::translate("ws::FilePreview", "仅在云端，未下载到这台电脑"));
                else if (loaded->plain == Formatted && !stale()) {
                    step("its thumbnail (the shell)");
                    loaded->image = FileIconProvider::largeImage(path, kThumbnailPx);
                }
            }
            // Omit the shell's type name and the timestamp in a narrow header.
            // Drawings without intrinsic pixel dimensions keep their format and size.
            if (loaded->kind == Picture || loaded->kind == Archive)
                loaded->textSummary = summary.size() == 3 ? suffix.toUpper() + u" · "_s + summary.at(1)
                                                          : summary.mid(1, 2).join(u" · "_s);
            summary.removeAll(QString());
            loaded->summary = summary.join(u"  ·  "_s);
        }
        deliver();
    });
}

void FilePreview::apply(quint64 generation, std::shared_ptr<Loaded> loaded)
{
    if (generation != m_generation.load() || !m_open) {
        if (loaded->pdf.reader) // its process ends on that thread: this one is not to wait for it
            m_lane->worker.post([gone = std::shared_ptr(std::move(loaded->pdf.reader))]() mutable { gone.reset(); });
        return;
    }
    if (loaded->hexAvailable && (loaded->kind == Hex || loaded->kind == Facts)) {
        auto& side = loaded->kind == Hex ? m_hexView : m_hexFacts;
        side = std::make_shared<HexSide>(*loaded);
    }
    m_slowTimer.stop();
    setWaiting(false);
    m_reading = false;
    m_shown = m_item;
    m_shown.isDir = loaded->isDir;
    m_source = loaded->source;
    m_folderIcon = loaded->folderIcon;
    m_kind = loaded->kind;
    m_spreadsheet = loaded->spreadsheet;
    m_tableMode = loaded->tableMode;
    m_hexAvailable = loaded->hexAvailable;
    m_hexMode = loaded->hexMode;
    if (loaded->kind == Hex)
        m_hex.reset(std::move(loaded->hexBytes), loaded->hexTotalBytes);
    else
        m_hex.clear();
    m_plain = loaded->plain;
    m_plainNote = loaded->plainNote;
    m_summary = loaded->summary;
    m_textSummary = loaded->textSummary;
    m_facts = loaded->facts;
    m_message = loaded->message;
    m_imageSize = loaded->imageSize;
    m_lineNumbers = loaded->numbers;
    m_spans = loaded->spans;
    m_marks = loaded->marks;
    m_firstMarkRow = loaded->firstMark;
    m_markdownDoc = std::move(loaded->markdownDoc);
    m_markdownBase = loaded->markdownBase;
    ++m_revision;
    m_textInteracted = false;
    setSelection(0, 0, 0, 0);
    if (loaded->workbook) {
        m_workbook = std::move(loaded->workbook);
        m_table = std::make_unique<ContentTableModel>();
        connect(m_table.get(), &ContentTableModel::selectionChanged, this, [this] {
            const int row = m_table->selectedRow();
            const int col = m_table->selectedCol();
            setPickedText(row >= 0 && col < 0 ? m_table->formatTsv(false, row) : m_table->cellTextAt(row, col));
        });
        showSheet(0);
    }
    m_lineCount = loaded->lineCount;
    m_textRows = loaded->rows;
    m_lines.setStringList(loaded->lines);
    if (m_archiveDocument.isEmpty()) {
        m_folderThumbnails = std::move(loaded->folderThumbnails);
        m_archiveSummary = loaded->archiveSummary;
        m_archiveNote = loaded->archiveNote;
        if (loaded->kind == Archive)
            m_archive.reset(std::move(loaded->archive), loaded->archiveOpen);
        else
            m_archive.clear();
        closeArchivePicture();
        m_archivePictures = std::move(loaded->archivePictures);
        m_archivePath = std::move(loaded->archivePath);
        m_archiveDocuments = std::move(loaded->archiveDocuments);
    }
    const QString id = QString::number(generation);
    m_imageUrl = loaded->image.isNull() ? QString() : u"image://%1/%2"_s.arg(m_imageScheme, id);
    const QSize firstPage = loaded->image.size();
    m_images->set(id, std::move(loaded->image));
    closePages();
    m_pagesAsText = loaded->pagesAsText;
    m_startRow = loaded->startRow;
    if (m_kind == Pages) {
        PdfPageModel::Document pages;
        pages.sizes = loaded->pdf.reader->sizes();
        pages.serial = m_pageRenderer->open(std::move(loaded->pdf));
        pages.scheme = m_imageScheme + u"-pages"_s;
        pages.page = loaded->page;
        pages.down = loaded->down;
        pages.firstSource = m_imageUrl;
        pages.firstSize = firstPage;
        m_pages.open(std::move(pages));
    }
    // Told first: sizing the window draws it at once, and that frame is to
    // be this file's at this file's size (the picture before it, which may
    // have stayed until now, is no longer the provider's to give).
    emit contentChanged();
    m_images->dropBefore();
    QSize wanted;
    if (m_kind == Picture || m_kind == Video)
        wanted = m_imageSize;
    if (!std::exchange(m_keepPlace, false) || m_embedded || !m_window || !m_window->isVisible())
        showWindow(wanted);
    if (m_kind == Handler)
        startHandlerOnceStayed(generation, loaded->handler);
}

void FilePreview::showReading()
{
    clearTable();
    m_hexAvailable = false;
    m_hexMode = false;
    m_hex.clear();
    setSelection(0, 0, 0, 0);
    m_shown = m_item;
    m_source = m_item.path;
    m_folderIcon.clear();
    m_kind = Loading;
    closePages();
    m_markdownDoc = {};
    m_plain = Formatted;
    m_plainNote.clear();
    m_message.clear();
    m_summary.clear();
    m_textSummary.clear();
    m_facts.clear();
    emit contentChanged();
}

// ---- the window --------------------------------------------------------------------

void FilePreview::showWindow(QSize wanted)
{
    if (m_embedded)
        return; // in its host's page, which is already there
    if (!m_window) {
        if (!m_makeWindow)
            return;
        m_window = m_makeWindow();
        if (!m_window)
            return;
        m_cloaked = false;
        m_reveal.setWindow(m_window, kRevealWait, [this] { revealWindow(); });
        connect(m_window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (!visible)
                uncloakWindow();
        });
        // A native drag or resize does not go through placeBeside(). Change
        // the stacking order only as the preview crosses the launcher's edge.
        for (auto signal : {&QWindow::xChanged, &QWindow::yChanged, &QWindow::widthChanged, &QWindow::heightChanged})
            connect(m_window, signal, this, [this] {
                if (m_launcher && m_window->isVisible() && overlapsLauncher() != m_overLauncher)
                    restack();
                else
                    placeHandler();
            });
    }
    const QRect place = m_standalone ? placeCentred(wanted) : placeBeside(wanted);
    if (place.isValid() && m_window->geometry() != place)
        m_window->setGeometry(place);
    if (m_standalone)
        m_placed = m_window->geometry();
    if (!m_window->isVisible()) {
        // Shown cloaked until a frame of this opening is drawn: DWM keeps the
        // previous preview's swapchain frame until then, and would flash it at
        // the new window's size before the new file renders (GitHub #844).
        if (!m_window->handle())
            m_window->create();
        if (!m_cloaked) {
            win::setCloaked(m_window, true);
            m_cloaked = true;
        }
        m_reveal.begin();
        m_reveal.arm();
        // Not activated: the launcher keeps the focus (and so stays open).
        m_window->setProperty("_q_showWithoutActivating", true);
        m_window->show();
        m_window->setProperty("_q_showWithoutActivating", QVariant());
        if (m_cloaked)
            m_window->update(); // a fresh frame even if geometry and contents did not change
    } else if (m_cloaked) {
        // Content or size arrived while still waiting for the opening frame
        // (e.g. Loading was shown cloaked and the file finished before it swapped).
        m_reveal.begin();
        m_reveal.arm();
    }
    restack();
}

void FilePreview::revealWindow()
{
    const bool timedOut = m_reveal.timedOut();
    uncloakWindow();
    if (timedOut)
        diagnostics::record(u"preview-frame-timeout"_s, {{u"kind"_s, static_cast<int>(m_kind)},
            {u"standalone"_s, m_standalone}, {u"exposed"_s, m_window && m_window->isExposed()}});
}

void FilePreview::uncloakWindow()
{
    m_reveal.cancel();
    if (!std::exchange(m_cloaked, false))
        return;
    if (m_window)
        win::setCloaked(m_window, false);
}

bool FilePreview::overlapsLauncher() const
{
    return m_launcher && m_launcher->isVisible() && m_window->geometry().intersects(m_launcher->geometry());
}

// Beside the launcher: just under it. Over it (by placement or by hand):
// in front of it. Among the windows the launcher is among: over every other
// one, or, pinned and not kept so (or standing back for what it opened,
// PinnedStacking), covered with it by the window in front.
void FilePreview::restack()
{
    if (m_embedded || !m_window || !m_window->isVisible())
        return;
    m_overLauncher = overlapsLauncher();
    win::stackBy(m_window, m_launcher, m_overLauncher);
    placeHandler(); // the handler's popup just above it again
}

// The window's place on the launcher's screen, all in logical pixels: beside
// the launcher where there is the most room for `wanted` (right, left or
// below; the work area, not the taskbar), as large as fits there; with no
// room beside it, in front of its far side (placePreview).
QRect FilePreview::placeBeside(QSize wanted)
{
    QScreen* screen = m_launcher ? m_launcher->screen() : QGuiApplication::primaryScreen();
    if (!screen)
        return {};
    const QRect area = screen->availableGeometry();
    const QRect launcher = m_launcher && m_launcher->isVisible() ? m_launcher->geometry() : QRect();
    if (m_enlarged) { // one size for every file: nothing jumps as the arrows go through them
        return enlargedPreview(area, launcher);
    }
    using previewplacement::kGap;
    constexpr int kHeader = 64; // the header row and a margin, about
    constexpr int kPad = 32;
    const int tallest = area.height() - 2 * kGap;
    // Keep the chosen side through small launcher moves and content-size
    // changes. placePreview decides when there is no longer enough room;
    // a different monitor/work area starts a fresh placement (#186).
    if (m_sideArea != area) {
        m_side = PreviewSide::None;
        m_sideArea = area;
    }
    const auto placed = [&](const PreviewPlacement& place) {
        m_side = place.side;
        return place.rect;
    };
    // The size its user dragged it to: that one, whatever the file is.
    if (!m_userSize.isEmpty()) {
        const QSize chosen = m_userSize;
        return placed(placePreview(area, launcher, m_side, chosen, [chosen](QSize room) { return chosenPreview(chosen, room); }));
    }
    // What it would like to be.
    QSize want;
    switch (m_pagesAsText ? Handler : m_kind) { // a PDF's text: as large as its pages
    case Picture:
        want = QSize(std::max(360, wanted.width() > 0 ? qCeil(wanted.width() / screen->devicePixelRatio()) + kPad : 720),
            std::max(280, wanted.height() > 0 ? qCeil(wanted.height() / screen->devicePixelRatio()) + kPad + kHeader : 540));
        break;
    case Text: {
        // As tall as the text, about (a line of the code font, by 界面大小).
        const int step = uisize::fontStep(uisize::parse(SystemTheme::uiSize()));
        const int line = step == 0 ? 18 : step == 2 ? 22 : 20;
        want = QSize(820, std::clamp(kHeader + kPad + m_textRows * line, 280, tallest * 85 / 100));
        break;
    }
    case Hex: {
        const int step = uisize::fontStep(uisize::parse(SystemTheme::uiSize()));
        const int line = step == 0 ? 18 : step == 2 ? 22 : 20;
        const int hexWidth = step == 0 ? 600 : step == 2 ? 760 : 680;
        constexpr int kHexHead = 32;
        const int rows = std::max(1, (m_hex.byteCount() + 15) / 16);
        want = QSize(hexWidth, std::clamp(kHeader + kPad + kHexHead + rows * line, 280, tallest * 85 / 100));
        break;
    }
    case Archive: {
        // As tall as its rows at first (the ones the folders left open), and what is said above them.
        const int step = uisize::fontStep(uisize::parse(SystemTheme::uiSize()));
        const int row = step == 0 ? 26 : step == 2 ? 30 : 28;
        // With pictures a click shows in its place: room for one from the start (no window that jumps on a click).
        const int least = m_archivePictures.isEmpty() && m_archiveDocuments.isEmpty() ? 320 : std::min(560, tallest * 85 / 100);
        want = QSize(760, std::clamp(kHeader + kPad + kArchiveHead + (m_folderThumbnails.isEmpty() ? 0 : kFolderPictureHeight)
            + m_archive.rowCount() * row, least, tallest * 85 / 100));
        break;
    }
    case Video:
        // Its own size, but no larger than this (a 4K one is not a wall of a
        // window); its proportions (fit) as a picture's. Not known: 16:9.
        if (wanted.isEmpty())
            wanted = QSize(16, 9) * 60 * screen->devicePixelRatio();
        wanted = wanted.scaled(wanted.boundedTo(QSize(960, 600) * screen->devicePixelRatio()), Qt::KeepAspectRatio);
        want = QSize(std::max(360, qCeil(wanted.width() / screen->devicePixelRatio()) + kPad),
            std::max(280, qCeil(wanted.height() / screen->devicePixelRatio()) + kPad + kHeader));
        break;
    case Table:
    case Handler: want = QSize(900, tallest * 90 / 100); break;
    case Pages: { // as tall as they are, up to that: a single slide leaves no bare half of a window under it
        const int pageWidth = s_pdfThumbnails && m_pages.pageCount() > 1 && kPagesWidth >= kPdfThumbsMinWidth
            ? kPagesWidth - kPdfThumbsRailWidth
            : kPagesWidth;
        want = QSize(kPagesWidth,
            std::max(320, kHeader + qCeil(m_pages.heightFor(pageWidth, screen->devicePixelRatio(), tallest * 90 / 100 - kHeader))));
        break;
    }
    case Loading:
        if (m_window && m_window->isVisible())
            return m_window->geometry(); // stays as it is until it is known what comes
        want = QSize(560, 460);
        break;
    default: want = QSize(560, 460); break;
    }
    want = want.boundedTo(QSize(area.width() - 2 * kGap, tallest));
    // `want` within `room`; a picture keeps its proportions (narrowed, it
    // is not as tall either: no bands of nothing above and below it).
    const auto fit = [&](QSize room) {
        const QSize bounded = want.boundedTo(room).expandedTo(QSize(std::min(360, room.width()), std::min(280, room.height())));
        if ((m_kind != Picture && m_kind != Video) || wanted.isEmpty())
            return bounded;
        const QSizeF picture = QSizeF(wanted) / screen->devicePixelRatio();
        const qreal scale = std::min({1.0, (bounded.width() - kPad) / picture.width(), (bounded.height() - kPad - kHeader) / picture.height()});
        return QSize(std::max(360, qCeil(picture.width() * scale) + kPad), std::max(280, qCeil(picture.height() * scale) + kPad + kHeader))
            .boundedTo(bounded);
    };

    const QSize document = QSize(820, tallest * 85 / 100).boundedTo(QSize(area.width() - 2 * kGap, tallest));
    return placed(placePreview(area, launcher, m_side, document, fit));
}

void FilePreview::setStandalone(QScreen* screen)
{
    m_standalone = true;
    m_builtInOnly = true;
    if (m_screen != screen) { // another monitor: not where it was moved to on the last
        m_keptAt.reset();
        m_placed = {};
    }
    m_screen = screen;
}

void FilePreview::pin(const QRect& pane)
{
    noteMoved(); // a move before the pane is kept, though the pane goes beside the folder
    m_pane = pane;
    if (std::exchange(m_enlarged, false))
        emit enlargedChanged();
    if (m_window && m_window->isVisible()) {
        m_placed = m_window->geometry(); // wherever it is now is not a move of the pane
        showWindow({});
    }
}

void FilePreview::unpin()
{
    noteMoved(); // the pane moved: remembered, as any move
    m_pane.reset();
    if (m_window && m_window->isVisible()) {
        m_keptAt = m_window->geometry().center(); // it stays about where it is
        m_placed = m_window->geometry();
    }
}

void FilePreview::noteMoved()
{
    if (!m_standalone || !m_window || !m_window->isVisible() || !m_placed.isValid() || m_window->geometry() == m_placed)
        return;
    m_placed = m_window->geometry();
    m_keptAt = m_placed.center();
    if (m_pane && !m_enlarged)
        m_pane = m_placed; // the pane moved or sized: there from now on
    if (const QScreen* on = QGuiApplication::screenAt(*m_keptAt)) {
        m_spot = spotOf(on->availableGeometry(), *m_keptAt);
        emit spotChosen(*m_spot);
    }
}

// 空格预览's window: in the middle of the screen the folder is on (where its
// user put it, once they have), as large as the file is worth looking at.
QRect FilePreview::placeCentred(QSize wanted)
{
    noteMoved();
    // Moved to another monitor: there for as long as it stays open.
    QScreen* screen = m_keptAt ? QGuiApplication::screenAt(*m_keptAt) : nullptr;
    if (!screen)
        screen = m_screen ? m_screen.data() : QGuiApplication::primaryScreen();
    if (!screen)
        return {};
    const QRect area = screen->availableGeometry();
    const std::optional<QPoint> at = m_keptAt ? m_keptAt
        : m_spot ? std::optional(pointOf(area, *m_spot))
                 : std::nullopt;
    if (m_enlarged)
        return enlargedPreview(area, {});
    if (m_pane)
        return *m_pane;
    using previewplacement::kGap;
    const int chrome = 64 + m_footerHeight; // the header row, and what is under the content
    constexpr int kPad = 32;
    const QSize most(area.width() * 80 / 100, area.height() - 2 * kGap - area.height() / 20);
    if (!m_userSize.isEmpty())
        return centredPreview(area, chosenPreview(m_userSize, area.size()), at);
    const qreal dpr = screen->devicePixelRatio();
    QSize want(640, 480); // a folder, a file's facts, a reason there is nothing
    switch (m_pagesAsText ? Handler : m_kind) { // a PDF's text: as large as its pages
    case Picture:
    case Video: {
        // Its own size, scaled down to fit; a small one is not blown up. A
        // video no larger than 1280 × 800 (a 4K one is not a wall).
        QSizeF content = wanted.isEmpty() ? QSizeF(960, 540) : QSizeF(wanted) / dpr;
        QSizeF room(most.width() - kPad, most.height() - kPad - chrome);
        if (m_kind == Video)
            room = room.boundedTo(QSizeF(1280, 800));
        const qreal scale = std::min({1.0, room.width() / content.width(), room.height() / content.height()});
        content *= scale;
        want = QSize(std::max(480, qCeil(content.width()) + kPad), std::max(360, qCeil(content.height()) + kPad + chrome));
        break;
    }
    case Text: {
        const int step = uisize::fontStep(uisize::parse(SystemTheme::uiSize()));
        const int line = step == 0 ? 18 : step == 2 ? 22 : 20;
        want = QSize(960, std::clamp(chrome + kPad + m_textRows * line, 360, most.height()));
        break;
    }
    case Hex: {
        const int step = uisize::fontStep(uisize::parse(SystemTheme::uiSize()));
        const int line = step == 0 ? 18 : step == 2 ? 22 : 20;
        const int hexWidth = step == 0 ? 620 : step == 2 ? 780 : 700;
        constexpr int kHexHead = 32;
        const int rows = std::max(1, (m_hex.byteCount() + 15) / 16);
        want = QSize(hexWidth, std::clamp(chrome + kPad + kHexHead + rows * line, 360, most.height()));
        break;
    }
    case Archive: {
        const int step = uisize::fontStep(uisize::parse(SystemTheme::uiSize()));
        const int row = step == 0 ? 26 : step == 2 ? 30 : 28;
        const int least = m_archivePictures.isEmpty() && m_archiveDocuments.isEmpty() ? 360 : std::min(600, most.height()); // room for a picture (above)
        want = QSize(820, std::clamp(chrome + kPad + kArchiveHead + (m_folderThumbnails.isEmpty() ? 0 : kFolderPictureHeight)
            + m_archive.rowCount() * row, least, most.height()));
        break;
    }
    case Table:
    case Handler:
        want = QSize(1040, most.height());
        break;
    case Pages: { // as tall as they are, up to the most
        const int pageWidth = s_pdfThumbnails && m_pages.pageCount() > 1 && kPagesWidthAlone >= kPdfThumbsMinWidth
            ? kPagesWidthAlone - kPdfThumbsRailWidth
            : kPagesWidthAlone;
        want = QSize(kPagesWidthAlone, std::max(360, chrome + qCeil(m_pages.heightFor(pageWidth, dpr, most.height() - chrome))));
        break;
    }
    case Loading:
        if (m_window && m_window->isVisible())
            return m_window->geometry(); // as it is until it is known what comes
        break;
    default:
        break;
    }
    return centredPreview(area, want.boundedTo(most), at);
}

bool FilePreview::screenRect(QQuickItem* item, int* left, int* top, int* right, int* bottom) const
{
    QQuickWindow* window = item ? item->window() : nullptr; // ours, or the page's that holds it (embedded)
    if (!window || !window->isVisible())
        return false;
    // Logical within the window to physical on the screen, by the window's
    // own scale (its monitor's), from where its client area is.
    POINT origin {0, 0};
    if (!::ClientToScreen(reinterpret_cast<HWND>(window->winId()), &origin))
        return false;
    const qreal dpr = window->devicePixelRatio();
    const QPointF at = item->mapToScene(QPointF(0, 0));
    *left = origin.x + qRound(at.x() * dpr);
    *top = origin.y + qRound(at.y() * dpr);
    *right = origin.x + qRound((at.x() + item->width()) * dpr);
    *bottom = origin.y + qRound((at.y() + item->height()) * dpr);
    return *right > *left && *bottom > *top;
}

void FilePreview::setHandlerArea(QQuickItem* area)
{
    m_handlerArea = area;
    placeHandler();
}

void FilePreview::placeHandler()
{
    int left, top, right, bottom;
    if (m_kind == Handler && screenRect(m_handlerArea, &left, &top, &right, &bottom))
        m_host->move(left, top, right, bottom);
}

std::optional<QRect> FilePreview::handlerRect() const
{
    return m_open && m_kind == Handler ? m_host->visibleRect() : std::nullopt;
}

// A row only passed over does not start Word, PowerPoint or Excel on its
// file: going over big ones kept the PC busy and the preview behind (GitHub
// #224). Once the row stayed (postponeHandler puts that off); the window is
// the document's already, its thumbnail in it.
void FilePreview::startHandlerOnceStayed(quint64 generation, const QUuid& handler)
{
    if (m_handlerNotBefore.hasExpired()) {
        startHandler(generation, handler);
        return;
    }
    QTimer::singleShot(m_handlerNotBefore.remainingTimeAsDuration(), this, [this, generation, handler] {
        if (generation == m_generation.load() && m_open && m_kind == Handler)
            startHandlerOnceStayed(generation, handler);
    });
}

void FilePreview::startHandler(quint64 generation, const QUuid& handler)
{
    // Over the area, owned by the window that holds it (ours, or the page's).
    const auto start = [this, generation, handler] {
        int left, top, right, bottom;
        if (!screenRect(m_handlerArea, &left, &top, &right, &bottom))
            return false;
        m_host->show(generation, m_source, handler, left, top, right, bottom, reinterpret_cast<HWND>(m_handlerArea->window()->winId()), m_dark);
        return true;
    };
    if (start())
        return;
    // The area is laid out a moment later (the window just resized): then.
    QMetaObject::invokeMethod(this, [this, generation, handler, start] {
        if (generation != m_generation.load() || m_kind != Handler)
            return;
        if (!start()) {
            const QString ext = QFileInfo(m_source).suffix().toLower();
            qWarning("Preview: handler area not ready for a .%s file (area=%d, window=%d, visible=%d)",
                qUtf8Printable(ext), m_handlerArea != nullptr, m_handlerArea && m_handlerArea->window() != nullptr,
                m_handlerArea && m_handlerArea->window() && m_handlerArea->window()->isVisible());
            m_failedHandler = PendingFailure {int(PreviewHost::Failure::AreaNotReady), 0, PreviewHost::Failure::NoDetail,
                false, handler, false};
            m_noHandlerFor = m_item.path;
            load(m_item);
        }
    }, Qt::QueuedConnection);
}

// The handler could not be made, would not take the file, or did not answer
// in time: what is known of the file instead (a thumbnail, its facts).
void FilePreview::handlerFailed(quint64 generation)
{
    if (generation != m_generation.load() || !m_open || m_external)
        return;
    const PreviewHost::Failure why = m_host->failure();
    m_failedHandler = PendingFailure {int(why.step), why.error, why.detail, why.viaHelper, m_host->lastHandler(), false};
    m_noHandlerFor = m_item.path;
    load(m_item);
}

void FilePreview::setDiagnosticsExporter(std::function<void(std::function<void(const QString& error)>)> exporter)
{
    s_exportDiagnostics = std::move(exporter);
}

QJsonObject FilePreview::diagnosticStatus()
{
    QJsonObject handlers;
    for (const QString& ext : {u".docx"_s, u".xlsx"_s, u".pptx"_s, u".pdf"_s}) {
        const PreviewHost::HandlerInfo primary = PreviewHost::inspect(ext, {}, true);
        QJsonObject entry = PreviewHost::handlerJson(primary);
        const QList<QUuid> alts = PreviewHost::alternateHandlers(ext, primary.clsid, true);
        if (!alts.isEmpty()) {
            QJsonArray altList;
            for (const QUuid& alt : alts)
                altList.append(PreviewHost::handlerJson(PreviewHost::inspect(ext, alt, true)));
            entry[u"alternates"_s] = altList;
        }
        handlers[ext] = entry;
    }
    QJsonArray recent;
    QJsonArray fallbacks;
    qint64 count = 0;
    qint64 fallbackCount = 0;
    {
        std::lock_guard lock(g_failuresMutex);
        count = g_failureCount;
        fallbackCount = g_fallbackCount;
        for (const QJsonObject& item : g_recentFailures)
            recent.append(item);
        for (const QJsonObject& item : g_recentFallbacks)
            fallbacks.append(item);
    }
    const QString extractExe = QString::fromStdWString(DocExtractor::programPath());
    const QFileInfo extractInfo(extractExe);
    QJsonObject status {
        {u"handlers"_s, handlers},
        {u"registered_previewers"_s, PreviewHost::registeredPreviewers()},
        {u"recent_failures"_s, recent},
        {u"failure_count"_s, count},
        {u"recent_fallbacks"_s, fallbacks},
        {u"fallback_count"_s, fallbackCount},
        {u"extract_helper_present"_s, extractInfo.exists()},
        {u"pdfium_present"_s, QFileInfo::exists(extractInfo.dir().filePath(u"pdfium.dll"_s))},
    };
    if (const DocExtractor::StartFailure failure = previewReader().lastStartFailure(); failure.step) {
        status[u"extractor_start_failure"_s] = QJsonObject {
            {u"step"_s, QString::fromLatin1(failure.step)},
            {u"error"_s, static_cast<qint64>(failure.error)},
            {u"missing"_s, failure.missing},
        };
    }
    return status;
}

void FilePreview::clearDiagnosticsNotice()
{
    if (m_diagnosticsNotice.isEmpty())
        return;
    m_diagnosticsNotice.clear();
    emit diagnosticsChanged();
}

void FilePreview::exportDiagnostics()
{
    if (m_diagnosticsBusy || !s_exportDiagnostics)
        return;
    m_diagnosticsBusy = true;
    m_diagnosticsNotice.clear();
    emit diagnosticsChanged();
    QPointer<FilePreview> self(this);
    s_exportDiagnostics([self](const QString& error) {
        if (!self)
            return;
        self->m_diagnosticsBusy = false;
        self->m_diagnosticsNotice = error.isEmpty()
            ? QCoreApplication::translate("ws::FilePreview", "诊断包已生成，把 WinShun-diagnostics.zip 发给开发者即可")
            : error;
        emit self->diagnosticsChanged();
    });
}

void FilePreview::setPlainForCheck(Plain plain, const QString& note)
{
    m_plain = plain;
    m_plainNote = note;
    clearDiagnosticsNotice();
    emit contentChanged();
    emit diagnosticsChanged();
}

void FilePreview::showFormatted()
{
    if (!m_open || m_external || m_reading)
        return;
    if (m_plain == FromInternet) {
        // As 解除锁定 in the file's properties does: its mark of the web goes.
        // (Office's handlers refuse a marked file whoever asks.)
        const std::wstring mark = QString(m_source).replace(u'/', u'\\').toStdWString() + L":Zone.Identifier";
        if (!::DeleteFileW(mark.c_str())) {
            m_plain = StaysLocked;
            m_plainNote.clear();
            emit contentChanged();
            return;
        }
    } else if (m_plain == HandlerFailed) {
        m_noHandlerFor.clear();
        m_failedHandler.reset();
        clearDiagnosticsNotice();
        PreviewHost::tryAgain(m_source);
    } else {
        return;
    }
    m_handlerNotBefore = {};
    load(m_item);
}

QRectF FilePreview::screenArea(QPointF globalPos) const
{
    QScreen* screen = QGuiApplication::screenAt(globalPos.toPoint());
    if (!screen && m_window)
        screen = m_window->screen();
    return screen ? QRectF(screen->availableGeometry()) : QRectF();
}

void FilePreview::prepareMenuWindow(QWindow* menu) const
{
    if (!menu)
        return;
    menu->setProperty("_q_showWithoutActivating", true);
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    win::styleFramelessWindow(menu);
    win::setDarkFrame(menu, dark);
    // Keep detached tooltips above a native PreviewHost popup over the preview body (#833).
    if (const HWND hwnd = reinterpret_cast<HWND>(menu->winId()))
        ::SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

} // namespace ws

#include "moc_FilePreview.cpp"
