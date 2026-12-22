#pragma once

#include <QByteArrayView>
#include <QString>
#include <QStringView>

// What a copied web address leads to (GitHub #573): the page's title and a
// line or two about it, so that the clipboard history can say what a link is
// instead of showing only its address. Read here; asked for by the app
// (Clipboard, when the user looks at the link's preview), kept by ClipStore.
namespace ws::linkpage {

constexpr qsizetype kTitleLength = 200; // characters kept of a title ...
constexpr qsizetype kSummaryLength = 300; // ... and of what the page says of itself

struct Page {
    QString title; // one line; empty: the page gave none
    QString summary; // one paragraph as one line; empty: none
    bool empty() const { return title.isEmpty() && summary.isEmpty(); }
};

// The address to ask for a copied link's page: the link itself when it is
// http or https, "https://" before one that starts at "www."; empty for
// anything else (ftp, text that is no address).
QString address(QStringView link);

// The site of a link, a favorite's name until it has one:
// "mp.weixin.qq.com", without a leading "www."; empty if it has none.
QString host(QStringView link);

// A link's address as a row says it beside the page's title: whole, without
// "https://", "www." and a "/" at its end ("localhost:3000/admin").
QString shortAddress(QStringView link);

// The title a browser copied with the address: `html` is the clipboard's
// "HTML Format" (with its header) of a copy whose text is `link`. Edge puts
// an address copied from its bar there as <a href="address">the page's
// title</a>. Empty unless the HTML is that one link to that address with
// words of its own (the address again is no title).
QString copiedTitle(QByteArrayView html, QStringView link);

// The title and the summary in a page's HTML (`body`, as much of it as was
// read: both are in its head). The title: og:title, twitter:title, else
// <title>; the summary: og:description, the description, twitter:description.
// In the charset `contentType` names, else the one the page names (<meta
// charset>), else UTF-8 when the bytes are that, else GB18030.
Page read(QByteArrayView body, QStringView contentType);

} // namespace ws::linkpage
