#pragma once

// Smooth transition and gap anti-flicker for the screen capture's hover
// outline (CaptureOverlay.qml, GitHub #761).
//
// Moving quickly from one small UI element across a narrow gap to another
// briefly hits the enclosing window or panel between them. Without damping,
// the lit area flashes open to the whole window for one frame and snaps back
// to the next element. Here:
//   1. A sudden pointer-driven expansion into a much larger enclosing region
//      is held for a few tens of milliseconds (`kHoldSeconds`); if the pointer
//      reaches another element before that elapses, the enclosing jump never
//      flashes on screen. Wheel steps, Tab ("windows only") and first appearance
//      bypass the hold (`immediate = true`).
//   2. Each of the four edges (left, top, right, bottom) tracks the committed
//      rect with an exact frame-rate-independent critically damped spring
//      (zero overshoot, C1-continuous retargeting), snapping to exact physical
//      pixels once settled so borders stay crisp and the frame animation stops.
//
// Pure math and state machine (no QObject, no timers): driven by CaptureOverlay's
// FrameAnimation and covered directly by tst_capture.

#include <QRect>
#include <QString>
#include <QStringView>

#include <algorithm>
#include <array>
#include <cmath>

namespace ws::capture {

enum class HoverSpeed : int {
    Off = 0,
    Fast = 1,
    Normal = 2,
    Slow = 3,
};

inline HoverSpeed hoverSpeedFromName(QStringView name) noexcept
{
    const QString clean = name.toString().trimmed().toLower();
    if (clean == QStringLiteral("off"))
        return HoverSpeed::Off;
    if (clean == QStringLiteral("fast"))
        return HoverSpeed::Fast;
    if (clean == QStringLiteral("slow"))
        return HoverSpeed::Slow;
    return HoverSpeed::Normal;
}

inline QString hoverSpeedName(HoverSpeed speed)
{
    switch (speed) {
    case HoverSpeed::Off: return QStringLiteral("off");
    case HoverSpeed::Fast: return QStringLiteral("fast");
    case HoverSpeed::Normal: return QStringLiteral("normal");
    case HoverSpeed::Slow: return QStringLiteral("slow");
    }
    return QStringLiteral("normal");
}

class HoverMotion {
public:
    // Spring angular frequency (rad/s): 95% arrival is ~4.74 / omega.
    //   Fast   (56): ~85 ms   | Normal (36): ~132 ms  | Slow (23): ~206 ms
    static constexpr double omegaFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 56.0;
        case HoverSpeed::Normal: return 36.0;
        case HoverSpeed::Slow: return 23.0;
        case HoverSpeed::Off: return 0.0;
        }
        return 36.0;
    }

    // How long a sudden parent-container jump waits while moving across a gap.
    static constexpr double holdSecondsFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 0.035;
        case HoverSpeed::Normal: return 0.050;
        case HoverSpeed::Slow: return 0.065;
        case HoverSpeed::Off: return 0.0;
        }
        return 0.050;
    }

    // True when `to` is a much larger container covering almost all of `from`
    // (the background panel, window or monitor seen in a gap between elements).
    static bool isContainerExpansion(const QRect& from, const QRect& to) noexcept
    {
        if (from.isEmpty() || to.isEmpty() || from == to)
            return false;
        const qint64 fromArea = qint64(from.width()) * from.height();
        const qint64 toArea = qint64(to.width()) * to.height();
        if (toArea < fromArea * 2)
            return false;
        const QRect overlap = from.intersected(to);
        if (overlap.isEmpty())
            return false;
        const qint64 overlapArea = qint64(overlap.width()) * overlap.height();
        return overlapArea * 5 >= fromArea * 4;
    }

    HoverSpeed speed() const noexcept { return m_speed; }

    // Changing to Off snaps immediately to the latest logical target.
    bool setSpeed(HoverSpeed speed) noexcept
    {
        if (m_speed == speed)
            return false;
        m_speed = speed;
        if (m_speed == HoverSpeed::Off)
            return snapToLatest();
        return false;
    }

    bool reset() noexcept
    {
        const bool was = !m_current.isEmpty() || !m_committed.isEmpty() || m_holding || m_moving;
        m_current = {};
        m_committed = {};
        m_pending = {};
        m_edge = {};
        m_holding = false;
        m_holdElapsed = 0.0;
        m_moving = false;
        return was;
    }

    // Snap immediately to the latest target (including any held expansion).
    bool snapToLatest() noexcept
    {
        const QRect goal = m_holding ? m_pending : m_committed;
        if (goal.isEmpty())
            return reset();
        return snapTo(goal);
    }

    // Feed a new logical hover rect (physical pixels). `immediate` skips the
    // expand hold (wheel level change, Tab windows-only toggle, initial pick).
    // Returns true if current(), committed() or active() changed.
    bool setTarget(const QRect& target, bool immediate = false) noexcept
    {
        if (target.isEmpty())
            return reset();
        if (m_speed == HoverSpeed::Off || m_committed.isEmpty())
            return snapTo(target);
        if (target == m_committed) {
            const bool hadHold = std::exchange(m_holding, false);
            m_pending = {};
            m_holdElapsed = 0.0;
            return hadHold;
        }
        if (!immediate && isContainerExpansion(m_committed, target)) {
            const bool changed = !m_holding || m_pending != target;
            if (!m_holding) {
                m_holding = true;
                m_holdElapsed = 0.0;
            }
            m_pending = target;
            return changed;
        }
        m_holding = false;
        m_pending = {};
        m_holdElapsed = 0.0;
        return commit(target);
    }

    // Advance by `dtSeconds` (positive elapsed time since the previous frame).
    // Returns true if current(), committed() or active() changed.
    bool advance(double dtSeconds) noexcept
    {
        if (!active() || !(dtSeconds > 0.0) || !std::isfinite(dtSeconds))
            return false;
        if (m_speed == HoverSpeed::Off)
            return snapToLatest();

        bool changed = false;
        double remaining = dtSeconds;
        if (m_holding) {
            const double limit = holdSecondsFor(m_speed);
            const double need = std::max(0.0, limit - m_holdElapsed);
            if (remaining < need) {
                m_holdElapsed += remaining;
                remaining = 0.0;
            } else {
                remaining -= need;
                const QRect pending = std::exchange(m_pending, {});
                m_holding = false;
                m_holdElapsed = 0.0;
                changed = commit(pending) || changed;
            }
        }
        if (m_moving && remaining > 0.0) {
            const double omega = omegaFor(m_speed);
            const double decay = std::exp(-omega * remaining);
            const std::array<double, 4> goal = edgesOf(m_committed);
            bool settled = true;
            for (std::size_t i = 0; i < 4; ++i) {
                const double d = m_edge[i].pos - goal[i];
                const double v = m_edge[i].vel;
                const double c = v + omega * d;
                const double nextD = (d + c * remaining) * decay;
                const double nextV = (v - omega * c * remaining) * decay;
                m_edge[i].pos = goal[i] + nextD;
                m_edge[i].vel = nextV;
                if (std::abs(nextD) >= kStopPixels || std::abs(nextV) >= kStopVelocity)
                    settled = false;
            }
            if (settled) {
                for (std::size_t i = 0; i < 4; ++i) {
                    m_edge[i].pos = goal[i];
                    m_edge[i].vel = 0.0;
                }
                m_moving = false;
                changed = (std::exchange(m_current, m_committed) != m_committed) || true;
            } else {
                const QRect next = roundedCurrent();
                if (next != m_current) {
                    m_current = next;
                    changed = true;
                }
            }
        }
        return changed;
    }

    QRect current() const noexcept { return m_current; }
    QRect committed() const noexcept { return m_committed; }
    bool holding() const noexcept { return m_holding; }
    bool active() const noexcept { return m_holding || m_moving; }

private:
    struct Edge {
        double pos = 0.0;
        double vel = 0.0;
    };

    static constexpr double kStopPixels = 0.45;
    static constexpr double kStopVelocity = 1.0;

    static std::array<double, 4> edgesOf(const QRect& r) noexcept
    {
        return {double(r.x()), double(r.y()), double(r.x() + r.width()), double(r.y() + r.height())};
    }

    QRect roundedCurrent() const noexcept
    {
        const int left = int(std::lround(m_edge[0].pos));
        const int top = int(std::lround(m_edge[1].pos));
        const int right = int(std::lround(m_edge[2].pos));
        const int bottom = int(std::lround(m_edge[3].pos));
        return QRect(left, top, std::max(1, right - left), std::max(1, bottom - top));
    }

    bool snapTo(const QRect& target) noexcept
    {
        const bool was = m_current != target || m_committed != target || m_holding || m_moving;
        const std::array<double, 4> goal = edgesOf(target);
        for (std::size_t i = 0; i < 4; ++i)
            m_edge[i] = {goal[i], 0.0};
        m_current = target;
        m_committed = target;
        m_pending = {};
        m_holding = false;
        m_holdElapsed = 0.0;
        m_moving = false;
        return was;
    }

    bool commit(const QRect& target) noexcept
    {
        const bool was = m_committed != target || !m_moving;
        m_committed = target;
        const std::array<double, 4> goal = edgesOf(target);
        bool moving = false;
        for (std::size_t i = 0; i < 4; ++i) {
            if (std::abs(m_edge[i].pos - goal[i]) >= kStopPixels || std::abs(m_edge[i].vel) >= kStopVelocity)
                moving = true;
        }
        m_moving = moving;
        if (!moving) {
            for (std::size_t i = 0; i < 4; ++i)
                m_edge[i] = {goal[i], 0.0};
            m_current = target;
        }
        return was;
    }

    HoverSpeed m_speed = HoverSpeed::Normal;
    std::array<Edge, 4> m_edge {}; // left, top, right, bottom (half-open physical pixels)
    QRect m_current;
    QRect m_committed;
    QRect m_pending;
    bool m_holding = false;
    double m_holdElapsed = 0.0;
    bool m_moving = false;
};

} // namespace ws::capture
