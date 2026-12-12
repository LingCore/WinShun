# Win顺（WinShun）右侧高频九宫格（Quick Grid V1）实现方案

> 本文档为本机源码测绘后，与 `codex-cli`（`gpt-6.3-astra`，`medium` 推理强度）两轮深度评审达成共识的 **V1 定稿实施基线**。
> 核心约束：**体验完全原生 + 核心层零修改 + 极简上游薄钩子**，确保 `feat/quick-grid` 分支可长期无痛同步 `upstream/main`。

---

## 一、产品形态与窗口交互

### 1.1 侧挂九宫格布局（对应截图红框区域）
* **独立无焦点浮窗**：参考 `PreviewWindow.qml`，使用 `Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus` + `WindowFrame::setNoActivate(true)`，复用 Win顺 原生 `Theme.qml`（自动跟随 4 套视觉风格、亮/暗主题、圆角、Mica/Acrylic 材质与 100%–175% DPI 缩放）。
* **核心规格（V1 固定 3×3）**：
  * 面板宽度：`224 DIP`（标准密度，支持紧凑/标准/宽松微调），横向间距 `6 DIP`，顶部与主搜索框对齐。
  * 面板高度：`clamp(launcher.height(), 252, 420)` DIP，主框未展开结果列表时仍保持清晰九格。
  * 单格元素：32 DIP 系统/应用图标 + 最多两行名称（超出省略）+ 已固定项右上角小型 PH 钉子角标；无冗余标题栏和滚动条。
  * 鼠标悬停：显示完整名称、完整路径与打开次数提示。
  * **绝对不抢主搜索框焦点**：鼠标停在九宫格上直接打字/中文输入法组合，所有键盘输入仍直达主搜索框。

### 1.2 显示时机与显隐协同
* **跟随普通主搜索框生命周期**（不硬绑定双击 `Ctrl`，自动兼容上游所有普通呼出方式）。
* **显示模式**：
  * **仅在搜索框为空时显示（默认）**：双击 `Ctrl` 呼出即现，开始打字或 IME 组合输入（`searchBar.inputMethodComposing`）时自动收起，清空输入自动恢复。
  * **搜索时也显示（可选）**：保持侧边显示且会话内冻结排序，不随输入重新洗牌。
* **空状态策略**：满足条件的项目为 0（如全新环境历史未满门槛）时不展示空壳面板，在设置页实时提示「当前可展示 X/9 项」及原因。
* **多屏与避让（独立 `QuickGridPlacement.h`）**：
  * 右侧空间足够 → 放右侧；右侧不足 → 自动切到左侧；两侧均不足紧凑宽度 → 本次隐藏，**绝不覆盖主搜索结果**。
  * 切边带 `16 DIP` 迟滞，全部使用 Qt 逻辑像素，支持异构 DPI 双屏与负坐标副屏。
  * 层级调用 `win::stackBy(gridWindow, launcherWindow, false)`，并在 `App::applyLauncherPin()` 时同步 `restack()`，防止主窗取消置顶后九宫格悬空。
* **与右侧内置文件预览窗（`FilePreview`）互斥**：
  * 内置侧挂预览窗拥有绝对优先级：打开预览时九宫格自动临时让位隐藏，关闭预览后恢复。
  * **关键时序防闪烁**：在 `App::hideLauncher()` 中必须先调用 `m_quickGrid->launcherHiding()`，再调用 `m_launcher->closePreview()`，防止主窗关闭瞬间因预览先关而触发九宫格闪现。
  * 监听真实预览窗口 `QWindow::visibleChanged`（不修改 `FilePreview.h/.cpp`）。

---

## 二、数据来源、类别识别与排序规则

### 2.1 复用 `ws::History`（零修改官方历史文件格式）
* **关键源码修正**：`History::ranked("", now)` 在空查询时只返回最近打开顺序（MRU），**不能直接用于高频排行**；正确做法是读取 `history.affinities({}, now)` + `history.use(path)`，按实体自身权重排序。
* **排序方式（3 种，默认第 1 种）**：
  1. **智能常用（默认）**：沿用官方 14 天半衰期衰减权重（`weight ↓ → last ↓ → pathKey ↑`），避免旧软件永久霸榜。
  2. **打开最多**：按历史累计打开次数（`count ↓ → last ↓ → pathKey ↑`）。
  3. **最近打开**：按最后打开时间（`last ↓ → pathKey ↑`）。
* **最低进入门槛**：默认 **2 次**（可选 `1 / 2 / 3 / 5 / 10`），过滤一次性误开或临时文件；固定项不受门槛和 200 条历史容量限制。
* **会话内冻结排序**：每次主搜索框重新呼出时刷新自动排序；当前展示会话内不因刚点开某项立刻洗牌，保护肌肉记忆（固定/取消固定/不再推荐/改设置则即时刷新）。
* **历史隐私一致**：若用户在 Win顺 设置里关闭历史记录，九宫格停止自动推荐，仅保留手动固定项；清空历史立即清空自动项。

### 2.2 类别识别与 UWP / 同名多路径处理
* 不能仅靠扩展名分类：先通过 `ws::isAppLaunchPath()` / `ws::appIdOf()` 匹配 `AppCatalog`（正确识别 `shell:AppsFolder\<AppId>` 如 **ChatGPT 等 Microsoft Store 应用**，禁止对其调用 `QFileInfo::exists()`），再对真实磁盘路径区分 `.exe` / `.lnk` / 文件夹 / 指定扩展名。
* 身份去重统一使用官方 `ws::pathtext::pathKey(path)`；**严格区分启动路径 `path` 与规范化键 `key`**，绝不按文件名合并（保留类似两个不同目录 `v2rayN.exe` 的独立身份）。
* 图标直接复用 `FileIconProvider::iconUrl()` 与 `FileIconProvider::appIconUrl()`；磁盘元数据检查不阻塞 GUI 线程（避免断网 SMB / 休眠盘卡顿）。

### 2.3 固定、类别与黑名单优先级
```text
黑名单（不再推荐） > 手动固定（锁定槽位） > 类别筛选与最低次数 > 自动填充剩余空格
```
* **类别筛选仅影响自动推荐**，已固定的项目不受类别开关关闭影响。
* 将已固定项加入「不再推荐」时，自动解除固定并拉黑，空位由下一名高频候选自动递补。

---

## 三、九宫格右键菜单设计（最终定稿）

复用 `Main.qml` 现有 `ContextMenu.qml` 实例（新增 `quickGridMenuKey = "quickgrid:"` 分发分支，天然继承 Esc / 方向键 / 互斥关闭），点击动作前重新校验槽位 `pathKey` 防并发漂移。动作执行统一通过 `Launcher::performExternalResult(result, action)`（内部标注 `OpenSource::QuickGrid`，避免污染搜索词学习历史）。

### 普通/已固定有效格位菜单（4 分区、6–8 项）
```text
打开
以管理员身份运行        （已记忆提权时显示“以普通权限运行”；不支持提权则隐藏）
────────────────────
打开所在位置            （文件夹则定位父目录选中；Store 应用有安装目录时显示）
复制完整路径            （仅真实路径项显示，不暴露 shell:AppsFolder 内部标识）
添加到收藏夹 / 取消收藏
────────────────────
固定到当前格位 / 取消固定
移至第 1 格             （仅“已固定且不在第 1 格”时显示；若第 1 格已固定则互换）
不再推荐此项            （解除固定并拉黑，提示可在九宫格设置恢复）
────────────────────
九宫格设置              （直达设置窗口「九宫格」独立页）
```

### 特殊格位菜单
* **空格位**：`管理固定项` / `九宫格设置`
* **已卸载或路径失效的固定项**：`取消固定` / `不再推荐此项` / `九宫格设置`

> **刻意克制的两点取舍**：
> 1. **不做“单条统计清零”**：直接调用 `History::remove()` 会连带删掉主搜索框的学习权重与管理员记忆；用「不再推荐此项」可零副作用满足屏蔽需求。
> 2. **V1 不改主搜索结果右键菜单、不额外占用 `Alt+1~9`**：避免与主列表数字键/收藏夹/历史快捷键和 `KeyRouter` 冲突，也把 `Main.qml` 改动面压到最低。

---

## 四、设置窗口独立一栏（「九宫格」）配置规划

在 `SettingsWindow.qml` 左侧导航追加独立页面（位于 `运行状况` 之后、`拾穗计划` 之前，保持前面所有官方页面索引不变，降低 rebase 冲突），使用已核实内置的 Phosphor 图标 **`ph:grid-nine`**（`PhosphorIcons.generated.h:758`）。

采用可空属性 `property QuickGridStore quickGridStore: null`，为空时不注册该页，确保上游 `--preview-settings` 探针和单元测试零破坏。

### 独立配置存储
* 存放在 `<当前 profile 数据目录>/quickgrid.json`（与 `history.txt` 同级，`QSaveFile` 原子 UTF-8 写入），**不侵入官方 `Settings.h` / `SettingsEditor`**。
* 多设备共享 `W:\DevEnv` 编译时，各机运行时 `dataDir` 天然独立互不串台。

### 设置页 4 大分组（无需二级 Tab，一屏清晰）

1. **显示**
   * **启用九宫格**（默认开）+ 顶部实时状态条（如「当前可展示 7/9 项」，不足时说明原因）
   * **显示时机**：`仅在搜索框为空时（默认）` / `搜索时也显示`
   * **显示密度**：`紧凑` / `标准（默认）` / `宽松`
   * **显示项目名称**：开关（默认开；关闭后纯图标，悬停看名与路径）

2. **自动推荐的项目**（弱提示：仅影响自动推荐，已固定项不受影响）
   * 多选 Chip（默认开）：`桌面应用 (.exe)`、`Microsoft Store 与打包应用`、`快捷方式 (.lnk)`、`文件夹`
   * 多选 Chip（默认关）：`指定类型文件`、`其他文件`
   * 开启「指定类型文件」后展开自定义扩展名标签区（默认预置 `pdf doc docx xls xlsx ppt pptx txt md`，可增删如 `psd ai dwg zip mp4`）

3. **排序与交互**
   * **自动排序方式**：`智能常用（默认，14天衰减）` / `打开最多` / `最近打开`
   * **至少打开几次才推荐**：`1 / 2（默认） / 3 / 5 / 10`
   * **打开方式**：`单击打开（默认）` / `跟随主列表`（独立 `openMode: "single" | "follow"`，不改官方设置）

4. **固定项与不再推荐**
   * **固定项列表**：展示格位号 + 名称 + 失效标记，支持 `切换格位（下拉 1–9）`、`取消固定`、`清空全部固定项`
   * **不再推荐（黑名单）列表**：展示总数 + 名称与路径，支持 `单项恢复`、`全部恢复`
   * **恢复九宫格默认设置**：仅重置显示/筛选/排序选项，**不误删用户固定项与黑名单**

---

## 五、高内聚模块结构与最小上游侵入清单

### 新增独立文件（高内聚，几乎零合并冲突）
* `src/app/quickgrid/QuickGridStore.{h,cpp}`：JSON 配置持久化与 QML 绑定接口
* `src/app/quickgrid/QuickGridRanking.{h,cpp}`：纯排序、类别过滤、黑名单与槽位填充算法
* `src/app/quickgrid/QuickGridModel.{h,cpp}`：固定 9 行 `QAbstractListModel`，增量 `dataChanged`
* `src/app/quickgrid/QuickGridPlacement.h`：纯函数多屏/DPI 左右定位与避让
* `src/app/quickgrid/QuickGridController.{h,cpp}`：唯一协调器（窗口懒创建、显隐状态机、预览互斥、菜单动作分发）
* `src/app/qml/QuickGridWindow.qml` & `src/app/qml/QuickGridSettingsPage.qml`
* `tests/tst_quickgrid.cpp` & `tests/tst_quickgridplacement.cpp`

### 仅需薄接入的 7 个上游文件（核心层 `src/core/`、`Settings.*`、`FilePreview.*`、`ContextMenu.qml`、`IdleTrim.cpp` 全部零修改）
1. `src/app/CMakeLists.txt`：集中追加 Quick Grid 源文件与 QML 注册块
2. `src/app/App.h`：声明 `std::unique_ptr<QuickGridController> m_quickGrid`（注意析构早于 QML 引擎与 Launcher）
3. `src/app/App.cpp`：初始化、主窗揭示/隐藏钩子、绑定预览窗、层级同步、设置窗注入 `quickGridStore`
4. `src/app/Launcher.h` & `src/app/Launcher.cpp`：暴露窄接口 `performExternalResult()` + `OpenSource::QuickGrid`（防搜索词学习污染）
5. `src/app/qml/Main.qml`：接入 `quickGridMenuKey` 菜单分发 + 暴露 `quickGridEligible` 只读属性（汇总 IME 组合等状态）
6. `src/app/qml/SettingsWindow.qml`：可空属性 `quickGridStore` 与末尾页面注册

### 长期同步上游策略（Commit 分层）
将实现拆分为 6 个干净提交（前 3 个纯新增文件，仅第 4–5 个涉及薄集成钩子），以后上游发版时只需：
```powershell
git fetch upstream
git rebase upstream/main
```
绝大多数上游变更都能自动合并，人工仅需关注极少数标注了 `// Quick Grid` 的接入行。
