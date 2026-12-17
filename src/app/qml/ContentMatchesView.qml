pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import WinShun

Item {
    id: root
    property real dpr: 0 // the window's, passed by the host (GitHub #111)
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio // Screen only without one
    required property ContentPane pane
    required property Launcher launcher
    property bool textView: false
    readonly property bool tableActive: pane.hasTable && pane.tableMode
    readonly property bool compactV: height > 0 && height < 380
    readonly property ContentTableModel activeTableModel: textView ? pane.textTable : pane.hitTable
    readonly property bool matchCase: pane.matchCase
    readonly property bool wholeWord: pane.wholeWord
    readonly property bool regex: pane.regex
    function focusFilter() { filter.takeFocus() }
    function applyFilter() { pane.setFilter(filter.text, matchCase, wholeWord, regex) }
    ColumnLayout {
        anchors.fill: parent
        spacing: root.compactV ? 4 : 6
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: root.compactV ? 6 : 10
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            spacing: 4
            InputBox {
                dpr: root.pixelRatio
                id: filter
                objectName: "contentHitsFilter"
                Layout.fillWidth: true
                Layout.preferredHeight: 32
                placeholder: qsTr("在匹配中筛选")
                Accessible.name: placeholder
                maximumLength: 2048
                text: root.pane.filterText
                onTextChanged: root.applyFilter()
                onAccepted: root.pane.nextMatch(1)
            }
            FlatButton {
                dpr: root.pixelRatio
                text: "Aa"; Layout.preferredWidth: 32; Layout.preferredHeight: 32
                highlighted: root.matchCase; flat: true
                onClicked: root.pane.setFilter(filter.text, !root.matchCase, root.wholeWord, root.regex)
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("区分大小写")
                Accessible.checked: root.matchCase
            }
            FlatButton {
                dpr: root.pixelRatio
                text: qsTr("词"); Layout.preferredWidth: 32; Layout.preferredHeight: 32
                highlighted: root.wholeWord; flat: true
                onClicked: root.pane.setFilter(filter.text, root.matchCase, !root.wholeWord, root.regex)
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("全词匹配")
                Accessible.checked: root.wholeWord
            }
            FlatButton {
                dpr: root.pixelRatio
                text: ".*"; Layout.preferredWidth: 32; Layout.preferredHeight: 32
                highlighted: root.regex; flat: true
                onClicked: root.pane.setFilter(filter.text, root.matchCase, root.wholeWord, !root.regex)
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("正则表达式")
                Accessible.checked: root.regex
            }
        }
        Flow {
            id: termsFlow
            Layout.fillWidth: true
            Layout.leftMargin: 10; Layout.rightMargin: 10
            spacing: 4
            Repeater {
                model: root.pane.terms
                delegate: ContentChip {
                    required property int index
                    required property var modelData
                    text: modelData.text + " · " + modelData.count
                    maximumWidth: termsFlow.width
                    checked: modelData.enabled
                    onClicked: root.pane.toggleTerm(index)
                    Accessible.role: Accessible.CheckBox
                    Accessible.name: text
                    Accessible.checked: modelData.enabled
                }
            }
        }
        ListView {
            id: sheetRow
            objectName: "contentSheetRow"
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            Layout.leftMargin: 10; Layout.rightMargin: 10
            visible: root.pane.sheets.length > 0
            orientation: ListView.Horizontal
            clip: true
            reuseItems: true
            spacing: 4
            RowWheel { view: sheetRow }
            header: Item {
                width: allSheetsChip.implicitWidth + 4
                height: 28
                ContentChip {
                    id: allSheetsChip
                    isAll: true
                    text: qsTr("全部工作表")
                    checked: root.pane.sheet === -1
                    onClicked: root.pane.sheet = -1
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: text
                    Accessible.checked: root.pane.sheet === -1
                }
            }
            model: root.pane.sheets
            delegate: ContentChip {
                required property int index
                required property var modelData
                text: modelData.text + " · " + modelData.count
                checked: root.pane.sheet === index
                onClicked: root.pane.sheet = index
                Accessible.role: Accessible.RadioButton
                Accessible.name: text
                Accessible.checked: root.pane.sheet === index
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10; Layout.rightMargin: 10
            spacing: 4
            Text {
                Layout.fillWidth: true
                text: root.pane.matchStatus
                color: Theme.subtext; font.pixelSize: Theme.uiCaption
                wrapMode: Text.Wrap
            }
            FlatButton {
                dpr: root.pixelRatio
                visible: !root.textView
                height: 28; flat: true
                fontSize: Theme.uiCaption
                text: qsTr("上下文 %1").arg(root.pane.context)
                onClicked: root.pane.context = (root.pane.context + 1) % 4
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("调整上下文行数，当前 %1 行").arg(root.pane.context)
            }
            FlatButton {
                dpr: root.pixelRatio
                text: "↑"; height: 28; width: 28; flat: true
                onClicked: root.pane.nextMatch(-1)
                Accessible.role: Accessible.Button; Accessible.name: qsTr("上一处匹配，Shift+F3")
            }
            FlatButton {
                dpr: root.pixelRatio
                text: "↓"; height: 28; width: 28; flat: true
                onClicked: root.pane.nextMatch(1)
                Accessible.role: Accessible.Button; Accessible.name: qsTr("下一处匹配，F3")
            }
        }
        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 10; Layout.rightMargin: 10
            visible: text.length > 0
            text: root.pane.message
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.subtext; font.pixelSize: Theme.uiCaption
        }
        Loader {
            id: tableViewLoader
            objectName: root.textView ? "contentTextTableLoader" : "contentHitTableLoader"
            active: root.tableActive
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            sourceComponent: ContentTableView {
                dpr: root.pixelRatio
                pane: root.pane
                launcher: root.launcher
                textView: root.textView
            }
        }
        ContentLinesView {
            visible: !root.tableActive
            dpr: root.pixelRatio
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            pane: root.pane
            textView: root.textView
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Layout.topMargin: root.compactV ? 4 : 8
            Layout.bottomMargin: root.compactV ? 6 : 10
            spacing: 4
            FlatButton {
                id: copyMainBtn
                objectName: "contentCopyMain"
                dpr: root.pixelRatio
                text: root.textView ? (root.tableActive ? qsTr("复制表格") : qsTr("复制文本")) : qsTr("复制匹配")
                Layout.preferredHeight: 30
                enabled: !root.pane.busy && root.pane.title.length > 0
                onClicked: { bottomTip.dismiss(); root.pane.copyText(!root.textView) }
                Accessible.role: Accessible.Button; Accessible.name: text
            }
            FlatButton {
                id: copyHeaderBtn
                objectName: "contentCopyWithHeader"
                visible: root.tableActive && root.activeTableModel.headerRowNumber > 0
                dpr: root.pixelRatio
                Layout.preferredHeight: 26
                flat: true
                highlighted: root.pane.copyWithHeader
                fontSize: Theme.uiCaption
                text: qsTr("含表头")
                onClicked: { bottomTip.dismiss(); root.pane.copyWithHeader = !root.pane.copyWithHeader }
                Accessible.role: Accessible.CheckBox
                Accessible.name: qsTr("复制表格或匹配时自动附带表头行")
                Accessible.checked: root.pane.copyWithHeader
            }
            Text {
                id: copyFeedbackText
                objectName: "contentCopyFeedback"
                visible: root.pane.copyFeedback.length > 0
                Layout.fillWidth: true
                text: root.pane.copyFeedback
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.accent
                font.pixelSize: Theme.uiCaption
            }
            Item { Layout.fillWidth: true; visible: !copyFeedbackText.visible }
            FlatButton {
                id: tableModeBtn
                objectName: "contentTableModeToggle"
                visible: root.pane.hasTable
                dpr: root.pixelRatio
                Layout.preferredHeight: 26
                flat: true
                highlighted: root.tableActive
                glyph: root.tableActive ? "ph:table" : "ph:list-bullets"
                glyphSize: 13
                contentSpacing: 4
                fontSize: Theme.uiCaption
                text: root.width >= 380 ? (root.tableActive ? qsTr("表格") : qsTr("纯文本")) : ""
                onClicked: { bottomTip.dismiss(); root.pane.toggleTableMode() }
                Accessible.role: Accessible.CheckBox
                Accessible.name: root.tableActive ? qsTr("当前为表格视图，点击切换为纯文本视图") : qsTr("当前为纯文本视图，点击切换为表格视图")
                Accessible.checked: root.tableActive
            }
            FlatButton {
                id: wrapBtn
                objectName: "contentWrapToggle"
                visible: !root.tableActive
                dpr: root.pixelRatio
                Layout.preferredHeight: 26
                flat: true
                highlighted: !root.pane.wordWrap
                glyph: root.pane.wordWrap ? "ph:text-align-left" : "ph:arrows-horizontal"
                glyphSize: 13
                contentSpacing: 4
                fontSize: Theme.uiCaption
                text: root.width >= 380 ? (root.pane.wordWrap ? qsTr("换行") : qsTr("整行")) : ""
                onClicked: { bottomTip.dismiss(); root.pane.wordWrap = !root.pane.wordWrap }
                Accessible.role: Accessible.CheckBox
                Accessible.name: root.pane.wordWrap ? qsTr("当前自动换行，点击切换为整行显示") : qsTr("当前整行显示，点击切换为自动换行")
                Accessible.checked: !root.pane.wordWrap
            }
            RowLayout {
                objectName: "contentZoomControls"
                spacing: 2
                FlatButton {
                    id: zoomOutBtn
                    objectName: "contentZoomOut"
                    dpr: root.pixelRatio
                    Layout.preferredWidth: 24
                    Layout.preferredHeight: 26
                    flat: true
                    glyph: "ph:minus"
                    glyphSize: 12
                    enabled: root.pane.fontScale > 70
                    onClicked: { bottomTip.dismiss(); root.pane.adjustFontScale(-1) }
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("缩小预览字号")
                }
                FlatButton {
                    id: zoomResetBtn
                    objectName: "contentZoomReset"
                    dpr: root.pixelRatio
                    Layout.preferredHeight: 26
                    flat: true
                    fontSize: Theme.uiCaption
                    text: root.pane.fontScale + "%"
                    onClicked: { bottomTip.dismiss(); root.pane.adjustFontScale(0) }
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("预览缩放 %1%，点击重置为 100%").arg(root.pane.fontScale)
                }
                FlatButton {
                    id: zoomInBtn
                    objectName: "contentZoomIn"
                    dpr: root.pixelRatio
                    Layout.preferredWidth: 24
                    Layout.preferredHeight: 26
                    flat: true
                    glyph: "ph:plus"
                    glyphSize: 12
                    enabled: root.pane.fontScale < 160
                    onClicked: { bottomTip.dismiss(); root.pane.adjustFontScale(1) }
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("放大预览字号")
                }
            }
            HoverTip {
                id: bottomTip
                dpr: root.pixelRatio
                target: copyHeaderBtn.hovered ? copyHeaderBtn
                    : tableModeBtn.hovered ? tableModeBtn
                    : wrapBtn.hovered ? wrapBtn
                    : zoomOutBtn.hovered ? zoomOutBtn
                    : zoomResetBtn.hovered ? zoomResetBtn
                    : zoomInBtn.hovered ? zoomInBtn : null
                text: copyHeaderBtn.hovered
                    ? qsTr("复制匹配或整表时自动附带表头行（制表符分列，粘贴到 Excel 自动对齐）")
                    : tableModeBtn.hovered
                        ? (root.tableActive ? qsTr("切换为纯文本行视图") : qsTr("切换为原生态表格视图（固定表头、列对齐、无损复制）"))
                    : wrapBtn.hovered
                        ? (root.pane.wordWrap
                            ? qsTr("切换为整行不折行（表格上下行对应，支持横向滚动）")
                            : qsTr("切换为自动换行（按面板宽度折行显示）"))
                    : zoomOutBtn.hovered ? qsTr("缩小预览字号（Ctrl+滚轮）")
                    : zoomInBtn.hovered ? qsTr("放大预览字号（Ctrl+滚轮）")
                    : qsTr("重置预览字号为 100%（Ctrl+滚轮缩放）")
            }
            FlatButton {
                dpr: root.pixelRatio
                text: qsTr("刷新"); flat: true
                Layout.preferredHeight: 30
                onClicked: root.pane.refresh()
                Accessible.role: Accessible.Button; Accessible.name: text
            }
        }
    }
}
