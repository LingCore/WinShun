import QtQuick

// The capture toolbar's buttons by id (capture/ToolbarLayout.h): what each is
// called, its icon and the group it belongs to. The toolbar (AnnotateToolbar)
// draws a line where one group ends and the next begins, whatever order the
// settings put them in; the settings' 工具条 tab (CaptureToolbarEditor) shows
// the same icons to be moved and switched (GitHub #579).
QtObject {
    // A tool's kind (annot::Kind, its index in AnnotationModel.tools); the others are actions.
    readonly property var toolKinds: ({ rect: 0, ellipse: 1, arrow: 2, line: 3, pen: 4, marker: 5, text: 6, number: 7, mosaic: 8, spotlight: 9 })
    // Tools, undo and redo, reading, ways of capturing, where it goes, the key list, the way out.
    readonly property var groups: ({ undo: 1, redo: 1, ocr: 2, table: 2, formula: 2, translate: 2, qr: 2,
                                     long: 3, record: 3, delay: 3, cursor: 3, round: 4, pin: 4, hang: 4, collage: 4, save: 4, help: 5, cancel: 6, copy: 6 })
    // Segoe code points and Phosphor names, as Glyph takes them.
    readonly property var glyphs: ({
        eraser: "ph:eraser",
        undo: String.fromCharCode(0xE7A7), redo: String.fromCharCode(0xE7A6), ocr: String.fromCharCode(0xE8D2),
        ocrcopy: "ph:clipboard-text", table: "ph:table", formula: "ph:function", translate: String.fromCharCode(0xE8C1), qr: String.fromCharCode(0xED14),
        long: String.fromCharCode(0xEC8F), record: String.fromCharCode(0xE714), delay: String.fromCharCode(0xE916),
        cursor: "ph:cursor-click",
        round: "ph:frame-corners", pin: String.fromCharCode(0xE718), hang: "ph:coat-hanger", collage: "ph:images", save: String.fromCharCode(0xE74E),
        help: "ph:question",
        cancel: String.fromCharCode(0xE711), copy: String.fromCharCode(0xE73E)
    })
    readonly property var names: ({
        rect: qsTranslate("Annotation", "矩形"), ellipse: qsTranslate("Annotation", "椭圆"), arrow: qsTranslate("Annotation", "箭头"),
        line: qsTranslate("Annotation", "直线"), pen: qsTranslate("Annotation", "画笔"), marker: qsTranslate("Annotation", "荧光笔"),
        text: qsTranslate("Annotation", "文字"), number: qsTranslate("Annotation", "序号"), mosaic: qsTranslate("Annotation", "打码"),
        spotlight: qsTranslate("Annotation", "聚光灯"),
        eraser: qsTr("橡皮擦"),
        undo: qsTr("撤销"), redo: qsTr("重做"), ocr: qsTr("识别文字"), table: qsTr("识别表格"), formula: qsTr("公式识别"),
        ocrcopy: qsTranslate("CaptureOptions", "识别文字并复制"), translate: qsTr("翻译"),
        qr: qsTr("二维码"), long: qsTr("长截图"), record: qsTr("录屏"), delay: qsTr("延时"), cursor: qsTr("光标"), round: qsTr("圆角"), pin: qsTr("贴图"),
        hang: qsTr("挂到晾衣绳"), collage: qsTr("加入拼图"), save: qsTr("保存"), help: qsTr("全部按键"), cancel: qsTr("取消"), copy: qsTr("复制")
    })
    // The editing window's one row: every tool, and the actions a picture already taken has.
    readonly property var editorRow: ["rect", "ellipse", "arrow", "line", "pen", "marker", "text", "number", "mosaic", "spotlight",
                                      "eraser", "undo", "redo", "ocr", "table", "formula", "pin", "hang", "collage", "save", "help", "cancel", "copy"]

    function isTool(id: string): bool { return toolKinds[id] !== undefined }
    function group(id: string): int { return groups[id] ?? 0 }
}
