#pragma once

// The codes of winshun.otp: an account, its code at a moment (RFC 6238, and
// Steam's five letters), and the ways a secret is written down. No Qt; Win32
// and bcrypt only. tests/tst_otp.cpp builds it in again.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace otp {

enum class Algorithm { Sha1, Sha256, Sha512 };

struct Account {
    std::string id; // stays while the account is kept
    std::string issuer; // the site or app, UTF-8; what the row is called
    std::string name; // the account there; may be empty
    std::string secret; // the key's bytes
    Algorithm algorithm = Algorithm::Sha1;
    int digits = 6;
    int period = 30; // seconds a code holds
    bool steam = false; // five of Steam's letters instead of digits
    std::int64_t used = 0; // when its code was last copied, Unix seconds; 0: never
};

// Base32 (RFC 4648), as sites show a key: any case, spaces, hyphens and
// padding ignored. nullopt: another character in it, or nothing.
std::optional<std::string> base32Decode(std::string_view text);
std::string base32Encode(std::string_view bytes); // upper case, no padding

// Whether `text` can only be meant as a key and not as words: Base32 of 16
// letters or more, with a digit in it or all in capitals.
bool looksLikeSecret(std::string_view text);

std::string codeAt(const Account& account, std::int64_t unixSeconds);
int secondsLeft(const Account& account, std::int64_t unixSeconds); // of that code: 1…period
std::string spaced(const std::string& code); // "481 207", "1234 5678", to read

// otpauth://totp/Issuer:name?secret=…&issuer=…&algorithm=…&digits=…&period=…,
// otpauth://steam/… and steam://SECRET.
enum class Kind { Account, Counter, Broken }; // Counter: codes that go by a count (HOTP), not by the time
struct Parsed {
    Kind kind = Kind::Broken;
    Account account;
};
Parsed parseUri(std::string_view uri);
std::string toUri(const Account& account);

// Google Authenticator's “transfer accounts” code: otpauth-migration://offline?data=…,
// up to ten accounts each.
struct Migration {
    std::vector<Parsed> accounts;
    int part = 0; // this one, from 0
    int parts = 1; // of so many
};
std::optional<Migration> parseMigration(std::string_view uri);

std::string percentDecode(std::string_view text, bool plusIsSpace);
std::string trimmed(std::string_view text);

} // namespace otp
