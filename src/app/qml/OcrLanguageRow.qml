pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// 识别其他语言 (ws::OcrModel's languages), under 增强文字识别: one picked is
// downloaded and read with by every reader instead of the Chinese models,
// 不用 goes back to them. Always there: without the package it says what to
// install first, so the place to add a language is found on any computer.
SettingRow {
    id: row

    required property OcrModel ocrModel
    property bool ready: true // 增强文字识别 is installed
    signal copyRequested(string text) // 复制下载地址: the model's address, after a download that failed
    objectName: "ocrLanguageRow"
    sub: true
    title: qsTr("识别其他语言")
    keywords: qsTr("语言;小语种;外语;识字;OCR;韩文;韩语;俄文;俄语;乌克兰;法文;法语;德文;德语;西班牙;泰文;泰语;希腊;印地;language;Korean;Russian;French;German;Spanish;Thai;Greek;Hindi").split(";")
    function nameOf(id: string): string {
        const found = ocrModel.languages.find(language => language.value === id)
        return found ? found.text : id
    }
    description: !ready ? qsTr("先安装上面的“增强文字识别”，再在这里选语言。")
        : ocrModel.languageStatus.length > 0 ? ocrModel.languageStatus
        : ocrModel.language.length > 0 ? qsTr("现在按“%1”来认：截图识别、剪贴板图片和图片搜索都用它，英文和数字照常；中文、日文认不出，选“不用”就换回来。").arg(nameOf(ocrModel.language))
        : ocrModel.ownName.length > 0 ? qsTr("正在使用你自己的模型（见上一行）；在这里选一种语言会换掉它。")
        : qsTr("截图、剪贴板图片和图片搜索共用。选韩、俄、泰文等（约 8–14 MB）后中文、日文认不出，随时可换回“不用”；日文和繁体字用上一行的高精度模型。")
    bodyShown: ocrModel.languageBusy || ocrModel.languageLink.length > 0

    FlatButton {
        dpr: row.dpr
        objectName: "cancelOcrLanguage"
        visible: row.ocrModel.languageBusy
        text: qsTr("取消")
        onClicked: row.ocrModel.cancel()
    }
    ChoiceBox {
        id: picker
        objectName: "ocrLanguagePicker"
        implicitWidth: 260
        implicitHeight: 36
        enabled: row.ready && !row.ocrModel.working
        model: row.ocrModel.languages
        textRole: "text"
        valueRole: "value"
        // What is in use; while one is downloading, the one picked.
        function sync() {
            if (!row.ocrModel.languageBusy)
                currentIndex = Math.max(0, row.ocrModel.languages.findIndex(language => language.value === row.ocrModel.language))
        }
        Component.onCompleted: sync()
        onActivated: row.ocrModel.useLanguage(currentValue)
        Accessible.name: row.title
        dpr: row.dpr
        leftPadding: 12
        Connections {
            target: row.ocrModel
            function onChanged() { picker.sync() }
        }
    }

    body: [
        Rectangle {
            visible: row.ocrModel.languageBusy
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
            CopyLinkButton {
                dpr: row.dpr
                objectName: "copyOcrLanguageLink"
                visible: row.ocrModel.languageLink.length > 0
                tip: qsTr("这台电脑连不上网时：在能上网的电脑上打开这个地址下载，把文件拷过来，再点上一行的“用自己下载的模型…”选它。")
                onClicked: row.copyRequested(row.ocrModel.languageLink)
            }
        }
    ]
}
