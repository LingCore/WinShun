#pragma once

// How a plugin process is started and kept in bounds (the plugin design,
// §3; measured in stage 0, docs/pitfalls.md "插件系统"): a restricted token
// for the strict sandbox, a job object (ending with Win顺, a memory limit;
// for the strict sandbox the limits its permissions leave too), the user's
// environment plus WS_*, the three standard
// handles, and the facts a process can report about itself (what the
// tests and `hello` read out). No Qt: used by the runner
// (WinShunPluginHost.exe) and the test plugin (plugin_fake.exe).

#include "Json.h"
#include "Lite.h"

#include <windows.h>

#include <string>
#include <utility>
#include <vector>

namespace ws::plugin::sandbox {

// What the job allows a plugin. Every plugin's job ends with Win顺 and holds
// it to its memory limit; only the strict sandbox's holds it to its
// permissions too (a normal plugin's say what it does, as in other
// launchers: Windows does not stop it).
struct JobLimits {
    unsigned memoryMB = 512; // JOB_OBJECT_LIMIT_PROCESS_MEMORY
    bool strict = false; // the rest below holds only then
    bool processes = false; // may start processes (else ActiveProcessLimit = 1)
    bool clipboardRead = false;
    bool clipboardWrite = false;
    bool ui = false; // may own windows and see other programs' (else UILIMIT_DESKTOP | UILIMIT_HANDLES)
};

// Our own token without Administrators and privileges, at
// SECURITY_MANDATORY_MEDIUM_RID or SECURITY_MANDATORY_LOW_RID. Invalid with
// `error` set when it cannot be made.
lite::Handle restrictedToken(DWORD integrity, DWORD* error);

// A job with KILL_ON_JOB_CLOSE and `limits` (the process limit and the UI
// restrictions for a strict one only); or, with `limited` false, the
// runner's own: ending with the job and nothing else (it must start plugins).
lite::Handle makeJob(bool limited, const JobLimits& limits, DWORD* error);

// Before this Windows build, a process in a job with any UI restriction gets
// none of the clipboard's data another program put there: GetClipboardData
// fails with ERROR_INVALID_HANDLE, files copied in Explorer and text alike
// (GitHub #435; measured on 19045, while 26200 refuses it only with
// UILIMIT_HANDLES; the builds between were not measured, so they get the
// side where the clipboard works).
inline constexpr unsigned kUiLimitsKeepClipboardBuild = 26100;
// The job's JOB_OBJECT_UILIMIT_* for `limits` on Windows build `build`. A
// plugin allowed to read the clipboard gets none before
// kUiLimitsKeepClipboardBuild: reading it is what it asked for, and the
// rest (its own process limit, memory, mitigations, token) stays.
DWORD uiRestrictions(const JobLimits& limits, unsigned build);
// This Windows' build (RtlGetVersion: no compatibility shim in the way).
unsigned windowsBuild();

// The user's environment from `token` (CreateEnvironmentBlock: the registry,
// never this process's variables), with `extra` added (replacing any of the
// same name), as the block CreateProcess wants.
std::vector<wchar_t> environmentFor(HANDLE token, const std::vector<std::pair<std::wstring, std::wstring>>& extra);
// Applied to the child's final block only; preserves its PATH and overrides Qt discovery.
std::vector<wchar_t> withHostQt(const std::vector<wchar_t>& environment, const std::wstring& folder);
// `exe` and `args` as one command line, quoted the way the C runtime (and
// CommandLineToArgvW) splits it.
std::wstring commandLine(const std::wstring& exe, const std::vector<std::wstring>& args);

// The facts about this process the tests assert and `hello` reports.
struct FactsOptions {
    std::wstring spawnExe; // try to start this program (with "--noop"): may the process start one?
    bool clipboard = false; // try to read the clipboard
    std::vector<std::wstring> writeDirs; // try to create a file in each
    std::wstring parentMark; // an environment variable that must NOT have arrived (the parent's own)
};
json::Value collectFacts(const FactsOptions& options);

// "high:low" of a token's logon session (TokenStatistics.AuthenticationId).
std::string authenticationId(HANDLE token);
DWORD integrityRid(HANDLE token);
bool tokenElevated(HANDLE token);
// Whether an administrator's token is the only one its user has: User
// Account Control is off, or the account is the built-in Administrator
// (`elevated` with TOKEN_ELEVATION_TYPE TokenElevationTypeDefault; Windows
// made no limited twin). Every program such a user starts runs as
// administrator, the desktop too: for them these are the normal rights.
constexpr bool onlyTokenIsAdministrators(bool elevated, int elevationType) noexcept
{
    return elevated && elevationType == 1 /* TokenElevationTypeDefault */;
}
bool onlyTokenIsAdministrators(HANDLE token);

// How a token holds the Administrators group: "enabled", "deny-only",
// "disabled" or "absent" ("?" unread).
std::string administratorsGroup(HANDLE token);
// Who may open the elevated runner's pipe, as SDDL: administrators and SYSTEM
// alone, at high integrity, so nothing with the user's normal rights can. An
// elevated account that is no administrator (`administrators` is not
// "enabled": elevated by a privilege or another group) could not open it
// itself, and its runner neither: there the user too, still at high integrity.
std::wstring elevatedPipeSddl(const std::string& administrators, const std::wstring& userSid);

} // namespace ws::plugin::sandbox
