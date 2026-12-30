#pragma once

#include "FileManagers.h"
#include "Win32Util.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <windows.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

struct IFileDialog;

// Thin wrappers over Explorer/Shell behaviour.
namespace ws::shell {

// These run on a short-lived worker thread: a slow shell extension or an
// unreachable drive must never freeze the launcher. Without
// `asAdministrator`, targets start with the user's normal rights, never
// elevated: when that is impossible (no shell to start them), they are not
// started at all. `done` runs on the worker thread with whether it worked.
void open(const QString& path, bool asAdministrator = false, std::function<void(bool)> done = {});
void reveal(const QString& path); // open the folder and select the item
// The same for several items: one window per folder, with all of its items selected.
void reveal(const QStringList& paths);
// Always in Explorer, whatever setFileManager() chose: for its context menu
// (Pin to taskbar).
void revealInExplorer(const QString& path);
// Whether `shellClass` ("Folder") hands its default verb to a COM class that
// is registered for this user alone (HKCU), as a file manager that takes over
// folders without administrator rights writes it. Windows keeps such classes
// from elevated processes: opening a folder from one then fails with "class
// not registered" (GitHub #568).
bool perUserVerbHandler(const std::wstring& shellClass);
// Whether a shell call failed because what opens folders could not be started
// (its HRESULT): explorer.exe then opens them instead. Any other failure came
// once Explorer had made its window (a tab bar such as QTTabBar takes it
// over), and opening again would pop the folder up once more (GitHub #689).
bool cannotStartOpener(long result);
// The file manager open() takes folders to and reveal() shows items in
// (Settings::fileManager): Explorer at first. Explorer takes over when the
// one chosen does not start.
void setFileManager(filemanager::Kind kind);
filemanager::Kind fileManager(); // the one set
// Starts `program` with the user's normal rights (the desktop shell's while
// Win顺 is elevated, its own otherwise), never elevated, for a program to
// wait for (see filemanager); the others start through open() and run().
// `cwd`: its working folder; empty for ours. Invalid when Win顺 is elevated
// and no shell runs to take them from; `failure` then says why. A program
// of Win顺's own that is set to run as administrator in its properties
// starts all the same, with those normal rights (GitHub #111).
struct StartFailure {
    const char* step = nullptr; // the call that failed ("no desktop shell", "CreateProcessWithTokenW", ...)
    unsigned long error = 0; // its GetLastError()
};
win32::UniqueHandle startUnelevated(const std::wstring& program, const std::wstring& args, const std::wstring& cwd = {},
    StartFailure* failure = nullptr);
// First thing in a program of ours: takes out of its environment what
// startUnelevated put there to start it so, before it starts anything itself.
void dropInvokerLayer();
// Whether Win顺 runs as the account that is logged on at the desktop (the shell's). Not
// when it was started as another one, an administrator's: its HKCU, environment and
// profile are that account's, not the user's. True when that cannot be told.
bool runsAsShellUser();
// A console program run to its end, with the user's normal rights as above,
// in no window, and what it wrote. For a worker thread: it waits. It gets the
// user's environment as the registry has it now (setx made a minute ago counts),
// over this process's own when that is the user's account.
struct Captured {
    bool started = false; // false: it did not start at all (no shell to take the user's rights from)
    bool timedOut = false; // still running after the time given: ended
    unsigned long exitCode = 0;
    std::string output; // standard output and standard error together, the bytes as written
};
Captured runUnelevatedCaptured(const std::wstring& program, const std::wstring& args, unsigned long timeoutMs,
    const std::wstring& cwd = {});
// Starts `program` as administrator (UAC asks, unless Win顺 is elevated
// already), without waiting: false when it did not start (the prompt
// declined, say). `cwd` as above.
bool startElevated(const std::wstring& program, const std::wstring& args, const std::wstring& cwd = {});
// The same, waited for on a worker thread: `done` runs there with its exit
// code, or nothing when it did not start (WinShunService.exe --install).
// `show`: SW_HIDE for a console program that has nothing to show.
void runElevated(const std::wstring& program, const std::wstring& args,
    std::function<void(std::optional<unsigned long>)> done, int show = SW_SHOWNORMAL);
void openUrl(const QString& url); // https:, mailto: ...
// In that program (a browser's .exe), the address as its one argument; the
// default way (openUrl) when it cannot be started.
void openUrlWith(const QString& program, const QString& url);
void openWith(const QString& program, const QString& path, std::function<void(bool)> done);
// The browsers Windows lists (Clients\StartMenuInternet, the user's and the
// machine's), each once: what it calls itself and its program.
struct InstalledBrowser {
    QString name;
    QString program;
};
std::vector<InstalledBrowser> installedBrowsers();
// The user's Windows default web browser executable (from the https/http
// protocol association), or empty when none is registered or found on disk.
QString defaultBrowserProgram();
// Friendly display name for a browser executable (StartMenuInternet name,
// protocol friendly app name, or file base name).
QString browserDisplayName(const QString& program);
// Whether a program file ("msedge.exe") is one of them. Reads the registry.
bool isBrowser(const QString& exe);
// A command prompt (cmd.exe; in Windows Terminal when that is the default)
// in `folder`, with the user's normal rights (or as administrator when
// `asAdministrator` is true, keeping `folder` instead of System32). On a
// network share, pushd gives it a drive letter: cmd cannot start in a UNC path.
void openTerminal(const QString& folder, std::function<void(bool)> done = {}, bool asAdministrator = false);
// PowerShell 7 when installed, otherwise Windows PowerShell, in this folder.
void openPowerShell(const QString& folder, std::function<void(bool)> done = {}, bool asAdministrator = false);
// What 在终端中打开 can start (GitHub #386), by the settings' ids: cmd,
// powershell (Windows PowerShell), pwsh (PowerShell 7), wt (Windows
// Terminal, its default profile), gitbash, wsl; those found here, in that
// order, then custom (the user's command line).
struct TerminalChoice {
    QString id;
    QString name;
};
std::vector<TerminalChoice> installedTerminals();
// `folder` in the terminal chosen, with the user's normal rights (or as
// administrator, GitHub #425); custom runs `command` there, {query} the
// folder. One not found (uninstalled since), or custom with no command: the
// command prompt.
void openTerminalIn(const QString& choice, const QString& command, const QString& folder, std::function<void(bool)> done = {},
    bool asAdministrator = false);
// The terminal `id` (commandlaunch::terminalOfApp's) in `folder`, started
// from `program` when that is a file: the one that was found, which need not
// be the one installed (a second PowerShell 7, a portable Git's
// git-bash.exe). The command prompt is always Windows' own (openTerminal),
// Windows Terminal always the one installed: its program inside the package
// cannot be started by its path. False, and nothing started: no such
// terminal here.
bool openTerminalProgram(const QString& id, const QString& program, const QString& folder,
    std::function<void(bool)> done = {}, bool asAdministrator = false);
// A command or shell location ("%windir%\system32\control.exe /name X",
// "ms-settings:display"): a place in Windows (see SystemCatalog).
void run(const QString& command, std::function<void(bool)> done = {});
// 清空回收站, every drive's: Windows asks first in its own box and shows its
// progress. `done` runs on the worker thread with what to tell the user,
// nothing when it was done or the user said no.
void emptyRecycleBin(std::function<void(const QString& problem)> done);
// What a custom command asks for besides running (GitHub #112).
struct CommandOptions {
    // No console window: for a console program, a .bat/.cmd or a .ps1 (the
    // last two run by cmd.exe and PowerShell then); a program with windows of
    // its own, or anything else, starts as ever.
    bool silent = false;
    bool administrator = false; // UAC asks; declined, nothing is reported
};
// User-defined command. Expands environment variables before inserting the
// query as one argument; never implicitly starts cmd.exe or PowerShell.
// `directory`: its working folder; empty for the program's own.
// Neither option: through Explorer, with the user's normal rights, as it was
// (Foxit warns about a caller it does not know, #64).
void runCustom(const QString& command, const QString& directory, const QString& query,
    std::function<void(bool)> done = {}, CommandOptions options = {});
// A line typed after ">" (core/RunLine.h, GitHub #582, #626), as the Run box
// runs it, in `workingDirectory` (or the user's home folder when empty): a
// program with windows, a document, a folder, a shell location or an address
// is opened; a console program, a batch file and whatever only a command
// prompt reads is run in one that stays open. With the user's normal rights,
// or as administrator (UAC asks; declined, nothing is reported).
void runLine(const QString& line, bool administrator, std::function<void(bool)> done = {},
    const QString& workingDirectory = {});
// A command set on a mouse gesture (the run_line tool): as runLine runs it in
// the user's home folder, with `words` where it has {query} (runline::putWords).
// `hidden`: what would run in a command prompt runs with no window, and the
// prompt does not stay open. `done` on the worker thread.
enum class LineResult {
    Started,
    Failed,
    WordsRefused, // cmd.exe would read some of the words as its own: nothing run
};
void runCommandLine(const QString& line, const QString& words, bool hidden, bool administrator,
    std::function<void(LineResult)> done);
// The elevated half of a command run as administrator through Win顺 itself
// (silent, or a script that keeps its window): when this process was started
// as "WinShun.exe --run-hidden <command line>" (or --run-shown), creates that
// command, without a window or with its own, and returns 0 (1: it did not
// start) for main to return at once; -1 when it was not.
int hiddenHelper();
// An installed app by its launch path, "shell:AppsFolder\<id>" (see AppCatalog).
// Working directory for launchApp(): the file's own folder for portable
// programs and shortcuts (matching shell::open and Explorer), empty for
// shell:AppsFolder\... IDs and bare executable names.
QString launchWorkingDirectory(const QString& launchPath);
void launchApp(const QString& launchPath, bool asAdministrator = false, std::function<void(bool)> done = {});
// Normalizes, deduplicates, and prunes paths whose ancestor folder is already
// in the batch so IFileOperation does not fail trying to delete an item twice
// or a child whose parent folder was already queued.
QStringList prepareRecyclePaths(const QStringList& paths);
// Moves the items to the Recycle Bin, in one operation (asks before deleting
// permanently what cannot be recycled). `done` runs on the worker thread with
// whether the shell reported success; `owner` parents any shell dialog.
void recycle(const QStringList& paths, HWND owner, std::function<void(bool)> done);
// Gives a file or folder another name where it is, as Explorer does (its
// Ctrl+Z takes it back; the shell asks for administrator rights itself where
// the folder needs them). `done` as recycle's.
void rename(const QString& path, const QString& newName, HWND owner, std::function<void(bool)> done);

// `secret`: marked so that clipboard histories, Windows' and Win顺's own, and
// the copies sent to other devices leave it out.
void copyText(const QString& text, bool secret = false);
void copyFiles(const QStringList& paths); // the files, as Explorer copies them (no text)
// As Explorer cuts them: pasted in a folder, they are moved there. They stay
// where they are until then (nothing marks them: they are not Explorer's rows).
void cutFiles(const QStringList& paths);
bool clipboardHasFiles(); // files copied or cut, in any program: what a folder's 粘贴 takes

bool canRunAsAdministrator(const QString& path);

struct MenuItem {
    int id = 0; // 0 with empty text = separator
    QString text;
    bool checked = false;
    bool enabled = true;
    bool isDefault = false;
    std::vector<MenuItem> children; // a submenu: `text` opens it, `id` is not chosen
    QString glyph; // optional Segoe code point, mapped through Phosphor by the tray menu
    bool secondary = false; // informational status, below the action text hierarchy

    static MenuItem separator() { return {}; }
};

// Native popup menu at a screen position (physical pixels). Returns the
// chosen id, or 0 when dismissed. `shown` runs once the menu is on screen.
int popupMenu(HWND owner, const std::vector<MenuItem>& items, POINT screenPos, std::function<void()> shown = {});
// Shell extensions that come in with the first shell icon may hook popup
// menus and set themselves up on the first one (Nilesoft Shell: ~350 ms).
// Makes that first call now, on a thread of its own, and one Windows refuses:
// nothing shows. Once per process; later calls return at once.
void prepareMenuHooks();

// The standard "select folder" dialog (modal), in `start` when given (else
// where it was last). Returns an empty string when cancelled.
QString pickFolder(HWND owner, const QString& title, const QString& start = {});
// The standard "open file" dialog (modal), for one file of the kinds in
// `filters` ({"插件压缩包", "*.zip;*.wsplugin"} pairs). Empty when cancelled.
QString pickFile(HWND owner, const QString& title, const std::vector<std::pair<QString, QString>>& filters);
using ShowSaveDialog = std::function<HRESULT(IFileDialog*, HWND)>;

struct SaveFileFilter {
    QString name;      // display label, e.g. "PDF 文档"
    QString pattern;   // semicolon-separated glob(s), e.g. "*.pdf" or "*.jpg;*.jpeg"
    QString extension; // default extension without dot, e.g. "pdf"
};

// The standard "save as" dialog (modal), starting at `fileName`, for a file
// of one kind ("网页搜索", "json"); asks before replacing one. Empty when cancelled.
QString pickSaveFile(HWND owner, const QString& title, const QString& fileName, const QString& filterName,
    const QString& extension);
// The same, offering several file types in the dialog's format dropdown;
// `defaultFilterIndex` (0-based) selects the initial entry.
QString pickSaveFile(HWND owner, const QString& title, const QString& fileName,
    const std::vector<SaveFileFilter>& filters, int defaultFilterIndex = 0, const ShowSaveDialog& show = {});

} // namespace ws::shell

namespace ws::autostart {

// From what was last read: at once, without asking Task Scheduler again.
bool isEnabled();
// The same, but nothing (rather than asking) before anything was read.
std::optional<bool> lastRead();
// Reads the task again, in the background (changed outside WinShun?); `done`
// runs there afterwards.
void refresh(std::function<void()> done = {});
bool isSetUp(); // enabled for any copy of WinShun, this one or another
void setEnabled(bool enabled);
// Takes away the task and the Run value that start THIS copy, and only those
// (another copy's stay). Whether one was removed. For the uninstall of a Scoop copy.
bool removeIfThisCopy();
// The task or the Run value starts another copy that exists.
bool otherCopyStarts();
// Removes the task as administrator (schtasks, UAC asks): Windows refuses a
// process with normal rights to remove one that starts Win顺 elevated (the
// 管理员直读 mode; GitHub #67). `done` runs on a worker thread once the task
// is read again; false when it did not run (the prompt declined).
void removeAsAdministrator(std::function<void(bool ran)> done);
// Whether the task written from now on starts Win顺 elevated (the 管理员直读
// mode on an administrator's account, GitHub #21) or with the user's normal
// rights (at first). Only an elevated process can register the former:
// Windows refuses it to the others, as it would be a way around UAC.
void setElevated(bool elevated);
bool elevated();
// Whether the task that starts this copy runs it elevated; nothing without
// an enabled one of this copy's (App::start compares it with the mode).
std::optional<bool> taskElevated();
// The task still starts a program that is gone (the portable copy, after
// installing with Setup): point it at this one. A copy that still exists
// elsewhere keeps it.
void adoptIfOrphaned();
void migrateFromQuickFind(); // the autostart of versions still called QuickFind (see Migration.h)
// PII-free snapshot of the logon task, Run key, StartupApproved and RUNASADMIN
// compat flag, for summary.json.
QJsonObject diagnosticStatus();

// Isolated task name and HKCU registry paths for tests; never touches real WinShun entries.
struct TestTarget {
    std::wstring taskName;
    std::wstring runKey;
    std::wstring approvedKey;
    std::wstring runValue;
};
void setTestTarget(std::optional<TestTarget> target);

} // namespace ws::autostart
