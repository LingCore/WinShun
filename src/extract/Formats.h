#pragma once

// The readers behind extract(), one per family of formats.

#include "Extract.h"
#include "Writer.h"

#include <string>
#include <string_view>

namespace ws::extract {

class Cfb;
class Zip;

Status extractOoxml(Zip& zip, Writer& out, doctext::DocText& doc); // docx, xlsx, pptx
Status extractOoxmlTable(Zip& zip, const Options& options, tableproto::Workbook& out); // xlsx, xlsm, xltx, xltm
Status extractDoc(Cfb& cfb, Writer& out, unsigned codePage); // Word 97–2003 and Word 6.0/95
Status extractXls(Cfb& cfb, Writer& out, unsigned codePage); // Excel 97–2003, 5.0/95
Status extractXlsTable(Cfb& cfb, unsigned codePage, const Options& options, tableproto::Workbook& out);
Status extractPpt(Cfb& cfb, Writer& out); // PowerPoint 97–2003
Status extractPdf(Source& source, Writer& out);
// An e-book: the title, the authors and the pages' text in reading order.
Status extractEpub(Zip& zip, Writer& out, unsigned codePage);
// OFD (GB/T 33190): Chinese electronic invoices and official documents.
Status extractOfd(Zip& zip, Writer& out);
// Rich Text Format (often saved with a ".doc" extension by WordPad/WPS/OA systems).
Status extractRtf(std::string_view bytes, Writer& out, unsigned codePage);
bool looksLikeRtf(std::string_view head);
// MHTML / MIME HTML (Single File Web Page saved as ".doc" or ".xls").
Status extractMhtml(std::string_view bytes, Writer& out, unsigned codePage);
Status extractMhtmlTable(std::string_view bytes, unsigned codePage, const Options& options, tableproto::Workbook& out);
bool looksLikeMhtml(std::string_view head);
// A text file under a document's name: HTML or XML (an "xls" or "doc" exported
// by a web system), or plain text (a "csv" saved as xls).
Status extractMarkup(std::string_view bytes, Writer& out, unsigned codePage);
Status extractMarkupTable(std::string_view bytes, unsigned codePage, const Options& options, tableproto::Workbook& out);
Status extractPlain(std::string_view bytes, Writer& out, unsigned codePage);
bool looksLikeMarkup(std::string_view head); // <html, <?xml, <table...

// Single-byte and double-byte code pages to UTF-16 (MultiByteToWideChar),
// for formats that store text in one.
std::u16string decodeCodePage(std::string_view bytes, unsigned codePage);

} // namespace ws::extract
