pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import WinShun

Rectangle {
    id: root
    property real dpr: 0 // the window's, passed by the host (GitHub #111)
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio // Screen only without one
    required property ContentPane pane
    required property Launcher launcher
    property bool compact: false
    property bool previewOnly: false
    property int hoveredTab: -1
    property int pressedTab: -1
    signal searchFocusRequested()
    // Beside the rows it may be the window's own surface (liquid's glass);
    // over them (compact) it has to hide them.
    color: !root.compact && Theme.tok("paneClear", false) ? "transparent" : Theme.background
    objectName: "contentPaneView"

    function handleKey(event) {
        if (root.previewOnly)
            return false
        const mods = event.modifiers & ~Qt.KeypadModifier
        const digit = SearchKeys.shiftDigit(event)
        if (digit > 0) {
            pane.tab = digit - 1
        } else if (event.key === Qt.Key_F3 && (mods === Qt.NoModifier || mods === Qt.ShiftModifier)) {
            if (pane.tab !== 1 && pane.tab !== 2) pane.tab = 1
            pane.nextMatch(mods === Qt.ShiftModifier ? -1 : 1)
        } else if (event.key === Qt.Key_F && mods === Qt.ControlModifier) {
            pane.tab = 1
            Qt.callLater(() => { if (page.status === Loader.Ready && page.item.focusFilter) page.item.focusFilter() })
        } else return false
        event.accepted = true
        return true
    }
    Keys.onPressed: event => {
        if (root.handleKey(event)) return
        if (event.key === Qt.Key_Escape) {
            if (root.previewOnly)
                root.launcher.closePanelPreview()
            root.searchFocusRequested()
            event.accepted = true
        }
    }
    Binding { target: root.pane; property: "highlightColor"; value: Theme.matchColor }
    Binding { target: root.pane; property: "highlightWeight"; value: Theme.matchWeight }

    MouseArea {
        anchors.fill: parent
        enabled: root.compact
        acceptedButtons: Qt.AllButtons
        onWheel: wheel => { wheel.accepted = true }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 10
            spacing: 6
            Text {
                Layout.fillWidth: true
                text: root.previewOnly ? (root.pane.filePreview.name || qsTr("预览"))
                    : root.pane.tab === 0 || root.pane.tab === 4 ? qsTr("本次内容搜索")
                    : root.pane.title.length > 0 ? root.pane.title : qsTr("内容详情")
                textFormat: Text.PlainText
                elide: Text.ElideMiddle
                color: Theme.text
                font.pixelSize: Theme.uiBody
                font.weight: Theme.fontStrong
            }
            FlatButton {
                dpr: root.pixelRatio
                Layout.preferredHeight: 30
                flat: true
                text: qsTr("打开")
                visible: root.previewOnly || (root.pane.tab > 0 && root.pane.tab < 4)
                enabled: root.previewOnly ? root.pane.filePreview.path.length > 0 : root.pane.title.length > 0 && !root.pane.busy
                onClicked: {
                    if (root.previewOnly)
                        root.pane.filePreview.openFile()
                    else
                        root.pane.openCurrent()
                }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("打开当前文件")
            }
            FlatButton {
                dpr: root.pixelRatio
                Layout.preferredHeight: 30
                Layout.preferredWidth: root.compact ? implicitWidth : 30
                objectName: "contentPaneClose"
                flat: true
                glyph: root.compact ? "ph:arrow-left" : "ph:x"
                text: root.compact ? qsTr("返回列表") : ""
                onClicked: {
                    if (root.previewOnly)
                        root.launcher.closePanelPreview()
                    else
                        root.pane.opened = false
                    root.searchFocusRequested()
                }
                Accessible.role: Accessible.Button
                Accessible.name: root.previewOnly ? qsTr("关闭预览") : qsTr("收起内容详情")
            }
        }
        TabBar {
            id: tabs
            implicitWidth: 320
            implicitHeight: 36
            objectName: "contentPaneTabs"
            visible: !root.previewOnly
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            spacing: 0
            currentIndex: root.pane.tab
            // The style's tabs (Theme.segmented, role "tabs"): the hover, and the chosen one's mark.
            background: Hook {
                id: tabsPart
                part: Theme.segmented
                count: 5
                currentIndex: tabs.currentIndex
                hoveredIndex: root.hoveredTab
                pressedIndex: root.pressedTab
                segments: [0, 1, 2, 3, 4].map(i => ({ x: i * tabs.width / 5, width: tabs.width / 5 }))
                role: "tabs"
                dpr: root.pixelRatio
            }
            Repeater {
                model: [qsTr("摘要"), qsTr("匹配"), qsTr("文本"), qsTr("预览"), qsTr("报告")]
                delegate: TabButton {
                    id: tab
                    required property int index
                    required property string modelData
                    width: tabs.availableWidth / 5
                    implicitWidth: 64
                    height: 36
                    leftPadding: 4
                    rightPadding: 4
                    text: modelData
                    onClicked: root.pane.tab = index
                    onHoveredChanged: root.hoveredTab = hovered ? index : root.hoveredTab === index ? -1 : root.hoveredTab
                    onPressedChanged: root.pressedTab = pressed ? index : root.pressedTab === index ? -1 : root.pressedTab
                    Accessible.name: modelData
                    contentItem: Text {
                        text: tab.text
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        readonly property real shift: tabsPart.call("labelOffsetY", [tab.index], 0) // the style's nudge of its labels
                        topPadding: shift > 0 ? 2 * shift : 0
                        bottomPadding: shift < 0 ? -2 * shift : 0
                        elide: Text.ElideRight
                        color: tabsPart.call("labelColor", [tab.index], tab.checked ? Theme.text : Theme.subtext)
                        font.pixelSize: Theme.uiBody
                        font.weight: tabsPart.call("labelWeight", [tab.index], tab.checked ? Theme.fontStrong : Font.Normal)
                    }
                    background: Item {} // the style's, under all of them (above)
                }
            }
        }
        Hook { // the style's seam
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.edge(root.pixelRatio)
            part: Theme.separator
            dpr: root.pixelRatio
        }
        Loader {
            id: page
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: root.previewOnly || root.pane.tab === 3 ? previewPage : root.pane.tab === 0 ? summaryPage
                : root.pane.tab === 1 ? hitsPage : root.pane.tab === 2 ? textPage : reportPage
        }
    }
    Component { id: summaryPage; ContentSummaryView { pane: root.pane; launcher: root.launcher } }
    Component { id: hitsPage; ContentMatchesView { pane: root.pane; dpr: root.pixelRatio } }
    Component { id: textPage; ContentMatchesView { pane: root.pane; textView: true; dpr: root.pixelRatio } }
    Component { id: previewPage; ContentPreviewView { pane: root.pane; dpr: root.pixelRatio } }
    Component { id: reportPage; ContentReportView { pane: root.pane; dpr: root.pixelRatio } }
}
