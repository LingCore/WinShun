#pragma once

// The accounts on this PC: one file, encrypted by Windows for this user
// (DPAPI). Another user, another PC or a Windows installed anew cannot read
// it, which is why the plugin offers an export.

#include "Otp.h"

#include <filesystem>
#include <vector>

namespace otp {

class Store {
public:
    enum class State {
        Ready, // read, or none kept yet
        Locked, // there, but not for this Windows user, or damaged
        Unreadable, // there, but the file would not open
    };

    explicit Store(std::filesystem::path file) : m_file(std::move(file)) {}

    State load(); // accounts()
    State state() const { return m_state; }
    const std::vector<Account>& accounts() const { return m_accounts; }
    // Written whole beside the old one, then in its place. A file that is
    // Locked is kept beside it under another name, never written over. False:
    // nothing changed, in the file or here.
    bool save(std::vector<Account> accounts);

private:
    std::filesystem::path m_file;
    State m_state = State::Ready;
    std::vector<Account> m_accounts;
};

std::string newId();

} // namespace otp
