# Win顺 0.71.0 发布验证

正式版在 Windows 11 26200 上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版包含 0.70.1（`e2cc7d0f`）之后的提交：
- `578b42e9` 关了 UAC 或用内置 Administrator 账户时，插件和 Win顺 一样以管理员身份运行（#584：鼠标手势画线、选中文字手势不触发）；鼠标手势放过高权限窗口的按键时记一行日志。
- `f51aba6a` 搜索框里 `>` 加命令回车运行，只打 `>` 列出运行过的命令（#582）。
- `53ea645a` 打着要运行的命令时收起类型筛选条；搜索检查多拍一张海报用的图。

## 测试

各项在各自的提交里已经测过，这次按用户要求不再重跑（`release.ps1` 没有传 `-Tests`）：
- #584：`tst_plugin` 的 `onlyTokenIsAdministrators`、`protocolQuery`、`jobsAndPermissions` 在普通和管理员两种权限下通过。真正关了 UAC 的电脑上**没有实跑**，管理员身份那条分支只由令牌判断的测试覆盖。
- #582：`tst_core` 的 `runLines`（识别规则、哪些直接打开哪些进命令提示符）通过；`tst_shelllaunch` 的 `runLineReachesThePromptWhole` 把一整行带引号、空格路径和重定向的命令交给真实的命令提示符，结果文件内容一致。
- 打包出的 `WinShun.exe` 跑 `--preview-results --search-experience`（离屏，200 %）：运行命令的各项检查和筛选条收起的两项都通过；退出码 3 是探针自带的假程序、假文档取不到图标的 3 条警告，与这一版无关。
- 没有用真实键盘在正在运行的 Win顺 上试打 `>`。

## 截图

- 新增海报 `docs/images/run-line.jpg`（[截图页](../../截图.md)“应用、系统设置和开关”一组）：打包出的 `WinShun.exe` 用 `--preview-results --search-experience` 离屏按 200 % 出图，列出的是检查自己写进隔离配置的几条“运行过的命令”，没有真的运行。脚本 `tools/screenshots/release071.py`，原图放在 `F:\Win顺演示\release071-shots`，画面里没有本机的文件。
- 按品牌版式合成 1440×1440、质量 96、4:4:4。

## 官方插件

比对 `5d25614f`（上次插件发布的源码）到这一版改过的源码，以及各插件编进去的共享文件：
- **鼠标手势 2.4.3**：自己的源码改了（`src/gestures-plugin/Engine.*`，放过高权限窗口时的日志），升版，权限和最低宿主版本（0.41.0）不变。#584 的修复本身在宿主的 `src/plugin/Runner.cpp`，不需要新插件。
- 其余改动（`src/app` 的启动器、`src/core/RunLine.*`、`src/plugin/Runner.*`、`runner/Sandbox.*`）没有编进任何官方插件；打包导出的其余 16 个插件版本号都与线上 index 相同，不重新发布。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：**6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序），见 `installer-test.json`。
- **增量包**：从本机留着、SHA256 与 GitHub 记录一致的 0.70.1、0.70.0、0.69.0 便携包各生成一份（7.5 MB、7.8 MB、9.1 MB），每份都还原并与部署目录逐文件比对一致。
- **没有覆盖的**：本机应用内升级实测（`verify-installed-upgrade.ps1 -Mode InApp`）这次按用户要求没有做；便携版自更新、安装向导、仅当前用户安装也没有做（这一版没有改 `installer/` 和 `src/updater`）。
