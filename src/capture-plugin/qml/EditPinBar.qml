pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Floating toolbar and style/status bar for editing a pin in place:
// lives in its own non-activating tool window beside the pin's canvas window
// (EditWindow.qml) so the canvas window adapts strictly to the picture's size.
Window {
    id: window

    required property CaptureEditor editor

    readonly property AnnotationModel annotation: editor.model
    readonly property real dpr: editor.dpr
    readonly property int margin: 12
    readonly property int gripWidth: 24
    readonly property real toolbarY: editor.toolbarBelow ? 0 : editor.stripHeight
    readonly property real stripY: editor.toolbarBelow ? editor.toolbarRow : 0
    readonly property int rowsWidth: Math.ceil(Math.max(gripWidth + bar.implicitWidth,
                                                        status.implicitWidth + 2 * margin,
                                                        cropHint.implicitWidth + status.implicitWidth + 3 * margin,
                                                        panel.visible ? panel.implicitWidth + status.implicitWidth + 3 * margin : 0))

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    color: Theme.menuBackground
    width: Math.max(1, rowsWidth)
    height: editor.toolbarRow + editor.stripHeight

    Binding {
        when: window.editor.pinMode
        target: window.editor
        property: "chromeWidth"
        value: window.rowsWidth
    }

    Binding {
        when: window.editor.pinMode
        target: window.editor
        property: "barPopupsOpen"
        value: bar.keysOpen
    }

    Connections {
        target: window.editor
        function onDismissBarPopupsRequested() {
            bar.closeKeys()
        }
        function onCanvasActiveChanged() {
            if (!window.editor.canvasActive)
                bar.keysOpen = false
        }
        function onOpenChanged() {
            if (!window.editor.open)
                bar.keysOpen = false
        }
    }

    // Empty areas and the left drag grip move both the canvas and this bar together.
    MouseArea {
        objectName: "editPinBand"
        anchors.fill: parent
        cursorShape: Qt.SizeAllCursor
        onPressed: window.editor.bandPressed()
        onPositionChanged: window.editor.bandDragged()
        onReleased: window.editor.bandReleased()
        onCanceled: window.editor.bandReleased()
    }

    // Visual grip at the left end of the toolbar row (presses fall through to editPinBand).
    Item {
        id: grip
        objectName: "editPinGrip"
        x: 4
        y: window.toolbarY
        width: window.gripWidth - 4
        height: window.editor.toolbarRow
        z: 1

        HoverHandler { id: gripHover }

        Glyph {
            anchors.centerIn: parent
            iconName: "dots-six-vertical"
            size: 16
            color: gripHover.hovered ? Theme.text : Theme.subtext
        }
    }

    AnnotateToolbar {
        id: bar
        x: window.onPixel(window.width - width)
        y: window.onPixel(window.toolbarY + (window.editor.toolbarRow - height) / 2)
        z: 2
        annot: window.annotation
        editor: true
        dpr: window.dpr
        copyText: window.editor.copyText
        sourceFileName: window.editor.sourceFileName
        pinnable: false
        hangable: window.editor.hangable
        collageable: window.editor.collageable
        ocrAvailable: window.editor.ocrAvailable
        blockRect: Qt.rect(x, y, width, height)
        opensDown: window.editor.toolbarBelow
        flat: true
        popupHost: window.editor
        pin: true
        pinEditKey: window.editor.pinEditKeyText
        pinEditFinishes: window.editor.pinEditFinishes
        onAction: (which) => window.editor.act(which)
        onKeyForwarded: (event) => {
            if (event.key === Qt.Key_Escape && bar.closeKeys()) {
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
        onKeyReleased: (event) => {
            if (event.key === Qt.Key_Space && !event.isAutoRepeat) {
                window.editor.spaceReleased()
                event.accepted = true
            }
        }
    }

    Item {
        id: strip

        y: window.stripY
        width: parent.width
        height: window.editor.stripHeight
        Accessible.role: Accessible.Grouping

        AnnotateSmartHint {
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
                     && (window.editor.cropEdgeHovered || window.annotation.cropping
                         || (window.annotation.tool < 0 && !window.annotation.erasing))
            x: window.margin
            width: Math.max(0, status.x - x - window.margin)
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("拖动边或角，裁剪图片")
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideRight
        }

        AnnotateStylePanel {
            id: panel
            x: 0
            y: window.onPixel((strip.height - height) / 2)
            visible: window.annotation.panelVisible
            annot: window.annotation
            dpr: window.dpr
            direction: window.editor.toolbarBelow ? 1 : -1
            flat: true
            tipHost: window.editor
        }

        Row {
            id: status
            anchors.right: parent.right
            anchors.rightMargin: window.margin
            anchors.verticalCenter: parent.verticalCenter
            spacing: 12

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: window.editor.sizeText
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }

            Item {
                id: zoomButton
                width: zoomLabel.implicitWidth + 16
                height: 28

                Hook {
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
                    onClicked: window.editor.toggleFit()
                }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("缩放")
            }
        }
    }

    // Notice pill over the bar in pin mode so narrow pins never clip it.
    Item {
        id: noticeBar

        property string words

        x: window.onPixel(Math.max(4, Math.min((window.width - width) / 2, window.width - width - 4)))
        y: window.onPixel((window.height - height) / 2)
        z: 3
        width: Math.ceil((label.implicitWidth + 20) / 4) * 4
        height: 28
        opacity: window.editor.notice.length > 0 ? 1 : 0
        visible: opacity > 0

        Behavior on opacity { NumberAnimation { duration: 120 } }

        Hook {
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

    Hook {
        y: window.onPixel(window.editor.toolbarBelow ? window.stripY : window.toolbarY)
        width: parent.width
        height: Theme.edge(window.dpr)
        part: Theme.separator
        orientation: Qt.Horizontal
        dpr: window.dpr
    }

    WindowEdge {
        fill: Theme.menuBackground
        body: false
    }
}
