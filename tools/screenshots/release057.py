"""Capture the 0.57.0 previews and export the poster they add.

New poster:
- docs/images/local-model.jpg: 本地模型's card in 设置 › 插件, ready, with
  和它对话 and 复制接口地址 and the choice of models (本地模型 1.1.0). From
  --preview-plugins --real winshun.localmodel: the plugin as built
  (library-plugins) run by a real host in the preview's own profile, its
  card saying what the plugin itself reports. The chat model and the
  embedding model count as downloaded through sparse files of their sizes
  (never loaded), and the plugin gets a port of its own, so a Win顺 that
  runs keeps its own 本地模型. The "model" run opens the model menu.

Pausing the content index and building it only while the PC is idle get
no poster: a row under a switch, and behaviour.

Taken from the release build's WinShun.exe, --scale 2 --renderer d3d11 and
QT_FONT_DPI=96, into a fresh --work directory. Qt's bin folder must be on
PATH when WinShun.exe runs from a build folder.

  python -I tools/screenshots/release057.py --exe build/release/WinShun.exe --work build/poster057/work --capture-only
  # look at <work>/card.png and <work>/model.png, then
  python -I tools/screenshots/release057.py --work build/poster057/work --export-only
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
    ("card.png", "--preview-plugins", REAL),
    ("model.png", "--preview-plugins", [*REAL, "--open-choice", "model"]),
)

SOURCES = {
    "local-model": ("L-local-model", "model.png", 1660),  # down to the card's section, not the library below
}

POSTERS = (
    ("local-model", "L-local-model", "本地模型，[内容不出本机]", "翻译、AI 词典、按意思找离线用 · 也能在浏览器里和它对话"),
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
