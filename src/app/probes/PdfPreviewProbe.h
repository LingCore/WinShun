#pragma once
class QQmlEngine;
class QDir;
namespace ws::preview {
// --preview-results <dir> --pdf-preview [--english | --russian] [--dark] [--scale 1.5]
// [--style tactile] [--narrow | --file <a PDF of one's own>]:
// the pages of a PDF in the preview (GitHub #813), on the off-screen platform:
// a contract, a slide, a book of 3000 pages, a scan, a locked and a damaged
// one. Says how long each took to show, and what the book costs in memory.
// --renderer d3d11: with the graphics card, as the app draws; only on a
// desktop of its own (CreateDesktop), for its window is a real one then.
// Every one of them is marked as downloaded, so that no preview handler of
// this PC gets it.
bool checkPdfPreview(QQmlEngine* engine, const QDir& output, const QString& file, bool narrow);
}
