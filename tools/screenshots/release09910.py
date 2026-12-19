"""Capture the 0.99.10 windows and export the posters this release adds.

New: folders listed first, similar toolbar buttons in one place, a wide picture over
the words read from it. Rendered at 2x by the build's own programs (--renderer d3d11,
QT_FONT_DPI=96, isolated TEMP); the one in the build folder itself has the words' reader beside it:

  main     WinShun.exe --preview-results <work>/main/folders --preferred-folders
  capture  WinShunCapture.exe --preview-capture-tools <work>/capture/families --families
           WinShunCapture.exe --preview-ocr <work>/capture/ocr --pictures

Usage:
  python tools/screenshots/release09910.py --exe build/release/WinShun.exe --capture build/release/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09910-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

SOURCES = {
    "folders-first": ("L-folders-first", "main/folders/preferred-folders-with.png", 0),
    "toolbar-families": ("L-toolbar-families", "toolbar-families.png", 0),
    "ocr-wide": ("L-ocr-wide", "capture/ocr/ocr-picture-wide-selected.png", 0),
}

POSTERS = (
    ("folders-first", "L-folders-first", "常用的文件夹，[排在最前]", "设置里加上这些文件夹，里面找到的先列出来"),
    ("toolbar-families", "L-toolbar-families", "截图工具条，[同类合一起]", "鼠标停上去就展开，点哪个用哪个 · 默认关，自己打开"),
    ("ocr-wide", "L-ocr-wide", "识别文字，[上下对照]", "原图在上不缩小，文字在下，选中一处两边都标出"),
)

TOOLBAR = (120, 300, 1000, 620)  # of the 1120 x 800 screen: the toolbar with its open list


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, required=True, help="path to WinShun.exe of the build folder")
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
        poster_pipeline.capture_previews(args.exe, args.work / "main", (("folders", "--preview-results", ["--preferred-folders"]),))
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("families", "--preview-capture-tools", ["--families", *app]),
            ("ocr", "--preview-ocr", ["--pictures", *app]),
        ))
        return
    with Image.open(args.work / "capture/families/families-below-2-shapes.png") as screen:
        scale = screen.width / 1120
        screen.crop([round(edge * scale) for edge in TOOLBAR]).save(args.work / "toolbar-families.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
