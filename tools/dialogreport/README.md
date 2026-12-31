# 文件对话框诊断工具

用于 #932 这类现场问题。在现有版本上，把系统窗口的变化和 Win顺 实际发起的跳转对齐。它不安装、不提权、不改设置，不接管键盘或鼠标，不上传报告。只把 **WinShunDialogReport.exe** 压成 ZIP 附到原 issue 回复，别把测试夹具、样例报告或用户日志打进去。

## 给反馈者的说明

保留 Win顺 运行，解压并双击工具。照常打开一次“另存为”，搜索条出现就选一次文件夹，再按一次 Ctrl+G 作对照。即使看不到搜索条也可以继续。不用保存，取消窗口，等 5 秒或回到工具按回车。把桌面上的 WinShun-dialog-*.txt 检查后发回即可。桌面不可写时会改存下载文件夹。最长记录 90 秒。

## 看报告

- 时间从开始观察算起，单位毫秒。前后两次环境快照只列已知程序的版本和权限。多进程浏览器的首个进程未必是弹出窗口的进程，以窗口的 host_elevated 为准。-1 代表查不到。
- 每个窗口以 #序号 标记。对照系统的 hung、每次 WM_NULL 是否在 80 毫秒内得到响应、焦点位置、地址栏和文件名框状态。error=1460 是一次消息超时，不能单独据此断定持续卡死。Rustyfiles 只检查状态管道是否可用，不连接或读路径。管道可用不代表一定读到了文件夹。
- candidates 是 Win顺 的 Qt 工具窗候选。结合显示状态、物理矩形、DPI、置顶、DWM 隐藏位及上沿三个采样点的命中情况判断。附近的工具窗也可能是其他面板。命中不证明像素已正确绘制，短于采样间隔的变化也可能漏掉。
- 末尾从安装版与便携版的当前和上一份事件日志各取最多 2 MiB，只保留开始前 60 秒至结束的对话框相关事件，最多 200 条。负时间为此前事件。字段按白名单重新生成，不保留标题、文件名、路径、搜索词、按键或剪贴板。第三方自选 profile 可能找不到，日志缺失不等于没发生跳转。
- 对照 auto、bar-folder、hotkey 的 why、via、went、arrived 和各阶段错误。窗口持续可响应却误报 hung、确实无响应、没有来源目录、搜索条被挡、输入被拒绝是不同问题。无法判断时先查同一份报告的其他阶段。

## 构建和验证

在仓库根目录用 PowerShell，先将 QTDIR 指向本机的 Qt MSVC 套件。工具本身只依赖 Windows，静态链接运行库。

~~~powershell
. ./scripts/devshell.ps1
cmake --preset release -B build/dialogreport932
cmake --build build/dialogreport932 --target WinShunDialogReport WinShunDialogFixture testscope
python tools/dialogreport/test.py build/dialogreport932
python tools/dialogreport/test.py build/dialogreport932 --native
~~~

第一条测试使用独立桌面的 Win32 替身。第二条只在交互桌面空闲时运行，打开本测试的系统另存为窗口并自动取消。两条都只读测试目录里的模拟日志和设置，检查正常响应、短时阻塞、恢复、关闭以及敏感字段过滤。测试不会代替 Edge 或 Rustyfiles 的现场反馈。
