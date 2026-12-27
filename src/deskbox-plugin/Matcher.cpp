#include "Matcher.h"

#include "Pinyin.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <optional>
#include <unordered_map>

namespace deskbox {
namespace {

inline wchar_t fastLowerChar(wchar_t c) noexcept
{
    if (c >= L'A' && c <= L'Z')
        return static_cast<wchar_t>(c - L'A' + L'a');
    return c < 128 ? c : static_cast<wchar_t>(::towlower(c));
}

std::wstring lowerWide(std::wstring s)
{
    if (!s.empty())
        ::CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

bool toAsciiFolded(const std::wstring& w, std::string& out)
{
    out.clear();
    out.reserve(w.size());
    for (wchar_t ch : w) {
        if (ch >= L'A' && ch <= L'Z')
            out.push_back(static_cast<char>(ch - L'A' + L'a'));
        else if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'\'')
            out.push_back(static_cast<char>(ch));
        else
            return false;
    }
    return !out.empty();
}

std::u16string_view asU16(const std::wstring& w) noexcept
{
    return std::u16string_view(reinterpret_cast<const char16_t*>(w.data()), w.size());
}

std::vector<std::wstring> splitTerms(const std::wstring& query)
{
    std::vector<std::wstring> terms;
    std::size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && std::iswspace(query[i]))
            ++i;
        const std::size_t start = i;
        while (i < query.size() && !std::iswspace(query[i]))
            ++i;
        if (i > start)
            terms.push_back(query.substr(start, i - start));
    }
    return terms;
}

struct PreparedTerm {
    std::wstring lowered;
    std::optional<ws::pinyin::Matcher> pinyin;
    char singleInitial = 0;

    static PreparedTerm build(const std::wstring& raw)
    {
        PreparedTerm t;
        t.lowered = lowerWide(raw);
        std::string ascii;
        if (toAsciiFolded(t.lowered, ascii)) {
            if (ws::pinyin::isPinyinTerm(ascii)) {
                ws::pinyin::Matcher m(ascii, false);
                if (m.valid())
                    t.pinyin.emplace(std::move(m));
            } else if (ascii.size() == 1 && ascii[0] >= 'a' && ascii[0] <= 'z') {
                t.singleInitial = ascii[0];
            }
        }
        return t;
    }

    bool matches(const std::wstring& originalText, const std::wstring& loweredText) const
    {
        if (loweredText.find(lowered) != std::wstring::npos)
            return true;
        const std::u16string_view u16 = asU16(originalText);
        if (pinyin && pinyin->findUtf16(u16).has_value())
            return true;
        if (singleInitial != 0 && ws::pinyin::findInitialUtf16(u16, singleInitial).has_value())
            return true;
        return false;
    }
};

std::vector<PreparedTerm> prepareQuery(const std::wstring& query)
{
    std::vector<PreparedTerm> out;
    const auto raw = splitTerms(query);
    out.reserve(raw.size());
    for (const std::wstring& r : raw)
        out.push_back(PreparedTerm::build(r));
    return out;
}

bool matchesPrepared(const std::wstring& text, const std::vector<PreparedTerm>& terms)
{
    if (terms.empty())
        return true;
    const std::wstring lowered = lowerWide(text);
    for (const PreparedTerm& t : terms) {
        if (!t.matches(text, lowered))
            return false;
    }
    return true;
}

} // namespace

std::wstring FileEntry::displayName(bool showExtensions) const
{
    if (isFolder || showExtensions || ext.empty())
        return name;
    // Strip ".ext" while preserving dotfiles like ".gitignore".
    const std::size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0)
        return name;
    return name.substr(0, dot);
}

std::wstring formatFileSize(std::uint64_t bytes)
{
    wchar_t buf[32];
    if (bytes < 1024) {
        swprintf_s(buf, L"%llu B", static_cast<unsigned long long>(bytes));
        return buf;
    }
    constexpr const wchar_t* kUnits[] = {L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes) / 1024.0;
    int unit = 0;
    while (value >= 1024.0 && unit < 3) {
        value /= 1024.0;
        ++unit;
    }
    if (value >= 100.0)
        swprintf_s(buf, L"%.0f %s", value, kUnits[unit]);
    else
        swprintf_s(buf, L"%.1f %s", value, kUnits[unit]);
    return buf;
}

std::wstring formatModifiedTime(std::int64_t unixSec, std::int64_t nowSec, bool chinese)
{
    if (unixSec <= 0)
        return {};
    const std::time_t t = static_cast<std::time_t>(unixSec);
    const std::time_t n = static_cast<std::time_t>(nowSec > 0 ? nowSec : std::time(nullptr));
    std::tm tmFile {};
    std::tm tmNow {};
    ::localtime_s(&tmFile, &t);
    ::localtime_s(&tmNow, &n);
    wchar_t buf[32];
    if (tmFile.tm_year == tmNow.tm_year && tmFile.tm_yday == tmNow.tm_yday) {
        swprintf_s(buf, L"%02d:%02d", tmFile.tm_hour, tmFile.tm_min);
        return buf;
    }
    if (tmFile.tm_year == tmNow.tm_year && tmNow.tm_yday - tmFile.tm_yday == 1) {
        return chinese ? L"\u6628\u5929" : L"Yesterday";
    }
    if (tmFile.tm_year == tmNow.tm_year) {
        swprintf_s(buf, L"%02d-%02d", tmFile.tm_mon + 1, tmFile.tm_mday);
        return buf;
    }
    swprintf_s(buf, L"%04d-%02d-%02d", tmFile.tm_year + 1900, tmFile.tm_mon + 1, tmFile.tm_mday);
    return buf;
}

int compareNatural(const std::wstring& a, const std::wstring& b)
{
    std::size_t ia = 0;
    std::size_t ib = 0;
    while (ia < a.size() && ib < b.size()) {
        const wchar_t ca = a[ia];
        const wchar_t cb = b[ib];
        const bool da = ca >= L'0' && ca <= L'9';
        const bool db = cb >= L'0' && cb <= L'9';
        if (da && db) {
            std::size_t za = ia;
            while (za < a.size() && a[za] == L'0') ++za;
            std::size_t zb = ib;
            while (zb < b.size() && b[zb] == L'0') ++zb;
            std::size_t ea = za;
            while (ea < a.size() && a[ea] >= L'0' && a[ea] <= L'9') ++ea;
            std::size_t eb = zb;
            while (eb < b.size() && b[eb] >= L'0' && b[eb] <= L'9') ++eb;
            const std::size_t lenA = ea - za;
            const std::size_t lenB = eb - zb;
            if (lenA != lenB)
                return lenA < lenB ? -1 : 1;
            for (std::size_t k = 0; k < lenA; ++k) {
                if (a[za + k] != b[zb + k])
                    return a[za + k] < b[zb + k] ? -1 : 1;
            }
            const std::size_t fullA = ea - ia;
            const std::size_t fullB = eb - ib;
            if (fullA != fullB)
                return fullA < fullB ? -1 : 1;
            ia = ea;
            ib = eb;
            continue;
        }
        const wchar_t la = fastLowerChar(ca);
        const wchar_t lb = fastLowerChar(cb);
        if (la != lb)
            return la < lb ? -1 : 1;
        ++ia;
        ++ib;
    }
    if (ia == a.size() && ib == b.size())
        return 0;
    return ia == a.size() ? -1 : 1;
}

int FileSelection::focusedIndex(const std::vector<FileEntry>& items) const
{
    const auto it = std::ranges::find(items, focus, &FileEntry::fullPath);
    return it == items.end() ? -1 : static_cast<int>(it - items.begin());
}

void FileSelection::select(const std::vector<FileEntry>& items, int index, bool ctrl, bool shift)
{
    if (!ctrl)
        paths.clear();
    if (index < 0 || index >= static_cast<int>(items.size())) {
        *this = {};
        return;
    }
    const auto& path = items[index].fullPath;
    const auto start = shift ? std::ranges::find(items, anchor, &FileEntry::fullPath) : items.end();
    if (start != items.end()) {
        const int first = static_cast<int>(start - items.begin());
        for (int i = std::min(first, index); i <= std::max(first, index); ++i)
            paths.insert(items[i].fullPath);
    } else {
        anchor = path;
        if (!ctrl || shift || !paths.erase(path))
            paths.insert(path);
    }
    focus = paths.contains(path) ? path : paths.empty() ? std::wstring() : *paths.begin();
}

void FileSelection::selectAll(const std::vector<FileEntry>& items)
{
    *this = {};
    for (const auto& item : items)
        paths.insert(item.fullPath);
    if (!items.empty())
        anchor = focus = items.front().fullPath;
}

FilePaths FileSelection::ordered(const std::vector<FileEntry>& items) const
{
    FilePaths result;
    for (const auto& item : items) {
        if (paths.contains(item.fullPath))
            result.push_back(item.fullPath);
    }
    return result;
}

void FileSelection::reconcile(const std::vector<FileEntry>& items)
{
    if (paths.empty())
        return;
    const auto remaining = ordered(items);
    if (remaining.size() != paths.size())
        paths = std::set<std::wstring>(remaining.begin(), remaining.end());
    if (!paths.contains(focus))
        focus = remaining.empty() ? std::wstring() : remaining.front();
    if (!paths.contains(anchor))
        anchor = focus;
}

void applyManualOrder(std::vector<FileEntry>& items, const FilePaths& order)
{
    if (order.empty())
        return;
    std::unordered_map<std::wstring_view, std::size_t> rank;
    rank.reserve(order.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        rank.emplace(order[i], i);
    // Preserve the normal sort order among newly arrived files.
    std::ranges::stable_sort(items, std::less<> {}, [&](const FileEntry& item) {
        const auto it = rank.find(item.fullPath);
        return it == rank.end() ? order.size() : it->second;
    });
}

FilePaths reorderedPaths(const std::vector<FileEntry>& items, const FilePaths& group, int slot)
{
    if (group.empty() || slot < 0 || slot > static_cast<int>(items.size()))
        return {};
    const std::set<std::wstring> moving(group.begin(), group.end());
    FilePaths result;
    result.reserve(items.size());
    for (int i = 0; i <= static_cast<int>(items.size()); ++i) {
        if (i == slot)
            result.insert(result.end(), group.begin(), group.end());
        if (i < static_cast<int>(items.size()) && !moving.contains(items[i].fullPath))
            result.push_back(items[i].fullPath);
    }
    if (result.size() != items.size() || std::ranges::equal(result, items, {}, {}, &FileEntry::fullPath))
        return {};
    return result;
}

bool matchesQuery(const std::wstring& text, const std::wstring& query)
{
    const auto terms = prepareQuery(query);
    return matchesPrepared(text, terms);
}

static bool matchesEntry(const FileEntry& e, const std::vector<PreparedTerm>& terms, const EntryScope& scope)
{
    if (scope.excluded && scope.excluded->contains(e.fullPath))
        return false;
    return matchesCategoryFilter(scope.category, e.isFolder, e.ext)
        && (matchesPrepared(e.name, terms) || (!e.subtitle.empty() && matchesPrepared(e.subtitle, terms)));
}

std::size_t countMatches(const std::vector<FileEntry>& entries, const std::wstring& query, const EntryScope& scope)
{
    const auto terms = prepareQuery(query);
    return static_cast<std::size_t>(std::ranges::count_if(entries, [&](const FileEntry& e) { return matchesEntry(e, terms, scope); }));
}

std::vector<FileEntry> filterAndSort(const std::vector<FileEntry>& entries, const std::wstring& filterQuery,
    SortBy sortBy, bool desc, const EntryScope& scope)
{
    const auto terms = prepareQuery(filterQuery);
    std::vector<FileEntry> out;
    out.reserve(entries.size());
    for (const FileEntry& e : entries) {
        if (matchesEntry(e, terms, scope))
            out.push_back(e);
    }
    std::ranges::stable_sort(out, [sortBy, desc](const FileEntry& a, const FileEntry& b) {
        if (a.isFolder != b.isFolder)
            return a.isFolder; // folders always grouped first
        int cmp = 0;
        switch (sortBy) {
        case SortBy::Name:
            cmp = compareNatural(a.name, b.name);
            break;
        case SortBy::Modified:
            cmp = a.modifiedSec < b.modifiedSec ? -1 : a.modifiedSec > b.modifiedSec ? 1 : compareNatural(a.name, b.name);
            break;
        case SortBy::Size:
            cmp = a.sizeBytes < b.sizeBytes ? -1 : a.sizeBytes > b.sizeBytes ? 1 : compareNatural(a.name, b.name);
            break;
        case SortBy::Type:
            cmp = a.ext < b.ext ? -1 : a.ext > b.ext ? 1 : compareNatural(a.name, b.name);
            break;
        }
        return desc ? (cmp > 0) : (cmp < 0);
    });
    return out;
}

} // namespace deskbox
