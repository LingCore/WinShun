pragma Singleton
import QtQuick

QtObject {
    // Normalize aliases before the existing list/grid navigation handles
    // selection, scrolling and boundaries. IME and AltGr keep their keys.
    // Ctrl+Shift+1…5 (内容详情's tabs): 1–5, else 0. Windows hands Qt the
    // shifted character (Ctrl+Shift+2 is @ on a US layout, " on others), so
    // the key's place on the digit row (its scan code, 2–6) says which.
    function shiftDigit(event: KeyEvent): int {
        if ((event.modifiers & ~Qt.KeypadModifier) !== (Qt.ControlModifier | Qt.ShiftModifier))
            return 0
        if (event.key >= Qt.Key_1 && event.key <= Qt.Key_5)
            return event.key - Qt.Key_0
        return event.nativeScanCode >= 2 && event.nativeScanCode <= 6 ? event.nativeScanCode - 1 : 0
    }

    // Ctrl++ / Ctrl+= (with or without Shift / Numpad +), Ctrl+- (or Numpad -),
    // and Ctrl+0 (or Numpad 0) adjust interface size (or picture zoom in the
    // clipboard's image viewer). AltGr (Ctrl+Alt), Win, and shifted - / 0 stay free.
    readonly property int zoomNone: 0
    readonly property int zoomIn: 1
    readonly property int zoomOut: -1
    readonly property int zoomReset: 2
    // Shared Qt Quick Shortcut sequences (Windows sends Shift+Key_Plus for Ctrl+Shift+=
    // on US layouts, and strips KeypadModifier for Numpad + / - / 0).
    readonly property list<string> zoomInSequences: ["Ctrl++", "Ctrl+Shift++", "Ctrl+=", "Ctrl+Shift+="]
    readonly property list<string> zoomOutSequences: ["Ctrl+-"]
    readonly property list<string> zoomResetSequences: ["Ctrl+0"]

    function uiZoomAction(key: int, modifiers: int): int {
        if ((modifiers & Qt.ControlModifier) === 0 || (modifiers & (Qt.AltModifier | Qt.MetaModifier)) !== 0)
            return zoomNone
        const shift = (modifiers & Qt.ShiftModifier) !== 0
        const keypad = (modifiers & Qt.KeypadModifier) !== 0
        if (key === Qt.Key_Plus || (key === Qt.Key_Equal && !keypad))
            return zoomIn
        if (key === Qt.Key_Minus && !shift)
            return zoomOut
        if (key === Qt.Key_0 && !shift)
            return zoomReset
        return zoomNone
    }

    function navigationKey(key: int, modifiers: int, composing: bool): int {
        if (composing || (modifiers & ~Qt.KeypadModifier) !== Qt.ControlModifier)
            return key
        switch (key) {
        case Qt.Key_J:
        case Qt.Key_N: return Qt.Key_Down
        case Qt.Key_K:
        case Qt.Key_P: return Qt.Key_Up
        case Qt.Key_U: return Qt.Key_PageUp
        case Qt.Key_D: return Qt.Key_PageDown
        default: return key
        }
    }

    // Digit 1–9 from a key event (0 for anything else): covers main-row 1–9,
    // keypad 1–9, US shifted symbols (!..( even with scanCode 0), and non-US
    // shifted top-row digits by scan code (2–10).
    function digitOf(event: KeyEvent): int {
        if (event.key >= Qt.Key_1 && event.key <= Qt.Key_9)
            return event.key - Qt.Key_0
        if ((event.modifiers & Qt.ShiftModifier) === 0)
            return 0
        const base = unshiftedKey(event.key, event.modifiers)
        if (base >= Qt.Key_1 && base <= Qt.Key_9)
            return base - Qt.Key_0
        return event.nativeScanCode >= 2 && event.nativeScanCode <= 10 ? event.nativeScanCode - 1 : 0
    }

    // A US shifted symbol back to the key it is on (Shift+1 comes as "!"),
    // either Enter as Return: the key a chord names, as ClipboardKeys::normalized.
    function unshiftedKey(key: int, modifiers: int): int {
        if (key === Qt.Key_Enter)
            return Qt.Key_Return
        if ((modifiers & Qt.ShiftModifier) === 0)
            return key
        switch (key) {
        case Qt.Key_Exclam: return Qt.Key_1
        case Qt.Key_At: return Qt.Key_2
        case Qt.Key_NumberSign: return Qt.Key_3
        case Qt.Key_Dollar: return Qt.Key_4
        case Qt.Key_Percent: return Qt.Key_5
        case Qt.Key_AsciiCircum: return Qt.Key_6
        case Qt.Key_Ampersand: return Qt.Key_7
        case Qt.Key_Asterisk: return Qt.Key_8
        case Qt.Key_ParenLeft: return Qt.Key_9
        case Qt.Key_ParenRight: return Qt.Key_0
        case Qt.Key_AsciiTilde: return Qt.Key_QuoteLeft
        case Qt.Key_Less: return Qt.Key_Comma
        case Qt.Key_Greater: return Qt.Key_Period
        case Qt.Key_Question: return Qt.Key_Slash
        case Qt.Key_Colon: return Qt.Key_Semicolon
        case Qt.Key_QuoteDbl: return Qt.Key_Apostrophe
        case Qt.Key_BraceLeft: return Qt.Key_BracketLeft
        case Qt.Key_BraceRight: return Qt.Key_BracketRight
        case Qt.Key_Bar: return Qt.Key_Backslash
        default: return key
        }
    }

    // The keys a chord's words name, beside a letter, a digit, a sign and F1–F35.
    readonly property var chordKeys: ({
        enter: Qt.Key_Return, "return": Qt.Key_Return, space: Qt.Key_Space, tab: Qt.Key_Tab, esc: Qt.Key_Escape,
        backspace: Qt.Key_Backspace, "delete": Qt.Key_Delete, del: Qt.Key_Delete, insert: Qt.Key_Insert, ins: Qt.Key_Insert,
        home: Qt.Key_Home, end: Qt.Key_End, pgup: Qt.Key_PageUp, pageup: Qt.Key_PageUp, pgdn: Qt.Key_PageDown,
        pagedown: Qt.Key_PageDown, up: Qt.Key_Up, down: Qt.Key_Down, left: Qt.Key_Left, right: Qt.Key_Right,
        "↑": Qt.Key_Up, "↓": Qt.Key_Down, "←": Qt.Key_Left, "→": Qt.Key_Right
    })
    readonly property var chordModifiers: ({
        ctrl: Qt.ControlModifier, control: Qt.ControlModifier, shift: Qt.ShiftModifier, alt: Qt.AltModifier,
        win: Qt.MetaModifier, meta: Qt.MetaModifier
    })

    // Whether the key pressed is the chord a menu shows beside an entry
    // ("Ctrl+Shift+C", "F2", "Delete", "Ctrl+↑"). Words that name no key
    // ("右键", "Shift+右键") are no chord.
    function chordMatches(text: string, key: int, modifiers: int): bool {
        const parts = text.trim().toLowerCase().split("+").map(part => part.trim())
        let name = parts.pop()
        if (name === "" && parts.length > 0 && parts[parts.length - 1] === "") { // "Ctrl++": the plus key
            parts.pop()
            name = "+"
        }
        let wanted = 0
        for (const part of parts) {
            if (!Object.prototype.hasOwnProperty.call(chordModifiers, part))
                return false
            wanted |= chordModifiers[part]
        }
        let named = 0
        const functionKey = /^f([1-9]|[12][0-9]|3[0-5])$/.exec(name)
        if (Object.prototype.hasOwnProperty.call(chordKeys, name))
            named = chordKeys[name]
        else if (functionKey)
            named = Qt.Key_F1 + parseInt(functionKey[1]) - 1
        else if (name.length === 1 && name.charCodeAt(0) > 0x20 && name.charCodeAt(0) < 0x7f)
            named = name.toUpperCase().charCodeAt(0) // Qt's keys for letters, digits and signs are their characters
        if (named === 0)
            return false
        const held = modifiers & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier | Qt.MetaModifier)
        return held === wanted && unshiftedKey(key, held) === named
    }

    // A file's kind for a style's own icons (Theme.typeIcon): doc xls ppt pdf
    // image md zip code audio video ebook text other; "" for one that keeps
    // the system's icon (a program, a link: their own pictures).
    readonly property var kinds: ({
        doc: "doc", docx: "doc", docm: "doc", dot: "doc", dotx: "doc", rtf: "doc", odt: "doc", wps: "doc", wpd: "doc", pages: "doc",
        xls: "xls", xlsx: "xls", xlsm: "xls", xlsb: "xls", csv: "xls", ods: "xls", et: "xls", numbers: "xls",
        ppt: "ppt", pptx: "ppt", pptm: "ppt", pps: "ppt", ppsx: "ppt", odp: "ppt", dps: "ppt", key: "ppt",
        pdf: "pdf",
        jpg: "image", jpeg: "image", jfif: "image", png: "image", gif: "image", bmp: "image", webp: "image", heic: "image",
        heif: "image", avif: "image", tif: "image", tiff: "image", ico: "image", svg: "image", psd: "image", raw: "image",
        jxr: "image", dng: "image",
        md: "md", markdown: "md",
        zip: "zip", rar: "zip", "7z": "zip", tar: "zip", gz: "zip", tgz: "zip", bz2: "zip", xz: "zip", zst: "zip",
        iso: "zip", cab: "zip",
        c: "code", h: "code", cpp: "code", hpp: "code", cc: "code", cxx: "code", cs: "code", java: "code", kt: "code",
        py: "code", js: "code", mjs: "code", ts: "code", jsx: "code", tsx: "code", go: "code", rs: "code", swift: "code",
        rb: "code", php: "code", lua: "code", html: "code", htm: "code", css: "code", scss: "code", json: "code",
        xml: "code", yaml: "code", yml: "code", toml: "code", qml: "code", sh: "code", sql: "code",
        mp3: "audio", wav: "audio", flac: "audio", aac: "audio", m4a: "audio", ogg: "audio", opus: "audio", wma: "audio",
        ape: "audio", aiff: "audio", mid: "audio", midi: "audio", amr: "audio",
        mp4: "video", mkv: "video", avi: "video", mov: "video", wmv: "video", flv: "video", webm: "video", m4v: "video",
        mpg: "video", mpeg: "video", m2ts: "video", mts: "video", "3gp": "video", rm: "video", rmvb: "video", vob: "video",
        epub: "ebook", mobi: "ebook", azw: "ebook", azw3: "ebook", fb2: "ebook", djvu: "ebook", chm: "ebook",
        txt: "text", log: "text", ini: "text", cfg: "text", conf: "text",
        exe: "", msi: "", msix: "", appx: "", lnk: "", url: "", bat: "", cmd: "", com: "", scr: "", ps1: "", vbs: ""
    })
    function fileKind(path: string): string {
        const name = path.substring(Math.max(path.lastIndexOf("\\"), path.lastIndexOf("/")) + 1)
        const dot = name.lastIndexOf(".")
        if (dot <= 0)
            return "other"
        const extension = name.substring(dot + 1).toLowerCase()
        return Object.prototype.hasOwnProperty.call(kinds, extension) ? kinds[extension] : "other"
    }
}
