"""Capture the 0.99.15 windows and export the poster this release adds.

New: 截到这里 in a long screenshot, for a page scrolled too far and back. The page is
scenes/季度经营简报.html with its sticky bar 40 px tall (the header the long capture's
test page keeps), rendered 600 px wide at 2x by headless Edge (a profile of its own in
the work folder). Then on the screen at 2x: it takes the mouse for a moment, so run it
while nobody uses the computer.

  capture  WinShunCapture.exe --preview-long-capture <work>/capture/cut --cut --page <work>/page.png

Usage:
  python tools/screenshots/release09915.py --capture build/release/WinShunCapture.exe --app-dir <a deployed Win顺> --work build/release09915-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

HERE = Path(__file__).resolve().parent

SOURCES = {
    "longshot-cut": ("L-longshot-cut", "longshot-cut.png", 0),
}

POSTERS = (
    ("longshot-cut", "L-longshot-cut", "长截图滚过头？[截到这里]", "往回滚到想要的地方，点一下去掉多出来的那段"),
)

# The region with its border, the strip under it and the preview beside it with their
# shadows whole, on the 1060 x 720 test window (logical px): below the test's own line
# at the top (it ends at 35) and above the taskbar (from 703 on a 1600 px screen at 2x).
CUT_CROP = (0, 36, 952, 702)
PAGE_SIZE = (1200, 5840)  # 600 x 2920 at 2x: the header's 40 and the test page's 2880


def edge() -> Path:
    for root in (os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles")):
        if root and (path := Path(root) / "Microsoft/Edge/Application/msedge.exe").is_file():
            return path
    raise FileNotFoundError("msedge.exe")


def render_page(work: Path) -> Path:
    html = (HERE / "scenes" / "季度经营简报.html").read_text(encoding="utf-8")
    bar = "position: sticky; top: 0; z-index: 5; height: 56px;"
    if html.count(bar) != 1:
        raise ValueError("the page's sticky bar is not as this script expects")
    page = work / "page.html"
    page.write_text(html.replace(bar, bar.replace("56px", "40px")), encoding="utf-8")
    shot = work / "page.png"
    profile = work / "edge-profile"
    subprocess.run([str(edge()), "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
                    f"--user-data-dir={profile}", "--force-device-scale-factor=2", "--window-size=600,2920",
                    f"--screenshot={shot}", page.as_uri()], check=True, timeout=120)
    shutil.rmtree(profile, ignore_errors=True)
    with Image.open(shot) as image:
        if image.size != PAGE_SIZE:
            raise ValueError(f"the page came out {image.size}, not {PAGE_SIZE}")
    return shot


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--capture", type=Path, required=True, help="path to WinShunCapture.exe")
    parser.add_argument("--app-dir", type=Path, help="folder with Qt DLLs and qml/ for WinShunCapture (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.app_dir:
            parser.error("--capture-only needs --app-dir")
        args.work.mkdir(parents=True, exist_ok=True)
        page = render_page(args.work.resolve())
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("cut", "--preview-long-capture", ["--cut", "--page", str(page), "--app-dir", str(args.app_dir.resolve())]),
        ))
        return
    with Image.open(args.work / "capture/cut/cut-interface.png") as screen:
        scale = screen.width / 1060
        screen.crop([round(side * scale) for side in CUT_CROP]).save(args.work / "longshot-cut.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
