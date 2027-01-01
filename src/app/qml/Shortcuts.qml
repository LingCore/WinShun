pragma Singleton
import QtQuick

// Every keyboard shortcut of the search box and the clipboard window, in one
// table: the panel behind the footer's info button (ShortcutsButton) shows
// the useful ones, grouped; the settings' 全部快捷键 tab (SettingsWindow)
// all of them. An entry:
//   where    "launcher", "clipboard", or "global" (settings only: what opens them)
//   group    its heading
//   keys     a string, or a function of the context
//   text     what the keys do: a string, or a function of the context
//   brief    in the panel (else in the settings only)
//   when     a function of the context; false hides the entry in the panel
//   setting  {page, tab}: the settings can change the keys; where (page: the
//            id of a SettingsWindow page, as its `pages` name them)
//
// The context (`c`) is what the entries depend on: launcher.previewHotkey as
// `previewKey`; `numberModifier` ("Alt", "Ctrl", or "" for none) of the
// number keys; `folderTyping` (the folder window's Ctrl+Shift+D applies),
// `intoField` (the clipboard pastes into a field of Win顺's), `plainByDefault`
// (Clipboard.pastePlain: Shift keeps the words' formatting) and `holdKey`
// (the clipboard's hotkey, when it can be held to step). The settings show
// every entry (`all`), and give the keys that open Win顺 (`openKeys`,
// `clipboardHotkey`), and `captureKeys` (the screenshot plugin's).
QtObject {
    function clipKey(c, id, fallback) {
        if (c.clipKeys && c.clipKeys[id] !== undefined)
            return c.clipKeys[id].text ?? ""
        return fallback
    }

    readonly property var table: [
        // what opens them (the settings only)
        { where: "global", group: qsTr("打开"), keys: c => c.openKeys, text: qsTr("打开搜索框"), setting: { page: "keys", tab: 0, part: "hotkeyRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.panelHotkey ?? "", text: qsTr("直接打开完整搜索面板"), setting: { page: "keys", tab: 0, part: "panelHotkeyRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.settingsHotkey ?? "", text: qsTr("打开 Win顺 设置"), setting: { page: "keys", tab: 0, part: "settingsHotkeyRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.dropPieHotkey ?? "", text: qsTr("对选中的文件弹出收藏圆盘"), setting: { page: "favorites", tab: 0, part: "dropPieHotkeyRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.clipboardHotkey, text: qsTr("打开剪贴板"), setting: { page: "clipboard", tab: 1, part: "clipboardWinVRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.folderMenuHotkey ?? "", text: qsTr("弹出文件夹快捷菜单"), setting: { page: "integration", tab: 2, part: "folderMenuHotkeyRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.captureKeys, text: qsTr("截图与识别文字"), setting: { page: "plugins", tab: 0, capture: true } },
        { where: "global", group: qsTr("打开"), keys: c => c.spacePreviewKey ?? "", text: qsTr("在资源管理器、桌面或打开/另存为对话框里预览选中的文件"), setting: { page: "integration", tab: 1, part: "spacePreviewRow" } },
        { where: "global", group: qsTr("打开"), keys: c => c.pastePlainHotkey ?? "", text: qsTr("在任何程序里粘贴为纯文本"), setting: { page: "clipboard", tab: 1, part: "pastePlainHotkeyRow" } },
        // the search box
        { where: "launcher", group: qsTr("移动"), brief: true, keys: "↑ ↓", text: qsTr("上下移动，PgUp PgDn 翻页") },
        { where: "launcher", group: qsTr("移动"), brief: true, keys: c => c.historyModifier ? c.historyModifier + "+↑/↓" : "",
          text: qsTr("翻阅搜索历史，回到最新时恢复未完成输入"), when: c => !!c.historyModifier, setting: { page: "results", tab: 2, part: "queryHistoryKeysRow" } },
        { where: "launcher", group: qsTr("移动"), keys: "Ctrl+J / N · Ctrl+K / P", text: qsTr("向下 / 向上移动") },
        { where: "launcher", group: qsTr("移动"), keys: "Ctrl+U / D", text: qsTr("向上 / 向下翻页") },
        { where: "launcher", group: qsTr("移动"), brief: true, keys: "Shift+↑ ↓", text: qsTr("选中多行，也可 Ctrl+单击、Shift+单击") },
        { where: "launcher", group: qsTr("移动"), brief: true, keys: "Tab", text: qsTr("进入用 ↑ ↓ 或单击选中的文件夹，列出里面的内容；路径输入一半时补全文件夹") },
        { where: "launcher", group: qsTr("移动"), keys: "Ctrl+Backspace", text: qsTr("返回上一级：退出文件夹，回到进入前的搜索") },
        { where: "launcher", group: qsTr("范围与筛选"), brief: true, keys: "Shift+Tab", text: qsTr("切换到上一个范围；插件关键字后面：改搜文件名") },
        { where: "launcher", group: qsTr("范围与筛选"), brief: true, keys: "Ctrl+Tab", text: qsTr("在“文件”里切换类型，在“内容”里换个文件夹，在“应用”里切换视图") },
        { where: "launcher", group: qsTr("范围与筛选"), brief: true, keys: "Ctrl+S", text: qsTr("切换排序；不输入时切换最近打开、最近修改") },
        { where: "launcher", group: qsTr("范围与筛选"), brief: true, keys: "Ctrl+R", text: qsTr("正则模式：每个词都按正则表达式匹配名字，“内容”里匹配文件里的文字；再按一次关闭") },
        { where: "launcher", group: qsTr("范围与筛选"), brief: true, keys: "Ctrl+Shift+D", text: qsTr("当前文件夹优先 → 只搜它 → 只搜这一层，轮换"),
          when: c => c.folderTyping },
        { where: "launcher", group: qsTr("打开与操作"), brief: true, keys: "→ / Ctrl+O", text: qsTr("打开操作菜单；→ 需光标在末尾且未选中文字") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "← / Esc", text: qsTr("关闭操作菜单，返回结果列表") },
        { where: "launcher", group: qsTr("打开与操作"), brief: true, keys: c => c.previewKey, text: qsTr("预览文件（鼠标中键点一行也行）；再按一次关闭"),
          when: c => c.previewKey.length > 0, setting: { page: "results", tab: 1, part: "previewHotkeyRow" } },
        { where: "launcher", group: qsTr("打开与操作"), brief: true, keys: c => c.openKey ?? "", text: qsTr("打开选中的结果，和 Enter 一样"),
          when: c => (c.openKey ?? "").length > 0, setting: { page: "results", tab: 2, part: "openHotkeyRow" } },
        { where: "launcher", group: qsTr("打开与操作"), brief: true, keys: c => c.numberModifier.length > 0 ? c.numberModifier + "+1…9" : "", text: qsTr("打开第几行（图标上标着快捷键）"),
          when: c => c.numberModifier.length > 0, setting: { page: "results", tab: 2, part: "resultNumberKeysRow" } },
        { where: "launcher", group: qsTr("打开与操作"), brief: true, keys: c => c.revealKey || "Ctrl+Enter",
          text: qsTr("打开所在位置"), setting: { page: "results", tab: 2, part: "revealHotkeyRow" } },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Ctrl+Shift+Enter", text: qsTr("以管理员身份运行") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Ctrl+C", text: qsTr("复制文件") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Ctrl+Shift+C", text: qsTr("复制路径") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Ctrl+X", text: qsTr("剪切文件，到目标文件夹粘贴就移过去") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Ctrl+A", text: qsTr("全选结果（搜索框里的字没全选时，先全选文字）") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "F2", text: qsTr("重命名文件或文件夹，或为应用设置别名") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Alt+Enter", text: qsTr("打开属性") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Alt+← / →", text: qsTr("在收藏磁贴和“应用 › 收藏”里调整顺序") },
        { where: "launcher", group: qsTr("打开与操作"), keys: "Shift+F10", text: qsTr("右键菜单") },
        { where: "launcher", group: qsTr("窗口"), brief: true, keys: "Ctrl+E", text: qsTr("展开为搜索面板，或收回搜索框") },
        { where: "launcher", group: qsTr("窗口"), keys: "F11", text: qsTr("搜索面板铺满屏幕，再按一次还原") },
        { where: "launcher", group: qsTr("窗口"), brief: true, keys: "Ctrl+T", text: qsTr("钉住：点别处、打开文件后都不收起；再按一次取消") },
        { where: "launcher", group: qsTr("窗口"), keys: "Ctrl++ / - / 0", text: qsTr("放大、缩小或恢复界面大小"), setting: { page: "appearance", tab: 0, part: "uiSizeRow" } },
        { where: "launcher", group: qsTr("窗口"), keys: "Ctrl+,", text: qsTr("打开 Win顺 设置") },
        { where: "launcher", group: qsTr("窗口"), keys: "Esc", text: qsTr("关闭；选中了多行时先取消选择") },
        // the clipboard
        { where: "clipboard", group: qsTr("粘贴"), brief: true,
          keys: c => c.directDigits ? "1…9" : (c.numberModifier.length > 0 ? c.numberModifier + "+1…9" : ""),
          text: qsTr("粘贴第几条"),
          when: c => c.numberModifier.length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardNumberKeysRow" } },
        { where: "clipboard", group: qsTr("粘贴"), brief: true, keys: "Shift+Enter", text: c => c.plainByDefault ? qsTr("保留格式粘贴") : qsTr("粘贴为纯文本"), when: c => !c.intoField },
        { where: "clipboard", group: qsTr("粘贴"), keys: c => clipKey(c, "TypeText", ""), text: qsTr("逐字输入（模拟键盘）"),
          when: c => !c.intoField && clipKey(c, "TypeText", "").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("粘贴"),
          keys: c => c.directDigits ? "Shift+1…9" : (c.numberModifier.length > 0 ? c.numberModifier + "+Shift+1…9" : ""),
          text: c => c.plainByDefault ? qsTr("第几条保留格式粘贴") : qsTr("第几条粘贴为纯文本"),
          when: c => c.numberModifier.length > 0 },
        // Only where it works: a hotkey with something to hold (a lone F9 has not); over
        // another program or into a field of Win顺's own (GitHub #539).
        { where: "clipboard", group: qsTr("粘贴"), brief: true, keys: c => c.holdKey, text: qsTr("按住连按往下选，松开粘贴"),
          when: c => c.holdKey.includes("+"), setting: { page: "clipboard", tab: 1, part: "clipboardHoldRow" } },
        { where: "clipboard", group: qsTr("移动与选择"), brief: true, keys: "↑ ↓", text: qsTr("上下移动，PgUp PgDn 翻页") },
        { where: "clipboard", group: qsTr("移动与选择"), brief: true, keys: "Shift+Tab", text: qsTr("上一个分组") },
        { where: "clipboard", group: qsTr("移动与选择"), brief: true, keys: c => clipKey(c, "FindGroup", "Ctrl+G"),
          text: qsTr("查找分组：输入名称，Enter 进入，Esc 返回内容搜索"),
          when: c => clipKey(c, "FindGroup", "Ctrl+G").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("移动与选择"), brief: true, keys: "Shift+↑ ↓", text: qsTr("选中多条，也可 Ctrl+单击、Shift+单击；按选的顺序一起粘贴") },
        { where: "clipboard", group: qsTr("移动与选择"), brief: true, keys: "Ctrl+A", text: qsTr("全选（在“全部”中跳过固定和分组）") },
        { where: "clipboard", group: qsTr("移动与选择"), brief: true,
          keys: c => { const k = clipKey(c, "TogglePreview", "Alt+P"); return k.length > 0 ? "→  " + k : "→" },
          text: qsTr("打开或关闭预览"), setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), brief: true, keys: c => clipKey(c, "Pin", "Ctrl+P"), text: qsTr("固定或取消固定"),
          when: c => clipKey(c, "Pin", "Ctrl+P").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), brief: true, keys: "Delete", text: qsTr("删除，Ctrl+Z 撤销") },
        { where: "clipboard", group: qsTr("管理"), keys: "Ctrl+C", text: qsTr("复制；预览里选中了文字时，复制那一段（Enter 粘贴那一段）") },
        { where: "clipboard", group: qsTr("管理"), keys: c => clipKey(c, "SaveFiles", "Ctrl+S"), text: qsTr("保存为文件"),
          when: c => clipKey(c, "SaveFiles", "Ctrl+S").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), keys: c => clipKey(c, "Edit", "Ctrl+E"), text: qsTr("编辑图片，或修改文字"),
          when: c => clipKey(c, "Edit", "Ctrl+E").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), keys: c => clipKey(c, "PinImage", "F3"), text: qsTr("图片或文字贴到屏幕（截图插件）"),
          when: c => clipKey(c, "PinImage", "F3").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), keys: c => clipKey(c, "EditNote", ""), text: qsTr("加备注或改备注"),
          when: c => clipKey(c, "EditNote", "").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), keys: c => clipKey(c, "Mask", ""), text: qsTr("遮住或显示内容"),
          when: c => clipKey(c, "Mask", "").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), keys: c => clipKey(c, "ToggleWindowPin", "Ctrl+T"), text: qsTr("钉住窗口：一直显示在最上面，粘贴后也不收起"),
          when: c => clipKey(c, "ToggleWindowPin", "Ctrl+T").length > 0, setting: { page: "clipboard", tab: 1, part: "clipboardKeysSection" } },
        { where: "clipboard", group: qsTr("管理"), keys: "Ctrl++ / - / 0", text: qsTr("放大、缩小或恢复剪贴板大小（看大图时缩放图片）"), setting: { page: "clipboard", tab: 0, part: "clipboardUiSizeRow" } },
        { where: "clipboard", group: qsTr("管理"), keys: "Shift+F10", text: qsTr("右键菜单") },
        { where: "clipboard", group: qsTr("管理"), keys: qsTr("拖动顶部"), text: qsTr("移动窗口；要每次都开在那里，选“上次的位置”"), setting: { page: "clipboard", tab: 0, part: "clipboardOpenAtRow" } },
        { where: "clipboard", group: qsTr("管理"), keys: "Esc", text: qsTr("关闭；选中了多条时先取消选择") }
    ]

    // The entries of a window that apply in context `c`: the brief ones for
    // the panel, else all of them. [{group, keys, text, setting}, …]
    function entries(where, c, brief) {
        const list = []
        for (const entry of table) {
            if (entry.where !== where || (brief && !entry.brief) || (!c.all && entry.when && !entry.when(c)))
                continue
            list.push({ group: entry.group, keys: typeof entry.keys === "function" ? entry.keys(c) : entry.keys,
                        text: typeof entry.text === "function" ? entry.text(c) : entry.text, setting: entry.setting ?? null })
        }
        return list
    }
}
