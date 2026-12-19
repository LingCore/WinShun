import QtQuick
import WinShun

// The icon of one of the capture toolbar's buttons by its id: a tool's or an
// action's (CaptureToolbarButtons), as the toolbar draws it. For the places
// that show any of them: the settings' 工具条 tab, a button of several and its list.
Loader {
    id: icon

    required property CaptureToolbarButtons buttons
    required property string button
    property int size: 18
    property color color: Theme.text

    width: size
    height: size
    sourceComponent: buttons.isTool(button) ? toolIcon : actionIcon

    Component {
        id: toolIcon
        AnnotateToolIcon {
            kind: icon.buttons.toolKinds[icon.button] ?? -1
            size: icon.size
            color: icon.color
        }
    }
    Component {
        id: actionIcon
        Glyph {
            glyph: icon.buttons.glyphs[icon.button] ?? ""
            size: icon.size
            color: icon.color
        }
    }
}
