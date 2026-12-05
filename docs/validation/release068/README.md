# Win顺 0.68.0 发布验证

正式版在 Windows 11 26200（笔记本，内屏 2560×1600 150 %，外接 3840×2160）上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版包含 0.67.0（`2b4979f5`）之后的提交：
- `b88fa7f8` 没装显卡驱动时提示一次（0.67.0 发布时已推上 main，但不在 `v0.67.0` 标签里）。
- 2026-12-05 一轮：#575 双击 Alt（`262655ef`）、#574 截图连续写字（`599f5eaa`、`24acef69`，截图与录屏 1.1.58）、#572 `Ctrl+Shift+T`（`ed78a0a8`，资源管理器标签页 1.3.0）、#570 贴边滚轮与亮度（`8335a42a`、`13b11559`，鼠标手势 2.4.0）。每一项的实测见 [issues-1205](../issues-1205/README.md)。

## 测试

只跑这次改动涉及的 7 组（`release.ps1 -Tests`）：`tst_core`（`DoubleTapDetector`）、`tst_keylistener`、`tst_annotmodel`、`tst_capture`、`tst_explorertabs`、`tst_gestures`、`tst_textcheck`（编进了 `DisplayDiagnostics.cpp`）。7 组全部通过；`tst_core` 这次 118 秒通过，12-05 那轮记下的偶发失败没有出现。

## 截图

新增海报 `docs/images/gestures-edge-wheel.jpg`（[截图页](../../docs/截图.md)“插件”一组）：鼠标手势 2.4.0 自己的设置窗口用这次构建的 `WinShunGestures.exe --editor --preview` 离屏按 200 % 出图（示例规则，第 3 页“角落和屏幕边”，0 警告），取“贴着屏幕边滚滚轮”一段，按品牌版式合成 1440×1440、质量 96、4:4:4。脚本 `tools/screenshots/release068.py`。贴边时边上亮起的提示条是真窗口，离屏出不了图，没有进海报。

## 官方插件

比对 `v0.67.0..HEAD` 改过的源码文件和每个插件目标在 `build.ninja` 里的真实编译依赖（`ninja -t deps`）：
- 编进了改动文件的只有三个：**截图与录屏 1.1.58**（`src/capture/AnnotationModel.cpp`）、**资源管理器标签页 1.3.0**、**鼠标手势 2.4.0**（各自的源码）。三个都升了版，权限和最低宿主版本不变（0.23.0、0.19.0、0.41.0），重新发布到插件库。
- `DoubleTapDetector.h` 和 `b88fa7f8` 改的 `src/app` 文件不在任何插件里。其余插件打包出的版本号与线上 index 相同，不重新发布。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：**6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序），见 `installer-test.json`。
- **增量包**：从本机留着、SHA256 与 GitHub 记录一致的 0.67.0、0.66.0、0.65.0 便携包各生成一份，分别是 7.2 MB、7.4 MB、7.8 MB，每份都经 `WinShunDelta apply` 还原并与部署目录逐文件比对一致。
- **本机应用内升级实测** `-Mode InApp`：
  - 本机装的 0.67.0 走软件内更新升到 0.68.0，下载的是 `WinShun-0.68.0-x64-delta-from-0.67.0.zip`（7,238,716 字节），用时 112 秒。
  - 升级前后都以普通权限运行；服务在运行，开机任务、设置和历史都保留（历史文件的 SHA256 不变）。
  - 装好的 `WinShun.exe`（`44f0df87…`）与打包目录里的相同。
  - 程序日志有一行 “the plugins were not ready in time, the new version fetches the rest”，与前几版相同：插件更新由新版本接着做。
  - 结果见 `inapp-upgrade.json`。
- **没有覆盖的**：便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级（这一版没有改 `installer/` 和 `src/updater`）；没有在真正没有显卡驱动的电脑上看过“没有装显卡驱动”那条通知；本机有 NVIDIA 驱动，升级后没有出现这条通知。
