"""Run WinShun's real Qt launcher on a private index. Requires Windows, Python 3.12+ and Pillow.

From the repository root after building WinShun:
    py -3 tests/live/file-search/desktop.py
    py -3 tests/live/file-search/desktop.py --folder PATH --suffix .pack --expected 2
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from PIL import ImageGrab

ROOT = Path.cwd().resolve()
BUILD = ROOT / "build" / "release"
EXE = BUILD / "WinShun.exe"
BASE = ROOT / "build" / "verify-winshun"
user = c.WinDLL("user32", use_last_error=True)
user.GetForegroundWindow.restype = w.HWND
user.GetWindowThreadProcessId.argtypes = (w.HWND, c.POINTER(w.DWORD))
user.SetProcessDpiAwarenessContext(c.c_void_p(-4))


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def save(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def snapshot(folder):
    result = {}
    for p in folder.iterdir():
        st = p.lstat()
        result[str(p)] = (st.st_size, st.st_mtime_ns)
    return result


def owner(hwnd):
    pid = w.DWORD()
    user.GetWindowThreadProcessId(hwnd, c.byref(pid))
    return pid.value


class Keyboard(c.Structure):
    _fields_ = [("vk", w.WORD), ("scan", w.WORD), ("flags", w.DWORD),
                ("time", w.DWORD), ("extra", c.c_size_t)]


class Input(c.Structure):
    # INPUT's union also holds the larger MOUSEINPUT.
    _fields_ = [("kind", w.DWORD), ("key", Keyboard), ("pad", c.c_byte * 8)]


def key(vk, scan=0, flags=0):
    return [Input(1, Keyboard(vk, scan, flags | up)) for up in (0, 2)]


class Launcher:
    def __init__(self, out, work, folders):
        self.out, self.work = out, work
        self.batch = 0
        self.events = []
        self.scratch = work / "temp"
        self.scratch.mkdir()
        cache = (BUILD / "CMakeCache.txt").read_text(encoding="utf-8", errors="surrogateescape")
        qt = Path(re.search(r"(?m)^Qt6_DIR:PATH=(.+)$", cache)[1]).parents[2]
        require((qt / "bin/Qt6Core.dll").is_file(), "Check the MSVC Qt kit in CMakeCache.txt")
        self.env = dict(os.environ, TEMP=str(self.scratch), TMP=str(self.scratch),
                        PATH=str(qt / "bin") + os.pathsep + os.environ["PATH"],
                        QT_PLUGIN_PATH=str(qt / "plugins"), QML_IMPORT_PATH=str(qt / "qml"))
        self.args = [str(EXE), "--probe-runtime", str(work), "--live", "--renderer", "d3d11",
                     "--dark", "--idle-open-index", ";".join(map(str, folders))]
        self.sha = hashlib.sha256(EXE.read_bytes()).hexdigest()
        self.version = re.search(r"(?m)^CMAKE_PROJECT_VERSION:STATIC=(.+)$", cache)[1]
        self.proc = None

    def log(self, action, **data):
        self.events.append(dict(time=time.time(), action=action, **data))
        save(self.out / "actions.json", self.events)

    def start(self):
        with (self.out / "runtime.log").open("wb") as log:
            self.proc = subprocess.Popen(self.args, env=self.env, stdout=log, stderr=log)
        self.log("launch", argv=self.args, pid=self.proc.pid, version=self.version, sha256=self.sha)
        self.request("profile\nshow")
        self.profile = Path((self.work / "profile.txt").read_text(encoding="utf-8")).resolve()
        require(self.profile.parent == self.scratch and self.profile.name.startswith("WinShun-preview-"),
                "Runtime profile is not isolated")
        config = (self.profile / "WinShun/WinShun.ini").read_text(encoding="utf-8")
        for setting in ("ExplorerMenu=false", "UriProtocol=false", "Scope=folders", "Access=walk"):
            require(setting in config, "Missing " + setting)
        self.wait("", 0)
        self.doctor()

    def request(self, command):
        self.batch += 1
        tmp = self.work / "next.txt"
        tmp.write_text(command + "\n", encoding="utf-8")
        tmp.replace(self.work / "cmd.txt")
        ack = self.work / "ack.txt"
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            require(self.proc.poll() is None, f"Launcher exited ({self.proc.returncode}), see runtime.log")
            if ack.exists() and ack.read_text().strip() == str(self.batch):
                return
            time.sleep(.05)
        raise RuntimeError("No acknowledgement for " + command)

    def state(self):
        self.request("launcher")
        return json.loads((self.work / "launcher.json").read_bytes())

    def wait(self, query, scope, ready=lambda s: True):
        until = time.monotonic() + 12
        last = None
        while time.monotonic() < until:
            s = self.state()
            if (s["query"] == query and s["scope"] == scope and s["visible"]
                    and not s["searching"] and ready(s)):
                paths = [row["path"] for row in s["rows"]]
                if last == paths:
                    return s
                last = paths
            else:
                last = None
        save(self.out / "unexpected.json", s)
        raise RuntimeError(f"Expected {query!r} in scope {scope}. See unexpected.json")

    def focus(self):
        require(self.proc.poll() is None and owner(user.GetForegroundWindow()) == self.proc.pid,
                "The probe no longer owns foreground input")

    def doctor(self):
        self.request("windows\nlauncher")
        windows = json.loads((self.work / "windows.json").read_bytes())
        state = json.loads((self.work / "launcher.json").read_bytes())
        save(self.out / "windows.json", windows)
        self.focus()
        require(any(int(v["hwnd"]) == user.GetForegroundWindow() and v["active"] for v in windows)
                and state["visible"] and state["active"] and not state["searching"], "Inactive launcher")
        require(self.sha == hashlib.sha256(EXE.read_bytes()).hexdigest(), "Build changed during run")
        self.log("doctor", profile=str(self.profile), hwnd=user.GetForegroundWindow(), scope=state["scope"],
                 query=state["query"], rows=len(state["rows"]))

    def send(self, action, events):
        self.focus()
        require(not any(user.GetAsyncKeyState(vk) & 0x8000 for vk in (16, 17, 18, 91, 92)),
                "Release keyboard modifiers first")
        self.log(action)
        keys = (Input * len(events))(*events)
        self.focus()
        require(user.SendInput(len(keys), keys, c.sizeof(Input)) == len(keys), "Input rejected")

    def capture(self, name, state):
        time.sleep(.25)
        self.focus()
        x, y, width, height = state["native"]
        image = ImageGrab.grab((x, y, x + width, y + height), all_screens=True)
        self.focus()
        require(len(image.convert("L").getcolors()) > 8, "Blank screenshot")
        image.save(self.out / (name + ".png"))
        save(self.out / (name + ".json"), state)
        self.log("observe", evidence=name, query=state["query"], scope=state["scope"],
                 rows=len(state["rows"]), current=state["currentRow"])

    def search(self, query, scope, name, ready=lambda s: True):
        events = [Input(1, Keyboard(17)), *key(65), Input(1, Keyboard(17, 0, 2))]
        for char in query:
            events.extend(key(0, ord(char), 4))
        self.send("Ctrl+A, type " + query, events)
        state = self.wait(query, scope, ready)
        self.capture(name, state)
        return state

    def stop(self):
        if not self.proc:
            return
        (self.work / "stop").touch()
        try:
            code = self.proc.wait(20)
        except subprocess.TimeoutExpired:
            self.proc.terminate()
            self.proc.wait(10)
            raise RuntimeError("Probe failed to stop gracefully")
        self.log("stop", code=code)
        require(code == 0, f"Exit {code}")
        if hasattr(self, "profile"):
            require(not self.profile.exists(), "Probe did not remove its profile")


def paths(s):
    return [r["path"] for r in s["rows"]]


def drive(app, suffix, expected, noise):
    app.capture("00-open", app.wait("", 0))
    ready = lambda s: any(r["name"] == "wsproof-report.txt" for r in s["rows"])
    s = app.search("wsproof-report", 0, "01-name", ready)
    require({r["name"] for r in s["rows"]} == {"wsproof-report.txt", "wsproof-report-draft.md"}, "Name results")
    app.doctor()
    s = app.search(suffix, 0, "02-all", lambda s: expected.issubset(paths(s)))
    for scope in (0, 1):
        if scope:
            app.send("Tab", key(9))
            s = app.wait(suffix, 1)
            app.capture("03-files", s)
        require(set(paths(s)[:len(expected)]) == expected and noise.issubset(paths(s)[len(expected):]),
                f"Suffix order or fallback mismatch in scope {scope}")
    if len(expected) > 1:
        last = len(expected) - 1
        pos = s["currentRow"]
        require(pos == 0, "Expected the first result selected")
        while pos < last:
            step = min(5, last - pos)
            app.send(f"Down x{step}", key(40) * step)
            pos += step
            s = app.wait(suffix, 1, lambda v: v["currentRow"] == pos)
            require(paths(s)[pos] in expected, "Unexpected selected file")
            app.capture("04-last" if pos == last else f"04-row-{pos + 1:02}", s)
    app.send("Down x2", key(40) * 2)
    s = app.wait(suffix, 1, lambda v: v["currentRow"] == len(expected) + 1)
    app.capture("04-boundary", s)
    require(set(paths(s)[:len(expected)]) == expected, "Results changed while navigating")
    s = app.search("ext:" + suffix[1:], 1, "05-extension")
    require(len(paths(s)) == len(expected) and set(paths(s)) == expected, "Extension filter mismatch")
    s = app.search("wsproof-report !draft", 1, "06-exclude")
    require([r["name"] for r in s["rows"]] == ["wsproof-report.txt"], "Exclusion mismatch")


def fail_scan(error):
    raise error


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--folder", type=Path)
    parser.add_argument("--suffix", default=".wspack")
    parser.add_argument("--expected", type=int)
    args = parser.parse_args()
    suffix = args.suffix
    require(re.fullmatch(r"\.[a-zA-Z0-9_-]{1,32}", suffix), "Use a single ASCII extension")
    require(suffix.lower() not in (".txt", ".md", ".yaml"), "Use a suffix distinct from the fixture files")
    require((ROOT / "src/app/probes/PreviewRuntime.cpp").is_file() and EXE.is_file(), "Build WinShun from the repo root")
    BASE.mkdir(parents=True, exist_ok=True)
    require(BASE.resolve() == BASE, "Use an unlinked build directory")
    out = Path(tempfile.mkdtemp(prefix=time.strftime("%Y%m%d-%H%M%S-"), dir=BASE))
    print(out, flush=True)
    work = out / "scratch"
    fixture = work / "fixture"
    folder = args.folder.resolve(strict=True) if args.folder else work / "samples"
    require(not any(";" in str(p) for p in (folder, work)) and not out.is_relative_to(folder),
            "Use separate folders without semicolons")
    app = None
    before = None
    try:
        fixture.mkdir(parents=True)
        if not args.folder:
            folder.mkdir()
            for name in ("report", "sheet"):
                (folder / (name + suffix)).touch()
        before = snapshot(folder)
        expected = {str(p) for p in folder.iterdir() if p.is_file() and p.name.lower().endswith(suffix.lower())}
        require(0 < len(expected) <= 50 and args.expected in (None, len(expected)), "Check source file count")
        noise = {str(fixture / (suffix + tail)) for tail in ("ignore", "-metadata.yaml")}
        for path in [*noise, fixture / "wsproof-report.txt", fixture / "wsproof-report-draft.md"]:
            Path(path).touch()
        save(out / "expected.json", dict(files=sorted(expected), nearMatches=sorted(noise)))
        app = Launcher(out, work, [fixture, folder])
        app.start()
        drive(app, suffix, expected, noise)
    except Exception as exc:
        save(out / "failure.json", {"error": str(exc)})
        raise
    finally:
        if app:
            app.stop()
        same = before is None or before == snapshot(folder)
        if before is not None:
            save(out / "source.json", {"unchanged": same})
        print("Cleanup", work, flush=True)
        require(work.resolve() == work and work.parent == out and work.parent.parent == BASE,
                "Unexpected scratch path")
        require(not (work.lstat().st_file_attributes & 0x400), "Linked scratch directory")
        for base, dirs, files in os.walk(work, topdown=True, onerror=fail_scan):
            for leaf in dirs + files:
                require(not (Path(base, leaf).lstat().st_file_attributes & 0x400), "Reparse point in scratch")
        shutil.rmtree(work)
        require(same, "Source directory changed during verification")
    require(not work.exists() and (out / "03-files.png").is_file(), "Check cleanup and evidence")
    save(out / "result.json", dict(status="passed", exact=len(expected), suffix=suffix, cleanup=True))
    print("PASS", out)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()
