"""WinShun 0.99.37. Capture isolated previews and export square brand posters."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline as pp


def capture(build: Path, app_dir: Path, work: Path) -> None:
    pp.capture_previews(
        build / "WinShun.exe",
        work / "app",
        [("settings-search", "--preview-settings", ["--search", "--width", "760"])],
        accepted_codes=(2, 4),
    )
    plugins_out = (work / "app" / "plugins-official.png").resolve()
    plugins_out.parent.mkdir(parents=True, exist_ok=True)
    qt_bin = Path(os.environ.get("QTDIR", r"C:\Qt\6.12.0\msvc2022_64")) / "bin"
    env = {
        **os.environ,
        "QT_FONT_DPI": "96",
        "PYTHONDONTWRITEBYTECODE": "1",
        "__COMPAT_LAYER": "RunAsInvoker",
        "PATH": f"{qt_bin}{os.pathsep}{os.environ['PATH']}",
    }
    print("Capturing plugins-official", flush=True)
    subprocess.run(
        [
            str((build / "WinShun.exe").resolve(strict=True)),
            "--preview-plugins", str(plugins_out),
            "--official",
            "--scale", "2",
            "--renderer", "d3d11",
        ],
        env=env,
        check=True,
        timeout=180,
    )
    pp.capture_previews(build / "library-plugins/winshun.capture/WinShunCapture.exe", work / "capture", [
        ("pin-history", "--preview-capture-tools", ["--pin-history", "--app-dir", str(app_dir)]),
    ])


def export(work: Path) -> None:
    with Image.open(work / "app/plugins-official.png") as full:
        # Crop strictly to the Plugin Library section (excludes local username in the create-plugin section below).
        full.crop((32, 1996, 1768, 2690)).save(work / "plugins-official-crop.png")
    rows = (
        ("screenshot-history", "capture/pin-history/pin-history-list.png", 0,
         "截图与贴图，[统一历史总览]", "按类型筛选、Ctrl+F 搜图中文字，一点即可贴回或编辑"),
        ("plugin-official-filter", "plugins-official-crop.png", 0,
         "插件库筛选，[一键只看官方]", "与分类和关键词自由组合，更快找到官方维护插件"),
        ("settings-plugin-fallback", "app/settings-search/search-gallery-fallback.png", 0,
         "搜不到设置，[自动推荐插件]", "自动匹配插件库未装插件，搜索框打「帮助」也能搜"),
    )
    sources = {key: ("L-" + key, path, height) for key, path, height, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, _, title, subtitle in rows)
    pp.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--work", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--app-dir", type=Path, help="Capture previews with this Qt deployment directory")
    mode.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.export_only:
        export(args.work.resolve())
    else:
        capture(args.build.resolve(), args.app_dir.resolve(), args.work.resolve())
