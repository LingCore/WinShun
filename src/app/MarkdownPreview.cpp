#include "MarkdownPreview.h"

#include "SyntaxSpans.h"
#include "TableRules.h"

#include <QColor>
#include <QFileInfo>
#include <QImageReader>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextTable>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws::markdownpreview {

QString withoutRemoteImages(const QString& source)
{
    // ![words](https://…) and ![words](//…), a title after the address or not.
    static const QRegularExpression inlineImage(u"!\\[([^\\]]*)\\]\\(\\s*<?(?:[a-z][a-z0-9+.-]*:)?//[^)]*\\)"_s,
        QRegularExpression::CaseInsensitiveOption);
    // ![words][name]: where it points is written elsewhere, so any of them.
    static const QRegularExpression referenceImage(u"!\\[([^\\]]*)\\]\\[[^\\]]*\\]"_s);
    // <img src="https://…">, as READMEs write their pictures and badges.
    static const QRegularExpression htmlImage(u"<img\\b[^>]*?\\bsrc\\s*=\\s*[\"']?(?:[a-z][a-z0-9+.-]*:)?//[^>]*>"_s,
        QRegularExpression::CaseInsensitiveOption);
    QString out = source;
    out.replace(inlineImage, u"\\[\\1\\]"_s);
    out.replace(referenceImage, u"\\[\\1\\]"_s);
    out.remove(htmlImage);
    return out;
}

namespace {

constexpr int kMaxCodeBlockLines = 40;
constexpr int kMaxTableDataRows = 32;
constexpr int kMaxListChunkLines = 10;
constexpr qsizetype kMaxListChunkChars = 700;
constexpr int kMaxQuoteChunkLines = 12;
constexpr qsizetype kMaxQuoteChunkChars = 800;

bool isRemoteSrc(QStringView src)
{
    const QString s = src.trimmed().toString();
    if (s.startsWith(u"//"_s))
        return true;
    static const QRegularExpression schemeRe(u"^[a-z][a-z0-9+.-]*:"_s, QRegularExpression::CaseInsensitiveOption);
    if (schemeRe.match(s).hasMatch()) {
        // Windows drive letters like "C:/..." or "file:///..." are local; http/https/data/etc. are not local files.
        if (s.size() >= 2 && s[0].isLetter() && s[1] == u':')
            return false;
        return !s.startsWith(u"file:"_s, Qt::CaseInsensitive);
    }
    return false;
}

QSize lookupImageSize(const QHash<QString, QSize>& cache, const QUrl& base, const QString& rawName)
{
    if (const auto it = cache.constFind(rawName); it != cache.constEnd())
        return *it;
    const QString local = base.resolved(QUrl(rawName)).toLocalFile();
    if (const auto it = cache.constFind(local); it != cache.constEnd())
        return *it;
    return {};
}

QSize probeLocalImageSize(const QUrl& base, const QString& rawSrc, QHash<QString, QSize>& cache, QUrl* resolvedOut = nullptr)
{
    if (rawSrc.isEmpty() || isRemoteSrc(rawSrc))
        return {};
    const QUrl url = base.resolved(QUrl(rawSrc));
    if (resolvedOut)
        *resolvedOut = url;
    if (!url.isLocalFile())
        return {};
    const QString local = url.toLocalFile();
    if (const auto it = cache.constFind(local); it != cache.constEnd()) {
        cache.insert(rawSrc, *it);
        return *it;
    }
    const QSize own = QImageReader(local).size();
    cache.insert(local, own);
    cache.insert(rawSrc, own);
    return own;
}

void collectInlineImageSizes(const QString& text, const QUrl& base, QHash<QString, QSize>& cache)
{
    if (!text.contains(u"!["_s) && !text.contains(u"<img"_s, Qt::CaseInsensitive))
        return;
    static const QRegularExpression mdImg(u"!\\[[^\\]]*\\]\\(\\s*<?([^\\s)>\"']+)>?"_s);
    auto it = mdImg.globalMatch(text);
    while (it.hasNext())
        probeLocalImageSize(base, it.next().captured(1), cache);
    static const QRegularExpression htmlImg(u"<img\\b[^>]*?\\bsrc\\s*=\\s*(?:\"([^\"]+)\"|'([^']+)'|([^\\s>]+))"_s,
        QRegularExpression::CaseInsensitiveOption);
    auto hit = htmlImg.globalMatch(text);
    while (hit.hasNext()) {
        const auto m = hit.next();
        const QString src = !m.captured(1).isEmpty() ? m.captured(1) : !m.captured(2).isEmpty() ? m.captured(2) : m.captured(3);
        probeLocalImageSize(base, src, cache);
    }
}

bool isFenceStart(QStringView line, QChar* marker, int* count, QString* lang)
{
    qsizetype i = 0;
    while (i < line.size() && i < 3 && line[i] == u' ')
        ++i;
    if (i >= line.size() || (line[i] != u'`' && line[i] != u'~'))
        return false;
    const QChar ch = line[i];
    int n = 0;
    while (i + n < line.size() && line[i + n] == ch)
        ++n;
    if (n < 3)
        return false;
    const QStringView rest = line.mid(i + n);
    if (ch == u'`' && rest.contains(u'`'))
        return false; // inline code span like ```foo``` on one line
    if (marker)
        *marker = ch;
    if (count)
        *count = n;
    if (lang)
        *lang = rest.trimmed().toString();
    return true;
}

bool isFenceEnd(QStringView line, QChar marker, int minCount)
{
    qsizetype i = 0;
    while (i < line.size() && i < 3 && line[i] == u' ')
        ++i;
    int n = 0;
    while (i + n < line.size() && line[i + n] == marker)
        ++n;
    if (n < minCount)
        return false;
    return line.mid(i + n).trimmed().isEmpty();
}

int atxHeadingLevel(QStringView line)
{
    qsizetype i = 0;
    while (i < line.size() && i < 3 && line[i] == u' ')
        ++i;
    int hashes = 0;
    while (i + hashes < line.size() && line[i + hashes] == u'#')
        ++hashes;
    if (hashes < 1 || hashes > 6)
        return 0;
    return (i + hashes == line.size() || line[i + hashes] == u' ' || line[i + hashes] == u'\t') ? hashes : 0;
}

bool isAtxHeading(QStringView line)
{
    return atxHeadingLevel(line) > 0;
}

bool isSetextUnderline(QStringView line)
{
    const QStringView t = line.trimmed();
    if (t.isEmpty())
        return false;
    const QChar ch = t.front();
    if (ch != u'=' && ch != u'-')
        return false;
    return std::ranges::all_of(t, [ch](QChar c) { return c == ch; });
}

bool isHorizontalRule(QStringView line)
{
    qsizetype i = 0;
    while (i < line.size() && i < 3 && line[i] == u' ')
        ++i;
    if (i >= line.size())
        return false;
    const QChar ch = line[i];
    if (ch != u'-' && ch != u'*' && ch != u'_')
        return false;
    int count = 0;
    for (; i < line.size(); ++i) {
        if (line[i] == ch)
            ++count;
        else if (line[i] != u' ' && line[i] != u'\t')
            return false;
    }
    return count >= 3;
}

bool isTableSeparator(QStringView line)
{
    const QStringView t = line.trimmed();
    if (!t.contains(u'-') || !t.contains(u'|'))
        return false;
    for (QChar c : t) {
        if (c != u'|' && c != u'-' && c != u':' && c != u' ' && c != u'\t')
            return false;
    }
    return true;
}

bool isListLine(QStringView line, int* indentOut = nullptr)
{
    int indent = 0;
    while (indent < line.size() && line[indent] == u' ')
        ++indent;
    if (indentOut)
        *indentOut = indent;
    if (indent >= line.size())
        return false;
    const QChar c = line[indent];
    if ((c == u'-' || c == u'*' || c == u'+') && indent + 1 < line.size() && (line[indent + 1] == u' ' || line[indent + 1] == u'\t'))
        return true;
    int j = indent;
    while (j < line.size() && line[j].isDigit() && j - indent < 9)
        ++j;
    return j > indent && j + 1 < line.size() && (line[j] == u'.' || line[j] == u')')
        && (line[j + 1] == u' ' || line[j + 1] == u'\t');
}

bool isBlockquoteLine(QStringView line)
{
    qsizetype i = 0;
    while (i < line.size() && i < 3 && line[i] == u' ')
        ++i;
    return i < line.size() && line[i] == u'>';
}

bool isHtmlParagraphWrapper(QStringView line)
{
    const QString t = line.trimmed().toString().toLower();
    return t == u"</p>"_s || t == u"<p>"_s || (t.startsWith(u"<p "_s) && t.endsWith(u'>') && !t.contains(u"<img"_s));
}

struct ParsedImageLine {
    QString src;
    QString alt;
    int hintW = 0;
    int hintH = 0;
};

std::optional<ParsedImageLine> parseStandaloneImage(QStringView line)
{
    const QString t = line.trimmed().toString();
    if (t.isEmpty())
        return std::nullopt;
    // ![alt](path "optional title")
    static const QRegularExpression mdImg(u"^!\\[([^\\]]*)\\]\\(\\s*<?([^\\s)>\"']+)>?(?:\\s+(?:\"[^\"]*\"|'[^']*'))?\\s*\\)$"_s);
    if (const auto m = mdImg.match(t); m.hasMatch()) {
        if (!isRemoteSrc(m.captured(2)))
            return ParsedImageLine {m.captured(2), m.captured(1), 0, 0};
        return std::nullopt;
    }
    // <img ...> (optionally wrapped in <p ...>...</p> on the same line)
    static const QRegularExpression htmlImg(u"^(?:<p\\b[^>]*>\\s*)?<img\\b([^>]+)>\\s*(?:</p>)?$"_s,
        QRegularExpression::CaseInsensitiveOption);
    if (const auto m = htmlImg.match(t); m.hasMatch()) {
        const QString attrs = m.captured(1);
        const auto attr = [&](const QString& name) -> QString {
            const QRegularExpression re(u"\\b"_s + name + u"\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))"_s,
                QRegularExpression::CaseInsensitiveOption);
            const auto am = re.match(attrs);
            if (!am.hasMatch())
                return {};
            return !am.captured(1).isEmpty() ? am.captured(1) : !am.captured(2).isEmpty() ? am.captured(2) : am.captured(3);
        };
        const QString src = attr(u"src"_s);
        if (src.isEmpty() || isRemoteSrc(src))
            return std::nullopt;
        return ParsedImageLine {src, attr(u"alt"_s), attr(u"width"_s).toInt(), attr(u"height"_s).toInt()};
    }
    return std::nullopt;
}

// Convert a Markdown rich chunk to clean rendered plain text (without '#' / '**'
// syntax markers) for selectAll() and off-screen cross-block copy (#755).
QString markdownToPlain(const QString& md)
{
    static const QRegularExpression headingPrefix(u"^[ ]{0,3}#{1,6}[ \\t]+"_s);
    static const QRegularExpression headingSuffix(u"[ \\t]+#+[ \\t]*$"_s);
    static const QRegularExpression quotePrefix(u"^[ ]{0,3}>[ ]?"_s);
    static const QRegularExpression imgInline(u"!\\[([^\\]]*)\\]\\([^)]*\\)"_s);
    static const QRegularExpression linkInline(u"\\[([^\\]]+)\\]\\([^)]*\\)"_s);
    static const QRegularExpression linkRef(u"\\[([^\\]]+)\\]\\[[^\\]]*\\]"_s);
    static const QRegularExpression boldStar(u"\\*\\*([^*]+)\\*\\*"_s);
    static const QRegularExpression boldUnder(u"__([^_]+)__"_s);
    static const QRegularExpression strike(u"~~([^~]+)~~"_s);
    static const QRegularExpression inlineCode(u"`([^`]+)`"_s);
    static const QRegularExpression brTag(u"<br\\s*/?>"_s, QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression htmlTag(u"</?[a-zA-Z][^>]*>"_s);

    const QStringList lines = md.split(u'\n');
    QStringList out;
    out.reserve(lines.size());
    for (QString line : lines) {
        if (isTableSeparator(line) || isSetextUnderline(line))
            continue;
        line.replace(headingPrefix, {});
        line.replace(headingSuffix, {});
        while (quotePrefix.match(line).hasMatch())
            line.replace(quotePrefix, {});
        line.replace(imgInline, u"\\1"_s);
        line.replace(linkInline, u"\\1"_s);
        line.replace(linkRef, u"\\1"_s);
        line.replace(boldStar, u"\\1"_s);
        line.replace(boldUnder, u"\\1"_s);
        line.replace(strike, u"\\1"_s);
        line.replace(inlineCode, u"\\1"_s);
        line.replace(brTag, u" "_s);
        line.replace(htmlTag, {});
        // Unescape common Markdown backslash escapes (\* \[ \] etc.)
        QString unescaped;
        unescaped.reserve(line.size());
        for (qsizetype i = 0; i < line.size(); ++i) {
            if (line[i] == u'\\' && i + 1 < line.size() && QStringView(u"\\`*_{}[]()#+-.!|").contains(line[i + 1]))
                ++i;
            unescaped += line[i];
        }
        // Pipe table row -> tab-separated cells.
        const QString trimmed = unescaped.trimmed();
        if (trimmed.contains(u'|') && (trimmed.startsWith(u'|') || trimmed.endsWith(u'|'))) {
            QString inner = trimmed;
            if (inner.startsWith(u'|'))
                inner.remove(0, 1);
            if (inner.endsWith(u'|'))
                inner.chop(1);
            QStringList cells = inner.split(u'|');
            for (QString& c : cells)
                c = c.trimmed();
            out.append(cells.join(u'\t'));
        } else {
            out.append(unescaped);
        }
    }
    return out.join(u'\n').trimmed();
}

void appendReferencedDefs(QString& text, const QHash<QString, QString>& refDefs)
{
    if (refDefs.isEmpty() || !text.contains(u']'))
        return;
    static const QRegularExpression refUse(u"\\[([^\\]]+)\\](?:\\[([^\\]]*)\\])?"_s);
    QSet<QString> added;
    QStringList defs;
    auto it = refUse.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        const QString label = (!m.captured(2).isEmpty() ? m.captured(2) : m.captured(1)).trimmed().toLower();
        if (added.contains(label))
            continue;
        if (const auto found = refDefs.constFind(label); found != refDefs.constEnd()) {
            added.insert(label);
            defs.append(*found);
        }
    }
    if (!defs.isEmpty())
        text += u"\n\n"_s + defs.join(u'\n');
}

bool isCode(const QTextBlock& block)
{
    const QTextBlockFormat paragraph = block.blockFormat();
    return block.isValid() && (paragraph.hasProperty(QTextFormat::BlockCodeFence) || paragraph.hasProperty(QTextFormat::BlockCodeLanguage));
}

bool applyBlockStyle(QTextDocument& document, const QUrl& base, qreal width, const QHash<QString, QSize>* imageSizes,
    const QColor& link, const QColor& code, const QColor& rule, const QColor& page, qreal line, bool singleBlock)
{
    QList<std::pair<std::pair<int, int>, QTextCharFormat>> spans;
    QList<std::pair<int, std::pair<qreal, qreal>>> margins;
    bool hasImages = false;
    QTextCursor probe(&document);
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const bool fenced = isCode(block);
        probe.setPosition(block.position());
        if (!probe.currentTable()) {
            const int heading = block.blockFormat().headingLevel();
            const qreal above = block.position() == 0 ? 0
                : heading > 0                         ? 14
                : fenced && !isCode(block.previous()) ? 6
                                                      : 0;
            const bool isLast = !block.next().isValid();
            const qreal below = (singleBlock && isLast) ? 0
                : heading > 0                           ? 8
                : fenced                                ? (isCode(block.next()) ? 0 : 10)
                : block.textList()                      ? 3
                                                        : 8;
            if (above > 0 || below > 0)
                margins.append({block.position(), {above, below}});
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            QTextCharFormat format = fragment.charFormat();
            if (format.isImageFormat()) {
                hasImages = true;
                QTextImageFormat image = format.toImageFormat();
                QSize own = imageSizes ? lookupImageSize(*imageSizes, base, image.name()) : QSize();
                if (own.isEmpty() && !imageSizes)
                    own = QImageReader(base.resolved(QUrl(image.name())).toLocalFile()).size();
                if (own.isEmpty())
                    continue;
                const qreal shown = std::min<qreal>(own.width(), std::max<qreal>(1.0, width));
                image.setWidth(shown);
                image.setHeight(own.height() * shown / own.width());
                format = image;
            } else if (fenced || format.fontFixedPitch()) {
                format.setBackground(code);
                format.setFontFamilies(QStringList {u"Consolas"_s});
                format.setFontFixedPitch(true);
            } else if (format.isAnchor()) {
                format.setForeground(link);
            } else {
                continue;
            }
            spans.append({{fragment.position(), fragment.length()}, format});
        }
    }
    const QList<QTextFrame*> frames = document.rootFrame()->childFrames();
    const bool hasTables = std::ranges::any_of(frames, [](QTextFrame* f) { return qobject_cast<QTextTable*>(f) != nullptr; });
    if (spans.isEmpty() && margins.isEmpty() && !hasTables)
        return hasImages;

    QTextCursor cursor(&document);
    cursor.beginEditBlock();
    for (const auto& [at, format] : std::as_const(spans)) {
        cursor.setPosition(at.first);
        cursor.setPosition(at.first + at.second, QTextCursor::KeepAnchor);
        cursor.setCharFormat(format);
    }
    for (const auto& [at, space] : std::as_const(margins)) {
        cursor.setPosition(at);
        QTextBlockFormat paragraph = cursor.blockFormat();
        paragraph.setTopMargin(space.first);
        paragraph.setBottomMargin(space.second);
        cursor.setBlockFormat(paragraph);
    }
    for (QTextFrame* frame : frames) {
        if (auto* table = qobject_cast<QTextTable*>(frame)) {
            QTextTableFormat format = table->format();
            ruleTable(format, rule, page, line);
            format.setCellPadding(6);
            format.setTopMargin(singleBlock ? 2 : 8);
            format.setBottomMargin(singleBlock ? 2 : 10);
            table->setFormat(format);
        }
    }
    cursor.endEditBlock();
    return hasImages;
}

} // namespace

Document prepare(const QString& source, const QUrl& base)
{
    Document doc;
    doc.cleaned = withoutRemoteImages(source);
    if (doc.cleaned.trimmed().isEmpty())
        return doc;

    QString normalized = doc.cleaned;
    normalized.replace(u"\r\n"_s, u"\n"_s);
    normalized.replace(u'\r', u'\n');
    const QStringList lines = normalized.split(u'\n');

    // Pass 1: collect reference link definitions outside fenced code blocks.
    static const QRegularExpression refDefRe(u"^[ ]{0,3}\\[([^\\]]+)\\]:\\s*\\S+"_s);
    QHash<QString, QString> refDefs;
    std::vector<bool> isRefDefLine(static_cast<std::size_t>(lines.size()), false);
    {
        bool inFence = false;
        QChar fenceChar;
        int fenceCount = 0;
        for (qsizetype i = 0; i < lines.size(); ++i) {
            const QString& ln = lines[i];
            if (inFence) {
                if (isFenceEnd(ln, fenceChar, fenceCount))
                    inFence = false;
                continue;
            }
            if (isFenceStart(ln, &fenceChar, &fenceCount, nullptr)) {
                inFence = true;
                continue;
            }
            if (const auto m = refDefRe.match(ln); m.hasMatch()) {
                refDefs.insert(m.captured(1).trimmed().toLower(), ln);
                isRefDefLine[static_cast<std::size_t>(i)] = true;
            }
        }
    }

    const auto pushRich = [&](QString text, qreal topGap, qreal bottomGap, QString customPlain = {}) {
        const QString plain = customPlain.isNull() ? markdownToPlain(text) : customPlain;
        collectInlineImageSizes(text, base, doc.imageSizes);
        appendReferencedDefs(text, refDefs);
        Block b;
        b.kind = BlockKind::Rich;
        b.text = std::move(text);
        b.plain = plain;
        b.topGap = doc.blocks.empty() ? 0 : topGap;
        b.bottomGap = bottomGap;
        doc.blocks.push_back(std::move(b));
    };

    const qsizetype n = lines.size();
    qsizetype i = 0;
    while (i < n) {
        const QString& ln = lines[i];
        if (ln.trimmed().isEmpty() || isRefDefLine[static_cast<std::size_t>(i)] || isHtmlParagraphWrapper(ln)) {
            ++i;
            continue;
        }

        // 1. Fenced code block
        QChar fenceChar;
        int fenceCount = 0;
        QString lang;
        if (isFenceStart(ln, &fenceChar, &fenceCount, &lang)) {
            ++i;
            QStringList codeLines;
            while (i < n && !isFenceEnd(lines[i], fenceChar, fenceCount)) {
                codeLines.append(lines[i]);
                ++i;
            }
            if (i < n)
                ++i; // consume closing fence
            if (codeLines.isEmpty())
                codeLines.append(QString());
            const syntax::Language codeLang = syntax::languageForTag(lang);
            syntax::State codeState;
            for (qsizetype start = 0; start < codeLines.size(); start += kMaxCodeBlockLines) {
                const QStringList chunkLines = codeLines.mid(start, kMaxCodeBlockLines);
                const QString slice = chunkLines.join(u'\n');
                const bool firstSlice = start == 0;
                const bool lastSlice = start + kMaxCodeBlockLines >= codeLines.size();
                Block b;
                b.kind = BlockKind::Code;
                b.text = slice;
                b.plain = slice;
                b.language = firstSlice ? lang : QString();
                if (codeLang != syntax::Language::None) {
                    int offset = 0;
                    for (const QString& codeLine : chunkLines) {
                        for (const syntax::Span& span : syntax::highlight(codeLang, codeLine, codeState)) {
                            b.codeSpans.append(offset + span.start);
                            b.codeSpans.append(span.length);
                            b.codeSpans.append(static_cast<int>(span.kind));
                        }
                        offset += static_cast<int>(codeLine.size()) + 1;
                    }
                }
                b.topGap = doc.blocks.empty() ? 0 : (firstSlice ? 6 : 0);
                b.bottomGap = lastSlice ? 10 : 0;
                doc.blocks.push_back(std::move(b));
            }
            continue;
        }

        // 2. ATX Heading
        if (const int level = atxHeadingLevel(ln); level > 0) {
            const int blockIndex = static_cast<int>(doc.blocks.size());
            pushRich(ln, 14, 8);
            if (static_cast<std::size_t>(blockIndex) < doc.blocks.size()) {
                const QString title = doc.blocks[static_cast<std::size_t>(blockIndex)].plain.trimmed();
                if (!title.isEmpty())
                    doc.headings.push_back({level, title, blockIndex});
            }
            ++i;
            continue;
        }

        // 3. Horizontal rule
        if (isHorizontalRule(ln)) {
            Block b;
            b.kind = BlockKind::Rule;
            b.topGap = doc.blocks.empty() ? 0 : 8;
            b.bottomGap = 10;
            doc.blocks.push_back(std::move(b));
            ++i;
            continue;
        }

        // 4. Standalone local image
        if (const auto img = parseStandaloneImage(ln)) {
            QUrl resolved;
            QSize own = probeLocalImageSize(base, img->src, doc.imageSizes, &resolved);
            if (!own.isEmpty()) {
                QSize shown = own;
                if (img->hintW > 0 && img->hintH > 0)
                    shown = QSize(img->hintW, img->hintH);
                else if (img->hintW > 0)
                    shown = QSize(img->hintW, std::max(1, static_cast<int>(std::lround(double(own.height()) * img->hintW / own.width()))));
                else if (img->hintH > 0)
                    shown = QSize(std::max(1, static_cast<int>(std::lround(double(own.width()) * img->hintH / own.height()))), img->hintH);
                Block b;
                b.kind = BlockKind::Image;
                b.text = img->alt;
                b.plain = img->alt;
                b.imageUrl = resolved;
                b.imageSize = shown;
                b.topGap = doc.blocks.empty() ? 0 : 6;
                b.bottomGap = 10;
                doc.blocks.push_back(std::move(b));
                ++i;
                continue;
            }
            // Broken/missing local image: show alt text if any, skip empty tag.
            if (!img->alt.trimmed().isEmpty())
                pushRich(u"[%1]"_s.arg(img->alt), 0, 8, img->alt);
            ++i;
            continue;
        }

        // 5. GFM Pipe Table
        if (i + 1 < n && ln.contains(u'|') && isTableSeparator(lines[i + 1])) {
            const QString header = ln;
            const QString sep = lines[i + 1];
            i += 2;
            QStringList dataRows;
            while (i < n && !lines[i].trimmed().isEmpty() && lines[i].contains(u'|') && !isFenceStart(lines[i], nullptr, nullptr, nullptr)) {
                dataRows.append(lines[i]);
                ++i;
            }
            if (dataRows.size() <= kMaxTableDataRows) {
                QStringList all {header, sep};
                all.append(dataRows);
                pushRich(all.join(u'\n'), 6, 10);
            } else {
                for (qsizetype start = 0; start < dataRows.size(); start += kMaxTableDataRows) {
                    const QStringList slice = dataRows.mid(start, kMaxTableDataRows);
                    QStringList chunk {header, sep};
                    chunk.append(slice);
                    const QString plain = start == 0 ? markdownToPlain(chunk.join(u'\n')) : markdownToPlain(slice.join(u'\n'));
                    pushRich(chunk.join(u'\n'), start == 0 ? 6 : 2, start + kMaxTableDataRows >= dataRows.size() ? 10 : 4, plain);
                }
            }
            continue;
        }

        // 6. Blockquote
        if (isBlockquoteLine(ln)) {
            QStringList chunk;
            qsizetype chars = 0;
            while (i < n && isBlockquoteLine(lines[i])) {
                const bool emptyQuote = lines[i].trimmed() == u">"_s;
                if (!chunk.isEmpty() && emptyQuote && (chunk.size() >= kMaxQuoteChunkLines || chars >= kMaxQuoteChunkChars)) {
                    pushRich(chunk.join(u'\n'), 4, 8);
                    chunk.clear();
                    chars = 0;
                    ++i;
                    continue;
                }
                chunk.append(lines[i]);
                chars += lines[i].size();
                ++i;
            }
            if (!chunk.isEmpty())
                pushRich(chunk.join(u'\n'), 4, 8);
            continue;
        }

        // 7. Bullet or ordered list (chunked between top-level items so huge lists stay virtualized)
        int firstIndent = 0;
        if (isListLine(ln, &firstIndent)) {
            QStringList chunk;
            qsizetype chars = 0;
            while (i < n) {
                const QString& cur = lines[i];
                if (cur.trimmed().isEmpty()) {
                    // Blank line: continue list only if next non-blank line is a list item or indented continuation.
                    qsizetype next = i + 1;
                    while (next < n && lines[next].trimmed().isEmpty())
                        ++next;
                    int nextIndent = 0;
                    if (next < n && (isListLine(lines[next], &nextIndent) || lines[next].startsWith(u"  "_s) || lines[next].startsWith(u'\t'))) {
                        if (!chunk.isEmpty() && (chunk.size() >= kMaxListChunkLines || chars >= kMaxListChunkChars)
                            && isListLine(lines[next], &nextIndent) && nextIndent <= firstIndent) {
                            pushRich(chunk.join(u'\n'), 0, 4);
                            chunk.clear();
                            chars = 0;
                        } else {
                            chunk.append(QString());
                        }
                        i = next;
                        continue;
                    }
                    break;
                }
                if (isFenceStart(cur, nullptr, nullptr, nullptr) || isAtxHeading(cur) || isHorizontalRule(cur) || isBlockquoteLine(cur))
                    break;
                int curIndent = 0;
                const bool startsItem = isListLine(cur, &curIndent);
                if (startsItem && curIndent <= firstIndent && !chunk.isEmpty()
                    && (chunk.size() >= kMaxListChunkLines || chars >= kMaxListChunkChars)) {
                    pushRich(chunk.join(u'\n'), 0, 4);
                    chunk.clear();
                    chars = 0;
                }
                chunk.append(cur);
                chars += cur.size();
                ++i;
            }
            if (!chunk.isEmpty())
                pushRich(chunk.join(u'\n'), 0, 8);
            continue;
        }

        // 8. Paragraph (or Setext heading)
        QStringList para;
        para.append(ln);
        ++i;
        if (i < n && isSetextUnderline(lines[i])) {
            const int level = lines[i].trimmed().startsWith(u'=') ? 1 : 2;
            para.append(lines[i]);
            ++i;
            const int blockIndex = static_cast<int>(doc.blocks.size());
            pushRich(para.join(u'\n'), 14, 8);
            if (static_cast<std::size_t>(blockIndex) < doc.blocks.size()) {
                const QString title = doc.blocks[static_cast<std::size_t>(blockIndex)].plain.trimmed();
                if (!title.isEmpty())
                    doc.headings.push_back({level, title, blockIndex});
            }
            continue;
        }
        while (i < n) {
            const QString& cur = lines[i];
            if (cur.trimmed().isEmpty() || isRefDefLine[static_cast<std::size_t>(i)] || isHtmlParagraphWrapper(cur)
                || isFenceStart(cur, nullptr, nullptr, nullptr) || isAtxHeading(cur) || isHorizontalRule(cur)
                || isBlockquoteLine(cur) || isListLine(cur) || parseStandaloneImage(cur).has_value()
                || (i + 1 < n && cur.contains(u'|') && isTableSeparator(lines[i + 1])))
                break;
            para.append(cur);
            ++i;
        }
        pushRich(para.join(u'\n'), 0, 8);
    }
    return doc;
}

bool styleBlock(QTextDocument& document, const QUrl& base, qreal width, const QHash<QString, QSize>& imageSizes,
    const QColor& link, const QColor& code, const QColor& rule, const QColor& page, qreal line)
{
    return applyBlockStyle(document, base, width, &imageSizes, link, code, rule, page, line, true);
}

void resizeBlockImages(QTextDocument& document, const QUrl& base, qreal width, const QHash<QString, QSize>& imageSizes)
{
    if (width <= 0)
        return;
    QList<std::pair<std::pair<int, int>, QTextCharFormat>> updates;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const QTextCharFormat format = fragment.charFormat();
            if (!format.isImageFormat())
                continue;
            QTextImageFormat image = format.toImageFormat();
            const QSize own = lookupImageSize(imageSizes, base, image.name());
            if (own.isEmpty())
                continue;
            const qreal shown = std::min<qreal>(own.width(), width);
            const qreal height = own.height() * shown / own.width();
            if (std::abs(image.width() - shown) < 0.5 && std::abs(image.height() - height) < 0.5)
                continue;
            image.setWidth(shown);
            image.setHeight(height);
            updates.append({{fragment.position(), fragment.length()}, image});
        }
    }
    if (updates.isEmpty())
        return;
    QTextCursor cursor(&document);
    cursor.beginEditBlock();
    for (const auto& [at, format] : std::as_const(updates)) {
        cursor.setPosition(at.first);
        cursor.setPosition(at.first + at.second, QTextCursor::KeepAnchor);
        cursor.setCharFormat(format);
    }
    cursor.endEditBlock();
}

void style(QTextDocument& document, const QUrl& base, qreal width, const QColor& link, const QColor& code, const QColor& rule,
    const QColor& page, qreal line)
{
    applyBlockStyle(document, base, width, nullptr, link, code, rule, page, line, false);
}

} // namespace ws::markdownpreview
