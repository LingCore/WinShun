# 0.82.0 发布验证记录（2026-12-10）

## 本版内容

- 空格预览（#637）、序号直接拖出箭头（#639）：分支 `space-preview` 合并进 main（`9ccf483e`）。
- 多台电脑同步、从 CopyQ 导入（`5688d15e`、`2fec8941`）。
- 修复：在设置里点更新后剪贴板呼不出来（`3721be95`，0.78.0 起就有）；Chrome 里双击 Alt 开错位置（`ff72b0c8`）。

## 打包

`scripts/release.ps1 -OutputDir dist\release082`，源码提交 `ff1af3f9`。

- 合并后全量构建（3379 步）通过。相关测试 29 项全部通过：`tst_encoding`、`tst_qmlsignatures`、`tst_spacepreview`、`tst_previewplacement`、`tst_previewinteractions`（含缩放版）、`tst_annotate`、`tst_annotmodel`、`tst_editor`、`tst_capture`、`tst_capturesettings`、`tst_settings`、`tst_aisettings`、`tst_settingssearch`（含英文版）、`tst_settingslazy`、`tst_settingsguide`、`tst_shortcutpanel`、`tst_settingssync`、`tst_cloudbackup`、`tst_backup`、`tst_backupservice`、`tst_favorites`、`tst_plugin`、`tst_clipimport`、`tst_clipboard`、`tst_clipbackup`、`tst_cliplifecycle`、`tst_keylistener`。
- 安装器实测（`verify-installer.ps1`，自动）7 项全部通过。
- 增量包：对 0.81.0、0.80.0、0.79.0，各约 10 MB。

## 应用内升级实测

`tools/verify-installed-upgrade.ps1 -Mode InApp`：装着的 0.81.0 用增量包 `delta-from-0.81.0` 自己升到 0.82.0，用时 53 秒，新版本以普通权限启动，索引服务运行，剪贴板历史和开机启动项不变。

## 实机验证

合并后的程序另开一个完整实例（`--probe-runtime --live`，临时配置），在真实资源管理器窗口里用模拟的键盘输入逐项操作：

| 项 | 结果 |
|---|---|
| 选中文件按空格 | 预览出现（首次约 13 ms），键盘仍在资源管理器 |
| 方向键、换选中的文件、选中文件夹 | 预览跟着换 |
| 再按空格、Esc、按住空格再松开 | 关闭 |
| 重命名时打空格、Ctrl+空格 | 照常，不出预览 |
| 提示条的“关掉空格预览”，再在设置里打开 | 关掉后空格归资源管理器；打开后又能预览 |
| 切到别的窗口 | 预览关闭 |
| 桌面上选中文件按空格、Esc | 预览出现、关闭 |
| 多台电脑同步（`--settings-sync-check`） | 另一台电脑的设置 15 秒内应用 |

剪贴板的两个修复、CopyQ 导入由做这两项时实测过：先开设置再呼剪贴板正常；Chrome、Word 里双击 Alt 开在输入光标旁；CopyQ 用官方 7.1.0、17.0.0 免安装版导入过。

## 插件

比对每个官方插件实际编进去的文件和它上次发布的源码：截图与录屏（#639）升到 1.1.72，云备份（同步）升到 1.3.0，两个发布到插件库。开发工具、鼠标手势、图片文字搜索只是链接了改过的静态库和一处写法调整的 `Theme.qml`，没用到改动的代码；翻译只改了说明文字；都不重新发布。

## 发布

- 正常推送。标签 `v0.82.0` = `cdd836bd`；GitHub 8 个附件的 SHA256 与本地 `SHA256SUMS.txt` 一致；CNB 镜像 8 个文件下载回来核对过；Scoop `47a23d96`。
- 插件库：截图与录屏 1.1.72、云备份 1.3.0，源码 `ff1af3f9`；线上列表的版本和 SHA256 与本地包一致，签名通过（`ws-index-2026a`）；CNB 上的插件副本已同步。
- 更新服务器 lcstp.com：安装版和便携版都给出 0.82.0，大小和 SHA256 一致，带增量更新、不带“立即推送”标记。发布后半小时内首个镜像还是 gh-proxy（上一版稍后自己换成 cnb.cool）。
- 发布后把本机换装成公开的安装包（`verify-installed-upgrade.ps1 -Mode Setup`），程序哈希与发布包一致。
- #637 #639 回复并关闭。

## 没有覆盖的

- 多台电脑同步：没对真实 GitHub / 坚果云跑过（只有本地假服务器），没在两台实体电脑上试过。
- CopyQ 导入：安装版 CopyQ 的数据位置按它的源码写的，没装来试。
- 空格预览：视频、文档预览开着时按 Delete / F2 只有单元测试；开着 QuickLook、Seer 时让给它们没有装来实测。
- 序号拖箭头靠自动测试，没在真实截图里拖过。
- 双击 Alt：Edge 没单独实测，Firefox 没处理。
- Windows 10 和更早版本没有实测。
