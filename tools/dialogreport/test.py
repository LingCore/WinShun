"""Run the binaries together. --native uses a private IFileSaveDialog on the idle desktop."""
import datetime
import json
import pathlib
import subprocess
import sys
import time
import uuid

root = pathlib.Path(sys.argv[1]).resolve(strict=True)
native = sys.argv[2:] == ["--native"]
if native:
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
    from test import user_is_away
    if not user_is_away():
        sys.exit("Desktop in use, retry when idle")
run = root / ("sample-" + uuid.uuid4().hex)
(run / "diagnostics").mkdir(parents=True)
desktop = "-" if native else "WinShun-dialog-" + uuid.uuid4().hex
now = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
events = [
    ("dialog-move-skipped", {"how": "auto", "why": "hung", "program": "msedge.exe"}),
    ("dialog-move", {"how": "bar-folder", "addr_step": "text-mismatch", "name_err": 5, "path": "PRIVATE_PATH"}),
    ("dialog-move", {"how": "hotkey", "via": "addr", "went": True, "program": "PRIVATE_PROGRAM"}),
    ("app-message", {"message": "PRIVATE_MESSAGE"}),
]
(run / "WinShun.ini").write_text("[Launcher]\nDialogBar=true\nDialogBarExcludedApps=msedge.exe,PRIVATE_APP\n")
(run / "diagnostics/events.jsonl").write_text(
    "\n".join(json.dumps(dict(time=now, event=event, details=details)) for event, details in events)
    + "\n{malformed PRIVATE_PATH\n", encoding="utf-8")

def start(name, *args):
    return subprocess.Popen([root / "testscope.exe", "run", "20", desktop, run / (name + ".log"), "--",
                             root / ("WinShunDialog" + name + ".exe"), *args])

report = start("Report", "--sample", run)
time.sleep(0.45)
fixture = start("Fixture") if native else start("Fixture", "--isolated")
results = (fixture.wait(), report.wait())
assert results == (0, 0), results
file, = run.glob("WinShun-dialog-*.txt")
text = file.read_text(encoding="utf-8-sig")
for word in ("PRIVATE_", "SECRET", str(run), "app-message"):
    assert word not in text, word
for word in ('"host":"fixture"', '"band":true', '"name":{', '"answered":true', '"answered":false',
             "hidden_or_closed", '"edge_listed":true', "matching_events=3", '"why":"hung"',
             '"addr_step":"text-mismatch"', '"name_err":5', '"via":"addr"'):
    assert word in text, word
print("PASS:", "native Save As" if native else "isolated fixture",
      "stalled/responsive, closed, settings, event filters and privacy.", file)
