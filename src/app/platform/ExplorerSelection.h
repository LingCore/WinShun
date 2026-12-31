#pragma once

#include <windows.h>

#include <wrl/client.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

struct IFolderView2;
struct IShellItem;
struct IShellItemArray;

namespace ws::explorerselection {

// What is selected in a view of the shell's; null: nothing.
Microsoft::WRL::ComPtr<IShellItemArray> selectionOf(IFolderView2* view);
// The item with the focus rectangle when it is one of those selected (the one
// last clicked or moved to), else the first selected.
Microsoft::WRL::ComPtr<IShellItem> chosenIn(IFolderView2* view);

struct Item {
    std::wstring path; // on disk; empty for what is not (a phone's files, 此电脑 on the desktop)
    std::wstring name; // as Explorer shows it
    bool folder = false; // a folder, not a zip file that opens like one
    // Single-column list (Explorer Details / Content, Opus Details / Power): Left / Right do not switch files (#762).
    bool singleColumn = false;
    std::wstring archiveMember; // relative parsing name, never a path to open on disk
};

Item describe(IShellItem* chosen);

// The files and folders selected in the window in front (its top level):
// File Explorer's active tab, the desktop, a Directory Opus lister's file
// display, an Arke window. Only what is on disk (not what is inside a zip or on
// a phone). nullopt: not such a window, or it did not answer. For a thread in
// a single-threaded apartment.
std::optional<std::vector<std::wstring>> selectedFiles(HWND front);

// What is selected in an Explorer tab, a Directory Opus file display, an
// Arke window, or (no window) on the desktop: the item with the focus when
// several are (Opus and Arke do not say which: pathtext::pickSelected). Holds
// on to the window it found, so that asking again while a preview is up costs
// a few calls into Explorer; Opus is asked by starting its dopusrt.exe each
// time, Arke by a message. For one thread in a single-threaded apartment, and
// to be cleared on it.
class Reader {
public:
    Reader();
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    // Nothing selected, or the file manager does not answer: none.
    std::optional<Item> read(HWND tab);
    // The preview of an Arke window opens on `path`, which it named itself:
    // of several selected, that one stays.
    void startAt(const std::wstring& path);
    void clear();
    // read() found none because Explorer would not hand out its view.
    bool unanswered() const { return m_unanswered; }

private:
    struct Found;
    std::optional<Item> readArke(HWND window);
    std::optional<Item> readOpus(HWND view);
    std::optional<Item> readDialog(HWND dialog, HWND view);
    std::unique_ptr<Found> m_found;
    bool m_unanswered = false; // Explorer would not hand out its view: in the log already
};

} // namespace ws::explorerselection
