# Win顺 0.67.0 发布验证

正式版在 Windows 11 26200（2560×1600，150 %）上用 MSVC 2022 和 Qt 6.12.0 构建。推送方式为默认的**正常推送（分批）**。

这一版包含 0.66.0 之后的两个提交：
- `54d4d4d4` 资源管理器标签页 1.2.1（#567 后报的问题），插件已在 0.66.0 之后单独发布，实测见 [issue-567-wine](../issue-567-wine/README.md)。
- `9c0cd0eb` 诊断日志记下空闲时占处理器的原因（`cpu-busy` / `cpu-busy-thread` / `cpu-busy-end`，`summary.json` 的 `display.frames_drawn`）。起因是一位用户在没装显卡驱动的电脑上看到 Win顺 空闲时占了约 45 % 处理器，原有诊断包只有总的处理器时间（启动 109 秒用了 282 秒），说不出是哪一部分。

## 那份报告在本机复现了没有

没有。诊断包里显卡是 Microsoft Basic Display Adapter（没有驱动，所有画面由处理器画）。本机用 `QSG_RHI_PREFER_SOFTWARE_RENDERER=1` 让 Win顺 改用同样的软件显卡（WARP），隔离配置和本机真实配置各跑一次，打开过设置窗口，之后都停在 0 %。所以这一版只加记录，没有改绘制方式：
- 没装显卡驱动时改用“省内存”（处理器绘制）也比过：启动加打开一次设置，WARP 约 8.5 秒处理器时间，处理器绘制约 6.6 秒，显卡约 5.2 秒，差得不多，文字还会变模糊。默认值不变。

## 测试

只跑这次改动涉及的 3 组（`release.ps1 -Tests`）：`tst_cpubusy`（新增）、`tst_uistall`（读调用栈的代码挪到 `platform/ThreadCalls`）、`tst_textcheck`（编进了 `DisplayDiagnostics.cpp`）。3 组全部通过。

正式发布那次构建后 `tst_uistall` 失败了一次（ctest 没有留下输出）。单独连跑 10 次都过；让 32 个核全部满载再跑 6 次，6 次都失败，失败的是测试对时间的假设，不是这次改的读调用栈：
- `theOtherThreadsAreLookedAt`：界面线程只卡 700 ms，第一次查看在 250 ms，第二次要在读完所有线程后再等 300 ms。满载时读线程慢，卡顿在第二次查看之前就结束了，只记到 3 条。改成卡 1100 ms。
- `aLoopIsSeenAsBusy`（6 次里 1 次）：要求进程的处理器时间不少于界面线程的，但两者先后读、都按约 16 ms 的时钟刻度走，会差一刻。允许差 16 ms。

只改了测试；`UiStall.cpp` 不动，因为截图插件 1.1.57 已经用这份源码发布了。改后满载下 `tst_uistall`、`tst_cpubusy` 各跑 6 次全部通过。

`tst_cpubusy` 覆盖：空闲不记、短时忙一下不记、一直忙的线程记下名字、占比和它所在的调用（本测试程序的模块）、期间画帧多的窗口记进 `counted` 而没画的不记、持续时每隔一段再记一次、结束记 `cpu-busy-end`、一次运行最多记几段、退出时不等正在做的那次查看。

实际程序里跑过一次（隔离配置，新配置第一次建内容索引，约 6 个核忙了 25 秒）：`cpu-busy`（含各窗口帧数）和 `cpu-busy-end` 都如实写下。那次忙得太短，“最忙的线程”那几条没在真实程序里出现，只由单元测试覆盖。

## 截图

没有界面变化，没有补海报。

## 官方插件

比对 `v0.66.0..HEAD` 改过的文件，再看各插件目标的编译输入（`build.ninja`）：
- **截图与录屏 `winshun.capture` 1.1.57**：编进了 `platform/UiStall.cpp`（改动）和 `platform/ThreadCalls.cpp`（新增），升版发布到插件库。行为没有变化，最低版本仍是 0.23.0，权限不变。安装包附带的 `library-plugins\winshun.capture` 与发布到插件库的是同一次构建，`WinShunCaptureApp.dll` 逐字节相同。
- **资源管理器标签页 1.2.1**：0.66.0 之后已单独发布，这次构建出的包版本号相同。
- 其余插件编进去的文件都没改，不重新发布。

## 安装与升级

- **隔离安装器测试** `tools/verify-installer.ps1`：**6/6 通过**（正常升级、自己的程序在运行、别的程序加载着库、别的程序在读文件、文件被独占、增量安装程序），见 `installer-test.json`。
- **增量包**：从本机留着、SHA256 与 GitHub 记录一致的 0.66.0、0.65.0、0.64.0 便携包各生成一份，分别是 7.0 MB、7.4 MB、9.1 MB，每份都经 `WinShunDelta apply` 还原并与部署目录逐文件比对一致。
- **本机应用内升级实测** `-Mode InApp`：
  - 本机装的 0.66.0 走软件内更新升到 0.67.0，下载的是 `WinShun-0.67.0-x64-delta-from-0.66.0.zip`（7,049,788 字节），用时 111 秒。
  - 升级前后都以普通权限运行；服务在运行，开机任务、设置和历史都保留（历史文件的 SHA256 不变）。
  - 装好的 `WinShun.exe`（`ff9c8575…`）与打包目录里的相同。新版本启动后的诊断日志里显卡是本机的 NVIDIA，没有 `cpu-busy`。
  - 程序日志有一行 “the plugins were not ready in time, the new version fetches the rest”，与 0.66.0 相同：插件更新由新版本接着做。
  - 结果见 `inapp-upgrade.json`。
- **没有覆盖的**：便携版自更新、安装向导、仅当前用户安装、`-Hold` 占用升级（这一版没有改 `installer/` 和 `src/updater`）；没有在真正没有显卡驱动的电脑上跑过新版本。

## 发布后核对

- GitHub Release `v0.67.0` 指向 `2b4979f5`（远端标签同样），8 个附件（三个安装/便携包、OCR 组件、三个增量包、`SHA256SUMS.txt`）的大小和 SHA256 都与本地一致。正式包里的 `WinShun.exe` 与上面实测过、本机已装的那份相同（`ff9c8575…`）：`13c50ef0` 之后只改了测试。
- 第一次发布在 `gh api` 处断网（unexpected EOF），没有发出任何东西；第二次在 `tst_uistall` 失败处停下（见“测试”一节），修好测试后第三次发布成功。
- 插件库：`winshun.capture` 1.1.57 已发布（`c77b001`），线上 index 的版本和 SHA256（`bceaa48e…`）都对，签名校验通过。
- Scoop：`bucket/winshun.json` 已改成 0.67.0（`74a53569`），hash 与公开的便携包一致。
- CNB：`release.ps1` 那一步回读大文件时卡住，报四个文件“不对”；之后单独运行 `scripts/cnb-mirror.ps1 -Tag v0.67.0 -SkipDownloadCheck` 补齐 8 个文件（只核对了大小）。
- lcstp.com：安装版和便携版两个接口都已是 0.67.0，文件名、大小、SHA256 与 `SHA256SUMS.txt` 一致，镜像里有 cnb.cool；说明末尾有增量行（0.66.0/0.65.0/0.64.0），没有立即推送行。
- 推送 Scoop 时一并推上了另一个会话在发布期间提交到 main 的 `b88fa7f8`（没装显卡驱动时提示一次）。它不在 `v0.67.0` 标签里，随下一版发布。