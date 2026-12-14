#include "MarkdownPreview.h"

#include <QColor>
#include <QImageReader>
#include <QList>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextTable>
#include <QUrl>

#include <algorithm>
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

bool isCode(const QTextBlock& block)
{
    const QTextBlockFormat paragraph = block.blockFormat();
    return block.isValid() && (paragraph.hasProperty(QTextFormat::BlockCodeFence) || paragraph.hasProperty(QTextFormat::BlockCodeLanguage));
}

} // namespace

void style(QTextDocument& document, const QUrl& base, qreal width, const QColor& link, const QColor& code, const QColor& rule)
{
    // Gathered first: a format set splits and joins the fragments being walked.
    QList<std::pair<std::pair<int, int>, QTextCharFormat>> spans;
    QList<std::pair<int, std::pair<qreal, qreal>>> margins; // a block's position: above, below
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const bool fenced = isCode(block);
        // The importer sets no space between paragraphs: a page as it reads
        // has some, more round a heading and a block of code.
        if (!QTextCursor(block).currentTable()) {
            const qreal above = block.blockFormat().headingLevel() > 0 ? 14 : fenced && !isCode(block.previous()) ? 6 : 0;
            const qreal below = block.blockFormat().headingLevel() > 0 ? 8
                : fenced                                          ? (isCode(block.next()) ? 0 : 10)
                : block.textList()                                ? 3
                                                                  : 8;
            margins.append({block.position(), {block.position() == 0 ? 0 : above, below}});
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            QTextCharFormat format = fragment.charFormat();
            if (format.isImageFormat()) {
                QTextImageFormat image = format.toImageFormat();
                const QSize own = QImageReader(base.resolved(QUrl(image.name())).toLocalFile()).size();
                if (own.isEmpty())
                    continue;
                const qreal shown = std::min<qreal>(own.width(), width);
                image.setWidth(shown);
                image.setHeight(own.height() * shown / own.width());
                format = image;
            } else if (fenced || format.fontFixedPitch()) {
                // The view draws no block's background: each piece has it.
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
    for (QTextFrame* frame : document.rootFrame()->childFrames()) {
        if (auto* table = qobject_cast<QTextTable*>(frame)) {
            QTextTableFormat format = table->format();
            format.setBorder(1);
            format.setBorderBrush(rule);
            format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
            format.setBorderCollapse(true);
            format.setCellPadding(6);
            format.setCellSpacing(0);
            format.setTopMargin(8);
            format.setBottomMargin(10);
            table->setFormat(format);
        }
    }
    cursor.endEditBlock();
}

} // namespace ws::markdownpreview
