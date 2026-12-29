import QtQuick
import WinShun

// One place on the capture toolbar for several buttons of a kind (设置 ›
// 工具条 › 同类按钮合在一起, GitHub #790), with a small mark in its corner. It
// shows one of them, `face`, and a click is a click on that one: the one in
// use every day takes no more clicks than a button of its own. The others
// are in a list by it (CaptureFamilyMenu) as soon as the pointer rests on it,
// so picking one is one click too. Held or pressed with the right button, the
// list comes at once: a pen and a finger have no pointer to rest.
Item {
    id: family

    required property var members // ids, in the toolbar's order
    required property string face
    required property CaptureToolbarButtons buttons
    required property CaptureFamilyMenu menu
    property bool checked: false // the face is the tool in hand
    property bool nearSelection: false // in the row next to the selection
    property int iconSize: 18
    property real dpr: 1
    signal clicked()
    signal rightClicked()

    readonly property bool open: menu !== null && menu.owner === family

    function snap(v) { return Math.round(v * dpr) / dpr }

    objectName: "captureFamily_" + members[0]
    Accessible.role: Accessible.ButtonMenu
    Accessible.name: buttons.names[face] ?? face
    Accessible.description: qsTr("同类的还有：%1").arg(members.filter(id => id !== face).map(id => buttons.names[id] ?? id).join(qsTr("、")))
    Accessible.onPressAction: family.clicked()
    Component.onDestruction: menu?.forget(family)

    Hook {
        id: keyFace
        anchors.fill: parent
        part: Theme.keySurface
        flat: true
        role: "toolbar"
        hovered: area.containsMouse || family.open
        pressed: area.pressed
        checked: family.checked
        dpr: family.dpr
    }
    CaptureButtonIcon {
        id: icon
        x: family.snap((family.width - family.iconSize) / 2)
        y: family.snap((family.height - family.iconSize) / 2 + keyFace.out("contentOffsetY", 0))
        buttons: family.buttons
        button: family.face
        size: family.iconSize
        color: keyFace.out("foreground", family.checked ? Theme.accentText : Theme.text)
    }
    // The corner's mark: a small triangle, a row of device pixels after
    // another, each one longer. Sharp at every scale.
    Column {
        readonly property int lines: Math.round(4 * family.dpr)
        objectName: "captureFamilyMark"
        x: family.width - width - 4
        y: family.height - height - 5 + keyFace.out("contentOffsetY", 0)
        width: lines / family.dpr
        Repeater {
            model: parent.lines
            delegate: Rectangle {
                required property int index
                x: parent.width - width
                width: (index + 1) / family.dpr
                height: 1 / family.dpr
                color: icon.color
            }
        }
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        pressAndHoldInterval: 350
        onContainsMouseChanged: containsMouse ? family.menu?.restOn(family) : family.menu?.letGo(family)
        onPressAndHold: family.menu.show(family)
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton) {
                family.rightClicked()
                return
            }
            family.menu.dismiss() // not under the pointer again until it comes back
            family.clicked()
        }
    }
}
