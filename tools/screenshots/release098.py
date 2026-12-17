"""Capture the 0.98.0 windows and export the posters this release adds.

New: structured table preview for spreadsheets and CSV files in the search panel's
Content pane (smart sticky header, empty column pruning, hit-column indicator, Excel
date formatting). Rendered at 2x with the release build's own window (--preview-results,
isolated profile and TEMP, --renderer d3d11, QT_FONT_DPI=96):

  content  WinShun.exe --preview-results <work>/content --content-pane

Usage:
  python tools/screenshots/release098.py --exe build/release/WinShun.exe --work build/release098-shots --capture-only
  # inspect raw pictures, then
  python tools/screenshots/release098.py --exe build/release/WinShun.exe --work build/release098-shots --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "table-preview": ("L-table-preview", "content/table-rich-hits.png", 0),
}

POSTERS = (
    ("table-preview", "L-table-preview", "表格文件，[直接按行列预览]", "自动识别表头 · 切换工作表 · 高亮命中单元格"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if args.work.resolve().exists():
            parser.error("--work must be a fresh directory")
        runs = (
            ("content", "--preview-results", ["--content-pane"]),
        )
        poster_pipeline.capture_previews(args.exe, args.work, runs)
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
