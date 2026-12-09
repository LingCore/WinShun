import QtQuick
import WinShun

Column {
    id: controls
    property real dpr: 0 // the window's, passed by the host (GitHub #111)
    readonly property real pixelRatio: dpr > 0 ? dpr : Screen.devicePixelRatio // Screen only without one
    objectName: "shareScanControls"
    property var share: ({})
    signal edited(string mode, string from, string until, int depth)
    property bool expanded: false
    readonly property string scanMode: share.scanMode ?? (share.scanScheduled === true ? "custom" : "global")
    readonly property string scanFrom: share.scanFrom ?? "22:00"
    readonly property string scanUntil: share.scanUntil ?? "07:00"
    readonly property int scanDepth: share.scanDepth ?? 0
    readonly property bool globalScanScheduled: share.globalScanScheduled === true
    readonly property string globalScanFrom: share.globalScanFrom ?? "22:00"
    readonly property string globalScanUntil: share.globalScanUntil ?? "07:00"
    readonly property var modeItems: [
        { value: "global", text: qsTr("跟随全局") },
        { value: "always", text: qsTr("始终不限时段") },
        { value: "custom", text: qsTr("自定义时段") }
    ]
    readonly property string scheduleSummary: scanMode === "custom"
        ? qsTr("每天 %1–%2（单独）").arg(scanFrom).arg(scanUntil)
        : scanMode === "always"
        ? (globalScanScheduled ? qsTr("始终不限时段（单独）") : qsTr("始终不限时段"))
        : globalScanScheduled
        ? qsTr("跟随全局（每天 %1–%2）").arg(globalScanFrom).arg(globalScanUntil)
        : qsTr("跟随全局（不限时段）")
    readonly property string scanSummary: scheduleSummary
                                         + " · " + (scanDepth > 0 ? qsTr("最多 %1 层").arg(scanDepth) : qsTr("不限层数"))
    spacing: 8

    Flow {
        width: parent.width
        spacing: 8
        FlatButton {
            dpr: controls.pixelRatio
            objectName: "scanExpand"
            text: qsTr("扫描设置")
            flat: true
            implicitHeight: 32
            trailingGlyph: controls.expanded ? "\uE70E" : "\uE70D"
            Accessible.expanded: controls.expanded
            onClicked: controls.expanded = !controls.expanded
        }
        Text {
            text: controls.scanSummary
            width: Math.min(implicitWidth, parent.width)
            height: Math.max(32, implicitHeight)
            verticalAlignment: Text.AlignVCenter
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
    }

    Column {
        visible: controls.expanded
        width: parent.width
        spacing: 8

        Flow {
            width: parent.width
            spacing: 8

            Text {
                text: qsTr("自动扫描时段")
                height: 36
                verticalAlignment: Text.AlignVCenter
                color: Theme.text
                font.pixelSize: Theme.fontCaption
                textFormat: Text.PlainText
            }
            ChoiceBox {
                id: modePicker
                dpr: controls.pixelRatio
                objectName: "scanMode"
                implicitWidth: 168
                implicitHeight: 36
                model: controls.modeItems
                textRole: "text"
                valueRole: "value"
                currentIndex: Math.max(0, controls.modeItems.findIndex(item => item.value === controls.scanMode))
                Accessible.name: qsTr("自动扫描时段")
                onActivated: (index) => {
                    const picked = controls.modeItems[index]
                    if (picked)
                        controls.edited(picked.value, controls.scanFrom, controls.scanUntil, controls.scanDepth)
                }
            }
            Text {
                visible: controls.scanMode === "global"
                text: controls.globalScanScheduled
                    ? qsTr("当前全局：每天 %1–%2").arg(controls.globalScanFrom).arg(controls.globalScanUntil)
                    : qsTr("当前全局：不限时段")
                width: Math.min(implicitWidth, parent.width)
                height: Math.max(36, implicitHeight)
                verticalAlignment: Text.AlignVCenter
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
        }
        Flow {
            visible: controls.scanMode === "custom"
            width: parent.width
            spacing: 8
            InputBox {
                dpr: controls.pixelRatio
                id: scanStart
                objectName: "scanFrom"
                tabFocus: true
                width: 82
                text: controls.scanFrom
                maximumLength: 5
                horizontalAlignment: TextInput.AlignHCenter
                Accessible.name: qsTr("扫描开始时间，24 小时制")
                validator: RegularExpressionValidator { regularExpression: /([01]\d|2[0-3]):[0-5]\d/ }
                onEditingFinished: {
                    controls.edited("custom", text, controls.scanUntil, controls.scanDepth)
                    text = Qt.binding(() => controls.scanFrom)
                }
            }
            Text {
                text: "–"
                height: 36
                verticalAlignment: Text.AlignVCenter
                color: Theme.subtext
                font.pixelSize: Theme.fontBody
            }
            InputBox {
                dpr: controls.pixelRatio
                id: scanEnd
                tabFocus: true
                width: 82
                objectName: "scanUntil"
                text: controls.scanUntil
                maximumLength: 5
                horizontalAlignment: TextInput.AlignHCenter
                Accessible.name: qsTr("扫描结束时间，24 小时制")
                validator: RegularExpressionValidator { regularExpression: /([01]\d|2[0-3]):[0-5]\d/ }
                onEditingFinished: {
                    controls.edited("custom", controls.scanFrom, text, controls.scanDepth)
                    text = Qt.binding(() => controls.scanUntil)
                }
            }
            Text {
                text: qsTr("本地时间，可跨午夜；相同时间表示全天")
                width: Math.min(implicitWidth, parent.width)
                height: Math.max(36, implicitHeight)
                verticalAlignment: Text.AlignVCenter
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
        }
        Flow {
            width: parent.width
            spacing: 8
            Text {
                text: qsTr("最多扫描")
                height: 36
                verticalAlignment: Text.AlignVCenter
                color: Theme.text
                font.pixelSize: Theme.fontCaption
            }
            InputBox {
                dpr: controls.pixelRatio
                id: depthField
                tabFocus: true
                width: 72
                objectName: "scanDepth"
                text: String(controls.scanDepth)
                maximumLength: 4
                horizontalAlignment: TextInput.AlignHCenter
                Accessible.name: qsTr("最大扫描层数，0 表示不限")
                validator: IntValidator { bottom: 0; top: 1024 }
                onEditingFinished: {
                    controls.edited(controls.scanMode, controls.scanFrom, controls.scanUntil, Number(text))
                    text = Qt.binding(() => String(controls.scanDepth))
                }
            }
            Text {
                text: qsTr("层（0 表示不限）")
                height: 36
                verticalAlignment: Text.AlignVCenter
                color: Theme.subtext
                font.pixelSize: Theme.fontCaption
            }
        }
        Text {
            width: parent.width
            readonly property bool invalidTime: controls.scanMode === "custom"
                && (!/^([01]\d|2[0-3]):[0-5]\d$/.test(scanStart.text) || !/^([01]\d|2[0-3]):[0-5]\d$/.test(scanEnd.text))
            readonly property bool invalidDepth: !/^\d{1,4}$/.test(depthField.text) || Number(depthField.text) > 1024
            text: invalidTime ? qsTr("请输入 00:00–23:59 之间的时间")
                  : invalidDepth ? qsTr("请输入 0–1024 之间的层数，0 表示不限")
                  : qsTr("1 层只读取顶层目录，不进入子文件夹。时段外暂停后台读取，已有结果保留；“立即核对”可临时扫描一次文件名。")
            color: invalidTime || invalidDepth ? Theme.danger : Theme.subtext
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
    }
}
