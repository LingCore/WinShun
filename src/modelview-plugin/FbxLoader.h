#pragma once

#include "ModelScene.h"

#include <QString>

namespace ws::models {

struct LoadResult {
    ScenePtr scene;
    QString error; // why the file could not be read, when scene is null
    qint64 milliseconds = 0;
};

// Reads a binary or ASCII FBX from `path` (any Unicode path) into what the
// viewer draws: mesh instances with their transforms, materials, textures.
// Runs off the GUI thread; ufbx is not thread-safe across calls to itself,
// so callers use it from one worker at a time (the plugin loads one file at
// a time).
LoadResult loadFbx(const QString& path);

} // namespace ws::models
