r"""Capture the 0.99.27 windows and export the posters this release adds or updates.

New / updated:
- Clipboard orthogonal content-type filter beside group tabs: adds clipboard-type-filter.jpg.
- Capture OCR active non-Chinese language warning & one-click switch back (winshun.capture 1.8.1, #861): adds ocr-language-switch.jpg.
- Capture OCR direct URL opening ("打开网址") for recognized links and bare domains (winshun.capture 1.8.1): adds ocr-open-url.jpg.

All off the screen at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the
previews' own made-up data.

Usage:
  python tools/screenshots/release09927.py --exe build/release/WinShun.exe --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir dist/release09926/WinShun --work build/release09927-shots --capture-only
  # inspect raw pictures, adjust if needed, then run with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "clipboard-type-filter": ("L-clipboard-type-filter", "app/clipboard-clear/clipboard-type-filter.png", 0),
    "ocr-language-switch": ("L-ocr-language-switch", "capture/ocr-pictures/ocr-picture-other-language.png", 0),
    "ocr-open-url": ("L-ocr-open-url", "capture/ocr-translation/ocr-url.png", 0),
}

POSTERS = (
    ("clipboard-type-filter", "L-clipboard-type-filter", "剪贴板[分组与类型]分离筛选", "顶栏专注分组，右侧按文本、链接、图片、文件组合筛选"),
    ("ocr-language-switch", "L-ocr-language-switch", "截图 OCR [一键换回中英文]", "非中英文语言包活跃时高亮提醒，点一下立即切换重读"),
    ("ocr-open-url", "L-ocr-open-url", "识别文字[直开网址]", "认出完整链接或无协议域名，按钮自动变为打开网址"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, help="path to the build's WinShun.exe (with --capture-only)")
    parser.add_argument("--capture", type=Path, help="path to WinShunCapture.exe (with --capture-only)")
    parser.add_argument("--app-dir", type=Path, help="deployed folder with Qt DLLs and qml/ (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.exe and args.capture and args.app_dir):
            parser.error("--capture-only needs --exe, --capture and --app-dir")
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("ocr-pictures", "--preview-ocr", ["--pictures", "--app-dir", str(args.app_dir.resolve())]),
            ("ocr-translation", "--preview-ocr", ["--translation", "--app-dir", str(args.app_dir.resolve())]),
        ), accepted_codes=(0, 2), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        poster_pipeline.capture_previews(args.exe, args.work / "app", (
            ("clipboard-clear", "--preview-results", ["--clipboard-clear"]),
        ), accepted_codes=(0, 2, 4), known_warnings=(
            poster_pipeline.KNOWN_FRAME_WARNING,
            "propagateSizeHints",
        ))
        return

    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
