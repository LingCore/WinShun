# 闲置两小时还占 145 MB：“内存紧张”只看了已用百分比

2026-12-08，本机（Windows 11 26200，32 GB，NVMe，150% 缩放），工作树 `.worktrees/idle-memory`，`build\idle-memory\app`。

## 反馈

用户群里的任务管理器截图：“至少两个小时内，没有用 win顺”，Win顺 一行 145.5 MB。用户看到的是“没有归还”。

## 在本机看到的

本机运行中的 Win顺 当时也是 167 MB（私有工作集），系统内存已用 75%，而空闲页（Free & Zero）还有 6 GB、可用 7.8 GB。诊断日志（`%LOCALAPPDATA%\WinShun\diagnostics\events*.jsonl`）里带 `stayed_mb` 的 `idle-trim` 共 349 条：

| 归还时的状态 | 条数 | 归还后留下（`stayed_mb`） | 系统内存已用 |
|---|---|---|---|
| 宽裕 | 44 | 0–36 MB，中位 28 | 58%–69% |
| “紧张”（已用 ≥ 70%） | 305 | 61–155 MB，中位 132，锁住 60–195 MB | 66%–97%，中位 71% |

305 条“紧张”里，已用 ≥ 88%（32 GB 的电脑可用不足 4 GB）的只有 7 条。也就是这台电脑大部分时间被当成内存紧张，闲着的 Win顺 留着并锁住一百多 MB，数字和反馈里的 145 MB 对得上。归还本身在工作，是“紧张”的判定只看了百分比：70% 是为 8–16 GB 的电脑定的（#471、#500），32 GB 用到 70% 还剩 9.6 GB，这时还回去的页并不会被别的程序占走。

顺带查到的同类问题：睡眠唤醒后“先不归还，直到用过一次 Win顺”没有期限，唤醒后一直干别的事的电脑，后台把文件索引读回来之后整天都不还。

## 改动

- `IdleTrim::shortOf`：已用 ≥ 70% **且** 可用物理内存（`MEMORYSTATUSEX::ullAvailPhys`）不足 4 GB 才算紧张；回到 65% 以下或 5 GB 以上才算宽裕。8 GB 的电脑与原来一致（70% 时剩 2.4 GB），16 GB 从 75% 起算，32 GB 从 87.5% 起算。每 30 秒检查一次，变紧张时照旧在后台线程把该留的读回并锁住。主程序和编入 `IdleTrim.cpp` 的插件（截图、开发工具、鼠标手势、图片文字搜索）同一规则。
- 唤醒后的保留最多 10 分钟（按醒着的时间算），到时间没用过也照常归还；下次呼出要用的热页归还时本来就留着。
- 运行状况页那一行说清楚归还的情况（`IdleTrim::account` → `HealthMonitor::trimText`）：上次归还的时间、还了多少、**留下多少**；闲置时超过一分钟没有归还的，写“几点起没有归还”和原因（唤醒后先留 10 分钟、正在载入/更新文件索引、正在读文件内容、有窗口还开着）；紧张时写“系统可用内存只剩 N GB：下次呼出和搜索要用的 M MB 先留着，内存宽裕后归还”。打开设置本身算在用，所以原因是在闲置检查时记下、留到下一次归还为止的。隔天的时间带日期。
- 诊断：`idle-trim` 记录带 `available_mb`；诊断包 `idle_trim` 带 `available_mb`、`held`、`held_since`、`stayed_after_trim_mb`。
- 探针 `--idle-open-check` 新增 `--idle-open-memory-available <GB>`；预览 `--preview-settings` 新增 `--health-held resumed|busy|window`。

没有做的：没有加“总是全部归还”的开关。内存真紧张时全部归还，下次呼出要从硬盘读回，会卡几秒（#471、#564）；默认行为改对之后，这个开关只会让人把自己的电脑调慢。

## 真实程序对比

```powershell
build\idle-memory\app\WinShun.exe --probe-runtime <run> --idle-open-check --with-clipboard --renderer d3d11 `
    --idle-open-cycles 3 --idle-open-index "C:\Windows;C:\Program Files" --idle-open-query setup `
    --idle-open-memory-load 75 [--idle-open-memory-available 8]
```

独立配置的真实程序，索引约 27.6 万项（本机用户的索引约 330 万项，文件索引那一份相应更大），不发送任何输入。

| 情况 | 日志 | 闲置时私有工作集 | 锁在内存里 | 闲置后呼出（搜索框 / 剪贴板） | 第一次搜索 | 硬缺页 |
|---|---|---|---|---|---|---|
| 已用 75%，只按百分比（改前的判定） | `keeping 82–106 MB (Windows short of memory…)` | 67 MB | 102 MB | 28–42 / 10–60 ms | 12–19 ms | 0 |
| 已用 75%，可用 8 GB（改后） | `keeping 63–64 MB` | 21 MB | 0 | 39–50 / 12–36 ms | 14–19 ms | 0 |
| 本机真实状态（已用 64%，可用 11 GB） | `keeping 63 MB` | 21 MB | 0 | 52–79 / 12–52 ms | 16–19 ms | 0 |

少占的那部分没有换来更慢的呼出或搜索。

## 测试

- `ctest -R ^tst_idletrim$`：13/13 通过。新增 `shortOfMemoryIsLittleLeftToo`（判定表，以及“已用 75%、可用 8 GB”时只留平时那一份、不锁页、日志带 `available_mb`）、`heldAfterResumeForAWhileOnly`（唤醒后一直不用，到时间照常归还）、`accountTellsWhatKeptTheMemory`（后台在忙、窗口开着时记下原因和起始时间，归还后清掉）。原有“紧张时多留、锁住”的用例不变。
- 编译通过：`WinShun`、`WinShunCapture`、`WinShunDevTools`、`WinShunGestures`、`WinShunOcrSearch`。
- 排版：`--preview-settings <dir> --page 10 --health-idle [--health-memory-load 86|90] [--health-held resumed|busy|window]`，中文 100% 浅色、150% 深色，英文 150% 浅色、200% 深色，最长的组合（没归还的原因 + 内存紧张两行）不挤按钮。

没有做的验证：没有让电脑真的睡眠再唤醒（唤醒后的期限由单元测试覆盖）；反馈者那台电脑的内存大小不知道，“是紧张模式”是按数字对上的推断，新版本的运行状况页会直接写出原因。

![平时](health-normal.png)

![内存紧张，且闲置时没有归还](health-short-held.png)

![英文 200% 深色](health-en-200-dark.png)
