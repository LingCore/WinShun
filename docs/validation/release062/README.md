# Win顺 0.62.0 发布验证

正式版在 Windows 11 上用 MSVC 2022 和 Qt 6.12.0 构建。本地与远端分支均只有 `main`；发布提交为 `dd2f1e7c`（标签 `v0.62.0`），推送方式为默认的**正常推送（分批）**。用户要求这一版少做测试，所以只跑了改动涉及的几组。

## 对应功能的回归

- 改动涉及的测试通过：`tst_capture`、`tst_numberhints`、`tst_favorites`、`tst_filedialog`、`tst_appearance`、`tst_dialognav`；发布前还单独跑过 `tst_core`、`tst_aisettings`、`tst_letterjumpopen`、`tst_letterjumpopen_settings`。
- `tst_shelllaunch` 直接运行两次均为 33 项通过、0 失败、9 项跳过（含 Arke 接口测试 `arkeInterface`）；放进发布脚本的 ctest 里偶发失败一次，没有查明是哪一条（此前同样现象见过一次，是 `startsOurOwnProgramSetToRunAsAdministrator` 的子进程退出码），最终发布那次没有带这组测试。
- Arke（#542）：用 Arke 0.11.0 便携版实测通过（`tst_shelllaunch arkeLive`：读当前文件夹、在当前栏跳转、新标签打开、列出标签、选中文件、关闭后重新启动并选中）。
- 截图尺寸标签（#540）：`--preview-capture-tools <目录> --size-label` 在真实截图界面里核对 6 种选区，全部通过。

## 截图与官方插件

- 新增海报 `docs/images/favorite-groups.jpg`（收藏分组，`tools/screenshots/release062.py`，用 0.62.0 部署版的 `--preview-results --favorite-groups` 出图），已加进 [截图.md](../../截图.md)。任务栏搜索框的应用行、Arke 没有新海报。
- 有改动的官方插件两个，均已发布到 `LingCore/WinShun-plugins`（提交 `885edd8`，工作流 46850861742），线上 `index.json` 已核对，权限不变：
  - **截图与录屏 `winshun.capture` 1.1.51**（11,433,351 字节，SHA256 `6aa2d39a466c154a3ba3b11771de022b37722373b58d14fa4c298b00bdf4d093`）。
  - **鼠标手势 `winshun.gestures` 2.3.6**（1,535,687 字节）。
- 两个包从 `59ffa838` 构建；之后进主程序的 `94046168` 只改主程序用的 `FileManagers.cpp`，不涉及插件源码。
- 图片文字搜索、开发者工具同样编进了主题文件（深色下文字颜色的修正），这次没有单独升版。

## 安装与升级

- 隔离安装器测试 `tools/verify-installer.ps1` **6/6 通过**（最终发布那次构建）。
- 本机应用内升级实测 `-Mode InApp`：`0.61.0 → 0.62.0`，走增量包 `…-delta-from-0.61.0.zip`，50.6 秒，新版本以普通权限启动，索引服务、自启任务、设置和历史保留。这次实测用的是 `94046168` 之前的那次打包；发布后用 `-Mode Setup` 装上正式发布的安装包（10.4 秒），已装程序 `WinShun.exe` 的 SHA256 `6c81800e410011cca4213033481fbeecbf9c047bf22afd724167aadeec1d28a7` 与发布目录一致。
- 3 份增量包（自 0.61.0、0.60.0、0.59.0）均经 `WinShunDelta apply` 还原并逐文件比对一致；便携包只含发布文件与 `data/README.txt`。
- **没有覆盖的**：便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级；PR #541 的输入法修复没有用搜狗等真实输入法实测（测试里模拟输入法接走的按键）；`94046168`（读资源管理器文件夹限时 500 毫秒）没有再进 Windows 10 虚拟机；对话框跳转的修复是按用户诊断记录做的，原现象未能重现。

## 发布后核对

- **GitHub Release**：`v0.62.0` 已公开并为最新正式版，标签指向 `dd2f1e7c3bdd35cef022fd5fec7bd5d8fe297745`；8 个附件的 SHA256 与本地 `SHA256SUMS.txt` 一致。[GitHub Release](https://github.com/LingCore/WinShun/releases/tag/v0.62.0)
- **CNB 国内镜像**：8 个附件已上传并回检。[CNB 镜像](https://cnb.cool/lcstp/WinShun/-/releases/tag/v0.62.0)
- **Scoop 清单**：`6846d528` 更新到 0.62.0。
- **Issue 处理**：已回复并关闭 #540、#542，关闭 PR #541（以另一种实现合入，提交里署名）。
