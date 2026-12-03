# 任务视图（Win+Tab）里按截图快捷键

用户反馈（2026-12-03）：按 Win+Tab 打开任务视图后按截图快捷键（Ctrl+1）“没有反应”，要先按一次 Esc 才能截图；系统自带截图在任务视图里按键就出来。

## 原因

用户日志里热键其实到了、遮罩也起来了，只是压在任务视图下面：

```
winshun.capture stderr: Could not bring the window to the front over XamlExplorerHostIslandWindow (explorer.exe)
winshun.capture stderr: Screen capture: overlay up 311 ms after the hotkey (…)
winshun.capture stderr: Screen capture: overlay up, but XamlExplorerHostIslandWindow (explorer.exe) is in front
WinShun.log: Launcher: lost the front 844 ms after it was asked for, to XamlExplorerHostIslandWindow (explorer.exe)
```

任务视图是 `explorer.exe` 的 `XamlExplorerHostIslandWindow`，Windows 11 实测在 Z 序带 5（任务栏此时在带 6），桌面程序的窗口都在带 1，置顶也盖不上，也拿不到前台。启动器在任务视图里同样被挡（上面最后一行）。

## 改法

- `win::isShellView`：explorer.exe、可见、带 > 1 的窗口（任务视图、Alt+Tab、贴靠助手）。平时的任务栏、资源管理器窗口都在带 1。
- 截图：先冻结屏幕（任务视图留在画面里），遮罩不激活地铺在它下面先画好；等快捷键的修饰键都松开再发 Esc（Ctrl+Esc 会打开开始菜单），任务视图一隐藏就把遮罩提到前台。
- 其他窗口（启动器、剪贴板、识别文字窗等）：`win::bringToFront` 里一律先 `closeShellView`；剪贴板先关任务视图再定粘贴目标。

任务视图按 Esc 后自己画收起动画（各窗口缩回原位），约 390 ms 后才隐藏窗口，这之前普通程序的窗口都显示不出来，所以从按键到截图可操作约 550 ms。系统截图工具能直接盖在任务视图上，是因为它有普通程序拿不到的更高层级。

## 验证（Windows 11 26200，2560×1600 @150%）

`WinShunCapture.exe --preview-capture-tools <目录> --task-view`（真开两次任务视图，按住 Ctrl 150/200 ms 模拟 Ctrl+1）：

修改前（复现）：

```
FAIL: capture: the overlay in front over Task View (3057 ms after the hotkey; in front: XamlExplorerHostIslandWindow (explorer.exe))
FAIL: capture: Task View closed only once Ctrl was up (closed at -1 ms, Ctrl up at 150 ms)
```

修改后（普通权限与管理员权限各跑一遍，结果相同）：

```
Screen capture: XamlExplorerHostIslandWindow closed with Esc at 152 ms, the overlay in front 547 ms after the hotkey
PASS: capture: the overlay in front over Task View (594 ms after the hotkey)
PASS: capture: no Start menu on the way (Ctrl+Esc)
PASS: capture: Task View closed only once Ctrl was up (closed at 593 ms, Ctrl up at 150 ms)
PASS: capture: Task View is in the picture (0.0% of the pixels differ)
PASS: capture: closed with Cancel
PASS: capture: the window from before Win+Tab in front again
PASS: window: in front over Task View (bringToFront, 619 ms)
PASS: window: Task View closed only once Ctrl was up (619 ms)
PASS: window: the window from before Win+Tab in front again
```

启动器：`WinShun.exe --probe-runtime <目录> --command-hotkey-check --task-view`（真实 App，先开任务视图再按 Ctrl+Alt+Shift+F19）：

```
"task_view_opened": true, "launcher_shown": true, "launcher_active": true, "launcher_active_ms": 592,
"task_view_closed": true, "closed_by_second_press": true, "passed": true
```

剪贴板：`--probe-runtime <目录> --live` 先开任务视图再发 `clip`，任务视图 420 ms 内关闭，剪贴板面板为前台窗口；与不开任务视图的对照组结果一致。

单元测试：`ctest -R "^tst_(foldermenu|windowvisibility|taskbarwindow)$"` 3/3 通过。

逐帧截屏（`--frames`）含用户桌面内容，未入库。
