# Writing plugins for Win顺 (WinShun)

Plugins add keyword commands to the search box and mix their rows into the list. The interface and plugins run with normal user rights (only a plugin with `elevated` runs as administrator, and only while Win顺 does; see Permissions); a separate service reads the NTFS index. A slow or crashing plugin never holds the launcher up. Three ways to write one, a single protocol:

For a new plugin in the Library, choose **Install and enable** and review its permissions. Declining keeps it installed and off. Updates preserve the existing switch; installing a local archive does not automatically enable it. If an upgrade cannot restore a previously enabled feature, the Installed tab keeps the reason and offers Retry and local package installation without discarding its settings or data.

| Kind | What you write | For |
|---|---|---|
| **Zero-code** | `plugin.json` only | a keyword that opens a URL or a program, jumps to a folder, runs a saved search, or lists fixed items |
| **Once** (a process per query) | any language; the query comes in environment variables, the rows go to stdout | small tools, used now and then |
| **Resident** | any language; JSON-RPC lines on stdio | anything queried on every key, anything with state, PowerShell (slow to start) |

The plugins that come with Win顺 are in `<install dir>\plugins\` (all off until you turn them on under Settings → Plugins): `winshun.tools` (calculator, units, colours, timestamps, UUIDs, Base64, hashes; C++), `winshun.kill` (end a process; C++ with `elevated`: while Win顺 runs as administrator it ends system services and other users' processes too, #517), `winshun.go` (zero-code), `winshun.switches` (system switches; C++ resident, see "System switch providers").

Win顺's other own plugins are not in the setup but in the plugin library, to install when you want them (Settings → Plugins → Library; sources in `src\<name>-plugin\`, the manifest and README in its `package\`): `winshun.capture` (screenshots and recording; C++ on Win顺's own Qt, see "Resident plugins with windows of their own" below), `winshun.cloudbackup` (cloud backup: the settings backup uploaded by itself to a WebDAV server or a private GitHub repository, `cloud` to back up now or restore; C++, resident and eager, has Win顺 make and restore the backup through `winshun:backup` and only carries the file, GitHub #276), `winshun.semantic` (search by meaning: `? a sentence` finds documents by what they are about, with the embedding model you pick — the Local models plugin, Ollama on this PC or a cloud service's key; C++, resident, takes the text Win顺 already read through `winshun:content`), `winshun.localsend` (LAN transfer: phones and computers on the same network send each other files and text, works with the LocalSend app; `传` or `ls`, or 用局域网发送… on a file's menu; C++, resident and eager, uses `network:listen`, `notifications` and the `files` trigger), `winshun.sync` (clipboard sync: text, pictures, files and folders shared between your Windows PCs and Macs running Mac顺 over ShunSync v1 ([shunsync-protocol.md](shunsync-protocol.md), with the test vectors both share in [shunsync-test-vectors.json](shunsync-test-vectors.json)), end to end encrypted, no account and no server; `同步` or `sync`; C++, resident and eager, uses `network:listen`, `clipboard:read`, `clipboard:write` and `notifications`), `winshun.break` (break reminder: a short break every 20 minutes and a long one every other time, a small bar before, then every monitor dimmed with a countdown; `休息` or `break`; C++, resident and eager, only `ui`, draws its own windows and holds the keyboard with a hook during a break), `winshun.explorer-tabs` (Explorer tabs: a folder window that opens while another File Explorer window is there becomes a tab of that window, as ExplorerTabUtility does; hold Ctrl+Shift for a window; `标签页` or `tabs` shows the state and pauses it; C++, resident and eager, `ui` and `elevated` (with Win顺 running as administrator it merges administrator windows too), ShellWindows events and a WinEvent hook, nothing injected into Explorer; the keyword is only there to pause it), `winshun.gestures` (mouse gestures: hold the right button and draw, and the gesture's action runs on release, with a trail and what it will do while drawing; `手势` or `gestures` lists and pauses them; C++, resident and eager, `ui` for the low-level mouse hook, a layered window and SendInput, and `processes` with `winshun:open` to have Win顺 open a program or address; normal rights, so windows run as administrator are out of its reach), `winshun.expander` (text expander: an abbreviation typed in any program, then a space or punctuation, becomes its text, and Backspace right after takes it back; `缩写` or `expander` lists and pauses them; C++, resident and eager, only `ui` for the low-level keyboard and mouse hooks and SendInput; its abbreviations are a `"multiline": true` text, hence 0.41.0; left alone while an input method writes Chinese, in Win顺's own windows and in windows run as administrator), `winshun.otp` (two-step codes: `otp` or `2fa` lists the accounts with the codes of the moment, Enter copies one without a trace in the clipboard histories; accounts are added from a link or key on the clipboard and imported from files of Bitwarden, 2FAS, Aegis and others, GitHub #812; C++, resident and lazy, the keys encrypted with DPAPI in its data folder, its window drawn through `hostUi`: a C++ example of that), `winshun.deskbox` (Desktop Boxes: lightweight wallpaper-layer desktop organizer with real-folder portals, WinShun-indexed smart boxes, multi-tab boxes, local Markdown notes, `Win+Alt+Space` Peek with inline pinyin filter, `Win+Alt+P` Privacy Shield, and undoable auto-organize; `desk`, `box`, `盒子` or `桌面`, plus folder context menu "Map as Desktop Box"; C++, resident and eager, pure Win32 + Direct2D software rendering + `hostUi` manager, `ui`, `winshun:search`, `winshun:open` and `files:write`, zero Explorer injection and normal user rights), `winshun.topmost` (always on top: a shortcut keeps the window in front above the others and takes it off again, `置顶` or `top` lists the windows and resolves real UWP app names and icons; C++, resident and eager, `ui` and `elevated` (with Win顺 running as administrator it can pin administrator windows too); its shortcut is a `hotkey` setting that Win顺 registers for it, hence 0.45.0; under normal rights a window run as administrator cannot be changed, and the window says so), `winshun.window-find` (find in window: type pinyin or keywords directly in classic list and tree controls to locate items, or press `Win+Alt+F` / type `wf` to search tabs, buttons, list items and switches across any active window via UI Automation with a live accent highlight ring; C++, resident and eager, `ui` and `elevated`, no DLL injection and on-demand keyboard hook only, hence 0.46.0), `winshun.mic-feedback` (Voice & Mic: works purely as a local microphone waveform monitor with active Core Audio / WinShun app icons and zero recording/network, or as modern global voice dictation + **voice control for WinShun & Windows** with zero-hook Raw Input hold-to-talk (`Right Alt`), dedicated voice command key (`Right Ctrl`) & wake-word prefix, double-tap hands-free lock, Esc cancel, language-recommended offline sherpa-onnx models — Qwen3-ASR 0.6B, NVIDIA Parakeet TDT 0.6B, Whisper Large-v3-Turbo, or lightweight SenseVoice-Small — or cloud ASR, personal hotword & polyphonic homophone correction, sub-millisecond local voice command engine (search, launch/kill apps, volume/media, dark mode/Explorer/Bluetooth/Wi-Fi/keep-awake/lock, screenshot/OCR/translate, one-sentence diagnostic zip export) + optional whitelisted LLM intent fallback, optional AI polish, clipboard-history-safe smart paste and searchable voice history; `麦`, `麦克风`, `语音`, `mic` or `voice` checks status, searches history, switches modes or manages models; C++, resident and eager, `ui`, `elevated`, `network`, `clipboard:read`, `clipboard:write`, `winshun:open` and `system:settings`, needs 0.49.0), `winshun.translate` (`tr sentence` with your own DeepL or OpenAI-compatible API key, or offline with the Local models plugin; C++, resident, `debounceMs` 300, a "Translating…" row first, a chat service's translation shown as it comes), `winshun.localmodel` (local models: llama.cpp models on this computer, translation and search by meaning with no network (a chat model and an embedding model); download a recommended model or pick a .gguf of your own, the GPU when there is one; C++, resident, eager, `processes` to run llama-server, `network:listen` for an OpenAI-compatible API on 127.0.0.1 only; `memoryMB` 16384, hence 0.49.0), `winshun.bookmarks` (`bm words` searches Chrome and Edge bookmarks; C++, once), `winshun.ocr-search` (image text search: `ocr words` finds words in pictures, scanned PDFs and pictures inside documents, and also answers in Content and All; C++, resident; the package needs the WinShun version that built it), `winshun.media` (media preview: isolated-process LGPL FFmpeg fallback for Space and Alt+P previews when Windows cannot decode a video or sound, including Sony H.265 10-bit 4:2:2 + LPCM MP4, MKV/MOV/MXF/ProRes and high-bit-depth WAV, exiting immediately on close to free all memory; `media` to check status; C++, once, `strict` sandbox, minWinShun set to the Win顺 version that built it), `winshun.models` (model preview: turn, move and zoom an FBX or OBJ model, one tab each; `model`, `fbx` or `obj` opens the window, a switch in the window, off at first, has a double-click open `.fbx` and `.obj` here and puts Preview model in their Explorer menus; C++, resident, started when first used; the package needs the WinShun version that built it), `winshun.devtools` (developer tools, starting with a JSON tool: `json` for the JSON on the clipboard or typed, copied formatted, minified or escaped, Enter for a window with a tree to browse and search names and values; JSON pasted straight into the search box too, and View in JSON tool on a `.json` file's menu; C++, resident and lazy, on Win顺's own Qt, `ui`, `clipboard:read` and `clipboard:write`, the `regex` and `files` triggers and `details`; the package needs the WinShun version that built it), `winshun.archive` (archive search: finds files by name inside zip, 7z, rar, tar.gz and other archives, typed as usual or as `zip name`; C++, resident and eager in the `strict` sandbox, asks Win顺 for the list of archives with `list_files` under `winshun:search` and itself reads only each archive's list of files; a content-search provider whose rows use `details` to hand the member to the details pane and the preview; the package needs the WinShun version that built it) and `winshun.web` (web search: a declarative plugin with no program, sites managed in its settings, see Web search below). One that came with an earlier Win顺 and that you had on is installed from the library after the upgrade, settings kept. Each is a working example with a README.

Plugins by other people, and a place to share yours: [WinShun-plugins](https://github.com/LingCore/WinShun-plugins) (install and update them right from Settings → Plugins → Library: each download is checked against the list's size and sha256, then installed as an archive would be; or download a `.wsplugin` yourself and install it from the archive on the Installed tab; see its CONTRIBUTING to submit one). The Library goes online when its tab is opened (at most once in ten minutes), when Refresh is pressed, or to install; with Automatic updates on and plugins from the library installed, it also checks for updates once a day in the background. The last list is kept in the data folder as `plugin-index.json`.

**Plugins by others are maintained by their authors.** When one misbehaves, choose "Report a problem to the author" in its card's "…" menu: it opens the Issues of the author's repository (the `repo` the library lists; for a plugin not installed from the library, its `homepage`: a GitHub repository's Issues, or the page itself). A plugin without a homepage gets its listed repository as Homepage. Win顺's own Issues are for Win顺 and its official plugins (theirs point there). When you submit a plugin, set `repo` to your own repository and keep its Issues open.

The Chinese version, [plugins.md](plugins.md), is the reference; this one follows it.

Each official native library plugin states its minimum host in its manifest's `minWinShun` (capture 0.18.0 and Explorer tabs 0.19.0, for example). Their `.wsplugin` packages are built by the main repository's release script and published on the existing WinShun-plugins repository, with `bundled: false`. The first-screen rule for a content provider's rows in All (the first three after the first five name rows) applies from WinShun 0.19.0. Registry validation permits only their named executables and capture's named DLL from that repository. Never replace a published package with different contents: bump the plugin version. See the registry's [maintainer instructions](https://github.com/LingCore/WinShun-plugins/blob/main/CONTRIBUTING.md#维护者).

**Web search** is now the optional `winshun.web` 2.0 library plugin (`src/web-plugin/package`). It declares a host capability and starts no extra process. Its card manages sites and suggestions. Upgrades merge the former built-in settings and enabled legacy sample keywords once; uninstalling keeps the settings. Fresh profiles start disabled; existing profiles use plugin recovery, retaining their data if the library is offline.

## Quick start

A plugin is a folder under `%LOCALAPPDATA%\WinShun\plugins\<id>\` with a `plugin.json`. Fastest: Settings → Plugins → Installed → Developer mode (turning it on adds a Developer tab) → **New plugin…**, pick a language, and a template is written with its SDK file; turn the switch on and type its keyword. Edits to the script reload it; the message log shows every line that goes back and forth.

### 1. Zero-code: a keyword that opens a URL

`%LOCALAPPDATA%\WinShun\plugins\me.npm\plugin.json`:

```json
{
  "manifest": 1,
  "id": "me.npm",
  "name": "npm",
  "version": "1.0.0",
  "commands": [
    {"id": "npm", "keyword": "npm", "title": "Search npm", "run": {"url": "https://www.npmjs.com/search?q=%s", "home": "https://www.npmjs.com/"}}
  ]
}
```

`npm lodash` and Enter opens the search; `npm ` alone (with the space) opens the home page. `run` may also be `{"program": "C:\\…\\code.exe", "args": "%s"}` (with `"suggest": "paths"` the words are looked for as file and folder names, listed above the command's row, and Enter puts the chosen one's full path in `%s`; `"files"` finds files only, `"folders"` folders only; since 0.32.0), `{"folder": "%USERPROFILE%\\Downloads"}`, `{"search": {"query": "ext:pdf %s", "scope": "files"}}` (as if typed into the box) or `{"items": [{"id": …, "title": …, "open": {"path": …}}]}` (a fixed list the words filter).

Zero-code paths beginning with `%USERPROFILE%\Desktop`, `Documents`, `Downloads`, `Pictures`, `Music` or `Videos` resolve through Windows known folders to their current locations, including other drives, OneDrive and network shares. Subpaths are supported. `%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup` also resolves to the current Windows Startup folder. This applies to `run.folder`, `run.program`, working directories, and fixed items' `open.path` and subtitles containing variables. Use an explicit absolute path to target a specific location.

### 2. Python, once: a few lines

`me.hello\plugin.json`:

```json
{
  "manifest": 1,
  "id": "me.hello",
  "name": "Hello",
  "version": "1.0.0",
  "runtime": {"mode": "once", "program": "python", "script": "main.py"},
  "commands": [{"id": "hi", "keyword": "hi", "title": "Say hello", "hint": "a name"}]
}
```

`me.hello\main.py` (copy `winshun.py` from `src/plugins-sdk/` or start from the Python template of "New plugin…" under Settings → Plugins):

```python
import winshun

q = winshun.query()                      # q.text: the words after the keyword
winshun.reply([
    winshun.item("hi", f"Hello, {q.text}", "Enter copies", copy=q.text),
    winshun.item("len", f"{len(q.text)} characters", valid=False),
])
```

A Python process per query (tens of milliseconds). Without the SDK: read `WS_QUERY`, print `{"items": [...]}`, a bare array, or plain text lines (one row each; Enter copies).

### 3. PowerShell, resident: one process that stays

`me.ps\plugin.json`:

```json
{
  "manifest": 1,
  "id": "me.ps",
  "name": "PS",
  "version": "1.0.0",
  "runtime": {"mode": "resident", "program": "powershell", "script": "main.ps1"},
  "commands": [{"id": "ps", "keyword": "ps", "title": "PowerShell"}]
}
```

`me.ps\main.ps1` (**UTF-8 with a BOM**; `WinShun.psm1` beside it):

```powershell
Import-Module "$PSScriptRoot\WinShun.psm1"
Start-WinShunPlugin -Name 'me.ps' -OnQuery {
    param($q, $plugin)
    @(New-WinShunItem -Id 'hi' -Title "Hello, $($q.text)" -Copy $q.text)
}
```

PowerShell takes a few hundred milliseconds to start the first time, then a few milliseconds per query; it exits after 10 idle minutes. For C++ see the head of `src/plugins-sdk/winshun.h` and `src/tools-plugin/`.

## The SDK

Three files in `src/plugins-sdk/`; "New plugin…" copies the right one into the plugin's folder. They only wrap the protocol: using them is optional.

| File | Once | Resident |
|---|---|---|
| `winshun.py` | `query()`, `settings()`, `item(...)`, `reply(items)`, `is_action()` / `action_request()` / `effects(...)` | `serve(on_query, on_action=None, on_settings=None, on_details=None, on_ui_event=None)`; handlers get `(q, plugin)` with `plugin.partial()`, `plugin.log()`, `plugin.notify_user()`, `plugin.toast()`, `plugin.progress()`, `plugin.refresh()`, `plugin.status(text, progress=None, tone=None, actions=None)` (0.46.0), `plugin.tool(name, **args)` (from another thread too, such as a window's: `serve()` hands it the answer), `plugin.update_settings(values)`, `plugin.settings`, `plugin.capabilities`; for host-rendered native windows call `plugin.open_ui()`, `plugin.update_ui()`, `plugin.ui_patch()`, `plugin.ui_notice()`, `plugin.close_ui()` (and `winshun.ui_node()`), handling events in `on_ui_event(event, plugin)`; a plugin with its own window also passes `serve()` `on_initialized`, `on_appearance` (`plugin.appearance`), `on_show_settings`, `on_tray_menu` / `on_menu`, `on_hotkey` (with `plugin.register_hotkeys(keys)`; keys it registers itself go to `plugin.hotkeys(keys)`) and `on_shutdown`, see "Host-rendered native UI" and "Resident plugins with windows of their own" below; `plugin.edit_picture()` with `on_picture_edited` |
| `WinShun.psm1` | `Get-WinShunQuery`, `Get-WinShunSettings`, `New-WinShunItem`, `Send-WinShunReply`, `Send-WinShunEffects` | `Start-WinShunPlugin -OnQuery {…} -OnAction {…} -OnDetails {…} -OnShowSettings {…} -OnUiEvent {…}`, `Send-WinShunPartial`, `Write-WinShunLog`, `Send-WinShunNotify`, `Send-WinShunToast`, `Send-WinShunProgress`, `Invoke-WinShunTool`, `Open-WinShunUi`, `Update-WinShunUi`, `Close-WinShunUi`; `-OnPictureEdited` |
| `winshun.h` | `winshun::onceQuery()`, `onceSettings()`, `once(items)`, `onceAction()` / `onceEffects()` | derive from `winshun::Plugin`, override `query()` (and `queryResult()`, `action()`, `settingsChanged()`, `showSettings()`, `uiEvent(const Json&)`, `initialized()`, `shuttingDown()`, `appearanceChanged()`, `details()`, `hotkey(key)`), call `serve()`; members `partial()`, `log()`, `notifyUser()`, `toast()`, `progress()`, `refresh()`, `status(text, progress, tone, actions)`, `updateSettings()`, `tool()`, `hasHostUi()`, `openUi()`, `updateUi()`, `closeUi()`, `settings()`, `capabilities()` (what `initialize` said this WinShun can do: `hostHotkeys`, `details`, `hostUi`, …), which other threads may call too (sending is locked); to have WinShun register shortcuts for the plugin use `registerHotkeys(keys)` (since 0.46.0; call it on the thread running `serve()`, such as in `initialized()` or `settingsChanged()`), and a press comes back as `hotkey(key)`: see `register_hotkeys` under “Resident plugins with windows of their own”; `editPicture()` with `pictureEdited()`, `hasPictureEdit()` |

Effect helpers: Python `winshun.hide() / keep() / notify(text) / copy(text) / set_query(text) / open_path(path) / open_url(url) / replace(items)`; PowerShell `New-WinShunEffect -Hide / -Keep / -Notify / -Copy / -SetQuery / -OpenPath / -OpenUrl / -Replace`; C++ `winshun::effect::hide()` and the rest.

## The manifest (plugin.json)

Top level:

| Field | Required | Meaning |
|---|---|---|
| `manifest` | yes | schema version, `1`; a newer one than Win顺 knows is refused |
| `id` | yes | `author.name`, `[a-z0-9._-]` only, the folder's name |
| `name` | yes | a string, or `{"zh": …, "en": …}` picked by the interface language ("text" below) |
| `version` | yes | e.g. `1.2.0`; installing a lower version over a higher one asks |
| `description` | no | one sentence (text) |
| `author`, `homepage`, `license` | no | shown on the card; `homepage` is a link |
| `icon` | no | a PNG / JPG / ICO in the plugin folder (`name.dark.png` for the dark theme; **no SVG**); else the first command's icon |
| `minWinShun` | no | not enabled below it |
| `runtime` | once / resident | see below |
| `permissions` | no | see "Permissions" |
| `commands` | yes | At least one. The declarative providers `winshun.web` and `winshun.design` can supply an empty array. |
| `embeddedPng` | no | Reserved for `winshun.design`. Maps file extensions to embedded PNG paths, e.g. `{"cdr":"previews/thumbnail.png"}`. Requires an empty `commands` array and no `runtime`. Only affects built-in previews. |
| `settings` | no | see "Settings" |
| `ai` | no | `{"expose": true}`: the commands may become AI tools (the user still has to allow it); see "For AI" |
| `trayMenu` | no | the title (text) of a submenu in the tray menu; see "Resident plugins with windows of their own" below |
| `pictures` | no | `["pin", "edit"]`: Pin to screen and Edit on the pictures of the clipboard history and picture files among the results go to this plugin; see "Resident plugins with windows of their own" below |
| `settingsWindow` | no | `true`: the plugin has a settings window of its own, and its card a Settings button; see "Resident plugins with windows of their own" below |
| `translate` | no | which of its commands translates (its `id`, e.g. `"tr"`). The screenshot's Translate (`translate_text`) hands the text to that command as what was typed: the first row's `copy` is the translation (several lines come back one line each); a first row with the `id` `setup` means no service is set up yet (or the service refused the key), its title saying what to set, and the next translate plugin is tried. The plugin's own program answers it, not a zero-code command. Since 0.32.0 |

`runtime`:

| Field | Meaning |
|---|---|
| `mode` | `once` or `resident` |
| `program` | `python`, `pwsh`, `powershell`, `node`, or an exe in the plugin folder (relative path). A missing interpreter puts "needs Python 3" with a download link on the card; one found that cannot run is named, with the reason (see "Python not found" below) |
| `script` | the entry script; default `main.py` / `main.ps1` / `main.js` |
| `args` | extra arguments (array) |
| `cwd` | working folder; default the plugin folder |
| `env` | extra environment variables (`WS_*` cannot be overridden) |
| `encoding` | stdout's encoding: `utf-8` (default) or `oem` (Windows PowerShell 5.1 without an encoding set; the templates set UTF-8) |
| `timeoutMs` | one query's budget: resident 1500, once 3000, at most 10000 |
| `debounceMs` | asks only once typing pauses this long: once plugins default to 120; resident ones to 0 (every key), and one that goes online for every query sets it (Translate: 300) — the process still starts at the first key |
| `idleExitSec` | resident: idle seconds before exit, default 600; `0` never. Not while a window of its own or of the host's is on screen (the JSON window, say), so what is being edited stays |
| `start` | resident: `lazy` (default, on first use) or `eager` (started asynchronously once enabled, configured and permitted; for hotkeys, background receiving and push, without a fixed ten-second delay) |
| `memoryMB` | the job's memory limit (each process, its child processes too), default 512, at most 16384 (0.49.0; older Win顺 at most 2048, more is taken as 2048). A model in video memory counts towards the process's commit on Windows too |
| `sandbox` | `normal` (medium integrity, as you) or `strict` (low integrity: cannot write your folders, only its own data folder; for exe plugins that write nothing) |

`commands[]`:

| Field | Meaning |
|---|---|
| `id` | unique within the plugin; the settings keys and the AI tool name use it |
| `title`, `description`, `hint` | the name, one sentence, the placeholder in keyword mode (all text) |
| `icon` | see "Icons" |
| `keyword` | a string or an array. **Keyword + space** enters keyword mode; the keyword alone puts the command's hint row first (Enter or Tab enters, ↓ reaches the names found); two or more characters a keyword begins with (`uu` for `uuid`) add a row after the apps, before the files (the keyboard stays where it is; Tab completes to `uuid ` from any row; two rows at most, none when too many keywords qualify); hint rows come in All only (in Files, Folders, Contents and Apps the keyword alone is a name), but keyword + space typed there runs in All until the keyword is taken out, when the scope comes back; the user may change it, and may give the command a shortcut of its own on the card (from 0.49.0): pressed in any program, the search box opens with the command's first keyword typed; nothing for the plugin to do |
| `triggers` | beyond the keyword: `{"regex": "…", "minLength": 1, "maxLength": 64}` (the whole input matches: rows are pushed into 全部; `match` carries the groups), `{"push": {"minLength": 2, "maxItems": 3}}` (every key; resident + eager only), `{"files": {"kind": "any", "max": 1000, "extensions": ["jpg"], "title": {"zh": "用局域网发送…", "en": "Send over LAN…"}}}` (an entry `title` in the menu of file and folder rows, for the whole selection when several are selected; `kind` is `file` / `folder` / `any`, `max` 20 by default and 1000 at most, `extensions` apply to files only; an `"if"` naming a `bool` setting shows the entry only while that setting is on, see Settings. Chosen: one `action` with `trigger` `files`, `action` `files` and `files` the full paths, no item) |
| `mode` | `list` (default) or `instant`: the keyword alone, with no space after it, sends `query` to the plugin, and what it returns leads the list; the files and programs found for that word follow as usual (with a space after the keyword the list is the command's alone; GitHub #242). Opening a window or changing anything still belongs in `action` (the user pressed Enter): `query` arrives while the user types, and they may be looking for a file with those letters in its name |
| `suggest` | Lightweight content-matched command suggestions (array of objects; requires `keyword`): each entry takes `{"regex": "…", "minLength": 1, "maxLength": 4096, "whenEmpty": true, "title": …, "subtitle": …}`. Evaluated by WinShun itself **without starting the plugin process or sending network requests**: offers a suggestion row in All (with `whenEmpty: true` by default, only when no direct local file/app matched, so ordinary file search stays untouched; with `false`, placed after apps and before files). Pressing Enter (or Tab) fills `<keyword> <input>` to run the command. Suited for translation, dictionary lookup, Base64, `otpauth://` links and similar workflows; older WinShun versions ignore the field. |
| `contentSearch` | `true`: a content-search provider; requires `runtime` and receives `trigger: "content"`. See “Content-search providers” below. |
| `history` | `false`: what is typed after the keyword stays out of the user's search history; for commands people type passwords or tokens into (the bundled tools' `md5` and `b64` do this). Left out, it is kept (from 0.39.0; earlier versions keep no plugin command). |
| `shortcutRuns` | An item's id: the shortcut the user records for this command on the plugin's card runs that item at once (as Enter on its row) instead of opening the search box; requires `runtime`. For commands that just do something (the screenshot plugin says `start`). Left out, the shortcut opens the search box with the keyword typed, as it does in an older Win顺, which ignores the field. |
| `wordLookup` | Boolean, false by default. A command that looks one word up (the translate plugin's `dict`): `translate_text` with `dictionary: true` asks it about the text it has just had translated and hands what the dictionary has back to the calling plugin. Its answer is written as a dictionary's: the first row has `presentation` `word` (its title the word and its reading), the rows after it with `presentation` `definition` are the meanings (the title the meaning, `partOfSpeech` its part of speech); a word with several readings has them told apart by `heading` rows whose `id` starts with `reading`. When the first row is not a `word` (not found, dictionary not downloaded yet) no dictionary is handed back. Needs the plugin's process, not a zero-code command, and the manifest must declare `translate`. From 0.97.0; an older Win顺 ignores the field. |
| `shortcutTakesSelection` | Boolean, false by default. True: the command's shortcut opens the search box with the words selected in the program in front (on one line, 4,000 characters at most) after the keyword, selected so that typing replaces them (the translate plugin says so). Read as `selected_text` reads them: when nothing can be read, `Ctrl+C` is pressed once for the user and the clipboard put back. From 0.96.0; an older Win顺 ignores the field. |
| `actions` | `[{"id": "kill", "title": "Kill", "key": "Enter"}, …]`: the order gives Enter / Ctrl+Enter / Shift+Enter; the menu lists all; none means one `default` |
| `run` | zero-code only: `url` (`%s` is the text, URL-encoded; `home` for the keyword alone), `program` (`%VAR%` expanded; `%s` in `args`; `suggest`: `files | folders | paths` lists paths found for the words to choose from), `folder`, `search` (`{"query": "ext:pdf %s", "scope": "all | files | folders | content"}`), `items` (item objects; `%VAR%` in `open.path` expanded) |
| `cache` | `{"seconds": 60}`: how long the same text's answer is reused |
| `ai` | `{"description": "…", "parameters": {JSON Schema}}` for the AI tool; default: `description` plus a `query` string |

Unknown fields are ignored. A validation error is a sentence, shown as is on the settings page.

## Community native review

Community packages containing executables or DLLs can be submitted with the registry's `--unreviewed-native` flow and `review: "unreviewed-native"`. They require WinShun 0.22.0 or newer. The library shows their review state, and installation requires individual user consent once; later updates come as any other plugin's. Users can view the publisher's source page before installing. Publishers retain the unreviewed marker when posting later versions.

## Shared host Qt runtime

Since WinShun 0.22.0, ordinary-privilege MSVC x64 Release executables can request the host Qt runtime in their manifest.

```json
{
  "minWinShun": "0.22.0",
  "runtime": {
    "mode": "resident",
    "program": "my-tool.exe",
    "qt": "host",
    "qtVersion": "6.12.0"
  }
}
```

The host and plugin require the same Qt major and minor version. A third component is the minimum patch version, and `6.12` accepts that major/minor line. The contract provides Core, Gui, Qml, Quick, QtQuick, Basic Controls and Layouts. Each plugin has its own process and QML engine. Since 0.23.0 (GitHub #255; declare `"minWinShun": "0.23.0"`), an `elevated` plugin can use the host Qt too: the folder the elevated Win顺 loads its own Qt from.

Before creating the child process, the runner prepares its DLL, platform-plugin and QML paths and supplies `WS_QT_DIR` and `WS_QT_QML_DIR`. Ordinary static Qt imports work. Keep the package's own non-Qt dependencies beside its executable. The runner checks version and deployment requirements before starting it. Revalidate the plugin when the host changes Qt major/minor versions.

A source build's wsbench has no Qt deployed next to it: to test such a plugin with it, add `--app-dir <an installed WinShun's folder>` to borrow that Qt (`--plugin`, `--launcher-sim` and `--mcp-host` all take it). Without it, wsbench's own folder is used.

### Queries, caching and stopping

A plugin process receives one launcher query per search: a keyword takes precedence, followed by the first matching regex in manifest order, then push. Zero-code commands do not occupy that process query slot. Overlapping triggers therefore cannot cancel the keyword list the user entered.

Both command `cache.seconds` and result `cache` reuse complete answers. A positive result value takes precedence, for at most one day. The command, trigger, raw input, filters, captures and result limit are part of the key. This is an in-memory LRU cache with a host-wide 2 MiB budget measured as serialized data. Settings, manifests, permissions, language changes, actions and refresh notifications clear it. Live lists with `rerun` are not cached.

Disabling, removing or withholding consent for a plugin stops queued queries, once processes and resident processes. Stale results cannot execute. Resident actions also use `timeoutMs`; a timeout fails once, forgets late replies and releases the resident slot. Once stdout is limited to 16 MiB in total, including many short lines. Keyword partial batches share a 500-item limit and continuous anonymous identities; duplicate explicit IDs keep the first item.

The `.data` ID suffix is reserved for data folders. Updates use a separate temporary backup and preserve neighboring plugins and existing data directories. If a legacy data folder contains another plugin's `plugin.json`, removing data stops with an explanation.

Nothing in a data folder goes into the settings backup except `.ini` files directly in it: settings a plugin keeps itself as `<id>.data\<name>.ini` are backed up and restored with the Plugins part (each file within the backup's size limit). Keep caches, indexes and files that identify this device under other names or in subfolders.

## The protocol

### Once

A process per query; stdin is closed.

In (environment): `WS_QUERY` (after the keyword), `WS_TEXT` (the whole input), `WS_COMMAND`, `WS_TRIGGER` (`keyword` / `regex` / `push`), `WS_KEYWORD`, `WS_MATCH` (regex groups, a JSON array), `WS_PLUGIN_DIR`, `WS_DATA_DIR` (the plugin's writable `<id>.data`), `WS_SETTINGS` (JSON), `WS_LOCALE` (`zh` / `zh_TW` / `en` / `ru`), `WS_THEME` (`light` / `dark`), `WS_VERSION`. For an action on a row without a declarative `open`, the process is started again with `WS_ACTION` (the action id) and `WS_ITEM` (the row as JSON); for a `files` trigger chosen on the menu `WS_TRIGGER` and `WS_ACTION` are `files` and `WS_FILES` is the paths as a JSON array (some 32,000 characters at most; with more, Win顺 asks for fewer).

The same locale codes apply to `initialize` and `appearance`. In Traditional Chinese, manifest labels accept `zh_TW` and fall back to `zh`; in Russian, bilingual manifest labels fall back to English, then Chinese.

Public GitHub downloads of the library index, plugin packages and upgrade recovery try two download mirrors before the origin. Invalid index content, wrong package size or SHA256 also trigger failover; cancellation stops further sources. The index format and permission prompts are unchanged. Local packages, custom services and credential-bearing URLs are not automatically forwarded to these mirrors. Since 0.77.0 packages also have a copy on CNB, tried first when the Windows region is mainland China and last elsewhere; the copy of the list and its signature is always tried last.

Enhanced OCR is installed on demand by the main app and shared with the capture plugin. The host provides `WS_COMPONENTS_DIR`, the current user or portable profile’s `components` folder; do not store private plugin data there. The `show_ocr_setup` app tool requires the existing `ui` permission and only opens the installation setting; it does not download automatically or grant plugins network access. Legacy and offline recognition files beside the app remain supported. With `{"row": "language"}`, `show_ocr_setup` opens the row for other languages (an older Win顺 ignores the argument and opens enhanced text recognition).

The formula recognition model (Pix2Text MFR 1.5, about 115 MB) is downloaded by the main app too, into `formula-mfr-1.5` under `WS_COMPONENTS_DIR`, with `.ready` written last. The `formula_model` app tool is for the screenshot plugin only (`winshun.capture`, `ui` permission): `action` is `status` (the default), `install` (enhanced OCR first when it is missing, then the model) or `cancel`, and the answer is the model's state then, `{installed, busy, progress, status, size}` (`status` is a message for the user about a failure or the progress, `size` the download size as text); while it downloads, the plugin asks again now and then. The plugin still never goes on the network.

The `win_shift_s` app tool (since 0.99.18) is for the screenshot plugin only (`winshun.capture`, `ui` permission) and takes `Win+Shift+S` over from Windows: `action` is `status` (the default), `take` or `give_back`, and the answer is `{state}`: `windows` (it is Windows'), `busy` (File Explorer is restarting: ask again in a moment), `waiting` (for File Explorer to restart, or the next sign-in), `taken` (free along with Win+S, which opens WinShun), `lent` (taken for the screenshot alone; WinShun passes `Win+S` on to Windows search) or `failed` (the registry could not be written). `take` and `give_back` restart File Explorer: only when the user presses a button. Let go of the key before `give_back`.

Out (stdout, UTF-8): one JSON object `{"items": [...], "rerun": seconds, "cache": seconds}`, a bare array (the items), or **plain text lines** (one row each; Enter copies). `rerun`: while the list is still shown (no new key, the window still up), the same query is asked again after that many seconds and its rows replace the old ones in place, the keyboard staying on its row (keep the rows' `id`s stable); 0.5–60 seconds resident, 1–60 once. For lists that change by themselves: progress, devices nearby (a resident plugin can also send `winshun/refresh` to be asked again at once, see below). For an action, `{"effects": [...]}`; nothing printed means hide. stderr goes to `plugins.log`. A non-zero exit code is a failure (shown in the footer).

### Resident

One process, JSON-RPC 2.0 lines on stdin / stdout, UTF-8. **Only protocol messages may go to stdout**; debug output goes to stderr.

Win顺 → plugin:

```
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"1","winshun":"0.7.0","pluginDir":"…","dataDir":"…","locale":"zh","theme":"dark","appearance":{…},"settings":{…}}}
← {"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"1","name":"…"}}
{"jsonrpc":"2.0","id":2,"method":"query","params":{"queryId":17,"command":"kill","trigger":"keyword","keyword":"kill","text":"note","raw":"kill note","limit":200}}
← (optional, any number) {"jsonrpc":"2.0","method":"query/partial","params":{"queryId":17,"items":[…],"replace":false}}
← {"jsonrpc":"2.0","id":2,"result":{"items":[…],"rerun":0,"cache":0}}
{"jsonrpc":"2.0","method":"cancel","params":{"queryId":17}}         (a newer key came; may be ignored, Win顺 drops by queryId)
{"jsonrpc":"2.0","id":3,"method":"action","params":{"command":"kill","action":"kill","item":{…as given…},"text":"note"}}
← {"jsonrpc":"2.0","id":3,"result":{"effects":[{"type":"notify","text":"Ended notepad"},{"type":"hide"}]}}
{"jsonrpc":"2.0","id":4,"method":"action","params":{"command":"send","action":"files","trigger":"files","files":["C:\\…\\a.jpg","D:\\Photos"],"item":{},"text":""}}   (a files trigger from the menu)
{"jsonrpc":"2.0","id":6,"method":"details","params":{"item":{…as given…},"text":"invoice"}}   (content details or the preview showing a row that is no file; see "Content details and preview" below)
← {"jsonrpc":"2.0","id":6,"result":{"text":"From: …\nSubject: …\n\n…"}}  or  {"result":{"file":"C:\\…\\<id>.data\\details\\mail.msg"}}
{"jsonrpc":"2.0","method":"settingsChanged","params":{"settings":{…}}}
{"jsonrpc":"2.0","id":5,"method":"shutdown"}  ← {"jsonrpc":"2.0","id":5,"result":{}} then exit
```

A `query` whose `params` carry `"source": "command"` came from an AI assistant or the `ws` command line, not the search box (since 0.31.0): leave out anything meant only for the user's eyes.

For resident plugins with the `ui` permission, an item’s JSON-RPC `action` request can include `params.launcherVisible`. It reports whether the search box was visible when the host sent the request. It stays `true` while the box slides out. A screenshot can skip waiting for dismissal when the value is explicitly `false`. Keep the usual wait if an older host omits the field.

Plugin → Win顺:

```
{"jsonrpc":"2.0","id":"p1","method":"winshun/tool","params":{"name":"search_files","arguments":{"query":"*.pdf","limit":20}}}
{"jsonrpc":"2.0","method":"winshun/log","params":{"level":"info","text":"…"}}        plugins.log and the developer log
{"jsonrpc":"2.0","method":"winshun/notify","params":{"text":"…"}}                   the footer
{"jsonrpc":"2.0","method":"winshun/notify","params":{"toast":true,"title":"…","text":"…","click":[{"type":"setQuery","text":"ls "}]}}   a system notification
{"jsonrpc":"2.0","method":"winshun/progress","params":{"queryId":17,"text":"Reading bookmarks…"}}   the "waiting…" line
{"jsonrpc":"2.0","method":"winshun/refresh","params":{}}   the list shown changed by itself: ask again now
{"jsonrpc":"2.0","method":"winshun/settings/update","params":{"settings":{"speed":3000,"wrap":true}}}   the plugin changed its own settings (since 0.30.0)
{"jsonrpc":"2.0","method":"winshun/status","params":{"text":"Building the index: 312 / 926 files","progress":0.34,"tone":"busy","actions":[{"id":"pause","title":"Pause"}]}}   progress on its card (since 0.46.0)
```

Since 0.99.33, `winshun/status` accepts an optional integer `badge` from 0 to 99. For example, Clipboard sync reports `{"text":"2 pending","badge":2}` to show two pending batches on its clipboard button. Zero or omission hides the count. Older hosts ignore this field.

`winshun/status` (since 0.46.0): while a plugin does something long in the background (building an index, syncing), this shows how it stands on its own card in **Settings → Plugins**, so the user need not type a keyword to see it. `text` is one line (200 characters at most; line breaks are folded into spaces); `progress` is a number from 0 to 1 that draws a progress bar under the line, and none when it is left out; `tone` is the colour of the dot before the line: `busy` (working; the dot pulses), `ok` (done), `idle` (stopped), `warn`, `error`; left out, it is `busy` with a progress bar and `ok` without one; `actions` are up to two buttons `{"id", "title"}` (`title` 16 characters at most), and a click on one reaches the plugin as one `action` with `params.action` the button's `id`, `params.trigger` `"status"`, an empty `command` and an `item` of `{}`; of the effects it answers with, `notify` is shown (a footer notice), and since 0.54.0 an `open` of an http or https address opens in the browser (a "Get a key" button taking the user to the service's key page, say; only when `initialize` gave `capabilities.statusLinks` true: an older Win顺 opens nothing, so a plugin can offer the button by it); since 0.57.0 an `open` of `winshun:settings/plugin/<another plugin id>` opens that plugin's card in the settings (Translate's Open Local models; `capabilities.statusCards`; its own id does nothing), and a `copy` puts its text on the clipboard (Local models' Copy API address; `capabilities.statusCopy`); the rest do nothing. Only a button that is showing can be clicked. Send it when the state changes, once a second at most while work goes on; an empty `text` takes the line away, and so does the process exiting. A tile shows only the line and the bar; the buttons are on the card when it is opened. An older Win顺 does not know the notification and ignores it. In the C++ SDK it is `status(text, progress, tone, actions)`, in Python `plugin.status(text, progress=None, tone=None, actions=None)`.

When `capabilities.statusChoiceAction` is true, a status report may also include one `choiceAction`, for example `{"key":"model","value":"qwen","id":"chat:qwen","title":"Start chat"}`. Its button appears beside the visible choice while the selected value matches. It uses the same `action` request with `trigger: "status"`. The ID (up to 32 characters) must differ from the status buttons' IDs. The title can contain up to 40 characters.

`winshun/refresh`: the list shown changed by itself (a request came, a transfer ended), so there is no need to wait out `rerun`: Win顺 asks the same query again now, at least 0.1 seconds after the last one, and several in a row get one more query (one that comes while a query is being answered, right after the answer). It only acts while the last answer asked for `rerun` and the list is still open, else it does nothing; older versions of Win顺 ignore it. Write the state the next query reads first, then send it. In the C++ SDK it is `refresh()`, in Python `plugin.refresh()`.

`winshun/settings/update` (since 0.30.0): when the plugin lets the user change one of its settings in the search box, this tells Win顺, and the card on the settings page and the settings file follow, so both show one value. C++ SDK plugins send it with `Plugin::updateSettings(Json values)`. Only settings declared in its own manifest, of type `text`, `number`, `bool` or `choice`, with a JSON value of the matching kind (a number for `number`, a boolean for `bool`, one of its options for `choice`); `password`, `folder`, `file` and `hotkey` cannot be set this way, and anything that does not fit is ignored. A `number` with a range (see Settings, since 0.33.0) is brought into it and onto the nearest step before it is saved. A value that really changed comes back as the usual `settingsChanged`; one that was the same already does nothing. An older Win顺 does not know the notification and ignores it, so the plugin still keeps the value itself.

A system notification (`toast`) needs the `notifications` permission; without it, it is a footer notice. One per plugin every 2 seconds at most, the newest of those waiting; the text is cut to 200 characters. With `silent` true (from 0.96.0) Windows' notification sound is left out, for a plugin that has sounded it itself. Win顺 always puts the plugin's name before the title, which the plugin cannot leave out, so it never passes for one of Win顺's own: "LAN transfer: …" for one that came with Win顺, and `Plugin “<name>”: …` for one you put in, whatever it calls itself; its id when the name shows nothing (only spaces, fillers and the like). The name is 24 characters at most, 63 with the title; with no text, the title is the text too. Characters that do not show (controls, those that turn the direction of the words, zero width ones, fillers) are taken out. `click` holds the effects of a click on it, of three kinds only and one of each; the rest (web links, `notify`, `hide`, `keep`, `replace`) are dropped, with a line in the log: `setQuery` only with this plugin's own keyword (it opens the search box first); `open` only of a file or folder whose path starts with a drive letter (`C:\…`, no arguments or working folder; never a web link or a path such as `\\server\share`, though a network drive mapped to a letter opens), held to the processes permission as ever; `reveal {path}` (also a drive letter's path only) opens the item's folder in the file manager with it selected: it only selects, starts no program and needs no processes permission, and when the file is gone its folder opens. Of `open` and `reveal` only the first is done: for older versions of Win顺, which do not know `reveal`, send `[{"type":"reveal","path":file}, {"type":"open","path":folder}]`; they drop the `reveal` and open the folder; `copy` with the `clipboard:write` permission. While a notification of Win顺's own is up, a plugin's waits until it goes (usually 6 seconds, 8 at most; one still waiting after 60 seconds is dropped); a click on a notification only does what that one said, and a click right after another plugin's replaced it does nothing. Notifications stay in the Action Center: **keep file names, messages and other private words out of them**.

The C++ SDK's `initialized()` runs once, after `initialize` was answered: an `eager` plugin starts its work there (listening, scanning) instead of at the first query. `shuttingDown()` runs before `shutdown` is answered: Win顺 ends the process as soon as it has the answer, so half-written files are deleted and peers told there, quickly (Win顺 waits about 2 seconds at most).

`winshun/tool` takes the same names and arguments as Win顺's MCP tools: `search_files`, `search_content`, `recent_files`, `list_folder`, `get_file_info`, `open_item`, `show_in_folder`, `clipboard_history`, `clipboard_get`, `read_file_text`, `index_status`, and, for plugins only, `list_documents` (the files whose text the content index holds, a page at a time, each with a `stamp` that changes when the file does) and `list_files` (after 0.46.0: every file of some extensions in the name index, `{"extensions": ["zip", "7z"], "folders": […], "include_system": false, "cursor": 0, "limit": 1000}`; each item is a `path` with the `size` and `modified` (seconds since 1970) the index holds, and `next_cursor` comes while there are more, to pass back as `cursor`; local drives only, system and program folders left out unless asked; `search_files` finds by name, 200 at most: this is for a plugin that lists them all to keep an index of its own); gated by the manifest's permissions (`winshun:search`, `winshun:open`, `clipboard:read`; `winshun:search` for `list_files` too, `winshun:content` for `read_file_text` and `list_documents`; `index_status` always). The result is the MCP `structuredContent`.

Timeouts: one timer per query (`timeoutMs`); a late answer is dropped. A resident plugin that misses three in a row is restarted with backoff (1 → 5 → 30 s); three crashes in five minutes turn it off, with the reason on its card. After `idleExitSec` it gets `shutdown` (not while a window of its is on screen). At most 200 rows per answer, 16 MB per line.

### Host-rendered native UI (zero UI SDK, `hostUi`)

Resident plugins that need a settings window, utility window, or split-pane inspector **do not need to ship Qt, Electron, Tkinter, or any GUI SDK**. Declare the existing `ui` permission and, when `initialize.capabilities.hostUi` is `true`, call `ui_open` / `ui_update` / `ui_close` through `winshun/tool`. `WinShun.exe` renders the declarative tree directly with its native QML controls, all 4 themes (`fluent` / `brand` / `tactile` / `liquid`), light/dark mode, corner style, UI scaling, Mica/Acrylic frame, font, and Phosphor icons, while the plugin stays out-of-process in any language (Python, PowerShell, Node, C++, Go, Rust).

In **Settings → Plugins → Developer → New plugin…**, choose the **Python UI** (`python-ui`) template for a runnable example.

- **27 allowlisted components**:
  - Layout: `column`, `row`, `card`, `section`, `split`, `tabs`, `spacer`, `divider`
  - Display: `text`, `code`, `badge`, `banner`, `progress`, `kv`, `image`, `empty`
  - Interactive: `button`, `input`, `textarea`, `toggle`, `checkbox`, `choice`, `slider`, `file`, `folder`, `settingRow`, `list`
- **Insert at the caret**. Give a button `"insertInto": "format", "insertText": "{date}"` to insert text into the editable single-line input named `format` in the same window. Replaces the selection and sends a `change` event. Password, hidden, disabled and read-only fields are excluded.
- **Local button actions**: `copy`, `copyFrom` (copies the live value/text of a named node), `openUrl` (`http`/`https`/`mailto`), and `close: true` run in the host without a round trip (and still notify `click` if `id` is set).
- **In-place updates**: Use `ui_update` with `patch` (per-node property updates by `id`) or `values` to update controls without rebuilding the tree or losing scroll/focus.
- **Keyboard navigation**: `tabFocus: false` skips a button, input, textarea, or checkbox in the Tab order. `tabMovesFocus: true` on a textarea makes Tab and Shift+Tab move focus instead of inserting a tab.
- **Title bar gestures**: In `ui_open`, `titleBarDoubleClickAction` can name a declared `titleBarActions` ID. Double-clicking the draggable caption emits the same `chromeAction` event and replaces the system maximize gesture. `closeOnTitleBarMiddleClick: true` enables middle-click to close in the draggable caption. These gestures leave caption buttons alone.
- A window with `collapsible: true` can receive `collapsed` on open and update. The title bar stays visible (48–96 logical pixels via `collapsedHeight`). Expanding restores the previous size and editor values. Provide an expand action in the title bar.
- Declare up to four `titleBarActions` with unique `id`, `icon` (Phosphor) or `text`, and optional `tooltip`. The host shows icons when supplied and reserves room for caption controls. A narrow window may grow to fit.
- `alwaysOnTop` requests pinning. A recent user action is required to pin or raise the window. Click the pin to unpin it. Opt into Ctrl+T to toggle with `toggleTopmostOnCtrlT`, or Ctrl+D to close with `closeOnCtrlD`. Both default to off.
- `shortcuts` accepts up to 12 window-local bindings, for example `[{"id":"save","sequence":"Ctrl+S"}]`. Use a single Ctrl or Alt combination or F1–F12. IDs and normalized bindings must be unique. Tab, Esc, Alt+F4 and enabled host bindings are reserved.
- **Events (`ui/event`)**: Delivered as JSON-RPC notifications with `{windowId, type, id, value, values, ...}` (`click`, `change`, `submit`, `select`, `activate`, `itemAction`, `tab`, `chromeAction`, `shortcut`, `close`), where `values` snapshots all named controls.
- **Safety & lifecycle**: Title bars always show a non-removable plugin attribution badge; caps enforce ≤ 4 windows per plugin (16 global), depth ≤ 12, nodes ≤ 500, list items ≤ 2000; `image` only allows regular non-symlink raster files inside `pluginDir`/`dataDir` (≤ 8 MiB) or validated base64 raster data URLs (≤ 512 KiB, no SVG/UNC/http); foreground activation requires a recent user trigger; open windows protect the plugin from idle exit, eviction, and silent background updates, and close automatically when the plugin is disabled, exits, or crashes.

### Resident plugins with windows of their own (#138)

The screenshot plugin, `winshun.capture`, is one: it opens its own windows and registers its own shortcuts, and Win顺 hands it a few things. All of these need a resident plugin (`runtime.mode` `resident`) with the `ui` permission, or the manifest does not pass.

```
{"jsonrpc":"2.0","method":"appearance","params":{"locale":"en","theme":"dark","themeSetting":"system","corners":"round","uiStyle":"brand","uiSize":"standard","transparency":"on","renderer":"d3d11","nativeLook":{"style":"brand","dark":true,"rounded":true,"menuRadius":10,"background":"#ff1d1d20","text":"#fff2f2f5","accentFill":"#ffa8402c","…":"…"}}}
{"jsonrpc":"2.0","id":6,"method":"trayMenu","params":{}}
← {"jsonrpc":"2.0","id":6,"result":{"items":[{"id":"capture","title":"Take a screenshot\tCtrl+Alt+A"},{"title":"Delayed","children":[{"id":"delay3","title":"3 seconds","checked":true}]},{},{"id":"closePins","title":"Close all pins","enabled":false}]}}
{"jsonrpc":"2.0","method":"menu","params":{"id":"capture"}}
{"jsonrpc":"2.0","id":7,"method":"picture","params":{"action":"pin","file":"C:\\…\\123.png","clipId":123,"project":"C:\\…\\123.wsedit","screenshot":true}}
{"jsonrpc":"2.0","id":8,"method":"showSettings","params":{}}
plugin → {"jsonrpc":"2.0","method":"winshun/hotkeys","params":{"keys":["Win+Shift+S","Ctrl+Alt+A"]}}
```

- **Look**: `appearance` in `initialize`, and the `appearance` notification after it, are Win顺's interface language and Appearance settings (theme setting, corners, interface size, transparency, renderer), for the plugin's windows to look like Win顺's. Sent when they change, to plugins with the `ui` permission only. The notification also has `theme`, the theme in use (`light` / `dark`): with the theme set to follow the system it comes when Windows turns dark or light, though the settings stay the same. `winshun.h` then has the new ones in `locale()`, `theme()` and `appearance()` and calls `appearanceChanged()`; `winshun.py` has them in `plugin.appearance`, `plugin.theme` and `plugin.locale` and calls `on_appearance(appearance, plugin)`.
  - `uiStyle` is the interface style (`fluent` / `brand` / `tactile` / `liquid`). Also sent: `uiFont` (the user's chosen font, empty for the bundled one), `resolvedUiFont` (the family in use), `glassTransparency` and `glassClarity` (0–100, default 50; the `liquid` style's background transparency and reading-surface opacity). `nativeLook` is that style's colours and corners, worked out, for plugins that draw their windows without Win顺's QML (as the break reminder does). An older Win顺 sends none, nor may Win顺 in the moment it starts, before its windows are made: draw as before then. Colours are `#AARRGGBB` strings; radii are logical pixels, with the corners setting applied (all 0 when square); `rounded` is that setting itself, for pill shapes a plugin works out (half the height), which go square too; `dark` is the theme the colours are for. Fields: `style` `dark` `rounded`; radii `cardRadius` `controlRadius` `largeControlRadius` `smallControlRadius` `menuRadius` `menuItemRadius` `menuPadding`; colours `background` `layer` `page` `windowEdge` `divider` `text` `subtext` `faint` `hover` `pressed` `tagFill` `control` `controlHover` `controlBorder` `inputFocused` `menuBackground` `menuHover` `menuEdge` `accent` (text, icons, lines) `accentFill` (under white words) `accentLine` `accentText` (words on a coloured fill) `textSelection` `caret` (the style's caret colour, transparent where it has none) `danger` `dangerFill`. With transparency on, `layer`, `hover` and others may be translucent: lay them on `background` before drawing on an opaque surface. Fields may be added; ignore the ones you do not know.
  - `hoverTips` (Appearance › hover tips) and `rememberWindowSize` (Appearance › remember window sizes) are booleans, `true` when an older Win顺 sends none. With `rememberWindowSize` false, open your windows at their default size, save no size and delete a saved one.
- **Tray submenu** (`trayMenu`): as the right button goes down on the tray icon, Win顺 sends `trayMenu`, and the menu opens as it comes up, so answer at once (a few milliseconds); a late answer is used the next time. The submenu is under the clipboard's entries, titled by the manifest's `trayMenu`. Each of `items` is `{id, title, checked, enabled, children}`, `{}` a line, two levels at most; what follows a `\t` in `title` is shown on the right (a shortcut); no items, no submenu. The entry chosen comes as the `menu` notification with its `id`. In `winshun.py` these are `on_tray_menu(plugin)` (returns the items, reading only what is in memory) and `on_menu(id, plugin)`. In the C++ SDK, override `trayMenu()` and `menu(const std::string& id)` as in [Desktop Boxes](../src/deskbox-plugin/main.cpp).
- **Pictures** (`pictures`): Pin to screen (`pin`) or Edit (`edit`) chosen on a picture of the clipboard history (one the history keeps, or picture files copied as files, say in WeChat, QQ or File Explorer) or a picture file among the results is sent as `picture`. `file` is the picture; for a picture the history keeps there is also `clipId`, `project` when it has an annotation project, and `screenshot` when it is a screenshot. An `edit` without `clipId` is a picture file: open it as a new picture and leave the file as it is. Several pinned at once (picture files copied together, picked entries) come as one `pin` each, in order, with `slot` 1, 2, … from the second on; set each a little off the one before. Read these files; never change or delete them. When several plugins claim the same verb, the first one turned on gets it. A plugin that claims `pin` also gets `picture` with `action` `hang` (0.75.0, Hang on clothesline (WinShun) on a picture in File Explorer; only `file`): hang the picture on your own clothesline and answer with `"hung": true`; without it WinShun asks the user to update the plugin. `hang` is not written in `pictures`. A plugin that claims `pin` also gets action `pinText` (0.38.0, copied words to pin; only `text`): answer `"pinned": true`, else Win顺 asks the user to update the plugin. A plugin that claims `edit` also gets `picture` with action `editFor` (0.76.0, another plugin called `picture_edit`): `file` and an optional `project` are that plugin's files (read only), `session` names the edit. Answer `{"editing": true}` (without it Win顺 tells the caller the screenshot plugin needs updating), and when finished call `picture_edit_done` with `{session, file, project}` (`file` is raw pixels as `clipboard_add_image` takes them; both in your data folder, read and deleted by Win顺); closed without finishing: send `session` alone.
- **Settings window** (`settingsWindow`): the card's Settings button sends `showSettings`; if the plugin is not running, Win顺 starts it and sends the request after initialization. A plugin that exited is started again too. A C++ SDK plugin overrides the protected `showSettings()` hook to open its own window; a Python SDK plugin passes `serve()` an `on_show_settings(plugin)` that opens it on a thread of its own. The SDK answers the request with an empty result without waiting for the window to be created.
- **Foreground**: `menu`, `picture` and `showSettings` are what the user just chose, and Win顺 lets the plugin bring its window to the front (`AllowSetForegroundWindow`) before sending them; so it does before an `action` (Enter or a click on a result). A resident plugin's process is started when its keyword is first typed, with the search box in front: **let no window take the foreground as the process starts, a hidden one included**, or the box closes as if the user had clicked elsewhere. Tk activates the first window it makes, a withdrawn one too: a Python + Tk plugin wraps making its window in `LockSetForegroundWindow(1)` … `LockSetForegroundWindow(2)` (`try/finally`) and shows it when the `action` comes. Win顺 waits the plugin's `timeoutMs` for an answer to what it asks, then takes it as failed. A `_run` from an AI or the command line does not count: do not take the foreground for it.
- **Shortcuts** (`winshun/hotkeys`): the shortcuts the plugin registers itself (`RegisterHotKey`), all of them each time they change (`[]`: none). Win顺 leaves those to it: Win+Shift+S while it holds Win+S, the clipboard's Ctrl/Alt+digits. The process ending counts as `[]`. Win顺 may still hold one as the plugin starts, so report the ones that failed too and register again a moment (300 ms) later.
  - A plugin that keeps a command's shortcut in its own settings (the screenshot plugin's Start capture) adds `commands`: `{"command id": "the keys now"}`, an empty string when none is set. The plugin's card then shows that one and opens the plugin's settings window (`showSettings`) on a click instead of recording another; the same keys recorded on the card before are dropped, other keys keep working. Send it again when they change. An older Win顺 ignores `commands`.

And tools for plugins, not for AI (called with `winshun/tool` as the others, held to the permissions):

When `initialize.capabilities.hostHotkeys` is true, a resident plugin with `ui` permission can report its reserved keys with `winshun/hotkeys`, then call `register_hotkeys` with all its `keys` (up to 32; `[]` releases them). The response is `{errors: {shortcut: WindowsErrorCode}}`, omitting successful keys; an unsupported key is 87 (`ERROR_INVALID_PARAMETER`) and the other keys still register. When it is Win顺 itself that holds a key, the response also has `reasons: {shortcut: sentence}` (which feature has it, in Win顺's language), for a plugin that shows its own errors; an older Win顺 sends none. A press arrives as `hotkey` with `key`, with foreground activation allowed. Optional `pressedAtMs` (trigger message time, second release for a double tap) and `sentAtMs` (start of host dispatch) use Windows `GetTickCount64()` milliseconds. Use them only for diagnostics. Handle the notification normally if they are absent and leave unknown durations unset. Release while recording a shortcut and register again afterwards; the host cleans up on disable, exit and crash. Older hosts retain the plugin's own registration path. Registration uses the host's existing integrity level while the plugin keeps its normal rights. An ordinary host still cannot override a higher-integrity foreground application with an unmodified function key. The C++ SDK does both steps with `Plugin::registerHotkeys(keys)` (since 0.46.0; report first, then register; it returns the keys that could not be had, each with its Windows error code, and every key when the host does not hold shortcuts for plugins), calls `hotkey(key)` on a press, and `capabilities()` is the table `initialize` gave. The Python SDK has `plugin.register_hotkeys(keys)` (the same two steps and answer, from any thread), `on_hotkey(key, plugin)` and `plugin.capabilities`.

| Tool | Permission | Arguments | What it does |
|---|---|---|---|
| `ui_open` | `ui` | `id` (default `"main"`), `title`, `body`, optional `subtitle`, `icon`, `width`, `height`, `minWidth`, `minHeight`, `resizable`, `scrollable`, `padding`, `closeOnEscape`, `closeOnCtrlD`, `collapsible`, `collapsed`, `collapsedHeight`, `alwaysOnTop`, `toggleTopmostOnCtrlT`, `titleBarActions`, `titleBarDoubleClickAction`, `closeOnTitleBarMiddleClick`, `shortcuts`, `toolbar`, `footer`, `focus` | opens or replaces a host-rendered WinShun native UI window (see "Host-rendered native UI"), returns `{windowId, open}`. Collapsible windows use `ui_update` with `collapsed` to toggle; title bar actions emit `chromeAction` events. `shortcuts` is an array of `{id, sequence}` and emits a `shortcut` event when activated. |
| `ui_update` | `ui` | `id` (default `"main"`), optional `patch`, `values`, `title`, `subtitle`, `icon`, `collapsed`, `alwaysOnTop`, `scrollable`, `toolbar`, `body`, `footer`, `notice`, `focus`, `activate` | updates an open host-rendered window; `patch` and `values` apply in place without rebuilding the tree; routine content updates preserve window size, while collapse/expand restores the expanded size |
| `ui_close` | `ui` | `id` (default `"main"`) or `all: true` | closes one or all host-rendered windows of this plugin, returns `{closed}` |
| `register_hotkeys` | `ui` | `keys` | replaces this plugin's global shortcuts, accepting recorder-supported shortcuts and PrintScreen; returns per-key registration errors |
| `picture_edit` | `ui` | `file`; `project`, `result`, `resultProject` (optional) | Since 0.76.0 (`capabilities.pictureEdit`). Opens a picture from the plugin's data folder in Win顺's annotation editor (needs the screenshot plugin 1.1.66 or later, turned on); `project` is its `.wsedit` to go on from. Both are only read. Answers `{session}` at once. On Done (`Enter`, `Ctrl+S`) the picture is written to `result` (`.png` / `.jpg` / `.jpeg` / `.bmp`; default `file`, required when `file` is another format) and the project to `resultProject` (default `project`), then the `pictureEdited` notification comes: `{session, saved: true, file, project, width, height}`; closed without Done: `{session, saved: false}`; if the result cannot be written: `{session, saved: false, error}` (`project` is absent when it was not written). All paths must be in the plugin's data folder; nothing touches the clipboard or its history; one picture is edited at a time. SDKs: `plugin.edit_picture(...)` with `on_picture_edited`; `editPicture(spec)` with `pictureEdited(result)`; `-OnPictureEdited` |
| `clipboard_add_image` | `clipboard:write` | `file`, `project` (optional), `copy` (default true), `screenshot`, `origin` (optional), `words` (optional), `quiet` (optional, from 0.96.0: the plugin has sounded this copy itself, so no copy sound) | puts a picture in the plugin's data folder (and its annotation project) into the clipboard history; with `copy` false it is recorded but not put on the clipboard. Win顺 deletes both files once read. Answers `{kept}`: false while the clipboard history is off or paused; for `screenshot: true`, governed independently by `[Clipboard] Screenshots` (`all` / `copied` / `off`), and otherwise by `[Clipboard] Images`. `words` is the text in the picture when the plugin has already read it with Win顺's own text recognition component (at most 1,000,000 characters; an empty string means read, no text found): given, it is kept as the picture's words and Win顺 does not read the picture again; left out, Win顺 reads it as any picture |
| `clipboard_copy` | `clipboard:write` | `text`; `formula`, `look` (optional) | text onto the clipboard (at most a million characters), into the history as any copy. `formula` (`latex`, `markdown`, `word` = MathML, or `typst`; since 0.56.0) marks the text as a formula and `look`, a base64 PNG of it drawn at 3x, is what the history shows; answers `{"formula": true}` |
| `clipboard_copy_entry` | `clipboard:write` | `id` | an entry of the clipboard history onto the clipboard again, moved to the top |
| `show_launcher` | `ui` | `text`, or `toggle: true` | opens the search box with this text. `toggle: true` (since 0.74.0) uses no text and shows or hides the search box as the tray icon does: opened where it usually is when it is not up, hidden when it is up and in front; an earlier version does not know the argument and only opens it |
| `web_search` | `winshun:open` | `text` | searches the web for this text with Win顺's default web search; text that is an address is opened instead (0.98.0, #742) |
| `translate_text` | `ui` | `text` (and `dictionary: true`), or `setup: true` | translates the text with a translate plugin (line breaks kept, up to 4,000 characters) and hands the result back for the calling plugin to show: `state` is `ok` (the translation in `text`), `service` (no service set up yet, or a key the service refused; `message` is the title of its `setup` row, saying what to set), `plugin` (no translate plugin installed; `off: true` too when one is installed but off) or `failed` (why in `message`). Every plugin whose manifest declares `translate` is one (since 0.32.0), the official Translate first; one not set up or failing hands over to the next, and when none can, the first one's answer comes back. `dictionary: true`: once the text is translated (`state` `ok`), the `wordLookup` command of the plugin that translated it is asked as well, and when the dictionary has the text the answer carries `dictionary`: a few lines of text (the word and its reading first, then the meanings; at most 6 lines of 110 characters) for a bubble to show (the gestures' selection translation); it waits at most 1.5 seconds, and with none, no dictionary installed or a slow one the key is left out and the translation stands. From 0.97.0. `setup: true` translates nothing and opens the first translate plugin's card in the settings (the official Translate's entry in the plugin library when none is installed). Since 0.30.0 |
| `open_url` | `winshun:open` | `url` | opens an `http`, `https` or `mailto` link in the default browser (or mail program) with the user's normal rights; `open_item` opens files and folders only. Since 0.21.0 |
| `backup_export` | `winshun:backup` | `file`, `unless` (optional) | makes a backup of the present settings (as Export backup does, without this computer's backup and index locations) and writes it to `file` (in the plugin's data folder). Answers `{hash, when, written}`: `hash` depends on the contents alone (what a plugin only remembers, such as the last tool used or a window's size, does not count, from 0.96.0); when it equals `unless` nothing is written and `written` is false. Since 0.26.0. Since 0.54.0, when the user has set a backup password, the backup also holds plugin passwords and keys encrypted with it (AES-256-GCM) |
| `backup_restore` | `winshun:backup` | `file` | hands `file` (a backup in the plugin's data folder) to Win顺: it is checked, then Settings › General › Backup opens, where the user picks what to restore and presses Restore and restart (the present settings are saved to `backups` first). `{pending: true}` means Win顺 has kept its own copy, so `file` may be deleted; cancelling sends nothing. A failed check, or another backup under way, is an error. Since 0.54.0; 0.26.0–0.53.0 restored and restarted at once, so ask the user first there or set `"minWinShun": "0.54.0"` |
| `run_line` | `processes` | `line`, `query` (optional), `hidden` (optional), `admin` (optional) | runs a line as the Run box (Win+R) does, with the user's normal rights, in the user's home folder: a program with windows, a document, a folder, a `shell:` location or an address is opened; a console program, a batch file and whatever only a command prompt reads runs in a prompt that stays open, a `.ps1` in PowerShell. `hidden`: those run with no window and end when done. `admin`: as administrator (Windows asks first). `{query}` in the line becomes `query`, as one argument (spaces and quotes handled, as in custom commands); when the line goes to cmd.exe and `query` holds `& \| < > ^ % !`, a quote or a line break, nothing runs. Answers `{state}`: `ok`, `failed`, or `words` (not run for that reason). Run only what the user set up. Since 0.85.0 |
| `screenshot` | `winshun:open` | `item` | starts a function of the screenshot plugin, as Enter on its row in the `cap` list does: `item` is that row's id, such as `start` (take a screenshot), `last` (pin a picture) or `ocr` (read text on screen). Answers `{state}`: `ok`; `missing` (the plugin is not installed; its entry in the plugin library has been opened); `off` (installed but off; its card has been opened). Since 0.85.0 |
| `power` | `system:power` | `action` | has Win顺 shut the computer down, restart it, put it to sleep or hibernate it: `action` is one of `shutdown`, `restart`, `sleep`, `hibernate`, anything else is an error. A plugin's token has no shutdown privilege, so Win顺 does it, and forces nothing: a program with unsaved work can still hold a shutdown or restart up, and the user decides at Windows' prompt. Shutdown and restart answer `{ok: true}` once Windows has taken the request, otherwise an error with Windows' own message; hibernate with hibernation off is the error "这台电脑没开休眠" (hibernation is off on this computer). Sleep and hibernate only return when the computer has woken up, which Win顺 does not wait for: a request that fails at once is an error, otherwise the answer is `{ok: true}` and the computer goes down right after. Call it only when the user asked for it. Since 0.41.0 |
| `selected_text` | `selection:read` | `window` (optional), `copy` (optional) | the words selected in the window in front, read by Win顺 through UI Automation, through the clipboard only with `copy`: answers `{text, readable}`, `text` at most 4000 characters, empty when nothing (or only blanks) is selected. `window` is the handle (a number) of the top-level window the plugin means; when another one is in front, nothing is selected. Windows of Chromium programs (browsers, VS Code, Electron) and Firefox are not asked (asked, they turn their whole accessibility on and stay slower, and VS Code goes into its screen reader mode): `readable: false`, as for windows run as administrator and programs that do not answer within 400 ms. Since 0.41.0. `copy: true` (since 0.42.0; older versions ignore it), only when the user just asked for something to be done with the selection (a shortcut pressed, a mouse gesture let go), never while a gesture is still being drawn: whenever UI Automation yields no text (those windows, custom controls, or chat apps like QQ where focus stays on the edit box while a message is selected), Win顺 waits for the shortcut's keys to be let go (1 second at most), keeps what is on the clipboard, presses Ctrl+C in the window in front (skipping Ctrl+C in terminal windows so it never sends SIGINT, and using Ctrl+Insert for mintty/PuTTY), reads the text that came within 600 ms and puts what it kept back at once. Its own clipboard history records none of it; Windows' (Win+V) keeps the copied words, not what is put back. A clipboard holding more than 64 MB is left alone (`readable: false`) |
| `replace_selection` | `selection:write` | `text` (8,000 characters at most), `was` (optional) | pastes `text` over the words selected in the window in front and answers `{replaced}`. It goes through the clipboard, which gets back what it held; neither Win顺's clipboard history nor Windows' keeps it. Where nothing can be written (a web page's text, a terminal, an administrator's window) `replaced` is false and the clipboard is back as it was: show the result yourself. `was` is what `selected_text` just gave: browsers fetch the pasted text whether or not they can write it, so Win顺 presses Ctrl+C again to see whether the old words are still selected; without it the answer can be a wrong true there. Only for when the user has just asked for the selection to be changed. Since 0.99.18 |

### Item fields

```json
{
  "id": "pid-1234",                  // stable: in-place updates, the target of actions, what the AI's _run tool names
  "title": "notepad.exe",            // required
  "subtitle": "PID 1234 · 38 MB",
  "partOfSpeech": "n.",              // optional: a dedicated part-of-speech column in result rows
  "presentation": "definition",       // optional: word | heading | definition | example for dictionary entries
  "subtitleAway": "Press ↑ to pick it, then Enter ends it",   // optional: the second line while the keyboard is on another row (shown from its start, its end cut if it does not fit); on the row, `subtitle` again. For a row that came in above the keyboard by itself (a request while the list is open): how to get there. Not shown to the AI. PowerShell's New-WinShunItem calls it -AwaySubtitle (so -Sub… is still -Subtitle); C++: withSubtitleAway
  "icon": "file:C:\\Windows\\notepad.exe",   // see "Icons"
  "score": 80,                       // 0–100; the apps' scale when pushed into 全部; 50 when absent
  "match": "notepad 记事本",          // zero-code items filter on it
  "autocomplete": "kill notepad",    // Tab puts it in the box
  "open": {"path": "C:\\…", "args": "…", "cwd": "…"} or {"url": "https://…"},   // declarative default action: Win顺 opens it (normal rights), no round trip; the url "winshun:settings" opens Win顺's settings at this plugin's card (for a "no API key yet" row), and "winshun:settings/plugin/<another plugin's id>" at that plugin's card, or at it in the plugin library when it is not installed (since 0.49.0; send it only when `capabilities.settingsLinks` is true). "winshun:plugin/<another plugin's id>/<its command id>/<that row's id>" has that plugin do it, as Enter on its own row would (Translate's Translate a screen region under `tr` is the screenshot plugin's `winshun.capture/capture/translate`); with that plugin not installed or turned off, its card or its entry in the plugin library opens instead (send it only when `capabilities.commandLinks` is true).
  "copy": "1234",                    // Ctrl+C; else the title. A row whose `open` is a plain file (no args, cwd or details) acts as that file: Ctrl+C copies the file, Ctrl+Shift+C its path, it can be dragged out; `copy`, if different from the path, is under Copy text on its menu (#448)
  "secret": true,                    // optional: good for one use, not to be kept (a sign-in code): what is copied from the row stays out of Win顺's and Windows' clipboard histories and off other devices. From 0.99.17; older Win顺 ignores it and copies as usual
  "preview": {"text": "…"},          // the hover tip
  "actions": [{"id": "kill", "title": "Kill", "key": "Enter"}],   // overrides the command's
  "valid": true,                     // false: Enter does nothing (a message row)
  "details": true,                   // a row that is no file: content details and the preview ask the plugin with `details` (resident plugins only; see "Content details and preview")
  "favorite": true,                  // can be added to the favorites (see "Plugin functions as favorites"); needs an id that stays the same
  "search": {"query": "ext:pdf invoice", "scope": "files"},   // default action: Enter searches this (or a plain string; scope: all | files | folders | content); no action is sent
  "setQuery": "kill ",               // default action: Enter puts this text in the search box; no action is sent
  "data": {"pid": 1234}              // opaque; comes back with the action; never shown to the AI
}
```

### Plugin functions as favorites

The user right-clicks a result row and picks "Add to favorites". The row then shows up with the apps and folders in the favorites: the favorite rows or icons in the empty launcher, its keyword, and the folder menu (double-click blank space in Explorer). Clicking it is Enter on the row. No new window, no new hotkey.

- **Which rows can be kept**: an item with `"favorite": true`, an `id` that stays the same, and `valid` not false. Only for rows that do the same thing every time ("Translate a screen region", "Short break now", "Take every window off the top"). Rows that change with the input (a translation, a process, a window) should not carry it.
- **What WinShun keeps**: the item as it came, with its icon and what Enter does (`open`, `search`, `setQuery`). Words that go stale (`subtitle`, `score`, dates, sizes) are not kept. It also keeps the id of the action Enter ran then (the first action; `default` when there are none). The user may rename it and give it a keyword.
- **When chosen**: no query first. WinShun sends `action` with the kept action id, the kept `item` and an empty `text`. Act on `item.id` (and `data`). A plugin that is not running is started first. Rows with `open`, `search` or `setQuery` are still done by WinShun itself, without asking the plugin.
- **How it shows**: the kept icon, the plugin's name as the second line. When the plugin is off or uninstalled, or its new version no longer has the command, the favorite is dimmed. Choosing it says why; right-click removes it.
- **Commands too**: the "tr — Translate" row shown while a keyword is typed can always be kept; the plugin writes nothing for it. Choosing it opens the search box with the command's current keyword typed.
- **From the folder menu**: the search box is not on screen, so `notify` effects and failures show as a system notification titled with the plugin's name.
- SDK: C++ `Item::favoritable()`, Python `item(..., favorite=True)`, PowerShell `New-WinShunItem -Favorite`.
- Compatibility: older WinShun does not know `favorite` and shows the row as before, without "Add to favorites". Plugin favorites need WinShun 0.55.0. A favorites.json holding them is written as version 5, which older WinShun opens read-only instead of dropping them.

Effects (an action's answer, in order): `hide` (default), `keep`, `setQuery {text}`, `notify {text}`, `copy {text, secret}` (`secret` as an item's, from 0.99.17), `open {path, args, cwd | url}` (the same as an item's `open`, and held to the processes permission the same way; `url` takes `winshun:settings` too), `replace {items}` (a second-level list), `reveal {path}` (the file or folder selected in the file manager; a drive letter's path only; new in this version, older ones skip it).

In `setQuery` text, write the keyword your manifest declares (`dictol apple`): where the user has renamed that command's keyword, WinShun puts theirs in (on a row's `setQuery`, in an action's effects, a notification's click and a status button alike; from 0.96.0, older versions use the text as written).

### Long text results (#117)

A row whose title is the payload (a translation, a calculation: no `open`, `search` or `setQuery`, a `copy` given, `valid` not false) that is too long for its one line makes a text area appear under the list, showing the current row's full text wrapped (about 6 lines, then it scrolls inside). The area is as tall as the longest such text among the current results needs, so the window does not change height as the selection moves, only when the results change; it grows within the screen's work area. On any other row (say one that opens a URL) the area is empty. The text can be selected with the mouse, and Ctrl+C copies the selection. A row that opens something keeps its elided title: there the title is only a name. No new field: row heights, number badges and keyboard behaviour stay as they are, and Enter/Ctrl+C still use `copy`.

### Search-panel metadata and filters (#88)

Items may include `modified` and `created` (ISO 8601 with a time zone, or Unix seconds) and `size` (a nonnegative integer in bytes; zero means an empty file). Missing or invalid values stay blank. Older items without metadata remain visible. Unknown dates and sizes sort last in either direction. Type comes from the title's extension, Folder from the parent of `open.path`, and Source from the plugin's name.

Resident queries receive `params.filters`; once queries receive JSON in `WS_FILTERS`. All three SDKs expose `q.filters`:

```json
{"modifiedFrom":"2026-01-01T00:00:00Z","modifiedTo":"2027-01-01T00:00:00Z",
 "minSize":1048576,"maxSize":null,"kinds":["documents"],"extensions":["pdf","docx"],"folder":"C:\\Docs"}
```

The date interval includes its lower bound and excludes its upper bound. Both size bounds are inclusive. Null bounds, empty arrays and an empty folder mean no restriction. Ordinary searches may also include content and exclusion settings; ignore unknown keys. Plugins can apply these conditions to their data source. WinShun also filters known returned metadata, extensions and local open paths. Output metadata with Python `item(..., modified=..., created=..., size=...)`, PowerShell `New-WinShunItem -Modified ... -Created ... -Size ...`, or C++ `withModified / withCreated / withSize`.

`kinds` may contain several categories, such as `["pictures","videos"]`. `extensions` is their combined extension list. Categories use OR, while date, size and folder conditions still apply together. Plugins should read the entire array. A category whose extensions the user set to `*` sends an empty `extensions` array.

### Content-search providers

Declare `"contentSearch": true` on a command; a `keyword` may coexist. A host built with this capability sends `query` with `trigger: "content"` only in Content or content-enabled All. File/folder searches and exclusive keyword lists do not dispatch providers. `text` contains the content query. Keyword queries keep their existing protocol and remain available in older hosts. Hosts up to 0.17.0 have no content providers; the official image text search plugin sets `minWinShun` to the host version it is built with.

In addition to panel filters, `filters` includes `contentEnabled`, `contentWords`, `contentPick` (selected folder), `excludedExtensions` and `excludedFileNames` (wildcards). Verify terms across the entire file and return stable IDs, the original `open.path`, date/size metadata and a matching snippet. In Content the rows follow native results; in All, the first three provider rows (across providers) sit after the first five name rows (past recent and favorite rows and the app named exactly as typed) and the rest stay last, with existing rows keeping their place when an answer repeats or the name list grows. Up to 200 provider rows per provider, without consuming the ordinary 3/6 push quota; existing native file paths are deduplicated. Return an empty array for no matches, keeping setup hints out of content results. See the [image text search plugin](../src/ocr-search-plugin/package/README.md).

### Content details and preview (#202)

The content details pane of the Content panel (Summary, Hits, Text, Preview, Report) and the preview window (Alt+P, Space) show plugin rows too.

**A row that opens a file**: when `open.path` is a plain file (a full path starting with a drive letter or `\\server\share`, with no `args` or `cwd`), the pane and the preview treat the row as that file, just like the file's own row: highlighted hits, text and preview, and the summary and report count it (a file already listed is not counted twice). Content-search providers' rows already qualify; nothing to change. Open in the pane or the preview does what Enter on the row does, held to the `processes` permission as usual.

**A row that is no file** (a mail, a record): a resident plugin sets `"details": true` on the item. When content details (Hits, Text or Preview tab) or the preview window is open on that row, Win顺 sends one request:

```
{"jsonrpc":"2.0","id":7,"method":"details","params":{"item":{…as given…},"text":"invoice"}}
← {"jsonrpc":"2.0","id":7,"result":{"text":"From: …\nSubject: …\n\n…"}}
← {"jsonrpc":"2.0","id":7,"result":{"file":"C:\\Users\\…\\<id>.data\\details\\mail.msg"}}
```

`item` is the row's item (as in `action`), `text` the words typed (as in `action`; the content words in a content search). Once answered, hits, text and preview show as usual, titled with the row's title.

- `text`: the first 1,000,000 characters are used; the pane says when the rest was cut. The Preview tab points to the Text tab; the preview window shows the start of the text.
- `file`: must be a plain file in the plugin's own data folder (`dataDir` in `initialize`: `<id>.data`). Win顺 opens it to see where it really is; relative paths, `..`, shares, device paths, folders, symbolic links or junctions leading out of the folder, and files with other hard links are refused. Reading is held to the content size limits as usual; the preview uses the system preview handler (Outlook's for .msg, say). Don't delete the file at once: Win顺 reuses the answer when the row is selected again.
- Both given: `file` first, `text` if the file does not qualify. Neither, an error (including an SDK's "method not found") or no answer within `timeoutMs`: the pane says it could not get the details, and nothing waits for it; asked again when the row is selected again or new results come.
- Pace: asked after a 120 ms pause in the keys; one request at a time, the newest selected row asked next when it is answered; a late answer never replaces the current row (it is kept for later). Answers are kept in memory by plugin, item and text (about 16 MB in all). A plugin not running is not started for this: the pane says the details could not be had.
- Resident plugins only; `details` is ignored on once and zero-code plugins. A row with both `open.path` and `"details": true` goes by `details`. Open in the pane, or a double click on a hit, is Enter on the row. The summary adds "plugin results (not files, not in the report): N".
- A content-search provider's rows used to be kept only with an `open.path`; a row with `"details": true` now stays in Content too (ordered and deduplicated as before), while other rows with no file (setup hints and the like) still do not show.
- No new permission: Win顺 only reads files from the plugin's own data folder, to show them to the user.
- Compatibility: `initialize.capabilities.details` is true when the host sends `details`. Older hosts ignore the `details` field and show the row as before, never asking; no `minWinShun` needed for it.
- SDKs: Python `item(..., details=True)`, `serve(on_query, on_details=…)` with `on_details(item, text, plugin)` returning `{"text": …}`, `{"file": …}` or a string (the text); PowerShell `New-WinShunItem -Details` and `Start-WinShunPlugin -OnDetails { param($d, $plugin) … }` (`$d.item`, `$d.text`), returning the same; C++ `Item(...).withDetails()` and an override of `std::optional<Json> details(const Json& item, const std::string& text)`.

### System switch providers

The bundled `winshun.switches` is an optional native C++ resident plugin, off for fresh profiles. An existing profile migrates its system-search preference once. Device listeners, the COM worker and the power request live only in the plugin process; disabling or crashing ends keep-awake, and restart does not restore it by default (unless "Keep awake when WinShun starts" is enabled on its card). The lid action changed by "Keep awake with the lid closed too" is put back when the plugin is disabled, and after a crash at its next start, from a record in its data folder. Without a provider, system search still opens Windows Settings pages.

Declare `"systemSwitches": true`, resident mode with `start: "eager"`, `idleExitSec: 0`, and both `ui` and `system:settings` permissions. The host prefers enabled `winshun.switches`, then the first enabled alternative. Known IDs are `theme`, `hidden-files`, `file-extensions`, `bluetooth`, `wlan`, `volume` and `keep-awake`.

- `systemSwitches/read` request: `{"id":"volume"}`; returns a state object.
- `systemSwitches/write` request: `{"id":"volume","intent":{"kind":"set-level","value":30}}`; returns `{"ok":true,"wrote":true,"error":"","after":STATE}`. Kinds: `on`, `off`, `set-level`, `level-only`, `step-level`, `awake-for`, `awake-until`. The host resolves toggles from the displayed state; `toggle` and `open-settings` are rejected. Volume uses 0–100, duration uses minutes, and a time uses minutes after midnight.
- `systemSwitches/changed` notification: `{"ids":["volume"]}`. Accepted only from an enabled provider with the required permissions; the host coalesces reads.

A state has numeric `availability` (0 unknown, 1 ready, 2 no device, 3 denied, 4 blocked, 5 unsupported), `on` (-1 unknown, 0 off, 1 on, 2 mixed), `level` (-1 or 0–100); strings `note`, `error`, `openInstead` (empty or an `ms-settings:` page); booleans `mixedToggleOn`, `carriesInternet`; and optional `until` (Unix milliseconds). Invalid replies fall back to Windows Settings. Failed or interrupted writes are never replayed. See `src/core/SwitchWire.h` for validation. Any C++ SDK plugin can send these JSON-RPC messages without Qt.

### Icons

`icon.png` (PNG / JPG / ICO in the plugin folder, relative; `icon.dark.png` preferred in the dark theme), `ext:pdf`, `file:C:\…`, `app:<AUMID>`, `glyph:U+E8E5` (a Segoe Fluent Icons code point; those Win顺 uses itself are drawn as the matching [Phosphor](https://phosphoricons.com) icon, the same on every Windows, the rest with the system icon font, which an older Windows 10 may lack), `ph:heart` (a named icon from the bundled Phosphor 2.1.2 set; `ph-fill:heart` uses the Fill weight; names are in `third_party/phosphor/metadata/regular.css`; an unknown name draws the puzzle icon; independent of the Windows version. From 0.25.0: an older WinShun does not know this form and falls back to the command's or the plugin's icon; for the icons of commands and result items only, the manifest's top-level `icon` stays a file), `color:#ff8800` (a swatch), `data:image/png;base64,…` (≤ 64 KB), `site:https://…` (the site's own icon, as a browser shows it: Win顺 asks the site's home page for it once, keeps it and renews it monthly; the browser's icon until then; nothing of the address past the host is sent). Paths outside the plugin folder and SVG are refused.

## Permissions

`permissions` is an array: `["processes", "clipboard:read", {"files:read": ["%LOCALAPPDATA%\\Google\\Chrome\\User Data\\*\\Bookmarks"]}]`. Turning a plugin on lists them: what Windows enforces is ticked, the rest is marked "declared only". Honestly:

| Permission | Meaning | Enforced | How |
|---|---|---|---|
| (always) not administrator | the plugin runs with your normal rights; `elevated` below is the only exception | **yes** | the token loses the Administrators group and the privileges; `normal` medium integrity, `strict` low; memory limit, a job that ends with Win顺. On a PC with User Account Control off, or signed in as the built-in Administrator, the desktop and every program already run as administrator and there are no lower "normal rights": when Win顺 runs as administrator there, plugins run as it does, like any other program you start (otherwise mouse gestures and the text expander work in no window at all, #584); `strict` stays at low integrity |
| `elevated` | follow Win顺's administrator rights: while Win顺 runs as administrator the plugin does too, and can drive windows opened as administrator (an elevated file manager). While Win顺 is not elevated it runs with normal rights like any plugin; **never a UAC prompt for a plugin** (its card then says so and offers "Restart as administrator", which the search box lists for "admin" too; to have Win顺 start as administrator every time, choose "Direct (administrator)" under Search scope › Drives › Index access) | **yes** | only for a plugin's own exe (`runtime.program` an exe: an interpreter or its modules may sit in a folder you can write to), not with `sandbox: "strict"`. it runs from its own folder; job and memory limit as usual |
| `processes` | child processes, or having Win顺 open a program / a non-web link | `strict` only | child processes: without it a `strict` plugin's job has `ActiveProcessLimit = 1` (`CreateProcess` fails with 1816); a `normal` one starts them all the same (in its job, ending with it): **declared only**. Nor does it limit the `open` Win顺 carries out for a plugin (item and `open` effects, `open_item`): programs, scripts and any link open as usual (with your normal rights) |
| `clipboard:read` / `clipboard:write` | the clipboard directly | `strict` only | without it a `strict` plugin's job UI restrictions make `GetClipboardData` return nothing; a `normal` one reads and writes it as any program does: **declared only** |
| `ui` | own windows, other windows | `strict` only (partly) | without it a `strict` plugin's job restricts the desktop and USER handles, and legacy extension points are disabled; with it the legacy input-method extension points stay, the other mitigations too. A `normal` plugin has none of these limits: **declared only** |
| `system:settings` | Windows user settings: theme, Explorer, radios, volume and keep-awake | **no** | declared only, with normal user rights; required for system switch providers; does not grant administrator rights |
| `system:power` | shutting down, restarting, sleeping and hibernating the computer (the `power` tool). Since 0.41.0: an older Win顺 does not know it and turns the whole plugin down, so write `"minWinShun": "0.41.0"` too | **no** | the `power` tool is gated, and Win顺 forces no program to close; a plugin calling Windows' shutdown itself is not stopped |
| `selection:read` | the words selected in the window in front (the `selected_text` tool). Since 0.41.0: an older Win顺 does not know it and turns the whole plugin down, so write `"minWinShun": "0.41.0"` too | **no** | the `selected_text` tool is gated and Win顺 reads them, Chromium programs and Firefox not; a plugin reading them itself through UI Automation is not stopped |
| `selection:write` | writes over the words selected in the window in front (the `replace_selection` tool). Since 0.99.18: an older Win顺 does not know it and turns the whole plugin down, so write `"minWinShun": "0.99.18"` too | **no** | the `replace_selection` tool is gated and Win顺 does the pasting; Windows does not stop a plugin from sending keys itself |
| `winshun:search` / `winshun:open` / `winshun:history` | Win顺's tools | **yes** | `winshun/tool` is gated |
| `winshun:backup` | gets Win顺's settings backup and restores the settings from one (`backup_export`, `backup_restore`). A backup holds all settings, the favorites and the plugins added; with a backup password it also holds the encrypted plugin passwords and keys. The user picks what to restore, which replaces those parts and restarts Win顺. Since 0.26.0: an older Win顺 does not know it and turns the whole plugin down, so write `"minWinShun": "0.26.0"` too | **yes** | `winshun/tool` is gated; the file must be in the plugin's own data folder |
| `winshun:content` | the text Win顺 took out of documents and text files (`list_documents`, `read_file_text`) | **yes** | `winshun/tool` is gated; no Word or PDF parsing of its own, and the disk is not read again |
| `files:write` | writing your files | `strict` only | `strict` cannot write your folders, only `<id>.data`; `normal` writes as you do: **declared only** |
| `files:read` | which files it reads | **no** | a declaration for the user (medium integrity reads anyway) |
| `network` | going online | **no** | Win顺 cannot stop it; the card says so |
| `network:listen` | opening ports on the local network for other devices: `{"network:listen": ["TCP 53317-53320", "UDP 53317"]}` | **no** | a declaration of the ports for the user; the card says Win顺 cannot stop it. Win顺 adds no firewall rule for it (the installer adds one for the bundled LAN transfer) |
| `notifications` | system notifications (`toast` in `winshun/notify`) | **yes** | without it Win顺 shows them as footer notices; with it, one every 2 seconds at most |

**`elevated`: it follows Win顺.** While Win顺 runs as administrator, a plugin with `elevated` runs as administrator straight from its folder (`<install dir>\plugins\<id>` for one that comes with Win顺, `%LOCALAPPDATA%\WinShun\plugins\<id>` otherwise), with your own environment; nothing to confirm and no copy, and AI assistants and the command line can use it as usual. As with Everything, PowerToys Run or Flow Launcher, installing a plugin means trusting it: check where it comes from first.

- Up to the plugin: `WS_DATA_DIR`, `WS_SETTINGS` and its settings can be changed with normal rights, so treat them as untrusted input; never load code from the data folder; a DLL not found beside the exe is looked for along the system PATH, so ship every DLL you need.

In the manifest: `"permissions": ["elevated", "ui"]`, `"runtime": {"mode": "resident", "program": "bin\\tool.exe"}`. An older Win顺 does not know `elevated` and refuses the whole plugin, so set `"minWinShun"` too.

**More permissions need your OK again.** You turned on a plugin, and then a newer version arrives: an update from the 插件库, a zip or folder installed over it, or an edited `plugin.json`. If the newer version asks for any permission you did not allow, the plugin pauses. It is not started, answers no queries, is not offered to the AI and sends no notifications. Its card names the new permissions. Turn its switch on: the usual list of all its permissions appears, with the new ones marked. Allow them and it runs again; until you do, it stays off. The same or fewer permissions change nothing. Plugins installed with Win顺 come with its updates and stay trusted; so do Win顺's own (ids starting with `winshun.`, the official ones in the Library): turning one on lists no permissions to allow, and a version asking for more is updated and runs as usual. Only permission names are compared: other `files:read` paths or `network:listen` ports are not asked about again.

**Plugin updates.** With Automatic updates on (Settings → General → Updates, the default), WinShun checks the plugins you installed against the Library list once a day; the list is signed and verified through `index.json.sig`. A newer version whose permissions, read paths and ports are unchanged is put in place at once when the plugin is not running; a running one is kept aside and swapped in when it stops, or once the user has been away 10 minutes and the plugin is idle (no window, no request, no busy status), at the latest at Win顺's next start (or press Update now in the Library). A version that asks for new permissions is never installed by itself (Win顺's own plugins excepted): for a plugin that is on you get one tray notification per version, the number on the Plugins entry in Settings and the tray line "N plugin updates available…" lead to the Library filtered to updates, and Update and allow installs the new version and accepts its new permissions in one step, leaving the plugin on. Cancel keeps the installed version running, and that version is no longer counted or announced. The Library's Update all only does the updates that need no new permission (and Win顺's own). An unsigned or wrongly signed list, developer mode, and a copy in development (a link to its source) are only announced, never replaced.

Install plugins only from sources you trust.

## Settings

`settings[]`: `{"key", "type", "title", "hint", "default", "options"}`, `type` ∈ `text | password | bool | number | choice | folder | file | hotkey`. Drawn with Win顺's own controls on the card; stored in `WinShun.ini` as `[Plugin.<id>] Setting.<key>=`; **`password` goes to Windows Credential Manager**, never into the INI or the logs (masked in the message log). `choice` options are strings or `[{"value": "deepl", "title": {"zh": …, "en": …}}]`.

A `file` may have `"extensions": ["gguf"]` (since 0.49.0, without the dot): the picker lists those kinds first, with All files in its list too. Older Win顺 list every file.

A `text` with `"multiline": true` takes several lines (since 0.41.0): a box as wide as the card under its title, Enter starts a new line, the box grows with its lines up to about a dozen and scrolls past them. It is saved about a second after typing stops and on leaving the box; Esc takes back what is not saved yet. Line breaks are `\n` in the value. Older Win顺 show a one-line box.

A setting with `"hidden": true` (since 0.41.0, for `text`, `number`, `bool` and `choice` only) gets no row on the card and is not found by the settings search; everything else stays as it was: the value is kept in `WinShun.ini` as `[Plugin.<id>] Setting.<key>=`, the plugin gets it in the `settings` of `initialize` and `settingsChanged`, and it can change it with `winshun/settings/update` (the same rules, except that a hidden `text` may hold up to 65,536 characters instead of 4,096). It is for a value only the plugin's own settings window edits, such as a large piece of JSON. A card whose settings are all `hidden` looks like one of a plugin without settings. Older Win顺 do not know `hidden` and still draw a row for it, so such a plugin writes `"minWinShun": "0.41.0"`, or accepts the extra row on older versions.

A setting with `"showWhen": {"provider": ["deepl", "microsoft"]}` (since 0.53.0) has its row on the card only while the `choice` setting named `provider` holds one of those values; pick another option and the row goes or comes at once. Name one setting, another `choice` of the same plugin, and values among its options, or the manifest is refused. The value is still kept and still given to the plugin in `initialize` and `settingsChanged`, so the plugin should read only the settings the current choice uses (an endpoint left from another service is not this one's). The settings search still finds the card by the row's title. Made for "each service its own fields":

```json
{"key": "deeplKey", "type": "password", "title": "DeepL key", "showWhen": {"provider": ["deepl"]}}
```

Older Win顺 do not know `showWhen` and draw every setting, so no `minWinShun` is needed for it.

A `number` can also have `min`, `max`, `step` and `unit` (since 0.33.0):

```json
{"key": "pause", "type": "number", "title": {"zh": "停顿多久再翻译", "en": "Pause before translating"},
 "default": 400, "min": 100, "max": 2000, "step": 50, "unit": "ms"}
```

- With both `min` and `max` the card shows a slider with the value in a box beside it, where it can also be typed. The arrow keys move one step, PageUp/PageDown about a tenth, Home/End to either end; the value is saved when the mouse button or the key comes up, once even when a key is held. The wheel keeps scrolling the settings page. With only one of them it stays a number box.
- `step` is the step: values are `min + n × step` (from 0 without a `min`), and `max` itself, so the last step may be shorter. With a slider it defaults to 1; for fractions write e.g. `"step": 0.1`. The value is shown with the step's decimals (0.40, 0.45).
- `unit` is shown after the value: a string or `{"zh": …, "en": …}`.
- Wherever a value comes from (typed on the card, sent with `winshun/settings/update`, edited in the settings file), it is brought into `min`–`max` and onto the nearest step first, so the plugin always gets a value in range. Text in the settings file that is no number reads as the default. `default` is fitted the same way; a slider without a `default` defaults to `min`.
- Mistakes make the plugin unusable, and its card names the field: they must be numbers, `min` below `max`, `step` above 0 and no larger than `max − min`, and with any of them `default` must be a number.
- Older versions of Win顺 ignore these fields: a plain number box, no limits, and no `min` in place of a missing `default`. To support them, write a `default` and check the range in the plugin as well, or set `"minWinShun": "0.33.0"`.

The plugin sees the merged JSON (declared defaults under the user's values): `WS_SETTINGS` for once plugins, `initialize`'s `settings` for resident ones, then `settingsChanged`. A `files` trigger's `"if"` names a `bool` setting: the menu entry shows only while it is on (since 0.33.0; older versions ignore the field and always show the entry).

## For AI

With `"ai": {"expose": true}` in the manifest and "Allow AI to use plugins" on under Settings → AI assistants, every command becomes the MCP tool `plugin_<id>_<command>` (dots to underscores: `plugin_winshun_tools_calc`). A call is one `query` (the plugin is started if it is not running) returning `{items: [{id, title, subtitle, url?, path?, copy?}], returned}`, without `data`; `readOnlyHint` is true. `ai.description` (English, for the model) and `ai.parameters` override the description and the schema (default `{query, limit}`).

Actions are **not** exposed unless "Allow AI to run plugin actions" is on; then `plugin_<id>_<command>_run` (`destructiveHint`) takes the same `query`, the row's `item_id` and an optional `action`; Win顺 queries again, finds the row, sends `action`, and answers `{done, message, effects}`. Each card has a "For AI" switch; a plugin that is turned off answers "plugin X is turned off". Connected clients are told when the tool list changes.

## Debugging

- **Developer mode** (the switch under Settings → Plugins → Installed; turning it on adds a Developer tab): a changed script restarts its resident plugin; the message log shows every line (time, plugin, direction, method, milliseconds to the response), click one for the whole message; "open plugins.log" (`%LOCALAPPDATA%\WinShun\plugins.log`: stderr, protocol errors, crashes).
- **`ws plugin`** (Win顺's own command line; enable it under Settings → AI assistants first): `ws plugin install <plugin folder or .wsplugin>` installs it (a new plugin stays off; put over a version that is on, it replaces it, so run it again after each change), `ws plugin enable <id>` turns it on (the first time you confirm its permissions in Win顺's window), `ws plugin list --json` shows its `state`, its program's `status` and `error` (a bad manifest, a missing program, the last crash). An AI assistant tries a plugin the same way.
- **Let an AI write it**: `npx skills add LingCore/WinShun --skill winshun-plugin-dev` installs the plugin-writing skill for Claude Code, Codex, Cursor and others (the protocol's essentials, the loop above, how to publish), instead of copying the development prompt by hand.
- **wsbench** (`build\release\wsbench.exe` from a source build; no window):

```powershell
wsbench --plugin D:\my.plugin --query "hi 你好" --runs 20                 # validate the manifest, start through the runner, print the rows and the timings (cold start, first round trip, steady median) and the process's integrity level and job
wsbench --plugin D:\my.plugin --query "hi 你好" --setting greeting=hey    # a declared setting's value
wsbench --plugin D:\my.plugin --query "kill note" --action kill          # run an action on the first row, print the effects
wsbench --launcher-sim --plugins D:\plugins "hi 你好" "#ff8800"          # the launcher's merge, key by key
wsbench --mcp-host --plugins D:\plugins                                 # serve the plugins as AI tools on the test pipe (WinShunMcp.exe --pipe …)
wsbench --mcp-host --plugins D:\plugins --app-dir "C:\Program Files\WinShun"  # a "qt": "host" plugin borrows an installed WinShun's Qt
```

## FAQ

- **Garbled Chinese.** UTF-8 on both ends: Python gets `-X utf8`; a PowerShell script **must be saved as UTF-8 with a BOM** (Windows PowerShell 5.1 reads a bare .ps1 in the ANSI code page) and set `[Console]::OutputEncoding = [Text.Encoding]::UTF8` (`WinShun.psm1` does). `"encoding": "oem"` in the manifest rescues old scripts, Latin characters only.
- **Python not found, or a Python installed with uv "crashes" at once.** Win顺 starts `python.exe` itself. It looks at the registrations first (PEP 514, `HKCU/HKLM\Software\Python\<company>\<tag>\InstallPath`): python.org's `PythonCore` first, then uv's `Astral`, Anaconda's and the others, the newest in each; then for `python.exe` on PATH (skipping the Store's alias under `WindowsApps` and going on). A plugin's job allows one process, so a launcher that starts python.exe as a child cannot run as it is, and Win顺 starts the real one instead: `py.exe` is never used; a venv's `Scripts\python.exe` (venv or uv venv) becomes the `python.exe` in its `pyvenv.cfg`'s `home`, with `__PYVENV_LAUNCHER__` set as the launcher sets it, so `sys.prefix` and site-packages are still the venv's; the `python.exe` in uv's bin folder (the one `uv python install --default` puts on PATH) becomes the interpreter it points at. When that interpreter is gone (uv uninstalled the version, say), the card names the file and why; install Python from python.org, or run `uv python install` again. No restart needed: after a miss Win顺 looks again a few seconds later.
- **Timeouts.** A query's budget is `timeoutMs` (resident 1500, once 3000, at most 10000); send `query/partial` or `winshun/progress` early and do the heavy work on a thread. Starting a process costs about 15 ms (Defender), Python tens of milliseconds, PowerShell hundreds: hence resident PowerShell.
- **A resident plugin prints and nothing happens.** stdout on a pipe is block-buffered: flush after each line (the SDKs do; Python also gets `-u`).
- **Enter does nothing.** The row has `"valid": false`, or the command declares no `actions` and the plugin did not answer `action`. A row with `open` is opened by Win顺 itself; no `action` is sent.
- **Writing files.** Write to `WS_DATA_DIR` (`<id>.data`; uninstalling asks whether to delete it); `strict` plugins can write nowhere else. A `strict` plugin's `TEMP`／`TMP` point to `<id>.data\tmp` (since 0.21), as low integrity cannot write the user's temp folder. A C++ plugin must not hand `dataDir` (a UTF-8 `std::string`) to `std::filesystem::path(string)`, `std::ofstream(string)` or `fopen`: they read it as the ANSI code page, so a Chinese folder name turns into other characters and `create_directories` makes a junk folder beside the real one (in Program Files, when Win顺 is installed there). Use the SDK's `dataPath()` / `fsPath(string)`, or `winshun::wide()` with the W functions.
- **Icons missing.** PNG / JPG / ICO inside the plugin folder only; no SVG.
- **Keyword taken.** It clashed with a Web search keyword or another plugin's; the user's own wins and the card says so. Pick another.
- **Can the plugin folder be changed?** A `normal` plugin runs as you and can change what you can — that is what developer mode's reload relies on. Use `strict` to keep a plugin from changing itself.

### Search box placeholder

Declare `"searchPlaceholder": true` on a resident plugin with `start: "eager"` and `idleExitSec: 0`. The first enabled provider in catalog order wins. The asynchronous `placeholder` request sends only `opened` (a new opening versus a refresh) and `locale`. Return `{"text":"…","refreshMs":60000}`. The host shows one plain line, reverting to the default on failure, empty text or more than 512 UTF-16 units. A positive optional refresh interval is clamped to 1000–60000 ms while shown. Return local content immediately and fetch remote data in the background. See [One line](../src/yiyan-plugin/package/README.md).

### Web search host capability

`webSearch: true` is reserved for official `winshun.web`: no `runtime`, an empty `commands` array, and sites from plugin settings. The host supplies URL handling, result rendering and a lazily loaded editor. An absent or disabled provider contributes no results or keywords and requests no suggestions. Legacy official URL manifests are adapted in memory without rewriting user files. Packaging sets `minWinShun` to the current host version.

## Asynchronous C++ queries

The C++ SDK supports `queryAsync(const Query&, std::function<void(Json)>)`. Its default calls `queryResult` synchronously. An asynchronous implementation snapshots settings and locale on the protocol thread, replies exactly once, handles `cancel(queryId)`, and joins workers in `shuttingDown()` and the derived destructor. A worker can send `partial()` results while the request is pending. The wire protocol is unchanged.

## Paid plugins and sponsorship

The plugin library supports optional sponsor links (`sponsor`) and externally licensed community plugins (`freemium` / `paid`, with `one-time`, `yearly`, or `both` billing). WinShun never processes payments, never embeds third-party static QR codes, and keeps package downloads free to try:

- **Try before buying**: `.wsplugin` packages stay on public GitHub Releases (preserving CNB mirror acceleration, SHA-256 verification, and regular updates) and provide usable free features or a clear trial period.
- **License key storage & purchase flow**: declare a `password` setting (such as `licenseKey`) in `plugin.json` so WinShun stores it encrypted in Windows Credential Manager (never in INI or backups), and optionally offer a `winshun/status` action returning `openUrl("https://…")` to open the author's external storefront. Your payment-success page can include a `winshun://settings/plugin/<plugin-id>` link so buyers can copy their key and jump straight back to the plugin's settings card (`winshun://` only navigates and never accepts or writes credentials via URL).
- **Payment gateways**: WinShun does not lock authors into a specific provider—choose any compliant storefront or gateway for `pricing.url`, such as a Merchant of Record with license-key support (Creem, Lemon Squeezy, Paddle, Polar), Stripe Checkout, Gumroad, direct Alipay/WeChat Pay for registered businesses, or Afdian / Mianbaoduo for mainland China individual developers. Avoid grey-market personal-QR monitoring relays.
- **Offline-friendly one-time licenses**: for one-time purchases, prefer locally verifiable signed keys (such as Ed25519) so paying users keep working offline even if a license server shuts down.
- **Library entry**: declare `pricing` (`model`, `billing`, `price`, `trial`, `url`, `sponsor`) in your `WinShun-plugins` entry with `minWinShun >= 0.99.41` for paid/freemium plugins; closed-source unreviewed native paid plugins must set `"closedSource": true` while still hosting Releases and Issues in a public GitHub repository. See [CONTRIBUTING.md](https://github.com/LingCore/WinShun-plugins/blob/main/CONTRIBUTING.md).
