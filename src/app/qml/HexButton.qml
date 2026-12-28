import QtQuick
import WinShun

// Toggles between the file-info card and the read-only hex dump for binary
// files (GitHub #895).
FlatButton {
    id: button
    required property FilePreview preview
    property QtObject tipHost: null
    property bool showLabel: false
    property real tipFloor: 0

    objectName: "previewHex"
    visible: preview.hexAvailable
    flat: true
    glyph: preview.hexMode ? "ph:info" : "ph:binary"
    readonly property string label: preview.hexMode ? qsTr("信息") : qsTr("十六进制")
    text: showLabel ? label : ""
    Accessible.name: preview.hexMode ? qsTr("返回文件信息") : qsTr("以十六进制查看文件内容")
    onClicked: {
        tip.dismiss()
        preview.toggleHex()
    }
    HoverTip {
        id: tip
        target: button.hovered ? button : null
        text: button.Accessible.name
        dpr: button.dpr
        host: button.tipHost
        floor: button.tipFloor
    }
}
