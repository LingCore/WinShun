# Win顺 0.69.0 发布验证

正式版在 Windows 11 26200（笔记本，内屏 2560×1600 150 %，外接 3840×2160）上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版包含 0.68.0（`60d36b82`）之后的提交：
- `fe990585` 压缩包搜索、按意思找闲着时归还内存（#577）。
- `0e5fa01a` 底栏排序按钮的提示点击后收起、不跟着底栏走（#576）。
- `5b5e28f6` 搜索历史菜单：挂在时钟按钮下、整行显示、一次清空、滚动条不盖按钮。
- `e521d6fc` 有新版本时搜索框底栏也显示“新版本”；没处显示的更新提示不再算已提醒。

## 测试

只跑这次改动涉及的 5 组（`release.ps1 -Tests`）：`tst_updater`（含新增的 `noticeNeedsSomewhereToShow`）、`tst_archive`（含 `idleMemoryGoesBackWhateverTheLoad`）、`tst_semantic`、`tst_queryhistory`、`tst_pluginui`，全部通过。

界面用离屏预览核对（`--renderer d3d11`）：
- `--preview-results --footer-update`：100 % 浅色、150 % 深色、175 % 英文、125 % 窄窗口（560），0 警告。核对“新版本”紧挨信息按钮、落在整像素上、不挤掉按键提示、悬停写出版本号、点击只请求一次更新对话框、版本消失后底栏复原。
- `--preview-results --footer-tip`：100 % 和 150 %，0 警告。
- `--preview-results --footer-status`：自己的检查都过；和 0.68.0 时一样带一条“结果来得慢”的计时警告（故意慢 1.5 秒的测试插件引起），用改动前的构建跑结果相同。

## 截图

- 新增海报 `docs/images/update-footer.jpg`（[截图页](../../截图.md)“设置和外观”一组）：这次打包出的 `WinShun.exe` 用 `--preview-results --footer-update` 离屏按 200 % 出图，取下面三行、底栏和悬停提示。
- 重拍 `docs/images/query-history.jpg`：搜索历史菜单多了标题里的扫帚（`--search-experience` 的 `search-history.png`，200 %）。
- 两张都按品牌版式合成 1440×1440、质量 96、4:4:4。脚本 `tools/screenshots/release069.py`，演示数据放在 `F:\Win顺演示\release069-shots`，画面里没有本机的文件。

## 官方插件

比对 `v0.68.0..HEAD` 改过的源码和各插件 `CMakeLists.txt` 编进去的共享文件：
- `src/plugins-common/IdleTrim.h`（#577）：**压缩包搜索 1.0.3**、**按意思找 1.3.2**。
- `src/app/qml/HoverTip.qml`（#576）编进了四个带界面的插件：**截图与录屏 1.1.59**、**鼠标手势 2.4.1**、**开发工具 1.0.18**、**图片文字搜索 1.0.43**。后两个的最低宿主版本随构建定为 0.69.0。
- 六个都升了版，权限不变，重新发布到插件库。`src/app/platform/IdleTrim.h` 只改了注释。其余插件打包出的版本号与线上 index 相同，不重新发布。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：**6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序），见 `installer-test.json`。
- **增量包**：从本机留着、SHA256 与 GitHub 记录一致的 0.68.0、0.67.0、0.66.0 便携包各生成一份，分别是 8.0 MB、8.3 MB、8.4 MB，每份都经 `WinShunDelta apply` 还原并与部署目录逐文件比对一致。
- **本机应用内升级实测** `-Mode InApp`：
  - 本机装的 0.68.0 走软件内更新升到 0.69.0，下载的是 `WinShun-0.69.0-x64-delta-from-0.68.0.zip`（8,042,877 字节），用时 58 秒。
  - 升级前后都以普通权限运行；服务在运行，开机任务、设置和历史都保留（历史文件的 SHA256 不变）。
  - 装好的 `WinShun.exe`（`3e7ca365…`）与打包目录里的相同。
  - 测试开始时在运行的是 `dist\latest` 里的开发副本，被测试正常退出；结束后运行的是装好的 0.69.0。
  - 结果见 `inapp-upgrade.json`。
- **没有覆盖的**：便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级（这一版没有改 `installer/` 和 `src/updater`）。“新版本”标记和“没处显示就不算已提醒”没有在真实托盘上用假更新服务端到端跑过（规则由 `tst_updater` 覆盖，界面由离屏预览覆盖）；免打扰时段被系统丢弃的提示程序无法得知。

## 构建时遇到的

- 默认的 `build\release` 里有一个生成文件被 VS Code 的 C++ 扩展占着，`qmlcachegen` 报“拒绝访问”，这次改用独立的 `build\release069` 从头构建。
- 从不带控制台的后台进程启动 `release.ps1` 时，控制台代码页不是 UTF-8，ninja 生成的批处理读不了中文路径（“系统找不到指定的路径”）；先 `chcp 65001` 就正常。

## 发布后核对

- GitHub Release `v0.69.0` 指向 `6aaa5603`（远端标签同样），是最新版本；8 个附件（三个安装/便携包、OCR 组件、三个增量包、`SHA256SUMS.txt`）的大小和 SHA256 都与本地一致。发布那次在同一个构建目录上重新打包，同样跑了 5 组测试和安装器实测，全部通过；正式包里的 `WinShun.exe` 与上面实测过、本机已装的那份相同（`3e7ca365…`）。
- 上传时 `gh release create` 在离线安装包上超时（HTTP 408），草稿里只有 5 个附件；之后用 `gh release upload` 补传另外 3 个，按脚本同样的办法核对 8 个附件的大小和 SHA256、目标提交，再公开并设为最新。
- 插件库：`winshun.archive` 1.0.3、`winshun.semantic` 1.3.2、`winshun.capture` 1.1.59、`winshun.gestures` 2.4.1、`winshun.devtools` 1.0.18、`winshun.ocr-search` 1.0.43 已发布（源码 `abe6a2dd`，条目 `157ed47`），线上 index 的版本和 SHA256 都对，签名校验通过（共 52 个插件）。
- Scoop：`bucket/winshun.json` 已改成 0.69.0（`fb9918a2`）。
- CNB：单独运行 `scripts/cnb-mirror.ps1 -SkipDownloadCheck`，8 个文件齐全（只核对了大小）。
- lcstp.com：安装版和便携版两个接口都已是 0.69.0，文件名、大小、SHA256 与 `SHA256SUMS.txt` 一致，第一个镜像是 cnb.cool；说明末尾有增量行，没有立即推送行。
- #576、#577 已回复并关闭。
