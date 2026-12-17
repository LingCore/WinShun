#include "ClipModel.h"

#include "SecretText.h"

#include "ClipImage.h"
#include "ClipThumbnailProvider.h"
#include "ColorText.h"
#include "FileIconProvider.h"
#include "LinkPage.h"
#include "Query.h"

#include <QDateTime>
#include <QFileInfo>
#include <QLocale>
#include <QMimeDatabase>
#include <QSet>
#include <QTimeZone>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr qsizetype kTitleChars = 200; // more never fits on a row
constexpr qsizetype kLeadIn = 16; // characters before a match deep in the text, when the title shows it

// Wraps the given ranges of `text` in the match colour, bold where `bold` (Text.StyledText).
QString highlighted(const QString& text, QList<std::pair<qsizetype, qsizetype>> ranges, const QColor& color, bool bold)
{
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
    , m_now(QDateTime::currentMSecsSinceEpoch())
{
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
            return QString();
        case FileCountRole:
        case FormulaWidthRole:
        case FormulaHeightRole:
            return 0;
        case MissingRole:
        case ScreenshotRole:
            return false;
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
        // The user's note first, in bold (the words found in it marked as in
        // the entry's own line). A formula shows drawn (FormulaWidthRole), not
        // its code: only its note here.
        const QString line = drawnFormula(*c) ? QString() : title(*c, true);
        if (c->note.isEmpty())
            return line;
        return line.isEmpty() ? noteHtml(*c) : noteHtml(*c) + u"\u2002"_s + line;
    }
    case SpokenRole: {
        // As the title, plain; a formula drawn, by its code (what it pastes).
        const QString line = drawnFormula(*c) ? oneLine(c->text) : title(*c, false);
        if (c->note.isEmpty())
            return line;
        return line.isEmpty() ? c->note : tr("%1，%2", "a clipboard entry read aloud: its note, its words").arg(c->note, line);
    }
    case DetailRole:
        return detail(*c);
    case IconRole: {
        if (c->kind != ClipKind::Files && c->kind != ClipKind::Path)
            return QString();
        const QStringList files = c->files();
        if (files.isEmpty())
            return QString();
        const QString& first = files.constFirst();
        // A folder has no extension to tell; asking the disk is quick for local ones.
        const bool dir = isLocal(first) && !fileMissing(*c) && QFileInfo(first).isDir();
        return FileIconProvider::iconUrl(first, dir);
    }
    case ImageRole: {
        // Thumbnails decoded off the GUI thread and kept (ClipThumbnailProvider).
        // None until its file is written (pictureSaved). Never rewritten, but
        // an entry restored from a backup can bring the same id back with
        // another picture: its copy time tells them apart.
        if (c->kind == ClipKind::Image || c->look) // a text's look: how it looked, a formula in it (GitHub #367)
            return m_store->imagePending(c->id) ? QString() : ClipThumbnailProvider::url(m_store->imagePath(c->id), c->created);
        if (c->kind != ClipKind::Files && c->kind != ClipKind::Path)
            return QString();
        const QStringList files = c->files();
        if (files.isEmpty() || fileMissing(*c))
            return QString();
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
        if (!std::all_of(files.cbegin(), files.cbegin() + std::min(files.size(), kLooked), picture))
            return QString();
        const QFileInfo file(path);
        if (!file.isFile())
            return QString();
        // Written again since (the same name, another picture): another address.
        return ClipThumbnailProvider::url(path, file.lastModified(QTimeZone::UTC).toMSecsSinceEpoch());
    }
    case ColorRole:
        return colorOf(*c);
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
    case AfterPinnedRole: {
        const Clip* above = at(index.row() - 1);
        return m_pinnedFirst && c->group != ClipStore::kPinned && above && above->group == ClipStore::kPinned;
    }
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
        for (const QString& file : files) {
            const QString name = QFileInfo(file).fileName();
            names.append(name.isEmpty() ? file : name); // "D:\" has no name
        }
        QString line = names.isEmpty() ? QString() : names.constFirst();
        // The name that matched, if it is not the first.
        for (const QString& name : names) {
            if (!matcher.spans(name).isEmpty()) {
                line = name;
                break;
            }
        }
        if (names.size() > 1)
            line = tr("%1 等 %Ln 个文件", nullptr, static_cast<int>(names.size())).arg(line);
        return mark(line);
    }
    default:
        break;
    }
    // A link whose page is known (GitHub #573): the page's title in the
    // address's place. Not when the words searched for are in the address
    // alone: then the address, with them marked.
    if (clip.kind == ClipKind::Link && !clip.title.isEmpty()
        && (!matcher.spans(clip.title).isEmpty() || matcher.spans(clip.text).isEmpty()))
        return mark(clip.title);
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
    const QList<std::pair<qsizetype, qsizetype>> spans = matcher.spans(text);
    if (!spans.isEmpty() && matcher.spans(line).size() < spans.size()) {
        qsizetype first = text.size();
        for (const auto& span : spans)
            first = std::min(first, span.first);
        const qsizetype from = std::max(firstChar, first - kLeadIn);
        line = (from > firstChar ? u"…"_s : QString()) + oneLine(text.mid(from));
    }
    // Words that are all blank, with a page behind them: a table copied with
    // its cells empty (ClipboardWatcher, GitHub #729), from PowerPoint (HTML)
    // or Word (RTF).
    if (line.isEmpty() && (clip.html || clip.rtf))
        return tr("空白表格");
    return mark(line);
}

QString ClipModel::detail(const Clip& clip) const
{
    QStringList parts;
    if (!clip.source.isEmpty())
        parts.append(clip.source);
    parts.append(when(clip.used, m_now));
    if (clip.masked) { // nothing of what it is
        parts.append(tr("已遮住"));
        return parts.join(u" · "_s);
    }
    if (clip.formula != ClipFormula::None) { // which of 公式识别's forms (GitHub #514): its letters say little
        parts.append(formulaName(clip.formula));
        return parts.join(u" · "_s);
    }
    switch (clip.kind) {
    case ClipKind::Text:
        parts.append(tr("%Ln 字", nullptr, static_cast<int>(std::min<qint64>(clip.textLength, INT_MAX))));
        break;
    case ClipKind::Image:
        parts.append(clip.animated ? tr("%1 动图").arg(clipImageExtension(clip.imageFormat).toUpper())
                                   : clipImageExtension(clip.imageFormat).toUpper());
        parts.append(sizeText(static_cast<std::uint64_t>(std::max<qint64>(clip.bytes, 0))));
        break;
    case ClipKind::Files: {
        const auto files = static_cast<int>(clip.files().size());
        if (files > 1)
            parts.append(tr("%Ln 个文件", nullptr, files));
        break;
    }
    case ClipKind::Link:
        // Its page's title is the row's line: the site it is on, which the address said.
        if (const QString site = clip.title.isEmpty() ? QString() : linkpage::host(clip.text); !site.isEmpty())
            parts.append(site);
        break;
    default:
        break;
    }
    if (fileMissing(clip))
        parts.append(tr("已不存在"));
    return parts.join(u" · "_s);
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
    const bool gone = !QFileInfo::exists(files.constFirst());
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
    const qint64 minutes = (now - ms) / 60000;
    if (minutes < 1)
        return tr("刚刚");
    if (minutes < 60)
        return tr("%n 分钟前", nullptr, static_cast<int>(minutes));
    const QDateTime then = QDateTime::fromMSecsSinceEpoch(ms);
    const QDate today = QDateTime::fromMSecsSinceEpoch(now).date();
    const QString time = QLocale().toString(then.time(), u"HH:mm"_s);
    if (then.date() == today)
        return time;
    if (then.date() == today.addDays(-1))
        return tr("昨天 %1").arg(time);
    if (then.date().year() == today.year())
        return QLocale().toString(then.date(), tr("M月d日"));
    return QLocale().toString(then.date(), tr("yyyy年M月d日"));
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
    m_now = QDateTime::currentMSecsSinceEpoch();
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
    m_now = QDateTime::currentMSecsSinceEpoch();
    m_missing.clear();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole, SpokenRole, DetailRole, MissingRole, IconRole, ImageRole, GroupRole, PinnedRole});
}

void ClipModel::pictureSaved(qint64 id)
{
    const int row = rowOf(id);
    if (row >= 0)
        emit dataChanged(index(row), index(row), {ImageRole});
}

void ClipModel::pageRead(qint64 id)
{
    const int row = rowOf(id);
    if (row >= 0)
        emit dataChanged(index(row), index(row), {TitleRole, SpokenRole, DetailRole});
}

void ClipModel::fileRead(qint64 id)
{
    pictureRead(id); // the same to a view: the row's preview is asked for again
}

void ClipModel::pictureRead(qint64 id)
{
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
    emit highlightColorChanged();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole});
}

void ClipModel::setHighlightColor(const QColor& color)
{
    if (color == m_highlightColor)
        return;
    m_highlightColor = color;
    emit highlightColorChanged();
    if (count() > 0)
        emit dataChanged(index(0), index(count() - 1), {TitleRole});
}

void ClipModel::setNotePalette(const QStringList& colors)
{
    if (colors == m_notePalette)
        return;
    m_notePalette = colors;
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
