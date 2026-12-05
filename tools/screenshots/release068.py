"""The poster 0.68.0 adds: mouse gestures 2.4.0, the wheel at a screen edge (#570).

The gestures plugin's own window (WinShunGesturesEditor.dll, production QML and
models) renders offscreen at 200% with its sample rules
(`WinShunGestures.exe --editor --preview`), page 2 (角落和屏幕边); the poster
shows its 贴着屏幕边滚滚轮 section. Nothing of this computer's is in it; the
window is never shown.

  python tools/screenshots/release068.py --capture-only --work build/release068-shots ^
      --gestures build/release/library-plugins/winshun.gestures/WinShunGestures.exe ^
      --app-dir dist/release068/WinShun
  # look at <work>/gestures/corners.png, then
  python tools/screenshots/release068.py --export-only --work build/release068-shots
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import release062
import shots

SCALE = 2
# (page, width, height) in logical pixels
RENDER = (2, 760, 1240)
# The 贴着屏幕边滚滚轮 section: its heading down to the last row (logical px).
SECTION = (0, 630, 760, 1198)

SOURCES = {
    "gestures-edge-wheel": ("L-gestures-edge-wheel", "gestures/corners.png",
                            tuple(v * SCALE for v in SECTION)),
}

POSTERS = (
    ("gestures-edge-wheel", "L-gestures-edge-wheel", "顶住屏幕边，[滚轮调音量亮度]",
     "鼠标手势 2.4.0 · 每条边向上、向下各做一件事"),
)


def capture(gestures: Path, app_dir: Path, work: Path) -> None:
    if work.exists():
        sys.exit(f"--work must be a fresh directory when capturing: {work}")
    folder = work / "gestures"
    temp = work / "temp"
    folder.mkdir(parents=True)
    temp.mkdir()
    env = {**os.environ, "TEMP": str(temp), "TMP": str(temp), "QT_FONT_DPI": "96"}
    page, width, height = RENDER
    out = folder / "corners.png"
    result = subprocess.run([str(gestures), "--editor", "--preview", str(out), "--page", str(page),
                             "--scale", str(SCALE), "--width", str(width), "--height", str(height),
                             "--app-dir", str(app_dir)],
                            env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
    print("exit code", result.returncode, result.stderr.strip()[-600:], flush=True)
    result.check_returncode()
    (work / "capture.json").write_text(json.dumps({
        "gestures": str(gestures), "gestures_sha256": hashlib.sha256(gestures.read_bytes()).hexdigest(),
        "editor_sha256": hashlib.sha256(gestures.with_name("WinShunGesturesEditor.dll").read_bytes()).hexdigest(),
        "app_dir": str(app_dir), "scale": SCALE, "render": RENDER, "section": SECTION,
    }, indent=2, ensure_ascii=False), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gestures", type=Path)
    parser.add_argument("--app-dir", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.gestures or not args.app_dir:
            parser.error("--capture-only needs --gestures and --app-dir")
        capture(args.gestures.resolve(strict=True), args.app_dir.resolve(strict=True), args.work.resolve())
        return
    release062.SOURCES = SOURCES
    release062.POSTERS = POSTERS
    release062.export_cropped_posters(args.work)


if __name__ == "__main__":
    main()
