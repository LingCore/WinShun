"""Render the 0.92.0 poster from a real 2x capture of the new build.

WinShun --preview-results <work>/raw/pie2 --drop-pie-picking --renderer d3d11 --scale 2   (QT_FONT_DPI=96)
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
import poster_pipeline


SOURCES = {
    "pie-picked": ("L-pie-picked", "raw/pie2/droppie-picking.png", 0),
}

POSTERS = (
    ("pie-picked", "L-pie-picked", "选中文件，[点一下归位]", "快捷键或手势呼出圆盘 · 点一下文件夹就移过去"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    poster_pipeline.export_posters(parser.parse_args().work, SOURCES, POSTERS)
