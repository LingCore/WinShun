pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import WinShun

// The model preview: a tab per open file, the model turned with the mouse,
// what it is at the foot. A model file dropped or opened in Explorer comes
// here too.
Window {
    id: window

    required property ModelTool tool
    required property WindowFrame frame
    property real dpr: Screen.devicePixelRatio
    property bool wireframe: false
    property bool grid: true
    property bool axes: true
    property bool textures: true
    property string said // a passing word in the footer: what a switch just did

    objectName: "modelWindow"
    width: 1080
    height: 720
    minimumWidth: 640
    minimumHeight: 420
    color: Theme.page
    flags: Qt.Window | Qt.FramelessWindowHint
    title: window.tool.fileName.length > 0 ? window.tool.fileName + " - " + qsTr("模型预览") : qsTr("模型预览")

    function say(words) {
        window.said = words
        saidTimer.restart()
    }
    function closeCurrent() {
        if (window.tool.tabs.length > 1)
            window.tool.closeTab(window.tool.currentIndex)
        else
            window.close()
    }

    Timer {
        id: saidTimer
        interval: 12000
        onTriggered: window.said = ""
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
        sequence: "Esc"
        onActivated: window.close()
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

            // The shown tab stays in sight when there are more than fit.
            function showCurrent() {
                if (window.tool.currentIndex >= 0)
                    tabList.positionViewAtIndex(window.tool.currentIndex, ListView.Contain)
            }

            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            orientation: ListView.Horizontal
            spacing: 4
            clip: true
            model: window.tool.tabs
            boundsBehavior: Flickable.StopAtBounds
            onCountChanged: Qt.callLater(tabList.showCurrent)
            Connections {
                target: window.tool
                function onCurrentIndexChanged() { Qt.callLater(tabList.showCurrent) }
            }
            delegate: Rectangle {
                id: chip
                required property int index
                required property var modelData
                readonly property bool current: chip.index === window.tool.currentIndex
                anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                width: Math.min(240, label.implicitWidth + (chip.modelData.failed ? 54 : 38))
                height: 28
                radius: Theme.chipRadius
                color: chip.current ? Theme.chipActive : hover.hovered ? Theme.chipHover : Theme.chipRest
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
                Glyph {
                    visible: chip.modelData.failed
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: "ph:warning-circle"
                    size: 14
                    color: Theme.danger
                }
                Text {
                    id: label
                    anchors.left: parent.left
                    anchors.leftMargin: chip.modelData.failed ? 26 : 10
                    anchors.right: closeGlyph.left
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    text: chip.modelData.title
                    elide: Text.ElideMiddle
                    font.pixelSize: Theme.fontCaption
                    color: chip.current ? Theme.text : Theme.subtext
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
                        hoverEnabled: true
                        onClicked: window.tool.closeTab(chip.index)
                    }
                }
                HoverHandler { id: hover }
                HoverTip { target: hover.hovered ? chip : null; text: chip.modelData.path; dpr: window.dpr; maxWidth: 560 }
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
        anchors.top: tabs.visible ? tabs.bottom : toolbarSeam.bottom
        anchors.bottom: footer.top
        anchors.left: parent.left
        anchors.right: parent.right

        ModelView {
            id: view
            objectName: "modelRender"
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
            visible: window.tool.tabs.length === 0
            Glyph {
                anchors.horizontalCenter: parent.horizontalCenter
                glyph: "ph:cube-transparent"
                size: 52
                color: Theme.faint
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("打开或拖入模型文件")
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

        // The file could not be read, or read but not drawn.
        Column {
            id: problem
            readonly property string why: window.tool.error.length > 0 ? window.tool.error : view.failure
            objectName: "modelError"
            anchors.centerIn: parent
            spacing: 10
            width: Math.min(parent.width - 96, 460)
            visible: problem.why.length > 0
            Glyph {
                anchors.horizontalCenter: parent.horizontalCenter
                glyph: "ph:warning-circle"
                size: 32
                color: Theme.danger
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: window.tool.fileName
                font.pixelSize: Theme.fontBody
                font.weight: Theme.fontStrong
                color: Theme.text
                elide: Text.ElideMiddle
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: problem.why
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
            Glyph {
                visible: window.said.length === 0 && window.tool.warning.length > 0
                glyph: "ph:warning-circle"
                size: 14
                color: Theme.caution
            }
            Text {
                id: status
                Layout.fillWidth: true
                elide: Text.ElideRight
                font.pixelSize: Theme.uiCaption
                color: window.said.length > 0 ? Theme.text : Theme.subtext
                text: window.said.length > 0 ? window.said
                    : window.tool.loading ? qsTr("正在读取 %1…").arg(window.tool.fileName)
                    : window.tool.warning.length > 0 ? window.tool.warning + " · " + window.tool.summary
                    : window.tool.summary
                HoverHandler { id: statusHover }
                HoverTip { target: statusHover.hovered && status.truncated ? status : null; text: status.text; dpr: window.dpr; maxWidth: 560 }
            }
            // The mouse's three jobs, where there is room beside the counts.
            Text {
                id: mouseHint
                visible: window.tool.hasModel && window.said.length === 0
                    && status.implicitWidth + mouseHint.implicitWidth + 64 < footer.width
                text: qsTr("左键旋转 · 右键平移 · 滚轮缩放 · 双击复位")
                font.pixelSize: Theme.uiCaption
                color: Theme.faint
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
