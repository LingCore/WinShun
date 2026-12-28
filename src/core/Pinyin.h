#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Finding Chinese names by pinyin: "bg", "baogao", "baog" and "bgao" all find
// 报告. Each Chinese character matches a non-empty prefix of one of its
// readings (initials, whole syllables, or a mix); every other character must
// match itself, ASCII case folded.
//
// Syllables written apart, as pinyin writes them ("xi'an", "zhong'xing'yi"),
// are each one whole character: 西安 and not 先, 中型仪 and not 中心供应
// (zhong xin g yi). What a name typed in Chinese reads as is matched so
// (homophoneQueries, GitHub #615).
namespace ws::pinyin {

namespace detail {
extern const std::size_t kSyllableCount;
extern const std::string_view kSyllables[];
extern const std::uint32_t kReadings[]; // see PinyinTable.cpp
extern const std::uint32_t kInitials[];
} // namespace detail

inline constexpr char32_t kFirstHan = 0x4E00;
inline constexpr char32_t kLastHan = 0x9FFF;

constexpr bool isHan(char32_t c) noexcept
{
    return c >= kFirstHan && c <= kLastHan;
}

// Up to three readings of a character, without tones ("lv" for 绿), most
// common first. Empty for anything but a Chinese character.
struct Readings {
    std::array<std::string_view, 3> items {};
    std::size_t count = 0;

    const std::string_view* begin() const noexcept { return items.data(); }
    const std::string_view* end() const noexcept { return items.data() + count; }
};
Readings readings(char32_t c) noexcept;

// Whether UTF-8 (WTF-8) text contains a Chinese character.
bool hasHan(std::string_view utf8) noexcept;

// Precomputed 27-bit letter/digit masks for fast pinyin pre-filtering:
// bits 0..25 are 'a'..'z', bit 26 marks any ASCII digit.
//   start: ASCII letters/digits present OR any Han character's reading initials
//   chars: ASCII letters/digits present OR every letter of any Han reading ('v' also sets 'u')
struct Masks {
    std::uint32_t start = 0;
    std::uint32_t chars = 0;
};
Masks masksUtf8(std::string_view utf8) noexcept;

// Whether a folded query term is worth trying as pinyin: two or more ASCII
// letters and digits, at least one of them a letter.
bool isPinyinTerm(std::string_view folded) noexcept;

// What stands between two syllables written apart ("xi'an").
inline constexpr char kSyllableMark = '\'';

struct Span {
    std::size_t start;
    std::size_t length;
};

// The first Chinese character whose most common reading starts with the
// folded letter ("y": 易 in 网易云音乐), in UTF-16 units. One letter is not a
// pinyin term (isPinyinTerm: it is in most Chinese names); this is for what
// the user has opened before, which the letter may bring back (GitHub #292).
std::optional<Span> findInitialUtf16(std::u16string_view text, char foldedLetter) noexcept;

// Matches one folded query term against text, reading Chinese characters as
// pinyin. Immutable: one per term, shared by search threads.
class Matcher {
public:
    // `commonOnly`: each character by its most common reading only. A term
    // with kSyllableMark between its syllables takes whole syllables alone;
    // one that begins or ends with the mark, or has two together, is none.
    explicit Matcher(std::string_view foldedTerm, bool commonOnly = false);

    bool valid() const noexcept { return m_length > 0; }
    bool hasSyllableMarks() const noexcept { return m_syllableEdges != 0; }
    std::uint32_t startBit() const noexcept { return m_startBit; }
    std::uint32_t charsMask() const noexcept { return m_charsMask; }
    bool mayMatch(Masks nameMasks) const noexcept
    {
        return (nameMasks.start & m_startBit) != 0 && (nameMasks.chars & m_charsMask) == m_charsMask;
    }

    // The leftmost match, in code points.
    std::optional<Span> find(std::span<const char32_t> text) const noexcept;
    // The same on UTF-8 (WTF-8) or UTF-16 text; spans in bytes or UTF-16 units.
    std::optional<Span> findUtf8(std::string_view text) const noexcept;
    std::optional<Span> findUtf16(std::u16string_view text) const noexcept;

private:
    template <typename Unit> std::optional<Span> findUnits(std::span<const Unit> text) const noexcept;
    bool canStart(char32_t c) const noexcept;
    std::uint64_t step(char32_t c, std::uint64_t states) const noexcept;

    std::size_t m_length = 0; // 0: not a pinyin term
    bool m_commonOnly = false;
    // Syllables written apart: the positions in the term (the marks taken
    // out) where one begins or ends, the first and the last among them. 0
    // when the term has no mark: a character may then take part of a reading.
    std::uint64_t m_syllableEdges = 0;
    char m_first = 0;
    std::uint32_t m_firstInitial = 0; // m_first as a bit, if a letter
    std::uint32_t m_startBit = 0; // bit 0..25 for a..z, bit 26 for digit
    std::uint32_t m_charsMask = 0; // union of all term letter/digit bits
    std::array<std::uint64_t, 128> m_at {}; // per ASCII character: positions in the term that hold it
};

} // namespace ws::pinyin
