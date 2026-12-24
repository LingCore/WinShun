import QtQuick
import WinShun

// Windows 11 style overlay scroll bar: a thin line that wakes up while
// scrolling and widens when the mouse comes near. Drag the thumb to scroll;
// click the track to move a page.
Item {
    id: bar

    required property Flickable flickable
    // Prominent mode (used by multi-page PDF preview): wider resting thumb,
    // always clearly visible track, and clicking the track jumps directly there.
    property bool prominent: false

    readonly property bool expanded: area.containsMouse || area.pressed || collapseDelay.running
    readonly property bool scrolling: scrollHold.running
    readonly property bool pressed: area.pressed
    readonly property real minY: flickable.originY - flickable.topMargin
    readonly property real maxY: flickable.originY + flickable.contentHeight + flickable.bottomMargin - flickable.height
    readonly property bool scrollable: flickable.height > 0 && flickable.contentHeight > 0 && maxY > minY + 0.5
    readonly property real position: maxY > minY ? Math.max(0, Math.min(1, (flickable.contentY - minY) / (maxY - minY))) : 0

    // Baseline of the last observed relative scroll offset and range so
    // initial layout, originY shifts or model-reset jumps to an edge do not flash the bar.
    property real lastOffset: NaN
    property real lastExtent: NaN

    // A size in logical pixels as whole device pixels (3 is 4.5 at 150 %).
    property real dpr: 0 // the window's, passed by a host that has it (GitHub #111)
    // Screen.* only when no host passed it: a default binding to it would make a
    // Screen object even where the host's value replaces it.
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio
    function pixels(v) { return Math.max(1, Math.round(v * bar.pixelRatio)) / bar.pixelRatio }

    function scrollTo(fraction) {
        flickable.cancelFlick()
        flickable.contentY = minY + Math.max(0, Math.min(1, fraction)) * (maxY - minY)
    }

    function page(direction) {
        flickable.cancelFlick()
        flickable.contentY = Math.max(minY, Math.min(maxY, flickable.contentY + direction * flickable.height))
    }

    implicitWidth: prominent ? 18 : 14
    visible: scrollable

    function syncBaseline() {
        if (!bar.visible || !bar.scrollable) {
            scrollHold.stop()
            lastOffset = NaN
            lastExtent = NaN
            return
        }
        lastOffset = bar.flickable.contentY - bar.minY
        lastExtent = bar.maxY - bar.minY
    }

    Component.onCompleted: syncBaseline()
    onVisibleChanged: syncBaseline()
    onScrollableChanged: {
        if (!scrollable)
            syncBaseline()
        else if (isNaN(lastOffset))
            syncBaseline()
    }
    onFlickableChanged: {
        scrollHold.stop()
        lastOffset = NaN
        lastExtent = NaN
        syncBaseline()
    }

    Connections {
        target: bar.flickable
        function onContentYChanged() {
            const offset = bar.flickable.contentY - bar.minY
            const extent = bar.maxY - bar.minY
            if (!bar.visible || !bar.scrollable) {
                bar.lastOffset = offset
                bar.lastExtent = extent
                scrollHold.stop()
                return
            }
            if (isNaN(bar.lastOffset)) {
                bar.lastOffset = offset
                bar.lastExtent = extent
                return
            }
            const moved = Math.abs(offset - bar.lastOffset) >= 1
            const atEdge = Math.abs(offset) < 1 || Math.abs(offset - extent) < 1
            const resetToEdge = atEdge && Math.abs(extent - bar.lastExtent) > 1
            bar.lastOffset = offset
            bar.lastExtent = extent
            if (moved && !resetToEdge)
                scrollHold.restart()
        }
    }

    Timer { // stay wide for a moment after the mouse leaves, as Windows does
        id: collapseDelay
        interval: 600
    }

    Timer { // stay crisp briefly while the user scrolls with wheel or keys
        id: scrollHold
        interval: 900
    }

    Hook { // the style's track and thumb (Theme.scrollBar)
        id: track
        objectName: "scrollBarTrack"
        anchors.right: parent.right
        anchors.rightMargin: bar.prominent ? bar.pixels(2) : bar.pixels(3)
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 4
        anchors.bottomMargin: 4
        width: bar.prominent
            ? (bar.expanded ? bar.pixels(9) : bar.scrolling ? bar.pixels(7) : bar.pixels(5))
            : (bar.expanded ? bar.pixels(8) : bar.scrolling ? bar.pixels(5) : bar.pixels(3))
        part: Theme.scrollBar
        active: bar.expanded || bar.scrolling || bar.prominent
        hovered: area.overThumb
        pressed: area.pressed
        position: thumb.y - track.y
        extent: thumb.height
        dpr: bar.pixelRatio

        Behavior on width {
            enabled: SystemTheme.animations
            NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
        }
    }

    Item { // where the thumb is (drawn by the part)
        id: thumb
        objectName: "scrollBarThumb"
        anchors.right: track.right
        width: track.width
        height: Math.max(24, track.height * bar.flickable.height / Math.max(1, bar.maxY - bar.minY + bar.flickable.height))
        y: track.y + bar.position * (track.height - height)
    }

    MouseArea {
        id: area

        property real grab: -1 // where in the thumb the drag started; -1 = not dragging
        readonly property bool overThumb: containsMouse && mouseY >= thumb.y && mouseY <= thumb.y + thumb.height

        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true

        onContainsMouseChanged: if (!containsMouse && !pressed) collapseDelay.restart()
        onPressed: (mouse) => {
            if (mouse.y >= thumb.y && mouse.y <= thumb.y + thumb.height) {
                grab = mouse.y - thumb.y
            } else if (bar.prominent && track.height > thumb.height) {
                bar.scrollTo((mouse.y - thumb.height / 2 - track.y) / (track.height - thumb.height))
                grab = thumb.height / 2
            } else {
                bar.page(mouse.y < thumb.y ? -1 : 1)
            }
        }
        onPositionChanged: (mouse) => {
            if (pressed && grab >= 0 && track.height > thumb.height)
                bar.scrollTo((mouse.y - grab - track.y) / (track.height - thumb.height))
        }
        onReleased: {
            grab = -1
            if (!containsMouse)
                collapseDelay.restart()
        }
    }
}
