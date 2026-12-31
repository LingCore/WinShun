#pragma once

#include <windows.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The Open and Save dialogs of Windows in other programs, driven from outside
// with window messages alone, as a user would drive them: nothing is loaded
// into the other program and no keys are synthesised (see DialogJump). The
// one exception: SHBrowseForFolder's dialog takes a folder only as a string
// in its own memory (BFFM_SETSELECTION), so the path is written there.
//
// And WPS Office's own (Kingsoft's "KcfdFileDialog"): a Qt window whose
// controls are no windows, so only UI Automation sees them. Asked on a worker
// thread with COM only (probe(), goTo()…): they wait on the program.
// Blender's separate file browser is available when its optional WinShun
// extension is enabled; the extension uses Blender's own API (BlenderFileDialog).
// File windows a program draws itself are driven by rules the user writes
// (DialogRules), through UI Automation as well.
namespace ws::filedialog {

enum class Kind {
    None, // not a file dialog
    Open, // Windows Vista and later: IFileOpenDialog, GetOpenFileName without a hook
    Save,
    // A folder picker (FOS_PICKFOLDERS), or a window that takes a folder in a
    // box of its own (Inno Setup, archive extractors, and Pulse's pickers).
    Folder,
    Legacy, // the Windows XP style, still shown for GetOpenFileName with a hook or template
    Browse, // "浏览文件夹": SHBrowseForFolder's tree (VBA macros, Shell.Application.BrowseForFolder)
    Tessoa, // Tessoa 0.33.1+ (API 3) replacement Open / Save picker (class tessoa.picker)
};

// What a result from the dialog search bar should do.
enum class Destination { Folder, FileName, OpenFile, FileLocation };

// A WPS Office dialog is one once probe() has said so. A window that is none
// of these but that one of the user's rules names (DialogRules) is the kind
// the rule says.
Kind kind(HWND hwnd);

// Driven by one of the user's rules: it has one box for a path and nothing
// else is known of it, so a file goes in as its whole path (setFileName) and
// a folder is typed and confirmed there (goTo).
bool byRule(HWND hwnd);

// A window that takes a folder in a box of its own (pathbox: an archive's
// "extract to", an installer's destination), which the program fills in
// itself. kind() says Folder for these.
bool hasFolderBox(HWND hwnd);

// Pulse's replacement picker can live in pulse.exe (including an elevated
// remote host for admin apps) or in the calling process. Same-integrity
// pickers are driven here; elevated ones go through DialogNav (the service).
bool isPulsePicker(HWND hwnd);

// Tessoa's own Open and Save window. Includes the older, copy-only ones
// (no dedicated window class; not Kind::Tessoa). No pipe I/O on this path.
bool isTessoaPicker(HWND hwnd);

// Could the window be a WPS Office file dialog: a Qt window of one of its
// programs, owned by another. Quick, for any thread; probe() tells.
bool mayBeKingsoft(HWND hwnd);
bool probed(HWND hwnd); // probe() has an answer kept for it
// Asks the window through UI Automation and keeps the answer for kind(). On
// a worker thread: it waits on the program.
Kind probe(HWND hwnd);

// The folder the dialog shows, as its address bar names it; empty for a
// place that is no folder on disk (This PC, a library), in the Windows XP
// style and SHBrowseForFolder's, which have no address bar, and in WPS Office's, whose crumbs UI
// Automation does not tell right. For Tessoa this waits on a pipe: worker only.
std::wstring currentFolder(HWND dialog);

// The file type chosen in an Open dialog, as its list shows it: "Text
// documents (*.txt)". Empty for the other kinds, and for WPS Office's, whose
// list tells the type it started with.
std::wstring fileType(HWND dialog);

// Waits (up to a second) until the dialog is in front and has the keyboard
// focus on one of its controls again. Just brought to the front, it has not
// yet, and goTo() would find no focus to give back after the move.
bool waitForFront(HWND dialog);

// Waits (up to a second and a half) until a dialog that has just come up
// shows where it is: its address bar is empty until then.
bool waitForLocation(HWND dialog);

// Takes the dialog to `folder`; false if it did not go there. Waits for the
// dialog (up to a few seconds): not on its thread.
bool goTo(HWND dialog, const std::wstring& folder);

// Privacy-safe trace of the most recent goTo / goToFile / setFileName /
// revealFile call on the calling thread, attached to dialog-move diagnostics
// (GitHub #932). Never records paths, file names, or control text.
struct MoveTrace {
    struct Step {
        const char* stage = ""; // e.g. "same", "went", "hung", "no-box", "set-send-fail", "text-mismatch"
        unsigned long win32Error = 0; // GetLastError() on SendMessageTimeoutW / GetFileAttributesW failure
        long long setResult = -1; // LRESULT of WM_SETTEXT (-1 when not called)
        int wantLen = -1; // UTF-16 length written
        int gotLen = -1; // UTF-16 length read back
        int beforeLen = -1; // UTF-16 length in control before WM_SETTEXT (when already read)
        int boxLimit = -1; // EM_GETLIMITTEXT (queried only on failure)
        const char* diff = ""; // "empty", "unchanged", "truncated", "appended", "shorter", "longer", "other"
        bool wantAscii = true; // whether every UTF-16 unit written is < 0x80 (privacy-safe)
        bool boxVisible = false;
        bool boxUnicode = true; // IsWindowUnicode(box)
        bool boxReadOnly = false; // (GWL_STYLE & ES_READONLY) != 0
        bool boxDisabled = false; // !IsWindowEnabled(box)
        bool hadBox = false;
    };
    Step address;
    Step name;
    Step file;
};

MoveTrace lastMoveTrace();

// Puts `name` in the file name box (standard dialogs also focus the box).
bool setFileName(HWND dialog, const std::wstring& name);

// Presses Open (or Save): for the name in the file name box. Does not wait
// for the program, which may take a while with the file.
bool accept(HWND dialog);

// A file found from the dialog's bar (GitHub #353): its folder gone to and
// its name in the box, and, when `open`, Open pressed for it. Where the
// dialog rejects navigation, the whole path in the box does as well. A
// timeout stops the action before any further write or confirmation. Blender's
// window takes folder and name in one request, and a window a user's rule
// drives opens a file by its whole path in its one box. Waits as goTo.
bool goToFile(HWND dialog, const std::wstring& path, bool open);

// Navigate to the parent without filling or accepting a file name. A native
// Shell view also highlights the file when it is visible in the current filter.
bool revealFile(HWND dialog, const std::wstring& path);

// Pressing accept() opens the file: an Open dialog, or one of the Windows XP
// style (AutoCAD's too) whose button says 打开 / Open, not 保存 / Save.
// `kind` is kind(dialog).
bool opensFiles(HWND dialog, Kind kind);

// The file or folder currently selected in a standard Windows Open/Save
// dialog's Shell view (GitHub #845).
struct SelectedItem {
    std::wstring path; // on disk; empty for virtual items (This PC, inside a zip)
    std::wstring name; // display name shown in the dialog's file list
    bool folder = false;
    bool singleColumn = false; // Details / Content view (Left / Right step Up / Down)
};

// Reads the selected item from a standard Windows Open/Save dialog's Shell
// view via UI Automation and resolves its full path on disk (including hidden
// extensions and localized known-folder breadcrumbs). Caches the UIA view and
// last resolved item so polling does no disk I/O while selection is unchanged.
// For one thread in an STA/MTA COM apartment; call clear() on that thread.
class SelectionReader {
public:
    SelectionReader();
    ~SelectionReader();
    SelectionReader(const SelectionReader&) = delete;
    SelectionReader& operator=(const SelectionReader&) = delete;

    std::optional<SelectedItem> read(HWND dialog, HWND view);
    void clear();
    bool unanswered() const noexcept { return m_unanswered; }

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    bool m_unanswered = false;
};

} // namespace ws::filedialog
