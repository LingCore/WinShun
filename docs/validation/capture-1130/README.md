# 2026-11-30：#518 #519 #520 #521

## #521 / #520 打码

- 原因：智能打码的打码块和点文字行的打码进文档时不带 id（0），按 id 查找的撤销、换样式、删除都把它们当成同一个对象；旧版本存下的编辑图再打开时同样如此。
- 修复：`AddItems::apply` 给 id 为 0 的对象分配新 id，`AnnotationFormat::parse` 给存档里 id 为 0 的对象补 id（不丢弃）。
- 测试：`tst_annotate`（`itemsAddedWithoutIdsGetTheirOwn`、`formatGivesIdsToItemsSavedWithout`）、`tst_annotmodel`（`textLineClickHidesTheWordsInEveryKind`）通过。
- 屏幕核对：`WinShunCapture.exe --preview-capture-tools <dir> --overlay-pixels --redact`，四种打码（框、笔刷）在 100% / 125% 下：刚按下时选区内除按下点、放大镜和工具条外与冻结画面一致；画完后屏幕像素与 `composed()` 一致。
- #520 的“大块白区”：报告者补充说，选了打码工具、刚按下鼠标还没拖动，白块就出现了。从截图看，白块边缘对齐打码层 256 像素分块，块内是向上错开约 105 像素的画面和下方一片纯色，像是打码层用了一张和屏幕上不同（更早）的画面。本机在 100% / 125% 下按下时选区不变，没有复现，原因未明，已请报告者出现时导出诊断日志。工具条在画的时候淡出是有意设计。

## #519 长截图黑块

- 原因：报告者的系统把设了 `WDA_EXCLUDEFROMCAPTURE` 的控制条画成黑块，混进了帧里。选区占满整屏时控制条放在选区底部，所以每一帧拼进来的新内容上都有它。
- 修复：控制条等第一帧取到后才显示（最多等 250 ms）；放不到选区外面时放在选区顶部；自己的窗口如果压到过选区上四分之一，成图开头这几行改用第一帧的内容。滚到底自动结束和点完成走同一条路。
- 模拟该系统：`--black-in-frames`，压在选区上的自己窗口用 `WDA_MONITOR` 画黑。
- `WinShunCapture.exe --preview-long-capture <dir> --renderer d3d11` 加下列参数，全部退出码 0、与期望页面差异 0：
  - 无参数（普通）、`--up`、`--both`、`--copy`、`--cancel`、横向、预览窗压在选区上、`--edge`
  - `--fill`、`--fill --black-in-frames`（WGC 与 `--bitblt` 各一次）
  - `--auto`、`--fill --black-in-frames --auto`
- 测试：`tst_stitch`（`coveredTopKeepsTheFirstFrame`）、`tst_capture`（`longCapturePanelInsideAtTheTop`）通过。
- 未能复现：EmEditor 里“没截全所有行”。本机不能运行 EmEditor，已请报告者在新版本上复现后发诊断。

## #518 插件快捷键被拒的原因

- 插件经 `register_hotkeys` 要的键，如果 Windows 不给，原因用红字写在设置页里该快捷键下面，和命令快捷键的写法一样。
- `WinShun.exe --preview-plugins <png> --keyword-check`，100% / 150% 各一次，全部通过：
  - 原样：不显示
  - 被拒：红字在录制框下方，提示文字在红字下方，都在该行之内
  - 别的键被拒：不显示

![150% 下的插件卡片](518-setting-hotkey-error-150.png)
