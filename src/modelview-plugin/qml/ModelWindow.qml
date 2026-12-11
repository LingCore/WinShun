pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// The model preview: a tab per open file, the model turned with the mouse,
// what it is at the foot. A .fbx dropped or opened in Explorer comes here too.
Window {
    id: window

    required property ModelTool tool
    required property WindowFrame frame
    property real dpr: Screen.devicePixelRatio
    property bool wireframe: false
    property bool grid: true
    property bool axes: true
    property bool textures: true

    objectName: "modelWindow"
    width: 1080
    height: 720
    minimumWidth: 560
    minimumHeight: 400
    color: Theme.page
    flags: Qt.Window | Qt.FramelessWindowHint
    title: window.tool.fileName.length > 0 ? window.tool.fileName + " - " + qsTr("模型预览") : qsTr("模型预览")

    function closeCurrent() {
        if (window.tool.tabs.length > 1)
            window.tool.closeTab(window.tool.currentIndex)
        else
            window.close()
    }

    Shortcut {
        sequences: [StandardKey.Open]
        onActivated: window.tool.openDialog()
    }
    Shortcut {
        sequences: [StandardKey.Close]
        onActivated: window.closeCurrent()
    }
    Shortcut {
        sequence: "Ctrl+Tab"
        onActivated: window.tool.nextTab(1)
    }
    Shortcut {
        sequence: "Ctrl+Shift+Tab"
        onActivated: window.tool.nextTab(-1)
    }
    Shortcut {
        sequence: "Home"
        onActivated: view.resetView()
    }

    TitleBar {
        id: titleBar
        width: parent.width
        frame: window.frame
        title: window.title + " - Win顺"
    }
    ModelToolbar {
        id: toolbar
        objectName: "modelToolbar"
        anchors.top: titleBar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        dpr: window.dpr
        tool: window.tool
        wireframe: window.wireframe
        grid: window.grid
        axes: window.axes
        textures: window.textures
        onResetRequested: view.resetView()
        onWireframeToggled: window.wireframe = !window.wireframe
        onGridToggled: window.grid = !window.grid
        onAxesToggled: window.axes = !window.axes
        onTexturesToggled: window.textures = !window.textures
    }
    Hook {
        id: toolbarSeam
        anchors.top: toolbar.bottom
        width: parent.width
        height: toolbarSeam.out("thickness", Theme.edge(window.dpr))
        part: Theme.separator
        dpr: window.dpr
    }

    Item {
        id: tabs
        objectName: "modelTabs"
        visible: window.tool.tabs.length > 1
        anchors.top: toolbarSeam.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: visible ? 38 : 0

        ListView {
            id: tabList
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            orientation: ListView.Horizontal
            spacing: 4
            clip: true
            model: window.tool.tabs
            boundsBehavior: Flickable.StopAtBounds
            delegate: Rectangle {
                id: chip
                required property int index
                required property var modelData
                width: Math.min(240, label.implicitWidth + (modelData.failed ? 46 : 34))
                height: 28
                radius: Theme.chipRadius
                color: index === window.tool.currentIndex ? Theme.chipActive
                    : hover.hovered ? Theme.chipHover : Theme.chipRest
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                    onClicked: (mouse) => {
                        if (mouse.button === Qt.MiddleButton)
                            window.tool.closeTab(chip.index)
                        else
                            window.tool.currentIndex = chip.index
                    }
                }
                Text {
                    id: label
                    anchors.left: parent.left
                    anchors.leftMargin: chip.modelData.failed ? 26 : 10
                    anchors.right: closeGlyph.left
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    text: chip.modelData.title
                    elide: Text.ElideMiddle
                    font.pixelSize: Theme.fontCaption
                    color: index === window.tool.currentIndex ? Theme.text : Theme.subtext
                }
                Glyph {
                    visible: chip.modelData.failed
                    anchors.left: parent.left
                    anchors.leftMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: "ph:warning-circle"
                    size: 14
                    color: Theme.danger
                }
                Glyph {
                    id: closeGlyph
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: "ph:x"
                    size: 12
                    color: closeArea.containsMouse ? Theme.text : Theme.faint
                    MouseArea {
                        id: closeArea
                        anchors.fill: parent
                        anchors.margins: -6
                        onClicked: window.tool.closeTab(chip.index)
                    }
                }
                HoverHandler { id: hover }
            }
        }
        Hook {
            id: tabsSeam
            anchors.bottom: parent.bottom
            width: parent.width
            height: tabsSeam.out("thickness", Theme.edge(window.dpr))
            part: Theme.separator
            dpr: window.dpr
        }
    }

    Item {
        id: viewport
        objectName: "modelView"
        anchors.top: tabs.bottom
        anchors.bottom: footer.top
        anchors.left: parent.left
        anchors.right: parent.right

        ModelView {
            id: view
            anchors.fill: parent
            tool: window.tool
            background: Theme.page
            wireframe: window.wireframe
            grid: window.grid
            axes: window.axes
            textures: window.textures
        }

        Text {
            anchors.centerIn: parent
            visible: window.tool.loading && !window.tool.hasModel
            text: qsTr("正在读取模型…")
            font.pixelSize: Theme.fontCaption
            color: Theme.subtext
        }

        Column {
            objectName: "modelEmpty"
            anchors.centerIn: parent
            spacing: 12
            visible: !window.tool.hasModel && !window.tool.loading && window.tool.error.length === 0
            Glyph {
                anchors.horizontalCenter: parent.horizontalCenter
                glyph: "ph:cube-transparent"
                size: 52
                color: Theme.faint
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("打开或拖入 FBX 模型")
                font.pixelSize: Theme.fontTitle
                color: Theme.text
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("左键旋转 · 右键平移 · 滚轮缩放")
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }
            FlatButton {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("打开模型…")
                glyph: "ph:folder-open"
                highlighted: true
                dpr: window.dpr
                onClicked: window.tool.openDialog()
            }
        }

        Column {
            objectName: "modelError"
            anchors.centerIn: parent
            spacing: 10
            width: Math.min(parent.width - 96, 460)
            visible: window.tool.error.length > 0
            Glyph {
                anchors.horizontalCenter: parent.horizontalCenter
                glyph: "ph:warning-circle"
                size: 32
                color: Theme.danger
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: window.tool.fileName
                font.pixelSize: Theme.fontBody
                font.weight: Theme.fontStrong
                color: Theme.text
                elide: Text.ElideMiddle
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: window.tool.error
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontCaption
                color: Theme.subtext
            }
            FlatButton {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("打开其他模型…")
                glyph: "ph:folder-open"
                dpr: window.dpr
                onClicked: window.tool.openDialog()
            }
        }
    }

    Rectangle {
        id: footer
        objectName: "modelFooter"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 34
        color: Theme.background
        Hook {
            id: footerSeam
            width: parent.width
            height: footerSeam.out("thickness", Theme.edge(window.dpr))
            part: Theme.separator
            dpr: window.dpr
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            spacing: 8
            Text {
                id: status
                Layout.fillWidth: true
                elide: Text.ElideRight
                font.pixelSize: Theme.uiCaption
                color: window.tool.error.length > 0 ? Theme.danger : Theme.subtext
                text: window.tool.loading ? qsTr("正在读取 %1…").arg(window.tool.fileName)
                    : window.tool.error.length > 0 ? window.tool.error
                    : window.tool.hasModel ? [window.tool.summary, qsTr("左键旋转 · 右键平移 · 滚轮缩放 · 双击回到初始角度")].join(" · ")
                    : qsTr("把 FBX 文件拖进窗口，或点「打开」")
                HoverHandler { id: statusHover }
                HoverTip { target: statusHover.hovered && status.truncated ? status : null; text: status.text; dpr: window.dpr; maxWidth: 560 }
            }
        }
    }

    DropArea {
        anchors.fill: parent
        onEntered: (drag) => drag.accepted = drag.hasUrls
        onDropped: (drop) => {
            if (!drop.hasUrls)
                return
            let opened = false
            for (let i = 0; i < drop.urls.length; ++i)
                opened = window.tool.openFile(drop.urls[i]) || opened
            if (opened)
                drop.acceptProposedAction()
        }
    }
    WindowEdge { anchors.fill: parent; fill: Theme.page }
}
