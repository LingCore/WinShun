#pragma once

#include <QString>

class QColor;
class QTextDocument;
class QUrl;

// A Markdown file shown as it reads (GitHub #691): what the preview's text
// view is given, and what is done to its document afterwards.
namespace ws::markdownpreview {

// Files longer than this stay source: laying one out takes the window's thread.
inline constexpr qsizetype kMostChars = 200'000;

// The source with no picture from the internet, each in its place as its own
// words: looking at a file must not fetch anything.
QString withoutRemoteImages(const QString& source);

// The view's document once it has the source: pictures of the file's folder
// (`base`) no wider than `width`, links in `link`, code on `code`, tables
// ruled in `rule` over `page`, their lines `line` thick (ws::ruleTable).
void style(QTextDocument& document, const QUrl& base, qreal width, const QColor& link, const QColor& code, const QColor& rule,
    const QColor& page, qreal line);

} // namespace ws::markdownpreview
