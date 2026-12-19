pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// What the box being drawn, moved or resized holds to (AnnotationModel.guides):
// a thin line through edges that are level, a little past both boxes, and a
// mark with two ends at each of two boxes that are as wide or as high. The
// accent with a light rim, to be seen on any picture and over the boxes' own
// colour. Sizes are the screen's, whatever the zoom.
Item {
    id: layer

    property var guides: []
    property real sx: 1 // logical px per image px
    property real sy: 1
    property real unitX: 1 // one device pixel, logical px
    property real unitY: 1

    readonly property int past: 8 // of a line, beyond the boxes
    readonly property int off: 10 // a size mark's, from its box
    readonly property int tick: 4 // each side of a mark's line

    function onX(v) { return Math.round(v / unitX) * unitX }
    function onY(v) { return Math.round(v / unitY) * unitY }

    // A guide's bars: its line and, at a size, the two ends across it.
    function bars(guide) {
        const w = Math.max(1, Math.round(1 / unitX)) * unitX // 1 logical px
        const h = Math.max(1, Math.round(1 / unitY)) * unitY
        const reach = guide.size ? 0 : past
        const aside = guide.size ? off : 0
        if (guide.upright) {
            const x = onX(guide.x * sx + aside - w / 2)
            const top = onY(guide.y * sy - reach)
            const bottom = onY((guide.y + guide.length) * sy + reach)
            const line = [Qt.rect(x, top, w, bottom - top)]
            return guide.size ? line.concat([Qt.rect(x - onX(tick), top, 2 * onX(tick) + w, h),
                                             Qt.rect(x - onX(tick), bottom - h, 2 * onX(tick) + w, h)]) : line
        }
        const y = onY(guide.y * sy + aside - h / 2)
        const left = onX(guide.x * sx - reach)
        const right = onX((guide.x + guide.length) * sx + reach)
        const line = [Qt.rect(left, y, right - left, h)]
        return guide.size ? line.concat([Qt.rect(left, y - onY(tick), w, 2 * onY(tick) + h),
                                         Qt.rect(right - w, y - onY(tick), w, 2 * onY(tick) + h)]) : line
    }
    readonly property var allBars: {
        let list = []
        for (const guide of guides)
            list = list.concat(bars(guide))
        return list
    }

    Repeater { // the rims, under every bar
        model: layer.allBars
        delegate: Rectangle {
            required property rect modelData
            x: modelData.x - layer.unitX
            y: modelData.y - layer.unitY
            width: modelData.width + 2 * layer.unitX
            height: modelData.height + 2 * layer.unitY
            color: Qt.rgba(1, 1, 1, 0.55)
        }
    }
    Repeater {
        model: layer.allBars
        delegate: Rectangle {
            required property rect modelData
            x: modelData.x
            y: modelData.y
            width: modelData.width
            height: modelData.height
            color: Theme.accent
        }
    }
}