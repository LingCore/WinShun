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
    readonly property real scaleH: Math.min(1.00, Math.max(0.56, height / 560))
    readonly property real cornerScale: compactBar ? Math.min(scaleW, 0.62) : Math.min(scaleW, scaleH)
    // Keep illustrated corners subordinate to foreground text, app tiles, filter
    // controls, and toolbar icons (WCAG-safe watercolor wash in light mode, soft
    // hearth/lantern ambient glow in dark mode). Single-bar windows sit under
    // Theme.layer across their full height, so lift opacity slightly there.
    readonly property real artOpacity: !look ? 0
        : ownTone ? (compactBar
            ? (look.bgCompactOpacity !== undefined ? look.bgCompactOpacity : (look.dark ? 0.68 : 0.62))
            : (look.bgArtOpacity !== undefined ? look.bgArtOpacity : (look.dark ? 0.44 : 0.38)))
        : 0.24
    readonly property bool hasGradient: ownTone && look !== null && look.bgGradTop !== undefined
    readonly property bool hasSnowDots: ownTone && look !== null && look.bgSnowDots === true

    readonly property url srcTL: look && look.bgCornerTL ? look.bgCornerTL : ""
    readonly property url srcTR: look && look.bgCornerTR ? look.bgCornerTR : ""
    readonly property url srcBL: look && look.bgCornerBL ? look.bgCornerBL : ""
    readonly property url srcBR: look && look.bgCornerBR ? look.bgCornerBR : ""

    visible: paint !== "edge"
    clip: true

    Rectangle {
        anchors.fill: parent
        color: frame.baseTone
        gradient: frame.hasGradient ? warmGrad : null
        Gradient {
            id: warmGrad
            GradientStop { position: 0.0; color: frame.hasGradient ? frame.look.bgGradTop : frame.baseTone }
            GradientStop { position: 0.52; color: frame.hasGradient ? frame.look.bgGradMid : frame.baseTone }
            GradientStop { position: 1.0; color: frame.hasGradient ? frame.look.bgGradBot : frame.baseTone }
        }
    }

    // Subtle warm burgundy top-edge blush & pine-green bottom-edge mist
    // fading vertically to transparent (zero hard seams; middle zone stays clean).
    Rectangle {
        visible: frame.hasGradient && frame.look.bgTintTR !== undefined
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Math.min(parent.height, frame.compactBar ? parent.height : Math.round(92 * frame.scaleH))
        gradient: Gradient {
            GradientStop { position: 0.0; color: frame.hasGradient && frame.look.bgTintTR !== undefined ? frame.look.bgTintTR : "transparent" }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }
    Rectangle {
        visible: !frame.compactBar && frame.hasGradient && frame.look.bgTintBL !== undefined
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        height: Math.min(parent.height, Math.round(88 * frame.scaleH))
        gradient: Gradient {
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 1.0; color: frame.hasGradient && frame.look.bgTintBL !== undefined ? frame.look.bgTintBL : "transparent" }
        }
    }

    // Sparse delicate snow dots tucked strictly near outer margins (never behind central text).
    Repeater {
        model: frame.hasSnowDots ? [
            { rx: 0.84, ry: 0.08, s: 3.5, o: 0.88, bar: true },
            { rx: 0.91, ry: 0.24, s: 2.5, o: 0.80, bar: true },
            { rx: 0.77, ry: 0.14, s: 2.5, o: 0.72, bar: true },
            { rx: 0.16, ry: 0.12, s: 2.5, o: 0.68, bar: true },
            { rx: 0.08, ry: 0.74, s: 3.5, o: 0.85, bar: false },
            { rx: 0.18, ry: 0.88, s: 3.0, o: 0.80, bar: false },
            { rx: 0.05, ry: 0.56, s: 2.5, o: 0.65, bar: false },
            { rx: 0.94, ry: 0.42, s: 2.5, o: 0.68, bar: false },
            { rx: 0.88, ry: 0.86, s: 3.0, o: 0.72, bar: false }
        ] : []
        delegate: Rectangle {
            required property var modelData
            visible: !frame.compactBar || modelData.bar
            x: Math.round(frame.width * modelData.rx)
            y: frame.compactBar ? Math.round(frame.height * Math.min(0.78, modelData.ry * 2.4)) : Math.round(frame.height * modelData.ry)
            width: modelData.s
            height: modelData.s
            radius: modelData.s / 2
            color: frame.look && frame.look.dark ? "#FFF6E6" : "#FFFFFF"
            opacity: modelData.o * (frame.look && frame.look.dark ? 0.65 : 0.92)
        }
    }

    // Top-left subtle corner accent (e.g., dark Christmas pine needles).
    // Fixed per-DPR sourceSize + mipmap avoids re-decoding PNGs on window resize.
    Image {
        visible: frame.srcTL.toString().length > 0 && frame.width > 0 && frame.height > 0
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.topMargin: -Math.round(6 * frame.cornerScale)
        anchors.leftMargin: -Math.round(6 * frame.cornerScale)
        width: Math.round(180 * frame.cornerScale)
        height: Math.round(width * 306 / 420)
        source: visible ? frame.srcTL : ""
        sourceSize.width: Math.min(420, Math.max(1, Math.round(195 * frame.dpr)))
        sourceSize.height: Math.min(306, Math.max(1, Math.round(142 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignLeft
        verticalAlignment: Image.AlignTop
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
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
        source: visible ? frame.srcTR : ""
        sourceSize.width: Math.min(560, Math.max(1, Math.round(285 * frame.dpr)))
        sourceSize.height: Math.min(340, Math.max(1, Math.round(173 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignRight
        verticalAlignment: Image.AlignTop
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
    }

    // Bottom-left corner vignette (hidden on single-bar compact windows; tucked
    // low so Panel left-sidebar filter controls and bottom-left app tiles stay clear).
    Image {
        visible: !frame.compactBar && frame.srcBL.toString().length > 0 && frame.width > 0 && frame.height > 0
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.bottomMargin: -Math.round(6 * frame.cornerScale)
        anchors.leftMargin: -Math.round(6 * frame.cornerScale)
        width: Math.round(245 * frame.cornerScale)
        height: Math.round(width * 340 / 560)
        source: visible ? frame.srcBL : ""
        sourceSize.width: Math.min(560, Math.max(1, Math.round(265 * frame.dpr)))
        sourceSize.height: Math.min(340, Math.max(1, Math.round(161 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignLeft
        verticalAlignment: Image.AlignBottom
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
    }

    // Bottom-right secondary corner accent (e.g., dark Christmas pine + warm hearth bokeh).
    Image {
        visible: !frame.compactBar && frame.srcBR.toString().length > 0 && frame.width > 0 && frame.height > 0
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.bottomMargin: -Math.round(8 * frame.cornerScale)
        anchors.rightMargin: -Math.round(8 * frame.cornerScale)
        width: Math.round(205 * frame.cornerScale)
        height: Math.round(width * 294 / 480)
        source: visible ? frame.srcBR : ""
        sourceSize.width: Math.min(480, Math.max(1, Math.round(220 * frame.dpr)))
        sourceSize.height: Math.min(294, Math.max(1, Math.round(135 * frame.dpr)))
        fillMode: Image.PreserveAspectFit
        horizontalAlignment: Image.AlignRight
        verticalAlignment: Image.AlignBottom
        asynchronous: false
        mipmap: true
        smooth: true
        cache: true
        opacity: frame.artOpacity
    }
}
