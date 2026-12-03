# 0.54.0 验证记录

正常推送（`-Push Normal`）。GitHub 网页登录仍不可用，全程用本机 `gh` 保存的令牌。

版本内容（0.53.0 之后，都已在 main 上，没有要合并的分支；本地和远端都只有 `main`）：

- PR #508（hhuimie）打开即直达：合并提交 ce2a8f02，之后 13110c50 重做、885939f6 修了对话框搜索栏在真实对话框里字母不出来的先后问题。验证见 `docs/validation/gaps-1128`。
- #502 恢复时选内容、插件的密码和密钥加密进备份、云备份 1.2.0（14531722、b45b3882、24c2917a）。验证见 `docs/validation/issue-502`。
- #510 截图层比屏幕多一像素被压缩而发糊（e8586696、1d55c9f2、e8725037、16158dec）。验证见 `docs/validation/issue-510`。
- 收藏图标最多显示行数、翻译 2.5.0 免费上手、卡片按钮 `statusLinks`（b0d37206、920570d0、671a9f36）。验证见 `docs/validation/favorite-lines-free-translate`。
- 测试修正：`tst_shortcutpanel` 两项过时检查（1304a94d）、`tst_shelllaunch` 对话框焦点用例（dec97e27）。

## 自动测试

改版本号后 `build\release` 全量重编通过。只跑了这次改动涉及的 33 项，全部通过：

`tst_encoding`、`tst_shortcutpanel`、`tst_letterjumpopen`、`tst_letterjumpopen_settings`、`tst_searchnavigation`、`tst_shelllaunch`、`tst_numberhints`、`tst_aisettings`、`tst_settings`、`tst_capture`、`tst_capturesurface`、`tst_captureui_{1,1.25,1.5,1.75,2}` 及各自的 `_d3d11_` 版、`tst_captureui_idle_graphics`、`tst_droppiefavorite`、`tst_onnxruntime_cmake`、`tst_translate`、`tst_backupservice`、`tst_cloudbackup`、`tst_clipboard`、`tst_favorites`、`tst_backup`、`tst_plugin`、`tst_clipbackup`、`tst_dialogbarsuggestions`。

0.53.0 时失败的 `tst_shortcutpanel` 两项（过时的检查，1304a94d 已改）这次通过。

`tools/verify-installer.ps1`：6 项全过（打包时自动运行，含增量安装程序）。

## 安装和升级

- `tools/verify-installed-upgrade.ps1 -Mode InApp`：本机装的 0.53.0 通过软件内更新升到 0.54.0，用时 46.5 秒，走的是增量包 `WinShun-0.54.0-x64-delta-from-0.53.0.zip`（8.4 MB）。更新后服务在运行，两个进程都没有提升权限，自启任务不变，剪贴板历史的校验值不变，装好的 `WinShun.exe`（36a7aba8…）和打包目录里的相同。结果见 [inapp-upgrade.json](inapp-upgrade.json)。
- 增量包三个（从 0.53.0、0.52.0、0.51.0），脚本各自还原比对过，8.4–9.4 MB；安装包 40.9 MB。
- 安装程序、更新代码这一版没有改，没有跑便携版、向导和“只为我安装”的升级。

## 海报

`docs/images/backup.jpg` 换成新的恢复界面（#502）：`tools/screenshots/release054.py` 用 `--preview-settings --backup-settings` 离屏渲染真实设置窗口和 `Backup`（临时配置，备份密码在 `WinShunPreview-<uuid>/` 凭据根下、结束时删掉），“恢复这份备份？”带各部分开关和备份密码框；备份是预览编出来的（2026-11-20、“来自这台电脑”、虚构文件名），没有这台电脑的名字和路径。裁到“备份插件的密码和密钥”为止。`docs/截图.md` 的说明文字一起改了。

打开即直达（#508）没有海报：它唯一的渲染是探针里三条编出来的剪贴板文字，不像样。

## 插件库

用 `build\release` 里 ninja 记下的真实输入（源文件加编译时读到的头文件）对照 0.53.0（各插件上次核对的源码）到这次的改动：

| 插件 | 版本 | 变了什么 |
|---|---|---|
| 截图与录屏 winshun.capture | 1.1.44 | #510：`src/capture/Capture.cpp`、`Geometry.cpp/.h`、`src/core/CaptureSurfaceMirror.h`，探针 `CapturePreview`、`OverlayPixelsPreview`。安装包附带的是同一份源码 |
| 翻译 winshun.translate | 2.5.0 | 免费上手（智谱 GLM、硅基流动）、获取密钥按钮。权限不变 |
| 云备份 winshun.cloudbackup | 1.2.0 | #502：查看、恢复、下载、删除云端的备份；`minWinShun` 0.54.0；新增权限 `files:write`（存到「下载」），更新时 Win顺 请用户确认 |

其余插件（包括编进了 `src/app` 的图片文字搜索、开发工具、手势编辑器）编译进去的文件这次都没有变，不升版。

## 没有覆盖的

- 打开即直达：剪贴板一打开就有字母只在离屏测试里核对过；真的粘贴会进 Win+V 历史，没有实跑。
- 云备份 1.2.0 没有连真实的 WebDAV/GitHub 走一遍；插件与 Win顺 之间的协议由 `tst_cloudbackup` 用真进程和假服务器覆盖。
- 翻译 2.5.0 没有用真实的智谱、硅基流动密钥试过；卡片上的“获取密钥”按钮没有在真实界面里点过（主程序这边是一个信号，由 `tst_plugin`、`tst_translate` 覆盖）。
- #510 应用商店应用全屏那条路：旧版主程序配新插件仍会糊，要主程序也升到 0.54.0；发布说明里写明了。

## 发布后核对

- `-Publish` 从 cf05435f 重新构建打包：三个增量包与实测时逐字节相同；安装包、便携包重新生成（SHA256 变了），里面的 `WinShun.exe`（36a7aba8…）与实测装上的相同。之后用公开的安装包（60b60eba…）跑 `-Mode Setup`：9 秒，0.54.0，未提权，服务在运行，剪贴板历史不变，装好的 `WinShun.exe` 仍是 36a7aba8…。
- GitHub Release 8 个附件，远端 SHA256 与 `SHA256SUMS.txt` 一致，标签指向 cf05435f，是最新正式版。lcstp.com 两个接口发布约 6 分钟后都是 v0.54.0，大小和 digest 一致，第一个镜像是 cnb.cool，说明里有增量行、没有立即推送行（正常推送）。CNB 上 8 个文件已同步核对。Scoop f8d6271a。
- 插件库 013ad2f，线上 index 44 个插件，截图 1.1.44、翻译 2.5.0、云备份 1.2.0 都在，签名有效（ws-index-2026a）。
- PR #508 推送后显示已合并，留言说明已随 0.54.0 发布；关闭并回复 #502、#510。
- 回收：`dist\release053`、`dist\release053pub` 和这一版的临时目录 `build\poster054`、`build\release054-upgrade`、`build\release054-setup`（删前确认没有目录链接、没有 `data`、没有程序从里面运行）。保留 `build\release`、`build\recovery`、`dist\release054`、`dist\release054pub`。
