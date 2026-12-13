# 模型预览 · Model preview

插件库里的插件。设置 → 插件 → 插件库 里装上**模型预览**并打开；用到时才启动，关掉窗口就把模型占的内存还回去。

**打开**
- 搜索框输入 `模型`（或 `fbx`、`obj`、`model`），Enter 选一个模型文件（FBX、OBJ）。
- 在搜索结果里对 `.fbx`、`.obj` 右键 →「预览模型」。
- 把文件拖进窗口，一次拖几个就开几个标签页。
- 想在资源管理器里双击直接打开：打开窗口右上角的开关**双击 .fbx、.obj 在这里打开**，资源管理器的右键菜单里也会有「预览模型」。如果这台电脑原来用别的程序打开这类文件，再右键文件 →“打开方式”→ 选「Win顺 模型预览」→ 始终。不想要了关掉开关即可（卸载插件前先关掉）。

**看**
- 左键拖动旋转，右键或中键拖动平移，滚轮缩放，双击回到打开时的角度。
- 工具栏切 线框、地面网格、坐标轴、材质贴图。
- 底栏是顶点、三角面、网格、材质、贴图的数量。打不开的文件会写明原因。

**贴图没显示？** 把贴图文件放到模型所在的文件夹（或其中的 `textures` 文件夹）里。支持 PNG、JPG、TGA、BMP，也认打包在 FBX 里的贴图；OBJ 用同目录 `.mtl` 里写的材质和贴图。

**快捷键**：Ctrl+O 打开、Ctrl+W 关闭当前标签页、Ctrl+Tab 切换标签页、Home 重置视图、Esc 关闭窗口。

**能力**：只读你打开来看的模型文件和它用到的贴图；不联网，不改你的文件。只有打开上面那个开关时，才在当前用户的注册表里登记 `.fbx`、`.obj` 的打开方式和右键菜单。支持二进制和 ASCII 的 FBX（静态网格、材质、贴图）和 OBJ（含 `.mtl` 材质）；骨骼动画暂不播放。

---

A plugin in the plugin library (Settings → Plugins → Plugin library); it starts when first used. Type `模型`, `fbx`, `obj` or `model` in the search box and Enter to pick a model file (FBX or OBJ), right-click a `.fbx` or `.obj` result for Preview model, or drop files on the window (each opens a tab). To have a double-click in Explorer open them here (with Preview model in Explorer's menu), turn on **Open .fbx and .obj files here** at the top right of the window; if another program already opens them, also right-click a file → Open with → Win顺 模型预览 → Always. Turn the switch off to undo it (do so before removing the plugin).

Drag with the left button to turn the model, right or middle drag to move it, the wheel to zoom, double-click to go back to the opening angle. The toolbar switches wireframe, ground grid, axes and textures. A file that cannot be read says why. Textures are looked for inside the FBX, in the OBJ's `.mtl` and in the model's folder and its `textures` folder (PNG, JPEG, TGA, BMP). Keys: Ctrl+O open, Ctrl+W close the tab, Ctrl+Tab switch tabs, Home reset the view, Esc close.

It reads only the model files you open and their textures, with no network and no changes to your files; the one thing it writes to Windows is the `.fbx` and `.obj` associations and menu items, and only while that switch is on. Binary and ASCII FBX and OBJ with `.mtl` (static meshes, materials and textures); skeletal animation is not played.
