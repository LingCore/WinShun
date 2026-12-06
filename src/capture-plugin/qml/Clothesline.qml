pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import QtQuick.Shapes
import WinShun

// 晾衣绳 (LineHost, Clothesline.h): the screenshots just taken hang on a rope
// along the top of the screen. The window spans the monitor and is there only
// while the line is down; it never takes the focus, and the mouse goes
// through it everywhere but on a card (LineHost::setInput). A click copies a
// card's picture, a drag takes its file into another program, a double click
// opens it for editing, the right button has the rest. `host` is the LineHost.
Window {
    id: line

    required property QtObject host

    readonly property real dpr: Screen.devicePixelRatio
    readonly property real edge: Math.max(1, Math.round(dpr)) / dpr
    readonly property var centres: host.centres(cards.count, width)
    readonly property real ropeTop: host.ropeY(0, width)
    readonly property real ropeLow: host.ropeY(width / 2, width)

    function snap(v) { return Math.round(v * dpr) / dpr }
    // In the middle on a whole pixel; an odd pixel left over goes below or to the right.
    function centred(outer, inner) { return Math.floor((outer - inner) * dpr / 2 + 0.01) / dpr }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: "transparent"
    title: qsTr("截图晾衣绳")

    Item {
        id: sheet

        width: line.width
        height: line.height
        y: -line.height // up, out of sight

        states: State {
            name: "down"
            when: line.host.revealed
            PropertyChanges { sheet.y: 0 }
        }
        transitions: [
            Transition {
                to: "down"
                NumberAnimation { property: "y"; duration: 200; easing.type: Easing.BezierSpline; easing.bezierCurve: [0, 0, 0, 1, 1, 1] }
            },
            Transition {
                from: "down"
                NumberAnimation { property: "y"; duration: 140; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.3, 0, 1, 1, 1, 1] }
            }
        ]

        // The rope: grey with a light upper edge and a faint shadow, so it
        // reads on whatever is on the screen under it.
        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            Accessible.ignored: true

            component Strand: ShapePath {
                property real lift: 0
                fillColor: "transparent"
                capStyle: ShapePath.FlatCap
                startX: -20
                startY: line.ropeTop + lift
                PathQuad {
                    x: line.width + 20
                    y: line.ropeTop + lift
                    controlX: line.width / 2
                    controlY: 2 * line.ropeLow - line.ropeTop + lift
                }
            }
            Strand { lift: 1; strokeWidth: 2; strokeColor: Qt.rgba(0, 0, 0, 0.2) }
            Strand { strokeWidth: 1.5; strokeColor: "#8C8C8C" }
            Strand { lift: -0.5; strokeWidth: 0.5; strokeColor: Qt.rgba(1, 1, 1, 0.5) }
        }

        // Brought down from the tray menu with nothing on it yet.
        Rectangle {
            visible: cards.count === 0
            x: line.snap((parent.width - width) / 2)
            y: line.snap(line.ropeLow + 16)
            width: Math.ceil(hint.implicitWidth) + 24
            height: 32
            radius: Theme.chipRadius
            color: Theme.menuBackground
            border.width: line.edge
            border.color: Theme.menuEdge

            Text {
                id: hint
                anchors.centerIn: parent
                text: qsTr("截图后会挂在这里")
                color: Theme.subtext
                font.pixelSize: Theme.uiBody
            }
        }

        Repeater {
            id: cards

            model: line.host.model

            delegate: Item {
                id: card

                required property int index
                required property var itemId
                required property string thumb
                required property int pictureWidth
                required property int pictureHeight
                required property bool kept
                required property bool fresh
                required property bool leaving
                required property string when

                readonly property real centre: index < line.centres.length ? line.centres[index] : line.width / 2
                readonly property rect box: line.host.cardRect(centre, line.width, pictureWidth, pictureHeight, line.dpr)
                readonly property size picture: line.host.thumbSize(pictureWidth, pictureHeight, line.dpr)
                readonly property bool hovered: mouse.containsMouse || closeArea.containsMouse
                property real swing: 0 // degrees about the clip
                property real drop: 0 // above its place while it arrives
                property bool copiedShown: false
                property var grab: null // the card's picture for the drag (kept while it lasts)

                x: line.snap(box.x)
                y: line.snap(box.y + drop)
                z: hovered ? 2 : 0
                width: box.width
                height: box.height
                // It swings about where the clip holds the rope, above the card.
                transform: Rotation {
                    origin.x: card.width / 2
                    origin.y: -8
                    angle: card.swing
                }
                opacity: leaving ? 0 : mouse.drag.active ? 0.5 : 1

                Accessible.role: Accessible.Button
                Accessible.name: qsTr("%1 的截图，%2 × %3").arg(when).arg(pictureWidth).arg(pictureHeight)
                Accessible.description: qsTr("单击复制，拖出为文件，双击编辑")

                Behavior on x {
                    enabled: !card.fresh
                    NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
                }
                Behavior on opacity {
                    NumberAnimation { duration: 140 }
                }

                // Just hung: it drops onto the rope and swings out once.
                SequentialAnimation {
                    id: arrive
                    ParallelAnimation {
                        NumberAnimation { target: card; property: "drop"; from: -36; to: 0; duration: 200; easing.type: Easing.OutCubic }
                        NumberAnimation { target: card; property: "swing"; from: 9; to: -5; duration: 260; easing.type: Easing.InOutSine }
                    }
                    NumberAnimation { target: card; property: "swing"; to: 2.5; duration: 220; easing.type: Easing.InOutSine }
                    NumberAnimation { target: card; property: "swing"; to: 0; duration: 200; easing.type: Easing.InOutSine }
                    ScriptAction { script: line.host.swung(card.itemId) }
                }
                // Copied: a nudge.
                SequentialAnimation {
                    id: nudge
                    NumberAnimation { target: card; property: "swing"; to: 3; duration: 90; easing.type: Easing.OutCubic }
                    NumberAnimation { target: card; property: "swing"; to: -1.5; duration: 170; easing.type: Easing.InOutSine }
                    NumberAnimation { target: card; property: "swing"; to: 0; duration: 150; easing.type: Easing.InOutSine }
                }
                Component.onCompleted: if (fresh) arrive.start()

                Connections {
                    target: line.host
                    function onCopied(id) {
                        if (id !== card.itemId)
                            return
                        card.copiedShown = true
                        copiedTimer.restart()
                        if (!arrive.running)
                            nudge.restart()
                    }
                }
                Timer {
                    id: copiedTimer
                    interval: 1200
                    onTriggered: card.copiedShown = false
                }

                RectangularShadow {
                    anchors.fill: frame
                    radius: frame.radius
                    offset.y: card.hovered ? 6 : 4
                    blur: card.hovered ? 20 : 14
                    color: Qt.rgba(0, 0, 0, card.hovered ? 0.3 : 0.22)
                }
                Rectangle {
                    id: frame
                    anchors.fill: parent
                    radius: 6
                    color: Theme.menuBackground
                    border.width: line.edge
                    border.color: Theme.menuEdge
                }
                Image {
                    x: line.centred(card.width, width)
                    y: line.centred(card.height, height)
                    width: card.picture.width
                    height: card.picture.height
                    // The device pixels in the address (LineThumbs): exactly the card's, whatever the scale.
                    source: card.thumb + "/" + Math.round(width * line.dpr) + "x" + Math.round(height * line.dpr)
                    asynchronous: true
                    smooth: card.swing !== 0 // at rest it is the provider's pixels, one for one
                    Accessible.ignored: true
                }
                // The clip: grey for what comes and goes, the accent for what is kept.
                Rectangle {
                    x: line.snap((card.width - width) / 2)
                    y: -16 // kClipAbove above the rope, the rope kCardBelowRope above the card
                    width: 8
                    height: 20 // kClipHeight: to the picture's edge, not over it
                    radius: 3
                    color: card.kept ? Theme.accentFill : "#DADADA"
                    border.width: line.edge
                    border.color: card.kept ? Qt.darker(Theme.accentFill, 1.25) : "#7A7A7A"
                }

                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    drag.target: ghost
                    drag.threshold: 6
                    onPressed: (event) => {
                        if (event.button === Qt.LeftButton)
                            frame.grabToImage((result) => card.grab = result)
                    }
                    onClicked: (event) => {
                        if (event.button === Qt.RightButton)
                            line.host.menu(card.itemId)
                        else
                            line.host.copy(card.itemId)
                    }
                    onDoubleClicked: (event) => {
                        if (event.button === Qt.LeftButton)
                            line.host.edit(card.itemId)
                    }
                }
                // What the drag carries: the picture's file, for a chat, a document or a folder.
                Item {
                    id: ghost
                    Drag.active: mouse.drag.active
                    Drag.dragType: Drag.Automatic
                    Drag.supportedActions: Qt.CopyAction
                    Drag.proposedAction: Qt.CopyAction
                    Drag.mimeData: ({ "text/uri-list": line.host.fileUrl(card.itemId) })
                    Drag.imageSource: card.grab ? card.grab.url : ""
                    Drag.hotSpot: Qt.point(card.width / 2, card.height / 2)
                    Drag.onDragStarted: line.host.dragging(true)
                    Drag.onDragFinished: {
                        line.host.dragging(false)
                        ghost.x = 0
                        ghost.y = 0
                        card.grab = null
                    }
                }

                // 取下, while the pointer is on the card.
                Rectangle {
                    visible: card.hovered && !mouse.drag.active && !card.leaving
                    x: card.width - width - 4
                    y: 4
                    width: 20
                    height: 20
                    radius: 10
                    color: closeArea.containsMouse ? Theme.dangerFill : Theme.menuBackground
                    border.width: closeArea.containsMouse ? 0 : line.edge
                    border.color: Theme.menuEdge
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("取下")

                    Glyph {
                        anchors.centerIn: parent
                        glyph: String.fromCharCode(0xE711) // Cancel
                        size: 12
                        color: closeArea.containsMouse ? Theme.accentText : Theme.text
                    }
                    MouseArea {
                        id: closeArea
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: line.host.takeDown(card.itemId)
                    }
                }

                // Under the card: 已复制, or its size and when it was taken.
                Rectangle {
                    visible: (card.hovered || card.copiedShown) && !mouse.drag.active && !card.leaving
                    x: line.snap((card.width - width) / 2)
                    y: card.height + 6
                    width: Math.ceil(captionRow.width) + 16
                    height: 24
                    radius: Theme.chipRadius
                    color: Theme.menuBackground
                    border.width: line.edge
                    border.color: Theme.menuEdge

                    Row {
                        id: captionRow
                        anchors.centerIn: parent
                        spacing: 4

                        Glyph {
                            visible: card.copiedShown
                            anchors.verticalCenter: parent.verticalCenter
                            glyph: String.fromCharCode(0xE73E) // CheckMark
                            size: 14
                            color: Theme.success
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: card.copiedShown ? qsTr("已复制")
                                                   : qsTr("%1 × %2 · %3").arg(card.pictureWidth).arg(card.pictureHeight).arg(card.when)
                            color: Theme.text
                            font.pixelSize: Theme.uiSmall
                        }
                    }
                }
            }
        }
    }
}
