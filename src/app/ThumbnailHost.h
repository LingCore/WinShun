#pragma once

#include <QImage>
#include <QString>

#include <chrono>
#include <functional>

// Thumbnails a type's handler has to make (Windows' thumbnail cache has none)
// are made in WinShunExtract.exe --thumbnails (ThumbnailProtocol.h), never in
// WinShun: those handlers are other programs' code, and one that crashed took
// WinShun down with it (GitHub #551: Siemens NX's, for its .prt files). A
// handler that crashes now ends that process only: its type gets no more
// thumbnails this run, and the process starts again for the others. One that
// does not come back in time is given up on alike. The process starts with
// the first such thumbnail and ends after a minute without one.
namespace ws::thumbnailhost {

enum class Outcome {
    Made, // `image`, at most the size asked for on its longer side
    None, // its handler made none (or its type has none): known until the file changes
    Refused, // its type's handler crashed or did not come back before, this run: not asked again
    Failed, // no answer for no fault of this file's (the process did not start, went down over another one's, or the caller gave up): ask again later
};

struct Result {
    Outcome outcome = Outcome::Failed;
    QImage image;
};

inline constexpr std::chrono::milliseconds kWait {15'000}; // for a handler to make one

// The thumbnail of the file at `path`, at most `px` pixels on its longer
// side, by its type's handler. Waits for it (not on the GUI thread) unless
// `cancelled` says stop.
Result make(const QString& path, int px, const std::function<bool()>& cancelled = {}, std::chrono::milliseconds wait = kWait);

// Whether a program on this PC makes thumbnails of the type of `path` (a
// thumbnail handler, IThumbnailProvider or the older IExtractImage, is
// registered for its extension as Explorer finds it: the extension, its
// program's type, SystemFileAssociations). Asked once per extension.
bool typeHasHandler(const QString& path);

// Ends the process now (the next thumbnail starts it again); what was being
// made comes back Failed.
void close();

} // namespace ws::thumbnailhost
