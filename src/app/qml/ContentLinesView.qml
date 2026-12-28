pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import WinShun

ListView {
    id: view
    required property ContentPane pane
    property bool textView: false
    property real dpr: 0 // the window's, passed by the host (GitHub #111)
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio // Screen only without one
    readonly property bool wrapped: pane.wordWrap
    readonly property int fontScale: pane.fontScale
    readonly property real bodyPointSize: (fontScale === 100 ? Theme.uiBody : Math.max(9, Math.round(Theme.uiBody * fontScale / 100.0 * pixelRatio) / pixelRatio)) * 0.75
    readonly property real captionPointSize: (fontScale === 100 ? Theme.uiCaption : Math.max(8, Math.round(Theme.uiCaption * fontScale / 100.0 * pixelRatio) / pixelRatio)) * 0.75
    readonly property real viewportWidth: Math.max(0, width)
    property real widestRow: 0
    function resetHorizontal() {
        widestRow = 0
        contentX = 0
    }
    objectName: textView ? "contentTextLines" : "contentHitLines"
    model: textView ? pane.textLines : pane.hits
    clip: true
    reuseItems: true
    spacing: 2
    bottomMargin: !wrapped && horizontalScroll.visible ? 12 : 4
    contentWidth: wrapped ? viewportWidth : Math.max(viewportWidth, widestRow)
    flickableDirection: wrapped ? Flickable.VerticalFlick : Flickable.AutoFlickIfNeeded
    boundsBehavior: Flickable.StopAtBounds
    activeFocusOnTab: true
    Keys.onReturnPressed: pane.openCurrent()
    Keys.onEnterPressed: pane.openCurrent()
    Keys.onDownPressed: pane.nextMatch(1)
    Keys.onUpPressed: pane.nextMatch(-1)
    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
    ScrollBar.horizontal: ScrollBar {
        id: horizontalScroll
        objectName: "contentLinesHScroll"
        visible: !view.wrapped && view.contentWidth > view.viewportWidth
        height: 8
        contentItem: Rectangle { implicitHeight: 6; radius: Theme.pillRadius(height); color: Theme.faint }
    }
    ListWheelScroll {
        view: view
        acceptedModifiers: Qt.NoModifier
        lineHeight: Math.max(18, Math.round(view.bodyPointSize / 0.75) + 6)
        logicalPixelSteps: true
        animate: SystemTheme.animations
    }
    WheelHandler {
        acceptedModifiers: Qt.ControlModifier
        onWheel: event => {
            if (event.angleDelta.y !== 0)
                view.pane.adjustFontScale(event.angleDelta.y > 0 ? 1 : -1)
        }
    }
    WheelHandler {
        enabled: !view.wrapped
        acceptedModifiers: Qt.ShiftModifier
        onWheel: event => {
            const delta = event.angleDelta.y !== 0 ? event.angleDelta.y : event.angleDelta.x
            const maxX = Math.max(0, view.contentWidth - view.viewportWidth)
            view.contentX = Math.max(0, Math.min(maxX, view.contentX - delta))
        }
    }
    onWrappedChanged: resetHorizontal()
    onFontScaleChanged: resetHorizontal()
    onCountChanged: resetHorizontal()
    Connections {
        target: view.pane
        function onChanged() {
            if (view.pane.busy)
                view.resetHorizontal()
        }
        function onPositionRequested(hitRow, textRow) {
            const row = view.textView ? textRow : hitRow
            if (row >= 0) Qt.callLater(() => view.positionViewAtIndex(row, ListView.Contain))
        }
    }
    delegate: Item {
        id: row
        required property int index
        required property string html
        required property string location
        required property string heading
        required property bool hit
        required property bool current
        required property string number
        function reportWidth() {
            if (!view.wrapped) {
                const needed = 50 + editor.implicitWidth + 16
                if (needed > view.widestRow)
                    view.widestRow = Math.ceil(needed)
            }
        }
        width: view.wrapped ? view.viewportWidth : Math.max(view.viewportWidth, view.widestRow)
        height: headingBox.height + Math.max(Math.round(28 * view.fontScale / 100), editor.contentHeight + 12)
        Component.onCompleted: reportWidth()
        ListView.onReused: {
            editor.deselect()
            reportWidth()
        }
        Item {
            id: headingBox
            width: parent.width
            height: visible ? headingText.implicitHeight + 10 : 0
            visible: row.heading.length > 0
            Text {
                id: headingText
                x: view.wrapped ? 0 : view.contentX
                width: view.viewportWidth
                text: row.heading
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.subtext
                font.pointSize: view.captionPointSize
            }
        }
        Hook { // the style's highlight: the current line chosen, the others that matched lightly
            anchors.top: headingBox.bottom
            anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
            part: Theme.rowHighlight
            selected: row.current
            hovered: row.hit && !row.current
            current: row.current
            role: "list"
            dpr: view.pixelRatio
        }
        Text {
            x: 6; y: headingBox.height + 6
            width: 36
            text: row.number
            color: Theme.subtext
            horizontalAlignment: Text.AlignRight
            font.pointSize: view.captionPointSize
            font.features: ({ "tnum": 1 })
        }
        TextEdit {
            id: editor
            x: 50; y: headingBox.height + 6
            width: view.wrapped ? Math.max(0, parent.width - 60) : Math.max(parent.width - 60, implicitWidth)
            readOnly: true
            selectByMouse: true
            activeFocusOnTab: false
            textFormat: TextEdit.RichText
            text: row.html.length > 0 ? row.html : " "
            wrapMode: view.wrapped ? TextEdit.Wrap : TextEdit.NoWrap
            color: row.hit || view.textView ? Theme.text : Theme.subtext
            selectionColor: Theme.textSelection
            selectedTextColor: Theme.text
            font.pointSize: view.bodyPointSize
            Accessible.name: row.location
            onImplicitWidthChanged: row.reportWidth()
            TapHandler {
                acceptedButtons: Qt.LeftButton
                onTapped: view.pane.selectLine(row.index, view.textView)
                onDoubleTapped: view.pane.activateLine(row.index, view.textView)
            }
        }
    }
    Text {
        anchors.centerIn: parent
        width: parent.width - 32
        visible: view.count === 0 && !view.pane.busy
        text: view.pane.title.length > 0 ? qsTr("没有可显示的内容，请检查筛选条件或读取提示") : qsTr("选择左侧文件查看详情")
        wrapMode: Text.Wrap
        horizontalAlignment: Text.AlignHCenter
        color: Theme.subtext
        font.pixelSize: Theme.uiBody
    }
}
