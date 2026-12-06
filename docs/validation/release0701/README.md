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
