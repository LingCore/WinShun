# Win顺 0.64.0 发布验证

正式版在 Windows 11 26200（2560×1600，150 %）上用 MSVC 2022 和 Qt 6.12.0 构建。本地只有 `main`，没有工作树和未合并的分支；推送方式为默认的**正常推送（分批）**。这一版包含 0.63.0 之后的改动：#547–#552 一轮（见 [issues-1203](../issues-1203/README.md)）、退出卡住的修复（见 [exit-hang-icons](../exit-hang-icons/)）、截图插件首次快捷键与显存（1.1.53，见 [capture-first-hotkey](../capture-first-hotkey/)）、拾穗计划里作者的座右铭。

## 测试

- 打包时跑的、本次改动涉及的 8 组全部通过：`tst_clipboardpinnedesc`（#550）、`tst_opusfocus`、`tst_explorerview`、`tst_foldermenu`、`tst_exitwatch`（退出卡住）、`tst_commandicons`（#551、图标线程）、`tst_core`（#549 解析）、`tst_dialogbarsuggestions`（#552）。
- `tst_shelllaunch rustyfilesStatePipe`（#549，假窗口 + 假管道）单独运行通过。
- #548 的选中框在一轮里已用真实资源管理器跑过 `--probe-runtime --folder-typing`（71 项全过）；这次又用正式构建在真实桌面上拍了海报，框画在资源管理器同步选中的文件上，启动器里对应的结果同时选中。

## 截图

- 新增海报 `docs/images/typing-frame.jpg`（“选中的文件，一眼就看到”），加进 [截图.md](../../截图.md) 的“对话框和资源管理器”一组。用 `dist\release064` 的程序、演示文件夹 `F:\Win顺演示` 和演示配置在真实桌面上实拍（`tools/screenshots/run.ps1 -Scene scenes\release064.txt`）：打 2026、按下键，从三张里留下结果是这个文件夹直接子项、框可见的那张。拍完主题和壁纸恢复原样，本机装的 Win顺 重新启动。
- #552（对话框搜索框的关键词）和 #547（Logo 开关）界面布局没变，沿用原有海报；#549 是和别的软件对接，没有新界面。

## 官方插件

逐个比对了 19 个官方插件编进去的源文件（`ninja -t inputs` 加各目标的头文件依赖）与它们已发布版本的源码提交：

- 截图与录屏、开发工具、图片文字搜索、鼠标手势编进去的共用文件只变了 `FileManagers.h`（枚举末尾加 Rustyfiles、多一个声明）和 `PathText.*`（加 Rustyfiles 的解析函数，Pulse 用的辅助函数改名），这几个插件都不调用，行为没有变化；`src/extract/CMakeLists.txt` 只改了 `WinShunExtract.exe`，插件链接的 `wsextract` 库没变。
- 本地模型、标签页、翻译等九个插件对比的是更早的源码提交，差别只有 `src/plugins-sdk/winshun.h` 在 0.63.0 之前新增的接口，0.63.0 之后没有变化，它们也不用这些接口。
- 所以这一版不重新发布插件。截图与录屏 1.1.53 已在 12 月 3 日先行发布到插件库（源码 `d615837b`），安装包里带的也是 1.1.53。

## 安装与升级

- 隔离安装器测试 `tools/verify-installer.ps1` **6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序），见 `installer-test.json`。
- 3 份增量包（自 0.63.0、0.62.0、0.61.0）均经 `WinShunDelta apply` 还原并与部署目录逐文件比对一致。
- 本机应用内升级实测 `-Mode InApp`：本机装的 0.63.0 走软件内更新到 0.64.0，下载的是 `WinShun-0.64.0-x64-delta-from-0.63.0.zip`（8 400 378 字节），用时 48.6 秒。更新后服务在运行，新版本以普通权限启动，开机任务、设置和历史保留（历史 SHA256 不变），装好的 `WinShun.exe`（`385e2de0…`）和打包目录里的相同。结果见 `inapp-upgrade.json`。
- **没有覆盖的**：便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级（这一版没有改 `installer/` 和 `src/updater`）；#549 没有接真实的 Rustyfiles 实测（用假管道按它公开的格式测）；#551 用测试里故意崩溃的缩略图程序验证，没有在报告者装的那款软件上实测；退出卡住的修复在本机缩略图缓存卡住时验证过，没有在别的电脑上复现。

## 发布后核对

- **GitHub Release**：`v0.64.0` 已公开并为最新正式版，标签指向 `ef8cb7f3f1f378002bfe55908fe98688490ad18f`；7 个文件的 SHA256 与本地 `SHA256SUMS.txt` 一致。发布时重新打包的 `WinShun.exe` 与实测升级装上的完全相同（`385e2de0…`）。[GitHub Release](https://github.com/LingCore/WinShun/releases/tag/v0.64.0)
- **lcstp.com**：发布约 9 分钟后，安装版与便携版两条接口都已是 `v0.64.0`，大小和 SHA256 一致，正文带增量行、无立即推送行；第一个镜像已是 cnb.cool。
- **CNB 国内镜像**：发布脚本这一步照旧因推送时替换了 git 凭据助手而读不到令牌，单独重跑 `scripts/cnb-mirror.ps1` 后 8 个文件已上传并回检。[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases/tag/v0.64.0)
- **Scoop 清单**：`c4d4c793` 更新到 0.64.0。
- **插件库**：线上 index 里截图与录屏是 1.1.53，与安装包里带的一致；这一版没有发布别的插件。
- **Issue 处理**：已回复并关闭 #547–#552。
