#include "ClipModel.h"

#include "SecretText.h"

#include "ClipImage.h"
#include "ClipThumbnailProvider.h"
#include "ColorText.h"
#include "FileIconProvider.h"
#include "LinkPage.h"
#include "Query.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QLocale>
#include <QMimeDatabase>
#include <QSet>
#include <QTimeZone>

#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

constexpr qsizetype kTitleChars = 200; // more never fits on a row
constexpr qsizetype kLeadIn = 16; // characters before a match deep in the text, when the title shows it
constexpr qsizetype kMaxRowCache = 4096;
constexpr std::size_t kMaxProbeQueue = 512;
constexpr int kMaxIncrementalRuns = 16;
constexpr std::size_t kMaxIncrementalDelta = 512;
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

struct ClipModel::FileProbeWorker {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<QString> queue;
    bool stopping = false;
    ClipModel* owner = nullptr; // GUI thread only; cleared under mu in ~ClipModel()
};

ClipModel::ClipModel(const ClipStore* store, QObject* parent)
    : QAbstractListModel(parent)
    , m_store(store)
{
    updateNow(QDateTime::currentMSecsSinceEpoch());
}

ClipModel::~ClipModel()
{
    if (m_probeWorker) {
        {
            std::scoped_lock lock(m_probeWorker->mu);
            m_probeWorker->stopping = true;
            m_probeWorker->owner = nullptr;
            m_probeWorker->queue.clear();
        }
        m_probeWorker->cv.notify_one();
    }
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

const ClipModel::FileProbe& ClipModel::probeLocalFile(const QString& path, qint64 clipId) const
{
    if (const auto it = m_fileProbes.find(path); it != m_fileProbes.end()) {
        if (it->stale) {
            it->stale = false;
            queueFileProbe(path, clipId);
        } else if (clipId > 0 && m_pendingProbes.contains(path)) {
            auto& waiters = m_probeWaiters[path];
            if (!waiters.contains(clipId))
                waiters.append(clipId);
        }
        return it.value();
    }
    if (m_fileProbes.size() >= kMaxRowCache)
        m_fileProbes.clear();
    const auto inserted = m_fileProbes.insert(path, FileProbe {});
    queueFileProbe(path, clipId);
    return inserted.value();
}

void ClipModel::queueFileProbe(const QString& path, qint64 clipId) const
{
    if (clipId > 0) {
        auto& waiters = m_probeWaiters[path];
        if (!waiters.contains(clipId))
            waiters.append(clipId);
    }
    if (m_pendingProbes.contains(path))
        return;
    m_pendingProbes.insert(path);
    if (!m_probeWorker) {
        m_probeWorker = std::make_shared<FileProbeWorker>();
        m_probeWorker->owner = const_cast<ClipModel*>(this);
        std::thread([worker = m_probeWorker] {
            try {
                for (;;) {
                    QString next;
                    {
                        std::unique_lock lock(worker->mu);
                        worker->cv.wait(lock, [&] { return worker->stopping || !worker->queue.empty(); });
                        if (worker->stopping)
                            return;
                        // LIFO: probe the most recently visible rows first when scrolling fast over slow drives.
                        next = std::move(worker->queue.back());
                        worker->queue.pop_back();
                    }
                    bool exists = false;
                    bool isDir = false;
                    qint64 size = 0;
                    qint64 modifiedMs = 0;
                    WIN32_FILE_ATTRIBUTE_DATA data {};
                    const std::wstring wide = next.toStdWString();
                    if (::GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data)) {
                        exists = true;
                        isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        size = static_cast<qint64>((static_cast<std::uint64_t>(data.nFileSizeHigh) << 32)
                            | static_cast<std::uint64_t>(data.nFileSizeLow));
                        const std::uint64_t ticks = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32)
                            | static_cast<std::uint64_t>(data.ftLastWriteTime.dwLowDateTime);
                        modifiedMs = static_cast<qint64>(ticks / 10000ULL) - kWinEpochDiffMs;
                    }
                    if (QCoreApplication* app = QCoreApplication::instance()) {
                        QMetaObject::invokeMethod(app, [worker, path = std::move(next), exists, isDir, size, modifiedMs] {
                            ClipModel* owner = nullptr;
                            {
                                std::scoped_lock lock(worker->mu);
                                owner = worker->owner;
                            }
                            if (owner)
                                owner->onFileProbed(path, exists, isDir, size, modifiedMs);
                        }, Qt::QueuedConnection);
                    }
                }
            } catch (...) {
            }
        }).detach();
    }
    QString dropped;
    {
        std::scoped_lock lock(m_probeWorker->mu);
        if (m_probeWorker->queue.size() >= kMaxProbeQueue) {
            dropped = std::move(m_probeWorker->queue.front());
            m_probeWorker->queue.pop_front();
        }
        m_probeWorker->queue.push_back(path);
    }
    if (!dropped.isEmpty()) {
        m_pendingProbes.remove(dropped);
        m_probeWaiters.remove(dropped);
        if (const auto it = m_fileProbes.find(dropped); it != m_fileProbes.end() && !it->ready)
            m_fileProbes.erase(it);
    }
    m_probeWorker->cv.notify_one();
}

void ClipModel::onFileProbed(const QString& path, bool exists, bool isDir, qint64 size, qint64 modifiedMs)
{
    m_pendingProbes.remove(path);
    const QList<qint64> waiters = m_probeWaiters.take(path);
    const auto it = m_fileProbes.find(path);
    const bool unchanged = it != m_fileProbes.end() && it->ready
        && it->exists == exists && it->isDir == isDir && it->size == size && it->modifiedMs == modifiedMs;
    if (it != m_fileProbes.end()) {
        it->exists = exists;
        it->isDir = isDir;
        it->size = size;
        it->modifiedMs = modifiedMs;
        it->ready = true;
        it->stale = false;
    } else {
        if (m_fileProbes.size() >= kMaxRowCache)
            m_fileProbes.clear();
        m_fileProbes.insert(path, FileProbe {exists, isDir, size, modifiedMs, true, false});
    }
    if (unchanged)
        return;
    for (const qint64 id : waiters) {
        m_rowCache.remove(id);
        const int row = rowOf(id);
        if (row >= 0)
            emit dataChanged(index(row), index(row), {IconRole, ImageRole, DetailRole, MissingRole});
    }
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
    const int index = m_storeRows[static_cast<std::size_t>(row)];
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
    static const QHash<int, QByteArray> roles {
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
    return roles;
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
                const bool dir = isLocal(first) && !fileMissing(*c) && probeLocalFile(first, c->id).isDir;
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
                    const FileProbe& probe = probeLocalFile(path, c->id);
                    if (probe.ready && probe.exists && !probe.isDir)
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
        return c->hotkeyText();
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
    const FileProbe& probe = probeLocalFile(files.constFirst(), clip.id);
    return probe.ready && !probe.exists;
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

void ClipModel::setRows(const std::vector<int>& rows, const QString& query, bool reset)
{
    const int before = count();
    const bool queryChanged = query != m_query;
    if (queryChanged) {
        m_query = query;
        m_matcher = ClipMatcher(query);
    }
    updateNow(QDateTime::currentMSecsSinceEpoch());
    m_rowCache.clear();
    const auto& clips = m_store->clips();
    std::vector<qint64> ids;
    ids.reserve(rows.size());
    for (const int row : rows)
        ids.push_back(clips[static_cast<std::size_t>(row)].id);
    const auto resetTo = [&] {
        beginResetModel();
        m_ids = std::move(ids);
        m_storeRows = rows;
        endResetModel();
    };
    // The same entries in the same places (most refreshes: the times, a
    // pasted mark): no sets of a history of tens of thousands (GitHub #609).
    const bool same = ids == m_ids;
    if (same) {
        m_storeRows = rows;
        if (count() > 0) // times, titles (the query), groups
            emit dataChanged(index(0), index(count() - 1));
    } else if (reset && queryChanged && !ids.empty() && !m_ids.empty() && ids.size() != m_ids.size()
        && std::max(ids.size(), m_ids.size()) - std::min(ids.size(), m_ids.size()) <= kMaxIncrementalDelta
        && QGuiApplication::mouseButtons() == Qt::NoButton && persistentIndexList().isEmpty()) {
        // Typing returns to the top. Rebind the common slots and change only
        // the tail, never insert before the current item (#846). Keep a real
        // reset for an active mouse gesture or a persistent index, and for
        // equal-length replacements (ClipboardDisplay needs a structural
        // signal to discard its cached ranges when identities change).
        const int after = static_cast<int>(ids.size());
        if (before < after)
            beginInsertRows({}, before, after - 1);
        else
            beginRemoveRows({}, after, before - 1);
        m_ids = std::move(ids);
        m_storeRows = rows;
        if (before < after)
            endInsertRows();
        else
            endRemoveRows();
        emit dataChanged(index(0), index(std::min(before, after) - 1));
    } else if (reset || m_ids.empty() || ids.empty()) {
        // Explicit list replacement (category/search/order switch) or empty
        // transition: reset in O(1) without allocating large sets or shifting
        // tens of thousands of rows in place (GitHub #846).
        resetTo();
    } else {
        const std::size_t oldSize = m_ids.size();
        const std::size_t newSize = ids.size();
        std::size_t prefix = 0;
        while (prefix < oldSize && prefix < newSize && m_ids[prefix] == ids[prefix])
            ++prefix;
        std::size_t suffix = 0;
        while (prefix + suffix < oldSize && prefix + suffix < newSize
               && m_ids[oldSize - 1 - suffix] == ids[newSize - 1 - suffix])
            ++suffix;
        const std::size_t oldMid = oldSize - prefix - suffix;
        const std::size_t newMid = newSize - prefix - suffix;
        if (oldMid == 0 && newMid <= kMaxIncrementalDelta) {
            // Pure contiguous insertion (e.g. a new entry copied to the top).
            for (std::size_t i = 0; i < prefix; ++i)
                m_storeRows[i] = rows[i];
            for (std::size_t i = 0; i < suffix; ++i)
                m_storeRows[prefix + i] = rows[prefix + newMid + i];
            const int first = static_cast<int>(prefix);
            const int last = static_cast<int>(prefix + newMid - 1);
            beginInsertRows({}, first, last);
            m_ids.insert(m_ids.begin() + static_cast<std::ptrdiff_t>(prefix),
                ids.begin() + static_cast<std::ptrdiff_t>(prefix),
                ids.begin() + static_cast<std::ptrdiff_t>(prefix + newMid));
            m_storeRows.insert(m_storeRows.begin() + static_cast<std::ptrdiff_t>(prefix),
                rows.begin() + static_cast<std::ptrdiff_t>(prefix),
                rows.begin() + static_cast<std::ptrdiff_t>(prefix + newMid));
            endInsertRows();
            if (count() > 0)
                emit dataChanged(index(0), index(count() - 1));
        } else if (newMid == 0 && oldMid <= kMaxIncrementalDelta) {
            // Pure contiguous removal (e.g. one or a few deleted entries).
            for (std::size_t i = 0; i < prefix; ++i)
                m_storeRows[i] = rows[i];
            for (std::size_t i = 0; i < oldMid; ++i)
                m_storeRows[prefix + i] = -1;
            for (std::size_t i = 0; i < suffix; ++i)
                m_storeRows[prefix + oldMid + i] = rows[prefix + i];
            const int first = static_cast<int>(prefix);
            const int last = static_cast<int>(prefix + oldMid - 1);
            beginRemoveRows({}, first, last);
            m_ids.erase(m_ids.begin() + static_cast<std::ptrdiff_t>(prefix),
                m_ids.begin() + static_cast<std::ptrdiff_t>(prefix + oldMid));
            m_storeRows.erase(m_storeRows.begin() + static_cast<std::ptrdiff_t>(prefix),
                m_storeRows.begin() + static_cast<std::ptrdiff_t>(prefix + oldMid));
            endRemoveRows();
            if (count() > 0)
                emit dataChanged(index(0), index(count() - 1));
        } else if (oldMid == newMid && moveOne(ids, rows)) {
            // One entry moved (dragged, pasted to the top): the others stay put
            // with their delegates; the view slides it there.
            emit dataChanged(index(0), index(count() - 1));
        } else {
            // General diff confined to the trimmed middle slice. Fall back to a
            // single modelReset if order changed or the diff is too large/fragmented.
            const auto oldBegin = m_ids.begin() + static_cast<std::ptrdiff_t>(prefix);
            const auto oldEnd = oldBegin + static_cast<std::ptrdiff_t>(oldMid);
            const auto newBegin = ids.begin() + static_cast<std::ptrdiff_t>(prefix);
            const auto newEnd = newBegin + static_cast<std::ptrdiff_t>(newMid);
            const QSet<qint64> wanted(newBegin, newEnd);
            const QSet<qint64> had(oldBegin, oldEnd);
            std::vector<qint64> keptBefore;
            std::vector<qint64> keptAfter;
            keptBefore.reserve(std::min(oldMid, newMid));
            keptAfter.reserve(std::min(oldMid, newMid));
            std::copy_if(oldBegin, oldEnd, std::back_inserter(keptBefore), [&](qint64 id) { return wanted.contains(id); });
            std::copy_if(newBegin, newEnd, std::back_inserter(keptAfter), [&](qint64 id) { return had.contains(id); });
            const std::size_t changedRows = (oldMid - keptBefore.size()) + (newMid - keptAfter.size());
            int runs = 0;
            bool inRun = false;
            for (std::size_t i = 0; i < oldMid; ++i) {
                const bool gone = !wanted.contains(m_ids[prefix + i]);
                if (gone && !inRun)
                    ++runs;
                inRun = gone;
            }
            inRun = false;
            for (std::size_t i = 0; i < newMid; ++i) {
                const bool added = !had.contains(ids[prefix + i]);
                if (added && !inRun)
                    ++runs;
                inRun = added;
            }
            if (keptBefore != keptAfter || runs > kMaxIncrementalRuns || changedRows > kMaxIncrementalDelta) {
                resetTo();
            } else {
                QHash<qint64, int> midRowOf;
                midRowOf.reserve(static_cast<qsizetype>(newMid));
                for (std::size_t i = 0; i < newMid; ++i)
                    midRowOf.insert(ids[prefix + i], rows[prefix + i]);
                for (std::size_t i = 0; i < prefix; ++i)
                    m_storeRows[i] = rows[i];
                for (std::size_t i = 0; i < oldMid; ++i)
                    m_storeRows[prefix + i] = midRowOf.value(m_ids[prefix + i], -1);
                for (std::size_t i = 0; i < suffix; ++i)
                    m_storeRows[prefix + oldMid + i] = rows[prefix + newMid + i];
                const int midLast = static_cast<int>(prefix + oldMid) - 1;
                const int midFirst = static_cast<int>(prefix);
                for (int row = midLast; row >= midFirst;) {
                    if (wanted.contains(m_ids[static_cast<std::size_t>(row)])) {
                        --row;
                        continue;
                    }
                    int start = row;
                    while (start > midFirst && !wanted.contains(m_ids[static_cast<std::size_t>(start - 1)]))
                        --start;
                    beginRemoveRows({}, start, row);
                    m_ids.erase(m_ids.begin() + start, m_ids.begin() + row + 1);
                    m_storeRows.erase(m_storeRows.begin() + start, m_storeRows.begin() + row + 1);
                    endRemoveRows();
                    row = start - 1;
                }
                const std::size_t newMidEnd = prefix + newMid;
                for (std::size_t row = prefix; row < newMidEnd;) {
                    if (row < m_ids.size() && m_ids[row] == ids[row]) {
                        ++row;
                        continue;
                    }
                    std::size_t end = row;
                    while (end + 1 < newMidEnd && (row >= m_ids.size() || m_ids[row] != ids[end + 1]))
                        ++end;
                    const int first = static_cast<int>(row);
                    const int last = static_cast<int>(end);
                    beginInsertRows({}, first, last);
                    m_ids.insert(m_ids.begin() + first, ids.begin() + first, ids.begin() + last + 1);
                    m_storeRows.insert(m_storeRows.begin() + first, rows.begin() + first, rows.begin() + last + 1);
                    endInsertRows();
                    row = end + 1;
                }
                if (count() > 0) // times, titles (the query), groups
                    emit dataChanged(index(0), index(count() - 1));
            }
        }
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

bool ClipModel::moveOne(const std::vector<qint64>& ids, const std::vector<int>& rows)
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
    if (i >= j)
        return false;
    const auto from = m_ids.begin() + i;
    const auto to = m_ids.begin() + j;
    if (*from == ids[static_cast<std::size_t>(j)] && std::equal(from + 1, to + 1, ids.begin() + i)) {
        // The one at i went down to j. Align m_storeRows with the pre-move m_ids
        // before beginMoveRows in case a view reads data() during rowsAboutToBeMoved.
        m_storeRows = rows;
        std::rotate(m_storeRows.begin() + i, m_storeRows.begin() + j, m_storeRows.begin() + j + 1);
        if (!beginMoveRows({}, static_cast<int>(i), static_cast<int>(i), {}, static_cast<int>(j) + 1))
            return false;
        std::rotate(from, from + 1, to + 1);
        std::rotate(m_storeRows.begin() + i, m_storeRows.begin() + i + 1, m_storeRows.begin() + j + 1);
    } else if (*to == ids[static_cast<std::size_t>(i)] && std::equal(from, to, ids.begin() + i + 1)) {
        // The one at j came up to i.
        m_storeRows = rows;
        std::rotate(m_storeRows.begin() + i, m_storeRows.begin() + i + 1, m_storeRows.begin() + j + 1);
        if (!beginMoveRows({}, static_cast<int>(j), static_cast<int>(j), {}, static_cast<int>(i)))
            return false;
        std::rotate(from, to, to + 1);
        std::rotate(m_storeRows.begin() + i, m_storeRows.begin() + j, m_storeRows.begin() + j + 1);
    } else {
        return false;
    }
    endMoveRows();
    return true;
}

void ClipModel::invalidateFileProbes()
{
    for (auto it = m_fileProbes.begin(); it != m_fileProbes.end(); ++it) {
        if (it->ready)
            it->stale = true;
    }
}

void ClipModel::refreshTimes()
{
    updateNow(QDateTime::currentMSecsSinceEpoch());
    invalidateFileProbes();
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
    // Every id occurs once in the list. Only the previous picks can
    // overlap the range, never the rows just appended. Avoid allocating a
    // hash for ordinary small selections or a Shift selection from scratch.
    const qsizetype previous = m_selected.size();
    const int length = std::abs(to - from) + 1;
    QSet<qint64> picked;
    if (previous > 16 && length > 1)
        picked = QSet<qint64>(m_selected.cbegin(), m_selected.cend());
    if (previous == 0)
        m_selected.reserve(length);
    const int step = from <= to ? 1 : -1;
    const auto alreadyPicked = [&](qint64 id) {
        if (!picked.isEmpty())
            return picked.contains(id);
        const auto end = m_selected.cbegin() + previous;
        return std::find(m_selected.cbegin(), end, id) != end;
    };
    for (int row = from;; row += step) {
        const qint64 id = idAt(row);
        if (previous == 0 || !alreadyPicked(id))
            m_selected.append(id);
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
    // In 全部 (`grouped == false`), Ctrl+A never selects pinned or grouped
    // entries; deleting a whole group belongs inside that group's tab (or its
    // tab menu).
    const std::vector<qint64> ids = listedIds(grouped);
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
    if (m_selected.isEmpty() || m_selected.size() > count())
        return 0;
    qsizetype picked = 0;
    int kept = 0;
    for (const qint64 id : m_ids) {
        const Clip* clip = m_store->clip(id);
        if (!clip)
            continue;
        if (clip->group != 0)
            ++kept;
        else if (picked >= m_selected.size() || m_selected[picked++] != id)
            return 0;
    }
    return picked == m_selected.size() ? kept : 0;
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
