import QtQuick
import WinShun

// Between the pages of a PDF Win顺 draws and its text, which can be picked and
// copied (GitHub #813): beside the preview's other buttons, for those only.
FlatButton {
    id: button

    required property FilePreview preview
    readonly property bool pages: preview.kind === FilePreview.Pages

    objectName: "previewPdfText"
    visible: preview.paged
    flat: true
    glyph: pages ? "ph:text-t" : "ph:file-pdf"
    Accessible.name: pages ? qsTr("只看文字，可以选中和复制") : qsTr("按原样显示")
    onClicked: preview.togglePages()

    HoverTip {
        target: button.hovered ? button : null
        text: button.Accessible.name
        dpr: button.dpr
    }
}
