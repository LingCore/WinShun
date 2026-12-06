import QtQuick
import WinShun

// What a row shows where its icon is not (ResultRow, PanelRow): an icon
// Windows keeps it waiting for (a program's own, its file read behind a
// virus scanner; a lookup that does not come back at all: FileIconProvider),
// or one that came with nothing in it. The row had a hole there, for as long
// as that lasted. Put over the icon and centred on it; gone the moment the
// icon is there. Nothing is made for a row whose icon comes as it should.
Loader {
    id: standIn

    required property Image picture // the row's icon
    property string iconName: "file" // Phosphor's, for what the row is
    // The glyph's box: three quarters of the icon's, even (as glyph icons are drawn in a row).
    readonly property int size: 2 * Math.round(picture.width * 3 / 8)

    // An icon takes milliseconds, the first of a kind after a start a few
    // hundred: only one later than that gets the stand-in, or every new list
    // would flicker.
    property bool late: false
    readonly property int pictureStatus: picture.status
    onPictureStatusChanged: {
        if (pictureStatus !== Image.Loading)
            late = false
    }
    readonly property bool empty: pictureStatus === Image.Error || (pictureStatus === Image.Ready && picture.implicitWidth <= 0)

    x: picture.x + Math.round((picture.width - size) / 2)
    y: picture.y + Math.round((picture.height - size) / 2)
    width: size
    height: size
    opacity: picture.opacity
    active: picture.visible && picture.source.toString().length > 0 && (late || empty)
    sourceComponent: Glyph {
        objectName: "iconStandIn"
        iconName: standIn.iconName
        size: standIn.size
    }

    Timer {
        interval: 600
        running: standIn.pictureStatus === Image.Loading && !standIn.late
        onTriggered: standIn.late = true
    }
}
