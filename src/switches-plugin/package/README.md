# 系统开关 / System switches

Win顺 的可选 C++ 原生插件。在搜索结果中切换深色模式、隐藏文件、文件扩展名、蓝牙、WLAN、静音与音量，以及保持唤醒（屏幕常亮可在插件卡片里关掉，只让电脑不睡眠）。Enter 就地操作，Ctrl+Enter 打开 Windows 设置；音量继续支持 Alt+←/→，一次加减多少在插件卡片的“音量每次调整”里选（1、2、5、10，默认 5）。

系统命令也由它提供：启用后，搜索“关机”“重启”“睡眠”“休眠”“锁屏”“注销”（或拼音、英文）就有对应的一行，除锁屏外都要再按一次 Enter 确认；搜索“清空回收站”按 Enter，由 Windows 问过后清空，它可以收藏。只想要开关、不想在搜索结果里看到这些命令，在插件卡片里关掉“搜索结果里的系统命令”即可。这些操作由 Win顺 主程序执行（插件进程没有关机权限），插件不必在运行。

在“设置 → 插件”启用“系统开关”。新配置默认关闭；从内置开关升级的配置只迁移一次，保留原来的“搜索系统设置”选择，已有的插件开关优先。停用后结束进程，硬件通知、后台线程和保持唤醒请求一起释放。没有插件时，系统设置搜索仍可打开 Windows 对应页面。

插件以普通用户权限运行，申请 `ui` 和 `system:settings`。前者用于系统通知窗口与硬件接口，后者声明会修改 Windows 用户设置。后者不是 Windows 沙箱保证；它不授予管理员权限。插件不访问剪贴板，也不需要联网。保持唤醒默认不会跨退出、停用或崩溃恢复；若在插件卡片打开“启动 Win顺 时自动保持唤醒”，插件每次启动时会自动开启保持唤醒，运行中仍可手动关闭。

构建目标为 `WinShunSwitches` 与 `WinShunSwitchesApp`，与主程序一起构建并随包放入 `plugins/winshun.switches/`。小型原生启动器从 `WS_APP_DIR` 加载主程序已有的 Qt，不重复携带 Qt。协议见 [插件文档](https://github.com/LingCore/WinShun/blob/main/docs/plugins.md) 的“系统开关提供者”。

An optional native C++ plugin for theme, Explorer options, Bluetooth/WLAN, default output volume/mute and keep-awake directly in search results. It also brings the system commands (shut down, restart, sleep, hibernate, lock, sign out; all but lock ask for a second Enter) and Empty Recycle Bin (Windows asks first; it can be a favorite); turn off **System commands in search** on its card to keep the switches without them. **Volume step** on the card sets how much Alt+←/→ changes the volume by (1, 2, 5 or 10; 5 by default). Enable **System switches** in **Settings → Plugins**. Fresh profiles start with it off; existing profiles retain their previous system-search choice once. Disabling it ends its process and releases device listeners, workers and its power request. Windows Settings search still opens the relevant page without it.

The plugin requests `ui` and `system:settings` and runs without administrator rights. System settings access is a declaration, not an OS sandbox guarantee. No network or clipboard access is needed. Keep-awake ends on exit, disable or crash and is not restored automatically by default; enabling **Keep awake when WinShun starts** on its card turns keep-awake on each time the plugin starts, while still letting you end it manually anytime. The native launcher shares the host's Qt via `WS_APP_DIR`.
