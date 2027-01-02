pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import WinShun

Window {
    id: panel
    required property Recorder recorder
    readonly property bool ready: recorder.stage === Recorder.Ready
    readonly property bool completed: recorder.stage === Recorder.Done || recorder.stage === Recorder.Failed
    readonly property bool recording: recorder.stage === Recorder.Recording || recorder.stage === Recorder.Paused
    readonly property bool gif: recorder.format === Recorder.Gif
    property bool optionsShown: false
    readonly property int padding: 10
    property int maximumOptionsHeight: Math.max(80, Screen.desktopAvailableHeight - 100 - (errorViewport.visible ? errorViewport.height : 0))
    FontMetrics { id: captionMetrics; font.pixelSize: Theme.fontCaption }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: Theme.background
    title: qsTr("录屏")
    width: Math.min(toolbar.implicitWidth + 2 * padding, Screen.desktopAvailableWidth - 16)
    height: body.implicitHeight + 2 * padding
    onVisibleChanged: if (!visible) optionsShown = false
    onClosing: (event) => { event.accepted = false; recorder.close() }

    Connections {
        target: panel.recorder
        function onChanged() {
            if (!panel.ready) panel.optionsShown = false
            else if (panel.visible && panel.recorder.error.length > 0) panel.optionsShown = true
        }
    }
    Shortcut {
        sequence: "Escape"
        context: Qt.WindowShortcut
        enabled: panel.visible && panel.recorder.stage !== Recorder.Saving
        autoRepeat: false
        onActivated: {
            if (panel.optionsShown) {
                panel.optionsShown = false
                optionsButton.forceActiveFocus(Qt.ShortcutFocusReason)
            } else panel.recorder.close()
        }
    }
    // Moved by the grip and by any empty place (the margins, the words, the
    // room between the controls). Never taken from a control: a button pressed
    // and dragged stays a button, the error's words stay selectable.
    DragHandler {
        id: panelDrag
        objectName: "recordingPanelDrag"
        target: null
        acceptedButtons: Qt.LeftButton
        grabPermissions: PointerHandler.TakeOverForbidden
        onActiveChanged: if (active) panel.startSystemMove()
    }
    // Enter starts it (GitHub #563): the panel has the keyboard as it comes
    // up, so 录屏 (Ctrl+R) and then Enter records without a click; during the
    // countdown, at once. Never while it records: a key meant for the program
    // being recorded must not end it.
    function startByKey(event) {
        if (panel.ready) {
            if (!event.isAutoRepeat) panel.recorder.start()
        } else if (panel.recorder.stage === Recorder.Counting) {
            if (!event.isAutoRepeat) panel.recorder.skipCountdown()
        } else {
            event.accepted = false
        }
    }
    Column {
        id: body
        objectName: "recordingBody"
        x: panel.padding
        y: panel.padding
        width: panel.width - 2 * panel.padding
        spacing: 0
        // The keys of whatever has the focus in it come up to it, and it has
        // the focus itself when nothing in it has.
        focus: true
        Keys.onReturnPressed: (event) => panel.startByKey(event)
        Keys.onEnterPressed: (event) => panel.startByKey(event)

        RowLayout {
            id: toolbar
            width: parent.width
            height: 36
            spacing: 6

            Item {
                objectName: "recordingDragHandle"
                Layout.preferredWidth: 14
                Layout.fillHeight: true
                Glyph { anchors.centerIn: parent; glyph: "\uE76F"; size: 14; color: Theme.faint }
                HoverHandler { cursorShape: Qt.SizeAllCursor } // the grip says the panel moves; panelDrag moves it
                Accessible.ignored: true
            }
            ChoiceGroup {
                visible: panel.ready
                spacing: 2
                RecordingButton {
                    objectName: "recordingArea"
                    text: qsTr("选区")
                    checkable: true
                    checked: !panel.recorder.fullScreen
                    Accessible.role: Accessible.RadioButton
                    autoExclusive: true
                    tip: qsTr("录制原来选择的区域")
                    tipsEnabled: panel.ready
                    onClicked: panel.recorder.fullScreen = false
                }
                RecordingButton {
                    objectName: "recordingFullScreen"
                    text: qsTr("全屏")
                    checkable: true
                    checked: panel.recorder.fullScreen
                    Accessible.role: Accessible.RadioButton
                    autoExclusive: true
                    tip: qsTr("录制选区所在的整个屏幕，包含任务栏")
                    tipsEnabled: panel.ready
                    onClicked: panel.recorder.fullScreen = true
                }
            }
            ChoiceGroup {
                visible: panel.ready
                spacing: 2
                RecordingButton {
                    objectName: "recordingMp4"
                    text: "MP4"
                    checkable: true
                    checked: !panel.gif
                    Accessible.role: Accessible.RadioButton
                    autoExclusive: true
                    Accessible.name: qsTr("MP4 视频")
                    tip: qsTr("MP4 视频（H.264，自动优先使用显卡硬件加速）")
                    tipsEnabled: panel.ready
                    onClicked: panel.recorder.format = Recorder.Mp4
                }
                RecordingButton {
                    objectName: "recordingGif"
                    text: "GIF"
                    checkable: true
                    checked: panel.gif
                    Accessible.role: Accessible.RadioButton
                    autoExclusive: true
                    Accessible.name: qsTr("GIF 动图")
                    tip: qsTr("GIF 动图（不含音频，适合短小操作演示）")
                    tipsEnabled: panel.ready
                    onClicked: panel.recorder.format = Recorder.Gif
                }
            }
            Item {
                Layout.preferredWidth: panel.ready ? 168 : panel.recording || panel.completed ? 152 : 250
                Layout.minimumWidth: panel.ready ? 24 : 60
                Layout.fillWidth: true
                Layout.fillHeight: true
                Row {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    spacing: 8
                    Rectangle {
                        visible: !panel.ready
                        anchors.verticalCenter: parent.verticalCenter
                        width: 6; height: 6; radius: 3
                        color: panel.recorder.stage === Recorder.Failed ? Theme.danger : panel.recorder.stage === Recorder.Done ? Theme.success
                             : panel.recorder.stage === Recorder.Recording ? Theme.danger : Theme.subtext
                        opacity: 1.0
                        SequentialAnimation on opacity {
                            running: panel.visible && panel.recorder.stage === Recorder.Recording
                            loops: Animation.Infinite
                            NumberAnimation { from: 1.0; to: 0.3; duration: 650; easing.type: Easing.InOutSine }
                            NumberAnimation { from: 0.3; to: 1.0; duration: 650; easing.type: Easing.InOutSine }
                        }
                        Accessible.ignored: true
                    }
                    Column {
                        width: parent.width - (panel.ready ? 0 : 14)
                        spacing: 2
                        Text {
                            width: parent.width
                            text: panel.ready ? panel.recorder.dimensions : panel.recording ? panel.recorder.timeText : panel.recorder.status
                            color: panel.recorder.stage === Recorder.Failed ? Theme.danger : Theme.text
                            font.pixelSize: panel.recording ? Theme.fontBody : Theme.fontCaption
                            font.features: { "tnum": 1 }
                            elide: Text.ElideRight
                        }
                        Text {
                            visible: panel.recording || panel.completed
                            width: parent.width
                            text: panel.completed ? qsTr("%1 · %2").arg(panel.recorder.timeText).arg(panel.recorder.sizeText)
                                 : panel.recorder.stage === Recorder.Paused ? qsTr("已暂停 · %1").arg(panel.recorder.sizeText) : panel.recorder.sizeText
                            color: Theme.subtext
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }
                }
            }
            RecordingButton {
                objectName: "recordingSystemAudio"
                visible: panel.ready
                glyph: !panel.gif && panel.recorder.systemAudio ? "\uE767" : "\uE74F"
                enabled: !panel.gif
                checkable: true
                checked: !panel.gif && panel.recorder.systemAudio
                tip: panel.gif ? qsTr("GIF 不含音频") : qsTr("系统声音：%1").arg(panel.recorder.systemAudio ? qsTr("开") : qsTr("关"))
                tipsEnabled: panel.ready
                onClicked: panel.recorder.systemAudio = !panel.recorder.systemAudio
            }
            RecordingButton {
                objectName: "recordingMicrophone"
                visible: panel.ready
                glyph: !panel.gif && panel.recorder.microphone ? "\uE720" : "\uEC54"
                enabled: !panel.gif
                checkable: true
                checked: !panel.gif && panel.recorder.microphone
                tip: panel.gif ? qsTr("GIF 不含音频") : qsTr("麦克风：%1").arg(panel.recorder.microphone ? qsTr("开") : qsTr("关"))
                tipsEnabled: panel.ready
                onClicked: panel.recorder.microphone = !panel.recorder.microphone
            }
            RecordingButton {
                id: optionsButton
                objectName: "recordingOptions"
                visible: panel.ready
                glyph: "\uE713"
                checkable: true
                checked: panel.optionsShown
                tip: qsTr("录屏选项")
                tipsEnabled: panel.ready
                onClicked: panel.optionsShown = !panel.optionsShown
            }
            RecordingButton {
                objectName: "recordingPlay"
                visible: panel.completed && panel.recorder.fileName.length > 0
                enabled: panel.recorder.fileName.length > 0
                text: qsTr("播放")
                glyph: "\uE768"
                onClicked: panel.recorder.play()
            }
            RecordingButton {
                objectName: "recordingReveal"
                visible: panel.completed && panel.recorder.fileName.length > 0
                enabled: panel.recorder.fileName.length > 0
                glyph: "\uE838"
                tip: qsTr("打开文件夹")
                tipsEnabled: panel.completed
                onClicked: panel.recorder.reveal()
            }
            RecordingButton {
                objectName: "recordingCopy"
                visible: panel.completed && panel.recorder.fileName.length > 0
                enabled: panel.recorder.fileName.length > 0
                text: qsTr("复制文件")
                glyph: "\uE8C8"
                highlighted: true
                onClicked: panel.recorder.copy()
            }
            RecordingButton {
                objectName: "recordingPause"
                visible: panel.recording
                Layout.preferredWidth: Math.max(captionMetrics.advanceWidth(qsTr("暂停")), captionMetrics.advanceWidth(qsTr("继续"))) + 42
                text: panel.recorder.stage === Recorder.Paused ? qsTr("继续") : qsTr("暂停")
                glyph: panel.recorder.stage === Recorder.Paused ? "\uE768" : "\uE769"
                onClicked: panel.recorder.pause()
            }
            RecordingButton {
                objectName: "recordingAgain"
                visible: panel.completed
                text: panel.recorder.stage === Recorder.Done ? qsTr("再录一段") : qsTr("重新设置")
                onClicked: {
                    const failed = panel.recorder.stage === Recorder.Failed
                    panel.recorder.again()
                    if (failed) panel.optionsShown = true
                }
            }
            RecordingButton {
                objectName: "recordingDraw"
                visible: panel.recording && panel.recorder.canDraw
                iconName: "pencil-simple"
                tip: qsTr("在屏幕上画（画笔、箭头、文字等都会录进视频）；Esc 或右键把鼠标还给屏幕，再点一次结束")
                tipsEnabled: panel.recording
                onClicked: panel.recorder.draw()
            }
            RecordingButton {
                objectName: "recordingDiscard"
                visible: panel.recording
                iconName: "trash"
                tip: qsTr("放弃本次录制（不保存）")
                tipsEnabled: panel.recording
                onClicked: panel.recorder.discard()
            }
            RecordingButton {
                objectName: "recordingStart"
                visible: !panel.completed
                enabled: panel.recorder.stage !== Recorder.Saving
                highlighted: true
                text: panel.ready ? qsTr("开始录制") : panel.recorder.stage === Recorder.Counting ? qsTr("立即开始")
                    : panel.recorder.stage === Recorder.Saving ? qsTr("保存中…") : qsTr("停止并保存")
                iconName: panel.ready || panel.recorder.stage === Recorder.Counting ? "record" : "stop"
                tip: qsTr("按 Enter 开始；可点此按钮或在托盘“截图 › 停止录屏”结束。控制条不会录入视频。")
                tipsEnabled: panel.ready
                onClicked: {
                    if (panel.ready) panel.recorder.start()
                    else if (panel.recorder.stage === Recorder.Counting) panel.recorder.skipCountdown()
                    else panel.recorder.finish()
                }
            }
            RecordingButton {
                objectName: "recordingClose"
                visible: panel.ready || panel.completed || panel.recorder.stage === Recorder.Counting
                glyph: "\uE711"
                tip: panel.completed ? qsTr("关闭") : qsTr("取消")
                tipsEnabled: panel.ready || panel.completed
                onClicked: panel.recorder.close()
            }
        }
        Loader {
            id: optionsLoader
            objectName: "recordingOptionsLoader"
            active: panel.ready && panel.optionsShown
            width: parent.width
            height: active && status === Loader.Ready && item ? Math.min(item.implicitHeight, panel.maximumOptionsHeight) : 0
            sourceComponent: Flickable {
                id: optionsViewport
                objectName: "recordingOptionsViewport"
                readonly property int sectionGap: 8
                readonly property real separatorHeight: Theme.edge(Screen.devicePixelRatio)
                implicitHeight: options.y + options.implicitHeight
                contentWidth: width
                contentHeight: implicitHeight
                clip: contentHeight > height
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                Connections {
                    target: panel
                    function onActiveFocusItemChanged() {
                        const item = panel.activeFocusItem
                        if (!item) return
                        let ancestor = item.parent
                        while (ancestor && ancestor !== options) ancestor = ancestor.parent
                        if (!ancestor) return
                        const top = item.mapToItem(optionsViewport.contentItem, 0, 0).y
                        if (top < optionsViewport.contentY) optionsViewport.contentY = top
                        else if (top + item.height > optionsViewport.contentY + optionsViewport.height)
                            optionsViewport.contentY = Math.min(optionsViewport.contentHeight - optionsViewport.height,
                                                                top + item.height - optionsViewport.height)
                    }
                }
                Hook { // the style's separator
                    objectName: "recordingOptionsDivider"
                    y: optionsViewport.sectionGap
                    width: parent.width
                    height: optionsViewport.separatorHeight
                    part: Theme.separator
                    orientation: Qt.Horizontal
                    dpr: Screen.devicePixelRatio
                }
                RecordingOptions {
                    id: options
                    objectName: "recordingOptionsContent"
                    y: 2 * optionsViewport.sectionGap + optionsViewport.separatorHeight
                    width: parent.width - (optionsViewport.clip ? 12 : 0)
                    recorder: panel.recorder
                }
            }
        }
        Text {
            visible: panel.completed && panel.recorder.fileName.length > 0
            topPadding: 10
            width: parent.width
            text: panel.recorder.fileName
            color: Theme.subtext
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideMiddle
        }
        Text {
            objectName: "recordingAdvice"
            visible: panel.recorder.stage === Recorder.Done && panel.recorder.advice.length > 0
            topPadding: 6
            width: parent.width
            text: panel.recorder.advice
            color: Theme.caution
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        Text {
            visible: panel.recording && panel.recorder.keys === Recorder.KeysAll
            topPadding: 8
            width: parent.width
            text: qsTr("正在显示全部按键；输入密码前请暂停。")
            color: Theme.caution
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
        }
        Flickable {
            id: errorViewport
            visible: panel.recorder.error.length > 0
            width: parent.width
            height: visible ? Math.min(errorText.implicitHeight + 12, 160, Screen.desktopAvailableHeight / 3) : 0
            contentWidth: width
            contentHeight: errorText.implicitHeight + 12
            clip: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            TextEdit {
                id: errorText
                y: 12
                width: parent.width - 12
                text: panel.recorder.error
                color: Theme.danger
                font.pixelSize: Theme.fontCaption
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
            }
        }
    }
    // A few choices side by side, one of them on (radio buttons): the style's
    // segmented part is drawn behind them, the buttons (RecordingButton, checkable,
    // autoExclusive) only draw their words. As in RecordingOptions.
    component ChoiceGroup: Item {
        id: choices

        default property alias content: strip.data
        property alias spacing: strip.spacing
        readonly property bool isChoiceGroup: true
        readonly property Item hook: track
        // The buttons that take room now, in order.
        readonly property var items: {
            const list = []
            const kids = strip.children
            for (let i = 0; i < kids.length; ++i) {
                if (kids[i].visible && kids[i].width > 0)
                    list.push(kids[i])
            }
            return list
        }

        function indexOf(item: Item): int { return items.indexOf(item) }

        implicitWidth: strip.implicitWidth
        implicitHeight: strip.implicitHeight

        Hook {
            id: track
            anchors.fill: parent
            part: Theme.segmented
            count: choices.items.length
            currentIndex: choices.items.findIndex(item => item.checked)
            hoveredIndex: choices.items.findIndex(item => item.hovered)
            pressedIndex: choices.items.findIndex(item => item.down)
            segments: choices.items.map(item => ({ x: item.x, width: item.width }))
            role: "switch"
            dpr: Screen.devicePixelRatio
        }
        Row {
            id: strip
            spacing: 2
        }
    }

    WindowEdge {
        id: windowEdge
        fill: Theme.background
        // Square, the panel has no shadow and no edge of DWM's (Recorder.cpp: panelShadowReach).
        nativeEdge: SystemTheme.nativeWindowBorder && SystemTheme.roundedCorners
    }
}
