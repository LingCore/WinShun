"""The poster of 0.72.0: the picture beside its words in the Recognize text window. New.

docs/images/ocr-picture.jpg comes from the capture plugin's own check,
--preview-ocr --picture: the real OcrPanel off the screen, a picture drawn
by the check and read for real by the enhanced OCR in --ocr-dir, the words
selected at the right marked on the picture (ocr-picture-selected.png).
Nothing of this PC is in it. --scale 2 --renderer d3d11, QT_FONT_DPI=96,
into a fresh --work directory. Qt's bin folder must be on PATH when the
plugin runs from a build folder.

  python -I tools/screenshots/release072.py --exe build/release/WinShunCapture.exe --work <work> ^
      --app-dir build/release --ocr-dir build/release --capture-only
  # look at <work>/ocr/ocr-picture-selected.png, then
  python -I tools/screenshots/release072.py --work <work> --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
# python -I leaves the script's own folder off sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline

SOURCES = {
    "ocr-picture": ("L-ocr-picture", "ocr/ocr-picture-selected.png", None),
}

POSTERS = (
    ("ocr-picture", "L-ocr-picture", "识别文字，[左图右文]", "右边选中文字，原图上标出位置 · 在图上拖动也能选"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--app-dir", type=Path)
    parser.add_argument("--ocr-dir", type=Path)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.exe and args.app_dir and args.ocr_dir):
            parser.error("--capture-only needs --exe, --app-dir and --ocr-dir")
        if args.work.resolve().exists():
            parser.error("--work must be a fresh directory")
        runs = (("ocr", "--preview-ocr", ["--picture", "--app-dir", str(args.app_dir.resolve()),
                                          "--ocr-dir", str(args.ocr_dir.resolve())]),)
        poster_pipeline.capture_previews(args.exe, args.work, runs)
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
