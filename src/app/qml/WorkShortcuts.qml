pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Illustrate one shortcut at a time. No key listener, shortcut registration
// or simulated input: these are examples for another application.
Rectangle {
    id: strip
    objectName: "workShortcuts"

    required property var examples
    required property real dpr
    property int index: 0
    readonly property var example: examples[index]
    readonly property string description: example.keys.join(" + ") + " → " + example.action

    // Reserve two lines for long translations so cycling can't move the button.
    FontMetrics { id: metrics; font: result.font }
    implicitHeight: Theme.snapUp(Math.max(next.height + 20, Math.ceil(metrics.height) * 2 + 12, result.implicitHeight + 12), dpr)
    radius: Theme.cardRadius
    color: Qt.alpha(Theme.accent, Theme.dark ? 0.10 : 0.065)

    Row {
        id: keys
        x: 14
        y: Theme.snap((parent.height - height) / 2, strip.dpr)
        spacing: 6
        transform: Translate { id: push }

        KeyCap { keys: strip.example.keys[0]; dpr: strip.dpr }
        Glyph { anchors.verticalCenter: parent.verticalCenter; iconName: "plus"; size: 14 }
        KeyCap { keys: strip.example.keys[1]; dpr: strip.dpr }
    }
    Glyph {
        id: arrow
        anchors.left: keys.right
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        iconName: "arrow-right"
        size: 18
        color: Theme.accent
    }
    Text {
        id: result
        anchors.left: arrow.right
        anchors.leftMargin: 10
        anchors.right: next.visible ? next.left : parent.right
        anchors.rightMargin: next.visible ? 6 : 14
        anchors.verticalCenter: parent.verticalCenter
        text: strip.example.action
        font.pixelSize: Theme.fontBody
        color: Theme.text
        wrapMode: Text.Wrap
    }
    FlatButton {
        id: next
        objectName: "workNextShortcut"
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        visible: strip.examples.length > 1
        text: qsTr("换一招")
        glyph: "ph:arrows-clockwise"
        fontSize: Theme.fontCaption
        flat: true
        dpr: strip.dpr
        Accessible.description: strip.description
        onClicked: {
            strip.index = (strip.index + 1) % strip.examples.length
            if (SystemTheme.animations)
                tap.restart()
            next.Accessible.announce(strip.description)
        }
    }
    SequentialAnimation {
        id: tap
        NumberAnimation { target: push; property: "y"; to: 3; duration: 55; easing.type: Easing.OutQuad }
        NumberAnimation { target: push; property: "y"; to: 0; duration: 125; easing.type: Easing.OutCubic }
    }
}
