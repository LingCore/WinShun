# 应用卸载 · Uninstall Apps

随 Win顺 安装的 C++ 常驻插件（`WinShunUninstall.exe`，源码在 `src/uninstall-plugin/`）。输入 `un 应用名` 搜索已安装应用（支持中英文名称、拼音、首字母和发布者），留空则列出已安装应用；`Enter` 直接卸载或将绿色应用移到回收站，`Ctrl+Enter` 打开安装位置。

- 支持范围：
  - **桌面软件与命令行工具**：枚举 HKCU / HKLM（64 位与 32 位）卸载注册表，覆盖 MSI、Inno Setup、NSIS、Package Cache、白名单校验的 `rundll32.exe` 以及 WinGet 卸载项；尽量静默执行，需要管理员权限时触发 UAC 并等待完成；检测到 Steam 含本地游戏数据时打开厂商卸载界面，避免误删本地游戏；卸载后清理失效注册表项与快捷方式。
  - **商店 / MSIX 应用**：枚举当前用户可卸载的应用包（排除系统核心与不可卸载包），通过 Windows `PackageManager::RemovePackageAsync` 卸载并清理残留。
  - **绿色免安装应用**：识别开始菜单与桌面快捷方式中无卸载注册表记录、且不在系统保护目录的应用；位于独占子目录的连同目录和快捷方式一并移到回收站，位于共享目录的仅移入程序文件本身。
- **降噪与拼音搜索**：Visual C++ / .NET 运行库、Windows SDK、语言包等默认在 `un ` 空输入时隐藏，直接输入名称仍可搜到；支持中文拼音与首字母（如 `un jsq` 搜“Windows 计算器”）。
- **静默执行**：卸载与回收操作在后台执行，不弹额外通知弹窗；卸载进行中若再次呼出 `un `，对应行会显示“正在卸载…”/“正在移到回收站…”，完成后自动刷新列表。
- **设置项**：**空输入时也显示运行库与开发组件**（默认关）、**最多列出**（默认 40）。

---

A resident C++ plugin that comes with Win顺 (`WinShunUninstall.exe`, source in `src/uninstall-plugin/`). Type `un <name>` to search installed apps by name, pinyin, initials or publisher (or leave empty to list installed apps); press `Enter` to uninstall or move portable apps to the Recycle Bin, and `Ctrl+Enter` to open the install folder.

- What it covers:
  - **Desktop & CLI apps**: enumerates HKCU / HKLM (64-bit and 32-bit) Uninstall registry entries, covering MSI, Inno Setup, NSIS, Package Cache, validated `rundll32.exe` uninstallers and WinGet entries. Runs silent-first, waits for UAC when elevation is required, opens the vendor UI for Steam installs that contain local game data, and cleans stale registry values and shortcuts afterward.
  - **Store / MSIX apps**: enumerates removable user packages (excluding inbox/system and protected packages) and removes them via WinRT `PackageManager::RemovePackageAsync`.
  - **Portable apps**: detects unregistered Start Menu / Desktop apps outside protected system directories, moving exclusive app folders (plus shortcuts) or standalone executables to the Recycle Bin via `IFileOperation`.
- **Runtime filtering & pinyin search**: runtimes and SDKs (Visual C++, .NET, Windows SDK, language packs) are hidden on an empty `un ` query by default while remaining searchable by name; supports full pinyin and initials.
- **Quiet background execution**: runs asynchronously without disruptive toast popups; shows in-progress status on the matching row if queried again while running, and refreshes when done.
- **Settings**: show runtimes and SDK components when query is empty (off by default), rows at most (40).
