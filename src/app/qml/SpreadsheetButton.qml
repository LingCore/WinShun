import QtQuick
import WinShun

FlatButton {
    id: button
    required property FilePreview preview
    property bool showLabel: false
    property real tipFloor: 0

    objectName: "previewSpreadsheet"
    visible: preview.spreadsheet
    flat: true
    glyph: preview.tableMode ? "ph:file-xls" : "ph:table"
    readonly property string label: preview.tableMode ? qsTr("返回预览") : qsTr("表格")
    text: showLabel ? label : ""
    Accessible.name: preview.tableMode ? qsTr("返回文件预览") : qsTr("以表格查看，可选中和复制单元格")
    onClicked: {
        tip.dismiss()
        preview.toggleTable()
    }
    HoverTip {
        id: tip
        target: button.hovered ? button : null
        text: button.Accessible.name
        dpr: button.dpr
        host: button.preview
        floor: button.tipFloor
    }
}
