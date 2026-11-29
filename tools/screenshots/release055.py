"""Capture the 0.55.0 settings page and export the poster it adds.

New poster:
- docs/images/plugin-favorites.jpg: 收藏夹 listing the official plugins'
  functions kept as favorites (截图翻译, 识别屏幕文字, 贴图 from Screenshot
  and recording, 现在小休, 全部取消置顶, 打开上次的标签页), each with its
  plugin's own title and icon, "插件功能 · <plugin>" under it and a keyword
  of its own. The --plugin-favorite run swaps the fixture's favorites
  (this PC's temporary folder and the exe's own path) out for these while it
  takes the picture, and puts them back after.

The new favorites are kept with a right click on the plugin's row in the
search box; that live path needs the plugins installed and is not shot here.
The automatic letter jump delay (#511) is one number box under 字母直达 and
gets no poster.

It comes from --preview-settings --plugin-favorite: the real SettingsWindow
and FavoritesSettings over a temporary profile (TEMP points into the work
folder), off the screen. Taken from the release build's WinShun.exe,
--scale 2 --renderer d3d11 and QT_FONT_DPI=96, into a fresh --work
directory. Qt's bin folder must be on PATH when WinShun.exe runs from a
build folder.

  python -I tools/screenshots/release055.py --exe build/release/WinShun.exe --work build/poster055/work --capture-only
  # look at <work>/favorites/plugin-favorites-poster.png, then
  python -I tools/screenshots/release055.py --work build/poster055/work --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
# python -I leaves the script's own folder off sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline

RUNS = (
    ("favorites", "--preview-settings", ["--plugin-favorite"]),
)

SOURCES = {
    "plugin-favorites": ("L-plugin-favorites", "favorites/plugin-favorites-poster.png", None),
}

POSTERS = (
    ("plugin-favorites", "L-plugin-favorites", "插件的功能，[收藏起来]", "截图翻译、现在小休、全部取消置顶 · 点一下就用"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.exe:
            parser.error("--capture-only needs --exe")
        if args.work.resolve().exists():
            parser.error("--work must be a fresh directory")
        poster_pipeline.capture_previews(args.exe, args.work, RUNS)
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
