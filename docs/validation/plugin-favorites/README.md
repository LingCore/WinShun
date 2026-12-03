# 插件功能可收藏 · 验证记录（2026-11-29）

需求来自 QQ 群：插件的功能多了，快捷键记不住，希望有个“工具箱”点着用。做法是让插件的功能能像应用、文件夹一样加入收藏夹：右键插件结果行“加入收藏夹”，之后出现在收藏图标、收藏关键词和文件夹菜单里。双击 Ctrl 打开的搜索框就是工具箱，不另开窗口，也不加热键。设计见 [docs/plugins.md › 收藏插件功能](../../plugins.md#收藏插件功能)，实现要点见 [ui-and-windows.md](../../architecture/ui-and-windows.md)。

## 自动测试（Release，按需）

| 套件 | 结果 | 覆盖 |
|---|---|---|
| `tst_favorites` | 通过 | `favoriteOf` 只收插件声明可收藏的行；保存的 item 去掉会过时的字段、限 16 KB；路径校验；favorites.json 只在有插件收藏时写 v5，读回一致，坏路径、坏动作 id 跳过；`SearchEngine` 不输入时列出、输入关键词找到；没起名时用插件给的标题 |
| `tst_plugin` | 通过 | `Merge::toRow` 的可收藏标记；`fillFavoriteRow` 补插件名、图标、动作顺序（收藏时的 Enter 动作排第一，改名后补“打开”）；插件停用、卸载时标 missing；命令收藏填关键词；推送和关键词模式下收藏行不重复、不被挤掉 |
| `tst_foldermenu`、`tst_launchernavigation`、`tst_settingsfilters` | 通过 | 文件夹菜单、搜索框导航和设置搜索没有回归 |
| `tst_break`、`tst_topmost`、`tst_explorertabs`、`tst_capture`、`tst_pluginsdk` | 通过 | 四个官方插件和 SDK 的改动 |
| `tst_backup`、`tst_backupservice` | 通过 | 顺带修的备份提示翻译（见下） |

## 离屏界面

`WinShun.exe --preview-settings <dir> --plugin-favorite --renderer d3d11`，100 %、150 % 深色、175 %、英文各一次，0 个警告。日志断言：已装插件的行显示“插件功能 · 截图”、不标 missing，已卸载插件的行显示“插件功能”、标 missing。

| 100 % | 150 % 深色 |
|---|---|
| <img src="rows-100.png" width="420"> | <img src="rows-150-dark.png" width="420"> |

编辑表单：名称占位是插件给的标题，关键词提示“只输入它，按 Enter 执行”；行上没有“打开”（按键类功能会作用到设置窗口上）。

<img src="form-100.png" width="420">

## 顺带修的问题

- **置顶插件**：所有窗口行共用 `id = "window"`，搜索框按 id 去重后只剩一行；改为 `window:<句柄>`。
- **恢复资源管理器标签页**：上次没留下标签页时不再静默无反应，提示“上次没有留下标签页”。
- **备份提示的英文**：`Backup.cpp` 的提示文字经自定义 `translated()` 包装，lupdate 识别不到，每次更新翻译都会把 7 条英文删掉；改用 `Backup::tr`。
- **设置里两条路径提示的英文**：lupdate 会吞掉 QML 字符串里的 `\\`，条目永远对不上；路径改为 `%1`、`%2` 参数。
- **开关控件警告**：fluent、liquid 主题的 Toggle 在主题对象就绪前用 `Qt.font({})`，每个开关都打一条警告。

## 未实测

- 真实界面里的端到端点击（右键加入收藏 → 图标格 / 文件夹菜单里点它 → 插件执行）。四个官方插件的可收藏功能都会动到桌面（小休全屏、取消别的窗口置顶、开资源管理器、截图遮罩），不在用户正在用的电脑上实点。已测的是两头：`Host::action` 不先发 query、直接带 item 执行（`tst_plugin` 原有用例，一次性和常驻插件各一），收藏行的拼装和补齐（上表）。四个官方插件下次发版时升版并发布到插件库，届时随插件实测。
