pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// One button of the selection bar (a "bar:" rule), a row of its list: what it
// does as the control that changes it, then moved left or right on the bar,
// or taken off it.
Item {
    id: row

    // The rules model's roles, and where the row stands in the list.
    required property int index
    required property int sourceRow
    required property string kind
    required property string actionTitle
    required property string actionIcon
    required property string actionId
    required property string actionFlags
    required property bool provisional // just added: not kept until it has an action
    required property string name

    required property GestureEditor editor
    required property ActionPicker picker
    property int count: 1
    property real dpr: Screen.devicePixelRatio
    readonly property real edge: Theme.edge(row.dpr)

    function askAction() {
        row.picker.ask(actionButton,
            { kind: row.provisional ? "none" : row.kind, id: row.actionId, flags: row.actionFlags, name: row.name },
            (kind, value, name) => {
                if (kind === "nothing") // a button that does nothing is no button
                    row.editor.removeBarButton(row.sourceRow)
                else
                    row.editor.setAction(row.sourceRow, kind, value, "", name)
            },
            () => { if (row.provisional) row.editor.discardProvisional() },
            (name) => row.editor.setName(row.sourceRow, name, ""))
    }

    width: parent ? parent.width : 0
    height: Theme.snap(48, row.dpr)

    Hook { // separates rows inside a card
        x: row.edge
        width: parent.width - 2 * row.edge
        height: row.edge
        part: Theme.separator
        extra: ({ card: true })
        orientation: Qt.Horizontal
        dpr: row.dpr
    }

    ActionButton {
        id: actionButton
        objectName: "barActionButton"
        x: 18
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(260, parent.width - 18 - tools.width - 24)
        dpr: row.dpr
        open: row.picker.open && row.picker.anchor === actionButton
        asking: row.provisional
        icon: row.provisional ? "ph:plus" : row.actionIcon
        text: row.provisional ? qsTr("选一个动作") : row.name.length > 0 ? row.name : row.actionTitle
        onClicked: row.askAction()
    }

    Text {
        anchors.left: actionButton.right
        anchors.leftMargin: 12
        anchors.right: tools.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        visible: !row.provisional && row.kind === "builtin" && row.actionId === "websearch" && width >= 60
        text: qsTr("选中网址直接打开")
        textFormat: Text.PlainText
        color: Theme.subtext
        font.pixelSize: Theme.fontCaption
        elide: Text.ElideRight
    }

    Row {
        id: tools
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
        visible: !row.provisional

        FlatButton {
            objectName: "barLeft"
            dpr: row.dpr
            flat: true
            implicitWidth: 28
            implicitHeight: 28
            glyph: "ph:arrow-up"
            glyphSize: 16
            enabled: row.index > 0
            Accessible.name: qsTr("往前移")
            onClicked: row.editor.moveBarButton(row.sourceRow, -1)
        }
        FlatButton {
            objectName: "barRight"
            dpr: row.dpr
            flat: true
            implicitWidth: 28
            implicitHeight: 28
            glyph: "ph:arrow-down"
            glyphSize: 16
            enabled: row.index < row.count - 1
            Accessible.name: qsTr("往后移")
            onClicked: row.editor.moveBarButton(row.sourceRow, 1)
        }
        FlatButton {
            objectName: "barRemove"
            dpr: row.dpr
            flat: true
            implicitWidth: 28
            implicitHeight: 28
            glyph: "ph:trash"
            glyphSize: 16
            Accessible.name: qsTr("删除这个按钮")
            onClicked: row.editor.removeBarButton(row.sourceRow)
        }
    }
}
