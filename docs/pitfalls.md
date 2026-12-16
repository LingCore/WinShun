# Win顺 通用红线

跨领域的陷阱和边界；各领域的坑见 [AGENTS.md](../AGENTS.md) 的表。`tools/check_repo.py` 和 `tst_encoding`、`tst_qmlsignatures` 已经守住的不在这里重复。

## 线程与写盘

- 每个 `std::jthread` 和工作线程的入口都包 `try/catch (...)`：漏一个异常就是 `std::terminate()`，程序直接消失（界面上看是“闪退”）。
- 跨线程回界面一律 `QMetaObject::invokeMethod(对象, …, Qt::QueuedConnection)`，并绑定上下文对象。
- 界面线程不写 INI：`QSettings` 落盘要等锁文件，最长 30 秒，走 `ini::Store`（`platform/IniStore.h`）。见 [界面线程写 INI](pitfalls/installer-build-and-testing.md#闪退abort--wer卡死uistallwatch与符号还原)。
- 界面和搜索线程不等远端：SMB、WebDAV、外壳扩展、别的程序的 UIA 都可能永不返回，放到可以放弃的线程或进程里。

## 像素与缩放

- 1 物理像素的线用 `Theme.edge(dpr)`，坐标对齐用 `Theme.snap`。`image://` 与 SVG 的 `sourceSize` 按逻辑像素，PNG/JPG 按物理像素。
- 判断清晰度只看 `--renderer d3d11` 的图（默认渲染器的像素不一样），在 125%、150%、175% 各看一次。
- 保留 DWM 的圆角、描边和阴影，不自己画窗口外框；首帧没画好前用 `WindowFrame` 遮住，防白屏或黑框。
- 列表的 delegate 里不读 `Screen.*`（每个对象挂一套连接，跨屏时是 O(N²)）；可交互的自定义控件设 `Accessible.role`。

## 输入与前台

- 切前台用 `win::bringToFront`，之前先 `show()`；录快捷键或临时接管键盘期间用 `KeyboardRawInputAside` 让位。

## 系统版本

- 最低 Windows 10 1809。Windows 11 才有的 DWM/WinRT API 运行时动态解析并降级，直接链接会让旧系统连启动都不行；降级后功能不全时，在界面上说明，不要默默少一块。

## 安全与隐私边界

- 主程序保持普通用户权限。没有资源管理器可借令牌时启动失败就报失败，绝不因此改用管理员权限启动别的程序。
- `WinShunService` 只回答名字、属性和按调用者权限过滤的内容，从不交出原始扇区、MFT 记录或卷句柄；UIAccess 助手用非管理员令牌，只做白名单里的动作。
- 不可信的文件只在 `WinShunExtract` 里解析。网站图标不交给 WIC，只走 Qt 的 PNG、自己校验边界的 ICO 和 `SvgIcon`。
- 诊断包、JSONL 日志和 `mcp.log` 不含文档正文、搜索词、剪贴板内容和按键；录屏的按键提示只画进视频。
- 插件的密码类设置只存 Windows 凭据管理器，不写 INI、不进备份。
- 插件装上即信任，不加二次确认、副本或环境清洗（和 Everything、PowerToys Run 一样），这是定下来的取舍。
- `copyIntoPortable()` 留在单实例锁之后：提前会和运行中的安装版抢同一份打开的文件。
