pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The list by a toolbar button that stands for several (CaptureFamilyButton,
// GitHub #790): each with its icon, its name and its key, the one the button
// shows marked. It comes while the pointer rests on the button or after a
// press held there, goes a moment after the pointer left both, and lies on
// the window over everything, out of the toolbar's other row: towards the
// selection from the row next to it, away from it from the other.
Item {
    id: menu

    required property Item area // the window's content, which it lies on
    required property CaptureToolbarButtons buttons
    property var keyOf: (id) => "" // a button's key, as its tip has it
    property bool opensDown: true // the toolbar lies below the selection
    property bool allowed: true // off: closed, and stays so
    property real dpr: 1
    signal picked(string id)

    property CaptureFamilyButton owner: null
    readonly property var members: owner !== null ? owner.members : []

    readonly property int pad: 4
    readonly property int rowHeight: 34
    readonly property int gap: 8 // off the button: past the toolbar's card, and a little
    readonly property int margin: 4 // off the window's edge

    function snap(v) { return Math.round(v * dpr) / dpr }

    function show(button) {
        resting.stop()
        leaving.stop()
        if (!allowed)
            return
        owner = button
        // Placed as it is opened: the toolbar stays where it is meanwhile.
        const at = button.mapToItem(area, 0, 0)
        const above = at.y - gap - height
        const below = at.y + button.height + gap
        const up = button.nearSelection === opensDown
        const fits = (y) => y >= margin && y + height <= area.height - margin
        x = snap(Math.max(margin, Math.min(at.x - pad, area.width - width - margin)))
        y = snap(fits(up ? above : below) || !fits(up ? below : above) ? (up ? above : below) : (up ? below : above))
    }
    function dismiss() {
        resting.stop()
        leaving.stop()
        owner = null
    }
    // The pointer on a button: its list after a moment. So too with another's
    // open: on the way into a list the pointer crosses the buttons beside its own.
    function restOn(button) {
        if (owner === button) {
            leaving.stop()
            return
        }
        resting.button = button
        resting.restart()
    }
    function letGo(button) {
        if (resting.button === button)
            resting.stop()
        if (owner === button && !within.hovered)
            leaving.restart()
    }
    function forget(button) { // the toolbar made anew
        if (resting.button === button) {
            resting.stop()
            resting.button = null
        }
        if (owner === button)
            owner = null
    }
    onAllowedChanged: if (!allowed) dismiss()

    objectName: "captureFamilyMenu"
    visible: owner !== null
    // As wide as its longest line.
    width: {
        let widest = 0
        for (let i = 0; i < lines.count; ++i) {
            const line = lines.itemAt(i)
            if (line)
                widest = Math.max(widest, line.needs)
        }
        return Math.ceil(widest) + 2 * pad
    }
    height: members.length * rowHeight + 2 * pad
    Accessible.role: Accessible.PopupMenu
    Accessible.name: qsTr("同类的按钮")

    Timer {
        id: resting
        property CaptureFamilyButton button: null
        interval: 200 // just before a tip would come
        onTriggered: if (button !== null) menu.show(button)
    }
    Timer {
        id: leaving
        interval: 250 // long enough to cross from the button to the list
        onTriggered: menu.owner = null // this list only: another button's may be on its way
    }
    HoverHandler {
        id: within
        onHoveredChanged: {
            if (hovered) {
                resting.stop()
                leaving.stop()
            } else {
                leaving.restart()
            }
        }
    }

    Hook { // the style's floating panel (Theme.menuFrame)
        anchors.fill: parent
        part: Theme.menuFrame
        extra: ({ floating: true })
        dpr: menu.dpr
    }
    MouseArea { // nothing here reaches the picture beneath
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.ArrowCursor
        onWheel: (wheel) => { wheel.accepted = true }
    }

    Column {
        x: menu.pad
        y: menu.pad
        width: menu.width - 2 * menu.pad

        Repeater {
            id: lines
            model: menu.members

            delegate: Item {
                id: line

                required property string modelData
                readonly property bool shown: menu.owner !== null && menu.owner.face === modelData
                readonly property string key: menu.keyOf(modelData)
                readonly property real needs: 10 + icon.width + 10 + name.implicitWidth + (key.length > 0 ? 24 + keyText.implicitWidth : 0) + 12

                objectName: "captureFamilyMenu_" + modelData
                width: parent ? parent.width : 0
                height: menu.rowHeight
                Accessible.role: Accessible.MenuItem
                Accessible.name: name.text
                Accessible.onPressAction: menu.pick(line.modelData)

                Hook { // the style's row highlight (Theme.rowHighlight)
                    id: highlight
                    anchors.fill: parent
                    part: Theme.rowHighlight
                    hovered: area.containsMouse
                    selected: line.shown
                    role: "menu"
                    dpr: menu.dpr
                }
                CaptureButtonIcon {
                    id: icon
                    x: 10
                    y: menu.snap((line.height - height) / 2)
                    buttons: menu.buttons
                    button: line.modelData
                }
                Text {
                    id: name
                    x: icon.x + icon.width + 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: menu.buttons.names[line.modelData] ?? line.modelData
                    color: Theme.text
                    font.pixelSize: Theme.fontCaption
                }
                Text {
                    id: keyText
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: line.key
                    color: Theme.subtext
                    font.pixelSize: Theme.fontCaption
                }
                MouseArea {
                    id: area
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.ArrowCursor
                    onClicked: menu.pick(line.modelData)
                }
            }
        }
    }

    function pick(id) {
        dismiss()
        picked(id)
    }
}
