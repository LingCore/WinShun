pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The screen capture over one monitor (src/capture, Capture): the frozen
// picture shown pixel for pixel, the window or control under the mouse
// outlined, the selection with its size (CaptureSizeBox: typed in or picked
// too), handles and toolbar, the magnifier; over the picture the annotations (AnnotationCanvas,
// AnnotateLayer) and the toolbar's two rows (AnnotateToolbar,
// AnnotateStylePanel). All the state is CaptureScreen's, in the monitor's
// physical pixels; px() and py() turn them into this window's logical units
// with Qt's real buffer scale, so edges land on whole screen pixels. No
// animation of the overlay itself: it is there at once and gone at once
// (only the toolbar's panel, its stepping aside and the hints fade).
Window {
    id: overlay

    required property CaptureSession session
    required property CaptureScreen screenModel

    readonly property real sx: screenModel.scaleX
    readonly property real sy: screenModel.scaleY
    readonly property real dpr: screenModel.dpr
    // The line round what is chosen, in whole screen pixels: the same one a
    // long screenshot and a recording have.
    readonly property int line: session.frameLine(dpr, session.frameWeight)
    readonly property rect selection: screenModel.selection
    readonly property bool selectedHere: selection.width > 0
    readonly property bool hoverMotionOn: SystemTheme.animations && session.hoverAnimation !== "off"
    readonly property rect hover: hoverMotionOn ? screenModel.shownHover : screenModel.hover
    readonly property rect hoverLabel: hoverMotionOn ? screenModel.hoverLabelRect : screenModel.hover
    readonly property bool hoverHere: hover.width > 0 && !selectedHere && !screenModel.hoverAdds
    readonly property bool addHoverHere: hover.width > 0 && screenModel.hoverAdds
    readonly property rect shown: selectedHere ? selection : hover
    readonly property rect shownLabel: selectedHere ? selection : hoverLabel
    onHoverMotionOnChanged: if (!hoverMotionOn) screenModel.snapHoverAnimation()
    // Its size, toolbar and words are here (one over several monitors, GitHub #409, has them on one).
    readonly property bool home: screenModel.home
    readonly property bool homeSelected: selectedHere && home
    // The annotations (one model for all monitors; drawn where the selection is).
    readonly property AnnotationModel annotation: session.annotation
    // Their picture in this monitor's pixels: the monitor, or the whole desktop's.
    readonly property rect annotationArea: screenModel.annotationArea
    onHomeSelectedChanged: if (!homeSelected) toolbar.manuallyPlaced = false

    function px(v) { return v * sx }
    function py(v) { return v * sy }

    // The pointer on the toolbar, the style panel or the size box: with Shift
    // held they step aside for the element under them (#776).
    component OverTools: HoverHandler {
        onPointChanged: if (hovered) overlay.session.mouseOverTools(overlay.screenModel.index, point.scenePosition.x, point.scenePosition.y)
    }
    Connections {
        target: overlay.session
        function onToolsAsideChanged() {
            if (overlay.session.toolsAside) {
                keys.forceActiveFocus() // not left on a button that is gone: Shift's release brings them back
                return
            }
            // Back under the pointer: it is on them now, not on the picture (the magnifier would lie over them).
            const at = Qt.point(overlay.px(overlay.screenModel.cursor.x), overlay.py(overlay.screenModel.cursor.y))
            const within = (r) => at.x >= r.x && at.x < r.x + r.width && at.y >= r.y && at.y < r.y + r.height
            if (overlay.screenModel.cursorHere && ((toolbar.visible && toolbar.visibleRects.some(within))
                                                   || (sizeLabel.visible && within(sizeLabel))))
                overlay.session.mouseLeft(overlay.screenModel.index)
        }
    }

    // Frameless alone still lets Qt paint a title on entering full screen.
    // Its thin font can make the first capture wait for every system font (#893).
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.CustomizeWindowHint | Qt.WindowStaysOnTopHint
    color: "black"
    title: qsTr("截图")

    FrameAnimation { // drives the hover outline's smooth transition only while it is moving or holding (#761)
        running: overlay.visible && (overlay.hoverHere || overlay.addHoverHere) && overlay.hoverMotionOn && overlay.screenModel.hoverAnimating
        onTriggered: overlay.screenModel.stepHoverAnimation(frameTime)
    }

    CaptureImage { // 1:1: the picture's pixels on the screen's
        x: 0
        y: 0
        width: overlay.px(overlay.screenModel.pixels.width)
        height: overlay.py(overlay.screenModel.pixels.height)
        image: overlay.screenModel.image
    }

    AnnotationCanvas { // the annotations, over the same picture with the same scale
        model: overlay.annotation
        visible: overlay.selectedHere && model !== null
        sparse: true
        scaleX: overlay.sx
        scaleY: overlay.sy
        x: overlay.px(overlay.annotationArea.x)
        y: overlay.py(overlay.annotationArea.y)
        width: overlay.px(overlay.annotationArea.width)
        height: overlay.py(overlay.annotationArea.height)
    }

    Item { // outside the hover or selection; all of the other monitors
        id: shade

        readonly property color tint: Qt.rgba(0, 0, 0, 0.45)
        readonly property bool clearHere: overlay.selectedHere || overlay.hoverHere
        // Within the window: one over several monitors reaches beyond its edges.
        readonly property real edgeLeft: Math.max(0, Math.min(width, overlay.px(overlay.shown.x)))
        readonly property real edgeTop: Math.max(0, Math.min(height, overlay.py(overlay.shown.y)))
        readonly property real edgeRight: Math.max(0, Math.min(width, overlay.px(overlay.shown.x + overlay.shown.width)))
        readonly property real edgeBottom: Math.max(0, Math.min(height, overlay.py(overlay.shown.y + overlay.shown.height)))
        // 圆角 (the toolbar's button): the selection's corners are rounded, in logical px
        // here; none while only a window is hovered. One ring takes the place of the four bars.
        readonly property real cornerRadius: !overlay.selectedHere ? 0
            : Math.min(overlay.px(overlay.session.cornerRadius), overlay.px(overlay.selection.width) / 2,
                       overlay.py(overlay.selection.height) / 2)
        readonly property bool rounded: cornerRadius > 0

        anchors.fill: parent
        visible: overlay.screenModel.dimmed

        Rectangle {
            visible: !shade.rounded || !shade.clearHere
            width: parent.width
            height: shade.clearHere ? shade.edgeTop : parent.height
            color: shade.tint
        }
        Rectangle {
            visible: shade.clearHere && !shade.rounded
            y: shade.edgeBottom
            width: parent.width
            height: parent.height - shade.edgeBottom
            color: shade.tint
        }
        Rectangle {
            visible: shade.clearHere && !shade.rounded
            y: shade.edgeTop
            width: shade.edgeLeft
            height: shade.edgeBottom - shade.edgeTop
            color: shade.tint
        }
        Rectangle {
            visible: shade.clearHere && !shade.rounded
            x: shade.edgeRight
            y: shade.edgeTop
            width: parent.width - shade.edgeRight
            height: shade.edgeBottom - shade.edgeTop
            color: shade.tint
        }
        Rectangle { // a ring around the selection, wide enough to reach every corner of the window; its inner edge is the rounded selection
            id: ring

            readonly property real reach: Math.ceil(Math.hypot(shade.width, shade.height)) + 2

            visible: shade.clearHere && shade.rounded
            objectName: "captureCornerRing"
            x: overlay.px(overlay.shown.x) - reach
            y: overlay.py(overlay.shown.y) - reach
            width: overlay.px(overlay.shown.width) + 2 * reach
            height: overlay.py(overlay.shown.height) + 2 * reach
            radius: shade.cornerRadius + reach
            color: "transparent"
            border.width: reach
            border.color: shade.tint
            antialiasing: true
        }
    }

    Item { // the window or control a click picks (or Shift+click unions with, #776)
        visible: overlay.hoverHere || overlay.addHoverHere
        x: overlay.px(overlay.hover.x)
        y: overlay.py(overlay.hover.y)
        width: overlay.px(overlay.hover.width)
        height: overlay.py(overlay.hover.height)

        readonly property real lineX: overlay.px(overlay.line)
        readonly property real lineY: overlay.py(overlay.line)

        Rectangle {
            visible: overlay.addHoverHere
            anchors.fill: parent
            color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.14)
        }
        Rectangle { x: 0; y: 0; width: parent.width; height: parent.lineY; color: Theme.accent }
        Rectangle { x: 0; y: parent.height - parent.lineY; width: parent.width; height: parent.lineY; color: Theme.accent }
        Rectangle { x: 0; y: parent.lineY; width: parent.lineX; height: Math.max(0, parent.height - 2 * parent.lineY); color: Theme.accent }
        Rectangle { x: parent.width - parent.lineX; y: parent.lineY; width: parent.lineX; height: Math.max(0, parent.height - 2 * parent.lineY); color: Theme.accent }
    }

    Item { // the selection's frame, just outside it, and its eight handles
        id: frame

        readonly property int handle: overlay.session.frameHandle(overlay.dpr, overlay.session.frameWeight) // odd: centred on the edge line

        visible: overlay.selectedHere
        x: overlay.px(overlay.selection.x)
        y: overlay.py(overlay.selection.y)
        width: overlay.px(overlay.selection.width)
        height: overlay.py(overlay.selection.height)

        Rectangle {
            visible: shade.rounded
            x: -overlay.px(overlay.line)
            y: -overlay.py(overlay.line)
            width: frame.width - 2 * x
            height: frame.height - 2 * y
            radius: shade.cornerRadius + border.width
            color: "transparent"
            border.width: overlay.px(overlay.line)
            border.pixelAligned: false
            border.color: Theme.accent
            antialiasing: true
        }
        Item { // four solid edges leave the selection uncovered (#498, #824)
            visible: !shade.rounded
            readonly property real lineX: overlay.px(overlay.line)
            readonly property real lineY: overlay.py(overlay.line)

            x: -lineX
            y: -lineY
            width: parent.width + 2 * lineX
            height: parent.height + 2 * lineY

            Rectangle { x: 0; y: 0; width: parent.width; height: parent.lineY; color: Theme.accent }
            Rectangle { x: 0; y: parent.height - parent.lineY; width: parent.width; height: parent.lineY; color: Theme.accent }
            Rectangle { x: 0; y: parent.lineY; width: parent.lineX; height: Math.max(0, parent.height - 2 * parent.lineY); color: Theme.accent }
            Rectangle { x: parent.width - parent.lineX; y: parent.lineY; width: parent.lineX; height: Math.max(0, parent.height - 2 * parent.lineY); color: Theme.accent }
        }

        Repeater {
            // 选区显示三分线: the lines at its thirds, each one screen pixel of
            // white beside one of black so that it shows on any picture. Not
            // on a selection too small to divide, nor with a tool in hand.
            model: overlay.session.gridLines && overlay.selection.width >= 48 && overlay.selection.height >= 48
                   && (overlay.annotation === null || (overlay.annotation.tool < 0 && !overlay.annotation.erasing))
                   ? [[1, 0], [2, 0], [0, 1], [0, 2]] : []

            delegate: Item {
                id: third

                required property var modelData
                readonly property bool upright: modelData[0] > 0
                // Whole picture pixels from the selection's corner.
                readonly property int at: Math.round((upright ? overlay.selection.width * modelData[0]
                                                              : overlay.selection.height * modelData[1]) / 3)

                objectName: "captureGridLine"
                x: upright ? overlay.px(at - 1) : 0
                y: upright ? 0 : overlay.py(at - 1)
                width: upright ? overlay.px(2) : frame.width
                height: upright ? frame.height : overlay.py(2)

                Rectangle {
                    width: third.upright ? overlay.px(1) : parent.width
                    height: third.upright ? parent.height : overlay.py(1)
                    color: Qt.rgba(0, 0, 0, 0.35)
                }
                Rectangle {
                    x: third.upright ? overlay.px(1) : 0
                    y: third.upright ? 0 : overlay.py(1)
                    width: third.upright ? overlay.px(1) : parent.width
                    height: third.upright ? parent.height : overlay.py(1)
                    color: Qt.rgba(1, 1, 1, 0.7)
                }
            }
        }

        Repeater {
            // Corners and edge middles, as fractions of the selection.
            model: [[0, 0], [0.5, 0], [1, 0], [0, 0.5], [1, 0.5], [0, 1], [0.5, 1], [1, 1]]

            delegate: Rectangle {
                required property var modelData

                // Centred on the edge line (between two screen pixels), on whole pixels.
                readonly property int lineX: Math.round(overlay.selection.width * modelData[0])
                readonly property int lineY: Math.round(overlay.selection.height * modelData[1])

                x: overlay.px(lineX - Math.floor(frame.handle / 2))
                y: overlay.py(lineY - Math.floor(frame.handle / 2))
                width: overlay.px(frame.handle)
                height: overlay.py(frame.handle)
                color: Theme.accentFill
                border.width: overlay.px(1)
                border.color: Theme.accentText
            }
        }
    }

    AnnotateLayer { // the selected object's handles, the text box, words by the selection
        anchors.fill: parent
        session: overlay.session
        screenModel: overlay.screenModel
        annot: overlay.annotation
        keyTarget: keys
        here: overlay.selectedHere
        home: overlay.homeSelected
        area: overlay.annotationArea
        barRect: Qt.rect(toolbar.x + bar.x, toolbar.y + bar.y, bar.width, bar.height)
        blockRect: toolbar.visibleRows
        toolbarSide: toolbar.side
        toolbarShown: toolbar.visible
        keyHintsShowing: keyHints.showing
    }

    CaptureCodeMarks { // a button by each QR code found in the selection
        anchors.fill: parent
        session: overlay.session
        screenModel: overlay.screenModel
        area: overlay.annotationArea
        shown: overlay.selectedHere && !overlay.screenModel.adjusting && !overlay.session.sizeEditing
               && overlay.annotation !== null && overlay.annotation.tool < 0 && !overlay.annotation.erasing
               && !overlay.annotation.gestureActive
    }

    CaptureKeyHints { // the keys for now, in a bottom corner (under the toolbar and the magnifier)
        id: keyHints
        anchors.fill: parent
        session: overlay.session
        annot: overlay.annotation
        keyTarget: keys
        dpr: overlay.dpr
        // With a selection, on its monitor; before one, where the pointer is.
        here: overlay.session.hasSelection ? overlay.homeSelected : overlay.screenModel.cursorHere
        suppressed: bar.keysOpen
        blockers: overlay.homeSelected
            ? [Qt.rect(overlay.px(overlay.selection.x), overlay.py(overlay.selection.y),
                       overlay.px(overlay.selection.width), overlay.py(overlay.selection.height)),
               toolbar.visible && toolbar.smartHint !== null && toolbar.smartHint.visible
                   ? Qt.rect(toolbar.x + toolbar.smartHint.x, toolbar.y + toolbar.smartHint.y, toolbar.smartHint.width, toolbar.smartHint.height)
                   : Qt.rect(0, 0, 0, 0),
               sizeLabel.visible ? Qt.rect(sizeLabel.x, sizeLabel.y, sizeLabel.width, sizeLabel.height) : Qt.rect(0, 0, 0, 0)
              ].concat(toolbar.visible ? toolbar.visibleRects : [])
            : []
        overlaps: magnifier.visible ? [Qt.rect(magnifier.x, magnifier.y, magnifier.width, magnifier.height)] : []
        area: Qt.rect(overlay.px(overlay.screenModel.workArea.x), overlay.py(overlay.screenModel.workArea.y),
                      overlay.px(overlay.screenModel.workArea.width), overlay.py(overlay.screenModel.workArea.height))
        pointer: overlay.screenModel.cursorHere
                 ? Qt.point(overlay.px(overlay.screenModel.cursor.x), overlay.py(overlay.screenModel.cursor.y))
                 : Qt.point(-100000, -100000)
    }

    Item { // the toolbar (AnnotateToolbar) and the style panel on its side away from the selection
        id: toolbar
        objectName: "captureToolbar"

        readonly property int gap: 4 // logical px between the two rows
        readonly property int panelHeight: 40 // AnnotateStylePanel's one row, logical px
        property bool manuallyPlaced: false
        property point manualPosition: Qt.point(0, 0)
        property point dragOrigin: Qt.point(0, 0)
        property string manualSide: "below"
        // The shorter rows (the toolbar's second card, the style panel) at the
        // end of the first one where the pointer is as the toolbar comes up for
        // a selection: its right end after a drag down to the right, its left
        // end after one to the left, so they are not a toolbar's length away
        // (GitHub #586). Kept until another selection is made: showing and
        // hiding the toolbar moves nothing.
        property bool atEnd: true
        property string sidedFor: ""
        function chooseEnd() {
            const s = overlay.selection
            const picked = s.x + "," + s.y + "," + s.width + "," + s.height
            if (!visible || manuallyPlaced || sidedFor === picked)
                return
            sidedFor = picked
            if (overlay.screenModel.cursorHere)
                atEnd = overlay.px(overlay.screenModel.cursor.x) >= x + width / 2
        }
        onVisibleChanged: chooseEnd()
        Component.onCompleted: chooseEnd()
        readonly property rect toolbarArea: overlay.screenModel.toolbarBounds
        // The x of a row `wide` in this item: at the chosen end, kept within toolbarArea when wider than the toolbar.
        function rowX(wide) {
            const left = overlay.px(toolbarArea.x) + 4
            const right = overlay.px(toolbarArea.x + toolbarArea.width) - 4
            return Math.round(Math.max(left - x, Math.min(atEnd ? width - wide : 0, right - x - wide)) * overlay.dpr) / overlay.dpr
        }
        // Placed as two rows always, so the toolbar stays put when the panel comes and goes.
        readonly property point place: {
            const area = toolbarArea // re-evaluate if a taskbar above the overlay narrows the free area (#834)
            return area.width >= 0 ? overlay.screenModel.placeToolbar(overlay.selection, bar.width, bar.height + gap + panelHeight) : Qt.point(0, 0)
        }
        // Where placeToolbar put it: below the selection, above it, or inside at its bottom.
        readonly property string side: manuallyPlaced ? manualSide
                                      : place.y >= overlay.py(overlay.selection.y + overlay.selection.height) ? "below"
                                      : place.y + height <= overlay.py(overlay.selection.y) ? "above" : "inside"
        readonly property bool panelShown: overlay.annotation !== null && overlay.annotation.panelVisible
        readonly property real panelY: side === "below" ? bar.height + gap : 0
        property bool panelMade: false
        onPanelShownChanged: if (panelShown) panelMade = true
        readonly property AnnotateStylePanel panel: stylePanelLoader.item as AnnotateStylePanel
        readonly property AnnotateSmartHint smartHint: smartHintLoader.item as AnnotateSmartHint
        // A drawing, moving or reshaping gesture reaching the rows in view
        // (3.5): the toolbar fades out of the way until it ends. For an
        // element to add under it too (CaptureSession.toolsAside).
        readonly property bool stepAside: {
            if (overlay.session.toolsAside)
                return true
            const m = overlay.annotation
            if (!m || !m.gestureActive)
                return false
            const g = Qt.rect(overlay.px(m.gestureBounds.x), overlay.py(m.gestureBounds.y),
                              overlay.px(m.gestureBounds.width), overlay.py(m.gestureBounds.height))
            return meets(g, visibleRows)
        }
        // The rows on the screen now (logical px, window): the toolbar, and the panel when shown.
        readonly property rect visibleRows: panel !== null && panel.visible
            ? Qt.rect(x + Math.min(bar.x, panel.x), y + Math.min(bar.y, panel.y),
                      Math.max(bar.x + bar.width, panel.x + panel.width) - Math.min(bar.x, panel.x),
                      Math.max(bar.y + bar.height, panel.y + panel.height) - Math.min(bar.y, panel.y))
            : Qt.rect(x + bar.x, y + bar.y, bar.width, bar.height)
        // The same as separate rects (the toolbar's two cards, the panel), so the
        // key hints avoid the cards and not the empty corner beside the shorter one.
        readonly property var visibleRects: {
            const list = []
            for (const r of bar.rowRects)
                list.push(Qt.rect(x + bar.x + r.x, y + bar.y + r.y, r.width, r.height))
            if (panel !== null && panel.visible)
                list.push(Qt.rect(x + panel.x, y + panel.y, panel.width, panel.height))
            return list
        }

        function meets(a, b) {
            return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height
        }
        function bounded(value, available, extent) {
            return Math.round(Math.max(0, Math.min(value, available - extent)) * overlay.dpr) / overlay.dpr
        }
        function beginMove() {
            dragOrigin = Qt.point(x, y)
            manualPosition = dragOrigin
            manualSide = side
            manuallyPlaced = true
        }
        function moveBy(dx, dy) {
            manualPosition = Qt.point(bounded(dragOrigin.x + dx, overlay.width, width),
                                      bounded(dragOrigin.y + dy, overlay.height, height))
        }

        Connections {
            target: overlay.screenModel
            function onGeometryChanged() { toolbar.manuallyPlaced = false }
        }

        visible: overlay.homeSelected && !overlay.screenModel.adjusting && !overlay.session.toolbarHidden && !overlay.session.quickPicking
        x: manuallyPlaced ? bounded(manualPosition.x, overlay.width, width) : Math.round(place.x * overlay.dpr) / overlay.dpr
        y: manuallyPlaced ? bounded(manualPosition.y, overlay.height, height) : Math.round(place.y * overlay.dpr) / overlay.dpr
        width: bar.width
        height: bar.height + gap + panelHeight
        opacity: stepAside ? 0 : 1
        enabled: !stepAside

        Behavior on opacity { NumberAnimation { duration: 100 } }

        AnnotateToolbar {
            id: bar
            objectName: "captureToolbarBar"
            y: toolbar.side === "below" ? 0 : toolbar.panelHeight + toolbar.gap
            movable: true
            keyTarget: keys
            session: overlay.session
            annot: overlay.annotation
            dpr: overlay.dpr
            blockRect: toolbar.visibleRows
            opensDown: toolbar.side === "below"
            atEnd: toolbar.atEnd
            property bool hadSecond: false
            Component.onCompleted: hadSecond = secondShown
            onSecondShownChanged: {
                if (toolbar.manuallyPlaced && toolbar.manualSide !== "below" && hadSecond !== secondShown) {
                    const delta = secondRowExtent
                    toolbar.manualPosition = Qt.point(toolbar.manualPosition.x,
                        toolbar.bounded(toolbar.manualPosition.y + (secondShown ? -delta : delta), overlay.height, toolbar.height))
                }
                hadSecond = secondShown
            }
            onKeyForwarded: (event) => keys.handleKey(event)
            onKeyReleased: (event) => keys.handleRelease(event)
            onMoveStarted: {
                overlay.session.mouseLeft(overlay.screenModel.index)
                toolbar.beginMove()
            }
            onMoveBy: (dx, dy) => toolbar.moveBy(dx, dy)

            OverTools { enabled: !bar.keysOpen && !bar.dragging }
        }

        Loader { // 智能打码's offer, loaded only when smart redact finds items
            id: smartHintLoader
            active: !toolbar.panelShown && overlay.annotation !== null && overlay.annotation.smartFound > 0
            sourceComponent: AnnotateSmartHint {
                annot: overlay.annotation
                dpr: overlay.dpr
                visible: !toolbar.panelShown && found > 0
                x: toolbar.rowX(width)
                y: toolbar.panelY + Math.round((toolbar.panelHeight - height) / 2 * overlay.dpr) / overlay.dpr

                OverTools {}
            }
        }

        Loader { // built on first annotation tool pick and kept for instant tool switching
            id: stylePanelLoader
            active: toolbar.panelMade || toolbar.panelShown
            sourceComponent: AnnotateStylePanel {
                id: stylePanel
                objectName: "captureStylePanel"
                visible: toolbar.panelShown
                movable: true
                // Its edge and the toolbar's together, at the second card's end.
                x: toolbar.rowX(width)
                y: toolbar.panelY
                height: toolbar.panelHeight
                room: overlay.width - 8
                annot: overlay.annotation
                dpr: overlay.dpr
                direction: toolbar.side === "below" ? 1 : -1
                onMoveStarted: {
                    bar.keysOpen = false
                    overlay.session.mouseLeft(overlay.screenModel.index)
                    toolbar.beginMove()
                }
                onMoveBy: (dx, dy) => toolbar.moveBy(dx, dy)

                OverTools { enabled: !stylePanel.dragging }
            }
        }
    }

    CaptureSizeBox { // the size of what is picked, in screen pixels; a click or F: typed in, or picked (#308)
        id: sizeLabel
        session: overlay.session
        screenModel: overlay.screenModel
        keyTarget: keys
        dpr: overlay.dpr
        shown: overlay.shown
        measured: overlay.shownLabel
        selectedHere: overlay.homeSelected
        hoverHere: overlay.hoverHere && overlay.home
        areaWidth: overlay.width
        areaHeight: overlay.height
        avoid: toolbar.visible ? Qt.rect(toolbar.x, toolbar.y, toolbar.width, toolbar.height) : Qt.rect(0, 0, 0, 0)
        opacity: overlay.session.toolsAside ? 0 : 1
        enabled: !overlay.session.toolsAside

        Behavior on opacity { NumberAnimation { duration: 100 } }

        OverTools {}
    }

    Rectangle { // the magnifier: the pixels round the cursor, where it is, its colour
        id: magnifier

        readonly property int cells: 15 // CaptureScreen::kLoupeCells
        readonly property int cell: Math.max(1, Math.round(11 * overlay.dpr)) // screen pixels per picture pixel
        readonly property point place: overlay.screenModel.placeMagnifier(overlay.screenModel.cursor, width, height)
        // The edge in whole screen pixels, the picture just inside it: at 150% a
        // 1 px edge is 1.5 pixels, and the picture covered half of the right one.
        readonly property real edge: Math.max(1, Math.round(overlay.dpr)) / overlay.dpr

        visible: overlay.screenModel.magnifierShown && overlay.screenModel.hasImage
        x: Math.round(place.x * overlay.dpr) / overlay.dpr
        y: Math.round(place.y * overlay.dpr) / overlay.dpr
        // As wide as the picture, which fills it to the edges (a wider box left an empty strip at the right); the lines below elide
        width: loupe.width + 2 * edge
        height: loupe.height + 2 * edge + info.implicitHeight + 10
        color: Theme.background
        border.width: edge
        border.color: Theme.windowEdge

        CaptureLoupe {
            id: loupe
            objectName: "captureLoupe"
            x: magnifier.edge
            y: magnifier.edge
            width: overlay.px(magnifier.cells * magnifier.cell)
            height: overlay.py(magnifier.cells * magnifier.cell)
            image: overlay.screenModel.loupe

            Rectangle { // the cross through the middle row and column
                x: 0
                y: overlay.py((magnifier.cells - 1) / 2 * magnifier.cell)
                width: parent.width
                height: overlay.py(magnifier.cell)
                color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.25)
            }
            Rectangle {
                x: overlay.px((magnifier.cells - 1) / 2 * magnifier.cell)
                y: 0
                width: overlay.px(magnifier.cell)
                height: parent.height
                color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.25)
            }
            Item { // the pixel under the cursor
                readonly property real edgeX: overlay.px(1)
                readonly property real edgeY: overlay.py(1)

                x: overlay.px((magnifier.cells - 1) / 2 * magnifier.cell)
                y: overlay.py((magnifier.cells - 1) / 2 * magnifier.cell)
                width: overlay.px(magnifier.cell)
                height: overlay.py(magnifier.cell)

                Rectangle { x: 0; y: 0; width: parent.width; height: parent.edgeY; color: Theme.accentText }
                Rectangle { x: 0; y: parent.height - parent.edgeY; width: parent.width; height: parent.edgeY; color: Theme.accentText }
                Rectangle { x: 0; y: parent.edgeY; width: parent.edgeX; height: Math.max(0, parent.height - 2 * parent.edgeY); color: Theme.accentText }
                Rectangle { x: parent.width - parent.edgeX; y: parent.edgeY; width: parent.edgeX; height: Math.max(0, parent.height - 2 * parent.edgeY); color: Theme.accentText }
            }
        }

        Column {
            id: info
            x: 8
            y: Theme.snap(loupe.y + loupe.height + 5, overlay.dpr) // 5 px is 7.5 device pixels: the lines of text on a half one
            width: parent.width - 16
            spacing: 2

            Text { // the screen pixel, in the virtual desktop's coordinates
                id: position
                width: parent.width
                elide: Text.ElideRight
                text: qsTr("位置 %1, %2").arg(overlay.screenModel.cursor.x + overlay.screenModel.origin.x)
                                          .arg(overlay.screenModel.cursor.y + overlay.screenModel.origin.y)
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            Row {
                id: colorRow
                spacing: 6

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 12
                    height: 12
                    color: overlay.screenModel.color.length > 0 ? overlay.screenModel.color : "transparent"
                    border.width: 1
                    border.color: Theme.windowEdge
                }
                Text {
                    width: Math.min(implicitWidth, info.width - 18)
                    elide: Text.ElideRight
                    text: overlay.screenModel.colorText
                    color: Theme.text
                    font.pixelSize: Theme.fontCaption
                }
            }
            Text {
                id: hint
                width: parent.width
                // With the eyedropper on (I) the magnifier is its: a click takes the colour for the tool.
                text: overlay.annotation !== null && overlay.annotation.picking ? qsTr("单击取色 · Esc 取消")
                    : overlay.screenModel.flash.length > 0 ? overlay.screenModel.flash : qsTr("C 复制 · Shift 换格式")
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideRight
            }
        }
    }

    Item { // which remembered region R brought back, while the key hints do not say it
        id: recallIndex
        objectName: "captureRecallIndex"

        readonly property real edge: Theme.edge(overlay.dpr)

        visible: overlay.session.active && overlay.homeSelected && overlay.session.recalledSelection >= 0
                 && overlay.session.keyHints.length > 0 && !keyHints.showsRecalled
        x: Theme.snap((overlay.width - width) / 2, overlay.dpr)
        y: Theme.snap(overlay.height - 12 - height, overlay.dpr)
        width: Theme.snapUp(recallText.implicitWidth + 24, overlay.dpr)
        height: Theme.snapUp(recallText.implicitHeight + 12, overlay.dpr)

        Hook { // the style's floating panel (Theme.menuFrame)
            anchors.fill: parent
            part: Theme.menuFrame
            dpr: overlay.dpr
        }

        Text {
            id: recallText
            x: Theme.snap((recallIndex.width - width) / 2, overlay.dpr)
            y: Theme.snap((recallIndex.height - height) / 2, overlay.dpr)
            text: qsTr("最近选区 %1/%2 · R / Shift+R").arg(overlay.session.recalledSelection + 1).arg(overlay.session.selectionHistoryCount)
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
        }
    }

    CapturePointer { // under the toolbar: its buttons take their own clicks
        anchors.fill: parent
        z: -1
        shape: overlay.screenModel.cursorShape
        dpr: overlay.dpr
        brushSize: overlay.screenModel.brushSize // the pen's tip in place of the cross (GitHub #461)
        brushColor: overlay.screenModel.brushColor

        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: undefined // inherit CapturePointer's RGBA crosshair
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton | Qt.BackButton | Qt.ForwardButton
            onPositionChanged: (mouse) => overlay.session.mouseMoved(overlay.screenModel.index, mouse.x, mouse.y)
            onExited: overlay.session.mouseLeft(overlay.screenModel.index) // onto the toolbar: no magnifier there
            onEntered: overlay.session.mouseMoved(overlay.screenModel.index, mouseX, mouseY) // the toolbar gone from under it too
            onPressed: (mouse) => {
                keys.forceActiveFocus()
                overlay.session.mousePressed(overlay.screenModel.index, mouse.x, mouse.y, mouse.button)
            }
            onReleased: (mouse) => overlay.session.mouseReleased(overlay.screenModel.index, mouse.x, mouse.y, mouse.button)
            // Only the left button's: a second middle or side click is two presses of their own
            onDoubleClicked: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    overlay.session.mouseDoubleClicked(overlay.screenModel.index, mouse.x, mouse.y)
            }
            onWheel: (wheel) => overlay.session.wheeled(overlay.screenModel.index, wheel.x, wheel.y, wheel.angleDelta.y, wheel.angleDelta.x, wheel.modifiers)
        }
    }

    Item { // the keys; no input method here, so R, T, 1 reach the session even with Chinese input on
        id: keys
        focus: true
        function handleKey(event) {
            if (event.key === Qt.Key_Escape && bar.closeKeys()) { // the key list first
                event.accepted = true
                return
            }
            if ((event.key === Qt.Key_Shift || event.key === Qt.Key_Alt) && event.isAutoRepeat) { // held down: still the one press
                event.accepted = true
                return
            }
            event.accepted = overlay.session.keyPressed(event.key, event.modifiers, event.isAutoRepeat)
        }
        function handleRelease(event) {
            if (!event.isAutoRepeat)
                overlay.session.keyReleased(event.key) // a Shift alone: the colour's next format
        }
        Keys.onPressed: (event) => handleKey(event)
        Keys.onReleased: (event) => handleRelease(event)

        // The overlay is used again: a capture begins with the keys here, not on
        // a button clicked in the last one, where Enter saved or opened the save
        // menu instead of copying. Tab still goes on to the buttons from here.
        Connections {
            target: overlay.session
            function onActiveChanged() {
                if (overlay.session.active)
                    keys.forceActiveFocus()
            }
        }
    }
}
