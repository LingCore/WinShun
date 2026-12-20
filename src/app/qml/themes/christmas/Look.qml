import QtQuick
import WinShun
import "../fluent" as Fluent

// 圣诞暖冬主题 (christmas): warm fireside cream (light) and roasted hearth
// cocoa (dark), holly berry crimson fills, candlelight gold highlights, and
// soft pine-green accents. Reuses Fluent's proven control parts with warm
// holiday tokens plus custom festive window body, search field, and row glow.
QtObject {
    id: root

    readonly property string name: "christmas"
    readonly property bool dark: SystemTheme.dark
    // Opaque warm holiday surfaces so Windows Mica never washes out the warm palette.
    readonly property bool backdrop: false
    readonly property bool backdropCapable: false
    readonly property bool animations: SystemTheme.animations
    readonly property bool dwmEdge: SystemTheme.nativeWindowBorder
    readonly property real windowRadius: SystemTheme.roundedCorners && SystemTheme.nativeWindowBorder ? 8 : 0

    function r(v: real): real { return SystemTheme.roundedCorners ? v : 0 }
    function pill(size: real): real { return r(size / 2) }
    function edge(dpr: real): real { return Math.max(1, Math.round(dpr)) / dpr }
    function hair(dpr: real): real { return 1 / Math.max(1, dpr) }

    // ---- Radii ----
    readonly property real cardRadius: r(8)
    readonly property real largeCardRadius: r(10)
    readonly property real insetCardRadius: r(6)
    readonly property real controlRadius: r(6)
    readonly property real chipRadius: controlRadius
    readonly property real largeControlRadius: r(8)
    readonly property real smallControlRadius: r(4)
    readonly property real smallRadius: r(2)
    readonly property real lineRadius: r(1)
    readonly property real progressRadius: r(2)
    readonly property real cardFocusRadius: r(12)
    readonly property real menuRadius: r(8)
    readonly property real menuItemRadius: r(5)
    readonly property real rowRadius: r(8)

    // ---- Accent (Holly Berry Crimson & Candlelight Gold) ----
    readonly property color accent: dark ? "#F2AF5C" : "#B62B26"
    // Deep crimson fill for white text (≥ 5.8:1 contrast in both light and dark).
    readonly property color accentFill: "#B32823"
    readonly property color accentLine: dark ? "#F0A850" : "#C4322B"
    readonly property color accentGold: dark ? "#F5C46B" : "#C88A22"
    readonly property color accentPine: dark ? "#68BA8C" : "#265E42"
    readonly property color accentTint: dark ? "#38251F" : "#F6E4D2"
    readonly property color accentText: "#FFFFFF"
    readonly property color matchColor: dark ? "#F7C068" : "#B32520"
    readonly property int matchWeight: Font.Bold

    // ---- Warm Fireside Surfaces (warm cream gradient in light, hearth cocoa in dark) ----
    readonly property url bgCornerTL: dark ? "qrc:/branding/bg-christmas-dark-tl.png" : ""
    readonly property url bgCornerTR: dark ? "qrc:/branding/bg-christmas-dark-tr.png" : "qrc:/branding/bg-christmas-light-tr.png"
    readonly property url bgCornerBL: dark ? "qrc:/branding/bg-christmas-dark-bl.png" : "qrc:/branding/bg-christmas-light-bl.png"
    readonly property url bgCornerBR: dark ? "qrc:/branding/bg-christmas-dark-br.png" : ""
    readonly property color background: dark ? "#1D1512" : "#F8ECD6"
    readonly property color bgGradTop: dark ? "#241915" : "#FFF8EA"
    readonly property color bgGradMid: dark ? "#1D1512" : "#F7EAD4"
    readonly property color bgGradBot: dark ? "#160F0D" : "#EEDAC0"
    readonly property color bgTintTR: dark ? Qt.rgba(0.75, 0.20, 0.22, 0.08) : Qt.rgba(0.68, 0.14, 0.18, 0.075)
    readonly property color bgTintBL: dark ? Qt.rgba(0.14, 0.44, 0.28, 0.08) : Qt.rgba(0.12, 0.38, 0.24, 0.065)
    readonly property real bgArtOpacity: dark ? 0.76 : 0.94
    readonly property real bgCompactOpacity: dark ? 0.88 : 0.96
    readonly property bool bgSnowDots: true
    readonly property color panelTop: background
    readonly property color panelBottom: background
    // Light translucent header/footer veil so corner pine & burgundy berries stay
    // vivid and crisp while keeping toolbar icons and text clearly legible.
    readonly property color layer: dark ? Qt.rgba(0.114, 0.082, 0.071, 0.32) : Qt.rgba(0.996, 0.972, 0.922, 0.24)
    readonly property bool paneClear: true
    readonly property color layerEdge: dark ? Qt.rgba(0.92, 0.72, 0.42, 0.14) : Qt.rgba(0.68, 0.46, 0.28, 0.13)
    readonly property color windowEdge: dark ? "#5C4338" : "#D4BC9F"
    readonly property color divider: dark ? Qt.rgba(0.92, 0.74, 0.48, 0.12) : Qt.rgba(0.62, 0.42, 0.26, 0.14)

    readonly property color text: dark ? "#FBF1E6" : "#2A1C16"
    readonly property color subtext: dark ? "#CBB5A3" : "#694F41"
    readonly property color faint: dark ? "#9A8272" : "#8F7363"
    readonly property color hover: dark ? "#2D211D" : "#F7EAE0"
    readonly property color pressed: dark ? "#392923" : "#F0DEC9"
    readonly property color selection: dark ? "#3D2A23" : "#F3DEC8"
    readonly property color rowSelectedEdge: dark ? Qt.rgba(0.95, 0.72, 0.38, 0.26) : Qt.rgba(0.75, 0.22, 0.18, 0.20)
    readonly property color textSelection: Qt.rgba(accentLine.r, accentLine.g, accentLine.b, 0.32)
    readonly property color badge: dark ? Qt.rgba(0.95, 0.68, 0.34, 0.18) : Qt.rgba(0.72, 0.18, 0.16, 0.11)
    readonly property color tagFill: dark ? "#332520" : "#F3E5D5"

    readonly property color track: dark ? "#2C201C" : "#F1E3D3"
    readonly property color chipActive: dark ? "#422E27" : "#FFFBF6"
    readonly property color chipHover: dark ? "#362620" : "#F4E4D3"
    readonly property color chipBorder: dark ? "#4E3830" : "#E0C9B0"
    readonly property color chipRest: dark ? "#342520" : "#F1E1CF"
    readonly property color pieHover: dark ? "#453028" : "#F2DFC9"
    readonly property color pieShadow: dark ? Qt.rgba(0, 0, 0, 0.42) : Qt.rgba(0.32, 0.18, 0.10, 0.14)
    readonly property color keycap: dark ? "#31231E" : "#F4E6D6"
    readonly property color keyEdge: dark ? "#533C33" : "#DCC4AA"
    readonly property color checker: dark ? "#D0C4B8" : "#FFFDF9"
    readonly property color checkerAlt: dark ? "#A49587" : "#E2D2C0"

    // ---- Settings Window ----
    readonly property color page: dark ? "#1B1412" : "#F9EFE4"
    readonly property color cardFill: dark ? "#271E1B" : "#FFFDF9"
    readonly property color cardBorder: dark ? "#3F2E27" : "#E7D4BF"
    readonly property color navHover: dark ? "#2D221E" : "#F2E4D5"
    readonly property color navSelected: dark ? "#382721" : "#F3DEC9"
    readonly property color control: dark ? "#342621" : "#FFFDF9"
    readonly property color controlHover: dark ? "#3E2D27" : "#FAF0E5"
    readonly property color controlPressed: dark ? "#2C201C" : "#F2E2D0"
    readonly property color controlBorder: dark ? "#523B33" : "#DBC3A8"
    readonly property color inputFocused: dark ? "#221916" : "#FFFFFF"

    // ---- Menus & Popups ----
    readonly property color menuBackground: dark ? "#291F1C" : "#FFFBF5"
    readonly property color menuHover: dark ? "#3B2B25" : "#F6E7D6"
    readonly property color menuEdge: dark ? "#543D34" : "#DFC8AF"
    readonly property color menuShadow: dark ? Qt.rgba(0, 0, 0, 0.34) : Qt.rgba(0.30, 0.16, 0.08, 0.14)
    readonly property int menuShadowSpread: 7

    // ---- States ----
    readonly property color danger: dark ? "#FF99A0" : "#BD2620"
    readonly property color dangerFill: "#BD2620"
    readonly property color success: dark ? "#6FD196" : "#1C6E42"
    readonly property color caution: dark ? "#F7CC5E" : "#A66308"
    readonly property color closeHover: "#C42B1C"
    readonly property color closePressed: Qt.rgba(0.769, 0.169, 0.110, 0.9)

    readonly property var typeHues: ["#D65A4A", "#3B9C6B", "#C98B2B", "#E07A48", "#8B7CE0", "#4A90D6", "#3CA39C", "#D66B9C"]
    readonly property color folderHue: "#DDA136"
    function hueFor(index: int): color { return index === -2 ? folderHue : index < 0 ? faint : typeHues[index % typeHues.length] }

    readonly property string iconFont: SystemTheme.iconFont
    function glyphFont(pixels: int): font { return SystemTheme.glyphFont(iconFont, 0, pixels) }

    // ---- Host Geometry ----
    readonly property real fieldInset: 0
    readonly property real fieldRadius: r(6)
    function fieldKeyInsetAt(dpr: real): real { return edge(dpr) * 4 }
    readonly property real rowInset: 6
    readonly property int rowSlide: 0
    readonly property real iconInset: 20
    readonly property real textStart: 62
    readonly property real actionsInset: 18
    readonly property real capsuleRadius: r(6)
    readonly property real capsulePadding: 0
    readonly property real capsuleKeyRadius: r(5)
    readonly property color capsuleFill: "transparent"
    readonly property int typeChipHeight: 0
    readonly property int menuItemHeight: 36
    readonly property real menuPadding: 4
    readonly property real pageTabsInset: -12
    readonly property real checkSize: 18
    readonly property color scrim: Qt.rgba(0.10, 0.05, 0.03, dark ? 0.56 : 0.30)
    readonly property color menuHoverEdge: "transparent"
    readonly property int animFast: animations ? 100 : 0
    readonly property int animMove: animations ? 160 : 0

    // ---- Parts ----
    readonly property Component windowFrame: Component { WindowBody { look: root } }
    readonly property Component searchField: Component { SearchField { look: root } }
    readonly property Component inputField: Component { Fluent.InputField { look: root } }
    readonly property Component keySurface: Component { Fluent.KeySurface { look: root } }
    readonly property Component segmented: Component { Fluent.Segmented { look: root } }
    readonly property Component chipSurface: Component { Fluent.ChipSurface { look: root } }
    readonly property Component rowHighlight: Component { RowHighlight { look: root } }
    readonly property Component typeIcon: null
    readonly property Component menuFrame: Component { Fluent.MenuFrame { look: root } }
    readonly property Component toggle: Component { Fluent.Toggle { look: root } }
    readonly property Component keyHint: Component { Fluent.HintCap { look: root } }
    readonly property Component separator: Component { Fluent.Separator { look: root } }
    readonly property Component scrollBar: Component { Fluent.ScrollThumb { look: root } }
    readonly property Component card: Component { Fluent.CardSurface { look: root } }
    readonly property Component tray: null
    readonly property Component actionCapsule: null
}
