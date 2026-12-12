# 索引、存储与搜索架构

本文描述 Win顺 当前的索引存储、权限分离、远程位置收录、文件名与全文检索架构及关键安全／线程边界。

## 1. 内存索引与持久化

### 1.1 `FileIndex` 内存布局与元数据

- **热冷分离条目**：条目拆分为 `EntryScan`（9 字节：`nameOffset`、`parent`、`flags`）和 `EntryLinks`（8 字节：`childOrSize`、`nextSibling`），合计 17 字节。全量文件名扫描仅顺序遍历 `EntryScan`，压缩缓存行占用。
- **共享字段与独立时间列**：
  - `Entry::childOrSize` 由目录的 `firstChild()` 与文件的 32 位压缩大小 `FileSize` 共用（`packSize`/`unpackSize` 以 IEEE-754 `float` 位模式存储，16 MB 内精确、以上误差十万分之一，可直接按无符号整数比较；未知与目录为 `kUnknownSize`）。
  - 修改时间 `FileIndex::modified` 与创建时间 `created` 各自独立为 4 字节列（`FileTime`：1970 年起 UTC 秒数至 2106 年，早于 1980 的 `kFirstKnownTime` 视作未知 `0`），按 65,536 项分块分配，命中后才读取。单条目核心元数据总计 25 字节（不含去重名池）。
- **去重名池与标志位**：文件名以 WTF-8 存于去重名池，前缀记录扩展名长度与 `Han` 标记。`EntryFlag` 含 `Directory`、`Deleted`、`Root`、`LowPriority`、`Hidden`、`Offline`、`Han`、`Remote`，其中 `LowPriority`、`Hidden`、`Remote` 沿目录树继承并持久化。
- **辅助结构与并发原语**：每 NTFS 卷维护开放寻址表 `RecordTable`（`folderRecords`，MFT 记录号 → `EntryId`）；`pinIds()` 在共享核对与脱锁内容查询期间阻止内存压实重编号；`takeChanges()` 供 `ContentIndexer` 增量消费变更。
- **文件与文件夹大小展示**：精简列表在 `Results/ShowFileSize` 开启或按大小排序时复用 `ResultModel::SizeRole`（不访盘、不递归目录）；完整搜索面板的文件夹列由 `FolderSizes` 后台调用 `indexedFolderSize()` 遍历内存子链显示 `≈`，按代次取消且不改变排序契约。

### 1.2 `Snapshot` 持久化与索引位置

- **分列压缩格式**：`ws::snapshot::save` / `load` 当前版本 `kVersion = 11`（11 起给链接文件夹打标志，格式同 10；兼容读 v2–v11，缺时间列的旧快照立即可搜并后台补读 MFT）。先序遍历写出：去重名表 → 按 `kGroup = 65536` 分列存放父偏移、标志、名字号、修改时间差、大小、创建时间差 → zigzag 差分 `RecordTable` → 扫描规则（v10 含 `keptPaths`）→ 内容索引文档表附件。
- **并行压缩与保存节律**：主体按 1 MB 块用 Windows Compression API（XPRESS + Huffman）并行压／解压并附字节校验和（魔数 `QFINDEZX`），经 `QSaveFile` 原子替换 `index.bin`。退出时有改动必存；运行中的保存只为意外结束（闪退、断电）准备，按“丢了这次保存、下次启动要补多少”决定（`core/SaveDue.h` 的 `savedue::reason`，最多每 30 分钟一次）：只有重新遍历才补得回的改动（遍历、网络共享、文件夹监视、规则与范围）到 30 分钟就存；USN 日志能补回的改动攒到日志累计 8 MB 或新读文档满 100 份才存，否则一直等；内容索引滞留旧段达 32 MB 立即保存，有滞留即到 30 分钟保存。每次后台保存记一条 `index-save`。普通用户遍历模式的范围与核对状态独立存于 `scope.json`。
- **自定义索引位置与 HDD 预热**：`[Index] Folder` 经 `indexfolder::onExternalDisk` 仅接受本机盘（拒绝非系统盘的可移动盘、USB/SD/MMC/1394 总线及控制器可热拔的外置盒；Windows 系统盘所在物理盘经 `isSystemDiskVolume` 豁免，支持 Windows To Go）。`IndexService::moveTo` 后台复制刷盘并切换段文件，失败自动回退。机械硬盘上的内容索引段文件由 `IndexService::prewarmSoon` 在启动 90 秒、搬迁后、休眠唤醒 30 秒或单次查询超 50 ms 后以 `IoPriorityHintLow` 分片预读（不进 `THREAD_MODE_BACKGROUND_BEGIN` 避免内存页被优先回收）。

### 1.3 `Pinyin`、`AppCatalog` 与 `SystemCatalog`

- **`Pinyin`**：`PinyinTable.cpp` 由 `tools/make_pinyin.py` 生成，每汉字保留最多 3 个无声调读音；`ws::pinyin::Matcher` 不可变供多线程共享，匹配首字母、全拼与混合前缀（`isPinyinTerm` 要求至少 2 个 ASCII 字符且含字母）。音节之间写了隔音符号 `'` 的词（`xi'an`、`zhong'xing'yi`）改为“一个汉字对一个完整音节”，不取前缀、不跨字拆分。
- **`AppCatalog`**：枚举 `shell:AppsFolder`，结合 `src/core/apps.txt`（跨语言显示名、别名、全词简写 `short`）匹配应用；通过 `PKEY_Link_Arguments` 标记经宿主运行的快捷方式（`AppInfo::hosted`，如 `cmd /k`、`rundll32`、`chrome_proxy`），避免按宿主程序名误匹配。
- **用户的应用（#505）**：`Settings::userApps()`（`[Apps]` 的 `PortableFolders`、`Hidden` 与数组 `[AppNames]`）经 `AppCatalog::setUserApps` 交给后台线程；`userPrograms` 列出便携文件夹的程序（顶层全部；子文件夹有与文件夹同名者只取它，否则取全部；跳过卸载/更新等辅助程序，最多 1000 个）、桌面快捷方式（#608，`desktopShortcuts`：`desktopFolders` 给出的用户桌面与公用桌面顶层、指向仍在的程序的 `.lnk`，不看桌面上的文件夹）及起了别名、仍在的程序文件，`withUserApps` 把开始菜单没有的程序并入列表（快捷方式按 `linkTarget` + `linkArguments` 比对：与开始菜单某项启动方式相同才算重复，程序文件与指向它的快捷方式只列一个）、套用别名（`AppInfo::giveName`：原名留作可搜的别名，`ownName` 记原名）并去掉隐藏项。便携程序以文件路径为 `id` 与启动路径（`AppInfo::portable`），别名与隐藏按 `appKeyOf` 比对（`shell:AppsFolder\<id>` 或路径）。程序清单单独缓存（`m_programs`），`portableFingerprint` 与 `desktopFingerprint`（桌面顶层 `.lnk` 的名字、大小、修改时间）与开始菜单同一节奏（`programsCheckDue`）复查，设置一改即重算；设置页 **搜索范围 › 应用** 由 `UserAppsSettings` 读取当前列表，结果行菜单的“设置别名”经 `Launcher::appNameRequested` 写回设置。
- **`SystemCatalog`**：后台解析 `%WINDIR%\ImmersiveControlPanel\Settings\AllSystemSettings_*.xml`、补全 `ms-settings:` 并评估 `shcond://` 条件，合并 `src/core/places.txt` 与 Win顺/插件自身设置页（`setOwnPlaces`）；**全部** 范围最多列 5 条并与应用共排，启动经资源管理器降权执行。应用首字母、缩写和系统设置关键词等补充匹配也须通过 `NameMatcher::passesNameFilters`，正则和首尾锚点只按表达式匹配，不展开缩写或关键词。
- **Win顺 自己的设置入口（#389、#390、#601）**：`App::applyOwnPlaces` 给出“Win顺 设置”（`winshun:settings`）、各插件的设置（`winshun:settings/plugin/<id>`），以及 `aisettings::settingsPlaces` 生成的设置页与设置项：每个分区和 `otherPages()`（插件、AI 助手、运行状况）一条 `winshun:settings/<id>`，`aisettings::catalog()` 里每个可见且有行标题的设置项一条 `winshun:settings/option/<Section/Key>`。页的名字是“Win顺 设置 › 分区”，关键词含中文原名与页内小标题；设置项只用自己的名字（长名字在结果行里会被截断），所在页放在 `PlaceInfo::origin` → `SearchResult::origin`，由 `ResultModel` 的说明列显示（不露出内部命令）。命令就是去掉 `//` 的 `winshun://` 链接，统一由 `App::showSettingsAt(winshunuri::parse(...))` 执行（启动器 `settingsPlaceRequested`、文件夹菜单、收藏夹设置页、外部链接同一入口），设置项经 `openAiSettings` 定位到行。`SearchEngine` 里除“Win顺 设置”本身外，其余自有入口都只在查询带“设置/配置/settings/config”一词时参与（`pluginSettingsQuery`），最多 5 条，只在需要时才复制这几百条。测试：`tst_aisettings::settingsPlacesLeadSomewhere`、`tst_core::launcherSettingsSearch`、`tst_winshunuri::optionSettings`。

## 2. 权限分离与 NTFS 读取

### 2.1 `WinShunService` 安全边界与 `ServiceLocation`

- **进程职责与最小特权**：主程序 `WinShun.exe` 以 `asInvoker` 普通权限运行并持有全部索引与搜索；NTFS 卷读取抽象为 `ntfs::VolumeAccess`（`ServiceVolumeAccess` / `DirectVolumeAccess` / `NoVolumeAccess`）。独立服务 `WinShunService.exe`（服务名 `WinShun`，`LocalSystem`）监听 `\\.\pipe\WinShun.Volumes`（`FILE_FLAG_FIRST_PIPE_INSTANCE | PIPE_REJECT_REMOTE_CLIENTS`）。
- **随主程序启停**：服务按需启动（`SERVICE_DEMAND_START`，`--install` 给交互用户加 `SERVICE_START` 权限）。主程序启动与服务重连探测时 `ServiceVolumeAccess::start()` 拉起它；服务发现没有任何 `WinShun.exe`（不算它自己拉起的助手）且无连接满 30 秒就自行停止，有进程时只挂起等它退出、不轮询。卷变更由 NTFS 的 USN 日志记着，服务停着不丢。
- **管道 ACL 与数据边界**：管道 SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;FRFW;;;IU)S:(ML;;NW;;;ME)` 仅放行交互登录用户，拒 AppContainer、低完整性与远程连接。除 `SeChangeNotifyPrivilege` 外，仅保留 `SeTcbPrivilege` / `SeAssignPrimaryTokenPrivilege` / `SeIncreaseQuotaPrivilege`（平时禁用，仅在拉起 UIAccess 助手线程的私有令牌上临时启用）。服务从不发送原始扇区/原始 MFT 记录或复制卷句柄；文件名元数据不按调用者 ACL 过滤（不含安全描述符/所有者），文件内容仅在直读路径按调用者令牌严格 `AccessCheck` 后返回。
- **防本地提权部署校验（`ws::svcloc`）**：`WinShunService.exe --install` 用 `svcloc::pathProtected` 只检查服务程序本身（`Object`：全套写删）和它所在的文件夹（`Parent`：另禁新建文件/子目录，防 DLL 劫持）的所有者（`SYSTEM`/`Administrators`/`TrustedInstaller`）与 DACL；上级文件夹（Program Files、盘根）不检查，那是机主的事，检查它们只会在权限被手动放开过的电脑上拦住安装（#424、#426、#504）。不合格时复制到 `%ProgramFiles%\WinShun Service`（不落入 `{app}`）再注册，并在 ImagePath 记录 `--installed-from`；`svcloc::ensureProtectedDir` 对这个自己的文件夹不论新建还是已存在都直接接管（所有者设为 Administrators、显式不继承的 DACL），只拒绝链接（改它的权限会改到目标上）。日志目录 `%ProgramData%\WinShun` 同受保护且不跟随联接点。安装失败时设置页只说“安装索引服务失败（错误 N）”。设置页 **搜索范围 › 磁盘 › 索引引擎与服务** 下的“索引服务”行对所有安装形态常驻展示实时 SCM 状态（已安装运行中 / 未安装 / 已停用 / 未运行 / 正在启动 / 连接异常 / 位置不安全 / 有新版本）；仅当同目录随包带 `WinShunService.exe` 且为管理员账户时提供安装、启用并启动、启动服务、修复或更新按钮（卸载仅便携版提供），“只为我安装”无服务包时直接说明如何改用为所有用户安装。

### 2.2 `VolumeProtocol` 协议与能力协商

- `ws::volproto`（无 Qt）当前版本 `kMajor = 1`、`kMinor = 11`。每操作一条管道连接，服务端按 `GetNamedPipeClientProcessId` 认证（每进程 ≤16 连接、单卷同时仅 1 次 MFT 读取，帧载荷 ≤4 MiB）。
- **直读字节走共享内存环（minor 10）**：两端都 ≥10 时，`OpenBulkRead::ring` 请求后服务为该会话建 8 MB 页面文件区段，`DuplicateHandle` 只以 `FILE_MAP_READ` 交给客户端进程（先开进程句柄、再确认管道仍连着，防 PID 复用），`BulkReady` 带回 `BulkRingReady`。文件按位置顺序写入、不跨环尾；管道只传 `BulkRing` 位置通知（约 1 MB 或 256 个文件一批）和客户端逐帧的 `BulkRingFree` 回执，服务等回执腾出空间，未回执帧过多（>64）也先收回执，越界回执按协议错误断开。服务只写不读环，客户端改它只影响自己的副本。超过环一半的文件、老版本任一端或建环失败仍走 `BulkData` 帧；`WINSHUN_BULK_RING=0` 强制帧路径以便对比，服务日志记“经环多少 MB”。
- **能力位分层**：`kCapabilityBulkRead`（内容直读）；`kCapabilityKeyListener`（UIAccess 双击监听，仅回传心跳与修饰键双击）；`kCapabilityDialogNav` / `DialogNavName` / `HotkeyRelay` / `PasteRelay`（仅授予同目录或 `--installed-from` 匹配的同会话 `WinShun.exe`）；`kCapabilityClipboardDisplay`（仅授予同目录受保护 `WinShun.exe`）。UIAccess 助手均以非提权用户令牌（`TokenIsElevated=0`）+ uiAccess + 高完整性在净化环境中运行。
- **访问模式与重连**：`Index/Access=auto|service|direct|walk`。开机服务晚到时含快照卷最多等 30 秒（超时记告警），探测按 `ntfs::serviceRetryDelay` 阶梯重试（SCM 报 `Starting` 始终 2 秒，其余前 30 秒 2 秒、3 分钟内 10 秒、之后 5 分钟），连上无缝接续 USN；`ServiceVolumeAccess` 的握手后管道断线、MFT 流中断与日志重连超时均记入 `lastError()` 供下轮探测自动替换恢复。服务空闲零卷句柄；日志断线后在 30 秒窗口内从同一 USN 重连，服务重启/升级不触发 MFT 重扫。开发测试支持 `WinShunService.exe --console --pipe NAME [--no-privileges] [--no-bulk]` 配 `WINSHUN_PIPE=NAME`。

### 2.3 `Ntfs`、`NtfsIndexer`、`UsnApplier` 与 HDD 串行化

- `ntfs::MftReader` 先解析 `$MFT` `$BITMAP` 跳过空闲记录，按 4 MB 块维持 4 路异步在途读取，支持任意簇/记录大小；收录全部非 DOS 硬链接（不用仅返单路径的 `FSCTL_ENUM_USN_DATA`），块解析由 `NtfsIndexer.cpp` 的 `MftScan` 统一完成，扩展记录里的名字读完后按基记录补齐标志、时间与大小。
- **索引里还没有这个卷（首次建立、新加的盘）**：`readMftInto` 边读边建，不保留整卷名字。名字所在文件夹的记录号已在 `RecordTable` 就直接入索引（规则同 `Crawler::addToListing` + `reconcile`：排除、低优先/隐藏继承、`keptPaths` 只留通路）；记录号会复用，文件夹可能晚于其内容出现，先到的名字暂存在本地等候表（按父记录号串链，名字文本另存、过半失效即压紧），文件夹一入索引就连同等候的子孙一起放入。被排除的文件夹按记录号记进位图，其下的名字（含已在等候的）一律丢弃、从不进名字池，因此读完不必强制压实。读到底仍找不到文件夹的名字（父记录未在用或成环）计为孤儿丢弃。中途失败保留已读部分，由回退遍历补齐。
- **卷里已有内容（USN 断链后重读）**：`MftTree::read` 读完整卷名字再经 `Crawler::sync` 以 `MftTree::list` 对账（删去已不存在的项），名字池里会留下被排除文件夹的名字，结束后强制压实一次。
- **读取分组**：依据 `StorageDeviceSeekPenaltyProperty` 与 `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`（`readingGroups`），同一物理盘（机械盘与 SSD 都是）上的分区依次读，不同物理盘同时读；同一 SSD 上并发读几个卷总时间不变，反而拖慢每个卷首块（`$BITMAP`）到达。不知在哪块盘的卷：已知不寻道的各自单读，其余轮流读。走 `MftTree` 的卷边读下一个卷边对账上一个，最多同时持有两棵树。
- `UsnApplier` 分小批幂等回放日志；改名旧名缓存于 `m_oldNames`，`safePosition()` 将快照游标卡在最老未配对旧名之前。`USN_REASON_BASIC_INFO_CHANGE` / 写入关闭出锁后以 `GetFileAttributesEx` 补读时间与大小（不触发杀毒/云盘下载）。

### 2.4 磁盘范围、热插拔、目录链接与普通用户模式

- **磁盘筛选、未就绪卷恢复与热插拔**：`selectedDrives`（`std::optional`）区分全盘与空选；`isExternalVolume` / `classifyVolumeLocality`（`Local`/`External`/`Unknown`）+ `isSystemDiskVolume` 识别外接盘（Windows 系统盘及其同物理盘分区永不判外接，兼容 Windows To Go；挂载未就绪导致盘区查询失败的 USB 卷标 `Unknown`，在未就绪时转入 `unready` 而非误判外接丢弃），未勾选时不持句柄防阻塞弹出。开机或唤醒时暂报未就绪的本地卷、以及 `Pass::Startup` 快照中存在但登录瞬间尚未出现盘符的本地卷，均由 `IndexService` 记 `unready-volumes` 诊断事件并在后台线程按 `unreadyVolumeRetryDelay`（3/6/12/24/48 秒有界退避）探测 `volumeReadyNow`（先查盘符位图零访盘），就绪即自动触发 `Pass::Volumes`（休眠唤醒调 `recheckUnreadyVolumes`；测试用 `WINSHUN_UNREADY`）。`VolumeNotifier` 除 `DBT_DEVICEARRIVAL`/`DBT_DEVICEREMOVECOMPLETE` 外，在 `DBT_DEVNODES_CHANGED` 时零 I/O 比对 `GetLogicalDrives()` 掩码捕获静默挂载；收到弹出/锁定通知时 `IndexService::suspendVolume` 发 `CloseVolume` 等服务释放句柄（≤2 秒），服务自身也监听设备通知主动放行。
- **目录链接**：整盘 MFT 与遍历默认不跨重解析点；`IndexService::checkLink` 自动收录指向未索引位置（未勾选磁盘、无盘符卷、未添加网络共享）的链接，指向已索引磁盘的链接默认判 `DiskIndexed` 不重复展开（减少重复结果与内存），可在设置中开启 `[Index] FollowIndexedLinks`（或将个别链接目录手动加入 `Index/Folders` / `extraFolders`，其下的嵌套链接一并展开；筛除排除路径、已索引共享、整盘目标、环路、低优先工具目录与系统隐藏联接，总数受 256 上限）。已收录的链接经 `resolveLinkTarget` + `LinkWatchTable` 改为通过**目标所在卷**跟踪实时变化（已跟随的 NTFS 卷直接复用 `UsnApplier` 镜像、其余本地卷监听目标卷根并用 `ChangeWatcher::Fallback` 兜底、且将未选目标盘纳入 `heldVolumeRoots()` 供 `VolumeNotifier` 安全弹出），不再对目标子目录持 `ReadDirectoryChangesW` 句柄，从而不阻止用户改名、移动或删除目标目录及其上级；目标消失形成悬空链接时 `walkFolders` 保留链接条目本身并清空陈旧子项，目标恢复时自动重建。`scope.json`（`links_rules = 3`、`links_indexed`）记录收录策略，从旧版升级默认关闭时原地裁剪重复子项、无需重读 MFT。
- **普通用户遍历模式**：无 USN 访问且非等待服务启动时启用 `IndexService::Options::folders`，仅索引选定目录（祖先仅存路径名），定期核对按用户空闲节流（`THREAD_MODE_BACKGROUND_BEGIN`）；卷根 `ChangeWatcher` 1 MB 缓冲（失败降 64 KB），事件丢失退避重核，卷根不可打开时降级逐目录监视（≤62 个）。

## 3. 网络共享、WebDAV 与 WSL

- **独立线程模型**：每个远程位置（SMB / WebDAV / WSL）作为 `FileIndex` 独立根（继承 `EntryFlag::Remote`），由 `ShareIndexer` 分配专属线程，不打断本地索引。
  - **SMB（`ShareLister`）**：支持单个共享（`\\host\share`）与整台服务器根（`\\host`，`unc::isServer`/`unc::canonicalRoot`；不含裸 `\\wsl.localhost`/`\\wsl$` 与 WebDAV `@` 主机）。整台服务器由 `share::listShares`（`NetShareEnum`）枚举磁盘共享作为顶层目录，单共享失联/删除跳过不中止整轮，`Status::shareCount` 统计已发现共享数；`share::probe` 多地址并发竞速连 445 发 SMB1/SMB2 NEGOTIATE 区分 SMB2 与 SMB1Only；列目录用 `FileFullDirectoryInfo`，同时读几个文件夹由 `share::Width` 定（无人时首次 16、核对 8；有人在用电脑时从 1 起实测，更快才加宽，自动核对固定 1）；监听挂独立 `watchLoop` 线程（整台服务器展开到各已发现子共享分别挂载 `ChangeWatcher`，移除卡死监听不阻塞主线程）并配合定期全量核对。
  - **WebDAV（`WebDav`）**：经 Windows WebClient 访问；`unc::canonical` 归一 URL/映射盘/`DavWWWRoot` 为 `\\host@SSL@port\path`；在线探测用独立线程 DNS + 并发 HTTP `OPTIONS` / TLS ClientHello（穿透 TUN 代理假连通）；列目录用 `FindFirstFileEx`；在线期每 5 分钟及打开启动器超 1 分钟轻量探活；WebClient 停止时由 `webdav::startClient` 发 ETW 触发事件无提权拉起并预热。
  - **WSL（`Wsl`）** 的 `distributions()` 只读注册表，后台有界调用 `wsl --list --running --quiet` 并共享 5 秒运行态缓存，列目录用 `FindFirstFileEx`。搜索和核对不会启动发行版。主动打开结果时，`Launcher` 在工作线程调用 `connectForOpen`，仅对已注册且已停止的发行版执行 `wsl --distribution <名称> --exec /bin/true`，再确认运行态及文件存在后继续原操作。
- **延后删除、定时时段、离线重试与凭据**：核对期 `pinIds()` 锁编号，遇断线/共享级错误整轮不删，消失项超 `max(1000, 一半)` 标 `State::Suspect` 待半小时复核或用户确认。自动扫描时段支持 `[Network] ScanScheduled/ScanFrom/ScanUntil` 全局默认与单位置 `ScanCustomSchedule` 覆盖（`Settings::effectiveShareScan`）；`SearchEngine` 标记离线结果经 `ShareIndexer::offlineRoots()` 单锁批量获取，避免逐行加锁。离线按 1/2/4/5 分钟退避，网络变化/唤醒安静 5 秒重试，并用 `share::openRoot`（15 秒超时）纠偏慢 NAS 误报。Win顺 不自存密码，交互登录写 Windows 凭据管理器，后台永不弹框；UI 与搜索线程绝不阻塞等远端服务器。
- **远程内容索引（`RemoteContent`）**：开启 `[Shares] n\Content` 后每位置一独立线程，以大小+秒级修改时间作戳（读完 `stampAfterRead` 核验防半写），SMB 额外监听写入（3 秒安静 + 10 分钟冷却）。单文件上限取分类上限、WebClient 上限与 16 MB 最小；文档先整份缓存再交 `DocExtractor`；连错 3 次停止；门控避开按流量计费网络。内容搜索遇 `ContentVerdict::Remote` 仅查已存文字（离线可搜）。

## 4. 文件名搜索与排序

- **查询解析（`ParsedQuery`）**：未加引号 `|` 拆 OR 分支，各分支独立维护 AND、`!排除`、通配符、`ext:`、`size:`、`dm:` 与快捷筛选 `conditions`（未实现布尔括号）；`^词`/`词$`/`regex:` 预编译正则并限步数/深度、不做拼音扩展；语法错误直接报错不退回历史。完整盘符/UNC 路径先现场 `listTyped` 再补索引子项；相对路径经 `findRelativePath` 最多 3 条置顶。
- **类型与快捷筛选关键词**：`splitFileTypeQuery` / `splitQuickFilterQuery` 认独立词位置的 `:kw` 与 `kw:`，冒号也可以是中文输入法的全角 `：`（#599，`keywordOf`）；引号内、盘符 `C:` 与不认识的关键词保留原文。`[Results] TypeKeywordSpace`（默认关）打开后，搜索框（`SearchBar.completeKeyword`）在按空格前问 `Launcher::keywordSpaceCompletion` → `keywordCompleted`：框里只有一个关键词时补成 `kw: `，紧接着再按一次空格还原成 `kw `；插件关键词模式、文件夹内搜索与应用范围不补。测试：`tst_querysyntax`（`typeKeywordPosition`、`quickFilterKeywords`、`keywordThenSpace`）。
- **两阶段并行扫描（`NameSearch`）与按需线程**：各 `SearchEngine` 实例共用进程级 `WorkerPool::sharedNamesPool()`（工作线程按实际分块数动态扩容至 `min(m_targetThreads - 1, count - 1)`，永不析构防 CRT `atexit` 死锁），`SearchEngine` 的 `name`/`scan`/`drives` 线程与 `DocExtractor` 均在首次使用时懒创建。两阶段并行扫描持有读锁：① 256 KB 分块扫去重名池填位图 `NameBits`；② 16,384 项分片扫 `EntryScan` 对置位项做完整匹配（每 OR 分支独立 1024 格祖先缓存）。文件/文件夹分堆（`kindsApart`），堆初始仅预留 1,024 项，大上限改用收集 + `nth_element` 防峰值内存暴涨。
- **排序、优先类型、历史与边缘提示**：
  - `RankBy::Match` 按历史匹配 → 完全同名 → 匹配分排序；`PreferredTypes`（默认 `exe, bat, cmd, ps1, msi`）在同名组置前并加分（非对话框/MCP 生效）。
  - `History` 按 14 天半衰期衰减，请求带不可变快照供工作线程读取；含汉字零命中时 `homophoneQueries` 展开最多 8 个拼音查询复搜并标 `approximate`；读音按音节用 `'` 隔开（“年度报高”→ `nian'du'bao'gao`），每个输入的字只对名称里的一个字，不会把字母连起来重新拆分（#615：“中行仪”不再配到“中心供应”）。
  - 结果不满一屏时 `Launcher::leftOutHints` 统一挂出单次补搜入口（超大文件、系统目录、未列文本类型、未收录外接盘、普通用户范围外、自动内容搜索延迟项及排除项）。
  - 一条都没找到时，另外逐个列出不在索引里的本机磁盘（“D 盘没收录”：未勾选、普通用户模式下没有选中文件夹在上面、整盘排除），文件名搜索提供 `这次也搜它`（`Request::walkFolder` 现场遍历）及第二个入口（搜索范围… / 加入索引 / 排除设置…）；显式“内容”标签无结果时同样列出未收录盘并提供对应设置/加入入口（不提供仅搜文件名的“这次也搜它”）；输入了文件夹或按文件夹筛选时不列。来源是 `SearchEngine::unindexedDrives`（drives 线程，3 秒缓存，仅由 Shown 文件名搜索或显式内容搜索触发，不破坏“全部”的自动内容补充）：外接盘照旧读卷标，本机盘不读卷标（免得每敲几个键唤醒休眠硬盘），跳过 `subst` 盘符，且要等 `IndexService` 进入 `Ready`（卷已规划）才列，避免启动、首次建立时把所有盘都报成没收录。诊断包 `drives` 列出每个本地盘符的类型、外接、是否系统盘（`system_disk`）、文件系统、未就绪错误码与是否在索引里，并附 `unready_volumes` 与 `environment.portable_os`（`isPortableOperatingSystem`），配合 `index_drives_setting`、`index_scope` 判断“某盘文件搜不到”。
  - 可选 `EverythingIpc` 响应 Everything 1.4 `WM_COPYDATA`/`WM_USER` 子集查询。

## 5. 内容索引与文档提取

- **本地内容目录**由 `[Content] Folders` 保存。非空时，后台规划、前台正文扫描及 `Intake` 只处理文件名索引中列出目录的后代。设定生效后查询按新范围筛选，下一轮后台规划清理范围外的文档。列表为空时沿用本地文件名索引范围，远程位置仍按各共享的内容开关处理。

- **倒排存储与合并（`ContentIndex`）**：提取 CJK 单/双字与含空格标点的 3 字符 ASCII gram（`kStateVersion = 8`）；按 96 位 SHA-256 指纹去重；合并经 MinHash 聚类 + 多线程递归图二分重排 + Moffat-Stuiver 二分插值编码。写段（约 8 MB）移交 `m_writing` 脱锁并行排序编码；查询先 `pinIds()` 脱出 `FileIndex` 读锁执行。
- **段文件落盘时机**：`SegmentWriter` 直接写新编号的段文件（不用 `QSaveFile`，不逐段刷盘；没写完的由析构删除），新写或合并出的段标为未落盘；`serialize()`（写快照前）先在锁外、再在锁内对快照要列出的未落盘段 `Segment::makeDurable()`（`FlushFileBuffers`）。多数小段在下一次快照前已被合并掉，从不需要刷盘；快照没列出的段文件崩溃后由 `restore` 清掉。
- **新写的文件何时进内容索引**：经变更日志跟随的 NTFS 卷由 `UsnApplier` 把数据写入报给 `ContentIndex::markChanged` 的 `written`（文档标脏），把写入、新建、改名或移入后的**关闭**记录报给 `closed`（改名保存时目标名下没有写入记录，只有关闭）；非 USN 卷（exFAT / FAT32 / ReFS 及遍历的本机磁盘/选定文件夹）开启本机内容索引时把 `ChangeWatcher` 切为 `Tell::Writes`（切换时重建监听句柄以确保 `ReadDirectoryChangesW` 过滤掩码生效），经 `applyChanges` 与 `Crawler::sync` 的元数据比对把改写与新增文件报给 `ContentIndex::markChanged`（不命中内容扩展名/低优先级过滤的 `Modified` 不触发磁盘探测）。`closed` 里无文档或文档已脏、类型在读取范围内的文件唤醒 `ContentIndexer`。唤醒后静默 2 秒（`Timing::settle`，最多等 2 分钟）开轮，相邻两个被唤醒的轮次相隔至少 2 分钟（`gather`，不让每隔几秒写一次的文件频繁开轮）；一直开着写的文件、从索引外移入的文件夹靠 15 分钟一次的定时轮次（`interval`）。同一文件 10 分钟内最多读一次（`cooldown`）。
- **调度与 NTFS 卷直读（`ContentIndexer` / `NtfsBulk`）**：所有纳入索引范围的本机卷（NTFS、exFAT、FAT32、ReFS 及遍历模式选定文件夹）均进入 `contentVolumes()` 与 `contentDisks()`；其中仅 `journaled == true` 的 NTFS 卷参与 MFT 卷直读，其余本机卷走常规 Win32 句柄读取。常规轮次仅扫 `takeChanges()`、`dueEntries()`、上轮残留与 `Intake`。按活跃状态限流（使用中 1/4 核、空闲 1/2 核；HDD 使用中单盘单文件极低 I/O；搜索框打开及关闭 5 秒内暂停）。用户“暂停”（`[Content] IndexPaused`，设置行的 暂停／继续 与托盘菜单，重启后保持）经 `IndexService::Options::contentPaused` → `ContentIndexer::setUserPaused`：不阻塞调用方，置 `m_interrupt` 让当前轮读完手上的文件就停，此后不开轮、`Intake` 与远程线程（`mayReadRemote`）都不交入；已读文档留在索引里，继续时置 `m_optionsChanged` 立即开轮，由 `Lookout` 只看剩下的文件（不改 `Options`，否则下一轮会看全部文件）。它与搬迁用的 `pause()`／`resume()` 互不覆盖（`still()`）。关掉内容索引即清空，`Settings::settle()` 同时撤销暂停，再打开时立即重建。“只在电脑空闲时建立索引”（`[Content] IndexWhenIdle`，默认关）经 `IndexService::Options::contentWhenIdle` → `ContentIndexer::setIdleOnly`：规划后超过 `kIdleOnlyFew`（200）个文件的大轮次，若 `win32::userAway(kIdleAfter)`（5 分钟无输入、接电源、无全屏）不成立就不读，置 `m_waitingForIdle`（`Status::waitingForIdle`，设置行写“还有 N 个等电脑空闲时读”），文件已由 `Lookout::planned` 记下；运行循环在 `waitForIdle` 里每 `Timing::idleCheck`（30 秒）只查一次空闲、不重新规划，空闲、选项变化、暂停或满 `Timing::interval` 才再开轮。大轮次读的过程中每 2 秒看一次用户，有人动就像暂停一样读完手上的文件即停、转回等待；200 个以内的小轮次照常立即读。远程线程同样只放行 `few`（`mayReadRemote`）。关掉开关置 `m_optionsChanged`，等待中的轮次立即继续。首次或重建待读 ≥2,000 文件时对 `journaled` NTFS 卷开启服务直读（按 LCN 顺序大块读卷绕开 Defender 逐文件扫描，单批 ≤16 MB、总队列 ≤64 MB；字节经共享内存环，见 §2.2；服务端读缓冲在一次 `readAll` 内复用，非 `quiet` 会话的线程关闭执行速度节流以拿到性能核）；服务端先经 `ImpersonateNamedPipeClient` + `OpenFileById(READ_CONTROL)` + `AccessCheck(FILE_GENERIC_READ)`（`AccessGate` 单连接按 `security_id` 缓存 10 秒）严守权限，5 分钟内修改与压缩/加密/云占位/文档回退普通路径。
- **文档提取沙箱（`DocExtractor` / `WinShunExtract.exe`）**：按魔数识别 OOXML/Office 97–2003/WPS/PDF/HTML 伪 `.xls`，先按文件大小+SHA-256 去重同字节副本（`addCopy`），`.texts` 按压缩后 SHA-256 去重。`WinShunExtract.exe` 以受限令牌、低完整性、作业限制（2 GB 内存、禁子进程、隔离 UI）及缓解措施运行，**不打开路径，仅读主进程复制的只读句柄**；≥16 MB 大文档走 `alone` 串行独占并在提取后立即结束该进程释放高水位内存。
- **正则、目录范围与自动搜索边界**：`ContentPattern` 最多 32 根 `ContentNeedle` / 16 条合取路径；`RegexNeed::of` 静态抽取必含字面树缩减候选，正则始终在解码行上实跑核验（加 `(*ANYCRLF)`、`(*LIMIT_MATCH)`、`(*LIMIT_DEPTH)`）。目录范围经 `splitContentQuery` → `UnderFolders` 预筛。**全部**范围的自动内容补充置 `contentIndexedOnly`，仅单线程查已有索引与 `.texts` 缓存、绝不拉起 `WinShunExtract.exe`，跳过项由 `deferred` 引导切到**内容**范围完整扫描。例外是刚写的纯文本（`kFreshSeconds`/`kFreshFiles`/`kFreshBytes`）：15 分钟内修改或新建（复制件按建立时间）、索引还没读到、已关闭（大小已知）且不超过 1 MB 与该类上限、不隐藏也不在 AppData/系统/程序目录（应用在那里反复改写配置和日志，每次按键都会重读）的非文档文件，按新到旧最多直接读 16 个，被跟踪卷上的经 `Intake` 交给索引；其余照计入 `deferred`，被写入者占着打不开的也计入它。

## 6. 已知边界与测试入口

- **当前已知边界**：拼音仅认开头且 `!排除` 不走拼音；大小写折叠仅限 ASCII，1–2 字母英文词不进内容索引；非 NTFS 卷与遍历模式没有 NTFS 变更日志，关掉 Win顺 期间的文件内容改动在下次启动重扫（开启“启动时重新扫描其他磁盘”）或手动刷新后补齐，MFT 批量直读仅用于经变更日志跟随的 NTFS 卷；未实现布尔括号分组；`DocExtractor` 不支持加密文档及 `xlsb`/`odt`/`RTF`/`EPUB`/`OFD`（图片/扫描件 OCR 由 `winshun.ocr-search` 插件提供；压缩包内的文件名由 `winshun.archive` 插件提供，宿主不解析压缩包）；`EverythingIpc` 为 1.4 子集；远程内核同步 I/O 取消后退出仍可能等待系统超时。
- **测试与基准**：`tst_core`、`tst_querysyntax`、`tst_searchworkload`、`tst_unindexeddrives`、`tst_everything`、`tst_service`、`tst_remotecontent`、`tst_wsl`、`tst_contentdetails`、`wsbench`。
