"""Capture the 0.99.9 windows and export the posters this release adds.

New: tapered arrows (straight, polyline, curved, hollow) and click-to-bend smooth
multi-node spline curves in screenshot annotation. Rendered at 2x with the release
build's own capture plugin (--preview-capture-tools, isolated TEMP, --renderer d3d11,
QT_FONT_DPI=96):

  capture  WinShunCapture.exe --preview-capture-tools <work>/capture

Usage:
  python tools/screenshots/release0999.py --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --work build/release0999-shots --capture-only
  # inspect raw pictures, then
  python tools/screenshots/release0999.py --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --work build/release0999-shots --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "arrow-tapered": ("L-arrow-tapered", "capture/arrow-tapered.png", 0),
    "arrow-spline": ("L-arrow-spline", "capture/arrow-spline.png", 0),
}

POSTERS = (
    ("arrow-tapered", "L-arrow-tapered", "截图标注，[新增渐宽箭头]", "由细渐宽燕尾造型 · 支持直线、折线、曲线与空心轮廓"),
    ("arrow-spline", "L-arrow-spline", "曲线标注，[逐点画 S 形弯折]", "单击加节点实时平滑弯曲 · 双击或右键结束，画完仍可调"),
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
        if args.work.resolve().exists():
            parser.error("--work must be a fresh directory")
        runs = (
            ("capture", "--preview-capture-tools", ["--app-dir", str(args.app_dir.resolve())]),
        )
        poster_pipeline.capture_previews(args.capture, args.work, runs)
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
