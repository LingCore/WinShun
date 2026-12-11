#pragma once

#include "ModelScene.h"

#include <QMatrix4x4>
#include <QVector3D>

namespace ws::models {

// An orbit camera around the model: yaw and pitch around the centre, a
// distance along the view direction, and the centre itself moved by panning.
class Camera {
public:
    static constexpr float kFieldOfView = 35.0f; // degrees, vertical

    // Look at the whole model from its front-top-right.
    void frame(const ModelScene& scene);
    void frame();
    void orbit(float dxPixels, float dyPixels);
    void pan(float dxPixels, float dyPixels, int viewportWidth, int viewportHeight);
    void zoom(float notches);

    QVector3D eye() const;
    QVector3D center() const { return m_center; }
    float distance() const { return m_distance; }
    QMatrix4x4 view() const;
    QMatrix4x4 projection(float aspect) const;

private:
    void place();
    QVector3D m_center {0, 0, 0};
    QVector3D m_homeCenter {0, 0, 0};
    float m_radius = 1.0f;
    float m_homeDistance = 4.0f;
    float m_yaw = 35.0f;
    float m_pitch = 25.0f;
    float m_distance = 4.0f;
};

} // namespace ws::models
