# 时钟与日历 · Clock and calendar

安装并启用后，在搜索框输入 `cal` 或 `日历` 打开月历。Windows 11 22H2 及以上版本适配原生任务栏时钟后，可直接点击任务栏时间打开月历，中键或 `Shift+单击` 打开 Windows 通知中心，右键时间直达时钟设置。

- **自定义时钟**：点月历右上角齿轮或右键任务栏时间进入设置。第一行常用 `HH:mm:ss`（自动使用等宽数字防抖动），支持一键套用「节日节气」样式（`HH:mm:ss ddd {festival}` + `M月d日 {lunar}`）；两行均支持 `M/d ddd`、`{lunar}`（完整农历）、`{lunar_short}`（短农历）、`{festival}`（节日/节气，节日优先、平日自动隐藏）、`{term}`（节气）、`{week}`（周次）与 `{n}`（手动换行），留空第二行则单行显示，字体、颜色和对齐方式默认跟随任务栏（可选居中对齐）；竖向任务栏自动折行居中防截断；选「保留系统时钟」立即恢复 Windows 原生显示、悬浮提示与点击行为。
- **时钟异常**：插件会自动重试。若仍报错，请确认任务栏已显示时间，尝试重启 Windows 资源管理器。若问题持续，到「设置 › 常规 › 诊断日志」导出 `WinShun-diagnostics.zip`。
- **月历与快捷键**：点击年月标题展开 4×3 年月快选器，滚轮或 `Page Up / Page Down` 翻月，方向键选日，`Home` 回今天，双击日期或按 `Ctrl+N` 新建提醒，`Esc` 逐层收起。
- **农历与重要日期提醒**：支持公历或直接按农历年月日（含闰月）录入生日、纪念日和倒数日，提供提前与当天双阶段提醒；到点弹出不抢焦点的置顶提醒卡片，需点击「知道了」或「10 分钟后」「1 小时后」稍后提醒才会收起（全屏、演示和勿扰模式自动暂缓并在结束后立即补弹，未确认与稍后提醒在重启后继续保留），点击条目直达对应日期；可在插件数据目录放置 `holidays.json` 扩展未来年份调休。
- **权限说明**：`ui` 用于显示原生主题月历和设置界面；`notifications` 用于发送日程提醒通知；`files:write` 用于在插件数据目录保存时钟配置、自定义日程和可选调休表。插件完全离线运行，不申请网络权限。

Search for `cal` to open the calendar panel. On Windows 11 22H2 or later, the native taskbar clock opens the calendar on click, Windows Notification Center on middle-click or `Shift+click`, and clock settings on right-click.

- **Taskbar clock**: open the gear button or right-click the taskbar clock to format lines with tokens such as `HH:mm:ss` (tabular numerals prevent jitter), `M/d ddd`, `{lunar}`, `{lunar_short}`, `{festival}` (holiday or solar term, hidden automatically on ordinary days), `{term}`, `{week}` and `{n}` (line break), or apply the one-click **Holidays** preset (`HH:mm:ss ddd {festival}` + lunar date). Vertical taskbars automatically wrap and center text without clipping; horizontal taskbars also support optional centered text alignment. Leave the second line empty for a single line, or choose **Keep Windows clock** to restore Windows' original display, tooltip and click behavior.
- **Clock errors**. Temporary failures are retried automatically. If a warning persists, check that the clock is visible, try restarting Windows Explorer and export `WinShun-diagnostics.zip` from Settings › General › Diagnostics if needed.
- **Calendar & reminders**: click the year/month header for a quick 4×3 picker, scroll or press `Page Up / Page Down` to switch months, use arrow keys and `Home`, double-click a day or press `Ctrl+N` to add a reminder (solar or lunar with leap months, plus advance and same-day alerts). Due reminders open a non-focus-stealing topmost alert card that stays visible until you click **Got it** or snooze (**10 min** / **1 hour**), defers automatically during full-screen apps, presentations, or Do Not Disturb, survives restarts, and jumps straight to that date when clicked. Place an optional `holidays.json` in the plugin data directory to extend future holiday schedules.
- **Permissions**: `ui` renders the calendar and settings window, `notifications` delivers reminder toasts, and `files:write` stores clock settings and reminders in the plugin data folder. Runs fully offline with no network permission.
