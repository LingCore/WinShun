import QtQuick
import WinShun

// Theme and language change everything in a window at once: its old look,
// over the new one, fades out instead of snapping. Above all of the window.
Image {
    id: look

    required property Item content // what is changed, and pictured before it is

    // Runs `change`, the look before it fading out over what it made.
    function change(change) {
        if (!SystemTheme.animations || !content.Window.window?.visible || fadeOut.running) {
            change()
            return
        }
        content.grabToImage(result => {
            look.source = result.url
            change()
            fadeOut.restart()
        })
    }
    function drop() {
        fadeOut.stop()
        source = "" // the picture's memory
    }

    visible: fadeOut.running
    cache: false
    smooth: true

    NumberAnimation {
        id: fadeOut
        target: look
        property: "opacity"
        from: 1
        to: 0
        duration: 260
        easing.type: Easing.InOutQuad
        onFinished: look.source = ""
    }
}
