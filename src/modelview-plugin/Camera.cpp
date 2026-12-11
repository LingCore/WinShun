#include "Camera.h"

#include <QtMath>

#include <algorithm>
#include <cmath>

namespace ws::models {

namespace {
constexpr float kOrbitDegreesPerPixel = 0.35f;
constexpr float kZoomPerNotch = 0.15f;

float clampFloat(float value, float low, float high)
{
    return value < low ? low : value > high ? high : value;
}
} // namespace

void Camera::frame(const ModelScene& scene)
{
    m_homeCenter = scene.center();
    m_radius = std::max(scene.radius(), 1e-3f);
    place();
}

void Camera::frame()
{
    place();
}

void Camera::place()
{
    const float half = qDegreesToRadians(kFieldOfView) * 0.5f;
    m_homeDistance = m_radius / std::sin(half) * 1.15f;
    m_center = m_homeCenter;
    m_yaw = 35.0f;
    m_pitch = 25.0f;
    m_distance = m_homeDistance;
}

void Camera::orbit(float dxPixels, float dyPixels)
{
    m_yaw -= dxPixels * kOrbitDegreesPerPixel;
    m_pitch = clampFloat(m_pitch + dyPixels * kOrbitDegreesPerPixel, -89.0f, 89.0f);
}

void Camera::pan(float dxPixels, float dyPixels, int viewportWidth, int viewportHeight)
{
    if (viewportWidth <= 0 || viewportHeight <= 0)
        return;
    const QVector3D forward = (m_center - eye()).normalized();
    const QVector3D right = QVector3D::crossProduct(forward, QVector3D(0, 1, 0)).normalized();
    const QVector3D up = QVector3D::crossProduct(right, forward).normalized();
    const float unitsPerPixel
        = 2.0f * m_distance * std::tan(qDegreesToRadians(kFieldOfView) * 0.5f) / float(viewportHeight);
    m_center += (-right * dxPixels + up * dyPixels) * unitsPerPixel;
}

void Camera::zoom(float notches)
{
    m_distance = clampFloat(m_distance * std::exp(-notches * kZoomPerNotch),
        m_radius * 0.01f, m_radius * 1000.0f);
}

QVector3D Camera::eye() const
{
    const float yaw = qDegreesToRadians(m_yaw);
    const float pitch = qDegreesToRadians(m_pitch);
    const QVector3D offset(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw));
    return m_center + offset * m_distance;
}

QMatrix4x4 Camera::view() const
{
    QMatrix4x4 out;
    out.lookAt(eye(), m_center, QVector3D(0, 1, 0));
    return out;
}

QMatrix4x4 Camera::projection(float aspect) const
{
    QMatrix4x4 out;
    const float nearPlane = std::max(m_distance * 0.001f, m_radius * 0.0005f);
    out.perspective(kFieldOfView, aspect > 0 ? aspect : 1.0f, nearPlane, m_distance + m_radius * 10.0f + 1.0f);
    return out;
}

} // namespace ws::models
