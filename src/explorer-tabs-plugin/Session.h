// The open File Explorer windows and their tabs, kept on disk so they can be
// opened again after the next logon (GitHub #273): what is written, how it
// is read back, and what has to be opened given what is open already. Plain
// C++ (no windows, no COM) so tests/tst_explorertabs.cpp can drive it; the
// thread that looks at Explorer and opens the windows is Keeper.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tabs {

struct SavedWindow {
    // Where the window is when not maximized (GetWindowPlacement's normal
    // position); all zero: not known, Explorer picks.
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    bool maximized = false;
    int active = 0; // the tab in front: an index in `tabs`, -1 leave as it comes
    std::vector<std::wstring> tabs; // parsing names (C:\a, ::{GUID}), as the tab strip has them
    // The window while it is open, 0 once read back from the file (not
    // written): tells a window that closed from one that went elsewhere.
    // Of tabs closed in a window that stayed open (no place of their own):
    // that window, which gets them back.
    std::uintptr_t id = 0;
    // While open, and not written either: each tab's own window, as `tabs`
    // (empty: not known), and those of the tabs left out of `tabs` because
    // their place is not known yet. They tell a tab that closed from one
    // that went to another folder (GitHub #572).
    std::vector<std::uintptr_t> tabIds;
    std::vector<std::uintptr_t> unplaced;

    bool placed() const { return right > left && bottom > top; }
    bool operator==(const SavedWindow&) const = default;
};

// Windows the user closed (GitHub #567): what they showed, and when. One
// entry for those gone between two looks (the last window closed, or several
// at once) and for those open when a logon ended. Tabs closed in a window
// that stayed open (GitHub #572) are an entry too: one window without a
// place (SavedWindow::placed), holding the tabs that went.
struct ClosedWindows {
    std::vector<SavedWindow> windows; // back to front, never empty
    long long at = 0; // seconds since 1970; no two in a session are the same (it names the entry)

    bool operator==(const ClosedWindows&) const = default;
};

inline constexpr std::size_t kClosedKept = 10;

struct Session {
    // Windows were open when this was last written. False: the user closed
    // the last one, and `windows` is what it was (nothing comes back by itself).
    bool open = false;
    std::vector<SavedWindow> windows; // the windows open last
    std::vector<SavedWindow> previous; // what the logon before this one left
    std::vector<ClosedWindows> closed; // what was closed last, the latest first, kClosedKept at most

    bool operator==(const Session&) const = default;
};

// UTF-8 text, a line per window and per tab. parseSession() reads whatever
// is well formed and leaves out the rest (a file cut short, a newer version).
std::string serialize(const Session& session);
Session parseSession(std::string_view text);

// `stored` after a look at Explorer: `now` is what is open, `time` when
// (seconds since 1970). With nothing open the last windows are kept and only
// `open` goes. The windows of the look before that are gone are noted as
// closed, one entry for them all, unless every tab of one is open in another
// window now (it became a tab there, or its tabs were dragged over). The tabs
// gone from a window that is still there are noted as closed likewise, an
// entry a window, where both looks know the tabs' own windows (tabIds): not
// a tab whose folder is open in some tab now (dragged to another window, or
// out into one of its own).
Session noted(Session stored, std::vector<SavedWindow> now, long long time = 0);

// `session` without the closed entry `at` names (it was opened again).
Session withoutClosed(Session session, long long at);

// The first start after a logon at `time`: what the logon before left becomes
// `previous`, and stays that while this logon's windows are written. Windows
// open when it ended count as closed then.
Session newLogon(Session stored, long long time = 0);

// The closed entries there is something to open of: not those whose tabs are
// all open again (in the windows of a session that has windows open).
std::vector<ClosedWindows> closedToOpen(const Session& session);

// The name a tab's place goes by in a row: a folder's own name, a drive as
// it is ("D:\"); empty for a place that is not a path (::{GUID}), which the
// caller asks the shell about.
std::wstring leafName(std::wstring_view place);

int tabCount(const std::vector<SavedWindow>& windows);

// An Explorer window open now.
struct OpenWindow {
    std::uintptr_t id = 0;
    std::vector<std::wstring> tabs; // "" not known
};

// What to open to have `saved` back.
struct Reopen {
    std::uintptr_t into = 0; // an open window that gets the tabs; 0: a new window
    SavedWindow window; // the tabs to open (never empty)
    bool front = false; // with `into`: the first of them comes to the front there
};

// Tabs open already (in any window) are left out, and so are places a tab
// cannot show (Control Panel). A saved window with a tab still open gets its
// other tabs added to the window holding that one (Windows' own "restore
// previous folder windows" brings back one tab per window); its place and
// the tab in front are then left alone. Tabs closed in a window that stayed
// open (no place of their own) go back to that window, or to the one in
// front when it is gone (`open` is back to front), and come to the front
// there: they were asked for.
std::vector<Reopen> planRestore(const std::vector<SavedWindow>& saved, const std::vector<OpenWindow>& open);

} // namespace tabs
