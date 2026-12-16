#pragma once

#include <QStringList>

namespace ws::preview {

// Renders representative host-rendered plugin UI windows (settings form and
// split tool workspace) to <folder> for visual inspection across all 4 styles,
// light/dark modes and DPI scales.
int runPluginUi(const QStringList& args);

} // namespace ws::preview
