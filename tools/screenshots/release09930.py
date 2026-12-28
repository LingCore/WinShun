"""WinShun 0.99.30: spreadsheet preview, Desktop Boxes tabs, pin markup and history, collage."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline


def capture(build: Path, work: Path, app_dir: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
    desk = build / "library-plugins/winshun.deskbox/WinShunDeskBox.exe"
    exe = build / "WinShun.exe"
    plugin = build / "library-plugins/winshun.capture/WinShunCapture.exe"
    (work / "desk").mkdir()
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        for binary in (exe, desk, plugin, plugin.with_name("WinShunCaptureApp.dll")):
            print(binary, hashlib.sha256(binary.read_bytes()).hexdigest(), file=log)
    env = {**os.environ, "QT_FONT_DPI": "96", "TEMP": str(work), "TMP": str(work)}
    subprocess.run([str(desk), "--preview", str(work / "desk")], env=env, check=True)
    poster_pipeline.capture_previews(
        plugin, work / "capture",
        [(key, "--preview-capture-tools", ["--" + key, "--app-dir", str(app_dir)])
         for key in ("pin-marks", "pin-history", "collage")],
    )
    poster_pipeline.capture_previews(
        exe, work / "app30", [("excel", "--preview-results", ["--spreadsheet-preview"])],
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

    pair("tab-drag.png", "desk/tab-order-zh-dark.png", "desk/tab-title-zh-dark.png")
    pair("marks.png", "capture/pin-marks/pin.png", "capture/pin-marks/marks.png")
    pair("tabs.png", "tab-drag.png", "desk/smart-zh-dark.png", False)
    with Image.open(work / "app30/excel/spreadsheet.png") as grid, Image.open(
        work / "app30/excel/spreadsheet-menu.png"
    ) as menu:
        sheet = grid.convert("RGBA")
        popup = poster_pipeline.art.screen_piece(menu.convert("RGBA"), radius=12)
        sheet.alpha_composite(popup, (295, 453))
        sheet.save(work / "sheets.png")
    with Image.open(work / "capture/pin-marks/menu.png") as menu:
        menu.crop((0, 0, menu.width, 375)).save(work / "context.png")
    pair("markup.png", "context.png", "marks.png", False)
    rows = (
        ("desktop-tabs", "tabs.png", "桌面盒子[拖动标签排序]", "悬停看标签全名，智能盒子按修改时间筛选"),
        ("sheet-copy", "sheets.png", "预览表格时[直接复制]", "按空格预览，切到表格就能复制单元格、行或列"),
        ("pin-marks", "markup.png", "贴图选字[标重点]", "右键给选中的文字加高亮、下划线或波浪线"),
        ("pin-history", "capture/pin-history/pin-history-list.png", "找回[历史贴图]", "还没贴出的截图也有标记，滚动浏览，点一下贴回"),
        ("collage", "capture/collage/collage-down.png", "几张截图，[拼成一张]", "拖动缩略图调整顺序，横着拼、竖着拼都可以"),
    )
    sources = {key: ("L-" + key, path, 0) for key, path, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, title, subtitle in rows)
    poster_pipeline.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--app-dir", type=Path)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.app_dir:
            parser.error("--capture-only needs --app-dir")
        capture(args.build.resolve(), args.work.resolve(), args.app_dir.resolve())
    else:
        export(args.work.resolve())
