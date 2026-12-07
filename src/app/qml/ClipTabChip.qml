import QtQuick
import WinShun

// A chip in the clipboard's row of categories, on the style's chipSurface
// (role "group"): 全部, a kind, 固定 or a group. ClipTabs draws each tab with
// it and, while a tab is dragged, the copy in hand under the pointer.
Item {
    id: card

    required property string title
    property bool pinned: false
    property string icon // a picture before the words (a program's, ClipSources); none: the words alone
    property bool active: false
    property bool isAll: false // 全部: the resting choice, the neutral one when chosen
    property bool hovered: false
    property bool pressed: false
    property bool dragged: false // the row is being dragged: no hover
    readonly property real dpr: Screen.devicePixelRatio
    property UiScale metrics: Theme.metrics

    // Where the words start: after the lamp's room where the part has one (tactile's 全部), else 12; a pinned group's pin is as far from the chip's left edge as from its top and bottom.
    readonly property real lead: surface.out("leadingInset", 0) > 0 ? surface.out("leadingInset", 0)
        : pinned ? Theme.snap((height - 14) / 2, dpr) : icon.length > 0 ? Theme.snap((height - 16) / 2, dpr) : 12

    width: implicitWidth
    height: implicitHeight
    implicitWidth: Math.ceil(lead + content.implicitWidth) + 12
    implicitHeight: metrics.chipHeight + 2

    Hook {
        id: surface
        anchors.fill: parent
        part: Theme.chipSurface
        checked: card.active
        hovered: card.hovered && !card.dragged
        pressed: card.pressed
        isAll: card.isAll
        role: "group"
        dpr: card.dpr
    }

    Row {
        id: content
        x: card.lead
        y: Theme.snap((card.height - height) / 2 + surface.out("contentOffsetY", 0), card.dpr)
        spacing: 4

        Glyph {
            anchors.verticalCenter: parent.verticalCenter
            visible: card.pinned
            glyph: "\uE718" // Pin
            size: 14
            color: surface.out("iconColor", card.active && !card.isAll ? Theme.accentText : Theme.subtext)
        }
        Image {
            anchors.verticalCenter: parent.verticalCenter
            visible: card.icon.length > 0
            width: 16
            height: 16
            source: card.icon
            sourceSize.width: 16
            sourceSize.height: 16
            asynchronous: true
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: card.title
            textFormat: Text.PlainText
            color: surface.out("foreground", card.active && !card.isAll ? Theme.accentText
                                            : card.active || card.hovered ? Theme.text : Theme.subtext)
            font.pixelSize: card.metrics.uiTab
            font.weight: surface.out("fontWeight", card.active ? Theme.fontStrong : Font.Normal)
        }
    }
}
