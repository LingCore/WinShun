pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// 打开 a model, 重置视图; whether the model is drawn as 线框, with the
// 网格 and 坐标轴, and with its 贴图.
Item {
    id: bar

    required property ModelTool tool
    property real dpr: 1
    property bool wireframe
    property bool grid
    property bool axes
    property bool textures

    signal resetRequested()
    signal wireframeToggled()
    signal gridToggled()
    signal axesToggled()
    signal texturesToggled()

    implicitHeight: 52

    component ToolButton: FlatButton {
        id: toolButton
        property string tip
        dpr: bar.dpr
        flat: true
        role: "toolbar"
        Layout.preferredHeight: 32
        HoverHandler { id: hover }
        HoverTip { target: hover.hovered && toolButton.tip.length > 0 ? toolButton : null; text: toolButton.tip; dpr: bar.dpr }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        spacing: 2

        ToolButton {
            glyph: "ph:folder-open"
            text: qsTr("打开")
            tip: qsTr("打开 FBX 模型（Ctrl+O）")
            onClicked: bar.tool.openDialog()
        }
        ToolButton {
            glyph: "ph:arrow-counter-clockwise"
            text: qsTr("重置视图")
            tip: qsTr("回到打开模型时的角度（Home）")
            enabled: bar.tool.hasModel
            onClicked: bar.resetRequested()
        }
        Rectangle {
            Layout.preferredWidth: Theme.edge(bar.dpr)
            Layout.preferredHeight: 18
            Layout.leftMargin: 6
            Layout.rightMargin: 6
            color: Theme.divider
        }
        ToolButton {
            glyph: "ph:cube-transparent"
            highlighted: bar.wireframe
            enabled: bar.tool.hasModel
            tip: bar.wireframe ? qsTr("线框：只看边，不看面") : qsTr("以线框显示模型")
            onClicked: bar.wireframeToggled()
        }
        ToolButton {
            glyph: "ph:grid-four"
            highlighted: bar.grid
            enabled: bar.tool.hasModel
            tip: bar.grid ? qsTr("隐藏地面网格") : qsTr("显示地面网格")
            onClicked: bar.gridToggled()
        }
        ToolButton {
            glyph: "ph:arrows-out-cardinal"
            highlighted: bar.axes
            enabled: bar.tool.hasModel
            tip: bar.axes ? qsTr("隐藏坐标轴") : qsTr("显示坐标轴")
            onClicked: bar.axesToggled()
        }
        ToolButton {
            glyph: "ph:image"
            highlighted: bar.textures
            enabled: bar.tool.hasModel
            tip: bar.textures ? qsTr("不显示材质贴图") : qsTr("显示材质贴图")
            onClicked: bar.texturesToggled()
        }
        Item { Layout.fillWidth: true }
    }
}
