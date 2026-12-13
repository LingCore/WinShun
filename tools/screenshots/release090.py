"""Render the 0.90.0 poster from a real 2x capture of the new build.

WinShun --preview-results <work>/raw/hotkey --row-hotkey --renderer d3d11 --scale 2   (QT_FONT_DPI=96)
"""

import argparse
from pathlib import Path
import sys

from PIL import Image

sys.dont_write_bytecode = True
import poster_pipeline


SOURCES = {
    "row-hotkey": ("L-row-hotkey", "row-hotkey.png", 0),
}

POSTERS = (
    ("row-hotkey", "L-row-hotkey", "结果上[直接录快捷键]", "右键“设置全局快捷键…” · 在那一行按下就生效"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    work = parser.parse_args().work
    # The search box with the row being recorded, and the footer that says
    # for what: the probe's other row (a stand-in app) is left out.
    with Image.open(work / "raw/hotkey/row-hotkey-recording.png") as shot:
        top = poster_pipeline.art.screen_piece(shot.crop((0, 0, shot.width, 262)), radius=20)
        footer = poster_pipeline.art.screen_piece(shot.crop((0, shot.height - 74, shot.width, shot.height)), radius=20)
    sheet = Image.new("RGBA", (top.width, top.height + footer.height + 40))
    sheet.alpha_composite(top, (0, 0))
    sheet.alpha_composite(footer, (0, top.height + 40))
    sheet.save(work / "row-hotkey.png")
    poster_pipeline.export_posters(work, SOURCES, POSTERS)
