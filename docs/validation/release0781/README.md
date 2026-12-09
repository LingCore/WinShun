# Win顺 0.78.1 发布验证

正式版在 Windows 11 26200 上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为**立即推送**（`-Push Now`）：0.78.0 当天已立即推送给全部用户，这一版修的是它引入的、打开过设置窗口就会出现的界面问题。

这一版只有一处修复（`d77b2b1c`，#630）：打开过设置窗口后，搜索结果行右侧的按钮全部叠在同一个位置。

## 原因与修复

0.78.0 把设置窗口放进独立的 QML 引擎。第二个引擎加载过 `RowAction` 之后，搜索框引擎里签名写着 `button: RowAction` 的函数收到的实参是 `null`（Qt 6.12，没有警告），`ResultActions.leftOf` 于是把每个按钮都算到 `x = 0`。函数签名改标 `Item`；同类写法（`letterOf`、`PageSlot.load`、`SettingsWindow.pageItem` / `loadPage`）一并改掉。详见 [踩坑记录](../../pitfalls/ui-qml-and-windows.md)。

## 测试

- **实机复现与修复**：`--probe-runtime <目录> --live`（临时配置的整套 `App`，与运行中的 Win顺 并存），带最近打开记录。修复前：打开设置后重新借出的那组按钮位置为 `0 0 0 0`，在函数里记日志看到 `button` 为 `null`。修复后：打开设置、改按钮顺序、切换到英文，位置均为 `0 34 68 102 136 170`。
- **`tst_qmlsignatures`（新增）**：扫描全部 QML 的函数、箭头函数和信号签名，不许出现 `.qml` 文件定义的类型。对修复前的代码失败并点名 5 处，对修复后的代码通过。
- **设置窗口相关**：`tst_settingsreopen`、`tst_settingsopenlink`、`tst_settingslazy`、`tst_settingssearch`、`tst_settingsnav` 通过；打包时再跑 `tst_qmlsignatures`、`tst_settingsreopen`、`tst_settingsopenlink`、`tst_scoopinstall`，4 项通过。

**没有覆盖的**：

- `tst_shortcutpanel` 在开发机上以 6 条警告失败（Windows 给不出临时文件图标的 `Icons:` 警告，退出码按警告数算）；没有在修复前的代码上跑对照。
- 离屏的单引擎预览（`--preview-results`）复现不了这个问题，所以没有自动化的行为测试，只有上面的实机复现和签名守卫。
- 本机应用内升级 `verify-installed-upgrade.ps1 -Mode InApp`、便携版自更新、安装向导与仅当前用户安装本次未执行（本版未改动 `installer/` 与 `src/updater`）。
- 只生成了从 0.78.0、0.77.0 升级的增量包（`-DeltaCount 2`）：开发机 F 盘只剩约 1 GB，生成第三个（0.76.0）时磁盘空间不足。0.76.0 及更早的版本下载完整包。

## 截图

没有界面变化，未重拍或新增海报。

## 官方插件

没有变化：改动的 3 个 QML 文件只编进主程序，插件库未发布新版本。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：6 项全过（`plain-update`、`own-programs-running`、`library-loaded-elsewhere`、`file-read-by-another`、`file-nobody-may-touch`、`delta-setup`，由 `release.ps1` 自动运行）。
- **增量包**：基于本机留存且 SHA256 与 GitHub 一致的 0.78.0、0.77.0 便携包各生成一份，均还原并与部署目录逐文件比对一致。

## 发布后核对

- GitHub Release `v0.78.1` 指向 `d8f81d96`，7 个附件的 SHA256 与本地 `SHA256SUMS.txt` 一致，已公开为 Latest，带立即推送标记（`<!-- winshun-push now -->`）和增量包标记。
- CNB 镜像 `v0.78.1` 7 个文件由 `cnb-mirror.ps1` 上传并下载回验 SHA256 全部通过。
- Scoop 清单更新提交 `7d20ecc1` 已推送至 `main`。
- 仓库分支核对：本地与远端均仅存在 `main`。
- 已回复并关闭 #630。
