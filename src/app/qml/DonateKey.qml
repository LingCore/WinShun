import QtQuick
import WinShun

// A key on a DonateCard, as lcstp.com's: square in its pixel frame, standing
// a cell over its hard shadow; under the pointer its edge turns gold, and a
// press sets it down on the shadow. Leave a cell free at its right and
// bottom for the shadow. `strong`: the card's main key, in its gold (the
// site's plate edge and words), as the key that leads somewhere.
Item {
    id: key

    required property DonateCard card
    property string text
    property bool strong: false
    readonly property bool down: area.pressed

    signal clicked()

    implicitWidth: Theme.snapUp(Math.max(72, words.implicitWidth + 32), card.dpr)
    implicitHeight: Theme.snapUp(words.implicitHeight + 14, card.dpr)

    Accessible.role: Accessible.Button
    Accessible.name: text
    Accessible.onPressAction: key.clicked()

    Item {
        width: parent.width
        height: parent.height
        x: key.down ? key.card.u : 0
        y: x

        PixelFrame {
            u: key.card.u
            face: area.containsMouse ? key.card.panelHover : key.card.panel
            edge: area.containsMouse || key.strong ? key.card.gold : key.card.keyEdge
            drop: key.down ? "transparent" : key.strong ? key.card.plateDrop : key.card.keyDrop
            off: 1
        }
        Text {
            id: words
            anchors.centerIn: parent
            text: key.text
            color: key.strong ? key.card.gold : key.card.ink
            font.pixelSize: Theme.fontCaption
            font.weight: Font.Medium
        }
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        onClicked: key.clicked()
    }
}
