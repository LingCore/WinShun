#pragma once

// What accounts a text holds: a link on the clipboard, or the file another
// program exported. Read are (each checked against a file of that program's):
//   any text with otpauth:// or otpauth-migration:// links in it (Ente Auth,
//     Google Authenticator's transfer codes, winshun.otp's own export);
//   JSON: Bitwarden, 2FAS, Aegis, Proton Authenticator, andOTP, Stratum, FreeOTP+;
//   CSV with a column for it: Bitwarden, KeePassXC, 1Password.

#include "Otp.h"

#include <optional>
#include <string>
#include <vector>

namespace otp {

struct Import {
    std::vector<Account> accounts; // no two with the same key
    int counters = 0; // accounts left out: their codes go by a count (HOTP)
    int broken = 0; // left out: no usable key
    bool encrypted = false; // the file is under a password: nothing in it can be read
    int part = 0; // of a transfer from Google Authenticator in several codes: this one, from 0
    int parts = 1;
};

// `text`: UTF-8, or UTF-16 with its byte order mark.
Import readAccounts(const std::string& text);

// “GitHub JBSW Y3DP EHPK 3PXP” as typed in the box: the key at the end, alone
// or in groups of one length, and the words before it (may be none).
struct TypedKey {
    std::string name;
    std::string key;
};
std::optional<TypedKey> typedKey(const std::string& text);

} // namespace otp
