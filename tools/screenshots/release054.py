"""Capture the 0.54.0 settings page and export the poster it changes.

Changed poster:
- docs/images/backup.jpg: 常规 › 恢复设置 asking which parts of a backup to
  restore (#502): settings, the places searched, plugins, and the plugins'
  passwords and keys with the box for that backup's password. The backup is
  made up by the preview (2026-11-20, "来自这台电脑", WinShun-2026-11-20-
  093000.zip); no computer name or path of this PC shows.

Letter jump on open (#508) gets no poster: its only render is a probe over
three synthetic clipboard rows.

It comes from --preview-settings --backup-settings: the real SettingsWindow
and Backup over a temporary profile (TEMP points into the work folder), off
the screen; the backup password lives under a WinShunPreview-<uuid>/
credential root that the preview removes. Taken from the release build's
WinShun.exe, --scale 2 --renderer d3d11 and QT_FONT_DPI=96, into a fresh
--work directory. Qt's bin folder must be on PATH when WinShun.exe runs from
a build folder.

  python -I tools/screenshots/release054.py --exe build/release/WinShun.exe --work build/poster054/work --capture-only
  # look at <work>/backup/backup-restore-ask.png, then
  python -I tools/screenshots/release054.py --work build/poster054/work --export-only
"""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
# python -I leaves the script's own folder off sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

import poster_pipeline

RUNS = (
    ("backup", "--preview-settings", ["--backup-settings"]),
)

SOURCES = {
    # Down to the 备份插件的密码和密钥 card; the 网络代理 section under it is cut.
    "backup": ("L-backup", "backup/backup-restore-ask.png", 1520),
}

POSTERS = (
    ("backup", "L-backup", "恢复备份，[选恢复哪些]", "设置、搜索的位置、插件分开选 · 密钥加密带走"),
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
        poster_pipeline.capture_previews(args.exe, args.work, RUNS)
        return
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
