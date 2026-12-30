pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as Controls
import WinShun

// The capture toolbar's second row: the style of the tool that is on, or of the selected object, as
// AnnotationModel.panel describes it. What shows depends on the panel's kind
// and keys; a change goes back through setPanel() and the other calls. One
// row of fixed height, so the toolbar never moves when it appears. Shown
// with a short fade; hidden at once.
Item {
    id: panel

    required property AnnotationModel annot
    property real dpr: 1
    // Which way it opens: +1 below the toolbar, -1 above (the slide's direction).
    property int direction: 1
    // The eyedropper and the colour it took: not on the presenter's live
    // desktop, where there is no picture to take a colour from (#189).
    property bool picker: true
    // The width there is for it, logical px: on a narrow screen (1920 px at 175 %) the outline's name gives way.
    property real room: Infinity
    property rect toolbarRect // all rows to avoid in a capture, in window coordinates
    readonly property bool sizeMenuOpen: sizePicker.item?.visible ?? false
    // In a pin's editing window (GitHub #343) the window is the card: no card of its own.
    property bool flat: false
    // HoverTip's `host`: a tip with no room in a short window goes into one of its own.
    property QtObject tipHost: null
    property bool movable: false
    readonly property alias dragging: panelBg.moving

    signal moveStarted()
    signal moveBy(real dx, real dy)

    // ---- geometry, logical px ----
    readonly property int pad: 4 // card edge to the controls
    readonly property int controlHeight: 32
    readonly property int cellWidth: 28 // a swatch, a size dot, a fill or toggle button
    readonly property int compactCell: 24 // compact number format and stepper cells (whole device px at 125%–200%)
    readonly property int swatchSize: 20
    readonly property int checkSize: 14 // the tick on the chosen swatch
    readonly property var dots: [4, 8, 12] // the three widths' dots, thin to thick
    readonly property int fillIcon: 14 // the fill buttons' square
    readonly property int boxIconWidth: 18 // the box button's frame
    readonly property int boxIconHeight: 16
    readonly property int boxLetter: 11 // its "A", pixel size
    readonly property int stepGlyph: 14 // the start value's minus and plus
    readonly property int layerGlyph: 16 // up, down, delete
    readonly property int boldGlyph: 18
    readonly property int startWidth: 24 // the start value's number
    readonly property int textPad: 8 // each side of a word button's text
    readonly property int separatorWidth: 12 // a 1 device px line in the middle
    readonly property int separatorHeight: 20
    readonly property int showMs: 120
    readonly property int slide: 4 // the fade's travel

    // ---- what it shows ----
    readonly property var p: annot ? annot.panel : ({})
    readonly property int kind: p.kind !== undefined ? p.kind : -1 // AnnotationStyles: Rect 0 … Redact 8, Spotlight 9
    readonly property bool redact: kind === 8
    readonly property bool spotlight: kind === 9
    readonly property bool showColors: p.color !== undefined && (!redact || p.mode === "solid")
    readonly property bool showWidths: p.widths !== undefined
    readonly property bool showLineStyle: p.lineStyle !== undefined
    readonly property bool showCornerRadius: p.cornerRadius !== undefined
    readonly property bool showMarkerOpacity: p.markerOpacity !== undefined
    readonly property bool showFill: p.fill !== undefined
    readonly property bool showSizes: p.sizes !== undefined
    readonly property bool showText: p.bold !== undefined
    // The text's outline: not for words on a box. While the colour button
    // beside it is on, the colour row below picks the outline's colour.
    readonly property bool showStroke: p.stroke !== undefined && p.boxed !== true
    readonly property bool tiled: p.tiled === true // the words are a watermark (#805)
    readonly property bool strokeOn: showStroke && p.stroke > 0
    property bool strokeMode: false
    readonly property bool strokeColors: strokeMode && strokeOn
    readonly property bool showCells: redact && p.cell !== undefined
    // The redaction's shape (box, or along a stroke) is the tool's, so it is not offered for a selected object.
    readonly property bool showShape: redact && p.shape !== undefined && !showObject
    readonly property bool showSpotlight: spotlight && p.spotlightShape !== undefined
    readonly property bool showNumber: p.start !== undefined
    readonly property bool showObject: p.selected === true
    readonly property bool inPalette: {
        const colors = p.colors !== undefined ? p.colors : []
        for (let i = 0; i < colors.length; ++i) {
            if (same(colors[i], p.color))
                return true
        }
        return false
    }

    property var tipItem: null

    onStrokeOnChanged: if (!strokeOn) strokeMode = false
    onKindChanged: strokeMode = false

    function snap(v) { return Math.round(v * dpr) / dpr }
    function change(map) { if (annot) annot.setPanel(map) }
    function cycle(list, current, step) {
        if (!list || list.length === 0)
            return current
        const idx = list.indexOf(current)
        const base = idx < 0 ? 0 : idx
        return list[(base + step + list.length) % list.length]
    }
    function clampStep(current, delta, lo, hi) {
        return Math.max(lo, Math.min(hi, current + delta))
    }
    // What a click on an opacity's number goes to: the preset after it, or from between two the next one along.
    function nextPreset(list, value) {
        const at = list.indexOf(value)
        if (at >= 0)
            return list[(at + 1) % list.length]
        const down = list.length > 1 && list[0] > list[1]
        for (const v of list) {
            if (down ? v < value : v > value)
                return v
        }
        return list[0]
    }
    // The words and marks on a swatch of the user's colour: dark on yellow and
    // white, where white would not show (annot::inkOn); white elsewhere.
    function inkOn(c) {
        const k = Qt.color(c)
        return 0.299 * k.r + 0.587 * k.g + 0.114 * k.b > 0.7 ? "#212121" : Theme.accentText
    }
    function same(a, b) { return String(a).toUpperCase() === String(b).toUpperCase() }

    implicitWidth: Math.min(room, row.width + 2 * pad)
    implicitHeight: controlHeight + 2 * pad
    transform: Translate { id: shift }

    onVisibleChanged: {
        showing.stop()
        if (visible) {
            showing.restart()
        } else {
            opacity = 1
            shift.y = 0
        }
    }

    ParallelAnimation {
        id: showing
        NumberAnimation { target: panel; property: "opacity"; from: 0; to: 1; duration: panel.showMs; easing.type: Easing.OutCubic }
        NumberAnimation { target: shift; property: "y"; from: -panel.direction * panel.slide; to: 0; duration: panel.showMs; easing.type: Easing.OutCubic }
    }

    Hook { // the style's floating panel (Theme.menuFrame)
        anchors.fill: parent
        visible: !panel.flat
        part: Theme.menuFrame
        extra: ({ floating: true })
        dpr: panel.dpr
    }

    MouseArea { // presses between the controls stay here; dragging empty margins/gaps moves the toolbar when movable
        id: panelBg
        property bool arming: false
        property bool moving: false
        property point pressScene: Qt.point(0, 0)
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: moving ? Qt.ClosedHandCursor : Qt.ArrowCursor
        onPressed: (mouse) => {
            if (panel.movable && mouse.button === Qt.LeftButton) {
                arming = true
                moving = false
                pressScene = mapToItem(null, mouse.x, mouse.y)
            }
        }
        onPositionChanged: (mouse) => {
            if (!arming)
                return
            const now = mapToItem(null, mouse.x, mouse.y)
            const dx = now.x - pressScene.x
            const dy = now.y - pressScene.y
            if (!moving) {
                if (Math.hypot(dx, dy) < Qt.styleHints.startDragDistance)
                    return
                moving = true
                panel.moveStarted()
            }
            panel.moveBy(dx, dy)
        }
        onReleased: {
            arming = false
            moving = false
        }
        onCanceled: {
            arming = false
            moving = false
        }
        onWheel: (wheel) => { wheel.accepted = true }
    }

    Row {
        id: row
        x: panel.pad
        y: panel.pad
        height: panel.controlHeight
        // Fit the controls and their mouse areas together. Keep the card's
        // height and its position relative to the toolbar unchanged.
        transformOrigin: Item.Left
        scale: width > 0 ? Math.min(1, Math.max(0, panel.width - 2 * panel.pad) / width) : 1

        Row {
            visible: panel.p.lineMode !== undefined
            Repeater {
                model: [["straight", qsTr("直线")], ["polyline", qsTr("折线")], ["bezier", qsTr("曲线")]]
                delegate: WordButton {
                    required property var modelData
                    words: modelData[1]
                    checked: panel.p.lineMode === modelData[0]
                    tip: modelData[0] === "polyline"
                        ? (panel.kind === 3 ? qsTr("单击加点，点击起点闭合；双击/回车结束，退格撤回节点")
                                            : qsTr("单击加点，双击/回车结束，箭头在最后一点；退格撤回节点"))
                        : modelData[0] === "bezier" ? qsTr("单击逐点画连续曲线（双击/回车结束），或直接拖动再调控制点") : qsTr("拖动绘制直线，Shift 吸附角度")
                    onClicked: panel.change({lineMode: modelData[0]})
                    onWheeled: (step) => panel.change({lineMode: panel.cycle(["straight", "polyline", "bezier"], panel.p.lineMode, step)})
                }
            }
        }
        WordButton {
            objectName: "hollowArrowButton"
            visible: panel.p.hollowArrow !== undefined
            words: qsTr("空心")
            tip: qsTr("空心箭头")
            checked: panel.p.hollowArrow === true
            Accessible.checkable: true
            Accessible.checked: checked
            Accessible.onPressAction: clicked()
            onClicked: panel.change({hollowArrow: !checked})
            onWheeled: () => panel.change({hollowArrow: !checked})
        }
        WordButton {
            objectName: "taperedArrowButton"
            visible: panel.p.taperedArrow !== undefined
            words: qsTr("渐宽")
            tip: qsTr("渐宽箭头：从细尾渐宽到箭头")
            checked: panel.p.taperedArrow === true
            Accessible.checkable: true
            Accessible.checked: checked
            Accessible.onPressAction: clicked()
            onClicked: panel.change({taperedArrow: !checked})
            onWheeled: () => panel.change({taperedArrow: !checked})
        }
        WordButton {
            objectName: "doubleArrowButton"
            visible: panel.p.doubleArrow !== undefined
            words: qsTr("双向")
            tip: qsTr("双向箭头：两头都有箭头")
            checked: panel.p.doubleArrow === true
            Accessible.checkable: true
            Accessible.checked: checked
            Accessible.onPressAction: clicked()
            onClicked: panel.change({doubleArrow: !checked})
            onWheeled: () => panel.change({doubleArrow: !checked})
        }
        WordButton {
            objectName: "endBarsButton"
            visible: panel.p.endBars !== undefined
            words: qsTr("尺寸线")
            tip: qsTr("两端带短横的尺寸标注线，标出一段距离")
            checked: panel.p.endBars === true
            Accessible.checkable: true
            Accessible.checked: checked
            Accessible.onPressAction: clicked()
            onClicked: panel.change({endBars: !checked})
            onWheeled: () => panel.change({endBars: !checked})
        }
        Row {
            visible: panel.p.markerMode !== undefined
            Repeater {
                model: [["freehand", qsTr("涂画")], ["line", qsTr("直线")], ["rectangle", qsTr("矩形")]]
                delegate: WordButton {
                    required property var modelData
                    words: modelData[1]
                    checked: panel.p.markerMode === modelData[0]
                    tip: qsTr("新荧光笔标注的绘制方式；叠在文字上仍可读")
                    onClicked: panel.change({markerMode: modelData[0]})
                    onWheeled: (step) => panel.change({markerMode: panel.cycle(["freehand", "line", "rectangle"], panel.p.markerMode, step)})
                }
            }
        }
        Separator { visible: panel.p.lineMode !== undefined || panel.p.markerMode !== undefined }

        // Redaction: its kind first, then the solid colour or the cell size.
        Row {
            visible: panel.redact
            Repeater {
                model: [["mosaic", qsTr("马赛克"), ""],
                    ["blur", qsTr("模糊"), qsTr("把画面糊开，还看得出大概的颜色；密码、证件号请用马赛克或纯色")],
                    ["solid", qsTr("纯色"), ""], ["smooth", qsTr("抹平"), qsTr("用四周的底色盖住，像擦掉了一样")]]
                delegate: WordButton {
                    required property var modelData
                    words: modelData[1]
                    tip: modelData[2]
                    checked: panel.p.mode === modelData[0]
                    onClicked: panel.change({mode: modelData[0]})
                    onWheeled: (step) => panel.change({mode: panel.cycle(["mosaic", "blur", "solid", "smooth"], panel.p.mode, step)})
                }
            }
        }

        Separator { visible: panel.showShape }
        Row { // the next redaction: a box, or painted along the mouse
            visible: panel.showShape
            Repeater {
                model: [["box", qsTr("框"), qsTr("拖出一个框来打码")], ["brush", qsTr("涂抹"), qsTr("沿着鼠标走过的地方打码")]]
                delegate: WordButton {
                    required property var modelData
                    words: modelData[1]
                    tip: modelData[2]
                    checked: panel.p.shape === modelData[0]
                    onClicked: panel.change({shape: modelData[0]})
                    onWheeled: (step) => panel.change({shape: panel.cycle(["box", "brush"], panel.p.shape, step)})
                }
            }
        }

        Row { // Spotlight: rectangle, ellipse or freehand cutout, plus veil opacity (100 % = opaque discontinuous mask)
            visible: panel.showSpotlight
            Repeater {
                model: [["rect", qsTr("矩形"), qsTr("矩形聚光灯，可多次框选实现不连续高亮")],
                    ["ellipse", qsTr("圆形"), qsTr("圆形/椭圆聚光灯，按住 Shift 画正圆")],
                    ["freehand", qsTr("任意"), qsTr("按住圈出任意形状，松开自动闭合；遮罩调到 100% 就只留圈出的部分")]]
                delegate: WordButton {
                    required property var modelData
                    words: modelData[1]
                    tip: modelData[2]
                    checked: panel.p.spotlightShape === modelData[0]
                    onClicked: panel.change({spotlightShape: modelData[0]})
                    onWheeled: (step) => panel.change({spotlightShape: panel.cycle(["rect", "ellipse", "freehand"], panel.p.spotlightShape, step)})
                }
            }
        }
        Separator { visible: panel.showSpotlight }
        Row {
            visible: panel.showSpotlight
            Repeater {
                model: panel.p.spotlightOpacities !== undefined ? panel.p.spotlightOpacities : []
                delegate: WordButton {
                    required property int modelData
                    words: modelData + "%"
                    checked: panel.p.spotlightOpacity === modelData
                    tip: modelData === 100
                        ? qsTr("遮罩不透明度 100%（全遮盖，只显示框选区域，支持多选区不连续截图）")
                        : qsTr("遮罩不透明度 %1%").arg(modelData)
                    tipKeys: "[  ]"
                    onClicked: panel.change({spotlightOpacity: modelData})
                    onWheeled: (step) => panel.change({spotlightOpacity: panel.clampStep(panel.p.spotlightOpacity ?? 60, step * 5, 10, 100)})
                }
            }
            ValueLabel {
                value: panel.p.spotlightOpacity !== undefined ? panel.p.spotlightOpacity : 0
                presets: panel.p.spotlightOpacities !== undefined ? panel.p.spotlightOpacities : []
                suffix: "%"
                widest: "100"
                onWheeled: (step) => panel.change({spotlightOpacity: panel.clampStep(panel.p.spotlightOpacity ?? 60, step * 5, 10, 100)})
            }
        }

        Separator { visible: (panel.redact || panel.showSpotlight) && panel.showColors }
        WordButton { // the outline's colour is the automatic one: opposite the text's
            visible: panel.showColors && panel.strokeColors
            words: qsTr("自动")
            checked: panel.p.strokeAuto === true
            tip: qsTr("描边颜色自动：深色字配白边，浅色字配深边")
            onClicked: panel.change({strokeColor: "auto"})
        }
        Row { // the eight colours
            visible: panel.showColors
            Repeater {
                model: panel.p.colors !== undefined ? panel.p.colors : []
                delegate: PanelButton {
                    id: swatch
                    required property string modelData
                    readonly property bool chosen: panel.strokeColors ? (panel.p.strokeAuto !== true && panel.same(panel.p.strokeColor, modelData))
                                                                      : panel.same(panel.p.color, modelData)
                    tip: modelData
                    onClicked: panel.change(panel.strokeColors ? {strokeColor: modelData} : {color: modelData})
                    onWheeled: (step) => {
                        const colors = panel.p.colors !== undefined ? panel.p.colors : []
                        const cur = panel.strokeColors ? panel.p.strokeColor : panel.p.color
                        const next = panel.cycle(colors, cur, step)
                        if (next !== undefined)
                            panel.change(panel.strokeColors ? {strokeColor: next} : {color: next})
                    }

                    Rectangle {
                        x: panel.snap((panel.cellWidth - panel.swatchSize) / 2)
                        y: panel.snap((panel.controlHeight - panel.swatchSize) / 2)
                        width: panel.swatchSize
                        height: panel.swatchSize
                        radius: Theme.smallControlRadius
                        color: swatch.modelData
                        border.width: 1
                        border.color: Theme.windowEdge

                        Glyph {
                            anchors.centerIn: parent
                            visible: swatch.chosen
                            glyph: String.fromCharCode(0xE73E) // CheckMark
                            size: panel.checkSize
                            color: panel.inkOn(swatch.modelData)
                        }
                    }
                }
            }
        }

        Row { // a colour taken with the eyedropper is not among the eight: shown, ticked, after them
            visible: panel.picker && panel.showColors && !panel.inPalette && !panel.strokeColors
            PanelButton {
                id: customSwatch
                tip: panel.p.color !== undefined ? panel.p.color : ""
                onClicked: panel.annot.pickColor(!panel.annot.picking)

                Rectangle {
                    x: panel.snap((panel.cellWidth - panel.swatchSize) / 2)
                    y: panel.snap((panel.controlHeight - panel.swatchSize) / 2)
                    width: panel.swatchSize
                    height: panel.swatchSize
                    radius: Theme.smallControlRadius
                    color: panel.p.color !== undefined ? panel.p.color : "transparent"
                    border.width: 1
                    border.color: Theme.windowEdge

                    Glyph {
                        anchors.centerIn: parent
                        glyph: String.fromCharCode(0xE73E) // CheckMark
                        size: panel.checkSize
                        color: panel.inkOn(panel.p.color !== undefined ? panel.p.color : "#000000")
                    }
                }
            }
        }
        PanelButton { // the eyedropper (I): the next click on the picture takes its colour
            id: pickerButton
            visible: panel.picker && panel.showColors && !panel.strokeColors
            checked: panel.annot !== null && panel.annot.picking
            tip: qsTr("吸管：点图上的一点，取它的颜色")
            tipKeys: "I"
            onClicked: panel.annot.pickColor(!panel.annot.picking)

            Glyph {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: parent.markOffsetY
                glyph: String.fromCharCode(0xEF3C) // Eyedropper
                size: panel.layerGlyph
                color: pickerButton.foreground
            }
        }

        Separator { visible: panel.showWidths }
        Row { // line widths: dots growing with the width
            visible: panel.showWidths
            Repeater {
                model: panel.p.widths !== undefined ? panel.p.widths : []
                delegate: PanelButton {
                    id: widthButton
                    required property int index
                    required property int modelData
                    readonly property int dot: panel.dots[Math.min(index, panel.dots.length - 1)]
                    checked: panel.p.width === modelData
                    tip: panel.redact ? qsTr("笔宽 %1").arg(modelData) : qsTr("粗细 %1").arg(modelData)
                    tipKeys: "[  ]"
                    onClicked: panel.change({width: modelData})
                    onWheeled: (step) => panel.change({width: panel.clampStep(panel.p.width ?? 4, step, 1, 64)})

                    Rectangle {
                        x: panel.snap((panel.cellWidth - widthButton.dot) / 2)
                        y: panel.snap((panel.controlHeight - widthButton.dot) / 2)
                        width: widthButton.dot
                        height: widthButton.dot
                        radius: widthButton.dot / 2
                        color: widthButton.foreground
                    }
                }
            }
            ValueLabel { // the width in use ([ and ], the wheel): the dots above have no numbers
                objectName: "widthValue"
                value: panel.p.width !== undefined ? panel.p.width : 0
                presets: panel.p.widths !== undefined ? panel.p.widths : []
                always: true
                onWheeled: (step) => panel.change({width: panel.clampStep(panel.p.width ?? 4, step, 1, 64)})
            }
        }

        OpacityButton { // the stroke's, beside its width (#793)
            objectName: "strokeOpacity"
            visible: panel.p.opacity !== undefined
            value: panel.p.opacity ?? 100
            presets: panel.p.opacities ?? []
            tip: qsTr("不透明度 %1%（点一下换一档，滚轮微调）").arg(value)
            onChosen: (percent) => panel.change({opacity: percent})
        }

        Separator { visible: panel.showLineStyle }
        Row { // line style: solid, dashed, dotted (Rect, Ellipse, Line, Arrow; #625)
            visible: panel.showLineStyle
            Repeater {
                model: [["solid", qsTr("实线")], ["dashed", qsTr("虚线")], ["dotted", qsTr("点线")]]
                delegate: PanelButton {
                    id: lineStyleButton
                    required property int index
                    required property var modelData
                    objectName: "lineStyle_" + modelData[0]
                    checked: panel.p.lineStyle === modelData[0]
                    tip: qsTr("%1（滚轮切换）").arg(modelData[1])
                    onClicked: panel.change({lineStyle: modelData[0]})
                    onWheeled: (step) => panel.change({lineStyle: panel.cycle(["solid", "dashed", "dotted"], panel.p.lineStyle ?? "solid", step)})

                    Item {
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: lineStyleButton.markOffsetY
                        width: 16
                        height: 2
                        Rectangle {
                            visible: lineStyleButton.index === 0
                            anchors.fill: parent
                            radius: 1
                            color: lineStyleButton.foreground
                        }
                        Row {
                            visible: lineStyleButton.index === 1
                            anchors.centerIn: parent
                            spacing: 2
                            Repeater {
                                model: 3
                                Rectangle { width: 4; height: 2; radius: 0.5; color: lineStyleButton.foreground }
                            }
                        }
                        Row {
                            visible: lineStyleButton.index === 2
                            anchors.centerIn: parent
                            spacing: 2.5
                            Repeater {
                                model: 4
                                Rectangle { width: 2; height: 2; radius: 1; color: lineStyleButton.foreground }
                            }
                        }
                    }
                }
            }
        }

        Separator { visible: panel.showCornerRadius }
        Row { // Rect corner radius: 0, 6, 12, 20 + wheel fine-tuning 0..64 (#625)
            visible: panel.showCornerRadius
            WordLabel { words: qsTr("圆角") }
            Repeater {
                model: panel.p.cornerRadii !== undefined ? panel.p.cornerRadii : []
                delegate: WordButton {
                    required property int modelData
                    objectName: "cornerRadius_" + modelData
                    width: panel.compactCell
                    words: String(modelData)
                    checked: panel.p.cornerRadius === modelData
                    tip: modelData === 0 ? qsTr("直角（滚轮可微调圆角）") : qsTr("圆角 %1（滚轮可微调）").arg(modelData)
                    onClicked: panel.change({cornerRadius: modelData})
                    onWheeled: (step) => panel.change({cornerRadius: panel.clampStep(panel.p.cornerRadius ?? 0, step * 2, 0, 64)})
                }
            }
            ValueLabel {
                value: panel.p.cornerRadius !== undefined ? panel.p.cornerRadius : 0
                presets: panel.p.cornerRadii !== undefined ? panel.p.cornerRadii : []
                zero: true
                onWheeled: (step) => panel.change({cornerRadius: panel.clampStep(panel.p.cornerRadius ?? 0, step * 2, 0, 64)})
            }
        }

        Separator { visible: panel.showMarkerOpacity }
        Row { // Marker opacity: 40%, 60%, 80%, 100% + wheel 10..100% (#625)
            visible: panel.showMarkerOpacity
            Repeater {
                model: panel.p.markerOpacities !== undefined ? panel.p.markerOpacities : []
                delegate: WordButton {
                    required property int modelData
                    objectName: "markerOpacity_" + modelData
                    words: modelData + "%"
                    checked: panel.p.markerOpacity === modelData
                    tip: qsTr("荧光笔不透明度 %1%（滚轮可微调）").arg(modelData)
                    onClicked: panel.change({markerOpacity: modelData})
                    onWheeled: (step) => panel.change({markerOpacity: panel.clampStep(panel.p.markerOpacity ?? 100, step * 5, 10, 100)})
                }
            }
            ValueLabel {
                value: panel.p.markerOpacity !== undefined ? panel.p.markerOpacity : 0
                presets: panel.p.markerOpacities !== undefined ? panel.p.markerOpacities : []
                suffix: "%"
                widest: "100"
                onWheeled: (step) => panel.change({markerOpacity: panel.clampStep(panel.p.markerOpacity ?? 100, step * 5, 10, 100)})
            }
        }

        Separator { visible: panel.showFill }
        Row { // fill: none, soft, solid
            visible: panel.showFill
            Repeater {
                model: [["none", qsTr("不填充")], ["soft", qsTr("浅色填充")], ["solid", qsTr("实心填充")]]
                delegate: PanelButton {
                    id: fillButton
                    required property int index
                    required property var modelData
                    checked: panel.p.fill === modelData[0]
                    tip: modelData[1]
                    onClicked: panel.change({fill: modelData[0]})
                    onWheeled: (step) => panel.change({fill: panel.cycle(["none", "soft", "solid"], panel.p.fill ?? "none", step)})

                    Rectangle {
                        x: panel.snap((panel.cellWidth - panel.fillIcon) / 2)
                        y: panel.snap((panel.controlHeight - panel.fillIcon) / 2)
                        width: panel.fillIcon
                        height: panel.fillIcon
                        radius: Theme.smallControlRadius
                        color: fillButton.index === 0 ? "transparent"
                             : fillButton.index === 1 ? Qt.rgba(fillButton.foreground.r, fillButton.foreground.g, fillButton.foreground.b, 0.3)
                             : fillButton.foreground
                        border.width: 1
                        border.color: fillButton.foreground
                    }
                }
            }
            OpacityButton { // the light fill's (#793); touched while there is none, that fill is what is wanted
                objectName: "fillOpacity"
                active: panel.p.fill === "soft"
                value: panel.p.fillOpacity ?? 20
                presets: panel.p.fillOpacities ?? []
                tip: qsTr("浅色填充的不透明度 %1%（点一下换一档，滚轮微调）").arg(value)
                onChosen: (percent) => panel.change({fill: "soft", fillOpacity: percent})
            }
        }

        Separator { visible: panel.showSizes }
        Row { // font sizes (text, numbers)
            id: sizes
            visible: panel.showSizes
            readonly property int current: panel.p.size ?? 18
            readonly property var presets: panel.p.sizes ?? []
            function step(delta: int) {
                panel.change({size: panel.clampStep(current, delta, 10, 120)})
            }
            Repeater {
                model: sizes.presets
                delegate: WordButton {
                    required property int modelData
                    words: String(modelData)
                    checked: sizes.current === modelData
                    tip: qsTr("字号 %1").arg(modelData)
                    tipKeys: "[  ]"
                    Accessible.name: tip
                    Accessible.checkable: true
                    Accessible.checked: checked
                    Accessible.onPressAction: clicked()
                    onClicked: panel.change({size: modelData})
                    onWheeled: (step) => sizes.step(step)
                }
            }
            PanelButton { // The space already reserved for a value between presets (#657, #912).
                id: moreSizes
                objectName: "captureFontSizes"
                width: Math.ceil((digits.advanceWidth + 2 * panel.textPad) / 4) * 4
                checked: sizes.presets.indexOf(sizes.current) < 0
                tip: qsTr("更多字号，滚轮微调")
                Accessible.role: Accessible.ButtonMenu
                Accessible.description: qsTr("字号 %1").arg(sizes.current)
                Accessible.onPressAction: clicked()
                onWheeled: (step) => sizes.step(step)
                onClicked: {
                    panel.tipItem = null
                    sizePicker.active = true
                    sizePicker.item?.open()
                }
                onVisibleChanged: if (!visible) sizePicker.item?.close()
                TextMetrics {
                    id: digits
                    text: "888"
                    font.pixelSize: Theme.fontCaption
                }
                Row {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: moreSizes.markOffsetY
                    spacing: 2
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: moreSizes.checked
                        text: String(sizes.current)
                        font.pixelSize: Theme.fontCaption
                        color: moreSizes.foreground
                    }
                    Glyph {
                        anchors.verticalCenter: parent.verticalCenter
                        iconName: "caret-down"
                        size: moreSizes.checked ? 12 : 16
                        color: moreSizes.foreground
                    }
                }
            }
        }

        Separator { visible: panel.showText }
        Row { // bold, and the coloured box behind the words
            visible: panel.showText
            PanelButton {
                id: boldButton
                checked: panel.p.bold === true
                tip: qsTr("粗体")
                onClicked: panel.change({bold: !boldButton.checked})

                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: parent.markOffsetY
                    glyph: String.fromCharCode(0xE8DD) // Bold
                    size: panel.boldGlyph
                    color: boldButton.foreground
                }
            }
            PanelButton {
                id: boxButton
                visible: !panel.tiled
                checked: panel.p.boxed === true
                tip: panel.p.boxed === true
                    ? qsTr("底框：已开启，色块改底框颜色；关闭后改文字颜色")
                    : qsTr("底框：给文字加背景框（开启后色块改底框颜色）")
                onClicked: panel.change({boxed: !boxButton.checked})

                Rectangle {
                    x: panel.snap((panel.cellWidth - panel.boxIconWidth) / 2)
                    y: panel.snap((panel.controlHeight - panel.boxIconHeight) / 2)
                    width: panel.boxIconWidth
                    height: panel.boxIconHeight
                    radius: Theme.smallControlRadius
                    color: "transparent"
                    border.width: 1
                    border.color: boxButton.foreground

                    Text {
                        anchors.centerIn: parent
                        text: "A"
                        color: boxButton.foreground
                        font.pixelSize: panel.boxLetter
                        font.weight: Theme.fontStrong
                    }
                }
            }
        }

        Separator { visible: panel.showStroke }
        Row { // the outline: none, thin, medium, thick; then its colour
            visible: panel.showStroke
            WordLabel {
                visible: panel.room >= 1200
                words: qsTr("描边")
            }
            Repeater {
                model: [[0, qsTr("无边"), qsTr("文字不描边")]].concat(panel.p.strokes !== undefined
                    ? panel.p.strokes.map((w, i) => [w, [qsTr("细"), qsTr("中"), qsTr("粗")][Math.min(i, 2)], qsTr("描边 %1").arg(w)]) : [])
                delegate: WordButton {
                    required property var modelData
                    words: modelData[1]
                    checked: panel.p.stroke === modelData[0]
                    tip: modelData[2]
                    onClicked: panel.change({stroke: modelData[0]})
                    onWheeled: (step) => panel.change({stroke: panel.clampStep(panel.p.stroke ?? 0, step, 0, 8)})
                }
            }
            PanelButton {
                id: strokeColorButton
                visible: panel.strokeOn
                checked: panel.strokeMode
                tip: qsTr("描边颜色：开启后，色块改为选描边的颜色")
                onClicked: panel.strokeMode = !panel.strokeMode

                Rectangle {
                    x: panel.snap((panel.cellWidth - panel.swatchSize) / 2)
                    y: panel.snap((panel.controlHeight - panel.swatchSize) / 2)
                    width: panel.swatchSize
                    height: panel.swatchSize
                    radius: Theme.smallControlRadius
                    color: panel.p.strokeColor !== undefined ? panel.p.strokeColor : "transparent"
                    border.width: 1
                    border.color: strokeColorButton.checked ? strokeColorButton.foreground : Theme.windowEdge
                }
            }
        }

        // The words over the whole picture (#805); not on the presenter's live desktop, which is no picture.
        Separator { visible: tiledRow.visible }
        Row {
            id: tiledRow
            visible: panel.p.tiled !== undefined && panel.picker
            WordButton {
                objectName: "tiledButton"
                words: qsTr("水印")
                tip: panel.tiled ? qsTr("改回一处文字") : qsTr("文字斜着铺满整张图，下次一点就用上次的字")
                checked: panel.tiled
                Accessible.checkable: true
                Accessible.checked: checked
                Accessible.onPressAction: clicked()
                onClicked: panel.change({tiled: !panel.tiled})
            }
            OpacityButton {
                objectName: "tileOpacity"
                visible: panel.tiled
                value: panel.p.tileOpacity ?? 30
                presets: panel.p.tileOpacities ?? []
                tip: qsTr("水印的不透明度 %1%（点一下换一档，滚轮微调）").arg(value)
                onChosen: (percent) => panel.change({tileOpacity: percent})
            }
            NumberButton {
                objectName: "tileAngle"
                visible: panel.tiled
                pattern: qsTr("倾斜 %1°")
                widest: "-90"
                value: panel.p.tileAngle ?? 30
                presets: panel.p.tileAngles ?? []
                tip: qsTr("文字的倾斜角度（点一下换一档，滚轮微调）")
                onChosen: (degrees) => panel.change({tileAngle: degrees})
                onWheeled: (step) => panel.change({tileAngle: panel.clampStep(value, step * 5, -90, 90)})
            }
            NumberButton {
                objectName: "tileGap"
                visible: panel.tiled
                pattern: qsTr("间距 %1")
                widest: "400"
                value: panel.p.tileGap ?? 60
                presets: panel.p.tileGaps ?? []
                tip: qsTr("两处文字隔多远（点一下换一档，滚轮微调）")
                onChosen: (gap) => panel.change({tileGap: gap})
                onWheeled: (step) => panel.change({tileGap: panel.clampStep(value, step * 10, 10, 400)})
            }
        }

        Separator { visible: panel.showCells }
        Row {
            id: effect
            visible: panel.showCells
            readonly property string label: panel.p.mode === "blur" ? qsTr("模糊强度") : qsTr("格子大小")
            function step(delta: int) {
                panel.change({cell: panel.clampStep(panel.p.cell, delta, strength.from, strength.to)})
            }

            WordLabel { words: effect.label }
            Controls.Slider {
                id: strength
                objectName: "redactionStrength"
                width: 120
                height: panel.controlHeight
                padding: 0
                from: 3
                to: 64
                stepSize: 1
                snapMode: Controls.Slider.SnapAlways
                value: panel.p.cell ?? 12
                focusPolicy: Qt.TabFocus
                Accessible.name: effect.label
                onMoved: if (value !== panel.p.cell) panel.change({cell: value})

                background: Rectangle {
                    x: 8
                    y: panel.snap((strength.height - height) / 2)
                    width: strength.width - 16
                    height: 4
                    radius: height / 2
                    color: Theme.chipBorder
                    Rectangle {
                        width: panel.snap(strength.visualPosition * parent.width)
                        height: parent.height
                        radius: parent.radius
                        color: Theme.accent
                    }
                }
                handle: Rectangle {
                    x: panel.snap(strength.visualPosition * (strength.width - width))
                    y: panel.snap((strength.height - height) / 2)
                    width: 16
                    height: 16
                    radius: width / 2
                    color: Theme.chipActive
                    border.width: Theme.edge(panel.dpr)
                    border.color: strength.visualFocus ? Theme.accent : Theme.chipBorder
                    Rectangle {
                        anchors.centerIn: parent
                        width: strength.pressed ? 8 : strength.hovered ? 12 : 10
                        height: width
                        radius: width / 2
                        color: Theme.accent
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.NoButton
                    onWheel: (wheel) => {
                        if (wheel.angleDelta.y !== 0)
                            effect.step(Math.sign(wheel.angleDelta.y))
                        wheel.accepted = true
                    }
                }
            }
            ValueLabel {
                value: panel.p.cell ?? 0
                always: true
                onWheeled: (step) => effect.step(step)
            }
        }

        Separator { visible: panel.showNumber }
        Row { // how this group writes its numbers
            visible: panel.showNumber
            Repeater {
                model: [["arabic", "1", qsTr("序号写成 1 2 3")], ["upper", "A", qsTr("序号写成 A B C")],
                    ["lower", "a", qsTr("序号写成 a b c")], ["roman", "I", qsTr("序号写成 Ⅰ Ⅱ Ⅲ（罗马数字）")],
                    ["circled", "①", qsTr("序号写成 ① ② ③（圈里的数字）")]]
                delegate: WordButton {
                    required property var modelData
                    width: panel.compactCell
                    words: modelData[1]
                    checked: panel.p.format === modelData[0]
                    tip: modelData[2]
                    onClicked: panel.change({format: modelData[0]})
                    onWheeled: (step) => panel.change({format: panel.cycle(["arabic", "upper", "lower", "roman", "circled"], panel.p.format ?? "arabic", step)})
                }
            }
        }

        Separator { visible: panel.showNumber }
        Row { // numbers: the group's first number, a new group
            visible: panel.showNumber
            PanelButton {
                id: startMinus
                width: panel.compactCell
                enabled: panel.p.start !== undefined && panel.p.start > 0
                tip: qsTr("起始值减 1")
                onClicked: panel.annot.setStart(panel.p.start - 1)

                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: startMinus.markOffsetY
                    iconName: "minus"
                    size: panel.stepGlyph
                    color: startMinus.foreground
                }
            }
            Item {
                id: startValue
                property string tip: qsTr("当前组起始值（滚轮或点两侧增减）")
                property string tipKeys: ""
                width: Math.max(panel.startWidth, Math.ceil((startText.implicitWidth + 8) / 4) * 4)
                height: panel.controlHeight

                Text {
                    id: startText
                    anchors.centerIn: parent
                    text: panel.p.start !== undefined ? String(panel.p.start) : ""
                    color: Theme.text
                    font.pixelSize: Theme.fontCaption
                }
                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.NoButton
                    onContainsMouseChanged: {
                        if (containsMouse)
                            panel.tipItem = startValue
                        else if (panel.tipItem === startValue)
                            panel.tipItem = null
                    }
                    onWheel: (wheel) => {
                        if (panel.p.start === undefined || !panel.annot)
                            return
                        const step = wheel.angleDelta.y > 0 ? 1 : wheel.angleDelta.y < 0 ? -1 : 0
                        if (step !== 0) {
                            const next = Math.max(0, Math.min(99999, panel.p.start + step))
                            if (next !== panel.p.start)
                                panel.annot.setStart(next)
                        }
                        wheel.accepted = true
                    }
                }
            }
            PanelButton {
                id: startPlus
                width: panel.compactCell
                enabled: panel.p.start !== undefined && panel.p.start < 99999
                tip: qsTr("起始值加 1")
                onClicked: panel.annot.setStart(panel.p.start + 1)

                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: startPlus.markOffsetY
                    iconName: "plus"
                    size: panel.stepGlyph
                    color: startPlus.foreground
                }
            }
            WordButton {
                words: qsTr("新组")
                tip: qsTr("另起一组：之后的序号从 1 重新数")
                onClicked: panel.annot.newSeries()
            }
        }

        Separator { visible: panel.redact }
        WordButton { // every place in the text that should be hidden, in one go
            visible: panel.redact
            words: panel.annot && panel.annot.smartBusy ? qsTr("识别中…")
                 : panel.annot && panel.annot.smartFound > 0 ? qsTr("智能打码 %1").arg(panel.annot.smartFound) : qsTr("智能打码")
            tip: qsTr("找出图里的手机号、证件号、银行卡、邮箱、密钥和本机用户名，一次全部打码")
            tipKeys: "Shift+B"
            onClicked: panel.annot.smartRedact()
        }

        WordButton { // the eraser's one choice: all of it at once
            objectName: "eraserClearAll"
            visible: panel.p.erasing === true
            enabled: panel.p.canClear === true
            words: qsTr("清除全部")
            tip: qsTr("删掉画的所有标注，按 Ctrl+Z 可以撤销")
            onClicked: panel.annot.clearAll()
        }

        Separator { visible: panel.showObject }
        Row { // the selected object: a layer up, a layer down, away
            visible: panel.showObject
            PanelButton {
                id: raiseButton
                visible: !panel.spotlight
                enabled: panel.p.canRaise === true
                tip: qsTr("上移一层")
                tipKeys: "Ctrl+]"
                onClicked: panel.annot.raise(false)

                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: parent.markOffsetY
                    glyph: String.fromCharCode(0xE74A) // Up
                    size: panel.layerGlyph
                    color: raiseButton.foreground
                }
            }
            PanelButton {
                id: lowerButton
                visible: !panel.spotlight
                enabled: panel.p.canLower === true
                tip: qsTr("下移一层")
                tipKeys: "Ctrl+["
                onClicked: panel.annot.lower(false)

                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: parent.markOffsetY
                    glyph: String.fromCharCode(0xE74B) // Down
                    size: panel.layerGlyph
                    color: lowerButton.foreground
                }
            }
            PanelButton {
                id: deleteButton
                tip: qsTr("删除")
                tipKeys: "Delete"
                onClicked: panel.annot.deleteSelection()

                Glyph {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: parent.markOffsetY
                    glyph: String.fromCharCode(0xE74D) // Delete
                    size: panel.layerGlyph
                    color: deleteButton.foreground
                }
            }
        }
        Separator { visible: panel.kind >= 0 || panel.p.selected === true }
        PanelButton { // the defaults again, for the object and for the tool
            id: resetButton
            objectName: "captureStyleReset"
            visible: panel.kind >= 0 || panel.p.selected === true
            tip: qsTr("恢复默认样式")
            onClicked: panel.annot.resetStyle()

            Glyph {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: parent.markOffsetY
                glyph: String.fromCharCode(0xE777) // UpdateRestore
                size: panel.layerGlyph
                color: resetButton.foreground
            }
        }
    }

    // The grid is built only when a size beyond the four shortcuts is wanted.
    Loader {
        id: sizePicker
        active: false
        sourceComponent: Controls.Popup {
            id: sizeMenu
            readonly property var choices: [10, 12, 14, 16, 18, 20, 22, 24, 26, 28,
                                            32, 36, 40, 48, 56, 64, 72, 80, 96, 120]
            // Pin and presentation toolbars have only their own height.
            popupType: panel.flat || !panel.picker ? Controls.Popup.Window : Controls.Popup.Item
            parent: panel.Window.contentItem
            margins: 4
            padding: panel.pad
            width: grid.cellWidth * 5 + padding * 2
            height: grid.cellHeight * 4 + padding * 2
            modal: true
            dim: false
            focus: true
            closePolicy: Controls.Popup.CloseOnEscape | Controls.Popup.CloseOnPressOutside
            enter: null
            exit: null
            onAboutToShow: {
                const at = moreSizes.mapToItem(parent, moreSizes.width / 2, 0)
                const bar = panel.toolbarRect.width > 0 ? panel.toolbarRect
                            : panel.mapToItem(parent, Qt.rect(0, 0, panel.width, panel.height))
                const above = bar.y - height - 4
                const below = bar.y + bar.height + 4
                const fitsBelow = below + height + margins <= parent.height
                x = panel.snap(at.x - width / 2)
                const down = popupType === Controls.Popup.Window ? panel.direction > 0
                             : fitsBelow && (panel.direction > 0 || above < margins)
                y = panel.snap(down ? below : above)
                const frame = panel.Window.window?.frame
                if (frame)
                    frame.addPopup(background)
            }
            onOpened: grid.currentIndex = choices.indexOf(sizes.current)
            function choose(value: int) {
                close()
                panel.change({size: value})
            }
            background: Hook {
                part: Theme.menuFrame
                dpr: panel.dpr
            }
            contentItem: GridView {
                id: grid
                objectName: "captureSizeChoices"
                focus: true
                interactive: false
                keyNavigationEnabled: true
                Accessible.name: moreSizes.tip
                cellWidth: moreSizes.width
                cellHeight: panel.controlHeight
                model: sizeMenu.visible ? sizeMenu.choices : []
                Keys.onReturnPressed: if (currentIndex >= 0) sizeMenu.choose(model[currentIndex])
                Keys.onEnterPressed: if (currentIndex >= 0) sizeMenu.choose(model[currentIndex])
                delegate: WordButton {
                    required property int modelData
                    objectName: "captureFontSize" + modelData
                    width: grid.cellWidth
                    words: String(modelData)
                    checked: GridView.isCurrentItem
                    Accessible.name: qsTr("字号 %1").arg(modelData)
                    Accessible.checkable: true
                    Accessible.checked: checked
                    Accessible.onPressAction: clicked()
                    onClicked: sizeMenu.choose(modelData)
                }
            }
        }
    }

    HoverTip {
        target: panel.visible && !panel.dragging ? panel.tipItem : null
        text: panel.tipItem ? panel.tipItem.tip : ""
        shortcut: panel.tipItem ? panel.tipItem.tipKeys : ""
        host: panel.tipHost
    }

    // ---- the parts ----

    // A square button: accentFill and white marks when checked. Its marks
    // are its children, coloured with `foreground`.
    component PanelButton: Item {
        id: button

        property bool checked: false
        property string tip
        property string tipKeys
        readonly property color foreground: face.out("foreground", checked ? Theme.accentText : Theme.text)
        // Where the marks on it sit (they go down a little when a key is pressed).
        readonly property real markOffsetY: face.out("contentOffsetY", 0)

        signal clicked()
        signal wheeled(int step)

        width: panel.cellWidth
        height: panel.controlHeight
        opacity: enabled ? 1 : face.out("disabledOpacity", 0.45)
        Accessible.role: Accessible.Button
        Accessible.name: tip

        Hook { // the style's key (Theme.keySurface)
            id: face
            anchors.fill: parent
            part: Theme.keySurface
            hovered: area.containsMouse
            pressed: area.pressed
            checked: button.checked
            flat: true
            role: "toolbar"
            dpr: panel.dpr
        }

        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            onClicked: button.clicked()
            onWheel: (wheel) => {
                const step = wheel.angleDelta.y > 0 ? 1 : wheel.angleDelta.y < 0 ? -1 : 0
                if (step !== 0)
                    button.wheeled(step)
                wheel.accepted = true
            }
            onContainsMouseChanged: {
                if (containsMouse)
                    panel.tipItem = button
                else if (panel.tipItem === button)
                    panel.tipItem = null
            }
        }
    }

    // A button with a word or a number on it, as wide as that needs (in
    // steps of 4 logical px, whole device pixels at 125 %, 150 %, 175 %).
    component WordButton: PanelButton {
        id: wordButton

        property string words

        width: Math.max(panel.cellWidth, Math.ceil((wordText.implicitWidth + 2 * panel.textPad) / 4) * 4)
        Accessible.name: words

        Text {
            id: wordText
            anchors.centerIn: parent
            anchors.verticalCenterOffset: wordButton.markOffsetY
            text: wordButton.words
            color: wordButton.foreground
            font.pixelSize: Theme.fontCaption
        }
    }

    // A number with its name on it: a click goes to the next preset, the wheel is the caller's. As wide as
    // with its longest number, so that nothing moves while the wheel turns.
    component NumberButton: WordButton {
        id: numberButton

        property string pattern
        property string widest
        property int value: 0
        property var presets: []

        signal chosen(int number)

        words: pattern.arg(value)
        width: Math.max(panel.cellWidth, Math.ceil((widestWords.advanceWidth + 2 * panel.textPad) / 4) * 4)
        onClicked: chosen(panel.nextPreset(presets, value))

        TextMetrics {
            id: widestWords
            text: numberButton.pattern.arg(numberButton.widest)
            font.pixelSize: Theme.fontCaption
        }
    }

    // An opacity: a click goes to its next preset, the wheel by 5 %. Always as
    // wide as at 100 %, so that nothing moves while the wheel turns.
    component OpacityButton: PanelButton {
        id: opacityButton

        property int value: 100
        property var presets: []
        property bool active: true // what it sets shows now; else a click puts the number it has to use
        readonly property color ink: active ? foreground : Theme.subtext
        readonly property int gap: 4

        signal chosen(int percent)

        width: Math.ceil((panel.layerGlyph + gap + widestPercent.advanceWidth + 2 * panel.textPad) / 4) * 4
        onClicked: chosen(active ? panel.nextPreset(presets, value) : value)
        onWheeled: (step) => chosen(panel.clampStep(value, step * 5, 10, 100))

        TextMetrics {
            id: widestPercent
            text: "100%"
            font.pixelSize: Theme.fontCaption
        }
        Glyph {
            id: opacityGlyph
            x: panel.snap((opacityButton.width - panel.layerGlyph - opacityButton.gap - percentText.implicitWidth) / 2)
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: opacityButton.markOffsetY
            iconName: "drop-half"
            size: panel.layerGlyph
            color: opacityButton.ink
        }
        Text {
            id: percentText
            x: opacityGlyph.x + panel.layerGlyph + opacityButton.gap
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: opacityButton.markOffsetY
            text: opacityButton.value + "%"
            color: opacityButton.ink
            font.pixelSize: Theme.fontCaption
        }
    }

    // Words that are not a button.
    component WordLabel: Item {
        id: label

        property string words
        property int minWidth: 0
        property bool strong: false

        width: Math.max(minWidth, Math.ceil((labelText.implicitWidth + 2 * panel.textPad) / 4) * 4)
        height: panel.controlHeight

        Text {
            id: labelText
            anchors.centerIn: parent
            text: label.words
            color: label.strong ? Theme.text : Theme.subtext
            font.pixelSize: Theme.fontCaption
        }
    }

    // A width, size or cell ([ and ] and the wheel go through more steps than
    // the presets): its number shown beside them, so the panel never hides
    // what is in use. Where the presets show no number (the line widths) it
    // is always there; where they do, only between them. Either way the label
    // is there and keeps the width of the longest number, so that the panel does
    // not grow and shrink while the wheel turns (GitHub #657).
    component ValueLabel: WordLabel {
        id: valLabel
        property int value
        property var presets: []
        property string suffix: ""
        property bool always: false // the presets' buttons have no number on them
        property bool zero: false // 0 is a value too (a corner radius), not "none"
        property string widest: "88" // the longest the number reads, without the suffix
        signal wheeled(int step)

        visible: value > 0 || zero
        words: always || presets.indexOf(value) < 0 ? String(value) + suffix : ""
        minWidth: Math.ceil((widestMetrics.advanceWidth + 2 * panel.textPad) / 4) * 4
        strong: true

        TextMetrics {
            id: widestMetrics
            text: valLabel.widest + valLabel.suffix
            font.pixelSize: Theme.fontCaption
        }

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.NoButton
            onWheel: (wheel) => {
                const step = wheel.angleDelta.y > 0 ? 1 : wheel.angleDelta.y < 0 ? -1 : 0
                if (step !== 0)
                    valLabel.wheeled(step)
                wheel.accepted = true
            }
        }
    }

    // A thin upright line between groups (the style's separator), on whole device pixels.
    component Separator: Item {
        width: panel.separatorWidth
        height: panel.controlHeight

        Hook {
            y: panel.snap((panel.controlHeight - panel.separatorHeight) / 2)
            width: panel.separatorWidth
            height: panel.separatorHeight
            part: Theme.separator
            orientation: Qt.Vertical
            dpr: panel.dpr
        }
    }
}
