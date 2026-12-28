pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Monospace read-only code/output viewer with language label and one-click copy.
Item {
    id: root

    required property PluginUiController controller
    required property var node
    required property real dpr

    readonly property string codeText: String(controller.patchSeq >= 0 ? controller.nodeProp(node, "text", "") : "")
    readonly property string language: String(controller.patchSeq >= 0 ? controller.nodeProp(node, "language", "") : "")
    readonly property bool copyable: Boolean(controller.patchSeq >= 0 ? controller.nodeProp(node, "copyable", true) : true)
    readonly property int maxHeight: Number(controller.patchSeq >= 0 ? controller.nodeProp(node, "maxHeight", 260) : 260)
    readonly property bool hasHeader: language.length > 0 || copyable

    readonly property real headerHeight: hasHeader ? 34 : 0
    readonly property real textHeight: Math.max(44, Math.min(maxHeight, editor.implicitHeight + 18))

    implicitWidth: 320
    implicitHeight: Theme.snapUp(headerHeight + (hasHeader ? headerSeam.height : 0) + textHeight + Theme.edge(dpr) * 2, dpr)
    Accessible.role: Accessible.Grouping
    Accessible.name: language.length > 0 ? language : qsTr("代码内容")

    Hook {
        anchors.fill: parent
        part: Theme.cardPart
        corner: Theme.controlRadius
        extra: ({ inset: true })
        dpr: root.dpr
    }

    Item {
        id: header
        visible: root.hasHeader
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: root.headerHeight

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: root.language.length > 0 ? root.language : qsTr("输出")
            textFormat: Text.PlainText
            font.pixelSize: Theme.fontCaption
            font.weight: Font.Medium
            color: Theme.subtext
        }

        FlatButton {
            objectName: root.node && root.node.id ? ("pluginUiCopy_" + root.node.id) : ""
            visible: root.copyable
            anchors.right: parent.right
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            dpr: root.dpr
            implicitHeight: 26
            fontSize: Theme.fontCaption
            glyphSize: 14
            flat: true
            role: "toolbar"
            glyph: "ph:copy"
            text: qsTr("复制")
            enabled: root.codeText.length > 0
            onClicked: root.controller.copyText(root.codeText)
        }
    }

    Hook {
        id: headerSeam
        visible: root.hasHeader
        anchors.top: header.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: Theme.edge(root.dpr)
        anchors.rightMargin: Theme.edge(root.dpr)
        height: visible ? headerSeam.out("thickness", Theme.edge(root.dpr)) : 0
        part: Theme.separator
        dpr: root.dpr
    }

    Flickable {
        id: flick
        anchors.top: root.hasHeader ? headerSeam.bottom : parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: Theme.edge(root.dpr)
        clip: true
        contentWidth: width
        contentHeight: editor.implicitHeight + 18
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height + 0.5

        ListWheelScroll {
            view: flick
            animate: SystemTheme.animations
        }

        TextEdit {
            id: editor
            x: 12
            y: 9
            width: Math.max(0, flick.width - 28)
            readOnly: true
            selectByMouse: true
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.WrapAnywhere
            text: root.codeText
            color: Theme.text
            selectionColor: Theme.textSelection
            selectedTextColor: Theme.text
            font.family: "Cascadia Mono, Consolas, Courier New"
            font.pixelSize: Math.max(12, Theme.fontBody - 1)
        }
    }

    ListScrollBar {
        id: scrollBar
        dpr: root.dpr
        flickable: flick
        anchors.right: parent.right
        anchors.rightMargin: 2
        anchors.top: flick.top
        anchors.bottom: flick.bottom
    }
}
