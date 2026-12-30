pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Host-rendered native window for WinShun plugins.
// Inherits all 4 WinShun visual styles, light/dark modes, rounded/square
// corners, UI scale, Mica/Acrylic backdrop, DWM frame, Phosphor icons,
// Alibaba PuHuiTi font, and high-DPI alignment with zero plugin UI SDK.
Window {
    id: window

    required property PluginUiController controller
    required property WindowFrame frame

    // Single Screen attachment for the whole window tree (docs/pitfalls/ui-qml-and-windows.md).
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1
    // First-frame backdrop activation guard (matches SettingsWindow.qml).
    property bool arriving: false
    property string activeNoticeText
    property string activeNoticeTone: "info"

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

    readonly property var footerObj: controller.footer || ({})
    readonly property string footerText: footerObj.text ? String(footerObj.text) : ""
    readonly property string footerTone: footerObj.tone ? String(footerObj.tone) : "muted"
    readonly property var footerActions: asList(footerObj.actions)
    readonly property var toolbarItems: asList(controller.toolbar)
    readonly property bool hasToolbar: toolbarItems.length > 0
    readonly property bool toolbarHasFiller: toolbarItems.some(n => Boolean(n && (n.fill || (n.type === "spacer" && n.size === undefined))))
    readonly property bool hasFooter: !controller.collapsed
                                      && (activeNoticeText.length > 0 || footerText.length > 0 || footerActions.length > 0)

    function toneColor(tone) {
        if (tone === "ok") return Theme.success
        if (tone === "warn") return Theme.caution
        if (tone === "error") return Theme.danger
        if (tone === "info" || tone === "accent") return Theme.accent
        return Theme.subtext
    }

    function toneGlyph(tone) {
        if (tone === "ok") return "ph:check-circle"
        if (tone === "warn") return "ph:warning"
        if (tone === "error") return "ph:warning-circle"
        return "ph:info"
    }

    objectName: "pluginUiWindow_" + controller.pluginId + "_" + controller.windowId
    flags: Qt.Window | Qt.FramelessWindowHint
    title: controller.subtitle.length > 0
           ? controller.title + " · " + controller.subtitle
           : controller.title
    color: Theme.backdrop && SystemTheme.materials && (window.active || window.arriving || SystemTheme.uiStyle === "liquid")
           ? "transparent" : Theme.page

    Timer {
        interval: 1000
        running: window.arriving
        onTriggered: window.arriving = false
    }
    onActiveChanged: if (active) arriving = false

    Timer {
        id: noticeTimer
        onTriggered: window.activeNoticeText = ""
    }
    Connections {
        target: window.controller
        function onNoticeChanged() {
            window.activeNoticeText = window.controller.noticeText
            window.activeNoticeTone = window.controller.noticeTone
            if (window.activeNoticeText.length > 0) {
                noticeTimer.interval = window.controller.noticeDurationMs
                noticeTimer.restart()
            } else {
                noticeTimer.stop()
            }
        }
    }

    // A control Tab reaches below (or above) what is in view is scrolled to,
    // in every scrolling area around it: typing is never done out of sight.
    onActiveFocusItemChanged: Qt.callLater(window.revealFocus)
    function revealFocus() {
        let node = null // the focused control's whole node: its label with it
        for (let at = window.activeFocusItem; at; at = at.parent) {
            if (!node) {
                if (at.isPluginUiNode)
                    node = at
            } else if (at instanceof Flickable && at.contentHeight > at.height) {
                const top = node.mapToItem(at.contentItem, 0, 0).y
                const bottom = top + node.height
                const last = at.contentHeight - at.height
                if (node.height + 16 > at.height) { // taller than the view: only when none of it shows
                    if (bottom <= at.contentY || top >= at.contentY + at.height)
                        at.contentY = Math.max(0, Math.min(last, top - 8))
                } else if (top - 8 < at.contentY) {
                    at.contentY = Math.max(0, top - 8)
                } else if (bottom + 8 > at.contentY + at.height) {
                    at.contentY = Math.min(last, bottom + 8 - at.height)
                }
            }
        }
    }

    Shortcut {
        sequence: "Escape"
        autoRepeat: false
        enabled: window.controller.closeOnEscape
        onActivated: window.close()
    }
    Repeater {
        model: window.controller.shortcuts
        delegate: Item {
            id: shortcutEntry
            required property var modelData
            Shortcut {
                autoRepeat: false
                sequence: String(shortcutEntry.modelData.sequence)
                onActivated: window.controller.shortcutEvent(String(shortcutEntry.modelData.id))
            }
        }
    }
    Shortcut {
        sequence: "Ctrl+D"
        autoRepeat: false
        enabled: window.controller.closeOnCtrlD
        onActivated: window.close()
    }
    Shortcut {
        sequence: "Ctrl+T"
        autoRepeat: false
        enabled: window.controller.toggleTopmostOnCtrlT
        onActivated: window.controller.toggleTopmost()
    }

    Component {
        id: pluginUiNodeComponent
        PluginUiNode {}
    }

    WindowEdge {
        fill: Theme.page
    }

    TitleBar {
        id: titleBar
        objectName: "pluginUiTitleBar"
        z: 1
        width: parent.width
        frame: window.frame
        title: window.title
        iconSource: window.controller.iconSource
        iconGlyph: window.controller.iconGlyph
        maximizable: window.controller.resizable && !window.controller.collapsed
        height: window.controller.collapsed ? window.controller.collapsedHeight : 48
        leadingTools: [
            Tag {
                id: sourceTag
                objectName: "pluginUiSourceTag"
                width: Math.min(implicitWidth, Math.max(64, titleBar.titleSpace * 0.6))
                dpr: window.dpr
                text: window.controller.official
                      ? window.controller.pluginName
                      : qsTr("插件 · %1").arg(window.controller.pluginName)
                HoverHandler { id: sourceHover }
                HoverTip {
                    target: sourceHover.hovered ? sourceTag : null
                    text: window.controller.pluginName + " · " + window.controller.pluginId
                    dpr: window.dpr
                }
            }
        ]
        tools: Row {
            spacing: 2
            FlatButton {
                id: unpin
                objectName: "pluginUiUnpin"
                visible: window.controller.alwaysOnTop
                dpr: window.dpr
                flat: true
                role: "toolbar"
                glyph: "ph-fill:push-pin"
                insetFocusRing: true
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("取消置顶")
                Accessible.onPressAction: clicked()
                onClicked: window.controller.toggleTopmost()
                HoverTip {
                    target: unpin.hovered ? unpin : null
                    text: unpin.Accessible.name
                    dpr: window.dpr
                }
            }
            Repeater {
                model: window.controller.titleBarActions
                delegate: FlatButton {
                    id: titleAction
                    required property var modelData
                    objectName: "pluginUiChromeAction_" + String(modelData.id)
                    dpr: window.dpr
                    readonly property string label: String(modelData.text || "")
                    glyph: String(modelData.icon || "")
                    // Use the PH icon alone when supplied. Keep a bounded label for text-only actions.
                    TextMetrics {
                        id: actionLabel
                        text: titleAction.label
                        font.pixelSize: titleAction.fontSize
                        elide: Text.ElideRight
                        elideWidth: 40
                    }
                    text: glyph.length > 0 ? "" : actionLabel.elidedText
                    fontSize: Theme.fontCaption
                    insetFocusRing: true
                    flat: true
                    role: "toolbar"
                    Accessible.role: Accessible.Button
                    Accessible.name: label || String(modelData.tooltip || modelData.id)
                    Accessible.onPressAction: clicked()
                    onClicked: window.controller.chromeAction(String(modelData.id || ""))
                    HoverTip {
                        target: titleAction.hovered && text.length > 0 ? titleAction : null
                        text: String(titleAction.modelData.tooltip || titleAction.label || titleAction.modelData.id)
                        dpr: window.dpr
                    }
                }
            }
        }
    }

    // Optional pinned toolbar under title bar.
    Item {
        id: toolbarArea
        objectName: "pluginUiToolbar"
        visible: !window.controller.collapsed && window.hasToolbar
        enabled: visible
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: visible ? Math.max(44, toolbarRow.implicitHeight + 14) : 0
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("工具栏")

        RowLayout {
            id: toolbarRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: window.controller.padding
            anchors.rightMargin: window.controller.padding
            spacing: 8

            Repeater {
                model: window.toolbarItems
                delegate: PluginUiNode {
                    required property var modelData
                    node: modelData
                    controller: window.controller
                    windowFrame: window.frame
                    dpr: window.dpr
                    nodeComponent: pluginUiNodeComponent
                    inToolbar: true
                    availableWidth: toolbarRow.width
                    Layout.alignment: Qt.AlignVCenter
                    Layout.fillWidth: Boolean(modelData && (modelData.fill || (modelData.type === "spacer" && modelData.size === undefined)))
                }
            }

            Item {
                visible: !window.toolbarHasFiller
                Layout.fillWidth: true
            }
        }
    }

    Hook {
        id: toolbarSeam
        visible: !window.controller.collapsed && window.hasToolbar
        anchors.top: toolbarArea.bottom
        width: parent.width
        height: visible ? toolbarSeam.out("thickness", Theme.edge(window.dpr)) : 0
        part: Theme.separator
        dpr: window.dpr
    }

    // Main content viewport (scrollable by default, or full-height for split/list tools).
    Item {
        id: bodyHost
        objectName: "pluginUiBody"
        visible: !window.controller.collapsed
        enabled: visible
        anchors.top: window.hasToolbar ? toolbarSeam.bottom : titleBar.bottom
        anchors.bottom: window.hasFooter ? footerBar.top : parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        clip: true
        Accessible.role: Accessible.Pane
        Accessible.name: window.controller.title

        readonly property bool bodyHasFill: window.controller.patchSeq >= 0
            && window.controller.listHasVerticalFill(window.controller.body, false)
        readonly property bool fixedHasFill: window.controller.patchSeq >= 0
            && window.controller.listHasVerticalFill(window.controller.body, true)
        property bool reserveScrollBar: false
        function syncScrollBar() { reserveScrollBar = bodyScrollBar.visible }
        readonly property real scrollRightPadding: reserveScrollBar
            ? Math.max(window.controller.padding, bodyScrollBar.width + bodyScrollBar.anchors.rightMargin)
            : window.controller.padding

        Flickable {
            id: bodyFlick
            objectName: "pluginUiBodyFlick"
            visible: window.controller.scrollable
            anchors.fill: parent
            contentWidth: width
            contentHeight: scrollContent.height + window.controller.padding * 2
            boundsBehavior: Flickable.StopAtBounds
            acceptedButtons: Qt.NoButton
            interactive: contentHeight > height + 0.5

            function clampScroll() {
                const maxY = Math.max(0, contentHeight - height)
                if (contentY > maxY)
                    contentY = maxY
                else if (contentY < 0)
                    contentY = 0
            }
            onContentHeightChanged: clampScroll()
            onHeightChanged: clampScroll()
            onVisibleChanged: if (visible) contentY = 0

            ListWheelScroll {
                view: bodyFlick
                animate: SystemTheme.animations
            }

            Item {
                id: scrollContent
                objectName: "pluginUiScrollContent"
                x: window.controller.padding
                y: window.controller.padding
                width: Math.max(0, bodyFlick.width - window.controller.padding - bodyHost.scrollRightPadding)
                implicitHeight: scrollLayout.implicitHeight
                height: bodyHost.bodyHasFill
                        ? Math.max(scrollLayout.implicitHeight, Math.max(0, bodyFlick.height - window.controller.padding * 2))
                        : scrollLayout.implicitHeight

                transform: ScrollPixelAlignment {
                    view: bodyFlick
                    viewY: bodyHost.y + bodyFlick.y
                    itemY: scrollContent.y
                    dpr: window.dpr
                    pixelBias: 0.02
                }

                ColumnLayout {
                    id: scrollLayout
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: bodyHost.bodyHasFill ? parent.bottom : undefined
                    spacing: 12

                    Repeater {
                        model: window.controller.scrollable ? window.controller.body : []
                        delegate: PluginUiNode {
                            required property var modelData
                            Layout.fillWidth: true
                            node: modelData
                            controller: window.controller
                            windowFrame: window.frame
                            dpr: window.dpr
                            nodeComponent: pluginUiNodeComponent
                            availableWidth: scrollContent.width
                        }
                    }
                }
            }
        }

        ListScrollBar {
            id: bodyScrollBar
            objectName: "pluginUiBodyScrollBar"
            visible: window.controller.scrollable && scrollable
            dpr: window.dpr
            flickable: bodyFlick
            anchors.right: parent.right
            anchors.rightMargin: window.controller.resizable ? window.frame.resizeMargin(window.dpr) : 2
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            onVisibleChanged: Qt.callLater(bodyHost.syncScrollBar)
            Component.onCompleted: Qt.callLater(bodyHost.syncScrollBar)
        }

        ColumnLayout {
            id: fixedContent
            objectName: "pluginUiFixedContent"
            visible: !window.controller.scrollable
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: bodyHost.fixedHasFill ? parent.bottom : undefined
            anchors.margins: window.controller.padding
            spacing: 10

            Repeater {
                model: !window.controller.scrollable ? window.controller.body : []
                delegate: PluginUiNode {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: Boolean(modelData) && window.controller.nodeFillsHeight(modelData, true)
                    node: modelData
                    controller: window.controller
                    windowFrame: window.frame
                    dpr: window.dpr
                    nodeComponent: pluginUiNodeComponent
                    availableWidth: fixedContent.width
                }
            }
        }
    }

    // Optional pinned footer bar (status/notice left, actions right).
    Rectangle {
        id: footerBar
        objectName: "pluginUiFooter"
        visible: window.hasFooter
        enabled: visible
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: visible ? Math.max(44, footerRow.implicitHeight + 14) : 0
        color: Theme.layer // a status bar, as the launcher's
        Accessible.role: Accessible.Pane
        Accessible.name: qsTr("状态栏")

        Hook {
            id: footerSeam
            width: parent.width
            height: footerSeam.out("thickness", Theme.edge(window.dpr))
            part: Theme.separator
            dpr: window.dpr
        }

        RowLayout {
            id: footerRow
            anchors.fill: parent
            anchors.leftMargin: window.controller.padding
            anchors.rightMargin: window.controller.padding
            spacing: 8

            readonly property bool showingNotice: window.activeNoticeText.length > 0
            readonly property string shownText: showingNotice ? window.activeNoticeText : window.footerText
            readonly property string shownTone: showingNotice ? window.activeNoticeTone : window.footerTone

            Glyph {
                visible: footerRow.shownText.length > 0 && (footerRow.showingNotice || footerRow.shownTone !== "muted")
                glyph: window.toneGlyph(footerRow.shownTone)
                size: 16
                color: window.toneColor(footerRow.shownTone)
            }

            Text {
                id: statusLabel
                objectName: "pluginUiFooterText"
                Layout.fillWidth: true
                visible: footerRow.shownText.length > 0
                text: footerRow.shownText
                textFormat: Text.PlainText
                elide: Text.ElideRight
                font.pixelSize: Theme.fontCaption
                color: footerRow.showingNotice
                       ? (footerRow.shownTone === "error" ? Theme.danger
                          : footerRow.shownTone === "warn" ? Theme.caution
                          : Theme.text)
                       : window.toneColor(footerRow.shownTone)

                HoverHandler { id: statusHover }
                HoverTip {
                    target: statusHover.hovered && statusLabel.truncated ? statusLabel : null
                    text: statusLabel.text
                    dpr: window.dpr
                    maxWidth: 520
                }
            }

            Item {
                visible: footerRow.shownText.length === 0
                Layout.fillWidth: true
            }

            Row {
                spacing: 8
                Repeater {
                    model: window.footerActions
                    delegate: PluginUiNode {
                        required property var modelData
                        node: modelData
                        controller: window.controller
                        windowFrame: window.frame
                        dpr: window.dpr
                        nodeComponent: pluginUiNodeComponent
                        inFooter: true
                    }
                }
            }
        }
    }
}
