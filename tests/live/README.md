# 实机测试

`ctest` 覆盖不到、要在真实桌面或真实第三方软件上跑的检查。改到“改什么时跑”那一列的代码才跑，用法写在各脚本开头。

“影响”一列：**无**＝只启动被测的 exe，用标准输入输出对话；**桌面**＝会弹出窗口或模拟按键，跑的时候别碰键盘鼠标；**退出 Win顺**＝先退出用户正在用的那份，结束后再启动；**管理员**＝会弹 UAC。

| 文件夹 | 改什么时跑 | 影响 |
|---|---|---|
| `calendar-clock` | 任务栏时钟的 XAML 点击处理，检查一次点击是否同时触发外层按钮和日历 | 桌面，点击测试窗口，不连接资源管理器 |
| `tray-update` | 托盘“检查更新”在已有可用版本时重新查最新版，使用本机模拟更新源 | 隔离桌面，需独立登录会话内没有运行中的 Win顺，不安装 |
| `archive-plugin` | 压缩包搜索插件、`src/archive-reader` | 无 |
| `semantic-plugin` | 按意思找：`empty`（没有文件时说什么）、`keep`（更新后索引还在）、`status`（建索引的进度）；`fake_embeddings.py` 是假的模型服务，也给 `wsbench --semantic` 用 | 无 |
| `table-ocr` | “复制为表格”的识别；`corpus.py` 造样本，`score.py` 打分 | 无 |
| `win10-clipboard` | 插件沙箱的剪贴板限制（#435） | 读写一次剪贴板并还原 |
| `ocr-search-plugin` | 图片文字搜索插件的窗口和索引 | 桌面 |
| `plugin-recovery` | 插件的启动、升级恢复、安装并启用、权限确认 | 桌面 |
| `onboarding` | 首次使用引导里安装截图插件、断网重试 | 桌面 |
| `capture-hotkeys` | 截图的全局快捷键和 `Esc` | 桌面 |
| `capture-collage` | 拼图：截图时 `Alt+D` 加入、拼图窗口到前台、`Ctrl+S` 保存、关闭后清空；不写剪贴板 | 桌面 |
| `topmost` | 窗口置顶插件；`border.py` 查置顶的边线 | 桌面 |
| `explorer-tabs` | 资源管理器标签页插件：`session`（关掉的窗口恢复）、`wine`（`Win+E`） | 桌面 |
| `file-dialogs` | “打开/另存为”旁的搜索条：`autojump`（跟随资源管理器）、`bandizip`、`blender`（各要装这个软件）、`measure-dialog-bar-typing.ps1`（逐键耗时） | 桌面 |
| `space-preview` | 文件夹里什么都没选时按空格（#815）；`-Opus` 在 Directory Opus 里 | 桌面，退出 Win顺 |
| `ctrl-g` | 对话框里按 `Ctrl+G` 跳到资源管理器的文件夹 | 桌面 |
| `game-fullscreen` | 独占全屏的游戏上打开剪贴板（#452），要有独立显卡 | 桌面，占用全屏约 20 秒 |
| `photoshop-paste` | 往 Photoshop 里粘贴（#432），要装 Photoshop | 桌面 |
| `clipboard-window` | 剪贴板窗口的按住快捷键、点选、粘贴（#538、#539） | 桌面，退出 Win顺 |
| `list-row-names` | 读屏软件读到的行名 | 桌面，退出 Win顺 |
| `menu-first-show` | 右键菜单第一次弹出的速度 | 桌面，退出 Win顺 |
| `launch-focus` | 在启动前和 AutoHotkey v2 脚本入口分别查前台，核对窗口位置、输入框焦点或桌面多选 | 需 pywin32，`--source window` 或 `--source editor` 用独立窗口，默认临时选中两个桌面图标 |
| `dialog-nav-elevated` | 管理员权限程序的“打开”对话框（#143） | 桌面，管理员 |
| `paste-elevated`、`hold-paste` | 往管理员权限的窗口里粘贴（#277），按住快捷键粘贴（#287） | 桌面，管理员 |
| `idle-memory` | `--idle-open-check`：内存被别的程序拿走后再呼出 | 管理员，整台电脑会卡一下 |
| `share-load` | 读 NAS 时资源管理器卡不卡：在 WSL 里搭一台慢的 Samba | 一个临时的 WSL 系统 |

不用脚本、只用程序自带的检查：`WinShun.exe --probe-runtime <目录> --dialog-live-check --file-dialog-window <窗口句柄>` 让真实的 App 对着一个真实的“打开”对话框工作，参数见 [PastePlainProbe.h](../../src/app/probes/PastePlainProbe.h)。
