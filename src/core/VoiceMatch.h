#pragma once

#include "AppCatalog.h"
#include "Favorites.h"
#include "History.h"
#include "WebShortcut.h"

#include <QString>
#include <QStringList>
#include <QStringView>

namespace ws::voicematch {

// Normalizes a spoken target name for matching: trims edge whitespace and
// punctuation, folds case, collapses inner whitespace, and removes spaces
// sitting directly on a CJK <-> Latin/digit boundary (so "B 站" == "b站",
// "Win 顺" == "win顺", while "vs code" keeps its word boundary).
QString normalizeVoiceTarget(QStringView text);

struct WebSearchResolution {
    enum class Status { Ok, EmptyQuery, NoShortcuts, UnknownSite };
    Status status = Status::EmptyQuery;
    QString url;
    QString siteName;
};

// Resolves web_search for selections, OCR and voice commands.
// - Empty `site`: opens a complete address directly, otherwise uses the
//   default shortcut. A truncated selection is only ever a search term.
// - Non-empty `site`: matches configured shortcuts by keyword, name, common
//   spoken alias (e.g. "B站" -> 哔哩哔哩), host, or unique prefix/pinyin;
//   falls back to a small well-known search URL table (e.g. Google) when the
//   user explicitly named a major engine not in their list; returns UnknownSite
//   for unfamiliar site names instead of silently searching the default engine.
WebSearchResolution resolveWebSearch(const WebShortcuts& shortcuts, QStringView site, QStringView query, bool truncated = false);

struct LaunchTarget {
    enum class Status { Matched, Ambiguous, NotFound };
    enum class Kind { None, App, FavoriteFolder, FavoriteFile, FavoriteApp, WebPage, DefaultBrowser };
    Status status = Status::NotFound;
    Kind kind = Kind::None;
    QString target; // launchPath (App), file/folder path (Favorite), URL (WebPage), or empty (DefaultBrowser)
    QString displayName;
    bool recordHistory = false;
};

// Resolves a spoken "open <target>" request against WinShun's trusted user
// catalogs in priority order:
//   1. User favorites (exact keyword or name: folders, files, apps, web links;
//      never arbitrary shell commands).
//   2. WinShun AppCatalog (Start Menu, Store/MSIX, desktop shortcuts, portable
//      software folders, user aliases, built-in apps.txt aliases & pinyin).
//   3. Configured WebShortcuts (home pages) or explicit web address / major site.
// Ambiguous ties or weak guesses return Ambiguous / NotFound so the caller can
// open the launcher for explicit confirmation instead of starting the wrong item.
LaunchTarget resolveLaunchTarget(QStringView query, const AppList& apps, const FavoriteList& favorites,
    const WebShortcuts& shortcuts, const QStringList& history = {}, const History::Affinities& affinities = {});

} // namespace ws::voicematch
