#pragma once

// The processes behind winshun.kill (结束进程): which to list for the words
// typed, what a row says of each, and ending one or it with its children.
// Plain C++ on Win32, no Qt: tests/tst_kill.cpp builds it in again.
//
// It runs as administrator when Win顺 does (the `elevated` permission,
// GitHub #517), and with the user's normal rights otherwise: what a process
// allows is asked of Windows for each row shown (can it be opened to be
// ended), not guessed from whether its path can be read.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace kill {

struct Process {
    unsigned long pid = 0;
    std::wstring name; // the image name without ".exe", as Task Manager's details show it
    std::uint64_t workingSet = 0; // bytes
};

// Every process now, from one snapshot of the system (names and memory of
// all of them, none opened): what Get-Process and Task Manager read.
std::vector<Process> snapshot();

// Windows' own processes, listed with nothing typed only when the setting
// says so.
bool isSystemName(std::wstring_view name);

// Lower case, for matching what was typed (any script, not only ASCII).
std::wstring lower(std::wstring_view text);

// The processes to list for `text`: a number is a PID; other words are
// looked for in the name, then in `moreWords(pid)` (its window's title and
// its program's description, read only when the name does not have them);
// nothing typed lists all but Windows' own unless `showSystem`. Never
// `self` nor PID 0. The biggest (working set) first, `rows` at most.
std::vector<Process> pick(std::vector<Process> all, std::wstring_view text, bool showSystem, std::size_t rows, unsigned long self,
    const std::function<std::wstring(unsigned long pid)>& moreWords);

// Whether this process could end it.
enum class Reach {
    Endable,
    NeedsAdmin, // refused, and this process runs with normal rights: Win顺 run as administrator could
    Protected, // a protected process (an antivirus, Windows' own): not even an administrator
    Critical, // Windows stops (a blue screen) when it ends: never ended from here
};

// What a row says of a process, read for the rows shown only.
struct Facts {
    std::wstring path; // its program, empty when it cannot be read
    std::uint64_t started = 0; // its creation time (FILETIME); 0 when unknown
    Reach reach = Reach::NeedsAdmin;
};
Facts factsOf(unsigned long pid);

// The title of each process's main window (shown, not owned, not cloaked,
// with a title; the frontmost when it has several), by PID: one pass over
// the windows.
std::unordered_map<unsigned long, std::wstring> windowTitles();

// Its program's full path; empty when it cannot be read.
std::wstring pathOf(unsigned long pid);

// What the program says it is ("微信", "Microsoft Edge"), from its version
// information; empty when it says nothing.
std::wstring descriptionOf(const std::wstring& path);

// This process runs elevated (as administrator).
bool runningElevated();

enum class Outcome {
    Ended,
    Gone, // it had already exited (or its PID is another process's now)
    Denied, // Windows refused (see Reach)
    Critical,
    Failed, // another error: `error`
};
struct Ending {
    Outcome outcome = Outcome::Failed;
    unsigned long error = 0; // a Win32 error code, for Failed
    int childrenLeft = 0; // with children: how many could not be ended
};
// Ends `pid`, which must still be the process created at `started` (0: not
// checked), and with `children` every process it started, theirs too
// (taskkill /T), the youngest first. Waits a moment for it to be gone.
Ending end(unsigned long pid, std::uint64_t started, bool children);

// Windows' own words for an error code, in its language.
std::wstring errorText(unsigned long error);

} // namespace kill
