#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace ws::release {

// Version numbers: dot-separated numbers such as 0.2.0 or v0.2.1. A suffix
// after '-' ("-beta") is ignored.
QString normalized(const QString& tag); // without the leading v
bool isNewer(const QString& candidate, const QString& base);

// A file of a release, as the update service lists it: GitHub's asset
// with the service's own additions (mirrors, the digest read from GitHub).
struct Asset {
    QString name;
    QString url; // browser_download_url: GitHub's
    QStringList mirrors; // in the order to try them; third parties
    qint64 size = 0;
    QString sha256; // lowercase hex; empty when there was no valid "sha256:..." digest
    bool operator==(const Asset&) const = default;
};

// A version published: the answer of the update service (lcstp.com, in the
// format of GitHub's /repos/{owner}/{repo}/releases/latest).
struct Info {
    QString version; // without the v
    QString pageUrl; // the release page
    QString notes; // Markdown, in the format of docs/release-notes
    QList<Asset> assets;
    QDateTime published; // published_at, UTC; invalid when not sent
    bool operator==(const Info&) const = default;
};

// How the publisher wants a version announced (docs/releasing.md, "推送方式";
// scripts/release.ps1 -Push). Now: a hidden line "<!-- winshun-push now -->"
// in its notes; every copy says so at its next check (every 10 minutes),
// and again daily until it is installed or skipped. Normal: without it; each
// copy's turn comes at its own moment within a day of publishing (a random
// slot it keeps, 0..kRolloutSeconds), so a bad version reaches a few first,
// then the reminder every few days. Either way the settings page and a
// manual check show the version as soon as the service has it.
enum class Push { Normal, Now };
Push push(const QString& notes);
inline constexpr int kRolloutSeconds = 24 * 60 * 60;
// Whether an automatic notice of `info` is due at `now` for a copy whose
// slot is `slotSeconds`: always for Push::Now and when the time of
// publishing is unknown.
bool announceDue(const Info& info, int slotSeconds, const QDateTime& now);
// Whether the tray icon should carry an update badge for `info`: its turn
// has come (announceDue) or this copy has already shown this version (e.g. a
// manual check), and the user has not skipped it.
bool badgeVisible(const Info& info, int slotSeconds, const QDateTime& now,
    const QString& promptedVersion, const QString& skippedVersion);
// An automatic notice (the notification) at most this often; daily for a
// version pushed at once.
inline constexpr int kRemindSeconds = 3 * 24 * 60 * 60;
inline constexpr int kRemindSecondsNow = 24 * 60 * 60;
// Whether the automatic notice of `info` goes out at `now`: its turn has
// come (announceDue), the user has not skipped it, the last notice of it
// (`promptedVersion` at `promptedAt`) is that long ago, and there is
// somewhere to show it (`showable`: the tray icon is on, or the settings
// are open). A notice with nowhere to go is not given, so not remembered
// either: the next check tries again, not the next reminder days later.
// A usual version's is given only where it is `wanted` (有新版本时弹出通知,
// off by default), and not within kRemindSeconds of the last notice of any
// version (`notifiedAt`): several releases in a day are not as many notices
// (GitHub #722). One pushed at once goes out either way.
bool noticeDue(const Info& info, int slotSeconds, const QDateTime& now, const QString& promptedVersion,
    const QDateTime& promptedAt, const QString& skippedVersion, bool showable, bool wanted,
    const QDateTime& notifiedAt);

// The answer of the releases API; nothing if it is not one.
std::optional<Info> parse(const QByteArray& json);

// What an answer of the update service says to a copy of version
// `current`: a newer version (in `newer`), none (also 204, no content: no
// version for this Windows and package), or nothing understood.
enum class Answer { Newer, UpToDate, Invalid };
Answer judge(int status, const QByteArray& body, const QString& current, std::optional<Info>* newer);

// The same version: 0.15.0 and 0.15.0.0 (a file version) are.
bool sameVersion(const QString& a, const QString& b);

// What an update downloads. The service sends one asset, the package asked
// for: the Setup ("-x64-setup.exe") or the portable zip ("-x64-portable.zip").
// Nothing when it sends another number of them, a name that is not that
// package, no size, or no valid digest (never downloaded unchecked).
enum class Package { Setup, Portable };
std::optional<Asset> packageAsset(const Info& info, Package package);

// Where to download it from, in order: the mirrors, then GitHub. Only
// https:// addresses; `loopbackHttp` (tests with a fake service on this
// computer, WINSHUN_UPDATE_FEED) lets http://127.0.0.1 and localhost in too.
QStringList downloadUrls(const Asset& asset, bool loopbackHttp = false);
bool loopbackHttpUrl(const QString& url);

// The page "more" opens: the service's html_url when it is on lcstp.com,
// else that site's own page for Win顺.
QString releasePage(const QString& pageUrl);
inline constexpr auto kProjectPage = "https://lcstp.com/projects/winshun";

// What the update dialog shows from the release notes. Their format: an
// opening paragraph, Chinese first, then English; under "## 新功能 · What's
// new" one line "- emoji 中文" per item, then an indented line of English.
// The words come as Markdown, a `code` span without its backticks.
struct Highlight {
    QString symbol; // the leading emoji, or empty
    QString text;
    bool operator==(const Highlight&) const = default;
};
QString summary(const QString& notes, bool chinese); // the opening paragraph's half in that language
QList<Highlight> highlights(const QString& notes, bool chinese);

} // namespace ws::release
