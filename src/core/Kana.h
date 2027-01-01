#pragma once

#include <QStringView>

#include <string_view>

// Name matching only. Use full-width katakana as the common spelling,
// keeping small kana, long vowels and voicing distinct.
namespace ws::kana {

constexpr bool isKana(char16_t c) noexcept
{
    return (c >= u'ぁ' && c <= u'ヾ') || (c >= u'ｦ' && c <= u'ﾟ');
}

constexpr char16_t katakana(char16_t c) noexcept
{
    if ((c >= u'ぁ' && c <= u'ゖ') || c == u'ゝ' || c == u'ゞ')
        return static_cast<char16_t>(c + (u'ァ' - u'ぁ'));
    if (c >= u'ｦ' && c <= u'ﾝ') {
        constexpr std::u16string_view wide = u"ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン";
        static_assert(wide.size() == u'ﾝ' - u'ｦ' + 1);
        return wide[c - u'ｦ'];
    }
    return c;
}

// Return zero for a mark that does not form a syllable with its base.
constexpr char16_t joined(char16_t base, char16_t mark) noexcept
{
    if (mark == u'\u3099' || mark == u'ﾞ') {
        constexpr std::u16string_view plain = u"ウカキクケコサシスセソタチツテトハヒフヘホワヰヱヲヽ";
        constexpr std::u16string_view voiced = u"ヴガギグゲゴザジズゼゾダヂヅデドバビブベボヷヸヹヺヾ";
        static_assert(plain.size() == voiced.size());
        if (const auto i = plain.find(katakana(base)); i != plain.npos)
            return voiced[i];
    } else if (mark == u'\u309a' || mark == u'ﾟ') {
        constexpr std::u16string_view plain = u"ハヒフヘホ";
        if (const auto i = plain.find(katakana(base)); i != plain.npos)
            return u"パピプペポ"[i];
    }
    return 0;
}

inline bool splits(QStringView text, qsizetype end) noexcept
{
    return end > 0 && end < text.size() && joined(text[end - 1].unicode(), text[end].unicode()) != 0;
}

// The relevant UTF-8 characters all occupy three bytes. Check the mark
// first so ordinary literal hits need no decoding or temporary strings.
inline char16_t at(std::string_view text, std::size_t pos) noexcept
{
    if (pos >= text.size() || text.size() - pos < 3)
        return 0;
    const auto a = static_cast<unsigned char>(text[pos]);
    const auto b = static_cast<unsigned char>(text[pos + 1]);
    if (!((a == 0xe3 && b >= 0x81 && b <= 0x83) || (a == 0xef && (b == 0xbd || b == 0xbe))))
        return 0;
    return static_cast<char16_t>(((a & 15) << 12) | ((b & 63) << 6) | (text[pos + 2] & 63));
}

inline bool canTakeMark(std::string_view key) noexcept
{
    if (key.size() < 3)
        return false;
    const auto last = at(key, key.size() - 3);
    return last && (joined(last, u'ﾞ') || joined(last, u'ﾟ'));
}

inline bool splits(std::string_view text, std::size_t end) noexcept
{
    if (end < 3 || end + 3 > text.size())
        return false;
    const auto mark = at(text, end);
    return mark && joined(at(text, end - 3), mark) != 0;
}

} // namespace ws::kana
