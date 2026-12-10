import QtQuick
import WinShun

// Beside an end of a row that scrolls sideways (RowWheel), while there is
// more past it: a caret that says so, and turns the row when clicked.
Item {
    id: end

    required property RowWheel wheel
    property bool forward: false // the right end; else the left one

    readonly property Flickable view: wheel.view
    readonly property real dpr: Screen.devicePixelRatio

    objectName: view.objectName + (forward ? "Forward" : "Back")
    width: 14
    visible: view.visible && view.contentWidth > view.width
             && (forward ? view.contentX - view.originX < view.contentWidth - view.width - 0.5
                         : view.contentX - view.originX > 0.5)
    Accessible.role: Accessible.Button
    Accessible.name: forward ? qsTr("向右查看更多") : qsTr("向左查看更多")
    Accessible.onPressAction: wheel.turn((forward ? 1 : -1) * view.width * 0.7)

    Glyph {
        x: Theme.snap((end.width - width) / 2, end.dpr)
        y: Theme.snap((end.height - height) / 2, end.dpr)
        glyph: end.forward ? "ph:caret-right" : "ph:caret-left"
        size: 12
        color: area.containsMouse ? Theme.text : Theme.subtext
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: end.wheel.turn((end.forward ? 1 : -1) * end.view.width * 0.7)
    }
}
