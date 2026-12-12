pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import WinShun

// Settings -> 九宫格: dedicated isolated settings page for the right-side
// Quick Grid panel. Binds directly to QuickGridStore (<profile>/quickgrid.json).
SettingsPage {
    id: page

    required property QuickGridStore store
    required property int pageIndex

    Component.onCompleted: store.requestRefresh()
    onOpened: store.requestRefresh()

    readonly property var slotLabels: {
        const list = []
        for (let i = 0; i < page.store.slotCount; ++i)
            list.push(qsTr("第 %1 格").arg(i + 1))
        return list
    }

    readonly property var minCountOptions: [1, 2, 3, 5, 10]
    readonly property var minCountLabels: ["1", "2", "3", "5", "10"]

    function minCountIndex(val: int): int {
        const idx = minCountOptions.indexOf(val)
        return idx >= 0 ? idx : 1
    }

    function addExtensionFromBox(): void {
        const text = extInput.text.trim()
        if (text.length === 0)
            return
        const parts = text.split(/[\s,;，；]+/).filter(p => p.length > 0)
        let addedAny = false
        for (const p of parts) {
            if (page.store.addExtension(p))
                addedAny = true
        }
        extInput.error = !addedAny
        if (addedAny)
            extInput.clear()
    }

    component DimensionStepper: Row {
        id: stepper

        required property int value
        property int minValue: 1
        property int maxValue: 8
        signal valueEdited(int next)

        spacing: 4

        function commitText(): void {
            const parsed = parseInt(numBox.text, 10)
            if (!isNaN(parsed)) {
                const clamped = Math.max(stepper.minValue, Math.min(stepper.maxValue, parsed))
                numBox.text = String(clamped)
                if (clamped !== stepper.value)
                    stepper.valueEdited(clamped)
            } else {
                numBox.text = String(stepper.value)
            }
        }

        FlatButton {
            dpr: page.dpr
            implicitWidth: 30
            text: "−"
            enabled: stepper.value > stepper.minValue
            onClicked: stepper.valueEdited(stepper.value - 1)
        }

        InputBox {
            id: numBox
            width: 44
            dpr: page.dpr
            horizontalAlignment: Text.AlignHCenter
            text: String(stepper.value)
            validator: IntValidator { bottom: stepper.minValue; top: stepper.maxValue }
            onAccepted: stepper.commitText()
            onEditingFinished: stepper.commitText()
        }

        FlatButton {
            dpr: page.dpr
            implicitWidth: 30
            text: "+"
            enabled: stepper.value < stepper.maxValue
            onClicked: stepper.valueEdited(stepper.value + 1)
        }
    }

    // Reusable multi-select category toggle pill matching Theme.keySurface
    component CategoryToggle: Item {
        id: pill

        required property string label
        required property bool checked
        signal toggled(bool on)

        implicitWidth: Theme.snapUp(pillRow.implicitWidth + 20, page.dpr)
        implicitHeight: 32

        Hook {
            id: pillSurface
            anchors.fill: parent
            part: Theme.keySurface
            hovered: pillArea.containsMouse
            pressed: pillArea.pressed
            checked: pill.checked
            flat: !pill.checked
            corner: Theme.controlRadius
            dpr: page.dpr
        }

        Row {
            id: pillRow
            anchors.centerIn: parent
            spacing: 6

            Glyph {
                visible: pill.checked
                anchors.verticalCenter: parent.verticalCenter
                glyph: "\uE73E" // CheckMark
                size: 12
                color: pillSurface.out("foreground", Theme.accent)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: pill.label
                textFormat: Text.PlainText
                color: pillSurface.out("foreground", pill.checked ? Theme.text : Theme.subtext)
                font.pixelSize: Theme.fontBody
                font.weight: pill.checked ? Theme.fontStrong : Font.Normal
            }
        }

        MouseArea {
            id: pillArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: pill.toggled(!pill.checked)
        }
    }

    // ---- Read-only protection warning (corrupt or newer schema JSON) ---------

    SettingsSection {
        width: parent.width
        title: qsTr("配置文件保护")
        page: page.pageIndex
        shown: page.store.configReadOnly

        SettingRow {
            title: qsTr("九宫格配置当前为只读状态")
            description: page.store.configError

            FlatButton {
                dpr: page.dpr
                text: qsTr("重建配置文件")
                onClicked: page.store.recoverConfig()
            }
        }
    }

    // ---- Section 1: Display --------------------------------------------------

    SettingsSection {
        width: parent.width
        title: qsTr("显示")
        glyph: "ph:grid-nine"
        page: page.pageIndex

        SettingRow {
            title: qsTr("启用九宫格")
            description: qsTr("打开主搜索框时，在旁边显示常用应用、文件夹和文件。%1").arg(page.store.statusSummary)
            keywords: [qsTr("九宫格"), qsTr("快捷启动"), qsTr("侧边面板"), "quickgrid"]

            ToggleSwitch {
                checked: page.store.enabled
                dpr: page.dpr
                onToggled: (on) => page.store.enabled = on
            }
        }

        SettingRow {
            title: qsTr("显示时机")
            description: qsTr("默认只要搜索框打开就一直显示；打开文件预览时会自动临时让位")
            shown: page.store.enabled
            keywords: [qsTr("空搜索"), qsTr("打字隐藏"), qsTr("始终显示")]

            ScopeTabs {
                dpr: page.dpr
                labels: [qsTr("始终跟随搜索框"), qsTr("仅搜索框为空时")]
                current: page.store.displayMode === "empty" ? 1 : 0
                onActivated: (i) => page.store.displayMode = i === 1 ? "empty" : "always"
            }
        }

        SettingRow {
            title: qsTr("网格行列（列 × 行）")
            description: qsTr("自由设置列数与行数（1～8，共 %1 格）；每个格子保持正方形，调小时超出范围的固定项会被保留").arg(page.store.slotCount)
            shown: page.store.enabled
            keywords: [qsTr("规模"), qsTr("行列"), qsTr("列数"), qsTr("行数"), qsTr("自定义"), qsTr("格子数")]

            Row {
                spacing: 8

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("列")
                    textFormat: Text.PlainText
                    color: Theme.subtext
                    font.pixelSize: Theme.fontBody
                }
                DimensionStepper {
                    value: page.store.columns
                    onValueEdited: (v) => page.store.columns = v
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "×"
                    textFormat: Text.PlainText
                    color: Theme.subtext
                    font.pixelSize: Theme.fontBody
                    font.weight: Theme.fontStrong
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("行")
                    textFormat: Text.PlainText
                    color: Theme.subtext
                    font.pixelSize: Theme.fontBody
                }
                DimensionStepper {
                    value: page.store.rows
                    onValueEdited: (v) => page.store.rows = v
                }
            }
        }

        SettingRow {
            title: qsTr("方格大小")
            description: qsTr("调节九宫格正方形格子的尺寸与间距")
            shown: page.store.enabled
            keywords: [qsTr("宽度"), qsTr("方格"), qsTr("紧凑"), qsTr("宽松")]

            ScopeTabs {
                dpr: page.dpr
                labels: [qsTr("紧凑"), qsTr("标准"), qsTr("宽松")]
                current: page.store.density === "compact" ? 0 : page.store.density === "spacious" ? 2 : 1
                onActivated: (i) => page.store.density = i === 0 ? "compact" : i === 2 ? "spacious" : "normal"
            }
        }

        SettingRow {
            title: qsTr("显示项目名称")
            description: qsTr("默认仅显示干净图标，鼠标悬停可查看完整名称与路径")
            shown: page.store.enabled
            keywords: [qsTr("纯图标"), qsTr("隐藏文字"), qsTr("名称")]

            ToggleSwitch {
                checked: page.store.showNames
                dpr: page.dpr
                onToggled: (on) => page.store.showNames = on
            }
        }
    }

    // ---- Section 2: Auto-recommended categories ------------------------------

    SettingsSection {
        width: parent.width
        title: qsTr("自动推荐的项目")
        note: qsTr("仅影响自动推荐，已手动固定的项目不受类别开关限制。")
        page: page.pageIndex
        shown: page.store.enabled

        SettingRow {
            title: qsTr("允许进入九宫格的类别")
            description: qsTr("按需勾选允许从打开历史中自动排入九宫格的类型")
            keywords: [qsTr("类别"), qsTr("程序"), qsTr("文件夹"), "exe", "store", "lnk"]

            body: Flow {
                width: parent ? parent.width : 0
                spacing: 8

                CategoryToggle {
                    label: qsTr("桌面应用 (.exe)")
                    checked: page.store.includeDesktopApps
                    onToggled: (on) => page.store.includeDesktopApps = on
                }
                CategoryToggle {
                    label: qsTr("Store 与打包应用")
                    checked: page.store.includePackagedApps
                    onToggled: (on) => page.store.includePackagedApps = on
                }
                CategoryToggle {
                    label: qsTr("快捷方式 (.lnk)")
                    checked: page.store.includeShortcuts
                    onToggled: (on) => page.store.includeShortcuts = on
                }
                CategoryToggle {
                    label: qsTr("文件夹")
                    checked: page.store.includeFolders
                    onToggled: (on) => page.store.includeFolders = on
                }
                CategoryToggle {
                    label: qsTr("指定类型文件")
                    checked: page.store.includeDocuments
                    onToggled: (on) => page.store.includeDocuments = on
                }
                CategoryToggle {
                    label: qsTr("其他文件")
                    checked: page.store.includeOtherFiles
                    onToggled: (on) => page.store.includeOtherFiles = on
                }
            }
        }

        SettingRow {
            title: qsTr("指定文件扩展名")
            description: qsTr("开启“指定类型文件”后生效，不含前导点，例如 pdf、psd、dwg")
            shown: page.store.includeDocuments
            keywords: [qsTr("扩展名"), qsTr("后缀"), "pdf", "docx"]

            body: Column {
                width: parent ? parent.width : 0
                spacing: 10

                Flow {
                    width: parent.width
                    spacing: 6

                    Repeater {
                        model: page.store.extensions
                        delegate: Chip {
                            required property string modelData
                            text: modelData
                            onRemoveClicked: page.store.removeExtension(modelData)
                        }
                    }
                }

                Row {
                    spacing: 8

                    InputBox {
                        id: extInput
                        width: 200
                        dpr: page.dpr
                        placeholder: qsTr("输入扩展名，如 psd")
                        onTextChanged: error = false
                        onAccepted: page.addExtensionFromBox()
                    }
                    FlatButton {
                        dpr: page.dpr
                        text: qsTr("添加")
                        onClicked: page.addExtensionFromBox()
                    }
                }
            }
        }
    }

    // ---- Section 3: Sorting & Interaction ------------------------------------

    SettingsSection {
        width: parent.width
        title: qsTr("排序与交互")
        note: qsTr("使用 Win顺 的打开历史进行推荐。关闭历史记录后，仅显示手动固定的项目。")
        page: page.pageIndex
        shown: page.store.enabled

        SettingRow {
            title: qsTr("自动排序方式")
            description: qsTr("智能常用按 14 天半衰期权重排序，经常使用且最近打开过的项目优先")
            keywords: [qsTr("排序"), qsTr("频次"), qsTr("智能常用"), qsTr("打开最多")]

            ScopeTabs {
                dpr: page.dpr
                labels: [qsTr("智能常用"), qsTr("打开最多"), qsTr("最近打开")]
                current: page.store.sortMode === "count" ? 1 : page.store.sortMode === "recent" ? 2 : 0
                onActivated: (i) => page.store.sortMode = i === 1 ? "count" : i === 2 ? "recent" : "frecency"
            }
        }

        SettingRow {
            title: qsTr("至少打开几次才推荐")
            description: qsTr("避免偶尔打开一次的临时程序或文件挤入高频九宫格")
            keywords: [qsTr("门槛"), qsTr("次数")]

            ScopeTabs {
                dpr: page.dpr
                labels: page.minCountLabels
                current: page.minCountIndex(page.store.minimumCount)
                onActivated: (i) => page.store.minimumCount = page.minCountOptions[i]
            }
        }

        SettingRow {
            title: qsTr("点击打开方式")
            description: qsTr("九宫格默认单击直接启动，也可选择跟随主搜索列表的双击设置")
            keywords: [qsTr("单击"), qsTr("双击")]

            ScopeTabs {
                dpr: page.dpr
                labels: [qsTr("单击打开"), qsTr("跟随主列表")]
                current: page.store.openMode === "follow" ? 1 : 0
                onActivated: (i) => page.store.openMode = i === 1 ? "follow" : "single"
            }
        }
    }

    // ---- Section 4: Pins, Blacklist & Reset ----------------------------------

    SettingsSection {
        width: parent.width
        title: qsTr("固定项与不再推荐")
        page: page.pageIndex

        SettingRow {
            title: qsTr("已固定项目（%1）").arg(page.store.pinnedItems.length)
            description: qsTr("固定在指定格位，不参与自动排序；在九宫格图标上右键即可固定或取消")
            keywords: [qsTr("固定"), qsTr("钉住"), qsTr("不排序")]

            FlatButton {
                dpr: page.dpr
                visible: page.store.pinnedItems.length > 0
                text: qsTr("清空固定项")
                onClicked: page.store.clearPins()
            }

            bodyShown: page.store.pinnedItems.length > 0
            body: Column {
                width: parent ? parent.width : 0
                spacing: 6

                Repeater {
                    model: page.store.pinnedItems
                    delegate: Item {
                        id: pinRow
                        required property var modelData
                        width: parent ? parent.width : 0
                        height: 44

                        Hook {
                            anchors.fill: parent
                            part: Theme.cardPart
                            corner: Theme.controlRadius
                            extra: ({ inset: true })
                            dpr: page.dpr
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 8
                            spacing: 10

                            Text {
                                text: pinRow.modelData.outOfRange
                                    ? qsTr("第 %1 格\n超出 %2×%3").arg(pinRow.modelData.slot + 1).arg(page.store.columns).arg(page.store.rows)
                                    : qsTr("第 %1 格").arg(pinRow.modelData.slot + 1)
                                textFormat: Text.PlainText
                                color: pinRow.modelData.outOfRange ? Theme.caution : Theme.accent
                                font.pixelSize: Theme.fontCaption
                                font.weight: Theme.fontStrong
                                Layout.preferredWidth: 68
                            }

                            Column {
                                Layout.fillWidth: true
                                spacing: 1

                                Text {
                                    width: parent.width
                                    text: pinRow.modelData.name.length > 0 ? pinRow.modelData.name : pinRow.modelData.path
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: Theme.text
                                    font.pixelSize: Theme.fontBody
                                }
                                Text {
                                    width: parent.width
                                    text: pinRow.modelData.path
                                    textFormat: Text.PlainText
                                    elide: Text.ElideMiddle
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                }
                            }

                            ChoiceBox {
                                dpr: page.dpr
                                Layout.preferredWidth: 96
                                model: page.slotLabels
                                currentIndex: pinRow.modelData.outOfRange ? -1 : pinRow.modelData.slot
                                displayText: pinRow.modelData.outOfRange ? qsTr("移回格位") : currentText
                                onActivated: (targetSlot) => {
                                    if (targetSlot >= 0 && targetSlot !== pinRow.modelData.slot)
                                        page.store.movePin(pinRow.modelData.slot, targetSlot)
                                }
                            }

                            FlatButton {
                                dpr: page.dpr
                                flat: true
                                text: qsTr("取消固定")
                                onClicked: page.store.unpinSlot(pinRow.modelData.slot)
                            }
                        }
                    }
                }
            }
        }

        SettingRow {
            title: qsTr("不再推荐（%1）").arg(page.store.blockedItems.length)
            description: qsTr("被禁止进入九宫格的项目不会自动出现，也不会被重新排序；随时可在此恢复")
            keywords: [qsTr("黑名单"), qsTr("禁止"), qsTr("屏蔽"), qsTr("恢复")]

            FlatButton {
                dpr: page.dpr
                visible: page.store.blockedItems.length > 0
                text: qsTr("全部恢复")
                onClicked: page.store.clearBlocked()
            }

            bodyShown: page.store.blockedItems.length > 0
            body: Column {
                width: parent ? parent.width : 0
                spacing: 6

                Repeater {
                    model: page.store.blockedItems
                    delegate: Item {
                        id: blkRow
                        required property var modelData
                        width: parent ? parent.width : 0
                        height: 44

                        Hook {
                            anchors.fill: parent
                            part: Theme.cardPart
                            corner: Theme.controlRadius
                            extra: ({ inset: true })
                            dpr: page.dpr
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 8
                            spacing: 10

                            Column {
                                Layout.fillWidth: true
                                spacing: 1

                                Text {
                                    width: parent.width
                                    text: blkRow.modelData.name.length > 0 ? blkRow.modelData.name : blkRow.modelData.path
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: Theme.text
                                    font.pixelSize: Theme.fontBody
                                }
                                Text {
                                    width: parent.width
                                    text: blkRow.modelData.path
                                    textFormat: Text.PlainText
                                    elide: Text.ElideMiddle
                                    color: Theme.subtext
                                    font.pixelSize: Theme.fontCaption
                                }
                            }

                            FlatButton {
                                dpr: page.dpr
                                flat: true
                                text: qsTr("恢复")
                                onClicked: page.store.unblockPath(blkRow.modelData.path)
                            }
                        }
                    }
                }
            }
        }

        SettingRow {
            title: qsTr("恢复九宫格默认设置")
            description: qsTr("仅恢复显示、类别筛选、排序和交互选项，保留已固定项目与不再推荐列表")
            keywords: [qsTr("重置"), qsTr("默认")]

            FlatButton {
                dpr: page.dpr
                text: qsTr("恢复默认")
                onClicked: page.store.resetPreferences()
            }
        }
    }
}
