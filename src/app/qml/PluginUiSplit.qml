pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Draggable horizontal or vertical split view (same interaction model as JsonWindow).
Item {
    id: root

    required property PluginUiController controller
    required property WindowFrame windowFrame
    required property var node
    required property real dpr
    required property Component nodeComponent

    readonly property bool vertical: String(node.orientation || "horizontal") === "vertical"
    readonly property int minFirst: Number(node.minFirst || 180)
    readonly property int minSecond: Number(node.minSecond || 220)
    property real ratio: Number(node.ratio || 0.4)

    readonly property real seamSize: seam.out("thickness", Theme.edge(dpr))
    readonly property real firstExtent: {
        const total = vertical ? height : width
        if (total <= seamSize + 20)
            return Math.max(0, total / 2)
        const avail = total - seamSize
        const lo = Math.min(minFirst, avail * 0.45)
        const hi = Math.max(lo, avail - Math.min(minSecond, avail * 0.45))
        return Math.round(Math.max(lo, Math.min(hi, avail * ratio)))
    }

    implicitWidth: 480
    implicitHeight: Number(node.height || 360)
    Accessible.role: Accessible.Grouping

    Item {
        id: firstPane
        x: 0
        y: 0
        width: root.vertical ? root.width : root.firstExtent
        height: root.vertical ? root.firstExtent : root.height
        clip: true
        property bool reserveScrollBar: false
        function syncScrollBar() { reserveScrollBar = firstScroll.visible }

        Flickable {
            id: firstFlick
            anchors.fill: parent
            anchors.rightMargin: root.vertical ? 0 : 8
            anchors.bottomMargin: root.vertical ? 8 : 0
            contentWidth: width
            contentHeight: firstChild.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            acceptedButtons: Qt.NoButton
            interactive: !firstChild.fillsViewport && contentHeight > height + 0.5

            ListWheelScroll {
                view: firstFlick
                animate: SystemTheme.animations
            }

            PluginUiSlot {
                id: firstChild
                readonly property bool fillsViewport: Boolean(root.node.first && (root.node.first.fill || root.node.first.type === "list" || root.node.first.type === "split"))
                width: Math.max(0, firstFlick.width - (firstPane.reserveScrollBar ? firstScroll.width : 0))
                height: fillsViewport ? firstFlick.height : implicitHeight
                node: root.node.first
                controller: root.controller
                windowFrame: root.windowFrame
                dpr: root.dpr
                nodeComponent: root.nodeComponent
                availableWidth: width
            }
        }

        ListScrollBar {
            id: firstScroll
            visible: !firstChild.fillsViewport && scrollable
            dpr: root.dpr
            flickable: firstFlick
            anchors.right: firstFlick.right
            anchors.top: firstFlick.top
            anchors.bottom: firstFlick.bottom
            onVisibleChanged: Qt.callLater(firstPane.syncScrollBar)
            Component.onCompleted: Qt.callLater(firstPane.syncScrollBar)
        }
    }

    Item {
        id: handle
        x: root.vertical ? 0 : root.firstExtent
        y: root.vertical ? root.firstExtent : 0
        width: root.vertical ? root.width : root.seamSize
        height: root.vertical ? root.seamSize : root.height

        Hook {
            id: seam
            anchors.fill: parent
            part: Theme.separator
            orientation: root.vertical ? Qt.Horizontal : Qt.Vertical
            dpr: root.dpr
        }

        MouseArea {
            anchors.fill: parent
            anchors.leftMargin: root.vertical ? 0 : -4
            anchors.rightMargin: root.vertical ? 0 : -4
            anchors.topMargin: root.vertical ? -4 : 0
            anchors.bottomMargin: root.vertical ? -4 : 0
            cursorShape: root.vertical ? Qt.SplitVCursor : Qt.SplitHCursor
            onPositionChanged: (mouse) => {
                if (!pressed)
                    return
                const pt = mapToItem(root, mouse.x, mouse.y)
                const total = root.vertical ? root.height : root.width
                if (total > 0)
                    root.ratio = Math.max(0.15, Math.min(0.85, (root.vertical ? pt.y : pt.x) / total))
            }
        }
    }

    Item {
        id: secondPane
        x: root.vertical ? 0 : root.firstExtent + root.seamSize
        y: root.vertical ? root.firstExtent + root.seamSize : 0
        width: root.vertical ? root.width : Math.max(0, root.width - x)
        height: root.vertical ? Math.max(0, root.height - y) : root.height
        clip: true
        property bool reserveScrollBar: false
        function syncScrollBar() { reserveScrollBar = secondScroll.visible }

        Flickable {
            id: secondFlick
            anchors.fill: parent
            anchors.leftMargin: root.vertical ? 0 : 10
            anchors.topMargin: root.vertical ? 10 : 0
            contentWidth: width
            contentHeight: secondChild.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            acceptedButtons: Qt.NoButton
            interactive: !secondChild.fillsViewport && contentHeight > height + 0.5

            ListWheelScroll {
                view: secondFlick
                animate: SystemTheme.animations
            }

            PluginUiSlot {
                id: secondChild
                readonly property bool fillsViewport: Boolean(root.node.second && (root.node.second.fill || root.node.second.type === "list" || root.node.second.type === "split"))
                width: Math.max(0, secondFlick.width - (secondPane.reserveScrollBar ? secondScroll.width : 0))
                height: fillsViewport ? secondFlick.height : implicitHeight
                node: root.node.second
                controller: root.controller
                windowFrame: root.windowFrame
                dpr: root.dpr
                nodeComponent: root.nodeComponent
                availableWidth: width
            }
        }

        ListScrollBar {
            id: secondScroll
            visible: !secondChild.fillsViewport && scrollable
            dpr: root.dpr
            flickable: secondFlick
            anchors.right: secondFlick.right
            anchors.top: secondFlick.top
            anchors.bottom: secondFlick.bottom
            onVisibleChanged: Qt.callLater(secondPane.syncScrollBar)
            Component.onCompleted: Qt.callLater(secondPane.syncScrollBar)
        }
    }
}
