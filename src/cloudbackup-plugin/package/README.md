# 云备份 · Cloud Backup

在设置 → 插件 → 插件库安装（1.2.0 需要 Win顺 0.54.0 或更新）。它把 Win顺 的设置备份传到你自己的云端：WebDAV 服务器（坚果云、Nextcloud、群晖等 NAS、alist），或 GitHub 私有仓库，两种可以同时用。

备份的内容和“设置 › 常规 › 备份 › 导出备份”一样：设置、收藏、对话框固定项、网页图标、第三方插件和所有插件的设置（官方插件库里的插件只记清单和配置，恢复时自动从插件库重装，备份包不再因大插件超过 50 MB）。索引、剪贴板和搜索历史不在里面。插件的密码和 API 密钥平时留在 Windows 凭据管理器；在 **设置 › 常规 › 备份** 打开“备份插件的密码和密钥”、设一个备份密码后，它们用这个密码加密后一起进备份，这个插件拿到的只是密文。

## 怎么用

1. 打开插件卡片，填 WebDAV 或 GitHub（见下），没填之前不联网。卡片上有一行状态和两个按钮：“立即备份”，和“测试连接”（会实际校验 WebDAV 协议、建好目标目录并做一次极小的写入再删除测试，确认能正常备份，不传备份文件；GitHub 会核对私有仓库和写入权限；连不上直接写明阶段与原因）。连上后状态写着每处有几份备份、最新的是什么时候，“测试连接”换成“查看备份”；打包、上传和下载时卡片上会显示实时进度条。
2. 之后不用管：Win顺 启动两分钟后检查一次，以后每半小时一次，设置变了才上传。每个地方为每台电脑保留最近 10 份（可改），更旧的自动删掉。关掉“自动备份”就只在你点“立即备份”时备份。
3. 在搜索框输入 `cloud`（或 `云备份`）加空格：最上面是每个云端的状态和备份份数，Enter 立即备份；下面是云端已有的备份，写着时间和来自哪台电脑：
   - **Enter 恢复**：下载后打开 Win顺 的 **设置 › 常规 › 备份**，选恢复哪些内容——设置、搜索的位置、收藏、插件、密码和密钥（要输入备份密码）。别的电脑的备份默认不恢复“搜索的位置”，免得换上那台电脑的盘和文件夹。点“恢复并重启”，Win顺 先把现在的设置在本机存一份（数据文件夹的 `backups`），然后重启换上选中的部分。
   - **Ctrl+Enter 存到本机**：存进「下载」文件夹并在资源管理器里选中，想长期留着或以后用“从备份恢复”都行。
   - **Shift+Enter 删除**：再按一次 Enter 确认才从云端删掉，按到“不删除”就回到列表。

自动备份失败时会弹一条通知，同一个原因只提醒一次。

## 多台电脑同步

1.3.0 起（要带“多台电脑同步”的 Win顺），几台电脑的收藏和设置可以通过同一个云端保持一致：每台电脑都装这个插件、填同一个 WebDAV 或 GitHub 仓库，再打开 **设置 › 常规 › 备份 › 多台电脑同步**。本机有改动大约半分钟内传上去，别的电脑的改动每 3 分钟取一次。合并在 Win顺 里做，插件只负责传文件（云端多出的 `WinShun-sync-….json`，每台电脑一个）。和“自动备份”开关无关。

## WebDAV

- **服务器地址与备份目录**：服务器地址可直接填 WebDAV 根地址（坚果云填 `https://dav.jianguoyun.com/dav/`，AList/NAS 填带 `/dav/` 的地址）或具体文件夹；备份目录留空时直接用该地址（坚果云 `/dav/` 根目录会自动放进 `WinShun` 子目录），也可填子目录（如 `WinShun`、`Backups/WinShun`），多层不存在的目录会自动逐级创建。AList 需指向已挂载的网盘子目录，不能直接往虚拟根目录 `/dav/` 写入文件。
- **用户名、密码**：坚果云要在“账户信息 › 安全选项 › 第三方应用管理”里生成“应用密码”，不是登录密码。支持 Basic 与 Digest 认证；遇临时限流（429/503）会自动退避重试。
- 尽量用 `https://`。`http://` 只适合家里的 NAS：密码在网络上没有加密。

## GitHub

- **仓库**：写成 `用户名/仓库名`，或直接贴仓库网址。**必须是私有仓库**：备份里有你的设置和收藏的路径，发现仓库是公开的就不上传。
- **令牌**：在 GitHub › Settings › Developer settings › Fine-grained tokens 新建，只选这一个仓库，Repository permissions 里把 Contents 设成 Read and write。
- 备份放在仓库的 `WinShun` 文件夹里，一份备份一次提交；单份最大 50 MB（官方插件只记清单不打程序包，一般不到 1 MB）。删掉的旧备份仍留在仓库的提交历史里，装了很多体积大的第三方插件时更适合用 WebDAV。
- 访问 `api.github.com` 走系统代理。

## English

Install from Settings → Plugins → Plugin library (1.2.0 needs Win顺 0.54.0 or later). It keeps Win顺's settings backup in your own cloud: a WebDAV server (Nextcloud, a NAS, alist, 坚果云) or a private GitHub repository, either or both.

A backup holds what Settings › General › Backup › Export holds: the settings, favorites, dialog pins, web shortcut pictures, third-party plugins and every plugin's settings (official library plugins are recorded by ID and reinstalled from the library on restore, keeping backups small). No indexes, no clipboard or search history. The plugins' passwords and API keys stay in Windows Credential Manager, unless you switch on "Back up the plugins' passwords and keys" under Settings › General › Backup and set a backup password: then they go into the backup encrypted with it, and this plugin only ever sees the encrypted bytes.

Fill in the plugin's card; nothing is sent before that. Its card has a status line with Back up now and Test connection (verifies WebDAV protocol, directory creation and write/delete access with a tiny probe file, or private repository write access on GitHub); once reached, it says how many backups each place has and the newest, and Test connection turns into Show backups. A live progress bar appears while packing, uploading or downloading. Win顺 then checks two minutes after start and every half hour, and uploads only when the settings changed. The newest 10 backups of each computer are kept at each place.

Since 1.3.0 it also carries settings sync between your computers (a Win顺 with "Sync between computers"): install it on each, fill in the same WebDAV folder or GitHub repository, and turn on Settings › General › Backup › Sync between computers. A change goes up within about half a minute, the others' are fetched every 3 minutes. Win顺 does the merging; the plugin only moves one `WinShun-sync-….json` per computer.

Type `cloud` and a space: the first rows show each place and how many backups it has (Enter backs up now), the rows below are the backups there with their time and computer:

- Enter restores: the backup is downloaded and Settings › General › Backup asks what of it to restore (the settings, the places searched, favorites, plugins, passwords and keys with the backup password; the places are off for a backup of another computer). "Restore and restart" saves the present settings on this computer first (`backups` in the data folder).
- Ctrl+Enter saves it into Downloads and selects it in File Explorer.
- Shift+Enter removes it from the cloud, once Enter confirms.

- WebDAV: the server or folder address, an optional subfolder (nested folders are created automatically; Jianguoyun's `/dav/` root defaults to `/dav/WinShun/`), a user name and a password (Basic and Digest supported); some services want an app password. "Test connection" verifies protocol, directory creation, and write/delete access with a tiny temporary probe file. Prefer `https://`.
- GitHub: `owner/name` of a **private** repository (nothing is uploaded to a public one) and a fine-grained token for that repository with Contents: read and write. Backups go to the `WinShun` folder, one commit each, 50 MB at most; removed backups stay in the history.
