pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import WinShun

Item {
    id: table
    property real dpr: 0 // the window's, passed by the host (GitHub #111)
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio // Screen only without one
    property ContentPane pane: null
    property Launcher launcher: null
    property FilePreview preview: null
    property bool textView: false

    readonly property ContentTableModel tableModel: preview ? preview.tableModel : textView ? pane.textTable : pane.hitTable
    readonly property alias view: tableList
    readonly property int fontScale: pane ? pane.fontScale : 100
    readonly property real scaleFactor: fontScale / 100.0
    readonly property real bodyPointSize: (fontScale === 100 ? Theme.uiBody : Math.max(9, Math.round(Theme.uiBody * scaleFactor * pixelRatio) / pixelRatio)) * 0.75
    readonly property real captionPointSize: (fontScale === 100 ? Theme.uiCaption : Math.max(8, Math.round(Theme.uiCaption * scaleFactor * pixelRatio) / pixelRatio)) * 0.75
    readonly property real lineEdge: Theme.edge(pixelRatio)
    readonly property int gutterWidth: Math.max(38, Math.round(tableModel.rowGutterWidth * scaleFactor))
    readonly property int headerHeight: Math.max(28, Math.round(30 * scaleFactor))
    readonly property int rowHeight: Math.max(26, Math.round(30 * scaleFactor))
    readonly property int sectionHeight: Math.max(26, Math.round(28 * scaleFactor))
    readonly property var cols: tableModel.columns
    readonly property int scaledTotalWidth: Math.round(tableModel.totalWidth * scaleFactor)

    property int menuRow: -1
    property int menuCol: -1
    property int menuSheet: -1
    property int menuRowNumber: 0
    property bool menuHeaderOnly: false
    property int pendingScrollRow: -1
    property int pendingScrollCol: -1

    Timer {
        id: scrollTimer
        interval: 0
        onTriggered: {
            if (table.pendingScrollRow >= 0 && table.pendingScrollRow < tableList.count) {
                tableList.positionViewAtIndex(table.pendingScrollRow, ListView.Contain)
                if (table.pendingScrollCol >= 0)
                    table.ensureColumnVisible(table.pendingScrollCol)
            }
            table.pendingScrollRow = -1
            table.pendingScrollCol = -1
        }
    }

    objectName: textView ? "contentTextTable" : "contentHitTable"

    function colScaledX(colIdx) {
        if (colIdx < 0 || colIdx >= cols.length) return 0
        return Math.round(cols[colIdx].x * scaleFactor)
    }
    function colScaledWidth(colIdx) {
        if (colIdx < 0 || colIdx >= cols.length) return 0
        return Math.max(40, Math.round(cols[colIdx].width * scaleFactor))
    }
    function columnAtX(gridX) {
        if (gridX < 0) return -1
        for (let i = 0; i < cols.length; ++i) {
            const left = colScaledX(i)
            const right = left + colScaledWidth(i)
            if (gridX >= left && gridX < right)
                return i
        }
        return -1
    }
    function ensureColumnVisible(colIdx) {
        if (colIdx < 0 || colIdx >= cols.length) return
        const cellLeft = colScaledX(colIdx)
        const cellWidth = colScaledWidth(colIdx)
        const cellRight = cellLeft + cellWidth
        const viewW = Math.max(0, tableList.width - gutterWidth)
        const maxX = Math.max(0, tableList.contentWidth - tableList.width)
        if (viewW <= 0 || maxX <= 0) return
        if (cellLeft < tableList.contentX || cellRight > tableList.contentX + viewW) {
            const target = cellLeft - Math.max(0, (viewW - cellWidth) / 2)
            tableList.contentX = Math.max(0, Math.min(maxX, Math.round(target)))
        }
    }
    function syncTopSheet() {
        if (!pane || pane.sheet >= 0 || tableList.count === 0) return
        const idx = tableList.indexAt(tableList.contentX + gutterWidth + 4, tableList.contentY + 6)
        if (idx >= 0) {
            const item = tableList.itemAtIndex(idx)
            if (item && item.sheetIndex >= 0)
                tableModel.setVisibleSheet(item.sheetIndex)
        }
    }
    function openCellMenu(rowIdx, colIdx, sheetIdx, rowNum, globalPos) {
        menuRow = rowIdx
        menuCol = colIdx
        menuSheet = sheetIdx
        menuRowNumber = rowNum
        menuHeaderOnly = false
        const items = []
        const cellText = colIdx >= 0 ? tableModel.cellTextAt(rowIdx, colIdx) : ""
        if (colIdx >= 0 && cellText.length > 0)
            items.push({ text: qsTr("复制单元格"), glyph: "ph:copy", shortcut: "Ctrl+C", action: 1 })
        items.push({ text: qsTr("复制整行（TSV）"), glyph: "ph:rows", action: 2 })
        if (tableModel.headerRowNumber > 0 && tableModel.headerRowNumber !== rowNum)
            items.push({ text: qsTr("复制整行（含表头）"), glyph: "ph:table", action: 3 })
        if (colIdx >= 0 && colIdx < cols.length)
            items.push({ text: qsTr("复制 %1 列全部值").arg(cols[colIdx].letter), glyph: "ph:columns", action: 4 })
        if (pane) {
            items.push({ separator: true })
            if (tableModel.headerPinned && tableModel.headerRowNumber === rowNum)
                items.push({ text: qsTr("恢复自动识别表头"), glyph: "ph:push-pin", action: 6 })
            else if (rowNum > 0)
                items.push({ text: qsTr("将第 %1 行设为表头行").arg(rowNum), glyph: "ph:push-pin", action: 5 })
            items.push({ text: qsTr("打开文件"), action: 7 })
        }
        cellMenuLoader.active = true
        if (cellMenuLoader.item)
            cellMenuLoader.item.popup(rowIdx, "tableCell", items, globalPos, false)
    }
    function openHeaderMenu(colIdx, globalPos) {
        menuRow = -1
        menuCol = colIdx
        menuSheet = tableModel.activeSheet
        menuRowNumber = tableModel.headerRowNumber
        menuHeaderOnly = true
        const items = []
        if (colIdx >= 0 && colIdx < cols.length) {
            items.push({ text: qsTr("复制 %1 列全部值").arg(cols[colIdx].letter), glyph: "ph:columns", action: 4 })
            items.push({ text: qsTr("自适应本列宽度"), glyph: "ph:arrows-horizontal", action: 8 })
        }
        if (pane && (tableModel.headerRowNumber > 0 || tableModel.headerPinned)) {
            items.push({ separator: true })
            if (tableModel.headerPinned)
                items.push({ text: qsTr("恢复自动识别表头"), glyph: "ph:push-pin", action: 6 })
            if (tableModel.headerRowNumber > 0)
                items.push({ text: qsTr("隐藏表头行"), action: 9 })
        }
        if (items.length === 0) return
        cellMenuLoader.active = true
        if (cellMenuLoader.item)
            cellMenuLoader.item.popup(-1, "tableHeader", items, globalPos, false)
    }

    onVisibleChanged: {
        if (!visible && cellMenuLoader.item) {
            cellMenuLoader.item.dismiss()
            cellMenuLoader.active = false
        }
    }

    Connections {
        target: table.pane
        function onTableCellRequested(hitRow, textRow, hitCol, textCol) {
            const row = table.textView ? textRow : hitRow
            const col = table.textView ? textCol : hitCol
            if (row >= 0) {
                table.pendingScrollRow = row
                table.pendingScrollCol = col
                scrollTimer.restart()
            }
        }
        function onChanged() {
            if (table.pane.busy)
                tableList.contentX = 0
        }
    }

    Connections {
        target: table.tableModel
        function onModelReset() {
            cellMenuLoader.item?.dismiss()
            tableList.contentX = 0
            tableList.positionViewAtBeginning()
        }
        enabled: table.preview !== null
    }
    TapHandler {
        enabled: table.preview !== null && (cellMenuLoader.item?.visible ?? false)
        onPressedChanged: if (pressed) cellMenuLoader.item.dismiss()
    }
    Loader {
        id: cellMenuLoader
        active: false
        sourceComponent: ContextMenu {
            host: table.preview ?? table.launcher
            onTriggered: (row, action) => {
                if (table.preview) {
                    if (action === 1)
                        table.preview.copySelection()
                    else if (action === 2 || action === 3)
                        table.preview.copyTableRow(table.menuRow, action === 3)
                    else if (action === 4)
                        table.preview.copyTableColumn(table.menuCol)
                    else if (action === 8)
                        table.tableModel.autoFitColumn(table.menuCol)
                    return
                }
                if (action === 1)
                    table.pane.copyTableCell(table.menuRow, table.menuCol, table.textView)
                else if (action === 2)
                    table.pane.copyTableRow(table.menuRow, table.textView, false)
                else if (action === 3)
                    table.pane.copyTableRow(table.menuRow, table.textView, true)
                else if (action === 4)
                    table.pane.copyTableColumn(table.menuCol, table.textView)
                else if (action === 5)
                    table.pane.setTableHeaderRow(table.menuSheet, table.menuRowNumber)
                else if (action === 6)
                    table.pane.setTableHeaderRow(table.menuSheet, 0)
                else if (action === 7)
                    table.pane.activateTableRow(table.menuRow, table.textView)
                else if (action === 8)
                    table.tableModel.autoFitColumn(table.menuCol)
                else if (action === 9)
                    table.pane.setTableHeaderRow(table.menuSheet, -1)
            }
        }
    }

    Rectangle {
        id: frame
        anchors.fill: parent
        radius: Theme.controlRadius
        color: Theme.background
        border.color: Theme.controlBorder
        border.width: table.lineEdge
        clip: true

        // Sticky column header bar (follows active sheet & horizontal scroll).
        Item {
            id: headerBar
            objectName: table.textView ? "contentTextTableHeader" : "contentHitTableHeader"
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: table.lineEdge
            height: table.cols.length > 0 ? table.headerHeight : 0
            visible: table.cols.length > 0
            clip: true
            z: 5

            Rectangle {
                anchors.fill: parent
                color: Theme.background
            }
            Rectangle {
                anchors.fill: parent
                color: Theme.hover
            }

            // Scrolling column headers strip.
            Item {
                id: headerColumns
                x: table.gutterWidth - tableList.contentX
                y: 0
                width: table.scaledTotalWidth
                height: parent.height

                Repeater {
                    model: table.cols
                    delegate: Item {
                        id: colHeader
                        required property int index
                        required property var modelData
                        readonly property int colX: Math.round(modelData.x * table.scaleFactor)
                        readonly property int colW: Math.max(40, Math.round(modelData.width * table.scaleFactor))
                        x: colX
                        y: 0
                        width: colW
                        height: headerColumns.height

                        Rectangle {
                            anchors.fill: parent
                            color: colHeaderArea.containsMouse ? Theme.hover : "transparent"
                        }

                        Row {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 5
                            Text {
                                id: letterLabel
                                anchors.verticalCenter: parent.verticalCenter
                                text: colHeader.modelData.letter
                                textFormat: Text.PlainText
                                color: colHeader.modelData.hasMatch ? Theme.accent : Theme.faint
                                font.pointSize: table.captionPointSize
                                font.weight: colHeader.modelData.hasMatch ? Theme.fontStrong : Font.Medium
                                font.features: ({ "tnum": 1 })
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(0, colHeader.width - 16 - letterLabel.implicitWidth - 5)
                                visible: text.length > 0
                                text: colHeader.modelData.title
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: Theme.text
                                font.pointSize: table.captionPointSize
                                font.weight: Theme.fontStrong
                            }
                        }

                        // Accent bar marking columns that contain search matches.
                        Rectangle {
                            visible: colHeader.modelData.hasMatch
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: Theme.snapUp(2, table.pixelRatio)
                            color: Theme.accent
                        }

                        // Crisp right column separator.
                        Rectangle {
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.right: parent.right
                            width: table.lineEdge
                            color: Theme.divider
                        }

                        MouseArea {
                            id: colHeaderArea
                            anchors.fill: parent
                            anchors.rightMargin: 4
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onClicked: mouse => {
                                if (mouse.button === Qt.RightButton)
                                    table.openHeaderMenu(colHeader.index, colHeaderArea.mapToGlobal(mouse.x, mouse.y))
                                else
                                    table.ensureColumnVisible(colHeader.index)
                            }
                        }

                        // Column resize handle (drag to resize, double-click to auto-fit).
                        MouseArea {
                            id: resizeHandle
                            objectName: "tableColResize-" + colHeader.index
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.right: parent.right
                            anchors.rightMargin: -4
                            width: 8
                            z: 2
                            cursorShape: Qt.SplitHCursor
                            hoverEnabled: true
                            property real startGlobalX: 0
                            property int startUnscaledWidth: 100
                            onPressed: mouse => {
                                startGlobalX = mapToGlobal(mouse.x, mouse.y).x
                                startUnscaledWidth = colHeader.modelData.width
                            }
                            onPositionChanged: mouse => {
                                if (!pressed) return
                                const dx = mapToGlobal(mouse.x, mouse.y).x - startGlobalX
                                const nextWidth = Math.round(startUnscaledWidth + dx / table.scaleFactor)
                                table.tableModel.resizeColumn(colHeader.index, nextWidth)
                            }
                            onDoubleClicked: table.tableModel.autoFitColumn(colHeader.index)
                        }
                    }
                }
            }

            // Pinned top-left corner cell (# / header row badge).
            Rectangle {
                id: cornerCell
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: table.gutterWidth
                color: Theme.background
                z: 4
                Rectangle {
                    anchors.fill: parent
                    color: Theme.hover
                }
                Text {
                    anchors.centerIn: parent
                    text: table.tableModel.headerRowNumber > 0 ? ("#" + table.tableModel.headerRowNumber) : "#"
                    textFormat: Text.PlainText
                    color: table.tableModel.headerPinned ? Theme.accent : Theme.subtext
                    font.pointSize: table.captionPointSize
                    font.features: ({ "tnum": 1 })
                }
                Rectangle {
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    width: table.lineEdge
                    color: Theme.divider
                }
                MouseArea {
                    id: cornerArea
                    enabled: table.pane !== null
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.RightButton
                    onClicked: mouse => table.openHeaderMenu(-1, cornerArea.mapToGlobal(mouse.x, mouse.y))
                }
                HoverTip {
                    dpr: table.pixelRatio
                    target: cornerArea.containsMouse ? cornerCell : null
                    text: table.tableModel.headerRowNumber > 0
                        ? (table.tableModel.headerPinned
                            ? qsTr("已手动固定第 %1 行为表头（右键菜单可恢复自动识别）").arg(table.tableModel.headerRowNumber)
                            : qsTr("已自动识别第 %1 行为表头（在任意数据行右键可重新指定）").arg(table.tableModel.headerRowNumber))
                        : qsTr("行号列（在任意数据行右键可将其设为表头行）")
                }
            }

            // Bottom edge of sticky header.
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: table.lineEdge
                color: Theme.divider
                z: 5
            }
        }

        // Virtualized table body.
        ListView {
            id: tableList
            objectName: table.textView ? "contentTextTableList" : "contentHitTableList"
            anchors.top: headerBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: table.lineEdge
            anchors.rightMargin: table.lineEdge
            anchors.bottomMargin: table.lineEdge
            model: table.tableModel
            clip: true
            reuseItems: true
            contentWidth: Math.max(width, table.gutterWidth + table.scaledTotalWidth)
            bottomMargin: horizontalScroll.visible ? 10 : 0
            flickableDirection: Flickable.AutoFlickIfNeeded
            boundsBehavior: Flickable.StopAtBounds
            activeFocusOnTab: table.pane !== null
            Accessible.role: Accessible.Table
            Accessible.name: table.textView ? qsTr("表格全文预览") : qsTr("表格匹配结果")

            onContentYChanged: table.syncTopSheet()

            Keys.enabled: table.pane !== null
            Keys.onPressed: event => {
                const mods = event.modifiers & ~Qt.KeypadModifier
                if (event.key === Qt.Key_C && mods === Qt.ControlModifier) {
                    const sr = table.tableModel.selectedRow
                    const sc = table.tableModel.selectedCol
                    if (sr >= 0 && sc >= 0 && table.tableModel.cellTextAt(sr, sc).length > 0)
                        table.pane.copyTableCell(sr, sc, table.textView)
                    else if (sr >= 0)
                        table.pane.copyTableRow(sr, table.textView, table.pane.copyWithHeader)
                    else
                        table.pane.copyText(!table.textView)
                    event.accepted = true
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (table.tableModel.selectedRow >= 0)
                        table.pane.activateTableRow(table.tableModel.selectedRow, table.textView)
                    else
                        table.pane.openCurrent()
                    event.accepted = true
                } else if (event.key === Qt.Key_Down && mods === Qt.NoModifier) {
                    if (table.tableModel.selectedRow >= 0 && table.tableModel.selectedRow + 1 < tableList.count) {
                        const next = table.tableModel.selectedRow + 1
                        table.pane.selectTableCell(next, Math.max(0, table.tableModel.selectedCol), table.textView)
                        tableList.positionViewAtIndex(next, ListView.Contain)
                    } else {
                        table.pane.nextMatch(1)
                    }
                    event.accepted = true
                } else if (event.key === Qt.Key_Up && mods === Qt.NoModifier) {
                    if (table.tableModel.selectedRow > 0) {
                        const prev = table.tableModel.selectedRow - 1
                        table.pane.selectTableCell(prev, Math.max(0, table.tableModel.selectedCol), table.textView)
                        tableList.positionViewAtIndex(prev, ListView.Contain)
                    } else {
                        table.pane.nextMatch(-1)
                    }
                    event.accepted = true
                } else if (event.key === Qt.Key_Right && mods === Qt.NoModifier && table.cols.length > 0) {
                    const row = table.tableModel.selectedRow >= 0 ? table.tableModel.selectedRow : 0
                    const col = Math.min(table.cols.length - 1, table.tableModel.selectedCol + 1)
                    table.pane.selectTableCell(row, col, table.textView)
                    table.ensureColumnVisible(col)
                    event.accepted = true
                } else if (event.key === Qt.Key_Left && mods === Qt.NoModifier && table.cols.length > 0) {
                    const row = table.tableModel.selectedRow >= 0 ? table.tableModel.selectedRow : 0
                    const col = Math.max(0, table.tableModel.selectedCol - 1)
                    table.pane.selectTableCell(row, col, table.textView)
                    table.ensureColumnVisible(col)
                    event.accepted = true
                }
            }

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                z: 10
            }
            ScrollBar.horizontal: ScrollBar {
                id: horizontalScroll
                objectName: "contentTableHScroll"
                visible: tableList.contentWidth > tableList.width
                height: 8
                z: 10
                contentItem: Rectangle { implicitHeight: 6; radius: Theme.pillRadius(height); color: Theme.faint }
            }

            ListWheelScroll {
                view: tableList
                acceptedModifiers: Qt.NoModifier
                lineHeight: table.rowHeight
                logicalPixelSteps: true
                animate: SystemTheme.animations
            }
            WheelHandler {
                enabled: table.pane !== null
                acceptedModifiers: Qt.ControlModifier
                onWheel: event => {
                    if (event.angleDelta.y !== 0)
                        table.pane.adjustFontScale(event.angleDelta.y > 0 ? 1 : -1)
                }
            }
            WheelHandler {
                acceptedModifiers: Qt.ShiftModifier
                onWheel: event => {
                    const delta = event.angleDelta.y !== 0 ? event.angleDelta.y : event.angleDelta.x
                    const maxX = Math.max(0, tableList.contentWidth - tableList.width)
                    tableList.contentX = Math.max(0, Math.min(maxX, tableList.contentX - delta))
                }
            }

            delegate: Item {
                id: rowItem
                required property int index
                required property bool isSection
                required property string sectionTitle
                required property int sheetIndex
                required property int rowNumber
                required property int sourceLine
                required property bool hit
                required property bool current
                required property bool isHeader
                required property string location
                required property var cells

                readonly property bool isSelectedRow: !isSection && table.tableModel.selectedRow === index
                readonly property int selectedCol: isSelectedRow ? table.tableModel.selectedCol : -1

                width: tableList.contentWidth
                height: isSection ? table.sectionHeight : table.rowHeight

                // Multi-sheet section banner (pinned horizontally to viewport).
                Rectangle {
                    visible: rowItem.isSection
                    x: tableList.contentX
                    y: 0
                    width: tableList.width
                    height: parent.height
                    color: Theme.background
                    z: 4
                    Rectangle {
                        anchors.fill: parent
                        color: Theme.hover
                    }
                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        text: rowItem.sectionTitle
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.text
                        font.pointSize: table.captionPointSize
                        font.weight: Theme.fontStrong
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: table.lineEdge
                        color: Theme.divider
                    }
                }

                // Data row background.
                Rectangle {
                    visible: !rowItem.isSection
                    anchors.fill: parent
                    color: rowItem.current ? Theme.selection
                        : rowItem.hit ? Theme.hover
                        : rowItem.isHeader && table.textView ? Theme.hover
                        : "transparent"
                }

                // Data cells strip (offset after row-number gutter).
                Item {
                    visible: !rowItem.isSection
                    x: table.gutterWidth
                    y: 0
                    width: table.scaledTotalWidth
                    height: parent.height

                    Repeater {
                        model: rowItem.isSection ? [] : rowItem.cells
                        delegate: Item {
                            id: cellItem
                            required property int index
                            required property var modelData
                            readonly property int cx: table.colScaledX(index)
                            readonly property int cw: table.colScaledWidth(index)
                            x: cx
                            y: 0
                            width: cw
                            height: rowItem.height

                            // Subtle accent wash on matched cells to pop out inside wide rows.
                            Rectangle {
                                visible: cellItem.modelData.hit
                                anchors.fill: parent
                                anchors.rightMargin: table.lineEdge
                                anchors.bottomMargin: table.lineEdge
                                color: Theme.accentTint
                            }

                            Text {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                verticalAlignment: Text.AlignVCenter
                                text: cellItem.modelData.html
                                textFormat: Text.StyledText
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                color: rowItem.hit || table.textView ? Theme.text : Theme.subtext
                                font.pointSize: table.bodyPointSize
                                font.weight: rowItem.isHeader && table.textView ? Theme.fontStrong : Font.Normal
                            }

                            // Vertical column separator.
                            Rectangle {
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.right: parent.right
                                width: table.lineEdge
                                color: Theme.divider
                            }
                        }
                    }

                    // Active selected cell outline.
                    Rectangle {
                        visible: rowItem.selectedCol >= 0 && rowItem.selectedCol < table.cols.length
                        x: table.colScaledX(rowItem.selectedCol)
                        y: 0
                        width: table.colScaledWidth(rowItem.selectedCol)
                        height: rowItem.height
                        color: "transparent"
                        border.color: Theme.accent
                        border.width: Theme.snapUp(1.5, table.pixelRatio)
                        z: 2
                    }
                }

                // Horizontal row divider.
                Rectangle {
                    visible: !rowItem.isSection
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: table.lineEdge
                    color: Theme.divider
                }

                // Pinned left row-number gutter (opaque base so scrolling cells slide cleanly behind it).
                Item {
                    visible: !rowItem.isSection
                    x: tableList.contentX
                    y: 0
                    width: table.gutterWidth
                    height: parent.height
                    z: 3

                    Rectangle {
                        anchors.fill: parent
                        color: Theme.background
                    }
                    Rectangle {
                        anchors.fill: parent
                        color: rowItem.current ? Theme.selection
                            : rowItem.hit ? Theme.hover
                            : rowItem.isHeader && table.textView ? Theme.hover
                            : "transparent"
                    }
                    Rectangle {
                        visible: rowItem.current
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: Theme.snapUp(3, table.pixelRatio)
                        color: Theme.accent
                    }
                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 4
                        anchors.rightMargin: 8
                        verticalAlignment: Text.AlignVCenter
                        horizontalAlignment: Text.AlignRight
                        text: rowItem.rowNumber
                        textFormat: Text.PlainText
                        color: rowItem.current ? Theme.accent : Theme.subtext
                        font.pointSize: table.captionPointSize
                        font.weight: rowItem.current ? Theme.fontStrong : Font.Normal
                        font.features: ({ "tnum": 1 })
                    }
                    Rectangle {
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        width: table.lineEdge
                        color: Theme.divider
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: table.lineEdge
                        color: Theme.divider
                    }
                }

                // Single lightweight mouse handler per row (maps click X to column in O(cols)).
                MouseArea {
                    id: rowMouse
                    visible: !rowItem.isSection
                    anchors.fill: parent
                    z: 5
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onClicked: mouse => {
                        const inGutter = (mouse.x - tableList.contentX) < table.gutterWidth
                        const colIdx = inGutter ? -1 : table.columnAtX(mouse.x - table.gutterWidth)
                        if (table.preview) {
                            // The launcher or Explorer still owns Ctrl+C and the arrow keys.
                            table.tableModel.setSelection(rowItem.index, colIdx)
                        } else {
                            tableList.forceActiveFocus()
                            table.pane.selectTableCell(rowItem.index, colIdx, table.textView)
                        }
                        if (mouse.button === Qt.RightButton)
                            table.openCellMenu(rowItem.index, colIdx, rowItem.sheetIndex, rowItem.rowNumber,
                                rowMouse.mapToGlobal(mouse.x, mouse.y))
                    }
                    onDoubleClicked: mouse => {
                        if (table.pane && mouse.button === Qt.LeftButton)
                            table.pane.activateTableRow(rowItem.index, table.textView)
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                width: parent.width - 32
                visible: tableList.count === 0 && !table.pane?.busy
                text: table.preview ? qsTr("这张工作表没有可复制的单元格")
                    : table.pane.title.length > 0 ? qsTr("没有可显示的内容，请检查筛选条件或读取提示") : qsTr("选择左侧文件查看详情")
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                color: Theme.subtext
                font.pixelSize: Theme.uiBody
            }
        }
    }
}
