pragma ComponentBehavior: Bound
import QtQuick
import WinShun

SettingRow {
    id: row

    required property SettingsEditor editor
    stackControl: controlRoom < 580

    readonly property bool available: row.editor.pluginFolder.length > 0
    readonly property bool confirming: row.editor.pluginTarget.length > 0

    title: qsTr("插件存储位置")
    tip: qsTr("随插件下载的语音和本地大模型会一起迁移。共享的文字识别和公式识别组件、自己选择的外部模型文件留在原处。")
    keywords: qsTr("插件安装位置;迁移插件;模型;磁盘空间;C盘;D盘").split(";")
    description: !available ? qsTr("位置不可用，请检查磁盘和权限后重启 Win顺")
                 : (row.editor.pluginSize ? qsTr("插件、模型和数据，共 %1").arg(row.editor.pluginSize)
                                           : qsTr("插件、模型和数据")) + "\n" + row.editor.pluginFolder
    bodyShown: confirming || row.editor.pluginProblem.length > 0
    Component.onCompleted: row.editor.measurePlugins()
    onVisibleChanged: if (visible) row.editor.measurePlugins()

    FlatButton {
        dpr: row.dpr
        text: qsTr("打开")
        glyph: ""
        enabled: row.available
        onClicked: row.editor.plugins.openUserDir()
    }
    FlatButton {
        dpr: row.dpr
        text: qsTr("更改")
        glyph: ""
        enabled: row.available
        onClicked: row.editor.choosePluginFolder(false)
    }
    FlatButton {
        dpr: row.dpr
        visible: row.available && row.editor.pluginFolder !== row.editor.dataFolder + "\\plugins"
        text: qsTr("恢复默认")
        onClicked: row.editor.choosePluginFolder(true)
    }

    body: [
        Text {
            width: parent.width
            text: row.confirming ? qsTr("将插件、模型和数据移到 %1，完成后重启 Win顺。").arg(row.editor.pluginTarget)
                                              : row.editor.pluginProblem
            textFormat: Text.PlainText
            color: row.confirming ? Theme.text : Theme.danger
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        },
        Row {
            visible: row.confirming
            spacing: 8
            FlatButton {
                dpr: row.dpr
                text: qsTr("迁移并重启")
                highlighted: true
                onClicked: row.editor.finishPluginMove(true)
            }
            FlatButton {
                dpr: row.dpr
                text: qsTr("取消")
                onClicked: row.editor.finishPluginMove(false)
            }
        }
    ]
}
