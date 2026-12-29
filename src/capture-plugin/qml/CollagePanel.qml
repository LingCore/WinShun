pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import WinShun

// 拼图 (GitHub #802, CaptureCollage): the pictures sent here (加入拼图 in a
// capture, the editing window, a pin's or the 晾衣绳's menu; dropped in or
// pasted) in a list to be put in order, the whole as it will come out, and
// how they go: down or across, lined up by which edge, the space between and
// round them, on what. 复制, 保存 and the rest make it one picture; the window
// stays to make another. An ordinary window: another program's goes over it,
// so it is not in the way of the next capture. Closed, the pictures go.
Window {
    id: window

    required property CaptureCollage collage
    required property WindowFrame frame

    // One Screen attached object for the whole window (GitHub #111; docs/pitfalls.md).
    readonly property real dpr: Screen.devicePixelRatio
    readonly property bool hasPictures: collage.count > 0
    readonly property bool canOutput: hasPictures && !collage.tooLarge
    readonly property bool down: collage.direction === CaptureCollage.Down
    property string notice: ""
    property bool noticeFailed: false

    readonly property int padding: 16
    readonly property int listWidth: 216
    readonly property int optionsWidth: Math.ceil(Math.max(240, directionTabs.implicitWidth, alignTabs.implicitWidth,
                                                           gapSlider.implicitWidth))
    width: 940
    height: 640
    // The three columns, or the buttons with room for "拼成 1920 × 3240 像素" before them.
    minimumWidth: Math.ceil(Math.max(listWidth + optionsWidth + 260 + 2 * padding + 32,
                                     buttons.implicitWidth + 2 * padding + 16 + 160))
    minimumHeight: 480
    color: Theme.backdrop && SystemTheme.materials && window.active ? "transparent" : Theme.page
    title: qsTr("拼图") // shown as "拼图 - Win顺"
    flags: Qt.Window | Qt.FramelessWindowHint // the title bar is ours (see WindowFrame)

    Timer {
        id: noticeTimer
        onTriggered: window.notice = ""
    }
    Connections {
        target: window.collage
        function onNoticed(text: string, failed: bool) {
            window.notice = text
            window.noticeFailed = failed
            noticeTimer.interval = failed ? 5000 : 2500 // what went wrong takes longer to read
            noticeTimer.restart()
        }
    }

    // Ctrl+V a picture in, Ctrl+C and Ctrl+S out, wherever the focus is.
    Item {
        id: keys
        anchors.fill: parent
        focus: true
        Keys.onPressed: (event) => {
            if (!(event.modifiers & Qt.ControlModifier) || (event.modifiers & (Qt.AltModifier | Qt.ShiftModifier)))
                return
            if (event.key === Qt.Key_V)
                window.collage.paste()
            else if (event.key === Qt.Key_C && window.canOutput)
                window.collage.copy()
            else if (event.key === Qt.Key_S && window.canOutput)
                window.collage.save(!window.collage.saveDirect)
            else
                return
            event.accepted = true
        }
    }

    DropArea {
        id: dropArea
        anchors.fill: parent
        onEntered: (drag) => drag.accepted = drag.hasUrls
        onDropped: (drop) => {
            if (!drop.hasUrls)
                return
            window.collage.drop(drop.urls)
            drop.accept(Qt.CopyAction)
        }
    }

    TitleBar {
        id: titleBar
        z: 1
        width: parent.width
        frame: window.frame
        title: window.title + " - " + Qt.application.displayName
    }

    RowLayout {
        id: content
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.leftMargin: window.padding
        anchors.right: parent.right
        anchors.rightMargin: window.padding
        anchors.bottom: footer.top
        spacing: 16

        // ---- the pictures, in their order ----------------------------------------------------

        ColumnLayout {
            objectName: "collagePictures"
            Layout.preferredWidth: window.listWidth
            Layout.fillWidth: false
            Layout.fillHeight: true
            spacing: 6

            Caption {
                Layout.fillWidth: true
                text: window.hasPictures ? qsTr("%1 张，拖动缩略图排序").arg(window.collage.count) : qsTr("图片")
                wrapMode: Text.Wrap
            }
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Flickable {
                    id: listView
                    objectName: "collageList"
                    anchors.fill: parent
                    anchors.rightMargin: scrollBar.visible ? 10 : 0
                    clip: true
                    contentWidth: width
                    contentHeight: rows.height
                    boundsBehavior: Flickable.StopAtBounds
                    acceptedButtons: Qt.NoButton // DragHandler reorders pictures. Keep wheel scrolling enabled.

                    Item {
                        id: rows
                        width: listView.width
                        height: Math.max(0, window.collage.count * step - 6)

                        readonly property int rowHeight: 64
                        readonly property int step: rowHeight + 6
                        // The one being dragged, where it would go, and where it is now (its top, in here).
                        property int dragFrom: -1
                        property int dragTo: -1
                        property real dragY: 0
                        // Where the `index`-th stands while one is dragged: the others make room.
                        function slot(index: int): int {
                            if (dragFrom < 0 || index === dragFrom)
                                return index
                            if (index > dragFrom && index <= dragTo)
                                return index - 1
                            if (index < dragFrom && index >= dragTo)
                                return index + 1
                            return index
                        }

                        // A picture in the list: its small picture, which it is, how large;
                        // dragged, it moves to where it is let go.
                        Repeater {
                            model: window.collage
                            delegate: Item {
                                id: row
                                required property int index
                                required property var thumbnail
                                required property string pixels
                                readonly property bool dragged: rows.dragFrom === index

                                width: rows.width
                                height: rows.rowHeight
                                y: dragged ? rows.dragY : rows.slot(index) * rows.step
                                z: dragged ? 2 : 1
                                Accessible.role: Accessible.ListItem
                                Accessible.name: qsTr("第 %1 张，%2 像素").arg(index + 1).arg(pixels)

                                Behavior on y {
                                    enabled: !row.dragged && SystemTheme.animations
                                    NumberAnimation { duration: 140; easing.type: Easing.OutCubic }
                                }

                                Rectangle {
                                    anchors.fill: parent
                                    radius: Theme.controlRadius
                                    color: row.dragged ? Theme.card : rowHover.hovered ? Theme.hover : "transparent"
                                    border.width: row.dragged ? Theme.edge(window.dpr) : 0
                                    border.color: Theme.cardBorder
                                }
                                PictureView {
                                    id: picture
                                    x: 6
                                    width: height
                                    height: parent.height - 12
                                    anchors.verticalCenter: parent.verticalCenter
                                    image: row.thumbnail
                                    edge: Theme.controlBorder
                                    checker: Theme.checker
                                    checkerAlt: Theme.checkerAlt
                                }
                                Column {
                                    anchors.left: picture.right
                                    anchors.leftMargin: 8
                                    anchors.right: remove.left
                                    anchors.rightMargin: 4
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2
                                    Text {
                                        width: parent.width
                                        text: qsTr("第 %1 张").arg(row.index + 1)
                                        color: Theme.text
                                        font.pixelSize: Theme.uiBody
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        width: parent.width
                                        text: row.pixels
                                        color: Theme.subtext
                                        font.pixelSize: Theme.uiCaption
                                        elide: Text.ElideRight
                                    }
                                }
                                FlatButton {
                                    id: remove
                                    objectName: "collageRemove"
                                    anchors.right: parent.right
                                    anchors.rightMargin: 4
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 28
                                    height: 28
                                    dpr: window.dpr
                                    flat: true
                                    opacity: (rowHover.hovered || remove.activeFocus) && !row.dragged ? 1 : 0
                                    glyph: "ph:x"
                                    Accessible.name: qsTr("去掉第 %1 张").arg(row.index + 1)
                                    onClicked: window.collage.remove(row.index)
                                }
                                HoverHandler { id: rowHover }
                                DragHandler {
                                    target: null
                                    xAxis.enabled: false
                                    cursorShape: Qt.ClosedHandCursor
                                    onActiveChanged: {
                                        if (active) {
                                            rows.dragFrom = row.index
                                            rows.dragTo = row.index
                                            rows.dragY = row.index * rows.step
                                            return
                                        }
                                        const from = rows.dragFrom
                                        const to = rows.dragTo
                                        rows.dragFrom = -1
                                        rows.dragTo = -1
                                        window.collage.move(from, to)
                                    }
                                    onTranslationChanged: {
                                        if (!active)
                                            return
                                        const last = (window.collage.count - 1) * rows.step
                                        rows.dragY = Math.max(0, Math.min(last, row.index * rows.step + translation.y))
                                        rows.dragTo = Math.round(rows.dragY / rows.step)
                                    }
                                }
                            }
                        }
                    }
                }
                ListWheelScroll {
                    view: listView
                    animate: SystemTheme.animations
                }
                ListScrollBar {
                    id: scrollBar
                    dpr: window.dpr
                    flickable: listView
                    visible: listView.contentHeight > listView.height
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                }
            }
            FlatButton {
                objectName: "collagePaste"
                Layout.fillWidth: true
                dpr: window.dpr
                glyph: "ph:clipboard"
                text: qsTr("粘贴图片")
                Accessible.description: qsTr("把剪贴板里的图片加进来（Ctrl+V）")
                onClicked: window.collage.paste()
            }
        }

        // ---- the whole, smaller ----------------------------------------------------------------

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 260
            color: Theme.card
            border.color: Theme.cardBorder
            border.width: Theme.edge(window.dpr)
            radius: Theme.cardRadius

            id: previewCard

            PictureView {
                objectName: "collagePreview"
                anchors.fill: parent
                anchors.margins: 12
                visible: window.canOutput
                image: window.collage.preview
                edge: Theme.controlBorder // where it ends, on a card of much its colour
                checker: Theme.checker // where 透明 leaves it clear
                checkerAlt: Theme.checkerAlt
            }
            Column { // nothing yet: how pictures get here
                anchors.centerIn: parent
                width: parent.width - 48
                visible: !window.hasPictures
                spacing: 12
                Glyph {
                    anchors.horizontalCenter: parent.horizontalCenter
                    iconName: "images"
                    size: 32
                    color: Theme.subtext
                }
                Text {
                    objectName: "collageEmpty"
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: (window.collage.keyText.length > 0
                           ? qsTr("截图时按 %1 或点工具条上的“加入拼图”，把截图加进来").arg(window.collage.keyText)
                           : qsTr("截图时点工具条上的“加入拼图”，把截图加进来"))
                          + "\n" + qsTr("贴图、晾衣绳的右键菜单里也有；还可以把图片拖到这里，或按 Ctrl+V 粘贴")
                    color: Theme.subtext
                    font.pixelSize: Theme.uiBody
                    lineHeight: 1.3
                }
            }
            Column { // too long to make: why, where the picture would be
                anchors.centerIn: parent
                width: parent.width - 48
                visible: window.collage.tooLarge
                spacing: 12
                Glyph {
                    anchors.horizontalCenter: parent.horizontalCenter
                    iconName: "warning"
                    size: 32
                    color: Theme.danger
                }
                Text {
                    objectName: "collageTooLong"
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: qsTr("太长了，拼不出来：去掉几张或换个方向")
                    color: Theme.danger
                    font.pixelSize: Theme.uiBody
                    lineHeight: 1.3
                }
            }
            // What was just done or could not be, over the picture's foot for a while.
            Rectangle {
                objectName: "collageNotice"
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 12
                width: Math.min(noticeGlyph.width + 6 + noticeText.implicitWidth, parent.width - 48) + 24
                height: Math.max(noticeGlyph.height, noticeText.height) + 16
                visible: window.notice.length > 0
                radius: Theme.menuRadius
                color: Theme.menuBackground
                border.width: Theme.edge(window.dpr)
                border.color: Theme.menuEdge

                Glyph {
                    id: noticeGlyph
                    x: 12
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: window.noticeFailed ? "warning" : "check"
                    size: 16
                    color: window.noticeFailed ? Theme.danger : Theme.success
                }
                Text {
                    id: noticeText
                    anchors.left: noticeGlyph.right
                    anchors.leftMargin: 6
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: window.notice
                    color: Theme.text
                    font.pixelSize: Theme.uiBody
                    wrapMode: Text.Wrap
                }
            }
        }

        // ---- how they go -----------------------------------------------------------------------

        ColumnLayout {
            Layout.preferredWidth: window.optionsWidth
            Layout.fillWidth: false
            Layout.fillHeight: true
            spacing: 6

            Caption { text: qsTr("排列") }
            ScopeTabs {
                id: directionTabs
                objectName: "collageDirection"
                labels: [qsTr("竖着排"), qsTr("横着排")]
                current: window.collage.direction
                onActivated: (index) => window.collage.direction = index
            }
            Caption {
                Layout.topMargin: 10
                text: qsTr("对齐")
            }
            ScopeTabs {
                id: alignTabs
                objectName: "collageAlign"
                labels: window.down ? [qsTr("靠左"), qsTr("居中"), qsTr("靠右")] : [qsTr("靠上"), qsTr("居中"), qsTr("靠下")]
                current: window.collage.align
                onActivated: (index) => window.collage.align = index
            }
            Caption {
                Layout.topMargin: 10
                text: qsTr("图片之间")
            }
            SettingSlider {
                id: gapSlider
                objectName: "collageGap"
                Layout.fillWidth: true
                dpr: window.dpr
                editable: true
                unit: qsTr("像素")
                label: qsTr("图片之间的距离")
                from: 0
                to: window.collage.maxSpace
                value: window.collage.gap
                onPreviewed: (value) => window.collage.gap = value
                onCommitted: (value) => window.collage.gap = value
            }
            Caption {
                Layout.topMargin: 4
                text: qsTr("四周留白")
            }
            SettingSlider {
                objectName: "collageMargin"
                Layout.fillWidth: true
                dpr: window.dpr
                editable: true
                unit: qsTr("像素")
                label: qsTr("四周留白")
                from: 0
                to: window.collage.maxSpace
                value: window.collage.margin
                onPreviewed: (value) => window.collage.margin = value
                onCommitted: (value) => window.collage.margin = value
            }
            Caption {
                Layout.topMargin: 10
                text: qsTr("背景：%1").arg(swatches.names[window.collage.background] ?? "")
            }
            Row {
                id: swatches
                objectName: "collageBackground"
                spacing: 8
                Accessible.role: Accessible.Grouping
                Accessible.name: qsTr("背景")
                readonly property var names: [qsTr("白色"), qsTr("浅灰"), qsTr("黑色"), qsTr("透明")]
                // A background to choose: its colour (a check board for none), a tick on the one chosen.
                Repeater {
                    model: window.collage.backgrounds
                    delegate: Item {
                        id: swatch
                        required property var modelData
                        readonly property bool chosen: window.collage.background === modelData.value

                        width: 32
                        height: 32
                        activeFocusOnTab: true
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: swatches.names[modelData.value] ?? ""
                        Accessible.checked: chosen
                        Keys.onSpacePressed: window.collage.background = swatch.modelData.value

                        Rectangle {
                            id: chip
                            anchors.fill: parent
                            radius: Theme.controlRadius
                            color: swatch.modelData.fill
                            Grid {
                                visible: swatch.modelData.value === CaptureCollage.Clear
                                anchors.fill: parent
                                columns: 4
                                Repeater {
                                    model: 16
                                    Rectangle { // the corner squares rounded as the chip is
                                        required property int index
                                        width: chip.width / 4
                                        height: chip.height / 4
                                        topLeftRadius: index === 0 ? chip.radius : 0
                                        topRightRadius: index === 3 ? chip.radius : 0
                                        bottomLeftRadius: index === 12 ? chip.radius : 0
                                        bottomRightRadius: index === 15 ? chip.radius : 0
                                        color: (Math.floor(index / 4) + index) % 2 ? Theme.checker : Theme.checkerAlt
                                    }
                                }
                            }
                        }
                        Rectangle { // its edge, as every edge is: neutral, one pixel
                            anchors.fill: parent
                            radius: Theme.controlRadius
                            color: "transparent"
                            border.width: Theme.edge(window.dpr)
                            border.color: Theme.controlBorder
                        }
                        Glyph {
                            anchors.centerIn: parent
                            visible: swatch.chosen
                            iconName: "check"
                            size: 16
                            color: swatch.modelData.mark
                        }
                        FocusRing {
                            host: swatch
                            corner: Theme.controlRadius + 3
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: window.collage.background = swatch.modelData.value
                        }
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }
    }

    // ---- what to do with it ---------------------------------------------------------------------

    Item {
        id: footer
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 64

        Text { // how large the whole comes out
            objectName: "collageSize"
            anchors.left: parent.left
            anchors.leftMargin: window.padding
            anchors.right: buttons.left
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            visible: window.canOutput
            text: qsTr("拼成 %1 像素").arg(window.collage.sizeText)
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
            elide: Text.ElideRight
        }
        Row {
            id: buttons
            anchors.right: parent.right
            anchors.rightMargin: window.padding
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8
            FlatButton {
                objectName: "collageEdit"
                dpr: window.dpr
                enabled: window.canOutput
                glyph: "ph:pencil-simple"
                text: qsTr("编辑")
                Accessible.description: qsTr("在编辑窗口里打开拼好的图，加标注、裁剪")
                onClicked: window.collage.edit()
            }
            FlatButton {
                objectName: "collagePin"
                dpr: window.dpr
                enabled: window.canOutput
                glyph: "ph:push-pin"
                text: qsTr("贴图")
                onClicked: window.collage.pin()
            }
            FlatButton {
                objectName: "collageSaveAs"
                dpr: window.dpr
                enabled: window.canOutput
                text: qsTr("另存为…")
                onClicked: window.collage.save(true)
            }
            FlatButton {
                objectName: "collageSave"
                dpr: window.dpr
                enabled: window.canOutput
                glyph: "ph:floppy-disk"
                text: qsTr("保存")
                onClicked: window.collage.save(false)
            }
            FlatButton {
                objectName: "collageCopy"
                dpr: window.dpr
                enabled: window.canOutput
                highlighted: true
                glyph: "ph:check"
                text: qsTr("复制")
                onClicked: window.collage.copy()
            }
        }
    }

    WindowEdge {
        fill: Theme.page
    }

    // ---- its parts --------------------------------------------------------------------------------

    component Caption: Text {
        color: Theme.subtext
        font.pixelSize: Theme.uiCaption
    }
}
