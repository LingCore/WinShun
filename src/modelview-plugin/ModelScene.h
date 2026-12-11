#pragma once

#include <QImage>
#include <QVector2D>
#include <QVector3D>

#include <memory>
#include <vector>

namespace ws::models {

// Eight floats and no padding: the graphics card's vertex, and compared byte
// for byte when the corners that agree are merged.
struct Vertex {
    QVector3D position;
    QVector3D normal;
    QVector2D uv;
};
static_assert(sizeof(Vertex) == 8 * sizeof(float));

struct Material {
    QVector3D baseColor {0.8f, 0.8f, 0.8f}; // what shows without a texture
    float opacity = 1.0f;
    int texture = -1; // index into ModelScene::textures
};

// A run of indices drawn with one material.
struct Submesh {
    int material = -1;
    quint32 firstIndex = 0;
    quint32 indexCount = 0;
};

struct MeshPart {
    std::vector<Vertex> vertices;
    std::vector<quint32> indices;
    std::vector<Submesh> submeshes;
};

struct SceneStats {
    int meshes = 0;
    int vertices = 0; // as modelling programs count them, not the card's
    int triangles = 0;
    int materials = 0;
    int textures = 0;
    int missingTextures = 0; // named by the file; not found, or not readable
};

// What the viewer draws: every mesh instance with its world transform applied
// (Y up), materials and decoded textures, and the bounds the camera fits.
struct ModelScene {
    std::vector<MeshPart> parts;
    std::vector<Material> materials;
    std::vector<QImage> textures;
    QVector3D boundsMin;
    QVector3D boundsMax;
    SceneStats stats;

    bool empty() const { return parts.empty(); }
    QVector3D center() const { return (boundsMin + boundsMax) * 0.5f; }
    float radius() const { return (boundsMax - boundsMin).length() * 0.5f; }
};

using ScenePtr = std::shared_ptr<const ModelScene>;

} // namespace ws::models
