#pragma once

#include <QByteArray>

#include <cstdio>
#include <string>
#include <vector>

// A PDF of pages, each a list of lines (Helvetica, so ASCII only), with a
// cross-reference table that points right.
inline QByteArray makePdf(const std::vector<std::vector<std::string>>& pages)
{
    std::vector<std::string> objects;
    const auto pageCount = pages.size();
    std::string kids;
    for (std::size_t p = 0; p < pageCount; ++p)
        kids += std::to_string(3 + 2 * p) + " 0 R ";
    const std::size_t font = 3 + 2 * pageCount;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objects.push_back("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(pageCount) + " >>");
    for (std::size_t p = 0; p < pageCount; ++p) {
        std::string content = "BT /F1 12 Tf 20 180 Td";
        for (const std::string& line : pages[p])
            content += " (" + line + ") Tj 0 -20 Td";
        content += " ET";
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 200] /Contents " + std::to_string(4 + 2 * p)
            + " 0 R /Resources << /Font << /F1 " + std::to_string(font) + " 0 R >> >> >>");
        objects.push_back("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream");
    }
    objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    std::string pdf = "%PDF-1.4\n";
    std::vector<std::size_t> offsets;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        offsets.push_back(pdf.size());
        pdf += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const std::size_t xref = pdf.size();
    pdf += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
    for (const std::size_t o : offsets) {
        char line[24];
        std::snprintf(line, sizeof line, "%010zu 00000 n \n", o);
        pdf += line;
    }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1) + " /Root 1 0 R >>\nstartxref\n"
        + std::to_string(xref) + "\n%%EOF\n";
    return QByteArray::fromStdString(pdf);
}
