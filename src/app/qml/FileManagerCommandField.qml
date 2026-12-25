pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// A labelled command-line input with a Browse button, used for the custom
// file manager's open and reveal commands in SettingsWindow.
Column {
    id: field

    required property real dpr
    required property string label
    required property string value
    required property string placeholder
    required property string browseText
    signal edited(string text)
    signal browseRequested()

    width: parent ? parent.width : 0
    spacing: 6

    Text {
        text: field.label
        color: Theme.text
        font.pixelSize: Theme.fontCaption
    }

    Row {
        width: parent.width
        spacing: 8

        InputBox {
            id: box
            dpr: field.dpr
            width: parent.width - browse.width - parent.spacing
            text: field.value
            placeholder: field.placeholder
            onEditingFinished: field.edited(text)
        }
        FlatButton {
            id: browse
            dpr: field.dpr
            text: field.browseText
            onClicked: {
                field.browseRequested()
                box.text = Qt.binding(() => field.value) // the setting's again, not a copy
            }
        }
    }
}
