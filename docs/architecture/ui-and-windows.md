# 界面、窗口与系统集成架构

本文说明 Win顺 的渲染管线、主搜索窗口、搜索面板、预览、收藏与设置界面，以及文件对话框、文件管理器、资源管理器和任务栏集成的当前架构设计与边界约定。

## 1. 渲染、字体、主题与语言

- **D3D11 + FreeType**：内置阿里巴巴普惠体 3.0 常规字库（`fonts/`，无 hinting）。FreeType 将中文横笔画对齐像素网格，但 Qt 软件渲染器会裁剪 FreeType 溢出笔画，因此 FreeType 必须配 D3D11；省内存模式（`software`）切回 GDI。`Settings::defaultRenderer` 按内存择优（≥8 GB 默认 D3D11）。
- **字体加载与防退化**：Qt 合成粗体（`Theme.fontStrong` 用 `Font.Bold`，FreeType 不合成 `DemiBold`）；非 ASCII 路径先读入内存再 `addApplicationFontFromData`；界面避免普惠体缺失符号防触发系统字体回退；`main()` 首句调用 `_setmaxstdio(8192)` 防 FreeType 耗尽默认 512 句柄。
- **主题与圆角/直角**：颜色令牌与 4 套风格（`fluent`/`brand`/`tactile`/`liquid`）见 [colors.md](../colors.md) 与 [themes/README.md](../../src/app/qml/themes/README.md)。`[Appearance] Corners` 仅在 Windows 11 生效（Win10 恒为直角）；`WindowEffects::setWindowCorners()` 加锁枚举全部已登记顶层窗口（含菜单、提示与非 Qt 预览页）统一设 `DONOTROUND` 或恢复原 DWM 偏好；任务栏框经 `Look` 消息同步。
- **窗口预热（Prewarm）与空闲图形回收（`WindowGraphics`）**：启动 1 s（启动器）、1.5 s（剪贴板）后隐身无焦点绘制首帧并隐藏，消除首次呼出冷延迟；拖放圆盘（`DropPie`）启动只注册 HWND 与 OLE 拖放目标，不再预热第 3 套 D3D11 设备；文件夹菜单（`FolderMenuWindow`）、行右键菜单（`ContextMenu`）、完整搜索面板（`Panel.qml`）以及剪贴板预览/文件预览/文字编辑器均按需创建，不在启动时预先构建。`ComWorker` 在首次 `post()` 时懒建 COM 线程。隐藏的常驻窗口（主搜索框、剪贴板）在隐藏 3 s 后由 `win::attachIdleGraphics` 调 `IDXGIDevice3::Trim()` 归还驱动缓存；次级窗口（预览、对话框栏、文件夹菜单、圆盘、提示窗及 `PopupReveal` 托管的菜单）在隐藏 3 s 后做驱动整理、满 60 s 释放 `QQuickWindow` 图形设备与场景图。应用切入后台满 60 s（`m_idleCacheTrim`）或手动点“现在就归还”（`App::giveMemoryBack`）时同步收紧缩略图/字形/像素图缓存并触发引擎 GC。
- **弹出窗口画好才现身（`PopupReveal`）**：菜单、名称提示、快捷键浮窗各是独立窗口、各有自己的图形设备，第一帧可能很慢；显示时先隐身，等这次显示的新帧画好再现身（2 s 兜底，慢于 150 ms 记 `popup-slow`）。菜单窗口做出来后随宿主窗口隐藏只关不毁（启动器、剪贴板、对话框栏）。
- **多语言（i18n）**：源码中文走 `tr()`/`qsTr()`，英文译文在 `src/app/i18n/winshun_en.ts`（`--target update_translations`），切换动态 `QQmlEngine::retranslate()` + C++ `retranslate()` 无需重启。

## 2. 主搜索框、搜索面板与预览

### 2.1 主搜索框（`Launcher`）

- **输入区内 Logo 与拖动**：主搜索、面板、剪贴板与对话框搜索栏统一内置程序 Logo；左侧 Logo 与顶部横条由 `WindowFrame::addHandle` 登记为拖动把手，`WM_NCLBUTTONDOWN` 经 `DragDetect` 区分拖动与点击。
- **类型条顺序**：“不限”固定在首位，其后为 `Settings::fileTypes` 的顺序，“文件夹”插在 `Results/FolderChipAt`（0 到类型数）处；类型条拖动（`TypeStrip` 内 `MouseArea` 里的 `DragHandler`，越过拖动距离才从 `MouseArea` 接管，点击不受影响）与设置页把手、上移下移都走 `Settings::moveStripChip`，`Launcher::setFileTypes` 按类型本身搬运已选类型和角标数量，只换顺序时不重搜。拖动中所有标签都显示（让位越过边缘的由视图裁掉），按住停在两端时逐个滚动；松手后标签按新顺序重建，`finishDrag` 先 `row.forceLayout()`，再从当前完整可见的第一个标签起滚到整标签位置并让松手的标签可见。离屏验证 `--preview-results <dir> --type-strip-drag` 与 `--preview-settings <dir> --file-types` 的鼠标经 `qt_handleMouseEvent` 走 `QGuiApplication`；直接 `sendEvent` 的 `QMouseEvent` 没有按下位置，`DragHandler` 会在按下时就误判越过阈值。
- **文件类型多选与大小**：`selectedFileTypes` 合并多选扩展名并与 `ext:` 取交集（文件夹与其他类型互斥）；扩展名 `*`（`kEveryFileExtension`，`Settings::fileTypeExtensions` 把 `*`、`*.*` 归成它）表示所有文件：多选里有它就是它，引擎 `withTypes` 只置 `ParsedQuery::filesOnly`（匹配器拒绝文件夹，其余同“不限”，单个词不去匹配所在文件夹名），`ext:` 照常缩小；`TallyMap::everyFile` 计数所有文件；插件 `filters.extensions` 与内容范围收到空列表（不限）；`Results/ShowFileSize` 复用 `ResultModel::SizeRole` 不访盘，面板文件夹列由 `FolderSizes` 后台遍历内存索引显示 `≈`。
- **拖拽出窗口（`dragout::drag`）**：`SHCreateDataObject` 构造完整 PIDL 列表并写 `CF_HDROP` 与 `Preferred DropEffect = Copy`；左键只允许复制/快捷方式（防同盘误移），右键允许移动以弹出目标拖放菜单；管理员拖给普通目标不受 UIPI 阻断；网络共享先探测 1.5 s 防卡界面。
- **系统右键菜单（`platform/ShellContextMenu`）**：GUI 队列异步弹出 `IContextMenu3`（`Shift` 带 `CMF_EXTENDEDVERBS`）；同目录多项经 `IShellItemArray::BindToHandler(BHID_SFUIObject)` 取其文件夹的菜单，跨目录多项经 `SHCreateDefaultContextMenu` 以桌面文件夹为父、各项绝对 PIDL 为子、首项的 `IQueryAssociations` 为关联建菜单（#464，资源管理器搜索结果的做法），以独立隐藏窗 `WinShun.MenuOwner` 作为外壳命令对话框属主防止启动器隐藏带走确认框；`shellcontext::watchKeys` 绕过中文 IME `VK_PROCESSKEY`。
- **行按键跟着后动的那只手（`PointerAfterKeys`）**：搜索框（`Main.qml`）、剪贴板（`ClipboardPage.qml`）和对话框搜索栏（`DialogBarWindow.qml`）各有一个 `PointerAfterKeys`。方向键、翻页、数字和字母直达、打字、换结果、窗口出现时调 `keysMoved()` 记下指针位置；按作用于一行的键（`Enter` 一族、`Ctrl+C`、`F2`、`Ctrl+O`、菜单键、预览键、剪贴板的 `Delete` 和动作键）时先 `takePointerRow`：`moved()` 在指针离开记下的位置不少于 `startDragDistance` 时给出位置，那一行先成为 `currentIndex`（高亮跟过去），再执行动作。悬停本身仍不改选中行（#174）；方向键（含 `→` 开菜单、剪贴板 `Ctrl+↑↓`）从键盘的行走；多选时按键仍归选中的几行，只有单行预览会把指针那行从多选里拿出来。剪贴板的动作键在匹配到动作后才取指针行，免得打字时每个字母都去改选中行。离屏回归 `--pointer-row-keys`（`tst_pointerrowkeys`）用 `PointerAfterKeys::setSource` 注入替身指针、`Launcher::setRevealer` 截下 `Ctrl+Enter`，不动真鼠标、不开资源管理器。
- **任务栏搜索框里的应用行（`Launcher::frequentApps`）**：只在站在任务栏上（`Placement::atTaskbar`）、没输入时显示，最多 6 个。`Results/HomeApps`（`frequent | favorites | none`，`Launcher::HomeApps`）决定内容：打开最多的（`ws::frequentApps`，先 Win顺 自己的历史，再 Windows 的 UserAssist；`Results/HomeAppsHidden` 里的启动路径不参与，“应用”标签的“常用”同样不列）、收藏夹里的应用（`Launcher::favoriteApps`，按收藏顺序，不依赖历史记录；一个都没有时保留这一行并写明怎么收藏）或不显示。这一行的菜单（图标或标题行右键、标题行右端的 ⋯、键盘停在图标上按菜单键或 `Ctrl+O`）复用行菜单的 `ContextMenu` 窗口，以 `homeMenuKey` 区分，条目来自 `Launcher::homeMenuItems`、执行走 `triggerHomeMenu`；选择经 `homeAppsChanged` / `homeAppsHiddenChanged` 由 `App` 写回设置。离屏回归 `--preview-results <dir> --home-apps`：用 Windows 自带程序当应用，窗口不透明度为 0 且不接鼠标，全程不打开任何应用。
- **普通权限打开边界**：管理员模式默认委托 Explorer `IShellDispatch2::ShellExecute` 打开文件/应用（防继承提权），仅 `Ctrl+Shift+Enter` 走 `runas`；无 Explorer 时用桌面外壳令牌启动，绝不静默提权。

### 2.2 钉住（`Ctrl+T`）、长文件名提示与对称调宽

- **钉住**：`Launcher::pinned` 设置顶且失焦/打开结果不收起（`Esc` 仍可收起，不写配置）；置顶与否由 `PinnedStacking` 决定：未钉住恒置顶，钉住时按 `Settings::pinnedOnTop`，但从它打开东西（`Launcher::dismissRequested`）后退出置顶层让被打开的窗口在前，自己重新成为前台（点击、快捷键、任务栏按钮）时恢复；打开后 20 s 以上才失去前台视为点了别处，按设置恢复置顶。预览窗用 `win::stackBy` 跟随启动器所在的层（`FilePreview::restack`），不单独置顶。从搜索框粘贴剪贴板条目不算打开，不让位。`Settings::keepPinned`（“一直钉住搜索框”，默认关）在启动和该开关变化时调 `setPinned`（`App::applySettings` 用 `m_keptPinned` 只认这一项的变化，别的设置变动不会把 `Ctrl+T` 临时取消的钉住改回去）。`--probe-runtime <dir> --pinned-stacking-check` 用真实 App 与探针自建窗口核对层级与该开关；失焦时再次触发呼出就地拉回前台不重算位置，且有搜索词时不重新搜索、不回到第一行（`Launcher::handleBroughtForward` 只发 `broughtForward` 让输入框取回焦点；重新搜索会把刚打开的文件排到前面，逐个查看结果时丢失位置；无搜索词时仍走 `handleShown` 刷新起始列表）；从任务栏打开后钉住则把输入区迁回启动器。未钉住时打开文件/文件夹记下时刻与当时的搜索词，60 s 内带同样的词再次呼出即在底栏提示 `Ctrl+T`（`Launcher::tellPinHint`，延迟刷新时等 `finishShownRefresh` 的搜索之后再说，否则被 `search()` 清掉）；`state.ini` 的 `Hints/PinAfterOpen` 计数，最多 2 次，钉住过一次即不再提示。
- **已打开标记**：`Launcher::markOpened` 在打开文件/文件夹（单个与多选；应用、起始列表不算）时把路径记进 `ResultModel::m_opened`（小写路径，`OpenedRole` → `ResultRow.opened`），与 `空文件夹`/`空文件` 共用文件名后的同一个标签（`nameTag`）。只在搜索词（`searchText()`，不含快速筛选）不变时保留，`search()` 发现词变了即 `clearOpened`；不落盘。
- **结果行按钮**：`Results/RowActions`（`RowActions.h` 定义可用名称与默认六个）决定行尾按钮显示哪些、什么顺序，经 `Launcher::rowActions` 到 `ResultActions.qml` 的 `order`；按钮仍由 `RowActionsPool` 借给行，全部预先建好，换顺序不新建也不重挂按钮：`sequence` 给出从左到右的次序，每个按钮的 `x` 由 `leftOf()` 按它前面正在显示的按钮算出，各按钮再按行的类型决定出不出现，字母直达按 `sequence` 取。旧的 `Results/DeleteButton=false` 读入时折算成去掉 `delete`，保存后删除旧键；默认值不写入文件。
- **打开即直达**（#494/#508）：`Results/LetterJump{Launcher,Clipboard,DialogBar}OnOpen` 三个开关（默认关，受 `Results/LetterJump` 总开关约束）经各控制器的 `letterJumpOnOpen` 到 `NumberHints.startOnOpen`。面板在“打开”时调 `NumberHints.opened()`：启动器是 `Launcher::shown`（含滑出途中被叫回、钉住时空框被带到前面，这两种 `visible` 不变），剪贴板是 `Clipboard::shown`，对话框搜索栏只认双击修饰键进入（`DialogBar::toggleFocus` 发 `enteredByKey`，鼠标点进框里照常打字）。之后等到 `listening` 且 `hasRows`（启动器不算收藏图块行；对话框栏取列表可见：它拿到按键后列表要稍晚才展开，等可能到来的点击，所以它的 `jumpEnabled` 在 `openPending` 期间也算真，否则这次打开会被当成“没有字母的列表”取消）才置 `jumping`，并记 `jumpedOnOpen`：此时 `Esc` 不被字母直达吞掉，照常关面板 / 回到对话框；轻按直达键或 `leave()` 清掉它。框里有字（启动器、对话框栏）、字母出来前按了非修饰键、`jumpEnabled` 为假（网格、面板、找分组）、或等行期间失去按键，都取消这次。
- **自动直达延迟**（PR #511）：`Results/LetterJumpOnOpenDelayMs`（0–5000，默认 0，读配置时夹到范围内）三处共用，经控制器的 `letterJumpOnOpenDelayMs` 到 `NumberHints.openDelayMs`。为 0 时照上面立即进入，不需要“已呈现”。大于 0 时从原生窗口真正露出来起算，每次打开只计一次：各窗口根的 `presentNumberHints()` → `NumberHints.presented()`，由 `App` 的 `showLauncher`/`revealLauncher`（解除 DWM cloak 后）、`uncloakClipboard`、`DialogBarVisibility::reveal` 与 `DialogBar::toggleFocus`（已露出时）、剪贴板独立显示进程自己的 show 调用；重复调用不重新计时，等焦点或等行也不重新计时。等待期间任何新的按键（单独按下的直达键除外，忽略按住不放的重复键；被输入法吃掉的按键 Qt 不发事件，由 `NumberHints` 里的 `OpeningKeys` 在等待期间用 GUI 线程的原生事件过滤器看本窗口的 `WM_KEYDOWN`/`WM_SYSKEYDOWN` 得知，不装全局钩子；`WM_IME_STARTCOMPOSITION` 是直接发给窗口的，Qt 不交给应用级过滤器，所以认它前面那次按键）、输入法开始组合（`inputMethodComposing`，包括空预编辑）、点鼠标（三个窗口最上层 z 1000 的透明层里一个被动 `PointHandler`：搜索框会接住按下，放在下层的处理器收不到）、露出后失去按键、启动器开始收起（`closing`）或关闭，都 `cancelOpen()` 取消这次，停手不重新计时；下次打开重新等。轻按配置的直达键则优先手动进入，不必等延迟。剪贴板交给独立显示进程后，源窗口的这次打开由 `cancelNumberHints()` 取消（显示进程那边自己等），显示进程失败回退到源窗口时不重新进入。`--preview-results <目录> --letter-jump-open` 逐项核对（含三个窗口里等待时点一下搜索框）。
- **长文件名提示与调宽**：`Elide.cpp` 保留文件名尾部做中间省略；`NameTip.qml` 为独立无焦点透传置顶窗（防被低窗裁切），`FileFacts` 后台补读创建时间（跳过 UNC）。行只在名字或文件夹被截断时才 `offer`；磁贴（`FavoriteTiles`、`ResultTile`）本身不显示位置和日期，悬停即 `offer` 并带 `essential`（名字是否被截断）：未截断的磁贴提示属“悬停提示”的“路径与详情”一类，开关关着时 `NameTip.offer` 不接，截断的照常显示。`WindowFrame::setSideSizing` 在左右 6 逻辑像素返 `HTLEFT`/`HTRIGHT`（不加 `WS_THICKFRAME` 防 Aero Snap），`Placement::beginSizing` 围绕中心对称调宽并存 `state.ini`。

### 2.3 异步缩略图与图标（`ThumbnailProvider` / `FileIconProvider`）

- `QQuickAsyncImageProvider`（`image://thumbnail`），独立 4 低优先级线程（空闲 15 s 回收）、LIFO 优先当前视口，排除文件夹、应用、网络/映射盘与云端占位文件（防触发下载）；优先查系统缓存（`SIIGBF_INCACHEONLY`，不运行处理程序，留在本进程）；缓存里没有的交给 `ThumbnailHost`：第三方缩略图处理程序只在 `WinShunExtract.exe --thumbnails` 子进程里运行（#551：一个会崩的处理程序曾带走整个 Win顺），一条重叠 I/O 双工管道、3 个 STA 工作线程，作业对象 2 GB 上限、关句柄即杀，空闲 60 s 退出；崩溃时子进程的未处理异常过滤器先回报出事的请求（异常码 + 模块 + 偏移），本次运行拒绝该类型，卡住 15 s 也拒绝，原因不明的退出两次才拒绝，每次运行最多启动 20 次。自有 48 MB 位图缓存 + 2 万条负缓存（`trimCache` 在应用闲置 60 s 后按 LRU 收紧至 4 MB，手动归还收紧至 2 MB，`ClipThumbnailProvider` 同理）；大图视图经 `GalleryThumbnailRole` 独立出图。主进程 `QThreadPool::globalInstance()` 上限收紧为 `clamp(核数/2, 4, 8)`（15 s 过期）。
- 图标（`image://fileicon`）同样是 `QQuickAsyncImageProvider`：缓存里有的在 Qt 图片线程上当场答复，其余交给自带的 3 线程池（进程内共用、永不析构）按请求顺序做，被取消的不做；每个提供器一份 8 MB 缓存（`shared_ptr`，引擎销毁后还在做的任务照常写回）。不在 Qt 图片线程上调外壳，是因为外壳调用可能永不返回（见踩坑“异步图片提供器”）。`FileIconProvider::image` 是同一查找的同步版本（剪贴板显示进程的图标请求、测试）。

### 2.4 搜索面板（`Ctrl+E`）、列管理、大图与内容详情

- **同窗切换**：复用窗口与状态；展开加 `WS_THICKFRAME`（`WM_NCCALCSIZE` 返回 0 保持无边框），收回先 DWM cloak 并待 `afterNextFrame` 再 uncloak 消闪烁。
- **铺满屏幕（`F11`）**：`Placement::togglePanelFill` 把面板铺到工作区（物理像素），`state.ini` 的 `Panel/Filled` 记住，下次进面板（`enterPanel`）照样铺满，自己的尺寸另存不动。窗口每次显示和显示器变化都会走 `restoreDisplayGeometry`：铺满时按当前工作区重新铺满，不放回自己的尺寸（#560）。`--probe-runtime <dir> --panel-fill-check`（`tst_panelfill`）用真实 App 核对各种打开方式。
- **筛选、快捷筛选与列**：大小与创建时间常驻 `FileIndex` 平行数组，排序筛选零访盘；`QuickFilter` 多选 AND（组内 `|` 为 OR）经 `Request::conditions` 传引擎不污染输入框；面板的“名称”三框（开头是/结尾是/不包含）由 `nameCondition` 拼成一条同样走 `conditions` 的字面量正则条件（`\A…`、`…(\.[^.]*)?\z`、`!regex:`），只在面板内生效；`PanelColumns` 管理 8 列显隐/顺序/宽度（名称列不可隐藏），每页 256 行续载；`Gallery` 共用 `ResultModel`，输入焦点留在搜索框保 IME 正常。
- **内容详情与报告（`ContentDetails` / `ContentReport`）**：`ContentDetails` 将 `DocText` 转为共享只读文本与行偏移，仅在面板内容范围激活，按文件身份+大小+时间缓存（总预算 32 MiB）；5 个子页 `Loader` 懒加载，`Ctrl+Shift+1…5` 切页；内嵌文档预览复用 `PreviewHost`。`ContentReport` 基于不可变快照用独立 `SearchEngine` 后台生成纯文本/CSV（防公式注入）/HTML/最小 OOXML `.xlsx`（miniz，无 Excel COM）及 GDI 打印。

### 2.5 文件预览（`Alt+P`、`FilePreview`、`PreviewHost`）

- **调度**：`PreviewWith=auto` 优先调用运行中的 QuickLook（命名管道）或 Seer（`WM_COPYDATA` + 200 ms 节流），否则启内置无焦点工具窗 `PreviewWindow.qml`（`PreviewPlacement.h` 优先左右空侧）。标题栏的放大键或双击标题栏切换 `FilePreview::enlarged`（存 `state.ini` 的 `Launcher/PreviewEnlarged`）：放大后不看文件想要的尺寸，`enlargedPreview` 取工作区整高，从搜索框宽度 40% 处（文件名列之后）盖到屏幕右缘，左侧更宽时改放左侧不遮挡；键盘仍归搜索框，换文件尺寸不变。窗口带系统缩放边框（`WindowFrame::setResizable`）：拖边得到的大小由 `SavedWindowSize` 的 owner-placed 模式存 `state.ini` 的 `[Preview] Width/Height`（整个窗口大小，逻辑像素；受“记住窗口大小”控制），经 `FilePreview::setUserSize` 成为之后每个文件的大小（`chosenPreview`：不超过所在空位、不小于 360×280），位置仍由 `placePreview` 贴着搜索框；双击边缘清除，回到按文件定大小；放大盖在它上面，还原回到它。换文件时已画出的文本/图片/文件信息保留到新文件读完或 250 ms（`reading()`；`kind`/`name`/`path` 说的是屏幕上那份，`isShowing` 说的是要的那份），不先清成空白；`Handler` 类文件读完即显示缩略图占位（只取系统已有的缩略图，否则图标），行停稳（`kFollowedHandlerWait`）后才启动预览程序，其弹窗画好后盖住占位。读取走 `ComWorker` 通道池（单文件阻塞 >2 s 切新线程，最多 4 条）。
- **隔离 STA 预览宿主（`platform/PreviewHost`）**：严格以 `CLSCTX_LOCAL_SERVER` 进程外加载系统 `IPreviewHandler`（防崩溃拖垮主进程），独占 STA 线程建无父无属主 `WS_EX_NOACTIVATE` 弹出浮层叠在预览区上；GUI 仅异步操作；10 s 卡死则丢弃线程并本轮拉黑该处理器；对 `Zone.Identifier` ZoneId 3/4 网传文件拒交 `IPreviewHandler`。

## 3. 收藏夹、自定义命令、网页搜索与设置

- **系统位置收藏**在收藏夹设置页添加，以 `Favorite::Kind::Place` 保存 `places.txt` 中「此电脑」和「回收站」的稳定标识。启动器和文件夹菜单从系统入口清单解析同一目标，文件夹菜单按「系统位置」类型过滤。
- **收藏夹、分组与列头排序（`Favorites`）**：独立存于 `favorites.json`（原子写盘，损坏留 `.bad`，高版本只读；v1 普通 / v2 含命令 / v3 含自定义图标 / v4 静默或管理员命令 / v5 插件功能 / v6 便携或程序文件应用 / v7 单层轻分组 `groups` 与每项 `group`），启动器、对话框与拖放圆盘共用。关键词优先级：**网页 > 收藏 > 插件**。单层分组可选（无分组时全部入口零视觉变化，最多 32 组，删组只将项退回未分组）：设置页按分组筛选、上下文自动归组、改名/排序/删组与编辑表单选组；启动器空框在图标平铺（`FavoriteTiles`）与列表模式共享 `FavoriteGroupStrip` 胶囊筛选并记住上次选中组（`state.ini` `Search/FavoriteGroup`），支持拖图标到胶囊归组，输入文字时始终搜全部且支持按分组名/拼音匹配，星标菜单（`Alt+B`）分段加不可点击 `heading`；文件夹菜单未分组项置顶直达、自定义分组作级联子菜单（优先于未分组应用的折叠块，过滤为空自动隐藏）；对话框搜索栏在 `全部` 视图以标签注明分组、在 `收藏` 快捷视图显示分组胶囊；拖放圆盘维持 8 格平铺分页。设置页四列排序前自动保存 `manualOrder` 供恢复默认，并提供内置可按名称/拼音/缩写筛选的“添加应用”列表与独立程序文件选择；向管理员设置窗拖入走 `WM_DROPFILES`（`FileDropTarget`）。启动器空框图标平铺（`FavoriteTiles`）支持悬停 `NameTip`、页头 `+` 快捷管理入口、跨行拖动边缘滚动与 `NoStartList` 下回收底部保留行高。
- **插件功能收藏（`Favorite::Kind::Plugin`）**：路径与插件行相同（`winshun-plugin:<插件>/<命令>/<条目>`），所以列表里两者是同一行。插件在 item 上写 `favorite: true` 才可收藏；Win顺 自己的命令提示行（`#hint`）总是可收藏。`favoriteOf` 保存 item，连同图标、`open`/`search`/`setQuery` 和当时 Enter 的动作 id；`subtitle`、分数、日期这类会过时的字不保存，item ≤16 KB。行由核心的 `pluginFavoriteRow` 先粗建，`Launcher::showRows` 再用 `plugin::fillFavoriteRow` 按插件现状补齐：插件名、`toRow` 的打开方式和动作（记下的动作排第一）；命令收藏补上当前关键词作为 `setQuery`；插件停用、卸载或命令消失时标 `missing`。`Merge` 不更新、不删除收藏行，也不把同路径的回答再插一行，收藏行也不占推送配额。执行时 `pluginWords` 为空，`item` 原样回传。文件夹菜单把它归在“命令”一类，经 `FolderMenu::pluginFavoriteRequested` 交给 `Launcher::performPluginFavorite` 执行；命令收藏则打开搜索框并填好关键词。窗口不在屏幕上时，动作失败和 `notify` 走 `Launcher::unseenNotice`，以系统通知显示。设置页的收藏行不显示“打开”（按键类插件功能会作用在设置窗口上）；离屏检查用 `--preview-settings <dir> --plugin-favorite`（已装和已卸载的插件各一行，以及编辑表单）。
- **自定义命令与图标**：`Favorite::Kind::Command` 先展开环境变量再将用户输入作为单一参数替换 `{query}`（不经 cmd/PowerShell，搜索与导入绝不执行）。图标存 ≤128×128 PNG data URL，解码与提取在 `QThreadPool` 异步执行。
- **网页搜索（`winshun.web`）**：官方零代码宿主插件（`webSearch: true`，配置存 `[Plugin.winshun.web]`），拒绝 `file:` 协议。站点图标（`SiteIcons`）后台经 WinHTTP 拉取，严禁 WIC 解码（仅 Qt PNG、手写边界校验 ICO 与 `SvgIcon`——限 64 KB、拦外部引用、禁动画），按对比度自动加反色底板；搜索建议（`WebSuggester`）150 ms 防抖、1.5 s 超时、2 分钟缓存。
- **首次引导（`OnboardingWindow`）**：`Settings::load` 先读 `Setup/Completed`，未完成时 `App::start` 仅创建两页纯草稿引导窗，**不初始化**索引/剪贴板/插件；`Settings::saveChecked` 落盘后才进入 `startRuntime`。
- **设置搜索与开机自启**：`SettingsSearch` 直接匹配各 `SettingRow` 绑定文本，无静态清单维护负担；内置功能卡片（`BuiltinCard.qml`）统一开关可选内置模块。开机自启统一用登录计划任务“WinShun”（普通模式 LUA，管理员直读才用最高权限）。

## 4. 文件对话框集成

### 4.1 无注入原则、线程与权限边界

- **无 DLL 注入**：完全依靠 WinEvent、窗口消息、COM/Shell 与 UIA 驱动外部对话框。
- **钩子与后台线程**：`SetWinEventHook(EVENT_SYSTEM_FOREGROUND)` 留在 GUI 线程（拖动/缩放期间隐藏 `DialogBar` 防拖慢）；跨进程查询与对话框操控均在独占 STA `ComWorker` 顺序执行（`DialogJump` 1 条，`DialogBar` 2 条——建议与路径补全隔离）。
- **UIPI 边界**：普通权限遇到管理员对话框时不发跳转消息、不注册 `Ctrl+G`、不自动跳转、不调整大小（无索引服务助手时仅提供搜索与复制路径；有服务助手时经 `DialogNav` 代理）。

### 4.2 `DialogJump`、`FileDialog` 与 `DialogBar`

- **`DialogJump`**：仅在同权限受支持对话框在前台时按需 `RegisterHotKey(Ctrl+G)`；自动跳转（默认关）跟踪“文件管理器 → 对话框”切换并防重复跳回，隐藏复用型对话框（如 Qt/WPS）时重置已见状态；WPS 冷启动 UIA 探测去重且未就绪不永久缓存，按需单次重试。
- **`FileDialog`**：支持现代 `#32770` 地址栏（无地址栏回退文件名框）、XP 传统对话框、`SHBrowseForFolder`（`VirtualAllocEx` + `BFFM_SETSELECTIONW`）、WPS `KcfdFileDialog`（UIA）、Inno `TSelectFolderForm`（仅写框不回车）、AutoCAD/AutoCAD LT、Bandizip/7-Zip/WinRAR 路径框、用户自定义规则（`dialogs.json`）及 Blender 官方扩展命名管道。Tessoa 接管后的自绘打开/另存为窗口由 `isTessoaPicker` 认出但不属任何 `kind`（无法驱动）。完整兼容清单见 [dialog-compatibility.md](../dialog-compatibility.md)。
- **`DialogBar`**：无焦点置顶工具窗，**不挂外部对话框为 owner**（防合并输入队列），通过 `win::followDialog` 维持 z 序；`roomAlong` 优先下方、不足放左右，必要时异步调整对话框尺寸腾位（每框仅一次）；空框工具栏在“更多”左侧提供“收藏”（`ph:star`，`Alt+B`）与“最近”（`ph:clock`，`Alt+R`）快捷视图切换（受“常用位置里列出的内容”与历史开关约束，无条目或关闭对应来源时隐藏），切换后仅列该来源且不跨源去重（“最近”展示最多 20 条，混合视图保留 10 条上限），打字自动退出视图进入正常搜索；通过搜索框跳转的目标会写入 `History` 并即时置顶至“最近”，`RecentFolders::mergeRecent` 按真实访问时间戳合并 Windows 最近目录与 Win顺 历史（同时间戳优先 Win顺，无时间戳旧记录排后，对话框栏与文件夹菜单共用）。搜索范围三档（设置页“搜索的范围”，`dialogbar::searchScope` 定请求）：默认整个电脑（#507：多用于换目录，不读对话框路径）；`DialogBarFolderFirst` 当前文件夹优先（`Request::currentFolder` + `ownBox`：收藏关键词、收藏置顶与同音近似照常，`dialogbar::arrangeFound` 按收藏 → 当前文件夹 → 其他位置分段再各自排类型；上限 100 条时其他位置可能排不进）；`Ctrl+Shift+D`（`DialogBarFolderOnly`，切回时回到前两档中选定的那档）仅搜当前目录；另有路径实时补全。转不过去的窗口（无服务的管理员对话框、Tessoa 自己的窗口）进入只复制模式：`copyOnlyHint` 决定提示语，选中结果只复制路径；`App::adminDialogFront` / `App::tessoaPickerFront` 负责日志、诊断记录与一次性通知。

### 4.3 `FileManagers` 支持矩阵

`Ctrl+G`、自动跳转与建议按 Z 序枚举各类文件管理器（`filemanager::openFolders`），最后到过前台的那个文件管理器窗口（`DialogJump::follow` 经 `filemanager::noteUsed` 记下）若已被最小化或隐藏，它的当前文件夹排最前：最小化的窗口被 Windows 排到 Z 序最底、收进托盘的窗口不可见，只按 Z 序会取到别的窗口的文件夹（#561）；窗口还在屏幕上时仍以 Z 序为准（刚打开就在最前的窗口不一定有前台事件）。`Ctrl+G` 再按一次时，对话框若还在上次送到的文件夹（`m_sentTo`，自动跳转也记），就去列表里的下一个，循环（`jumptargets::next`，#553；`tst_jumptargets`、`tst_shelllaunch` 的 `totalCommanderUsedLastComesFirstPutAway`、`--dialog-live-check --jump-round`）。打开/定位统一以**普通权限**执行：

| 文件管理器 | 读取当前文件夹 | 打开 / 定位 | 关键边界 |
|---|---|---|---|
| **资源管理器** | `IShellWindows` + `IShellBrowser` 取 `SIGDN_FILESYSPATH` | `IShellDispatch2` / `SHOpenFolderAndSelectItems` / `Navigate2` | 跳过主页、此电脑、搜索等虚拟视图 |
| **Total Commander** | `WM_USER+50` 查焦点栏与路径栏文本 | `/O /T /S /L="路径"`（定位文件夹加 `/P`；焦点栏已显示该文件夹时不加 `/T`，只挪光标） | 仅读左右两栏当前视图 |
| **Directory Opus** | 普通权执行 `dopusrt.exe /info <xml>,paths` | `dopusrt /acmd Go … NEWTAB=findexisting,tofront`；定位用 `OPENCONTAINER`，等命令落到的标签显示该文件夹后 `Select "名称" EXACT DESELECTNOMATCH` 只留它 | 无窗口时不查 |
| **XYplorer** | 串行 `WM_COPYDATA` 发 `::` 脚本收全标签；无应答回退地址栏 `Edit`（含常见特殊目录名），提权/隐藏地址栏回退窗口标题 | `seltab`（已在最前则不切）/ `selectitems` 后滚入视野（详细信息视图 `topindex()` 居中，其他视图 `sel '+0'`）/ `focus 'XY'`；未运行时 `/select=` + `/script=\|…\|` | 匹配 `XYplorer*.exe`（含 Free/64 位/便携，排除 `XYcopy.exe`）；管理员主程序需 `ChangeWindowMessageFilterEx` |
| **Pulse** | `FILE_SHARE_DELETE` 读 `session.json` 按位置匹配 | `pulse.exe <路径>` | 会话文件每 ~3 s 刷盘 |
| **OneCommander** | `ComWorker` UIA 读 `CurrentPathGet` + `Tabs*.json` | `-o <路径> -newtab` / UIA `CurrentPathSet` | 不碰剪贴板与焦点 |
| **Arke** | 向 `ArkeWindow` 发 `WM_COPYDATA`（`dwData` = `"ARKE"`，UTF-8 JSON `state`，`selection:false`），同步回到我们的消息窗口；一次应答含全部窗口、标签与分栏 | 同一接口的 `open`（`new_tab`、`select`）；没有窗口时 `arke.exe <路径>` | 需 Arke 0.11+；只取 `kind` 为 `folder` 的分栏；便携版按运行过的位置记住；Arke 以管理员运行而 Win顺 不是时系统拒发 |
| **Rustyfiles** | `ComWorker` 连命名管道 `\\.\pipe\rustyfiles-state-<小写用户名>-<会话号>`（只出不进：连上即回一份 JSON 后断开），核对服务端进程号属于该窗口；`active` 窗口在前，`active_tab` 的 `path` 为当前、`other_path` 为另一栏，只取 `kind` 为 `folder` | 不作打开方式（无命令行选中接口） | 需用户在它的“设置 › 高级”开 “Let scripts read the open folders”：关着时管道不存在，关过又开回 `{"enabled":false}`，两者都经 `setRustyfilesOff` 回调每次运行记一次日志、首次弹通知（`Launcher/RustyfilesStateHinted`）；它自己的打开/另存为接管窗不可驱动 |

## 5. 资源管理器与任务栏集成

- **直接打字搜索（`TypeToSearch`）**：高优先级、关闭省电节流的单低级键盘钩子线程，仅在前台为受支持窗口时挂钩，同步轻判断、暂存按键并在启动器获焦后带 `kOwnInput` 按序重放（保 IME 组字）。覆盖：
  - **开始菜单**（`SearchHost` 等，发 `Esc` 关闭开始菜单）；
  - **资源管理器**（焦点为 `SHELLDLL_DefView\DirectUIHWND` 且非菜单；`FolderTyping` 支持 `first`/`only`/`level`，`Ctrl+Shift+D` 轮换；打开文件夹原标签页 `Navigate2` 跳转；上下键浏览的直接子项在原标签页 `SelectItem` 同步选中（鼠标移到另一行后跟那一行：`Main.qml` 的 `rowPointed` 按 `PointerAfterKeys.moved()` 报给 `Launcher::pointRow`，`keysTookOver` 或鼠标离开那一行时报 -1 回到键盘的行，所以框住的始终是 `Enter` 作用的那一行），并由 `win::SelectionMark` 框出（#548：资源管理器不在前台时它自己的选中只是淡灰）：`folderview::explorerSelectedItem` 用 UIA 在 `UIItemsView` 的 `SelectionPattern` 取唯一选中项的 `BoundingRectangle`，裁到文件列表并让开列标题，分层、鼠标穿透、不激活的窗口插在资源管理器根窗口正上方（启动器之下），每 250 ms 在 `m_typingWorker` 上重查一次跟随滚动和移动）；
  - **Directory Opus**（焦点在文件窗口 `dopus.filedisplay` 或 `dopus.iconfiledisplay`，仅拦字母与无 Shift 数字）；
  - **OneCommander**（钩子初筛 + `ComWorker` UIA 确认 `AutomationId="flb"`，2 s 焦点缓存防侧栏打字卡顿）；
  - **桌面**（按 Windows 桌面拓扑通用识别，不硬编码第三方整理软件名单：`folderview::desktopHostOf` 覆盖原生 `Progman`/`WorkerW`（含隐藏图标与动态壁纸拆出的 `WorkerW`）及通过 `SetParent`/`GW_OWNER` 挂载到桌面层的整理软件画布/收纳盒（排除对话框、置顶窗与常规标题栏窗）；原生外壳桌面 0 延迟触发且同时支持桌面 `Ctrl+V` 粘贴为文件，第三方桌面挂载窗先做钩子快筛（菜单、`hwndCapture`、`hwndCaret`、标准编辑框类）再由 `ComWorker` UIA 核对非可编辑文本/菜单并复用 2 s 焦点冷却回放，防误伤桌面便签与改名框）。
- **文件夹菜单（`FolderMenu`）**：空白处左键双击 / 中键（`FolderViewHit`）或全局热键（`FolderMenuHotkey`）触发，无焦点弹窗，按键由 `KeyRouter(Policy::Menu)` 路由。
- **拖放圆盘（`DropPie` / `DropPieHelper`）**：按住文件或拖放途中按扫描码 `0x29` 键触发，每页 8 个文件夹收藏，`Tab` 翻页（动态热键）；管理员主进程自动交由普通权限辅助进程 `DropPieHelper` 运行。在胶囊或子文件夹行上停 350 ms 逐级展开子文件夹列（#463，`DropPieColumn.qml`）：计时、菜单瞄准（`kAim` 150 ms）与 `FolderMenu::subfolders` 后台读取同文件夹菜单，列几何与命中、瞄准三角、来处与列之间的凸包在 `PieGeometry`（`tst_piegeometry`）；超长列以上下条带悬停滚动（拖放中没有滚轮）。窗口覆盖所在屏工作区，列出现时不改窗口（可见时改窗口会闪一帧挪位的旧画面），离开圆盘与各列的范围即收起；离屏检查 `--preview-results <dir> --drop-pie-columns`（含模拟 DragOver 的停留、瞄准、滚动与收起）。`PieDrop` 替换 Qt `IDropTarget`（不用 `IDropTargetHelper`），优先读 `CFSTR_SHELLIDLIST` 防压缩软件同步解压阻塞；磁盘文件走独立 STA `IFileOperation`（支持撤销，返 `DROPEFFECT_NONE` 防源误删），虚拟项转交目标文件夹原生 `IDropTarget`。状态行外侧（贴屏幕底边时在上方）的“收藏”胶囊（#505）由 `DropPie::refreshStar` 按拖入项定为收藏 / 取消收藏（全部已在收藏里才取消）/ 不可用（非磁盘项、超过 `kMaxStarItems` 10 项），松开时只改收藏、返 `DROPEFFECT_NONE`；新文件夹胶囊等圆盘收起后再换上（`m_nextFolders`），不在确认提示期间重排。辅助进程不自己写收藏：它把 `FavoriteRequest`（`writeFavoriteRequest`，只有路径和是否文件夹）写成共享目录里的 `favorite-request.json`，主进程 250 ms 轮询时读走、删掉，按 `readFavoriteRequest` 只收绝对路径的文件和文件夹（最多 100 项）重建收藏，命令等其他种类无法经此注入；离屏检查 `--drop-pie-favorite`（`tst_droppiefavorite`），中转由 `--drop-pie-check` 覆盖。
- **粘贴为文件（`PasteAsFile`）**：普通权限 `WinShunSearch.exe` 实现，提供右键背景菜单与 `TypeToSearch` 资源管理器/桌面 `Ctrl+V` 拦截（仅 `IsClipboardFormatAvailable` 判断有文本/图片且无文件），自动识别类型与编码落盘并进入 `SVSI_EDIT` 改名。
- **任务栏集成（`TaskbarSearchBox` & `WinShunSearch.exe`）**：
  - `TaskbarSearchBox` 支持 Windows 10（1809+）与 Windows 11，为 `Shell_TrayWnd` 的 Direct2D 分层子窗（真实输入与 IME 仍在启动器，同步绘制与光标定位），固定停靠在任务栏空端、三档自适应（完整框 / 紧凑框 / 图标+标签 / 仅图标），兼容 Windows 10 原生任务栏与 StartAllBack / ExplorerPatcher 经典任务栏；采用独立窗口线程、MTA UIA 测量线程（事件驱动防抖）、`DwmFlush` 节拍线程与主线程四线程隔离。Windows 10 原生任务栏图标恒靠左时隐藏“搜索框位置”，并按系统差异在“隐藏任务栏上的 Windows 搜索”提示进入 `ms-settings:taskbar`（Win11）或右键任务栏“搜索 › 隐藏”（Win10 / 经典任务栏）。
  - `WinShunSearch.exe` 为无 Qt 普通权限固定按钮进程，经中完整性命名事件切换启动器；`Win+S` 接管期间代注册 `Win+Shift+S` 并以普通权限拉起 `ms-screenclip:///`。

## 6. 相关测试与预览入口

- **单元测试**：`tst_displaygeometry`、`tst_filedialog`、`tst_dialogrules`、`tst_pathbox`、`tst_dialognav`、`tst_piegeometry`、`tst_pielabels`、`tst_pastefile`、`tst_foldermenu`、`tst_searchtyping`、`tst_taskbarroom`、`tst_favorites`、`tst_websearch`、`tst_websuggest`、`tst_svgicon`、`tst_contentdetails`、`tst_shelllaunch`、`tst_settings`。
- **离屏预览与探针**：`WinShun.exe --preview-settings`、`--preview-results`（含 `--file-gallery`、`--content-pane`、`--drop-pie-pages`、`--style-buttons`、`--search-logo`、`--dialog-rule-settings`、`--home-apps`）、`--probe-runtime`（含 `--onboarding-probe`、`--settings-motion-check`），均应带 `--renderer d3d11`。
