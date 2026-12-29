pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The list by a toolbar button that stands for several (CaptureFamilyButton,
// GitHub #790): each with its icon, its name and its key, the one the button
// shows marked.
CaptureButtonPopup {
    id: menu

    required property CaptureToolbarButtons buttons
    property var keyOf: (id) => "" // a button's key, as its tip has it
    signal picked(string id)

    readonly property CaptureFamilyButton family: owner as CaptureFamilyButton
    readonly property var members: family !== null ? family.members : []
    nearSelection: family !== null && family.nearSelection

    readonly property int pad: 4
    readonly property int rowHeight: 34

    objectName: "captureFamilyMenu"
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
                readonly property bool shown: menu.family !== null && menu.family.face === modelData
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
