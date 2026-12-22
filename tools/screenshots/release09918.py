r"""Capture the 0.99.18 windows and export the posters this release adds.

New: 最近修改 from chosen folders, sums answered where they are selected, and the format
screenshots are saved as. All off the screen at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated
TEMP) with the previews' own made-up settings; each poster shows the rows it is about.

Usage:
  python tools/screenshots/release09918.py --exe build/release/WinShun.exe --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09918-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

# The rows shown of each raw picture (left, top, right, bottom, in its pixels).
ROWS = {
    "newest-folders": ("app/settings/p04-t1.png", (516, 1891, 1781, 2585)),
    "selected-sum": ("app/tools.png", (88, 414, 1713, 1174)),
    "save-format": ("capture/settings/capture-settings-2.png", (52, 3242, 1388, 4083)),
}

SOURCES = {name: (f"L-{name}", f"rows/{name}.png", 0) for name in ROWS}

POSTERS = (
    ("newest-folders", "L-newest-folders", "最近修改，[只看这几处]", "下载、桌面、微信收到的文件，点一下就加上"),
    ("selected-sum", "L-selected-sum", "选中算式，[一按就出结果]", "在哪里打的字，结果就写在哪里，不用开计算器"),
    ("save-format", "L-save-format", "截图存成 WebP，[小得多]", "文字截图一点不变，大约比 PNG 小一半"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, help="path to the build's WinShun.exe (with --capture-only)")
    parser.add_argument("--capture", type=Path, help="path to WinShunCapture.exe (with --capture-only)")
    parser.add_argument("--app-dir", type=Path, help="folder with Qt DLLs and qml/ for WinShunCapture (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.exe and args.capture and args.app_dir):
            parser.error("--capture-only needs --exe, --capture and --app-dir")
        icons = "Windows has no picture for file"  # of the preview's made-up programs
        poster_pipeline.capture_previews(args.exe, args.work / "app", (
            ("settings", "--preview-settings", ["--page", "4", "--preferred-folders"]),
            ("tools.png", "--preview-plugins", ["--real", "winshun.tools"]),
        ), accepted_codes=tuple(range(1, 101)), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING, icons))
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("settings", "--preview-capture-settings", ["--groups", "--save-format", "webp", "--app-dir", str(args.app_dir.resolve())]),
        ))
        return
    rows = args.work / "rows"
    rows.mkdir(exist_ok=True)
    for name, (raw, box) in ROWS.items():
        with Image.open(args.work / raw) as image:
            image.crop(box).save(rows / f"{name}.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
