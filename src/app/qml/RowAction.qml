import QtQuick
import WinShun

// A small icon button at the end of a result row (reveal, copy, delete).
// `danger` paints it red, with an optional label: the armed delete button.
// `checked`: what it opens is open (a clipboard row's preview). `accent`:
// it has news (a newer version). `tip` (and
// `tipShortcut`) are for the HoverTip the row shares among its buttons;
// `tipWanted` says when the mouse rests on this one.
Rectangle {
    id: button

    property string glyph
    property string iconName // Phosphor icon name (preferred over legacy Segoe code point)
    property string glyphOverlay // drawn over `glyph` (see Glyph.overlay)
    property string text
    property bool danger: false
    property bool checked: false
    property string tip
    property string tipShortcut
    // 字母直达 (GitHub #357): the key that clicks it now, on a small key in its
    // corner; "" none. Over the icon's corner, not beside it: the row keeps its layout.
    property string keyLetter
    readonly property bool tipWanted: area.containsMouse && !area.used && tip.length > 0
    // Something new behind it (the footer's 新版本): the accent's colour in
    // every style, hovered or not, on the same flat surface.
    property bool accent: false
    readonly property color foreground: accent && !danger ? Theme.accent
        : surface.out("foreground", danger ? Theme.accentText : checked ? Theme.accent
                      : area.containsMouse ? Theme.text : Theme.subtext)
    property string role: "rowAction" // Hook.role
    property real dpr: 0 // the window's, passed by a host that has it (GitHub #111)
    // Screen.* only when no host passed it: a default binding to it would make a
    // Screen object even where the host's value replaces it.
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio

    // A handle to drag (a clipboard row in its group's order): held, every
    // move of the mouse is told, in this button's coordinates.
    property bool draggable: false
    property bool small: false // a smaller box and icon (the clipboard's 密集 rows)
    property real iconSize: small ? 18 : 24
    // One of the few sets a list lends to its rows (RowActionsPool): its
    // surface made with it rather than when it first shows, and a drawn icon
    // kept while it shows another, for the next row it is lent to.
    property bool shared: false
    readonly property bool held: area.pressed
    property int lastModifiers: Qt.NoModifier // keyboard modifiers held during the click that fired clicked()

    signal clicked()
    signal dragMoved(point position)

    implicitWidth: text.length > 0 ? Math.ceil(content.implicitWidth) + 20 : small ? 24 : 32 // whole pixels: what is anchored to it stays sharp
    implicitHeight: small ? 24 : 32
    radius: Theme.controlRadius
    color: "transparent"
    opacity: enabled ? 1 : surface.out("disabledOpacity", 0.45)

    Hook { // the style's key (Theme.keySurface): flat until hovered
        id: surface
        anchors.fill: parent
        lazy: !button.shared // a list row's own buttons show on its hover only
        part: Theme.keySurface
        hovered: area.containsMouse
        pressed: area.pressed
        current: button.checked // what it opens is open: marked, not a filled toggle
        danger: button.danger
        flat: true
        role: button.role
        extra: ({ corner: Theme.capsuleKeyRadius })
        dpr: button.pixelRatio
    }

    Row {
        id: content
        anchors.centerIn: parent
        anchors.verticalCenterOffset: surface.out("contentOffsetY", 0)
        spacing: 6

        Glyph {
            inkScale: surface.out("contentScale", 1)
            anchors.verticalCenter: parent.verticalCenter
            glyph: button.glyph
            iconName: button.iconName
            overlay: button.glyphOverlay
            size: button.iconSize
            color: button.foreground
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: button.text.length > 0
            text: button.text
            color: button.foreground
            font.pixelSize: Theme.fontCaption
        }
    }

    Rectangle {
        visible: button.keyLetter.length > 0
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: Math.max(height, letter.implicitWidth + 4)
        height: button.small ? 12 : 14
        radius: 3
        color: Theme.accentFill
        Text {
            id: letter
            anchors.centerIn: parent
            text: button.keyLetter
            color: Theme.accentText
            font.pixelSize: button.small ? 9 : 10
            font.weight: Font.DemiBold
        }
    }

    MouseArea {
        id: area

        property bool used: false // clicked since the mouse came: no tooltip until it leaves

        anchors.fill: parent
        hoverEnabled: true
        preventStealing: button.draggable // the list does not scroll under a drag
        onPressed: used = true
        onContainsMouseChanged: if (!containsMouse) used = false
        onClicked: (mouse) => {
            button.lastModifiers = mouse.modifiers
            button.clicked()
            button.lastModifiers = Qt.NoModifier
        }
        onPositionChanged: (mouse) => {
            if (button.draggable && pressed)
                button.dragMoved(Qt.point(mouse.x, mouse.y))
        }

        Binding on cursorShape { // the other buttons keep the cursor they have
            when: button.draggable
            value: area.pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        }
    }
}
