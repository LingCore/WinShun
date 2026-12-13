pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// 打开 a model, 重置视图; whether the model is drawn as 线框, with the
// 网格 and 坐标轴, and with its 贴图. At the right, whether a double-click
// on a .fbx or .obj opens it here.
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
        Accessible.name: toolButton.text.length > 0 ? toolButton.text : toolButton.tip
        HoverHandler { id: hover }
        HoverTip { target: hover.hovered && toolButton.tip.length > 0 ? toolButton : null; text: toolButton.tip; dpr: bar.dpr }
    }

    // An icon that stays down while what it names is on: tinted, not filled
    // like a button that does something.
    component Switched: ToolButton {
        id: switched
        property bool active
        Layout.preferredWidth: 34
        Accessible.checkable: true
        Accessible.checked: switched.active
        Rectangle {
            z: -1
            anchors.fill: parent
            radius: Theme.chipRadius
            color: Theme.chipActive
            visible: switched.active && switched.enabled
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 16
        spacing: 2

        ToolButton {
            glyph: "ph:folder-open"
            text: qsTr("打开")
            tip: qsTr("打开模型文件（Ctrl+O）")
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
        Switched {
            glyph: "ph:cube-transparent"
            active: bar.wireframe
            enabled: bar.tool.hasModel
            tip: bar.wireframe ? qsTr("显示实体") : qsTr("线框：只看边，不看面")
            onClicked: bar.wireframeToggled()
        }
        Switched {
            glyph: "ph:grid-four"
            active: bar.grid
            enabled: bar.tool.hasModel
            tip: bar.grid ? qsTr("隐藏地面网格") : qsTr("显示地面网格")
            onClicked: bar.gridToggled()
        }
        Switched {
            glyph: "ph:arrows-out-cardinal"
            active: bar.axes
            enabled: bar.tool.hasModel
            tip: bar.axes ? qsTr("隐藏坐标轴") : qsTr("显示坐标轴")
            onClicked: bar.axesToggled()
        }
        Switched {
            glyph: "ph:image"
            active: bar.textures
            enabled: bar.tool.hasModel
            tip: bar.textures ? qsTr("不显示材质贴图") : qsTr("显示材质贴图")
            onClicked: bar.texturesToggled()
        }
        Item { Layout.fillWidth: true }
        Text {
            text: qsTr("双击 .fbx、.obj 在这里打开")
            font.pixelSize: Theme.fontCaption
            color: Theme.subtext
            Layout.rightMargin: 8
        }
        ToggleSwitch {
            dpr: bar.dpr
            word: false
            checked: bar.tool.opensFbx
            Accessible.name: qsTr("双击 .fbx、.obj 在这里打开")
            onToggled: (on) => bar.tool.setOpensFbx(on)
        }
    }
}
