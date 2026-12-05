# 2026-12-05 issue（#570、#572、#574、#575）

本机 Windows 11 26200（笔记本，一块 2560×1600 内屏，150% 缩放），Qt 6.12.0，Release 构建。全部为本地提交，未推送、未发版。

| 问题 | 结论 | 验证 |
|---|---|---|
| #575 双击 Alt：连按两次 `Alt+Tab` 也打开搜索框 | 已修（262655ef） | 先复现：临时程序登记键盘 Raw Input（`RIDEV_INPUTSINK`），`SendInput` 连按两次 `Alt+Tab`（5 组间隔），收到的只有 `Alt↓ Tab↑ Alt↑`，**Tab 的按下从不出现**，`DoubleTapDetector` 5 组都判成双击；自己 `RegisterHotKey(Alt+F9)` 后连按两次 `Alt+F9` 同样只见 F9 的抬起。修后同一程序重跑：两次 `Alt+Tab`、两次 `Alt+F9`（F9 先松或 Alt 先松）都不再判成双击。`tst_core doubleTapAlt`（新增用例：只有抬起的 Tab／Esc／字母键，Alt 先松或后松；打字连带的键不受影响；Ctrl、Shift 同理）通过，`tst_keylistener` 通过。用的是注入键；真实键盘没法由程序按，Windows 10 19045 没有另测 |
| #574 截图写完一段文字要点两次才能写下一段，点快了截图直接结束 | 已改（599f5eaa，测试 24acef69；截图与录屏 1.1.58） | `tst_annotmodel`：`textCommitAndEdit`、`doubleClickAfterTypingFinishesNothing`、`pressOutsideTextOnlyCommits` 通过；`qmlAnnotateObjectsLiveTextBorderDrag` 里用真实的 `AnnotateObjects.qml` 文字框走了一遍：打字 → 别处点一下 → 上一段落定、新文字框在点的位置且拿到键盘 → 接着打字 → 再点一下，共三段，无 QML 警告。`tst_capture` 通过。没有在真实截图界面上用鼠标键盘点过 |
| #572 快捷键恢复关掉的资源管理器标签页 | 已做（ed78a0a8，资源管理器标签页 1.3.0） | `tst_explorertabs`（`closedTabIsKept`、`movedTabIsNotClosed`、`closedTabGoesBackToItsWindow`）通过。`tools/verify-explorer-tabs-session.ps1` 用真实资源管理器窗口 12 步全部通过，第 12 步为新增：关掉四个标签页里的一个 → 立刻查询，行里写的就是它 → 桌面在前时 `Ctrl+Shift+T` 没被任何程序注册，资源管理器窗口在前时被插件注册 → 按下后标签页回到原窗口并在最前 → 再关两个、连按两次，两个都回来且没有多开窗口 → 设置关掉后插件不再占这个键 |
| #570 鼠标手势：边缘 + 滚轮、亮度、边缘提示 | 已做（鼠标手势 2.4.0） | `tst_gestures wheelAtAnEdge` 通过。实机：临时程序只跑引擎（放行带测试标记的注入输入），规则为左边滚轮 → F15／F16、右边滚轮 → 亮度：顶在左边滚 3 格上、2 格下、3 个三分之一格，动作各做 3、2、1 次；离边 3 像素、按着 Shift 时不做；提示条顶上时出现（150% 下 5×144 像素，贴着 x=0）、沿边移 60 像素跟着走、离开即收；右边滚一格亮度 100 → 90，再滚回 100（内屏，WMI）。设置窗口离屏出图：`WinShunGestures.exe --editor --preview <png> --page 2 --height 1240`，100%／150% 深色／175%／英文，0 警告（[截图](gestures-edge-wheel.png)）。“来回蹭”的判定没有改（没有证据说明哪里不准）。**外接显示器（DDC/CI）补测**：接上一台 4K 显示器后，临时程序直接用插件的 `Brightness` 逐块屏幕降一格、升一格，再连发 15 格降、15 格升三遍（每格隔 30 毫秒）。第一版在外接屏上有三个毛病，都按实测改了：约十次里有一次读写答坏消息（`0xC0262589`），那一格报“调不了”；刚设完就读，读回旧值，连发后停在差 10–20 的位置（内屏走 WMI 也一样，从 80 连发后停在 60 或 30）；显示器偶尔收下最后一条设置却不执行。改后：外接屏单格 40 → 30 → 40，连发后六遍都回到原值（起点 50，不触上下限），没有一次报“调不了”；内屏从 80 起五遍都回到 80。测完两块屏的亮度已恢复（外接 40、内屏 100）。贴边滚轮经鼠标钩子的整条路在接上外接屏后没有重跑（引擎代码没动） |

`tst_core` 用 `ctest` 跑了 5 次，其中 2 次（都紧跟在一次编译之后）整体报失败且没有留下是哪一条；随后直接运行 3 次并保留日志，335 项全部通过。按现象是对负载敏感的偶发项，和本轮改动的关系没有查出来。

`winshun.capture`（1.1.58）、`winshun.explorer-tabs`（1.3.0）、`winshun.gestures`（2.4.0）的源码都有变化，发版时要重新发布到插件库。
