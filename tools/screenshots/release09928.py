"""Release 0.99.28. Run capture on a hidden desktop via testscope run, then export."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True

from PIL import Image

import poster_pipeline


def capture(build, app, work, host):
    work.mkdir(parents=True, exist_ok=True)
    lib = build / "library-plugins"
    desk = lib / "winshun.deskbox/WinShunDeskBox.exe"
    gesture = lib / "winshun.gestures/WinShunGestures.exe"
    screenshot = build / "WinShunCapture.exe"
    exe = build / "WinShun.exe"
    os.environ.update(QT_FONT_DPI="96", TEMP=str(work), TMP=str(work))
    if host:
        return capture_host(exe, work)
    (work / "desk").mkdir()
    with (work / "binaries.txt").open("w", encoding="utf8") as log:
        for binary in (desk, gesture, gesture.with_name("WinShunGesturesEditor.dll"),
                       screenshot, screenshot.with_name("WinShunCaptureApp.dll")):
            print(binary, hashlib.sha256(binary.read_bytes()).hexdigest(), file=log)
    subprocess.run([desk, "--preview", work / "desk"], check=True)
    subprocess.run([gesture, "--editor", "--app-dir", app, "--preview", work / "key.png",
                    "--page", "0", "--scale", "2", "--renderer", "d3d11", "--draw", "r:+k:Q"], check=True)
    poster_pipeline.capture_previews(screenshot, work / "capture", (
        ("ocr", "--preview-ocr", ["--pictures", "--app-dir", str(app)]),
    ))


def capture_host(exe, work):
    poster_pipeline.capture_previews(exe, work / "group", (
        ("drag", "--preview-results", ["--clipboard-clear"]),
    ), scale="1.5")
    poster_pipeline.capture_previews(exe, work / "main", (
        ("paste", "--preview-results", ["--clipboard-hold-pick"]),
        ("letter", "--preview-settings", ["--entry-recorder"]),
        ("keys", "--preview-settings", ["--page", "1"]),
    ))


    capture_detail(exe, work)


def capture_detail(exe, work):
    poster_pipeline.capture_previews(exe, work / "detail", (
        ("preview", "--preview-results", ["--preview-reveal"]),
    ), scale="3")


def export(work):
    # Keep the original pixels in paired views. The poster template sizes the pair as a unit.
    def pair(name, first, second, vertical=False):
        a, b = [Image.open(work / path).convert("RGBA") for path in (first, second)]
        gap = 28
        if vertical:
            size = max(a.width, b.width), a.height + gap + b.height
            offset = 0, a.height + gap
        else:
            size = a.width + gap + b.width, max(a.height, b.height)
            offset = a.width + gap, (size[1] - b.height) // 2
        canvas = Image.new("RGBA", size)
        for picture, xy in ((a, (0, 0)), (b, offset)):
            if picture.getchannel("A").getextrema() == (255, 255):
                picture = poster_pipeline.art.screen_piece(picture, radius=14)
            canvas.alpha_composite(picture, xy)
        canvas.save(work / name)

    pair("desk.png", "desk/return-grid-150.png", "desk/fluent-dark-zh-list-150.png", True)
    pair("groups.png", "group/drag/clipboard-entry-drag-group.png",
         "group/drag/clipboard-entry-drag-multi.png", True)
    pair("paste.png", "main/paste/paste-menu.png", "main/paste/paste-choices.png")
    with Image.open(work / "main/keys/p01-t0.png") as keys:
        keys.crop((500, 309, 1790, 1263)).save(work / "tap.png")
    rows = (
        ("desktop-boxes", "desk.png", "把文件夹[放上桌面]", "在盒内排序，输入拼音首字母快速筛选"),
        ("clipboard-drag", "groups.png", "剪贴板[拖到标签就分组]", "拖到常用归类，拖到固定留存，也能一次拖多条"),
        ("clipboard-paste-special", "paste.png", "剪贴板[特殊粘贴]", "用制表符把一列粘成一行，历史原文不变"),
        ("clipboard-letter", "main/paste/clipboard-letter.png", "常用内容[按字母粘贴]", "打开面板按 P 粘贴指定条目，点进搜索框照常打字"),
        ("gesture-key", "key.png.drag.png", "鼠标手势[加一个按键]", "按住右键再按 Q，松开后选择要执行的动作"),
        ("ocr-auto-copy", "capture/ocr/ocr-picture-auto-copied.png", "识别文字后[自动复制]", "开启后识别结果直接进剪贴板，原图留在旁边方便核对"),
        ("double-tap", "tap.png", "双击呼出[三选一]", "选中 Ctrl，双击 Alt 和 Shift 就不会呼出搜索框"),
        ("preview-encoding", "detail/preview/result-overlap.png", "小窗预览[看清编码]", "窗口收窄时优先显示编码和行数，拖到搜索框上方仍可见"),
    )
    sources = {key: ("L-" + key, path, 0) for key, path, _, _ in rows}
    posters = tuple((key, "L-" + key, title, subtitle) for key, _, title, subtitle in rows)
    poster_pipeline.export_posters(work, sources, posters)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--app-dir", type=Path)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--export-only", action="store_true")
    parser.add_argument("--host", action="store_true")
    args = parser.parse_args()
    if args.export_only:
        export(args.work.resolve())
    else:
        capture(args.build.resolve(), args.app_dir.resolve(), args.work.resolve(), args.host)
