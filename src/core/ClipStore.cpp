#include "ClipStore.h"

#include "LinkPage.h"
#include "MarkPlace.h"
#include "SecretText.h"
#include "Pinyin.h"
#include "WebShortcut.h"
#include "Wtf8.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

#include <algorithm>
#include <array>
#include <compare>
#include <condition_variable>
#include <deque>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <ranges>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

QString clipImageExtension(ClipImageFormat format)
{
    switch (format) {
    case ClipImageFormat::Gif: return u"gif"_s;
    case ClipImageFormat::Jpeg: return u"jpg"_s;
    default: return u"png"_s;
    }
}

namespace {

constexpr qint64 kDayMs = 24ll * 60 * 60 * 1000;
constexpr int kMaskedSecret = 2; // the masked column: 1 kept from view by hand, 2 as a key found (Clip::secret)
constexpr qsizetype kPinyinChars = 4096; // pinyin is for words near the start: searching it further costs too much
constexpr quint32 kFormatsMagic = 0x57534631; // "WSF1": packClipFormats()

QString limitedText(const QString& text, qsizetype units)
{
    if (units > 0 && text.size() > units && text.at(units - 1).isHighSurrogate())
        --units;
    return text.left(units);
}

QString unquoted(QString line)
{
    line = line.trimmed();
    if (line.size() >= 2 && line.startsWith(u'"') && line.endsWith(u'"'))
        line = line.mid(1, line.size() - 2);
    return line;
}

// NULL in the database for nothing (the formats an entry does not have).
QVariant blob(const QByteArray& bytes)
{
    return bytes.isEmpty() ? QVariant(QMetaType::fromType<QByteArray>()) : QVariant(bytes);
}

// Text never NULL: an empty QString may be a null one, which binds as NULL.
QString text(const QString& s)
{
    return s.isNull() ? QString(u""_s) : s;
}

bool run(QSqlQuery& query, const char* what)
{
    if (query.exec())
        return true;
    qWarning().noquote() << "Clipboard history:" << what << "failed:" << query.lastError().text();
    return false;
}

bool run(QSqlDatabase& db, const QString& sql)
{
    QSqlQuery query(db);
    if (query.exec(sql))
        return true;
    qWarning().noquote() << "Clipboard history:" << sql.left(60) << "failed:" << query.lastError().text();
    return false;
}

// Removed entries leave their pages free inside the file, which never gets
// smaller by itself (one big copy, pruned later, left 29 MB of free pages
// around 0.4 MB of history), and what was removed stays in them. With
// auto_vacuum=FULL every commit gives them back. A file made before is
// turned into one once, by VACUUM (it copies what is in use: small).
// (Not INCREMENTAL: its pragma frees one page per step, and Qt steps once
// through a statement without columns.)
void reclaimSpace(QSqlDatabase& db)
{
    QSqlQuery mode(db);
    if (!mode.exec(u"PRAGMA auto_vacuum"_s) || !mode.next() || mode.value(0).toInt() == 1)
        return;
    mode.finish();
    if (run(db, u"PRAGMA auto_vacuum=FULL"_s))
        run(db, u"VACUUM"_s);
}

} // namespace

ClipKind kindOfText(const QString& text)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || t.size() > 8192)
        return ClipKind::Text;
    static const QRegularExpression link(uR"(^(?:(?:https?|ftp)://|www\.[^\s./]+\.)\S+$)"_s,
        QRegularExpression::CaseInsensitiveOption);
    if (!t.contains(u'\n') && link.match(t).hasMatch())
        return ClipKind::Link;
    // "C:\dir\file", "\\server\share\x", also quoted as Explorer's "Copy as path" puts it.
    static const QRegularExpression path(uR"(^(?:[A-Za-z]:[\\/]|\\\\[^\\/\s]+[\\/])[^"<>|?*\t]*$)"_s);
    const QStringList lines = t.split(u'\n', Qt::SkipEmptyParts);
    if (lines.size() > 100)
        return ClipKind::Text;
    for (const QString& line : lines) {
        const QString p = unquoted(line);
        if (p.size() > 1024 || !path.match(p).hasMatch())
            return ClipKind::Text;
    }
    return ClipKind::Path;
}

QString searchFillOf(const QString& copied)
{
    const QString words = copied.trimmed();
    if (words.contains(u'\n') || words.contains(u'\r'))
        return {};
    return words.size() <= kSearchFillLength || typedWebAddress(words) ? words : QString();
}

QString normalizePastedQuery(const QString& text)
{
    if (!text.contains(u'\n') && !text.contains(u'\r'))
        return text;
    qsizetype start = 0;
    qsizetype end = text.size();
    while (start < end && (text[start] == u'\r' || text[start] == u'\n'))
        ++start;
    while (end > start && (text[end - 1] == u'\r' || text[end - 1] == u'\n'))
        --end;
    if (start >= end)
        return {};
    QString out;
    out.reserve(end - start);
    for (qsizetype i = start; i < end;) {
        if (text[i] == u'\r' || text[i] == u'\n') {
            while (i < end && (text[i] == u'\r' || text[i] == u'\n'))
                ++i;
            const bool spaceBefore = !out.isEmpty() && out.back() == u' ';
            const bool spaceAfter = i < end && text[i] == u' ';
            if (spaceBefore && spaceAfter) {
                while (i < end && text[i] == u' ')
                    ++i;
            } else if (!spaceBefore && !spaceAfter) {
                out.append(u' ');
            }
        } else {
            out.append(text[i++]);
        }
    }
    return out;
}

QByteArray clipHash(ClipKind kind, const QString& text)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    const char tag = static_cast<char>(kind == ClipKind::Files ? 'f' : 't'); // a path as text and as a file differ
    hash.addData(QByteArrayView(&tag, 1));
    hash.addData(QByteArrayView(reinterpret_cast<const char*>(text.utf16()), text.size() * 2));
    return hash.result();
}

namespace {

// Whether RTF has the control word `word` ("\pict"), not merely one that
// starts with it ("\pictscaled" is no "\pict"; "\mmathPr" is no "\mmath").
bool hasControlWord(QByteArrayView rtf, QByteArrayView word)
{
    for (qsizetype at = rtf.indexOf(word); at >= 0; at = rtf.indexOf(word, at + 1)) {
        const qsizetype next = at + word.size();
        const char c = next < rtf.size() ? static_cast<char>(rtf[next] | 0x20) : '\0';
        if (c < 'a' || c > 'z')
            return true;
    }
    return false;
}

// Entries that can have a look (Clip::look): text, links and paths.
bool hasLook(ClipKind kind)
{
    return kind != ClipKind::Image && kind != ClipKind::Files;
}

// The look column: 0 none, 1 how a text looked (GitHub #367), 1 + a
// ClipFormula for a formula drawn (#514; an older Win顺 takes it as 1).
int lookColumn(bool look, ClipFormula formula)
{
    return look ? 1 + static_cast<int>(formula) : 0;
}

ClipFormula formulaOfLook(int column)
{
    return column >= 2 && column <= 1 + static_cast<int>(ClipFormula::Typst) ? static_cast<ClipFormula>(column - 1)
                                                                              : ClipFormula::None;
}

} // namespace

bool formattedHasPictures(QByteArrayView rtf, QByteArrayView html)
{
    // RTF: a picture (WPS's formula, the picture Word keeps beside its math
    // for readers without it, any other), or Word's math itself. HTML, as
    // WPS and Word write it: an <img>, or Word's math in a conditional comment.
    return hasControlWord(rtf, "\\pict") || hasControlWord(rtf, "\\mmath")
        || html.contains("<img") || html.contains("<IMG") || html.contains("msEquation");
}

QByteArray packClipFormats(const QList<ClipFormat>& formats)
{
    if (formats.isEmpty())
        return {};
    QByteArray packed;
    QDataStream out(&packed, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << kFormatsMagic << static_cast<qint32>(formats.size());
    for (const ClipFormat& format : formats)
        out << format.name << format.data;
    return packed;
}

QList<ClipFormat> unpackClipFormats(const QByteArray& packed)
{
    QDataStream in(packed);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    qint32 count = 0;
    in >> magic >> count;
    if (magic != kFormatsMagic || count < 0)
        return {};
    QList<ClipFormat> formats;
    for (qint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        ClipFormat format;
        in >> format.name >> format.data;
        formats.append(std::move(format));
    }
    if (in.status() != QDataStream::Ok)
        return {};
    return formats;
}

bool Clip::picturesOnly() const
{
    // The search's own 图片 (Settings' built-in kinds of file), so the two
    // agree on what a picture is.
    static const QSet<QString> kPictures {u"jpg"_s, u"jpeg"_s, u"jfif"_s, u"png"_s, u"gif"_s, u"bmp"_s, u"webp"_s,
        u"heic"_s, u"heif"_s, u"avif"_s, u"tif"_s, u"tiff"_s, u"ico"_s, u"svg"_s, u"psd"_s, u"ai"_s, u"raw"_s, u"cr2"_s,
        u"cr3"_s, u"nef"_s, u"arw"_s, u"dng"_s, u"orf"_s, u"rw2"_s};
    if (kind != ClipKind::Files)
        return false;
    const QStringList paths = files();
    return !paths.isEmpty() && std::ranges::all_of(paths, [](const QString& path) {
        const qsizetype dot = path.lastIndexOf(u'.');
        return dot > path.lastIndexOf(u'\\') + 1 && kPictures.contains(path.sliced(dot + 1).toLower());
    });
}

QStringList Clip::files() const
{
    if (kind != ClipKind::Files && kind != ClipKind::Path)
        return {};
    QStringList paths;
    for (const QString& line : text.split(u'\n', Qt::SkipEmptyParts)) {
        const QString p = unquoted(line);
        if (!p.isEmpty())
            paths.append(QDir::toNativeSeparators(p));
    }
    return paths;
}

// --- ClipMatcher ------------------------------------------------------------

namespace {

QString joinedSource(QStringView source)
{
    return source.toString().remove(u' ').remove(QChar(0x3000));
}

bool hasSourceSpace(QStringView source)
{
    return source.contains(u' ') || source.contains(QChar(0x3000));
}

bool sameSourceWord(QStringView source, QStringView word)
{
    if (source.size() == word.size())
        return source.compare(word, Qt::CaseInsensitive) == 0;
    return source.size() > word.size() && hasSourceSpace(source)
        && joinedSource(source).compare(word, Qt::CaseInsensitive) == 0;
}

} // namespace

ClipMatcher::ClipMatcher(const QString& query, std::span<const Clip> history)
{
    QString spaced = query;
    spaced.replace(QChar(0x3000), u' '); // the full-width space of Chinese input
    for (const QString& word : spaced.split(u' ', Qt::SkipEmptyParts)) {
        const bool source = word.startsWith(u'@');
        m_namesSource = m_namesSource || source;
        if (word.size() == 1 && source) // no program named yet: any
            continue;
        Term term {source ? word.mid(1) : word, std::nullopt};
        const std::string folded = term.text.toLower().toStdString();
        if (pinyin::isPinyinTerm(folded)) {
            term.pinyin.emplace(folded);
            // Pinyin covers ASCII literals too. Overlap enough to catch
            // a word crossing the boundary. Qt also folds ſ to s and K to k,
            // so keep its full search for those letters.
            if (folded.find_first_of("ks") == std::string::npos)
                term.literalFrom = kPinyinChars - term.text.size() + 1;
        } else if (std::ranges::all_of(term.text, [](QChar c) { return pinyin::isHan(c.unicode()); })) {
            term.literalCase = Qt::CaseSensitive; // Han has no case
        }
        (source ? m_sourceTerms : m_terms).append(std::move(term));
    }
    // The source picker marks a complete word as selected. Resolve it before
    // filtering by category or content so "@微信 工作" cannot find 企业微信.
    if (m_sourceTerms.size() == 1) {
        m_exactSource = std::ranges::any_of(history, [&](const Clip& clip) {
            return sameSourceWord(clip.source, m_sourceTerms.front().text);
        });
    }
}

std::optional<pinyin::Span> ClipMatcher::Term::findPinyin(QStringView value) const
{
    return pinyin ? pinyin->findUtf16(value.left(kPinyinChars)) : std::nullopt;
}

bool ClipMatcher::Term::matches(QStringView value) const
{
    if (findPinyin(value))
        return true;
    return value.size() >= literalFrom + text.size() && value.indexOf(text, literalFrom, literalCase) >= 0;
}

bool ClipMatcher::matchesSource(QStringView source) const
{
    if (m_sourceTerms.isEmpty())
        return true;
    if (m_exactSource)
        return sameSourceWord(source, m_sourceTerms.front().text);
    QString joined; // the name without its spaces, made when a term is not in the name as it is
    return std::ranges::all_of(m_sourceTerms, [&](const Term& term) {
        if (term.matches(source))
            return true;
        if (joined.isEmpty()) {
            if (!hasSourceSpace(source))
                return false;
            joined = joinedSource(source);
        }
        return term.matches(joined);
    });
}

bool ClipMatcher::matches(const Clip& clip, bool linkTitles) const
{
    if (!matchesSource(clip.source))
        return false;
    const QString& text = clip.searchText(); // a picture: the words in it
    const bool titled = linkTitles && !clip.title.isEmpty();
    for (const Term& term : m_terms) { // each in the entry, or in the user's note for it (GitHub #267)
        // One kept from view: not by what it says (a row found would tell).
        // A link also by its page's title (GitHub #573), which its row shows.
        if ((clip.masked || !(term.matches(text) || (titled && term.matches(clip.title))))
            && (clip.note.isEmpty() || !term.matches(clip.note)))
            return false;
    }
    return true;
}

bool ClipMatcher::matchesNote(const Clip& clip) const
{
    if (m_terms.isEmpty() || clip.note.isEmpty())
        return false;
    return std::ranges::any_of(m_terms, [&](const Term& term) { return term.matches(clip.note); });
}

std::vector<ClipSource> clipSources(const std::vector<Clip>& clips)
{
    std::vector<ClipSource> sources;
    QHash<QString, std::size_t> at; // by the name in lower case
    for (const Clip& clip : clips) {
        if (clip.source.isEmpty())
            continue;
        const QString key = clip.source.toLower();
        auto found = at.constFind(key);
        if (found == at.cend()) {
            found = at.insert(key, sources.size());
            sources.push_back({clip.source, clip.sourcePath, 0});
        }
        ClipSource& source = sources[*found];
        ++source.count;
        if (source.path.isEmpty())
            source.path = clip.sourcePath;
    }
    return sources;
}

QString clipSourceWord(QStringView name)
{
    return u'@' + joinedSource(name);
}

QList<std::pair<qsizetype, qsizetype>> ClipMatcher::spans(QStringView text) const
{
    // The longest word first, so a short one does not take its place.
    std::vector<const Term*> order;
    order.reserve(static_cast<std::size_t>(m_terms.size()));
    for (const Term& term : m_terms)
        order.push_back(&term);
    std::ranges::stable_sort(order, std::ranges::greater {}, [](const Term* term) { return term->text.size(); });
    QList<std::pair<qsizetype, qsizetype>> spans;
    for (const Term* term : order) {
        const qsizetype start = placeToMark(text, term->text, spans);
        if (start >= 0)
            spans.append({start, term->text.size()});
        else if (const auto span = term->findPinyin(text))
            spans.append({static_cast<qsizetype>(span->start), static_cast<qsizetype>(span->length)});
    }
    std::ranges::sort(spans);
    return spans;
}

ClipBundle bundle(std::span<const Clip* const> clips, const std::function<QString(const Clip&)>& wholeText,
    QStringView separator)
{
    ClipBundle result;
    bool allFiles = true;
    int joined = 0;
    for (const Clip* clip : clips) {
        if (clip->kind == ClipKind::Image) {
            ++result.skippedImages;
            continue;
        }
        ++joined;
        allFiles = allFiles && clip->kind == ClipKind::Files;
    }
    if (joined == 0)
        return result;
    if (allFiles) {
        for (const Clip* clip : clips) {
            if (clip->kind != ClipKind::Files)
                continue;
            for (const QString& file : clip->files()) {
                if (!result.files.contains(file, Qt::CaseInsensitive))
                    result.files.append(file);
            }
        }
        return result;
    }
    QStringList parts;
    for (const Clip* clip : clips) {
        if (clip->kind == ClipKind::Image)
            continue;
        parts.append(clip->kind == ClipKind::Files ? clip->files().join(u"\r\n"_s) : wholeText(*clip));
    }
    result.text = parts.join(separator);
    return result;
}

// --- ClipStore::Writer ------------------------------------------------------

// The thread with the database: tasks one after another, in the order they
// were queued, on a connection of its own (one of Qt's can only be used on
// the thread that made it). Going, it still does what is queued.
class ClipStore::Writer {
public:
    using Task = std::function<void(QSqlDatabase&)>;

    explicit Writer(QString connection)
        : m_connection(std::move(connection))
        , m_thread([this](std::stop_token stop) { work(stop); })
    {
    }

    void post(Task task)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_tasks.push_back(std::move(task));
        }
        m_wake.notify_one();
    }

    // fn(db) once what was queued before it is done; waits for it.
    template <typename Fn>
    std::invoke_result_t<Fn&, QSqlDatabase&> call(Fn&& fn)
    {
        using Result = std::invoke_result_t<Fn&, QSqlDatabase&>;
        auto promise = std::make_shared<std::promise<Result>>();
        std::future<Result> result = promise->get_future();
        post([&fn, promise](QSqlDatabase& db) {
            if constexpr (std::is_void_v<Result>) {
                fn(db);
                promise->set_value();
            } else {
                promise->set_value(fn(db));
            }
        });
        return result.get();
    }

private:
    void work(const std::stop_token& stop)
    {
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, m_connection);
            for (;;) {
                Task task;
                {
                    std::unique_lock lock(m_mutex);
                    if (!m_wake.wait(lock, stop, [this] { return !m_tasks.empty(); }))
                        break; // asked to stop, and nothing left to do
                    task = std::move(m_tasks.front());
                    m_tasks.pop_front();
                }
                task(db);
            }
            db.close();
        } // no handle left when the connection goes
        QSqlDatabase::removeDatabase(m_connection);
    }

    const QString m_connection;
    std::mutex m_mutex;
    std::condition_variable_any m_wake;
    std::deque<Task> m_tasks;
    std::jthread m_thread; // last: started once the rest is there, stopped and joined before it goes
};

// --- ClipStore --------------------------------------------------------------

// Long SQL in the lambdas below has u"" on every piece: in a lambda, MSVC
// takes u"a" "b"_s for a narrow literal and finds no _s for it (C3688).

ClipStore::ClipStore(QString folder)
    : m_folder(std::move(folder))
    , m_connection(u"clipboard-%1"_s.arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

ClipStore::~ClipStore() = default; // m_writer first (declared last): what is queued is written

bool ClipStore::open(qint64 now)
{
    if (m_open)
        return true;
    if (!m_context)
        m_context = std::make_unique<QObject>();
    if (!m_writer)
        m_writer = std::make_unique<Writer>(m_connection);
    QDir().mkpath(m_folder + u"/images"_s);
    QDir().mkpath(m_folder + u"/projects"_s);
    struct Loaded {
        bool ok = false;
        std::vector<ClipGroup> groups;
        std::vector<Clip> clips;
        qint64 lastId = 0; // the highest ever given, removed or not
    };
    Loaded loaded = m_writer->call([this](QSqlDatabase& db) {
        Loaded loaded;
        db.setDatabaseName(m_folder + u"/clipboard.db"_s);
        if (!db.open()) {
            qWarning().noquote() << "Clipboard history: cannot open the database:" << db.lastError().text();
            return loaded;
        }
        // A new file gives back its free pages from the start (see
        // reclaimSpace; for one with tables already this only takes effect
        // with a VACUUM).
        run(db, u"PRAGMA auto_vacuum=FULL"_s);
        // WAL: a write is an append, and without a sync on every commit (the
        // history is not worth slowing a copy down for). After a big write
        // the log is cut back to 1 MB at the next checkpoint.
        run(db, u"PRAGMA journal_mode=WAL"_s);
        run(db, u"PRAGMA synchronous=NORMAL"_s);
        run(db, u"PRAGMA journal_size_limit=1048576"_s);
        // AUTOINCREMENT: the ids given out here (explicitly) go on from the
        // highest there ever was, a removed one's too.
        const bool created = run(db,
                                 u"CREATE TABLE IF NOT EXISTS clips ("
                                 u"id INTEGER PRIMARY KEY AUTOINCREMENT, kind INTEGER NOT NULL, "
                                 u"text TEXT NOT NULL DEFAULT '', length INTEGER NOT NULL DEFAULT 0, html BLOB, rtf BLOB, "
                                 u"hash BLOB NOT NULL, created INTEGER NOT NULL, used INTEGER NOT NULL, "
                                 u"source TEXT NOT NULL DEFAULT '', sourcePath TEXT NOT NULL DEFAULT '', "
                                 u"groupId INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 0, "
                                 u"height INTEGER NOT NULL DEFAULT 0, bytes INTEGER NOT NULL DEFAULT 0)"_s)
            && run(db, u"CREATE TABLE IF NOT EXISTS groups (id INTEGER PRIMARY KEY, name TEXT NOT NULL, position INTEGER NOT NULL)"_s)
            && run(db, u"CREATE TABLE IF NOT EXISTS state (key TEXT PRIMARY KEY, value TEXT NOT NULL)"_s)
            && run(db, u"INSERT OR IGNORE INTO groups (id, name, position) VALUES (1, '', 0)"_s);
        if (!created)
            return loaded;
        // The words in pictures (NULL: not read yet), since GitHub #9: added
        // to a history from before.
        bool hasOcr = false;
        bool hasRank = false;
        bool hasScreenshot = false;
        bool hasProject = false;
        bool hasFormats = false;
        bool hasImageFormat = false;
        bool hasAnimated = false;
        bool hasPasted = false;
        bool hasNote = false;
        bool hasNoteColor = false;
        bool hasMasked = false;
        bool hasLookColumn = false;
        bool hasHotkey = false;
        bool hasTitle = false;
        QSqlQuery columns(db);
        columns.prepare(u"PRAGMA table_info(clips)"_s);
        if (!run(columns, "Reading the columns"))
            return loaded;
        while (columns.next()) {
            hasOcr = hasOcr || columns.value(1).toString() == u"ocr"_s;
            hasRank = hasRank || columns.value(1).toString() == u"rank"_s;
            hasScreenshot = hasScreenshot || columns.value(1).toString() == u"screenshot"_s;
            hasProject = hasProject || columns.value(1).toString() == u"project"_s;
            hasFormats = hasFormats || columns.value(1).toString() == u"formats"_s;
            hasImageFormat = hasImageFormat || columns.value(1).toString() == u"imageFormat"_s;
            hasAnimated = hasAnimated || columns.value(1).toString() == u"animated"_s;
            hasPasted = hasPasted || columns.value(1).toString() == u"pasted"_s;
            hasNote = hasNote || columns.value(1).toString() == u"note"_s;
            hasNoteColor = hasNoteColor || columns.value(1).toString() == u"noteColor"_s;
            hasMasked = hasMasked || columns.value(1).toString() == u"masked"_s;
            hasLookColumn = hasLookColumn || columns.value(1).toString() == u"look"_s;
            hasHotkey = hasHotkey || columns.value(1).toString() == u"hotkey"_s;
            hasTitle = hasTitle || columns.value(1).toString() == u"title"_s;
        }
        columns.finish();
        if (!hasOcr && !run(db, u"ALTER TABLE clips ADD COLUMN ocr TEXT"_s))
            return loaded;
        // A group's own order: added to a history from before, in the order
        // its entries were listed then (newest first).
        if (!hasRank
            && !(run(db, u"ALTER TABLE clips ADD COLUMN rank INTEGER NOT NULL DEFAULT 0"_s)
                 && run(db, u"UPDATE clips SET rank = -used WHERE groupId != 0"_s)))
            return loaded;
        // Pictures Win顺's screen capture took (the screenshot history):
        // added to a history from before; the captures already in it were
        // marked by their source alone, in either language (stage 2 of the
        // capture, 2026-10-19), with Win顺 as the program.
        if (!hasScreenshot
            && !(run(db, u"ALTER TABLE clips ADD COLUMN screenshot INTEGER NOT NULL DEFAULT 0"_s)
                 && run(db, u"UPDATE clips SET screenshot = 1 WHERE kind = 4 "
                            u"AND source IN ('Win顺 截图', 'WinShun screenshot') "
                            u"AND lower(sourcePath) LIKE '%winshun.exe'"_s)))
            return loaded;
        // An annotated picture's editable form is a file (projects\<id>.wsedit);
        // the column says whether the entry has one.
        if (!hasProject && !run(db, u"ALTER TABLE clips ADD COLUMN project INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;
        // An equation's or an embedded object's own formats (packClipFormats;
        // NULL: none), since GitHub #58.
        if (!hasFormats && !run(db, u"ALTER TABLE clips ADD COLUMN formats BLOB"_s))
            return loaded;
        // Old histories contain PNGs only; no files need to be rewritten.
        if (!hasImageFormat && !run(db, u"ALTER TABLE clips ADD COLUMN imageFormat INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;
        if (!hasAnimated && !run(db, u"ALTER TABLE clips ADD COLUMN animated INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;
        // When it was last pasted from the list (0: never), GitHub #122. An
        // older Win顺 ignores the column: its queries name their columns.
        if (!hasPasted && !run(db, u"ALTER TABLE clips ADD COLUMN pasted INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;

        QSqlQuery groups(db);
        if (!hasNote && !run(db, u"ALTER TABLE clips ADD COLUMN note TEXT NOT NULL DEFAULT ''"_s))
            return loaded;
        // The note's colour (Clip::noteColor, GitHub #398); 0 none.
        if (!hasNoteColor && !run(db, u"ALTER TABLE clips ADD COLUMN noteColor INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;
        if (!hasMasked && !run(db, u"ALTER TABLE clips ADD COLUMN masked INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;
        // A text's picture of how it looked (Clip::look, GitHub #367): a PNG
        // where a picture's is, gone with its entry as a picture's is.
        if (!hasLookColumn && !run(db, u"ALTER TABLE clips ADD COLUMN look INTEGER NOT NULL DEFAULT 0"_s))
            return loaded;
        // An entry's own shortcut (Clip::hotkey); '' none.
        if (!hasHotkey && !run(db, u"ALTER TABLE clips ADD COLUMN hotkey TEXT NOT NULL DEFAULT ''"_s))
            return loaded;
        // A link's page (Clip::title, Clip::summary, GitHub #573); '' not known.
        if (!hasTitle
            && !(run(db, u"ALTER TABLE clips ADD COLUMN title TEXT NOT NULL DEFAULT ''"_s)
                 && run(db, u"ALTER TABLE clips ADD COLUMN summary TEXT NOT NULL DEFAULT ''"_s)))
            return loaded;
        groups.prepare(u"SELECT id, name FROM groups ORDER BY position, id"_s);
        if (!run(groups, "Reading the groups"))
            return loaded;
        while (groups.next())
            loaded.groups.push_back({groups.value(0).toLongLong(), groups.value(1).toString()});

        QSqlQuery clips(db);
        clips.setForwardOnly(true);
        clips.prepare(u"SELECT id, kind, substr(text, 1, %1), length, hash, created, used, source, sourcePath, groupId, "
                      u"width, height, bytes, html IS NOT NULL, rtf IS NOT NULL, ocr, rank, screenshot, project, "
                      u"formats IS NOT NULL, imageFormat, animated, pasted, note, masked, look, noteColor, hotkey, "
                      u"title, summary "
                      u"FROM clips ORDER BY used DESC, id DESC"_s
                .arg(kTextInMemory));
        if (!run(clips, "Reading the history"))
            return loaded;
        while (clips.next()) {
            Clip clip;
            clip.id = clips.value(0).toLongLong();
            clip.kind = static_cast<ClipKind>(std::clamp(clips.value(1).toInt(), 0, static_cast<int>(ClipKind::Image)));
            // SQLite substr counts code points. Apply the same UTF-16
            // limit as a new copy even when the text contains emoji.
            clip.text = limitedText(clips.value(2).toString(), kTextInMemory);
            clip.textLength = clips.value(3).toLongLong();
            clip.hash = clips.value(4).toByteArray();
            clip.created = clips.value(5).toLongLong();
            clip.used = clips.value(6).toLongLong();
            clip.source = clips.value(7).toString();
            clip.sourcePath = clips.value(8).toString();
            clip.group = clips.value(9).toLongLong();
            clip.width = clips.value(10).toInt();
            clip.height = clips.value(11).toInt();
            clip.bytes = clips.value(12).toLongLong();
            clip.html = clips.value(13).toBool();
            clip.rtf = clips.value(14).toBool();
            clip.read = !clips.value(15).isNull();
            clip.ocr = clips.value(15).toString();
            clip.rank = clips.value(16).toLongLong();
            clip.screenshot = clip.kind == ClipKind::Image && clips.value(17).toInt() != 0;
            clip.project = clip.kind == ClipKind::Image && clips.value(18).toInt() != 0;
            clip.formats = clip.kind != ClipKind::Files && clips.value(19).toBool();
            clip.imageFormat = static_cast<ClipImageFormat>(std::clamp(clips.value(20).toInt(), 0, 2));
            clip.animated = clip.kind == ClipKind::Image && clips.value(21).toBool();
            clip.pasted = clips.value(22).toLongLong();
            clip.note = clips.value(23).toString();
            clip.masked = clips.value(24).toInt() != 0;
            clip.secret = clips.value(24).toInt() == kMaskedSecret;
            clip.look = hasLook(clip.kind) && clips.value(25).toInt() != 0;
            clip.formula = clip.look ? formulaOfLook(clips.value(25).toInt()) : ClipFormula::None;
            if (const int color = clips.value(26).toInt(); !clip.note.isEmpty() && color > 0 && color <= kNoteColors)
                clip.noteColor = static_cast<std::uint8_t>(color);
            clip.hotkey = clips.value(27).toString();
            if (clip.kind == ClipKind::Link) {
                clip.title = clips.value(28).toString();
                clip.summary = clips.value(29).toString();
            }
            loaded.clips.push_back(std::move(clip));
        }
        QSqlQuery last(db);
        last.prepare(u"SELECT seq FROM sqlite_sequence WHERE name = 'clips'"_s);
        if (run(last, "Reading the last id") && last.next())
            loaded.lastId = last.value(0).toLongLong();
        loaded.ok = true;
        return loaded;
    });
    if (!loaded.ok)
        return false;
    m_groups = std::move(loaded.groups);
    m_clips = std::move(loaded.clips);
    reshaped();
    QSet<qint64> ids;
    for (Clip& clip : m_clips) {
        if (clip.group != 0 && !group(clip.group))
            clip.group = 0;
        ids.insert(clip.id);
        loaded.lastId = std::max(loaded.lastId, clip.id);
    }
    m_nextId = loaded.lastId + 1;
    m_open = true;

    // Pictures nothing refers to any more (removed, then the app quit before
    // they were discarded).
    m_writer->post([this, ids](QSqlDatabase& db) {
        const QDir images(m_folder + u"/images"_s);
        for (const QString& name : images.entryList({u"*.png"_s, u"*.gif"_s, u"*.jpg"_s}, QDir::Files)) {
            bool ok = false;
            const qint64 id = QFileInfo(name).completeBaseName().toLongLong(&ok);
            if (!ok || !ids.contains(id))
                QFile::remove(images.filePath(name));
        }
        // The same for projects, whose names end in .wsedit.
        const QDir projects(m_folder + u"/projects"_s);
        for (const QString& name : projects.entryList({u"*.wsedit"_s}, QDir::Files)) {
            bool ok = false;
            const qint64 id = QStringView(name).chopped(7).toLongLong(&ok);
            if (!ok || !ids.contains(id))
                QFile::remove(projects.filePath(name));
        }
        reclaimSpace(db);
    });
    prune(now);
    return true;
}

void ClipStore::setLimits(Limits limits, qint64 now)
{
    m_limits = limits;
    if (m_open)
        prune(now);
}

void ClipStore::flush()
{
    if (!m_writer)
        return;
    m_writer->call([](QSqlDatabase&) {});
    QCoreApplication::sendPostedEvents(m_context.get(), QEvent::MetaCall);
}

void ClipStore::close()
{
    flush();
    m_open = false;
    m_writer.reset();
    m_context.reset(); // queued completions from the old connection cannot reach a reopened history
    m_clips = std::vector<Clip>{};
    m_places = {};
    reshaped();
    m_groups = std::vector<ClipGroup>{};
    m_picturesPending.clear();
    m_hidden.clear();
    m_judged = false;
}

std::size_t ClipStore::placeOf(qint64 id) const
{
    const auto known = [&] {
        const auto it = m_places.constFind(id);
        return it == m_places.cend() ? m_clips.size() : *it;
    };
    if (m_placesKnown) {
        // Checked, so that a change that forgot reshaped() costs time, never a wrong entry.
        const std::size_t at = known();
        if (at < m_clips.size() ? m_clips[at].id == id : std::cmp_equal(m_places.size(), m_clips.size()))
            return at;
    }
    m_places.clear();
    m_places.reserve(static_cast<qsizetype>(m_clips.size()));
    for (std::size_t i = 0; i < m_clips.size(); ++i)
        m_places.insert(m_clips[i].id, i);
    m_placesKnown = true;
    return known();
}

const Clip* ClipStore::clip(qint64 id) const
{
    const std::size_t at = placeOf(id);
    return at < m_clips.size() ? &m_clips[at] : nullptr;
}

Clip* ClipStore::entry(qint64 id)
{
    const std::size_t at = placeOf(id);
    return at < m_clips.size() ? &m_clips[at] : nullptr;
}

const ClipGroup* ClipStore::group(qint64 id) const
{
    const auto it = std::ranges::find(m_groups, id, &ClipGroup::id);
    return it == m_groups.end() ? nullptr : &*it;
}

int ClipStore::groupSize(qint64 id) const
{
    return static_cast<int>(std::ranges::count(m_clips, id, &Clip::group));
}

QString ClipStore::imagePath(qint64 id) const
{
    const Clip* c = clip(id);
    return imagePath(id, c ? c->imageFormat : ClipImageFormat::Png);
}

QString ClipStore::imagePath(qint64 id, ClipImageFormat format) const
{
    return QDir::toNativeSeparators(m_folder + u"/images/%1.%2"_s.arg(id).arg(clipImageExtension(format)));
}

void ClipStore::removeImageFiles(qint64 id) const
{
    for (const auto format : {ClipImageFormat::Png, ClipImageFormat::Gif, ClipImageFormat::Jpeg})
        QFile::remove(imagePath(id, format));
}

QString ClipStore::projectPath(qint64 id) const
{
    return QDir::toNativeSeparators(m_folder + u"/projects/%1.wsedit"_s.arg(id));
}

QByteArray ClipStore::project(qint64 id) const
{
    const Clip* c = clip(id);
    if (!m_open || !c || !c->project)
        return {};
    // On the writer's thread, after what was queued before: a project just
    // copied is written by then, and a lost one is told in the database.
    QByteArray bytes = m_writer->call([this, id](QSqlDatabase& db) {
        QFile file(projectPath(id));
        QByteArray bytes;
        if (file.open(QIODevice::ReadOnly))
            bytes = file.readAll();
        if (bytes.isEmpty()) { // gone (a crash between the two files) or unreadable
            QSqlQuery query(db);
            query.prepare(u"UPDATE clips SET project = 0 WHERE id = ?"_s);
            query.addBindValue(id);
            run(query, "Marking a lost project");
        }
        return bytes;
    });
    if (bytes.isEmpty()) {
        if (auto* live = const_cast<Clip*>(clip(id)))
            live->project = false;
    }
    return bytes;
}

std::vector<qint64> ClipStore::unreadPictures(bool all) const
{
    std::vector<qint64> ids;
    for (const bool read : {false, true}) {
        if (read && !all)
            break;
        for (const Clip& c : m_clips) {
            if (c.kind == ClipKind::Image && c.read == read && !imagePending(c.id))
                ids.push_back(c.id);
        }
    }
    return ids;
}

std::vector<qint64> ClipStore::wordlessPictures() const
{
    std::vector<qint64> ids;
    for (const Clip& c : m_clips) {
        if (c.kind == ClipKind::Image && c.read && c.ocr.isEmpty() && !imagePending(c.id))
            ids.push_back(c.id);
    }
    return ids;
}

void ClipStore::setPictureText(qint64 id, const QString& words)
{
    Clip* c = entry(id);
    if (!c || c->kind != ClipKind::Image)
        return; // removed meanwhile
    c->ocr = words;
    c->read = true;
    m_writer->post([id, words](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET ocr = ? WHERE id = ?"_s);
        query.addBindValue(text(words));
        query.addBindValue(id);
        run(query, "Saving a picture's words");
    });
}

void ClipStore::moveToFront(std::size_t index)
{
    if (index > 0 && index < m_clips.size()) {
        std::rotate(m_clips.begin(), m_clips.begin() + static_cast<std::ptrdiff_t>(index),
            m_clips.begin() + static_cast<std::ptrdiff_t>(index) + 1);
        reshaped();
    }
}

qint64 ClipStore::add(const ClipCapture& capture, qint64 now, std::optional<AddDeduplicated>* deduplicated)
{
    if (deduplicated)
        deduplicated->reset();
    if (!m_open)
        return 0;
    const QByteArray hash = capture.hash.isEmpty() ? clipHash(capture.kind, capture.text) : capture.hash;
    // A link's title, when the browser copied it with the address (Edge's bar).
    const QString copiedTitle = capture.kind == ClipKind::Link ? linkpage::copiedTitle(capture.html, capture.text) : QString();
    // Keeping duplicates, every copy is an entry of its own; only the newest
    // one written again within kSameCopyMs is that copy still. What was on
    // the clipboard as the history started is never a copy at all.
    const auto sameCopy = [&] {
        if (m_clips.empty() || m_clips.front().hash != hash)
            return false;
        const qint64 since = now - m_clips.front().used;
        return since >= 0 && since < kSameCopyMs;
    };
    const auto same = m_keepsDuplicates && !capture.initial
        ? (sameCopy() ? m_clips.begin() : m_clips.end())
        : std::ranges::find(m_clips, hash, &Clip::hash);
    if (same != m_clips.end() && capture.initial)
        return same->id; // listed already, and not copied just now
    if (same != m_clips.end()) {
        if (deduplicated)
            *deduplicated = AddDeduplicated {same->used, same->group, same->masked, !same->note.isEmpty()};
        // Copied again: to the top, from where it was copied this time, with
        // the formats it came with this time if it has them.
        const qint64 id = same->id;
        same->used = now;
        same->source = capture.source;
        same->sourcePath = capture.sourcePath;
        same->html = same->html || !capture.html.isEmpty();
        same->rtf = same->rtf || !capture.rtf.isEmpty();
        // A screenshot stays one (copied again from wherever it was pasted).
        same->screenshot = same->kind == ClipKind::Image && (same->screenshot || capture.screenshot);
        const bool screenshot = same->screenshot;
        // A new project replaces the old one (the same pixels, edited since);
        // none keeps the old.
        const bool newProject = same->kind == ClipKind::Image && !capture.project.isEmpty();
        same->project = same->project || newProject;
        const bool project = same->project;
        // A program's own formats (an equation's, WPS's, a web editor's): the
        // new ones. A picture or words alone, from somewhere else, keep the
        // old, as HTML and RTF; words with HTML of their own do not, for a
        // program that reads its own format would paste the old copy.
        const QByteArray formats = same->kind != ClipKind::Files ? capture.formats : QByteArray();
        const bool newFormats = !formats.isEmpty() || !capture.html.isEmpty();
        if (newFormats)
            same->formats = !formats.isEmpty();
        // A text's look: the one it has stays (the same words look the same
        // again, and its thumbnail is kept by the time it was first copied).
        const bool newLook = hasLook(same->kind) && !same->look && !capture.look.isEmpty();
        if (newLook) {
            same->look = true;
            same->formula = capture.formula;
            same->width = capture.width;
            same->height = capture.height;
            m_picturesPending.insert(id);
        }
        moveToFront(static_cast<std::size_t>(same - m_clips.begin()));
        m_writer->post([this, context = m_context.get(), id, now, capture, screenshot, project, newProject, formats,
                           newFormats, newLook](QSqlDatabase& db) {
            bool projectSaved = true;
            if (newProject)
                projectSaved = writeProject(id, capture.project);
            if (newLook)
                writeLook(db, context, id, capture);
            QSqlQuery query(db);
            query.prepare(u"UPDATE clips SET used = ?, source = ?, sourcePath = ?, html = COALESCE(?, html), "
                          u"rtf = COALESCE(?, rtf), screenshot = ?, project = ?, "
                          u"formats = CASE WHEN ? THEN ? ELSE formats END WHERE id = ?"_s);
            query.addBindValue(now);
            query.addBindValue(text(capture.source));
            query.addBindValue(text(capture.sourcePath));
            query.addBindValue(blob(capture.html));
            query.addBindValue(blob(capture.rtf));
            query.addBindValue(screenshot ? 1 : 0);
            query.addBindValue(project && (projectSaved || QFile::exists(projectPath(id))) ? 1 : 0);
            query.addBindValue(newFormats ? 1 : 0);
            query.addBindValue(blob(formats));
            query.addBindValue(id);
            run(query, "Updating an entry");
        });
        if (const Clip* again = clip(id); again && again->title.isEmpty() && !copiedTitle.isEmpty())
            setPage(id, copiedTitle, {});
        return id;
    }

    const qint64 id = m_nextId++;
    Clip clip;
    clip.id = id;
    clip.kind = capture.kind;
    clip.text = limitedText(capture.text, kTextInMemory);
    clip.textLength = capture.text.size();
    clip.hash = hash;
    clip.created = now;
    clip.used = now;
    clip.source = capture.source;
    clip.sourcePath = capture.sourcePath;
    clip.width = capture.width;
    clip.height = capture.height;
    clip.bytes = capture.imageData.size();
    clip.imageFormat = capture.imageFormat;
    clip.animated = capture.animated;
    clip.html = !capture.html.isEmpty();
    clip.rtf = !capture.rtf.isEmpty();
    clip.screenshot = capture.kind == ClipKind::Image && capture.screenshot;
    clip.project = capture.kind == ClipKind::Image && !capture.project.isEmpty();
    clip.formats = capture.kind != ClipKind::Files && !capture.formats.isEmpty();
    clip.look = hasLook(capture.kind) && !capture.look.isEmpty();
    clip.formula = clip.look ? capture.formula : ClipFormula::None;
    const bool look = clip.look;
    if (!look && capture.kind != ClipKind::Image)
        clip.width = clip.height = 0;
    // A key or a token (GitHub #590): from view before it is ever listed.
    const bool secret = m_maskSecrets && capture.kind == ClipKind::Text && !look && !secrets::find(capture.text).isEmpty();
    clip.masked = clip.secret = secret;
    m_clips.insert(m_clips.begin(), std::move(clip));
    reshaped();
    if (capture.kind == ClipKind::Image || look)
        m_picturesPending.insert(id);
    // The text, its formats and the picture can be megabytes: listed now,
    // written after.
    m_writer->post([this, context = m_context.get(), id, hash, now, capture, look, secret](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"INSERT INTO clips (id, kind, text, length, html, rtf, hash, created, used, source, sourcePath, "
                      u"width, height, bytes, screenshot, project, formats, imageFormat, animated, look, masked) "
                      u"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, ?)"_s);
        query.addBindValue(id);
        query.addBindValue(static_cast<int>(capture.kind));
        query.addBindValue(text(capture.text));
        query.addBindValue(capture.text.size());
        query.addBindValue(blob(capture.html));
        query.addBindValue(blob(capture.rtf));
        query.addBindValue(hash);
        query.addBindValue(now);
        query.addBindValue(now);
        query.addBindValue(text(capture.source));
        query.addBindValue(text(capture.sourcePath));
        query.addBindValue(capture.kind == ClipKind::Image || look ? capture.width : 0);
        query.addBindValue(capture.kind == ClipKind::Image || look ? capture.height : 0);
        query.addBindValue(static_cast<qint64>(capture.imageData.size()));
        query.addBindValue(capture.kind == ClipKind::Image && capture.screenshot ? 1 : 0);
        query.addBindValue(capture.kind == ClipKind::Image && !capture.project.isEmpty() ? 1 : 0);
        query.addBindValue(blob(capture.kind != ClipKind::Files ? capture.formats : QByteArray()));
        query.addBindValue(static_cast<int>(capture.imageFormat));
        query.addBindValue(capture.animated ? 1 : 0);
        query.addBindValue(secret ? kMaskedSecret : 0);
        bool ok = run(query, "Saving an entry");
        if (ok && capture.kind == ClipKind::Image) {
            QSaveFile file(imagePath(id, capture.imageFormat));
            if (!file.open(QIODevice::WriteOnly) || file.write(capture.imageData) != capture.imageData.size() || !file.commit()) {
                qWarning().noquote() << "Clipboard history: cannot save a picture:" << file.errorString();
                QSqlQuery drop(db);
                drop.prepare(u"DELETE FROM clips WHERE id = ?"_s);
                drop.addBindValue(id);
                run(drop, "Removing an entry");
                ok = false;
            } else if (!capture.project.isEmpty() && !writeProject(id, capture.project)) {
                // The picture alone is a whole entry; project() would find
                // the file missing and say so, this just does not wait for that.
                QSqlQuery none(db);
                none.prepare(u"UPDATE clips SET project = 0 WHERE id = ?"_s);
                none.addBindValue(id);
                run(none, "Marking a lost project");
            }
        }
        if (ok && look) {
            writeLook(db, context, id, capture);
            return;
        }
        if (!ok || capture.kind == ClipKind::Image)
            QMetaObject::invokeMethod(context, [this, id, ok] { saved(id, ok); }, Qt::QueuedConnection);
    });
    if (!copiedTitle.isEmpty())
        setPage(id, copiedTitle, {}); // written after the row it belongs to
    prune(now);
    return id;
}

void ClipStore::writeLook(QSqlDatabase& db, QObject* context, qint64 id, const ClipCapture& capture)
{
    // The column says so only once the file is there: a crash in between
    // leaves a file nothing shows (removed with its entry), never an entry
    // listed with a picture it does not have.
    QDir().mkpath(m_folder + u"/images"_s);
    QSaveFile file(imagePath(id, ClipImageFormat::Png));
    bool ok = file.open(QIODevice::WriteOnly) && file.write(capture.look) == capture.look.size() && file.commit();
    if (!ok) {
        qWarning().noquote() << "Clipboard history: cannot save how a text looked:" << file.errorString();
    } else {
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET look = ?, width = ?, height = ? WHERE id = ?"_s);
        query.addBindValue(lookColumn(true, capture.formula));
        query.addBindValue(capture.width);
        query.addBindValue(capture.height);
        query.addBindValue(id);
        ok = run(query, "Saving how a text looked");
    }
    QMetaObject::invokeMethod(context, [this, id, ok] { saved(id, ok); }, Qt::QueuedConnection);
}

bool ClipStore::writeProject(qint64 id, const QByteArray& bytes) const
{
    // The folder may have been cleared away since open().
    QDir().mkpath(m_folder + u"/projects"_s);
    QSaveFile file(projectPath(id));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        qWarning().noquote() << "Clipboard history: cannot save a project:" << file.errorString();
        return false;
    }
    return true;
}

void ClipStore::saved(qint64 id, bool ok)
{
    m_picturesPending.remove(id);
    if (Clip* c = entry(id); c && c->kind != ClipKind::Image) {
        // A text's look: without it, the text is the whole entry still.
        if (!ok) {
            c->look = false;
            c->formula = ClipFormula::None;
            c->width = c->height = 0;
        }
        if (m_listener.pictureSaved)
            m_listener.pictureSaved(id);
        return;
    }
    if (ok) {
        if (m_listener.pictureSaved)
            m_listener.pictureSaved(id);
        return;
    }
    // Listed already: it goes again (a full disk, say).
    if (std::erase_if(m_clips, [id](const Clip& c) { return c.id == id; }) == 0)
        return;
    reshaped();
    if (m_listener.lost)
        m_listener.lost();
}

void ClipStore::touch(qint64 id, qint64 now)
{
    const std::size_t at = placeOf(id);
    if (at == m_clips.size())
        return;
    const bool moves = !m_keepsPlace;
    m_clips[at].pasted = now;
    if (moves) {
        m_clips[at].used = now;
        moveToFront(at);
    }
    m_writer->post([id, now, moves](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(moves ? u"UPDATE clips SET used = ?, pasted = ? WHERE id = ?"_s
                            : u"UPDATE clips SET pasted = ? WHERE id = ?"_s);
        if (moves)
            query.addBindValue(now);
        query.addBindValue(now);
        query.addBindValue(id);
        run(query, "Updating an entry");
    });
}

std::vector<ClipRecord> ClipStore::remove(std::span<const qint64> ids)
{
    std::vector<ClipRecord> records;
    if (!m_open)
        return records;
    for (const qint64 id : ids) {
        if (const Clip* c = clip(id))
            records.push_back({.clip = *c});
    }
    if (records.empty())
        return records;
    // The whole of each, for undo, read as written.
    m_writer->call([&records](QSqlDatabase& db) {
        db.transaction();
        QSqlQuery read(db);
        read.prepare(u"SELECT text, html, rtf, formats FROM clips WHERE id = ?"_s);
        QSqlQuery drop(db);
        drop.prepare(u"DELETE FROM clips WHERE id = ?"_s);
        for (ClipRecord& record : records) {
            read.addBindValue(record.clip.id);
            if (run(read, "Reading an entry") && read.next()) {
                record.text = read.value(0).toString();
                record.html = read.value(1).toByteArray();
                record.rtf = read.value(2).toByteArray();
                record.formats = read.value(3).toByteArray();
            }
            read.finish();
            drop.addBindValue(record.clip.id);
            run(drop, "Removing an entry");
        }
        db.commit();
    });
    QSet<qint64> gone;
    for (const ClipRecord& record : records)
        gone.insert(record.clip.id);
    std::erase_if(m_clips, [&](const Clip& c) { return gone.contains(c.id); });
    reshaped();
    return records;
}

void ClipStore::restore(std::vector<ClipRecord> records)
{
    if (!m_open)
        return;
    std::erase_if(records, [this](const ClipRecord& record) { return clip(record.clip.id) != nullptr; });
    for (ClipRecord& record : records) {
        if (record.clip.group != 0 && !group(record.clip.group))
            record.clip.group = 0;
        if (!record.clip.hotkey.isEmpty() && hotkeyEntry(record.clip.hotkey) != 0)
            record.clip.hotkey.clear(); // another entry took those keys meanwhile
    }
    const std::vector<bool> written = m_writer->call([&records](QSqlDatabase& db) {
        std::vector<bool> written;
        db.transaction();
        QSqlQuery query(db);
        query.prepare(u"INSERT OR REPLACE INTO clips (id, kind, text, length, html, rtf, hash, created, used, source, "
                      u"sourcePath, groupId, width, height, bytes, ocr, rank, screenshot, project, formats, imageFormat, animated, "
                      u"pasted, look, note, noteColor, masked, title, summary, hotkey) "
                      u"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"_s);
        for (const ClipRecord& record : records) {
            const Clip& c = record.clip;
            query.addBindValue(c.id);
            query.addBindValue(static_cast<int>(c.kind));
            query.addBindValue(text(record.text));
            query.addBindValue(c.textLength);
            query.addBindValue(blob(record.html));
            query.addBindValue(blob(record.rtf));
            query.addBindValue(c.hash);
            query.addBindValue(c.created);
            query.addBindValue(c.used);
            query.addBindValue(text(c.source));
            query.addBindValue(text(c.sourcePath));
            query.addBindValue(c.group);
            query.addBindValue(c.width);
            query.addBindValue(c.height);
            query.addBindValue(c.bytes);
            query.addBindValue(c.read ? QVariant(text(c.ocr)) : QVariant(QMetaType::fromType<QString>()));
            query.addBindValue(c.rank);
            query.addBindValue(c.screenshot ? 1 : 0);
            query.addBindValue(c.project ? 1 : 0);
            query.addBindValue(blob(record.formats));
            query.addBindValue(static_cast<int>(c.imageFormat));
            query.addBindValue(c.animated ? 1 : 0);
            query.addBindValue(c.pasted);
            query.addBindValue(lookColumn(c.look, c.formula)); // its file kept until discardImages()
            query.addBindValue(text(c.note));
            query.addBindValue(c.note.isEmpty() ? 0 : c.noteColor);
            query.addBindValue(c.masked ? (c.secret ? kMaskedSecret : 1) : 0);
            query.addBindValue(c.kind == ClipKind::Link ? text(c.title) : text(QString()));
            query.addBindValue(c.kind == ClipKind::Link ? text(c.summary) : text(QString()));
            query.addBindValue(text(c.hotkey));
            written.push_back(run(query, "Restoring an entry"));
        }
        db.commit();
        return written;
    });
    // Back where they were: newest first by when they were used, merged in at
    // once (a whole history of tens of thousands, deleted and brought back).
    const auto newer = [](const Clip& a, const Clip& b) { return a.used != b.used ? a.used > b.used : a.id > b.id; };
    std::vector<Clip> back;
    back.reserve(records.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
        if (written[i])
            back.push_back(std::move(records[i].clip));
    }
    if (back.empty())
        return;
    std::ranges::sort(back, newer);
    const auto middle = static_cast<std::ptrdiff_t>(m_clips.size());
    m_clips.insert(m_clips.end(), std::make_move_iterator(back.begin()), std::make_move_iterator(back.end()));
    std::inplace_merge(m_clips.begin(), m_clips.begin() + middle, m_clips.end(), newer);
    reshaped();
}

void ClipStore::discardImages(std::span<const qint64> ids)
{
    std::vector<qint64> gone;
    for (const qint64 id : ids) {
        if (!clip(id))
            gone.push_back(id);
    }
    if (gone.empty())
        return;
    m_writer->post([this, gone](QSqlDatabase&) {
        for (const qint64 id : gone) {
            removeImageFiles(id);
            QFile::remove(projectPath(id));
        }
    });
}

void ClipStore::dropRows(const std::vector<qint64>& ids)
{
    if (ids.empty())
        return;
    const QSet<qint64> gone(ids.begin(), ids.end());
    std::erase_if(m_clips, [&](const Clip& c) { return gone.contains(c.id); });
    reshaped();
    for (const qint64 id : ids)
        m_picturesPending.remove(id);
    m_writer->post([this, ids](QSqlDatabase& db) {
        db.transaction();
        QSqlQuery query(db);
        query.prepare(u"DELETE FROM clips WHERE id = ?"_s);
        for (const qint64 id : ids) {
            query.addBindValue(id);
            run(query, "Removing an entry");
        }
        db.commit();
        for (const qint64 id : ids) {
            removeImageFiles(id);
            QFile::remove(projectPath(id));
        }
    });
}

void ClipStore::prune(qint64 now)
{
    const qint64 cutoff = m_limits.maxDays > 0 ? now - m_limits.maxDays * kDayMs : std::numeric_limits<qint64>::min();
    std::vector<qint64> drop;
    int kept = 0;
    for (const Clip& c : m_clips) {
        if (c.group != 0)
            continue;
        // Old by the later of its last copy and its last paste; the count
        // limit keeps the first ones listed (clips() order).
        if (std::max(c.used, c.pasted) < cutoff || (m_limits.maxItems > 0 && ++kept > m_limits.maxItems))
            drop.push_back(c.id);
    }
    dropRows(drop);
}

void ClipStore::setGroup(std::span<const qint64> ids, qint64 groupId)
{
    if (!m_open || (groupId != 0 && !group(groupId)))
        return;
    // Into a group: at its top, in the order given.
    qint64 top = 0;
    for (const Clip& c : m_clips) {
        if (c.group == groupId)
            top = std::min(top, c.rank);
    }
    std::vector<std::pair<qint64, qint64>> moved; // id, rank
    qint64 rank = top - static_cast<qint64>(ids.size());
    for (const qint64 id : ids) {
        Clip* c = entry(id);
        if (!c || c->group == groupId)
            continue;
        c->group = groupId;
        c->rank = groupId == 0 ? 0 : rank++;
        moved.emplace_back(id, c->rank);
    }
    if (moved.empty())
        return;
    m_writer->post([moved, groupId](QSqlDatabase& db) {
        db.transaction();
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET groupId = ?, rank = ? WHERE id = ?"_s);
        for (const auto& [id, rank] : moved) {
            query.addBindValue(groupId);
            query.addBindValue(rank);
            query.addBindValue(id);
            run(query, "Moving an entry");
        }
        db.commit();
    });
}

void ClipStore::setMasked(std::span<const qint64> ids, bool masked)
{
    if (!m_open)
        return;
    std::vector<qint64> changed;
    for (const qint64 id : ids) {
        Clip* c = entry(id);
        if (!c || (c->masked == masked && !c->secret))
            continue;
        c->masked = masked; // by hand from here on: dots, or shown for good
        c->secret = false;
        changed.push_back(id);
    }
    if (changed.empty())
        return;
    m_writer->post([changed, masked](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET masked = ? WHERE id = ?"_s);
        for (const qint64 id : changed) {
            query.addBindValue(masked ? 1 : 0);
            query.addBindValue(id);
            run(query, "Keeping an entry from view");
        }
    });
}

void ClipStore::setNote(qint64 id, const QString& note, int color)
{
    Clip* c = entry(id);
    if (!m_open || !c)
        return;
    // One line: what a line break or a tab was is a space.
    const QString words = limitedText(note.simplified(), kNoteLength);
    const auto hue = static_cast<std::uint8_t>(words.isEmpty() || color < 0 || color > kNoteColors ? 0 : color);
    if (c->note == words && c->noteColor == hue)
        return;
    c->note = words;
    c->noteColor = hue;
    m_writer->post([id, words, hue](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET note = ?, noteColor = ? WHERE id = ?"_s);
        query.addBindValue(text(words));
        query.addBindValue(int {hue});
        query.addBindValue(id);
        run(query, "Saving an entry's note");
    });
}

bool ClipStore::setPage(qint64 id, const QString& title, const QString& summary)
{
    Clip* c = entry(id);
    if (!m_open || !c || c->kind != ClipKind::Link)
        return false;
    const QString name = title.simplified().left(linkpage::kTitleLength);
    const QString words = summary.simplified().left(linkpage::kSummaryLength);
    if (c->title == name && c->summary == words)
        return true;
    c->title = name;
    c->summary = words;
    m_writer->post([id, name, words](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET title = ?, summary = ? WHERE id = ?"_s);
        query.addBindValue(text(name));
        query.addBindValue(text(words));
        query.addBindValue(id);
        run(query, "Saving a link's page");
    });
    return true;
}

static QString storedHotkey(const QString& hotkey)
{
    const QString keys = hotkey.trimmed();
    if (keys.size() == 1) {
        const QChar letter = keys.front().toUpper();
        if (letter >= u'A' && letter <= u'Z')
            return u"local:"_s + letter;
    }
    return keys;
}

bool ClipStore::setHotkey(qint64 id, const QString& hotkey)
{
    Clip* owner = entry(id);
    if (!m_open || !owner)
        return false;
    const QString keys = storedHotkey(hotkey);
    if (owner->hotkey == keys)
        return true;
    // The keys are one entry's: whichever had them gives them up.
    std::vector<qint64> cleared;
    if (!keys.isEmpty()) {
        for (Clip& c : m_clips) {
            if (c.id != id && c.hotkey.compare(keys, Qt::CaseInsensitive) == 0) {
                c.hotkey.clear();
                cleared.push_back(c.id);
            }
        }
    }
    owner->hotkey = keys;
    m_writer->post([id, keys, cleared](QSqlDatabase& db) {
        db.transaction();
        QSqlQuery query(db);
        // An empty QString binds as NULL, which the column refuses: '' for none.
        query.prepare(u"UPDATE clips SET hotkey = COALESCE(?, '') WHERE id = ?"_s);
        for (const qint64 other : cleared) {
            query.addBindValue(QString());
            query.addBindValue(other);
            run(query, "Taking an entry's shortcut away");
        }
        query.addBindValue(keys);
        query.addBindValue(id);
        run(query, "Saving an entry's shortcut");
        db.commit();
    });
    if (!keys.isEmpty() && owner->group == 0) {
        const qint64 kept[] {id};
        setGroup(kept, kPinned);
    }
    return true;
}

qint64 ClipStore::hotkeyEntry(const QString& hotkey) const
{
    const QString keys = storedHotkey(hotkey);
    if (keys.isEmpty())
        return 0;
    const auto it = std::ranges::find_if(m_clips, [&](const Clip& c) { return c.hotkey.compare(keys, Qt::CaseInsensitive) == 0; });
    return it == m_clips.end() ? 0 : it->id;
}

ClipStore::TextChange ClipStore::setText(qint64 id, const QString& edited)
{
    Clip* edits = entry(id);
    if (!m_open || !edits || edits->kind == ClipKind::Files || edits->kind == ClipKind::Image || edits->truncated())
        return TextChange::Refused;
    QString words = edited;
    words.replace(u"\r\n"_s, u"\n"_s);
    if (edits->text.contains(u"\r\n"_s))
        words.replace(u"\n"_s, u"\r\n"_s);
    if (words.trimmed().isEmpty())
        return TextChange::Refused;
    if (words == edits->text)
        return TextChange::Unchanged;
    const ClipKind kind = kindOfText(words);
    const QByteArray hash = clipHash(kind, words);
    if (!m_keepsDuplicates && std::ranges::any_of(m_clips, [&](const Clip& c) { return c.id != id && c.hash == hash; }))
        return TextChange::Duplicate;
    edits->kind = kind;
    edits->text = limitedText(words, kTextInMemory);
    edits->textLength = words.size();
    edits->hash = hash;
    // Its formatted versions (and WPS's own copy) would paste the old
    // words, and its look show them.
    edits->html = false;
    edits->rtf = false;
    edits->formats = false;
    const bool look = edits->look;
    edits->look = false;
    edits->formula = ClipFormula::None;
    edits->width = edits->height = 0;
    edits->title.clear(); // another address, or none: not that page's
    edits->summary.clear();
    m_picturesPending.remove(id);
    m_writer->post([this, id, kind, words, hash, look](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET kind = ?, text = ?, length = ?, hash = ?, html = NULL, rtf = NULL, "
                      u"formats = NULL, look = 0, width = 0, height = 0, title = '', summary = '' WHERE id = ?"_s);
        query.addBindValue(static_cast<int>(kind));
        query.addBindValue(text(words));
        query.addBindValue(words.size());
        query.addBindValue(hash);
        query.addBindValue(id);
        run(query, "Saving an entry's edited text");
        if (look)
            removeImageFiles(id);
    });
    return TextChange::Changed;
}

std::vector<qint64> ClipStore::groupOrder(qint64 groupId) const
{
    std::vector<const Clip*> members;
    for (const Clip& c : m_clips) {
        if (c.group == groupId && groupId != 0)
            members.push_back(&c);
    }
    std::ranges::stable_sort(members, {}, &Clip::rank);
    std::vector<qint64> ids;
    ids.reserve(members.size());
    for (const Clip* c : members)
        ids.push_back(c->id);
    return ids;
}

void ClipStore::moveInGroup(qint64 id, qint64 target)
{
    const Clip* moving = clip(id);
    const Clip* to = clip(target);
    if (!m_open || !moving || !to || id == target || moving->group == 0 || moving->group != to->group)
        return;
    std::vector<qint64> order = groupOrder(moving->group);
    const auto from = std::ranges::find(order, id);
    const auto at = std::ranges::find(order, target);
    // Up: into the target's place, it and those after it one down; down:
    // into its place, it and those before it one up.
    if (from < at)
        std::rotate(from, from + 1, at + 1);
    else
        std::rotate(at, from, from + 1);
    // Renumbered 0, 1, 2… (a history imported from Ditto is one group of tens of thousands).
    std::vector<std::pair<qint64, qint64>> ranks; // id, rank
    for (std::size_t i = 0; i < order.size(); ++i) {
        Clip* c = entry(order[i]);
        if (c && c->rank != static_cast<qint64>(i)) {
            c->rank = static_cast<qint64>(i);
            ranks.emplace_back(order[i], c->rank);
        }
    }
    m_writer->post([ranks](QSqlDatabase& db) {
        db.transaction();
        QSqlQuery query(db);
        query.prepare(u"UPDATE clips SET rank = ? WHERE id = ?"_s);
        for (const auto& [id, rank] : ranks) {
            query.addBindValue(rank);
            query.addBindValue(id);
            run(query, "Ordering a group");
        }
        db.commit();
    });
}

qint64 ClipStore::addGroup(const QString& name)
{
    if (!m_open)
        return 0;
    const qint64 id = m_writer->call([&name](QSqlDatabase& db) -> qint64 {
        QSqlQuery query(db);
        query.prepare(u"INSERT INTO groups (name, position) VALUES (?, (SELECT COALESCE(MAX(position), 0) + 1 FROM groups))"_s);
        query.addBindValue(text(name));
        return run(query, "Adding a group") ? query.lastInsertId().toLongLong() : 0;
    });
    if (id != 0)
        m_groups.push_back({id, name});
    return id;
}

QString ClipStore::uniqueGroupName(const QString& base) const
{
    const auto taken = [this](const QString& name) {
        return std::ranges::any_of(m_groups, [&](const ClipGroup& g) { return g.id != kPinned && g.name == name; });
    };
    QString name = base;
    for (int n = 2; taken(name); ++n)
        name = u"%1 %2"_s.arg(base).arg(n);
    return name;
}

ClipImportResult ClipStore::importClips(std::vector<ClipImportItem> items, const QString& ownGroup,
    std::function<void()> written)
{
    ClipImportResult result;
    if (!m_open) {
        result.failed = static_cast<int>(items.size());
        if (written)
            written();
        return result;
    }
    struct Prepared {
        Clip clip;
        QString text; // whole
        QByteArray html;
        QByteArray rtf;
        QByteArray imageData;
    };
    std::vector<Prepared> fresh;
    fresh.reserve(items.size());
    QSet<QByteArray> known;
    known.reserve(static_cast<qsizetype>(m_clips.size() + items.size()));
    QSet<std::pair<qint64, QByteArray>> inGroups; // group, hash: for entries that are per group
    for (const Clip& c : m_clips) {
        known.insert(c.hash);
        if (c.group != 0)
            inGroups.insert({c.group, c.hash});
    }
    QHash<QString, qint64> groupIds; // by name, for this batch
    QHash<qint64, qint64> nextRank; // per group: after what it has
    for (ClipImportItem& item : items) {
        const QByteArray hash = item.hash.isEmpty() ? clipHash(item.kind, item.text) : item.hash;
        if (!item.perGroup && known.contains(hash)) {
            ++result.duplicates;
            continue;
        }
        const QString& name = item.group.isEmpty() ? ownGroup : item.group;
        qint64 groupId = item.keepForever ? kPinned : groupIds.value(name, 0);
        if (groupId == 0) {
            const auto it = std::ranges::find_if(m_groups, [&](const ClipGroup& g) { return g.id != kPinned && g.name == name; });
            groupId = it != m_groups.end() ? it->id : addGroup(name);
            if (groupId == 0) { // not saved: it would be pruned like any entry
                ++result.failed;
                continue;
            }
            groupIds.insert(name, groupId);
        }
        if (item.perGroup && inGroups.contains({groupId, hash})) {
            ++result.duplicates;
            continue;
        }
        inGroups.insert({groupId, hash});
        if (!nextRank.contains(groupId)) {
            qint64 next = 0;
            for (const Clip& c : m_clips) {
                if (c.group == groupId)
                    next = std::max(next, c.rank + 1);
            }
            nextRank.insert(groupId, next);
        }
        known.insert(hash);
        result.ownGroupUsed = result.ownGroupUsed || (!item.keepForever && item.group.isEmpty());
        Prepared p;
        Clip& clip = p.clip;
        clip.id = m_nextId++;
        clip.kind = item.kind;
        clip.text = limitedText(item.text, kTextInMemory);
        clip.textLength = item.text.size();
        clip.hash = hash;
        clip.created = item.created;
        clip.used = std::max(item.used, item.created);
        clip.source = item.source;
        clip.note = limitedText(item.note.simplified(), kNoteLength);
        clip.group = groupId;
        clip.rank = nextRank[groupId]++;
        clip.width = item.width;
        clip.height = item.height;
        clip.bytes = item.imageData.size();
        clip.imageFormat = item.imageFormat;
        clip.animated = item.animated;
        clip.html = !item.html.isEmpty();
        clip.rtf = !item.rtf.isEmpty();
        p.text = std::move(item.text);
        p.html = std::move(item.html);
        p.rtf = std::move(item.rtf);
        p.imageData = std::move(item.imageData);
        fresh.push_back(std::move(p));
    }
    items.clear();
    result.added = static_cast<int>(fresh.size());
    if (fresh.empty()) {
        if (written)
            written();
        return result;
    }

    // In memory at once, among the others by when they were used.
    const auto newer = [](const Clip& a, const Clip& b) { return a.used != b.used ? a.used > b.used : a.id > b.id; };
    std::vector<Clip> added;
    added.reserve(fresh.size());
    for (const Prepared& p : fresh) {
        added.push_back(p.clip);
        if (p.clip.kind == ClipKind::Image)
            m_picturesPending.insert(p.clip.id);
    }
    std::ranges::sort(added, newer);
    const auto middle = static_cast<std::ptrdiff_t>(m_clips.size());
    m_clips.insert(m_clips.end(), std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    std::inplace_merge(m_clips.begin(), m_clips.begin() + middle, m_clips.end(), newer);
    reshaped();

    m_writer->post([this, context = m_context.get(), fresh = std::move(fresh), written = std::move(written)](QSqlDatabase& db) {
        std::vector<std::pair<qint64, bool>> pictures; // id, saved
        db.transaction();
        QSqlQuery query(db);
        query.prepare(u"INSERT INTO clips (id, kind, text, length, html, rtf, hash, created, used, source, sourcePath, "
                      u"groupId, rank, width, height, bytes, imageFormat, animated, note) "
                      u"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '', ?, ?, ?, ?, ?, ?, ?, ?)"_s);
        for (const Prepared& p : fresh) {
            const Clip& c = p.clip;
            query.addBindValue(c.id);
            query.addBindValue(static_cast<int>(c.kind));
            query.addBindValue(text(p.text));
            query.addBindValue(c.textLength);
            query.addBindValue(blob(p.html));
            query.addBindValue(blob(p.rtf));
            query.addBindValue(c.hash);
            query.addBindValue(c.created);
            query.addBindValue(c.used);
            query.addBindValue(text(c.source));
            query.addBindValue(c.group);
            query.addBindValue(c.rank);
            query.addBindValue(c.width);
            query.addBindValue(c.height);
            query.addBindValue(c.bytes);
            query.addBindValue(static_cast<int>(c.imageFormat));
            query.addBindValue(c.animated ? 1 : 0);
            query.addBindValue(text(c.note));
            bool ok = run(query, "Importing an entry");
            if (c.kind == ClipKind::Image) {
                QSaveFile file(imagePath(c.id, c.imageFormat));
                if (ok && (!file.open(QIODevice::WriteOnly) || file.write(p.imageData) != p.imageData.size() || !file.commit())) {
                    qWarning().noquote() << "Clipboard history: cannot save a picture:" << file.errorString();
                    QSqlQuery drop(db);
                    drop.prepare(u"DELETE FROM clips WHERE id = ?"_s);
                    drop.addBindValue(c.id);
                    run(drop, "Removing an entry");
                    ok = false;
                }
                pictures.emplace_back(c.id, ok);
            } else if (!ok) {
                pictures.emplace_back(c.id, false);
            }
        }
        db.commit();
        if (!pictures.empty()) {
            QMetaObject::invokeMethod(context, [this, pictures] {
                for (const auto& [id, ok] : pictures)
                    saved(id, ok);
            }, Qt::QueuedConnection);
        }
        if (written)
            written();
    });
    return result;
}

void ClipStore::renameGroup(qint64 id, const QString& name)
{
    const auto it = std::ranges::find(m_groups, id, &ClipGroup::id);
    if (it == m_groups.end() || id == kPinned)
        return;
    it->name = name;
    m_writer->post([id, name](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"UPDATE groups SET name = ? WHERE id = ?"_s);
        query.addBindValue(text(name));
        query.addBindValue(id);
        run(query, "Renaming a group");
    });
}

ClipGroupRecord ClipStore::removeGroup(qint64 id)
{
    ClipGroupRecord record;
    const auto it = std::ranges::find(m_groups, id, &ClipGroup::id);
    if (id == kPinned || it == m_groups.end())
        return record;
    const std::optional<int> position = m_writer->call([id](QSqlDatabase& db) -> std::optional<int> {
        int position = 0;
        QSqlQuery read(db);
        read.prepare(u"SELECT position FROM groups WHERE id = ?"_s);
        read.addBindValue(id);
        if (run(read, "Reading a group") && read.next())
            position = read.value(0).toInt();
        QSqlQuery query(db);
        query.prepare(u"DELETE FROM groups WHERE id = ?"_s);
        query.addBindValue(id);
        if (!run(query, "Removing a group"))
            return std::nullopt;
        return position;
    });
    if (!position)
        return record;
    std::vector<qint64> members;
    for (const Clip& c : m_clips) {
        if (c.group == id)
            members.push_back(c.id);
    }
    record.group = *it;
    record.index = static_cast<int>(it - m_groups.begin());
    record.position = *position;
    m_groups.erase(it);
    record.clips = remove(members);
    return record;
}

void ClipStore::restoreGroup(ClipGroupRecord record)
{
    if (!m_open || record.group.id == 0 || group(record.group.id))
        return;
    const bool written = m_writer->call([&record](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"INSERT INTO groups (id, name, position) VALUES (?, ?, ?)"_s);
        query.addBindValue(record.group.id);
        query.addBindValue(text(record.group.name));
        query.addBindValue(record.position);
        return run(query, "Restoring a group");
    });
    if (!written)
        return;
    const auto at = m_groups.begin() + std::clamp<std::ptrdiff_t>(record.index, 0, static_cast<std::ptrdiff_t>(m_groups.size()));
    m_groups.insert(at, std::move(record.group));
    restore(std::move(record.clips));
}

int ClipStore::clearHistory()
{
    std::vector<qint64> drop;
    for (const Clip& c : m_clips) {
        if (c.group == 0)
            drop.push_back(c.id);
    }
    dropRows(drop);
    return static_cast<int>(drop.size());
}

ClipPayload ClipStore::payload(qint64 id) const
{
    ClipPayload payload;
    const Clip* c = clip(id);
    if (!c)
        return payload;
    if (c->kind == ClipKind::Image) {
        if (imagePending(id))
            m_writer->call([](QSqlDatabase&) {}); // its file is there once that is done
        payload.imagePath = imagePath(id);
    }
    if (!c->truncated() && !c->html && !c->rtf && !c->formats) {
        payload.text = c->text; // all of it is in memory
        return payload;
    }
    m_writer->call([id, &payload](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"SELECT text, html, rtf, formats FROM clips WHERE id = ?"_s);
        query.addBindValue(id);
        if (run(query, "Reading an entry") && query.next()) {
            payload.text = query.value(0).toString();
            payload.html = query.value(1).toByteArray();
            payload.rtf = query.value(2).toByteArray();
            payload.formats = query.value(3).toByteArray();
        }
    });
    return payload;
}

QString ClipStore::value(const QString& key) const
{
    if (!m_open)
        return {};
    return m_writer->call([&key](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"SELECT value FROM state WHERE key = ?"_s);
        query.addBindValue(key);
        return run(query, "Reading a value") && query.next() ? query.value(0).toString() : QString();
    });
}

void ClipStore::setValue(const QString& key, const QString& value)
{
    if (!m_open)
        return;
    m_writer->post([key, value](QSqlDatabase& db) {
        QSqlQuery query(db);
        query.prepare(u"INSERT OR REPLACE INTO state (key, value) VALUES (?, ?)"_s);
        query.addBindValue(key);
        query.addBindValue(text(value));
        run(query, "Saving a value");
    });
}

bool ClipStore::hidden(const Clip& clip) const
{
    const auto it = m_hidden.constFind(clip.id);
    return it != m_hidden.cend() && *it == clip.used && clip.group == 0;
}

int ClipStore::hiddenCount() const
{
    if (m_hidden.isEmpty())
        return 0;
    return static_cast<int>(std::ranges::count_if(m_clips, [this](const Clip& c) { return hidden(c); }));
}

qint64 ClipStore::quickPasteEntry(int number, bool pinnedFirst) const
{
    if (number < 1 || number > 9)
        return 0;
    ClipFilter filter;
    filter.pinnedFirst = pinnedFirst;
    const auto rows = find(filter);
    if (static_cast<std::size_t>(number) > rows.size())
        return 0;
    return m_clips[static_cast<std::size_t>(rows[static_cast<std::size_t>(number - 1)])].id;
}

std::vector<int> ClipStore::find(const ClipFilter& filter, int* pinnedLeading) const
{
    using Category = ClipFilter::Category;
    const ClipMatcher matcher(filter.query, m_clips);
    std::vector<int> rows;
    rows.reserve(m_clips.size());
    const auto matchesType = [](const Clip& c, Category kind) {
        switch (kind) {
        case Category::Text:
            return c.kind == ClipKind::Text;
        case Category::Links:
            return c.kind == ClipKind::Link;
        case Category::Images:
            return c.kind == ClipKind::Image || c.picturesOnly();
        case Category::Files:
            return c.kind == ClipKind::Files || c.kind == ClipKind::Path;
        case Category::All:
        case Category::Group:
            break;
        }
        return true;
    };
    for (std::size_t i = 0; i < m_clips.size(); ++i) {
        const Clip& c = m_clips[i];
        bool shown = true;
        if (filter.screenshots) {
            if (c.kind == ClipKind::Image && c.screenshot && (matcher.empty() || matcher.matches(c)))
                rows.push_back(static_cast<int>(i));
            continue;
        }
        if (matcher.empty() && hidden(c))
            continue; // only a search finds it
        if (filter.category == Category::Group)
            shown = c.group == filter.group && matchesType(c, filter.type);
        else
            shown = matchesType(c, filter.category) && matchesType(c, filter.type);
        if (shown && (matcher.empty() || matcher.matches(c, m_linkTitles)))
            rows.push_back(static_cast<int>(i));
    }
    // A group's entries in their own order; with pinnedFirst, those in
    // "固定" so before the rest (newest first, as they are in clips()).
    // Without pinnedFirst, keyword searches still surface up to
    // kSearchPinnedPromoted matching "固定" entries (note matches first).
    int leading = 0;
    const auto rank = [this](int row) { return m_clips[static_cast<std::size_t>(row)].rank; };
    if (filter.screenshots) { // by when taken, newest first; the later id first on a tie
        std::ranges::stable_sort(rows, [this](int a, int b) {
            const Clip& x = m_clips[static_cast<std::size_t>(a)];
            const Clip& y = m_clips[static_cast<std::size_t>(b)];
            return x.created != y.created ? x.created > y.created : x.id > y.id;
        });
    } else if (filter.category == Category::Group) {
        std::ranges::stable_sort(rows, {}, rank);
    } else if (filter.pinnedFirst) {
        const auto rest = std::ranges::stable_partition(rows, [this](int row) {
            return m_clips[static_cast<std::size_t>(row)].group == kPinned;
        });
        std::ranges::stable_sort(rows.begin(), rest.begin(), {}, rank);
        leading = static_cast<int>(rest.begin() - rows.begin());
    } else if (matcher.hasTerms()) {
        // Only the few promoted pins need ordering. Look up notes outside
        // the comparisons and keep the newest row first on equal ranks.
        struct Pin {
            bool withoutNoteMatch;
            qint64 rank;
            int row;
            auto operator<=>(const Pin&) const = default;
        };
        auto pinned = rows | std::views::filter([&](int row) {
            return m_clips[static_cast<std::size_t>(row)].group == kPinned;
        }) | std::views::transform([&](int row) {
            const Clip& clip = m_clips[static_cast<std::size_t>(row)];
            return Pin {!matcher.matchesNote(clip), clip.rank, row};
        });
        std::array<Pin, kSearchPinnedPromoted> first;
        const auto end = std::ranges::partial_sort_copy(pinned, first).out;
        for (auto it = first.begin(); it != end; ++it) {
            const auto from = rows.begin() + leading;
            const auto found = std::find(from, rows.end(), it->row);
            std::rotate(from, found, found + 1);
            ++leading;
        }
    }
    if (pinnedLeading)
        *pinnedLeading = leading;
    return rows;
}

} // namespace ws
