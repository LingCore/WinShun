---
name: verify-winshun
description: 在 Windows 上验收 Win顺桌面搜索。构建当前工作区，启动隔离的真实 Qt 搜索窗口，用键盘验证文件名搜索、扩展名排序和筛选，保存截图及逐行结果。适用于搜索修复后的回归和指定目录实测。
---

# Win顺桌面搜索验收

从含 `CMakePresets.json` 的 Win顺仓库根目录运行 PowerShell。先读[功能清单](features/README.md)。本流程使用本机交互式 Windows 桌面，无需登录或网络服务。请在桌面空闲、未锁屏时串行运行，过程中不要操作键盘或切换窗口。

## 构建和启动

需要 MSVC x64、CMake、Ninja、Qt 6 MSVC 套件、64 位 Python 3.12 以上及 Pillow。首次配置前让 `QTDIR` 指向 Qt 套件根目录。已有 Release 配置时直接复用。若当前进程的 `ProgramFiles(x86)` 指向了空目录，先在该进程中指向安装了 Visual Studio Installer 的目录。

```powershell
Get-Process WinShun -ErrorAction SilentlyContinue | Select-Object Id, SessionId, Path
py -3 -c "import sys, PIL; print(sys.version, PIL.__version__)"
. .\scripts\devshell.ps1
if (!(Test-Path build/release/CMakeCache.txt)) {
    cmake --preset release
    if ($LASTEXITCODE) { throw 'CMake configure failed' }
}
cmake --build build/release --target WinShun --parallel 10
if ($LASTEXITCODE) { throw 'WinShun build failed' }
py -3 tests/live/file-search/desktop.py
```

[desktop.py](../../../tests/live/file-search/desktop.py) 每次创建独立目录，通过 `--probe-runtime … --live --renderer d3d11 --dark --idle-open-index …` 启动刚构建的桌面程序。Qt 路径来自该构建的 CMake 缓存。探针在自己的临时目录创建空配置，关闭资源管理器菜单和 URI 注册，仅遍历指定目录。它会在私有配置中准备剪贴板样例。普通启动有单实例转发，不能用单独的 `--profile`、全局 `--dump` 或 `--quit` 控制本次窗口。

## Doctor

每次启动及首个查询后自动执行 `Launcher.doctor()`。通过私有目录的 `windows` 和 `launcher` 读取窗口状态，核对启动 PID、前台窗口、激活状态、搜索完成状态和可执行文件 SHA-256。首次搜索 `wsproof-report` 返回两条预期结果才表示可用。异常时先查 `actions.json` 的最后一次检查、`windows.json`、`runtime.log` 及失败时保存的状态，再从头运行。若焦点丢失，停止输入。

## 操作和证据

脚本用 `show` 打开空搜索框。查询和导航使用 Windows 键盘输入，结果来自实际桌面截图及搜索窗口导出的行。用指定目录替代默认的两个样本时，先确认它是独立的小目录。在 PowerShell 中把现有目录赋给 `$folder`，再按实际后缀和文件数运行，例如目录中有 11 个相应文件时使用以下命令。

```powershell
py -3 tests/live/file-search/desktop.py --folder $folder --suffix .skill --expected 11
```

指定目录的文件原地参与索引，两个相似文件名在单独的临时目录生成。用输出的 `build/verify-winshun/<本次目录>` 中的 `expected.json`、`actions.json`、各步骤同名 PNG 和 JSON 核对查询、范围、选中行和完整路径，检查首屏及滚动后的画面。`source.json` 比较测试前后一级条目的名称、大小和修改时间。仅有进程退出码不能证明画面正确。报告实测入口、构建、未测范围、失败及重试证据。截图含文件名和路径，保留在本地。

## 收尾

脚本在 `finally` 中向本轮独占的运行目录写入 `stop`，等待应用退出及其私有配置回收。正常退出后校验临时目录绝对路径和重解析点，仅回收本轮 `scratch`，复查截图后写入 `result.json`。中断后若仍有进程，先把 `actions.json` 的 PID、命令行和启动目录与运行中实例逐项核对，仅向该实例的 `scratch` 写入空文件 `stop`。发生超时、清理失败或发现目录链接，停止清理并保留现场，按[测试与清理的文件安全](../../../docs/pitfalls/installer-build-and-testing.md#测试与清理的文件安全)核查。
