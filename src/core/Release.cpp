#include "Release.h"
#include "Download.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::release {

namespace {

QList<int> numbers(const QString& version)
{
    const QString core = normalized(version).section(u'-', 0, 0);
    QList<int> parts;
    for (const QString& part : core.split(u'.'))
        parts.append(part.toInt()); // not a number: 0
    return parts;
}

bool isHan(char32_t c)
{
    return c >= 0x3400 && c <= 0x9FFF;
}

bool containsHan(QStringView text)
{
    for (const char32_t c : text.toUcs4())
        if (isHan(c))
            return true;
    return false;
}

// "🔍", "🖥️" (with a variation selector or zero-width joiners). Plain ASCII
// (#, *, digits) does not count, though Unicode calls some of it emoji.
bool isEmoji(QStringView text)
{
    if (text.isEmpty())
        return false;
    for (const char32_t c : text.toUcs4()) {
        const bool joiner = c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F);
        const bool pictograph = (c >= 0x2190 && c <= 0x2BFF) || (c >= 0x1F000 && c <= 0x1FAFF);
        if (!joiner && !pictograph)
            return false;
    }
    return true;
}

// "中文……。English…": split after a Chinese full stop when no Han
// character follows any more.
std::optional<std::pair<QString, QString>> splitLanguages(const QString& text)
{
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] != u'。' && text[i] != u'！' && text[i] != u'？')
            continue;
        const QString rest = text.mid(i + 1).trimmed();
        if (!rest.isEmpty() && !containsHan(rest))
            return std::pair {text.left(i + 1).trimmed(), rest};
    }
    return std::nullopt;
}

// Qt's Markdown draws a `code` span in the system's fixed font, which is
// Courier New: thin and out of place among the update dialog's words. The
// span's text comes without its backticks, its punctuation escaped so that
// `*.ts` stays as written.
QString withoutCodeSpans(const QString& text)
{
    static const QRegularExpression span(u"(?<!`)(`+)(?!`)(.+?)(?<!`)\\1(?!`)"_s);
    QString out;
    qsizetype done = 0;
    for (auto matches = span.globalMatch(text); matches.hasNext();) {
        const QRegularExpressionMatch match = matches.next();
        out += QStringView(text).mid(done, match.capturedStart() - done);
        for (const QChar c : match.capturedView(2).trimmed()) {
            if (c.unicode() < 128 && !c.isLetterOrNumber() && !c.isSpace())
                out += u'\\';
            out += c;
        }
        done = match.capturedEnd();
    }
    out += QStringView(text).mid(done);
    return out;
}

} // namespace

QString normalized(const QString& tag)
{
    const QString t = tag.trimmed();
    return t.startsWith(u'v', Qt::CaseInsensitive) ? t.mid(1) : t;
}

bool isNewer(const QString& candidate, const QString& base)
{
    const QList<int> a = numbers(candidate);
    const QList<int> b = numbers(base);
    for (qsizetype i = 0; i < std::max(a.size(), b.size()); ++i) {
        const int x = a.value(i);
        const int y = b.value(i);
        if (x != y)
            return x > y;
    }
    return false;
}

std::optional<Info> parse(const QByteArray& json)
{
    const QJsonObject release = QJsonDocument::fromJson(json).object();
    const QString tag = release.value(u"tag_name"_s).toString();
    if (tag.isEmpty())
        return std::nullopt;
    Info info;
    info.version = normalized(tag);
    info.pageUrl = release.value(u"html_url"_s).toString();
    info.notes = release.value(u"body"_s).toString();
    info.published = QDateTime::fromString(release.value(u"published_at"_s).toString(), Qt::ISODateWithMs);
    if (info.published.isValid())
        info.published = info.published.toUTC();
    for (const QJsonValue& value : release.value(u"assets"_s).toArray()) {
        const QJsonObject a = value.toObject();
        Asset asset;
        asset.name = a.value(u"name"_s).toString();
        asset.url = a.value(u"browser_download_url"_s).toString();
        for (const QJsonValue& mirror : a.value(u"mirrors"_s).toArray())
            if (mirror.isString())
                asset.mirrors.append(mirror.toString());
        asset.size = static_cast<qint64>(a.value(u"size"_s).toDouble());
        const QString digest = a.value(u"digest"_s).toString().trimmed();
        static const QRegularExpression sha256(u"^sha256:([0-9a-fA-F]{64})$"_s);
        if (const QRegularExpressionMatch m = sha256.match(digest); m.hasMatch())
            asset.sha256 = m.captured(1).toLower();
        info.assets.append(asset);
    }
    return info;
}

Push push(const QString& notes)
{
    static const QRegularExpression line(u"^[ \\t]*<!--[ \\t]*winshun-push[ \\t]+now[ \\t]*-->[ \\t]*\\r?$"_s,
        QRegularExpression::MultilineOption | QRegularExpression::CaseInsensitiveOption);
    return line.match(notes).hasMatch() ? Push::Now : Push::Normal;
}

bool announceDue(const Info& info, int slotSeconds, const QDateTime& now)
{
    if (push(info.notes) == Push::Now || !info.published.isValid())
        return true;
    const int slot = std::clamp(slotSeconds, 0, kRolloutSeconds);
    return info.published.addSecs(slot) <= now;
}

bool badgeVisible(const Info& info, int slotSeconds, const QDateTime& now,
    const QString& promptedVersion, const QString& skippedVersion)
{
    if (info.version.isEmpty() || skippedVersion == info.version)
        return false;
    return promptedVersion == info.version || announceDue(info, slotSeconds, now);
}

bool noticeDue(const Info& info, int slotSeconds, const QDateTime& now, const QString& promptedVersion,
    const QDateTime& promptedAt, const QString& skippedVersion, bool showable, bool wanted,
    const QDateTime& notifiedAt)
{
    if (!showable || info.version.isEmpty() || skippedVersion == info.version || !announceDue(info, slotSeconds, now))
        return false;
    const bool urgent = push(info.notes) == Push::Now;
    if (!urgent && (!wanted || (notifiedAt.isValid() && notifiedAt.secsTo(now) < kRemindSeconds)))
        return false;
    const int interval = urgent ? kRemindSecondsNow : kRemindSeconds;
    return promptedVersion != info.version || !promptedAt.isValid() || promptedAt.secsTo(now) >= interval;
}

Answer judge(int status, const QByteArray& body, const QString& current, std::optional<Info>* newer)
{
    if (newer)
        newer->reset();
    if (status == 204)
        return Answer::UpToDate;
    const std::optional<Info> latest = status == 200 ? parse(body) : std::nullopt;
    if (!latest)
        return Answer::Invalid;
    if (!isNewer(latest->version, current))
        return Answer::UpToDate;
    if (newer)
        *newer = latest;
    return Answer::Newer;
}

bool sameVersion(const QString& a, const QString& b)
{
    return !a.trimmed().isEmpty() && !b.trimmed().isEmpty() && !isNewer(a, b) && !isNewer(b, a);
}

std::optional<Asset> packageAsset(const Info& info, Package package)
{
    if (info.assets.size() != 1)
        return std::nullopt;
    const Asset& asset = info.assets.first();
    const QString suffix = package == Package::Setup ? u"-x64-setup.exe"_s : u"-x64-portable.zip"_s;
    if (!asset.name.startsWith(u"WinShun-"_s) || !asset.name.endsWith(suffix) || asset.size <= 0
        || asset.sha256.isEmpty())
        return std::nullopt;
    return asset;
}

bool loopbackHttpUrl(const QString& url)
{
    const QUrl u(url);
    const QString host = u.host().toLower();
    return u.isValid() && u.scheme() == u"http" && (host == u"127.0.0.1" || host == u"localhost" || host == u"::1");
}

QStringList downloadUrls(const Asset& asset, bool loopbackHttp)
{
    QStringList urls;
    for (const QString& url : download::sources(asset.url, asset.mirrors)) {
        const QUrl u(url, QUrl::StrictMode);
        const bool https = u.isValid() && u.scheme() == u"https" && !u.host().isEmpty();
        if ((https || (loopbackHttp && loopbackHttpUrl(url))) && !urls.contains(url))
            urls.append(url);
    }
    return urls;
}

QString releasePage(const QString& pageUrl)
{
    const QUrl u(pageUrl, QUrl::StrictMode);
    if (pageUrl.startsWith(u"https://lcstp.com/"_s) && u.isValid() && u.host() == u"lcstp.com" && u.userInfo().isEmpty())
        return pageUrl;
    return QString::fromLatin1(kProjectPage);
}

QString summary(const QString& notes, bool chinese)
{
    const QStringList lines = notes.split(u'\n');
    qsizetype start = 0;
    while (start < lines.size() && lines[start].trimmed().isEmpty())
        ++start;
    if (start == lines.size() || lines[start].startsWith(u'#'))
        return {};
    QStringList paragraph;
    for (qsizetype i = start; i < lines.size() && !lines[i].trimmed().isEmpty(); ++i)
        paragraph.append(lines[i].trimmed());
    const QString text = paragraph.join(u' ');
    const auto halves = splitLanguages(text);
    if (!halves)
        return withoutCodeSpans(text);
    return withoutCodeSpans(chinese ? halves->first : halves->second);
}

QList<Highlight> highlights(const QString& notes, bool chinese)
{
    const QStringList lines = notes.split(u'\n');
    qsizetype start = -1;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines[i].startsWith(u"## "_s) && lines[i].contains(u"what's new"_s, Qt::CaseInsensitive)) {
            start = i;
            break;
        }
    }
    if (start < 0)
        return {};

    struct Item {
        QString zh;
        QStringList en;
    };
    QList<Item> items;
    for (qsizetype i = start + 1; i < lines.size(); ++i) {
        QString line = lines[i];
        if (line.endsWith(u'\r'))
            line.chop(1);
        if (line.startsWith(u'#'))
            break;
        if (line.startsWith(u"- "_s))
            items.append({line.mid(2).trimmed(), {}});
        else if (!items.isEmpty() && (line.startsWith(u' ') || line.startsWith(u'\t')) && !line.trimmed().isEmpty())
            items.last().en.append(line.trimmed());
    }

    QList<Highlight> result;
    for (const Item& item : items) {
        Highlight h;
        QString zh = item.zh;
        // The leading emoji becomes the bullet, for the English line as well.
        if (const qsizetype space = zh.indexOf(u' '); space > 0 && isEmoji(QStringView(zh).left(space))) {
            h.symbol = zh.left(space);
            zh = zh.mid(space + 1);
        }
        h.text = withoutCodeSpans(chinese || item.en.isEmpty() ? zh : item.en.join(u' '));
        result.append(h);
    }
    return result;
}

} // namespace ws::release
