#pragma once

#include <QSize>
#include <QString>

#include <windows.h>

namespace ws::capture {

// Output format preselected in the native Save As dialog (the user can still
// switch to any other listed format in the dialog's type dropdown).
enum class SaveFormat { Png, Pdf, Jpeg, Webp, Bmp, Tiff };

// Native Save As dialog offering PNG, PDF, JPEG, WebP, BMP and TIFF.
// `suggestedBaseName` is an optional stem (without extension); when empty, a
// timestamped screenshot name (from `nameFormat`, default WinShun_yyyyMMdd_HHmmss) is generated.
QString choosePictureSavePath(HWND owner, const QString& title, SaveFormat defaultFormat = SaveFormat::Png,
    const QString& suggestedBaseName = {}, const QString& nameFormat = {}, QSize imageSize = {},
    const QString& sourceApp = {});

} // namespace ws::capture
