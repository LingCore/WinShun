#pragma once

#include "Extract.h"

#include "fpdfview.h"

#include <mutex>

namespace ws::extract {

// PDFium is not thread-safe: held while it is used. (Only tools and tests
// read more than one file at once; WinShunExtract.exe has one thread.)
std::mutex& pdfiumMutex();

// A PDF open in PDFium, read from `source` as it is needed: that has to
// outlive this. doc() is null, and `status` says why, when it cannot be.
class PdfFile {
public:
    PdfFile(Source& source, Status& status);
    ~PdfFile();
    PdfFile(const PdfFile&) = delete;
    PdfFile& operator=(const PdfFile&) = delete;

    FPDF_DOCUMENT doc() const { return m_doc; }

private:
    FPDF_FILEACCESS m_access {}; // PDFium keeps a pointer to it
    FPDF_DOCUMENT m_doc = nullptr;
};

} // namespace ws::extract
