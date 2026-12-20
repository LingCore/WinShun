"""Capture the 0.99.13 windows and export the poster this release adds.

New: the toolbar's QR button, there only with a code in the selection. Rendered
at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP):

  capture  WinShunCapture.exe --preview-capture-tools <work>/capture/code --code-button <work>/qr.png

Usage:
  python tools/screenshots/release09913.py --capture build/release/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09913-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import cv2
from PIL import Image

import poster_pipeline

SOURCES = {
    "capture-qr": ("L-capture-qr", "capture-qr.png", 0),
}

POSTERS = (
    ("capture-qr", "L-capture-qr", "二维码按钮，[有码才出现]", "选好区域自动认码，点一下就读；没有码就不占地方"),
)

# The selection with the tip on the code, and both rows of the toolbar, on the 1120 x 720 screen.
CODE_CROP = (140, 70, 1120, 540)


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
        args.work.mkdir(parents=True, exist_ok=True)
        code = (args.work / "qr.png").resolve()
        modules = cv2.QRCodeEncoder_create().encode("https://winshun.example/market")
        larger = cv2.resize(modules, None, fx=16, fy=16, interpolation=cv2.INTER_NEAREST)
        Image.fromarray(larger).save(code)
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("code", "--preview-capture-tools", ["--code-button", str(code), "--app-dir", str(args.app_dir.resolve())]),
        ))
        return
    with Image.open(args.work / "capture/code/code-tip.png") as screen:
        scale = screen.width / 1120
        screen.crop([round(edge * scale) for edge in CODE_CROP]).save(args.work / "capture-qr.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
