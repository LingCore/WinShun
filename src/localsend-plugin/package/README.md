# 局域网传输 · LAN transfer

默认保存位置跟随 Windows 当前的下载文件夹。目录尚未创建且上级位置可用时，在接收文件时创建目标目录。

Win顺 0.17.0 或更新版本的官方可选 C++ 常驻插件（`WinShunLocalSend.exe`，源码在 `src/localsend-plugin`）。在设置 → 插件 → 插件库中“安装并启用”，确认权限后使用。和同一个网络里开着 [LocalSend](https://localsend.org) 的手机、电脑互传文件和文字，不经过任何服务器，也不用登录。

**收**
1. 设置 → 插件 → 插件库中安装并启用**局域网传输**。这台电脑就会出现在别的设备 LocalSend 的列表里，名字可以在“已安装”的插件卡片上改。
2. 有人发过来时会弹通知，说是谁、几个文件、多大（不写文件名）。点通知或输入 `传 `（或 `ls `），第一行就是这次请求：Enter 接收，Ctrl+Enter 拒绝。`传` 本来就开着时，请求排到第一行，键盘留在原来那行（免得按 Enter 收下没看过的请求），那行写着「按 ↑ 选中，再 Enter 接收」。2 分钟不答就拒绝；拒绝后 15 秒内同一台设备再发，直接不收。
3. 文件存到「下载」（卡片上可以换文件夹），同名的不覆盖，自动改成 `名字 (1).jpg`。收到的文件带“来自网络”的标记，打开程序时 Windows 照常提醒。存的文件夹打不开时（U 盘拔了、网络盘断了），别人发来的直接拒绝，对方会看到“保存位置不可用”；`传` 里有一行说明，Enter 打开设置。一次最多 10,000 个文件。
4. 对方发来的文字不存文件：弹通知（点一下打开 `传`），列在 `传` 里，Enter 复制。通知不会自己往剪贴板里放东西。

**发**
- 先复制文件（资源管理器里 Ctrl+C），再输入 `传 `：每个设备一行，写着要发什么，选好按 Enter。文件多时大小先显示“正在统计…”，数完自己更新；网络位置上的文件只数个数，不看大小（睡着的 NAS 要好几秒才答）。
- 或者在 Win顺 的搜索结果上右键 → **用局域网发送…**，多选也行。
- 在剪贴板历史里右键 → **用局域网发送…**，再选设备，也支持多选。短文字直接发送，超过 64 KB 的文字作为文件发送；图片保留原格式，混合选择各自作为文件，不改动系统剪贴板。需要 Win顺 中提供此菜单的版本及局域网传输插件 1.0.1 或更新版本。
- 在 `传 ` 后面打字，Enter 就把这段文字发过去；Ctrl+Enter 发剪贴板里的文字（剪贴板刚换过内容就先不发，让你看一眼）。
- 对方点了接收才开始发。发送中那一行 Enter 是“隐藏”（窗口收起，照样在发），Ctrl+Enter 才是取消。发完以后那一行写着结果：发成了 Enter 再发一次，没发出去 Enter 重发。
- 一个设备都没找到时，那一行写着这台电脑的 IP：和手机的 IP 比一下，前三段不一样多半就不在同一个网络（1.0.11）。

**安全**：每次接收都先问你；卡片上的“自动接收”默认关着，打开以后发来的文件不再问、直接收下（收完照样有通知），同一网络里的任何设备都能发过来，只适合信得过的网络，可以配合接收密码用。Windows 把网络设成“公用”时（咖啡馆、机场），先不接收；在 `传` 里说明原因，家里或公司的网络按一下 Enter 就在这个网络上接收（只记住这一个）。这台电脑哪里都收不到、原因就是网络被设成“公用”时（手机找不到这台电脑最常见的原因），Win顺 还会弹一次通知说明，点一下就到 `传`；每个网络只提醒一次。只是其中一个网络是公用的（比如 Wi-Fi 能收、网线是公用网络）时，状态照常，下面另有一行说那个网络上收不到。卡片上可以设接收密码。通知标题先写发生了什么，再写对方的名字（最多 20 个字），别人改名字冒充不了系统提示。连接是加密的（TLS），对方的身份用证书指纹核对。安装版会在 Windows 防火墙里加一条只对本地子网开放的规则（TCP 53317–53320、UDP 53317），卸载时删掉。这台电脑上也开着 LocalSend 时，它用 53317，插件用 53318；LocalSend 关了以后，没在传东西的时候换回 53317。

---

The default destination follows the current Windows Downloads folder. If the directory is missing and its parent location is available, it is created when receiving a file.

Clipboard history also has **Send over LAN…**: choose one or more entries, then a device, without changing the system clipboard. Short text goes as a text message; text over 64 KB goes as a file. Images keep their original format, and mixed selections go as files. Requires a WinShun version with this menu and LAN transfer plugin 1.0.1 or newer.

An official optional resident C++ plugin requiring WinShun 0.17.0 or later. Choose **Install and enable** in Settings → Plugins → Library and review its permissions; its card under Installed lets you change the device name and other settings. It sends files and text to and from phones and computers on the same network that run LocalSend — no server, no account. Incoming transfers are asked about unless "Accept automatically" is turned on in its card (off by default; then anything sent from the same network is taken without the question, so use it only on networks you trust, with a PIN if you like) (a notification, then Enter or Ctrl+Enter in `ls `; one that comes in while `ls ` is open goes on top with the keyboard left where it was, and its row says "Press ↑ to pick it, then Enter accepts"); files land in Downloads (or the folder you choose) without overwriting, with the "from the internet" mark. When that folder cannot be reached (a USB disk pulled out, a share gone), requests are refused with "save location unavailable" and `ls ` says so. Up to 10,000 files at once. Text messages are listed in `ls ` (Enter copies); their notification opens `ls ` and never puts anything on the clipboard by itself. To send, copy files and type `ls `, or right-click results → Send over LAN…; words typed after `ls ` go as text, and Ctrl+Enter sends the clipboard's text unless it changed since the row was shown. Sizes are counted on the side ("Counting…"); files on network shares are counted, not looked at. While a transfer runs, Enter hides the window; afterwards its row says how it ended, and Enter sends the same again. When no device is found, the row shows this PC's IP address to compare with the phone's. On a network Windows calls public it does not receive until you allow that network in the list; when only one of several networks is public, the status stays and a row below names that network. When that is the only reason nothing can be received anywhere (the usual reason a phone does not find this PC), one notification says so, once for each such network, and its click opens the list. Notification titles put what happened first and the other device's name (at most 20 characters) after it. The installer adds a firewall rule for the local subnet only (TCP 53317–53320, UDP 53317), removed on uninstall. With LocalSend also running on this PC, it keeps 53317 and the plugin takes 53318, going back to 53317 between transfers once LocalSend has quit.
