import QtQuick
import QtQuick.Controls.Basic
import WinShun

// A chip to pick, on the style's chipSurface (role "filter"): a file's
// matches (ContentMatchesView), a kind of plugin (PluginGallerySection).
Button {
    id: chip
    property real maximumWidth: 280
    property bool isAll: false // 全部: the resting choice, neutral when chosen (chipSurface isAll)
    property string iconName: "" // optional Phosphor icon at the left (equidistant from left, top, bottom)
    property real dpr: 0
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio
    readonly property bool hasIcon: iconName.length > 0
    readonly property int glyphSize: 14
    readonly property real iconInset: Math.round((implicitHeight - glyphSize) / 2)
    readonly property real leadingInset: surface.out("leadingInset", 0)
    readonly property color inkColor: surface.out("foreground", chip.checked && !chip.isAll ? Theme.accentText : chip.checked || chip.hovered ? Theme.text : Theme.subtext)
    property color iconColor: inkColor

    implicitWidth: Math.min(maximumWidth, Math.ceil(measure.advanceWidth) + leadingInset + (hasIcon ? iconInset + glyphSize + 5 + 10 : 24))
    implicitHeight: 28
    checkable: true
    leftPadding: leadingInset + (hasIcon ? iconInset : 12)
    rightPadding: hasIcon ? 10 : 12
    topPadding: 0
    bottomPadding: 0
    font.pixelSize: Theme.uiCaption
    Accessible.role: Accessible.CheckBox
    Accessible.name: text
    TextMetrics { id: measure; text: chip.text; font: chip.font }
    contentItem: Item {
        implicitWidth: label.implicitWidth + (chip.hasIcon ? chip.glyphSize + 5 : 0)
        implicitHeight: chip.implicitHeight

        Glyph {
            visible: chip.hasIcon
            x: 0
            y: Theme.snap((parent.height - height) / 2, chip.pixelRatio) + surface.out("contentOffsetY", 0)
            iconName: chip.iconName
            filled: chip.checked
            size: chip.glyphSize
            color: chip.iconColor
        }
        Text {
            id: label
            x: chip.hasIcon ? chip.glyphSize + 5 : 0
            y: Theme.snap((parent.height - height) / 2, chip.pixelRatio) + surface.out("contentOffsetY", 0)
            width: Math.max(0, parent.width - x)
            text: chip.text
            font.pixelSize: chip.font.pixelSize
            font.weight: surface.out("fontWeight", chip.font.weight)
            color: chip.inkColor
            horizontalAlignment: chip.hasIcon ? Text.AlignLeft : Text.AlignHCenter
            elide: Text.ElideRight
        }
    }
    background: Hook { // the style's chip (role "filter")
        id: surface
        part: Theme.chipSurface
        checked: chip.checked
        isAll: chip.isAll
        hovered: chip.hovered
        pressed: chip.pressed
        focused: chip.activeFocus
        corner: Theme.controlRadius
        role: "filter"
        dpr: chip.dpr

        Rectangle { // the keyboard's ring, the host's own: a part may draw no focus
            anchors.fill: parent
            z: 1 // over the part, made after it
            visible: chip.activeFocus
            radius: Theme.chipRadius
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
        }
    }
}
