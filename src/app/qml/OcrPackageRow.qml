pragma ComponentBehavior: Bound
import QtQuick
import WinShun

SettingRow {
    id: row

    required property OcrPackage ocrPackage
    signal copyRequested(string text) // 复制下载地址: the package's address, for the clipboard
    objectName: "enhancedOcrRow"
    title: qsTr("增强文字识别")
    keywords: qsTr("识字;OCR;图片文字;模型;离线;增强;下载;recognition;offline").split(";")
    description: ocrPackage.status.length > 0 ? ocrPackage.status
        : qsTr("提升截图和中英文图片的识别效果。下载 %1，安装后可离线使用；未安装时，剪贴板使用 Windows 支持的识别语言。").arg(ocrPackage.downloadSize)
    bodyShown: !ocrPackage.available

    FlatButton {
        dpr: row.dpr
        objectName: "downloadEnhancedOcr"
        visible: !row.ocrPackage.available
        text: row.ocrPackage.busy ? qsTr("取消") : qsTr("下载并安装")
        onClicked: row.ocrPackage.busy ? row.ocrPackage.cancel() : row.ocrPackage.download()
    }

    body: [
        Rectangle {
            visible: row.ocrPackage.busy
            width: parent.width
            height: 4
            radius: Theme.progressRadius
            color: Theme.track
            Rectangle {
                width: parent.width * row.ocrPackage.progress
                height: parent.height
                radius: parent.radius
                color: Theme.accent
            }
        },
        Flow {
            width: parent.width
            spacing: 8
            FlatButton {
                dpr: row.dpr
                objectName: "installLocalEnhancedOcr"
                text: qsTr("从本地安装增强识别包…")
                enabled: !row.ocrPackage.busy
                onClicked: row.ocrPackage.installLocal()
            }
            // This computer cannot go online (GitHub #595): the address to
            // fetch the package from on one that can.
            CopyLinkButton {
                dpr: row.dpr
                objectName: "copyEnhancedOcrLink"
                tip: qsTr("这台电脑连不上网时：在能上网的电脑上打开这个地址下载，把文件拷过来，再点“从本地安装增强识别包”选它。")
                onClicked: row.copyRequested(row.ocrPackage.link)
            }
        }
    ]
}
