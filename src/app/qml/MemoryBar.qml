import QtQuick
import WinShun

// Horizontal stacked breakdown bar (HealthPage): segments are placed on
// cumulative device-pixel boundaries and sliced from one pill-shaped Rectangle
// so they never overflow the container, leave gaps, or distort corner radii
// even when an end segment is zero or narrower than the corner radius.
Rectangle {
    id: bar

    // Each entry: { value: real, color: color } (non-positive values skipped).
    property var entries: []
    required property real dpr

    readonly property real pixelRatio: dpr > 0 ? dpr : 1
    // Floor to whole device pixels so painted content stays strictly inside width.
    readonly property int totalPx: Math.max(0, Math.floor(width * pixelRatio + 1e-6))
    readonly property real barWidth: totalPx / pixelRatio
    readonly property real pillRadius: Theme.pillRadius(height)
    readonly property var segments: {
        const items = entries
        const px = totalPx
        if (!items || items.length === 0 || px <= 0)
            return []
        let sum = 0
        for (let i = 0; i < items.length; ++i) {
            const v = Number(items[i].value)
            if (isFinite(v) && v > 0)
                sum += v
        }
        if (sum <= 0)
            return []
        let acc = 0
        let prevPx = 0
        const out = []
        for (let i = 0; i < items.length; ++i) {
            const v = Number(items[i].value)
            if (!isFinite(v) || v <= 0)
                continue
            acc += v
            const nextPx = Math.min(px, Math.round(px * acc / sum))
            if (nextPx > prevPx) {
                out.push({
                    x: prevPx / pixelRatio,
                    width: (nextPx - prevPx) / pixelRatio,
                    startPx: prevPx,
                    endPx: nextPx,
                    color: items[i].color,
                })
                prevPx = nextPx
            }
        }
        if (out.length > 0 && prevPx < px) {
            const last = out[out.length - 1]
            last.endPx = px
            last.width = (px - last.startPx) / pixelRatio
        }
        return out
    }

    height: 8
    radius: pillRadius
    color: segments.length === 0 ? Theme.controlBorder : "transparent"
    Accessible.ignored: true

    Repeater {
        model: bar.segments.length

        delegate: Item {
            required property int index
            readonly property var seg: bar.segments[index] ?? null
            readonly property bool first: index === 0
            readonly property bool last: index === bar.segments.length - 1
            // Keep 1 px outside the pill's outer edges so rounded-corner
            // antialiasing is not clipped, while internal seams clip cleanly
            // on exact device pixels. The child Rectangle spans [0, barWidth].
            readonly property real padLeft: first ? 1 : 0
            readonly property real padRight: last ? 1 : 0

            visible: seg !== null
            x: seg ? seg.x - padLeft : 0
            y: -1
            width: seg ? seg.width + padLeft + padRight : 0
            height: bar.height + 2
            clip: true

            Rectangle {
                x: parent.seg ? -parent.seg.x + parent.padLeft : 0
                y: 1
                width: bar.barWidth
                height: bar.height
                radius: bar.pillRadius
                color: parent.seg ? parent.seg.color : "transparent"
            }
        }
    }
}
