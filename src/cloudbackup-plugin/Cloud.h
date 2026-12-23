// Where the cloud backup plugin (winshun.cloudbackup, GitHub #276) keeps
// Win顺's backups: a folder on a WebDAV server (坚果云, Nextcloud, a NAS,
// alist) or a private GitHub repository, either or both. A backup there is
// one file, "WinShun-2026-11-12-194700-DESKTOP-ABC.zip": the zip Win顺 makes
// (backup_export), named by when it was made and on which computer.
//
// Plain C++ on the SDK's JSON and Http.h; tests/tst_cloudbackup.cpp builds it
// in again and runs it against a local server.
#pragma once

#include "Http.h"
#include "winshun.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cb {

struct Settings {
    std::string webdavUrl; // server or folder: "https://dav.jianguoyun.com/dav/" or ".../dav/WinShun/"
    std::string webdavPath; // optional subfolder appended to webdavUrl, e.g. "WinShun" or "Backups/WinShun"
    std::string webdavUser;
    std::string webdavPassword;
    std::string githubRepo; // "owner/name", or the repository's address
    std::string githubToken;
    std::string githubApi; // empty: https://api.github.com (GitHub Enterprise: https://host/api/v3)
    int keep = 10; // backups kept at each place; older ones go
    bool automatic = true;

    bool webdav() const { return !webdavUrl.empty(); }
    bool github() const { return !githubRepo.empty() && !githubToken.empty(); }
};
Settings settingsFrom(const winshun::Json& settings);

std::string base64(const std::string& bytes);
// One path segment: everything but unreserved characters as %XX.
std::string urlEncode(const std::string& segment);
std::string urlDecode(const std::string& text);
// An address as typed: spaces and non-ASCII bytes as %XX, the rest as it is.
std::string encodeAddress(const std::string& url);
// Normalizes a WebDAV base URL + optional subfolder path: converts dav(s)://
// and webdav(s):// schemes, normalizes backslashes in subPath, auto-appends
// WinShun/ for Jianguoyun's unwritable /dav/ root when subPath is empty, and
// guarantees a trailing '/'.
std::string resolveWebDavUrl(const std::string& url, const std::string& subPath = {});
// Whether `xml` contains a WebDAV <multistatus> element (any namespace prefix).
bool isWebDavMultistatus(const std::string& xml);

// "WinShun-2026-11-12-194700-DESKTOP-ABC.zip"; without the computer's name
// when it has no letter or digit that fits a file name everywhere.
std::string backupName(const SYSTEMTIME& local, const std::string& computer);
struct Name {
    std::string when; // "2026-11-12 19:47"
    std::string second; // "03": told only where two of the same minute stand side by side
    std::string computer; // may be empty
};
std::optional<Name> parseName(const std::string& name);

struct Remote {
    std::string name;
    long long size = -1; // bytes; -1: not told
    std::string sha; // GitHub: what a deletion or a new version has to name
    std::string stamp; // other when the content is: GitHub's sha, WebDAV's ETag and time; empty: not told
};

// A computer's settings sync file (多台电脑同步), beside the backups:
// "WinShun-sync-<32 hex digits>.json", made and read by Win顺.
bool isSyncName(const std::string& name);

struct Outcome {
    std::string error; // empty: fine; else a sentence for the user
    bool ok() const { return error.empty(); }
};

class Target {
public:
    virtual ~Target() = default;
    virtual std::string key() const = 0; // "webdav" | "github"
    virtual std::string label() const = 0; // "WebDAV" | "GitHub"
    // Which place: another one has none of the backups this one was given.
    virtual std::string id() const = 0;
    // The backups there, newest first (the folder is made when missing); in
    // `syncFiles`, when asked for, the sync files.
    virtual Outcome list(std::vector<Remote>& out, std::vector<Remote>* syncFiles = nullptr) = 0;
    // Full connectivity + write-permission check (for the card's "测试连接"):
    // lists the folder (creating it recursively if needed) and verifies that
    // writes actually work (WebDAV: tiny probe PUT + DELETE; GitHub: push permission).
    virtual Outcome verify(std::vector<Remote>& out) { return list(out); }
    // `replacing`: the sha of the file of that name there (GitHub asks for it).
    virtual Outcome upload(const std::string& name, const std::string& bytes, const std::string& replacing = {},
        ProgressFn onProgress = {}) = 0;
    // Streams a local UTF-8 file path directly to the cloud when supported
    // (WebDAV avoids holding a large archive in RAM).
    virtual Outcome uploadFile(const std::string& name, const std::string& filePath, const std::string& replacing = {},
        ProgressFn onProgress = {}) = 0;
    virtual Outcome download(const Remote& backup, std::string& bytes, ProgressFn onProgress = {}) = 0;
    virtual Outcome remove(const Remote& backup) = 0;
};

// Null when the settings do not name that place. `canceled` ends a request
// under way (the plugin is told to stop).
std::unique_ptr<Target> webdavTarget(const Settings& settings, bool chinese, const std::atomic_bool* canceled);
std::unique_ptr<Target> githubTarget(const Settings& settings, bool chinese, const std::atomic_bool* canceled);

// A PROPFIND answer's backups, and its sync files into `syncFiles` (other
// files and folders are not ours).
std::vector<Remote> webdavListing(const std::string& xml, std::vector<Remote>* syncFiles = nullptr);
struct Repo {
    std::string owner;
    std::string name;
};
// "owner/name", "https://github.com/owner/name", "…/name.git".
std::optional<Repo> parseRepo(const std::string& text);

inline constexpr std::size_t kMaxBackup = 512u << 20; // Win顺's own limit for a backup
inline constexpr std::size_t kMaxGithub = 50u << 20; // the contents API takes the file inside a JSON body

} // namespace cb
