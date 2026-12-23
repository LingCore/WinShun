#pragma once

#include <QImage>
#include <QString>

#include <functional>

class QObject;

namespace ws::captureplugin {

// 复制为文件 (GitHub #589): a picture on the clipboard as a file, the way
// Explorer's own Copy puts one there, so Ctrl+V in a folder or on the desktop
// makes a file of it, and a chat or a mail takes it as an attachment.

// `path` (a file that is there) on the clipboard. False: Windows would not take it.
bool copyFileToClipboard(const QString& path);

// Copies an existing image file into `folder` (staging it independently of
// cache eviction/deletion) and drops old copies. Empty on failure.
QString stageFileCopy(const QString& sourceFile, const QString& folder);

// A picture with no file of its own (a pin) written as a PNG, named as a saved
// screenshot is, into `folder` (made when missing; the plugin's own, for these
// files alone). The files of earlier days are deleted first: one is of use
// only while it is the clipboard's. The file; empty when it was not written.
QString writePictureCopy(const QImage& image, const QString& folder);

// That, off the GUI thread, then the file put on the clipboard. `done` on the
// GUI thread: the file, empty when it was not written or not taken.
void copyPictureAsFile(QObject* context, const QImage& image, const QString& folder, std::function<void(const QString& file)> done);

// The plain files directly in `folder` last changed more than `olderThanMs`
// ago, deleted; folders and links in it are left alone. How many went.
int dropOldCopies(const QString& folder, qint64 olderThanMs);
inline constexpr qint64 kCopyKeptMs = 24LL * 60 * 60 * 1000; // writePictureCopy's "earlier days"

// Stale raw-picture handoff files (*.wimg, *.wsproj) left in `out/` when an
// earlier capture process or host exited mid-handoff. Files named "<activePid>-*"
// (when activePid != 0), other file types, links, and subfolders are left alone.
int sweepHandoffFiles(const QString& folder, quint64 activePid = 0);

} // namespace ws::captureplugin
