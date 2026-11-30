"""Capture the 0.56.0 previews and export the posters they add.

New posters:
- docs/images/clipboard-simple.jpg: the clipboard in 简洁样式 (Settings ›
  剪贴板 › 粘贴动作与列表显示 › 简洁样式), a day's copying as the history keeps
  it: a reply, meeting notes on two lines, a formula 公式识别 copied (drawn,
  GitHub #514), an address, a chart taken in a screenshot, a link and a line
  of code. From --clipboard-send --simple-poster: the real ClipboardWindow
  over a temporary history, the fixture's own rows set aside while it is
  taken (clipboard-simple-poster.png).
- docs/images/search-syntax.jpg: the search syntax page of the launcher's
  ⓘ card (GitHub #516), from --shortcut-panel (shortcut-panel-syntax.png,
  the card's second page, a row under the pointer).

The disks named under 没有找到 and the plugins updated along with WinShun
get no poster: the first shows a disk of the PC it runs on, the second is
behaviour.

Taken from the release build's WinShun.exe, --scale 2 --renderer d3d11 and
QT_FONT_DPI=96, into a fresh --work directory. Qt's bin folder must be on
PATH when WinShun.exe runs from a build folder.

  python -I tools/screenshots/release056.py --exe build/release/WinShun.exe --work build/poster056/work --capture-only
  # look at <work>/clipboard/clipboard-simple-poster.png and <work>/syntax/shortcut-panel-syntax.png, then
  python -I tools/screenshots/release056.py --work build/poster056/work --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
# python -I leaves the script's own folder off sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline

RUNS = (
    ("clipboard", "--preview-results", ["--clipboard-send", "--simple-poster"]),
    ("syntax", "--preview-results", ["--shortcut-panel"]),
)

SOURCES = {
    "clipboard-simple": ("L-clipboard-simple", "clipboard/clipboard-simple-poster.png", None),
    "search-syntax": ("L-search-syntax", "syntax/shortcut-panel-syntax.png", None),
}

# At --scale 2 on a 100 % screen the clipboard run's real-mouse checks (the
# window's own corner, a corner drag, a double click reaching the paste
# handler) miss their targets and exit 4; they pass at the screen's own
# scale (--clipboard-send, 0 warnings) and say nothing of the poster.
KNOWN_WARNINGS = (
    poster_pipeline.KNOWN_FRAME_WARNING,
    "clipboard regression: double click did not reach the file paste handler",
    "clipboard sizing: corner_is_the_windows_own",
    "clipboard sizing: real_mouse_corner_drag",
    "clipboard regression: clipboard sizing regression",
)

POSTERS = (
    ("clipboard-simple", "L-clipboard-simple", "剪贴板，[简洁样式]", "只看复制的内容 · 图片、公式一眼认出"),
    ("search-syntax", "L-search-syntax", "搜索语法，[点一下就有]", "点一个例子，直接填进搜索框"),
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
        poster_pipeline.capture_previews(args.exe, args.work, RUNS, known_warnings=KNOWN_WARNINGS, accepted_codes=(2, 4))
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
