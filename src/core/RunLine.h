#pragma once

#include "CommandLaunch.h"
#include "SearchTypes.h"

#include <QString>
#include <QStringView>

#include <optional>

// A line typed in the launcher's 全部 to be run as the Run box (Win+R) or a
// command prompt would run it (GitHub #582): ">ipconfig /all", ">regedit",
// ">services.msc", ">%appdata%". Only with the sign in front: "sort list" or
// "find report" typed for a file must never be a program's row that Enter
// starts. A shell location needs none ("shell:startup"): it is nothing else.
namespace ws::runline {

// The line when `text` is one: what follows ">" (also "＞" and "》", which a
// Chinese input method types for the same key), trimmed and possibly empty
// (the sign alone: the lines run before are listed); or a shell location
// as it is. None for anything else.
std::optional<QString> typed(QStringView text);

// Whether `text` starts with the explicit run sign (">", "＞" or "》"),
// rather than a bare "shell:..." location.
bool hasSign(QStringView text) noexcept;

// A line typed after a folder path prefix in the search box (GitHub #626):
// "D:\work\ >mkdir folder01", "D:\work\>code .", "\\server\share\ >dir".
// Requires a path ending with a separator right before the run sign so normal
// arguments like "C:\app.exe > out.txt" never trigger run mode.
struct TypedInFolder {
    QString line;
    QString folder;
};
std::optional<TypedInFolder> typedInFolder(QStringView text);

// "winshun-command:run:<line>": stands for the line's row (SearchResult::path)
// and for it in History. A command's path, so the row is a command's
// wherever rows are told apart (SearchResult::isCommand).
QString pathOf(const QString& line);
bool isPath(QStringView path) noexcept;
QString lineOf(QStringView path);

// The row that runs `line`: named as typed, its icon the program's.
// `workingDirectory`: optional folder in which Enter will execute the line.
SearchResult row(const QString& line, const QString& workingDirectory = {});

// What to start for a line.
struct Plan {
    QString file; // empty: nothing to run
    QString arguments;
    // In a command prompt that stays open (`file` is cmd.exe or PowerShell):
    // a console program's output is what it was run for.
    bool terminal = false;
};
// A program with windows of its own, a document, a console file (.msc), a
// folder, a shell location or an address opens as the Run box opens it. A
// console program, a batch file, and whatever is not found as a file (cmd's
// own "dir", a line with | or &&) is given to cmd.exe /k, which runs it and
// says so when it cannot; a .ps1 to PowerShell -NoExit.
// `workingDirectory`: resolved relative programs/scripts against this folder
// first (defaulting to the user's home folder), and uses pushd for UNC shares
// when launching cmd.exe. Not `keepOpen` (a command that runs with no window):
// the prompt ends with what it ran, and PowerShell asks nothing.
Plan plan(const QString& line, const commandlaunch::Tools& tools, const QString& workingDirectory = {},
    bool keepOpen = true);

// Puts `words` (the text selected, for the gestures' 运行命令) where a plan has
// {query}: in the arguments as one argument, quoted as a command's keyword
// passes them (commandArguments), in a file or address as they are. False, the
// plan then not to be run, when it goes to cmd.exe and cmd would read some of
// the words as its own (safeForCmd).
bool putWords(Plan& plan, const QString& words, const commandlaunch::Tools& tools);

} // namespace ws::runline
