# 0.80.0 发布验证记录（2026-12-10）

## 打包

`scripts/release.ps1 -OutputDir dist\release080`，源码提交 `28b66555`。

- 相关测试 17 项全部通过：`tst_encoding`、`tst_settingsguide`、`tst_clipboardclear`、`tst_typestripscroll`、`tst_launcherfilters`、`tst_screenscale`、`tst_aisettings`、`tst_pinwindow`、`tst_capturesettings`、`tst_capture`、`tst_ocrpackage`、`tst_dragout`、`tst_plugin`、`tst_updater`、`tst_scoopinstall`、`tst_pinclipboard`、`tst_pinkeep`。
- 安装器实测（`verify-installer.ps1`，自动）全部通过：正常升级、自己的程序在运行、库被别的程序加载、文件被读、文件被独占、删掉的桌面快捷方式更新后不回来、增量安装。
- 增量包：对 0.79.0、0.78.1、0.78.0。

## 实机

打好的程序用 `--probe-runtime <目录> --live` 在本机另开一个完整实例（临时配置，装本次打包的截图插件和翻译插件），下面铺一个空白测试窗口，按键和点击用真实输入。没有退出或改动本机装着的 Win顺。

| 操作 | 结果 |
|---|---|
| 搜“录屏”→ 回车 → 拖一块区域 | 出现录屏准备条（MP4 / GIF、开始录制）：![录屏准备条](record-bar.jpg) |
| 搜“长截图”→ 回车 → 拖一块区域 | 长图预览和控制条出现，`Esc` 后全部关闭 |
| 搜“剪贴板”→ 回车 | 剪贴板窗口打开，焦点回到原来的测试窗口（粘贴目标正确） |
| 搜“帮助”→ 回车 | 打开 设置 › 功能一览；点“找文件和应用”那行，搜索框弹出 |
| 搜“翻译”→ 回车 | 第一行“tr — 翻译”，回车进入翻译 |

实机发现两处问题，修在 `09e7a8f1`，重新打包后复查通过：

- 截图功能的结果行底栏写着“Enter 复制”（插件行没声明动作时的默认说法），现在写“开始”：![搜索录屏](search-record.jpg)
- “剪贴板历史”“功能一览”第二行显示内部命令（`winshun:clipboard`），现在是说明文字；功能一览换成灯泡图标，剪贴板那行不再有“复制路径”按钮。

## 没有覆盖的

- 应用内升级实测（`verify-installed-upgrade.ps1 -Mode InApp`）没跑：它会替换本机装着的版本。
- 录屏只走到准备条，没有实际录出文件；剪贴板只核对了焦点，没有实际粘贴。
- 开发工具、图片文字搜索、鼠标手势只是用新的共用代码重新编译，没有单独打开试。
- Windows 10 和更早版本没有实测。
