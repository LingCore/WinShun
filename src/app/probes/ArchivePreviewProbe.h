#pragma once
class QQmlEngine;
class QDir;
class QString;
namespace ws::preview {
// --preview-results <dir> --archive-preview [--fixtures <tests/fixtures/archives>]
// [--english | --russian] [--dark] [--scale 1.5] [--style tactile] [--narrow | --width <logical px>]:
// the preview of archives (GitHub #739), on the off-screen platform.
// --archive-preview --file <demo zip> renders the list and its first PDF on a hidden native window.
// --design-preview <plugin.json> [--file <real drawing>] shares the window and ZIP fixtures.
bool checkArchivePreview(QQmlEngine* engine, const QDir& output, const QString& fixtures, bool narrow, int width,
    const QString& designManifest, const QString& sample);
}
