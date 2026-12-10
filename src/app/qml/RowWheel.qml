import QtQuick
import WinShun

// The wheel over a row that scrolls sideways. A Flickable follows only the
// direction the wheel gives, and a mouse's goes up and down: without this the
// chips past the edge are out of the mouse's reach (GitHub #633). Declared
// inside the Flickable or ListView it turns; a sideways swipe stays its own.
WheelHandler {
    id: wheel

    required property Flickable view
    // Where the row is going: a notch more while it moves goes on from there.
    readonly property NumberAnimation glide: NumberAnimation {
        target: wheel.view
        property: "contentX"
        duration: 120
        easing.type: Easing.OutCubic
    }

    // `by` px further along the row (back when negative), no further than its ends.
    function turn(by: real) {
        const first = view.originX
        const last = first + Math.max(0, view.contentWidth - view.width)
        const from = glide.running ? glide.to : view.contentX
        const to = Math.max(first, Math.min(last, from + by))
        glide.stop()
        if (SystemTheme.animations) {
            glide.to = to
            glide.start()
        } else {
            view.contentX = to
        }
    }

    target: null
    enabled: view.contentWidth > view.width
    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
    onWheel: (event) => turn(-event.angleDelta.y / 2) // a notch: 60 px
}
