# 模型预览 · Model preview

插件库里的 C++ 常驻插件（`WinShunModels.exe`，源码在 `src/modelview-plugin`）。设置 → 插件 → 插件库 里装上**模型预览**并打开即可；第一次用到时才启动，平时不占后台。

**打开**
- 搜索框输入 `模型`（或 `fbx`、`model`），Enter 选一个 FBX 文件。
- 资源管理器里双击 `.fbx`：插件跑过一次后就已经登记好，第一次 Windows 会问用哪个程序打开，选「Win顺 模型预览」并勾上始终使用，之后双击直接打开。
- 右键 `.fbx` →「预览模型」；把文件拖进窗口也可以，一次拖几个就开几个标签页。

**看**
- 左键拖动旋转，右键或中键拖动平移，滚轮缩放，双击回到打开时的角度。
- 工具栏切 线框、地面网格、坐标轴、材质贴图，对所有标签页一并生效；「重置视图」回到初始角度。
- 底栏是顶点、三角面、网格、材质、贴图的数量和载入用时；打不开的文件写明原因。

**快捷键**：Ctrl+O 打开、Ctrl+W 关闭当前标签页、Ctrl+Tab 切换标签页、Home 重置视图。

**能力**：只读你打开来看的 FBX 文件和它引用的贴图；不联网，不改文件，不启动别的程序。支持的模型：ufbx 读得出的 FBX（二进制和 ASCII，静态网格、材质、贴图）；骨骼动画暂不播放。

---

A resident C++ plugin in the plugin library (Settings → Plugins → Plugin library), not in the setup; it starts the first time it is used. Type `模型`, `fbx` or `model` in the search box and Enter to pick a file, double-click a `.fbx` in Explorer (after the first run the plugin is registered; Windows asks once which app opens `.fbx` — choose Win顺 模型预览 and always use it), right-click one for Preview model, or drop files on the window (each opens a tab). Drag with the left button to turn the model, right or middle drag to move it, the wheel to zoom, double-click to go back to the opening angle. The toolbar switches wireframe, ground grid, axes and textures for all tabs, and 重置视图 returns to the opening angle. The footer lists vertices, triangles, meshes, materials and textures and how long the file took; a file that cannot be read says why. Keys: Ctrl+O open, Ctrl+W close the tab, Ctrl+Tab switch tabs, Home reset the view. It reads only the FBX files and textures you open, with no network, no file changes and no other programs. ufbx reads binary and ASCII FBX with static meshes, materials and textures; skeletal animation is not played yet.
