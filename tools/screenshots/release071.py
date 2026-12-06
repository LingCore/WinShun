"""The poster of 0.71.0: a command run from the search box (#582). New.

From the release deployment's own search check, offscreen at 200 %: the host's
`--preview-results --search-experience` lists made-up lines run before with
">" alone typed (run-line-poster.png); nothing is run. Its probe app and
document have no icons of their own, so the check ends with those warnings
(the exit code is their count; 4 is a failed check). Use a fresh --work with
a neutral name (e.g. F:\\Win顺演示\\release071-shots); inspect the raw render,
then run again with the same --work and --export-only.

  python tools/screenshots/release071.py --capture-only --host dist/release071/WinShun/WinShun.exe --work <work>
  python tools/screenshots/release071.py --export-only --work <work>
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline
import release062

HOST_RUNS = (
    ("search", "--preview-results", ["--search-experience"]),
)

KNOWN_WARNINGS = (poster_pipeline.KNOWN_FRAME_WARNING, "Icons: Windows has no picture for")

# (shot_name, relative_raw_path, optional_crop_box (left, top, right, bottom)), device pixels at 200 %.
SOURCES = {
    "run-line": ("L-run-line", "host/search/run-line-poster.png", None),
}

POSTERS = (
    ("run-line", "L-run-line", "打个 >，[命令直接运行]", "代替 Win+R 和命令提示符 · 运行过的随时再来"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.host:
            parser.error("--capture-only needs --host")
        if args.work.exists():
            parser.error("--work must be a fresh directory")
        poster_pipeline.capture_previews(
            args.host, args.work / "host", HOST_RUNS, scale="2", known_warnings=KNOWN_WARNINGS, accepted_codes=(1, 2, 3)
        )
        return
    release062.SOURCES = SOURCES
    release062.POSTERS = POSTERS
    release062.export_cropped_posters(args.work)


if __name__ == "__main__":
    main()
