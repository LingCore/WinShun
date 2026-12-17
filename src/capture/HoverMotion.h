#pragma once

// Smooth, velocity-aware transition and anti-flicker for the screen capture's
// hover outline (CaptureOverlay.qml, GitHub #761).
//
// Moving across dense UI hits many transient elements of wildly different sizes
// plus narrow gaps that reveal the enclosing window. To stay calm during fast
// sweeps yet feel instantaneous when landing on a target:
//   1. Parent-container expansions (`isContainerExpansion`) always hold briefly
//      (`holdSecondsFor`) so crossing a gap between elements never flashes the
//      whole window.
//   2. Pointer velocity, rapid element-hopping, and dramatic area jumps hold
//      transient elements during transit (`transitHoldSecondsFor` /
//      `jumpHoldSecondsFor`), resetting dwell on each passed-over element so
//      fast sweeps never strobe big-small-big-small across intermediate UI.
//   3. The moment the pointer brakes sharply or rests for ~24 ms
//      (`stillLandSecondsFor`), any held transit target commits immediately for
//      one direct, confident glide straight to the landing target.
//   4. Each of the four edges (left, top, right, bottom) tracks the committed
//      rect with an exact frame-rate-independent critically damped spring
//      (zero overshoot, C1-continuous retargeting), using a brisker magnetic
//      spring for similar-size siblings and a calmer spring for dramatic size
//      jumps, snapping to exact physical pixels once settled.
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
    // Spring angular frequency (rad/s) for similar-size sibling moves (95% ~ 4.74 / omega):
    //   Fast (60): ~79 ms   | Normal (46): ~103 ms  | Slow (32): ~148 ms
    static constexpr double omegaFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 60.0;
        case HoverSpeed::Normal: return 46.0;
        case HoverSpeed::Slow: return 32.0;
        case HoverSpeed::Off: return 0.0;
        }
        return 46.0;
    }

    // Calmer spring for dramatic area jumps (>= 2.2x) so the full-screen dim mask
    // breathes smoothly without dragging:
    //   Fast (50): ~95 ms   | Normal (38): ~125 ms  | Slow (26): ~182 ms
    static constexpr double jumpOmegaFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 50.0;
        case HoverSpeed::Normal: return 38.0;
        case HoverSpeed::Slow: return 26.0;
        case HoverSpeed::Off: return 0.0;
        }
        return 38.0;
    }

    // How long a sudden parent-container jump waits while barely moving across a gap.
    static constexpr double holdSecondsFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 0.065;
        case HoverSpeed::Normal: return 0.085;
        case HoverSpeed::Slow: return 0.110;
        case HoverSpeed::Off: return 0.0;
        }
        return 0.085;
    }

    // How long a moving pointer holds transient elements (during fast cruise) or
    // parent-container gaps (while browsing across margins between items).
    // Braking or stopping commits immediately so there is no landing lag.
    static constexpr double cruiseHoldSecondsFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 0.190;
        case HoverSpeed::Normal: return 0.260;
        case HoverSpeed::Slow: return 0.340;
        case HoverSpeed::Off: return 0.0;
        }
        return 0.260;
    }

    // How long medium-speed rapid-hopping or dramatic size jumps hold before committing.
    static constexpr double transitHoldSecondsFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 0.065;
        case HoverSpeed::Normal: return 0.095;
        case HoverSpeed::Slow: return 0.130;
        case HoverSpeed::Off: return 0.0;
        }
        return 0.095;
    }

    // Pointer stillness duration that signals the user has stopped on a target.
    static constexpr double stillLandSecondsFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 0.018;
        case HoverSpeed::Normal: return 0.024;
        case HoverSpeed::Slow: return 0.032;
        case HoverSpeed::Off: return 0.0;
        }
        return 0.024;
    }

    // Dead-stop stillness duration when intentionally stopping on an enclosing container/window.
    static constexpr double containerLandSecondsFor(HoverSpeed speed) noexcept
    {
        switch (speed) {
        case HoverSpeed::Fast: return 0.030;
        case HoverSpeed::Normal: return 0.042;
        case HoverSpeed::Slow: return 0.055;
        case HoverSpeed::Off: return 0.0;
        }
        return 0.042;
    }

    // Pointer speed thresholds in logical px/s.
    static constexpr double kTransitSpeed = 420.0;
    static constexpr double kHopSpeed = 200.0;
    static constexpr double kJumpSpeed = 190.0;
    static constexpr double kLandSpeed = 140.0;
    static constexpr double kContainerMoveSpeed = 80.0;
    static constexpr double kBrakePeakSpeed = 420.0;
    static constexpr double kBrakeCeiling = 260.0;
    static constexpr double kBrakeRatio = 0.35;
    static constexpr double kHopWindowSec = 0.150;
    static constexpr double kAreaJumpRatio = 2.2;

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

    static double areaRatio(const QRect& a, const QRect& b) noexcept
    {
        if (a.isEmpty() || b.isEmpty())
            return 1.0;
        const double aa = std::max(1.0, double(a.width()) * double(a.height()));
        const double ab = std::max(1.0, double(b.width()) * double(b.height()));
        return aa >= ab ? (aa / ab) : (ab / aa);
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

    // Feed a new pointer velocity sample (logical px/s) and elapsed time since
    // the previous pointer move. Resets stillness and immediately commits a held
    // transit target if the pointer just braked onto it.
    bool notePointerMove(double logicalPxPerSec, double dtSeconds = 0.0) noexcept
    {
        if (!active() && dtSeconds > 0.0 && std::isfinite(dtSeconds))
            m_clockSec += std::min(dtSeconds, 1.0);
        const double v = std::isfinite(logicalPxPerSec) ? std::clamp(logicalPxPerSec, 0.0, 20000.0) : 0.0;
        m_pointerSpeed = v;
        if (dtSeconds > 0.0 && std::isfinite(dtSeconds))
            m_peakSpeed = std::max(m_peakSpeed * std::exp(-std::min(dtSeconds, 1.0) / 0.12), v);
        else
            m_peakSpeed = std::max(m_peakSpeed, v);
        m_stillTime = 0.0;
        if (m_holding && m_holdReason == HoldReason::Transit && isBraking())
            return commitPending();
        return false;
    }

    // Convenience for callers/tests setting current speed directly without dt.
    bool setPointerSpeed(double logicalPxPerSec) noexcept
    {
        return notePointerMove(logicalPxPerSec, 0.0);
    }

    bool reset() noexcept
    {
        const bool was = !m_current.isEmpty() || !m_committed.isEmpty() || m_holding || m_moving;
        m_current = {};
        m_committed = {};
        m_pending = {};
        m_lastTarget = {};
        m_edge = {};
        m_holding = false;
        m_holdReason = HoldReason::None;
        m_holdElapsed = 0.0;
        m_holdLimit = 0.0;
        m_pointerSpeed = 0.0;
        m_peakSpeed = 0.0;
        m_stillTime = 0.0;
        m_clockSec = 0.0;
        m_hopTimes = {};
        m_hopCount = 0;
        m_commitOmega = 0.0;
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

    // Feed a new logical hover rect (physical pixels). `immediate` skips all
    // holds (wheel level change, Tab windows-only toggle, initial pick).
    // Returns true if current(), committed() or active() changed.
    bool setTarget(const QRect& target, bool immediate = false) noexcept
    {
        if (target.isEmpty())
            return reset();
        if (m_speed == HoverSpeed::Off || m_committed.isEmpty())
            return snapTo(target);
        const bool container = isContainerExpansion(m_committed, target);
        if (target != m_lastTarget) {
            m_lastTarget = target;
            if (!container)
                recordHop();
        }
        if (target == m_committed) {
            const bool hadHold = std::exchange(m_holding, false);
            m_holdReason = HoldReason::None;
            m_pending = {};
            m_holdElapsed = 0.0;
            m_holdLimit = 0.0;
            return hadHold;
        }
        if (!immediate) {
            const double ratio = areaRatio(m_committed, target);
            const bool rapidHop = recentHops() >= 2 && m_pointerSpeed >= kHopSpeed;
            const bool braking = isBraking();
            double limit = 0.0;
            HoldReason reason = HoldReason::None;
            if (container) {
                limit = m_pointerSpeed >= kContainerMoveSpeed ? cruiseHoldSecondsFor(m_speed) : holdSecondsFor(m_speed);
                reason = HoldReason::Container;
            } else if (!braking && m_pointerSpeed >= kTransitSpeed) {
                limit = cruiseHoldSecondsFor(m_speed);
                reason = HoldReason::Transit;
            } else if (!braking && (rapidHop || (ratio >= kAreaJumpRatio && m_pointerSpeed >= kJumpSpeed))) {
                limit = transitHoldSecondsFor(m_speed);
                reason = HoldReason::Transit;
            }
            if (limit > 0.0) {
                const bool changed = !m_holding || m_pending != target || m_holdReason != reason;
                if (changed || reason == HoldReason::Transit)
                    m_holdElapsed = 0.0; // reset dwell on every new target or transit pass-over
                m_holding = true;
                m_holdReason = reason;
                m_holdLimit = limit;
                m_pending = target;
                return changed;
            }
        }
        m_holding = false;
        m_holdReason = HoldReason::None;
        m_pending = {};
        m_holdElapsed = 0.0;
        m_holdLimit = 0.0;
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
        m_clockSec += dtSeconds;
        m_stillTime += dtSeconds;
        if (m_pointerSpeed > 0.0) {
            m_pointerSpeed *= std::exp(-dtSeconds / 0.025);
            if (m_pointerSpeed < 1.0)
                m_pointerSpeed = 0.0;
        }
        if (m_peakSpeed > 0.0) {
            m_peakSpeed *= std::exp(-dtSeconds / 0.12);
            if (m_peakSpeed < 1.0)
                m_peakSpeed = 0.0;
        }
        if (m_holding) {
            const bool landed = (m_holdReason == HoldReason::Transit
                    && (m_stillTime >= stillLandSecondsFor(m_speed) || isBraking()))
                || (m_holdReason == HoldReason::Container
                    && m_stillTime >= containerLandSecondsFor(m_speed));
            const double limit = m_holdLimit > 0.0 ? m_holdLimit : holdSecondsFor(m_speed);
            const double need = landed ? 0.0 : std::max(0.0, limit - m_holdElapsed);
            if (remaining < need) {
                m_holdElapsed += remaining;
                remaining = 0.0;
            } else {
                remaining -= need;
                changed = commitPending() || changed;
            }
        }
        if (m_moving && remaining > 0.0) {
            const double omega = m_commitOmega > 0.0 ? m_commitOmega : omegaFor(m_speed);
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
    enum class HoldReason : unsigned char { None, Container, Transit };

    static constexpr double kStopPixels = 0.6;
    static constexpr double kStopVelocity = 16.0;

    bool isBraking() const noexcept
    {
        return m_pointerSpeed < kLandSpeed
            || (m_peakSpeed >= kBrakePeakSpeed && m_pointerSpeed < m_peakSpeed * kBrakeRatio
                && m_pointerSpeed < kBrakeCeiling);
    }

    void recordHop() noexcept
    {
        std::size_t keep = 0;
        for (std::size_t i = 0; i < m_hopCount; ++i) {
            if (m_clockSec - m_hopTimes[i] <= kHopWindowSec)
                m_hopTimes[keep++] = m_hopTimes[i];
        }
        if (keep == m_hopTimes.size()) {
            for (std::size_t i = 1; i < keep; ++i)
                m_hopTimes[i - 1] = m_hopTimes[i];
            keep = m_hopTimes.size() - 1;
        }
        m_hopTimes[keep++] = m_clockSec;
        m_hopCount = keep;
    }

    std::size_t recentHops() const noexcept
    {
        std::size_t count = 0;
        for (std::size_t i = 0; i < m_hopCount; ++i) {
            if (m_clockSec - m_hopTimes[i] <= kHopWindowSec)
                ++count;
        }
        return count;
    }

    bool commitPending() noexcept
    {
        const QRect pending = std::exchange(m_pending, {});
        m_holding = false;
        m_holdReason = HoldReason::None;
        m_holdElapsed = 0.0;
        m_holdLimit = 0.0;
        return commit(pending);
    }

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
        m_lastTarget = target;
        m_pending = {};
        m_holding = false;
        m_holdReason = HoldReason::None;
        m_holdElapsed = 0.0;
        m_holdLimit = 0.0;
        m_commitOmega = omegaFor(m_speed);
        m_moving = false;
        return was;
    }

    bool commit(const QRect& target) noexcept
    {
        const bool was = m_committed != target || !m_moving;
        const QRect from = m_current.isEmpty() ? m_committed : m_current;
        m_commitOmega = areaRatio(from, target) >= kAreaJumpRatio ? jumpOmegaFor(m_speed) : omegaFor(m_speed);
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
    QRect m_lastTarget;
    QRect m_pending;
    bool m_holding = false;
    HoldReason m_holdReason = HoldReason::None;
    double m_holdElapsed = 0.0;
    double m_holdLimit = 0.0;
    double m_pointerSpeed = 0.0; // smoothed logical px/s
    double m_peakSpeed = 0.0; // decaying recent peak speed for brake detection
    double m_stillTime = 0.0; // seconds since last pointer movement
    double m_clockSec = 0.0; // monotonic logical clock for rapid-hop window
    std::array<double, 6> m_hopTimes {};
    std::size_t m_hopCount = 0;
    double m_commitOmega = 0.0;
    bool m_moving = false;
};

} // namespace ws::capture
