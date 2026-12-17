# 窗内定位 · Find in window · Поиск в окне

插件库里的 C++ 常驻插件（设置 → 插件 → 插件库 里安装）。基于 Windows UI Automation（零 DLL 注入、零跨进程写内存），既支持经典列表控件里的零阻力盲打定位，也支持任意现代窗口的全控件快搜；内置中文拼音、英文与俄文（西里尔字母、大小写与 `ё/е` 归一）及欧洲变音字母匹配。

- **列表内直接打字定位**：焦点在经典列表或树形控件（如「笔和触控」「Internet 属性」、7-Zip/WinRAR、服务、注册表、设备管理器中的 `SysListView32`、`SysTreeView32`、`ListBox`）时，直接打拼音首字母（如 `sj` → `双击`、`bd` → `本地 Intranet`）、全拼、英文或俄文（包括俄语 `Ж/Б/Ю/Э/Х/Ъ/Ё` 等 OEM 字母键与 AltGr 组合）即可筛选，多列列表的副列文字也一起参与搜索，并实时在后台选中并滚入视野。按 `Tab` 可随时把当前词扩展到搜索整个窗口。资源管理器、桌面和“打开/另存为”对话框交由 Win顺 本体接管，不冲突；不常驻键盘钩子，仅在焦点落入列表控件期间按需启用。
- **快捷键搜当前窗口**：默认 `Win+Alt+F`（或搜索框里输入 `窗内` / `定位` / `wf` / `окно`），用 UI Automation 扫描当前活动窗口的 **标签页、列表项、树节点、按钮、复选框/开关、输入框、菜单项与链接**，支持深入 Win11 设置等现代列表卡片发现嵌套开关与按钮。支持顶部筛选胶囊或 `@tab` / `@btn` / `@list` / `@toggle` / `@input`（及 `@标签` / `@按钮` / `@列表` / `@开关` / `@输入` / `@вкладки` / `@кнопки` / `@список` / `@перекл` / `@поля`）按类型过滤。
- **实时强调色高亮框与快捷直达**：上下键或鼠标经过结果行时，在原窗口对应的列表项、标签页或按钮上画一圈强调色细线框，同名按钮与后台发灰选中项一眼分清；`Alt+1`–`Alt+8` 可直接确认对应行。
- **按控件语义防误触**：列表/树项按 `Enter` 只定位选中并归还焦点（不会误触发 `#32770` 属性页的“确定”按钮关掉窗口），`Ctrl+Enter` 或双击才激活/展开；按钮与链接按 `Enter` 点击，开关与复选框按 `Enter` 切换状态，标签页按 `Enter` 切换，输入框按 `Enter` 直接聚焦；`F3` / `Shift+F3` 在匹配项间循环跳转。
- **大列表与权限边界**：虚拟超大列表或超过安全上限的控件会自动放弃并完整归还已按键，不拖慢对方程序。普通权限下受 Windows UIPI 限制无法操作以管理员身份运行的窗口（如默认提权的注册表、服务、设备管理器）；**以管理员身份运行 Win顺 时，管理员窗口同样可用**。
- **ui 与 elevated**：`ui` 用于焦点监听、按需键盘钩子、UI Automation 读取/操作及绘制定位浮窗与高亮框；`elevated` 仅在 Win顺 本身以管理员身份运行时生效（普通运行时仍是普通权限、不弹 UAC）。所有内容仅在本地实时匹配，不落盘、不上传。

---

A resident C++ plugin from the plugin library (Settings → Plugins → Plugin library), built on Windows UI Automation with zero DLL injection and zero cross-process memory writes. Full Chinese, English, and Russian UI and Unicode matching (Pinyin, Cyrillic case + `ё/е` folding, and European diacritic folding).

- **Type directly in classic list and tree controls**: when focus rests inside a `SysListView32`, `SysTreeView32`, or `ListBox` (such as Windows Property Sheets, 7-Zip/WinRAR, Services, Registry Editor, or Device Manager), typing filters items immediately (including sub-column text, Chinese pinyin, Cyrillic letters including OEM keys, and AltGr characters) and syncs selection & scroll in real time. Press `Tab` to widen the same query to the whole window. File Explorer, Desktop, and Open/Save dialogs remain handled by WinShun itself, and the keyboard hook is installed only while a qualifying list control holds focus.
- **Search any active window**: press `Win+Alt+F` (or type `wf` in WinShun) to scan tabs, list/tree items, buttons, checkboxes/switches, text inputs, menus, and links via UI Automation across Win32 dialogs, Windows 11 Settings (including toggles/buttons nested inside list cards), WPF, Qt, browsers, and Electron apps. Filter by category chips or `@tab`, `@btn`, `@list`, `@toggle`, `@input`.
- **Live highlight outline & safe confirmation**: navigating results frames the matching control in the target window with a hollow accent outline; press `Alt+1`–`Alt+8` to jump directly to a visible row. `Enter` on list/tree items selects and restores focus without accidentally confirming `#32770` dialogs (`Ctrl+Enter` or double-click activates/expands); `Enter` clicks buttons/links, toggles checkboxes, switches tabs, and focuses inputs; `F3` / `Shift+F3` cycles matches.
- **Safety & rights**: massive virtual lists are skipped safely and captured keys are replayed in order. Under normal rights, elevated windows (such as Regedit, Services, or Device Manager) are blocked by Windows UIPI; running WinShun as administrator lets this plugin work in elevated windows too. Requests `ui` and optional `elevated` (active only when WinShun itself runs elevated); nothing is saved or sent anywhere.

---

Постоянный C++ плагин из библиотеки плагинов (Настройки → Плагины → Библиотека плагинов) на базе Windows UI Automation — без инъекции DLL и без записи в чужую память.

- **Быстрый ввод в классических списках и деревьях**: когда фокус находится в `SysListView32`, `SysTreeView32` или `ListBox` (Свойства системы, 7-Zip/WinRAR, Службы, Реестр, Диспетчер устройств), достаточно начать печатать — поддерживаются все русские буквы (включая `Ж/Б/Ю/Э/Х/Ъ/Ё` на OEM-клавишах), регистронезависимый поиск, взаимозаменяемость `ё`/`е` (при строгом различении `и`/`й`), диакритика, китайский пиньинь и поиск по дополнительным столбцам. Нажмите `Tab`, чтобы расширить запрос на всё окно.
- **Поиск по всему активному окну**: нажмите `Win+Alt+F` (или введите `окно` / `wf` в WinShun), чтобы найти вкладки, элементы списков, кнопки, переключатели, поля ввода, меню и ссылки в любом окне, включая вложенные переключатели в Параметрах Windows 11. Поддерживаются фильтры-чипы и префиксы `@вкладки`, `@кнопки`, `@список`, `@перекл`, `@поля`.
- **Подсветка в реальном времени и безопасное подтверждение**: при выборе строки нужный элемент обводится рамкой акцентного цвета в целевом окне; `Alt+1`–`Alt+8` мгновенно выбирает видимую строку. `Enter` в списках выделяет элемент и возвращает фокус без случайного закрытия диалога (`Ctrl+Enter` или двойной клик активирует), переключает флажки/вкладки, нажимает кнопки и переводит фокус в поля ввода.
- **Права и безопасность**: слишком большие виртуальные списки пропускаются с полным возвратом нажатых клавиш. Для окон администратора (Реестр, Службы, Диспетчер устройств) запустите WinShun от имени администратора. Все данные обрабатываются только локально.
