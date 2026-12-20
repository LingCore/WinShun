import QtQuick
import WinShun
import "../fluent" as Fluent
import "../christmas" as Festive

// 春节瑞金主题 (spring): warm gilded Xuan-paper ivory (light) and imperial
// palace-lacquer mahogany (dark), vermilion cinnabar fills, burnished gold
// accents, and apricot-gold highlights.
QtObject {
    id: root

    readonly property string name: "spring"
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

    // ---- Accent (Vermilion Cinnabar & Burnished Gold) ----
    readonly property color accent: dark ? "#F5BC56" : "#C02820"
    // Deep vermilion fill for white text (≥ 5.6:1 contrast in both light and dark).
    readonly property color accentFill: "#B9231B"
    readonly property color accentLine: dark ? "#F4B84D" : "#CF3026"
    readonly property color accentGold: dark ? "#F7C864" : "#CC8C1E"
    readonly property color accentTint: dark ? "#3E221C" : "#FBE7CC"
    readonly property color accentText: "#FFFFFF"
    readonly property color matchColor: dark ? "#F8C862" : "#BC221A"
    readonly property int matchWeight: Font.Bold

    // ---- Warm Xuan-Paper & Palace-Lacquer Surfaces (exact center hex matched to feathered corner layers) ----
    readonly property url bgCornerTL: ""
    readonly property url bgCornerTR: dark ? "qrc:/branding/bg-spring-dark-tr.png" : "qrc:/branding/bg-spring-light-tr.png"
    readonly property url bgCornerBL: dark ? "qrc:/branding/bg-spring-dark-bl.png" : "qrc:/branding/bg-spring-light-bl.png"
    readonly property url bgCornerBR: ""
    readonly property color background: dark ? "#1E1311" : "#FAF6EB"
    readonly property real bgArtOpacity: dark ? 0.64 : 0.62
    readonly property real bgCompactOpacity: dark ? 0.78 : 0.76
    readonly property color panelTop: background
    readonly property color panelBottom: background
    // Light warm translucent header/footer veil so corner plum blossoms & lanterns
    // stay rich and visible while preserving crisp toolbar icons and text contrast.
    readonly property color layer: dark ? Qt.rgba(0.118, 0.075, 0.067, 0.36) : Qt.rgba(0.980, 0.965, 0.922, 0.40)
    readonly property bool paneClear: true
    readonly property color layerEdge: dark ? Qt.rgba(0.95, 0.74, 0.36, 0.15) : Qt.rgba(0.76, 0.50, 0.22, 0.14)
    readonly property color windowEdge: dark ? "#694135" : "#D9BC90"
    readonly property color divider: dark ? Qt.rgba(0.95, 0.74, 0.38, 0.13) : Qt.rgba(0.72, 0.46, 0.22, 0.15)

    readonly property color text: dark ? "#FFF4E4" : "#2B1B14"
    readonly property color subtext: dark ? "#D6B89E" : "#6F4E3C"
    readonly property color faint: dark ? "#A3826D" : "#997860"
    readonly property color hover: dark ? "#321E1A" : "#FAF0DE"
    readonly property color pressed: dark ? "#402620" : "#F5E2C4"
    readonly property color selection: dark ? "#452720" : "#F8E1C0"
    readonly property color rowSelectedEdge: dark ? Qt.rgba(0.96, 0.76, 0.36, 0.28) : Qt.rgba(0.80, 0.22, 0.16, 0.20)
    readonly property color textSelection: Qt.rgba(accentLine.r, accentLine.g, accentLine.b, 0.32)
    readonly property color badge: dark ? Qt.rgba(0.96, 0.74, 0.34, 0.19) : Qt.rgba(0.76, 0.18, 0.14, 0.11)
    readonly property color tagFill: dark ? "#38221D" : "#F6E5CB"

    readonly property color track: dark ? "#301D19" : "#F4E5CE"
    readonly property color chipActive: dark ? "#482B24" : "#FFFDF8"
    readonly property color chipHover: dark ? "#3C241E" : "#F7E6CC"
    readonly property color chipBorder: dark ? "#57352C" : "#E4C9A1"
    readonly property color chipRest: dark ? "#39221D" : "#F4E2C7"
    readonly property color pieHover: dark ? "#4D2D25" : "#F6E1C2"
    readonly property color pieShadow: dark ? Qt.rgba(0, 0, 0, 0.44) : Qt.rgba(0.35, 0.18, 0.08, 0.14)
    readonly property color keycap: dark ? "#36211C" : "#F7E7CE"
    readonly property color keyEdge: dark ? "#5E3A30" : "#DFC197"
    readonly property color checker: dark ? "#D4C6B4" : "#FFFDF8"
    readonly property color checkerAlt: dark ? "#A89783" : "#E6D4B8"

    // ---- Settings Window ----
    readonly property color page: dark ? "#1C1211" : "#FAF0E0"
    readonly property color cardFill: dark ? "#2A1B18" : "#FFFDF7"
    readonly property color cardBorder: dark ? "#462C25" : "#EAD4B3"
    readonly property color navHover: dark ? "#311F1B" : "#F5E6CE"
    readonly property color navSelected: dark ? "#3F251F" : "#F7E1C0"
    readonly property color control: dark ? "#38231E" : "#FFFDF7"
    readonly property color controlHover: dark ? "#432A24" : "#FCF1DF"
    readonly property color controlPressed: dark ? "#2E1D19" : "#F4E1C5"
    readonly property color controlBorder: dark ? "#5C392F" : "#DFC39B"
    readonly property color inputFocused: dark ? "#241614" : "#FFFFFF"

    // ---- Menus & Popups ----
    readonly property color menuBackground: dark ? "#2C1C19" : "#FFFBF3"
    readonly property color menuHover: dark ? "#422822" : "#F9E7CC"
    readonly property color menuEdge: dark ? "#5E3A30" : "#E3C59B"
    readonly property color menuShadow: dark ? Qt.rgba(0, 0, 0, 0.36) : Qt.rgba(0.34, 0.16, 0.06, 0.15)
    readonly property int menuShadowSpread: 7

    // ---- States ----
    readonly property color danger: dark ? "#FF99A0" : "#C0251C"
    readonly property color dangerFill: "#C0251C"
    readonly property color success: dark ? "#76D496" : "#1C7242"
    readonly property color caution: dark ? "#FAD060" : "#A66208"
    readonly property color closeHover: "#C42B1C"
    readonly property color closePressed: Qt.rgba(0.769, 0.169, 0.110, 0.9)

    readonly property var typeHues: ["#D6453A", "#C98B1E", "#3A9C6A", "#E0723A", "#8C78DC", "#4A8ED6", "#399F96", "#D66696"]
    readonly property color folderHue: "#E09E28"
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
    readonly property color scrim: Qt.rgba(0.12, 0.05, 0.03, dark ? 0.56 : 0.30)
    readonly property color menuHoverEdge: "transparent"
    readonly property int animFast: animations ? 100 : 0
    readonly property int animMove: animations ? 160 : 0

    // ---- Parts ----
    readonly property Component windowFrame: Component { Festive.WindowBody { look: root } }
    readonly property Component searchField: Component { Festive.SearchField { look: root } }
    readonly property Component inputField: Component { Fluent.InputField { look: root } }
    readonly property Component keySurface: Component { Fluent.KeySurface { look: root } }
    readonly property Component segmented: Component { Fluent.Segmented { look: root } }
    readonly property Component chipSurface: Component { Fluent.ChipSurface { look: root } }
    readonly property Component rowHighlight: Component { Festive.RowHighlight { look: root } }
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
