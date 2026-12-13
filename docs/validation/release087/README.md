# 0.87.0 发布验证

2026-12-12，Windows 11 x64，Qt 6.12.0，正常分批推送。本次只运行相关用例。生产源码为 `dc7f0c83`，之后提交的是文档和图片。

## 搜索和文件对话框

- #660、#661 通过 `tst_settings` 的 `openHotkey` 和 `fileActionHotkeys`。离屏运行 `--preview-settings --file-actions`，用真实按键控件录入 Alt+T、尝试重复键、改为 Alt+E 后重新读配置。`--preview-results --file-actions` 验证搜索窗口长按 Alt+T 只调一次终端回调，指定程序的按键和菜单指向同一个动作。未实际启动第三方编辑器。
- #662 通过 `tst_wsl` 的 `paths`、`cliNames`、`explicitStart`。用隔离演示结果检查“打开时启动 WSL”标记。没有为测试开关真实发行版。
- #663 在 `tst_jumptargets` 用模拟磁盘先复现跨会话仍发送盘符的问题。修复后整组通过，包括盘符不可见、普通会话保留盘符、同名本地盘、共享路径和连续切换。未在反馈者的网络盘和 Windows 11 26H2 上实测。
- 文件夹菜单通过 `tst_foldermenu rightClickRemovesFavorite`。便携版通过 `tst_settings portableProfileIsTheDataFolderBesideTheProgram`。

## 插件和界面

- 截图与录屏 1.1.77 用 D3D11 离屏实测圆角切换及还原、表格识别按钮和文字识别右键两个入口。两者均请求表格识别，未对识别内容准确率做评测。`tst_annotate redactionTakesNoColourFringe` 通过。
- 鼠标手势 2.9.1 通过 `tst_gestures` 的 `programAddedToTheLeftAlone` 和 `cornerWaitsForItsDelay`。四张实拍海报由 `tools/screenshots/release087.py` 导出，原图保存在截图项目的 `work/release087`。
- 对照 18 个官方可选插件和构建依赖。除上述两项，共享核心变化还影响图片文字搜索 1.0.49、开发工具 1.0.24 和模型预览 1.0.2。五个真实归档都通过插件库 `check_package`，权限与前版清单相同。

## 安装与升级

- `scripts/release.ps1` 构建部署完成，安装器 7 项通过，增强 OCR 的 6 个文件通过校验。生成增量时构建目录中的 WinShunDelta.exe 已缺失，原因未确定。重建工具后沿用原脚本的增量和发布步骤，复用已验证的四个完整附件。便携包与部署目录的 203 个程序文件逐个哈希一致。
- 0.86.0、0.85.0、0.84.0 的增量包分别为 9,488,489、9,553,793、9,884,489 字节。依次对照线上旧版哈希，实际还原后与本版部署目录逐文件比对通过。
- 用户授权后运行 `tools/verify-installed-upgrade.ps1 -Mode InApp`，从已装的 0.86.0 下载增量包，50.6 秒后为 0.87.0。主程序 SHA256 与部署版一致，卸载项版本正确，普通权限重启成功，索引服务运行，自启任务、服务路径和历史文件哈希保持一致，设置文件大小不变。未另测安装向导和便携版自更新。
