# 0.57.0 验证记录

正常推送（`-Push Normal`）。GitHub 网页登录仍不可用，全程用本机 `gh` 保存的令牌。用户说这一版“不用怎么测试，很多已经测过了”：测试只跑这一版改到的几项，各功能分支合并前各自的验证见它们的提交说明。

版本内容（0.56.0 之后，都已在 main 上）：

- 内容索引暂停 / 继续（f1ab047b）、只在电脑空闲时建立索引（5c96c5ed），合并 51c72354。提交说明里有 `tst_core` 的 `contentIndexerUserPause`、`contentIndexerIdleOnly` 等和设置页 100% / 125% 深色 / 175% 的离屏检查。
- 索引服务只看自己的程序和文件夹，接管 `%ProgramFiles%\WinShun Service`（9d7398c6，#424 #426 #504）；盘的根目录不再被当成问题（df4c643f）。
- 本地模型 1.1.0、翻译 2.6.0、按意思找 1.3.0 和插件卡片按钮的 `statusCards` / `statusCopy`（a3ae3577..fce6fc32），使用说明的“AI 与模型”（fef0ad28）。
- 按意思找说清为什么没有文件可建索引（b7aa6e05，另一个会话在打包之后加进来，按意思找仍是 1.3.0）：那个会话跑了 `tst_core` 的 `contentDisksNoneWhenWalked`、`tst_mcp` 的 `recentAndFolder`、`tools/verify_semantic_empty.py`（9/9，改前 8 项错 7 项）和 `tools/verify_semantic_keep.py`。
- 少做的安全工作（合并 8066ba00）：`elevated` 插件从自己的文件夹运行、没有确认副本（e5f664bb）；普通插件的作业只管随 Win顺 结束和内存上限（175074a0）；Win顺 自己的插件不问、没审核的原生插件安装时确认一次（f0639fd2）；去掉打开策略（0265ae5e）；预览 `--real`（83edd5df）。

## 自动测试

改版本号后 `build\release` 整体重编通过。只跑这一版改到的几项：第一次打包 10 项，加进 b7aa6e05 后重新打包时多跑 `tst_mcp`，都全部通过：

`tst_encoding`、`tst_aisettings`、`tst_movedplugins`、`tst_pluginupdates`、`tst_translate`、`tst_localmodel`、`tst_semantic`、`tst_plugin`、`tst_updater`、`tst_scoopinstall`、`tst_mcp`。

`tst_core`、`tst_service`（要管理员）、`tst_numberhints` 这一版也改过，由各自的分支在提交前跑过，打包时没有再跑。

`tools/verify-installer.ps1`：6 项全过（打包时自动运行，含增量安装程序）。安装脚本这一版没有改。

## 安装和升级

- 先用 `-Mode Setup` 把本机装回发布的 0.56.0 安装包（`8c138655…`，38.6 秒），作为升级的起点。
- `tools/verify-installed-upgrade.ps1 -Mode InApp`：0.56.0 通过软件内更新升到 0.57.0，用时 52.5 秒，走的是增量包 `WinShun-0.57.0-x64-delta-from-0.56.0.zip`（8.2 MB）。更新后服务在运行，两个进程都没有提升权限，自启任务不变，剪贴板历史的校验值不变，设置文件大小不变。装好的 `WinShun.exe`（12b991df…）和打包目录里的相同。结果见 [inapp-upgrade.json](inapp-upgrade.json)。
- 上面这次升级用的是第一次打包（32199c6f）。加进 b7aa6e05 后从同一目录重新打包，更新程序和安装脚本都没有改，没有再跑一遍软件内更新；用 `-Mode Setup` 把本机装成重新打包的安装包（11.2 秒），装好的 `WinShun.exe`（15b79c75…）和打包目录里的相同，服务、自启任务、两个进程的权限、剪贴板历史都和装之前一样。
- 增量包三个（从 0.56.0、0.55.0、0.54.0），脚本各自还原比对过，8.2–9.5 MB；安装包 41.0 MB。
- `src/updater`、向导页面和安装模式这一版没有改，没有跑便携版、向导和“只为我安装”的升级。

## 海报

新增一张，放进 `docs/截图.md` 的“任务栏、AI 助手和本地模型”一组：

- `docs/images/local-model.jpg`（“本地模型，内容不出本机”）：`tools/screenshots/release057.py` 用 `--preview-plugins --real winshun.localmodel` 拍发布构建里的插件本身，真实宿主运行它，卡片上的“就绪”和两个按钮是插件自己报的；对话模型和嵌入模型用同样大小的稀疏文件算作已下载（不加载），插件用自己的端口，不碰正在运行的 Win顺；打开模型菜单，裁到插件卡片那一块。`--scale 2`，0 条警告。

暂停建内容索引、只在空闲时建立没有拍：一个是开关下的一行，一个是行为。

## 插件库

用 `build\release` 里 ninja 记下的真实输入（源文件加编译时读到的头文件）对照 v0.56.0 到这次的改动：

| 插件 | 版本 | 变了什么 |
|---|---|---|
| 本地模型 winshun.localmodel | 1.1.0 | 卡片上的和它对话、复制接口地址，四个新模型，下载前的内存提醒，删除没在用的模型 |
| 翻译 winshun.translate | 2.6.0 | 没填密钥时先用本地模型，卡片上的获取密钥 / 就用本地模型 |
| 按意思找 winshun.semantic | 1.3.0 | 用本地模型、等向量模型时的提示和按钮；没有文件可建索引时说清原因（b7aa6e05） |
| 截图与录屏 winshun.capture | 1.1.47 | 说明里去掉在卡片上确认；编进去的 `win32::userAway` |
| 图片文字搜索 winshun.ocr-search | 1.0.40 | 编进去的共用代码（内容索引、索引服务、服务位置、win32）；`minWinShun` 0.57.0 |
| 开发工具 winshun.devtools | 1.0.15 | 同上；`minWinShun` 0.57.0 |
| 鼠标手势 winshun.gestures | 2.3.3 | 编进去的共用代码 |
| 资源管理器标签页 winshun.explorer-tabs | 1.1.8 | 说明里去掉在卡片上确认；`minWinShun` 0.57.0（随版本号生成） |

其余 9 个源码没变，不升版。八个包都用插件库的 `check_package` 按官方原生包查过，0 个错误、0 个警告；权限按名字和插件库现有条目相同。

## 发布后核对

- GitHub Release v0.57.0（标签提交 d9d5f1c2）是最新正式版，8 个附件的 SHA256 和 `SHA256SUMS.txt` 一致。发布时按同一提交重新构建打包：`WinShun.exe` 仍是 15b79c75…（和本机装的相同），三个增量包和测试时的逐字节相同；安装包、便携包、离线安装包因重新打包，校验值和打包时的不同，以 Release 上的为准。`verify-installer` 发布时又跑了一遍，6 项全过。
- lcstp.com 两个接口都回 v0.57.0：安装包 43018049 字节、便携包 60283967 字节，`digest` 和 `SHA256SUMS.txt` 一致，第一个镜像是 cnb.cool；`body` 有 `winshun-delta` 一行，没有 `winshun-push now`（正常推送）。
- CNB 镜像 8 个文件，脚本从 cnb.cool 不带令牌下回核对过。Scoop 清单 546382f9 指向 0.57.0 便携包，hash 一致。
- 插件库 f9fc021：八个条目从 d9d5f1c2 构建，线上 index 的版本、包的 SHA256、大小、权限和 `minWinShun` 与本地条目一致，签名用 `sign_index.py verify` 验过（ws-index-2026a）。
- #424 #426 #504 早已关闭，各回复一句：0.57.0 起不用复制命令，直接能装上索引服务。
## 没有覆盖的

- 插件跟着 Win顺 一起更新：升级实测时插件库里还没有这一版的插件，所以这次升级没有带插件，这条路仍没有在真机上走过一遍。`tst_pluginupdates`、`tst_updater` 覆盖了下载、换上和闲着时替换。
- 截图与录屏、资源管理器标签页在 Win顺 以管理员身份运行时直接以管理员身份运行（没有确认副本）：没有在真机上以管理员身份启动 Win顺 试过，由 `tst_plugin` 覆盖。
- 新加的四个大模型只核对过网址、大小和 GGUF 架构，没有下载下来加载过。
- 索引服务在 Program Files 或 C 盘权限改过的电脑上安装：由 `tst_core` / `tst_service` 覆盖，没有在这样一台真机上装过。
