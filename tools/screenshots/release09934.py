"""WinShun 0.99.34: the Apps tab setting and Desktop Boxes folder activation."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

import poster_pipeline


def capture(build: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=False)
    exe = build / "WinShun.exe"
    desk = build / "library-plugins/winshun.deskbox/WinShunDeskBox.exe"
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        for binary in (exe, desk):
            print(binary, hashlib.sha256(binary.read_bytes()).hexdigest(), file=log)
    boxes = work / "boxes"
    boxes.mkdir()
    subprocess.run([str(desk), "--preview", str(boxes)], check=True)
    poster_pipeline.capture_previews(
        exe, work / "app", (
            ("apps", "--preview-settings", ["--page", "4", "--width", "760"]),
            ("folders", "--preview-plugin-ui", ["--spec", str(boxes / "manager-zh.json")]),
        ),
    )


def export(work: Path) -> None:
    rows = (
        ("apps-only", "app/apps/search-只搜应用.png", "搜索时，[只看应用]", "开启应用标签，从「全部」按 Shift+Tab 切换"),
        ("desktop-folders", "app/folders/window.png", "桌面盒子，[打开子文件夹]", "双击或按回车，用文件管理器打开，盒子留在原处"),
    )
    sources = {key: ("L-" + key, path, 0) for key, path, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, title, subtitle in rows)
    poster_pipeline.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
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
