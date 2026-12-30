#pragma once

#include "SavePrefs.h"

#include <QImage>
#include <QString>

#include <windows.h>

namespace ws::capture {

// Native Save As dialog offering PNG, PDF, JPEG, WebP, BMP and TIFF, the type
// list standing at `defaultFormat` (or at what a picture that long fits in).
// `suggestedBaseName` is an optional stem (without extension); when empty, a
// timestamped screenshot name (from `nameFormat`, default WinShun_yyyyMMdd_HHmmss) is generated.
PictureTarget choosePictureSavePath(HWND owner, const QString& title, SaveFormat defaultFormat = SaveFormat::Png,
    const QString& suggestedBaseName = {}, const QString& nameFormat = {}, const QImage& image = {},
    const QString& sourceApp = {});

} // namespace ws::capture
