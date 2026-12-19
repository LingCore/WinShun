pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// The folders of a setting, one line each with 移除, for the body of `row`,
// which says which of them the words searched for are in.
Column {
    id: list

    required property SettingRow row
    required property list<string> folders
    signal removeClicked(int index)

    width: parent?.width ?? 0
    spacing: 2

    Repeater {
        model: list.folders

        delegate: RowLayout {
            id: folder

            required property int index
            required property string modelData

            width: list.width
            spacing: 8

            Glyph {
                glyph: "\uE8B7"
                size: 18
            }
            Text {
                id: path
                Layout.fillWidth: true
                text: folder.modelData
                textFormat: Text.PlainText
                color: list.row.valueFound(text) ? Theme.accent : Theme.text
                font.pixelSize: Theme.fontBody
                elide: Text.ElideMiddle

                HoverHandler { id: pathHover }
                HoverTip {
                    target: pathHover.hovered && path.truncated ? path : null
                    text: path.text
                }
            }
            FlatButton {
                dpr: list.row.dpr
                flat: true
                text: qsTr("移除")
                Accessible.name: qsTr("移除 %1").arg(folder.modelData)
                onClicked: list.removeClicked(folder.index)
            }
        }
    }
}
