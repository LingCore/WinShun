"""The posters of 0.70.0: clipboard links with the page's title (#573) and the
capture toolbar's buttons in any order (#579). Both new.

Both come from the release deployment's own preview checks, offscreen at 200 %:
the host's `--preview-results --clipboard-link-page` (the real clipboard window
over made-up rows; the page is read offline from the check's own HTML), and the
screenshot plugin's `--preview-capture-settings` (the real settings window; it
drags 复制 to the front and 长截图 up a row before the shot). Run the plugin
from the deployment (its Qt files come from --app-dir). Use a fresh --work with
a neutral name (e.g. F:\\Win顺演示\\release070-shots); inspect the raw renders,
then run again with the same --work and --export-only.

  python tools/screenshots/release070.py --capture-only --host dist/release070/WinShun/WinShun.exe ^
      --capture dist/release070/WinShun/library-plugins/winshun.capture/WinShunCapture.exe ^
      --app-dir dist/release070/WinShun --work <work>
  python tools/screenshots/release070.py --export-only --work <work>
"""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline
import release062

HOST_RUNS = (
    ("link", "--preview-results", ["--clipboard-link-page"]),
)

# (shot_name, relative_raw_path, optional_crop_box (left, top, right, bottom)), device pixels at 200 %.
SOURCES = {
    "clipboard-link": ("L-clipboard-link", "host/link/clipboard-link-page.png", None),
    # The settings window down to its card; the empty page below is cut.
    "capture-toolbar": ("L-capture-toolbar", "capture/toolbar/capture-toolbar-order.png", (0, 0, 1120, 940)),
}

POSTERS = (
    ("clipboard-link", "L-clipboard-link", "复制的网址，[一眼认出]", "剪贴板显示网页标题和简介 · 只在看预览时读取"),
    ("capture-toolbar", "L-capture-toolbar", "截图工具条，[随你排]", "拖动换位置、换一行 · 点一下隐藏 · 一键恢复默认"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", type=Path)
    parser.add_argument("--capture", type=Path)
    parser.add_argument("--app-dir", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.host and args.capture and args.app_dir):
            parser.error("--capture-only needs --host, --capture and --app-dir")
        if args.work.exists():
            parser.error("--work must be a fresh directory")
        poster_pipeline.capture_previews(args.host, args.work / "host", HOST_RUNS, scale="2")
        capture_runs = (("toolbar", "--preview-capture-settings", ["--app-dir", str(args.app_dir.resolve())]),)
        poster_pipeline.capture_previews(args.capture, args.work / "capture", capture_runs, scale="2")
        return
    release062.SOURCES = SOURCES
    release062.POSTERS = POSTERS
    release062.export_cropped_posters(args.work)


if __name__ == "__main__":
    main()
