#include "PluginStorage.h"
#include "Settings.h"
#include "AppCatalog.h"
#include "DoubleTapAction.h"
#include "HeldFile.h"
#include "TrayAction.h"
#include "UiLanguage.h"
#include "UiSize.h"
#include "WebSearchConfig.h"
#include "PreviewShortcut.h"
#include "platform/FileManagers.h"
#include "platform/HotkeyText.h"
#include "platform/IniStore.h"
#include "PathText.h"
#include "Query.h"
#include "SwitchWire.h"

#include "ServiceVolumeAccess.h"
#include "Unc.h"
#include "WebDav.h"
#include "Win32Util.h"
#include "ExplorerLanguage.h"
#include "Mojibake.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QMutex>
#include <QOperatingSystemVersion>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

#include <windows.h>

#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <type_traits>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

QString g_profile; // see Settings::useProfile()
bool g_removedByDeleting = false; // see Settings::setRemovedByDeleting()
// Settings::filePath(), asked of QSettings once: a QSettings of the file made
// on the GUI thread waits on the file's mutex while the writer has it.
QMutex g_filePathMutex;
QString g_filePath;

// Never indexed: system stores and machine-generated caches nobody searches.
// Forward slashes keep the INI file readable; %VARS% are expanded.
const QStringList kDefaultExcludedPaths {
    u"%WINDIR%/WinSxS"_s,
    u"%WINDIR%/Installer"_s,
    u"%WINDIR%/servicing"_s,
    u"%WINDIR%/SoftwareDistribution"_s,
    u"%WINDIR%/assembly"_s,
    u"%WINDIR%/System32/DriverStore"_s,
    u"%WINDIR%/Prefetch"_s,
    u"%SystemDrive%/$WinREAgent"_s,
    u"%TEMP%"_s,
};

// A folder name at any depth, or a tail such as ".svn/pristine".
const QStringList kDefaultExcludedNames {
    u"$Recycle.Bin"_s,
    u"System Volume Information"_s,
    u"$SysReset"_s,
    u"Config.Msi"_s,
    u".git/objects"_s,
    u".svn/pristine"_s,
    // Browser / Electron caches
    u"Code Cache"_s,
    u"GPUCache"_s,
    u"CacheStorage"_s,
    u"ScriptCache"_s,
    u"DawnCache"_s,
    u"DawnGraphiteCache"_s,
    u"DawnWebGPUCache"_s,
    u"GrShaderCache"_s,
    u"ShaderCache"_s,
    u"Crashpad"_s,
    u"blob_storage"_s,
};

// Indexed, but ranked below your own files. Dot-folders (.git, .vscode, ...)
// are always ranked lower as well.
const QStringList kLowPriorityPaths {
    u"%WINDIR%"_s,
    u"%ProgramFiles%"_s,
    u"%ProgramFiles(x86)%"_s,
    u"%ProgramData%"_s,
    u"%SystemDrive%/Recovery"_s,
    u"%SystemDrive%/PerfLogs"_s,
};

const QStringList kLowPriorityNames {
    u"AppData"_s,
    u"node_modules"_s,
    u"__pycache__"_s,
    u"site-packages"_s,
    u"Cache"_s,
    u"Caches"_s,
    u"Temp"_s,
    u"Logs"_s,
    u"vendor"_s,
    u"bower_components"_s,
};

// 优先显示的文件类型: programs and scripts, as forum #104 asked (Listary's
// list), so that a program's name finds the program before its folder and
// its header ("curl": curl.exe, then the folder curl and curl.h). Not lnk:
// the Start menu's shortcuts are apps in 全部 already, and Windows keeps one
// in Recent for every file opened ("报告.docx.lnk"), which would go before
// the file itself when its whole name is typed; nor appref-ms, whose apps
// are in the Start menu too.
const QStringList kDefaultPreferredTypes {u"exe"_s, u"bat"_s, u"cmd"_s, u"ps1"_s, u"msi"_s};
// Unlike most keys, written only when not the default: a later version's
// better list reaches everyone who never changed it. Not done for all keys:
// the uninstaller reads [Clipboard] WinV and [Taskbar] WinS from the file, and
// some defaults are the machine's at the first start (clipboard history,
// renderer, low memory), which must stay as they were.
const QString kPreferredTypesKey = u"Results/PreferredTypes"_s;
const QString kRowActionsKey = u"Results/RowActions"_s;
const QStringList kTerminals {u"cmd"_s, u"powershell"_s, u"pwsh"_s, u"wt"_s, u"gitbash"_s, u"wsl"_s, u"custom"_s}; // Settings::terminal

// Plain-text formats: the scanner reads their raw bytes. Documents (docx,
// xlsx, pdf...) are read by WinShunExtract.exe instead, under their own
// setting (Content/Documents). The first three name the scope in the
// launcher ("搜索 .txt / .md / .log 等文件中的文字").
const QStringList kDefaultContentExtensions {
    // Documents and logs
    u"txt"_s, u"md"_s, u"log"_s, u"csv"_s, u"tsv"_s, u"ini"_s, u"cfg"_s, u"conf"_s,
    // Source code and scripts
    u"c"_s, u"cpp"_s, u"h"_s, u"hpp"_s, u"py"_s, u"js"_s, u"ts"_s, u"java"_s, u"cs"_s, u"go"_s, u"rs"_s,
    u"qml"_s, u"cmake"_s, u"bat"_s, u"cmd"_s, u"ps1"_s, u"sh"_s, u"sql"_s,
    // Data and markup
    u"json"_s, u"xml"_s, u"yaml"_s, u"yml"_s, u"toml"_s, u"html"_s, u"htm"_s, u"css"_s, u"svg"_s, u"srt"_s,
};

// Password managers: most mark what they copy as not for clipboard history
// (see ClipboardWatcher), these are skipped in any case.
const QStringList kDefaultClipboardExcludedApps {
    u"KeePass.exe"_s,
    u"KeePassXC.exe"_s,
    u"1Password.exe"_s,
    u"Bitwarden.exe"_s,
};

// Folders on network shares that NAS boxes (Synology, QNAP) and Macs keep for
// themselves: recycle bins, thumbnails, snapshots, Spotlight. Shares only:
// [Index] ExcludedNames of earlier versions is in the file already, so its
// defaults growing would reach nobody.
const QStringList kDefaultNetworkExcludedNames {
    u"#recycle"_s,
    u"@eaDir"_s,
    u"@Recycle"_s,
    u".@__thumb"_s,
    u"@Recently-Snapshot"_s,
    u"#snapshot"_s,
    u".snapshot"_s,
    u".recycle"_s,
    u"$RECYCLE.BIN"_s,
    u"System Volume Information"_s,
    u".TemporaryItems"_s,
    u".Trashes"_s,
    u".Spotlight-V100"_s,
    u".fseventsd"_s,
};

// What a Mac leaves next to the files it writes to a share.
const QStringList kDefaultNetworkExcludedFiles {u"._*"_s, u".DS_Store"_s};

// Bumped when kDefaultContentExtensions grows, so lists that still hold an
// older default pick up the new one; 3 and 4: smaller default size limits.
constexpr int kContentDefaultsVersion = 4;
// The default size limits before version 3 and in version 3, by
// ContentSizeLimits::Kind: one still at the default of its file's version
// takes the new one; one the user set stays.
constexpr std::array<double, ContentSizeLimits::kKinds> kContentMaxSizeMBBefore3 {64, 8, 16, 512};
constexpr std::array<double, ContentSizeLimits::kKinds> kContentMaxSizeMB3 {16, 2, 4, 100};

// The size limits of the kinds of files, by ContentSizeLimits::Kind.
const QString kContentSizeKeys[ContentSizeLimits::kKinds] {u"Content/MaxFileSizeMB"_s, u"Content/MaxCodeFileSizeMB"_s,
    u"Content/MaxDataFileSizeMB"_s, u"Content/MaxDocumentFileSizeMB"_s};

std::wstring normalizeName(const QString& name)
{
    return QDir::toNativeSeparators(name.trimmed()).toStdWString();
}

// A share's place, not one of this PC's disks: "\\host\..." or a drive letter
// mapped to one. By the letter's type as the process's drive map has it, and
// as Windows remembers it for the user (an elevated Win顺 does not see the
// user's letters): nothing is read from the network.
bool onNetwork(std::wstring_view p)
{
    if (unc::isUnc(p))
        return true;
    if (p.size() < 2 || p[1] != L':' || !std::iswalpha(p[0]))
        return false;
    const wchar_t root[] {p[0], L':', L'\\', L'\0'};
    const UINT type = ::GetDriveTypeW(root);
    return type == DRIVE_REMOTE || (type == DRIVE_NO_ROOT_DIR && !unc::fromMappedDrive(std::wstring_view(root, 2)).empty());
}

std::wstring normalizePath(const QString& path)
{
    std::wstring p = win32::expandEnvironment(QDir::toNativeSeparators(path.trimmed()).toStdWString());
    while (p.size() > 3 && p.back() == L'\\')
        p.pop_back();
    // %TEMP% can be an 8.3 short path (C:\Users\JOHNDO~1\...); the crawler sees long names.
    // Not asked of a server: one that does not answer would hold whoever asks
    // (the start, the settings window) for as long as Windows waits for it.
    if (const DWORD n = onNetwork(p) ? 0 : ::GetLongPathNameW(p.c_str(), nullptr, 0); n > 0) {
        std::wstring full(n, L'\0');
        if (const DWORD written = ::GetLongPathNameW(p.c_str(), full.data(), n); written > 0 && written < n) {
            full.resize(written);
            p = std::move(full);
        }
    }
    if (p.size() == 3 && p[1] == L':' && p[2] == L'\\')
        p.pop_back(); // "C:\" -> "C:"
    return p;
}

// A folder left out of the search, as the index names it. One on a mapped
// drive ("Z:\rushes") is the share's ("\\nas\video\rushes"): network places
// are kept by their UNC paths, whatever letter stands for them today, and
// the letter would match nothing there.
struct ExcludedPath {
    std::wstring path;
    bool wholeDrive = false; // written as a drive ("D:\", a mapped "Z:\" too)
};

ExcludedPath excludedPath(const QString& text)
{
    ExcludedPath excluded {normalizePath(text)};
    std::wstring& p = excluded.path;
    excluded.wholeDrive = p.size() == 2 && p[1] == L':';
    if (p.size() >= 2 && p[1] == L':' && onNetwork(p)) {
        if (std::wstring share = unc::fromMappedDrive(p); !share.empty())
            p = std::move(share);
    }
    return excluded;
}

template <typename T> T readOrDefault(QSettings& s, const QString& key, const T& fallback)
{
    if (!s.contains(key)) {
        s.setValue(key, fallback);
        return fallback;
    }
    // A number written by hand that is none ("abc", "", "1h"): the default,
    // not the 0 a failed conversion gives (每 0 小时). A switch reads as before.
    if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
        QVariant value = s.value(key);
        return value.convert(QMetaType::fromType<T>()) ? value.value<T>() : fallback;
    } else {
        return s.value(key).value<T>();
    }
}

// [AppNames] (#505): one entry per app the user named, by its launch path.
void writeAppNames(QSettings& s, const QList<AppName>& names)
{
    s.remove(u"AppNames"_s); // no entries left over from a longer list
    if (names.isEmpty())
        return;
    s.beginWriteArray(u"AppNames"_s, static_cast<int>(names.size()));
    for (int i = 0; i < names.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(u"Path"_s, names[i].path);
        s.setValue(u"Name"_s, names[i].name);
    }
    s.endArray();
}

// As written by hand too: names tidied as typed ones are, one per app, none
// without a path or a name.
QList<AppName> readAppNames(QSettings& s)
{
    QList<AppName> names;
    const int size = s.beginReadArray(u"AppNames"_s);
    for (int i = 0; i < size; ++i) {
        s.setArrayIndex(i);
        AppName named {s.value(u"Path"_s).toString().trimmed(), cleanAppName(s.value(u"Name"_s).toString())};
        const bool twice = std::ranges::any_of(names, [&](const AppName& n) { return n.path.compare(named.path, Qt::CaseInsensitive) == 0; });
        if (!named.path.isEmpty() && !named.name.isEmpty() && !twice)
            names.push_back(std::move(named));
    }
    s.endArray();
    return names;
}

void writeWebShortcuts(QSettings& s, const WebShortcuts& shortcuts, bool suggestions)
{
    s.remove(u"WebSearch"_s); // no entries left over from a longer list
    s.beginWriteArray(u"WebSearch"_s, static_cast<int>(shortcuts.size()));
    for (int i = 0; i < shortcuts.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(u"Keyword"_s, shortcuts[i].keyword);
        s.setValue(u"Name"_s, shortcuts[i].name);
        s.setValue(u"Url"_s, shortcuts[i].url);
        s.setValue(u"Home"_s, shortcuts[i].home);
        if (!shortcuts[i].icon.isEmpty())
            s.setValue(u"Icon"_s, shortcuts[i].icon);
        s.setValue(u"Suggest"_s, shortcuts[i].suggest); // even empty: none, as its user left it
    }
    s.endArray();
    s.setValue(u"WebSearch/Defaults"_s, kWebDefaultsVersion); // the list as its user left it, new defaults seen
    s.setValue(u"WebSearch/Suggestions"_s, suggestions); // within the group: written again with it
}

// The file may have been edited by hand: addresses are tidied as the settings
// window would ("github.com/..." gets https://), an entry without a name takes
// its keyword, and one that cannot be used (no keyword to type, an address
// Win顺 does not open) is left out.
WebShortcuts readWebShortcuts(QSettings& s, const WebShortcuts& fallback, bool suggestions)
{
    if (!s.contains(u"WebSearch/size"_s)) { // never written: the defaults, and into the file with them
        writeWebShortcuts(s, fallback, suggestions);
        return fallback;
    }
    WebShortcuts shortcuts;
    const int size = s.beginReadArray(u"WebSearch"_s);
    for (int i = 0; i < size; ++i) {
        s.setArrayIndex(i);
        WebShortcut shortcut;
        shortcut.keyword = s.value(u"Keyword"_s).toString().trimmed();
        shortcut.name = s.value(u"Name"_s).toString().trimmed();
        shortcut.url = normalizeWebUrl(s.value(u"Url"_s).toString());
        shortcut.home = normalizeWebUrl(s.value(u"Home"_s).toString());
        if (const QString icon = s.value(u"Icon"_s).toString(); isValidCustomIconName(icon))
            shortcut.icon = icon; // a name of ours, never a path
        if (!isValidWebKeyword(shortcut.keyword) || shortcut.url.isEmpty())
            continue; // nothing to type, or nothing to open
        // No Suggest= at all: written before there were suggestions.
        shortcut.suggest = s.contains(u"Suggest"_s) ? normalizeSuggestUrl(s.value(u"Suggest"_s).toString())
                                                    : knownSuggestUrl(shortcut.url);
        if (shortcut.name.isEmpty())
            shortcut.name = shortcut.keyword;
        shortcuts.append(shortcut);
    }
    s.endArray();
    // Written by an older Win顺: the defaults added since, once.
    if (s.value(u"WebSearch/Defaults"_s, 1).toInt() < kWebDefaultsVersion) {
        shortcuts = withNewDefaults(shortcuts, fallback);
        writeWebShortcuts(s, shortcuts, suggestions);
    }
    return shortcuts;
}

// The built-in file types: id, name (to translate), extensions. As
// Everything groups them, less what few people look for; 代码 last, the
// least asked for.
struct BuiltInFileType {
    const char* id;
    const char* name;
    const char* extensions;
};
constexpr BuiltInFileType kBuiltInFileTypes[] {
    {"documents", QT_TRANSLATE_NOOP("ws::Settings", "文档"),
        "doc docx docm dot dotx rtf odt wps wpd txt md pdf ofd xls xlsx xlsm xlsb csv ods et ppt pptx pptm pps ppsx odp dps "
        "vsd vsdx one pages numbers key"},
    {"pictures", QT_TRANSLATE_NOOP("ws::Settings", "图片"),
        "jpg jpeg jfif png gif bmp webp heic heif avif tif tiff ico svg psd ai raw cr2 cr3 nef arw dng orf rw2"},
    {"videos", QT_TRANSLATE_NOOP("ws::Settings", "视频"),
        // No ts: far more of those are TypeScript than recordings (代码 has it).
        "mp4 mkv avi mov wmv flv webm m4v mpg mpeg m2ts mts 3gp rm rmvb vob"},
    {"audio", QT_TRANSLATE_NOOP("ws::Settings", "音频"),
        "mp3 wav flac aac m4a ogg opus wma ape aiff alac mid midi amr"},
    {"archives", QT_TRANSLATE_NOOP("ws::Settings", "压缩包"), "zip rar 7z tar gz tgz bz2 xz zst iso cab lzh arj"},
    {"programs", QT_TRANSLATE_NOOP("ws::Settings", "程序"), "exe msi msix appx bat cmd ps1 vbs com lnk"},
    {"ebooks", QT_TRANSLATE_NOOP("ws::Settings", "电子书"), "epub mobi azw azw3 fb2 djvu chm cbz cbr"},
    {"code", QT_TRANSLATE_NOOP("ws::Settings", "代码"),
        "c h cpp hpp cc cxx cs java kt py js mjs ts jsx tsx go rs swift rb php lua html htm css scss json xml yaml "
        "yml toml ini sql sh ps1 qml vue"},
};

// A built-in kind's extensions as an earlier version wrote them: the kinds
// go into everyone's file on its first run (readFileTypes), so a default put
// right reaches nobody unless a list still exactly as written then, never
// edited, follows it.
constexpr BuiltInFileType kEarlierFileTypes[] {
    // Up to 0.79.0: ts, and 视频 full of TypeScript sources.
    {"videos", nullptr, "mp4 mkv avi mov wmv flv webm m4v mpg mpeg ts m2ts 3gp rm rmvb vob"},
};

QStringList extensionsOf(const BuiltInFileType& type)
{
    return QString::fromLatin1(type.extensions).split(u' ', Qt::SkipEmptyParts);
}

void writeFileTypes(QSettings& s, const FileTypes& types)
{
    s.remove(u"FileTypes"_s); // no entries left over from a longer list
    s.beginWriteArray(u"FileTypes"_s, static_cast<int>(types.size()));
    for (int i = 0; i < types.size(); ++i) {
        s.setArrayIndex(i);
        if (!types[i].id.isEmpty())
            s.setValue(u"Id"_s, types[i].id);
        if (!types[i].name.isEmpty())
            s.setValue(u"Name"_s, types[i].name);
        s.setValue(u"Extensions"_s, types[i].extensions.join(u' '));
        s.setValue(u"Keyword"_s, types[i].keyword);
        if (!types[i].folder.isEmpty())
            s.setValue(u"Folder"_s, types[i].folder);
    }
    s.endArray();
}

void writeQuickFilters(QSettings& s, const QuickFilters& filters)
{
    s.remove(u"QuickFilters"_s); // no entries left over from a longer list
    if (filters.isEmpty())
        return;
    s.beginWriteArray(u"QuickFilters"_s, static_cast<int>(filters.size()));
    for (int i = 0; i < filters.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(u"Name"_s, filters[i].name);
        s.setValue(u"Query"_s, filters[i].query);
        if (!filters[i].keyword.isEmpty())
            s.setValue(u"Keyword"_s, filters[i].keyword);
        if (!filters[i].sort.isEmpty())
            s.setValue(u"Sort"_s, filters[i].sort);
    }
    s.endArray();
}

// Edited by hand perhaps: one with no name or no query left out, and a name
// a second time (any case). A query that cannot be read stays, to be put
// right in the settings; the search passes it over. A keyword that cannot
// be one, or is taken (`keywords`: the kinds of file's and the folders',
// and each filter's as it is read), is none; so is a sort not known.
QuickFilters readQuickFilters(QSettings& s, QSet<QString> keywords)
{
    QuickFilters filters;
    const int size = s.beginReadArray(u"QuickFilters"_s);
    for (int i = 0; i < size; ++i) {
        s.setArrayIndex(i);
        QuickFilter filter {s.value(u"Name"_s).toString().simplified(), s.value(u"Query"_s).toString().trimmed(),
            normalizedTypeKeyword(s.value(u"Keyword"_s).toString()).value_or(QString()),
            s.value(u"Sort"_s).toString().trimmed().toLower()};
        if (keywords.contains(filter.keyword))
            filter.keyword.clear();
        if (!isSortName(filter.sort))
            filter.sort.clear();
        const bool named = std::ranges::any_of(filters, [&](const QuickFilter& f) { return f.name.compare(filter.name, Qt::CaseInsensitive) == 0; });
        if (!filter.name.isEmpty() && !filter.query.isEmpty() && !named) {
            filters.append(filter);
            if (!filter.keyword.isEmpty())
                keywords.insert(filter.keyword);
        }
    }
    s.endArray();
    return filters;
}

// Edited by hand perhaps: extensions tidied (".JPG," is jpg), one with no
// name to show or no extension left out.
FileTypes readFileTypes(QSettings& s, const FileTypes& fallback)
{
    if (!s.contains(u"FileTypes/size"_s)) { // never written: the defaults, and into the file with them
        writeFileTypes(s, fallback);
        return fallback;
    }
    FileTypes types;
    const int size = s.beginReadArray(u"FileTypes"_s);
    for (int i = 0; i < size; ++i) {
        s.setArrayIndex(i);
        FileType type;
        type.id = s.value(u"Id"_s).toString().trimmed();
        type.name = s.value(u"Name"_s).toString().trimmed();
        type.extensions = Settings::fileTypeExtensions(s.value(u"Extensions"_s).toString());
        const auto sameKind = [&](const BuiltInFileType& b) { return type.id == QLatin1StringView(b.id); };
        const auto current = std::ranges::find_if(kBuiltInFileTypes, sameKind);
        const bool builtIn = current != std::ranges::end(kBuiltInFileTypes);
        if (!builtIn)
            type.id.clear();
        else if (std::ranges::any_of(kEarlierFileTypes, [&](const BuiltInFileType& b) { return sameKind(b) && type.extensions == extensionsOf(b); }))
            type.extensions = extensionsOf(*current);
        type.keyword = normalizedTypeKeyword(s.value(u"Keyword"_s, type.id).toString()).value_or(QString());
        type.folder = pathtext::pathFromText(s.value(u"Folder"_s).toString());
        if ((type.name.isEmpty() && !builtIn) || type.extensions.isEmpty())
            continue;
        types.append(type);
    }
    s.endArray();
    return types;
}

void writeShares(QSettings& s, const QList<NetworkShare>& shares)
{
    s.remove(u"Shares"_s);
    s.beginWriteArray(u"Shares"_s, static_cast<int>(shares.size()));
    for (int i = 0; i < shares.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(u"Path"_s, shares[i].path);
        s.setValue(u"Name"_s, shares[i].name);
        if (shares[i].content)
            s.setValue(u"Content"_s, true);
        const ShareScan& scan = shares[i].scan;
        if (shares[i].customScanSchedule)
            s.setValue(u"ScanCustomSchedule"_s, true);
        else if (scan.scheduled)
            s.setValue(u"ScanCustomSchedule"_s, false);
        if (scan.scheduled)
            s.setValue(u"ScanScheduled"_s, true);
        s.setValue(u"ScanFrom"_s, scan.fromMinute);
        s.setValue(u"ScanUntil"_s, scan.untilMinute);
        if (scan.maxDepth > 0)
            s.setValue(u"ScanDepth"_s, scan.maxDepth);
    }
    s.endArray();
}

// Paths written by hand are tidied (unc::canonical; a mapped drive becomes
// the share it maps); what is no share at all, or twice, is left out.
QList<NetworkShare> readShares(QSettings& s)
{
    if (!s.contains(u"Shares/size"_s)) {
        writeShares(s, {});
        return {};
    }
    QList<NetworkShare> shares;
    const int size = s.beginReadArray(u"Shares"_s);
    for (int i = 0; i < size; ++i) {
        s.setArrayIndex(i);
        const QString path = Settings::sharePath(s.value(u"Path"_s).toString());
        if (path.isEmpty()
            || std::ranges::any_of(shares, [&](const NetworkShare& n) { return unc::equal(n.path.toStdWString(), path.toStdWString()); }))
            continue;
        ShareScan scan;
        scan.scheduled = s.value(u"ScanScheduled"_s, false).toBool();
        scan.fromMinute = std::clamp(s.value(u"ScanFrom"_s, scan.fromMinute).toInt(), 0, 1439);
        scan.untilMinute = std::clamp(s.value(u"ScanUntil"_s, scan.untilMinute).toInt(), 0, 1439);
        scan.maxDepth = std::clamp(s.value(u"ScanDepth"_s, 0).toInt(), 0, 1024);
        // Profiles written before the global schedule lack ScanCustomSchedule:
        // keep any previously scheduled share as custom, while unscheduled ones follow global.
        const bool customSchedule = s.contains(u"ScanCustomSchedule"_s)
            ? s.value(u"ScanCustomSchedule"_s, false).toBool()
            : scan.scheduled;
        shares.append({path, s.value(u"Name"_s).toString().trimmed(), s.value(u"Content"_s, false).toBool(), scan, customSchedule});
    }
    s.endArray();
    return shares;
}

constexpr QStringView kPluginGroup = u"Plugin."; // [Plugin.<id>]

// [Plugin.<id>] sections, as they are: nothing is written back that was
// not there (no defaults), and nothing dropped that is.
QList<PluginConfig> readPlugins(QSettings& s)
{
    QList<PluginConfig> plugins;
    for (const QString& group : s.childGroups()) {
        if (!group.startsWith(kPluginGroup) || group.size() <= kPluginGroup.size())
            continue;
        PluginConfig config;
        config.id = group.mid(kPluginGroup.size());
        s.beginGroup(group);
        for (const QString& key : s.childKeys()) {
            const QString value = s.value(key).toString();
            if (key == u"Enabled")
                config.enabled = s.value(key).toBool();
            else if (key == u"Confirmed")
                config.confirmed = s.value(key).toStringList();
            else if (key == u"Ai")
                config.ai = s.value(key).toBool();
            else if (key.startsWith(u"Keyword."))
                config.keywords.append({key.mid(8), value.trimmed()});
            else if (key.startsWith(u"Hotkey.") && !value.trimmed().isEmpty())
                config.hotkeys.append({key.mid(7), value.trimmed()});
            else if (key.startsWith(u"Setting."))
                config.settings.append({key.mid(8), value});
        }
        s.endGroup();
        plugins.append(std::move(config));
    }
    return plugins;
}

void writePlugins(QSettings& s, const QList<PluginConfig>& plugins)
{
    for (const QString& group : s.childGroups()) {
        if (group.startsWith(kPluginGroup))
            s.remove(group); // sections of plugins the list no longer has
    }
    for (const PluginConfig& config : plugins) {
        s.beginGroup(kPluginGroup + config.id);
        s.setValue(u"Enabled"_s, config.enabled);
        if (!config.confirmed.isEmpty())
            s.setValue(u"Confirmed"_s, config.confirmed);
        if (!config.ai)
            s.setValue(u"Ai"_s, false);
        for (const auto& [command, keyword] : config.keywords)
            s.setValue(u"Keyword."_s + command, keyword);
        for (const auto& [command, keys] : config.hotkeys)
            s.setValue(u"Hotkey."_s + command, keys);
        for (const auto& [key, value] : config.settings)
            s.setValue(u"Setting."_s + key, value);
        s.endGroup();
    }
}

} // namespace

const PluginConfig* Settings::plugin(QStringView id) const
{
    const auto it = std::find_if(plugins.cbegin(), plugins.cend(), [&](const PluginConfig& p) { return p.id == id; });
    return it == plugins.cend() ? nullptr : &*it;
}

QList<Settings::CommandHotkey> Settings::commandHotkeys() const
{
    QList<CommandHotkey> all;
    for (const PluginConfig& config : plugins) {
        if (!config.enabled)
            continue;
        for (const auto& [command, keys] : config.hotkeys)
            all.append({config.id, command, keys});
    }
    return all;
}

const WebShortcuts& Settings::webShortcutsInUse() const
{
    static const WebShortcuts empty;
    const auto* config = plugin(webplugin::kId);
    return config && config->enabled ? webShortcuts : empty;
}

PluginConfig& Settings::pluginConfig(const QString& id)
{
    const auto it = std::find_if(plugins.begin(), plugins.end(), [&](const PluginConfig& p) { return p.id == id; });
    if (it != plugins.end())
        return *it;
    PluginConfig config;
    config.id = id;
    plugins.append(std::move(config));
    return plugins.last();
}

QString Settings::sharePath(const QString& text)
{
    QString trimmed = text.trimmed();
    if (trimmed.size() >= 2 && trimmed.startsWith(u'"') && trimmed.endsWith(u'"'))
        trimmed = trimmed.mid(1, trimmed.size() - 2).trimmed();
    // A WebDAV folder's web address too ("https://nas:5006/dav/"): as WebClient opens it.
    if (const std::wstring dav = webdav::uncFromUrl(trimmed.toStdWString()); !dav.empty())
        return QString::fromStdWString(dav);
    const QString parsed = pathtext::pathFromText(trimmed);
    std::wstring path = (parsed.isEmpty() ? QDir::toNativeSeparators(trimmed) : parsed).toStdWString();
    if (path.size() >= 2 && path[1] == L':')
        path = unc::fromMappedDrive(path);
    // GitHub #114: a WebDAV folder in one form, however it was written, so
    // that one added already is seen to be ("\\nas@SSL\DavWWWRoot\dav" is "\\nas@SSL\dav").
    // Bare SMB servers ("\\127.0.0.1") are also accepted to index all shares on that server.
    return QString::fromStdWString(unc::canonicalRoot(path));
}

bool Settings::isNetworkPath(const QString& path)
{
    return onNetwork(win32::expandEnvironment(QDir::toNativeSeparators(path.trimmed()).toStdWString()));
}

std::vector<Settings::KnownFolder> Settings::knownFolders()
{
    struct Known {
        const KNOWNFOLDERID* id;
        const char* name;
        KnownFolder::Id which = KnownFolder::Other;
    };
    static const Known kKnown[] {
        {&FOLDERID_Desktop, QT_TRANSLATE_NOOP("ws::Settings", "桌面"), KnownFolder::Desktop},
        {&FOLDERID_Documents, QT_TRANSLATE_NOOP("ws::Settings", "文档")},
        {&FOLDERID_Downloads, QT_TRANSLATE_NOOP("ws::Settings", "下载"), KnownFolder::Downloads},
        {&FOLDERID_Pictures, QT_TRANSLATE_NOOP("ws::Settings", "图片")},
        {&FOLDERID_Videos, QT_TRANSLATE_NOOP("ws::Settings", "视频")},
        {&FOLDERID_Music, QT_TRANSLATE_NOOP("ws::Settings", "音乐")},
    };
    std::vector<KnownFolder> known;
    const auto add = [&known](const QString& name, QString path, KnownFolder::Id id = KnownFolder::Other) {
        path = QDir::toNativeSeparators(path.trimmed());
        while (path.size() > 3 && path.endsWith(u'\\'))
            path.chop(1);
        if (path.isEmpty()
            || std::ranges::any_of(known, [&](const KnownFolder& k) { return k.path.compare(path, Qt::CaseInsensitive) == 0; }))
            return;
        const bool network = isNetworkPath(path);
        if (!network) { // one on a server is not looked for (that can take long)
            const DWORD attributes = ::GetFileAttributesW(reinterpret_cast<const wchar_t*>(path.utf16()));
            if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
                return;
        }
        known.push_back({name.isEmpty() ? path : name, path, network, id});
    };
    for (const Known& k : kKnown) {
        PWSTR folder = nullptr;
        // Not checked by Windows: that looks on the server for a folder redirected there.
        if (SUCCEEDED(::SHGetKnownFolderPath(*k.id, KF_FLAG_DONT_VERIFY, nullptr, &folder)))
            add(QCoreApplication::translate("ws::Settings", k.name), QString::fromWCharArray(folder), k.which);
        ::CoTaskMemFree(folder);
    }
    // OneDrive's roots, personal and work, named as they are ("OneDrive - Contoso").
    for (const wchar_t* variable : {L"OneDrive", L"OneDriveCommercial"}) {
        wchar_t value[MAX_PATH] {};
        if (const DWORD n = ::GetEnvironmentVariableW(variable, value, MAX_PATH); n > 0 && n < MAX_PATH) {
            const QString path = QString::fromWCharArray(value, static_cast<qsizetype>(n));
            add(QDir(QDir::fromNativeSeparators(path)).dirName(), path);
        }
    }
    return known;
}

QString Settings::localDocuments()
{
    PWSTR folder = nullptr;
    const HRESULT got = ::SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DONT_VERIFY, nullptr, &folder);
    const QString path = SUCCEEDED(got) ? QString::fromWCharArray(folder) : QString();
    ::CoTaskMemFree(folder);
    return isNetworkPath(path) ? QString() : path;
}

QStringList Settings::defaultIndexFolders()
{
    std::vector<KnownFolder> known = knownFolders();
    std::erase_if(known, [](const KnownFolder& k) { return k.network; });
    const auto inside = [](const QString& path, const QString& folder) {
        const QString prefix = folder.endsWith(u'\\') ? folder : folder + u'\\';
        return path.size() > folder.size() && path.startsWith(prefix, Qt::CaseInsensitive);
    };
    QStringList folders;
    for (const KnownFolder& k : known) {
        // In another one: OneDrive's root holds the desktop and documents it backs up.
        if (std::ranges::none_of(known, [&](const KnownFolder& o) { return inside(k.path, o.path); }))
            folders.push_back(k.path);
    }
    return folders;
}

QString Settings::normalizedJumpKeys(const QString& keys)
{
    QString result;
    for (const QChar c : keys.toUpper()) {
        if (((c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')) && !result.contains(c))
            result += c;
    }
    return result.isEmpty() ? defaultJumpKeys() : result;
}

QString Settings::filePath()
{
    const QMutexLocker locked(&g_filePathMutex);
    if (g_filePath.isEmpty())
        g_filePath = QSettings(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s).fileName();
    return g_filePath;
}

QString Settings::storedRenderer()
{
    QSettings s(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s);
    return resolveRenderer(s.value(u"Launcher/Renderer"_s).toString().trimmed().toLower());
}

QString Settings::resolveRenderer(const QString& renderer)
{
    if (renderer == u"software" || renderer == u"d3d11")
        return renderer;
    return defaultRenderer();
}

QString Settings::defaultRenderer()
{
    // Only machines with little memory save the ~50 MB that D3D11 costs. The
    // RAM fitted, not what Windows has left of it: an 8 GB PC reports ~7.8 GB.
    ULONGLONG installedKB = 0;
    if (!::GetPhysicallyInstalledSystemMemory(&installedKB)) {
        MEMORYSTATUSEX status {sizeof(status)};
        if (::GlobalMemoryStatusEx(&status))
            installedKB = (status.ullTotalPhys >> 10) + (512ull << 10); // round up what the firmware keeps
    }
    return installedKB >= 8ull << 20 ? u"d3d11"_s : u"software"_s;
}

bool Settings::lowMemory()
{
    MEMORYSTATUSEX status {sizeof(status)};
    return ::GlobalMemoryStatusEx(&status) && status.ullTotalPhys <= 16ull << 30;
}

void Settings::useProfile(const QString& folder)
{
    g_profile = QDir::toNativeSeparators(QDir(folder).absolutePath());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, g_profile); // <folder>\WinShun\WinShun.ini
    const QMutexLocker locked(&g_filePathMutex);
    g_filePath.clear();
}

QString Settings::profile()
{
    return g_profile;
}

QString Settings::portableFolder()
{
    wchar_t exe[MAX_PATH * 2] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (length == 0 || length >= std::size(exe))
        return {};
    const QString folder = QFileInfo(QString::fromWCharArray(exe, static_cast<qsizetype>(length))).absolutePath()
        + u"/data"_s;
    return QFileInfo(folder).isDir() ? QDir::toNativeSeparators(folder) : QString();
}

bool Settings::isPortableProfile(const QString& profile, const QString& portableFolder)
{
    if (profile.isEmpty() || portableFolder.isEmpty())
        return false;
    const auto same = [](const QString& a, const QString& b) {
        return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
    };
    return same(profile, portableFolder);
}

void Settings::setRemovedByDeleting(bool on)
{
    g_removedByDeleting = on;
}

bool Settings::removedByDeleting()
{
    return g_removedByDeleting;
}

QString Settings::dataDir()
{
    if (!g_profile.isEmpty())
        return g_profile;
    return QDir::toNativeSeparators(
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/WinShun"_s);
}

QString Settings::indexDir() const
{
    if (indexFolder.isEmpty())
        return dataDir();
    const std::wstring expanded = win32::expandEnvironment(indexFolder.toStdWString());
    return QDir::toNativeSeparators(QDir::cleanPath(QString::fromStdWString(expanded)));
}

QString Settings::resolveLanguage(const QString& language)
{
    if (const QString normalized = uiLanguage::normalize(language); !normalized.isEmpty())
        return normalized;
    // The language Windows itself is shown in (core/ExplorerLanguage.h).
    const auto system = explorerlang::system();
    if (system == explorerlang::Language::Chinese)
        return u"zh"_s;
    if (system == explorerlang::Language::ChineseTraditional)
        return u"zh_TW"_s;
    return system == explorerlang::Language::Russian ? u"ru"_s : u"en"_s;
}

QString Settings::quickFilterProblem(const QString& query)
{
    const ParsedQuery parsed = parseQuery(query);
    if (!parsed.error.isEmpty())
        return parsed.error;
    if (parsed.isEmpty())
        return QCoreApplication::translate("ws::Settings", "请填写筛选条件，例如 !$RECYCLE.BIN\\ 或 ext:pdf size:>1mb");
    return {};
}

FileTypes Settings::defaultFileTypes()
{
    FileTypes types;
    for (const BuiltInFileType& b : kBuiltInFileTypes)
        types.append({{}, extensionsOf(b), QString::fromLatin1(b.id), QString::fromLatin1(b.id)});
    return types;
}

namespace {
const QRegularExpression& extensionSeparators()
{
    static const QRegularExpression separators(u"[\\s,;，；、]+"_s);
    return separators;
}
} // namespace

QStringList Settings::fileTypeExtensions(const QString& text)
{
    // "*", "*.*", as a Chinese input method may type them too ("＊。＊").
    const auto everyFile = [](const QString& word) {
        return (word.contains(u'*') || word.contains(u'＊'))
            && std::ranges::all_of(word, [](QChar c) { return QStringView(u"*＊.。．").contains(c); });
    };
    if (std::ranges::any_of(text.split(extensionSeparators(), Qt::SkipEmptyParts), everyFile))
        return {QString::fromLatin1(kEveryFileExtension)};
    return fileExtensions(text);
}

QStringList Settings::fileExtensions(const QString& text)
{
    QStringList extensions;
    for (QString ext : text.split(extensionSeparators(), Qt::SkipEmptyParts)) {
        while (ext.startsWith(u'*') || ext.startsWith(u'.'))
            ext.remove(0, 1);
        ext = ext.sliced(ext.lastIndexOf(u'.') + 1).toLower(); // "tar.gz": what comes after the last dot
        // What no name ends in (a path, a pattern) is no extension.
        if (ext.isEmpty() || ext.contains(u'\\') || ext.contains(u'/') || ext.contains(u':') || ext.contains(u'*')
            || ext.contains(u'?') || extensions.contains(ext))
            continue;
        extensions.append(ext);
    }
    return extensions;
}

QStringList Settings::fileNamePatterns(const QString& text)
{
    static const QRegularExpression separators(u"[,;，；、\\r\\n]+"_s);
    QStringList patterns;
    for (QString pattern : text.split(separators, Qt::SkipEmptyParts)) {
        pattern = pattern.trimmed();
        // Wildcards alone ("*", "*.*") would be every file.
        const bool everyFile = std::ranges::all_of(pattern, [](QChar c) { return c == u'*' || c == u'?' || c == u'.'; });
        if (everyFile || pattern.contains(u'\\') || pattern.contains(u'/') || pattern.contains(u':')
            || patterns.contains(pattern, Qt::CaseInsensitive))
            continue;
        patterns.append(pattern);
    }
    return patterns;
}

QStringList Settings::contentExtensionList(const QString& text)
{
    static const QRegularExpression separators(u"[\\s,;，；、]+"_s);
    QStringList extensions;
    for (QString ext : text.split(separators, Qt::SkipEmptyParts)) {
        while (ext.startsWith(u'*') || ext.startsWith(u'.'))
            ext.remove(0, 1);
        ext = ext.toLower();
        if (!ext.isEmpty() && !extensions.contains(ext))
            extensions.append(ext);
    }
    return extensions;
}

QString Settings::programFileName(const QString& text)
{
    QString app = QFileInfo(text.trimmed()).fileName();
    if (!app.isEmpty() && !app.endsWith(u".exe", Qt::CaseInsensitive))
        app += u".exe"_s;
    return app;
}

QString Settings::excludedFolderName(const QString& text)
{
    QString name = QDir::fromNativeSeparators(text.trimmed());
    while (name.endsWith(u'/'))
        name.chop(1);
    return name;
}

QString Settings::normalizedHotkey(const QString& shortcut)
{
    return hotkeys::normalized(shortcut);
}

bool Settings::hotkeyAllowed(const QString& shortcut)
{
    return hotkeys::allowed(shortcut);
}

bool Settings::dialogJumpHotkeyAllowed(const QString& shortcut)
{
    // The dialog can have the caret in its file name, address or search box.
    // Leave editing, renaming, navigation and the bar's own commands alone.
    const QString key = hotkeys::normalized(shortcut);
    if (!hotkeys::allowed(key))
        return false;
    const auto parts = key.split(u'+');
    const auto& main = parts.last();
    if (main == u"tab" || main == u"enter" || main == u"printscreen" || hotkeys::navigationKey(main).vk)
        return false;
    if (!parts.contains(u"ctrl") && !parts.contains(u"alt") && !parts.contains(u"win")
        && !(main.size() > 1 && main.startsWith(u'f')))
        return false;
    static const QStringList reserved {u"ctrl+a"_s, u"ctrl+c"_s, u"ctrl+v"_s, u"ctrl+x"_s, u"ctrl+y"_s, u"ctrl+z"_s,
        u"ctrl+shift+z"_s, u"ctrl+shift+c"_s, u"ctrl+shift+d"_s, u"ctrl+o"_s, u"ctrl+="_s, u"ctrl+-"_s,
        u"ctrl+f"_s, u"ctrl+e"_s, u"ctrl+l"_s, u"ctrl+d"_s, u"ctrl+shift+n"_s, u"ctrl+space"_s, u"alt+space"_s,
        u"alt+d"_s, u"alt+f4"_s, u"alt+b"_s, u"alt+r"_s, u"f2"_s, u"f4"_s, u"f5"_s, u"f6"_s, u"f10"_s, u"shift+f10"_s};
    return !reserved.contains(key);
}

bool Settings::dialogJumpHotkeyTaken(const QString& shortcut) const
{
    const QString key = hotkeys::normalized(shortcut);
    if (key.size() >= 2 && key.back() >= u'1' && key.back() <= u'9' && key[key.size() - 2] == u'+') {
        const auto modifier = key.chopped(2);
        if ((dialogBar && modifier == numberKeys) || (clipboard && modifier == clipboardQuickPaste))
            return true;
    }
    auto used = activeGlobalHotkeys();
    if (dialogBar)
        used.append(previewHotkey);
    return previewkeys::usedGlobally(shortcut, used);
}

bool Settings::setAppName(const QString& path, const QString& name)
{
    if (path.isEmpty())
        return false;
    const QString clean = cleanAppName(name);
    const auto it = std::ranges::find_if(appNames, [&](const AppName& n) { return n.path.compare(path, Qt::CaseInsensitive) == 0; });
    if (it == appNames.end()) {
        if (clean.isEmpty())
            return false;
        appNames.push_back({path, clean});
    } else if (clean.isEmpty()) {
        appNames.erase(it);
    } else if (it->name != clean) {
        it->name = clean;
    } else {
        return false;
    }
    return true;
}

bool Settings::moveStripChip(int from, int to)
{
    const int count = static_cast<int>(fileTypes.size()) + 1; // the kinds and 文件夹
    if (from < 0 || from >= count || to < 0 || to >= count || from == to)
        return false;
    // The places in order: -1 for 文件夹, a kind's index otherwise.
    QList<int> places;
    places.reserve(count);
    for (int i = 0; i < fileTypes.size(); ++i)
        places.append(i);
    places.insert(std::clamp(folderChipAt, 0, count - 1), -1);
    places.move(from, to);
    FileTypes moved;
    moved.reserve(fileTypes.size());
    for (int i = 0; i < count; ++i) {
        if (places[i] < 0)
            folderChipAt = i;
        else
            moved.append(fileTypes[places[i]]);
    }
    fileTypes = std::move(moved);
    return true;
}

FileTypes Settings::namedFileTypes() const
{
    FileTypes types = fileTypes;
    for (FileType& type : types) {
        if (!type.name.isEmpty())
            continue;
        for (const BuiltInFileType& b : kBuiltInFileTypes) {
            if (type.id == QLatin1StringView(b.id))
                type.name = QCoreApplication::translate("ws::Settings", b.name);
        }
    }
    return types;
}

KindOrder Settings::resultKindOrder() const
{
    return kindOrder == u"folders" ? KindOrder::FoldersFirst
        : kindOrder == u"mixed"    ? KindOrder::Mixed
                                   : KindOrder::FilesFirst;
}

QStringList Settings::defaultPreferredTypes()
{
    return kDefaultPreferredTypes;
}

Settings Settings::defaults()
{
    Settings d;
    d.excludedPaths = kDefaultExcludedPaths;
    d.excludedNames = kDefaultExcludedNames;
    d.excludedFileNames = {u"~$*"_s}; // Office's and WPS's lock files
    d.indexFolders = defaultIndexFolders();
    d.contentExtensions = kDefaultContentExtensions;
    d.preferredTypes = defaultPreferredTypes();
    d.clipboard = windowsClipboardHistory(); // whoever kept Windows' clipboard history keeps ours
    d.clipboardExcludedApps = kDefaultClipboardExcludedApps;
    d.webShortcuts = defaultWebShortcuts();
    d.fileTypes = defaultFileTypes();
    d.networkExcludedNames = kDefaultNetworkExcludedNames;
    d.networkExcludedFiles = kDefaultNetworkExcludedFiles;
    d.renderer = defaultRenderer();
    d.transparency = lowMemory() ? u"off"_s : u"on"_s;
    d.corners = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11 ? u"round"_s : u"square"_s;
    if (removedByDeleting())
        d.explorerMenu = d.explorerPinPicture = d.explorerHangPicture = d.uriProtocol = false;
    return d;
}

bool Settings::hasClipboardSettings()
{
    if (fileHeld(QDir::toNativeSeparators(filePath()).toStdWString(), std::chrono::seconds(3)))
        return true; // not known yet: nothing to tell of as new
    QSettings s(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s);
    return s.contains(u"Clipboard/Enabled"_s);
}

bool Settings::windowsClipboardHistory()
{
    DWORD on = 0;
    DWORD size = sizeof on;
    return ::RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Clipboard", L"EnableClipboardHistory",
               RRF_RT_REG_DWORD, nullptr, &on, &size)
            == ERROR_SUCCESS
        && on != 0;
}

bool Settings::exists()
{
    return QFileInfo::exists(filePath());
}

QStringList Settings::activeGlobalHotkeys() const
{
    auto used = globalHotkeys();
    if (dropPie)
        used.append(dropPieHotkey);
    for (const auto& command : commandHotkeys())
        used.append(command.keys);
    return used;
}

bool Settings::fileHotkeyTaken(const QString& key, const QString* except) const
{
    if (key.isEmpty())
        return false;
    const auto taken = [&](const QString& binding) { return &binding != except && binding == key; };
    return taken(revealHotkey) || taken(terminalHotkey)
        || std::ranges::any_of(resultPrograms, taken, &rowactions::Program::hotkey);
}

void Settings::load()
{
    ini::flush(filePath(), std::chrono::seconds(3)); // what save() asked for, read back
    const bool held = fileHeld(QDir::toNativeSeparators(filePath()).toStdWString(), std::chrono::seconds(3));
    QSettings s(QSettings::IniFormat, QSettings::UserScope, u"WinShun"_s, u"WinShun"_s);
    const Settings d = defaults();
    if (held || s.status() == QSettings::AccessError) {
        // Not one key asked of it: those missing are written back with their
        // defaults (readOrDefault), and all of them are missing now.
        qWarning("WinShun: another program holds the settings file, not read yet; nothing is saved over it");
        *this = d;
        unread = true;
        return;
    }
    unread = false;
    // Before anything below writes to it: nothing in it, a new install.
    const bool firstRun = s.allKeys().isEmpty();
    onboardingComplete = readOrDefault(s, u"Setup/Completed"_s, !firstRun);
    onboardingCapturePending = readOrDefault(s, u"Setup/CapturePending"_s, false);

    doubleCtrl = readOrDefault(s, u"Launcher/DoubleCtrl"_s, d.doubleCtrl);
    doubleTapAction = readOrDefault(s, u"Launcher/DoubleTapAction"_s, d.doubleTapAction);
    if (!doubletap::valid(doubleTapAction))
        doubleTapAction = d.doubleTapAction;
    doubleTapKey = readOrDefault(s, u"Launcher/DoubleTapKey"_s, d.doubleTapKey).trimmed().toLower();
    if (doubleTapKey != u"alt" && doubleTapKey != u"shift")
        doubleTapKey = d.doubleTapKey;
    doubleCtrlKey = readOrDefault(s, u"Launcher/DoubleCtrlKey"_s, d.doubleCtrlKey).trimmed().toLower();
    if (doubleCtrlKey != u"left" && doubleCtrlKey != u"right")
        doubleCtrlKey = d.doubleCtrlKey;
    doubleCtrlPauseInGames = readOrDefault(s, u"Launcher/DoubleCtrlPauseInGames"_s, d.doubleCtrlPauseInGames);
    doubleCtrlPauseInFullScreen
        = readOrDefault(s, u"Launcher/DoubleCtrlPauseInFullScreen"_s, d.doubleCtrlPauseInFullScreen);
    doubleCtrlExcludedApps = readOrDefault(s, u"Launcher/DoubleCtrlExcludedApps"_s, d.doubleCtrlExcludedApps);
    hotkey = readOrDefault(s, u"Launcher/Hotkey"_s, d.hotkey);
    panelHotkey = readOrDefault(s, u"Launcher/PanelHotkey"_s, d.panelHotkey).trimmed();
    settingsHotkey = readOrDefault(s, u"Launcher/SettingsHotkey"_s, d.settingsHotkey).trimmed();
    adminTapHinted = readOrDefault(s, u"Launcher/AdminTapHinted"_s, d.adminTapHinted);
    adminDialogHinted = readOrDefault(s, u"Launcher/AdminDialogHinted"_s, d.adminDialogHinted);
    tessoaPickerHinted = readOrDefault(s, u"Launcher/TessoaPickerHinted"_s, d.tessoaPickerHinted);
    rustyfilesStateHinted = readOrDefault(s, u"Launcher/RustyfilesStateHinted"_s, d.rustyfilesStateHinted);
    noGraphicsDriverHinted = readOrDefault(s, u"Launcher/NoGraphicsDriverHinted"_s, d.noGraphicsDriverHinted);
    serviceUpdateHinted = readOrDefault(s, u"Launcher/ServiceUpdateHinted"_s, d.serviceUpdateHinted).trimmed();
    shortcutAgain = readOrDefault(s, u"Launcher/ShortcutAgain"_s, d.shortcutAgain).trimmed().toLower();
    if (shortcutAgain != u"panel")
        shortcutAgain = d.shortcutAgain;
    renderer = resolveRenderer(readOrDefault(s, u"Launcher/Renderer"_s, d.renderer).trimmed().toLower());
    proxyMode = readOrDefault(s, u"Proxy/Mode"_s, d.proxyMode).trimmed().toLower();
    if (proxyMode != u"none" && proxyMode != u"manual")
        proxyMode = d.proxyMode;
    proxyAddress = readOrDefault(s, u"Proxy/Address"_s, d.proxyAddress).trimmed();
    recordHistory = readOrDefault(s, u"Launcher/History"_s, d.recordHistory);
    rememberAdmin = readOrDefault(s, u"Launcher/RememberAdmin"_s, d.rememberAdmin);
    mergeFileScope = readOrDefault(s, u"Results/MergeFileScope"_s, d.mergeFileScope);
    appsTab = readOrDefault(s, u"Results/AppsTab"_s, d.appsTab);
    queryHistoryKeys = readOrDefault(s, u"Launcher/QueryHistoryKeys"_s, d.queryHistoryKeys);
    if (queryHistoryKeys != u"ctrl" && queryHistoryKeys != u"alt" && queryHistoryKeys != u"off")
        queryHistoryKeys = d.queryHistoryKeys;
    queryHistoryHover = readOrDefault(s, u"Launcher/QueryHistoryHover"_s, d.queryHistoryHover);
    searchLogo = readOrDefault(s, u"Launcher/SearchLogo"_s, d.searchLogo);
    logoRightClick = readOrDefault(s, u"Launcher/LogoRightClick"_s, d.logoRightClick);
    if (logoRightClick != u"menu" && logoRightClick != u"top" && logoRightClick != u"center" && logoRightClick != u"restore")
        logoRightClick = d.logoRightClick;
    dialogJump = readOrDefault(s, u"Launcher/DialogJump"_s, d.dialogJump);
    dialogJumpHotkey = readOrDefault(s, u"Launcher/DialogJumpHotkey"_s, d.dialogJumpHotkey).trimmed();
    if (!dialogJumpHotkeyAllowed(dialogJumpHotkey))
        dialogJumpHotkey = d.dialogJumpHotkey;
    dialogBar = readOrDefault(s, u"Launcher/DialogBar"_s, d.dialogBar);
    dialogBarPlace = readOrDefault(s, u"Launcher/DialogBarPlace"_s, d.dialogBarPlace).trimmed().toLower();
    if (dialogBarPlace != u"below" && dialogBarPlace != u"left" && dialogBarPlace != u"right")
        dialogBarPlace = d.dialogBarPlace;
    dialogBarFolderOnly = readOrDefault(s, u"Launcher/DialogBarFolderOnly"_s, d.dialogBarFolderOnly);
    dialogBarFolderFirst = readOrDefault(s, u"Launcher/DialogBarFolderFirst"_s, d.dialogBarFolderFirst);
    dialogBarSuggestions =readOrDefault(s, u"Launcher/DialogBarSuggestions"_s, d.dialogBarSuggestions);
    dialogBarSuggestOpen = readOrDefault(s, u"Launcher/DialogBarSuggestOpen"_s, d.dialogBarSuggestOpen);
    dialogBarSuggestClipboard = readOrDefault(s, u"Launcher/DialogBarSuggestClipboard"_s, d.dialogBarSuggestClipboard);
    dialogBarSuggestFavorites = readOrDefault(s, u"Launcher/DialogBarSuggestFavorites"_s, d.dialogBarSuggestFavorites);
    dialogBarSuggestRecent = readOrDefault(s, u"Launcher/DialogBarSuggestRecent"_s, d.dialogBarSuggestRecent);
    dialogBarHover = readOrDefault(s, u"Launcher/DialogBarHover"_s, d.dialogBarHover);
    dialogAutoJump = readOrDefault(s, u"Launcher/DialogAutoJump"_s, d.dialogAutoJump);
    dialogAutoJumpWhen = readOrDefault(s, u"Launcher/DialogAutoJumpWhen"_s, d.dialogAutoJumpWhen).trimmed().toLower();
    if (dialogAutoJumpWhen != u"back")
        dialogAutoJumpWhen = d.dialogAutoJumpWhen;
    // Turned on before there was the question: no need to ask.
    dialogAutoJumpAsked = readOrDefault(s, u"Launcher/DialogAutoJumpAsked"_s, dialogAutoJump);
    dialogRememberFolder = readOrDefault(s, u"Launcher/DialogRememberFolder"_s, d.dialogRememberFolder);
    dialogBarExcludedApps = readOrDefault(s, u"Launcher/DialogBarExcludedApps"_s, d.dialogBarExcludedApps);
    fileManager = readOrDefault(s, u"Launcher/FileManager"_s, d.fileManager).trimmed().toLower();
    if (std::ranges::none_of(filemanager::kSettingNames, [&](const auto& entry) { return fileManager == QLatin1StringView(entry.second); }))
        fileManager = d.fileManager;
    fileManagerOpenCommand = readOrDefault(s, u"Launcher/FileManagerOpenCommand"_s, d.fileManagerOpenCommand).trimmed();
    fileManagerRevealCommand = readOrDefault(s, u"Launcher/FileManagerRevealCommand"_s, d.fileManagerRevealCommand).trimmed();
    openInOriginTab = readOrDefault(s, u"Launcher/OpenInOriginTab"_s, d.openInOriginTab);
    // What Win顺 adds to Windows. An ini with other things in it but not these
    // is an earlier version's, which had them on. A new copy removed by
    // deleting its folder has them off, written at once: loading writes to the
    // ini too (below), so the next load is not a first run.
    const struct {
        bool Settings::* on;
        QString key;
    } added[] = {
        {&Settings::explorerMenu, u"Launcher/ExplorerMenu"_s},
        {&Settings::explorerPinPicture, u"Launcher/ExplorerPinPicture"_s},
        {&Settings::explorerHangPicture, u"Launcher/ExplorerHangPicture"_s},
        {&Settings::uriProtocol, u"Launcher/UriProtocol"_s},
    };
    for (const auto& a : added) {
        this->*a.on = readOrDefault(s, a.key, !firstRun || d.*a.on);
        if (firstRun && removedByDeleting())
            s.setValue(a.key, this->*a.on);
    }
    // On for new installs; an ini from before without the key had it off.
    explorerTyping = readOrDefault(s, u"Launcher/ExplorerTyping"_s, firstRun ? d.explorerTyping : false);
    dialogTyping = readOrDefault(s, u"Launcher/DialogTyping"_s, explorerTyping);
    explorerTypingFrame = readOrDefault(s, u"Launcher/ExplorerTypingFrame"_s, d.explorerTypingFrame);
    desktopTyping = readOrDefault(s, u"Launcher/DesktopTyping"_s, d.desktopTyping);
    spacePreview = readOrDefault(s, u"Launcher/SpacePreview"_s, d.spacePreview);
    spacePreviewFolders = readOrDefault(s, u"Launcher/SpacePreviewFolders"_s, d.spacePreviewFolders);
    spacePreviewSkipTypes =
        fileExtensions(readOrDefault(s, u"Launcher/SpacePreviewSkipTypes"_s, d.spacePreviewSkipTypes).join(u' '));
    opusTyping = readOrDefault(s, u"Launcher/OpusTyping"_s, d.opusTyping);
    oneCommanderTyping = readOrDefault(s, u"Launcher/OneCommanderTyping"_s, d.oneCommanderTyping);
    arkeTyping = readOrDefault(s, u"Launcher/ArkeTyping"_s, d.arkeTyping);
    everythingCompat = readOrDefault(s, u"Launcher/EverythingCompat"_s, d.everythingCompat);
    opusTypingScope = readOrDefault(s, u"Launcher/OpusTypingScope"_s, d.opusTypingScope).trimmed().toLower();
    if (opusTypingScope != u"all")
        opusTypingScope = d.opusTypingScope;
    folderTyping = readOrDefault(s, u"Launcher/FolderTyping"_s, d.folderTyping).trimmed().toLower();
    if (folderTyping != u"only" && folderTyping != u"level")
        folderTyping = d.folderTyping; // the folder first (GitHub #110), for those who had nothing to set before too
    folderMenu = readOrDefault(s, u"Launcher/FolderMenu"_s, d.folderMenu).trimmed().toLower();
    if (folderMenu != u"auto" && folderMenu != u"on" && folderMenu != u"off")
        folderMenu = d.folderMenu;
    folderMenuExplorer = readOrDefault(s, u"Launcher/FolderMenuExplorer"_s, d.folderMenuExplorer);
    folderMenuDesktop = readOrDefault(s, u"Launcher/FolderMenuDesktop"_s, d.folderMenuDesktop);
    folderMenuArke = readOrDefault(s, u"Launcher/FolderMenuArke"_s, d.folderMenuArke);
    folderMenuDouble = readOrDefault(s, u"Launcher/FolderMenuDouble"_s, d.folderMenuDouble);
    folderMenuMiddle = readOrDefault(s, u"Launcher/FolderMenuMiddle"_s, d.folderMenuMiddle);
    if (!folderMenuDouble && !folderMenuMiddle) // no way left to open it: the double click back (#196)
        folderMenuDouble = true;
    if (!folderMenuExplorer && !folderMenuDesktop && !folderMenuArke) // nowhere left: all back
        folderMenuExplorer = folderMenuDesktop = folderMenuArke = true;
    folderMenuFavorites = readOrDefault(s, u"Launcher/FolderMenuFavorites"_s, d.folderMenuFavorites);
    folderMenuRecent = readOrDefault(s, u"Launcher/FolderMenuRecent"_s, d.folderMenuRecent);
    folderMenuWindows = readOrDefault(s, u"Launcher/FolderMenuWindows"_s, d.folderMenuWindows);
    folderMenuFavoriteFolders = readOrDefault(s, u"Launcher/FolderMenuFavoriteFolders"_s, d.folderMenuFavoriteFolders);
    folderMenuFavoriteFiles = readOrDefault(s, u"Launcher/FolderMenuFavoriteFiles"_s, d.folderMenuFavoriteFiles);
    folderMenuFavoriteApps = readOrDefault(s, u"Launcher/FolderMenuFavoriteApps"_s, d.folderMenuFavoriteApps);
    folderMenuFavoritePlaces = readOrDefault(s, u"Launcher/FolderMenuFavoritePlaces"_s, d.folderMenuFavoritePlaces);
    folderMenuFavoriteCommands = readOrDefault(s, u"Launcher/FolderMenuFavoriteCommands"_s, d.folderMenuFavoriteCommands);
    if (!folderMenuFavoriteFolders && !folderMenuFavoriteFiles && !folderMenuFavoriteApps
        && !folderMenuFavoritePlaces && !folderMenuFavoriteCommands) {
        folderMenuFavoriteFolders = folderMenuFavoriteFiles = folderMenuFavoriteApps
            = folderMenuFavoritePlaces = folderMenuFavoriteCommands = true;
    }
    folderMenuAppsExpanded = readOrDefault(s, u"Launcher/FolderMenuAppsExpanded"_s, d.folderMenuAppsExpanded);
    const auto readInline = [&](const QString& key, int fallback) {
        if (s.contains(key) && s.value(key).toString().trimmed().compare(u"all"_s, Qt::CaseInsensitive) == 0)
            return kFolderMenuInlineAll;
        return clampFolderMenuInline(readOrDefault(s, key, fallback));
    };
    folderMenuFavoritesInline = readInline(u"Launcher/FolderMenuFavoritesInline"_s, d.folderMenuFavoritesInline);
    folderMenuRecentInline = readInline(u"Launcher/FolderMenuRecentInline"_s, d.folderMenuRecentInline);
    folderMenuWindowsInline = readInline(u"Launcher/FolderMenuWindowsInline"_s, d.folderMenuWindowsInline);
    if (!folderMenuFavorites && !folderMenuRecent && !folderMenuWindows) // a menu of nothing: back to all (#51)
        folderMenuFavorites = folderMenuRecent = folderMenuWindows = true;
    folderMenuItemSearch = readOrDefault(s, u"Launcher/FolderMenuItemSearch"_s, d.folderMenuItemSearch);
    folderMenuItemCopyPath = readOrDefault(s, u"Launcher/FolderMenuItemCopyPath"_s, d.folderMenuItemCopyPath);
    folderMenuItemCmd = readOrDefault(s, u"Launcher/FolderMenuItemCmd"_s, d.folderMenuItemCmd);
    folderMenuItemPowerShell = readOrDefault(s, u"Launcher/FolderMenuItemPowerShell"_s, d.folderMenuItemPowerShell);
    folderMenuItemFavorite = readOrDefault(s, u"Launcher/FolderMenuItemFavorite"_s, d.folderMenuItemFavorite);
    folderMenuItemSettings = readOrDefault(s, u"Launcher/FolderMenuItemSettings"_s, d.folderMenuItemSettings);
    folderMenuFiles = readOrDefault(s, u"Launcher/FolderMenuFiles"_s, d.folderMenuFiles);
    folderMenuHotkey = readOrDefault(s, u"Launcher/FolderMenuHotkey"_s, d.folderMenuHotkey).trimmed();
    folderMenuOpusBefore = readOrDefault(s, u"Launcher/FolderMenuOpusBefore"_s, d.folderMenuOpusBefore);
    folderMenuOpusMiddleBefore = readOrDefault(s, u"Launcher/FolderMenuOpusMiddleBefore"_s, d.folderMenuOpusMiddleBefore);
    folderMenuOpusSingleMiddleBefore
        = readOrDefault(s, u"Launcher/FolderMenuOpusSingleMiddleBefore"_s, d.folderMenuOpusSingleMiddleBefore);
    dropPie = readOrDefault(s, u"Favorites/DropPie"_s, d.dropPie);
    dropPieHotkey = readOrDefault(s, u"Favorites/DropPieHotkey"_s, d.dropPieHotkey).trimmed();
    dropPieKeyTakenTold = readOrDefault(s, u"Favorites/DropPieKeyTakenTold"_s, d.dropPieKeyTakenTold);

    kindOrder = s.contains(u"Results/KindOrder"_s) ? s.value(u"Results/KindOrder"_s).toString().trimmed().toLower()
        : s.value(u"Results/FoldersFirst"_s, false).toBool() ? u"folders"_s
                                                               : d.kindOrder;
    if (kindOrder != u"folders" && kindOrder != u"mixed")
        kindOrder = d.kindOrder;
    // In the file only when changed (save): one never changed follows the
    // default as later versions set it. As written by hand too: ".EXE; bat"
    // is exe and bat; empty, none.
    preferredTypes = s.contains(kPreferredTypesKey)
        ? fileExtensions(s.value(kPreferredTypesKey).toStringList().join(u' '))
        : d.preferredTypes;
    if (preferredTypes == d.preferredTypes)
        s.remove(kPreferredTypesKey); // as the first build with it wrote it
    preferredFolders = readOrDefault(s, u"Results/PreferredFolders"_s, d.preferredFolders);
    newestFolders = readOrDefault(s, u"Results/NewestFolders"_s, d.newestFolders);
    showModified = readOrDefault(s, u"Results/ShowModified"_s, d.showModified);
    showModifiedTime = readOrDefault(s, u"Results/ShowModifiedTime"_s, d.showModifiedTime);
    showFileSize = readOrDefault(s, u"Results/ShowFileSize"_s, d.showFileSize);
    liveRefresh = readOrDefault(s, u"Results/LiveRefresh"_s, d.liveRefresh);
    typeCounts = readOrDefault(s, u"Results/TypeCounts"_s, d.typeCounts);
    typeKeywordSpace = readOrDefault(s, u"Results/TypeKeywordSpace"_s, d.typeKeywordSpace);
    folderKeyword = normalizedTypeKeyword(readOrDefault(s, u"Results/FolderKeyword"_s, d.folderKeyword)).value_or(d.folderKeyword);
    doubleClickToOpen = readOrDefault(s, u"Results/DoubleClickToOpen"_s, d.doubleClickToOpen);
    clickPreviews = readOrDefault(s, u"Results/ClickPreviews"_s, d.clickPreviews);
    defaultSystemMenu = readOrDefault(s, u"Results/DefaultSystemMenu"_s, d.defaultSystemMenu);
    tabEntersFavoriteFolder = readOrDefault(s, u"Results/TabEntersFavoriteFolder"_s, d.tabEntersFavoriteFolder);
    thumbnails = readOrDefault(s, u"Results/Thumbnails"_s, d.thumbnails);
    // Before there was a choice of buttons there was one switch, for the
    // delete button (GitHub #316): off, the buttons as they were without it.
    if (s.contains(kRowActionsKey)) {
        rowActions = rowactions::normalized(s.value(kRowActionsKey).toStringList());
    } else {
        rowActions = d.rowActions;
        if (!readOrDefault(s, u"Results/DeleteButton"_s, true))
            rowActions.removeAll(u"delete"_s);
    }
    searchApps = readOrDefault(s, u"Results/SearchApps"_s, d.searchApps);
    searchWindows = readOrDefault(s, u"Results/SearchWindows"_s, d.searchWindows);
    searchSystem = readOrDefault(s, u"Results/SearchSystem"_s, d.searchSystem);
    matchChineseVariants = readOrDefault(s, u"Results/MatchChineseVariants"_s, d.matchChineseVariants);
    regexMode = readOrDefault(s, u"Results/RegexMode"_s, d.regexMode);
    fuzzyMode = readOrDefault(s, u"Results/FuzzyMode"_s, d.fuzzyMode).trimmed().toLower();
    if (fuzzyMode != u"off" && fuzzyMode != u"fallback" && fuzzyMode != u"on")
        fuzzyMode = d.fuzzyMode;
    if (!s.contains(u"Results/Sort"_s) && s.value(u"Results/SortByModified"_s).toBool())
        s.setValue(u"Results/Sort"_s, u"newest"_s); // 0.6.0's switch: newest first, or best match
    s.remove(u"Results/SortByModified"_s);
    sort = readOrDefault(s, u"Results/Sort"_s, d.sort).trimmed().toLower();
    if (!isSortName(sort))
        sort = d.sort;
    startList = readOrDefault(s, u"Results/StartList"_s, d.startList).trimmed().toLower();
    recentItems = std::clamp(readOrDefault(s, u"Results/RecentItems"_s, d.recentItems), 1, 200);
    favoritesOnStart = readOrDefault(s, u"Results/FavoritesOnStart"_s, d.favoritesOnStart);
    if (s.contains(u"Results/FavoriteStyle"_s)) {
        favoriteStyle = readOrDefault(s, u"Results/FavoriteStyle"_s, d.favoriteStyle).trimmed().toLower();
        if (favoriteStyle != u"tiles" && favoriteStyle != u"icons")
            favoriteStyle = d.favoriteStyle;
    } else {
        favoriteStyle = readOrDefault(s, u"Results/FavoriteTiles"_s, false) ? u"tiles"_s : u"list"_s;
    }
    favoriteTileLines = std::clamp(readOrDefault(s, u"Results/FavoriteTileLines"_s, d.favoriteTileLines), 1, 10);
    if (startList != u"modified" && startList != u"none")
        startList = d.startList;
    homeApps = readOrDefault(s, u"Results/HomeApps"_s, d.homeApps).trimmed().toLower();
    if (homeApps != u"favorites" && homeApps != u"none")
        homeApps = d.homeApps;
    homeAppsHidden = readOrDefault(s, u"Results/HomeAppsHidden"_s, d.homeAppsHidden);
    homeAppsHidden.removeAll(QString());
    if (s.contains(u"Launcher/ClearAfterMinutes"_s)) {
        clearAfterMinutes = std::clamp(readOrDefault(s, u"Launcher/ClearAfterMinutes"_s, d.clearAfterMinutes), -1, 1440);
    } else {
        clearAfterMinutes = readOrDefault(s, u"Launcher/ClearOnOpen"_s, false) ? 0 : -1;
    }
    openMode = readOrDefault(s, u"Launcher/OpenMode"_s, d.openMode).trimmed().toLower();
    if (openMode != u"panel" && openMode != u"fullscreen")
        openMode = d.openMode;
    autoPanelForContent = readOrDefault(s, u"Launcher/AutoPanelForContent"_s, d.autoPanelForContent);
    reopenWhereLeft = readOrDefault(s, u"Launcher/ReopenWhereLeft"_s, d.reopenWhereLeft);
    pinnedOnTop = readOrDefault(s, u"Launcher/PinnedOnTop"_s, d.pinnedOnTop);
    keepPinned = readOrDefault(s, u"Launcher/KeepPinned"_s, d.keepPinned);
    pinnedCloses = readOrDefault(s, u"Launcher/PinnedCloses"_s, d.pinnedCloses);
    englishOnOpen = readOrDefault(s, u"Launcher/EnglishOnOpen"_s, d.englishOnOpen);
    clipboardFillSeconds = std::clamp(readOrDefault(s, u"Launcher/ClipboardFill"_s, d.clipboardFillSeconds), 0, 60);
    numberKeys = readOrDefault(s, u"Results/NumberKeys"_s, d.numberKeys).trimmed().toLower();
    if (numberKeys != u"alt" && numberKeys != u"off")
        numberKeys = d.numberKeys;
    numberHints = readOrDefault(s, u"Results/NumberHints"_s, d.numberHints).trimmed().toLower();
    if (numberHints != u"held" && numberHints != u"always" && numberHints != u"off")
        numberHints = d.numberHints;
    letterJump = readOrDefault(s, u"Results/LetterJump"_s, d.letterJump);
    letterJumpLauncherOnOpen = readOrDefault(s, u"Results/LetterJumpLauncherOnOpen"_s, d.letterJumpLauncherOnOpen);
    letterJumpDialogBarOnOpen = readOrDefault(s, u"Results/LetterJumpDialogBarOnOpen"_s, d.letterJumpDialogBarOnOpen);
    letterJumpClipboardOnOpen = readOrDefault(s, u"Results/LetterJumpClipboardOnOpen"_s, d.letterJumpClipboardOnOpen);
    letterJumpOnOpenDelayMs = std::clamp(readOrDefault(s, u"Results/LetterJumpOnOpenDelayMs"_s, d.letterJumpOnOpenDelayMs), 0, 5000);
    letterJumpKey = readOrDefault(s, u"Results/LetterJumpKey"_s, d.letterJumpKey).trimmed().toLower();
    if (letterJumpKey != u"ctrl" && letterJumpKey != u"alt" && letterJumpKey != u"shift")
        letterJumpKey = d.letterJumpKey;
    letterJumpKeys = normalizedJumpKeys(readOrDefault(s, u"Results/LetterJumpKeys"_s, d.letterJumpKeys));
    shortcutHelp = readOrDefault(s, u"Results/ShortcutHelp"_s, d.shortcutHelp);
    footerHints = readOrDefault(s, u"Results/FooterHints"_s, d.footerHints);
    pureSearch = readOrDefault(s, u"Results/PureSearch"_s, d.pureSearch);
    panelListsAll = readOrDefault(s, u"Panel/ListAll"_s, d.panelListsAll);
    scopeButton = readOrDefault(s, u"Appearance/ScopeButton"_s, d.scopeButton);
    openAnimation = readOrDefault(s, u"Appearance/OpenAnimation"_s, d.openAnimation);
    searchShadow = readOrDefault(s, u"Appearance/SearchShadow"_s, d.searchShadow).trimmed().toLower();
    if (searchShadow != u"standard" && searchShadow != u"light" && searchShadow != u"none")
        searchShadow = d.searchShadow;
    rememberWindowSize = readOrDefault(s, u"Appearance/RememberWindowSize"_s, d.rememberWindowSize);
    settingsEdgeScroll = readOrDefault(s, u"Appearance/SettingsEdgeScroll"_s, d.settingsEdgeScroll).trimmed().toLower();
    if (!isSettingsEdgeScrollMode(settingsEdgeScroll))
        settingsEdgeScroll = d.settingsEdgeScroll;
    donateOnGleaningPage = readOrDefault(s, u"Appearance/DonateOnGleaningPage"_s, d.donateOnGleaningPage);
    gleaningSeenWorks = readOrDefault(s, u"Gleaning/SeenWorks"_s, d.gleaningSeenWorks);
    hoverTips = readOrDefault(s, u"Appearance/HoverTips"_s, d.hoverTips);
    hoverTipsInterface = readOrDefault(s, u"Appearance/HoverTipsInterface"_s, d.hoverTipsInterface);
    hoverTipsActions = readOrDefault(s, u"Appearance/HoverTipsActions"_s, d.hoverTipsActions);
    hoverTipsPaths = readOrDefault(s, u"Appearance/HoverTipsPaths"_s, d.hoverTipsPaths);
    if (!hoverTipsInterface && !hoverTipsActions && !hoverTipsPaths)
        hoverTipsInterface = hoverTipsActions = hoverTipsPaths = true;
    previewWith = readOrDefault(s, u"Results/PreviewWith"_s, d.previewWith).trimmed().toLower();
    if (previewWith != u"builtin")
        previewWith = d.previewWith;
    previewFollowsPointer = readOrDefault(s, u"Results/PreviewFollowsPointer"_s, d.previewFollowsPointer);
    previewRestore = readOrDefault(s, u"Results/PreviewRestore"_s, d.previewRestore);
    previewHotkey = readOrDefault(s, u"Results/PreviewHotkey"_s, d.previewHotkey).trimmed();
    if (!previewHotkey.isEmpty()) {
        previewHotkey = previewkeys::normalized(previewHotkey);
        if (previewHotkey.isEmpty())
            previewHotkey = d.previewHotkey;
    }
    openHotkey = previewkeys::normalizedOpen(readOrDefault(s, u"Results/OpenHotkey"_s, d.openHotkey).trimmed());
    if (openHotkey == previewHotkey)
        openHotkey.clear();
    resultPrograms.clear();
    revealHotkey.clear();
    terminalHotkey.clear();
    const auto fileKey = [&](const QString& setting, auto normalize) {
        const QString key = normalize(s.value(setting).toString());
        return key == openHotkey || key == previewHotkey || fileHotkeyTaken(key) ? QString() : key;
    };
    terminalHotkey = fileKey(u"Results/TerminalHotkey"_s, previewkeys::normalizedOpen);
    const int programCount = s.beginReadArray(u"ResultPrograms"_s);
    for (int i = 0; i < programCount; ++i) {
        s.setArrayIndex(i);
        const QString path = s.value(u"Path"_s).toString();
        if (QDir::isAbsolutePath(path) && path.endsWith(u".exe", Qt::CaseInsensitive))
            resultPrograms.append({path, fileKey(u"Hotkey"_s, previewkeys::normalizedOpen)});
    }
    s.endArray();
    // An existing key wins over the optional location key, including a program's.
    revealHotkey = fileKey(u"Results/RevealHotkey"_s, previewkeys::normalizedReveal);
    terminal = readOrDefault(s, u"Results/Terminal"_s, d.terminal).trimmed().toLower();
    if (!kTerminals.contains(terminal))
        terminal = d.terminal;
    terminalCommand = readOrDefault(s, u"Results/TerminalCommand"_s, d.terminalCommand).trimmed();

    theme = readOrDefault(s, u"Appearance/Theme"_s, d.theme).trimmed().toLower();
    if (theme != u"light" && theme != u"dark")
        theme = d.theme;
    language = uiLanguage::normalize(readOrDefault(s, u"Appearance/Language"_s, d.language));
    if (language.isEmpty())
        language = d.language;
    transparency = readOrDefault(s, u"Appearance/Transparency"_s, d.transparency).trimmed().toLower();
    const auto glassPercent = [&s](const QString& key, int fallback) {
        bool valid = false;
        const int value = s.value(key, fallback).toInt(&valid);
        return valid ? std::clamp(value, 0, 100) : fallback;
    };
    glassTransparency = glassPercent(u"Appearance/GlassTransparency"_s, d.glassTransparency);
    glassClarity = glassPercent(u"Appearance/GlassClarity"_s, d.glassClarity);
    // It used to be a switch: "false" was turned off by hand, "true" was mostly
    // the default written back.
    taskbarIcon = readOrDefault(s, u"Appearance/TaskbarIcon"_s, d.taskbarIcon).trimmed().toLower();
    if (taskbarIcon != u"mono")
        taskbarIcon = d.taskbarIcon;
    uiSize = readOrDefault(s, u"Appearance/UiSize"_s, d.uiSize).trimmed().toLower();
    uiFont = readOrDefault(s, u"Appearance/UiFont"_s, d.uiFont).trimmed();
    if (!uisize::isValid(uiSize))
        uiSize = d.uiSize;
    maxRows = std::clamp(readOrDefault(s, u"Appearance/MaxRows"_s, d.maxRows), 4, 20);
    corners = readOrDefault(s, u"Appearance/Corners"_s, d.corners).trimmed().toLower();
    if (corners != u"round" && corners != u"square")
        corners = d.corners;
    uiStyle = readOrDefault(s, u"Appearance/UiStyle"_s, d.uiStyle).trimmed().toLower();
    if (uiStyle != u"brand" && uiStyle != u"tactile" && uiStyle != u"liquid")
        uiStyle = d.uiStyle;
    const QString rawSeasonal = readOrDefault(s, u"Appearance/SeasonalTheme"_s, d.seasonalTheme).trimmed().toLower();
    seasonalTheme = rawSeasonal == u"off" ? u"off"_s : u"auto"_s;
    seasonalFullTheme = readOrDefault(s, u"Appearance/SeasonalFullTheme"_s, d.seasonalFullTheme);
    seasonalPrompted = readOrDefault(s, u"Appearance/SeasonalPrompted"_s, d.seasonalPrompted).trimmed().toLower();
    if (transparency == u"false" || transparency == u"true") {
        transparency = transparency == u"false" ? u"off"_s : d.transparency;
        s.setValue(u"Appearance/Transparency"_s, transparency);
    } else if (transparency != u"on" && transparency != u"off") { // also an old "auto"
        transparency = d.transparency;
    }

    autoUpdate = readOrDefault(s, u"Update/Automatic"_s, d.autoUpdate);
    updateNotify = readOrDefault(s, u"Update/Notify"_s, d.updateNotify);
    pluginAutoUpdate = readOrDefault(s, u"Update/Plugins"_s, autoUpdate);
    usageReport = readOrDefault(s, u"Update/UsageReport"_s, d.usageReport);
    // Picked folders some program garbled before they were kept (#346): as they were.
    backupFolder = ungarbledPath(readOrDefault(s, u"Backup/Folder"_s, d.backupFolder));
    backupKeep = readOrDefault(s, u"Backup/Keep"_s, d.backupKeep);
    if (backupKeep != 3 && backupKeep != 5)
        backupKeep = d.backupKeep;
    settingsSync = readOrDefault(s, u"Sync/Enabled"_s, d.settingsSync);
    settingsSyncFavorites = readOrDefault(s, u"Sync/Favorites"_s, d.settingsSyncFavorites);

    portableFolders.clear();
    for (const QString& folder : readOrDefault(s, u"Apps/PortableFolders"_s, d.portableFolders)) {
        if (const QString path = ungarbledPath(folder.trimmed()); !path.isEmpty() && !portableFolders.contains(path, Qt::CaseInsensitive))
            portableFolders.push_back(path);
    }
    hiddenApps = readOrDefault(s, u"Apps/Hidden"_s, d.hiddenApps);
    hiddenApps.removeAll(QString());
    appNames = readAppNames(s);

    excludedPaths = readOrDefault(s, u"Index/ExcludedPaths"_s, d.excludedPaths);
    excludedNames = readOrDefault(s, u"Index/ExcludedNames"_s, d.excludedNames);
    // As written by hand too: ".WBK; bak" is wbk and bak.
    excludedTypes = fileExtensions(readOrDefault(s, u"Index/ExcludedTypes"_s, d.excludedTypes).join(u' '));
    excludedFileNames = fileNamePatterns(readOrDefault(s, u"Index/ExcludedFileNames"_s, d.excludedFileNames).join(u';'));
    includeRemovableDrives = readOrDefault(s, u"Index/IncludeRemovableDrives"_s, d.includeRemovableDrives);
    searchOwnData = readOrDefault(s, u"Index/SearchOwnData"_s, d.searchOwnData);
    selectedDrives.reset();
    if (s.contains(u"Index/Drives"_s)) {
        selectedDrives = QStringList{};
        for (QString root : s.value(u"Index/Drives"_s).toStringList()) {
            root = root.trimmed().toUpper();
            if (root.size() == 3 && root.endsWith(u'\\'))
                root.chop(1);
            if (root.size() == 2 && root[0] >= u'A' && root[0] <= u'Z' && root[1] == u':' && !selectedDrives->contains(root))
                selectedDrives->append(root);
        }
    }
    rescanOnStartup = readOrDefault(s, u"Index/RescanOnStartup"_s, d.rescanOnStartup);
    indexAccess = readOrDefault(s, u"Index/Access"_s, d.indexAccess).trimmed().toLower();
    if (indexAccess != u"service" && indexAccess != u"direct" && indexAccess != u"walk")
        indexAccess = d.indexAccess;
    indexFolder = ungarbledPath(readOrDefault(s, u"Index/Folder"_s, d.indexFolder).trimmed());
    // GitHub #52. Whole disks were all there was: an older file without the
    // key goes on so (written, so that it stays so), a new install starts
    // with auto.
    if (!s.contains(u"Index/Scope"_s)) {
        indexScope = firstRun ? d.indexScope : u"drives"_s;
        s.setValue(u"Index/Scope"_s, indexScope);
    } else {
        indexScope = s.value(u"Index/Scope"_s).toString().trimmed().toLower();
        if (indexScope != u"drives" && indexScope != u"folders")
            indexScope = d.indexScope;
    }
    // As written, nested ones too: an empty list stays empty (no defaults put
    // back). Never written: the account's known folders, as they are now,
    // and not written on reading (GitHub #52 review: frozen there, a known
    // folder moved later was looked for where it was), only once only the
    // chosen folders are indexed (chooseDefaultIndexFolders) or the user
    // edits them.
    indexFoldersChosen = s.contains(u"Index/Folders"_s);
    indexFolders = indexFoldersChosen ? s.value(u"Index/Folders"_s).value<QStringList>() : d.indexFolders;
    folderVerifyHours = std::clamp(readOrDefault(s, u"Index/FolderVerifyHours"_s, d.folderVerifyHours), 0, 24 * 7);
    followIndexedLinks = readOrDefault(s, u"Index/FollowIndexedLinks"_s, d.followIndexedLinks);
    folderHintDismissed = readOrDefault(s, u"Index/FolderHintDismissed"_s, d.folderHintDismissed);

    contentSearch = readOrDefault(s, u"Content/Enabled"_s, d.contentSearch);
    contentExtensions = readOrDefault(s, u"Content/Extensions"_s, d.contentExtensions);
    const int contentDefaults = s.value(u"Content/DefaultsVersion"_s, 1).toInt();
    if (contentDefaults < kContentDefaultsVersion) {
        // Version 1 defaulted to just "txt". A list the user edited is left
        // alone, and so is "txt" set by hand since.
        if (contentDefaults < 2 && contentExtensions == QStringList {u"txt"_s}) {
            contentExtensions = d.contentExtensions;
            s.setValue(u"Content/Extensions"_s, contentExtensions);
        }
        s.setValue(u"Content/DefaultsVersion"_s, kContentDefaultsVersion);
    }
    // MaxFileSizeMB once held for every kind of text file: a size set there
    // holds for code and data too, until they have their own.
    const auto* oldDefaults = contentDefaults < 3 ? &kContentMaxSizeMBBefore3
        : contentDefaults < 4                     ? &kContentMaxSizeMB3
                                                  : nullptr;
    for (std::size_t k = 0; k < ContentSizeLimits::kKinds; ++k) {
        double fallback = d.contentMaxSizeMB[k];
        if ((k == ContentSizeLimits::Code || k == ContentSizeLimits::Data) && !s.contains(kContentSizeKeys[k])
            && contentMaxSizeMB[0] != d.contentMaxSizeMB[0])
            fallback = contentMaxSizeMB[0];
        double mb = readOrDefault(s, kContentSizeKeys[k], fallback);
        if (oldDefaults && mb == (*oldDefaults)[k]) { // never changed: the new default
            mb = d.contentMaxSizeMB[k];
            s.setValue(kContentSizeKeys[k], mb);
        }
        contentMaxSizeMB[k] = roundedSizeMB(mb);
    }
    // The index used to be on by default, and save() runs only on a change:
    // an older ini without the key had it on, and keeps it (off would clear
    // it). Written either way, so a new install stays new on its next start.
    if (!s.contains(u"Content/Index"_s)) {
        contentIndex = firstRun ? d.contentIndex : true;
        s.setValue(u"Content/Index"_s, contentIndex);
    } else {
        contentIndex = s.value(u"Content/Index"_s).toBool();
    }
    contentIndexPaused = readOrDefault(s, u"Content/IndexPaused"_s, d.contentIndexPaused);
    contentIndexWhenIdle = readOrDefault(s, u"Content/IndexWhenIdle"_s, d.contentIndexWhenIdle);
    contentInLowPriority = readOrDefault(s, u"Content/IncludeSystemFolders"_s, d.contentInLowPriority);
    contentFolders = readOrDefault(s, u"Content/Folders"_s, d.contentFolders);
    contentDocuments = readOrDefault(s, u"Content/Documents"_s, d.contentDocuments);

    clipboard = readOrDefault(s, u"Clipboard/Enabled"_s, d.clipboard);
    clipboardWinV = readOrDefault(s, u"Clipboard/WinV"_s, d.clipboardWinV);
    clipboardHotkey = readOrDefault(s, u"Clipboard/Hotkey"_s, d.clipboardHotkey);
    clipboardDoubleTap = readOrDefault(s, u"Clipboard/DoubleTap"_s, d.clipboardDoubleTap).trimmed().toLower();
    if (!tapkey::valid(clipboardDoubleTap))
        clipboardDoubleTap.clear();
    pastePlainHotkey = readOrDefault(s, u"Clipboard/PastePlainHotkey"_s, d.pastePlainHotkey).trimmed();
    clipboardMaxItems = readOrDefault(s, u"Clipboard/MaxItems"_s, d.clipboardMaxItems);
    if (clipboardMaxItems != 0) // 0 = no limit (GitHub #32)
        clipboardMaxItems = std::clamp(clipboardMaxItems, 10, 100000);
    clipboardMaxDays = std::clamp(readOrDefault(s, u"Clipboard/MaxDays"_s, d.clipboardMaxDays), 0, 3650);
    clipboardMissingFiles = readOrDefault(s, u"Clipboard/MissingFiles"_s, d.clipboardMissingFiles).trimmed().toLower();
    if (clipboardMissingFiles != u"hide" && clipboardMissingFiles != u"clean")
        clipboardMissingFiles = d.clipboardMissingFiles;
    clipboardImages = readOrDefault(s, u"Clipboard/Images"_s, d.clipboardImages);
    clipboardPrivateWindows = readOrDefault(s, u"Clipboard/PrivateWindows"_s, d.clipboardPrivateWindows);
    clipboardCopySound = readOrDefault(s, u"Clipboard/CopySound"_s, d.clipboardCopySound);
    // Clipboard/Images used to gate Win顺 screenshots too; an upgrade with it off keeps them off.
    const QString screenshotDefault = clipboardImages ? d.clipboardScreenshots : u"off"_s;
    clipboardScreenshots = readOrDefault(s, u"Clipboard/Screenshots"_s, screenshotDefault).trimmed().toLower();
    if (clipboardScreenshots != u"all" && clipboardScreenshots != u"copied" && clipboardScreenshots != u"off")
        clipboardScreenshots = screenshotDefault;
    // Clipboard/ClickToPaste was a switch until 0.83: on is "paste".
    clipboardClickAction = readOrDefault(s, u"Clipboard/ClickAction"_s,
        s.value(u"Clipboard/ClickToPaste"_s, false).toBool() ? u"paste"_s : d.clipboardClickAction).trimmed().toLower();
    if (clipboardClickAction != u"none" && clipboardClickAction != u"select" && clipboardClickAction != u"copy" && clipboardClickAction != u"paste")
        clipboardClickAction = d.clipboardClickAction;
    clipboardPlainByDefault = readOrDefault(s, u"Clipboard/PlainByDefault"_s, d.clipboardPlainByDefault);
    clipboardTypeTextPaste = readOrDefault(s, u"Clipboard/TypeTextPaste"_s, d.clipboardTypeTextPaste);
    clipboardUiSize = readOrDefault(s, u"Clipboard/UiSize"_s, d.clipboardUiSize).trimmed().toLower();
    if (!uisize::isValid(clipboardUiSize))
        clipboardUiSize = d.clipboardUiSize;
    // Clipboard/LargePictures was a switch until 0.28: on is "large".
    clipboardPictureSize = readOrDefault(s, u"Clipboard/PictureSize"_s,
        s.value(u"Clipboard/LargePictures"_s, false).toBool() ? u"large"_s : d.clipboardPictureSize).trimmed().toLower();
    if (clipboardPictureSize != u"small" && clipboardPictureSize != u"standard" && clipboardPictureSize != u"large")
        clipboardPictureSize = d.clipboardPictureSize;
    clipboardKeepPlace = readOrDefault(s, u"Clipboard/KeepPlace"_s, d.clipboardKeepPlace);
    clipboardKeepPinned = readOrDefault(s, u"Clipboard/KeepPinned"_s, d.clipboardKeepPinned);
    clipboardDuplicates = readOrDefault(s, u"Clipboard/KeepDuplicates"_s, d.clipboardDuplicates);
    // Clipboard/AtPointer was a switch until 0.37: on is "pointer".
    clipboardOpenAt = readOrDefault(s, u"Clipboard/OpenAt"_s,
        s.value(u"Clipboard/AtPointer"_s, false).toBool() ? u"pointer"_s : d.clipboardOpenAt).trimmed().toLower();
    if (clipboardOpenAt != u"caret" && clipboardOpenAt != u"pointer" && clipboardOpenAt != u"last")
        clipboardOpenAt = d.clipboardOpenAt;
    clipboardPreviewRestore = readOrDefault(s, u"Clipboard/PreviewRestore"_s, d.clipboardPreviewRestore);
    clipboardLinkTitles = readOrDefault(s, u"Clipboard/LinkTitles"_s, d.clipboardLinkTitles);
    clipboardMaskSecrets = readOrDefault(s, u"Clipboard/MaskSecrets"_s, d.clipboardMaskSecrets);
    clipboardOpenTab = readOrDefault(s, u"Clipboard/OpenTab"_s, d.clipboardOpenTab).trimmed().toLower();
    static const QRegularExpression openTab(u"^(all|last|text|links|images|files|pinned|group:[1-9][0-9]{0,17})$"_s);
    if (!openTab.match(clipboardOpenTab).hasMatch())
        clipboardOpenTab = d.clipboardOpenTab;
    clipboardPauseInFullScreen = readOrDefault(s, u"Clipboard/PauseInFullScreen"_s, d.clipboardPauseInFullScreen);
    clipboardFlipAbove = readOrDefault(s, u"Clipboard/FlipAbove"_s, d.clipboardFlipAbove);
    clipboardHoldToStep = readOrDefault(s, u"Clipboard/HoldToStep"_s, d.clipboardHoldToStep);
    clipboardPasteElevated = readOrDefault(s, u"Clipboard/PasteElevated"_s, d.clipboardPasteElevated);
    clipboardSearchBoxSide = readOrDefault(s, u"Clipboard/SearchBoxSide"_s, d.clipboardSearchBoxSide).trimmed().toLower();
    if (clipboardSearchBoxSide != u"far")
        clipboardSearchBoxSide = d.clipboardSearchBoxSide;
    clipboardSearchBox = readOrDefault(s, u"Clipboard/SearchBox"_s, d.clipboardSearchBox);
    clipboardSimple = readOrDefault(s, u"Clipboard/Simple"_s, d.clipboardSimple);
    clipboardHoverPreview = readOrDefault(s, u"Clipboard/HoverPreview"_s, d.clipboardHoverPreview);
    clipboardRowButtons = readOrDefault(s, u"Clipboard/RowButtons"_s, d.clipboardRowButtons);
    clipboardExcludedApps = readOrDefault(s, u"Clipboard/ExcludedApps"_s, d.clipboardExcludedApps);
    clipboardShiftInsertApps = readOrDefault(s, u"Clipboard/ShiftInsertApps"_s, d.clipboardShiftInsertApps);
    clipboardNumberKeys = readOrDefault(s, u"Clipboard/NumberKeys"_s, d.clipboardNumberKeys).trimmed().toLower();
    if (clipboardNumberKeys != u"ctrl" && clipboardNumberKeys != u"off")
        clipboardNumberKeys = d.clipboardNumberKeys;
    clipboardQuickPaste = readOrDefault(s, u"Clipboard/QuickPaste"_s, d.clipboardQuickPaste).trimmed().toLower();
    if (clipboardQuickPaste != u"ctrl" && clipboardQuickPaste != u"alt")
        clipboardQuickPaste = d.clipboardQuickPaste;
    // Customizable keys inside the clipboard panel (#530): missing -> default,
    // empty -> none, invalid or clashing -> default (or none if taken too).
    for (const clipkeys::ActionInfo& a : clipkeys::kActions)
        clipboardKeys.set(a.action, {});
    for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
        const QString name = u"Clipboard/Keys/"_s + QLatin1StringView(a.id);
        QKeyCombination key = a.key;
        if (s.contains(name)) {
            const QVariant raw = s.value(name);
            const QString text = raw.metaType().id() == QMetaType::QStringList ? raw.toStringList().join(u',') : raw.toString();
            key = ClipboardKeys::parse(text).value_or(a.key);
        }
        if (clipboardKeys.problem(a.action, key, clipboardNumberKeys))
            key = clipboardKeys.problem(a.action, a.key, clipboardNumberKeys) ? QKeyCombination() : a.key;
        clipboardKeys.set(a.action, key);
    }

    taskbarWinS = readOrDefault(s, u"Taskbar/WinS"_s, d.taskbarWinS);
    winShiftS = readOrDefault(s, u"Taskbar/WinShiftS"_s, d.winShiftS);
    taskbarStartTyping = readOrDefault(s, u"Taskbar/StartMenuTyping"_s, d.taskbarStartTyping);
    taskbarSearchBox = readOrDefault(s, u"Taskbar/SearchBox"_s, d.taskbarSearchBox);
    taskbarSearchBoxStyle = readOrDefault(s, u"Taskbar/SearchBoxStyle"_s, d.taskbarSearchBoxStyle).trimmed().toLower();
    if (taskbarSearchBoxStyle != u"label" && taskbarSearchBoxStyle != u"icon")
        taskbarSearchBoxStyle = d.taskbarSearchBoxStyle;
    taskbarSearchBoxSide = readOrDefault(s, u"Taskbar/SearchBoxSide"_s, d.taskbarSearchBoxSide).trimmed().toLower();
    if (taskbarSearchBoxSide != u"tray")
        taskbarSearchBoxSide = d.taskbarSearchBoxSide;
    trayLeftAction = readOrDefault(s, u"Taskbar/TrayLeftAction"_s, d.trayLeftAction).trimmed();
    if (!trayaction::valid(trayLeftAction))
        trayLeftAction = d.trayLeftAction;
    trayMiddleAction = readOrDefault(s, u"Taskbar/TrayMiddleAction"_s, d.trayMiddleAction).trimmed();
    if (!trayaction::valid(trayMiddleAction))
        trayMiddleAction = d.trayMiddleAction;
    // 0.7.1 to 0.11: the box right of Start (a DLL in Explorer made room
    // there). The box has one place now (taskbar::SearchBox).
    s.remove(u"Taskbar/StartGap"_s);

    // The rest of [Capture] is the screenshot plugin's (MovedPlugins).
    captureEnabled = readOrDefault(s, u"Capture/Enabled"_s, d.captureEnabled);
    // Read, never written as a default: save drops it while empty, so a
    // default put back here wrote the file a second time after every save.
    capturePrintScreenBefore = s.value(u"Capture/PrintScreenBefore"_s).toString().trimmed();
    captureKeyword = readOrDefault(s, u"Capture/Keyword"_s, d.captureKeyword).trimmed();

    pasteFileEnabled = readOrDefault(s, u"PasteFile/Enabled"_s, d.pasteFileEnabled);
    pasteFileCtrlV = readOrDefault(s, u"PasteFile/CtrlV"_s, d.pasteFileCtrlV);
    pasteFileMenu = readOrDefault(s, u"PasteFile/Menu"_s, d.pasteFileMenu);
    if (!pasteFileCtrlV && !pasteFileMenu) // on, and no way to it: back to both
        pasteFileCtrlV = pasteFileMenu = true;

    // Before the list: writing it (defaults new to the file) rewrites the whole group.
    fileTypes = readFileTypes(s, d.fileTypes);
    QSet<QString> typeKeywords{folderKeyword};
    for (FileType& type : fileTypes) {
        if (typeKeywords.contains(type.keyword))
            type.keyword.clear();
        else if (!type.keyword.isEmpty())
            typeKeywords.insert(type.keyword);
    }

    folderChipAt = std::clamp(readOrDefault(s, u"Results/FolderChipAt"_s, d.folderChipAt), 0, static_cast<int>(fileTypes.size()));

    quickFilters = readQuickFilters(s, typeKeywords);
    shares = readShares(s);
    networkVerifyHours = std::clamp(readOrDefault(s, u"Network/VerifyHours"_s, d.networkVerifyHours), 0, 24 * 7);
    networkVerifyHoursUnwatched
        = std::clamp(readOrDefault(s, u"Network/VerifyHoursUnwatched"_s, d.networkVerifyHoursUnwatched), 0, 24 * 7);
    networkThreads = std::clamp(readOrDefault(s, u"Network/Threads"_s, d.networkThreads), 1, 64);
    networkExcludedNames = readOrDefault(s, u"Network/ExcludedNames"_s, d.networkExcludedNames);
    networkExcludedFiles = readOrDefault(s, u"Network/ExcludedFiles"_s, d.networkExcludedFiles);
    networkScanScheduled = readOrDefault(s, u"Network/ScanScheduled"_s, d.networkScanScheduled);
    networkScanFrom = std::clamp(readOrDefault(s, u"Network/ScanFrom"_s, d.networkScanFrom), 0, 1439);
    networkScanUntil = std::clamp(readOrDefault(s, u"Network/ScanUntil"_s, d.networkScanUntil), 0, 1439);

    mcp = readOrDefault(s, u"Mcp/Enabled"_s, d.mcp);
    mcpAllowOpen = readOrDefault(s, u"Mcp/AllowOpen"_s, d.mcpAllowOpen);
    mcpClipboard = readOrDefault(s, u"Mcp/Clipboard"_s, d.mcpClipboard);
    mcpScreenshot = readOrDefault(s, u"Mcp/Screenshot"_s, d.mcpScreenshot);
    mcpExcludedPaths = readOrDefault(s, u"Mcp/ExcludedPaths"_s, d.mcpExcludedPaths);
    mcpPlugins = readOrDefault(s, u"Mcp/Plugins"_s, d.mcpPlugins);
    mcpPluginActions = readOrDefault(s, u"Mcp/PluginActions"_s, d.mcpPluginActions);
    mcpSettings = readOrDefault(s, u"Mcp/Settings"_s, d.mcpSettings).trimmed().toLower();
    if (mcpSettings != u"auto" && mcpSettings != u"off")
        mcpSettings = d.mcpSettings;

    pluginDeveloperMode = readOrDefault(s, u"Plugins/DeveloperMode"_s, d.pluginDeveloperMode);
    pluginBuiltinsExpanded = readOrDefault(s, u"Plugins/BuiltinsExpanded"_s, d.pluginBuiltinsExpanded);
    pluginGalleryHidden = s.value(u"Plugins/GalleryHidden"_s).toStringList();
    pluginGalleryHidden.removeAll(QString());
    pluginGalleryHidden.removeDuplicates();
    pluginGalleryOrder = readOrDefault(s, u"Plugins/GalleryOrder"_s, d.pluginGalleryOrder).trimmed().toLower();
    if (pluginGalleryOrder != u"newest" && pluginGalleryOrder != u"updated")
        pluginGalleryOrder = d.pluginGalleryOrder;
    pluginMaxResident =std::clamp(readOrDefault(s, u"Plugins/MaxResident"_s, d.pluginMaxResident), 0, 64);
    plugins = readPlugins(s);
    // The former built-in and the old URL sample become one optional plugin.
    // Keep the old section for rollback, but read it only during this migration.
    if (!s.value(u"Plugins/WebSearchMigrated"_s, false).toBool()) {
        PluginConfig& config = pluginConfig(webplugin::kId.toString());
        if (!webplugin::value(config, u"shortcuts")) {
            const bool legacy = s.contains(u"WebSearch/size"_s);
            webSuggestions = legacy ? s.value(u"WebSearch/Suggestions"_s, true).toBool() : true;
            auto defaults = d.webShortcuts;
            if (!firstRun) {
                // These three belonged only to the old sample. Its overrides
                // (including a removed keyword) must decide their migration.
                defaults.removeIf([](const WebShortcut& shortcut) {
                    return shortcut.keyword == u"gh" || shortcut.keyword == u"yt" || shortcut.keyword == u"wiki";
                });
            }
            webShortcuts = legacy ? readWebShortcuts(s, defaults, webSuggestions) : defaults;
            QJsonArray legacyCommands;
            const QString root = pluginstorage::folder(dataDir());
            QFile userManifest(QDir(root).filePath(u"winshun.web/plugin.json"_s));
            if (!root.isEmpty() && userManifest.open(QIODevice::ReadOnly) && userManifest.size() <= (1 << 20)) {
                const auto object = QJsonDocument::fromJson(userManifest.readAll()).object();
                if (!object.contains(u"runtime"_s) && object.value(u"id"_s).toString() == webplugin::kId)
                    legacyCommands = object.value(u"commands"_s).toArray();
            }
            webplugin::mergeLegacyCommands(webShortcuts, config, legacyCommands);
            webplugin::store(config, webShortcuts, webSuggestions, webFallback, webBrowser);
            config.enabled = !firstRun || legacy || config.enabled;
            if (config.enabled && config.confirmed.isEmpty())
                config.confirmed = {u"none"_s}; // URL-only; the migration adds no permission.
        }
        writePlugins(s, plugins);
        s.setValue(u"Plugins/WebSearchMigrated"_s, true);
        s.sync();
    }
    webShortcuts = webplugin::shortcuts(plugin(webplugin::kId));
    webSuggestions = webplugin::suggestions(plugin(webplugin::kId));
    webFallback = webplugin::fallback(plugin(webplugin::kId));
    webBrowser = QDir::toNativeSeparators(webplugin::browser(plugin(webplugin::kId)).trimmed());
    // System switches used to be unconditional native backends. Preserve
    // existing users' system-search choice once; a fresh profile starts off.
    // Persist the marker even when off, so the second load is not an upgrade.
    if (!s.value(u"Plugins/SwitchesMigrated"_s, false).toBool()) {
        if (!plugin(switchwire::kPlugin) && !firstRun) {
            PluginConfig config;
            config.id = switchwire::kPlugin.toString();
            config.enabled = searchSystem;
            config.confirmed = {u"ui"_s, u"system:settings"_s};
            plugins.append(config);
            const QString group = u"Plugin."_s + config.id + u'/';
            s.setValue(group + u"Enabled"_s, config.enabled);
            s.setValue(group + u"Confirmed"_s, config.confirmed);
        }
        s.setValue(u"Plugins/SwitchesMigrated"_s, true);
        s.sync();
    }
    settle(); // an ini edited by hand, the index off and still 暂停
}

void Settings::save() const
{
    if (unread)
        return;
    ini::write(filePath(), [settings = *this](QSettings& s) { settings.writeTo(s); });
}

bool Settings::saveChecked() const
{
    return !unread && ini::writeAndWait(filePath(), [settings = *this](QSettings& s) { settings.writeTo(s); }, std::chrono::seconds(3));
}

// On the writer thread (ini::write), with a copy of the settings.
void Settings::writeTo(QSettings& s) const
{
    s.setValue(u"Setup/Completed"_s, onboardingComplete);
    s.setValue(u"Setup/CapturePending"_s, onboardingCapturePending);
    s.setValue(u"Launcher/DoubleCtrl"_s, doubleCtrl);
    s.setValue(u"Launcher/DoubleTapAction"_s, doubleTapAction);
    s.setValue(u"Launcher/DoubleTapKey"_s, doubleTapKey);
    s.setValue(u"Launcher/DoubleCtrlKey"_s, doubleCtrlKey);
    s.setValue(u"Launcher/DoubleCtrlPauseInGames"_s, doubleCtrlPauseInGames);
    s.setValue(u"Launcher/DoubleCtrlPauseInFullScreen"_s, doubleCtrlPauseInFullScreen);
    s.setValue(u"Launcher/DoubleCtrlExcludedApps"_s, doubleCtrlExcludedApps);
    s.setValue(u"Launcher/Hotkey"_s, hotkey);
    s.setValue(u"Launcher/PanelHotkey"_s, panelHotkey);
    s.setValue(u"Launcher/SettingsHotkey"_s, settingsHotkey);
    s.setValue(u"Launcher/AdminTapHinted"_s, adminTapHinted);
    s.setValue(u"Launcher/AdminDialogHinted"_s, adminDialogHinted);
    s.setValue(u"Launcher/TessoaPickerHinted"_s, tessoaPickerHinted);
    s.setValue(u"Launcher/RustyfilesStateHinted"_s, rustyfilesStateHinted);
    s.setValue(u"Launcher/NoGraphicsDriverHinted"_s, noGraphicsDriverHinted);
    s.setValue(u"Launcher/ServiceUpdateHinted"_s, serviceUpdateHinted);
    s.setValue(u"Launcher/ShortcutAgain"_s, shortcutAgain);
    s.setValue(u"Launcher/Renderer"_s, renderer);
    s.setValue(u"Proxy/Mode"_s, proxyMode);
    s.setValue(u"Proxy/Address"_s, proxyAddress);
    s.setValue(u"Launcher/History"_s, recordHistory);
    s.setValue(u"Launcher/RememberAdmin"_s, rememberAdmin);
    s.setValue(u"Launcher/DialogJump"_s, dialogJump);
    s.setValue(u"Launcher/DialogJumpHotkey"_s, dialogJumpHotkey);
    s.setValue(u"Launcher/DialogBar"_s, dialogBar);
    s.setValue(u"Launcher/DialogBarPlace"_s, dialogBarPlace);
    s.setValue(u"Launcher/DialogBarFolderOnly"_s, dialogBarFolderOnly);
    s.setValue(u"Launcher/DialogBarFolderFirst"_s, dialogBarFolderFirst);
    s.setValue(u"Launcher/DialogBarSuggestions"_s, dialogBarSuggestions);
    s.setValue(u"Launcher/DialogBarSuggestOpen"_s, dialogBarSuggestOpen);
    s.setValue(u"Launcher/DialogBarSuggestClipboard"_s, dialogBarSuggestClipboard);
    s.setValue(u"Launcher/DialogBarSuggestFavorites"_s, dialogBarSuggestFavorites);
    s.setValue(u"Launcher/DialogBarSuggestRecent"_s, dialogBarSuggestRecent);
    s.setValue(u"Launcher/DialogBarHover"_s, dialogBarHover);
    s.setValue(u"Launcher/DialogTyping"_s, dialogTyping);
    s.setValue(u"Launcher/DialogAutoJump"_s, dialogAutoJump);
    s.setValue(u"Launcher/DialogAutoJumpWhen"_s, dialogAutoJumpWhen);
    s.setValue(u"Launcher/DialogAutoJumpAsked"_s, dialogAutoJumpAsked);
    s.setValue(u"Launcher/DialogRememberFolder"_s, dialogRememberFolder);
    s.setValue(u"Launcher/DialogBarExcludedApps"_s, dialogBarExcludedApps);
    s.setValue(u"Launcher/FileManager"_s, fileManager);
    s.setValue(u"Launcher/FileManagerOpenCommand"_s, fileManagerOpenCommand);
    s.setValue(u"Launcher/FileManagerRevealCommand"_s, fileManagerRevealCommand);
    s.setValue(u"Launcher/OpenInOriginTab"_s, openInOriginTab);
    s.setValue(u"Launcher/ExplorerMenu"_s, explorerMenu);
    s.setValue(u"Launcher/ExplorerPinPicture"_s, explorerPinPicture);
    s.setValue(u"Launcher/ExplorerHangPicture"_s, explorerHangPicture);
    s.setValue(u"Launcher/UriProtocol"_s, uriProtocol);
    s.setValue(u"Launcher/ExplorerTyping"_s, explorerTyping);
    s.setValue(u"Launcher/ExplorerTypingFrame"_s, explorerTypingFrame);
    s.setValue(u"Launcher/DesktopTyping"_s, desktopTyping);
    s.setValue(u"Launcher/SpacePreview"_s, spacePreview);
    s.setValue(u"Launcher/SpacePreviewFolders"_s, spacePreviewFolders);
    s.setValue(u"Launcher/SpacePreviewSkipTypes"_s, spacePreviewSkipTypes);
    s.setValue(u"Launcher/OpusTyping"_s, opusTyping);
    s.setValue(u"Launcher/OneCommanderTyping"_s, oneCommanderTyping);
    s.setValue(u"Launcher/ArkeTyping"_s, arkeTyping);
    s.setValue(u"Launcher/EverythingCompat"_s, everythingCompat);
    s.setValue(u"Launcher/OpusTypingScope"_s, opusTypingScope);
    s.setValue(u"Launcher/FolderTyping"_s, folderTyping);
    s.setValue(u"Launcher/FolderMenu"_s, folderMenu);
    s.setValue(u"Launcher/FolderMenuExplorer"_s, folderMenuExplorer);
    s.setValue(u"Launcher/FolderMenuDesktop"_s, folderMenuDesktop);
    s.setValue(u"Launcher/FolderMenuArke"_s, folderMenuArke);
    s.setValue(u"Launcher/FolderMenuDouble"_s, folderMenuDouble);
    s.setValue(u"Launcher/FolderMenuMiddle"_s, folderMenuMiddle);
    s.setValue(u"Launcher/FolderMenuFavorites"_s, folderMenuFavorites);
    s.setValue(u"Launcher/FolderMenuRecent"_s, folderMenuRecent);
    s.setValue(u"Launcher/FolderMenuWindows"_s, folderMenuWindows);
    s.setValue(u"Launcher/FolderMenuFavoriteFolders"_s, folderMenuFavoriteFolders);
    s.setValue(u"Launcher/FolderMenuFavoriteFiles"_s, folderMenuFavoriteFiles);
    s.setValue(u"Launcher/FolderMenuFavoriteApps"_s, folderMenuFavoriteApps);
    s.setValue(u"Launcher/FolderMenuFavoritePlaces"_s, folderMenuFavoritePlaces);
    s.setValue(u"Launcher/FolderMenuFavoriteCommands"_s, folderMenuFavoriteCommands);
    s.setValue(u"Launcher/FolderMenuAppsExpanded"_s, folderMenuAppsExpanded);
    s.setValue(u"Launcher/FolderMenuFavoritesInline"_s, folderMenuFavoritesInline);
    s.setValue(u"Launcher/FolderMenuRecentInline"_s, folderMenuRecentInline);
    s.setValue(u"Launcher/FolderMenuWindowsInline"_s, folderMenuWindowsInline);
    s.setValue(u"Launcher/FolderMenuItemSearch"_s, folderMenuItemSearch);
    s.setValue(u"Launcher/FolderMenuItemCopyPath"_s, folderMenuItemCopyPath);
    s.setValue(u"Launcher/FolderMenuItemCmd"_s, folderMenuItemCmd);
    s.setValue(u"Launcher/FolderMenuItemPowerShell"_s, folderMenuItemPowerShell);
    s.setValue(u"Launcher/FolderMenuItemFavorite"_s, folderMenuItemFavorite);
    s.setValue(u"Launcher/FolderMenuItemSettings"_s, folderMenuItemSettings);
    s.setValue(u"Launcher/FolderMenuFiles"_s, folderMenuFiles);
    s.setValue(u"Launcher/FolderMenuHotkey"_s, folderMenuHotkey);
    s.setValue(u"Launcher/FolderMenuOpusBefore"_s, folderMenuOpusBefore);
    s.setValue(u"Launcher/FolderMenuOpusMiddleBefore"_s, folderMenuOpusMiddleBefore);
    s.setValue(u"Launcher/FolderMenuOpusSingleMiddleBefore"_s, folderMenuOpusSingleMiddleBefore);
    s.setValue(u"Favorites/DropPie"_s, dropPie);
    s.setValue(u"Favorites/DropPieHotkey"_s, dropPieHotkey);
    s.setValue(u"Favorites/DropPieKeyTakenTold"_s, dropPieKeyTakenTold);
    s.setValue(u"Results/KindOrder"_s, kindOrder);
    s.setValue(u"Results/FoldersFirst"_s, kindOrder == u"folders");
    if (preferredTypes == defaultPreferredTypes())
        s.remove(kPreferredTypesKey);
    else
        s.setValue(kPreferredTypesKey, preferredTypes);
    s.setValue(u"Results/PreferredFolders"_s, preferredFolders);
    s.setValue(u"Results/NewestFolders"_s, newestFolders);
    s.setValue(u"Results/ShowModified"_s, showModified);
    s.setValue(u"Results/ShowModifiedTime"_s, showModifiedTime);
    s.setValue(u"Results/ShowFileSize"_s, showFileSize);
    s.setValue(u"Results/LiveRefresh"_s, liveRefresh);
    s.setValue(u"Results/TypeCounts"_s, typeCounts);
    s.setValue(u"Results/TypeKeywordSpace"_s, typeKeywordSpace);
    s.setValue(u"Results/FolderKeyword"_s, folderKeyword);
    s.setValue(u"Results/FolderChipAt"_s, folderChipAt);
    s.setValue(u"Results/DoubleClickToOpen"_s, doubleClickToOpen);
    s.setValue(u"Results/ClickPreviews"_s, clickPreviews);
    s.setValue(u"Results/DefaultSystemMenu"_s, defaultSystemMenu);
    s.setValue(u"Results/TabEntersFavoriteFolder"_s, tabEntersFavoriteFolder);
    s.setValue(u"Results/Thumbnails"_s, thumbnails);
    s.remove(u"Results/DeleteButton"_s); // Results/RowActions says it since
    if (rowActions == rowactions::defaults())
        s.remove(kRowActionsKey);
    else // none at all is a choice too, and an empty list is not kept as one
        s.setValue(kRowActionsKey, rowActions.isEmpty() ? QVariant(u"none"_s) : QVariant(rowActions));
    s.setValue(u"Results/SearchApps"_s, searchApps);
    s.setValue(u"Results/SearchWindows"_s, searchWindows);
    s.setValue(u"Results/SearchSystem"_s, searchSystem);
    s.setValue(u"Results/MatchChineseVariants"_s, matchChineseVariants);
    s.setValue(u"Results/RegexMode"_s, regexMode);
    s.setValue(u"Results/FuzzyMode"_s, fuzzyMode);
    s.setValue(u"Results/Sort"_s, sort);
    s.setValue(u"Results/StartList"_s, startList);
    s.setValue(u"Results/RecentItems"_s, recentItems);
    s.setValue(u"Results/MergeFileScope"_s, mergeFileScope);
    s.setValue(u"Results/AppsTab"_s, appsTab);
    s.setValue(u"Launcher/QueryHistoryKeys"_s, queryHistoryKeys);
    s.setValue(u"Launcher/QueryHistoryHover"_s, queryHistoryHover);
    s.setValue(u"Launcher/SearchLogo"_s, searchLogo);
    s.setValue(u"Launcher/LogoRightClick"_s, logoRightClick);
    s.setValue(u"Results/FavoritesOnStart"_s, favoritesOnStart);
    s.setValue(u"Results/FavoriteStyle"_s, favoriteStyle);
    s.setValue(u"Results/FavoriteTiles"_s, favoriteTiles());
    s.setValue(u"Results/FavoriteTileLines"_s, favoriteTileLines);
    s.setValue(u"Launcher/ClearAfterMinutes"_s, clearAfterMinutes);
    s.setValue(u"Launcher/ClearOnOpen"_s, clearAfterMinutes == 0);
    s.setValue(u"Launcher/OpenMode"_s, openMode);
    s.setValue(u"Launcher/AutoPanelForContent"_s, autoPanelForContent);
    s.setValue(u"Launcher/ReopenWhereLeft"_s, reopenWhereLeft);
    s.setValue(u"Launcher/PinnedOnTop"_s, pinnedOnTop);
    s.setValue(u"Launcher/KeepPinned"_s, keepPinned);
    s.setValue(u"Launcher/PinnedCloses"_s, pinnedCloses);
    s.setValue(u"Launcher/EnglishOnOpen"_s, englishOnOpen);
    s.setValue(u"Launcher/ClipboardFill"_s, clipboardFillSeconds);
    s.setValue(u"Results/NumberKeys"_s, numberKeys);
    s.setValue(u"Results/NumberHints"_s, numberHints);
    s.setValue(u"Results/LetterJump"_s, letterJump);
    s.setValue(u"Results/LetterJumpLauncherOnOpen"_s, letterJumpLauncherOnOpen);
    s.setValue(u"Results/LetterJumpDialogBarOnOpen"_s, letterJumpDialogBarOnOpen);
    s.setValue(u"Results/LetterJumpClipboardOnOpen"_s, letterJumpClipboardOnOpen);
    s.setValue(u"Results/LetterJumpOnOpenDelayMs"_s, letterJumpOnOpenDelayMs);
    s.setValue(u"Results/LetterJumpKey"_s, letterJumpKey);
    s.setValue(u"Results/LetterJumpKeys"_s, letterJumpKeys);
    s.setValue(u"Results/ShortcutHelp"_s, shortcutHelp);
    s.setValue(u"Results/FooterHints"_s, footerHints);
    s.setValue(u"Results/PureSearch"_s, pureSearch);
    s.setValue(u"Panel/ListAll"_s, panelListsAll);
    s.setValue(u"Appearance/ScopeButton"_s, scopeButton);
    s.setValue(u"Appearance/OpenAnimation"_s, openAnimation);
    s.setValue(u"Appearance/SearchShadow"_s, searchShadow);
    s.setValue(u"Appearance/RememberWindowSize"_s, rememberWindowSize);
    s.setValue(u"Appearance/SettingsEdgeScroll"_s, settingsEdgeScroll);
    s.setValue(u"Appearance/DonateOnGleaningPage"_s, donateOnGleaningPage);
    s.setValue(u"Gleaning/SeenWorks"_s, gleaningSeenWorks);
    s.setValue(u"Appearance/HoverTips"_s, hoverTips);
    s.setValue(u"Appearance/HoverTipsInterface"_s, hoverTipsInterface);
    s.setValue(u"Appearance/HoverTipsActions"_s, hoverTipsActions);
    s.setValue(u"Appearance/HoverTipsPaths"_s, hoverTipsPaths);
    s.setValue(u"Results/PreviewWith"_s, previewWith);
    s.setValue(u"Results/PreviewHotkey"_s, previewHotkey);
    s.setValue(u"Results/OpenHotkey"_s, openHotkey);
    s.setValue(u"Results/RevealHotkey"_s, revealHotkey);
    s.setValue(u"Results/TerminalHotkey"_s, terminalHotkey);
    s.remove(u"ResultPrograms"_s);
    s.beginWriteArray(u"ResultPrograms"_s);
    for (int i = 0; i < resultPrograms.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(u"Path"_s, resultPrograms[i].path);
        s.setValue(u"Hotkey"_s, resultPrograms[i].hotkey);
    }
    s.endArray();
    s.setValue(u"Results/Terminal"_s, terminal);
    s.setValue(u"Results/TerminalCommand"_s, terminalCommand);
    s.setValue(u"Results/PreviewFollowsPointer"_s, previewFollowsPointer);
    s.setValue(u"Results/PreviewRestore"_s, previewRestore);
    s.setValue(u"Appearance/Theme"_s, theme);
    s.setValue(u"Appearance/Language"_s, language);
    s.setValue(u"Appearance/Transparency"_s, transparency);
    s.setValue(u"Appearance/GlassTransparency"_s, glassTransparency);
    s.setValue(u"Appearance/GlassClarity"_s, glassClarity);
    s.setValue(u"Appearance/TaskbarIcon"_s, taskbarIcon);
    s.remove(u"Appearance/SearchLogo"_s); // retired exterior decoration; inline logos are always present
    s.setValue(u"Appearance/UiSize"_s, uiSize);
    s.setValue(u"Appearance/MaxRows"_s, maxRows);
    s.setValue(u"Appearance/UiFont"_s, uiFont);
    s.setValue(u"Appearance/Corners"_s, corners);
    s.setValue(u"Appearance/UiStyle"_s, uiStyle);
    s.setValue(u"Appearance/SeasonalTheme"_s, seasonalTheme);
    s.setValue(u"Appearance/SeasonalFullTheme"_s, seasonalFullTheme);
    s.setValue(u"Appearance/SeasonalPrompted"_s, seasonalPrompted);
    s.setValue(u"Update/Automatic"_s, autoUpdate);
    s.setValue(u"Update/Notify"_s, updateNotify);
    s.setValue(u"Update/Plugins"_s, pluginAutoUpdate);
    s.setValue(u"Update/UsageReport"_s, usageReport);
    s.setValue(u"Backup/Folder"_s, backupFolder);
    s.setValue(u"Backup/Keep"_s, backupKeep);
    s.setValue(u"Sync/Enabled"_s, settingsSync);
    s.setValue(u"Sync/Favorites"_s, settingsSyncFavorites);
    s.setValue(u"Results/HomeApps"_s, homeApps);
    for (const auto& [key, list] : {std::pair {u"Apps/PortableFolders"_s, &portableFolders}, std::pair {u"Apps/Hidden"_s, &hiddenApps},
             std::pair {u"Results/HomeAppsHidden"_s, &homeAppsHidden}}) {
        if (list->isEmpty())
            s.remove(key); // nothing in the file for those who never used it
        else
            s.setValue(key, *list);
    }
    writeAppNames(s, appNames);
    s.setValue(u"Index/ExcludedPaths"_s, excludedPaths);
    s.setValue(u"Index/ExcludedNames"_s, excludedNames);
    s.setValue(u"Index/ExcludedTypes"_s, excludedTypes);
    s.setValue(u"Index/ExcludedFileNames"_s, excludedFileNames);
    s.setValue(u"Index/IncludeRemovableDrives"_s, includeRemovableDrives);
    s.setValue(u"Index/SearchOwnData"_s, searchOwnData);
    if (selectedDrives)
        s.setValue(u"Index/Drives"_s, *selectedDrives);
    else
        s.remove(u"Index/Drives"_s);
    s.setValue(u"Index/RescanOnStartup"_s, rescanOnStartup);
    s.setValue(u"Index/Access"_s, indexAccess);
    s.setValue(u"Index/Scope"_s, indexScope);
    // Not while it is the known folders, never taken (see load).
    if (indexFoldersChosen || indexFolders != defaultIndexFolders())
        s.setValue(u"Index/Folders"_s, indexFolders);
    else
        s.remove(u"Index/Folders"_s);
    s.setValue(u"Index/FolderVerifyHours"_s, folderVerifyHours);
    s.setValue(u"Index/FollowIndexedLinks"_s, followIndexedLinks);
    s.setValue(u"Index/FolderHintDismissed"_s, folderHintDismissed);
    s.setValue(u"Index/Folder"_s, indexFolder);
    s.setValue(u"Content/Enabled"_s, contentSearch);
    s.setValue(u"Content/Extensions"_s, contentExtensions);
    for (std::size_t k = 0; k < ContentSizeLimits::kKinds; ++k)
        s.setValue(kContentSizeKeys[k], contentMaxSizeMB[k]);
    s.setValue(u"Content/Index"_s, contentIndex);
    s.setValue(u"Content/IndexPaused"_s, contentIndexPaused);
    s.setValue(u"Content/IndexWhenIdle"_s, contentIndexWhenIdle);
    s.setValue(u"Content/IncludeSystemFolders"_s, contentInLowPriority);
    s.setValue(u"Content/Folders"_s, contentFolders);
    s.setValue(u"Content/Documents"_s, contentDocuments);
    s.setValue(u"Clipboard/Enabled"_s, clipboard);
    s.setValue(u"Clipboard/WinV"_s, clipboardWinV);
    s.setValue(u"Clipboard/Hotkey"_s, clipboardHotkey);
    s.setValue(u"Clipboard/DoubleTap"_s, clipboardDoubleTap);
    s.setValue(u"Clipboard/PastePlainHotkey"_s, pastePlainHotkey);
    s.setValue(u"Clipboard/MaxItems"_s, clipboardMaxItems);
    s.setValue(u"Clipboard/MaxDays"_s, clipboardMaxDays);
    s.setValue(u"Clipboard/MissingFiles"_s, clipboardMissingFiles);
    s.setValue(u"Clipboard/Images"_s, clipboardImages);
    s.setValue(u"Clipboard/PrivateWindows"_s, clipboardPrivateWindows);
    s.setValue(u"Clipboard/CopySound"_s, clipboardCopySound);
    s.setValue(u"Clipboard/Screenshots"_s, clipboardScreenshots);
    s.setValue(u"Clipboard/ClickAction"_s, clipboardClickAction);
    s.remove(u"Clipboard/ClickToPaste"_s); // said by ClickAction now
    s.setValue(u"Clipboard/PlainByDefault"_s, clipboardPlainByDefault);
    s.setValue(u"Clipboard/TypeTextPaste"_s, clipboardTypeTextPaste);
    s.setValue(u"Clipboard/UiSize"_s, clipboardUiSize);
    s.setValue(u"Clipboard/PictureSize"_s, clipboardPictureSize);
    s.remove(u"Clipboard/LargePictures"_s); // said by PictureSize now
    s.setValue(u"Clipboard/KeepPlace"_s, clipboardKeepPlace);
    s.setValue(u"Clipboard/KeepPinned"_s, clipboardKeepPinned);
    s.setValue(u"Clipboard/KeepDuplicates"_s, clipboardDuplicates);
    s.setValue(u"Clipboard/OpenAt"_s, clipboardOpenAt);
    s.remove(u"Clipboard/AtPointer"_s); // said by OpenAt now
    s.setValue(u"Clipboard/PreviewRestore"_s, clipboardPreviewRestore);
    s.setValue(u"Clipboard/LinkTitles"_s, clipboardLinkTitles);
    s.setValue(u"Clipboard/MaskSecrets"_s, clipboardMaskSecrets);
    s.setValue(u"Clipboard/OpenTab"_s, clipboardOpenTab);
    s.setValue(u"Clipboard/PauseInFullScreen"_s, clipboardPauseInFullScreen);
    s.setValue(u"Clipboard/FlipAbove"_s, clipboardFlipAbove);
    s.setValue(u"Clipboard/HoldToStep"_s, clipboardHoldToStep);
    s.setValue(u"Clipboard/PasteElevated"_s, clipboardPasteElevated);
    s.setValue(u"Clipboard/SearchBoxSide"_s, clipboardSearchBoxSide);
    s.setValue(u"Clipboard/SearchBox"_s, clipboardSearchBox);
    s.setValue(u"Clipboard/Simple"_s, clipboardSimple);
    s.setValue(u"Clipboard/HoverPreview"_s, clipboardHoverPreview);
    s.setValue(u"Clipboard/RowButtons"_s, clipboardRowButtons);
    s.setValue(u"Clipboard/ExcludedApps"_s, clipboardExcludedApps);
    s.setValue(u"Clipboard/ShiftInsertApps"_s, clipboardShiftInsertApps);
    s.setValue(u"Clipboard/NumberKeys"_s, clipboardNumberKeys);
    s.setValue(u"Clipboard/QuickPaste"_s, clipboardQuickPaste);
    for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
        const QString name = u"Clipboard/Keys/"_s + QLatin1StringView(a.id);
        if (clipboardKeys.key(a.action) == a.key)
            s.remove(name);
        else
            s.setValue(name, clipboardKeys.portable(a.action));
    }
    s.setValue(u"Taskbar/WinS"_s, taskbarWinS);
    s.setValue(u"Taskbar/WinShiftS"_s, winShiftS);
    s.setValue(u"Taskbar/StartMenuTyping"_s, taskbarStartTyping);
    s.setValue(u"Taskbar/SearchBox"_s, taskbarSearchBox);
    s.setValue(u"Taskbar/SearchBoxStyle"_s, taskbarSearchBoxStyle);
    s.setValue(u"Taskbar/SearchBoxSide"_s, taskbarSearchBoxSide);
    s.setValue(u"Taskbar/TrayLeftAction"_s, trayLeftAction);
    s.setValue(u"Taskbar/TrayMiddleAction"_s, trayMiddleAction);
    if (capturePrintScreenBefore.isEmpty())
        s.remove(u"Capture/PrintScreenBefore"_s);
    else
        s.setValue(u"Capture/PrintScreenBefore"_s, capturePrintScreenBefore);
    s.setValue(u"Capture/Keyword"_s, captureKeyword);
    s.setValue(u"PasteFile/Enabled"_s, pasteFileEnabled);
    s.setValue(u"PasteFile/CtrlV"_s, pasteFileCtrlV);
    s.setValue(u"PasteFile/Menu"_s, pasteFileMenu);
    writeFileTypes(s, fileTypes);
    writeQuickFilters(s, quickFilters);
    writeShares(s, shares);
    s.setValue(u"Network/VerifyHours"_s, networkVerifyHours);
    s.setValue(u"Network/VerifyHoursUnwatched"_s, networkVerifyHoursUnwatched);
    s.setValue(u"Network/Threads"_s, networkThreads);
    s.setValue(u"Network/ExcludedNames"_s, networkExcludedNames);
    s.setValue(u"Network/ExcludedFiles"_s, networkExcludedFiles);
    s.setValue(u"Network/ScanScheduled"_s, networkScanScheduled);
    s.setValue(u"Network/ScanFrom"_s, networkScanFrom);
    s.setValue(u"Network/ScanUntil"_s, networkScanUntil);
    s.setValue(u"Mcp/Enabled"_s, mcp);
    s.setValue(u"Mcp/AllowOpen"_s, mcpAllowOpen);
    s.setValue(u"Mcp/Clipboard"_s, mcpClipboard);
    s.setValue(u"Mcp/Screenshot"_s, mcpScreenshot);
    s.setValue(u"Mcp/ExcludedPaths"_s, mcpExcludedPaths);
    s.setValue(u"Mcp/Plugins"_s, mcpPlugins);
    s.setValue(u"Mcp/PluginActions"_s, mcpPluginActions);
    s.setValue(u"Mcp/Settings"_s, mcpSettings);
    s.setValue(u"Plugins/DeveloperMode"_s, pluginDeveloperMode);
    s.setValue(u"Plugins/BuiltinsExpanded"_s, pluginBuiltinsExpanded);
    if (pluginGalleryHidden.isEmpty())
        s.remove(u"Plugins/GalleryHidden"_s);
    else
        s.setValue(u"Plugins/GalleryHidden"_s, pluginGalleryHidden);
    s.setValue(u"Plugins/GalleryOrder"_s, pluginGalleryOrder);
    s.setValue(u"Plugins/MaxResident"_s, pluginMaxResident);
    auto pluginConfigs = plugins;
    auto web = std::find_if(pluginConfigs.begin(), pluginConfigs.end(), [](const PluginConfig& c) { return c.id == webplugin::kId; });
    if (web == pluginConfigs.end()) {
        PluginConfig config;
        config.id = webplugin::kId.toString();
        pluginConfigs.append(config);
        web = std::prev(pluginConfigs.end());
    }
    webplugin::store(*web, webShortcuts, webSuggestions, webFallback, webBrowser);
    writePlugins(s, pluginConfigs);
    s.setValue(u"Plugins/WebSearchMigrated"_s, true);
}

ContentSizeLimits Settings::contentSizeLimits() const
{
    ContentSizeLimits limits;
    for (std::size_t k = 0; k < ContentSizeLimits::kKinds; ++k)
        limits.bytes[k] = std::llround(contentMaxSizeMB[k] * (1 << 20));
    return limits;
}

OwnFolders Settings::ownFolders() const
{
    const auto folder = [](const QString& path) {
        std::wstring p = normalizePath(path);
        return p.size() == 2 && p[1] == L':' ? std::wstring() : p;
    };
    OwnFolders own {.data = folder(dataDir()), .index = {}, .plugins = normalizePath(pluginstorage::folder(dataDir()))};
    if (!indexFolder.isEmpty()) {
        if (std::wstring index = folder(indexDir()); !win32::equalsIgnoreCase(index, own.data))
            own.index = std::move(index);
    }
    return own;
}

OwnFolders Settings::unindexedFolders() const
{
    OwnFolders own = ownFolders();
    if (searchOwnData)
        own.data.clear();
    return own;
}

CrawlRules Settings::crawlRules() const
{
    CrawlRules rules;
    for (const QString& p : excludedPaths) {
        if (p.trimmed().isEmpty())
            continue;
        if (ExcludedPath excluded = excludedPath(p); !everythingCompat || excluded.wholeDrive)
            rules.excludedPaths.push_back(std::move(excluded.path));
    }
    // Our own files churn constantly (OwnFolders). But not the plugins
    // installed there (GitHub #406): found by name, as anything of the
    // user's, ranked with the program folders. Each one's .data folder too:
    // a plugin's own files, written now and then. With searchOwnData the data
    // folder is found by name as well, ranked the same.
    const OwnFolders own = ownFolders();
    for (const std::wstring& path : {unindexedFolders().data, own.index}) {
        if (!path.empty())
            rules.excludedPaths.push_back(path);
    }
    if (searchOwnData && !own.data.empty())
        rules.lowPriorityPaths.push_back(own.data);
    if (!own.plugins.empty()) {
        rules.keptPaths.push_back(own.plugins);
        rules.lowPriorityPaths.push_back(own.plugins);
    }
    for (const QString& n : excludedNames) {
        if (!n.trimmed().isEmpty() && !everythingCompat)
            rules.excludedNames.push_back(normalizeName(n));
    }
    for (const QString& p : kLowPriorityPaths) {
        const std::wstring path = normalizePath(p);
        if (path.find(L'%') == std::wstring::npos) // skip variables that do not exist here
            rules.lowPriorityPaths.push_back(path);
    }
    for (const QString& n : kLowPriorityNames)
        rules.lowPriorityNames.push_back(normalizeName(n));
    return rules;
}

CrawlRules Settings::hiddenRules() const
{
    CrawlRules rules;
    if (!everythingCompat)
        return rules;
    for (const QString& p : excludedPaths) {
        if (p.trimmed().isEmpty())
            continue;
        if (ExcludedPath excluded = excludedPath(p); !excluded.wholeDrive)
            rules.excludedPaths.push_back(std::move(excluded.path));
    }
    for (const QString& n : excludedNames) {
        if (!n.trimmed().isEmpty())
            rules.excludedNames.push_back(normalizeName(n));
    }
    return rules;
}

std::wstring Settings::indexFolderPath(const QString& folder)
{
    const QString cleaned = cleanFolderPath(folder);
    if (cleaned.isEmpty() || isNetworkPath(cleaned))
        return {}; // a share's place is 网络共享 (ShareIndexer), and its folders are not looked up here
    std::wstring path = win32::expandEnvironment(cleaned.toStdWString());
    if (path.size() < 2 || path[1] != L':' || !std::iswalpha(path[0]) || (path.size() > 2 && path[2] != L'\\'))
        return {}; // no full path
    path = path.find_first_not_of(L'\\', 2) == std::wstring::npos ? path.substr(0, 2) : normalizePath(cleaned); // "D:\" -> "D:"
    path[0] = static_cast<wchar_t>(std::towupper(path[0]));
    return path;
}

QString Settings::cleanFolderPath(const QString& text)
{
    QString t = text.trimmed();
    if (t.size() >= 2 && t.front() == u'"' && t.back() == u'"')
        t = t.mid(1, t.size() - 2).trimmed();
    if (t.startsWith(u"file:"_s, Qt::CaseInsensitive))
        t = QUrl(t).toLocalFile();
    t = QDir::toNativeSeparators(t);
    while (t.size() > 3 && t.endsWith(u'\\'))
        t.chop(1);
    if (t.size() == 2 && t[1] == u':')
        t += u'\\';
    return t;
}

bool Settings::hasEnvVar(QStringView text)
{
    qsizetype from = 0;
    while (from < text.size()) {
        const qsizetype open = text.indexOf(u'%', from);
        if (open < 0)
            return false;
        const qsizetype close = text.indexOf(u'%', open + 1);
        if (close < 0)
            return false;
        if (close > open + 1)
            return true;
        from = close + 1;
    }
    return false;
}

QString Settings::resolvedEnvPath(const QString& text)
{
    const QString raw = cleanFolderPath(text);
    if (!hasEnvVar(raw))
        return {};
    const QString expanded
        = cleanFolderPath(QString::fromStdWString(win32::expandEnvironment(raw.toStdWString())));
    if (expanded.isEmpty() || hasEnvVar(expanded) || expanded.compare(raw, Qt::CaseInsensitive) == 0)
        return {};
    return expanded;
}

std::wstring Settings::excludedCompareKey(const QString& path)
{
    return excludedPath(cleanFolderPath(path)).path;
}

bool Settings::excludesShare(const QString& share) const
{
    // By the folders alone: a name rule is for the folders inside a share,
    // not for the place the user added by its path.
    CrawlRules paths;
    for (const QString& p : excludedPaths) {
        if (!p.trimmed().isEmpty())
            paths.excludedPaths.push_back(excludedPath(p).path);
    }
    return !paths.excludedPaths.empty() && Crawler(paths).isExcludedPath(share.toStdWString());
}

std::vector<std::wstring> Settings::indexFolderPaths() const
{
    std::vector<std::wstring> paths;
    for (const QString& folder : indexFolders) {
        if (std::wstring path = indexFolderPath(folder); !path.empty())
            paths.push_back(std::move(path));
    }
    return paths;
}

bool Settings::chooseDefaultIndexFolders()
{
    // Never set, the list is the known folders as load() found them, or as
    // changed since by an edit that knows nothing of the flag: taken as it
    // is. Empty (the known folders all on a server, say): not yet, the next
    // start looks for them again.
    if (indexFoldersChosen || indexFolders.isEmpty())
        return false;
    indexFoldersChosen = true;
    return true;
}

bool Settings::foldersInEffect(bool walked, bool elevated, bool serviceWanted, ntfs::ServiceState service) const
{
    // Read whole by the service or as administrator: the chosen folders
    // come in there with step 6 of GitHub #52, not yet.
    if (!walked || indexScope == u"drives")
        return false;
    // The index service installed and not switched off is on its way (not
    // started yet at login, being updated, stopped for a moment): the disks
    // stay whole meanwhile, or every login before it would cost them their
    // entries, all read again once it is there (GitHub #52 review).
    const bool longAbsent = service == ntfs::ServiceState::NotInstalled || service == ntfs::ServiceState::Disabled;
    if (serviceWanted && !longAbsent)
        return false;
    if (indexScope == u"folders")
        return true;
    // auto: walked for good, not just while the service is away for a moment.
    return indexAccess == u"walk" || (!elevated && serviceWanted && longAbsent);
}

ShareScan Settings::effectiveShareScan(const NetworkShare& share) const noexcept
{
    if (share.customScanSchedule)
        return share.scan;
    return {networkScanScheduled, networkScanFrom, networkScanUntil, share.scan.maxDepth};
}

ShareIndexer::Options Settings::shareOptions() const
{
    ShareIndexer::Options o;
    o.rules = crawlRules();
    // A share in a folder left out of the search (the drive mapped to it
    // excluded whole, say) is not read at all: what is excluded wins over what
    // is added, on a server as on this PC's disks (the settings say so on its card).
    const Crawler excluded(CrawlRules {o.rules.excludedPaths, {}, {}, {}, {}});
    for (const NetworkShare& n : shares) {
        if (std::wstring path = n.path.toStdWString(); !excluded.isExcludedPath(path))
            o.shares.push_back({std::move(path), n.name.toStdWString(), n.content, effectiveShareScan(n)});
    }
    for (const QString& n : networkExcludedNames) {
        if (!n.trimmed().isEmpty())
            o.rules.excludedNames.push_back(normalizeName(n));
    }
    for (const QString& n : networkExcludedFiles) {
        if (!n.trimmed().isEmpty())
            o.excludedFiles.push_back(n.trimmed().toStdWString());
    }
    o.verifyEvery = std::chrono::hours(networkVerifyHours);
    o.verifyEveryUnwatched = std::chrono::hours(networkVerifyHoursUnwatched);
    o.threads = networkThreads;
    return o;
}

} // namespace ws
