# 公式识别的复制在剪贴板历史里显示成公式（#514）

问题：公式识别复制出来的 LaTeX、Markdown、Word 公式（MathML）、Typst 在剪贴板历史里只是一串代码，几个相近的公式分不清，也看不出是哪种格式。

做法：

- 截图插件复制时多画一张公式图（11 磅字号画 3 倍大，白底黑字），和格式一起交给 Win顺 的 `clipboard_copy`（新参数 `formula`、`look`）。
- Win顺 把这张图当作这一条的“原样图”（和 #367 Word/WPS 公式同一套）：列表里显示公式，详情写“LaTeX 公式”等，预览里公式在上、代码在下，底部写格式和字数。
- 粘贴不变：粘贴的还是选的格式；Word 格式同时放 MathML 两种剪贴板格式，从历史里再粘贴也一样。
- 格式记在已有的 `look` 列里（1 是原样图，2–5 是四种公式），不改表结构；旧版 Win顺 读到的仍是“有原样图”。
- 旧版 Win顺 不认识新参数时只复制文字；插件看不到 `{"formula": true}` 回复，Word 格式就照旧自己写 MathML。

验证：

| 方式 | 结果 |
|---|---|
| `ctest -R "^tst_clipboard$"`（新增 `formulaLook`） | 通过：格式随图保存，重启、撤销删除后还在；没有图时不算公式；改字后清掉；Word/WPS 的原样图不算公式 |
| `WinShunCapture.exe --app-dir <带 Qt 的 Win顺> --preview-formula <dir>`（本机没有识别模型，走不需要模型的分支） | 四种格式都带图（399×117，白底），画不出的 LaTeX 只复制文字，0 条警告。[formula-look.png](formula-look.png) |
| `WinShun.exe --preview-results <dir> --clipboard-send --renderer d3d11` | 退出码 0，0 条警告。行里显示公式图、详情是“LaTeX 公式”不是字数；预览公式在上、代码在下，底部“LaTeX 公式 · 10 字”。[clipboard-formula-preview.png](clipboard-formula-preview.png) |

未做：带真实识别模型的整条流程（本机没下载 115 MB 模型），以及插件经宿主 `clipboard_copy` 的实机复制（会动用户剪贴板）。
