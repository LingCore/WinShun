#pragma once

#include "ModelScene.h"

#include <QString>

namespace ws::models {

struct LoadResult {
    ScenePtr scene;
    QString error; // why the file could not be read, when scene is null
};

// Reads a binary or ASCII FBX from `path` (any Unicode path) into what the
// viewer draws: mesh instances with their transforms, materials, textures.
// Y is up whatever the program that saved it calls up. Any thread.
LoadResult loadFbx(const QString& path);

// Reads a model file by its suffix: FBX here, Wavefront OBJ in ObjLoader.
LoadResult loadModel(const QString& path);

} // namespace ws::models
