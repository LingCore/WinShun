#include "TextUtil.h"

#include <emmintrin.h> // SSE2: always available on x64
#include <immintrin.h> // AVX2: dispatched at runtime after CPUID + XGETBV
#include <intrin.h>

#include <algorithm>
#include <bit>
#include <cstdint>

namespace ws::text {

namespace {

bool detectAvx2() noexcept
{
    int info[4] {};
    __cpuid(info, 0);
    if (info[0] < 7)
        return false;
    __cpuid(info, 1);
    const bool osxsave = (info[2] & (1 << 27)) != 0;
    const bool avx = (info[2] & (1 << 28)) != 0;
    if (!osxsave || !avx)
        return false;
    if ((_xgetbv(0) & 0x6) != 0x6)
        return false;
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0;
}

inline unsigned char foldMaskOf(unsigned char foldedByte) noexcept
{
    return (foldedByte >= 'a' && foldedByte <= 'z') ? 0x20u : 0x00u;
}

inline bool verifyInner(const char* p, std::size_t pos, std::string_view needle) noexcept
{
    const std::size_t m = needle.size();
    std::size_t j = 1;
    while (j + 1 < m && fold(p[pos + j]) == static_cast<unsigned char>(needle[j]))
        ++j;
    return j + 1 >= m;
}

__declspec(noinline) std::size_t findFoldedPaddedAvx2(std::string_view hay, std::string_view needle) noexcept
{
    const std::size_t n = hay.size();
    const std::size_t m = needle.size();
    const auto first = static_cast<unsigned char>(needle[0]);
    const __m256i fMask = _mm256_set1_epi8(static_cast<char>(foldMaskOf(first)));
    const __m256i fVal = _mm256_set1_epi8(static_cast<char>(first));
    const char* const p = hay.data();
    const std::size_t lastStart = n - m;

    if (m == 1) {
        for (std::size_t i = 0; i <= lastStart; i += 32) {
            const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
            const __m256i hit = _mm256_cmpeq_epi8(_mm256_or_si256(a, fMask), fVal);
            const auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(hit));
            if (mask) {
                const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
                return pos <= lastStart ? pos : npos;
            }
        }
        return npos;
    }

    const auto last = static_cast<unsigned char>(needle[m - 1]);
    const __m256i lMask = _mm256_set1_epi8(static_cast<char>(foldMaskOf(last)));
    const __m256i lVal = _mm256_set1_epi8(static_cast<char>(last));
    for (std::size_t i = 0; i <= lastStart; i += 32) {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i + m - 1));
        const __m256i hit = _mm256_and_si256(
            _mm256_cmpeq_epi8(_mm256_or_si256(a, fMask), fVal),
            _mm256_cmpeq_epi8(_mm256_or_si256(b, lMask), lVal));
        auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(hit));
        while (mask) {
            const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
            if (pos > lastStart)
                return npos;
            if (verifyInner(p, pos, needle))
                return pos;
            mask &= mask - 1;
        }
    }
    return npos;
}

std::size_t findFoldedPaddedSse2(std::string_view hay, std::string_view needle) noexcept
{
    const std::size_t n = hay.size();
    const std::size_t m = needle.size();
    const auto first = static_cast<unsigned char>(needle[0]);
    const __m128i fMask = _mm_set1_epi8(static_cast<char>(foldMaskOf(first)));
    const __m128i fVal = _mm_set1_epi8(static_cast<char>(first));
    const char* const p = hay.data();
    const std::size_t lastStart = n - m;

    if (m == 1) {
        for (std::size_t i = 0; i <= lastStart; i += 16) {
            const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
            const __m128i hit = _mm_cmpeq_epi8(_mm_or_si128(a, fMask), fVal);
            const auto mask = static_cast<unsigned>(_mm_movemask_epi8(hit));
            if (mask) {
                const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
                return pos <= lastStart ? pos : npos;
            }
        }
        return npos;
    }

    const auto last = static_cast<unsigned char>(needle[m - 1]);
    const __m128i lMask = _mm_set1_epi8(static_cast<char>(foldMaskOf(last)));
    const __m128i lVal = _mm_set1_epi8(static_cast<char>(last));
    for (std::size_t i = 0; i <= lastStart; i += 16) {
        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + m - 1));
        const __m128i hit = _mm_and_si128(
            _mm_cmpeq_epi8(_mm_or_si128(a, fMask), fVal),
            _mm_cmpeq_epi8(_mm_or_si128(b, lMask), lVal));
        auto mask = static_cast<unsigned>(_mm_movemask_epi8(hit));
        while (mask) {
            const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
            if (pos > lastStart)
                return npos;
            if (verifyInner(p, pos, needle))
                return pos;
            mask &= mask - 1;
        }
    }
    return npos;
}

__declspec(noinline) std::size_t findFoldedSimdAvx2(std::string_view hay, std::string_view needle) noexcept
{
    const std::size_t n = hay.size();
    const std::size_t m = needle.size();
    const char* const p = hay.data();
    const auto first = static_cast<unsigned char>(needle[0]);
    const __m256i fMask = _mm256_set1_epi8(static_cast<char>(foldMaskOf(first)));
    const __m256i fVal = _mm256_set1_epi8(static_cast<char>(first));

    std::size_t i = 0;
    if (m == 1) {
        for (; i + 32 <= n; i += 32) {
            const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
            const auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_or_si256(a, fMask), fVal)));
            if (mask)
                return i + static_cast<std::size_t>(std::countr_zero(mask));
        }
        return findFolded(hay, needle, i);
    }

    const auto last = static_cast<unsigned char>(needle[m - 1]);
    const __m256i lMask = _mm256_set1_epi8(static_cast<char>(foldMaskOf(last)));
    const __m256i lVal = _mm256_set1_epi8(static_cast<char>(last));
    const std::size_t safeEnd = n >= m - 1 + 32 ? n - (m - 1) - 32 + 1 : 0;
    for (; i < safeEnd; i += 32) {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i + m - 1));
        const __m256i hit = _mm256_and_si256(
            _mm256_cmpeq_epi8(_mm256_or_si256(a, fMask), fVal),
            _mm256_cmpeq_epi8(_mm256_or_si256(b, lMask), lVal));
        auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(hit));
        while (mask) {
            const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
            if (verifyInner(p, pos, needle))
                return pos;
            mask &= mask - 1;
        }
    }
    return findFolded(hay, needle, i);
}

std::size_t findFoldedSimdSse2(std::string_view hay, std::string_view needle) noexcept
{
    const std::size_t n = hay.size();
    const std::size_t m = needle.size();
    const char* const p = hay.data();
    const auto first = static_cast<unsigned char>(needle[0]);
    const __m128i fMask = _mm_set1_epi8(static_cast<char>(foldMaskOf(first)));
    const __m128i fVal = _mm_set1_epi8(static_cast<char>(first));

    std::size_t i = 0;
    if (m == 1) {
        for (; i + 16 <= n; i += 16) {
            const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
            const auto mask = static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(a, fMask), fVal)));
            if (mask)
                return i + static_cast<std::size_t>(std::countr_zero(mask));
        }
        return findFolded(hay, needle, i);
    }

    const auto last = static_cast<unsigned char>(needle[m - 1]);
    const __m128i lMask = _mm_set1_epi8(static_cast<char>(foldMaskOf(last)));
    const __m128i lVal = _mm_set1_epi8(static_cast<char>(last));
    const std::size_t safeEnd = n >= m - 1 + 16 ? n - (m - 1) - 16 + 1 : 0;
    for (; i < safeEnd; i += 16) {
        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + m - 1));
        const __m128i hit = _mm_and_si128(
            _mm_cmpeq_epi8(_mm_or_si128(a, fMask), fVal),
            _mm_cmpeq_epi8(_mm_or_si128(b, lMask), lVal));
        auto mask = static_cast<unsigned>(_mm_movemask_epi8(hit));
        while (mask) {
            const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
            if (verifyInner(p, pos, needle))
                return pos;
            mask &= mask - 1;
        }
    }
    return findFolded(hay, needle, i);
}

__declspec(noinline) void scanFoldedPaddedChunkAvx2(
    const char* p, std::size_t size, std::string_view needle, bool (*onHit)(std::uint32_t, void*), void* ctx) noexcept
{
    const std::size_t m = needle.size();
    const std::size_t lastStart = size - m;
    const auto first = static_cast<unsigned char>(needle[0]);
    const __m256i fMask = _mm256_set1_epi8(static_cast<char>(foldMaskOf(first)));
    const __m256i fVal = _mm256_set1_epi8(static_cast<char>(first));

    if (m == 1) {
        for (std::size_t i = 0; i <= lastStart; i += 32) {
            const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
            auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_or_si256(a, fMask), fVal)));
            while (mask) {
                const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
                if (pos > lastStart)
                    return;
                if (!onHit(static_cast<std::uint32_t>(pos), ctx))
                    return;
                mask &= mask - 1;
            }
        }
        return;
    }

    const auto last = static_cast<unsigned char>(needle[m - 1]);
    const __m256i lMask = _mm256_set1_epi8(static_cast<char>(foldMaskOf(last)));
    const __m256i lVal = _mm256_set1_epi8(static_cast<char>(last));
    for (std::size_t i = 0; i <= lastStart; i += 32) {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i + m - 1));
        const __m256i hit = _mm256_and_si256(
            _mm256_cmpeq_epi8(_mm256_or_si256(a, fMask), fVal),
            _mm256_cmpeq_epi8(_mm256_or_si256(b, lMask), lVal));
        auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(hit));
        while (mask) {
            const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
            if (pos > lastStart)
                return;
            if (verifyInner(p, pos, needle) && !onHit(static_cast<std::uint32_t>(pos), ctx))
                return;
            mask &= mask - 1;
        }
    }
}

void scanFoldedPaddedChunkSse2(
    const char* p, std::size_t size, std::string_view needle, bool (*onHit)(std::uint32_t, void*), void* ctx) noexcept
{
    const std::size_t m = needle.size();
    const std::size_t lastStart = size - m;
    const auto first = static_cast<unsigned char>(needle[0]);
    const __m128i fMask = _mm_set1_epi8(static_cast<char>(foldMaskOf(first)));
    const __m128i fVal = _mm_set1_epi8(static_cast<char>(first));

    if (m == 1) {
        for (std::size_t i = 0; i <= lastStart; i += 16) {
            const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
            auto mask = static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(a, fMask), fVal)));
            while (mask) {
                const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
                if (pos > lastStart)
                    return;
                if (!onHit(static_cast<std::uint32_t>(pos), ctx))
                    return;
                mask &= mask - 1;
            }
        }
        return;
    }

    const auto last = static_cast<unsigned char>(needle[m - 1]);
    const __m128i lMask = _mm_set1_epi8(static_cast<char>(foldMaskOf(last)));
    const __m128i lVal = _mm_set1_epi8(static_cast<char>(last));
    for (std::size_t i = 0; i <= lastStart; i += 16) {
        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + m - 1));
        const __m128i hit = _mm_and_si128(
            _mm_cmpeq_epi8(_mm_or_si128(a, fMask), fVal),
            _mm_cmpeq_epi8(_mm_or_si128(b, lMask), lVal));
        auto mask = static_cast<unsigned>(_mm_movemask_epi8(hit));
        while (mask) {
            const std::size_t pos = i + static_cast<std::size_t>(std::countr_zero(mask));
            if (pos > lastStart)
                return;
            if (verifyInner(p, pos, needle) && !onHit(static_cast<std::uint32_t>(pos), ctx))
                return;
            mask &= mask - 1;
        }
    }
}

__declspec(noinline) std::size_t findFirstNonAsciiAvx2(const char* p, std::size_t size) noexcept
{
    std::size_t i = 0;
    for (; i + 32 <= size; i += 32) {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i));
        const auto mask = static_cast<std::uint32_t>(_mm256_movemask_epi8(v));
        if (mask)
            return i + static_cast<std::size_t>(std::countr_zero(mask));
    }
    for (; i < size; ++i) {
        if (static_cast<unsigned char>(p[i]) >= 0x80)
            return i;
    }
    return size;
}

} // namespace

bool hasAvx2() noexcept
{
    static const bool yes = detectAvx2();
    return yes;
}

std::string foldAscii(std::string_view s)
{
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(fold(c));
    return out;
}

bool equalsFolded(std::string_view s, std::string_view folded) noexcept
{
    if (s.size() != folded.size())
        return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (fold(s[i]) != static_cast<unsigned char>(folded[i]))
            return false;
    }
    return true;
}

bool equalsIgnoreAsciiCase(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (fold(a[i]) != fold(b[i]))
            return false;
    }
    return true;
}

std::size_t findFolded(std::string_view hay, std::string_view needle, std::size_t from) noexcept
{
    const std::size_t m = needle.size();
    if (m == 0)
        return from <= hay.size() ? from : npos;
    if (hay.size() < m)
        return npos;
    const auto first = static_cast<unsigned char>(needle[0]);
    const std::size_t last = hay.size() - m;
    for (std::size_t i = from; i <= last; ++i) {
        if (fold(hay[i]) != first)
            continue;
        std::size_t j = 1;
        while (j < m && fold(hay[i + j]) == static_cast<unsigned char>(needle[j]))
            ++j;
        if (j == m)
            return i;
    }
    return npos;
}

std::size_t findFoldedPadded(std::string_view hay, std::string_view needle) noexcept
{
    if (needle.empty())
        return 0;
    if (hay.size() < needle.size())
        return npos;
    if (hasAvx2())
        return findFoldedPaddedAvx2(hay, needle);
    return findFoldedPaddedSse2(hay, needle);
}

std::size_t findFoldedSimd(std::string_view hay, std::string_view needle) noexcept
{
    if (needle.empty())
        return 0;
    if (hay.size() < needle.size())
        return npos;
    if (hasAvx2())
        return findFoldedSimdAvx2(hay, needle);
    return findFoldedSimdSse2(hay, needle);
}

void scanFoldedPaddedChunk(
    const char* data, std::size_t size, std::string_view folded, bool (*onHit)(std::uint32_t pos, void* ctx), void* ctx) noexcept
{
    if (folded.empty() || size < folded.size())
        return;
    if (hasAvx2())
        scanFoldedPaddedChunkAvx2(data, size, folded, onHit, ctx);
    else
        scanFoldedPaddedChunkSse2(data, size, folded, onHit, ctx);
}

std::size_t findFirstNonAscii(const char* data, std::size_t size) noexcept
{
    if (hasAvx2())
        return findFirstNonAsciiAvx2(data, size);
    std::size_t i = 0;
    for (; i + 16 <= size; i += 16) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i));
        const auto mask = static_cast<unsigned>(_mm_movemask_epi8(v));
        if (mask)
            return i + static_cast<std::size_t>(std::countr_zero(mask));
    }
    for (; i < size; ++i) {
        if (static_cast<unsigned char>(data[i]) >= 0x80)
            return i;
    }
    return size;
}

namespace {

bool isUpper(unsigned char c) noexcept
{
    return c >= 'A' && c <= 'Z';
}
bool isLower(unsigned char c) noexcept
{
    return c >= 'a' && c <= 'z';
}
bool isDigit(unsigned char c) noexcept
{
    return c >= '0' && c <= '9';
}
bool isAlnum(unsigned char c) noexcept
{
    return isUpper(c) || isLower(c) || isDigit(c);
}

bool isSeparator(unsigned char c) noexcept
{
    switch (c) {
    case ' ':
    case '_':
    case '-':
    case '.':
    case '(':
    case ')':
    case '[':
    case ']':
    case '{':
    case '}':
    case '+':
    case ',':
    case '&':
    case '@':
    case '#':
    case '~':
    case '\'':
    case '!':
    case '=':
    case ';':
        return true;
    default:
        return false;
    }
}

std::size_t codePointLength(std::string_view s, std::size_t i) noexcept
{
    const auto c = static_cast<unsigned char>(s[i]);
    std::size_t len = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    return std::min(len, s.size() - i);
}

} // namespace

bool isWordStart(std::string_view s, std::size_t pos) noexcept
{
    if (pos == 0)
        return true;
    if (pos >= s.size())
        return false;
    const auto prev = static_cast<unsigned char>(s[pos - 1]);
    const auto cur = static_cast<unsigned char>(s[pos]);
    if (isSeparator(prev))
        return true;
    if (isLower(prev) && isUpper(cur))
        return true;
    if (isAlnum(prev) && isAlnum(cur) && isDigit(prev) != isDigit(cur))
        return true;
    if (prev >= 0x80 && cur < 0x80 && isAlnum(cur))
        return true;
    if (prev < 0x80 && cur >= 0xC0) // ASCII -> start of a multi-byte character
        return true;
    return false;
}

bool wordInitialsMatch(std::string_view name, std::string_view foldedInitials) noexcept
{
    if (foldedInitials.size() < 2 || foldedInitials.size() > 12
        || !std::ranges::all_of(foldedInitials, [](unsigned char c) { return c < 0x80 && isAlnum(c); }))
        return false;
    std::size_t matched = 0;
    bool first = true;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c >= 0x80 || !isAlnum(c) || !isWordStart(name, i))
            continue;
        if (first && fold(c) != static_cast<unsigned char>(foldedInitials.front()))
            return false;
        first = false;
        if (fold(c) == static_cast<unsigned char>(foldedInitials[matched]) && ++matched == foldedInitials.size())
            return true;
    }
    return false;
}

bool globMatch(std::string_view s, std::string_view p) noexcept
{
    std::size_t si = 0;
    std::size_t pi = 0;
    std::size_t starP = npos;
    std::size_t starS = 0;
    while (si < s.size()) {
        if (pi < p.size() && p[pi] == '*') {
            starP = pi++;
            starS = si;
            continue;
        }
        if (pi < p.size() && p[pi] == '?') {
            si += codePointLength(s, si);
            ++pi;
            continue;
        }
        if (pi < p.size() && fold(s[si]) == static_cast<unsigned char>(p[pi])) {
            ++si;
            ++pi;
            continue;
        }
        if (starP != npos) {
            pi = starP + 1;
            starS += codePointLength(s, starS);
            si = starS;
            continue;
        }
        return false;
    }
    while (pi < p.size() && p[pi] == '*')
        ++pi;
    return pi == p.size();
}

} // namespace ws::text
