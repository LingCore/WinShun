import QtQuick
import WinShun

// Seasonal mascot tucked inside a search field: perches with its chest flush on
// the field's bottom edge (paws hooking just over the line) while idle, and
// ducks smoothly behind that exact line (showing only the top of its head /
// horns / antlers) once the user clicks the field or starts typing.
// Purely visual, zero idle repaint.
Item {
    id: root

    property bool allowed: true
    property bool ducked: false
    property real dpr: 1
    property real maxHeight: 46
    // Height of the search field down to its bottom line (where the mascot rests).
    property real fieldHeight: 0
    // X coordinate of the mascot's right edge within this item.
    property real rightEdge: width

    readonly property bool shown: Theme.seasonalActive && allowed && fieldHeight >= 24 && rightEdge > mascotWidth + 6
    readonly property bool isChristmas: Theme.seasonalHoliday === "christmas"
    // Exact aspect ratios of mascot-christmas.png (448x512) and mascot-spring.png (516x512).
    readonly property real aspect: isChristmas ? (448 / 512) : (516 / 512)
    readonly property real mascotHeight: Math.round(Math.min(maxHeight, Math.max(24, fieldHeight * 0.80)))
    readonly property real mascotWidth: Math.round(mascotHeight * aspect)
    // Measured chest line is ~91.9% down both 2K sprites; hooves hang ~8% below to grip the line.
    readonly property real hoofOverhang: Math.round(mascotHeight * 0.09)
    readonly property real peekY: fieldHeight - Math.round(mascotHeight * 0.918)
    // Ducked: only the top ~34-36% (glowing antlers or golden horns + fluffy crown) peeks out.
    readonly property real duckY: fieldHeight - Math.round(mascotHeight * (isChristmas ? 0.34 : 0.36))

    // Clip right on the field's bottom line while ducked; allow the tiny hooves
    // (~3px) to hook cleanly over the line while perched.
    property real overhang: ducked ? 0 : hoofOverhang
    Behavior on overhang {
        enabled: SystemTheme.animations && root.visible && (root.Window.window?.visible ?? false)
        NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
    }

    height: Math.max(0, fieldHeight + overhang)
    visible: shown
    clip: true
    enabled: false
    Accessible.ignored: true

    Image {
        id: mascot
        objectName: "seasonalFieldMascot"
        x: Theme.snap(root.rightEdge - width, root.dpr)
        y: root.ducked ? root.duckY : root.peekY
        width: root.mascotWidth
        height: root.mascotHeight
        source: Theme.seasonalActive ? Theme.seasonalMascotSource : ""
        // PNG sourceSize is physical pixels (docs/pitfalls/ui-qml-and-windows.md).
        sourceSize.width: Math.max(1, Math.round(width * root.dpr))
        sourceSize.height: Math.max(1, Math.round(height * root.dpr))
        asynchronous: true
        mipmap: true
        smooth: true
        cache: true
        opacity: root.ducked ? 0.92 : 0.98
        Accessible.ignored: true

        Behavior on y {
            enabled: SystemTheme.animations && root.visible && (root.Window.window?.visible ?? false)
            NumberAnimation { duration: 280; easing.type: Easing.OutBack; easing.overshoot: 1.05 }
        }
        Behavior on opacity {
            enabled: SystemTheme.animations && root.visible && (root.Window.window?.visible ?? false)
            NumberAnimation { duration: 180 }
        }
    }
}
