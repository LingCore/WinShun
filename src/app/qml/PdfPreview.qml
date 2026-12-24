pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// The pages of a PDF nothing else on this PC shows (FilePreview.Pages, GitHub
// #813), one under another and as wide as the view: the wheel scrolls, Ctrl
// and the wheel zoom about the pointer, a double click goes to twice the size
// and back, a drag moves them. Where every page is and which of them are here
// is PdfPageModel's; the pictures are drawn on another thread.
Item {
    id: root

    required property FilePreview preview
    required property real dpr
    property real resizeMargin: 0
    readonly property PdfPageModel pages: preview.pages
    readonly property bool shown: preview.kind === FilePreview.Pages
    readonly property int railWidth: 120 // multiple of 4: whole device pixels at 100/125/150/175 %
    readonly property bool showThumbs: shown && pages.pageCount > 1 && preview.pdfThumbnails && width >= 560
    readonly property alias view: flick

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    visible: shown
    onShownChanged: flick.lay()
    onDprChanged: flick.lay()

    // Left page-thumbnail sidebar for multi-page PDFs (auto-hidden when narrow).
    Item {
        id: thumbRail
        objectName: "previewPdfThumbs"
        visible: root.showThumbs
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: root.showThumbs ? root.railWidth : 0
        clip: true
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("页面缩略图")

        Rectangle {
            anchors.fill: parent
            color: Theme.layer
            opacity: Theme.backdrop && SystemTheme.materials ? 0.6 : 1
        }

        ListView {
            id: thumbList
            objectName: "previewPdfThumbList"
            anchors.left: parent.left
            anchors.right: railRule.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            topMargin: 8
            bottomMargin: 8
            spacing: 6
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true
            cacheBuffer: 320
            model: root.showThumbs ? root.pages.pageCount : 0
            Accessible.role: Accessible.List
            Accessible.name: qsTr("页面缩略图")

            function keepCurrentVisible() {
                if (!root.showThumbs || root.pages.currentPage < 1 || count === 0)
                    return
                positionViewAtIndex(Math.min(count - 1, root.pages.currentPage - 1), ListView.Contain)
            }

            onVisibleChanged: if (visible) Qt.callLater(keepCurrentVisible)

            Connections {
                target: root.pages
                function onCurrentPageChanged() { Qt.callLater(thumbList.keepCurrentVisible) }
                function onOpened() { Qt.callLater(thumbList.keepCurrentVisible) }
            }

            ListWheelScroll {
                view: thumbList
                logicalPixelSteps: true
                animate: SystemTheme.animations
            }

            delegate: Item {
                id: thumbItem
                objectName: "previewPdfThumb"
                required property int index
                readonly property int pageNumber: index + 1
                readonly property bool current: root.pages.currentPage === pageNumber
                readonly property size pageBox: (root.pages.serial, root.pages.thumbnailSize(index, 78, 108, root.dpr))
                readonly property real padTop: 6
                readonly property real padBottom: 5
                readonly property real labelGap: 4
                readonly property real borderThickness: current ? Math.max(Theme.edge(root.dpr), root.onPixel(2)) : Theme.edge(root.dpr)

                function jump() {
                    flick.cancelFlick()
                    flick.place(root.pages.jumpToPage(pageNumber))
                    numberStays.restart()
                }

                width: thumbList.width
                height: root.onPixel(padTop + Math.max(24, pageBox.height) + labelGap + pageLabel.implicitHeight + padBottom)
                Accessible.role: Accessible.ListItem
                Accessible.name: qsTr("第 %1 页").arg(pageNumber)
                Accessible.onPressAction: jump()

                Rectangle {
                    id: thumbCard
                    x: 8
                    width: parent.width - 20
                    height: parent.height
                    radius: Theme.smallRadius
                    color: thumbItem.current ? Theme.selection : thumbArea.containsMouse ? Theme.hover : "transparent"
                }

                Rectangle {
                    id: paperFrame
                    readonly property real imgX: root.onPixel(thumbCard.x + (thumbCard.width - thumbItem.pageBox.width) / 2)
                    readonly property real imgY: root.onPixel(thumbItem.padTop
                        + (Math.max(24, thumbItem.pageBox.height) - thumbItem.pageBox.height) / 2)
                    x: imgX - thumbItem.borderThickness
                    y: imgY - thumbItem.borderThickness
                    width: thumbItem.pageBox.width + 2 * thumbItem.borderThickness
                    height: thumbItem.pageBox.height + 2 * thumbItem.borderThickness
                    color: thumbItem.current ? Theme.accent : Theme.divider
                }

                Rectangle {
                    id: paperBg
                    x: paperFrame.imgX
                    y: paperFrame.imgY
                    width: thumbItem.pageBox.width
                    height: thumbItem.pageBox.height
                    color: "#FFFFFF"

                    Image {
                        objectName: "previewPdfThumbImage"
                        anchors.fill: parent
                        source: root.showThumbs && width > 0 && height > 0
                            ? (root.pages.serial, root.pages.thumbnailSource(thumbItem.index, width, height, root.dpr))
                            : ""
                        asynchronous: true
                        cache: false
                        smooth: false
                    }
                }

                Text {
                    id: pageLabel
                    anchors.horizontalCenter: thumbCard.horizontalCenter
                    y: root.onPixel(thumbItem.padTop + Math.max(24, thumbItem.pageBox.height) + thumbItem.labelGap)
                    text: thumbItem.pageNumber
                    textFormat: Text.PlainText
                    color: thumbItem.current ? Theme.accent : Theme.subtext
                    font.pixelSize: Theme.uiSmall
                    font.weight: thumbItem.current ? Theme.fontStrong : Font.Normal
                    font.features: { "tnum": 1 }
                }

                MouseArea {
                    id: thumbArea
                    anchors.fill: thumbCard
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: thumbItem.jump()
                }
            }
        }

        ListScrollBar {
            objectName: "previewPdfThumbsBar"
            dpr: root.dpr
            flickable: thumbList
            anchors.right: railRule.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
        }

        Hook {
            id: railRule
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Theme.edge(root.dpr)
            part: Theme.separator
            orientation: Qt.Vertical
            dpr: root.dpr
        }
    }

    Flickable {
        id: flick
        objectName: "previewPages"
        // Being put somewhere: the steps between are not where its user went.
        property bool placing: false
        // The view's corner beside the device pixel it is on (a page's header may end between two).
        property point offPixel

        function place(at: point) {
            placing = true
            contentX = at.x
            contentY = at.y
            placing = false
            root.pages.moveTo(contentX, contentY)
        }
        function lay() {
            if (!root.shown || width <= 0 || height <= 0)
                return
            cancelFlick()
            const corner = mapToItem(null, 0, 0)
            offPixel = Qt.point(corner.x - root.onPixel(corner.x), corner.y - root.onPixel(corner.y))
            placing = true
            place(root.pages.setView(width, height, root.dpr))
        }
        function zoomTo(zoom: real, x: real, y: real) {
            cancelFlick()
            placing = true
            place(root.pages.zoomTo(zoom, x, y))
        }
        function moveBy(dx: real, dy: real) {
            cancelFlick()
            contentX = Math.max(0, Math.min(contentWidth - width, contentX + dx))
            contentY = Math.max(0, Math.min(contentHeight - height, contentY + dy))
        }

        anchors.left: thumbRail.right
        anchors.right: parent.right
        // Extra breathing room for the prominent scrollbar on wide windows without shrinking narrow 360 px pages.
        anchors.rightMargin: root.pages.pageCount > 1 && root.width >= 560 ? root.onPixel(root.resizeMargin + 4) : 0
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        clip: true
        contentWidth: root.pages.contentWidth
        contentHeight: root.pages.contentHeight
        flickableDirection: Flickable.AutoFlickIfNeeded
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height || contentWidth > width
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("PDF 的页面")

        onXChanged: lay()
        onWidthChanged: lay()
        onHeightChanged: lay()
        onContentXChanged: if (!placing) root.pages.moveTo(contentX, contentY)
        onContentYChanged: {
            if (placing)
                return
            root.pages.moveTo(contentX, contentY)
            numberStays.restart()
        }

        Connections {
            target: root.pages
            function onOpened() {
                flick.lay()
                numberStays.stop()
                if (root.pages.currentPage > 1) // at a word searched for: which page that is
                    numberStays.start()
            }
            function onPlaceWanted(content) {
                flick.place(content)
                numberStays.restart()
            }
        }
        Connections {
            target: root.shown ? root.preview : null
            function onZoomRequested(action) {
                flick.zoomTo(action === FilePreview.ZoomIn ? root.pages.zoom * 1.2
                             : action === FilePreview.ZoomOut ? root.pages.zoom / 1.2 : 1, flick.width / 2, flick.height / 2)
            }
        }

        Item {
            // On whole device pixels wherever a scroll or a flick is, or a
            // page's pixels would not be on the screen's.
            transform: Translate {
                x: flick.contentX - root.onPixel(flick.contentX) - flick.offPixel.x
                y: flick.contentY - root.onPixel(flick.contentY) - flick.offPixel.y
            }

            Repeater {
                model: root.shown ? root.pages : null

                delegate: Item {
                    id: sheet
                    required property int page
                    required property real pageX
                    required property real pageY
                    required property real pageWidth
                    required property real pageHeight
                    required property string source
                    required property string partSource
                    required property rect part
                    readonly property bool failed: whole.status === Image.Error
                    property bool slow: false

                    objectName: "previewPage"
                    x: pageX
                    y: pageY
                    width: pageWidth
                    height: pageHeight
                    Accessible.role: Accessible.Graphic
                    Accessible.name: qsTr("第 %1 页").arg(page)

                    Rectangle { // its edge
                        anchors.fill: parent
                        anchors.margins: -Theme.edge(root.dpr)
                        color: Theme.divider
                    }
                    Rectangle { // the paper: a document's is white in the dark too
                        anchors.fill: parent
                        color: "#FFFFFF"
                    }
                    Image {
                        id: whole
                        objectName: "previewPageImage"
                        anchors.fill: parent
                        source: sheet.source
                        // At another size, the one there is stretched until its own is drawn.
                        retainWhileLoading: true
                        cache: false
                        smooth: implicitWidth !== Math.round(width * root.dpr)
                    }
                    Image { // zoomed in far: what is in sight of it, sharp
                        id: sharp
                        objectName: "previewPagePart"
                        property rect at // where the picture there is belongs on the page (0..1)
                        x: at.x * sheet.width
                        y: at.y * sheet.height
                        width: at.width * sheet.width
                        height: at.height * sheet.height
                        visible: at.width > 0
                        source: sheet.partSource
                        retainWhileLoading: true
                        cache: false
                        smooth: implicitWidth !== Math.round(width * root.dpr)
                        onStatusChanged: {
                            if (status === Image.Ready)
                                at = sheet.part
                            else if (status !== Image.Loading)
                                at = Qt.rect(0, 0, 0, 0)
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        width: parent.width - 16
                        visible: sheet.failed || (sheet.slow && whole.implicitWidth === 0)
                        text: sheet.failed ? qsTr("这一页显示不了，可能已损坏或内容太复杂") : qsTr("正在读取…")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                        color: "#5C5C5C" // on the white paper
                        font.pixelSize: Theme.uiBody
                    }
                    Timer {
                        interval: 600
                        running: whole.implicitWidth === 0 && !sheet.failed
                        onTriggered: sheet.slow = true
                    }
                }
            }
        }

        ListWheelScroll {
            view: flick
            acceptedModifiers: Qt.NoModifier
            lineHeight: 36 // three to a notch: a page in about ten
            animate: SystemTheme.animations
        }
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedModifiers: Qt.ControlModifier
            onWheel: event => {
                if (event.angleDelta.y !== 0)
                    flick.zoomTo(root.pages.zoom * Math.pow(1.2, event.angleDelta.y / 120), event.x, event.y)
            }
        }
        WheelHandler { // sideways, zoomed in
            acceptedDevices: PointerDevice.Mouse
            acceptedModifiers: Qt.ShiftModifier
            enabled: flick.contentWidth > flick.width
            onWheel: event => flick.moveBy(-event.angleDelta.y / 120 * 108, 0)
        }
        TapHandler {
            onDoubleTapped: eventPoint => flick.zoomTo(Math.abs(root.pages.zoom - 1) < 0.001 ? 2 : 1,
                                                       eventPoint.position.x, eventPoint.position.y)
        }
    }
    ListScrollBar {
        id: pageBar
        objectName: "previewPagesBar"
        dpr: root.dpr
        flickable: flick
        prominent: true
        anchors.right: parent.right
        anchors.rightMargin: root.resizeMargin
        anchors.top: parent.top
        anchors.bottom: parent.bottom
    }

    Timer {
        id: numberStays
        interval: 1200
    }
    Rectangle { // which page this is, while it scrolls or drags the slider
        objectName: "previewPageNumber"
        readonly property bool wanted: root.pages.pageCount > 1 && (numberStays.running || pageBar.pressed)
        x: root.onPixel(flick.x + (flick.width - width) / 2)
        y: root.onPixel(parent.height - height - 12)
        width: root.onPixel(number.implicitWidth + 24)
        height: root.onPixel(number.implicitHeight + 12)
        radius: Theme.controlRadius
        color: Theme.menuBackground
        border.width: Theme.edge(root.dpr)
        border.color: Theme.windowEdge
        visible: opacity > 0
        opacity: wanted ? 1 : 0
        Behavior on opacity {
            enabled: SystemTheme.animations
            NumberAnimation { duration: 120 }
        }

        Text {
            id: number
            anchors.centerIn: parent
            text: qsTr("第 %1 / %2 页").arg(root.pages.currentPage).arg(root.pages.pageCount)
            textFormat: Text.PlainText
            color: Theme.text
            font.pixelSize: Theme.uiCaption
            font.features: { "tnum": 1 }
        }
    }
}
