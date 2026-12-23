r"""Capture the 0.99.20 windows and export the posters this release adds.

New: named program groups with single-program override in Mouse gestures (#826),
3x3 window resize and customizable move/resize combos (#829), and choosing what
the pin shortcut pins (all / no text / screenshots only, #828). All off the screen
at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the previews' own
made-up settings.

Usage:
  python tools/screenshots/release09920.py --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --gestures build/release/library-plugins/winshun.gestures/WinShunGestures.exe --app-dir <a deployed Win顺> --work build/release09920-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

# The rows shown of cropped raw pictures (left, top, right, bottom, in its pixels).
ROWS = {
    "gestures-window-resize": ("raw/gestures-resize.png", (50, 1096, 1470, 1960)),
    "pin-source": ("raw/capture-settings/capture-settings-4.png", (50, 1238, 1390, 2022)),
}

SOURCES = {
    "gestures-groups": ("L-gestures-groups", "raw/gestures-groups.png", 0),
    "gestures-window-resize": ("L-gestures-window-resize", "rows/gestures-window-resize.png", 0),
    "pin-source": ("L-pin-source", "rows/pin-source.png", 0),
}

POSTERS = (
    ("gestures-groups", "L-gestures-groups", "鼠标手势，[按分组批量管]", "浏览器放进同一组共用规则，单个程序照样单独覆盖"),
    ("gestures-window-resize", "L-gestures-window-resize", "拖动窗口，[移动和调大小]", "九宫格分区缩放，修饰键和鼠标键随你配，Esc 还原"),
    ("pin-source", "L-pin-source", "贴图快捷键，[选你要贴的]", "全部、不贴文字，或只找回历史截图，不碰剪贴板"),
)


def _run_gestures(exe: Path, app_dir: Path, out_png: Path, extra: list[str]) -> None:
    out_png.parent.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, QT_FONT_DPI="96")
    cmd = [
        str(exe.resolve()), "--editor",
        "--app-dir", str(app_dir.resolve()),
        "--preview", str(out_png.resolve()),
        "--renderer", "d3d11", "--scale", "2",
        *extra,
    ]
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode != 0:
        raise RuntimeError(f"WinShunGestures preview failed ({proc.returncode}): {proc.stdout}\n{proc.stderr}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--capture", type=Path, help="path to WinShunCapture.exe (with --capture-only)")
    parser.add_argument("--gestures", type=Path, help="path to WinShunGestures.exe (with --capture-only)")
    parser.add_argument("--app-dir", type=Path, help="folder with Qt DLLs and qml/ (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.capture and args.gestures and args.app_dir):
            parser.error("--capture-only needs --capture, --gestures and --app-dir")
        raw = args.work / "raw"
        _run_gestures(args.gestures, args.app_dir, raw / "gestures-groups.png", ["--page", "3", "--height", "860"])
        _run_gestures(args.gestures, args.app_dir, raw / "gestures-resize.png",
                      ["--page", "4", "--on", "altDrag,altResize", "--height", "1180"])
        poster_pipeline.capture_previews(args.capture, raw, (
            ("capture-settings", "--preview-capture-settings", ["--groups", "--app-dir", str(args.app_dir.resolve())]),
        ))
        return
    rows = args.work / "rows"
    rows.mkdir(exist_ok=True)
    for name, (raw_rel, box) in ROWS.items():
        with Image.open(args.work / raw_rel) as image:
            image.crop(box).save(rows / f"{name}.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
