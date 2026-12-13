#pragma once

#include "FbxLoader.h"

#include <QString>

namespace ws::models {

// Reads a Wavefront OBJ (with the .mtl files it names) into what the viewer
// draws. Textures are looked for beside the model. Any thread.
LoadResult loadObj(const QString& path);

} // namespace ws::models
