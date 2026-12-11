#pragma once

#include "Camera.h"
#include "ModelScene.h"

#include <QColor>
#include <QImage>
#include <QSize>
#include <QString>

#include <memory>

namespace ws::models {

// What the viewer draws besides the model itself. Colours come from the
// theme; grid and axes are drawn in the model's own world space.
struct RenderOptions {
    QColor background {32, 32, 32};
    bool grid = true;
    bool axes = true;
    bool textures = true;
    bool wireframe = false;
};

// Draws a scene with Direct3D 11 into a texture and reads it back as a
// QImage, which the viewer uploads with the Qt scene graph (the same way
// video frames reach the screen). Lives on the GUI thread.
class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Renders at `pixels` device pixels; returns an empty image on failure
    // (lastError says why).
    QImage render(const ScenePtr& scene, const Camera& camera, const QSize& pixels, const RenderOptions& options);

    // Drops the device and all GPU data; the next render creates them again.
    void release();

    QString lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace ws::models
