# 结束进程 · Kill process

随 Win顺 安装的 C++ 常驻插件（`WinShunKill.exe`，源码在 `src/kill-plugin/`）。输入 `kill 名字`（或 `jc 名字`）列出进程：名字、PID、内存，再加窗口标题（没有窗口时是程序自己的说明，比如“Windows 资源管理器”，再没有就是路径），行首是程序自己的图标。名字、窗口标题、程序说明里有这几个字都算：`kill 微信`、`kill 记事本` 也找得到。`kill 1234` 按 PID 找；`kill ` 留空列出占内存最多的。Enter 结束它，Ctrl+Enter 连同它启动的子进程一起结束，右键菜单里也有。

- 能结束哪些：
  - 你自己运行的程序都能结束，多数以管理员身份运行的也行。
  - 系统服务、别的用户的进程，要 Win顺 以管理员身份运行：这时插件也跟着以管理员身份运行（`elevated` 权限，从不为它弹 UAC）。随 Win顺 安装的插件就在 Win顺 自己的文件夹里，不用另外确认。
  - 受 Windows 保护的进程（杀毒软件之类）谁都结束不了。
  - Windows 必需的进程（结束会蓝屏）插件不结束。
  - 结束不了的，行上和底栏都会说明原因。
- 列出到按下 Enter 之间进程已经退出、PID 换成了别的进程，不会误结束别的进程：底栏说“已经退出了”，列表重新列一遍。
- 权限：`ui`（看得到别的程序的窗口，才读得到窗口标题）和 `elevated`；不起别的程序，所以不要 `processes`。
- 设置项：**也列出系统进程**（什么都没输入时，列表里是否也有 svchost 这类）、**最多列出**。
- 常驻：第一次用时几十毫秒起来，之后每次几毫秒到二十来毫秒；10 分钟不用自动退出。

**给 AI 用**：打开“AI 可以使用插件”后，`plugin_winshun_kill_kill` 列进程；结束进程这个动作要另外打开“允许 AI 执行插件动作”才会出现（`plugin_winshun_kill_kill_run`）。Win顺 以管理员身份运行时，这个插件不给 AI 和命令行用（它们的请求来自普通权限的程序）。

---

A resident C++ plugin that comes with Win顺 (`WinShunKill.exe`, source in `src/kill-plugin/`). `kill name` lists processes: name, PID, memory, and the window title (else the program's own description, else its path), with the program's icon. The words may be in the name, the window title or the description (`kill 记事本` finds Notepad by its window); `kill 1234` finds a PID; `kill ` lists the biggest. Enter ends one, Ctrl+Enter ends it with the processes it started.

- What it can end:
  - Your own programs, most of those run as administrator too.
  - System services and other users' processes once Win顺 runs as administrator: the plugin follows (`elevated`, never a UAC prompt of its own). As it comes with Win顺, it sits in Win顺's own folder and needs no confirmation.
  - Protected processes (antivirus and the like) cannot be ended by anyone.
  - Processes Windows cannot run without (ending one stops the PC with a blue screen) are never ended.
  - A row and the footer say why when a process cannot be ended.
- If the process has exited (or its PID belongs to another process now) by the time you press Enter, nothing else is ended: the footer says so and the list is read again.
- Permissions: `ui` (to see other programs' windows, for their titles) and `elevated`; it starts no program, so no `processes`. Settings: include system processes, rows at most.
- Exposed to AI as a query; the kill action only when "Allow AI to run plugin actions" is on, and neither while Win顺 runs as administrator.
