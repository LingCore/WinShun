// Keeps the open File Explorer windows and their tabs on disk and opens them
// again (GitHub #273; what is kept and what gets opened: Session.h). One
// thread of its own, an STA:
//
//  - every few seconds it compares what the windows look like (handles,
//    titles, places on screen: no call into Explorer) with the last look,
//    and only after a change that has settled asks Explorer where each tab
//    is (and, for a window with several, in which order its tab strip has
//    them: UI Automation) and writes the file. Never while Windows is
//    shutting down or the shell is gone: the windows closing then are not
//    the user's doing. A window gone since the look before is kept as closed
//    (Session.h);
//  - at the first start after a logon, when asked to (the setting), and
//    whenever the user asks (the keyword's rows), it opens what the logon
//    before left, or a window closed since, and is not open by now: a window
//    for the first tab, Explorer's own new-tab command for the others;
//  - with the other setting, the first window opened after the last one was
//    closed gets that one's tabs again, behind its own.
//
// While it opens windows the engine is held, so they stay windows.
#pragma once

#include "Rules.h"
#include "Session.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tabs {

struct KeeperOptions {
    std::wstring file; // <dataDir>\session.txt
    bool restoreAtLogon = false; // the setting
    bool reopenWithExplorer = false; // the setting (setReopenWithExplorer)
    Restriction restriction; // dev only: windows with a tab outside the root are not there
    bool asIfLogon = false; // dev only: this start counts as the first after a logon (WINSHUN_TABS_LOGON)
    std::function<void(bool)> hold; // the engine: new folder windows stay windows meanwhile
    std::function<void(const std::string&)> log;
};

class Keeper {
public:
    explicit Keeper(KeeperOptions options);
    ~Keeper();
    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;

    void start();
    void stop();

    // What the logon before left (for the keyword's row).
    struct Left {
        int windows = 0;
        int tabs = 0;
    };
    Left left() const;
    // What was closed since, the latest first, without what is open again
    // (GitHub #567: "last time" is the window just closed, not last logon's).
    // A window closed a moment ago counts at once, before the next look.
    std::vector<ClosedWindows> closed();
    bool restoring() const;
    // Opens what is not open of the closed entry `at` names, or (0) of what
    // the logon before left; returns at once.
    void restore(long long at = 0);
    // Opens what was closed last and is not open (GitHub #572: the key in
    // File Explorer); each call the one closed before the last opened.
    // Nothing closed: nothing happens. Returns at once.
    void reopenLatest();
    // The setting (GitHub #565): the first File Explorer window opened after
    // the last one was closed gets the tabs of that one again, behind its own.
    void setReopenWithExplorer(bool on);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace tabs
