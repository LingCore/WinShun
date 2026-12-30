pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// Acyclic recursive host slot for PluginUiNode. Avoids static QML circular
// type dependencies while preserving Layout sizing and reactive bindings.
Item {
    id: slot

    required property var node
    required property PluginUiController controller
    required property WindowFrame windowFrame
    required property real dpr
    required property Component nodeComponent
    property bool inToolbar: false
    property bool inFooter: false
    property real availableWidth: 0

    readonly property string nodeType: node && node.type ? String(node.type) : ""
    readonly property bool nodeFill: Boolean(node && node.fill)
    readonly property int explicitW: node && node.width ? Number(node.width) : 0
    readonly property int explicitH: node && node.height ? Number(node.height) : 0

    visible: inner.item ? inner.item.visible : true
    implicitWidth: explicitW > 0 ? explicitW : (inner.item ? inner.item.implicitWidth : 0)
    implicitHeight: visible ? (explicitH > 0 ? explicitH : (inner.item ? inner.item.implicitHeight : 0)) : 0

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
        id: inner
        anchors.fill: parent
        active: slot.node !== null && slot.node !== undefined && slot.nodeComponent !== null
        sourceComponent: slot.nodeComponent
    }

    Binding { target: inner.item; property: "controller"; value: slot.controller; when: inner.item !== null }
    Binding { target: inner.item; property: "windowFrame"; value: slot.windowFrame; when: inner.item !== null }
    Binding { target: inner.item; property: "dpr"; value: slot.dpr; when: inner.item !== null }
    Binding { target: inner.item; property: "nodeComponent"; value: slot.nodeComponent; when: inner.item !== null }
    Binding { target: inner.item; property: "inToolbar"; value: slot.inToolbar; when: inner.item !== null }
    Binding { target: inner.item; property: "inFooter"; value: slot.inFooter; when: inner.item !== null }
    Binding { target: inner.item; property: "availableWidth"; value: slot.availableWidth; when: inner.item !== null }
    Binding { target: inner.item; property: "node"; value: slot.node; when: inner.item !== null }
}
