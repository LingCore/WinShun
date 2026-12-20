"""Capture the 0.99.12 windows and export the posters this release adds.

New: opacity for pen/arrow/line and light fill (#793), collapsing the second toolbar
row by default (#796). Rendered at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP):

  capture  WinShunCapture.exe --preview-capture-tools <work>/capture/opacity --edit-window --opacity
           WinShunCapture.exe --preview-capture-tools <work>/capture/toolbar --toolbar-drag

Usage:
  python tools/screenshots/release09912.py --capture build/release/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09912-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

SOURCES = {
    "mark-opacity": ("L-mark-opacity", "capture/opacity/edit-opacity.png", 0),
    "toolbar-fold": ("L-toolbar-fold", "toolbar-fold.png", 0),
}

POSTERS = (
    ("mark-opacity", "L-mark-opacity", "截图标注，[可调透明度]", "画笔、箭头、直线和淡色填充都能调，不再盖住下面的字"),
    ("toolbar-fold", "L-toolbar-fold", "截图工具条，[第二行可收起]", "平时只留第一行，点末尾箭头按需展开 · 默认关，自己打开"),
)

# Selection and single-row folded toolbar (with the expand chevron) on the 1120 x 620 screen,
# excluding the probe banner above and the magnifier on the right.
FOLD_CROP = (135, 75, 932, 448)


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
        app = ["--app-dir", str(args.app_dir.resolve())]
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("opacity", "--preview-capture-tools", ["--edit-window", "--opacity", *app]),
            ("toolbar", "--preview-capture-tools", ["--toolbar-drag", *app]),
        ))
        return
    with Image.open(args.work / "capture/toolbar/toolbar-row2-folded.png") as screen:
        scale = screen.width / 1120
        screen.crop([round(edge * scale) for edge in FOLD_CROP]).save(args.work / "toolbar-fold.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
