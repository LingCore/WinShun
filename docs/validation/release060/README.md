# Win顺 0.60.0 发布验证

候选版与正式版均在 Windows 11 上用 MSVC 2022 和 Qt 6.12.0 构建。工作区与 GitHub 远端（`LingCore/WinShun` 与 `LingCore/WinShun-plugins`）分支均只有 `main`，无残余 worktree 或临时分支。本次主程序发布提交为 `20fd29f9`（标签 `v0.60.0`），发布方案按用户要求采用立即重要更新推送（`-Push Now`）。

## 对应功能的回归

- 发布前涉及的 31 个常规 CTest 套件全部通过（`tst_encoding`、`tst_pluginhotkeys`、`tst_settingsindexservice`、`tst_settingsindexservice_scaled`、`tst_favoriteslocations`、`tst_favoriteappspicker`、`tst_favoriteappspicker_scaled`、`tst_shortcutpanel`、`tst_unindexeddrives`、`tst_taskbarwindow`、`tst_aisettings`、`tst_settings`、`tst_capturesettings`、`tst_capture`、`tst_diagnostics`、`tst_keyrouter`、`tst_securitysetup`、`tst_taskbarroom`、`tst_gestures`、`tst_topmost`、`tst_plugingallerysettings`、`tst_clipboard`、`tst_favorites`、`tst_pluginsdk`、`tst_pysdk`、`tst_updater`、`tst_traybadge`、`tst_scoopinstall`、`tst_clipboarddisplay`、`tst_clipboardkeys`、`tst_pluginui`）。回归期间发现并修复了 `Preview.cpp` 调用 `closeContextMenu` 签名变化导致的 `tst_shortcutpanel` 警告（`76b8198c`，修复后 137/137 通过且 0 警告）。
- 补完非 NTFS（exFAT / FAT32 / ReFS）与遍历模式本机内容索引（`7bab9a6d`），修复 `ChangeWatcher::setTell` 切换过滤掩码时重开监听句柄以及 `ensureWatcher` / `setOptions` 并发竞态；新增并通过 `tst_core` 的 `changeWatcherSetTellSwitchesToWrites`、`contentDisksReflectsWalkedScope`、`walkedVolumeBuildsAndUpdatesContentIndex`（覆盖运行时开关切换、实时原位改写、原子改名保存及离线修改后启动重扫）。同步运行 15 项关联 CTest 套件（含 `tst_encoding`、`tst_break`、`tst_dialogbarsuggestions`、`tst_recentfolders`、`tst_dialognav`、`tst_semantic`、`tst_remotecontent`、`tst_contentdetails`、`tst_localcontentfolders_*`、`tst_settingsindexservice*`、`tst_settings`）15/15 通过；正式候选打包随带 13 项测试 13/13 通过。
- **环境受限未覆盖子项**：自动化回归在隔离会话桌面 `WinSta0\exebox-*` 内执行，该桌面下 `GetForegroundWindow()` 恒为 `0` 且低完整性（IL 4096）`user32.dll` 进程启动返回 `0xC0000142`（基线 `plugin-probe.exe` 同现）。因此以下与隔离桌面直接相关的子用例未能在此环境通过（新增功能用例均通过）：`tst_core`（327/330，受限 3 项：`docExtractorSandbox`、`docExtractorReadsLargeAlone`、`contentIndexerReadsCopiesOnce`）、`tst_plugin`（269/272，受限 3 项：`refusedStartSaysWhy`、`jobLimitsUnelevatedToo`、`uiPluginKeepsInputMethodExtensions`）、`tst_foldermenu`（19/29，受限 10 项前台窗口检测）。

## 截图与官方插件

- 用部署目录的主程序与截图插件，在隔离配置及中性演示路径下以 D3D11 离屏实拍 5 张 1440×1440、质量 96、关闭色度抽样的品牌海报（`favorite-apps-picker.jpg`、`clipboard-panel-keys.jpg`、`plugin-host-ui.jpg`、`index-service-status.jpg`、`ocr-card-pin.jpg`），提交于 `e9a05969` 并逐张目视复核。截图页均按 `width="49%"` 引用固定提交地址。[截图](../../截图.md)
- 按源码改动及 Ninja 实际编译依赖逐一比对所有官方可选插件，确认以下 5 个插件存在实际功能或文案变化并升级发布（其余插件仅涉及版本号或未使用头文件声明，保持原版本）：
  - **截图与录屏 `winshun.capture` 1.1.50**（`1.1.49 → 1.1.50`，`minWinShun: 0.23.0`，11,423,589 字节，权限不变）：OCR 结果卡片支持钉住、拖动、外部点击消失与自动隐藏时长（#531），随包副本与 `.wsplugin` 10 个文件逐字节一致。
  - **窗口置顶 `winshun.topmost` 1.2.1**（`1.2.0 → 1.2.1`，`minWinShun: 0.45.0`，250,715 字节，权限不变）：描边画在窗口边缘外侧、Z 序即时重排、改进隐藏宿主/模态框及 UWP 图标与管理员窗口支持。
  - **鼠标手势 `winshun.gestures` 2.3.5**（`2.3.4 → 2.3.5`，`minWinShun: 0.41.0`，1,535,071 字节，权限不变）：纳入快捷键录入空父对象修复及打开设置前即时应答。
  - **休息提醒 `winshun.break` 1.1.6**（`1.1.5 → 1.1.6`，`minWinShun: 0.17.0`，251,594 字节，权限不变）：多显示器与混用缩放下提示条与休息画面完整留在单屏内（插件库 #63）。
  - **按意思找 `winshun.semantic` 1.3.1**（`1.3.0 → 1.3.1`，`minWinShun: 0.17.0`，331,615 字节，权限不变）：配合 0.60.0 非 NTFS/遍历卷内容索引更新空索引提示文案。
- 插件库原生包单元测试 `test_native.py` 12/12 通过，`check.py --online` 对 5 个条目校验 0 错误。

## 安装与升级

- 隔离安装器测试 `tools/verify-installer.ps1` 在候选构建与正式发布构建中均 **6/6 通过**（`plain-update`、`own-programs-running`、`library-loaded-elsewhere`、`file-read-by-another`、`file-nobody-may-touch`、`delta-setup`）。
- 便携包 `WinShun-0.60.0-x64-portable.zip` 核对仅含发布文件与空 `data/README.txt`（共 246 项）。候选版、本机升级实测与正式发版目录中的 `WinShun.exe` SHA256 均为 `6c67149a50d419174651af239bb0ba9a1c5fc938d8467438766453539289675e`。
- 从 `0.59.0`、`0.58.0`、`0.57.0` 生成的 3 个增量包（分别为 9,797,481、10,235,772、10,448,901 字节）均经 `WinShunDelta apply` 实际还原并逐文件哈希比对一致。
- 经用户同意，在本机运行 `tools/verify-installed-upgrade.ps1 -Mode InApp` 完成从已安装 `0.59.0` 到 `0.60.0` 的真实应用内升级：耗时 48.5 秒，自动下载并应用增量包 `WinShun-0.60.0-x64-delta-from-0.59.0.zip`（9,797,481 字节），Setup 退出码 0；升级后版本为 `0.60.0`、`WinShun.exe` SHA256 与发布包一致、以普通权限（`elevated: [false]`）启动并正常重启、无 `.wsold` 残留、索引服务运行中（`STATE : 4 RUNNING`）、开机自启任务正常、剪贴板历史 SHA256（`f5533d9c5403ae61940f632a954746f0e31cb5c40ed13e13ce8e8cca8e71b1f7`）与设置/索引文件完整保留。
- **未覆盖的安装模式**：本次实测覆盖所有用户安装版的应用内增量升级与隔离安装器 6 项测试；便携版自更新、安装向导、仅当前用户安装模式与 `-Hold` 真实占用升级未单独实测。[0.60.0 发布说明](../../release-notes/v0.60.0.md)

## 发布后核对

- **GitHub Release**：`v0.60.0` 已设为最新正式版（`draft: false`），标签指向 `20fd29f9c067141f096cd9d2b8a792320f40baf7`，说明末尾包含 `<!-- winshun-push now -->` 与 3 个增量包的 `<!-- winshun-delta 1 ... -->` 行；8 个附件大小与 SHA256 全部与正式构建 `SHA256SUMS.txt` 一致。[GitHub Release](https://github.com/LingCore/WinShun/releases/tag/v0.60.0)
- **CNB 国内镜像**：8/8 个附件全部上传完成，并经无令牌回检下载逐一比对 SHA256 一致。[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases/tag/v0.60.0)
- **Scoop 清单**：已更新至 `0.60.0` 并推送（`5384f74e`），下载地址与便携包 SHA256（`0426177e332fcd11e5594233748ff30e15ede4f81718343483ef3f6f40262d75`）与正式发布一致。[Scoop 清单](https://github.com/LingCore/WinShun/blob/main/bucket/winshun.json)
- **官方插件库**：条目提交于 `654d3e7`，签名与发布工作流成功完成；下载线上 `index.json` 与 `index.json.sig` 经 `ws-index-2026a` 公钥验签通过，5 个插件的版本、大小、SHA256、最低宿主版本与权限与构建产物逐一吻合。[插件库发布任务](https://github.com/LingCore/WinShun-plugins/actions/runs/46637430166)
- **截图链接**：`docs/截图.md` 新增的 5 张固定提交原始图片链接在 GitHub 上均返回 HTTP 200。[截图页](https://github.com/LingCore/WinShun/blob/main/docs/%E6%88%AA%E5%9B%BE.md)
- **官网更新源**：发布后立即查 `lcstp.com` 安装版与便携版更新源均仍返回 `v0.59.0`（官网最长约 10 分钟从 GitHub 同步，待同步窗口完成后生效）。[安装版更新源](https://lcstp.com/updates/winshun/stable.json?platform=windows&arch=x64&osVersion=10.0.22631) · [便携版更新源](https://lcstp.com/updates/winshun/stable.json?platform=windows&arch=x64&osVersion=10.0.22631&package=portable)
- **Issue 处理**：已回复并关闭 [#530](https://github.com/LingCore/WinShun/issues/530)、[#531](https://github.com/LingCore/WinShun/issues/531)、[#532](https://github.com/LingCore/WinShun/issues/532)、[#533](https://github.com/LingCore/WinShun/issues/533) 及插件库 [#63](https://github.com/LingCore/WinShun-plugins/issues/63)；#534、#535 保持开放。WinGet `0.60.0` 清单待上游自动同步审核。
