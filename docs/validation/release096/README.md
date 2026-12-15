# 0.96.0 发布验证

## 内容

收藏夹可以直接收藏网址；结果行右键“不再搜索所在文件夹”（带撤销、改成上一级）；快捷键能录 Ctrl+] 这类标点键；拖着文件时点鼠标中键也能弹出收藏圆盘（#723）；翻译插件查中文词典（#731）；截图快门声（#727）；备份保留 3、5、10 份（#728）；浏览器书签按浏览器关掉（#724）；缩写展开不打出触发用的空格（#726）；翻译快捷键带上选中的文字（#725）。改进与修复：没直接匹配时的“猜的结果”提示条、Pulse 和 Clover 兼容、睡眠唤醒后重新核对全局快捷键（#736）、Word 表格和带格式文字记进剪贴板历史（#729）、本地模型加载超时改用 CPU（#733）、按意思找 1.3.4、邮件附件拖到收藏圆盘、设置页分类滚轮后点击不再丢等。完整清单见[发布说明](../../release-notes/v0.96.0.md)。推送方式：正常推送（`-Push Normal`）。

合并了 7 个分支（`feat/issues-723-728`、`feat/web-favorites`、`feat/exclude-folder-menu`、`fix/pie-temp-source`、`fix/issue-690-effects`、`fix/issue-736-hotkey-after-resume`、`feat/pulse-double-ctrl`），冲突只出在三份文档（插件架构表一行、features.en.md 一段、使用说明一段），都保留了两边较新的内容。

## 测试

Windows 11 x64、Qt 6.12.0。合并后从干净状态整个重建（4193 步），再跑受影响的 27 组：`tst_pluginhotkeys`、`tst_settingslazy`、`tst_markdownpreview`、`tst_filedialog`、`tst_shelllaunch`、`tst_foldermenu`、`tst_settings`、`tst_capturesettings`、`tst_clipremote`、`tst_displaysetup`、`tst_dropdata`、`tst_gestures`、`tst_expander`、`tst_bookmarks`、`tst_translate`、`tst_localmodel`、`tst_backupservice`、`tst_core`、`tst_keylistener`、`tst_favorites`、`tst_backup`、`tst_semantic`、`tst_plugin`、`tst_clipselect`、`tst_updater`、`tst_pinclipboard`、`tst_dialogbarsuggestions`。

- **`tst_core` 的一次偶发失败**：构建刚结束时第一轮 26 组通过、`tst_core` 失败；紧接着单独跑 2 遍 ctest 仍失败；之后直接运行 `tst_core.exe` 3 遍都通过（其中一遍用 `-o` 写文件：354 通过、0 失败、7 跳过），再跑 2 遍 ctest 也全部通过。失败那几遍什么输出也没留下，不知道是哪一项。和 0.95.0 的记录一致（刚编译完的第一轮失败、之后通过，原因仍未查明，见 [release095](../release095/README.md)）；本次没有改动那条查询路径。
- 离屏预览（`--preview-results` 和 `--preview-settings`，隔离配置、`--renderer d3d11`）25 组：右键排除文件夹（中文 100%/150%，英文 175%，俄文 150%）、排除目录恢复、猜的结果提示条（100%/150%/175%）、右键“加入收藏夹”、拖到收藏圆盘的来源、结果页导航流程、设置页分类与录快捷键（中 100%/150%、英 175%、俄 150%，含 Ctrl+] 录入）、设置页分类懒加载与滚轮点击（100%/150%）、备份页（中文 100%/150%）、收藏夹网址页（中 100%、英/俄 150%），全部通过。`--backup-settings` 的英文紧凑和俄文 175% 各报 3 条“没有说出错误原因”的警告，是旧检查按中文找提示文字造成的，0.95.0 上同样；中文各档没有警告。
- 肉眼看了的图：收藏夹网址页（中文）、备份“保留几份”（中文）、录 Ctrl+] 的快捷键页（俄文 150%）、右键排除的提示行（中文 150%）、猜的结果提示条（最窄窗口）。没有截断和重叠。

各分支自己的实测记录：[exclude-folder-menu](../exclude-folder-menu/README.md)、[approximate-note](../approximate-note/README.md)、[pulse-bar](../pulse-bar/README.md)、[word-table-formats](../word-table-formats/README.md)。

## 打包和安装

- `scripts/release.ps1`：安装器七项实测通过；从 0.95.0、0.94.1、0.94.0 生成增量包（体积约 10–11 MB）和增量安装程序，脚本按发布版便携包还原后逐文件比对通过。
- 应用内升级实测（`verify-installed-upgrade.ps1 -Mode InApp`）：本机 0.95.0 → 0.96.0，61.8 秒；索引服务运行，新版本以普通权限启动，设置文件和剪贴板历史文件没有被改写（历史文件 SHA-256 不变，设置文件只多了新版本写入的几个字节），安装后的 `WinShun.exe` 与打包目录一致。本机装的是合并分支前自己装的开发版（版本号仍是 0.95.0），与发布版有差异，所以增量包被正确拒绝、改下完整安装包；发布版用户走增量的内容核对由打包脚本完成。
- 海报：收藏夹网址、右键排除文件夹、猜的结果提示条三张，真实窗口 2 倍离屏渲染（`tools/screenshots/release096.py`）。

## 官方插件

- 浏览器书签 2.3.0（#724）、截图与录屏 1.1.87（#727，快捷键能录标点键）、缩写展开 1.1.0（#726）、按意思找 1.3.4、翻译 2.11.0（#725、#731）、本地模型 1.2.5（#733）、鼠标手势 2.11.1（编进去的快捷键录入控件有改动，自己的解析本来就认标点键）。权限都不变。
- 其余插件没有引用本版改过的代码，不升版。

## 没有覆盖的

- Windows 10、1809 虚拟机没有对合并后的版本再跑（各分支在虚拟机里各自验证过：#736 用模拟的唤醒消息，Foxmail 附件用替身程序）。
- #736 没有在真实的睡眠和唤醒上验证；原因本身没有证实，所以那条回复仍写“如果还会出现请带诊断包”，issue 不关。
- 合并后的完整程序没有再用真实键鼠逐项点一遍：各分支的真实输入实测是在各自分支上做的，合并后只靠重建、受影响的测试和上面的离屏预览把关。
- 收藏夹网址的 Edge 链接、资源管理器文件拖入、中键拉起圆盘（只在资源管理器文件列表里试过，桌面、对话框、Total Commander 没试）、快门声（虚拟机没有声卡，没有听过）都只在各自分支上做过。
- 英文、俄文下 `--backup-settings` 的旧检查警告（见上）没有顺手改。
