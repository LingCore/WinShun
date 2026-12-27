#include "PictureBlur.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <emmintrin.h>

namespace ws::capture::annot {

namespace {

// Red, green, blue and how much of the cell could be read (0..1), the colours already times that.
using Cell = __m128;

int floorDiv(int a, int b)
{
    return a >= 0 ? a / b : -((b - 1 - a) / b);
}

struct Grid {
    int left = 0; // in cells, from the picture's own corner
    int top = 0;
    int width = 0;
    int height = 0;
    std::vector<Cell> cells;

    Cell* row(int y) { return cells.data() + std::size_t(y) * std::size_t(width); }
    const Cell* row(int y) const { return cells.data() + std::size_t(y) * std::size_t(width); }
};

class Blurrer {
public:
    Blurrer(QImage& patch, const QImage& base, const QRect& sample, const QImage& closed, const PictureBlur& how)
        : m_patch(patch)
        , m_base(base)
        , m_box(patch.offset(), patch.size())
        , m_sample(sample & base.rect() & m_box)
        , m_closed(closed)
        , m_origin(sample.topLeft())
        , m_step(std::max(1, int(how.sigma / 5)))
        , m_radius(std::max(1, int(std::lround(how.sigma / m_step - 0.5)))) // three boxes: sigma² = r² + r
        , m_shift(int(std::ceil(how.sigma / m_step)))
        , m_seed(how.seed)
        , m_ground(how.ground)
    {
    }

    void run()
    {
        // In bands, so that a long screenshot needs no small copy of all of itself.
        constexpr int kBand = 1024;
        Grid grid;
        std::vector<Cell> spare;
        for (int top = m_box.top(); top <= m_box.bottom(); top += kBand)
            band(grid, spare, top, std::min(top + kBand - 1, m_box.bottom()));
    }

private:
    // The cell whose middle is at or before that of pixel `v`, and how far on it is, in half pixels.
    int cellBefore(int v) const { return floorDiv(2 * v + 1 - m_step, 2 * m_step); }
    int beyond(int v) const { return 2 * v + 1 - m_step - cellBefore(v) * 2 * m_step; }

    void band(Grid& grid, std::vector<Cell>& spare, int top, int bottom)
    {
        const int margin = m_shift + 3 * m_radius;
        grid.left = cellBefore(m_box.left()) - margin;
        grid.top = cellBefore(top) - margin;
        grid.width = cellBefore(m_box.right()) + 2 + margin - grid.left;
        grid.height = cellBefore(bottom) + 2 + margin - grid.top;
        grid.cells.resize(std::size_t(grid.width) * std::size_t(grid.height));
        shrink(grid);
        spare.resize(grid.cells.size());
        scatter(grid, spare);
        for (int i = 0; i < 3; ++i) {
            spreadRows(grid, spare);
            spreadColumns(grid, spare);
        }
        settle(grid);
        enlarge(grid, top, bottom);
    }

    // The mean of each cell's readable pixels.
    void shrink(Grid& grid) const
    {
        const __m128 share = _mm_set1_ps(1.0f / float(m_step * m_step));
        const __m128i zero = _mm_setzero_si128();
        for (int cy = 0; cy < grid.height; ++cy) {
            Cell* cells = grid.row(cy);
            std::fill(cells, cells + grid.width, _mm_setzero_ps());
            const int y0 = (grid.top + cy) * m_step;
            for (int y = std::max(y0, m_sample.top()); y < y0 + m_step && y <= m_sample.bottom(); ++y) {
                const QRgb* line = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
                const int my = y - m_origin.y();
                const uchar* closed = my >= 0 && my < m_closed.height() ? m_closed.constScanLine(my) - m_origin.x() : nullptr;
                const int closedEnd = m_origin.x() + m_closed.width();
                for (int cx = 0; cx < grid.width; ++cx) {
                    const int x0 = (grid.left + cx) * m_step;
                    const int last = std::min(x0 + m_step - 1, m_sample.right());
                    __m128i sum = zero;
                    for (int x = std::max(x0, m_sample.left()); x <= last; ++x) {
                        if (closed && x < closedEnd && closed[x])
                            continue;
                        // 0xAARRGGBB with an alpha of 1, as four numbers: blue, green, red, one.
                        const __m128i pixel = _mm_cvtsi32_si128(int((line[x] & 0x00ffffffu) | 0x01000000u));
                        sum = _mm_add_epi32(sum, _mm_unpacklo_epi16(_mm_unpacklo_epi8(pixel, zero), zero));
                    }
                    cells[cx] = _mm_add_ps(cells[cx], _mm_cvtepi32_ps(_mm_shuffle_epi32(sum, _MM_SHUFFLE(3, 0, 1, 2))));
                }
            }
            for (int cx = 0; cx < grid.width; ++cx)
                cells[cx] = _mm_mul_ps(cells[cx], share);
        }
    }

    // One way's offsets (cells) along a row of the grid: random at every m_shift-th cell, eased between.
    void offsets(std::vector<float>& to, const Grid& grid, int cy, quint64 seed) const
    {
        constexpr int kSteps = 1024;
        const auto ease = [](float t) { return t * t * (3 - 2 * t); };
        const int row = floorDiv(grid.top + cy, m_shift);
        const float down = ease(float(grid.top + cy - row * m_shift) / float(m_shift));
        const auto at = [&](int column) {
            const float a = float(noise(seed, column, row, kSteps));
            const float b = float(noise(seed, column, row + 1, kSteps));
            return (a + down * (b - a)) * float(m_shift) / float(kSteps);
        };
        int column = floorDiv(grid.left, m_shift);
        float a = at(column);
        float b = at(column + 1);
        for (int cx = 0; cx < grid.width; ++cx) {
            const int in = grid.left + cx - column * m_shift;
            if (in == m_shift) {
                ++column;
                a = b;
                b = at(column + 1);
            }
            to[std::size_t(cx)] = a + ease(float(in % m_shift) / float(m_shift)) * (b - a);
        }
    }

    void scatter(Grid& grid, std::vector<Cell>& to) const
    {
        // Read the original cells throughout this pass. The following
        // spread can then overwrite them without copying the band.
        std::vector<float> across(std::size_t(grid.width));
        std::vector<float> down(std::size_t(grid.width));
        for (int cy = 0; cy < grid.height; ++cy) {
            offsets(across, grid, cy, m_seed);
            offsets(down, grid, cy, mix(m_seed));
            Cell* cells = to.data() + std::size_t(cy) * std::size_t(grid.width);
            for (int cx = 0; cx < grid.width; ++cx) {
                const int x = std::clamp(cx + int(std::lround(across[std::size_t(cx)])), 0, grid.width - 1);
                const int y = std::clamp(cy + int(std::lround(down[std::size_t(cx)])), 0, grid.height - 1);
                cells[cx] = grid.row(y)[x];
            }
        }
        grid.cells.swap(to);
    }

    // A running mean over 2 r + 1 cells; beyond the grid there is nothing (its margin is never shown).
    void spreadRows(Grid& grid, std::vector<Cell>& to) const
    {
        const __m128 share = _mm_set1_ps(1.0f / float(2 * m_radius + 1));
        for (int cy = 0; cy < grid.height; ++cy) {
            const Cell* cells = grid.row(cy);
            Cell* out = to.data() + std::size_t(cy) * std::size_t(grid.width);
            __m128 sum = _mm_setzero_ps();
            for (int cx = 0; cx < std::min(m_radius, grid.width); ++cx)
                sum = _mm_add_ps(sum, cells[cx]);
            for (int cx = 0; cx < grid.width; ++cx) {
                if (cx + m_radius < grid.width)
                    sum = _mm_add_ps(sum, cells[cx + m_radius]);
                if (cx - m_radius - 1 >= 0)
                    sum = _mm_sub_ps(sum, cells[cx - m_radius - 1]);
                out[cx] = _mm_mul_ps(sum, share);
            }
        }
        grid.cells.swap(to);
    }

    void spreadColumns(Grid& grid, std::vector<Cell>& to) const
    {
        const __m128 share = _mm_set1_ps(1.0f / float(2 * m_radius + 1));
        std::vector<Cell> sums(std::size_t(grid.width), _mm_setzero_ps());
        for (int cy = 0; cy < std::min(m_radius, grid.height); ++cy) {
            const Cell* cells = grid.row(cy);
            for (int cx = 0; cx < grid.width; ++cx)
                sums[std::size_t(cx)] = _mm_add_ps(sums[std::size_t(cx)], cells[cx]);
        }
        const std::vector<Cell> none(std::size_t(grid.width), _mm_setzero_ps());
        for (int cy = 0; cy < grid.height; ++cy) {
            const Cell* in = cy + m_radius < grid.height ? grid.row(cy + m_radius) : none.data();
            const Cell* gone = cy - m_radius - 1 >= 0 ? grid.row(cy - m_radius - 1) : none.data();
            Cell* out = to.data() + std::size_t(cy) * std::size_t(grid.width);
            for (int cx = 0; cx < grid.width; ++cx) {
                const __m128 sum = _mm_sub_ps(_mm_add_ps(sums[std::size_t(cx)], in[cx]), gone[cx]);
                sums[std::size_t(cx)] = sum;
                out[cx] = _mm_mul_ps(sum, share);
            }
        }
        grid.cells.swap(to);
    }

    // The colours for themselves again. The farther from anything readable, the nearer to the ground.
    void settle(Grid& grid) const
    {
        const __m128 ground = _mm_setr_ps(float(qRed(m_ground)), float(qGreen(m_ground)), float(qBlue(m_ground)), 1.0f);
        const __m128 little = _mm_mul_ps(ground, _mm_set1_ps(1.0f / 4096));
        const __m128 zero = _mm_setzero_ps();
        for (Cell& cell : grid.cells) {
            const __m128 sum = _mm_add_ps(_mm_max_ps(cell, zero), little); // the running sums can end just below 0
            cell = _mm_div_ps(sum, _mm_shuffle_ps(sum, sum, _MM_SHUFFLE(3, 3, 3, 3)));
        }
    }

    void enlarge(const Grid& grid, int top, int bottom)
    {
        const float half = 1.0f / float(2 * m_step);
        const int first = cellBefore(m_box.left()) - grid.left;
        std::vector<Cell> row(std::size_t(grid.width));
        for (int y = top; y <= bottom; ++y) {
            const int cy = cellBefore(y) - grid.top;
            const __m128 down = _mm_set1_ps(float(beyond(y)) * half);
            const Cell* above = grid.row(cy);
            const Cell* below = grid.row(cy + 1);
            for (int cx = first; cx < grid.width; ++cx)
                row[std::size_t(cx)] = _mm_add_ps(above[cx], _mm_mul_ps(down, _mm_sub_ps(below[cx], above[cx])));
            QRgb* line = reinterpret_cast<QRgb*>(m_patch.scanLine(y - m_box.top()));
            int cx = first;
            int in = beyond(m_box.left());
            for (int i = 0; i < m_box.width(); ++i, in += 2) {
                if (in >= 2 * m_step) {
                    in -= 2 * m_step;
                    ++cx;
                }
                const Cell a = row[std::size_t(cx)];
                const Cell b = row[std::size_t(cx) + 1];
                const __m128 c = _mm_add_ps(a, _mm_mul_ps(_mm_set1_ps(float(in) * half), _mm_sub_ps(b, a)));
                const __m128i whole = _mm_shuffle_epi32(_mm_cvtps_epi32(c), _MM_SHUFFLE(3, 0, 1, 2));
                const __m128i words = _mm_packs_epi32(whole, whole);
                line[i] = QRgb(_mm_cvtsi128_si32(_mm_packus_epi16(words, words))) | 0xff000000u;
            }
        }
    }

    QImage& m_patch;
    const QImage& m_base;
    QRect m_box;
    QRect m_sample; // what is read
    const QImage& m_closed;
    QPoint m_origin; // of m_closed
    int m_step; // a cell's side, px: the spreading is done on a small copy
    int m_radius;
    int m_shift; // cells
    quint64 m_seed;
    QRgb m_ground;
};

} // namespace

double PictureBlur::sigmaOf(int strength, qreal dpr)
{
    return std::clamp(8.5 * std::max(dpr, 1.0) + 0.5 * strength, 8.5, 200.0);
}

void blurPicture(QImage& patch, const QImage& base, const QRect& sample, const QImage& closed, const PictureBlur& how)
{
    Q_ASSERT(patch.format() == QImage::Format_RGB32 && base.depth() == 32);
    if (!patch.isNull())
        Blurrer(patch, base, sample, closed, how).run();
}

}
