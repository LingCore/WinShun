pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The reading model (ws::OcrModel), under 增强文字识别 once that is
// installed: the larger one downloaded on request, in use while installed,
// removable; or a model of the user's own, picked as a file, before both.
SettingRow {
    id: row

    required property OcrModel ocrModel
    signal copyRequested(string text) // 复制下载地址: the model file's address, for the clipboard
    objectName: "preciseOcrRow"
    sub: true
    title: qsTr("高精度识别模型")
    keywords: qsTr("识字;OCR;日语;日文;假名;繁体;生僻字;高精度;模型;下载;Japanese;traditional;model").split(";")
    property bool ready: true // 增强文字识别 is installed: shown without it too, saying what comes first
    // A language picked in the row below is read with as a model of the
    // user's is, and is that row's to show and take away.
    readonly property bool own: ocrModel.ownName.length > 0 && ocrModel.language.length === 0
    description: !ready ? qsTr("先安装上面的“增强文字识别”。装好后可以在这里加装能认日文、繁体字的较大模型。")
        : ocrModel.status.length > 0 ? ocrModel.status
        : own ? qsTr("正在使用你自己的模型 %1：截图识别、剪贴板图片和图片搜索都用它。移除后回到原来的模型。").arg(ocrModel.ownName)
        : ocrModel.installed && ocrModel.language.length > 0 ? qsTr("已安装。现在按下一行选的语言来认；那里选“不用”后就用它。")
        : ocrModel.installed ? qsTr("已安装并在使用：截图识别、剪贴板图片和图片搜索都用它，剪贴板里的图片会重新识别一遍。")
        : qsTr("能认日文、繁体字和更多生僻字，中英文小字也更准；每张图多花约 0.2 秒。需下载%1，可随时移除。").arg(ocrModel.downloadSize)

    FlatButton {
        dpr: row.dpr
        objectName: "preciseOcrButton"
        text: row.own ? qsTr("移除自己的模型") : row.ocrModel.installed ? qsTr("移除") : row.ocrModel.busy ? qsTr("取消") : qsTr("下载并安装")
        enabled: row.ready && !row.ocrModel.languageBusy && (!row.ocrModel.busy || (!row.own && !row.ocrModel.installed))
        onClicked: row.own ? row.ocrModel.removeOwn() : row.ocrModel.installed ? row.ocrModel.remove()
                 : row.ocrModel.busy ? row.ocrModel.cancel() : row.ocrModel.download()
    }

    body: [
        Rectangle {
            visible: row.ocrModel.busy
            width: parent.width
            height: 4
            radius: Theme.progressRadius
            color: Theme.track
            Rectangle {
                width: parent.width * row.ocrModel.progress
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
                objectName: "installLocalPreciseOcr"
                visible: !row.ocrModel.installed && !row.own
                text: qsTr("从本地安装模型文件…")
                enabled: row.ready && !row.ocrModel.working
                onClicked: row.ocrModel.installLocal()
            }
            FlatButton {
                dpr: row.dpr
                id: ownButton
                objectName: "chooseOwnOcrModel"
                text: row.own ? qsTr("换一个自己的模型…") : qsTr("用自己下载的模型…")
                enabled: row.ready && !row.ocrModel.working
                onClicked: row.ocrModel.chooseOwn()
                // What can be picked, said where it is asked for.
                HoverTip {
                    target: ownButton.hovered ? ownButton : null
                    essential: true
                    maxWidth: 360
                    dpr: row.dpr
                    text: qsTr("PP-OCR 的文字识别（rec）模型，ONNX 格式，比如 PP-OCRv6 medium、PP-OCRv5 server 或韩文等其他语言的模型。没带字典的，把字典改成和模型同名的 .txt 放在旁边。")
                }
            }
            // Last, as in the rows beside this one: the address of the file 从本地安装 takes.
            CopyLinkButton {
                dpr: row.dpr
                objectName: "copyPreciseOcrLink"
                visible: !row.ocrModel.installed && !row.own
                tip: qsTr("这台电脑连不上网时：在能上网的电脑上打开这个地址下载，把文件拷过来，再点“从本地安装模型文件”选它。")
                onClicked: row.copyRequested(row.ocrModel.link)
            }
        }
    ]
}
