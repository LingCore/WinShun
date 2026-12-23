r"""Capture the 0.99.22 windows and export the posters this release adds.

New: Media preview plugin (winshun.media 1.0.0, FFmpeg LGPL fallback decoder for
H.265 10-bit 4:2:2 + LPCM MP4, MKV/MOV/AV1/ProRes and high-bit-depth WAV/FLAC)
and DialogBar quick file preview (#836: empty-box Space, hotkey, middle-click and
row context menu). All off the screen at 2x (--renderer d3d11, QT_FONT_DPI=96,
isolated TEMP) with the previews' own made-up data.

Usage:
  python tools/screenshots/release09922.py --exe build/release/WinShun.exe --work build/release09922-shots --capture-only
  # inspect raw pictures, then the same with --export-only
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image, ImageDraw, ImageFilter

import poster_pipeline

# Media plugin card crop inside media.png (1800x1378 at 2x).
MEDIA_BOX = (86, 412, 1714, 898)

SOURCES = {
    "media-preview": ("L-media-preview", "rows/media-preview.png", 0),
    "dialog-preview": ("L-dialog-preview", "rows/dialog-preview.png", 0),
}

POSTERS = (
    ("media-preview", "L-media-preview", "媒体预览，[FFmpeg 增强]", "索尼 10-bit 4:2:2 视频与高精度音频自动接管，关窗即释放"),
    ("dialog-preview", "L-dialog-preview", "对话框里，[直接预览文件]", "打开 / 另存为搜索栏按空格、Alt+P 或中键即可快速预览"),
)


def _round_card(img: Image.Image, radius: int = 20) -> Image.Image:
    rgba = img.convert("RGBA")
    mask = Image.new("L", rgba.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, rgba.width - 1, rgba.height - 1), radius=radius, fill=255)
    out = Image.new("RGBA", rgba.size, (0, 0, 0, 0))
    out.paste(rgba, (0, 0), mask)
    border = Image.new("RGBA", rgba.size, (0, 0, 0, 0))
    ImageDraw.Draw(border).rounded_rectangle((0, 0, rgba.width - 1, rgba.height - 1), radius=radius,
                                             outline=(0, 0, 0, 26), width=2)
    return Image.alpha_composite(out, border)


def _paste_with_shadow(canvas: Image.Image, card: Image.Image, pos: tuple[int, int]) -> None:
    x, y = pos
    pad = 40
    shadow = Image.new("RGBA", (card.width + pad * 2, card.height + pad * 2), (0, 0, 0, 0))
    alpha = card.getchannel("A")
    s_layer = Image.new("RGBA", card.size, (15, 23, 42, 46))
    shadow.paste(s_layer, (pad, pad + 10), alpha)
    shadow = shadow.filter(ImageFilter.GaussianBlur(18))
    canvas.alpha_composite(shadow, (x - pad, y - pad))
    canvas.alpha_composite(card, (x, y))


def _compose_dialog_preview(nav_dir: Path, out_path: Path) -> None:
    """Pair the production DialogBar row context menu (Preview Alt+P) and preview window."""
    with Image.open(nav_dir / "dialog-preview-menu.png") as menu_raw, \
         Image.open(nav_dir / "dialog-preview-window.png") as win_raw:
        menu = _round_card(menu_raw, radius=20)
        preview = _round_card(win_raw, radius=20)
    # Side-by-side with clear spacing so every menu shortcut (Alt+P, Ctrl+Enter) stays unobstructed.
    pw, ph = preview.size
    target_w = 1180
    if pw > target_w:
        scale = target_w / pw
        preview = preview.resize((target_w, round(ph * scale)), Image.Resampling.LANCZOS)
    pad_x = 56
    gap = 48
    pad_y = 72
    w = pad_x * 2 + menu.width + gap + preview.width
    h = pad_y * 2 + max(menu.height, preview.height)
    canvas = Image.new("RGBA", (w, h), (245, 247, 250, 255))
    _paste_with_shadow(canvas, menu, (pad_x, (h - menu.height) // 2))
    _paste_with_shadow(canvas, preview, (pad_x + menu.width + gap, (h - preview.height) // 2))
    canvas.convert("RGB").save(out_path)


def _capture_media_card(exe: Path, out_png: Path) -> None:
    """Capture --preview-plugins --real winshun.media at 2x D3D11 in an isolated TEMP.

    winshun.media runs in mode=once (no resident winshun/status line), so the probe
    exits 4 after rendering and saving the expanded card PNG.
    """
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
             "--real", "winshun.media"],
            env=env, timeout=60,
        )
        if res.returncode not in (0, 2, 4) or not out_png.is_file():
            raise RuntimeError(f"media card capture failed (exit {res.returncode})")
    finally:
        shutil.rmtree(temporary, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, help="path to the build's WinShun.exe (with --capture-only)")
    parser.add_argument("--work", type=Path, required=True)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--capture-only", action="store_true")
    modes.add_argument("--export-only", action="store_true")
    args = parser.parse_args()
    if args.capture_only:
        if not args.exe:
            parser.error("--capture-only needs --exe")
        _capture_media_card(args.exe, args.work / "app/media.png")
        poster_pipeline.capture_previews(args.exe, args.work / "nav", (
            ("run", "--preview-results", ["--search-navigation"]),
        ), accepted_codes=tuple(range(0, 101)), known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING,))
        return
    rows = args.work / "rows"
    rows.mkdir(exist_ok=True)
    with Image.open(args.work / "app/media.png") as image:
        image.crop(MEDIA_BOX).save(rows / "media-preview.png")
    _compose_dialog_preview(args.work / "nav/run", rows / "dialog-preview.png")
    poster_pipeline.export_posters(args.work, SOURCES, POSTERS)


if __name__ == "__main__":
    main()
