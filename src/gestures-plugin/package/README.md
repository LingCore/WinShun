# 鼠标手势 · Mouse gestures

插件库里的 C++ 常驻插件（设置 → 插件 → 插件库 里安装），需要 Win顺 0.41.0 或更新版本。装上并打开后，在任何窗口里按住右键画一下，松开就执行这个手势的动作；画的时候屏幕上有一条轨迹，旁边写着松开会做什么。除了右键，也可以用中键和侧键画。点插件卡片上的“设置”打开手势设置窗口。

## 能做什么

- **画手势**：上下左右组合（最多 6 段），还能**画圈**（顺时针、逆时针），或斜着画一笔（↗ ↘ ↙ ↖，2.5.0，设置了才识别；没设置时提示里写“没有设置”）。默认：← 后退，→ 前进，↑ 回到顶部，↓ 到底部，↓→ 关闭窗口，↓← 最小化，↑↓ 打开 Win顺 搜索框。画 V 就是 ↓↑，倒过来的 V 就是 ↑↓，开口大一点也认得（2.12.0）。手势列表里按住每行左边的把手拖动排序。
- **换按键、组合手势与键鼠组合**（#436）：设置窗口“常规”页的“触发手势的鼠标按键”里，右键、中键、侧键（后退）、侧键（前进）可以同时启用几个，至少留一个；在画板上用未启用的中键或侧键画时，会直接提示并提供一键启用按钮。左键只能当组合手势的第二个键，平常的点击和拖动不受影响。组合手势支持按住手势键再点另一个鼠标键（比如按住右键点左键），也支持**按住手势键再按键盘按键**（比如按住右键按 `Q`、`Space`、`1`、`F2` 等，可连按多次执行，也可以先画一段再按键，按 `Esc` 取消；仅在配置了键鼠规则且按住手势键期间按需启用键盘拦截，平时零键盘钩子开销）。录手势时可以选它只认当时按的那个键，还是任意启用的键都算。
- **按住 Ctrl、Alt 或 Shift 画**（#472）：同一个手势按着这些键画是另一个手势，比如平常 → 是前进，按住 Shift 画 → 可以设成切到下一个标签页。在设置窗口的画板上按住这些键画就能录。没设带键手势的地方，按着这些键点右键还是程序原来的功能（比如 Shift+右键的扩展菜单）。动作在松开按键后才执行，松开 Alt 不会打开菜单栏，松开 Shift 不会切换输入法。
- **划词工具条**（2.9.0，默认关）：在设置窗口“选中文字时”一页打开后，拖选或双击一段文字，旁边弹出一排按钮：复制、搜索或打开、翻译、二维码。选中一个网址时，点“搜索或打开”直接打开它（需要 Win顺 0.98.0 或更新版本）。选中一句话时，仍然搜索这句话。按钮可以增删、换顺序，也能换成别的动作（比如带 {query} 的网址）。点别处、按任意键、滚滚轮、切换窗口时收起。弹出时不读文字也不碰剪贴板，点了按钮才读。浏览器里也能用。
- **仅使用划词工具条**：在“选中文字时”打开这个选项，自动开启工具条，其他手势、角落、屏幕边、滚轮动作和插件快捷键都停用。关掉选项恢复原规则，工具条继续可用。暂停或禁用插件时工具条也停用。
- **选中文字后画**：先选中一段文字再画，手势就用这段字。默认：↓ 复制，↑ 网页搜索，→ 翻译（结果显示在气泡里，点一下复制；翻译服务的密钥不对时气泡里直接说明，#444）。没选中文字时，还是平常的手势。选中的文字由 Win顺 用 Windows 的 UI 自动化来读，不经过剪贴板，剪贴板里原来的东西不会被换掉。浏览器、VS Code、微信等用 Chromium 做的程序和 Firefox 里画的时候不读（一读它们就打开整套无障碍功能，变慢，VS Code 还会进入屏幕阅读器模式）：同一个手势平常也有动作的做平常的；只给选中文字设的手势，和翻译、搜索、二维码这类要用选中文字的动作，松手后 Win顺 替你按一下 Ctrl+C 读出来，读完把剪贴板原样放回去。
- **选中文字后按快捷键**：在设置窗口“选中文字时”一页下面加一个快捷键（比如 Ctrl+Alt+T），选中文字后按它就翻译，动作可以改成复制、网页搜索等。这个在浏览器、VS Code、微信里也能用：Win顺 读不到时，替你按一下 Ctrl+C 读出选中的字，读完马上把剪贴板原样放回去，Win顺 自己的剪贴板历史里不会多一条（Windows 的剪贴板历史 Win+V 会记下这段字）。快捷键被别的程序占用时，设置里会标红。在浏览器里用要 Win顺 0.42.0 或更新的版本。
- **屏幕分区**：同一个手势在屏幕四个角上画可以做不同的事，比如只在右下角画圈才关机。角上的范围是屏幕宽、高各五分之一。
- **触发角**：把鼠标推到屏幕角落停一下就执行，停多久可以在设置窗口“角落和屏幕边”一页调（默认 0.15 秒，手滑容易碰到就调长，#651）；**摩擦边**：在屏幕边上来回蹭几下就执行。只算屏幕的外边缘，两块屏幕相接的地方不算。默认都没设置。
- **贴着屏幕边滚滚轮**（2.4.0，#570）：把鼠标推到屏幕边上顶住，再滚滚轮，滚一格做一次，每条边的向上滚、向下滚各设一个动作，比如左边调音量、右边调亮度、上边切换标签页。顶住的时候那条边上亮起一小段，表示这里的滚轮现在归手势；离开边缘哪怕几个像素，滚轮就照常滚页面。按着 Ctrl、Alt、Shift、Win 或鼠标键时不算，全屏的程序和排除名单里的程序里也不算。在设置窗口“角落和屏幕边”一页下面设置，默认都没设置。
- **按住手势键滚滚轮**：默认切换上一个、下一个标签页；滚过滚轮，松开按键不弹菜单。按下后约 1 秒内开始滚就行，不用先动一下鼠标（#769）；开始滚以后，中间停多久都行。不同的手势键可以设不同的动作，也可以搭配 Ctrl、Shift、Alt 修饰键组合单独绑定动作（#769）。
- **按程序分组与单个程序设置**（#826）：在设置窗口「程序」页可以新建程序分组（例如把多个浏览器放进「浏览器」分组），组内程序共用一套手势和滚轮规则；同时仍可给某个单个程序补设或设成“什么都不做”来单独覆盖分组里的同一个手势。优先级为：单个程序 > 程序分组 > 全局（同一程序同属多个分组时，靠后的分组优先）。
- **动作**：后退、前进、刷新、回到顶部、到底部；新建、关闭、重新打开、切换标签页；关闭、最小化、最大化、置顶窗口，显示桌面、任务视图、切到上一个窗口、这个程序里不用手势（排除当前程序）；复制、剪切、粘贴、撤销、重做、全选，网页搜索、用 Win顺 搜、翻译、生成二维码、大写金额；鼠标左键、右键、中键单击，后退键、前进键，滚轮上下一格或五格（在手势起笔的地方做；贴着屏幕边滚时，边上是空的桌面，就滚前面那个窗口）；打开 Win顺 搜索框，截图、贴图、识别文字；静音、音量、亮度、播放暂停、上一首下一首；锁屏、关闭屏幕、睡眠、关机、重启、注销。也可以按任意组合键、打开文件夹或程序、打开网址、运行命令、输入一段文字。
- **打开下载文件夹这类**：“打开文件夹或程序…”里下载、桌面、文档、此电脑、回收站点一下就设好；别的文件夹、文件、程序可以选或直接写。
- **运行命令**（要 Win顺 0.85.0）：和在“运行”框（Win+R）里输入一样，比如 `ipconfig /all`、`D:\脚本\备份.bat`，命令行的结果留在窗口里；可以选“不显示窗口”“以管理员身份运行”。
- **用选中的文字与当前程序路径**：网址、路径和命令里写 `{query}` 会在执行时换成选中的文字（比如 `https://search.bilibili.com/all?keyword={query}`、`ping {query}`；要经过命令提示符而选中的文字里有 `& | < > %` 这类符号时不运行）。打开和运行命令里还可以写 `{process_path}`（当前窗口所属程序的完整路径）与 `{process_dir}`（所在目录），比如运行 `explorer /select,"{process_path}"` 定位当前程序，或在“打开文件夹或程序”里直接填 `{process_dir}` 打开它所在的目录。
- **生成二维码**：选中一段文字画手势，指针旁出现它的二维码，手机一扫就拿到；点一下复制二维码图片。
- **大写金额**：选中数字金额（如 `123.02`、`¥1,234.50`）后点划词工具条按钮、画手势或按快捷键，自动转成人民币财务大写（如 `壹佰贰拾叁元零贰分`）并直接复制到剪贴板，指针旁同步显示结果便于核对；可在「选中文字时」把“大写金额”加进划词工具条。
- **截图、贴图、识别文字**（要装“截图与录屏”插件和 Win顺 0.85.0）：画一下就框选截图；或把刚复制的图钉在屏幕上（剪贴板里没有图就贴最近一次截图）；或框一块屏幕，里面的字直接复制。
- **关闭屏幕不让电脑睡眠**（#636）：有些笔记本（“现代待机”机型）一关屏幕整台电脑就睡了，正在放的东西跟着停。在这种电脑上，“关闭屏幕”改为全屏变黑，电脑和播放照常，动一下鼠标或按任意键恢复。别的电脑照旧是真的关屏。
- **组合键拖动移动与调整窗口大小**（#717、#829）：在“常规”页分别打开后，按住选定的修饰键（`Alt`、`Ctrl+Alt`、`Ctrl+Shift`、`Alt+Shift`）和鼠标键（左键/中键/右键/侧键）在窗口任意位置拖动，即可移动窗口（最大化的先还原）或按 3×3 九宫格分区调整窗口大小（四角拖对角、四边拖单边、中间拖右下角；最大化或固定大小的窗口不动）。默认移动为 `Alt + 中键`、缩放为 `Alt + 右键`，两者默认关着；只点一下不拖仍按原样放行，拖动中按 Esc 取消并恢复原位置/大小。与带修饰键的手势冲突时以此功能优先，排除名单里的程序、全屏程序、桌面和任务栏不受影响。
- **提示文字**（#472）：画手势时轨迹旁写的是要做的动作，比如“Ctrl+Up”。在设置窗口里点动作，在弹出面板最下面的“提示文字”里写上自己的说法（比如“上移段落”），提示里就显示这句，列表里这一行也用它当标题；不填就还是动作的名字。触发角、摩擦边和快捷键的提示也一样。关机这类先倒数的动作，倒数卡片上照旧写实际要做的事。
- **亮度加、亮度减**（2.4.0；自定义步长 #623）：调鼠标所在那块屏幕的亮度，默认每次 5%，可在“常规 › 亮度调节步长”按 1%–25% 自定义（离散档位笔记本面板与小范围 DDC/CI 显示器均会自动防卡档），旁边显示调到了百分之几。笔记本自己的屏幕直接调；外接显示器要显示器支持 DDC/CI 并在它的菜单里开着，调不了时会提示。
- **关机、重启、注销、睡眠先倒数**：屏幕中间出现一张卡片倒数 5 秒，按 Esc 或点“取消”就不做；有没保存的程序时，Windows 照常会问。
- **轨迹和文字提示各有开关**（#747，2.12.0）：设置 › 常规 里，“画出轨迹”管画的那条线（和屏幕边上的小标记），“显示文字提示”管线头旁写着松开会做什么，以及“已复制”这类小提示。可以只留线、只留字或都关。原来把“画出轨迹和将要做的事”关着的，两项都保持关着。

## 用起来

- **按键照常用**：只是点一下手势键，菜单或它原来的功能照常（先接住这一下，松开后原样补上）。要用这个键拖动（比如右键拖文件），按住先停一下再拖。给这个键设了组合手势时，按住不动会一直等你点第二个键（多久都行），动起来才是平常的拖动（#436）。
- **反悔**：画到一半按 Esc 或点一下左键，松开就什么都不做（左键已设成组合手势时，点它就是那个组合）。
- 按着 Win 时不画手势；按着 Ctrl、Alt、Shift 时，只有设了带这几个键的手势才画，别的照常。
- **不用手势的地方**：设置里列的程序；全屏的游戏、幻灯片、视频（设置里可以打开）；触摸和笔。普通的最大化窗口不算全屏，任务栏自动隐藏、或副屏上没有任务栏时也一样能用（#635）。
- **排除程序的两种用法**（#651）：列进“不用手势的程序”的程序，默认连角落和屏幕边也不触发；在“常规”页打开“排除的程序里，角落和屏幕边照常用”，就只是鼠标按键不画手势（比如 Photoshop 里右键留给它自己），推到角落、在屏幕边蹭或滚滚轮仍然照常。要排除当前这个程序，不用去设置里找：给手势、角落、屏幕边或快捷键选动作“这个程序里不用手势”（在“窗口”一类里），在那个程序里做一下，就把它加进名单，提示里说明了在哪里改回来。
- **管理员身份运行的窗口**：Windows 不让普通权限的程序拦截、补发这些窗口里的鼠标操作，鼠标按键在那里和平常一样。让 Win顺 以管理员身份运行（插件卡片上点“以管理员身份重新启动”），手势就跟着有管理员权限，在这些窗口里也能用（#635）。关了用户账户控制（UAC）或用内置 Administrator 账户时本来就到处能用（需要 Win顺 0.71.0）。
- 输入 `手势`（或 `gestures`）列出设好的手势，第一行 Enter 暂停或恢复；暂停会记住，重启后还是暂停。
- 1.0 里改过的手势，升级后自动搬到新的设置里。

## 最近的版本

- **2.14.2** 划词工具条的「搜索或打开」会在选中网址时打开它，选中普通文字时搜索。The selection toolbar now labels this action “Search or open” to explain how it handles links.
- **2.14.1**（#878） 修复手势打开程序、文件、网址或运行命令后，窗口有时留在原窗口后面的问题。勾选“不显示窗口”的命令仍在后台运行。

- **2.13.1**：补全手势画板 `PadReader` 重置录入状态时的属性变更通知，避免录制面板界面偶发不刷新。权限不变。

- **2.13.0**：「程序」页新增**程序分组**（#826），多个程序共用一套手势与滚轮规则，单个程序规则自动优先覆盖分组；「常规」页新增 3×3 九宫格**拖动调整窗口大小**并支持自定义移动/缩放的修饰键与鼠标键组合（#829）；恢复“运行命令”动作里的不显示窗口与管理员运行说明。权限不变。

- **2.12.0**：划词翻译的气泡里，选中的是一个词或短语（一行、40 个字以内）时，译文下面多出词典里的读音和释义，字小一点、颜色淡一点，最多八行；点一下仍只复制译文。要先在“翻译”的 `dict` 里下载过词库，并要 Win顺 0.97.0 和翻译 2.12.0；没有这个词就只有译文。画 V 和倒过来的 V，开口大一点也认作 ↓↑ 和 ↑↓，不再当成 ↓→ 之类别的手势。权限不变。

- **2.11.1**：录快捷键时，Ctrl+] 这类标点键也能录了（以前只认字母、数字、功能键和 `）。权限不变。

- **2.11.0**：“常规”页新增“Alt + 中键拖动移动窗口”（默认关着）：按住 Alt 和鼠标中键拖动，指针下面的窗口跟着走，不用点到标题栏，没有标题栏的窗口也能挪开（#717）。权限不变。

- **2.10.0**：“选中文字时”加“仅使用划词工具条”，只用工具条、不用鼠标手势（#707）。设置窗口变窄时分页换行。权限不变。
- **2.9.4**：录快捷键的框加宽到放得下提示文字。权限不变。
- **2.9.3**：设置窗口里“排除的程序里，角落和屏幕边照常用”和角落停留时间，重开后不再弹回原值（#670）。
- **2.9.1** 屏幕角可设停留时间。排除程序时可单独保留屏幕角，也可直接把当前程序加入排除列表。
- **2.9.0**：划词工具条：选中文字后旁边弹出复制、搜索、翻译、二维码按钮，在设置的“选中文字时”一页打开（默认关）。修复任务管理器这类管理员窗口在最前面时右键偶尔没反应（#588）。
- **2.8.0**：手势能运行命令、打开下载等文件夹、截图、贴图、识别文字（运行命令和截图这几项要 Win顺 0.85.0）；选中文字后画一下生成二维码。浏览器里选中的文字也能用手势复制、搜索、翻译。
- **2.7.1**：编辑手势时挑动作、挑程序的输入框能按 Tab 切换。用 Win顺 0.84.0 的共用代码重新编译。
- **2.7.0**：任务栏设了自动隐藏、或副屏上没有任务栏时，最大化的程序里手势不再没反应（#635）。Win顺 以管理员身份运行时手势插件也以管理员身份运行，管理员身份打开的窗口里也能用手势（#635，新增权限“跟随 Win顺 的管理员权限”）。有些笔记本一关屏幕就睡眠：在这种电脑上“关闭屏幕”改为全屏变黑，播放不停，动一下鼠标恢复（#636）。
- **2.6.2**：设置窗口挪到缩放比例不同的另一块屏幕上时，内容铺满窗口（#631）。用 Win顺 0.80.0 的共用代码重新编译。
- **2.6.1**：按右键没画手势、补发的那一下右键，每次运行的前几次会在日志里记一行（指针下面是什么窗口、系统收没收下这次点击；不记窗口标题和内容），用来排查“开着手势时桌面和托盘图标不出右键菜单”（#588）。
- **2.6.0**：屏幕边上滚滚轮调亮度的步长可以自己定。
- **2.5.1**：电脑内存还够用时，闲着的时候照常把占用的内存还给系统：原先只看“内存用了七成”就不还，内存大的电脑上几乎总是不还。用 Win顺 0.77.0 的共用代码重新编译。
- **2.5.0**：可以设置斜着画的手势 ↗ ↘ ↙ ↖（#616）：在设置窗口的画板上斜着画一笔，选上动作就行。只认一笔直的斜线，不能和别的方向连着画（↓→ 这类照旧）；没有设置斜向手势的方向，画出来和以前完全一样，不会把画歪的 ↓、→ 认成斜的。松手时带出的小钩不影响。
- **2.4.6**：选动作的面板里，“系统”一类有 14 个动作，面板只留了 12 行，最后几个压在“提示文字”上、伸到面板外（#610）；现在面板按最长的一类定高，窗口太矮放不下时在面板里滚动，滚到头再滚也不会把面板关掉。
- **2.4.5**：手势认得更准：松手时带出的小钩、拐角处冲过头又拉回来的一小段、长笔画中间的抖动不再算一笔（比最长一笔的五分之一还短的不算），原先 ↓← 末尾带个小钩会被读成没设置的 ↓←↑，松手什么都不做；读出来的手势没有设置时，再只看长笔画去对已经设置的手势。“触发手势的鼠标按键”里勾上中键、侧键后不生效、重开设置窗口又变回只有右键的问题（#604）。“搜索框”动作打开的搜索框和快捷键打开的一样了：同样的位置、同样的内容，再画一次收起；原先贴着任务栏出现、多一行“常用应用”（#605，要 Win顺 0.74.0）。选中文字后的手势在 Notepad4、Notepad++ 这类编辑器里可以用了（#604，要 Win顺 0.74.0）。
- **2.4.4**：Windows 11 26H2 上开着手势时，在桌面和托盘图标上点右键不出菜单的问题：插件重新发出的点击现在按下后隔一小会儿再松开，和手点的一样（#588）。
- **2.4.3**：关了 UAC 或用内置 Administrator 账户时，画线手势和选中文字手势不触发（只有屏幕角落、屏幕边能用）的问题由 Win顺 0.71.0 修好（#584）；手势因为窗口是管理员身份而放过鼠标时，日志里记一行，便于排查。
- **2.4.2**：用 Win顺 0.70.0 的共用代码重新编译。
- **2.4.1**：用 Win顺 0.69.0 的共用代码重新编译（悬停提示在点击后收起）。
- **2.4.0**：贴着屏幕边滚滚轮（每条边向上、向下各一个动作，顶住时边上有提示）；新动作“亮度加”“亮度减”（#570）。
- **2.3.8**：用 Win顺 0.65.0 的共用代码重新编译。
- **2.3.7**：按着 Ctrl、Alt 或 Shift 画手势、动作是正好包含这些键的组合键时（比如按住 Ctrl 画、动作是 `Ctrl+↑`），画完马上执行，不用先松开按键（#472）；闲着时少占内存（#546）；用 Win顺 0.63.0 的共用代码重新编译。
- **2.3.6**：修正设置窗口里选中的标签和按键标记在深色下文字看不清的问题；用 Win顺 0.62.0 的共用代码重新编译。
- **2.3.5**：修复快捷键录入控件在切换焦点时的偶发布局警告，打开设置窗口不再阻塞宿主应答；用 Win顺 0.60.0 的共用代码重新编译。
- **2.3.4**：快捷键录入支持 Home、End、PgUp、PgDown 组合，较长的组合键会在输入框里完整显示。
- **2.3.3**：用 Win顺 0.57.0 的共用代码重新编译。
- **2.3.2**：设置窗口里画板滚到标签页下面时，标签页点不了，已修好；用 Win顺 0.56.0 的共用代码重新编译。
- **2.3.1**：在手势设置窗口里粘贴某些程序复制的文字不再闪退（#513）。
- **2.2.1**：为避开睡眠唤醒后闲着时偶发的崩溃，界面一次回收内存，不再分步回收（#490）；用 Win顺 0.51.0 的共用代码重新编译。
- **2.2.0**：按住 `Ctrl`、`Alt` 或 `Shift` 画的手势可以设成另外的动作（#472），没设的照旧，`Shift`+右键菜单、`Ctrl`+右键拖动不受影响；设了组合手势的键按住不动也会等第二个键，不再提前当成单击放过去（#436）；系统内存紧张时闲着不主动归还内存（#471）。
- **2.1.3**：中键、侧键也能画手势，几个键同时启用，还有组合手势（#436）；翻译密钥不对时直接说明（#444）；用 Win顺 0.45.0 的共用代码重新编译。
- **2.1.2**：Windows 10 上手势卡片和气泡画出 1 像素的边；用 Win顺 0.44.0 的共用代码重新编译。
- **2.1.1**：选中文字快捷键带 `Alt`、`Win`、`Shift` 时，松开后不再触发浏览器的“…”按钮、菜单栏、开始菜单或切换输入法；设置窗口在 Windows 11 上恢复边框、阴影和圆角（#419）。
- **2.1.0**：选中文字后按快捷键；浏览器里按住右键滚滚轮连续切标签页。
- **2.0.0**：选中文字后画、画圈、屏幕分区、触发角、摩擦边、按程序设置、更多动作和新的设置窗口。

## 权限

- **elevated**：Win顺 以管理员身份运行时，插件也以管理员身份运行，手势才能在管理员身份打开的窗口里用（#635）。Win顺 以普通权限运行时它也一样，从不弹 UAC。
- **ui**：装鼠标钩子、画轨迹和提示、按键。
- **processes**、**winshun:open**：动作是程序、文件或网址时，请 Win顺 用你的普通权限打开；网页搜索也由 Win顺 打开。
- **clipboard:write**：点翻译气泡时把译文放到剪贴板。
- **system:power**：关机、重启、睡眠由 Win顺 来做（插件自己没有这个权限）。
- **selection:read**：画手势或按快捷键时请 Win顺 读一下前台窗口里选中的文字（插件的沙盒碰不到别的程序的窗口）。

---

A resident C++ plugin from the plugin library (Settings → Plugins → Plugin library), for WinShun 0.41.0 or later. Hold the right button anywhere and draw; let go and the gesture's action runs, with a trail and what it will do shown while you draw. The middle and side buttons can draw too. The 设置 button on the plugin's card opens the gestures window.

- **Gestures**: up to 6 directions, and **circles** (clockwise, counter-clockwise). Defaults: ← back, → forward, ↑ top, ↓ bottom, ↓→ close the window, ↓← minimize, ↑↓ WinShun's search box.
- **Other buttons, mouse chords and button + key chords** (#436): under 常规 › 触发手势的鼠标按键, any of the right, middle, back and forward buttons can start gestures, at least one of them; drawing on the settings pad with a trigger button that is not enabled yet shows a notice with a one-click Enable button. The left button only ever completes a chord, so ordinary clicks and drags are untouched. A chord can be a trigger button held while clicking another mouse button (hold right, click left), or **holding a trigger button and pressing a keyboard key** (e.g. hold right + press `Q`, `Space`, `1`, `F2`, optionally after a stroke; repeatable while the trigger stays held, `Esc` cancels, and the keyboard hook is only installed on demand while a trigger button with key-chord rules is held — zero overhead during normal typing). When recording a gesture, choose whether it belongs to the button pressed or to any enabled one.
- **With Ctrl, Alt or Shift held** (#472): a gesture drawn with these keys held is a gesture of its own: → goes forward, Shift + → can switch to the next tab. Hold them while drawing on the settings pad to record one. Where no such gesture is set, a right click with them held does what it always did (Shift + right click: the extended menu). The action runs once the keys are let go, and letting go of Alt or Shift no longer opens a menu bar or switches the input method.
- **With words selected**: select some text first, then draw, and the gesture acts on it. Defaults: ↓ copy, ↑ web search, → translate (in a bubble; click it to copy; a refused translation key is named there, #444). WinShun reads the selection through UI Automation, never the clipboard, so what is on it stays. Browsers, VS Code, WeChat and other Chromium programs, and Firefox, are not read while you draw (asked, they turn their whole accessibility on and get slower; VS Code goes into its screen reader mode): a gesture that also has a plain action does that; one set only for selected text, and actions that need the text (translate, search, QR code), copy it with Ctrl+C once you let go and put the clipboard back.
- **Shortcuts for selected text**: add a shortcut (e.g. Ctrl+Alt+T) at the bottom of the 选中文字时 page; select some text and press it to translate, or set it to copy, search the web and so on. It works in browsers, VS Code and WeChat too: where WinShun cannot read the selection, it presses Ctrl+C for you and puts the clipboard back at once, without a new entry in its own clipboard history (Windows' own, Win+V, keeps the words). A shortcut another program holds is marked in red. Browsers need WinShun 0.42.0 or later.
- **Screen corners for gestures**: the same gesture can do something else when drawn in a corner of the screen (a fifth of its width and height), e.g. a circle in the bottom right shuts down.
- **Hot corners and rubbed edges**: push the pointer into a corner and rest a moment, or rub it back and forth along an edge. How long to rest can be set on the “Corners and edges” page (0.15 s by default; longer if a slip of the hand keeps hitting a corner, #651). Only the outer edges of the desktop count. Off by default.
- **The wheel at a screen edge** (2.4.0, #570): push the pointer against a side of the screen and turn the wheel; each notch does the action set for that side and direction (the volume on the left, the brightness on the right, tabs at the top). A short bar lights up on that side while the pointer is against it; a few pixels away the wheel scrolls as always. Not with Ctrl, Alt, Shift, Win or a mouse button held, nor in full-screen or excluded programs. Set on the “Corners and edges” page; off by default. New actions: brightness up and down, for the screen the pointer is on (a laptop's own panel directly, another monitor over DDC/CI when it has it turned on).
- **Gesture button + wheel**: previous / next tab by default; no menu on release after the wheel was used. Start turning it within about a second of the press; the pointer need not move first (#769). Each gesture button can have its own.
- **Per program & program groups** (#826): under the Programs tab, create a named group (such as “Browsers”) to share gestures and wheel actions across similar apps, while rules for a single program override the group (or set one to “Do nothing” to turn it off there). Priority: single program > program group > global (when an app belongs to multiple groups, the later group wins).
- **Programs left alone** (#651): a program on the “programs left alone” list has no gestures, and by default no corners and edges either; turn on “Corners and edges still work in those programs” (General page) to leave only the mouse buttons plain there (the right button stays Photoshop's, the volume at the screen's edge still works). To leave the program in front alone without opening the settings, give a gesture, corner, edge or shortcut the action “No gestures in this program” (under Window) and do it in that program: it joins the list, and the note says where to take it back.
- **Opening apps** (2.14.1) asks Windows to bring the app forward. This also applies to files, links and visible commands. Hidden commands stay in the background.
- **Actions**: page, tab, window (including “No gestures in this program”), text, WinShun, media and system actions (lock, screen off, sleep, shut down, restart, sign out), any keys, open a folder, program or address, run a command, or type some text.
- **Downloads and the like**: Downloads, Desktop, Documents, This PC and the Recycle Bin are one click in the open panel; any other folder, file or program can be chosen or typed.
- **Run a command** (needs WinShun 0.85.0): as in the Run box (Win+R), e.g. `ipconfig /all` or a `.bat`; a console's output stays in its window. Optionally with no window, or as administrator.
- **With the selected text or active program path**: `{query}` in an address, path or command becomes the selected text, e.g. `https://search.bilibili.com/all?keyword={query}` or `ping {query}` (a command that goes through the command prompt does not run when the text has `& | < > %` and the like). In Open and Run actions, `{process_path}` and `{process_dir}` expand to the target window's executable path and folder — e.g. run `explorer /select,"{process_path}"` to reveal the app in Explorer, or open `{process_dir}`.
- **QR code**: select some text and draw; its QR code appears by the pointer for your phone, and a click copies the picture.
- **Screenshot, pin, read text** (needs the Screenshot plugin and WinShun 0.85.0): draw to take a screenshot; to pin the picture you just copied on the screen (or the last screenshot); or to box a piece of the screen and copy the text in it.
- **Screen off without sleeping** (#636): on laptops with Modern Standby, turning the display off puts the whole computer to sleep and stops what is playing. There, “screen off” blacks the screens out instead; the computer and playback go on, and moving the mouse or pressing a key brings the screen back. Other computers turn the display off as before.
- **Window move & resize by modifier + drag** (#717, #829): under General, turn on window move (`Alt + middle` by default) and/or window resize (`Alt + right` by default), with customizable modifier (`Alt`, `Ctrl+Alt`, `Ctrl+Shift`, `Alt+Shift`) and mouse button (`Left`, `Middle`, `Right`, `X1`, `X2`). Resize uses proportional 3×3 window zones (corners resize two edges, sides resize one, center resizes bottom-right) and skips maximized or fixed-size windows. Clicking without dragging passes through unchanged, Esc cancels and restores the original size/position, and excluded/full-screen/shell windows are untouched. Both are off by default.
- **Hint text** (#472): the hint by the trail names the action, such as “Ctrl+Up”. Click the action in the settings window and write your own words in 提示文字 at the bottom of its panel (“Move paragraph up”): the hint shows them, and so does the gesture's row; left empty, it is the action's name again. Hot corners, rubbed edges and shortcuts show them too. The countdown card of shut down and the like still says what it will do.
- **Shut down, restart, sign out and sleep count down first**: a card counts down 5 seconds; Esc or Cancel stops it. Programs with unsaved work can still hold Windows up.
- **The trail and the text hints have a switch each** (#747, 2.12.0): in the settings window under General, “Draw the trail” is the line you draw (and the small mark at a screen's edge); “Show text hints” is the words by the line's end that say what letting go will do, and the small notes such as “Copied”. Keep the line without the words, the words without the line, or turn both off. Anyone who had “Draw the trail and what it will do” off keeps both off.

A plain click of a gesture button still does what it did (the menu for the right button); to drag with it, hold still a moment first. A button with a chord set waits as long as it is held still for the second button, and drags once it moves (#436). Esc or a left click while drawing cancels (unless the left button completes a chord there). Not with Win held, nor with Ctrl, Alt or Shift unless a gesture is set for those keys; not in the programs listed in the settings, full-screen games and video (unless turned on; an ordinary maximized window is not full screen, even with an auto-hiding taskbar, #635), or touch and pen. In windows run as administrator they work when WinShun runs as administrator too (the plugin card offers the restart; with UAC off or on the built-in Administrator account they work everywhere anyway, WinShun 0.71.0 or later). `gestures` lists them; Enter on the first row pauses or resumes. Gestures changed in 1.0 are carried over.

Recent versions: **2.7.1** Tab moves between fields when picking a gesture's action or program. **2.7.0** gestures work in maximized windows again where the taskbar hides itself or a second screen has none (#635); when WinShun runs as administrator the gestures do too, so they work in administrator windows (a new permission, `elevated`, #635); on laptops that sleep whenever the display is turned off, “screen off” blacks the screens out instead and playback goes on (#636). **2.6.2** the settings window fills correctly on a screen of another scale (#631); rebuilt with WinShun 0.80.0's shared code. **2.6.1** logs the first few re-sent right clicks of each run (which window was under the pointer and whether Windows took the click; no titles), to track down missing desktop and tray menus (#588). **2.6.0** the brightness step can be set. **2.5.1** gives memory back while idle whenever the computer has enough. **2.5.0** slanted gestures ↗ ↘ ↙ ↖ (#616). **2.4.6** the action picker kept 12 rows while 系统 has 14 actions, so the last ones ran over the hint box and out of the panel (#610); it is now as tall as its longest category, scrolls inside when the window is too low, and the wheel at the end of a list no longer closes it. **2.4.5** gestures are read more surely: the hook a hand makes as the button is let go, the bit back at a corner it overshot and a wobble across a long stroke are no strokes of the gesture any more (anything under a fifth of its longest stroke), where ↓← with a small hook at its end read as ↓←↑, which is not set, and nothing happened; a gesture that is not set as it reads is taken by its long strokes alone when those are set; the middle and side buttons ticked under “Mouse buttons for gestures” did nothing and were gone when the settings window opened again (#604); the Search box action opens the search box as its shortcut does, in the same place with the same content, and hides it when drawn again, where it came up over the taskbar with a row of apps (#605, needs WinShun 0.74.0); gestures for selected text work in editors such as Notepad4 and Notepad++ (#604, needs WinShun 0.74.0). **2.4.4** on Windows 11 26H2 a right click on the desktop or a tray icon opened no menu with gestures on: a click the plugin sends again is now pressed, then let go a moment later, as a hand does (#588). **2.4.3** with UAC off or on the built-in Administrator account, drawn and selected-text gestures never started (corners and edges did); WinShun 0.71.0 fixes it (#584), and the log says once a program when a press is left alone for a window with higher rights. **2.4.2** rebuilt with WinShun 0.70.0's shared code. **2.4.1** rebuilt with WinShun 0.69.0's shared code (a hover tip goes at a click). **2.3.8** rebuilt with WinShun 0.65.0's shared code. **2.3.7** a gesture drawn with Ctrl, Alt or Shift held whose action is a shortcut containing those very keys (Ctrl held, `Ctrl+↑`) runs at once, without waiting for the keys to be let go (#472); less memory while idle (#546); rebuilt with WinShun 0.63.0's shared code. **2.3.6** fixes selected tabs and key marks that were hard to read in dark mode in the settings window; rebuilt with WinShun 0.62.0's shared code. **2.3.5** fixes a layout warning in the shared hotkey recorder and replies before launching the settings window; rebuilt with WinShun 0.60.0's shared code. **2.3.4** records shortcuts with Home, End, PgUp and PgDown. Long shortcuts fit the recording field. **2.3.3** rebuilt with WinShun 0.57.0's shared code. **2.3.2** the settings window's tabs work again when the drawing pad is scrolled under them; rebuilt with WinShun 0.56.0's shared code. **2.3.1** pasting text that some programs copy into the gesture settings no longer crashes them (#513). **2.2.1** QML collects garbage at once rather than in steps, against a rare crash while idle after sleep (#490); rebuilt with WinShun 0.51.0's shared code. **2.2.0** a gesture drawn with `Ctrl`, `Alt` or `Shift` held can do something of its own (#472), while those not set stay as they were (`Shift` + right click's menu, `Ctrl` + right drag); a button with a chord set waits for the second one however long it is held (#436); idle memory is kept while Windows is short of it (#471). **2.1.3** middle and side buttons, several at once, and chords (#436); a refused translation key is named (#444); rebuilt with WinShun 0.45.0's shared code. **2.1.2** a 1 px edge on the cards and bubbles on Windows 10; rebuilt with WinShun 0.44.0. **2.1.1** shortcuts with `Alt`, `Win` or `Shift` no longer leave the browser's “…” button, a menu bar, Start or an input-method switch behind; the settings window has its border, shadow and corners back on Windows 11 (#419). **2.1.0** shortcuts for selected text; right button + wheel keeps switching tabs in browsers. **2.0.0** selected-text gestures, circles, screen corners, hot corners, rubbed edges, per-program rules, more actions and the new settings window.

Permissions: `elevated` (runs as administrator when WinShun does, so gestures work in windows run as administrator; it never asks for UAC), `ui` (hook, trail, keys), `processes` and `winshun:open` (WinShun opens programs, files, addresses and web searches with your normal rights), `clipboard:write` (copying a translation), `system:power` (WinShun shuts down, restarts or sleeps; the plugin has no right to), `selection:read` (WinShun reads the words selected in the window in front when you draw or press a shortcut; the plugin's sandbox keeps it from other programs' windows).
