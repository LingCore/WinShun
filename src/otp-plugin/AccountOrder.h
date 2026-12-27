#pragma once

#include "Otp.h"
#include "winshun.h"

#include <algorithm>

namespace otp {

inline std::string lowered(const std::string& text)
{
    std::wstring out = winshun::wide(text);
    if (!out.empty())
        ::CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return winshun::utf8(out);
}

struct NamedAccount {
    const Account* account;
    std::string issuer;
};

// Refreshes every second. Fold each issuer once per refresh, and never
// copy a whole account (including its key) to sort the rows.
inline std::vector<NamedAccount> accountOrder(const std::vector<Account>& accounts, std::string_view filter, bool recentFirst)
{
    std::vector<std::string_view> words;
    std::size_t at = 0;
    while ((at = filter.find_first_not_of(' ', at)) != std::string_view::npos) {
        const auto end = std::min(filter.size(), filter.find(' ', at));
        words.push_back(filter.substr(at, end - at));
        at = end;
    }
    std::vector<NamedAccount> rows;
    rows.reserve(accounts.size());
    for (const auto& account : accounts) {
        auto issuer = lowered(account.issuer);
        if (!words.empty()) {
            const auto names = issuer + ' ' + lowered(account.name);
            if (!std::ranges::all_of(words, [&](auto word) { return names.find(word) != std::string::npos; }))
                continue;
        }
        rows.push_back({&account, std::move(issuer)});
    }
    std::ranges::stable_sort(rows, [recentFirst](const NamedAccount& a, const NamedAccount& b) {
        if (recentFirst && a.account->used != b.account->used)
            return a.account->used > b.account->used;
        return a.issuer < b.issuer;
    });
    return rows;
}

} // namespace otp
