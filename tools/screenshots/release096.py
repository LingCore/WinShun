"""Capture the 0.96.0 windows and export the posters this release adds.

New: web addresses among the favorites, the result menu's "Stop searching the
folder it is in", and the bar that says a result list is a guess. Each shot is a
real 2x render of the release build's own windows (--preview-*, isolated profile
and TEMP, --renderer d3d11, QT_FONT_DPI=96):

  web      WinShun.exe --preview-settings <work>/web --web-favorites
  exclude  WinShun.exe --preview-results <work>/exclude --exclude-folder-menu
  approx   WinShun.exe --preview-results <work>/approx --approximate-note

  python tools/screenshots/release096.py --exe <build>/WinShun.exe --work build/release096-shots --capture-only
  # look at the raw pictures, then
  python tools/screenshots/release096.py --exe <build>/WinShun.exe --work build/release096-shots --export-only

The favorites page shows the stand-in rows of the preview (an app of this
checkout, folders under %TEMP%): only the web rows and the buttons above them
are cut out. The result list's rows are the preview's own files under the
isolated %TEMP%, so the menu alone is used for the folder exclusion.
"""
import argparse
from pathlib import Path
import sys

from PIL import Image

sys.dont_write_bytecode = True

import poster_pipeline

RUNS = (
    ("web", "--preview-settings", ["--web-favorites"]),
    ("exclude", "--preview-results", ["--exclude-folder-menu"]),
    ("approx", "--preview-results", ["--approximate-note"]),
)

SOURCES = {
    "web-favorites": ("L-web-favorites", "web-favorites-piece.png", 0),
    "exclude-folder": ("L-exclude-folder", "exclude-folder-piece.png", 0),
    "guess-note": ("L-guess-note", "guess-note-piece.png", 0),
}

POSTERS = (
    ("web-favorites", "L-web-favorites", "收藏夹，[也能放网址]", "粘贴网址，或把浏览器里的链接拖进来 · 像浏览器的收藏夹"),
    ("exclude-folder", "L-exclude-folder", "不想再看到，[右键排除]", "不再搜那个文件夹 · 可以撤销，也可以改成上一级"),
    ("guess-note", "L-guess-note", "猜的结果，[会说明白]", "没找到时，排出来的是相近的 · 上面有一条醒目的提示"),
)


def cut(shot: Path, boxes, out: Path, gap: int = 40) -> None:
    """Cut `boxes` out of the picture at `shot` into cards one over the other."""
    with Image.open(shot) as image:
        cards = [poster_pipeline.art.screen_piece(image.convert("RGBA").crop(box), radius=20) for box in boxes]
    sheet = Image.new("RGBA", (max(c.width for c in cards), sum(c.height for c in cards) + gap * (len(cards) - 1)))
    y = 0
    for card in cards:
        sheet.alpha_composite(card, (0, y))
        y += card.height + gap
    sheet.save(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    parser.add_argument("--box", action="append", default=[], metavar="NAME:x0,y0,x1,y1",
                        help="a crop box for web, exclude or approx, in pixels of the raw picture (repeatable per name)")
    args = parser.parse_args()
    if args.capture_only:
        if args.work.resolve().exists():
            parser.error("--work must be a fresh directory")
        poster_pipeline.capture_previews(args.exe, args.work, RUNS)
        return
    boxes = {}
    for entry in args.box:
        name, _, numbers = entry.partition(":")
        boxes.setdefault(name, []).append(tuple(int(n) for n in numbers.split(",")))
    work = args.work
    cut(work / "web/web-favorites.png", boxes["web"], work / "web-favorites-piece.png")
    cut(work / "exclude/exclude-menu.png", boxes["exclude"], work / "exclude-folder-piece.png")
    cut(work / "approx/approximate-note-reading.png", boxes["approx"], work / "guess-note-piece.png")
    poster_pipeline.export_posters(work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
