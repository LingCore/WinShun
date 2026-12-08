"""Write the donate card's flower vines: src/app/qml/DonateVines.qml.

The four corners of lcstp.com's "承蒙厚爱，不负所托" plate (the pixel vines
and their flowers, drawn there as SVG rectangles) are read from a saved copy
of a project page and written as cell lists DonateDialog draws on whole
device pixels. Run it again when the site's drawing changes:

    curl -sL https://lcstp.com/projects/mojian3d -o page.html
    python -I tools/make_donate_vines.py page.html
"""
import re
import sys
from pathlib import Path

# The site's classes, in the order of DonateDialog's `vineInks`.
INKS = ["pv-d", "pv-m", "pv-l", "pf-p", "pf-pl", "pf-g", "pf-gl", "pf-c", "pf-r"]
GROUP = r'<g class="([\w-]+)">((?:<rect[^>]*/>)*)</g>'
FLOWER = r'<g class="pf pf-s\d" style="[^"]*">((?:' + GROUP + r')*)</g>'


def cells(markup: str) -> list[list[int]]:
    found = []
    for ink, rects in re.findall(GROUP, markup):
        for x, y, w, h in re.findall(r'<rect x="(\d+)" y="(\d+)" width="(\d+)" height="(\d+)"/>', rects):
            found.append([int(x), int(y), int(w), int(h), INKS.index(ink)])
    return found


def main() -> int:
    page = Path(sys.argv[1]).read_text(encoding="utf-8")
    corners = {}
    for name, width, height, body in re.findall(
            r'<svg class="pro-vine pro-vine-(\w+)" viewBox="0 0 (\d+) (\d+)"[^>]*>(.*?)</svg>', page, re.S):
        flowers = [cells(m.group(1)) for m in re.finditer(FLOWER, body)]
        stem = cells(re.sub(FLOWER, "", body))
        if body.count("<rect") != len(stem) + sum(map(len, flowers)):
            raise SystemExit(f"{name}: some rectangles were not read")
        corners[name] = (int(width), int(height), stem, flowers)
    if sorted(corners) != ["bl", "br", "tl", "tr"]:
        raise SystemExit(f"expected four corners, found {sorted(corners)}")

    def rows(items, indent):
        return ",\n".join(f"{indent}{item}" for item in items)

    out = [
        "import QtQuick",
        "",
        "// The donate card's four flower vines, as lcstp.com draws them round its",
        "// 承蒙厚爱 plate: cells of [x, y, width, height, ink], the stem and each",
        "// flower apart (a flower hops). Written by tools/make_donate_vines.py; the",
        "// inks are DonateDialog's `vineInks`.",
        "QtObject {",
    ]
    for name in ("tl", "tr", "bl", "br"):
        width, height, stem, flowers = corners[name]
        out.append(f"    readonly property var {name}: ({{")
        out.append(f"        columns: {width},")
        out.append(f"        rows: {height},")
        out.append("        stem: [")
        out.append(rows([", ".join(str(c) for c in stem[i:i + 4]) for i in range(0, len(stem), 4)], "            "))
        out.append("        ],")
        out.append("        flowers: [")
        out.append(rows([str(f) for f in flowers], "            "))
        out.append("        ]")
        out.append("    })")
    out.append("}")
    target = Path(__file__).resolve().parent.parent / "src" / "app" / "qml" / "DonateVines.qml"
    target.write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")
    print(f"{target}: " + ", ".join(f"{n} {len(c[2])}+{sum(map(len, c[3]))} cells" for n, c in corners.items()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
