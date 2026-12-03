# 2026-12-03 一轮：#547–#552

Windows 11 26200，150 % 缩放，Qt 6.12.0，MSVC 构建（`build/issues1203`）。界面检查用 `--preview-results` 离屏出图，真实窗口检查用 `--probe-runtime`（临时配置、注册表沙箱，不碰正在运行的 Win顺）。

| 问题 | 做法 | 验证 |
|---|---|---|
| #547 圆角、Logo | 自定义圆角不做（窗口保留系统圆角）；剪贴板和对话框旁的搜索框跟随“搜索框显示 Logo” | `--clipboard-send`、`--search-navigation`：关掉 Logo 后输入框从原来 Logo 的左边开始，打开后回到原位，0 警告。见 `547-*.png` |
| #548 资源管理器选中项看不清 | 同步选中的文件加强调色框（`win::SelectionMark`） | `--folder-typing` 真实资源管理器 71 项全过，其中 9 项是这个框：位置等于 UIA 取到的选中项、层级在资源管理器之上启动器之下、鼠标穿透不抢焦点、边线是强调色 `#0067c0`、跟着上下键移动、结果不在文件夹里或收起时消失、滚动到列表末尾时从旧行一步跳到新行（无中间错位）。UIA 查询一次约 22 ms。见 `548-explorer-frame.png`、`548-folder-typing.json` |
| #549 Rustyfiles | 读它的状态管道（需用户开 “Let scripts read the open folders”），关着时提示一次 | `tst_core::rustyfilesState`（解析、`enabled:false`）、`tst_shelllaunch::rustyfilesStatePipe`（假窗口 + 假管道：识别窗口、`Ctrl+G` 文件夹、建议顺序、关闭时回调）通过 |
| #550 钉住的剪贴板按快捷键不关 | 快捷键再按一次就关，钉住时也一样 | `--clipboard-pinned-esc` 离屏通过；`--pinned-esc-check` 真按键：打开即钉住、Esc 关闭、快捷键关闭、粘贴交还按键后快捷键仍关闭，全部通过。见 `550-pinned-esc.json` |
| #551 第三方缩略图程序崩溃带走 Win顺 | 处理程序只在 `WinShunExtract.exe --thumbnails` 子进程里运行 | `tst_commandicons` 11 项全过，其中 `aCrashingHandlerTakesOnlyItsHost`：让子进程对某类型崩溃，Win顺 不受影响，日志写明模块和偏移，该类型此后 100 ms 内直接拒绝，PNG 照常出图；卡住 1.5 s 的类型同样被拒绝。测试后没有残留的 `WinShunExtract` 进程 |
| #552 对话框搜索框 | 第 1 点已有设置（设置 › 系统整合 › 对话框 › 搜索的范围）；第 2 点：类型关键词、`:folder` 和快捷筛选关键词 | `tst_dialogbarsuggestions` 10 项全过 |

另跑了改动涉及的 `tst_explorerview`、`tst_opusfocus`、`tst_foldermenu`，全部通过；`tst_shelllaunch`、`tst_commandline`、`tst_commandicons` 等共用源文件的目标都能编译。

`tst_core` 在工作树路径（含 `.worktrees` 点目录）下的 `relocatedPersonalFoldersKeepPriority` 失败，与本轮无关：同一可执行文件复制到普通路径下通过，主工作区构建也通过。
