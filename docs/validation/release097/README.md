# 0.97.0 发布验证

## 内容

空格预览压缩包，直接看到里面有什么（#739）；内容搜索能读 epub 电子书；应用“运行”里列出收在托盘里的程序（#738）；鼠标手势的划词翻译，译文下面带上词典（#731）；离线安装包带上官方插件。修复：鼠标手势设置里删掉一条后下面几行的删除会删错行；剪贴板诊断里带“不记入历史”标记的复制会记下来源程序和格式。完整清单见[发布说明](../../release-notes/v0.97.0.md)。推送方式：正常推送（`-Push Normal`）。

合并了 4 个分支：`feat/archive-preview`（#739，快进）和 `feat/offline-plugins`（里面叠着 `fix/website-1215`、`feat/epub-search`）；另一个会话已把 #731、#738 直接提交进了 `main`。冲突只出在两份文档（架构文档的“文档提取沙箱”一条、使用说明的“能预览的”一条），都保留了两边的内容。

## 测试

Windows 11 x64、Qt 6.12.0。版本号改成 0.97.0 后整个重建（3451 步），再跑受影响的 23 组：`tst_trayprograms`、`tst_encoding`、`tst_settingssearch`（中、英、俄各一）、`tst_archivepreviewwindow`（100% 和 150%）、`tst_archive`、`tst_archivepreview`、`tst_gestures`、`tst_gestureclick`、`tst_gesturebubble`、`tst_gesturepad`、`tst_translate`、`tst_pluginreviewsettings`、`tst_plugingallerysettings`、`tst_core`、`tst_plugin`、`tst_pinclipboard`、`tst_scoopinstall`、`tst_contentdetails`、`tst_pluginupdates`、`tst_plugincommands`，全部通过（这次 `tst_core` 没有出现 0.95.0、0.96.0 记录里的偶发失败，127 秒）。

- `tst_gesturebubble` 在 ctest 里 0.06 秒就结束：它在有人刚操作过电脑时自己跳过（QSKIP 也算通过）。单独直接运行时 6 个用例全过，并写出了 18 张气泡图。
- 新增的测试：`tst_core` 的 `extractEpub`（章节顺序、百分号编码的文件名、大小写、没有 spine、版权保护、乱码页、UTF-16 页、坏包、截断）和 `docExtractorSandbox` 里一本真的 epub（走真实的 `WinShunExtract.exe`）；`tst_plugin` 的 `galleryOfflineList`；`tst_gesturepad` 的 `rowsAfterADeletedGestureCarryTheirNewRowNumber`（修之前失败）；`tst_pinclipboard` 的诊断断言。
- 离线插件库的真实页面探针：`WinShun.exe --preview-settings <目录> --plugin-offline-gallery --offline-library <文件夹>`：公开列表指向不存在的文件，页面只剩离线列表，16 个插件全部从离线包装上；中、英、俄、深色都没有错误。
- 设置页（搜索范围 › 文件内容）的 epub 文案在中、英、俄、深色、150% 缩放下看过，没有截断。

## 打包和安装

- `scripts/release.ps1`：安装器七项实测通过；从 0.96.0、0.95.0、0.94.1 生成增量包（约 9.7、10.8、11.7 MB）和增量安装程序，脚本按发布版便携包还原后逐文件比对通过。离线安装包 64.9 MB（0.96.0 是 55.2 MB，多出的 9 MB 是 16 个官方插件）。
- 应用内升级实测（`verify-installed-upgrade.ps1 -Mode InApp`）：本机 0.96.0 → 0.97.0，58.7 秒，走的是增量包 `delta-from-0.96.0`；索引服务运行，新版本以普通权限启动，设置文件大小和剪贴板历史文件的 SHA-256 都没变，安装后的 `WinShun.exe` 与打包目录是同一份（SHA-256 `813a2601…`）。
- 海报：压缩包预览、离线插件库两张，真实窗口 2 倍离屏渲染（`tools/screenshots/release097.py`）。托盘程序那页会带上本机真实窗口的标题，手势词典的气泡画在显示器的缩放上图太小，这两个没做海报。

## 官方插件

- 鼠标手势 2.12.0（#731 的词典行、手势列表删除修复）、翻译 2.12.0（#731，`dict` 标上 `wordLookup`）、压缩包搜索 1.0.5（读压缩包名单的代码搬了位置，行为不变）。权限都不变。
- 其余插件没有引用本版改过的代码（逐个比对了各插件目标实际编译的源文件和头文件与 0.96.0 之后的改动），不升版。

## 没有覆盖的

- 真实资源管理器里按空格预览压缩包（预览窗口本身和读名单的沙箱进程都测过，没有用真实键鼠在资源管理器里按一次）；搜索面板的“预览”页和剪贴板里的文件预览用同一个预览组件，没有单独跑。
- #738：Windows 11 21H2（托盘图标记在另一份注册表里）和多显示器没有实机；Windows 10 的托盘记录只在虚拟机里读过。
- 离线包没有在真正断网的电脑上装过：只用“公开列表指向不存在的文件”来模拟连不上。
- epub 只用做出来的包和真实的沙箱进程验证过，这台电脑上没有现成的 epub；mobi、azw3 不支持。
- #731：气泡在 150% 缩放的浅色、深色、中文、英文下看过图；100%、125%、175% 缩放、俄文，以及真实的手势加真实的翻译插件和已下载的词典没有走一遍（两边的约定由 `tst_plugin`、`tst_translate`、`tst_gestures`、`tst_gesturebubble` 分别钉住）。
- 合并后的完整程序没有再用真实键鼠逐项点一遍；Windows 10 和 1809 虚拟机没有对合并后的版本再跑。
