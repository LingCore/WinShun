# 0.83.0 发布验证记录（2026-12-11）

## 本版内容

- 修复：“复制为表格”粘进 WPS 时多出一行剪贴板说明（`11d55c7c`）。
- 预览只显示文字时写明原因，下载的文件可解除锁定，超时两次才放弃预览程序（`5288e629`）。
- 修复：剪贴板“贴到屏幕”和截图插件设同一个裸键被标红、不让设（`e730ae94`）。
- 修复：磁盘忙时界面卡住几十秒；后台重扫少开线程（分支 `fix/stall-and-lan`，`4644782a`）。
- 局域网传输：找不到设备时提示本机 IP，搜索过程写日志（`96e7891c`）。没有查出那位用户找不到手机的原因。

## 打包

`scripts/release.ps1`，源码提交 `8bbc6d60`。

打包期间另有两个会话在同一个工作区里改代码，第一次打出的包可能混进了没做完的改动，整个删掉，在 `git clone` 出的干净副本里从头构建重新打包。下面的结果都是干净包的。

- 合并后全量构建通过。相关测试 37 项全部通过：`tst_encoding`、`tst_mojibake`、`tst_qmlsignatures`、`tst_previewinteractions`（含缩放版）、`tst_previewplacement`、`tst_spacepreview`、`tst_contentpane`、`tst_clipboardkeys`、`tst_shortcutpanel`、`tst_settings`、`tst_settingsclipboardscreenshots`、`tst_settingsguide`、`tst_settingslazy`、`tst_settingssearch`（含英文版）、`tst_settingsmemory`、`tst_ocr`、`tst_clipimport`、`tst_diagnostics`、`tst_uistall`、`tst_idletrim`、`tst_pluginconfirm`、`tst_pluginhomepage`、`tst_pluginkeywords`、`tst_pluginsliders`、`tst_pluginfavoritereopen`、`tst_pluginreviewsettings`、`tst_plugingallerysettings`、`tst_pluginupdates`、`tst_plugin`、`tst_pluginreadme`、`tst_pluginui`、`tst_localsend`、`tst_capture`、`tst_capturesettings`、`tst_core`。
  - `tst_settingslazy`、`tst_pluginreviewsettings` 起初没过，是测试自己的毛病（`d2d2a06a`）：前者卡着时间，后者拿着已销毁的控件指针（用 0.82.0 跑同样会崩）。
- 安装器实测（`verify-installer.ps1`，自动）7 项全部通过。
- 增量包：对 0.82.0、0.81.0、0.80.0，8–10 MB。

## 应用内升级实测

`tools/verify-installed-upgrade.ps1 -Mode InApp`：装着的 0.82.0 用增量包 `delta-from-0.82.0` 自己升到 0.83.0，用时 51 秒，新版本以普通权限启动，索引服务运行，设置、剪贴板历史和开机启动项不变。

## 实机验证

| 项 | 结果 |
|---|---|
| 表格粘进 WPS 2021（精简版） | 用 0.82.0 的剪贴板格式复现出第一行的 `Version:1.0 StartHTML:…`；新格式只有表格，`007` 保留前导零 |
| 同样两种格式粘进 Excel 16 | 都正常 |
| 空格预览窗口里的 Word、Excel（本机有 Office） | 按原样显示 |
| 带下载标记的 docx | 显示文字和原因；点“解除锁定”后按原样显示，标记已去掉 |
| 带下载标记且只读的 xlsx | 点“解除锁定”后写明没能解除 |
| 没有预览程序的 `.wps` 文件 | 显示文字和原因 |
| 截图插件快捷键含 F3、Ctrl+Alt+P 时设剪贴板“贴到屏幕” | F3 能设、不标红；Ctrl+Alt+P 照旧提示冲突 |

## 插件

比对每个官方插件实际编进去的文件和它上次发布的源码（`ff1af3f9`）：截图与录屏升到 1.1.73，局域网传输升到 1.0.11，权限都没变。剪贴板同步只是链接了 `Network.cpp` 里新增、它不调用的函数；开发工具、鼠标手势、图片文字搜索链接了改过的静态库，但从不启用诊断日志；都不重新发布。

## 没有覆盖的

- 剪贴板里按 F3 的行为是看代码和设置页确认的，没有实际按键测。
- 解除锁定、重试没有在“打开 / 另存为”旁的搜索栏和剪贴板侧边预览里单独点过。
- 预览程序超时两次才放弃：没有造出一个会超时的预览程序实测。
- 卡死修复靠 `tst_diagnostics` 的慢盘用例；插件页缓存、重扫线程数没有单独量过效果。
- 局域网传输的新日志和提示没有在真实网络、真实手机上看过。
- 官方完整版 WPS、Windows 10 和更早版本没有实测。
