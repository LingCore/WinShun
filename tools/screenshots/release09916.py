"""Capture the 0.99.16 window and export the poster this release adds.

New: 拼图 (#802), screenshots and pins laid out as one picture. The 拼图 window off the
screen at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP), with the preview's own
three made-up screenshots (a notice, a chat, a table) down the left edge:

  capture  WinShunCapture.exe --preview-capture-tools <work>/capture/collage --collage

Usage:
  python tools/screenshots/release09916.py --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09916-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "collage": ("L-collage", "capture/collage/collage-down.png", 0),
}

POSTERS = (
    ("collage", "L-collage", "几张截图，[拼成一张]", "按 Alt+D 加进来，竖着排横着排，留白和背景随你调"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--capture", type=Path, required=True, help="path to WinShunCapture.exe")
    parser.add_argument("--app-dir", type=Path, help="folder with Qt DLLs and qml/ for WinShunCapture (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.app_dir:
            parser.error("--capture-only needs --app-dir")
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("collage", "--preview-capture-tools", ["--collage", "--app-dir", str(args.app_dir.resolve())]),
        ))
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
