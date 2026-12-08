pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The card of the two donation dialogs (DonateDialog, DonateMoveDialog),
// drawn as lcstp.com draws its 承蒙厚爱 plate, in that site's dark and light
// colours (not the style's: a card of the author's, as the 拾穗计划 page is):
// a square pixel frame with the corner cell left out and a hard shadow three
// cells down and right (PixelFrame), a gold light from above, and a flower
// vine on each corner (DonateVines). Everything pixel-made is in cells of
// whole device pixels (`u`: the site's 2 px), so the card itself must lie on
// whole device pixels. The site sways its flowers by turning them; here each
// hops a cell in its turn, as the site's gems do, since turned cells come
// out ragged. While `lively` is false, or without animations (SystemTheme),
// they keep still. What is put in it is its content; its size is the user's.
Item {
    id: card

    property real dpr: 1
    property bool lively: false
    readonly property real u: Math.max(1, Math.round(2 * dpr)) / dpr
    readonly property bool dark: Theme.dark
    default property alias content: holder.data

    // lcstp.com's colours, dark and light.
    readonly property color panel: dark ? "#121316" : "#FFFFFF"
    readonly property color panelHover: dark ? "#1C1D21" : "#FBF6EA"
    readonly property color ink: dark ? "#EEEDE7" : "#1F1D1C"
    readonly property color inkSoft: dark ? "#989A9F" : "#5E5A57"
    readonly property color gold: dark ? "#DDC69E" : "#8F550C"
    readonly property color goldStrong: dark ? "#F3C669" : "#9C5906" // words marked out
    readonly property color line: dark ? Qt.rgba(1, 1, 1, 0.08) : Qt.rgba(0, 0, 0, 0.085)
    readonly property color cardEdge: dark ? "#A6B47E" : "#68A362" // the vine's green, towards gold
    readonly property color cardDrop: dark ? Qt.rgba(0.48, 0.65, 0.39, 0.16) : Qt.rgba(0.41, 0.64, 0.38, 0.22)
    readonly property color plateEdge: dark ? "#DDC69E" : "#E0A832"
    readonly property color plateDrop: dark ? Qt.rgba(0.87, 0.78, 0.62, 0.22) : Qt.rgba(0.96, 0.75, 0.20, 0.32)
    readonly property color keyEdge: dark ? Qt.rgba(1, 1, 1, 0.30) : Qt.rgba(0, 0, 0, 0.30)
    readonly property color keyDrop: dark ? Qt.rgba(1, 1, 1, 0.12) : Qt.rgba(0, 0, 0, 0.12)
    // The vines' inks (DonateVines): stem dark, mid, light; pink petal and
    // its light; gold petal and its light; the centre and its glint.
    readonly property var vineInks: dark
        ? ["#435C37", "#7BA664", "#A6C982", "#E893A6", "#FBD2DC", "#F3CA6E", "#FFF0C4", "#FFE38F", "#FFF8E6"]
        : ["#36753B", "#4FA853", "#84D678", "#F27AA2", "#FFD6E4", "#F7BE2E", "#FFEC9E", "#FFDA54", "#FFFFFF"]

    property int beat: 0 // the flowers' clock, 1 to 12 round and round (0: still): each hops on its own beat

    Timer {
        interval: 200
        repeat: true
        running: card.lively && SystemTheme.animations
        onTriggered: card.beat = card.beat % 12 + 1
        onRunningChanged: card.beat = 0
    }

    // Cells of [x, y, width, height, ink], each `u` wide.
    component Cells: Repeater {
        id: cells
        property real u
        property var inks
        delegate: Rectangle {
            required property var modelData
            x: modelData[0] * cells.u
            y: modelData[1] * cells.u
            width: modelData[2] * cells.u
            height: modelData[3] * cells.u
            color: cells.inks[modelData[4]]
        }
    }

    // A corner's vine; `first` numbers its flowers among all the card's, for their turns.
    component Vine: Item {
        id: vine
        property var art
        property int first: 0
        property real u
        property var inks
        property int beat

        width: art.columns * u
        height: art.rows * u

        Cells { model: vine.art.stem; u: vine.u; inks: vine.inks }
        Repeater {
            model: vine.art.flowers
            delegate: Item {
                id: flower
                required property var modelData
                required property int index
                y: vine.beat === (vine.first + index) * 5 % 12 + 1 ? -vine.u : 0
                Cells { model: flower.modelData; u: vine.u; inks: vine.inks }
            }
        }
    }

    PixelFrame {
        u: card.u
        face: card.panel
        edge: card.cardEdge
        drop: card.cardDrop
    }

    Rectangle { // the site's gold light from above
        width: parent.width
        height: Math.min(150, parent.height)
        gradient: Gradient {
            GradientStop { position: 0; color: card.dark ? Qt.rgba(0.95, 0.78, 0.41, 0.13) : Qt.rgba(0.98, 0.79, 0.28, 0.16) }
            GradientStop { position: 1; color: "transparent" }
        }
    }

    MouseArea { anchors.fill: parent } // a click on the card does not reach what is under it

    DonateVines { id: vines }
    // Where the site hangs them on its plate, in cells: out over the corners.
    Vine { art: vines.tl; first: 0; u: card.u; inks: card.vineInks; beat: card.beat; x: -6 * card.u; y: -9 * card.u }
    Vine { art: vines.tr; first: 4; u: card.u; inks: card.vineInks; beat: card.beat; x: card.width - width + 6 * card.u; y: -9 * card.u }
    Vine { art: vines.bl; first: 7; u: card.u; inks: card.vineInks; beat: card.beat; x: -6 * card.u; y: card.height - height + 7 * card.u }
    Vine { art: vines.br; first: 9; u: card.u; inks: card.vineInks; beat: card.beat; x: card.width - width + 6 * card.u; y: card.height - height + 8 * card.u }

    Item {
        id: holder
        anchors.fill: parent
    }
}
