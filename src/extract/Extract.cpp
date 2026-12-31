#include "Extract.h"

#include "Cfb.h"
#include "Formats.h"
#include "Zip.h"

#include <cstring>

namespace ws::extract {

namespace {

constexpr std::size_t kMaxTextFile = 64u << 20; // an HTML or text file under a document's name

bool isText(std::string_view head)
{
    if (head.size() >= 2
        && ((head[0] == '\xFF' && head[1] == '\xFE') || (head[0] == '\xFE' && head[1] == '\xFF')))
        return true; // UTF-16
    return std::memchr(head.data(), 0, head.size()) == nullptr;
}

} // namespace

const char* statusName(Status status) noexcept
{
    switch (status) {
    case Status::Ok:
        return "ok";
    case Status::NoText:
        return "no text";
    case Status::Encrypted:
        return "encrypted";
    case Status::Unsupported:
        return "unsupported";
    case Status::Broken:
        return "broken";
    case Status::Failed:
        return "failed";
    }
    return "?";
}

Status extract(Source& source, const Options& options, doctext::DocText& out)
{
    out = {};
    Writer writer(out, options.maxText);
    const unsigned codePage = options.codePage != 0 ? options.codePage : ::GetACP();
    char buffer[2048];
    const std::size_t got = source.read(0, buffer, sizeof buffer);
    const std::string_view head(buffer, got);

    Status status = Status::Unsupported;
    if (head.starts_with("PK\x03\x04")) {
        Zip zip(source, options.unpackBudget);
        if (!zip.ok())
            status = Status::Broken;
        else if (zip.find("META-INF/container.xml")) // an EPUB; Office's packages have none
            status = extractEpub(zip, writer, codePage);
        else if (zip.find("OFD.xml")) // an OFD document (GB/T 33190)
            status = extractOfd(zip, writer);
        else
            status = extractOoxml(zip, writer, out);
    } else if (Cfb::isCfb(head)) {
        Cfb cfb(source);
        if (!cfb.ok())
            status = Status::Broken;
        else if (cfb.has(u"EncryptedPackage"))
            status = Status::Encrypted; // Office Open XML with a password
        else if (cfb.has(u"WordDocument"))
            status = extractDoc(cfb, writer, codePage);
        else if (cfb.has(u"Workbook") || cfb.has(u"Book"))
            status = extractXls(cfb, writer, codePage);
        else if (cfb.has(u"PowerPoint Document"))
            status = extractPpt(cfb, writer);
    } else if (head.substr(0, 1024).find("%PDF-") != std::string_view::npos) {
        status = extractPdf(source, writer);
    } else if (looksLikeRtf(head)) {
        std::string bytes(static_cast<std::size_t>(std::min<std::uint64_t>(source.size(), kMaxTextFile)), '\0');
        bytes.resize(source.read(0, bytes.data(), bytes.size()));
        status = extractRtf(bytes, writer, codePage);
    } else if (isText(head)) {
        std::string bytes(static_cast<std::size_t>(std::min<std::uint64_t>(source.size(), kMaxTextFile)), '\0');
        bytes.resize(source.read(0, bytes.data(), bytes.size()));
        if (looksLikeMhtml(head))
            status = extractMhtml(bytes, writer, codePage);
        else if (looksLikeMarkup(head))
            status = extractMarkup(bytes, writer, codePage);
        else
            status = extractPlain(bytes, writer, codePage);
    }
    writer.finish();
    // What was read before a part turned out broken still counts.
    if (!out.text.empty())
        return Status::Ok;
    if (status == Status::Ok)
        return Status::NoText;
    out = {};
    return status;
}

Status extractTable(Source& source, const Options& options, tableproto::Workbook& out)
{
    out = {};
    const unsigned codePage = options.codePage != 0 ? options.codePage : ::GetACP();
    char buffer[2048];
    const std::size_t got = source.read(0, buffer, sizeof buffer);
    const std::string_view head(buffer, got);

    if (head.starts_with("PK\x03\x04")) {
        Zip zip(source, options.unpackBudget);
        if (!zip.ok())
            return Status::Broken;
        if (zip.find("META-INF/container.xml") || zip.find("OFD.xml"))
            return Status::Unsupported;
        return extractOoxmlTable(zip, options, out);
    }
    if (Cfb::isCfb(head)) {
        Cfb cfb(source);
        if (!cfb.ok())
            return Status::Broken;
        if (cfb.has(u"EncryptedPackage"))
            return Status::Encrypted;
        if (cfb.has(u"Workbook") || cfb.has(u"Book"))
            return extractXlsTable(cfb, codePage, options, out);
        return Status::Unsupported;
    }
    if (isText(head) && looksLikeMhtml(head)) {
        std::string bytes(static_cast<std::size_t>(std::min<std::uint64_t>(source.size(), kMaxTextFile)), '\0');
        bytes.resize(source.read(0, bytes.data(), bytes.size()));
        return extractMhtmlTable(bytes, codePage, options, out);
    }
    if (isText(head) && looksLikeMarkup(head)) {
        std::string bytes(static_cast<std::size_t>(std::min<std::uint64_t>(source.size(), kMaxTextFile)), '\0');
        bytes.resize(source.read(0, bytes.data(), bytes.size()));
        return extractMarkupTable(bytes, codePage, options, out);
    }
    return Status::Unsupported;
}

} // namespace ws::extract
