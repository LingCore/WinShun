# Win顺 0.70.1 发布验证

正式版在 Windows 11 26200 上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版只包含 0.70.0（`5d25614f`）之后的一项修复：
- `e0d55458` 结果行缺图标（启动后第一批图标同时向 Windows 要时拿到空图或通用图标）、图标晚到时的占位图标、图标问题写进日志。根因与验证见 [icon-missing](../icon-missing/README.md)。

## 测试

`release.ps1 -Tests 'tst_commandicons|tst_pooledimageresponse'`：2 组全部通过。修复本身的对照（改动前 10 次失败 8 次，改动后连跑 90 次全过）和占位图标 100%/150%/200% 的离屏出图在修复提交时做过。

## 截图

没有新增或变动的常规界面（占位图标只在图标取不到时出现），海报不变。

## 官方插件

改动的文件（`FileIconProvider.cpp`、`Preview.cpp`、`IconStandIn.qml`、`ResultRow.qml`、`PanelRow.qml`）只编进主程序，没有编进任何官方插件；插件都不升版、不重新发布。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：**6/6 通过**，见 `installer-test.json`。
- **增量包**：从本机留着、SHA256 与 GitHub 记录一致的 0.70.0、0.69.0、0.68.0 便携包各生成一份（7.1 MB、8.9 MB、9.2 MB），每份都还原并与部署目录逐文件比对一致。
- **没有覆盖的**：本机应用内升级实测（`verify-installed-upgrade.ps1 -Mode InApp`）这次按用户要求没有做；便携版自更新、安装向导、仅当前用户安装也没有做（这一版没有改 `installer/` 和 `src/updater`）。没有在 Windows 10 上复现“空图”本身。

## 发布后核对

- GitHub Release `v0.70.1` 指向 `e2cc7d0f`（远端标签同样），是最新版本；8 个附件的大小和 SHA256 与发布目录一致（脚本在公开前逐个核对）。发布时重新出了包，以公开的 `SHA256SUMS.txt` 为准。
- CNB 镜像：8 个文件齐全，逐个下载回来核对了 SHA256。
- Scoop：`bucket/winshun.json` 已改成 0.70.1（`d5db0ae1`）；脚本自己的推送因没有凭据失败，之后用 gh 的凭据手工推送。
- lcstp.com：安装版和便携版两个接口都已是 0.70.1，文件名、大小、SHA256 与 `SHA256SUMS.txt` 一致；第一个镜像是 cnb.cool；说明末尾有增量行，没有立即推送行。
- 插件库没有变化，未动。这次修复来自用户直接发来的诊断包，没有对应的 issue。
