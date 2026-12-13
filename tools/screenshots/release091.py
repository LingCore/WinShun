"""Render the 0.91.0 poster from a real 2x capture of the new build.

WinShunCapture --preview-capture-tools <work>/raw/capture --edit-window --eraser --scale 2 --renderer d3d11   (QT_FONT_DPI=96)
"""

import argparse
from pathlib import Path
import sys

from PIL import Image

sys.dont_write_bytecode = True
import poster_pipeline


SOURCES = {
    "eraser": ("L-eraser", "eraser.png", 0),
}

POSTERS = (
    ("eraser", "L-eraser", "标注画错了，[一擦就掉]", "橡皮擦按 X · 点一下或划过就删 · 也能清除全部"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    work = parser.parse_args().work
    # The editing window below its title bar: the toolbar with the eraser lit,
    # the marked-up picture, and 清除全部 under it.
    with Image.open(work / "raw/capture/edit-window.png") as shot:
        sheet = poster_pipeline.art.screen_piece(shot.crop((0, 92, shot.width, shot.height)), radius=24)
    sheet.save(work / "eraser.png")
    poster_pipeline.export_posters(work, SOURCES, POSTERS)
