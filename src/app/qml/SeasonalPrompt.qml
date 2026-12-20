pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// Floating prompt shown above the search box the first time the user opens
// Win顺 during a Christmas or Spring Festival window, inviting them to switch
// to the full warm holiday UI theme (automatically restored after the holiday).
// Never steals keyboard focus from the search input box.
Item {
    id: host

    required property Launcher launcher
    required property Window anchorWindow

    readonly property bool shouldShow: launcher.seasonalPromptPending
        && Theme.seasonalActive
        && !Theme.seasonalFullTheme
        && anchorWindow !== null
        && anchorWindow.visible
        && !launcher.closing
        && !launcher.panel

    onShouldShowChanged: {
        if (shouldShow) {
            popupLoader.active = true
            if (popupLoader.item)
                popupLoader.item.openAbove()
        } else {
            if (popupLoader.item)
                popupLoader.item.close()
            // Free the popup Window and its D3D11 surface once answered or out of season.
            if (!launcher.seasonalPromptPending || !Theme.seasonalActive || Theme.seasonalFullTheme)
                popupLoader.active = false
        }
    }

    Connections {
        target: host.anchorWindow
        function onXChanged() { if (popupLoader.item && host.shouldShow) popupLoader.item.place() }
        function onYChanged() { if (popupLoader.item && host.shouldShow) popupLoader.item.place() }
        function onWidthChanged() { if (popupLoader.item && host.shouldShow) popupLoader.item.place() }
        function onVisibleChanged() {
            if (!host.anchorWindow?.visible && popupLoader.item)
                popupLoader.item.close()
        }
    }

    Loader {
        id: popupLoader
        active: false
        sourceComponent: Item {
            id: wrapper

            Component.onCompleted: if (host.shouldShow) openAbove()

            function place() {
                if (!host.anchorWindow)
                    return
                row.forceLayout()
                const w = Math.min(host.anchorWindow.width - 16, Math.max(380, Math.ceil(row.implicitWidth) + 32))
                const h = Math.max(46, Math.ceil(row.implicitHeight) + 18)
                popup.width = w
                popup.height = h
                const anchorX = host.anchorWindow.x
                const anchorY = host.anchorWindow.y
                const anchorW = host.anchorWindow.width
                const area = host.launcher.screenArea(Qt.point(anchorX + anchorW / 2, anchorY))
                let px = Math.round(anchorX + (anchorW - w) / 2)
                if (area.width > 0)
                    px = Math.max(area.x + 8, Math.min(px, area.x + area.width - w - 8))
                let py = anchorY - h - 10
                if (area.height > 0 && py < area.y + 6)
                    py = anchorY + host.anchorWindow.height + 10
                popup.x = px
                popup.y = py
            }

            function openAbove() {
                place()
                if (!popup.visible) {
                    host.launcher.prepareMenuWindow(popup)
                    reveal.show()
                }
                Qt.callLater(wrapper.place)
            }

            function close() {
                if (popup.visible)
                    popup.hide()
            }

            Window {
                id: popup
                objectName: "seasonalThemePrompt"
                transientParent: host.anchorWindow
                flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
                color: Theme.seasonalPromptBg
                readonly property real dpr: Screen.devicePixelRatio

                PopupReveal {
                    id: reveal
                    window: popup
                }

                Rectangle {
                    anchors.fill: parent
                    clip: true
                    color: Theme.seasonalPromptBg
                    border.width: SystemTheme.nativeWindowBorder ? 0 : Theme.edge(popup.dpr)
                    border.color: Theme.seasonalPromptBorder

                    // Soft feathered holiday corner accent tucked behind the right edge.
                    Image {
                        visible: Theme.seasonalActive
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.topMargin: -4
                        anchors.rightMargin: -6
                        height: parent.height + 16
                        width: Math.round(height * 560 / 340)
                        readonly property string cornerKey: Theme.seasonalHoliday === "spring"
                            ? (Theme.dark ? "bg-spring-dark-tr.png" : "bg-spring-light-tr.png")
                            : (Theme.dark ? "bg-christmas-dark-tr.png" : "bg-christmas-light-tr.png")
                        source: visible ? ("qrc:/branding/" + cornerKey) : ""
                        sourceSize.width: Math.max(1, Math.round(width * popup.dpr))
                        sourceSize.height: Math.max(1, Math.round(height * popup.dpr))
                        fillMode: Image.PreserveAspectFit
                        horizontalAlignment: Image.AlignRight
                        verticalAlignment: Image.AlignTop
                        asynchronous: true
                        smooth: true
                        opacity: Theme.dark ? 0.34 : 0.28
                        Accessible.ignored: true
                    }

                    Row {
                        id: row
                        anchors.centerIn: parent
                        spacing: 10

                        Image {
                            width: 26
                            height: 26
                            anchors.verticalCenter: parent.verticalCenter
                            source: Theme.seasonalActive ? Theme.logoSource : ""
                            sourceSize.width: Math.max(1, Math.round(width * popup.dpr))
                            sourceSize.height: Math.max(1, Math.round(height * popup.dpr))
                            asynchronous: true
                            smooth: true
                            Accessible.ignored: true
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: Theme.seasonalHoliday === "spring"
                                  ? qsTr("新春快乐！是否切换到完整的春节瑞金主题？")
                                  : qsTr("圣诞快乐！是否切换到完整的圣诞暖冬主题？")
                            color: Theme.seasonalPromptText
                            font.pixelSize: Theme.uiBody
                            font.weight: Font.Medium
                            textFormat: Text.PlainText
                        }

                        Rectangle {
                            id: acceptBtn
                            objectName: "seasonalPromptAccept"
                            anchors.verticalCenter: parent.verticalCenter
                            width: acceptLabel.implicitWidth + 20
                            height: 28
                            radius: Theme.controlRadius
                            color: acceptArea.containsMouse ? Theme.seasonalPromptButtonHover : Theme.seasonalPromptButton

                            Text {
                                id: acceptLabel
                                anchors.centerIn: parent
                                text: qsTr("切换主题")
                                color: Theme.accentText
                                font.pixelSize: Theme.uiCaption
                                font.weight: Font.Bold
                                textFormat: Text.PlainText
                            }
                            MouseArea {
                                id: acceptArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: host.launcher.acceptSeasonalFullTheme()
                            }
                        }

                        Rectangle {
                            id: dismissBtn
                            objectName: "seasonalPromptDismiss"
                            anchors.verticalCenter: parent.verticalCenter
                            width: dismissLabel.implicitWidth + 14
                            height: 28
                            radius: Theme.controlRadius
                            color: dismissArea.containsMouse ? Theme.seasonalPromptGhostHover : "transparent"

                            Text {
                                id: dismissLabel
                                anchors.centerIn: parent
                                text: qsTr("暂不")
                                color: Theme.seasonalPromptSubtext
                                font.pixelSize: Theme.uiCaption
                                textFormat: Text.PlainText
                            }
                            MouseArea {
                                id: dismissArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: host.launcher.dismissSeasonalPrompt()
                            }
                        }
                    }
                }
            }
        }
    }
}
