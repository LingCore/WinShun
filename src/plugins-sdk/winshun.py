# winshun.py — the Win顺 (WinShun) plugin SDK for Python 3. No dependencies.
#
# Copy this file next to your main.py.
#
# A once plugin (runtime.mode = "once"; a process per query) is a few lines:
#
#     import winshun
#     q = winshun.query()                       # from the WS_* environment
#     winshun.reply([winshun.item("hi", "你好，" + q.text, copy=q.text)])
#
# A resident plugin (runtime.mode = "resident"; one process, JSON-RPC lines
# on stdin and stdout) answers a function per request:
#
#     import winshun
#     def on_query(q, plugin):
#         return [winshun.item("hi", "你好，" + q.text, copy=q.text)]
#     winshun.serve(on_query)
#
# A resident plugin with its own window (the "ui" permission) also hears
# the settings button (on_show_settings), its tray submenu (on_tray_menu,
# on_menu), hotkeys Win顺 holds for it (register_hotkeys, on_hotkey) and the
# look to draw in (plugin.appearance, on_appearance); its window's thread
# may call plugin.tool() while serve() keeps reading.
#
# Protocol: docs/plugins.md. Only JSON-RPC may go to stdout; print() to
# stderr (winshun.debug) goes to plugins.log and the developer mode's pane.

import json
import os
import queue
import sys
import threading

__all__ = ["Query", "ActionRequest", "item", "action", "query", "settings", "reply", "effects",
           "is_action", "action_request", "serve", "Plugin", "debug", "ui_node",
           "hide", "keep", "notify", "copy", "set_query", "open_path", "open_url", "replace"]

_out = sys.stdout.buffer


def debug(text):
    """A line to stderr: plugins.log and, in developer mode, the log pane."""
    sys.stderr.write(str(text) + "\n")
    sys.stderr.flush()


# ---- items and effects ---------------------------------------------------------

def item(id, title, subtitle=None, icon=None, score=None, copy=None, autocomplete=None, path=None, url=None,
         preview=None, data=None, actions=None, valid=True, match=None, **more):
    """One result row (docs/plugins.md, "item"). `path` or `url` is the
    declarative default action (Win顺 opens it without asking back);
    otherwise Enter sends an `action` request (once plugins: WS_ACTION)."""
    row = {"id": str(id), "title": str(title)}
    if subtitle:
        row["subtitle"] = str(subtitle)
    if icon:
        row["icon"] = icon
    if score is not None:
        row["score"] = int(score)
    if copy is not None:
        row["copy"] = str(copy)
    if autocomplete:
        row["autocomplete"] = autocomplete
    if path:
        row["open"] = {"path": path}
    elif url:
        row["open"] = {"url": url}
    if preview:
        row["preview"] = {"text": preview}
    if data is not None:
        row["data"] = data
    if actions:
        row["actions"] = actions
    if not valid:
        row["valid"] = False
    if match:
        row["match"] = match
    row.update(more)
    return row


def action(id, title, key="Enter"):
    """An action of an item: {"id", "title", "key"}; key is Enter, Ctrl+Enter or Shift+Enter."""
    return {"id": id, "title": title, "key": key}


def hide():
    return {"type": "hide"}


def keep():
    return {"type": "keep"}


def notify(text):
    return {"type": "notify", "text": str(text)}


def copy(text, secret=False):
    """`secret` (0.99.17): copied without a trace in the clipboard histories, Win顺's and Windows'."""
    return {"type": "copy", "text": str(text), **({"secret": True} if secret else {})}


def set_query(text):
    return {"type": "setQuery", "text": str(text)}


# open_path / open_url (and an item's open=...): Win顺 carries these out. A
# plugin without the "processes" permission may only open a folder or an
# ordinary (non-program, non-script) file, and only http/https/mailto URLs,
# with no args/cwd; anything else is refused with a footer notice. Declare
# "processes" to open a program or a non-web link.
def open_path(path):
    return {"type": "open", "path": path}


def open_url(url):
    return {"type": "open", "url": url}


def replace(items):
    return {"type": "replace", "items": list(items)}


def ui_node(kind, **props):
    """A declarative node for Win顺's host-rendered plugin UI (ui_open / ui_update)."""
    node = {"type": str(kind)}
    for k, v in props.items():
        if v is not None:
            node[k] = v
    return node


# ---- requests --------------------------------------------------------------------

class Query:
    """A query: `text` is what came after the keyword (the whole input for
    a regex or push trigger), `raw` the whole input, `match` a regex
    trigger's groups, `command` the command's id, `trigger` keyword |
    regex | push, `query_id` the number Win顺 gave it."""

    def __init__(self, text="", raw="", command="", trigger="keyword", keyword="", match=None, query_id=0, limit=200, filters=None):
        self.text = text
        self.raw = raw
        self.command = command
        self.trigger = trigger
        self.keyword = keyword
        self.match = list(match or [])
        self.query_id = query_id
        self.limit = limit
        self.filters = dict(filters or {})

    def __repr__(self):
        return "Query(%r, command=%r, trigger=%r)" % (self.text, self.command, self.trigger)


class ActionRequest:
    """An action on an item: `action` is the action's id ("default" when
    the command declares none), `item` the item as the plugin gave it
    (its `data` included), `text` the words in the box. A `files` trigger
    chosen on Win顺's result menu: `trigger` is "files", `action` "files",
    `files` the chosen files and folders (full paths), no item."""

    def __init__(self, action="default", item=None, command="", text="", trigger="", files=None):
        self.action = action
        self.item = item or {}
        self.command = command
        self.text = text
        self.trigger = trigger
        self.files = list(files or [])


# ---- once plugins ---------------------------------------------------------------

def _env(name, default=""):
    return os.environ.get(name, default)


def query():
    """The query a once plugin was started for, from the WS_* environment."""
    try:
        match = json.loads(_env("WS_MATCH", "[]") or "[]")
    except ValueError:
        match = []
    try:
        filters = json.loads(_env("WS_FILTERS", "{}") or "{}")
    except ValueError:
        filters = {}
    return Query(text=_env("WS_QUERY"), raw=_env("WS_TEXT"), command=_env("WS_COMMAND"),
                 trigger=_env("WS_TRIGGER", "keyword"), keyword=_env("WS_KEYWORD"), match=match, filters=filters)


def settings():
    """The plugin's settings (manifest `settings`, with the user's values)."""
    try:
        return json.loads(_env("WS_SETTINGS", "{}") or "{}")
    except ValueError:
        return {}


def plugin_dir():
    return _env("WS_PLUGIN_DIR") or os.path.dirname(os.path.abspath(sys.argv[0]))


def data_dir():
    """The folder the plugin may write to (<id>.data); made when missing."""
    folder = _env("WS_DATA_DIR") or os.path.join(plugin_dir(), "data")
    os.makedirs(folder, exist_ok=True)
    return folder


def locale():
    return _env("WS_LOCALE", "zh")


def is_action():
    """True when the process was started for an action, not a query."""
    return bool(_env("WS_ACTION"))


def action_request():
    try:
        item_value = json.loads(_env("WS_ITEM", "{}") or "{}")
    except ValueError:
        item_value = {}
    try:
        files = json.loads(_env("WS_FILES", "[]") or "[]")
    except ValueError:
        files = []
    trigger = _env("WS_TRIGGER")
    return ActionRequest(action=_env("WS_ACTION", "default"), item=item_value, command=_env("WS_COMMAND"), text=_env("WS_QUERY"),
                         trigger=trigger if trigger == "files" else "", files=files if isinstance(files, list) else [])


_write_lock = threading.Lock()


def _write(obj):
    # One whole line at a time: a helper (refresh(), progress()) may be
    # called from another thread while the handler answers.
    line = json.dumps(obj, ensure_ascii=False).encode("utf-8") + b"\n"
    with _write_lock:
        _out.write(line)
        _out.flush()


def reply(items, rerun=0, cache=0):
    """A once plugin's whole answer: the items (dicts from item()), then
    the process ends. `rerun`: seconds until Win顺 asks again while the
    list is still shown (a changing list; at least 1 for a once plugin);
    `cache`: seconds the answer may be reused for the same text."""
    result = {"items": list(items)}
    if rerun:
        result["rerun"] = rerun
    if cache:
        result["cache"] = cache
    _write(result)


def effects(*effect_list):
    """A once plugin's answer to an action: effects in order (hide() is
    the default when nothing is printed)."""
    _write({"effects": list(effect_list)})


# ---- resident plugins -----------------------------------------------------------

_ERROR_NOT_SUPPORTED = 50  # Windows' code for a hotkey this Win顺 cannot hold


def _gone():
    """A tool's answer when Win顺 can no longer give one."""
    return {"error": {"code": -32000, "message": "Win顺 went away"}}


class Plugin:
    """The resident loop. Given to the handlers so they can send partial
    results, log, notify, show progress and call Win顺's tools. Its methods
    may be called from any thread (a window's, a worker's): lines go out
    one at a time, and serve() hands another thread its tool's answer."""

    def __init__(self, on_query, on_action=None, on_settings=None, on_cancel=None, name="plugin", on_details=None,
                 on_show_settings=None, on_tray_menu=None, on_menu=None, on_hotkey=None, on_initialized=None,
                 on_appearance=None, on_shutdown=None, on_ui_event=None, on_picture_edited=None):
        self._on_query = on_query
        self._on_action = on_action
        self._on_settings = on_settings
        self._on_cancel = on_cancel
        self._on_details = on_details
        self._on_show_settings = on_show_settings
        self._on_tray_menu = on_tray_menu
        self._on_menu = on_menu
        self._on_hotkey = on_hotkey
        self._on_initialized = on_initialized
        self._on_appearance = on_appearance
        self._on_shutdown = on_shutdown
        self._on_ui_event = on_ui_event
        self._on_picture_edited = on_picture_edited
        self._name = name
        self._next_id = 1
        self._id_lock = threading.Lock()
        self._queued = []  # lines that came while the serve thread waited for a tool's answer
        self._in = sys.stdin.buffer
        self._serve_thread = None  # the thread in serve(): the only one reading stdin
        self._waiting = {}  # tool calls of other threads: id -> queue for the answer
        self._waiting_lock = threading.Lock()
        self._ended = False
        self.settings = {}
        self.locale = "zh"
        self.theme = "light"
        self.appearance = {}  # the "ui" look: uiStyle, corners, nativeLook… (docs/plugins.md, 外观)
        self.capabilities = {}  # what this Win顺 can do for a plugin: hostHotkeys, details…
        self.plugin_dir = plugin_dir()
        self.data_dir = ""

    # -- to Win顺 --
    def _send(self, message):
        message["jsonrpc"] = "2.0"
        _write(message)

    def _notify(self, method, params):
        self._send({"method": method, "params": params})

    def partial(self, query_id, items, replace_all=False):
        """Rows shown before the final answer (keyword mode shows them at once)."""
        self._notify("query/partial", {"queryId": query_id, "items": list(items), "replace": replace_all})

    def log(self, text, level="info"):
        self._notify("winshun/log", {"level": level, "text": str(text)})

    def notify_user(self, text):
        self._notify("winshun/notify", {"text": str(text)})

    def toast(self, title, text="", click=None):
        """A system notification (needs the "notifications" permission;
        without it the text goes to the launcher's footer). At most one
        every 2 seconds is shown, the newest of those waiting; keep file
        names and other private words out: it stays in the Action Center.
        `click`: effects for a click on it, e.g. [set_query("kw ")]."""
        self._notify("winshun/notify", {"toast": True, "title": str(title), "text": str(text), "click": list(click or [])})

    def progress(self, query_id, text):
        self._notify("winshun/progress", {"queryId": query_id, "text": str(text)})

    def refresh(self):
        """What the launcher shows changed by itself (a request came, a job
        ended): when the last answer asked for `rerun` and the list is still
        shown, Win顺 asks again now instead of when `rerun` is up. Call it
        after the state the next query reads is written."""
        self._notify("winshun/refresh", {})

    def status(self, text, progress=None, tone=None, actions=None, choice_action=None):
        """How a long piece of work stands (an index being built), for the
        plugin's card in the settings: one line, a bar when `progress` is
        0…1, the dot's `tone` ("ok", "busy", "idle", "warn", "error") and up
        to two buttons [{"id", "title"}]: a click comes to on_action with
        action the id and trigger "status". Send it when it changes, a
        second apart at most; an empty text takes it away, and so does the
        process ending. Older Win顺 ignores it."""
        params = {"text": str(text)}
        if progress is not None:
            params["progress"] = float(progress)
        if tone:
            params["tone"] = str(tone)
        if actions:
            params["actions"] = list(actions)
        if choice_action:
            params["choiceAction"] = choice_action
        self._notify("winshun/status", params)

    def update_settings(self, values):
        """Changes settings the manifest declares ({"speed": 3}), as the user
        changed them here: Win顺 checks and saves them, and the card shows
        them; the merged result comes back through on_settings."""
        self._notify("winshun/settings/update", {"settings": dict(values)})

    def hotkeys(self, keys):
        """The global hotkeys the plugin registered itself (RegisterHotKey),
        all of them each time they change ([] lets them go): Win顺 gives up
        the same keys (Win+Shift+S while it holds Win+S, the clipboard's
        Ctrl/Alt+digits). Report a key that failed at start too and register
        it again a moment later: Win顺 may still have held it."""
        self._notify("winshun/hotkeys", {"keys": [str(key) for key in keys]})

    def register_hotkeys(self, keys):
        """Global hotkeys Win顺 holds for the plugin (a resident plugin with
        the "ui" permission): all of the plugin's keys at once, as the
        settings' recorder writes them ("Win+Ctrl+T", "F8"); [] lets them
        go. A press comes to on_hotkey(key, plugin). Returns the keys that
        could not be had, each with Windows' error code (taken by another
        program: 1409); every key when this Win顺 is too old to hold them
        (capabilities "hostHotkeys")."""
        keys = [str(key) for key in keys]
        if not self.capabilities.get("hostHotkeys"):
            return {key: _ERROR_NOT_SUPPORTED for key in keys}
        self.hotkeys(keys)
        answer = self.tool("register_hotkeys", keys=keys)
        if not isinstance(answer, dict) or "error" in answer:
            return {key: _ERROR_NOT_SUPPORTED for key in keys}
        return {str(key): int(code) for key, code in (answer.get("errors") or {}).items()}

    def open_ui(self, title, body, id="main", **options):
        """Opens (or replaces) a host-rendered Win顺 native UI window (needs
        the "ui" permission and capabilities.hostUi). Zero GUI SDK required:
        Win顺 renders `body` with its real controls and active theme, and
        delivers interactions to on_ui_event(event, plugin)."""
        args = {"id": str(id), "title": str(title), "body": body}
        args.update({k: v for k, v in options.items() if v is not None})
        return self.tool("ui_open", **args)

    def update_ui(self, id="main", **options):
        """Updates an open host-rendered UI window (patch, values, footer,
        notice, toolbar, body, title, subtitle, collapsed, alwaysOnTop, scrollable, focus, activate)."""
        args = {"id": str(id)}
        args.update({k: v for k, v in options.items() if v is not None})
        return self.tool("ui_update", **args)

    def ui_patch(self, patch, id="main", **more):
        """Patches specific nodes by id in an open host UI window without
        rebuilding the tree or disturbing scroll/focus."""
        return self.update_ui(id=id, patch=dict(patch), **more)

    def ui_notice(self, text, tone="info", id="main", duration_ms=2500):
        """Flashes a transient status notice in the footer of an open host UI window."""
        return self.update_ui(id=id, notice={"text": str(text), "tone": str(tone), "durationMs": int(duration_ms)})

    def close_ui(self, id="main", all_windows=False):
        """Closes one host-rendered UI window, or all of this plugin's windows."""
        if all_windows:
            return self.tool("ui_close", all=True)
        return self.tool("ui_close", id=str(id))

    def edit_picture(self, file, project=None, result=None, result_project=None):
        """Opens a picture of plugin.data_dir in Win顺's annotation editor
        (needs the "ui" permission, capabilities.pictureEdit and the
        screenshot plugin on). `project`: its annotations (.wsedit) to go on
        from. When the user finishes (完成, Enter or Ctrl+S) the picture is
        written to `result` (png, jpg or bmp; `file` itself unless given)
        and its project to `result_project` (`project` unless given), and
        on_picture_edited(result, plugin) hears {"session", "saved": True,
        "file", "project", "width", "height"}; closed without finishing:
        {"session", "saved": False}. Nothing goes through the clipboard.
        Returns {"session": id} at once, or {"error": {...}}."""
        args = {"file": str(file)}
        for key, value in (("project", project), ("result", result), ("resultProject", result_project)):
            if value:
                args[key] = str(value)
        return self.tool("picture_edit", **args)

    def tool(self, name, **arguments):
        """One of Win顺's tools (search_files, search_content, recent_files,
        list_folder, get_file_info, open_item, show_in_folder,
        clipboard_history, clipboard_get, index_status), as the manifest's
        permissions allow. Returns the result, or {"error": {code, message}}.
        From a handler, or from another thread (a window's) while serve()
        runs: serve() hands it the answer. A handler must not wait for such a
        thread meanwhile: serve() reads nothing until the handler returns."""
        with self._id_lock:
            call_id = self._next_id
            self._next_id += 1
        request = {"id": call_id, "method": "winshun/tool", "params": {"name": name, "arguments": arguments}}
        if self._serve_thread is not None and threading.get_ident() != self._serve_thread:
            answer = queue.Queue(maxsize=1)
            with self._waiting_lock:
                if self._ended:
                    return _gone()
                self._waiting[call_id] = answer
            self._send(request)
            return answer.get()
        self._send(request)
        while True:
            line = self._in.readline()
            if not line:
                return _gone()
            try:
                message = json.loads(line.decode("utf-8"))
            except ValueError:
                continue
            if isinstance(message, dict) and "method" not in message and message.get("id") == call_id:
                return {"error": message["error"]} if "error" in message else message.get("result")
            self._queued.append(line)

    # -- the loop --
    def serve(self):
        self._serve_thread = threading.get_ident()
        try:
            while True:
                line = self._queued.pop(0) if self._queued else self._in.readline()
                if not line:
                    return 0
                try:
                    message = json.loads(line.decode("utf-8"))
                except ValueError:
                    debug("winshun.py: not JSON: " + line[:200].decode("utf-8", "replace"))
                    continue
                if not isinstance(message, dict):
                    continue
                if self._handle(message):
                    return 0
        finally:
            # Tool calls still waiting get no answer any more.
            with self._waiting_lock:
                self._ended = True
                waiting, self._waiting = self._waiting, {}
            for answer in waiting.values():
                answer.put(_gone())

    def _call(self, handler, *args):
        """A handler of an event Win顺 does not wait for an answer to: a
        failure goes to the log and the plugin lives on."""
        if handler is None:
            return None
        try:
            return handler(*args)
        except Exception as e:
            debug("winshun.py: %s failed: %r" % (getattr(handler, "__name__", "handler"), e))
            return None

    def _handle(self, message):
        method = message.get("method")
        msg_id = message.get("id")
        params = message.get("params") or {}
        if method is None:
            # An answer: to the tool call of another thread (or a late one, dropped).
            with self._waiting_lock:
                answer = self._waiting.pop(msg_id, None)
            if answer is not None:
                answer.put({"error": message["error"]} if "error" in message else message.get("result"))
            return False
        if method == "initialize":
            self.settings = params.get("settings") or {}
            self.locale = params.get("locale") or "zh"
            self.theme = params.get("theme") or "light"
            self.appearance = params.get("appearance") or {}
            self.capabilities = params.get("capabilities") or {}
            self.plugin_dir = params.get("pluginDir") or self.plugin_dir
            self.data_dir = params.get("dataDir") or ""
            self._send({"id": msg_id, "result": {"protocolVersion": "1", "name": self._name}})
            self._call(self._on_initialized, self)
        elif method == "query":
            q = Query(text=params.get("text", ""), raw=params.get("raw", ""), command=params.get("command", ""),
                      trigger=params.get("trigger", "keyword"), keyword=params.get("keyword", ""),
                      match=params.get("match") or [], query_id=params.get("queryId", 0), limit=params.get("limit", 200),
                      filters=params.get("filters") or {})
            try:
                result = self._on_query(q, self)
            except Exception as e:  # the row says what went wrong; the process lives on
                debug("winshun.py: query failed: %r" % (e,))
                self._send({"id": msg_id, "error": {"code": -32000, "message": str(e)}})
                return False
            if isinstance(result, dict) and "items" in result:
                self._send({"id": msg_id, "result": result})
            else:
                self._send({"id": msg_id, "result": {"items": list(result or [])}})
        elif method == "action":
            a = ActionRequest(action=params.get("action", "default"), item=params.get("item") or {},
                              command=params.get("command", ""), text=params.get("text", ""),
                              trigger=params.get("trigger", ""), files=params.get("files") or [])
            if self._on_action is None:
                text = a.item.get("copy", a.item.get("title", ""))
                loc = self.locale.lower()
                copied = "已複製" if loc in ("zh_tw", "zh-tw", "zh_hant", "zh-hant") else ("已复制" if loc.startswith("zh") else "Copied")
                result = [copy(text), notify(copied), hide()]
            else:
                try:
                    result = self._on_action(a, self)
                except Exception as e:
                    self._send({"id": msg_id, "error": {"code": -32000, "message": str(e)}})
                    return False
            self._send({"id": msg_id, "result": {"effects": list(result or [hide()])}})
        elif method == "details" and self._on_details is not None:
            try:
                result = self._on_details(params.get("item") or {}, params.get("text", ""), self)
            except Exception as e:
                self._send({"id": msg_id, "error": {"code": -32000, "message": str(e)}})
                return False
            if isinstance(result, str):
                result = {"text": result}
            self._send({"id": msg_id, "result": result or {}})
        elif method == "cancel":
            self._call(self._on_cancel, params.get("queryId", 0), self)
        elif method == "settingsChanged":
            self.settings = params.get("settings") or {}
            self._call(self._on_settings, self.settings, self)
        elif method == "appearance":
            self.appearance = dict(params)
            self.locale = params.get("locale") or self.locale
            self.theme = params.get("theme") or self.theme
            self._call(self._on_appearance, self.appearance, self)
        elif method == "showSettings":
            # Answered first: Win顺 waits only timeoutMs, and the handler
            # starts its window on a thread of its own.
            self._send({"id": msg_id, "result": {}})
            self._call(self._on_show_settings, self)
        elif method == "trayMenu":
            # The menu opens a few milliseconds later: the handler reads memory only.
            items = self._call(self._on_tray_menu, self)
            self._send({"id": msg_id, "result": {"items": list(items or [])}})
        elif method == "menu":
            self._call(self._on_menu, params.get("id", ""), self)
        elif method == "hotkey":
            self._call(self._on_hotkey, params.get("key", ""), self)
        elif method == "ui/event":
            self._call(self._on_ui_event, dict(params), self)
        elif method == "pictureEdited":
            self._call(self._on_picture_edited, dict(params), self)
        elif method == "shutdown":
            self._call(self._on_shutdown, self)
            self._send({"id": msg_id, "result": {}})
            return True
        elif msg_id is not None:
            self._send({"id": msg_id, "error": {"code": -32601, "message": "Method not found: %s" % method}})
        return False


def serve(on_query, on_action=None, on_settings=None, on_cancel=None, name="plugin", on_details=None,
          on_show_settings=None, on_tray_menu=None, on_menu=None, on_hotkey=None, on_initialized=None,
          on_appearance=None, on_shutdown=None, on_ui_event=None, on_picture_edited=None):
    """Runs a resident plugin: on_query(query, plugin) returns a list of
    items (or {"items": [...], "rerun": s, "cache": s}); on_action(request,
    plugin) returns a list of effects (default: copy the item); on_settings
    (settings, plugin) hears the user's changes; on_cancel(query_id, plugin)
    hears a query Win顺 no longer wants; on_details(item, text, plugin)
    answers for an item(..., details=True) that is no file: {"text": "..."},
    {"file": a file in plugin.data_dir}, or a string (the text).

    For a plugin with UI (the "ui" permission):
    on_initialized(plugin) runs once plugin.settings, .appearance and
    .capabilities are there; on_appearance(appearance, plugin) hears a new
    look (plugin.theme and .locale too); on_show_settings(plugin) hears the
    card's settings button (the manifest's settingsWindow); on_ui_event
    (event, plugin) hears interactions from Win顺's host-rendered plugin UI
    windows opened via plugin.open_ui(...); on_tray_menu(plugin) returns
    the tray submenu's items [{"id", "title", "checked", "enabled",
    "children"}, {} a separator] from memory, and on_menu(id, plugin) hears
    the one chosen; on_hotkey(key, plugin) hears a key of register_hotkeys;
    on_picture_edited(result, plugin) hears the end of an edit begun with
    plugin.edit_picture(...);
    on_shutdown(plugin) runs before the process ends. A failing one of these
    goes to the log. Returns when Win顺 says shutdown."""
    return Plugin(on_query, on_action, on_settings, on_cancel, name, on_details,
                  on_show_settings, on_tray_menu, on_menu, on_hotkey, on_initialized,
                  on_appearance, on_shutdown, on_ui_event, on_picture_edited).serve()
