# 0.88.0 发布验证

## Arke 打字搜索（#666）

- Windows 11 x64、Qt 6.12.0，隔离运行 Arke 0.12.3 便携版和 Win顺。未启用用户配置，未更改默认文件管理器。旧版缺少 Arke 独立开关，回归测试先失败，改动后 `tst_settings arkeTyping opusTyping russianLanguagePreference` 通过。
- `tst_shelllaunch arkeInterface oneCommanderTypingFocus` 通过。模拟接口覆盖当前分栏、其他标签、原窗口定位和旧版拒绝响应。另用真实 Arke 窗口逐次运行 `arkeTypingLive`，列表、选中行、F2 重命名、Esc、Tab 侧栏五个焦点状态均符合预期。
- 实际按键通过低级键盘钩子和后台 UI Automation。首次字母查询由中文输入法组词，未匹配预设英文文件名。改用唯一数字文件名，确认重命名框保留焦点，取消后立即打字能唤起搜索。隔离实例 `--live` 的 `launcher` 命令记录到来源为 arke、查询包含原目录和完整数字、首行为子目录文件。Ctrl+Enter 后，原窗口的活动目录变为子目录，焦点为对应文件。没有将模拟接口的多栏结果当成实际双栏验证。

## 语言与插件窗口

- 定向 CTest 通过 `tst_encoding`、`tst_uilanguage`、`tst_settingssearch`、`tst_settingssearch_english`、`tst_settingssearch_russian`、`tst_pluginui`。另通过 `tst_core` 中的 arkeState、opusSearchTyping、searchTyping、typingHold、typingHandOver、typingHandoff、folderTypedInListsItsOwnFirst 和 folderTypedInThisLevelOnly。
- D3D11 离屏操作真实开关三次，核对独立持久化和界面状态。检查 Fluent、Brand、Tactile、Liquid 的浅色或深色预览。俄语搜索范围在 175% 缩放时超出右边界，已缩短选项和说明。修正后复拍 125% 深色和 175% 浅色，三个选项完整可见。重新编译的语言测试和实际 Arke 按键验证也通过。
- 用 `tools/screenshots/release088.py` 从 2 倍密度实拍生成四张 1440 × 1440 海报，JPEG 质量 96、4:4:4，见[功能截图](../../截图.md)。
- 逐一对照 18 个官方可选插件的已发布源码、共享 SDK 和签名索引。网页搜索 2.0.2 保留原附件，其余 17 个更新。最终输出的 18 个归档均通过插件库 check_package 检查，入口程序、运行模式、许可、权限均与线上版本一致，截图插件逐文件比对随包副本。

## 安装和升级

- 在干净提交 c7c9540d 上运行 scripts/release.ps1，最终目录为 dist/release088-final。安装器七项实测通过，增强 OCR 六个文件校验通过。便携包除专用 data/README.txt 外的 203 个文件与部署逐个哈希相同。
- 对照 GitHub 已发布便携包 SHA256，从 0.87.0、0.86.0、0.85.0 生成的增量分别为 9,703,515、10,668,361、10,635,209 字节。逐一应用并逐文件对照部署，均通过。保留此轮正式包用于正常分批推送。

- 经授权运行 tools/verify-installed-upgrade.ps1 -Mode InApp，本机已安装的 0.87.0 通过本地测试源下载增量，52.6 秒后升级至 0.88.0。主程序与部署 SHA256 一致，卸载项版本正确，普通权限重启成功，索引服务运行。服务路径、自启任务、设置文件大小和历史文件哈希保持一致。

本次未单独验证交互式安装向导、便携版自更新、旧版 Arke 和所有视图组合。测试按改动范围选取。
