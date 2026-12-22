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
    readonly property PdfPageModel pages: preview.pages
    readonly property bool shown: preview.kind === FilePreview.Pages
    readonly property alias view: flick

    function onPixel(v) { return Math.round(v * dpr) / dpr }

    visible: shown
    onShownChanged: flick.lay()
    onDprChanged: flick.lay()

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

        anchors.fill: parent
        contentWidth: root.pages.contentWidth
        contentHeight: root.pages.contentHeight
        flickableDirection: Flickable.AutoFlickIfNeeded
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height || contentWidth > width
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("PDF 的页面")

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
        objectName: "previewPagesBar"
        dpr: root.dpr
        flickable: flick
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
    }

    Timer {
        id: numberStays
        interval: 1200
    }
    Rectangle { // which page this is, while it scrolls
        objectName: "previewPageNumber"
        readonly property bool wanted: root.pages.pageCount > 1 && numberStays.running
        x: root.onPixel((parent.width - width) / 2)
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
