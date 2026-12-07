#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <string_view>

// No Qt here: the plugins built without it read program names too.

namespace ws {

// A program's name for itself (its VERSIONINFO's FileDescription) that was
// built garbled: the .rc was UTF-8 and its compiler read it in the ANSI code
// page of the PC that built it, so "帮帮截图工具" is in the file as
// "甯府鎴浘宸ュ叿" and every reader gets that. Back to what was meant; none
// when the text is not such a garbling.
//
// Where the UTF-8 had an odd number of bytes before an ASCII character or
// the end, the garbling made "?" of the last byte and of what followed it:
// that one character cannot be had back and is left out ("服务器 2.0" comes
// back as "服务2.0"), the rest still reads.
//
// Only a text with a character of three or more UTF-8 bytes in it (Chinese,
// kana, hangul) counts: two-byte ones are what short real Chinese names
// look like when taken for UTF-8 ("忙" would become "æ").
inline std::optional<std::wstring> nameReadAsAnsi(std::wstring_view text, UINT codePage)
{
    bool ascii = true;
    for (const wchar_t c : text)
        ascii = ascii && c < 0x80;
    if (ascii || text.empty())
        return std::nullopt;
    const int length = static_cast<int>(text.size());
    BOOL lossy = FALSE;
    // UTF-8/7 code pages refuse the "default character used" flag: nothing to undo there.
    const int size = ::WideCharToMultiByte(codePage, WC_NO_BEST_FIT_CHARS, text.data(), length, nullptr, 0, nullptr, &lossy);
    if (size <= 0 || lossy)
        return std::nullopt;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (::WideCharToMultiByte(codePage, WC_NO_BEST_FIT_CHARS, text.data(), length, bytes.data(), size, nullptr, &lossy) != size
        || lossy)
        return std::nullopt;

    std::string utf8; // the bytes without the characters that lost one
    bool wide = false;
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        if (lead < 0x80) {
            utf8 += bytes[i++];
            continue;
        }
        const std::size_t whole = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC2 ? 2 : 0;
        if (whole == 0)
            return std::nullopt;
        std::size_t have = 1;
        while (have < whole && i + have < bytes.size() && (static_cast<unsigned char>(bytes[i + have]) & 0xC0) == 0x80)
            ++have;
        if (have == whole) {
            utf8.append(bytes, i, whole);
            wide = wide || whole >= 3;
            i += whole;
        } else if (have + 1 == whole && i + have < bytes.size() && bytes[i + have] == '?') {
            i += have + 1;
        } else {
            return std::nullopt;
        }
    }
    if (!wide)
        return std::nullopt;
    const int chars = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (chars <= 0)
        return std::nullopt;
    std::wstring original(static_cast<std::size_t>(chars), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), original.data(), chars)
        != chars)
        return std::nullopt;
    const auto space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000; };
    while (!original.empty() && space(original.back()))
        original.pop_back();
    while (!original.empty() && space(original.front()))
        original.erase(original.begin());
    if (original.empty() || original == text)
        return std::nullopt;
    return original;
}

// A program's name as its file has it, or the one it was meant to be when
// the file has it garbled. Tried in this PC's ANSI code page and in GBK: the
// garbling is of the PC that built the program, and those that reach us are
// built on Chinese ones.
//
// `codePage` is the machine's ANSI code page unless a test asks for one.
inline std::wstring ungarbledName(std::wstring_view name, UINT codePage = CP_ACP)
{
    constexpr UINT kGbk = 936;
    const UINT first = codePage == CP_ACP ? ::GetACP() : codePage;
    if (const std::optional<std::wstring> original = nameReadAsAnsi(name, first))
        return *original;
    if (first != kGbk) {
        if (const std::optional<std::wstring> original = nameReadAsAnsi(name, kGbk))
            return *original;
    }
    return std::wstring(name);
}

} // namespace ws
