# 压缩包预览（#739）验证记录

预览 zip、7z、rar、tar.gz 等压缩包时显示里面的文件夹和文件（读取在读文档的沙箱进程里，应用不解析压缩包）。设计与取舍见 `docs/使用说明.md` 的“预览文件 › 压缩包”和 `docs/architecture/indexing-and-search.md` 的“文档提取沙箱”。

## 测试

- `tst_archivepreview`（`ctest -R ^tst_archivepreview$`，28 项通过，1 项中文拼音排序在本机跳过）：真实的 `WinShunExtract.exe`（受限令牌、低完整性）读 `tests/fixtures/archives` 里的 zip（UTF-8 标志、GBK、无标志的 UTF-8）、7z、rar4/rar5、tar、tar.gz、tar.xz、只加密内容的 7z、加密文件名的 7z/rar、不是压缩包的 .zip、被截断的 zip、不存在的文件、文件夹；协议载荷的往返和各种伪造长度（应用逐段校验）；`ArchiveTree`（补出压缩包没有条目的文件夹、排序、行数截断、按层选行、100 层深的路径、空路径、`..`）。
- `tst_archivepreviewwindow`、`tst_archivepreviewwindow_scaled`：离屏探针 `WinShun.exe --preview-results <目录> --archive-preview --fixtures tests/fixtures/archives`，在预览窗口里检查列表、点文件夹展开/收起（真发鼠标事件）、各条提示、读不了时的信息卡、关闭后释放行；后者 150%、英文、最窄窗口（360 px）。
- 同时跑过且通过：`tst_archive`（插件，Lister 搬了位置）、`tst_encoding`、`tst_uilanguage`、`tst_previewplacement`、`tst_previewinteractions`（含 scaled）、`tst_core` 的 `docExtractorSandbox` 和 `docExtractorReadsLargeAlone`。

## 数字（本机，Release）

| 项 | 结果 |
|---|---|
| 读 5 万成员的 zip（7.3 MB） | 65 ms，读取进程占 12 MB |
| 读 20 万成员的 zip（29 MB，到上限 20 万成员停止并说明） | 239 ms，读取进程占 48 MB |
| 把 20 万成员建成树（只做前 5000 行） | 146–273 ms |
| 400 MB 的 .tar.gz，时间只给 1 ms | 10 ms 返回，已读到的 1 项，说明“只读到一部分”；给 20 s 则 81 ms 读完 |
| `WinShunExtract.exe` | 305 KB → 755 KB（新增系统库依赖只有 `bcrypt.dll`） |
| `WinShun.exe` | 52.45 MB → 52.63 MB |

读取进程空闲 30 s 后自己退出（原有机制），平时不占内存。

## 截图（离屏出图，`QT_FONT_DPI=96`）

探针在 简体中文/English/Русский、浅/深、100%/125%/150%/175%、默认/最窄窗口（360 px）、fluent/brand/tactile 的几种组合下出了图（每组 9 张：项目包、很多文件的包、空包、内容加密、文件名加密、被截断、不是压缩包、GBK 名字），看过其中的主要几种（项目包、很多文件的包、内容加密、被截断、文件名加密、不是压缩包），无截断、无重叠；其余组合靠探针里的检查项（摘要不被截断、行数、点击展开）守着。这里只留六张：

| 文件 | 内容 |
|---|---|
| `zh-light-project.png` | 一个项目包：顶上的统计，顶层文件夹展开、里面分层 |
| `zh-dark-175-tactile-project.png` | 深色、175%、tactile 风格 |
| `en-dark-150-many.png` | 6200 个文件的包：每个顶层文件夹都在，每行写里面几项；顶上说“还有 1263 项没有显示” |
| `ru-narrow-locked-files.png` | 最窄窗口、俄文；内容加了密码的文件带锁 |
| `ru-narrow-cut-short.png` | 不完整的 zip：列出读到的部分并说明 |
| `en-dark-narrow-locked-names.png` | 文件名也加密的 7z：信息卡里写明原因 |

## 没有验证到的

- 在真实的资源管理器里按空格（要退出正在运行的 Win顺，按约定先问用户，没做）；搜索面板的“预览”页和剪贴板里复制压缩包时的预览用的是同一个 `PreviewBody`，没单独跑。
- Win10 虚拟机、冷启动被杀毒软件扫描的耗时、真实的几个 GB 的压缩包。
- 中文按拼音排序只在系统区域为 zh-CN 时生效（本机是 en-US，测试在此跳过）；排序用系统的 `CompareStringEx`，和资源管理器同一套。
