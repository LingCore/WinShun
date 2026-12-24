r"""Capture the 0.99.23 windows and export the posters this release adds or updates.

New / updated:
- PDF preview left page-thumbnail sidebar and prominent scrollbar (#849), updating pdf-preview.jpg.
- Pin-editing adaptive canvas + floating EditPinBar (winshun.capture 1.6.0), adding pin-edit-bar.jpg.
- Pin shortcut source updated to closed-pins-only ("仅历史贴图", #835), updating pin-source.jpg.
- Translate plugin 2.13.0 Baidu Translate Open Platform option, adding translate-baidu.jpg.

All off the screen at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the previews'
own made-up data.

Usage (--pdf-preview wants a desktop of its own):
  build\release\testscope.exe run 400 release09923-shots build\release09923-shots.log -- python tools/screenshots/release09923.py --exe build/release/WinShun.exe --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir dist/release09923-stage --work build/release09923-shots --capture-only
  # inspect raw pictures, adjust crop boxes if needed, then run with --export-only
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline

# Crop boxes in 2x raw PNG pixels (left, top, right, bottom).
PIN_SOURCE_BOX = (50, 1238, 1390, 2022)
TRANSLATE_BOX = (86, 1554, 1714, 2468)

SOURCES = {
    "pdf-preview": ("L-pdf-preview", "pdf/run/pdf-contract-thumb-jump.png", 0),
    "pin-edit-bar": ("L-pin-edit-bar", "capture/pin-edit/edit-pin-narrow.png", 0),
    "pin-source": ("L-pin-source", "rows/pin-source.png", 0),
    "translate-baidu": ("L-translate-baidu", "rows/translate-baidu.png", 0),
}

POSTERS = (
    ("pdf-preview", "L-pdf-preview", "PDF 预览，[带缩略图栏]", "左侧缩略图一键跳转，右侧醒目滚动条，不用另装阅读器"),
    ("pin-edit-bar", "L-pin-edit-bar", "贴图编辑，[画布贴合原图]", "独立悬浮工具栏随手拖，小贴图不再被工具栏撑宽"),
    ("pin-source", "L-pin-source", "贴图快捷键，[仅历史贴图]", "全部、不贴文字，或只找回关闭的贴图，不碰剪贴板"),
    ("translate-baidu", "L-translate-baidu", "翻译插件，[支持百度翻译]", "新增百度翻译开放平台，与 DeepL、微软归入机器翻译"),
)


def _capture_plugin_card(exe: Path, plugin_id: str, out_png: Path, extra: list[str] | None = None) -> None:
    """Capture --preview-plugins --real <plugin_id> at 2x D3D11 in an isolated TEMP."""
    out_png.parent.mkdir(parents=True, exist_ok=True)
    temporary = out_png.parent / "temp"
    temporary.mkdir(exist_ok=True)
    env = os.environ.copy()
    env.update({
        "TEMP": str(temporary),
        "TMP": str(temporary),
        "QT_FONT_DPI": "96",
        "QT_ENABLE_HIGHDPI_SCALING": "1",
        "QT_SCALE_FACTOR_ROUNDING_POLICY": "PassThrough",
        "QT_QPA_PLATFORM": "windows:dpiawareness=2",
        "QT_LOGGING_RULES": "qt.qpa.*=false",
    })
    if not (exe.parent / "Qt6Core.dll").is_file():
        qt = Path(os.environ.get("QTDIR", "")) / "bin"
        if not (qt / "Qt6Core.dll").is_file():
            raise FileNotFoundError(f"No Qt beside {exe} or in QTDIR ({qt})")
        env["PATH"] = f"{qt}{os.pathsep}{env['PATH']}"
    try:
        res = subprocess.run(
            [str(exe), "--preview-plugins", str(out_png), "--scale", "2", "--renderer", "d3d11",
             "--real", plugin_id, *(extra or [])],
            env=env, timeout=90,
        )
        if res.returncode not in (0, 2, 4) or not out_png.is_file():
            raise RuntimeError(f"plugin card capture ({plugin_id}) failed (exit {res.returncode})")
    finally:
        shutil.rmtree(temporary, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, help="path to the build's WinShun.exe (with --capture-only)")
    parser.add_argument("--capture", type=Path, help="path to WinShunCapture.exe (with --capture-only)")
    parser.add_argument("--app-dir", type=Path, help="deployed folder with Qt DLLs and qml/ (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not (args.exe and args.capture and args.app_dir):
            parser.error("--capture-only needs --exe, --capture and --app-dir")
        poster_pipeline.capture_previews(args.exe, args.work / "pdf", (
            ("run", "--preview-results", ["--pdf-preview"]),
        ), accepted_codes=(0, 2), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("pin-edit", "--preview-capture-tools", ["--edit-window", "--pin", "--app-dir", str(args.app_dir.resolve())]),
            ("capture-settings", "--preview-capture-settings", ["--groups", "--app-dir", str(args.app_dir.resolve())]),
        ), accepted_codes=(0, 2), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        _capture_plugin_card(args.exe.resolve(), "winshun.translate", (args.work / "app/translate.png").resolve(),
                             ["--open-choice", "provider"])
        return
    rows = args.work / "rows"
    rows.mkdir(exist_ok=True)
    with Image.open(args.work / "capture/capture-settings/capture-settings-4.png") as image:
        image.crop(PIN_SOURCE_BOX).save(rows / "pin-source.png")
    with Image.open(args.work / "app/translate.png") as image:
        image.crop(TRANSLATE_BOX).save(rows / "translate-baidu.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
