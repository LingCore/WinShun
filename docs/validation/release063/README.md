# Win顺 0.63.0 发布验证

正式版在 Windows 11 上用 MSVC 2022 和 Qt 6.12.0 构建。本地与远端分支均只有 `main`，没有工作树；发布提交为 `d4bc3b66`（标签 `v0.63.0`），推送方式为默认的**正常推送（分批）**。用户要求这一版少做测试，所以只跑了改动涉及的几组。

## 对 #546 改动（Gemini 提交 `ce8eef16`、`40ee37ae`）的审查

- **插件清单 `resources/plugin.manifest`**（SegmentHeap、Common-Controls v6、asInvoker、longPathAware）：主程序和 `WinShunExtract` 早已用 SegmentHeap。担心它让沙盒里的插件起不来（`ERROR_DLL_INIT_FAILED`），实测带清单的 `WinShunOcrSearch.exe` 在沙盒里跑 `tst_ocrsearch` 通过；`tst_plugin` 五次里失败一次，它不用这几个带清单的程序，与清单无关。
- **截图遮罩按需建**：启动时不再预建各屏遮罩和字体，换来未用时的内存大降；代价是开机后第一次截图慢一些（画面在按键时已定格，不漏菜单）。权衡后保留，并写进使用说明和发布说明。
- **改正一处**（`3386261d`）：贴图历史 48 MB 上限把还没编码的整幅位图也算进去，一张三屏整图（约 100 MB）就会把其余历史全挤掉；改为只算已编码的 PNG 和工程，`tst_pinhistory` 跟着改。
- 共享 OCR（快捷取字、截图翻译与识别窗口共用一个识别器）、录屏控制消息节流、设置页 20 秒后卸载、`QT_D3D_NO_FLIP` 的设置与清除、DisplayPulse 关适配器：逐段读过，没有发现问题。

## 对应功能的回归

- 改动涉及的测试通过：`tst_pinhistory`、`tst_ocr`、`tst_ocrsearch`、`tst_gestures`、`tst_idletrim`；发布前各自的提交里还跑过 `tst_core`、`tst_shelllaunch`（直接运行）、`tst_clipboardpinnedesc` 等。
- #452 用 `docs/validation/issue-452/run-game-check.ps1` 在本机真实桌面上跑模拟全屏游戏通过（见该目录）；#437 有 `tst_shelllaunch revealInBackgroundExplorerTab`（需 `WINSHUN_EXPLORER_TABS_TEST=1`）。

## 截图与官方插件

- 这一版没有新界面，沿用已有海报。
- 有改动的官方插件四个，均已发布到 `LingCore/WinShun-plugins`（提交 `aa372fd`，工作流 46871617789），线上 `index.json` 已核对，SHA256 与本地包一致，权限不变：
  - **截图与录屏 `winshun.capture` 1.1.52**（11,443,297 字节，SHA256 `74274fb8e88d…`）。
  - **鼠标手势 `winshun.gestures` 2.3.7**（1,537,446 字节）。
  - **图片文字搜索 `winshun.ocr-search` 1.0.41**、**开发工具 `winshun.devtools` 1.0.16**：构建时按宿主版本写入最低版本，要求 Win顺 0.63.0。
- 四个包都从 `d4bc3b66` 构建（编进了改动过的 `IdleTrim`、`IdleGraphics`、`GameGuard.h`、`FileManagers.h` 与清单）。

## 安装与升级

- 隔离安装器测试 `tools/verify-installer.ps1` **6/6 通过**（两次打包都通过）。
- 本机应用内升级实测 `-Mode InApp`：`0.62.0 → 0.63.0`，走增量包 `…-delta-from-0.62.0.zip`，50.5 秒，新版本以普通权限启动，索引服务、自启任务、设置和历史保留。发布后用 `-Mode Setup` 装上正式发布的安装包（10.3 秒），已装 `WinShun.exe` 的 SHA256 `0c74687363b3f8c99afbd1a993a0be27c0a63de3bbbacfbc4edaad8dc7ed902b` 与两次构建一致。
- 3 份增量包（自 0.62.0、0.61.0、0.60.0）均经 `WinShunDelta apply` 还原并逐文件比对一致。
- **没有覆盖的**：截图插件 1.1.52 没有在真实桌面上实测首次截图（按需建遮罩）的速度与画面；#452 没有在报告者的游戏和 Windows 10 机器上实测；便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级。

## 发布后核对

- **GitHub Release**：`v0.63.0` 已公开并为最新正式版，标签指向 `d4bc3b661dd9e043d01aa0c9ed7f246dd7bd6159`；7 个文件的 SHA256 与本地 `SHA256SUMS.txt` 一致。[GitHub Release](https://github.com/LingCore/WinShun/releases/tag/v0.63.0)
- **lcstp.com**：安装版与便携版两条接口都已是 `v0.63.0`，大小和 SHA256 一致，正文带增量行、无立即推送行。镜像列表里只有 gh-proxy.com、ghfast.top，没有 cnb.cool（CNB 附件补传后约 15 分钟复查仍是如此），要在服务器那边查。
- **CNB 国内镜像**：发布脚本这一步因读不到令牌失败（推送时临时替换了 git 凭据助手），之后单独重跑 `scripts/cnb-mirror.ps1`，8 个文件已上传并回检。[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases/tag/v0.63.0)
- **Scoop 清单**：`a582a19b` 更新到 0.63.0。
- **Issue 处理**：已回复并关闭 #437、#414、#472、#452、#546。剪贴板钉住时 `Esc` 能关（`c6eebe56`）来自群里反馈，没有对应 issue。
