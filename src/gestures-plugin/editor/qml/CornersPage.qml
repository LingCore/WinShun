pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// The monitor's corners and edges: a drawing of a monitor with a spot at each
// corner and in the middle of each side, each a button that shows what it
// does (or that it is not set) and opens the picker. The column its section
// reads (see SettingsSection.qml).
Column {
    id: page

    required property GestureEditor editor
    required property ActionPicker picker
    property real dpr: Screen.devicePixelRatio
    property Flickable flick: null

    readonly property int currentPage: -1
    readonly property int currentTab: 0

    // The spots: the rule's trigger, where it stands (0 start, 1 middle, 2 end) across and down, and what hovering says.
    readonly property var spots: [
        { on: "corner:tl", cx: 0, cy: 0, tip: qsTr("左上角：把鼠标推到这个角，停一下") },
        { on: "edge:top", cx: 1, cy: 0, tip: qsTr("上边：在这条边上来回蹭几下") },
        { on: "corner:tr", cx: 2, cy: 0, tip: qsTr("右上角：把鼠标推到这个角，停一下") },
        { on: "edge:left", cx: 0, cy: 1, tip: qsTr("左边：在这条边上来回蹭几下") },
        { on: "edge:right", cx: 2, cy: 1, tip: qsTr("右边：在这条边上来回蹭几下") },
        { on: "corner:bl", cx: 0, cy: 2, tip: qsTr("左下角：把鼠标推到这个角，停一下") },
        { on: "edge:bottom", cx: 1, cy: 2, tip: qsTr("下边：在这条边上来回蹭几下") },
        { on: "corner:br", cx: 2, cy: 2, tip: qsTr("右下角：把鼠标推到这个角，停一下") }
    ]

    width: parent ? parent.width : 0
    spacing: 20

    SettingsSection {
        width: parent.width
        title: qsTr("屏幕的角和边")
        glyph: "ph:monitor"
        note: qsTr("把鼠标推到屏幕角落停一下，或在屏幕边上来回蹭几下，就做设好的事。只在屏幕的外边缘有效（两块屏幕相接的地方不算）")

        Item {
            id: diagram
            width: parent.width
            height: monitor.height + 48

            Rectangle { // the monitor
                id: monitor
                readonly property real spotWidth: Math.min(180, Math.floor((width - 24 - 24) / 3))
                readonly property real spotHeight: 36
                anchors.horizontalCenter: parent.horizontalCenter
                y: 24
                width: Math.min(parent.width - 48, 580)
                height: Math.round(width * 0.58)
                radius: Theme.controlRadius
                color: Theme.page

                Hook {
                    anchors.fill: parent
                    part: Theme.cardPart
                    corner: Theme.controlRadius
                    extra: ({ inset: true })
                    dpr: page.dpr
                }

                Column {
                    anchors.centerIn: parent
                    spacing: 6

                    Glyph {
                        anchors.horizontalCenter: parent.horizontalCenter
                        glyph: "ph:monitor"
                        size: 40
                        color: Theme.faint
                    }
                }

                Repeater {
                    model: page.spots

                    delegate: Item {
                        id: spot

                        required property var modelData
                        readonly property var info: {
                            page.editor.revision
                            return page.editor.slot(modelData.on, "")
                        }

                        x: modelData.cx === 0 ? 12 : modelData.cx === 1 ? Math.round((monitor.width - width) / 2) : monitor.width - width - 12
                        y: modelData.cy === 0 ? 12 : modelData.cy === 1 ? Math.round((monitor.height - height) / 2) : monitor.height - height - 12
                        width: monitor.spotWidth
                        height: monitor.spotHeight

                        ActionButton {
                            id: button
                            objectName: "spotButton"
                            anchors.fill: parent
                            dpr: page.dpr
                            compact: true
                            trailingSpace: spot.info.has ? 24 : 0
                            open: page.picker.open && page.picker.anchor === button
                            unset: !spot.info.has
                            invalid: spot.info.kind === "invalid"
                            icon: spot.info.icon
                            text: !spot.info.has ? qsTr("未设置") : spot.info.name.length > 0 ? spot.info.name : spot.info.title
                            onClicked: page.picker.ask(button, spot.info,
                                (kind, value, name) => page.editor.setSlot(spot.modelData.on, "", kind, value, name), null,
                                (name) => page.editor.setSlotName(spot.modelData.on, "", name))
                        }
                        Item { // clear: on a spot that is set, while the pointer is on it
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            width: 24
                            height: 24
                            visible: spot.info.has && (button.hovered || clearArea.containsMouse)

                            Hook {
                                id: clearPart
                                anchors.fill: parent
                                part: Theme.keySurface
                                hovered: clearArea.containsMouse
                                pressed: clearArea.pressed
                                flat: true
                                corner: Theme.smallControlRadius
                                role: "toolbar"
                                dpr: page.dpr
                            }
                            Glyph {
                                anchors.centerIn: parent
                                anchors.verticalCenterOffset: clearPart.out("contentOffsetY", 0)
                                glyph: "ph:x"
                                size: 14
                                color: clearArea.containsMouse ? Theme.text : Theme.subtext
                            }
                            MouseArea {
                                id: clearArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.editor.clearSlot(spot.modelData.on, "")
                            }
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("清除")
                        }
                        HoverTip {
                            target: button.hovered ? button : null
                            text: spot.modelData.tip
                            dpr: page.dpr
                            maxWidth: 320
                        }
                    }
                }
            }
        }

        SettingRow { // GitHub #651
            title: qsTr("角落停留多久才触发")
            description: qsTr("鼠标推到角落后要停留这么久才做事，防止手滑碰到（默认 0.15 秒）")

            Row {
                spacing: 6

                Repeater {
                    model: [150, 300, 500, 800]
                    delegate: FlatButton {
                        required property int modelData
                        objectName: "cornerDelayPreset_" + modelData
                        dpr: page.dpr
                        implicitHeight: 28
                        fontSize: Theme.fontCaption
                        highlighted: page.editor.cornerDelay === modelData
                        text: qsTr("%1 秒").arg(modelData / 1000)
                        onClicked: page.editor.cornerDelay = modelData
                    }
                }
                Row {
                    spacing: 2
                    FlatButton {
                        objectName: "cornerDelayMinus"
                        dpr: page.dpr
                        implicitWidth: 28
                        implicitHeight: 28
                        glyph: "ph:minus"
                        glyphSize: 13
                        enabled: page.editor.cornerDelay > 100
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("缩短停留时间")
                        onClicked: page.editor.cornerDelay = page.editor.cornerDelay - 50
                    }
                    Item {
                        width: 56
                        height: 28
                        Text {
                            anchors.centerIn: parent
                            text: qsTr("%1 秒").arg(page.editor.cornerDelay / 1000)
                            color: Theme.text
                            font.pixelSize: Theme.fontCaption
                            font.weight: Theme.fontStrong
                        }
                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.NoButton
                            onWheel: (wheel) => {
                                const delta = wheel.angleDelta.y > 0 ? 50 : wheel.angleDelta.y < 0 ? -50 : 0
                                if (delta !== 0)
                                    page.editor.cornerDelay = page.editor.cornerDelay + delta
                                wheel.accepted = true
                            }
                        }
                    }
                    FlatButton {
                        objectName: "cornerDelayPlus"
                        dpr: page.dpr
                        implicitWidth: 28
                        implicitHeight: 28
                        glyph: "ph:plus"
                        glyphSize: 13
                        enabled: page.editor.cornerDelay < 2000
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("延长停留时间")
                        onClicked: page.editor.cornerDelay = page.editor.cornerDelay + 50
                    }
                }
            }
        }
    }

    // The wheel with the pointer pushed against a side (GitHub #570): a row for each side and way.
    SettingsSection {
        width: parent.width
        title: qsTr("贴着屏幕边滚滚轮")
        glyph: "ph:mouse-scroll"
        note: qsTr("把鼠标推到屏幕边上顶住，再滚滚轮：滚一格做一次，比如左边调音量、右边调亮度。顶住的时候那条边上会亮起一小段，表示这里的滚轮归手势；离开边缘，滚轮照常滚页面")

        Repeater {
            model: [
                { on: "edgewheel:left:up", title: qsTr("左边 · 向上滚") },
                { on: "edgewheel:left:down", title: qsTr("左边 · 向下滚") },
                { on: "edgewheel:right:up", title: qsTr("右边 · 向上滚") },
                { on: "edgewheel:right:down", title: qsTr("右边 · 向下滚") },
                { on: "edgewheel:top:up", title: qsTr("上边 · 向上滚") },
                { on: "edgewheel:top:down", title: qsTr("上边 · 向下滚") },
                { on: "edgewheel:bottom:up", title: qsTr("下边 · 向上滚") },
                { on: "edgewheel:bottom:down", title: qsTr("下边 · 向下滚") }
            ]

            delegate: SlotRow {
                required property var modelData

                editor: page.editor
                picker: page.picker
                trigger: modelData.on
                title: modelData.title
                dpr: page.dpr
            }
        }
    }
}
