#include "PathText.h"

#include "Query.h"
#include "ShellDisplayName.h"
#include "Unc.h"
#include "Win32Util.h"
#include "Wtf8.h"

#include <QCollator>
#include <QDir>
#include <QDirListing>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::pathtext {

QString pathKey(QStringView path)
{
    if (path.startsWith(u"\\\\")) {
        const std::wstring wide = path.toString().toStdWString();
        const auto distro = unc::wslDistribution(wide);
        if (!distro.empty()) {
            const auto offset = static_cast<std::size_t>(distro.data() - wide.data()) + distro.size();
            return u"\\\\wsl.localhost\\"_s + QString::fromStdWString(std::wstring(distro)).toCaseFolded()
                + QString::fromStdWString(wide.substr(offset));
        }
    }
    return path.toString().toCaseFolded();
}

bool samePath(QStringView a, QStringView b)
{
    if (a.startsWith(u"\\\\") || b.startsWith(u"\\\\"))
        return a == b || pathKey(a) == pathKey(b);
    // Each recent item is looked for among all the rows (ws's 110 000): told
    // apart by their lengths first (a case-insensitive comparison goes unit
    // by unit: it never finds two lengths equal), then from the end, where
    // paths mostly differ: from the start, it goes through all they have in
    // common (C:\Users\...). A surrogate is left to the comparison, which
    // reads them in pairs.
    if (a.size() != b.size())
        return false;
    for (qsizetype i = a.size() - 1; i >= 0; --i) {
        const QChar x = a[i];
        const QChar y = b[i];
        if (x == y)
            continue;
        if (x.isSurrogate() || y.isSurrogate())
            break;
        if (x.toCaseFolded() != y.toCaseFolded())
            return false;
    }
    return a.compare(b, Qt::CaseInsensitive) == 0;
}

namespace {

bool isDriveLetter(QChar c)
{
    return (c >= u'A' && c <= u'Z') || (c >= u'a' && c <= u'z');
}

bool isNameChar(QChar c)
{
    return c.unicode() >= 32 && !u"<>\"|?*:/\\"_s.contains(c);
}

// Backslashes only, one between names (a path copied from source code has
// them doubled), none at the end but after a drive. Empty for what is no
// absolute path or has characters a path cannot have.
QString normalized(QString path)
{
    path.replace(u'/', u'\\');
    if (path.size() == 2 && isDriveLetter(path[0]) && path[1] == u':')
        path += u'\\';
    const bool share = path.startsWith(u"\\\\"_s);
    if (!share && !(path.size() >= 3 && isDriveLetter(path[0]) && path[1] == u':' && path[2] == u'\\'))
        return {};
    if (path.size() > 32767)
        return {};
    QString out;
    out.reserve(path.size());
    for (qsizetype i = 0; i < path.size(); ++i) {
        const QChar c = path[i];
        if (c.unicode() < 32 || u"<>\"|?*"_s.contains(c) || (c == u':' && i != 1))
            return {};
        if (c == u'\\' && i >= 2 && out.endsWith(u'\\'))
            continue;
        out += c;
    }
    if (share) { // "\\server\share" at least
        const qsizetype slash = out.indexOf(u'\\', 2);
        if (slash <= 2 || slash + 1 >= out.size())
            return {};
    }
    while (out.endsWith(u'\\') && !(out.size() == 3 && out[1] == u':'))
        out.chop(1);
    if (!unc::wslDistribution(out.toStdWString()).empty())
        return QString::fromStdWString(unc::normalize(out.toStdWString()));
    return out;
}

// "%USERPROFILE%\Downloads" with its variables' values; an unknown name stays.
QString expandVariables(QString line)
{
    if (!line.contains(u'%'))
        return line;
    static const QRegularExpression variable(u"%([^%\\\\/]+)%"_s);
    QString expanded;
    qsizetype from = 0;
    for (const QRegularExpressionMatch& m : variable.globalMatch(line)) {
        // Wide: a variable named in Chinese is not in the ANSI code page. An unknown name stays as it was.
        const QString value = QString::fromStdWString(win32::expandEnvironment(m.captured().toStdWString()));
        expanded += line.mid(from, m.capturedStart() - from);
        expanded += value.isEmpty() ? m.captured() : value;
        from = m.capturedEnd();
    }
    return expanded + line.mid(from);
}

// The first line, out of its quotes, a file: URL as its path, %VARIABLES%
// expanded; separators as they were. Empty for a URL of no local file.
QString unwrapped(const QString& text)
{
    QString line;
    for (const QStringView part : QStringView(text).tokenize(u'\n')) {
        line = part.trimmed().toString();
        if (!line.isEmpty())
            break;
    }
    if (line.size() >= 2 && line.startsWith(u'"') && line.endsWith(u'"'))
        line = line.mid(1, line.size() - 2).trimmed();
    if (line.startsWith(u"file:"_s, Qt::CaseInsensitive)) {
        const QUrl url(line);
        if (!url.isLocalFile())
            return {};
        line = url.toLocalFile();
    }
    return expandVariables(line);
}

} // namespace

QString pathFromText(const QString& text)
{
    return normalized(unwrapped(text));
}

TypedPath splitTyped(const QString& text)
{
    QString line = unwrapped(text);
    line.replace(u'/', u'\\');
    if (line.size() == 2 && isDriveLetter(line[0]) && line[1] == u':')
        line += u'\\';
    const qsizetype slash = line.lastIndexOf(u'\\');
    if (slash < 0)
        return {};
    TypedPath typed {normalized(line.left(slash + 1)), line.mid(slash + 1)};
    if (typed.folder.isEmpty() || !std::ranges::all_of(typed.name, isNameChar))
        return {};
    return typed;
}

bool inChosenFolders(const QStringList& chosen, const QString& path)
{
    QStringView p = QStringView(path);
    while (p.size() > 2 && p.endsWith(u'\\'))
        p.chop(1);
    return std::ranges::any_of(chosen, [&](const QString& folder) {
        QStringView f = QStringView(folder);
        while (f.size() > 2 && f.endsWith(u'\\'))
            f.chop(1);
        return !f.isEmpty() && p.startsWith(f, Qt::CaseInsensitive)
            && (p.size() == f.size() || p[f.size()] == u'\\');
    });
}

TypedPath typedOutside(const QString& text, const QStringList& chosen)
{
    TypedPath typed = splitTyped(text);
    if (typed.folder.size() < 2 || !isDriveLetter(typed.folder[0]) || typed.folder[1] != u':'
        || inChosenFolders(chosen, typed.folder))
        return {};
    return typed;
}

ScopeNote scopeNote(bool foldersOnly, bool outside, bool dismissed, int rows, int fewRows, qsizetype typed) noexcept
{
    if (!foldersOnly)
        return ScopeNote::None;
    if (outside)
        return ScopeNote::Outside;
    return !dismissed && rows < fewRows && typed >= 2 ? ScopeNote::Chosen : ScopeNote::None;
}

RelativePath splitRelative(const QString& text)
{
    const QString line = text.trimmed();
    const auto separator = [](QChar c) { return c == u'\\' || c == u'/'; };
    if (line.contains(u'\n') || line.startsWith(u'!') || !std::ranges::any_of(line, separator)
        || (line.size() >= 2 && line[1] == u':') || line.startsWith(u"\\\\"_s) || line.startsWith(u"//"_s))
        return {};
    RelativePath path;
    path.folder = separator(line.back());
    for (const QStringView name : QStringView(line).tokenize(u'/')) {
        for (const QStringView part : name.tokenize(u'\\')) {
            if (part.isEmpty())
                continue;
            if (part == u"." || part == u".." || part.front().isSpace() || part.back().isSpace()
                || !std::ranges::all_of(part, isNameChar))
                return {};
            path.names.append(part.toString());
        }
    }
    if (path.names.isEmpty())
        return {};
    return path;
}

SearchResults listTyped(const TypedPath& typed, bool foldersOnly, int max)
{
    if (typed.folder.isEmpty() || max <= 0)
        return {};
    const QString prefix = typed.folder.endsWith(u'\\') ? typed.folder : typed.folder + u'\\';
    const NameMatcher matcher(parseQuery(typed.name));
    const bool all = typed.name.trimmed().isEmpty();
    struct Found {
        SearchResult row;
        int score;
    };
    std::vector<Found> found;
    shellname::Resolver displayNames;
    const bool resolveLocalDisplayNames = !typed.folder.startsWith(u"\\\\");
    using Flag = QDirListing::IteratorFlag;
    for (const QDirListing::DirEntry& entry : QDirListing(typed.folder, foldersOnly ? Flag::DirsOnly : Flag::ExcludeOther)) {
        SearchResult row;
        const QString diskName = entry.fileName();
        row.path = prefix + diskName;
        row.isDir = entry.isDir();
        const shellname::FolderInfoQ info
            = row.isDir && resolveLocalDisplayNames ? displayNames.resolveFolderInfoQ(row.path, diskName) : shellname::FolderInfoQ {};
        const QString& displayName = info.displayName;
        row.name = displayName.isEmpty() ? diskName : displayName;
        row.icon = info.iconSpec;
        row.modified = static_cast<std::uint32_t>(std::max<qint64>(0, entry.lastModified(QTimeZone::UTC).toSecsSinceEpoch()));
        if (!row.isDir)
            row.size = entry.size(); // for the sorts by size (#44)
        NameMatcher::MatchResult match = all ? NameMatcher::MatchResult {0}
                                             : matcher.matchNameDetailed(wtf8::fromUtf16(wtf8::view(diskName)));
        if (!all && !displayName.isEmpty()) {
            const auto displayMatch = matcher.matchNameDetailed(wtf8::fromUtf16(wtf8::view(displayName)));
            if (displayMatch.matched()
                && (!match.matched() || (match.fuzzy && !displayMatch.fuzzy)
                    || (match.fuzzy == displayMatch.fuzzy && displayMatch.score > match.score)))
                match = displayMatch;
        }
        if (match.matched()) {
            row.exact = !row.isDir && match.exactSuffix;
            found.push_back({std::move(row), match.score});
        }
    }
    QCollator collator; // Explorer's order: "2" before "10", case aside
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    const auto before = [&](const Found& a, const Found& b) {
        if (a.row.exact != b.row.exact)
            return a.row.exact;
        if (a.row.isDir != b.row.isDir)
            return a.row.isDir;
        if (a.score != b.score)
            return a.score > b.score;
        return collator.compare(a.row.name, b.row.name) < 0;
    };
    const QFileInfo folderInfo(typed.folder);
    const bool self = all && folderInfo.isDir();
    const auto keep = std::min<std::size_t>(found.size(), static_cast<std::size_t>(max - (self ? 1 : 0)));
    std::ranges::partial_sort(found, found.begin() + static_cast<std::ptrdiff_t>(keep), before);

    SearchResults rows;
    rows.reserve(static_cast<qsizetype>(keep) + 1);
    if (self) {
        SearchResult row;
        row.path = typed.folder;
        const qsizetype slash = typed.folder.lastIndexOf(u'\\');
        const QString diskName = slash < 0 || slash == typed.folder.size() - 1 ? typed.folder : typed.folder.mid(slash + 1);
        const shellname::FolderInfoQ info
            = resolveLocalDisplayNames ? displayNames.resolveFolderInfoQ(typed.folder, diskName) : shellname::FolderInfoQ {};
        row.name = info.displayName.isEmpty() ? diskName : info.displayName;
        row.icon = info.iconSpec;
        row.isDir = true;
        row.modified = static_cast<std::uint32_t>(std::max<qint64>(0, folderInfo.lastModified(QTimeZone::UTC).toSecsSinceEpoch()));
        rows.append(std::move(row));
    }
    for (std::size_t i = 0; i < keep; ++i)
        rows.append(std::move(found[i].row));
    return rows;
}

QStringList filterExtensions(const QString& fileType)
{
    // "*" alone: every file, as "*.*" is.
    static const QRegularExpression everything(u"(?:^|[\\s;,(])\\*(?:$|[\\s;,)])"_s);
    if (everything.match(fileType).hasMatch())
        return {};
    static const QRegularExpression pattern(u"\\*\\.([^\\s;,()]+)"_s);
    QStringList extensions;
    for (const QRegularExpressionMatch& m : pattern.globalMatch(fileType)) {
        const QString extension = m.captured(1).toLower();
        if (extension.contains(u'*') || extension.contains(u'?'))
            return {}; // "*.*", "*.htm*": no plain extension to look for
        if (!extensions.contains(extension))
            extensions.append(extension);
    }
    return extensions;
}

QString folderFromAddress(const QString& caption)
{
    // After the label ("Address: ", "地址: "), which is in the language of Windows.
    static const QRegularExpression start(u"(?<![A-Za-z])[A-Za-z]:\\\\|\\\\\\\\"_s);
    const QRegularExpressionMatch m = start.match(caption);
    return m.hasMatch() ? normalized(caption.mid(m.capturedStart()).trimmed()) : QString();
}

QString addressLabel(QStringView caption)
{
    const QStringView trimmed = caption.trimmed();
    if (trimmed.isEmpty())
        return {};
    const qsizetype asciiColon = trimmed.indexOf(u':');
    const qsizetype fullColon = trimmed.indexOf(u'：');
    qsizetype colon = -1;
    if (asciiColon >= 0 && fullColon >= 0)
        colon = std::min(asciiColon, fullColon);
    else
        colon = std::max(asciiColon, fullColon);
    const QStringView tail = colon >= 0 ? trimmed.mid(colon + 1).trimmed() : trimmed;
    return tail.toString();
}

bool sameFolder(const QString& a, const QString& b)
{
    const QString x = normalized(a);
    return !x.isEmpty() && x.compare(normalized(b), Qt::CaseInsensitive) == 0;
}

namespace {

// A drive's root, a share's or a server's, as normalized() writes them.
bool isRootFolder(const QString& folder)
{
    if (folder.startsWith(u"\\\\"))
        return folder.count(u'\\') <= 3; // "\\nas", "\\nas\docs"
    return folder.size() <= 3 && folder.size() >= 2 && isDriveLetter(folder[0]) && folder[1] == u':';
}

// The folder a path is in, "D:\" for one at a drive's root.
QString parentFolder(const QString& path)
{
    const qsizetype slash = path.lastIndexOf(u'\\');
    if (slash <= 0)
        return {};
    return slash == 2 && path[1] == u':' ? path.left(3) : path.left(slash);
}

} // namespace

QString excludeTarget(const QString& path, bool isDir)
{
    QString folder = normalized(path.trimmed().replace(u'/', u'\\'));
    if (folder.isEmpty())
        return {};
    if (!isDir)
        folder = parentFolder(folder);
    return folder.isEmpty() || isRootFolder(folder) ? QString() : folder;
}

QString excludeAbove(const QString& folder)
{
    const QString normal = normalized(folder.trimmed().replace(u'/', u'\\'));
    if (normal.isEmpty() || isRootFolder(normal))
        return {};
    const QString above = parentFolder(normal);
    return above.isEmpty() || isRootFolder(above) ? QString() : above;
}

bool isDirectChild(const QString& folder, const QString& path)
{
    const auto plain = [](QString text) {
        if (text.startsWith(u"\\\\?\\UNC\\"_s, Qt::CaseInsensitive))
            text = u"\\\\"_s + text.mid(8);
        else if (text.startsWith(u"\\\\?\\"_s))
            text = text.mid(4);
        return normalized(text);
    };
    const QString f = plain(folder);
    const QString p = plain(path);
    if (f.isEmpty() || p.isEmpty() || p.size() <= f.size())
        return false;
    // normalized() keeps a trailing backslash only on a drive's root.
    const qsizetype cut = f.endsWith(u'\\') ? f.size() : f.size() + 1;
    if (p.size() <= cut || (cut > f.size() && p[f.size()] != u'\\'))
        return false;
    if (p.indexOf(u'\\', cut) >= 0)
        return false; // deeper
    return pathKey(QStringView(p).left(f.size())) == pathKey(f);
}

QString folderFromTotalCommander(const QString& text)
{
    QString path = text.trimmed();
    const qsizetype slash = path.lastIndexOf(u'\\');
    if (slash >= 0 && (path.indexOf(u'*', slash) >= 0 || path.indexOf(u'?', slash) >= 0))
        path.truncate(slash + 1);
    path = normalized(path);
    if (path.size() >= 2 && path[1] == u':')
        path[0] = path[0].toUpper(); // "c:\Windows", as Total Commander writes it
    return path;
}

QList<OpusTab> opusTabs(const QByteArray& xml)
{
    QList<OpusTab> tabs;
    QXmlStreamReader reader(xml);
    while (reader.readNextStartElement()) {
        if (reader.name() == u"results")
            continue; // into it
        if (reader.name() != u"path") {
            reader.skipCurrentElement();
            continue;
        }
        OpusTab tab;
        const QXmlStreamAttributes attributes = reader.attributes();
        tab.lister = attributes.value(u"lister").toULongLong(nullptr, 16); // "0x6185e"
        tab.tab = attributes.value(u"tab").toULongLong(nullptr, 16);
        tab.state = attributes.value(u"tab_state").toInt();
        tab.active = attributes.value(u"active_lister") == u"1";
        tab.path = normalized(reader.readElementText().trimmed()); // not display_path: "C:\用户" for C:\Users
        if (!tab.path.isEmpty())
            tabs.append(std::move(tab));
    }
    return tabs;
}

bool opusAnswered(const QByteArray& xml)
{
    QXmlStreamReader reader(xml);
    return reader.readNextStartElement() && reader.name() == u"results" && reader.attributes().value(u"result") == u"1";
}

QList<OpusItem> opusSelection(const QByteArray& xml)
{
    QList<OpusItem> items;
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        if (reader.readNext() != QXmlStreamReader::StartElement || reader.name() != u"item")
            continue;
        const QXmlStreamAttributes attributes = reader.attributes();
        OpusItem item {attributes.value(u"path").toString(), attributes.value(u"name").toString()};
        if (!item.path.isEmpty())
            items.append(std::move(item));
    }
    return items;
}

qsizetype pickSelected(const QStringList& selected, const QSet<QString>& before, const QString& shown)
{
    qsizetype added = -1, addedCount = 0, kept = -1;
    for (qsizetype i = 0; i < selected.size(); ++i) {
        if (!before.isEmpty() && !before.contains(selected[i])) {
            added = i;
            ++addedCount;
        }
        if (selected[i] == shown)
            kept = i;
    }
    if (addedCount == 1)
        return added;
    if (kept >= 0)
        return kept;
    return selected.isEmpty() ? -1 : 0;
}

qsizetype opusPick(const QList<OpusItem>& selected, const QSet<QString>& before, const QString& shown)
{
    QStringList paths;
    paths.reserve(selected.size());
    for (const OpusItem& one : selected)
        paths.append(one.path);
    return pickSelected(paths, before, shown);
}

namespace {

QString cleanXYplorerPath(QString path)
{
    path = path.trimmed();
    if (path.startsWith(u"\\\\?\\UNC\\"_s, Qt::CaseInsensitive))
        path = u"\\\\"_s + path.mid(8);
    else if (path.startsWith(u"\\\\?\\"_s))
        path = path.mid(4);
    if (const qsizetype search = path.indexOf(u'?'); search >= 0)
        path.truncate(search); // a quick search in that folder
    path = normalized(path.trimmed());
    if (path.size() >= 2 && path[1] == u':')
        path[0] = path[0].toUpper();
    return path;
}

} // namespace

QList<XYplorerTab> xyplorerTabs(const QString& reply)
{
    QList<XYplorerTab> tabs;
    const QStringList lines = reply.split(u'\n');
    if (lines.size() < 2)
        return tabs;
    const bool dual = lines[0].trimmed() == u"1";
    for (int pane = 1; pane <= 2 && pane < lines.size(); ++pane) {
        if (pane == 2 && !dual)
            break; // the other pane is not shown
        bool first = true;
        for (const QStringView token : QStringView(lines[pane]).tokenize(u'|')) {
            QString path = cleanXYplorerPath(token.toString());
            if (path.isEmpty())
                continue;
            tabs.append({std::move(path), first ? pane : 0});
            first = false;
        }
    }
    return tabs;
}

QString xyplorerFolderFromAddress(const QString& text)
{
    return cleanXYplorerPath(text);
}

QString folderFromXYplorerTitle(const QString& title)
{
    const QString trimmed = title.trimmed();
    if (trimmed.isEmpty())
        return {};
    // Default title: "<path> - XYplorer 28.50 - (Academic)" (lastIndexOf keeps folders containing " - XYplorer").
    if (const qsizetype sep = trimmed.lastIndexOf(u" - xyplorer"_s, -1, Qt::CaseInsensitive); sep > 0) {
        if (QString path = cleanXYplorerPath(trimmed.left(sep)); !path.isEmpty())
            return path;
    }
    // Reversed title ("App Name First"): "XYplorer 28.50 - <path>" or "XYplorer 28.50 - (Academic) - <path>".
    if (trimmed.startsWith(u"xyplorer"_s, Qt::CaseInsensitive)) {
        for (qsizetype at = 0; (at = trimmed.indexOf(u" - "_s, at)) >= 0; at += 3) {
            if (QString path = cleanXYplorerPath(trimmed.mid(at + 3)); !path.isEmpty())
                return path;
        }
    }
    return cleanXYplorerPath(trimmed);
}

QString xyplorerQuoted(const QString& text)
{
    QString quoted = text;
    quoted.replace(u'\'', u"''"_s);
    return u'\'' + quoted + u'\'';
}

namespace {

// Sets $r to the folder on disk of the tab $t.
constexpr QStringView kXYplorerRealPath = u"if (\"<xyver>\" >= '22.40.0244') { $r = pathreal($t); } else { $r = $t; }";

} // namespace

QString xyplorerAskScript(const QString& ours)
{
    // get('#800'): whether both panes are shown (dualpane() is of 27.20.0707).
    // Flag e: no empty token, whose pathreal() would be the item focused.
    return u"::$a = ''; foreach($t, get('tabs_sf', '|', 'a'), '|', 'e') { %1 $a = $a . '|' . $r; }"
           u" $b = ''; foreach($t, get('tabs_sf', '|', 'i'), '|', 'e') { %1 $b = $b . '|' . $r; }"
           u" copydata %2, get('#800') . \"<crlf>\" . $a . \"<crlf>\" . $b, 0;"_s.arg(kXYplorerRealPath, ours);
}

QString xyplorerGoScript(const QString& folder, const QStringList& names, const QString& ours)
{
    QString key = folder.toLower();
    while (key.size() > 2 && key.endsWith(u'\\'))
        key.chop(1); // a tab on a drive is "C:"
    QString script = u"::$p = %1; $k = 0; $n = 0; foreach($t, get('tabs', '|', 'a'), '|', 'e') { $n++; %2"
                     u" if ($k == 0 && recase($r) == $p) { $k = $n; } }"
                     u" if ($k > 0) { if ($k != tab('get')) { seltab $k; } } else { tab('new', %3); }"_s.arg(
        xyplorerQuoted(key), kXYplorerRealPath, xyplorerQuoted(folder));
    if (!names.isEmpty())
        script += u' ' + xyplorerSelectScript(names);
    script += u" focus 'XY';"_s;
    if (!ours.isEmpty())
        script += u" copydata %1, 'ok', 0;"_s.arg(ours);
    return script;
}

QString xyplorerCurrentTabScript(const QString& folder, const QStringList& names, const QString& ours)
{
    QString script = u"::goto %1;"_s.arg(xyplorerQuoted(folder));
    if (!names.isEmpty())
        script += u' ' + xyplorerSelectScript(names);
    script += u" focus 'XY';"_s;
    if (!ours.isEmpty())
        script += u" copydata %1, 'ok', 0;"_s.arg(ours);
    return script;
}

QString xyplorerSelectScript(const QStringList& names)
{
    const QString select = u"selectitems %1, , 1;"_s.arg(xyplorerQuoted(names.join(u'|')));
    return select
        + u" if (get('view') <= 1 && \"<xyver>\" >= '22.10') { $f = get('FocusedPos'); $v = get('RowCountView');"
          u" $w = topindex(); if ($f > 0 && ($f < $w or $f >= $w + $v)) { $w = $f - $v \\ 2;"
          u" if ($w < 1) { $w = 1; } topindex($w); } } elseif (get('CountSelected') > 0) { sel '+0'; "_s
        + select + u" }"_s;
}

namespace {

// A path as Pulse keeps it, "\\?\F:\Work" or "\\?\UNC\nas\photos", as on a
// drive or share; empty for a place of its own ("", "pulse:recycle"). Plain
// paths ("F:\Work", Rustyfiles') stay as they are.
QString withoutLongPrefix(QString path)
{
    if (path.startsWith(u"\\\\?\\UNC\\"_s, Qt::CaseInsensitive))
        path = u"\\\\"_s + path.mid(8);
    else if (path.startsWith(u"\\\\?\\"_s))
        path = path.mid(4);
    return normalized(path);
}

} // namespace

QList<PulseWindow> pulseWindows(const QByteArray& session)
{
    QList<PulseWindow> windows;
    const QJsonObject root = QJsonDocument::fromJson(session).object();
    QJsonArray list = root.value(u"windows").toArray();
    if (list.isEmpty() && root.contains(u"layoutTabs"))
        list.append(root); // version 7 and before: the one window, at the top
    for (const QJsonValue& value : std::as_const(list)) {
        const QJsonObject object = value.toObject();
        PulseWindow window;
        window.left = object.value(u"left").toInt();
        window.top = object.value(u"top").toInt();
        window.right = object.value(u"right").toInt();
        window.bottom = object.value(u"bottom").toInt();
        const QJsonArray tabs = object.value(u"layoutTabs").toArray();
        const int active = object.value(u"activeTab").toInt();
        QList<XYplorerTab> behind; // the other tabs'
        for (int t = 0; t < tabs.size(); ++t) {
            const QJsonObject tab = tabs[t].toObject();
            const QJsonArray panes = tab.value(u"panes").toArray();
            const int focused = tab.value(u"focused").toInt();
            QList<int> order; // the pane with the focus first
            if (focused >= 0 && focused < panes.size())
                order.append(focused);
            for (int p = 0; p < panes.size(); ++p) {
                if (p != focused)
                    order.append(p);
            }
            for (const int p : std::as_const(order)) {
                QString path = withoutLongPrefix(panes[p].toObject().value(u"path").toString());
                if (t == active && p == focused && !path.isEmpty()) {
                    // As Pulse names a tab: the last name, "C:" for a drive.
                    const QStringView name = path.endsWith(u'\\') ? QStringView(path).chopped(1) : QStringView(path);
                    window.frontName = name.mid(name.lastIndexOf(u'\\') + 1).toString();
                }
                if (path.isEmpty())
                    continue;
                if (t != active)
                    behind.append({std::move(path), 0});
                else
                    window.folders.append({std::move(path), p == focused ? 1 : 2});
            }
        }
        window.folders += behind;
        windows.append(std::move(window));
    }
    return windows;
}

bool pulseDoubleCtrl(const QByteArray& preferences)
{
    const QJsonObject root = QJsonDocument::fromJson(preferences).object();
    return root.value(u"global_search_enabled"_s).toBool(false) && root.value(u"search_enabled"_s).toBool(true)
        && root.value(u"global_search_double_ctrl"_s).toBool(true);
}

QList<ArkeWindow> arkeWindows(const QByteArray& reply)
{
    QList<ArkeWindow> windows;
    const QJsonArray list = QJsonDocument::fromJson(reply).object().value(u"windows").toArray();
    for (const QJsonValue& value : list) {
        const QJsonObject object = value.toObject();
        ArkeWindow window;
        window.window = static_cast<quintptr>(object.value(u"hwnd").toString().toULongLong(nullptr, 0)); // "0x1A2B3C"
        QList<XYplorerTab> behind; // the other tabs'
        const QJsonArray tabs = object.value(u"tabs").toArray();
        for (const QJsonValue& tabValue : tabs) {
            const QJsonObject tab = tabValue.toObject();
            const bool front = tab.value(u"active").toBool();
            QList<XYplorerTab> others; // this tab's panes without the focus
            const QJsonArray panes = tab.value(u"panes").toArray();
            for (const QJsonValue& paneValue : panes) {
                const QJsonObject pane = paneValue.toObject();
                const QJsonObject location = pane.value(u"location").toObject();
                if (location.value(u"kind").toString() != u"folder")
                    continue;
                QString path = normalized(location.value(u"path").toString());
                if (path.isEmpty())
                    continue;
                if (!front)
                    behind.append({std::move(path), 0});
                else if (pane.value(u"active").toBool())
                    window.folders.prepend({std::move(path), 1});
                else
                    others.append({std::move(path), 2});
            }
            window.folders += others;
        }
        window.folders += behind;
        windows.append(std::move(window));
    }
    return windows;
}

QList<RustyfilesWindow> rustyfilesWindows(const QByteArray& reply)
{
    QList<RustyfilesWindow> windows;
    const QJsonArray list = QJsonDocument::fromJson(reply).object().value(u"windows").toArray();
    for (const QJsonValue& value : list) {
        const QJsonObject object = value.toObject();
        const QJsonArray tabs = object.value(u"tabs").toArray();
        const qsizetype active = object.value(u"active_tab").toInteger(-1);
        const QJsonValue hwndValue = object.value(u"hwnd");
        quintptr hwnd = 0;
        if (hwndValue.isString()) {
            const QString text = hwndValue.toString().trimmed();
            const bool hex = text.startsWith(u"0x", Qt::CaseInsensitive);
            bool ok = false;
            const qulonglong parsed = text.toULongLong(&ok, hex ? 16 : 10);
            if (ok)
                hwnd = static_cast<quintptr>(parsed);
        } else if (const qint64 n = hwndValue.toInteger(0); n > 0) {
            hwnd = static_cast<quintptr>(n);
        }
        RustyfilesWindow window {hwnd, object.value(u"active").toBool(), {}};
        QList<XYplorerTab>& folders = window.folders;
        QList<XYplorerTab> behind; // the other tabs'
        for (qsizetype t = 0; t < tabs.size(); ++t) {
            const QJsonObject tab = tabs[t].toObject();
            const auto add = [&](QStringView pathKey, QStringView kindKey, int state) {
                if (tab.value(kindKey).toString() != u"folder")
                    return;
                QString path = withoutLongPrefix(tab.value(pathKey).toString());
                if (path.isEmpty())
                    return;
                if (t != active)
                    behind.append({std::move(path), 0});
                else
                    folders.append({std::move(path), state});
            };
            add(u"path", u"kind", 1); // the pane with the focus
            add(u"other_path", u"other_kind", 2); // the other one in dual pane
        }
        folders += behind;
        if (window.active)
            windows.prepend(std::move(window));
        else
            windows.append(std::move(window));
    }
    return windows;
}

bool rustyfilesOff(const QByteArray& reply)
{
    return QJsonDocument::fromJson(reply).object().value(u"enabled") == QJsonValue(false);
}

QStringList arkeSelection(const QByteArray& reply, quintptr window)
{
    const auto activeOf = [](const QJsonArray& list) {
        for (const QJsonValue& value : list)
            if (const QJsonObject object = value.toObject(); object.value(u"active").toBool())
                return object;
        return QJsonObject();
    };
    QStringList selected;
    const QJsonArray windows = QJsonDocument::fromJson(reply).object().value(u"windows").toArray();
    for (const QJsonValue& value : windows) {
        const QJsonObject object = value.toObject();
        if (static_cast<quintptr>(object.value(u"hwnd").toString().toULongLong(nullptr, 0)) != window)
            continue;
        const QJsonObject pane = activeOf(activeOf(object.value(u"tabs").toArray()).value(u"panes").toArray());
        const QJsonArray items = pane.value(u"selection").toArray();
        for (const QJsonValue& item : items) {
            const QString path = item.toString();
            // "D:\…" or "\\nas\…": a server's items are URLs (sftp://…).
            if (path.size() > 2 && (path.at(1) == u':' || path.startsWith(uR"(\\)")))
                selected.append(path);
        }
        break;
    }
    return selected;
}

QByteArray arkeStateRequest(bool selection)
{
    return selection ? QByteArrayLiteral(R"({"v":1,"cmd":"state","selection":true})")
                     : QByteArrayLiteral(R"({"v":1,"cmd":"state","selection":false})");
}

QByteArray arkeOpenRequest(const QString& folder, bool newTab, const QStringList& select)
{
    QJsonObject request {{u"v"_s, 1}, {u"cmd"_s, u"open"_s}, {u"path"_s, folder}, {u"new_tab"_s, newTab}};
    if (!select.isEmpty())
        request.insert(u"select"_s, QJsonArray::fromStringList(select));
    return QJsonDocument(request).toJson(QJsonDocument::Compact);
}

bool arkePreviewMatches(const QString& command, const QString& program)
{
    // Arke ends an unquoted path at the first .exe followed by whitespace.
    // With no path placeholder it appends {file} itself.
    static const QRegularExpression split(uR"re(^(?:"([^"]+)"|(.+?\.[eE][xX][eE])(?=\s|$))\s*(.*)$)re"_s);
    const auto match = split.match(command.trimmed());
    if (!match.hasMatch())
        return false;
    const QString path = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1).trimmed();
    const QString args = match.captured(3).simplified();
    return samePath(QDir::toNativeSeparators(path), program)
        && (args == u"--preview" || args == u"--preview {file}");
}

bool arkeAccepted(const QByteArray& reply)
{
    return QJsonDocument::fromJson(reply).object().value(u"ok").toBool();
}

namespace {

bool isDriveRoot(QStringView path)
{
    return path.size() == 3 && ((path[0] >= u'A' && path[0] <= u'Z') || (path[0] >= u'a' && path[0] <= u'z'))
        && path[1] == u':' && path[2] == u'\\';
}

QString normalizeArkeFolder(QStringView folder)
{
    QString p = folder.trimmed().toString().replace(u'/', u'\\');
    while (p.size() > 3 && p.endsWith(u'\\'))
        p.chop(1);
    if (p.size() == 2 && ((p[0] >= u'A' && p[0] <= u'Z') || (p[0] >= u'a' && p[0] <= u'z')) && p[1] == u':')
        p.append(u'\\');
    return p;
}

} // namespace

QString arkeCustomPlaceName(const QJsonObject& settings, QStringView folder)
{
    const QJsonObject names = settings.value(u"place_names"_s).toObject();
    if (names.isEmpty())
        return {};
    const QString norm = normalizeArkeFolder(folder);
    if (norm.isEmpty())
        return {};
    const bool drive = isDriveRoot(norm);
    const QString keyNoSlash = drive ? norm.left(2) : norm;
    for (auto it = names.constBegin(); it != names.constEnd(); ++it) {
        if (!it.value().isString())
            continue;
        QString candidate = it.key().trimmed().replace(u'/', u'\\');
        while (candidate.size() > 3 && candidate.endsWith(u'\\'))
            candidate.chop(1);
        const bool match = candidate.compare(keyNoSlash, Qt::CaseInsensitive) == 0
            || (drive && candidate.compare(norm, Qt::CaseInsensitive) == 0);
        if (!match)
            continue;
        const QString custom = it.value().toString().trimmed();
        if (custom.isEmpty())
            return {};
        if (drive)
            return u"%1 (%2:)"_s.arg(custom, QChar(norm[0].toUpper()));
        return custom;
    }
    return {};
}

bool arkeListLabelMatches(QStringView label, QStringView folder, QStringView shellDisplayName,
    QStringView customPlaceName)
{
    const QStringView cleanLabel = label.trimmed();
    if (cleanLabel.isEmpty())
        return false;
    const QString norm = normalizeArkeFolder(folder);
    if (norm.isEmpty())
        return false;

    if (cleanLabel.compare(norm, Qt::CaseInsensitive) == 0)
        return true;
    if (const QStringView shell = shellDisplayName.trimmed();
        !shell.isEmpty() && cleanLabel.compare(shell, Qt::CaseInsensitive) == 0)
        return true;
    if (const QStringView custom = customPlaceName.trimmed();
        !custom.isEmpty() && cleanLabel.compare(custom, Qt::CaseInsensitive) == 0)
        return true;

    if (isDriveRoot(norm)) {
        // Arke may label a drive root as "C:\", "C:", or "<Name> (C:)" (volume/custom label).
        if (cleanLabel.compare(QStringView(norm).left(2), Qt::CaseInsensitive) == 0)
            return true;
        const QString suffix = u"(%1:)"_s.arg(QChar(norm[0].toUpper()));
        if (cleanLabel.size() >= suffix.size()
            && cleanLabel.right(suffix.size()).compare(suffix, Qt::CaseInsensitive) == 0) {
            const qsizetype before = cleanLabel.size() - suffix.size();
            if (before == 0 || cleanLabel[before - 1].isSpace())
                return true;
        }
        return false;
    }

    // UNC share root ("\\server\share"): leaf or Arke's share_label ("share (server)").
    if (norm.startsWith(u"\\\\"_s)) {
        const QStringView rest = QStringView(norm).mid(2);
        const qsizetype sep = rest.indexOf(u'\\');
        if (sep > 0 && rest.indexOf(u'\\', sep + 1) < 0) {
            const QStringView server = rest.left(sep);
            const QStringView share = rest.mid(sep + 1);
            if (!share.isEmpty()) {
                if (cleanLabel.compare(share, Qt::CaseInsensitive) == 0)
                    return true;
                const QString shareLabel = u"%1 (%2)"_s.arg(share, server);
                if (cleanLabel.compare(shareLabel, Qt::CaseInsensitive) == 0)
                    return true;
            }
            return false;
        }
    }

    const qsizetype lastSep = norm.lastIndexOf(u'\\');
    if (lastSep >= 0) {
        const QStringView leaf = QStringView(norm).mid(lastSep + 1);
        if (!leaf.isEmpty() && cleanLabel.compare(leaf, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QString pulseTitle(const QString& name)
{
    return name + u' ' + QChar(0x2014) + u" Pulse"_s; // an em dash
}

QString commandArgument(const QString& path)
{
    if (!path.isEmpty() && !path.contains(u' ') && !path.contains(u'\t') && !path.contains(u'"'))
        return path;
    QString quoted = u"\""_s;
    qsizetype backslashes = 0;
    for (QChar c : path) {
        if (c == u'\\') {
            ++backslashes;
            continue;
        }
        quoted += QString(backslashes * (c == u'"' ? 2 : 1), u'\\');
        if (c == u'"')
            quoted += u'\\';
        quoted += c;
        backslashes = 0;
    }
    return quoted + QString(backslashes * 2, u'\\') + u'"';
}

CustomCommand customCommand(const QString& commandLine, const QString& path)
{
    const QString line = expandVariables(commandLine.trimmed());
    CustomCommand command;
    QString rest;
    if (line.startsWith(u'"')) {
        const qsizetype end = line.indexOf(u'"', 1);
        if (end < 0)
            return {};
        command.program = line.mid(1, end - 1).trimmed();
        rest = line.mid(end + 1);
    } else {
        const qsizetype space = line.indexOf(u' ');
        command.program = space < 0 ? line : line.left(space);
        rest = space < 0 ? QString() : line.mid(space + 1);
    }
    if (command.program.isEmpty())
        return {};
    static const QString placeholder = u"{path}"_s;
    const QString argument = commandArgument(path);
    rest = rest.trimmed();
    const bool quotedByUser = rest.contains(u'"' + placeholder + u'"');
    if (quotedByUser)
        rest.replace(u'"' + placeholder + u'"', argument); // not in quotes twice
    if (rest.contains(placeholder))
        rest.replace(placeholder, argument);
    else if (!quotedByUser)
        rest = rest.isEmpty() ? argument : rest + u' ' + argument;
    command.arguments = rest;
    return command;
}

namespace {

// An element in XML text, found by its name: where it begins, where its
// start tag ends, where its content ends (its end tag begins) and where it
// ends. For <name … />, the content ends where it ends.
struct Element {
    qsizetype begin = -1;
    qsizetype tagEnd = -1;
    qsizetype contentEnd = -1;
    qsizetype end = -1;

    bool found() const { return begin >= 0; }
    bool empty() const { return contentEnd == end; }
};

// Past the '>' of the tag at `begin`; quoted values may hold one. -1 if none.
qsizetype tagEnd(QByteArrayView xml, qsizetype begin)
{
    char quote = 0;
    for (qsizetype i = begin + 1; i < xml.size(); ++i) {
        const char c = xml[i];
        if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '"' || c == '\'')
            quote = c;
        else if (c == '>')
            return i + 1;
    }
    return -1;
}

// The first element called `name` from `from` that ends by `to`; none of
// the same name inside it (prefs.oxc has none).
Element findElement(QByteArrayView xml, QByteArrayView name, qsizetype from, qsizetype to)
{
    const QByteArray open = '<' + name.toByteArray();
    for (qsizetype at = xml.indexOf(open, from); at >= 0 && at < to; at = xml.indexOf(open, at + 1)) {
        const qsizetype next = at + open.size();
        if (next >= xml.size() || !QByteArrayView(" \t\r\n/>").contains(xml[next]))
            continue; // <dblclkfoo
        Element e {.begin = at, .tagEnd = tagEnd(xml, at)};
        if (e.tagEnd < 0 || e.tagEnd > to)
            return {};
        if (xml[e.tagEnd - 2] == '/') {
            e.contentEnd = e.end = e.tagEnd;
            return e;
        }
        e.contentEnd = xml.indexOf("</" + name.toByteArray() + '>', e.tagEnd);
        e.end = e.contentEnd + name.size() + 3;
        return e.contentEnd >= 0 && e.end <= to ? e : Element {};
    }
    return {};
}

struct BlankClickPlace {
    Element dblclk;
    Element bgCommands; // in dblclk; maybe not there
    Element event; // in bgCommands, of the click's id; maybe not there
    QXmlStreamAttributes attributes; // the event's
};

BlankClickPlace findBlankClick(QByteArrayView prefs, OpusClick click)
{
    const QString id = QString::number(static_cast<int>(click));
    BlankClickPlace place;
    place.dblclk = findElement(prefs, "dblclk", 0, prefs.size());
    if (!place.dblclk.found() || place.dblclk.empty())
        return place;
    place.bgCommands = findElement(prefs, "bg_commands", place.dblclk.tagEnd, place.dblclk.contentEnd);
    if (!place.bgCommands.found())
        return place;
    for (qsizetype from = place.bgCommands.tagEnd;;) {
        const Element e = findElement(prefs, "event", from, place.bgCommands.contentEnd);
        if (!e.found())
            break;
        QXmlStreamReader reader(prefs.sliced(e.begin, e.end - e.begin).toByteArray());
        if (reader.readNextStartElement() && reader.attributes().value(u"id") == id) {
            place.event = e;
            place.attributes = reader.attributes();
            break;
        }
        from = e.end;
    }
    return place;
}

} // namespace

OpusBlankClick opusBlankClick(const QByteArray& prefs, OpusClick which)
{
    const BlankClickPlace place = findBlankClick(prefs, which);
    OpusBlankClick click;
    click.hasPlace = place.dblclk.found() && !place.dblclk.empty();
    if (place.event.found()) {
        click.element = prefs.sliced(place.event.begin, place.event.end - place.event.begin);
        click.command = place.attributes.value(u"command").toString();
        click.enabled = place.attributes.value(u"enable") == u"yes";
    }
    return click;
}

QByteArray opusBlankClickEvent(const QString& command, OpusClick click)
{
    return "<event command=\"" + command.toHtmlEscaped().toUtf8() + "\" enable=\"yes\" id=\""
        + QByteArray::number(static_cast<int>(click)) + "\" />";
}

QByteArray withOpusBlankClick(const QByteArray& prefs, const QByteArray& element, OpusClick click)
{
    const BlankClickPlace place = findBlankClick(prefs, click);
    if (!place.dblclk.found() || place.dblclk.empty())
        return {};
    QByteArray result = prefs;
    if (place.event.found()) {
        qsizetype begin = place.event.begin;
        if (element.isEmpty()) { // its line goes with it
            while (begin > 0 && (prefs[begin - 1] == ' ' || prefs[begin - 1] == '\t'))
                --begin;
            if (begin > 0 && prefs[begin - 1] == '\n')
                --begin;
            if (begin > 0 && prefs[begin - 1] == '\r')
                --begin;
        }
        return result.replace(begin, place.event.end - begin, element);
    }
    if (element.isEmpty())
        return result;
    if (const Element& bg = place.bgCommands; bg.found()) {
        if (!bg.empty()) {
            // After the last one: on a line of its own, indented as that one,
            // when they are on lines (so it goes again with its line).
            qsizetype at = bg.contentEnd;
            while (at > bg.tagEnd && QByteArrayView(" \t\r\n").contains(prefs[at - 1]))
                --at;
            const qsizetype lineStart = prefs.lastIndexOf('\n', at - 1) + 1;
            if (at == bg.tagEnd || lineStart <= bg.tagEnd)
                return result.insert(bg.contentEnd, element);
            qsizetype indentEnd = lineStart;
            while (prefs[indentEnd] == ' ' || prefs[indentEnd] == '\t')
                ++indentEnd;
            const QByteArray newline = lineStart >= 2 && prefs[lineStart - 2] == '\r' ? "\r\n" : "\n";
            return result.insert(at, newline + prefs.sliced(lineStart, indentEnd - lineStart) + element);
        }
        // <bg_commands … />: opened up to hold it.
        return result.replace(bg.end - 2, 2, '>' + element + "</bg_commands>");
    }
    // Where Opus writes it: before <mouse_hook_delay>, else last.
    const Element delay = findElement(prefs, "mouse_hook_delay", place.dblclk.tagEnd, place.dblclk.contentEnd);
    return result.insert(delay.found() ? delay.begin : place.dblclk.contentEnd, "<bg_commands>" + element + "</bg_commands>");
}

bool opusSingleMiddleClick(const QByteArray& prefs)
{
    const BlankClickPlace place = findBlankClick(prefs, OpusClick::LeftDouble);
    if (!place.bgCommands.found())
        return false;
    QXmlStreamReader reader(prefs.sliced(place.bgCommands.begin, place.bgCommands.tagEnd - place.bgCommands.begin)
            + (place.bgCommands.empty() ? "" : "</bg_commands>"));
    return reader.readNextStartElement() && reader.attributes().value(u"single_middle_click") == u"yes";
}

QByteArray withOpusSingleMiddleClick(const QByteArray& prefs, bool on)
{
    const BlankClickPlace place = findBlankClick(prefs, OpusClick::LeftDouble);
    if (!place.bgCommands.found())
        return {};
    const QByteArray value = on ? "yes" : "no";
    const QByteArray name = " single_middle_click=\"";
    QByteArray result = prefs;
    const qsizetype at = QByteArrayView(prefs).sliced(0, place.bgCommands.tagEnd).indexOf(name, place.bgCommands.begin);
    if (at >= 0) {
        const qsizetype from = at + name.size();
        const qsizetype to = prefs.indexOf('"', from);
        return to < 0 || to > place.bgCommands.tagEnd ? QByteArray() : result.replace(from, to - from, value);
    }
    return result.insert(place.bgCommands.begin + qsizetype(sizeof("<bg_commands") - 1), name + value + '"');
}

} // namespace ws::pathtext
