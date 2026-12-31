pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The editing window (src/capture, CaptureEditor):
// one window, made the first time and shown and hidden
// after. Over the picture it holds what the capture overlay does, the same
// model, canvas, toolbar and style panel, and adds the zoom, panning, the
// crop and selecting several objects. CaptureEditor does the arithmetic and
// the input; this places things where it says. Positions of the picture are
// in the window's logical units, put on whole device pixels by the editor,
// so that at 100 % one image pixel is one screen pixel.
//
// On a pin (GitHub #343) this window holds ONLY the picture (+ 1 px border)
// so its size adapts strictly to the picture; the toolbar and style/status
// rows float in a separate non-activating window (EditPinBar.qml).
Window {
    id: window

    required property CaptureEditor editor
    required property WindowFrame frame

    readonly property AnnotationModel annotation: editor.model
    readonly property real dpr: editor.dpr
    readonly property int margin: 12 // the toolbar's and the panel's edge to the window's
    readonly property bool pin: editor.pinMode
    // The rows' width in ordinary window mode: the toolbar's; and while the style panel shows,
    // its width and the size and zoom beside it (the number tool's panel is wider than a default
    // window: live test 2026-10-22).
    readonly property int rowsWidth: Math.ceil(Math.max(bar.implicitWidth + 2 * margin,
                                                        status.implicitWidth + 2 * margin,
                                                        cropHint.implicitWidth + status.implicitWidth + 3 * margin,
                                                        panel.visible ? panel.implicitWidth + status.implicitWidth + 3 * margin : 0))

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    flags: Qt.Window | Qt.FramelessWindowHint // the title bar is ours (see WindowFrame)
    color: pin ? Theme.menuBackground : Theme.page
    title: pin ? "" : qsTr("编辑图片") // shown as "编辑图片 - Win顺"
    width: 1000
    height: 700
    // A pin's canvas window is sized exactly to the picture (+ inset).
    minimumWidth: pin ? 0 : rowsWidth
    minimumHeight: pin ? 0 : 360

    Binding {
        when: !window.pin
        target: window.editor
        property: "chromeWidth"
        value: window.rowsWidth
    }

    Binding {
        when: window.pin
        target: window.editor
        property: "cropEdgeHovered"
        value: content.nearEdge
    }

    onActiveChanged: if (active && editor.open) keys.forceActiveFocus()


    Connections {
        target: window.editor
        function onOpenChanged() {
            if (window.editor.open)
                keys.forceActiveFocus()
        }
    }

    TitleBar {
        id: titleBar
        z: 1
        visible: !window.pin
        width: parent.width
        frame: window.frame
        title: window.title + " - " + Qt.application.displayName
        // Not the window hidden at once, which would leave the canvas its tiles and
        // textures: the editor empties and hides it (CaptureEditor::close).
        closeIntercepted: true
        onCloseRequested: window.editor.close()
    }

    // ---- the toolbar (ordinary window mode only; pin mode uses EditPinBar.qml) ----

    AnnotateToolbar {
        id: bar
        visible: !window.pin
        x: window.margin
        y: window.onPixel(titleBar.height + (window.editor.toolbarRow - height) / 2)
        z: 2
        annot: window.annotation
        editor: true
        dpr: window.dpr
        copyText: window.editor.copyText
        sourceFileName: window.editor.sourceFileName
        pinnable: !window.editor.fromPin
        hangable: window.editor.hangable
        fromLine: window.editor.fromLine
        collageable: window.editor.collageable
        ocrAvailable: window.editor.ocrAvailable
        blockRect: Qt.rect(x, y, width, height)
        opensDown: true
        flat: false
        popupHost: null
        pin: false
        pinEditKey: window.editor.pinEditKeyText
        pinEditFinishes: window.editor.pinEditFinishes
        onAction: (which) => window.editor.act(which)
        onKeyForwarded: (event) => keys.handleKey(event)
        onKeyReleased: (event) => keys.handleRelease(event)
    }

    // ---- the picture ----

    Item {
        id: view

        // The picture's part of the window (on a pin, the picture's own size).
        x: window.editor.viewRect.x
        y: window.editor.viewRect.y
        width: window.editor.viewRect.width
        height: window.editor.viewRect.height
        clip: true

        Rectangle { // round the picture
            anchors.fill: parent
            visible: !window.pin
            color: Theme.track
        }

        // The overlay's cross and I-beam, and the pen's tip in place of the cross (GitHub #461).
        CapturePointer {
            anchors.fill: parent
            shape: window.editor.cursorShape
            dpr: window.dpr
            brushSize: window.editor.brushSize
            brushColor: window.editor.brushColor

            MouseArea { // under the picture's own boxes (the text, the number): their presses stay with them
                id: mouse
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
                cursorShape: undefined // inherit CapturePointer's
                onPressed: (m) => {
                    keys.forceActiveFocus()
                    window.editor.mousePressed(view.x + m.x, view.y + m.y, m.button, m.modifiers)
                }
                onPositionChanged: (m) => window.editor.mouseMoved(view.x + m.x, view.y + m.y, m.modifiers)
                onReleased: (m) => window.editor.mouseReleased(view.x + m.x, view.y + m.y, m.button)
                onEntered: window.editor.mouseMoved(view.x + mouseX, view.y + mouseY, Qt.NoModifier)
                onExited: window.editor.mouseLeft()
                onDoubleClicked: (m) => {
                    if (m.button === Qt.LeftButton)
                        window.editor.mouseDoubleClicked(view.x + m.x, view.y + m.y)
                }
                onWheel: (w) => {
                    window.editor.wheeled(view.x + w.x, view.y + w.y, w.angleDelta.y, w.angleDelta.x, w.modifiers)
                    w.accepted = true
                }
            }
        }

        HoverHandler { id: hover }

        Item { // the whole picture, at the zoom; its top left on a device pixel
            id: content

            readonly property rect crop: window.annotation.crop
            readonly property size image: window.editor.imageSize
            readonly property bool cropped: crop.x !== 0 || crop.y !== 0 || crop.width !== image.width
                                            || crop.height !== image.height
            readonly property real sx: window.editor.scaleX
            readonly property real sy: window.editor.scaleY
            // The pointer is near the crop's edge: its marks stand out.
            readonly property real near: 28
            readonly property bool nearEdge: {
                if (!hover.hovered || window.annotation.tool >= 0 || window.annotation.erasing)
                    return false
                // The pointer is the view's; this item is x, y in it.
                const px = hover.point.position.x - x
                const py = hover.point.position.y - y
                const l = crop.x * sx
                const t = crop.y * sy
                const r = (crop.x + crop.width) * sx
                const b = (crop.y + crop.height) * sy
                const inside = px > l - near && px < r + near && py > t - near && py < b + near
                const deep = px > l + near && px < r - near && py > t + near && py < b - near
                return inside && !deep
            }
            readonly property bool framed: cropped || nearEdge || window.annotation.cropping

            x: window.editor.contentOrigin.x - view.x
            y: window.editor.contentOrigin.y - view.y
            width: window.editor.contentSize.width
            height: window.editor.contentSize.height

            AnnotationCanvas {
                width: parent.width
                height: parent.height
                model: window.annotation
                limited: true
                viewport: window.editor.visible
                linear: window.editor.linear
                scaleX: content.sx
                scaleY: content.sy
                visible: model !== null
            }

            Item { // outside the crop, darker
                id: shade

                readonly property color tint: Qt.rgba(0, 0, 0, 0.45)
                readonly property real edgeLeft: content.crop.x * content.sx
                readonly property real edgeTop: content.crop.y * content.sy
                readonly property real edgeRight: (content.crop.x + content.crop.width) * content.sx
                readonly property real edgeBottom: (content.crop.y + content.crop.height) * content.sy

                anchors.fill: parent
                visible: content.cropped

                Rectangle {
                    width: parent.width
                    height: shade.edgeTop
                    color: shade.tint
                }
                Rectangle {
                    y: shade.edgeBottom
                    width: parent.width
                    height: parent.height - shade.edgeBottom
                    color: shade.tint
                }
                Rectangle {
                    y: shade.edgeTop
                    width: shade.edgeLeft
                    height: shade.edgeBottom - shade.edgeTop
                    color: shade.tint
                }
                Rectangle {
                    x: shade.edgeRight
                    y: shade.edgeTop
                    width: parent.width - shade.edgeRight
                    height: shade.edgeBottom - shade.edgeTop
                    color: shade.tint
                }
            }

            EditCropFrame {
                id: frameBox

                x: content.crop.x * content.sx
                y: content.crop.y * content.sy
                width: content.crop.width * content.sx
                height: content.crop.height * content.sy
                unitX: window.editor.unitX
                unitY: window.editor.unitY
                view: Qt.rect(-content.x - x, -content.y - y, view.width, view.height)
                active: content.framed
                line: content.framed
                // With a tool the edge is dragged from outside the picture only: no marks. On a pin they
                // would lie on its picture all the time: as the pointer nears the edge.
                marks: window.annotation.cropping || content.nearEdge
                       || (!window.pin && window.annotation.tool < 0 && !window.annotation.erasing)
            }

            AnnotateObjects { // the selected objects' handles, the text box, the number box
                anchors.fill: parent
                annot: window.annotation
                keyTarget: keys
                sx: content.sx
                sy: content.sy
                dpr: window.dpr
                unitX: window.editor.unitX
                unitY: window.editor.unitY
                onKeyForwarded: (key, modifiers) => window.editor.keyPressed(key, modifiers)
            }

            Rectangle { // the box being dragged to select objects
                readonly property rect box: window.annotation.marquee

                visible: box.width > 0
                x: box.x * content.sx
                y: box.y * content.sy
                width: box.width * content.sx
                height: box.height * content.sy
                color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.12)
                border.width: window.editor.unitX
                border.color: Theme.accent
            }
        }
    }

    Item { // a word for the user (ordinary window mode; pin mode shows it on EditPinBar)
        id: noticeBar

        property string words

        x: window.onPixel(Math.max(4, Math.min(view.x + (view.width - width) / 2, window.width - width - 4)))
        y: window.onPixel(view.y + 12)
        z: 3
        width: Math.ceil((label.implicitWidth + 20) / 4) * 4
        height: 28
        opacity: !window.pin && window.editor.notice.length > 0 ? 1 : 0
        visible: opacity > 0

        Behavior on opacity { NumberAnimation { duration: 120 } }

        Hook { // the style's floating panel (Theme.menuFrame)
            anchors.fill: parent
            part: Theme.menuFrame
            dpr: window.dpr
        }

        Connections {
            target: window.editor
            function onNoticeChanged() {
                if (window.editor.notice.length > 0)
                    noticeBar.words = window.editor.notice
            }
        }

        Text {
            id: label
            anchors.centerIn: parent
            text: noticeBar.words
            color: Theme.text
            font.pixelSize: Theme.fontCaption
        }
    }

    // ---- below the picture (ordinary window mode only) ----

    Item {
        id: strip

        visible: !window.pin
        y: window.height - window.editor.bottomHeight
        width: parent.width
        height: window.editor.stripHeight

        Hook { // between the picture and this row (the style's separator)
            width: parent.width
            height: Theme.edge(window.dpr)
            part: Theme.separator
            orientation: Qt.Horizontal
            dpr: window.dpr
        }

        AnnotateSmartHint { // 智能打码's offer, in the style panel's place while no tool is on
            id: smartHint
            annot: window.annotation
            dpr: window.dpr
            visible: !panel.visible && found > 0
            x: window.margin
            y: window.onPixel((strip.height - height) / 2)
        }

        Text { // shown while idle with no tool, or at the crop's edge, where nothing else is said (#930)
            id: cropHint
            visible: !panel.visible && !smartHint.visible
                     && (content.nearEdge || window.annotation.cropping
                         || (window.annotation.tool < 0 && !window.annotation.erasing))
            x: window.margin
            width: Math.max(0, status.x - x - window.margin)
            anchors.verticalCenter: parent.verticalCenter
            text: window.editor.fromLine && window.editor.hangable
                  && !content.nearEdge && !window.annotation.cropping
                  ? (window.annotation.hangKeyText.length > 0
                     ? qsTr("拖动边或角裁剪 · 按 %1 更新回晾衣绳").arg(window.annotation.hangKeyText)
                     : qsTr("拖动边或角裁剪 · 点衣架更新回晾衣绳"))
                  : qsTr("拖动边或角，裁剪图片")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideRight
        }

        AnnotateStylePanel {
            id: panel
            x: window.margin
            y: window.onPixel((strip.height - height) / 2)
            visible: window.annotation.panelVisible
            annot: window.annotation
            dpr: window.dpr
            direction: -1
            flat: false
            tipHost: null
        }

        Row {
            id: status
            anchors.right: parent.right
            anchors.rightMargin: window.margin
            anchors.verticalCenter: parent.verticalCenter
            spacing: 12

            Text {
                anchors.verticalCenter: parent.verticalCenter // on the zoom key's line, not at its top
                text: window.editor.sizeText
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }

            Item { // the zoom: a click is Z (the whole picture, or 100 %)
                id: zoomButton
                width: zoomLabel.implicitWidth + 16
                height: 28

                Hook { // the style's key (Theme.keySurface)
                    id: zoomFace
                    anchors.fill: parent
                    part: Theme.keySurface
                    hovered: zoomArea.containsMouse
                    pressed: zoomArea.pressed
                    flat: true
                    role: "footer"
                    dpr: window.dpr
                }
                Text {
                    id: zoomLabel
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: zoomFace.out("contentOffsetY", 0)
                    text: window.editor.zoomText
                    color: zoomFace.out("foreground", Theme.text)
                    font.pixelSize: Theme.fontCaption
                }
                MouseArea {
                    id: zoomArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        window.editor.toggleFit()
                        keys.forceActiveFocus()
                    }
                }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("缩放")
            }
        }
    }

    Item { // the keys; no input method, so R, T, 1 are tool keys even with Chinese input on
        id: keys
        focus: true
        function handleKey(event) {
            if (event.key === Qt.Key_Escape && (bar.closeKeys() || window.editor.dismissBarPopups())) { // the key list first
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_Space) {
                if (!event.isAutoRepeat)
                    window.editor.spaceHeld(true, event.modifiers)
                event.accepted = true
                return
            }
            event.accepted = window.editor.keyPressed(event.key, event.modifiers)
        }
        function handleRelease(event) {
            if (event.key === Qt.Key_Space && !event.isAutoRepeat) {
                window.editor.spaceReleased()
                event.accepted = true
            }
        }
        Keys.onPressed: (event) => handleKey(event)
        Keys.onReleased: (event) => handleRelease(event)
    }

    WindowEdge {
        id: windowEdge
        fill: window.pin ? Theme.menuBackground : Theme.page
        body: !window.pin // a pin's window is a floating panel, as a menu is
    }
}
