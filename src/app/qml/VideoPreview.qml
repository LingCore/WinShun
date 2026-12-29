pragma ComponentBehavior: Bound

import QtQuick
import WinShun

// A video in the preview (FilePreview.Video): played by Windows (VideoView),
// the shell's thumbnail until its first frame is up. Under it a bar: play or
// pause, where it is (a click or a drag goes there), its length, the sound
// (the speaker mutes; a click, a drag or the wheel on the track sets it). A
// click on the picture plays or pauses. One Windows cannot play (no decoder
// for it here, or a damaged file): says so, without the bar.
// A sound (FilePreview.Audio) is played the same way, with the same bar; in
// the picture's place its cover (a note where it has none) and its tags.
Item {
    id: root

    required property FilePreview preview
    required property real dpr
    readonly property bool audio: preview.kind === FilePreview.Audio
    readonly property bool shown: preview.kind === FilePreview.Video || audio

    function onPixel(v) { return Math.round(v * dpr) / dpr }
    function clock(seconds) {
        const s = Math.max(0, Math.floor(seconds))
        const two = (n) => (n < 10 ? "0" : "") + n
        return s >= 3600 ? Math.floor(s / 3600) + ":" + two(Math.floor(s / 60) % 60) + ":" + two(s % 60)
                         : Math.floor(s / 60) + ":" + two(s % 60)
    }

    visible: shown

    Item {
        id: screen
        anchors.fill: parent
        anchors.bottomMargin: bar.visible ? bar.height + (audioNote.visible ? audioNote.height : 0) : 0

        Image {
            id: poster
            anchors.fill: parent
            anchors.margins: 8
            visible: !root.audio && !video.hasFrame && video.status !== VideoView.Failed && status === Image.Ready
            source: root.shown && !root.audio ? root.preview.imageUrl : ""
            fillMode: Image.PreserveAspectFit
            cache: false
            smooth: true
            mipmap: true
        }
        VideoView {
            id: video
            objectName: "previewVideo"
            anchors.fill: parent
            anchors.margins: 8
            audioOnly: root.audio
            source: root.shown ? root.preview.source : ""
        }
        // A sound: its cover, or a note on a plain tile, and its title, artist and album.
        Column {
            id: sound
            objectName: "previewAudio"
            visible: root.audio && video.status !== VideoView.Failed
            anchors.centerIn: parent
            width: Math.min(parent.width - 32, 440)
            spacing: 16

            Item {
                id: art
                anchors.horizontalCenter: parent.horizontalCenter
                readonly property real side: root.onPixel(Math.max(64, Math.min(200, screen.height - tags.height - sound.spacing - 32)))
                width: side
                height: side

                Rectangle {
                    anchors.fill: parent
                    visible: cover.status !== Image.Ready
                    radius: 8
                    color: Theme.tagFill
                }
                Glyph {
                    anchors.centerIn: parent
                    visible: cover.status !== Image.Ready
                    size: 48
                    iconName: "music-notes"
                    color: Theme.subtext
                }
                Image {
                    id: cover
                    objectName: "previewAudioCover"
                    anchors.fill: parent
                    source: root.audio ? root.preview.imageUrl : ""
                    fillMode: Image.PreserveAspectFit
                    cache: false
                    smooth: true
                    mipmap: true
                }
            }
            Grid {
                id: tags
                anchors.horizontalCenter: parent.horizontalCenter
                columns: 2
                columnSpacing: 16
                rowSpacing: 6

                Repeater {
                    model: root.audio ? root.preview.facts : []
                    delegate: Text {
                        required property var modelData
                        required property int index
                        text: modelData
                        textFormat: Text.PlainText
                        color: index % 2 === 0 ? Theme.subtext : Theme.text
                        font.pixelSize: Theme.uiBody
                        horizontalAlignment: index % 2 === 0 ? Text.AlignRight : Text.AlignLeft
                        width: index % 2 === 0 ? implicitWidth : Math.min(implicitWidth, sound.width - 96)
                        elide: Text.ElideRight
                    }
                }
            }
        }
        Column {
            id: failedBox
            objectName: "previewVideoFailed"
            anchors.centerIn: parent
            width: Math.min(parent.width - 32, 460)
            spacing: 12
            visible: video.status === VideoView.Failed
            Accessible.role: Accessible.Grouping

            Text {
                width: parent.width
                text: video.errorDetail.length > 0
                    ? video.errorDetail
                    : (root.audio ? qsTr("播放不了这个音频：这台电脑没有它的解码器，或者文件已损坏")
                                  : qsTr("播放不了这个视频：这台电脑没有它的解码器，或者文件已损坏"))
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: Theme.faint
                font.pixelSize: Theme.uiBody
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 8
                visible: video.canInstallPlugin || video.canExportDiagnostics

                FlatButton {
                    objectName: "previewInstallMediaPlugin"
                    visible: video.canInstallPlugin
                    dpr: root.dpr
                    height: 32
                    text: qsTr("安装「媒体预览增强」插件")
                    Accessible.name: text
                    onClicked: video.openMediaPlugin()
                }
                FlatButton {
                    objectName: "previewMediaExportDiagnostics"
                    visible: video.canExportDiagnostics
                    dpr: root.dpr
                    flat: true
                    height: 32
                    enabled: !root.preview.diagnosticsBusy
                    text: root.preview.diagnosticsBusy ? qsTr("正在导出…") : qsTr("导出诊断")
                    Accessible.name: text
                    onClicked: root.preview.exportDiagnostics()
                }
            }
        }
        TapHandler {
            enabled: video.status !== VideoView.Failed
            onTapped: video.togglePlay()
        }
    }

    Text {
        id: audioNote
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 12
        anchors.bottom: bar.top
        anchors.bottomMargin: 0
        visible: video.status === VideoView.Ready && text.length > 0
        text: video.errorDetail
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        horizontalAlignment: Text.AlignHCenter
        color: Theme.subtext
        font.pixelSize: Theme.uiCaption
        Accessible.role: Accessible.StaticText
        Accessible.name: text
    }
    Item {
        id: bar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: 4
        anchors.rightMargin: 12
        height: 40
        visible: video.status !== VideoView.Failed

        FlatButton {
            id: playButton
            objectName: "previewVideoPlay"
            dpr: root.dpr
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: 32
            height: 32
            flat: true
            keyboardActivation: false
            glyph: video.playing ? "ph-fill:pause" : video.ended ? "ph:arrow-counter-clockwise" : "ph-fill:play"
            Accessible.name: video.playing ? qsTr("暂停") : qsTr("播放")
            onClicked: video.togglePlay()
        }
        Text {
            id: now
            anchors.left: playButton.right
            anchors.leftMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            text: root.clock(seek.dragging ? seek.ratio * video.duration : video.position)
            color: Theme.text
            font.pixelSize: Theme.uiCaption
            font.features: { "tnum": 1 }
        }
        Track {
            id: seek
            objectName: "previewVideoSeek"
            dpr: root.dpr
            anchors.left: now.right
            anchors.leftMargin: 10
            anchors.right: length.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            value: video.duration > 0 ? video.position / video.duration : 0
            Accessible.name: qsTr("播放进度")
            onMoved: (ratio) => video.seek(ratio * video.duration)
        }
        Text {
            id: length
            anchors.right: speaker.left
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            text: video.duration > 0 ? root.clock(Math.round(video.duration)) : "--:--" // rounded, as the header's
            color: Theme.subtext
            font.pixelSize: Theme.uiCaption
            font.features: { "tnum": 1 }
        }
        FlatButton {
            id: speaker
            objectName: "previewVideoMute"
            dpr: root.dpr
            anchors.right: loudness.left
            anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            width: 32
            height: 32
            flat: true
            keyboardActivation: false
            glyph: video.muted ? "ph:speaker-x" : video.volume < 0.5 ? "ph:speaker-low" : "ph:speaker-high"
            Accessible.name: video.muted ? qsTr("取消静音") : qsTr("静音")
            onClicked: video.muted = !video.muted
        }
        Track {
            id: loudness
            objectName: "previewVideoVolume"
            dpr: root.dpr
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: 72
            value: video.muted ? 0 : video.volume
            Accessible.name: qsTr("音量")
            function adjust(v, restore) {
                if (v <= Number.EPSILON) {
                    video.muted = true
                    // Restore the level before the drag, not the last pixel near zero.
                    if (restore > 0)
                        video.volume = restore
                } else {
                    video.volume = v
                    video.muted = false
                }
            }
            onMoved: (ratio) => adjust(ratio, startValue)
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: (event) => {
                    loudness.adjust(loudness.value + event.angleDelta.y / 120 * 0.05, 0)
                }
            }
        }
    }

    // A thin track filled with the accent up to a round thumb (shown under
    // the pointer and while dragged), as the settings' sliders.
    component Track: Item {
        id: track
        required property real dpr
        property real value: 0 // 0 to 1
        property real startValue: 0
        readonly property bool dragging: area.pressed
        readonly property real ratio: dragging ? area.ratio : value
        signal moved(real ratio)

        implicitHeight: 24
        Accessible.role: Accessible.Slider

        function onPixel(v) { return Math.round(v * dpr) / dpr }

        Rectangle {
            id: rail
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            height: track.onPixel(4)
            radius: height / 2
            color: Theme.track
        }
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: track.onPixel(Math.max(rail.height, track.width * Math.max(0, Math.min(1, track.ratio))))
            height: rail.height
            radius: rail.radius
            color: Theme.accentFill
        }
        Rectangle {
            visible: area.containsMouse || area.pressed
            x: track.onPixel(track.width * Math.max(0, Math.min(1, track.ratio)) - width / 2)
            anchors.verticalCenter: parent.verticalCenter
            width: 12
            height: 12
            radius: 6
            color: Theme.accentFill
            border.width: 2
            border.color: Theme.card
        }
        MouseArea {
            id: area
            property real ratio: 0
            function follow(x) {
                ratio = Math.max(0, Math.min(1, x / track.width))
                track.moved(ratio)
            }
            anchors.fill: parent
            anchors.topMargin: -6
            anchors.bottomMargin: -6
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onPressed: (mouse) => {
                track.startValue = track.value
                follow(mouse.x)
            }
            onPositionChanged: (mouse) => { if (pressed) follow(mouse.x) }
        }
    }
}
