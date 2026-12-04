# Win顺 0.66.0 发布验证

正式版在 Windows 11 26200（2560×1600，150 %）上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版包含 0.65.0 之后的改动，即 #565–#569 一轮和 #539、#552 的后续，各项的实测见 [issues-1204b](../issues-1204b/README.md)：
- #569 选程序的窗口里按应用名找
- #567、#565 资源管理器标签页 1.2.0
- #539 按住剪贴板快捷键再按数字
- #568 管理员身份下打开所在位置
- #552 卡住的图标查找不再挡着别的
- #566 只加了日志

这些提交在 0.65.0 发布时已经随 Scoop 那次推送上了 GitHub `main`，但不在 0.65.0 的包里（标签 `v0.65.0` 指向 `65e80f2f`）。

## 测试

只跑这次改动涉及的 6 组（`release.ps1 -Tests`）：`tst_shelllaunch`、`tst_explorertabs`、`tst_core`、`tst_keyrouter`、`tst_commandicons`、`tst_dialogbarsuggestions`。

- 第一次打包时 `tst_core` 失败，单独运行可以复现，失败项是 `hotkeyStepsOwnWindow`。原因是 #539 那一轮只跑了 `hotkeySteps`，同组这一项还按旧行为预期：数字键设成 `Alt` 时，按住 `Ctrl` 按 4 算“别的键”。按 #539 的新行为改了预期，并补了 `Alt+4`、`Ctrl+Alt+4` 两种情况（`038aec30`）。
- 第二次打包时 6 组全部通过。
- 0.65.0 记录里那次“未查明原因”的 `tst_core` 失败是否也是这一项，没有核实。

## 截图

新增海报 `docs/images/dialog-programs.jpg`（#569），放在 [截图](../../docs/截图.md) 的“对话框和资源管理器”组，地址固定到图片提交 `8c0a0c63`。

拍法：
- 用 `dist\release066` 的程序和演示配置，在真实桌面上实拍（`tools/screenshots/run.ps1 -Scene scenes\release066.txt`）。
- 对话框是一个真实的“打开”窗口，文件类型为 `程序 (*.exe;*.pif;*.com;*.bat;*.cmd)`，和“打开方式 › 在电脑上选择应用”同一类，停在演示文件夹。
- 在搜索栏打 `微信`：第一行是 `C:\Program Files\Tencent\Weixin\Weixin.exe`，行尾标着“微信”；后两行是微信输入法和企业微信。

拍摄脚本改动：
- 新加 `programdialog`：以普通权限启动这个对话框。
- 新加 `clickbar`：按位置点进对话框旁的搜索栏。

前三次没拍成，各留下一个测试对话框进程，都当场结束了：
- 由系统外壳启动的 `powershell.exe` 会开在 Windows Terminal 里，它的窗口占着前台。改成 `conhost --headless` 启动。
- 新窗口拿不到前台；点标题栏又会落到别的窗口上。改成按住 Alt 时把对话框调到前台。

抠出的图在搜索栏右边带进了 Win顺 另一个小窗口的一角，合成前把那块设成透明。海报 1440×1440，质量 96，不做色度抽样（4:4:4）。拍完主题和壁纸都已恢复，本机装的 Win顺 已重新启动。

资源管理器标签页的新行为是插件结果里的几行文字和一个设置开关，没有补海报。

## 官方插件

比对方法和 0.65.0 相同：对每个由本仓库构建的官方插件，用 `ninja -t inputs` 加各目标的头文件依赖找出编进去的源文件，再看它们在 `v0.65.0..HEAD` 之间是否改过。

结果：
- **资源管理器标签页 `winshun.explorer-tabs` 1.2.0**：插件自己的源码有变化，升版后发布到插件库。构建时最低版本写成 Win顺 0.66.0，权限不变（`ui`、`elevated`）。
- **截图插件、开发工具、鼠标手势、图片文字搜索**：编进去的文件里只有 `src/app/platform/Shell.h` 和 `KeyRouter.h` 改过。
  - `Shell.h` 只多了一个它们不调用的函数声明。
  - 截图插件只用 `KeyRouter.h` 里的常量 `kOwnInput`，这次加的是 #539 的成员和参数。
  - 所以都不重新发布。
- 其余插件编进去的文件都没改。

安装包里带的 `library-plugins\winshun.capture` 仍是 1.1.56，源码与插件库里的 1.1.56 相同，只差上面这个头文件。但这次是重新编译的：`WinShunCapture.exe` 有 8 个字节不同，`WinShunCaptureApp.dll` 有约 1.7 KB 不同，大小相同，与插件库里的包不是逐字节相同。0.64.0 也是这样处理的。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：**6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序），见 `installer-test.json`。
- **增量包**：从本机留着、SHA256 与 GitHub 记录一致的 0.65.0、0.64.0、0.63.0 便携包各生成一份，分别是 6.9 MB、9.0 MB、9.3 MB。每份都经 `WinShunDelta apply` 还原，并与部署目录逐文件比对一致。
- **便携包**：`data` 里只有说明文件。
- **本机应用内升级实测** `-Mode InApp`：
  - 本机装的 0.65.0 走软件内更新升到 0.66.0，下载的是 `WinShun-0.66.0-x64-delta-from-0.65.0.zip`（6,942,402 字节），用时 113 秒。
  - 升级后服务在运行，新版本以普通权限启动，开机任务、设置和历史都保留（历史文件的 SHA256 不变）。
  - 装好的 `WinShun.exe`（`0d6bb79c…`）与打包目录里的相同。
  - 程序日志有一行 “the plugins were not ready in time, the new version fetches the rest”：插件更新没赶在重启前完成，由新版本接着做。
  - 结果见 `inapp-upgrade.json`。
- **没有覆盖的**：
  - 便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级。这一版没有改 `installer/` 和 `src/updater`。
  - #569 没有在 Windows 自己的“打开方式”窗口里点过，用的是同类型的“打开”窗口。
  - #568 的“打开文件夹”一项没有带接管的 Arke 可测。

## 发布后核对

- GitHub Release `v0.66.0` 指向 `54c354f2`，8 个附件（三个安装/便携包、OCR 组件、三个增量包、`SHA256SUMS.txt`）的大小和 SHA256 都与本地一致。正式包里的 `WinShun.exe` 与上面实测过、本机已装的那份相同（`0d6bb79c…`），增量包与实测时逐字节相同。
- 插件库：`winshun.explorer-tabs` 1.2.0 已发布，线上 index 里的版本、SHA256（`00c9c0d6…`）、最低版本 0.66.0 和权限都对，签名校验通过。
- Scoop：`bucket/winshun.json` 已改成 0.66.0（`5f3de9a6`），hash 与公开的便携包一致。
- CNB：`release.ps1` 那一步因为推送用的 GitHub 凭据环境变量拿不到 CNB 令牌而跳过，之后单独运行 `scripts/cnb-mirror.ps1 -Tag v0.66.0 -SkipDownloadCheck` 补齐 8 个文件（只核对了大小，这台电脑回读大文件会卡住），下载地址可用。
- lcstp.com：安装版和便携版两个接口都已是 0.66.0，文件名、大小、SHA256 与 `SHA256SUMS.txt` 一致，说明末尾有增量行、没有立即推送行。它同步时 CNB 还没传完，所以这次镜像列表里暂时没有 cnb.cool（只有 gh-proxy、ghfast）；软件内更新照样能从这两个镜像和 GitHub 下载。
- Issue：#565、#568、#569 已回复并关闭，#539、#552 已告知；#566 等报告者在 0.66.0 上导出的诊断日志（预览的是 WPS 的 Excel）；#567 报告者另报的问题（标签页里开着“此电脑”时按 `Win+E`，窗口卡死）这一版没有修，issue 保持打开。
