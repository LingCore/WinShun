#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// The program's own files read from the disk as it starts, ahead of their
// use: in a few large reads side by side, on threads of their own.
//
// Started without them in memory (after the computer has started, above
// all), the GUI thread came to each piece as it first touched it and waited
// for that one: 1,575 reads one after another, 30 KB each, 1,146 of them of
// our own programs and font. 0.1 ms each on a quiet SSD, and nobody noticed;
// as Windows signs the user in every program wants the disk, and the same
// reads were 9 to 15 s, at each of five starts of the computer (journal,
// 2026-12-16 to 19), with no shortcut and no tray icon meanwhile. Windows does
// this itself (its prefetcher) unless it is switched off, as it was there,
// and as "optimizing" tools do.
namespace ws::readahead {

// The files in `folder` (the program's, no backslash at its end) that a
// start reads: the Qt libraries beside the program, the plugins and QML
// modules Qt loads, the interface font. Not what may never be used (our
// plugins, the PDF library).
struct Files {
    std::vector<std::wstring> images; // programs: read as the loader maps them
    std::vector<std::wstring> data;
};
Files filesOf(const std::wstring& folder);

// All of a file brought into memory, for Windows to take back whenever it
// wants. Programs apart from other files: Windows keeps the two apart too.
// The bytes asked for; 0 when the file cannot be read. Waits for the disk.
enum class As { Data, Image };
std::size_t read(const std::wstring& path, As as);

// The program started from `folder`: what it has loaded already, then
// filesOf(). Returns at once.
void start(std::wstring folder);

// What start() did, once it is done: for the diagnostics.
struct Done {
    std::size_t bytes = 0;
    int files = 0;
    int ms = 0;
};
std::optional<Done> done();

} // namespace ws::readahead
