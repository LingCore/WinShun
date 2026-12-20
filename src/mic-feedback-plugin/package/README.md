# 麦克风反馈 · Microphone feedback

可随时开启或关闭的 C++ 常驻插件。开启后，会在你说话时于屏幕底部实时绘制随本机麦克风输入变化的波形条，方便直观确认麦克风当前是否有声音输入。

## 重要说明（功能边界与隐私）

- **仅反映本机麦克风输入**：波形只表示 Windows 本机默认（或默认通信/指定）麦克风采集到的音量变化，**不能证明任何语音应用已经收到、转录或理解了你的语音**。
- **只在本地实时显示，不录制也不上传**：插件通过 Windows WASAPI **共享模式**（`AUDCLNT_SHAREMODE_SHARED`，绝不以独占模式抢占麦克风，不影响会议软件或语音工具正常使用）仅在内存中把音频帧换算为音量包络并立即丢弃，不保存任何录音文件、不缓存语音内容、不联网、不做语音识别。
- **随时可关，暂停即释放麦克风**：在 **设置 → 插件** 关闭本插件、或在搜索框 / 卡片按钮点“暂停”后，插件会立即停止并释放 WASAPI 音频流，Windows 任务栏不再显示麦克风占用。

## 使用方法

- **自动浮现**：默认“仅说话时显示”，说话时屏幕底部中央自动淡入实时波形，停顿约 1 秒后淡出；不抢焦点，鼠标点击穿透，不遮挡操作。
- **当前使用该麦克风的程序图标**：通过 Windows Core Audio `IAudioSessionManager2` 仅查询当前所监听麦克风设备上的活动录音会话（排除本插件自身，绝不凭前台窗口猜测）：
  - 无其他程序使用时显示本机圆点；
  - 单个程序使用且图标可读时显示该程序图标（支持传统 Win32 程序与 MSIX/Store 应用）；
  - 多个程序同时使用时显示主程序图标 + 数量角标（如 `2`），并在搜索框 `mic ` 列表与卡片状态中列出全部活动会话进程；
  - 遇到高权限/受限进程、无图标进程或会话查询失败时，明确显示 `?` 未知图标。
  - **边界提示**：显示某程序图标仅表示 Windows 报告该进程当前在该麦克风设备上有活动音频会话，**不代表该程序已收到、识别或理解你的语音**；内核旁路 ASIO 或独占模式不经标准共享会话。
- **搜索框命令**：输入 `麦`、`麦克风` 或 `mic` 查看当前本机麦克风名称与实时电平、选择具体本机麦克风或跟随系统默认、一键暂停/恢复监听、在“仅说话时显示”和“始终显示”间切换，或播放 2 秒“预览波形”检查位置与样式。
- **插件卡片设置**：可在 **设置 → 插件 → 麦克风反馈** 中调整显示时机、波形样式（竖条频谱波 / 连续波形曲线）、灵敏度、默认设备/通信设备、主屏或活动窗口屏、距底部边距、是否显示“本机麦克风”文字标识，以及可选的暂停/恢复快捷键。
- **设备变化与异常处理**：支持热插拔自动重连；未连接麦克风、指定麦克风已断开、系统静音、Windows 麦克风隐私权限被拒或被其他程序独占时，会在插件卡片与搜索框中给出明确状态（并在 `plugins.log` 记录错误码）。

## 权限与依赖

- 仅申请 `ui` 权限（用于绘制屏幕底部浮动波形窗与注册可选快捷键），不申请管理员权限、不申请网络或文件写权限。
- 仅使用 Windows 内置 API（WASAPI Core Audio、Direct2D 软件渲染、DirectWrite），无需安装任何第三方运行库或额外软件。

---

A toggleable resident C++ plugin that draws a live waveform pill at the bottom of the screen when local microphone input is detected.

- **Local input only**: Shows only local Windows microphone signal amplitude. It **does not prove that any application received, transcribed, or understood your speech**.
- **No recording or upload**: Samples are converted in memory to instantaneous amplitude bars and discarded immediately. No audio is saved to disk, buffered, or transmitted over the network.
- **Clean pause and disable**: Disabling the plugin or clicking Pause releases the WASAPI capture stream immediately.
- **Zero external dependencies**: Uses built-in Windows APIs only (`ui` permission for the click-through overlay and optional shortcut).
