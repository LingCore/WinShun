import QtQuick
import WinShun

// 功能一览: what Win顺 does, by what one wants to do. Each row says how it is
// reached now (the user's own keys) and a click tries it, or goes to its
// switch. Found by typing 帮助 in the search box, from the i button, and from the tray menu.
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
    signal pluginLibraryRequested(string categoryKey)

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
        note: guide.searchKeys.length > 0
              ? qsTr("打开搜索框：%1。直接打字搜索；打“帮助 关键词”（如“帮助 预览”）可直接找功能和设置。").arg(guide.searchKeys)
              : qsTr("点托盘图标打开搜索框，直接打字搜索；打“帮助 关键词”（如“帮助 预览”）可直接找功能和设置。")

        SettingsLinkRow {
            searchable: true
            iconName: "magnifying-glass"
            title: qsTr("找文件和应用")
            description: qsTr("打名字里的几个字、拼音首字母或同音字就行，比如 ndbg 能找到“年度报告”")
            keywords: qsTr("搜索;搜文件;拼音;首字母;同音字;找程序;search;pinyin").split(";")
            destination: guide.tryIt
            onActivated: guide.editor.tryFeature("search")
        }

        SettingsLinkRow {
            searchable: true
            iconName: "squares-four"
            title: qsTr("展开完整搜索面板筛选和看大图")
            description: guide.editor.panelHotkey.length > 0
                         ? qsTr("搜索框里按 Ctrl+E（或 %1）展开，按类型、时间、大小、位置筛选，支持分栏预览和大图浏览").arg(guide.editor.panelHotkey)
                         : qsTr("搜索框里按 Ctrl+E 展开，按类型、时间、大小、位置筛选，支持分栏预览和大图浏览")
            keywords: qsTr("搜索面板;大面板;展开;筛选;大图;分栏;预览;快捷筛选;Ctrl+E;F11;panel;filter").split(";")
            destination: guide.tryIt
            onActivated: guide.editor.tryFeature("panel")
        }

        SettingsLinkRow {
            searchable: true
            iconName: "file-search"
            title: qsTr("找文件里写过的话")
            description: qsTr("在搜索框里按 Tab 切到“内容”，打记得的那句话，搜 Word、Excel、PDF 和代码")
            keywords: qsTr("内容搜索;全文搜索;正文;文档;Word;Excel;PDF;WPS;content;fulltext").split(";")
            destination: guide.editor.contentSearch ? guide.tryIt : qsTr("去开启")
            targetPage: guide.editor.contentSearch ? "" : "scope"
            targetTab: guide.editor.contentSearch ? -1 : 4
            onActivated: if (guide.editor.contentSearch) guide.editor.tryFeature("content")
        }

        SettingsLinkRow {
            searchable: true
            iconName: "funnel"
            title: qsTr("用搜索语法精确缩小范围")
            description: qsTr("比如 ext:pdf、dm:7d、size:>10mb、:folder 或正则，点搜索框底栏 i 按钮随时填入例子")
            keywords: qsTr("搜索语法;筛选;条件;扩展名;后缀;时间;大小;正则;ext;dm;size;regex;syntax").split(";")
            destination: qsTr("查看语法")
            targetPage: "keys"
            targetTab: 2
        }

        SettingsLinkRow {
            searchable: true
            iconName: "star"
            title: qsTr("把常用文件、文件夹和命令放进收藏夹")
            description: qsTr("点搜索框星标或按 Alt+B 管理收藏，可设关键词或全局快捷键一键打开")
            keywords: qsTr("收藏;收藏夹;星标;常用;快捷启动;Alt+B;favorites;bookmarks").split(";")
            destination: qsTr("去管理")
            targetPage: "favorites"
        }

        SettingsLinkRow {
            searchable: true
            iconName: "gear-six"
            title: qsTr("打开某个系统设置")
            description: qsTr("打“蓝牙”“网络”“卸载程序”，回车直接到那一页；打“xx设置”直达 Win顺 对应设置")
            keywords: qsTr("系统设置;控制面板;蓝牙;网卡;卸载;Windows;settings").split(";")
            destination: guide.tryIt
            onActivated: guide.editor.tryFeature("settings")
        }

        SettingsLinkRow {
            searchable: true
            iconName: "terminal-window"
            title: qsTr("用关键词启动程序，还能带上文字")
            description: qsTr("比如设关键词 ev，打“ev 年度报告”，就让 Everything 去搜“年度报告”")
            keywords: qsTr("自定义命令;关键词;命令行;启动程序;command").split(";")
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
            searchable: true
            iconName: "clipboard-text"
            title: qsTr("找回复制过的东西")
            description: !guide.editor.clipboard ? qsTr("剪贴板历史没开。开了以后，复制过的文字、图片和文件都能再贴一次")
                       : guide.clipboardKeys.length > 0 ? qsTr("打开：%1。复制过的文字、图片和文件都在，选一个就贴上").arg(guide.clipboardKeys)
                       : qsTr("在搜索框打“剪贴板”，复制过的文字、图片和文件都在，选一个就贴上")
            keywords: qsTr("剪贴板;剪切板;粘贴板;历史;纯文本;分组;Win+V;clipboard;paste").split(";")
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
            searchable: true
            shown: guide.capture
            iconName: "camera"
            title: qsTr("截图，画框、打码、写字")
            description: guide.editor.screenshotHotkeys.length > 0
                         ? qsTr("快捷键 %1，或者打“截图”。拖一块区域，旁边就是标注工具").arg(guide.editor.screenshotHotkeys.join(" / "))
                         : qsTr("打“截图”，拖一块区域，旁边就是标注工具")
            keywords: qsTr("截图;标注;打码;马赛克;圆角;screenshot;capture;annotate").split(";")
            destination: guide.tryIt
            onActivated: guide.tryCapture("start")
        }

        SettingsLinkRow {
            searchable: true
            shown: guide.capture
            iconName: "arrows-out-line-vertical"
            title: qsTr("截比屏幕长的网页、聊天记录")
            description: qsTr("打“长截图”，框住要滚动的部分，边滚边拼成一张")
            keywords: qsTr("长截图;滚动截图;拼图;聊天记录;long screenshot;scroll").split(";")
            destination: guide.tryIt
            onActivated: guide.tryCapture("long")
        }

        SettingsLinkRow {
            searchable: true
            shown: guide.capture
            iconName: "video-camera"
            title: qsTr("把屏幕录下来")
            description: qsTr("打“录屏”，框一块区域，录成视频或动图")
            keywords: qsTr("录屏;录像;动图;GIF;MP4;record;screen recording").split(";")
            destination: guide.tryIt
            onActivated: guide.tryCapture("record")
        }

        SettingsLinkRow {
            searchable: true
            shown: guide.capture
            iconName: "text-aa"
            title: qsTr("把画面里的字复制出来")
            description: qsTr("打“识别文字”，或在截图设置里录快捷键；框一下，图片、视频里的字就复制好了")
            keywords: qsTr("识别文字;OCR;提取文字;二维码;翻译;截图翻译;text recognition").split(";")
            destination: guide.tryIt
            onActivated: guide.tryCapture("ocr")
        }

        SettingsLinkRow {
            searchable: true
            shown: guide.capture
            iconName: "push-pin"
            title: qsTr("把图钉在屏幕上对照着看")
            description: qsTr("打“贴图”，剪贴板里的图或刚截的图就浮在最上面")
            keywords: qsTr("贴图;置顶;浮窗;对照;pin;overlay").split(";")
            destination: guide.tryIt
            onActivated: guide.tryCapture("last")
        }

        SettingsLinkRow {
            searchable: true
            shown: !guide.capture
            iconName: "camera"
            title: qsTr("截图、长截图、录屏、识别文字")
            description: qsTr("装上“截图与录屏”插件就能用")
            keywords: qsTr("截图;长截图;录屏;贴图;识别文字;OCR;screenshot;capture").split(";")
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
            searchable: true
            iconName: "eye"
            title: qsTr("选中文件按空格，看一眼里面是什么")
            description: qsTr("资源管理器和桌面里都行：图片、文档、代码、PDF、视频直接看，再按一次空格关掉")
            keywords: qsTr("空格预览;预览;不打开;看文件;QuickLook;space;preview").split(";")
            destination: guide.switchText(guide.editor.spacePreview)
            targetPage: "integration"
            targetPart: "spacePreviewRow"
        }

        SettingsLinkRow {
            searchable: true
            iconName: "folder-open"
            title: qsTr("保存文件时一下跳到要去的文件夹")
            description: qsTr("“打开”“另存为”窗口下面多一个搜索框，打文件夹名字，回车就过去；Ctrl+G 跳到已打开的文件夹")
            keywords: qsTr("对话框;打开;另存为;保存;跳转;Ctrl+G;dialog;save;open").split(";")
            destination: guide.switchText(guide.editor.dialogBar)
            targetPage: "integration"
            targetPart: "dialogBarRow"
        }

        SettingsLinkRow {
            searchable: true
            iconName: "cursor-click"
            title: qsTr("双击空白处，去常用的文件夹")
            description: qsTr("在资源管理器或桌面的空白处双击，弹出文件夹菜单")
            keywords: qsTr("双击空白处;文件夹菜单;中键;常用文件夹;folder menu;double click").split(";")
            destination: guide.switchText(guide.editor.folderMenu)
            targetPage: "integration"
            targetPart: "folderMenuRow"
        }

        SettingsLinkRow {
            searchable: true
            iconName: "hand-grabbing"
            title: qsTr("拖文件时按 ` 键或点中键，扔进收藏的文件夹")
            description: qsTr("` 键就是 Esc 下面那个。弹出一圈文件夹，往哪个方向松手就放进哪个")
            keywords: qsTr("收藏圆盘;拖放;拖拽;归档;移动文件;drop pie;drag").split(";")
            destination: guide.switchText(guide.editor.dropPie)
            targetPage: "favorites"
            targetPart: "dropPieRow"
        }

        SettingsLinkRow {
            searchable: true
            iconName: "layout"
            title: qsTr("在任务栏上放一个 Win顺 搜索框")
            description: qsTr("直接在 Windows 任务栏上点击或打字搜索，也可接管 Win+S")
            keywords: qsTr("任务栏;搜索框;Win+S;托盘;taskbar").split(";")
            destination: guide.switchText(guide.editor.taskbarSearchBox)
            targetPage: "integration"
            targetTab: 0
        }
    }

    SettingsSection {
        page: guide.pageIndex
        width: parent.width
        title: qsTr("更多功能（插件库）")
        glyph: "ph:puzzle-piece"
        note: qsTr("需要时再安装，不占多余内存。在左上角直接搜功能名也能找到插件库里的插件。")

        SettingsLinkRow {
            searchable: true
            iconName: "translate"
            title: qsTr("翻译、查词、离线本地模型与按意思找")
            description: qsTr("tr 翻译、dict 离线词典、? 按意思找文档，本地模型可完全离线运行")
            keywords: qsTr("翻译;词典;本地模型;AI;按意思找;语义搜索;translate;dict;llm;semantic").split(";")
            destination: qsTr("查看插件")
            onActivated: guide.pluginLibraryRequested("ai")
        }

        SettingsLinkRow {
            searchable: true
            iconName: "squares-four"
            title: qsTr("桌面盒子、鼠标手势、两步验证码、日历与压缩包搜索")
            description: qsTr("还有剪贴板多设备同步、云备份、窗内定位、窗口置顶、资源管理器标签页等官方插件")
            keywords: qsTr("插件库;桌面盒子;鼠标手势;两步验证码;OTP;农历;日历;压缩包;同步;云备份;窗内定位;置顶;标签页;plugins;gallery").split(";")
            destination: qsTr("浏览插件库")
            onActivated: guide.pluginLibraryRequested("")
        }
    }
}
