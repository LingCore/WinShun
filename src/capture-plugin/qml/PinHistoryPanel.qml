pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import WinShun

// 历史贴图 overview (GitHub #868, CapturePinHistory): visual list of every
// recallable pin/capture in exact hotkey recall order so the user can inspect,
// restore a specific item, copy/edit it, remove unwanted entries individually
// or clear the stack, and jump straight to screenshot history (jt) or folders.
Window {
    id: window

    required property CapturePinHistory history
    required property WindowFrame frame

    // One Screen attached object for the whole window (GitHub #111; docs/pitfalls.md).
    readonly property real dpr: Screen.devicePixelRatio
    readonly property int padding: 16
    readonly property int cardGap: 10
    readonly property bool hasItems: history.count > 0
    readonly property bool hasAnyItems: history.totalCount > 0
    readonly property bool searching: history.searchText.trim().length > 0
    property bool confirmingClear: false
    property string notice: ""
    property bool noticeFailed: false

    width: 780
    height: 580
    readonly property real headerLeftWidth: summaryText.implicitWidth
        + (orderBadge.visible ? orderBadge.implicitWidth + 8 : 0)
        + (scopeBadge.visible ? scopeBadge.implicitWidth + 8 : 0)
    minimumWidth: Math.ceil(Math.max(540,
        headerLeftWidth + (clearButton.visible ? clearButton.implicitWidth + 12 : 0) + 2 * padding + 12,
        filterTabs.implicitWidth + 12 + 180 + 2 * padding,
        footerLinks.implicitWidth + 2 * padding + 24))
    minimumHeight: 440
    color: Theme.backdrop && SystemTheme.materials && window.active ? "transparent" : Theme.page
    title: qsTr("截图与贴图历史") // shown as "截图与贴图历史 - Win顺"
    flags: Qt.Window | Qt.FramelessWindowHint // the title bar is ours (see WindowFrame)

    Timer {
        id: confirmResetTimer
        interval: 3000
        onTriggered: window.confirmingClear = false
    }

    Timer {
        id: noticeTimer
        onTriggered: window.notice = ""
    }

    Connections {
        target: window.history
        function onNoticed(text: string, failed: bool) {
            window.notice = text
            window.noticeFailed = failed
            noticeTimer.interval = failed ? 4500 : 2200
            noticeTimer.restart()
        }
        function onCountChanged() {
            window.confirmingClear = false
            if (window.history.count === 0)
                grid.currentIndex = -1
            else if (grid.currentIndex < 0)
                grid.currentIndex = 0
            else if (grid.currentIndex >= window.history.count)
                grid.currentIndex = window.history.count - 1
        }
    }

    Item {
        id: keys
        anchors.fill: parent
        focus: true
        Keys.onPressed: (event) => {
            if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_F) {
                searchBox.takeFocus()
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_Escape) {
                if (window.confirmingClear) {
                    window.confirmingClear = false
                } else if (window.history.searchText.length > 0) {
                    window.history.searchText = ""
                    keys.forceActiveFocus()
                } else {
                    window.history.close()
                }
                event.accepted = true
                return
            }
            if (searchBox.inputFocused) {
                if (event.key === Qt.Key_Down && window.hasItems) {
                    keys.forceActiveFocus()
                    event.accepted = true
                }
                return
            }
            if (!window.hasItems)
                return
            const cols = Math.max(1, grid.columns)
            const cur = grid.currentIndex < 0 ? 0 : grid.currentIndex
            if (event.key === Qt.Key_Left) {
                grid.currentIndex = Math.max(0, cur - 1)
                event.accepted = true
            } else if (event.key === Qt.Key_Right) {
                grid.currentIndex = Math.min(window.history.count - 1, cur + 1)
                event.accepted = true
            } else if (event.key === Qt.Key_Up) {
                grid.currentIndex = Math.max(0, cur - cols)
                event.accepted = true
            } else if (event.key === Qt.Key_Down) {
                grid.currentIndex = Math.min(window.history.count - 1, cur + cols)
                event.accepted = true
            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                window.history.restore(cur)
                event.accepted = true
            } else if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                window.history.remove(cur)
                event.accepted = true
            } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_C) {
                window.history.copy(cur)
                event.accepted = true
            } else if (!(event.modifiers & (Qt.ControlModifier | Qt.AltModifier)) && event.key === Qt.Key_E) {
                window.history.edit(cur)
                event.accepted = true
            }
        }
    }

    TitleBar {
        id: titleBar
        z: 2
        width: parent.width
        frame: window.frame
        title: window.title + " - " + Qt.application.displayName
    }

    // ---- header summary & clear action ---------------------------------------------------------

    Item {
        id: headerBar
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: window.padding
        anchors.rightMargin: window.padding
        height: 40
        Accessible.role: Accessible.Pane

        RowLayout {
            anchors.left: parent.left
            anchors.right: headerActions.left
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8

            Text {
                id: summaryText
                objectName: "pinHistorySummary"
                Layout.fillWidth: false
                text: !window.history.historyEnabled && !window.hasAnyItems
                    ? qsTr("贴图历史已关闭")
                    : window.hasAnyItems
                        ? window.history.usageText
                        : qsTr("暂无记录")
                color: Theme.text
                font.pixelSize: Theme.fontBody
                font.weight: Theme.fontStrong
            }

            Rectangle {
                id: orderBadge
                objectName: "pinHistoryOrderBadge"
                visible: window.history.historyEnabled && window.history.orderLabel.length > 0
                implicitWidth: orderText.implicitWidth + 14
                implicitHeight: 22
                radius: Theme.smallRadius
                color: Theme.badge

                Text {
                    id: orderText
                    anchors.centerIn: parent
                    text: window.history.orderLabel
                    color: Theme.subtext
                    font.pixelSize: Theme.uiCaption
                }
            }

            Rectangle {
                id: scopeBadge
                objectName: "pinHistoryScopeBadge"
                visible: window.history.historyEnabled
                implicitWidth: scopeText.implicitWidth + 14
                implicitHeight: 22
                radius: Theme.smallRadius
                color: scopeArea.pressed ? Theme.pressed
                     : scopeArea.containsMouse ? Theme.hover
                     : Theme.badge
                border.width: Theme.edge(window.dpr)
                border.color: scopeArea.containsMouse ? Theme.controlBorder : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: scopeText.text
                Accessible.description: window.history.pinsOnly
                    ? qsTr("当前只收集贴到屏幕上过的图；点击可前往截图设置调整")
                    : qsTr("当前同时包含未贴过的截图；点击前往“截图设置 › 贴图 › 贴图快捷键内容”可改为仅历史贴图")
                Accessible.onPressAction: window.history.openSettings()

                Text {
                    id: scopeText
                    anchors.centerIn: parent
                    text: window.history.pinsOnly ? qsTr("仅历史贴图") : qsTr("含未贴截图")
                    color: scopeArea.containsMouse ? Theme.text : Theme.subtext
                    font.pixelSize: Theme.uiCaption
                }

                MouseArea {
                    id: scopeArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        panelTip.dismiss()
                        window.history.openSettings()
                    }
                }
            }

            Item { Layout.fillWidth: true }
        }

        Row {
            id: headerActions
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8

            FlatButton {
                id: clearButton
                objectName: "pinHistoryClear"
                dpr: window.dpr
                visible: window.hasAnyItems
                danger: window.confirmingClear
                glyph: "ph:trash"
                text: window.confirmingClear ? qsTr("确认清空？") : qsTr("清空历史")
                onClicked: {
                    if (window.confirmingClear) {
                        window.confirmingClear = false
                        confirmResetTimer.stop()
                        window.history.clearAll()
                    } else {
                        window.confirmingClear = true
                        confirmResetTimer.restart()
                    }
                }
            }
        }
    }

    // ---- filter tabs (全部 / 仅截图 / 仅贴图) & live OCR/text search ----------------------------

    Item {
        id: filterBar
        anchors.top: headerBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: window.padding
        anchors.rightMargin: window.padding
        height: 40
        Accessible.role: Accessible.Pane

        RowLayout {
            anchors.fill: parent
            spacing: 12

            ScopeTabs {
                id: filterTabs
                objectName: "pinHistoryFilterTabs"
                dpr: window.dpr
                readonly property var modes: ["all", "screenshots", "pins"]
                labels: [qsTr("全部"), qsTr("仅截图"), qsTr("仅贴图")]
                current: Math.max(0, modes.indexOf(window.history.filterMode))
                onActivated: (index) => {
                    window.confirmingClear = false
                    window.history.filterMode = modes[index]
                }
            }

            InputBox {
                id: searchBox
                objectName: "pinHistorySearch"
                dpr: window.dpr
                Layout.fillWidth: true
                Layout.minimumWidth: 160
                clearable: true
                placeholder: qsTr("搜索图中文字或贴图文字…")
                text: window.history.searchText
                onTextChanged: {
                    if (window.history.searchText !== text)
                        window.history.searchText = text
                }
                onAccepted: {
                    if (window.hasItems)
                        window.history.restore(grid.currentIndex >= 0 ? grid.currentIndex : 0)
                }
                onCleared: {
                    window.history.searchText = ""
                    keys.forceActiveFocus()
                }
            }
        }
    }

    Rectangle {
        id: headerDivider
        anchors.top: filterBar.bottom
        anchors.topMargin: 4
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.edge(window.dpr)
        color: Theme.divider
    }

    // ---- card grid & empty state ---------------------------------------------------------------

    Item {
        id: bodyArea
        anchors.top: headerDivider.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: footerDivider.top
        anchors.topMargin: 10
        anchors.bottomMargin: 10
        anchors.leftMargin: window.padding
        anchors.rightMargin: window.padding
        Accessible.role: Accessible.Pane

        GridView {
            id: grid
            objectName: "pinHistoryGrid"
            anchors.fill: parent
            anchors.rightMargin: scrollBar.visible ? 6 : -window.cardGap
            visible: window.hasItems
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            acceptedButtons: Qt.NoButton // Leave clicks to cards. ListWheelScroll needs an interactive view.
            currentIndex: window.hasItems ? 0 : -1
            Accessible.role: Accessible.List

            readonly property int columns: Math.max(2, Math.floor(width / 224))
            cellWidth: Math.floor(width / columns)
            cellHeight: 192
            model: window.history

            delegate: Item {
                id: cell
                required property int index
                required property string entryKey
                required property var thumbnail
                required property bool hasThumbnail
                required property string pixels
                required property string timeText
                required property string copiedText
                required property string ocrText
                required property bool onScreen
                required property bool annotated
                required property bool diskOnly
                required property bool clipOnly
                required property bool pinned
                required property bool isScreenshot
                required property int restoreRank

                readonly property bool selected: grid.currentIndex === index
                readonly property bool hovered: cardHover.hovered
                readonly property bool isTextPin: copiedText.length > 0

                width: grid.cellWidth
                height: grid.cellHeight
                Accessible.role: Accessible.ListItem
                Accessible.name: isTextPin
                    ? qsTr("文字贴图：%1，%2").arg(copiedText).arg(timeText)
                    : pinned
                        ? qsTr("贴图 %1，%2").arg(pixels).arg(timeText)
                        : qsTr("截图 %1，%2").arg(pixels).arg(timeText)

                Rectangle {
                    id: card
                    x: 0
                    y: 0
                    width: Theme.snap(cell.width - window.cardGap, window.dpr)
                    height: Theme.snap(cell.height - window.cardGap, window.dpr)
                    radius: Theme.cardRadius
                    color: cell.selected ? Theme.accentTint : cell.hovered ? Theme.hover : Theme.card
                    border.width: Theme.edge(window.dpr)
                    border.color: cell.selected ? Theme.accentLine : Theme.cardBorder
                    Accessible.role: Accessible.Grouping

                    HoverHandler { id: cardHover }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            window.confirmingClear = false
                            grid.currentIndex = cell.index
                            window.history.restore(cell.index)
                        }
                    }

                    // Preview surface
                    Rectangle {
                        id: previewBox
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 8
                        height: 112
                        radius: Theme.controlRadius
                        color: Theme.control
                        border.width: Theme.edge(window.dpr)
                        border.color: Theme.controlBorder
                        clip: true

                        PictureView {
                            anchors.fill: parent
                            anchors.margins: 4
                            visible: cell.hasThumbnail
                            image: cell.thumbnail
                            edge: Theme.controlBorder
                            checker: Theme.checker
                            checkerAlt: Theme.checkerAlt
                        }

                        // Subtle placeholder while a disk screenshot decodes off-thread
                        Glyph {
                            anchors.centerIn: parent
                            visible: !cell.hasThumbnail
                            iconName: "image"
                            size: 24
                            color: Theme.faint
                        }

                        // Top-left badge: on-screen status or exact recall rank (#1, #2, ...)
                        Rectangle {
                            visible: cell.onScreen || cell.restoreRank > 0
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.margins: 6
                            implicitWidth: statusText.implicitWidth + 12
                            implicitHeight: 20
                            radius: Theme.smallRadius
                            color: cell.onScreen ? Theme.accentFill : Theme.menuBackground
                            border.width: cell.onScreen ? 0 : Theme.edge(window.dpr)
                            border.color: Theme.controlBorder

                            Text {
                                id: statusText
                                anchors.centerIn: parent
                                text: cell.onScreen ? qsTr("显示中") : "#" + cell.restoreRank
                                color: cell.onScreen ? Theme.accentText : Theme.text
                                font.pixelSize: Theme.uiCaption
                                font.weight: Theme.fontStrong
                            }
                        }

                        // Top-right tag: text card or editable annotations
                        Rectangle {
                            visible: cell.isTextPin || cell.annotated
                            anchors.top: parent.top
                            anchors.right: parent.right
                            anchors.margins: 6
                            implicitWidth: kindText.implicitWidth + 10
                            implicitHeight: 20
                            radius: Theme.smallRadius
                            color: Theme.menuBackground
                            border.width: Theme.edge(window.dpr)
                            border.color: Theme.controlBorder

                            Text {
                                id: kindText
                                anchors.centerIn: parent
                                text: cell.isTextPin ? qsTr("文字") : qsTr("带标注")
                                color: Theme.subtext
                                font.pixelSize: Theme.uiCaption
                            }
                        }
                    }

                    // Metadata & per-card quick actions
                    Item {
                        anchors.top: previewBox.bottom
                        anchors.topMargin: 6
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        anchors.bottomMargin: 6

                        Column {
                            anchors.left: parent.left
                            anchors.right: cardButtons.left
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            Text {
                                width: parent.width
                                text: cell.isTextPin ? cell.copiedText
                                    : (window.searching && cell.ocrText.length > 0) ? cell.ocrText
                                    : (cell.pixels.length > 0 ? cell.pixels : qsTr("截图"))
                                color: Theme.text
                                font.pixelSize: Theme.uiCaption
                                font.weight: Theme.fontStrong
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: {
                                    const parts = []
                                    if (cell.timeText.length > 0) parts.push(cell.timeText)
                                    if (cell.clipOnly) parts.push(qsTr("历史截图"))
                                    else if (cell.diskOnly) parts.push(qsTr("磁盘截图"))
                                    else if (!cell.pinned && !cell.isTextPin) parts.push(qsTr("未贴截图"))
                                    return parts.join(" · ")
                                }
                                color: Theme.subtext
                                font.pixelSize: Theme.uiCaption
                                elide: Text.ElideRight
                            }
                        }

                        Row {
                            id: cardButtons
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            CardIconButton {
                                iconName: "copy"
                                accessibleName: qsTr("复制")
                                onClicked: {
                                    grid.currentIndex = cell.index
                                    window.history.copy(cell.index)
                                }
                            }
                            CardIconButton {
                                visible: !cell.isTextPin
                                iconName: "pencil-simple"
                                accessibleName: qsTr("编辑")
                                onClicked: {
                                    grid.currentIndex = cell.index
                                    window.history.edit(cell.index)
                                }
                            }
                            CardIconButton {
                                iconName: "trash"
                                destructive: true
                                accessibleName: qsTr("删除")
                                onClicked: {
                                    grid.currentIndex = cell.index
                                    window.history.remove(cell.index)
                                }
                            }
                        }
                    }
                }
            }
        }

        ListWheelScroll {
            view: grid
            animate: SystemTheme.animations
        }

        ListScrollBar {
            id: scrollBar
            dpr: window.dpr
            flickable: grid
            visible: window.hasItems && grid.contentHeight > grid.height
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
        }

        // Empty state (either disabled in settings or no recorded pins yet)
        Column {
            id: emptyState
            objectName: "pinHistoryEmpty"
            visible: !window.hasItems
            anchors.centerIn: parent
            width: Math.min(parent.width - 48, 380)
            spacing: 10

            Glyph {
                anchors.horizontalCenter: parent.horizontalCenter
                iconName: "clock-counter-clockwise"
                size: 24
                color: Theme.subtext
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: !window.history.historyEnabled && !window.hasAnyItems
                    ? qsTr("贴图历史记录当前已关闭")
                    : window.searching
                        ? qsTr("没有找到包含“%1”的记录").arg(window.history.searchText.trim())
                        : window.hasAnyItems
                            ? qsTr("当前筛选下暂无记录")
                            : qsTr("还没有截图或贴图记录")
                color: Theme.text
                font.pixelSize: Theme.fontBody
                font.weight: Theme.fontStrong
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: !window.history.historyEnabled && !window.hasAnyItems
                    ? qsTr("在“截图设置 › 贴图”里开启保留张数后，关掉的贴图和截图会列在这里，方便直接找回或删除。")
                    : window.searching
                        ? (window.history.recognizing
                            ? qsTr("正在识别图中文字，结果会自动显示…")
                            : qsTr("换个关键词试试，或切换到“全部”查看所有记录。"))
                        : window.hasAnyItems
                            ? qsTr("可以切换到“全部”查看其余截图与贴图。")
                            : window.history.pinsOnly
                                ? qsTr("当前为“仅历史贴图”模式，贴到屏幕后再关闭的贴图会列在这里，可点击贴回或单条删除。")
                                : qsTr("完成截图或关闭贴图后会列在这里，支持点击贴回、复制、编辑或按图中文字搜索。")
                color: Theme.subtext
                font.pixelSize: Theme.uiCaption
            }
            FlatButton {
                objectName: "pinHistoryResetFilter"
                visible: window.searching || (window.hasAnyItems && window.history.filterMode !== "all")
                anchors.horizontalCenter: parent.horizontalCenter
                dpr: window.dpr
                highlighted: true
                text: window.searching ? qsTr("清空搜索") : qsTr("查看全部")
                onClicked: {
                    if (window.searching)
                        window.history.searchText = ""
                    else
                        window.history.filterMode = "all"
                }
            }
            FlatButton {
                objectName: "pinHistoryOpenSettings"
                visible: !window.history.historyEnabled && !window.hasAnyItems
                anchors.horizontalCenter: parent.horizontalCenter
                dpr: window.dpr
                highlighted: true
                glyph: "ph:gear"
                text: qsTr("前往截图设置")
                onClicked: window.history.openSettings()
            }
        }

        // Floating toast notice above footer
        Rectangle {
            objectName: "pinHistoryNotice"
            visible: window.notice.length > 0
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            width: Math.min(noticeGlyph.width + 6 + noticeText.implicitWidth, parent.width - 32) + 24
            height: Math.max(noticeGlyph.height, noticeText.height) + 14
            radius: Theme.controlRadius
            color: window.noticeFailed ? Theme.dangerFill : Theme.menuBackground
            border.width: window.noticeFailed ? 0 : Theme.edge(window.dpr)
            border.color: Theme.controlBorder

            Glyph {
                id: noticeGlyph
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                iconName: window.noticeFailed ? "warning" : "check"
                size: 14
                color: window.noticeFailed ? Theme.accentText : Theme.accent
            }
            Text {
                id: noticeText
                anchors.left: noticeGlyph.right
                anchors.leftMargin: 6
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: window.notice
                color: window.noticeFailed ? Theme.accentText : Theme.text
                font.pixelSize: Theme.uiCaption
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
        }
    }

    Rectangle {
        id: footerDivider
        anchors.bottom: footer.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.edge(window.dpr)
        color: Theme.divider
    }

    // ---- footer: direct links to screenshot history (jt) & save/recording folders ---------------

    Item {
        id: footer
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 54
        Accessible.role: Accessible.Pane

        Row {
            id: footerLinks
            anchors.left: parent.left
            anchors.leftMargin: window.padding
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8

            FlatButton {
                objectName: "pinHistoryScreenshots"
                dpr: window.dpr
                glyph: "ph:magnifying-glass"
                text: qsTr("搜索框查找")
                Accessible.description: qsTr("在搜索框里打开截图历史（支持按图中文字搜索）")
                onClicked: window.history.openScreenshotHistory()
            }
            FlatButton {
                objectName: "pinHistoryRecordings"
                dpr: window.dpr
                glyph: "ph:video-camera"
                text: qsTr("录屏文件夹")
                Accessible.description: qsTr("打开录屏保存文件夹查看或删除录屏")
                onClicked: window.history.openRecordingFolder()
            }
            FlatButton {
                objectName: "pinHistorySaveFolder"
                dpr: window.dpr
                glyph: "ph:folder-open"
                text: qsTr("截图文件夹")
                Accessible.description: qsTr("打开截图保存文件夹查看或删除已保存的截图")
                onClicked: window.history.openSaveFolder()
            }
        }

        Text {
            id: footerHint
            objectName: "pinHistoryHint"
            anchors.right: parent.right
            anchors.rightMargin: window.padding
            anchors.left: footerLinks.right
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            horizontalAlignment: Text.AlignRight
            visible: window.hasItems && width >= implicitWidth
            text: qsTr("Enter 贴回 · Delete 删除")
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
            elide: Text.ElideRight
        }
    }

    WindowEdge {
        fill: Theme.page
    }

    HoverTip {
        id: panelTip
        dpr: window.dpr
        target: scopeArea.containsMouse ? scopeBadge : null
        text: window.history.pinsOnly
            ? qsTr("当前只收集贴到屏幕上过的图；点击可前往截图设置调整")
            : qsTr("当前同时包含未贴过的截图；点击前往“截图设置 › 贴图 › 贴图快捷键内容”可改为仅历史贴图")
    }

    // ---- compact card icon button --------------------------------------------------------------

    component CardIconButton: Item {
        id: btn
        property string iconName: ""
        property string accessibleName: ""
        property bool destructive: false
        signal clicked()

        width: 24
        height: 24
        Accessible.role: Accessible.Button
        Accessible.name: btn.accessibleName
        Accessible.onPressAction: btn.clicked()

        Rectangle {
            anchors.fill: parent
            radius: Theme.smallRadius
            color: btnArea.pressed ? Theme.pressed
                 : btnArea.containsMouse ? Theme.hover
                 : "transparent"
        }
        Glyph {
            anchors.centerIn: parent
            iconName: btn.iconName
            size: 14
            color: btn.destructive && btnArea.containsMouse ? Theme.danger
                 : btnArea.containsMouse ? Theme.text
                 : Theme.subtext
        }
        MouseArea {
            id: btnArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: (mouse) => {
                mouse.accepted = true
                btn.clicked()
            }
        }
    }
}
