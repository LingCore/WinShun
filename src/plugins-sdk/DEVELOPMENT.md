# 用 AI 开发 Win顺 插件

先在 Win顺 的 **设置 › 插件 › 开发者** 创建模板，再把这个文件和同目录的 `plugin.json`、脚本、SDK 一起交给编程助手。模板已经能运行，保留协议接入后直接实现功能。

> 编程助手也可直接通过 `npx skills add LingCore/WinShun --skill winshun-plugin-dev` 安装同一套说明，不必每次粘贴提示词。

## 参考文档

- 协议与示例：https://github.com/LingCore/WinShun/blob/main/docs/plugins.md（英文：`docs/plugins.en.md`）
- 清单 JSON Schema：https://raw.githubusercontent.com/LingCore/WinShun-plugins/main/schema/plugin.schema.json
- SDK（Python / PowerShell / C++）：https://github.com/LingCore/WinShun/tree/main/src/plugins-sdk
- 插件库投稿规则：https://github.com/LingCore/WinShun-plugins/blob/main/CONTRIBUTING.md

## 实现约束

1. **先核对协议再写代码**：给 `plugin.json` 加 `$schema` 获得校验。零代码能完成的需求优先零代码；已有脚本模板不必硬改常驻进程。
2. **查询无副作用**：查询只返回结果，不删除文件、不启动程序、不修改剪贴板；动作只在用户触发 `Enter` 或显式 action 时执行。
3. **最小权限原则**：只申请实际使用的权限并在 README 说明原因。普通插件以标准用户权限运行，权限声明不等于 OS 沙箱（仅 `strict` 沙箱具 OS 级强制限制）；非必要不申请 `elevated`（仅自带 exe 且确实需要操作管理员窗口时使用）。插件安装后默认关闭，首次启用由用户在 Win顺 窗口确认权限。
4. **数据与密钥边界**：运行数据写入 `WS_DATA_DIR`；密钥使用 `password` 型设置项（存 Windows 凭据管理器），不写入源码、普通配置或日志。C++ 里 `dataDir()` 等路径是 UTF-8 的 `std::string`，写文件用 `dataPath()` / `fsPath()`（或 `winshun::wide()` 配 W 函数），不要直接交给 `std::filesystem::path(字符串)`、`std::ofstream(字符串)`、`fopen`：它们按 ANSI 代码页读，中文目录会被写成一个乱码文件夹。
5. **洁净协议输出**：`stdout` 只输出 UTF-8 协议 JSON，日志和错误写 `stderr`。常驻插件每行一条 JSON-RPC 消息并及时 flush；PowerShell 脚本保存为带 BOM 的 UTF-8（兼容 PowerShell 5.1）。
6. **可读结果与健壮性**：提供稳定 `id`、清晰标题/副标题、可复制内容以及明确的空状态/错误状态；全程可用键盘完成。网络请求必须设超时并响应取消，失败时不伪造结果，不在每次击键时重载重资源。
7. **真实往返验证**：覆盖正常、空输入、无效输入及依赖/网络不可用场景，并在 Win顺 真实消息链路下验证（不能只测独立脚本）。
8. **完整交付**：补齐 README（用途、关键字示例、依赖、权限、数据位置、失败处理、许可证），不打包虚拟环境、密钥或日志。

## 进阶能力速查

- **托盘菜单** 在 manifest 里给 `trayMenu` 设置标题，C++ 插件重写 `trayMenu()` 从内存返回菜单项数组，再用 `menu(const std::string& id)` 处理点击。示例见[桌面盒子](../deskbox-plugin/main.cpp)。

- `WS_LOCALE` 和常驻插件的 `locale` 有 `zh`、`zh_TW`、`en`、`ru`。只有中英两套文案时，按 `zh` 前缀判断中文（同时覆盖简体与繁体），其余使用英文。宿主窗口可用 `titleBarActions`、`shortcuts`、`collapsible` 和 `alwaysOnTop`，按 [宿主界面协议](../../docs/plugins.md#使用主程序原生界面零-ui-sdkhostui) 处理事件，保留来源标签和关闭按钮。

- **标注编辑器（`pictureEdit`，0.76.0）**：要让用户在图上画箭头、框、序号、打码的插件，不用自己做画板，也不用借道剪贴板：声明 `ui` 权限，把数据文件夹里的图（和它的 `.wsedit` 标注工程）用 `picture_edit` 交给 Win顺 的标注编辑器，用户点“完成”后成品图和工程写回你指定的文件，并收到 `pictureEdited` 通知。Python：`plugin.edit_picture(...)` + `on_picture_edited`；C++：`editPicture(...)` + `pictureEdited(...)`。参数见 [docs/plugins.md](../../docs/plugins.md) 的工具表。
- **主程序原生界面（零 UI SDK，`hostUi`）**：需要设置窗或工具窗的常驻插件无需捆绑 Qt / Electron / Tkinter 等任何 GUI SDK；声明 `ui` 权限并在 `initialize.capabilities.hostUi == true` 时调用 `ui_open` / `ui_update` / `ui_close`（Python `plugin.open_ui` / `ui_patch` / `ui_notice` / `close_ui` 配 `on_ui_event`；PowerShell `Open-WinShunUi` / `Update-WinShunUi` / `Close-WinShunUi` 配 `-OnUiEvent`；C++ `hasHostUi()` / `openUi()` / `updateUi()` / `closeUi()` 配 `uiEvent()`），即可由 Win顺 用原生 QML 控件和全部 4 套主题直接渲染 27 种声明式组件，同时保持插件进程隔离与极小体积。开发者页的 **Python 界面** 模板提供开箱即用示例。详见 [插件文档](../../docs/plugins.md#使用主程序原生界面零-ui-sdkhostui)。
- **内容检索提供者**：命令声明 `contentSearch: true` 即可接收 `trigger: "content"` 与目录/日期/大小/排除等 `filters`，返回原文件 `open.path` 与命中摘要；动作数组严格按 `Enter`、`Ctrl+Enter`、`Shift+Enter` 顺序排列（`key` 仅用于显示）。详见 [内容检索提供者](../../docs/plugins.md#内容检索提供者)。
- **宿主热键注册**：常驻界面插件在 `initialize.capabilities.hostHotkeys == true` 时，可通过 `winshun/tool` 调用 `register_hotkeys`（`{keys: ["F1"]}`）并处理 `hotkey` 通知（原始通知可附带 `pressedAtMs` 和 `sentAtMs` 供计时，SDK 回调仍接收原来的键名）；先用 `winshun/hotkeys` 声明保留键，录键时发空数组暂释，需 `ui` 权限（不提权）。C++ SDK（`winshun.h`，0.46.0 起）已封装：`registerHotkeys({"Win+Ctrl+T"})` 一次给出全部快捷键并返回没注册上的键和 Windows 错误码，按下时回调 `hotkey(key)`，`capabilities()` 是 `initialize` 的能力表（`winshun.topmost` 即如此）。没注册上的键，宿主会把原因写在值为该键的 `hotkey` 类设置下面。详见 [插件文档](../../docs/plugins.md)。
- **卡片上的进度**（0.46.0 起）：常驻插件干一件久的事（建索引、同步）时，发 `winshun/status` 通知，把一行话、0～1 的进度条和最多两个按钮显示在 **设置 › 插件** 里自己的卡片上；用户点按钮时插件收到一次 `action`（`params.trigger` 是 `"status"`，`params.action` 是按钮的 `id`）；回 `effect::openUrl("https://…")` 会在浏览器打开那个网页（比如“获取密钥”按钮），回 `effect::setQuery("kw ")` 会打开搜索框填上这段文字（比如云备份的“查看备份”）；这两样 0.54.0 起、`capabilities.statusLinks` 为 true 时才有；0.57.0 起，回 `effect::openUrl("winshun:settings/plugin/<别的插件 id>")` 会打开那个插件的卡片（`capabilities.statusCards`），回 `effect::copy(text)` 把文字放进剪贴板（`capabilities.statusCopy`）。状态变了再发，干活途中最多一秒一条，`text` 给空字符串就撤掉；旧版 Win顺 会忽略它。SDK 里是 C++ `status(text, progress, tone, actions)`、Python `plugin.status(...)`。要联网的插件（填地址、密钥的）建议用它做一个“测试连接”按钮（#495）：平时一行“还没有连接过”，点了之后 `busy`，再报 `ok` 或 `error` 和原因，设置变了就回到没试过；官方的云备份、翻译、按意思找都是这样做的。详见 [插件文档](../../docs/plugins.md)。
- **待处理数量**（0.99.33 起）。C++ 的 `status("2 批待收", -1, "ok", {}, {}, 2)` 会在 `winshun/status` 里附上 `badge`（0～99）。目前仅剪贴板同步按钮显示这个数字，传 0 或省略即可隐藏，旧版宿主会忽略它。
- **新版本什么时候换上**（0.56.0 起）：常驻插件有了不要新权限的新版本，Win顺 先下载放在一边，等插件停下，或用户离开电脑 10 分钟、插件又闲着（没有可见窗口、没有请求在处理、`winshun/status` 不是 `busy`）时，请它退出、换上新版再启动；最晚下次启动 Win顺 时换上。干长活（建索引、同步、传文件）时报 `busy`，就不会在中途被换；收到 `shutdown` 时把要留的状态存好。
- **截图翻译的预览**。常驻翻译插件收到 `source: "command"` 且 `acceptPartial: true` 时，可调用 `partial(q.queryId, items, true)`。第一行的 `copy` 放从开头到目前为止的译文，多块文字按原顺序每块一行。每次预览覆盖上一次，最后照常返回完整结果。旧宿主和不需要预览的调用不传这个标志。

- **可收藏的行**（0.55.0 起）：每次做同一件事的行（“截图翻译”“现在小休”）在 item 上写 `"favorite": true`，并给它一直不变的 `id`。用户右键“加入收藏夹”后，它出现在收藏图标、收藏关键词和文件夹菜单里。点它时 Win顺 不先发 query，直接发 `action`，带上保存的那份 item、当时 Enter 的动作 id 和空 `text`，所以动作里只按 `item.id`（和 `data`）办事。随输入变化的行不要加。SDK 里是 C++ `Item::favoritable()`、Python `item(..., favorite=True)`、PowerShell `New-WinShunItem -Favorite`。命令本身（“tr — 翻译”那一行）不用写，Win顺 自己就允许收藏。详见 [收藏插件功能](../../docs/plugins.md#收藏插件功能)。
- **原生共享 Qt 运行时**（最低 Win顺 0.22.0）：可在 `runtime` 中声明 `"qt": "host", "qtVersion": "6.12.0"` 复用宿主的 Qt Core/Gui/Qml/Quick、Basic Controls 和 Layouts（MSVC x64 Release，不要混入其他 Qt 运行时；与 `elevated` 同用要求最低 0.23.0）。用源码编译的 wsbench 测试时加 `--app-dir <装好的 Win顺 文件夹>`。详见 [共享 Qt 契约](../../docs/plugins.md)。
- **选择框旁的按钮**：宿主声明 `capabilities.statusChoiceAction` 时，可给 `status()` 传第五个参数 `{"key":"model","value":"qwen","id":"chat:qwen","title":"开始对话"}`（Python 用 `choice_action` 字典），指定在哪个设置项的哪个选中值旁显示按钮。按钮通过原有 `action` 回调触发。需要等后台任务完成再回应点击时，C++ 插件可重写 `actionAsync(const ActionRequest&, std::function<void(Effects)>)`。每次点击须回复一次，取消、失败时可回空效果，在插件退出前结束工作线程。
- **C++ 异步查询**：C++ SDK 支持重写 `queryAsync(const Query&, std::function<void(Json)>)`（默认同步调用 `queryResult`）。异步实现须在协议线程快照设置与语言、保证恰好回复一次、处理 `cancel(queryId)`、在 `shuttingDown()` 及派生类析构中 join 工作线程；工作线程可调用 `partial()` 流式推送结果。

## 本地调试与投稿

1. **开发者模式**：在 Win顺 中启用插件，打开开发者模式可在脚本修改后自动重载并查看实时消息记录。
2. **命令行调试**（需在 **设置 › AI 助手** 启用命令行连接）：

   ```powershell
   ws plugin install <插件目录>     # 安装或覆盖更新（已启用的保持启用）
   ws plugin enable <作者.名字>     # 启用（首次需用户在 Win顺 窗口确认权限，此时退出码为 1）
   ws plugin list --json           # 查看 state、进程 status 与 error
   ```

   插件 `stderr`、协议错误和崩溃记录在 `%LOCALAPPDATA%\WinShun\plugins.log`。源码构建环境下也可用 `wsbench --plugin <插件目录> --query "<关键字> 示例" --runs 5` 基准测试。
3. **发布到插件库**：将插件发布到公开 GitHub 仓库，Release 附 `<作者.名字>-<版本>.wsplugin`；向 [WinShun-plugins](https://github.com/LingCore/WinShun-plugins) 提交仅新增 `plugins/<作者.名字>.json` 的 PR（用该仓库 `tools/entry.py` 生成，用 `--category` 选 1–2 个分类：`images` `ai` `search` `files` `windows` `system` `developer` `productivity`）。含 exe/dll 的社区包按“未审核原生插件”（`--unreviewed-native`）收录，安装时需用户确认一次。如需提供自愿赞赏或外部付费授权，可配 `--sponsor` 或 `--pricing-model freemium|paid --billing one-time|yearly|both --price … --trial … --purchase-url https://…`（`minWinShun >= 0.99.41`，激活码用 `password` 设置项存 Windows 凭据管理器，买断版建议 Ed25519 离线验签；闭源未审核原生付费插件加 `--closed-source`）。
