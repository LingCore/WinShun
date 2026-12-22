#include "LinkPage.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QUrl>

#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws::linkpage {

namespace {

constexpr qsizetype kScanned = 600'000; // characters of a page looked through: its head is well within
constexpr qsizetype kCharsetWithin = 4096; // bytes in which a page names its charset (the HTML standard: 1024)
constexpr UINT kGb18030 = 54936; // GBK and GB2312 are within it

// Through Windows rather than QStringDecoder: Qt without ICU (as Win顺 is
// built) knows only Unicode's own encodings.
QString fromCodePage(QByteArrayView bytes, UINT codePage)
{
    if (bytes.isEmpty())
        return {};
    const int size = static_cast<int>(bytes.size());
    const int length = ::MultiByteToWideChar(codePage, 0, bytes.data(), size, nullptr, 0);
    if (length <= 0)
        return {};
    QString text(length, Qt::Uninitialized);
    ::MultiByteToWideChar(codePage, 0, bytes.data(), size, reinterpret_cast<wchar_t*>(text.data()), length);
    return text;
}

// The Windows code page of a charset as pages name it; CP_UTF8 for UTF-8, 0
// for one not known here.
UINT codePageOf(const QString& charset)
{
    static const QHash<QString, UINT> pages {
        {u"utf-8"_s, CP_UTF8}, {u"utf8"_s, CP_UTF8},
        {u"gbk"_s, kGb18030}, {u"gb2312"_s, kGb18030}, {u"gb18030"_s, kGb18030}, {u"cp936"_s, kGb18030},
        {u"x-gbk"_s, kGb18030}, {u"gb_2312-80"_s, kGb18030},
        {u"big5"_s, 950}, {u"big5-hkscs"_s, 950},
        {u"shift_jis"_s, 932}, {u"shift-jis"_s, 932}, {u"sjis"_s, 932}, {u"x-sjis"_s, 932}, {u"windows-31j"_s, 932},
        {u"euc-jp"_s, 20932}, {u"euc-kr"_s, 949}, {u"ks_c_5601-1987"_s, 949},
        {u"iso-8859-1"_s, 1252}, {u"latin1"_s, 1252}, {u"us-ascii"_s, 1252},
        {u"iso-8859-2"_s, 28592}, {u"iso-8859-5"_s, 28595}, {u"iso-8859-9"_s, 1254}, {u"iso-8859-15"_s, 28605},
        {u"koi8-r"_s, 20866}, {u"koi8-u"_s, 21866},
    };
    if (const auto known = pages.constFind(charset); known != pages.constEnd())
        return *known;
    static const QRegularExpression windows(u"^(?:windows|cp)-?(125[0-8]|874)$"_s);
    if (const auto match = windows.match(charset); match.hasMatch())
        return match.captured(1).toUInt();
    return 0;
}

QString charsetIn(QStringView text)
{
    static const QRegularExpression pattern(uR"re(charset\s*=\s*["']?([A-Za-z0-9_.:-]+))re"_s,
        QRegularExpression::CaseInsensitiveOption);
    return pattern.matchView(text).captured(1).toLower();
}

QString decoded(QByteArrayView body, QStringView contentType)
{
    if (body.startsWith("\xEF\xBB\xBF"))
        return QString::fromUtf8(body.sliced(3));
    QString charset = charsetIn(contentType);
    if (charset.isEmpty()) // the page's own word for it: <meta charset="gbk">, or in its http-equiv
        charset = charsetIn(QString::fromLatin1(body.first(std::min(body.size(), kCharsetWithin))));
    const UINT page = codePageOf(charset);
    if (page == CP_UTF8)
        return QString::fromUtf8(body);
    if (page != 0)
        return fromCodePage(body, page);
    // None named, or one not known: UTF-8 when the bytes are that (a last
    // character cut short by the read is no error to the decoder), else a
    // Chinese site's.
    QStringDecoder utf8(QStringConverter::Utf8);
    const QString text = utf8(body);
    return utf8.hasError() ? fromCodePage(body, kGb18030) : text;
}

// "&amp;" as "&", "&#8212;" as its character: the ones titles are written with.
QString unescaped(const QString& text)
{
    if (!text.contains(u'&'))
        return text;
    static const QHash<QString, QString> named {
        {u"amp"_s, u"&"_s}, {u"lt"_s, u"<"_s}, {u"gt"_s, u">"_s}, {u"quot"_s, u"\""_s}, {u"apos"_s, u"'"_s},
        {u"nbsp"_s, u" "_s}, {u"ensp"_s, u" "_s}, {u"emsp"_s, u" "_s}, {u"thinsp"_s, u" "_s},
        {u"mdash"_s, u"—"_s}, {u"ndash"_s, u"–"_s}, {u"hellip"_s, u"…"_s}, {u"middot"_s, u"·"_s}, {u"bull"_s, u"•"_s},
        {u"laquo"_s, u"«"_s}, {u"raquo"_s, u"»"_s}, {u"ldquo"_s, u"“"_s}, {u"rdquo"_s, u"”"_s},
        {u"lsquo"_s, u"‘"_s}, {u"rsquo"_s, u"’"_s}, {u"copy"_s, u"©"_s}, {u"reg"_s, u"®"_s}, {u"trade"_s, u"™"_s},
    };
    static const QRegularExpression entity(u"&(#[0-9]{1,7}|#[xX][0-9A-Fa-f]{1,6}|[A-Za-z]{2,8});"_s);
    QString out;
    out.reserve(text.size());
    qsizetype from = 0;
    for (auto found = entity.globalMatch(text); found.hasNext();) {
        const QRegularExpressionMatch match = found.next();
        out += QStringView(text).mid(from, match.capturedStart() - from);
        from = match.capturedEnd();
        const QString name = match.captured(1);
        if (name.startsWith(u'#')) {
            const bool hex = name.size() > 1 && (name[1] == u'x' || name[1] == u'X');
            const uint code = hex ? name.mid(2).toUInt(nullptr, 16) : name.mid(1).toUInt();
            if (code >= 0x20 && code <= 0x10FFFF && !(code >= 0xD800 && code <= 0xDFFF))
                out += QString::fromUcs4(reinterpret_cast<const char32_t*>(&code), 1);
            else
                out += u' ';
        } else if (const auto known = named.constFind(name); known != named.constEnd()) {
            out += *known;
        } else {
            out += match.capturedView(); // not one known here: as written
        }
    }
    out += QStringView(text).mid(from);
    return out;
}

// One line of at most `length` characters: markup out, entities read, runs
// of white space as one space; cut ones end in an ellipsis.
QString tidied(QString text, qsizetype length)
{
    static const QRegularExpression tag(u"<[^>]{0,256}>"_s);
    text.remove(tag);
    text = unescaped(text);
    for (QChar& c : text) {
        if (c.category() == QChar::Other_Control || c == QChar(0x00A0) || c == QChar(0x3000))
            c = u' ';
    }
    text = text.simplified();
    if (text.size() > length) {
        qsizetype cut = length - 1;
        if (text[cut - 1].isHighSurrogate())
            --cut; // not half a character
        text = text.left(cut).trimmed() + u"…"_s;
    }
    return text;
}

// Whichever quoting it had: "x", 'x' or x.
QString valueOf(const QRegularExpressionMatch& attribute)
{
    return attribute.captured(2) + attribute.captured(3) + attribute.captured(4);
}

// What the HTML Format's fragment is: between its two marks.
QString fragmentOf(QByteArrayView html)
{
    constexpr QByteArrayView start("<!--StartFragment-->");
    constexpr QByteArrayView end("<!--EndFragment-->");
    const qsizetype from = html.indexOf(start);
    const qsizetype to = html.lastIndexOf(end);
    if (from < 0 || to < from)
        return {};
    return QString::fromUtf8(html.sliced(from + start.size(), to - from - start.size())).trimmed();
}

// The same page, however each was written: the scheme a "www." one lacks,
// a last slash.
bool sameAddress(QStringView a, QStringView b)
{
    const auto plain = [](QStringView text) {
        QString s = text.trimmed().toString();
        if (s.startsWith(u"www.", Qt::CaseInsensitive))
            s.prepend(u"https://"_s);
        while (s.endsWith(u'/'))
            s.chop(1);
        return s;
    };
    return plain(a) == plain(b);
}

bool looksLikeAddress(QStringView text)
{
    static const QRegularExpression address(uR"re(^(?:[a-z][a-z0-9+.-]*://|www\.)\S+$)re"_s,
        QRegularExpression::CaseInsensitiveOption);
    return address.matchView(text).hasMatch();
}

} // namespace

QString address(QStringView link)
{
    QString text = link.trimmed().toString();
    if (text.startsWith(u"www.", Qt::CaseInsensitive))
        text.prepend(u"https://"_s);
    else if (!text.startsWith(u"http://", Qt::CaseInsensitive) && !text.startsWith(u"https://", Qt::CaseInsensitive))
        return {};
    const QUrl url(text, QUrl::TolerantMode);
    return url.isValid() && !url.host().isEmpty() ? text : QString();
}

QString host(QStringView link)
{
    const QString asked = address(link);
    if (asked.isEmpty())
        return {};
    QString name = QUrl(asked, QUrl::TolerantMode).host();
    if (name.startsWith(u"www.", Qt::CaseInsensitive))
        name.remove(0, 4);
    return name;
}

QString shortAddress(QStringView link)
{
    QStringView rest = link.trimmed();
    for (const QStringView lead : {QStringView(u"https://"), QStringView(u"http://"), QStringView(u"www.")}) {
        if (rest.startsWith(lead, Qt::CaseInsensitive))
            rest = rest.sliced(lead.size());
    }
    if (rest.endsWith(u'/'))
        rest.chop(1);
    return rest.toString();
}

QString copiedTitle(QByteArrayView html, QStringView link)
{
    if (html.isEmpty() || link.trimmed().isEmpty())
        return {};
    const QString fragment = fragmentOf(html);
    // One link and nothing else: <a href="...">its words</a>.
    static const QRegularExpression anchor(uR"re(^<a\b((?:[^>"']|"[^"]*"|'[^']*')*)>(.*)</a>$)re"_s,
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = anchor.match(fragment);
    if (!match.hasMatch())
        return {};
    const QString inner = match.captured(2);
    static const QRegularExpression another(uR"re(<a\b)re"_s, QRegularExpression::CaseInsensitiveOption);
    if (inner.contains(another))
        return {};
    static const QRegularExpression href(uR"re((?<![\w-])(href)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))re"_s,
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch target = href.match(match.captured(1));
    if (!target.hasMatch() || !sameAddress(unescaped(valueOf(target)), link))
        return {};
    const QString title = tidied(inner, kTitleLength);
    if (title.isEmpty() || sameAddress(title, link) || looksLikeAddress(title))
        return {};
    return title;
}

Page read(QByteArrayView body, QStringView contentType)
{
    const QString text = decoded(body, contentType).left(kScanned);
    QString ogTitle, twitterTitle, ogDescription, description, twitterDescription;
    static const QRegularExpression metaTag(uR"re(<meta\b((?:[^>"']|"[^"]*"|'[^']*')*)>)re"_s,
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression attribute(
        uR"re((?<![\w-])(name|property|content)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))re"_s,
        QRegularExpression::CaseInsensitiveOption);
    for (auto tags = metaTag.globalMatch(text); tags.hasNext();) {
        const QString inside = tags.next().captured(1);
        QString key, content;
        for (auto attributes = attribute.globalMatch(inside); attributes.hasNext();) {
            const QRegularExpressionMatch a = attributes.next();
            if (a.captured(1).compare(u"content", Qt::CaseInsensitive) == 0)
                content = valueOf(a);
            else if (key.isEmpty())
                key = valueOf(a).trimmed().toLower();
        }
        if (content.trimmed().isEmpty())
            continue;
        QString* const wanted = key == u"og:title" ? &ogTitle
            : key == u"twitter:title" ? &twitterTitle
            : key == u"og:description" ? &ogDescription
            : key == u"description" ? &description
            : key == u"twitter:description" ? &twitterDescription
                                            : nullptr;
        if (wanted && wanted->isEmpty()) // the first of each
            *wanted = content;
    }
    Page page;
    page.title = tidied(!ogTitle.isEmpty() ? ogTitle : twitterTitle, kTitleLength);
    if (page.title.isEmpty()) {
        static const QRegularExpression titleTag(uR"re(<title\b[^>]*>(.*?)</title\s*>)re"_s,
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
        page.title = tidied(titleTag.match(text).captured(1), kTitleLength);
    }
    page.summary = tidied(!ogDescription.isEmpty() ? ogDescription : !description.isEmpty() ? description : twitterDescription,
        kSummaryLength);
    if (page.summary == page.title)
        page.summary.clear(); // said once
    return page;
}

} // namespace ws::linkpage
