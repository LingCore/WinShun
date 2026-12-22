#include "PdfPages.h"

#include "PdfFile.h"

#include "fpdf_formfill.h"
#include "fpdf_text.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <utility>

namespace ws::extract {

namespace {

template <auto Close> struct Closer {
    template <typename T> void operator()(T* p) const { Close(p); }
};
struct ClosePage {
    FPDF_FORMHANDLE form = nullptr; // knows the page too
    void operator()(FPDF_PAGE page) const
    {
        if (form)
            FORM_OnBeforeClosePage(page, form);
        FPDF_ClosePage(page);
    }
};
using Page = std::unique_ptr<std::remove_pointer_t<FPDF_PAGE>, ClosePage>;
using TextPage = std::unique_ptr<std::remove_pointer_t<FPDF_TEXTPAGE>, Closer<FPDFText_ClosePage>>;
using Find = std::unique_ptr<std::remove_pointer_t<FPDF_SCHHANDLE>, Closer<FPDFText_FindClose>>;
using Bitmap = std::unique_ptr<std::remove_pointer_t<FPDF_BITMAP>, Closer<FPDFBitmap_Destroy>>;

constexpr std::size_t kKeptPages = 4; // parsed: zoomed, or scrolled back to, they are drawn again at once
constexpr int kMaxMarks = 2000; // on one page
constexpr std::uint32_t kLargestSide = 200'000; // of a whole page at the scale it is drawn, px
constexpr extractproto::PageSize kUnknownSize {612, 792}; // PDFium's own for a page that says nothing usable

// The colour of the words found laid over what is there, as a marker pen
// does: white paper takes the colour, black letters stay black.
void mark(unsigned char* bgra, int width, int height, int left, int top, int right, int bottom)
{
    constexpr unsigned kBlue = 0x8A, kGreen = 0xE0, kRed = 0xFF; // PreviewBody.qml's markFill on white
    left = std::clamp(left, 0, width);
    right = std::clamp(right, 0, width);
    top = std::clamp(top, 0, height);
    bottom = std::clamp(bottom, 0, height);
    for (int y = top; y < bottom; ++y) {
        unsigned char* p = bgra + (static_cast<std::size_t>(y) * width + left) * 4;
        for (int x = left; x < right; ++x, p += 4) {
            p[0] = static_cast<unsigned char>(p[0] * kBlue / 255);
            p[1] = static_cast<unsigned char>(p[1] * kGreen / 255);
            p[2] = static_cast<unsigned char>(p[2] * kRed / 255);
        }
    }
}

} // namespace

struct PdfPages::Private {
    std::unique_ptr<PdfFile> file;
    std::vector<extractproto::PageSize> sizes;
    std::vector<std::u16string> words;
    // The form in it, if any: PDFium draws what is filled in, and the seals of
    // digital signatures (an invoice's), only through one.
    FPDF_FORMFILLINFO formInfo {};
    FPDF_FORMHANDLE form = nullptr;
    std::deque<std::pair<std::uint32_t, Page>> kept; // the last used first

    ~Private()
    {
        const std::lock_guard lock(pdfiumMutex());
        kept.clear(); // before their form, and that before the document
        if (form)
            FPDFDOC_ExitFormFillEnvironment(form);
    }

    FPDF_PAGE page(std::uint32_t index)
    {
        const auto it = std::ranges::find(kept, index, &std::pair<std::uint32_t, Page>::first);
        if (it != kept.end()) {
            std::rotate(kept.begin(), it, it + 1);
            return kept.front().second.get();
        }
        Page made(FPDF_LoadPage(file->doc(), static_cast<int>(index)), ClosePage {form});
        if (!made)
            return nullptr;
        if (form)
            FORM_OnAfterLoadPage(made.get(), form);
        kept.emplace_front(index, std::move(made));
        if (kept.size() > kKeptPages)
            kept.pop_back();
        return kept.front().second.get();
    }

    static Find search(FPDF_TEXTPAGE text, const std::u16string& word)
    {
        return Find(FPDFText_FindStart(text, reinterpret_cast<FPDF_WIDESTRING>(word.c_str()), 0, 0)); // any case
    }
};

PdfPages::PdfPages(std::unique_ptr<Private> p)
    : d(std::move(p))
{
}

PdfPages::~PdfPages() = default;

std::unique_ptr<PdfPages> PdfPages::open(Source& source, std::vector<std::u16string> words, Status& status)
{
    auto p = std::make_unique<Private>();
    p->file = std::make_unique<PdfFile>(source, status);
    if (!p->file->doc())
        return nullptr;
    std::erase_if(words, [](const std::u16string& word) { return word.empty(); });
    p->words = std::move(words);
    {
        const std::lock_guard lock(pdfiumMutex());
        const int count = std::clamp(FPDF_GetPageCount(p->file->doc()), 0, static_cast<int>(extractproto::kMaxPages));
        p->sizes.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            FS_SIZEF size {};
            const bool usable = FPDF_GetPageSizeByIndexF(p->file->doc(), i, &size) && size.width >= 1 && size.height >= 1
                && size.width <= kLargestSide && size.height <= kLargestSide;
            p->sizes.push_back(usable ? extractproto::PageSize {size.width, size.height} : kUnknownSize);
        }
    }
    if (!p->sizes.empty() && FPDF_GetFormType(p->file->doc()) != FORMTYPE_NONE) {
        const std::lock_guard lock(pdfiumMutex());
        p->formInfo.version = 1; // only drawn: nothing it could call back for
        p->form = FPDFDOC_InitFormFillEnvironment(p->file->doc(), &p->formInfo);
    }
    if (p->sizes.empty()) {
        status = Status::Broken;
        return nullptr;
    }
    status = Status::Ok;
    return std::unique_ptr<PdfPages>(new PdfPages(std::move(p)));
}

const std::vector<extractproto::PageSize>& PdfPages::sizes() const
{
    return d->sizes;
}

bool PdfPages::draw(const extractproto::PagePart& part, unsigned char* bgra)
{
    if (part.page >= d->sizes.size() || part.width == 0 || part.height == 0 || part.width > kLargestSide
        || part.height > kLargestSide || part.partWidth == 0 || part.partHeight == 0 || part.left >= part.width
        || part.top >= part.height || part.partWidth > part.width - part.left || part.partHeight > part.height - part.top)
        return false;
    const std::lock_guard lock(pdfiumMutex());
    FPDF_PAGE page = d->page(part.page);
    if (!page)
        return false;
    const int width = static_cast<int>(part.partWidth);
    const int height = static_cast<int>(part.partHeight);
    const int left = -static_cast<int>(part.left);
    const int top = -static_cast<int>(part.top);
    const int wide = static_cast<int>(part.width);
    const int high = static_cast<int>(part.height);
    {
        const Bitmap bitmap(FPDFBitmap_CreateEx(width, height, FPDFBitmap_BGRx, bgra, width * 4));
        if (!bitmap)
            return false;
        FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF); // paper
        FPDF_RenderPageBitmap(bitmap.get(), page, left, top, wide, high, 0, FPDF_ANNOT);
        if (d->form)
            FPDF_FFLDraw(d->form, bitmap.get(), page, left, top, wide, high, 0, FPDF_ANNOT);
    }
    if (!d->words.empty()) {
        if (const TextPage text {FPDFText_LoadPage(page)}) {
            int marks = 0;
            for (const std::u16string& word : d->words) {
                const Find found = Private::search(text.get(), word);
                while (found && marks < kMaxMarks && FPDFText_FindNext(found.get())) {
                    const int rects = FPDFText_CountRects(
                        text.get(), FPDFText_GetSchResultIndex(found.get()), FPDFText_GetSchCount(found.get()));
                    for (int i = 0; i < rects && marks < kMaxMarks; ++i, ++marks) {
                        double l = 0, t = 0, r = 0, b = 0;
                        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                        if (!FPDFText_GetRect(text.get(), i, &l, &t, &r, &b)
                            || !FPDF_PageToDevice(page, left, top, wide, high, 0, l, t, &x0, &y0)
                            || !FPDF_PageToDevice(page, left, top, wide, high, 0, r, b, &x1, &y1))
                            continue;
                        const auto [xs, xe] = std::minmax(x0, x1); // a turned page swaps them
                        const auto [ys, ye] = std::minmax(y0, y1);
                        mark(bgra, width, height, xs, ys - 1, xe + 1, ye + 1);
                    }
                }
            }
        }
    }
    // What PDFium leaves in the fourth byte is anything; a picture's is opaque.
    const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    auto* const out = reinterpret_cast<std::uint32_t*>(bgra);
    for (std::size_t i = 0; i < pixels; ++i)
        out[i] |= 0xFF000000u;
    return true;
}

extractproto::Match PdfPages::find(std::uint32_t from, std::chrono::milliseconds budget)
{
    const auto until = std::chrono::steady_clock::now() + budget;
    extractproto::Match match;
    const auto count = static_cast<std::uint32_t>(d->sizes.size());
    const std::lock_guard lock(pdfiumMutex());
    for (std::uint32_t i = from; i < count && !d->words.empty(); ++i) {
        // Its own, not one kept: going through them all is not to push out the pages in sight.
        const Page page(FPDF_LoadPage(d->file->doc(), static_cast<int>(i)));
        if (const TextPage text {page ? FPDFText_LoadPage(page.get()) : nullptr}) {
            int first = -1;
            int length = 0;
            for (const std::u16string& word : d->words) {
                const Find found = Private::search(text.get(), word);
                if (!found || !FPDFText_FindNext(found.get()))
                    continue;
                if (const int at = FPDFText_GetSchResultIndex(found.get()); first < 0 || at < first) {
                    first = at;
                    length = FPDFText_GetSchCount(found.get());
                }
            }
            if (first >= 0) {
                match.found = 1;
                match.page = i;
                constexpr int kGrid = 10'000;
                double l = 0, t = 0, r = 0, b = 0;
                int x = 0, y = 0;
                if (FPDFText_CountRects(text.get(), first, length) > 0 && FPDFText_GetRect(text.get(), 0, &l, &t, &r, &b)
                    && FPDF_PageToDevice(page.get(), 0, 0, kGrid, kGrid, 0, l, t, &x, &y))
                    match.y = std::clamp(static_cast<float>(y) / kGrid, 0.0f, 1.0f);
                return match;
            }
        }
        match.page = i + 1;
        if (std::chrono::steady_clock::now() >= until)
            return match;
    }
    match.page = count;
    return match;
}

} // namespace ws::extract
