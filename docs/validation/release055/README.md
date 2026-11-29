# 0.55.0 验证记录

正常推送（`-Push Normal`）。GitHub 网页登录仍不可用，全程用本机 `gh` 保存的令牌。

版本内容（0.54.0 之后，都已在 main 上；本地和远端都只有 `main`，没有要合并的分支）：

- PR #511（hhuimie）打开即直达的延迟：合并提交 1d75874a（没有带贡献者的 `.github` 工作流），之后 3026aaf5 让等待期间点一下鼠标也取消、行文改得更直白。
- #513 粘贴某些程序交出的文字时 Qt 崩溃（2ca06ada）。验证见 `docs/validation/issue-513-paste-crash`。
- 插件的功能可以收藏（9c4de08a、7db9cef6）。验证见 `docs/validation/plugin-favorites`。
- 翻译 2.5.1（56b962ee、c7f389d3）。验证见 `docs/validation/translate-busy-and-setup`。
- 底栏的等待改到分隔线上（656721c6）。验证见 `docs/validation/footer-status-wait`。
- 闲着时少写索引（be128a57、73c7929f）。验证见 `docs/validation/index-save-idle`。
- 第一次建索引（24bda40b）、第一次建内容索引（b70baee5、0bbb1f07、f6224e0e）、刚保存的文件按内容几秒可搜（7189e976、260ba049）：实测见下。

## 本轮的速度和内存实测

这台电脑：Windows 11 26200，一块 NVMe 上 C/D/E/F 4 个 NTFS 分区，约 307 万项。

| 项目 | 之前 | 之后 | 怎么测的 |
|---|---|---|---|
| 第一次建文件索引（经索引服务） | 3.0 s，峰值提交内存 244 MB | 2.2–2.4 s，158 MB | `wsbench --service`，新的空索引；流式读 MFT 与原来的整树读法在 4 个分区上逐项一致 |
| 索引服务批量读文件（E:） | 550 MB/s | 1070 MB/s | 以 SYSTEM 在会话 0 里跑（临时计划任务，`wsbench --bulk-fetch`）；`--console` 在会话 1 里看不出会话 0 的降频 |
| 4 个分区批量读一遍 | 18.1 s，服务 CPU 23 s | 11.8 s，6 s | 同上 |
| 第一次建内容索引 | 21.5 s | 16 s | 同上，`--service --content` |
| 保存后按内容搜到 | 最长 15 分钟（下一轮） | 2.5 s（原地写、改名保存都是） | `tst_core contentFollowsSavesWithLiveJournal`，`WINSHUN_TEST_REAL_VOLUMES=1`、提权，在 C: 上真写 |

内容索引那一段的峰值内存仍约 370–390 MB（64 MB 读取队列加读取线程、写盘合并）；试过 32 MB 队列和更少的读取线程，速度掉得多，没有采用。

**全部** 的自动内容补充直接读刚保存的文本：最新的 16 个、每个不超过 1 MB、大小已知（已关闭）、不隐藏也不在 AppData/系统/程序目录。`tst_core contentAutoSearchReadsFreshText` 改前 0/2 找到；`--preview-results <dir> --search-workload` 全部检查通过，没有拉起 `WinShunExtract.exe`。

## 自动测试

改版本号后 `build\release` 全量重编通过。只跑这次改动涉及的 12 项，全部通过：

`tst_encoding`、`tst_clipboardtext`、`tst_numberhints`、`tst_settings`、`tst_translate`、`tst_core`（真实卷那一项默认跳过，单独提权跑过）、`tst_service`、`tst_favorites`、`tst_savedue`、`tst_plugin`、`tst_dialogbarvisibility_gpu`、`tst_dialogbarvisibility_software`（后两项打包时的正则没有匹配上，打包后单独补跑）。

`tools/verify-installer.ps1`：6 项全过（打包时自动运行，含增量安装程序）。

## 安装和升级

- `tools/verify-installed-upgrade.ps1 -Mode InApp`：本机装的 0.54.0 通过软件内更新升到 0.55.0，用时 47.5 秒，走的是增量包 `WinShun-0.55.0-x64-delta-from-0.54.0.zip`（8.6 MB）。更新后服务在运行，两个进程都没有提升权限，自启任务不变，设置文件大小和剪贴板历史的校验值不变，装好的 `WinShun.exe`（ddce9ab3…）和打包目录里的相同。结果见 [inapp-upgrade.json](inapp-upgrade.json)。
- 增量包三个（从 0.54.0、0.53.0、0.52.0），脚本各自还原比对过，8.6–9.3 MB；安装包 40.9 MB。
- 索引服务和客户端之间的协议这一版加了一档（共享内存传文件内容）。安装包和软件内更新同时换掉两边；旧的 0.54.0 服务遇到新客户端时退回原来的分段传法。提权跑的 `tst_service` 两条路都走过（同一批 88 个文件，29.5 MB 经共享内存、0 MB 经共享内存各一遍）；打包时 ctest 里的 `tst_service` 没有提权，这几项跳过。
- 安装程序、更新代码这一版没有改，没有跑便携版、向导和“只为我安装”的升级。

## 海报

新增 `docs/images/plugin-favorites.jpg`（“插件的功能，收藏起来”），放进 `docs/截图.md` 的收藏夹一组：`tools/screenshots/release055.py` 用 `--preview-settings --plugin-favorite` 离屏渲染真实设置窗口的收藏夹页，列出六个官方插件的功能（截图翻译、识别屏幕文字、贴图、现在小休、全部取消置顶、打开上次的标签页），各带插件自己的标题、图标和关键词。拍这张时预览先把测试用的收藏（这台电脑的临时文件夹、程序自己的路径）拿开，拍完放回，所以图里没有这台电脑的路径。

打开即直达的延迟只是字母直达下面的一个数字框，没有海报。

## 插件库

用 `build\release` 里 ninja 记下的真实输入（源文件加编译时读到的头文件）对照 v0.54.0 到这次的改动。插件 SDK 头文件 `winshun.h` 只多了一个默认关的字段，单靠它不改变任何插件，不升版。

| 插件 | 版本 | 变了什么 |
|---|---|---|
| 截图与录屏 winshun.capture | 1.1.45 | 功能可收藏；编进去的 `ClipboardTextMime`（#513）；主题开关的 `Qt.font({})` 警告。安装包附带的是同一份源码 |
| 休息提醒 winshun.break | 1.1.5 | 功能可收藏 |
| 窗口置顶 winshun.topmost | 1.1.1 | 功能可收藏；窗口各用自己的 id，列表不再只剩一个 |
| 资源管理器标签页 winshun.explorer-tabs | 1.1.7 | 功能可收藏；没有可恢复的标签页时说明；`minWinShun` 随构建为 0.55.0 |
| 翻译 winshun.translate | 2.5.1 | 打字停 0.5 s 再请求、429 每秒重试最多 8 次、卡片两步和自动测试 |
| 图片文字搜索 winshun.ocr-search | 1.0.38 | #513；英文“清空”；`minWinShun` 0.55.0 |
| 开发工具 winshun.devtools | 1.0.13 | #513；`minWinShun` 0.55.0 |
| 鼠标手势 winshun.gestures | 2.3.1 | 手势设置窗口 #513 |

八个包的权限与插件库现有条目逐项相同（插件库把带说明的权限按名字记）。

## 没有覆盖的

- 插件功能的收藏没有在真实搜索框里右键收藏、再点开过：官方插件的功能会动到桌面（截图、置顶、休息全屏）。收藏、显示、执行的路径由 `tst_favorites`、`tst_plugin` 用真插件进程覆盖，设置页由离屏预览核对。
- 翻译 2.5.1 没有用真实的智谱密钥试过；429 的重试由 `tst_translate` 用假服务器覆盖。
- 刚保存的文件只在 C: 上实测；D/E/F 走同一套变更日志代码，没有逐盘测。
- 打开即直达的延迟由 `tst_numberhints`、`tst_settings` 和贡献者的测试覆盖，没有在真实对话框里掐表。
