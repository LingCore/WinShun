pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The inner circles edit the picture. The squares on the edges still resize
// the selection, including when there isn't room for the circles.
Item {
    id: handles

    required property CaptureSession session
    required property CaptureScreen screenModel
    required property AnnotationModel annot
    required property Item keyTarget
    readonly property real dpr: screenModel.dpr
    readonly property real shortSide: Math.min(width, height)
    readonly property int limit: Math.min(CaptureSession.MaxCornerRadius,
        Math.floor(Math.min(screenModel.selection.width, screenModel.selection.height) / 2))
    // Leave the outer six logical pixels for resizing, and a gap between opposing
    // grips. On small pictures a shorter drag still covers the full range.
    readonly property int margin: 16
    readonly property real travel: Math.min(limit / dpr, shortSide / 2 - margin - 12)
    readonly property real inset: margin + (limit > 0 ? Math.min(limit, session.cornerRadius) * travel / limit : 0)
    property Item activeGrip: null
    property int initialRadius: 0
    readonly property bool dragging: activeGrip !== null
    // A HoverHandler over the whole selection prevents the picture beneath
    // from seeing the pointer return from the toolbar (including deferred QR).
    required property MouseArea picture
    property Item hoveredGrip: null
    readonly property bool revealed: dragging || hoveredGrip !== null || (visible && picture.containsMouse && nearCorner())

    function nearCorner() {
        const p = mapFromItem(picture, picture.mouseX, picture.mouseY)
        return contains(p) && Math.min(p.x, width - p.x) <= inset + 16
                           && Math.min(p.y, height - p.y) <= inset + 16
    }

    visible: session.active && !screenModel.adjusting && !session.quickPicking && !session.sizeEditing
             && !session.toolbarHidden && !session.toolsAside && shortSide >= 72
             && annot !== null && !annot.panelVisible && !annot.gestureActive && !annot.picking && !annot.pathActive
    onVisibleChanged: if (!visible) activeGrip = null

    function cancel() {
        if (dragging) {
            session.setCornerRadius(initialRadius)
            activeGrip = null
        }
    }

    Repeater {
        model: 4

        delegate: MouseArea {
            id: grip
            required property int index
            readonly property int dx: (index & 1) ? -1 : 1
            readonly property int dy: (index & 2) ? -1 : 1
            property point start

            // Keep the hover targets stable. Hiding a MouseArea from its
            // parent's hover binding would invalidate the same hover event.
            width: 16
            height: width
            x: Theme.snap((dx > 0 ? handles.inset : handles.width - handles.inset) - width / 2, handles.dpr)
            y: Theme.snap((dy > 0 ? handles.inset : handles.height - handles.inset) - height / 2, handles.dpr)
            hoverEnabled: true
            onContainsMouseChanged: {
                if (containsMouse)
                    handles.hoveredGrip = grip
                else if (handles.hoveredGrip === grip)
                    handles.hoveredGrip = null
            }
            cursorShape: dx === dy ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
            preventStealing: true
            onPressed: (mouse) => {
                handles.keyTarget.forceActiveFocus()
                handles.session.mouseLeft(handles.screenModel.index)
                handles.initialRadius = handles.session.cornerRadius
                start = mapToItem(handles, mouse.x, mouse.y)
                handles.activeGrip = grip
            }
            onPositionChanged: (mouse) => {
                if (handles.activeGrip !== grip)
                    return
                // Project onto the inward diagonal in the stationary frame.
                const at = mapToItem(handles, mouse.x, mouse.y)
                const delta = ((at.x - start.x) * dx + (at.y - start.y) * dy) / 2
                const radius = Math.min(handles.initialRadius, handles.limit) + delta * handles.limit / handles.travel
                handles.session.setCornerRadius(Math.max(0, Math.min(handles.limit, Math.round(radius))))
            }
            onReleased: handles.activeGrip = null
            onCanceled: handles.cancel()

            Rectangle {
                objectName: "captureCornerGrip" + grip.index
                visible: handles.revealed
                anchors.centerIn: parent
                width: grip.containsMouse || grip.pressed ? 12 : 10
                height: width
                radius: width / 2
                color: Theme.accentText
                border.color: Theme.accent
                border.width: 2
            }
        }
    }

    Rectangle {
        objectName: "captureCornerValue"
        visible: handles.dragging
        width: value.implicitWidth + 14
        height: value.implicitHeight + 6
        readonly property real cx: handles.activeGrip ? handles.activeGrip.x + handles.activeGrip.width / 2 : 0
        readonly property real cy: handles.activeGrip ? handles.activeGrip.y + handles.activeGrip.height / 2 : 0
        readonly property bool above: cy < handles.height / 2 ? cy >= height + 16 : cy + height + 16 > handles.height
        x: Theme.snap(Math.max(0, Math.min(handles.width - width, cx - width / 2)), handles.dpr)
        y: Theme.snap(above ? cy - height - 16 : cy + 16, handles.dpr)
        radius: Theme.smallControlRadius
        color: Theme.accentFill
        Text {
            id: value
            anchors.centerIn: parent
            text: handles.session.cornerRadius + " px"
            color: Theme.accentText
            font.pixelSize: Theme.fontCaption
        }
    }
}
