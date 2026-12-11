#include "QrEncode.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace gestures {
namespace {

// ISO/IEC 18004 table 9, for the two levels used: the error correction
// codewords of each block, and how many blocks, by version (0 unused).
struct Level {
    int formatBits; // as the format information writes it
    std::array<std::uint8_t, 41> eccPerBlock;
    std::array<std::uint8_t, 41> blocks;
};

constexpr Level kMedium {0,
    {0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
        26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
    {0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
        17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49}};

constexpr Level kLow {1,
    {0, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
        28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8,
        8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25}};

// The modules of a version that carry codewords (what is left of the square
// after the finder, timing, alignment, format and version patterns).
int rawModules(int version)
{
    int n = (16 * version + 128) * version + 64;
    if (version >= 2) {
        const int align = version / 7 + 2;
        n -= (25 * align - 10) * align - 55;
        if (version >= 7)
            n -= 36;
    }
    return n;
}

int dataCodewords(int version, const Level& level)
{
    return rawModules(version) / 8 - level.eccPerBlock[version] * level.blocks[version];
}

// The bytes of a byte-mode segment that fit.
std::size_t capacity(int version, const Level& level)
{
    const int header = 4 + (version < 10 ? 8 : 16); // the mode, then the count
    return static_cast<std::size_t>((dataCodewords(version, level) * 8 - header) / 8);
}

// ---- Reed-Solomon over GF(256), x^8 + x^4 + x^3 + x^2 + 1 ----

std::uint8_t multiply(std::uint8_t x, std::uint8_t y)
{
    int z = 0;
    for (int i = 7; i >= 0; --i) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return static_cast<std::uint8_t>(z);
}

// The generator polynomial of `degree`, without its leading 1.
std::vector<std::uint8_t> generator(int degree)
{
    std::vector<std::uint8_t> g(degree, 0);
    g.back() = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            g[j] = multiply(g[j], root);
            if (j + 1 < degree)
                g[j] ^= g[j + 1];
        }
        root = multiply(root, 2);
    }
    return g;
}

std::vector<std::uint8_t> remainder(const std::uint8_t* data, std::size_t length, const std::vector<std::uint8_t>& g)
{
    std::vector<std::uint8_t> r(g.size(), 0);
    for (std::size_t i = 0; i < length; ++i) {
        const std::uint8_t factor = data[i] ^ r.front();
        std::rotate(r.begin(), r.begin() + 1, r.end());
        r.back() = 0;
        for (std::size_t j = 0; j < g.size(); ++j)
            r[j] ^= multiply(g[j], factor);
    }
    return r;
}

// The data's codewords split into blocks, each with its correction, and the
// lot interleaved: the first codeword of every block, then the second …
std::vector<std::uint8_t> interleaved(const std::vector<std::uint8_t>& data, int version, const Level& level)
{
    const int blocks = level.blocks[version];
    const int ecc = level.eccPerBlock[version];
    const int total = rawModules(version) / 8;
    const int shortBlocks = blocks - total % blocks; // the rest hold one more
    const int shortData = total / blocks - ecc;
    const std::vector<std::uint8_t> g = generator(ecc);

    std::vector<std::size_t> start(blocks);
    std::vector<std::size_t> length(blocks);
    std::vector<std::vector<std::uint8_t>> correction(blocks);
    std::size_t at = 0;
    for (int i = 0; i < blocks; ++i) {
        start[i] = at;
        length[i] = static_cast<std::size_t>(shortData + (i < shortBlocks ? 0 : 1));
        correction[i] = remainder(data.data() + at, length[i], g);
        at += length[i];
    }
    std::vector<std::uint8_t> out;
    out.reserve(total);
    for (int k = 0; k <= shortData; ++k) {
        for (int i = 0; i < blocks; ++i) {
            if (static_cast<std::size_t>(k) < length[i])
                out.push_back(data[start[i] + k]);
        }
    }
    for (int k = 0; k < ecc; ++k) {
        for (int i = 0; i < blocks; ++i)
            out.push_back(correction[i][k]);
    }
    return out;
}

// ---- the square ----

bool bit(int value, int i)
{
    return ((value >> i) & 1) != 0;
}

class Square {
public:
    explicit Square(int version)
        : m_version(version)
        , m_size(17 + 4 * version)
        , m_modules(static_cast<std::size_t>(m_size) * m_size, 0)
        , m_fixed(m_modules.size(), 0)
    {
        for (int i = 0; i < m_size; ++i) { // the timing lines
            fix(6, i, i % 2 == 0);
            fix(i, 6, i % 2 == 0);
        }
        finder(3, 3);
        finder(m_size - 4, 3);
        finder(3, m_size - 4);
        const std::vector<int> places = alignmentPlaces();
        const std::size_t last = places.empty() ? 0 : places.size() - 1;
        for (std::size_t i = 0; i < places.size(); ++i) {
            for (std::size_t j = 0; j < places.size(); ++j) {
                if (!((i == 0 && j == 0) || (i == 0 && j == last) || (i == last && j == 0))) // the finders' corners
                    alignment(places[i], places[j]);
            }
        }
        format(0, 0); // its place kept; written again once the mask is chosen
        versionInformation();
    }

    // The codewords' bits, up and down two columns at a time from the right.
    void write(const std::vector<std::uint8_t>& codewords)
    {
        std::size_t i = 0;
        for (int right = m_size - 1; right >= 1; right -= 2) {
            if (right == 6) // the timing column is no column of data
                right = 5;
            const bool upward = ((right + 1) & 2) == 0;
            for (int step = 0; step < m_size; ++step) {
                const int y = upward ? m_size - 1 - step : step;
                for (int x = right; x > right - 2; --x) {
                    if (!m_fixed[index(x, y)] && i < codewords.size() * 8) {
                        m_modules[index(x, y)] = bit(codewords[i / 8], 7 - static_cast<int>(i % 8));
                        ++i;
                    }
                }
            }
        }
    }

    // One of the eight masks over the data (again: off).
    void mask(int pattern)
    {
        for (int y = 0; y < m_size; ++y) {
            for (int x = 0; x < m_size; ++x) {
                bool flip = false;
                switch (pattern) {
                case 0: flip = (x + y) % 2 == 0; break;
                case 1: flip = y % 2 == 0; break;
                case 2: flip = x % 3 == 0; break;
                case 3: flip = (x + y) % 3 == 0; break;
                case 4: flip = (x / 3 + y / 2) % 2 == 0; break;
                case 5: flip = x * y % 2 + x * y % 3 == 0; break;
                case 6: flip = (x * y % 2 + x * y % 3) % 2 == 0; break;
                default: flip = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                if (flip && !m_fixed[index(x, y)])
                    m_modules[index(x, y)] ^= 1;
            }
        }
    }

    // The level and the mask, twice, with their BCH correction.
    void format(int levelBits, int pattern)
    {
        const int data = levelBits << 3 | pattern;
        int rest = data;
        for (int i = 0; i < 10; ++i)
            rest = (rest << 1) ^ ((rest >> 9) * 0x537);
        const int bits = (data << 10 | rest) ^ 0x5412;
        for (int i = 0; i <= 5; ++i)
            fix(8, i, bit(bits, i));
        fix(8, 7, bit(bits, 6));
        fix(8, 8, bit(bits, 7));
        fix(7, 8, bit(bits, 8));
        for (int i = 9; i < 15; ++i)
            fix(14 - i, 8, bit(bits, i));
        for (int i = 0; i < 8; ++i)
            fix(m_size - 1 - i, 8, bit(bits, i));
        for (int i = 8; i < 15; ++i)
            fix(8, m_size - 15 + i, bit(bits, i));
        fix(8, m_size - 8, true); // always dark
    }

    // How hard it is to read, as the standard scores it: long runs, blocks,
    // what looks like a finder, too much of one colour. The lowest mask wins.
    int penalty() const
    {
        int score = 0;
        int darkCount = 0;
        for (int line = 0; line < m_size; ++line) {
            for (const bool across : {true, false}) {
                int run = 0;
                int colour = -1;
                unsigned window = 0; // the last eleven modules
                for (int i = 0; i < m_size; ++i) {
                    const int m = across ? m_modules[index(i, line)] : m_modules[index(line, i)];
                    if (m == colour) {
                        ++run;
                        score += run == 5 ? 3 : run > 5 ? 1 : 0;
                    } else {
                        colour = m;
                        run = 1;
                    }
                    window = ((window << 1) | static_cast<unsigned>(m)) & 0x7FF;
                    if (i >= 10 && (window == 0x5D0 || window == 0x05D)) // 1011101 with four light on a side
                        score += 40;
                }
            }
        }
        for (int y = 0; y < m_size; ++y) {
            for (int x = 0; x < m_size; ++x) {
                const int m = m_modules[index(x, y)];
                darkCount += m;
                if (x + 1 < m_size && y + 1 < m_size && m == m_modules[index(x + 1, y)] && m == m_modules[index(x, y + 1)]
                    && m == m_modules[index(x + 1, y + 1)])
                    score += 3;
            }
        }
        const int total = m_size * m_size;
        score += ((std::abs(darkCount * 20 - total * 10) + total - 1) / total - 1) * 10;
        return score;
    }

    std::vector<std::uint8_t> take() { return std::move(m_modules); }

private:
    std::size_t index(int x, int y) const { return static_cast<std::size_t>(y) * m_size + x; }

    // A module of a pattern: not for data, not masked.
    void fix(int x, int y, bool dark)
    {
        m_modules[index(x, y)] = dark;
        m_fixed[index(x, y)] = 1;
    }

    // A finder and the light ring round it, centred at (x, y).
    void finder(int x, int y)
    {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int ring = std::max(std::abs(dx), std::abs(dy));
                if (x + dx >= 0 && x + dx < m_size && y + dy >= 0 && y + dy < m_size)
                    fix(x + dx, y + dy, ring != 2 && ring != 4);
            }
        }
    }

    void alignment(int x, int y)
    {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx)
                fix(x + dx, y + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
        }
    }

    std::vector<int> alignmentPlaces() const
    {
        if (m_version == 1)
            return {};
        const int count = m_version / 7 + 2;
        const int step = m_version == 32 ? 26 : (m_version * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
        std::vector<int> places {6};
        for (int i = count - 2; i >= 0; --i)
            places.push_back(m_size - 7 - i * step);
        return places;
    }

    void versionInformation()
    {
        if (m_version < 7)
            return;
        int rest = m_version;
        for (int i = 0; i < 12; ++i)
            rest = (rest << 1) ^ ((rest >> 11) * 0x1F25);
        const int bits = m_version << 12 | rest;
        for (int i = 0; i < 18; ++i) {
            const int a = m_size - 11 + i % 3;
            const int b = i / 3;
            fix(a, b, bit(bits, i));
            fix(b, a, bit(bits, i));
        }
    }

    int m_version;
    int m_size;
    std::vector<std::uint8_t> m_modules;
    std::vector<std::uint8_t> m_fixed;
};

} // namespace

QrPicture qrPicture(const QrCode& code, int module)
{
    QrPicture picture;
    picture.side = (code.size + 2 * kQrQuiet) * module;
    picture.pixels.assign(static_cast<std::size_t>(picture.side) * picture.side, 0xFFFFFFFFu);
    for (int y = 0; y < code.size * module; ++y) {
        const std::size_t row = static_cast<std::size_t>(y + kQrQuiet * module) * picture.side + kQrQuiet * module;
        for (int x = 0; x < code.size * module; ++x) {
            if (code.dark(x / module, y / module))
                picture.pixels[row + x] = 0xFF000000u;
        }
    }
    return picture;
}

std::optional<QrCode> qrCode(std::string_view utf8)
{
    if (utf8.empty() || utf8.size() > kQrMostBytes)
        return std::nullopt;
    const Level* level = &kMedium;
    int version = 1;
    while (version <= 40 && capacity(version, *level) < utf8.size())
        ++version;
    if (version > 40) { // too long for M: with less correction, from the start
        level = &kLow;
        version = 1;
        while (version <= 40 && capacity(version, *level) < utf8.size())
            ++version;
        if (version > 40)
            return std::nullopt;
    }

    const std::size_t room = static_cast<std::size_t>(dataCodewords(version, *level));
    std::vector<std::uint8_t> data;
    data.reserve(room);
    unsigned pending = 0;
    int pendingBits = 0;
    const auto put = [&](unsigned value, int bits) {
        for (int i = bits - 1; i >= 0; --i) {
            pending = (pending << 1) | ((value >> i) & 1);
            if (++pendingBits == 8) {
                data.push_back(static_cast<std::uint8_t>(pending));
                pending = 0;
                pendingBits = 0;
            }
        }
    };
    put(0b0100, 4); // byte mode
    put(static_cast<unsigned>(utf8.size()), version < 10 ? 8 : 16);
    for (const char c : utf8)
        put(static_cast<std::uint8_t>(c), 8);
    // The end mark, as far as there is room, then up to a whole byte.
    put(0, static_cast<int>(std::min<std::size_t>(4, (room - data.size()) * 8 - pendingBits)));
    if (pendingBits > 0)
        put(0, 8 - pendingBits);
    for (std::uint8_t filler = 0xEC; data.size() < room; filler ^= 0xEC ^ 0x11)
        data.push_back(filler);

    Square square(version);
    square.write(interleaved(data, version, *level));
    int best = 0;
    int bestPenalty = -1;
    for (int pattern = 0; pattern < 8; ++pattern) {
        square.mask(pattern);
        square.format(level->formatBits, pattern);
        const int penalty = square.penalty();
        if (bestPenalty < 0 || penalty < bestPenalty) {
            best = pattern;
            bestPenalty = penalty;
        }
        square.mask(pattern); // off again
    }
    square.mask(best);
    square.format(level->formatBits, best);

    QrCode code;
    code.version = version;
    code.size = 17 + 4 * version;
    code.modules = square.take();
    return code;
}

} // namespace gestures
