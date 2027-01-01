# Win顺 插件开发

官方原生可选插件的最低宿主版本各自写在清单的 `minWinShun` 里（比如截图 0.18.0、资源管理器标签页 0.19.0），由主仓库发布脚本生成 `.wsplugin`，继续在现有 WinShun-plugins 仓库分发，条目为 `bundled: false`。内容提供者在“全部”里的前几行排在第一屏（前 3 条排在前 5 个名称结果之后），从 Win顺 0.19.0 起。官方原生包继续按该仓库的入口白名单分发；社区 exe/dll 包按本文的未审核原生类别收录。已发布同版本包不得替换内容，改动时升插件版本，详见插件仓库的[维护者说明](https://github.com/LingCore/WinShun-plugins/blob/main/CONTRIBUTING.md#维护者)。

Win顺 的插件给搜索框加关键字命令、把结果混进列表。界面和插件一般都以普通用户权限运行（只有带 `elevated` 的插件，在 Win顺 以管理员身份运行时，才跟着以管理员身份运行，见“权限”），读取 NTFS 索引的是独立服务；插件崩了、慢了都不拖累主程序。三种写法，一份协议：

第一次做插件，可以在“设置 → 插件 → 插件库”点“创建插件”，从能运行的模板开始。“复制 AI 开发提示”会复制协议、SDK、验证和投稿要求；创建的目录也带有同一份 [DEVELOPMENT.md](../src/plugins-sdk/DEVELOPMENT.md)。插件库和[社区投稿入口](https://github.com/LingCore/WinShun-plugins)共用现有分发体系。新插件点“安装并启用”，需要权限时先征求同意；拒绝后保留安装、保持关闭。更新保留原来的开关，本地压缩包安装不自动启用。

| 写法 | 要写什么 | 适合 |
|---|---|---|
| **零代码** | 只有 `plugin.json` | 关键字开网址、开程序、跳文件夹、保存的搜索、固定清单 |
| **一次性脚本**（`once`） | 任何语言；查询从环境变量进，结果打印到 stdout | 几十行的小工具，偶尔用 |
| **常驻**（`resident`） | 任何语言；stdio 上一行一条 JSON-RPC | 每键都查的、要缓存的、PowerShell（它冷启动慢） |

随 Win顺 装好的插件在 `<安装目录>\plugins\`（默认全部关着，设置 → 插件 里打开）：`winshun.tools`（计算器、单位换算、颜色、时间戳、UUID、Base64、哈希；C++）、`winshun.kill`（结束进程；C++，要 `elevated`：Win顺 以管理员身份运行时，系统服务和别的用户的进程也能结束，#517）、`winshun.go`（零代码）、`winshun.switches`（系统开关；C++ 常驻，见“系统开关提供者”）。

升级后原来开着的功能如果没能恢复，“已安装”页会保留原因，提供“重试恢复”和本地包安装，原来的设置和数据保留。

Win顺 自己的另外几个插件不随安装包，在插件库里，要用时装上（设置 → 插件 → 插件库；源码在 `src\<名字>-plugin\`，清单和 README 在其中的 `package\`）：`winshun.capture`（截图与录屏；C++，用 Win顺 自己的 Qt，见下面“有自己窗口的常驻插件”；要 `elevated`：Win顺 以管理员身份运行时，长截图也能自动滚动以管理员身份运行的程序，#517）、`winshun.cloudbackup`（云备份：把设置备份自动传到 WebDAV 或 GitHub 私有仓库，`cloud` 立即备份，云端的备份可以恢复、存到本机或删除（1.2.0，#502）；C++ 常驻、eager，用 `winshun:backup` 让 Win顺 做出备份、恢复备份，恢复哪些内容由用户在 Win顺 的设置页里选，插件自己只管传文件，GitHub #276）、`winshun.semantic`（按意思找：`? 一句话` 按文档讲的内容找文件，用你选的嵌入模型——本地模型插件、本机的 Ollama，或云服务的密钥；C++ 常驻，用 `winshun:content` 拿 Win顺 已经读出的文字）、`winshun.localsend`（局域网传输：同一网络里的手机、电脑互传文件和文字，兼容 LocalSend；`传` 或 `ls`，或文件右键菜单的"用局域网发送…"；C++ 常驻、eager，用到 `network:listen`、`notifications` 和 `files` 触发）、`winshun.sync`（剪贴板同步：在自己的几台 Windows 电脑和 Mac（Mac顺）之间同步剪贴板里的文字、图片、文件和文件夹，ShunSync v1 协议（[shunsync-protocol.md](shunsync-protocol.md)，和 Mac顺 共用的测试向量在 [shunsync-test-vectors.json](shunsync-test-vectors.json)），端到端加密、不用账号也没有服务器；`同步` 或 `sync`；C++ 常驻、eager，用到 `network:listen`、`clipboard:read`、`clipboard:write` 和 `notifications`）、`winshun.break`（休息提醒：每 20 分钟小休、隔一次大休，提前一个小条，到点调暗所有显示器显示倒计时；`休息` 或 `break`；C++ 常驻、eager，只要 `ui`，自己画窗口、休息时用键盘钩子拦按键）、`winshun.explorer-tabs`（资源管理器标签页：新开的文件夹窗口并成已开着的资源管理器窗口里的一个标签页，像 ExplorerTabUtility；按住 Ctrl+Shift 打开就还是新窗口；`标签页` 或 `tabs` 看状态、暂停；C++ 常驻、eager，要 `ui` 和 `elevated`（Win顺 以管理员身份运行时，也能并以管理员身份运行的窗口），用 ShellWindows 事件和 WinEvent 钩子，不往资源管理器里注入东西；关键词命令只为能暂停，主要功能不靠输入）、`winshun.gestures`（鼠标手势：按住右键画出手势，松开执行设好的动作，画时有轨迹和将要做的事；`手势` 或 `gestures` 列出手势、暂停；C++ 常驻、eager，要 `ui`（低级鼠标钩子、分层窗口、SendInput），手势填了程序或网址时用 `processes` 和 `winshun:open` 请 Win顺 打开；普通权限，碰不到以管理员身份运行的窗口）、`winshun.expander`（缩写展开：在任何程序里打出缩写，再按空格或标点就换成设好的文字，紧接着按退格撤回；`缩写` 或 `expander` 列出、暂停；C++ 常驻、eager，只要 `ui`（低级键盘和鼠标钩子、SendInput），设置里的缩写是 `"multiline": true` 的多行文本，所以要 0.41.0；输入法在中文状态、Win顺 自己的窗口和以管理员身份运行的窗口里不换）、`winshun.otp`（两步验证码：`otp` 或 `验证码` 列出账号和此刻的验证码，Enter 复制，不进剪贴板历史；从剪贴板里的链接、密钥添加，从 Bitwarden、2FAS、Aegis 等导出的文件导入，GitHub #812；C++ 常驻、lazy，密钥用 DPAPI 加密存在自己的数据文件夹，管理窗口用 `hostUi` 画，可以当 C++ 插件用 `hostUi` 的例子）、`winshun.deskbox`（桌面盒子：轻量贴壁纸桌面收纳盒，支持真实文件夹映射、Win顺 索引智能盒子、多标签、随手记、`Win+Alt+Space` 速览与盒内拼音筛选、`Win+Alt+P` 隐私遮蔽和可撤销自动归类；`盒子`、`桌面` 或 `desk`，文件夹右键「映射为桌面盒子」；C++ 常驻、eager，纯 Win32 + Direct2D 软件绘制 + `hostUi` 管理窗，用 `ui`、`winshun:search`、`winshun:open`、`files:write`，不注入资源管理器、不提权）、`winshun.topmost`（窗口置顶：快捷键让当前窗口一直在其他窗口上面，再按一次取消，`置顶` 或 `top` 列出窗口并解析 UWP 应用真实程序名与图标；C++ 常驻、eager，要 `ui` 和 `elevated`（Win顺 以管理员身份运行时，管理员窗口也能置顶）；快捷键是 `hotkey` 型设置，由 Win顺 代注册，所以要 0.45.0；普通权限下管理员窗口改不了，窗口上会写明）、`winshun.window-find`（窗内定位：在经典列表和树形控件里直接打拼音定位条目，或按 `Win+Alt+F` / 打 `窗内`、`定位`、`wf` 用 UI Automation 拼音搜索任意活动窗口的标签页、按钮、列表项与开关，并实时画强调色高亮框；C++ 常驻、eager，要 `ui` 和 `elevated`，不注入、不常驻键盘钩子，需 0.46.0）、`winshun.mic-feedback`（语音与麦克风：支持纯本地麦克风波形检测（不录音、不联网，右侧波形 + 左侧程序/Win顺图标与多程序角标）、全局语音输入（零键盘钩子 Raw Input `右 Alt` 长按说话、双击免提锁定、Esc 取消；多模型 sherpa-onnx 按语言自动推荐 Qwen3-ASR 0.6B / Parakeet TDT / Whisper Large-v3-Turbo 或轻量 SenseVoice-Small，亦可选硅基流动/Groq/智谱/OpenAI 兼容云端识别，支持个人热词与多音字离线纠偏、可选本地/云端 AI 润色、不污染剪贴板历史的智能粘贴与语音历史）与**语音控制 Win顺/Windows**（`右 Ctrl` 独立指令键或“小助手/嘿助手”口令唤醒，两级混合引擎：内置 <1 ms 本地意图引擎支持搜文件、开/关软件、音量/媒体、深浅色/扩展名/隐藏文件/蓝牙/Wi-Fi/保持唤醒/锁屏、截图/OCR/翻译与一句话导出诊断日志，复杂口语可选 AI 白名单语义兜底）；`麦`、`麦克风`、`语音`、`mic` 或 `voice` 看状态、搜历史、切模式与管理模型；C++ 常驻、eager，需 `ui`、`elevated`、`network`、`clipboard:read`、`clipboard:write`、`winshun:open`、`system:settings` 与 0.49.0）、`winshun.translate`（翻译：`tr 句子`，用你自己的 DeepL 或 OpenAI 兼容接口，要自己填 API 密钥，或者用本机的“本地模型”离线翻译；C++ 常驻，`debounceMs` 300，先推一行"翻译中…"，聊天类服务的译文边出边显示）、`winshun.localmodel`（本地模型：在本机跑 llama.cpp 的模型，断网也能翻译、按意思找（对话模型和嵌入模型各一个）；一键下载推荐模型或选自己的 .gguf，有显卡用显卡；C++ 常驻、eager，`processes` 启动 llama-server，`network:listen` 只开 127.0.0.1 的 OpenAI 兼容接口；`memoryMB` 16384，所以要 0.49.0）、`winshun.bookmarks`（浏览器书签：`bm 词` 搜 Chrome 和 Edge 的书签；C++ 一次性）、`winshun.ocr-search`（图片文字搜索：`ocr 词` 搜图片、扫描 PDF 和文档内嵌图片里的文字，也在“内容”和“全部”里出结果；C++ 常驻，插件包的最低版本是构建它的 Win顺 版本）、`winshun.models`（模型预览：打开 FBX、OBJ 模型旋转、平移、缩放着看，多个模型各一个标签页；`模型`、`fbx`、`obj` 开窗，窗口里的开关能让双击 `.fbx`、`.obj` 直接打开（默认关），同时在资源管理器的右键菜单里加“预览模型”；C++ 常驻、用时才起，插件包的最低版本是构建它的 Win顺 版本）、`winshun.media`（媒体预览增强：为空格预览与预览窗补充基于独立进程 LGPL FFmpeg 的视频/音频解码兜底，自动接管系统播不了的索尼 H.265 10-bit 4:2:2 + LPCM MP4、MKV/MOV/MXF/ProRes 与高精度 WAV，关窗即退出释放全部内存；`media`/`解码` 查状态，C++ 一次性 `strict` 沙箱，插件包的最低版本是构建它的 Win顺 版本）、`winshun.devtools`（开发工具：先有 JSON 工具，`json` 看剪贴板或输入的 JSON，复制格式化、压缩、转义后的结果，Enter 打开窗口树形查看、搜索键名和值；直接粘贴进搜索框的 JSON 也认，`.json` 等文件右键「用 JSON 工具查看」；C++ 常驻、lazy，用 Win顺 自己的 Qt，要 `ui`、`clipboard:read`、`clipboard:write`，用到 `regex` 和 `files` 触发与 `details`；插件包的最低版本是构建它的 Win顺 版本）、`winshun.archive`（压缩包搜索：按文件名找 zip、7z、rar、tar.gz 等压缩包里的文件，直接搜或 `zip 名字`；C++ 常驻、eager、`strict` 沙箱，用 `winshun:search` 的 `list_files` 向 Win顺 要压缩包的清单，自己只读每个包的文件列表，是内容检索提供者，行用 `details` 把包里的文件交给内容详情和预览；插件包的最低版本是构建它的 Win顺 版本）、`winshun.web`（网页搜索：不带程序的声明式插件，网站在插件设置里管理，见下面“网页搜索”）。以前随安装包、你又开着的，升级后 Win顺 自动从插件库装上，设置照旧。每个都是一份能跑的示例，有 README。

别人写的插件、以及分享你自己的插件：[WinShun-plugins](https://github.com/LingCore/WinShun-plugins)（设置 → 插件 → 插件库 里直接安装和更新：下载后先核对大小和 sha256，再走和压缩包一样的安装；也可以自己下载 `.wsplugin`，在“已安装”里从压缩包安装；投稿见那里的 CONTRIBUTING）。插件库在打开这一页（十分钟内不重复取）、点“刷新”或安装时联网；开着“自动更新插件”、又装了插件库里的插件时，每天、Win顺 换了版本后以及更新 Win顺 时还会在后台检查一次更新。上次的列表存在数据文件夹的 `plugin-index.json`。

**别人写的插件由作者维护。** 用着有问题，在插件卡片的“…”菜单点“向作者反馈问题”：打开作者仓库的 Issues（插件库登记的 `repo`；不是从插件库装的，按插件的 `homepage`：GitHub 仓库就开它的 Issues，别的网址就开那个网址）。插件没写主页时，“主页”打开插件库登记的仓库。Win顺 的 Issues 只管 Win顺 本身和官方插件（官方插件的“向作者反馈问题”就是 Win顺 的 Issues）。投稿时 `repo` 写你自己的仓库，并开着 Issues。

**网页搜索**现在统一为插件库中的 `winshun.web` 2.0（源码和清单在 `src/web-plugin/package`）。它使用声明式宿主能力，不运行额外进程；展开插件卡片管理网站和搜索建议。旧内置网页搜索与已启用零代码示例的配置一次性合并，卸载保留配置。新用户默认不启用，旧用户通过现有插件恢复流程安装，离线时保留数据并可重试。

English version: [plugins.en.md](plugins.en.md).

## 快速开始

插件 = 一个文件夹，放在 `%LOCALAPPDATA%\WinShun\plugins\<id>\`，里面一个 `plugin.json`。最快的路：设置 → 插件 → 已安装 → 开发者模式（打开后多一个“开发者”标签）→ **新建插件…**，选一种语言，模板连 SDK 文件一起生成好，打开开关就能用；改了脚本会自动重新加载，"消息记录"里能看到每一条往来。

下面三个例子各自五分钟。

### 1. 零代码：一个关键字开一个网址

`%LOCALAPPDATA%\WinShun\plugins\me.npm\plugin.json`：

```json
{
  "manifest": 1,
  "id": "me.npm",
  "name": "npm",
  "version": "1.0.0",
  "commands": [
    {"id": "npm", "keyword": "npm", "title": "搜 npm 包", "run": {"url": "https://www.npmjs.com/search?q=%s", "home": "https://www.npmjs.com/"}}
  ]
}
```

输入 `npm lodash`，Enter 打开搜索页；只输入 `npm `（带空格）打开首页。`run` 还可以是 `{"program": "C:\\…\\code.exe", "args": "%s"}`（加 `"suggest": "paths"`，输入的词会按名字找文件和文件夹，列在命令那一行上面，Enter 把选中的完整路径填进 `%s`；`"files"` 只找文件，`"folders"` 只找文件夹；0.32.0 起）、`{"folder": "%USERPROFILE%\\Downloads"}`、`{"search": {"query": "ext:pdf %s", "scope": "files"}}`（等于在搜索框里输入它），或 `{"items": [{"id": …, "title": …, "open": {"path": …}}]}`（固定清单，输入的词用来筛选）。

零代码路径以 `%USERPROFILE%\Desktop`、`Documents`、`Downloads`、`Pictures`、`Music`、`Videos` 开头时，按 Windows 已知文件夹解析到当前设置的位置，支持迁移到其他盘、OneDrive 和网络目录，也支持后接子路径。`%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup` 同样读取 Windows 当前的启动文件夹。`run.folder`、`run.program`、工作目录和固定清单的 `open.path`、含变量的副标题使用相同规则。直接填写的绝对路径按填写的地址打开。

### 2. Python 一次性：几行脚本

`me.hello\plugin.json`：

```json
{
  "manifest": 1,
  "id": "me.hello",
  "name": "Hello",
  "version": "1.0.0",
  "runtime": {"mode": "once", "program": "python", "script": "main.py"},
  "commands": [{"id": "hi", "keyword": "hi", "title": "打招呼", "hint": "名字"}]
}
```

`me.hello\main.py`（把 `winshun.py` 从 `src/plugins-sdk/` 复制过来，或者用 设置 → 插件 里的"新建插件…"选 Python 模板）：

```python
import winshun

q = winshun.query()                      # q.text 是关键字后面的文字
winshun.reply([
    winshun.item("hi", f"你好，{q.text}", "按 Enter 复制", copy=q.text),
    winshun.item("len", f"{len(q.text)} 个字", valid=False),
])
```

每次查询起一个 Python 进程（几十毫秒）。不用 SDK 也行：从环境变量 `WS_QUERY` 读，往 stdout 打印 `{"items": [...]}`、一个数组，或者纯文本行（每行一条，Enter 复制）。

### 3. PowerShell 常驻：一个进程一直开着

`me.ps\plugin.json`：

```json
{
  "manifest": 1,
  "id": "me.ps",
  "name": "PS",
  "version": "1.0.0",
  "runtime": {"mode": "resident", "program": "powershell", "script": "main.ps1"},
  "commands": [{"id": "ps", "keyword": "ps", "title": "PowerShell"}]
}
```

`me.ps\main.ps1`（**带 BOM 的 UTF-8**；`WinShun.psm1` 复制到旁边）：

```powershell
Import-Module "$PSScriptRoot\WinShun.psm1"
Start-WinShunPlugin -Name 'me.ps' -OnQuery {
    param($q, $plugin)
    @(New-WinShunItem -Id 'hi' -Title "你好，$($q.text)" -Copy $q.text)
}
```

第一次用时 PowerShell 要几百毫秒启动，之后每次几毫秒；10 分钟不用自动退出。C++ 的写法见 `src/plugins-sdk/winshun.h` 开头和 `src/tools-plugin/`。

## SDK

三个文件在仓库的 `src/plugins-sdk/`，"新建插件…"会复制进插件文件夹。它们只是把协议包起来，不用也可以。

| 文件 | 一次性 | 常驻 |
|---|---|---|
| `winshun.py` | `query()`、`settings()`、`item(...)`、`reply(items)`、`is_action()` / `action_request()` / `effects(...)` | `serve(on_query, on_action=None, on_settings=None, on_details=None, on_ui_event=None)`；处理函数收到 `(q, plugin)`，`plugin.partial()`、`plugin.log()`、`plugin.notify_user()`、`plugin.toast()`、`plugin.progress()`、`plugin.refresh()`、`plugin.status()`、`plugin.tool(name, **args)`（别的线程里也能调，比如自己窗口的线程：`serve()` 把回答交给它）、`plugin.update_settings(values)`、`plugin.settings`、`plugin.capabilities`；用主程序渲染原生窗口调 `plugin.open_ui(title, body, …)`、`plugin.update_ui(…)`、`plugin.ui_patch(patch)`、`plugin.ui_notice(text)`、`plugin.close_ui()`（构造节点可用 `winshun.ui_node(type, **props)`），交互回调 `on_ui_event(event, plugin)`；有自己窗口的插件再给 `serve()` 传 `on_initialized`、`on_appearance`（`plugin.appearance`）、`on_show_settings`、`on_tray_menu` / `on_menu`、`on_hotkey`（配 `plugin.register_hotkeys(keys)`；自己注册的报给 `plugin.hotkeys(keys)`）、`on_shutdown`，见下面“使用主程序原生界面”与“有自己窗口的常驻插件”；`plugin.edit_picture()` 配 `on_picture_edited` |
| `WinShun.psm1` | `Get-WinShunQuery`、`Get-WinShunSettings`、`New-WinShunItem`、`Send-WinShunReply`、`Send-WinShunEffects` | `Start-WinShunPlugin -OnQuery {…} -OnAction {…} -OnDetails {…} -OnShowSettings {…} -OnUiEvent {…}`、`Send-WinShunPartial`、`Write-WinShunLog`、`Send-WinShunNotify`、`Send-WinShunToast`、`Send-WinShunProgress`、`Invoke-WinShunTool`、`Open-WinShunUi`、`Update-WinShunUi`、`Close-WinShunUi`；`-OnPictureEdited` |
| `winshun.h` | `winshun::onceQuery()`、`onceSettings()`、`once(items)`、`onceAction()` / `onceEffects()` | 派生 `winshun::Plugin`，重写 `query()`（和 `queryResult()`、`action()`、`settingsChanged()`、`showSettings()`、`uiEvent(const Json&)`、`initialized()`、`shuttingDown()`、`appearanceChanged()`、`details()`、`hotkey(key)`），`serve()`；成员 `partial()`、`log()`、`notifyUser()`、`toast()`、`progress()`、`refresh()`、`status()`、`updateSettings()`、`tool()`、`hasHostUi()`、`openUi()`、`updateUi()`、`closeUi()`、`settings()`、`capabilities()`（`initialize` 给的能力表：`hostHotkeys`、`details`、`hostUi`，0.49.0 起还有 `settingsLinks`，见下面 item 的 `open.url`，0.54.0 起还有 `statusLinks`，0.57.0 起还有 `statusCards`、`statusCopy`，见 `winshun/status`；以及 `commandLinks`、`statusChoiceAction`，0.76.0 起还有 `pictureEdit`）；这些成员可以在别的线程里调（发送有锁；`tool()` 在别的线程里调时由 `serve()` 所在的线程把回答交给它，可以给一个 `canceled` 标志，插件要停时置位，调用马上返回错误）；让 Win顺 代注册快捷键用 `registerHotkeys(keys)`（0.46.0 起，要在 `serve()` 所在的线程里调，比如 `initialized()`、`settingsChanged()`），按下时回调 `hotkey(key)`，见下面“有自己窗口的常驻插件”里的 `register_hotkeys`；`editPicture()` 配 `pictureEdited()`、`hasPictureEdit()` |

effects 的辅助：Python `winshun.hide() / keep() / notify(text) / copy(text) / set_query(text) / open_path(path) / open_url(url) / replace(items)`；PowerShell `New-WinShunEffect -Hide / -Keep / -Notify / -Copy / -SetQuery / -OpenPath / -OpenUrl / -Replace`；C++ `winshun::effect::hide()` 等。

## manifest（plugin.json）字段

顶层：

| 字段 | 必需 | 说明 |
|---|---|---|
| `manifest` | 是 | 架构版本，现在是 `1`；比 Win顺 认识的新就装不上 |
| `id` | 是 | `作者.名字`，只许 `[a-z0-9._-]`，和文件夹名一致 |
| `name` | 是 | 显示名；字符串，或 `{"zh": …, "en": …}` 按界面语言取（下同"文字"） |
| `version` | 是 | 如 `1.2.0`；同 id 装更低版本时会问 |
| `description` | 否 | 一句话（文字） |
| `author`、`homepage`、`license` | 否 | 卡片上显示；`homepage` 是链接：要是 `http://` 或 `https://` 开头的完整网址，卡片“…”菜单和插件库条目上才会有「主页」（别的写法不当链接，也不会被打开）；不是从插件库装的插件，“向作者反馈问题”也按它找地方 |
| `icon` | 否 | 插件文件夹里的 PNG / JPG / ICO（深色主题有 `名字.dark.png` 就用它；**不支持 SVG**）；没有就用第一个命令的图标 |
| `minWinShun` | 否 | 低于它不启用 |
| `runtime` | 脚本 / 常驻必需 | 见下 |
| `permissions` | 否 | 见"权限" |
| `commands` | 是 | 至少一个。官方声明式插件 `winshun.web` 和 `winshun.design` 可留空数组 |
| `embeddedPng` | 否 | 仅供 `winshun.design` 使用，按扩展名指定文件内的 PNG 路径，如 `{"cdr":"previews/thumbnail.png"}`。不声明 `runtime`，`commands` 为空数组。只影响内置预览 |
| `settings` | 否 | 见"设置项" |
| `ai` | 否 | `{"expose": true}`：允许命令成为 AI 的工具（用户还要在设置里打开），见"给 AI 用" |
| `trayMenu` | 否 | 托盘菜单里一个子菜单的标题（文字），见下面"有自己窗口的常驻插件" |
| `pictures` | 否 | `["pin", "edit"]`：剪贴板历史里的图片、结果里的图片文件，右键菜单的"贴到屏幕""编辑"交给这个插件，见下面"有自己窗口的常驻插件" |
| `settingsWindow` | 否 | `true`：插件有自己的设置窗口，卡片上多一个"设置"按钮，见下面"有自己窗口的常驻插件" |
| `translate` | 否 | 本插件哪个命令能翻译（写它的 `id`，如 `"tr"`）。截图的"翻译"（`translate_text`）会把文字当作这个命令的输入交给它：第一行的 `copy` 是译文（多行原文时一行对一行交回）；第一行 `id` 为 `setup` 表示还没设好翻译服务（或者服务不认密钥），它的标题就是要用户去设的事，换下一个翻译插件试。调用方提供非空的 `previewToken`（每次调用唯一，最多 64 个字符）时，常驻翻译插件收到的 `query` 带 `acceptPartial: true`。此时可用 `query/partial`（`replace: true`）把目前的译文放在第一行的 `copy` 中。宿主只向调用实例发 `translationPreview` 通知（`token` 和 `text`），最后仍以工具的正式回答为准。命令要由插件自己的程序回答，不能是零代码命令。0.32.0 起 |

`runtime`：

| 字段 | 说明 |
|---|---|
| `mode` | `once` 或 `resident` |
| `program` | `python`、`pwsh`、`powershell`、`node`，或插件文件夹里的 exe（相对路径）。找不到解释器时卡片上写"需要 Python 3"并给下载链接；找到的用不了时写明是哪个文件、为什么（见下面"找不到 Python"） |
| `script` | 入口脚本，默认 `main.py` / `main.ps1` / `main.js` |
| `args` | 附加参数（数组） |
| `cwd` | 工作目录，默认插件文件夹 |
| `env` | 额外环境变量（`WS_*` 不能覆盖） |
| `encoding` | stdout 的编码：`utf-8`（默认）或 `oem`（Windows PowerShell 5.1 不设编码时的输出；模板已经把输出设成 UTF-8，不需要） |
| `timeoutMs` | 一次查询的上限：常驻默认 1500，一次性默认 3000，最大 10000 |
| `debounceMs` | 防抖：打字停下这么久才查询。一次性插件默认 120（每键都起进程太浪费）；常驻插件默认 0（每键都问），每次查询都联网的设上它（翻译用 300），停顿时进程照样先起来 |
| `idleExitSec` | 常驻插件空闲多久退出，默认 600；`0` 不退。有窗口开着时不退（主程序为它渲染的，或它自己画的：JSON 窗口那样），免得关掉正在编辑的东西 |
| `start` | 常驻：`lazy`（默认，第一次用到时起）或 `eager`（启用且配置、权限应用完成后异步启动；用于快捷键、后台接收和推送，不再固定等待 10 秒） |
| `memoryMB` | 作业对象的内存上限（每个进程，含它启动的子进程），默认 512，最大 16384（0.49.0 起；更早的 Win顺 最大 2048，多写的按 2048 算）。显卡上的模型占的显存在 Windows 上也算进进程的提交内存 |
| `sandbox` | `normal`（默认：中完整性，和你一样）或 `strict`（低完整性：写不了用户目录，只能写自己的数据文件夹；给不需要写文件的 exe 插件） |

`commands[]`：

| 字段 | 说明 |
|---|---|
| `id` | 命令 id，插件内唯一；设置项的键和 AI 工具名用它 |
| `title`、`description`、`hint` | 显示名、一句话、关键字模式下输入框的占位文字（都是文字） |
| `icon` | 见"图标" |
| `keyword` | 字符串或数组。输入**关键字 + 空格**进入关键字模式；单独输入关键字时列表第一行是这条命令的提示行（Enter 或 Tab 进入，↓ 到名字结果）；输入两个字以上、是关键字开头的（`uu` 对 `uuid`），也在应用之后、文件之前多一行（光标不动，按 Tab 就补全成 `uuid `；最多两行，候选太多就不出）；提示行只在“全部”范围出，“文件”“文件夹”“内容”“应用”里只打关键字仍按名字搜；在这些范围里打**关键字 + 空格**，搜索框临时转到“全部”执行，删掉关键字回到原来的范围；用户可以在设置里改，还可以在卡片上给命令设一个自己的快捷键（0.49.0 起）：在任何程序里按下，搜索框打开并填好这条命令的第一个关键字，插件不用做任何事。整个输入正好是命令的 `title`（或插件的 `name`，指向第一个命令）时也会出它的提示行，用户不用知道关键字，所以 `title` 起成人会打的叫法；自己用 `triggers.regex` 匹配了这个词的命令不再出这一行 |
| `triggers` | 关键字以外的触发方式：`{"regex": "…", "minLength": 1, "maxLength": 64}`（整个输入匹配时，结果推进"全部"；`match` 是捕获组）、`{"push": {"minLength": 2, "maxItems": 3}}`（每键都发，常驻 + eager 才合适）、`{"files": {"kind": "any", "max": 1000, "extensions": ["jpg"], "title": {"zh": "用局域网发送…", "en": "Send over LAN…"}}}`（文件、文件夹结果的右键菜单里多一项 `title`，多选时对整个选择；`kind` 是 `file` / `folder` / `any`，`max` 默认 20、最多 1000，`extensions` 只管文件；还可以有 `"if"`：一个 `bool` 设置项的 key，设置开着这项才出现在菜单里，见"设置项"。选了它：一次 `action`，`trigger` 是 `files`、`action` 是 `files`、`files` 是这些完整路径，没有 item） |
| `suggest` | 按输入内容推荐命令入口（数组，须搭配 `keyword`）：每项 `{"regex": "…", "minLength": 1, "maxLength": 4096, "whenEmpty": true, "title": …, "subtitle": …}`。由 Win顺 直接按正则匹配，**不启动插件进程、不发请求**，在“全部”列表里放一条建议行（默认 `whenEmpty: true`，只在本地没有直接命中的文件或应用时出现，不打扰日常搜文件；设 `false` 则始终按普通建议分值排在应用之后、文件之前）；用户按 Enter（或 Tab）才把 `<关键字> <原文>` 填入搜索框并执行。适合翻译、词典、Base64、两步验证码链接等按输入特征直达的功能；更早的 Win顺 忽略这个字段 |
| `mode` | `list`（默认）或 `instant`：单独输入关键字、不用加空格，就向插件发 `query`，它返回的结果排在列表最前面，后面照常是按这个词找到的文件和程序（关键字后面加了空格，列表才只剩这个命令的结果；GitHub #242）。打开窗口、改东西这类动作仍然放在 `action` 里（用户按 Enter 时）：`query` 在用户打字时就会来，他可能只是想找名字里有这几个字母的文件 |
| `contentSearch` | `true`：作为内容检索提供者，必须有 `runtime`；收到 `trigger: "content"`，见下面“内容检索提供者” |
| `history` | `false`：关键字后面输入的字不记入用户的搜索历史，给常有人输入密码、令牌的命令用（官方小工具的 `md5`、`b64` 就是）。不写就记入（0.39.0 起；之前的版本插件命令都不记） |
| `shortcutRuns` | 一个条目的 id：用户在插件卡片上给这个命令录的快捷键，按下去直接执行这一条（等于在它那一行按 Enter），不打开搜索框；需要 `runtime`。适合“按一下就做事”的命令（截图插件写的是 `start`）。只有它、没有 `keyword` 和 `triggers` 的命令不列给 AI。不写时快捷键打开搜索框并填好关键字；旧版 Win顺 不认这个字段，也是如此 |
| `wordLookup` | 布尔，默认 false。为 true 的命令是“查一个词”的命令（翻译插件的 `dict`）：`translate_text` 带 `dictionary: true` 时，翻译成功后用刚翻译的那段文字问它，把词典里有的内容交回给调用的插件。它的答案按词典的样子写：第一行 `presentation` 为 `word`（标题是词和读音），后面 `presentation` 为 `definition` 的行是释义（标题是释义，`partOfSpeech` 是词性）；一个词有几种读音时，`id` 以 `reading` 开头的 `heading` 行把释义分开。第一行不是 `word`（没找到、词库还没下载）就不交回词典。要有插件进程，不能是零代码命令，清单还要声明 `translate`。0.97.0 起，更早的 Win顺 忽略这个字段 |
| `shortcutTakesSelection` | 布尔，默认 false。为 true 时，按这个命令的快捷键打开搜索框，把最前面程序里选中的文字（并成一行，最多 4000 字）填在关键字后面并选中，直接打字就能换掉（翻译插件这样写）。读法和 `selected_text` 一样：读不到时替用户按一次 `Ctrl+C`，读完把剪贴板原样放回。0.96.0 起，更早的 Win顺 忽略这个字段 |
| `actions` | `[{"id": "kill", "title": "结束", "key": "Enter"}, …]`：顺序决定 Enter / Ctrl+Enter / Shift+Enter；右键菜单列全部；不写就只有一个 `default` |
| `run` | 零代码专用：`url`（`%s` 是输入的文字，按网址规则编码；`home` 是单独输入关键字时开的）、`program`（`%VAR%` 会展开；`args` 里 `%s`；`suggest`: `files | folders | paths` 时按输入的词找路径给它选）、`folder`、`search`（`{"query": "ext:pdf %s", "scope": "all | files | folders | content"}`）、`items`（item 数组，`open.path` 里的 `%VAR%` 会展开） |
| `cache` | `{"seconds": 60}`：同一命令同一文字的结果缓存多久 |
| `ai` | `{"description": "…", "parameters": {JSON Schema}}`：作为 AI 工具时的描述和参数；不写就用 `description` 加一个 `query` 字符串参数 |

未知字段忽略。校验错误是一句人话（"commands[0].keyword 含空格"），设置页原样显示。

### 查询、缓存与停止

同一个有进程的插件，每次搜索只接收一个启动器查询：关键字优先，其次是清单顺序中的第一个正则触发，再其次是 push。零代码命令不占进程查询槽。这样重叠触发不会把已进入的关键字列表取消掉。

命令的 `cache.seconds` 和查询结果的 `cache` 都会复用相同查询的完整结果；结果给出的正数优先，最长一天。命令、触发类型、原始输入、筛选条件、捕获组和结果限额分别参与缓存。缓存只在内存中，按序列化数据计全宿主最多 2 MiB，满时淘汰最近最少使用的项；设置、清单、权限、语言变化，以及执行动作或收到刷新通知时清空。带 `rerun` 的动态列表不缓存。

关闭、移除插件或等待新增权限时，会停止排队查询、一次性进程和常驻进程；过期结果不再执行。常驻动作也使用 `timeoutMs`，超时只失败一次、丢弃迟到回答，不再永久占用常驻名额。一次性插件累计 stdout 最多 16 MiB，不能靠很多短行绕过限额；关键词列表的分批结果合计最多 500 项，匿名项的标识跨批连续，相同显式 ID 只保留第一项。

插件 ID 的 `.data` 结尾留给数据文件夹，不用于新插件；更新使用独立临时备份，保留其他插件和已有数据目录。旧版本留下的数据目录若含另一个插件的 `plugin.json`，删除数据会停止并说明冲突。

数据文件夹里的东西不进设置备份，只有直接放在它里面的 `.ini` 文件除外：插件自己存的设置写成 `<id>.data\<名字>.ini`，就会跟着“插件”那一部分备份和恢复（单个文件不超过备份的大小上限）。缓存、索引、标识这台设备的文件放别的文件名或子文件夹。

## 原生插件的共享 Qt 契约（最低 0.22.0）

原生插件可显式复用 Win顺 的 Qt，省去包内重复分发的运行时。缺省行为不变，未声明的插件仍自行部署依赖。

```json
{
  "minWinShun": "0.22.0",
  "runtime": {
    "mode": "resident",
    "program": "my-tool.exe",
    "qt": "host",
    "qtVersion": "6.12.0"
  }
}
```

- 只支持 Windows x64、MSVC、Release 动态链接 Qt；主次版本必须与宿主一致。可只写 `6.12`，写 `6.12.1` 则要求宿主补丁版本至少为 1。同一主次版本的后续补丁可用；宿主升级主次版本后，插件需更新契约并重新验证。
- 保证 Qt Core、Gui、Qml、Quick，以及 QML `QtQuick`、`QtQuick.Controls.Basic`、`QtQuick.Layouts`；其他模块不在此契约内。插件仍独立进程、独立 QML 引擎，主要减少下载和磁盘成本，不承诺同比减少内存。
- runner 在 `CreateProcess` 前为这个子进程配置 `PATH`、Qt 插件路径和 QML 导入路径，提供 `WS_QT_DIR`、`WS_QT_QML_DIR`，默认 Controls 样式为 Basic。普通静态导入 Qt 的 exe 也可直接启动，无需 `/DELAYLOAD`。不会修改系统、用户或 Win顺 主进程的环境变量。
- 不要在包内混入另一版 Qt DLL、平台插件、QML 模块或覆盖共享路径的 `qt.conf`；Windows 优先搜索 exe 自身目录。自有的非 Qt 依赖照常放入插件目录。
- 启动前检查版本及宿主部署是否完整；不兼容时显示具体原因和更新/重装建议，不尝试启动后再等待崩溃。
- 用源码编译的 wsbench 测这类插件时，构建目录里没有部署 Qt，加 `--app-dir <装好的 Win顺 文件夹>` 借用它的 Qt（`--plugin`、`--launcher-sim`、`--mcp-host` 都支持）；不加时用 wsbench 所在文件夹。
- 带 `elevated` 的插件也能用共享 Qt（0.23.0 起，GitHub #255；清单写 `"minWinShun": "0.23.0"`，更早的 Win顺 会拒绝这种清单）。以管理员身份运行时用的也是 Win顺 自己加载 Qt 的那个文件夹。
- 社区 exe/dll 包自动按“未审核的原生插件”收录（插件库的工具认出包里的 exe/dll 就标上，不再拒收）。插件库标明审核状态，安装时需确认一次，之后的更新和别的插件一样；签名或 SHA256 校验只证明分发完整性，不代表代码已审核。

契约参考：[Qt Windows 部署](https://doc.qt.io/qt-6/windows-deployment.html)、[Qt 插件版本检查](https://doc.qt.io/qt-6/deployment-plugins.html)、[Windows DLL 搜索顺序](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order)。

## 协议

### 一次性（once）

每次查询起一个进程，stdin 关着。

进（环境变量）：`WS_QUERY`（关键字之后的文字）、`WS_TEXT`（整个输入）、`WS_COMMAND`、`WS_TRIGGER`（`keyword` / `regex` / `push`）、`WS_KEYWORD`、`WS_MATCH`（正则捕获组，JSON 数组）、`WS_PLUGIN_DIR`、`WS_DATA_DIR`（插件可写的数据文件夹 `<id>.data`）、`WS_SETTINGS`（JSON）、`WS_LOCALE`（`zh` / `zh_TW` / `en` / `ru`）、`WS_THEME`（`light` / `dark`）、`WS_VERSION`。Enter 落到没有声明式 `open` 的行时再起一次进程做动作，另有 `WS_ACTION`（动作 id）和 `WS_ITEM`（那条 item 的 JSON）；从右键菜单选了 `files` 触发时 `WS_TRIGGER` 是 `files`、`WS_ACTION` 是 `files`，`WS_FILES` 是路径的 JSON 数组（整个数组最多约 32000 个字符，再多 Win顺 提示少选一些）。

常驻插件的 `initialize` 与 `appearance` 也使用相同语言代码。繁體中文界面下，清单支持 `zh_TW`（缺省回退 `zh`）；俄语界面下，双语清单的名称等文案优先用英文，没有英文再用中文。

出（stdout，UTF-8）：一个 JSON 对象 `{"items": [...], "rerun": 秒, "cache": 秒}`，或一个数组（就是 items），或**纯文本行**（每行一条，Enter 复制）。`rerun`：列表还在显示时（没有新的按键、窗口没收起）过这么多秒再问一次同样的查询，结果原位换上，键盘停在原来那一行（行的 `id` 要稳定）；常驻 0.5–60 秒，一次性 1–60 秒。适合进度、设备列表这类自己会变的列表（常驻插件还可以发 `winshun/refresh`，让 Win顺 马上再问，见下）。动作时打印 `{"effects": [...]}`，什么都不打印就是收起窗口。stderr 进 `plugins.log`。退出码非 0 = 失败（底栏提示）。

### 常驻（resident）

进程一直开着，stdin / stdout 上跑 JSON-RPC 2.0，一行一条，UTF-8。**stdout 只许写协议消息**，调试信息写 stderr。

Win顺 → 插件：

```
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"1","winshun":"0.7.0","pluginDir":"…","dataDir":"…","locale":"zh","theme":"dark","appearance":{…},"settings":{…}}}
← {"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"1","name":"…"}}
{"jsonrpc":"2.0","id":2,"method":"query","params":{"queryId":17,"command":"kill","trigger":"keyword","keyword":"kill","text":"note","raw":"kill note","limit":200}}
←（可选，任意条）{"jsonrpc":"2.0","method":"query/partial","params":{"queryId":17,"items":[…],"replace":false}}
← {"jsonrpc":"2.0","id":2,"result":{"items":[…],"rerun":0,"cache":0}}
{"jsonrpc":"2.0","method":"cancel","params":{"queryId":17}}         （新的按键来了；可以不理，Win顺 按 queryId 丢）
{"jsonrpc":"2.0","id":3,"method":"action","params":{"command":"kill","action":"kill","item":{…原样…},"text":"note"}}
← {"jsonrpc":"2.0","id":3,"result":{"effects":[{"type":"notify","text":"已结束 notepad"},{"type":"hide"}]}}
{"jsonrpc":"2.0","id":4,"method":"action","params":{"command":"send","action":"files","trigger":"files","files":["C:\\…\\a.jpg","D:\\相册"],"item":{},"text":""}}   （右键菜单的 files 触发）
{"jsonrpc":"2.0","id":6,"method":"details","params":{"item":{…原样…},"text":"invoice"}}   （内容详情、预览要看不是文件的行，见下面“内容详情与预览”）
← {"jsonrpc":"2.0","id":6,"result":{"text":"From: …\nSubject: …\n\n…"}}  或  {"result":{"file":"C:\\…\\<id>.data\\details\\mail.msg"}}
{"jsonrpc":"2.0","method":"settingsChanged","params":{"settings":{…}}}
{"jsonrpc":"2.0","id":5,"method":"shutdown"}  ← {"jsonrpc":"2.0","id":5,"result":{}} 然后退出
```

`query` 的 `params` 里带 `"source": "command"` 时，这次查询不是用户在搜索框里打的，而是 AI 助手或 `ws` 命令行调用的（0.31.0 起）。只该给用户自己看的内容（比如使用记录）不要放进这种回答里。

有 `ui` 权限的常驻插件收到条目 `action` 时，JSON-RPC 的 `params.launcherVisible` 表示宿主发出请求时搜索框是否可见。明确为 `false` 时，截图等操作无需等待搜索框收起。退场动画期间仍为 `true`。旧版宿主可能省略该字段，此时应保留原来的等待。

插件 → Win顺：

```
{"jsonrpc":"2.0","id":"p1","method":"winshun/tool","params":{"name":"search_files","arguments":{"query":"*.pdf","limit":20}}}
{"jsonrpc":"2.0","method":"winshun/log","params":{"level":"info","text":"…"}}        进 plugins.log 和开发者模式的记录
{"jsonrpc":"2.0","method":"winshun/notify","params":{"text":"…"}}                   底栏提示
{"jsonrpc":"2.0","method":"winshun/notify","params":{"toast":true,"title":"…","text":"…","click":[{"type":"setQuery","text":"传 "}]}}   系统通知
{"jsonrpc":"2.0","method":"winshun/progress","params":{"queryId":17,"text":"正在读书签…"}}   "正在等…"那行的文字
{"jsonrpc":"2.0","method":"winshun/refresh","params":{}}   显示着的列表自己变了：马上再问一次
{"jsonrpc":"2.0","method":"winshun/settings/update","params":{"settings":{"speed":3000,"wrap":true}}}   插件自己改了设置（0.30.0 起）
{"jsonrpc":"2.0","method":"winshun/status","params":{"text":"正在建立索引：312 / 926 个文件","progress":0.34,"tone":"busy","actions":[{"id":"pause","title":"暂停"}]}}   卡片上的进度（0.46.0 起）
```

`winshun/status`（0.46.0 起）：插件在后台干一件久的事（建索引、同步）时，用它把进展显示在 **设置 → 插件** 里自己的卡片上，用户不用打关键字也看得到。`text` 是一行话（最多 200 个字，换行会并成空格）；`progress` 是 0～1 的数，写了就在这行下面画进度条，不写不画；`tone` 是这行前面圆点的颜色：`busy`（正在做，圆点会闪）、`ok`（做完了）、`idle`（停着）、`warn`、`error`，不写时有进度条算 `busy`、没有算 `ok`；`actions` 是最多两个按钮 `{"id", "title"}`（`title` 最多 16 个字），用户点了，插件收到一次 `action`：`params.action` 是按钮的 `id`，`params.trigger` 是 `"status"`，`command` 是空的、`item` 是 `{}`；回的 effects 里 `notify` 显示在底栏；0.54.0 起，`open` 一个 http/https 网址会在浏览器打开（比如“获取密钥”按钮把用户带到服务的密钥页），`setQuery` 会打开搜索框并填上那段文字（比如云备份的“查看备份”填 `cloud `，列出云端的备份）；`initialize` 的 `capabilities.statusLinks` 为 true 时才这样，旧版 Win顺 不做，插件可以按它决定给不给这个按钮。0.57.0 起，`open` 网址 `winshun:settings/plugin/<别的插件 id>` 会在设置里打开那个插件的卡片（比如翻译的“打开本地模型”，`capabilities.statusCards`；指向自己的不做），`copy` 把那段文字放进剪贴板（比如本地模型的“复制接口地址”，`capabilities.statusCopy`）。别的不起作用。只能点当前显示着的按钮。状态变了再发，干活途中最多一秒一条；`text` 给空字符串就把这行拿掉，进程退出时 Win顺 也会自己拿掉。点开的卡片上整段显示（按钮在右边，话超过两行时排到下面），磁贴上最多两行，只带进度条、不带按钮。更早的 Win顺 不认识这条通知，不碍事。C++ SDK 是 `status(text, progress, tone, actions)`，Python 是 `plugin.status(text, progress=None, tone=None, actions=None)`。

`winshun/status` 可附带整数 `badge`（0–99，默认 0），用于报告待处理数量。剪贴板历史的同步按钮会显示剪贴板同步插件报告的待收批数，0 时隐藏。旧版宿主忽略该字段。

`capabilities.statusChoiceAction` 为 true 时，`winshun/status` 还可以带一个 `choiceAction`，例如 `{"key":"model","value":"qwen3.5-2b","id":"chat:qwen3.5-2b","title":"开始对话"}`。按钮显示在对应的 `choice` 选择框旁，独立于状态行的两个按钮。只有设置项可见且仍选中这个值时才能触发。`id` 最长 32 个字符，须与状态行按钮不同，`title` 最长 40 个字符。点击同样收到 `trigger: "status"` 的 `action`。旧版宿主忽略该字段。

`winshun/refresh`：显示着的列表自己变了（比如来了一个请求、一次传输结束了），不必等 `rerun` 的秒数，Win顺 马上再问一次同样的查询；两次查询之间至少隔 0.1 秒，连着发几条只多问一次（正在回答时来的，答完再问）。只在上一次回答要了 `rerun`、列表还开着时起作用，别的时候什么都不做；旧版 Win顺 不认识它，也不碍事。先写好下一次查询要读的状态，再发它。C++ SDK 是 `refresh()`，Python 是 `plugin.refresh()`。

`winshun/settings/update`（0.30.0 起）：插件让用户在搜索框里改了自己的设置时，用它告诉 Win顺，设置页的卡片和设置文件跟着变，两边显示同一个值。C++ SDK 用 `Plugin::updateSettings(Json values)` 发送这条通知。只能改自己清单里声明的设置，类型只限 `text`、`number`、`bool`、`choice`，值的 JSON 类型要对得上（`number` 给数字、`bool` 给布尔值、`choice` 给它的某个选项）；`password`、`folder`、`file`、`hotkey` 不能这样改，对不上的项会被忽略。有范围的 `number`（见“设置项”，0.33.0 起）先拉回范围、取到最近的一步再保存。值确实变了，插件会照常收到 `settingsChanged`；发来的值和原来一样时什么也不会发生。更早的 Win顺 不认识这条通知，会忽略它，所以插件仍要自己记住这个值。

系统通知（`toast`）要 `notifications` 权限，没有就当底栏提示。每个插件最多每 2 秒一条，等着的只留最新的；正文截到 200 个字。`silent`（0.96.0 起）为 true 时不响 Windows 的通知声，给自己已经出过声的插件用。标题前面 Win顺 总会加上插件的名字，插件去不掉，免得被当成 Win顺 自己的通知：随 Win顺 装的插件是「局域网传输：…」，自己装的插件不管叫什么都套上「插件「名字」：…」；名字看不出字来（只有空格、填充符这类）时改用 id。名字最多 24 个字，连名字一共 63 个字；没有正文就拿标题当正文。看不见的字符（控制字符、改文字方向的字符、零宽字符、填充符）会被去掉。`click` 是点通知时做的 effects，只认三种、每种一个，别的（网址、`notify`、`hide`、`keep`、`replace`）都丢掉，日志里记一笔：`setQuery` 只能填这个插件自己的关键词（会先打开搜索框）；`open` 只能打开盘符开头的文件或文件夹（`C:\…`，不带参数和工作目录；网址、`\\服务器\共享` 这类路径不行，映射成盘符的网络盘照样能开），照样受 processes 权限约束；`reveal {path}`（同样只认盘符开头的路径）在文件管理器里打开它所在的文件夹并选中它，只是选中、不启动程序，不要 processes 权限，文件已经不在了就打开它所在的文件夹。`open` 和 `reveal` 合起来只做排在前面的那一个：想兼容不认识 `reveal` 的旧版 Win顺，就写 `[{"type":"reveal","path":文件}, {"type":"open","path":文件夹}]`，旧版会丢掉 `reveal`、照旧打开文件夹；`copy` 要 `clipboard:write` 权限。Win顺 自己的通知还在时，插件的通知先等它过去（一般 6 秒，最多 8 秒；等了 60 秒还没轮到就不发）；点哪条通知只做那条自己的事，刚被别的插件的通知顶掉时点的，什么都不做。通知会留在操作中心：**别把文件名、聊天内容这类私人的字写进去**。

C++ SDK 的 `initialized()` 在回答完 `initialize` 后调一次：`eager` 插件在这里开始干活（监听、扫描），不必等第一次查询。`shuttingDown()` 在回答 `shutdown` 之前调：Win顺 一收到回答就结束进程，所以没写完的文件要在这里删掉、对方要在这里告诉；动作要快（Win顺 最多等 2 秒左右）。

`winshun/tool` 和 Win顺 给 AI 的 MCP 工具同名同参数：`search_files`、`search_content`、`recent_files`、`list_folder`、`get_file_info`、`open_item`、`show_in_folder`、`clipboard_history`、`clipboard_get`、`read_file_text`、`index_status`，另有只给插件的 `list_documents`（内容索引里有文字的文件，分页，带一个文件变了就变的 `stamp`）和 `list_files`（0.47.0 起：名称索引里某几种扩展名的全部文件，`{"extensions": ["zip", "7z"], "folders": […], "include_system": false, "cursor": 0, "limit": 1000}`，每项是 `path` 和索引里记着的 `size`、`modified`（1970 年起的秒数），没列完时带 `next_cursor`，下一页把它当 `cursor` 传回来；只列本机磁盘上的，系统和程序文件夹默认不列；`search_files` 按名字找、最多 200 条，要“全部列出来自己建索引”时用它）；按 manifest 的权限放行（`winshun:search`、`winshun:open`、`clipboard:read`；`list_files` 要 `winshun:search`，`read_file_text` 和 `list_documents` 要 `winshun:content`；`index_status` 总可以）。结果和 MCP 的 `structuredContent` 一样。

超时：每次查询一个计时器（`timeoutMs`），到点这次的结果作废；常驻插件连续 3 次超时当挂死，结束后退避重启（1 → 5 → 30 秒）；5 分钟内崩 3 次就停用，卡片上红字说明。空闲 `idleExitSec` 后收到 `shutdown`（有窗口开着时不发）。每条响应最多 200 条结果，一行最多 16 MB。

### 使用主程序原生界面（零 UI SDK，`hostUi`）

需要独立设置窗、工具窗或双栏浏览器的常驻插件，**不必再自带 Qt / Electron / Tkinter / WinUI 等任何界面 SDK**。只要清单声明 `ui` 权限，并在 `initialize.capabilities.hostUi == true` 时通过 `winshun/tool` 调用 `ui_open` / `ui_update` / `ui_close`，Win顺 主程序就会用自身原生 QML 控件直接渲染窗口：自动跟随全部 4 套视觉风格（`fluent` / `brand` / `tactile` / `liquid`）、浅/深色、圆角/直角、界面缩放、Mica/Acrylic 窗口框架、阿里巴巴普惠体与 Phosphor 图标，而插件代码继续以独立进程运行，支持 Python / PowerShell / Node / C++ / Go / Rust 等任意语言，安装包体积仅几 KB。

在 **设置 → 插件 → 开发者 → 新建插件…** 中选择 **Python 界面** 模板即可生成带完整交互窗口的可运行示例。

**最小示例（Python）：**

```python
import winshun

def open_tool(plugin, initial=""):
    if not plugin.capabilities.get("hostUi"):
        plugin.notify_user("当前 Win顺 版本不支持主程序渲染插件界面")
        return
    plugin.open_ui(
        "文本转换器",
        [
            {"type": "input", "id": "src", "label": "原文", "value": initial, "live": True, "clearable": True},
            {"type": "code", "id": "out", "language": "TEXT", "text": initial.upper()},
        ],
        width=620,
        height=440,
        footer={"actions": [
            {"type": "button", "text": "复制结果", "icon": "ph:copy", "copyFrom": "out", "variant": "primary"},
            {"type": "button", "text": "关闭", "close": True},
        ]},
    )

def on_ui_event(ev, plugin):
    if ev.get("type") == "change" and ev.get("id") == "src":
        plugin.ui_patch({"out": {"text": str(ev.get("value", "")).upper()}})
```

**声明式组件（27 种白名单控件）：**

| 类别 | 组件 `type` | 常用属性 |
|---|---|---|
| 布局 | `column`、`row`、`card`、`section`、`split`、`tabs`、`spacer`、`divider` | `children`、`spacing`、`padding`、`align`、`wrap`、`fill`、`title`、`subtitle`/`note`、`inset`、`orientation`、`ratio`、`first`/`second`、`tabs`（`[{id, title, body}]`）、`current` |
| 展示 | `text`、`code`、`badge`、`banner`、`progress`、`kv`、`image`、`empty` | `text`、`variant`（`display`/`title`/`body`/`caption`/`mono`）、`tone`（`default`/`muted`/`faint`/`accent`/`ok`/`warn`/`error`）、`selectable`、`language`、`copyable`、`value`（0–1）、`items`（`[{label, value, mono, tone, copyable}]`）、`source`、`fit`、`icon`、`action` |
| 交互 | `button`、`input`、`textarea`、`toggle`、`checkbox`、`choice`、`slider`、`file`、`folder`、`settingRow`、`list` | `id`、`label`/`title`/`description`、`value`、`placeholder`、`disabled`、`visible`、`live`、`variant`（`default`/`primary`/`danger`/`subtle`）、`options`、`min`/`max`/`step`/`decimals`/`unit`、`extensions`、`control`（`settingRow` 右侧控件）、`items`/`searchable`/`selected`（虚拟化列表，支持行 `badge` 与行内 `actions`） |

- **缩放填充（`fill`）**：在 `row` 中设为 `fill: true` 表示平分或占满剩余宽度；在纵向容器（`body`、`column`、`tabs`）中，仅 `list`、`textarea`、`code`、`split`、`tabs`、`column`、`image` 与 `spacer` 会按 `fill: true` 纵向拉伸，单行或固定高度控件（`input`、`choice`、`text`、`button` 等）只横向铺满、不会被拉高撕开；没有可见的纵向拉伸项时，内容始终紧凑靠顶排列。
- **键盘**（0.84.0 起，#640）：`Tab` / `Shift+Tab` 按节点书写顺序在控件间移动，要去的控件不在可见范围时自动滚过去。`textarea` 里按 `Tab` 同样跳到下一个控件；`mono: true`（用来写代码）时 `Tab` 输入制表符，`Ctrl+Tab` 跳走。
- **在光标处插入文字**。给 `button` 写 `"insertInto": "format", "insertText": "{日期}"`，点击后把文字插进同一窗口中 id 为 `format` 的可编辑单行 `input`，有选区就替换，并发送 `change`。不会修改密码、只读、隐藏或停用的输入框。
- **零往返本地按钮动作**：`button` 支持 `copy`（复制固定文本）、`copyFrom`（复制窗口内指定 `id` 控件的当前值或 `code`/`text` 内容）、`openUrl`（打开 `http`/`https`/`mailto` 链接）和 `close: true`（关闭当前窗口），点击由主程序立即执行；若同时给了 `id`，仍会照常通知插件。
- **原位更新（不丢滚动与焦点）**：推荐用 `ui_update` 的 `patch`（`{"节点id": {"text": …, "disabled": …, "items": …, "visible": …}}`）和 `values`（`{"控件id": 新值}`）更新界面，只在界面结构变化时传 `body` / `toolbar`。`notice` 可在底栏短暂显示 `{"text", "tone", "durationMs"}` 提示。
- **键盘导航**：按钮、单行输入、多行输入和复选框可用 `tabFocus: false` 跳过 Tab 导航。多行输入设为 `tabMovesFocus: true` 时，Tab 和 Shift+Tab 分别移向下一个和上一个控件，不插入制表符。
- **标题栏手势**：在 `ui_open` 中，`titleBarDoubleClickAction` 可引用一个已声明的 `titleBarActions` 动作 ID。双击标题栏拖动区会发出同一个 `chromeAction` 事件，取代系统最大化手势。`closeOnTitleBarMiddleClick: true` 允许中键点击拖动区关闭窗口。标题栏按钮不受这两个手势影响。
- 设置 `collapsible: true` 后，打开或更新窗口时用 `collapsed` 切换折叠。折叠后只留标题栏（`collapsedHeight` 为 48–96 逻辑像素），展开恢复原尺寸和编辑内容。请在标题栏提供展开操作。
- `titleBarActions` 最多 4 项，每项给唯一的 `id`、`icon`（PH 图标）或 `text`，可选 `tooltip`。有图标时优先显示图标。为给来源和系统按钮留出空间，宿主可能增大窗口最小宽度。
- `alwaysOnTop` 请求置顶，仅在用户近期操作过插件时允许置顶或激活。点图钉可取消置顶。`toggleTopmostOnCtrlT` 允许 Ctrl+T 切换置顶，`closeOnCtrlD` 允许 Ctrl+D 关闭，默认都关闭。
- `shortcuts` 最多 12 项，只在当前窗口生效，如 `[{"id":"save","sequence":"Ctrl+S"}]`。使用单个 Ctrl 或 Alt 组合键，或 F1–F12。ID 和规范化后的按键都不能重复。保留 Tab、Esc、Alt+F4 和已启用的宿主快捷键。
- **事件通知（`ui/event`）**：用户交互经单向通知 `ui/event` 发给插件，格式为 `{"windowId", "type", "id", "value", "values", ...}`，其中 `values` 是当前窗口全部具名控件的实时值快照。`type` 包括：`click`（按钮）、`change`（控件值变化）、`submit`（输入框回车）、`select` / `activate` / `itemAction`（列表单击、双击/回车、行内按钮，附 `item` 与 `action`）、`tab`（切换页签）、`chromeAction`（标题栏动作）、`shortcut`（窗口快捷键）、`close`（用户关闭窗口）。
- **安全边界与生命周期**：
  - 窗口标题栏固定带有不可隐藏的插件来源徽章（第三方插件标为「插件 · 名称」，悬停显示插件 ID），防止冒充主程序对话框。
  - 每个插件最多同时打开 4 个窗口、全宿主最多 16 个；组件树深度 ≤ 12、节点总数 ≤ 500、列表项 ≤ 2000、KV ≤ 100、下拉选项 ≤ 200、页签 ≤ 12。
  - `image` 只允许插件目录或 `<id>.data` 内的常规无链接栅格图片（≤ 8 MiB）或经校验的 `data:image/(png|jpeg|webp|gif);base64,…`（≤ 512 KiB），拒绝 SVG、UNC 与外链；`openUrl` 仅允许 `http` / `https` / `mailto`；文字统一按纯文本渲染并清理控制/双向字符。
  - 仅在用户近期刚触发该插件（`action`、`showSettings`、`menu`、`picture`、`hotkey` 或窗口交互）时允许激活到前台；有宿主窗口打开期间插件不会因空闲退出、常驻淘汰或后台静默更新被中断；插件停用、退出或崩溃时宿主自动关闭其全部窗口。

### 有自己窗口的常驻插件（#138）

截图插件 `winshun.capture` 就是这样一个插件：它自己开窗口、自己注册快捷键，Win顺 只在几个地方把事情交给它。下面这些都要常驻（`runtime.mode` 是 `resident`）并要 `ui` 权限，否则 manifest 校验不过。

```
{"jsonrpc":"2.0","method":"appearance","params":{"locale":"zh","theme":"dark","themeSetting":"system","corners":"round","uiStyle":"brand","uiSize":"standard","transparency":"on","renderer":"d3d11","nativeLook":{"style":"brand","dark":true,"rounded":true,"menuRadius":10,"background":"#ff1d1d20","text":"#fff2f2f5","accentFill":"#ffa8402c","…":"…"}}}
{"jsonrpc":"2.0","id":6,"method":"trayMenu","params":{}}
← {"jsonrpc":"2.0","id":6,"result":{"items":[{"id":"capture","title":"开始截图\tCtrl+Alt+A"},{"title":"延时截图","children":[{"id":"delay3","title":"3 秒","checked":true}]},{},{"id":"closePins","title":"关闭全部贴图","enabled":false}]}}
{"jsonrpc":"2.0","method":"menu","params":{"id":"capture"}}
{"jsonrpc":"2.0","id":7,"method":"picture","params":{"action":"pin","file":"C:\\…\\123.png","clipId":123,"project":"C:\\…\\123.wsedit","screenshot":true}}
{"jsonrpc":"2.0","id":8,"method":"showSettings","params":{}}
插件 → {"jsonrpc":"2.0","method":"winshun/hotkeys","params":{"keys":["Win+Shift+S","Ctrl+Alt+A"]}}
```

插件库列表、插件包及旧插件自动恢复的公开 GitHub 下载统一先尝试两个加速镜像，再回退原站；HTTP 成功但列表无效、包大小或 SHA256 不符也会换源。取消会停止后续来源。列表格式和权限确认流程不变，本地包、自定义服务及带凭据的链接不会被自动转发到这些镜像。0.77.0 起插件包在国内的 CNB 上另有一份副本：Windows 区域是中国大陆时最先试，别处排最后；列表和签名的副本总排在最后。

增强 OCR 由主程序按需安装，剪贴板与截图插件共用。宿主提供 `WS_COMPONENTS_DIR`，指向当前用户或便携配置的 `components`；不要往该目录写插件私有数据。`show_ocr_setup` 应用工具需要已有的 `ui` 权限，只打开设置中的安装入口，不替插件联网或自动下载。截图仍兼容程序旁边的旧版 / 离线版识别文件。`show_ocr_setup` 带参数 `{"row": "language"}` 时打开“识别其他语言”那一行（更早的 Win顺 忽略参数，打开“增强文字识别”）。

公式识别的模型（Pix2Text MFR 1.5，约 115 MB）同样由主程序下载到 `WS_COMPONENTS_DIR` 的 `formula-mfr-1.5`，装好才有 `.ready`。`formula_model` 应用工具只给截图插件（`winshun.capture`，`ui` 权限）：参数 `action` 为 `status`（默认）、`install`（先装增强 OCR 再下载模型）或 `cancel`，回答模型此刻的状态 `{installed, busy, progress, status, size}`（`status` 是给用户看的失败或进度说明，`size` 是下载大小的文字）；下载进行中插件自己隔一会儿再问。插件依旧不联网。

`win_shift_s` 应用工具（0.99.18 起）只给截图插件（`winshun.capture`，`ui` 权限），把 `Win+Shift+S` 从 Windows 那里接管过来：参数 `action` 为 `status`（默认）、`take` 或 `give_back`，回答 `{state}`：`windows`（归 Windows）、`busy`（资源管理器正在重启，隔一会儿再问）、`waiting`（要等资源管理器重启或重新登录）、`taken`（跟着“用 Win+S 打开 Win顺”一起让出来了）、`lent`（专门为截图接管的，`Win+S` 由 Win顺 转给 Windows 搜索）、`failed`（注册表写不进去）。`take` 和 `give_back` 会重启资源管理器，只在用户点了按钮时调；`give_back` 之前插件要先放开这个键。

- **外观**：`initialize` 的 `appearance` 和之后的 `appearance` 通知，是 Win顺 的界面语言和"外观"设置（主题设置、圆角、界面大小、透明效果、渲染方式）。插件的窗口照着画，就和 Win顺 一个样子；变了才发，只发给有 `ui` 权限的插件。通知里还有 `theme`，是正在用的主题（`light` / `dark`）：主题设成“跟随系统”时，Windows 换了深浅色设置没变，也会发。`winshun.h` 收到后 `locale()`、`theme()`、`appearance()` 就是新的，再调 `appearanceChanged()`；`winshun.py` 是 `plugin.appearance`、`plugin.theme`、`plugin.locale`，再调 `on_appearance(appearance, plugin)`。
  - `uiStyle` 是界面风格（`fluent` / `brand` / `tactile` / `liquid`）。另有 `uiFont`（用户选的界面字体，空为自带字体）、`resolvedUiFont`（实际在用的字体族名）、`glassTransparency` 和 `glassClarity`（0–100，默认 50，`liquid` 风格的背景透明度和阅读面不透明度）。`nativeLook` 是这个风格算好的颜色和圆角，给不用 Win顺 QML 自己画界面的插件照着画（休息提醒就是这样）；旧版 Win顺 没有这一项，Win顺 刚启动、界面还没建好的那一下也可能没有，没有就按自己原来的样子画。颜色是 `#AARRGGBB` 字符串；圆角是逻辑像素，已经按"圆角/直角"设置算过（直角时都是 0）；`rounded` 是圆角设置本身，插件自己算的胶囊形（高度的一半）直角时也要变成 0；`dark` 是这套颜色对应的深浅色。字段：`style` `dark` `rounded`；圆角 `cardRadius` `controlRadius` `largeControlRadius` `smallControlRadius` `menuRadius` `menuItemRadius` `menuPadding`；颜色 `background` `layer` `page` `windowEdge` `divider` `text` `subtext` `faint` `hover` `pressed` `tagFill` `control` `controlHover` `controlBorder` `inputFocused` `menuBackground` `menuHover` `menuEdge` `accent`（字、图标、线）`accentFill`（白字底）`accentLine` `accentText`（彩色底上的字）`textSelection` `caret`（风格自己的光标色，没有时透明）`danger` `dangerFill`。开着透明效果时 `layer`、`hover` 等可能是半透明的，画在不透明的底上要先叠到 `background` 上。以后可能加字段，不认识的忽略。
  - `hoverTips`（外观 › 悬停提示）和 `rememberWindowSize`（外观 › 记住窗口大小）是布尔值，旧版 Win顺 没有就当 `true`。`rememberWindowSize` 是 `false` 时，插件自己的窗口每次启动都用默认大小：不保存用户拖出的大小，已经保存的也删掉。
- **托盘子菜单**（`trayMenu`）：右键按下托盘图标时，Win顺 发 `trayMenu`，松开时菜单弹出，所以要马上回答（几毫秒）；赶不上的，下次弹菜单时用。子菜单在剪贴板那几项下面，标题是 manifest 的 `trayMenu`。`items` 每项 `{id, title, checked, enabled, children}`，`{}` 是分隔线，最多两层；`title` 里 `\t` 后面的字靠右显示（快捷键）；没有项就不出这个子菜单。用户选了一项，Win顺 发 `menu` 通知，`id` 是那一项的。`winshun.py` 里是 `on_tray_menu(plugin)`（返回 items，只读内存里的状态）和 `on_menu(id, plugin)`。C++ SDK 在 `winshun.h` 里提供 `trayMenu()` 和 `menu(const std::string& id)`，可参考[桌面盒子](../src/deskbox-plugin/main.cpp)。
- **图片**（`pictures`）：用户在剪贴板历史的图片上（历史自己存的图片，或复制成文件的图片，比如微信、QQ、资源管理器里复制的）、结果里的图片文件上选"贴到屏幕"（`pin`）或"编辑"（`edit`），Win顺 发 `picture`。`file` 是图片文件；是历史自己存的图片时还有 `clipId`，有标注工程时有 `project`，`screenshot` 表示它是截的图。没有 `clipId` 的 `edit` 是一个图片文件：当作新图片打开，不改原文件。一次贴好几张（一起复制的几个图片文件、多选的几条）时，每张一个 `pin`，按顺序发，从第二张起带 `slot`（1、2…），插件把每张比前一张错开一点摆。这些文件只读：不要改、不要删。几个插件都声明同一项时，交给第一个开着的。声明了 `pin` 的插件还会收到 `action` 为 `hang` 的 `picture`（0.75.0，资源管理器里图片的“挂到晾衣绳（Win顺）”，只有 `file`）：把图挂到自己的晾衣绳上，并在回答里带 `"hung": true`；不带的话 Win顺 提示用户更新插件。`pictures` 里不用也不能写 `hang`。声明了 `edit` 的插件还会收到 `action` 为 `editFor` 的 `picture`（0.76.0，别的插件调了 `picture_edit`）：`file` 和可选的 `project` 是那个插件的文件（只读），`session` 是这次编辑的编号；回答里带 `"editing": true`（不带的话 Win顺 告诉对方截图插件要更新），编辑完用工具 `picture_edit_done` 交回：`{session, file, project}`（`file` 是 `clipboard_add_image` 那种裸像素文件，和 `project` 都放在自己的数据文件夹里，Win顺 读完删掉）；没编辑成或用户直接关了就只带 `session`。声明了 `pin` 的插件还会收到 `action` 为 `pinText` 的 `picture`（0.38.0，把复制的文字贴到屏幕，只有 `text`）：回答里带 `"pinned": true`，否则 Win顺 提示用户更新插件。
- **设置窗口**（`settingsWindow`）：卡片上的“设置”按钮发 `showSettings`；插件没在运行时，Win顺 会启动它并在初始化完成后发送请求；已退出的插件也会重新启动。C++ SDK 插件覆写 protected 的 `showSettings()`，在其中打开自己的窗口；Python SDK 插件给 `serve()` 传 `on_show_settings(plugin)`，在它自己起的线程里开窗口。SDK 会立即回答空结果，不等待窗口创建。
- **前台**：`action`（用户在结果上按了 Enter 或点了动作，一次性插件为此起的进程也算）、`menu`、`picture`、`showSettings` 是用户刚点的，Win顺 发之前允许插件把自己的窗口放到前台（`AllowSetForegroundWindow`）；AI 和命令行发来的 `_run` 不算，插件别为它们抢前台。常驻插件的进程是在用户第一次打出关键字时起的，那时搜索框在前台：**起进程时别让任何窗口拿到前台，隐藏的也不行**，否则搜索框会当成用户点了别处而收起。Tk 会激活它建的第一个窗口（`withdraw()` 过的也一样），Python + Tk 的插件要把建窗口那段包在 `LockSetForegroundWindow(1)` … `LockSetForegroundWindow(2)` 里（`try/finally`），等 `action` 来了再显示。Win顺 发出的请求按插件的 `timeoutMs` 等回答，等不到就当失败。
- **快捷键**（`winshun/hotkeys`）：插件自己用 `RegisterHotKey` 注册的快捷键，变了就发一次全部（`[]` 是都放了）。Win顺 就把它们让出来：接管 Win+S 时的 Win+Shift+S、剪贴板的 Ctrl/Alt+数字。进程结束等于发了 `[]`。插件启动时 Win顺 可能还占着其中一个，所以注册失败也照样报上，过一会儿（300 毫秒）再注册一次。
  - 某个命令的快捷键由插件在自己的设置里保管时（截图插件的“开始截图”），同时带上 `commands`：`{"命令 id": "现在的快捷键"}`，没设是空字符串。插件卡片就显示这一个，点它打开插件的设置窗口（`showSettings`），不再另录一份；卡片上以前录过的同一组键会删掉，不同的键照旧生效。改了就再发一次。旧版 Win顺 忽略 `commands`。

另有只给插件、不给 AI 的工具（照样用 `winshun/tool` 调，按权限放行）：

支持宿主代注册热键时，`initialize.capabilities.hostHotkeys` 为 true。有 `ui` 权限的常驻插件可先用 `winshun/hotkeys` 报告希望保留的键，再调用 `register_hotkeys`，以全部 `keys` 替换本插件的注册（最多 32 项，`[]` 释放）。返回 `{errors: {快捷键: Windows错误码}}`；成功项不在 errors 中，不支持的键记为 87（`ERROR_INVALID_PARAMETER`），不影响其余键注册。占着某个键的是 Win顺 自己时，返回里另有 `reasons: {快捷键: 一句说明}`（写明被哪一项占着，Win顺 的界面语言），插件自己显示错误时可直接用；旧版 Win顺 没有这一项。按下后收到 `hotkey` 通知，宿主同时允许插件激活自己的窗口。除 `key` 外，通知可带 `pressedAtMs`（触发消息时间，双击用第二次松键）和 `sentAtMs`（宿主开始转发），均按 Windows `GetTickCount64()` 计毫秒。只用于诊断耗时，缺省时照常处理，不把缺失时间当成零。没注册上的键，宿主把原因（被占用或无法识别）用红字写在插件设置页里值为该键的 `hotkey` 类设置下面，插件不必自己再提示一遍。录制快捷键期间释放，结束后重新注册；停用、退出和崩溃由宿主清理。未声明该能力的旧宿主继续走插件自行注册的路径。这样截图插件保持普通权限，F1 等单键的注册可沿用主程序已有的权限级别；不会把插件提权，也不能让普通权限宿主越过更高权限的前台窗口。 C++ SDK 用 `Plugin::registerHotkeys(keys)` 做这两步（先报告、再注册，返回没注册上的键和错误码），按下时调 `hotkey(key)`；`capabilities()` 是 `initialize` 给的能力表。Python SDK 是 `plugin.register_hotkeys(keys)`（同样两步、同样的返回，哪个线程都能调）、`on_hotkey(key, plugin)` 和 `plugin.capabilities`。

| 工具 | 权限 | 参数 | 做什么 |
|---|---|---|---|
| `ui_open` | `ui` | `id`（默认 `"main"`）、`title`、`body`，可选 `subtitle`、`icon`、`width`、`height`、`minWidth`、`minHeight`、`resizable`、`scrollable`、`padding`、`closeOnEscape`、`closeOnCtrlD`、`collapsible`、`collapsed`、`collapsedHeight`、`alwaysOnTop`、`toggleTopmostOnCtrlT`、`titleBarActions`、`titleBarDoubleClickAction`、`closeOnTitleBarMiddleClick`、`shortcuts`、`toolbar`、`footer`、`focus` | 打开或替换由 Win顺 主程序直接渲染的原生窗口（见下面“使用主程序原生界面”），返回 `{windowId, open}`。可折叠窗口用 `ui_update` 的 `collapsed` 切换状态；标题栏动作通过 `ui/event` 发送 `chromeAction` 事件。`shortcuts` 是 `{id, sequence}` 数组，按下后发送 `shortcut` 事件。 |
| `ui_update` | `ui` | `id`（默认 `"main"`），可选 `patch`、`values`、`title`、`subtitle`、`icon`、`collapsed`、`alwaysOnTop`、`scrollable`、`toolbar`、`body`、`footer`、`notice`、`focus`、`activate` | 原位更新已打开的宿主界面窗口：`patch`（按节点 `id` 局部更新属性）与 `values` 不重建界面树、不打断滚动和焦点；常规内容更新保留窗口尺寸；折叠/展开切换时恢复展开尺寸；`notice` 在底栏短暂提示 |
| `ui_close` | `ui` | `id`（默认 `"main"`）或 `all: true` | 关闭指定或全部本插件的宿主界面窗口，返回 `{closed}` |
| `register_hotkeys` | `ui` | `keys` | 代注册本插件的全局快捷键；支持录制器接受的组合及 PrintScreen，返回逐键的注册错误 |
| `picture_edit` | `ui` | `file`、`project`（可选）、`result`（可选）、`resultProject`（可选） | 0.76.0 起（`capabilities.pictureEdit`）。把插件数据文件夹里的一张图交给 Win顺 的标注编辑器（要截图插件 1.1.66 以上并开着）：`file` 是现在的图，`project` 是它的标注工程（`.wsedit`，有就接着改）。这两个文件只读、不删。马上回 `{session}`。用户点“完成”（或 `Enter`、`Ctrl+S`）后，Win顺 把成品图写到 `result`（`.png` / `.jpg` / `.jpeg` / `.bmp`；不写就是 `file` 本身，`file` 是别的格式时必须写）、把标注工程写到 `resultProject`（不写就是 `project`；两个都没有就不写工程），然后发 `pictureEdited` 通知：`{session, saved: true, file, project, width, height}`；没点完成就关了（`Esc`、关窗口、又打开了别的图、截图插件退出）是 `{session, saved: false}`。不管图改没改，“完成”都会交回，工程也总是完整的一份（底图 + 标注，没画东西时标注为空）。四个路径都必须在插件自己的数据文件夹里；全程不经过剪贴板，也不进剪贴板历史。同一时间编辑器只开一张图，再调一次会顶掉上一张（上一张收到 `saved: false`）。`winshun.py` 里是 `plugin.edit_picture(file, project=None, result=None, result_project=None)` 和 `serve(..., on_picture_edited=...)`；`winshun.h` 是 `editPicture(spec)` 和虚函数 `pictureEdited(result)`；`WinShun.psm1` 是 `-OnPictureEdited`写不出结果时通知是 `{session, saved: false, error}`；工程没写出时通知里没有 `project`。 |
| `clipboard_add_image` | `clipboard:write` | `file`、`project`（可选）、`copy`（默认 true）、`screenshot`、`origin`（可选）、`words`（可选）、`quiet`（可选，0.96.0 起：插件已经为这次复制出过声，不再响复制提示音） | 把插件数据文件夹里的一张图（和标注工程）放进剪贴板历史；`copy` 为 false 时只记下、不放到剪贴板。Win顺 读完就删掉这两个文件。回 `{kept}`：剪贴板历史关着或暂停时是 false；`screenshot` 为 true 时按 `[Clipboard] Screenshots`（`all` / `copied` / `off`）独立决定，其余按 `[Clipboard] Images` 决定。`origin` 是至多 96 UTF-8 字节、不含 NUL 的图片来源标识，随实际图片一同写入剪贴板；截图插件用它保留最近截图的可编辑标注，不依赖异步调用返回时的剪贴板序号。`words` 是插件已经用 Win顺 的文字识别组件读出的图中文字（至多 100 万字符，空字符串表示读过、没有字）：给了就作为这张图的文字保存，Win顺 不再识别一遍；不给则照常由 Win顺 识别 |
| `clipboard_copy` | `clipboard:write` | `text`，可选 `formula`、`look` | 文字放到剪贴板（最多 100 万字），像平常复制一样进历史。`formula`（`latex`、`markdown`、`word`、`typst`，0.56.0 起）说明这段文字是哪种格式的公式：`word` 是 MathML，同时放成 Word 认的公式格式；`look` 是画好的公式（PNG 的 base64，按 3 倍大小画、每边不超过 4096 像素），历史里这一条就显示这张图并写明格式（只在记录图片时保存）。认得 `formula` 的 Win顺 回复 `{"formula": true}`，更早的版本只复制文字 |
| `clipboard_copy_entry` | `clipboard:write` | `id` | 剪贴板历史里的一条重新放到剪贴板，并移到最前 |
| `show_launcher` | `ui` | `text`，或 `toggle: true` | 打开搜索框并填上这段文字。`toggle: true`（0.74.0 起）不填文字，像托盘图标那样开关搜索框：没开就在平常的位置打开，开着且在最前就收起；更早的版本不认这个参数，只会打开 |
| `web_search` | `winshun:open` | `text`、`site`（可选）、`truncated`（可选） | 未指定网站时，完整网址直接打开（0.98.0，#742），其他文字用默认网站搜索。插件只传了部分文字时应设 `truncated: true`，避免把开头一段误当成完整网址。指定 `site` 时始终在该网站搜索。搜索词最多 1000 字。 |
| `translate_text` | `ui` | `text`（可加 `dictionary: true` 或 `previewToken`），或 `setup: true` | 用翻译插件翻译这段文字（保留换行，最多 4000 字），结果交回给调用的插件自己显示：`state` 为 `ok`（译文在 `text`）、`service`（翻译插件还没设服务，或服务不认密钥；`message` 是它 `setup` 行的标题，说要设什么）、`plugin`（没装翻译插件；装了但关着时还带 `off: true`）、`failed`（原因在 `message`）。清单声明了 `translate` 的插件都算翻译插件（0.32.0 起），官方“翻译”在前；一个没设好或失败就换下一个，都不行时回第一个的结果。`dictionary: true`：译成了（`state` 为 `ok`）之后，再问翻译这段文字的那个插件的 `wordLookup` 命令，词典里有这段文字时，答案里多一个 `dictionary`：几行文字（词和读音在前，然后是释义，最多 6 行，每行最多 110 字），给气泡显示（鼠标手势的划词翻译）；等词典最多 1.5 秒，没有、没装或慢了就不带，译文照常。0.97.0 起。`setup: true` 不翻译，打开设置里第一个翻译插件的卡片（一个都没装就打开插件库里官方“翻译”那一项）。0.30.0 起 |
| `open_url` | `winshun:open` | `url` | 用默认浏览器（或邮件程序）以用户的普通权限打开一个 `http`、`https` 或 `mailto` 链接；`open_item` 只开文件和文件夹。0.21.0 起 |
| `run_line` | `processes` | `line`、`query`（可选）、`hidden`（可选）、`admin`（可选） | 像“运行”框（Win+R）那样运行一行，以用户的普通权限，工作文件夹是用户主目录：带窗口的程序、文档、文件夹、`shell:` 位置和网址直接打开；控制台程序、批处理和只有命令提示符认识的命令在一个开着的命令提示符里运行，`.ps1` 在 PowerShell 里。`hidden`：后一类不显示窗口，运行完就结束。`admin`：以管理员身份（Windows 先询问）。行里的 `{query}` 换成 `query`，作为一个参数（和自定义命令一样自动处理空格和引号）；要经过 cmd.exe 而 `query` 里有 `& \| < > ^ % !`、引号或换行时什么都不运行。回 `{state}`：`ok`、`failed`，或 `words`（因为上面这条没有运行）。只运行用户自己设好的命令。0.85.0 起 |
| `screenshot` | `winshun:open` | `item` | 开始截图插件的一项功能，和在 `cap` 列表里那一行上按 Enter 一样：`item` 是那一项的 id，比如 `start`（开始截图）、`last`（贴图）、`ocr`（识别屏幕文字）。回 `{state}`：`ok`；`missing`（没装截图插件，已打开插件库里它那一项）；`off`（装了没打开，已打开它的卡片）。0.85.0 起 |
| `backup_export` | `winshun:backup` | `file`、`unless`（可选） | 把现在的设置做成一份备份（和“导出备份”一样，不含这台电脑的备份位置、索引位置），写到 `file`（要在插件的数据文件夹里）。回 `{hash, when, written}`：`hash` 只跟内容有关（插件记下的上次用的工具、窗口大小这类不算，0.96.0 起），和 `unless` 一样时不写文件、`written` 是 false。0.54.0 起，用户设了备份密码时，备份里还有插件的密码和密钥，用这个密码加密（AES-256-GCM），插件拿到的只是密文；同样的内容、同一个密码做出的备份一样，`hash` 照样不变。0.26.0 起 |
| `backup_restore` | `winshun:backup` | `file` | 把 `file`（插件数据文件夹里的一份备份）交给 Win顺 恢复，和“从备份恢复”一样：先校验，再打开 **设置 › 常规 › 备份**，由用户选恢复哪些内容（设置、搜索的位置、收藏、插件、密码和密钥）、点“恢复并重启”，Win顺 先把现在的设置在本机 `backups` 里存一份再重启换上。回 `{pending: true}` 时 Win顺 已经留了一份自己的副本，`file` 可以删；用户取消也不另行通知。校验不过或另一个备份正在进行时回错误，什么都不换。0.54.0 起这样；0.26.0～0.53.0 调了就直接恢复并重启，所以插件要让用户先确认，或者清单写 `"minWinShun": "0.54.0"` |
| `power` | `system:power` | `action` | 让 Win顺 关机、重启、睡眠或休眠：`action` 是 `shutdown`、`restart`、`sleep`、`hibernate` 之一，别的值回错误。插件的令牌没有关机特权，所以由 Win顺 来做，而且不强制：有未保存内容的程序仍能拦住关机和重启，由用户在 Windows 的提示里决定。关机、重启在 Windows 接受后回 `{ok: true}`，不接受时回错误并带 Windows 的说明；休眠没开时回错误“这台电脑没开休眠”。睡眠和休眠要等电脑醒来才会返回，Win顺 不等：请求立刻失败就回错误，否则回 `{ok: true}`，电脑随即睡下去。只在用户明确要求时调用。0.41.0 起 |
| `selected_text` | `selection:read` | `window`（可选）、`copy`（可选） | 前台窗口里选中的文字，由 Win顺 用 UI 自动化读，只有带 `copy` 时才经过剪贴板：回 `{text, readable}`，`text` 最多 4000 字，没选中（或只选了空白）是空字符串。`window` 是插件说的那个顶层窗口的句柄（数字）；前台不是它时当没选中。浏览器、VS Code、Electron 等 Chromium 程序和 Firefox 的窗口不问（一问它们就打开整套无障碍功能并一直变慢，VS Code 还会进屏幕阅读器模式），回 `readable: false`；以管理员身份运行的窗口和 400 毫秒内没回话的程序也是 `readable: false`。0.41.0 起。`copy: true`（0.42.0 起，更早的版本忽略它）只在用户刚要求对选中的文字做事时用（按下快捷键、画完手势松开之后），手势还在画着时不用：UI 自动化没读到文字时（上面那些窗口、自绘控件，或像 QQ 那样焦点留在输入框里而选中了聊天消息），Win顺 等快捷键的键松开（最多 1 秒），先留下剪贴板里原来的东西，在前台窗口按一下 Ctrl+C（终端窗口不发 Ctrl+C 以免误发中断，mintty/PuTTY 改用 Ctrl+Insert），读 600 毫秒内来的文字，然后马上把原来的放回去。Win顺 自己的剪贴板历史一条都不记；Windows 的剪贴板历史（Win+V）会记下复制出来的字，放回去的不记。剪贴板里超过 64 MB 时不动它（`readable: false`） |
| `replace_selection` | `selection:write` | `text`（最多 8000 字）、`was`（可选） | 把 `text` 粘贴到前台窗口里，换掉选中的文字，回 `{replaced}`。经过剪贴板，用完把原来的内容放回，Win顺 的和 Windows 的剪贴板历史都不记。没地方可写（网页正文、终端、以管理员身份运行的窗口）时 `replaced` 是 false，剪贴板也已放回，由插件自己显示结果。`was` 填 `selected_text` 刚给的原文：浏览器类程序不管能不能写都会来取粘贴的文字，Win顺 要再按一次 `Ctrl+C`，看原文是不是还选中着才知道写没写进去；不填时在这些程序里可能误报 true。只在用户刚要求改选中的文字时用。0.99.18 起 |

### 系统开关提供者

随包的 `winshun.switches` 是可关闭的 C++ 常驻插件，新配置默认关闭，旧配置按原有“搜索系统设置”选择迁移一次。它复用主程序的 Qt，只在插件进程中创建硬件监听、COM 工作线程和电源请求。停用或崩溃会释放保持唤醒，默认重启不恢复（除非卡片里打开了“启动 Win顺 时自动保持唤醒”）；“保持唤醒时合盖也不睡眠”改过的合盖动作在停用时改回，崩溃后下次启动时按插件数据目录里的记录改回。主程序只保留异步界面缓存；关闭时，系统设置搜索仍能打开对应页面。

清单声明 `"systemSwitches": true`，必须是 resident、`start: "eager"`、`idleExitSec: 0`，且包含 `ui` 和 `system:settings` 权限。主程序优先选择已启用的 `winshun.switches`，否则选择目录中第一个已启用的提供者。此能力只使用以下七个 id：`theme`、`hidden-files`、`file-extensions`、`bluetooth`、`wlan`、`volume`、`keep-awake`。

- 请求 `systemSwitches/read`：`{"id":"volume"}`，返回状态对象。
- 请求 `systemSwitches/write`：`{"id":"volume","intent":{"kind":"set-level","value":30}}`，返回 `{"ok":true,"wrote":true,"error":"","after":状态对象}`。`kind` 为 `on`、`off`、`set-level`、`level-only`、`step-level`、`awake-for` 或 `awake-until`；宿主先按显示的状态解析切换，不发送 `toggle` 或 `open-settings`。音量是 0–100，时长是分钟，时刻是午夜起的分钟数。
- 通知 `systemSwitches/changed`：`{"ids":["volume"]}`，宿主合并读取。只有声明此能力、权限齐全且已启用的插件通知才会生效。

状态对象字段：`availability`（0 未知、1 可用、2 无设备、3 拒绝、4 被阻止、5 不支持），`on`（-1 未知、0 关、1 开、2 混合），`level`（-1 或 0–100），`note`、`error`、`openInstead`（字符串，后者只能为空或 `ms-settings:` 页面），`mixedToggleOn`、`carriesInternet`（布尔），可选 `until`（Unix 毫秒时间）。非法响应降级到 Windows 设置，不重放失败或崩溃时的写入。完整校验与映射见 `src/core/SwitchWire.h`；C++ SDK 仍可发送这些 JSON-RPC 方法，无须绑定 Qt。

### item 字段

```json
{
  "id": "pid-1234",                  // 稳定 id：原位更新、动作的目标；AI 的 _run 工具也靠它
  "title": "notepad.exe",            // 必需
  "subtitle": "PID 1234 · 38 MB",
  "partOfSpeech": "n.",              // 可选：结果行的固定词性列
  "presentation": "definition",       // 可选：word | heading | definition | example，词典词头、分组和义项的呈现方式
  "subtitleAway": "按 ↑ 选中，再 Enter 结束",   // 可选：键盘在别的行上时，第二行换成这句（从头显示，放不下截掉后面）；选中这一行又显示 subtitle。给自己冒到键盘上面、没被选中的行（比如列表开着时来的请求）说怎么过去；AI 看不到它。PowerShell 的 New-WinShunItem 里叫 -AwaySubtitle（-Sub… 仍是 -Subtitle），C++ 是 withSubtitleAway
  "icon": "file:C:\\Windows\\notepad.exe",   // 见"图标"
  "score": 80,                       // 0–100；推送混排时和应用同一个尺度，没给按 50
  "match": "notepad 记事本",          // 零代码 items 用它筛选；别的插件自己筛
  "autocomplete": "kill notepad",    // Tab 填进输入框
  "open": {"path": "C:\\…", "args": "…", "cwd": "…"} 或 {"url": "https://…"},   // 声明式默认动作：Win顺 自己打开（普通权限），不往返；url 写 "winshun:settings" 则打开 Win顺 的设置、定位到这个插件的卡片（"还没有填密钥"这类行用），写 "winshun:settings/plugin/<另一个插件的 id>" 则定位到那个插件的卡片、没装时打开插件库里的它（0.49.0 起；`capabilities.settingsLinks` 为 true 时才发，旧版 Win顺 不认识）。写 "winshun:plugin/<另一个插件的 id>/<它的命令 id>/<那一行的 id>" 则由那个插件去做，和用户在它那一行上按 Enter 一样（“翻译”的 `tr` 里的“截图翻译”就是截图插件的 `winshun.capture/capture/translate`）；那个插件没装或关着时，打开它的卡片或插件库里的它（`capabilities.commandLinks` 为 true 时才发）。
  "copy": "1234",                    // Ctrl+C 复制什么；没有就 title。open 是一个文件（盘符或 \\服务器\共享 开头的 path，不带 args、cwd，也没有 "details": true）的行，就当那个文件本身：Ctrl+C 复制文件、Ctrl+Shift+C 复制完整路径、能拖出去，动作不到两个时 Ctrl+Enter 打开所在位置；copy 的字（和路径不同时）放进右键菜单的“复制文字”（#448）
  "secret": true,                    // 可选：这一行的内容只用一次，不该留下来（验证码）：从它复制的字不进 Win顺 和 Windows 的剪贴板历史，也不同步到别的设备。0.99.17 起，更早的 Win顺 忽略它，照常复制
  "preview": {"text": "…"},          // 悬停提示
  "actions": [{"id": "kill", "title": "结束", "key": "Enter"}],   // 覆盖命令级的
  "valid": true,                     // false：Enter 无效（提示行）
  "details": true,                   // 不是文件的行：内容详情和预览要看它时，Win顺 发 details 来问（只对常驻插件；见“内容详情与预览”）
  "favorite": true,                  // 可以加入收藏夹（见“收藏插件功能”）；要有一直不变的 id
  "search": {"query": "ext:pdf 发票", "scope": "files"},   // 默认动作：Enter 在搜索框里搜它（也可以直接写字符串；scope: all | files | folders | content），不发 action
  "setQuery": "kill ",               // 默认动作：Enter 把这段文字填进搜索框，不发 action
  "data": {"pid": 1234}              // 不透明，随 action 原样回来；AI 看不到它
}
```

### 收藏插件功能

用户在结果行上右键“加入收藏夹”，这一项就和应用、文件夹一样出现在收藏夹里：启动器什么都没输入时的收藏行或收藏图标、它的关键词、资源管理器里双击空白处的文件夹菜单。点它等于在这一行按 Enter。不新增窗口，也不新增快捷键。

- **哪些行能收藏**：item 写 `"favorite": true`，并且有一直不变的 `id`，`valid` 不是 false。只给每次做同一件事的行加，比如“截图翻译”“现在小休”“全部取消置顶”。随输入变化的行（翻译结果、某个进程、某个窗口）不要加。
- **Win顺 记下什么**：item 原样保存，带上它的图标和 Enter 做的事（`open`、`search`、`setQuery`）。`subtitle`、`score`、日期和大小这类会过时的字不保存。另外记下当时 Enter 对应的动作 id（第一个动作；没有动作时为 `default`）。名称可以改成用户自己的，也能起关键词。
- **执行时**：Win顺 不先发 query，直接发 `action`：`action` 是记下的动作 id，`item` 是保存的那份，`text` 为空。插件只按 `item.id`（和 `data`）办事即可；插件没在运行时会先启动它。行上有 `open`、`search`、`setQuery` 的，仍由 Win顺 自己做，不来问插件。
- **显示**：图标取保存的那份，第二行是插件名称。插件被停用或卸载、或者新版本的命令里没有这个 id 时，这一项变灰；点它会提示原因，右键可从收藏夹移除。
- **命令本身也能收藏**：输入关键词时出现的“tr — 翻译”这类行，Win顺 自己就允许收藏，插件不用写任何东西。点它会打开搜索框，并填好这个命令现在的关键词。
- **从文件夹菜单执行时**：搜索框不在屏幕上，所以动作回答里的 `notify` 和失败原因改用系统通知显示，标题是插件名。
- SDK：C++ `Item::favoritable()`，Python `item(..., favorite=True)`，PowerShell `New-WinShunItem -Favorite`。
- 兼容：旧版 Win顺 不认识 `favorite`，照常显示这一行，只是右键没有“加入收藏夹”。收藏插件功能需要 Win顺 0.55.0；含这类收藏的 favorites.json 写成第 5 版，更旧的 Win顺 打开时只读，不会把它们丢掉。

effects（动作的回答，按顺序执行）：`hide`（收起窗口，默认）、`keep`（留着）、`setQuery {text}`、`notify {text}`、`copy {text, secret}`（`secret` 和 item 的一样，0.99.17 起）、`open {path, args, cwd | url}`（和 item 的 `open` 同款，同样受 processes 权限约束；`url` 同样认 `winshun:settings`）、`replace {items}`（原地换成这些结果，做二级列表）、`reveal {path}`（在文件管理器里选中这个文件或文件夹，只认盘符开头的路径；新版 Win顺 才有，旧版不认识会跳过）。

`setQuery` 的文字里写清单声明的关键字就行（如 `dictol apple`）：用户改过这个命令的关键字时，Win顺 换成用户现在用的那个（行上的 `setQuery`、动作回答、通知点击和状态按钮都一样；0.96.0 起，更早的版本原样填入）。

### 长文字结果（#117）

标题本身就是内容的行（翻译、计算结果：没有 `open`、`search`、`setQuery`，写了 `copy`，`valid` 不是 false）若有一行放不下，列表下面会多出一块文字区，把当前行的全文换行显示（最多约 6 行，更长的在区内滚动）。区的高度按这批结果里最长的那条定，所以上下移动选择时窗口不会忽高忽低，只在结果变化时才变；窗口在屏幕可用区域内增高。选中的是别的行（比如打开网址的行）时，区是空的。文字可用鼠标选中，有选中时 Ctrl+C 复制选中的部分。会打开东西的行标题只是名字，照旧截断。不用加字段，行高、序号和键盘操作都不变；Enter、Ctrl+C 仍按 `copy`。

### 搜索面板的日期、大小与筛选（#88）

item 可选提供 `modified`、`created`（带时区的 ISO 8601 字符串或 Unix 秒）和 `size`（非负整数，字节；`0` 是空文件）。未提供或无效的字段留空；日期和大小未知的旧插件条目仍然显示。面板可显示、排序这些列，未知日期和大小排在最后。类型取标题扩展名，所在文件夹取 `open.path` 的父目录，来源是插件名称。

常驻查询的 `params.filters`、一次性查询的 `WS_FILTERS` JSON 以及三个 SDK 的 `q.filters` 提供当前面板条件：

```json
{"modifiedFrom":"2026-01-01T00:00:00Z","modifiedTo":"2027-01-01T00:00:00Z",
 "minSize":1048576,"maxSize":null,"kinds":["documents"],"extensions":["pdf","docx"],"folder":"C:\\Docs"}
```

时间下界包含、上界不包含，大小上下界都包含；`null`、空数组、空文件夹表示没有该项限制。普通搜索也可能附带内容检索及排除条件；忽略不认识的键。插件可按这些条件查询自己的数据源；Win顺 也会按返回的已知日期、大小、扩展名和本地打开路径筛选。Python 的 `item(..., modified=..., created=..., size=...)`、PowerShell 的 `New-WinShunItem -Modified ... -Created ... -Size ...`、C++ 的 `withModified / withCreated / withSize` 均可输出元数据。

`kinds` 可以包含多个类型，例如 `["pictures","videos"]`；对应的 `extensions` 是这些类型扩展名的并集。类型之间是 OR，仍与日期、大小、文件夹等条件同时生效；插件不要只读取数组第一项。用户把类型的扩展名填成 `*`（所有文件，不含文件夹）时，选中它 `extensions` 为空数组，不限扩展名。

### 内容检索提供者

在命令中声明 `"contentSearch": true`，可同时保留 `keyword`。宿主只在“内容”，或已开启内容检索的“全部”中派发 `query`，此时 `trigger` 为 `content`，`text` 为内容关键词；文件／文件夹搜索和独占的关键词列表不派发。关键词查询仍按原协议执行。此接口在 0.17.0 之后的版本才有；旧宿主不派发内容查询，只能用命令关键词。官方图片文字搜索插件打包时把 `minWinShun` 设为构建它的主程序版本。

`filters` 除面板条件外，还包含 `contentEnabled`、`contentWords`、`contentPick`（选定目录）、`excludedExtensions`、`excludedFileNames`（通配符）。提供者应按整个文件验证关键词，返回稳定 id、原文件的 `open.path`、日期／大小及命中摘要。内容结果在“内容”里排在原生结果之后；在“全部”里，所有提供者的前 3 行排在前 5 个名称结果之后（最近、收藏和与输入完全同名的应用之后），其余仍在最后；重复应答或名称列表增长时，已有行的位置不变。每个提供者最多 200 行，不占普通推送的 3／6 行配额；已有原生文件结果会去重。空结果返回空数组，避免把设置提示混进内容列表。可参考 [图片文字搜索插件](../src/ocr-search-plugin/package/README.md)。

### 内容详情与预览（#202）

“内容”面板右侧的内容详情（摘要、匹配、文本、预览、报告）和预览窗（Alt+P、空格）也显示插件的行。

**会打开文件的行**：`open.path` 是普通文件（盘符或 `\\服务器\共享` 开头的完整路径，没有 `args`、`cwd`）时，窗格和预览就把这一行当成这个文件，和文件自己的行一样：匹配高亮、文本、预览，摘要和报告也算它（列表里已有同一个文件时不重复）。内容检索提供者的行本来就是这样，不用改。在窗格或预览里点“打开”和在这一行按 Enter 一样，照样受 `processes` 权限约束。

**不是文件的行**（一封邮件、一条记录）：常驻插件在 item 里写 `"details": true`。内容详情开着（匹配、文本、预览页）或预览窗开着、选中这一行时，Win顺 发一次请求：

```
{"jsonrpc":"2.0","id":7,"method":"details","params":{"item":{…原样…},"text":"invoice"}}
← {"jsonrpc":"2.0","id":7,"result":{"text":"From: …\nSubject: …\n\n…"}}
← {"jsonrpc":"2.0","id":7,"result":{"file":"C:\\Users\\…\\<id>.data\\details\\mail.msg"}}
```

`item` 是这一行的 item（和 `action` 里的一样），`text` 是输入的文字（和 `action` 的一样；内容搜索里是内容关键词）。回答到了，匹配、文本、预览照常显示，标题是这一行的标题。

- `text`：最多用前 1,000,000 个字符，多的截掉，窗格标明“仅显示部分内容”。预览页提示到“文本”页看；预览窗显示开头的文字。
- `file`：必须是插件自己数据文件夹（`initialize` 的 `dataDir`，即 `<id>.data`）里的普通文件。Win顺 打开它看它真正在哪里：相对路径、`..`、共享、设备路径、文件夹、指到文件夹外面的符号链接或 junction、还有别的硬链接的文件，都不认。读取照样受内容大小上限约束；预览用系统的预览处理程序（比如 .msg 用 Outlook 装的那个）。文件别马上删：同一行再选中时 Win顺 直接用上次的回答。
- 两个都给时先用 `file`，`file` 不合格再用 `text`。都没有、回答出错（包括 SDK 回的“方法不存在”）或超过 `timeoutMs` 没回答时，窗格写“无法获取详情”，界面不等它；再选中这一行、或列表换了新结果时重问。
- 节奏：键盘停下 120 毫秒才问；一次只有一个请求在路上，答完再问最新选中的那一行，过时的回答不会顶掉当前行（它留着备用）。回答按插件、item 和文字记在内存里（合计约 16 MB）。插件没在运行时不会为此启动它，直接显示“无法获取详情”。
- 只认常驻插件；一次性和零代码插件的 `details` 忽略。同时有 `open.path` 和 `"details": true` 的行，以 `details` 为准。窗格里点“打开”或双击匹配行，等于在这一行按 Enter。摘要另外写“插件结果（不是文件，不计入报告）：N”。
- 内容检索提供者（`contentSearch`）的结果原本只保留有 `open.path` 的行；声明了 `"details": true` 的行在“内容”里也保留（排序、去重照旧），别的没有文件的行（设置提示之类）仍不显示。
- 不要新权限：Win顺 只读插件自己数据文件夹里的文件，显示给用户，不交给别的程序。
- 兼容：宿主会发 `details` 时，`initialize` 的 `capabilities.details` 是 true。旧版 Win顺 不认识 `details` 字段，照常显示这一行，不会来问，不用为它写 `minWinShun`。
- SDK：Python `item(..., details=True)`，`serve(on_query, on_details=…)`，`on_details(item, text, plugin)` 返回 `{"text": …}`、`{"file": …}` 或一个字符串（就是文字）；PowerShell `New-WinShunItem -Details`，`Start-WinShunPlugin -OnDetails { param($d, $plugin) … }`（`$d.item`、`$d.text`），返回值同上；C++ `Item(...).withDetails()`，重写 `std::optional<Json> details(const Json& item, const std::string& text)`。

### 图标

`icon.png`（插件文件夹里的 PNG / JPG / ICO，相对路径；深色主题优先 `icon.dark.png`）、`ext:pdf`（扩展名的图标）、`file:C:\…`（某个文件的图标）、`app:<AUMID>`、`glyph:U+E8E5`（Segoe Fluent Icons 字形的编号；Win顺 自己用到的那些画成对应的 [Phosphor](https://phosphoricons.com) 图标，每台 Windows 都一样，其余用系统图标字体画，老 Win10 的字体里可能没有）、`ph:heart`（随程序带的 Phosphor 2.1.2 图标名，全套可用；`ph-fill:heart` 换成实心 Fill 字重；名字见 `third_party/phosphor/metadata/regular.css`，不认识的显示成拼图图标；不依赖 Windows 版本。0.25.0 起可用，更早的 Win顺 不认识这种写法，会改用命令或插件的图标；只用于命令和结果条目的图标，清单最外层的 `icon` 仍然是文件）、`color:#ff8800`（色块）、`data:image/png;base64,…`（≤ 64 KB）、`site:https://…`（网站自己的图标，和浏览器地址栏左边那个一样：Win顺 只向该网站首页取一次、存在本地、一个月更新；没取到前显示浏览器图标；网址的路径部分不会发出去）。插件文件夹以外的路径不认，SVG 不认。

## 权限

manifest 的 `permissions` 是数组：`["processes", "clipboard:read", {"files:read": ["%LOCALAPPDATA%\\Google\\Chrome\\User Data\\*\\Bookmarks"]}]`。打开开关时逐条列给用户，Windows 能强制的打勾，不能的标"仅声明"——说实话：

| 权限 | 含义 | Windows 能否强制 | 怎么做到 |
|---|---|---|---|
| （总是）不是管理员 | 插件以你的普通权限运行；唯一的例外是下面的 `elevated` | **是** | 令牌去掉 Administrators 组和特权；`normal` 中完整性，`strict` 低完整性；内存上限、作业对象，Win顺 退出时一起结束。关了用户账户控制（UAC）或用内置 Administrator 账号登录的电脑上，桌面和所有程序本来就都是管理员，没有更低的“普通权限”：Win顺 以管理员身份运行时，插件就用同一个身份，和你打开的其他程序一样（否则鼠标手势、缩写展开在所有窗口里都用不了，#584）；`strict` 仍是低完整性 |
| `elevated` | 跟随 Win顺 的管理员权限：Win顺 以管理员身份运行时，这个插件也以管理员身份运行，能操作以管理员身份打开的窗口（比如以管理员身份运行的文件管理器）。Win顺 不是管理员时，它和别的插件一样用普通权限，**从不为插件弹 UAC**（这时插件卡片上有一行说明和“以管理员身份重新启动”，搜索框里搜“管理员”也有同一项；想每次启动都以管理员身份运行，在“搜索范围 › 磁盘 › 索引方式”里选“管理员直读”） | **是** | 只给自带 exe 的插件（`runtime.program` 是 exe；python、node、pwsh、powershell 的解释器或模块可能在你自己能改的文件夹里），不能和 `sandbox: "strict"` 一起用。从插件自己的文件夹运行；作业、内存上限照旧 |
| `processes` | 起子进程，或让 Win顺 打开程序 / 非网页链接 | 只在 `strict` 下 | 起子进程：`strict` 没有它时作业 `ActiveProcessLimit = 1`，`CreateProcess` 报 1816；`normal` 照样能起（子进程也在作业里，随插件结束），**只是声明**。Win顺 替插件执行的 `open`（item 和 open 效果、`open_item`）也不按它拦：程序、脚本、任何链接都照常打开（用你的普通权限） |
| `clipboard:read` / `clipboard:write` | 直接读写剪贴板 | 只在 `strict` 下 | `strict` 没有它时作业的 UI 限制让 `GetClipboardData` 返回空（读到空或抛异常）；`normal` 和别的程序一样能读写，**只是声明** |
| `ui` | 开自己的窗口、找别的窗口 | 只在 `strict` 下（部分） | `strict` 没有它时作业限制桌面和 USER 句柄，并禁用传统扩展点；有它时保留传统输入法扩展点，其余缓解策略照旧。`normal` 没有这些限制，**只是声明** |
| `system:settings` | 修改 Windows 用户设置（主题、资源管理器、无线电、音量、保持唤醒） | **否** | 普通用户权限，仅声明；用于系统开关提供者，不授予管理员权限 |
| `system:power` | 关机、重启、睡眠、休眠（`power` 工具）。0.41.0 起，更早的 Win顺 不认识它，会拒绝整个插件，清单里同时写 `"minWinShun": "0.41.0"` | **否** | `power` 工具按权限放行，Win顺 也不强制关闭程序；插件自己调用系统关机，Windows 不拦 |
| `selection:read` | 读前台窗口里选中的文字（`selected_text` 工具）。0.41.0 起，更早的 Win顺 不认识它，会拒绝整个插件，清单里同时写 `"minWinShun": "0.41.0"` | **否** | `selected_text` 工具按权限放行，由 Win顺 读，Chromium 程序和 Firefox 不读；插件自己用 UI 自动化去读，Windows 不拦 |
| `selection:write` | 换掉前台窗口里选中的文字（`replace_selection` 工具）。0.99.18 起，更早的 Win顺 不认识它，会拒绝整个插件，清单里同时写 `"minWinShun": "0.99.18"` | **否** | `replace_selection` 工具按权限放行，由 Win顺 粘贴；插件自己模拟按键，Windows 不拦 |
| `winshun:search` / `winshun:open` / `winshun:history` | 调 Win顺 的工具 | **是** | `winshun/tool` 按权限放行 |
| `winshun:backup` | 取得 Win顺 的设置备份，并用备份恢复设置（`backup_export`、`backup_restore`）。备份里有全部设置、收藏和装的插件，设了备份密码时还有加密的插件密码和密钥；恢复前用户在 Win顺 的设置页里选恢复哪些内容，恢复会换掉选中的部分并重启 Win顺。0.26.0 起，更早的 Win顺 不认识它，会拒绝整个插件，清单里同时写 `"minWinShun": "0.26.0"` | **是** | `winshun/tool` 按权限放行；文件只能在插件自己的数据文件夹里 |
| `winshun:content` | 读 Win顺 从文档和文本文件里取出的文字（`list_documents`、`read_file_text`） | **是** | `winshun/tool` 按权限放行；不用自己解析 Word、PDF，也不用再读一遍硬盘 |
| `files:write` | 写你的文件 | 只在 `strict` 下 | `strict` 写不了用户目录，只能写 `<id>.data`；`normal` 和你自己一样能写，**只是声明** |
| `files:read` | 读哪些文件 | **否** | 只是告诉用户它读什么（中完整性本来就能读） |
| `network` | 联网 | **否** | Win顺 挡不住；卡片上写"Win顺 不能阻止它联网" |
| `network:listen` | 在局域网上开端口，让别的设备连进来：`{"network:listen": ["TCP 53317-53320", "UDP 53317"]}` | **否** | 只是告诉用户它开哪些端口；卡片上写"Win顺 不能阻止它开端口"。防火墙规则 Win顺 不替它加（随包的局域网传输由安装程序加） |
| `notifications` | 弹出系统通知（`winshun/notify` 的 `toast`） | **是** | 没有它，Win顺 把通知当底栏提示；有它也限速：每 2 秒最多一条 |

**`elevated`：跟着 Win顺 走。** Win顺 以管理员身份运行时，带 `elevated` 的插件直接从插件文件夹（随 Win顺 安装的在 `<安装目录>\plugins\<id>`，其余在 `%LOCALAPPDATA%\WinShun\plugins\<id>`）以管理员身份运行，环境变量就是你自己的，不用确认，也不做副本；AI 和命令行照常能用它。和 Everything、PowerToys Run、Flow Launcher 等一样，装了插件就是信任它，装之前看清来源。

- 插件自己要小心的：`WS_DATA_DIR`、`WS_SETTINGS` 和插件设置都是普通权限能改的，当作不可信的输入；不要从数据文件夹加载代码；找不到的 DLL 会按系统的 PATH 去找，需要的 DLL 都放在插件包里（Qt 可以用 Win顺 的，见“原生插件的共享 Qt 契约”）。

清单这样写：`"permissions": ["elevated", "ui"]`，`"runtime": {"mode": "resident", "program": "bin\\tool.exe"}`。老版本的 Win顺 不认识 `elevated`，会整个拒绝这个插件，所以同时写上 `"minWinShun"`。

**新版本要更多权限，要再同意一次。** 你打开过的插件换了新版本（从插件库更新、装压缩包或文件夹，或者直接改了 `plugin.json`），只要它要的权限比你当初同意的多，就先停用：不启动，不回答查询，AI 用不了，也不发通知。卡片上会写明新版本多要了哪些权限。打开它的开关，会照常列出全部权限，并标出新增的几条；同意后照常使用，不同意就一直停着。权限没变或变少了，什么都不用做。随 Win顺 安装的插件跟着 Win顺 一起升级，照旧可信；Win顺 自己的插件（`winshun.` 开头，插件库里的官方插件）也一样：打开时不列权限让你同意，新版本多要权限也照常更新、照常运行。只比较权限名：`files:read` 列的路径、`network:listen` 的端口变了，不会再问。

**插件更新。** 设置 → 常规 → 更新里的“自动更新插件”开着时（默认；0.56.0 起与“自动检查更新”分开，旧设置沿用原来那一个开关的值），Win顺 每天从插件库的列表（带签名，经 `index.json.sig` 核对）查一次你装的插件，Win顺 换了版本后的第一次启动也马上查一次。权限、读的路径、开的端口都没变的新版本，会在插件没在运行时直接换上；正在运行的先下载放在一边，等它停下，或用户离开电脑 10 分钟、插件又闲着（没有窗口开着、没有请求在处理、没报“正在工作”）时停一下换上再启动，最晚下次启动 Win顺 时换上，也可以在插件库点“立即更新”。所以常驻插件想不被打断，干长活时用 `winshun/status` 报 `busy`，或开着自己的窗口。在设置里点“下载并安装”更新 Win顺 时，插件也一起：按新版 Win顺 判断（要新版 Win顺 才能装的也算），和安装包并行下载并放在一边，安装包校验好后最多再等一分钟，新版第一次启动时在插件启动前换上；没更新成功则丢掉旧版跑不了的那些。要新权限的新版本从不自动装（Win顺 自己的插件除外）：开着的插件会收到一条托盘通知（每个版本一次），“设置”里“插件”条目上的数字和托盘菜单的“N 个插件有新版本…”指向插件库里筛出的可更新项；点“更新并允许”，一步装上新版并同意新权限，保持开启；点“取消”则旧版照常用，这个版本不再计数、不再通知。插件库页的“全部更新”只更新不需要新权限的插件（和 Win顺 自己的插件）。列表没签名或签名不对、开发者模式、指向源码的开发中副本，都只提示，不自动替换。

只安装你信得过来源的插件。

## 设置项

`settings[]`：`{"key", "type", "title", "hint", "default", "options"}`，`type` ∈ `text | password | bool | number | choice | folder | file | hotkey`。Win顺 用自己的控件画在卡片上，值存在 `WinShun.ini` 的 `[Plugin.<id>] Setting.<key>=`；**`password` 型存 Windows 凭据管理器**，不进 INI，不进日志（消息记录里打码）。`choice` 的 `options` 是字符串数组或 `[{"value": "deepl", "title": {"zh": …, "en": …}}]`。

`file` 可以写 `"extensions": ["gguf"]`（0.49.0 起，不带点）：点“选择”打开的对话框先只列这几种文件，类型下拉里另有“所有文件”。更早的 Win顺 列出所有文件。

`text` 写 `"multiline": true` 是多行文本（0.41.0 起）：卡片上标题下面一个和卡片同宽的框，按 Enter 换行，内容多了框跟着长高，最多十来行，再多就在框里滚动。停下输入约一秒、或离开这个框时保存，Esc 撤回还没保存的修改。值里的换行就是 `\n`。更早的 Win顺 照旧显示单行输入框。

设置项写 `"hidden": true`（0.41.0 起，只用于 `text`、`number`、`bool`、`choice`）时，卡片上不画它，设置页的搜索也找不到它，其余照旧：值存在 `WinShun.ini` 的 `[Plugin.<id>] Setting.<key>=`，插件在 `initialize` 和 `settingsChanged` 的 `settings` 里照常收到，也可以用 `winshun/settings/update` 改它（规则不变，只是隐藏的 `text` 最多 65536 个字符，平常的是 4096）。适合只由插件自己的设置窗口编辑的值，比如一大段 JSON。一张卡片上的设置项都是 `hidden` 时，看起来和没有设置项的插件一样。更早的 Win顺 不认识 `hidden`，照旧把它画成一行，所以这样的插件要写 `"minWinShun": "0.41.0"`，或者接受老版本多出这一行。

设置项写 `"showWhen": {"provider": ["deepl", "microsoft"]}`（0.53.0 起）时，只有名为 `provider` 的 `choice` 设置项选的是列出的值之一，卡片上才画这一行；换个选项，这一行马上消失或出现。只写一个设置项，它必须是同一插件的另一个 `choice`，列出的值必须是它的选项，否则清单校验不通过。值照旧保存，也照旧在 `initialize` 和 `settingsChanged` 里交给插件，所以插件要自己只读当前选项用得到的项，比如别的服务留下的接口地址不要拿来用。设置页的搜索照样能按这一行的标题找到卡片。适合“各服务各填各的”：

```json
{"key": "deeplKey", "type": "password", "title": "DeepL 密钥", "showWhen": {"provider": ["deepl"]}}
```

更早的 Win顺 不认识 `showWhen`，照旧画出全部设置项，插件不用为此写 `minWinShun`。

`number` 可以再写 `min`、`max`、`step` 和 `unit`（0.33.0 起）：

```json
{"key": "pause", "type": "number", "title": {"zh": "停顿多久再翻译", "en": "Pause before translating"},
 "default": 400, "min": 100, "max": 2000, "step": 50, "unit": "ms"}
```

- `min` 和 `max` 都写时，卡片上是滑块，旁边的框里是数值，也可以直接输入。方向键走一步，PageUp/PageDown 走约十分之一，Home/End 到两头；松开鼠标或按键时才保存，按住不放也只保存一次。滚轮照常滚动设置页。只写其中一个时仍是输入框。
- `step` 是步长，值取 `min + n × step`（没有 `min` 时从 0 算），`max` 本身也可以取到，最后一步可能短一些。有滑块时默认 1，要小数就写 `"step": 0.1` 这样；数值按步长的小数位显示（0.40、0.45）。
- `unit` 显示在数值后面，字符串或 `{"zh": …, "en": …}`。
- 不管值从哪来（卡片上输入的、`winshun/settings/update` 发来的、设置文件里手改的），都先拉回 `min`～`max`、取最近的一步，插件拿到的值总在范围内。设置文件里不是数字时用默认值。`default` 也一样处理；有滑块却没写 `default` 时，默认值是 `min`。
- 写错时插件无法使用，卡片上写明哪一项：这几个要是数字，`min` 要小于 `max`，`step` 要大于 0 且不大于 `max − min`，有这些字段时 `default` 要是数字。
- 更早的 Win顺 忽略这几个字段：照旧显示输入框，不限制范围，没写 `default` 时也不会拿 `min` 当默认值。要支持老版本，写上 `default`，插件自己再检查一次范围；或者写上 `"minWinShun": "0.33.0"`。

插件看到的是合并后的 JSON（声明的默认值 + 用户的值）：一次性在 `WS_SETTINGS`，常驻在 `initialize` 的 `settings`，改了再发 `settingsChanged`。`files` 触发可以用 `"if"` 指向一个 `bool` 设置项：设置开着，这项才出现在右键菜单里（0.33.0 起；更早的宿主忽略这个字段，项常显）。

## 给 AI 用

manifest 写 `"ai": {"expose": true}`，并在设置 → AI 助手 打开"AI 可以使用插件"后，每个命令成为 MCP 工具 `plugin_<id>_<command>`（id 里的点换成下划线：`plugin_winshun_tools_calc`）。AI 调用 = 一次 `query`（没运行就起它，等它 `initialize`），返回 `{items: [{id, title, subtitle, url?, path?, copy?}], returned}`，不含 `data`；`readOnlyHint` 为真。命令的 `ai.description`（英文，给模型看）和 `ai.parameters` 可以改描述和参数，默认是 `{query, limit}`。

动作默认**不**暴露；"允许 AI 执行插件动作"打开后再多一个 `plugin_<id>_<command>_run`（`destructiveHint`）：AI 先用查询工具拿到行的 `id`，再把同样的 `query` 和 `item_id`（可选 `action`）交给它，Win顺 重新查一次、找到那行、发 `action`，回 `{done, message, effects}`。每个插件卡片上还有"给 AI 用"开关；插件停用时 AI 调用会被告知"插件 X 已停用"。工具列表变了会通知已连接的 AI 客户端。

## 调试

- **开发者模式**（设置 → 插件 → 已安装里的开关，打开后多一个“开发者”标签）：改了脚本自动重启常驻插件（底栏"已重新加载 X"）；"消息记录"记下每一条往来（时间、插件、方向 → ← stderr ·、方法、请求到响应的毫秒），点一条看整个消息；"打开 plugins.log"（`%LOCALAPPDATA%\WinShun\plugins.log`，插件的 stderr、协议错误、崩溃都在那）。
- **`ws plugin`**（Win顺 自带的命令行，先在 设置 → AI 助手 里启用命令行）：`ws plugin install <插件文件夹或 .wsplugin>` 把它装上（新装的先关着；盖在开着的版本上直接换成新的，改完再装一次就行），`ws plugin enable <id>` 打开（第一次要你在 Win顺 的窗口里确认权限），`ws plugin list --json` 看它的状态（`state`、进程的 `status`、`error`：manifest 的错、缺程序、上次崩溃）。AI 助手也这样装上试。
- **让 AI 写**：`npx skills add LingCore/WinShun --skill winshun-plugin-dev` 给 Claude Code、Codex、Cursor 等装上写插件的 Skill（协议要点、上面这个循环、发布步骤），不用再手动复制开发提示。
- **wsbench**（源码编译出的 `build\release\wsbench.exe`，不用开界面）：

```powershell
wsbench --plugin D:\my.plugin --query "hi 你好" --runs 20                 # 校验 manifest、经 runner 起进程、打印结果 JSON 和耗时（冷启动 / 首次往返 / 稳态中位数），以及进程的完整性、是否在作业里
wsbench --plugin D:\my.plugin --query "hi 你好" --setting greeting=嗨    # 给声明的设置项一个值
wsbench --plugin D:\my.plugin --query "kill note" --action kill          # 对第一条结果执行动作，打印 effects
wsbench --launcher-sim --plugins D:\plugins "hi 你好" "#ff8800"          # 按启动器的合并逻辑逐键输入，看行怎么混进列表
wsbench --mcp-host --plugins D:\plugins                                 # 把插件当 AI 工具提供在测试管道上（WinShunMcp.exe --pipe …）
wsbench --mcp-host --plugins D:\plugins --app-dir "C:\Program Files\WinShun"  # 声明 "qt": "host" 的插件借用装好的 Win顺 的 Qt
```

- 卡片上的状态行：就绪 / 运行中 · 内存 / 超时 n 次 / 崩溃，稍后重启 / 连续崩溃，已停用 / 无法使用：manifest 的错误。

## 常见问题

- **中文乱码。** 两头都按 UTF-8：Python 加了 `-X utf8`，自己打印就行；PowerShell 脚本**必须存成带 BOM 的 UTF-8**（Windows PowerShell 5.1 把没有 BOM 的 .ps1 按 ANSI 读，脚本里的中文全坏），并在开头设 `[Console]::OutputEncoding = [Text.Encoding]::UTF8`（`WinShun.psm1` 已经设了）。不想改脚本的老 PowerShell 脚本可以在 manifest 里写 `"encoding": "oem"`，但那只救得了 Latin 字符。
- **找不到 Python，或用 uv 装的 Python 一跑就"崩溃"。** Win顺 起的是 `python.exe` 本身。先看注册表里的登记（PEP 514，`HKCU/HKLM\Software\Python\<厂商>\<版本>\InstallPath`）：python.org 的 `PythonCore` 在前，uv 的 `Astral`、Anaconda 的等在后，各自挑最新的；再看 PATH 上的 `python.exe`（跳过 `WindowsApps` 里 Store 的转接程序，接着往后找）。插件的作业只许一个进程，凡是"自己再起一个 python.exe"的启动器都不能直接用，Win顺 替它们起真的那个：`py.exe` 不用；虚拟环境（venv、uv venv）的 `Scripts\python.exe` 换成它 `pyvenv.cfg` 里 `home` 下的 `python.exe`，并像启动器那样设 `__PYVENV_LAUNCHER__`，`sys.prefix` 和 site-packages 仍是这个虚拟环境的；uv 的 bin 文件夹里的 `python.exe`（`uv python install --default` 放到 PATH 上的那个）换成它指向的解释器。指向的解释器不在了（比如 uv 卸掉了那个版本），卡片上写出是哪个文件、为什么；装一个 python.org 的，或者 `uv python install` 重装一下就行，不用重启 Win顺（没找到时几秒后会再找）。
- **超时 / 没有响应。** 一次查询的预算是 `timeoutMs`（常驻 1500、一次性 3000，最大 10000）；慢的工作先发 `query/partial` 或 `winshun/progress`，大头放后台线程。起进程本身约 15 ms（Defender 的开销），Python 几十毫秒，PowerShell 几百毫秒——所以 PowerShell 用常驻。
- **常驻插件 print 了没反应。** 管道上 stdout 默认是块缓冲：每行后 flush（SDK 都做了；Python 还加了 `-u`）。
- **Enter 什么都不做。** 行有 `"valid": false`，或者命令没有 `actions` 而插件的 `action` 没回。有 `open` 的行由 Win顺 自己打开，不发 `action`。
- **想写文件。** 写 `WS_DATA_DIR`（`<id>.data`，卸载时问用户要不要一起删）；`strict` 沙箱的插件只能写那里；它的 `TEMP`／`TMP` 指向 `<id>.data\tmp`（0.21 起；用户自己的临时文件夹低完整性写不了，SQLite 这类要临时文件的库会报 “unable to open database file”）。C++ 插件别把 `dataDir`（UTF-8 的 `std::string`）直接交给 `std::filesystem::path(字符串)`、`std::ofstream(字符串)`、`fopen`：它们按系统的 ANSI 代码页读，中文目录会变成另一串字，`create_directories` 就在旁边（装在 Program Files 时就在 Program Files 里）建出一个乱码文件夹；用 SDK 的 `dataPath()` / `fsPath(字符串)`，或 `winshun::wide()` 配 W 函数。
- **图标不显示。** 只认 PNG / JPG / ICO，路径要在插件文件夹里；SVG 不支持。
- **关键字被占。** 和设置里"网页搜索"的关键字或别的插件撞了，用户设的赢，卡片上写明；改一个或让用户改。
- **插件目录能被改吗。** `normal` 插件就是以你的身份运行，你能改的它都能改——这是开发者模式"改了脚本自动重载"的前提。要防插件改自己，用 `strict`。

### 搜索框占位文字

清单声明 `"searchPlaceholder": true`，需常驻、`start: "eager"`、`idleExitSec: 0`。启用多个时使用目录列表里的第一个。宿主在唤出和刷新时异步请求 `placeholder`，参数只有 `opened`（是否新唤出）和 `locale`，不传搜索词。返回 `{"text":"…","refreshMs":60000}`，单行纯文本，最多 512 个 UTF-16 单元。空值、超长或请求失败恢复默认。可省略刷新间隔，正值限于 1000–60000 毫秒，隐藏时停止。先返回本地内容，网络请求放后台。示例见 [一言](../src/yiyan-plugin/package/README.md)。

### 网页搜索宿主能力

`webSearch: true` 为官方 `winshun.web` 保留：不声明 `runtime`，`commands` 为空，网站来自插件设置。宿主提供通用网址解析、结果渲染和懒加载编辑器；停用或缺少插件时不提供结果、不占用关键词、不请求建议。旧版官方零代码清单在内存中兼容为这一能力，不重写用户文件。插件包构建时将 `minWinShun` 设为当前主程序版本。

## C++ 异步查询

C++ SDK 提供 `queryAsync(const Query&, std::function<void(Json)>)`，默认同步调用 `queryResult`。异步实现应在协议线程快照设置和语言，每个请求恰好回复一次，并处理 `cancel(queryId)`。在 `shuttingDown()` 和派生类析构函数中取消并等待工作线程退出。请求尚未结束时，工作线程可用 `partial()` 推送结果。线上协议保持兼容。

## 付费插件与赞赏接入

插件库支持社区插件声明自愿赞赏（`sponsor`）或外部正规平台付费授权（`freemium` / `paid`，永久买断、按年付费或两者可选），Win顺 不经手资金、不内嵌第三方静态收款码，也不在下载前拦付费墙：

- **先试后买**：`.wsplugin` 照常托管在公开 GitHub Release（继续走 CNB 国内镜像、SHA256 校验和常规更新），提供可体验的免费基础功能或明确试用期。
- **激活码存储与购买跳转**：在 `plugin.json` 中声明一个 `password` 型设置项（如 `licenseKey`），由 Win顺 加密保存在 Windows 凭据管理器里（不写 INI、不进备份）；搭配常驻插件的 `winshun/status` 状态按钮返回 `openUrl("https://…")` 打开作者的正规商品页，用户购码后粘贴即可激活。支付成功页可提供 `winshun://settings/plugin/<插件ID>` 链接，让用户复制激活码后一键跳回对应插件卡片（`winshun://` 仅负责跳转，不传密钥、不改设置，保障安全）。
- **常见正规支付接口选型**：Win顺 不绑定特定收款平台，作者按主体和受众自选即可——国内个人开发者可用爱发电、面包多（支持微信/支付宝、Webhook 与自动发码）；有营业执照/个体户可直连支付宝或微信支付配合自建发码服务；面向全球（兼顾国内买家）可选 Creem、Lemon Squeezy、Paddle、Polar 等 MoR 平台（代处理全球税务并自带或便于对接激活码 API）或 Stripe Checkout、Gumroad。不要使用挂机监听个人收款码的灰产免签渠道。
- **永久买断建议离线验签**：使用 Ed25519 公钥在插件本地校验作者签发的激活码（附带邮箱/授权类型/可选到期时间），确保断网或作者服务器停运后，买断用户依然可永久使用。
- **插件库条目**：在 `WinShun-plugins` 条目中填写 `pricing`（`model`、`billing`、`price`、`trial`、`url`、`sponsor`），含付费插件须设 `minWinShun >= 0.99.41`；未审核原生付费插件如需闭源，须显式标 `"closedSource": true` 且仍须在公开 GitHub 仓库托管 Release 与 Issues。详见插件库的 [CONTRIBUTING.md](https://github.com/LingCore/WinShun-plugins/blob/main/CONTRIBUTING.md)。
