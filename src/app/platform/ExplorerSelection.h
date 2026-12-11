#pragma once

#include <windows.h>

#include <memory>
#include <optional>
#include <string>

namespace ws::explorerselection {

struct Item {
    std::wstring path; // on disk; empty for what is not (a phone's files, the inside of a zip, 此电脑 on the desktop)
    std::wstring name; // as Explorer shows it
    bool folder = false; // a folder, not a zip file that opens like one
};

// What is selected in an Explorer tab, a Directory Opus file display, or
// (no window) on the desktop: the item with the focus when several are (Opus
// does not say which: pathtext::opusPick). Holds on to the window it found,
// so that asking again while a preview is up costs a few calls into
// Explorer; Opus is asked by starting its dopusrt.exe each time. For one
// thread in a single-threaded apartment, and to be cleared on it.
class Reader {
public:
    Reader();
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    // Nothing selected, or the file manager does not answer: none.
    std::optional<Item> read(HWND tab);
    void clear();

private:
    struct Found;
    std::optional<Item> readOpus(HWND view);
    std::unique_ptr<Found> m_found;
    bool m_unanswered = false; // Explorer would not hand out its view: in the log already
};

} // namespace ws::explorerselection
