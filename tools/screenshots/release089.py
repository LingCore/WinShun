"""Render the 0.89.0 posters from real 2x captures of the new build.

WinShun --preview-settings <work>/raw/settings --renderer d3d11 --scale 2   (QT_FONT_DPI=96)
<work>/raw/dict.png: the launcher itself at 2x (QT_SCALE_FACTOR over the display's
scale), an isolated --profile whose zero-code plugin lists a dictionary entry's rows.
"""

import argparse
from pathlib import Path
import sys

from PIL import Image

sys.dont_write_bytecode = True
import poster_pipeline


def stack(path: Path, pieces, out: Path, gap: int = 40) -> None:
    """Cut `pieces` (boxes) out of the picture at `path` into cards one over the other."""
    with Image.open(path) as image:
        cards = [poster_pipeline.art.screen_piece(image.crop(box), radius=20) for box in pieces]
    sheet = Image.new("RGBA", (max(c.width for c in cards), sum(c.height for c in cards) + gap * (len(cards) - 1)))
    y = 0
    for card in cards:
        sheet.alpha_composite(card, (0, y))
        y += card.height + gap
    sheet.save(out)


SOURCES = {
    "dictionary": ("L-dictionary", "dictionary.png", 0),
    "live-refresh": ("L-live-refresh", "live-refresh.png", 0),
    "arke-preview": ("L-arke-preview", "arke-preview.png", 0),
}

POSTERS = (
    ("dictionary", "L-dictionary", "查单词[不用联网]", "翻译插件带离线词典 · 打 dict 加单词"),
    ("live-refresh", "L-live-refresh", "结果列表[自己刷新]", "窗口开着时 · 新建、改名、删除的文件直接反映出来"),
    ("arke-preview", "L-arke-preview", "Arke 里[按空格预览]", "接一次 · 用 Win顺 的预览窗口看文件"),
)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    work = parser.parse_args().work
    with Image.open(work / "raw/dict.png") as shot:
        # Three pixels in: the window's rectangle takes in a sliver of what is behind it.
        inner = shot.crop((3, 3, shot.width - 3, shot.height - 3))
        poster_pipeline.art.screen_piece(inner, radius=16).save(work / "dictionary.png")
    stack(work / "raw/settings/p04-t1.png", ((500, 4814, 1800, 5590),), work / "live-refresh.png")
    stack(work / "raw/settings/p05-t1.png", ((500, 385, 1800, 740), (500, 1440, 1800, 1800)), work / "arke-preview.png")
    poster_pipeline.export_posters(work, SOURCES, POSTERS)
