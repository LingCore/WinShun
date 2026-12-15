import QtQuick
import WinShun

// 功能一览: what Win顺 does, by what one wants to do. Each row says how it is
// reached now (the user's own keys) and a click tries it, or goes to its
// switch. Found by typing 帮助 in the search box, and from the tray menu.
SettingsPage {
    id: guide

    required property SettingsEditor editor
    required property int pageIndex
    required property string searchKeys    // what opens the search box now; "": nothing set
    required property string clipboardKeys // likewise the clipboard

    // The screenshot plugin is there and on: its rows, else one to get it.
    readonly property bool capture: editor.screenshotInstalled && editor.screenshotHistory
    readonly property string tryIt: qsTr("试一下")

    signal captureCardRequested()
    signal newCommandRequested()

    function tryCapture(item: string): void {
        guide.editor.tryFeature("winshun:plugin/winshun.capture/capture/" + item)
    }
    function switchText(on: bool): string {
        return on ? qsTr("已开启") : qsTr("去开启")
    }

    SettingsSection {
        page: guide.pageIndex
        width: parent.width
        title: qsTr("找东西、打开东西")
        glyph: "ph:magnifying-glass"
        note: guide.searchKeys.length > 0 ? qsTr("打开搜索框：%1。打开后直接打字。点下面任意一行就能试。").arg(guide.searchKeys)
                                          : qsTr("点托盘图标打开搜索框，直接打字。点下面任意一行就能试。")

        SettingsLinkRow {
            iconName: "magnifying-glass"
            title: qsTr("找文件和应用")
            description: qsTr("打名字里的几个字或拼音首字母就行，比如 ndbg 能找到“年度报告”")
            destination: guide.tryIt
            onActivated: guide.editor.tryFeature("search")
        }

        SettingsLinkRow {
            iconName: "file-search"
            title: qsTr("找文件里写过的话")
            description: qsTr("在搜索框里按 Tab 切到“内容”，打记得的那句话")
            destination: guide.editor.contentSearch ? guide.tryIt : qsTr("去开启")
            targetPage: guide.editor.contentSearch ? "" : "scope"
            targetTab: guide.editor.contentSearch ? -1 : 4
            onActivated: if (guide.editor.contentSearch) guide.editor.tryFeature("content")
        }

        SettingsLinkRow {
            iconName: "gear-six"
            title: qsTr("打开某个系统设置")
            description: qsTr("打“蓝牙”“网络”“卸载程序”，回车直接到那一页")
            destination: guide.tryIt
            onActivated: guide.editor.tryFeature("settings")
        }

        SettingsLinkRow {
            iconName: "terminal-window"
            title: qsTr("用关键词启动程序，还能带上文字")
            description: qsTr("比如设关键词 ev，打“ev 年度报告”，就让 Everything 去搜“年度报告”")
            destination: qsTr("添加命令")
            onActivated: guide.newCommandRequested()
        }
    }

    SettingsSection {
        page: guide.pageIndex
        width: parent.width
        title: qsTr("复制和粘贴")
        glyph: "ph:clipboard-text"

        SettingsLinkRow {
            iconName: "clipboard-text"
            title: qsTr("找回复制过的东西")
            description: !guide.editor.clipboard ? qsTr("剪贴板历史没开。开了以后，复制过的文字、图片和文件都能再贴一次")
                       : guide.clipboardKeys.length > 0 ? qsTr("打开：%1。复制过的文字、图片和文件都在，选一个就贴上").arg(guide.clipboardKeys)
                       : qsTr("在搜索框打“剪贴板”，复制过的文字、图片和文件都在，选一个就贴上")
            destination: guide.editor.clipboard ? guide.tryIt : qsTr("去开启")
            targetPage: guide.editor.clipboard ? "" : "clipboard"
            onActivated: if (guide.editor.clipboard) guide.editor.tryFeature("clipboard")
        }
    }

    SettingsSection {
        page: guide.pageIndex
        width: parent.width
        title: qsTr("截图和录屏")
        glyph: "ph:camera"
        note: guide.capture ? qsTr("在搜索框打引号里的词，也能直接开始。") : ""

        SettingsLinkRow {
            shown: guide.capture
            iconName: "camera"
            title: qsTr("截图，画框、打码、写字")
            description: guide.editor.screenshotHotkeys.length > 0
                         ? qsTr("快捷键 %1，或者打“截图”。拖一块区域，旁边就是标注工具").arg(guide.editor.screenshotHotkeys.join(" / "))
                         : qsTr("打“截图”，拖一块区域，旁边就是标注工具")
            destination: guide.tryIt
            onActivated: guide.tryCapture("start")
        }

        SettingsLinkRow {
            shown: guide.capture
            iconName: "arrows-out-line-vertical"
            title: qsTr("截比屏幕长的网页、聊天记录")
            description: qsTr("打“长截图”，框住要滚动的部分，边滚边拼成一张")
            destination: guide.tryIt
            onActivated: guide.tryCapture("long")
        }

        SettingsLinkRow {
            shown: guide.capture
            iconName: "video-camera"
            title: qsTr("把屏幕录下来")
            description: qsTr("打“录屏”，框一块区域，录成视频或动图")
            destination: guide.tryIt
            onActivated: guide.tryCapture("record")
        }

        SettingsLinkRow {
            shown: guide.capture
            iconName: "text-aa"
            title: qsTr("把画面里的字复制出来")
            description: qsTr("打“识别文字”，框一下，图片、视频里的字就复制好了")
            destination: guide.tryIt
            onActivated: guide.tryCapture("ocr")
        }

        SettingsLinkRow {
            shown: guide.capture
            iconName: "push-pin"
            title: qsTr("把图钉在屏幕上对照着看")
            description: qsTr("打“贴图”，剪贴板里的图或刚截的图就浮在最上面")
            destination: guide.tryIt
            onActivated: guide.tryCapture("last")
        }

        SettingsLinkRow {
            shown: !guide.capture
            iconName: "camera"
            title: qsTr("截图、长截图、录屏、识别文字")
            description: qsTr("装上“截图与录屏”插件就能用")
            destination: guide.editor.screenshotInstalled ? qsTr("去开启") : qsTr("去安装")
            onActivated: guide.captureCardRequested()
        }
    }

    SettingsSection {
        page: guide.pageIndex
        width: parent.width
        title: qsTr("在别的软件里")
        glyph: "ph:app-window"
        note: qsTr("这几样不用打开搜索框。点一行去看它的开关。")

        SettingsLinkRow {
            iconName: "eye"
            title: qsTr("选中文件按空格，看一眼里面是什么")
            description: qsTr("资源管理器和桌面里都行：图片、文档、代码、视频直接看，再按一次空格关掉")
            destination: guide.switchText(guide.editor.spacePreview)
            targetPage: "integration"
            targetPart: "spacePreviewRow"
        }

        SettingsLinkRow {
            iconName: "folder-open"
            title: qsTr("保存文件时一下跳到要去的文件夹")
            description: qsTr("“打开”“另存为”窗口下面多一个搜索框，打文件夹名字，回车就过去")
            destination: guide.switchText(guide.editor.dialogBar)
            targetPage: "integration"
            targetPart: "dialogBarRow"
        }

        SettingsLinkRow {
            iconName: "cursor-click"
            title: qsTr("双击空白处，去常用的文件夹")
            description: qsTr("在资源管理器或桌面的空白处双击，弹出文件夹菜单")
            destination: guide.switchText(guide.editor.folderMenu)
            targetPage: "integration"
            targetPart: "folderMenuRow"
        }

        SettingsLinkRow {
            iconName: "hand-grabbing"
            title: qsTr("拖文件时按 ` 键或点中键，扔进收藏的文件夹")
            description: qsTr("键就是 Esc 下面那个。弹出一圈文件夹，往哪个方向松手就放进哪个")
            destination: guide.switchText(guide.editor.dropPie)
            targetPage: "favorites"
            targetPart: "dropPieRow"
        }
    }
}
