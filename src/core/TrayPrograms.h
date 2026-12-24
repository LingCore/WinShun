#pragma once

#include "AppCatalog.h"
#include "SearchTypes.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace ws::tray {

// 应用 › 运行 lists the programs kept in the notification area too, which have
// no window to switch to (GitHub #738): the programs that have put an icon
// there, running now, that map to an app of the Start menu, with no window of
// that app listed already.

// A path as compared here: lower case, backslashes, no \\?\ and no trailing
// backslash (a drive's root keeps its own).
QString normalPath(QStringView path);

// Folders no program is told by. `broad`: a shortcut that starts something
// straight in one of them (or above one) says nothing of what lives beside it
// (Program Files, the user's profile, a drive's root). `system`: nothing under
// these stands for an app by its folder (the Windows folder).
struct Folders {
    QStringList broad;
    QStringList system;

    static Folders current(); // this PC's, from the environment
};

// "{6D809377-…}\Tencent\Weixin\Weixin.exe", as Windows 11's NotifyIconSettings
// has a path (a known folder's id first), as a full path. A path with no id is
// returned as it is; one whose folder `folderOf` does not know, empty.
QString expandKnownFolder(const QString& registered, const std::function<QString(const QString& guid)>& folderOf);
QString expandKnownFolder(const QString& registered); // with this PC's known folders

// Windows 10's (and Windows 11 21H2's) TrayNotify\IconStreams: one record of
// kStreamRecordSize bytes per icon after a 20-byte header, each beginning with
// the program's path, in UTF-16 with its letters rotated by 13.
inline constexpr int kStreamRecordSize = 1640;
QStringList decodeIconStreams(const QByteArray& blob);

// The app a program stands for, by an index into `apps`. By the very program
// first. Failing that, by its folder: the app whose program lies in the same
// folder, or in one up to three above the tray program's, when it is the only
// one there (those that pass an argument only when none passes none; hosted
// apps, uninstallers and manuals are never it). Not by a folder in `folders`.
// Both packaged apps' folders and desktop programs' are asked.
std::optional<std::size_t> appFor(const AppList& apps, const QString& program, const Folders& folders);
// Batch form of appFor: prepares `apps` once for all `programs` and caches
// repeated executable paths (used by WindowSearch).
std::vector<std::optional<std::size_t>> appsFor(const AppList& apps, const QStringList& programs, const Folders& folders);
std::vector<std::optional<std::size_t>> appsFor(const AppList& apps, const QStringList& programs);

// What Windows remembers of the programs that have put an icon in the
// notification area, as normal paths: Windows 11 22H2's list under
// HKCU\Control Panel\NotifyIconSettings (the one in Settings › Taskbar ›
// Other system tray icons), else Windows 10's IconStreams. Read from the
// registry at most once in 20 seconds. `known` is false where neither list
// exists on this PC (then nothing is listed, and nothing guessed).
struct Registered {
    QStringList programs;
    bool known = false;
};
Registered registered();

// An app in the notification area, by its index in the list of apps, and the
// programs of it that run now (normal paths, what showHiddenWindow looks
// among).
struct TrayApp {
    std::size_t app = 0;
    QStringList programs;
    // True when a running process of this app owns a hidden main window
    // (including Qt 5/6 hidden windows such as WeChat 4.x's Qt51514QWindowIcon),
    // distinguishing apps closed to the tray from background tray-only helpers
    // like Chrome background mode or OneDrive (GitHub #859).
    bool hasHiddenMainWindow = false;

    friend bool operator==(const TrayApp&, const TrayApp&) = default;
};

// The apps of `apps` that are in the notification area now, running, and have
// no window in `windows` (a window row's program stands for its app too), in
// the list's order. Win顺's own program is left out. A scan takes a snapshot
// of every process (some 7 ms with 300 of them, 10 ms in all): ask it off the
// GUI thread. Safe from any thread.
std::vector<TrayApp> running(const AppList& apps, const SearchResults& windows);

// What is known of a top-level window without asking it anything.
struct WindowFacts {
    quintptr handle = 0;
    quint32 style = 0; // GWL_STYLE
    quint32 exStyle = 0; // GWL_EXSTYLE
    int width = 0; // as it would be shown, hidden or not
    int height = 0;
    bool visible = false;
    bool owned = false; // has an owner window
    QString title;
    QString className;
};

// Qt 5/6 QWidget windows hidden to the tray via QWidget::hide() clear Qt's
// internal WA_WState_Visible / WA_Mapped state; forcing them visible from
// outside with Win32 ShowWindowAsync paints a frozen window that drops input
// (GitHub #774).
bool isQtWindowClass(const QString& className);

// Whether an Explorer notification-area button's tooltip (`iconName`) belongs
// to one of `candidates` (app display name or executable stem).
bool trayIconNameMatches(const QString& iconName, const QStringList& candidates);

// Whether `windows` includes a hidden main window (captioned, resizable,
// non-tool, >= 300x200), including Qt 5/6 hidden windows (GitHub #859).
bool hasHiddenMainWindow(const std::vector<WindowFacts>& windows);

// The main window a program hid when it went to the tray, among its windows,
// by index: one that is not shown, has no owner, a caption, a frame to resize
// it by, a title and some size, is no tool window, and is not a Qt hidden
// window (which must be restored through its tray icon, not ShowWindowAsync).
// The largest of such.
std::optional<std::size_t> hiddenMainWindow(const std::vector<WindowFacts>& windows);

// Restores a tray-resident app: first tries invoking its notification-area
// icon via UI Automation (so Qt apps like WeChat 4.x restore their own window
// state cleanly, #774); falls back to ShowWindowAsync only for non-Qt hidden
// main windows. False when neither applies, so that the app is started instead.
bool showHiddenWindow(const QStringList& programs, const QString& appName = {});

} // namespace ws::tray
