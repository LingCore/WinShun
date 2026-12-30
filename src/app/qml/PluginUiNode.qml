pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Recursive renderer for a declarative plugin UI node, mapping every allowlisted
// type directly onto WinShun's native controls and 4 visual styles.
Item {
    id: host

    property var node: null
    property PluginUiController controller: null
    property WindowFrame windowFrame: null
    property real dpr: 1
    property Component nodeComponent: null
    property bool inToolbar: false
    property bool inFooter: false
    property real availableWidth: 0
    readonly property bool isPluginUiNode: true // PluginUiWindow.revealFocus looks for it

    readonly property string nodeType: node && node.type ? String(node.type) : ""
    readonly property string nodeId: node && node.id ? String(node.id) : ""
    readonly property bool nodeVisible: Boolean(controller && controller.patchSeq >= 0 ? controller.nodeProp(node, "visible", true) : true)
    readonly property bool tabFocus: Boolean(prop("tabFocus", true))
    readonly property bool nodeFill: Boolean(node && node.fill)
    readonly property int explicitW: node && node.width ? Number(node.width) : 0
    readonly property int explicitH: node && node.height ? Number(node.height) : 0

    function prop(key, fallback) {
        return controller && controller.patchSeq >= 0 ? controller.nodeProp(node, key, fallback) : fallback
    }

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

    function toneColor(tone) {
        if (tone === "muted") return Theme.subtext
        if (tone === "faint") return Theme.faint
        if (tone === "accent" || tone === "info") return Theme.accent
        if (tone === "ok") return Theme.success
        if (tone === "warn") return Theme.caution
        if (tone === "error") return Theme.danger
        return Theme.text
    }

    visible: nodeVisible
    objectName: nodeId.length > 0 ? ("pluginUiNode_" + nodeId) : ""
    implicitWidth: explicitW > 0 ? explicitW : (loader.item ? loader.item.implicitWidth : 0)
    implicitHeight: visible ? (explicitH > 0 ? explicitH : (loader.item ? loader.item.implicitHeight : 0)) : 0

    Layout.fillWidth: nodeFill || nodeType === "card" || nodeType === "section" || nodeType === "banner"
                      || nodeType === "progress" || nodeType === "kv" || nodeType === "code"
                      || nodeType === "divider" || nodeType === "tabs" || nodeType === "split"
                      || nodeType === "settingRow" || nodeType === "empty" || nodeType === "list"
                      || (nodeType === "column" && !inToolbar && !inFooter)
                      || (nodeType === "row" && !inToolbar && !inFooter)
                      || (nodeType === "spacer" && !(node && node.size !== undefined))
    Layout.fillHeight: controller !== null && node !== null && node !== undefined
                       && controller.nodeFillsHeight(node, false)
    Layout.preferredWidth: explicitW > 0 ? explicitW : -1
    Layout.preferredHeight: explicitH > 0 ? explicitH : -1

    Loader {
        id: loader
        anchors.fill: parent
        active: host.node !== null && host.node !== undefined
                && host.controller !== null && host.windowFrame !== null && host.nodeComponent !== null
        sourceComponent: {
            switch (host.nodeType) {
            case "column": return columnComp
            case "row": return rowComp
            case "card": return cardComp
            case "section": return sectionComp
            case "split": return splitComp
            case "tabs": return tabsComp
            case "spacer": return spacerComp
            case "divider": return dividerComp
            case "text": return textComp
            case "code": return codeComp
            case "badge": return badgeComp
            case "banner": return bannerComp
            case "progress": return progressComp
            case "kv": return kvComp
            case "image": return imageComp
            case "empty": return emptyComp
            case "button": return buttonComp
            case "input": return inputComp
            case "textarea": return textareaComp
            case "toggle": return toggleComp
            case "checkbox": return checkboxComp
            case "choice": return choiceComp
            case "slider": return sliderComp
            case "file": return filePickerComp
            case "folder": return folderPickerComp
            case "settingRow": return settingRowComp
            case "list": return listComp
            default: return null
            }
        }
    }

    // ---- Layout containers ----

    Component {
        id: columnComp
        Item {
            id: colWrap
            readonly property int pad: Number(host.node.padding || 0)
            readonly property string alignMode: String(host.node.align || "stretch")
            readonly property bool hasVerticalFill: host.controller !== null && host.controller.patchSeq >= 0
                && host.controller.listHasVerticalFill(host.asList(host.node.children), false)
            implicitWidth: col.implicitWidth + pad * 2
            implicitHeight: col.implicitHeight + pad * 2
            Accessible.role: Accessible.Grouping

            ColumnLayout {
                id: col
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: colWrap.hasVerticalFill ? parent.bottom : undefined
                anchors.margins: colWrap.pad
                spacing: Number(host.node.spacing !== undefined ? host.node.spacing : 10)

                Repeater {
                    model: host.node.children || []
                    delegate: PluginUiSlot {
                        required property var modelData
                        node: modelData
                        controller: host.controller
                        windowFrame: host.windowFrame
                        dpr: host.dpr
                        nodeComponent: host.nodeComponent
                        Layout.alignment: colWrap.alignMode === "center" ? Qt.AlignHCenter
                                        : colWrap.alignMode === "end" ? Qt.AlignRight
                                        : Qt.AlignLeft
                        Layout.fillWidth: colWrap.alignMode === "stretch" || Boolean(modelData && modelData.fill)
                    }
                }
            }
        }
    }

    Component {
        id: rowComp
        Item {
            id: rowWrap
            readonly property int pad: Number(host.node.padding || 0)
            readonly property int sp: Number(host.node.spacing !== undefined ? host.node.spacing : 8)
            readonly property bool wrapping: Boolean(host.node.wrap)
            readonly property string alignMode: String(host.node.align || "center")
            implicitWidth: (wrapping ? flow.implicitWidth : row.implicitWidth) + pad * 2
            implicitHeight: (wrapping ? flow.implicitHeight : row.implicitHeight) + pad * 2
            Accessible.role: Accessible.Grouping

            RowLayout {
                id: row
                visible: !rowWrap.wrapping
                anchors.fill: parent
                anchors.margins: rowWrap.pad
                spacing: rowWrap.sp

                Repeater {
                    model: !rowWrap.wrapping ? (host.node.children || []) : []
                    delegate: PluginUiSlot {
                        required property var modelData
                        node: modelData
                        controller: host.controller
                        windowFrame: host.windowFrame
                        dpr: host.dpr
                        nodeComponent: host.nodeComponent
                        inToolbar: host.inToolbar
                        inFooter: host.inFooter
                        Layout.alignment: rowWrap.alignMode === "start" ? Qt.AlignTop
                                        : rowWrap.alignMode === "end" ? Qt.AlignBottom
                                        : Qt.AlignVCenter
                        Layout.fillWidth: Boolean(modelData && (modelData.fill || (modelData.type === "spacer" && modelData.size === undefined)))
                    }
                }
            }

            Flow {
                id: flow
                visible: rowWrap.wrapping
                anchors.fill: parent
                anchors.margins: rowWrap.pad
                spacing: rowWrap.sp

                Repeater {
                    model: rowWrap.wrapping ? (host.node.children || []) : []
                    delegate: PluginUiSlot {
                        required property var modelData
                        node: modelData
                        controller: host.controller
                        windowFrame: host.windowFrame
                        dpr: host.dpr
                        nodeComponent: host.nodeComponent
                        inToolbar: host.inToolbar
                        inFooter: host.inFooter
                    }
                }
            }
        }
    }

    Component {
        id: cardComp
        Item {
            id: cardWrap
            readonly property string cardTitle: String(host.prop("title", ""))
            readonly property string cardSub: String(host.prop("subtitle", ""))
            readonly property int pad: Number(host.node.padding !== undefined ? host.node.padding : 14)
            implicitWidth: cardCol.implicitWidth + pad * 2
            implicitHeight: cardCol.implicitHeight + pad * 2
            Accessible.role: Accessible.Grouping
            Accessible.name: cardTitle

            Hook {
                anchors.fill: parent
                part: Theme.cardPart
                corner: Theme.cardRadius
                extra: ({ inset: Boolean(host.node.inset) })
                dpr: host.dpr
            }

            ColumnLayout {
                id: cardCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: cardWrap.pad
                spacing: Number(host.node.spacing !== undefined ? host.node.spacing : 10)

                ColumnLayout {
                    visible: cardWrap.cardTitle.length > 0 || cardWrap.cardSub.length > 0
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        visible: cardWrap.cardTitle.length > 0
                        Layout.fillWidth: true
                        text: cardWrap.cardTitle
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontTitle
                        font.weight: Theme.fontStrong
                        color: Theme.text
                        wrapMode: Text.Wrap
                    }

                    Text {
                        visible: cardWrap.cardSub.length > 0
                        Layout.fillWidth: true
                        text: cardWrap.cardSub
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontCaption
                        color: Theme.subtext
                        wrapMode: Text.Wrap
                    }
                }

                Repeater {
                    model: host.node.children || []
                    delegate: PluginUiSlot {
                        required property var modelData
                        Layout.fillWidth: true
                        node: modelData
                        controller: host.controller
                        windowFrame: host.windowFrame
                        dpr: host.dpr
                        nodeComponent: host.nodeComponent
                    }
                }
            }
        }
    }

    Component {
        id: sectionComp
        ColumnLayout {
            id: sec
            readonly property string secTitle: String(host.prop("title", ""))
            readonly property string secNote: String(host.prop("note", ""))
            readonly property int pad: Number(host.node.padding !== undefined ? host.node.padding : 14)
            spacing: 8
            Accessible.role: Accessible.Grouping
            Accessible.name: secTitle

            ColumnLayout {
                visible: sec.secTitle.length > 0 || sec.secNote.length > 0
                Layout.fillWidth: true
                spacing: 2

                Text {
                    visible: sec.secTitle.length > 0
                    Layout.fillWidth: true
                    text: sec.secTitle
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontBody
                    font.weight: Theme.fontStrong
                    color: Theme.text
                    wrapMode: Text.Wrap
                }

                Text {
                    visible: sec.secNote.length > 0
                    Layout.fillWidth: true
                    text: sec.secNote
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontCaption
                    color: Theme.subtext
                    wrapMode: Text.Wrap
                }
            }

            Item {
                Layout.fillWidth: true
                implicitHeight: innerCol.implicitHeight + sec.pad * 2

                Hook {
                    anchors.fill: parent
                    part: Theme.cardPart
                    corner: Theme.cardRadius
                    dpr: host.dpr
                }

                ColumnLayout {
                    id: innerCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: sec.pad
                    spacing: Number(host.node.spacing !== undefined ? host.node.spacing : 10)

                    Repeater {
                        model: host.node.children || []
                        delegate: PluginUiSlot {
                            required property var modelData
                            Layout.fillWidth: true
                            node: modelData
                            controller: host.controller
                            windowFrame: host.windowFrame
                            dpr: host.dpr
                            nodeComponent: host.nodeComponent
                        }
                    }
                }
            }
        }
    }

    Component {
        id: splitComp
        PluginUiSplit {
            controller: host.controller
            windowFrame: host.windowFrame
            node: host.node
            dpr: host.dpr
            nodeComponent: host.nodeComponent
        }
    }

    Component {
        id: tabsComp
        ColumnLayout {
            id: tabsRoot
            readonly property var tabList: host.asList(host.node.tabs)
            readonly property var tabLabels: tabList.map(t => String(t.title || t.id || ""))
            readonly property string wantedId: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return String(host.controller.values[host.nodeId])
                return String(host.prop("current", ""))
            }
            property int activeIndex: Math.max(0, tabList.findIndex(t => String(t.id || "") === wantedId))
            readonly property var activeBody: activeIndex >= 0 && activeIndex < tabList.length
                ? host.asList(tabList[activeIndex].body) : []
            readonly property bool hasVerticalFill: host.controller !== null && host.controller.patchSeq >= 0
                && host.controller.listHasVerticalFill(activeBody, false)

            onWantedIdChanged: {
                const idx = tabList.findIndex(t => String(t.id || "") === wantedId)
                if (idx >= 0)
                    activeIndex = idx
            }

            spacing: 12
            Accessible.role: Accessible.Grouping

            PageTabs {
                id: pageTabs
                objectName: host.nodeId.length > 0 ? ("pluginUiTabs_" + host.nodeId) : ""
                Layout.fillWidth: true
                labels: tabsRoot.tabLabels
                current: tabsRoot.activeIndex
                onActivated: (idx) => {
                    tabsRoot.activeIndex = idx
                    const tab = tabsRoot.tabList[idx]
                    if (host.nodeId.length > 0 && tab)
                        host.controller.tabChanged(host.nodeId, String(tab.id || ""))
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: host.nodeFill
                implicitWidth: tabBodyCol.implicitWidth
                implicitHeight: tabBodyCol.implicitHeight

                ColumnLayout {
                    id: tabBodyCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: tabsRoot.hasVerticalFill ? parent.bottom : undefined
                    spacing: 10

                    Repeater {
                        model: tabsRoot.activeBody
                        delegate: PluginUiSlot {
                            required property var modelData
                            Layout.fillWidth: true
                            node: modelData
                            controller: host.controller
                            windowFrame: host.windowFrame
                            dpr: host.dpr
                            nodeComponent: host.nodeComponent
                        }
                    }
                }
            }
        }
    }

    Component {
        id: spacerComp
        Item {
            readonly property int sz: host.node && host.node.size !== undefined ? Number(host.node.size) : 0
            implicitWidth: sz
            implicitHeight: sz
        }
    }

    Component {
        id: dividerComp
        Item {
            id: divRoot
            readonly property bool vert: String(host.node.orientation || "horizontal") === "vertical"
            implicitWidth: vert ? Math.max(1, Theme.edge(host.dpr)) : 24
            implicitHeight: vert ? 20 : Math.max(1, Theme.edge(host.dpr))

            Hook {
                id: sep
                anchors.fill: parent
                part: Theme.separator
                orientation: divRoot.vert ? Qt.Vertical : Qt.Horizontal
                dpr: host.dpr
            }
        }
    }

    // ---- Display components ----

    Component {
        id: textComp
        Item {
            id: textRoot
            readonly property string rawText: String(host.prop("text", ""))
            readonly property string variant: String(host.prop("variant", "body"))
            readonly property string tone: String(host.prop("tone", "default"))
            readonly property bool selectable: Boolean(host.node.selectable)
            readonly property int pxSize: variant === "display" ? Theme.fontDisplay
                                        : variant === "title" ? Theme.fontTitle
                                        : variant === "caption" ? Theme.fontCaption
                                        : variant === "mono" ? Math.max(12, Theme.fontBody - 1)
                                        : Theme.fontBody
            readonly property int hAlign: String(host.node.align || "left") === "center" ? Text.AlignHCenter
                                        : String(host.node.align || "left") === "right" ? Text.AlignRight
                                        : Text.AlignLeft

            implicitWidth: selectable ? selEdit.implicitWidth : plainText.implicitWidth
            implicitHeight: selectable ? selEdit.implicitHeight : plainText.implicitHeight

            Text {
                id: plainText
                visible: !textRoot.selectable
                anchors.left: parent.left
                anchors.right: parent.right
                text: textRoot.rawText
                textFormat: Text.PlainText
                color: host.toneColor(textRoot.tone)
                font.pixelSize: textRoot.pxSize
                font.weight: Boolean(host.node.bold) || textRoot.variant === "display" || textRoot.variant === "title"
                             ? Theme.fontStrong : Font.Normal
                font.family: textRoot.variant === "mono" ? "Cascadia Mono, Consolas, Courier New" : Qt.application.font.family
                wrapMode: Boolean(host.node.wrap !== false) ? Text.Wrap : Text.NoWrap
                maximumLineCount: Number(host.node.maxLines || 0) > 0 ? Number(host.node.maxLines) : 100000
                elide: Number(host.node.maxLines || 0) > 0 || !Boolean(host.node.wrap !== false) ? Text.ElideRight : Text.ElideNone
                horizontalAlignment: textRoot.hAlign
                lineHeight: 1.25
            }

            TextEdit {
                id: selEdit
                visible: textRoot.selectable
                anchors.left: parent.left
                anchors.right: parent.right
                readOnly: true
                selectByMouse: true
                text: textRoot.rawText
                textFormat: TextEdit.PlainText
                color: host.toneColor(textRoot.tone)
                selectionColor: Theme.textSelection
                selectedTextColor: Theme.text
                font.pixelSize: textRoot.pxSize
                font.weight: Boolean(host.node.bold) || textRoot.variant === "display" || textRoot.variant === "title"
                             ? Theme.fontStrong : Font.Normal
                font.family: textRoot.variant === "mono" ? "Cascadia Mono, Consolas, Courier New" : Qt.application.font.family
                wrapMode: Boolean(host.node.wrap !== false) ? TextEdit.Wrap : TextEdit.NoWrap
                horizontalAlignment: textRoot.hAlign
            }
        }
    }

    Component {
        id: codeComp
        PluginUiCode {
            controller: host.controller
            node: host.node
            dpr: host.dpr
        }
    }

    Component {
        id: badgeComp
        Rectangle {
            id: badgeRoot
            readonly property string badgeText: String(host.prop("text", ""))
            readonly property string badgeTone: String(host.prop("tone", "accent"))
            implicitWidth: label.implicitWidth + 14
            implicitHeight: 22
            radius: Theme.smallControlRadius
            color: Theme.badge

            Text {
                id: label
                anchors.centerIn: parent
                text: badgeRoot.badgeText
                textFormat: Text.PlainText
                font.pixelSize: 12
                color: host.toneColor(badgeRoot.badgeTone === "accent" ? "accent" : badgeRoot.badgeTone)
            }
        }
    }

    Component {
        id: bannerComp
        Item {
            id: bannerRoot
            readonly property string bTitle: String(host.prop("title", ""))
            readonly property string bText: String(host.prop("text", ""))
            readonly property string bTone: String(host.prop("tone", "info"))
            readonly property var bAction: host.node.action && host.node.action.type === "button" ? host.node.action : null
            readonly property color accentClr: bTone === "ok" ? Theme.success
                                             : bTone === "warn" ? Theme.caution
                                             : bTone === "error" ? Theme.danger
                                             : Theme.accent
            readonly property string glyphName: bTone === "ok" ? "ph:check-circle"
                                              : bTone === "warn" ? "ph:warning"
                                              : bTone === "error" ? "ph:warning-circle"
                                              : "ph:info"

            implicitWidth: 320
            implicitHeight: bannerRow.implicitHeight + 20
            Accessible.role: Accessible.Grouping
            Accessible.name: bTitle.length > 0 ? bTitle : bText

            Hook {
                anchors.fill: parent
                part: Theme.cardPart
                corner: Theme.controlRadius
                extra: ({ inset: true })
                dpr: host.dpr
            }

            Rectangle {
                x: Theme.edge(host.dpr)
                y: Theme.edge(host.dpr) + 6
                width: 3
                height: Math.max(0, parent.height - Theme.edge(host.dpr) * 2 - 12)
                radius: Theme.smallRadius
                color: bannerRoot.accentClr
            }

            RowLayout {
                id: bannerRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 14
                anchors.rightMargin: 12
                spacing: 10

                Glyph {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 2
                    glyph: bannerRoot.glyphName
                    size: 18
                    color: bannerRoot.accentClr
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Text {
                        visible: bannerRoot.bTitle.length > 0
                        Layout.fillWidth: true
                        text: bannerRoot.bTitle
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontBody
                        font.weight: Theme.fontStrong
                        color: Theme.text
                        wrapMode: Text.Wrap
                    }

                    Text {
                        visible: bannerRoot.bText.length > 0
                        Layout.fillWidth: true
                        text: bannerRoot.bText
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontCaption
                        color: Theme.subtext
                        wrapMode: Text.Wrap
                        lineHeight: 1.25
                    }
                }

                PluginUiSlot {
                    visible: bannerRoot.bAction !== null
                    node: bannerRoot.bAction
                    controller: host.controller
                    windowFrame: host.windowFrame
                    dpr: host.dpr
                    nodeComponent: host.nodeComponent
                }
            }
        }
    }

    Component {
        id: progressComp
        Item {
            id: progRoot
            readonly property string progText: String(host.prop("text", ""))
            readonly property string progTone: String(host.prop("tone", "busy"))
            readonly property real progValue: Number(host.prop("value", -1))
            readonly property bool hasText: progText.length > 0
            readonly property bool hasBarOnly: !hasText && progValue >= 0
            implicitWidth: 240
            implicitHeight: hasText ? reportItem.implicitHeight : (hasBarOnly ? 8 : 0)
            Accessible.role: Accessible.ProgressBar
            Accessible.name: hasText ? progText : qsTr("进度")

            PluginReport {
                id: reportItem
                visible: progRoot.hasText
                width: parent.width
                dpr: host.dpr
                buttons: false
                text: progRoot.progText
                tone: progRoot.progTone
                progress: progRoot.progValue
            }

            Rectangle {
                visible: progRoot.hasBarOnly
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width
                height: 4
                radius: Theme.progressRadius
                color: Theme.track

                Rectangle {
                    width: Theme.snap(parent.width * Math.max(0, Math.min(1, progRoot.progValue)), host.dpr)
                    height: parent.height
                    radius: Theme.progressRadius
                    color: progRoot.progTone === "idle" ? Theme.faint
                         : progRoot.progTone === "ok" ? Theme.success
                         : progRoot.progTone === "warn" ? Theme.caution
                         : progRoot.progTone === "error" ? Theme.danger
                         : Theme.accent

                    Behavior on width {
                        enabled: SystemTheme.animations
                        NumberAnimation { duration: 150 }
                    }
                }
            }
        }
    }

    Component {
        id: kvComp
        ColumnLayout {
            id: kvWrap
            readonly property var rows: host.asList(host.prop("items", []))
            readonly property real labelWidth: {
                let best = 96
                for (let i = 0; i < rows.length; ++i) {
                    const text = rows[i] && rows[i].label ? String(rows[i].label) : ""
                    if (text.length > 0)
                        best = Math.max(best, Math.ceil(SystemTheme.textAdvance(text, Theme.fontCaption)) + 8)
                }
                return Math.min(180, best)
            }
            spacing: 6
            Accessible.role: Accessible.Grouping

            Repeater {
                model: kvWrap.rows
                delegate: RowLayout {
                    id: kvRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 12

                    Text {
                        Layout.preferredWidth: kvWrap.labelWidth
                        text: kvRow.modelData && kvRow.modelData.label ? String(kvRow.modelData.label) : ""
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontCaption
                        color: Theme.subtext
                        elide: Text.ElideRight
                    }

                    Text {
                        Layout.fillWidth: true
                        text: kvRow.modelData && kvRow.modelData.value !== undefined ? String(kvRow.modelData.value) : ""
                        textFormat: Text.PlainText
                        font.pixelSize: Theme.fontBody
                        font.family: kvRow.modelData && kvRow.modelData.mono ? "Cascadia Mono, Consolas, Courier New" : Qt.application.font.family
                        color: host.toneColor(kvRow.modelData ? String(kvRow.modelData.tone || "default") : "default")
                        wrapMode: Text.WrapAnywhere
                    }

                    FlatButton {
                        visible: Boolean(kvRow.modelData && kvRow.modelData.copyable)
                        dpr: host.dpr
                        implicitHeight: 26
                        glyphSize: 14
                        flat: true
                        glyph: "ph:copy"
                        onClicked: host.controller.copyText(String(kvRow.modelData.value || ""))
                    }
                }
            }
        }
    }

    Component {
        id: imageComp
        Item {
            id: imgRoot
            readonly property string src: String(host.prop("source", ""))
            readonly property string fitMode: String(host.node.fit || "contain")
            implicitWidth: Number(host.node.width || 240)
            implicitHeight: Number(host.node.height || 180)
            Accessible.role: Accessible.Graphic
            Accessible.name: String(host.node.alt || "")

            Hook {
                anchors.fill: parent
                part: Theme.cardPart
                corner: Number(host.node.radius !== undefined ? host.node.radius : Theme.controlRadius)
                extra: ({ inset: true })
                dpr: host.dpr
            }

            Image {
                anchors.fill: parent
                anchors.margins: Theme.edge(host.dpr)
                source: imgRoot.src
                fillMode: imgRoot.fitMode === "cover" ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                asynchronous: true
                smooth: true
                clip: true
            }
        }
    }

    Component {
        id: emptyComp
        ColumnLayout {
            id: emptyRoot
            readonly property var act: host.node.action && host.node.action.type === "button" ? host.node.action : null
            spacing: 8
            Layout.fillWidth: true
            Accessible.role: Accessible.Grouping

            Item { implicitHeight: 16; Layout.fillWidth: true }

            Glyph {
                visible: String(host.prop("icon", "")).length > 0
                Layout.alignment: Qt.AlignHCenter
                glyph: String(host.prop("icon", ""))
                size: 36
                color: Theme.faint
            }

            Text {
                visible: String(host.prop("title", "")).length > 0
                Layout.alignment: Qt.AlignHCenter
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: String(host.prop("title", ""))
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontTitle
                font.weight: Theme.fontStrong
                color: Theme.text
                wrapMode: Text.Wrap
            }

            Text {
                visible: String(host.prop("text", "")).length > 0
                Layout.alignment: Qt.AlignHCenter
                Layout.maximumWidth: 420
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: String(host.prop("text", ""))
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
                wrapMode: Text.Wrap
                lineHeight: 1.3
            }

            PluginUiSlot {
                visible: emptyRoot.act !== null
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 4
                node: emptyRoot.act
                controller: host.controller
                windowFrame: host.windowFrame
                dpr: host.dpr
                nodeComponent: host.nodeComponent
            }

            Item { implicitHeight: 16; Layout.fillWidth: true }
        }
    }

    // ---- Interactive controls ----

    Component {
        id: buttonComp
        FlatButton {
            id: btn
            readonly property string variant: String(host.prop("variant", "default"))
            readonly property string tipText: {
                const t = String(host.prop("tooltip", ""))
                if (t.length > 0) return t
                const u = String(host.prop("openUrl", ""))
                return u.length > 0 ? u : ""
            }

            objectName: host.nodeId.length > 0 ? ("pluginUiButton_" + host.nodeId) : ""
            insetFocusRing: true
            dpr: host.dpr
            text: String(host.prop("text", ""))
            glyph: String(host.prop("icon", ""))
            highlighted: variant === "primary"
            danger: variant === "danger"
            flat: variant === "subtle"
            role: host.inToolbar ? "toolbar" : host.inFooter ? "footer" : ""
            implicitHeight: host.inToolbar ? [30, 32, 36][Theme.step] : [32, 36, 40][Theme.step]
            fontSize: host.inToolbar ? Theme.fontCaption : Theme.fontBody
            enabled: !Boolean(host.prop("disabled", false))
            Accessible.role: Accessible.Button
            Accessible.name: text.length > 0 ? text : tipText
            Accessible.onPressAction: btn.clicked()
            activeFocusOnTab: host.tabFocus

            onClicked: {
                if (host.node.insertInto)
                    host.controller.insertRequested(host.node.insertInto, host.node.insertText)
                host.controller.clickButton(host.nodeId, String(host.prop("copy", "")),
                    String(host.prop("copyFrom", "")), String(host.prop("openUrl", "")), Boolean(host.node.close))
            }

            HoverHandler { id: btnHover }
            HoverTip {
                target: btnHover.hovered && btn.tipText.length > 0 ? btn : null
                text: btn.tipText
                dpr: host.dpr
                maxWidth: 420
            }
        }
    }

    Component {
        id: inputComp
        ColumnLayout {
            id: inpWrap
            readonly property string lbl: String(host.prop("label", ""))
            readonly property string errMsg: String(host.prop("errorText", ""))
            readonly property string curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return String(host.controller.values[host.nodeId])
                return String(host.prop("value", ""))
            }
            readonly property bool liveMode: Boolean(host.node.live)

            spacing: 4

            Text {
                visible: inpWrap.lbl.length > 0
                text: inpWrap.lbl
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }

            Timer {
                id: liveTimer
                interval: 120
                onTriggered: {
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, inp.text, true, "change")
                }
            }

            InputBox {
                id: inp
                objectName: host.nodeId.length > 0 ? ("pluginUiInput_" + host.nodeId) : ""
                Layout.fillWidth: true
                implicitHeight: host.inToolbar ? [30, 32, 36][Theme.step] : [32, 36, 40][Theme.step]
                dpr: host.dpr
                enabled: !Boolean(host.prop("disabled", false))
                placeholder: String(host.prop("placeholder", ""))
                echoMode: Boolean(host.node.password) ? TextInput.Password : TextInput.Normal
                clearable: Boolean(host.node.clearable)
                readOnly: Boolean(host.node.readOnly)
                error: Boolean(host.prop("error", false)) || inpWrap.errMsg.length > 0
                maximumLength: Number(host.node.maxLength || 4096)
                Accessible.name: inpWrap.lbl.length > 0 ? inpWrap.lbl : placeholder
                tabFocus: host.tabFocus

                Component.onCompleted: {
                    text = inpWrap.curVal
                    if (host.nodeId.length > 0 && host.controller.focusTarget === host.nodeId)
                        Qt.callLater(() => inp.takeFocus())
                }
                Connections {
                    target: host.controller
                    function onInsertRequested(target: string, value: string) {
                        if (target !== host.nodeId || !inp.visible || !inp.enabled || host.node.password || inp.readOnly)
                            return
                        inp.insertAtCaret(value)
                        liveTimer.stop()
                        host.controller.setValue(host.nodeId, inp.text, true, "change")
                    }
                    function onValuesChanged() {
                        if (!inp.inputFocused && inp.text !== inpWrap.curVal)
                            inp.text = inpWrap.curVal
                    }
                    function onFocusChanged() {
                        if (host.nodeId.length > 0 && host.controller.focusTarget === host.nodeId)
                            inp.takeFocus()
                    }
                }
                onTextChanged: {
                    if (host.nodeId.length === 0)
                        return
                    host.controller.setValue(host.nodeId, text, false)
                    if (inputFocused && inpWrap.liveMode)
                        liveTimer.restart()
                }
                onEditingFinished: {
                    liveTimer.stop()
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, text, true, "change")
                }
                onAccepted: {
                    liveTimer.stop()
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, text, true, "submit")
                }
                onCleared: {
                    liveTimer.stop()
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, "", true, "change")
                }
            }

            Text {
                visible: inpWrap.errMsg.length > 0
                Layout.fillWidth: true
                text: inpWrap.errMsg
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.danger
                wrapMode: Text.Wrap
            }
        }
    }

    Component {
        id: textareaComp
        ColumnLayout {
            id: taWrap
            readonly property string lbl: String(host.prop("label", ""))
            readonly property string curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return String(host.controller.values[host.nodeId])
                return String(host.prop("value", ""))
            }
            readonly property bool liveMode: Boolean(host.node.live)
            readonly property bool isMono: Boolean(host.node.mono)
            readonly property int minLines: Number(host.node.minLines || 4)
            readonly property int maxLines: Number(host.node.maxLines || 12)

            spacing: 4

            Text {
                visible: taWrap.lbl.length > 0
                text: taWrap.lbl
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }

            Timer {
                id: taLiveTimer
                interval: 120
                onTriggered: {
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, taEdit.text, true, "change")
                }
            }

            Item {
                id: taBox
                Layout.fillWidth: true
                Layout.fillHeight: host.nodeFill
                enabled: !Boolean(host.prop("disabled", false))
                opacity: enabled ? 1 : taField.out("disabledOpacity", 0.4)
                implicitWidth: 320
                implicitHeight: Math.round(Math.min(Math.max(taEdit.implicitHeight, taMetrics.height * taWrap.minLines),
                                                    taMetrics.height * taWrap.maxLines)) + 16

                FontMetrics { id: taMetrics; font: taEdit.font }

                Hook {
                    id: taField
                    anchors.fill: parent
                    part: Theme.inputField
                    focused: taEdit.activeFocus
                    hovered: taMouse.containsMouse
                    dpr: host.dpr
                }

                MouseArea {
                    id: taMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.IBeamCursor
                    onPressed: {
                        taEdit.forceActiveFocus(Qt.MouseFocusReason)
                        taEdit.cursorPosition = taEdit.length
                    }
                }

                Flickable {
                    id: taFlick
                    anchors.fill: parent
                    anchors.margins: 8
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    clip: true
                    contentWidth: width
                    contentHeight: taEdit.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentHeight > height + 0.5

                    ListWheelScroll {
                        view: taFlick
                        animate: SystemTheme.animations
                    }

                    TextEdit {
                        id: taEdit
                        objectName: host.nodeId.length > 0 ? ("pluginUiTextarea_" + host.nodeId) : ""
                        width: taFlick.width
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        activeFocusOnTab: host.tabFocus
                        readOnly: Boolean(host.node.readOnly)
                        color: taField.out("textColor", Theme.text)
                        selectionColor: Theme.textSelection
                        selectedTextColor: Theme.text
                        font.pixelSize: taWrap.isMono ? Math.max(12, Theme.fontBody - 1) : Theme.fontBody
                        font.family: taWrap.isMono ? "Cascadia Mono, Consolas, Courier New" : Qt.application.font.family
                        Accessible.name: taWrap.lbl.length > 0 ? taWrap.lbl : String(host.prop("placeholder", ""))

                        Component.onCompleted: {
                            text = taWrap.curVal
                            if (host.nodeId.length > 0 && host.controller.focusTarget === host.nodeId)
                                Qt.callLater(() => taEdit.forceActiveFocus())
                        }
                        Connections {
                            target: host.controller
                            function onValuesChanged() {
                                if (!taEdit.activeFocus && taEdit.text !== taWrap.curVal)
                                    taEdit.text = taWrap.curVal
                            }
                            function onFocusChanged() {
                                if (host.nodeId.length > 0 && host.controller.focusTarget === host.nodeId)
                                    taEdit.forceActiveFocus()
                            }
                        }
                        onCursorRectangleChanged: {
                            if (cursorRectangle.y < taFlick.contentY)
                                taFlick.contentY = cursorRectangle.y
                            else if (cursorRectangle.y + cursorRectangle.height > taFlick.contentY + taFlick.height)
                                taFlick.contentY = cursorRectangle.y + cursorRectangle.height - taFlick.height
                        }
                        // Tab goes on to the next control, as from any field
                        // of a form (GitHub #640). A mono one is for code:
                        // Tab is typed there, and Ctrl+Tab goes on.
                        Keys.onPressed: (event) => {
                            if (event.key !== Qt.Key_Tab && event.key !== Qt.Key_Backtab)
                                return
                            if (taWrap.isMono && !host.node.tabMovesFocus && !readOnly && event.key === Qt.Key_Tab
                                    && !(event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)))
                                return
                            const forward = event.key === Qt.Key_Tab && !(event.modifiers & Qt.ShiftModifier)
                            const next = taEdit.nextItemInFocusChain(forward)
                            if (next && next !== taEdit)
                                next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
                            event.accepted = true
                        }
                        onTextChanged: {
                            if (host.nodeId.length === 0) return
                            host.controller.setValue(host.nodeId, text, false)
                            if (activeFocus && taWrap.liveMode)
                                taLiveTimer.restart()
                        }
                        onActiveFocusChanged: {
                            if (!activeFocus && host.nodeId.length > 0) {
                                taLiveTimer.stop()
                                host.controller.setValue(host.nodeId, text, true, "change")
                            }
                        }

                        Text {
                            anchors.fill: parent
                            visible: taEdit.length === 0 && taEdit.preeditText.length === 0
                            text: String(host.prop("placeholder", ""))
                            textFormat: Text.PlainText
                            color: taField.out("placeholderColor", Theme.faint)
                            font: taEdit.font
                            wrapMode: Text.Wrap
                        }
                    }
                }

                ListScrollBar {
                    dpr: host.dpr
                    flickable: taFlick
                    anchors.right: parent.right
                    anchors.rightMargin: 2
                    anchors.top: taFlick.top
                    anchors.bottom: taFlick.bottom
                }
            }
        }
    }

    Component {
        id: toggleComp
        RowLayout {
            id: togRow
            readonly property string lbl: String(host.prop("label", ""))
            readonly property string desc: String(host.prop("description", ""))
            readonly property bool curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return Boolean(host.controller.values[host.nodeId])
                return Boolean(host.prop("value", false))
            }
            spacing: 12

            ColumnLayout {
                visible: togRow.lbl.length > 0 || togRow.desc.length > 0
                Layout.fillWidth: true
                spacing: 2

                Text {
                    visible: togRow.lbl.length > 0
                    Layout.fillWidth: true
                    text: togRow.lbl
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontBody
                    color: Theme.text
                    wrapMode: Text.Wrap
                }

                Text {
                    visible: togRow.desc.length > 0
                    Layout.fillWidth: true
                    text: togRow.desc
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontCaption
                    color: Theme.subtext
                    wrapMode: Text.Wrap
                }
            }

            ToggleSwitch {
                objectName: host.nodeId.length > 0 ? ("pluginUiToggle_" + host.nodeId) : ""
                dpr: host.dpr
                checked: togRow.curVal
                enabled: !Boolean(host.prop("disabled", false))
                Accessible.role: Accessible.CheckBox
                Accessible.name: togRow.lbl
                onToggled: (on) => {
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, on, true, "change")
                }
            }
        }
    }

    Component {
        id: checkboxComp
        Item {
            id: chkRoot
            readonly property string lbl: String(host.prop("label", ""))
            readonly property bool curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return Boolean(host.controller.values[host.nodeId])
                return Boolean(host.prop("value", false))
            }

            objectName: host.nodeId.length > 0 ? ("pluginUiCheckbox_" + host.nodeId) : ""
            enabled: !Boolean(host.prop("disabled", false))
            opacity: enabled ? 1 : 0.45
            activeFocusOnTab: host.tabFocus
            implicitWidth: chkRow.implicitWidth
            implicitHeight: Math.max(28, chkRow.implicitHeight)
            Accessible.role: Accessible.CheckBox
            Accessible.name: lbl
            Accessible.checked: curVal

            Keys.onSpacePressed: {
                if (host.nodeId.length > 0)
                    host.controller.setValue(host.nodeId, !curVal, true, "change")
            }

            property Item focusRing: null
            onActiveFocusChanged: {
                if (activeFocus && !focusRing)
                    focusRing = Qt.createComponent("FocusRing.qml").createObject(chkBox, { host: chkRoot }) as Item
            }

            Row {
                id: chkRow
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8

                Item {
                    id: chkBox
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.tok("checkSize", 18)
                    height: width

                    Hook {
                        anchors.fill: parent
                        part: Theme.toggle
                        kind: "check"
                        checked: chkRoot.curVal
                        hovered: chkArea.containsMouse
                        pressed: chkArea.pressed
                        dpr: host.dpr
                    }
                }

                Text {
                    visible: chkRoot.lbl.length > 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: chkRoot.lbl
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontBody
                    color: Theme.text
                }
            }

            MouseArea {
                id: chkArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, !chkRoot.curVal, true, "change")
                }
            }
        }
    }

    Component {
        id: choiceComp
        ColumnLayout {
            id: chWrap
            readonly property string lbl: String(host.prop("label", ""))
            readonly property var opts: host.asList(host.prop("options", []))
            readonly property string curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return String(host.controller.values[host.nodeId])
                return String(host.prop("value", ""))
            }
            readonly property int curIdx: Math.max(0, opts.findIndex(o => o && String(o.value) === curVal))

            spacing: 4

            Text {
                visible: chWrap.lbl.length > 0
                text: chWrap.lbl
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }

            ChoiceBox {
                id: combo
                objectName: host.nodeId.length > 0 ? ("pluginUiChoice_" + host.nodeId) : ""
                Layout.fillWidth: true
                Layout.minimumWidth: 160
                dpr: host.dpr
                enabled: !Boolean(host.prop("disabled", false))
                model: chWrap.opts.map(o => String(o.title || o.value || ""))
                currentIndex: chWrap.curIdx
                leftPadding: 12
                Accessible.name: chWrap.lbl
                contentItem: Text {
                    text: combo.displayText
                    textFormat: Text.PlainText
                    font: combo.font
                    color: combo.palette.buttonText
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                onActivated: (idx) => {
                    if (host.nodeId.length > 0 && idx >= 0 && idx < chWrap.opts.length)
                        host.controller.setValue(host.nodeId, String(chWrap.opts[idx].value), true, "change")
                }
            }
        }
    }

    Component {
        id: sliderComp
        ColumnLayout {
            id: slWrap
            readonly property string lbl: String(host.prop("label", ""))
            readonly property real curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return Number(host.controller.values[host.nodeId])
                return Number(host.prop("value", host.node.min || 0))
            }
            spacing: 4

            Text {
                visible: slWrap.lbl.length > 0
                text: slWrap.lbl
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }

            SettingSlider {
                objectName: host.nodeId.length > 0 ? ("pluginUiSlider_" + host.nodeId) : ""
                Layout.fillWidth: true
                dpr: host.dpr
                enabled: !Boolean(host.prop("disabled", false))
                label: slWrap.lbl
                from: Number(host.node.min || 0)
                to: Number(host.node.max !== undefined ? host.node.max : 100)
                stepSize: Number(host.node.step || 1)
                decimals: Number(host.node.decimals || 0)
                unit: String(host.node.unit || "")
                editable: Boolean(host.node.editable !== false)
                value: slWrap.curVal
                onPreviewed: (v) => {
                    if (host.nodeId.length > 0 && Boolean(host.node.live))
                        host.controller.setValue(host.nodeId, v, true, "change")
                }
                onCommitted: (v) => {
                    if (host.nodeId.length > 0)
                        host.controller.setValue(host.nodeId, v, true, "change")
                }
            }
        }
    }

    Component {
        id: filePickerComp
        ColumnLayout {
            id: fpWrap
            readonly property string lbl: String(host.prop("label", ""))
            readonly property string curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return String(host.controller.values[host.nodeId])
                return String(host.prop("value", ""))
            }
            spacing: 4

            Text {
                visible: fpWrap.lbl.length > 0
                text: fpWrap.lbl
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                InputBox {
                    id: fpBox
                    objectName: host.nodeId.length > 0 ? ("pluginUiFile_" + host.nodeId) : ""
                    Layout.fillWidth: true
                    dpr: host.dpr
                    enabled: !Boolean(host.prop("disabled", false))
                    placeholder: String(host.prop("placeholder", qsTr("选择文件…")))
                    clearable: true
                    Component.onCompleted: text = fpWrap.curVal
                    Connections {
                        target: host.controller
                        function onValuesChanged() {
                            if (!fpBox.inputFocused && fpBox.text !== fpWrap.curVal)
                                fpBox.text = fpWrap.curVal
                        }
                    }
                    onEditingFinished: if (host.nodeId.length > 0) host.controller.setValue(host.nodeId, text, true, "change")
                    onCleared: if (host.nodeId.length > 0) host.controller.setValue(host.nodeId, "", true, "change")
                }

                FlatButton {
                    dpr: host.dpr
                    enabled: !Boolean(host.prop("disabled", false))
                    text: qsTr("选择…")
                    onClicked: {
                        const exts = host.asList(host.node.extensions).map(e => String(e))
                        host.controller.pickFile(host.nodeId, String(host.node.dialogTitle || fpWrap.lbl), exts)
                    }
                }
            }
        }
    }

    Component {
        id: folderPickerComp
        ColumnLayout {
            id: dpWrap
            readonly property string lbl: String(host.prop("label", ""))
            readonly property string curVal: {
                if (host.nodeId.length > 0 && host.controller.values && host.controller.values[host.nodeId] !== undefined)
                    return String(host.controller.values[host.nodeId])
                return String(host.prop("value", ""))
            }
            spacing: 4

            Text {
                visible: dpWrap.lbl.length > 0
                text: dpWrap.lbl
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                InputBox {
                    id: dpBox
                    objectName: host.nodeId.length > 0 ? ("pluginUiFolder_" + host.nodeId) : ""
                    Layout.fillWidth: true
                    dpr: host.dpr
                    enabled: !Boolean(host.prop("disabled", false))
                    placeholder: String(host.prop("placeholder", qsTr("选择文件夹…")))
                    clearable: true
                    Component.onCompleted: text = dpWrap.curVal
                    Connections {
                        target: host.controller
                        function onValuesChanged() {
                            if (!dpBox.inputFocused && dpBox.text !== dpWrap.curVal)
                                dpBox.text = dpWrap.curVal
                        }
                    }
                    onEditingFinished: if (host.nodeId.length > 0) host.controller.setValue(host.nodeId, text, true, "change")
                    onCleared: if (host.nodeId.length > 0) host.controller.setValue(host.nodeId, "", true, "change")
                }

                FlatButton {
                    dpr: host.dpr
                    enabled: !Boolean(host.prop("disabled", false))
                    text: qsTr("选择…")
                    onClicked: host.controller.pickFolder(host.nodeId, String(host.node.dialogTitle || dpWrap.lbl))
                }
            }
        }
    }

    Component {
        id: settingRowComp
        RowLayout {
            id: srRoot
            readonly property string srTitle: String(host.prop("title", ""))
            readonly property string srDesc: String(host.prop("description", ""))
            spacing: 16
            Accessible.role: Accessible.Grouping
            Accessible.name: srTitle

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    visible: srRoot.srTitle.length > 0
                    Layout.fillWidth: true
                    text: srRoot.srTitle
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontBody
                    color: Theme.text
                    wrapMode: Text.Wrap
                }

                Text {
                    visible: srRoot.srDesc.length > 0
                    Layout.fillWidth: true
                    text: srRoot.srDesc
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontCaption
                    color: Theme.subtext
                    wrapMode: Text.Wrap
                }
            }

            PluginUiSlot {
                node: host.node.control
                controller: host.controller
                windowFrame: host.windowFrame
                dpr: host.dpr
                nodeComponent: host.nodeComponent
                Layout.alignment: Qt.AlignVCenter
                Layout.fillWidth: false
                Layout.preferredWidth: {
                    const c = host.node.control
                    if (!c) return -1
                    if (c.width) return Number(c.width)
                    if (c.type === "input" || c.type === "choice" || c.type === "file" || c.type === "folder")
                        return 220
                    if (c.type === "slider")
                        return 240
                    return -1
                }
            }
        }
    }

    Component {
        id: listComp
        PluginUiList {
            controller: host.controller
            node: host.node
            dpr: host.dpr
        }
    }
}
