"""Capture the 0.97.0 windows and export the posters this release adds.

New: the preview of an archive (what is in a zip, 7z, rar ...) and the plugin library
that comes with the offline setup. Each shot is a real 2x render of the release build's own
windows (--preview-*, isolated profile and TEMP, --renderer d3d11, QT_FONT_DPI=96):

  archive  WinShun.exe --preview-results <work>/archive --archive-preview --fixtures <tests/fixtures/archives> --width 560
  offline  WinShun.exe --preview-settings <work>/offline --plugin-offline-gallery --offline-library <folder>

<folder> is what tools/make_offline_library.py makes from the release's .wsplugin packages
(the plugin library tab with the published list out of reach: the setup's own list).

  python tools/screenshots/release097.py --exe <dist>/WinShun/WinShun.exe --work build/release097-shots \\
      --fixtures tests/fixtures/archives --offline-library <folder> --capture-only
  # look at the raw pictures, then
  python tools/screenshots/release097.py --exe <dist>/WinShun/WinShun.exe --work build/release097-shots --export-only

Not posters this time: the tray programs of 运行 (the real windows of the PC show on that page, and
a picture of it would carry their titles) and the dictionary under the gestures' bubble (the bubble
is drawn at the monitor's scale, a small picture that would have to be enlarged).
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

import poster_pipeline

SOURCES = {
    "archive-preview": ("L-archive-preview", "archive/archive-project.png", 0),
    "offline-library": ("L-offline-library", "offline/offline-gallery.png", 0),
}

POSTERS = (
    ("archive-preview", "L-archive-preview", "压缩包，[空格一按就看见里面]", "不用解压 · 按文件夹分层，每行带大小，点一下展开"),
    ("offline-library", "L-offline-library", "没网的电脑，[也能装官方插件]", "离线安装包自带 · 插件库连不上时就列出，装法和平时一样"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--fixtures", type=Path, help="tests/fixtures/archives (with --capture-only)")
    parser.add_argument("--offline-library", type=Path, help="the folder make_offline_library.py made (with --capture-only)")
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.fixtures or not args.offline_library:
            parser.error("--capture-only needs --fixtures and --offline-library")
        if args.work.resolve().exists():
            parser.error("--work must be a fresh directory")
        runs = (
            ("archive", "--preview-results", ["--archive-preview", "--fixtures", str(args.fixtures.resolve()), "--width", "560"]),
            ("offline", "--preview-settings", ["--plugin-offline-gallery", "--offline-library", str(args.offline_library.resolve())]),
        )
        poster_pipeline.capture_previews(args.exe, args.work, runs)
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
