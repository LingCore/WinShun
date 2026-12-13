import QtQuick
import WinShun

// The author LingCore's avatar: a chibi holding a cursor. It pops up to say
// hello whenever AuthorClock plays (each time the page opens) and sways
// gently, at one slow pace, while the page is open and in front. Under
// the pointer it grows and holds still. Pressed, it plays a short sound
// (resources/gleaning/ikun.mp3) and beats along: it swells at each loud
// moment and settles between them. Every press bumps it at once; one
// while the sound plays lets it play on, so a quick series of presses
// neither piles up sounds nor stutters on the first moment of it. Without
// the sound (no Media Foundation), a press replays the hello. With Windows'
// animation effects off it stays still. The picture comes with its ring and
// shadow (resources/gleaning/avatar.png: a 56 px circle in 96 px).
Item {
    id: avatar

    property real size: 70
    readonly property real t: AuthorClock.elapsed
    readonly property bool lively: SystemTheme.animations && visible
    property bool awake: Window.active // it sways only in the window in front, as the sky behind moves
    readonly property bool beating: clip.playing || beat !== 1
    property real beat: 1 // the scale the sound gives it; exactly 1 at rest
    // 15% larger under the pointer.
    property real lift: area.containsMouse && SystemTheme.animations ? 1.15 : 1
    Behavior on lift {
        NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
    }
    // The sway: 6° each way, there and back in 2.4 s, around the bottom.
    // Its amount fades in over 1.2 s when the page opens or the pointer
    // leaves, and out in a quarter second under the pointer, while the
    // phase runs on, so it never jumps.
    property real swayPhase: 0 // radians
    property real swayAmount: 0 // 0 to 1

    // 0.6 to full size in 0.45 s, overshooting a little.
    function popScale(t) {
        const p = Math.min(Math.max(t / 0.45, 0), 1), s = 1.9
        return 0.6 + 0.4 * (1 + (s + 1) * Math.pow(p - 1, 3) + s * Math.pow(p - 1, 2))
    }

    // Once still (the pop over, no sway, sound or pointer), the picture snaps
    // to exactly upright and full size, drawn pixel for pixel, rather than
    // staying soft through the clock's last, motionless seconds.
    readonly property bool posing: t < 0.45
    readonly property bool moving: posing || beat !== 1 || lift !== 1 || swayAmount !== 0

    implicitWidth: size
    implicitHeight: size

    SoundClip {
        id: clip
        source: ":/qt/qml/WinShun/gleaning/ikun.mp3"
    }

    // Decoded when the page opens, so that the first press plays at once.
    // Silent as soon as the page is left; closing the window leaves it (SettingsWindow.resetForReopen).
    onVisibleChanged: {
        if (visible) {
            swayPhase = 0
            swayAmount = 0
            clip.prepare()
        } else {
            clip.stop()
        }
    }

    // Moves the sway and the beat on by dt seconds. The sound: up to a fifth
    // larger at its loudest, quiet moments counting for little. It swells
    // within a few frames and shrinks at a steady pace (from the largest in a
    // sixth of a second), so it never jumps and lands on exactly 1 when the
    // sound ends.
    function advance(dt) {
        const sway = lively && awake && !area.containsMouse ? 1 : 0
        swayAmount = sway > swayAmount ? Math.min(sway, swayAmount + dt / 1.2) : Math.max(sway, swayAmount - dt / 0.25)
        swayPhase = (swayPhase + dt * 2 * Math.PI / 2.4) % (2 * Math.PI)

        const target = clip.playing && SystemTheme.animations ? 1 + 0.2 * Math.pow(clip.level(), 1.5) : 1
        beat = target > beat ? beat + (target - beat) * Math.min(1, dt * 30) : Math.max(target, beat - dt * 1.5)
    }

    // The beat follows the display. Swaying alone moves at the sky's 30 a
    // second (GleaningScene): at the display's rate the whole window was drawn
    // again 240 times a second on a 240 Hz laptop (GitHub #690's diagnostics).
    FrameAnimation {
        running: avatar.beating
        onTriggered: avatar.advance(frameTime)
    }
    Timer {
        interval: 33
        repeat: true
        running: !avatar.beating && ((avatar.lively && avatar.awake) || avatar.swayAmount !== 0)
        onTriggered: avatar.advance(interval / 1000)
    }

    Item {
        anchors.fill: parent
        transform: [
            Scale {
                origin.x: avatar.width / 2
                origin.y: avatar.height / 2
                xScale: avatar.moving ? avatar.popScale(avatar.t) * avatar.beat * avatar.lift : 1
                yScale: xScale
            },
            Rotation { // around the bottom, like a head tilting
                origin.x: avatar.width / 2
                origin.y: avatar.height
                angle: avatar.swayAmount !== 0 ? 6 * avatar.swayAmount * Math.sin(avatar.swayPhase) : 0
            }
        ]

        // Still (animation effects off), it is loaded at exactly the whole
        // device pixels it covers: for a PNG, sourceSize is in image pixels
        // (only image providers, SVG and PDF take it in logical pixels), and
        // it is sampled unsmoothed: smoothly it would blur wherever it sits
        // on a half pixel. Nudged off the exact half pixel, where the nearest
        // sample is a tie (see ResultRow). Lively, it is nearly always turned
        // or scaled: loaded at 1.4 times that, enough for the largest it gets
        // (1.15 × 1.2), and drawn smoothly from mipmaps.
        Image {
            readonly property real dpr: Screen.devicePixelRatio
            readonly property int pixels: Math.round(avatar.size * 96 / 56 * dpr)
            readonly property int loaded: SystemTheme.animations ? Math.round(pixels * 1.4) : pixels

            anchors.centerIn: parent
            anchors.horizontalCenterOffset: 1 / 64
            anchors.verticalCenterOffset: 1 / 64
            width: pixels / dpr
            height: width
            source: "qrc:/qt/qml/WinShun/gleaning/avatar.png"
            sourceSize.width: loaded
            sourceSize.height: loaded
            smooth: avatar.moving
            mipmap: SystemTheme.animations
        }
    }

    // On press, not click: of quick presses, a double click's second one
    // never sends clicked.
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onPressed: {
            if (!clip.available) {
                AuthorClock.play()
                return
            }
            if (SystemTheme.animations)
                avatar.beat = Math.max(avatar.beat, 1.1) // felt before the sound is heard
            clip.play()
        }
    }
}
