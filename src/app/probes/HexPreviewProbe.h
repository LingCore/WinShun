#pragma once

class QDir;
class QQmlEngine;

namespace ws::preview {

// --preview-results <dir> --hex-preview [--english | --russian | --traditional] [--dark] [--scale 1.5] [--size roomy] [--narrow | --width N] [--style fluent|brand|tactile|liquid] [--renderer d3d11]:
// verifies read-only hex preview for .bin firmware images, all-0xFF flash dumps,
// Facts <-> Hex toggle on non-.bin binary files (back and forth: the side just
// shown is kept and comes back without reading the file again; each toggle's
// time is logged as "HexPreviewProbe: <what> toggle took N ms"), empty .bin
// handling, narrow 8-byte auto-reflow, selection/copy/scroll, non-locking reads,
// and layout geometry.
bool checkHexPreview(QQmlEngine* engine, const QDir& output, bool narrow, int width);

} // namespace ws::preview
