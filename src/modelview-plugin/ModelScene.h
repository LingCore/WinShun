#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector2D>
#include <QVector3D>

#include <memory>
#include <vector>

namespace ws::models {

struct Vertex {
    QVector3D position;
    QVector3D normal;
    QVector2D uv;
};

struct Material {
    QString name;
    QVector3D baseColor {0.8f, 0.8f, 0.8f};
    float opacity = 1.0f;
    bool doubleSided = false;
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
    int vertices = 0;
    int triangles = 0;
    int materials = 0;
    int textures = 0;
    int animations = 0;
};

// What the viewer draws: every mesh instance with its world transform applied,
// materials and decoded textures, and the bounds the camera fits.
struct ModelScene {
    std::vector<MeshPart> parts;
    std::vector<Material> materials;
    std::vector<QImage> textures;
    QVector3D boundsMin;
    QVector3D boundsMax;
    SceneStats stats;
    QStringList warnings;

    bool empty() const { return parts.empty(); }
    float radius() const;
    QVector3D center() const;
};

using ScenePtr = std::shared_ptr<const ModelScene>;

} // namespace ws::models
