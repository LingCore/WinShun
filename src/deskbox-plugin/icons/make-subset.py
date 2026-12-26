#!/usr/bin/env python3
"""Rebuilds PhosphorDeskBox.ttf: the Phosphor 2.1.2 (Regular) icons drawn by
WinShunDeskBox.exe in Direct2D/DirectWrite box headers, filter bar, privacy
overlay, fallback file glyphs, and themed popup menus.

    python src/deskbox-plugin/icons/make-subset.py

The subset is ~7 KB (vs the full 150 KB font) and is embedded in
WinShunDeskBox.exe as RCDATA resource PHOSPHOR_DESKBOX (../CMakeLists.txt).
"""

import re
import sys
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont

ICONS = [
    # Box header, filter bar, privacy, capsule, fallbacks
    "eye",
    "eye-slash",
    "squares-four",
    "list",
    "caret-up",
    "caret-down",
    "caret-right",
    "arrow-left",
    "dots-three",
    "dots-six-vertical",
    "lock-simple",
    "x",
    "check",
    "magnifying-glass",
    "folder",
    "file",
    # Popup menus (box, tab, file item, submenus)
    "plus",
    "folder-plus",
    "file-text",
    "note-pencil",
    "clipboard",
    "folder-open",
    "terminal-window",
    "arrows-down-up",
    "sort-ascending",
    "sort-descending",
    "palette",
    "broom",
    "sparkle",
    "arrow-u-up-left",
    "trash",
    "sliders-horizontal",
    "gear-six",
    "info",
    "arrow-square-out",
    "copy",
    "link-simple",
    "pencil-simple",
    "arrows-clockwise",
    "sidebar-simple",
    "cursor-click",
]

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "third_party" / "phosphor" / "Phosphor.ttf"
CSS = ROOT / "third_party" / "phosphor" / "metadata" / "regular.css"
TARGET = Path(__file__).resolve().parent / "PhosphorDeskBox.ttf"


def code_points() -> dict[str, int]:
    found = {}
    pattern = re.compile(r'\.ph\.ph-([a-z0-9-]+):before\s*\{\s*content:\s*"\\([0-9a-fA-F]+)"')
    for name, code in pattern.findall(CSS.read_text(encoding="utf-8")):
        found[name] = int(code, 16)
    return found


def main() -> int:
    points = code_points()
    missing = [name for name in ICONS if name not in points]
    if missing:
        print("not in regular.css:", ", ".join(missing), file=sys.stderr)
        return 1
    wanted = [points[name] for name in ICONS]

    options = subset.Options()
    options.layout_features = []
    options.hinting = False
    options.glyph_names = False
    options.notdef_outline = False
    options.name_IDs = [1, 2, 3, 4, 6]
    options.drop_tables += ["DSIG", "GSUB", "GPOS", "GDEF", "kern"]
    font = subset.load_font(str(SOURCE), options)
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=wanted)
    subsetter.subset(font)
    subset.save_font(font, str(TARGET), options)
    font.close()

    check = TTFont(str(TARGET))
    cmap = check.getBestCmap()
    for name in ICONS:
        if points[name] not in cmap:
            print("lost in the subset:", name, file=sys.stderr)
            return 1
    check.close()

    print(f"Wrote {TARGET.name}: {TARGET.stat().st_size} bytes ({len(ICONS)} icons)")
    for name in ICONS:
        ident = "".join(p.capitalize() for p in name.split("-"))
        print(f"    {ident} = 0x{points[name]:04X}, // {name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
