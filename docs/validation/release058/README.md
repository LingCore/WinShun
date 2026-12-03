# 0.58.0 验证记录

正常推送（`-Push Normal`）。GitHub 网页登录仍不可用，全程用本机 `gh` 保存的令牌。各功能分支合并前各自的验证见它们的提交说明和 `docs/validation/` 下各自的记录。

版本内容（0.57.0 之后）：

- 插件库按安装量排序、分类、卡片上的安装量（bf68764c，合并 59c38b93）。提交时跑过 `tst_plugin`、`tst_settings` 和 `--preview-plugins <png> --gallery-check`（0 条警告）。安装量来自插件库 index 的 `installs`：插件库工具 0d46242 让 `tools/index.py` 在 GitHub Actions 里自己估（改工作流文件要令牌有 workflow 权限，这里没有），线上 index 已有 48 个插件的安装量（随附的 `winshun.go`、`winshun.kill` 不计），签名验过。
- 本地模型 1.2.0：模型选择框旁的“下载模型并开始对话 / 开始对话”，插件协议 `statusChoiceAction`、C++ SDK `actionAsync`（5c5f0d05，见 [local-model](../local-model/README.md)）。
- 插件和网页的关键字在“文件”“文件夹”“内容”“应用”里也能用（0cbcb625，见 [keyword-any-scope](../keyword-any-scope/README.md)）。
- 另存为时“转到所在文件夹（保留文件名）”（20f71bbb，#525，见 [issue-525](../issue-525/README.md)）。
- 长截图超过内存上限后照常拼接（c6ebae0e，#523）、贴图阴影四角（abdf52f1，#524）、管理员宿主下的截图翻译测试（595a51b0，#522），见 [capture-522-524](../capture-522-524/README.md)。
- 剪贴板列表里的公式（edba2d76，见 [clipboard-formula-row](../clipboard-formula-row/README.md)）。
- Python SDK 补齐自带窗口的插件要用的事件和方法（2efb4f5a），`tst_pysdk`。

## 自动测试

三个分支合并后，`build\release058`（工作树 `.worktrees/release-058`）从头整体构建通过。第一次构建时 `tst_localmodel` 的自动 MOC 在并行构建中失败过一次，单独重跑这一步即通过，之后的构建都没有再出现。

只跑这一版改到的测试，8 项全部通过：`tst_filedialog`、`tst_pinwindow`、`tst_settings`、`tst_stitch`、`tst_localmodel`、`tst_plugin`、`tst_pysdk`、`tst_picturewrite`。

`tst_clipimage`、`tst_clipselect`（剪贴板公式那一行）由那个分支的会话提交前跑过（24 项通过），打包时没有再跑：普通权限下它的剪贴板隔离建不起来，不在发版时碰本机剪贴板。

`tools/verify-installer.ps1`：6 项全过（打包时自动运行，含增量安装程序）。安装脚本这一版没有改。

## 安装和升级

- `tools/verify-installed-upgrade.ps1 -Mode InApp`：本机装的 0.57.0（发布的那份，`15b79c75…`）通过软件内更新升到 0.58.0，用时 68.7 秒，走的是增量包 `WinShun-0.58.0-x64-delta-from-0.57.0.zip`（8.0 MB）。更新后服务在运行，两个进程都没有提升权限，自启任务不变，剪贴板历史的校验值不变，设置文件保留（10349 → 10372 字节）。装好的 `WinShun.exe`（`71457e52…`）和打包目录里的相同。结果见 [inapp-upgrade.json](inapp-upgrade.json)。

- 增量包三个（从 0.57.0、0.56.0、0.55.0），脚本各自还原比对过，8.0–9.0 MB；安装包 41.1 MB。
- `src/updater`、向导页面和安装模式这一版没有改，没有跑便携版、向导和“只为我安装”的升级。

## 海报

重拍两张（`tools/screenshots/release058.py`，`--scale 2`、d3d11，0 条警告），`docs/截图.md` 引用 5a2af774 的不可变地址：

- `docs/images/plugin-library.jpg`（“插件库，装的人多的在前”）：`--preview-plugins --gallery-check` 用生产的插件库界面和预览自带的演示列表（`lingcore.*` 插件、安装量和日期都是演示数据），按用户的方式点过分类和排序，海报取打开时的样子（全部、按安装量），裁出插件库那一张卡片。
- `docs/images/local-model.jpg`（“本地模型，一键开始对话”）：`--preview-plugins --real winshun.localmodel` 运行发布构建里的插件本身，两个模型用同样大小的稀疏文件算作已下载（不加载），插件用自己的端口；卡片上“开始对话”在模型选择框旁边。

关键字跨范围、另存为保留文件名、长截图和贴图阴影没有拍：行为、一个菜单项和几个像素。

## 插件库

用 `build\release058` 里 ninja 记下的真实输入（源文件加编译时读到的头文件）对照 v0.57.0 到这次的改动：

| 插件 | 版本 | 变了什么 |
|---|---|---|
| 截图与录屏 winshun.capture | 1.1.48 | #523 超长页面按原始分辨率接着拼，#524 贴图阴影四角 |
| 本地模型 winshun.localmodel | 1.2.0 | 模型选择框旁的对话按钮；更早的 Win顺 照旧在卡片上显示“和它对话” |

另外 13 个 C++ 插件（含随附的结束进程）只有编进去的 `src/plugins-sdk/winshun.h` 变了：`status()` 多一个可选的 `choiceAction` 参数，`action` 改由默认直接调用 `action()` 的 `actionAsync()` 回复，抛异常时同样回 `Internal error`。不用这两样的插件行为完全一样，所以不升版、不重新发布，免得所有人白白更新一遍；插件库里它们仍是原来的包。网页搜索、图片文字搜索、开发工具源码没变。

两个包都用插件库的 `check_package` 按官方原生包查过，0 个错误、0 个警告；权限和插件库现有条目相同。

## 发布后核对

- GitHub Release v0.58.0（标签提交 be2f1f5b）是最新正式版，8 个附件的 SHA256 和 `SHA256SUMS.txt` 一致。发布时按同一提交重新打包：`WinShun.exe` 仍是 `71457e52…`（和本机装的相同），三个增量包和升级实测用的逐字节相同；安装包、便携包、离线安装包因重新打包，校验值和实测时的不同，以 Release 上的为准。`verify-installer` 发布时又跑了一遍，6 项全过。
- lcstp.com 两个接口都回 v0.58.0：安装包 43077657 字节、便携包 60369541 字节，`digest` 和 `SHA256SUMS.txt` 一致；`body` 有 `winshun-delta` 一行，没有 `winshun-push now`（正常推送）。镜像只列了 gh-proxy.com 和 ghfast.top，**没有 cnb.cool**（发布后 25 分钟查的两次都是这样）；cnb.cool 上的文件不带令牌能直接下载。客户端按顺序试各个源并按 SHA256 校验，所以照样能更新，只是国内用户少了最快的那个源，要在 lcstp.com 服务器那边看为什么这次没加上。
- CNB 镜像 8 个文件，脚本从 cnb.cool 不带令牌下回核对过。Scoop 清单 a9974e4a 指向 0.58.0 便携包，hash 一致。
- 插件库 46eefcb：截图与录屏 1.1.48、本地模型 1.2.0 从 993506ce 构建，线上 index 的版本、包的 SHA256、大小、权限和 `minWinShun` 与本地条目一致，签名用 `sign_index.py verify` 验过（ws-index-2026a）；48 个插件带安装量。
- #522 #523 #524 #525 回复后关闭；#526（插件库 PR 堆积，即插件库 #60）发版前已回复关闭；插件库 #62（批量重命名遍历子文件夹）随批量重命名 1.2.0 发布后关闭。

## 没有覆盖的

- 本地模型“下载模型并开始对话”：Codex 的会话用真实插件进程下载过 Qwen3.5 2B 并在浏览器里对话（见 local-model 记录）；打包后的安装版上没有再下一遍模型。
- 插件库的安装量排序：真实列表只核对了线上 index 的 `installs`，界面用的是预览的演示列表；没有在装好的 0.58.0 上打开插件库看真实列表的顺序。
- 截图与录屏 1.1.48 的长截图：由 `tst_stitch` 和那个分支的独立窗口实测覆盖，没有在装好的版本上截一张超长网页。
