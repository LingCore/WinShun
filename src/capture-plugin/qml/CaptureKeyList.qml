import QtQuick
import WinShun

// Every key of a capture and of the editing window, as [keys, what they do]
// flattened: the toolbar's 全部按键 list (AnnotateToolbar) and the settings'
// 按键 tab (CaptureOptions, GitHub #342) read the same rows. The texts keep
// the toolbar's translation context, where they were first. And the pin
// window's keys that are not set in the settings (pinRows, GitHub #343).
QtObject {
    id: list

    property bool editor: false // the editing window's keys, else the capture's
    // A pin's editing window (GitHub #343): Enter is 完成, Esc leaves the pin
    // as it was, and the pin's 编辑 key (pinEditKey) is 完成 too unless the
    // editor has a use of its own for it (pinEditFinishes; the default E is the ellipse).
    property bool pin: false
    property bool hangable: false // the 晾衣绳 is on: its key is in the list
    property bool fromLine: false // opened from 晾衣绳: hang updates that card in place
    property bool collageable: true // 加入拼图 can be done here (#802): its key is in the list
    property string pinEditKey: ""
    property bool pinEditFinishes: false
    // Original file name when editing a local image file (#427).
    property string sourceFileName: ""
    // The keys the user set (#187), shown with the rest when given; the
    // settings list them as boxes of their own and leave this unset.
    property AnnotationModel annot: null

    // A tool's letter that the user gave to a key of their own (#455) is its digit here.
    readonly property bool lettersTaken: annot !== null && annot.tools.some(tool => tool.letter.length === 0)
    readonly property string toolKeys: !annot ? ""
        : annot.tools.map(tool => tool.letter.length === 0 || (!editor && (tool.letter === "R" || tool.letter === "A"))
                                  ? String(tool.digit) : tool.letter).join(" ")
    readonly property var commonRows: [
        lettersTaken ? qsTr("%1 或 1–9").arg(toolKeys)
        : editor ? qsTranslate("AnnotateToolbar", "R E A L P M T N B G 或 1–9") : qsTranslate("AnnotateToolbar", "1 E 3 L P M T N B G 或 1–9"),
        qsTranslate("AnnotateToolbar", "选工具：矩形、椭圆、箭头、直线、画笔、荧光笔、文字、序号、打码、聚光灯"),
        qsTranslate("AnnotateToolbar", "工具键再按一次"), qsTranslate("AnnotateToolbar", "关掉工具"),
        "Ctrl+Z", qsTranslate("AnnotateToolbar", "撤销"),
        "Ctrl+Y、Ctrl+Shift+Z", qsTranslate("AnnotateToolbar", "重做"),
        "Delete、Backspace", qsTranslate("AnnotateToolbar", "删除选中的对象"),
        qsTranslate("AnnotateToolbar", "Shift+点击、拖空白处"), qsTranslate("AnnotateToolbar", "多选；Ctrl+A 全选，Ctrl+D 复制一份"),
        "[  ]", qsTranslate("AnnotateToolbar", "调节粗细、字号、格子大小或模糊强度"),
        "Shift+B", qsTranslate("AnnotateToolbar", "智能打码：自动找出手机号、证件号、卡号、邮箱、密钥，一次全部打码"),
        "Ctrl+[  Ctrl+]", qsTranslate("AnnotateToolbar", "下移一层 / 上移一层，加 Shift 到底 / 到顶"),
        qsTranslate("AnnotateToolbar", "用序号时拖动"), qsTranslate("AnnotateToolbar", "序号放在按下的地方，拉出一个箭头指到松手处"),
        qsTranslate("AnnotateToolbar", "画的时候按住 Shift"), qsTranslate("AnnotateToolbar", "正方形、正圆；线和箭头吸附 15°；画笔、荧光笔画直线"),
        qsTranslate("AnnotateToolbar", "画线、箭头时按住 Ctrl"), qsTranslate("AnnotateToolbar", "端点吸到附近线条的端点或拐点上，把线接起来"),
        qsTr("画标注 / 调大小时按住空格"), qsTr("矩形、椭圆、箭头、直线、打码、聚光灯、序号、拖控制柄、裁剪或框选时保持大小跟着鼠标走，松开继续拉"),
        qsTr("画框、拖动标注时按住 Alt"), qsTr("不自动对齐（平时靠近别的标注，会对齐它的边和中线，或变得一样大）"),
        qsTranslate("AnnotateToolbar", "双击"), qsTranslate("AnnotateToolbar", "文字：改文字；序号：改号，序号旁的字：改字"),
        "Ctrl+Enter、Esc", qsTranslate("AnnotateToolbar", "写完文字（Enter 换行；序号旁的字 Enter 就写完）"),
        "Ctrl+C、Enter", pin ? qsTr("完成：贴图换成改好的图") : qsTranslate("AnnotateToolbar", "复制")
    ].concat(!annot || annot.eraserKeyText.length > 0
                 ? ["X", qsTranslate("AnnotateToolbar", "橡皮擦：点或划过标注删掉它；面板里可清除全部")] : [],
             annot && annot.saveKeyText.length > 0
                 ? [annot.saveKeyText, sourceFileName.length > 0 ? qsTranslate("AnnotateToolbar", "保存到原文件")
                                       : annot.saveDirect ? qsTranslate("AnnotateToolbar", "保存到设置的保存位置")
                                                          : qsTranslate("AnnotateToolbar", "另存为：选择保存位置")] : [],
             annot && annot.pinKeyText.length > 0 ? [annot.pinKeyText, qsTranslate("AnnotateToolbar", "贴图")] : [],
             hangable && annot && annot.hangKeyText.length > 0
                 ? [annot.hangKeyText, fromLine ? qsTranslate("AnnotateToolbar", "更新回晾衣绳：替换绳上原图，保留位置、固定状态和标注，不改剪贴板")
                                                : qsTranslate("AnnotateToolbar", "挂到晾衣绳：挂在屏幕顶部，不改剪贴板")] : [],
             collageable && annot && annot.collageKeyText.length > 0
                 ? [annot.collageKeyText, qsTranslate("AnnotateToolbar", "加入拼图：和别的截图、贴图排成一张，不改剪贴板")] : [])
    readonly property var overlayRows: [
        "WASD", qsTranslate("AnnotateToolbar", "微调鼠标光标，每次 1 个物理像素；按住左键拖选区、拖手柄或画标注时也有效"),
        "Shift+WASD", qsTranslate("AnnotateToolbar", "微调鼠标光标，每次 10 个物理像素"),
        qsTranslate("AnnotateToolbar", "滚轮"), qsTr("框选前切换识别范围；框选后四边同步扩缩 4 像素（Ctrl 1 像素、Shift 10 像素）；有工具或选中对象时改粗细，Alt+滚轮仍扩缩选区"),
        "+  -", qsTr("框选后四边同步外扩 / 内缩 4 像素，Ctrl 1 像素（开着标注工具时也有效）"),
        "Tab", qsTr("框选前开关“只检测窗口”：只框整个窗口，不框里面的按钮等界面元素；下次截图沿用"),
        qsTranslate("AnnotateToolbar", "方向键"), qsTranslate("AnnotateToolbar", "挪动选中的对象；否则移动选区 1 个物理像素，Shift 调整选区大小；未框选时微调光标"),
        qsTr("拖动时按住 Shift"), qsTr("框选时拖出正方形；拖选区的边或角时保持原来的比例"),
        qsTr("选区外 Shift+点击"), qsTr("把光标下的界面元素并入当前选区（连续点选多个相邻项）"),
        qsTr("拖选区的边或角时按住 Alt"), qsTr("以选区中心对称缩放，配合 Shift 同时保持比例"),
        qsTr("框选 / 调选区时按住空格"), qsTr("选框保持大小，跟着鼠标走；松开空格，接着从新位置拉大小"),
        "F", qsTr("框选前按预设尺寸或比例框选；框选后输入尺寸、锁定比例、选预设"),
        "H", qsTranslate("AnnotateToolbar", "隐藏 / 显示工具条"),
        qsTr("拖工具条左侧或空白处"), qsTr("把工具条移开，避免挡住要标注的位置"),
        "?、F1", qsTranslate("AnnotateToolbar", "显示 / 隐藏屏幕角落的快捷键提示（只管这次截图）"),
        "C、Shift", qsTranslate("AnnotateToolbar", "复制颜色并结束截图；单按 Shift 换颜色格式（HEX 带或不带 #、RGB、HSL）"),
        "Shift+C", qsTranslate("AnnotateToolbar", "识别选区里的文字并复制"),
        "Shift+F", qsTranslate("AnnotateToolbar", "识别选区里的公式，转成 LaTeX、Word 公式等"),
        "Shift+T", qsTr("截图翻译：在原位置直接显示译文，可悬停对照或切换目标语言"),
        "R / Shift+R", qsTranslate("AnnotateToolbar", "恢复最近选区：向前 / 向后循环，最多 10 个；使用当前画面"),
        ",  .", qsTranslate("AnnotateToolbar", "翻看之前截图时的画面（整屏、选区和标注），. 往回翻"),
        "Q", qsTranslate("AnnotateToolbar", "识别选区里的二维码"),
        "Ctrl+Shift+D", qsTranslate("AnnotateToolbar", "延时截图：关掉这次，倒计时后再截")
    ].concat(annot && annot.longKeyText.length > 0
                 ? [annot.longKeyText, qsTranslate("AnnotateToolbar", "长截图：选区里的内容一边滚动一边截")] : [],
             annot && annot.recordKeyText.length > 0
                 ? [annot.recordKeyText, qsTranslate("AnnotateToolbar", "区域录屏：把选区里的操作录成 MP4 或 GIF")] : [],
             annot && annot.cursorKeyText.length > 0
                 ? [annot.cursorKeyText, qsTranslate("AnnotateToolbar", "显示 / 隐藏画面里的鼠标光标（只管这次截图）")] : [],
             ["Esc", qsTr("写完文字、放下工具、放弃标注；都没有就关闭截图"),
              qsTr("右键"), qsTr("和 Esc 一样退一步，只是选好的区域先退回重新框选")])
    readonly property var editorRows: [
        qsTranslate("AnnotateToolbar", "方向键"), qsTranslate("AnnotateToolbar", "挪动选中的对象，按住 Shift 一次 10 像素；没有选中时滚动图片"),
        "I", qsTranslate("AnnotateToolbar", "吸管：点图上的一点，取它的颜色"),
        qsTranslate("AnnotateToolbar", "拖图片的边"), qsTranslate("AnnotateToolbar", "裁剪（没有工具时；有工具时从图外拖）"),
        qsTranslate("AnnotateToolbar", "滚轮"), qsTranslate("AnnotateToolbar", "上下滚动，Shift 左右；Alt+滚轮改粗细"),
        qsTranslate("AnnotateToolbar", "Ctrl+滚轮、Ctrl+加号 / 减号"), qsTranslate("AnnotateToolbar", "缩放"),
        "Z", qsTranslate("AnnotateToolbar", "适合窗口 / 100%"),
        qsTranslate("AnnotateToolbar", "空格 + 拖动，或中键拖动"), qsTranslate("AnnotateToolbar", "平移"),
        qsTranslate("AnnotateToolbar", "Esc"), pin ? qsTr("写完文字；否则关闭编辑，贴图保持原样")
                                                   : qsTranslate("AnnotateToolbar", "写完文字；有改动时放弃全部（Ctrl+Z 恢复）；没有改动时关闭")
    ].concat(pin ? [qsTr("拖工具条旁的空白处"), qsTr("挪动正在编辑的贴图")] : [],
             pin && pinEditKey.length > 0
                 ? [pinEditKey, pinEditFinishes ? qsTr("贴图的编辑键：再按一次也是完成")
                                                : qsTr("贴图的编辑键：在这里和截图时一样选工具，完成按 Enter")] : [])
    readonly property var rows: commonRows.concat(editor ? editorRows : overlayRows)
    // The pin window's keys that are not set in the settings (PinWindow; the
    // double click is a setting of its own): the settings' 按键 tab.
    readonly property var pinRows: [
        qsTranslate("AnnotateToolbar", "方向键"), qsTr("移动贴图 1 个物理像素，按住 Shift 一次 10 个"),
        qsTranslate("AnnotateToolbar", "滚轮"), qsTr("缩放；Ctrl+滚轮改透明度；长图按住 Alt 滚轮上下滚动，Shift 左右滚动"),
        qsTr("PageUp / PageDown / Home / End"), qsTr("长图贴图上下翻页、跳回顶部 / 底部"),
        qsTr("加号 / 减号"), qsTr("放大 / 缩小"),
        qsTr("拖四角"), qsTr("按比例缩放；长图贴图调整窗口大小"),
        qsTr("中键"), qsTr("收成小块 / 展开"),
        qsTr("拖顶边的小条"), qsTr("沿屏幕顶边左右挪开；点一下展开"),
        qsTr("右键、菜单键"), qsTr("贴图菜单：另存为、置顶、鼠标穿透、关闭其他等"),
        "Tab", qsTr("截图翻译的贴图：看原文 / 看译文"),
        "Shift+T", qsTr("原位翻译贴图里的文字"),
        "Ctrl+A", qsTr("全选已识别的文字"),
        "Esc", qsTr("取消选中文字或退出选择文字（关闭贴图的键改了也是）"),
        qsTr("按住 Alt 拖动"), qsTr("文字上也可直接移动贴图"),
        qsTr("按住 Ctrl"), qsTr("鼠标穿透的贴图暂时可以拖动和点"),
        "?、F1", qsTr("显示 / 隐藏屏幕角落的快捷键提示")
    ]
}
