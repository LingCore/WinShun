#include "Otp.h"

#include <windows.h>

#include <bcrypt.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <utility>

namespace otp {

namespace {

constexpr std::string_view kBase32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
constexpr std::string_view kSteamLetters = "23456789BCDFGHJKMNPQRTVWXY";
constexpr int kSteamDigits = 5;

std::vector<UCHAR> hmac(Algorithm algorithm, const std::string& key, const std::array<UCHAR, 8>& message)
{
    const wchar_t* name = algorithm == Algorithm::Sha1 ? BCRYPT_SHA1_ALGORITHM
        : algorithm == Algorithm::Sha256               ? BCRYPT_SHA256_ALGORITHM
                                                       : BCRYPT_SHA512_ALGORITHM;
    std::vector<UCHAR> out(algorithm == Algorithm::Sha1 ? 20 : algorithm == Algorithm::Sha256 ? 32 : 64);
    BCRYPT_ALG_HANDLE provider = nullptr;
    if (::BCryptOpenAlgorithmProvider(&provider, name, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
        return {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = ::BCryptCreateHash(provider, &hash, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(key.data())),
                  static_cast<ULONG>(key.size()), 0) >= 0;
    ok = ok && ::BCryptHashData(hash, const_cast<PUCHAR>(message.data()), static_cast<ULONG>(message.size()), 0) >= 0
        && ::BCryptFinishHash(hash, out.data(), static_cast<ULONG>(out.size()), 0) >= 0;
    if (hash)
        ::BCryptDestroyHash(hash);
    ::BCryptCloseAlgorithmProvider(provider, 0);
    return ok ? out : std::vector<UCHAR> {};
}

std::string lower(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

std::string percentEncode(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
            out += c;
        } else {
            char hex[4];
            std::snprintf(hex, sizeof hex, "%%%02X", static_cast<unsigned char>(c));
            out += hex;
        }
    }
    return out;
}

// "Issuer:name" as a link's label has it; an issuer given apart goes first.
void setNames(Account& account, std::string_view label, const std::string& issuer)
{
    const std::size_t colon = label.find(':');
    account.issuer = trimmed(issuer);
    if (colon != std::string_view::npos) {
        account.name = trimmed(label.substr(colon + 1));
        if (account.issuer.empty())
            account.issuer = trimmed(label.substr(0, colon));
    } else {
        account.name = trimmed(label);
    }
    if (account.issuer.empty()) // nothing but a name: that is what it is called
        account.issuer = std::exchange(account.name, {});
    else if (account.name == account.issuer) // the site's name twice, no account's
        account.name.clear();
}

std::optional<int> number(const std::string& text, int low, int high)
{
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc() && end == text.data() + text.size() && value >= low && value <= high ? std::optional(value) : std::nullopt;
}

// Protocol Buffers, as much of them as Google's export needs.
class Fields {
public:
    explicit Fields(std::string_view bytes) : m_left(bytes) {}
    int field = 0;
    std::uint64_t value = 0; // of a number
    std::string_view bytes; // of anything with a length

    bool next()
    {
        std::uint64_t tag = 0;
        if (m_left.empty() || !varint(tag))
            return false;
        field = static_cast<int>(tag >> 3);
        bytes = {};
        value = 0;
        switch (tag & 7) {
        case 0: return varint(value);
        case 2: {
            std::uint64_t size = 0;
            if (!varint(size) || size > m_left.size())
                return false;
            bytes = m_left.substr(0, static_cast<std::size_t>(size));
            m_left.remove_prefix(static_cast<std::size_t>(size));
            return true;
        }
        default: return false; // none in it
        }
    }

private:
    bool varint(std::uint64_t& out)
    {
        out = 0;
        for (int shift = 0; shift < 64 && !m_left.empty(); shift += 7) {
            const auto byte = static_cast<unsigned char>(m_left.front());
            m_left.remove_prefix(1);
            out |= std::uint64_t(byte & 0x7F) << shift;
            if (!(byte & 0x80))
                return true;
        }
        return false;
    }
    std::string_view m_left;
};

Parsed migrated(std::string_view message)
{
    Parsed out;
    std::string name;
    std::string issuer;
    std::uint64_t algorithm = 0;
    std::uint64_t digits = 0;
    std::uint64_t type = 0;
    for (Fields f(message); f.next();) {
        switch (f.field) {
        case 1: out.account.secret = f.bytes; break;
        case 2: name = f.bytes; break;
        case 3: issuer = f.bytes; break;
        case 4: algorithm = f.value; break;
        case 5: digits = f.value; break;
        case 6: type = f.value; break;
        default: break;
        }
    }
    setNames(out.account, name, issuer);
    out.account.algorithm = algorithm == 2 ? Algorithm::Sha256 : algorithm == 3 ? Algorithm::Sha512 : Algorithm::Sha1;
    out.account.digits = digits == 2 ? 8 : 6;
    if (type == 1)
        out.kind = Kind::Counter;
    else if (!out.account.secret.empty() && algorithm <= 3) // 4: MD5, which no site uses
        out.kind = Kind::Account;
    return out;
}

} // namespace

std::string trimmed(std::string_view text)
{
    const std::size_t from = text.find_first_not_of(" \t\r\n");
    if (from == std::string_view::npos)
        return {};
    return std::string(text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1));
}

std::string percentDecode(std::string_view text, bool plusIsSpace)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        int byte = 0;
        if (text[i] == '%' && i + 2 < text.size()
            && std::from_chars(text.data() + i + 1, text.data() + i + 3, byte, 16).ptr == text.data() + i + 3) {
            out += static_cast<char>(byte);
            i += 2;
        } else {
            out += plusIsSpace && text[i] == '+' ? ' ' : text[i];
        }
    }
    return out;
}

std::optional<std::string> base32Decode(std::string_view text)
{
    std::string out;
    unsigned bits = 0;
    int held = 0;
    for (const char c : text) {
        if (c == ' ' || c == '-' || c == '=' || c == '\t' || c == '\r' || c == '\n')
            continue;
        const std::size_t at = kBase32.find(c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c);
        if (at == std::string_view::npos)
            return std::nullopt;
        bits = (bits << 5) | static_cast<unsigned>(at);
        held += 5;
        if (held >= 8) {
            held -= 8;
            out += static_cast<char>((bits >> held) & 0xFF);
        }
    }
    return out.empty() ? std::nullopt : std::optional(out);
}

std::string base32Encode(std::string_view bytes)
{
    std::string out;
    unsigned bits = 0;
    int held = 0;
    for (const char c : bytes) {
        bits = (bits << 8) | static_cast<unsigned char>(c);
        held += 8;
        while (held >= 5) {
            held -= 5;
            out += kBase32[(bits >> held) & 31];
        }
    }
    if (held > 0)
        out += kBase32[(bits << (5 - held)) & 31];
    return out;
}

bool looksLikeSecret(std::string_view text)
{
    std::size_t letters = 0;
    bool digit = false;
    bool small = false;
    for (const char c : text) {
        if (c == ' ' || c == '-' || c == '=')
            continue;
        ++letters;
        digit |= c >= '2' && c <= '7';
        small |= c >= 'a' && c <= 'z';
    }
    return letters >= 16 && letters <= 128 && (digit || !small) && base32Decode(text).has_value();
}

std::string codeAt(const Account& account, std::int64_t unixSeconds)
{
    std::uint64_t step = static_cast<std::uint64_t>(unixSeconds / std::max(1, account.period));
    std::array<UCHAR, 8> message {};
    for (auto byte = message.rbegin(); byte != message.rend(); ++byte, step >>= 8)
        *byte = static_cast<UCHAR>(step & 0xFF);
    const std::vector<UCHAR> digest = hmac(account.algorithm, account.secret, message);
    if (digest.empty())
        return {};
    const std::size_t at = digest.back() & 0x0F;
    std::uint32_t value = (std::uint32_t(digest[at] & 0x7F) << 24) | (std::uint32_t(digest[at + 1]) << 16)
        | (std::uint32_t(digest[at + 2]) << 8) | digest[at + 3];
    std::string code;
    if (account.steam) {
        for (int i = 0; i < kSteamDigits; ++i, value /= static_cast<std::uint32_t>(kSteamLetters.size()))
            code += kSteamLetters[value % kSteamLetters.size()];
        return code;
    }
    code = std::to_string(value);
    const auto digits = static_cast<std::size_t>(account.digits);
    return code.size() >= digits ? code.substr(code.size() - digits) : std::string(digits - code.size(), '0') + code;
}

int secondsLeft(const Account& account, std::int64_t unixSeconds)
{
    const int period = std::max(1, account.period);
    return period - static_cast<int>(unixSeconds % period);
}

std::string spaced(const std::string& code)
{
    return code.size() < 6 ? code : code.substr(0, code.size() / 2) + ' ' + code.substr(code.size() / 2);
}

Parsed parseUri(std::string_view uri)
{
    Parsed out;
    const std::string start = lower(uri.substr(0, 16));
    if (start.starts_with("steam://")) {
        if (std::optional<std::string> secret = base32Decode(uri.substr(8))) {
            out.kind = Kind::Account;
            out.account.secret = std::move(*secret);
            out.account.issuer = "Steam";
            out.account.steam = true;
            out.account.digits = kSteamDigits;
        }
        return out;
    }
    if (!start.starts_with("otpauth://"))
        return out;
    uri.remove_prefix(10);
    const std::size_t slash = uri.find_first_of("/?");
    if (slash == std::string_view::npos)
        return out;
    const std::string type = lower(uri.substr(0, slash));
    const std::size_t question = uri.find('?');
    const std::string label = uri[slash] == '/' ? percentDecode(uri.substr(slash + 1, question == std::string_view::npos ? question : question - slash - 1), false)
                                                : std::string();
    Account& a = out.account;
    a.steam = type == "steam";
    std::string issuer;
    bool known = type == "totp" || type == "steam";
    for (std::string_view rest = question == std::string_view::npos ? std::string_view() : uri.substr(question + 1); !rest.empty();) {
        const std::string_view pair = rest.substr(0, rest.find('&'));
        rest.remove_prefix(std::min(rest.size(), pair.size() + 1));
        const std::size_t equals = pair.find('=');
        if (equals == std::string_view::npos)
            continue;
        const std::string key = lower(pair.substr(0, equals));
        const std::string value = percentDecode(pair.substr(equals + 1), true);
        if (key == "secret") {
            a.secret = base32Decode(value).value_or(std::string());
        } else if (key == "issuer") {
            issuer = value;
        } else if (key == "algorithm") {
            std::string which = lower(value);
            std::erase(which, '-');
            known = known && (which.ends_with("sha1") || which.ends_with("sha256") || which.ends_with("sha512"));
            a.algorithm = which.ends_with("sha256") ? Algorithm::Sha256 : which.ends_with("sha512") ? Algorithm::Sha512 : Algorithm::Sha1;
        } else if (key == "digits") {
            const std::optional<int> digits = number(value, 5, 10);
            known = known && digits;
            a.digits = digits.value_or(6);
        } else if (key == "period") {
            const std::optional<int> period = number(value, 1, 86400);
            known = known && period;
            a.period = period.value_or(30);
        } else if (key == "encoder" && lower(value) == "steam") {
            a.steam = true;
        }
    }
    if (a.steam)
        a.digits = kSteamDigits;
    setNames(a, label, issuer);
    if (type == "hotp")
        out.kind = Kind::Counter;
    else if (known && !a.secret.empty())
        out.kind = Kind::Account;
    return out;
}

std::string toUri(const Account& account)
{
    std::string label = percentEncode(account.issuer);
    if (!account.name.empty())
        label += ':' + percentEncode(account.name);
    std::string uri = std::string("otpauth://") + (account.steam ? "steam/" : "totp/") + label + "?secret=" + base32Encode(account.secret)
        + "&issuer=" + percentEncode(account.issuer);
    if (account.algorithm != Algorithm::Sha1)
        uri += account.algorithm == Algorithm::Sha256 ? "&algorithm=SHA256" : "&algorithm=SHA512";
    return uri + "&digits=" + std::to_string(account.digits) + "&period=" + std::to_string(account.period);
}

std::optional<Migration> parseMigration(std::string_view uri)
{
    constexpr std::string_view kStart = "otpauth-migration://";
    if (lower(uri.substr(0, kStart.size())) != kStart)
        return std::nullopt;
    const std::size_t data = uri.find("data=");
    if (data == std::string_view::npos)
        return std::nullopt;
    std::string text = percentDecode(uri.substr(data + 5, uri.find('&', data) - (data + 5)), false);
    std::ranges::replace(text, ' ', '+'); // a “+” read as a space on its way here
    DWORD size = 0;
    if (!::CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr))
        return std::nullopt;
    std::string bytes(size, '\0');
    if (!::CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(bytes.data()), &size,
            nullptr, nullptr))
        return std::nullopt;
    Migration out;
    for (Fields f(bytes); f.next();) {
        if (f.field == 1)
            out.accounts.push_back(migrated(f.bytes));
        else if (f.field == 3 && f.value > 0 && f.value < 1000)
            out.parts = static_cast<int>(f.value);
        else if (f.field == 4 && f.value < 1000)
            out.part = static_cast<int>(f.value);
    }
    return out.accounts.empty() ? std::nullopt : std::optional(std::move(out));
}

} // namespace otp
