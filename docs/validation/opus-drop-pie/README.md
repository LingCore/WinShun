# Directory Opus 里的收藏圆盘（2026-12-08）

用户问“拖文件时按 `` ` `` 键弹出收藏圆盘”是不是不支持 Directory Opus。

## 复现（Win顺 0.73.0，Directory Opus 13.25，Windows 11 26200）

测试文件夹里只放一个 `季度报告.txt`，Opus 双栏都开在这个文件夹，用 SendInput 模拟真实鼠标和键盘：

| 操作 | 结果 |
|---|---|
| 按住文件拖过拖动门槛 | Opus 开始标准 OLE 拖放（来源线程的鼠标捕获窗口是 `CLIPBRDWNDCLASS`），这时按键圆盘能出来 |
| 按住文件不动，按 Esc 下面那个键 | 没有反应：没有拖动开始，圆盘不出来，键落进了 Opus |

原因：按住不动就认这个键，只限按在“文件列表”窗口类上，名单里有资源管理器、桌面和 Total Commander 的列表，漏了 Opus 的 `dopus.filedisplay`。

## 修复后

`tst_keylistener` 新增 `fileListsByClass`：改前失败（`dopus.filedisplay` 不算文件列表），改后通过，整套 16 项通过、4 项按原样跳过（需要独立服务或提权输入）。

`--drop-pie-live-check` 增加第二轮“按住不动再按键”，并可用 `--press-at` 指定按下位置（Opus 的列表不通过 UI Automation 报告各项的位置）。两轮都拖到“收藏”上松开：

| 程序 | 第一轮：拖动后按键 | 第二轮：按住不动按键 | 结果文件 |
|---|---|---|---|
| Directory Opus | 圆盘出现，文件进了收藏 | Win顺 代为开始拖动，圆盘出现，文件从收藏移除 | [drop-pie-live-opus.json](drop-pie-live-opus.json) |
| 资源管理器 | 同上 | 同上 | [drop-pie-live-explorer.json](drop-pie-live-explorer.json) |

前后文件都在原处，没有键或鼠标键停在按下状态。

## 说明

- 资源管理器窗口刚打开、预览窗格还在冷启动时，探针第一轮等 2 秒没等到拖动开始，失败过一次；窗口稳定后重跑通过。手工注入同样的拖动也正常，与本次改动无关。
- 0.73.0 下在 Opus 里“按住不动按键”再点一次同一个文件，会进入 Opus 的重命名框（两次慢速单击），这是键没被接住的连带现象，修复后不再出现。
- 没测：XYplorer、OneCommander、Pulse、Arke 等。它们的列表窗口类不能单独认出来（VB6 通用类或整窗自绘），仍然是“先拖动一点再按键”，使用说明已写明。
