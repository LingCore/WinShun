"""WinShun 0.99.33: clipboard inbox, type filters, folder shortcut and rounded screenshots."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
from PIL import Image

sys.dont_write_bytecode = True

import poster_pipeline


def capture(build: Path, work: Path, app_dir: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
    exe = build / "WinShun.exe"
    plugins = build / "library-plugins"
    plugin = plugins / "winshun.capture/WinShunCapture.exe"
    gestures = plugins / "winshun.gestures/WinShunGestures.exe"
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        for binary in (exe, plugin, plugin.with_name("WinShunCaptureApp.dll"),
                       gestures, gestures.with_name("WinShunGesturesEditor.dll")):
            print(binary, hashlib.sha256(binary.read_bytes()).hexdigest(), file=log)
    poster_pipeline.capture_previews(
        exe, work / "app", [
            ("clipboard", "--preview-results", ["--clipboard-sync"]),
            ("dialog", "--preview-settings", ["--dialog-jump-recorder", "--width", "760"]),
            ("pairing", "--preview-results", ["--pairing-keys"]),
        ], known_warnings=(poster_pipeline.KNOWN_FRAME_WARNING, "propagateSizeHints"),
    )
    poster_pipeline.capture_previews(
        plugin, work / "capture",
        [(key, "--preview-capture-" + mode, ["--" + flag, "--app-dir", str(app_dir)])
         for key, mode, flag in (("tools", "tools", "corners"), ("settings", "settings", "corners"),
                                 ("long", "tools", "long-panel"))],
    )
    env = {**os.environ, "QT_FONT_DPI": "96", "TEMP": str(work), "TMP": str(work)}
    subprocess.run([str(gestures), "--editor", "--preview", str(work / "selection.png"),
                    "--app-dir", str(app_dir), "--page", "1", "--on", "bar",
                    "--renderer", "d3d11", "--scale", "2"], env=env, check=True)


def export(work: Path) -> None:
    with Image.open(work / "capture/settings/corner-radius.png") as settings:
        settings.crop((48, 382, 1072, 1078)).save(work / "save-options.png")
    with Image.open(work / "capture/long/long-panel-manual.png") as first, \
         Image.open(work / "capture/long/long-panel-cut.png") as second:
        panels = Image.new("RGBA", (first.width, first.height + second.height + 40))
        for panel, y in ((first, 0), (second, first.height + 40)):
            panels.alpha_composite(poster_pipeline.art.screen_piece(panel.convert("RGBA"), radius=16), (0, y))
        panels.save(work / "crop.png")
    rows = (
        ("sync", "app/clipboard/clipboard-sync.png", "剪贴板同步，[文件稍后收]", "右上角显示待收批数，搜「同步 收件箱」查看和接收"),
        ("clipboard-type-filter", "app/clipboard/clipboard-wide.png", "剪贴板[按类型筛选]", "四种类型直接选，窗口窄时点「类型」"),
        ("dialog-jump", "app/dialog/jump.png", "文件夹跳转[快捷键可改]", "跳到文件管理器当前目录，默认 Ctrl+G"),
        ("capture-round", "capture/tools/corners-below.png", "拖动滑条，[预览圆角]", "悬停圆角按钮，滚轮每格调 1 像素，右键恢复直角"),
        ("capture-autosave", "save-options.png", "截图[默认圆角与自动保存]", "设好默认半径，复制或贴图时自动保存一份"),
        ("longshot-crop", "crop.png", "长截图[多截了怎么办]", "往回滚点「截到这里」，或进编辑拖动边缘裁剪"),
        ("gestures-selection", "selection.png", "选中文字，[搜索或打开]", "点划词工具条，网址直接打开，文字用来搜索"),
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
