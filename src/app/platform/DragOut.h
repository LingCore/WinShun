#pragma once

#include <QImage>
#include <QPoint>
#include <QStringList>

#include <windows.h>
#include <objidl.h>
#include <wrl/client.h>

// Dragging search results out of Win顺: into a chat (WeChat), a folder in
// Explorer, a mail, any program that takes files. Win顺 runs elevated and the
// programs it drops into do not; that works: OLE calls down into the target,
// and the target's calls back into the data object are let through (measured
// 2026-10-11, OLE targets and WM_DROPFILES ones alike).
namespace ws::dragout {

// What a drop target gets: the shell's own data object for the items, as
// Explorer hands them out (their ID lists, CF_HDROP, file names), so whatever
// takes files from Explorer takes them from here. Items of different folders
// may go together, as a search's results do. It prefers a copy (Preferred
// DropEffect). Null when none of the paths names an item.
Microsoft::WRL::ComPtr<IDataObject> dataObject(const QStringList& paths);

// The files by name only (CF_HDROP, preferring a copy), as Explorer's paste,
// chats and Office read them: no text and no URL, which some programs (WPS)
// would paste instead of the file, and no shell lookup, which can hang on a
// network path that went away. For the clipboard (shell::copyFiles); `cut`:
// preferring a move, as files cut in Explorer (shell::cutFiles).
Microsoft::WRL::ComPtr<IDataObject> fileNamesObject(const QStringList& paths, bool cut = false);

enum class Outcome { Dropped, Cancelled, Failed };

// The mouse button a drag goes on with: the left one, or the right one, on
// whose release Explorer asks what to do (copy, move, a shortcut, an
// archive's "extract here"; GitHub #338).
enum class Button { Left, Right };

// What a drop may do: copy, or link unless `allowLink` is false. Never move
// with the left button: dropped on a folder of the same disk, Explorer would
// move the user's file away. A right drag may: the target asks first.
DWORD allowedEffects(Button button, bool allowLink);

// Drags the items until the button held now is let go (the right one when it
// alone is down, else the left): a modal loop on the calling thread, which
// pumps its messages meanwhile (the GUI thread, with the button down), then
// posts `source` the button's release, which the loop took from Qt. Set
// allowLink to false for temporary exports: a shortcut would break when the
// export is removed.
//
// `picture` (device pixels) is what follows the pointer, its `hotspot` under
// the pointer's tip: in a window of its own, nearly solid (the shell's drag
// image is see-through, and with none it shows a stand-in: the first item's
// small icon in a dark square, which is what a drag without one still gets).
Outcome drag(const QStringList& paths, HWND source, bool allowLink = true, const QImage& picture = {},
             QPoint hotspot = {});

// Whether drag() is in its loop now (on the GUI thread, which goes on with
// its timers and posted events meanwhile).
bool inProgress();

} // namespace ws::dragout
