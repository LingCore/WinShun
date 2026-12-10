"""Capture the 0.80.0 功能一览 page and export its brand poster.

Use the deployed host. Use a fresh --work path. Inspect the raw render first,
then run again with the same --work and --export-only.
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline


HOST_RUNS = (("guide", "--preview-settings", ["--guide-page"]),)

SOURCES = {
    # The top of the page: find and open, copy and paste, and the screenshot's rows.
    "guide": ("L-guide", "host/guide/guide.png", 1930),
}

POSTERS = (
    ("guide", "L-guide", "能做什么，[一页看懂]", "搜索框里打“帮助” · 每一项点一下就能试"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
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
        poster_pipeline.capture_previews(args.host, args.work / "host", HOST_RUNS)
    else:
        poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
