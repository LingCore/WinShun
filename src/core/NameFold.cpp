#include "NameFold.h"

#include "TextUtil.h"
#include "Wtf8.h"

#include <algorithm>
#include <array>
#include <vector>

namespace ws::namefold {
namespace {

// Limit canonical decomposition to Latin letters. A compatibility
// decomposition of the whole string would also turn e.g. x² into x2.
QString latin(QChar c)
{
    switch (c.toLower().unicode()) {
    case u'ß': return QStringLiteral("ss");
    case u'æ': return QStringLiteral("ae");
    case u'œ': return QStringLiteral("oe");
    case u'ł': return QStringLiteral("l");
    case u'ø': return QStringLiteral("o");
    case u'đ': return QStringLiteral("d");
    case u'ı': return QStringLiteral("i");
    default: return QString(c.toLower());
    }
}

QStringView spelling(QChar c)
{
    if (c >= u'\ufb00' && c <= u'\ufb06') {
        static constexpr QStringView ligatures[] = {u"ff", u"fi", u"fl", u"ffi", u"ffl", u"st", u"st"};
        return ligatures[c.unicode() - 0xfb00];
    }
    if (c < u'À' || (c >= u'\u0250' && c < u'\u1e00') || c > u'\u1eff')
        return {};
    // Latin-1, Extended A/B and Extended Additional. Compute each spelling
    // once, including recursive decompositions such as Ấ and Ǽ.
    static const auto table = [] {
        std::array<QString, 0x250 + 0x100> values;
        for (std::size_t i = 0; i < values.size(); ++i) {
            const QChar ch(static_cast<char16_t>(i < 0x250 ? i : i - 0x250 + 0x1e00));
            if (ch.script() == QChar::Script_Latin)
                values[i] = latin(QString(ch).normalized(QString::NormalizationForm_D).front());
        }
        return values;
    }();
    return table[c.unicode() < 0x250 ? c.unicode() : c.unicode() - 0x1e00 + 0x250];
}

QString fold(QStringView text, std::vector<qsizetype>* offsets = nullptr)
{
    QString out;
    out.reserve(text.size());
    bool afterLatin = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        QChar c = text[i];
        if (afterLatin && c >= u'\u0300' && c <= u'\u036f' && c.combiningClass() != 0)
            continue;
        if ((c >= u'Ａ' && c <= u'Ｚ') || (c >= u'ａ' && c <= u'ｚ') || (c >= u'０' && c <= u'９'))
            c = QChar(static_cast<char16_t>(c.unicode() - 0xfee0));
        if (c >= u'A' && c <= u'Z')
            c = c.toLower();
        const QStringView mapped = spelling(c);
        afterLatin = !mapped.isEmpty() || (c >= u'a' && c <= u'z');
        if (mapped.isEmpty())
            out.append(c);
        else
            out.append(mapped);
        if (offsets)
            offsets->resize(static_cast<std::size_t>(out.size()), i);
    }
    if (offsets)
        offsets->push_back(text.size());
    return out;
}

bool mayChange(std::string_view name) noexcept
{
    // Keep ordinary ASCII and CJK names out of the sparse search table.
    for (std::size_t i = text::findFirstNonAscii(name.data(), name.size()); i + 1 < name.size(); ++i) {
        const auto a = static_cast<unsigned char>(name[i]);
        const auto b = static_cast<unsigned char>(name[i + 1]);
        if ((a >= 0xc3 && a <= 0xc9) || a == 0xcc || a == 0xcd || (a == 0xe1 && b >= 0xb8 && b <= 0xbb))
            return true;
        // Presentation ligatures and full-width alphanumerics. The exact
        // check below keeps full-width punctuation out of the table.
        if (a == 0xef && (b == 0xac || b == 0xbc || b == 0xbd))
            return true;
    }
    return false;
}

} // namespace

std::string alternate(std::string_view input)
{
    if (!mayChange(input))
        return {};
    auto folded = wtf8::fromUtf16(wtf8::view(fold(wtf8::toQString(input))));
    if (text::equalsFolded(input, folded))
        return {};
    return folded;
}

std::string queryKey(std::string_view literal)
{
    if (mayChange(literal))
        return wtf8::fromUtf16(wtf8::view(fold(wtf8::toQString(literal))));
    if (std::ranges::any_of(literal, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }))
        return std::string(literal);
    return {};
}

int score(std::string_view name, std::string_view literal, std::string_view folded)
{
    if (folded.empty())
        return -1;
    // Below even an interior literal hit (4), above no hit. No allocation
    // when only the query has a variant spelling.
    const auto rank = [&](std::string_view candidate) {
        const auto pos = text::findFolded(candidate, folded);
        return pos == text::npos ? -1 : pos != 0 ? 1 : candidate.size() == folded.size() ? 3 : 2;
    };
    if (const auto other = alternate(name); !other.empty())
        return rank(other);
    return literal == folded ? -1 : rank(name);
}

std::optional<std::pair<qsizetype, qsizetype>> span(QStringView name, QStringView term)
{
    const auto variant = [](QChar c) {
        return (c >= u'À' && c <= u'\u036f') || (c >= u'\u1e00' && c <= u'\u1eff')
            || (c >= u'\ufb00' && c <= u'\ufb06') || (c >= u'０' && c <= u'ｚ');
    };
    if (term.isEmpty() || (std::ranges::none_of(name, variant) && std::ranges::none_of(term, variant)))
        return std::nullopt;
    std::vector<qsizetype> offsets;
    const QString folded = fold(name, &offsets);
    const QString needle = fold(term);
    const auto start = folded.indexOf(needle);
    if (start < 0)
        return std::nullopt;
    const auto first = offsets[start];
    auto end = start + needle.size();
    while (end < folded.size() && offsets[end] == offsets[end - 1])
        ++end; // a single ß can supply two positions
    return std::pair {first, offsets[end] - first};
}

} // namespace ws::namefold
