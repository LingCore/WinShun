pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The visual bubble of HoverTip, created lazily the first time a tip shows.
Item {
    id: face

    required property HoverTip tip

    // The size it settles at; `width` follows it with an animation.
    readonly property real keysWidth: tip.shownShortcut.length > 0 ? 10 + keys.implicitWidth : 0
    // The label: its one-line width, but no wider than the window leaves (8 px each side, 10 px padding each side); beyond that it wraps.
    readonly property real labelWidth: Math.min(probe.implicitWidth, tip.maxWidth > 0 ? tip.maxWidth : 100000,
        Math.max(40, (tip.parent ? tip.parent.width : 100000) - 16 - 20 - keysWidth))
    readonly property real fullWidth: labelWidth + keysWidth + 20

    parent: tip.detached && tip.detachedPopup ? tip.detachedPopup.contentItem : tip
    x: tip.detached ? 0 : tip.bubbleX
    y: tip.detached ? 0 : tip.bubbleY
    width: box.width
    height: Math.max(label.implicitHeight, keys.implicitHeight) + 12
    opacity: tip.shown ? 1 : 0

    // Glide only between targets; the first placement jumps straight there.
    Behavior on x {
        enabled: tip.shown
        NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
    }
    Behavior on y {
        enabled: tip.shown
        NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
    }
    Behavior on opacity { NumberAnimation { duration: 120 } }

    transform: Translate {
        y: tip.shown ? 0 : 4
        Behavior on y { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
    }

    Text { // the text on one line, only to measure it: wrapping the label does not feed back
        id: probe
        visible: false
        text: tip.shownText
        font.pixelSize: Theme.fontCaption
    }

    Item {
        id: box
        width: face.fullWidth
        height: face.height

        Hook { // the style's box (Theme.menuFrame): body, edge and shadow
            anchors.fill: parent
            lazy: true
            part: Theme.menuFrame
            dpr: tip.dpr
        }

        Behavior on width {
            enabled: tip.shown
            NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
        }

        Row {
            anchors.centerIn: parent
            spacing: 10

            Text {
                id: label
                width: face.labelWidth
                text: tip.shownText
                wrapMode: Text.Wrap
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            Text {
                id: keys
                visible: tip.shownShortcut.length > 0
                text: tip.shownShortcut
                color: Theme.faint
                font.pixelSize: Theme.fontCaption
            }
        }
    }
}
