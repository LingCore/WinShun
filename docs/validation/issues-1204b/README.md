# 2026-12-04 第二轮 issue（#565–#569，及 #539、#552、#498 的后续反馈）

本机 Windows 11 26200，Qt 6.12.0，Release 构建。全部为本地提交，未推送、未发版。

| 问题 | 结论 | 验证 |
|---|---|---|
| #568 管理员直读下“打开所在位置”弹“没有注册类” | 已修（bd442b95） | 先复现：提权进程 + 只注册在 HKCU 的 `Folder\shell\open` 处理器，`ShellExecuteEx(文件夹)` 返回 `0x80040154`，`SHOpenFolderAndSelectItems` 弹出以进程名为标题的错误框、关掉后返回 `0x80004004`。修后：`tst_shelllaunch verbHandlerOfTheUserAlone` 通过；提权运行 `revealPastFolderHandlerOfTheUserAlone`（`WINSHUN_PERUSER_FOLDER_TEST=1`）通过：文件在资源管理器里选中，无错误框，结束后临时注册表项已删。“打开文件夹”一项走资源管理器（普通权限），没有带接管的 Arke 可测，未实测 |
| #567 恢复的标签页不是刚关掉的 / #565 再开资源管理器时自动恢复 | 已做（e7d27f8a，插件 1.2.0） | `tst_explorertabs` 通过；`tools/verify-explorer-tabs-session.ps1` 用真实资源管理器窗口 11 步全部通过（第 9–11 步为新增：关窗后立刻查询即是刚关的窗口、更早关掉的单独一行、开关打开后新窗口带回标签页且原文件夹仍在最前） |
| #539 按住 `Ctrl+`` 再按数字切了浏览器标签页 | 已修（de837984） | `tst_core hotkeySteps`、`tst_keyrouter heldHotkeyDigits` 通过；离屏 `--preview-results <目录> --clipboard-hold-pick --renderer d3d11` 通过（数字键设置为 Alt 和关闭时，按住 Ctrl 按 3 都选中第 3 条）。未做真实按键对浏览器的实机测试 |
| #552 对话框旁结果图标空白，重启才好 | 已改进（7f05ed32） | `tst_commandicons threeStuckLookupsDoNotStopTheRest`：三个图标查找卡住时，之后请求的图标 1.5 s 后出来。报告者的实际原因没有日志可证，属于按已知故障方式做的加固 |
| #566 预览窗格开着时打字搜索被关掉 | 未复现，补了日志（192da10d） | 仅编译；行为不变。已请报告者在新版后导出诊断日志 |
| #569 “选择程序”的对话框里按应用名找 exe | 已做（2df4733e） | `tst_dialogbarsuggestions anAppsNameFindsItsProgram` 通过。实机：`--probe-runtime <目录> --dialog-live-check … --app-program notepad --app-program-file "C:\Program Files\Notepad++\notepad++.exe"`，对话框是另一个进程弹出的真实“打开”窗口，文件类型为 `Programs (*.exe;*.pif;*.com;*.bat;*.cmd)`（和“打开方式 › 在电脑上选择应用”一样）：输入 `notepad`，第一行是 `notepad++.exe`，行尾标着“Notepad++”（[截图](dialog-app-program.png)），选中后对话框转到 `C:\Program Files\Notepad++`；探针原有的三部分（搜索范围、打开即直达、Esc 返回）同时通过。没有在系统自己的“打开方式”窗口里点过，用的是同类型的对话框 |
| #498 截图界面成块错位 | 未改代码 | 诊断包：Intel HD 530 驱动 27.20.100.9664（2021），250% 缩放，全部截图为显卡绘制（“省内存”未生效）。本机 `WinShunCapture.exe --app-dir "C:\Program Files\WinShun" --preview-capture-tools <目录> --overlay-pixels --renderer d3d11 --scale 2.5` 逐像素一致。已建议更新核显驱动 |

0.65.0 已发布的 #553、#556、#560、#561、#563、#564 已回复并关闭。
