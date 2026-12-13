# 截图、标注、录屏与演示架构（winshun.capture）

`winshun.capture` 是 Win顺 的官方常驻插件，集中提供截屏框选、矢量标注、智能打码、屏幕贴图、图片再编辑、文字识别与翻译、竖向/横向长截图、区域录屏（MP4/GIF）以及桌面演示白板能力。核心纯逻辑与多媒体管线位于静态库 `src/capture/`（`wscapture`），插件入口、宿主协议、配置与 QML 界面位于 `src/capture-plugin/`。

## 1. 进程与插件结构

### 1.1 双二进制设计与共享宿主 Qt

插件采用**无 Qt 启动桩 + 共享宿主 Qt 的应用 DLL** 两段式结构，避免在插件包内重复分发 Qt 运行时：

- **`WinShunCapture.exe`**（`src/capture-plugin/stub/main.cpp`）：静态链接 CRT、不依赖 Qt。启动时从 `WS_APP_DIR`（或 `--app-dir`）定位主程序目录并校验 `Qt6Core.dll`，调用 `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` 与 `AddDllDirectory(appDir)`（不搜索 `PATH` 与当前目录），随后加载同目录 `WinShunCaptureApp.dll`，按启动参数分派到三个导出入口：
  - `winshunCaptureMain`：常规常驻插件主入口。
  - `winshunCapturePreview`：`--preview-*` 离屏与独立验证入口。
  - `winshunCaptureWorker`：`--recording-worker` 录屏隔离工作进程入口。
- **`WinShunCaptureApp.dll`**：静态链接 `src/capture/`（`wscapture`），编译内置 `src/capture-plugin/qml/` 与复用的 `src/app/qml` 基础控件为插件自有 `WinShun` QML 字节码模块。

### 1.2 宿主协作、配置与热键

- **插件生命周期与协议（`Protocol` / `CaptureApp`）**：`package/plugin.json` 声明为 `resident` + `eager`、`normal` 沙箱、不空闲退出（`idleExitSec: 0`）、内存限额 2048 MB。宿主与插件经 stdio JSON-RPC 通信：
  - 宿主下发：`appearance`（外观与字体快照）、`trayMenu` / `menu`（托盘“截图”子菜单）、`picture`（剪贴板与启动器图片的“贴到屏幕”“编辑”）、`showSettings`（打开 `CaptureSettingsWindow.qml`）、`clipboard-write`（主程序一次复制的写入开始与完成；贴图等到写入落定再读剪贴板，贴的是这次复制的图，而不是它之前还在剪贴板里的那张）。
  - 截图设置里的快捷键由宿主通过 `hotkey` 通知插件，旧宿主下由插件自行注册。插件卡片快捷键、收藏、手势与搜索结果共用 `action`。插件回复 `hide` 后，若宿主明确传入 `launcherVisible: false`，就立即执行。搜索框可见、正在退场或旧宿主未传时，留出 200 ms 让搜索框收起。托盘菜单另走 `menu`，单独等待菜单退场。
  - 插件上报与调用：`winshun/hotkeys`（上报自持快捷键，使主程序让出冲突键），以及 `clipboard_add_image`、`translate_text`、`web_search` 等宿主工具。截图历史（关键词 `jt`）由主程序 `clipboard.db`（`clips.screenshot` 与 `projects/<id>.wsedit`）统一承载。
- **配置持久化（`CaptureSettings` / `CaptureOptions`）**：读写 `%LOCALAPPDATA%\WinShun\plugins\winshun.capture.data\capture.ini` 的 `[Capture]` 段，涵盖热键、游戏和全屏程序里按截图快捷键的方式、保存目录、工具条隐藏项、鼠标动作、智能打码开关与自定义词、选区尺寸预设（`SizePresets`）、录屏参数与 `Capture/Keys/<id>` 自定义键位（`CaptureKeys`）。
- **游戏里的截图快捷键（`GameGuard.h` / `RawKeys`）**：设置“游戏和全屏程序里按截图快捷键”为“再按一次”或“不响应”时，游戏（或盖满显示器的程序，`shortcutGuarded`）在前台期间截图类快捷键不注册为热键，游戏照常收到按键；“再按一次”改由 `RawKeys` 用键盘 Raw Input 旁听，第一下出“再按一次”提示，提示还在时第二下才开始截图。离开游戏后重新注册。细节与实跑见 [pitfalls/input-dialogs-and-explorer.md](../pitfalls/input-dialogs-and-explorer.md)。
- **热键与 PrtScn 接管**：`CaptureApp` 的独立消息窗口用于热键占用检测和兼容旧宿主。接管 PrtScn 时修改 `Control Panel\Keyboard` 并广播 `WM_SETTINGCHANGE`，原值记入 `PrintScreenBefore` 以便关闭时恢复，并经 `RegistryWatch` 与 `printscreen::RetakeLimit` 防止外部覆盖引发死循环。
- **运行期健康与内存策略**：
  - **按需初始化与段堆（`resources/plugin.manifest`）**：插件启动时仅建立协议与热键监听（全局 `QThreadPool` 限 2–4 线程、15 s 过期）；启动 3 秒后（`Capture::prewarm`）在屏幕外不可见地加载 UI 字体（`Alibaba PuHuiTi` / `Phosphor`）、以 **16×16 占位图与 16×16 窗口**预建各屏遮罩并完成 QML/着色器预热（启动时不抓整屏位图、不建整屏交换链、不初始化 WGC 设备）；预建遇到截图或录屏进行中会顺延。截图结束后遮罩保留窗口与 QML，不留整屏缓冲：
    - **缩小**（`shrinkOverlay`）：预建与每次截图结束的收尾帧都在 cloak 状态下把窗口缩成 16×16 再画，交换链的两块后台缓冲和深度缓冲随之缩小；下次 `show()` 用 `placeOverlay` 放回整屏，第一帧前 Qt 已拿到新尺寸，交换链只做 `ResizeBuffers`（几毫秒）。
    - **交还驱动缓存**（`trimOverlayGraphics`）：遮罩隐藏 1.5 秒后（期间再次截图则跳过），对每个遮罩的 D3D11 设备做 `ClearState()` + `Flush()` + `IDXGIDevice3::Trim()`。Qt 释放的冻结图纹理和整屏缓冲原本留在驱动的缓存里：两屏（4K + 2.5K，NVIDIA）实测截图后专用显存从 263 MB 降到约 25 MB、共享从 53 MB 降到约 2 MB、提交内存降约 185 MB。遮罩隐藏后渲染线程空闲（`hide()` 已等它处理完），故在 GUI 线程调用。
    - **闲置释放设备**（`releaseOverlayGraphics`）：未曾截图的启动预热在 `trimOverlayGraphics` 后 **15 秒**即释放；真实截图后默认 **2 分钟**（`setGraphicsKeptFor` 可自定义）无新截图时，关闭 `persistentGraphics` / `persistentSceneGraph`、调 `releaseResources()` 并重置 `m_grabber`（连同 HDR WGC 设备），释放全部设备、交换链与场景图并回调 `reclaimMemory()`（同步执行 QML GC、`trimComponentCache()`、`PhosphorGlyph::clearMaskCache()`、`QPixmapCache::clear()` 与 `IdleTrim::freed()`）；下次截图重建设备约 0.35 s，`show()` 重新设为常驻。
    - 可执行桩嵌入 `SegmentHeap` 清单（同 `WinShunOcrSearch` / `WinShunDevTools` / `WinShunGestures`），释放大块图像/OCR/QML 内存后可归还提交内存。
  - **`IdleGraphics`（`releaseIdleGraphics`）与设置页卸载**：编辑、OCR、公式、设置、长截图、录屏、演示窗口在隐藏满 20 秒后关闭 `persistentSceneGraph` / `persistentGraphics`、调用 `releaseResources()` 并回调 `reclaimMemory()`；设置窗同时卸载各标签页（`CaptureOptions.unloadTabs()`），再次打开时按当前页重建；截图遮罩按上一条策略在短时间内保留设备并在闲置后释放。
  - **`IdleTrim` 与 `HotPages`**：插件 `IdleTrim` 阈值设为 `4 MiB`（`setTrimAbove`，避免 1080p 下 ~28 MB 达不到主程序 32 MiB 门槛而不整理）；`HotPages::learn` 排除 `Capture::transientBlocks()` 中的冻结屏 DIB 与最近截图，系统内存紧张（已用 ≥ 70% 且可用 < 4 GB）时常驻热页上限收紧至 `24 MiB`。配合 `UiStallWatch`、`CaptureDiagnostics`、`GraphicsLoss` 与 `DisplayPulse`（解除布防即关闭 `D3DKMT` 适配器句柄）定位卡顿与驱动异常。

## 2. 框选遮罩与多屏捕获

### 2.1 多屏捕获与 HDR 处理（`Grabber` / `Hdr`）

捕获由独立 MTA 工作线程执行：

- **SDR 与 HDR 路径**：普通 SDR 单张截图直接走 `BitBlt(CAPTUREBLT)`，不常驻 WGC/D3D11 设备。检测到 HDR 显示器（`ADVANCED_COLOR_INFO_2`）时，预建 D3D11 设备（BGRA），以 `CreateFreeThreaded` 帧池（`IsBorderRequired(false)`、`IsCursorCaptureEnabled(false)`）抓首帧（超时 1 s）经 staging 纹理回读 CPU。帧尺寸不符、超时或任一失败均回退 `BitBlt(CAPTUREBLT)`；全部失败时重建设备。
- **HDR 色调映射与 `.jxr` 旁路保存**：HDR 帧取 `R16G16B16A16Float` scRGB，除以 `DISPLAYCONFIG_SDR_WHITE_LEVEL`，超过 `0.8` 高光按扩展 Reinhard 压缩到最大亮度再编 sRGB（`Hdr.cpp`）。开启 `[Capture] HdrFile` 时当轮保留 `Shot::hdrPixels`（结束即释），保存时 `paintSdrOver` 仅把指针与标注差异像素覆写入半精度缓冲，经 WIC 无损输出同名 `.jxr`。设 `WINSHUN_TEST_HDR_CAPTURE` 可在 SDR 屏按 80 尼特白电平演练完整路径。
- **鼠标指针合成**：开启包含光标时，`Capture::start` 在遮罩显示前经 `GetCursorInfo` + `DrawIconEx` 绘入对应屏幕冻结图。

### 2.2 遮罩渲染、整像素对齐与弹出面板处理（`CaptureOverlay`）

- **每屏独立遮罩与整像素对齐**：每台显示器一个无边框置顶 `QQuickWindow`（启动后预建、截图时在冻结各屏后放回整屏显示，不用时缩成 16×16 隐藏复用），用原生 `SetWindowPos`（`placeOverlay`）放到显示器物理矩形的左上角，窗口尺寸取 Qt 缓冲区的尺寸（`wholeBufferSize`：150% 下 2560 像素是逻辑 1707、缓冲区 2561），多出显示器的一两行像素用窗口区域裁掉，既不显示在相邻显示器上也不接它的点击；遮罩是拷贝呈现，窗口与缓冲区差 1 像素就会被整体拉伸，冻结图中线右下全部错开 1 像素、截图一开始画面发糊（#510）。显示前先 DWM cloak，待首次 `frameSwapped` 排队回调后 uncloak。`CaptureScreen` 以物理像素存状态，QML 经 `scaleX` / `scaleY` 映射回逻辑坐标。显示器增减或 DPI 变化经 300 ms 去抖销毁旧遮罩，再按新显示器重新预建。
- **冻结图、指针与放大镜**：`CaptureImage`（`QSGImageNode`，Nearest）1:1 渲染；`CapturePointer` 按 DPR 缓存黑白 RGBA 十字光标（子 `MouseArea` 必须 `cursorShape: undefined`），遮罩与编辑窗口（`EditWindow`）共用；画笔、自由荧光笔与打码画刷在可落笔处把十字换成笔尖圆点（`brushCursor`：直径等于屏幕上的笔画宽度，颜色同笔迹，白/暗双环，小于 12 逻辑像素时加四个刻度），数据来自 `AnnotationModel::brushTipAt`，粗细或颜色变了由 `panelChanged` 刷新，编辑窗口按缩放换算（#461）；`CaptureLoupe`（`QQuickPaintedItem`）按需刷新 15×15 放大像素，支持 `hex` / `rgb` / `hsl`（单按 `Shift` 切换）。`CaptureScreen::dimmed` 压暗选区外四块区域及其余非活动屏幕。
- **开始菜单与任务栏弹出层**：检测到弹出面板在前台时先抓图，发带 `kOwnInput` 的 Esc 等前台切换（每次等 300 ms，最多按 3 次，`foreground::flyoutStep`）再显遮罩；随后 `Capture::findFlyout` 重抓该屏与冻结图做帧差，将弹出面板与任务栏矩形插入悬停候选前端。
- **任务视图 / Alt+Tab / 贴靠助手**（`win::isShellView`：explorer.exe、可见未隐藏、`GetWindowBand` 不为桌面带 1、不是任务栏）：先抓图（任务视图留在画面里），遮罩不激活地显示在它下面，悬停候选前端插入任务栏与该窗口矩形；`Capture::shellViewTick` 等快捷键修饰键全部松开后发带 `kOwnInput` 的 Esc，任务视图自绘收起动画、约 390 ms 后隐藏，随即把遮罩提到前台（热键到可操作约 550 ms，诊断 `capture.shell_view_ms`）。修饰键一直按着则不发 Esc，用户自己关掉任务视图后同样提前台。
- **商店应用全屏（媒体播放器等）**：前台为 `ApplicationFrameWindow` 且 `GetWindowBand` 不为桌面带（1）、窗口盖满所在显示器时，先抓图并保留普通权限遮罩不激活显示，再经宿主工具 `capture_surface_open`（`App` 仅放行 `winshun.capture` 并代入宿主记录的真实插件 PID）向受保护的 `WinShunService.exe` 租约拉起高完整性 + UIAccess 表面助手（`--capture-surface`，无 Qt/Shell/SendInput 依赖；普通权限的 Win顺 下 `winshun.capture` 是 Medium IL，不给它 UIAccess）。助手在校验同会话、插件非提权、目标仍为前台非提权 Band>1 商店窗及双端管道 PID 后，在 Z 序带 2 建每屏镜像窗并以跨 IL `DwmRegisterThumbnail`（`rcSource` 限定为遮罩左上角显示器大小的一块，遮罩窗口比显示器多出的像素不参与缩放）1:1 实时镜像被遮挡的带 1 `CaptureOverlay`，首帧 `DwmFlush` 后揭罩拿焦；鼠标、滚轮、按键与中文 IME（按 `Qt::ImEnabled` 动态开关，平时禁 IME 防中文输入法吞快捷键）经私有二进制管道（`CaptureSurfaceProtocol.h` / `CaptureSurfaceBridge`）转发至遮罩（通过纯 Qt `FocusIn` 驱动非激活 `QQuickWindow` 的 `Keys.onPressed` / `TextEdit`），并反向同步标准与 RGBA 自定义指针及光标位置。取消、复制、直接保存、快捷取字与延时结束时直接先关带 2 镜像再清纹理，播放器全程不退全屏、不出控制条、不露任务栏；仅需弹出带 1 窗口的动作（另存为对话框、贴图、OCR/二维码面板、长截图、录屏、快捷浮窗）才在释放镜像后发 `Win+Shift+Enter` 切出带 8。服务不可用、便携版或启动失败时自动回退至既有 `Win+Shift+Enter` 退出/恢复链路（`Capture::fullScreenTick` / `putBackTick`），并记日志与诊断 `capture-full-screen-app`。

### 2.3 窗口探测与元素识别（`WindowSnapshot` / `UiaProbe` / `PictureElements`）

- **Win32 窗口链**：冻结时 `EnumWindows` 按 Z 序收集可见窗口（跳过最小化、cloaked、本进程、`WS_EX_TRANSPARENT`、0 透明分层窗与 `CursorVisualClass`），以 `DWMWA_EXTENDED_FRAME_BOUNDS` 剔除阴影；子控件首次悬停时才 `EnumChildWindows` 并缓存至本轮结束。滚轮切换层级，按 `Tab` 切换 `windowsOnly`（只框整窗）。
- **UIA 识别与硬防护不变量**：
  - **绝不探测 Chromium 系窗口**：`WindowSnapshot::hostsChromium` 检查顶层及所有子窗是否含 `Chrome_WidgetWin_*`、`Chrome_RenderWidgetHostHWND`、`Intermediate D3D Window`、`CefBrowserWindow`（覆盖 Chrome、Edge、Electron/VS Code、CEF、WebView2、Qt WebEngine）。命中即跳过 UIA 且**绝不注册 UIA 事件监听**，避免 Chromium 永久开启无障碍树并迫使 VS Code 进入屏幕阅读器模式。
  - **独立线程与硬预算**：仅对 `wantsUia` 通过且未被 `UiaGate` 拉黑的窗口，在按需创建的 MTA 探针线程（`CUIAutomation8`，截图结束即释）中逐层 `FindAllBuildCache` 下探。重叠分支优先最小可选控件、同尺寸比链深。硬预算：深度 ≤32、元素 ≤400、单次总耗时 ≤150 ms；超时丢弃并将该窗本轮拉黑，连续 6 次无有效控件不再询问。
- **画面元素识别（`PictureElements`）**：UIA 问不到的元素（首先是不许问的 Chromium 窗口里的）从冻结图里认，不依赖目标程序。`ElementReader` 在悬停首次进入某窗口时起线程读该窗口在本屏的那块画面（1920×1200 约 6 ms，4K 照片约 60 ms），缓存到本轮结束（翻看历史画面时同样可用），读完调 `refreshHover()`。候选三类：连成一片的边缘的外接框（按钮、气泡、图片）、小连通块聚成的文字行与段落、四边都有直线的区域（按悬停点现算，不到 1 ms）。`at(p)` 给出由内到外层层包含的链；`withElements` 只把它补到现有链最小项**内侧**，最小项本身已是控件（高 ≤48，或不超过 240×96 逻辑像素）时不再往里。`Tab` 只框窗口时既不问 UIA 也不读画面；`[Capture] ControlsUia=false`（设置“识别窗口里的元素”）两者一起关。

### 2.4 状态机、尺寸预设、选区记忆与画面历史

- **状态机（`CaptureSession`）**：在 `Hover` → `Pressed` → `Dragging` → `Selected` / `Adjusting` / `Annotating` 间流转，支持 `WASD` 1/10 物理像素微移指针、方向键微调选区、`KeyHintPolicy` 停顿提示卡（`CaptureKeyHints.qml`）以及按 `F` 编辑物理尺寸/管理最多 12 个预设（`CaptureSizeBox.qml` / `SizePresets.h`）。
- **最近选区与画面历史（`CaptureHistory` / `PinHistory`）**：内存记最近 10 个虚拟桌面选区（`R` / `Shift+R` 恢复）；每次出图后在低优先级串行 `std::jthread` 上原子写入各屏冻结图、选区及 `doc.json` 到 `<插件数据目录>\capture-history\<ms>\`（默认保留 10 份，落盘完回调 `IdleTrim::poke()`），遮罩中仅在按下 `,` / `.` 时按需解码历史整屏（不再每次截图预读磁盘），未出图退出前先 `restoreLive`。内存贴图历史（`PinHistory`）受 48 MiB 预算约束（只计已编码的 PNG 与工程，正在编码的位图归贴图本身、不计入，以免一张三屏整图把其余条目全挤掉；超限时按排序淘汰最旧条目并至少留最新 1 条），启用时关闭 `Capture::m_last` 避免重复驻留未压缩位图。
- **圆角（`RoundedCorners` / `CaptureSession::cornerRadius`）**：工具条“圆角”钮（`round`，默认在“重做”后面）每点一下走 0 → 6 → 12 → 20 → 0（右键回 0），半径以图片自己的物理像素计、只管这一次截图（`end()` 归 0，同 `ratio`）。选区预览由 `CaptureOverlay.qml` 的一条宽环（`captureCornerRing`，内缘即圆角选区）代替四块暗条。出图在 `Capture::finish` 合成标注之后、分发之前，仅 `CaptureSession::roundsPicture` 认的动作（复制、保存、贴图、挂绳等）调 `roundedCorners`：直接改 ARGB32 四角方块内的 alpha（解析覆盖率，一像素软边，RGB 不动），启用圆角时跳过不支持透明的 HDR 副本；JPEG/BMP 走 `flattenOpaque` 垫白，剪贴板 CF_DIB 24 位由 `writeDib24Rows` 垫白，PNG 与 CF_DIBV5 保留透明。再编辑圆角贴图时 `CaptureEditor::flatten` 垫白、重新合成，圆角不保留。延时由原生 `CountdownWindow`（`WS_EX_NOACTIVATE`）倒数并在销毁后 `DwmFlush` 两次再抓图；`CopyPin` / `PinOnCopy` 共用同一合成图与标注项目创建贴图并复制，历史只记一条；配置 `SaveFolder` 时直接落盘，否则弹原生多格式 `IFileSaveDialog`（PNG / PDF / JPEG / BMP / TIFF；`ChoosingSave` 期间冻结重复热键并推迟屏重建），保存按钮下拉菜单、贴图与晾衣绳右键菜单均直达“保存为 PDF…”。`PictureWrite::writeImageFile` 按扩展名原子写入，`.pdf` 采用无损流式 FlateDecode + PNG Up Predictor（PDF 1.4，间接 `/Length` 避免大缓冲）输出，超过 16000 px 的超长截图自动无缝切片为多页以遵守 PDF 14400 pt 单页上限；`.pdf` 仅作导出格式，不计入 `isWritableImageExtension`。

## 3. 标注、智能打码、贴图与编辑器

### 3.1 矢量文档、命令栈与瓦片合成（`Annotation*`）

- **数据模型与命令栈**：坐标统一为图像物理像素，支持 9 种 `Kind`（线型、荧光笔模式、序号格式与原地旁注文字）。文档变更均经 `AnnotationCommands` 产出脏区 `Change`，`CommandStack` 支持 200 步差异撤销与 700 ms 同批合并。
- **唯一合成管线与瓦片画布（`AnnotationRender.*` / `AnnotationCanvas` / `LiveStroke`）**：`Compositor::render(area)` 同时服务屏幕瓦片与最终导出（保证所见即导出），对象缓存上限 32 MB、会话结束即清；文字与序号用灰度抗锯齿缓冲整像素合成，避免 ClearType 彩边。`AnnotationCanvas` 按 256×256 分块（遮罩用 `sparse`，编辑窗用 `limited`、单次 `updatePolish` ≤8 ms 且总块数 ≤480）；活跃自由画笔由 `LiveStroke` 分块（`kChunk = 128`）直交 GPU 三角带，落笔回瓦片。
- **项目格式（`AnnotationFormat.*`）**：`.wsedit` 为 zip（`doc.json` deflate + `base.png` store），当前格式 v2（兼容 v1 自动迁移，拒读未知高版本）。未导出退出时内存留 10 分钟草稿（`Capture::m_draft`）。

### 3.2 智能打码（`SmartRedact`）

- 选区稳定 300 ms 后，`SmartHooks::scan` 将共享冻结图与选区交由 `CaptureOcr` 线程裁剪、灰度化并调 `PaddleOcr::readPieces`，按票号丢弃过期结果。未标注的截图复制、保存或贴图时，这次读到的行经 `Capture::Callbacks::Read` 随图片交出，`CaptureApp::copyImage` 用 `ocrLines` 排成与 `PaddleOcr::read` 相同的文字，作为 `clipboard_add_image` 的 `words` 交给主程序，主程序不再识别同一张图。
- `findSensitive` 在 GUI 线程规整全角/形近字，匹配手机号、身份证、银行卡（Luhn）、邮箱、常见密钥、`key=value`、本机用户名、可选 IP/MAC 与自定义词，结合灰度图将框边吸附至墨迹边缘；`Shift+B` 作为单步 `AddItems` 批量落框。
- 只有敏感框全部被打码覆盖才从提示中移除。矩形按并集判断，笔迹外接框仅作粗筛，可能盖全时用导出同款 `coverageMask` 核对敏感框内的实际像素。点整行的框包含智能打码的边距。
- 取色限定在采样范围内、**所有打码对象真实形状并集 U 之外**。马赛克与模糊各取一次框或笔迹轮廓外 4 px 的 RGB 分通道中位数，无可读边缘时退到全部可读像素的均值，再退到中灰。马赛克按格改变亮度，模糊用平滑插值生成低频纹理。两者独立记住参数，标注仍用原有的 `cell` 和随机种子。纯色直接覆盖，抹平保留四向取色，画笔扫描最远 64 px。

### 3.3 原生分层贴图（`PinManager` / `PinWindow` / `PinTools` / `PinImage`）

- 每张贴图是独立原生窗 `WinShun.Pin`（`WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST`），经 32 位预乘 DIB + `UpdateLayeredWindow` 提交（不建 `QQuickWindow`，避免 D3D 持久 commit 堆积），PMv2 下保持物理像素 1:1。
- 滚轮 / `+`/`-` 定点缩放（上限 `kZoomBudget = 24,000,000` 像素，整数倍最近邻），拖角自由缩放，支持无滤波 90° 旋转与翻转；收起为缩略小块（`Tile`）或顶边小条（`Edge`）并在后台 PNG 编码后释放大位图。
- 穿透贴图仅在存在实例时由 `PinManager` 40 ms 轮询 `GetAsyncKeyState(VK_CONTROL)` + 指针位置，按住 `Ctrl` 临时移除 `WS_EX_TRANSPARENT`（不装键盘钩子）。支持剪贴板文本贴图（`PinImage::renderText`，留 256K 原文）与 `PinAutoOcr` 后台静默识字供直接拖选或按 `T` 框选复制。`PinFrame`（默认开）关掉或贴图菜单“边框和阴影”取消后，`pinFrame(dpr, false)` 的边框与阴影均为 0，窗口矩形即图片矩形（收起的小块、顶边标签始终带框）；`PinManager::setFramed` 只在设置值变化时改已有贴图，保留单张贴图的菜单选择。`OcrMergeLines`（默认关）让识别文字窗口、识别后直接复制和贴图“复制全部文字”先过 `ocrMergeLines`。

- **重启后恢复（`pinkeep` / `[Capture] PinKeep`，默认开，#629）**：贴图只活在进程里，更新、重启或崩溃后全没了。`PinManager::setKeepFolder(<插件数据目录>\pins)` 之后，每张贴图的状态（`pinkeep::State`：展开时的原点、缩放与复位缩放、透明度、置顶、穿透、边框、分组、收起形态与顶边标签位置、来源文件、显示的是原文还是译文）和内容（原图 PNG、译文面、标注工程、复制的文字、译文文字）写进该目录：`PinWindow::Host::changed`（`present` / `moveTo` / 置顶 / 穿透处触发，很频繁）只启动一个 600 ms 的单次定时器，`syncKept` 逐张比对状态写 `index.json`（`QSaveFile`），内容只在 `revision()` 或是否有译文面变了才在单线程 `QThreadPool`（低优先级、空闲 10 秒退出）里重写为新一代文件 `pin-<贴图>-<序号>.*`，清单指向新文件后才删旧文件。用户关闭贴图（`closed`）即删它那一份；管理器析构（Win顺 退出、插件停用）时只落盘不删。`Store` 只删清单点名的、且文件名符合自己命名、直接位于该目录的普通文件（不跟链接、不进子目录），清单损坏或指向别处的条目直接丢弃。启动时 `CaptureApp::applyPinKeep` 只在清单里有贴图时才建 `PinManager`，`restoreKept` 在线程里解码后 `bringBack`：`PinWindow` 以 `Kept` 构造（不抢焦点、先不显示，收起/分组就位后 `SW_SHOWNA`），原显示器不在时 `pinkeep::reachable` 挪到最近的工作区；恢复的贴图第一次得到焦点或输入时才开始后台识字（`wake`），开机不为每张图跑 OCR。关掉开关：`Store::clear()` 立即删文件。“隐藏全部贴图”不保存，重启后贴图都显示。
### 3.4 图片编辑窗口（`EditWindow.qml` / `CaptureEditor` / `EditView`）

- 首次使用时创建单个 `EditWindow` 并隐藏复用（绝不 `deleteLater`）。`EditView` 按设备像素算视口（100% Nearest、小于 100% Linear，超长图按短边适配防低于 25%）；支持多选、无损自由裁剪（`SetCrop` 保留原 `base.png`）、吸管（`I`）及贴图原地覆盖编辑。关闭时 `model.end()` → cloak → 画两空帧释瓦片 → 隐藏 → `releaseResources()` → `IdleTrim::poke()`。

### 3.5 OCR、表格复制、二维码与原地翻译

- **OCR 与表格（`CaptureOcr` / `OcrPanel.qml` / `OcrBubble.qml` / `OcrBubbleWatch`）**：单低优先级线程运行 `PaddleOcr`（`clamp(核数/2, 1, 4)` 线程，空闲 30 秒卸载模型并触发 `modelUnloaded` 归还内存）；屏 DPR < 1.5 时预放大（最多 2× 且宽 ≤2000 px）。快捷识字、复制/搜索（`CaptureOcr::readText`，跳过表格结构模型 `slanet-plus.onnx`）、原地贴图翻译与贴图自动识字统一复用同一个 `CaptureOcr` 实例，避免并行加载多份 ONNX 模型。快捷识字与贴图/截图 `Shift+C` 按 `Capture/OcrBubble` 决定是否弹出不抢焦点的 `OcrBubble.qml`；卡片支持拖拽、钉住（`pinned`）与可配自动消失时长（`Capture/OcrBubbleSeconds`：2 秒 / 4 秒 / 不限时），未钉住时悬停移出后 300 ms 收起，并由 `OcrBubbleWatch` 仅在显示期监听外部点击与前台切换（`EVENT_SYSTEM_FOREGROUND` + 25 ms 键态上升沿，不装全局鼠标钩子）实现即时关闭。
- **原图对照（`OcrTextMap` / `CaptureImage.resized`）**：从图片读出的文字，窗口左边放原图（窗口只有一条工具栏，没有标题和底部按钮行，高度跟着文字走、至少三行；工具栏右侧的按钮收起，`Capture/OcrPicture` 记住；二维码内容、卡片“编辑”进来的文字没有图）。`readTable` 的 `placed` 交出各行在原图上的四角和每个字的位置，`ocrLaidLines` 按与显示文字相同的拼行给出每行文字在整段里的起点，`CaptureOcr` 据此建 `OcrTextMap`：`selectionBoxes` 把右侧选区换成原图上的框（每行一段），`positionAt` 把原图上的点换成文字里的光标位置（左半个字算字前，行外取最近一行的近端），图上拖动、双击取词、`Shift`+单击都落到右侧 `TextEdit` 的选区上，`Ctrl+C` 走文本框自己的复制。文字可改：每次变化经 `wordsEdited` 按公共前后缀对齐，中间只增删空白（合并换行）时逐字保留位置，其余新字没有位置。图按整张可见缩小显示（带 mipmap），不放大；标题栏百分比在适应与原始大小之间切换，`Ctrl`+滚轮缩放（最大 4 倍），放大后滚轮上下、`Shift`+滚轮左右、在文字以外拖动平移，右侧选区变化时把对应位置移到视野中间。窗口关闭即 `releasePicture`。测试：`tst_stage7`（`OcrTextMap`）、`--preview-ocr <dir> --picture --ocr-dir <含 onnxruntime.dll 和 ocr\ 的目录>`（真实识别后核对标记位置、图上拖选/双击/Shift 单击、编辑与合并换行后的对应、收起、缩放与平移）。
- **复制为表格（`PaddleOcr::readTable` / `platform/OcrTable`）**：文字按放大后的图识别，表格结构在原图上找，三级依次尝试，前一级不成立才用后一级：① `table::ruledStructure` 按像素找框线（相邻两行/两列像素亮度差 ≥10 且沿线两侧各自颜色不变的长直段；竖线两端须落在横线上，横线须有一段从一条竖线伸到另一条，文字笔画、链接下划线、色块边缘都过不了），线间方格无线相隔即合并为一格，选区落在外框以内时补上隐含的外边；② 表格模型 SLANet_plus（`table\slanet-plus.onnx`，7.4 MB，随插件包，首次读表格时才加载；长边缩到 488，暗底先反色）给出行列与合并，把握度 < 0.98 或把同一行文字拆进两行（`tornLines`）时不用；③ 原有的按文字空隙分列（`ocrTable`）。`table::filled` 把识别出的行放进格子：跨两格的一行按字符位置切开，格内多行自上而下拼接，表格上下方的文字各占一行。`standsAsTable`（至少两列各有两行字）不成立就不算表格。结果以 `QMimeData` 同时写入制表符文本和 HTML（`rowspan`/`colspan`，前导 0、超过 11 位的数字、`3-4`、`1E5` 加 `mso-number-format:"\@"`），由插件直接放剪贴板。
- **二维码（`QrCode`）**：静态链接 `zxing-cpp`（仅 QRCode/MicroQRCode，最多 8 个；未检出时 2×/3× 重试且不超过 1200 万像素）。
- **二维码自动标记（`CodeMarks` / `CaptureCodeMarks.qml`）**：选区停住 300 ms 后，`CaptureSession` 把选区内的像素交给 `CodeMarks` 在单独线程读一遍（`findQrCodes(thorough=false)`：不旋转、不放大重试，2560×1600 整屏约 20 ms；边长不足 40 px 不读，最多标 5 个），结果的框换回标注图片的像素，经 `codeMarks` 给界面。每个码右上角外 6 逻辑像素处一个 28 px 的小按钮（到屏幕边时收进屏内），悬停提示写内容，点击走 `readCode` → `Action::Qr`，`Capture::finish` 用 `takePickedCode()` 直接把这一个码交给结果窗口，不再读一遍。拿着标注工具、拖动选区、尺寸面板开着时不显示；`识别屏幕文字` 等一次性框选不读。`Q` 和工具条按钮仍是完整读法。测试：`tst_stage7`（位置、停住才读、放开作废）、`--preview-capture-tools <dir> --code-marks`（真实界面里的位置、让开、点击）。
- **复制为文件（`FileClip`，#589）**：贴图和晾衣绳右键菜单。晾衣绳用卡片自己的 PNG；贴图先在线程里写到插件数据目录 `copied\WinShun_日期_时间.png`（写前删掉该目录里一天前的普通文件，不碰子目录和链接）。放剪贴板用文件的外壳数据对象 `OleSetClipboard` + `OleFlushClipboard`，和资源管理器“复制”一样，文件夹里 `Ctrl+V` 得到文件。测试：`tst_pinclipboard`（独立窗口站上的真实剪贴板）。
- **原地贴图翻译（`TranslateOverlay`）**：`ocrBlocks` 按行高、对齐与段宽合段（跳过倾角 >3°），经宿主 `translate_text` 调 `winshun.translate`。`translatedPicture` 按底色中位数、最远像素字色、字重门槛（深字 `0.085`、浅字深底 `0.105`）与居中边距覆盖重排，经 `PinWindow::setTranslation` 支持 `Tab` 翻面切换；译文贴图上的“识别文字”是“原文和译文”（`PinManager::readWords` → `Callbacks::ocrTranslated`）：把原图那一面（`PinWindow::originalImage`，不管当前显示哪面）交给 OCR 窗口识别，贴图已有的译文经 `CaptureOcr::read(…, translation)` 在识别完后直接填进译文区，不再请求翻译，原文可改后点“翻译”重译；行数不匹配且 ≤24 块时逐块降级重试，超限或未配置服务时新建翻译贴图回退至 OCR 窗口译文区；`translate_text` 答复 `service` 时带 `message`（服务拒绝密钥的 `setup` 行标题），OCR 窗口把它写在“设置翻译服务…”上方，旧宿主没有 `message` 则退回原来的措辞（#444）。

### 3.6 公式识别（`CaptureFormula` / `FormulaPanel.qml` / `FormulaReader` / `FormulaPicture`）

- **入口**：截图选区 `Shift+F`（`CaptureSession::Action::Formula`，`F` 单按仍是尺寸面板）、工具条与编辑窗口的“公式”（`formula` 按钮 id）、贴图 `Shift+F`（`KeyAction::PinFormula`，可改）与右键“识别公式”。三处都把合成后的图和它在屏幕上的物理矩形交给 `CaptureApp::showFormula`，窗口摆在图旁。截图时 `Shift`+字母不能设为用户键（`CaptureKeys::problem`）。
- **读（`FormulaReader`，`src/app/platform`）**：Pix2Text MFR 1.5（TrOCR：编码器 384×384，解码器逐 token 贪心），跑在增强 OCR 带来的 ONNX Runtime 上（`wsonnx` / `onnx::load`，和 `PaddleOcr` 共用）。预处理与 Pillow 逐像素一致：深底先反色，裁到内容并四周留出三分之一高度，再按 Pillow 双三次缩放。`score` 是各 token 概率的几何平均，低于 `kSure`（0.9）时窗口提示对照原图。语料 480 张（40 个公式 × 3 种字体 × 2 种字号 × 深浅）读对 405 张。
- **线程（`CaptureFormula`）**：一个低于正常优先级的线程，读完 30 秒不用就卸载模型并触发 `modelUnloaded` 归还内存。新图片在同一把锁里放进 `m_job` 并置 `m_newer`，旧的读一半即停；窗口关闭 `discard()` 同步清空 `m_picture` 与待识别图。模型不在时图先留着，装好后接着读。
- **模型（`FormulaModel`，主程序）**：组件目录 `formula-mfr-1.5`，三个文件固定 Hugging Face 提交，先 CNB 上的同一份（`cnb.cool/lcstp/WinShun` 的 Release `formula-mfr-1.5`，国内直连；hf-mirror.com 对境外来的请求会转给 huggingface.co 再转 CDN，部分代理规则下连不上，#594），再 hf-mirror.com，最后 huggingface.co，逐个按大小与 SHA256 校验，暂存目录齐了才改名并写 `.ready`；`QLockFile` 防两个窗口同时装。没有 ONNX Runtime 时先装增强 OCR。插件经宿主工具 `formula_model`（`status`/`install`/`cancel`，仅 `winshun.capture`）问状态和下载，下载中每 400 ms 再问；插件本身不联网。设置 › 剪贴板 › 记录 里的 `FormulaModelRow` 可下载、移除、从本地文件夹安装。
- **显示与格式（`FormulaPicture` / `FormulaView` / `latex`）**：模型输出先经 `latex::tidyModel` 整理成人写的样子；源码每次改动由 MicroTeX（`third_party/microtex`，Latin Modern Math 的 `.clm2` 轮廓画成路径，不依赖系统字体）重画，画不出（如多出的 `}`）时显示中文提示、禁用导出。复制格式：LaTeX 原样、Markdown 包 `$$`、Typst 与 MathML 由 `latex::toTypst` / `latex::toMathMl` 从解析树转写、Word 为 MathML。Word 公式同时写入文本、`MathML` 与 `MathML Presentation` 三种剪贴板格式（Word 认后两种和文本里的 MathML，只给 `application/mathml+xml` 时拒绝粘贴，见 `docs/validation/formula-ocr`）。选中的格式存 `Formula/Format`。导出：复制为图片或存 PNG（白底黑字，30 px 字号画 3 倍，供文档用），存 SVG（透明底）。

### 3.7 截图晾衣绳（`Clothesline` / `LineHost` / `LineWindow`）

截图挂到屏幕顶部的一根绳上，平时收在屏幕外。上绳有两条路：

- **自动**（`[Capture] LineAuto`，默认关：每张截图都上绳是一刀切，要用户自己打开才有）：复制、保存或贴图的截图（`Capture::Callbacks::copy` / `record`，以及编辑窗口的同名回调）经 `CaptureApp::hangOnLine` 挂上，是否放下来看一眼按 `LinePeek`。关着时这条路不挂任何图。
- **用户送上去**（“挂到晾衣绳”，不看 `LineAuto`）：和复制、保存、贴图并列的一个去向，各处同名、同一个衣架图标（`ph:coat-hanger`），都走 `CaptureApp::hangByUser`，绳子总会放下来（`LineHost::hang(…, true)`）。入口：截图的 `CaptureSession::Action::Hang`（`KeyAction::Hang` 默认 `F4`、工具条按钮 `hang`、鼠标键动作 `hang`；进截图历史、不写剪贴板，`Callbacks::hang`）、编辑窗口的同一个键和按钮（`CaptureEditor::Hooks::hang`，插件借来的图不提供）、贴图的 `KeyAction::PinHang`（默认 `F4`）与右键菜单（`PinManager::Callbacks::hang`，贴图留在原处）、资源管理器的“挂到晾衣绳（Win顺）”（见下）。晾衣绳关着时按钮、菜单项和按键提示都不出现（`CaptureSession::lineAvailable`、`CaptureEditor::hangable`、`PinManager::canHang`）；仍按到键时在选区旁提示已关闭，截图不结束。

`[Capture] Line` 默认开，`LineEdge`（停在顶边放下）、`LineKey`（顶边放下时要同时按住的键：`none` 默认 / `ctrl` / `shift`）、`LinePeek`（自动挂上时放下约 2 秒）、`LineCount`（6 / 12 / 20，固定的另算）、`LineDoubleClick`（`edit` 默认 / `pin` / `ocr`）、`LineStyle`（`glass` 玻璃丝，默认 / `twine` 麻绳木夹）。

- **纯逻辑（`src/capture/Clothesline`，`tst_clothesline`）**：
  - 几何：绳子是两端在屏幕边、中间下垂的抛物线（`ropeY` / `sag`）；卡片中心按 `kPitch` 居中排开，放不下就挤近但不出屏（`centres`）；缩略图只缩不放（`thumbPixels`），卡片四边落在整设备像素上（`cardSize`）；窗口尺寸取“整数逻辑像素 × 缩放”（`windowPixels`）。
  - 何时放下（`EdgeWatch`）：鼠标在所在显示器顶边中间三分之一（`restBand`：顶上没有别的显示器时是顶边 2 逻辑像素，有则 6 逻辑像素）内停住 250 ms；期间移动超过 6 逻辑像素重新计时（只是沿顶边路过去点标签页不触发），按着鼠标键不触发，在顶边点过一下后要先离开再回来。设了 `LineKey` 时只有该键按着才计时（`Sample::key`，`LineHost::keyHeld` 用 `GetAsyncKeyState` 问，只在鼠标已在触发带里时问）：先按键后到位、先到位后按键都从两者都满足时起算，中途松开重新计时，松开不清“点过一下”的记号（`Ctrl`+点标签页后不会放下）；放下后松键不收，照旧由 `AwayWatch` 收。不提供 `Alt` / `Win`（松开会激活菜单栏或开始菜单）和鼠标键（按着移动就是拖动）。
  - 何时收起（`AwayWatch`）：鼠标离开卡片周围（外扩 28 逻辑像素、向上到屏幕顶）120 ms（只够容忍滑出卡片边缘又回来）；拖拽中、菜单开着、新图展示期内不收。范围由 `reachZone` 算。触发带（屏宽三分之一）比一两张卡片宽得多：顶边把绳子放下时鼠标可能在卡片范围之外，所以把范围横向延到鼠标停的位置再外扩 28 逻辑像素（`approachZone`，交给 `TakenWatch` 记着），鼠标停在原地或朝卡片移动都算没离开，移到卡片上或离开这片范围后恢复原范围；否则停在带内偏左/偏右时绳子会放下、收起循环不停（#620）。
  - 取下一张（`centresWithout` / `TakenWatch`）：绳子放下期间取下一张，其余卡片不重新居中，后面的各前移一位，下一张落到被取下那张的位置（取下最右一张时前面的各后移一位），可以连着点“取下”；到绳子下次放下时再居中。取下时记下当时的范围，鼠标还在那里就算没离开（来的那张比原来窄、鼠标落在它外面时也不收），直到鼠标移到剩下的卡片上或离开那片范围。
  - 按住拖动（`pull` / `slotAt`）：按住卡片移动超过 6 逻辑像素后分两种，和浏览器标签页一样。沿绳子拖（`Pull::Along`）是排顺序：卡片跟着鼠标横向走，落到最近的位置（`slotAt`），其余让位；一开始就基本朝下（纵向位移不小于横向的 2 倍），或排序途中鼠标比按下处低出 48 逻辑像素（`kPullOut`），是拖出文件（`Pull::Out`），排序撤销。只挂一张或有卡片正在淡出时一律拖出。
  - 存储（`Store`）：清单的顺序就是挂的顺序（`index.json` 版本 2；版本 1 按时间排、固定的在前，读入时转成同样的一排）。新图挂最右，固定时挪到其他固定项之后，`move(id, index)` 记下手动排的位置；超过上限时让位的是**时间最早**的非固定项，与位置无关。`<插件数据目录>\line\` 下每张一个 PNG（文件名同保存截图的 `WinShun_日期_时间.png`，拖出去就是这个文件）、`thumb-<id>.png`（3 倍缩略图）和可选的 `project-<id>.wsedit`，清单在 `index.json`（`QSaveFile` 写）。超过上限时最早的非固定项让位；固定最多 12 张，取消固定后不立刻被挤掉。**删除只针对清单里登记、且直接位于该目录下的普通文件**（不删目录、链接和清单指向别处的路径），不做递归删除。
- **窗口是原生分层窗口，不是 Qt Quick 窗口（`LineWindow`）**：和贴图一样，`QPainter` 画进 32 位预乘 DIB 后 `UpdateLayeredWindow` 整幅提交（`WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE`）。每个 `QQuickWindow` 有自己的显卡设备：实测（NVIDIA，2560×1600、150%，截图遮罩已预建的进程里）Qt Quick 版第一次放下提交内存 +70 MB，收起并 `releaseResources()` 后仍有 68 MB 不还；原生窗口放下时 +7 MB（其中画布 3 MB），收起即释放画布，之后每次放下 +2.9 MB、收起后回到原值。
  - 只在放下时存在于屏幕上；有东西在动才出帧（定时器 8 ms，屏幕刷新更慢时按屏幕的节拍），静止时不画。实测 240 Hz 屏：滑下 200 ms 共 27 帧、帧间隔平均 7.9 ms、最长 9.8 ms；新图落下并摆动 89 帧、最长 9.7 ms；静止 3 秒 0 帧。
  - 两种样式（`line::Style`）：位置上的差别在 `line::fit`（卡片边框、卡片离绳的距离、夹子大小），`cardSize` / `cardRect` 按样式算；画法在 `LineWindow::drawRope` / `drawClip` 和 `render` 的卡片一段。玻璃丝：透明细线（很淡的线身 + 上沿亮边 + 下沿暗边，两端向屏幕边淡出）、扁平小白夹、图片不加边框只裁圆角，说明和“取下”是半透明深色底白字，不跟主题变；麻绳木夹：麻绳（少量拧股纹 + 上沿高光）、木夹（左亮右暗 + 弹簧）、相纸白边，说明和“取下”取主题色。固定的夹子都是强调色。实屏自检默认玻璃丝，加 `--twine` 查麻绳木夹（玻璃丝的圆角和夹子压在图片上，逐像素比对时跳过这两处）。
  - 卡片静止时缩略图按整像素 1:1 贴上（缩略图在工作线程读出并缩到卡片的设备像素）；摆动、落下时整张卡片绕夹子与绳子的交点旋转，`QPainter` 抗锯齿 + 平滑变换，边缘不出台阶。阴影按卡片尺寸模糊一次后缓存。图标用 Phosphor 字体画（`phosphor::forName`）。
  - 放下期间 `LineHost` 每 33 ms 看一次鼠标：在卡片上才去掉 `WS_EX_TRANSPARENT`，其余位置鼠标穿透到下面的程序（那里通常是别人的标题栏和标签页；分层窗口的阴影和绳子像素本身会接鼠标，所以不靠逐像素透明）。
  - 收起时不留任何窗口，改为定时看鼠标位置：80 ms 一次，5 秒无人操作降到 400 ms，绳上没图或关了顶边触发则完全停表；每次约 0.1 ms（实测 6 秒 14 次共 1.4 ms），显示器刷新率只在放下时才查。只有鼠标已在触发带里才去问前台是否全屏（`blocked`：截图进行中、演示打开、全屏程序）。截图开始时 `hideNow()` 立即隐藏并等一次合成，不进画面。
- **停留放大（`LineZoom`，#596，`[Capture] LineZoom`）**：鼠标在卡片上停 `kZoomRestMs`（从另一张放大图移过来时 `kZoomNextMs`），在卡片和它的说明下方按图片自身像素显示，只有图片和一圈阴影，不加边框和圆角（`LineZoom::compose`；图片用 `CompositionMode_Source` 盖在阴影上，透明处透出屏幕）（`line::zoomRect`：放不下时等比缩进显示器余下的空间，比卡片上已显示的大不到 1.25 倍就不显示）。单独一个原生分层窗口，鼠标穿透、不取焦点；文件在线程里读取、缩放和合成，隐藏时把位图换成 1×1 让系统放掉。按下、拖动、右键、指到“取下”或晾衣绳收起时立即隐藏。卡片的悬停状态在窗口开始接收鼠标时按当前指针位置算一次（`hoverAt`），指针先停稳、窗口后接管时也有悬停。
- **挂图片文件**：资源管理器里图片的“挂到晾衣绳（Win顺）”（`shellmenu::applyHangPicture` → `WinShunSearch.exe --hang-picture` → `App::hangPicture` → `picture` 的 `hang`）走 `CaptureApp::hangPicture`：和贴图片文件一样用 `pinimage::readFile` 在线程里读，再 `LineHost::hang(image, {}, true)`；`show` 为真时不管 `LinePeek` 都放下来给用户看。晾衣绳关着时直接提示去哪里打开，不悄悄丢掉。
- **动作**：单击复制（`copyImage`，进剪贴板历史，带标注工程）；拖出走 `SHDoDragDrop` + 该文件的外壳数据对象（只允许复制，图留在绳上）；沿绳子拖动排顺序在窗口内完成（`LineWindow::sortStart` / `sortTo` / `sortEnd`：`SetCapture` 后卡片按 `m_sortX` 画、其余经 `layout(true)` 让位，松手经 `Hooks::move` 写进 `Store::move`；失去鼠标捕获、卡片集合变化或窗口隐藏时恢复原顺序；期间 `Hooks::dragging` 让绳子不收）；双击按 `LineDoubleClick`：进编辑窗口（借用 `m_history` 的负数编号走 `CaptureEditor::openHistory`，有工程就能改原来的标注，未改动时 `copyOriginal` 回到晾衣绳复制）、贴到屏幕或识别文字；右键菜单（`traymenu::popup`，关闭后把前台还给原来的程序）：复制、贴到屏幕、编辑、识别文字、另存为、固定在绳上、取下、全部取下（固定的留下）。托盘菜单 **截图 › 截图晾衣绳** 手动放下或收起（空绳时显示“截图时点工具条上的衣架按钮，图就挂在这里”）。
- **读写都不在界面线程**：挂图时 PNG、缩略图、工程在独立线程写完才进清单；复制、贴图、识别前的读图也在工作线程。

## 4. 长截图

`LongCapture` 按需创建；进入前交还目标窗口前台并撤除自身悬浮通知。屏幕显示四条点击穿透 `Theme.accent` 边框、不抢焦点控制条 `LongCapturePanel.qml`（含活动状态指示、方向切换与慢速/标准/快速三档自动滚动速度）与可收起竖向/横向自适应预览窗（禁用 DWM 淡出动画），以临时全局 `Enter`/`Esc` 控制完成与取消；工作线程入口包裹异常捕获防止未捕获异常终止进程。

- **捕获排除策略（`CaptureExclusion.h`）**：仅在**正在取帧期间**（含点击完成后等待在途帧）且窗口矩形**外扩 DWM 阴影半径**（面板 64 逻辑 px，边框 0）与选区相交时设 `WDA_EXCLUDEFROMCAPTURE`；不依赖 `IsWindowVisible`（规避 `visibleChanged` 早于原生显现竞态）。仅在 Windows 10 2004（Build 19041）及以上启用，旧版设该标志会退化成黑块。排除不作唯一保障（#519：个别系统上被排除的窗口照样以黑块进帧）：控制条等首帧取到后（最迟 250 ms）才显示，放不到选区外时贴选区顶部（`placeLongCapturePanel`）；自己的窗口曾压到选区上四分之一时，成图开头这几行取首帧（`ScrollStitcher::setCoveredTop`）。
- **取帧、连续流式自动滚动与输入路由（`ScrollGrabber` / `ScrollInput` / `ScrollAutoEngine`）**：
  - `ScrollGrabber` 按需开 `CreateFreeThreaded` WGC 流（GPU 裁剪后按排除滚动条区域判变，避免覆盖式滚动条淡入淡出误触发变化；不可用时以复用 DIB 缓冲的 `BitBlt(SRCCOPY)` 16 ms 轮询，不带 `CAPTUREBLT` 防指针闪烁），结束即 `ClearState`/`Flush`/`Trim`。
  - `ScrollAutoEngine` 为纯状态机闭环控制器：以连续节律细粒度滚轮/UIA 脉冲驱动平滑匀速滚动（自动探测老旧 Win32 控件是否支持亚格滚轮并在不支持时回落整格），按三档速度、滚动窗口实测步长与在途背压自适应节拍；顺延用户已建立的手动滚动方向（支持聊天记录向上自动滚动）；遇瞬时跟丢先停顿并尝试轻度回滚接回再降级手动；用户反向滚动或移走鼠标立即让权。
  - `ScrollInput` 绕开 Chromium 的 `Intermediate D3D Window` 投递至 `Chrome_RenderWidgetHostHWND`；识别 WinUI/UWP `InputSite` 直走 `SendInput` 滚轮；必要且无遮挡时临时停靠指针于选区安全点并在结束时还原，一旦检测到用户挪动鼠标立即放弃停靠不抢手；管理员窗拒访提示手动；修饰键/鼠标键按住或松开不足 150 ms 暂停防误缩放。
- **双向与横向拼接（`ScrollStitcher`）**：每行 16 段亮度+边缘签名，以无堆分配平铺 CSR 桶索引并兼顾深色模式稀疏边缘与 ±1 活跃度容差；结合锚点关键帧防连续小步亚像素累积漂移，精确匹配失败时以纳入 `dy=0` 的对称 Birchfield-Tomasi 垂向亚像素包络兜底；结合行级共识抗聊天动图/视频原地动画与带动画滚动干扰，仅认贴边侧边栏并按真实滚动累计位移确认滚出后吸顶/吸底栏；`m_prev` 失配时自动重匹配 `m_farAnalysis`/`m_nearAnalysis` 并用轻量全画布行签名重定位（快速回甩立即接回）；画布按 256 行分块向两端扩展。前 6,000 万像素以内的块放在内存中，后续块与超出该预算的导出图使用退出时自动删除的临时文件映射，保留原始分辨率。单张位图小于 2 GiB，纵向最多 1,048,576 行，横向受宿主图片交接格式限制为 65,535 列。达到图像或存储上限时停止滚动，保留面板供用户导出或取消；横向长截图通过转置复用同一拼接核。`ScrollDiagnostics` 维护 2000 条纯元数据环形日志（去重连续瞬态等待），`WINSHUN_SCROLL_DUMP` 可落盘供 `wsbench --scroll-replay` 离线重放。

## 5. 区域录屏

### 5.1 隔离工作进程与监督机制（`Recorder` / `RecordingWorker`）

媒体控制线程拉起并监督独立子进程 **`WinShunCapture.exe --recording-worker`**（挂入独立生命周期 Job），通过有界 stdio JSON 行传递控制与输入事件，双方共享 QPC 时钟：

- 连续 10 秒无进展（暂停不计）或停止后 10 秒未退出时强杀子进程。
- 硬件编码启动失败或首秒内卡住且尚未落盘时，自动回退一次系统软件编码。
- 首帧前不进入“正在录制”，首帧前取消不调 `Finalize` 并删 UUID 暂存文件；中途失败尽量封装，否则保留 `.partial.mp4` 并报告路径。
- 录制期间禁止 `IdleTrim` 收缩工作集，防页换出导致低级钩子超时。

### 5.2 采集、编码、音频与 GIF 管线（`src/capture/Recording` / `GifExport`）

- **零额外多媒体分发依赖**：Media Foundation DLL 延迟加载，缺媒体组件时仅禁用录屏。
- **屏幕采集与 Win10 1809 GDI 回退**：优先 WGC `CreateFreeThreaded`；在缺少 `IGraphicsCaptureItemInterop` 的 Windows 10 1809（LTSC 2019）或任一 WGC 启动失败时自动回退 GDI（`ScreenDcSource`：逐帧 `BitBlt` 不带 `CAPTUREBLT`、`DrawIconEx` 补光标、Alpha 补 255 上传至同类 BGRA 纹理）。结束 `uninit_apartment` 前必须清 C++/WinRT 工厂缓存。
- **编码与落盘**：SDR 在 GPU 完成裁剪、奇数补偶与 RGB→NV12（MF 分配器 ≤12 样本，硬编零 CPU 回读）；HDR 复用 `Hdr.cpp` 映射（需 CPU 回读）。H.264 High 优先质量模式（固定量化值），画质四档对应编码质量 70/80/90/100（`kQualities`：小体积、标准、高清、超清）和量化值 25/22/19/16（`quantizer`）。两个值都交给编码器（`CODECAPI_AVEncCommonQuality` 与 `CODECAPI_AVEncVideoEncodeQP`）：系统软件编码器只按质量值，显卡编码器按量化值（NVIDIA 没给量化值时才从质量值换算，换算结果与 `quantizer` 相同），只给其中一个时另一类编码器会让各档落在同一个默认值上；拒收量化值的编码器再只按质量值协商一次。协商后从编码器读回它实际持有的模式、质量值和量化值，写进日志的 `rate`（`encoder holds: …`）。AMD 显卡（适配器厂商 `0x1002`）的编码器不走质量模式，其余编码器不接受质量模式时也一样，改按码率：显式设“峰值受限可变码率”（`eAVEncCommonRateControlMode_PeakConstrainedVBR`，平均码率 + 1.5 倍峰值），码率取 Cap 的标准（`videoBitrate`：每像素 0.15 / 0.3 / 0.6 / 1 bit，1920×1080、30 帧约 9 / 19 / 37 / 62 Mbps，上限 100 Mbps；静止画面实际远低于此）；显式模式被拒才只带输出类型的码率、由编码器自定模式。D3D11 视频处理器按 `D3D11_VIDEO_USAGE_OPTIMAL_QUALITY` 建。帧率与画质分开选（MP4：15/30/60 fps）：帧按序号计时（`n × 1 s / fps`），循环用高精度可等待定时器（`Pacer`）等到下一帧；编码跟不上时跳到当前应到的帧号，保存后由 `fallenShortFps` 提示实际帧率。同目录 UUID 暂存成功后原子改名且不覆盖已有文件。
- **2 倍尺寸（`sharpScale` / `Doubler` / `Encoder`）**：H.264 的 4:2:0 每 2×2 像素只存一个颜色，原尺寸下彩色小字和 ClearType 字边的颜色被抹掉（还原度约 30 dB，与编码质量无关）。“超清”在选区不超出 H.264 Level 5.2（每帧 ≤ 36,864 宏块、每秒 ≤ 2,073,600 宏块，单边 ≤ 4096）时把每个像素用 Direct2D 最近邻放大成 2×2 块再编码，色度无损（约 47 dB），体积约 2 倍。依次尝试“硬件 2 倍 → 硬件原尺寸 → 软件 2 倍 → 软件原尺寸”（软件编码只对不超过 1920×1080 的选区放大；无 D3D11 视频设备时不放大），建不起来或第一帧被拒就换下一种；`Result::scale` 记实际倍数，`Result::refused` 记每一种被拒的阶段和错误码并写进日志。监督进程因首秒卡死而重试时固定用“软件、原尺寸”。没按所选的 2 倍保存时，保存后的面板会说明（`Recorder::advice`），不静默降级。
- **按录制帧率出帧（Windows 11 24H2 起）**：`IGraphicsCaptureSession5::MinUpdateInterval` 设为一帧的间隔，系统不再按显示器刷新率（144 / 240 Hz）送帧；240 Hz 屏上录 60 帧时录制进程 CPU 约减半。更早的系统没有这个接口，照常录；日志的 `screen` 带 `paced` 表示已启用。
- **GIF（`GifExport`）**：录制阶段共用 MP4 时间轴（不采音频）；停止后 MF 解码（处理负步幅/填充行/显示孔径）+ WIC 量化写帧（最多保留两帧及变化矩形，四档 10/15/20/20 fps、最长边 960/1280/1920/原尺寸，不放大），成功即删中间 MP4。GIF 不缩小时（输出尺寸等于选区）中间 MP4 同样按 2 倍尺寸录，导出时按 `GifOptions::sourceScale` 缩回选区尺寸，颜色取自每个像素自己（彩色小字还原度约 27 → 39 dB）；中间 MP4 一律用最高编码质量。
- **WASAPI 共享音频**：系统回环与麦克风默认关闭，开启后重采样至 48 kHz 双声道 PCM 混音编 AAC 128 kbps；设备不可用时明确报错而非静默无声。每路声音由 `AudioTrack`（`RecordingAudio`）放到录制时钟上：一段声音只有开头按数据包的 QPC 时间定位，后面的包首尾相接，时间只用来量偏离，超过 5 ms 时每约 480 帧补/减 1 帧慢慢拉回；包的时间先经 `audioPacketTime` 校正。录屏结束的日志带每路的 `packets / breaks / late / frames corrected / times within … ms`。

### 5.3 点击高亮、鼠标拖尾与按键提示

- **点击高亮（`RecordingPointer` / `RawClicks`）**：录制期间订阅鼠标 Raw Input，按物理坐标与消息时钟送 `ClickStream`（≤16 待处理、≤8 个 0.5 s 脉冲，滤除选区外与控制条），Direct2D 合成至独立 BGRA 纹理。`PointerOverlay` 自下而上合成：拖尾 → 点击脉冲 → 自绘指针 → 键帽。
- **鼠标拖尾（`CursorTrail` / `CursorArt` / `PointerTrail`）**：仅在同时录指针时生效（面板里指针关着时拖尾显示为关，点开拖尾会一并打开录指针，不做置灰的死按钮）。工作进程每轮主循环（≥60 次/秒）取 `GetCursorInfo` + `GetPhysicalCursorPos`，移动 ≥0.5 px 才记采样，采样存活 0.5 s；以相邻采样中点为端点、采样为控制点的二次曲线平滑成折线，每点带 life（指针处 1）与 place（尾 0），宽度 = 指针尺寸 × 6/32 × life、不透明度 = life，停下后尾部先到期、整条线缩回指针。拖尾先以 `D2D1_PRIMITIVE_BLEND_COPY` 画进按需增长的透明中间位图（新段覆盖旧段，自交处不叠色，指针端平头），再叠到帧上。拖尾必须在指针之下：WGC 关 `IsCursorCaptureEnabled`（1903–1909 无该接口时指针仍在帧里，拖尾只能盖在其上：不再自绘，记一条日志）、GDI 源不画指针，由 `CursorShapes` 按 Windows 实际显示重画——标准指针（与 `LoadCursorW(IDC_*)` 句柄比对）按 `CursorBaseSize`（缺省 32）× 显示器缩放取尺寸（`GetIconInfo` 只给系统 DPI 的默认尺寸，放大指针时会小一截），自行解析 `HKCU\Control Panel\Cursors` 方案文件（`cursorFileFrames`）：.cur 取恰为该尺寸的那一帧原样（经 `CreateIconFromResourceEx` 按原尺寸解码，与 DWM 所画逐像素一致；`LoadImageW` 按尺寸加载会改从更大帧重采样，轮廓差约 1 px），无此尺寸取次大帧平滑缩小；.ani 按 `anih`/`rate`/`seq ` 步进各帧；解析失败才退回 `LoadImageW`，无文件则平滑缩放句柄图；程序自带指针保持原尺寸，动画经 user32 导出的 `GetCursorFrameInfo` 按帧时长步进；读不出的指针该帧不画，每个句柄记一条日志（每次录制至多 8 条）；单色/无 Alpha 指针按 AND/XOR 拆成覆盖图与反色掩码，反色部分用 `D2D1_COMPOSITE_MODE_MASK_INVERT`。颜色取自箭头指针的饱和色（按色相分桶，取最多的 ≤4 种，亮的在尾、指针端亮度夹在 0.11–0.29），黑白指针用中性灰。暂停时清空。
- **按键提示（`KeyHook` / `keycaps::Model` / `KeycapRender`）**：仅于录制中、未暂停、前台非本进程窗口时在独立高优先级线程挂载 `WH_KEYBOARD_LL`/`WH_MOUSE_LL`（先 `CallNextHookEx`），避免与自身 Raw Input 冲突；250 ms 定时器对比 `GetLastInputInfo` 与回调时间戳超过 500 ms 时自动重装防 `LowLevelHooksTimeout` 静默卸载；`KeyBook` 用 `GetAsyncKeyState` 纠偏遗漏松开的修饰键。位置（`[Capture] RecordingKeysPlace`，`keycaps::Place`，#628）：四角与上下边中点共六处，默认右下；面板“按键”行右侧的 `PlacePicker`（显示按键或鼠标按键时才出现，不显示时仍计入两列/一列的宽度判断，免得切换时版面跳动）。`keycaps::place` 让最新一行贴着所在的边（底部往上叠、顶部往下叠），`clearOf` 在一组键帽出现时若鼠标正在所选角上就换到同一条边的另一头（居中不换）。入场不是一步到位：不透明度 160 ms 线性淡入，`Model::offset` 按各行 `shown` 时刻无状态地算出离位距离（自身从边上 `riseFor` 处滑入，较新的行入场时让出一个行距，200 ms 三次缓出），30 帧下也有 5–6 帧过渡；最旧的行在远离边的一端，过期移除不牵动其他行。
- **隐私硬约束**：按键只渲染进视频帧，绝不写入日志、诊断或磁盘；内存仅存屏幕上最多 3 行；录制一结束立刻清空队列（早于 GIF 导出）。

## 6. 演示与白板（`Presenter` / `PresenterHost` / `LaserTrail`）

- **状态与多屏模型（`Presenter` / `PresenterState.h`）**：支持 `Closed`、`Draw`、`Through`（穿透，开白/黑板时禁止穿透）。`Esc`/右键阶梯回退而不清墨迹。每屏持有桌面透明墨迹 `desk` 与按需板面模型 `boardModel`（`W` 白板、`K` 黑板），复用 `AnnotationModel` 与透明合成（禁用打码与吸管），跨屏共享撤销栈，状态存 `presenter.ini`。
- **窗口与防遮挡（`PresenterHost`）**：每屏 8 位 Alpha 透明画布 `PresenterOverlay.qml` + 浮动不抢焦点 `PresenterToolbar.qml`（按 `inputRects` 同步输入掩码），监听前景/重排 WinEvent 自动抬升，隐藏 20 s 走 `releaseIdleGraphics`。
- **激光笔（`LaserTrail`）**：按 `X` 切换，`kLifeMs = 600` ms、最多 512 点，闭合轮廓按绕数填充避免自交叠色，不进撤销栈。

## 7. 测试与离屏预览入口

| 类别 | 入口与覆盖范围 |
|---|---|
| 截屏与状态机 | `tst_capture`、`tst_captureui`、`tst_capturekeys`、`tst_capturesettings`、`tst_printscreen`、`tst_numberhints` |
| 快捷键响应 | `WinShun.exe --probe-runtime <输出目录> --runtime-plugins <只含 winshun.capture 的父目录> --capture-shortcut-check --renderer d3d11` 在隔离配置中实际按键，记录插件卡片、收藏与截图设置三轮配对的遮罩出现时间，检查搜索框先收起、遮罩获焦与 Esc 取消。结果见 `capture-shortcut.json`。 |
| 标注与打码 | `tst_annotate`、`tst_annotmodel`、`tst_smartredact` |
| 编辑、贴图与 UIA | `tst_editor`、`tst_pinwindow`、`tst_pinclipboard`、`tst_stage7`、`tst_pinkeep`（重启后恢复：清单与文件删除边界、内容读写、离屏挪回、真实 `PinManager` 的保存与不抢焦点恢复） |
| 晾衣绳 | `tst_clothesline`（几何、触发与收起、存储与文件删除边界）、`tst_capturesettings`（`lineOptions`） |
| 长截图与录屏 | `tst_stitch`、`tst_scrollalignment`、`tst_recording`、`tst_keycaps` |
| OCR、公式与演示 | `tst_ocr`、`tst_formula`、`tst_formulareader`、`tst_presenter`、`tst_lasertrail`、`tst_displaypulse`、`tst_graphicsloss` |
| 独立离屏预览 | `WinShunCapture.exe --app-dir <Win顺目录>` 配 `--preview-capture-tools` / `--preview-capture-settings` / `--preview-recording` / `--preview-long-capture` / `--preview-ocr` / `--preview-formula` / `--preview-presenter`（退出码为 QML 警告数，校验失败返 4）；`--preview-capture-tools <目录> --overlay-memory --renderer d3d11` 在真实各屏上预建后连续截图、取消，每次交还驱动缓存后报提交内存与专用/共享显存（显存须回到 64 MB / 16 MB 以内）、唤起耗时，并核对每次截图的第一帧按整屏尺寸绘制（缩小过的遮罩若先按旧尺寸画，揭开时会闪一帧拉伸图），最后把设备保留时间改成 2 秒，核对设备释放后再截图；`--preview-capture-tools <目录> --overlay-pixels --renderer d3d11 [--scale 1.5] [--prewarmed]`（`--prewarmed` 先像插件启动后那样预建并缩小遮罩，核对放回整屏后的画面）在屏幕上用随机像素铺满每块显示器、起真实遮罩、轮流在各屏框选并回读屏幕，逐像素核对冻结图（选区内完全一致、其余部分与其他屏压暗后一致，并查遮罩多出的像素不盖相邻屏、不接它的点击，#510），不带 `--scale` 时用各显示器自己的缩放；`--preview-capture-tools <目录> --brush-performance` / `--arrow-performance --renderer d3d11 --scale 1.5` 在真实遮罩上以最高 500 Hz 送鼠标事件，前者连画 12 秒画笔，后者先画 16 条曲线箭头（一半空心）再悬停 4 秒、拖出一条大空心曲线箭头 8 秒，写出 CPU（单核 %）、每帧间隔与每次移动的处理耗时（`performance.json` / `arrow-performance.json`）；`--preview-capture-tools <目录> --elements "x,y;x,y" --renderer d3d11` 对当前屏幕起一次真实截图，把指针移到各点（虚拟桌面物理像素），打印框到的各层并存遮罩图；不带 `--renderer d3d11` 时走软件渲染，数字不代表真实截图 |
| 晾衣绳实屏自检 | `WinShunCapture.exe --app-dir <Win顺目录> --preview-capture-tools <目录> --line --renderer d3d11 [--pointer] [--drop-target x,y --drop-log <文件>] [--dark]`：先像插件那样预建截图遮罩，再在真实屏幕上用自造图片和独立数据目录跑真实的 `LineHost` / `LineWindow`，回读屏幕核对窗口尺寸、不抢前台、卡片图片逐像素一致、新图自动放下，并写出 `performance.txt`（收起时看鼠标的次数与耗时、滑下和摆动的帧数与帧间隔、静止时的帧数与 CPU、放下前后与收起后的提交内存）；`--pointer` 另外移动真实鼠标（结束放回）核对顶边停留放下、路过不放下、卡片上接鼠标而卡片之间穿透、单击复制不抢焦点、双击按所选动作、连着取下两张时绳子不收且下一张来到鼠标下、停在触发带一端（卡片范围之外）绳子放下后不再收起、移开收起；`--drop-target` 把一张卡片用真实鼠标拖到另一个程序的窗口上，由它把收到的文件名写进日志 |
| 专用探针 | `recording-probe`、`wsbench --scroll-replay <目录>` |
