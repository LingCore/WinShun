pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The editing window's crop: thick corners and a bar at the middle of each
// side, as crop frames look everywhere, so that the picture is seen to be one
// that can be cropped before the pointer finds its edge (官网 b2455c72: taken
// for missing). Quiet while the picture is whole, the accent once the pointer
// is near or something is cut off. They lie outside the picture where there
// is room, inside its edge where the picture fills the view (a pin, a large
// picture scrolled to its edge). The item is the crop's own rectangle.
Item {
    id: frame

    property real unitX: 1 // one device pixel, logical px
    property real unitY: 1
    property bool marks: true // the corners and bars
    property bool line: false // a line all round, just outside
    property bool active: false // the pointer is near, or the crop is being dragged, or cut already
    property rect view: Qt.rect(0, 0, 0, 0) // what is seen, in this item's coordinates

    readonly property real thickX: Math.max(2, Math.round(3 / unitX)) * unitX
    readonly property real thickY: Math.max(2, Math.round(3 / unitY)) * unitY
    readonly property real armX: Math.round(Math.min(18, width / 4) / unitX) * unitX
    readonly property real armY: Math.round(Math.min(18, height / 4) / unitY) * unitY
    readonly property color ink: active ? Theme.accentFill : Theme.subtext
    // How far out each side's marks begin: their thickness, or nothing without the room (and a pixel for the rim).
    readonly property real outLeft: -view.x >= thickX + unitX ? thickX : 0
    readonly property real outTop: -view.y >= thickY + unitY ? thickY : 0
    readonly property real outRight: view.x + view.width - width >= thickX + unitX ? thickX : 0
    readonly property real outBottom: view.y + view.height - height >= thickY + unitY ? thickY : 0

    readonly property var bars: {
        const left = -outLeft
        const top = -outTop
        const right = width + outRight - thickX
        const bottom = height + outBottom - thickY
        const longX = armX + thickX
        const longY = armY + thickY
        const list = []
        for (const y of [top, bottom]) {
            list.push(Qt.rect(left, y, longX, thickY))
            list.push(Qt.rect(right + thickX - longX, y, longX, thickY))
        }
        for (const x of [left, right]) {
            list.push(Qt.rect(x, top, thickX, longY))
            list.push(Qt.rect(x, bottom + thickY - longY, thickX, longY))
        }
        // The middles, where they stand clear of the corners.
        if (width > 4 * armX) {
            const x = Math.round((width - armX) / 2 / unitX) * unitX
            list.push(Qt.rect(x, top, armX, thickY), Qt.rect(x, bottom, armX, thickY))
        }
        if (height > 4 * armY) {
            const y = Math.round((height - armY) / 2 / unitY) * unitY
            list.push(Qt.rect(left, y, thickX, armY), Qt.rect(right, y, thickX, armY))
        }
        return list
    }

    Item { // four solid edges leave the picture uncovered (#498, #824)
        visible: frame.line
        x: -frame.unitX
        y: -frame.unitY
        width: parent.width + 2 * frame.unitX
        height: parent.height + 2 * frame.unitY

        Rectangle { x: 0; y: 0; width: parent.width; height: frame.unitY; color: Theme.accent }
        Rectangle { x: 0; y: parent.height - frame.unitY; width: parent.width; height: frame.unitY; color: Theme.accent }
        Rectangle { x: 0; y: frame.unitY; width: frame.unitX; height: Math.max(0, parent.height - 2 * frame.unitY); color: Theme.accent }
        Rectangle { x: parent.width - frame.unitX; y: frame.unitY; width: frame.unitX; height: Math.max(0, parent.height - 2 * frame.unitY); color: Theme.accent }
    }

    Repeater { // a rim round them: they may lie on the picture
        model: frame.marks && frame.active ? frame.bars : []
        delegate: Rectangle {
            required property rect modelData
            x: modelData.x - frame.unitX
            y: modelData.y - frame.unitY
            width: modelData.width + 2 * frame.unitX
            height: modelData.height + 2 * frame.unitY
            color: Theme.accentText
        }
    }
    Repeater {
        model: frame.marks ? frame.bars : []
        delegate: Rectangle {
            required property rect modelData
            x: modelData.x
            y: modelData.y
            width: modelData.width
            height: modelData.height
            color: frame.ink
        }
    }
}