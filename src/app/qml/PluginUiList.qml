pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Virtualized interactive list using WinShun's RowHighlight, ListScrollBar,
// ListWheelScroll, InputBox, Glyph, and Tag across all 4 visual styles.
Item {
    id: root

    required property PluginUiController controller
    required property var node
    required property real dpr

    function asList(v) {
        if (!v || typeof v === "string") return []
        if (Array.isArray(v)) return v
        if (typeof v.length === "number") {
            const out = []
            for (let i = 0; i < v.length; ++i)
                out.push(v[i])
            return out
        }
        return []
    }

    readonly property string controlId: node && node.id ? String(node.id) : ""
    readonly property var allItems: asList(controller.patchSeq >= 0 ? controller.nodeProp(node, "items", []) : [])
    readonly property bool searchable: Boolean(controller.patchSeq >= 0 ? controller.nodeProp(node, "searchable", false) : false)
    readonly property string searchPlaceholder: String(controller.patchSeq >= 0 ? controller.nodeProp(node, "searchPlaceholder", "") : "")
    readonly property string emptyText: String(controller.patchSeq >= 0 ? controller.nodeProp(node, "emptyText", "") : "")
    readonly property string selectedId: {
        if (controlId.length > 0 && controller.values && controller.values[controlId] !== undefined)
            return String(controller.values[controlId])
        return String(controller.patchSeq >= 0 ? controller.nodeProp(node, "selected", "") : "")
    }
    readonly property var filteredItems: {
        const q = filterText.trim().toLowerCase()
        if (q.length === 0)
            return allItems
        return allItems.filter(it => {
            if (!it) return false
            const t = it.title ? String(it.title).toLowerCase() : ""
            const s = it.subtitle ? String(it.subtitle).toLowerCase() : ""
            const b = it.badge ? String(it.badge).toLowerCase() : ""
            return t.indexOf(q) >= 0 || s.indexOf(q) >= 0 || b.indexOf(q) >= 0
        })
    }

    property string filterText: ""

    function badgeColor(tone) {
        if (tone === "ok") return Theme.success
        if (tone === "warn") return Theme.caution
        if (tone === "error") return Theme.danger
        if (tone === "muted") return Theme.subtext
        return Theme.accent
    }

    function selectByIndex(idx, emit) {
        if (idx < 0 || idx >= filteredItems.length)
            return
        const item = filteredItems[idx]
        listView.currentIndex = idx
        if (emit && controlId.length > 0)
            controller.listEvent(controlId, "select", String(item.id || ""), item.data)
    }

    function activateCurrent() {
        if (listView.currentIndex < 0 || listView.currentIndex >= filteredItems.length)
            return
        const item = filteredItems[listView.currentIndex]
        if (controlId.length > 0)
            controller.listEvent(controlId, "activate", String(item.id || ""), item.data)
    }

    function syncCurrentIndex() {
        if (selectedId.length === 0) {
            listView.currentIndex = -1
            return
        }
        const idx = filteredItems.findIndex(it => it && String(it.id || "") === selectedId)
        listView.currentIndex = idx
    }

    onSelectedIdChanged: syncCurrentIndex()
    onFilteredItemsChanged: syncCurrentIndex()
    Component.onCompleted: syncCurrentIndex()

    implicitWidth: 320
    implicitHeight: Number(node && node.height ? node.height : 240)
    Accessible.role: Accessible.Grouping
    Accessible.name: controlId.length > 0 ? controlId : qsTr("列表")

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        InputBox {
            id: searchBox
            objectName: root.controlId.length > 0 ? ("pluginUiListSearch_" + root.controlId) : ""
            visible: root.searchable
            Layout.fillWidth: true
            dpr: root.dpr
            clearable: true
            placeholder: root.searchPlaceholder.length > 0 ? root.searchPlaceholder : qsTr("筛选列表…")
            onTextChanged: root.filterText = text
            onCleared: root.filterText = ""
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 80

            Hook {
                anchors.fill: parent
                part: Theme.cardPart
                corner: Theme.controlRadius
                extra: ({ inset: true })
                dpr: root.dpr
            }

            Text {
                visible: root.filteredItems.length === 0
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: root.emptyText.length > 0 ? root.emptyText
                      : root.filterText.trim().length > 0 ? qsTr("没有匹配的项") : qsTr("暂无内容")
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.faint
            }

            ListView {
                id: listView
                objectName: root.controlId.length > 0 ? ("pluginUiList_" + root.controlId) : ""
                anchors.fill: parent
                anchors.margins: Theme.edge(root.dpr) + 4
                anchors.rightMargin: Theme.edge(root.dpr) + (listScroll.visible ? 10 : 4)
                clip: true
                reuseItems: true
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                // Scrolls only when rows overflow; otherwise wheel events pass through to an enclosing scrollable page.
                interactive: contentHeight > height + 0.5
                activeFocusOnTab: true
                model: root.filteredItems
                highlightFollowsCurrentItem: true
                highlightMoveDuration: Theme.rowSlide
                highlight: Item {
                    width: listView.width
                    Hook {
                        anchors.fill: parent
                        part: Theme.rowHighlight
                        selected: true
                        current: true
                        role: "list"
                        dpr: root.dpr
                    }
                }

                Keys.onUpPressed: {
                    if (root.filteredItems.length === 0) return
                    const next = currentIndex > 0 ? currentIndex - 1 : 0
                    root.selectByIndex(next, true)
                    positionViewAtIndex(next, ListView.Contain)
                }
                Keys.onDownPressed: {
                    if (root.filteredItems.length === 0) return
                    const next = currentIndex + 1 < root.filteredItems.length ? currentIndex + 1 : root.filteredItems.length - 1
                    root.selectByIndex(next, true)
                    positionViewAtIndex(next, ListView.Contain)
                }
                Keys.onReturnPressed: root.activateCurrent()
                Keys.onEnterPressed: root.activateCurrent()

                ListWheelScroll {
                    view: listView
                    animate: SystemTheme.animations
                    logicalPixelSteps: true
                }

                delegate: Item {
                    id: row
                    required property int index
                    required property var modelData

                    readonly property bool hasSub: Boolean(modelData && modelData.subtitle && String(modelData.subtitle).length > 0)
                    readonly property bool hasIconGlyph: Boolean(modelData && modelData.iconGlyph && String(modelData.iconGlyph).length > 0)
                    readonly property bool hasIconImg: Boolean(modelData && modelData.iconSource && String(modelData.iconSource).length > 0)
                    readonly property bool hasBadge: Boolean(modelData && modelData.badge && String(modelData.badge).length > 0)
                    readonly property var rowActions: modelData ? root.asList(modelData.actions) : []
                    readonly property bool isCurrent: ListView.isCurrentItem

                    width: listView.width
                    height: Theme.snap(hasSub ? Math.max(46, Theme.rowHeight) : Math.max(36, Theme.fileRowHeight), root.dpr)
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData && modelData.title ? String(modelData.title) : ""

                    Hook {
                        anchors.fill: parent
                        lazy: true
                        visible: rowArea.containsMouse && !row.isCurrent
                        part: Theme.rowHighlight
                        hovered: rowArea.containsMouse
                        pressed: rowArea.pressed
                        role: "list"
                        dpr: root.dpr
                    }

                    MouseArea {
                        id: rowArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            listView.forceActiveFocus(Qt.MouseFocusReason)
                            root.selectByIndex(row.index, true)
                        }
                        onDoubleClicked: {
                            root.selectByIndex(row.index, false)
                            root.activateCurrent()
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        spacing: 10

                        Glyph {
                            visible: row.hasIconGlyph
                            glyph: row.hasIconGlyph ? String(row.modelData.iconGlyph) : ""
                            size: 18
                            color: row.isCurrent ? Theme.accent : Theme.subtext
                        }

                        Image {
                            visible: !row.hasIconGlyph && row.hasIconImg
                            readonly property int px: Math.round(20 * root.dpr)
                            Layout.preferredWidth: px / root.dpr
                            Layout.preferredHeight: px / root.dpr
                            source: row.hasIconImg ? String(row.modelData.iconSource) : ""
                            sourceSize.width: px
                            sourceSize.height: px
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            smooth: true
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Text {
                                Layout.fillWidth: true
                                text: row.modelData && row.modelData.title ? String(row.modelData.title) : ""
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                font.pixelSize: Theme.fontBody
                                font.weight: row.isCurrent ? Font.Medium : Font.Normal
                                font.preferTypoLineMetrics: true
                                color: Theme.text
                            }

                            Text {
                                visible: row.hasSub
                                Layout.fillWidth: true
                                text: row.hasSub ? String(row.modelData.subtitle) : ""
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                font.pixelSize: Theme.fontCaption
                                font.preferTypoLineMetrics: true
                                color: Theme.subtext
                            }
                        }

                        Rectangle {
                            visible: row.hasBadge
                            Layout.preferredWidth: badgeText.implicitWidth + 12
                            Layout.preferredHeight: 20
                            radius: Theme.smallControlRadius
                            color: Theme.badge

                            Text {
                                id: badgeText
                                anchors.centerIn: parent
                                text: row.hasBadge ? String(row.modelData.badge) : ""
                                textFormat: Text.PlainText
                                font.pixelSize: 12
                                color: root.badgeColor(row.modelData ? String(row.modelData.badgeTone || "accent") : "accent")
                            }
                        }

                        Row {
                            visible: row.rowActions.length > 0
                            spacing: 4

                            Repeater {
                                model: row.rowActions
                                delegate: FlatButton {
                                    id: actionBtn
                                    required property var modelData
                                    dpr: root.dpr
                                    implicitHeight: 26
                                    fontSize: Theme.fontCaption
                                    glyphSize: 14
                                    flat: true
                                    role: "rowAction"
                                    danger: Boolean(modelData && modelData.danger)
                                    text: modelData && modelData.text ? String(modelData.text) : ""
                                    glyph: modelData && modelData.icon ? String(modelData.icon) : ""
                                    Accessible.role: Accessible.Button
                                    Accessible.name: text.length > 0 ? text : modelData ? String(modelData.tooltip || "") : ""
                                    Accessible.onPressAction: actionBtn.clicked()
                                    onClicked: {
                                        if (root.controlId.length > 0) {
                                            root.controller.listEvent(root.controlId, "itemAction",
                                                String(row.modelData.id || ""), row.modelData.data,
                                                String(modelData.id || ""))
                                        }
                                    }
                                    HoverHandler { id: actHover }
                                    HoverTip {
                                        target: actHover.hovered && actionBtn.modelData && String(actionBtn.modelData.tooltip || "").length > 0 ? actionBtn : null
                                        text: actionBtn.modelData ? String(actionBtn.modelData.tooltip || "") : ""
                                        dpr: root.dpr
                                    }
                                }
                            }
                        }
                    }
                }
            }

            ListScrollBar {
                id: listScroll
                dpr: root.dpr
                flickable: listView
                anchors.right: parent.right
                anchors.rightMargin: 2
                anchors.top: parent.top
                anchors.topMargin: 4
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 4
            }
        }
    }
}
