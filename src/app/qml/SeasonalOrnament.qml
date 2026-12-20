import QtQuick
import WinShun

// Seasonal top-right hanging ornament (Christmas bow/bauble/bell pendant or
// Spring Festival palace lantern). Hangs cleanly from the window's top edge
// with a one-shot damped sway on window open and zero idle repaint.
Item {
    id: root

    property bool allowed: true
    property real maxHeight: 68
    property real dpr: 1

    readonly property bool shown: Theme.seasonalActive && allowed && maxHeight >= 36
    readonly property bool isChristmas: Theme.seasonalHoliday === "christmas"
    // Exact aspect ratios of ornament-christmas.png (264x512) and ornament-spring.png (216x512).
    readonly property real aspect: isChristmas ? (264 / 512) : (216 / 512)
    readonly property real ornamentHeight: Math.round(Math.max(36, Math.min(72, maxHeight)))
    readonly property real ornamentWidth: Math.round(ornamentHeight * aspect)

    visible: shown
    width: ornamentWidth
    height: ornamentHeight
    enabled: false
    Accessible.ignored: true

    Connections {
        target: root.Window.window
        function onVisibleChanged() {
            if (root.Window.window?.visible && root.shown && SystemTheme.animations)
                sway.restart()
            else {
                sway.stop()
                ornament.rotation = 0
            }
        }
    }

    Image {
        id: ornament
        objectName: "seasonalHangingOrnament"
        anchors.fill: parent
        transformOrigin: Item.Top
        source: Theme.seasonalActive ? Theme.seasonalOrnamentSource : ""
        // Fixed per-DPR physical sourceSize + mipmap avoids re-decoding when the
        // launcher grows from single bar (56px) to expanded results list.
        sourceSize.width: Math.max(1, Math.round(72 * root.aspect * root.dpr))
        sourceSize.height: Math.max(1, Math.round(72 * root.dpr))
        asynchronous: true
        mipmap: true
        smooth: true
        cache: true
        opacity: 0.96
        Accessible.ignored: true

        SequentialAnimation {
            id: sway
            NumberAnimation { target: ornament; property: "rotation"; from: 0; to: 4.5; duration: 220; easing.type: Easing.OutSine }
            NumberAnimation { target: ornament; property: "rotation"; to: -2.8; duration: 300; easing.type: Easing.InOutSine }
            NumberAnimation { target: ornament; property: "rotation"; to: 1.2; duration: 280; easing.type: Easing.InOutSine }
            NumberAnimation { target: ornament; property: "rotation"; to: 0; duration: 260; easing.type: Easing.OutSine }
        }
    }
}
