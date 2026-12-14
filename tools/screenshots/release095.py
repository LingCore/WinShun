"""Render the 0.95.0 poster from a real 2x capture of the new build.

WinShun --preview-results <work>/raw/md --preview-interactions --renderer d3d11 --scale 2   (QT_FONT_DPI=96)
WinShunGestures --editor --preview <work>/raw/gestures/mouse.png --app-dir <WinShun dir> --renderer d3d11
    --picker menu --click-at 269,174 --height 760 --scale 2
then this with --work <work>.
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
import poster_pipeline


SOURCES = {
    "markdown-preview": ("L-markdown-preview", "raw/md/markdown.png", 0),
    "gestures": ("L-gestures", "raw/gestures/mouse.png", 0),
}

POSTERS = (
    ("markdown-preview", "L-markdown-preview", "Markdown，[按排版看]", "按空格就是排好的版 · 要看源码点一下"),
    ("gestures", "L-gestures", "鼠标手势，[画一下就设好]", "能替你点鼠标、滚滚轮 · 列表拖着排序"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    poster_pipeline.export_posters(parser.parse_args().work, SOURCES, POSTERS)
