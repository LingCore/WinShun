pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// 设置 › 工具条 (GitHub #579): the capture toolbar's two rows as they stand,
// to be put in order and switched. A button held and dragged goes to another
// place, in its row or the other, the rest making way; a click leaves it off
// the toolbar or puts it back (its key works all the same). With the keyboard:
// the arrows go from button to button, Space or Enter switches the one they
// are on, Ctrl with an arrow moves it. The grip and 选择, which stay first,
// are not shown.
//
// One key for each button, made once and never anew: a key only changes its
// place (placeOf), so a drop, the settings' answer to it and 恢复默认 all glide.
Item {
    id: editor

    // The rows as the settings have them, "rect,ellipse,…|line,…"
    // (CaptureSettings.captureToolbarOrder), and the ids left off.
    property string order
    property var hidden: []
    property real dpr: Screen.devicePixelRatio
    signal moved(string order)
    signal toggled(string id, bool shown)

    readonly property CaptureToolbarButtons buttons: CaptureToolbarButtons {}
    readonly property var rows: {
        const parts = order.split("|").map(row => row.split(",").filter(id => id.length > 0))
        return [parts[0] ?? [], parts[1] ?? []]
    }
    // Every button, in an order of their own that no move changes (the Repeater's model).
    property var ids: []
    function takeRows() {
        const all = rows[0].concat(rows[1]).sort()
        if (all.join() !== ids.join())
            ids = all
        if (rows[0].indexOf(current) < 0 && rows[1].indexOf(current) < 0)
            current = rows[0][0] ?? rows[1][0] ?? ""
    }
    onRowsChanged: takeRows()

    // ---- geometry, logical px: the toolbar's own (AnnotateToolbar) ----
    readonly property int pad: 4
    readonly property int keyHeight: 36
    readonly property int iconSize: 18
    // A key and the gap after it: the toolbar's 32 and 4 while the longer
    // row fits the page, closer together when it does not (a narrow window,
    // or most of the buttons in one row), down to the icons side by side.
    readonly property int longest: Math.max(shownRows[0].length, shownRows[1].length, 1)
    readonly property int pitch: Math.max(iconSize + 1, Math.min(36, Math.floor((width - 2 * pad) / longest)))
    readonly property int gap: pitch >= 36 ? 4 : pitch >= 26 ? 2 : 1
    readonly property int keyWidth: pitch - gap
    readonly property int cardHeight: keyHeight + 2 * pad
    readonly property int rowGap: 4

    function snap(v: real): real { return Math.round(v * dpr) / dpr }
    function cardWidth(count: int): real { return 2 * pad + Math.max(1, count) * pitch - gap }

    // ---- the drag ----
    property string dragId: ""
    property int dragRow: 0
    property int dragIndex: 0
    property real pointerX: 0 // the pointer, in this item
    property real pointerY: 0
    property real grabX: 0 // where on the key it was taken
    property real grabY: 0
    // The rows as they are shown: with the key dragged where it would be let go.
    readonly property var shownRows: {
        if (dragId.length === 0)
            return rows
        const out = rows.map(row => row.filter(id => id !== dragId))
        out[dragRow].splice(Math.min(dragIndex, out[dragRow].length), 0, dragId)
        return out
    }
    function placeOf(id: string): var {
        for (let row = 0; row < shownRows.length; ++row) {
            const index = shownRows[row].indexOf(id)
            if (index >= 0)
                return { row: row, index: index }
        }
        return { row: 0, index: 0 }
    }
    // Where the key dragged would go: the row the pointer is in, the place its left edge is nearest.
    function aim() {
        const row = pointerY < cardHeight + rowGap / 2 ? 0 : 1
        const others = rows[row].filter(id => id !== dragId).length
        dragRow = row
        dragIndex = Math.max(0, Math.min(others, Math.round((pointerX - grabX - pad) / pitch)))
    }
    function beginDrag(id: string, grab: point, pointer: point) {
        grabX = grab.x
        grabY = grab.y
        pointerX = pointer.x
        pointerY = pointer.y
        const place = placeOf(id)
        dragRow = place.row
        dragIndex = place.index
        dragId = id
        current = id
        aim()
    }
    function endDrag(cancelled: bool) {
        if (dragId.length === 0)
            return
        const to = cancelled ? rows : shownRows
        dragId = ""
        commit(to)
    }
    function commit(to: var) {
        const text = to.map(row => row.join(",")).join("|")
        if (text !== rows.map(row => row.join(",")).join("|"))
            moved(text)
    }

    // ---- the keyboard ----
    property string current: ""
    // The key `current` one step on: along its row, or to the other row.
    function step(dx: int, dy: int, carry: bool) {
        const at = placeOf(current)
        if (carry) { // Ctrl: the button goes along
            const to = rows.map(row => row.filter(id => id !== current))
            const row = Math.max(0, Math.min(1, at.row + dy))
            to[row].splice(Math.max(0, Math.min(to[row].length, at.index + dx)), 0, current)
            commit(to)
            return
        }
        const row = Math.max(0, Math.min(1, at.row + dy))
        const line = rows[row]
        if (line.length > 0)
            current = line[Math.max(0, Math.min(line.length - 1, at.index + dx))]
    }

    implicitHeight: 2 * cardHeight + rowGap
    activeFocusOnTab: true
    Accessible.role: Accessible.List
    Accessible.name: qsTr("工具条上的按钮")
    Accessible.description: qsTr("方向键选按钮，空格显示或隐藏，Ctrl 加方向键移动")
    Keys.onPressed: (event) => {
        const dx = event.key === Qt.Key_Left ? -1 : event.key === Qt.Key_Right ? 1 : 0
        const dy = event.key === Qt.Key_Up ? -1 : event.key === Qt.Key_Down ? 1 : 0
        if (dx !== 0 || dy !== 0) {
            step(dx, dy, (event.modifiers & Qt.ControlModifier) !== 0)
            event.accepted = true
        } else if ((event.key === Qt.Key_Space || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && current.length > 0) {
            toggled(current, hidden.indexOf(current) >= 0)
            event.accepted = true
        } else if (event.key === Qt.Key_Escape && dragId.length > 0) {
            endDrag(true)
            event.accepted = true
        }
    }

    // Enabled once the keys stand where they belong: none glides in from the corner as the page is made.
    property bool settled: false
    Component.onCompleted: {
        takeRows()
        Qt.callLater(() => { editor.settled = true })
    }

    Repeater { // the two rows' cards, each as wide as its buttons
        model: 2

        delegate: Rectangle {
            required property int index

            objectName: "captureToolbarEditorRow" + index
            y: index * (editor.cardHeight + editor.rowGap)
            width: editor.cardWidth(editor.shownRows[index].length)
            height: editor.cardHeight
            radius: Theme.controlRadius
            color: Theme.control
            border.width: Theme.edge(editor.dpr)
            border.color: Theme.controlBorder
            Behavior on width {
                enabled: editor.settled && SystemTheme.animations
                NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
            }
        }
    }

    property Item hoveredKey: null

    Repeater {
        model: editor.ids

        delegate: Item {
            id: key

            required property string modelData
            readonly property string button: modelData
            readonly property var place: editor.placeOf(button)
            readonly property bool dragged: editor.dragId === button
            readonly property bool off: editor.hidden.indexOf(button) >= 0
            readonly property bool primary: button === "copy" && !off // the toolbar's filled key
            readonly property string name: editor.buttons.names[button] ?? button
            readonly property real restX: editor.snap(editor.pad + place.index * editor.pitch) // whole device pixels: the icon stays sharp
            readonly property real restY: place.row * (editor.cardHeight + editor.rowGap) + editor.pad

            objectName: "captureToolbarEditorKey_" + button
            width: editor.keyWidth
            height: editor.keyHeight
            x: dragged ? editor.snap(Math.max(0, Math.min(editor.width - width, editor.pointerX - editor.grabX))) : restX
            y: dragged ? editor.snap(Math.max(0, Math.min(editor.height - height, editor.pointerY - editor.grabY))) : restY
            z: dragged ? 2 : 0
            Behavior on x {
                enabled: editor.settled && !key.dragged && SystemTheme.animations
                NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
            }
            Behavior on y {
                enabled: editor.settled && !key.dragged && SystemTheme.animations
                NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
            }
            Accessible.role: Accessible.CheckBox
            Accessible.name: name
            Accessible.checkable: true
            Accessible.checked: !off
            Accessible.onToggleAction: editor.toggled(button, off)
            Accessible.onPressAction: editor.toggled(button, off)

            Hook { // the toolbar's key (Theme.keySurface), flat until the pointer is on it
                id: face
                anchors.fill: parent
                part: Theme.keySurface
                role: "toolbar"
                flat: !key.primary
                highlighted: key.primary
                hovered: area.containsMouse || key.dragged
                pressed: area.pressed || key.dragged
                dpr: editor.dpr
            }
            Loader { // its icon, faint while it is left off
                x: editor.snap((key.width - editor.iconSize) / 2)
                y: editor.snap((key.height - editor.iconSize) / 2 + face.out("contentOffsetY", 0))
                opacity: key.off ? 0.35 : 1
                sourceComponent: editor.buttons.isTool(key.button) ? toolIcon : actionIcon

                Component {
                    id: toolIcon
                    AnnotateToolIcon {
                        kind: editor.buttons.toolKinds[key.button]
                        size: editor.iconSize
                        color: face.out("foreground", Theme.text)
                    }
                }
                Component {
                    id: actionIcon
                    Glyph {
                        width: editor.iconSize
                        height: editor.iconSize
                        glyph: editor.buttons.glyphs[key.button] ?? ""
                        size: editor.iconSize
                        color: face.out("foreground", key.primary ? Theme.accentText : Theme.text)
                    }
                }
            }
            Rectangle { // the keyboard is on this one
                anchors.fill: parent
                visible: editor.activeFocus && editor.current === key.button
                radius: Theme.controlRadius
                color: "transparent"
                border.width: 2
                border.color: Theme.text
            }

            MouseArea {
                id: area
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onContainsMouseChanged: {
                    if (containsMouse)
                        editor.hoveredKey = key
                    else if (editor.hoveredKey === key)
                        editor.hoveredKey = null
                }
                onClicked: {
                    editor.current = key.button
                    editor.toggled(key.button, key.off)
                }

                // Held and moved past the drag distance: the key goes with the pointer
                // and the click is called off. In the area, so it sees the press first.
                DragHandler {
                    objectName: "captureToolbarEditorDrag"
                    target: null
                    // A little more than Windows' few pixels: a click that wavers stays a click.
                    dragThreshold: Math.max(8, Qt.styleHints.startDragDistance)
                    cursorShape: Qt.ClosedHandCursor
                    onActiveChanged: {
                        if (active)
                            editor.beginDrag(key.button, key.mapFromItem(null, centroid.scenePressPosition),
                                             editor.mapFromItem(null, centroid.scenePosition))
                        else
                            editor.endDrag(false)
                    }
                    onCentroidChanged: {
                        if (!active)
                            return
                        const at = editor.mapFromItem(null, centroid.scenePosition)
                        editor.pointerX = at.x
                        editor.pointerY = at.y
                        editor.aim()
                    }
                    onCanceled: editor.endDrag(true)
                }
            }
        }
    }

    HoverTip {
        target: editor.dragId.length === 0 ? editor.hoveredKey : null
        text: !editor.hoveredKey ? "" : editor.hoveredKey.off ? qsTr("%1（已隐藏）").arg(editor.hoveredKey.name) : editor.hoveredKey.name
        dpr: editor.dpr
    }
}
