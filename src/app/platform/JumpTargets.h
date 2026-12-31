#pragma once

#include "PathText.h"
#include "Unc.h"

#include <QString>
#include <qt_windows.h>

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

// Where Ctrl+G and the dialog's going by itself take a file dialog
// (DialogJump): which of the file managers' folders, and which one next.
// No windows asked here, so it can be tested as it is.
namespace ws::jumptargets {

// Drive mappings belong to a logon session. Keep a visible letter in the
// same session, but resolve it before crossing into the elevated helper.
inline std::wstring destination(const std::wstring& path, bool elevated,
    const unc::DiskProbe& disk = unc::DiskProbe::windows())
{
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\')
        return path;
    const auto type = disk.driveType(std::wstring_view(path).substr(0, 3));
    if (type == DRIVE_NO_ROOT_DIR || (elevated && type == DRIVE_REMOTE)) {
        if (auto remote = disk.mappedDrive(path); !remote.empty())
            return remote;
    }
    return path;
}

inline bool same(const std::wstring& a, const std::wstring& b)
{
    return pathtext::sameFolder(QString::fromStdWString(a), QString::fromStdWString(b));
}

// The folders in the order they are gone to: the one in front in the file
// manager window its user was in last (`usedLast`; its path empty: unknown,
// that window is gone, or it shows no folder on disk), then the folders the
// file managers show, front to back. Each once. `path` gives a folder's
// path (a std::wstring) where a folder is more than that.
//
// The window used last is not always the one in front: minimized, Windows
// puts it behind every other window, and in the notification area it is no
// window on the screen at all. Back from a Total Commander put away so, the
// dialog went to an Explorer window's folder, or nowhere (GitHub #561).
template <typename Folder, typename Path = std::identity>
std::vector<Folder> ordered(const Folder& usedLast, const std::vector<Folder>& open, Path path = {})
{
    std::vector<Folder> folders;
    const auto add = [&](const Folder& folder) {
        const std::wstring& added = std::invoke(path, folder);
        if (added.empty())
            return;
        for (const Folder& known : folders) {
            if (same(std::invoke(path, known), added))
                return;
        }
        folders.push_back(folder);
    };
    add(usedLast);
    for (const Folder& folder : open)
        add(folder);
    return folders;
}

// Whether a dialog that is in front now goes to the file manager's folder by
// itself. `first`: it has just come up. `fromManager`: its user has come to
// it from a file manager. `atOpen`: the setting is 打开时, not only on the way
// back. `ownBox`: it takes its folder in a box of its own (pathbox), which
// the program filled in itself — where an archive is about to be extracted,
// an installer's destination. That proposal is left alone as the window comes
// up, also when it came up from a file manager (its right-click menu): a
// folder written over it went unnoticed and was what OK took (GitHub #644).
constexpr bool goesByItself(bool first, bool fromManager, bool atOpen, bool ownBox)
{
    if (first && ownBox)
        return false;
    return fromManager || (first && atOpen);
}

// Whether a newly opened dialog should restore the program's remembered last
// folder when no file manager folder took precedence: only on first open, and
// never over a program's own prefilled folder box (pathbox, GitHub #644).
constexpr bool remembersOnOpen(bool first, bool rememberOn, bool ownBox)
{
    return first && rememberOn && !ownBox;
}

// Where a dialog was last sent, by Ctrl+G or by itself: the folder, and the
// first of the folders then (the one in front in the file manager).
struct Sent {
    std::wstring folder;
    std::wstring front;
};

// Ctrl+G: the first of them. Pressed again while the dialog is still where
// it was last sent (`current`: where it is now, empty when that cannot be
// read, as for an administrator's dialog, which counts as still there), the
// one after that, round and round: the other windows' and tabs' folders, one
// press each (GitHub #553). The first again when it was never sent, when its
// user has taken it elsewhere since, and when another folder is in front in
// the file manager now: that is the one asked for. Empty: none.
inline std::wstring next(const std::vector<std::wstring>& folders, const std::wstring& current, const Sent& last)
{
    if (folders.empty())
        return {};
    if (last.folder.empty() || (!current.empty() && !same(current, last.folder)) || !same(folders.front(), last.front))
        return folders.front();
    for (std::size_t i = 0; i < folders.size(); ++i) {
        if (same(folders[i], last.folder))
            return folders[(i + 1) % folders.size()];
    }
    return folders.front(); // the folder it was sent to is shown nowhere now
}

} // namespace ws::jumptargets
