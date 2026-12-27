r"""Capture the 0.99.29 windows and export the posters this release adds or updates.

New / updated:
- Desktop Boxes 1.12.0 whole-box merge into multi-tab windows: desktop-boxes-merge.jpg
- Search panel name-contains filter while keeping content query intact: panel-name-filter.jpg
- Search box auto-clear after idle time (#874): clear-after-idle.jpg

All off the screen (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the
previews' own made-up data.

Usage:
  python tools/screenshots/release09929.py --build build/release --work build/release09929-shots --capture-only
  # inspect raw pictures, adjust crop if needed, then run with --export-only
  python tools/screenshots/release09929.py --work build/release09929-shots --export-only
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline


def capture(build: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
    desk = build / "library-plugins/winshun.deskbox/WinShunDeskBox.exe"
    exe = build / "WinShun.exe"
    (work / "desk").mkdir()
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        for binary in (exe, desk):
            print(binary, hashlib.sha256(binary.read_bytes()).hexdigest(), file=log)
    env = {**os.environ, "QT_FONT_DPI": "96", "TEMP": str(work), "TMP": str(work)}
    subprocess.run([str(desk), "--preview", str(work / "desk")], env=env, check=True)
    poster_pipeline.capture_previews(
        exe,
        work / "app",
        (
            ("nav", "--preview-results", ["--navigation-workflows"]),
            ("settings", "--preview-settings", ["--page", "4"]),
        ),
        accepted_codes=(0, 2, 4),
        known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING, "propagateSizeHints"),
    )


def export(work: Path) -> None:
    def pair(name: str, first: str, second: str, vertical: bool = True) -> None:
        a, b = [Image.open(work / path).convert("RGBA") for path in (first, second)]
        gap = 28
        if vertical:
            size = max(a.width, b.width), a.height + gap + b.height
            offset = (size[0] - b.width) // 2, a.height + gap
            first_xy = (size[0] - a.width) // 2, 0
        else:
            size = a.width + gap + b.width, max(a.height, b.height)
            offset = a.width + gap, (size[1] - b.height) // 2
            first_xy = 0, (size[1] - a.height) // 2
        canvas = Image.new("RGBA", size)
        for picture, xy in ((a, first_xy), (b, offset)):
            if picture.getchannel("A").getextrema() == (255, 255):
                picture = poster_pipeline.art.screen_piece(picture, radius=14)
            canvas.alpha_composite(picture, xy)
        canvas.save(work / name)

    pair("desk-merge.png", "desk/tab-drop-target-150.png", "desk/tab-drop-collapsed-150.png", True)
    pair("panel-name.png", "app/nav/panel-name-filter.png", "app/nav/panel-name-filter-top.png", True)
    with Image.open(work / "app/settings/p04-t2.png") as settings:
        settings.crop((496, 860, 1796, 1780)).save(work / "clear-idle.png")

    rows = (
        ("desktop-boxes-merge", "desk-merge.png", "桌面盒子[拖动合并多标签]", "任意盒子拖到目标标题栏即可合并，卷起状态也支持"),
        ("panel-name-filter", "panel-name.png", "搜索面板[按名称词再筛选]", "侧栏与顶部按名称词再筛选，正文关键词保持不变"),
        ("clear-after-idle", "clear-idle.png", "搜索框[闲置自动清空]", "可按关闭后经过的分钟数自动清空上次输入并回到全部"),
    )
    sources = {key: ("L-" + key, path, 0) for key, path, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, title, subtitle in rows)
    poster_pipeline.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        capture(args.build.resolve(), args.work.resolve())
    else:
        export(args.work.resolve())
