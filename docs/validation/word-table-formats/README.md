# Word 表格和带格式文字进剪贴板历史（#729）

问题：从 Word 复制的表格，历史里粘出来只有文字没有表格；全空的表格整个没记下。原因是 Word 的复制一律只存纯文字（防止多图选区生成数百 MiB 的 RTF，见 [word-clipboard-f19](../word-clipboard-f19/README.md)）。

方法：Windows 11、Word 16.0，在私有窗口站里起真实的 Word，用 COM 复制；监听用真实的 `ClipboardWatcher`（跑在和 Word 同一个桌面上的观察者测试里）。不碰用户的剪贴板，不用用户正在运行的程序。

## Word 往剪贴板放什么

每次复制都是同样 18 种格式：`DataObject`、`Object Descriptor`、`Rich Text Format`、`HTML Format`、`CF_TEXT`、`CF_UNICODETEXT`、`CF_ENHMETAFILE`、`CF_METAFILEPICT`、`Embed Source`、`Native`、`OwnerLink`、`Link Source`、`Link Source Descriptor`、`ObjectLink`、`Hyperlink`、`Ole Private Data`、`CF_LOCALE`、`CF_OEMTEXT`。

- `HTML Format` 在这个无人值守的测试桌面上取不到：`GetClipboardData` 返回空（要 11–100 ms，`GetLastError` 为 0）；改用 OLE（`OleGetClipboard`），HGLOBAL、流、存储三种方式的 `GetData` 都返回“剪贴板数据无效”（`0x800401D3`）；换成 `Range.Copy`、让 Word 可见也一样。真实的 Ctrl+C 没法试（这个桌面上 Word 拿不到前台，连格式都不放）。**真实桌面上也一样**（见下面的“真实桌面实测”），这次能带格式的只有 RTF。程序在复制 Word 表格时仍会多问一次 HTML 并把结果记进诊断包的 `clipboard.word_html_probe`，用来看别的 Word 版本是否不同。
- 全空的 3×3 表格，文字是 `\t\t\r\n\t\t\r\n\t\t\r\n`，被当成“没有文字”，旧代码又不读富格式也不取图，整条丢掉。
- 一张行内图、浮动图或表格里的图，在文字里只是一个空格，没法靠文字判断有没有图。
- 图片让 RTF 暴涨（RTF 把每张图再按位图写一遍），其余对象不会：文本框 44 KB、形状 44 KB、艺术字 70 KB。

| 选区 | 文字 | RTF | `Native`（读一次） |
|---|---:|---:|---:|
| 3×3 带格式表格 | 98 B | 48 KB，2–7 ms | 17 KB，约 25 ms |
| 40×6 表格 | 2.8 KB | 119 KB，11 ms | 32 KB，124 ms |
| 220×12 表格 | 36 KB，187 ms | 724 KB，135 ms | 43 KB，**425 ms** |
| 一行文字 + 1 张图 | 56 B | **4.4 MB**，64 ms | 123 KB |
| 28 张相同的图 | — | **121 MB**，1.6 s | 182 KB，100 ms |
| 28 张不同的照片 | — | **175 MB**，3.2 s | 10.8 MB，**1.0 s** |

`Native` 是选区存成的文档，一个 OLE 复合文件，里面的 `Package` 流是 .docx 压缩包。压缩包里的文件名是明文，直接搜字节即可：`word/document.xml` 在每种选区里都有，`word/media/` 只在带图（行内、浮动、表格里的图，艺术字也算）时出现。所以它能可靠地判断有没有图；而它的大小不行（28 张相同的图只有 182 KB，RTF 却是 121 MB）。

## 做法

文字 ≤ 8K 字符、没有“单独成行或成格、只有空格”的行（图的占位）、`Native`（≤ 1 MiB）里有 `word/document.xml` 且没有图/对象/图表/图示的部分，才读 RTF 一并记下。否则照旧只存文字，不碰 RTF。全空的表格在 RTF 含 `\trowd` 时保留，列表显示“空白表格”。

## 真实 Word + 真实 `ClipboardWatcher`

“持锁”是监听读这次复制占用剪贴板的时间。Word 每次复制会触发两次读取，表里取其中一次。

| 复制的内容 | 记下了什么 | 持锁 |
|---|---|---:|
| 3×3 带格式表格 | 文字 + RTF 48 KB（含 `\trowd`） | 30 ms |
| 3×3 全空表格 | 制表符和换行 + RTF 47 KB，列表“空白表格” | — |
| 几个空段落 | 不记（没有文字，也不是表格） | — |
| 加粗红字 | 文字 + RTF 43 KB | — |
| 一行文字 + 1 张图（同一段） | 只存文字，没读 RTF | 55 ms |
| 第一行末尾 1 张图 | 只存文字，没读 RTF | 59–66 ms |
| 表格单元格里 1 张图 | 只存文字，没读 RTF | 42–43 ms |
| 28 张不同的照片，各占一行 | 只存文字，没读 `Native` 也没读 RTF | **1 ms** |
| 28 张不同的照片，挤在同一段 | 只存文字，读了 `Native`，没读 RTF | **712–727 ms** |
| 220×12 表格（18,064 个字符） | 只存文字（超过 8K） | 166–182 ms（Word 生成文字的时间） |
| 40×6 表格 | 文字 + RTF 119 KB | 131–137 ms |

作对比：监听若认不出所有者是 Word（我第一次把观察者和 Word 放在不同桌面上，跨桌面取不到所有者的进程），就按普通程序读 RTF，28 张不同的照片读了 175 MB、持锁 2.3 s。这是旧的 F19 问题，本次没有重现。

最坏情况是“很多张图挤在同一段”：要读一次 `Native` 才知道有图，约 0.7 s，仍比不判断就读 RTF（2–3 s、175 MB）好得多，但比旧的 1 ms 慢。

## 把记下的内容粘回去

放回剪贴板的只有文字和 RTF（和 Win顺 粘贴时写的一样），再粘贴：

| 粘到 | 结果 |
|---|---|
| Word | 3×3 表格还是 3×3 表格，首行加粗、底色与直接复制粘贴一致；全空表格还是 3×3 表格；40×6 表格 40 行 6 列、首行加粗；加粗红字原样。 |
| Excel | 3×3 表格进 A1:C3，和直接从 Word 复制粘贴一样；全空表格什么都不填；40×6 进 A1:F40。 |
| PowerPoint | **文本框**，里面是用制表符隔开的文字，不是 PowerPoint 表格。 |

没验证到：PowerPoint 里直接 Ctrl+V Word 的表格会得到什么。我的测试环境里 PowerPoint 对 Word 直接复制的内容一律报“剪贴板为空或不能粘到这里”（`Shapes.Paste` 和 `View.Paste` 都一样），没法对照。PowerPoint 做成表格大概要用 Word 的 HTML，而 HTML 在真实桌面上也取不到（见下面的“真实桌面实测”），所以没法确认，目前也没有办法做成表格。Ditto 取不到内存块时会改读流，这里流和存储两种方式也试过，Word 的 HTML 同样取不到，不是取法的问题。

## 真实桌面实测（2026-12-15，Word 16.0，用户的真实桌面）

用 Win顺 的监听代码（不是用户装的那个，另起一个只读的旁听程序）旁听真实剪贴板，起一个 Word 复制 3×3 带格式表格；用户空闲 45 s 以上才开始，复制前后只记数字。

| 项 | 结果 |
|---|---|
| 程序调用的复制（`Selection.Copy`），从另一个进程用 OLE 取 HTML | 内存块、流两种方式都返回“剪贴板数据无效”（`0x800401D3`） |
| 真实 Ctrl+C（Word 在前台，前台已确认），同样取 HTML | 同上 |
| 监听代码的诊断 `word_html_probe` | `probes` 3、`readable` 0、`unreadable` 3、`last_bytes` 0、`last_elapsed_us` 约 7700、`last_error` 0 |
| 监听代码对这三次复制 | 都记下了文字和 RTF（48 KB，含 `\trowd`），占剪贴板 8–27 ms |

所以 Word 16.0 在真实桌面上也不把 HTML 给剪贴板读取者；“用 Word 的 HTML 把表格粘进 PowerPoint 变成表格”这条路在这台电脑上走不通。别的 Word 版本是否不同，由诊断回答。

## 诊断里记什么，怎么读

在 Word 里复制一个表格（每次运行最多问 5 次），到 **设置 › 常规 › 诊断日志** 点 **导出诊断日志**，打开 `summary.json` 里的 `clipboard.word_html_probe`：

| 字段 | 意思 |
|---|---|
| `probes` / `max_probes` | 问过几次 / 每次运行最多几次 |
| `readable` / `unreadable` | Word 给了 HTML 几次 / 没给几次 |
| `last_bytes` | 最近一次的字节数 |
| `last_has_table_tag` | 最近一次的 HTML 里有没有 `<table` |
| `last_elapsed_us` | 最近一次问了多久（微秒） |
| `last_error` | 没给时 Windows 的错误码 |
| `last_at` | 最近一次的时间（UTC） |

另外 `recent_reads` 里对应那次读取有 `word_html_bytes`。只记数字，HTML 本身不保存、不进历史。

读法：`readable` 大于 0 且 `last_has_table_tag` 为 `true`，说明真实桌面上 Word 给得出带表格的 HTML，值得再做“Word 表格粘进 PowerPoint 变表格”；`readable` 一直是 0、`unreadable` 在涨，说明 Word 在这台电脑上也不给，这件事就不用做了。

## 测试

- `tst_pinclipboard`：新增 `watcherReadsWordRtfOnlyWhenTheSelectionHasNoPicture`，11 行，在改名为 `WINWORD.EXE` 的进程里跑，数每种格式被要了几次。旧代码上 7 行失败（表格拿不到 RTF、全空表格没记、没去查 `Native`），新代码全过。
- `tst_pinclipboard`：新增 `watcherNotesWhetherWordGivesItsHtmlForATable`，7 行：给了 HTML、HTML 里没有表格标记、宣称有却没给、不是表格、没宣称 HTML、选区里有图、每次运行最多问 5 次；检查累计数字、HTML 不被保存、导出里没有内容。旧代码上 4 行失败（该记的没记）。
- `tst_clipselect`：Word 的全空表格（只有 RTF）标题是“空白表格”。
- 同时重跑 `tst_pinclipboard` 里原有的 Word 用例和 `tst_clipremote`，全过。
