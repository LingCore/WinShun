pragma ComponentBehavior: Bound
import QtQuick
import WinShun

// 复制下载地址, beside a model's 从本地安装 button (GitHub #595): the address
// of what that button takes, for a computer that cannot go online: fetched
// on one that can, carried over and installed from the file. The host copies
// on clicked; the button says so for a moment, and `tip` tells the whole
// way on hover.
FlatButton {
    id: button

    property string tip

    flat: true
    text: copied.running ? qsTr("已复制") : qsTr("复制下载地址")
    // As wide as its longer words: it does not shrink under the pointer.
    width: Math.max(implicitWidth, Math.ceil(resting.advanceWidth) + 24)
    onClicked: copied.restart()

    TextMetrics {
        id: resting
        text: qsTr("复制下载地址")
        font.pixelSize: button.fontSize
    }
    Timer {
        id: copied
        interval: 1600
    }
    HoverTip {
        target: button.hovered ? button : null
        essential: true
        maxWidth: 360
        dpr: button.dpr
        text: button.tip
    }
}
