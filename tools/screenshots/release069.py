"""The posters of 0.69.0: the footer's 新版本 mark (new) and the search history menu (retaken).

Both come from the deployed host's own preview checks, offscreen at 200 %, real
Main.qml and Launcher over made-up data (`--preview-results --footer-update` and
`--search-experience`). Use a fresh --work with a neutral name (e.g.
F:\\Win顺演示\\release069-shots): the rows show the checks' temporary folder,
which is put under it. Inspect the raw renders, then run again with the same
--work and --export-only.

  python tools/screenshots/release069.py --capture-only --host dist/release069/WinShun/WinShun.exe --work <work>
  python tools/screenshots/release069.py --export-only --work <work>
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline
import release062

HOST_RUNS = (
    ("update", "--preview-results", ["--footer-update"]),
    ("history", "--preview-results", ["--search-experience"]),
)

# (shot_name, relative_raw_path, optional_crop_box (left, top, right, bottom)), device pixels at 200 %.
SOURCES = {
    # The lower rows, the footer with the mark, and its tip.
    "update-footer": ("L-update-footer", "host/update/footer-update-tip.png", (0, 500, 1520, 950)),
    "query-history": ("L-query-history", "host/history/search-history.png", None),
}

POSTERS = (
    ("update-footer", "L-update-footer", "有新版本，[搜索框里也说]", "托盘图标关了、被收起来也不会错过 · 点一下看更新内容"),
    ("query-history", "L-query-history", "搜索词，[一键找回]", "时钟按钮查看历史 · Ctrl + 上下键翻阅 · 可删除和清空"),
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
        poster_pipeline.capture_previews(args.host, args.work / "host", HOST_RUNS, scale="2")
        return
    release062.SOURCES = SOURCES
    release062.POSTERS = POSTERS
    release062.export_cropped_posters(args.work)


if __name__ == "__main__":
    main()
