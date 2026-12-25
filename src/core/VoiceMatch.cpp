#include "VoiceMatch.h"

#include "Query.h"
#include "Wtf8.h"

#include <QUrl>

#include <algorithm>
#include <array>
#include <initializer_list>

using namespace Qt::StringLiterals;

namespace ws::voicematch {

namespace {

bool isCjkChar(QChar c) noexcept
{
    const ushort u = c.unicode();
    return (u >= 0x4E00u && u <= 0x9FFFu) || (u >= 0x3400u && u <= 0x4DBFu)
        || (u >= 0x3040u && u <= 0x30FFu) || (u >= 0xAC00u && u <= 0xD7AFu);
}

bool isAsciiAlnum(QChar c) noexcept
{
    const ushort u = c.unicode();
    return (u >= u'0' && u <= u'9') || (u >= u'A' && u <= u'Z') || (u >= u'a' && u <= u'z');
}

bool isCjkLatinBoundary(QChar a, QChar b) noexcept
{
    return (isCjkChar(a) && isAsciiAlnum(b)) || (isAsciiAlnum(a) && isCjkChar(b));
}

bool isEdgeTrimChar(QChar c) noexcept
{
    if (c.isSpace())
        return true;
    switch (c.unicode()) {
    case u',':
    case u'.':
    case u'!':
    case u'?':
    case u':':
    case u';':
    case u'"':
    case u'\'':
    case 0xFF0C: // ，
    case 0x3002: // 。
    case 0xFF01: // ！
    case 0xFF1F: // ？
    case 0xFF1A: // ：
    case 0xFF1B: // ；
    case 0x3001: // 、
    case 0x201C: // “
    case 0x201D: // ”
    case 0x2018: // ‘
    case 0x2019: // ’
        return true;
    default:
        return false;
    }
}

struct SiteAliasGroup {
    const char16_t* displayZh;
    const char16_t* fallbackSearch; // empty if page-only
    const char16_t* fallbackHome;
    std::initializer_list<const char16_t*> spoken; // normalized spoken forms
    std::initializer_list<const char16_t*> hosts;  // host suffixes to match user's own WebShortcuts
};

const std::array<SiteAliasGroup, 14>& siteAliases()
{
    static const std::array<SiteAliasGroup, 14> kGroups {{
        {u"哔哩哔哩", u"https://search.bilibili.com/all?keyword=%s", u"https://www.bilibili.com/",
            {u"b站", u"小破站", u"哔哩", u"哔哩哔哩", u"bili", u"bilibili", u"bzhan"},
            {u"bilibili.com"}},
        {u"百度", u"https://www.baidu.com/s?wd=%s", u"https://www.baidu.com/",
            {u"百度", u"度娘", u"baidu", u"bd"},
            {u"www.baidu.com", u"baidu.com"}},
        {u"必应", u"https://www.bing.com/search?q=%s", u"https://www.bing.com/",
            {u"必应", u"biying", u"bing"},
            {u"bing.com"}},
        {u"Google", u"https://www.google.com/search?q=%s", u"https://www.google.com/",
            {u"谷歌", u"google", u"gg"},
            {u"google.com"}},
        {u"知乎", u"https://www.zhihu.com/search?type=content&q=%s", u"https://www.zhihu.com/",
            {u"知乎", u"zhihu", u"zh"},
            {u"zhihu.com"}},
        {u"微博", u"https://s.weibo.com/weibo?q=%s", u"https://weibo.com/",
            {u"微博", u"新浪微博", u"weibo", u"wb"},
            {u"weibo.com"}},
        {u"抖音", u"https://www.douyin.com/search/%s", u"https://www.douyin.com/",
            {u"抖音", u"douyin", u"dy"},
            {u"douyin.com"}},
        {u"小红书", u"https://www.xiaohongshu.com/search_result?keyword=%s", u"https://www.xiaohongshu.com/",
            {u"小红书", u"红书", u"xhs", u"xiaohongshu"},
            {u"xiaohongshu.com"}},
        {u"淘宝", u"https://s.taobao.com/search?q=%s", u"https://www.taobao.com/",
            {u"淘宝", u"taobao", u"tb"},
            {u"taobao.com"}},
        {u"京东", u"https://search.jd.com/Search?keyword=%s&enc=utf-8", u"https://www.jd.com/",
            {u"京东", u"jingdong", u"jd"},
            {u"jd.com"}},
        {u"GitHub", u"https://github.com/search?q=%s", u"https://github.com/",
            {u"github", u"gh"},
            {u"github.com"}},
        {u"YouTube", u"https://www.youtube.com/results?search_query=%s", u"https://www.youtube.com/",
            {u"油管", u"youtube", u"yt", u"ytb"},
            {u"youtube.com"}},
        {u"维基百科", u"https://zh.wikipedia.org/w/index.php?search=%s", u"https://zh.wikipedia.org/",
            {u"维基", u"维基百科", u"wiki", u"wikipedia"},
            {u"wikipedia.org"}},
        {u"百度翻译", u"https://fanyi.baidu.com/mtpe-individual/multimodal?query=%s", u"https://fanyi.baidu.com/",
            {u"百度翻译", u"fanyi"},
            {u"fanyi.baidu.com"}},
    }};
    return kGroups;
}

const SiteAliasGroup* findSiteAliasGroup(QStringView normalizedSite)
{
    for (const SiteAliasGroup& g : siteAliases()) {
        for (const char16_t* s : g.spoken) {
            if (normalizedSite == QStringView(s))
                return &g;
        }
    }
    return nullptr;
}

bool hostMatchesGroup(const WebShortcut& shortcut, const SiteAliasGroup& group)
{
    const QString host = siteIconKey(shortcut.homeUrl());
    if (host.isEmpty())
        return false;
    for (const char16_t* h : group.hosts) {
        const QStringView hv(h);
        if (host == hv || host.endsWith(u"."_s + hv))
            return true;
    }
    return false;
}

qsizetype matchShortcutIndex(const WebShortcuts& shortcuts, QStringView rawSite, bool requireSearch)
{
    const QString norm = normalizeVoiceTarget(rawSite);
    if (norm.isEmpty())
        return -1;

    // 1. Exact keyword match (user's own shortcut keyword wins first).
    for (qsizetype i = 0; i < shortcuts.size(); ++i) {
        if (requireSearch && !shortcuts[i].searches())
            continue;
        if (normalizeVoiceTarget(shortcuts[i].keyword) == norm)
            return i;
    }

    // 2. Exact display name match (covers any user-added custom site like "掘金", "豆瓣", "公司内网").
    for (qsizetype i = 0; i < shortcuts.size(); ++i) {
        if (requireSearch && !shortcuts[i].searches())
            continue;
        if (normalizeVoiceTarget(shortcuts[i].name) == norm)
            return i;
    }

    // 3. Spoken alias group -> user's configured shortcut for that site (respects
    //    any custom URL/keyword the user edited for that site).
    if (const SiteAliasGroup* group = findSiteAliasGroup(norm)) {
        for (qsizetype i = 0; i < shortcuts.size(); ++i) {
            if (requireSearch && !shortcuts[i].searches())
                continue;
            if (hostMatchesGroup(shortcuts[i], *group))
                return i;
        }
        for (qsizetype i = 0; i < shortcuts.size(); ++i) {
            if (requireSearch && !shortcuts[i].searches())
                continue;
            const QString sName = normalizeVoiceTarget(shortcuts[i].name);
            const QString sKey = normalizeVoiceTarget(shortcuts[i].keyword);
            for (const char16_t* sp : group->spoken) {
                const QStringView sv(sp);
                if (sName == sv || sKey == sv)
                    return i;
            }
        }
    }

    // 4. Unique high-confidence name/pinyin match across user's configured sites.
    const ParsedQuery parsed = parseQuery(norm);
    if (!parsed.isEmpty()) {
        const NameMatcher matcher(parsed, false);
        std::vector<WebHit> hits = searchWebShortcuts(shortcuts, matcher);
        if (requireSearch) {
            std::erase_if(hits, [&](const WebHit& h) { return !shortcuts[h.index].searches(); });
        }
        if (hits.size() == 1 && hits[0].score >= 55)
            return hits[0].index;
        if (hits.size() >= 2 && hits[0].score >= 70 && hits[0].score - hits[1].score >= 20)
            return hits[0].index;
    }

    return -1;
}

bool isVoiceLaunchableFavorite(const Favorite& fav)
{
    switch (fav.kind) {
    case Favorite::Kind::Folder:
    case Favorite::Kind::File:
    case Favorite::Kind::App:
        return !fav.path.isEmpty();
    case Favorite::Kind::Command:
        // Only plain web URLs kept as favorites; never silently run arbitrary shell commands.
        return fav.opensAddress();
    case Favorite::Kind::Place:
    case Favorite::Kind::Plugin:
        return false;
    }
    return false;
}

bool isDefaultBrowserQuery(QStringView normalized) noexcept
{
    return normalized == u"浏览器" || normalized == u"默认浏览器" || normalized == u"网页浏览器"
        || normalized == u"browser" || normalized == u"web browser" || normalized == u"default browser";
}

LaunchTarget targetFromFavorite(const Favorite& fav)
{
    LaunchTarget out;
    out.status = LaunchTarget::Status::Matched;
    out.displayName = fav.name.isEmpty() ? fav.path : fav.name;
    out.recordHistory = true;
    switch (fav.kind) {
    case Favorite::Kind::Folder:
        out.kind = LaunchTarget::Kind::FavoriteFolder;
        out.target = fav.path;
        break;
    case Favorite::Kind::File:
        out.kind = LaunchTarget::Kind::FavoriteFile;
        out.target = fav.path;
        break;
    case Favorite::Kind::App:
        out.kind = LaunchTarget::Kind::FavoriteApp;
        out.target = fav.path;
        break;
    case Favorite::Kind::Command:
        out.kind = LaunchTarget::Kind::WebPage;
        out.target = fav.command;
        out.recordHistory = false;
        break;
    default:
        out.status = LaunchTarget::Status::NotFound;
        break;
    }
    return out;
}

} // namespace

QString normalizeVoiceTarget(QStringView text)
{
    qsizetype begin = 0;
    qsizetype end = text.size();
    while (begin < end && isEdgeTrimChar(text[begin]))
        ++begin;
    while (end > begin && isEdgeTrimChar(text[end - 1]))
        --end;
    const QStringView trimmed = text.sliced(begin, end - begin);
    if (trimmed.isEmpty())
        return {};

    // Fold case and collapse whitespace runs to a single space.
    QString collapsed;
    collapsed.reserve(trimmed.size());
    bool prevSpace = false;
    for (QChar c : trimmed) {
        if (c.isSpace()) {
            if (!prevSpace && !collapsed.isEmpty()) {
                collapsed.append(u' ');
                prevSpace = true;
            }
        } else {
            collapsed.append(c.toLower());
            prevSpace = false;
        }
    }

    // Drop spaces that sit directly between CJK and Latin/digit characters.
    QString out;
    out.reserve(collapsed.size());
    for (qsizetype i = 0; i < collapsed.size(); ++i) {
        if (collapsed[i] == u' ' && i > 0 && i + 1 < collapsed.size()
            && isCjkLatinBoundary(collapsed[i - 1], collapsed[i + 1])) {
            continue;
        }
        out.append(collapsed[i]);
    }
    return out;
}

WebSearchResolution resolveWebSearch(const WebShortcuts& shortcuts, QStringView site, QStringView query)
{
    WebSearchResolution res;
    const QString trimmedQuery = query.trimmed().toString();
    if (trimmedQuery.isEmpty()) {
        res.status = WebSearchResolution::Status::EmptyQuery;
        return res;
    }
    const QString normSite = normalizeVoiceTarget(site);
    if (normSite.isEmpty()) {
        // A typed/selected web address (e.g. "BG4JTS.github.io/ohmy-tab") opens directly
        // even when Web Search shortcuts are empty (matching selectedWordsUrl).
        if (const std::optional<QString> address = typedWebAddress(trimmedQuery)) {
            res.status = WebSearchResolution::Status::Ok;
            res.url = *address;
            return res;
        }
        if (shortcuts.isEmpty()) {
            res.status = WebSearchResolution::Status::NoShortcuts;
            return res;
        }
        // Default search engine: respect the user's top searching shortcut in Web Search settings.
        const qsizetype first = defaultWebSearch(shortcuts);
        if (first >= 0) {
            res.status = WebSearchResolution::Status::Ok;
            res.url = shortcuts[first].searchUrl(trimmedQuery);
            res.siteName = shortcuts[first].name;
            return res;
        }
        res.status = WebSearchResolution::Status::NoShortcuts;
        return res;
    }

    if (shortcuts.isEmpty()) {
        res.status = WebSearchResolution::Status::NoShortcuts;
        return res;
    }

    // 1. User's configured WebShortcuts (including custom sites & edits).
    if (const qsizetype idx = matchShortcutIndex(shortcuts, normSite, true); idx >= 0) {
        res.status = WebSearchResolution::Status::Ok;
        res.url = shortcuts[idx].searchUrl(trimmedQuery);
        res.siteName = shortcuts[idx].name;
        return res;
    }

    // 2. Well-known major engine fallback (e.g. user says "谷歌搜索 ..." when Google
    //    is not in defaultWebShortcuts(), so we don't wrongly open Baidu).
    if (const SiteAliasGroup* group = findSiteAliasGroup(normSite); group && group->fallbackSearch && *group->fallbackSearch) {
        WebShortcut temp;
        temp.name = QString::fromUtf16(group->displayZh);
        temp.url = QString::fromUtf16(group->fallbackSearch);
        res.status = WebSearchResolution::Status::Ok;
        res.url = temp.searchUrl(trimmedQuery);
        res.siteName = temp.name;
        return res;
    }

    res.status = WebSearchResolution::Status::UnknownSite;
    return res;
}

LaunchTarget resolveLaunchTarget(QStringView query, const AppList& apps, const FavoriteList& favorites,
    const WebShortcuts& shortcuts, const QStringList& history, const History::Affinities& affinities)
{
    const QString norm = normalizeVoiceTarget(query);
    if (norm.isEmpty())
        return {};

    // 1. Exact favorite match (keyword first, then display name): honors user's
    //    explicitly pinned folders, portable programs, files, and web bookmarks.
    {
        std::vector<const Favorite*> keywordHits;
        std::vector<const Favorite*> nameHits;
        for (const Favorite& fav : favorites) {
            if (!isVoiceLaunchableFavorite(fav))
                continue;
            if (!fav.keyword.isEmpty() && normalizeVoiceTarget(fav.keyword) == norm)
                keywordHits.push_back(&fav);
            else if (normalizeVoiceTarget(fav.name) == norm)
                nameHits.push_back(&fav);
        }
        if (keywordHits.size() == 1)
            return targetFromFavorite(*keywordHits[0]);
        if (keywordHits.size() > 1)
            return {LaunchTarget::Status::Ambiguous, LaunchTarget::Kind::None, {}, {}, false};
        if (nameHits.size() == 1)
            return targetFromFavorite(*nameHits[0]);
        if (nameHits.size() > 1)
            return {LaunchTarget::Status::Ambiguous, LaunchTarget::Kind::None, {}, {}, false};
    }

    // 1b. Generic default browser request ("打开浏览器", "打开默认浏览器", "open browser"):
    //     resolved by the host using WinShun's configured browser or Windows' default
    //     https/http browser, never hardcoded to Edge.
    if (isDefaultBrowserQuery(norm))
        return {LaunchTarget::Status::Matched, LaunchTarget::Kind::DefaultBrowser, {}, {}, false};

    // 2. WinShun AppCatalog match (Start Menu, Store/MSIX, desktop shortcuts,
    //    portable software folders, user aliases, built-in apps.txt & pinyin).
    //    Exact app matches take priority over websites; non-exact prefix matches
    //    wait until exact/alias website matches have been checked so e.g. "打开B站"
    //    does not accidentally launch a helper app like "B站直播姬".
    LaunchTarget prefixAppFallback;
    if (!apps.empty()) {
        const ParsedQuery parsed = parseQuery(norm);
        if (!parsed.isEmpty()) {
            const NameMatcher matcher(parsed, false);
            std::vector<AppHit> hits = searchApps(apps, parsed, matcher, history, affinities, FuzzyMode::Off);
            std::erase_if(hits, [&](const AppHit& h) { return apps[h.index].auxiliary; });

            if (!hits.empty()) {
                const AppHit& top = hits[0];
                const bool hasRunnerUp = hits.size() >= 2;
                if (top.exact) {
                    if (!hasRunnerUp || !hits[1].exact || top.score > hits[1].score) {
                        const AppInfo& app = apps[top.index];
                        return {LaunchTarget::Status::Matched, LaunchTarget::Kind::App,
                            app.launchPath(), app.name, true};
                    }
                    return {LaunchTarget::Status::Ambiguous, LaunchTarget::Kind::None, {}, {}, false};
                }
                if (top.score >= 60 && (!hasRunnerUp || (top.score - hits[1].score) >= 15)) {
                    const AppInfo& app = apps[top.index];
                    prefixAppFallback = {LaunchTarget::Status::Matched, LaunchTarget::Kind::App,
                        app.launchPath(), app.name, true};
                }
            }
        }
    }

    // 3. Configured WebShortcuts (open home page for "打开B站", "打开知乎", custom sites).
    if (!shortcuts.isEmpty()) {
        if (const qsizetype idx = matchShortcutIndex(shortcuts, norm, false); idx >= 0) {
            const WebShortcut& ws = shortcuts[idx];
            return {LaunchTarget::Status::Matched, LaunchTarget::Kind::WebPage,
                ws.homeUrl(), ws.name, false};
        }
    }

    // 4. Clear unique prefix match against AppCatalog (e.g. "网易云" -> "网易云音乐").
    if (prefixAppFallback.status == LaunchTarget::Status::Matched)
        return prefixAppFallback;

    // 5. Direct web address ("github.com", "https://...") or well-known major site ("谷歌").
    if (const std::optional<QString> address = typedWebAddress(query.trimmed())) {
        return {LaunchTarget::Status::Matched, LaunchTarget::Kind::WebPage,
            *address, displayWebUrl(*address), false};
    }
    if (!shortcuts.isEmpty()) {
        if (const SiteAliasGroup* group = findSiteAliasGroup(norm); group && group->fallbackHome && *group->fallbackHome) {
            return {LaunchTarget::Status::Matched, LaunchTarget::Kind::WebPage,
                QString::fromUtf16(group->fallbackHome), QString::fromUtf16(group->displayZh), false};
        }
    }

    return {};
}

} // namespace ws::voicematch
