pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The drop pie (DropPie): the favorite folders as chips round the pointer,
// brought up by the key under Esc while files are held or dragged. The
// direction the pointer goes from the middle chooses a folder; the line
// under the chips says what letting go would do. With more than eight
// folders they go on pages, Tab turning them (the middle says which page).
// The window is see-through and never takes the focus; DropPie places it, is
// its drop target, and hides it the moment the pointer leaves the chips' reach.
Window {
    id: pie

    required property DropPie dropPie

    readonly property real dpr: Screen.devicePixelRatio
    readonly property real k: dropPie.sizeScale
    // The centre on a whole device pixel, so the middle's edge is crisp.
    readonly property real cx: Theme.snap(dropPie.centre.x, dpr)
    readonly property real cy: Theme.snap(dropPie.centre.y, dpr)
    readonly property int labelSize: dropPie.labelPixelSize
    readonly property int smallSize: Math.max(12, labelSize - 1)
    readonly property real chipHeight: Theme.snap(dropPie.chipHeight, dpr)
    readonly property real chipRadius: Theme.pillRadius(chipHeight)
    readonly property int count: Math.max(1, dropPie.sectors.length)
    property real reveal: 0 // 0 → 1 as it appears; 0 at once when it goes
    // 0 → 1 as the chips of a page just turned to replace those it left: the
    // new fade in as the old fade out (opacity only: nothing is scaled).
    property real turn: 1
    // The columns' rows as the folder menu's, their words as the chips', for
    // DropPie to place them (DropPie::columnMetrics, columnWidth).
    readonly property int columnRow: Theme.menuItemHeight
    readonly property real columnPadding: Theme.menuPadding
    readonly property int columnTextSize: labelSize
    readonly property int columnMinWidth: Theme.menuColumnMinWidth
    readonly property int columnMaxWidth: Theme.menuColumnMaxWidth

    // A drag keeps the keyboard where it is; files picked (openFor) take it,
    // for Esc and a click away to close the pie.
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
           | (pie.dropPie.picking ? 0 : Qt.WindowDoesNotAcceptFocus)
    color: "transparent"
    onActiveChanged: if (!active) pie.dropPie.cancel()

    Connections {
        target: pie.dropPie
        function onRevealedChanged() {
            turnAnimation.stop()
            pie.turn = 1
            if (pie.dropPie.revealed) {
                revealAnimation.restart()
            } else {
                revealAnimation.stop()
                pie.reveal = 0
            }
        }
        function onPageTurned() {
            turnAnimation.restart()
        }
    }

    NumberAnimation {
        id: revealAnimation
        target: pie
        property: "reveal"
        from: 0
        to: 1 // exactly: the chips end on their whole pixels
        duration: SystemTheme.animations ? 140 : 0
        easing.type: Easing.OutCubic
    }

    NumberAnimation {
        id: turnAnimation
        target: pie
        property: "turn"
        from: 0
        to: 1
        duration: SystemTheme.animations ? 120 : 0
        easing.type: Easing.OutCubic
    }

    // Where a chip is while it appears: from a little nearer the middle out
    // to its place, on whole pixels.
    function chipX(sector: var): real {
        const centre = sector.x + sector.width / 2
        return Theme.snap(cx + centre * (0.8 + 0.2 * reveal) - sector.width / 2, dpr)
    }
    function chipY(sector: var): real {
        const centre = sector.y + chipHeight / 2
        return Theme.snap(cy + centre * (0.8 + 0.2 * reveal) - chipHeight / 2, dpr)
    }

    // Drawn by the software renderer, the window is one whose fully
    // transparent pixels Windows passes over: a drag is not told it is
    // there. Until a drag comes over it nothing of it is drawn (reveal 0),
    // so no drag ever came over it and it never appeared (GitHub #150;
    // measured: none of the points over it were its own, half of them once
    // revealed, all of them either way with Direct3D). The least there can
    // be of a colour everywhere, outside what fades in: not to be seen
    // (a pixel under it darkens by 1 in 255 at most), but there.
    Rectangle {
        objectName: "pieHitFill"
        anchors.fill: parent
        visible: GraphicsInfo.api === GraphicsInfo.Software
        color: Qt.rgba(0, 0, 0, 1 / 255)
    }

    Item {
        anchors.fill: parent
        opacity: pie.reveal

        // The chips of the page shown, and for a moment those of the page
        // just left (marked `leaving`: fading out, never chosen).
        Component {
            id: shadowDelegate

            SoftShadow {
                required property var modelData

                x: pie.chipX(modelData)
                y: pie.chipY(modelData)
                width: Theme.snap(modelData.width, pie.dpr)
                height: pie.chipHeight
                radius: pie.chipRadius
                opacity: modelData.leaving === true ? 1 - pie.turn : pie.turn
            }
        }

        // All the shadows first, so none falls on a neighbouring chip.
        Repeater {
            model: pie.dropPie.leavingSectors
            delegate: shadowDelegate
        }

        Repeater {
            model: pie.dropPie.sectors
            delegate: shadowDelegate
        }

        SoftShadow {
            x: middle.x
            y: middle.y
            width: middle.width
            height: middle.height
            radius: middle.radius
            spread: 4
        }

        // The middle: let go here and nothing happens. A dot on its rim
        // points at the folder chosen.
        Rectangle {
            id: middle

            readonly property real size: 2 * Theme.snap(pie.dropPie.hubRadius, pie.dpr)

            x: pie.cx - size / 2
            y: pie.cy - size / 2
            width: size
            height: size
            radius: size / 2
            color: pie.dropPie.inMiddle ? Theme.pieHover : Theme.menuBackground
            border.width: Theme.edge(pie.dpr)
            border.color: Theme.windowEdge

            // With pages the cross moves up, and below it is the page the pie
            // is on: dots (up to six pages), or "2/9". All of it inside the
            // middle, which is still where letting go cancels.
            readonly property bool paged: pie.dropPie.pageCount > 1
            readonly property bool dots: pie.dropPie.pageCount <= 6
            // The smaller cross, an even number of device pixels (150 %: 16, not 15), so its centre is the middle's.
            readonly property real cross: Math.round(12 * pie.dpr / 2) * 2 / pie.dpr

            Glyph {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: middle.paged ? -Theme.snap((middle.dots ? 3.5 : 6) * pie.k, pie.dpr) : 0
                glyph: "\uE711" // Cancel
                size: middle.paged ? middle.cross : 14
                color: Theme.subtext
            }

            Row {
                // Even widths, so the row sits on the middle's centre line at 100 %: four pixels up to five pages, three for six.
                readonly property real dot: Theme.snap((pie.dropPie.pageCount <= 5 ? 4 : 3) * pie.k, pie.dpr)

                visible: middle.paged && middle.dots
                spacing: Theme.snap(2 * pie.k, pie.dpr)
                x: Theme.snap((middle.width - width) / 2, pie.dpr)
                // Rounded down to a device pixel (150 %: 7, not 8): the cross and the row then sit centred together.
                y: Math.floor((middle.height / 2 + 5 * pie.k) * pie.dpr) / pie.dpr

                Repeater {
                    model: middle.paged && middle.dots ? pie.dropPie.pageCount : 0

                    delegate: Rectangle {
                        required property int index

                        width: parent.dot
                        height: width
                        radius: width / 2
                        color: index === pie.dropPie.page ? Theme.accentFill : Theme.faint
                    }
                }
            }

            Text {
                visible: middle.paged && !middle.dots
                text: `${pie.dropPie.page + 1}/${pie.dropPie.pageCount}`
                textFormat: Text.PlainText
                color: Theme.subtext
                font.pixelSize: pie.smallSize - 1
                x: Theme.snap((middle.width - width) / 2, pie.dpr)
                y: Theme.snap(middle.height / 2 - 0.5 * pie.k, pie.dpr)
            }
        }

        // The dot points at the chip chosen, or at the one the columns came from.
        Rectangle {
            readonly property int sector: pie.dropPie.hovered >= 0 ? pie.dropPie.hovered : pie.dropPie.openedSector
            readonly property real angle: sector * 2 * Math.PI / pie.count
            readonly property real distance: middle.size / 2 + 6 * pie.k

            visible: sector >= 0
            width: Theme.snap(7 * pie.k, pie.dpr)
            height: width
            radius: width / 2
            x: Theme.snap(pie.cx + Math.sin(angle) * distance - width / 2, pie.dpr)
            y: Theme.snap(pie.cy - Math.cos(angle) * distance - height / 2, pie.dpr)
            color: pie.dropPie.picked >= 0 ? Theme.accentFill : Theme.faint
        }

        // The folders
        Component {
            id: chipDelegate

            Rectangle {
                id: chip

                required property var modelData
                required property int index
                readonly property bool live: modelData.leaving !== true
                readonly property bool picked: live && index === pie.dropPie.picked
                readonly property bool hovered: live && index === pie.dropPie.hovered
                readonly property bool opened: live && index === pie.dropPie.openedSector // its folders' column is up
                readonly property color ink: picked ? Theme.accentText : modelData.disabled ? Theme.faint : Theme.text

                x: pie.chipX(modelData)
                y: pie.chipY(modelData)
                width: Theme.snap(modelData.width, pie.dpr)
                height: pie.chipHeight
                radius: pie.chipRadius
                opacity: live ? pie.turn : 1 - pie.turn
                color: picked ? Theme.accentFill : hovered || opened ? Theme.pieHover : Theme.menuBackground
                border.width: picked ? 0 : Theme.edge(pie.dpr)
                border.color: Theme.windowEdge

                Row {
                    x: 12 * pie.k
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6 * pie.k

                    Glyph {
                        anchors.verticalCenter: parent.verticalCenter
                        glyph: chip.modelData.disabled && pie.dropPie.noFolders ? "\uE734" : "\uE8B7" // FavoriteStar, Folder
                        size: 18 * pie.k
                        color: chip.ink
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: chip.modelData.label
                        textFormat: Text.PlainText
                        color: chip.ink
                        font.pixelSize: pie.labelSize
                    }
                    Text {
                        visible: text.length > 0
                        anchors.verticalCenter: parent.verticalCenter
                        text: chip.modelData.hint
                        textFormat: Text.PlainText
                        color: chip.picked ? Theme.accentText : Theme.subtext
                        font.pixelSize: pie.smallSize
                    }
                }
            }
        }

        Repeater {
            model: pie.dropPie.leavingSectors
            delegate: chipDelegate
        }

        Repeater {
            model: pie.dropPie.sectors
            delegate: chipDelegate
        }

        // What letting go would do, under the chips (above them by the
        // screen's bottom).
        SoftShadow {
            x: status.x
            y: status.y
            width: status.width
            height: status.height
            radius: status.radius
        }

        Rectangle {
            id: status

            readonly property real padding: 10 * pie.k

            x: Theme.snap(pie.dropPie.statusRect.x, pie.dpr)
            y: Theme.snap(pie.dropPie.statusRect.y, pie.dpr)
            width: Theme.snap(pie.dropPie.statusRect.width, pie.dpr)
            height: Theme.snapUp(pie.dropPie.statusRect.height, pie.dpr)
            radius: Theme.largeControlRadius
            color: Theme.menuBackground
            border.width: Theme.edge(pie.dpr)
            border.color: Theme.windowEdge

            Column {
                x: status.padding
                y: Theme.snap((status.height - height) / 2, pie.dpr)
                width: status.width - 2 * status.padding
                spacing: 3

                Row {
                    width: parent.width
                    spacing: 6

                    Text {
                        id: statusVerb
                        visible: text.length > 0
                        text: pie.dropPie.statusVerb
                        color: Theme.subtext
                        font.pixelSize: pie.labelSize + 1
                    }
                    Text {
                        readonly property bool bold: pie.dropPie.onFolder || star.picked
                        text: pie.dropPie.elide(pie.dropPie.statusName, pie.labelSize + 1, bold,
                                                parent.width - (statusVerb.visible ? statusVerb.width + parent.spacing : 0))
                        textFormat: Text.PlainText
                        color: Theme.text
                        font.pixelSize: pie.labelSize + 1
                        font.weight: bold ? Theme.fontStrong : Font.Normal
                    }
                }
                Item {
                    width: parent.width
                    height: detail.implicitHeight

                    Text {
                        id: detail
                        // The line for the middle ("Let go in the middle...") is cut short of the hint's room
                        // (it is longer in English); a path is cut to fit already (DropPie::updateTexts).
                        readonly property bool fitting: !pie.dropPie.onFolder
                        width: fitting ? Math.max(0, parent.width - (hint.text.length > 0 ? hint.implicitWidth + 12 * pie.k : 0))
                                       : implicitWidth
                        text: pie.dropPie.statusDetail
                        textFormat: Text.PlainText
                        elide: fitting ? Text.ElideRight : Text.ElideNone
                        color: Theme.subtext
                        font.pixelSize: pie.smallSize
                    }
                    Text {
                        id: hint
                        anchors.right: parent.right
                        text: pie.dropPie.statusHint
                        textFormat: Text.PlainText
                        color: Theme.subtext
                        font.pixelSize: pie.smallSize
                    }
                }
            }
        }

        // 收藏, past the line (GitHub #505): let go on it and what is dragged
        // goes into the favorites, or out of them (a filled star) when all of
        // it is there already. A chip as the folders' are.
        SoftShadow {
            x: star.x
            y: star.y
            width: star.width
            height: star.height
            radius: star.radius
        }

        Rectangle {
            id: star

            readonly property bool picked: pie.dropPie.onStar && !pie.dropPie.starDisabled
            readonly property color ink: picked ? Theme.accentText : pie.dropPie.starDisabled ? Theme.faint : Theme.text

            objectName: "pieStar"
            x: Theme.snap(pie.dropPie.starRect.x, pie.dpr)
            y: Theme.snap(pie.dropPie.starRect.y, pie.dpr)
            width: Theme.snap(pie.dropPie.starRect.width, pie.dpr)
            height: pie.chipHeight
            radius: pie.chipRadius
            color: picked ? Theme.accentFill : pie.dropPie.onStar ? Theme.pieHover : Theme.menuBackground
            border.width: picked ? 0 : Theme.edge(pie.dpr)
            border.color: Theme.windowEdge

            Row {
                anchors.centerIn: parent
                spacing: 6 * pie.k

                Glyph {
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: pie.dropPie.starFilled ? "ph-fill:star" : "ph:star"
                    size: 18 * pie.k
                    color: star.ink
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: pie.dropPie.starText
                    textFormat: Text.PlainText
                    color: star.ink
                    font.pixelSize: pie.labelSize
                }
            }
        }

        // 最近: beside 收藏; hovering opens a column of recently used folders.
        SoftShadow {
            x: recent.x
            y: recent.y
            width: recent.width
            height: recent.height
            radius: recent.radius
        }

        Rectangle {
            id: recent

            readonly property bool active: pie.dropPie.onRecent || pie.dropPie.recentOpened

            objectName: "pieRecent"
            x: Theme.snap(pie.dropPie.recentRect.x, pie.dpr)
            y: Theme.snap(pie.dropPie.recentRect.y, pie.dpr)
            width: Theme.snap(pie.dropPie.recentRect.width, pie.dpr)
            height: pie.chipHeight
            radius: pie.chipRadius
            color: active ? Theme.pieHover : Theme.menuBackground
            border.width: Theme.edge(pie.dpr)
            border.color: Theme.windowEdge

            Row {
                anchors.centerIn: parent
                spacing: 6 * pie.k

                Glyph {
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: recent.active ? "ph-fill:clock" : "ph:clock"
                    size: 18 * pie.k
                    color: Theme.text
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: pie.dropPie.recentText
                    textFormat: Text.PlainText
                    color: Theme.text
                    font.pixelSize: pie.labelSize
                }
            }
        }

        // The folders inside the chip's folder, and inside a row's, over
        // the rest (GitHub #463).
        Repeater {
            model: pie.dropPie.columns

            delegate: DropPieColumn {
                required property var modelData
                required property int index

                box: modelData
                pointer: pie.dropPie.columnStates[index] ?? ({})
                dpr: pie.dpr
                textSize: pie.columnTextSize
            }
        }
    }

    // Files picked, not dragged (openFor): the pointer chooses as a drag's
    // does and a click puts them there; Esc or a right click closes it.
    MouseArea {
        id: picker
        objectName: "piePicker"
        anchors.fill: parent
        enabled: pie.dropPie.picking
        visible: enabled
        focus: enabled
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: pie.dropPie.picked >= 0 || pie.dropPie.onStar || pie.dropPie.onRecent
            ? Qt.PointingHandCursor : Qt.ArrowCursor
        onPositionChanged: (mouse) => pie.dropPie.aim(Qt.point(mouse.x, mouse.y), mouse.modifiers)
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton)
                pie.dropPie.cancel()
            else
                pie.dropPie.choose(Qt.point(mouse.x, mouse.y), mouse.modifiers)
        }
        // Ctrl or Shift with the pointer still: the line says copy or move.
        function keyed(event: var, down: bool) {
            const flag = event.key === Qt.Key_Control ? Qt.ControlModifier : event.key === Qt.Key_Shift ? Qt.ShiftModifier : 0
            if (flag)
                pie.dropPie.aim(Qt.point(mouseX, mouseY), down ? event.modifiers | flag : event.modifiers & ~flag)
        }
        Keys.onEscapePressed: pie.dropPie.cancel()
        Keys.onPressed: (event) => picker.keyed(event, true)
        Keys.onReleased: (event) => picker.keyed(event, false)
    }
}
