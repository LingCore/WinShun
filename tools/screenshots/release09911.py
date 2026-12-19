"""Capture the 0.99.11 windows and export the posters this release adds.

New: boxes that line up with each other, crop marks that can be seen. Rendered at 2x
(--renderer d3d11, QT_FONT_DPI=96, isolated TEMP):

  capture  WinShunCapture.exe --preview-capture-tools <work>/capture/align --edit-window --align
           WinShunCapture.exe --preview-capture-tools <work>/capture/crop --edit-window --crop

Usage:
  python tools/screenshots/release09911.py --capture build/release/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09911-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "mark-align": ("L-mark-align", "capture/align/edit-align-draw.png", 0),
    "edit-crop": ("L-edit-crop", "capture/crop/edit-crop-near.png", 0),
}

POSTERS = (
    ("mark-align", "L-mark-align", "截图标注，[自动对齐]", "靠近别的框就对齐、变得一样大 · 按住 Alt 不对齐"),
    ("edit-crop", "L-edit-crop", "编辑图片，[拖边就裁剪]", "四角和四边有粗标记，拖住它就能裁"),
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
        app = ["--app-dir", str(args.app_dir.resolve())]
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("align", "--preview-capture-tools", ["--edit-window", "--align", *app]),
            ("crop", "--preview-capture-tools", ["--edit-window", "--crop", *app]),
        ))
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()