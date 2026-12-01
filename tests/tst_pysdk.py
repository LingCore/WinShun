"""The Python plugin SDK (src/plugins-sdk/winshun.py), driven as Win顺 drives a
resident plugin: JSON-RPC lines on the child's stdin and stdout.

    python -I tests/tst_pysdk.py [path of src/plugins-sdk]

Standard library only. ctest runs it as tst_pysdk when the build finds Python.
"""
import json
import os
import queue
import subprocess
import sys
import threading
import unittest

SDK_DIR = os.environ.get("WINSHUN_PY_SDK") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "plugins-sdk")

# The plugin under test: every event it hears goes back as a winshun/log line.
PLUGIN = r'''
import json, sys, threading
sys.path.insert(0, sys.argv[1])
import winshun

def say(plugin, *parts):
    plugin.log(" ".join(str(p) for p in parts))

def window_registers(plugin, keys):
    refused = plugin.register_hotkeys(keys)
    say(plugin, "refused", json.dumps(refused, sort_keys=True))

def on_query(q, plugin):
    if q.text == "window":  # a window's thread calls a tool while serve() reads on
        threading.Thread(target=window_registers, args=(plugin, ["Ctrl+Alt+T", "F8"])).start()
    elif q.text == "inline":  # the handler itself waits for the tool's answer
        return [winshun.item("inline", json.dumps(plugin.tool("index_status"), sort_keys=True))]
    elif q.text == "settings":
        plugin.update_settings({"speed": 3})
    elif q.text == "openui":
        res = plugin.open_ui("Demo", [winshun.ui_node("text", id="out", text="hi")], width=500)
        say(plugin, "opened", json.dumps(res, sort_keys=True))
    elif q.text == "patchui":
        plugin.ui_patch({"out": {"text": "updated"}})
        plugin.ui_notice("saved", tone="ok")
        plugin.close_ui()
    return [winshun.item("q", q.text)]

def on_settings(settings, plugin):
    raise RuntimeError("a failing handler must not end the plugin")

winshun.serve(
    on_query, on_settings=on_settings,
    on_initialized=lambda p: say(p, "initialized", json.dumps(p.capabilities, sort_keys=True), p.appearance.get("uiStyle")),
    on_appearance=lambda a, p: say(p, "appearance", p.theme, p.locale, a.get("uiStyle")),
    on_show_settings=lambda p: say(p, "showSettings"),
    on_tray_menu=lambda p: [{"id": "pause", "title": "Pause", "checked": True}, {}],
    on_menu=lambda menu_id, p: say(p, "menu", menu_id),
    on_hotkey=lambda key, p: say(p, "hotkey", key),
    on_ui_event=lambda ev, p: say(p, "uievent", ev.get("type"), ev.get("id"), ev.get("value")),
    on_shutdown=lambda p: say(p, "shutdown"))
'''


class Host:
    """Win顺's side of the pipes."""

    def __init__(self):
        self.proc = subprocess.Popen([sys.executable, "-I", "-c", PLUGIN, SDK_DIR], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.lines = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=self.proc.stderr.read, daemon=True).start()  # drained, never blocks the child

    def _read(self):
        for line in self.proc.stdout:
            self.lines.put(json.loads(line.decode("utf-8")))
        self.lines.put(None)

    def send(self, **message):
        message["jsonrpc"] = "2.0"
        self.proc.stdin.write(json.dumps(message, ensure_ascii=False).encode("utf-8") + b"\n")
        self.proc.stdin.flush()

    def next(self, timeout=10):
        message = self.lines.get(timeout=timeout)
        if message is None:
            raise AssertionError("the plugin ended")
        return message

    def log(self):
        message = self.next()
        assert message.get("method") == "winshun/log", message
        return message["params"]["text"]

    def initialize(self, capabilities):
        self.send(id=1, method="initialize", params={"protocolVersion": "1", "locale": "zh", "theme": "light",
                                                     "capabilities": capabilities, "appearance": {"uiStyle": "brand"},
                                                     "settings": {}})
        assert self.next()["result"]["protocolVersion"] == "1"

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.wait(10)
        for stream in (self.proc.stdin, self.proc.stdout, self.proc.stderr):
            stream.close()


class PythonSdk(unittest.TestCase):
    def setUp(self):
        self.host = Host()
        self.addCleanup(self.host.close)

    def test_window_events(self):
        h = self.host
        h.initialize({"hostHotkeys": True})
        self.assertEqual(h.log(), 'initialized {"hostHotkeys": true} brand')

        h.send(method="appearance", params={"locale": "en", "theme": "dark", "uiStyle": "tactile"})
        self.assertEqual(h.log(), "appearance dark en tactile")

        h.send(id=2, method="showSettings", params={})
        self.assertEqual(h.next(), {"jsonrpc": "2.0", "id": 2, "result": {}})  # answered before the handler runs
        self.assertEqual(h.log(), "showSettings")

        h.send(id=3, method="trayMenu", params={})
        self.assertEqual(h.next()["result"], {"items": [{"id": "pause", "title": "Pause", "checked": True}, {}]})
        h.send(method="menu", params={"id": "pause"})
        self.assertEqual(h.log(), "menu pause")
        h.send(method="hotkey", params={"key": "F8"})
        self.assertEqual(h.log(), "hotkey F8")

        h.send(id=4, method="shutdown", params={})
        self.assertEqual(h.log(), "shutdown")
        self.assertEqual(h.next()["id"], 4)
        self.assertEqual(h.proc.wait(10), 0)

    def test_tool_from_another_thread(self):
        h = self.host
        h.initialize({"hostHotkeys": True})
        h.log()
        h.send(id=2, method="query", params={"queryId": 2, "text": "window"})
        seen = [h.next(), h.next(), h.next()]  # the answer and the window thread's two lines, in either order
        answer = next(m for m in seen if m.get("id") == 2)
        reported = next(m for m in seen if m.get("method") == "winshun/hotkeys")
        call = next(m for m in seen if m.get("method") == "winshun/tool")
        self.assertEqual(answer["result"]["items"][0]["title"], "window")
        self.assertEqual(reported["params"], {"keys": ["Ctrl+Alt+T", "F8"]})
        self.assertEqual(call["params"], {"name": "register_hotkeys", "arguments": {"keys": ["Ctrl+Alt+T", "F8"]}})

        # serve() keeps answering while the window thread waits
        h.send(id=3, method="query", params={"queryId": 3, "text": "still here"})
        self.assertEqual(h.next()["result"]["items"][0]["title"], "still here")

        h.send(id=call["id"], result={"errors": {"F8": 1409}})
        self.assertEqual(h.log(), 'refused {"F8": 1409}')

    def test_tool_from_a_handler(self):
        h = self.host
        h.initialize({})
        h.log()
        h.send(id=2, method="query", params={"queryId": 2, "text": "inline"})
        call = h.next()
        self.assertEqual(call["params"]["name"], "index_status")
        h.send(method="appearance", params={"theme": "dark"})  # came meanwhile: kept for after
        h.send(id=call["id"], result={"ready": True})
        self.assertEqual(h.next()["result"]["items"][0]["title"], '{"ready": true}')
        self.assertEqual(h.log(), "appearance dark zh None")

    def test_late_answer_and_failing_handler(self):
        h = self.host
        h.initialize({})
        h.log()
        h.send(id=99, result={})  # an answer nobody waits for: no reply to it
        h.send(method="settingsChanged", params={"settings": {"speed": 1}})  # its handler raises
        h.send(id=2, method="query", params={"queryId": 2, "text": "settings"})
        self.assertEqual(h.next(), {"jsonrpc": "2.0", "method": "winshun/settings/update", "params": {"settings": {"speed": 3}}})
        self.assertEqual(h.next()["id"], 2)

    def test_old_host_holds_no_hotkeys(self):
        h = self.host
        h.initialize({})  # no hostHotkeys: nothing is sent, every key refused
        h.log()
        h.send(id=2, method="query", params={"queryId": 2, "text": "window"})
        seen = [h.next(), h.next()]
        self.assertIn('refused {"Ctrl+Alt+T": 50, "F8": 50}', [m.get("params", {}).get("text") for m in seen])
        self.assertNotIn("winshun/tool", [m.get("method") for m in seen])

    def test_waiting_thread_wakes_when_host_goes(self):
        h = self.host
        h.initialize({"hostHotkeys": True})
        h.log()
        h.send(id=2, method="query", params={"queryId": 2, "text": "window"})
        for _ in range(3):
            h.next()
        h.proc.stdin.close()  # Win顺 went away before answering the tool
        self.assertEqual(h.log(), 'refused {"Ctrl+Alt+T": 50, "F8": 50}')
        self.assertEqual(h.proc.wait(10), 0)

    def test_host_ui_helpers_and_events(self):
        h = self.host
        h.initialize({"hostUi": True})
        self.assertEqual(h.log(), 'initialized {"hostUi": true} brand')

        h.send(id=2, method="query", params={"queryId": 2, "text": "openui"})
        call = h.next()
        self.assertEqual(call["method"], "winshun/tool")
        self.assertEqual(call["params"]["name"], "ui_open")
        self.assertEqual(call["params"]["arguments"]["title"], "Demo")
        self.assertEqual(call["params"]["arguments"]["width"], 500)
        self.assertEqual(call["params"]["arguments"]["body"][0], {"type": "text", "id": "out", "text": "hi"})
        h.send(id=call["id"], result={"windowId": "main", "open": True})
        self.assertEqual(h.log(), 'opened {"open": true, "windowId": "main"}')
        self.assertEqual(h.next()["id"], 2)

        h.send(method="ui/event", params={"windowId": "main", "type": "click", "id": "go", "value": "ok", "values": {}})
        self.assertEqual(h.log(), "uievent click go ok")

        h.send(id=3, method="query", params={"queryId": 3, "text": "patchui"})
        c1 = h.next()
        self.assertEqual(c1["params"]["name"], "ui_update")
        self.assertEqual(c1["params"]["arguments"]["patch"], {"out": {"text": "updated"}})
        h.send(id=c1["id"], result={"windowId": "main", "open": True})
        c2 = h.next()
        self.assertEqual(c2["params"]["name"], "ui_update")
        self.assertEqual(c2["params"]["arguments"]["notice"]["tone"], "ok")
        h.send(id=c2["id"], result={"windowId": "main", "open": True})
        c3 = h.next()
        self.assertEqual(c3["params"]["name"], "ui_close")
        self.assertEqual(c3["params"]["arguments"]["id"], "main")
        h.send(id=c3["id"], result={"closed": 1})
        self.assertEqual(h.next()["id"], 3)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        SDK_DIR = sys.argv.pop(1)
    unittest.main()
