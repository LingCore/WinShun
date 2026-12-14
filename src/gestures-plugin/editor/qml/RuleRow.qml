pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// One gesture of a list, a row of a card as the settings window's rows are:
// the gesture in a small flat tile, what it is and where it counts beside
// it, what it does as the control on the right (its picker opens under it),
// and a delete button that shows while the pointer is on the row. The row
// itself and its card take no hover.
Item {
    id: row

    // The rules model's roles.
    required property int sourceRow
    required property string arrows
    required property string keys // held with the button: "Shift", "Ctrl+Alt"; empty for none
    required property string description
    required property string whereTitle
    required property string triggerButton
    required property string triggerButtonTitle
    required property bool triggerButtonDisabled
    required property bool selection
    required property string kind
    required property string actionTitle
    required property string actionNote
    required property string actionIcon
    required property string actionId
    required property string actionFlags // a command's: "hidden admin"
    required property bool provisional
    required property string name // its own words for the hint; empty for none

    required property int index

    required property GestureEditor editor
    required property ActionPicker picker
    required property QtObject order // the list's drag: from, to, count, drop()
    property Flickable flick: null // the page's, scrolled while the row is dragged past its edge
    property string app // the program the list is for ("" : all)
    property bool showSelection: true // false on the page that is only of gestures with words selected
    property real dpr: Screen.devicePixelRatio
    readonly property real edge: Theme.edge(row.dpr)
    readonly property bool deleteShown: rowHover.hovered || removeArea.containsMouse
    readonly property bool showTriggerButton: row.editor.buttons.length > 1 || row.triggerButton.length > 0

    // Asks what it does: its picker opens under the action. A gesture just drawn, not given one, is dropped if the picker closes without a choice.
    function askAction() {
        row.picker.ask(actionButton,
            { kind: row.provisional ? "none" : row.kind, id: row.actionId, flags: row.actionFlags, name: row.name },
            (kind, value, name) => row.editor.setAction(row.sourceRow, kind, value, row.app, name),
            () => { if (row.provisional) row.editor.discardProvisional() },
            (name) => row.editor.setName(row.sourceRow, name, row.app))
    }

    // Draws the eye to the row (a gesture drawn again that was set already).
    function flash() {
        if (SystemTheme.animations) {
            flashAnimation.restart()
        } else {
            flashMark.opacity = 0.14
            flashTimer.restart()
        }
    }

    // Dragged by its handle: it follows the pointer within the list, the rows it passes make way (GitHub #721).
    readonly property bool dragged: order.from === index
    property real scrolled: 0 // the page scrolled since the drag began
    readonly property real dragY: Math.max(-index * height, Math.min((order.count - 1 - index) * height,
                                                                     dragger.activeTranslation.y + scrolled))
    readonly property real shift: order.from < 0 || dragged ? 0
        : order.from < index && index <= order.to ? -height
        : order.from > index && index >= order.to ? height : 0
    property real offset: shift

    Behavior on offset {
        enabled: !row.dragged && row.order.from >= 0 && SystemTheme.animations
        NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
    }

    width: parent ? parent.width : 0
    height: Theme.snap(56, row.dpr)
    z: dragged ? 2 : 0
    transform: Translate { y: row.dragged ? row.dragY : row.offset }
    onDragYChanged: if (dragged) order.to = Math.max(0, Math.min(order.count - 1, index + Math.round(dragY / height)))

    Timer { // held near the page's top or bottom: it scrolls on
        interval: 16
        repeat: true
        running: dragger.active && row.flick !== null
        onTriggered: {
            const y = row.flick.mapFromItem(null, dragger.centroid.scenePosition).y
            const step = y < 40 ? -8 : y > row.flick.height - 40 ? 8 : 0
            const next = Math.max(0, Math.min(Math.max(0, row.flick.contentHeight - row.flick.height), row.flick.contentY + step))
            row.scrolled += next - row.flick.contentY
            row.flick.contentY = next
        }
    }

    Rectangle { // lifted while dragged
        visible: row.dragged
        anchors.fill: parent
        anchors.margins: row.edge
        radius: Theme.insetCardRadius
        color: Theme.card
        border.width: row.edge
        border.color: Theme.cardBorder
    }

    Item { // the handle
        id: grip
        objectName: "ruleGrip_" + row.index
        x: 4
        width: 20
        height: parent.height

        Glyph {
            anchors.centerIn: parent
            glyph: "ph:dots-six-vertical"
            size: 16
            color: gripHover.hovered || dragger.active ? Theme.text : Theme.faint
        }
        HoverHandler {
            id: gripHover
            cursorShape: dragger.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        }
        DragHandler {
            id: dragger
            target: null
            xAxis.enabled: false
            enabled: row.order.count > 1
            onActiveChanged: {
                if (active) {
                    row.scrolled = 0
                    row.order.to = row.index
                    row.order.from = row.index
                } else {
                    row.order.drop()
                }
            }
        }
    }

    Hook { // separates rows inside a card (Theme.separator); the first row has none above it
        x: row.edge
        width: parent.width - 2 * row.edge
        height: row.edge
        part: row.y > 0 ? Theme.separator : null
        extra: ({ card: true })
        orientation: Qt.Horizontal
        dpr: row.dpr
    }

    HoverHandler { id: rowHover }

    Rectangle { // see flash()
        id: flashMark
        anchors.fill: parent
        anchors.margins: row.edge
        radius: Theme.insetCardRadius
        color: Theme.accent
        opacity: 0
        visible: opacity > 0

        SequentialAnimation {
            id: flashAnimation
            NumberAnimation { target: flashMark; property: "opacity"; to: 0.16; duration: 160; easing.type: Easing.OutQuad }
            NumberAnimation { target: flashMark; property: "opacity"; to: 0.04; duration: 360; easing.type: Easing.InOutQuad }
            NumberAnimation { target: flashMark; property: "opacity"; to: 0.16; duration: 200; easing.type: Easing.InOutQuad }
            NumberAnimation { target: flashMark; property: "opacity"; to: 0; duration: 700; easing.type: Easing.InQuad }
        }
        Timer {
            id: flashTimer
            interval: 1600
            onTriggered: flashMark.opacity = 0
        }
    }

    Rectangle { // the gesture: a tag, not a button; the keys held with it on a line of their own above
        id: tile
        x: row.width < 560 ? 26 : 28
        anchors.verticalCenter: parent.verticalCenter
        width: row.width < 560 ? 56 : 64
        height: Math.max(32, tileText.implicitHeight + 6)
        radius: Theme.smallControlRadius
        color: Theme.tagFill

        Column {
            id: tileText
            anchors.centerIn: parent
            width: parent.width - 8

            Text {
                width: parent.width
                visible: row.keys.length > 0
                horizontalAlignment: Text.AlignHCenter
                text: row.keys
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: 9
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: row.arrows
                color: Theme.text
                // One font for all eight arrows, as the trail's hint has them:
                // the default draws ↗ from one and ↘ ↖ from another.
                font.family: "Segoe UI Symbol"
                // Its arrows are small in their size; under the keys held they take less.
                font.pixelSize: row.arrows.length > 2 ? 16 : row.keys.length > 0 ? 18 : 24
                font.weight: Theme.fontStrong
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: 10
            }
        }
    }

    Column {
        anchors.left: tile.right
        anchors.leftMargin: row.width < 560 ? 10 : 14
        anchors.right: actionButton.left
        anchors.rightMargin: row.width < 560 ? 10 : 16
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Text { // named: its name (the tile has the gesture)
            width: parent.width
            text: row.name.length > 0 ? row.name : row.description
            elide: Text.ElideRight
            color: Theme.text
            font.pixelSize: Theme.fontBody
        }
        Row {
            id: metaRow
            width: parent.width
            height: 20
            spacing: 6
            clip: true

            Text {
                id: selectionLabel
                visible: row.showSelection && row.selection
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("选中文字时") + " ·"
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
            TriggerButton {
                id: triggerBtn
                visible: row.showTriggerButton
                objectName: "triggerButton"
                editor: row.editor
                ruleRow: row.sourceRow
                triggerTitle: row.triggerButtonTitle
                triggerDisabled: row.triggerButtonDisabled
                app: row.app
                dpr: row.dpr
            }
            Text {
                id: triggerSep
                visible: row.showTriggerButton
                anchors.verticalCenter: parent.verticalCenter
                text: "·"
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
            ZoneButton {
                id: zoneBtn
                objectName: "zoneButton"
                editor: row.editor
                ruleRow: row.sourceRow
                whereTitle: row.whereTitle
                app: row.app
                dpr: row.dpr
            }
            Text {
                visible: row.actionNote.length > 0
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(0, metaRow.width
                    - (selectionLabel.visible ? selectionLabel.implicitWidth + metaRow.spacing : 0)
                    - (triggerBtn.visible ? triggerBtn.implicitWidth + triggerSep.implicitWidth + 2 * metaRow.spacing : 0)
                    - zoneBtn.implicitWidth - metaRow.spacing)
                elide: Text.ElideRight
                text: "· " + row.actionNote
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
        }
    }

    ActionButton {
        id: actionButton
        objectName: "ruleActionButton"
        anchors.right: removeButton.left
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        width: row.width < 560 ? 156 : 224 // the program page has half the width
        dpr: row.dpr
        open: row.picker.open && row.picker.anchor === actionButton
        asking: row.provisional
        unset: row.kind === "nothing"
        invalid: row.kind === "invalid"
        icon: row.provisional ? "ph:plus" : row.actionIcon
        text: row.provisional ? qsTr("选一个动作…") : row.kind === "nothing" ? qsTr("什么都不做") : row.actionTitle
        onClicked: row.askAction()
    }

    Item { // delete: shown while the pointer is on the row
        id: removeButton
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        width: 28
        height: 28
        visible: row.deleteShown

        Hook {
            id: removePart
            anchors.fill: parent
            part: Theme.keySurface
            hovered: removeArea.containsMouse
            pressed: removeArea.pressed
            flat: true
            corner: Theme.smallControlRadius
            role: "toolbar"
            dpr: row.dpr
        }
        Glyph {
            anchors.centerIn: parent
            anchors.verticalCenterOffset: removePart.out("contentOffsetY", 0)
            glyph: "ph:trash"
            size: 16
            color: removeArea.containsMouse ? Theme.danger : Theme.subtext
        }
        MouseArea {
            id: removeArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: row.editor.remove(row.sourceRow, row.app)
        }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("删除这个手势")
    }
}
