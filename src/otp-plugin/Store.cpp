#include "Store.h"

#include "winshun.h"

#include <bcrypt.h>
#include <wincrypt.h>

#include <cstdio>
#include <optional>

using winshun::Json;

namespace otp {

namespace {

const char* nameOf(Algorithm algorithm)
{
    return algorithm == Algorithm::Sha256 ? "SHA256" : algorithm == Algorithm::Sha512 ? "SHA512" : "SHA1";
}

std::string toText(const std::vector<Account>& accounts)
{
    Json::Array list;
    for (const Account& a : accounts) {
        Json::Object o {{"id", a.id}, {"issuer", a.issuer}, {"name", a.name}, {"secret", base32Encode(a.secret)},
            {"algorithm", nameOf(a.algorithm)}, {"digits", a.digits}, {"period", a.period}, {"used", static_cast<long long>(a.used)}};
        if (a.steam)
            o["steam"] = true;
        list.push_back(std::move(o));
    }
    return Json(Json::Object {{"version", 1}, {"accounts", Json(std::move(list))}}).dump();
}

std::optional<std::vector<Account>> fromText(const std::string& text)
{
    const std::optional<Json> root = Json::parse(text);
    if (!root || !(*root)["accounts"].isArray())
        return std::nullopt;
    std::vector<Account> accounts;
    for (const Json& o : (*root)["accounts"].toArray()) {
        Account a;
        a.id = o["id"].toString();
        a.issuer = o["issuer"].toString();
        a.name = o["name"].toString();
        a.secret = base32Decode(o["secret"].toString()).value_or(std::string());
        const std::string algorithm = o["algorithm"].toString();
        a.algorithm = algorithm == "SHA256" ? Algorithm::Sha256 : algorithm == "SHA512" ? Algorithm::Sha512 : Algorithm::Sha1;
        a.digits = static_cast<int>(o["digits"].toInt(6));
        a.period = static_cast<int>(o["period"].toInt(30));
        a.steam = o["steam"].toBool();
        a.used = o["used"].toInt();
        accounts.push_back(std::move(a));
    }
    return accounts;
}

std::optional<std::string> crypt(const std::string& bytes, bool protect)
{
    DATA_BLOB in {static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data()))};
    DATA_BLOB out {};
    const BOOL ok = protect ? ::CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
                            : ::CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok)
        return std::nullopt;
    std::string result(reinterpret_cast<const char*>(out.pbData), out.cbData);
    ::SecureZeroMemory(out.pbData, out.cbData);
    ::LocalFree(out.pbData);
    return result;
}

// nullopt: there but not to be read; `missing`: not there.
std::optional<std::string> readFile(const std::filesystem::path& file, bool& missing)
{
    const HANDLE f = ::CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        missing = ::GetLastError() == ERROR_FILE_NOT_FOUND || ::GetLastError() == ERROR_PATH_NOT_FOUND;
        return std::nullopt;
    }
    std::string bytes;
    char chunk[16 * 1024];
    DWORD got = 0;
    BOOL ok = TRUE;
    while ((ok = ::ReadFile(f, chunk, sizeof chunk, &got, nullptr)) != FALSE && got > 0)
        bytes.append(chunk, got);
    ::CloseHandle(f);
    return ok ? std::optional(std::move(bytes)) : std::nullopt;
}

bool writeFile(const std::filesystem::path& file, const std::string& bytes)
{
    const HANDLE f = ::CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const bool ok = ::WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size()
        && ::FlushFileBuffers(f);
    ::CloseHandle(f);
    return ok;
}

} // namespace

Store::State Store::load()
{
    m_accounts.clear();
    bool missing = false;
    const std::optional<std::string> bytes = readFile(m_file, missing);
    if (!bytes)
        return m_state = missing ? State::Ready : State::Unreadable;
    const std::optional<std::string> text = crypt(*bytes, false);
    std::optional<std::vector<Account>> accounts = text ? fromText(*text) : std::nullopt;
    if (!accounts)
        return m_state = State::Locked;
    m_accounts = std::move(*accounts);
    return m_state = State::Ready;
}

bool Store::save(std::vector<Account> accounts)
{
    if (m_state == State::Unreadable) // what is in it is not known: not written over
        return false;
    std::error_code error;
    std::filesystem::create_directories(m_file.parent_path(), error);
    const std::optional<std::string> bytes = crypt(toText(accounts), true);
    const std::filesystem::path fresh = m_file.native() + L".new";
    if (!bytes || !writeFile(fresh, *bytes))
        return false;
    if (m_state == State::Locked) {
        const std::filesystem::path kept = m_file.native() + L"." + winshun::wide(newId()) + L".locked";
        if (!::MoveFileExW(m_file.c_str(), kept.c_str(), 0))
            return false;
    }
    if (!::MoveFileExW(fresh.c_str(), m_file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return false;
    m_state = State::Ready;
    m_accounts = std::move(accounts);
    return true;
}

std::string newId()
{
    unsigned char bytes[8] {};
    ::BCryptGenRandom(nullptr, bytes, sizeof bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::string id;
    for (const unsigned char b : bytes) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", b);
        id += hex;
    }
    return id;
}

} // namespace otp
