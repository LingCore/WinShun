#include "Import.h"

#include "winshun.h"

#include <algorithm>
#include <initializer_list>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>

using winshun::Json;

namespace otp {

namespace {

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return text;
}

bool isLink(std::string_view text)
{
    const std::string start = lower(std::string(text.substr(0, 20)));
    return start.starts_with("otpauth://") || start.starts_with("otpauth-migration://") || start.starts_with("steam://");
}

class Reader {
public:
    Import out;

    void add(Parsed parsed)
    {
        if (parsed.kind == Kind::Counter)
            ++out.counters;
        else if (parsed.kind == Kind::Broken)
            ++out.broken;
        else if (std::ranges::none_of(out.accounts, [&](const Account& a) { return a.secret == parsed.account.secret; }))
            out.accounts.push_back(std::move(parsed.account));
    }

    // `title`, `user`: what the entry it stands in is called, for a link that does not say.
    void link(std::string_view text, const std::string& title = {}, const std::string& user = {})
    {
        if (const std::optional<Migration> migration = parseMigration(text)) {
            out.part = migration->part;
            out.parts = migration->parts;
            for (const Parsed& one : migration->accounts)
                add(one);
            return;
        }
        Parsed parsed = parseUri(text);
        named(parsed.account, title, user);
        add(std::move(parsed));
    }

    // A key by itself in a field meant for one.
    void key(const std::string& text, const std::string& title, const std::string& user)
    {
        const std::optional<std::string> secret = base32Decode(text);
        Parsed parsed;
        if (secret) {
            parsed.kind = Kind::Account;
            parsed.account.secret = *secret;
        }
        named(parsed.account, title, user);
        add(std::move(parsed));
    }

    void json(const Json& value, std::string title = {}, std::string user = {})
    {
        if (value.isArray()) {
            for (const Json& one : value.toArray())
                json(one, title, user);
            return;
        }
        if (value.isString() && isLink(value.toString())) {
            link(value.toString(), title, user);
            return;
        }
        if (!value.isObject())
            return;
        title = first(value, {"name", "title"}, title);
        user = first(value, {"username"}, user);
        if (entry(value))
            return;
        if (const std::string totp = value["totp"].toString(); !totp.empty() && !isLink(totp)) // Bitwarden: the key as it was typed
            key(totp, title, user);
        for (const auto& [name, member] : value.toObject())
            json(member, title, user);
    }

private:
    static void named(Account& account, const std::string& title, const std::string& user)
    {
        if (account.issuer.empty() || (account.issuer == "Steam" && !title.empty()))
            account.issuer = title;
        if (account.name.empty())
            account.name = user;
    }

    static std::string first(const Json& object, std::initializer_list<const char*> names, const std::string& fallback = {})
    {
        for (const char* name : names) {
            if (const std::string text = trimmed(object[name].toString()); !text.empty())
                return text;
        }
        return fallback;
    }

    // An object that is one account: its key beside its name (andOTP, Stratum,
    // 2FAS) or a level down (Aegis' "info").
    bool entry(const Json& o)
    {
        const Json& info = o["info"].isObject() ? o["info"] : o["otp"].isObject() ? o["otp"] : o;
        const Json& kept = o.has("secret") ? o["secret"] : o.has("Secret") ? o["Secret"] : info["secret"];
        std::string secret;
        if (kept.isString()) {
            secret = base32Decode(kept.toString()).value_or(std::string());
        } else if (kept.isArray()) { // FreeOTP+: bytes, those above 127 below zero
            for (const Json& byte : kept.toArray())
                secret += static_cast<char>(byte.toInt());
        } else {
            return false;
        }
        Parsed parsed;
        Account& a = parsed.account;
        a.secret = secret;
        a.issuer = first(o, {"issuer", "Issuer", "issuerExt"}, first(info, {"issuer"}));
        const std::string name = first(o, {"name"});
        a.name = first(info, {"account", "label"}, first(o, {"label", "Username"}));
        if (a.issuer.empty())
            a.issuer = name.empty() ? std::exchange(a.name, {}) : name;
        else if (a.name.empty() && name != a.issuer)
            a.name = name;

        const auto field = [&](std::initializer_list<const char*> names) -> const Json& {
            static const Json none;
            for (const Json* from : {&info, &o}) {
                for (const char* n : names) {
                    if (from->has(n))
                        return (*from)[n];
                }
            }
            return none;
        };
        const Json& algorithm = field({"algorithm", "algo", "Algorithm"});
        const std::string which = lower(algorithm.toString());
        const long long numbered = algorithm.toInt(-1); // Stratum
        a.algorithm = which.ends_with("sha256") || numbered == 1 ? Algorithm::Sha256 : which.ends_with("sha512") || numbered == 2 ? Algorithm::Sha512
                                                                                                                                  : Algorithm::Sha1;
        a.digits = static_cast<int>(std::clamp(field({"digits", "Digits"}).toInt(6), 5ll, 10ll));
        a.period = static_cast<int>(std::clamp(field({"period", "Period"}).toInt(30), 1ll, 86400ll));
        const Json& type = field({"type", "tokenType", "Type"});
        const std::string kind = lower(type.toString());
        a.steam = kind == "steam" || type.toInt() == 4;
        if (a.steam)
            a.digits = 5;
        const bool byTime = type.isNull() || kind == "totp" || type.toInt() == 2 || a.steam;
        parsed.kind = kind == "hotp" || type.toInt() == 1 ? Kind::Counter
            : byTime && !a.secret.empty() && which != "md5" ? Kind::Account
                                                            : Kind::Broken;
        add(std::move(parsed));
        return true;
    }
};

bool underPassword(const Json& root)
{
    return root["encrypted"].toBool() // Bitwarden
        || root["db"].isString() // Aegis
        || !root["servicesEncrypted"].toString().empty() // 2FAS
        || (root["salt"].isString() && root["content"].isString()); // Proton
}

// Rows of a CSV file; a quoted field may hold commas, quotes ("") and line ends.
std::vector<std::vector<std::string>> rowsOf(const std::string& text)
{
    std::vector<std::vector<std::string>> rows(1, std::vector<std::string>(1));
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        std::string& field = rows.back().back();
        if (quoted) {
            if (c != '"')
                field += c;
            else if (i + 1 < text.size() && text[i + 1] == '"')
                field += text[++i];
            else
                quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            rows.back().emplace_back();
        } else if (c == '\n') {
            rows.emplace_back(1);
        } else if (c != '\r') {
            field += c;
        }
    }
    return rows;
}

// Whether it is a table with a column for codes: read, then.
bool table(const std::string& text, Reader& reader)
{
    const auto rows = rowsOf(text);
    const auto column = [&](std::initializer_list<std::string_view> names) {
        const auto found = std::ranges::find_if(rows.front(), [&](const std::string& head) { return std::ranges::find(names, lower(trimmed(head))) != names.end(); });
        return found == rows.front().end() ? std::string::npos : static_cast<std::size_t>(found - rows.front().begin());
    };
    const std::size_t code = column({"login_totp", "totp", "otpauth", "one-time password", "otp"});
    if (code == std::string::npos)
        return false;
    const std::size_t title = column({"title", "name", "issuer"});
    const std::size_t user = column({"login_username", "username", "account"});
    for (const std::vector<std::string>& row : std::span(rows).subspan(1)) {
        const auto cell = [&row](std::size_t at) { return at < row.size() ? trimmed(row[at]) : std::string(); };
        const std::string value = cell(code);
        if (isLink(value))
            reader.link(value, cell(title), cell(user));
        else if (looksLikeSecret(value))
            reader.key(value, cell(title), cell(user));
        else if (!value.empty())
            ++reader.out.broken;
    }
    return true;
}

} // namespace

Import readAccounts(const std::string& given)
{
    std::string text = given;
    if (text.starts_with("\xFF\xFE"))
        text = winshun::utf8(std::wstring(reinterpret_cast<const wchar_t*>(text.data() + 2), (text.size() - 2) / sizeof(wchar_t)));
    else if (text.starts_with("\xEF\xBB\xBF"))
        text.erase(0, 3);
    Reader reader;
    if (const std::string start = trimmed(text.substr(0, 64)); start.starts_with('{') || start.starts_with('[')) {
        if (const std::optional<Json> root = Json::parse(text)) {
            reader.json(*root);
            reader.out.encrypted = reader.out.accounts.empty() && underPassword(*root);
            return reader.out;
        }
    }
    if (text.find(',') != std::string::npos && table(text, reader))
        return reader.out;
    // Links wherever they stand.
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.size(), text.find_first_of(" \t\r\n\"'<>", at));
        if (const std::string_view word = std::string_view(text).substr(at, end - at); isLink(word))
            reader.link(word);
        at = end + 1;
    }
    return reader.out;
}

std::optional<TypedKey> typedKey(const std::string& text)
{
    std::vector<std::string> words;
    std::istringstream in(text);
    for (std::string word; in >> word;)
        words.push_back(std::move(word));
    const auto joined = [](std::span<const std::string> some) {
        std::string out;
        for (const std::string& word : some)
            out += (out.empty() ? "" : " ") + word;
        return out;
    };
    // One key in groups: as long as each other (the last may be shorter), all
    // in capitals or all in small letters, unlike the name before them.
    const auto oneKey = [](std::span<const std::string> groups) {
        const auto has = [&](char from, char to) {
            return std::ranges::any_of(groups, [=](const std::string& g) { return std::ranges::any_of(g, [=](char c) { return c >= from && c <= to; }); });
        };
        return groups.size() == 1
            || (std::ranges::all_of(groups.first(groups.size() - 1), [&](const std::string& g) { return g.size() == groups.front().size(); })
                && groups.back().size() <= groups.front().size() && !(has('a', 'z') && has('A', 'Z')));
    };
    for (std::size_t from = 0; from < words.size(); ++from) {
        const std::span<const std::string> rest = std::span(words).subspan(from);
        if (const std::string key = joined(rest); oneKey(rest) && looksLikeSecret(key))
            return TypedKey {joined(std::span(words).first(from)), key};
    }
    return std::nullopt;
}

} // namespace otp
