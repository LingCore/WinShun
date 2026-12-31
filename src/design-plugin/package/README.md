# 设计文件预览增强

启用后，在资源管理器选中 CorelDRAW 文件（`.cdr`）按空格，或在 Win顺 搜索结果里按 `Alt+P`。可以放大查看画布上的图案，包括保存在页面外的素材。

显示范围和清晰度取决于存文件时生成的预览图。老版本文件或没有可用画布图的文件，仍按原来的方式预览。插件只影响 Win顺 内置预览，不改变 QuickLook、Seer 或搜索结果里的小图。

无需安装 CorelDRAW。插件只声明画布图在文件里的位置，由 Win顺 的隔离进程读取，不解压到磁盘。

## Design file previews

Press Space in Explorer or `Alt+P` in WinShun search results to see the canvas preview stored in a CorelDRAW file. Zoom in to check artwork outside the page.

The saved preview determines what is visible and how sharp it looks. Older drawings and files without a usable preview open as before. Only WinShun’s built-in preview changes. QuickLook, Seer and result thumbnails are unaffected.

No CorelDRAW installation is required. The plugin specifies where to find the image. WinShun’s isolated reader extracts it in memory.
