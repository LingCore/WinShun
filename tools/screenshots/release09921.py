r"""Capture the 0.99.21 windows and export the posters this release adds.

New: Cloud Backup 1.4.0 (WebDAV real read/write test connection, optional backup
subfolder, recursive MKCOL, streaming progress upload & retry) and System switches
1.5.0 (opt-in Keep awake when WinShun starts). All off the screen at 2x
(--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the previews' own made-up
settings.

Usage:
  python tools/screenshots/release09921.py --exe build/release/WinShun.exe --work build/release09921-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

# The rows shown of cropped raw pictures (left, top, right, bottom, in its pixels).
ROWS = {
    "cloud-backup": ("app/cloudbackup.png", (86, 412, 1714, 1424)),
    "keep-awake-on-start": ("app/switches.png", (86, 642, 1714, 1318)),
}

SOURCES = {name: (f"L-{name}", f"rows/{name}.png", 0) for name in ROWS}

POSTERS = (
    ("cloud-backup", "L-cloud-backup", "云备份，[真读写校验]", "WebDAV 备份目录自动建，分块流式上传带实时进度"),
    ("keep-awake-on-start", "L-keep-awake-on-start", "系统开关，[开机保持唤醒]", "启动 Win顺 自动保持唤醒，随时手动关掉不拉回"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, help="path to the build's WinShun.exe (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.exe:
            parser.error("--capture-only needs --exe")
        poster_pipeline.capture_previews(args.exe, args.work / "app", (
            ("cloudbackup.png", "--preview-plugins", [
                "--real", "winshun.cloudbackup",
                "--plugin-setting", "winshun.cloudbackup/webdavUrl=https://nas.local/dav/",
                "--plugin-setting", "winshun.cloudbackup/webdavPath=WinShun",
                "--plugin-setting", "winshun.cloudbackup/webdavUser=demo@example.com",
            ]),
            ("switches.png", "--preview-plugins", [
                "--real", "winshun.switches",
                "--plugin-setting", "winshun.switches/keepAwakeOnStart=true",
            ]),
        ), accepted_codes=tuple(range(1, 101)), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        return
    rows = args.work / "rows"
    rows.mkdir(exist_ok=True)
    for name, (raw_rel, box) in ROWS.items():
        with Image.open(args.work / raw_rel) as image:
            image.crop(box).save(rows / f"{name}.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
