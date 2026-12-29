pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// A toolbar button's floating controls. The row next to the selection opens
// towards it, the other away from it, unless the screen edge gets in the way.
Item {
    id: popup

    required property Item area
    required property bool nearSelection
    property bool opensDown: true // the toolbar lies below the selection
    property bool allowed: true // off: closed, and stays so
    property real dpr: 1
    property bool interacting: false
    property bool centered: false
    signal wheeled(int delta)

    property Item owner: null
    readonly property int gap: 8 // off the button: past the toolbar's card, and a little
    readonly property int margin: 4 // off the window's edge

    function snap(v) { return Math.round(v * dpr) / dpr }

    function show(button) {
        resting.stop()
        leaving.stop()
        if (!allowed)
            return
        owner = button
        // Placed as it is opened: the toolbar stays where it is meanwhile.
        const at = button.mapToItem(area, 0, 0)
        const above = at.y - gap - height
        const below = at.y + button.height + gap
        const up = nearSelection === opensDown
        const fits = (y) => y >= margin && y + height <= area.height - margin
        const left = centered ? at.x + (button.width - width) / 2 : at.x - 4
        x = snap(Math.max(margin, Math.min(left, area.width - width - margin)))
        y = snap(fits(up ? above : below) || !fits(up ? below : above) ? (up ? above : below) : (up ? below : above))
    }
    function dismiss() {
        resting.stop()
        leaving.stop()
        owner = null
    }
    // The pointer on a button: its list after a moment. So too with another's
    // open: on the way into a list the pointer crosses the buttons beside its own.
    function restOn(button) {
        if (owner === button) {
            leaving.stop()
            return
        }
        resting.button = button
        resting.restart()
    }
    function letGo(button) {
        if (resting.button === button)
            resting.stop()
        if (owner === button && !within.hovered)
            leaving.restart()
    }
    function forget(button) { // the toolbar made anew
        if (resting.button === button) {
            resting.stop()
            resting.button = null
        }
        if (owner === button)
            owner = null
    }
    onAllowedChanged: if (!allowed) dismiss()
    onInteractingChanged: {
        if (interacting)
            leaving.stop()
        else if (owner && !within.hovered)
            leaving.restart()
    }

    visible: owner !== null

    Timer {
        id: resting
        property Item button: null
        interval: 200 // just before a tip would come
        onTriggered: if (button !== null) popup.show(button)
    }
    Timer {
        id: leaving
        interval: 250 // long enough to cross from the button to the list
        onTriggered: popup.owner = null // this list only: another button's may be on its way
    }
    HoverHandler {
        id: within
        onHoveredChanged: {
            if (hovered) {
                resting.stop()
                leaving.stop()
            } else if (!popup.interacting) {
                leaving.restart()
            }
        }
    }

    Hook { // the style's floating panel (Theme.menuFrame)
        anchors.fill: parent
        part: Theme.menuFrame
        extra: ({ floating: true })
        dpr: popup.dpr
    }
    MouseArea { // nothing here reaches the picture beneath
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.ArrowCursor
        onWheel: (wheel) => {
            wheel.accepted = true
            popup.wheeled(wheel.angleDelta.y)
        }
    }
}
