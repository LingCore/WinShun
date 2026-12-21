pragma ComponentBehavior: Bound
import QtQuick

// Stratified corner-feathered holiday window body: extends the flat warm base
// color seamlessly across the center while anchoring feathered high-DPI corner
// artworks (extracted directly from the 2K masters) into each corner at uniform
// aspect ratio. Works cleanly across every window proportion — ultra-wide
// single bar (760x56), short 3-row list (760x295), apps grid (760x635), narrow
// clipboard (480x640), and wide panel (1100x720+) — with zero seams, zero
// repetition, zero distortion, and high center text legibility.
Item {
    id: frame

    property string paint: "all"
    property color fill: "transparent"
    property bool active: true
    property bool maximized: false
    property real dpr: 1
    property QtObject look: null

    readonly property bool ownTone: !look || fill.a === 0 || Qt.colorEqual(fill, look.background)
    readonly property color baseTone: !look ? "transparent" : ownTone ? look.background : fill
    readonly property bool compactBar: height > 0 && height < 140
    readonly property real scaleW: Math.min(1.06, Math.max(0.56, width / 760))
    // One size and one strength for the corners at every height, by the width
    // alone: the search box grows and shrinks as the scope changes (全部, 文件,
    // 内容, 应用) and as words are typed, and corners that went by the height
    // changed under the user's eyes. The search row and the strip, where the
    // top ones stand, have Theme.layer over them at every height.
    readonly property real cornerScale: Math.min(scaleW, 0.72)
    // Kept under the words, tiles, filters and toolbar icons (a watercolour
    // wash in light, a hearth glow in dark).
    readonly property real artOpacity: !look ? 0
        : ownTone ? (look.bgArtOpacity !== undefined ? look.bgArtOpacity : (look.dark ? 0.44 : 0.38))
        : 0.24
    readonly property bool hasGradient: ownTone && look !== null && look.bgGradTop !== undefined
    readonly property bool hasSnowDots: ownTone && look !== null && look.bgSnowDots === true
    // The search row and the strip under it (logical px): the bottom's
    // pictures and dots keep out of them, as the gradient's top keeps to
    // pixels, so the top looks the same at every height.
    readonly property real chrome: 96
    // The gradient's colour `y` px down with the two tints worked into it, one
    // layer instead of three, in pixels from the top (as a share of the height
    // the top changed as the box grew): the top colour turned into the middle
    // one by midPx, as a row or two had it, the top tint gone by tintPx; the
    // bottom tint coming in over the last tintPx.
    readonly property real tintPx: 34
    readonly property real midPx: 112
    function shade(y: real): color {
        if (!hasGradient)
            return baseTone
        const upper = y < midPx
        const from = upper ? look.bgGradTop : look.bgGradMid
        const to = upper ? look.bgGradMid : look.bgGradBot
        const part = upper ? y / midPx : (y - midPx) / Math.max(1, height - midPx)
        const plain = Qt.rgba(from.r + (to.r - from.r) * part, from.g + (to.g - from.g) * part, from.b + (to.b - from.b) * part, 1)
        // Held to 0..1: as the height changes a stop may ask with the place it had (below the new bottom).
        const top = look.bgTintTR === undefined ? 0 : Math.min(1, Math.max(0, 1 - y / tintPx))
        const bottom = look.bgTintBL === undefined || compactBar ? 0 : Math.min(1, Math.max(0, 1 - (height - y) / tintPx))
        return top > 0 ? Qt.tint(plain, Qt.alpha(look.bgTintTR, look.bgTintTR.a * top))
             : bottom > 0 ? Qt.tint(plain, Qt.alpha(look.bgTintBL, look.bgTintBL.a * bottom)) : plain
    }
    function stopAt(y: real): real { return height > 0 ? Math.min(1, y / height) : 0 }
    readonly property real bottomTintFrom: Math.max(Math.min(midPx, height), height - tintPx)

    readonly property url srcTL: look && look.bgCornerTL ? look.bgCornerTL : ""
    readonly property url srcTR: look && look.bgCornerTR ? look.bgCornerTR : ""
    readonly property url srcBL: look && look.bgCornerBL ? look.bgCornerBL : ""
    readonly property url srcBR: look && look.bgCornerBR ? look.bgCornerBR : ""

    visible: paint !== "edge"
    Accessible.ignored: true

    Rectangle {
        anchors.fill: parent
        color: frame.baseTone
        gradient: frame.hasGradient ? warmGrad : null
        Accessible.ignored: true
        Gradient {
            id: warmGrad
            GradientStop { position: 0.0; color: frame.shade(0) }
            GradientStop { position: frame.stopAt(frame.tintPx); color: frame.shade(Math.min(frame.tintPx, frame.height)) }
            GradientStop { position: frame.stopAt(frame.midPx); color: frame.shade(Math.min(frame.midPx, frame.height)) }
            GradientStop { position: frame.stopAt(frame.bottomTintFrom); color: frame.shade(frame.bottomTintFrom) }
            GradientStop { position: 1.0; color: frame.shade(frame.height) }
        }
    }

    // Sparse delicate snow dots tucked strictly near outer corners (anchored by
    // fixed vertical offset from top/bottom so they stay steady when the window
    // grows or shrinks during tab switching).
    Repeater {
        model: frame.hasSnowDots ? [
            { rx: 0.84, top: 28, bottom: -1, s: 3.5, o: 0.88, bar: true },
            { rx: 0.91, top: 42, bottom: -1, s: 2.5, o: 0.80, bar: true },
            { rx: 0.77, top: 18, bottom: -1, s: 2.5, o: 0.72, bar: true },
            { rx: 0.16, top: 22, bottom: -1, s: 2.5, o: 0.68, bar: true },
            { rx: 0.08, top: -1, bottom: 112, s: 3.5, o: 0.85, bar: false },
            { rx: 0.18, top: -1, bottom: 52, s: 3.0, o: 0.80, bar: false },
            { rx: 0.05, top: -1, bottom: 168, s: 2.5, o: 0.65, bar: false },
            { rx: 0.94, top: 160, bottom: -1, s: 2.5, o: 0.68, bar: false },
            { rx: 0.88, top: -1, bottom: 64, s: 3.0, o: 0.72, bar: false }
        ] : []
        delegate: Rectangle {
            required property var modelData
            visible: modelData.top >= 0 ? !frame.compactBar || modelData.bar
                : !frame.compactBar && frame.height - modelData.bottom >= frame.chrome
            x: Math.round(frame.width * modelData.rx)
            y: modelData.top >= 0
                ? (frame.compactBar ? Math.min(Math.round(frame.height * 0.78), modelData.top) : modelData.top)
                : Math.max(0, frame.height - modelData.bottom)
            width: modelData.s
            height: modelData.s
            radius: modelData.s / 2
            color: frame.look && frame.look.dark ? "#FFF6E6" : "#FFFFFF"
            opacity: modelData.o * (frame.look && frame.look.dark ? 0.65 : 0.92)
            Accessible.ignored: true
        }
    }

    // Top-left subtle corner accent (e.g., dark Christmas pine needles).
    // Keep `source` bound to the URL (never cleared on compactBar/visible flips)
    // so GPU textures stay resident with zero re-decode or mipmap-upload stalls.
    Image {
        visible: frame.srcTL.toString().length > 0 && frame.width > 0 && frame.height > 0
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.topMargin: -Math.round(6 * frame.cornerScale)
        anchors.leftMargin: -Math.round(6 * frame.cornerScale)
        width: Math.round(180 * frame.cornerScale)
        height: Math.round(width * 306 / 420)
        source: frame.srcTL
        sourceSize.width: Math.min(420, Math.max(1, Math.round(160 * frame.dpr)))
        sourceSize.height: Math.min(306, Math.max(1, Math.round(117 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignLeft
        verticalAlignment: Image.AlignTop
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
        Accessible.ignored: true
    }

    // Top-right corner vignette (tucked cleanly into the outer corner so top
    // toolbar icons and row-1 app tiles remain crisp and unobstructed).
    Image {
        visible: frame.srcTR.toString().length > 0 && frame.width > 0 && frame.height > 0
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: -Math.round(5 * frame.cornerScale)
        anchors.rightMargin: -Math.round(6 * frame.cornerScale)
        width: Math.round(265 * frame.cornerScale)
        height: Math.round(width * 340 / 560)
        source: frame.srcTR
        sourceSize.width: Math.min(560, Math.max(1, Math.round(234 * frame.dpr)))
        sourceSize.height: Math.min(340, Math.max(1, Math.round(142 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignRight
        verticalAlignment: Image.AlignTop
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
        Accessible.ignored: true
    }

    // Bottom-left corner vignette (tucked low so Panel left-sidebar filter
    // controls and bottom-left app tiles stay clear; none in a window too short
    // to have it below the search row and the strip).
    Image {
        visible: !frame.compactBar && frame.height - height >= frame.chrome
            && frame.srcBL.toString().length > 0 && frame.width > 0
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.bottomMargin: -Math.round(6 * frame.cornerScale)
        anchors.leftMargin: -Math.round(6 * frame.cornerScale)
        width: Math.round(245 * frame.cornerScale)
        height: Math.round(width * 340 / 560)
        source: frame.srcBL
        sourceSize.width: Math.min(560, Math.max(1, Math.round(216 * frame.dpr)))
        sourceSize.height: Math.min(340, Math.max(1, Math.round(131 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignLeft
        verticalAlignment: Image.AlignBottom
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
        Accessible.ignored: true
    }

    // Bottom-right secondary corner accent (e.g., dark Christmas pine + warm
    // hearth bokeh), below the search row and the strip as the one at the left.
    Image {
        visible: !frame.compactBar && frame.height - height >= frame.chrome
            && frame.srcBR.toString().length > 0 && frame.width > 0
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.bottomMargin: -Math.round(8 * frame.cornerScale)
        anchors.rightMargin: -Math.round(8 * frame.cornerScale)
        width: Math.round(205 * frame.cornerScale)
        height: Math.round(width * 294 / 480)
        source: frame.srcBR
        sourceSize.width: Math.min(480, Math.max(1, Math.round(181 * frame.dpr)))
        sourceSize.height: Math.min(294, Math.max(1, Math.round(111 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignRight
        verticalAlignment: Image.AlignBottom
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
        Accessible.ignored: true
    }
}
