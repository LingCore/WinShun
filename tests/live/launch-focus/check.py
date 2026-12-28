"""Run on an idle Windows desktop with pywin32 and AutoHotkey v2.

With Qt bin on PATH:
  python check.py build/release/WinShun.exe C:/Tools/AutoHotkey64.exe build/focus/run1

The output directory must be new. Uses the live probe, not the installed app.
Temporarily selects desktop icons, never opens them. Enter only goes to the
probe's own foreground HWND after checking the exact result path.
"""

import ctypes
from itertools import islice
import json
from pathlib import Path
import subprocess
import sys
import time

import win32com.client
import win32gui
import win32process


def wait_for(condition, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if value := condition():
            return value
        time.sleep(0.01)
    raise RuntimeError(f"Timed out at {condition.__code__.co_firstlineno}")


def activate(hwnd):
    user = ctypes.windll.user32
    if not user.SetForegroundWindow(hwnd):
        # Empty mouse input, as in WinShun's bringToFront.
        blank = ctypes.create_string_buffer(40)
        user.SendInput(1, blank, len(blank))
        user.SetForegroundWindow(hwnd)
    wait_for(lambda: win32gui.GetForegroundWindow() == hwnd)


def focus():
    info = (ctypes.c_uint32 * 18)(72)
    if not ctypes.windll.user32.GetGUIThreadInfo(0, info):
        raise RuntimeError("No foreground thread")
    return info[4]


def check(exe, ahk, out):
    if ctypes.sizeof(ctypes.c_void_p) != 8 or not ahk.is_file():
        raise RuntimeError("Use 64-bit Python and supply AutoHotkey64.exe")
    if "--probe-runtime".encode("utf-16le") not in exe.read_bytes():
        raise RuntimeError("Use the build with probes, not a shipped executable")
    files = out / "files"
    out.mkdir()
    files.mkdir()
    profile = out / "profile" / "WinShun"
    profile.mkdir(parents=True)
    (profile / "WinShun.ini").write_text("[Launcher]\nExplorerMenu=false\nUriProtocol=false\n", encoding="utf-8")
    script = out / "focus.ahk"
    script.write_text(r'''#Requires AutoHotkey v2.0
front := DllCall("GetForegroundWindow", "ptr")
info := Buffer(72, 0)
NumPut("uint", info.Size, info)
DllCall("GetGUIThreadInfo", "uint", 0, "ptr", info)
FileAppend(front " " NumGet(info, 16, "ptr") " " A_TickCount, A_ScriptDir "\seen.txt")
''', encoding="utf-8")
    link = files / "wsfocusaction.lnk"
    shortcut = win32com.client.Dispatch("WScript.Shell").CreateShortcut(str(link))
    shortcut.TargetPath = str(ahk)
    shortcut.Arguments = f'/ErrorStdOut "{script}"'
    shortcut.Save()
    desktop = win32com.client.Dispatch("Shell.Application").Windows().FindWindowSW(0, 0, 8, 0, 1)
    view = desktop.Document
    if view.SelectedItems().Count:
        raise RuntimeError("Desktop already has a selection")
    icons = list(islice((i for i in view.Folder.Items() if i.IsFileSystem and not i.IsFolder), 2))
    if len(icons) != 2:
        raise RuntimeError("Need two files on the desktop")
    original = win32gui.GetForegroundWindow()
    proc = subprocess.Popen([exe, "--profile", out / "profile", "--probe-runtime", out, "--live",
                             "--renderer", "d3d11", "--folder-typing", "--dialog-files", files])

    def command(text):
        ack = out / "ack.txt"
        ack.unlink(missing_ok=True)
        tmp = out / "next.txt"
        tmp.write_text(text, encoding="utf-8")
        tmp.rename(out / "cmd.txt")
        wait_for(lambda: ack.exists() or proc.poll() is not None, 20)
        if proc.poll() is not None:
            raise RuntimeError(f"Probe exited with {proc.returncode}")

    picked = []
    try:
        command("profile")
        if view.SelectedItems().Count:
            raise RuntimeError("Selection changed during startup")
        activate(desktop.HWND)
        for icon in icons:
            view.SelectItem(icon, 17)  # select and focus
            picked.append(icon)
        wait_for(lambda: view.SelectedItems().Count == 2)
        expected = (desktop.HWND, focus())
        command("show wsfocusaction")
        for _ in range(12):
            command("launcher")
            state = json.loads((out / "launcher.json").read_bytes())
            if not state["searching"] and state["currentRow"] >= 0:
                break
        row = state["currentRow"]
        if row < 0 or not Path(state["rows"][row]["path"]).samefile(link) or state["searching"] or state["pinned"]:
            raise RuntimeError("Unexpected search result")
        hwnd = win32gui.GetForegroundWindow()
        if win32process.GetWindowThreadProcessId(hwnd)[1] != proc.pid:
            raise RuntimeError("Probe lost foreground")
        start = ctypes.windll.kernel32.GetTickCount() & 0xFFFFFFFF
        win32gui.PostMessage(hwnd, 0x100, 13, 0x001C0001)
        win32gui.PostMessage(hwnd, 0x101, 13, 0xC01C0001)
        seen = out / "seen.txt"
        wait_for(lambda: seen.exists() and seen.stat().st_size)
        front, child, tick = map(int, seen.read_text().split())
        selected = view.SelectedItems()
        same = {item.Path for item in selected} == {item.Path for item in icons}
        print(f"expected={expected} seen={(front, child)} launcher={hwnd} selection={same} ms={(tick-start) & 0xFFFFFFFF}")
        if (front, child) != expected or not same:
            raise RuntimeError("Script did not see the original file view and selection")
    finally:
        (out / "stop").touch()
        proc.wait(timeout=15)
        for icon in picked:
            view.SelectItem(icon, 0)
        if win32gui.GetForegroundWindow() == desktop.HWND and win32gui.IsWindow(original):
            activate(original)


if __name__ == "__main__":
    check(*(Path(arg).resolve() for arg in sys.argv[1:]))
