"""Check the real tray command twice without installing anything (官网 7ef34e1e).

Run in a separate Windows session with no running WinShun, Qt on PATH, from
the build directory. The profile and server are local to this test.
testscope run 60 WinShun-preview-tray tray.log -- python -u ../../tests/live/tray-update/check.py
"""
import ctypes as c
from ctypes import wintypes as w
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import time


class Feed(BaseHTTPRequestHandler):
    def do_GET(self):
        if not self.path.startswith("/stable.json"):
            return self.send_error(404)
        version = f"9.8.{len(checks) + 1}"
        checks.append(version)
        package = "portable.zip" if "package=portable" in self.path else "setup.exe"
        name = f"WinShun-{version}-x64-{package}"
        data = json.dumps({
            "tag_name": "v" + version, "html_url": "https://lcstp.com/projects/winshun",
            "published_at": "2026-12-24T12:00:00.000Z", "body": "WinShun " + version,
            "assets": [{"name": name, "browser_download_url": f"http://127.0.0.1:{self.server.server_port}/{name}",
                        "size": 50000000, "digest": "sha256:" + "a" * 64}],
        }).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(data)


def wait_for(condition):
    for _ in range(160):
        if app.poll() is not None:
            raise RuntimeError("Test copy exited. Is another WinShun already running?")
        if result := condition():
            return result
        time.sleep(0.05)
    raise RuntimeError(f"No response from {condition}")


def window(cls):
    hwnd = 0
    while hwnd := user.FindWindowExW(0, hwnd, cls, None):
        pid = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, c.byref(pid))
        if pid.value == app.pid and (cls != "#32768" or user.IsWindowVisible(hwnd)):
            return hwnd


def check_update():
    owner = wait_for(lambda: window("WinShun.MessageWindow"))
    user.PostMessageW(owner, 0x8001, 0, 0x7B)  # kTrayMessage, WM_CONTEXTMENU
    popup = wait_for(lambda: window("#32768"))
    menu = wait_for(lambda: user.SendMessageW(popup, 0x1E1, 0, 0))  # MN_GETHMENU
    command = 9  # CheckUpdateCommand, distinct from the version at the top
    for _ in range(user.GetMenuItemCount(menu)):
        state = user.GetMenuState(menu, command, 0)
        if state != -1 and state & 0x80:  # MF_HILITE
            user.PostMessageW(popup, 0x100, 13, 1)
            return
        user.PostMessageW(popup, 0x100, 38, 1)  # WM_KEYDOWN, Up
        time.sleep(0.1)
    raise RuntimeError("Check for updates not selected")


def answered(version):
    for log in profile.rglob("events.jsonl"):
        for line in log.read_text(encoding="utf-8").splitlines():
            if "update-check" in line and version in line and '"manual":true' in line:
                print(line)
                return True
    return False


user = c.windll.user32
user.GetThreadDesktop.restype = w.HANDLE
desktop = w.HANDLE(user.GetThreadDesktop(c.windll.kernel32.GetCurrentThreadId()))
name = c.create_unicode_buffer(256)
if not user.GetUserObjectInformationW(desktop, 2, name, c.sizeof(name), c.byref(w.DWORD())) or not name.value.startswith("WinShun-preview-"):
    raise SystemExit("Requires a WinShun-preview- desktop created by testscope")
profile = Path(tempfile.mkdtemp(dir=Path.cwd(), prefix="tray-profile-"))
(profile / "WinShun").mkdir()
(profile / "files").mkdir()
(profile / "WinShun/WinShun.ini").write_text(f"""[Setup]
Completed=true
[Launcher]
ExplorerMenu=false
UriProtocol=false
DoubleCtrl=false
Hotkey=
DialogJump=false
DialogBar=false
[Index]
Access=walk
Scope=folders
Folders={(profile / 'files').as_posix()}
[Content]
Index=false
[Clipboard]
Enabled=false
WinV=false
Hotkey=
[Update]
Automatic=false
Plugins=false
UsageReport=false
""", encoding="utf-8")
checks = []
with ThreadingHTTPServer(("127.0.0.1", 0), Feed) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = dict(os.environ, WINSHUN_UPDATE_FEED=f"http://127.0.0.1:{server.server_port}/stable.json")
    env.pop("WINSHUN_UPDATE_AUTOINSTALL", None)
    app = subprocess.Popen([Path.cwd() / "WinShun.exe", "--profile", profile, "--background"], env=env)
    try:
        for expected in ("9.8.1", "9.8.2"):
            check_update()
            wait_for(lambda: answered(expected))
        assert checks == ["9.8.1", "9.8.2"], checks
    finally:
        if app.poll() is None:
            app.terminate()  # only the isolated child, never a global --quit
        app.wait(10)
        server.shutdown()
