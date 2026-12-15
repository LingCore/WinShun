# 剪贴板与全局输入架构

本文档记录 Win顺 当前的全局输入触发、剪贴板监听存储、无焦点交互、UIAccess 显示与跨权限粘贴设计及线程/安全边界。

## 1. 全局触发与前台切换

### 1.1 Raw Input 双击检测与热键

- **`KeyListener`（Raw Input 独立线程）**：异步监听键鼠，避免常驻 `WH_KEYBOARD_LL` 阻塞输入或超时被摘除。
- **`DoubleTapDetector`**：`firstPressTime` 经 `Tap::firstPress` 供防误关判断；单侧抬起丢失超 `lostReleaseMs`（1.5 s）后另一侧按新击计；慢钩子拖延首击超 `maxPressMs`（300 ms）且松开到第二击 ≤ 16 ms（`kQueuedGapMs`）、同键、鼠标未动仍有效（记 `queued_ms`）；未触发经 `takeMiss` 记 `double-tap-near-miss`。组合键不算单按：按着时见到别的键按下，或见到“没见过按下”的键抬起（热键的主键，#575），或抬起时还有这样的键按着（`hiddenKeyHeld`，#606）；管理员窗口到前台时 `KeyListener::frontChanged` 调 `unseen()` 作废之前的半截手势（普通权限的本进程收不到那边的键，#606）。双击 Alt 在 `KeyListener::deliver` 里还要过一条：第一次按下之后前台窗口换过就不算（`Alt+Tab` 切了窗口，`Note::Kind::Switched`，#606）；触发记录带最近按键的顺序（`Tap::keys` → `keys`）。
- **`FolderMenu::hotkeyPressed`**：`[Launcher] FolderMenuHotkey` 经 `RegisterHotKey` 触发，工作线程查目录，`menuhotkey::anchor`/`Toggle` 管混合 DPI 定位与防重入；Win顺 在前先还焦或收起启动器，弹出复用 `KeyRouter`。

### 1.2 服务 UIAccess 监听与 `TapTeller`

- **跨权限监听**：普通主进程在管理员窗前受 UIPI 限制收不到 Raw Input。`ServiceKeyListener` 后台维系 `WinShunService.exe` 租约，服务以会话用户 UIAccess 令牌启 `service/InputListener.cpp`（权限见 4.2 表）；助手仅向 `WinShun.KeyListener` 发心跳、`keyproto::kTap`/`tapSpan` 并调 `AllowSetForegroundWindow`（不传文本），设硬工作集下限（+1 MB，上限 16 MB）。
- **`TapTeller` 双路容错**：本地 Raw Input 与助手并行识别，助手 120 ms（`kBackupMs`）未报则用本地备份（`own-backup`），`toldAlready` 去重；≤ 1 s 直用，1–3 s 需无后续输入且前台未换，> 3 s 丢弃记 `double-tap-dropped`；管理员窗在前仅靠助手。

### 1.3 游戏抑制、前台切换、防误关与录制

- **`GameGuard` / `PointerWatch`**：全屏藏指针或被捕获（`hwndCapture`）抑制双击；`hiddenForTyping` 排除打字藏指针（前 100 ms 同窗非修饰键首次按下、未按鼠标且未动），查自 Raw Input 线程 `KeyPresses`（10 s / 256 条），隐藏与双击双判。
- **`win::bringToFront` 与失焦**：先查 `AllowSetForegroundWindow`，不能则发 `kOwnInput` 空鼠标输入再激活，弃 `AttachThreadInput`；前台为系统弹出层时发 `kOwnInput` 的 `Esc` 等其退出，开始菜单搜索框有字时首个 `Esc` 只清字，前台仍是系统弹出层就再发（`foreground::flyoutStep`，300 ms 一次、最多 3 次，截图同用）；任务视图一类（`win::isShellView`，不含任务栏和已隐藏窗口）在激活前先发 Esc 关掉；这些等待按真实时间计，关了什么、等了多久记入 `typing-handoff` 的 `front`（`win::lastFrontWork`）；1.5 s 内失焦由 `App::logLauncherLostFront` 记录抢焦者与输入态。
- **`ShortcutAgain.h` 与预热**：揭罩 200 ms 内重复触发仅 `ShortcutAction::Raise`（`DialogBar::toggleFocus` 未接入）。剪贴板启动 1.5 s 预绘，唤醒 5 s / 6 s 预热启动器与剪贴板；`IdleTrim` 据电源事件与时钟差（≥ 10 s）暂缓回收（`held: resumed`，到下次使用或醒着满 10 分钟为止），`up` 回调护无焦点窗。
- **`ShortcutCapture` 与 `platform/WinV`**：`ShortcutCapture` 录热键时独立线程临时挂 `WH_KEYBOARD_LL`（吞 `Win`、放媒体键，失败退 Qt）。`WinV` 写 `DisabledHotkeys`（`V`）并在后台按原普通权限重启 `explorer.exe`（令牌复制或 `sihost.exe`），`TaskbarCreated` 后重注 `Win+V`，关闭/卸载移回自写 `V`。

## 2. 剪贴板监听、存储与识别

### 2.1 监听、自写隔离与隐私

- **`ClipboardWatcher`**：独立线程 + 隐藏窗调 `AddClipboardFormatListener`，等 40 ms 聚合；无文字才读图避延迟渲染，解码转 PNG 在同线程。经 OLE 复制（有 `Ole Private Data` 格式：Qt、WinRT、.NET、Office、火狐）且单独复制的图片，先关剪贴板，再在独立线程 `OleInitialize` 后用 `OleGetClipboard` 直接向来源程序要数据（`src/core/OleClipboard.h`，本体与剪贴板同步插件共用），全程不占剪贴板，紧跟的粘贴最多等来源程序画完、不会打不开（#538）；先要 `CF_DIBV5`/`CF_DIB`（Qt 画 3200×2400 约 0.05 s，PNG 要 1 s），GIF 只在会动时用，原始格式排最后；数据到手立即核对序号，之后再慢慢解码转 PNG；超时 10 s 放弃，诊断记 `ole_picture_format`、`ole_timed_out`、结果 `replaced-while-read`。其余来源照旧在锁内读，原始格式优先。粘贴写入同在监听线程记序号，跳过自身通知（仅置顶，合并粘贴不入库）、不回读防争锁，附 `WinShun.ClipboardEntry.<本机标识>`：远程桌面会把另一台电脑的格式原样带过来，名字里带本机标识（`MachineGuid` 的散列），对方 Win顺 的标记才不会被当成本机的写入（不记录、还把无关条目顶上来，#694）。声明了格式却要不到数据（远程桌面延迟渲染尚未取回、或别的程序正在要）时按 150/400/1000/2000 ms 再要几次，一次拒绝耗时超过 2 s 就不再要（挂住的来源会一直占着剪贴板）；诊断记 `not-given-asking-again` / `not-given`。`tests/tst_clipremote.cpp` 在独立窗口站（独立剪贴板）里覆盖这两条。
- **快捷指令借用剪贴板**：`selected_text(copy: true)` 快照后确认剪贴板和目标窗口仍有效才模拟复制。读取确认所有者属于目标进程，放回时在剪贴板锁内复核借来的序列号与所有者。监听等借用结束后只跳过借用产生的版本，新复制可照常收录。
- 文本超过 **65,536 个 UTF-16 码元**时，历史只保存纯文字。请求 HTML、RTF 或 OLE 对象可能让来源应用在界面线程上同步生成整份内容。字节上限只能在生成后检查，因此先用文字长度判断是否请求这些格式。
- Word 的文档选区即使只有少量文字，也可能为大量图片生成数百 MiB 的 RTF（RTF 把每张图再按位图写一遍，一张 1280×720 的照片约 6 MiB），读取期间剪贴板被占数秒、Word 窗口卡住。剪贴板所有者为 `WINWORD.EXE` 且提供文字时，先判断选区里有没有图，再决定读不读 RTF（HTML 不读：Word 16 的 HTML 在真实桌面和无人值守的桌面上都取不到，`GetClipboardData` 和 OLE 一样，程序调用的复制和真实 Ctrl+C 也一样）：文字不超过 8K 字符，没有“单独成行或单独成格、只有空格”的行（Word 在图的位置放一个空格），且 Word 给的 `Native`（选区存成的文档，复合文件里包着 .docx，条目名是明文）里有 `word/document.xml`、没有 `word/media/`、`embeddings/`、`charts/`、`diagrams/`、`drawings/`、`activeX/`、`ink/`，才读 RTF 一并记下，表格和格式粘回 Word 原样还原；有图、读不懂、太长或 `Native` 超过 1 MiB，都只收纯文字、不碰 RTF。全空的表格文字只有制表符和换行，RTF 含 `\trowd` 就保留，列表显示“空白表格”。实测（Word 16，`docs/validation/word-table-formats`）：小表格多占 30–140 ms；28 张照片各占一行 1 ms，挤在同一段要读一次 `Native`，约 0.7 s 且只收文字。带 MathML 的独立公式和独立图片继续走原有格式读取。Win顺 监听时只读系统剪贴板，直接 `Ctrl+V` 可使用 Word 提供的原始格式。粘到 PowerPoint 时 Word 表格是制表符隔开的文字，不是 PowerPoint 表格；PowerPoint 直接粘贴 Word 表格会得到什么没有对照过，Word 的 HTML 又读不到，目前没有办法做成表格。
- **隐私标记**：忽略 `ExcludeClipboardContentFromMonitorProcessing`、`Clipboard Viewer Ignore`（免开剪贴板）与 `CanIncludeInClipboardHistory == 0`，支持进程黑名单。诊断里这几种都只记结果；只有 `CanIncludeInClipboardHistory == 0` 这一种（`history-excluded`，密码管理器的复制还带着前两个标记，在它前面已被拦下）额外记来源程序（`source_exe`、`source_pid`）和格式名，不记文字，用来查“某程序的复制没进历史”（官网 ebdf7a67：uTools 自己带了这个标记）。

### 2.2 异步写库与 SQLite（`ClipStore`）

- **线程边界**：内存列表（前 64K 字符）仅主线程访问；SQLite 与图片读写交单写库线程 `ClipStore::Writer` 串行队列。写操作先改内存、单调分配不复用 ID 入队，读盘同队列保序；落盘前 `imagePending` 为真，完成经 `pictureSaved` 刷新、失败经 `lost` 回滚，退出排空。
- **去重与单条快捷键**：`add` 默认按 `hash` 合并到已有条目并移到最前；`setKeepsDuplicates`（`[Clipboard] KeepDuplicates`）开启后每次复制各记一条，只有与最新一条相同且距其 `used` 不到 `kSameCopyMs`（500 ms）的才并入（程序一次复制写两遍剪贴板、手快连按 `Ctrl+C`；不按“是否最新一条”合并，否则未开“粘贴后保持位置”时粘贴把条目顶到最前，再复制它就被吞掉），启动时读入的 `initial` 仍全表合并，自己写出的粘贴经 `ours` 走 `touch` 不新增。`clips.hotkey`（`NOT NULL DEFAULT ''`，旧库 `ALTER` 补列；空值绑 `COALESCE(?, '')`）存单条快捷键，一键一条（`setHotkey` 夺回他条，无分组的入 `kPinned`），`restore` 遇键已被占则清空。`Clipboard::entryHotkeys` 变化 → `App::applyEntryHotkeys` 以 `RegisterHotKey` id 100–299 注册，与 Win顺 自身键、他程占用冲突写入设置行 `error` 与 `noteApplyProblem`；按下走 `pasteByHotkey`（面板开着时同面板粘贴，否则 `pasteDirect`）。
- **链接的网页标题（#573）**：`clips.title` / `clips.summary`（`NOT NULL DEFAULT ''`，旧库 `ALTER` 补列，只有 `ClipKind::Link` 读入 `Clip::title`/`summary`）。来源两处：`add` 时 `linkpage::copiedTitle` 从 `HTML Format` 里取（Edge 地址栏复制的是 `<a href="网址">标题</a>`，必须整段只有这一个链接、指向同一网址、文字不是网址）；其余在用户看这条链接的预览时由 `Clipboard::pageReading`（`preview()` 里调用）起线程读网页，绝不在复制时读。读取走 `http::stream`（来多少交多少，`</head>`/`<body` 出现或 `og:title` 与 `og:description` 都到手即停，上限 512 KB，每步 8 s），浏览器 UA（微信文章对自报程序名的请求只给验证页）、不带 Cookie；`linkpage::read` 取 `og:title` → `twitter:title` → `<title>`，简介取 `og:description` → `description` → `twitter:description`，编码按响应头、页面 `<meta charset>`、UTF-8、GB18030 依次判断。每条按文字哈希一次运行只问一次（`m_pagesAsked`，读不到也算），结果经 `pageArrived` → `ClipStore::setPage` → `ClipModel::pageRead` 刷新该行与预览；`setText` 改字后清空。`ClipModel::title` 有标题时显示标题、`detail` 末尾加域名（`linkpage::host`），搜索词只在网址里命中时仍显示网址；`ClipMatcher` 同时匹配标题（遮住的条目除外）。开关 `[Clipboard] LinkTitles`（默认开，`Clipboard::setLinkTitles`），关掉只是不再读取。诊断只记耗时、状态码、字节数和有无标题，不记网址与标题。测试：`tst_clipboard`（`linkPageRead`/`linkCopiedTitle`/`linkPages`）、`tst_clipselect::linksListedByTheirPage`、`tst_proxy::streamEndsWhenTheSinkHasEnough`、`--preview-results <目录> --clipboard-link-page`（自带读取器不联网；`--link-address <网址>` 读真实网页并打印结果）。
- **SQLite 回收**：仅用 Qt SQLite 驱动，WAL（`journal_size_limit` ≤ 1 MB）+ `auto_vacuum=FULL`（旧库写库线程 `VACUUM` 迁移），删除提交即截断空闲页；图片原格式存盘，撤销期保留。

### 2.3 图片原格式、动图与公式

- **`ClipImage` / `ClipPreview`**：处理 GIF/PNG/JPEG/BMP-DIB，先验尺寸再解码；静态按像素、动图按原始字节去重，`imageFormat`/`animated` 兼容旧 PNG。动图写入给原格式、原文件与首帧 PNG/DIB；`ClipPreview` 仅载当前动图、离屏暂停、关闭卸载。
- 图片历史按格式优先级逐个读取，取到一份数据立即释放剪贴板锁，再解码。解码成功即结束。解码失败时重新打开剪贴板，核对上次锁内采样的序列号和所有者再读取后备格式。采样在取回数据之后，允许延迟渲染更新序列号。
- **公式与嵌入对象**：独立公式（`MathML` + EMF）与嵌入对象（`Embedded Object`/`Equation.*` `Embed Source`）存图片（缺图 `imageFromEmf` 2× 渲染），原序打包 `formats`（`packClipFormats`，超 16/32 MB 退普通复制），线性文本存 `Clip::searchText`（优先 `ocr`，`Shift+Enter` 粘），排除回链、OLE 私有格式与单 `Embed Source`。Word 同给文字与 `\mmath` RTF 作富文本并存 `look` 及 `documentFormatName`。
- **文字连同自带图片的复制（OneNote）**：这类程序复制文字时另给一张画好的位图和 EMF（背景、字体都在里面），贴图、聊天软件认图片，历史只存文字和 HTML 时，粘出去就成了按 HTML 重画的样子（PixPin 里丢背景、字号变）。来源程序在 `Options::copiesAsPicture`（默认 `OneNote.exe`，忽略大小写及 .exe 后缀）、已开启图片记录且文字不超过 `kLookUpTo`（4000 字）时，`pictureFormatName` 只留 `CF_DIB` 与 `CF_ENHMETAFILE`（Windows 从 `CF_DIB` 自动补出 `CF_DIBV5` 和位图）进 `formats`，粘贴时和文字、HTML 一起写回；Excel、Word 等不在名单里，不读图（它们要现画一张，大区域会卡住来源程序）。纯文本粘贴不带这些格式。生成预览时复用已读取的 EMF，关闭剪贴板后再打包附带格式，避免大位图的序列化占用剪贴板。
- **公式识别复制的公式（#514）**：`Clipboard::copyFormula` 存 `look`（插件画的 3 倍白底黑字 PNG）与 `Clip::formula`。列表行不显示代码：`ClipModel` 给 `formulaWidth`/`formulaHeight`（文档尺寸，`look` ÷ `kClipLookScale`），`TitleRole` 只剩备注；`ClipRow` 在标题位置画公式，字与标题同大（11 pt → `titleSize`），超宽按无按钮时的文字宽度缩小，悬停出按钮只截断加省略号、不重新缩放；行高由 `formulaNeeded` 定，夹在文字行与图片行之间。颜色走 `ClipThumbnailProvider` 的 `?ink=<argb>`：按灰度把白底变透明、黑字变 `Theme.text`，深浅主题与高亮下都像正文。预览与悬停预览仍显示原样（白底）在代码上方；粘贴不变。UIAccess 显示进程经 `DisplayRows` 角色名同步这两个字段。

### 2.4 本地 OCR 与镜像下载

- **`TextRecognizer`**：低优先级线程顺序识别（新图优先、空闲释放），写 `clips.ocr` 供 `ClipMatcher` 拼音搜索，启动 20 s 补扫、切引擎重扫。截图插件交来的图若带着已读出的文字（`clipboard_add_image` 的 `words`，引擎为 PP-OCRv6 时才采用），`Clipboard` 补上二维码内容后在图片落盘时直接写入（`m_wordsInHand`），不再排队识别。截图复制到剪贴板时，像素随 `ClipWrite::image` 交给 `ClipboardWatcher`，`CF_DIB`（24 位，`writeDib24Rows`）/ `CF_DIBV5`（32 位带透明度，`writeDibRows`）直接写进剪贴板的内存块，不再解码刚编好的 PNG、也不经中间字节数组。优先离线 `PaddleOcr`（PP-OCRv6 tiny + ONNX Runtime CPU，共享 `dataDir()/components/ppocr-v6-ort1.30.0-x64`）；装了高精度识别模型（`components/ppocr-v6-rec-small`，PP-OCRv6 small，含日文假名与 15565 个汉字）时所有读者改用它读行，检测模型不变，引擎标识变为 `ppocr-v6-small` 触发重扫；用户自选的识别模型（`components/ocr-own-rec`：`model.onnx`、可选 `dictionary.txt`、`.ready` 记原文件名）排在两者之前，引擎标识 `own-<文件名>-<大小>`，装了它就不再因日/韩在前退 Windows；韩语在前、日语在前且未装高精度模型、未装或失败退 `Windows.Media.Ocr`。
- **`OcrFiles` / `OcrPackage`**：`OcrFiles` 仅本地解析；`OcrPackage` 主程序持有、`std::jthread` 析构前退出，按 `resources/ocr/package.json` 验路径/大小/SHA256 全过才原子发布 `.ready`；截图插件经 `WS_COMPONENTS_DIR` 与 `show_ocr_setup` 共享，不增联网权。`OcrModel`（`OcrPackage` 的子对象）管高精度识别模型：单个 `.onnx` 直接从 ModelScope 固定版本地址下载（不是 Release 附件，不经 GitHub 镜像），大小与 SHA256 全对才暂存后整目录改名发布 `.ready`；装上即用（`PaddleOcr::load` 按自选 → 高精度 → tiny 加载，前者加载失败退后者并记日志），移除先删 `.ready`。自选模型由 `ocr::installOwn` 在工作线程先 `PaddleOcr::tryReadingModel`（只加载该文件并真读一行；模型元数据无 `character` 时用旁边同名 `.txt` 作字典，字数与输出类别不符即拒绝）通过后才复制进组件目录，失败不动现有模型。其他语言（`ocr::languages()`：韩文、东斯拉夫、拉丁、泰文、希腊文、天城文、阿拉伯文的 PP-OCRv5 rec 模型；含阿拉伯字母的行由 `ocrSayRightToLeft` 从视觉顺序换成阅读顺序，拉丁词和数字保持原序，字符位置随之重排；截图识别窗口的“识别语言”按钮用 `show_ocr_setup` 的 `{"row":"language"}` 打开该行，同一 ModelScope 固定版本，大小与 SHA256 写在代码里）由 `OcrModel::useLanguage` 下载校验后以原文件名交给 `ocr::installOwn`，占用的就是自选模型那一格：收据里的文件名对上列表即认作该语言（用户手动选同一文件也一样），所以一次只有一种、选了就不认中文；语言下载的进度与提示走 `languageBusy`/`languageStatus`，不占高精度那一行的 `busy`/`status`。设置里“高精度识别模型”“识别其他语言”两行在增强识别包未安装时也显示（`ready: false`，只说明先装什么）。
- **发布 OCR 运行库和公式模型**时在同卷改名。目录被短暂占用时最多重试 1.5 秒，最终失败记录 Windows 错误码。替换运行库失败后尝试恢复原目录，恢复失败时提示备份目录名。
- **`Download`**：`src/core/Download.*` 统一 GitHub 镜像序（`github-mirrors.txt`：`gh-proxy.com` → `ghfast.top` → 原站）与慢源/校验回退，不套用于带凭据/查询参数 URL、API 或任意站点；每个没给出文件的源各记一行日志（`Download: <文件名> from <主机> (source i of n) …`：状态码、错误码、收到的字节数和用时，或“太慢”“内容不对”），换源成功也记一行，调用方只拿得到最后一个源的回答，“下载失败”靠这些行看是哪一步（#603）；`cmake/Download.cmake` 共享同源与 SHA256 替换。

## 3. 剪贴板窗口、无焦点按键路由与 UIAccess 显示

### 3.1 窗口、排序、预览与定位

- **窗口与排序**：`ClipboardWindow.qml`（内嵌 `ClipboardPage.qml`）与启动器解耦共用云母主题。`pinnedFirst`（`state.order`，默认关）控固定置顶；分组内按 `clips.rank` 排，`ClipModel::setRows` 发 `rowsMoved`。非分组页 `RemoveAll`（`listedIds`）护固定与分组项；`Ctrl+A`（`selectListed`）第一次只选无分组的，它们已全选上或列表里只有固定/分组项时连固定与分组的一起选（导入的历史全在分组里，#682），底栏按 `ClipModel::keptLeft` 说还有几条；都支持 `Ctrl+Z`。窗口开在光标/指针旁被拖开时（`Placement::userMoved`）底栏给一次“记住这个位置”（`App::offerClipboardSpot`，最多 3 次，`state.ini` `Hints/KeepClipboardSpot`），点了改 `Clipboard/OpenAt=last` 并 `keepHere()`。单击展预览（`state.preview`/`previewWidth`，优先占 `Placement::roomRight`）。
- **页签行**：`ClipTabs.qml` 的页签（全部、文本/链接/图片/文件、固定与各分组）顺序和隐藏的内置页签存 `state.tabs`（JSON `{order, hidden}`）：`Clipboard::moveTab` 拖动换位（全部固定第一），`hideTab`/`restoreTab` 走页签右键菜单里按页签名写的“隐藏…”“显示…”（“隐藏”只在内置页签上，“显示”每个页签的菜单都有，`ShowTab + 序号`；分组不隐藏，靠“删除分组”；隐藏的正是“打开时显示”的那一栏时，该设置回“全部”）。`categoryList()` 先按 `order`、未列出的按默认次序补齐；选中的页签按 key（`m_categoryKey`）跟踪，页签增删或换位后仍停在原页签，没了才回全部。拖动只在松手时提交一次 `moveTab`（Repeater 重建不打断按住的手势）；拖动中页签本体隐藏，由 `ClipTabChip` 的副本（`clipTabGhost`）跟手，其余页签用 `Translate` 让位（`makeWay`，120 ms；布局位置不变，落点判断不抖），空出的位置就是落点；松手后副本先滑进空位（`settling`，120 ms，系统关了动画就直接落位）再提交。
- **按来源程序筛选（#598）**：`ClipMatcher` 把 `@词` 当作来源程序名。只有一个来源词且与历史中的程序全名相符时，`ClipStore::find` 在筛选分类和正文前先锁定这个来源（忽略大小写、半角和全角空格），选“微信”不会带出“企业微信”。部分名称和拼音仍可查多个来源。单独一个 `@` 不筛选但算“正在指定来源”（`namesSource`）。`Clipboard::refresh` 里 `refreshSourceChoices` 据此给出 `namingSource` 与 `sourceChoices`（`clipSources`：按最近复制排序、名字不分大小写合并、带条数与图标；`word` 为 `clipSourceWord` 生成的 `@名字`，名字里的空格去掉；已完整写出某个来源时列出全部以便切换）。`ClipboardPage.choosingSource` 为真时页签行换成 `ClipSources.qml`（复用 `ClipTabChip`，新增 `icon`），点击或 `Tab`/`Shift+Tab` 调 `Clipboard::chooseSource`（保留其余搜索词，点已选的即取消）；行菜单 `OnlySource` 走同一函数。两个属性随元对象自动同步到 UIAccess 显示进程，`chooseSource` 已加入其可调用名单。测试：`tst_clipboard::find`、`selectedSourceIsNotASubstring`、`--preview-results <目录> --navigation-workflows`（`clipboardSources`：真窗口里打 `@`、点标签、`Tab` 切换、右键菜单项）。
- **挂接与光标**：挂 Win顺 框用 `Placement::attach`（`boxside::above` → `Placement.above`、`clipboardBelow`、`DialogJump::setCompanions`），失焦排队复查隐藏。外部用 `Placement::attachNative`/`win::TextCaret`（`GetGUIThreadInfo` → `OBJID_CARET` → UIA `TextPattern2`），后两级 MTA 线程限 100 ms（UIA 300 ms，Chrome/Firefox 禁 UIA），失败退鼠标下 4 px。上方且开 `flipAbove` 按 `BottomToTop` 倒序贴光标。

### 3.2 无焦点路由（`KeyRouter`）与钉住

- **`KeyRouter`**：外部打开用 `_q_showWithoutActivating` + `WindowFrame::setNoActivate`（`WS_EX_NOACTIVATE`/`MA_NOACTIVATE`/`SC_MOVE`）保宿主焦点。开窗期独立线程挂 `WH_KEYBOARD_LL` 与鼠标观察，先 `CallNextHookEx` 让位改键工具，再经 `ToUnicodeEx`（标志 4）派给 `scopedFocusItem`（中文单按 `Shift` 触发 `shiftTapped`）。剪贴板面板内快捷键（`ClipboardKeys`，`Clipboard/Keys/<id>`，涵盖钉住窗口、预览、查找分组、贴到屏幕、固定、编辑、保存、备注、遮住内容）支持在 设置 › 剪贴板 › 快捷键 自定义；`App::startKeyRouting` 将生效的虚拟键组合表传入 `KeyRouter::customChords`，改键或清除后旧默认键自动放行回宿主窗口，界面按钮提示、右键菜单与 UIAccess 显示进程同步刷新。
- **掩码与钉住**：放行 `Win`/`Alt+Tab`/媒体键/`kOwnInput`；截留组合或单松 `Shift`/`Alt` 前补 `vkE8`（`Ctrl` 不补），收起留钩 ≤ 2 s 吞抬起；仅需 IME、开外部目标、Shell 弹出层或装钩失败才激活。钉住（`Clipboard::pinned`）置顶常驻；钉上这一下不动键盘（`App::clipboardPinnedChanged`：键留在原处，接着打字仍是搜索，和“打开时钉住”打开时一样，`--pin-typing-check` 守这条），粘贴、点别处、接管时再按热键（`Clipboard::dismiss`）才转 `releaseClipboard` 停 `KeyRouter`、窗口留着，双击实时取前台作 `m_target`，热键/点框经 `engageClipboard` 临时接管，不存盘；`Esc`、`Alt+F4` 走 `Clipboard::close`（先取消钉住再 `dismiss`），钉不钉住都关闭，“打开时钉住”（`Settings::clipboardKeepPinned`）下次打开再钉上。`tst_clipboardpinnedesc` 守这条。

### 3.3 UIAccess 独立显示进程（`ClipboardDisplay`）

- 叠放原生 Start/Search 上方启 `WinShun.exe --clipboard-display`，提前进专用入口仅载剪贴板 QML、预览与菜单；监听、库、插件与粘贴全留普通主进程。
- 两端经限长管道（`ClipboardDisplayProtocol.h`，`kMaxFrame` = 1 MiB）同步视图与白名单操作；图标由普通进程渲染 PNG，显示进程不载 Shell 图标提供器。交互窗 PID 由同会话显示进程核对（Session 0 无法解析），双端互核 PID，白名单环境防 Qt/QML 劫持；异常或便携版回退普通窗避开 Shell。
- **列表只同步一部分（`DisplayRows`，#609）**：显示进程的列表和历史一样长（`count`），但只持有两段行：开头 `kHeadRows`（128）行，以及视图要过的那一行前后（前 192、后 320，`clipdisplay::spans`）。读到没有的行时先给同类型的空值，并发 `rows` 请求（`DisplayRows::rowsWanted`，一次只发一个，收到下一次 `modelEnd` 后才再发）；离已持有范围的边缘不到 `kRowsAhead`（64）行时提前要下一段。主进程 `ClipboardDisplay::synchronize` 只序列化这两段，`modelBegin` 带 `revision`：条目增删或移动时加一（`listChanged`），显示进程据此重置视图，否则只对有变化的行发 `dataChanged`。`ClipModel::setRows` 在列表没变时不再建两个集合。

## 4. 粘贴、连按松开粘贴与文件导出

### 4.1 常规粘贴与自身输入框

- **`platform/Paster.*`（`ws::paste`）**：等修饰键松开（`modifiersDown`），监听线程写多格式；曾激活则 `activate` 还焦等 60 ms（无焦点收起直发），经 `sendPasteKeys` 发 `Ctrl+V`（mintty/PuTTY 发 `Shift+Insert`，见 `PasteKeys.h`/`PasteInput.h`）；已按修饰键只发主键；剪切文件再粘改复制。
- **粘贴版本校验**：监听线程在锁内记录写入序列号。Windows 关锁时可能为合成格式增加序号，只有所有者仍是本次写入的窗口才采用关锁后的值。还焦前及实际发键或发送 `WM_PASTE` 前核对版本，已被覆盖就取消这次自动粘贴并保留新内容。填上传窗口文件名的任务在工作线程再次核对。
- **`TextField.cpp`**：呼出前记 `Qt::ImEnabled` 选区，写剪贴板后文本经 `QInputMethodEvent`（`Selection` + `commitString`）写入支持 `Ctrl+Z`；文件填路径，不粘图。`App::eventFilter` 将单行框（`isOneLine`）多行粘贴去空行合成空格单行。

### 4.2 管理员代按粘贴与服务 UIAccess 安全边界

- **`platform/ServicePaste.*`**：普通权限发管理员窗 `SendInput` 受 UIPI 丢弃（`integrity::higherThanOurs`）。开 `Clipboard/PasteElevated`（默认开）时，后台发送 `OpenPaste{HWND, sequence}`，服务启 `--paste-keys <hwnd> <sequence>`（限 3 s）。`InputListener.cpp::pasteInto` 确认目标是本会话可见的前台顶层 High 窗，且剪贴板序列号仍相符，才发键。旧服务只支持无序列号请求，新界面提示手动粘贴，新服务兼容旧界面的请求。管理员“打开”框贴文件走手动粘贴。开关不防同用户进程内注入。
- **助手加固（`launchSessionHelper`）**：会话助手用非管理员用户令牌（`TokenIsElevated=0`）+ UIAccess + 高完整性运行（非 SYSTEM、无写他进程内存权），`helperEnvironment` 锁定系统目录、`Path`、`TEMP`/`TMP` 并删 `__COMPAT_LAYER` 防 `HKCU\Environment` 劫持。
- **提权对话框导航（`ServiceDialogNav`）**：`OpenDialogNav`（`--navigate-dialog`）双端字符串校验目录与单文件名（`isValidFolderRequest`/`isValidFileName`），服务不以 SYSTEM 碰路径；助手直调 `System32\UIAutomationCore.dll` `DllGetClassObject` 建 `CUIAutomation8`（绕过 `HKCU\Software\Classes`），本地化名经 `SHGetLocalizedName` + `svcloc::pathProtected` 以数据文件加载，除旧式无地址栏/AutoCAD 复核目录填 `\` 确认还原原名外不代按确定。

| UIAccess 能力 | 协议 / 能力位 | 请求方认证边界 | 并发与托管 | 降级 |
|---|---|---|---|---|
| 管理员双击监听 | `kCapabilityKeyListener` | 交互用户 ACL（禁低完整性/AppContainer/远程）+ 同会话 | 租约 + 心跳 | 本地 Raw Input |
| 提权对话框跳转 | `OpenDialogNav` / `kCapabilityDialogNav`、`kCapabilityDialogNavName` | `mayNavigateDialogs`（同目录或 `--installed-from`；其余 `kCapabilityDialogNavBesideOnly`） | 每 PID 限 1（`ERROR_BUSY`），Job | 复制路径 |
| 管理员代按粘贴 | `OpenPaste` / `kCapabilityPasteRelay`、`kCapabilityPasteSequence`（小版本 11） | 同 `mayNavigateDialogs`（非本份隐藏能力位，回 `ERROR_ACCESS_DENIED`） | 每 PID 限 1，限 3 s | 仅复制提示 |
| UIAccess 独立显示 | `OpenClipboardDisplay`（小版本 5） | `requesterIsWinShun`（同目录且路径/所有者受保护 `WinShun.exe`） | 租约 + Job + 双端 PID + 白名单环境 | 普通独立窗 |
| UIAccess 截图表面 | `OpenCaptureSurface` / `kCapabilityCaptureSurface`（小版本 9） | `mayNavigateDialogs` + 自身路径受保护；宿主限 `winshun.capture` 并注入真实插件 PID | 每 PID 限 1（`ERROR_BUSY`）、Job（限 1 进程）、双端管道 PID、仅覆盖非提权 Band>1 `ApplicationFrameWindow`、失活即自毁 | `Win+Shift+Enter` 退全屏 |

### 4.3 文件对话框粘贴与图片导出（`ClipFiles`）

- **文件对话框**：文件列表贴非管理员 `filedialog::Kind::Open`/`Legacy` 时，延迟 `ComWorker` 调 `setFileName`，`clipfiles::fileNames` 填带引号完整路径，不代按“打开”也不发 `Ctrl+V`。
- **`ClipFiles` / `DragOut`**：拖出与资源管理器粘贴统一在 `clipboard\dragged\<id>\` 生成含时间与 ID 的 PNG 副本（留至退出，崩溃残留启动清理）；多选按 `targets` 顺序整批准备（任一失败中止），左键仅复制，拖放停 `KeyRouter` 供 `Esc` 取消；各入口共用 `writeFor`。

### 4.4 按住快捷键连按，松开粘贴（`HoldToStep`）

- **交互与状态**：开 `[Clipboard] HoldToStep`（默认关）后，按住修饰键连按主键下移（忽略重复与方向键），全松粘贴；未步进满 `kHoldMs`（1 s）贴首项；`Esc` 取消。按住期间数字键组合（`hotkeysteps::numberChord`，钩子给 `Note::Number` 不结束按住）、单击行、`Ctrl/Shift+单击` 只挑不贴：页面调 `Clipboard::pickHeld`，`holdPicked` → `Hold::pick()`，松开按 Enter 的规则贴（`heldClips`：挑过且有多选贴多选，否则贴所在行）；左键按下未挑中行（松开后排队核对 `m_holdPicks`）、右键/中键、自身粘贴或拖出（`holdInterrupted`）结束按住（#539）。`HotkeySteps.h` 分 `Watch`（钩子线程按 `Sides` 产 `Note`）与 `Hold`（GUI 线程按序配对 `WM_HOTKEY`）。
- **`HoldWatch` 与 `PasteKeys/Guard`**：按住期于 `THREAD_PRIORITY_HIGHEST` 线程挂 `WH_KEYBOARD_LL`（不等 GUI、不写日志），吞 `Esc` 与主键重复，含 `Alt`/`Shift`/`Win` 时异步补 `vkE8`（`kOwnMask`），`drain()` ≤ 2 s。松开发键经 `paste::Guard`/`guardPaste`（`pastekeys::Guard`）协调手部按键（中途再按拦合成抬起并经 `agrees` 复核，无关修饰键先补 `vkE8` 抬起再按回，待 `pastePassing` 完卸钩）。
- **范围与兜底**：仅新开外部普通窗且首条 `WM_HOTKEY` ≤ 50 ms（`kArmWithinMs`）时装钩；管理员窗在前且开 `PasteElevated` 时、或从 Win顺 自己的输入框（`focusedField`）打开时，面板拿焦走 `OwnWatch` + `checkClipboardHold`，前者经服务代按，后者粘回那个框（`m_holdIntoField`，不另行收起面板）；管理员窗未开代按或无处可贴（资源管理器空白处）退 `m_browseHotkey`。`Clipboard` 用 `m_heldId`/`heldRow` 锚定；50 ms `Hold::poll` 管 1 s 提示与 150 ms 静默兜底。

### 4.5 收藏快捷键（`KeyChord` / `KeyPresser`）

- **存法**：快捷键收藏是 `Favorite::Kind::Command`，`command` 为 `winshun:keys/<组合键>`（`keychord::command`，规范写法 Win、Ctrl、Alt、Shift 再主键，按美式键位命名、不随布局），不升收藏文件版本；读入时清空工作目录与四个命令开关，`typedCommandKeyword`/`commandWords` 跳过它（只认完整关键词，不接参数）。旧版把它当命令跑只会唤起 `WinShunUri`（打开搜索框）。
- **按下**：`Launcher::keysRequested`（`App::m_launcherTarget`，打开启动器前的前台窗）与 `FolderMenu::keysRequested`（`m_hit.root`）→ `App::pressFavoriteKeys` → `KeyPresser`：`paste::usableTarget` 后 `activate`，每 10 ms 查目标已在前台（无目标则任一非本进程窗，1 s 超时）、非高完整性（`integrity::higherThanOurs` 拒，服务代按只按粘贴键不扩展）、修饰键与 `Enter`/`Space` 已松（1.5 s 超时），稳定 60 ms 后一次 `SendInput`（左侧修饰键，`MAPVK_VK_TO_VSC_EX` 扫描码，`kOwnInput`）；中途截断补发剩余抬起。失败一律通知原因，不改按别的窗口。
- **录制**：`FavoriteForm` 的 `HotkeyRecorder`（`keyMode`）经 `SettingsEditor.recordingHotkey` 启 `ShortcutCapture`（`Win` 组合可录），`ShortcutCapture::qtKey` 按 `LLKHF_EXTENDED` 区分小键盘 `Enter`、给小键盘键加 `Qt::KeypadModifier`；`FavoritesSettings::keysOf` → `keychord::fromQt` + `sendable`（拒 `Ctrl+Alt+Del`/`Num.`）。

## 5. 已知边界与相关测试入口

### 5.1 已知边界

- **多选与终端**：不支持图/文混贴或混拖，无“依次粘贴”；非 mintty/PuTTY 终端需手动粘贴。
- **自绘与跨权限**：不暴露光标/无障碍/UIA 的自绘程序退鼠标定位；无服务、旧服务或属另一份 Win顺 时，管理员双击、代按粘贴与提权跳转降级，Start/Search 退普通窗；未响应“幽灵”窗无法抢焦；管理员旧式框贴文件仅复制不代填。
- **热键与来源**：接管 `Win+V` 期间退出则原生 `Win+V` 暂失效；`ShortcutAgain` 未接入 `DialogBar::toggleFocus`；源仅给静态图不联网补动图；无可用 OCR 引擎留空待下次重试。

### 5.2 诊断与测试入口

- **诊断键**：`trigger`（`tap_from`/`listener_ms`/`queued_ms`）、`double-tap-near-miss`、`double-tap-dropped`、`idle-trim`、`key-helper`、`clipboard-hold-end`/`skipped`、`favorite-keys`（`outcome`/`reason`/`front_class`）、`Launcher: lost the front ...`。
- 剪贴板诊断包的近期读取记录打开耗时、累计持锁耗时与耗时至少 25 ms 的读取阶段，图片锁外解码从持锁计时排除。`clipboard-paste` 记录写入版本，普通发键和版本变化中止还记录发送前的版本。两处都不记录剪贴板正文或文件路径。
- **实跑探针**：`WinShun.exe --probe-runtime <dir> --favorite-keys-check`（隔离配置，`Ctrl+Alt+Shift+F17`，另一进程的 WinForms 窗记录收到的键）；`--preview-settings <dir> --keys-form` 录制与保存表单。
- **CTest（输入/剪贴板）**：`tst_favorites`（`keyChords*`/`shortcutFavorites`）、`tst_core`（`hotkeySteps`/`pasteKeys`/`pasteGuard`）、`tst_keylistener`、`tst_keyrouter`、`tst_clipboardkeys`、`tst_winkeys`、`tst_admintaphint`、`tst_service`、`tst_clipboard`、`tst_cliplifecycle`、`tst_clipselect`、`tst_clipimage`、`tst_clipfiles`、`tst_pinclipboard`、`tst_clipboarddisplay`、`tst_capturesurface`。
- **CTest（粘贴/OCR/下载）**：`tst_paster`、`tst_servicepaste`、`tst_servicedialognav`、`tst_pastefile`、`WINSHUN_TEST_NATIVE_DIALOG=1 tst_filepaste`（默认跳过）、`tst_ocr`、`tst_ocrpackage`、`tst_download`、`tst_download_cmake`。
- **实时验证夹具**：`docs/validation/issue277-20261111/`（管理员代按粘贴）、`docs/validation/issue287-20261111/`（按住连按粘贴）；其余早期验证与审计记录存于 Git 历史。
