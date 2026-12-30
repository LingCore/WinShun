#pragma once

#include "SavePrefs.h"

#include <QImage>
#include <QString>
#include <QStringView>

namespace ws::capture {

// Raw premultiplied pixels for the host's clipboard_add_image handoff (WIMG).
bool writeClipboardImageFile(const QString& path, const QImage& image);

// Picture file extensions that Windows Imaging Component (and Qt PNG) can write
// back reliably without destroying animation frames (.gif) or multi-icon containers (.ico).
// PDF is an export-only document format and is intentionally excluded here;
// so is WebP, whose file may be an animation.
bool isWritableImageExtension(QStringView path);

// Whether `path` ends with ".pdf" (case-insensitive).
bool isPdfExtension(QStringView path);

// Whether `path` is a user-owned, writable-format image file eligible for direct
// save-back (#427): rejects directories, unsupported formats, and WinShun's own
// internal cache/data directories.
bool isWritableSourceFile(const QString& path, const QString& internalDataDir = {});

// Encodes `image` in the format matching `targetPath`'s extension (PNG, JPEG,
// BMP, TIFF, WebP or lossless PDF; unknown extensions fall back to PNG) and replaces
// `targetPath` atomically via a same-directory temp file so the original file
// is never left truncated or corrupted on failure. Returns an empty string on
// success, or a user-facing error message.
QString writeImageFile(const QImage& image, const QString& targetPath, int quality = 0, QByteArrayView prepared = {});

// Same encoders as the writer, without creating a file. Zero keeps the automatic defaults.
QByteArray picturePreview(const QImage& image, SaveFormat format, int quality);

// Shortened display name for menus/pills (e.g. "very-long-name…tail.png").
QString shortFileName(const QString& path, qsizetype maxChars = 28);

} // namespace ws::capture
