pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Under 不输入时显示 while it is 最近修改: the folders whose files alone are
// listed (Settings::newestFolders). The usual ones, and where the chat
// programs keep what was sent, are a click away: nobody finds those by hand.
SettingRow {
    id: newest

    required property SettingsEditor editor
    property string problem: ""

    objectName: "newestFoldersRow"
    sub: true
    title: qsTr("最近修改只看这些文件夹")
    keywords: qsTr("最近;最近修改;来源;下载;桌面;微信;企业微信;QQ;接收;收到的文件;文件夹;目录;folder;downloads;Listary").split(";")
    values: editor.newestFolders
    description: editor.newestFolders.length > 0
                 ? qsTr("只列这些文件夹（包括子文件夹）里最近修改的文件；全部移除后，恢复为列出所有位置的")
                 : qsTr("现在列出所有位置最近修改的文件；只想看下载、桌面或微信收到的文件时，在这里选")

    FlatButton {
        dpr: newest.dpr
        text: qsTr("选择文件夹…")
        onClicked: newest.problem = newest.editor.addNewestFolder()
    }

    bodyShown: offers.count > 0 || editor.newestFolders.length > 0 || problem.length > 0
    body: [
        Text {
            visible: newest.problem.length > 0
            width: parent.width
            text: newest.problem
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.danger
            font.pixelSize: Theme.fontCaption
        },
        Flow {
            visible: offers.count > 0
            width: parent.width
            spacing: 6

            Repeater {
                id: offers
                model: newest.editor.newestFolderOffers

                delegate: FlatButton {
                    required property var modelData
                    dpr: newest.dpr
                    glyph: "\uE710" // Add
                    text: modelData.name
                    onClicked: {
                        newest.problem = ""
                        newest.editor.addNewestFolders(modelData.paths)
                    }
                }
            }
        },
        FolderRows {
            row: newest
            folders: newest.editor.newestFolders
            idle: newest.editor.idleNewestFolders
            idleNote: qsTr("不在索引里，里面的文件列不出来：文件夹不存在、被排除了，或它所在的磁盘没有收录")
            onRemoveClicked: (index) => {
                newest.problem = ""
                newest.editor.removeNewestFolder(index)
            }
        }
    ]
}
