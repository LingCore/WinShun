<p align="center">
  <img src="docs/images/icon.png" width="128" height="128" alt="Win顺 app icon">
</p>

<h1 align="center">Win顺 · WinShun</h1>

<p align="center">
  <b>双击 Ctrl，搜遍整台电脑</b><br>
  免费开源的 Windows 文件搜索和快速启动器<br>
  <sub>Press Ctrl twice, search your whole PC — a free, open-source file search and launcher for Windows</sub>
</p>

<p align="center">
  <a href="https://github.com/LingCore/WinShun/releases/latest"><img src="https://img.shields.io/github/v/release/LingCore/WinShun?label=%E4%B8%8B%E8%BD%BD%20Download" alt="Download"></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-0078D4" alt="Windows 10 | 11">
  <img src="https://img.shields.io/badge/x64-64--bit-blue" alt="x64">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-green" alt="MIT"></a>
  <a href="https://linux.do"><img src="https://img.shields.io/badge/LINUX%20DO-%E7%A4%BE%E5%8C%BA%20Community-1f1f1f" alt="LINUX DO 社区"></a>
  <a href="https://deepwiki.com/LingCore/WinShun"><img src="https://devin.ai/assets/askdeepwiki.png" alt="Ask DeepWiki" height="20"></a>
</p>

<a id="screenshots"></a>

<p align="center">
  <a href="https://lcstp.com/projects/winshun#downloads"><b>⬇️ 国内下载</b></a> ·
  <a href="https://cnb.cool/lcstp/WinShun/-/releases"><b>CNB 镜像</b></a> ·
  <a href="https://github.com/LingCore/WinShun/releases/latest"><b>GitHub 下载 Download</b></a> ·
  <a href="docs/使用说明.md">📖 使用说明</a> ·
  <a href="docs/截图.md">🖼️ 截图 Screenshots</a> ·
  <a href="https://github.com/LingCore/WinShun-plugins">🧩 插件库 Plugins</a> ·
  <a href="#english">🌐 English</a>
</p>

<p align="center">
  <img src="https://raw.githubusercontent.com/LingCore/WinShun/51d1a60cf02b30509206116878c3d2e375b33e6d/docs/images/cover.jpg" width="640" alt="Win顺 WinShun：让你的电脑更好用，13 合 1，双击 Ctrl 全搞定，免费开源 / a free Windows search launcher, thirteen tools in one, press Ctrl twice">
</p>

---

<a id="中文"></a>

## 中文

### Win顺 是什么

连按两下 `Ctrl`，屏幕上弹出一个搜索框，边打字边出结果，按 `Enter` 打开。文件、文件里的字、应用、系统设置、剪贴板历史，都在这一个框里找。

- ⚡ **快**：直接读 NTFS 主文件表建索引，三百多万个文件几秒建好，搜一次只要几毫秒；新建、改名、删除马上搜得到。不用装 Everything。
- 🀄 **懂中文**：拼音全拼、首字母都能搜，`ndbg` 就能找到“年度报告”；打错同音字也找得到。
- 🔒 **免费、不上传**：MIT 开源，不要账号，索引和历史只存在你的电脑上。界面可选简体中文、繁體中文、英语和俄语。

### 三步上手

1. 到[官网下载页](https://lcstp.com/projects/winshun#downloads)（国内加速线路）、[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases)（腾讯云，国内快）或 [GitHub Releases](https://github.com/LingCore/WinShun/releases/latest) 下载 `WinShun-版本号-x64-setup.exe`，双击安装。Windows 提示“已保护你的电脑”时，点 **更多信息 → 仍要运行**（还没有代码签名证书）。
2. 第一次启动有两页简单设置：内容索引、剪贴板历史、截图要不要开，用哪个键打开 Win顺。选好点 **开始使用**；不想选就点 **稍后设置**，以后在设置里随时改。
3. 连按两下 `Ctrl`，打字，按 `Enter` 打开。再按两下 `Ctrl` 或按 `Esc` 关掉。不知道还能做什么，打 `帮助` 或 `帮助 关键词`（如 `帮助 预览`、`怎么改快捷键`），也能直接搜到对应功能和插件库里的功能。

完成首次引导后，开机自启只在托盘运行。想手动静默启动，用 `WinShun.exe --background`。

不想安装，或者用 Scoop、WinGet 管理软件？见下面的[下载安装](#下载安装)。

### 能做什么

多台显示器可以各用各的缩放比例。搜索框、剪贴板和右键菜单会按所在屏幕的比例显示。

| | 功能 | 一句话说明 |
|:-:|---|---|
| 🔍 | [搜文件](docs/使用说明.md#搜文件) | 按名字、拼音、首字母找；本机磁盘、U 盘、NAS 和共享文件夹、WSL 都能搜 |
| 📄 | [搜文件里的字](docs/使用说明.md#搜文件里的文字) | 搜 Word、Excel、PPT、PDF、OFD、WPS、RTF、epub 电子书、文本和代码，显示命中的行。每份 Excel 工作簿最多搜索 64 MiB 提取文字。表格预览按列对齐，智能固定表头，支持连表头一起无损复制。正则搜索也能高亮单元格中匹配的文字。可按扩展名选择要索引的文档格式，搜索时用 `*.docx`、`ext:py` 筛选 |
| 🗂️ | [搜索面板](docs/使用说明.md#搜索面板筛选和排序) | `Ctrl+E` 展开（`F11` 铺满工作区或还原，也可设为默认打开搜索面板或全屏面板）：按类型、时间、大小、位置、名称筛选，搜正文时也能指定文件名包含哪些字，支持左右/上下分栏与专注预览，常用条件可存成一点就用的快捷筛选，按列排序，大图浏览 |
| 👀 | [预览](docs/使用说明.md#按空格预览文件) | 在资源管理器、Directory Opus、桌面和标准“打开/另存为”对话框里选中文件按**空格**，不打开就能看图片、文档、Markdown（带左侧标题目录与代码块语法高亮）、文件夹目录树（本地目录先显示最多 6 张图片缩略图）、PDF（内置逐页渲染，带左侧缩略图与右侧滑块，不用另装阅读器）、`.bin` 等二进制文件的只读十六进制布局（读前 256 KB 且不锁文件，其他二进制文件也可一键切换）、视频和压缩包里的图片、PDF、文本及代码，听音乐和录音，还能固定在旁边当预览窗格。音视频预览记住音量和静音状态，音量调到零后点喇叭就能恢复声音。Excel 和 WPS 文件可切到**表格**复制单元格、行或列。WPS 表格预览组件未注册且没有可用的备用组件时，自动显示内置表格。PPT 用 Office 或 WPS 显示原排版，打开和移动预览窗时省去多余的重排。组件缺失时会提示修复，能提取文字时先显示文字。搜索框里按 `Alt+P`，拖动或放大预览窗时，重叠部分显示在搜索框前面 |
| 🚀 | [应用和系统设置](docs/使用说明.md#打开应用和系统设置) | 开始菜单里的应用和约 1200 个设置页，`vsc`、`网卡` 都能找到；便携软件也能添加，应用可起别名。开启“应用”标签，从“全部”按 `Shift+Tab` 就能只搜应用、切换窗口 |
| 📋 | [剪贴板历史](docs/使用说明.md#剪贴板历史) ¹ | 代替 `Win+V`，保存文字、图片和文件，支持拖动归组、分组查找、按类型筛选、长文本和图片文字的拼音搜索、悬停预览、隐藏搜索框时单按 `1`–`9` 快贴、单条全局或面板字母快捷键、特殊粘贴与自定义面板快捷键。禁用粘贴时可逐字输入；能从 CopyQ、Ditto 搬过来 |
| 📂 | [“打开”“另存为”对话框](docs/使用说明.md#打开另存为对话框) | 对话框旁多一个搜索框，在文件列表里直接打字就搜，支持预览确认文件（`Alt+P` / 中键 / 空框按空格）；`Ctrl+G` 转到文件管理器正开着的文件夹，也支持 Tessoa 0.33.1 及以上版本接管的对话框。选文件时若地址栏超时，会停止跳转，等窗口恢复后可重新选择 |
| 🖱️ | [在资源管理器里](docs/使用说明.md#在资源管理器里) | 双击空白处弹出常用文件夹，可一层层走进子文件夹；在文件列表里直接打字就搜，在“当前文件夹优先”模式下输入完整的收藏文件夹关键词可直接打开 |
| ⭐ | [收藏夹](docs/使用说明.md#收藏夹) | 给文件、文件夹和应用设关键词，或用文件夹菜单快捷键直接打开收藏。点搜索框的星标（`Alt+B`）可添加或管理收藏，点列头按名称、日期、类型、大小排好。还能自定义命令（也可放进文件的右键菜单）、收藏快捷键和插件的功能 |
| 🔎 | [任务栏搜索框](docs/使用说明.md#任务栏搜索框) ² | 在 Windows 10 / 11 任务栏上放一个 Win顺 的搜索框 |
| 🤖 | [AI 助手和命令行](docs/使用说明.md#给-ai-助手用mcp) ² | 让 Claude、Cursor 等 AI 搜你的文件（默认只读）；终端里用 `ws` 命令搜 |
| 🎨 | [外观和备份](docs/使用说明.md#外观设置和备份) | 四种界面风格（含液态玻璃），自选字体与界面大小；设置自动备份，换电脑一键迁移，几台电脑的设置和收藏可以自动同步，也可以用云备份插件传到 WebDAV 或 GitHub 私有仓库 |

¹ 在第一次启动的引导里选，或以后在设置里打开。　² 默认关着，用的话在设置里打开。

每个功能的截图见 **[截图](docs/截图.md)**，详细用法见 **[使用说明](docs/使用说明.md)**。

### 插件

有些插件随 Win顺 装好，其余的要用时到 **设置 › 插件 › 插件库** 里装上（支持按“只看官方”“只看免费”和分类筛选，社区插件的赞赏或外部授权信息透明标注）。要把已安装的插件及其模型和数据移到其他盘，打开 **设置 › 常规 › 插件存储位置**。

| 插件 | 怎么用 | 从哪来 |
|---|---|---|
| 小工具 | `= 1+2*3` 计算（只打 `=` 列出算过的账），`12 inch to cm` 换算，`#ff8800` 颜色，还有时间戳、UUID、Base64、哈希 | 随包 |
| 结束进程 | `kill 进程名` | 随包 |
| [系统开关](docs/使用说明.md#系统开关) | 深色模式、蓝牙、WLAN、音量等一键切换：`关蓝牙`、`静音`、`音量 30`、`保持唤醒 1小时`；还有 `关机`、`重启`、`锁屏`（关机、重启要先确认，可单独关掉） | 随包，默认关 |
| [截图与录屏](docs/使用说明.md#截图) | 截图（HDR 屏幕自动按 BT.2390 色调映射输出 SDR 并可选同步保存 `.jxr`）、从“识别文字”菜单直接复制文字（`Shift+C`）、`Ctrl` + 单击二维码旁的按钮打开网页、标注（文字和序号可选字号）、打码、聚光灯、横向和竖向长截图（控制条和预览随选区所在屏幕缩放，点“编辑”后拖动图片边缘裁剪）、拼图（滚轮浏览、拖动缩略图排序）、贴图（按 `E` 后拖边裁剪、放大超屏后支持中键拖动或 `Shift`+拖动二维平移、可设双击选整行、拖选文字后可复制或加高亮、下划线、波浪线，分组、可视化截图与贴图历史总览与图中文字搜索、删除单条记录、可屏蔽文字或仅找回历史贴图）、识别结果和译文可选段复制，原位截图翻译（本机识字，沿用翻译插件的服务，支持流式返回的在线和本地模型可边译边看，遇到限流自动减速，工具条跟随界面语言，可拖选部分译文后右键复制）、自动保存、另存为时预览文件大小并调节 JPEG 和 WebP 画质、拖动选区内的空心圆调整截图圆角（默认直角）、设置默认圆角、窄屏自适应标注栏、录屏和 GIF、演示白板。首次截图或打开白板时跳过隐藏标题栏的字体查找，2K/4K 大截图截完即拷减少粘贴等待，取不到画面时给出提示并可立即重试 | 随安装包附带，插件库更新 |
| [图片文字搜索](docs/使用说明.md#图片文字搜索) | 搜图片和扫描件里的字，或 `ocr 关键词` | 插件库 |
| [按意思找](docs/使用说明.md#ai-与模型) | `? 去年报销的规定`，不记得原词也能按意思找到文档 | 插件库 |
| [翻译](docs/使用说明.md#ai-与模型) | `tr 句子` 翻译、`dict 单词` 离线英汉/中日词典、`aidict 单词` AI 释义；直接粘贴外文句子或单词（无本地匹配时）自动推荐翻译或查词入口，剪贴板历史文本条目也可右键直接“翻译”；支持智谱 GLM 等免费模型、百度翻译 / DeepL / 微软机器翻译和本地离线模型，截图翻译也用它 | 插件库 |
| [本地模型](docs/使用说明.md#ai-与模型) | 在这台电脑上跑 AI 模型，内容不出本机：翻译、AI 释义、按意思找选它就能离线用，也能在浏览器里和它对话、给别的软件当接口；`llm` 看状态 | 插件库 |
| [时钟与日历](docs/使用说明.md#时钟与日历) | 自定义 Windows 11 原生任务栏时钟（支持 `{n}` 手动换行、居中对齐与竖向任务栏自动折行），短暂异常时自动重试，隐藏时钟悬浮提示，查看农历、节气和调休，记录生日、纪念日和倒数日，到点弹出不抢焦点的置顶提醒卡片（支持稍后提醒、勿扰暂缓与重启保留） | 插件库 |
| [一言](docs/使用说明.md#一言) | 空搜索框显示日期、时间或短句。可导入 TXT 句库，按自定间隔顺序或随机轮换 | 插件库 |
| [网页搜索](docs/使用说明.md#网页搜索) | `baidu 天气`、`zhihu 显卡` | 插件库 |
| 浏览器书签 | `bm 关键词`，搜 Chrome、Edge 的书签，拼音也行；打开开关后 `bh 关键词` 搜浏览历史 | 插件库 |
| 局域网传输 | `传`，和开着 [LocalSend](https://localsend.org) 的手机、电脑互传文件 | 插件库 |
| [剪贴板同步](src/sync-plugin/package/README.md) | 在自己的几台 Windows 电脑和 Mac（[Mac顺](https://github.com/LingCore/MacShun)）之间同步剪贴板：文字、图片直接粘贴，文件点通知接收或稍后在 `同步 收件箱` 里接收，也可开启小文件自动接收。点剪贴板顶部同步图标或输入 `同步`，找不到设备时可复制本机地址从另一台连接。点通知核对 6 位数字，按 Enter 同意。端到端加密，无需账号 | 插件库 |
| 休息提醒 | 定时提醒休息，`休息` 看还有多久 | 插件库 |
| [鼠标手势](src/gestures-plugin/package/README.md) | 按住右键（或中键、侧键，支持鼠标/键盘组合手势）画一下：打开程序并切到前台、后退、关窗口、切标签页；选中文字再画或按快捷键：复制、搜索、翻译，也可以用划词工具条的“搜索或打开”直接访问选中的网址；画圈、屏幕角落、屏幕边、贴边滚轮调音量亮度、右键+滚轮、按程序/程序分组设置，关机重启先倒数；`手势` 暂停 | 插件库 |
| 缩写展开 | 在任何地方打 `cmd` 再按空格就换成 `command`，缩写和内容自己设，紧接着按退格撤回；`缩写` 列出、暂停 | 插件库 |
| [两步验证码](src/otp-plugin/package/README.md) | `otp github` 列出登录要的 6 位验证码和剩余秒数，回车复制，不进剪贴板历史；能从 Bitwarden、2FAS、Aegis、谷歌验证器等导入，密钥加密存在本机，不联网 | 插件库 |
| [桌面盒子](src/deskbox-plugin/package/README.md) | 原生桌面模式按 Windows 设置显示回收站和此电脑等盒外图标。拖入分类盒移动真实文件，Ctrl 拖入复制。多选拖入或粘贴时，如果开始前已有文件找不到，整批都不会移动或复制。可预览收纳，也能把收纳位置改到其他本地磁盘，旧文件留在原处。支持把任意盒子拖到另一盒子标题栏或右键合并为多标签页。左右拖动标签可排序，悬停可看全名，窄窗可用下拉菜单或滚轮切页。移动或缩放盒子时，按住 Shift 无缝贴齐，按住 Alt 自由摆放。底部标题条展开时会自动上移，再卷起回到原位。贴边自动收起胶囊可在设置里分别调节悬停展开和离开收起的毫秒延迟（点击或拖文件上去始终立刻展开）。盒子平时留在程序后面，速览时切回其他程序会自动收起。按 Win+D 显示桌面时可操作盒子，切换缩放时临时调整布局。空闲后保留可见图标。双击或回车默认在盒内浏览子文件夹，可在「显示与备份」改用文件管理器。滚动停止后再高亮鼠标所在项。双击、回车和右键「打开」启动的程序不受盒子内存限制。选中一个文件按空格预览，搜索时空格照常输入。可把单份布局备份移到回收站。盒内支持 F2 就地重命名、多选拖放和手动排序，映射真实文件夹、可按修改时间筛选文件和文件夹的智能盒子与随手记、`Win+Alt+Space` 速览置顶与盒内拼音筛选、`Win+Alt+P` 隐私遮蔽、预览与一键撤销桌面整理，不注入资源管理器 | 插件库 |
| 资源管理器标签页 | 新开的资源管理器窗口并成标签页，`Ctrl+Shift+T` 找回刚关掉的标签页，还能在下次登录后打开上次的标签页（Windows 11 22H2 起） | 插件库 |
| 窗口置顶 | `Win+Ctrl+T` 让当前窗口一直显示在其他窗口上面，再按一次取消；打 `置顶` 从打开的窗口里挑一个 | 插件库 |
| [窗内定位](src/window-find-plugin/package/README.md) | 经典列表/树控件里直接打拼音定位条目，或按 `Win+Alt+F` 拼音搜索任意活动窗口的按钮、标签页、列表项与开关，实时高亮框选 | 插件库 |
| [压缩包搜索](src/archive-plugin/package/README.md) | 按文件名找 zip、7z、rar、tar.gz 等压缩包里的文件：直接搜，或打 `zip 名字` 只看压缩包里的；后台只读文件列表，不解压 | 插件库 |
| [云备份](docs/使用说明.md#外观设置和备份) | 设置自动备份到 WebDAV（坚果云、NAS）或 GitHub 私有仓库，`cloud` 立即备份；云端的备份可选内容恢复、存到本机或删除 | 插件库 |
| 开发工具 | `json` 格式化、压缩、转义剪贴板里的 JSON，`Enter` 打开树形窗口查看、搜索键名和值；直接粘贴 JSON 也认 | 插件库 |
| [模型预览](src/modelview-plugin/package/README.md) | 打开 FBX、OBJ 模型，旋转、平移、缩放着看；在搜索结果里右键选“预览模型”，也可以在窗口里打开开关，让双击直接打开；`模型` 开窗 | 插件库 |
| [设计文件预览增强](src/design-plugin/package/README.md) | 预览 CorelDRAW（`.cdr`）文件自带的画布图，能看到保存在图里的页外素材，支持缩放，无需安装 CorelDRAW | 插件库 |
| [媒体预览增强](src/media-plugin/package/README.md) | 为空格预览补充独立进程 FFmpeg 解码器：自动接管系统播不了的索尼 H.265 10-bit 4:2:2 + LPCM MP4、MKV/MOV/MXF/ProRes 及高精度 WAV，关窗即释放全部内存 | 插件库 |
| [语音与麦克风](src/mic-feedback-plugin/package/README.md) | 集纯本地麦克风波形检测（不录音、不联网）与全局语音输入/语音控制 Win顺 于一体；支持离线多模型（含 Vulkan GPU 加速）与云端识别、个人热词多音字纠偏、可选 AI 润色与语音历史 | 插件库 |

想自己写插件：零代码的 `plugin.json`、任意语言的脚本都行，附 Python / PowerShell / C++ SDK，并支持零依赖的主程序原生界面（`hostUi`），见 [插件文档](docs/plugins.md)。

交给 AI 助手：`npx skills add LingCore/WinShun` 给 Claude Code、Codex、Cursor 这类助手装上 Win顺 的 Skill，一共三个：`winshun`（用 `ws` 命令搜文件、装插件）、`winshun-plugin-dev`（写插件）、`winshun-dev`（改 Win顺 本身）。装插件也可以让它来：`ws plugin search 翻译`、`ws plugin install winshun.translate`，要你点头的地方（插件要的权限等）Win顺 会弹窗问你，见 [命令行 ws](docs/使用说明.md#命令行-ws)。

### 常用按键

| 按键 | 作用 |
|---|---|
| 双击 `Ctrl` | 打开 / 关闭搜索框。可改成双击 `Alt`、`Shift`，或录制 `Alt+Space` 等组合键，也可直接录制 `Copilot` 键（`Win+Shift+F23`） |
| `Enter` | 打开 |
| `Ctrl+Enter` | 打开所在文件夹并选中结果，可在「设置 › 结果列表 › 操作习惯」另设备用键 |
| `Ctrl+Shift+Enter` | 以管理员身份运行 |
| `Ctrl+1`～`Ctrl+9` | 打开第几项 |
| `Tab` | 切换范围：全部 / 文件 / 内容（打开了“应用”标签时还有应用） |
| `Ctrl+E` | 展开成搜索面板 |
| `Alt+P` | 预览 |
| `空格`（在资源管理器、桌面里） | 预览选中的文件，再按一次关闭 |
| `Ctrl+S` | 排序：最匹配 / 最新 / 最早 |
| `Ctrl+C` / `Ctrl+Shift+C` | 复制文件 / 复制路径 |
| `Ctrl+G`（对话框内，默认） | 转到文件管理器正开着的文件夹，可在 **设置 › 系统整合 › 对话框** 改键 |
| `Ctrl+,` | 打开设置 |

全部按键见 [快捷键总表](docs/使用说明.md#快捷键总表)。

### 搜索小技巧

| 这样打 | 意思 |
|---|---|
| `报告 2024` | 名字里同时有“报告”和“2024”，顺序不限 |
| `ndbg`、`niandubaogao` | 拼音首字母、全拼。多音字也能搜，如 `yh` 找到“年度银行账单明细” |
| `cafe`、`strasse`、`abc3` | 找到 `Café`、`Straße`、`ＡＢＣ３`，反过来也行。加引号可保留拼写区别 |
| `步骤1`、`步骤10` | 分别找到 `步骤①`、`步骤⑩`。圈号按完整数字匹配，搜 `1` 不会把 `⑩` 算进去 |
| `H2O`、`m2` | 找到 `H₂O`、`m²`。直接输入上下标时保留两者的区别 |
| `图书馆`、`圖書館` | 在「设置 › 结果列表 › 显示与预览」开启「简繁体互认」后，名称可以互搜 |
| `がいど`、`ガイド`、`ｶﾞｲﾄﾞ` | 平假名、片假名、半角片假名互认，保留浊音、半浊音和大小假名的区别 |
| `"年度 报告"` | 引号里的当成一个整体 |
| `!草稿` | 不要名字里有“草稿”的 |
| `.pdf`、`.tar.gz` | 按“最匹配”排序时，优先列出以该后缀结尾的文件 |
| `*.pdf`、`ext:pdf,docx` | 按扩展名找 |
| `^über`、`.pdf$` | 限定名字开头或结尾，忽略大小写，如 `^über` 匹配 `Überblick.pdf` |
| `报告 \| 总结` | 有“报告”或有“总结” |
| `项目\readme` | 在名字含“项目”的文件夹里找 readme |
| `D:\My Files\` | 直接进到这个文件夹，列出里面的东西 |
| `>ipconfig /all`、`>regedit` | 运行命令，和 `Win+R`、命令提示符一样；只打 `>` 列出运行过的 |
| `size:>10mb`、`dm:7d` | 大于 10 MB、7 天内改过 |

想让脚本操作当前窗口？在那个窗口里双击 Ctrl，搜到脚本后按回车。Win顺 会在启动前尝试把焦点还给原窗口，方便脚本处理编辑器里的文字或资源管理器里选中的文件。[查看适用范围](docs/使用说明.md#运行命令代替-winr-和命令提示符)

点搜索框底栏的圆形 i 按钮，选择“搜索语法”，可以点选例子直接填入搜索框。更多写法见 [搜索语法](docs/使用说明.md#搜索语法)。

在 **设置 › 结果列表 › 显示与预览 › 键盘提示** 里可以隐藏 i 按钮和按键提示。底栏没有其他内容时会自动收起。

### 下载安装

到[官网下载页](https://lcstp.com/projects/winshun#downloads)（走国内加速线路）、[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases)（腾讯云，国内快）或 [GitHub Releases](https://github.com/LingCore/WinShun/releases/latest)（三处是同一份文件）下载。系统要求：Windows 10 或 11，64 位。

| 下载哪个 | 适合谁 |
|---|---|
| **安装版** `WinShun-版本号-x64-setup.exe` | 大多数人。选“为所有用户安装”（管理员账户默认就是它，一个人用的电脑也一样）：带索引服务，最快；“只为我安装”给没有管理员权限的账户，只索引你选的文件夹 |
| **便携版** `WinShun-版本号-x64-portable.zip` | 不想安装。解压后运行 `WinShun.exe`，设置和索引都在旁边的 `data` 文件夹，可以整个带走；不要了就在设置 › 常规里点“清理并退出”，再删文件夹 |
| **离线安装版** `WinShun-版本号-x64-offline-setup.exe` | 没网的电脑（内网）。自带增强文字识别组件，和除“本地模型”和“媒体预览增强”外的官方插件：插件库连不上时，设置 › 插件 › 插件库就列出安装包自带的这一份 |
| **Scoop** | 不用克隆源码仓库，直接运行 `scoop install https://raw.githubusercontent.com/LingCore/WinShun/main/bucket/winshun.json` |
| **WinGet** | `winget install LingCore.WinShun` |

**更新**：右键托盘图标选“检查更新”可重新查询最新版，不必逐版安装。有新版本时托盘图标和搜索框底部会标出来（想弹通知可在设置里打开），点“下载并安装”，Win顺 自己下载、核对 SHA-256 后装好并重新打开，设置和索引都保留。替换程序文件时，快捷键会短暂失效，Win顺 重新启动后就能用。卸载在 Windows 的“设置 → 应用”里。

<details>
<summary><b>安装细节</b>：便携版、Scoop、WinGet、增强文字识别、AI 工具连着时升级</summary>

AI 工具（Claude Code、Cursor 等）正连着 Win顺 时，安装程序会先问一声：现在装，它会断开，装好后在它里面重新连接 Win顺 或重启它；也可以等它用完再装。

不想安装的话，下载 `WinShun-版本号-x64-portable.zip`，解压到任意文件夹，运行里面的 `WinShun.exe` 就行。设置、记录、剪贴板历史和索引都存在它旁边的 `data` 文件夹里，整个文件夹可以拷到 U 盘或别的电脑；第一次启动时，这台电脑上原来的设置和数据（`%APPDATA%\WinShun`、`%LOCALAPPDATA%\WinShun`）会复制过来，原处的不动。升级时把新版解压到同一个位置覆盖，`data` 留着。删掉 `data` 文件夹（先退出 Win顺），就和安装版一样存在原来的地方。

上表的 [Scoop](https://scoop.sh) 命令直接读取清单，以后更新也从同一网址读取。已经通过 `winshun` bucket 安装的，保留它就能照常更新。

如果访问不了 `raw.githubusercontent.com`，可以用下面两行安装。添加 bucket 时会克隆整个 Win顺 仓库。

```powershell
scoop bucket add winshun https://github.com/LingCore/WinShun
scoop install winshun
```

装的就是上面的便携版（设置和索引存在 Scoop 的 `persist\winshun\data` 里），开始菜单里有 “WinShun”，终端里直接能用 `ws`。更新：Win顺 弹出更新提醒时点“用 Scoop 更新”（会打开一个窗口运行 `scoop update`，完成后自动重新打开），或自己运行 `scoop update winshun`。卸载用 `scoop uninstall winshun`，会先取消开机自启、右键菜单等 Win顺 登记的项目，设置和索引保留；加 `-p` 才连同数据一起删除。Scoop 不会装索引服务，需要索引整个磁盘时到 **设置 › 搜索范围 › 磁盘 › 索引方式** 里开启。

用 [WinGet](https://learn.microsoft.com/windows/package-manager/) 的话一条命令：

```powershell
winget install LingCore.WinShun
```

装的是**离线安装版**（自带增强文字识别），按“为所有用户安装”装进 `C:\Program Files\WinShun`，带索引服务，Windows 问一次管理员权限。包在 [microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs/tree/master/manifests/l/LingCore/WinShun)：新版本发布后才有对应的更新提交，审核合并后才上架，所以常常比 Releases 晚一两天，`winget show LingCore.WinShun` 里的版本就是能装到的版本。更新用 `winget upgrade LingCore.WinShun`；托盘里的“下载并安装”照常能用，装完就是最新版，这时 WinGet 记的版本比实际装的旧，`winget upgrade` 要等包追上才有动作（不会把更新的版本装回去）。卸载用 `winget uninstall LingCore.WinShun`，运行的就是“设置 → 应用”里那个卸载程序。

标准安装版和便携版按需安装增强文字识别：到 **设置 › 剪贴板 › 记录 › 增强文字识别** 下载约 12 MB 的组件，也可以选择本地组件包。安装后剪贴板和截图共用，离线识别，不需要重启。旧版已有的识别文件继续使用。“识别其他语言”下载的模型会保留在本机，切回时校验通过就能离线使用。无网络的电脑可选 `WinShun-版本号-x64-offline-setup.exe`，自带完整识别组件；或把 Release 中的 `WinShun-ocr-*.zip` 拷过去从本地安装。截图识别尚未安装时会保留原图，安装后继续识别。公式识别的模型（约 115 MB）也按需下载：在 **设置 › 剪贴板 › 记录 › 公式识别模型** 或第一次按 `Shift+F` 打开的窗口里下载，同样离线识别。 程序更新、插件库和增强识别的 GitHub 文件默认优先通过两个加速镜像下载，连接失败或文件校验不符会自动换源，最后尝试官方原站。

</details>

<details>
<summary><b>管理员权限</b>：平时不用；哪些情况会受影响</summary>

- **平时不用**：Win顺 以普通权限运行。安装版带一个很小的“Win顺 索引服务”，由它读 NTFS 主文件表（MFT）和 USN 变更日志，所以照样几秒建好索引、实时跟上改动。安装时要管理员同意一次，之后登录和打开都不弹 UAC。
- **能看到哪些文件**：和 Everything 一样，索引里有整块盘的文件名，包括这台电脑上其他用户的；没有权限的文件照样打不开。
- **便携版**：默认一个个文件夹走一遍来建索引，第一次慢一些，之后实时跟上改动。在设置 → 搜索范围 → 磁盘 → 索引方式里可以装上索引服务，或以管理员身份重新启动。便携版装索引服务时，会把服务程序复制一份放进 `%ProgramFiles%\WinShun Service`，只有管理员能改，普通程序没法把它换掉；以前装过的，设置里会提醒并有“修复”按钮。
- **没有管理员权限（“只为我安装”）**：安装时选“只为我安装”，不装索引服务，也不用管理员同意。这时 Win顺 只索引你选的文件夹（设置 › 搜索范围 › 文件夹 里改，默认是桌面、文档、下载、图片这些常用位置），可以从资源管理器把文件夹直接拖进去；改动实时跟上，每天再整个核对一遍（也可以改成每小时、每 4 小时或只在启动时）。输入的文件夹不在索引范围里时，搜索框会提示，点“这次也搜它”只搜这一次，点“加入索引”就长期收录。内容搜索照样能用，只是慢一些。
- **管理员直读**：管理员账户可以在设置 → 搜索范围 → 磁盘 → 索引方式里选“管理员直读”，像旧版一样整个程序以管理员身份运行、直接读盘。
- **以管理员身份运行的程序**：Windows 不让普通权限的程序往它们里面打字。往这样的窗口里粘贴时，装了索引服务的由服务替你按一次粘贴键（设置 › 剪贴板 › “粘贴到以管理员身份运行的程序”，默认开启）；没有索引服务或关掉这一项时，Win顺 只复制，提示你按 `Ctrl+V`。它们的“打开”“另存为”对话框旁也有搜索框：装了索引服务的安装版能像别的对话框一样直接转到选中的文件夹，`Ctrl+G` 也管用；便携版和“只为我安装”的版本只能复制选中的路径，要你自己粘贴到路径框里。
- **它们在最前面时双击 Ctrl 没反应**：Windows 也不把发给它们的按键交给普通权限的程序，所以没装索引服务时，这种窗口在最前面，双击 Ctrl（Alt、Shift）没反应；带 Ctrl、Alt、Shift 或 Win 的组合键（比如 `Alt+Space`）照样能用。装了索引服务就没有这个问题（服务的助手听得到），Win顺 自己以管理员身份运行（管理员直读）时也没有。这种程序第一次在最前面停一会儿时，Win顺 会弹一次通知说明：设了组合键就提醒你改按它；便携版（含 Scoop 装的）能装索引服务时，点通知直接到 设置 › 搜索范围 › 磁盘 › 索引方式，在下面一行装上。每个程序只说一次，最多说 3 个，一次运行只说一次。
- **打开的东西是普通权限**：从 Win顺 打开的文件和应用都以普通权限运行，只有 `Ctrl+Shift+Enter` 才以管理员身份运行。常用管理员身份开的程序（比如终端），可以在 **设置 › 结果列表 › 操作习惯** 里打开“记住以管理员身份运行”（默认关闭）：这样运行过一次后，之后按 `Enter` 也以管理员身份运行，这一行会标出“管理员”；右键选“以普通权限运行”改回。
- **在文件夹里开命令行**，输入 `cmd`，按 `Enter` 普通运行，按 `Ctrl+Shift+Enter` 以管理员身份运行。普通启动时，Win顺 会展开 PATH 里的 `%JAVA_HOME%\bin` 这类路径。

</details>

### 最近更新

**0.99.40**

- **时钟与日历 1.5.0**：日程提醒升级为屏幕右下角不抢焦点的置顶提醒卡片，支持「知道了」逐条/全部确认、「10 分钟后」「1 小时后」稍后提醒、点击条目直达对应日期，以及全屏/演示/勿扰自动暂缓与重启保留；同时修复在当前选中日期添加或编辑提醒后列表不刷新的问题。
- **搜索框宽度恢复**：修复仅拉宽过资源管理器直接打字小框时，设置页「恢复默认宽度」按钮置灰无法重置的问题，现在点击后会同时恢复主搜索框与文件夹直打小框的默认宽度。

详见 [0.99.40 发布说明](docs/release-notes/v0.99.40.md)。

**0.99.39**

- **压缩包内预览**（#925）。在资源管理器进入 ZIP，选中图片、PDF、文本或代码按空格。也可以对压缩包按空格，点清单里的文件查看，返回时保留原位置。
- **设计文件预览增强 1.0.0**。安装插件后，按空格查看 CorelDRAW 文件自带的画布图。保存时包含的页外素材也能看到。
- **时钟与日历 1.4.1** 在任务栏暂时不可用时自动重试。打开或另存为窗口的地址栏超时后，Win顺 会停止跳转，保留文件名框里的内容。

详见 [0.99.39 发布说明](docs/release-notes/v0.99.39.md)。

**0.99.38**

- **搜索框智能内容推荐与剪贴板右键直翻**：直接输入或粘贴英文单词、外语句子、Base64 字符串或 `otpauth://` 链接，无本地匹配时自动推荐翻译、查词、解码或添加两步验证码入口（不提前扣额度）；剪贴板历史文本条目右键可直接「翻译」（配套 **翻译 2.17.0**、**两步验证码 1.1.0**）。
- **OFD 正文搜索、对话框按程序记目录与收藏圆盘「最近」**：新增隔离进程 OFD 发票/公文正文提取、索引与空格预览（**按意思找 1.3.11** 同步支持）；文件对话框可选按程序记住上次本地目录；收藏圆盘「收藏」旁新增「最近」芯片展开最近文件夹。
- **官方插件更新与稳定性修复**（#875、#927、#930、#932）：**时钟与日历 1.4.0** 新增任务栏时钟居中对齐并修复重启资源管理器后自动重连；**截图与录屏 1.13.1** 支持录屏回退 CPU NV12、编辑窗默认裁剪提示、文本框内 `F4`/`Alt+D` 及晾衣绳原地更新高亮；**鼠标手势 2.15.0** 支持 `{process_path}`/`{process_dir}`；修复漏收 Caps Lock 松开导致空格预览失效、文件夹/对话框“搜索前缀+空格”、对话框文件名框回退竞态、剪贴板置顶空窗、部署版 `QT_PLUGIN_PATH` 冲突及首次右键缺失托盘子菜单。

详见 [0.99.38 发布说明](docs/release-notes/v0.99.38.md)。

**0.99.37**

- **截图与录屏 1.13.0**（#921、#922、#928）：统一可视化「截图与贴图历史」窗口，支持按类型筛选与 `Ctrl+F` 搜索截图内文字；HDR 截屏/录屏升级 ITU-R BT.2390 色调映射；贴图放大超屏后支持中键拖动或 `Shift`+拖动自由二维平移。
- **功能发现、应用面板与插件库**：搜索框支持「帮助 <词>」直查功能/设置/插件库，设置搜索兜底匹配未装插件；应用面板新增拼音 A–Z 索引栏、收藏分组与重排；插件库新增「只看官方」筛选开关。
- **音视频预览与官方插件更新**：音视频预览记住上次音量和静音状态（#923）；**时钟与日历 1.3.0** 支持 `{n}` 手动换行并修复竖向/单行任务栏时钟截断与经典任务栏提示（#929、#927）；**桌面盒子 1.16.0** 支持自定义贴边胶囊展开/收起延迟并修复重命名误收起；修复 `Server/srvsvc` 异常下的快捷方式创建卡顿、卡死对话框跳转及插件原生界面纵向拉伸问题（**一言 1.1.1**）。

详见 [0.99.37 发布说明](docs/release-notes/v0.99.37.md)。以往版本见 [Releases](https://github.com/LingCore/WinShun/releases)。



### 常见问题

<details>
<summary><b>和 Everything、Listary 有什么区别？</b></summary>

Win顺 自己建索引，不用装 Everything。文件名、拼音、应用和文件内容在一个框里搜，针对中文做了优化。对话框里有和 Listary 一样的 `Ctrl+G` 和搜索框，但不嵌进资源管理器窗口。

</details>

<details>
<summary><b>双击 Ctrl 和别的软件冲突？</b></summary>

Listary、PowerToys 的“查找鼠标”默认也用双击 Ctrl，关掉其中一边就行，或者让 Win顺 改用双击 Alt 或 Shift、只认左边或右边的键（设置 › 快捷键 › 打开 Win顺 › 双击哪个键、用哪一边；输入法用 Shift 切换中英文的，双击 Shift 会切换两次，最后回到原来的状态）。也可以在 Win顺 里改用别的组合键。游戏独占全屏，或远程控制等软件隐藏并限制鼠标时，Win顺 默认忽略双击 Ctrl，避免误触。需要在这类窗口里呼出搜索框，可在“设置 › 快捷键”关闭“玩游戏时不响应双击 Ctrl”。

</details>

<details>
<summary><b>AutoHotkey 改的键在 Win顺 里不起作用？</b></summary>

选了“管理员直读”时，Win顺 以管理员身份运行，Windows 不让普通权限的程序拦截发给它的按键。换回别的索引方式，或用 AutoHotkey 的 UI Access 模式、以管理员身份运行脚本。

</details>

<details>
<summary><b>占多少内存？索引和数据能放到其他盘吗？</b></summary>

- **内存**：用着的时候主要是文件索引，每 100 万个文件约 30 MB；三百万个文件的电脑上，搜索时整个程序约 150～230 MB。关掉搜索框约 20 秒后，Win顺 把用不着的内存还给系统，任务管理器里降到几十 MB（留着的是下次呼出要用的那部分）；系统内存已用到 70% 以上、可用内存又不到 4 GB 时，下次呼出和搜索要用的那部分先留着（还回去马上被别的程序占走，下次搜索要从硬盘一点点读回来，会卡几秒），其余照常归还。想看内存花在哪、闲着时为什么没降下来，打开 **设置 › 运行状况**。
- **想腾出 C 盘空间**，先看 **设置 › 常规** 里的 **索引位置** 和 **插件存储位置**，两处都能查看占用大小，分别移到其他内置硬盘。
- **数据文件夹** 里的搜索记录、剪贴板历史和日志不会跟着移动。安装版不能单独更改这个位置。想把这些也放在 D 盘，可以退出 Win顺，把便携版解压到 D 盘并从那里启动。首次启动会复制原有设置和历史，旧数据仍留在 C 盘。

</details>

<details>
<summary><b>资源管理器能按空格预览，酷呆桌面上没反应？</b></summary>

在酷呆桌面 2 的 **高级设置** 勾选 **使用系统原生菜单**，再重启酷呆桌面。关闭这项时，Win顺 可能读不到选中的图标。

</details>

<details>
<summary><b>索引很慢，或者出了问题？</b></summary>

内容索引反复合并失败时，先导出诊断，别急着清空索引。旧索引里同一份内容重复编号的问题会在合并时处理。写盘告警统计的是整个进程的写入量，不能直接当成索引增加的大小。

到 **设置 › 常规 › 诊断日志** 点“导出诊断日志”（文档预览失败时也可在预览底栏直接点“导出诊断”），把打开的文件夹里的 `WinShun-diagnostics.zip` 发到 GitHub Issues 或论坛。诊断包记的是版本、系统、磁盘、索引进度和错误、闪退时停在程序的哪个位置、文档预览组件的注册概况和失败错误码、空格预览最近一次上报的跳过原因或监听恢复情况，以及界面显示、字体和剪贴板按键转发的状态、已装插件的版本和插件日志末尾（字显示不对时先导出再重启），不含设置、剪贴板内容、搜索历史和文档正文。

</details>

<details>
<summary><b>收费吗？会上传数据吗？</b></summary>

完全免费，MIT 开源。不会上传你的文件和索引，索引和历史只存在本机（`%LOCALAPPDATA%\WinShun`）。只在这些时候联网：

- **检查新版本**：连接 lcstp.com，只发送系统版本和安装方式，不带个人信息（可以关）。
- **匿名统计**：每天最多一次告诉 lcstp.com 这台电脑在用 Win顺，用来统计用户数。只发送电脑标识的单向哈希（不能还原，也对不上作者的其他软件）、版本号和 Windows 版本（设置 › 常规 › 发送匿名统计，可以关）。打开“拾穗计划”页时从 lcstp.com 取各个作品的用户数。
- **下载更新**：你点“下载并安装”后，经第三方镜像或 GitHub 下载安装包，并用 SHA-256 校验。
- **网站图标**：第一次显示某个网页搜索或书签时，取一次那个网站的图标。
- **插件库**：打开设置里的“插件库”页、点“刷新”或安装插件时，取列表和插件；开着“自动检查更新”或“自动更新插件”时检查已装插件有没有新版：每小时问一次列表变了没有（没变时只回几百字节），变了、每天、Win顺 升级后和更新 Win顺 时取列表（两个都关就不查）。从旧版升级时，以前开着、现在不再随 Win顺 自带的插件（截图与录屏、翻译等）也从插件库取一次。
- **识别模型**：你选择下载时（图片文字识别的增强模型、公式识别模型），从 GitHub、ModelScope 或 Hugging Face（先走国内镜像）下载，并用 SHA-256 校验；图片只在本机识别，不上传。
- **搜索建议**：在网站关键词后打字时，把这些字发给那个网站取搜索建议（不打关键词时一个字也不发，可以关）。
- **你自己选的服务**：“按意思找”插件选了云服务时，把文档的文字发给你选的服务商；用“翻译”插件时，把要翻译的句子发给你填的翻译服务。

</details>

更多问题见 [使用说明 · 常见问题](docs/使用说明.md#常见问题)。

### 反馈

- **故障与需求**：通过 [故障反馈](https://github.com/LingCore/WinShun/issues/new?template=1-bug-report.yml) 或 [功能建议](https://github.com/LingCore/WinShun/issues/new?template=2-feature-request.yml) 提交，便于跟踪处理。提交前请先搜索 [已有 Issues](https://github.com/LingCore/WinShun/issues)。
- **使用问题**：到 [使用问答](https://github.com/LingCore/WinShun/discussions/categories/q-a) 提问。
- **交流与分享**：在 [交流区](https://github.com/LingCore/WinShun/discussions/categories/general) 分享经验，在 [插件与作品分享区](https://github.com/LingCore/WinShun/discussions/categories/show-and-tell) 展示插件、配置和作品。

### 从源码编译

<details>
<summary>需要 Visual Studio 2022、Qt 6.8 或更新版本、CMake 和 Ninja</summary>

需要 Visual Studio 2022（“使用 C++ 的桌面开发”）、Qt 6.8 或更新版本（推荐 6.12，MSVC 2022 64 位套件）、CMake 3.25+ 和 Ninja。

只想编译、不需要完整历史时，用 `git clone --filter=blob:none https://github.com/LingCore/WinShun.git`，历史里的截图等旧文件用到时才下载，克隆小很多。

```powershell
./scripts/build.ps1                                # 编译（不跑测试）
./scripts/build.ps1 -Tests 'tst_capture'           # 编译 + 只跑指定的单元测试
./scripts/build.ps1 -QtDir C:\Qt\6.12.0\msvc2022_64 # 指定 Qt（默认用 QTDIR 或 C:\Qt 下最新的版本）
./scripts/build.ps1 -Deploy                        # 生成可分发的文件夹 dist\WinShun
./scripts/release.ps1                              # 打包安装程序和 SHA256SUMS.txt（需要 Inno Setup 6.5+）；加 -Publish 发布到 GitHub
```

也可以用 Qt Creator 或 VS Code（CMake Tools）打开，预设见 `CMakePresets.json`。项目约定和各部分的入口见 [AGENTS.md](AGENTS.md)，踩过的坑见 [docs/pitfalls.md](docs/pitfalls.md)。

用 AI 助手改代码：在克隆下来的仓库里运行 `npx skills add LingCore/WinShun --skill winshun-dev`，它会先读到怎么编译、只跑哪些测试、界面规范和常见的坑（就是 [skills/winshun-dev](skills/winshun-dev/SKILL.md) 这份说明）。

</details>

---

<a id="english"></a>

## English

### What is WinShun

WinShun (Win顺, "Windows made smooth"): press `Ctrl` twice and a search box pops up, with results as you type; `Enter` opens one. Files, the text inside them, apps, Windows settings and your clipboard history are all found from this one box.

- ⚡ **Fast**: it reads the NTFS master file table directly, so three million files are indexed in seconds and a search takes milliseconds; new, renamed and deleted files show up at once. No Everything install needed.
- 🀄 **Made for Chinese too**: full pinyin and initials work (`ndbg` finds 年度报告), even a mistyped homophone.
- 🔒 **Free and private**: MIT-licensed, no account; the index and history stay on your PC. The interface is available in English, Simplified Chinese, Traditional Chinese and Russian.

### Get started

1. Download `WinShun-<version>-x64-setup.exe` from the [Releases page](https://github.com/LingCore/WinShun/releases/latest) (or, faster from mainland China, the [official site](https://lcstp.com/projects/winshun#downloads) or the [CNB mirror](https://cnb.cool/lcstp/WinShun/-/releases)) and run it. If Windows says “Windows protected your PC”, click **More info → Run anyway**: the app is not code-signed yet.
2. The first start shows two short setup pages: the content index, clipboard history, screenshots, and the key that opens WinShun. Choose **Get started**, or **Set up later** and change anything in the settings whenever you like.
3. Press `Ctrl` twice, type, press `Enter`. `Ctrl` twice again or `Esc` closes it. Wondering what else it does? Type `help` for Features, or `help <topic>` (e.g. `help preview`, `how to hotkey`) to search features, settings, and library plugins directly.

With **Start with Windows** on, WinShun stays in the system tray at sign-in after the first setup. To start it quietly yourself, run `WinShun.exe --background`.

No installer, or Scoop and WinGet? See [Download and install](#download-and-install).

### What it does

The search box, clipboard and context menus follow the display scaling of the monitor where they open.

| | Feature | In one line |
|:-:|---|---|
| 🔍 | [File search](docs/features.en.md#file-search) | By name, pinyin or initials; local drives, USB drives, NAS and network shares, WSL |
| 📄 | [Text inside files](docs/features.en.md#full-text-search) | Search Word, Excel, PowerPoint, PDF, OFD, WPS, RTF, EPUB, text and code. Search up to 64 MiB of extracted text per Excel workbook. Results show matching lines and highlight regular expression matches in table cells. Table previews align columns and support smart sticky headers and lossless TSV copy. Choose which document formats to index by extension. Filter a search with `*.docx` or `ext:py` |
| 🗂️ | [Search panel](docs/features.en.md#file-search) | `Ctrl+E` expands it (`F11` fills the work area or restores the panel, and either size can be the default): filter by kind, date, size, folder and name (including words in a filename during content search), right/bottom split and focus preview, quick filters, sort by column, large icons |
| 👀 | [Preview](docs/features.en.md#in-file-explorer) | Select a file in File Explorer, Directory Opus, on the desktop, or in a standard Open / Save dialog and press **Space** to see pictures, folder trees with up to six local image thumbnails, documents, PDFs (built-in page renderer with left page thumbnails and a right scrollbar, no reader needed), read-only hex dumps for `.bin` and other binary files (first 256 KB without locking the file, with one-click Hex/Info switching), videos and images, PDFs, text and code inside archives, or hear music and recordings, without opening them, and pin it beside the folder as a preview pane; `Alt+P` in the search box. Media previews remember volume and mute across restarts, and clicking the speaker restores sound after lowering volume to zero. Switch to **Table** to copy cells, rows or columns in Excel and WPS spreadsheets. If the WPS preview handler is unregistered and no other handler works, the grid opens automatically. Office or WPS renders presentations. WinShun skips redundant layout changes when opening or moving the preview. If the handler is missing, WinShun shows repair instructions and any text it can extract. A preview dragged or resized over the search box stays in front |
| 🚀 | [Apps and settings](docs/features.en.md#apps-and-settings) | Find Start menu apps, portable programs, shortcuts, and about 1,200 Windows settings pages. Give apps aliases or enable the Apps tab and press `Shift+Tab` from All to search apps only or switch windows |
| 📋 | [Clipboard history](docs/features.en.md#clipboard-history) ¹ | Replaces `Win+V` with text, pictures and files, drag-to-group, group search, type filters, pinyin search in long entries and text from pictures, hover previews, bare `1`–`9` quick paste when the search box is hidden, global shortcuts or panel-only letters for saved entries, Paste special and customizable panel shortcuts. Type text one character at a time where paste is blocked. Imports from CopyQ and Ditto |
| 📂 | [Open / Save dialogs](docs/features.en.md#open-and-save-dialogs) | A search bar beside the dialog, and typing in its file list searches; `Ctrl+G` jumps to the folder open in your file manager. This also works in Tessoa's replacement dialogs (0.33.1+). If the address bar times out, select the file again once the dialog responds |
| 🖱️ | [In File Explorer](docs/features.en.md#in-file-explorer) | Double-click empty space for your folders and the folders inside them; type in a file list to search. With the current folder first, type a favorite folder’s full keyword and press `Enter` to open it |
| ⭐ | [Favorites](docs/features.en.md#favorites) | Open files, folders and apps by keyword or from the folder menu with a global shortcut. Use the star menu (`Alt+B`) to add or manage favorites. Sort favorites by name, date, type or size. Add your own commands (also available when you right-click files), key combinations and plugin actions |
| 🔎 | [Taskbar search box](docs/features.en.md#taskbar-search-box) ² | A WinShun search box on the Windows 10 / 11 taskbar |
| 🤖 | [AI assistants and the command line](docs/features.en.md#ai-assistants-mcp) ² | Let Claude, Cursor and others search your files (read-only by default); `ws` searches from a terminal |
| 🎨 | [Looks and backup](docs/features.en.md#looks-and-settings) | Four interface styles (including Liquid Glass), your font and interface size; settings backups and migration, settings and favorites kept the same across computers, to WebDAV or a private GitHub repository with the Cloud Backup plugin |

¹ Chosen during the first-start setup, or turned on later in the settings.　² Off by default; turn it on in the settings.

Every feature in detail: **[docs/features.en.md](docs/features.en.md)**. Screenshots: **[docs/截图.md](docs/截图.md)**.

### Plugins

Some plugins come with WinShun; the rest are installed when you want them from **Settings › Plugins › Plugin library** (filterable by **Official only**, **Free only**, and category, with transparent pricing and sponsor links for community plugins). Move installed plugins along with their downloaded models and data to another drive under **Settings › General › Plugin storage**.

| Plugin | How | Where from |
|---|---|---|
| Tools | `= 1+2*3` calculator (`=` alone lists past sums), `12 inch to cm`, `#ff8800` colors, timestamps, UUID, Base64, hashes | Bundled |
| Kill | `kill process` | Bundled |
| System switches | Dark mode, Bluetooth, WLAN, volume and more in one step: `bluetooth off`, `mute`, `volume 30`, `awake 1h`; also `shutdown`, `restart` and `lock` (shut down and restart ask first; can be turned off alone) | Bundled, off by default |
| [Screenshot and recording](docs/features.en.md#screenshots-and-recording) | Capture (perceptual BT.2390 HDR→SDR tone mapping on HDR displays, plus optional `.jxr`), copy text from the Read text menu (`Shift+C`), Ctrl-click the button beside a QR code to open its web link, mark up (choose a font size for text and numbers), redact, spotlight, horizontal and vertical scrolling screenshots (controls and preview scale to the selected monitor, click Edit and drag an edge to crop), collages with scrollable thumbnails and drag sorting, pins with in-place cropping, line and range selection, highlighting, straight and wavy underlines, groups and unified visual screenshot & pin history with in-window text search, copying selected text from OCR results and translations, in-place translation with local OCR and the Translate plugin (progressive previews for streaming online and local models, automatic backoff on rate limits, localized toolbar and drag selection to copy part of a translation), auto-save, preview file size and adjust JPEG or WebP quality in Save As, round the image by dragging an inner corner handle or set a default radius, annotation controls that fit narrow screens, MP4 and GIF recording, presenter and whiteboard. The first capture or whiteboard skips a font scan, 2K/4K captures copy without waiting for PNG encoding, and empty frames can be retried immediately | Comes with the setup; updated from the plugin library |
| Image text search | Search the words in pictures and scans, or `ocr words` | Plugin library |
| Search by meaning | `? last year's expense rules` | Plugin library |
| Translate | `tr sentence` to translate, `dict word`, `dict 银行` and `dict ねこ` for offline English, Chinese and Japanese dictionaries, `aidict word` for AI explanations; pasting foreign sentences or English words with no local match suggests Translate or Dictionary on Enter, and clipboard history text entries also offer right-click Translate; supports free models such as Zhipu GLM, Baidu / DeepL / Microsoft machine translation, and local offline models; screenshot translation uses it too | Plugin library |
| Local models | Runs an AI model on this PC: Translate and Search by meaning work offline with it and nothing leaves the computer; `llm` shows its state | Plugin library |
| [Clock and calendar](docs/features.en.md#clock-and-calendar) | Customize the native Windows 11 taskbar clock with automatic retries after temporary failures (tabular seconds, lunar/solar terms, optional center alignment, zero-flash tooltip suppression, Shift/middle-click Notification Center), native Mica/Acrylic calendar with quick year/month picker, direct lunar entry, milestones, and persistent non-focus-stealing reminder alert cards with snooze and Do Not Disturb deferral | Plugin library |
| [One line](docs/features.en.md#one-line) | Show a clock or quotes in the empty search box. Import TXT lists and cycle or shuffle at custom intervals | Plugin library |
| Web search | `baidu 天气`, `zhihu 显卡` | Plugin library |
| Browser bookmarks | `bm words` searches Chrome and Edge bookmarks, pinyin too; once turned on, `bh words` searches the browsing history | Plugin library |
| LAN transfer | `ls ` to send files to and from phones and PCs running [LocalSend](https://localsend.org) | Plugin library |
| [Clipboard sync](src/sync-plugin/package/README.md) | Copy on one of your Windows PCs or Macs ([Mac顺](https://github.com/LingCore/MacShun)), paste text and pictures on another. Click a notification to receive files, open `sync inbox` later or enable automatic receipt for small files. Use the clipboard sync icon or `sync` to find devices or copy this PC’s address. Click the pairing notification, compare six digits and press Enter to agree. End-to-end encrypted, no account | Plugin library |
| Break reminder | Reminds you to take breaks; `break` shows the time left | Plugin library |
| [Mouse gestures](src/gestures-plugin/package/README.md) | Hold the right button (or the middle or a side button, plus mouse/keyboard chords) and draw: open an app in the foreground, go back, close the window, switch tabs; select text, then draw or press a shortcut: copy, search, translate, or visit a selected web address with **Search or open** on the selection toolbar; circles, screen corners and edges, the wheel at an edge for volume or brightness, the wheel with the right button, rules per program or program group, a countdown before shutting down; `gestures` pauses them | Plugin library |
| Text expander | Type `cmd` and a space anywhere and it becomes `command`, with abbreviations of your own; Backspace right after takes it back; `expander` lists and pauses them | Plugin library |
| [Two-step codes](src/otp-plugin/package/README.md) | `otp github` lists the 6-digit sign-in code with the seconds left, Enter copies it, out of the clipboard histories; imports from Bitwarden, 2FAS, Aegis, Google Authenticator and others, the keys encrypted on this PC and never online | Plugin library |
| [Desktop Boxes](src/deskbox-plugin/package/README.md) | In native mode, Windows manages icons outside boxes. Organizing files respects your Recycle Bin and This PC settings. Drop files into category boxes to move them, hold Ctrl to copy, or preview moves first. If any selected file is missing before a drop or paste starts, the whole batch stays in place. Choose another local drive under Storage without moving existing files. Drag any box onto another header or right-click Merge Into to combine boxes into top tabs with a dropdown and wheel switching. Drag tabs to reorder and hover for full names. Hold Shift while moving or resizing to snap without a gap, or Alt to place freely. Near the bottom of the screen, boxes shift up to open and return when rolled up. Edge auto-dock capsules let you set separate hover-to-open and leave-to-close delays in milliseconds (clicking or dropping files always opens right away). Boxes stay behind apps unless you use Peek. Switching apps ends Peek. Boxes remain accessible with Win+D and adapt to display scaling. Visible icons stay loaded while idle. Double-click or press Enter to browse subfolders in the box. Switch to your file manager under **Display & Backups**. Hover highlights resume when scrolling stops. Double-click, press Enter or choose Open to launch apps outside the plugin’s memory limit. Press Space to preview a selected file or type spaces while filtering. Individual layout backups can be moved to the Recycle Bin. Includes F2 rename, multi-select, manual ordering, real-folder portals, smart boxes that filter files and folders by modification date, local Markdown notes, `Win+Alt+Space` Peek with pinyin filter, `Win+Alt+P` Privacy Shield, and dry-run auto-organize with one-click Undo (zero Explorer injection) | Plugin library |
| Explorer tabs | New File Explorer windows open as tabs, `Ctrl+Shift+T` brings back the tab just closed, and the tabs from last time come back after a logon (Windows 11 22H2 or newer) | Plugin library |
| Always on top | `Win+Ctrl+T` keeps the window in front above the others and takes it off again; `top` lists the open windows to pick one | Plugin library |
| [Find in window](src/window-find-plugin/package/README.md) | Type pinyin or keywords directly in classic list/tree controls to locate items, or press `Win+Alt+F` to search buttons, tabs, list items and switches across any active window with a live highlight ring | Plugin library |
| [Archive search](src/archive-plugin/package/README.md) | Finds files by name inside zip, 7z, rar, tar.gz and other archives: just search, or type `zip name` for archives only; only the lists of files are read, nothing is unpacked | Plugin library |
| [Cloud backup](docs/features.en.md#looks-and-settings) | Keeps the settings backup on a WebDAV server or in a private GitHub repository; `cloud` backs up; the cloud's backups restore with a choice of parts, save to this PC or are removed | Plugin library |
| Developer tools | `json` formats, minifies or escapes the JSON on the clipboard, `Enter` opens a tree to browse and search it; JSON pasted into the box works too | Plugin library |
| [Model preview](src/modelview-plugin/package/README.md) | Look at an FBX or OBJ model: turn, move and zoom it; right-click a result for Preview model, or turn on the switch in the window to have a double-click open it; `model` opens the window | Plugin library |
| [Design file previews](src/design-plugin/package/README.md) | Zoom the canvas image saved in a CorelDRAW (`.cdr`) file to see off-page artwork when included. No CorelDRAW installation required. | Plugin library |
| [Media preview](src/media-plugin/package/README.md) | Isolated FFmpeg (LGPL) fallback decoder for Space and `Alt+P` previews: takes over Sony H.265 10-bit 4:2:2 + LPCM MP4, MKV/MOV/AV1/ProRes and high-bit-depth WAV/FLAC when Windows cannot play them, exiting on close to free all memory | Plugin library |
| [Voice & Mic](src/mic-feedback-plugin/package/README.md) | Pure local microphone waveform monitor (no recording/network) plus global voice dictation and voice control for WinShun & Windows, with offline multi-model / Vulkan GPU ASR, cloud ASR, hotword homophone correction, optional AI polish, and voice history | Plugin library |

Write your own: a zero-code `plugin.json` or scripts in any language, with SDKs for Python, PowerShell and C++ plus zero-SDK host-rendered native UI (`hostUi`). See [docs/plugins.en.md](docs/plugins.en.md).

Hand it to an AI assistant: `npx skills add LingCore/WinShun` installs WinShun's skills for Claude Code, Codex, Cursor and the like. There are three: `winshun` (search files and install plugins with the `ws` command), `winshun-plugin-dev` (write a plugin) and `winshun-dev` (work on WinShun itself). It can install plugins too: `ws plugin search translate`, `ws plugin install winshun.translate`; where your yes is needed (the permissions a plugin asks for), WinShun asks you in its own window.

### Keys

| Key | Action |
|---|---|
| `Ctrl` twice | Open / close the search box (or Alt or Shift twice, or a shortcut such as `Alt+Space`). You can also record the `Copilot` key (`Win+Shift+F23`). |
| `Enter` | Open |
| `Ctrl+Enter` | Show in folder. Add a second shortcut under Settings › Result list › Behavior. |
| `Ctrl+Shift+Enter` | Run as administrator |
| `Ctrl+1`…`Ctrl+9` | Open the nth row |
| `Tab` | Switch scope: All / Files / Content (and Apps when its tab is on) |
| `Ctrl+E` | Expand to the search panel |
| `Alt+P` | Preview |
| `Space` (in File Explorer, on the desktop, or in Open / Save dialogs) | Preview the selected file; again to close |
| `Ctrl+S` | Sort: best match / newest / oldest |
| `Ctrl+C` / `Ctrl+Shift+C` | Copy the file / copy its path |
| `Ctrl+G` (default in file dialogs) | Go to the folder open in your file manager. Change the shortcut in **Settings › Integration › Dialogs** |
| `Ctrl+,` | Open the settings |

All keys: [docs/features.en.md](docs/features.en.md#keys).

### Search tips

| Type | Finds |
|---|---|
| `report 2024` | Names with both words, in any order |
| `ndbg`, `niandubaogao` | Pinyin initials or full pinyin. Alternate readings work too, so `yh` finds 年度银行账单明细 |
| `cafe`, `strasse`, `abc3` | Find `Café`, `Straße`, and `ＡＢＣ３` in either direction. Use quotes to keep spellings distinct |
| `Step1`, `Step10` | Find `Step①` and `Step⑩` respectively. A circled number matches as a unit, so `1` skips `⑩` |
| `H2O`, `m2` | Find `H₂O` and `m²`. Explicit superscripts and subscripts stay distinct |
| `图书馆`, `圖書館` | Turn on **Match Simplified and Traditional Chinese** in Settings to find either spelling in names |
| `がいど`, `ガイド`, `ｶﾞｲﾄﾞ` | Search across hiragana, katakana and half-width katakana. Voicing and small kana stay distinct |
| `"annual report"` | The exact phrase |
| `!draft` | Leaves out names with “draft” |
| `.pdf`, `.tar.gz` | Best match lists files ending in the typed suffix first |
| `*.pdf`, `ext:pdf,docx` | By extension |
| `^über`, `.pdf$` | Matches the start or end of a name regardless of case. Both find `Überblick.pdf` |
| `report \| summary` | Either word |
| `project\readme` | readme inside folders named project |
| `D:\My Files\` | Goes into that folder and lists it |
| `>ipconfig /all`, `>regedit` | Runs a command, as `Win+R` or a command prompt would; `>` alone lists those run before |
| `size:>10mb`, `dm:7d` | Over 10 MB, changed in the last 7 days |

To run a script on the current window, press Ctrl twice in that window, find the script and press Enter. WinShun tries to return focus before launch so the script can work with text in an editor or selected files in Explorer. [See how this works](docs/features.en.md#apps-and-settings).

Click the round i button at the bottom of the search box, choose *Search syntax* and click an example to insert it. See [Query syntax](docs/features.en.md#file-search) for more.

Hide the i button and key hints under **Settings › Result list › Display and preview › Keyboard hints**. The footer collapses when there's nothing else to show.

### Download and install

Get it from the [Releases page](https://github.com/LingCore/WinShun/releases/latest), or, faster from mainland China, from the [official site](https://lcstp.com/projects/winshun#downloads) or the [CNB mirror](https://cnb.cool/lcstp/WinShun/-/releases) (the same files). Requires Windows 10 or 11, 64-bit.

| Download | For |
|---|---|
| **Setup** `WinShun-<version>-x64-setup.exe` | Most people. Take “for all users” (the default for an administrator account, also on a computer only you use): it comes with the index service, the fastest; “for me only” is for accounts without administrator rights and indexes only the folders you choose |
| **Portable** `WinShun-<version>-x64-portable.zip` | No installer. Unzip and run `WinShun.exe`; settings and index live in the `data` folder beside it, so the whole folder can travel |
| **Offline setup** `WinShun-<version>-x64-offline-setup.exe` | PCs without internet (an intranet). Includes enhanced text recognition and the official plugins except Local models and Media preview: when the plugin library cannot be reached, Settings › Plugins › Plugin library lists the setup's own copy |
| **Scoop** | Install without cloning the repository using `scoop install https://raw.githubusercontent.com/LingCore/WinShun/main/bucket/winshun.json` |
| **WinGet** | `winget install LingCore.WinShun` |

**Updates**: Choose “Check for updates” from the tray menu to check again. You can go straight to the latest release. “Download and install” downloads it, checks its SHA-256, installs it and starts again, keeping your settings and index. Hotkeys pause while program files are replaced and work again when WinShun restarts. Uninstall from Windows Settings → Apps.

<details>
<summary><b>Install details</b>: portable copy, Scoop, WinGet, enhanced text recognition, upgrading while an AI tool is connected</summary>

If an AI tool (Claude Code, Cursor …) is connected to WinShun, Setup asks first: install now and reconnect WinShun in that tool (or restart it) afterwards, or install later.

To skip the installer, download `WinShun-<version>-x64-portable.zip`, unzip it anywhere and run `WinShun.exe` in it. Settings, history, clipboard and index are kept in the `data` folder beside it, so the whole folder can go on a USB stick or another PC; on the first start, what this PC already has (`%APPDATA%\WinShun`, `%LOCALAPPDATA%\WinShun`) is copied in, the originals left in place. To upgrade, unzip the newer one over it and keep `data`. Without the `data` folder (quit WinShun first), it keeps them where the installed copy does.

The [Scoop](https://scoop.sh) command in the table reads the manifest directly and uses the same URL for updates. If you installed from the `winshun` bucket, keep it for updates.

If you can’t reach `raw.githubusercontent.com`, use the two commands below. Adding the bucket clones the full WinShun repository.

```powershell
scoop bucket add winshun https://github.com/LingCore/WinShun
scoop install winshun
```

This installs the portable package (settings and index live in Scoop's `persist\winshun\data`), adds “WinShun” to the Start menu and puts `ws` on the PATH. To update, click “Update with Scoop” in WinShun's update reminder (it opens a window that runs `scoop update`, then starts WinShun again) or run `scoop update winshun` yourself. `scoop uninstall winshun` first takes back what WinShun registered (autostart, Explorer menus ...) and keeps your settings and index; add `-p` to delete the data too. Scoop does not install the index service; to index whole disks turn it on in **Settings › Search scope › Drives › Index access**.

With [WinGet](https://learn.microsoft.com/windows/package-manager/), one command does it:

```powershell
winget install LingCore.WinShun
```

This installs the **offline setup** (enhanced text recognition included) for all users into `C:\Program Files\WinShun`, index service and all, with one administrator prompt. The package is in [microsoft/winget-pkgs](https://github.com/microsoft/winget-pkgs/tree/master/manifests/l/LingCore/WinShun): a release reaches it only through a new submission that is reviewed before it goes live, so it often trails Releases by a day or two, and the version in `winget show LingCore.WinShun` is the one you get. Update with `winget upgrade LingCore.WinShun`; “Download and install” in the tray still works and takes WinShun to the newest release, after which WinGet's version lags the installed one and `winget upgrade` waits until the package catches up (it never moves you back to an older version). Uninstall with `winget uninstall LingCore.WinShun`, which runs the same setup as Settings → Apps.

Standard and portable packages install enhanced text recognition on demand. Open **Settings › Clipboard › Recording › Enhanced text recognition** to download about 12 MB, or install a local component archive. Clipboard and screenshots share it and work offline after installation, with no restart. Existing recognition files remain usable. Models downloaded under **Read other languages** are kept locally and verified before reuse, so you can switch back offline. For a PC without internet, choose `WinShun-<version>-x64-offline-setup.exe`, or copy the Release’s `WinShun-ocr-*.zip` and install it locally. Screenshot recognition keeps the original image and continues once the component is installed. Formula recognition's model (about 115 MB) is downloaded on demand too, in **Settings › Clipboard › Recording › Formula recognition model** or in the window `Shift+F` opens the first time, and reads offline as well. App updates, the plugin library and enhanced recognition prefer two download mirrors for public GitHub files, then the original source; failed connections and rejected files automatically try the next source.

</details>

<details>
<summary><b>Administrator rights</b>: not needed day to day; when they matter</summary>

- **Not needed day to day**: WinShun runs with your normal rights. The installed version comes with a small “WinShun Index Service” that reads the NTFS master file table (MFT) and change journal (USN) for it, so millions of files are still indexed in seconds and changes followed live. An administrator approves the install once; after that there is no UAC prompt at login or when you open it.
- **Which files you see**: as with Everything, the index holds the file names of whole drives, other users' on this PC included; files you have no rights to still won't open.
- **Portable version**: by default it walks the folders one by one, so the first index is slower; changes are followed live after that. Settings → Search scope → Drives → Index access can install the index service or restart it as administrator. When a portable copy installs the service, it puts a copy of the service program in `%ProgramFiles%\WinShun Service`, where only administrators can change it, so no ordinary program can swap it; an older registration gets a warning and a Repair button in the settings.
- **Without administrator rights (“for me only”)**: pick “for me only” in Setup: no index service, and no administrator needed. WinShun then indexes only the folders you choose (Settings › Search scope › Folders; the desktop, documents, downloads, pictures and the like to begin with), and you can drag folders in from File Explorer. Changes are followed live, and everything is checked again once a day (hourly, every 4 hours or only at start are options). When the folder you type is not indexed, the search box says so: “Search it this time” looks there once, “Add to the index” keeps it. Content search still works, only slower.
- **Direct as administrator**: on an administrator account, Settings → Search scope → Drives → Index access → “Direct (administrator)” runs the whole app as administrator and reads the drives itself, as earlier versions did.
- **Programs running as administrator**: Windows doesn't let normal-rights programs type into them. Pasting into such a window, the index service presses the paste keys for you where it is installed (Settings › Clipboard › "Paste into programs run as administrator", on by default); without the service, or with that turned off, WinShun only copies and tells you to press `Ctrl+V`. The search bar beside their Open / Save dialogs appears too: the installed WinShun with the index service jumps to the chosen folder just as in other dialogs, and `Ctrl+G` works there; a portable copy, or one installed for you only, can only copy the chosen path for you to paste into the path box yourself.
- **Double Ctrl does nothing while they are in front**: Windows doesn't give the keys typed into them to normal-rights programs either, so without the index service double Ctrl (Alt, Shift) does nothing while such a window is in front; a shortcut with Ctrl, Alt, Shift or Win (`Alt+Space`, say) still works. With the index service installed this doesn't happen (the service's helper hears the keys), nor when WinShun itself runs as administrator (Direct). The first time such a program stays in front for a moment, WinShun says why in one notification: it names your shortcut if you set one, and where a portable copy (Scoop's too) can install the index service, a click opens Settings › Search scope › Drives › Index access, with the install button just below. Each program is mentioned once, three at most, and one per run.
- **What you open is not elevated**: files and apps you open from WinShun run with your normal rights; only `Ctrl+Shift+Enter` runs one as administrator. For programs you mostly run as administrator (a terminal, say), turn on "Remember “Run as administrator”" in the settings (off by default): once run that way, the program runs as administrator on `Enter` from then on and its row says Admin; right-click it and choose "Run with normal rights" to change it back.
- **To open a command prompt in a folder**, type `cmd` and press `Enter` for normal rights or `Ctrl+Shift+Enter` for administrator rights. For normal launches, WinShun expands PATH entries such as `%JAVA_HOME%\bin`.

</details>

### What's new

**0.99.40**

- **Clock and calendar 1.5.0**: due reminders now open as a persistent, non-focus-stealing topmost alert card at the bottom-right corner with individual or bulk **Got it**, **10 min** / **1 hour** snooze, click-to-jump to that date, full-screen/Do Not Disturb deferral, and restart persistence; also fixes the reminder list not refreshing after adding or editing a reminder on the currently selected date.
- **Reset search box width**: fixes **Settings › Appearance › Search box width › Reset to default width** staying disabled when only the File Explorer typing box was widened; clicking it now resets both the main search box and the folder typing box.

See the [0.99.40 release notes](docs/release-notes/v0.99.40.md).

**0.99.39**

- **Preview files inside archives** (#925). Open a ZIP in File Explorer and press Space on an image, PDF, text file or source file. You can also press Space on the archive and click a file in the list. Going back restores your place.
- **Design file previews 1.0.0** shows the canvas image saved in a CorelDRAW drawing, including any off-page artwork in that image.
- **Clock and calendar 1.4.1** retries when the taskbar clock is temporarily unavailable. If the address bar times out in an Open or Save As dialog, WinShun stops the jump and leaves the file name alone.

See the [0.99.39 release notes](docs/release-notes/v0.99.39.md).

**0.99.38**

- **Smart command suggestions & clipboard Translate**: pasting or typing foreign sentences, English words, Base64 text, or `otpauth://` links suggests Translate, Dictionary, Base64 decode, or Two-step codes when no local match exists (without pre-spending API quota); clipboard text entries also offer right-click **Translate** (**Translate 2.17.0**, **Two-step codes 1.1.0**).
- **OFD text search, dialog folder memory & Drop pie Recent**: sandboxed OFD invoice/document full-text search, indexing and Space preview (**Search by meaning 1.3.11**); optional per-app last-folder memory for Open/Save dialogs; a **Recent** chip beside Favorite on the drag drop pie.
- **Plugin updates & reliability fixes** (#875, #927, #930, #932): **Clock and calendar 1.4.0** adds centered clock alignment and Explorer-restart reconnection; **Screenshot and recording 1.13.1** adds CPU NV12 recording fallback, default edge-crop hints, `F4`/`Alt+D` in text boxes, and clothesline update highlighting; **Mouse gestures 2.15.0** adds `{process_path}`/`{process_dir}`; fixes missed Caps Lock release stalling Space preview, folder/dialog prefix-space completion, dialog filename-box clear race, orphaned clipboard windows, inherited `QT_PLUGIN_PATH` startup crashes, and first-click tray submenu gaps.

See the [0.99.38 release notes](docs/release-notes/v0.99.38.md).

**0.99.37**

- **Screenshot and recording 1.13.0** (#921, #922, #928): unified visual Screenshot & Pin History window with type filters and `Ctrl+F` in-image text search; ITU-R BT.2390 perceptual HDR-to-SDR tone mapping; middle-drag and `Shift`+drag 2D panning on zoomed pins.
- **Feature discovery, Apps grid & Plugin library**: type `help <topic>` to search built-in features, settings and library plugins directly, with uninstalled plugin fallback in Settings search; Apps grid adds an A–Z / # quick-jump rail, favorite groups and drag/`Alt+←`/`→` reordering; Plugin library adds an **Official only** filter.
- **Media preview & plugin updates**: audio and video previews remember volume and mute across restarts (#923); **Clock and calendar 1.3.0** adds `{n}` manual line breaks and fixes vertical/single-line taskbar clock clipping (#929, #927); **Desktop Boxes 1.16.0** adds configurable edge capsule expand/collapse delays; fixes 40 s shortcut creation stalls under broken `Server/srvsvc`, hung file-dialog jumps and tall native plugin UI stretching (**One line 1.1.1**).

See the [0.99.37 release notes](docs/release-notes/v0.99.37.md). Earlier versions are on [Releases](https://github.com/LingCore/WinShun/releases).



### FAQ

<details>
<summary><b>How is it different from Everything or Listary?</b></summary>

WinShun builds its own index, so Everything is not needed. File names, pinyin, apps and file contents are searched from one box, tuned for Chinese. File dialogs get Listary's `Ctrl+G` and a search bar, but WinShun does not embed itself in Explorer windows.

</details>

<details>
<summary><b>Ctrl twice clashes with another program?</b></summary>

Listary and PowerToys' Find My Mouse use it too: turn it off on one side, let WinShun use Alt or Shift twice instead, or count only the left or the right key (Settings › Shortcuts › Open WinShun › Key to press twice / Which side), or give WinShun another shortcut. (An input method that switches language with Shift switches twice on a double Shift, so it ends where it began.) WinShun ignores double Ctrl by default in exclusive full-screen games and when an app such as a remote desktop client hides and confines the pointer. To use it there, turn off **Ignore Ctrl twice while gaming** in **Settings › Shortcuts**.

</details>

<details>
<summary><b>AutoHotkey remaps don't work in WinShun?</b></summary>

With “Direct (administrator)” chosen, WinShun runs as administrator, and Windows keeps normal-rights programs from intercepting keys sent to it. Pick another index access, or run the script with UI Access or as administrator.

</details>

<details>
<summary><b>How much memory does WinShun use? Can I keep the index and data on another drive?</b></summary>

- **Memory**: mostly the file index while in use, about 30 MB per million files; on a PC with three million files the whole app uses about 150–230 MB while searching. About 20 seconds after the search box closes, WinShun gives what it no longer needs back to Windows, and Task Manager shows a few dozen MB (what the next opening needs stays); while 70 % or more of the PC's memory is in use and less than 4 GB of it is left, what the next opening and search need stays (given back then, other programs take it at once and the next search reads it back from the disk for seconds), and the rest goes back as usual. **Settings › Health** shows where it goes, and why it stayed up at rest when it did.
- **To free up space on C**, check **Index location** and **Plugin storage** under **Settings › General**. Each shows how much space it uses and lets you move it to another internal drive.
- **Data folder** holds search history, clipboard history and logs. Neither move changes this folder, and the installed version has no separate setting for it. To keep this data on D, quit WinShun, unzip the portable version on D and run it from there. On first launch it copies your settings and history, leaving the originals on C.

</details>

<details>
<summary><b>Space works in File Explorer but not on a Coodesker desktop?</b></summary>

In Coodesker 2, enable **使用系统原生菜单** (use the system menu) under **高级设置** (advanced settings), then restart Coodesker. With this option off, WinShun may be unable to read the selected icon.

</details>

<details>
<summary><b>Indexing is slow, or something is wrong?</b></summary>

If content index merges keep failing, export diagnostics before clearing the index. Merging now handles copies assigned separate IDs by older versions. Disk write alerts count writes across the process, including data later replaced or removed.

Under **Settings › General › Diagnostic logs**, click “Export diagnostic logs” (or click “Export diagnostics” directly in a failed document preview bar) and attach the `WinShun-diagnostics.zip` from the folder that opens to a GitHub issue. It holds the version, system, disks, indexing progress and errors, where the program stopped if it crashed, registered document preview handlers and recent failure codes, the last reported reason for skipping a Space preview or restoring its listener, the installed plugins' versions and the tail of the plugin log, not your settings, clipboard, search history or document text.

</details>

<details>
<summary><b>Is it free? Does it collect data?</b></summary>

Free and MIT-licensed. Your files and index are never uploaded; the index and history stay on your PC (`%LOCALAPPDATA%\WinShun`). It goes online only:

- **to check for new versions** at lcstp.com, sending only the Windows version and the kind of install, nothing personal (you can turn it off);
- **for anonymous usage statistics**: at most once a day it tells lcstp.com that this PC uses WinShun, to count the users. It sends a one-way hash of the computer's ID (it cannot be reversed or matched with the author's other apps), the version and the Windows version (Settings › General › Send anonymous statistics; you can turn it off). The 拾穗计划 (Gleaning) page fetches each work's number of users from lcstp.com when it opens;
- **to download an update** when you click “Download and install”, through third-party mirrors or GitHub, checked against its SHA-256;
- **for site icons**: once, the first time a web search site or bookmark is shown;
- **for the plugin library**: when you open its page in the settings, press Refresh or install a plugin, and to check installed plugins for updates while Check for updates automatically or Update plugins automatically is on (with both off, no check): every hour it asks whether the list changed (a few hundred bytes when it has not), and fetches the list when it has, once a day, after WinShun was upgraded and when you update WinShun. After an upgrade, plugins you had on that no longer come with WinShun (Screenshot and recording, Translate and others) are fetched from it once;
- **for recognition models**: when you choose to download one (the larger text recognition models, formula recognition), from GitHub, ModelScope or Hugging Face (its mirror in China first), checked against its SHA-256; pictures are read on your PC and never uploaded;
- **for search suggestions**: what you type after a site keyword goes to that site (nothing is sent without a site keyword; you can turn this off);
- **for services you choose**: document text to the cloud service picked for Search by meaning, and sentences to the translation service entered in Translate.

</details>

### Feedback

- **Bugs and feature requests**: use the [bug report](https://github.com/LingCore/WinShun/issues/new?template=1-bug-report.yml) or [feature request](https://github.com/LingCore/WinShun/issues/new?template=2-feature-request.yml) form so they can be tracked. Please search [existing issues](https://github.com/LingCore/WinShun/issues) first.
- **Usage questions**: ask in [Q&A](https://github.com/LingCore/WinShun/discussions/categories/q-a).
- **Discussion and sharing**: exchange tips in [General](https://github.com/LingCore/WinShun/discussions/categories/general), or share plugins, configurations and projects in [Show and tell](https://github.com/LingCore/WinShun/discussions/categories/show-and-tell).

### Build from source

<details>
<summary>Needs Visual Studio 2022, Qt 6.8 or later, CMake and Ninja</summary>

Needs Visual Studio 2022 (Desktop development with C++), Qt 6.8 or later (6.12 recommended, MSVC 2022 64-bit kit), CMake 3.25+ and Ninja.

To build without the full history, clone with `git clone --filter=blob:none https://github.com/LingCore/WinShun.git`: old files such as past screenshots are fetched only when needed, so the clone is much smaller.

```powershell
./scripts/build.ps1                                # build (no tests)
./scripts/build.ps1 -Tests 'tst_capture'           # build and run only the named unit tests
./scripts/build.ps1 -QtDir C:\Qt\6.12.0\msvc2022_64 # pick a Qt kit (default: QTDIR or the newest under C:\Qt)
./scripts/build.ps1 -Deploy                        # make the distributable folder dist\WinShun
./scripts/release.ps1                              # package the installer and SHA256SUMS.txt (needs Inno Setup 6.5+); -Publish makes the GitHub release
```

The project's rules and where to start for each part (in Chinese) are in [AGENTS.md](AGENTS.md), the pitfalls in [docs/pitfalls.md](docs/pitfalls.md).

With an AI assistant: run `npx skills add LingCore/WinShun --skill winshun-dev` in your clone. It tells the assistant how to build, which tests to run, the UI rules and the usual pitfalls ([skills/winshun-dev](skills/winshun-dev/SKILL.md)).

</details>

---

## LINUX DO

本项目积极参与并认可 [LINUX DO 社区](https://linux.do)。

WinShun is proud to be part of the [LINUX DO community](https://linux.do).

## 感谢收录 · Thanks

感谢 [果核剥壳](https://www.ghxi.com/winshun.html) 收录 Win顺。

Thanks to [果核剥壳 (ghxi.com)](https://www.ghxi.com/winshun.html) for listing WinShun.

## 许可证 · License

Win顺 以 [MIT 许可证](LICENSE) 发布。Copyright © 2026 LingCore.

WinShun is released under the [MIT License](LICENSE). Copyright © 2026 LingCore.

随附的第三方内容按各自的许可使用，不在 MIT 许可范围内 · Bundled third-party content keeps its own license:

- 图标 · Icons — [Phosphor Icons](https://phosphoricons.com) 2.1.2（MIT），见 · see `third_party/phosphor/LICENSE`；安装后在 · installed in `licenses\`。
- `resources/fonts/` 阿里巴巴普惠体 3.0 · Alibaba PuHuiTi 3.0 — © Alibaba Group，按其免费商用授权随程序附带 · redistributed unmodified under its free commercial-use terms; only the full Regular font is shipped, with heavier UI weights synthesized by Qt. See `resources/fonts/LICENSE.txt`.
- 图片文字识别 · Text recognition — [ONNX Runtime](https://github.com/microsoft/onnxruntime)（MIT）和 · and [PaddleOCR](https://github.com/PaddlePaddle/PaddleOCR) 的 PP-OCRv6 模型 · models（Apache-2.0），见 · see `third_party/ppocr/LICENSE`；安装后在 · installed in `licenses\`。
- 二维码识别 · QR code reading — [zxing-cpp](https://github.com/zxing-cpp/zxing-cpp) 3.1.1（Apache-2.0），见 · see `third_party/zxing-cpp/LICENSE`；安装后在 · installed in `licenses\`。
- 保存 WebP 图片 · Saving WebP pictures — [libwebp](https://chromium.googlesource.com/webm/libwebp) 1.6.0（BSD），见 · see `third_party/libwebp/COPYING`；安装后在截图插件的 · installed in the screenshot plugin's `licenses\`。
- 公式显示 · Formula drawing — [MicroTeX](https://github.com/NanoMichael/MicroTeX)（MIT）和 · and Latin Modern Math 1.959 字体 · font（GUST Font License），见 · see `third_party/microtex/`；安装后在截图插件的 · installed in the screenshot plugin's `licenses\`。公式识别模型 · The formula recognition model — [Pix2Text MFR 1.5](https://huggingface.co/breezedeus/pix2text-mfr-1.5)（MIT）不随程序附带，用户点“下载模型”后才下载 · is not bundled; it is downloaded only when the user clicks Download model。
- 拼音读音数据 · Pinyin data — [pinyin-data](https://github.com/mozillazg/pinyin-data)，MIT，见 · see `tools/data/pinyin-data-LICENSE.txt`。常用字的读音以其中的《通用规范汉字字典》（2013）数据为准。
