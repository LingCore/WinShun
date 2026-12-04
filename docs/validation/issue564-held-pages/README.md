# #564 闲置很久后面板出来慢：内存紧张时把留下的页锁在内存里

2026-12-04，本机（Windows 11 26200，32 GB，NVMe，150% 缩放），`build\release`。

## 反馈日志读出来的

反馈者：Windows 10 22H2，32 GB，781 万个文件，系统内存长期占用 70%–98%。诊断包里的 `trigger` 共 319 条：

| 距上次使用 | 条数 | 按下到看见（中位） | 超过 1 秒的 |
|---|---|---|---|
| 1 分钟内 | 78 | 62 ms | 1 |
| 1–10 分钟 | 78 | 102 ms | 6 |
| 10–60 分钟 | 104 | 196 ms | 11 |
| 1 小时以上 | 39 | 766 ms | 17，其中 16 条在 5 秒以上 |

- 最后两次：剪贴板闲置 13 小时后按快捷键，`seen_ms` 6187，其中 `frame_ms` 5218，期间缺页 6581 次（约 25 MB）；“打开/另存为”对话框下的面板 `ui-stall` 3843 ms，随后才有 `dialog-move`。
- 两次的 `ui-stall` 调用栈相同：界面线程在窗口曝光时等渲染线程，2 秒内界面线程与整个进程的 CPU 都是 0，也就是都在等磁盘把页读回来。
- 当时 `idle-trim` 记的是 `keep_mb` 349、`stayed_mb` 322：该留的页归还时确实留下了。慢是因为之后的十几个小时里 Windows 自己把它们收走了（按页龄，闲得最久的先走）。日志里有一次没归还过（`trimmed: false`）、闲置 26 分钟、内存 93% 的呼出同样用了 6.5 秒。
- 所以反馈里提的“不要回收”或“给个开关”帮不上忙：不归还，Windows 也照样收。

## 改动

- `PinnedPages`（`src/app/platform/HotPages.*`）：把一组页用 `VirtualLock` 锁在内存里，按需要调高工作集下限（不要特权），不再点名的页解锁。
- `IdleTrim`：系统内存紧张（≥ 70%）时，把 `keep` 回调给的那一份锁住，上限 `IdleTrim::pinnedMost()`（物理内存的 1/64，32–512 MB）。刚变紧张时、每次使用之后各做一次；回到宽裕就解锁。内存宽裕时一切照旧，不锁任何页。
- 对话框面板有了自己的热页（`App::m_barPages`）：对话框到前台时预读，归还后第一次出帧时学习。原先它不在保留范围里。
- 诊断：`idle-trim` 带 `pinned_mb` / `pin_refused`；1 秒以上的 `trigger` 带 `hard_faults`；主程序的 `ui-stall` 同时记其余线程的调用栈（`ui-stall-threads`），下次能直接看出渲染线程在等磁盘还是等显卡驱动。
- 探针 `--idle-open-check` 新增 `--idle-open-taken`（清备用列表前先把没锁住的页全部请出工作集，相当于 Windows 把保留页也收走）、`--with-dialog-bar`（面板也测，用探针自己的一个窗口代替对话框）、`--idle-open-no-hold`（关掉锁页和面板热页，作改前对照）。

## 复测

```powershell
# 先提权启动助手（收到 purge.request 时写出修改页并清空备用列表）：
Start-Process powershell.exe -Verb RunAs -WindowStyle Hidden -ArgumentList '-NoProfile','-File','tools\purge-standby.ps1','-Dir','<dir>'
build\release\WinShun.exe --probe-runtime <run> --idle-open-check --with-clipboard --with-dialog-bar --renderer d3d11 `
    --idle-open-cycles 4 --idle-open-index "C:\Windows;C:\Program Files" --idle-open-query setup `
    --idle-open-pressure <dir> --idle-open-taken --idle-open-memory-load 86 [--idle-open-no-hold]
```

每轮“闲置后”= 归还 → 没锁住的页全部请出工作集 → 清空备用列表 → 打开。同一个程序跑两遍，四轮的范围：

| 窗口 | 改前（`--idle-open-no-hold`）：硬缺页 | 按下到看见 | 改后：硬缺页 | 按下到看见 |
|---|---|---|---|---|
| 搜索框 | 1,146–2,360 | 178–880 ms | 194–367 | 58–108 ms |
| 剪贴板 | 1,893–2,862 | 585–1,846 ms | 154–192 | 31–51 ms |
| 对话框面板 | 1,035–1,233 | 93–303 ms | 42–64 | 11–12 ms |

- 改前那一遍有几轮赶上本机别的任务把 CPU 占满（探针的 `cpu` 为 1），它时间一栏的上限来自那几轮（CPU 空闲的几轮是 93–178 ms）；硬缺页数不受影响。
- 本机是空闲的 NVMe，一次硬缺页约 0.1–0.5 ms；反馈者那边约 0.8 ms 一次（6581 次 / 5.2 秒）。少掉九成硬缺页，对应的就是那几秒。
- 剩下的一两百次来自每次打开新分配的内存和学习时没见过的页，不在保留范围内。
- 代价：这一遍探针里锁住 125 MB（两个窗口和面板的热页、一次使用要用的页、文件名索引要通读的块），空闲时的私有工作集 76 MB（改前 19 MB）。只在系统内存紧张时如此，这部分本来就是紧张时特意留下不还的，区别只是 Windows 也拿不走了。
- 没在本机复现到秒级（磁盘太快），也没法验证反馈者的显卡一侧有没有另外的等待；新增的 `ui-stall-threads` 与 `hard_faults` 就是为这个留的。

## 测试

- `tst_hotpages` 20/20：新增 `heldPagesStayWhenTheWorkingSetIsEmptied`（锁住的页清空工作集后仍在；换一组页时旧的解锁、新的读回；解锁不把页请出去；工作集下限还原；锁住期间释放的内存不出错）。
- `tst_idletrim` 10/10：新增 `whatStaysIsHeldWhileWindowsIsShortOfMemory`（宽裕时不锁；变紧张后不等归还就锁；使用后把新学到的页锁上；回到宽裕解锁，随后可被收走）。
