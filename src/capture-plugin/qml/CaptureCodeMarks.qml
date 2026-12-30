pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The QR codes found in the selection without being asked (CaptureSession.
// codeMarks): a small button by each, outside its top right corner (inside
// it where the screen ends). A click reads that code as 二维码 does; the tip
// says what it holds. Positions from the session are the annotations'
// picture's pixels; `area` is that picture in this monitor's own pixels.
// They are part of the overlay, never of the picture copied or saved.
Item {
    id: marks

    required property CaptureSession session
    required property CaptureScreen screenModel
    property rect area
    // The selection rests with no tool on: a tool chosen, a drag or the size panel has them out of the way.
    property bool shown: false

    readonly property int side: 28 // a button
    readonly property int icon: 16
    readonly property int gap: 6 // off the code
    readonly property int margin: 4 // off the screen's edge
    readonly property int tipChars: 60 // of what a code holds, in its tip
    readonly property int fadeMs: 120
    readonly property real sx: screenModel.scaleX
    readonly property real sy: screenModel.scaleY
    readonly property real dpr: screenModel.dpr
    property Item hovered: null

    function snap(v) { return Math.round(v * dpr) / dpr }

    Repeater {
        model: marks.shown ? marks.session.codeMarks : []

        delegate: Item {
            id: mark
            objectName: "captureCodeMark"

            required property int index
            required property var modelData
            // The code's box, logical px in this window.
            readonly property real boxLeft: (marks.area.x + modelData.x) * marks.sx
            readonly property real boxTop: (marks.area.y + modelData.y) * marks.sy
            readonly property real boxRight: boxLeft + modelData.width * marks.sx
            readonly property real boxBottom: boxTop + modelData.height * marks.sy
            readonly property string held: modelData.text.replace(/\s+/g, " ").trim()
            readonly property string tipText: (modelData.link ? qsTr("二维码里的链接：%1") : qsTr("二维码：%1"))
                .arg(held.length > marks.tipChars ? held.slice(0, marks.tipChars) + "…" : held)

            // Over several monitors each overlay has the codes on its own.
            visible: boxRight > 0 && boxLeft < marks.width && boxBottom > 0 && boxTop < marks.height
            x: marks.snap(Math.max(marks.margin, Math.min(boxRight + marks.gap, marks.width - marks.side - marks.margin)))
            y: marks.snap(Math.max(marks.margin, Math.min(boxTop, marks.height - marks.side - marks.margin)))
            width: marks.side
            height: marks.side
            Accessible.role: Accessible.Button
            Accessible.name: tipText
            Accessible.onPressAction: marks.session.readCode(index)

            NumberAnimation on opacity { // as AnnotateSmartHint comes: one small item, no layer
                from: 0
                to: 1
                duration: marks.fadeMs
                easing.type: Easing.OutCubic
            }

            Hook { // the style's key (Theme.keySurface), as the redaction's offer by the toolbar
                id: face
                anchors.fill: parent
                part: Theme.keySurface
                hovered: area.containsMouse
                pressed: area.pressed
                role: "toolbar"
                dpr: marks.dpr
            }

            Glyph {
                x: marks.snap((marks.side - marks.icon) / 2)
                y: marks.snap((marks.side - marks.icon) / 2 + face.out("contentOffsetY", 0))
                width: marks.icon
                height: marks.icon
                glyph: "ph:qr-code"
                size: marks.icon
                color: face.out("foreground", Theme.text)
            }

            MouseArea {
                id: area
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: (mouse) => marks.session.readCode(mark.index, mouse.modifiers)
                onContainsMouseChanged: {
                    if (containsMouse)
                        marks.hovered = mark
                    else if (marks.hovered === mark)
                        marks.hovered = null
                }
            }
        }
    }

    HoverTip {
        target: marks.hovered
        text: marks.hovered ? marks.hovered.tipText : ""
        shortcut: marks.hovered && marks.hovered.modelData.link ? qsTr("Ctrl + 单击直接打开") : ""
        dpr: marks.dpr
    }
}
