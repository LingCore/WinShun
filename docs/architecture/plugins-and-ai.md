# 插件系统、AI 助手（MCP）与命令行架构

本文档说明 Win顺 当前插件运行时、官方插件生态、AI 助手（MCP）服务端与命令行工具 `ws` 的架构、进程与安全边界。插件清单字段与 JSON-RPC 协议规范见 [plugins.md](../plugins.md)，命令行规范见 [design-cli.md](../design-cli.md)。

## 1. 宿主与插件边界

### 核心能力与进程模型

文件搜索、内容搜索与剪贴板管理属于宿主核心（`WinShun.exe`）；截图与录屏、系统开关、网页搜索、图片文字搜索、语义搜索、开发工具、翻译、浏览器书签、局域网传输、剪贴板同步、云备份、休息提醒、鼠标手势、缩写展开、窗口置顶与资源管理器标签页均作为可选插件运行。文件夹菜单、文件对话框集成与拖放圆盘由宿主实现。剪贴板在原生 Start/Search 上叠加显示时，可使用独立 UIAccess 显示子进程（`WinShun.exe --clipboard-display`），历史库、监听与插件调用仍在普通主进程。

插件遵循“三层形态、一份协议”，且**绝不将插件代码载入 `WinShun.exe` 主进程**：

- **零代码插件**：无 `runtime`，在宿主进程内由 `ZeroCode` 或宿主能力标记（如 `winshun.web` 的 `webSearch: true`）直接求值。
- **一次性进程插件（`runtime.mode = once`）**：每次查询拉起独立进程，经 `WS_*` 环境变量传参、从 stdout 读结果。
- **常驻进程插件（`runtime.mode = resident`）**：经 stdio 承载按行 JSON-RPC 2.0 长连接，支持流式结果（`query/partial`）、动作执行与反向工具调用（`winshun/*`）。

### 沙箱与隔离机制

宿主统一由无 Qt、静态 CRT 的托管进程 `WinShunPluginHost.exe`（runner）派生并隔离插件：

- **令牌降权与继承控制**：普通权限宿主以 `CreateProcessW` 启 runner；管理员宿主优先取资源管理器非提权令牌（硬检查 `TokenIsElevated == 0` 且完整性低于高），异常时回退自身令牌经 `CreateRestrictedToken` 降至中完整性再 `CreateProcessAsUserW`。
- **作业与进程缓解**：runner 挂在 `KILL_ON_JOB_CLOSE` 主作业中随宿主退出，自身不加缓解策略（便携版放在网络共享上时，进程内插件的 DLL 照常加载）。每个插件以 `CREATE_SUSPENDED` + `STARTUPINFOEX`（仅继承三个标准句柄）启动，挂入嵌套作业后再恢复：作业随宿主结束，内存上限受清单 `memoryMB` 约束。普通插件仅此而已，权限只是声明（和 Everything、PowerToys Run、Flow Launcher 一样，装插件即信任它）。`strict` 沙箱另加低完整性令牌、缓解策略（扩展点禁用、镜像加载规则；不启 `PROHIBIT_DYNAMIC_CODE` 以兼容解释器 JIT；有 `ui` 的保留传统输入法扩展点）和按权限的作业限制：未声明 `processes` 强制 `ActiveProcessLimit = 1`；未声明剪贴板权限施加剪贴板 UI 限制；未声明 `ui` 施加桌面等 UI 限制。启动被拒（错误 5）时 runner 当场查明原因（`explainDenial`：NT 状态、文件大小与盘类型、完整性标签、`AccessCheck` 看文件权限、以执行方式打开并用 `FileRemoteProtocolInfo` 认网络文件系统；镜像加载规则只在 `strict` 插件上，`imageRule` 只归给它们），写入 `plugins.log` 并以 `cause`（`permissions` / `imageRule` / `blocked`）回报，宿主据此给出白话原因，卡片写“启动不了”而非“连续崩溃”；诊断包 `summary.json` 的 `security` 记安全中心登记的杀毒软件与系统防护（Defender、Code Integrity、AppLocker）拦截 Win顺 文件的事件。
- **环境与 `strict` 沙箱**：子进程环境由 `CreateEnvironmentBlock`（基于 runner 令牌）叠加 `WS_*` 生成。声明 `sandbox: strict` 的插件降至低完整性运行，宿主通过 `labelLow` 为 `<id>.data` 写入可继承低完整性标签 `S:(ML;OICI;NW;;;LW)`，仅允许写自有数据目录。

### 提权插件（`elevated`）安全边界

面向需操作提权窗口的插件（如 `winshun.explorer-tabs`），遵循**“插件跟着主程序走”**：仅当宿主本身以管理员身份运行时提权，普通宿主下自动降回普通权限，**永不为插件弹 UAC**。不做副本、不要确认、不清洗环境：和 Everything、PowerToys Run、Flow Launcher 一样，装插件即信任它。`Manifest::parse` 限定 `elevated` 仅允许 `exe` 且禁止与 `strict` 并存。

- **双 runner 隔离**：宿主按需创建管理员 `Runner`（实例号自 `2^48` 起），管道 DACL 仅允许 SYSTEM/Administrators 且高完整性标签，`Host::connectRunner` 核对 `runnerFor(instance) == runner`。
- **从插件目录直接启动**：`Host::runsElevated`（宿主提权 + 清单含 `elevated`）为真时 `specFor` 置 `spec.elevated` 交管理员 runner，exe、`WS_PLUGIN_DIR` 均为插件自己的目录，环境与普通 runner 相同（`sandbox::environmentFor`，含 `WS_COMPONENTS_DIR`）；管理员 runner 起不来时降回普通 runner 并记日志。AI（`AiBridge`）与 `ws` 照常可调用。

### 权限确认、动作策略与共享 Qt

- **权限确认与升级挂起**：启用前经 `PluginDialog` 逐项确认，记入 `Confirmed=`；升级新增权限时 `Catalog::setConfirmed` 将插件置入 `awaitingConsent` 直至重新授权。
- **声明式动作与通知策略**：插件结果的 `open`（item、`open` 效果、`open_item`）由宿主以用户的普通权限照常执行，只看插件是否开着、不按权限拦（和 Everything、Flow Launcher 一样），永不以管理员身份运行插件结果；`ToastPolicy` 强制通知标题带插件名前缀，点击动作仅限白名单行为。
- **共享宿主 Qt 模式**：带 Qt Quick 界面的官方插件拆为“无 Qt 启动器 `*.exe` + 业务 DLL（`*App.dll` / `*Editor.dll`）”，经 `WS_APP_DIR` 加载宿主 Qt/PDFium/ONNX/OCR，QML 编译为 `--only-bytecode` 并由 `minWinShun` 锁定兼容版本。
- **随包 vs 插件库**：随包插件（`bundled_plugins`，`<安装目录>\plugins`，默认停用，含 `go`/`kill`/`tools`/`switches`）；插件库插件（`library_plugins`，发布至 `LingCore/WinShun-plugins`，用户安装至 `%LOCALAPPDATA%\WinShun\plugins`，同 ID 用户目录优先）。
- **离线插件库**：完整离线安装包另带 `<安装目录>\library-plugins\offline\`（`tools/make_offline_library.py` 生成，见 `docs/releasing.md`）：`index.json`（schema 1，包用相对文件名）和除截图、本地模型外的 `<id>-<版本>.wsplugin`。`PluginGallery::finishFetch` 在公开列表取不到、又没有保存过的副本（或正显示着离线列表）时改用 `gallery::readOffline`（只留包文件在的条目；网址不算），`m_offlineList` 置位，状态行写“没连上插件库，这是安装包自带的列表”，不清空也不写 `plugin-index.json`、不交给后台更新做提示；列表来源是本地文件，`fetchPackage` 直接读文件，包照常经 `check` 核对大小与 SHA-256 再走安装。公开列表取到后换回；`WINSHUN_PLUGIN_OFFLINE`（文件夹）替换默认位置，给测试与探针（`--plugin-offline-gallery --offline-library`）。
- **插件库插件的附带副本**：`winshun.capture` 仍是插件库插件，但安装版与便携版另带其解包副本 `<安装目录>\library-plugins\winshun.capture`（`build.ps1 -Deploy` 从构建目录同名文件夹复制，CMake `install` 同步；不在 `plugins\` 下，`Catalog` 不把它当随包插件扫描）。首次引导选了截图时，`Onboarding::copyOfCapture` 找到它就经 `PluginSettings::installFrom` 直接装进用户插件目录并启用，不联网；没有副本、装不上（日志记原因）或用户目录已有不可用副本时才走插件库下载。装好后与插件库安装的完全相同，由后台插件更新照常升级。副本以原文件随包而不预先压缩：安装包的 LZMA2 固实压缩能与主程序里重复的内容一起去重，实测只让安装包大 1.16 MB（单独 zip 约 3.0 MB，且每版整包都变），增量更新也可按文件打补丁；安装器 `[InstallDelete]` 先清空 `library-plugins` 防旧文件残留。`WINSHUN_PLUGIN_COPIES` 可指定另一个副本目录（测试用，指向不存在的目录即视为无副本）。

## 2. 插件运行时架构

核心实现在 `src/plugin/`（`wsplugin`），运行器在 `src/plugin/runner/`（`WinShunPluginHost.exe`），SDK 在 `src/plugins-sdk/`（`winshun.py`、`WinShun.psm1`、`winshun.h`，同步编入资源 `:/sdk/`）。

| 模块 | 文件 | 核心职责 |
|---|---|---|
| `Manifest` | `Manifest.{h,cpp}` | 解析校验 `plugin.json`（拒 `.svg` 图标）、多语言文案、权限、运行模式、触发器、设置项与能力标记（`webSearch`/`systemSwitches`/`contentSearch`） |
| `Catalog` | `Catalog.{h,cpp}` | 扫描合并用户/随包插件，目录监视（清单重扫、脚本发 `scriptsChanged`），维护关键字/正则/推送/冲突索引与 `awaitingConsent` |
| `Install` / `Gallery` / `Updates` / `IndexSignature` | 对应 `.{h,cpp}` | 安装、升级替换与卸载（清 `<id>.data`/INI/凭据）；拉取插件库 `index.json` 并用 CNG 验内置公钥 ECDSA P-256 / SHA-256 签名（`index.json.sig`），仅验签通过允许静默更新；插件包经 `gallery::fetchPackage` 下载：GitHub Release 上的包在 CNB 有副本（`packageSources`，Windows 区域为中国大陆时排最前，否则排最后，#603），每个源取到的都按列表的大小和 SHA256 核对；列表和签名经 `gallery::fetch` 取，CNB 副本排最后（`listSources`）；副本由 `tools/cnb-plugin-mirror` 同步（见 [发版流程](../releasing.md) 的“插件库的国内镜像”） |
| `Secrets` | `Secrets.{h,cpp}` | `password` 类型设置仅存 Windows 凭据管理器（`WinShun/plugin/<id>/<key>`），**绝不写 INI**，`settingsOf()` 运行时合成 JSON |
| `Items` / `ZeroCode` / `Merge` / `Details` / `Programs` | 对应 `.{h,cpp}` | 结果与 `effects` 解析；零代码进程内求值；启动器合并配额（每插件 ≤3 行、总 ≤6 行）；解释器解析（Python 强制解析真实 `python.exe`，禁用再派生子进程的 `py.exe`） |
| `Runner` / `WinShunPluginHost` | `Runner.*`、`runner/*` | 单命名管道 `WinShun.Plugin.<SID>.<pid>.<seq>.<rand>` 多路复用实例（复用 `LineChannel`，16 MiB 单行上限），校验对端 PID 与 hello 密钥 |
| `InProcess` | `runner/InProcess.{h,cpp}` | 随包普通权限常驻插件 `winshun.tools`（静态编入 `wstools`）与 `winshun.switches`（单常驻 `QtLane` 线程加载 `WinShunSwitchesApp.dll`）直接在 runner 线程运行，减少常驻进程数；`WINSHUN_PLUGINS_APART=1` 可切回独立进程 |
| `Session` / `Host` | `Session.*`、`Host.*` | JSON-RPC 2.0 会话；GUI 线程门面：防抖、超时、崩溃退避、空闲退出、开发者模式追踪（密码打码）及 `callCommand()` 独立通道；`winshun/status` 经 `Host::reportFrom` 限长限项后存为 `State::report`（进程退出即清），`reportChanged` 只在插件页可见时刷新卡片（`PluginReport.qml`：一行状态、进度条、至多两个按钮），按钮经 `statusAction` 以 `trigger: "status"` 的 `action` 回传，回的 effects 只认 `notify` 和按能力放行的几样：`statusLinks`（http/https `open` → `statusLink`，`setQuery` → `statusQuery`）、`statusCards`（`open` `winshun:settings/plugin/<别的插件 id>` → `statusCard`，App 打开那张卡片）、`statusCopy`（`copy` → `statusCopy`） |
| `Tools` | `Tools.{h,cpp}` | 插件反向 `winshun/tool` 主机：独立 `SearchEngine` + `mcp::ToolHost`，不看 `[Mcp] Enabled` 与 AI 排除目录，严格按清单权限放行；只给插件的分页全量工具 `list_documents`（`winshun:content`）与 `list_files`（`winshun:search`：按扩展名列名称索引里的本机文件，`longReadLock` 下按条目号游标翻页，远程根与低优先目录默认不列）不对 AI 客户端提供 |
| `PluginUiSpec` / `PluginUiManager` | `src/plugin/PluginUiSpec.{h,cpp}`、`src/app/PluginUiManager.{h,cpp}`、`src/app/qml/PluginUi*.qml` | 宿主渲染的声明式原生插件 UI（`capabilities.hostUi`，经 `ui_open`/`ui_update`/`ui_close` 与 `ui/event` 驱动，复用 `ui` 权限）：白名单校验 26 种组件（严控嵌套深度 ≤12、节点 ≤500、列表 ≤2000、图片限于插件/数据目录内常规栅格文件或受限 base64、禁用 SVG/外链、标题栏强制插件归属徽章），由 `WinShun.exe` 直接复用全部 4 套主题、DWM 框架与原生控件渲染，支持按节点 `id` 原位 `patch` 而不重建 QML 树；打开窗口期间免于空闲退出、常驻淘汰与后台静默更新，停用/退出/崩溃时自动关闭 |

- **统一停止与限额**：停用、移除、权限未确认与 runner 断开共用同一停止入口，释放排队查询、`once` 进程、热键、托盘与在途工具调用。`once` 默认防抖 120 ms、stdout 上限 **16 MiB**，通过 `lastQuery` 防同步取消后误建 rerun；查询超时默认 `resident` 1500 ms / `once` 3000 ms，连超 3 次重启；崩溃退避 `1 → 5 → 30` 秒，5 分钟内崩 3 次自动停用；常驻上限 8（`eager` 不计入淘汰）。
- **命令快捷键（#466）**：`[Plugin.<id>] Hotkey.<command>=`（`PluginConfig::hotkeys`，只存设了的）。`App::applyCommandHotkeys` 在 `applyPlugins`、目录变化与录制快捷键开始/结束时，把启用插件里有可用关键字或声明了 `shortcutRuns` 的命令经 `PluginHotkeys`（属主 `:commands`，与插件 `register_hotkeys` 同一注册器，最多 32 个，只增删有变化的键）注册；与 Win顺 自己的键、剪贴板条目键、其他命令或他程冲突的原因经 `PluginSettings::setCommandHotkeyErrors` 写在卡片该行下。插件自己经 `register_hotkeys` 要的键没注册上时（#518），`App::setPluginHotkeyErrors` 按“插件/规范化键名”记下原因，`PluginSettings::setSettingHotkeyErrors` 写在值为该键的 `hotkey` 类设置下面；插件再注册、停用或退出时清掉。`App::commandHotkey` 遇到 `shortcutRuns` 时通过 `Launcher::performPluginLink` 执行指定条目，其余命令用 `showLauncher("<第一个可用关键字> ")` 打开搜索框，关键字仍在且启动器在前台时再按则关闭。命令的快捷键由插件自己保管时（`winshun/hotkeys` 的 `commands`，现只有截图的 `capture`），`App::setPluginCommandKeys` 记下并交给卡片显示（`PluginSettings::setOwnShortcuts`，点它打开插件设置），卡片上录过的同一组键从设置里删掉、也不再注册——同一个动作只向 Windows 要一次；该通知在插件的 `register_hotkeys` 之前处理。注册被拒而占用者是 Win顺 自己时，`App::hotkeyTakenMessage` 写明是哪一项（主程序各热键、剪贴板条目、命令、收藏、插件），并经 `register_hotkeys` 返回的 `reasons` 告诉插件。
- **查询缓存**：`QCache` LRU，序列化数据预算 **2 MiB**，键含插件/命令/输入/筛选上下文，单调时钟过期，动态 rerun 不入缓存；设置、清单、权限、语言、动作与 refresh 触发失效。

## 3. 官方插件一览

当前仓库包含 **21 个官方插件**（4 个随包 + 17 个插件库）：

| 插件 ID | 源码目录 | 二进制 / 入口 | 分发与运行模式 | 核心职责与要点 |
|---|---|---|---|---|
| `winshun.go` | `plugins/winshun.go` | 无（零代码） | 随包 · 宿主内 | 快捷跳转示例，支持 `%VAR%` 展开 |
| `winshun.kill` | `plugins/winshun.kill` + `src/kill-plugin` | `WinShunKill.exe`（C++） | 随包 · `resident` · `ui` + `elevated` | 进程列表与终止（`kill`/`jc`），按名字、窗口标题、程序说明找；Win顺 以管理员身份运行时随包插件直接从安装目录以管理员身份运行（不做副本）；支持 `ai.expose` |
| `winshun.tools` | `src/tools-plugin` | `WinShunTools.exe` / runner 进程内 | 随包 · `resident`（`eager`/`strict`） | 算式、单位、颜色、Base64/哈希/UUID/时间戳；默认随 runner 线程运行 |
| `winshun.switches` | `src/switches-plugin` | `WinShunSwitches.exe` + `*App.dll` | 随包 · `resident`（`eager`/进程内） | 7 项原生系统开关，共享宿主 Qt（详下）；`places.txt` 的电源命令随它启停（设置项 `powerCommands`） |
| `winshun.web` | `src/web-plugin` | 无（`webSearch: true`） | 插件库 · 宿主内零代码 | 网页搜索、自定义站点与图标、搜索建议（存 `[Plugin.winshun.web]`） |
| `winshun.capture` | `src/capture-plugin` + `src/capture` | `WinShunCapture.exe` + `*App.dll` | 插件库（安装包附带副本）· `resident`（`eager`/`normal`/`elevated`） | 截图、标注、贴图、长截图、录屏、演示白板与 OCR；详见 [capture-and-recording.md](capture-and-recording.md) |
| `winshun.ocr-search` | `src/ocr-search-plugin` | `WinShunOcrSearch.exe` + `*App.dll` | 插件库 · `resident`（`eager`/`strict`/`contentSearch`） | 图片/扫描 PDF/文档内嵌图本地 OCR 倒排索引（SQLite 默认 ≤512 MiB），隔离后台工作进程（单文件 60 s 无进展跳过） |
| `winshun.semantic` | `src/semantic-plugin` | `WinShunSemantic.exe`（无 Qt） | 插件库 · `resident`（`eager`/`strict`） | “按意思找”：经 `winshun:content` 复用内容索引，OpenAI 兼容 `/embeddings`，int8 mmap 向量段，首次前先估算并写入 `consent.txt`。清点时先看 `index_status`：文件索引还在加载、内容索引还在读或有待核对的文件（`pending`）时，列表会缺还没核对的文件，这些文件留在语义索引里、2 分钟后再清点；只有已删除的文件、超出“只看这些文件夹”和文件类型的文件马上移出，其余要在内容索引空闲时连续两次清点都缺才移出（#458）。内容索引空闲时一个也没列出，按 `index_status` 的 `content_index` 说原因（1.3.0；Win顺 0.57.0 起报 `local`、`disks`、`documents`）：没收录本机文件（“建立内容索引”没开，或 `disks` 为 0：磁盘全靠遍历、没有索引服务或管理员身份，或都不是 NTFS）、没读文档（“搜索文档”关了）、“只看这些文件夹”里没有、没有这些类型；不报这些字段的旧版沿用“看看文件夹和文件类型”，报了 `documents` 却还没有 `disks`（磁盘还没认全）时不下结论，2 分钟后再清点。已建好的索引在任何阶段都能搜，状态行放在结果下面。1.3.4：堆里每份文件只留一条（`Store::File`，片段不再逐个复制，搜索顺着映射的记录读、只留得分最高的 400 个），内存随文件数而不是片段数增长；整理（`compactIfWorth`）直接从映射读着写新段、不整份复制；坏段留着已读到的部分；请求循环和索引线程的异常不再让进程退出；崩溃时 `plugins-common/CrashNote.h` 把异常码、模块偏移、线程在做什么和调用栈写进 stderr（宿主记入 `plugins.log`，诊断包带着）。`local` 服务（1.1.0）走 `winshun.localmodel` 的本机接口：每轮先 `GET /models` 取 `kind` 为 `embedding` 的那个模型名记入签名（换了嵌入模型即另建索引），没有时发一次探测请求拿到它自己说的原因；它的错误行 Enter 打开“本地模型”卡片。1.3.0：没选服务时用 `src/plugins-common/LocalModels.h` 的 `probeLocalModels()`（先查 TCP 监听表，不在听就不连，免得等 Windows 约 2 s 的拒绝）看本地模型在不在，在就在卡片和 `?` 行给“用本地模型”（`winshun/settings/update` 设 `provider: local`）；`local` 出错标 `localTrouble`，卡片给“打开本地模型”（`statusCards`），30 s 后再问 |
| `winshun.devtools` | `src/devtools-plugin` | `WinShunDevTools.exe` + `*App.dll` | 插件库 · `resident`（`lazy`/`normal`，闲置 10 分钟由宿主 `shutdown`，`idleExitSec: 600`；窗口开着时不退） | JSON 格式化/压缩/转义及共享宿主 Qt 的树形查看器 |
| `winshun.models` | `src/modelview-plugin` + `third_party/ufbx` | `WinShunModels.exe` + `*App.dll` | 插件库 · `resident`（`lazy`/`normal`，闲置 10 分钟由宿主 `shutdown`，`idleExitSec: 600`；窗口开着时不退） | FBX、OBJ 模型预览。`wsmodelview`（读取（ufbx 读 FBX，ObjLoader 读 OBJ+MTL）、相机、自带 D3D11 渲染器画到纹理再读回给场景图、文件关联）不带窗口，测试直接驱动。同一个 exe 也是双击模型文件启动的程序（只有用户在窗口里打开开关才写 `HKCU\Software\Classes`：`.fbx`、`.obj` 的打开方式和右键「预览模型」，用户自己选过默认程序（`FileExts\...\UserChoice`）时不改默认；`.obj` 也是编译产物的扩展名，所以不自动接管）：第二次启动经命名管道 `winshun.models.v1` 把文件交给已开的窗口，Win顺 退出时它跟着退出（占着安装目录的 Qt，不退就挡升级）。插件模式关窗即丢掉所有模型和图形设备；进程不能自己退（宿主要它 `shutdown` 之外的退出按崩溃算，闲置退出走这条正经路） |
| `winshun.translate` | `src/translate-plugin` | `WinShunTranslate.exe`（无 Qt） | 插件库 · `resident`（`lazy`） | `tr` 翻译、`aidict` AI 释义、`dict` 离线查 ECDICT/CC-CEDICT/JMdict（汉字先查中文词库，同形的日语词排在后面；CC-CEDICT 从 MDBG 下载当前版本，没有固定字节数，靠 ZIP 的 CRC 和解压后大小下限把关）。词库按需流式下载到插件数据目录，分批导入事务性 SQLite 临时库，完成后替换正式索引；查询不触发模型探测或 HTTP。大文件下载通过 WinHTTP sink 写盘，不积累在响应体（翻译响应仍限 8 MiB）。AI 服务请求异步 WinHTTP 单调截止时间（无逐请求 watchdog 线程）；服务回 401/403 时给 `setup` 行，402/429/5xx 给直说原因的普通错误行；宿主 `translate_text` 把这一行的标题作为 `message` 随状态 `service` 交回，仍会继续尝试下一个翻译插件（#444）。`local` 服务走 `winshun.localmodel` 的本机接口（不要密钥、不走代理；Ollama 等本机 OpenAI 兼容地址同样免密钥）：启动器里对聊天类服务按“文本+服务+目标语言”建后台任务，SSE 流式读入，查询最多等 1.5 s，没完就回已到的译文和 `rerun`，到字和结束时 `refresh()`；命令调用（`translate_text`、`aidict`）仍一次请求、25 s 内回答。2.6.0 代用：所选服务还差密钥时 `serviceFor()` 用 `probeLocalModels()`（结果缓存 5 s）看本地模型有没有聊天模型，有就换成 `standIn()`（`provider: local`，`standingFor` 记原服务，结果行注明），AI 释义遇到只会翻译的模型（`translationOnlyModel`：HY-MT）不代用；卡片按本地模型在不在给“获取密钥”“就用本地模型”，不在时照旧 |
| `winshun.localmodel` | `src/localmodel-plugin` | `WinShunLocalModel.exe`（无 Qt）+ `llama\llama-server.exe`（llama.cpp b12359，Vulkan 版，构建时按 SHA256 下载） | 插件库 · `resident`（`eager`/`normal`，`memoryMB` 16384） | 本地模型：常驻的只有自写中转（`Relay`，`127.0.0.1:39281`，查 Host/Origin 防 DNS 重绑定与外站网页），收到要模型的请求才由 `Engine` 起 llama-server（随机端口、`--cache-ram 0`、`--ctx-checkpoints 2`、`-lv 4` 读设备与卸载层数），空闲超时或换模型就停；`/health`、`/v1/models` 不加载模型；显卡失败或加载超时（驱动卡住时日志里什么都没有）自动改 CPU，超时过的在改模型或设备前直接用 CPU；180 秒超时只算程序在跑的时间（睡眠、挂起不算），加载失败时耗时、`/health`、llama-server 的 CPU 与内存和最后几行输出记进 `plugins.log`（下次加载会覆盖它自己的日志）；自己退出（多为内存）时卡片写明原因。推荐模型（Qwen3.5 2B、HY-MT1.5 1.8B）钉在 ModelScope 的提交上，多连接分块下载（`.part.map` 续传）后核对大小与 SHA-256；自选 .gguf 先读 GGUF 头拒绝 mmproj、LoRA 和选错种类的模型。两个 `Engine` 各带一个 llama-server：对话模型，和嵌入模型（`--embedding`，默认 Qwen3-Embedding 0.6B；`/v1/embeddings` 的请求归它，其余归对话模型），各自按需加载、空闲释放；`/v1/models` 用 `kind` 标出两者。嵌入模型在有请求要过它之后（`embed.wanted`）才出现在卡片上，只翻译的用户看不到。1.2.0：宿主支持 `statusChoiceAction` 时，插件把对话操作放在 `model` 选择框旁；下载并对话在校验成功后才回复原点击的 `open`，取消、换模型或失败时回复空效果。较早宿主沿用 1.1.0 的入口：就绪时卡片按模型能不能聊天（推荐模型的 `translationOnly`，自选文件按名字 `translationOnlyName`）给“和它对话”（`statusLinks`）和“复制接口地址”（`statusCopy`）；`modelFile`/`embedFile` 用 `showWhen` 只在选“自己的模型文件”时出现。推荐模型（`Catalog.cpp` 的 `kRecommended`）：对话 Qwen3.5 2B/4B/9B、只翻译 HY-MT1.5 1.8B/7B、嵌入 Qwen3-Embedding 0.6B/4B，和清单的选项同序（`tst_localmodel` 核对）；下载前按物理内存提醒放不下的（模型 + 2 GB 超过六成内存）；换下来的模型文件（含 `.part`、`.part.map`）由 `lm::leftovers` 找出，`llm` 的“删除没在用的模型”删除，卡片注明占用（30 s 内复用一次扫描）。显存在 Windows 上也计入进程提交内存，所以上限放到 16 GB |
| `winshun.bookmarks` | `src/bookmarks-plugin` | `WinShunBookmarks.exe`（无 Qt） | 插件库 · `once` | Chrome/Edge/Firefox 书签与浏览历史（`bm`/`bh`），查完即退无常驻 |
| `winshun.localsend` | `src/localsend-plugin` | `WinShunLocalSend.exe`（无 Qt） | 插件库 · `resident`（`eager`/`normal`） | 局域网传输（LocalSend v2）：Schannel 自签证书 + CNG 持久密钥、组播 `224.0.0.167:53317` + `/24` 发现、`.wspart` 落盘与 MOTW |
| `winshun.sync` | `src/sync-plugin` | `WinShunSync.exe`（无 Qt） | 插件库 · `resident`（`eager`/`normal`） | 跨设备剪贴板同步（ShunSync v1，与 Mac顺 互通），详见 [shunsync-protocol.md](../shunsync-protocol.md) |
| `winshun.cloudbackup` | `src/cloudbackup-plugin` | `WinShunCloudBackup.exe`（无 Qt） | 插件库 · `resident`（`eager`） | 设置云备份（`winshun:backup`）：WebDAV 或私有 GitHub 仓库（拒传公开库）；恢复交给 Win顺 的设置页选部分，插件只见到用备份密码加密的密钥；1.3.0 起也搬运多台电脑同步的文件（`sync_export`/`sync_merge`，合并在本体） |
| `winshun.break` | `src/break-plugin` | `WinShunBreak.exe`（无 Qt） | 插件库 · `resident`（`eager`/`normal`） | 休息提醒：纯时钟调度、空闲/锁屏/全屏/勿扰感知、独立线程 Direct2D 分层窗口 |
| `winshun.gestures` | `src/gestures-plugin` | `WinShunGestures.exe` + `*Editor.dll` | 插件库 · `resident`（`eager`/`normal`） | 鼠标手势、触发角/摩擦边与划词动作（常驻无 Qt，编辑器共享宿主 Qt），详见 [design-gestures.md](../design-gestures.md) |
| `winshun.expander` | `src/expander-plugin` | `WinShunExpander.exe`（无 Qt） | 插件库 · `resident`（`eager`/`normal`） | 缩写展开：`WH_KEYBOARD_LL`/`WH_MOUSE_LL` + `ToUnicodeEx` + 输入法中文状态检测 + `SendInput` 替换 |
| `winshun.topmost` | `src/topmost-plugin` | `WinShunTopmost.exe`（无 Qt） | 插件库 · `resident`（`eager`/`elevated`） | 窗口置顶：快捷键（宿主代注册 `register_hotkeys`，录键时由 `PluginHotkeys::setSuspended` 暂释，默认 `Win+Ctrl+T`）切换前台窗口的 `WS_EX_TOPMOST`，`置顶`/`top` 列出窗口（对 `ApplicationFrameWindow` 枚举子窗解析真实 UWP 应用进程名与图标，同时保留宿主窗口 PID 校验）；提权宿主下可随 `elevated` 置顶管理员窗口；前台判定与列表分离：列表含隐藏所有者窗口与插件自己置顶的窗口，快捷键支持悬浮工具窗、独立子窗、无标题无边框窗，模态框沿 `GW_OWNER` 归并到其主窗、菜单/浮层沿所有者链回溯、点击任务栏托盘或 Win顺 临时弹窗时回退到 `Borders` 线程 `EVENT_SYSTEM_FOREGROUND` 记录的最近活动窗（点桌面/开始菜单则清空）；状态只认窗口自身的置顶位，仅用 `InternalGetWindowText` 避免阻塞，`SWP_ASYNCWINDOWPOS` 不等无响应程序（遇非前台/隐藏同级窗静默失效时自动补 `SWP_NOOWNERZORDER` 重试并同步可见子窗），按进程令牌完整性/UIAccess 区分提权窗口（UIPI）、无响应、已关闭与窗口拒改并在提示条（独立线程 Direct2D 分层窗口，最小化/离屏时回落到工作区顶部居中）写明；描边（`Border`，设置 `border`）：独立线程，每窗四条点击穿透分层窗（设 `DWMWA_EXCLUDED_FROM_PEEK`/`DWMWA_TRANSITIONS_FORCEDISABLED`），常规窗绘于可见外缘外侧（贴工作区边或最大化时贴工作区内侧，不遮标题栏也不跨屏溢出），紧贴目标窗之上（跳过不可见窗，遇跨 Z-band/失效窗回退 `HWND_TOPMOST`），并仅在有置顶窗时挂全局 `EVENT_OBJECT_REORDER`（跳过自身进程）与全局前台事件即时回正 Z 序，支持自动隐藏任务栏留边与 D2D 绑定失败自恢复；停止时按句柄+PID 核对后取消自己置顶过的窗口 |
| `winshun.archive` | `src/archive-plugin` | `WinShunArchive.exe`（无 Qt） | 插件库 · `resident`（`eager`/`strict`/`contentSearch`） | 压缩包内文件名搜索：经 `list_files` 向宿主分页取压缩包清单（不自己扫盘），后台线程（`THREAD_MODE_BACKGROUND_BEGIN`）用静态链接的 libarchive（`cmake/Libarchive.cmake`：libarchive + zlib + liblzma 按固定 SHA256 从源码包以 ExternalProject 构建）只读每个包的文件列表，按宿主给的大小+修改时间作戳增量重读；清单相同的包共享一份 `Contents`（同名同大小同时间的拷贝直接沿用、不再打开，搜索时同一份清单只扫一次、拷贝排在后面），名字常驻内存（去重后 ≤128 MiB，空闲时让出工作集）并原子落盘 `archives.bin`；正在读的包记在 `reading.txt`，进程死在某个包上时下次启动把它记为打不开、不再重读，直到它变了；行为 `details` 行，预览/解压时才把单个成员取到 `<id>.data`（预览 ≤32 MiB、4 s；打开 ≤1 GiB、8 s）；文件名加密、网盘占位、损坏与截断分别计数并显示在卡片状态上 |
| `winshun.explorer-tabs` | `src/explorer-tabs-plugin` | `WinShunExplorerTabs.exe`（无 Qt） | 插件库 · `resident`（`eager`/`elevated`） | Win11 22H2+ 资源管理器合并标签页与会话恢复；提权宿主经确认可合并管理员窗口 |

- **电源命令归属（#477）**：关机、重启、睡眠、休眠、锁屏、注销（`winshun:power/*`）的行只在 `winshun.switches` 已安装、已启用且其设置 `powerCommands`（默认开）为真时出现：`App::applySwitches` 经 `SwitchPlugin::powerCommands` 调 `SystemCatalog::setPowerCommands`，在合并地点列表时整体滤掉，搜索、收藏、文件夹菜单与历史列表一致。执行仍在宿主 `platform/Power`（插件令牌无关机特权，手势插件的 `power` 工具共用同一实现），插件进程不必运行。按拼音或猜测命中的电源命令与开关行，排在名字里以所打字母开头某个词的应用、文件和文件夹之后（`spelledIn`）。
- **系统开关线程模型（`winshun.switches`）**：宿主仅留 `SwitchCommand` 语法解析、`places.txt` 与 GUI 异步缓存（`Switches`/`SwitchPlugin`）。插件内部三线程分离：① 插件事件线程（`RegistryWatch`、`PowerCreateRequest` 与保持唤醒定时器，严禁调 WinRT `.get()` 或全局广播）；② MTA `ComWorker` 开关线程（串行硬件读写，回调经 `SwitchRelay` 转回）；③ 独立 `detach` 广播线程（深色模式先同步刷本进程窗再 `HWND_BROADCAST` `ImmersiveColorSet` 配 `SMTO_ABORTIFHUNG`，退出不 `join` 防主消息循环死锁）。因全属当前用户会话与 HKCU，不经 LocalSystem 服务；崩溃或停用立即撤销电源请求，重启仅重读不重放写入。“保持唤醒时合盖也不睡眠”（`keepAwakeLidClosed`，#503）由 `LidOverride` 改活动电源方案的 `GUID_LIDCLOSE_ACTION`（交流/直流置 0 后 `PowerSetActiveScheme` 生效，普通用户即可写）：改前先把原值写入插件数据目录 `lid-close.json`，放开时只把仍为 0 的项改回（用户期间自改的保留），崩溃后由下次启动的构造函数按记录改回；组策略设定合盖动作时不改，行上红字说明；设置经 `initialize`/`settingsChanged` → `Service::configure` → 开关线程 `SwitchBackend::configure` 送达；隐藏窗口订阅 `GUID_ACTIVE_POWERSCHEME`，换电源计划时通知宿主重读，`read()` 里放开旧方案、改新方案。

## 4. AI 助手（MCP）与 `AiBridge`

MCP 服务端位于 `src/mcp/`（`wsmcp`），实现 MCP 2025-11-25（兼容 2025-06-18 / 2025-03-26 / 2024-11-05）。

- **命名管道与中继进程**：AI 客户端以 stdio 启普通权 `WinShunMcp.exe`（`src/mcp/relay/main.cpp`），透传至 `\\.\pipe\WinShun.Mcp.<用户 SID>`（DACL 仅本用户 + 中完整性标签，杜绝本地端口嗅探/DNS 重绑定）。服务端 `PipeServer` 每连接一线程，复用 `LineChannel`（16 MiB 单行上限，停止直接取消 I/O 不等客户端读空）。中继延迟建连、断线重连重放 `initialize`，宿主未运行时读 `mcp-tools.json` 应答 `tools/list`，带 `--start-winshun` 经计划任务无 UAC 拉起（自身提权且无任务时拒绝直起）。
- **双引擎车道与工作池**：`McpServer` 持独立名称/内容双 `SearchEngine` 车道互不阻塞；所有碰盘与收尾（访问检查、大小、正文与 JSON 编码）投递至 3 线程 `AsideWorkers`（SSD 4096 条/批并行预检父目录，HDD 活跃时 `QuietIo` 降级 I/O；长扫描先持 `m_scanMutex` 再取读锁防写饥饿）。单行受 `kAnswerBudget` 预算约束（CLI 15 MiB，AI 客户端三分之一），按条截断并置 `truncated` / `next_cursor`。
- **分级门控（`Policy` / `Gate`）**：`[Mcp] Enabled` 默认关；开启仅露只读工具，其余受独立开关门控并广播 `tools/list_changed`：`Gate::Open`（普通权打开/定位）、`Gate::Clipboard`（需 AI 与历史双开，截图拷至 `%TEMP%\WinShun\mcp\`）、`Gate::Screenshot`（仅 AI 可用，弹 `ScreenshotConfirm.qml` 须鼠标点允许、30 秒超时、隐藏后两次 `DwmFlush` 抓图）、`Gate::Documents`、`Gate::Settings`（`AiSettings` 默认拒绝白名单，`[Mcp]`/插件/共享/备份路径永不可写，`SettingsConfirm.qml` 确认 + `SettingsNotice.qml` 可安全撤销）。
- **权限与防绕过安全边界**：首包 `ImpersonateNamedPipeClient` 拷贝调用者令牌供工作线程做 `AccessCheck`（**永不用宿主提权令牌**），不可见项视同不存在。路径入参先拦 `\\?\`/`\\.\`/`\??\`、排除目录与本机回环 UNC，再 `OPEN_NO_RECALL` 句柄取 `GetFinalPathNameByHandleW` 复核排除与权限，`read_file_text` 经 `ReOpenFile` 消 TOCTOU；非已索引远程根的任意 UNC 触盘前拒访（防 NTLM 泄漏）。每次调用记入 `mcp.log`（绝不记剪贴板正文）。
- **`AiBridge`**：`[Mcp] Plugins` 开启时把声明 `ai.expose` 且启用的插件命令映为 `plugin_<id>_<command>`（去私有 `data`），`PluginActions` 开启再加 `_run`，走 `Host::callCommand` 与启动器隔离；提权宿主下隐藏并拒绝 `elevated` 插件。

## 5. 命令行 `ws` 与 Skills

- **`ws.exe`（`src/cli/`）**：无 Qt、静态 CRT、部署于 `<安装目录>\bin`（仅此目录进 `PATH`），作为一次性 MCP 客户端（`clientInfo.name = "ws"`）复用管道、`ToolHost`、权限与 `mcp.log`。服务端 `capabilities.experimental.winshun.cli = 1` 启用高上限、仅 `structuredContent` 与结构化错误码。`ws open` 发包前经 `GetNamedPipeServerProcessId` 验证对端为合法 `WinShun.exe`；`ws plugin` 由 `src/app/PluginCommands` 承接，需用户决策的操作弹窗并返回退出码 1。详见 [design-cli.md](../design-cli.md)。
- **Skills（`skills/`）**：提供 `winshun`（编入 `ws.exe`）、`winshun-plugin-dev`、`winshun-dev` 三个 Skill，支持 `npx skills add LingCore/WinShun` 与 `ws skill --install claude`（设置页以普通用户权限执行）。

## 6. 相关测试入口

- **插件运行时与安全**：`tst_plugin`、`tst_pluginui`、`tst_plugincommands`、`tst_pluginhotkeys`、`tst_pluginupdates`、`tst_pluginsdk`、`tst_pysdk`、`tst_movedplugins`、`tst_pluginreadme`、`tst_pluginconfirm`、`tst_pluginhomepage`、`tst_pluginkeywords`、`tst_pluginsliders`。
- **MCP 与命令行**：`tst_mcp`、`tst_aisettings`、`tst_cli`、`tst_commandline`、`tst_shelllaunch`。
- **官方插件回归**：`tst_switchplugin`、`tst_switches`、`tst_tools`、`tst_shunsync`、`tst_semantic`、`tst_localsend`、`tst_ocrsearch`、`tst_devtools`、`tst_cloudbackup`、`tst_explorertabs`、`tst_gestures`、`tst_expander`、`tst_topmost`、`tst_break`、`tst_translate`、`tst_bookmarks`、`tst_archive`。
- **探针与预览**：`wsbench --plugin` / `--launcher-sim` / `--mcp-host` / `--switches`、`plugin-probe --parent`、`WinShun.exe --preview-plugins` / `--preview-plugin-ui` / `--preview-ai-cards`。
