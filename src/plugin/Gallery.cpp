#include "Gallery.h"

#include "Catalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QTemporaryFile>
#include <QUrl>

#include <windows.h>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace ws::plugin::gallery {

namespace {

bool isWeb(const QString& address)
{
    return address.startsWith(u"https://"_s, Qt::CaseInsensitive) || address.startsWith(u"http://"_s, Qt::CaseInsensitive);
}

QString localPath(const QString& source)
{
    return source.startsWith(u"file:"_s, Qt::CaseInsensitive) ? QUrl(source).toLocalFile() : source;
}

// A string, or {zh, zh_TW, en, ru}.
Text textOf(const QJsonValue& value)
{
    if (value.isString()) {
        const QString s = value.toString();
        return Text {s, s, s, s};
    }
    return Text::fromObject(value.toObject());
}

// Single-line display text for pricing metadata: control chars and newlines
// collapse to spaces so untrusted list entries cannot break tile layout.
QString cleanInlineText(QString s, qsizetype maxChars)
{
    QString out;
    out.reserve(std::min(s.size(), maxChars));
    bool prevSpace = true;
    for (const QChar c : s) {
        const bool space = c.isSpace() || c.unicode() < 0x20 || c.unicode() == 0x7F;
        if (space) {
            if (!prevSpace && out.size() < maxChars) {
                out.push_back(u' ');
                prevSpace = true;
            }
            continue;
        }
        if (out.size() >= maxChars)
            break;
        out.push_back(c);
        prevSpace = false;
    }
    if (!out.isEmpty() && out.back() == u' ')
        out.chop(1);
    return out;
}

Text cleanInline(Text t, qsizetype maxChars)
{
    t.zh = cleanInlineText(std::move(t.zh), maxChars);
    t.en = cleanInlineText(std::move(t.en), maxChars);
    t.ru = cleanInlineText(std::move(t.ru), maxChars);
    t.zhTw = cleanInlineText(std::move(t.zhTw), maxChars);
    return t;
}

QStringList stringsOf(const QJsonValue& value)
{
    QStringList out;
    for (const QJsonValue v : value.toArray()) {
        if (v.isString() && !v.toString().isEmpty())
            out.push_back(v.toString());
    }
    return out;
}

// A package's address as the list has it, made whole: one beside a list
// read from a file may be a file too (or relative to it); one from a list
// fetched from the web must be https.
QString packageAddress(const QString& given, const QString& source)
{
    if (given.isEmpty())
        return {};
    if (isWeb(source)) {
        const QString address = QUrl(source).resolved(QUrl(given)).toString();
        return address.startsWith(u"https://"_s, Qt::CaseInsensitive) ? address : QString();
    }
    if (isWeb(given))
        return given;
    const QString path = localPath(given);
    if (QDir::isAbsolutePath(path))
        return QDir::toNativeSeparators(path);
    return QDir::toNativeSeparators(QFileInfo(localPath(source)).absoluteDir().filePath(path));
}

bool isSha256(const QString& hex)
{
    if (hex.size() != 64)
        return false;
    for (const QChar c : hex) {
        if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f')))
            return false;
    }
    return true;
}

std::optional<Program> programOf(const QJsonValue& runtime)
{
    const QString name = runtime.toObject().value(u"program"_s).toString();
    if (name.isEmpty() || runtime.toObject().value(u"mode"_s).toString() == u"zero-code")
        return std::nullopt;
    if (name == u"python")
        return Program::Python;
    if (name == u"pwsh")
        return Program::Pwsh;
    if (name == u"powershell")
        return Program::PowerShell;
    if (name == u"node")
        return Program::Node;
    return Program::Exe;
}

} // namespace

QString pricingModelName(PricingModel model)
{
    switch (model) {
    case PricingModel::Free: return u"free"_s;
    case PricingModel::Freemium: return u"freemium"_s;
    case PricingModel::Paid: return u"paid"_s;
    }
    return u"free"_s;
}

QString billingName(Billing billing)
{
    switch (billing) {
    case Billing::Unspecified: return {};
    case Billing::OneTime: return u"one-time"_s;
    case Billing::Yearly: return u"yearly"_s;
    case Billing::Both: return u"both"_s;
    }
    return {};
}

bool isSafeHttpsUrl(const QString& address)
{
    if (address.isEmpty() || address.size() > 512)
        return false;
    for (const QChar c : address) {
        if (c.isSpace() || c.unicode() < 0x20 || c.unicode() == 0x7F)
            return false;
    }
    const QUrl url(address, QUrl::StrictMode);
    return url.isValid() && url.scheme().compare(u"https"_s, Qt::CaseInsensitive) == 0
        && !url.host().isEmpty() && url.userInfo().isEmpty();
}

const Item* Index::find(QStringView id) const
{
    for (const Item& item : items) {
        if (item.id == id)
            return &item;
    }
    return nullptr;
}

namespace {

bool asciiName(QStringView s, QStringView alsoAllowed)
{
    return !s.isEmpty() && s.size() <= 100 && std::ranges::all_of(s, [&](QChar c) {
        return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9') || alsoAllowed.contains(c);
    });
}

// "owner/name" of a GitHub repository: `path` is just that (`whole`), or
// starts with it (a page in it); empty when it is none.
QString githubRepository(QStringView path, bool whole)
{
    const QList<QStringView> parts = path.split(u'/', Qt::SkipEmptyParts);
    if (parts.size() < 2 || (whole && (parts.size() != 2 || path.startsWith(u'/'))))
        return {};
    QStringView name = parts[1];
    if (name.endsWith(u".git", Qt::CaseInsensitive))
        name.chop(4);
    if (!asciiName(parts[0], u"-") || !asciiName(name, u"-_.") || name == u"." || name == u"..")
        return {};
    return parts[0].toString() + u'/' + name.toString();
}

} // namespace

QString repositoryAddress(const QString& repo)
{
    const QString listed = githubRepository(repo, true);
    return listed.isEmpty() || listed.compare(u"LingCore/WinShun-plugins"_s, Qt::CaseInsensitive) == 0 ? QString() : u"https://github.com/"_s + listed;
}

bool fitsFilter(const QString& words, const QString& filter)
{
    const QStringList typed = filter.toLower().split(u' ', Qt::SkipEmptyParts);
    return std::ranges::all_of(typed, [&](const QString& word) { return words.contains(word); });
}

QString issuesAddress(const QString& repo, const QString& homepage)
{
    const auto issues = [](const QString& ownerName) { return u"https://github.com/"_s + ownerName + u"/issues"_s; };
    if (const QString own = repositoryAddress(repo); !own.isEmpty())
        return own + u"/issues"_s;
    const QString listed = githubRepository(repo, true);
    const QString page = homepage.trimmed();
    const QUrl url(page, QUrl::StrictMode);
    if (url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() && (url.scheme() == u"https" || url.scheme() == u"http")) {
        const QString host = url.host().toLower();
        if (host == u"github.com" || host == u"www.github.com") {
            if (const QString onGithub = githubRepository(url.path(), false); !onGithub.isEmpty())
                return issues(onGithub);
        }
        return page;
    }
    return listed.isEmpty() ? QString() : issues(listed);
}

std::optional<Index> parse(const QByteArray& json, const QString& source, QString* error)
{
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return std::nullopt;
    };
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError)
        return fail(u"不是 JSON：%1"_s.arg(parseError.errorString()));
    const QJsonObject root = document.object();
    if (root.value(u"schema"_s).toInt() != 1)
        return fail(u"不认识的 schema：%1"_s.arg(root.value(u"schema"_s).toVariant().toString()));
    if (!root.value(u"plugins"_s).isArray())
        return fail(u"没有 plugins 数组"_s);
    Index index;
    index.generated = root.value(u"generated"_s).toString();
    for (const QJsonValue value : root.value(u"plugins"_s).toArray()) {
        const QJsonObject o = value.toObject();
        Item item;
        item.id = o.value(u"id"_s).toString();
        item.version = o.value(u"version"_s).toString();
        item.url = packageAddress(o.value(u"url"_s).toString(), source);
        item.sha256 = o.value(u"sha256"_s).toString().toLower();
        item.size = static_cast<qint64>(o.value(u"size"_s).toDouble());
        if (!validPluginId(item.id) || item.version.isEmpty() || item.url.isEmpty() || !isSha256(item.sha256) || item.size <= 0
            || index.find(item.id)) {
            ++index.skipped;
            continue;
        }
        item.name = textOf(o.value(u"name"_s));
        if (item.name.isEmpty())
            item.name = Text {item.id, item.id};
        item.description = textOf(o.value(u"description"_s));
        item.author = o.value(u"author"_s).toString();
        item.homepage = o.value(u"homepage"_s).toString();
        item.repo = o.value(u"repo"_s).toString();
        item.keywords = stringsOf(o.value(u"keywords"_s));
        // Names; a manifest's {"files:read": [paths]} by its name.
        for (const QJsonValue p : o.value(u"permissions"_s).toArray()) {
            const QString name = p.isObject() && !p.toObject().isEmpty() ? p.toObject().constBegin().key() : p.toString();
            if (!name.isEmpty() && !item.permissions.contains(name))
                item.permissions.push_back(name);
        }
        item.program = programOf(o.value(u"runtime"_s));
        const QJsonValue review = o.value(u"review"_s);
        if (review == u"official"_s)
            item.review = Review::Official;
        else if (review == u"reviewed"_s)
            item.review = Review::Reviewed;
        else if (review == u"unreviewed-native"_s)
            item.review = Review::UnreviewedNative;
        else if (!review.isUndefined()) {
            ++index.skipped;
            continue;
        }
        item.minWinShun = o.value(u"minWinShun"_s).toString();
        item.bundled = o.value(u"bundled"_s).toBool();
        if (const QJsonValue pricingVal = o.value(u"pricing"_s); !pricingVal.isUndefined()) {
            if (!pricingVal.isObject()) {
                ++index.skipped;
                continue;
            }
            const QJsonObject po = pricingVal.toObject();
            const QString modelStr = po.value(u"model"_s).toString(u"free"_s);
            if (modelStr == u"free"_s)
                item.pricing.model = PricingModel::Free;
            else if (modelStr == u"freemium"_s)
                item.pricing.model = PricingModel::Freemium;
            else if (modelStr == u"paid"_s)
                item.pricing.model = PricingModel::Paid;
            else {
                // Unknown pricing model: never silently display as free.
                ++index.skipped;
                continue;
            }
            if (const QString sponsor = po.value(u"sponsor"_s).toString(); isSafeHttpsUrl(sponsor))
                item.pricing.sponsor = sponsor;
            if (item.pricing.isPaid()) {
                if (item.bundled || officialPluginId(item.id)) {
                    ++index.skipped;
                    continue;
                }
                const QString purchase = po.value(u"url"_s).toString();
                if (!isSafeHttpsUrl(purchase)) {
                    ++index.skipped;
                    continue;
                }
                item.pricing.url = purchase;
                const QString billingStr = po.value(u"billing"_s).toString();
                if (billingStr == u"one-time"_s)
                    item.pricing.billing = Billing::OneTime;
                else if (billingStr == u"yearly"_s)
                    item.pricing.billing = Billing::Yearly;
                else if (billingStr == u"both"_s)
                    item.pricing.billing = Billing::Both;
                item.pricing.price = cleanInline(textOf(po.value(u"price"_s)), 40);
                item.pricing.trial = cleanInline(textOf(po.value(u"trial"_s)), 160);
            }
        }
        if (o.value(u"closedSource"_s).toBool() && item.pricing.isPaid() && item.review == Review::UnreviewedNative)
            item.closedSource = true;
        // Shown, never run: still only over https and only with a hash to hold it to.
        const QString readme = o.value(u"readme"_s).toString();
        const QString readmeSha = o.value(u"readmeSha256"_s).toString().toLower();
        if (readme.startsWith(u"https://"_s, Qt::CaseInsensitive) && isSha256(readmeSha)) {
            item.readme = readme;
            item.readmeSha256 = readmeSha;
        }
        constexpr qsizetype kMaxNotes = 4000; // the list cuts them at 2000: more is not a list of ours
        item.notes = textOf(o.value(u"notes"_s));
        item.notes.zh.truncate(kMaxNotes);
        item.notes.en.truncate(kMaxNotes);
        // What the 插件库 filters and orders by: nothing given, or not of a
        // kind and number this Win顺 knows, is no reason to leave a plugin out.
        for (const QString& category : stringsOf(o.value(u"categories"_s))) {
            if (std::ranges::find(kCategories, category) != kCategories.end() && !item.categories.contains(category))
                item.categories.push_back(category);
        }
        if (const QJsonValue installs = o.value(u"installs"_s); installs.isDouble()) {
            const double count = installs.toDouble();
            if (count >= 0 && count < 1e15 && count == std::floor(count))
                item.installs = static_cast<qint64>(count);
        }
        item.added = QDateTime::fromString(o.value(u"dateAdded"_s).toString(), Qt::ISODate);
        item.released = QDateTime::fromString(o.value(u"releaseDate"_s).toString(), Qt::ISODate);
        index.items.push_back(std::move(item));
    }
    return index;
}

bool inCategory(const QStringList& categories, QStringView chosen)
{
    if (chosen.isEmpty())
        return true;
    if (chosen == kOtherCategory)
        return categories.isEmpty();
    return categories.contains(chosen);
}

std::optional<Order> orderNamed(QStringView name)
{
    if (name == u"installs")
        return Order::Installs;
    if (name == u"newest")
        return Order::Newest;
    if (name == u"updated")
        return Order::Updated;
    return std::nullopt;
}

QString nameOf(Order order)
{
    switch (order) {
    case Order::Installs: return u"installs"_s;
    case Order::Newest: return u"newest"_s;
    case Order::Updated: return u"updated"_s;
    }
    return u"installs"_s;
}

bool before(const Rank& a, const Rank& b, Order order)
{
    // The greater first; one without a value after one with it.
    const auto later = [](const QDateTime& x, const QDateTime& y) { return x.isValid() && (!y.isValid() || x > y); };
    switch (order) {
    case Order::Installs: return a.installs > b.installs; // -1, none, is the least
    case Order::Newest: return later(a.added, b.added);
    case Order::Updated: return later(a.released, b.released);
    }
    return false;
}

Local localOf(const Catalog& catalog, const QString& bundledDir, const QString& id)
{
    Local local;
    if (const Entry* e = catalog.find(id); e && e->source == Entry::Source::User) {
        local.userCopy = true;
        if (e->manifest)
            local.userVersion = e->manifest->version;
    }
    local.bundled = !bundledDir.isEmpty() && QFileInfo::exists(QDir(bundledDir).filePath(id + u"/plugin.json"_s));
    return local;
}

State stateOf(const Item& item, const Local& local, QStringView appVersion)
{
    if (local.userCopy && !local.userVersion.isEmpty() && compareVersions(local.userVersion, item.version) >= 0)
        return State::Installed;
    const bool newerApp = !item.minWinShun.isEmpty() && compareVersions(item.minWinShun, appVersion) > 0;
    if (local.userCopy)
        return newerApp ? State::NeedsNewerApp : State::Update;
    if (local.bundled)
        return State::Bundled;
    return newerApp ? State::NeedsNewerApp : State::Install;
}

namespace {
constexpr auto kCopies = u"https://cnb.cool/lcstp/WinShun/-/releases/download/plugin-library/";
}

QStringList listSources(const QString& source)
{
    QStringList sources = download::sources(source);
    if (source == kIndexUrl || source == QString(kIndexUrl) + u".sig"_s)
        sources.append(QString(kCopies) + QUrl(source).fileName());
    return sources;
}

Fetched fetch(const QString& source, qint64 maxBytes, const Fetcher& web, const Progress& progress, const Validator& accept)
{
    const QStringList sources = listSources(source);
    if (sources.size() == download::sources(source).size())
        return download::fetch(source, maxBytes, web, progress, accept); // a file too
    return download::fetchFrom(sources, maxBytes, web, progress, accept);
}

QStringList packageSources(const Item& item, bool nearby)
{
    QStringList sources = download::sources(item.url);
    const QString file = QUrl(item.url).fileName();
    // More than itself: a public file of GitHub's, which is what has a copy.
    if (sources.size() < 2 || !file.endsWith(u".wsplugin"))
        return sources;
    const QString copy = QString(kCopies) + QString::fromLatin1(QUrl::toPercentEncoding(file));
    if (nearby)
        sources.prepend(copy);
    else
        sources.append(copy);
    return sources;
}

bool nearMirror()
{
    return QLocale::system().territory() == QLocale::China;
}

Fetched fetchPackage(const Item& item, const Fetcher& web, const Progress& progress)
{
    const auto genuine = [&](const QByteArray& bytes) { return check(item, bytes) == Problem::None; };
    // One byte more than the list says: a bigger package shows as one.
    if (const QUrl url(item.url); url.scheme() != u"https" && url.scheme() != u"http")
        return download::fetch(item.url, item.size + 1, web, progress, genuine); // a file, when the list is one
    return download::fetchFrom(packageSources(item, nearMirror()), item.size + 1, web, progress, genuine);
}

Problem check(const Item& item, const QByteArray& package)
{
    if (item.size > kMaxPackageBytes)
        return Problem::TooBig;
    if (package.size() != item.size)
        return Problem::SizeMismatch;
    const QByteArray hash = QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex();
    return QLatin1StringView(hash) == item.sha256 ? Problem::None : Problem::HashMismatch;
}

QString saveTemporary(const Item& item, const QByteArray& package, QString* error)
{
    // The ".wsplugin" ending: the install takes the file for an archive by it.
    QTemporaryFile file(QDir::temp().filePath(u"WinShun-%1-XXXXXX.wsplugin"_s.arg(item.id)));
    file.setAutoRemove(false);
    if (!file.open() || file.write(package) != package.size() || !file.flush()) {
        if (error)
            *error = file.errorString();
        file.remove();
        return {};
    }
    const QString path = QDir::toNativeSeparators(file.fileName());
    file.close();
    return path;
}

QString offlineIndexPath(const QString& programDir)
{
    const QString given = qEnvironmentVariable("WINSHUN_PLUGIN_OFFLINE");
    const QString folder = given.isEmpty() ? QDir(programDir).filePath(QString(kOfflineFolder)) : given;
    return QDir::toNativeSeparators(QDir(folder).filePath(u"index.json"_s));
}

std::optional<Index> readOffline(const QString& indexPath, QString* error)
{
    const auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return std::nullopt;
    };
    QFile file(indexPath);
    if (!file.open(QIODevice::ReadOnly))
        return fail(file.errorString());
    if (file.size() > kMaxIndexBytes)
        return fail(u"too big for a list"_s);
    std::optional<Index> index = parse(file.readAll(), indexPath, error);
    if (!index)
        return std::nullopt;
    // Packages that are files, there: a list of the web's is not this one.
    const auto gone = [&](const Item& item) { return isWeb(item.url) || !QFileInfo(item.url).isFile(); };
    const std::size_t before = index->items.size();
    std::erase_if(index->items, gone);
    index->skipped += static_cast<int>(before - index->items.size());
    if (index->items.empty())
        return fail(u"no package of it is here"_s);
    return index;
}

} // namespace ws::plugin::gallery
