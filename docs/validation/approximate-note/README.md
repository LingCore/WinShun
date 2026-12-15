# 猜出来的结果加醒目提示（主窗口、“打开/另存为”对话框搜索条）

起因：群里的反馈“太小了，我经常以为找到文件了”。搜 `659208`，没有任何名字含这串数字，引擎退到模糊匹配，排出的行有高亮、有图标、第 1 行默认选中，和真命中一个样；唯一的区别是列表顶上一行 12 px 灰字，被读了过去。对话框下方的搜索条同样会退到模糊匹配，却一个字的提示都没有，回车就把对话框带到一个并不对的文件。

## 做了什么

- 主窗口：提示从灰色小字改成一条提示条：正文色、正文字号（密集/紧凑 14 px、标准 16 px、宽松 18 px）、一个提示行高（28–40 px）、`Theme.tagFill` 中性底；“没找到”三个字垫一块强调色块（`Theme.accentFill` 底、`Theme.accentText` 白字、加粗），其余字不变。第一版只有灰条，旁边选中行的蓝底比它还抢眼，所以加了色块（用户建议“部分文字的下面可以有颜色”）。措辞：“没找到“xxx”，下面是相近的：”和“没找到叫“xxx”的，下面是读音相近的：”。
- 对话框搜索条：列表上方加同样的一条（`DialogBar::approximateLead` / `approximateNote`、`noteHeight`，30 px，与收藏分组条互斥，布局里和分组条一起从可用高度扣掉）。挑 exe 的对话框里按名字对上了应用程序时不显示。
- 提示分两段（`approximateLead`“没找到”、其余），`approximateHeading` 是两段合起来，给读屏和“有没有提示”用。
- 判断只有一处：`ws::approximationOf(rows)`（`SearchTypes.h`），主窗口和搜索条共用。

## 验证

| 检查 | 结果 |
|---|---|
| `ctest -R`：`tst_dialogbarsuggestions`（新增 `rowsFoundByFallbackSayHow`）、`tst_fuzzymatch`、`tst_launchernavigation`、`tst_dialogbarvisibility_software`、`tst_translate`、`tst_uilanguage` | 6 个都通过（色块改动后整套重新编译再跑的） |
| `--preview-results <目录> --approximate-note`：真实 Main.qml 与 DialogBarWindow.qml，每次 53 项（有提示条、高度、字号、字色与输入框同色、不截断、结果行在它下面不重叠；色块：白字在色块上的对比度 ≥ 4.5、色块在条内、真实画出的像素与色块颜色一致且与灰条差别大；读音与模糊两种措辞；改回名字提示条和它的高度一起消失；搜索条的提示文字随查询变化） | 全部通过：标准/紧凑/密集/宽松 四档界面大小、浅/深色、100%/150%/175% 缩放、fluent/brand/tactile/liquid（含玻璃）四种风格，共 11 组，440 px 最窄宽度也在每组里量过 |
| 真实“打开”对话框（另起的 PowerShell 进程弹出，`--probe-runtime … --file-dialog-window … --file-dialog-approximate`） | 通过：输入 `wsh`，搜索条在列表上方，提示行在列表顶端（`line_top` 0、`list_top` 30）、色块在提示行里、结果行在它下面、窗口高度 187 = 搜索框 44 + 提示行 30 + 2 行×52 + 边距 9、文字不截断；输入完整名字后提示行和它的 30 px 一起消失 |

截图（路径为合成数据）：[标准浅色](main-standard-light.png)、[标准深色](main-standard-dark.png)、[tactile 深色](main-tactile-dark.png)、[紧凑深色 150%](main-compact-dark-150.png)、[宽松浅色](main-roomy-light.png)、[最窄 440 px](main-narrow-440.png)、[按读音](main-reading.png)、[对话框搜索条的提示行](dialog-bar-note.png)（实机整张图里的结果行显示测试用的临时路径，不入库，只留这一条）。

## 没验证到

- 从任务栏打开的窗口（`fullHeight`，列表高度固定）里的样子：提示条占的高度从列表里扣，和原来的标题一样会挤掉一点结果行，只是多了几个像素；没出图。
- 对话框搜索条只在“列表在搜索框上方”这一种位置实机看过（这台电脑的对话框靠近屏幕底边）；列表在下方时用的是同一套 `y` 公式，没单独出图。125% 缩放下的对话框搜索条没测。
- 对话框搜索条的单行宽度：最窄的对话框宽度没量，文字用 `ElideRight`。
- 英文和俄文在主窗口里出图看过（`--english`、`--russian`，440 px 也放得下），对话框搜索条的英文、俄文没出图。
- 顺手发现并修了：俄文预览里结果行的日期显示成“МММ д”，俄文翻译把日期格式字符写成了西里尔字母，已改成拉丁的 `d MMM`（单独提交）。
