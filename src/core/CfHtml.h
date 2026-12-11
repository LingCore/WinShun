#pragma once

#include <QByteArray>

// Windows' "HTML Format": a page, with a header before it saying in bytes where
// the page and the part copied begin and end. Written as browsers and Excel
// write it, a whole <html><body> page around the part: given a bare <table>,
// which is what QMimeData::setHtml puts there, WPS pastes the header into the
// first row along with the table.
namespace ws::cfhtml {

// `part`: the UTF-8 HTML to be pasted, without <html> or <body> of its own.
inline QByteArray make(const QByteArray& part)
{
    const QByteArray before = "<html><body>\r\n<!--StartFragment-->";
    const QByteArray after = "<!--EndFragment-->\r\n</body></html>";
    const auto header = [](qsizetype start, qsizetype end, qsizetype from, qsizetype to) {
        const auto place = [](qsizetype n) { return QByteArray::number(n).rightJustified(10, '0'); };
        return "Version:0.9\r\nStartHTML:" + place(start) + "\r\nEndHTML:" + place(end) + "\r\nStartFragment:" + place(from)
            + "\r\nEndFragment:" + place(to) + "\r\n";
    };
    const qsizetype start = header(0, 0, 0, 0).size();
    const qsizetype from = start + before.size();
    const qsizetype to = from + part.size();
    return header(start, to + after.size(), from, to) + before + part + after;
}

// What QMimeData calls that format, for setData() with make()'s bytes.
inline constexpr char16_t kMimeType[] = u"application/x-qt-windows-mime;value=\"HTML Format\"";

} // namespace ws::cfhtml
