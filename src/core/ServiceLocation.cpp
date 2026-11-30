#include "ServiceLocation.h"

#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

namespace ws::svcloc {
namespace {

// Rights that make the executable itself tamperable: write/append its data,
// change its EAs or attributes, delete it, change its DACL or owner, or any
// generic/all form of those.
constexpr DWORD kObjectWrite = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES
    | FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
// Rights on the executable's own folder that let someone else swap the
// program or put code beside it: delete a child, add a file or a subfolder,
// rename / re-permission / re-own the folder (and the generic forms). The
// loader searches a program's folder for its DLLs before System32, so a file
// a non-admin may put there is code a SYSTEM service would run.
constexpr DWORD kParentWrite = FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_ALL | FILE_ADD_FILE
    | FILE_ADD_SUBDIRECTORY | GENERIC_WRITE;

// The folder created for a portable copy's service: Administrators own it,
// Administrators and SYSTEM have full control (inherited by the exe inside),
// ordinary users may only read and run, and nothing is inherited from above.
constexpr wchar_t kProtectedSddl[] = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)";

bool equalSid(PSID a, PSID b) noexcept
{
    return a && b && ::IsValidSid(a) && ::IsValidSid(b) && ::EqualSid(a, b);
}

bool isWellKnown(PSID sid, WELL_KNOWN_SID_TYPE kind) noexcept
{
    BYTE buffer[SECURITY_MAX_SID_SIZE] {};
    DWORD size = sizeof buffer;
    return ::CreateWellKnownSid(kind, nullptr, buffer, &size) && equalSid(sid, buffer);
}

// SYSTEM, the Administrators group, or TrustedInstaller: the three principals
// a protected location may let write. Everything else (Everyone, Users,
// Authenticated Users, INTERACTIVE, CREATOR OWNER, a named user...) is not.
bool isAdministrativeSid(PSID sid) noexcept
{
    if (!sid || !::IsValidSid(sid))
        return false;
    if (isWellKnown(sid, WinLocalSystemSid) || isWellKnown(sid, WinBuiltinAdministratorsSid))
        return true;
    // TrustedInstaller is a service SID, with no WELL_KNOWN_SID_TYPE of its own.
    static const wchar_t kTrustedInstaller[]
        = L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464";
    PSID trusted = nullptr;
    bool match = false;
    if (::ConvertStringSidToSidW(kTrustedInstaller, &trusted)) {
        match = equalSid(sid, trusted);
        ::LocalFree(trusted);
    }
    return match;
}

std::wstring fullPath(const std::wstring& path)
{
    wchar_t buffer[32768] {};
    const DWORD n = ::GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
    std::wstring full = n > 0 && n < std::size(buffer) ? std::wstring(buffer, n) : path;
    // Drop a trailing backslash, but keep the one in a drive root ("C:\").
    while (full.size() > 3 && full.back() == L'\\')
        full.pop_back();
    return full;
}

// The parent directory, or an empty string once at a root ("C:\", "\\srv\share").
std::wstring parentOf(const std::wstring& path)
{
    if (path.size() <= 3) // "C:\" or shorter: nothing above it
        return {};
    const std::size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return {};
    if (slash <= 2) // "C:\x" -> "C:\"
        return path.substr(0, 3);
    return path.substr(0, slash);
}

// A non-administrator owner (who can always rewrite the DACL), no DACL at
// all, an entry that cannot be read, or one granting someone else the rights
// `role` watches.
bool writable(PSID owner, PACL dacl, Role role) noexcept
{
    if (!isAdministrativeSid(owner) || !dacl)
        return true;
    const DWORD watched = role == Role::Object ? kObjectWrite : kParentWrite;
    for (WORD i = 0; i < dacl->AceCount; ++i) {
        void* raw = nullptr;
        if (!::GetAce(dacl, i, &raw))
            return true;
        const auto* header = static_cast<const ACE_HEADER*>(raw);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE && header->AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE)
            continue; // deny and audit aces do not grant anything
        if (header->AceFlags & INHERIT_ONLY_ACE)
            continue; // applies to children, not to this object
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(raw); // SidStart is at the same offset for the callback form
        if ((ace->Mask & watched) && !isAdministrativeSid(&ace->SidStart))
            return true;
    }
    return false;
}

// The same, read from the disk; security that cannot be read counts as writable.
bool writableOnDisk(const std::wstring& path, Role role)
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PSID owner = nullptr;
    PACL dacl = nullptr;
    if (::GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &dacl, nullptr, &descriptor)
        != ERROR_SUCCESS)
        return true;
    const bool result = writable(owner, dacl, role);
    ::LocalFree(descriptor);
    return result;
}

bool judged(const std::wstring& path, Role role, std::wstring* why)
{
    if (!writableOnDisk(path, role))
        return true;
    if (why)
        *why = path;
    return false;
}

} // namespace

bool writableByNonAdmin(PSID owner, PACL dacl, Role role) noexcept
{
    return writable(owner, dacl, role);
}

bool pathProtected(const std::wstring& path, std::wstring* why)
{
    if (path.empty()) {
        if (why)
            *why = L"(empty path)";
        return false;
    }
    const std::wstring full = fullPath(path);
    const std::wstring dir = parentOf(full);
    return judged(full, Role::Object, why) && (dir.empty() || judged(dir, Role::Parent, why));
}

bool folderProtected(const std::wstring& dir, std::wstring* why)
{
    if (dir.empty()) {
        if (why)
            *why = L"(empty path)";
        return false;
    }
    return judged(fullPath(dir), Role::Object, why);
}

namespace {

std::wstring knownServiceDir(REFKNOWNFOLDERID id)
{
    PWSTR folder = nullptr;
    std::wstring dir;
    if (SUCCEEDED(::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &folder)) && folder)
        dir = std::wstring(folder) + L"\\WinShun Service";
    if (folder)
        ::CoTaskMemFree(folder);
    return dir;
}

} // namespace

std::vector<std::wstring> protectedServiceDirs()
{
    std::vector<std::wstring> dirs;
    const auto add = [&](REFKNOWNFOLDERID id) {
        std::wstring dir = knownServiceDir(id);
        if (dir.empty())
            return;
        const bool seen = std::any_of(dirs.begin(), dirs.end(), [&](const std::wstring& existing) {
            return existing.size() == dir.size()
                && ::CompareStringOrdinal(existing.c_str(), -1, dir.c_str(), -1, TRUE) == CSTR_EQUAL;
        });
        if (!seen)
            dirs.push_back(std::move(dir));
    };
    add(FOLDERID_ProgramFiles);
    add(FOLDERID_ProgramData);
    add(FOLDERID_ProgramFilesX86);
    return dirs;
}

std::wstring protectedServiceDir()
{
    const std::vector<std::wstring> dirs = protectedServiceDirs();
    return dirs.empty() ? std::wstring() : dirs.front();
}

bool inProtectedServiceDir(const std::wstring& path)
{
    for (const std::wstring& dir : protectedServiceDirs()) {
        if (parentIs(path, dir))
            return true;
    }
    return false;
}

bool ensureProtectedDir(const std::wstring& dir, std::wstring* error)
{
    if (dir.empty()) {
        if (error)
            *error = L"no folder was given";
        return false;
    }
    const DWORD attributes = ::GetFileAttributesW(dir.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (error)
            *error = dir + L" exists but is not a folder";
        return false;
    }
    // A link: its security is the target's, which is not ours to change.
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        if (error)
            *error = dir + L" is a link";
        return false;
    }
    bool created = false;
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        if (::CreateDirectoryW(dir.c_str(), nullptr)) {
            created = true;
        } else if (const DWORD err = ::GetLastError(); err != ERROR_ALREADY_EXISTS) {
            if (error)
                *error = dir + L" could not be created (error " + std::to_wstring(err) + L")";
            return false;
        }
    }
    // New, or there already (an older version's, or made by someone else):
    // ours from now on, Administrators as owner and a DACL of our own.
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(kProtectedSddl, SDDL_REVISION_1, &descriptor, nullptr)) {
        if (error)
            *error = L"could not build the protected descriptor (error " + std::to_wstring(::GetLastError()) + L")";
        if (created)
            ::RemoveDirectoryW(dir.c_str());
        return false;
    }
    BOOL ownerDefaulted = FALSE;
    PSID owner = nullptr;
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    ::GetSecurityDescriptorOwner(descriptor, &owner, &ownerDefaulted);
    ::GetSecurityDescriptorDacl(descriptor, &daclPresent, &dacl, &daclDefaulted);
    const DWORD set = ::SetNamedSecurityInfoW(const_cast<wchar_t*>(dir.c_str()), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, owner, nullptr,
        dacl, nullptr);
    ::LocalFree(descriptor);
    if (set != ERROR_SUCCESS) {
        if (error)
            *error = dir + L": could not set its security (error " + std::to_wstring(set) + L")";
        if (created)
            ::RemoveDirectoryW(dir.c_str());
        return false;
    }
    return true;
}

bool ensureAnyProtectedDir(
    const std::vector<std::wstring>& candidates, std::wstring& chosen, std::wstring* error)
{
    chosen.clear();
    if (candidates.empty()) {
        if (error)
            *error = L"no protected folder candidates were given";
        return false;
    }
    std::wstring combined;
    for (const std::wstring& dir : candidates) {
        std::wstring oneError;
        if (ensureProtectedDir(dir, &oneError)) {
            chosen = dir;
            return true;
        }
        if (!combined.empty())
            combined += L"; ";
        combined += oneError;
    }
    if (error)
        *error = std::move(combined);
    return false;
}

namespace {

bool readWholeFile(const std::wstring& path, std::string& bytes, std::wstring* error)
{
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error)
            *error = path + L": cannot open it (error " + std::to_wstring(::GetLastError()) + L")";
        return false;
    }
    bytes.clear();
    char buffer[64 * 1024];
    bool ok = true;
    for (;;) {
        DWORD read = 0;
        if (!::ReadFile(file, buffer, sizeof buffer, &read, nullptr)) {
            ok = false;
            break;
        }
        if (read == 0)
            break; // end of file
        bytes.append(buffer, read);
    }
    const DWORD lastError = ::GetLastError();
    ::CloseHandle(file);
    if (!ok && error)
        *error = path + L": cannot read it (error " + std::to_wstring(lastError) + L")";
    return ok;
}

bool writeWholeFile(const std::wstring& path, const std::string& bytes, std::wstring* error)
{
    // CREATE_NEW: the folder is protected, so no one can have pre-planted this.
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error)
            *error = path + L": cannot create the temporary copy (error " + std::to_wstring(::GetLastError()) + L")";
        return false;
    }
    bool ok = true;
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>((std::min)(bytes.size() - offset, std::size_t {1} << 20));
        DWORD written = 0;
        if (!::WriteFile(file, bytes.data() + offset, chunk, &written, nullptr) || written != chunk) {
            ok = false;
            break;
        }
        offset += written;
    }
    ::FlushFileBuffers(file);
    ::CloseHandle(file);
    if (!ok) {
        ::DeleteFileW(path.c_str());
        if (error)
            *error = path + L": cannot write the temporary copy (error " + std::to_wstring(::GetLastError()) + L")";
    }
    return ok;
}

} // namespace

bool copyExeInto(const std::wstring& dir, const std::wstring& name, const std::wstring& sourceExe,
    std::wstring* dest, std::wstring* error)
{
    std::string bytes;
    if (!readWholeFile(sourceExe, bytes, error))
        return false;
    if (bytes.empty()) {
        if (error)
            *error = sourceExe + L" is empty";
        return false;
    }
    const std::wstring target = dir + L"\\" + name;
    const std::wstring temp = target + L".new";
    ::DeleteFileW(temp.c_str()); // a leftover from an interrupted run, in this admin-only folder
    if (!writeWholeFile(temp, bytes, error))
        return false;
    // The service was just stopped, but its image (or the antivirus scanning
    // the old or the new file) can hold the target a moment longer: replacing
    // a file still in use fails with ACCESS_DENIED or SHARING_VIOLATION. Try
    // again for a few seconds before giving up.
    bool moved = false;
    DWORD moveError = 0;
    for (int attempt = 0; attempt < 20 && !moved; ++attempt) {
        moved = ::MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (moved)
            break;
        moveError = ::GetLastError();
        if (moveError != ERROR_ACCESS_DENIED && moveError != ERROR_SHARING_VIOLATION && moveError != ERROR_LOCK_VIOLATION)
            break; // not a transient hold: no point waiting
        ::Sleep(250);
    }
    if (!moved) {
        if (error)
            *error = target + L": cannot replace it (error " + std::to_wstring(moveError) + L")";
        ::DeleteFileW(temp.c_str());
        return false;
    }
    std::string back;
    if (!readWholeFile(target, back, error))
        return false;
    if (back != bytes) {
        if (error)
            *error = target + L": its contents do not match the source";
        return false;
    }
    if (dest)
        *dest = target;
    return true;
}

namespace {

// The index service runs as SYSTEM and --install runs elevated: both report an
// elevated token. An ordinary-user process (a unit test writing its own logs)
// does not, and must not be locked out of a folder it creates for itself.
bool elevatedOrSystem() noexcept
{
    HANDLE raw = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &raw))
        return false;
    TOKEN_ELEVATION elevation {};
    DWORD size = 0;
    const bool ok = ::GetTokenInformation(raw, TokenElevation, &elevation, sizeof elevation, &size);
    ::CloseHandle(raw);
    return ok && elevation.TokenIsElevated;
}

// A DACL (no owner) only administrators and SYSTEM may write to, users read.
constexpr wchar_t kProtectedDaclOnly[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)";

} // namespace

bool createProtectedDir(const std::wstring& dir)
{
    if (dir.empty())
        return false;
    if (!elevatedOrSystem()) // an ordinary user's own folder: a plain one it can write to
        return ::CreateDirectoryW(dir.c_str(), nullptr) || ::GetLastError() == ERROR_ALREADY_EXISTS;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(kProtectedDaclOnly, SDDL_REVISION_1, &descriptor, nullptr))
        return ::CreateDirectoryW(dir.c_str(), nullptr) || ::GetLastError() == ERROR_ALREADY_EXISTS;
    SECURITY_ATTRIBUTES attributes {sizeof attributes, descriptor, FALSE};
    const bool ok = ::CreateDirectoryW(dir.c_str(), &attributes) || ::GetLastError() == ERROR_ALREADY_EXISTS;
    ::LocalFree(descriptor);
    return ok;
}

void secureLogFolder(const std::wstring& dir)
{
    if (dir.empty())
        return;
    createProtectedDir(dir);
    if (!elevatedOrSystem() || folderProtected(dir))
        return; // not our boundary to set, or already safe (we own it, or just made it)
    // There already and weak: set a protected DACL (and the owner, if we may).
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(kProtectedSddl, SDDL_REVISION_1, &descriptor, nullptr))
        return;
    BOOL ownerDefaulted = FALSE;
    PSID owner = nullptr;
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    ::GetSecurityDescriptorOwner(descriptor, &owner, &ownerDefaulted);
    ::GetSecurityDescriptorDacl(descriptor, &daclPresent, &dacl, &daclDefaulted);
    if (::SetNamedSecurityInfoW(const_cast<wchar_t*>(dir.c_str()), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, owner, nullptr,
            dacl, nullptr)
        != ERROR_SUCCESS) {
        // Could not set the owner (no take-ownership right): the DACL alone
        // still shuts ordinary users out, and we keep the current owner.
        ::SetNamedSecurityInfoW(const_cast<wchar_t*>(dir.c_str()), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
    }
    ::LocalFree(descriptor);
}

bool parentIs(const std::wstring& path, const std::wstring& dir)
{
    if (path.empty() || dir.empty())
        return false;
    const std::wstring parent = parentOf(fullPath(path));
    return parent.size() == dir.size() && ::CompareStringOrdinal(parent.c_str(), -1, dir.c_str(), -1, TRUE) == CSTR_EQUAL;
}

namespace {
bool samePath(std::wstring_view a, std::wstring_view b) noexcept
{
    return a.size() == b.size()
        && ::CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE)
        == CSTR_EQUAL;
}
} // namespace

bool isWinShunBeside(std::wstring_view clientImage, std::wstring_view serviceImage) noexcept
{
    const auto folderOf = [](std::wstring_view path) {
        const std::size_t slash = path.find_last_of(L'\\');
        return slash == std::wstring_view::npos ? std::wstring_view() : path.substr(0, slash);
    };
    const std::wstring_view clientFolder = folderOf(clientImage);
    const std::wstring_view serviceFolder = folderOf(serviceImage);
    return !clientFolder.empty() && samePath(clientImage.substr(clientFolder.size() + 1), L"WinShun.exe")
        && samePath(clientFolder, serviceFolder);
}

bool servesDialogNav(std::wstring_view clientImage, std::wstring_view serviceImage, std::wstring_view installedFrom) noexcept
{
    return isWinShunBeside(clientImage, serviceImage)
        || (!installedFrom.empty() && !clientImage.empty() && samePath(clientImage, installedFrom));
}

} // namespace ws::svcloc
