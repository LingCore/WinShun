# 0.81.0 发布验证记录（2026-12-10）

## 打包

`scripts/release.ps1 -OutputDir dist\release081`，源码提交 `1f2ec267`。

- 相关测试 17 项全部通过：`tst_encoding`、`tst_core`、`tst_service`、`tst_serviceupdate`、`tst_keylistener`、`tst_settings`、`tst_aisettings`、`tst_settingssearch`、`tst_settingsindexservice`、`tst_capturesettings`、`tst_annotate`、`tst_annotmodel`、`tst_editor`、`tst_presenter`、`tst_clipboardsizing`、`tst_gestures`、`tst_updater`。
- 安装器实测（`verify-installer.ps1`，自动）7 项全部通过：正常升级、自己的程序在运行、库被别的程序加载、文件被读、文件被独占、删掉的桌面快捷方式更新后不回来、增量安装。
- 增量包：对 0.80.0、0.79.0、0.78.1。

## 应用内升级实测

`tools/verify-installed-upgrade.ps1 -Mode InApp`（用户同意后在本机跑）：装着的 0.80.0 用增量包 `delta-from-0.80.0` 自己升到 0.81.0，用时 52 秒，新版本以普通权限启动，剪贴板历史和开机启动项不变。

索引服务改成随 Win顺 启停（`a727c721`），升级后逐项核对：

| 检查 | 结果 |
|---|---|
| `sc qc WinShun` | 启动类型从 `AUTO_START` 变为 `DEMAND_START` |
| `sc sdshow WinShun` | 交互登录用户（`IU`）多了启动权限 `RP` |
| 完全退出 Win顺 | 30 秒后服务停止，没有残留进程 |
| 再以普通权限启动 Win顺 | 0.5 秒内服务运行，C、D、E、F 盘照常跟踪文件变化 |

## 修复的实机验证

发版前在本机另开一个完整实例（`--probe-runtime --live`，临时配置），真实鼠标键盘输入，能对照的都先用 0.80.0 发布的插件复现。

| 项 | 修复前 | 修复后 |
|---|---|---|
| #632 “省内存”绘制下编辑截图，画框、打码 | 画面错位、出现大块空白 | 框和打码落在拖动的位置 |
| #633 剪贴板缩到最窄 | 分类滚不动 | 滚轮能滚到头；两端箭头可点（实测中发现左箭头压在窗口缩放边框上，已修） |
| #635 任务栏自动隐藏，在最大化窗口上画手势 | 没反应 | 生效 |
| #635 Win顺 以管理员运行，在管理员窗口上画手势 | 没反应 | 生效；普通程序里补发的右键照常弹出菜单 |
| #636 手势“关闭屏幕”（临时版本强制走现代待机分支） | — | 全屏变黑，提示几秒后消失；移动鼠标、按键、点击恢复 |

#632 前后对照（左 0.80.0，右本版）：

![编辑窗口修复前后](editor-before-after.jpg)

## 发布

（发布后补）

## 没有覆盖的

- #636 没有在真正的“现代待机”笔记本上试过；#588（Windows 26H2 预览版）手头没有这个系统。
- 剪贴板双击键、荧光笔圆角靠自动测试和离屏渲染，没有实机操作。
- Windows 10 和更早版本没有实测。
