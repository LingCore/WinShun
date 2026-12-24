pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// Toggles the left page-thumbnail sidebar for multi-page PDF previews.
FlatButton {
    id: button

    required property FilePreview preview
    property bool available: true
    property QtObject tipHost: null
    property real tipFloor: 0
    readonly property bool active: preview.pdfThumbnails

    objectName: "previewPdfThumbsToggle"
    visible: available && preview.kind === FilePreview.Pages && preview.pages.pageCount > 1
    flat: true
    glyph: active ? "ph-fill:sidebar-simple" : "ph:sidebar-simple"
    Accessible.name: active ? qsTr("隐藏页面缩略图") : qsTr("显示页面缩略图")
    onClicked: {
        thumbsTip.dismiss()
        preview.togglePdfThumbnails()
    }

    HoverTip {
        id: thumbsTip
        target: button.hovered ? button : null
        text: button.Accessible.name
        dpr: button.dpr
        host: button.tipHost
        floor: button.tipFloor
    }
}
