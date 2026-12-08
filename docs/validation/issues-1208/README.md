# 2026-12-08 issue（#604、#605、#606）

本机 Windows 11 26200.9168，Qt 6.12.0，Release 构建。全部为本地提交，未推送、未发版。鼠标手势升到 2.4.5，发版时要重新发布到插件库；#605 和 #604 的“选中文字”要配 Win顺 0.74.0。

| 问题 | 结论 | 验证 |
|---|---|---|
| #604 “触发手势的鼠标按键”勾了中键、侧键不生效，重开设置窗口又只剩右键 | 已修（鼠标手势 2.4.5）。设置窗口发出的 `buttons` 不在插件转交给 Win顺 的那张表里，从加这项设置起就没存下来过；键名改成只在 `EditorWire.h` 列一次 | `tst_gesturepad whatTheWindowSavesThePluginKeeps`：真实的 `GestureEditor` 依次改触发按键、轨迹、全屏、排除程序、恢复默认，它发出的每一行按插件的读法过一遍，没有一个键被丢掉。没有在真实设置窗口里点过 |
| #604 Notepad4 里选中文字后的手势不生效 | 已修。Scintilla 内核的编辑器（Notepad4、Notepad++、SciTE…）不向 UI Automation 报文字，Win顺 一直读成没选中；现在用 Scintilla 自己的消息问 | `tst_plugin scintillaSelectionIsRead`：一个按 Scintilla 约定应答的窗口，英文、中文、空选区、新旧两种长度约定、超过 4000 字、GBK 文档。`scintillaSelectionInARealEditor`（设 `WINSHUN_TEST_SCINTILLA_EDITOR`）：本机 64 位 Notepad++ 8.7.7 打开一个中文文件，选一段、全选，读出的字都对，读完编辑器还在运行。第一版用 `SCI_GETTEXTRANGE`，这条实机测试里 Notepad++ 直接退出（它的结构体是 8 字节位置），所以改成只用 `SCI_GETSELTEXT`。Notepad4 本机没有，没有测；报告截图里它是管理员身份运行，Win顺 权限比它低时照旧读不到。没有用真实鼠标在编辑器里画过手势 |
| #605 手势打开的搜索框贴着任务栏、带“常用应用”，和快捷键打开的不一样 | 已改（鼠标手势 2.4.5 + Win顺 0.74.0）。手势原先借任务栏按钮的事件开关搜索框；改为宿主工具 `show_launcher` 的 `toggle: true`，和托盘图标一样开关 | 只编译通过，没有实跑：要装上插件再用真实鼠标画手势，会和正在运行的 Win顺 的鼠标钩子抢。改动是宿主 6 行（调用现成的 `toggleLauncher()`）和插件 1 处调用 |
| #606 快速连按 `Alt+Tab` 仍会触发双击 Alt（0.73.0） | 没有复现原样；补了两种会漏判的情况 | 先复现：临时程序登记键盘 Raw Input，`SendInput` 回放 6 种连按两次 `Alt+Tab`（Tab 先松、Alt 先松、间隔 10–20 ms、两次交叠、Tab 拖到下一次之后、无间隔），每种都收到 Tab 的抬起，按 0.73.0 的逻辑都不会判成双击。能漏判的是按键流不完整的两种：先松 Alt、Tab 还按着就再按一次 Alt；在管理员窗口和普通窗口之间切（普通权限的 Win顺 收不到管理员窗口那边的键）。`tst_core doubleTapAlt` 新增这两组用例（修之前第一组会判成双击），以及“先按下的键是打字连带，不受影响”“输入法的键一直读成按着也不影响”；`tst_keylistener` 通过。管理员窗口那种没有实机测：本机会话是普通权限，开不了管理员窗口，也没法往它里面发键。报告人到底是哪一种不知道，已请他更新后再出现就导出诊断日志 |

构建后跑了 `tst_core`、`tst_keylistener`、`tst_gesturepad`、`tst_gestures`、`tst_plugin`、`tst_encoding`，全部通过。
