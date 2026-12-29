"""WinShun 0.99.33: clipboard inbox, type filters, folder shortcut and rounded screenshots."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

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
    rows = (
        ("sync", "app/clipboard/clipboard-sync.png", "剪贴板同步，[文件稍后收]", "右上角显示待收批数，搜「同步 收件箱」查看和接收"),
        ("clipboard-type-filter", "app/clipboard/clipboard-wide.png", "剪贴板[按类型筛选]", "宽窗口直接选文本、链接、图片或文件，窄窗口点「类型」"),
        ("dialog-jump", "app/dialog/jump.png", "文件夹跳转[快捷键可改]", "打开或另存为时跳到文件管理器当前目录，退格键恢复 Ctrl+G"),
        ("capture-round", "capture/tools/corners-below.png", "拖动滑条，[预览圆角]", "悬停圆角按钮，滚轮每格调 1 像素，右键恢复直角"),
        ("capture-autosave", "capture/settings/corner-radius.png", "截图[默认圆角]", "从直角到 64 像素，下次截图直接用选好的半径"),
        ("gestures-selection", "selection.png", "选中文字，[搜索或打开]", "在划词工具条点一下，网址直接打开，普通文字交给搜索引擎"),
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
