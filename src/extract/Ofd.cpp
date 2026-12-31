// OFD (GB/T 33190-2016, Open Fixed-layout Document): a zip of XML files used
// for Chinese electronic invoices and official documents. OFD.xml lists one or
// more DocBody entries, each pointing to a Document.xml whose Pages list each
// page's Content.xml (and optional TemplatePage layers). Read here: DocInfo
// metadata, referenced templates, and every TextObject's TextCode runs in page
// order. Images, paths, signatures and embedded fonts are not read.

#include "Formats.h"
#include "Xml.h"
#include "Zip.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ws::extract {

namespace {

using Token = XmlReader::Token;

constexpr std::size_t kMaxDocs = 64;
constexpr std::size_t kMaxPages = 10000;
constexpr std::size_t kMaxTemplates = 256;
constexpr std::size_t kMaxMetaBytes = 4096;
constexpr std::size_t kMaxKeywords = 32;
constexpr std::size_t kMaxPageTemplates = 16;

XmlReader::Fill fillFrom(Zip::Entry& entry)
{
    return [&entry](char* buffer, std::size_t capacity) { return entry.read(buffer, capacity); };
}

std::string trimAscii(std::string_view text)
{
    std::size_t start = 0;
    while (start < text.size() && static_cast<unsigned char>(text[start]) <= ' ')
        ++start;
    std::size_t end = text.size();
    while (end > start && static_cast<unsigned char>(text[end - 1]) <= ' ')
        --end;
    return std::string(text.substr(start, end - start));
}

struct Box {
    bool valid = false;
    double y = 0;
    double h = 0;
};

// Boundary="x y w h" (in millimetres).
Box parseBoundary(std::string_view value)
{
    double nums[4] {};
    int count = 0;
    const char* p = value.data();
    const char* const end = p + value.size();
    while (p < end && count < 4) {
        while (p < end && static_cast<unsigned char>(*p) <= ' ')
            ++p;
        if (p >= end)
            break;
        char* next = nullptr;
        const double v = std::strtod(p, &next);
        if (next == p)
            break;
        nums[count++] = v;
        p = next;
    }
    if (count < 4 || !std::isfinite(nums[1]) || !std::isfinite(nums[3]))
        return {};
    return {true, nums[1], std::max(0.0, nums[3])};
}

struct DocBody {
    std::string title;
    std::string author;
    std::string subject;
    std::vector<std::string> keywords;
    std::string docRoot;
};

bool readOfdIndex(Zip& zip, std::size_t index, std::vector<DocBody>& bodies)
{
    const auto entry = zip.open(index);
    if (!entry)
        return false;
    XmlReader xml(fillFrom(*entry));
    DocBody current;
    bool inBody = false;
    bool inInfo = false;
    enum class Field { None, Title, Author, Subject, Keyword, DocRoot } field = Field::None;
    std::string value;
    for (Token t = xml.next(); t != Token::Done; t = xml.next()) {
        const std::string_view name = xml.name();
        if (t == Token::Start) {
            if (name == "DocBody") {
                inBody = true;
                inInfo = false;
                current = {};
            } else if (inBody && name == "DocInfo") {
                inInfo = true;
            } else if (inBody && name == "DocRoot") {
                field = Field::DocRoot;
                value.clear();
            } else if (inInfo) {
                if (name == "Title") field = Field::Title;
                else if (name == "Author") field = Field::Author;
                else if (name == "Subject") field = Field::Subject;
                else if (name == "Keyword") field = Field::Keyword;
                else continue;
                value.clear();
            }
        } else if (t == Token::Text) {
            if (field != Field::None && value.size() < kMaxMetaBytes)
                value.append(xml.text());
        } else if (t == Token::End) {
            if (field != Field::None) {
                const std::string trimmed = trimAscii(value);
                if (!trimmed.empty()) {
                    switch (field) {
                    case Field::Title: if (current.title.empty()) current.title = trimmed; break;
                    case Field::Author: if (current.author.empty()) current.author = trimmed; break;
                    case Field::Subject: if (current.subject.empty()) current.subject = trimmed; break;
                    case Field::Keyword:
                        if (current.keywords.size() < kMaxKeywords)
                            current.keywords.push_back(trimmed);
                        break;
                    case Field::DocRoot:
                        if (current.docRoot.empty())
                            current.docRoot = resolvePartPath("OFD.xml", trimmed);
                        break;
                    case Field::None:
                        break;
                    }
                }
                field = Field::None;
            }
            if (name == "DocInfo") {
                inInfo = false;
            } else if (name == "DocBody" && inBody) {
                inBody = false;
                if (!current.docRoot.empty() && bodies.size() < kMaxDocs)
                    bodies.push_back(std::move(current));
            }
        }
    }
    return !bodies.empty();
}

struct Document {
    std::unordered_map<std::string, std::string> templates;
    std::vector<std::string> pages;
};

bool readDocument(Zip& zip, const std::string& docRoot, Document& out)
{
    const auto index = zip.find(docRoot);
    if (!index)
        return false;
    const auto entry = zip.open(*index);
    if (!entry)
        return false;
    XmlReader xml(fillFrom(*entry));
    for (Token t = xml.next(); t != Token::Done; t = xml.next()) {
        if (t != Token::Start)
            continue;
        const std::string_view name = xml.name();
        if (name == "TemplatePage" && out.templates.size() < kMaxTemplates) {
            const std::string id = trimAscii(xml.attribute("ID"));
            const std::string loc = trimAscii(xml.attribute("BaseLoc"));
            if (!id.empty() && !loc.empty())
                out.templates.emplace(id, resolvePartPath(docRoot, loc));
        } else if (name == "Page" && out.pages.size() < kMaxPages) {
            const std::string loc = trimAscii(xml.attribute("BaseLoc"));
            if (!loc.empty())
                out.pages.push_back(resolvePartPath(docRoot, loc));
        }
    }
    return true;
}

struct LineState {
    bool hasPrev = false;
    double prevY = 0;
    double prevH = 0;

    void emit(Writer& out, const Box& box, std::string_view text)
    {
        if (text.empty() || out.full())
            return;
        if (hasPrev) {
            const bool sameLine = box.valid && std::abs(box.y - prevY) <= std::max(1.5, std::min(box.h, prevH) * 0.5);
            if (sameLine)
                out.space();
            else
                out.newline();
        }
        out.putUtf8(text);
        if (box.valid) {
            hasPrev = true;
            prevY = box.y;
            prevH = box.h;
        } else {
            hasPrev = false;
        }
    }
};

void readContentLayer(Zip& zip, const std::string& path, Writer& out, LineState& line, std::vector<std::string>* templateRefs)
{
    const auto index = zip.find(path);
    if (!index)
        return;
    const auto entry = zip.open(*index);
    if (!entry)
        return;
    XmlReader xml(fillFrom(*entry));
    bool inTextObject = false;
    bool inTextCode = false;
    Box objBox;
    std::string objText;
    for (Token t = xml.next(); t != Token::Done && !out.full(); t = xml.next()) {
        const std::string_view name = xml.name();
        if (t == Token::Start) {
            if (templateRefs && name == "Template" && templateRefs->size() < kMaxPageTemplates) {
                const std::string id = trimAscii(xml.attribute("TemplateID"));
                if (!id.empty())
                    templateRefs->push_back(id);
            } else if (name == "TextObject") {
                inTextObject = true;
                inTextCode = false;
                objBox = parseBoundary(xml.attribute("Boundary"));
                objText.clear();
            } else if (inTextObject && name == "TextCode") {
                inTextCode = true;
            }
        } else if (t == Token::Text) {
            if (inTextCode)
                objText.append(xml.text());
        } else if (t == Token::End) {
            if (name == "TextCode") {
                inTextCode = false;
            } else if (name == "TextObject" && inTextObject) {
                inTextObject = false;
                inTextCode = false;
                line.emit(out, objBox, objText);
                objText.clear();
            }
        }
    }
}

} // namespace

Status extractOfd(Zip& zip, Writer& out)
{
    const auto ofdIndex = zip.find("OFD.xml");
    if (!ofdIndex)
        return Status::Broken;
    if (zip.encrypted(*ofdIndex))
        return Status::Encrypted;

    std::vector<DocBody> bodies;
    if (!readOfdIndex(zip, *ofdIndex, bodies))
        return Status::Broken;

    std::uint32_t pageNumber = 0;
    std::size_t totalPages = 0;
    std::size_t encryptedPages = 0;

    for (const DocBody& body : bodies) {
        if (out.full())
            break;
        for (const std::string& meta : {body.title, body.author, body.subject}) {
            if (!meta.empty() && !out.full()) {
                out.putUtf8(meta);
                out.newline();
            }
        }
        for (const std::string& kw : body.keywords) {
            if (!kw.empty() && !out.full()) {
                out.putUtf8(kw);
                out.newline();
            }
        }
        const auto docIndex = zip.find(body.docRoot);
        if (docIndex && zip.encrypted(*docIndex)) {
            ++totalPages;
            ++encryptedPages;
            continue;
        }
        Document doc;
        if (!readDocument(zip, body.docRoot, doc))
            continue;
        for (const std::string& pagePath : doc.pages) {
            if (out.full())
                break;
            ++totalPages;
            ++pageNumber;
            const auto pageIndex = zip.find(pagePath);
            if (!pageIndex)
                continue;
            if (zip.encrypted(*pageIndex)) {
                ++encryptedPages;
                continue;
            }
            out.place(doctext::PlaceKind::Page, pageNumber);
            // Collect template references and page text; emit referenced templates
            // first so invoice field labels precede or accompany their values.
            LineState line;
            std::vector<std::string> templateRefs;
            readContentLayer(zip, pagePath, out, line, &templateRefs);
            if (!templateRefs.empty() && !out.full()) {
                for (const std::string& tplId : templateRefs) {
                    const auto it = doc.templates.find(tplId);
                    if (it != doc.templates.end() && !out.full()) {
                        out.newline();
                        LineState tplLine;
                        readContentLayer(zip, it->second, out, tplLine, nullptr);
                    }
                }
            }
            out.newline();
        }
    }

    if (totalPages > 0 && encryptedPages == totalPages)
        return Status::Encrypted;
    return Status::Ok;
}

} // namespace ws::extract
