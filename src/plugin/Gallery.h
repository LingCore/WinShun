#pragma once

// The plugin library (插件库): the list the WinShun-plugins repository
// publishes (index.json, an asset of its "index" release), what each entry
// is here -- not installed, installed, older than the list's, come with
// Win顺, or asking for a newer Win顺 -- and a package fetched from it,
// checked against the list (its size and SHA-256) before the usual install
// (Install.h) looks at it. The network is the caller's (a Fetcher: the
// app's and wsbench's WinHTTP); a file, a path or a file: URL, is read here
// (a list made for a test, and the packages next to it).

#include "Manifest.h"
#include "Download.h"

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace ws::plugin {
class Catalog;
}

namespace ws::plugin::gallery {

inline constexpr auto kIndexUrl = u"https://github.com/LingCore/WinShun-plugins/releases/download/index/index.json";
inline constexpr auto kRepositoryUrl = u"https://github.com/LingCore/WinShun-plugins";
inline constexpr auto kOfflineFolder = u"library-plugins/offline"; // under the program's folder (offlineIndexPath)
inline constexpr qint64 kMaxIndexBytes = 4LL << 20;
inline constexpr qint64 kMaxPackageBytes = 64LL << 20;

// The kinds of plugin the list sorts its entries into ("categories", one or
// two each; the repository's tools/registry.py CATEGORIES), in the order the
// 插件库 offers them to filter by. A kind this Win顺 does not know is left
// out of an entry: one with none known is among 其他.
inline constexpr std::array<QStringView, 8> kCategories {
    u"images", u"ai", u"search", u"files", u"windows", u"system", u"developer", u"productivity"};
inline constexpr QStringView kOtherCategory = u"other";

// One plugin of the list.
enum class Review { Unspecified, Official, Reviewed, UnreviewedNative };
enum class PricingModel { Free, Freemium, Paid };
enum class Billing { Unspecified, OneTime, Yearly, Both };

struct Pricing {
    PricingModel model = PricingModel::Free;
    Billing billing = Billing::Unspecified;
    Text price; // short display price (<= 40 chars per locale), e.g. "¥19"
    Text trial; // short free-scope or trial summary (<= 160 chars per locale)
    QString url; // https:// purchase or license page (required for freemium/paid)
    QString sponsor; // https:// optional sponsor / donation page (any model)
    bool isPaid() const noexcept { return model == PricingModel::Freemium || model == PricingModel::Paid; }
    friend bool operator==(const Pricing&, const Pricing&) = default;
};

QString pricingModelName(PricingModel model);
QString billingName(Billing billing);
// Strict https:// link check for external purchase and sponsor pages: no http,
// no file/program path, no userinfo, no control/whitespace, length <= 512.
bool isSafeHttpsUrl(const QString& address);

struct Item {
    QString id;
    Text name;
    Text description;
    QString version;
    QString author;
    QString homepage;
    QString repo; // "owner/name" on GitHub: where its packages come from, and its issues (issuesAddress)
    QStringList keywords;
    QStringList permissions; // as manifests name them: "network", "files:read" …
    std::optional<Program> program; // what it runs on; nothing: zero-code
    QString minWinShun; // empty: any
    QString url; // the package: an https address (a file when the list is one)
    QString sha256; // lower-case hex
    // The package's README, published beside the list (GitHub #304): an https
    // address and the SHA-256 of what is there; both empty when the list names none.
    QString readme;
    QString readmeSha256;
    // What changed in this version (GitHub #337): its release's notes, as
    // Markdown; empty when the list has none.
    Text notes;
    QStringList categories; // of kCategories, as the list orders them; empty: none this Win顺 knows
    // About how many times it is installed: the library's estimate from how
    // often its packages were downloaded (tools/stats.py); -1: not given.
    qint64 installs = -1;
    QDateTime added; // when the library first listed it; invalid: not given
    QDateTime released; // when this version came out; invalid: not given
    qint64 size = 0;
    bool bundled = false; // comes with Win顺 and is updated with it
    Review review = Review::Unspecified;
    Pricing pricing;
    bool closedSource = false; // unreviewed native paid/freemium plugin without public source
    bool needsReviewConsent() const noexcept
    {
        return review == Review::UnreviewedNative || (review == Review::Unspecified && program == Program::Exe && !bundled);
    }
};

struct Index {
    QString generated; // when the list was made (ISO 8601, as written)
    std::vector<Item> items;
    int skipped = 0; // entries left out: no id, version, address, size or SHA-256 that makes sense
    const Item* find(QStringView id) const;
};

// The list as published, read from `source` (its address or file, which a
// package's relative address is taken from); nothing with `error` when it
// is no list. An entry that makes no sense is left out, not the list.
std::optional<Index> parse(const QByteArray& json, const QString& source, QString* error);

// Where a problem with a plugin is reported: to its author, not to Win顺.
// The issues of `repo` (its library entry's "owner/name"); else of the
// GitHub repository `homepage` (its manifest's or entry's) is in; else
// `homepage` itself when it is an address of the web. The library's own
// repository holds Win顺's plugins (their homepage is Win顺's own) and a
// few older plugins of others: its issues only when nothing else says
// where. Empty: nowhere known.
QString issuesAddress(const QString& repo, const QString& homepage);
// Whether a plugin fits what was typed to filter a list of them (the
// library's, the installed ones'): every word typed, parted by spaces, case
// aside, is somewhere in `words`, the lower-cased text the plugin is found
// by. Nothing typed fits them all.
bool fitsFilter(const QString& words, const QString& filter);
// Whether the library lists a plugin the user put away as 不感兴趣 (GitHub
// #442; `hidden`: put away and not installed). Away from the list as it
// opens; found again by typing for it; `hiddenOnly` (the 不感兴趣 view)
// lists those alone, to bring one back.
constexpr bool listsHidden(bool hidden, bool hiddenOnly, bool filtering)
{
    return hiddenOnly ? hidden : !hidden || filtering;
}
// Whether a plugin of `categories` (an Item's) is listed with the 插件库's
// category `chosen`: all of them with none chosen (empty), those with no
// kind known with kOtherCategory.
bool inCategory(const QStringList& categories, QStringView chosen);
// Whether a plugin matches the 插件库's 只看官方 filter: all of them when off,
// Win顺's own (officialPluginId) when on.
constexpr bool matchesOfficial(QStringView id, bool officialOnly) noexcept
{
    return !officialOnly || officialPluginId(id);
}
// Whether a plugin matches the 插件库's 只看免费 filter: all of them when off,
// only free plugins (including free + sponsor) when on.
constexpr bool matchesFree(bool paid, bool freeOnly) noexcept
{
    return !freeOnly || !paid;
}

// How the 插件库 is ordered (its 排序): the most installed first, the last
// listed first, or the last updated first.
enum class Order { Installs, Newest, Updated };
std::optional<Order> orderNamed(QStringView name); // "installs", "newest", "updated"
QString nameOf(Order order);
// What a plugin is ordered by.
struct Rank {
    qint64 installs = -1; // -1: no count (one that comes with Win顺 has none)
    QDateTime added;
    QDateTime released;
    friend bool operator==(const Rank&, const Rank&) = default;
};
// Whether a plugin goes before another in `order`. One without the count or
// the date asked for goes after those with it; a tie is neither (a stable
// sort keeps such plugins in the order they had: by name).
bool before(const Rank& a, const Rank& b, Order order);
// The page of `repo` on GitHub, for a 主页 when the plugin gives none;
// empty when it is no repository, or the library's own (which holds
// packages, not their code).
QString repositoryAddress(const QString& repo);

enum class State {
    Install, // not here
    Update, // the user's copy is older than the list's (or cannot be read)
    Installed, // the user's copy is as new as the list's, or newer
    Bundled, // came with Win顺; the user has no copy of their own
    NeedsNewerApp, // asks for a newer Win顺 than this one
};

// What this Win顺 has of a plugin.
struct Local {
    bool userCopy = false; // in the user's plugins folder
    QString userVersion; // its manifest's; empty when that cannot be read
    bool bundled = false; // in the folder of the plugins that came with Win顺
};
Local localOf(const Catalog& catalog, const QString& bundledDir, const QString& id);
// A newer Win顺 is asked for only where a button would be: a plugin that
// came with Win顺 is updated with Win顺.
State stateOf(const Item& item, const Local& local, QStringView appVersion);

// What a fetch brought.
using Fetched = download::Fetched;
// Hears how much has come, after each piece; false stops the fetch.
using Progress = download::Progress;
// A web address, fetched; the body cut at `maxBytes` (0: no limit).
using Fetcher = download::Fetcher;
// `source` an http(s) address (through `web`) or a file (a path or a
// file: URL), read up to `maxBytes` (0: no limit). Blocking: run it off
// the GUI thread. As download::fetch, and for the library's own list and
// its signature (kIndexUrl, and that with .sig) one source more, asked
// last: their copy on CNB (see packageSources), a few hours old at most.
// With GitHub and its relays out of reach there is still a library.
using Validator = download::Validator;
Fetched fetch(const QString& source, qint64 maxBytes, const Fetcher& web, const Progress& progress = {}, const Validator& accept = {});
// Where `source` is asked for by fetch(), in order.
QStringList listSources(const QString& source);

enum class Problem { None, TooBig, SizeMismatch, HashMismatch };
// The package against the list: not installed unless None.
Problem check(const Item& item, const QByteArray& package);

// The plugin library's packages have a copy on CNB (cnb.cool, in mainland
// China), each under its own file name in one release there, kept by
// tools/cnb-plugin-mirror (GitHub #603: GitHub and its relays are slow or
// out of reach for some there). Where `item`'s package is asked for, in
// order: with `nearby` (the computer is set up for mainland China) the copy
// first, then what any GitHub file has (the relays, GitHub); elsewhere the
// copy last, for when GitHub gives nothing. Only a package that is a file
// of a GitHub release has a copy; any other is asked for where it is.
// The copy may be missing or late: it is taken only if it passes check().
QStringList packageSources(const Item& item, bool nearby);
// Whether this computer is set up for mainland China (Windows' region).
bool nearMirror();
// The package, from packageSources() in turn, checked against the list.
// Blocking, as fetch().
Fetched fetchPackage(const Item& item, const Fetcher& web, const Progress& progress = {});

// The package in a new temporary file the install can read
// (<temp>\WinShun-<id>-XXXXXX.wsplugin); its path, or empty with `error`.
QString saveTemporary(const Item& item, const QByteArray& package, QString* error);

// The complete offline setup carries the library with it (官网 反馈: a PC
// in an intranet reaches no GitHub): <program folder>\library-plugins\offline
// holds index.json, a list as the published one is (schema 1; each entry's
// package a file beside it) made by tools/make_offline_library.py, and the
// packages it lists. Shown when the published list cannot be fetched and no
// copy of it is kept; each package is checked against its entry as any is.
// WINSHUN_PLUGIN_OFFLINE (a folder) stands for that folder, for tests.
QString offlineIndexPath(const QString& programDir);
// The offline list at `indexPath`. Only entries whose package is a file that
// is there are kept (an address on the web is none of the offline list's);
// nothing, with `error` when there is none, when it is no list or has no entry left.
std::optional<Index> readOffline(const QString& indexPath, QString* error);

} // namespace ws::plugin::gallery
