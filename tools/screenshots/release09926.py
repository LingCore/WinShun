r"""Capture the 0.99.26 windows and export the posters this release adds or updates.

New / updated:
- Visual Pin history overview (winshun.capture 1.8.0, #868): adds pin-history.jpg.
- Markdown preview with collapsible heading outline sidebar and fenced code block
  syntax highlighting (#843): updates markdown-preview.jpg.
- Traditional Chinese (zh_TW) UI across WinShun, official plugins, and Explorer
  context menu (#872): adds traditional-chinese.jpg.

All off the screen at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the
previews' own made-up data.

Usage:
  python tools/screenshots/release09926.py --exe build/release/WinShun.exe --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir dist/release09926-stage/WinShun --work build/release09926-shots --capture-only
  # inspect raw pictures, adjust if needed, then run with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "pin-history": ("L-pin-history", "capture/pin-history/pin-history-list.png", 0),
    "markdown-preview": ("L-markdown-preview", "app/interactions/markdown-code.png", 0),
    "traditional-chinese": ("L-traditional-chinese", "app/settings-tw/search-繁體中文.png", 0),
}

POSTERS = (
    ("pin-history", "L-pin-history", "可视化[历史贴图]总览", "一键恢复或清理关闭的贴图，直达截图、录屏目录"),
    ("markdown-preview", "L-markdown-preview", "Markdown [大纲与高亮]", "左侧可折叠标题目录跳转，代码块自动语法高亮"),
    ("traditional-chinese", "L-traditional-chinese", "原生[繁體中文]介面支援", "主程式、官方外掛與右鍵選單全面適配台灣繁體"),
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
            ("pin-history", "--preview-capture-tools", ["--pin-history", "--app-dir", str(args.app_dir.resolve())]),
        ), accepted_codes=(0, 2), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        poster_pipeline.capture_previews(args.exe, args.work / "app", (
            ("interactions", "--preview-results", ["--preview-interactions"]),
            ("settings-tw", "--preview-settings", ["--traditional", "--page", "2"]),
        ), accepted_codes=(0, 2, 4), known_warnings=(
            poster_pipeline.KNOWN_FRAME_WARNING,
            "propagateSizeHints",
        ))
        return

    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
