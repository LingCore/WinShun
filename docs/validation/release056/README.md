# 0.56.0 验证记录

正常推送（`-Push Normal`）。GitHub 网页登录仍不可用，全程用本机 `gh` 保存的令牌。

版本内容（0.55.0 之后，都已在 main 上）：

- 剪贴板简洁样式（b767609f）。验证见 `docs/validation/clipboard-simple-look`。
- 搜索语法点一下就有，#516（41b1e6fa）。
- 没找到时说哪个盘没收录（cb636ada），第一次建索引没东西可读时不再一直“正在建立索引”（f0c08d95）。
- 插件跟着 Win顺 一起更新、换版本不等重启（b411d165）。
- 公式在剪贴板历史里就是公式，#514（e3d87954）。验证见 `docs/validation/formula-history-514`。
- 长截图自动滚动管理员程序，#517（53e6799f）；结束进程改成 C++（faa7b88d）。
- 设置写在后台，锁住不再卡界面（2bc0fbe0）。
- 截图的几处修复 #518 #519 #521（023d0e03、172c98be、9a1f8adc），#520 的探针（b9bc8ba9）。验证见 `docs/validation/capture-1130`。
- 插件启动被拦时说是谁拦的（96ff2bf4）、复制的截图存 .bmp 不再黑，#497（3a6370ac）、手势设置的标签页（87d7a042）。
- 收藏的插件功能越开越多（dcf6f246）：`tst_pluginfavoritereopen` 改前 2→3→4 个，改后一直 1 个。
- 英文界面里剩下的 17 处“Win顺”改成 WinShun（c9a49a90，只改译文）。

另一个会话在分支 `content-index-pause`（f1ab047b）做的“内容索引暂停/继续”没有合进这一版。

## 自动测试

改版本号后 `build\release` 重编通过。只跑这次改动涉及的 25 项，全部通过：

`tst_encoding`、`tst_pluginkeywords`、`tst_shortcutpanel`、`tst_unindexeddrives`、`tst_pluginfavoritereopen`、`tst_aisettings`、`tst_settings`、`tst_capturesettings`、`tst_capture`、`tst_annotate`、`tst_stitch`、`tst_annotmodel`、`tst_appearance_1`、`tst_clipimage`、`tst_securitysetup`、`tst_inistore`、`tst_movedplugins`、`tst_pluginupdates`、`tst_gesturepad`、`tst_kill`、`tst_core`、`tst_clipboard`、`tst_plugin`、`tst_updater`、`tst_scoopinstall`。

- `tst_clipimage` 碰真剪贴板的几项要提权才跑，打包时没有提权，这几项跳过；3a6370ac 提交前提权跑过 34/34、0 跳过。
- 剪贴板窗口的离屏检查 `--preview-results <dir> --clipboard-send`（不在 ctest 里）单独跑过，0 条警告，含简洁样式的检查。

`tools/verify-installer.ps1`：6 项全过（打包时自动运行，含增量安装程序）。安装脚本这一版改过（去掉结束进程旧的 PowerShell 文件），所以这一项是必须的。

## 安装和升级

- `tools/verify-installed-upgrade.ps1 -Mode InApp`：本机装的 0.55.0 通过软件内更新升到 0.56.0，用时 56.7 秒，走的是增量包 `WinShun-0.56.0-x64-delta-from-0.55.0.zip`（8.9 MB）。更新后服务在运行，两个进程都没有提升权限，自启任务不变，剪贴板历史的校验值不变；设置文件从 10281 字节变成 10309 字节（新版写入了“自动更新插件”的 `[Update] Plugins` 等新键）。装好的 `WinShun.exe`（444ee1ff…）和打包目录里的相同。结果见 [inapp-upgrade.json](inapp-upgrade.json)。
- 增量包三个（从 0.55.0、0.54.0、0.53.0），脚本各自还原比对过，8.9–9.6 MB；安装包 41.1 MB。
- 升级后本机的截图与录屏仍是 1.1.45：安装包带的那份只给第一次使用的向导装，已装的从插件库更新；1.1.46 多要 `elevated`，不会自动更新，要用户在设置里点更新、同意一次（`Updates.cpp` 的 `asks for more`）。发布说明按这个写。
- `src/updater` 这一版没有改，没有跑便携版；向导页面和安装模式没有改，没有跑向导和“只为我安装”的升级。

## 海报

新增两张，放进 `docs/截图.md`：

- `docs/images/clipboard-simple.jpg`（“剪贴板，简洁样式”）放在剪贴板历史一组：`--clipboard-send --simple-poster` 在临时历史里放一天的复制（回复、会议纪要、公式、地址、截图里的图表、链接、一行 SQL），打开简洁样式拍真实的剪贴板窗口，拍前把指针移出列表，免得被选中的那一行旁边还有一行显示悬停。
- `docs/images/search-syntax.jpg`（“搜索语法，点一下就有”）放在搜文件一组：`--shortcut-panel` 里 ⓘ 卡片的第二页。

都由 `tools/screenshots/release056.py` 在 `--scale 2` 下拍、导出。剪贴板那一轮里真鼠标的几项检查在 100% 的屏幕上按 2 倍缩放点不中（`--scale 2` 才有，按屏幕本身的缩放跑是 0 条警告），脚本把它们记为已知警告；搜索语法那一轮第二次拍时有两条计时警告（按住 Ctrl 的提示、新行 461 ms），第一次拍时没有，打包时的 `tst_shortcutpanel` 也通过。

## 插件库

用 `build\release` 里 ninja 记下的真实输入（源文件加编译时读到的头文件）对照 v0.55.0 到这次的改动：

| 插件 | 版本 | 变了什么 |
|---|---|---|
| 截图与录屏 winshun.capture | 1.1.46 | `elevated`（#517，`minWinShun` 0.23.0）、#519、#521、#514 的公式样子、设置在后台写；编进去的 `ClipImage`（#497）在插件里没有行为变化 |
| 图片文字搜索 winshun.ocr-search | 1.0.39 | 设置和窗口大小在后台写；`minWinShun` 0.56.0 |
| 开发工具 winshun.devtools | 1.0.14 | 编进去的共用代码（剪贴板存储、索引、搜索）；`minWinShun` 0.56.0 |
| 鼠标手势 winshun.gestures | 2.3.2 | 设置窗口的标签页（87d7a042） |
| 结束进程 winshun.kill（随 Win顺 自带） | 2.0.0 | 改成 C++ 的 `WinShunKill.exe`；权限 `processes` 换成 `elevated`、`ui`。插件库里只是展示用的条目（`bundled`），把它加进插件库工具的官方原生白名单 |

其余 13 个源码没变，不升版。五个包都用插件库的 `check_package` 按官方原生包查过，0 个错误；除截图与录屏多了 `elevated`、结束进程换了权限外，权限和插件库现有条目相同（插件库把带说明的权限按名字记）。

## 发布后核对

- GitHub Release v0.56.0（标签提交 3739de41）是最新正式版，8 个附件的 SHA256 和 `SHA256SUMS.txt` 一致。发布时按同一提交重新构建打包：`WinShun.exe` 仍是 444ee1ff…，三个增量包和测试时的逐字节相同；安装包、便携包、离线安装包因重新打包，校验值和第一次打包的不同，以 Release 上的为准。`verify-installer` 发布时又跑了一遍，6 项全过。
- lcstp.com 两个接口都回 v0.56.0：安装包 43089889 字节、便携包 60398626 字节，`digest` 和 `SHA256SUMS.txt` 一致，第一个镜像是 cnb.cool；`body` 有 `winshun-delta` 一行，没有 `winshun-push now`（正常推送）。
- CNB 镜像 8 个文件，从 cnb.cool 不带令牌下回的 `SHA256SUMS.txt` 和 GitHub 的相同。Scoop 清单 9ec3674b 指向 0.56.0 便携包，hash 一致。
- 插件库 337d97b：五个条目的版本、权限和包的 SHA256 与本地一致，线上 index 的签名用 `sign_index.py verify` 验过（ws-index-2026a）。
- #497 #514 #516 #517 #518 #519 #521 回复并关闭；#520 回复说明这一版没修、等诊断日志，保持打开。

## 没有覆盖的

- 插件跟着 Win顺 一起更新：这条路在旧版本里跑，0.55.0 → 0.56.0 走不到，要等下一版从 0.56.0 升级时才实测。`tst_pluginupdates`、`tst_updater` 覆盖了下载、换上和闲着时替换。
- 截图与录屏在插件卡片上确认管理员权限、再自动滚动管理员程序的整条流程没有在真机上点过；提权运行插件预览和 `tst_movedplugins` 覆盖了启动和更新时的权限询问。
- 公式样子（#514）没有用真实的公式识别模型跑过（这台电脑没装 115 MB 的模型），由离屏预览和单元测试覆盖。
- #497 没有按报告人那样在 Directory Opus 里粘贴再用 FastStone 打开；24 位 CF_DIB 由提权的 `tst_clipimage` 核对。
- #520 按下就出现白块，原因还没找到，这一版没有修，issue 保持打开。
