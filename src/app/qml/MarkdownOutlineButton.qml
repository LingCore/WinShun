pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// Toggles the left heading-outline sidebar for Markdown previews (#843).
FlatButton {
    id: button

    required property FilePreview preview
    property bool available: true
    property QtObject tipHost: null
    property real tipFloor: 0
    readonly property bool active: preview.markdownOutline

    objectName: "previewMarkdownOutlineToggle"
    visible: available && preview.markdownRendered && preview.markdownHeadings.length >= 2
    flat: true
    glyph: active ? "ph-fill:sidebar-simple" : "ph:sidebar-simple"
    Accessible.name: active ? qsTr("隐藏目录") : qsTr("显示目录")
    onClicked: {
        outlineTip.dismiss()
        preview.toggleMarkdownOutline()
    }

    HoverTip {
        id: outlineTip
        target: button.hovered ? button : null
        text: button.Accessible.name
        dpr: button.dpr
        host: button.tipHost
        floor: button.tipFloor
    }
}
