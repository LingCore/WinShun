# #513 粘贴文字时崩溃：验证记录

## 报告者的诊断包

- 版本 0.53.0，Windows 11 26H2，管理员运行。
- 崩溃记录（events.jsonl `app-crash`）：`c0000005 at qwindows.dll+94ca0`，主线程。
- 调用栈：主循环 → Qt Quick 按键 → `QMimeData` 取文字 → qwindows 的文字转换（`QWindowsMimeText::convertToMime` → `getData`）→ `qwindows.dll+94ca0`。
- `qwindows.dll+94ca0` 是 CFG 间接调用的 `jmp rax`。被调用的是 `s.pstm->Seek`，而它的地址是从 HGLOBAL 内存里的文字读出来的，不是合法的 x64 地址，所以在这条指令上出错。
- 同一份诊断里，剪贴板历史多次读到某个程序的 `CF_UNICODETEXT` 为空（`empty-or-unreadable`、`data_error 0`）。第一次以 HGLOBAL 要文字没要到，Qt 就会改成要流，正是这个条件。

## 原因（Qt 6.12.0 源码 `qwindowsmimeregistry.cpp` `getData`）

HGLOBAL 没要到或为空时，Qt 改要 `TYMED_ISTREAM`。拿到结果后它不检查 `s.tymed`，直接调 `s.pstm->Seek`。对方要流时照样给 HGLOBAL，句柄就被当成流来调用。6.12.1 和 dev 分支也是一样。

## 复现与修复验证（`tests/tst_clipboardtext.cpp`）

测试用自己写的 `IDataObject` 扮演那个程序：以 HGLOBAL 要文字时失败，要流时给 HGLOBAL。测试把它交给 Qt 窗口的拖放目标（`OleDropTargetInterface`），再用 `QMimeData::text()` 读文字，和粘贴走的是同一个转换器。全程不碰系统剪贴板。

| 运行 | 结果 |
|---|---|
| `WS_WITHOUT_TEXT_READER=1`（只有 Qt 自己的读取） | `dropThroughQt` 崩溃，`Exception code 0xc0000005`，异常地址减 qwindows.dll 基址 = **`qwindows.dll+94ca0`**，与报告者的崩溃同一偏移 |
| 装上 `clipboardtext::install()` | 10 项全部通过：拖放读到原文（CRLF 转为 LF，`text/plain` 字节为 UTF-8）；要流给 HGLOBAL、先给空 HGLOBAL、真流（停在末尾）、S_OK 却什么都没给、无结尾 NUL 且字节数为奇数、只有 `CF_TEXT`、没有文字 |

`ctest -R "^(tst_clipboardtext|tst_encoding)$"`：2/2 通过。主程序离屏预览 `--footer-status` 正常启动出图，唯一警告是首次搜索结果出得慢的计时提示。

## 覆盖范围

主程序（含剪贴板显示进程等走预览分支的进程），以及截图、开发工具、手势编辑器、图片文字搜索四个插件的界面进程。
