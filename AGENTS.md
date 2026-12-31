# Win顺 项目约定

C++20 + Qt 6 Quick 的 Windows 搜索与启动工具。代码、注释和测试说明它怎么工作，这里只写它们说不了的。

`python tools/check_repo.py`（几秒，不用编译）守住能机械检查的规则，`--list` 列出全部；改完先跑它，再跑相关测试。

## 动手前读哪份

| 要改的东西 | 先读 |
|---|---|
| QML、`Glyph`、150% 缩放发虚、DWM 圆角/Mica、`ListView` 卡顿、UIA `Accessible.role`、多个 QML 引擎 | [pitfalls/ui-qml-and-windows.md](docs/pitfalls/ui-qml-and-windows.md) |
| 双击键、全局热键、`bringToFront`、剪贴板、`KeyRouter`、粘贴、打开/另存为对话框、资源管理器、拖放圆盘、任务栏框 | [pitfalls/input-dialogs-and-explorer.md](docs/pitfalls/input-dialogs-and-explorer.md) |
| MFT/USN、目录链接、`WinShunExtract`、SMB/WebDAV/WSL、`FileIndex` 锁 | [pitfalls/indexing-and-storage.md](docs/pitfalls/indexing-and-storage.md) |
| 截图遮罩、HDR、标注、贴图、长截图、录屏、OCR | [pitfalls/capture-ocr-and-recording.md](docs/pitfalls/capture-ocr-and-recording.md) |
| 插件沙箱 `strict`、`WinShunPluginHost`、MCP、`ws.exe`、官方插件 | [pitfalls/plugins-mcp-and-cli.md](docs/pitfalls/plugins-mcp-and-cli.md) |
| `installer/`、应用内更新、`WinShunService`、CMake、`lupdate`、`IdleTrim`、崩溃、`--preview-*` 和探针、**任何递归删除** | [pitfalls/installer-build-and-testing.md](docs/pitfalls/installer-build-and-testing.md) |
| 线程、DPI、异常提示与诊断、安全和隐私边界（各处通用） | [pitfalls.md](docs/pitfalls.md) |
| 主题部件 `Look.qml`、`Hook`，颜色令牌（用法写在 `Theme.qml` 旁） | [themes/README.md](src/app/qml/themes/README.md) |
| AutoCAD、Blender、WPS、Tessoa、XYplorer 等自绘文件窗口 | [dialog-compatibility.md](docs/dialog-compatibility.md) |
| 文件对话框搜索条不见、跳转失败的现场诊断 | [独立对话框诊断工具](tools/dialogreport/README.md) |
| 插件协议、宿主界面、SDK；同步协议 | [plugins.md](docs/plugins.md)、[DEVELOPMENT.md](src/plugins-sdk/DEVELOPMENT.md)、[shunsync-protocol.md](docs/shunsync-protocol.md) |
| 发布新版本、海报和截图、插件库、CNB 镜像 | [releasing.md](docs/releasing.md)、[screenshots/README.md](tools/screenshots/README.md) |
| OCR 准确率、内存占用的测量 | [ocrtest/README.md](tools/ocrtest/README.md)、[memreport/README.md](tools/memreport/README.md) |

## 功能边界（#481）

- 本体只做核心：找文件和文件里的字、打开应用和系统设置、剪贴板历史、“打开/另存为”对话框集成，以及它们的速度、稳定性和内存。
- 其余新功能做成插件；既不属于核心、又不适合做插件的不做。“某软件有这个功能”不构成理由，要看它解决了本项目用户的什么具体麻烦。
- 修 bug 找根因：先写能复现的测试，再改实现；同类入口一并检查，不在症状处加特判。
- 只有反馈者现场能验证的问题，先查代码和已有日志。证据仍不足时，直接在原 issue 回复里提供独立诊断工具，不让对方等下一版。按可能的原因一次收齐正常与失败路径、环境、阶段和错误码；先在本机验证能运行、报告够用且不含个人内容。让对方尽量只操作一次、回传一个文件，工具不自动上传。

## 安全边界

- 先确认再做：退出或替换用户运行中的 Win顺、改动用户 `data`、破坏性清理、对外推送、发版。已授权的实现和修复直接做到构建与验证完成。
- Win顺 是单实例：界面验证用构建目录里的 `WinShun.exe --preview-* --renderer d3d11` 离屏出图（部署出来的是发给用户的那份，不带预览和探针）；必须实跑时用隔离的 `--profile <dir>`，其 ini 的 `[Launcher]` 写 `ExplorerMenu=false`、`UriProtocol=false`，并用独立的 `-OutputDir`。
- 递归删除会顺着目录联接清空它指向的内容，且不经回收站。只删自己创建并核对过绝对路径的目录，先单独删掉里面的链接；测试的联接只指向测试自己的数据。测试超时、卡住或清理异常时立即停下按文件核查，证明不了没删就如实告诉用户可能已删。
- 测试用 `scripts/test.ps1`：它自己挑出改动能影响到的（[原理和取舍](tools/testscope/README.md)）。测试要少而有用，不重要的直接删。改过 `installer/` 或启动安装程序的代码，提交前跑 `tools/verify-installer.ps1`。

## 工作区

- 在 PowerShell 里用 `scripts/build.ps1` 编译，不经 Git Bash。任务的构建、探针和日志放 `build/<任务名>/`，部署放 `dist/<任务名>/`，独立源码放 `.worktrees/<任务名>/`，用完由创建者清掉（成功和失败都清）。
- 不往仓库写计划、验证记录、改动小结或截图证据：结论写进提交正文或 issue。会反复用到的实机脚本放 `tests/live/<名称>/`，记进[清单](tests/live/README.md)。
- 新踩的坑：能用类型、检查或测试挡住的就挡住；挡不住的写进对应的 pitfalls，一条一个“现象 → 做法”，原地更新，不写日期流水账。

## 界面

- 紧凑、现代、简洁，4 套主题的浅色和深色一致，100%–175% 缩放按实际像素检查。
- 功能图标用内置的 Phosphor（`Glyph { iconName: … }`），同一含义复用同一图标；没有合适的才按它的网格、线宽、端点和留白在统一入口补绘 Regular/Fill。“复制完整路径”保留自定义设计，品牌、系统文件和用户图片保留原样。
- 涉及外部程序、系统组件、权限、网络或驱动的失败不能只写“打不开/失败”：说清常见可自修原因，异常故障给可读阶段或错误码，引导导出 `WinShun-diagnostics.zip` 并同步写日志与结构化诊断（详见 [pitfalls.md](docs/pitfalls.md#异常提示与可诊断性)）。
- 用户可见的改动同步 [docs/使用说明.md](docs/使用说明.md)、中英文 [README.md](README.md) 和 [docs/features.en.md](docs/features.en.md)。

## 发布新版本

用户说“发布新版本”“发新版”即按 [releasing.md](docs/releasing.md) 走完整流程；文档、新版截图和官方插件库同步都是必做项，验证失败不发布，单次要求只发一次。
