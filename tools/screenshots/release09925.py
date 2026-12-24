r"""Capture the 0.99.25 windows and export the posters this release adds or updates.

New / updated:
- Capture settings Copy & Save: default screenshot corner radius (#855) and automatic
  screenshot saving (#853) (winshun.capture 1.7.0), adding capture-autosave.jpg.
- Voice & Mic 2.0.0 plugin card (winshun.mic-feedback 2.0.0): global voice dictation,
  dedicated voice command key & wake-word control, and multi-model offline/cloud ASR,
  adding voice-mic.jpg.

All off the screen at 2x (--renderer d3d11, QT_FONT_DPI=96, isolated TEMP) with the previews'
own made-up data.

Usage:
  python tools/screenshots/release09925.py --exe build/release/WinShun.exe --capture build/release/library-plugins/winshun.capture/WinShunCapture.exe --app-dir dist/release09925-stage --work build/release09925-shots --capture-only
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
CAPTURE_COPY_SAVE_BOX = (50, 3230, 1390, 4010)
VOICE_MIC_BOX = (80, 392, 1720, 1715)

SOURCES = {
    "capture-autosave": ("L-capture-autosave", "rows/capture-autosave.png", 0),
    "voice-mic": ("L-voice-mic", "rows/voice-mic.png", 0),
}

POSTERS = (
    ("capture-autosave", "L-capture-autosave", "截图[自动保存与默认圆角]", "复制、贴图自动落盘备份，并可固定默认圆角半径"),
    ("voice-mic", "L-voice-mic", "语音与麦克风，[全局语音输入]", "离线多模型与云端语音打字，独立指令键语音操控 Win顺"),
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
        poster_pipeline.capture_previews(args.capture, args.work / "capture", (
            ("capture-settings", "--preview-capture-settings", ["--groups", "--app-dir", str(args.app_dir.resolve())]),
        ), accepted_codes=(0, 2), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        _capture_plugin_card(args.exe.resolve(), "winshun.mic-feedback", (args.work / "app/voice-mic.png").resolve())
        return
    rows = args.work / "rows"
    rows.mkdir(exist_ok=True)
    with Image.open(args.work / "capture/capture-settings/capture-settings-2.png") as image:
        image.crop(CAPTURE_COPY_SAVE_BOX).save(rows / "capture-autosave.png")
    with Image.open(args.work / "app/voice-mic.png") as image:
        image.crop(VOICE_MIC_BOX).save(rows / "voice-mic.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
