# Win顺 0.65.0 发布验证

正式版在 Windows 11 26200（2560×1600，150 %）上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版包含 0.64.0 之后的改动：
- 截图插件的曲线箭头和打码涂抹（1.1.54，见 [capture-curved-arrows](../capture-curved-arrows/README.md)）
- 任务视图里的快捷键（1.1.55，见 [capture-task-view](../capture-task-view/README.md)）
- 设置搜索
- 在 XYplorer、Directory Opus、Total Commander 里打开所在位置
- #553、#556、#560、#561、#563 一轮（见 [issues-1204](../issues-1204/README.md)）
- #564 内存紧张时锁住常驻内存（见 [issue564-held-pages](../issue564-held-pages/README.md)）
- 两个外部 PR：#558（剪贴板页签拖动、隐藏，开始菜单搜索框）、#559（插件用宿主界面开窗口）

## 发版途中加的选中框开关（#556）

第一次发布还没传到 GitHub 时，按要求给资源管理器里选中文件的框加了开关（`28ed79aa`），一起进这一版：
- **设置 › 系统整合 › 文件管理器**，“在资源管理器里直接打字搜索”下面的“给选中的文件加框”（`Launcher/ExplorerTypingFrame`，默认开）。
- 关掉后上下键照样在资源管理器里选中文件，只是不画强调色的线；AI 设置里也能改。
- 跑过 `tst_settings`（默认值和读写）、`tst_settingssearch`（中英文）、`tst_aisettings`、`tst_settingsnav`、`tst_selectionmark`，6 个 ctest 条目全过。
- 重跑插件比对：开关没有改到任何插件编进去的代码，已发布的 4 个插件不用重发。
- 正式包从含开关的提交重新打。下面的应用内升级实测用的是加开关之前那一次打出的包；正式包发布后另用安装程序升级实测一遍（见文末）。
## 合并与清理

PR #558、#559 原先在分支 `pr-558-559`（工作树 `.worktrees/pr-558-559`）。发版时把它变基到当时的 `main` 上，再快进合并，作者署名保留。合并后删除了工作树和分支，本地现在只有 `main`。删除前确认过工作树里没有目录链接，除被忽略的 `build/` 外没有别的文件。

## 测试

只跑这次改动涉及的 14 组（`release.ps1 -Tests`）：
- `tst_pluginui`、`tst_appearance`（4 种缩放）、`tst_hotpages`、`tst_idletrim`、`tst_jumptargets`、`tst_selectionmark`
- `tst_annotate`、`tst_capture`、`tst_core`、`tst_panelfill`、`tst_settingssearch`（中英文）、`tst_recording`、`tst_clipboard`、`tst_placement`

结果：
- 18 个 ctest 条目中 17 个通过。
- `tst_core` 在这次 ctest 里失败一次。Qt 测试程序在这台机器上不往管道输出，日志里没有留下是哪一项。
- 随后用同一个程序、同一个工作目录（`build\release\tests`）单独跑了两遍，都是 335 项通过、0 项失败、7 项跳过，没有复现。记为一次未查明原因的失败。
- 程序没有改动，之后的打包没有再跑测试。

各项改动在各自那一轮已做过实际验证（见上面各验证目录）。PR #559 合并前跑过 `tst_pluginui`。PR #558 合并前跑过 `--preview-results --clipboard-send` 和开始菜单搜索框的实测。

## 截图

重拍海报 `docs/images/typing-frame.jpg`：#556 之后，资源管理器里选中的文件只画一条一像素的强调色线，不再铺底色，0.64.0 的海报已经不对。

做法：
- 用 `dist\release065` 的程序、演示文件夹和演示配置，在真实桌面上实拍（`tools/screenshots/run.ps1 -Scene scenes\release065.txt`）。
- 从三张里选了选中项是文件夹直接子项、框看得见的第一张，只合成这一张海报。
- `docs/截图.md` 的地址固定到图片提交 `c4e6d850`。
- 拍完主题和壁纸恢复原样，本机装的 Win顺 重新启动。

其他改动的界面布局没变，沿用原有海报。剪贴板页签的默认样子没变，拖动和隐藏是操作，没有补图。

## 官方插件

比对方法：逐个比对 17 个由本仓库构建的官方插件。比对的是它们编进去的源文件（`ninja -t inputs` 加各目标的头文件依赖，再加各自的 `package` 目录），与插件库里已发布版本说明中的源码提交之间有没有变化。

有变化、升版并发布到 `LingCore/WinShun-plugins` 的 4 个：
- **截图与录屏 `winshun.capture` 1.1.56**（11,492,778 字节，SHA256 `82183bb7af5b…`）。改动：
  - #563 录屏按 `Enter` 开始
  - 开始菜单搜索框里打了字时也能截图
  - 窗口前置的共用代码
  - 内存紧张时锁住留给下次截图的部分（#564）

  安装包里带的 `library-plugins\winshun.capture` 与插件库里的包逐文件相同。
- **鼠标手势 `winshun.gestures` 2.3.8**（1,537,620 字节），用共用代码重新编译。
- **开发工具 `winshun.devtools` 1.0.17**（1,084,505 字节）、**图片文字搜索 `winshun.ocr-search` 1.0.42**（1,409,340 字节），用共用代码重新编译。构建时按宿主版本写入最低版本，要求 Win顺 0.65.0。

四个包上传后，GitHub 记的 SHA256 与本地包一致，权限都没变。源码提交是 `d733c4f5`。

其余插件：
- 编进去的代码里只有 `src/plugins-sdk/winshun.h` 与它们的发布提交不同，而且是 0.64.0 之前的变化（0.64.0 记录里已核对过），0.64.0 之后没有改。
- 网页搜索没有程序，`package` 目录没变。

所以其余插件不重新发布。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：加开关前那次打包和最后正式打包各跑一遍，都是 **6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序）。`installer-test.json` 是正式打包那次的。
- **增量包**：
  - 打包时从 GitHub 下载 0.64.0 的便携包卡住（十分钟 0 字节，CNB 镜像约 20 KB/s），第一次打包没有出增量包。
  - 为此给 `release.ps1` 加了 `-EarlierPackages`（`c1448ef5`）：本机留着的已发布便携包，SHA256 与 GitHub 给这个附件记的一致才用。这次用的是 `dist\release064`、`release063-publish`、`release062-publish3` 里的三份，都与 GitHub 记录一致。
  - 正式打包生成 3 份增量包（自 0.64.0、0.63.0、0.62.0，8,934,679–9,333,173 字节），都经 `WinShunDelta apply` 还原，并与部署目录逐文件比对一致。
- **本机应用内升级实测** `-Mode InApp`：
  - 本机装的 0.64.0 走软件内更新升到 0.65.0，下载的是 `WinShun-0.65.0-x64-delta-from-0.64.0.zip`（8,769,706 字节），用时 52.6 秒。
  - 升级后服务在运行，新版本以普通权限启动，开机任务、设置和历史都保留（历史文件的 SHA256 不变）。
  - 装好的 `WinShun.exe`（`1f6fce7e…`）与打包目录里的相同。结果见 `inapp-upgrade.json`。
  - 这一遍用的是加开关之前那次打出的包。
- **发布后的安装程序升级实测** `-Mode Setup`：
  - 用发布的 `WinShun-0.65.0-x64-setup.exe`（SHA256 `765526da…`，与 GitHub 记录一致）装在上面那份 0.65.0 上，退出码 0，用时 12.5 秒。
  - 之后服务在运行，Win顺 以普通权限启动，开机任务和历史保留（历史文件的 SHA256 不变）。设置文件只多了 `ExplorerTypingFrame=true` 一行。
  - 装好的 `WinShun.exe`（`e0218965…`）与发布包里的相同，含新开关。结果见 `setup-upgrade.json`。
- **没有覆盖的**：
  - 便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级。这一版没有改 `installer/` 和 `src/updater`。
  - #564 只在本机用清空待命内存的方法模拟过，没有在报告者那台内存吃紧的电脑上过夜实测。
  - PR #558 的开始菜单修复只在 25H2 上测过。

## 发布

2026-12-04 14:30 发布，**正常推送**。标签 `v0.65.0` 指向 `65e80f2f`（含开关）。发布脚本在上传前确认过：HEAD 仍是这个提交，受跟踪文件没有改动。

核对：
- **GitHub**：8 个附件，GitHub 记的 SHA256 与本地 `SHA256SUMS.txt` 一致。
- **lcstp.com**：两个更新地址（安装版、便携版）都给出 0.65.0，SHA256 一致；带增量包那一行，没有“立即更新”那一行；CNB 排在镜像第一位。
- **Scoop**：`bucket/winshun.json` 更新到 0.65.0（`7774f3a2`），哈希与便携包一致。
- **CNB 镜像**：8 个文件都在，大小一致（`cnb-mirror.ps1 -SkipDownloadCheck`）。
  - `SHA256SUMS.txt` 和三份增量包从 CNB 匿名下载回来，SHA256 一致。
  - 四个大文件（安装版、离线安装版、便携版、OCR 组件）本机经代理下载 CNB 只有约 18 KB/s，而且中途卡住。发布脚本里的回读因此被中止，记了一次失败；之后单独核对了大小。
