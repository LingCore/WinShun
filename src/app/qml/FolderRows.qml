pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// The folders of a setting, one line each with 移除, for the body of `row`,
// which says which of them the words searched for are in. `idle`: those that
// do nothing now, with `idleNote` under them saying why.
Column {
    id: list

    required property SettingRow row
    required property list<string> folders
    property list<string> idle
    property string idleNote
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
            Column {
                Layout.fillWidth: true
                Layout.topMargin: note.visible ? 6 : 0 // apart from the line above, as one without a note is
                Layout.bottomMargin: Layout.topMargin

                Text {
                    id: path
                    width: parent.width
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
                Text {
                    id: note
                    visible: list.idle.indexOf(folder.modelData) >= 0
                    width: parent.width
                    text: list.idleNote
                    color: Theme.caution
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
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
