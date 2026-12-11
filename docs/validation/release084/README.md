# 0.84.0 发布验证记录（2026-12-11）

## 本版内容

- 剪贴板“单击粘贴”开关改为“单击一条时：预览 / 复制 / 粘贴”（`cff61717`）。
- 空格预览：Directory Opus 里也能用（`5bb0999b`）；“打开”按钮恢复正常（`235e319a`）。
- 按 Tab 换输入框，插件窗口里也是（#640，`c5f1a708`）。
- 截图：框选后第一下右键只取消选区时，屏幕上方提示再点一次退出（`a99e1999`）。
- 测试：剪贴板的几项检查不再写系统剪贴板（`0ae400ec`）。

## 打包

`scripts/release.ps1`，源码提交 `11abe4af`。

- 构建通过。相关测试 13 项全部通过：`tst_capture`、`tst_capturesettings`、`tst_settings`、`tst_aisettings`、`tst_encoding`、`tst_mojibake`、`tst_qmlsignatures`、`tst_clipboardholdpick`、`tst_listrownames`、`tst_pluginui`、`tst_core`、`tst_spacepreview`、`tst_previewinteractions`。
- 安装器实测（`verify-installer.ps1`，自动）7 项全部通过。
- 增量包：对 0.83.0、0.82.0、0.81.0，8.5–9.9 MB。

## 应用内升级实测

`tools/verify-installed-upgrade.ps1 -Mode InApp`：装着的 0.83.0 用增量包 `delta-from-0.83.0` 自己升到 0.84.0，用时 49 秒，新版本以普通权限启动，索引服务运行，剪贴板历史和开机启动项不变。

## 实机验证

- 两块屏（2560×1600 150% + 3840×2160 200%）：框选后第一下右键，指针所在屏亮度 100%、另一块 55%，仍在截图中，屏幕上方出现提示；第二下右键两块屏都恢复。
- 空格预览的“打开”和 Directory Opus 里的预览在开发时用 Opus 13.25 实机点过。

## 插件

按实际编进去的文件比对上次发布的源码（`8bbc6d60`）：截图与录屏升到 1.1.74，鼠标手势升到 2.7.1（共用的输入框能用 Tab 切换），权限都没变。图片文字搜索编进了这个输入框但没有界面用它，开发工具只是链接了改过的静态库，都不重新发布。

## 没有覆盖的

- 没有补拍海报和界面截图。
- “单击复制”没有在装好的程序里用真实鼠标点过（离屏检查和测试覆盖）。
- Windows 10 和更早版本没有实测。
