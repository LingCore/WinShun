#include "ClipModel.h"

#include "SecretText.h"

#include "ClipImage.h"
#include "ClipThumbnailProvider.h"
#include "ColorText.h"
#include "FileIconProvider.h"
#include "LinkPage.h"
#include "Query.h"

#include <QDateTime>
#include <QLocale>
#include <QMimeDatabase>
#include <QSet>
#include <QTimeZone>

#include <windows.h>

#include <algorithm>
#include <cstdint>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr qsizetype kTitleChars = 200; // more never fits on a row
constexpr qsizetype kLeadIn = 16; // characters before a match deep in the text, when the title shows it
constexpr qsizetype kMaxRowCache = 4096;
constexpr std::int64_t kWinEpochDiffMs = 11644473600000LL; // 1601-01-01 to 1970-01-01 in ms

enum RowCacheBit : std::uint8_t {
    BitTitle  = 1u << 0,
    BitSpoken = 1u << 1,
    BitDetail = 1u << 2,
    BitIcon   = 1u << 3,
    BitImage  = 1u << 4,
    BitSwatch = 1u << 5,
};

QString fastEscapeHtml(const QString& text)
{
    for (const QChar c : text) {
        const char16_t u = c.unicode();
        if (u == u'<' || u == u'>' || u == u'&' || u == u'"')
            return text.toHtmlEscaped();
    }
    return text;
}

// Wraps the given ranges of `text` in the match colour, bold where `bold` (Text.StyledText).
QString highlighted(const QString& text, QList<std::pair<qsizetype, qsizetype>> ranges, const QColor& color, bool bold)
{
    if (ranges.isEmpty())
        return fastEscapeHtml(text);
    std::sort(ranges.begin(), ranges.end());
    QString html;
    html.reserve(text.size() + 64);
    const QString open = u"<font color=\"%1\">%2"_s.arg(color.name(), bold ? u"<b>"_s : QString());
    const QString close = bold ? u"</b></font>"_s : u"</font>"_s;
    qsizetype pos = 0;
    for (const auto& [start, length] : ranges) {
        if (start < pos || length <= 0)
            continue; // overlapping ranges: keep the first
        html += text.mid(pos, start - pos).toHtmlEscaped();
        html += open + text.mid(start, length).toHtmlEscaped() + close;
        pos = start + length;
    }
    html += text.mid(pos).toHtmlEscaped();
    return html;
}

QString fastFileName(const QString& path)
{
    const qsizetype slash = std::max(path.lastIndexOf(u'\\'), path.lastIndexOf(u'/'));
    if (slash < 0 || slash + 1 >= path.size())
        return path;
    return path.mid(slash + 1);
}

bool localSystemTime(qint64 epochMs, SYSTEMTIME* out)
{
    const std::int64_t shifted = epochMs + kWinEpochDiffMs;
    if (shifted < 0)
        return false;
    const std::uint64_t ticks = static_cast<std::uint64_t>(shifted) * 10000ULL;
    FILETIME ft {};
    ft.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
    SYSTEMTIME utc {};
    return ::FileTimeToSystemTime(&ft, &utc) && ::SystemTimeToTzSpecificLocalTime(nullptr, &utc, out);
}

QString formatHm(WORD hour, WORD minute)
{
    const char16_t buf[5] {
        static_cast<char16_t>(u'0' + (hour / 10) % 10),
        static_cast<char16_t>(u'0' + (hour % 10)),
        u':',
        static_cast<char16_t>(u'0' + (minute / 10) % 10),
        static_cast<char16_t>(u'0' + (minute % 10)),
    };
    return QString::fromUtf16(buf, 5);
}

QString formatWhenWithToday(qint64 ms, qint64 now, const QDate& today, const QDate& yesterday)
{
    const qint64 minutes = (now - ms) / 60000;
    if (minutes < 1)
        return ClipModel::tr("刚刚");
    if (minutes < 60)
        return ClipModel::tr("%n 分钟前", nullptr, static_cast<int>(minutes));
    SYSTEMTIME st {};
    if (localSystemTime(ms, &st) && today.isValid()) {
        const QDate thenDate(st.wYear, st.wMonth, st.wDay);
        if (thenDate == today)
            return formatHm(st.wHour, st.wMinute);
        if (thenDate == yesterday)
            return ClipModel::tr("昨天 %1").arg(formatHm(st.wHour, st.wMinute));
        if (st.wYear == today.year()) {
            const QString fmt = ClipModel::tr("M月d日");
            if (fmt == u"M月d日")
                return QString::number(st.wMonth) + u'月' + QString::number(st.wDay) + u'日';
            return QLocale().toString(thenDate, fmt);
        }
        const QString fmt = ClipModel::tr("yyyy年M月d日");
        if (fmt == u"yyyy年M月d日")
            return QString::number(st.wYear) + u'年' + QString::number(st.wMonth) + u'月' + QString::number(st.wDay) + u'日';
        return QLocale().toString(thenDate, fmt);
    }
    const QDateTime then = QDateTime::fromMSecsSinceEpoch(ms);
    const QDate fallbackToday = today.isValid() ? today : QDateTime::fromMSecsSinceEpoch(now).date();
    const QString time = formatHm(static_cast<WORD>(then.time().hour()), static_cast<WORD>(then.time().minute()));
    if (then.date() == fallbackToday)
        return time;
    if (then.date() == fallbackToday.addDays(-1))
        return ClipModel::tr("昨天 %1").arg(time);
    if (then.date().year() == fallbackToday.year())
        return QLocale().toString(then.date(), ClipModel::tr("M月d日"));
    return QLocale().toString(then.date(), ClipModel::tr("yyyy年M月d日"));
}

// One line of text, its runs of white space (tabs, line breaks) as one space.
QString oneLine(QStringView text)
{
    QString line;
    line.reserve(std::min(text.size(), kTitleChars));
    bool space = false;
    for (const QChar c : text) {
        if (c.isSpace()) {
            space = !line.isEmpty();
            continue;
        }
        if (space)
            line += u' ';
        space = false;
        line += c;
        if (line.size() >= kTitleChars)
            break;
    }
    return line;
}

bool isLocal(const QString& path)
{
    return path.size() >= 3 && path[1] == u':' && path[0].isLetter();
}

// A formula 公式识别 copied, with the look it drew (GitHub #514): listed
// drawn, as the document will show it; its letters are code few can read.
bool drawnFormula(const Clip& clip)
{
    return clip.formula != ClipFormula::None && clip.look && clip.width > 0 && clip.height > 0;
}

} // namespace

ClipModel::ClipModel(const ClipStore* store, QObject* parent)
    : QAbstractListModel(parent)
    , m_store(store)
{
    updateNow(QDateTime::currentMSecsSinceEpoch());
}

void ClipModel::updateNow(qint64 now)
{
    m_now = now;
    SYSTEMTIME st {};
    if (localSystemTime(now, &st))
        m_today = QDate(st.wYear, st.wMonth, st.wDay);
    else
        m_today = QDateTime::fromMSecsSinceEpoch(now).date();
    m_yesterday = m_today.addDays(-1);
}

const ClipModel::FileProbe& ClipModel::probeLocalFile(const QString& path) const
{
    if (const auto it = m_fileProbes.constFind(path); it != m_fileProbes.cend())
        return it.value();
    if (m_fileProbes.size() >= kMaxRowCache)
        m_fileProbes.clear();
    FileProbe probe;
    WIN32_FILE_ATTRIBUTE_DATA data {};
    const std::wstring wide = path.toStdWString();
    if (::GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data)) {
        probe.exists = true;
        probe.isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const std::uint64_t ticks = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32)
            | static_cast<std::uint64_t>(data.ftLastWriteTime.dwLowDateTime);
        probe.modifiedMs = static_cast<qint64>(ticks / 10000ULL) - kWinEpochDiffMs;
    }
    return m_fileProbes.insert(path, probe).value();
}

ClipModel::CachedRow& ClipModel::cacheFor(qint64 id) const
{
    if (const auto it = m_rowCache.find(id); it != m_rowCache.end())
        return it.value();
    if (m_rowCache.size() >= kMaxRowCache)
        m_rowCache.clear();
    return m_rowCache[id];
}

int ClipModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : count();
}

const Clip* ClipModel::at(int row) const
{
    if (row < 0 || row >= count())
        return nullptr;
    const int index = m_index.value(m_ids[static_cast<std::size_t>(row)], -1);
    const auto& clips = m_store->clips();
    return index >= 0 && static_cast<std::size_t>(index) < clips.size() ? &clips[static_cast<std::size_t>(index)] : nullptr;
}

int ClipModel::rowOf(qint64 id) const
{
    const auto it = std::find(m_ids.begin(), m_ids.end(), id);
    return it == m_ids.end() ? -1 : static_cast<int>(it - m_ids.begin());
}

qint64 ClipModel::idAt(int row) const
{
    return row >= 0 && row < count() ? m_ids[static_cast<std::size_t>(row)] : 0;
}

QHash<int, QByteArray> ClipModel::roleNames() const
{
    return {
        {IdRole, "clipId"},
        {KindRole, "kind"},
        {TitleRole, "title"},
        {DetailRole, "detail"},
        {IconRole, "icon"},
        {ImageRole, "image"},
        {ColorRole, "swatch"},
        {OrderRole, "order"},
        {GroupRole, "groupName"},
        {PinnedRole, "pinned"},
        {MissingRole, "missing"},
        {MovableRole, "movable"},
        {AfterPinnedRole, "afterPinned"},
        {ScreenshotRole, "screenshot"},
        {PastedRole, "pasted"},
        {FileCountRole, "fileCount"},
        {HotkeyRole, "hotkey"},
        {FormulaWidthRole, "formulaWidth"},
        {FormulaHeightRole, "formulaHeight"},
        {SpokenRole, "spoken"},
        {AddressRole, "address"},
    };
}

QVariant ClipModel::data(const QModelIndex& index, int role) const
{
    const Clip* c = at(index.row());
    if (!c)
        return {};
    // Kept from view (GitHub #260): a plain row of dots, whatever it is; its note still leads it.
    if (c->masked) {
        switch (role) {
        case KindRole:
            return static_cast<int>(ClipKind::Text);
        case TitleRole: {
            // A key found (GitHub #590): its line with the key down to its two ends.
            const QString dots = !c->secret ? u"\u2022\u2022\u2022\u2022\u2022\u2022\u2022\u2022"_s
                : highlighted(oneLine(secrets::veiled(c->text)), {}, m_highlightColor, false);
            return c->note.isEmpty() ? dots : noteHtml(*c) + u"\u2002"_s + dots;
        }
        case SpokenRole:
            return c->note.isEmpty() ? tr("已遮住的内容") : c->note;
        case IconRole:
        case ImageRole:
        case ColorRole:
        case AddressRole:
            return QString();
        case FileCountRole:
        case FormulaWidthRole:
        case FormulaHeightRole:
            return 0;
        case MissingRole:
        case ScreenshotRole:
            return false;
        case DetailRole:
            return detail(*c);
        default:
            break;
        }
    }
    switch (role) {
    case IdRole:
        return c->id;
    case KindRole:
        return static_cast<int>(c->kind);
    case TitleRole: {
        CachedRow& entry = cacheFor(c->id);
        if (!(entry.mask & BitTitle)) {
            // The user's note first, in bold (the words found in it marked as in
            // the entry's own line). A formula shows drawn (FormulaWidthRole), not
            // its code: only its note here.
            const QString line = drawnFormula(*c) ? QString() : title(*c, true);
            if (c->note.isEmpty())
                entry.title = line;
            else
                entry.title = line.isEmpty() ? noteHtml(*c) : noteHtml(*c) + u"\u2002"_s + line;
            entry.mask |= BitTitle;
        }
        return entry.title;
    }
    case SpokenRole: {
        CachedRow& entry = cacheFor(c->id);
        if (!(entry.mask & BitSpoken)) {
            // As the title, plain; a formula drawn, by its code (what it pastes).
            const QString line = drawnFormula(*c) ? oneLine(c->text) : title(*c, false);
            if (c->note.isEmpty())
                entry.spoken = line;
            else
                entry.spoken = line.isEmpty() ? c->note : tr("%1，%2", "a clipboard entry read aloud: its note, its words").arg(c->note, line);
            entry.mask |= BitSpoken;
        }
        return entry.spoken;
    }
    case DetailRole: {
        CachedRow& entry = cacheFor(c->id);
        if (!(entry.mask & BitDetail)) {
            entry.detail = detail(*c);
            entry.mask |= BitDetail;
        }
        return entry.detail;
    }
    case AddressRole:
        return address(*c);
    case IconRole: {
        if (c->kind != ClipKind::Files && c->kind != ClipKind::Path)
            return QString();
        CachedRow& entry = cacheFor(c->id);
        if (!(entry.mask & BitIcon)) {
            const QStringList files = c->files();
            if (!files.isEmpty()) {
                const QString& first = files.constFirst();
                const bool dir = isLocal(first) && !fileMissing(*c) && probeLocalFile(first).isDir;
                entry.icon = FileIconProvider::iconUrl(first, dir);
            }
            entry.mask |= BitIcon;
        }
        return entry.icon;
    }
    case ImageRole: {
        // Thumbnails decoded off the GUI thread and kept (ClipThumbnailProvider).
        // None until its file is written (pictureSaved). Never rewritten, but
        // an entry restored from a backup can bring the same id back with
        // another picture: its copy time tells them apart.
        if (c->kind == ClipKind::Image || c->look) { // a text's look: how it looked, a formula in it (GitHub #367)
            if (m_store->imagePending(c->id))
                return QString();
            CachedRow& entry = cacheFor(c->id);
            if (!(entry.mask & BitImage)) {
                entry.image = ClipThumbnailProvider::url(m_store->imagePath(c->id), c->created);
                entry.mask |= BitImage;
            }
            return entry.image;
        }
        if (c->kind != ClipKind::Files && c->kind != ClipKind::Path)
            return QString();
        CachedRow& entry = cacheFor(c->id);
        if (!(entry.mask & BitImage)) {
            const QStringList files = c->files();
            if (!files.isEmpty() && !fileMissing(*c)) {
                const QString& path = files.constFirst();
                // Presentation only: WeChat can copy a picture as a file, and several
                // pictures copied in Explorer are files (the first one's thumbnail,
                // the row says how many: GitHub #328). The entry keeps its kind and
                // its paste formats. By their names alone: MatchExtension never reads
                // a file's contents on the GUI thread; the first few stand for the rest.
                static const QMimeDatabase mimes;
                constexpr qsizetype kLooked = 16;
                const auto picture = [](const QString& one) {
                    return isLocal(one) && mimes.mimeTypeForFile(one, QMimeDatabase::MatchExtension).name().startsWith(u"image/");
                };
                if (std::all_of(files.cbegin(), files.cbegin() + std::min(files.size(), kLooked), picture)) {
                    const FileProbe& probe = probeLocalFile(path);
                    if (probe.exists && !probe.isDir)
                        entry.image = ClipThumbnailProvider::url(path, probe.modifiedMs);
                }
            }
            entry.mask |= BitImage;
        }
        return entry.image;
    }
    case ColorRole: {
        if (c->kind != ClipKind::Text)
            return QString();
        CachedRow& entry = cacheFor(c->id);
        if (!(entry.mask & BitSwatch)) {
            entry.swatch = colorOf(*c);
            entry.mask |= BitSwatch;
        }
        return entry.swatch;
    }
    case OrderRole:
        return static_cast<int>(m_selected.indexOf(c->id) + 1);
    case GroupRole:
        return groupName(c->group);
    case PinnedRole:
        return c->group == ClipStore::kPinned;
    case MissingRole:
        return fileMissing(*c);
    case MovableRole:
        return movable(index.row());
    case ScreenshotRole:
        return c->screenshot;
    case FileCountRole:
        return c->kind == ClipKind::Files || c->kind == ClipKind::Path ? static_cast<int>(c->files().size()) : 0;
    case PastedRole:
        return m_marksPasted && c->pasted > 0;
    case HotkeyRole:
        return c->hotkey;
    case FormulaWidthRole:
        return drawnFormula(*c) ? c->width / kClipLookScale : 0.0;
    case FormulaHeightRole:
        return drawnFormula(*c) ? c->height / kClipLookScale : 0.0;
    case AfterPinnedRole:
        return m_pinnedLeading > 0 && index.row() == m_pinnedLeading;
    default:
        return {};
    }
}

QString ClipModel::title(const Clip& clip, bool marked) const
{
    const ClipMatcher& matcher = m_matcher;
    const auto mark = [&](const QString& line) {
        return marked ? highlighted(line, matcher.spans(line), m_highlightColor, m_highlightWeight >= 600) : line;
    };
    switch (clip.kind) {
    case ClipKind::Image: {
        // Found by the words in it (an equation: its own text): those, from
        // a little before the first match.
        const QString& words = clip.searchText();
        const QList<std::pair<qsizetype, qsizetype>> spans = matcher.spans(words);
        if (spans.isEmpty())
            return tr("图片 %1 × %2").arg(clip.width).arg(clip.height);
        qsizetype first = words.size();
        for (const auto& span : spans)
            first = std::min(first, span.first);
        const qsizetype from = std::max<qsizetype>(0, first - kLeadIn);
        const QString line = (from > 0 ? u"…"_s : QString()) + oneLine(QStringView(words).mid(from));
        return tr("图片：") + mark(line);
    }
    case ClipKind::Files: {
        const QStringList files = clip.files();
        QStringList names;
        names.reserve(files.size());
        for (const QString& file : files)
            names.append(fastFileName(file));
        QString line = names.isEmpty() ? QString() : names.constFirst();
        // The name that matched, if it is not the first.
        if (!m_query.isEmpty()) {
            for (const QString& name : names) {
                if (!matcher.spans(name).isEmpty()) {
                    line = name;
                    break;
                }
            }
        }
        if (names.size() > 1)
            line = tr("%1 等 %Ln 个文件", nullptr, static_cast<int>(names.size())).arg(line);
        return mark(line);
    }
    default:
        break;
    }
    if (titled(clip))
        return mark(m_store->pageTitle(clip));
    // The first line with something in it; or, when the query matched further
    // down, the text from a little before that match.
    QStringView text = clip.text;
    const qsizetype firstChar = [&] {
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (!text[i].isSpace())
                return i;
        }
        return text.size();
    }();
    QString line = oneLine(text.mid(firstChar));
    if (!m_query.isEmpty()) {
        const QList<std::pair<qsizetype, qsizetype>> spans = matcher.spans(text);
        if (!spans.isEmpty() && matcher.spans(line).size() < spans.size()) {
            qsizetype first = text.size();
            for (const auto& span : spans)
                first = std::min(first, span.first);
            const qsizetype from = std::max(firstChar, first - kLeadIn);
            line = (from > firstChar ? u"…"_s : QString()) + oneLine(text.mid(from));
        }
    }
    // Words that are all blank, with a page behind them: a table copied with
    // its cells empty (ClipboardWatcher, GitHub #729), from PowerPoint (HTML)
    // or Word (RTF).
    if (line.isEmpty() && (clip.html || clip.rtf))
        return tr("空白表格");
    return mark(line);
}

// A link whose page is known (GitHub #573): the page's title in the address's
// place. Not when the words searched for are in the address alone: then the
// address, with them marked.
bool ClipModel::titled(const Clip& clip) const
{
    if (clip.kind != ClipKind::Link)
        return false;
    const QString page = m_store->pageTitle(clip);
    return !page.isEmpty()
        && (m_query.isEmpty() || !m_matcher.spans(page).isEmpty() || m_matcher.spans(clip.text).isEmpty());
}

QString ClipModel::address(const Clip& clip) const
{
    return clip.masked || !titled(clip) ? QString() : linkpage::shortAddress(oneLine(clip.text));
}

QString ClipModel::detail(const Clip& clip) const
{
    QString out;
    out.reserve(48);
    const auto appendPart = [&out](QStringView part) {
        if (part.isEmpty())
            return;
        if (!out.isEmpty())
            out += u" · "_s;
        out += part;
    };
    appendPart(address(clip)); // first: what a paste pastes, and two pages can have one title (GitHub #804)
    if (!clip.source.isEmpty())
        appendPart(clip.source);
    appendPart(formatWhenWithToday(clip.used, m_now, m_today, m_yesterday));
    if (clip.masked) { // nothing of what it is
        appendPart(tr("已遮住"));
        return out;
    }
    if (clip.formula != ClipFormula::None) { // which of 公式识别's forms (GitHub #514): its letters say little
        appendPart(formulaName(clip.formula));
        return out;
    }
    switch (clip.kind) {
    case ClipKind::Text:
        appendPart(tr("%Ln 字", nullptr, static_cast<int>(std::min<qint64>(clip.textLength, INT_MAX))));
        break;
    case ClipKind::Image:
        appendPart(clip.animated ? tr("%1 动图").arg(clipImageExtension(clip.imageFormat).toUpper())
                                 : clipImageExtension(clip.imageFormat).toUpper());
        appendPart(sizeText(static_cast<std::uint64_t>(std::max<qint64>(clip.bytes, 0))));
        break;
    case ClipKind::Files: {
        const auto files = static_cast<int>(clip.files().size());
        if (files > 1)
            appendPart(tr("%Ln 个文件", nullptr, files));
        break;
    }
    default:
        break;
    }
    if (fileMissing(clip))
        appendPart(tr("已不存在"));
    return out;
}

QString ClipModel::formulaName(ClipFormula formula)
{
    switch (formula) {
    case ClipFormula::Latex:
        return tr("LaTeX 公式");
    case ClipFormula::Markdown:
        return tr("Markdown 公式");
    case ClipFormula::MathMl:
        return tr("Word 公式");
    case ClipFormula::Typst:
        return tr("Typst 公式");
    case ClipFormula::None:
        break;
    }
    return {};
}

QString ClipModel::groupName(qint64 group) const
{
    if (group == 0)
        return {};
    if (group == ClipStore::kPinned)
        return tr("固定");
    const ClipGroup* g = m_store->group(group);
    return g ? g->name : QString();
}

bool ClipModel::fileMissing(const Clip& clip) const
{
    if (clip.kind != ClipKind::Files && clip.kind != ClipKind::Path)
        return false;
    // Hidden or cleaned out once gone: gone as judged (all its files; a
    // drive not there is not), so that what is marked gone is what goes.
    if (m_store->judged() && clip.kind == ClipKind::Files && clip.group == 0)
        return m_store->hidden(clip);
    const QStringList files = clip.files();
    if (files.isEmpty() || !isLocal(files.constFirst()))
        return false; // a network path could keep the GUI waiting
    const auto it = m_missing.constFind(files.constFirst());
    if (it != m_missing.constEnd())
        return *it;
    const bool gone = !probeLocalFile(files.constFirst()).exists;
    m_missing.insert(files.constFirst(), gone);
    return gone;
}

QString ClipModel::colorOf(const Clip& clip)
{
    if (clip.kind != ClipKind::Text)
        return {};
    const std::optional<QColor> color = colortext::parse(clip.text);
    if (!color)
        return {};
    return color->alpha() == 255 ? color->name() : color->name(QColor::HexArgb); // QML reads #aarrggbb
}

QString ClipModel::when(qint64 ms, qint64 now)
{
    SYSTEMTIME st {};
    const QDate today = localSystemTime(now, &st) ? QDate(st.wYear, st.wMonth, st.wDay)
                                                  : QDateTime::fromMSecsSinceEpoch(now).date();
    return formatWhenWithToday(ms, now, today, today.addDays(-1));
}

void ClipModel::setMarksPasted(bool on)
{
    if (m_marksPasted == on)
        return;
    m_marksPasted = on;
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {PastedRole});
}

void ClipModel::setRows(const std::vector<int>& rows, const QString& query)
{
    const int before = count();
    if (query != m_query) {
        m_query = query;
        m_matcher = ClipMatcher(query);
    }
    updateNow(QDateTime::currentMSecsSinceEpoch());
    m_rowCache.clear();
    const auto& clips = m_store->clips();
    std::vector<qint64> ids;
    ids.reserve(rows.size());
    m_index.clear();
    for (const int row : rows) {
        const qint64 id = clips[static_cast<std::size_t>(row)].id;
        ids.push_back(id);
        m_index.insert(id, row);
    }
    // Rows that stay in the same order: remove the ones that went, insert
    // the new ones, so the view keeps its delegates and current row. Any
    // other change (an entry moved up) resets the list.
    // The same entries in the same places (most refreshes: the times, a
    // pasted mark): no sets of a history of tens of thousands (GitHub #609).
    const bool same = ids == m_ids;
    const QSet<qint64> wanted = same ? QSet<qint64>() : QSet<qint64>(ids.begin(), ids.end());
    const QSet<qint64> had = same ? QSet<qint64>() : QSet<qint64>(m_ids.begin(), m_ids.end());
    std::vector<qint64> keptBefore;
    std::vector<qint64> keptAfter;
    if (!same) {
        std::copy_if(m_ids.begin(), m_ids.end(), std::back_inserter(keptBefore), [&](qint64 id) { return wanted.contains(id); });
        std::copy_if(ids.begin(), ids.end(), std::back_inserter(keptAfter), [&](qint64 id) { return had.contains(id); });
    }
    if (same) {
        if (count() > 0) // times, titles (the query), groups
            emit dataChanged(index(0), index(count() - 1));
    } else if (keptBefore != keptAfter && wanted == had && moveOne(ids)) {
        // One entry moved (dragged, pasted to the top): the others stay put
        // with their delegates; the view slides it there.
        emit dataChanged(index(0), index(count() - 1));
    } else if (keptBefore != keptAfter) {
        beginResetModel();
        m_ids = std::move(ids);
        m_missing.clear();
        m_fileProbes.clear();
        endResetModel();
    } else {
        for (int row = count() - 1; row >= 0;) {
            if (wanted.contains(m_ids[static_cast<std::size_t>(row)])) {
                --row;
                continue;
            }
            int start = row;
            while (start > 0 && !wanted.contains(m_ids[static_cast<std::size_t>(start - 1)]))
                --start;
            beginRemoveRows({}, start, row);
            m_ids.erase(m_ids.begin() + start, m_ids.begin() + row + 1);
            endRemoveRows();
            row = start - 1;
        }
        for (std::size_t row = 0; row < ids.size();) {
            if (row < m_ids.size() && m_ids[row] == ids[row]) {
                ++row;
                continue;
            }
            std::size_t end = row;
            while (end + 1 < ids.size() && (row >= m_ids.size() || m_ids[row] != ids[end + 1]))
                ++end;
            const int first = static_cast<int>(row);
            const int last = static_cast<int>(end);
            beginInsertRows({}, first, last);
            m_ids.insert(m_ids.begin() + first, ids.begin() + first, ids.begin() + last + 1);
            endInsertRows();
            row = end + 1;
        }
        if (count() > 0) // times, titles (the query), groups
            emit dataChanged(index(0), index(count() - 1));
    }
    // Picked entries stay picked while they are in the history (deleted ones
    // go), listed or not.
    const qsizetype picked = m_selected.size();
    m_selected.removeIf([this](qint64 id) { return !m_store->clip(id); });
    if (m_selected.size() != picked || (!same && !m_selected.isEmpty())) // keptLeft is of what is listed
        emit selectionChanged();
    if (count() != before)
        emit countChanged();
}

bool ClipModel::movable(int row) const
{
    const Clip* c = at(row);
    return c && c->group != 0
        && (m_movable == Movable::All || (m_movable == Movable::Pinned && c->group == ClipStore::kPinned));
}

bool ClipModel::moveOne(const std::vector<qint64>& ids)
{
    if (ids.size() != m_ids.size())
        return false;
    const auto first = std::ranges::mismatch(m_ids, ids).in1;
    if (first == m_ids.end())
        return false;
    const auto i = first - m_ids.begin();
    // The last place they differ.
    auto j = static_cast<std::ptrdiff_t>(ids.size()) - 1;
    while (m_ids[static_cast<std::size_t>(j)] == ids[static_cast<std::size_t>(j)])
        --j;
    const auto from = m_ids.begin() + i;
    const auto to = m_ids.begin() + j;
    if (std::equal(from + 1, to + 1, ids.begin() + i)) { // the one at i went down to j
        beginMoveRows({}, static_cast<int>(i), static_cast<int>(i), {}, static_cast<int>(j) + 1);
        std::rotate(from, from + 1, to + 1);
    } else if (std::equal(from, to, ids.begin() + i + 1)) { // the one at j came up to i
        beginMoveRows({}, static_cast<int>(j), static_cast<int>(j), {}, static_cast<int>(i));
        std::rotate(from, to, to + 1);
    } else {
        return false;
    }
    endMoveRows();
    return true;
}

void ClipModel::refreshTimes()
{
    updateNow(QDateTime::currentMSecsSinceEpoch());
    m_missing.clear();
    m_fileProbes.clear();
    m_rowCache.clear();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole, SpokenRole, DetailRole, AddressRole, MissingRole, IconRole, ImageRole, GroupRole, PinnedRole});
}

void ClipModel::pictureSaved(qint64 id)
{
    m_rowCache.remove(id);
    const int row = rowOf(id);
    if (row >= 0)
        emit dataChanged(index(row), index(row), {ImageRole});
}

void ClipModel::pageRead(qint64 id)
{
    m_rowCache.remove(id);
    const int row = rowOf(id);
    if (row >= 0)
        emit dataChanged(index(row), index(row), {TitleRole, SpokenRole, DetailRole, AddressRole});
}

void ClipModel::fileRead(qint64 id)
{
    pictureRead(id); // the same to a view: the row's preview is asked for again
}

void ClipModel::pictureRead(qint64 id)
{
    m_rowCache.remove(id);
    const int row = rowOf(id);
    if (row >= 0)
        emit dataChanged(index(row), index(row), {TitleRole, SpokenRole});
}

bool ClipModel::isSelected(int row) const
{
    const Clip* c = at(row);
    return c && m_selected.contains(c->id);
}

void ClipModel::selectionEdited()
{
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {OrderRole});
    emit selectionChanged();
}

void ClipModel::toggle(int row)
{
    const Clip* c = at(row);
    if (!c)
        return;
    if (!m_selected.removeOne(c->id))
        m_selected.append(c->id);
    selectionEdited();
}

void ClipModel::selectRange(int from, int to, bool add)
{
    if (count() == 0)
        return;
    from = std::clamp(from, 0, count() - 1);
    to = std::clamp(to, 0, count() - 1);
    if (!add)
        m_selected.clear();
    const int step = from <= to ? 1 : -1;
    for (int row = from;; row += step) {
        if (const Clip* c = at(row); c && !m_selected.contains(c->id))
            m_selected.append(c->id);
        if (row == to)
            break;
    }
    selectionEdited();
}

void ClipModel::clearSelection()
{
    if (m_selected.isEmpty())
        return;
    m_selected.clear();
    selectionEdited();
}

std::vector<qint64> ClipModel::listedIds(bool grouped) const
{
    std::vector<qint64> ids;
    ids.reserve(m_ids.size());
    for (const qint64 id : m_ids) {
        if (const Clip* c = m_store->clip(id); c && (grouped || c->group == 0))
            ids.push_back(id);
    }
    return ids;
}

int ClipModel::selectListed(bool grouped)
{
    std::vector<qint64> ids = listedIds(grouped);
    // The pinned and grouped ones too when pressed again (the others picked
    // already), or at once when nothing else is listed: a history imported
    // from Ditto is all in a group, and Ctrl+A did nothing (GitHub #682).
    if (!grouped) {
        const QSet<qint64> had(m_selected.begin(), m_selected.end());
        if (std::ranges::all_of(ids, [&](qint64 id) { return had.contains(id); }))
            ids = listedIds(true);
    }
    if (ids.empty())
        return 0;
    QList<qint64> picked(ids.begin(), ids.end());
    if (picked != m_selected) {
        m_selected = std::move(picked);
        selectionEdited(); // one repaint for all of them
    }
    return static_cast<int>(ids.size());
}

int ClipModel::keptLeft() const
{
    if (m_selected.isEmpty() || !std::ranges::equal(listedIds(false), m_selected))
        return 0;
    return static_cast<int>(listedIds(true).size()) - static_cast<int>(m_selected.size());
}

std::vector<const Clip*> ClipModel::selection() const
{
    std::vector<const Clip*> clips;
    for (const qint64 id : m_selected) {
        if (const Clip* c = m_store->clip(id))
            clips.push_back(c);
    }
    return clips;
}

void ClipModel::setHighlightWeight(int weight)
{
    if (weight == m_highlightWeight)
        return;
    m_highlightWeight = weight;
    m_rowCache.clear();
    emit highlightColorChanged();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole});
}

void ClipModel::setHighlightColor(const QColor& color)
{
    if (color == m_highlightColor)
        return;
    m_highlightColor = color;
    m_rowCache.clear();
    emit highlightColorChanged();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole});
}

void ClipModel::setNotePalette(const QStringList& colors)
{
    if (colors == m_notePalette)
        return;
    m_notePalette = colors;
    m_rowCache.clear();
    emit highlightColorChanged();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole});
}

QString ClipModel::noteHtml(const Clip& clip) const
{
    const QString words
        = u"<b>"_s + highlighted(clip.note, m_matcher.spans(clip.note), m_highlightColor, m_highlightWeight >= 600) + u"</b>"_s;
    // In its colour (GitHub #398); the words found in it keep the match colour.
    if (clip.noteColor == 0 || clip.noteColor > m_notePalette.size())
        return words;
    const QColor color = QColor::fromString(m_notePalette.at(clip.noteColor - 1));
    return color.isValid() ? u"<font color=\"%1\">%2</font>"_s.arg(color.name(), words) : words;
}

} // namespace ws

#include "moc_ClipModel.cpp"
