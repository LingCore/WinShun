"""WinShun 0.99.35. Export isolated previews and three native Save As detail shots."""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline as pp


def capture(build: Path, app_dir: Path, work: Path) -> None:
    pp.capture_previews(build / "WinShun.exe", work / "app", [
        ("formats", "--preview-settings", ["--content-formats", "--width", "760"]),
        ("stars", "--preview-results", ["--empty-footer"]),
    ])
    pp.capture_previews(build / "library-plugins/winshun.capture/WinShunCapture.exe", work / "capture", [
        (name, "--preview-" + mode, flags + ["--app-dir", str(app_dir)])
        for name, mode, flags in [
            ("tools", "capture-tools", ["--quick-tools"]),
            ("collage", "capture-tools", ["--collage"]),
            ("pin", "capture-settings", ["--pin-actions"]),
            ("edit", "capture-tools", ["--edit-window", "--quick-tools"]),
        ]
    ])
    pp.capture_previews(build / "library-plugins/winshun.capture/WinShunCapture.exe", work / "capture/ocr", [
        ("selected", "--preview-ocr", ["--selection", "--app-dir", str(app_dir)]),
    ], scale="2.5")


def export(work: Path) -> None:
    # Native dialog at 150%, minimum width. Only the controls, never the folder path.
    details = Image.new("RGBA", (916, 864))
    for i, fmt in enumerate(("png", "jpeg", "webp")):
        with Image.open(work / ("save-" + fmt + ".png")) as dialog:
            if dialog.width != 938 or dialog.height not in (420, 428):
                raise ValueError("Check the native dialog crop for this monitor")
            part = dialog.convert("RGBA").crop((11, 124, 927, 340))
            details.alpha_composite(pp.art.screen_piece(part, radius=14), (0, 324 * i))
    details.save(work / "sizes.png")
    with Image.open(work / "app/formats/formats.png") as formats:
        formats.crop((518, 748, 1458, 1826)).save(work / "extensions.png")
    rows = (
        ("content-formats", "extensions.png", 0, "文档搜索，[自己选格式]", "关闭「搜索文档」，在文件类型里填入需要的扩展名"),
        ("favorite-tiles", "app/stars/all-fit.png", 0, "收藏图标，[省下一行]", "图标放得下时自动收起标题，底栏没有内容时也会收起"),
        ("search-favorites-menu", "app/stars/manage.png", 0, "点星标，[管理收藏]", "在收藏菜单按 End，跳到「添加或管理收藏」"),
        ("capture-quality", "sizes.png", 0, "保存前，[先看文件大小]", "另存为时切换格式，JPEG 和 WebP 还可以调画质"),
        ("capture-copy-text", "capture/tools/read.png", 0, "框选后，[只复制文字]", "鼠标停在「识别文字」上选择直接复制，或按 Shift+C"),
        ("capture-font-size", "capture/edit/sizes.png", 0, "标注字号，[点开选]", "点常用字号旁的小箭头，文字和序号都有更多选择"),
        ("pin-line", "capture/pin/pin-actions.png", 0, "双击贴图，[选中整行]", "开启自动识别文字，把双击动作设为「选整行」"),
        ("collage", "capture/collage/collage-down.png", 0, "几张截图，[拼成一张]", "拖动左侧缩略图调整顺序，横着拼、竖着拼都可以"),
        ("ocr-translate", "capture/ocr/selected/first-line.png", 0, "识别和翻译，[选好就复制]", "选到首行或末行时，复制按钮会避开选中的文字"),
    )
    sources = {key: ("L-" + key, path, height) for key, path, height, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, _, title, subtitle in rows)
    pp.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--app-dir", type=Path, help="Capture previews with this deployment")
    mode.add_argument("--export-only", action="store_true", help="Requires save-png.png, save-jpeg.png and save-webp.png in work")
    args = parser.parse_args()
    if args.export_only:
        export(args.work.resolve())
    else:
        capture(args.build.resolve(), args.app_dir.resolve(), args.work.resolve())
