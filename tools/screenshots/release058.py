"""Capture the 0.58.0 previews and export the posters they change.

Posters made again:
- docs/images/plugin-library.jpg: 设置 › 插件 › 插件库 ordered by installs,
  the row of kinds under the filter and the count by each name. From
  --preview-plugins --gallery-check: the production gallery and tiles with
  the preview's own made-up list (lingcore.* plugins, counts and dates of
  its own), clicked through as a user does. The poster is the 插件库 section
  of the picture as it opens (all kinds, the most installed first), cut out
  with 40 px of the page above and below (LIBRARY_ROWS, measured on the
  card's 1 px edges at --scale 2).
- docs/images/local-model.jpg: 本地模型's card with 开始对话 beside the
  model box (本地模型 1.2.0). From --preview-plugins --real
  winshun.localmodel: the plugin as built (library-plugins) run by a real
  host in the preview's own profile. The chat model and the embedding model
  count as downloaded through sparse files of their sizes (never loaded),
  and the plugin gets a port of its own, so a Win顺 that runs keeps its own
  本地模型.

The keyword in any scope, the save dialog's 转到所在文件夹（保留文件名）, the
long screenshot past the memory budget and the softer pin shadow get no
poster: behaviour, a menu entry and a few pixels.

Taken from the release build's WinShun.exe, --scale 2 --renderer d3d11 and
QT_FONT_DPI=96, into a fresh --work directory. Qt's bin folder must be on
PATH when WinShun.exe runs from a build folder.

  python -I tools/screenshots/release058.py --exe build/release058/WinShun.exe --work build/poster058/work --capture-only
  # look at the pictures in <work>, then
  python -I tools/screenshots/release058.py --work build/poster058/work --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
# python -I leaves the script's own folder off sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline

PLUGIN = "winshun.localmodel"
REAL = [
    "--real", PLUGIN,
    "--plugin-file", f"{PLUGIN}/models/Qwen3.5-2B-Q4_K_M.gguf=1280835840",
    "--plugin-file", f"{PLUGIN}/models/Qwen3-Embedding-0.6B-Q8_0.gguf=639150592",
    "--plugin-setting", f"{PLUGIN}/port=39381",
]

# --preview-plugins takes the picture's file name where the others take a folder.
RUNS = (
    ("library.png", "--preview-plugins", ["--gallery-check"]),
    ("card.png", "--preview-plugins", REAL),
)

LIBRARY_ROWS = (1898, 3782)  # library.png: the 插件库 card's edges at 1938 and 3741, 40 px of page around

SOURCES = {
    "plugin-library": ("L-plugin-library", "library-section.png", 0),
    "local-model": ("L-local-model", "card.png", 1640),  # the card ends at 1599: 40 px of page, not the library below
}

POSTERS = (
    ("plugin-library", "L-plugin-library", "插件库，[装的人多的在前]", "按安装量排序 · 分类筛选 · 卡片上写着装了多少次"),
    ("local-model", "L-local-model", "本地模型，[一键开始对话]", "选 Qwen，下载完自动打开聊天页 · 内容不出本机"),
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
    from PIL import Image

    with Image.open(args.work / "library.png") as page:
        page.crop((0, LIBRARY_ROWS[0], page.width, LIBRARY_ROWS[1])).save(args.work / "library-section.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
