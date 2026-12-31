# Win顺任务栏时钟诊断

适用于「时钟与日历」报“未识别系统时钟，已保留原样”。将 `WinShunClockReport.exe` 单独压成 ZIP 交给用户。它静态链接运行库，不依赖 Qt，不用安装或提权。

## 给用户的操作说明

1. 保持 Win顺 和「时钟与日历」开启，等提示出现。先别重启资源管理器或切换时钟设置。
2. 解压后双击 `WinShunClockReport.exe`，等约 6–10 秒。
3. 检查弹窗里显示的 `WinShun-clock-*.txt`，确认后把这一个文件发给开发者。默认保存在桌面，写入失败时会尝试下载文件夹。

工具不联网、不截图、不更改任务栏，也不向资源管理器加载扩展。报告包含 Windows 和任务栏组件版本、屏幕和任务栏布局、部分时钟相关设置、已知相关进程或组件是否存在、控件类型和位置提示、时钟连接和错误事件及时间。不包含完整进程列表、路径、窗口标题、通知内容、日程或自定义时钟文字。

## 排查顺序

- 对照 `calendar.started` 和事件 UTC 时间，排除旧进程的记录。`connected` 表示连接到扩展，`active count` 才表示实际应用成功。复用旧接收窗口时可以没有新的 `connected`。
- 看两次采样的 `sender`、`receiver_in_shell`、`primary_thread`、`ping` 和 `shell_changed`。接收窗口存在只说明扩展驻留，任务栏重启、插件关闭、窗口无响应要分开判断。
- 资源管理器可以同时保留多份时钟扩展。`receiver_file_vs_installed` 比较当前接收窗口对应的磁盘文件和插件目录内的 DLL。若值为 `different`，需核对更新前后版本。无法确定对应文件或读取失败时显示 `unknown`。
- `native code=0x00000000 fallback=1` 表示进入了回退且没有收到失败的 HRESULT。1.4.0 的扩展无法进一步区分没匹配到时间节点和找到了但没有可用的 XAML 根。非零错误对照 `NativeClock.cpp` 的订阅、应用逻辑和 `Clock.cpp` 的连接分支。
- 新版的 `phase` 能区分连接（`connect`）、订阅（`subscribe`）、查找（`find`）、控件脱离界面（`detached`）、应用样式（`apply`）和等待响应超时（`timeout`）。`retry` 后有 `active` 表示已恢复。
- `UIA` 只反映辅助功能树。控件标识只保留命中的固定词，未知值留空。看不到某个标识不能证明 XAML 节点缺失。检测到其他工具也不能单凭这一点断定冲突。
- 如果显示 `sender-unavailable` 或 `no-readable-clock-events`，确认问题仍在且插件处于自定义模式。需要补充宿主日志时再请用户从「设置 › 常规 › 诊断日志」导出诊断包。

## 构建与验证

在已设置 QTDIR 的 PowerShell 中执行：

```powershell
. .\scripts\devshell.ps1
cmake --preset release -B build/clockreport
cmake --build build/clockreport --target WinShunClockReport
.\scripts\test.ps1 '^tst_clockreport$' -BuildDir build/clockreport
.\build\clockreport\WinShunClockReport.exe --output-dir build/clockreport
```

`--output-dir` 指定已有目录并关闭提示框。文件以新建方式写入，退出码 0 表示已生成报告，1 表示采集或写入异常，2 表示参数错误。
